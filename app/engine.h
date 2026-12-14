/* SPDX-License-Identifier: MPL-2.0 */
/* Motore audio di MemCard: break a slice, giro di pad, riverbero. Calcola a 22050 Hz, esce a 44100 Hz. */
#include "fastmath.h"
#include "samples.h"

#define SR 22050.0f
#define NSTEPS 4
#define NVOICES 20

/* ---- IMA ADPCM ---- */
static const int16_t AD_STEP[89] = {7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,
    118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,
    1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,
    15289,16818,18500,20350,22385,24623,27086,29794,32767};
typedef struct { int32_t pred, idx; uint32_t pos; } adpcm_t;
static int32_t ad_next(adpcm_t *a, const uint8_t *d)
{
    uint32_t c = (d[a->pos >> 1] >> (4u * (a->pos & 1u))) & 15u;
    int32_t s = AD_STEP[a->idx], df = s >> 3;
    if (c & 4u) df += s;
    if (c & 2u) df += s >> 1;
    if (c & 1u) df += s >> 2;
    a->pred = clamp((c & 8u) ? a->pred - df : a->pred + df, -32768, 32767);
    a->idx = clamp(a->idx + ((c & 7u) < 4u ? -1 : (int32_t)((c & 7u) - 3u) * 2), 0, 88);
    a->pos++;
    return a->pred;
}

/* ---- stato ---- */
static struct {
    volatile uint8_t playing, brk, brk_next;
    volatile float bpm;
    volatile int8_t slice;               /* tasto bianco tenuto, -1 nessuno */
    volatile uint8_t slen;               /* lunghezza del loop in slice */
    volatile int8_t spitch;
    volatile uint32_t fx;                /* bit = tasto nero tenuto */
    volatile uint8_t brk_vol, pad_vol, color, motion, space, grain, filt;   /* 0..100; filt 50 = aperto */
    volatile int8_t prog[NSTEPS];        /* grado dell'accordo per casella, -1 vuota */
    volatile int8_t audition;            /* grado suonato a mano, -1 nessuno */
    volatile uint8_t restart;
} st;

static uint64_t song;                    /* in sedicesimi, 32.32 (niente double sull'FM-1) */
#include "userbrk.h"
#define PCM_MAX (USER_MAX > BRK_MAX ? USER_MAX : BRK_MAX)
static int16_t brk_pcm[PCM_MAX] PLAT_POOL;
static volatile uint32_t brk_len = 16;
#define NALL (NBREAKS + USLOTS)
static uint32_t brk_size(uint32_t i) { return i < NBREAKS ? BREAKS[i].len : user_len(i - NBREAKS); }
static float held_pos, tape = 1.0f, lp1, hp1, duck_env;
static int32_t was_slice = -1;
static uint32_t roll_start, was_fx;

enum { FX_R8, FX_R16, FX_R32, FX_REV, FX_FRZ, FX_HLF, FX_STOP, FX_GATE, FX_LPF, FX_HPF, FX_ECHO };

static void brk_load(uint32_t i)
{
    uint32_t n = brk_size(i);
    if (!n) { i = 0; n = brk_size(0); }
    const uint8_t *d = i < NBREAKS ? BREAKS[i].d : plat_data(uslot(i - NBREAKS)) + 8;
    adpcm_t a = {0, 0, 0};
    brk_len = 16;                        /* l'audio può girare durante la decodifica: sempre dentro il buffer */
    for (uint32_t k = 0; k < n; k++)
        brk_pcm[k] = (int16_t)ad_next(&a, d);
    brk_len = n;
    st.brk = (uint8_t)i;
}

/* ---- voci dei pad ---- */
typedef struct {
    uint8_t on, gate, cream;
    float env, inc, frac, a, b, l, r;
    adpcm_t ad;
} voice_t;
static voice_t vo[NVOICES];

static float v_read(voice_t *v)
{
    uint32_t len = v->cream ? CREAM_LEN : DREAM_LEN;
    const uint8_t *d = v->cream ? smp_cream : smp_dream;
    v->frac += v->inc;
    while (v->frac >= 1.0f) {
        v->frac -= 1.0f;
        if (v->ad.pos >= len) { v->ad.pos = 0; v->ad.pred = 0; v->ad.idx = 0; }
        v->a = v->b;
        v->b = (float)ad_next(&v->ad, d) / 32768.0f;
    }
    return v->a + (v->b - v->a) * v->frac;
}

/* re minore: grado 0 = Dm, accordo di nona impilando terze nella scala */
static const int8_t SCALE[7] = {0, 2, 3, 5, 7, 8, 10};
static int32_t scale_note(int32_t deg) { return 50 + 12 * (deg / 7) + SCALE[deg % 7]; }

