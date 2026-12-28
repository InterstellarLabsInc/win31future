#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * KART92.EXE - Mode-7 Fixed-Point 16.16 Perspective Kart Racer (Win31)
 *
 * Pure ANSI C89 / MSC 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - 320x200 8bpp bottom-up DIB (64,000 bytes, single 64KB segment)
 *     scaled crisply 2x to 640x400 inside an 800x600-friendly window
 *   - 16.16 fixed-point Mode-7 ground scanlines (overflow-safe fx_mul)
 *   - 64x64 track: asphalt, red/white curbs, boost pads, start/finish,
 *     grass, gravel runoff, and sparkling lagoon water
 *   - Depth-sorted sprite trees, pylons, 2 AI rival karts, player kart
 *   - Drift physics with slip angle, tire sparks & mini-turbo release
 *   - 3-lap race timer, best lap, speedometer, minimap
 *   - Yamaha OPL3 (0x388/0x389) dynamic engine tone & boost/lap SFX
 *   - Optional HTTPS leaderboard POST via tls92 (plus local KART92.TXT log)
 */

#define FB_W        320
#define FB_H        200
#define HORIZON_Y   116   /* bottom-up DIB: y=0 bottom, y=115 horizon, 116..199 sky */
#define MAP_SZ      64
#define TILE_SZ     16
#define NUM_TILES   7
#define MAX_PROPS   44
#define NUM_RIVALS  2
#define TOTAL_LAPS  3
#define NUM_WP      16

#define FX_ONE      65536L
#define FX_SHIFT    16

#define ID_BTN_POST 101
#define ID_BTN_RST  102
#define ID_BTN_MUTE 103
#define ID_EDIT_URL 104

/* Tile types */
#define T_GRASS     0
#define T_ROAD      1
#define T_CURB      2
#define T_BOOST     3
#define T_START     4
#define T_SAND      5
#define T_WATER     6

/* Palette indices */
#define C_SKY_TOP   16
#define C_GRASS_LO  32
#define C_GRASS_HI  33
#define C_FLOWER    38
#define C_ROAD_LO   48
#define C_ROAD_HI   49
#define C_ROAD_LINE 56
#define C_CURB_RED  64
#define C_CURB_WHT  65
#define C_BOOST_BG  72
#define C_BOOST_CY  73
#define C_BOOST_YL  74
#define C_SAND_LO   80
#define C_SAND_HI   81
#define C_WATER_LO  88
#define C_WATER_HI  89
#define C_WATER_SP  92
#define C_HILL_FAR  96
#define C_HILL_NEAR 97
#define C_SUN       104
#define C_CLOUD     105
#define C_TREE_TRK  112
#define C_TREE_DK   113
#define C_TREE_MD   114
#define C_TREE_LT   115
#define C_KART_RED  128
#define C_KART_RED2 129
#define C_KART_BLU  132
#define C_KART_BLU2 133
#define C_KART_GRN  136
#define C_KART_GRN2 137
#define C_TIRE      144
#define C_CHROME    145
#define C_HELMET    146
#define C_SPARK_YL  152
#define C_SPARK_OR  153
#define C_FLAME     154
#define C_BLACK     0
#define C_WHITE     15

typedef struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[256];
} DIB256;

typedef struct {
    long x;
    long y;
    int  kind;  /* 0=pine tree, 1=pylon, 2=rival0, 3=rival1 */
} PROP;

typedef struct {
    long x;
    long y;
    int  ang;
    int  wp;
    long speed;
} RIVAL;

static HGLOBAL   g_hFb = NULL;
static HGLOBAL   g_hMap = NULL;
static HGLOBAL   g_hTex = NULL;
static BYTE FAR *g_fb = NULL;
static BYTE FAR *g_map = NULL;
static BYTE FAR *g_tex = NULL;

static DIB256    g_bmi;
static BYTE      g_keys[256];
static int       g_sin[256];
static PROP      g_props[MAX_PROPS];
static int       g_num_props = 0;
static RIVAL     g_rivals[NUM_RIVALS];

static HWND      g_hWnd = NULL;
static HWND      g_hEditUrl = NULL;
static HWND      g_hBtnPost = NULL;
static HWND      g_hBtnRst = NULL;
static HWND      g_hBtnMute = NULL;

/* Waypoints in integer tile coordinates (clockwise circuit) */
static int g_wp_x[NUM_WP] = {
    12, 22, 34, 46, 54, 55, 50, 40,
    34, 30, 22, 12,  8,  7,  8, 10
};
static int g_wp_y[NUM_WP] = {
    11, 10, 10, 11, 16, 28, 42, 48,
    40, 32, 34, 46, 44, 32, 20, 13
};

/* Player physics state (16.16 fixed point) */
static long  g_px = 0;
static long  g_py = 0;
static int   g_ang = 0;         /* 0..1023 heading */
static int   g_drift_slip = 0;  /* visual/physics drift offset */
static int   g_drift_chg = 0;   /* drift mini-turbo charge */
static long  g_speed = 0;       /* FX_ONE units per tick */
static int   g_boost_tmr = 0;
static int   g_lap = 1;
static int   g_cp_mask = 0;
static int   g_finished = 0;
static int   g_rank = 1;
static DWORD g_race_start = 0;
static DWORD g_lap_start = 0;
static DWORD g_elapsed_ms = 0;
static DWORD g_best_lap_ms = 0;
static int   g_tick = 0;
static int   g_mute = 0;
static int   g_sfx_tmr = 0;
static char  g_status[96] = "Arrows/WASD:Drive  Shift/Space:Drift  M:OPL3  POST:Leaderboard";

/* Overflow-safe 32-bit 16.16 fixed-point multiply */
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

