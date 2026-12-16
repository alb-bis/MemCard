/* SPDX-License-Identifier: MPL-2.0 */
/* MemCard audio engine: sliced breaks, pad chords, scenes, reverb. Computes at 22050 Hz, outputs at 44100 Hz. */
#include "fastmath.h"
#include "samples.h"

#define SR 22050.0f
#define NSTEPS 8                                 /* two bars each: 16 bars */
#define NVOICES 20
#include "fx.h"
#define INTRO_CUT_S 5.4f

/* ---- IMA ADPCM ---- */
static const int16_t AD_STEP[89] = {7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,
    118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,
    1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,
    15289,16818,18500,20350,22385,24623,27086,29794,32767};
typedef struct { int32_t pred, idx; uint32_t pos; } adpcm_t;
static inline __attribute__((always_inline)) int32_t ad_next(adpcm_t *a, const uint8_t *d)
{
    uint32_t c = (d[a->pos >> 1] >> (4u * (a->pos & 1u))) & 15u;
    int32_t s = AD_STEP[a->idx], df = s >> 3;
    if (c & 4u) df += s;
    if (c & 2u) df += s >> 1;
    if (c & 1u) df += s >> 2;
    int32_t p = (c & 8u) ? a->pred - df : a->pred + df, i = a->idx + ((c & 7u) < 4u ? -1 : (int32_t)((c & 7u) - 3u) * 2);
    a->pred = p < -32768 ? -32768 : p > 32767 ? 32767 : p;
    a->idx = i < 0 ? 0 : i > 88 ? 88 : i;
    a->pos++;
    return a->pred;
}

/* ---- state ---- */
#include "userbrk.h"
#define NALL (NBREAKS + USLOTS)              /* one scene per break: the built-in ones, then the user slots */
enum { CH_M7, NCHTYPES = 14 };        /* m7: where every scene starts */

typedef struct {
    int8_t prog[NSTEPS];                     /* chord degree of each step, -1 empty */
    uint8_t type[NSTEPS];                    /* chord type of each step */
    int8_t acc[NSTEPS];                      /* -1 flat, 0, 1 sharp */
    uint8_t ltype;                           /* chord type of the white keys */
    uint8_t space;
    uint16_t bpm;                            /* 0 = the break's own tempo */
} scene_t;
static scene_t scene[NALL];

/* the tracker: two bars, 32 sixteenths, played again at every step. A written row replaces what the engine would do on it; an
 * empty one (TRK_NONE) leaves it. break: the slice (0..15); bass: the note, in semitones from the chord's root, held to the next
 * written row; pad: the chord, in scale degrees from the step's own, from that row to the next written one */
#define TRK_ROWS 32
#define TRK_NONE 127
typedef struct { int8_t brk[TRK_ROWS], bas[TRK_ROWS], pad[TRK_ROWS]; } trk_t;
static trk_t trk[NALL];

static struct {
    volatile uint8_t playing, scn, scn_next;
    volatile uint8_t seq_on;             /* the pad sequence: off until SEQ is pressed on its page */
    volatile float bpm;
    volatile int8_t slice;               /* white key held on BREAK, -1 none */
    volatile uint8_t pad;                /* the pad sound */
    volatile int8_t shot;                /* a one-shot asked for, -1 none */
    volatile uint8_t brk_vol, pad_vol, color, motion, space;   /* 0..100 */
    volatile uint8_t djf[4];             /* DJ filters (SEL: break and pads): 50 off, below low-pass, above high-pass */
    volatile int32_t audition;           /* chord held by hand: degree | type << 8, -1 none */
    volatile uint8_t restart;
    volatile uint8_t intro;              /* the intro is on */
    volatile int8_t oct;                 /* the pads' octave: -1..1 */
    volatile uint8_t vary;               /* ALGORITHM: how much the break is shuffled, 0..100 */
    volatile uint8_t rec;                /* what is played by hand goes into the loop */
    volatile int8_t keyv;                /* the key voice chosen on the PAD & KEYS page (-1: a pad) */
    volatile uint8_t arp;                /* the keys' arpeggiator: 0 off, 1 eighths, 2 sixteenths, 3 thirty-seconds */
} st;

/* the pad's shape (ENV) and movement (LFO), 0..100. 50: as the preset has it; SWEEP: 0 is off */
enum { SH_ATT, SH_REL, SH_TONE, SH_PUMP, SH_WOB, SH_TREM, SH_RATE, SH_SWEEP, NSHAPE };
static volatile uint8_t shape[NSHAPE] = {50, 50, 50, 50, 50, 50, 50, 0};
static void shape_reset(void) { for (int i = 0; i < NSHAPE; i++) shape[i] = i == SH_SWEEP ? 0 : 50; }


/* how each white key loops its slice */
enum { KM_LOOP, KM_PINGPONG, KM_REVERSE, KM_ONESHOT, NKMODE };
typedef struct { uint8_t len; int8_t pitch; uint8_t mode, decay; } keyset_t;
static keyset_t kset[16];
static uint64_t song;                    /* in sixteenths, 32.32 (no doubles on the FM-1) */

/* ---- the recorded loop: 2, 4, 8 or 16 bars of sixteenths (SEL + REC), played over the break while the transport runs ---- */
#define NLOOP 256                                /* the longest: 16 bars */
static volatile uint8_t loop_bars = 16;          /* the length in use; the loop starts where the take began (loop_org) */
static volatile int32_t loop_org;
#define LOOPLEN ((int32_t)loop_bars * 16)
static int32_t loop_pos(void) { int32_t p = ((int32_t)(uint32_t)(song >> 32) - loop_org) % LOOPLEN; return p < 0 ? p + LOOPLEN : p; }
#define NLAY 2                                   /* chords recorded with different pads sound together: two layers a row */
static struct { int8_t slice, shot; int16_t chord[NLAY]; uint8_t pad[NLAY]; } loop[NLOOP];    /* a chord keeps the pad it was played with */
static volatile uint32_t loop_n;         /* events written since the last clear: 0 = empty */
static int32_t loop_at = -1, loop_skip = -1;
static volatile int8_t loop_slice = -1;  /* the slice the loop is holding now */
static void loop_clear(void)
{
    for (int i = 0; i < NLOOP; i++) {
        loop[i].slice = -1; loop[i].shot = -1;
        for (int k = 0; k < NLAY; k++) { loop[i].chord[k] = -1; loop[i].pad[k] = 0; }
    }
    loop_n = 0;
    loop_slice = -1;
}
#define PCM_MAX (USER_MAX > BRK_MAX ? USER_MAX : BRK_MAX)
static int16_t brk_pcm[PCM_MAX] PLAT_POOL;
static volatile uint32_t brk_len = 16;
static uint32_t brk_size(uint32_t i) { return i < NBREAKS ? BREAKS[i].len : user_len(i - NBREAKS); }
static float held_pos, duck_env;
static int32_t was_slice = -1;

static uint32_t brk_steps_of(uint32_t i, uint32_t len)       /* user loops under 2 s are one bar */
{
    return i < NBREAKS ? BREAKS[i].steps : len < 44100u ? 16u : 32u;
}
static volatile uint32_t brk_n16 = 32;

/* the break is decoded a few samples per frame, well ahead of the playhead: no stall on a scene change */
static struct { const uint8_t *d; adpcm_t a; volatile uint32_t k, n; } ld;
static void brk_decode(uint32_t count)
{
    while (count-- && ld.k < ld.n) brk_pcm[ld.k++] = (int16_t)ad_next(&ld.a, ld.d);
}

static void brk_load(uint32_t i, int now)
{
    uint32_t n = brk_size(i);
    ld.n = 0;
    ld.d = i < NBREAKS ? BREAKS[i].d : plat_data(uslot(i - NBREAKS)) + 8;
    ld.a = (adpcm_t){0, 0, 0};
    ld.k = 0;
    brk_len = 16;                        /* audio may run while we decode: always stay inside the buffer */
    ld.n = n;
    if (now) brk_decode(n);
    brk_len = n;
    brk_n16 = brk_steps_of(i, n);
}


static void scene_enter(uint32_t i, int now)
{
    if (!brk_size(i)) i = 0;
    st.scn = st.scn_next = (uint8_t)i;
    brk_load(i, now);
    uint32_t len = brk_len;
    int32_t native = (int32_t)((float)brk_n16 * SR * 15.0f / (float)len + 0.5f);
    if (i == 2u) native = 140;           /* VENUS (a 120 BPM loop) starts at 140 */
    if (st.bpm < 1.0f) st.bpm = (float)clamp(native, 80, 220);       /* the tempo and the space are ours, not the break's: a new break keeps them */
}

static void scenes_init(void)
{
    /* degrees in D minor: 0 = D, 1 = E, 2 = F, 3 = G, 4 = A, 5 = Bb, 6 = C. Each step is {degree, type, accidental}; types
     * 0 m7, 12 maj. The rounds follow one shape: tonic, a major chord a tone or two below, a minor chord of a foreign root,
     * back to the tonic, the same major chord again, then a fourth or sixth, and a minor chord that slips down by a semitone. */
    static const int8_t prog[6][NSTEPS][3] = {
        {{0, 0, 0}, {6, 12, 0}, {3, 0, -1}, {0, 0, 0}, {6, 12, 0}, {3, 0, 0}, {4, 0, 0}, {4, 0, -1}},
        {{0, 0, 0}, {6, 12, 0}, {6, 0, -1}, {0, 0, 0}, {6, 12, 0}, {3, 0, 0}, {1, 0, 0}, {1, 0, -1}},
        {{0, 0, 0}, {5, 12, 0}, {3, 0, 0}, {0, 0, 0}, {5, 12, 0}, {1, 0, 0}, {6, 0, 0}, {6, 0, 1}},
        {{0, 0, 0}, {6, 12, 0}, {4, 12, -1}, {0, 0, 0}, {6, 12, 0}, {3, 0, 0}, {3, 0, -1}, {2, 0, 0}},
        {{0, 0, 0}, {2, 12, 0}, {1, 12, -1}, {0, 0, 0}, {6, 12, 0}, {5, 0, 0}, {4, 0, 0}, {4, 0, -1}},
        {{0, 0, 0}, {3, 12, 0}, {4, 0, -1}, {0, 0, 0}, {3, 12, 0}, {5, 0, 0}, {4, 0, 0}, {4, 0, -1}},
    };
    static const uint8_t space[6] = {60, 75, 45, 85, 65, 55};
    for (uint32_t i = 0; i < NALL; i++) {
        uint32_t k = i < NBREAKS ? i : (i - NBREAKS) % 5u;      /* each break its own round; the user slots take the first five in turn */
        for (int n = 0; n < NSTEPS; n++) {
            scene[i].prog[n] = prog[k][n][0];
            scene[i].type[n] = (uint8_t)prog[k][n][1];
            scene[i].acc[n] = prog[k][n][2];
        }
        scene[i].ltype = CH_M7;
        scene[i].space = space[k];
        scene[i].bpm = 0;
        memset(&trk[i], TRK_NONE, sizeof trk[i]);
    }
}

/* ---- pad presets, each made from the five pad samples and two tiny waves computed at start-up: each side of a voice
 * pair takes its own source, so a blend costs no extra voice ---- */
