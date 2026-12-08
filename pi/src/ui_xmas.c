/**
 * ui_xmas.c — The Christmas look of Home. See ui_xmas.h.
 *
 * Layout of this file:
 *   1. the date window
 *   2. a small rasteriser: shapes are bags of polygons that all wind the same
 *      way, so one non-zero fill is their union; strokes are quads + round
 *      joins (or bevels); AA is 4 sub-scanlines with exact horizontal
 *      coverage; output is straight-alpha ARGB8888
 *   3. the pictures, from the mockup's path data (cap, drift, flake, cane,
 *      lights)
 *   4. the objects: scenery under everything, a cap per tile, the lights over
 *      everything, the snow timer
 *
 * Drawing cost on the Pi: the snow timer (40 ms) moves ~19 small objects by a
 * pixel or two, only when their integer position changes, so LVGL redraws
 * their old and new rectangles (a flake ≈ 32×32, a dot ≈ 12×12) and nothing
 * else. Nothing is allocated per tick.
 */

#include "ui_xmas.h"
#include "ui_theme.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ==== 1. The date window ==================================================== */

bool ui_xmas_active_on(const struct tm *tm)
{
    return tm && tm->tm_mon == 11 && tm->tm_mday >= 1 && tm->tm_mday <= 24;
}

#ifdef CHATBOX_TESTING
static int g_override = 0;
void ui_xmas_test_override(int mode) { g_override = mode; }
#endif

bool ui_xmas_active_now(void)
{
#ifdef CHATBOX_TESTING
    if (g_override == 1) return true;
    if (g_override == 2) return false;
#endif
    /* $CHATBOX_XMAS previews the look out of season (1) or keeps it off (0). */
    const char *env = getenv("CHATBOX_XMAS");
    if (env && env[0] == '1' && !env[1]) return true;
    if (env && env[0] == '0' && !env[1]) return false;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    return ui_xmas_active_on(&tm);
}

/* ==== 2. Rasteriser ========================================================= */

typedef struct { float x, y; } pt_t;
typedef struct { float x0, y0, x1, y1; } edge_t;

static edge_t *g_edges;
static int     g_en, g_ecap;
static float   g_minx, g_miny, g_maxx, g_maxy;
static float  *g_cx;           /* crossings of one sub-scanline */
static int8_t *g_cd;
static int     g_ccap;
static float  *g_acc;
static int     g_acc_cap;

/* The rasteriser's scratch memory: only needed while pictures are drawn. */
static void scratch_free(void)
{
    free(g_edges);
    free(g_cx);
    free(g_cd);
    free(g_acc);
    g_edges = NULL;
    g_cx = NULL;
    g_cd = NULL;
    g_acc = NULL;
    g_en = g_ecap = g_ccap = g_acc_cap = 0;
}

static void shape_clear(void)
{
    g_en = 0;
    g_minx = g_miny = 1e9f;
    g_maxx = g_maxy = -1e9f;
}

static void shape_edge(pt_t a, pt_t b)
{
    if (g_en == g_ecap) {
        int nc = g_ecap ? g_ecap * 2 : 4096;
        edge_t *ne = realloc(g_edges, (size_t)nc * sizeof(edge_t));
        if (!ne) return;
        g_edges = ne;
        g_ecap = nc;
    }
    g_edges[g_en++] = (edge_t){ a.x, a.y, b.x, b.y };
    if (a.x < g_minx) g_minx = a.x;
    if (a.x > g_maxx) g_maxx = a.x;
    if (a.y < g_miny) g_miny = a.y;
    if (a.y > g_maxy) g_maxy = a.y;
}

/* A closed polygon, wound the same way whatever the input. */
static void shape_poly(const pt_t *p, int n)
{
    if (n < 3) return;
    float area = 0;
    for (int i = 0; i < n; i++) {
        const pt_t *a = &p[i], *b = &p[(i + 1) % n];
        area += a->x * b->y - b->x * a->y;
    }
    for (int i = 0; i < n; i++) {
        pt_t a = p[i], b = p[(i + 1) % n];
        if (area < 0) shape_edge(b, a);
        else          shape_edge(a, b);
    }
}

typedef struct { uint32_t *px; int w, h; } canvas_t;

static bool canvas_new(canvas_t *c, int w, int h)
{
    c->w = w;
    c->h = h;
    c->px = calloc((size_t)w * h, 4);
    return c->px != NULL;
}

static void blend(uint32_t *d, lv_color_t col, float cov)
{
    if (cov > 1.f) cov = 1.f;
    uint32_t dv = *d;
    float da = (float)(dv >> 24) / 255.f;
    float oa = cov + da * (1.f - cov);
    if (oa <= 0.f) return;
    float k = da * (1.f - cov);
    float r = ((float)col.red   * cov + (float)((dv >> 16) & 0xFF) * k) / oa;
    float g = ((float)col.green * cov + (float)((dv >> 8) & 0xFF) * k) / oa;
    float b = ((float)col.blue  * cov + (float)(dv & 0xFF) * k) / oa;
    *d = ((uint32_t)(oa * 255.f + 0.5f) << 24) | ((uint32_t)(r + 0.5f) << 16) |
         ((uint32_t)(g + 0.5f) << 8) | (uint32_t)(b + 0.5f);
}

#define SUBS 4

