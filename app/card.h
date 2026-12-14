/* SPDX-License-Identifier: MPL-2.0 */
/* The spinning memory card, as a 1995 console would have drawn it: 120x72 pixels doubled, few polygons, vertices
 * snapped to the pixel, affine textures, flat light, 15-bit colour with dithering. Original artwork. */
#include "fastmath.h"

#define PW 120
#define PH 72
static uint8_t cpx[PH][PW][3] PLAT_POOL;
static uint8_t tex[48][32][3] PLAT_POOL;
static uint8_t edge[2][PW][3] PLAT_POOL;   /* the sky's first and last rows without the card: the intro runs them on */

static void texel(uint8_t t[48][32][3], int x, int y, int r, int g, int b)
{
    t[y][x][0] = (uint8_t)r; t[y][x][1] = (uint8_t)g; t[y][x][2] = (uint8_t)b;
}

static void tex_init(void)
{
    for (int y = 0; y < 48; y++)
        for (int x = 0; x < 32; x++) {
            int r = 150, g = 148, b = 160;                          /* grey plastic */
            if (y >= 5 && y < 30 && x >= 3 && x < 29) {             /* label: sunset sky, no lettering */
                int t = y - 5;
                r = 40 + t * 7; g = 30 + t * 3; b = 110 + t * 2;
                int dx = x - 16, dy = y - 26;
                if (dx * dx + dy * dy < 40) { r = 250; g = 170; b = 110; }
                if (y > 26 && (y & 1)) { r = 60; g = 40; b = 100; }
            }
            if (y >= 36 && y < 45 && x >= 5 && x < 27 && ((x - 5) % 4) < 2) { r = 90; g = 88; b = 100; }  /* connector */
            texel(tex, x, y, r, g, b);
        }
}

typedef struct { float x, y, u, v; } pv_t;
static int card_pulse;                       /* 0..256: the card's picture lights up on the beat */
static int sky_scene = -1;                   /* which planet's sky; -1: the plain one */

/* col 0: textured */
static void tri(pv_t a, pv_t b, pv_t c, const uint8_t *col, float light)
{
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (area <= 0.0f) return;                        /* back face */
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
            int add = 0;
            if (!col && card_pulse) {
                int v = (int)(w0 * a.v + w1 * b.v + w2 * c.v), u = (int)(w0 * a.u + w1 * b.u + w2 * c.u);
                add = v >= 5 && v < 30 && u >= 3 && u < 29 ? card_pulse * 100 >> 8 : card_pulse * 34 >> 8;
            }
            for (int k = 0; k < 3; k++)
                cpx[y][x][k] = (uint8_t)clamp((int32_t)((float)s[k] * light) + add, 0, 255);
        }
}

/* ---- the sky: violet above, pink horizon, mountains in the haze, a sea of clouds. It all breathes slowly ---- */
static int mixi(int a, int b, int t) { return a + (((b - a) * t) >> 8); }


typedef struct {
    float h;
    uint8_t c[6][3];                         /* the gradient, top to bottom */
    uint8_t mount[3], cloud[3], stars;       /* stars: 0..255 */
} daykey_t;

static const daykey_t DAY[] = {
    { 0.0f, {{ 10,  8, 34}, { 20, 16, 60}, { 36, 28, 92}, { 58, 44,120}, { 84, 66,140}, { 46, 40,110}}, { 26, 22, 66}, { 86, 80,170}, 255},
    { 4.5f, {{ 22, 16, 58}, { 40, 28, 90}, { 74, 48,128}, {122, 74,150}, {160, 98,150}, { 90, 66,138}}, { 50, 36, 92}, {126,104,190}, 190},
    { 6.0f, {{ 72, 62,170}, {128, 96,210}, {232,132,196}, {255,168,140}, {255,214,160}, {238,166,204}}, {150,104,190}, {255,186,200},  50},
    { 9.0f, {{ 88,120,236}, {116,152,255}, {160,184,255}, {204,206,255}, {232,232,255}, {190,196,250}}, {140,150,226}, {255,255,255},   0},
    {13.0f, {{ 92, 72,232}, {128,100,255}, {190,132,255}, {255,170,236}, {255,220,220}, {255,180,232}}, {186,150,255}, {196,156,255},   0},
    {17.0f, {{ 82, 64,196}, {140, 88,220}, {214,110,200}, {255,142,150}, {255,200,140}, {236,150,190}}, {150, 98,190}, {255,176,190},   0},
    {18.5f, {{ 40, 28,104}, { 92, 44,132}, {190, 66,128}, {255,104, 88}, {255,176, 90}, {164, 80,140}}, { 82, 46,112}, {255,130,120},  60},
    {20.5f, {{ 18, 12, 50}, { 34, 22, 80}, { 70, 36,112}, {124, 54,122}, {168, 72,116}, { 68, 44,110}}, { 40, 28, 78}, {128, 84,160}, 210},
    {24.0f, {{ 10,  8, 34}, { 20, 16, 60}, { 36, 28, 92}, { 58, 44,120}, { 84, 66,140}, { 46, 40,110}}, { 26, 22, 66}, { 86, 80,170}, 255},
};