enum { W_SOFT, W_CHOIR, S_DREAM, S_CREAM, S_AIR, S_GLASS, S_CFVA, NSRC };   /* all of them waves, none a sample */
#define NWAVE 2
#define NSYN 5
#define NMIP 3
#define NHARM 44
#define WLEN 512
#define SYN_MMAX 4
#define SYN_POOL (8 * 704)
#define WBASE 28.77f                         /* the note a wave plays at, one step a sample */
static int16_t waves[NWAVE][WLEN] PLAT_POOL;
static int16_t synpool[SYN_POOL] PLAT_POOL;         /* the tables: three bands each, a few cycles long for the sources that need it */
static uint16_t syn_off[NSYN][NMIP];     /* each source three times, with 44, 18 and 7 harmonics: no aliasing */
#ifndef SYN_GRAIN
#define SYN_GRAIN 1                           /* the quantisation grain of the 4-bit samples the tables replace (SNR 20-30 dB) */
#endif
static const float SYNQ[NSYN] = {0.066f, 0.068f, 0.095f, 0.030f, 0.049f};   /* its level against the voice (measured) */
static float syn_ng[NSYN];
static const float SYNU[NSYN] = {1.008f, 1.008f, 1.016f, 1.006f, 1.008f};    /* the second oscillator's offset, per source: AIR's partials are the farthest from whole multiples */
static const float SYNW[NSYN] = {0.007f, 0.007f, 0.011f, 0.006f, 0.007f};    /* and how far each wanders */
static float syn_g[NSYN];                            /* loudness of a table as the sample it replaces */
static const uint8_t SYNB[NSYN] = {57, 69, 56, 64, 59};   /* the note each sample was recorded at: where the voicing tops out */
/* the harmonics of the five sources, measured on the old samples (sketch/gen_syn.py); SYNR their loudness there */
static const uint8_t SYNM[5] = {1,1,2,2,2};   /* cycles in each table */
static const uint16_t SYNO[6] = {0,44,88,176,264,352};   /* where each source's harmonics start in SYNH */
static const uint8_t SYNH[352] = {255,74,46,41,31,25,24,19,18,17,14,14,13,11,11,27,15,9,15,28,17,16,21,11,5,5,5,4,14,24,22,10,3,3,3,6,8,7,3,5,14,16,12,3,255,113,170,129,174,181,126,116,50,35,26,23,14,11,8,8,6,5,4,4,4,3,2,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,255,0,159,0,139,0,40,0,21,0,146,0,78,0,146,0,164,0,30,2,96,18,69,4,28,20,31,17,35,10,70,24,26,19,80,22,63,54,53,40,69,60,33,60,108,54,91,48,58,36,19,36,70,28,13,33,26,31,29,25,17,27,43,25,24,20,36,28,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,255,1,77,2,47,5,55,6,22,4,11,3,12,5,18,25,27,8,11,4,4,2,3,3,6,6,8,10,9,5,4,2,3,2,2,1,2,2,4,3,5,3,2,2,2,2,5,2,2,1,1,1,2,2,1,1,1,1,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,198,24,210,28,118,13,255,16,91,13,22,4,15,2,8,3,27,8,24,5,19,4,7,2,9,6,18,8,14,7,5,2,3,2,5,3,5,4,7,4,6,4,8,6,12,7,7,5,11,7,8,6,7,6,6,6,6,5,6,7,8,10,8,7,7,7,5,5,4,3,3,3,3,2,3,2,4,3,3,2,3,2,3,3,3,3,2};
static const float SYNR[5] = {8457.8f, 6098.3f, 6514.1f, 8785.1f, 4265.8f};

static void syn_init(void);
static void waves_init(void)
{
    syn_init();
    static const float H[NWAVE][10] = {                      /* harmonics 1..10 */
        {1.0f, 0.42f, 0.22f, 0.13f, 0.08f, 0.05f, 0.03f, 0.02f},
        {0.7f, 0.5f, 0.6f, 0.12f, 0.08f, 0.1f, 0.3f, 0.28f, 0.1f},
    };
    for (int w = 0; w < NWAVE; w++) {
        float peak = 0.001f;
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < WLEN; i++) {
                float v = 0.0f;
                for (int h = 0; h < 10; h++)
                    v += H[w][h] * fm_sin_turns(FRAC((float)(i * (h + 1)) / (float)WLEN + 0.13f * (float)(h * h)));
                if (!pass) { if (fm_fabsf(v) > peak) peak = fm_fabsf(v); }
                else waves[w][i] = (int16_t)(v / peak * 17000.0f);
            }
    }
}
static const uint8_t SYN_HMAX[NMIP] = {NHARM, 18, 7};          /* harmonics of each band's table */
static const uint16_t SYN_CL[NMIP] = {512, 128, 64};           /* samples in a cycle of it: the upper bands have few harmonics, a short cycle is enough */
static float syn_sum(int s, int m, uint32_t i)                  /* one point of a table: its harmonics (and, with SYNM > 1, the ones between) */
{
    const uint8_t *H = SYNH + SYNO[s];
    const uint32_t TL = (uint32_t)SYN_CL[m] * SYNM[s];
    float v = 0.0f;
    for (int h = 0; h < SYN_HMAX[m] * (int)SYNM[s]; h++)
        if (H[h]) v += (float)H[h] * fm_sin_turns(FRAC((float)(i * (uint32_t)(h + 1) % TL) / (float)TL + 0.13f * (float)(h * h) + 0.31f * (float)(s * h)));
    return v;
}
static void syn_init(void)
{
    uint32_t at = 0;
    for (int s = 0; s < NSYN; s++) {
        float scale = 1.0f;
        for (int m = 0; m < NMIP; m++) {
            const uint32_t TL = (uint32_t)SYN_CL[m] * SYNM[s];
            syn_off[s][m] = (uint16_t)at;
            if (!m) {                                   /* the first band sets the scale (its peak) and the loudness, for all three */
                float peak = 0.001f, acc = 0.0f;
                for (uint32_t i = 0; i < TL; i++) { float a = fm_fabsf(syn_sum(s, 0, i)); if (a > peak) peak = a; }
                scale = 30000.0f / peak;
                for (uint32_t i = 0; i < TL; i++) { float v = syn_sum(s, 0, i) * scale; acc += v * v; }
                syn_g[s] = SYNR[s] / fm_sqrtf(acc / (float)TL);
                syn_ng[s] = SYN_GRAIN ? SYNR[s] / syn_g[s] * SYNQ[s] * 1.732f : 0.0f;
            }
            for (uint32_t i = 0; i < TL; i++)
                synpool[at + i] = (int16_t)clamp((int32_t)(syn_sum(s, m, i) * scale), -32767, 32767);
            at += TL;
        }
    }
}
typedef struct {
    const char *name;
    uint8_t a, b;                            /* the source of each side */
    int8_t up;                               /* semitones on top of the second side */
    float wide, att, rel, tone, vib, trem, hz, gain;
    float bal;                               /* loudness of the second side against the first (0: the same) */
} preset_t;
#define ATT 0.00009f
#define REL 0.00006f
static const preset_t PRE[] = {
    /* name        a         b        up  wide  attack    release   tone   vib     trem  Hz    gain */
    {"CLOUD",       S_AIR,    S_GLASS, 12, 1.2f, 0.00004f, 0.00003f, 1.4f,  0.0f,   0.0f, 0.0f, 1.01f, 0.83f},
    {"MOSS",     S_CREAM,  W_SOFT,   0, 1.0f, ATT,      REL,      0.45f, 0.0f,   0.0f, 0.0f, 1.75f, 0.93f},
    {"LAGOON",     S_DREAM,  S_CREAM,  0, 2.5f, 0.00006f, 0.00004f, 0.7f,  0.004f, 0.0f, 0.35f, 0.76f, 0.98f},
    {"BREEZE",   W_CHOIR,  S_AIR,    0, 1.8f, 0.00007f, 0.00005f, 0.9f,  0.005f, 0.0f, 4.6f, 0.76f, 1.18f},
    {"OCEAN",       S_CFVA,   S_DREAM,  0, 1.8f, 0.00002f, 0.00002f, 0.8f,  0.0f,   0.55f, 0.25f, 2.11f, 0.60f},
    {"MIST",        S_DREAM,  S_AIR,    0, 3.0f, 0.000025f,0.000025f,0.25f, 0.003f, 0.0f, 0.3f, 1.00f, 1.62f},
    {"DUNE",     W_SOFT,   W_SOFT,   0, 3.0f, 0.00005f, 0.00005f, 0.35f, 0.002f, 0.0f, 4.0f, 0.69f, 1.57f},
    {"CASCADE",       W_SOFT,   S_GLASS,  0, 2.2f, 0.0006f,  0.00008f, 1.3f,  0.0f,   0.2f, 2.0f, 0.54f, 1.26f},
    {"MOON",  S_CREAM,  S_GLASS, 12, 1.0f, 0.00005f, 0.00003f, 0.55f, 0.0f,   0.0f, 0.0f, 0.98f, 0.98f},
    {"MEADOW",    S_AIR,    S_CFVA,   7, 1.3f, 0.00005f, 0.00004f, 1.0f,  0.0f,   0.0f, 0.0f, 0.92f, 1.23f},
    {"SNOW",     S_GLASS,  S_AIR,  -12, 3.5f, 0.000018f,0.000018f,0.7f,  0.007f, 0.3f, 0.15f, 2.20f, 1.01f},
    {"RIVER",    S_GLASS,  S_CREAM,  0, 2.4f, 0.00006f, 0.00004f, 0.8f,  0.004f, 0.0f, 0.4f, 0.69f, 0.98f},
    {"RAIN",     S_CREAM,  S_CFVA,   0, 2.0f, ATT,      REL,      0.4f,  0.009f, 0.1f, 0.8f, 1.31f, 1.32f},
    {"LUMI",     W_SOFT,   W_SOFT,   0, 1.0f, ATT,      REL,      1.0f,  0.0f,   0.0f, 0.0f, 0.00f, 0.00f},   /* the voices are silent: cloud_frame is the sound */
    /* not in the list: the two the intro plays */
    {"GLASS",      S_GLASS,  S_GLASS,  0, 1.0f, ATT,      REL,      1.0f,  0.0f,   0.0f, 0.0f, 1.0f},
    {"AIR",        S_AIR,    S_AIR,    0, 1.0f, ATT,      REL,      1.0f,  0.0f,   0.0f, 0.0f, 1.0f},
};
#define NPRE 14u
#define PRE_LUMI 13u                             /* the ones PRESETS goes through */
#define PRE_GLASS NPRE
#define PRE_AIR (NPRE + 1u)
#define CUR_INST ((uint8_t)(st.keyv >= 0 ? NPRE + (uint32_t)st.keyv : (uint32_t)st.pad))     /* the sound chosen now: a pad, or NPRE + a key voice */
static float lfo_pos, vib_mul = 1.0f;

/* ---- pad voices ---- */
typedef struct {
    uint8_t on, gate, pad;
    float env, inc, frac, frac2, l, r;
    float att, rel, rel0, gain;                  /* rel0: its own pad's release, whatever pad is chosen now */
    const int16_t *tab;
    float tl, tsc; uint32_t mk;
    float gain_syn, ng, dph, drate, d1, d2, uni_r, wander;
    uint8_t dc;
    uint8_t uni;                             /* a second oscillator, three cents off: the slow beating of a real pad */
} voice_t;
static voice_t vo[NVOICES];
static uint32_t lcg = 12345u;

#ifndef SYN_UNI
#define SYN_UNI 1.008f                      /* the second oscillator, six cents off */
#endif
#ifndef SYN_DRIFT
#define SYN_DRIFT 0.007f                     /* each oscillator wanders by up to seven cents, slowly and on its own */
#endif
#define UNI SYN_UNI
static inline float w_at(const int16_t *w, float ph, uint32_t mk)
{
    uint32_t i = (uint32_t)ph & mk;
    float a = (float)w[i], b = (float)w[(i + 1u) & mk];
    return a + (b - a) * (ph - (float)(uint32_t)ph);
}
static uint32_t nrng = 2463534242u;
static float v_read(voice_t *v)
{
    if (!(v->dc++ & 15u)) {                  /* the wandering, worked out now and then */
        v->dph = FRAC(v->dph + v->drate * 16.0f);
        v->d1 = 1.0f + v->wander * fm_sin_turns(v->dph);
        v->d2 = 1.0f + v->wander * fm_sin_turns(FRAC(v->dph * 1.37f + 0.3f));
    }
    float step = v->inc * v->tsc * vib_mul;
    v->frac += step * v->d1;
    if (v->frac >= v->tl) v->frac -= v->tl;
    float s = w_at(v->tab, v->frac, v->mk);
    if (v->uni) {
        v->frac2 += step * v->uni_r * v->d2;
        if (v->frac2 >= v->tl) v->frac2 -= v->tl;
        s = 0.69f * (s + w_at(v->tab, v->frac2, v->mk));     /* two that drift apart add up to 3 dB less than one */
    }
    if (v->ng > 0.0f) {                      /* the grain */
        nrng ^= nrng << 13; nrng ^= nrng >> 17; nrng ^= nrng << 5;
        s += v->ng * (float)(int32_t)nrng * (1.0f / 2147483648.0f);
    }
    return s * (1.0f / 32768.0f);
}