/* Fill the shape (non-zero) in `col` over the canvas. */
static void fill(canvas_t *c, lv_color_t col)
{
    if (g_en == 0) return;
    /* A failed allocation leaves the capacity at 0, so the next call tries again. */
    if (g_ccap < g_en + 2) {
        free(g_cx);
        free(g_cd);
        g_cx = NULL;
        g_cd = NULL;
        g_ccap = 0;
        float  *cx = malloc((size_t)(g_en + 2) * sizeof(float));
        int8_t *cd = malloc((size_t)(g_en + 2));
        if (!cx || !cd) {
            free(cx);
            free(cd);
            return;
        }
        g_cx = cx;
        g_cd = cd;
        g_ccap = g_en + 2;
    }
    if (g_acc_cap < c->w + 2) {
        free(g_acc);
        g_acc = NULL;
        g_acc_cap = 0;
        float *acc = malloc((size_t)(c->w + 2) * sizeof(float));
        if (!acc) return;
        g_acc = acc;
        g_acc_cap = c->w + 2;
    }

    int ya = (int)floorf(g_miny), yb = (int)ceilf(g_maxy);
    if (ya < 0) ya = 0;
    if (yb > c->h - 1) yb = c->h - 1;
    int xa0 = (int)floorf(g_minx), xb0 = (int)ceilf(g_maxx);
    if (xa0 < 0) xa0 = 0;
    if (xb0 > c->w - 1) xb0 = c->w - 1;
    if (xb0 < xa0) return;

    for (int y = ya; y <= yb; y++) {
        for (int x = xa0; x <= xb0; x++) g_acc[x] = 0;
        for (int s = 0; s < SUBS; s++) {
            float sy = (float)y + ((float)s + 0.5f) / SUBS;
            int nx = 0;
            for (int i = 0; i < g_en; i++) {
                const edge_t *e = &g_edges[i];
                if ((e->y0 <= sy) == (e->y1 <= sy)) continue;
                float x = e->x0 + (sy - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0);
                int8_t d = e->y1 > e->y0 ? 1 : -1;
                int j = nx++;
                while (j > 0 && g_cx[j - 1] > x) {
                    g_cx[j] = g_cx[j - 1];
                    g_cd[j] = g_cd[j - 1];
                    j--;
                }
                g_cx[j] = x;
                g_cd[j] = d;
            }
            int wind = 0;
            float xs = 0;
            for (int k = 0; k < nx; k++) {
                int prev = wind;
                wind += g_cd[k];
                if (prev == 0 && wind != 0) {
                    xs = g_cx[k];
                } else if (prev != 0 && wind == 0) {
                    float a = xs < 0 ? 0 : xs, b = g_cx[k] > (float)c->w ? (float)c->w : g_cx[k];
                    if (b <= a) continue;
                    int ia = (int)a, ib = (int)b;
                    if (ia == ib) {
                        g_acc[ia] += (b - a) / SUBS;
                    } else {
                        g_acc[ia] += ((float)(ia + 1) - a) / SUBS;
                        for (int x = ia + 1; x < ib; x++) g_acc[x] += 1.f / SUBS;
                        if (ib < c->w) g_acc[ib] += (b - (float)ib) / SUBS;
                    }
                }
            }
        }
        uint32_t *row = c->px + (size_t)y * c->w;
        for (int x = xa0; x <= xb0; x++) {
            if (g_acc[x] > 0.002f) blend(&row[x], col, g_acc[x]);
        }
    }
}

static void add_circle(pt_t c, float r)
{
    int n = r < 3 ? 8 : r < 8 ? 14 : 24;
    pt_t p[24];
    for (int i = 0; i < n; i++) {
        float a = 6.2831853f * (float)i / (float)n;
        p[i] = (pt_t){ c.x + r * cosf(a), c.y + r * sinf(a) };
    }
    shape_poly(p, n);
}

static void add_ellipse(pt_t c, float rx, float ry)
{
    pt_t p[48];
    for (int i = 0; i < 48; i++) {
        float a = 6.2831853f * (float)i / 48.f;
        p[i] = (pt_t){ c.x + rx * cosf(a), c.y + ry * sinf(a) };
    }
    shape_poly(p, 48);
}

/* Add a stroke of width w along the polyline. round: round joins and caps;
 * otherwise butt ends and bevelled joins. */
static void add_stroke(const pt_t *p, int n, float w, bool closed, bool round)
{
    float h = w / 2;
    int segs = closed ? n : n - 1;
    for (int i = 0; i < segs; i++) {
        pt_t a = p[i], b = p[(i + 1) % n];
        float dx = b.x - a.x, dy = b.y - a.y, len = sqrtf(dx * dx + dy * dy);
        if (len < 1e-5f) continue;
        float nx = -dy / len * h, ny = dx / len * h;
        pt_t q[4] = { { a.x + nx, a.y + ny }, { b.x + nx, b.y + ny },
                      { b.x - nx, b.y - ny }, { a.x - nx, a.y - ny } };
        shape_poly(q, 4);
    }
    for (int v = 0; v < n; v++) {
        bool interior = closed || (v > 0 && v < n - 1);
        if (round) {
            add_circle(p[v], h);
        } else if (interior) {
            pt_t a = p[(v + n - 1) % n], b = p[v], c = p[(v + 1) % n];
            float d1x = b.x - a.x, d1y = b.y - a.y, l1 = sqrtf(d1x * d1x + d1y * d1y);
            float d2x = c.x - b.x, d2y = c.y - b.y, l2 = sqrtf(d2x * d2x + d2y * d2y);
            if (l1 < 1e-5f || l2 < 1e-5f) continue;
            float n1x = -d1y / l1 * h, n1y = d1x / l1 * h;
            float n2x = -d2y / l2 * h, n2y = d2x / l2 * h;
            pt_t t1[3] = { b, { b.x + n1x, b.y + n1y }, { b.x + n2x, b.y + n2y } };
            pt_t t2[3] = { b, { b.x - n1x, b.y - n1y }, { b.x - n2x, b.y - n2y } };
            shape_poly(t1, 3);
            shape_poly(t2, 3);
        }
    }
}