static void init_trig(void)
{
    static int q[65] = {
        0, 101, 201, 301, 401, 501, 600, 699,
        799, 897, 995, 1092, 1189, 1285, 1380, 1474,
        1567, 1660, 1751, 1842, 1931, 2019, 2106, 2191,
        2275, 2358, 2439, 2519, 2597, 2673, 2748, 2821,
        2892, 2962, 3030, 3095, 3159, 3221, 3281, 3339,
        3395, 3449, 3501, 3550, 3598, 3643, 3686, 3726,
        3765, 3801, 3835, 3866, 3895, 3922, 3947, 3969,
        3989, 4006, 4021, 4034, 4044, 4052, 4058, 4061,
        4096
    };
    int i;
    for (i = 0; i < 64; i++) {
        g_sin[i] = q[i];
        g_sin[64 + i] = q[64 - i];
        g_sin[128 + i] = -q[i];
        g_sin[192 + i] = -q[64 - i];
    }
}

/* Return sin(a) in 16.16 fixed point (a in 0..1023) */
static long fx_sin(int a)
{
    int idx, frac, v0, v1;
    a &= 1023;
    idx = a >> 2;
    frac = a & 3;
    v0 = g_sin[idx];
    v1 = g_sin[(idx + 1) & 255];
    return (long)(v0 + (((v1 - v0) * frac) >> 2)) << 4;
}

static long fx_cos(int a)
{
    return fx_sin(a + 256);
}

static void opl_write(BYTE reg, BYTE val)
{
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 35; i++) inp(0x388);
}

static void opl_init(void)
{
    int r;
    for (r = 0; r < 245; r++) opl_write((BYTE)r, 0);
    opl_write(0x01, 0x20);
    /* Ch 0: Continuous buzz kart engine */
    opl_write(0x20, 0x01);
    opl_write(0x40, 0x16);
    opl_write(0x60, 0xF0);
    opl_write(0x80, 0x00);
    opl_write(0xE0, 0x01);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x12);
    opl_write(0x63, 0xF0);
    opl_write(0x83, 0x00);
    opl_write(0xE3, 0x02);
    opl_write(0xC0, 0x0C);
    /* Ch 1: Boost / Lap fanfare chime */
    opl_write(0x21, 0x02);
    opl_write(0x41, 0x08);
    opl_write(0x61, 0xF4);
    opl_write(0x81, 0x67);
    opl_write(0x24, 0x01);
    opl_write(0x44, 0x04);
    opl_write(0x64, 0xF4);
    opl_write(0x84, 0x57);
    opl_write(0xC1, 0x02);
}

static void opl_silence(void)
{
    opl_write(0xB0, 0x00);
    opl_write(0xB1, 0x00);
}

static void opl_engine(void)
{
    WORD fn;
    int spd;
    if (g_mute || g_finished) {
        opl_write(0xB0, 0x00);
        return;
    }
    spd = (int)(g_speed >> 10);
    if (spd < 0) spd = -spd;
    fn = (WORD)(210 + spd * 24 + (g_boost_tmr > 0 ? 180 : 0));
    if (fn > 980) fn = 980;
    opl_write(0xA0, (BYTE)(fn & 0xFF));
    opl_write(0xB0, (BYTE)(0x20 | (2 << 2) | ((fn >> 8) & 3)));
}

static void opl_chime(WORD fn, int oct)
{
    if (g_mute) return;
    opl_write(0xB1, 0x00);
    opl_write(0xA1, (BYTE)(fn & 0xFF));
    opl_write(0xB1, (BYTE)(0x20 | (oct << 2) | ((fn >> 8) & 3)));
    g_sfx_tmr = 8;
}

static void set_pal(int idx, int r, int g, int b)
{
    g_bmi.bmiColors[idx].rgbRed = (BYTE)r;
    g_bmi.bmiColors[idx].rgbGreen = (BYTE)g;
    g_bmi.bmiColors[idx].rgbBlue = (BYTE)b;
    g_bmi.bmiColors[idx].rgbReserved = 0;
}

static void build_palette(void)
{
    int i;
    memset(&g_bmi, 0, sizeof(g_bmi));
    g_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    g_bmi.bmiHeader.biWidth = FB_W;
    g_bmi.bmiHeader.biHeight = FB_H;
    g_bmi.bmiHeader.biPlanes = 1;
    g_bmi.bmiHeader.biBitCount = 8;
    g_bmi.bmiHeader.biCompression = BI_RGB;
    g_bmi.bmiHeader.biClrUsed = 256;
    g_bmi.bmiHeader.biClrImportant = 256;

    set_pal(C_BLACK, 12, 12, 18);
    set_pal(C_WHITE, 250, 252, 255);
    /* Sky gradient 16..31 (bright azure horizon to deep cobalt zenith) */
    for (i = 0; i < 16; i++) {
        set_pal(C_SKY_TOP + i,
                168 - i * 8,
                218 - i * 7,
                252 - i * 3);
    }
    set_pal(C_GRASS_LO, 34, 134, 46);
    set_pal(C_GRASS_HI, 48, 162, 58);
    set_pal(C_FLOWER, 252, 224, 64);
    set_pal(C_ROAD_LO, 64, 68, 76);
    set_pal(C_ROAD_HI, 80, 84, 94);
    set_pal(C_ROAD_LINE, 240, 242, 220);
    set_pal(C_CURB_RED, 220, 44, 44);
    set_pal(C_CURB_WHT, 245, 245, 245);
    set_pal(C_BOOST_BG, 24, 48, 92);
    set_pal(C_BOOST_CY, 56, 232, 252);
    set_pal(C_BOOST_YL, 255, 240, 72);
    set_pal(C_SAND_LO, 206, 178, 114);
    set_pal(C_SAND_HI, 224, 198, 134);
    set_pal(C_WATER_LO, 28, 96, 196);
    set_pal(C_WATER_HI, 44, 128, 226);
    set_pal(C_WATER_SP, 190, 238, 255);
    set_pal(C_HILL_FAR, 68, 126, 138);
    set_pal(C_HILL_NEAR, 46, 118, 74);
    set_pal(C_SUN, 255, 244, 148);
    set_pal(C_CLOUD, 244, 248, 255);
    set_pal(C_TREE_TRK, 116, 72, 36);
    set_pal(C_TREE_DK, 18, 86, 36);
    set_pal(C_TREE_MD, 32, 138, 48);
    set_pal(C_TREE_LT, 74, 188, 68);
    set_pal(C_KART_RED, 224, 38, 38);
    set_pal(C_KART_RED2, 160, 24, 24);
    set_pal(C_KART_BLU, 42, 112, 240);
    set_pal(C_KART_BLU2, 24, 68, 168);
    set_pal(C_KART_GRN, 36, 196, 86);
    set_pal(C_KART_GRN2, 20, 124, 52);
    set_pal(C_TIRE, 26, 26, 30);
    set_pal(C_CHROME, 208, 214, 222);
    set_pal(C_HELMET, 252, 208, 46);
    set_pal(C_SPARK_YL, 255, 250, 96);
    set_pal(C_SPARK_OR, 255, 142, 24);
    set_pal(C_FLAME, 88, 220, 255);
}