/* D minor. The chord types are fixed shapes on the key's note */
static const int8_t SCALE[7] = {0, 2, 3, 5, 7, 8, 10};
/* a chord's key: degree | type << 8; bits 5 and 6 of the type: sharp, flat (a semitone up or down) */
#define CH_SHARP (32 << 8)
#define CH_FLAT (64 << 8)
static int32_t ch_acc(int32_t key) { return key & CH_SHARP ? 1 : key & CH_FLAT ? -1 : 0; }
static int32_t scale_note(int32_t deg) { return 50 + 12 * (deg / 7) + SCALE[deg % 7]; }

static const struct { const char *name; uint8_t n; int8_t iv[5]; } CHTYPE[NCHTYPES] = {
    {"m7", 4, {0, 3, 7, 10}},      {"M7", 4, {0, 4, 7, 11}},
    {"m9", 5, {0, 3, 7, 10, 14}},  {"M9", 5, {0, 4, 7, 11, 14}},
    {"7", 4, {0, 4, 7, 10}},       {"9", 5, {0, 4, 7, 10, 14}},
    {"sus2", 4, {0, 2, 7, 12}},    {"sus4", 4, {0, 5, 7, 12}},
    {"add9", 4, {0, 4, 7, 14}},    {"m11", 5, {0, 3, 7, 10, 17}},
    {"6", 4, {0, 4, 7, 9}},        {"m", 4, {0, 3, 7, 12}},
    {"maj", 4, {0, 4, 7, 12}},     {"m7b5", 4, {0, 3, 6, 10}},
};

static void chord_on(int32_t key, uint8_t pad, int layer)    /* degree | type << 8; < 0 = release; the second layer adds to the first */
{
    if (!layer) {
        for (int i = 0; i < NVOICES; i++) vo[i].gate = 0;
        for (int i = 0; i < NVOICES; i++)    /* a new chord: the old tails leave in a third of a second (the reverb
                                              * keeps them sounding), or twenty voices pile up */
            if (vo[i].on && vo[i].rel < 0.0006f) vo[i].rel = 0.0006f;
    }
    if (key < 0) return;
    int32_t deg = key & 255, type = (key >> 8) & 31, acc = ch_acc(key);
    /* the voicing: each tone goes to the octave nearest the last chord's middle, so the chords move by the smallest steps and
     * the notes stay in one window; a ninth or eleventh keeps off its neighbours by sitting an octave up */
    static float vcs[NLAY] = {55.0f, 55.0f};
    float vc = vcs[layer];
    int32_t vnote[6], np = CHTYPE[type].n, lo = (int32_t)vc - 6, sum = 0;
    for (int n = 0; n < np; n++) {
        int32_t pc = scale_note(deg) + acc + CHTYPE[type].iv[n];
        int32_t note = lo + (((pc - lo) % 12) + 12) % 12;
        if (note < 46) note += 12;
        for (int m = 0; m < n && CHTYPE[type].iv[n] >= 12; m++)      /* an extension: once up, away from the tone it would rub on */
            if (note - vnote[m] < 3 && vnote[m] - note < 3) { note += 12; break; }
        vnote[n] = note;
        sum += note;
    }
    vcs[layer] = vc = fm_clampf((float)sum / (float)np, 51.0f, 60.0f);
    for (int n = 0; n < np; n++) {
        int32_t note = vnote[n];
        const preset_t *p = &PRE[pad];
        float top = p->a >= S_DREAM ? (float)SYNB[p->a - S_DREAM] + 24.0f : 86.0f;
        if (p->up > 0) top -= (float)p->up;                 /* the higher side too */
        while ((float)(note + 12 * st.oct) > top) note -= 12;     /* too far up: thin, and dear to compute */
        for (int side = 0; side < 2; side++) {
            voice_t *v = 0;
            float low = 9.0f;
            for (int i = 0; i < NVOICES; i++) {            /* a free voice, or the quietest released one */
                if (!vo[i].on) { v = &vo[i]; break; }
                if (!vo[i].gate && vo[i].env < low) { low = vo[i].env; v = &vo[i]; }
            }
            if (!v) return;
            *v = (voice_t){0};
            v->on = v->gate = 1;
            v->pad = side ? p->b : p->a;
            float det = (side ? 1.0f : -1.0f) * (0.02f + 0.0012f * st.motion) * p->wide;
            int32_t at = note + 12 * st.oct + (side ? p->up : 0);
            v->inc = fm_exp2f(((float)at - WBASE + det) / 12.0f);
            if (v->pad >= S_DREAM) {                 /* a computed source: the table that has no harmonic above the Nyquist */
                float f0 = v->inc * (22050.0f / (float)WLEN);
                int mi = f0 < 250.0f ? 0 : f0 < 610.0f ? 1 : 2, sy = v->pad - S_DREAM;
                v->tab = synpool + syn_off[sy][mi];
                v->tl = (float)(SYN_CL[mi] * SYNM[sy]); v->mk = SYN_CL[mi] * SYNM[sy] - 1u;
                v->tsc = (float)SYN_CL[mi] / (float)WLEN;
                v->gain_syn = syn_g[v->pad - S_DREAM];
                v->ng = syn_ng[v->pad - S_DREAM];
                v->uni = 1;
                v->uni_r = SYNU[v->pad - S_DREAM];
                v->wander = SYNW[v->pad - S_DREAM];
                v->drate = (0.15f + 0.45f * (float)((lcg = lcg * 1664525u + 1013904223u) >> 24) / 256.0f) / 22050.0f;
                v->dph = (float)((lcg = lcg * 1664525u + 1013904223u) >> 8) / 16777216.0f;
                v->d1 = v->d2 = 1.0f;
                v->frac = (float)((lcg = lcg * 1664525u + 1013904223u) >> 8) * (1.0f / 16777216.0f) * v->tl;    /* its own starting phase */
                v->frac2 = (float)((lcg = lcg * 1664525u + 1013904223u) >> 8) * (1.0f / 16777216.0f) * v->tl;
            } else {
                v->tab = waves[v->pad];
                v->tl = (float)WLEN; v->mk = WLEN - 1u; v->tsc = 1.0f;
                v->d1 = v->d2 = 1.0f; v->drate = 0.0f;
            }
            v->att = p->att;
            v->rel = v->rel0 = p->rel;
            v->gain = p->gain * (v->pad >= S_DREAM ? v->gain_syn : 1.0f);
            /* two different sounds (or octaves) sit closer to the middle, or the pad leans to one side */
            float near = p->a == p->b && !p->up ? 0.25f : 0.7f;
            v->l = side ? near : 1.0f;
            v->r = side ? 1.0f : near;
            if (side && p->bal > 0.0f) v->gain *= p->bal;
        }
    }
}

/* ---- reverb (4 combs + 2 all-passes per side) and delay ---- */
static int16_t comb[2][4][1801] PLAT_POOL;
#define TO16(x) ((int16_t)clamp((int32_t)((x) * 8192.0f), -32767, 32767))
#define FROM16(v) ((float)(v) / 8192.0f)
static int16_t ap[2][2][601] PLAT_POOL;
static int16_t echo[8192] PLAT_POOL;
static uint32_t ci[2][4], ai[2][2], ei;
static float cs[2][4];
static const uint16_t CL[2][4] = {{1116, 1277, 1422, 1617}, {1188, 1356, 1491, 1800}};
static const uint16_t AL[2][2] = {{556, 225}, {600, 248}};

static inline __attribute__((always_inline)) int16_t rv16(float x)
{
    int32_t v = (int32_t)(x * 8192.0f);
    return (int16_t)(v < -32767 ? -32767 : v > 32767 ? 32767 : v);
}
/* both sides in one call, from RAM: out of the way of the flash cache's misses */
static PLAT_RAM_CODE void reverb(float xl, float xr, float fb, float damp, float *out)
{
    for (int c = 0; c < 2; c++) {
        float x = c ? xr : xl, y = 0.0f;
        for (int k = 0; k < 4; k++) {
            float v = FROM16(comb[c][k][ci[c][k]]);
            cs[c][k] += (v - cs[c][k]) * damp;
            comb[c][k][ci[c][k]] = rv16(x + cs[c][k] * fb);
            if (++ci[c][k] >= CL[c][k]) ci[c][k] = 0;
            y += v;
        }
        y *= 0.25f;
        for (int k = 0; k < 2; k++) {
            float v = FROM16(ap[c][k][ai[c][k]]);
            ap[c][k][ai[c][k]] = rv16(y + v * 0.5f);
            y = v - y * 0.5f;
            if (++ai[c][k] >= AL[c][k]) ai[c][k] = 0;
        }
        out[c] = y;
    }
}

static float brk_at(float p)
{
    uint32_t len = brk_len, i = (uint32_t)p % len;
    float f = p - (float)(uint32_t)p;
    return ((float)brk_pcm[i] * (1.0f - f) + (float)brk_pcm[(i + 1u) % len] * f) / 32768.0f;
}

/* a place to read in the break, and how loud */
typedef struct { float pos, gain; } rd_t;

/* x samples into a piece of "length" samples that starts at "start". The break always plays at its own speed, so
 * the tempo never changes the pitch: a slower tempo leaves a gap, filled by rocking on the piece's end while it
 * fades; a faster one cuts the piece short. */
static rd_t piece(float start, float length, float x)
{
    rd_t r = {start + x, 1.0f};
    if (x >= length) {
        float d = x - length, w = length * 0.5f > 441.0f ? 441.0f : length * 0.5f;
        float q = d - (float)(int)(d / (2.0f * w)) * 2.0f * w;
        r.pos = start + (q < w ? length - q : length - 2.0f * w + q);
        r.gain = fm_clampf(1.0f - d / length, 0.0f, 1.0f);
    }
    return r;
}

static float read_at(rd_t r) { return brk_at(r.pos) * r.gain; }
static float read_way(float start, float length, float x, int back)   /* a piece, forwards or backwards */
{
    rd_t r = piece(start, length, x);
    if (back) r.pos = 2.0f * start + length - r.pos;
    return read_at(r);
}

/* ALGORITHM: eighths are taken from elsewhere in the loop; the higher the knob, the more often and from farther
 * away, and some play backwards. The first eighth of each bar stays */
static uint32_t vary_seed = 0x2F6E2B1u;
static uint32_t vary_rnd(void)
{
    vary_seed ^= vary_seed << 13; vary_seed ^= vary_seed >> 17; vary_seed ^= vary_seed << 5;
    return vary_seed;
}
static uint8_t vary_rev;                                      /* this sixteenth is read backwards */
static uint32_t vary_pick(uint32_t step, uint32_t n16)
{
    static int32_t jump;                                      /* in sixteenths, held for the whole eighth */
    static uint8_t back;                                      /* so is the whole eighth */
    if (!st.vary || step % 16u < 2u) jump = 0, back = 0;
    else if (step % 2u == 0u) {
        jump = 0;
        back = vary_rnd() % 100u < st.vary * 2u / 5u;         /* up to four in ten */
        if (vary_rnd() % 100u < 25u + st.vary * 2u / 3u) {
            uint32_t far = 1u + st.vary * (n16 / 4u - 1u) / 100u;    /* in eighths: one .. half the loop */
            int32_t d = (int32_t)(far - vary_rnd() % (far / 2u + 1u));
            jump = vary_rnd() & 1u ? 2 * d : -2 * d;
        }
    }
    vary_rev = back;
    int32_t swap = back ? (step % 2u ? -1 : 1) : 0;           /* backwards: the second half first */
    return (uint32_t)((int32_t)(step + n16) + jump + swap) % n16;
}