static void put(int x, int y, int r, int g, int b, int k)      /* over what is there, k 0..256 */
{
    r = clamp(r, 0, 255); g = clamp(g, 0, 255); b = clamp(b, 0, 255);
    if (x < 0 || x >= PW || y < 0 || y >= PH) return;
    uint8_t *p = cpx[y][x];
    p[0] = (uint8_t)mixi(p[0], r, k); p[1] = (uint8_t)mixi(p[1], g, k); p[2] = (uint8_t)mixi(p[2], b, k);
}

/* two ranges drawn as skylines, {column, height}: uneven summits, shoulders, saddles. The far one paler and
 * higher, the near one low and dark in front of it */
static const uint8_t FAR_R[][2] = {{0, 7}, {4, 9}, {8, 12}, {11, 11}, {14, 14}, {16, 15}, {19, 13}, {22, 13}, {26, 9},
    {31, 7}, {35, 8}, {39, 6}, {45, 5}, {52, 6}, {57, 4}, {63, 5}, {69, 8}, {73, 8}, {78, 11}, {82, 10}, {86, 13},
    {90, 17}, {93, 16}, {95, 18}, {98, 15}, {101, 15}, {104, 11}, {108, 12}, {112, 9}, {116, 10}, {119, 8}};
static const uint8_t NEAR_R[][2] = {{0, 3}, {6, 5}, {10, 4}, {17, 6}, {21, 8}, {25, 6}, {29, 6}, {34, 3}, {42, 2},
    {50, 3}, {55, 2}, {64, 3}, {71, 2}, {76, 4}, {80, 6}, {83, 5}, {88, 7}, {94, 4}, {100, 5}, {106, 3}, {113, 5},
    {119, 4}};

static int skyline(const uint8_t (*r)[2], int x)
{
    int i = 0;
    while (r[i + 1][0] < x && r[i + 1][0] < PW - 1) i++;
    int h = r[i][1] + (r[i + 1][1] - r[i][1]) * (x - r[i][0]) / (r[i + 1][0] - r[i][0]);
    return h + ((x * 7 + (x >> 2) * 5) % 9 == 0) - ((x * 5 + 3) % 11 == 0);   /* a broken, rocky edge */
}

static int mountain(int x)                   /* how high the land stands in this column */
{
    int a = skyline(FAR_R, x), b = skyline(NEAR_R, x);
    return a > b ? a : b;
}

static void put_sky(int x, int y, int r, int g, int b, int k)   /* only above the mountains and the horizon */
{
    if (y < 49 - mountain(x)) put(x, y, r, g, b, k);
}

/* sun from 06:00 to 18:00, a crescent moon the other half: they rise behind the mountains and cross the sky */
static void celestial(float hour)
{
    float rel = hour - 6.0f;
    if (rel < 0.0f) rel += 24.0f;
    int sun = rel < 12.0f;
    float ph = (sun ? rel : rel - 12.0f) / 12.0f, d = 2.0f * ph - 1.0f;
    int cx = 8 + (int)(ph * 104.0f), cy = 52 - (int)((1.0f - d * d) * 40.0f);
    for (int y = -9; y <= 9; y++)
        for (int x = -9; x <= 9; x++) {
            int q = x * x + y * y;
            if (sun) {
                if (q <= 30) put_sky(cx + x, cy + y, 255, 236, 170, 256);
                else if (q <= 70) put_sky(cx + x, cy + y, 255, 190, 130, 90);
            } else if (q <= 28 && (x + 3) * (x + 3) + (y + 2) * (y + 2) > 22)
                put_sky(cx + x, cy + y, 234, 238, 255, 256);
        }
}