/* ---- Polylines ---- */

#define PL_MAX 4096
typedef struct { pt_t p[PL_MAX]; int n; } pl_t;
static pl_t g_pl;

static void pl_add(pl_t *l, float x, float y)
{
    if (l->n < PL_MAX) l->p[l->n++] = (pt_t){ x, y };
}

static void pl_cubic(pl_t *l, pt_t p0, pt_t p1, pt_t p2, pt_t p3)
{
    float len = hypotf(p1.x - p0.x, p1.y - p0.y) + hypotf(p2.x - p1.x, p2.y - p1.y) +
                hypotf(p3.x - p2.x, p3.y - p2.y);
    int steps = (int)(len / 3.f);
    if (steps < 8) steps = 8;
    if (steps > 80) steps = 80;
    for (int i = 1; i <= steps; i++) {
        float t = (float)i / (float)steps, u = 1 - t;
        float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
        pl_add(l, a * p0.x + b * p1.x + c * p2.x + d * p3.x,
                  a * p0.y + b * p1.y + c * p2.y + d * p3.y);
    }
}

static pt_t cubic_at(pt_t p0, pt_t p1, pt_t p2, pt_t p3, float t)
{
    float u = 1 - t;
    float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
    return (pt_t){ a * p0.x + b * p1.x + c * p2.x + d * p3.x,
                   a * p0.y + b * p1.y + c * p2.y + d * p3.y };
}

/* ==== 3. The pictures ======================================================= */

typedef struct {
    lv_image_dsc_t dsc;
    uint32_t      *px;
} img_t;

static bool img_make(img_t *im, int w, int h, canvas_t *c)
{
    memset(im, 0, sizeof(*im));
    if (!canvas_new(c, w, h)) return false;
    im->px = c->px;
    im->dsc.header.magic  = LV_IMAGE_HEADER_MAGIC;
    im->dsc.header.cf     = LV_COLOR_FORMAT_ARGB8888;
    im->dsc.header.w      = (uint32_t)w;
    im->dsc.header.h      = (uint32_t)h;
    im->dsc.header.stride = (uint32_t)w * 4;
    im->dsc.data_size     = (uint32_t)w * (uint32_t)h * 4;
    im->dsc.data          = (const uint8_t *)im->px;
    return true;
}

static void img_free(img_t *im)
{
    if (!im->px) return;
    lv_image_cache_drop(&im->dsc);
    free(im->px);
    memset(im, 0, sizeof(*im));
}

#define CAP_W    376
#define CAP_H     80
#define CAP_DX    (-8)     /* the cap's box sits at (-8, -16) in the tile */
#define CAP_DY   (-16)
#define DRIFT_W  1280
#define DRIFT_H    90
#define CANE_W    220
#define CANE_H    150
#define CANE_AX   110      /* the foot in the cane image */
#define CANE_AY   125

static img_t g_cap, g_drift, g_flake24, g_flake30, g_cane[2], g_lights;

/* The mockup's snow cap path: M, then C/L segments, closed. */
static void build_cap(void)
{
    canvas_t c;
    if (!img_make(&g_cap, CAP_W, CAP_H, &c)) return;
    static const float C[][6] = {
        { 0, 42, 0, 12, 30, 10 },        /* then L346,10 */
        { 376, 12, 376, 42, 364, 42 }, { 356, 42, 356, 30, 346, 30 },
        { 334, 30, 336, 56, 322, 56 }, { 308, 56, 312, 34, 296, 34 },
        { 282, 34, 284, 46, 270, 46 }, { 256, 46, 258, 30, 240, 30 },
        { 222, 30, 226, 64, 208, 64 }, { 192, 64, 196, 36, 178, 36 },
        { 162, 36, 164, 48, 150, 48 }, { 136, 48, 138, 32, 120, 32 },
        { 104, 32, 108, 54, 92, 54 }, { 78, 54, 80, 34, 64, 34 },
        { 50, 34, 52, 46, 38, 46 }, { 26, 46, 24, 42, 12, 42 },
    };
    pl_t *l = &g_pl;
    pt_t cur;
    l->n = 0;
    cur = (pt_t){ 12, 42 };
    pl_add(l, cur.x, cur.y);
    for (unsigned i = 0; i < sizeof(C) / sizeof(C[0]); i++) {
        pt_t p1 = { C[i][0], C[i][1] }, p2 = { C[i][2], C[i][3] }, p3 = { C[i][4], C[i][5] };
        pl_cubic(l, cur, p1, p2, p3);
        cur = p3;
        if (i == 0) {
            pl_add(l, 346, 10);
            cur = (pt_t){ 346, 10 };
        }
    }
    shape_clear();
    shape_poly(l->p, l->n);
    fill(&c, UI_C_SNOW);
    shape_clear();
    add_stroke(l->p, l->n, 5, true, true);
    fill(&c, UI_C_INK);
}