/* a chop let go: the break goes on from the segment after the one looped, not where the clock would be */
static uint32_t brk_off;                      /* sixteenths added to the clock's */
static int32_t resume_from = -1;              /* the chop just let go, waiting for the next sixteenth */
static uint32_t resume_at, resume_seen;

static volatile uint8_t brk_src;                /* which sixteenth of the break is being read: the bass's straight line */
static volatile uint8_t brk_key;               /* which of the 16 slices is sounding: for the lights and the wave */

/* ---- fills: a bar made of the break's own kick, snare and ghost note, then the break again. PRESETS while
 * playing brings the new break in through one, at the same tempo ---- */
#define NFILL 5
static volatile uint8_t fill_req;            /* 1..NFILL: asked for, waiting for the bar line */
static volatile uint8_t fill_on, fill_kind, fill_next;
static float fill_read(float spb, uint32_t step, float x, uint32_t n16, float src)
{
    /* K kick, S snare, s soft snare, g ghost, r the snare twice */
    static const char *const F[NFILL] = {"K.S.gggsSsSSg.Ks", "KgKgSgKgKgKgSggS", "S.ggK.sKgKsgS.SS",
                                         "K.sSgsK.sSgsSsSS", "K..KS.g.ssSSrrrr"};
    static const uint8_t KIT[NBREAKS][3] = {{0, 18, 3}, {6, 10, 2}, {2, 8, 8}, {2, 4, 5}, {0, 30, 7}, {0, 4, 10}};
    uint32_t k = step % 16u;
    char c = F[fill_kind % NFILL][k];
    if (c == '.') return 0.0f;
    int w = c == 'K' ? 0 : c == 'g' ? 2 : 1;
    uint32_t at = st.scn < NBREAKS ? KIT[st.scn][w] : w == 0 ? 0u : w == 1 ? 4u : 2u;
    at %= n16;
    float g = c == 's' ? 0.55f : c == 'g' || c == 'r' ? 0.8f : 1.0f, L = spb;
    if (c == 's' || c == 'r') g *= 0.7f + 0.3f * (float)k / 15.0f;
    if (c == 'r') { L = spb * 0.5f; if (x >= L) x -= L; }
    brk_key = (uint8_t)(at * 16u / n16);
    brk_src = (uint8_t)at;
    return read_at(piece((float)at * src, src, x)) * g * fm_clampf((L - x) / 40.0f, 0.0f, 1.0f);
}

/* ---- the bass, synthesised: line 0 hits with the break's kick, the others are two-bar lines on the chord ---- */
static int32_t cur_chord = -1;
static uint32_t cur_sig;                     /* the same with the pads: a chord replayed with another pad sounds again */
static uint8_t cloud_want;                   /* a chord of the pad LUMI is sounding: its cloud plays */
#define NBASSL 8
static volatile uint16_t pad_pcs;                   /* the pitch classes of the chord sounding, one bit each (the keys' lights) */
static volatile int16_t bass_pc = -1;               /* the bass note sounding, its pitch class (the keys' lights) */
static volatile uint8_t bass_sel[NALL], bass_vol = 70;
static volatile uint8_t bass_pend[NALL];     /* the line picked; it takes over at the next bar (the screen shows this one) */
static volatile int8_t bass_oct;             /* -1..1, OCT - / + on the BASS page */
/* sixteenth, semitones over the root (99: the chord's third), length in sixteenths */
typedef struct { uint8_t at; int8_t iv; uint8_t len; } bnote_t;
/* the last three are drum and bass for any break: the two-step's kicks on 1 and the sixteenth before beat 3 (0 and 10 in each
 * bar) carry the weight, the snare's 4 and 12 stay clear, and a rolling or a reese line under a fast break */
#define DNB_LINES \
    {{0,0,4}, {6,0,2}, {10,0,4}, {15,7,1}, {16,0,4}, {22,0,2}, {26,0,4}, {30,10,2}},                                        \
    {{0,0,3}, {3,0,2}, {6,0,2}, {9,0,2}, {12,0,2}, {14,12,1}, {16,0,3}, {19,0,2}, {22,0,2}, {25,0,2}, {28,0,2}, {30,7,1}}, \
    {{0,0,14}, {14,12,2}, {16,0,8}, {24,-2,6}, {30,12,2}}
static const bnote_t BLINE[NBREAKS][NBASSL - 1][12] = {
    {   /* JUPITER */
        {{0,0,12}, {16,0,8}, {24,7,8}},
        {{0,0,3}, {3,0,3}, {10,7,4}, {16,0,3}, {19,99,3}, {26,10,4}},
        {{0,0,2}, {2,0,2}, {6,12,2}, {8,0,4}, {16,0,2}, {18,0,2}, {22,7,2}, {24,10,6}},
        {{0,0,2}, {4,12,2}, {10,0,3}, {14,7,2}, {16,0,2}, {20,12,2}, {26,10,2}, {30,7,2}},
        DNB_LINES,
    },
    {   /* MARS */
        {{0,0,10}, {11,7,3}, {16,0,14}},
        {{0,0,3}, {3,0,3}, {10,99,4}, {14,7,2}, {16,0,6}, {24,-2,4}, {28,0,4}},
        {{0,0,2}, {3,12,2}, {6,0,4}, {12,7,4}, {16,0,3}, {20,99,2}, {23,7,3}, {26,10,2}, {28,12,4}},
        {{0,0,4}, {7,12,1}, {8,0,2}, {14,10,2}, {16,0,4}, {23,12,1}, {24,7,3}, {28,99,3}},
        DNB_LINES,
    },
    {   /* VENUS */
        {{0,0,14}, {16,-5,8}, {24,-2,8}},
        {{0,0,6}, {7,0,3}, {12,7,4}, {18,10,4}, {23,7,3}, {28,99,4}},
        {{0,0,3}, {4,0,1}, {6,7,3}, {10,10,3}, {16,12,4}, {22,10,2}, {24,7,3}, {28,99,4}},
        {{0,0,2}, {6,0,2}, {8,12,2}, {14,0,2}, {16,0,2}, {22,7,2}, {24,12,2}, {30,10,2}},
        DNB_LINES,
    },
    {   /* SATURN */
        {{0,0,16}, {16,7,6}, {24,0,8}},
        {{0,0,4}, {6,0,2}, {10,7,5}, {16,99,4}, {22,0,3}, {26,-2,6}},
        {{0,0,3}, {3,7,3}, {8,10,3}, {11,12,3}, {16,0,3}, {19,99,3}, {24,7,3}, {28,0,4}},
        {{0,0,3}, {8,12,2}, {11,12,2}, {16,0,3}, {24,7,2}, {27,10,2}, {30,12,2}},
        DNB_LINES,
    },
    {   /* NEPTUNE */
        {{0,0,8}, {10,0,6}, {16,99,8}, {26,7,6}},
        {{0,0,3}, {3,0,5}, {11,12,3}, {16,0,3}, {19,10,5}, {27,7,5}},
        {{0,0,2}, {2,12,2}, {5,0,3}, {10,7,2}, {13,10,3}, {16,0,2}, {18,12,2}, {21,99,3}, {26,7,6}},
        {{0,0,2}, {6,12,2}, {10,0,2}, {12,0,2}, {16,0,2}, {22,12,2}, {26,7,2}, {28,10,4}},
        DNB_LINES,
    },
    {   /* URANUS */
        {{0,0,8}, {8,0,8}, {16,7,8}, {24,0,6}},
        {{0,0,4}, {6,0,2}, {10,0,3}, {16,0,4}, {20,10,3}, {26,7,4}},
        {{0,0,2}, {4,0,2}, {7,12,2}, {10,7,2}, {16,0,2}, {20,0,2}, {23,12,2}, {26,10,3}},
        {{0,0,3}, {6,12,1}, {7,0,2}, {12,0,2}, {16,0,3}, {22,12,1}, {23,7,2}, {28,10,3}},
        DNB_LINES,
    },
};
static float bass_frame(float spb)
{
    /* where each break has its kick, a bit a sixteenth; a user's break: the quarters */
    static const uint32_t KICKS[NBREAKS] = {0x01010001u, 0x10410041u, 0x0405u, 0x0C05u, 0x15551555u, 65665u};
    static float env, target, ph, inc = 0.0017f, to = 0.0017f;
    static int32_t left, seen = -1, deg, type;
    static int32_t bacc, bpc = -1;
    if (cur_chord >= 0) deg = cur_chord & 255, type = cur_chord >> 8 & 31, bacc = ch_acc(cur_chord);    /* the last chord stays */
    {                                        /* a new line waits for the first beat of the next bar */
        static int32_t pseen = -1;
        int32_t s16 = (int32_t)(uint32_t)(song >> 32);
        if (s16 != pseen) {
            pseen = s16;
            if (!(s16 & 15) && bass_pend[0] != bass_sel[0]) bass_sel[0] = bass_pend[0];
        }
    }
    uint32_t line = bass_sel[0] % NBASSL;
    int32_t root = 26 + (scale_note(deg) + bacc - 26) % 12 + 12 * bass_oct;             /* D1 .. Db2, an octave either way */
    {                                        /* the tracker: a written row plays its own note; the engine keeps the others */
        static int32_t tseen = -1;
        int32_t tat = (int32_t)(uint32_t)(song >> 32), row = tat & (TRK_ROWS - 1);
        const trk_t *t = &trk[0];
        if (st.playing && tat != tseen) {
            tseen = tat;
            if (t->bas[row] != TRK_NONE) {
                int32_t len = 1;
                while (len < 16 && t->bas[(row + len) & (TRK_ROWS - 1)] == TRK_NONE) len++;
                bpc = ((root + t->bas[row]) % 12 + 12) % 12;
                to = 440.0f * fm_exp2f((float)(root + t->bas[row] - 69) / 12.0f) / SR;
                if (left <= 0) inc = to;
                left = (int32_t)((float)len * spb * 0.96f);
                target = 1.0f;
                seen = tat;                  /* the engine's own note on this sixteenth stays quiet */
            }
        }
    }
    if (!st.playing) { seen = -1; left = 0; target = 0.0f; }
    else if (!line) {
        int32_t at = (int32_t)(uint32_t)(song >> 32);
        if (at != seen) {
            seen = at;
            uint32_t kicks = st.scn < NBREAKS ? KICKS[st.scn] : 0x11111111u;
            if (kicks >> (brk_src & 31u) & 1u) {
                bpc = (root % 12 + 12) % 12;
                to = inc = 440.0f * fm_exp2f((float)(root - 69) / 12.0f) / SR;
                target = 1.0f;
            }
        }
        target = flush(target * 0.99985f);
        if (left > 0) { target = 1.0f; left--; }                  /* a tracker note holds its length */
    } else {
        int32_t at = (int32_t)(uint32_t)(song >> 32);
        if (at != seen) {
            seen = at;
            const bnote_t *n = BLINE[st.scn % NBREAKS][line - 1u];
            for (int i = 0; i < 12; i++)
                if (n[i].len && n[i].at == (uint32_t)at % 32u) {
                    int iv = n[i].iv == 99 ? CHTYPE[type].iv[1] : n[i].iv;
                    bpc = ((root + iv) % 12 + 12) % 12;
                    to = 440.0f * fm_exp2f((float)(root + iv - 69) / 12.0f) / SR;
                    if (left <= 0) inc = to;                  /* a fresh note starts in tune; a tied one slides */
                    left = (int32_t)((float)n[i].len * spb * 0.96f);
                }
        }
        target = left > 0 ? 1.0f : 0.0f;
        if (left > 0) left--;
    }
    inc += (to - inc) * 0.004f;
    env = flush(env + (target - env) * (target > env ? 0.008f : 0.003f));
    ph = FRAC(ph + inc);
    bass_pc = env > 0.05f && st.playing ? (int16_t)bpc : (int16_t)-1;
    if (env < 0.001f) return 0.0f;
    float x = 2.4f * fm_sin_turns(ph);
    x = x / (1.0f + fm_fabsf(x)) * 1.3f + 0.22f * fm_sin_turns(FRAC(2.0f * ph));
    return x * env * (float)bass_vol * 0.0048f * (1.0f - 0.45f * fm_clampf(duck_env * 3.0f, 0.0f, 1.0f));
}