static void build_tiles(void)
{
    int t, x, y, n;
    BYTE FAR *p;
    for (t = 0; t < NUM_TILES; t++) {
        p = g_tex + (DWORD)t * (TILE_SZ * TILE_SZ);
        for (y = 0; y < TILE_SZ; y++) {
            for (x = 0; x < TILE_SZ; x++) {
                n = (x * 19 + y * 37 + (x ^ y) * 11) & 15;
                if (t == T_GRASS) {
                    if (n == 1 && (x == 4 || x == 12)) p[y * 16 + x] = C_FLOWER;
                    else p[y * 16 + x] = (BYTE)(((x + y) & 1) ? C_GRASS_HI : C_GRASS_LO);
                } else if (t == T_ROAD) {
                    if (y >= 7 && y <= 8 && x >= 3 && x <= 12 && (x & 3) < 2)
                        p[y * 16 + x] = C_ROAD_LINE;
                    else
                        p[y * 16 + x] = (BYTE)((n < 7) ? C_ROAD_LO : C_ROAD_HI);
                } else if (t == T_CURB) {
                    p[y * 16 + x] = (BYTE)(((x + y) & 8) ? C_CURB_RED : C_CURB_WHT);
                } else if (t == T_BOOST) {
                    int chev;
                    chev = (x - (y > 7 ? 15 - y : y)) & 7;
                    if (chev < 2) p[y * 16 + x] = C_BOOST_YL;
                    else if (chev < 4) p[y * 16 + x] = C_BOOST_CY;
                    else p[y * 16 + x] = C_BOOST_BG;
                } else if (t == T_START) {
                    p[y * 16 + x] = (BYTE)((((x >> 2) + (y >> 2)) & 1) ? C_WHITE : C_BLACK);
                } else if (t == T_SAND) {
                    p[y * 16 + x] = (BYTE)((n < 6) ? C_SAND_LO : C_SAND_HI);
                } else {
                    p[y * 16 + x] = (BYTE)((n == 0) ? C_WATER_SP : ((y & 3) == 0 ? C_WATER_HI : C_WATER_LO));
                }
            }
        }
    }
}

static void build_track(void)
{
    int x, y, i, nx, ny, dx, dy, d2, best_d2;
    int px0, py0, px1, py1, s;

    for (y = 0; y < MAP_SZ; y++) {
        for (x = 0; x < MAP_SZ; x++) {
            g_map[y * MAP_SZ + x] = T_GRASS;
        }
    }

    /* Scenic lagoon pond in bottom-right infield */
    for (y = 18; y < 34; y++) {
        for (x = 36; x < 48; x++) {
            dx = x - 42;
            dy = y - 26;
            if (dx * dx + dy * dy <= 34) {
                g_map[y * MAP_SZ + x] = T_WATER;
            }
        }
    }

    /* Stamp smooth road segments between waypoints */
    for (i = 0; i < NUM_WP; i++) {
        px0 = g_wp_x[i];
        py0 = g_wp_y[i];
        px1 = g_wp_x[(i + 1) % NUM_WP];
        py1 = g_wp_y[(i + 1) % NUM_WP];
        for (s = 0; s <= 24; s++) {
            nx = px0 + ((px1 - px0) * s) / 24;
            ny = py0 + ((py1 - py0) * s) / 24;
            for (dy = -4; dy <= 4; dy++) {
                for (dx = -4; dx <= 4; dx++) {
                    d2 = dx * dx + dy * dy;
                    if (nx + dx < 1 || nx + dx >= MAP_SZ - 1 ||
                        ny + dy < 1 || ny + dy >= MAP_SZ - 1) continue;
                    if (d2 <= 6) {
                        g_map[(ny + dy) * MAP_SZ + (nx + dx)] = T_ROAD;
                    } else if (d2 <= 10 && g_map[(ny + dy) * MAP_SZ + (nx + dx)] == T_GRASS) {
                        g_map[(ny + dy) * MAP_SZ + (nx + dx)] = T_CURB;
                    } else if (d2 <= 15 && g_map[(ny + dy) * MAP_SZ + (nx + dx)] == T_GRASS) {
                        g_map[(ny + dy) * MAP_SZ + (nx + dx)] = T_SAND;
                    }
                }
            }
        }
    }

    /* Start/finish checkered line across straightaway x=18..19 */
    for (y = 6; y <= 14; y++) {
        if (g_map[y * MAP_SZ + 18] == T_ROAD) g_map[y * MAP_SZ + 18] = T_START;
    }

    /* Boost pads */
    g_map[10 * MAP_SZ + 30] = T_BOOST;
    g_map[11 * MAP_SZ + 30] = T_BOOST;
    g_map[26 * MAP_SZ + 55] = T_BOOST;
    g_map[27 * MAP_SZ + 55] = T_BOOST;
    g_map[47 * MAP_SZ + 42] = T_BOOST;
    g_map[48 * MAP_SZ + 42] = T_BOOST;
    g_map[30 * MAP_SZ + 7] = T_BOOST;
    g_map[30 * MAP_SZ + 8] = T_BOOST;

    /* Place trackside trees & start pylons */
    g_num_props = 0;
    g_props[g_num_props].x = 18L * FX_ONE;
    g_props[g_num_props].y = 6L * FX_ONE;
    g_props[g_num_props].kind = 1;
    g_num_props++;
    g_props[g_num_props].x = 18L * FX_ONE;
    g_props[g_num_props].y = 14L * FX_ONE;
    g_props[g_num_props].kind = 1;
    g_num_props++;

    for (y = 4; y < MAP_SZ - 4 && g_num_props < MAX_PROPS; y += 7) {
        for (x = 4; x < MAP_SZ - 4 && g_num_props < MAX_PROPS; x += 8) {
            if (g_map[y * MAP_SZ + x] != T_GRASS) continue;
            best_d2 = 999;
            for (i = 0; i < NUM_WP; i++) {
                dx = x - g_wp_x[i];
                dy = y - g_wp_y[i];
                d2 = dx * dx + dy * dy;
                if (d2 < best_d2) best_d2 = d2;
            }
            if (best_d2 >= 18) {
                g_props[g_num_props].x = ((long)x << FX_SHIFT) + 32768L;
                g_props[g_num_props].y = ((long)y << FX_SHIFT) + 32768L;
                g_props[g_num_props].kind = 0;
                g_num_props++;
            }
        }
    }
}