static void build_drift(void)
{
    canvas_t c;
    if (!img_make(&g_drift, DRIFT_W, DRIFT_H, &c)) return;
    pl_t *l = &g_pl;
    l->n = 0;
    pt_t cur = { 0, 50 };
    pl_add(l, 0, 50);
    static const float C[][6] = {
        { 120, 10, 240, 20, 380, 46 }, { 520, 72, 620, 22, 780, 26 },
        { 940, 30, 1010, 66, 1130, 50 }, { 1200, 40, 1250, 30, 1280, 34 },
    };
    for (unsigned i = 0; i < 4; i++) {
        pt_t p1 = { C[i][0], C[i][1] }, p2 = { C[i][2], C[i][3] }, p3 = { C[i][4], C[i][5] };
        pl_cubic(l, cur, p1, p2, p3);
        cur = p3;
    }
    pl_add(l, 1280, 90);
    pl_add(l, 0, 90);
    shape_clear();
    shape_poly(l->p, l->n);
    fill(&c, UI_C_SNOW);
}

/* A six-armed flake of s×s px: the mockup's viewBox -12..12. */
static void build_flake(img_t *im, int s)
{
    canvas_t c;
    if (!img_make(im, s, s, &c)) return;
    float k = (float)s / 24.f, o = (float)s / 2;
    shape_clear();
    for (int a = 0; a < 3; a++) {
        float ang = (float)a * 60.f * 3.1415927f / 180.f;
        float ca = cosf(ang), sa = sinf(ang);
        static const pt_t line[3][3] = {
            { { 0, -10 }, { 0, 10 }, { 0, 0 } },
            { { -3.5f, -7 }, { 0, -4 }, { 3.5f, -7 } },
            { { -3.5f, 7 }, { 0, 4 }, { 3.5f, 7 } },
        };
        for (int j = 0; j < 3; j++) {
            pt_t p[3];
            int n = j == 0 ? 2 : 3;
            for (int i = 0; i < n; i++) {
                float x = line[j][i].x, y = line[j][i].y;
                p[i] = (pt_t){ o + k * (x * ca - y * sa), o + k * (x * sa + y * ca) };
            }
            add_stroke(p, n, 3 * k, false, true);
        }
    }
    fill(&c, UI_C_SNOW);
}

/* A candy cane planted at the image's anchor, leaning rot degrees, its foot
 * under a mound of snow. The mockup's cane is an 84×150 viewBox shown at 0.8,
 * rotated about its foot. */
static void build_cane(img_t *im, float rot_deg)
{
    canvas_t c;
    if (!img_make(im, CANE_W, CANE_H, &c)) return;
    float rad = rot_deg * 3.1415927f / 180.f, cr = cosf(rad), sr = sinf(rad);
    const float sc = 0.8f;
    /* The path in viewBox units: M22,140 V42 a20,20 0 0 1 40,0 v12. */
    pl_t *l = &g_pl;
    l->n = 0;
    pl_add(l, 22, 140);
    pl_add(l, 22, 42);
    for (int i = 1; i <= 24; i++) {
        float a = 3.1415927f + 3.1415927f * (float)i / 24.f;
        pl_add(l, 42 + 20 * cosf(a), 42 + 20 * sinf(a));
    }
    pl_add(l, 62, 54);
    /* To image space: scale, about the foot (22,140), rotate, onto the anchor. */
    for (int i = 0; i < l->n; i++) {
        float x = (l->p[i].x - 22) * sc, y = (l->p[i].y - 140) * sc;
        l->p[i].x = CANE_AX + x * cr - y * sr;
        l->p[i].y = CANE_AY + x * sr + y * cr;
    }
    shape_clear();
    add_stroke(l->p, l->n, 24 * sc, false, true);
    fill(&c, UI_C_INK);
    shape_clear();
    add_stroke(l->p, l->n, 14 * sc, false, true);
    fill(&c, UI_C_SNOW);

    /* Stripes: 11 on, 13 off along the path, butt ends. */
    static pt_t dash[PL_MAX];
    float on = 11 * sc, off = 13 * sc, base = 0, phase_end = on;
    bool draw = true;
    int nd = 0;
    dash[nd++] = l->p[0];
    shape_clear();
    for (int i = 1; i < l->n; i++) {
        pt_t a = l->p[i - 1], b = l->p[i];
        float len = hypotf(b.x - a.x, b.y - a.y);
        if (len < 1e-6f) continue;
        while (base + len >= phase_end) {
            float t = (phase_end - base) / len;
            pt_t m = { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t };
            if (draw) {
                dash[nd++] = m;
                add_stroke(dash, nd, 14 * sc, false, false);
                nd = 0;
                phase_end += off;
            } else {
                dash[0] = m;
                nd = 1;
                phase_end += on;
            }
            draw = !draw;
        }
        base += len;
        if (draw && nd < PL_MAX) dash[nd++] = b;
    }
    if (draw && nd > 1) add_stroke(dash, nd, 14 * sc, false, false);
    fill(&c, UI_C_XMAS_RED);

    /* The mound over the foot: 88×40, centred 2 px above the anchor. */
    shape_clear();
    add_ellipse((pt_t){ CANE_AX, CANE_AY - 2 }, 44, 20);
    fill(&c, UI_C_SNOW);
}

