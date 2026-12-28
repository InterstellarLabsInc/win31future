#include <windows.h>
#include <string.h>
#define GL92_BUILD_DLL
#include "gl92.h"

/*
 * GL92.DLL - Software OpenGL 1.0-Subset Renderer for Windows 3.1
 *
 * Pure ANSI C89 / MSC 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - 256-color bottom-up DIB (up to 320x200 = 64,000 bytes, single segment)
 *   - Split far 16-bit Z-buffer (two GlobalAlloc blocks, each <= 64,000 bytes)
 *   - 6x6x6 RGB cube palette + 40 grayscale shades + 4x4 Bayer dithering
 *   - 16.16 fixed-point 4x4 modelview matrix (safe 32-bit multiply, no 64-bit)
 *   - Gouraud-shaded Z-buffered triangle, quad, line, and point rasterizer
 */

#define GL92_MAX_W   320
#define GL92_MAX_H   200
#define GL92_HALF_H  100
#define GL92_DEF_W   240
#define GL92_DEF_H   180

#define FX_ONE       65536L
#define FX_HALF      32768L

typedef struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[256];
} GL92_DIB;

typedef struct {
    int  sx;
    int  sy;
    WORD sz;
    int  r;   /* 0..255 */
    int  g;   /* 0..255 */
    int  b;   /* 0..255 */
    int  valid;
} GL92_VTX;

static HINSTANCE g_hInst = NULL;
static HGLOBAL   g_hColor = NULL;
static HGLOBAL   g_hZLo = NULL;
static HGLOBAL   g_hZHi = NULL;
static BYTE FAR *g_color = NULL;
static WORD FAR *g_zLo = NULL;
static WORD FAR *g_zHi = NULL;
static int       g_ready = 0;

static int       g_w = GL92_DEF_W;
static int       g_h = GL92_DEF_H;
static GL92_DIB  g_bmi;

static int       g_clear_r = 12;
static int       g_clear_g = 16;
static int       g_clear_b = 28;
static BYTE      g_clear_idx = 0;

static int       g_cur_r = 255;
static int       g_cur_g = 255;
static int       g_cur_b = 255;

static int       g_mode = -1;
static int       g_vcount = 0;
static GL92_VTX  g_vbuf[4];

static int       g_stat_tris = 0;
static int       g_stat_pixels = 0;

/* 16.16 fixed-point 4x4 row-major modelview matrix */
static long      g_mat[4][4];

/* Quarter-wave sine table scaled to 65536 (91 entries: 0..90 degrees) */
static WORD g_sin_tab[91] = {
        0,  1144,  2287,  3430,  4572,  5712,  6850,  7987,  9121, 10252,
    11380, 12505, 13626, 14742, 15855, 16962, 18064, 19161, 20252, 21336,
    22415, 23486, 24550, 25607, 26656, 27697, 28729, 29753, 30767, 31772,
    32768, 33754, 34729, 35693, 36647, 37590, 38521, 39441, 40348, 41243,
    42126, 42995, 43852, 44695, 45525, 46341, 47143, 47930, 48703, 49461,
    50203, 50931, 51643, 52339, 53020, 53684, 54332, 54963, 55578, 56175,
    56756, 57319, 57865, 58393, 58903, 59396, 59870, 60326, 60764, 61183,
    61584, 61966, 62328, 62672, 62997, 63303, 63589, 63856, 64104, 64332,
    64540, 64729, 64898, 65048, 65177, 65287, 65376, 65446, 65496, 65526,
    65535
};

static BYTE g_bayer[4][4] = {
    {  0,  8,  2, 10 },
    { 12,  4, 14,  6 },
    {  3, 11,  1,  9 },
    { 15,  7, 13,  5 }
};

/* Overflow-safe 32-bit 16.16 fixed-point multiply (zero 64-bit ints) */
static long fx_mul(long a, long b)
{
    int neg;
    DWORD ua, ub, ah, al, bh, bl, mid, res;

    neg = 0;
    if (a < 0) { ua = (DWORD)(-a); neg = !neg; } else { ua = (DWORD)a; }
    if (b < 0) { ub = (DWORD)(-b); neg = !neg; } else { ub = (DWORD)b; }

    ah = ua >> 16;
    al = ua & 0xFFFFUL;
    bh = ub >> 16;
    bl = ub & 0xFFFFUL;

    mid = ah * bl + al * bh;
    res = ((ah * bh) << 16) + mid + ((al * bl) >> 16);
    return neg ? -(long)res : (long)res;
}