/* a little dragon of our own, far off: now and then it crosses in front of the mountains. At least a minute between
 * one passage and the next. b: body, w: wing, h: head; drawn flying to the right */
#define DRAGON_GAP_MS 60000u                 /* never less than this */
#define DRAGON_MORE_MS 120000u               /* and up to this much more */
#define DRAGON_MS 8000u                      /* one crossing */
static const char *const DRAGON[3][7] = {
    {"...w.......", "...ww......", "....www..hh", "t...wwwbbhh", ".tbbbbbbb..", "....b..b...", "..........."},
    {"...........", ".........hh", "..wwwww.bhh", "t.wwwwbbb..", ".tbbbbbbb..", "....b..b...", "..........."},
    {"...........", ".........hh", "t.......bhh", ".tbbbbbbb..", "....wwww...", "....www....", "....w......"}};

static void dragon(uint32_t ms, const int *haze)
{
    static uint32_t seed = 0x51D7A3u, start;
    static int8_t dir = 1, high;
    static uint8_t set;
    if (!set || (int32_t)(ms - start) >= (int32_t)DRAGON_MS) {      /* plan the next one */
        seed ^= ms;                          /* when you look differs each time, so do the waits */
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        start = ms + DRAGON_GAP_MS + seed % DRAGON_MORE_MS;
        dir = seed & 0x100u ? 1 : -1;
        high = (int8_t)(seed >> 9 & 7u);
        set = 1;
    }
    int32_t t = (int32_t)(ms - start);
    if (t < 0) return;
    int x0 = -12 + (int)((uint32_t)t * (PW + 12u) / DRAGON_MS);
    if (dir < 0) x0 = PW - 11 - x0;
    int y0 = 30 + high + (int)(2.0f * fm_sinf((float)t * 0.004f));
    static const uint8_t WING[4] = {0, 1, 2, 1};
    const char *const *f = DRAGON[WING[(uint32_t)t / 180u % 4u]];
    for (int r = 0; r < 7; r++)
        for (int i = 0; i < 11; i++) {
            char c = f[r][dir > 0 ? i : 10 - i];
            if (c == '.') continue;
            int rr = c == 'w' ? 52 : 22, gg = c == 'w' ? 74 : 30, bb = c == 'w' ? 168 : 100;        /* night blue */
            put(x0 + i, y0 + r, mixi(rr, haze[0], 40), mixi(gg, haze[1], 40), mixi(bb, haze[2], 40), 256);
        }
}

/* the five planets the breaks are named after, small and far, our own drawing; each also tints its sky */
static const uint8_t TINT[5][3] = {{232, 150, 84}, {232, 74, 62}, {244, 204, 96}, {190, 170, 112}, {44, 112, 240}};

static void planet(int p)
{
    const int cx = 17, cy = 13, R = p == 0 ? 7 : p == 3 ? 5 : 6;
    static const uint8_t BASE[5][3] = {{222, 178, 130}, {214, 94, 60}, {250, 224, 150}, {224, 196, 138}, {84, 146, 250}};
    for (int y = -R; y <= R; y++)
        for (int x = -R; x <= R; x++) {
            if (x * x + y * y > R * R + 1) continue;
            int r = BASE[p][0], g = BASE[p][1], b = BASE[p][2];
            if (p == 0 && (y == -3 || y == 0 || y == 1 || y == 4)) r -= 66, g -= 70, b -= 62;          /* bands */
            if (p == 0 && x >= 1 && x <= 3 && y >= 2 && y <= 3) r = 188, g = 86, b = 70;              /* the spot */
            if (p == 1 && ((x + 2) * (x + 2) + y * y < 6 || (x - 2) * (x - 2) + (y - 3) * (y - 3) < 4)) r -= 62, g -= 34, b -= 20;
            if (p == 1 && y <= -R + 1) r = 250, g = 236, b = 230;                                     /* ice */
            if (p == 2 && ((x + y * 2 + 20) % 7) < 2) r -= 14, g -= 26, b -= 30;                      /* haze */
            if (p == 4 && y == -1 && x < 2) r = 160, g = 204, b = 255;
            if (x + y > R / 2) r = r * 2 / 3, g = g * 2 / 3, b = b * 3 / 4;                           /* shade */
            put_sky(cx + x, cy + y, r, g, b, 256);
        }
    if (p == 3)                                                  /* the ring, in front below, behind above */
        for (int x = -11; x <= 11; x++) {
            int y = x / 4 + (x * x < 70 ? 2 : x * x < 100 ? 1 : 0);
            put_sky(cx + x, cy + y, 244, 222, 170, 256);
            if (x * x > 34) put_sky(cx + x, cy + y - 1, 176, 150, 116, 220);
        }
}

