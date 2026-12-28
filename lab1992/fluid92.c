#include <windows.h>
#include <stdio.h>
#include <string.h>

/*
 * FLUID92.EXE - Fixed-Point 2D Eulerian Smoke Fluid & Verlet Cloth Sandbox
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Real-time 2D Eulerian smoke solver (advection, divergence, Gauss-Seidel
 *     pressure projection) rendered through smooth 256-color neon ramps
 *   - Interactive Verlet cloth mesh with gravity, oscillating wind, and
 *     distance-constraint relaxation (drag with mouse, right-click to tear!)
 *   - Modes: Fluid, Cloth, or Both composited together
 */

#define ID_MODE_FLUID 201
#define ID_MODE_CLOTH 202
#define ID_MODE_BOTH  203
#define ID_PAL        204
#define ID_BURST      205
#define ID_WIND       206
#define ID_RESET      207
#define ID_PAUSE      208
#define ID_TIMER      1

/* Fluid grid (simulated in 8.8 fixed-point) */
#define GW            36
#define GH            24
#define GSZ           (GW * GH)
#define FX(x)         ((x) * 256)

/* DIB output size (4x fluid grid -> smooth bilinear look) */
#define VIEW_W        144
#define VIEW_H        96

/* Verlet cloth mesh */
#define CW            14
#define CH            10
#define CN            (CW * CH)
#define REST_X        8
#define REST_Y        7

#define MODE_FLUID    0
#define MODE_CLOTH    1
#define MODE_BOTH     2

typedef struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[256];
} BMI256;

typedef struct {
    int  x, y;     /* 12.4 fixed-point */
    int  ox, oy;
    BYTE pinned;
} NODE;

typedef struct {
    BYTE a, b;
    BYTE active;
    int  rest;
} LINK;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hBtnPal;
static HWND      g_hBtnWind;
static HWND      g_hBtnPause;

static HGLOBAL   g_hFb = NULL;
static BYTE far *g_fb  = NULL;

static HGLOBAL   g_hFluid = NULL;
static int far  *g_u    = NULL;
static int far  *g_v    = NULL;
static int far  *g_u0   = NULL;
static int far  *g_v0   = NULL;
static int far  *g_dens = NULL;
static int far  *g_d0   = NULL;
static int far  *g_div  = NULL;
static int far  *g_p    = NULL;

static NODE      g_nodes[CN];
static LINK      g_links[CW * CH * 2];
static int       g_linkCnt = 0;

static BMI256    g_bmi;
static const char *g_palNames[4] = { "Neon", "Fire", "Toxic", "Aurora" };

static int g_mode    = MODE_BOTH;
static int g_palIdx  = 0;
static int g_windOn  = 1;
static int g_playing = 1;
static int g_tick    = 0;

static int g_mouseDown  = 0;
static int g_mouseX     = 0;
static int g_mouseY     = 0;
static int g_prevMX     = 0;
static int g_prevMY     = 0;
static int g_grabNode   = -1;

static int g_vpLeft = 10, g_vpTop = 44, g_vpW = 604, g_vpH = 336;

static int sin256(int a)
{
    static const char q[17] = {
        0, 12, 25, 37, 49, 60, 71, 81, 90,
        98, 106, 112, 117, 121, 124, 126, 127
    };
    int idx;
    idx = (a & 255) >> 2;
    if (idx <= 16) return (int)q[idx];
    if (idx <= 32) return (int)q[32 - idx];
    if (idx <= 48) return -(int)q[idx - 32];
    return -(int)q[64 - idx];
}

static unsigned int isqrt_u(unsigned long v)
{
    unsigned long bit, res;
    res = 0UL;
    bit = 1UL << 30;
    while (bit > v) bit >>= 2;
    while (bit != 0UL) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (unsigned int)res;
}