static long fx_isqrt(DWORD v)
{
    DWORD op, res, one;
    op = v;
    res = 0;
    one = 1UL << 30;
    while (one > op) one >>= 2;
    while (one != 0) {
        if (op >= res + one) {
            op -= res + one;
            res = (res >> 1) + one;
        } else {
            res >>= 1;
        }
        one >>= 2;
    }
    return (long)res;
}

static long fx_sin(int deg)
{
    while (deg < 0) deg += 360;
    while (deg >= 360) deg -= 360;
    if (deg <= 90) return (long)g_sin_tab[deg];
    if (deg <= 180) return (long)g_sin_tab[180 - deg];
    if (deg <= 270) return -(long)g_sin_tab[deg - 180];
    return -(long)g_sin_tab[360 - deg];
}

static long fx_cos(int deg)
{
    return fx_sin(deg + 90);
}

static BYTE rgb_to_dither_idx(int r, int g, int b, int x, int y)
{
    int d, ri, gi, bi;
    d = (int)g_bayer[y & 3][x & 3] - 7;
    /* Map 0..255 into 0..5 across 6x6x6 cube with Bayer dither */
    ri = (r * 5 + d * 14 + 127) / 255;
    gi = (g * 5 + d * 14 + 127) / 255;
    bi = (b * 5 + d * 14 + 127) / 255;
    if (ri < 0) ri = 0; else if (ri > 5) ri = 5;
    if (gi < 0) gi = 0; else if (gi > 5) gi = 5;
    if (bi < 0) bi = 0; else if (bi > 5) bi = 5;
    return (BYTE)(ri * 36 + gi * 6 + bi);
}

static void init_palette(void)
{
    int r, g, b, i;

    memset(&g_bmi, 0, sizeof(g_bmi));
    g_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    g_bmi.bmiHeader.biWidth = g_w;
    g_bmi.bmiHeader.biHeight = g_h;
    g_bmi.bmiHeader.biPlanes = 1;
    g_bmi.bmiHeader.biBitCount = 8;
    g_bmi.bmiHeader.biCompression = BI_RGB;
    g_bmi.bmiHeader.biClrUsed = 256;
    g_bmi.bmiHeader.biClrImportant = 256;

    /* 0..215: 6x6x6 uniform RGB cube */
    for (r = 0; r < 6; r++) {
        for (g = 0; g < 6; g++) {
            for (b = 0; b < 6; b++) {
                i = r * 36 + g * 6 + b;
                g_bmi.bmiColors[i].rgbRed = (BYTE)(r * 51);
                g_bmi.bmiColors[i].rgbGreen = (BYTE)(g * 51);
                g_bmi.bmiColors[i].rgbBlue = (BYTE)(b * 51);
                g_bmi.bmiColors[i].rgbReserved = 0;
            }
        }
    }
    /* 216..255: 40 smooth grayscale steps */
    for (i = 0; i < 40; i++) {
        r = (i * 255) / 39;
        g_bmi.bmiColors[216 + i].rgbRed = (BYTE)r;
        g_bmi.bmiColors[216 + i].rgbGreen = (BYTE)r;
        g_bmi.bmiColors[216 + i].rgbBlue = (BYTE)r;
        g_bmi.bmiColors[216 + i].rgbReserved = 0;
    }
    g_clear_idx = rgb_to_dither_idx(g_clear_r, g_clear_g, g_clear_b, 0, 0);
}

static void mat_identity(long m[4][4])
{
    int i, j;
    for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
            m[i][j] = (i == j) ? FX_ONE : 0L;
        }
    }
}

static void mat_mul_into_cur(long b[4][4])
{
    long out[4][4];
    int i, j, k;
    for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
            long sum;
            sum = 0;
            for (k = 0; k < 4; k++) {
                sum += fx_mul(g_mat[i][k], b[k][j]);
            }
            out[i][j] = sum;
        }
    }
    for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
            g_mat[i][j] = out[i][j];
        }
    }
}