static float break_frame(float spb)
{
    uint32_t len = brk_len, n16 = brk_n16;
    float cell = (float)len / 16.0f, src = (float)len / (float)n16;       /* one key's slice; one sixteenth */
    uint32_t clock = (uint32_t)(song >> 32);
    float x = (float)(uint32_t)(song >> 8 & 0xFFFFFFu) / 16777216.0f * spb;

    int32_t slice = st.slice >= 0 ? st.slice : st.playing ? loop_slice : -1;   /* by hand, else the loop's */
    static float env = 1.0f;
    if (slice >= 0) resume_from = -1;
    else if (was_slice >= 0 && resume_from < 0 && st.playing) {  /* hold the loop up to the sixteenth, then jump */
        resume_from = was_slice;
        resume_seen = clock;
        resume_at = (((uint32_t)was_slice * 2u + kset[was_slice].len) * n16 + 31u) / 32u % n16;
    }
    if (resume_from >= 0) {
        if (clock != resume_seen) { brk_off = (resume_at + n16 - clock % n16) % n16; resume_from = -1; }
        else slice = resume_from;
    }
    uint32_t step = (clock + brk_off) % n16;
    if (slice != was_slice) { was_slice = slice; held_pos = 0.0f; env = 1.0f; }
    if (slice >= 0) {                        /* a slice held: as its key says */
        brk_key = (uint8_t)slice;
        brk_src = (uint8_t)((uint32_t)slice * n16 / 16u);
        const keyset_t *k = &kset[slice];
        float out = spb * (float)n16 / 16.0f * (float)k->len * 0.5f;
        float lsrc = cell * (float)k->len * 0.5f, ratio = fm_exp2f((float)k->pitch / 12.0f);
        float start = (float)slice * cell, at = held_pos;
        int back = k->mode == KM_REVERSE;
        if (k->mode != KM_ONESHOT) {
            float period = k->mode == KM_PINGPONG ? 2.0f * out : out;
            while (held_pos >= period) held_pos -= period;
            at = held_pos;
            if (k->mode == KM_PINGPONG && at >= out) { at -= out; back = 1; }
        }
        float x = at * ratio, gain = fm_clampf(at / 32.0f, 0.0f, 1.0f);
        float b;
        if (k->mode == KM_ONESHOT)
            b = x < lsrc ? brk_at(start + x) * fm_clampf((lsrc - x) / 64.0f, 0.0f, 1.0f) : 0.0f;
        else if (back)
            b = x < lsrc ? brk_at(start + lsrc - x) * fm_clampf((lsrc - x) / 32.0f, 0.0f, 1.0f) : 0.0f;
        else
            b = read_at(piece(start, lsrc, x));
        if (k->decay) {                      /* 1: two seconds ... 10: a tick */
            float tau = 2.0f * fm_exp2f(-0.5f * (float)(k->decay - 1));
            env = flush(env - env / (tau * SR));
        }
        held_pos += 1.0f;
        return b * gain * env;
    }
    static uint32_t seen = ~0u, now, prev;
    static uint8_t now_rev, prev_rev;
    if (fill_on) return fill_read(spb, step, x, n16, src);
    if (step != seen) { seen = step; prev = now % n16; prev_rev = now_rev; now = vary_pick(step, n16); now_rev = vary_rev;
        int8_t tb = trk[0].brk[clock & (TRK_ROWS - 1)];
        if (tb != TRK_NONE) { now = (uint32_t)tb * n16 / 16u; now_rev = 0; } }
    brk_src = (uint8_t)(now % n16);
    brk_key = (uint8_t)(now % n16 * 16u / n16);      /* where it is read from, jumps and all */
    float b = read_way((float)(now % n16) * src, src, x, now_rev);
    if (x < 64.0f) {                         /* crossfade from the previous sixteenth */
        float w = x / 64.0f;
        b = b * w + read_way((float)(prev % n16) * src, src, spb + x, prev_rev) * (1.0f - w);
    }
    return b;
}

/* ---- one-shots: effects and voices ---- */
#define NSHOTV 3
static struct { const uint8_t *d; uint32_t n; adpcm_t ad; float a, b, g, fade; uint8_t odd; } sh[NSHOTV];
static uint32_t sh_next;
#define SHOT_LOOP 64                             /* on st.shot: the REC loop asks, so it never stops a sound */
static int shot_voice(int i)                     /* the voice sounding this one-shot, or -1 */
{
    for (int k = 0; k < NSHOTV; k++)
        if (sh[k].d == SHOTS[i].d && sh[k].fade == 0.0f) return k;
    return -1;
}
static float shots_frame(void)
{
    float out = 0.0f;
    if (st.shot >= 0) {                          /* by hand a second press stops it; the loop starts it again */
        int k = st.shot & (SHOT_LOOP - 1), at = shot_voice(k);
        if (at >= 0 && !(st.shot & SHOT_LOOP))
            sh[at].fade = 1.0f / 256.0f;         /* about ten milliseconds, or it clicks */
        else {
            uint32_t i = at >= 0 ? (uint32_t)at : NSHOTV;
            for (uint32_t j = 0; i == NSHOTV && j < NSHOTV; j++)
                if (!sh[j].d) i = j;
            if (i == NSHOTV) i = sh_next++ % NSHOTV;
            sh[i].d = SHOTS[k].d; sh[i].n = SHOTS[k].len;
            sh[i].ad = (adpcm_t){0, 0, 0}; sh[i].a = sh[i].b = 0.0f; sh[i].odd = 0;
            sh[i].g = 1.0f; sh[i].fade = 0.0f;
        }
        st.shot = -1;
    }
    for (int i = 0; i < NSHOTV; i++) {
        if (!sh[i].d) continue;
        if (sh[i].fade > 0.0f && (sh[i].g -= sh[i].fade) <= 0.0f) { sh[i].d = 0; continue; }
        if ((sh[i].odd ^= 1u)) {                 /* 11025 Hz: a new sample every other frame */
            if (sh[i].ad.pos >= sh[i].n) { sh[i].d = 0; continue; }
            sh[i].a = sh[i].b;
            sh[i].b = (float)ad_next(&sh[i].ad, sh[i].d) / 32768.0f;
            out += 0.5f * (sh[i].a + sh[i].b) * sh[i].g;
        } else
            out += sh[i].b * sh[i].g;
    }
    return out;
}

/* ---- the cymbal (the FX page's, where HALF was): a crash on every eighth (the even sixteenths), each hit cutting the one before
 * (one tracker channel), a quieter roll of sixteenths on the last beat of the first bar of each step, and a pan that moves one
 * notch per hit, left to right and back (15 positions) ---- */
#define CYM_V 2
static struct { adpcm_t ad; uint32_t n, len; float g, a; uint8_t on; } cym[CYM_V];
static void cymbal_frame(float spb, float gain, float *l, float *r)
{
    (void)spb;
    static int32_t seen = -1;
    static uint32_t next, hit;
    int32_t at = (int32_t)(uint32_t)(song >> 32);
    if (!st.playing) { seen = -1; hit = 0; }
    else if (at != seen) {
        seen = at;
        uint32_t row = (uint32_t)at & 31u;
        int roll = row >= 13u && row <= 15u;
        if (gain > 0.02f && ((row & 1u) == 0u || roll)) {
            for (int v = 0; v < CYM_V; v++)          /* the new hit cuts the old one, with a short fade */
                if (cym[v].on && cym[v].len > cym[v].n + 330u) cym[v].len = cym[v].n + 330u;
            uint32_t m = hit % 28u, p = m < 14u ? m : 28u - m;      /* 0..14..0 */
            cym[next].ad = (adpcm_t){0, 0, 0}; cym[next].n = 0; cym[next].on = 1;
            cym[next].len = CYMBAL_LEN;
            cym[next].g = roll ? 0.55f : 1.0f;
            cym[next].a = (float)(p + 1u) * (0.25f / 16.0f);        /* 0 .. a quarter turn, left .. right */
            next = (next + 1u) % CYM_V;
            hit++;
        }
    }
    float xl = 0.0f, xr = 0.0f;
    for (int v = 0; v < CYM_V; v++) {
        if (!cym[v].on) continue;
        float f = (float)ad_next(&cym[v].ad, smp_cymbal) / 32768.0f;
        if (cym[v].n + 330u >= cym[v].len) f *= (float)(cym[v].len - cym[v].n) * (1.0f / 330.0f);
        f *= cym[v].g;
        xl += f * fm_sin_turns(0.25f - cym[v].a);
        xr += f * fm_sin_turns(cym[v].a);
        if (++cym[v].n >= cym[v].len || cym[v].n >= CYMBAL_LEN) cym[v].on = 0;
    }
    *l = xl * gain * 0.34f;
    *r = xr * gain * 0.34f;
}

/* ---- the pad that is a whole cloud (preset LUMI): the recorded loop, at its own pitch, whatever the chord, fading in with the first
 * chord and out with the last. 11025 Hz, two frames to a sample ---- */
static struct { adpcm_t ad; float a, b, env; uint8_t odd, ready; } cloud;
static float cloud_frame(int on)
{
    cloud.env += ((on ? 1.0f : 0.0f) - cloud.env) * 0.00012f;
    if (!on && cloud.env < 0.001f) { cloud.env = 0.0f; return 0.0f; }
    float out;
    if ((cloud.odd ^= 1u)) {
        if (!cloud.ready || cloud.ad.pos >= CLOUD_LEN)       /* the start, and the loop: the decoder in the state the data expect */
            cloud.ad = (adpcm_t){CLOUD_P0, CLOUD_I0, 0}, cloud.ready = 1;
        cloud.a = cloud.b;
        cloud.b = (float)ad_next(&cloud.ad, smp_cloud) / 32768.0f;
        out = 0.5f * (cloud.a + cloud.b);
    } else
        out = cloud.b;
    return out * cloud.env * 2.1f;                          /* as loud as the other pads: the loop is a whole cloud, the others one note */
}

/* ---- EQ (EDIT page): low, mid, high for the break and for the pads. 0..100, 50 = flat (the sound untouched),
 * 0 takes the band out, 100 = +12 dB ---- */
enum { EQ_LOW, EQ_MID, EQ_HIGH, NEQ };
static volatile uint8_t eq_v[NT][NEQ] = {{50, 50, 50}, {50, 50, 50}, {50, 50, 50}, {50, 50, 50}};
static void eq_process(int i, float *l, float *r)
{
    static float g[NT][NEQ] = {{1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}}, lo[NT][2], up[NT][2];
    for (int k = 0; k < NEQ; k++) {
        int v = eq_v[i][k];
        float to = v <= 50 ? (float)v * 0.02f : 1.0f + (float)(v - 50) * 0.06f;
        g[i][k] += (to - g[i][k]) * 0.002f;          /* no zipper noise */
    }
    int flat = eq_v[i][0] == 50 && eq_v[i][1] == 50 && eq_v[i][2] == 50;
    for (int k = 0; k < NEQ; k++)
        if (fm_fabsf(g[i][k] - 1.0f) > 0.01f) flat = 0;
    if (flat) return;
    float *x[2] = {l, r};
    for (int c = 0; c < 2; c++) {
        lo[i][c] = flush(lo[i][c] + (*x[c] - lo[i][c]) * 0.069f);    /* below about 250 Hz */
        up[i][c] = flush(up[i][c] + (*x[c] - up[i][c]) * 0.51f);     /* above about 2.5 kHz: the rest */
        float low = lo[i][c], high = *x[c] - up[i][c], mid = *x[c] - low - high;
        *x[c] = low * g[i][EQ_LOW] + mid * g[i][EQ_MID] + high * g[i][EQ_HIGH];
    }
}