static void build_palette(int idx)
{
    int i, r, g, b;
    for (i = 0; i < 256; i++) {
        if (idx == 0) {
            /* Deep midnight -> electric cyan -> neon magenta -> white */
            if (i < 96) {
                r = i / 6;
                g = (i * 2) / 3 + 12;
                b = i * 2 + 24;
            } else if (i < 192) {
                int k = i - 96;
                r = 16 + k * 2;
                g = 76 + k;
                b = 216;
            } else {
                int k = i - 192;
                r = 208 + (k * 47) / 63;
                g = 172 + (k * 83) / 63;
                b = 216 + (k * 39) / 63;
            }
        } else if (idx == 1) {
            /* Plasma fire ramp */
            r = (i < 100) ? i * 2 + 20 : 255;
            g = (i < 70) ? i / 3 : (i - 70) * 3 / 2;
            b = (i < 170) ? 10 : (i - 170) * 3;
        } else if (idx == 2) {
            /* Toxic lime / emerald */
            r = (i < 150) ? i / 4 : (i - 150) * 2;
            g = 14 + i;
            b = (i < 90) ? i : 90 + (i - 90) / 2;
        } else {
            /* Ice Aurora */
            r = (i < 140) ? i / 5 : (i - 140) * 2;
            g = 24 + (i * 4) / 5;
            b = 48 + i;
        }
        if (r < 0) r = 0; if (r > 255) r = 255;
        if (g < 0) g = 0; if (g > 255) g = 255;
        if (b < 0) b = 0; if (b > 255) b = 255;
        g_bmi.bmiColors[i].rgbRed      = (BYTE)r;
        g_bmi.bmiColors[i].rgbGreen    = (BYTE)g;
        g_bmi.bmiColors[i].rgbBlue     = (BYTE)b;
        g_bmi.bmiColors[i].rgbReserved = 0;
    }
}

static int fidx(int x, int y)
{
    if (x < 0) x = 0; if (x >= GW) x = GW - 1;
    if (y < 0) y = 0; if (y >= GH) y = GH - 1;
    return y * GW + x;
}

static void init_cloth(void)
{
    int x, y, i, sx, sy;
    sx = (VIEW_W - (CW - 1) * REST_X) / 2;
    sy = 14;
    for (y = 0; y < CH; y++) {
        for (x = 0; x < CW; x++) {
            i = y * CW + x;
            g_nodes[i].x  = (sx + x * REST_X) * 16;
            g_nodes[i].y  = (sy + y * REST_Y) * 16;
            g_nodes[i].ox = g_nodes[i].x;
            g_nodes[i].oy = g_nodes[i].y;
            g_nodes[i].pinned = (y == 0 && (x % 3 == 0 || x == CW - 1)) ? 1 : 0;
        }
    }
    g_linkCnt = 0;
    for (y = 0; y < CH; y++) {
        for (x = 0; x < CW; x++) {
            i = y * CW + x;
            if (x < CW - 1) {
                g_links[g_linkCnt].a = (BYTE)i;
                g_links[g_linkCnt].b = (BYTE)(i + 1);
                g_links[g_linkCnt].rest = REST_X * 16;
                g_links[g_linkCnt].active = 1;
                g_linkCnt++;
            }
            if (y < CH - 1) {
                g_links[g_linkCnt].a = (BYTE)i;
                g_links[g_linkCnt].b = (BYTE)(i + CW);
                g_links[g_linkCnt].rest = REST_Y * 16;
                g_links[g_linkCnt].active = 1;
                g_linkCnt++;
            }
        }
    }
}

static void reset_fluid(void)
{
    int i;
    if (!g_u) return;
    for (i = 0; i < GSZ; i++) {
        g_u[i] = 0; g_v[i] = 0;
        g_u0[i] = 0; g_v0[i] = 0;
        g_dens[i] = 0; g_d0[i] = 0;
        g_div[i] = 0; g_p[i] = 0;
    }
}

