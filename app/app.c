/* SPDX-License-Identifier: MPL-2.0 */
/* MemCard UI. HOME switches BREAK / PAD, PRESETS picks the scene (BREAK) or the pad sound (PAD), SEQ the pad
 * steps, FX the effects, GLO the CPU meter. PLAY starts and stops. */
#include "fastmath.h"
#include "engine.h"
#include "card.h"

static const uint8_t WK[16] = PLAT_WHITE_KEYS, BK[11] = PLAT_BLACK_KEYS;
/* the keys that stand for a set of pitch classes (one bit each, C = 0): a white key plays a note of D minor, so the white key of
 * that note; a note outside it goes to the black key at its place on the keyboard (the first key is F); B, which no key plays, to the key of Bb */
static uint32_t pc_keys(uint32_t pcs)
{
    uint32_t m = 0;
    for (int pc = 0; pc < 12; pc++) {
        if (!(pcs >> pc & 1u)) continue;
        int scale = 0;
        for (int k = 0; k < 16; k++)
            if ((scale_note(k + 2) % 12) == pc) { m |= 1u << WK[k]; scale = 1; }
        if (scale) continue;
        if (pc == 11) { m |= 1u << WK[3] | 1u << WK[10]; continue; }
        for (int idx = (pc + 7) % 12; idx < 27; idx += 12)
            for (int j = 0; j < 11; j++)
                if (BK[j] == idx) m |= 1u << idx;
    }
    return m;
}
static const char *const ROOTS[7] = {"D", "E", "F", "G", "A", "Bb", "C"};

#define NHELP 4u                             /* pages of the guide, before the CPU's */
enum { PG_BREAK, PG_PAD, PG_SEQ, PG_FX, PG_GLO, PG_EQ, PG_ENV, PG_LFO, PG_BASS, PG_TRK };
#define FX_ALL NT                            /* FX page target: break, pad or both */
#define FX_TAP 350u                          /* shorter than this latches, longer is momentary */
#define FX_CLEAR (NKEYS - 1)
_Static_assert(NFX == FX_CLEAR, "one key per effect");

static const char *brk_name(uint32_t i)
{
    static const char *const U[USLOTS] = {"USER 1", "USER 2", "USER 3", "USER 4", "USER 5", "USER 6"};
    return i < NBREAKS ? BREAKS[i].name : U[i - NBREAKS];
}

static struct {
    uint8_t page, home, cursor, row, fx_to, eq_to, help, hold;
    uint32_t row_t;                              /* when the tracker's cursor was last moved by hand: it follows the song after a pause */
    uint32_t keys, btn, msg_until, last_draw;
    uint32_t fx_lat[NT], fx_held, fx_before, fx_t[NFX];
    uint32_t cpu_peak, cpu_next, peak_at;
    char msg[24];
} ui;

void app_say(const char *a, const char *b)
{
    int n = 0;
    while (a && *a && n < 22) ui.msg[n++] = *a++;
    if (b && *b) { ui.msg[n++] = ' '; while (*b && n < 23) ui.msg[n++] = *b++; }
    ui.msg[n] = 0;
    ui.msg_until = plat_ms() + 1200u;
}

void app_init(void)
{
    scenes_init();
    st.slice = -1; st.audition = -1; st.shot = -1; st.keyv = -1; st.arp = 0;
    for (int k = 0; k < 16; k++) kset[k] = (keyset_t){2, 0, KM_LOOP, 0};
    for (int i = 0; i < NT; i++) st.djf[i] = 50;
    st.brk_vol = 80; st.pad_vol = 70; st.color = 70; st.motion = 30;
    st.bpm = 0.0f; st.space = scene[0].space;      /* 0: scene 1 takes its break's own tempo */
    scene_enter(1, 1);                             /* power-on: scene 2, MARS */
    tex_init();
    waves_init();
}

void app_panic(void) { rec_arm = 0; fill_on = fill_req = 0; st.playing = 0; st.seq_on = 0; st.audition = -1; st.rec = 0; st.shot = -1; loop_slice = -1; for (int i = 0; i < NVOICES; i++) vo[i].on = 0; }

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    static float pl, pr;
    static uint32_t half;
    float g = (float)master_q12 / 4096.0f * 16000000.0f;
    for (uint32_t i = 0; i < n; i++) {
        float l = pl, r = pr;
        if ((half ^= 1u)) {                    /* one sample computed out of two: interpolated */
            float nl, nr;
            engine_frame(&nl, &nr);
            l = (pl + nl) * 0.5f; r = (pr + nr) * 0.5f;
            pl = nl; pr = nr;
        }
        lr[2 * i] = clamp((int32_t)(l * g), -8388607, 8388607);
        lr[2 * i + 1] = clamp((int32_t)(r * g), -8388607, 8388607);
    }
}

static void num(char *t, int32_t v)
{
    char b[8]; int n = 0, i = 0;
    do b[n++] = (char)('0' + v % 10); while ((v /= 10) && n < 7);
    while (n) t[i++] = b[--n];
    t[i] = 0;
}

static void knob(int32_t d, volatile uint8_t *v, const char *name)
{
    if (!d) return;
    *v = (uint8_t)clamp((int32_t)*v + d * 4, 0, 100);
    app_say(name, "");
}

static void cat(char *t, const char *s) { while (*t) t++; while ((*t++ = *s++)) {} }

static int8_t acc;                         /* SEL + OCT: 1 sharp, -1 flat, 0 natural, for the chords played from the white keys */
static int32_t acc_bits(void) { return acc > 0 ? CH_SHARP : acc < 0 ? CH_FLAT : 0; }