static void sky_render(uint32_t ms, float hour)
{
    static const int stop[6] = {0, 18, 30, 38, 45, 72};
    float t = (float)ms * 0.001f;
    const daykey_t *a = DAY;
    while (a[1].h <= hour && a[1].h < 24.0f) a++;
    const daykey_t *b = a + 1;
    int w = clamp((int32_t)((hour - a->h) / (b->h - a->h) * 256.0f), 0, 256);
    int col[6][3], mt[3], cl[3], stars = mixi(a->stars, b->stars, w);
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i < 6; i++) col[i][k] = mixi(a->c[i][k], b->c[i][k], w);
        mt[k] = mixi(a->mount[k], b->mount[k], w);
        cl[k] = mixi(a->cloud[k], b->cloud[k], w);
    }
    if (sky_scene >= 0 && sky_scene < 5) {
        for (int k = 0; k < 3; k++) {
            for (int i = 0; i < 6; i++) col[i][k] = mixi(col[i][k], TINT[sky_scene][k] * (3 + i) / 8, 84);
            mt[k] = mixi(mt[k], TINT[sky_scene][k] / 3, 70);
            cl[k] = mixi(cl[k], TINT[sky_scene][k], 70);
        }
    }
    for (int y = 0; y < PH; y++)
        for (int x = 0; x < PW; x++) {
            int yy = clamp(y + (int)(2.6f * fm_sinf((float)x * 0.055f + t * 0.8f + (float)y * 0.04f)), 0, PH - 1);
            int i = 0;
            while (i < 4 && yy >= stop[i + 1]) i++;
            int f = clamp((yy - stop[i]) * 256 / (stop[i + 1] - stop[i]), 0, 256);
            for (int k = 0; k < 3; k++) cpx[y][x][k] = (uint8_t)mixi(col[i][k], col[i + 1][k], f);
        }
    static const uint8_t star[14][2] = {{5, 3}, {13, 9}, {22, 17}, {31, 5}, {40, 14}, {47, 2}, {55, 10},
                                        {68, 4}, {77, 15}, {86, 6}, {94, 19}, {104, 9}, {112, 3}, {117, 24}};
    for (int i = 0; i < 14; i++) {                               /* pulsing triangle stars, by night */
        int x = star[i][0], y = star[i][1], on = fm_sinf(t * 2.0f + (float)i * 1.9f) > 0.3f;
        put(x, y, 255, 255, 255, stars);
        if (on) { put(x - 1, y + 1, 210, 190, 255, stars); put(x + 1, y + 1, 210, 190, 255, stars); }
    }
    if (sky_scene >= 0 && sky_scene < 5) planet(sky_scene);
    celestial(hour);
    for (int y = 30; y < PH; y++)
        for (int x = 0; x < PW; x++) {
            int far = skyline(FAR_R, x), near = skyline(NEAR_R, x);
            if (y < 50 && y >= 49 - far) {           /* the far range: spurs run down from the summits, haze below */
                int depth = y - (49 - far);
                int lit = skyline(FAR_R, clamp(x + 2 - depth / 3, 0, PW - 1)) <
                          skyline(FAR_R, clamp(x + 5 - depth / 3, 0, PW - 1));       /* one flank in light */
                int k = 236 - clamp(depth * 11, 0, 150);
                put(x, y, mt[0] + (lit ? 26 : 0), mt[1] + (lit ? 18 : 0), mt[2] + (lit ? 14 : 0), k);
            }
            if (y < 50 && y >= 49 - near)            /* the near hills */
                put(x, y, mt[0] * 3 / 5, mt[1] * 3 / 5, mt[2] * 3 / 4, 256 - clamp((y - (49 - near)) * 14, 0, 90));
            if (y >= 47) {                                        /* drifting bands of cloud */
                float s = fm_sinf((float)x * 0.09f + t * 0.5f + (float)y * 0.7f)
                        + fm_sinf((float)x * 0.033f - t * 0.3f + (float)y * 0.31f);
                put(x, y, cl[0], cl[1], cl[2], clamp((int)(s * 90.0f), 0, 180) * clamp(66 - y, 0, 16) / 16);
            }
        }
    dragon(ms, mt);                          /* in front of the mountains */
}