static void inject_burst(void)
{
    int cx, cy, dx, dy, i;
    cx = GW / 2;
    cy = GH / 2;
    for (dy = -3; dy <= 3; dy++) {
        for (dx = -3; dx <= 3; dx++) {
            i = fidx(cx + dx, cy + dy);
            g_dens[i] += 220;
            if (g_dens[i] > 255) g_dens[i] = 255;
            g_u[i] += dx * 90;
            g_v[i] += dy * 90 - 120;
        }
    }
}

static void advect_field(int far *dst, const int far *src, const int far *u, const int far *v, int damp)
{
    int x, y, i0, j0, i1, j1;
    long sx, sy, s1, t1, s0, t0, val;
    long v00, v01, v10, v11;

    for (y = 1; y < GH - 1; y++) {
        for (x = 1; x < GW - 1; x++) {
            sx = (long)x * 256L - (long)u[y * GW + x];
            sy = (long)y * 256L - (long)v[y * GW + x];
            if (sx < 128L) sx = 128L;
            if (sx > (long)(GW - 2) * 256L + 128L) sx = (long)(GW - 2) * 256L + 128L;
            if (sy < 128L) sy = 128L;
            if (sy > (long)(GH - 2) * 256L + 128L) sy = (long)(GH - 2) * 256L + 128L;

            i0 = (int)(sx >> 8);
            j0 = (int)(sy >> 8);
            i1 = i0 + 1;
            j1 = j0 + 1;
            s1 = sx & 255L;
            t1 = sy & 255L;
            s0 = 256L - s1;
            t0 = 256L - t1;

            v00 = src[j0 * GW + i0];
            v01 = src[j1 * GW + i0];
            v10 = src[j0 * GW + i1];
            v11 = src[j1 * GW + i1];

            val = (s0 * ((t0 * v00 + t1 * v01) >> 8) +
                   s1 * ((t0 * v10 + t1 * v11) >> 8)) >> 8;
            val = (val * (long)damp) >> 8;
            if (val > 2000L) val = 2000L;
            if (val < -2000L) val = -2000L;
            dst[y * GW + x] = (int)val;
        }
    }
}

static void step_fluid(void)
{
    int x, y, i, iter, ex;
    long dsum;

    if (!g_u) return;

    /* Continuous gentle twin plume emitter so screen is always alive */
    ex = (GW / 2) + (sin256(g_tick * 5) >> 4);
    for (i = -1; i <= 1; i++) {
        int idx = fidx(ex + i, GH - 3);
        g_dens[idx] += 95;
        if (g_dens[idx] > 255) g_dens[idx] = 255;
        g_v[idx] -= 130;
        g_u[idx] += sin256(g_tick * 7) * 2;
    }

    /* Project velocity field (divergence + 4 Gauss-Seidel iterations) */
    for (y = 1; y < GH - 1; y++) {
        for (x = 1; x < GW - 1; x++) {
            i = y * GW + x;
            g_div[i] = -((g_u[i + 1] - g_u[i - 1]) + (g_v[i + GW] - g_v[i - GW])) / 2;
            g_p[i] = 0;
        }
    }
    for (iter = 0; iter < 4; iter++) {
        for (y = 1; y < GH - 1; y++) {
            for (x = 1; x < GW - 1; x++) {
                i = y * GW + x;
                g_p[i] = (g_div[i] + g_p[i - 1] + g_p[i + 1] +
                          g_p[i - GW] + g_p[i + GW]) >> 2;
            }
        }
    }
    for (y = 1; y < GH - 1; y++) {
        for (x = 1; x < GW - 1; x++) {
            i = y * GW + x;
            g_u[i] -= (g_p[i + 1] - g_p[i - 1]) / 2;
            g_v[i] -= (g_p[i + GW] - g_p[i - GW]) / 2;
        }
    }

    /* Swap buffers and advect */
    for (i = 0; i < GSZ; i++) {
        g_u0[i] = g_u[i];
        g_v0[i] = g_v[i];
        g_d0[i] = g_dens[i];
    }
    advect_field(g_u, g_u0, g_u0, g_v0, 248);
    advect_field(g_v, g_v0, g_u0, g_v0, 248);
    advect_field(g_dens, g_d0, g_u, g_v, 250);

    /* Slight density clamp & boundary fade */
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            i = y * GW + x;
            if (x == 0 || x == GW - 1 || y == 0 || y == GH - 1) {
                g_u[i] = 0; g_v[i] = 0; g_dens[i] = (g_dens[i] * 7) >> 3;
            } else {
                dsum = g_dens[i];
                if (dsum < 0) dsum = 0;
                if (dsum > 255) dsum = 255;
                g_dens[i] = (int)dsum;
            }
        }
    }
}