static void chord_name(char *t, int32_t deg, int32_t type)
{
    t[0] = 0;
    if (deg < 0) { cat(t, "-"); return; }
    int32_t ac = type & 32 ? 1 : type & 64 ? -1 : 0;      /* altered: named by the note it lands on */
    static const char *const SH[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static const char *const FL[12] = {"C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"};
    cat(t, ac ? (ac > 0 ? SH : FL)[(scale_note(deg) + ac) % 12] : ROOTS[deg % 7]);
    cat(t, CHTYPE[type & 31].name);
}

static void say_chord(int32_t deg, int32_t type)
{
    char t[12];
    chord_name(t, deg, type);
    app_say(t, "");                          /* short: the beats stay in sight while playing */
}

static void dj_knob(int32_t d, int i, const char *name)     /* steps of 5: the middle is always met again */
{
    if (!d) return;
    int32_t v = clamp((int32_t)st.djf[i] + 5 * d, 0, 100);
    st.djf[i] = (uint8_t)v;
    char t[8];
    num(t, v == 50 ? 0 : v < 50 ? (50 - v) * 2 : (v - 50) * 2);
    app_say(name, v == 50 ? "OFF" : t);
}

static void fx_send(void);
static void trk_paint(int32_t o);
/* ---- SAVE: everything you set, kept over power-off ---- */
#define SAVE_MAGIC 0x4D435633u               /* "MCV3": a new layout takes a new one */
#define SAVE_MAGIC_OLD 0x4D435632u           /* "MCV2": the layout with five built-in scenes, read and moved over (migrate_old) */
typedef struct { int8_t prog[4]; uint8_t type[4]; uint8_t ltype, space; uint16_t bpm; } scene4_t;     /* a scene as it was saved before eight steps */
/* the layout before the two new breaks (0.9.3c and earlier): five built-in scenes, so the user slots were scenes 5 to 10 */
#define NBREAKS_OLD 5u
#define NALL_OLD (NBREAKS_OLD + USLOTS)
struct saved_old {
    uint32_t magic;
    scene4_t scene[NALL_OLD];                    /* the first four steps; the other four are at the end */
    keyset_t kset[16];
    int8_t loop_slice[32], loop_shot[32];    /* the first two bars; the rest are at the end, from 0.9.3 */
    int16_t loop_chord[32];
    uint32_t loop_n, fx_lat[2];
    uint8_t fx_am[2][NAM], eq[2][NEQ], djf[2];
    uint8_t scn, pad, brk_vol, pad_vol, color, motion, vary;
    int8_t oct;
    uint8_t shape[NSHAPE];                   /* added in 0.8: an older save stops before it */
    uint8_t bass_sel[NALL_OLD], bass_vol;        /* added in 0.9.1: the same */
    uint32_t x_lat[NT - 2];                  /* added in 0.9.2: bass and one-shot channels */
    uint8_t x_am[NT - 2][NAM], x_eq[NT - 2][NEQ], x_djf[NT - 2];
    int8_t bass_oct;                         /* added after 0.9.2: an older save stops before it */
    uint8_t loop_bars, loop_org;             /* the loop: its length in bars and its start (mod 256 sixteenths) */
    int8_t xl_slice[NLOOP - 32], xl_shot[NLOOP - 32];
    int16_t xl_chord[NLOOP - 32];
};

static struct saved {
    uint32_t magic;
    scene4_t scene[NALL];                    /* the first four steps; the other four are at the end */
    keyset_t kset[16];
    int8_t loop_slice[32], loop_shot[32];    /* the first two bars; the rest are at the end, from 0.9.3 */
    int16_t loop_chord[32];
    uint32_t loop_n, fx_lat[2];
    uint8_t fx_am[2][NAM], eq[2][NEQ], djf[2];
    uint8_t scn, pad, brk_vol, pad_vol, color, motion, vary;
    int8_t oct;
    uint8_t shape[NSHAPE];                   /* added in 0.8: an older save stops before it */
    uint8_t bass_sel[NALL], bass_vol;        /* added in 0.9.1: the same */
    uint32_t x_lat[NT - 2];                  /* added in 0.9.2: bass and one-shot channels */
    uint8_t x_am[NT - 2][NAM], x_eq[NT - 2][NEQ], x_djf[NT - 2];
    int8_t bass_oct;                         /* added after 0.9.2: an older save stops before it */
    uint8_t loop_bars, loop_org;             /* the loop: its length in bars and its start (mod 256 sixteenths) */
    int8_t xl_slice[NLOOP - 32], xl_shot[NLOOP - 32];
    int16_t xl_chord[NLOOP - 32];
    int8_t xs_prog[NALL][4];                 /* added in 0.9.4: steps 5 to 8 of each scene, and the accidentals of all eight */
    uint8_t xs_type[NALL][4];
    int8_t xs_acc[NALL][8];
    trk_t xtrk[NALL];                        /* added in 0.9.4: the tracker of each scene */
    int16_t lp_chord2[NLOOP];                /* added in 0.9.4: the loop's second layer of chords, and each layer's pad (a byte each) */
    uint8_t lp_pad[NLOOP], lp_pad2[NLOOP];
    uint8_t keyv, arp;                       /* the key voice (0 none, else 1 + its number) and the arpeggiator */
} sv;
_Static_assert(sizeof(struct saved) <= PLAT_STORE_MAX, "the saved state must fit one object");

static void state_save(void)
{
    scene[0].bpm = (uint16_t)st.bpm;
    scene[0].space = st.space;
    for (uint32_t i = 1; i < NALL; i++) { scene[i] = scene[0]; trk[i] = trk[0]; bass_sel[i] = bass_sel[0]; }     /* one progression, tracker and bass line for every break: written to each slot, as the old saves have them */
    memset(&sv, 0, sizeof sv);
    sv.magic = SAVE_MAGIC;
    for (uint32_t i = 0; i < NALL; i++) {
        for (int n = 0; n < 4; n++) {
            sv.scene[i].prog[n] = scene[i].prog[n]; sv.scene[i].type[n] = scene[i].type[n];
            sv.xs_prog[i][n] = scene[i].prog[n + 4]; sv.xs_type[i][n] = scene[i].type[n + 4];
        }
        sv.scene[i].ltype = scene[i].ltype; sv.scene[i].space = scene[i].space; sv.scene[i].bpm = scene[i].bpm;
        for (int n = 0; n < 8; n++) sv.xs_acc[i][n] = scene[i].acc[n];
    }
    memcpy(sv.kset, kset, sizeof kset);
    memcpy(sv.xtrk, trk, sizeof trk);
    for (int i = 0; i < NLOOP; i++) {
        if (i < 32) { sv.loop_slice[i] = loop[i].slice; sv.loop_shot[i] = loop[i].shot; sv.loop_chord[i] = loop[i].chord[0]; }
        else { sv.xl_slice[i - 32] = loop[i].slice; sv.xl_shot[i - 32] = loop[i].shot; sv.xl_chord[i - 32] = loop[i].chord[0]; }
        sv.lp_chord2[i] = loop[i].chord[1];
        sv.lp_pad[i] = loop[i].pad[0]; sv.lp_pad2[i] = loop[i].pad[1];
    }
    sv.loop_bars = loop_bars; sv.loop_org = (uint8_t)(loop_org & 255);
    sv.loop_n = loop_n;
    for (int i = 0; i < NT; i++) {
        uint32_t *lat = i < 2 ? &sv.fx_lat[i] : &sv.x_lat[i - 2];
        uint8_t *am = i < 2 ? sv.fx_am[i] : sv.x_am[i - 2], *q = i < 2 ? sv.eq[i] : sv.x_eq[i - 2];
        *lat = ui.fx_lat[i];
        *(i < 2 ? &sv.djf[i] : &sv.x_djf[i - 2]) = st.djf[i];
        for (int k = 0; k < NAM; k++) am[k] = fx_am[i][k];
        for (int k = 0; k < NEQ; k++) q[k] = eq_v[i][k];
    }
    sv.keyv = (uint8_t)(st.keyv + 1); sv.arp = st.arp;
    sv.scn = st.scn_next; sv.pad = st.pad; sv.oct = st.oct; sv.vary = st.vary;
    sv.brk_vol = st.brk_vol; sv.pad_vol = st.pad_vol; sv.color = st.color; sv.motion = st.motion;
    for (int i = 0; i < NSHAPE; i++) sv.shape[i] = shape[i];
    for (uint32_t i = 0; i < NALL; i++) sv.bass_sel[i] = bass_sel[i];
    sv.bass_vol = bass_vol;
    sv.bass_oct = bass_oct;
    app_say(plat_store_save(OBJ_SETTINGS, &sv, sizeof sv) ? "SAVE FAILED" : "SAVED", "");
}

/* the sizes a save can have, one per layout: the shape, the bass lines, the channels, the bass octave, the loop of 16 bars */
#define SZ8(S)  ((int)__builtin_offsetof(struct S, shape))
#define SZ9(S)  ((int)__builtin_offsetof(struct S, bass_sel))
#define SZ91(S) ((int)__builtin_offsetof(struct S, x_lat))
#define SZ92(S) ((int)((__builtin_offsetof(struct S, bass_oct) + 3u) & ~3u))
#define SZ93_OLD ((int)sizeof(struct saved_old))
#define SZ93_NEW ((int)((__builtin_offsetof(struct saved, xs_prog) + 3u) & ~3u))

static uint8_t migrated;                     /* the save came in the old layout: the two new scenes keep their defaults */
static int migrate_old(int n)                /* a save of the layout with five built-in scenes -> the layout with seven; the new size */
{
    int to = n == SZ8(saved_old) ? SZ8(saved) : n == SZ9(saved_old) ? SZ9(saved) : n == SZ91(saved_old) ? SZ91(saved)
           : n == SZ92(saved_old) ? SZ92(saved) : n == SZ93_OLD ? SZ93_NEW : 0;
    if (!to) return n;
    static struct saved nv;
    const struct saved_old *o = (const struct saved_old *)(const void *)&sv;
    memset(&nv, 0, sizeof nv);
    nv.magic = SAVE_MAGIC;
    for (uint32_t j = 0; j < NALL_OLD; j++) {                 /* the user slots moved up by the new built-in scenes */
        uint32_t k = j < NBREAKS_OLD ? j : j + (NBREAKS - NBREAKS_OLD);
        nv.scene[k] = o->scene[j];
        nv.bass_sel[k] = o->bass_sel[j];
    }
    memcpy(nv.kset, o->kset, sizeof nv.kset);
    memcpy(nv.loop_slice, o->loop_slice, sizeof nv.loop_slice); memcpy(nv.loop_shot, o->loop_shot, sizeof nv.loop_shot);
    memcpy(nv.loop_chord, o->loop_chord, sizeof nv.loop_chord);
    nv.loop_n = o->loop_n; memcpy(nv.fx_lat, o->fx_lat, sizeof nv.fx_lat);
    memcpy(nv.fx_am, o->fx_am, sizeof nv.fx_am); memcpy(nv.eq, o->eq, sizeof nv.eq); memcpy(nv.djf, o->djf, sizeof nv.djf);
    nv.scn = o->scn < NBREAKS_OLD ? o->scn : (uint8_t)(o->scn + (NBREAKS - NBREAKS_OLD));
    nv.pad = o->pad; nv.brk_vol = o->brk_vol; nv.pad_vol = o->pad_vol; nv.color = o->color; nv.motion = o->motion;
    nv.vary = o->vary; nv.oct = o->oct;
    memcpy(nv.shape, o->shape, sizeof nv.shape);
    nv.bass_vol = o->bass_vol;
    memcpy(nv.x_lat, o->x_lat, sizeof nv.x_lat); memcpy(nv.x_am, o->x_am, sizeof nv.x_am);
    memcpy(nv.x_eq, o->x_eq, sizeof nv.x_eq); memcpy(nv.x_djf, o->x_djf, sizeof nv.x_djf);
    nv.bass_oct = o->bass_oct; nv.loop_bars = o->loop_bars; nv.loop_org = o->loop_org;
    memcpy(nv.xl_slice, o->xl_slice, sizeof nv.xl_slice); memcpy(nv.xl_shot, o->xl_shot, sizeof nv.xl_shot);
    memcpy(nv.xl_chord, o->xl_chord, sizeof nv.xl_chord);
    memcpy(&sv, &nv, sizeof sv);
    migrated = 1;
    return to;
}

static void state_load(void)                 /* nothing saved (or another layout): the defaults stay */
{
    int n = plat_store_load(OBJ_SETTINGS, &sv, sizeof sv);
    migrated = 0;
    if (sv.magic == SAVE_MAGIC_OLD) n = migrate_old(n);
    int v8 = (int)__builtin_offsetof(struct saved, shape), v9 = (int)__builtin_offsetof(struct saved, bass_sel);
    int v91 = (int)__builtin_offsetof(struct saved, x_lat);
    int v92 = (int)((__builtin_offsetof(struct saved, bass_oct) + 3u) & ~3u);     /* 0.9.2's size */
    int v93 = (int)((__builtin_offsetof(struct saved, xs_prog) + 3u) & ~3u);       /* 0.9.3's */
    int v94 = (int)((__builtin_offsetof(struct saved, lp_chord2) + 3u) & ~3u);     /* 0.9.4 before the loop's pads */
    int cur = n == (int)sizeof sv || n == v94;                                      /* the layout with the tracker */
    if ((n != (int)sizeof sv && n != v8 && n != v9 && n != v91 && n != v92 && n != v93 && n != v94) || sv.magic != SAVE_MAGIC) return;
    if (n >= v91) {
        for (uint32_t i = 0; i < NALL; i++)
            if (!(migrated && i >= NBREAKS_OLD && i < NBREAKS)) bass_sel[i] = bass_pend[i] = sv.bass_sel[i];
        bass_vol = sv.bass_vol;
    }
    if (n != v8)
        for (int i = 0; i < NSHAPE; i++) shape[i] = sv.shape[i];
    for (uint32_t i = 0; i < NALL; i++) {     /* an older save has four steps: they go round twice */
        if (migrated && i >= NBREAKS_OLD && i < NBREAKS) continue;     /* the new scenes: their own rounds */
        int ext = cur;
        for (int k = 0; k < 4; k++) {
            scene[i].prog[k] = sv.scene[i].prog[k]; scene[i].type[k] = sv.scene[i].type[k];
            scene[i].prog[k + 4] = ext ? sv.xs_prog[i][k] : sv.scene[i].prog[k];
            scene[i].type[k + 4] = ext ? sv.xs_type[i][k] : sv.scene[i].type[k];
        }
        for (int k = 0; k < 8; k++) scene[i].acc[k] = ext ? (int8_t)clamp(sv.xs_acc[i][k], -1, 1) : 0;
        scene[i].ltype = sv.scene[i].ltype; scene[i].space = sv.scene[i].space; scene[i].bpm = sv.scene[i].bpm;
    }
    memcpy(kset, sv.kset, sizeof kset);
    if (cur)                                  /* the tracker: only what a row can hold stays */
        for (uint32_t i = 0; i < NALL; i++)
            for (int r = 0; r < TRK_ROWS; r++) {
                int8_t b = sv.xtrk[i].brk[r], a = sv.xtrk[i].bas[r], d = sv.xtrk[i].pad[r];
                trk[i].brk[r] = b >= 0 && b < 16 ? b : TRK_NONE;
                trk[i].bas[r] = a >= -24 && a <= 24 ? a : TRK_NONE;
                trk[i].pad[r] = d >= -13 && d <= 13 ? d : TRK_NONE;
            }
    int xl = cur || n == v93;                     /* an older save has two bars of loop */
    for (int i = 0; i < NLOOP; i++) {
        int in2 = i < 32;
        loop[i].slice = in2 ? sv.loop_slice[i] : xl ? sv.xl_slice[i - 32] : -1;
        loop[i].shot = in2 ? sv.loop_shot[i] : xl ? sv.xl_shot[i - 32] : -1;
        loop[i].chord[0] = in2 ? sv.loop_chord[i] : xl ? sv.xl_chord[i - 32] : -1;
        int pads = n == (int)sizeof sv;          /* an older save does not know the pads: its chords get the one saved */
        loop[i].pad[0] = pads && sv.lp_pad[i] < NPRE + NKEYV ? sv.lp_pad[i] : (sv.pad < NPRE ? sv.pad : 0);
        loop[i].chord[1] = pads && sv.lp_chord2[i] >= 0 ? sv.lp_chord2[i] : -1;
        loop[i].pad[1] = pads && sv.lp_pad2[i] < NPRE + NKEYV ? sv.lp_pad2[i] : 0;
    }
    loop_bars = xl && (sv.loop_bars == 2 || sv.loop_bars == 4 || sv.loop_bars == 8 || sv.loop_bars == 16) ? sv.loop_bars : 2;
    loop_org = xl ? sv.loop_org : 0;
    if (xl && !sv.loop_n) loop_bars = 16;
    loop_n = sv.loop_n;
    int full = cur || n == v92 || n == v93;
    bass_oct = xl ? (int8_t)clamp(sv.bass_oct, -1, 1) : 0;
    for (int i = 0; i < (full ? NT : 2); i++) {
        const uint8_t *am = i < 2 ? sv.fx_am[i] : sv.x_am[i - 2], *q = i < 2 ? sv.eq[i] : sv.x_eq[i - 2];
        ui.fx_lat[i] = i < 2 ? sv.fx_lat[i] : sv.x_lat[i - 2];
        st.djf[i] = i < 2 ? sv.djf[i] : sv.x_djf[i - 2];
        for (int k = 0; k < NAM; k++) fx_am[i][k] = am[k];
        for (int k = 0; k < NEQ; k++) eq_v[i][k] = q[k];
    }
    if (migrated)                            /* an old save's latched HALF is gone: that key is the cymbal now */
        for (int i = 0; i < NT; i++) ui.fx_lat[i] &= ~(1u << FX_CYMBAL);
    st.pad = sv.pad < NPRE ? sv.pad : 0; st.oct = sv.oct;
    st.keyv = n == (int)sizeof sv && sv.keyv >= 1 && sv.keyv <= NKEYV ? (int8_t)(sv.keyv - 1) : (int8_t)-1;
    st.arp = n == (int)sizeof sv && sv.arp < 4 ? sv.arp : 0; st.vary = sv.vary;
    st.brk_vol = sv.brk_vol; st.pad_vol = sv.pad_vol; st.color = sv.color; st.motion = sv.motion;
    uint32_t i = sv.scn < NALL && brk_size(sv.scn) ? sv.scn : 0u;
    if (i) { scene[0] = scene[i]; trk[0] = trk[i]; bass_sel[0] = bass_pend[0] = bass_sel[i]; }    /* the one we were in is the one for all */
    st.bpm = (float)scene[0].bpm;
    st.space = scene[0].space;
    scene_enter(i, 1);
    fx_send();
}

/* ---- FX page ---- */
static void fx_send(void)
{
    for (int i = 0; i < NT; i++)
        fx_mask[i] = ui.fx_lat[i] | (ui.fx_to == i || ui.fx_to == FX_ALL ? ui.fx_held : 0u);
}

static uint32_t fx_shown(void)               /* what is on for the chosen target (ALL: on both) */
{
    if (ui.fx_to < NT) return ui.fx_lat[ui.fx_to] | ui.fx_held;
    uint32_t all = ~0u;
    for (int i = 0; i < NT; i++) all &= ui.fx_lat[i];
    return all | ui.fx_held;
}

static void fx_keys(uint32_t keys)
{
    uint32_t down = keys & ~ui.keys, up = ui.keys & ~keys;
    for (int k = 0; k < NFX; k++) {
        uint32_t b = 1u << k;
        if (down & b) {                      /* remember how it was, for a tap */
            ui.fx_before = (ui.fx_before & ~b) | (fx_shown() & b);
            ui.fx_t[k] = plat_ms();
            ui.fx_held |= b;
        }
        if (up & ui.fx_held & b) {
            ui.fx_held &= ~b;
            if (plat_ms() - ui.fx_t[k] < FX_TAP)
                for (int i = 0; i < NT; i++)
                    if (ui.fx_to == i || ui.fx_to == FX_ALL)
                        ui.fx_lat[i] = ui.fx_before & b ? ui.fx_lat[i] & ~b : ui.fx_lat[i] | b;
        }
    }
    if (down >> FX_CLEAR & 1u)
        for (int i = 0; i < NT; i++)
            if (ui.fx_to == i || ui.fx_to == FX_ALL) ui.fx_lat[i] = 0;
    fx_send();
}

/* the list that opens when something that goes round is turned: it follows the knob and closes by itself */
enum { MN_NONE, MN_PAD, MN_SCENE, MN_TYPE, MN_MODE, MN_BASS, MN_FILL };
static const char *const BASSN[NBASSL] = {"STRAIGHT", "DEEP", "SYNCO", "ROLL", "BOUNCE", "2-STEP", "SUB ROLL", "REESE"};
static const char *const FILLN[NFILL + 1] = {"OFF", "FILL 1", "FILL 2", "FILL 3", "FILL 4", "FILL 5"};
#define MENU_MS 1500u
static const char *const MODE[NKMODE] = {"LOOP", "PING-PONG", "REVERSE", "ONE SHOT"};
static struct { uint8_t kind, sel; uint32_t until; } mn;
static void menu_open(uint8_t kind, uint32_t sel) { mn.kind = kind; mn.sel = (uint8_t)sel; mn.until = plat_ms() + MENU_MS; ui.msg_until = 0; }

static uint32_t wipe_t0;                     /* BREAK <-> PAD: the new page comes through shrinking squares */
#define WIPE_MS 700u
static void wipe(int32_t oy, int32_t h)      /* over a canvas that sits at row oy */
{
    int32_t t = (int32_t)(plat_ms() - wipe_t0);
    if (!wipe_t0 || t >= (int32_t)WIPE_MS) return;
    int32_t q = t * (15 + 14 + 8) / (int32_t)WIPE_MS;          /* the sweep, from the top left */
    for (int32_t by = oy / 16; by * 16 < oy + h; by++)
        for (int32_t bx = 0; bx < 15; bx++) {
            int32_t s = clamp(16 - (q - bx - by) * 2, 0, 16);
            if (s) cv_rect(bx * 16 + (16 - s) / 2, by * 16 - oy + (16 - s) / 2, s, s, C_BLACK);
        }
}

static void page(uint8_t p)                  /* keys already down do not count as new on the next page */
{
    if (ui.page == p) return;
    if ((p == PG_BREAK || p == PG_PAD || p == PG_BASS) && (ui.page == PG_BREAK || ui.page == PG_PAD || ui.page == PG_BASS))
        wipe_t0 = plat_ms() | 1u;
    ui.page = p;
    mn.kind = MN_NONE;
    if (p == PG_BREAK || p == PG_PAD || p == PG_BASS) ui.home = p;
    st.slice = -1;
    if (!ui.hold) st.audition = -1;
    if (p == PG_FX) ui.fx_to = ui.home == PG_PAD ? T_PAD : ui.home == PG_BASS ? T_BASS : T_BREAK;   /* open on what you were playing */
    if (p == PG_EQ) ui.eq_to = ui.home == PG_PAD ? T_PAD : ui.home == PG_BASS ? T_BASS : T_BREAK;
    ui.fx_held = 0;
    fx_send();
    ui.keys = plat_keys();
}

static void scene_step(int d)
{
    uint32_t i = st.scn_next;
    do i = (i + NALL + (d > 0 ? 1u : NALL - 1u)) % NALL; while (!brk_size(i));   /* skip empty slots */
    menu_open(MN_SCENE, i);
    if (st.playing) st.scn_next = (uint8_t)i;
    else scene_enter(i, 1);
}

/* SEL + SAVE: a new project. The working state goes back to what the firmware had at power-on (steps, tracker, loop, bass
 * line, key and pad voices, mix); what is saved on the card stays until SAVE is pressed again, so power-off brings it back. */
static void new_project(void)
{
    app_panic();
    scenes_init();
    loop_clear();
    undo_ok = 0; rec_arm = 0;
    for (int k = 0; k < 16; k++) kset[k] = (keyset_t){2, 0, KM_LOOP, 0};
    for (int i = 0; i < NT; i++) st.djf[i] = 50;
    for (uint32_t i = 0; i < NALL; i++) bass_sel[i] = bass_pend[i] = 0;
    bass_vol = 70; bass_oct = 0;
    st.slice = -1; st.audition = -1; st.shot = -1; st.keyv = -1; st.arp = 0;
    st.brk_vol = 80; st.pad_vol = 70; st.color = 70; st.motion = 30;
    st.bpm = 0.0f; st.space = scene[0].space;
    acc = 0;
    scene_enter(1, 1);
    ui.page = ui.home;
    app_say("NEW PROJECT", "");
}

static void input(void)
{
    uint32_t keys = plat_keys(), btn = plat_buttons(), down = btn & ~ui.btn;
    int32_t ds = plat_enc(EN_SELECT), da = plat_enc(EN_ALGO), dp = plat_enc(EN_PRESET);
    int32_t d1 = plat_enc(EN_K1), d2 = plat_enc(EN_K2), d3 = plat_enc(EN_K3), d4 = plat_enc(EN_K4);

    {                                        /* SEL alone (pressed and let go with nothing else touched): the tracker, and back */
        static uint8_t sel_used;
        if (down & 1u << B_SEL) sel_used = 0;
        if ((btn >> B_SEL & 1u) && ((down & ~(1u << B_SEL)) || d1 || d2 || d3 || d4 || ds || da || dp || (keys & ~ui.keys))) sel_used = 1;
        if ((ui.btn >> B_SEL & 1u) && !(btn >> B_SEL & 1u) && !sel_used) {
            if (ui.page == PG_TRK) page(ui.home);
            else if (ui.page == PG_BREAK || ui.page == PG_PAD || ui.page == PG_BASS) page(PG_TRK);
        }
    }
    if (da) {
        st.vary = (uint8_t)clamp((int32_t)st.vary + 5 * da, 0, 100);
        char t[8];
        num(t, st.vary);
        app_say("VARIATION", t);
    }
    int oct = (down >> B_OCTUP & 1u) - (down >> B_OCTDN & 1u);
    if (oct && (btn >> B_SEL & 1u)) {    /* SEL + OCT: the chords a semitone up (+) or down (-); again: natural */
        acc = (int8_t)(oct > 0 ? (acc > 0 ? 0 : 1) : (acc < 0 ? 0 : -1));
        app_say(acc > 0 ? "SHARP #" : acc < 0 ? "FLAT b" : "NATURAL", "");
    } else if (oct && ui.page == PG_BASS) {         /* in BASS the octave keys move the bass */
        bass_oct = (int8_t)clamp(bass_oct + oct, -1, 1);
        app_say("BASS OCTAVE", bass_oct > 0 ? "+1" : bass_oct < 0 ? "-1" : "0");
    } else if (oct) {
        st.oct = (int8_t)clamp(st.oct + oct, -1, 1);
        cur_chord = -1;                                  /* what is sounding moves too */
        app_say("PAD OCTAVE", st.oct > 0 ? "+1" : st.oct < 0 ? "-1" : "0");
    }
    if ((down & 1u << B_REC) && ui.page != PG_SEQ && ui.page != PG_TRK) {     /* REC: the loop on / off. SEL + REC: its length, 2 / 4 / 8 / 16 bars */
        if (btn >> B_SEL & 1u) {
            if (st.rec || rec_arm) app_say("STOP FIRST", "");
            else {
                loop_bars = (uint8_t)(loop_bars >= 16 ? 2 : loop_bars * 2);
                char t[12] = "";
                num(t, loop_bars);
                cat(t, " BARS");
                app_say("LOOP", t);
            }
        } else if (st.rec || rec_arm) {
            st.rec = rec_arm = 0;
            app_say("REC OFF", "");
        } else {
            arm_bar = -1;
            if (!st.playing) { st.restart = 1; st.playing = 1; }
            rec_arm = 1;
            ui.msg_until = 0;
        }
    }
    if ((down & 1u << B_ARP) && (btn >> B_SEL & 1u)) {     /* SEL + ARP: undo the last take, then empty the loop */
        st.rec = rec_arm = 0;
        if (undo_ok) {
            for (int i = 0; i < NLOOP; i++) loop[i] = undo_loop[i];
            loop_n = undo_n;
            undo_ok = 0;
            app_say("TAKE UNDONE", "");
        } else {
            loop_clear();
            app_say("LOOP CLEARED", "");
        }
    } else if ((down & 1u << B_ARP) && st.keyv >= 0 && (ui.home == PG_PAD || ui.page == PG_PAD)) {     /* a key voice: ARP arpeggiates, once for eighths, twice for sixteenths, three times for thirty-seconds, then off */
        st.arp = (uint8_t)((st.arp + 1u) % 4u);
        static const char *const AN[4] = {"ARP OFF", "ARP 8", "ARP 16", "ARP 32"};
        app_say(AN[st.arp], "");
    } else if (down & 1u << B_ARP) {         /* ARP: a chord stays on after its key */
        ui.hold = !ui.hold;
        if (!ui.hold) st.audition = -1;
        app_say(ui.hold ? "HOLD ON" : "HOLD OFF", "");
    }
    if (down & 1u << B_HOME)                 /* BREAK, PAD, BASS; from another page, back to the last one */
        page(ui.page == PG_BREAK ? PG_PAD : ui.page == PG_PAD ? PG_BASS : ui.page == PG_BASS ? PG_BREAK : ui.home);
    if (down & 1u << B_SEQ) {           /* once: the steps; again: the sequence on / off (HOME leaves) */
        if (ui.page != PG_SEQ) page(PG_SEQ);
        else {
            st.seq_on = !st.seq_on;
            if (st.seq_on && !st.playing) { st.restart = 1; st.playing = 1; }
            app_say(st.seq_on ? "SEQUENCE ON" : "SEQUENCE OFF", "");
        }
    }
    if (down & 1u << B_FX) page(ui.page == PG_FX ? ui.home : PG_FX);
    if (down & 1u << B_GLO) {               /* the guide, page by page; the last one is the CPU; then out */
        if (ui.page != PG_GLO) { ui.help = 0; page(PG_GLO); }
        else if (ui.help < NHELP) ui.help++;
        else page(ui.home);
    }
    if (down & 1u << B_EDIT) page(ui.page == PG_EQ ? ui.home : PG_EQ);
    if (down & 1u << B_ENV) page(ui.page == PG_ENV ? ui.home : PG_ENV);
    if (down & 1u << B_LFO) page(ui.page == PG_LFO ? ui.home : PG_LFO);
    /* BREAK or PAD: EDIT and GLO keep the keys, SELECT and PRESETS of the one you came from */
    int pad_mode = ui.page == PG_SEQ || ui.home == PG_PAD;
    int plays = ui.page == PG_BREAK || ui.page == PG_PAD || ui.page == PG_EQ || ui.page == PG_GLO
              || ui.page == PG_ENV || ui.page == PG_LFO || ui.page == PG_BASS;
    if (dp) {
        if (ui.page == PG_BASS) {                            /* the bass line, of this break */
            uint32_t i = (bass_pend[0] + (dp > 0 ? 1u : NBASSL - 1u)) % NBASSL;
            bass_pend[0] = (uint8_t)i;
            if (!st.playing) bass_sel[0] = (uint8_t)i;      /* playing: it waits for the next bar */
            menu_open(MN_BASS, i);
        } else if (ui.page == PG_TRK) {
            scene_step(dp);
        } else if (pad_mode) {       /* the pad sound */
            uint32_t n = NPRE + NKEYV, cur = st.keyv >= 0 ? NPRE + (uint32_t)st.keyv : st.pad;      /* the pads, then the keys */
            cur = (cur + n + (dp > 0 ? 1u : n - 1u)) % n;
            if (cur < NPRE) { st.pad = (uint8_t)cur; st.keyv = -1; }
            else st.keyv = (int8_t)(cur - NPRE);
            cur_chord = -1;                                  /* what is sounding moves to the new one */
            shape_reset();                                   /* each pad starts as it is */
            menu_open(MN_PAD, cur);
        } else
            scene_step(dp);
    }
    if ((down & 1u << B_SAVE) && (btn >> B_SEL & 1u)) new_project();
    else if (down & 1u << B_SAVE) state_save();
    if (down & 1u << B_PLAY) {
        if (st.playing) { app_panic(); if (st.scn_next != st.scn) scene_enter(st.scn_next, 1); }
        else { st.restart = 1; st.playing = 1; }
    }

    scene_t *sc = &scene[0];
    if (ui.page == PG_SEQ && (down & 1u << B_REC)) { sc->prog[ui.cursor] = -1; app_say("STEP CLEARED", ""); }
    if (ui.page == PG_TRK && (down & 1u << B_REC)) {         /* REC: the row goes back to the engine */
        trk[0].brk[ui.row] = trk[0].bas[ui.row] = trk[0].pad[ui.row] = TRK_NONE;
        app_say("ROW CLEARED", "");
    }
    if (ui.page == PG_FX)
        fx_keys(keys);
    else {
        for (int k = 0; k < 16; k++) {
            uint32_t bit = 1u << WK[k];
            if ((keys & bit) && !(ui.keys & bit)) {
                if (!pad_mode && ui.home != PG_BASS) st.slice = (int8_t)k;    /* in BASS the keys give it its chords */
                else {
                    int32_t type = sc->ltype, deg = k + 2;   /* the first white key is F: each plays its own note */
                    if (ui.page == PG_SEQ) { sc->prog[ui.cursor] = (int8_t)deg; sc->type[ui.cursor] = (uint8_t)type; sc->acc[ui.cursor] = acc; }
                    int32_t key = deg | type << 8 | acc_bits();
                    if (ui.hold && st.audition == key && ui.page != PG_SEQ)
                        st.audition = -1;                    /* the held chord's own key lets it go */
                    else {
                        st.audition = key;
                        say_chord(deg, type | (key >> 8 & 96));
                    }
                }
            } else if (!(keys & bit) && (ui.keys & bit)) {
                if (st.slice == k) st.slice = -1;
                if (!ui.hold && st.audition >= 0 && (st.audition & 255) == k + 2) st.audition = -1;
            }
        }
        if (plays) {                                         /* black keys: our effects and voices */
            for (uint32_t k = 0; k < NSHOTS; k++)
                if ((keys & ~ui.keys) >> BK[k] & 1u) {
                    st.shot = (int8_t)k;
                    app_say(SHOTS[k].name, "");
                }
        }
        if (ui.page == PG_SEQ)               /* the first eight black keys pick the step */
            for (int k = 0; k < NSTEPS; k++)
                if ((keys & ~ui.keys) >> BK[k] & 1u) ui.cursor = (uint8_t)k;
    }

    {                                        /* MIDI notes (USB, the TRS jack, Bluetooth) play the pads like the white keys: a note is a
                                              * chord on it, its type the scene's; a note outside D minor is the next one down, sharp */
        static int32_t held = -1;
        uint32_t pkt;
        int port;
        while (plat_midi_in(&pkt, &port)) {
            uint32_t sta = pkt >> 8 & 0xF0u, d1 = pkt >> 16 & 127u, d2 = pkt >> 24 & 127u;
            if (sta == 0x90u && d2) {
                static const int8_t DEG[12] = {0, 0, 1, 2, 2, 3, 3, 4, 5, 5, 6, 6}, SH[12] = {0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1};
                int32_t n = (int32_t)d1 - 50, r = ((n % 12) + 12) % 12, oct = (n - r) / 12;
                int32_t deg = clamp(7 * oct + DEG[r], 0, 20), ac = SH[r], type = sc->ltype;
                st.audition = deg | type << 8 | (ac ? CH_SHARP : 0);
                if (ui.page == PG_SEQ) { sc->prog[ui.cursor] = (int8_t)deg; sc->type[ui.cursor] = (uint8_t)type; sc->acc[ui.cursor] = (int8_t)ac; }
                held = (int32_t)d1;
                say_chord(deg, type | (ac ? 32 : 0));
            } else if (sta == 0x80u || (sta == 0x90u && !d2)) {
                if ((int32_t)d1 == held) { held = -1; if (!ui.hold) st.audition = -1; }
            }
        }
    }

    if (ds && !pad_mode && (ui.page == PG_BREAK || ui.page == PG_BASS)) {     /* SELECT: a fill */
        if (!st.playing) app_say("PLAY FIRST", "");
        else {
            fill_req = (uint8_t)clamp((int32_t)fill_req + (ds > 0 ? 1 : -1), 0, NFILL);
            menu_open(MN_FILL, fill_req);
        }
    } else if (ds) {
        if (ui.page == PG_EQ)
            ui.eq_to = (uint8_t)((ui.eq_to + NT + 1 + (ds > 0 ? 1 : -1)) % (NT + 1));
        else if (ui.page == PG_FX) {
            ui.fx_to = (uint8_t)((ui.fx_to + NT + 1 + (ds > 0 ? 1 : -1)) % (NT + 1));
            fx_send();
        } else if (ui.page == PG_TRK) {                          /* the tracker: SELECT walks the rows */
            ui.row = (uint8_t)((ui.row + TRK_ROWS + (ds > 0 ? 1 : -1)) % TRK_ROWS);
            ui.row_t = plat_ms();
        } else if (ui.page == PG_SEQ && !(btn >> B_SEL & 1u)) {  /* SEQ: SELECT walks the steps; with SEL held it changes the type */
            ui.cursor = (uint8_t)((ui.cursor + NSTEPS + (ds > 0 ? 1 : -1)) % NSTEPS);
        } else if (pad_mode) {                                  /* the chord type */
            int step = ui.page == PG_SEQ && sc->prog[ui.cursor] >= 0;
            int32_t t = (step ? sc->type[ui.cursor] : sc->ltype) + (ds > 0 ? 1 : -1);
            t = (t + NCHTYPES) % NCHTYPES;
            sc->ltype = (uint8_t)t;
            if (step) sc->type[ui.cursor] = (uint8_t)t;
            if (st.audition >= 0) st.audition = (st.audition & (255 | CH_SHARP | CH_FLAT)) | t << 8;
            menu_open(MN_TYPE, (uint32_t)t);
        }
    }

    if (ui.page == PG_EQ) {
        const int32_t d[NEQ] = {d1, d2, d3};
        for (int k = 0; k < NEQ; k++)
            for (int i = 0; i < NT; i++)
                if (d[k] && (ui.eq_to == i || ui.eq_to == FX_ALL))
                    eq_v[i][k] = (uint8_t)clamp((int32_t)eq_v[i][k] + 2 * d[k], 0, 100);
    } else if (ui.page == PG_FX) {
        const int32_t d[NAM] = {d1, d2, d3, d4};
        for (int k = 0; k < NAM; k++)
            for (int i = 0; i < NT; i++)
                if (d[k] && (ui.fx_to == i || ui.fx_to == FX_ALL))
                    fx_am[i][k] = (uint8_t)clamp((int32_t)fx_am[i][k] + 2 * d[k], 0, 100);
    } else if (ui.page == PG_TRK) {                          /* K1 the break, K2 the bass, K3 the pad, on the chosen row */
        trk_t *t = &trk[0];
        int8_t *c[3] = {&t->brk[ui.row], &t->bas[ui.row], &t->pad[ui.row]};
        const int32_t d[3] = {d1, d2, d3}, lo[3] = {0, -24, -13}, hi[3] = {15, 24, 13};
        for (int k = 0; k < 3; k++) {
            if (!d[k]) continue;
            ui.row_t = plat_ms();                                       /* the cursor stays put while a value is being set */
            int32_t v;
            if (*c[k] == TRK_NONE) v = k == 0 ? ui.row & 15 : 0;       /* first turn: the slice in order, the root, the step's chord */
            else v = *c[k] + d[k];
            if (v < lo[k]) v = TRK_NONE;                                /* below the lowest: back to the engine */
            else if (v > hi[k]) v = hi[k];
            *c[k] = (int8_t)v;
        }
        if (d4) { st.bpm = (float)clamp((int32_t)st.bpm + d4, 80, 220); app_say("TEMPO", ""); }
    } else if (ui.page == PG_BREAK && st.slice >= 0) {       /* a key held: slice length and pitch */
        keyset_t *k = &kset[st.slice];
        char t[8];
        if (d1) { k->len = (uint8_t)clamp((int32_t)k->len + d1, 1, 8); num(t, k->len); app_say("LENGTH", t); }
        if (d2) {
            k->pitch = (int8_t)clamp(k->pitch + d2, -12, 12);
            num(t + 1, k->pitch < 0 ? -k->pitch : k->pitch);
            t[0] = k->pitch < 0 ? '-' : '+';
            app_say("PITCH", t);
        }
        if (d3) { k->mode = (uint8_t)clamp(k->mode + (d3 > 0 ? 1 : -1), 0, NKMODE - 1); menu_open(MN_MODE, k->mode); }
        if (d4) { k->decay = (uint8_t)clamp(k->decay + d4, 0, 10); num(t, k->decay); app_say("DECAY", k->decay ? t : "OFF"); }
    } else if (ui.page == PG_ENV || ui.page == PG_LFO) {
        static const char *const N[NSHAPE] = {"ATTACK", "RELEASE", "TONE", "PUMP", "WOBBLE", "TREMOLO", "RATE",
                                              "SWEEP"};
        const int32_t d[4] = {d1, d2, d3, d4};
        for (int k = 0; k < 4; k++) {
            int i = (ui.page == PG_LFO ? 4 : 0) + k;
            knob(d[k], &shape[i], N[i]);
        }
    } else if (ui.page != PG_GLO) {
        if (btn >> B_SEL & 1u) {
            dj_knob(d1, T_BREAK, "BREAK FILTER");
            dj_knob(d2, T_PAD, "PAD FILTER");
            knob(d3, &st.color, "COLOR");
            knob(d4, &st.motion, "MOTION");
        } else {
            knob(d1, &st.brk_vol, "BREAK");
            if (ui.page == PG_BASS) knob(d2, &bass_vol, "BASS");
            else knob(d2, &st.pad_vol, "PAD");
            knob(d3, &st.space, "SPACE");
            if (d4) { st.bpm = (float)clamp((int32_t)st.bpm + d4, 80, 220); app_say("TEMPO", ""); }
        }
    }
    ui.keys = keys;
    ui.btn = btn;

    uint32_t lit = btn | (st.playing ? 1u << B_PLAY : 0u), klit = keys;
    if (ui.fx_lat[0] | ui.fx_lat[1] | ui.fx_lat[2] | ui.fx_lat[3] | ui.fx_held) lit |= 1u << B_FX;
    for (int i = 0; i < NT; i++)             /* EDIT lit: the EQ is not flat */
        for (int k = 0; k < NEQ; k++)
            if (eq_v[i][k] != 50) lit |= 1u << B_EDIT;
    if (ui.page == PG_ENV) lit |= 1u << B_ENV;
    if (ui.page == PG_LFO) lit |= 1u << B_LFO;
    if (st.rec || (rec_arm && plat_ms() % 300u < 150u)) lit |= 1u << B_REC;
    if (st.keyv >= 0 ? st.arp : ui.hold) lit |= 1u << B_ARP;
    int8_t oct_lit = ui.page == PG_BASS ? bass_oct : st.oct;       /* the octave keys show the page's own */
    if (oct_lit < 0) lit |= 1u << B_OCTDN;
    if (oct_lit > 0) lit |= 1u << B_OCTUP;
    if (ui.page == PG_BREAK && st.playing) klit |= 1u << WK[brk_key];     /* the break runs along the keys */
    if (ui.page == PG_BASS && bass_pc >= 0) klit |= pc_keys(1u << bass_pc);                       /* the bass: its note */
    if (ui.page == PG_PAD) klit |= pc_keys(pad_pcs | (key_pc >= 0 ? 1u << key_pc : 0u));         /* the pad: the notes of its chord; a key voice: its note */
    if (ui.page == PG_SEQ) { lit |= 1u << B_SEQ; klit |= 1u << BK[ui.cursor]; }
    if (ui.page == PG_TRK) lit |= 1u << B_SEQ;
    if (ui.page == PG_FX) klit = fx_shown() | (fx_shown() ? 1u << FX_CLEAR : 0u);
    plat_glow(1);
    plat_leds(lit, klit);
}

void app_input_only(void) { input(); }

#include "psfont.h"

static void center(int32_t x, int32_t y, int32_t w, const felucca_font_t *f, const char *s, uint16_t c)
{
    ps_text(x + (w - ps_w(f, s)) / 2, y, f, s, c);
}



static void draw_break_wave(void)            /* the 16 slices */
{
    uint32_t len = brk_len;
    int32_t now = st.slice >= 0 ? st.slice
                : st.playing ? (int32_t)brk_key : -1;
    for (int i = 1; i < 16; i++) cv_rect(8 + i * 14, 2, 1, 27, LINE);
    if (now >= 0) cv_rect(8 + now * 14, 0, 14, 29, HI);
    for (int x = 0; x < 224; x++) {
        uint32_t a = (uint32_t)x * len / 224u;
        int32_t m = 0;
        for (uint32_t i = a; i < a + len / 224u; i += 4) {
            int32_t v = brk_pcm[i] < 0 ? -brk_pcm[i] : brk_pcm[i];
            if (v > m) m = v;
        }
        int32_t h = 1 + m * 13 / 32768;
        cv_rect(8 + x, 16 - h, 1, 2 * h, x / 14 == now ? C_BLACK : SOFT);
    }
    ps_text(8, 29, &FONT_XS, brk_name(st.scn), SOFT);     /* the break, as the pad's name is on its page */
}

static void draw_pad_wave(void)              /* the pad sample, with the playhead of the lowest sounding note */
{
    if (st.keyv >= 0) {                      /* a key voice: its plucked line, brighter while a note sounds */
        static const uint8_t DK[NKEYV] = {70, 110, 90, 140, 50, 60};      /* how long each rings */
        static const uint8_t FK[NKEYV] = {9, 12, 14, 11, 17, 10};         /* and how fast it wobbles */
        int lit = key_pc >= 0;
        for (int x = 0; x < 224; x++) {
            int32_t e = 13 * (int32_t)DK[st.keyv] / ((int32_t)DK[st.keyv] + x);
            float ph = (float)x * (float)FK[st.keyv] / 224.0f;
            int32_t h = 1 + (int32_t)((float)e * fm_fabsf(fm_sin_turns(ph - (float)(int)ph)));
            cv_rect(8 + x, 16 - h, 1, 2 * h, lit && x < 112 ? HI : SOFT);
        }
    } else {
    const voice_t *v = 0;
    for (int i = 0; i < NVOICES; i++)
        if (vo[i].on && vo[i].gate && (!v || vo[i].inc < v->inc)) v = &vo[i];
    const preset_t *p = &PRE[st.pad];
    uint32_t src = p->a >= S_DREAM ? p->a : p->b;         /* the computed side, if there is one: its cycle is drawn */
    const int16_t *tab = src >= S_DREAM ? synpool + syn_off[src - S_DREAM][1] : waves[src];   /* a made wave (DUNE) draws its own shape */
    float k = src >= S_DREAM ? 13.0f / 30000.0f : 13.0f / 17000.0f;
    int32_t head = v && v->tab ? (int32_t)(v->frac * 224.0f / (float)WLEN) : -100;
    for (int x = 0; x < 224; x++) {
        int32_t h = 1 + (tab ? (int32_t)fm_fabsf((float)tab[x * WLEN / 224] * k) : 6), d = x - head;
        cv_rect(8 + x, 16 - h, 1, 2 * h, d >= -7 && d < 7 ? HI : SOFT);
    }
    }
    char t[24] = "";
    if (ui.page == PG_ENV) cat(t, "ENV: ");
    if (ui.page == PG_LFO) cat(t, "LFO: ");
    cat(t, st.keyv >= 0 ? KEYN[st.keyv] : PRE[st.pad].name);
    cat(t, st.keyv >= 0 ? " KEY" : " PAD");
    ps_text(8, 29, &FONT_XS, t, t[3] == ':' ? HI : SOFT);
    if (ui.page == PG_PAD && (st.keyv < 0 || st.arp))       /* the chord type of the white keys, which used to be at the top (a key voice: the chord it arpeggiates) */
        ps_text(8 + ps_w(&FONT_XS, t) + 10, 29, &FONT_XS, CHTYPE[scene[0].ltype].name, HI);
    if (acc && (st.keyv < 0 || st.arp)) ps_text(8 + ps_w(&FONT_XS, t) + 14 + ps_w(&FONT_XS, CHTYPE[scene[0].ltype].name), 29, &FONT_XS, acc > 0 ? "#" : "b", HI);
    if (st.keyv >= 0 && st.arp && ui.page == PG_PAD) {     /* the arpeggiator's rate, between the name and where HOME goes */
        static const char *const AT[3] = {"ARP 8", "ARP 16", "ARP 32"};
        int32_t x0 = 8 + ps_w(&FONT_XS, t) + 40, x1 = 232 - ps_w(&FONT_XS, "HOME: BASS") - 6;
        ps_text(x0 + (x1 - x0 - ps_w(&FONT_XS, AT[st.arp - 1])) / 2, 29, &FONT_XS, AT[st.arp - 1], HI);
    }
}

static void draw_bass(void)                  /* the line's two bars, note by note; line 0 is the break's own shape */
{
    uint32_t line = bass_sel[0] % NBASSL, step = (uint32_t)(song >> 32) % 32u;
    {                                        /* each note a wave, tighter the higher; the sounding one runs */
        static const uint32_t KICKS[NBREAKS] = {0x01010001u, 0x10410041u, 0x04050405u, 0x0C050C05u, 0x15551555u, 65665u};
        uint32_t scn = st.scn % NBREAKS;
        bnote_t list[32];
        int n = 0;
        if (line) {
            for (int i = 0; i < 9; i++)
                if (BLINE[scn][line - 1u][i].len) list[n++] = BLINE[scn][line - 1u][i];
        } else
            for (int k = 0; k < 32; k++)
                if (KICKS[scn] >> k & 1u) list[n++] = (bnote_t){(uint8_t)k, 0, 2};
        cv_rect(8, 15, 224, 1, LINE);
        for (int i = 0; i < n; i++) {
            const bnote_t *q = &list[i];
            int iv = q->iv == 99 ? 3 : q->iv, len = q->len * 7 - 1;
            int on = st.playing && step >= q->at && step < (uint32_t)q->at + q->len;
            float f = 0.55f * fm_exp2f((float)iv / 12.0f) / 6.2831853f;
            float run = on ? (float)(plat_ms() % 1000u) * 0.003f : 0.0f;
            int prev = 0;
            for (int d = 0; d < len && q->at * 7 + d < 224; d++) {
                int h = 13 - d * 6 / (len + 1);
                if (d < 3) h = h * (d + 1) / 4;
                float ph = (float)d * f + 4.0f - run;
                int y = (int)((float)h * fm_sin_turns(ph - (float)(int)ph));
                int lo = y < prev ? y : prev, hi = y < prev ? prev : y;
                cv_rect(8 + q->at * 7 + d, 15 + lo, 1, hi - lo + 2, on ? INK : HI);
                prev = y;
            }
        }
    }
    ps_text(8, 29, &FONT_XS, BASSN[bass_pend[0] % NBASSL], line == bass_pend[0] % NBASSL ? SOFT : HI);   /* the pick; gold until it plays */
}

static void draw_bottom(void)
{
    cv_begin(240, 72, C_BLACK);
    if (ui.page == PG_TRK) trk_paint(-144);          /* the tracker goes on, in place of the wave */
    else if (ui.page == PG_BREAK) draw_break_wave();
    else if (ui.page == PG_BASS) draw_bass();
    else draw_pad_wave();
    if (ui.page == PG_PAD || ui.page == PG_BREAK || ui.page == PG_BASS) {     /* where HOME goes, gently pulsing */
        const char *h = ui.page == PG_PAD ? "HOME: BASS" : ui.page == PG_BASS ? "HOME: BREAK" : "HOME: PADS&KEYS";
        uint32_t t = plat_ms() % 900u;
        int32_t k = (int32_t)(t < 450u ? t : 900u - t) * 256 / 450;            /* 0..256 and back */
        int32_t x = 232 - ps_w(&FONT_XS, h);
        ps_text(x, 29, &FONT_XS, h, k > 128 ? INK : SOFT);
    }
    const char *const KN[4] = {ui.page == PG_TRK ? "K1 BREAK" : "BREAK", ui.page == PG_TRK ? "K2 BASS" : ui.page == PG_BASS ? "BASS" : "PAD",
                               ui.page == PG_TRK ? "K3 PAD" : "SPACE", "BPM"};
    static const char *const SN[NSHAPE] = {"ATTACK", "RELEASE", "TONE", "PUMP", "WOBBLE", "TREMOLO", "RATE", "SWEEP"};
    const int shaping = ui.page == PG_ENV || ui.page == PG_LFO, at = ui.page == PG_LFO ? 4 : 0;
    const int32_t v[4] = {st.brk_vol, ui.page == PG_BASS ? bass_vol : st.pad_vol, st.space, ((int32_t)st.bpm - 80) * 100 / 140};
    for (int i = 0; i < 4; i++) {
        int32_t x = 4 + i * 59;
        if (i == 3 && !shaping) {             /* the tempo by its name */
            char t[12] = "BPM ";
            num(t + 4, (int32_t)st.bpm);
            center(x, 40, 55, &FONT_XS, t, st.playing ? HI : SOFT);
        } else
            center(x, 40, 55, &FONT_XS, shaping ? SN[at + i] : KN[i], SOFT);
        if (ui.page == PG_TRK) continue;      /* the knobs write the row: no volumes to show */
        cv_rect(x + 2, 52, 51, 4, LINE);
        cv_rect(x + 2, 52, 51 * (shaping ? shape[at + i] : v[i]) / 100, 4, HI);
    }
    if (ui.page == PG_TRK) center(0, 49, 240, &FONT_XS, "SELECT ROW   REC CLEAR   SEL BACK", SOFT);
    center(0, 59, 240, &FONT_XS, "MemCard ver. " APP_VERSION "  by alb:bis", PS_FAINT);
    wipe(168, 72);
    cv_blit(0, 168);
}

/* a day in 24 minutes (one minute an hour), from 06:00 when the intro ends */
static uint32_t day_t0;
static float day_hour(void)
{
    return (float)((plat_ms() - day_t0 + 6u * 60000u) % (24u * 60000u)) / 60000.0f;
}

/* the beats as four cut gems of one shape, our own drawing: red, green, violet, yellow. d, m, l: the facets' shades; w: glint */
static const char *const GEM[13] = {
    "....lllllll....", "...lwwllllmm...", "..lwwllllmmmm..", ".llllllmmmmmmm.", "lllllllmmmmmmmd", "mlllmmmmmmmdddd",
     ".mmmmmmmmddddd.", "..mmmmmmddddd..", "...mmmmddddd...", "....mmmdddd....", ".....mmddd.....", "......mdd......",
     ".......d......."};
static const uint8_t GEM_RGB[4][3] = {{224, 32, 48}, {24, 184, 72}, {118, 52, 210}, {255, 196, 16}};

static void gem(int32_t x, int32_t y, int which, int lit)
{
    const uint8_t *c = GEM_RGB[which];
    int k = lit ? 256 : 88;                  /* waiting its turn: the same stone in the shade */
    uint16_t m = RGB(c[0] * k >> 8, c[1] * k >> 8, c[2] * k >> 8);
    uint16_t d = RGB(c[0] * k >> 9, c[1] * k >> 9, c[2] * k >> 9);
    uint16_t l = RGB((c[0] + 255) / 2 * k >> 8, (c[1] + 255) / 2 * k >> 8, (c[2] + 255) / 2 * k >> 8);
    uint16_t w = lit ? RGB(255, 255, 255) : l;
    for (int r = 0; r < 13; r++)
        for (int i = 0; i < 15; i++) {
            char p = GEM[r][i];
            if (p != '.') cv_pset(x + i, y + r, p == 'd' ? d : p == 'm' ? m : p == 'l' ? l : w);
        }
}

static void draw_beats(void)                 /* in the header: the bar's four beats, the one playing lit and raised */
{
    int32_t beat = st.playing ? (int32_t)((uint32_t)(song >> 34) & 3u) : -1;
    for (int b = 0; b < 4; b++) {
        int lit = rec_arm ? b <= beat : b == beat;           /* counting in: they fill up, all red */
        int32_t x = 80 + b * 22, y = lit ? 4 : 7;
        gem(x, y, rec_arm ? 0 : b, lit);
        if (lit && !rec_arm) {               /* a glint at its shoulder */
            uint16_t w = RGB(255, 255, 255);
            cv_rect(x + 13, y - 2, 1, 5, w);
            cv_rect(x + 11, y, 5, 1, w);
        }
    }
}

static void draw_menu(void)                  /* over the picture, a window as the old consoles had them */
{
    uint32_t now = plat_ms();
    if (!mn.kind || now >= mn.until) { mn.kind = MN_NONE; return; }
    static const char *const TITLE[7] = {"", "PADS & KEYS", "BREAK", "CHORD", "MODE", "BASS LINE", "FILL"};
    static const char *const BY[7] = {"", "PRESETS", "PRESETS", "SELECT", "K3", "PRESETS", "SELECT"};
    uint8_t list[24];
    int n = 0, at = 0;
    int all = mn.kind == MN_PAD ? (int)(NPRE + NKEYV) : mn.kind == MN_SCENE ? (int)NALL : mn.kind == MN_TYPE ? NCHTYPES : mn.kind == MN_BASS ? NBASSL : mn.kind == MN_FILL ? NFILL + 1 : NKMODE;
    for (int i = 0; i < all; i++)
        if (mn.kind != MN_SCENE || brk_size((uint32_t)i)) {
            if (i == mn.sel) at = n;
            list[n++] = (uint8_t)i;
        }
    int rows = n < 5 ? n : 5, first = n <= 5 ? 0 : (at + n - 2) % n;
    int32_t w = 150, h = 34 + rows * 18, x = (240 - w) / 2, y = (144 - h) / 2;
    cv_rect(x, y, w, h, RGB(214, 208, 244));                      /* the bevel: light, then shade */
    cv_rect(x + 2, y + 2, w - 2, h - 2, RGB(88, 76, 150));
    for (int r = 0; r < h - 6; r++)                               /* blue, deeper towards the bottom */
        cv_rect(x + 3, y + 3 + r, w - 6, 1, RGB(44 - 30 * r / h, 40 - 28 * r / h, 112 - 66 * r / h));
    ps_text(x + 10, y + 8, &FONT_XS, TITLE[mn.kind], HI);
    ps_text(x + w - 10 - ps_w(&FONT_XS, BY[mn.kind]), y + 8, &FONT_XS, BY[mn.kind], SOFT);
    cv_rect(x + 8, y + 22, w - 16, 1, RGB(130, 118, 200));
    for (int r = 0; r < rows; r++) {
        int i = list[(first + r) % n], on = i == mn.sel;
        int32_t ry = y + 28 + r * 18;
        char t[20] = "";
        if (mn.kind == MN_SCENE) {
            cat(t, brk_name((uint32_t)i));
        } else if (mn.kind == MN_PAD) {
            cat(t, (uint32_t)i < NPRE ? PRE[i].name : KEYN[i - (int)NPRE]);
            cat(t, (uint32_t)i < NPRE ? " PAD" : " KEY");
        } else
            cat(t, mn.kind == MN_TYPE ? CHTYPE[i].name : mn.kind == MN_BASS ? BASSN[i]
                   : mn.kind == MN_FILL ? FILLN[i] : MODE[i]);
        if (on) cv_rect(x + 7, ry - 4, w - 14, 17, RGB(96, 78, 176));
        ps_text(x + 28, ry, &FONT_XS, t, on ? (now % 500u < 300u ? INK : HI) : SOFT);
        if (on && now % 500u < 350u)                              /* the pointer, blinking */
            for (int c = 0; c < 6; c++) cv_rect(x + 13 + c + (int)(now / 250u & 1u), ry - 2 + c, 1, 11 - 2 * c, HI);
    }
}



/* the tracker: the rows (two bars, 32 sixteenths) in three channels, each with its own wave above; the chosen row is the bar in the
 * middle, the sixteenth that sounds is marked at the left */
static void trk_paint(int32_t o)             /* drawn in two bands: o = 0 for the main area, -144 for the strip under it */
{
    static const char *const NN[12] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};
    static const char HEX[] = "0123456789ABCDEF";
    const uint16_t BAR = RGB(92, 66, 150), ALT = RGB(20, 17, 33), PLAYLN = RGB(160, 130, 40), DIM = RGB(70, 62, 104);
    const trk_t *t = &trk[0];
    const scene_t *sc = &scene[0];
    int32_t pr = st.playing ? (int32_t)((uint32_t)(song >> 32) & (TRK_ROWS - 1)) : -1;
    if (pr >= 0 && plat_ms() - ui.row_t > 3000u) ui.row = (uint8_t)pr;      /* the list scrolls with the song; a turn by hand holds it for three seconds */
    int32_t step = st.playing ? (int32_t)((uint32_t)(song >> 37) % NSTEPS) : ui.cursor;
    int32_t sdeg = sc->prog[step] >= 0 ? sc->prog[step] : 0, stype = sc->type[step] | (sc->acc[step] > 0 ? 32 : sc->acc[step] < 0 ? 64 : 0);
    int32_t broot = 26 + (scale_note(sdeg) + sc->acc[step] - 26) % 12;
    char s[16];
    ps_text(3, o + 1, &FONT_XS, "RW", SOFT); ps_text(27, o + 1, &FONT_XS, "BREAK", HI);
    ps_text(100, o + 1, &FONT_XS, "BASS", HI); ps_text(166, o + 1, &FONT_XS, "PAD", HI);
    cv_rect(0, o + 11, 240, 1, LINE);
    /* the three waves: the break (its whole loop, the slice that sounds lit), the bass note, the pad's own cycle */
    {
        int32_t now = st.playing ? (int32_t)brk_key : -1;
        for (int x = 0; x < 70; x++) {
            uint32_t a = (uint32_t)x * brk_len / 70u;
            int32_t m = 0;
            for (uint32_t i = a; i < a + brk_len / 70u; i += 16) {
                int32_t v = brk_pcm[i] < 0 ? -brk_pcm[i] : brk_pcm[i];
                if (v > m) m = v;
            }
            int32_t h = 1 + m * 7 / 32768;
            cv_rect(25 + x, o + 20 - h, 1, 2 * h, x * 16 / 70 == now ? HI : SOFT);
        }
        for (int x = 0; x < 62; x++) {
            float ph = (float)x / 62.0f * 2.0f, u = 2.4f * fm_sin_turns(FRAC(ph));
            float w = u / (1.0f + fm_fabsf(u)) * 1.3f + 0.22f * fm_sin_turns(FRAC(2.0f * ph));
            int32_t h = (int32_t)fm_fabsf(w * 7.0f) + 1;
            cv_rect(99 + x, o + 20 - h, 1, 2 * h, SOFT);
        }
        const preset_t *p = &PRE[st.pad];
        uint32_t src = p->a >= S_DREAM ? p->a : p->b;
        const int16_t *tab = src >= S_DREAM ? synpool + syn_off[src - S_DREAM][1] : waves[src];
        float k = src >= S_DREAM ? 7.0f / 30000.0f : 7.0f / 17000.0f;
        for (int x = 0; x < 72; x++) {
            int32_t h = 1 + (tab ? (int32_t)fm_fabsf((float)tab[x * WLEN / 72] * k) : 3);
            cv_rect(164 + x, o + 20 - h, 1, 2 * h, SOFT);
        }
    }
    cv_rect(0, o + 30, 240, 1, LINE);
    for (int r = 0; r < 13; r++) {
        int32_t row = ((int32_t)ui.row + r - 6 + TRK_ROWS) % TRK_ROWS, y = o + 31 + r * 11;
        if (r == 6) cv_rect(0, y, 240, 11, BAR);
        else if (row & 4) cv_rect(0, y, 240, 11, ALT);
        if (row == pr) {                              /* the sixteenth that sounds: a gold tab and a thin frame, no fill */
            cv_rect(0, y, 3, 11, HI);
            cv_rect(3, y, 237, 1, PLAYLN); cv_rect(3, y + 10, 237, 1, PLAYLN);
        }
        s[0] = HEX[row >> 4]; s[1] = HEX[row & 15]; s[2] = 0;
        ps_text(4, y + 2, &FONT_XS, s, (row & 3) ? SOFT : HI);
        if (t->brk[row] != TRK_NONE) { s[0] = 'S'; s[1] = HEX[t->brk[row] & 15]; s[2] = 0; ps_text(27, y + 2, &FONT_XS, s, INK); }
        else ps_text(27, y + 2, &FONT_XS, "...", DIM);
        if (t->bas[row] != TRK_NONE) {
            int32_t m = broot + t->bas[row];
            s[0] = NN[m % 12][0]; s[1] = NN[m % 12][1]; s[2] = (char)('0' + m / 12 - 1); s[3] = 0;
            ps_text(100, y + 2, &FONT_XS, s, INK);
        } else ps_text(100, y + 2, &FONT_XS, "...", DIM);
        if (t->pad[row] != TRK_NONE) {
            chord_name(s, clamp(sdeg + t->pad[row], 0, 20), stype);
            ps_text(166, y + 2, &FONT_XS, s, INK);
        } else if (!row) { chord_name(s, sdeg, stype); ps_text(166, y + 2, &FONT_XS, s, r == 6 ? INK : SOFT); }
        else ps_text(166, y + 2, &FONT_XS, "...", DIM);
    }
    cv_rect(23, o + 12, 1, 162, LINE); cv_rect(97, o + 12, 1, 162, LINE); cv_rect(162, o + 12, 1, 162, LINE);
}