static void reset_race(void)
{
    DWORD now;
    g_px = 16L * FX_ONE;
    g_py = 10L * FX_ONE + 32768L;
    g_ang = 0; /* heading +X */
    g_drift_slip = 0;
    g_drift_chg = 0;
    g_speed = 0;
    g_boost_tmr = 0;
    g_lap = 1;
    g_cp_mask = 0;
    g_finished = 0;
    g_rank = 1;
    now = GetTickCount();
    g_race_start = now;
    g_lap_start = now;
    g_elapsed_ms = 0;

    g_rivals[0].x = 17L * FX_ONE;
    g_rivals[0].y = 9L * FX_ONE;
    g_rivals[0].ang = 0;
    g_rivals[0].wp = 1;
    g_rivals[0].speed = 11200L;

    g_rivals[1].x = 16L * FX_ONE + 32768L;
    g_rivals[1].y = 12L * FX_ONE;
    g_rivals[1].ang = 0;
    g_rivals[1].wp = 1;
    g_rivals[1].speed = 10200L;

    lstrcpy(g_status, "GO! Drive 3 laps  Shift/Space:Drift  Boost pads:CYAN");
}

static void update_rivals(void)
{
    int i, tx, ty, dx, dy, desired_ang, diff;
    long mx, my, d;

    for (i = 0; i < NUM_RIVALS; i++) {
        tx = g_wp_x[g_rivals[i].wp];
        ty = g_wp_y[g_rivals[i].wp];
        mx = ((long)tx << FX_SHIFT) + 32768L;
        my = ((long)ty << FX_SHIFT) + 32768L;
        dx = (int)((mx - g_rivals[i].x) >> 12);
        dy = (int)((my - g_rivals[i].y) >> 12);
        d = (long)dx * dx + (long)dy * dy;
        if (d < 900L) {
            g_rivals[i].wp = (g_rivals[i].wp + 1) % NUM_WP;
        }
        /* Crude integer steering toward waypoint */
        desired_ang = g_rivals[i].ang;
        {
            long fx, fy, rx, ry, cross;
            fx = fx_cos(g_rivals[i].ang);
            fy = fx_sin(g_rivals[i].ang);
            rx = mx - g_rivals[i].x;
            ry = my - g_rivals[i].y;
            cross = fx_mul(fx, ry) - fx_mul(fy, rx);
            if (cross > 8000L) desired_ang = (g_rivals[i].ang + 22) & 1023;
            else if (cross < -8000L) desired_ang = (g_rivals[i].ang - 22) & 1023;
        }
        diff = desired_ang - g_rivals[i].ang;
        (void)diff;
        g_rivals[i].ang = desired_ang;
        g_rivals[i].x += fx_mul(fx_cos(g_rivals[i].ang), g_rivals[i].speed);
        g_rivals[i].y += fx_mul(fx_sin(g_rivals[i].ang), g_rivals[i].speed);
    }
}

static void save_local_score(DWORD total_ms, DWORD best_ms)
{
    FILE *fp;
    fp = fopen("C:\\LAB1992\\KART92.TXT", "a");
    if (!fp) fp = fopen("KART92.TXT", "a");
    if (fp) {
        fprintf(fp, "KART92 race=%lums best_lap=%lums laps=%d\n",
                total_ms, best_ms, TOTAL_LAPS);
        fclose(fp);
    }
}