/* REC counts one bar in (rec_arm), and each take can be undone */
static volatile uint8_t rec_arm, undo_ok;
static int32_t arm_bar = -1;                     /* the bar REC was pressed in; -1: not seen yet */
static __typeof__(loop[0]) undo_loop[NLOOP];
static uint32_t undo_n;
static void rec_frame(void)
{
    if (!rec_arm) return;
    int32_t bar = (int32_t)(uint32_t)(song >> 36);
    if (arm_bar < 0) arm_bar = bar;
    else if (bar != arm_bar) {
        for (int i = 0; i < NLOOP; i++) undo_loop[i] = loop[i];
        undo_n = loop_n;
        undo_ok = 1;
        if (!loop_n) loop_org = (int32_t)(bar * 16);     /* an empty loop begins where this take does */
        rec_arm = 0;
        st.rec = 1;
    }
}

/* once a frame, while playing: write what is held, and play what the loop has on a new sixteenth. A one-shot goes
 * to the nearest sixteenth; chords and slices to the one they are held in. */
static void loop_frame(void)
{
    uint32_t i = (uint32_t)loop_pos();
    if (st.shot >= 0 && st.rec && shot_voice(st.shot) < 0) {   /* a press that stops is not recorded */
        uint32_t near = i;
        if ((uint32_t)song >= 0x80000000u) { near = (i + 1u) % (uint32_t)LOOPLEN; loop_skip = (int32_t)near; }
        loop[near].shot = st.shot;
        loop_n++;
    }
    if ((int32_t)i != loop_at) {
        loop_at = (int32_t)i;
        if (loop_skip == (int32_t)i) loop_skip = -1;          /* just played by hand */
        else if (loop[i].shot >= 0 && st.shot < 0) st.shot = (int8_t)(loop[i].shot | SHOT_LOOP);
    }
    if (st.rec && st.slice >= 0) { loop[i].slice = st.slice; loop_n++; }
    if (st.rec && st.audition >= 0) {            /* the same pad again takes the place of its chord, another pad is a new layer */
        int at = -1;
        for (int k = 0; k < NLAY; k++)
            if (loop[i].chord[k] >= 0 && loop[i].pad[k] == CUR_INST) at = k;
        for (int k = 0; k < NLAY && at < 0; k++)
            if (loop[i].chord[k] < 0) at = k;
        if (at < 0) {                            /* both taken by other pads: the older goes */
            for (int k = 0; k < NLAY - 1; k++) { loop[i].chord[k] = loop[i].chord[k + 1]; loop[i].pad[k] = loop[i].pad[k + 1]; }
            at = NLAY - 1;
        }
        loop[i].chord[at] = (int16_t)st.audition; loop[i].pad[at] = CUR_INST;
        loop_n++;
    }
    loop_slice = loop[i].slice;
}

/* DJ filter, one knob: 50 off, down to 0 closes a low-pass (150 Hz), up to 100 opens a high-pass (4 kHz) */
static void dj_process(int i, float *l, float *r)
{
    static float z[NT][2][2], pos[NT] = {50.0f, 50.0f, 50.0f, 50.0f};
    pos[i] += ((float)st.djf[i] - pos[i]) * 0.003f;
    float p = pos[i];
    if (p > 49.5f && p < 50.5f) { z[i][0][0] = z[i][0][1] = z[i][1][0] = z[i][1][1] = 0.0f; return; }
    int high = p > 50.0f;
    float f = high ? 40.0f * fm_exp2f((p - 50.0f) * 0.133f) : 150.0f * fm_exp2f(p * 0.12f);
    float w = 6.2831853f * f / SR, k = w / (1.0f + w);
    float *x[2] = {l, r};
    for (int c = 0; c < 2; c++) {
        float v = *x[c];
        for (int n = 0; n < 2; n++) {
            z[i][c][n] = flush(z[i][c][n] + (v - z[i][c][n]) * k);
            v = high ? v - z[i][c][n] : z[i][c][n];
        }
        *x[c] = v;
    }
}

static float free16;                         /* the effects' clock while stopped */

/* ---- the intro's bells, our own notes, over pads the intro plays itself ---- */
static uint32_t intro_n;
static float intro_frame(void)
{
    float t = (float)intro_n++ / SR, out = 0.0f;
    float cut = (float)INTRO_CUT_S;
    static const float bf[4] = {880.0f, 1318.5f, 1479.98f, 1975.5f};
    static float bp[4], be[4];
    for (int i = 0; i < 4; i++) {
        float at = cut + 0.05f + (float)i * 0.22f;
        if (t >= at && t < at + 1.0f / SR * 1.5f) be[i] = 0.12f;
        wrap1(&bp[i], bf[i] / SR);
        be[i] = flush(be[i] * 0.99985f);
        out += be[i] * (fm_sin_turns(bp[i]) + 0.3f * fm_sin_turns(FRAC(2.76f * bp[i])));
    }
    return out;
}

/* one stereo frame at 22050 Hz */

/* ---- KEYS: single notes (PAD & KEYS): synthesised voices, one note at a time (the Grand, a few at once), with an arpeggiator ---- */
#define NKEYV 6
static const char *const KEYN[NKEYV] = {"FELT", "AURORA", "HALO", "MIRAGE", "LULLABY", "GRAND"};
static const float key_vol_g = 1.0f;
static volatile int32_t key_want = -1;               /* what should sound: a chord key (degree | type << 8 ...), its root is the note; -1 none */
static volatile uint8_t key_voice;                   /* 0 .. NKEYV - 1 */
static const struct { float glide, vib, tone, att, rel, gain; int8_t oct; } KEYP[NKEYV] = {
    {0.0010f, 0.04f, 0.68f, 0.0050f, 0.000454f, 0.046f, 12},   /* FELT: a muffled piano */
    {0.0010f, 0.10f, 1.39f, 0.0346f, 0.000262f, 0.080f, 12},   /* AURORA: a wide, bright pad-lead */
    {0.0010f, 0.07f, 0.95f, 0.0060f, 0.000300f, 0.080f, 12},   /* HALO: a dreamy e-piano */
    {0.0200f, 0.12f, 0.85f, 0.0900f, 0.000200f, 0.152f, 12},   /* MIRAGE: three detuned saws, slowly opening */
    {0.0010f, 0.00f, 1.30f, 0.0030f, 0.000400f, 0.071f, 12},   /* LULLABY: a music box */
    {0.0010f, 0.00f, 1.00f, 0.0030f, 0.000400f, 1.0f, 0},      /* GRAND: an additive piano (its own voices) */
};
static inline float kf_saw(float t, float dt)
{
    float y = 2.0f * t - 1.0f;
    if (t < dt) { float x = t / dt; y -= x + x - x * x - 1.0f; }
    else if (t > 1.0f - dt) { float x = (t - 1.0f) / dt; y -= x * x + x + x + 1.0f; }
    return y;
}
static inline float kf_sin(float x) { return fm_sin_turns(FRAC(x)); }
static volatile int16_t key_pc = -1;                 /* the pitch class sounding now (the keys' lights), -1 none */

/* GRAND: three registers measured on the Wirfahrn piano (C3, C5, C6): each partial's level and decay; between them the
 * table is interpolated; per partial two strings beating slowly; a short hammer thud; a damper when the key is let go */
#define PN_NP 10
#define PN_V 4
static const float PN_NOTE[3] = {48.0f, 72.0f, 84.0f};
static const float PN_A[3][PN_NP] = {         /* dB */
    {0, -7, -10, -22, -22, -22, -34, -40, -38, -50},
    {0, -16, -24, -39, -52, -51, -60, -72, -80, -80},
    {0, -37, -36, -66, -71, -80, -80, -80, -80, -80}};
static const float PN_D[3][PN_NP] = {         /* dB per second: the measured ones, a good deal shorter: a piano, not a pad */
    {24, 26, 28, 20, 20, 20, 16, 14, 14, 14},
    {18, 15, 20, 34, 30, 34, 24, 16, 16, 16},
    {24, 38, 34, 22, 16, 16, 16, 16, 16, 16}};