static void draw_body(void)
{
    char t[12];
    if (ui.page == PG_TRK) {
        cv_begin(240, 144, C_BLACK);
        trk_paint(0);
        draw_menu();
        cv_blit(0, 24);
        return;
    }
    if (ui.page != PG_SEQ) {                 /* BREAK and PAD: the same view */
        uint32_t in = (uint32_t)(song >> 26) & 255u;         /* how far into the beat */
        card_pulse = !st.playing || in > 110u ? 0 : (int)(((song >> 34) & 3u) ? 150 : 256) * (int)(110u - in) / 110;
        sky_scene = st.scn < NBREAKS ? st.scn : -1;
        card_render(plat_ms(), (float)(plat_ms() % 6000u) / 6000.0f * 6.2831853f, day_hour());
        cv_begin(240, 144, C_BLACK);
        card_blit(0, 0);
        draw_menu();
        wipe(24, 144);
        cv_blit(0, 24);
        return;
    }
    const scene_t *sc = &scene[0];
    int32_t playing = st.playing ? (int32_t)((uint32_t)(song >> 37) % NSTEPS) : -1;
    cv_begin(240, 144, C_BLACK);
    for (int i = 0; i < NSTEPS; i++) {           /* two rows of four */
        int32_t x = 6 + (i & 3) * 58, y = i < 4 ? 28 : 70;
        cv_rect(x, y, 54, 34, i == playing ? RGB(92, 66, 150) : LINE);
        if (i == ui.cursor) cv_rect(x, y + 36, 54, 3, HI);
        chord_name(t, sc->prog[i], sc->type[i] | (sc->acc[i] > 0 ? 32 : sc->acc[i] < 0 ? 64 : 0));
        center(x, y + 12, 54, &FONT_XS, t, INK);
    }
    center(0, 4, 240, &FONT_XS, st.seq_on ? "SEQUENCE ON  (SEQ: STOP)" : "SEQ AGAIN: START", SOFT);
    center(0, 15, 240, &FONT_XS, "SELECT OR BLACK KEYS: PICK STEP", SOFT);
    center(0, 114, 240, &FONT_XS, "WHITE KEYS: CHORD", SOFT);
    center(0, 128, 240, &FONT_XS, "SEL+SELECT: TYPE   SEL+ARP: CLEAR", SOFT);
    draw_menu();
    cv_blit(0, 24);
}