static void update_sim(void)
{
    int tx, ty, tile, drifting, steer;
    long max_spd, accel, drag, move_ang_cos, move_ang_sin;
    DWORD now, lap_ms;

    g_tick++;
    if (g_sfx_tmr > 0) {
        g_sfx_tmr--;
        if (g_sfx_tmr == 0) opl_write(0xB1, 0x00);
    }

    if (g_finished) {
        opl_engine();
        return;
    }

    g_elapsed_ms = GetTickCount() - g_race_start;

    tx = (int)(g_px >> FX_SHIFT);
    ty = (int)(g_py >> FX_SHIFT);
    if (tx < 0) tx = 0; if (tx >= MAP_SZ) tx = MAP_SZ - 1;
    if (ty < 0) ty = 0; if (ty >= MAP_SZ) ty = MAP_SZ - 1;
    tile = g_map[ty * MAP_SZ + tx];

    if (tile == T_BOOST && g_boost_tmr < 12) {
        g_boost_tmr = 26;
        opl_chime(620, 4);
    }
    if (g_boost_tmr > 0) g_boost_tmr--;

    if (tile == T_ROAD || tile == T_START || tile == T_CURB || tile == T_BOOST) {
        max_spd = 17500L;
        drag = 420L;
    } else if (tile == T_SAND) {
        max_spd = 11000L;
        drag = 900L;
    } else if (tile == T_WATER) {
        max_spd = 7500L;
        drag = 1400L;
    } else {
        max_spd = 10000L;
        drag = 1000L;
    }
    if (g_boost_tmr > 0) max_spd += 9000L;

    accel = (g_keys[VK_UP] || g_keys['W']) ? 880L : 0L;
    if (g_boost_tmr > 0) accel += 1100L;
    if (g_keys[VK_DOWN] || g_keys['S']) g_speed -= 1050L;
    else if (accel > 0) g_speed += accel;
    else if (g_speed > drag) g_speed -= drag;
    else if (g_speed < -drag) g_speed += drag;
    else g_speed = 0;

    if (g_speed > max_spd) g_speed -= 600L;
    if (g_speed < -7000L) g_speed = -7000L;

    steer = 0;
    if (g_keys[VK_LEFT] || g_keys['A']) steer = 1;
    if (g_keys[VK_RIGHT] || g_keys['D']) steer = -1;

    drifting = (g_keys[VK_SHIFT] || g_keys[VK_SPACE]) && (g_speed > 6500L);
    if (drifting && steer != 0) {
        g_ang = (g_ang + steer * 26) & 1023;
        g_drift_slip += steer * 10;
        if (g_drift_slip > 64) g_drift_slip = 64;
        if (g_drift_slip < -64) g_drift_slip = -64;
        if (g_drift_chg < 30) g_drift_chg++;
    } else {
        if (g_drift_chg >= 20 && g_boost_tmr < 8) {
            g_boost_tmr = 16;
            opl_chime(700, 4);
        }
        g_drift_chg = 0;
        if (steer != 0 && (g_speed > 600L || g_speed < -600L)) {
            g_ang = (g_ang + steer * (g_speed >= 0 ? 18 : -18)) & 1023;
        }
        if (g_drift_slip > 6) g_drift_slip -= 6;
        else if (g_drift_slip < -6) g_drift_slip += 6;
        else g_drift_slip = 0;
    }

    move_ang_cos = fx_cos((g_ang - g_drift_slip) & 1023);
    move_ang_sin = fx_sin((g_ang - g_drift_slip) & 1023);
    g_px += fx_mul(move_ang_cos, g_speed);
    g_py += fx_mul(move_ang_sin, g_speed);

    if (g_px < 2L * FX_ONE) g_px = 2L * FX_ONE;
    if (g_px > (MAP_SZ - 2L) * FX_ONE) g_px = (MAP_SZ - 2L) * FX_ONE;
    if (g_py < 2L * FX_ONE) g_py = 2L * FX_ONE;
    if (g_py > (MAP_SZ - 2L) * FX_ONE) g_py = (MAP_SZ - 2L) * FX_ONE;

    /* Checkpoints around track */
    if (tx > 48 && ty < 25) g_cp_mask |= 1;
    if (tx > 35 && ty > 38) g_cp_mask |= 2;
    if (tx < 16 && ty > 32) g_cp_mask |= 4;

    if (tile == T_START && (g_cp_mask & 7) == 7) {
        now = GetTickCount();
        lap_ms = now - g_lap_start;
        g_lap_start = now;
        g_cp_mask = 0;
        if (g_best_lap_ms == 0 || lap_ms < g_best_lap_ms) g_best_lap_ms = lap_ms;
        g_lap++;
        opl_chime(523, 4);
        if (g_lap > TOTAL_LAPS) {
            g_lap = TOTAL_LAPS;
            g_finished = 1;
            save_local_score(g_elapsed_ms, g_best_lap_ms);
            wsprintf(g_status, "FINISH! P%d  Time %lu.%02lus  Best %lu.%02lus",
                     g_rank,
                     g_elapsed_ms / 1000L, (g_elapsed_ms % 1000L) / 10L,
                     g_best_lap_ms / 1000L, (g_best_lap_ms % 1000L) / 10L);
        } else {
            wsprintf(g_status, "LAP %d/%d!  Last %lu.%02lus",
                     g_lap, TOTAL_LAPS,
                     lap_ms / 1000L, (lap_ms % 1000L) / 10L);
        }
    }

    update_rivals();
    g_rank = 1;
    if (g_rivals[0].wp > 4 && g_cp_mask == 0) g_rank++;
    if (g_rivals[1].wp > 4 && g_cp_mask == 0) g_rank++;
    opl_engine();
}

static void draw_px(int x, int y, BYTE col)
{
    if (x >= 0 && x < FB_W && y >= 0 && y < FB_H) {
        g_fb[(DWORD)y * FB_W + x] = col;
    }
}

static void fill_r(int x0, int y0, int x1, int y1, BYTE col)
{
    int x, y;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > FB_W) x1 = FB_W; if (y1 > FB_H) y1 = FB_H;
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            g_fb[(DWORD)y * FB_W + x] = col;
        }
    }
}

static void draw_sprite_tree(int sx, int sy, int h)
{
    int w, y, x, dx, dy;
    w = (h * 3) / 4;
    for (y = 0; y < h; y++) {
        dy = sy + y;
        if (dy < 0 || dy >= FB_H) continue;
        if (y < h / 4) {
            int tw;
            tw = w / 6;
            if (tw < 1) tw = 1;
            for (x = -tw; x <= tw; x++) draw_px(sx + x, dy, C_TREE_TRK);
        } else {
            int hw;
            hw = ((h - y) * w) / (h + 1) + 1;
            for (x = -hw; x <= hw; x++) {
                dx = sx + x;
                if (dx < 0 || dx >= FB_W) continue;
                if (x < -hw / 3) g_fb[(DWORD)dy * FB_W + dx] = C_TREE_DK;
                else if (x > hw / 3) g_fb[(DWORD)dy * FB_W + dx] = C_TREE_LT;
                else g_fb[(DWORD)dy * FB_W + dx] = C_TREE_MD;
            }
        }
    }
}

