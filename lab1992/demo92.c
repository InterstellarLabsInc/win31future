#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>

/*
 * DEMO92.EXE - Sub-64 KB Demoscene Mega-Demo with Live OPL3 Beat Sync
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Combines 4 classic 256-color real-time effects:
 *   1. Tunnel Zoomer (precomputed polar LUT + XOR/checker warp)
 *   2. Metaballs (5 orbiting chrome-neon iso-spheres)
 *   3. Chrome Bump-Mapped Sphere (specular env-map reflection + ripples)
 *   4. Voxel Flythrough (Comanche heightfield canyon with depth fog)
 * Plus a sine-wave scroller credits ribbon synced to a live Yamaha OPL3
 * (0x388/0x389) 4-channel beat clock!
 */

#define ID_AUTO     201
#define ID_S0       202
#define ID_S1       203
#define ID_S2       204
#define ID_S3       205
#define ID_SOUND    206
#define ID_TIMER    1

#define OPL_BASE    0x388
#define VIEW_W      160
#define VIEW_H      100
#define TSIZE       64
#define TMASK       63

typedef struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[256];
} BMI256;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hBtnAuto;
static HWND      g_hBtnSnd;

static HGLOBAL   g_hFb = NULL;
static BYTE far *g_fb  = NULL;

static HGLOBAL   g_hLut = NULL;
static BYTE far *g_lutAng  = NULL;
static BYTE far *g_lutDist = NULL;
static BYTE far *g_hmap    = NULL;
static BYTE      g_ybuf[VIEW_W];

static BMI256    g_bmi;

static int g_scene    = 0;
static int g_auto     = 1;
static int g_soundOn  = 1;
static int g_tick     = 0;
static int g_step     = 0;
static int g_beat     = 0;   /* 0..15 pulse decay */
static int g_bar      = 0;
static int g_scrollX  = 0;
static int g_vu[4]    = { 0, 0, 0, 0 };

static const char *g_sceneNames[4] = {
    "TUNNEL ZOOMER", "METABALLS 256", "CHROME BUMP", "VOXEL CANYON"
};

static const char *g_scrollText =
    "   *** DEMO92 // WIN31 FUTURE EDITION ***   SUB-64KB MEGA-DEMO   "
    "TUNNEL + METABALLS + CHROME BUMP + VOXEL FLYTHROUGH   "
    "SYNCED TO LIVE YAMAHA OPL3 0x388/0x389 BEAT CLOCK   "
    "GREETINGS TO ALL 1992 CODERS & RETRO HACKERS!      ";