/* FX page: all 27 keys, in three columns of nine, in key order; drawn in two bands of 120 rows */
static void draw_fx(void)
{
    static const char *const TO[NT + 1] = {"BREAK", "PAD", "BASS", "FX", "ALL"};
    static const char *const KEY[12] = {"F", "F#", "G", "Ab", "A", "Bb", "B", "C", "C#", "D", "Eb", "E"};
    static const char *const NAME[NFX] = {"CHORUS", "FLANGER", "PHASER", "DRIVE", "CRUSH", "REVERB", "DELAY",
        "LOWPASS", "HIPASS", "GATE 8", "GATE 16", "PUMP", "TREMOLO", "AUTOPAN", "VIBRATO", "WAH", "SWEEP",
        "FREEZE", "CYMBAL", "RADIO", "ROLL 8", "ROLL 16", "REVERSE", "TAPESTP", "GATE 3", "MUTE"};
    static const char *const AM[NAM] = {"CHORUS", "REVERB", "DELAY", "DRIVE"};
    const uint16_t tc[NT + 1] = {HI, RGB(170, 255, 130), RGB(255, 206, 60), RGB(170, 140, 255), INK};
    uint16_t col = tc[ui.fx_to];
    uint32_t on = fx_shown();
    char t[8];
    for (int band = 0; band < 2; band++) {
        int32_t o = -120 * band;
        cv_begin(240, 120, C_BLACK);
        for (int i = 0; i <= NT; i++) {
            int32_t x = 2 + 48 * i;
            if (i == ui.fx_to) cv_rect(x, o + 2, 45, 20, tc[i]);
            else cv_rect(x, o + 20, 45, 2, LINE);
            center(x, o + 7, 45, &FONT_XS, TO[i], i == ui.fx_to ? C_BLACK : SOFT);
        }
        for (int i = 0; i < NKEYS; i++) {
            int32_t x = 2 + 80 * (i / 9), y = o + 26 + 18 * (i % 9);
            int lit = i < NFX && (on >> i & 1u);
            const char *name = i < NFX ? NAME[i] : "CLEAR";
            cv_rect(x, y, 77, 16, lit ? col : RGB(34, 30, 52));
            ps_text(x + 2, y + 1, &FONT_XS, KEY[i % 12], lit ? C_BLACK : SOFT);
            ps_text(x + 75 - ps_w(&FONT_XS, name), y + 1, &FONT_XS, name, lit ? C_BLACK : i < NFX ? INK : HI);
        }
        for (int i = 0; i < NAM; i++) {
            int32_t x = 4 + 59 * i, v = fx_am[ui.fx_to < NT ? ui.fx_to : 0][i];
            ps_text(x, o + 192, &FONT_XS, AM[i], SOFT);
            num(t, v);
            ps_text(x, o + 209, &FONT_S, t, INK);
            cv_rect(x, o + 232, 52, 4, LINE);
            cv_rect(x, o + 232, 52 * v / 100, 4, col);
        }
        cv_blit(0, 120u * (uint32_t)band);
    }
}

