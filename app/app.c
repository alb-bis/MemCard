/* SPDX-License-Identifier: MPL-2.0 */
/* MemCard: HOME = il break (tasti bianchi le slice, neri gli effetti), SEQ = il giro di pad. PLAY avvia. */
#include "fastmath.h"
#include "engine.h"
#include "card.h"

static const uint8_t WK[16] = PLAT_WHITE_KEYS, BK[11] = PLAT_BLACK_KEYS;
static const char *const FXN[11] = {"R8", "R16", "R32", "REV", "FRZ", "HALF", "STOP", "GATE", "LPF", "HPF", "ECHO"};
static const char *const CHORD[7] = {"DM9", "EM7B5", "FMAJ9", "GM9", "AM7", "BBMAJ9", "C9"};

static const char *brk_name(uint32_t i)
{
    static const char *const U[USLOTS] = {"USER 1", "USER 2", "USER 3", "USER 4", "USER 5", "USER 6"};
    return i < NBREAKS ? BREAKS[i].name : U[i - NBREAKS];
}

static struct {
    uint8_t page, cursor, order[16], n;
    uint32_t keys, btn, msg_until, last_draw;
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
    static const int8_t giro[NSTEPS] = {0, 5, 3, 4};   /* Dm9 Bbmaj9 Gm9 Am7 */
    for (int i = 0; i < NSTEPS; i++) st.prog[i] = giro[i];
    st.bpm = 170.0f; st.slice = -1; st.audition = -1; st.slen = 2;
    st.brk_vol = 80; st.pad_vol = 60; st.color = 50; st.motion = 30; st.space = 60; st.grain = 20; st.filt = 50;
    brk_load(0);
    st.brk_next = 0;
    tex_init();
}

void app_panic(void) { st.playing = 0; st.audition = -1; for (int i = 0; i < NVOICES; i++) vo[i].on = 0; }

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    static float pl, pr;
    static uint32_t half;
    float g = (float)master_q12 / 4096.0f * 16000000.0f;
    for (uint32_t i = 0; i < n; i++) {
        float l = pl, r = pr;
        if ((half ^= 1u)) {                    /* un campione calcolato ogni due: interpolato */
            float nl, nr;
            engine_frame(&nl, &nr);
            l = (pl + nl) * 0.5f; r = (pr + nr) * 0.5f;
            pl = nl; pr = nr;
        }
        lr[2 * i] = clamp((int32_t)(l * g), -8388607, 8388607);
        lr[2 * i + 1] = clamp((int32_t)(r * g), -8388607, 8388607);
    }
}

static void knob(uint32_t e, volatile uint8_t *v, const char *name)
{
    int32_t d = plat_enc((int)e);
    if (!d) return;
    *v = (uint8_t)clamp((int32_t)*v + d * 4, 0, 100);
    app_say(name, "");
}

