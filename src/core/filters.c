/* filters.c - pixel-art filters for the NES picture (see filters.h).
 * Scale2x / Scale3x are the AdvanceMAME rules (Andrea Mazzoleni's public algorithm description):
 * each pixel is split into 2x2 or 3x3 and a sub-pixel takes a neighbour's colour where two
 * neighbours of the same colour meet at a corner, which rounds staircase edges without blurring.
 * CRT / CRT curved: drawn straight at the size the picture is shown (filter_set_target), so the scanlines
 * line up with the screen's pixels at any window size. Each screen pixel looks up where it falls on the
 * NES picture (through a barrel bend for the curved tube) and is lit by a soft beam: bright in the middle
 * of each NES line, dark between lines. An aperture-grille mask (R, G, B columns) is added when there are
 * enough screen pixels for it. The lookups are worked out once per size and kept in tables. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "filters.h"

static const char *NAMES[FILTER_COUNT] = {
    "Sharp (nearest pixel)", "Sharp smooth (even pixels)", "Smooth (bilinear)",
    "Scale2x", "Scale3x", "Scale4x", "CRT (scanlines)", "CRT curved (bulging tube)",
};
static const int SCALES[FILTER_COUNT] = { 1, 3, 1, 2, 3, 4, 0, 0 };

const char *filter_name(int mode) { return (mode >= 0 && mode < FILTER_COUNT) ? NAMES[mode] : "?"; }
int filter_scale(int mode) { return (mode >= 0 && mode < FILTER_COUNT) ? SCALES[mode] : 1; }
int filter_linear(int mode) { return mode != FILTER_SHARP; }

/* pixel at (x, y) with the edges repeated */
#define PX(s, w, h, x, y) (s)[((y) < 0 ? 0 : (y) >= (h) ? (h) - 1 : (y)) * (w) + ((x) < 0 ? 0 : (x) >= (w) ? (w) - 1 : (x))]

static void nearest(const uint32_t *s, int w, int h, uint32_t *d, int k) {
    int dw = w * k;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t c = s[y * w + x];
            for (int j = 0; j < k; j++)
                for (int i = 0; i < k; i++) d[(y * k + j) * dw + x * k + i] = c;
        }
}

static void scale2x(const uint32_t *s, int w, int h, uint32_t *d) {
    int dw = w * 2;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t B = PX(s, w, h, x, y - 1), D = PX(s, w, h, x - 1, y), E = s[y * w + x];
            uint32_t F = PX(s, w, h, x + 1, y), H = PX(s, w, h, x, y + 1);
            uint32_t *o = d + (y * 2) * dw + x * 2;
            if (B != H && D != F) {
                o[0] = D == B ? D : E;
                o[1] = B == F ? F : E;
                o[dw] = D == H ? D : E;
                o[dw + 1] = H == F ? F : E;
            } else {
                o[0] = o[1] = o[dw] = o[dw + 1] = E;
            }
        }
}

static void scale3x(const uint32_t *s, int w, int h, uint32_t *d) {
    int dw = w * 3;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t A = PX(s, w, h, x - 1, y - 1), B = PX(s, w, h, x, y - 1), C = PX(s, w, h, x + 1, y - 1);
            uint32_t D = PX(s, w, h, x - 1, y), E = s[y * w + x], F = PX(s, w, h, x + 1, y);
            uint32_t G = PX(s, w, h, x - 1, y + 1), H = PX(s, w, h, x, y + 1), I = PX(s, w, h, x + 1, y + 1);
            uint32_t *o = d + (y * 3) * dw + x * 3;
            if (B != H && D != F) {
                o[0] = D == B ? D : E;
                o[1] = ((D == B && E != C) || (B == F && E != A)) ? B : E;
                o[2] = B == F ? F : E;
                o[dw] = ((D == B && E != G) || (D == H && E != A)) ? D : E;
                o[dw + 1] = E;
                o[dw + 2] = ((B == F && E != I) || (H == F && E != C)) ? F : E;
                o[2 * dw] = D == H ? D : E;
                o[2 * dw + 1] = ((D == H && E != I) || (H == F && E != G)) ? H : E;
                o[2 * dw + 2] = H == F ? F : E;
            } else {
                for (int j = 0; j < 3; j++) o[j * dw] = o[j * dw + 1] = o[j * dw + 2] = E;
            }
        }
}

/* ---------- CRT ---------- */
static int g_tw = 960, g_th = 720;            /* target size in screen pixels */
static int t_w, t_h, t_curved = -1, t_srcw, t_srch, t_mask;
static uint32_t *t_u;                         /* per screen pixel: source column << 8 | blend 0..255 */
static uint8_t *t_line;                       /* source line */
static uint16_t *t_wgt;                       /* brightness 0..~400 (beam x vignette x gain); 0 = outside the tube */