/* EQ page: three faders; ALL shows the break's values */
static void draw_eq(void)
{
    static const char *const TO[NT + 1] = {"BREAK", "PAD", "BASS", "FX", "ALL"};
    static const char *const N[NEQ] = {"LOW", "MID", "HIGH"};
    const uint16_t tc[NT + 1] = {HI, RGB(170, 255, 130), RGB(255, 206, 60), RGB(170, 140, 255), INK};
    char t[8];
    for (int band = 0; band < 2; band++) {
        int32_t o = -120 * band;
        cv_begin(240, 120, C_BLACK);
        for (int i = 0; i <= NT; i++) {
            int32_t x = 2 + 48 * i;
            if (i == ui.eq_to) cv_rect(x, o + 2, 45, 20, tc[i]);
            else cv_rect(x, o + 20, 45, 2, LINE);
            center(x, o + 7, 45, &FONT_XS, TO[i], i == ui.eq_to ? C_BLACK : SOFT);
        }
        for (int k = 0; k < NEQ; k++) {
            int32_t x = 20 + 72 * k, v = eq_v[ui.eq_to < NT ? ui.eq_to : 0][k];
            cv_rect(x + 24, o + 46, 8, 140, LINE);
            cv_rect(x + 14, o + 116, 28, 1, SOFT);           /* flat */
            cv_rect(x + 8, o + 182 - v * 140 / 100, 40, 8, tc[ui.eq_to]);
            num(t, v);
            center(x, o + 196, 56, &FONT_S, t, INK);
            center(x, o + 220, 56, &FONT_XS, N[k], SOFT);
        }
        cv_blit(0, 120u * (uint32_t)band);
    }
}