static const float PN_B[3] = {0.0002f, 0.0004f, 0.0008f};
static struct { float ph[PN_NP], bp[PN_NP], inc[PN_NP], binc[PN_NP], bf[PN_NP], a[PN_NP], dm[PN_NP], fade, hammer, damp; int on; uint32_t age; uint8_t np; } pnv[PN_V];
static uint32_t pn_age;
static void piano_on(float note)
{
    int v = 0;
    for (int i = 0; i < PN_V; i++) { if (!pnv[i].on) { v = i; break; } if (pnv[i].age < pnv[v].age) v = i; }
    int r = note < PN_NOTE[1] ? 0 : 1;
    float lo = PN_NOTE[r], hi = PN_NOTE[r + 1], w = fm_clampf((note - lo) / (hi - lo), 0.0f, 1.0f);
    if (note < PN_NOTE[0]) w = 0.0f;
    float f0 = 440.0f * fm_exp2f((note - 69.0f) / 12.0f), B = PN_B[r] + (PN_B[r + 1] - PN_B[r]) * w;
    pnv[v].np = 0;
    if (st.arp) for (int i = 0; i < PN_V; i++) if (pnv[i].on) pnv[i].damp = 0.9975f;       /* arpeggiated: each new note lets the last ones go, short and clean */
    for (int k = 0; k < PN_NP; k++) {
        float adb = PN_A[r][k] + (PN_A[r + 1][k] - PN_A[r][k]) * w, ddb = PN_D[r][k] + (PN_D[r + 1][k] - PN_D[r][k]) * w;
        float f = f0 * (float)(k + 1) * (1.0f + 0.5f * B * (float)((k + 1) * (k + 1)));      /* sqrt(1 + B k^2) */
        pnv[v].inc[k] = f / SR;
        pnv[v].binc[k] = (0.25f + 0.2f * (float)k) / SR;
        pnv[v].a[k] = f < 5000.0f && adb > -56.0f ? fm_exp2f(adb * 0.1660964f) : 0.0f;     /* 10^(dB/20); under -56 dB: left out (its cost is not worth it) */
        pnv[v].bf[k] = 0.75f + 0.25f * kf_sin(FRAC((float)((k * 37u) & 15u) / 16.0f + 0.25f));
        if (pnv[v].a[k] > 0.0f) pnv[v].np = (uint8_t)(k + 1);
        pnv[v].dm[k] = fm_exp2f(-ddb * 0.1660964f / SR);
        pnv[v].ph[k] = 0.0f;
        pnv[v].bp[k] = (float)((k * 37u) & 15u) / 16.0f;
    }
    pnv[v].on = 1; pnv[v].fade = 1.0f; pnv[v].hammer = 1.0f; pnv[v].damp = 1.0f; pnv[v].age = ++pn_age;
}
static void piano_off(void) { for (int i = 0; i < PN_V; i++) if (pnv[i].on && pnv[i].age == pn_age) pnv[i].damp = 0.9985f; }   /* the last note's damper */
static void piano_render(float *ol, float *or_)
{
    /* every other sample: the partials worked out at half the rate (all of them are under 5 kHz), the samples between
     * the average of the two neighbours: half the cost */
    static float y0, y1;
    static uint32_t nz = 22222u, blk, odd;
    if (odd++ & 1u) { float m = 0.5f * (y0 + y1); *ol = m * 0.84f; *or_ = m * 1.08f; return; }
    y0 = y1;
    const int refresh = !(blk++ & 7u);                  /* the beating of the two strings is slow: worked out every 16 samples */
    float sum = 0.0f;
    for (int i = 0; i < PN_V; i++) {
        if (!pnv[i].on) continue;
        float x = 0.0f, top = 0.0f;
        for (int k = 0; k < pnv[i].np; k++) {
            if (pnv[i].a[k] <= 2e-4f) continue;
            x += pnv[i].a[k] * pnv[i].bf[k] * fm_sin_turns(pnv[i].ph[k]);
            pnv[i].ph[k] = FRAC(pnv[i].ph[k] + 2.0f * pnv[i].inc[k]);
            if (refresh) {
                pnv[i].bp[k] = FRAC(pnv[i].bp[k] + 16.0f * pnv[i].binc[k]);
                pnv[i].bf[k] = 0.75f + 0.25f * fm_sin_turns(FRAC(pnv[i].bp[k] + 0.25f));
            }
            pnv[i].a[k] = flush(pnv[i].a[k] * pnv[i].dm[k] * pnv[i].dm[k] * pnv[i].damp * pnv[i].damp);
            if (pnv[i].a[k] > top) top = pnv[i].a[k];
        }
        if (pnv[i].hammer > 0.001f) {              /* the hammer: a short, dull thud */
            nz = nz * 1664525u + 1013904223u;
            x += pnv[i].hammer * 0.05f * ((float)(int32_t)nz * (1.0f / 2147483648.0f));
            pnv[i].hammer *= 0.997f;
        }
        if (pnv[i].age + PN_V - 1 < pn_age) pnv[i].fade *= 0.997f;     /* an old note, pushed out, goes quiet */
        sum += x * pnv[i].fade;
        if (top < 3e-4f || pnv[i].fade < 0.01f) pnv[i].on = 0;
    }
    y1 = sum;
    *ol = y0 * 0.84f; *or_ = y0 * 1.08f;
}
#ifdef PLAT_HOST
#include <stdlib.h>
#endif
static void key_frame(float spb, float *ol, float *or_)
{
    static float ph, ph2, ph3, ph4, ph5, cur = 60.0f, env, dec = 1.0f, fenv = 1.0f, vt = 5.0f, vph, mod, s1[2], s2[2], c1[4], c2[4], dt = 0.01f, tgt = 60.0f;
    static float free16;
    static int32_t gate_left, prev_step = -1, prev_want = -2;
    static uint32_t blk;
    *ol = *or_ = 0.0f;
    const int32_t kw = key_want;
    const int k = key_voice < NKEYV ? key_voice : 0;
    int fresh = 0;
    if (kw < 0) { if (kw < 0 && prev_want >= 0 && k == 5) piano_off(); gate_left = 0; prev_step = -1; prev_want = kw; key_pc = -1; }
    else {
        int32_t deg = kw & 255, type = kw >> 8 & 31, acc = ch_acc(kw);
        int32_t root = scale_note(deg) + acc + 12 * st.oct + KEYP[k].oct;
        float t16;
        if (st.playing) t16 = (float)((uint32_t)(song >> 32) & 63u) + (float)(uint32_t)(song >> 8 & 0xFFFFFFu) / 16777216.0f;
        else { free16 += 1.0f / spb; if (free16 >= 64.0f) free16 -= 64.0f; t16 = free16; }
        if (!st.arp) {                              /* a single note: sounding while its key is down */
            if (kw != prev_want) { tgt = (float)root; fresh = 1; gate_left = 0x7fffffff; }
            prev_step = -1;
        } else {                                    /* the arpeggio: the chord on that note, up and down, in eighths .. thirty-seconds */
            static const float PER[3] = {2.0f, 1.0f, 0.5f};
            float per = PER[st.arp - 1];
            int32_t step = (int32_t)(t16 / per);
            if (step != prev_step || kw != prev_want) {
                if (step != prev_step || prev_want < 0 || 1) {
                    int n = CHTYPE[type].n, len = 2 * n - 2, j = step % len, i = j < n ? j : len - j;
                    tgt = (float)(root + CHTYPE[type].iv[i]);
                    fresh = 1; gate_left = (int32_t)(spb * per * 0.8f);
                }
                prev_step = step;
            }
        }
        prev_want = kw;
        if (fresh) key_pc = (int16_t)((((int32_t)tgt) % 12 + 12) % 12);
    }
    if (k == 5) {
        if (fresh) piano_on(tgt);
        if (st.arp && gate_left > 0 && --gate_left == 0) piano_off();
        piano_render(ol, or_);
        *ol *= key_vol_g * 0.15f; *or_ *= key_vol_g * 0.15f;
        return;
    }
    static int gk_for = -1;                                   /* the glide and attack coefficients: worked out when the voice changes, not every sample */
    static float gk, ak;
    if (gk_for != k) { gk_for = k; gk = 1.0f - fm_expf(-1.0f / (KEYP[k].glide * SR)); ak = 1.0f - fm_expf(-1.0f / (KEYP[k].att * SR)); }
    if (fresh) { if (env < 0.02f) cur = tgt; dec = 1.0f; fenv = 1.0f; vt = 0.0f; }
    int on = gate_left > 0;
    if (gate_left > 0 && gate_left != 0x7fffffff) gate_left--;
    if (!on && env < 1e-5f) return;
    if (!(blk++ & 15u)) {
        float vd = KEYP[k].vib * fm_clampf((vt - 0.4f) * 2.5f, 0.0f, 1.0f);
        float m = cur + vd * kf_sin(vph);
        float f = 440.0f * fm_exp2f((m - 69.0f) / 12.0f);
        dt = f / SR;
        float cf = f * (3.0f + 6.0f * fenv) * KEYP[k].tone, g = fm_tanf(3.14159265f * fm_clampf(cf, 40.0f, 9000.0f) / SR);
        c1[0] = 1.0f / (1.0f + g * (g + 0.9f)); c1[1] = g * c1[0]; c1[2] = g * c1[1];
        c2[0] = 1.0f / (1.0f + g * (g + 0.7f)); c2[1] = g * c2[0]; c2[2] = g * c2[1];
        vt += 16.0f / SR; vph = FRAC(vph + 16.0f * 5.5f / SR);
        fenv *= 0.9702f;
    }
    cur += (tgt - cur) * gk;
    dec *= 0.99992f;
    mod = FRAC(mod + 0.23f / SR);
    float lfo = kf_sin(mod), x;
    switch (k) {
    case 0: x = (kf_sin(ph) + 0.35f * kf_sin(2.0f * ph) * dec + 0.12f * kf_sin(3.0f * ph) * dec) * (0.12f + 1.2f * dec); break;
    case 1: x = (0.3f * (kf_saw(ph, dt) + kf_saw(ph2, dt * 1.007f)) + 0.28f * (kf_saw(ph, dt) - kf_saw(FRAC(ph + 0.3f + 0.25f * lfo), dt))) * (0.85f + 0.4f * dec); break;
    case 2: {   /* HALO: FM e-piano, two detuned copies, the tine dying first */
        float d1 = dec * dec, d2 = d1 * dec;
        float a = kf_sin(ph + 0.9f * d1 * kf_sin(ph)) * (0.35f + 0.65f * dec) + 0.12f * d2 * kf_sin(FRAC(ph * 7.0f));
        float b = kf_sin(ph2 + 0.9f * d1 * kf_sin(ph2)) * (0.35f + 0.65f * dec) + 0.12f * d2 * kf_sin(FRAC(ph2 * 7.0f));
        x = 0.6f * (a + b); break; }
    case 3:     /* MIRAGE: three detuned saws and a sub, the brightness drifting */
        x = 0.28f * (kf_saw(ph, dt) + kf_saw(ph2, dt * 1.006f) + kf_saw(ph3, dt * 0.994f)) + 0.45f * kf_sin(ph) * (0.8f + 0.2f * lfo); break;
    default: {  /* LULLABY: a music box, inharmonic partials each dying at its own speed */
        float d2 = dec * dec, d4 = d2 * d2;
        x = 0.9f * kf_sin(ph) * (0.4f + 0.6f * dec) + 0.35f * kf_sin(ph4) * d2 + 0.18f * kf_sin(ph5) * d4; break; }
    }
    ph = FRAC(ph + dt);
    ph2 = FRAC(ph2 + dt * (k == 1 ? 1.007f : k == 2 ? 1.0035f : 1.004f));
    ph3 = FRAC(ph3 + dt * 0.994f);
    ph4 = FRAC(ph4 + dt * 4.0f * 1.0023f);
    ph5 = FRAC(ph5 + dt * 6.7f);
    {   /* two low-passes */
        float v3 = x - s1[1], v1 = c1[0] * s1[0] + c1[1] * v3, v2 = s1[1] + c1[1] * s1[0] + c1[2] * v3;
        s1[0] = 2.0f * v1 - s1[0]; s1[1] = 2.0f * v2 - s1[1]; x = v2;
        v3 = x - s2[1]; v1 = c2[0] * s2[0] + c2[1] * v3; v2 = s2[1] + c2[1] * s2[0] + c2[2] * v3;
        s2[0] = 2.0f * v1 - s2[0]; s2[1] = 2.0f * v2 - s2[1]; x = v2;
    }
    env = flush(env + ((on ? 1.0f : 0.0f) - env) * (on ? ak : KEYP[k].rel));
    float a = x * env * KEYP[k].gain * key_vol_g;
    *ol = a * 0.84f; *or_ = a * 1.08f;
}