/* Minimal 5x5 bitmap font for sine scroller (A-Z, 0-9, punctuation) */
static const unsigned char g_font5[36][5] = {
    { 0x0E,0x11,0x1F,0x11,0x11 }, /* A */
    { 0x1E,0x11,0x1E,0x11,0x1E }, /* B */
    { 0x0F,0x10,0x10,0x10,0x0F }, /* C */
    { 0x1E,0x11,0x11,0x11,0x1E }, /* D */
    { 0x1F,0x10,0x1E,0x10,0x1F }, /* E */
    { 0x1F,0x10,0x1E,0x10,0x10 }, /* F */
    { 0x0F,0x10,0x13,0x11,0x0F }, /* G */
    { 0x11,0x11,0x1F,0x11,0x11 }, /* H */
    { 0x1F,0x04,0x04,0x04,0x1F }, /* I */
    { 0x01,0x01,0x01,0x11,0x0E }, /* J */
    { 0x11,0x12,0x1C,0x12,0x11 }, /* K */
    { 0x10,0x10,0x10,0x10,0x1F }, /* L */
    { 0x11,0x1B,0x15,0x11,0x11 }, /* M */
    { 0x11,0x19,0x15,0x13,0x11 }, /* N */
    { 0x0E,0x11,0x11,0x11,0x0E }, /* O */
    { 0x1E,0x11,0x1E,0x10,0x10 }, /* P */
    { 0x0E,0x11,0x15,0x12,0x0D }, /* Q */
    { 0x1E,0x11,0x1E,0x12,0x11 }, /* R */
    { 0x0F,0x10,0x0E,0x01,0x1E }, /* S */
    { 0x1F,0x04,0x04,0x04,0x04 }, /* T */
    { 0x11,0x11,0x11,0x11,0x0E }, /* U */
    { 0x11,0x11,0x11,0x0A,0x04 }, /* V */
    { 0x11,0x11,0x15,0x1B,0x11 }, /* W */
    { 0x11,0x0A,0x04,0x0A,0x11 }, /* X */
    { 0x11,0x0A,0x04,0x04,0x04 }, /* Y */
    { 0x1F,0x02,0x04,0x08,0x1F }, /* Z */
    { 0x0E,0x13,0x15,0x19,0x0E }, /* 0 */
    { 0x04,0x0C,0x04,0x04,0x0E }, /* 1 */
    { 0x1E,0x01,0x0E,0x10,0x1F }, /* 2 */
    { 0x1E,0x01,0x0E,0x01,0x1E }, /* 3 */
    { 0x12,0x12,0x1F,0x02,0x02 }, /* 4 */
    { 0x1F,0x10,0x1E,0x01,0x1E }, /* 5 */
    { 0x0F,0x10,0x1E,0x11,0x0E }, /* 6 */
    { 0x1F,0x01,0x02,0x04,0x08 }, /* 7 */
    { 0x0E,0x11,0x0E,0x11,0x0E }, /* 8 */
    { 0x0E,0x11,0x0F,0x01,0x1E }  /* 9 */
};

/* OPL3 registers for 4 channels */
static const unsigned char g_opl_mod[4] = { 0, 1, 2, 8 };
static const unsigned char g_opl_car[4] = { 3, 4, 5, 11 };
static const unsigned int  g_fnum[12]   = {
    344, 365, 387, 410, 435, 461, 488, 517, 547, 580, 615, 651
};

/* 16-step demoscene bass, arp, kick patterns (MIDI note, 0=rest) */
static const unsigned char g_bass[16] = {
    45,0,45,0, 45,0,48,0, 43,0,43,0, 41,0,43,0
};
static const unsigned char g_arp[16] = {
    69,72,76,72, 69,72,76,79, 67,71,74,71, 65,69,72,76
};
static const unsigned char g_lead[16] = {
    76,0,0,74, 72,0,69,0, 74,0,0,72, 71,0,72,0
};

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

static int cos256(int a) { return sin256(a + 64); }

static unsigned int isqrt_u(unsigned long v)
{
    unsigned long bit, res;
    res = 0UL;
    bit = 1UL << 30;
    while (bit > v) bit >>= 2;
    while (bit != 0UL) {
        if (v >= res + bit) { v -= res + bit; res = (res >> 1) + bit; }
        else res >>= 1;
        bit >>= 2;
    }
    return (unsigned int)res;
}

static int iatan2_256(int y, int x)
{
    int ax, ay, r;
    ax = (x < 0) ? -x : x;
    ay = (y < 0) ? -y : y;
    if (ax == 0 && ay == 0) return 0;
    if (ax >= ay) r = (ay * 32) / ax;
    else r = 64 - (ax * 32) / ay;
    if (x < 0 && y >= 0) r = 128 - r;
    else if (x < 0 && y < 0) r = 128 + r;
    else if (x >= 0 && y < 0) r = 256 - r;
    return r & 255;
}

/* ---- Yamaha OPL3 Sound Engine ---- */

static void opl_write(unsigned char reg, unsigned char val)
{
    int i;
    outp(OPL_BASE, reg);
    for (i = 0; i < 6; i++) inp(OPL_BASE);
    outp(OPL_BASE + 1, val);
    for (i = 0; i < 12; i++) inp(OPL_BASE);
}