static void draw_sprite_kart(int sx, int sy, int h, BYTE c1, BYTE c2, int tilt, int boost)
{
    int w, y, x;
    if (h < 6) return;
    w = h + h / 3;
    /* Shadow */
    fill_r(sx - w / 2, sy, sx + w / 2, sy + 2, C_BLACK);
    /* Wheels */
    fill_r(sx - w / 2 - 2, sy + 1, sx - w / 2 + 5, sy + h / 3 + 2, C_TIRE);
    fill_r(sx + w / 2 - 5, sy + 1, sx + w / 2 + 2, sy + h / 3 + 2, C_TIRE);
    /* Chassis */
    for (y = 2; y < (h * 2) / 3; y++) {
        int hw;
        hw = w / 2 - (y * w) / (h * 5);
        for (x = -hw; x <= hw; x++) {
            draw_px(sx + x + tilt / 2, sy + y,
                    (BYTE)((x < 0 ? c2 : c1)));
        }
    }
    /* Spoiler */
    fill_r(sx - w / 2 + 2 + tilt, sy + (h * 3) / 5, sx + w / 2 - 2 + tilt, sy + (h * 3) / 5 + 3, c1);
    /* Exhaust pipes */
    fill_r(sx - 6, sy + 3, sx - 3, sy + 8, C_CHROME);
    fill_r(sx + 3, sy + 3, sx + 6, sy + 8, C_CHROME);
    /* Driver helmet */
    fill_r(sx - h / 6 + tilt, sy + (h * 3) / 5, sx + h / 6 + tilt, sy + h, C_HELMET);
    fill_r(sx - h / 6 + 2 + tilt, sy + (h * 4) / 5, sx + h / 6 - 2 + tilt, sy + h - 2, C_TIRE);

    if (boost) {
        fill_r(sx - 7, sy + 1, sx - 2, sy + 5 + (g_tick & 3), C_FLAME);
        fill_r(sx + 2, sy + 1, sx + 7, sy + 5 + ((g_tick + 1) & 3), C_FLAME);
    }
}

static void render_frame(void)
{
    int x, y, sky_i, h_off, h1, h2, tile, tx, ty, row_s;
    long cos_a, sin_a, cam_z, p_dist, left_x, left_y, step_x, step_y, fx, fy;
    int mx, my;
    BYTE FAR *dst;
    BYTE FAR *tptr;
    int p_ord[MAX_PROPS + NUM_RIVALS];
    long p_dist_arr[MAX_PROPS + NUM_RIVALS];
    int total_p, i, j, idx, sx, sy, sh;

    cos_a = fx_cos(g_ang);
    sin_a = fx_sin(g_ang);

    /* Sky gradient + parallax hills + sun */
    h_off = -(g_ang >> 1);
    for (y = HORIZON_Y; y < FB_H; y++) {
        sky_i = ((y - HORIZON_Y) * 15) / (FB_H - HORIZON_Y);
        if (sky_i > 15) sky_i = 15;
        dst = g_fb + (DWORD)y * FB_W;
        for (x = 0; x < FB_W; x++) {
            h1 = HORIZON_Y + 14 + (g_sin[((x + h_off) >> 1) & 255] >> 9);
            h2 = HORIZON_Y + 6 + (g_sin[((x + h_off * 2) >> 1) & 255] >> 10);
            if (y < h2) dst[x] = C_HILL_NEAR;
            else if (y < h1) dst[x] = C_HILL_FAR;
            else dst[x] = (BYTE)(C_SKY_TOP + sky_i);
        }
    }
    /* Sun */
    {
        int sun_x, dx, dy;
        sun_x = ((200 + (g_ang >> 1)) & 511) - 60;
        for (dy = -10; dy <= 10; dy++) {
            for (dx = -10; dx <= 10; dx++) {
                if (dx * dx + dy * dy <= 90) draw_px(sun_x + dx, HORIZON_Y + 46 + dy, C_SUN);
            }
        }
    }
    /* Clouds */
    for (i = 0; i < 4; i++) {
        int cx;
        cx = ((i * 96 + (g_ang >> 1)) & 511) - 80;
        fill_r(cx, HORIZON_Y + 52 + (i & 1) * 8, cx + 38, HORIZON_Y + 60 + (i & 1) * 8, C_CLOUD);
        fill_r(cx + 8, HORIZON_Y + 60 + (i & 1) * 8, cx + 28, HORIZON_Y + 65 + (i & 1) * 8, C_CLOUD);
    }

    /* Mode-7 16.16 fixed-point ground scanlines (y = 0 bottom .. HORIZON_Y-1 horizon) */
    cam_z = 110L;
    for (y = 0; y < HORIZON_Y; y++) {
        row_s = HORIZON_Y - y;
        if (row_s < 1) row_s = 1;
        /* Distance in 16.16 fixed point */
        p_dist = (cam_z * 26000L) / (long)row_s;
        /* Left (-sin, +cos) to Right (+sin, -cos) across camera plane */
        step_x = fx_mul(sin_a, p_dist) / (FB_W / 2);
        step_y = fx_mul(-cos_a, p_dist) / (FB_W / 2);
        left_x = g_px + fx_mul(cos_a, p_dist) - step_x * (FB_W / 2);
        left_y = g_py + fx_mul(sin_a, p_dist) - step_y * (FB_W / 2);

        fx = left_x;
        fy = left_y;
        dst = g_fb + (DWORD)y * FB_W;

        for (x = 0; x < FB_W; x++) {
            mx = (int)(fx >> FX_SHIFT);
            my = (int)(fy >> FX_SHIFT);
            if (mx < 0 || mx >= MAP_SZ || my < 0 || my >= MAP_SZ) {
                tile = T_WATER;
            } else {
                tile = g_map[my * MAP_SZ + mx];
            }
            tx = (int)((fx >> 12) & 15);
            ty = (int)((fy >> 12) & 15);
            tptr = g_tex + (DWORD)tile * (TILE_SZ * TILE_SZ);
            dst[x] = tptr[(ty << 4) + tx];
            fx += step_x;
            fy += step_y;
        }
    }

    /* Project & depth-sort props + rival karts */
    total_p = 0;
    for (i = 0; i < g_num_props; i++) {
        long rx, ry, fwd;
        rx = g_props[i].x - g_px;
        ry = g_props[i].y - g_py;
        fwd = fx_mul(rx, cos_a) + fx_mul(ry, sin_a);
        if (fwd > 40000L && fwd < 26L * FX_ONE) {
            p_ord[total_p] = i;
            p_dist_arr[total_p] = fwd;
            total_p++;
        }
    }
    for (i = 0; i < NUM_RIVALS; i++) {
        long rx, ry, fwd;
        rx = g_rivals[i].x - g_px;
        ry = g_rivals[i].y - g_py;
        fwd = fx_mul(rx, cos_a) + fx_mul(ry, sin_a);
        if (fwd > 40000L && fwd < 26L * FX_ONE) {
            p_ord[total_p] = 100 + i;
            p_dist_arr[total_p] = fwd;
            total_p++;
        }
    }
    for (i = 0; i < total_p; i++) {
        for (j = i + 1; j < total_p; j++) {
            if (p_dist_arr[j] > p_dist_arr[i]) {
                long td;
                int ti;
                td = p_dist_arr[i]; p_dist_arr[i] = p_dist_arr[j]; p_dist_arr[j] = td;
                ti = p_ord[i]; p_ord[i] = p_ord[j]; p_ord[j] = ti;
            }
        }
    }
    for (i = 0; i < total_p; i++) {
        long rx, ry, fwd, lat;
        idx = p_ord[i];
        if (idx < 100) {
            rx = g_props[idx].x - g_px;
            ry = g_props[idx].y - g_py;
        } else {
            rx = g_rivals[idx - 100].x - g_px;
            ry = g_rivals[idx - 100].y - g_py;
        }
        fwd = p_dist_arr[i];
        lat = fx_mul(rx, sin_a) + fx_mul(ry, -cos_a);
        sx = (int)((FB_W / 2) + (lat * (FB_W / 2)) / fwd);
        sy = HORIZON_Y - (int)((110L * 26000L) / fwd);
        if (sx < -40 || sx > FB_W + 40) continue;
        sh = (int)((26000L * 115L) / fwd);
        if (idx < 100) {
            if (g_props[idx].kind == 0) {
                if (sh > 64) sh = 64;
                draw_sprite_tree(sx, sy, sh);
            } else {
                fill_r(sx - 2, sy, sx + 2, sy + sh, C_CURB_RED);
                fill_r(sx - 2, sy + sh / 2, sx + 2, sy + sh / 2 + 4, C_WHITE);
            }
        } else {
            if (sh > 48) sh = 48;
            if (idx == 100) draw_sprite_kart(sx, sy, sh, C_KART_BLU, C_KART_BLU2, 0, 0);
            else draw_sprite_kart(sx, sy, sh, C_KART_GRN, C_KART_GRN2, 0, 0);
        }
    }

    /* Player kart bottom-center with drift tilt & sparks */
    {
        int tilt;
        tilt = 0;
        if (g_keys[VK_LEFT] || g_keys['A']) tilt = -3;
        else if (g_keys[VK_RIGHT] || g_keys['D']) tilt = 3;
        draw_sprite_kart(FB_W / 2, 16, 26, C_KART_RED, C_KART_RED2,
                         tilt + (g_drift_slip / 16), g_boost_tmr > 0);
        if (g_drift_chg > 4) {
            BYTE sc;
            sc = (BYTE)(g_drift_chg >= 20 ? C_FLAME : ((g_tick & 1) ? C_SPARK_YL : C_SPARK_OR));
            fill_r(FB_W / 2 - 24, 16, FB_W / 2 - 16, 22 + (g_tick & 3), sc);
            fill_r(FB_W / 2 + 16, 16, FB_W / 2 + 24, 22 + ((g_tick + 1) & 3), sc);
        }
    }

    /* Mini-map top-right */
    fill_r(FB_W - 60, FB_H - 60, FB_W - 4, FB_H - 4, C_BLACK);
    for (my = 0; my < MAP_SZ; my += 2) {
        for (mx = 0; mx < MAP_SZ; mx += 2) {
            tile = g_map[my * MAP_SZ + mx];
            if (tile == T_ROAD || tile == T_START || tile == T_BOOST) {
                draw_px(FB_W - 58 + (mx / 2) + 12, FB_H - 58 + (my / 2) + 12, C_ROAD_LINE);
            } else if (tile == T_WATER) {
                draw_px(FB_W - 58 + (mx / 2) + 12, FB_H - 58 + (my / 2) + 12, C_WATER_HI);
            }
        }
    }
    for (i = 0; i < NUM_RIVALS; i++) {
        mx = (int)(g_rivals[i].x >> FX_SHIFT) / 2;
        my = (int)(g_rivals[i].y >> FX_SHIFT) / 2;
        fill_r(FB_W - 58 + mx + 11, FB_H - 58 + my + 11,
               FB_W - 58 + mx + 14, FB_H - 58 + my + 14,
               (BYTE)(i == 0 ? C_KART_BLU : C_KART_GRN));
    }
    mx = (int)(g_px >> FX_SHIFT) / 2;
    my = (int)(g_py >> FX_SHIFT) / 2;
    fill_r(FB_W - 58 + mx + 10, FB_H - 58 + my + 10,
           FB_W - 58 + mx + 14, FB_H - 58 + my + 14, C_SPARK_YL);
}

