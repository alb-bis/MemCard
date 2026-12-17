/* SPDX-License-Identifier: MPL-2.0 */
/* MemCard's intro: eight seconds, original pictures and notes, in the mood of a mid-nineties console: the card
 * turns out of the white, over the sky, through fine stripes that fade away; then black and the name. Any key
 * skips it. */
#define INTRO_CUT 5400u                      /* ms: to black, the name */
#define INTRO_MS 8000u

/* 5 x 7 letters of our own, for the name */
static void big_text(int32_t x, int32_t y, const char *s, int32_t k, uint16_t c)
{
    static const struct { char ch; uint8_t row[7]; } G[] = {
        {'M', {17, 27, 21, 21, 17, 17, 17}}, {'E', {31, 16, 16, 30, 16, 16, 31}}, {'C', {15, 16, 16, 16, 16, 16, 15}},
        {'A', {14, 17, 17, 31, 17, 17, 17}}, {'R', {30, 17, 17, 30, 20, 18, 17}}, {'D', {30, 17, 17, 17, 17, 17, 30}}};
    for (; *s; s++, x += 6 * k)
        for (unsigned g = 0; g < sizeof G / sizeof G[0]; g++)
            if (G[g].ch == *s)
                for (int r = 0; r < 7; r++)
                    for (int b = 0; b < 5; b++)
                        if (G[g].row[r] >> (4 - b) & 1u) cv_rect(x + b * k, y + r * k, k - 1, k - 1, c);
}

static uint16_t mixc(const int *a, const int *b, int t)      /* t: 0..256 */
{
    t = clamp(t, 0, 256);
    return RGB(mixi(a[0], b[0], t), mixi(a[1], b[1], t), mixi(a[2], b[2], t));
}

static float ease(float x) { x = fm_clampf(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }

static void intro_first(uint32_t ms)         /* the whole screen, drawn as two bands */
{
    float t = (float)ms * 0.001f;
    card_render(ms, 6.2831853f * (1.0f - ease(t / 4.6f)) * 1.5f, -1.0f);
    int veil = (int)((1.0f - ease((t - 0.3f) / 2.6f)) * 256.0f);        /* out of the white */
    int stripe = (int)((1.0f - ease((t - 1.6f) / 3.2f)) * 200.0f);      /* there from the start, then dissolving */
    static const int white[3] = {236, 232, 248}, lilac[3] = {176, 148, 240};
    for (int band = 0; band < 2; band++) {
        cv_begin(240, 120, C_BLACK);
        for (int y = 0; y < 120; y++) {
            int sy = y + 120 * band, cy = clamp((sy - 48) / 2, 0, PH - 1);  /* the sky's edges run on, up and down */
            for (int x = 0; x < 240; x++) {
                const uint8_t *p = sy < 48 ? edge[0][x / 2] : sy >= 192 ? edge[1][x / 2] : cpx[cy][x / 2];
                int c[3];
                for (int k = 0; k < 3; k++) {
                    c[k] = mixi(p[k], white[k], veil);
                    if ((sy & 3) < 2) c[k] = mixi(c[k], lilac[k], stripe);
                }
                cv_pset(x, y, RGB(c[0], c[1], c[2]));
            }
        }
        if (band == 0 && veil < 128) {       /* the sky runs on above the picture: a few stars up there too */
            static const uint8_t up[9][2] = {{22, 14}, {71, 36}, {103, 9}, {139, 28}, {176, 7}, {214, 33}, {47, 41},
                                             {196, 44}, {121, 44}};
            for (int i = 0; i < 9; i++) cv_rect(up[i][0], up[i][1], 2, 2, RGB(170, 200, 236));
        }
        cv_blit(0, 120u * (uint32_t)band);
    }
}

static void intro_name(uint32_t ms)
{
    float t = (float)(ms - INTRO_CUT) * 0.001f, a = ease(t / 0.5f) * (1.0f - ease((t - 2.1f) / 0.5f));
    static const int black[3] = {0, 0, 0}, ink[3] = {232, 228, 250}, sun[3] = {255, 170, 120}, soft[3] = {130, 122, 165};
    int k = (int)(a * 256.0f);
    for (int band = 0; band < 2; band++) {
        int32_t o = -120 * band;
        cv_begin(240, 120, C_BLACK);
        for (int i = 0; i < 9; i++) {        /* a small sunset, in slices */
            int32_t d = 36 - i * 4, w = 2 * (int32_t)(36.0f * fm_sqrtf(fm_clampf(1.0f - (float)(d * d) / 1296.0f, 0.0f, 1.0f)) + 4.0f);
            cv_rect(120 - w / 2, o + 44 + i * 4, w, i > 4 ? 2 : 4, mixc(black, sun, k - i * 10));
        }
        big_text(120 - (7 * 6 * 5 - 5) / 2, o + 100, "MEMCARD", 5, mixc(black, ink, k));
        const char *tl = "AN AMBIENT JUNGLE MACHINE";
        ps_text((240 - ps_w(&FONT_XS, tl)) / 2, o + 144, &FONT_XS, tl, mixc(black, ink, k));
        const char *v = "v" APP_VERSION;
        ps_text((240 - ps_w(&FONT_S, v)) / 2, o + 170, &FONT_S, v, mixc(black, sun, k));
        ps_text((240 - ps_w(&FONT_XS, "by alb:bis")) / 2, o + 206, &FONT_XS, "by alb:bis", mixc(black, soft, k));
        cv_blit(0, 120u * (uint32_t)band);
    }
}