/* the intro's own sky: a night going down into orange, long thin blades of cloud opening from the horizon, still
 * blue water below. Drawn from a few pointed streaks, as few polygons would */
static void streak(float cx, float cy, float hw, float hh, float slope, const uint8_t *c, int k)
{
    int x0 = clamp((int32_t)(cx - hw), 0, PW - 1), x1 = clamp((int32_t)(cx + hw), 0, PW - 1);
    for (int x = x0; x <= x1; x++) {
        float dx = ((float)x - cx) / hw, th = hh * (1.0f - fm_fabsf(dx)), mid = cy + slope * ((float)x - cx);
        for (int y = (int)(mid - th - 1.0f); y <= (int)(mid + th + 1.0f); y++) {
            float cover = fm_clampf(th - fm_fabsf((float)y - mid) + 0.5f, 0.0f, 1.0f);
            if (cover > 0.0f) put(x, y, c[0], c[1], c[2], (int)(cover * (float)k));
        }
    }
}

static void intro_sky(uint32_t ms)
{
    static const int stop[8][4] = {{0, 16, 12, 44}, {16, 24, 18, 66}, {30, 58, 28, 86}, {42, 128, 42, 86},
                                   {50, 255, 112, 48}, {57, 190, 74, 70}, {62, 44, 36, 118}, {72, 50, 36, 170}};
    float t = (float)ms * 0.001f;
    for (int y = 0; y < PH; y++) {
        int i = 0;
        while (i < 6 && y >= stop[i + 1][0]) i++;
        int f = clamp((y - stop[i][0]) * 256 / (stop[i + 1][0] - stop[i][0]), 0, 256);
        for (int x = 0; x < PW; x++)
            for (int k = 0; k < 3; k++) cpx[y][x][k] = (uint8_t)mixi(stop[i][k + 1], stop[i + 1][k + 1], f);
    }
    static const uint8_t star[20][3] = {{8, 8, 0}, {17, 17, 0}, {24, 4, 0}, {29, 22, 0}, {37, 12, 0}, {45, 27, 1},
        {52, 6, 0}, {58, 19, 0}, {66, 3, 0}, {72, 24, 0}, {79, 10, 0}, {88, 2, 0}, {93, 21, 0}, {101, 5, 0},
        {108, 13, 0}, {114, 25, 1}, {4, 29, 2}, {62, 33, 0}, {97, 31, 2}, {112, 4, 0}};
    static const uint8_t sc[3][3] = {{190, 220, 255}, {255, 190, 120}, {200, 255, 200}};
    for (int i = 0; i < 20; i++) {
        const uint8_t *c = sc[star[i][2]];
        int x = star[i][0], y = star[i][1], on = fm_sinf(t * 2.4f + (float)i * 1.7f) > 0.2f;
        put(x, y, c[0], c[1], c[2], 256);
        if (on) { put(x - 1, y, c[0], c[1], c[2], 110); put(x + 1, y, c[0], c[1], c[2], 110);
                  put(x, y - 1, c[0], c[1], c[2], 110); put(x, y + 1, c[0], c[1], c[2], 110); }
    }
    static const uint8_t ice[3] = {200, 250, 255}, blue[3] = {120, 150, 255}, peri[3] = {168, 160, 255},
                         lime[3] = {214, 255, 186}, cream[3] = {240, 236, 220}, ember[3] = {255, 120, 46},
                         gold[3] = {255, 180, 62}, rose[3] = {150, 40, 86}, shade[3] = {42, 34, 94};
    static const struct { float x, y, hw, hh, sl; const uint8_t *c; int k; float v; } S[] = {
        {  8, 27, 46, 2.2f,  0.33f, rose, 170,  0.5f}, {114, 29, 40, 2.0f, -0.28f, rose, 130, -0.4f},
        { 58, 52, 44, 4.5f,  0.02f, ember, 256, 0.3f}, { 84, 53, 30, 3.5f,  0.06f, ember, 230, -0.2f},
        { 62, 50, 26, 2.6f,  0.00f, gold, 256, -0.3f}, { 10, 38, 36, 2.6f,  0.20f, ice, 240,  1.1f},
        { 14, 42, 46, 3.2f,  0.11f, blue, 256,  0.8f}, {  4, 47, 34, 2.4f,  0.05f, peri, 220,  1.4f},
        { 40, 45, 38, 1.4f,  0.12f, cream, 200, 0.7f}, {116, 34, 32, 2.0f, -0.29f, ice, 250, -0.9f},
        {104, 40, 40, 3.6f, -0.15f, ice, 256, -0.7f},  {118, 44, 30, 2.4f, -0.08f, peri, 230, -1.2f},
        { 80, 46, 42, 2.0f, -0.05f, lime, 210, -0.5f}, { 66, 43, 34, 1.3f,  0.03f, ice, 230,  0.4f},
        { 72, 49, 46, 1.8f, -0.02f, cream, 240, 0.6f}, { 30, 51, 34, 1.2f,  0.07f, peri, 190, -0.6f},
        { 20, 60, 44, 4.0f, -0.02f, shade, 250, 0.4f}, { 66, 61, 40, 3.6f,  0.01f, shade, 256, -0.3f},
        {108, 60, 34, 3.0f, -0.03f, shade, 230, 0.5f},
    };
    for (unsigned i = 0; i < sizeof S / sizeof S[0]; i++)
        streak(S[i].x + S[i].v * 2.2f * t, S[i].y, S[i].hw, S[i].hh, S[i].sl, S[i].c, S[i].k);
}