static int ensure_buffers(void)
{
    if (g_ready) return 1;
    g_hColor = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                           (DWORD)GL92_MAX_W * GL92_MAX_H);
    g_hZLo = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                         (DWORD)GL92_MAX_W * GL92_HALF_H * sizeof(WORD));
    g_hZHi = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                         (DWORD)GL92_MAX_W * GL92_HALF_H * sizeof(WORD));
    if (!g_hColor || !g_hZLo || !g_hZHi) {
        if (g_hColor) { GlobalFree(g_hColor); g_hColor = NULL; }
        if (g_hZLo) { GlobalFree(g_hZLo); g_hZLo = NULL; }
        if (g_hZHi) { GlobalFree(g_hZHi); g_hZHi = NULL; }
        return 0;
    }
    g_color = (BYTE FAR *)GlobalLock(g_hColor);
    g_zLo = (WORD FAR *)GlobalLock(g_hZLo);
    g_zHi = (WORD FAR *)GlobalLock(g_hZHi);
    init_palette();
    mat_identity(g_mat);
    g_ready = 1;
    return 1;
}

static void free_buffers(void)
{
    if (g_color) { GlobalUnlock(g_hColor); g_color = NULL; }
    if (g_zLo) { GlobalUnlock(g_hZLo); g_zLo = NULL; }
    if (g_zHi) { GlobalUnlock(g_hZHi); g_zHi = NULL; }
    if (g_hColor) { GlobalFree(g_hColor); g_hColor = NULL; }
    if (g_hZLo) { GlobalFree(g_hZLo); g_hZLo = NULL; }
    if (g_hZHi) { GlobalFree(g_hZHi); g_hZHi = NULL; }
    g_ready = 0;
}

static WORD z_read(int x, int y)
{
    if (y < GL92_HALF_H) return g_zLo[(DWORD)y * g_w + x];
    return g_zHi[(DWORD)(y - GL92_HALF_H) * g_w + x];
}

static void z_write(int x, int y, WORD z)
{
    if (y < GL92_HALF_H) g_zLo[(DWORD)y * g_w + x] = z;
    else g_zHi[(DWORD)(y - GL92_HALF_H) * g_w + x] = z;
}

static void plot_z(int x, int y, WORD z, int r, int g, int b)
{
    if (x < 0 || x >= g_w || y < 0 || y >= g_h) return;
    if (z < z_read(x, y)) {
        z_write(x, y, z);
        g_color[(DWORD)y * g_w + x] = rgb_to_dither_idx(r, g, b, x, y);
        g_stat_pixels++;
    }
}

static long edge_fn(int ax, int ay, int bx, int by, int px, int py)
{
    return (long)(px - ax) * (long)(by - ay) - (long)(py - ay) * (long)(bx - ax);
}

static void raster_tri(GL92_VTX *v0, GL92_VTX *v1, GL92_VTX *v2)
{
    long area, w0, w1, w2;
    int sign, minx, maxx, miny, maxy, x, y;
    int r, g, b;
    WORD z;

    if (!v0->valid || !v1->valid || !v2->valid) return;
    area = edge_fn(v0->sx, v0->sy, v1->sx, v1->sy, v2->sx, v2->sy);
    if (area == 0) return;
    sign = (area > 0) ? 1 : -1;
    if (area < 0) area = -area;

    minx = v0->sx;
    if (v1->sx < minx) minx = v1->sx;
    if (v2->sx < minx) minx = v2->sx;
    maxx = v0->sx;
    if (v1->sx > maxx) maxx = v1->sx;
    if (v2->sx > maxx) maxx = v2->sx;

    miny = v0->sy;
    if (v1->sy < miny) miny = v1->sy;
    if (v2->sy < miny) miny = v2->sy;
    maxy = v0->sy;
    if (v1->sy > maxy) maxy = v1->sy;
    if (v2->sy > maxy) maxy = v2->sy;

    if (minx < 0) minx = 0;
    if (maxx >= g_w) maxx = g_w - 1;
    if (miny < 0) miny = 0;
    if (maxy >= g_h) maxy = g_h - 1;
    if (minx > maxx || miny > maxy) return;

    g_stat_tris++;

    for (y = miny; y <= maxy; y++) {
        for (x = minx; x <= maxx; x++) {
            w0 = edge_fn(v1->sx, v1->sy, v2->sx, v2->sy, x, y) * sign;
            if (w0 < 0) continue;
            w1 = edge_fn(v2->sx, v2->sy, v0->sx, v0->sy, x, y) * sign;
            if (w1 < 0) continue;
            w2 = edge_fn(v0->sx, v0->sy, v1->sx, v1->sy, x, y) * sign;
            if (w2 < 0) continue;

            z = (WORD)((w0 * (long)v0->sz + w1 * (long)v1->sz + w2 * (long)v2->sz) / area);
            if (z < z_read(x, y)) {
                z_write(x, y, z);
                r = (int)((w0 * (long)v0->r + w1 * (long)v1->r + w2 * (long)v2->r) / area);
                g = (int)((w0 * (long)v0->g + w1 * (long)v1->g + w2 * (long)v2->g) / area);
                b = (int)((w0 * (long)v0->b + w1 * (long)v1->b + w2 * (long)v2->b) / area);
                g_color[(DWORD)y * g_w + x] = rgb_to_dither_idx(r, g, b, x, y);
                g_stat_pixels++;
            }
        }
    }
}