void filter_set_target(int w, int h) {
    g_tw = w < 64 ? 64 : w > FILTER_MAX_W ? FILTER_MAX_W : w;
    g_th = h < 60 ? 60 : h > FILTER_MAX_H ? FILTER_MAX_H : h;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static int crt_tables(int curved, int sw, int sh) {
    if (t_u && t_w == g_tw && t_h == g_th && t_curved == curved && t_srcw == sw && t_srch == sh) return 0;
    free(t_u); free(t_line); free(t_wgt);
    size_t n = (size_t)g_tw * g_th;
    t_u = malloc(n * 4); t_line = malloc(n); t_wgt = malloc(n * 2);
    if (!t_u || !t_line || !t_wgt) { free(t_u); free(t_line); free(t_wgt); t_u = NULL; t_line = NULL; t_wgt = NULL; return -1; }
    t_w = g_tw; t_h = g_th; t_curved = curved; t_srcw = sw; t_srch = sh;
    float lines = (float)t_h / sh;                                 /* screen pixels per NES line */
    float strength = clampf((lines - 1.4f) / 1.2f, 0.0f, 1.0f);  /* weak scanlines when the picture is small */
    t_mask = (float)t_w / sw >= 2.5f;
    float gain = 1.0f + 0.42f * strength + (t_mask ? 0.12f : 0.0f);
    /* bulge and corner rounding (curved): kept slight, like a real TV tube (user: "minimal like how tvs would") */
    const float cx = 0.035f, cy = 0.045f, corner = 0.035f;
    float px_x = 2.0f / t_w, px_y = 2.0f / t_h;                  /* one screen pixel in -1..1 units */
    for (int y = 0; y < t_h; y++)
        for (int x = 0; x < t_w; x++) {
            size_t i = (size_t)y * t_w + x;
            float nx = (x + 0.5f) / t_w * 2 - 1, ny = (y + 0.5f) / t_h * 2 - 1;
            float alpha = 1.0f, vig = 1.0f;
            if (curved) {
                float bx = nx * (1 + cx * ny * ny), by = ny * (1 + cy * nx * nx);
                nx = bx; ny = by;
                /* soft edge (about 1.5 screen pixels) and rounded corners */
                float ex = (1 - fabsf(nx)) / px_x, ey = (1 - fabsf(ny)) / px_y;
                alpha = clampf((ex < ey ? ex : ey) / 1.5f, 0, 1);
                float ax = fabsf(nx) - (1 - corner), ay = fabsf(ny) - (1 - corner);
                if (ax > 0 && ay > 0) {
                    float d = (corner - sqrtf(ax * ax + ay * ay)) / (px_x < px_y ? px_x : px_y);
                    alpha = alpha < clampf(d / 1.5f, 0, 1) ? alpha : clampf(d / 1.5f, 0, 1);
                }
                float ux = (nx + 1) / 2, uy = (ny + 1) / 2;
                float v = 16 * ux * uy * (1 - ux) * (1 - uy);
                vig = v > 0 ? powf(v, 0.12f) : 0;   /* gentle darkening towards the edges */
            }
            if (alpha <= 0) { t_u[i] = 0; t_line[i] = 0; t_wgt[i] = 0; continue; }
            float us = (nx + 1) / 2 * sw - 0.5f, vs = (ny + 1) / 2 * sh;
            int ui = (int)floorf(us); float fu = us - ui;
            fu = clampf((fu - 0.5f) * 1.6f + 0.5f, 0, 1);          /* keep the pixels fairly crisp sideways */
            if (ui < 0) { ui = 0; fu = 0; }
            if (ui > sw - 1) { ui = sw - 1; fu = 0; }
            int line = (int)floorf(vs); float fv = vs - line;
            if (line < 0) { line = 0; fv = 0.5f; }
            if (line > sh - 1) { line = sh - 1; fv = 0.5f; }
            float d = fabsf(fv - 0.5f) * 2;                          /* 0 = middle of the NES line, 1 = between lines */
            float beam = expf(-1.6f * d * d);
            beam = 1 - strength * (1 - beam);
            float w = beam * vig * alpha * gain;
            t_u[i] = (uint32_t)ui << 8 | (uint32_t)(fu * 255);
            t_line[i] = (uint8_t)line;
            int wi = (int)(w * 256 + 0.5f);
            t_wgt[i] = (uint16_t)(wi < 1 ? 1 : wi);   /* 0 is kept for "outside" */
            if (alpha <= 0.0f) t_wgt[i] = 0;
        }
    return 0;
}

/* rows y0..y1-1 of the CRT picture */
static void crt_rows(const uint32_t *src, int sw, uint32_t *dst, int y0, int y1) {
    /* mask per column phase, folded into one multiplier per channel: 256 = full */
    static const int MASK[3][3] = { { 256, 205, 205 }, { 205, 256, 205 }, { 205, 205, 256 } };
    static const int NOMASK[3] = { 256, 256, 256 };
    for (int y = y0; y < y1; y++) {
        uint32_t *o = dst + (size_t)y * t_w;
        const size_t base = (size_t)y * t_w;
        const uint32_t *tu = t_u + base;
        const uint8_t *tl = t_line + base;
        const uint16_t *tw = t_wgt + base;
        int phase = 0;
        for (int x = 0; x < t_w; x++) {
            const int *m = t_mask ? MASK[phase] : NOMASK;
            if (++phase == 3) phase = 0;
            int wgt = tw[x];
            if (!wgt) { o[x] = 0xFF000000; continue; }
            uint32_t t = tu[x];
            int ui = (int)(t >> 8), fu = (int)(t & 255);
            const uint32_t *row = src + (size_t)tl[x] * sw;
            uint32_t a = row[ui], b = row[ui + 1 < sw ? ui + 1 : ui];
            /* blend red and blue together, then green (two 8-bit lanes in one 32-bit word) */
            uint32_t rb = (((a & 0xFF00FF) * (uint32_t)(256 - fu) + (b & 0xFF00FF) * (uint32_t)fu) >> 8) & 0xFF00FF;
            uint32_t gg = (((a & 0x00FF00) * (uint32_t)(256 - fu) + (b & 0x00FF00) * (uint32_t)fu) >> 8) & 0x00FF00;
            int r = (int)(rb >> 16) * ((wgt * m[0]) >> 8) >> 8;
            int g = (int)(gg >> 8) * ((wgt * m[1]) >> 8) >> 8;
            int bl = (int)(rb & 255) * ((wgt * m[2]) >> 8) >> 8;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (bl > 255) bl = 255;
            o[x] = 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)bl;
        }
    }
}