static void step_cloth(void)
{
    int i, iter, vx, vy, wind;
    NODE *a, *b;
    long dx, dy, dist, diff, ox, oy;

    wind = g_windOn ? ((sin256(g_tick * 4) + sin256(g_tick * 9)) / 18) : 0;

    for (i = 0; i < CN; i++) {
        if (g_nodes[i].pinned) continue;
        if (i == g_grabNode && g_mouseDown) continue;
        vx = ((g_nodes[i].x - g_nodes[i].ox) * 15) / 16;
        vy = ((g_nodes[i].y - g_nodes[i].oy) * 15) / 16;
        g_nodes[i].ox = g_nodes[i].x;
        g_nodes[i].oy = g_nodes[i].y;
        g_nodes[i].x += vx + wind;
        g_nodes[i].y += vy + 4; /* gravity */
        if (g_nodes[i].x < 32) g_nodes[i].x = 32;
        if (g_nodes[i].x > (VIEW_W - 2) * 16) g_nodes[i].x = (VIEW_W - 2) * 16;
        if (g_nodes[i].y < 16) g_nodes[i].y = 16;
        if (g_nodes[i].y > (VIEW_H - 2) * 16) g_nodes[i].y = (VIEW_H - 2) * 16;
    }

    for (iter = 0; iter < 3; iter++) {
        for (i = 0; i < g_linkCnt; i++) {
            if (!g_links[i].active) continue;
            a = &g_nodes[g_links[i].a];
            b = &g_nodes[g_links[i].b];
            dx = (long)b->x - (long)a->x;
            dy = (long)b->y - (long)a->y;
            dist = (long)isqrt_u((unsigned long)(dx * dx + dy * dy));
            if (dist < 1L) continue;
            diff = ((dist - (long)g_links[i].rest) * 128L) / dist;
            ox = (dx * diff) >> 9;
            oy = (dy * diff) >> 9;
            if (!a->pinned && !(g_links[i].a == g_grabNode && g_mouseDown)) {
                a->x += (int)ox;
                a->y += (int)oy;
            }
            if (!b->pinned && !(g_links[i].b == g_grabNode && g_mouseDown)) {
                b->x -= (int)ox;
                b->y -= (int)oy;
            }
        }
    }
}

static void put_px(int x, int y, BYTE col)
{
    if (x < 0 || y < 0 || x >= VIEW_W || y >= VIEW_H) return;
    g_fb[(DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W + (DWORD)x] = col;
}

static void draw_line_fb(int x0, int y0, int x1, int y1, BYTE col)
{
    int dx, dy, sx, sy, err, e2;
    dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    dy = (y1 > y0) ? (y1 - y0) : (y0 - y1);
    sx = (x0 < x1) ? 1 : -1;
    sy = (y0 < y1) ? 1 : -1;
    err = dx - dy;
    for (;;) {
        put_px(x0, y0, col);
        if (x0 == x1 && y0 == y1) break;
        e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx)  { err += dx; y0 += sy; }
    }
}