static void raster_line(GL92_VTX *a, GL92_VTX *b)
{
    int dx, dy, steps, i, x, y, r, g, bl;
    WORD z;
    if (!a->valid || !b->valid) return;
    dx = b->sx - a->sx;
    dy = b->sy - a->sy;
    steps = (dx < 0 ? -dx : dx);
    if ((dy < 0 ? -dy : dy) > steps) steps = (dy < 0 ? -dy : dy);
    if (steps == 0) {
        plot_z(a->sx, a->sy, a->sz, a->r, a->g, a->b);
        return;
    }
    for (i = 0; i <= steps; i++) {
        x = a->sx + (int)(((long)dx * i) / steps);
        y = a->sy + (int)(((long)dy * i) / steps);
        z = (WORD)(a->sz + (((long)b->sz - (long)a->sz) * i) / steps);
        r = a->r + (int)(((long)(b->r - a->r) * i) / steps);
        g = a->g + (int)(((long)(b->g - a->g) * i) / steps);
        bl = a->b + (int)(((long)(b->b - a->b) * i) / steps);
        plot_z(x, y, z, r, g, bl);
    }
}

/* Pure-integer IEEE-754 binary32 -> 16.16 fixed point (zero WIN87EM dep!) */
static long f2fx(DWORD bits)
{
    DWORD mant;
    int sign, exp, shift;
    if ((bits & 0x7FFFFFFFUL) == 0UL) return 0L;
    sign = (bits & 0x80000000UL) ? 1 : 0;
    exp = (int)((bits >> 23) & 0xFFUL) - 127;
    mant = (bits & 0x007FFFFFUL) | 0x00800000UL;
    shift = exp - 7;
    if (shift >= 8) return sign ? -0x7FFF0000L : 0x7FFF0000L;
    if (shift < -24) return 0L;
    if (shift >= 0) mant <<= shift;
    else mant >>= (-shift);
    return sign ? -(long)mant : (long)mant;
}

static int clamp255_fx(long fx)
{
    int v;
    if (fx <= 0L) return 0;
    if (fx >= FX_ONE) return 255;
    v = (int)((fx * 255L + 32768L) >> 16);
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return v;
}

void FAR PASCAL _export gl92SetSize(int width, int height)
{
    if (width < 32) width = 32;
    if (width > GL92_MAX_W) width = GL92_MAX_W;
    if (height < 32) height = 32;
    if (height > GL92_MAX_H) height = GL92_MAX_H;
    g_w = width;
    g_h = height;
    if (ensure_buffers()) {
        g_bmi.bmiHeader.biWidth = g_w;
        g_bmi.bmiHeader.biHeight = g_h;
    }
}

void GL92_API gl92ClearColor(GL92_F r, GL92_F g, GL92_F b)
{
    g_clear_r = clamp255_fx(f2fx(r));
    g_clear_g = clamp255_fx(f2fx(g));
    g_clear_b = clamp255_fx(f2fx(b));
    if (ensure_buffers()) {
        g_clear_idx = rgb_to_dither_idx(g_clear_r, g_clear_g, g_clear_b, 0, 0);
    }
}

