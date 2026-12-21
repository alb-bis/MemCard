/* SPDX-License-Identifier: MPL-2.0 */
/* MemCard FX page: 26 effects and 4 amounts, separately for the break and the pads. Runs at 22050 Hz.
 * The layout follows Nightporter's FX menu. Inserts in series on each target; reverb and delay are sends.
 * With everything off the sound goes through unchanged. */

enum { T_BREAK, T_PAD, T_BASS, T_SHOT, NT };   /* SHOT: the black keys' effects and voices */
enum { FX_CHORUS, FX_FLANGER, FX_PHASER, FX_DRIVE, FX_CRUSH, FX_REVERB, FX_DELAY, FX_LOWPASS, FX_HIPASS,
       FX_GATE8, FX_GATE16, FX_PUMP, FX_TREMOLO, FX_AUTOPAN, FX_VIBRATO, FX_WAH, FX_SWEEP, FX_FREEZE, FX_CYMBAL,
       FX_RADIO, FX_ROLL8, FX_ROLL16, FX_REVERSE, FX_TAPESTOP, FX_GATE3, FX_MUTE, NFX };
enum { AM_CHORUS, AM_REVERB, AM_DELAY, AM_DRIVE, NAM };

static volatile uint32_t fx_mask[NT];
static volatile uint8_t fx_am[NT][NAM] = {{0, 50, 0, 0}, {0, 50, 0, 0}, {0, 0, 0, 0}, {0, 50, 0, 0}};   /* reverb 50 = the normal send */
static float fxg[NT][NFX];                  /* each effect fades in and out (no clicks) */
static float fx_rv[NT] = {1.0f, 1.0f, 0.0f, 1.0f}, fx_dl[NT], fx_dr[NT];
static float fx_act[NT];                         /* what fx_process needs to know to stand aside */

#define CH_N 1024                           /* chorus and vibrato */
#define FL_N 256                            /* flanger */
#define RB_N 4096                           /* rolls, reverse, tape stop: 0.37 s at 11025 Hz */
#define RB_MAX (2 * RB_N - 4)               /* the same, in 22050 Hz samples */
/* the pool holds two targets' buffers; the other two live in ordinary RAM */
static int16_t ch_a[2][CH_N] PLAT_POOL, ch_b[NT - 2][CH_N];
static float fl_a[2][FL_N] PLAT_POOL, fl_b[NT - 2][FL_N];
static int16_t rb_a[2][RB_N] PLAT_POOL, rb_b[NT - 2][RB_N];
static int16_t *const fx_ch[NT] = {ch_a[0], ch_a[1], ch_b[0], ch_b[1]};
static float *const fx_fl[NT] = {fl_a[0], fl_a[1], fl_b[0], fl_b[1]};
static int16_t *const fx_rb[NT] = {rb_a[0], rb_a[1], rb_b[0], rb_b[1]};

typedef struct {
    float ap[2][4], lp[2], lp2[2], hp[2], hp2[2], hold[2], svl[2], svb[2], sw[2], sw2[2], ra[2], ra2[2];
    float ph, fl_ph, ch_ph, vib, trem, lag, vel, keep;
    int cnt, chw, flw, rbw, pos, half;
} fxs_t;
static fxs_t fxs[NT];

#define FRAC(x) ((x) - (float)(int)(x))
static float flush(float x) { return x > -1e-15f && x < 1e-15f ? 0.0f : x; }
static void wrap1(float *p, float d) { *p += d; if (*p >= 1.0f) *p -= 1.0f; }