/* GLO: a short guide, one window a page, and last the figures of the machine */
static const struct help_row { const char *key, *text; } HELP[NHELP][6] = {
    {{"HOME", "BREAK PAD BASS"}, {"PLAY", "START, STOP"}, {"PRESETS", "PAD, SCENE, BASS"}, {"K1-K4", "VOLUMES, BPM"},
     {"ALGO", "BREAK VARIATION"}, {"SAVE", "SEL: NEW PROJECT"}},
    {{"WHITE", "CHORDS / SLICES"}, {"SELECT", "CHORD / FILL"}, {"BLACK", "FX AND VOICES"}, {"ARP+K", "EDIT A SLICE"},
     {"SEQ", "STEPS, X2: ON"}, {"ARP", "HOLD CHORDS"}},
    {{"ENV", "PAD SHAPE"}, {"LFO", "PAD MOVEMENT"}, {"FX", "EFFECTS"}, {"EDIT", "EQUALIZER"},
     {"REC", "RECORD A LOOP"}, {"OCT -+", "OCTAVE"}},
    {{"SEL+K1", "BREAK FILTER"}, {"SEL+K2", "PAD FILTER"}, {"SEL+K3", "COLOR"}, {"SEL+K4", "MOTION"},
     {"SEL", "TRACKER"}, {"SEL+REC", "LOOP BARS"}},
};