static int parse_url(const char *url, char *host, int hmax, WORD *port, char *path, int pmax)
{
    const char *p;
    int i;
    p = url;
    if (strncmp(p, "https://", 8) == 0) p += 8;
    else if (strncmp(p, "http://", 7) == 0) p += 7;
    i = 0;
    while (*p && *p != ':' && *p != '/' && i < hmax - 1) host[i++] = *p++;
    host[i] = '\0';
    *port = 443;
    if (*p == ':') {
        p++;
        *port = 0;
        while (*p >= '0' && *p <= '9') {
            *port = (WORD)(*port * 10 + (*p - '0'));
            p++;
        }
    }
    i = 0;
    if (*p == '/') {
        while (*p && i < pmax - 1) path[i++] = *p++;
    } else {
        path[i++] = '/';
    }
    path[i] = '\0';
    return host[0] != '\0';
}

static int tls_send_cb(void *io, const BYTE *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, BYTE *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void post_leaderboard(void)
{
    char url[128], host[64], path[64], body[128], hdr[256];
    WORD port;
    BYTE ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    int r;

    save_local_score(g_elapsed_ms, g_best_lap_ms);
    GetWindowText(g_hEditUrl, url, sizeof(url));
    if (!parse_url(url, host, sizeof(host), &port, path, sizeof(path))) {
        lstrcpy(g_status, "Invalid URL - saved score to KART92.TXT");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    sprintf(body, "{\"game\":\"kart92\",\"time_ms\":%lu,\"best_lap_ms\":%lu,\"rank\":%d}",
            g_elapsed_ms, g_best_lap_ms, g_rank);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK || net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, port, 4000) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_status, "Offline (%s:%u) - saved to KART92.TXT", (LPSTR)host, port);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) != TLS92_OK) {
        wsprintf(g_status, "TLS fail: %s (saved locally)", (LPSTR)tls92_global_err());
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    sprintf(hdr,
            "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
            "Content-Length: %u\r\nConnection: close\r\n\r\n%s",
            path, host, (unsigned int)strlen(body), body);
    r = tls92_send(tls, (const BYTE *)hdr, (unsigned int)strlen(hdr));
    if (r >= 0) {
        wsprintf(g_status, "POSTed score (%lu.%02lus) via TLS 1.3!",
                 g_elapsed_ms / 1000L, (g_elapsed_ms % 1000L) / 10L);
    } else {
        wsprintf(g_status, "POST error: %s", (LPSTR)tls92_last_err(tls));
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    char hud[128];
    int mph, view_h;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFb = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)FB_W * FB_H);
        g_hMap = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)MAP_SZ * MAP_SZ);
        g_hTex = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)NUM_TILES * TILE_SZ * TILE_SZ);
        if (!g_hFb || !g_hMap || !g_hTex) {
            MessageBox(hWnd, "Out of memory!", "KART92", MB_ICONSTOP);
            return -1;
        }
        g_fb = (BYTE FAR *)GlobalLock(g_hFb);
        g_map = (BYTE FAR *)GlobalLock(g_hMap);
        g_tex = (BYTE FAR *)GlobalLock(g_hTex);
        init_trig();
        build_palette();
        build_tiles();
        build_track();
        reset_race();
        opl_init();
        render_frame();

        g_hEditUrl = CreateWindow("EDIT", "https://10.0.2.2:443/api/score",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            8, 408, 280, 22, hWnd, (HMENU)ID_EDIT_URL,
            (HINSTANCE)GetWindowWord(hWnd, GWW_HINSTANCE), NULL);
        g_hBtnPost = CreateWindow("BUTTON", "POST Score",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            296, 407, 100, 24, hWnd, (HMENU)ID_BTN_POST,
            (HINSTANCE)GetWindowWord(hWnd, GWW_HINSTANCE), NULL);
        g_hBtnRst = CreateWindow("BUTTON", "Restart",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            404, 407, 74, 24, hWnd, (HMENU)ID_BTN_RST,
            (HINSTANCE)GetWindowWord(hWnd, GWW_HINSTANCE), NULL);
        g_hBtnMute = CreateWindow("BUTTON", "Audio:ON",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            486, 407, 84, 24, hWnd, (HMENU)ID_BTN_MUTE,
            (HINSTANCE)GetWindowWord(hWnd, GWW_HINSTANCE), NULL);

        SetTimer(hWnd, 1, 50, NULL);
        return 0;

    case WM_COMMAND:
        if (LOWORD(wParam) == ID_BTN_POST) {
            post_leaderboard();
            SetFocus(hWnd);
        } else if (LOWORD(wParam) == ID_BTN_RST) {
            reset_race();
            SetFocus(hWnd);
        } else if (LOWORD(wParam) == ID_BTN_MUTE) {
            g_mute = !g_mute;
            if (g_mute) opl_silence();
            SetWindowText(g_hBtnMute, g_mute ? "Audio:OFF" : "Audio:ON");
            SetFocus(hWnd);
        }
        return 0;

    case WM_TIMER:
        update_sim();
        render_frame();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_KEYDOWN:
        if (wParam < 256) g_keys[wParam] = 1;
        if (wParam == 'M') {
            g_mute = !g_mute;
            if (g_mute) opl_silence();
            SetWindowText(g_hBtnMute, g_mute ? "Audio:OFF" : "Audio:ON");
        } else if (wParam == 'R') {
            reset_race();
        }
        return 0;

    case WM_KEYUP:
        if (wParam < 256) g_keys[wParam] = 0;
        return 0;

    case WM_KILLFOCUS:
        memset(g_keys, 0, sizeof(g_keys));
        return 0;

    case WM_LBUTTONDOWN:
        SetFocus(hWnd);
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        view_h = 400;
        StretchDIBits(hdc, 0, 0, rc.right, view_h, 0, 0, FB_W, FB_H,
                      g_fb, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 140));
        mph = (int)((g_speed * 150L) / 22000L);
        if (mph < 0) mph = -mph;
        wsprintf(hud, "POS %d/3  LAP %d/%d  %3d MPH  TIME %lu.%02lu%s",
                 g_rank, g_lap, TOTAL_LAPS, mph,
                 g_elapsed_ms / 1000L, (g_elapsed_ms % 1000L) / 10L,
                 (LPSTR)(g_boost_tmr > 0 ? "  BOOST!" : ""));
        TextOut(hdc, 10, 8, hud, lstrlen(hud));

        /* Clear bottom control strip text area */
        {
            RECT sr;
            HBRUSH br;
            sr.left = 0; sr.top = 400; sr.right = rc.right; sr.bottom = rc.bottom;
            br = CreateSolidBrush(RGB(26, 30, 40));
            FillRect(hdc, &sr, br);
            DeleteObject(br);
        }
        SetTextColor(hdc, RGB(180, 224, 255));
        TextOut(hdc, 10, 438, g_status, lstrlen(g_status));
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        opl_silence();
        if (g_fb) { GlobalUnlock(g_hFb); g_fb = NULL; }
        if (g_map) { GlobalUnlock(g_hMap); g_map = NULL; }
        if (g_tex) { GlobalUnlock(g_hTex); g_tex = NULL; }
        if (g_hFb) { GlobalFree(g_hFb); g_hFb = NULL; }
        if (g_hMap) { GlobalFree(g_hMap); g_hMap = NULL; }
        if (g_hTex) { GlobalFree(g_hTex); g_hTex = NULL; }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)hPrev;
    (void)lpCmd;

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Kart92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Kart92Class", "KART92 - Mode-7 16.16 Kart Racer (OPL3 + TLS92)",
                        WS_OVERLAPPEDWINDOW, 40, 24, 656, 492,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