/* the CRT picture is split into bands of rows, one per CPU core (worker threads made on first use) */
#ifdef _WIN32
#define MAX_WORKERS 15
static int n_workers = -1;
static HANDLE w_go[MAX_WORKERS], w_done[MAX_WORKERS];
static struct { const uint32_t *src; int sw; uint32_t *dst; int y0, y1; } w_job[MAX_WORKERS];
static DWORD WINAPI worker(LPVOID arg) {
    int i = (int)(intptr_t)arg;
    for (;;) {
        WaitForSingleObject(w_go[i], INFINITE);
        crt_rows(w_job[i].src, w_job[i].sw, w_job[i].dst, w_job[i].y0, w_job[i].y1);
        SetEvent(w_done[i]);
    }
}
static void start_workers(void) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    int n = (int)si.dwNumberOfProcessors - 1;   /* the calling thread does one band too */
    if (n > MAX_WORKERS) n = MAX_WORKERS;
    if (n < 0) n = 0;
    n_workers = 0;
    for (int i = 0; i < n; i++) {
        w_go[i] = CreateEventW(NULL, FALSE, FALSE, NULL);
        w_done[i] = CreateEventW(NULL, FALSE, FALSE, NULL);
        HANDLE t = CreateThread(NULL, 0, worker, (LPVOID)(intptr_t)i, 0, NULL);
        if (!w_go[i] || !w_done[i] || !t) break;
        CloseHandle(t);
        n_workers++;
    }
}
#endif

static void crt(const uint32_t *src, int sw, uint32_t *dst) {
#ifdef _WIN32
    if (n_workers < 0) start_workers();
    int parts = n_workers + 1;
    if (parts > 1 && t_h >= 64) {
        int band = (t_h + parts - 1) / parts;
        for (int i = 0; i < n_workers; i++) {
            int y0 = (i + 1) * band, y1 = y0 + band;
            if (y0 > t_h) y0 = t_h;
            if (y1 > t_h) y1 = t_h;
            w_job[i].src = src; w_job[i].sw = sw; w_job[i].dst = dst; w_job[i].y0 = y0; w_job[i].y1 = y1;
            SetEvent(w_go[i]);
        }
        crt_rows(src, sw, dst, 0, band < t_h ? band : t_h);
        WaitForMultipleObjects((DWORD)n_workers, w_done, TRUE, INFINITE);
        return;
    }
#endif
    crt_rows(src, sw, dst, 0, t_h);
}
void filter_apply(int mode, const uint32_t *src, int w, int h, uint32_t *dst, int *out_w, int *out_h) {
    static uint32_t tmp[512 * 480];   /* Scale4x: the 2x picture in between (NES 256x240) */
    int k = 1;
    switch (mode) {
    case FILTER_SHARP_SMOOTH: nearest(src, w, h, dst, 3); k = 3; break;
    case FILTER_SCALE2X: scale2x(src, w, h, dst); k = 2; break;
    case FILTER_SCALE3X: scale3x(src, w, h, dst); k = 3; break;
    case FILTER_SCALE4X:
        if (w * 2 * h * 2 > (int)(sizeof tmp / sizeof tmp[0])) { memcpy(dst, src, (size_t)w * h * 4); break; }
        scale2x(src, w, h, tmp); scale2x(tmp, w * 2, h * 2, dst); k = 4; break;
    case FILTER_CRT:
    case FILTER_CRT_CURVED:
        if (h <= 255 && crt_tables(mode == FILTER_CRT_CURVED, w, h) == 0) {
            crt(src, w, dst);
            *out_w = t_w; *out_h = t_h;
            return;
        }
        memcpy(dst, src, (size_t)w * h * 4);
        break;
    default:
        memcpy(dst, src, (size_t)w * h * 4);
        break;
    }
    *out_w = w * k; *out_h = h * k;
}