/* The lights, drawn from the labels' boxes like the mockup's lights(). The
 * image covers x ∈ [ox, ox + w), y ∈ [LIGHTS_OY, LIGHTS_OY + LIGHTS_H). */
#define LIGHTS_OY  40
#define LIGHTS_H  108   /* the lowest bulb ends near y = 143; the tiles' caps start at 152 */
static int g_lights_ox, g_lights_key[4];

static void bulb(canvas_t *c, float x, float y, float rot_deg, int n)
{
    static lv_color_t cols[4];
    cols[0] = UI_C_ALERT;
    cols[1] = UI_C_SUN;
    cols[2] = UI_C_PHOTOS;
    cols[3] = UI_C_CHAT;
    float rad = rot_deg * 3.1415927f / 180.f, cr = cosf(rad), sr = sinf(rad);
    pt_t p[24];
    for (int i = 0; i < 24; i++) {
        float a = 6.2831853f * (float)i / 24.f;
        float ex = 6.5f * cosf(a), ey = 11 + 9.5f * sinf(a);
        p[i] = (pt_t){ x + ex * cr - ey * sr, y + ex * sr + ey * cr };
    }
    shape_clear();
    shape_poly(p, 24);
    fill(c, cols[n % 4]);
    shape_clear();
    add_stroke(p, 24, 3, true, true);
    fill(c, UI_C_INK);
}

static int g_lights_builds;   /* tests: how often the picture was drawn */

static bool build_lights(int h0, int h1, int c0, int c1)
{
    g_lights_builds++;
    img_free(&g_lights);
    int ox = h0 - 40, w = (c1 + 40) - ox;
    canvas_t c;
    if (!img_make(&g_lights, w, LIGHTS_H, &c)) return false;
    g_lights_ox = ox;

    float W = (float)(h1 - h0), G = (float)(c0 - h1), V = (float)(c1 - c0);
    float hA = (float)h0 + .41f * W;
    float fh0 = (float)h0, fh1 = (float)h1, fc0 = (float)c0, fc1 = (float)c1;
    typedef struct { pt_t p0, c1, c2, p3; int bulbs; } seg_t;
    seg_t segs[6] = {
        { { fh0 - 16, 92 }, { fh0 - 20, 74 }, { fh0 - 8, 60 }, { fh0, 57 }, 0 },
        { { fh0, 57 }, { fh0 + .2f * W, 78 }, { hA - .2f * W, 70 }, { hA, 62 }, 3 },
        { { hA, 62 }, { hA + .15f * W, 86 }, { fh1 - .1f * W, 70 }, { fh1, 52 }, 4 },
        { { fh1, 52 }, { fh1 + .22f * G, 152 }, { fh1 + .5f * G, 128 }, { fc0, 66 }, 16 },
        { { fc0, 66 }, { fc0 + .3f * V, 86 }, { fc1 - .35f * V, 82 }, { fc1, 55 }, 4 },
        { { fc1, 55 }, { fc1 + 10, 58 }, { fc1 + 20, 72 }, { fc1 + 15, 96 }, 0 },
    };
    /* Everything below in image space. */
    float dx = (float)-ox, dy = (float)-LIGHTS_OY;
    for (int i = 0; i < 6; i++) {
        seg_t *s = &segs[i];
        s->p0.x += dx; s->p0.y += dy; s->c1.x += dx; s->c1.y += dy;
        s->c2.x += dx; s->c2.y += dy; s->p3.x += dx; s->p3.y += dy;
    }

    shape_clear();
    for (int i = 0; i < 6; i++) {
        pl_t *l = &g_pl;
        l->n = 0;
        pl_add(l, segs[i].p0.x, segs[i].p0.y);
        pl_cubic(l, segs[i].p0, segs[i].c1, segs[i].c2, segs[i].p3);
        add_stroke(l->p, l->n, 3, false, true);
    }
    fill(&c, UI_C_INK);

    uint64_t seed = 7;
    int n = 0;
    for (int i = 0; i < 6; i++) {
        for (int b = 0; b < segs[i].bulbs; b++, n++) {
            seed = (seed * 16807) % 2147483647;
            float r1 = (float)seed / 2147483647.f;
            seed = (seed * 16807) % 2147483647;
            float r2 = (float)seed / 2147483647.f;
            float t = ((float)b + .5f + (r1 - .5f) * .5f) / (float)segs[i].bulbs;
            pt_t q = cubic_at(segs[i].p0, segs[i].c1, segs[i].c2, segs[i].p3, t);
            bulb(&c, q.x, q.y, (r2 - .5f) * 36, n);
        }
    }
    bulb(&c, fh0 - 16 + dx, 90 + dy, 14, 2);
    bulb(&c, fc1 + 15 + dx, 94 + dy, -10, 0);

    shape_clear();
    for (int i = 1; i < 6; i++) add_circle(segs[i].p0, 5);
    fill(&c, UI_C_INK);

    g_lights_key[0] = h0; g_lights_key[1] = h1; g_lights_key[2] = c0; g_lights_key[3] = c1;
    return true;
}

/* ==== 4. Objects ============================================================ */

/* One falling thing. Units: positions in 1/16 px, speed in 1/16 px per tick,
 * the sway angle in 1/16 degree. */