static void opl_load_patch(int ch, unsigned char m40, unsigned char m60,
                           unsigned char m80, unsigned char c40,
                           unsigned char c60, unsigned char c80, unsigned char fb)
{
    opl_write((unsigned char)(0x20 + g_opl_mod[ch]), 0x21);
    opl_write((unsigned char)(0x40 + g_opl_mod[ch]), m40);
    opl_write((unsigned char)(0x60 + g_opl_mod[ch]), m60);
    opl_write((unsigned char)(0x80 + g_opl_mod[ch]), m80);
    opl_write((unsigned char)(0xE0 + g_opl_mod[ch]), 0x00);
    opl_write((unsigned char)(0x20 + g_opl_car[ch]), 0x21);
    opl_write((unsigned char)(0x40 + g_opl_car[ch]), c40);
    opl_write((unsigned char)(0x60 + g_opl_car[ch]), c60);
    opl_write((unsigned char)(0x80 + g_opl_car[ch]), c80);
    opl_write((unsigned char)(0xE0 + g_opl_car[ch]), 0x01);
    opl_write((unsigned char)(0xC0 + ch), fb);
}

static void opl_init(void)
{
    int i;
    for (i = 0; i < 256; i++) opl_write((unsigned char)i, 0);
    opl_write(0x01, 0x20); /* Enable waveform select */
    /* ch0: acid bass */
    opl_load_patch(0, 0x10, 0xF3, 0x66, 0x04, 0xF4, 0x77, 0x0A);
    /* ch1: bright synth arp */
    opl_load_patch(1, 0x1C, 0xE4, 0x65, 0x08, 0xF4, 0x75, 0x04);
    /* ch2: cyber lead */
    opl_load_patch(2, 0x14, 0xB2, 0x55, 0x02, 0xC3, 0x56, 0x08);
    /* ch3: FM kick / perc */
    opl_load_patch(3, 0x00, 0xFA, 0xFA, 0x00, 0xFB, 0xFA, 0x0E);
}

static void opl_note_on(int ch, int midi)
{
    int block, semi;
    unsigned int f;
    if (!g_soundOn || midi <= 0) return;
    opl_write((unsigned char)(0xB0 + ch), 0x00);
    block = (midi / 12) - 1;
    semi  = midi % 12;
    if (block < 0) block = 0;
    if (block > 7) block = 7;
    f = g_fnum[semi];
    opl_write((unsigned char)(0xA0 + ch), (unsigned char)(f & 0xFF));
    opl_write((unsigned char)(0xB0 + ch), (unsigned char)(0x20 | (block << 2) | ((f >> 8) & 3)));
}

static void opl_mute(void)
{
    int ch;
    for (ch = 0; ch < 4; ch++) opl_write((unsigned char)(0xB0 + ch), 0x00);
}

static void tick_music(void)
{
    int s, ch;
    for (ch = 0; ch < 4; ch++) {
        if (g_vu[ch] > 0) g_vu[ch] -= 2;
        if (g_vu[ch] < 0) g_vu[ch] = 0;
    }
    if (g_beat > 0) g_beat--;

    if ((g_tick % 3) != 0) return;
    s = g_step & 15;

    if (s == 0) g_bar++;
    if ((s & 3) == 0) {
        g_beat = 14;
        if (g_soundOn) opl_note_on(3, 36);
        g_vu[3] = 16;
    }
    if (g_bass[s]) { opl_note_on(0, g_bass[s]); g_vu[0] = 14; }
    if (g_arp[s])  { opl_note_on(1, g_arp[s]);  g_vu[1] = 12; }
    if (g_lead[s]) { opl_note_on(2, g_lead[s]); g_vu[2] = 15; }

    g_step++;
    if (g_auto && (g_step % 32) == 0) {
        g_scene = (g_scene + 1) & 3;
    }
}

/* ---- Palettes & LUTs ---- */