static void render_frame(void)
{
    int x, y, gx, gy, fx, fy, d00, d10, d01, d11, d, i;
    DWORD rowOff;
    NODE *a, *b;
    BYTE col;

    if (!g_fb) return;

    if (g_mode == MODE_FLUID || g_mode == MODE_BOTH) {
        for (y = 0; y < VIEW_H; y++) {
            gy = y >> 2;
            fy = (y & 3) * 64;
            rowOff = (DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W;
            for (x = 0; x < VIEW_W; x++) {
                gx = x >> 2;
                fx = (x & 3) * 64;
                d00 = g_dens[fidx(gx, gy)];
                d10 = g_dens[fidx(gx + 1, gy)];
                d01 = g_dens[fidx(gx, gy + 1)];
                d11 = g_dens[fidx(gx + 1, gy + 1)];
                d = (int)((((long)d00 * (256 - fx) + (long)d10 * fx) * (256 - fy) +
                           ((long)d01 * (256 - fx) + (long)d11 * fx) * fy) >> 16);
                if (d < 0) d = 0;
                if (d > 255) d = 255;
                g_fb[rowOff + x] = (BYTE)d;
            }
        }
    } else {
        for (y = 0; y < VIEW_H; y++) {
            rowOff = (DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W;
            for (x = 0; x < VIEW_W; x++) g_fb[rowOff + x] = (BYTE)(y / 6);
        }
    }

    if (g_mode == MODE_CLOTH || g_mode == MODE_BOTH) {
        for (i = 0; i < g_linkCnt; i++) {
            if (!g_links[i].active) continue;
            a = &g_nodes[g_links[i].a];
            b = &g_nodes[g_links[i].b];
            col = (BYTE)(185 + ((g_links[i].a / CW) * 6));
            if (col > 250) col = 250;
            draw_line_fb(a->x >> 4, a->y >> 4, b->x >> 4, b->y >> 4, col);
        }
        for (i = 0; i < CN; i++) {
            if (g_nodes[i].pinned) {
                int px = g_nodes[i].x >> 4;
                int py = g_nodes[i].y >> 4;
                put_px(px, py, 255);
                put_px(px + 1, py, 255);
                put_px(px, py + 1, 255);
            }
        }
    }
}

static void handle_mouse_input(int mx, int my, int firstDown)
{
    int fx, fy, gx, gy, dx, dy, i, best, bestD, d;
    fx = (int)(((long)(mx - g_vpLeft) * (long)VIEW_W) / (long)g_vpW);
    fy = (int)(((long)(my - g_vpTop) * (long)VIEW_H) / (long)g_vpH);
    if (fx < 0 || fy < 0 || fx >= VIEW_W || fy >= VIEW_H) return;

    if (g_mode == MODE_FLUID || g_mode == MODE_BOTH) {
        gx = fx >> 2;
        gy = fy >> 2;
        dx = (mx - g_prevMX) * 28;
        dy = (my - g_prevMY) * 28;
        if (dx > 600) dx = 600; if (dx < -600) dx = -600;
        if (dy > 600) dy = 600; if (dy < -600) dy = -600;
        for (i = -1; i <= 1; i++) {
            int j;
            for (j = -1; j <= 1; j++) {
                int idx = fidx(gx + i, gy + j);
                g_u[idx] += dx;
                g_v[idx] += dy;
                g_dens[idx] += 130;
                if (g_dens[idx] > 255) g_dens[idx] = 255;
            }
        }
    }

    if (g_mode == MODE_CLOTH || g_mode == MODE_BOTH) {
        if (firstDown) {
            best = -1; bestD = 320;
            for (i = 0; i < CN; i++) {
                int nx = g_nodes[i].x >> 4;
                int ny = g_nodes[i].y >> 4;
                d = (nx - fx) * (nx - fx) + (ny - fy) * (ny - fy);
                if (d < bestD) { bestD = d; best = i; }
            }
            g_grabNode = best;
        }
        if (g_grabNode >= 0 && !g_nodes[g_grabNode].pinned) {
            g_nodes[g_grabNode].x = fx * 16;
            g_nodes[g_grabNode].y = fy * 16;
            g_nodes[g_grabNode].ox = fx * 16;
            g_nodes[g_grabNode].oy = fy * 16;
        }
    }
}

static void tear_cloth_at(int mx, int my)
{
    int fx, fy, i, ax, ay, bx, by, cx, cy;
    fx = (int)(((long)(mx - g_vpLeft) * (long)VIEW_W) / (long)g_vpW);
    fy = (int)(((long)(my - g_vpTop) * (long)VIEW_H) / (long)g_vpH);
    for (i = 0; i < g_linkCnt; i++) {
        if (!g_links[i].active) continue;
        ax = g_nodes[g_links[i].a].x >> 4;
        ay = g_nodes[g_links[i].a].y >> 4;
        bx = g_nodes[g_links[i].b].x >> 4;
        by = g_nodes[g_links[i].b].y >> 4;
        cx = (ax + bx) / 2;
        cy = (ay + by) / 2;
        if ((cx - fx) * (cx - fx) + (cy - fy) * (cy - fy) <= 36) {
            g_links[i].active = 0;
        }
    }
}

static void paint_window(HDC hdc, const RECT *rc)
{
    HBRUSH hBg;
    RECT r;
    char info[128];

    hBg = CreateSolidBrush(RGB(14, 16, 26));
    FillRect(hdc, rc, hBg);
    DeleteObject(hBg);

    r.left = 0; r.top = 0; r.right = rc->right; r.bottom = 38;
    hBg = CreateSolidBrush(RGB(28, 32, 48));
    FillRect(hdc, &r, hBg);
    DeleteObject(hBg);

    g_vpLeft = 10;
    g_vpTop  = 44;
    g_vpW    = rc->right - 20;
    g_vpH    = rc->bottom - 70;
    if (g_vpW < 64) g_vpW = 64;
    if (g_vpH < 64) g_vpH = 64;

    if (g_fb) {
        StretchDIBits(hdc, g_vpLeft, g_vpTop, g_vpW, g_vpH,
                      0, 0, VIEW_W, VIEW_H,
                      g_fb, (BITMAPINFO FAR *)&g_bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(150, 230, 255));
    wsprintf(info, "Mode: %s  |  Left-drag: Swirl Smoke / Pull Cloth  |  Right-click: Tear Cloth  |  Pal: %s",
             (LPSTR)(g_mode == MODE_FLUID ? "Smoke" : (g_mode == MODE_CLOTH ? "Cloth" : "Smoke+Cloth")),
             (LPSTR)g_palNames[g_palIdx]);
    TextOut(hdc, 10, rc->bottom - 20, info, lstrlen(info));
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    int mx, my;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFb = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)VIEW_W * (DWORD)VIEW_H);
        if (g_hFb) g_fb = (BYTE far *)GlobalLock(g_hFb);

        g_hFluid = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)GSZ * sizeof(int) * 8UL);
        if (g_hFluid) {
            int far *p = (int far *)GlobalLock(g_hFluid);
            g_u    = p;
            g_v    = p + GSZ;
            g_u0   = p + GSZ * 2;
            g_v0   = p + GSZ * 3;
            g_dens = p + GSZ * 4;
            g_d0   = p + GSZ * 5;
            g_div  = p + GSZ * 6;
            g_p    = p + GSZ * 7;
        }

        g_bmi.bmiHeader.biSize          = sizeof(BITMAPINFOHEADER);
        g_bmi.bmiHeader.biWidth         = VIEW_W;
        g_bmi.bmiHeader.biHeight        = VIEW_H;
        g_bmi.bmiHeader.biPlanes        = 1;
        g_bmi.bmiHeader.biBitCount      = 8;
        g_bmi.bmiHeader.biCompression   = BI_RGB;
        g_bmi.bmiHeader.biClrUsed       = 256;
        g_bmi.bmiHeader.biClrImportant  = 256;
        build_palette(0);
        init_cloth();
        inject_burst();
        render_frame();

        CreateWindow("BUTTON", "Smoke", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     8, 7, 64, 24, hWnd, (HMENU)ID_MODE_FLUID, g_hInst, NULL);
        CreateWindow("BUTTON", "Cloth", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     78, 7, 64, 24, hWnd, (HMENU)ID_MODE_CLOTH, g_hInst, NULL);
        CreateWindow("BUTTON", "Both", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     148, 7, 60, 24, hWnd, (HMENU)ID_MODE_BOTH, g_hInst, NULL);
        g_hBtnPal = CreateWindow("BUTTON", "Neon", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                 220, 7, 66, 24, hWnd, (HMENU)ID_PAL, g_hInst, NULL);
        CreateWindow("BUTTON", "Burst", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     292, 7, 64, 24, hWnd, (HMENU)ID_BURST, g_hInst, NULL);
        g_hBtnWind = CreateWindow("BUTTON", "Wind:ON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  362, 7, 74, 24, hWnd, (HMENU)ID_WIND, g_hInst, NULL);
        CreateWindow("BUTTON", "Reset", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     442, 7, 62, 24, hWnd, (HMENU)ID_RESET, g_hInst, NULL);
        g_hBtnPause = CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   510, 7, 64, 24, hWnd, (HMENU)ID_PAUSE, g_hInst, NULL);

        SetTimer(hWnd, ID_TIMER, 40, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_MODE_FLUID: g_mode = MODE_FLUID; break;
        case ID_MODE_CLOTH: g_mode = MODE_CLOTH; break;
        case ID_MODE_BOTH:  g_mode = MODE_BOTH;  break;
        case ID_PAL:
            g_palIdx = (g_palIdx + 1) & 3;
            build_palette(g_palIdx);
            SetWindowText(g_hBtnPal, g_palNames[g_palIdx]);
            break;
        case ID_BURST:
            inject_burst();
            break;
        case ID_WIND:
            g_windOn = !g_windOn;
            SetWindowText(g_hBtnWind, g_windOn ? "Wind:ON" : "Wind:OFF");
            break;
        case ID_RESET:
            reset_fluid();
            init_cloth();
            inject_burst();
            break;
        case ID_PAUSE:
            g_playing = !g_playing;
            SetWindowText(g_hBtnPause, g_playing ? "Pause" : "Run");
            break;
        }
        render_frame();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
        SetCapture(hWnd);
        mx = LOWORD(lParam);
        my = HIWORD(lParam);
        g_mouseDown = 1;
        g_prevMX = mx; g_prevMY = my;
        g_mouseX = mx; g_mouseY = my;
        handle_mouse_input(mx, my, 1);
        return 0;

    case WM_MOUSEMOVE:
        if (g_mouseDown) {
            mx = LOWORD(lParam);
            my = HIWORD(lParam);
            handle_mouse_input(mx, my, 0);
            g_prevMX = mx; g_prevMY = my;
            g_mouseX = mx; g_mouseY = my;
        }
        return 0;

    case WM_LBUTTONUP:
        if (g_mouseDown) {
            g_mouseDown = 0;
            g_grabNode = -1;
            ReleaseCapture();
        }
        return 0;

    case WM_RBUTTONDOWN:
        tear_cloth_at(LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER && g_playing) {
            g_tick++;
            if (g_mode == MODE_FLUID || g_mode == MODE_BOTH) step_fluid();
            if (g_mode == MODE_CLOTH || g_mode == MODE_BOTH) step_cloth();
            render_frame();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_window(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER);
        if (g_hFluid) { GlobalUnlock(g_hFluid); GlobalFree(g_hFluid); }
        if (g_hFb)    { GlobalUnlock(g_hFb);    GlobalFree(g_hFb); }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;

    (void)lpCmdLine;
    g_hInst = hInst;
    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInst;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = "FLUID92Class";
        if (!RegisterClass(&wc)) return FALSE;
    }

    hWnd = CreateWindow("FLUID92Class", "FLUID92 - 2D Smoke Fluid & Verlet Cloth Sandbox",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 640, 436,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return FALSE;
    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