void FAR PASCAL _export gl92Clear(int mask)
{
    int x, y;
    DWORD row;
    if (!ensure_buffers()) return;

    if (mask & GL92_COLOR_BUFFER_BIT) {
        for (y = 0; y < g_h; y++) {
            row = (DWORD)y * g_w;
            for (x = 0; x < g_w; x++) {
                g_color[row + x] = rgb_to_dither_idx(g_clear_r, g_clear_g, g_clear_b, x, y);
            }
        }
    }
    if (mask & GL92_DEPTH_BUFFER_BIT) {
        for (y = 0; y < g_h; y++) {
            if (y < GL92_HALF_H) {
                row = (DWORD)y * g_w;
                for (x = 0; x < g_w; x++) g_zLo[row + x] = 0xFFFF;
            } else {
                row = (DWORD)(y - GL92_HALF_H) * g_w;
                for (x = 0; x < g_w; x++) g_zHi[row + x] = 0xFFFF;
            }
        }
    }
    g_stat_tris = 0;
    g_stat_pixels = 0;
}

void FAR PASCAL _export gl92LoadIdentity(void)
{
    if (!ensure_buffers()) return;
    mat_identity(g_mat);
}

void GL92_API gl92Translatef(GL92_F x, GL92_F y, GL92_F z)
{
    long t[4][4];
    if (!ensure_buffers()) return;
    mat_identity(t);
    t[0][3] = f2fx(x);
    t[1][3] = f2fx(y);
    t[2][3] = f2fx(z);
    mat_mul_into_cur(t);
}

void GL92_API gl92Scalef(GL92_F x, GL92_F y, GL92_F z)
{
    long s[4][4];
    if (!ensure_buffers()) return;
    mat_identity(s);
    s[0][0] = f2fx(x);
    s[1][1] = f2fx(y);
    s[2][2] = f2fx(z);
    mat_mul_into_cur(s);
}

void GL92_API gl92Rotatef(GL92_F angle, GL92_F x, GL92_F y, GL92_F z)
{
    long ax, ay, az, len, s, c, omc;
    long r[4][4];
    DWORD len2;
    int deg;

    if (!ensure_buffers()) return;
    ax = f2fx(x) >> 8;
    ay = f2fx(y) >> 8;
    az = f2fx(z) >> 8;
    len2 = (DWORD)(ax * ax + ay * ay + az * az);
    len = fx_isqrt(len2);
    if (len == 0) return;
    ax = (ax * FX_ONE) / len;
    ay = (ay * FX_ONE) / len;
    az = (az * FX_ONE) / len;

    deg = (int)(f2fx(angle) >> 16);
    s = fx_sin(deg);
    c = fx_cos(deg);
    omc = FX_ONE - c;

    mat_identity(r);
    r[0][0] = fx_mul(fx_mul(ax, ax), omc) + c;
    r[0][1] = fx_mul(fx_mul(ax, ay), omc) - fx_mul(az, s);
    r[0][2] = fx_mul(fx_mul(ax, az), omc) + fx_mul(ay, s);
    r[1][0] = fx_mul(fx_mul(ay, ax), omc) + fx_mul(az, s);
    r[1][1] = fx_mul(fx_mul(ay, ay), omc) + c;
    r[1][2] = fx_mul(fx_mul(ay, az), omc) - fx_mul(ax, s);
    r[2][0] = fx_mul(fx_mul(az, ax), omc) - fx_mul(ay, s);
    r[2][1] = fx_mul(fx_mul(az, ay), omc) + fx_mul(ax, s);
    r[2][2] = fx_mul(fx_mul(az, az), omc) + c;
    mat_mul_into_cur(r);
}

void GL92_API gl92Color3f(GL92_F r, GL92_F g, GL92_F b)
{
    g_cur_r = clamp255_fx(f2fx(r));
    g_cur_g = clamp255_fx(f2fx(g));
    g_cur_b = clamp255_fx(f2fx(b));
}

void FAR PASCAL _export gl92Begin(int mode)
{
    if (!ensure_buffers()) return;
    g_mode = mode;
    g_vcount = 0;
}