static void chord_on(int32_t deg)
{
    for (int i = 0; i < NVOICES; i++) vo[i].gate = 0;
    if (deg < 0) return;
    for (int n = 0; n < 5; n++) {
        int32_t note = scale_note((deg % 7) + 2 * n) + (deg >= 7 ? 12 : 0);
        if (n == 0 && note < 57) note += 12;
        for (int side = 0; side < 2; side++) {
            voice_t *v = 0;
            float low = 9.0f;
            for (int i = 0; i < NVOICES; i++) {            /* libera, o la più bassa in rilascio */
                if (!vo[i].on) { v = &vo[i]; break; }
                if (!vo[i].gate && vo[i].env < low) { low = vo[i].env; v = &vo[i]; }
            }
            if (!v) return;
            *v = (voice_t){0};
            v->on = v->gate = 1;
            v->cream = note >= 66;
            float det = (side ? 1.0f : -1.0f) * (0.02f + 0.0012f * st.motion);
            v->inc = fm_exp2f(((float)(note - (v->cream ? 69 : 57)) + det) / 12.0f);
            v->l = side ? 0.25f : 1.0f;
            v->r = side ? 1.0f : 0.25f;
        }
    }
}

/* ---- riverbero (4 comb + 2 allpass per lato) ed eco ---- */
static int16_t comb[2][4][1801] PLAT_POOL;
#define TO16(x) ((int16_t)clamp((int32_t)((x) * 8192.0f), -32767, 32767))
#define FROM16(v) ((float)(v) / 8192.0f)
static int16_t ap[2][2][601] PLAT_POOL;
static int16_t echo[8192] PLAT_POOL;
static uint32_t ci[2][4], ai[2][2], ei;
static float cs[2][4];
static const uint16_t CL[2][4] = {{1116, 1277, 1422, 1617}, {1188, 1356, 1491, 1800}};
static const uint16_t AL[2][2] = {{556, 225}, {600, 248}};

static float reverb(int c, float x, float fb)
{
    float y = 0.0f;
    for (int k = 0; k < 4; k++) {
        float v = FROM16(comb[c][k][ci[c][k]]);
        cs[c][k] += (v - cs[c][k]) * 0.6f;
        comb[c][k][ci[c][k]] = TO16(x + cs[c][k] * fb);
        if (++ci[c][k] >= CL[c][k]) ci[c][k] = 0;
        y += v;
    }
    y *= 0.25f;
    for (int k = 0; k < 2; k++) {
        float v = FROM16(ap[c][k][ai[c][k]]);
        ap[c][k][ai[c][k]] = TO16(y + v * 0.5f);
        y = v - y * 0.5f;
        if (++ai[c][k] >= AL[c][k]) ai[c][k] = 0;
    }
    return y;
}

static float brk_at(float p)
{
    uint32_t len = brk_len, i = (uint32_t)p % len;
    float f = p - (float)(uint32_t)p;
    return ((float)brk_pcm[i] * (1.0f - f) + (float)brk_pcm[(i + 1u) % len] * f) / 32768.0f;
}

static int32_t cur_step = -1, cur_aud = -1;