/* how long a screen takes to draw, in tenths of a millisecond (the average of 16, and the longest), for the SYSTEM page */
static uint32_t glo_dmax, glo_davg, glo_dsum, glo_dn;
static void tenths(char *t, uint32_t v)
{
    uint32_t w = v / 10u; int k = 0;
    if (w >= 100u) t[k++] = (char)('0' + w / 100u % 10u);
    if (w >= 10u) t[k++] = (char)('0' + w / 10u % 10u);
    t[k++] = (char)('0' + w % 10u); t[k++] = '.'; t[k++] = (char)('0' + v % 10u); t[k] = 0;
}
static void draw_glo(void)
{
    static const char *const TITLE[NHELP + 1] = {"BASICS", "THE KEYS", "SHAPE IT", "WITH SEL", "SYSTEM"};
    static const char *const L[5] = {"CPU NOW %", "CPU PEAK %", "DROPOUTS", "VERSION", "DRAW MS"};
    uint32_t pg = ui.help, now = plat_ms();
    char v[4][20], n[4] = "1/5";
    num(v[0], (int32_t)plat_cpu_pct());
    num(v[1], (int32_t)ui.cpu_peak);
    num(v[2], (int32_t)plat_xruns());
    tenths(v[3], glo_davg); { char m[8]; tenths(m, glo_dmax); int k = 0; while (v[3][k]) k++; v[3][k++] = ' '; v[3][k++] = '('; for (int j = 0; m[j]; j++) v[3][k++] = m[j]; v[3][k++] = ')'; v[3][k] = 0; }
    n[0] = (char)('1' + pg); n[2] = (char)('1' + NHELP);
    for (int band = 0; band < 2; band++) {
        int32_t o = -120 * band;
        cv_begin(240, 120, C_BLACK);
        cv_rect(3, o + 3, 234, 234, RGB(214, 208, 244));             /* the menu's window, screen-sized */
        cv_rect(5, o + 5, 232, 232, RGB(88, 76, 150));
        for (int r = 0; r < 228; r++) cv_rect(6, o + 6 + r, 228, 1, RGB(44 - 30 * r / 228, 40 - 28 * r / 228, 112 - 66 * r / 228));
        ps_text(16, o + 16, &FONT_S, TITLE[pg], HI);
        ps_text(224 - ps_w(&FONT_XS, n), o + 20, &FONT_XS, n, SOFT);
        cv_rect(14, o + 40, 212, 1, RGB(130, 118, 200));
        for (int i = 0; i < 6; i++) {
            int32_t y = o + 54 + 24 * i;
            if (pg < NHELP) {
                cv_rect(14, y - 5, 78, 19, RGB(96, 78, 176));             /* the button's name, on a key of its own */
                cv_rect(14, y + 13, 78, 1, RGB(30, 24, 70));
                center(14, y, 78, &FONT_XS, HELP[pg][i].key, INK);
                ps_text(102, y, &FONT_XS, HELP[pg][i].text, INK);
            } else if (i < 5) {
                const char *val = i < 3 ? v[i] : i == 3 ? APP_VERSION : v[3];
                ps_text(16, y + i * 6, &FONT_S, L[i], SOFT);
                ps_text(224 - ps_w(&FONT_S, val), y + i * 6, &FONT_S, val, i == 1 ? INK : HI);
            }
        }
        cv_rect(14, o + 202, 212, 1, RGB(130, 118, 200));
        ps_text(16, o + 214, &FONT_XS, "HOME: EXIT", SOFT);
        const char *nx = pg < NHELP ? "GLO: NEXT" : "GLO: CLOSE";
        int32_t x = 224 - ps_w(&FONT_XS, nx);
        ps_text(x, o + 214, &FONT_XS, nx, now % 700u < 450u ? INK : HI);
        cv_blit(0, 120u * (uint32_t)band);
    }
}

#include "intro.h"

static struct { uint32_t t0; uint8_t pad, ltype, started; } in;

static void intro_end(void)
{
    st.intro = 0;
    st.audition = -1;
    st.pad = in.pad;
    state_load();                            /* after the intro, so it always sounds the same */
    day_t0 = plat_ms();
    ui.keys = plat_keys();
    ui.btn = plat_buttons();
    for (int r = 0; r < NE; r++) (void)plat_enc(r);
}