typedef struct {
    int16_t  x0, y0;      /* where it starts (the mockup's spot) */
    uint8_t  kind;        /* 0 = dot, else the flake's px size */
    uint8_t  size;        /* dot diameter */
    int16_t  dy;          /* fall per tick */
    uint8_t  amp;         /* sway, px */
    int16_t  step;        /* sway angle per tick */
    int16_t  phase0;
} flake_def_t;

#define NFLAKES 19
static const flake_def_t k_flakes[NFLAKES] = {
    /* the mockup's flakes */
    {   26, 150, 30, 0, 14, 7,  36,   0 }, { 1216, 140, 30, 0, 18, 8,  30, 400 },
    {   26, 420, 24, 0, 12, 6,  44, 900 }, { 1236, 470, 30, 0, 16, 7,  34, 1500 },
    {  836, 722, 30, 0, 20, 9,  32, 2200 },
    /* and three more, falling behind the tiles */
    {  560, 250, 24, 0, 13, 7,  40, 300 }, { 1100, 620, 24, 0, 17, 6,  38, 1700 },
    {  330,  30, 24, 0, 15, 8,  33, 2600 },
    /* the mockup's dots */
    {   22, 250,  0, 10, 10, 4,  50, 100 }, { 1250, 300,  0,  8, 12, 4,  46, 1100 },
    {   30, 620,  0, 12,  9, 5,  42, 2000 }, { 1244, 640,  0, 10, 14, 4,  48, 700 },
    {  436, 300,  0,  8, 11, 3,  52, 1300 }, {  838, 520,  0,  8, 13, 3,  45, 2400 },
    {  240, 140,  0,  8,  9, 4,  47, 600 }, { 1000, 144,  0,  8, 12, 4,  41, 1800 },
    /* and three more */
    {  640, 110,  0,  8, 10, 3,  49, 500 }, { 1120, 100,  0, 10, 11, 4,  43, 1900 },
    {  250, 700,  0,  8, 14, 4,  44, 2800 },
};

#define SNOW_TICK_MS 40

static bool        g_on;
static lv_obj_t   *g_root;
static lv_obj_t   *g_scenery[NFLAKES + 3];   /* flakes, drift, two canes */
static int         g_nscenery;
static lv_obj_t   *g_flake_obj[NFLAKES];
static int32_t     g_y16[NFLAKES];
static int32_t     g_ph[NFLAKES];
static int         g_sin0[NFLAKES];
static int         g_px[NFLAKES], g_py[NFLAKES];
static lv_obj_t   *g_caps[UI_XMAS_MAX_TILES];
static lv_obj_t   *g_tiles[UI_XMAS_MAX_TILES];
static int         g_ncaps;
static lv_obj_t   *g_lights_obj;
static lv_timer_t *g_snow_tmr;
static bool        g_paused;     /* the display is locked or off */

static lv_obj_t *add_image(lv_obj_t *parent, const img_t *im, int x, int y)
{
    if (!im->px) return NULL;   /* never an image without pixels */
    lv_obj_t *o = lv_image_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE |
                         LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_image_set_src(o, &im->dsc);
    lv_obj_set_pos(o, x, y);
    return o;
}

static void snow_place(int i)
{
    const flake_def_t *d = &k_flakes[i];
    if (!g_flake_obj[i]) return;
    int sw = (lv_trigo_sin((int16_t)((g_ph[i] >> 4) % 360)) - g_sin0[i]) * d->amp / 32768;
    int x = d->x0 + sw, y = g_y16[i] >> 4;
    if (x != g_px[i] || y != g_py[i]) {
        g_px[i] = x;
        g_py[i] = y;
        lv_obj_set_pos(g_flake_obj[i], x, y);
    }
}

static void snow_reset(void)
{
    for (int i = 0; i < NFLAKES; i++) {
        const flake_def_t *d = &k_flakes[i];
        g_y16[i] = (int32_t)d->y0 * 16;
        g_ph[i] = d->phase0;
        g_sin0[i] = lv_trigo_sin((int16_t)((d->phase0 >> 4) % 360));
        g_px[i] = d->x0;
        g_py[i] = d->y0;
        if (g_flake_obj[i]) lv_obj_set_pos(g_flake_obj[i], d->x0, d->y0);
    }
}

static void snow_tick_cb(lv_timer_t *t)
{
    (void)t;
    for (int i = 0; i < NFLAKES; i++) {
        const flake_def_t *d = &k_flakes[i];
        int sz = d->kind ? d->kind : d->size;
        g_y16[i] += d->dy;
        if ((g_y16[i] >> 4) >= UI_H) g_y16[i] = (int32_t)(-sz - 2) * 16;   /* wrap to the top */
        g_ph[i] += d->step;
        if (g_ph[i] >= 360 * 16) g_ph[i] -= 360 * 16;
        snow_place(i);
    }
}

static void snow_stop(void)
{
    if (g_snow_tmr) {
        lv_timer_delete(g_snow_tmr);
        g_snow_tmr = NULL;
    }
}

static void tile_ext_cb(lv_event_t *e)
{
    /* The cap overhangs the tile by 16 px above, 8 to the sides; a moving
     * tile must invalidate that too. */
    int32_t *p = lv_event_get_param(e);
    if (p && *p < 24) *p = 24;
}