static void fx_ramp(void)
{
    static uint32_t n;
    if (n++ & 31u) return;                   /* every 32 samples is enough (the coefficients below are four times those of every 8) */
    for (int i = 0; i < NT; i++) {
        uint32_t m = fx_mask[i];
        for (int e = 0; e < NFX; e++)
            fxg[i][e] = flush(fxg[i][e] + ((float)(m >> e & 1u) - fxg[i][e]) * 0.092f);
        float rv = (float)fx_am[i][AM_REVERB] * 0.02f, dl = (float)fx_am[i][AM_DELAY] * 0.007f;
        float dr = (float)fx_am[i][AM_DRIVE] * 0.01f;
        rv += (3.0f - rv) * fxg[i][FX_REVERB];
        if (dl < 0.7f * fxg[i][FX_DELAY]) dl = 0.7f * fxg[i][FX_DELAY];
        if (dr < 0.7f * fxg[i][FX_DRIVE]) dr = 0.7f * fxg[i][FX_DRIVE];
        fx_rv[i] += (rv - fx_rv[i]) * 0.063f;
        fx_dl[i] = flush(fx_dl[i] + (dl - fx_dl[i]) * 0.092f);
        fx_dr[i] = flush(fx_dr[i] + (dr - fx_dr[i]) * 0.092f);
        float act = fx_dr[i];
        for (int e = 0; e < NFX; e++)
            if (e != FX_REVERB && e != FX_DELAY && e != FX_FREEZE) act += fxg[i][e];
        fx_act[i] = act;
    }
}

static float ch_read(int i, float back)      /* "back" samples ago, from the chorus buffer */
{
    float p = (float)fxs[i].chw - back + (float)CH_N;
    int k = (int)p;
    float f = p - (float)k, a = (float)fx_ch[i][k & (CH_N - 1)], b = (float)fx_ch[i][(k + 1) & (CH_N - 1)];
    return (a + (b - a) * f) * (1.0f / 16000.0f);
}

static float rb_read(int i, float back)      /* "back" 22050 Hz samples ago, from the half-rate buffer */
{
    float p = (float)fxs[i].rbw - back * 0.5f + (float)(2 * RB_N);
    int k = (int)p;
    float f = p - (float)k, a = (float)fx_rb[i][(k - 1) & (RB_N - 1)], b = (float)fx_rb[i][k & (RB_N - 1)];
    return (a + (b - a) * f) * (1.0f / 16000.0f);
}