static void intro_step(void)
{
    uint32_t now = plat_ms();
    if (!in.started) { in.started = 1; in.t0 = now; }
    uint32_t ms = now - in.t0;
    if (ms >= INTRO_MS || (ms > 300u && (plat_keys() || plat_buttons()))) { intro_end(); return; }
    if (ms < INTRO_CUT) { st.pad = PRE_GLASS; st.audition = 7 | 3 << 8; }          /* our pads: GLASS, then AIR */
    else if (ms < INTRO_CUT + 1400u) { st.pad = PRE_AIR; st.audition = 5 | 3 << 8; }
    else st.audition = -1;
    if (now - ui.last_draw >= 33u) {
        ui.last_draw = now;
        if (ms < INTRO_CUT) intro_first(ms);
        else intro_name(ms);
    }
}

void app_splash(void)                        /* the intro's first frame, so nothing jumps */
{
    lcd_fill(0, 0, 240, 240, RGB(236, 232, 248));
    for (int y = 0; y < 240; y += 4) lcd_fill(0, (uint32_t)y, 240, 2, RGB(189, 166, 241));
}

/* HOME's three pages have a colour each: BREAK violet and orange, PAD mint, BASS gold */
static void theme(void)
{
    static const uint8_t P[3][7][3] = {
        {{232,228,250},{130,122,165},{255,170,120},{52,46,82},{178,164,244},{62,40,128},{84,78,118}},
        {{232,255,232},{90,160,100},{170,255,130},{26,66,38},{164,232,170},{18,84,44},{66,112,76}},
        {{255,246,218},{176,136,56},{255,206,60},{72,52,14},{244,212,130},{104,66,6},{122,98,50}}};
    int flat = ui.page == PG_FX || ui.page == PG_EQ || ui.page == PG_GLO || ui.page == PG_SEQ || ui.page == PG_TRK;
    int k = flat ? 0 : ui.home == PG_PAD ? 1 : ui.home == PG_BASS ? 2 : 0;
#define C(j) RGB(P[k][j][0], P[k][j][1], P[k][j][2])
    INK = C(0); SOFT = C(1); HI = C(2); LINE = C(3); TLOW = C(4); TSHADE = C(5); TFAINT = C(6);
#undef C
}

/* the battery as a small life bar, three steps: green, yellow, red; cyan on USB power; empty: not
   read. Centred on x 200 as the scene's name is on x 40, so the beats sit evenly between them */
static void battery(int lv)
{
    static const uint8_t col[4][3] = {{255, 70, 70}, {255, 210, 40}, {70, 235, 110}, {80, 210, 255}};
    int usb = lv == 4, n = usb ? 3 : lv < 0 ? 0 : lv > 3 ? 3 : lv;
    const uint8_t *c = col[usb ? 3 : n ? n - 1 : 0];
    int x = 186, y = 8, len = n * 8;
    cv_rect(x, y, 28, 8, RGB(200, 200, 220));
    cv_rect(x + 1, y + 1, 26, 6, RGB(10, 6, 24));
    for (int k = 0; k < 4; k++) {            /* glossy: light above, a bright line, dark below */
        int d = k == 1 ? 110 : 90 - k * 45;
        cv_rect(x + 2, y + 2 + k, len, 1, RGB(clamp(c[0] + d, 0, 255), clamp(c[1] + d, 0, 255), clamp(c[2] + d, 0, 255)));
    }
    for (int h = 1; h < 3; h++) cv_rect(x + 1 + h * 8, y + 1, 1, 6, RGB(10, 6, 24));
}

static void draw_loopbar(void)               /* under the header: the loop's bars; the one playing fills, the last one blinks */
{
    int n = loop_bars, armed = rec_arm && !st.rec;
    if (!(st.rec || armed || loop_n)) return;
    int32_t pos = st.playing ? loop_pos() : 0, bar = pos / 16, in = (pos % 16) * 16 + (int32_t)((uint32_t)song >> 28);   /* 0..255 */
    uint16_t on = st.rec ? RGB(255, 70, 70) : armed ? RGB(255, 170, 60) : HI, off = RGB(48, 40, 64);
    int32_t gap = 2, w = (232 - (n - 1) * gap) / n;
    int last = bar == n - 1 && st.playing;
    for (int b = 0; b < n; b++) {
        int32_t x = 4 + b * (w + gap), fill = armed || !st.playing ? 0 : b < bar ? w : b == bar ? w * in / 256 : 0;
        cv_rect(x, 21, w, 3, off);
        if (fill) cv_rect(x, 21, fill, 3, last && b == bar && (in >> 6 & 1) ? RGB(255, 255, 255) : on);
    }
}

static void draw(void)
{
    theme();
    char head[24] = "";
    if (ui.page == PG_FX) { draw_fx(); return; }
    if (ui.page == PG_GLO) { draw_glo(); return; }
    if (ui.page == PG_EQ) { draw_eq(); return; }
    /* top left: what the page is for (BREAK, PAD or BASS; the sequence, SEQ). The preset is at the bottom left. While a chord
     * is held with ARP, its name takes the place */
    int pad_page = ui.page == PG_PAD || ui.page == PG_ENV || ui.page == PG_LFO;
    cat(head, ui.page == PG_TRK ? "TRACKER" : ui.page == PG_SEQ ? "SEQ" : pad_page ? "PAD & KEYS" : ui.home == PG_BASS ? "BASS" : ui.home == PG_PAD ? "PAD & KEYS" : "BREAK");
    if (ui.page == PG_PAD && ui.hold && st.audition >= 0) { head[0] = 0; chord_name(head, st.audition & 255, st.audition >> 8); }
    cv_begin(240, 24, C_BLACK);
    int msg = plat_ms() < ui.msg_until;
    char count[8] = "REC  4";
    if (rec_arm) { count[5] = (char)('4' - ((uint32_t)(song >> 34) & 3u)); msg = 1; }
    const char *left = rec_arm ? count : msg ? ui.msg : head;
    ps_text(8, msg || rec_arm ? 7 : 8, &FONT_XS, left, msg ? HI : INK);   /* the page's name: small, level with the gems */
    if (rec_arm || !msg || ps_w(&FONT_XS, left) <= 68) draw_beats();
    draw_loopbar();
    battery(plat_battery());
    if (st.rec || loop_n)                    /* a dot by the battery: red recording, dim when there is a loop */
        cv_rect(230, 2, 5, 5, st.rec ? RGB(240, 60, 70) : SOFT);
    if (ui.hold && st.keyv < 0) {            /* ARP hold: a padlock, gold */
        uint16_t g = RGB(255, 196, 16), d = RGB(150, 108, 10);
        cv_rect(167, 5, 5, 2, g); cv_rect(166, 6, 2, 5, g); cv_rect(171, 6, 2, 5, g);
        cv_rect(164, 10, 11, 9, g); cv_rect(164, 18, 11, 1, d); cv_rect(174, 10, 1, 9, d); cv_rect(169, 13, 2, 3, C_BLACK);
    }
    cv_blit(0, 0);
    draw_body();
    draw_bottom();
}

void app_ui_init(void) { ui.page = ui.home = PG_BREAK; loop_clear(); in.pad = st.pad; st.intro = 1; plat_leds(0, 0); }

void app_frame(void)
{
    if (st.intro) { intro_step(); return; }
    input();
    /* CPU peak: the worst reading of the last two to four seconds */
    uint32_t cpu = plat_cpu_pct(), now = plat_ms();
    if (cpu > ui.cpu_next) ui.cpu_next = cpu;
    if (cpu > ui.cpu_peak) ui.cpu_peak = cpu;
    if (now - ui.peak_at >= 2000u) { ui.peak_at = now; ui.cpu_peak = ui.cpu_next; ui.cpu_next = 0; }
    if (now - ui.last_draw >= 33u) {
        ui.last_draw = now;
        uint32_t t0 = plat_ticks24(); draw();
        uint32_t us10 = (plat_ticks24() - t0) / (PLAT_TICKS_PER_US * 100u);
        if (us10 > glo_dmax) glo_dmax = us10;
        glo_dsum += us10; if (++glo_dn >= 16u) { glo_davg = glo_dsum / glo_dn; glo_dsum = glo_dn = 0; }
    }
}

/* ---- files for the computer: the 6 slots (fm1-base's companion protocol) ---- */
int app_file_busy(void) { return st.playing; }

int app_file(uint32_t i, plat_file_info_t *f)
{
    if (i >= USLOTS) return -1;
    uint32_t n = user_len(i);
    f->name = brk_name(NBREAKS + i);
    f->kind = PLAT_FK_SAMPLE;
    f->flags = PLAT_FF_READ | PLAT_FF_WRITE | PLAT_FF_DELETE;
    f->size = n ? 8u + (n + 1u) / 2u : 0u;
    f->room = USLOT_BYTES;
    return 0;
}

int app_file_read(uint32_t i, uint32_t off, void *dst, uint32_t n)
{
    const uint8_t *p = i < USLOTS ? plat_data(uslot(i)) : 0;
    if (!p || off > USLOT_BYTES || n > USLOT_BYTES - off) return -1;
    for (uint32_t k = 0; k < n; k++) ((uint8_t *)dst)[k] = p[off + k];
    return 0;
}

static void slot_gone(uint32_t i)            /* the slot is changing: if it was playing, back to scene 1 */
{
    if (st.scn == NBREAKS + i || st.scn_next == NBREAKS + i) scene_enter(0, 1);
}

int app_file_begin(uint32_t i, uint32_t size)
{
    if (i >= USLOTS || size < 16u || size > USLOT_BYTES) return -1;
    slot_gone(i);
    scene[NBREAKS + i].bpm = 0;                /* a new loop: its own tempo again */
    if (plat_data_erase(uslot(i))) return -1;
    uw.erased = 0x1000u;
    return 0;
}

int app_file_write(uint32_t i, uint32_t off, const void *src, uint32_t n)
{
    const uint8_t *s = src;
    if (i >= USLOTS || off > USLOT_BYTES || n > USLOT_BYTES - off) return -1;
    while (uw.erased < off + n) {
        if (plat_data_erase(uslot(i) + uw.erased)) return -1;
        uw.erased += 0x1000u;
    }
    while (n && off < 8u) { uw.head[off++] = *s++; n--; }   /* the header stays in RAM */
    return n ? plat_data_write(uslot(i) + off, s, n) : 0;
}

int app_file_commit(uint32_t i, uint32_t size, uint32_t crc)
{
    const uint8_t *p = i < USLOTS ? plat_data(uslot(i)) : 0;
    if (!p || size < 16u || size > USLOT_BYTES) return -1;
    uint32_t c = crc_add(0xFFFFFFFFu, uw.head, 8u);
    if ((crc_add(c, p + 8, size - 8u) ^ 0xFFFFFFFFu) != crc) return -2;
    uint32_t len = mc_rd32(uw.head + 4);
    if (mc_rd32(uw.head) != 0x3142434Du || len > USER_MAX || 8u + (len + 1u) / 2u != size) return -1;
    if (plat_data_write(uslot(i), uw.head, 8u)) return -1;
    app_say(brk_name(NBREAKS + i), "LOADED");
    return 0;
}

int app_file_delete(uint32_t i)
{
    if (i >= USLOTS) return -1;
    slot_gone(i);
    return plat_data_erase(uslot(i));
}

#ifdef PLAT_HOST
/* for tests: "load SLOT FILE.mcb" does the same steps as the computer */
int app_host_cmd(const char *cmd, const char *a, const char *b, const char *c, const char *d)
{
    if (strcmp(cmd, "load")) return 0;
    static uint8_t buf[USLOT_BYTES + 1];
    FILE *fp = fopen(b, "rb");
    uint32_t i = (uint32_t)atoi(a), n = fp ? (uint32_t)fread(buf, 1, sizeof buf, fp) : 0;
    if (fp) fclose(fp);
    int r = app_file_begin(i, n);
    for (uint32_t off = 0; !r && off < n; off += 512u)
        r = app_file_write(i, off, buf + off, n - off < 512u ? n - off : 512u);
    if (!r) r = app_file_commit(i, n, crc_add(0xFFFFFFFFu, buf, n) ^ 0xFFFFFFFFu);
    printf("  load slot %u: %s (%u samples)\n", i, r ? "FAILED" : "ok", user_len(i));
    return 1;
}
int app_expect(const char *what, int *got) { (void)what; (void)got; return 0; }
#endif