static void remove_objects(void)
{
    snow_stop();
    for (int i = 0; i < g_nscenery; i++) if (g_scenery[i]) lv_obj_delete(g_scenery[i]);
    g_nscenery = 0;
    memset(g_flake_obj, 0, sizeof(g_flake_obj));
    for (int i = 0; i < g_ncaps; i++) {
        if (g_caps[i]) lv_obj_delete(g_caps[i]);
        g_caps[i] = NULL;
        if (g_tiles[i]) {
            lv_obj_remove_event_cb(g_tiles[i], tile_ext_cb);
            lv_obj_remove_flag(g_tiles[i], LV_OBJ_FLAG_OVERFLOW_VISIBLE);
            lv_obj_refresh_ext_draw_size(g_tiles[i]);
        }
        g_tiles[i] = NULL;
    }
    g_ncaps = 0;
    if (g_lights_obj) lv_obj_delete(g_lights_obj);
    g_lights_obj = NULL;
    img_free(&g_cap);
    img_free(&g_drift);
    img_free(&g_flake24);
    img_free(&g_flake30);
    img_free(&g_cane[0]);
    img_free(&g_cane[1]);
    img_free(&g_lights);
    scratch_free();
}

static bool build_scenery(lv_obj_t *root)
{
    build_drift();
    build_flake(&g_flake24, 24);
    build_flake(&g_flake30, 30);
    build_cane(&g_cane[0], -48);
    build_cane(&g_cane[1], 44);
    if (!g_drift.px || !g_flake24.px || !g_flake30.px || !g_cane[0].px || !g_cane[1].px)
        return false;   /* all or nothing: no object without its picture */

    int idx = 0;   /* lowest children of the root: under the labels and tiles */
    g_nscenery = 0;
    for (int i = 0; i < NFLAKES; i++) {
        const flake_def_t *d = &k_flakes[i];
        lv_obj_t *o;
        if (d->kind) {
            o = add_image(root, d->kind == 24 ? &g_flake24 : &g_flake30, d->x0, d->y0);
        } else {
            o = ui_obj(root);
            lv_obj_set_size(o, d->size, d->size);
            lv_obj_set_pos(o, d->x0, d->y0);
            lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(o, UI_C_SNOW, 0);
            lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        }
        lv_obj_move_to_index(o, idx++);
        g_flake_obj[i] = o;
        g_scenery[g_nscenery++] = o;
    }
    lv_obj_t *dr = add_image(root, &g_drift, 0, UI_H - DRIFT_H);
    lv_obj_move_to_index(dr, idx++);
    g_scenery[g_nscenery++] = dr;
    static const int cane_x[2] = { 530, 1050 }, cane_y[2] = { 790, 786 };
    for (int i = 0; i < 2; i++) {
        lv_obj_t *cn = add_image(root, &g_cane[i], cane_x[i] - CANE_AX, cane_y[i] - CANE_AY);
        lv_obj_move_to_index(cn, idx++);
        g_scenery[g_nscenery++] = cn;
    }
    snow_reset();
    return true;
}