static void input(void)
{
    uint32_t keys = plat_keys(), btn = plat_buttons(), down = btn & ~ui.btn;
    if (down & 1u << B_HOME) ui.page = 0;
    if (down & 1u << B_SEQ) ui.page = 1;
    if (down & 1u << B_PLAY) {
        if (st.playing) { st.playing = 0; app_panic(); }
        else { st.restart = 1; st.playing = 1; }
    }
    if (ui.page == 1 && (down & 1u << B_REC)) { st.prog[ui.cursor] = -1; app_say("CASELLA VUOTA", ""); }
    for (int k = 0; k < 16; k++) {
        uint32_t bit = 1u << WK[k];
        if ((keys & bit) && !(ui.keys & bit)) {
            if (ui.page == 0) st.slice = (int8_t)k;
            else {
                st.prog[ui.cursor] = (int8_t)k;
                st.audition = (int8_t)k;
                app_say("ACCORDO", CHORD[k % 7]);
            }
        } else if (!(keys & bit) && (ui.keys & bit)) {
            if (st.slice == k) st.slice = -1;
            if (st.audition == k) st.audition = -1;
        }
    }
    uint32_t fx = 0;
    for (int k = 0; k < 11; k++)
        if (keys >> BK[k] & 1u) fx |= 1u << k;
    st.fx = fx;

    int32_t d;
    if ((d = plat_enc(EN_SELECT)) != 0) { st.bpm = (float)clamp((int32_t)st.bpm + d, 80, 220); app_say("TEMPO", ""); }
    if ((d = plat_enc(EN_ALGO)) != 0) {
        if (ui.page == 0) {
            uint32_t i = st.brk_next;
            do i = (i + NALL + (d > 0 ? 1u : NALL - 1u)) % NALL; while (!brk_size(i));   /* salta gli slot vuoti */
            st.brk_next = (uint8_t)i;
            app_say(brk_name(i), st.playing ? "IN CODA" : "");
            if (!st.playing) brk_load(st.brk_next);
        } else
            ui.cursor = (uint8_t)((ui.cursor + NSTEPS + (d > 0 ? 1 : -1)) % NSTEPS);
    }
    if (ui.page == 0 && st.slice >= 0) {             /* tasto tenuto: lunghezza e pitch della slice */
        if ((d = plat_enc(EN_K1)) != 0) st.slen = (uint8_t)clamp((int32_t)st.slen + d, 1, 8);
        if ((d = plat_enc(EN_K2)) != 0) st.spitch = (int8_t)clamp(st.spitch + d, -12, 12);
    } else if (btn >> B_SEL & 1u) {
        knob(EN_K1, &st.filt, "FILTRO PAD");
        knob(EN_K2, &st.space, "SPAZIO");
    } else if (ui.page == 0) {
        knob(EN_K1, &st.brk_vol, "BREAK"); knob(EN_K2, &st.pad_vol, "PAD");
        knob(EN_K3, &st.space, "SPAZIO"); knob(EN_K4, &st.grain, "GRANA");
    } else {
        knob(EN_K1, &st.color, "COLORE"); knob(EN_K2, &st.motion, "MOVIMENTO");
        knob(EN_K3, &st.space, "SPAZIO"); knob(EN_K4, &st.grain, "GRANA");
    }
    ui.keys = keys;
    ui.btn = btn;
    plat_glow(1);
    plat_leds(btn | (st.playing ? 1u << B_PLAY : 0u), keys);
}

void app_input_only(void) { input(); }

static void num(char *t, int32_t v)
{
    char b[8]; int n = 0, i = 0;
    do b[n++] = (char)('0' + v % 10); while ((v /= 10) && n < 7);
    while (n) t[i++] = b[--n];
    t[i] = 0;
}

static void center(int32_t x, int32_t y, int32_t w, const felucca_font_t *f, const char *s, uint16_t c)
{
    cv_text(x + (w - text_w(f, s)) / 2, y, f, s, c);
}