/* one stereo sample of target i; t16 = position in sixteenths (0..16, with fraction), spb = samples per sixteenth */
static void fx_process_full(int i, float *l, float *r, float t16, float spb)
{
    float *g = fxg[i], x[2], y, mono = 0.5f * (*l + *r);
    fxs_t *s = &fxs[i];
    int roll = g[FX_ROLL8] > 0.5f || g[FX_ROLL16] > 0.5f || g[FX_REVERSE] > 0.5f;

    /* always record, so that rolls and the rest already have sound behind them */
    if (g[FX_VIBRATO] > 0.001f || fx_act[i] > 0.001f || fx_am[i][AM_CHORUS] || g[FX_CHORUS] > 0.001f) {          /* the short history only when something reads it */
        fx_ch[i][s->chw] = (int16_t)(clamp((int32_t)(mono * 16000.0f), -32767, 32767));
        s->chw = (s->chw + 1) & (CH_N - 1);
    }
    if (!roll) {
        if (s->half ^= 1) s->keep = mono;
        else {
            fx_rb[i][s->rbw] = (int16_t)(clamp((int32_t)((mono + s->keep) * 8000.0f), -32767, 32767));
            s->rbw = (s->rbw + 1) & (RB_N - 1);
        }
    }

    float active = fx_act[i];
    float chorus = (float)fx_am[i][AM_CHORUS] * 0.01f;
    chorus += (1.0f - chorus) * g[FX_CHORUS];
    if (active + chorus < 0.001f) {
        s->lag = 0.0f; s->vel = 1.0f; s->pos = 0;
        return;
    }
    x[0] = *l; x[1] = *r;

    if (g[FX_VIBRATO] > 0.001f) {
        wrap1(&s->vib, 5.5f / SR);
        y = ch_read(i, 70.0f + 55.0f * fm_sin_turns(s->vib));
        for (int c = 0; c < 2; c++) x[c] += g[FX_VIBRATO] * (y - x[c]);
    }
    if (roll) {                              /* rolls and reverse: the last piece, repeated in time */
        int n = (int)(g[FX_ROLL16] > 0.5f ? spb : 2.0f * spb);
        if (n > RB_MAX) n = RB_MAX;
        if (s->pos >= n) s->pos = 0;
        float e = fm_clampf((float)s->pos * (1.0f / 64.0f), 0.0f, 1.0f) *
                  fm_clampf((float)(n - s->pos) * (1.0f / 64.0f), 0.0f, 1.0f);
        x[0] = x[1] = rb_read(i, g[FX_REVERSE] > 0.5f ? (float)(s->pos + 1) : (float)(n - s->pos)) * e;
        s->pos++;
    } else
        s->pos = 0;
    if (g[FX_TAPESTOP] > 0.001f) {           /* the tape slows down and stops in 0.7 s */
        s->vel = fm_clampf(s->vel - 1.0f / (0.7f * SR), 0.0f, 1.0f);
        s->lag = fm_clampf(s->lag + 1.0f - s->vel, 0.0f, (float)RB_MAX);
        y = rb_read(i, s->lag + 2.0f) * fm_clampf(s->vel * 6.0f, 0.0f, 1.0f);
        for (int c = 0; c < 2; c++) x[c] += g[FX_TAPESTOP] * (y - x[c]);
    } else {
        s->lag = 0.0f; s->vel = 1.0f;
    }

    for (int c = 0; c < 2; c++) {
        if (fx_dr[i] > 0.001f) x[c] += fx_dr[i] * (fm_tanhf(x[c] * 9.0f) * 0.3f - x[c]);
        if (g[FX_CRUSH] > 0.001f) {          /* fewer bits, fewer samples */
            if (s->cnt == 0) s->hold[c] = (float)(int)(x[c] * 20.0f) * 0.05f;
            x[c] += g[FX_CRUSH] * (s->hold[c] - x[c]);
        }
        if (g[FX_PHASER] > 0.001f) {
            float a = 0.55f + 0.38f * fm_sin_turns(s->ph);
            y = x[c];
            for (int j = 0; j < 4; j++) {
                float o = s->ap[c][j] - a * y;
                s->ap[c][j] = flush(y + a * o);
                y = o;
            }
            x[c] += g[FX_PHASER] * ((x[c] + y) * 0.6f - x[c]);
        }
    }
    s->cnt = s->cnt >= 4 ? 0 : s->cnt + 1;
    wrap1(&s->ph, 0.35f / SR);
    if (g[FX_FLANGER] > 0.001f) {
        float p = (float)s->flw - (45.0f + 38.0f * fm_sin_turns(s->fl_ph)) + (float)FL_N;
        int k = (int)p;
        float f = p - (float)k, a = fx_fl[i][k & (FL_N - 1)], z = a + (fx_fl[i][(k + 1) & (FL_N - 1)] - a) * f;
        fx_fl[i][s->flw] = flush(0.5f * (x[0] + x[1]) + 0.65f * z);
        s->flw = (s->flw + 1) & (FL_N - 1);
        for (int c = 0; c < 2; c++) x[c] += g[FX_FLANGER] * ((x[c] + z) * 0.65f - x[c]);
        wrap1(&s->fl_ph, 0.22f / SR);
    }
    for (int c = 0; c < 2; c++) {
        s->lp[c] = flush(s->lp[c] + (x[c] - s->lp[c]) * 0.11f);
        s->lp2[c] = flush(s->lp2[c] + (s->lp[c] - s->lp2[c]) * 0.11f);
        x[c] += g[FX_LOWPASS] * (s->lp2[c] - x[c]);
        s->hp[c] = flush(s->hp[c] + (x[c] - s->hp[c]) * 0.11f);
        y = x[c] - s->hp[c];
        s->hp2[c] = flush(s->hp2[c] + (y - s->hp2[c]) * 0.11f);
        x[c] += g[FX_HIPASS] * (2.6f * (y - s->hp2[c]) - x[c]);
        if (g[FX_RADIO] > 0.001f) {          /* a small radio: mids only, pushed */
            s->ra[c] = flush(s->ra[c] + (x[c] - s->ra[c]) * 0.15f);
            s->ra2[c] = flush(s->ra2[c] + (x[c] - s->ra2[c]) * 0.5f);
            y = fm_tanhf((s->ra2[c] - s->ra[c]) * 10.0f) * 0.55f;
            x[c] += g[FX_RADIO] * (y - x[c]);
        }
        if (g[FX_WAH] > 0.001f) {            /* a band-pass that sweeps on every beat */
            float f = 0.09f + 0.45f * (0.5f - 0.5f * fm_sin_turns(FRAC(t16 * 0.25f) + 0.25f));
            s->svl[c] = flush(s->svl[c] + f * s->svb[c]);
            s->svb[c] = flush(s->svb[c] + f * (x[c] - s->svl[c] - 0.25f * s->svb[c]));
            x[c] += g[FX_WAH] * (s->svb[c] * 1.6f - x[c]);
        }
        if (g[FX_SWEEP] > 0.001f) {          /* a filter closing and opening over one bar */
            float tr = fm_fabsf(t16 * 0.125f - 1.0f), f = 0.02f + 0.55f * tr * tr;
            s->sw[c] = flush(s->sw[c] + (x[c] - s->sw[c]) * f);
            s->sw2[c] = flush(s->sw2[c] + (s->sw[c] - s->sw2[c]) * f);
            x[c] += g[FX_SWEEP] * (s->sw2[c] - x[c]);
        }
    }

    float gate = 1.0f, e;
    {   /* in time: gates open on the first half, pump ducks on every beat and comes back */
        float f8 = FRAC(t16 * 0.5f), f16 = FRAC(t16), fb = FRAC(t16 * 0.25f), f3 = FRAC(t16 * (1.0f / 3.0f));
        e = fm_clampf((0.5f - f8) * 30.0f, 0.0f, 1.0f) * fm_clampf(f8 * 60.0f, 0.0f, 1.0f);
        gate *= 1.0f + g[FX_GATE8] * (e - 1.0f);
        e = fm_clampf((0.55f - f16) * 16.0f, 0.0f, 1.0f) * fm_clampf(f16 * 30.0f, 0.0f, 1.0f);
        gate *= 1.0f + g[FX_GATE16] * (e - 1.0f);
        e = fm_clampf(fb * 1.6f, 0.0f, 1.0f);
        gate *= 1.0f + g[FX_PUMP] * (0.1f + 0.9f * e * e - 1.0f);
        e = fm_clampf((0.45f - f3) * 30.0f, 0.0f, 1.0f) * fm_clampf(f3 * 60.0f, 0.0f, 1.0f);
        gate *= 1.0f + g[FX_GATE3] * (e - 1.0f);
        gate *= 1.0f - g[FX_MUTE];
    }
    wrap1(&s->trem, 6.0f / SR);
    gate *= 1.0f - g[FX_TREMOLO] * (0.45f + 0.45f * fm_sin_turns(s->trem));
    y = g[FX_AUTOPAN] * 0.9f * fm_sin_turns(FRAC(t16 * 0.25f));
    x[0] *= gate * (1.0f + y);
    x[1] *= gate * (1.0f - y);

    if (chorus > 0.001f) {
        wrap1(&s->ch_ph, 0.6f / SR);
        for (int c = 0; c < 2; c++) {
            float d = (9.0f + 3.0f * fm_sin_turns(s->ch_ph + (c ? 0.25f : 0.0f))) * (SR / 1000.0f);
            x[c] = (x[c] + chorus * ch_read(i, d) * gate) / (1.0f + chorus * 0.5f);
        }
    }
    *l = x[0]; *r = x[1];
}

/* the common case, a track with nothing on it, costs only the half-rate record that rolls and the rest read later */
static void fx_process(int i, float *l, float *r, float t16, float spb)
{
    float *g = fxg[i];
    float chorus = (float)fx_am[i][AM_CHORUS] * 0.01f;
    chorus += (1.0f - chorus) * g[FX_CHORUS];
    if (fx_act[i] + chorus < 0.001f && g[FX_VIBRATO] <= 0.001f && !(g[FX_ROLL8] > 0.5f || g[FX_ROLL16] > 0.5f || g[FX_REVERSE] > 0.5f)) {
        fxs_t *s = &fxs[i]; float mono = 0.5f * (*l + *r);
        if (s->half ^= 1) s->keep = mono;
        else { fx_rb[i][s->rbw] = (int16_t)(clamp((int32_t)((mono + s->keep) * 8000.0f), -32767, 32767)); s->rbw = (s->rbw + 1) & (RB_N - 1); }
        s->lag = 0.0f; s->vel = 1.0f; s->pos = 0;
        return;
    }
    fx_process_full(i, l, r, t16, spb);
}
