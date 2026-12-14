/* SPDX-License-Identifier: MPL-2.0 */
/* La memory card che gira, come l'avrebbe disegnata una console del 1995: 120x72 pixel raddoppiati, pochi poligoni,
 * vertici agganciati al pixel, texture affine, luce piatta, colore a 15 bit con dithering. Disegno originale. */
#include "fastmath.h"

#define PW 120
#define PH 72
static uint8_t cpx[PH][PW][3] PLAT_POOL;
static uint8_t tex[48][32][3] PLAT_POOL;

static void texel(uint8_t t[48][32][3], int x, int y, int r, int g, int b)
{
    t[y][x][0] = (uint8_t)r; t[y][x][1] = (uint8_t)g; t[y][x][2] = (uint8_t)b;
}

static void tex_init(void)
{
    for (int y = 0; y < 48; y++)
        for (int x = 0; x < 32; x++) {
            int r = 150, g = 148, b = 160;                          /* plastica grigia */
            if (y >= 5 && y < 30 && x >= 3 && x < 29) {             /* etichetta: cielo al tramonto, senza scritte */
                int t = y - 5;
                r = 40 + t * 7; g = 30 + t * 3; b = 110 + t * 2;
                int dx = x - 16, dy = y - 26;
                if (dx * dx + dy * dy < 40) { r = 250; g = 170; b = 110; }
                if (y > 26 && (y & 1)) { r = 60; g = 40; b = 100; }
            }
            if (y >= 36 && y < 45 && x >= 5 && x < 27 && ((x - 5) % 4) < 2) { r = 90; g = 88; b = 100; }  /* presa */
            texel(tex, x, y, r, g, b);
        }
}

typedef struct { float x, y, u, v; } pv_t;

/* col 0: texture */
static void tri(pv_t a, pv_t b, pv_t c, const uint8_t *col, float light)
{
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (area <= 0.0f) return;                        /* faccia di spalle */
    int x0 = PW, x1 = 0, y0 = PH, y1 = 0;
    const pv_t *p[3] = {&a, &b, &c};
    for (int i = 0; i < 3; i++) {
        if ((int)p[i]->x < x0) x0 = (int)p[i]->x;
        if ((int)p[i]->x > x1) x1 = (int)p[i]->x;
        if ((int)p[i]->y < y0) y0 = (int)p[i]->y;
        if ((int)p[i]->y > y1) y1 = (int)p[i]->y;
    }
    x0 = clamp(x0, 0, PW - 1); x1 = clamp(x1, 0, PW - 1);
    y0 = clamp(y0, 0, PH - 1); y1 = clamp(y1, 0, PH - 1);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
            float w0 = ((b.x - fx) * (c.y - fy) - (b.y - fy) * (c.x - fx)) / area;
            float w1 = ((c.x - fx) * (a.y - fy) - (c.y - fy) * (a.x - fx)) / area;
            float w2 = 1.0f - w0 - w1;
            if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
            const uint8_t *s = col;
            if (!s) {
                int u = clamp((int32_t)(w0 * a.u + w1 * b.u + w2 * c.u), 0, 31);
                int v = clamp((int32_t)(w0 * a.v + w1 * b.v + w2 * c.v), 0, 47);
                s = tex[v][u];
            }
            for (int k = 0; k < 3; k++)
                cpx[y][x][k] = (uint8_t)clamp((int32_t)((float)s[k] * light), 0, 255);
        }
}

/* ---- il cielo: viola sopra, orizzonte rosa, montagne nella foschia, un mare di nuvole. Tutto respira piano ---- */
static int mixi(int a, int b, int t) { return a + (((b - a) * t) >> 8); }

static int ridge(int x, int cx, int h, int w)
{
    int d = x > cx ? x - cx : cx - x;
    return d < w ? h * (w - d) / w : 0;
}