static void set_scene_palette(int s)
{
    int i, r, g, b;
    for (i = 0; i < 256; i++) {
        if (s == 0) {
            /* Neon cyan / purple / magenta tunnel */
            r = 128 + sin256(i + 40);
            g = (i < 128) ? i : (255 - i);
            b = 128 + cos256(i);
        } else if (s == 1) {
            /* Iridescent liquid metaball chrome */
            r = (i < 160) ? (i * 3) / 2 : 255;
            g = (i < 110) ? i / 2 : 55 + (i - 110) * 4 / 3;
            b = (i < 90) ? i * 2 : 180 + (i - 90) / 2;
        } else if (s == 2) {
            /* Specular sky-to-silver-to-gold chrome sphere */
            if (i < 128) {
                r = i / 2;
                g = i;
                b = 40 + (i * 3) / 2;
            } else {
                int k = i - 128;
                r = 64 + (k * 191) / 127;
                g = 128 + (k * 127) / 127;
                b = 232;
            }
        } else {
            /* Atmospheric alpine canyon + sky ramp */
            if (i < 48) { /* water/sand */
                r = i * 2; g = 40 + i * 2; b = 120 + i * 2;
            } else if (i < 128) { /* canyon emerald -> ochre */
                int k = i - 48;
                r = 30 + k * 2; g = 90 + k; b = 30 + k / 2;
            } else if (i < 192) { /* rock -> snow */
                int k = i - 128;
                r = 150 + k; g = 140 + k; b = 130 + k * 2;
            } else { /* sky haze */
                int k = i - 192;
                r = 80 + k * 2; g = 130 + k * 2; b = 220;
            }
        }
        if (i == 254) { r = 255; g = 255; b = 100; } /* scroller gold */
        if (i == 255) { r = 255; g = 255; b = 255; } /* peak white */
        if (r < 0) r = 0; if (r > 255) r = 255;
        if (g < 0) g = 0; if (g > 255) g = 255;
        if (b < 0) b = 0; if (b > 255) b = 255;
        g_bmi.bmiColors[i].rgbRed      = (BYTE)r;
        g_bmi.bmiColors[i].rgbGreen    = (BYTE)g;
        g_bmi.bmiColors[i].rgbBlue     = (BYTE)b;
        g_bmi.bmiColors[i].rgbReserved = 0;
    }
}

static void init_luts(void)
{
    int x, y, dx, dy, h;
    unsigned int dist;
    DWORD idx;
    if (!g_lutAng || !g_lutDist || !g_hmap) return;

    for (y = 0; y < VIEW_H; y++) {
        dy = y - (VIEW_H / 2);
        for (x = 0; x < VIEW_W; x++) {
            dx = x - (VIEW_W / 2);
            dist = isqrt_u((unsigned long)((long)dx * (long)dx + (long)dy * (long)dy));
            idx = (DWORD)y * (DWORD)VIEW_W + (DWORD)x;
            g_lutAng[idx] = (BYTE)iatan2_256(dy, dx);
            if (dist < 1) dist = 1;
            g_lutDist[idx] = (BYTE)((1800U / dist) & 255U);
        }
    }
    for (y = 0; y < TSIZE; y++) {
        for (x = 0; x < TSIZE; x++) {
            h = 84 + (sin256(x * 8) * 32 + cos256(y * 8) * 32 +
                      sin256((x + y) * 12) * 20) / 128;
            if (h < 10) h = 10;
            if (h > 220) h = 220;
            g_hmap[y * TSIZE + x] = (BYTE)h;
        }
    }
}

/* ---- 4 Classic Demoscene Effects ---- */