void FAR PASCAL _export gl92End(void)
{
    g_mode = -1;
    g_vcount = 0;
}

void FAR PASCAL _export gl92Vertex3f(GL92_F x, GL92_F y, GL92_F z)
{
    long vx, vy, vz, tx, ty, tz, zpos, focal, sx, sy, zd;
    GL92_VTX *v;

    if (!g_ready || g_mode < 0) return;

    vx = f2fx(x);
    vy = f2fx(y);
    vz = f2fx(z);

    tx = fx_mul(g_mat[0][0], vx) + fx_mul(g_mat[0][1], vy) + fx_mul(g_mat[0][2], vz) + g_mat[0][3];
    ty = fx_mul(g_mat[1][0], vx) + fx_mul(g_mat[1][1], vy) + fx_mul(g_mat[1][2], vz) + g_mat[1][3];
    tz = fx_mul(g_mat[2][0], vx) + fx_mul(g_mat[2][1], vy) + fx_mul(g_mat[2][2], vz) + g_mat[2][3];

    /* Camera looks down -Z (OpenGL convention); default pull-back if near 0 */
    zpos = -tz;
    if (zpos < 6553L) {
        g_vbuf[g_vcount].valid = 0;
    } else {
        focal = (long)g_h * 58000L;
        sx = (long)(g_w / 2) + (fx_mul(tx, focal) / zpos);
        sy = (long)(g_h / 2) + (fx_mul(ty, focal) / zpos);
        zd = (zpos >> 8);
        if (zd < 1) zd = 1;
        if (zd > 65534L) zd = 65534L;
        v = &g_vbuf[g_vcount];
        v->sx = (int)sx;
        v->sy = (int)sy;
        v->sz = (WORD)zd;
        v->r = g_cur_r;
        v->g = g_cur_g;
        v->b = g_cur_b;
        v->valid = 1;
    }

    g_vcount++;
    if (g_mode == GL92_POINTS) {
        if (g_vbuf[0].valid) {
            plot_z(g_vbuf[0].sx, g_vbuf[0].sy, g_vbuf[0].sz,
                   g_vbuf[0].r, g_vbuf[0].g, g_vbuf[0].b);
        }
        g_vcount = 0;
    } else if (g_mode == GL92_LINES && g_vcount == 2) {
        raster_line(&g_vbuf[0], &g_vbuf[1]);
        g_vcount = 0;
    } else if (g_mode == GL92_TRIANGLES && g_vcount == 3) {
        raster_tri(&g_vbuf[0], &g_vbuf[1], &g_vbuf[2]);
        g_vcount = 0;
    } else if (g_mode == GL92_QUADS && g_vcount == 4) {
        raster_tri(&g_vbuf[0], &g_vbuf[1], &g_vbuf[2]);
        raster_tri(&g_vbuf[0], &g_vbuf[2], &g_vbuf[3]);
        g_vcount = 0;
    }
}

void FAR PASCAL _export gl92Flush(HDC hdc, int dst_x, int dst_y, int dst_w, int dst_h)
{
    if (!ensure_buffers() || !hdc) return;
    if (dst_w <= 0) dst_w = g_w;
    if (dst_h <= 0) dst_h = g_h;
    StretchDIBits(hdc, dst_x, dst_y, dst_w, dst_h,
                  0, 0, g_w, g_h,
                  g_color, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
}

int FAR PASCAL _export gl92GetStats(int which)
{
    if (which == GL92_STAT_WIDTH) return g_w;
    if (which == GL92_STAT_HEIGHT) return g_h;
    if (which == GL92_STAT_TRIS) return g_stat_tris;
    if (which == GL92_STAT_PIXELS) return g_stat_pixels;
    return 0;
}

int FAR PASCAL LibMain(HINSTANCE hInstance, WORD wDataSeg,
                       WORD cbHeapSize, LPSTR lpszCmdLine)
{
    (void)wDataSeg;
    (void)lpszCmdLine;
    g_hInst = hInstance;
    if (cbHeapSize > 0) {
        UnlockData(0);
    }
    init_palette();
    mat_identity(g_mat);
    return 1;
}

int FAR PASCAL _export WEP(int bSystemExit)
{
    (void)bSystemExit;
    free_buffers();
    return 1;
}