static void draw(void)
{
    char t[12];
    uint16_t ink = RGB(232, 228, 250), soft = RGB(130, 122, 165), hi = RGB(255, 170, 120), line = RGB(52, 46, 82);
    cv_begin(240, 24, C_BLACK);
    num(t, (int32_t)st.bpm);
    if (plat_ms() < ui.msg_until) cv_text(8, 4, &FONT_S, ui.msg, hi);
    else cv_text(8, 4, &FONT_S, ui.page ? "PAD" : brk_name(st.brk), ink);
    cv_text(232 - text_w(&FONT_S, t), 4, &FONT_S, t, st.playing ? hi : soft);
    cv_blit(0, 0);

    if (ui.page == 0) {
        float ang = (float)(plat_ms() % 6000u) / 6000.0f * 6.2831853f;
        card_render(plat_ms(), ang);
        cv_begin(240, 144, C_BLACK);
        card_blit(0, 0);
        cv_blit(0, 24);
    } else {
        int32_t playing = st.playing ? (int32_t)((uint32_t)(song >> 37) % NSTEPS) : -1;
        cv_begin(240, 144, C_BLACK);
        for (int i = 0; i < NSTEPS; i++) {
            int32_t x = 6 + i * 58;
            cv_rect(x, 40, 54, 60, i == playing ? RGB(92, 66, 150) : line);
            if (i == ui.cursor) cv_rect(x, 102, 54, 4, hi);
            center(x, 62, 54, &FONT_XS, st.prog[i] < 0 ? "-" : CHORD[st.prog[i] % 7], ink);
        }
        center(0, 12, 240, &FONT_XS, "GIRO: 2 BATTUTE PER CASELLA", soft);
        center(0, 120, 240, &FONT_XS, "TASTI BIANCHI: ACCORDO   REC: SVUOTA", soft);
        cv_blit(0, 24);
    }

    cv_begin(240, 72, C_BLACK);
    if (ui.page == 0) {                               /* le 16 slice */
        uint32_t len = brk_len;
        int32_t now = st.slice >= 0 ? st.slice : st.playing ? (int32_t)((uint32_t)(song >> 33) % 16u) : -1;
        for (int x = 0; x < 224; x++) {
            uint32_t a = (uint32_t)x * len / 224u;
            int32_t m = 0;
            for (uint32_t i = a; i < a + len / 224u; i += 4) {
                int32_t v = brk_pcm[i] < 0 ? -brk_pcm[i] : brk_pcm[i];
                if (v > m) m = v;
            }
            int32_t h = 1 + m * 13 / 32768;
            cv_rect(8 + x, 16 - h, 1, 2 * h, x / 14 == now ? hi : soft);
        }
        for (int k = 0; k < 11; k++)
            if (st.fx >> k & 1u) center(0, 30, 240, &FONT_XS, FXN[k], hi);
    }
    static const char *const KN[2][4] = {{"BREAK", "PAD", "SPAZIO", "GRANA"}, {"COLORE", "MOTO", "SPAZIO", "GRANA"}};
    const uint8_t v[2][4] = {{st.brk_vol, st.pad_vol, st.space, st.grain}, {st.color, st.motion, st.space, st.grain}};
    for (int i = 0; i < 4; i++) {
        int32_t x = 4 + i * 59;
        center(x, 44, 55, &FONT_XS, KN[ui.page][i], soft);
        cv_rect(x + 2, 62, 51, 5, line);
        cv_rect(x + 2, 62, 51 * v[ui.page][i] / 100, 5, hi);
    }
    cv_blit(0, 168);
}

void app_ui_init(void) { plat_leds(0, 0); draw(); }

void app_frame(void)
{
    input();
    if (plat_ms() - ui.last_draw >= 33u) { ui.last_draw = plat_ms(); draw(); }
}

/* ---- file per il computer: i 6 slot (protocollo companion di fm1-base) ---- */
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

static void slot_gone(uint32_t i)            /* lo slot sta cambiando: se suonava, torna al primo break */
{
    if (st.brk == NBREAKS + i || st.brk_next == NBREAKS + i) { brk_load(0); st.brk_next = 0; }
}

int app_file_begin(uint32_t i, uint32_t size)
{
    if (i >= USLOTS || size < 16u || size > USLOT_BYTES) return -1;
    slot_gone(i);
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
    while (n && off < 8u) { uw.head[off++] = *s++; n--; }   /* l'intestazione resta in RAM */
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
    app_say(brk_name(NBREAKS + i), "CARICATO");
    return 0;
}

int app_file_delete(uint32_t i)
{
    if (i >= USLOTS) return -1;
    slot_gone(i);
    return plat_data_erase(uslot(i));
}

#ifdef PLAT_HOST
/* per le prove: "load SLOT FILE.mcb" fa gli stessi passi del computer */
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
    printf("  load slot %u: %s (%u campioni)\n", i, r ? "FALLITO" : "ok", user_len(i));
    return 1;
}
int app_expect(const char *what, int *got) { (void)what; (void)got; return 0; }
#endif