static void engine_frame(float *outl, float *outr)
{
    if (st.restart) { st.restart = 0; song = 0; loop_org = 0; cur_chord = -1; brk_off = 0; resume_from = -1; was_slice = -1; loop_at = loop_skip = -1; fill_on = fill_req = 0; }
    if (st.playing) { rec_frame(); loop_frame(); }
    brk_decode(8u);
    float spb = SR * 15.0f / st.bpm;               /* samples per sixteenth */

    int32_t want = st.audition, tag = want;        /* the chord that should sound */
    struct { int32_t key; uint8_t pad; } lay[NLAY + 1];     /* and each with its own pad: a chord by hand with the one chosen now, the loop's with theirs */
    int nl = 0;
    if (want >= 0) { lay[nl].key = want; lay[nl++].pad = CUR_INST; }
    if (st.playing) {
        const __typeof__(loop[0]) *row = &loop[loop_pos()];
        for (int k = 0; k < NLAY; k++)
            if (row->chord[k] >= 0 && !(want >= 0 && row->pad[k] == CUR_INST) && nl <= NLAY) { lay[nl].key = row->chord[k]; lay[nl++].pad = row->pad[k]; }
        if (want < 0 && nl) tag = want = lay[0].key;
    }
    if (want < 0 && st.playing && st.seq_on) {
        const scene_t *sc = &scene[0];
        int32_t step = (int32_t)(uint32_t)(song >> 37) % NSTEPS;      /* each step: 2 bars */
        if (sc->prog[step] >= 0) {
            int32_t deg = sc->prog[step], row = (int32_t)(uint32_t)(song >> 32) & (TRK_ROWS - 1);
            for (int j = row; j >= 0; j--)                    /* the tracker: from a written row, another chord */
                if (trk[0].pad[j] != TRK_NONE) { deg += trk[0].pad[j]; break; }
            deg = deg < 0 ? 0 : deg > 20 ? 20 : deg;
            want = deg | (int32_t)sc->type[step] << 8 | (sc->acc[step] > 0 ? CH_SHARP : sc->acc[step] < 0 ? CH_FLAT : 0);
        }
        tag = want < 0 ? -1 : want | (step + 1) << 16;
    }
    if (want >= 0 && !nl) { lay[nl].key = want; lay[nl++].pad = CUR_INST; }       /* the sequence's, with the pad chosen now */
    uint32_t sig = (uint32_t)tag;                  /* what sounds: the chords and their pads */
    for (int k = 0; k < nl; k++) sig = sig * 2654435761u + (uint32_t)lay[k].key * 257u + lay[k].pad + 1u;
    if (tag != cur_chord || sig != cur_sig) {
        cur_chord = tag; cur_sig = sig;
        chord_on(-1, 0, 0);                        /* the old ones let go */
        cloud_want = 0;
        uint16_t pm = 0;
        for (int k = 0; k < nl && k < NLAY; k++) {
            if (lay[k].pad >= NPRE) continue;            /* a key voice plays single notes: below */
            chord_on(lay[k].key, lay[k].pad, k);
            if (lay[k].pad == PRE_LUMI) cloud_want = 1;
            for (int j = 0; j < CHTYPE[lay[k].key >> 8 & 31].n; j++)
                pm |= (uint16_t)(1u << (((scale_note(lay[k].key & 255) + ch_acc(lay[k].key) + CHTYPE[lay[k].key >> 8 & 31].iv[j]) % 12 + 12) % 12));
        }
        pad_pcs = pm;
    }
    {
        int32_t kwant = -1;
        uint8_t kvo = 0;
        for (int k = 0; k < nl && k < NLAY; k++)
            if (lay[k].pad >= NPRE) { kwant = lay[k].key; kvo = (uint8_t)(lay[k].pad - NPRE); break; }
        key_voice = kvo; key_want = kwant;
    }

    float b = 0.0f;
    if (st.playing || st.slice >= 0) b = break_frame(spb);
    float bass = bass_frame(spb);
    b *= (float)st.brk_vol * 0.009f;

    const preset_t *p = &PRE[st.pad];
    /* ENV and LFO: the knobs' factors, worked out now and then */
    static float att_mul = 1.0f, rel_mul = 1.0f, tone_mul = 1.0f, tone_air, vib, trem, hz, period, sweep, pump = 1.0f;
    static uint32_t tick;
    if (!(tick++ & 63u)) {
        float a = (float)shape[SH_ATT] - 50.0f, r = (float)shape[SH_REL] - 50.0f, t = (float)shape[SH_TONE] - 50.0f;
        att_mul = fm_exp2f(a < 0.0f ? -a * 0.12f : -a * 0.08f);       /* left: at once; right: very slowly */
        rel_mul = fm_exp2f(r < 0.0f ? -r * 0.1f : -r * 0.06f);        /* left: cut; right: a long tail */
        tone_mul = fm_exp2f(t * 0.04f);                                /* two octaves of filter either way */
        tone_air = t > 0.0f ? t * 0.012f : 0.0f;
        float w = (float)shape[SH_WOB] / 50.0f, m = (float)shape[SH_TREM] / 50.0f;
        vib = w <= 1.0f ? p->vib * w : p->vib + (0.016f - p->vib) * (w - 1.0f);
        trem = m <= 1.0f ? p->trem * m : p->trem + (0.45f - p->trem) * (m - 1.0f);
        int rt = shape[SH_RATE];                                       /* 50: the preset's own speed; else in time */
        static const uint8_t SIXT[8] = {64, 32, 16, 8, 4, 3, 2, 1};
        period = rt == 50 ? 0.0f : (float)SIXT[rt < 50 ? rt * 4 / 50 : 4 + (rt - 51) * 4 / 50];
        hz = p->hz > 0.0f ? p->hz : 1.0f;
        sweep = (float)shape[SH_SWEEP] * 0.009f;
        pump = (float)shape[SH_PUMP] / 50.0f;
    }
    if (period > 0.0f && st.playing)         /* locked to the bar */
        lfo_pos = FRAC((float)((uint32_t)(song >> 32) % 64u) / period
                       + (float)(uint32_t)(song >> 8 & 0xFFFFFFu) / 16777216.0f / period);
    else
        lfo_pos = FRAC(lfo_pos + (period > 0.0f ? 1.0f / (period * spb) : hz / SR));
    float lfo = fm_sin_turns(lfo_pos);
    vib_mul = 1.0f + vib * lfo;
    float pl = 0.0f, pr = 0.0f;
    for (int i = 0; i < NVOICES; i++) {
        voice_t *v = &vo[i];
        if (!v->on) continue;
        if (v->gate) v->rel = v->rel0 * rel_mul;
        v->env += v->gate ? (1.0f - v->env) * fm_clampf(v->att * att_mul, 0.0f, 0.01f) : -v->env * v->rel;
        if (!v->gate && v->env < 0.005f) { v->on = 0; continue; }
        float s = v_read(v) * v->env * v->gain;
        pl += s * v->l;
        pr += s * v->r;
    }
#ifndef SYN_SAT
#define SYN_SAT 1
#endif
#if SYN_SAT                                  /* a soft saturation: the odd harmonics a warm analogue stage adds, more on the loud chords */
    {
        float x = pl * 2.0f, y = pr * 2.0f;
        x = fm_clampf(x, -3.0f, 3.0f); y = fm_clampf(y, -3.0f, 3.0f);
        pl = x * (27.0f + x * x) / (27.0f + 9.0f * x * x) * 0.63f;
        pr = y * (27.0f + y * y) / (27.0f + 9.0f * y * y) * 0.63f;
    }
#endif
    static float fl, fr;
    float k = fm_clampf((0.08f + 0.0092f * (float)st.color) * p->tone * tone_mul, 0.02f, 1.0f);
    if (sweep > 0.0f) {                      /* SWEEP: closes and opens again over four bars */
        static float at;
        at = st.playing ? (float)((uint32_t)(song >> 32) % 64u) / 64.0f : FRAC(at + 1.0f / (64.0f * spb));
        k *= 1.0f - sweep * (0.5f - 0.5f * fm_sin_turns(FRAC(at + 0.25f)));
        if (k < 0.012f) k = 0.012f;
    }
    float cd = cloud_frame(cloud_want);
    pl += cd;
    pr += cd;
    fl += (pl - fl) * k;
    fr += (pr - fr) * k;
    static float dl, dr;                         /* above 50, COLOR also lifts the treble */
    float air = (st.color > 50 ? (float)(st.color - 50) * 0.012f : 0.0f) + tone_air;
    dl += (fl - dl) * 0.35f;
    dr += (fr - dr) * 0.35f;
    float tl = fl + (fl - dl) * air, tr = fr + (fr - dr) * air;
    float ab = fm_fabsf(b);
    duck_env += (ab - duck_env) * (ab > duck_env ? 0.01f : 0.0008f);
    float duck = 1.0f - fm_clampf(fm_clampf(duck_env, 0.0f, 0.45f) * pump, 0.0f, 0.9f);
    float g = (float)st.pad_vol * 0.0011f * 1.585f * duck;       /* +4 dB: the pads sit low, under the break */
    pl = tl * g * (1.0f - trem * (0.5f + 0.5f * lfo));       /* both sides breathe together */
    pr = tr * g * (1.0f - trem * (0.5f + 0.5f * lfo));
    float kyl, kyr;
    key_frame(spb, &kyl, &kyr);
    pl += kyl; pr += kyr;
    float sl = shots_frame() * 0.4f, sr = sl;    /* their own channel on FX and EDIT, never ducked */
    float ql = bass, qr = bass;

    float t16;
    if (st.playing)
        t16 = (float)((uint32_t)(song >> 32) & 15u) + (float)(uint32_t)(song >> 8 & 0xFFFFFFu) / 16777216.0f;
    else {
        free16 += 1.0f / spb;
        if (free16 >= 16.0f) free16 -= 16.0f;
        t16 = free16;
    }
    fx_ramp();
    float bl = b, br = b;
    float *ch[NT][2] = {{&bl, &br}, {&pl, &pr}, {&ql, &qr}, {&sl, &sr}};
    for (int i = 0; i < NT; i++) {
        fx_process(i, ch[i][0], ch[i][1], t16, spb);
        eq_process(i, ch[i][0], ch[i][1]);
        dj_process(i, ch[i][0], ch[i][1]);
    }

    /* delay: dotted eighth */
    uint32_t dly = (uint32_t)(spb * 3.0f);
    if (dly > 8191u) dly = 8191u;
    float e = FROM16(echo[(ei - dly) & 8191u]);
    float in = 0.0f;
    for (int i = 0; i < NT; i++) in += 0.5f * (*ch[i][0] + *ch[i][1]) * fx_dl[i];
    echo[ei & 8191u] = TO16(in + e * 0.5f);
    ei++;

    /* reverb; FREEZE holds the tail and lets nothing new in from the frozen part */
    float frz = 0.0f, rk = 0.0f;
    for (int i = 0; i < NT; i++) {
        if (fxg[i][FX_FREEZE] > frz) frz = fxg[i][FX_FREEZE];
        if (fxg[i][FX_REVERB] > rk) rk = fxg[i][FX_REVERB];
    }
    float fb = 0.70f + 0.0026f * (float)st.space, wet = 0.012f * (float)st.space, damp = 0.75f;
    if (wet < 0.5f * rk) wet = 0.5f * rk;
    if (wet < 0.6f * frz) wet = 0.6f * frz;
    fb += (0.999f - fb) * frz;
    damp += (1.0f - damp) * frz;
    static uint32_t caught[NT];              /* FREEZE first takes in two sixteenths, loud, then closes */
    float send[NT];
    for (int i = 0; i < NT; i++) {
        send[i] = i == T_BREAK ? 0.08f * fx_rv[i] + 0.3f * fxg[i][FX_REVERB] : fx_rv[i];
        if (!(fx_mask[i] & 1u << FX_FREEZE)) caught[i] = 0;
        else if (caught[i] < (uint32_t)(2.0f * spb)) { caught[i]++; if (i == T_BREAK) send[i] = 0.4f; }
        else send[i] *= 1.0f - fxg[i][FX_FREEZE];
    }
    float it = st.intro ? intro_frame() : 0.0f;
    if (st.intro) { fb = 0.86f; wet = 0.8f; }
    pl += it;
    pr += it;
    float rl = 0.0f, rr = 0.0f;
    for (int i = 0; i < NT; i++) rl += *ch[i][0] * send[i], rr += *ch[i][1] * send[i];
    rl += kyl * 0.30f; rr += kyr * 0.30f;
    float wet2[2];
    PLAT_FAR(reverb)(rl, rr, fb, damp, wet2);
    float wl = wet2[0], wr = wet2[1];
    float cg = 0.0f, cl = 0.0f, cr = 0.0f;
    for (int i = 0; i < NT; i++) if (fxg[i][FX_CYMBAL] > cg) cg = fxg[i][FX_CYMBAL];
    cymbal_frame(spb, cg, &cl, &cr);
    float l = bl + pl + ql + sl + e * 0.7f + wl * wet + cl, r = br + pr + qr + sr + e * 0.7f + wr * wet + cr;
    *outl = l / (1.0f + 0.25f * fm_fabsf(l));
    *outr = r / (1.0f + 0.25f * fm_fabsf(r));
    if (st.playing) {
        uint32_t before = (uint32_t)(song >> 36);
        song += (uint32_t)(4294967296.0f / spb);
        if ((uint32_t)(song >> 36) != before) {      /* the bar line */
            if (fill_on) {
                fill_on = 0;
                if (st.scn_next != st.scn) {          /* the new break, at the tempo we were going */
                    float keep = st.bpm;
                    uint32_t old = st.scn;
                    uint16_t own = scene[old].bpm;
                    scene_enter(st.scn_next, 0);
                    scene[old].bpm = own;
                    st.bpm = keep;
                    song = 0;
                    brk_off = 0;
                }
            } else if (fill_req || st.scn_next != st.scn) {
                fill_kind = fill_req ? (uint8_t)(fill_req - 1u) : fill_next++;
                fill_req = 0;
                fill_on = 1;
            }
        }
    }
}