static void sky_render(uint32_t ms)
{
    static const int stop[6][4] = {{0, 92, 72, 232}, {18, 128, 100, 255}, {30, 190, 132, 255},
                                   {38, 255, 170, 236}, {45, 255, 220, 220}, {72, 255, 180, 232}};
    float t = (float)ms * 0.001f;
    int shift = (int)(20.0f * fm_sinf(t * 0.45f));              /* la tinta scivola: un po' lisergico */
    for (int y = 0; y < PH; y++)
        for (int x = 0; x < PW; x++) {
            int yy = y + (int)(2.6f * fm_sinf((float)x * 0.055f + t * 0.8f + (float)y * 0.04f));
            yy = clamp(yy, 0, PH - 1);
            int i = 0;
            while (i < 4 && yy >= stop[i + 1][0]) i++;
            int f = clamp((yy - stop[i][0]) * 256 / (stop[i + 1][0] - stop[i][0]), 0, 256);
            int r = mixi(stop[i][1], stop[i + 1][1], f), g = mixi(stop[i][2], stop[i + 1][2], f);
            int b = mixi(stop[i][3], stop[i + 1][3], f);
            if (yy < 36) { r = clamp(r + shift, 0, 255); b = clamp(b - shift / 2, 0, 255); }
            int m = ridge(x, 15, 9, 22);
            int m2 = ridge(x, 97, 13, 20), m3 = ridge(x, 80, 6, 16), m4 = ridge(x, 62, 4, 18);
            if (m2 > m) m = m2;
            if (m3 > m) m = m3;
            if (m4 > m) m = m4;
            if (y < 50 && y >= 49 - m) {                          /* montagne, più tenui verso il basso */
                int k = clamp((y - (49 - m)) * 22, 0, 230);
                r = mixi(186, r, k); g = mixi(150, g, k); b = mixi(255, b, k);
            }
            if (y >= 47) {                                        /* nuvole a fasce che scorrono */
                float w = fm_sinf((float)x * 0.09f + t * 0.5f + (float)y * 0.7f)
                        + fm_sinf((float)x * 0.033f - t * 0.3f + (float)y * 0.31f);
                int k = clamp((int)(w * 90.0f), 0, 180) * clamp(66 - y, 0, 16) / 16;
                r = mixi(r, 196, k); g = mixi(g, 156, k); b = mixi(b, 255, k);
            }
            cpx[y][x][0] = (uint8_t)r; cpx[y][x][1] = (uint8_t)g; cpx[y][x][2] = (uint8_t)b;
        }
    static const uint8_t star[14][2] = {{5, 3}, {13, 9}, {22, 17}, {31, 5}, {40, 14}, {47, 2}, {55, 10},
                                        {68, 4}, {77, 15}, {86, 6}, {94, 19}, {104, 9}, {112, 3}, {117, 24}};
    for (int i = 0; i < 14; i++) {                               /* stelline a triangolo che pulsano */
        int x = star[i][0], y = star[i][1], on = fm_sinf(t * 2.0f + (float)i * 1.9f) > 0.3f;
        int c = on ? 255 : 210;
        cpx[y][x][0] = cpx[y][x][1] = (uint8_t)c; cpx[y][x][2] = 255;
        if (on) { cpx[y + 1][x - 1][0] = cpx[y + 1][x + 1][0] = 210; cpx[y + 1][x - 1][1] = cpx[y + 1][x + 1][1] = 190; }
    }
}

/* sagoma: un angolo smussato in alto */
#define NP 5
static const float OX[NP] = {-16, 12, 16, 16, -16};
static const float OY[NP] = {-24, -24, -20, 24, 24};

static void card_render(uint32_t ms, float ang)
{
    static const uint8_t side[3] = {112, 108, 128}, back[3] = {128, 124, 142};
    float sa = fm_sinf(ang), ca = fm_sinf(ang + 1.5708f);
    float tz = fm_sinf(0.24f), tc = fm_sinf(0.24f + 1.5708f);      /* inclinata di 14 gradi */
    float bob = 1.5f * fm_sinf((float)ms * 0.0018f);
    pv_t f[NP], r[NP];
    sky_render(ms);
    for (int back_i = 0; back_i < 2; back_i++)
        for (int i = 0; i < NP; i++) {
            float x = OX[i], y = OY[i], z = back_i ? 4.0f : -4.0f;
            float x1 = x * ca + z * sa, z1 = -x * sa + z * ca;       /* gira */
            float x2 = x1 * tc - y * tz, y2 = x1 * tz + y * tc;      /* si inclina */
            float s = 182.0f / (150.0f + z1);
            pv_t *o = back_i ? &r[i] : &f[i];
            o->x = (float)(int)(60.0f + x2 * s);                      /* aggancio al pixel */
            o->y = (float)(int)(36.0f + bob + y2 * s);
            o->u = x + 16.0f; o->v = y + 24.0f;
        }
    float lf = 0.6f + 0.55f * clamp((int32_t)(ca * 100.0f), 0, 100) * 0.01f;
    float lb = 0.6f + 0.45f * clamp((int32_t)(-ca * 100.0f), 0, 100) * 0.01f;
    for (int i = 1; i < NP - 1; i++) {
        tri(f[0], f[i], f[i + 1], 0, lf);
        tri(r[0], r[i + 1], r[i], back, lb);
    }
    for (int i = 0; i < NP; i++) {
        int j = (i + 1) % NP;
        float l = 0.65f + 0.35f * clamp((int32_t)(sa * (i < 3 ? 100.0f : -100.0f)), 0, 100) * 0.01f;
        tri(f[i], r[i], r[j], side, l);
        tri(f[i], r[j], f[j], side, l);
    }
}

/* al canvas, raddoppiata, 15 bit con la matrice di Bayer */
static void card_blit(int32_t ox, int32_t oy)
{
    static const uint8_t B[4][4] = {{0, 4, 1, 5}, {6, 2, 7, 3}, {1, 5, 0, 4}, {7, 3, 6, 2}};
    for (int y = 0; y < PH * 2; y++)
        for (int x = 0; x < PW * 2; x++) {
            const uint8_t *p = cpx[y / 2][x / 2];
            int d = B[(y / 2) & 3][(x / 2) & 3];
            int r = clamp(p[0] + d, 0, 255) & 0xF8, g = clamp(p[1] + d, 0, 255) & 0xF8, b = clamp(p[2] + d, 0, 255) & 0xF8;
            cv_pset(ox + x, oy + y, RGB(r, g, b));
        }
}