static void render_tunnel(void)
{
    int x, y, a, d, t, boost, c;
    DWORD rowOff, srcOff;
    t = g_tick;
    boost = g_beat >> 1;
    for (y = 0; y < VIEW_H; y++) {
        rowOff = (DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W;
        srcOff = (DWORD)y * (DWORD)VIEW_W;
        for (x = 0; x < VIEW_W; x++) {
            a = (int)g_lutAng[srcOff + x] + t * 2;
            d = (int)g_lutDist[srcOff + x] + t * 5 + boost;
            c = ((a ^ d) + ((a + d) >> 2)) & 255;
            if (d > 190) c = (c >> 1);
            g_fb[rowOff + x] = (BYTE)c;
        }
    }
}

static void render_metaballs(void)
{
    int bx[5], by[5], x, y, i, dx, dy;
    long sum, d2;
    DWORD rowOff;
    for (i = 0; i < 5; i++) {
        bx[i] = (VIEW_W / 2) + (sin256(g_tick * (3 + i) + i * 51) * 48) / 128;
        by[i] = (VIEW_H / 2) + (cos256(g_tick * (2 + i) + i * 37) * 30) / 128;
    }
    for (y = 0; y < VIEW_H; y++) {
        rowOff = (DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W;
        for (x = 0; x < VIEW_W; x++) {
            sum = 0;
            for (i = 0; i < 5; i++) {
                dx = x - bx[i];
                dy = y - by[i];
                d2 = (long)dx * (long)dx + (long)dy * (long)dy + 12L;
                sum += 3400L / d2;
            }
            sum += (long)(g_beat * 2);
            if (sum > 253L) sum = 253L;
            g_fb[rowOff + x] = (BYTE)sum;
        }
    }
}

static void render_chrome(void)
{
    int x, y, dx, dy, r2, nz, bx, by, lx, ly, spec, shade, env;
    DWORD rowOff;
    int rad2;
    rad2 = 1600 + g_beat * 24;
    lx = sin256(g_tick * 4) / 2;
    ly = cos256(g_tick * 3) / 2;
    for (y = 0; y < VIEW_H; y++) {
        dy = y - (VIEW_H / 2);
        rowOff = (DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W;
        for (x = 0; x < VIEW_W; x++) {
            dx = x - (VIEW_W / 2);
            r2 = dx * dx + dy * dy;
            if (r2 < rad2) {
                nz = (int)isqrt_u((unsigned long)(rad2 - r2));
                /* Bump perturbation */
                bx = dx + (sin256(dx * 10 + g_tick * 6) >> 4);
                by = dy + (cos256(dy * 10 - g_tick * 5) >> 4);
                shade = (bx * lx + by * ly + nz * 48) / 36;
                env = ((bx * 2 + g_tick * 3) ^ (by * 2 - g_tick * 2)) & 63;
                spec = 90 + shade + env;
                if (spec < 20) spec = 20;
                if (spec > 253) spec = 253;
                g_fb[rowOff + x] = (BYTE)spec;
            } else {
                /* Starry warp backdrop */
                env = ((x ^ y) + g_tick) & 63;
                g_fb[rowOff + x] = (BYTE)(env < 4 ? 220 : (y / 2));
            }
        }
    }
}

static void render_voxel(void)
{
    int i, x, y, z, sinA, cosA, camX, camY, camH, px, py, h, sy, fog, col;
    DWORD rowOff;
    camX = g_tick * 2;
    camY = g_tick * 3;
    camH = 148 + (sin256(g_tick * 2) >> 3);
    sinA = sin256(g_tick);
    cosA = cos256(g_tick);

    for (x = 0; x < VIEW_W; x++) g_ybuf[x] = VIEW_H;
    /* Clear sky gradient */
    for (y = 0; y < VIEW_H; y++) {
        rowOff = (DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W;
        col = 192 + (y >> 1);
        if (col > 252) col = 252;
        for (x = 0; x < VIEW_W; x++) g_fb[rowOff + x] = (BYTE)col;
    }

    for (z = 6; z < 72; z += 2) {
        fog = (z * 2);
        for (x = 0; x < VIEW_W; x++) {
            int sx = (x - VIEW_W / 2) * z / 48;
            px = (camX + ((sx * cosA - z * sinA) >> 7)) & TMASK;
            py = (camY + ((sx * sinA + z * cosA) >> 7)) & TMASK;
            h = (int)g_hmap[py * TSIZE + px];
            sy = ((camH - h) * 32) / z + 28;
            if (sy < 0) sy = 0;
            if (sy < g_ybuf[x]) {
                col = h;
                if (col < 48) col = 20 + (fog >> 3);
                else col = col - (fog >> 3);
                if (col < 10) col = 10;
                if (col > 190) col = 190;
                for (i = sy; i < g_ybuf[x]; i++) {
                    g_fb[(DWORD)(VIEW_H - 1 - i) * (DWORD)VIEW_W + (DWORD)x] = (BYTE)col;
                }
                g_ybuf[x] = (BYTE)sy;
            }
        }
    }
}

static void put_px(int x, int y, BYTE c)
{
    if (x < 0 || y < 0 || x >= VIEW_W || y >= VIEW_H) return;
    g_fb[(DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W + (DWORD)x] = c;
}

static void draw_scroller(void)
{
    int len, px, ci, gx, gy, waveY, idx;
    char ch;
    const unsigned char *glyph;

    len = lstrlen(g_scrollText);
    for (px = 0; px < VIEW_W; px += 6) {
        int sx = px + g_scrollX;
        ci = (sx / 6) % len;
        if (ci < 0) ci += len;
        ch = g_scrollText[ci];
        idx = -1;
        if (ch >= 'A' && ch <= 'Z') idx = ch - 'A';
        else if (ch >= 'a' && ch <= 'z') idx = ch - 'a';
        else if (ch >= '0' && ch <= '9') idx = 26 + (ch - '0');
        if (idx < 0) continue;
        glyph = g_font5[idx];
        waveY = 82 + (sin256(px * 3 + g_tick * 8) * 6) / 128;
        for (gy = 0; gy < 5; gy++) {
            for (gx = 0; gx < 5; gx++) {
                if (glyph[gy] & (0x10 >> gx)) {
                    put_px(px + gx - (g_scrollX % 6), waveY + gy, 254);
                    put_px(px + gx - (g_scrollX % 6), waveY + gy + 1, 255);
                }
            }
        }
    }

    /* Tiny OPL3 VU beat bars bottom-left */
    for (ci = 0; ci < 4; ci++) {
        int h = g_vu[ci];
        for (gy = 0; gy < h; gy++) {
            put_px(4 + ci * 4, VIEW_H - 2 - gy, 255);
            put_px(5 + ci * 4, VIEW_H - 2 - gy, 254);
        }
    }
}

static void render_all(void)
{
    if (!g_fb) return;
    set_scene_palette(g_scene);
    if (g_scene == 0) render_tunnel();
    else if (g_scene == 1) render_metaballs();
    else if (g_scene == 2) render_chrome();
    else render_voxel();
    draw_scroller();
}

static void paint_window(HDC hdc, const RECT *rc)
{
    HBRUSH hBg;
    RECT r;
    char info[128];

    hBg = CreateSolidBrush(RGB(10, 12, 20));
    FillRect(hdc, rc, hBg);
    DeleteObject(hBg);

    r.left = 0; r.top = 0; r.right = rc->right; r.bottom = 36;
    hBg = CreateSolidBrush(RGB(24, 28, 44));
    FillRect(hdc, &r, hBg);
    DeleteObject(hBg);

    if (g_fb) {
        StretchDIBits(hdc, 8, 42, rc->right - 16, rc->bottom - 66,
                      0, 0, VIEW_W, VIEW_H,
                      g_fb, (BITMAPINFO FAR *)&g_bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 225, 110));
    wsprintf(info, "SUB-64KB DEMO92  |  Scene: %s  |  OPL3 Bar:%02d Beat:%02d  |  %s",
             (LPSTR)g_sceneNames[g_scene], g_bar, (g_step & 3) + 1,
             (LPSTR)(g_soundOn ? "FM ON" : "MUTE"));
    TextOut(hdc, 10, rc->bottom - 20, info, lstrlen(info));
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFb  = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)VIEW_W * (DWORD)VIEW_H);
        g_hLut = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)VIEW_W * (DWORD)VIEW_H * 2UL + TSIZE * TSIZE);
        if (g_hFb) g_fb = (BYTE far *)GlobalLock(g_hFb);
        if (g_hLut) {
            BYTE far *p = (BYTE far *)GlobalLock(g_hLut);
            g_lutAng  = p;
            g_lutDist = p + (DWORD)VIEW_W * (DWORD)VIEW_H;
            g_hmap    = g_lutDist + (DWORD)VIEW_W * (DWORD)VIEW_H;
        }

        g_bmi.bmiHeader.biSize          = sizeof(BITMAPINFOHEADER);
        g_bmi.bmiHeader.biWidth         = VIEW_W;
        g_bmi.bmiHeader.biHeight        = VIEW_H;
        g_bmi.bmiHeader.biPlanes        = 1;
        g_bmi.bmiHeader.biBitCount      = 8;
        g_bmi.bmiHeader.biCompression   = BI_RGB;
        g_bmi.bmiHeader.biClrUsed       = 256;
        g_bmi.bmiHeader.biClrImportant  = 256;

        init_luts();
        opl_init();
        render_all();

        g_hBtnAuto = CreateWindow("BUTTON", "AUTO:ON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  8, 6, 76, 24, hWnd, (HMENU)ID_AUTO, g_hInst, NULL);
        CreateWindow("BUTTON", "1:Tunnel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     90, 6, 76, 24, hWnd, (HMENU)ID_S0, g_hInst, NULL);
        CreateWindow("BUTTON", "2:Meta", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     172, 6, 70, 24, hWnd, (HMENU)ID_S1, g_hInst, NULL);
        CreateWindow("BUTTON", "3:Chrome", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     248, 6, 76, 24, hWnd, (HMENU)ID_S2, g_hInst, NULL);
        CreateWindow("BUTTON", "4:Voxel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     330, 6, 70, 24, hWnd, (HMENU)ID_S3, g_hInst, NULL);
        g_hBtnSnd = CreateWindow("BUTTON", "OPL3:ON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                 408, 6, 76, 24, hWnd, (HMENU)ID_SOUND, g_hInst, NULL);

        SetTimer(hWnd, ID_TIMER, 45, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_AUTO) {
            g_auto = !g_auto;
            SetWindowText(g_hBtnAuto, g_auto ? "AUTO:ON" : "AUTO:OFF");
        } else if (wParam >= ID_S0 && wParam <= ID_S3) {
            g_scene = (int)(wParam - ID_S0);
            g_auto = 0;
            SetWindowText(g_hBtnAuto, "AUTO:OFF");
        } else if (wParam == ID_SOUND) {
            g_soundOn = !g_soundOn;
            if (!g_soundOn) opl_mute();
            SetWindowText(g_hBtnSnd, g_soundOn ? "OPL3:ON" : "MUTE");
        }
        render_all();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_KEYDOWN:
        if (wParam >= '1' && wParam <= '4') SendMessage(hWnd, WM_COMMAND, ID_S0 + (wParam - '1'), 0L);
        else if (wParam == 'A') SendMessage(hWnd, WM_COMMAND, ID_AUTO, 0L);
        else if (wParam == 'M') SendMessage(hWnd, WM_COMMAND, ID_SOUND, 0L);
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER) {
            g_tick++;
            g_scrollX += 2;
            tick_music();
            render_all();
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
        opl_mute();
        if (g_hLut) { GlobalUnlock(g_hLut); GlobalFree(g_hLut); }
        if (g_hFb)  { GlobalUnlock(g_hFb);  GlobalFree(g_hFb); }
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
        wc.lpszClassName = "DEMO92Class";
        if (!RegisterClass(&wc)) return FALSE;
    }

    hWnd = CreateWindow("DEMO92Class", "DEMO92 - Sub-64KB Demoscene Mega-Demo",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 640, 420,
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