/* un frame stereo a 22050 Hz */
static void engine_frame(float *outl, float *outr)
{
    uint32_t fx = st.fx, len = brk_len;
    float spb = SR * 15.0f / st.bpm;               /* campioni per sedicesimo */
    float slice = (float)len / 16.0f, b = 0.0f;
    if (st.restart) { st.restart = 0; song = 0; cur_step = -1; }
    if (st.playing) {
        int32_t bar = (int32_t)(uint32_t)(song >> 36);
        int32_t step = (bar / 2) % NSTEPS;         /* ogni casella: 2 battute */
        if (step != cur_step && st.audition < 0) { cur_step = step; chord_on(st.prog[step]); }
    }
    if (st.audition != cur_aud) {
        cur_aud = st.audition;
        if (cur_aud >= 0) chord_on(cur_aud);
        else cur_step = -1;
        if (cur_aud < 0 && !st.playing) chord_on(-1);
    }
    if (st.playing || st.slice >= 0) {
        /* posizione "dritta": 32 sedicesimi = tutto il break */
        uint32_t n16 = len < 44100u ? 16u : 32u;   /* sotto i 2 s e' un loop di una battuta */
        float at = (float)(uint32_t)((song & (((uint64_t)n16 << 32) - 1u)) >> 16) / 65536.0f;
        float pos = at / (float)n16 * (float)len;
        float rate = (float)len / ((float)n16 * spb);
        if (st.slice != was_slice) { was_slice = st.slice; held_pos = 0.0f; }
        if (fx != was_fx) { was_fx = fx; roll_start = (uint32_t)(pos / slice) * (uint32_t)slice; held_pos = 0.0f; }
        if (st.slice >= 0) {
            float ll = slice * (float)st.slen * 0.5f;
            pos = (float)st.slice * slice + held_pos;
            held_pos += rate * fm_exp2f((float)st.spitch / 12.0f);
            if (held_pos >= ll * 2.0f) held_pos = 0.0f;
        }
        float ll = 0.0f;
        if (fx & 1u << FX_R8) ll = slice;
        if (fx & 1u << FX_R16) ll = slice / 2.0f;
        if (fx & 1u << FX_R32) ll = slice / 4.0f;
        if (fx & 1u << FX_FRZ) ll = slice / 8.0f;
        if (ll > 0.0f) {
            pos = (float)(st.slice >= 0 ? (uint32_t)st.slice * (uint32_t)slice : roll_start) + held_pos;
            if (st.slice < 0) held_pos += rate;
            else held_pos += 0.0f;
            while (held_pos >= ll) held_pos -= ll;
        }
        if (fx & 1u << FX_HLF) { held_pos += st.slice < 0 && ll == 0.0f ? rate * 0.5f : 0.0f; if (ll == 0.0f && st.slice < 0) pos = (float)roll_start + held_pos; }
        if (fx & 1u << FX_REV) {
            float base = (float)(uint32_t)(pos / slice) * slice;
            pos = base + slice - 1.0f - (pos - base);
        }
        if (fx & 1u << FX_STOP) {                  /* il disco che si ferma */
            tape *= 0.99985f;
            held_pos += st.slice < 0 && ll == 0.0f ? rate * tape : 0.0f;
            if (st.slice < 0 && ll == 0.0f) pos = (float)roll_start + held_pos;
        } else
            tape = 1.0f;
        b = brk_at(pos) * ((fx & 1u << FX_STOP) ? tape : 1.0f);
        if (fx & 1u << FX_GATE) {
            float ph = (float)((uint32_t)song >> 7) / 16777216.0f;   /* fase di mezzo sedicesimo */
            if (ph > 0.5f) b = 0.0f;
        }
    }
    lp1 += (b - lp1) * 0.12f;
    hp1 += (b - hp1) * 0.3f;
    if (fx & 1u << FX_LPF) b = lp1;
    if (fx & 1u << FX_HPF) b -= hp1;
    uint32_t dly = (uint32_t)(spb * 3.0f);
    if (dly > 8191u) dly = 8191u;
    float e = FROM16(echo[(ei - dly) & 8191u]);
    echo[ei & 8191u] = TO16(((fx & 1u << FX_ECHO) ? b : 0.0f) + e * 0.55f);
    ei++;
    b = (b + e * 0.7f) * (float)st.brk_vol * 0.009f;

    float pl = 0.0f, pr = 0.0f;
    for (int i = 0; i < NVOICES; i++) {
        voice_t *v = &vo[i];
        if (!v->on) continue;
        v->env += v->gate ? (1.0f - v->env) * 0.00009f : -v->env * 0.00006f;
        if (!v->gate && v->env < 0.002f) { v->on = 0; continue; }
        float s = v_read(v) * v->env;
        pl += s * v->l;
        pr += s * v->r;
    }
    static float fl, fr;
    float k = 0.04f + 0.0096f * (float)st.color * (st.filt < 50 ? (float)st.filt / 50.0f : 1.0f);
    fl += (pl - fl) * k;
    fr += (pr - fr) * k;
    float ab = fm_fabsf(b);
    duck_env += (ab - duck_env) * (ab > duck_env ? 0.01f : 0.0008f);
    float duck = 1.0f - clamp((int32_t)(duck_env * 1000.0f), 0, 450) * 0.001f;
    float g = (float)st.pad_vol * 0.0011f * duck;
    pl = fl * g;
    pr = fr * g;
    float fb = 0.70f + 0.0026f * (float)st.space, wet = 0.012f * (float)st.space;
    float wl = reverb(0, pl + b * 0.08f, fb), wr = reverb(1, pr + b * 0.08f, fb);
    float l = b + pl + wl * wet, r = b + pr + wr * wet;
    if (st.grain > 0) {                            /* meno bit: la grana */
        float q = 2048.0f - 19.0f * (float)st.grain;
        l = (float)(int32_t)(l * q) / q;
        r = (float)(int32_t)(r * q) / q;
    }
    *outl = l / (1.0f + 0.25f * fm_fabsf(l));
    *outr = r / (1.0f + 0.25f * fm_fabsf(r));
    if (st.playing) {
        uint32_t before = (uint32_t)(song >> 37);
        song += (uint32_t)(4294967296.0f / spb);
        if ((uint32_t)(song >> 37) != before && st.brk_next != st.brk) brk_load(st.brk_next);
    }
}