/* outline: one clipped corner at the top */
#define NP 5
static const float OX[NP] = {-16, 12, 16, 16, -16};
static const float OY[NP] = {-24, -24, -20, 24, 24};

static void card_render(uint32_t ms, float ang, float hour)    /* hour < 0: the intro's sky */
{
    static const uint8_t side[3] = {112, 108, 128}, back[3] = {128, 124, 142};
    float sa = fm_sinf(ang), ca = fm_sinf(ang + 1.5708f);
    float tz = fm_sinf(0.24f), tc = fm_sinf(0.24f + 1.5708f);      /* tilted 14 degrees */
    float bob = 1.5f * fm_sinf((float)ms * 0.0018f);
    pv_t f[NP], r[NP];
    if (hour < 0.0f) intro_sky(ms);
    else sky_render(ms, hour);
    for (int x = 0; x < PW; x++)
        for (int k = 0; k < 3; k++) { edge[0][x][k] = cpx[0][x][k]; edge[1][x][k] = cpx[PH - 1][x][k]; }
    float zoom = hour < 0.0f ? 164.0f : 182.0f;                     /* the intro's card stays inside its picture */
    for (int back_i = 0; back_i < 2; back_i++)
        for (int i = 0; i < NP; i++) {
            float x = OX[i], y = OY[i], z = back_i ? 4.0f : -4.0f;
            float x1 = x * ca + z * sa, z1 = -x * sa + z * ca;       /* spin */
            float x2 = x1 * tc - y * tz, y2 = x1 * tz + y * tc;      /* tilt */
            float s = zoom / (150.0f + z1);
            pv_t *o = back_i ? &r[i] : &f[i];
            o->x = (float)(int)(60.0f + x2 * s);                      /* snap to the pixel */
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

/* to the canvas, doubled, 15-bit with a Bayer matrix */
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