static bool build_caps(const ui_xmas_scene_t *sc)
{
    build_cap();
    if (!g_cap.px) return false;
    g_ncaps = 0;
    for (int i = 0; i < sc->count && i < UI_XMAS_MAX_TILES; i++) {
        lv_obj_t *tile = sc->tile[i];
        lv_obj_add_flag(tile, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
        lv_obj_add_event_cb(tile, tile_ext_cb, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
        lv_obj_refresh_ext_draw_size(tile);
        lv_obj_t *cap = add_image(tile, &g_cap, CAP_DX, CAP_DY);
        lv_obj_add_flag(cap, LV_OBJ_FLAG_FLOATING);   /* never part of a layout */
        /* Above the face, below the "Now" tag. */
        lv_obj_move_to_index(cap, (int32_t)lv_obj_get_index(sc->tag[i]));
        g_caps[i] = cap;
        g_tiles[i] = tile;
        g_ncaps++;
    }
    return true;
}

static void lights_geometry(const ui_xmas_scene_t *sc, int *h0, int *h1, int *c0, int *c1)
{
    lv_obj_update_layout(sc->root);
    int hx = lv_obj_get_x(sc->hello), hw = lv_obj_get_width(sc->hello);
    int cx = lv_obj_get_x(sc->clock), cw = lv_obj_get_width(sc->clock);
    /* The clock's digits change width with the time: its right edge is fixed
     * (it is aligned right), so the left end comes from the widest "dd:dd"
     * in its font, measured once. The lights never depend on the time. */
    static int widest;
    if (!widest) {
        const lv_font_t *f = lv_obj_get_style_text_font(sc->clock, 0);
        int32_t ls = lv_obj_get_style_text_letter_space(sc->clock, 0);
        char dd[2] = { '0', 0 };
        int32_t best = 0;
        char best_d = '0';
        for (char d = '0'; d <= '9'; d++) {
            lv_point_t sz;
            dd[0] = d;
            lv_text_get_size(&sz, dd, f, ls, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x > best) { best = sz.x; best_d = d; }
        }
        char t[6] = { best_d, best_d, ':', best_d, best_d, 0 };
        lv_point_t sz;
        lv_text_get_size(&sz, t, f, ls, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        widest = sz.x > 0 ? sz.x : cw;
    }
    *h0 = hx + 6;
    *h1 = hx + hw - 8;
    *c0 = cx + cw - widest + 8;
    *c1 = cx + cw - 6;
}

bool ui_xmas_open(const ui_xmas_scene_t *sc)
{
    bool want = ui_xmas_active_now();
    if (!sc || !sc->root) return false;

    if (!want) {
        if (g_on || g_nscenery || g_ncaps || g_lights_obj) remove_objects();
        g_on = false;
        lv_obj_set_style_bg_color(sc->root, UI_C_BG, 0);
        return false;
    }

    g_root = sc->root;
    bool ok = true;
    if (!g_nscenery) ok = build_scenery(sc->root);
    if (ok && !g_ncaps) ok = build_caps(sc);
    if (ok) {
        int h0, h1, c0, c1;
        lights_geometry(sc, &h0, &h1, &c0, &c1);
        if (!g_lights.px || g_lights_key[0] != h0 || g_lights_key[1] != h1 ||
            g_lights_key[2] != c0 || g_lights_key[3] != c1) {
            if (g_lights_obj) {
                lv_obj_delete(g_lights_obj);
                g_lights_obj = NULL;
            }
            ok = build_lights(h0, h1, c0, c1);
        }
        if (ok && !g_lights_obj) {
            g_lights_obj = add_image(sc->root, &g_lights, g_lights_ox, LIGHTS_OY);
            ok = g_lights_obj != NULL;
        }
    }
    scratch_free();
    if (!ok) {   /* a picture could not be made: Home stays plain for this opening */
        remove_objects();
        g_on = false;
        lv_obj_set_style_bg_color(sc->root, UI_C_BG, 0);
        return false;
    }
    lv_obj_set_style_bg_color(sc->root, UI_C_XMAS_BG, 0);
    lv_obj_move_foreground(g_lights_obj);

    ui_xmas_hide_caps(false);
    g_on = true;

    snow_reset();
    if (!g_snow_tmr) {
        g_snow_tmr = lv_timer_create(snow_tick_cb, SNOW_TICK_MS, NULL);
        if (g_snow_tmr && g_paused) lv_timer_pause(g_snow_tmr);   /* never running under a lock */
    }
    return true;
}

void ui_xmas_close(void)
{
    snow_stop();
}

void ui_xmas_set_paused(bool paused)
{
    g_paused = paused;
    if (!g_snow_tmr) return;
    if (paused) lv_timer_pause(g_snow_tmr);
    else        lv_timer_resume(g_snow_tmr);
}

bool ui_xmas_on(void)
{
    return g_on;
}

void ui_xmas_focus_shadow(lv_obj_t *tile, bool focused)
{
    if (g_on && focused && tile) lv_obj_set_style_shadow_color(tile, UI_C_XMAS_RED, 0);
}

void ui_xmas_hide_caps(bool hide)
{
    for (int i = 0; i < g_ncaps; i++) {
        if (!g_caps[i]) continue;
        if (hide) lv_obj_add_flag(g_caps[i], LV_OBJ_FLAG_HIDDEN);
        else      lv_obj_remove_flag(g_caps[i], LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_xmas_destroy(void)
{
    /* The root (and with it every object) is already gone. */
    snow_stop();
    memset(g_scenery, 0, sizeof(g_scenery));
    g_nscenery = 0;
    memset(g_flake_obj, 0, sizeof(g_flake_obj));
    memset(g_caps, 0, sizeof(g_caps));
    memset(g_tiles, 0, sizeof(g_tiles));
    g_ncaps = 0;
    g_lights_obj = NULL;
    g_root = NULL;
    g_on = false;
    img_free(&g_cap);
    img_free(&g_drift);
    img_free(&g_flake24);
    img_free(&g_flake30);
    img_free(&g_cane[0]);
    img_free(&g_cane[1]);
    img_free(&g_lights);
    scratch_free();
}

#ifdef CHATBOX_TESTING
bool ui_xmas_test_snow_running(void) { return g_snow_tmr != NULL; }
int  ui_xmas_test_snow_count(void)   { return g_flake_obj[0] ? NFLAKES : 0; }
bool ui_xmas_test_snow_pos(int i, int *x, int *y)
{
    if (i < 0 || i >= NFLAKES || !g_flake_obj[i]) return false;
    *x = g_px[i];
    *y = g_py[i];
    return true;
}
bool ui_xmas_test_has_ornaments(void)
{
    return g_nscenery || g_ncaps || g_lights_obj || g_cap.px || g_drift.px || g_lights.px ||
           g_edges || g_cx || g_cd || g_acc;
}
bool ui_xmas_test_scratch_held(void) { return g_edges || g_cx || g_cd || g_acc; }
bool ui_xmas_test_snow_paused(void)  { return g_snow_tmr && lv_timer_get_paused(g_snow_tmr); }
bool ui_xmas_test_lights_rows(int *first, int *last, int *h)
{
    if (!g_lights.px) return false;
    int w = (int)g_lights.dsc.header.w, hh = (int)g_lights.dsc.header.h;
    *first = -1; *last = -1; *h = hh;
    for (int y = 0; y < hh; y++)
        for (int x = 0; x < w; x++)
            if (g_lights.px[y * w + x] >> 24) { if (*first < 0) *first = y; *last = y; break; }
    return true;
}
int ui_xmas_test_lights_builds(void) { return g_lights_builds; }
lv_obj_t *ui_xmas_test_cap(int tile)
{
    return (tile >= 0 && tile < g_ncaps) ? g_caps[tile] : NULL;
}
#endif
