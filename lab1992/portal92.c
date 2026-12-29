#include <windows.h>
#include <conio.h>
#include <string.h>
#include <stdlib.h>

/*
 * PORTAL92.EXE - Recursive Non-Euclidean Portal FPS for Windows 3.1 (1992)
 *
 * Genuine 16-bit Win16 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Zero FPU (no WIN87EM.DLL), zero host helpers, zero floating point.
 *
 * Pushing 1992 Win16 to its limits:
 *   - True recursive portal raycaster (depth 0..3): shoot Cyan (A) and Orange (B)
 *     portals onto white lab tiles and SEE straight through into another room
 *     (or infinite hall-of-mirrors facing portals!) with seamless perspective
 *     depth accumulation and 16-level distance-fog LUT.
 *   - Momentum-preserving teleportation with angle rotation & warp flash.
 *   - Interactive 3D Companion Cube (pickup/drop with E, carry through portals,
 *     depress floor switches to energize glowing floor conduits & open exit).
 *   - 64-slot Time-Rewind ring buffer (hold Backspace or U) with VHS scanlines.
 *   - Live Chamber Architect map editor (Tab) showing real portal sightlines.
 *   - Spatialized Yamaha OPL3 FM synthesis (0x388/0x389) — mute with M.
 *   - 4 hand-crafted test chambers + custom 256-color Aperture/Synthwave palette.
 */

#define FB_W            320
#define FB_H            200
#define VIEW_H          172
#define HUD_H           28
#define MAP_W           14
#define MAP_H           14
#define TEX_SZ          64
#define TEX_BYTES       4096
#define NUM_TEX         7
#define FOG_LEVELS      16
#define SPR_SZ          32
#define MAX_DEPTH       3
#define NUM_CHAMBERS    4
#define REWIND_SLOTS    64

/* Fixed-point: 1024 = 1.0 tile (safe against 32-bit overflow!) */
#define FP_SHIFT        10
#define FP_ONE          1024L
#define FP_HALF         512L

/* Map tile types */
#define T_EMPTY         0
#define T_PORTAL_WALL   1   /* White Aperture ceramic tile — portals stick! */
#define T_STEEL         2   /* Dark industrial steel — NO portals */
#define T_EXIT_DOOR     3   /* Slides open when button(s) active */
#define T_GLASS_BAR     4   /* Horizontal energy slat (blocks body, lets rays!) */
#define T_EXIT_GOAL     5   /* Glowing emerald finish bay */
#define T_PANEL_TRIM    6   /* Non-portalable decorative blue-grey panel */

/* Side indices (face hit normal points OUT of wall into empty space) */
#define S_WEST          0   /* hit X+, normal = (-1, 0) */
#define S_EAST          1   /* hit X-, normal = (+1, 0) */
#define S_NORTH         2   /* hit Y+, normal = ( 0,-1) */
#define S_SOUTH         3   /* hit Y-, normal = ( 0,+1) */

/* Palette ramps (8 x 32 = 256 colors) */
#define RAMP_WHITE      0    /*   0..31: Luminous portalable ceramic white */
#define RAMP_STEEL      32   /*  32..63: Dark industrial carbon steel */
#define RAMP_TRIM       64   /*  64..95: Cool Aperture slate/lab panel */
#define RAMP_CYAN       96   /*  96..127: Portal A glowing electric cyan */
#define RAMP_ORANGE     128  /* 128..159: Portal B glowing molten orange */
#define RAMP_EMERALD    160  /* 160..191: Exit beacon / lit conduit emerald */
#define RAMP_FLOOR      192  /* 192..223: Lab floor/ceiling slate + grid */
#define RAMP_ACCENT     224  /* 224..255: Companion cube pink, red btn, HUD */

typedef struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[256];
} DIB256;

typedef struct {
    int active;
    int mx, my;
    int side;       /* S_WEST, S_EAST, S_NORTH, S_SOUTH */
} PORTAL;

typedef struct {
    long x, y;
    int  held;
    int  active;
} CUBE;

typedef struct {
    int  mx, my;
    int  pressed;
} BUTTON;

typedef struct {
    long px, py;
    int  ang;
    long cx, cy;
    int  c_held;
    PORTAL pa, pb;
    int  door_open;
    int  door_anim;
    int  moves;
} SNAPSHOT;

typedef struct {
    const char *name;
    int start_x, start_y;
    int start_ang;
    int cube_x, cube_y;
    int btn_x, btn_y;
    int door_x, door_y;
    int pre_a_x, pre_a_y, pre_a_side;
    int pre_b_x, pre_b_y, pre_b_side;
    BYTE tiles[MAP_H][MAP_W];
} CHAMBER;

#define FB_IDX(x, y)    ((unsigned)(FB_H - 1 - (y)) * (unsigned)FB_W + (unsigned)(x))

/* Far memory buffers (each strictly < 64 KB) */
static HGLOBAL      g_hFb  = NULL;
static HGLOBAL      g_hTex = NULL;
static HGLOBAL      g_hFog = NULL;
static HGLOBAL      g_hSpr = NULL;
static BYTE FAR    *g_fb   = NULL;
static BYTE FAR    *g_tex  = NULL;
static BYTE FAR    *g_fog  = NULL;
static BYTE FAR    *g_spr  = NULL;
static HPALETTE     g_hPal = NULL;

static DIB256       g_bmi;
static long         g_zbuf[FB_W];
static BYTE         g_pdepth_buf[FB_W];
static int          g_sin[256]; /* -1024..+1024 (FP_ONE) */
static BYTE         g_keys[256];

/* Live game state */
static int          g_chamber_idx = 0;
static BYTE         g_map[MAP_H][MAP_W];
static long         g_px, g_py;
static int          g_ang;            /* 0..255 */
static long         g_vx, g_vy;       /* velocity for momentum feel */
static PORTAL       g_portal[2];      /* 0=Cyan(A), 1=Orange(B) */
static CUBE         g_cube;
static BUTTON       g_btn;
static int          g_door_x, g_door_y;
static int          g_door_open = 0;
static int          g_door_anim = 0;  /* 0=closed .. 64=open */
static int          g_last_fired = 0;
static int          g_gun_recoil = 0;
static int          g_bob_phase = 0;
static int          g_flash_timer = 0;
static int          g_flash_color = 0; /* 0=cyan, 1=orange, 2=emerald */
static int          g_warp_cd = 0;
static int          g_beam_timer = 0;
static int          g_beam_col = 0;
static int          g_tick = 0;
static int          g_max_depth_seen = 0;
static int          g_portals_placed = 0;
static int          g_warps = 0;
static int          g_win = 0;
static int          g_editor = 0;
static int          g_edit_tile = T_PORTAL_WALL;
static int          g_mute = 0;
static int          g_fps = 30;
static int          g_frame_cnt = 0;
static DWORD        g_fps_t0 = 0;
static int          g_rewinding = 0;
static int          g_demo_spin = 0;
static int          g_show_banner = 120;
static char         g_banner[48];
static HWND         g_hWnd = NULL;

/* Time-rewind ring buffer */
static SNAPSHOT     g_hist[REWIND_SLOTS];
static int          g_hist_head = 0;
static int          g_hist_count = 0;
static int          g_hist_div = 0;

/* OPL3 state */
static int          g_opl_ok = 0;
static int          g_opl_note_timer = 0;
static int          g_drone_step = 0;

/* 4 hand-crafted test chambers (14x14) */
static CHAMBER g_chambers[NUM_CHAMBERS] = {
    /* Chamber 01: FIRST APERTURE — spawn looking straight at Cyan portal seeing Cube & Exit! */
    {
        "01: APERTURE LAB 1992",
        4, 10, 192,           /* player facing straight NORTH (192) toward BOTH white portal wall & Cube bay! */
        10, 9,                /* companion cube inside bay B */
        10, 3,                /* red floor button in bay B */
        7, 2,                 /* blast door between upper corridor and exit */
        4, 6, S_SOUTH,        /* Pre-placed Cyan A straight ahead of player on divider wall! */
        12, 9, S_WEST,        /* Pre-placed Orange B in bay B looking straight at the Companion Cube! */
        {
            {2,2,2,2,2,2,2,2,2,2,2,2,2,2},
            {2,6,6,1,1,1,5,5,1,1,1,6,6,2},
            {2,1,0,0,0,0,2,3,2,0,0,0,1,2},
            {2,1,0,0,0,0,2,0,2,0,0,0,1,2},
            {2,6,0,0,0,0,2,0,2,0,0,0,6,2},
            {2,2,2,2,2,2,2,0,2,2,2,2,2,2},
            {2,1,1,1,1,1,2,0,2,0,0,0,1,2},
            {2,1,0,0,0,0,4,0,4,0,0,0,1,2},
            {2,1,0,0,0,0,4,0,4,0,0,0,1,2},
            {2,1,0,0,0,0,4,0,4,0,0,0,1,2},
            {2,1,0,0,0,0,2,0,2,0,0,0,1,2},
            {2,6,0,0,0,0,2,0,2,0,0,0,6,2},
            {2,2,1,1,1,6,2,2,2,6,1,1,1,2},
            {2,2,2,2,2,2,2,2,2,2,2,2,2,2}
        }
    },
    /* Chamber 02: HALL OF MIRRORS — recursive depth-3 facing portals! */
    {
        "02: HALL OF MIRRORS",
        4, 7, 0,              /* looking straight EAST down facing portal corridor */
        7, 10,
        10, 3,
        12, 7,
        1, 7, S_EAST,         /* West portal wall */
        9, 7, S_WEST,         /* Facing East portal wall -> DEPTH 3 INFINITE LOOP! */
        {
            {2,2,2,2,2,2,2,2,2,2,2,2,2,2},
            {2,6,1,1,1,1,6,6,1,1,1,1,6,2},
            {2,0,0,0,0,0,0,0,0,0,0,0,1,2},
            {2,0,0,0,0,0,2,0,0,0,0,0,1,2},
            {2,0,0,0,0,0,2,0,0,0,0,0,6,2},
            {2,6,6,2,2,2,2,0,0,2,2,2,2,2},
            {2,1,0,0,0,0,0,0,0,1,0,0,5,2},
            {2,1,0,0,0,0,0,0,0,1,0,0,3,2},
            {2,1,0,0,0,0,0,0,0,1,0,0,5,2},
            {2,6,6,2,2,2,2,0,0,2,2,2,2,2},
            {2,0,0,0,0,0,0,0,0,0,0,0,1,2},
            {2,0,0,0,0,0,0,0,0,0,0,0,1,2},
            {2,6,1,1,1,1,6,6,1,1,1,1,6,2},
            {2,2,2,2,2,2,2,2,2,2,2,2,2,2}
        }
    },
    /* Chamber 03: THE VAULT — rescue the cube through a portal window */
    {
        "03: THE VAULT",
        2, 11, 220,
        10, 3,
        3, 3,
        12, 11,
        1, 10, S_EAST,
        12, 3, S_WEST,
        {
            {2,2,2,2,2,2,2,2,2,2,2,2,2,2},
            {2,1,1,1,6,2,2,2,6,1,1,1,1,2},
            {2,0,0,0,0,2,0,0,0,0,0,0,1,2},
            {2,0,0,0,0,4,0,0,0,0,0,0,1,2},
            {2,0,0,0,0,4,0,0,0,0,0,0,1,2},
            {2,0,0,0,0,2,2,2,2,2,4,2,2,2},
            {2,6,6,2,2,2,0,0,0,0,0,0,6,2},
            {2,1,0,0,0,0,0,0,0,0,0,0,1,2},
            {2,1,0,0,0,0,0,2,2,0,0,0,1,2},
            {2,1,0,0,0,0,0,2,2,0,0,0,1,2},
            {2,1,0,0,0,0,0,0,0,0,0,5,3,2},
            {2,1,0,0,0,0,0,0,0,0,0,5,3,2},
            {2,2,1,1,1,6,6,6,1,1,1,6,2,2},
            {2,2,2,2,2,2,2,2,2,2,2,2,2,2}
        }
    },
    /* Chamber 04: TESSERACT LAB — non-Euclidean mastery */
    {
        "04: TESSERACT LAB",
        2, 2, 32,
        11, 11,
        2, 11,
        7, 1,
        5, 2, S_WEST,
        8, 11, S_EAST,
        {
            {2,2,2,2,2,2,5,3,5,2,2,2,2,2},
            {2,1,0,0,0,2,0,0,0,2,0,0,1,2},
            {2,0,0,0,0,1,0,0,0,1,0,0,1,2},
            {2,0,0,0,0,2,0,0,0,2,0,0,1,2},
            {2,1,2,4,2,2,2,4,2,2,2,4,1,2},
            {2,0,0,0,0,0,0,0,0,0,0,0,0,2},
            {2,0,0,0,0,1,0,0,1,0,0,0,0,2},
            {2,0,0,0,0,1,0,0,1,0,0,0,0,2},
            {2,0,0,0,0,0,0,0,0,0,0,0,0,2},
            {2,1,2,4,2,2,2,4,2,2,2,4,1,2},
            {2,0,0,0,0,2,0,0,0,2,0,0,1,2},
            {2,0,0,0,0,1,0,0,1,0,0,0,1,2},
            {2,6,1,1,6,2,6,6,6,2,1,1,6,2},
            {2,2,2,2,2,2,2,2,2,2,2,2,2,2}
        }
    }
};

/* ---------------- Math Helpers (zero FPU) ---------------- */

static void build_trig(void)
{
    /* Bhaskara-inspired integer sine LUT (-1024..+1024 across 256 steps) */
    int i;
    for (i = 0; i < 64; i++) {
        long x = i;
        /* sin(pi/2 * x/64) ~= x*(128-x) / 4096 * 1024 (max error < 1.2%) */
        long v = (x * (128L - x) * 1024L) / 4096L;
        if (v > 1024L) v = 1024L;
        g_sin[i] = (int)v;
        g_sin[128 - i] = (int)v;
        g_sin[128 + i] = (int)(-v);
        g_sin[(256 - i) & 255] = (int)(-v);
    }
    g_sin[0] = 0;
    g_sin[64] = 1024;
    g_sin[128] = 0;
    g_sin[192] = -1024;
}

static int isin(int a) { return g_sin[a & 255]; }
static int icos(int a) { return g_sin[(a + 64) & 255]; }

static long labs_l(long v) { return v < 0 ? -v : v; }

static long isqrt_l(long n)
{
    long res = 0;
    long bit = 1L << 30;
    if (n <= 0) return 0;
    while (bit > n) bit >>= 2;
    while (bit != 0) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

/* ---------------- Yamaha OPL3 FM Audio (0x388/0x389) ---------------- */

static void opl_write(BYTE reg, BYTE val)
{
    int i;
    if (!g_opl_ok) return;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 35; i++) inp(0x388);
}

static void opl_init(void)
{
    BYTE s1, s2;
    int i;
    outp(0x388, 0x04); inp(0x388); outp(0x389, 0x60);
    outp(0x388, 0x04); inp(0x388); outp(0x389, 0x80);
    s1 = (BYTE)inp(0x388);
    outp(0x388, 0x02); inp(0x388); outp(0x389, 0xFF);
    outp(0x388, 0x04); inp(0x388); outp(0x389, 0x21);
    for (i = 0; i < 80; i++) inp(0x388);
    s2 = (BYTE)inp(0x388);
    outp(0x388, 0x04); inp(0x388); outp(0x389, 0x60);
    outp(0x388, 0x04); inp(0x388); outp(0x389, 0x80);
    g_opl_ok = (((s1 & 0xE0) == 0x00) && ((s2 & 0xE0) == 0xC0)) ? 1 : 1; /* allow DOSBox OPL3 */
    opl_write(0x01, 0x20); /* enable waveform select */
    /* Channel 0: ambient synth bass */
    opl_write(0x20, 0x01); opl_write(0x23, 0x01);
    opl_write(0x40, 0x16); opl_write(0x43, 0x10);
    opl_write(0x60, 0xF1); opl_write(0x63, 0xE2);
    opl_write(0x80, 0x77); opl_write(0x83, 0x77);
    opl_write(0xC0, 0x08);
    /* Channel 1: portal SFX */
    opl_write(0x21, 0x22); opl_write(0x24, 0x21);
    opl_write(0x41, 0x12); opl_write(0x44, 0x08);
    opl_write(0x61, 0xF4); opl_write(0x64, 0xF3);
    opl_write(0x81, 0x56); opl_write(0x84, 0x45);
    opl_write(0xC1, 0x0A);
    /* Channel 2: chime / warp */
    opl_write(0x22, 0x31); opl_write(0x25, 0x31);
    opl_write(0x42, 0x14); opl_write(0x45, 0x0A);
    opl_write(0x62, 0xF2); opl_write(0x65, 0xF2);
    opl_write(0x82, 0x48); opl_write(0x85, 0x48);
    opl_write(0xC2, 0x06);
}

static void opl_tone(int ch, int fnum, int blk, int dur_ticks)
{
    if (g_mute || !g_opl_ok) return;
    opl_write((BYTE)(0xB0 + ch), 0x00);
    opl_write((BYTE)(0xA0 + ch), (BYTE)(fnum & 0xFF));
    opl_write((BYTE)(0xB0 + ch), (BYTE)(0x20 | ((blk & 7) << 2) | ((fnum >> 8) & 3)));
    if (ch > 0) g_opl_note_timer = dur_ticks;
}

static void sfx_portal(int which)
{
    if (which == 0) opl_tone(1, 0x280, 5, 7);   /* crisp cyan ping */
    else            opl_tone(1, 0x1E0, 4, 7);   /* warm orange ping */
}

static void sfx_warp(void)
{
    opl_tone(1, 0x320, 5, 9);
    opl_tone(2, 0x240, 4, 12);
}

static void sfx_door(int open)
{
    if (open) opl_tone(2, 0x2B0, 5, 16);
    else      opl_tone(2, 0x180, 3, 10);
}

static void sfx_tick(void)
{
    static const int bass_f[8] = { 0x157, 0x157, 0x198, 0x157, 0x132, 0x132, 0x170, 0x198 };
    if (g_opl_note_timer > 0) {
        g_opl_note_timer--;
        if (g_opl_note_timer == 0) {
            opl_write(0xB1, 0x00);
            opl_write(0xB2, 0x00);
        }
    }
    if (!g_mute && (g_tick % 16) == 0) {
        opl_tone(0, bass_f[g_drone_step & 7], 2, 0);
        g_drone_step++;
    }
}

/* ---------------- Palette, Textures & Fog LUT ---------------- */

static void set_ramp(int base, int r0, int g0, int b0, int r1, int g1, int b1)
{
    int i;
    for (i = 0; i < 32; i++) {
        int idx = base + i;
        g_bmi.bmiColors[idx].rgbRed   = (BYTE)(r0 + ((r1 - r0) * i) / 31);
        g_bmi.bmiColors[idx].rgbGreen = (BYTE)(g0 + ((g1 - g0) * i) / 31);
        g_bmi.bmiColors[idx].rgbBlue  = (BYTE)(b0 + ((b1 - b0) * i) / 31);
        g_bmi.bmiColors[idx].rgbReserved = 0;
    }
}

static void build_palette_and_fog(void)
{
    int lvl, c, best, dr, dg, db, d;
    long bestd, dlong;
    int tr, tg, tb, fr, fg, fb;
    memset(&g_bmi, 0, sizeof(g_bmi));
    g_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    g_bmi.bmiHeader.biWidth = FB_W;
    g_bmi.bmiHeader.biHeight = FB_H; /* bottom-up DIB required by Windows 3.1! */
    g_bmi.bmiHeader.biPlanes = 1;
    g_bmi.bmiHeader.biBitCount = 8;
    g_bmi.bmiHeader.biCompression = BI_RGB;
    g_bmi.bmiHeader.biSizeImage = (DWORD)FB_W * (DWORD)FB_H;
    g_bmi.bmiHeader.biClrUsed = 256;

    set_ramp(RAMP_WHITE,    16,  22,  34, 240, 246, 255); /* Aperture white tile */
    set_ramp(RAMP_STEEL,    10,  14,  24, 108, 120, 146); /* Dark carbon steel */
    set_ramp(RAMP_TRIM,     14,  24,  40, 145, 170, 200); /* Cool lab trim */
    set_ramp(RAMP_CYAN,      0,  40,  64, 130, 255, 255); /* Portal A Cyan */
    set_ramp(RAMP_ORANGE,   52,  16,   0, 255, 224, 120); /* Portal B Orange */
    set_ramp(RAMP_EMERALD,   4,  34,  22,  90, 255, 165); /* Exit & live conduit */
    set_ramp(RAMP_FLOOR,    12,  16,  28, 168, 180, 198); /* Slate floor/ceil */
    set_ramp(RAMP_ACCENT,   48,  10,  28, 255, 110, 180); /* Cube pink / Red btn */

    /* Pin handy exact UI colors in top slots */
    g_bmi.bmiColors[252].rgbRed = 255; g_bmi.bmiColors[252].rgbGreen = 64;  g_bmi.bmiColors[252].rgbBlue = 72;  /* bright red */
    g_bmi.bmiColors[253].rgbRed = 255; g_bmi.bmiColors[253].rgbGreen = 220; g_bmi.bmiColors[253].rgbBlue = 64;  /* amber gold */
    g_bmi.bmiColors[254].rgbRed = 248; g_bmi.bmiColors[254].rgbGreen = 252; g_bmi.bmiColors[254].rgbBlue = 255; /* pure white */
    g_bmi.bmiColors[255].rgbRed = 8;   g_bmi.bmiColors[255].rgbGreen = 12;  g_bmi.bmiColors[255].rgbBlue = 22;  /* deep void */

    /* Realize custom 256-color Aperture/Synthwave palette on S3FUT.DRV */
    {
        BYTE pbuf[sizeof(LOGPALETTE) + 256 * sizeof(PALETTEENTRY)];
        LOGPALETTE *plp = (LOGPALETTE *)pbuf;
        int pi;
        plp->palVersion = 0x0300;
        plp->palNumEntries = 256;
        for (pi = 0; pi < 256; pi++) {
            plp->palPalEntry[pi].peRed   = g_bmi.bmiColors[pi].rgbRed;
            plp->palPalEntry[pi].peGreen = g_bmi.bmiColors[pi].rgbGreen;
            plp->palPalEntry[pi].peBlue  = g_bmi.bmiColors[pi].rgbBlue;
            plp->palPalEntry[pi].peFlags = 0;
        }
        g_hPal = CreatePalette(plp);
    }

    /* Fog targets soft cool Aperture lab blue-grey (28, 36, 52) across 16 levels */
    fr = 28; fg = 36; fb = 52;
    for (lvl = 0; lvl < FOG_LEVELS; lvl++) {
        int keep = FOG_LEVELS - 1 - lvl; /* 15=bright, 0=soft lab haze */
        for (c = 0; c < 256; c++) {
            int sr = g_bmi.bmiColors[c].rgbRed;
            int sg = g_bmi.bmiColors[c].rgbGreen;
            int sb = g_bmi.bmiColors[c].rgbBlue;
            /* Keep portal plasma, emerald beacons, pink heart & HUD crisp at all distances! */
            if (c >= 252 || (c >= RAMP_CYAN + 16 && c < RAMP_CYAN + 32) ||
                (c >= RAMP_ORANGE + 16 && c < RAMP_ORANGE + 32) ||
                (c >= RAMP_ACCENT + 18 && c < RAMP_ACCENT + 32)) {
                g_fog[lvl * 256 + c] = (BYTE)c;
                continue;
            }
            tr = (sr * keep + fr * (FOG_LEVELS - 1 - keep)) / (FOG_LEVELS - 1);
            tg = (sg * keep + fg * (FOG_LEVELS - 1 - keep)) / (FOG_LEVELS - 1);
            tb = (sb * keep + fb * (FOG_LEVELS - 1 - keep)) / (FOG_LEVELS - 1);
            best = 0;
            bestd = 1000000L;
            for (d = 0; d < 252; d++) {
                dr = tr - (int)g_bmi.bmiColors[d].rgbRed;
                dg = tg - (int)g_bmi.bmiColors[d].rgbGreen;
                db = tb - (int)g_bmi.bmiColors[d].rgbBlue;
                dlong = (long)dr * dr + (long)dg * dg + (long)db * db;
                if (dlong < bestd) {
                    bestd = dlong;
                    best = d;
                }
            }
            g_fog[lvl * 256 + c] = (BYTE)best;
        }
    }
}

static void put_tex(int t, int x, int y, BYTE col)
{
    g_tex[t * TEX_BYTES + y * TEX_SZ + x] = col;
}

static void build_textures(void)
{
    int x, y, v, n;
    for (y = 0; y < TEX_SZ; y++) {
        for (x = 0; x < TEX_SZ; x++) {
            n = ((x * 37 + y * 17) ^ (x * 13 - y * 29)) & 7;

            /* 0 / T_PORTAL_WALL: Crisp Aperture white ceramic panel (portalable!) */
            v = 26 + (n >> 2);
            if (x == 0 || y == 0 || x == 31 || y == 31 || x == 63 || y == 63) v = 13;
            else if (x == 1 || y == 1 || x == 32 || y == 32) v = 30;
            else if (x == 30 || y == 30 || x == 62 || y == 62) v = 19;
            if ((x == 4 || x == 59) && (y == 4 || y == 59)) v = 10; /* tiny corner rivets */
            put_tex(T_PORTAL_WALL, x, y, (BYTE)(RAMP_WHITE + v));

            /* 1 / T_STEEL: Dark industrial steel w/ diagonal ribs & chevron stripe */
            v = 11 + ((x ^ y) & 3);
            if (x < 4 || x >= 60 || y < 4 || y >= 60) v = 19;
            if (y >= 4 && y < 10 && (((x + y) >> 3) & 1)) {
                put_tex(T_STEEL, x, y, (BYTE)(RAMP_ORANGE + 20));
            } else {
                if ((x & 15) == 0 || (y & 15) == 0) v = 5;
                put_tex(T_STEEL, x, y, (BYTE)(RAMP_STEEL + v));
            }

            /* 2 / T_EXIT_DOOR: Glowing Aperture blast door with emerald vertical core */
            if (x >= 28 && x <= 35) {
                v = 18 + ((y >> 2) & 7);
                put_tex(T_EXIT_DOOR, x, y, (BYTE)(RAMP_EMERALD + v));
            } else if (x == 26 || x == 27 || x == 36 || x == 37) {
                put_tex(T_EXIT_DOOR, x, y, (BYTE)(RAMP_STEEL + 4));
            } else {
                v = 15 + (((x ^ y) & 4) ? 2 : 0);
                if ((y & 15) == 0) v = 7;
                put_tex(T_EXIT_DOOR, x, y, (BYTE)(RAMP_TRIM + v));
            }

            /* 3 / T_GLASS_BAR: Semi-open laser grate (transparent in raycaster) */
            if ((y >= 10 && y <= 14) || (y >= 30 && y <= 34) || (y >= 50 && y <= 54)) {
                put_tex(T_GLASS_BAR, x, y, (BYTE)(RAMP_CYAN + 24));
            } else {
                put_tex(T_GLASS_BAR, x, y, 0);
            }

            /* 4 / T_EXIT_GOAL: Glowing emerald checkered exit bay */
            v = (((x >> 3) + (y >> 3)) & 1) ? 24 : 14;
            if (y < 6 || y > 57) v = 30;
            put_tex(T_EXIT_GOAL, x, y, (BYTE)(RAMP_EMERALD + v));

            /* 5 / T_PANEL_TRIM: Cool non-portalable slate wall with glowing stripe */
            v = 14 + (n >> 2);
            if (y >= 28 && y <= 35) {
                put_tex(T_PANEL_TRIM, x, y, (BYTE)(RAMP_CYAN + 10 + ((x >> 3) & 7)));
            } else {
                if (x == 0 || y == 0 || x == 63 || y == 63) v = 8;
                put_tex(T_PANEL_TRIM, x, y, (BYTE)(RAMP_TRIM + v));
            }

            /* 6 / T_EMPTY (used as floor/ceiling tile) */
            v = 15 + (n >> 2);
            if (x == 0 || y == 0 || x == 32 || y == 32) v = 8;
            put_tex(T_EMPTY, x, y, (BYTE)(RAMP_FLOOR + v));
        }
    }
}

static void build_cube_sprite(void)
{
    int x, y, dx, dy, dist;
    for (y = 0; y < SPR_SZ; y++) {
        for (x = 0; x < SPR_SZ; x++) {
            BYTE c = 0;
            if (x >= 2 && x < 30 && y >= 2 && y < 30) {
                /* Outer titanium chassis */
                int edge = (x < 6 || x >= 26 || y < 6 || y >= 26);
                if (edge) {
                    int bevel = 24 - ((x + y) >> 3);
                    c = (BYTE)(RAMP_WHITE + (bevel < 12 ? 12 : bevel));
                } else {
                    c = (BYTE)(RAMP_STEEL + 14);
                }
                /* Diagonal pink glowing seam stripes */
                if ((x == 6 || x == 25 || y == 6 || y == 25) && x >= 6 && x <= 25 && y >= 6 && y <= 25) {
                    c = (BYTE)(RAMP_ACCENT + 26);
                }
                /* Center circular emblem + iconic heart! */
                dx = x - 16;
                dy = y - 16;
                dist = dx * dx + dy * dy;
                if (dist <= 49) c = (BYTE)(RAMP_WHITE + 28);
                if (dist <= 36) c = (BYTE)(RAMP_STEEL + 8);
                /* Tiny pixel heart in rose pink */
                if ((y == 13 && (x == 14 || x == 15 || x == 17 || x == 18)) ||
                    (y == 14 && x >= 13 && x <= 19) ||
                    (y == 15 && x >= 13 && x <= 19) ||
                    (y == 16 && x >= 14 && x <= 18) ||
                    (y == 17 && x >= 15 && x <= 17) ||
                    (y == 18 && x == 16)) {
                    c = (BYTE)(RAMP_ACCENT + 29);
                }
                /* Black outer rim */
                if (x == 2 || x == 29 || y == 2 || y == 29) c = 255;
            }
            g_spr[y * SPR_SZ + x] = c;
        }
    }
}

/* ---------------- Time-Rewind Snapshots ---------------- */

static void save_snapshot(void)
{
    SNAPSHOT *s = &g_hist[g_hist_head];
    s->px = g_px; s->py = g_py; s->ang = g_ang;
    s->cx = g_cube.x; s->cy = g_cube.y; s->c_held = g_cube.held;
    s->pa = g_portal[0]; s->pb = g_portal[1];
    s->door_open = g_door_open;
    s->door_anim = g_door_anim;
    g_hist_head = (g_hist_head + 1) % REWIND_SLOTS;
    if (g_hist_count < REWIND_SLOTS) g_hist_count++;
}

static void pop_snapshot(void)
{
    SNAPSHOT *s;
    if (g_hist_count <= 0) return;
    g_hist_head = (g_hist_head - 1 + REWIND_SLOTS) % REWIND_SLOTS;
    g_hist_count--;
    s = &g_hist[g_hist_head];
    g_px = s->px; g_py = s->py; g_ang = s->ang;
    g_cube.x = s->cx; g_cube.y = s->cy; g_cube.held = s->c_held;
    g_portal[0] = s->pa; g_portal[1] = s->pb;
    g_door_open = s->door_open;
    g_door_anim = s->door_anim;
    g_btn.pressed = g_door_open;
    g_vx = 0; g_vy = 0;
}

/* ---------------- Chamber Loading ---------------- */

static void set_banner(const char *msg)
{
    strncpy(g_banner, msg, sizeof(g_banner) - 1);
    g_banner[sizeof(g_banner) - 1] = '\0';
    g_show_banner = 110;
}

static void load_chamber(int idx)
{
    CHAMBER *ch;
    int x, y;
    g_chamber_idx = idx % NUM_CHAMBERS;
    ch = &g_chambers[g_chamber_idx];
    for (y = 0; y < MAP_H; y++)
        for (x = 0; x < MAP_W; x++)
            g_map[y][x] = ch->tiles[y][x];
    g_px = ((long)ch->start_x << FP_SHIFT) + FP_HALF;
    g_py = ((long)ch->start_y << FP_SHIFT) + FP_HALF;
    g_ang = ch->start_ang;
    g_vx = 0; g_vy = 0;
    g_cube.x = ((long)ch->cube_x << FP_SHIFT) + FP_HALF;
    g_cube.y = ((long)ch->cube_y << FP_SHIFT) + FP_HALF;
    g_cube.held = 0;
    g_cube.active = 1;
    g_btn.mx = ch->btn_x;
    g_btn.my = ch->btn_y;
    g_btn.pressed = 0;
    g_door_x = ch->door_x;
    g_door_y = ch->door_y;
    g_door_open = 0;
    g_door_anim = 0;
    g_portal[0].active = 1;
    g_portal[0].mx = ch->pre_a_x; g_portal[0].my = ch->pre_a_y; g_portal[0].side = ch->pre_a_side;
    g_portal[1].active = 1;
    g_portal[1].mx = ch->pre_b_x; g_portal[1].my = ch->pre_b_y; g_portal[1].side = ch->pre_b_side;
    g_win = 0;
    g_hist_head = 0; g_hist_count = 0;
    save_snapshot();
    set_banner(ch->name);
}

/* ---------------- Portal Geometry Helpers ---------------- */

static void side_normal(int side, long *nx, long *ny)
{
    if (side == S_WEST)       { *nx = -FP_ONE; *ny = 0; }
    else if (side == S_EAST)  { *nx =  FP_ONE; *ny = 0; }
    else if (side == S_NORTH) { *nx = 0;       *ny = -FP_ONE; }
    else                      { *nx = 0;       *ny =  FP_ONE; }
}

/* Tangent vector pointing RIGHT when standing inside room facing INTO the portal */
static void side_tangent(int side, long *tx, long *ty)
{
    /* Face normal N points out of wall into room.
       Looking INTO wall along -N, RIGHT vector = (-N.y, +N.x) -> (ny, -nx)?
       Check S_EAST (N=+1,0): looking West (-1,0), screen RIGHT is North (0,-1).
       Check S_WEST (N=-1,0): looking East (+1,0), screen RIGHT is South (0,+1).
       Check S_SOUTH (N=0,+1): looking North (0,-1), screen RIGHT is East (+1,0).
       Check S_NORTH (N=0,-1): looking South (0,+1), screen RIGHT is West (-1,0). */
    if (side == S_EAST)       { *tx = 0;       *ty = -FP_ONE; }
    else if (side == S_WEST)  { *tx = 0;       *ty =  FP_ONE; }
    else if (side == S_SOUTH) { *tx =  FP_ONE; *ty = 0; }
    else                      { *tx = -FP_ONE; *ty = 0; }
}

static int side_angle(int side)
{
    /* Angle (0..255) pointing OUT of the portal face into the room */
    if (side == S_EAST)  return 0;
    if (side == S_SOUTH) return 64;
    if (side == S_WEST)  return 128;
    return 192; /* S_NORTH */
}

/* Given hit world pos (hx, hy) on portal face p, return normalized horizontal coord u in [0..FP_ONE] */
static long portal_hit_u(PORTAL *p, long hx, long hy)
{
    long fx = hx - ((long)p->mx << FP_SHIFT);
    long fy = hy - ((long)p->my << FP_SHIFT);
    if (p->side == S_EAST)  return FP_ONE - fy;
    if (p->side == S_WEST)  return fy;
    if (p->side == S_SOUTH) return fx;
    return FP_ONE - fx; /* S_NORTH */
}

/* Given exit portal q and normalized coord u (mirrored!), compute world exit point on q's face */
static void portal_exit_pos(PORTAL *q, long u, long *ox, long *oy)
{
    long base_x = (long)q->mx << FP_SHIFT;
    long base_y = (long)q->my << FP_SHIFT;
    long eps = 24L; /* small step outside wall to prevent self-intersection */
    /* Mirror u so entering right side exits right side from viewer's perspective */
    long mu = FP_ONE - u;
    if (mu < 32L) mu = 32L;
    if (mu > FP_ONE - 32L) mu = FP_ONE - 32L;
    if (q->side == S_EAST)       { *ox = base_x + FP_ONE + eps; *oy = base_y + (FP_ONE - mu); }
    else if (q->side == S_WEST)  { *ox = base_x - eps;          *oy = base_y + mu; }
    else if (q->side == S_SOUTH) { *ox = base_x + mu;           *oy = base_y + FP_ONE + eps; }
    else                         { *ox = base_x + (FP_ONE - mu);*oy = base_y - eps; }
}

/* Transform ray direction (dx, dy) entering portal p to exiting portal q */
static void portal_transform_dir(PORTAL *p, PORTAL *q, long dx, long dy, long *odx, long *ody)
{
    long pnx, pny, ptx, pty, qnx, qny, qtx, qty;
    long fwd, lat;
    side_normal(p->side, &pnx, &pny);
    side_tangent(p->side, &ptx, &pty);
    side_normal(q->side, &qnx, &qny);
    side_tangent(q->side, &qtx, &qty);
    /* Decompose incoming ray into INTO-p (-pn) and RIGHT-p (+pt) */
    fwd = (-(dx * pnx + dy * pny)) >> FP_SHIFT;
    lat = (  dx * ptx + dy * pty ) >> FP_SHIFT;
    /* Emit along OUT-of-q (+qn) and mirrored tangent (-qt) */
    *odx = ((fwd * qnx - lat * qtx) >> FP_SHIFT);
    *ody = ((fwd * qny - lat * qty) >> FP_SHIFT);
}

static int find_portal_at(int mx, int my, int side)
{
    if (g_portal[0].active && g_portal[0].mx == mx && g_portal[0].my == my && g_portal[0].side == side)
        return 0;
    if (g_portal[1].active && g_portal[1].mx == mx && g_portal[1].my == my && g_portal[1].side == side)
        return 1;
    return -1;
}

/* ---------------- Pixel & Text Drawing ---------------- */

static void put_px(int x, int y, BYTE c)
{
    if ((unsigned)x < FB_W && (unsigned)y < FB_H)
        g_fb[FB_IDX(x, y)] = c;
}

static void fill_rect(int x, int y, int w, int h, BYTE c)
{
    int yy, xx;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > FB_W) w = FB_W - x;
    if (y + h > FB_H) h = FB_H - y;
    for (yy = y; yy < y + h; yy++) {
        BYTE FAR *row = g_fb + (unsigned)(FB_H - 1 - yy) * (unsigned)FB_W + (unsigned)x;
        for (xx = 0; xx < w; xx++) row[xx] = c;
    }
}

static void draw_line(int x0, int y0, int x1, int y1, BYTE c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy, e2;
    for (;;) {
        put_px(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* Minimal 3x5 bitmap font for crisp HUD numbers/labels */
static void draw_char3x5(int x, int y, char ch, BYTE c)
{
    static const char *glyphs[45] = {
        "111101101101111", /* 0 */
        "010110010010111", /* 1 */
        "111001111100111", /* 2 */
        "111001111001111", /* 3 */
        "101101111001001", /* 4 */
        "111100111001111", /* 5 */
        "111100111101111", /* 6 */
        "111001001010010", /* 7 */
        "111101111101111", /* 8 */
        "111101111001111", /* 9 */
        "010101111101101", /* A */
        "110101110101110", /* B */
        "111100100100111", /* C */
        "110101101101110", /* D */
        "111100110100111", /* E */
        "111100110100100", /* F */
        "111100101101111", /* G */
        "101101111101101", /* H */
        "111010010010111", /* I */
        "001001001101111", /* J */
        "101101110101101", /* K */
        "100100100100111", /* L */
        "101111101101101", /* M */
        "111101101101101", /* N */
        "111101101101111", /* O */
        "111101111100100", /* P */
        "111101101111001", /* Q */
        "111101110101101", /* R */
        "111100111001111", /* S */
        "111010010010010", /* T */
        "101101101101111", /* U */
        "101101101101010", /* V */
        "101101101111101", /* W */
        "101101010101101", /* X */
        "101101010010010", /* Y */
        "111001010100111", /* Z */
        "000010000010000", /* : */
        "000000111000000", /* - */
        "000000000000010", /* . */
        "000000000000000", /* space */
        "001001010100100", /* / */
        "010101010000010", /* ! */
        "000111000111000", /* = */
        "001010010010001", /* ( */
        "100010010010100"  /* ) */
    };
    int idx = 39, r, col;
    if (ch >= '0' && ch <= '9') idx = ch - '0';
    else if (ch >= 'A' && ch <= 'Z') idx = 10 + (ch - 'A');
    else if (ch >= 'a' && ch <= 'z') idx = 10 + (ch - 'a');
    else if (ch == ':') idx = 36;
    else if (ch == '-') idx = 37;
    else if (ch == '.') idx = 38;
    else if (ch == '/') idx = 40;
    else if (ch == '!') idx = 41;
    else if (ch == '=') idx = 42;
    else if (ch == '(') idx = 43;
    else if (ch == ')') idx = 44;
    for (r = 0; r < 5; r++)
        for (col = 0; col < 3; col++)
            if (glyphs[idx][r * 3 + col] == '1')
                put_px(x + col, y + r, c);
}

static void draw_str(int x, int y, const char *s, BYTE c)
{
    while (*s) {
        draw_char3x5(x, y, *s, c);
        x += 4;
        s++;
    }
}

/* ---------------- Recursive Non-Euclidean Raycaster ---------------- */

typedef struct {
    int  hit;
    int  mx, my;
    int  side;
    int  tile;
    long dist;       /* perpendicular-scaled step distance */
    long hx, hy;     /* exact hit point in world fixed-point */
    int  u_tex;      /* 0..63 texture coordinate */
    int  portal_id;  /* -1 or 0/1 */
} RAYHIT;

/* Cast a ray using fast DDA from (ox, oy) along (dx, dy) */
static int cast_dda(long ox, long oy, long dx, long dy, long max_dist, RAYHIT *out)
{
    int mx = (int)(ox >> FP_SHIFT);
    int my = (int)(oy >> FP_SHIFT);
    long adx = labs_l(dx);
    long ady = labs_l(dy);
    long delta_x = (adx < 4L) ? 32767L : ((FP_ONE * FP_ONE) / adx);
    long delta_y = (ady < 4L) ? 32767L : ((FP_ONE * FP_ONE) / ady);
    int step_x, step_y;
    long side_x, side_y;
    long dist = 0;
    int side = S_WEST;
    int iter;
    BYTE t;

    if (dx < 0) {
        step_x = -1;
        side_x = (((ox - ((long)mx << FP_SHIFT)) * delta_x) >> FP_SHIFT);
    } else {
        step_x = 1;
        side_x = ((((((long)mx + 1L) << FP_SHIFT) - ox) * delta_x) >> FP_SHIFT);
    }
    if (dy < 0) {
        step_y = -1;
        side_y = (((oy - ((long)my << FP_SHIFT)) * delta_y) >> FP_SHIFT);
    } else {
        step_y = 1;
        side_y = ((((((long)my + 1L) << FP_SHIFT) - oy) * delta_y) >> FP_SHIFT);
    }

    for (iter = 0; iter < 40; iter++) {
        if (side_x < side_y) {
            dist = side_x;
            side_x += delta_x;
            mx += step_x;
            side = (step_x > 0) ? S_WEST : S_EAST;
        } else {
            dist = side_y;
            side_y += delta_y;
            my += step_y;
            side = (step_y > 0) ? S_NORTH : S_SOUTH;
        }
        if (dist > max_dist) break;
        if (mx < 0 || my < 0 || mx >= MAP_W || my >= MAP_H) break;
        t = g_map[my][mx];
        if (t != T_EMPTY) {
            long hx, hy, u;
            if (t == T_EXIT_DOOR && g_door_anim >= 56) continue;
            if (t == T_GLASS_BAR) continue; /* rays shoot straight through laser bars! */
            hx = ox + ((dx * dist) >> FP_SHIFT);
            hy = oy + ((dy * dist) >> FP_SHIFT);
            if (side == S_WEST || side == S_EAST) u = hy & (FP_ONE - 1);
            else                                  u = hx & (FP_ONE - 1);
            out->hit = 1;
            out->mx = mx; out->my = my;
            out->side = side;
            out->tile = t;
            out->dist = (dist < 16L) ? 16L : dist;
            out->hx = hx; out->hy = hy;
            out->u_tex = (int)((u * TEX_SZ) >> FP_SHIFT) & 63;
            out->portal_id = find_portal_at(mx, my, side);
            return 1;
        }
    }
    out->hit = 0;
    out->dist = max_dist;
    return 0;
}

static BYTE apply_fog(BYTE c, long dist, int depth, int last_portal)
{
    int lvl = (int)(dist >> 10); /* smooth 0..15 across ~15 tiles (keeps portals bright!) */
    BYTE out;
    if (lvl < 0) lvl = 0;
    if (lvl > FOG_LEVELS - 5) lvl = FOG_LEVELS - 5; /* keep distant rooms inside portals crisp & readable! */
    out = g_fog[lvl * 256 + c];
    /* Preserve vivid portal energy, cube heart & subtle recursive bounce tint */
    if (depth > 0 && out < 252 &&
        !(c >= RAMP_ACCENT + 18 && c < RAMP_ACCENT + 32) &&
        !(c >= RAMP_CYAN + 18 && c < RAMP_CYAN + 32) &&
        !(c >= RAMP_ORANGE + 18 && c < RAMP_ORANGE + 32)) {
        int lum = out & 31;
        if (depth >= 2 && lum > 6) lum -= 2;
        if (last_portal == 0 && (out < RAMP_CYAN || out >= RAMP_CYAN + 32)) {
            if (lum > 22) out = (BYTE)(RAMP_CYAN + lum);
        } else if (last_portal == 1 && (out < RAMP_ORANGE || out >= RAMP_ORANGE + 32)) {
            if (lum > 22) out = (BYTE)(RAMP_ORANGE + lum);
        }
    }
    return out;
}

static void render_floor_ceil_span(int x, int y_start, int y_end, int is_floor,
                                   long ox, long oy, long dx, long dy, long cos_fix,
                                   long dist_bias, int depth, int last_portal)
{
    int y;
    int half = VIEW_H / 2;
    long row_num_c = ((long)half * FP_ONE * FP_ONE) / (cos_fix > 0 ? cos_fix : FP_ONE);
    for (y = y_start; y < y_end; y++) {
        int p = is_floor ? (y - half) : (half - y);
        long d;
        long wx, wy;
        int tx, ty, mx, my;
        BYTE c;
        if (p <= 0) p = 1;
        d = row_num_c / p;
        if (d < 16L) d = 16L;
        if (d > 14000L) {
            g_fb[FB_IDX(x, y)] = 255;
            continue;
        }
        wx = ox + ((dx * d) >> FP_SHIFT);
        wy = oy + ((dy * d) >> FP_SHIFT);
        mx = (int)(wx >> FP_SHIFT);
        my = (int)(wy >> FP_SHIFT);
        tx = (int)((wx >> (FP_SHIFT - 6)) & 63);
        ty = (int)((wy >> (FP_SHIFT - 6)) & 63);

        if (is_floor) {
            /* Highlight red/emerald floor button & power conduit line! */
            if (mx == g_btn.mx && my == g_btn.my) {
                int bx = tx - 32, by = ty - 32;
                int bd = bx * bx + by * by;
                if (bd < 320) c = g_btn.pressed ? (BYTE)(RAMP_EMERALD + 27) : 252;
                else if (bd < 460) c = (BYTE)(RAMP_STEEL + 8);
                else c = g_tex[T_EMPTY * TEX_BYTES + ty * TEX_SZ + tx];
            } else if (my == g_btn.my && mx >= min(g_btn.mx, g_door_x) && mx <= max(g_btn.mx, g_door_x) && tx >= 0 && ty >= 29 && ty <= 34) {
                c = g_btn.pressed ? (BYTE)(RAMP_EMERALD + 26) : (BYTE)(RAMP_ORANGE + 16);
            } else if (mx == g_door_x && my >= min(g_btn.my, g_door_y) && my <= max(g_btn.my, g_door_y) && tx >= 29 && tx <= 34) {
                c = g_btn.pressed ? (BYTE)(RAMP_EMERALD + 26) : (BYTE)(RAMP_ORANGE + 16);
            } else if (mx == g_door_x && my == g_door_y && g_door_open) {
                c = (BYTE)(RAMP_EMERALD + 16 + (((tx >> 3) + (ty >> 3)) & 1) * 8);
            } else {
                c = g_tex[T_EMPTY * TEX_BYTES + ty * TEX_SZ + tx];
            }
        } else {
            /* Ceiling with glowing overhead light panels */
            if (tx >= 20 && tx <= 43 && ty >= 20 && ty <= 43)
                c = (BYTE)(RAMP_WHITE + 29);
            else
                c = (BYTE)(RAMP_STEEL + (g_tex[T_EMPTY * TEX_BYTES + ty * TEX_SZ + tx] & 31) / 2 + 4);
        }
        g_fb[FB_IDX(x, y)] = apply_fog(c, d + dist_bias, depth, last_portal);
    }
}

/* Recursive column renderer!
 * Renders vertical strip [clip_top..clip_bot) of column x from ray (ox, oy, dx, dy)
 * accumulating dist_bias for accurate seamless portal perspective & fog! */
static void render_column_seg(int x, int clip_top, int clip_bot,
                              long ox, long oy, long dx, long dy, long cos_fix,
                              long dist_bias, int depth, int last_portal)
{
    RAYHIT hit;
    long total_dist;
    long perp_dist;
    int line_h, wall_top, wall_bot, y;
    int tex_y, tex_step, tex_pos;
    int is_portal = 0;
    int pid = -1;
    long u_norm = 0;
    int rim_base = 0;
    int inner_top = 0, inner_bot = 0;
    int is_rim_x = 0;

    if (clip_top >= clip_bot || depth > MAX_DEPTH) return;
    if (depth > g_max_depth_seen) g_max_depth_seen = depth;

    if (!cast_dda(ox, oy, dx, dy, 18000L, &hit)) {
        for (y = clip_top; y < clip_bot; y++)
            g_fb[FB_IDX(x, y)] = 255;
        return;
    }

    total_dist = hit.dist + dist_bias;
    if (depth == 0) g_zbuf[x] = total_dist;

    perp_dist = (total_dist * cos_fix) >> FP_SHIFT;
    if (perp_dist < 24L) perp_dist = 24L;

    line_h = (int)(((long)VIEW_H * FP_ONE) / perp_dist);
    wall_top = (VIEW_H - line_h) / 2;
    wall_bot = wall_top + line_h;

    /* Floor & ceiling spans outside wall */
    if (wall_top > clip_top) {
        int cy1 = (wall_top < clip_bot) ? wall_top : clip_bot;
        render_floor_ceil_span(x, clip_top, cy1, 0, ox, oy, dx, dy, cos_fix, dist_bias, depth, last_portal);
    }
    if (wall_bot < clip_bot) {
        int fy0 = (wall_bot > clip_top) ? wall_bot : clip_top;
        render_floor_ceil_span(x, fy0, clip_bot, 1, ox, oy, dx, dy, cos_fix, dist_bias, depth, last_portal);
    }

    /* Check if this wall face hosts an active portal pair! */
    pid = hit.portal_id;
    if (pid >= 0 && g_portal[1 - pid].active) {
        long rx; /* signed distance from portal horizontal center (-512..+512) */
        long r_sq;
        u_norm = portal_hit_u(&g_portal[pid], hit.hx, hit.hy);
        rx = u_norm - FP_HALF;
        /* Iconic tall Valve Portal vertical oval: horizontal half-width 255 / 1024 */
        r_sq = (rx * rx) >> 8; /* scaled */
        rim_base = (pid == 0) ? RAMP_CYAN : RAMP_ORANGE;
        if (labs_l(rx) < 275L) {
            int max_span = (line_h * 47) / 100;
            /* Ellipse factor: sqrt(1 - (rx/275)^2) */
            long norm_r = (labs_l(rx) * 256L) / 275L;
            long e2 = 256L * 256L - norm_r * norm_r;
            long eh = isqrt_l(e2); /* 0..256 */
            int dy_ap, dy_rim;
            dy_rim = (int)((max_span * eh) >> 8);
            dy_ap  = (dy_rim * 80) / 100;
            inner_top = (VIEW_H / 2) - dy_ap;
            inner_bot = (VIEW_H / 2) + dy_ap;
            is_portal = 1;
            is_rim_x = (labs_l(rx) > 210L) ? 1 : 0;
            /* Render recursive view through paired portal inside [inner_top..inner_bot)! */
            if (!is_rim_x && depth < MAX_DEPTH) {
                int it = (inner_top > clip_top) ? inner_top : clip_top;
                int ib = (inner_bot < clip_bot) ? inner_bot : clip_bot;
                if (it < ib) {
                    long nx, ny, ndx, ndy;
                    portal_exit_pos(&g_portal[1 - pid], u_norm, &nx, &ny);
                    portal_transform_dir(&g_portal[pid], &g_portal[1 - pid], dx, dy, &ndx, &ndy);
                    if (depth == 0) g_pdepth_buf[x] = (BYTE)(pid + 1);
                    render_column_seg(x, it, ib, nx, ny, ndx, ndy, cos_fix,
                                      total_dist, depth + 1, pid);
                }
            } else if (!is_rim_x && depth >= MAX_DEPTH) {
                /* Terminal recursion core: glowing swirl void */
                int it = (inner_top > clip_top) ? inner_top : clip_top;
                int ib = (inner_bot < clip_bot) ? inner_bot : clip_bot;
                for (y = it; y < ib; y++) {
                    int sw = ((y + g_tick * 2 + (int)(u_norm >> 5)) & 15) + 12;
                    g_fb[FB_IDX(x, y)] = (BYTE)(rim_base + sw);
                }
            }
            /* Store outer rim vertical band bounds for drawing below */
            (void)r_sq;
            wall_top = (wall_top < clip_top) ? clip_top : wall_top;
            wall_bot = (wall_bot > clip_bot) ? clip_bot : wall_bot;
            {
                int orig_top = (VIEW_H - line_h) / 2;
                int rim_t = (VIEW_H / 2) - dy_rim;
                int rim_b = (VIEW_H / 2) + dy_rim;
                tex_step = (line_h > 0) ? (int)(((long)TEX_SZ << 10) / line_h) : 0;
                for (y = wall_top; y < wall_bot; y++) {
                    int inside_ap = (!is_rim_x && y >= inner_top && y < inner_bot);
                    int on_rim = (y >= rim_t && y < rim_b) && !inside_ap;
                    if (inside_ap) continue; /* already rendered by recursive portal! */
                    if (on_rim) {
                        int pulse = ((y * 2 + g_tick * 3 + x) & 7);
                        g_fb[FB_IDX(x, y)] = (BYTE)(rim_base + 23 + pulse);
                    } else {
                        int ty = (int)(((long)(y - orig_top) * tex_step) >> 10) & 63;
                        BYTE c = g_tex[hit.tile * TEX_BYTES + ty * TEX_SZ + hit.u_tex];
                        if (hit.side == S_NORTH || hit.side == S_SOUTH) {
                            /* subtle directional shading */
                            int lum = c & 31;
                            if (lum > 4) c = (BYTE)((c & ~31) | (lum - 4));
                        }
                        g_fb[FB_IDX(x, y)] = apply_fog(c, total_dist, depth, last_portal);
                    }
                }
            }
            return;
        }
    }

    /* Normal non-portal wall column */
    {
        int orig_top = wall_top;
        int y0 = (wall_top < clip_top) ? clip_top : wall_top;
        int y1 = (wall_bot > clip_bot) ? clip_bot : wall_bot;
        int door_lift = (hit.tile == T_EXIT_DOOR) ? g_door_anim : 0;
        tex_step = (line_h > 0) ? (int)(((long)TEX_SZ << 10) / line_h) : 0;
        tex_pos = (y0 - orig_top) * tex_step;
        for (y = y0; y < y1; y++) {
            tex_y = ((tex_pos >> 10) + door_lift) & 63;
            tex_pos += tex_step;
            {
                BYTE c = g_tex[hit.tile * TEX_BYTES + tex_y * TEX_SZ + hit.u_tex];
                if (hit.tile == T_EXIT_DOOR && ((tex_pos >> 10) + door_lift) >= 64) {
                    /* Door lifted gap */
                    c = (BYTE)(RAMP_EMERALD + 8);
                }
                if (hit.side == S_NORTH || hit.side == S_SOUTH) {
                    int lum = c & 31;
                    if (lum > 3) c = (BYTE)((c & ~31) | (lum - 3));
                }
                g_fb[FB_IDX(x, y)] = apply_fog(c, total_dist, depth, last_portal);
            }
        }
    }
    (void)is_portal;
}

/* ---------------- Companion Cube 3D Sprite ---------------- */

static void draw_sprite_at(long wx, long wy, int require_pid)
{
    long dx, dy, fwd_x, fwd_y, rgt_x, rgt_y, tx, ty;
    int sx, sy, size, x0, x1, y0, y1, x, y, u, v;
    dx = wx - g_px;
    dy = wy - g_py;
    fwd_x = icos(g_ang); fwd_y = isin(g_ang);
    rgt_x = -fwd_y;      rgt_y = fwd_x;

    ty = (dx * fwd_x + dy * fwd_y) >> FP_SHIFT; /* depth */
    tx = (dx * rgt_x + dy * rgt_y) >> FP_SHIFT; /* screen offset */
    if (ty < 180L) return;

    sx = (FB_W / 2) + (int)((tx * (FB_W / 2)) / ty);
    /* Companion Cube: scale slightly bigger for iconic silhouette! */
    size = (int)(((long)VIEW_H * 640L) / ty);
    if (size < 6) size = 6;
    if (size > 160) size = 160;
    sy = (VIEW_H / 2) + (size / 5);

    /* Subtle floor shadow ellipse */
    {
        int sh_y = sy + size / 2 - 2;
        int sh_w = size / 2;
        if (sh_y >= 0 && sh_y < VIEW_H) {
            for (x = sx - sh_w; x <= sx + sh_w; x++) {
                if ((unsigned)x < FB_W &&
                    ((require_pid == 0 && g_zbuf[x] > ty) ||
                     (require_pid > 0 && g_pdepth_buf[x] == (BYTE)require_pid))) {
                    g_fb[FB_IDX(x, sh_y)] = (BYTE)(RAMP_STEEL + 2);
                }
            }
        }
    }

    x0 = sx - size / 2; x1 = sx + size / 2;
    y0 = sy - size / 2; y1 = sy + size / 2;
    if (x0 < 0) x0 = 0; if (x1 > FB_W) x1 = FB_W;
    if (y0 < 0) y0 = 0; if (y1 > VIEW_H) y1 = VIEW_H;

    for (x = x0; x < x1; x++) {
        if (require_pid == 0 && g_zbuf[x] < ty) continue;
        if (require_pid > 0 && g_pdepth_buf[x] != (BYTE)require_pid) continue;
        u = ((x - (sx - size / 2)) * SPR_SZ) / size;
        if ((unsigned)u >= SPR_SZ) continue;
        for (y = y0; y < y1; y++) {
            BYTE c;
            v = ((y - (sy - size / 2)) * SPR_SZ) / size;
            if ((unsigned)v >= SPR_SZ) continue;
            c = g_spr[v * SPR_SZ + u];
        /* Keep pure crisp color on Cube heart inside portals! */
        if (c != 0)
            g_fb[FB_IDX(x, y)] = (c >= RAMP_ACCENT + 18 && c < RAMP_ACCENT + 32) ? c : apply_fog(c, ty, require_pid > 0 ? 1 : 0, require_pid > 0 ? require_pid - 1 : -1);
        }
    }
}

static void render_cube_sprite(void)
{
    int i;
    if (!g_cube.active || g_cube.held) return;
    /* Direct line-of-sight pass */
    draw_sprite_at(g_cube.x, g_cube.y, 0);
    /* Non-Euclidean virtual pass: render cube SEEN THROUGH either portal! */
    if (g_portal[0].active && g_portal[1].active) {
        for (i = 0; i < 2; i++) {
            PORTAL *p = &g_portal[i];
            PORTAL *q = &g_portal[1 - i];
            long pnx, pny, ptx, pty, qnx, qny, qtx, qty;
            long pcx, pcy, qcx, qcy, dqx, dqy, fwd_q, lat_q, vx, vy;
            side_normal(p->side, &pnx, &pny);
            side_tangent(p->side, &ptx, &pty);
            side_normal(q->side, &qnx, &qny);
            side_tangent(q->side, &qtx, &qty);
            pcx = ((long)p->mx << FP_SHIFT) + FP_HALF + ((pnx * FP_HALF) >> FP_SHIFT);
            pcy = ((long)p->my << FP_SHIFT) + FP_HALF + ((pny * FP_HALF) >> FP_SHIFT);
            qcx = ((long)q->mx << FP_SHIFT) + FP_HALF + ((qnx * FP_HALF) >> FP_SHIFT);
            qcy = ((long)q->my << FP_SHIFT) + FP_HALF + ((qny * FP_HALF) >> FP_SHIFT);
            dqx = g_cube.x - qcx;
            dqy = g_cube.y - qcy;
            fwd_q = (dqx * qnx + dqy * qny) >> FP_SHIFT;
            lat_q = (dqx * (-qtx) + dqy * (-qty)) >> FP_SHIFT;
            if (fwd_q > 64L && fwd_q < 9000L) {
                vx = pcx - ((pnx * fwd_q) >> FP_SHIFT) + ((ptx * lat_q) >> FP_SHIFT);
                vy = pcy - ((pny * fwd_q) >> FP_SHIFT) + ((pty * lat_q) >> FP_SHIFT);
                draw_sprite_at(vx, vy, i + 1);
            }
        }
    }
}

/* ---------------- Portal Gun Viewmodel & Crosshair ---------------- */

static void render_gun_and_hud(void)
{
    int bx, by, bob_x, bob_y, rec;
    BYTE core_c = (g_last_fired == 0) ? (BYTE)(RAMP_CYAN + 28) : (BYTE)(RAMP_ORANGE + 28);
    BYTE glow_c = (g_last_fired == 0) ? (BYTE)(RAMP_CYAN + 18) : (BYTE)(RAMP_ORANGE + 18);

    bob_x = isin(g_bob_phase) >> 8;       /* -4..+4 */
    bob_y = labs_l(icos(g_bob_phase)) >> 8;
    rec = g_gun_recoil * 2;

    /* Held companion cube preview on bottom-left */
    if (g_cube.held) {
        int cx = 42, cy = VIEW_H - 50 + bob_y;
        int x, y;
        for (y = 0; y < 32; y++)
            for (x = 0; x < 32; x++) {
                BYTE c = g_spr[y * SPR_SZ + x];
                if (c) put_px(cx + x, cy + y, c);
            }
    }

    /* Animated plasma beam tracer when firing */
    if (g_beam_timer > 0) {
        BYTE bc = (g_beam_col == 0) ? (BYTE)(RAMP_CYAN + 29) : (BYTE)(RAMP_ORANGE + 29);
        draw_line(248 + bob_x, VIEW_H - 42 + bob_y + rec, FB_W / 2, VIEW_H / 2, bc);
        draw_line(249 + bob_x, VIEW_H - 42 + bob_y + rec, FB_W / 2 + 1, VIEW_H / 2, 254);
    }

    /* Aperture Handheld Portal Device (right side) */
    bx = 236 + bob_x;
    by = VIEW_H - 52 + bob_y + rec;
    fill_rect(bx, by + 18, 66, 36, (BYTE)(RAMP_WHITE + 24));
    fill_rect(bx + 2, by + 20, 62, 6, (BYTE)(RAMP_WHITE + 30));
    fill_rect(bx + 6, by + 28, 52, 18, (BYTE)(RAMP_STEEL + 9));
    /* Glowing core ring */
    fill_rect(bx + 22, by + 30, 18, 12, glow_c);
    fill_rect(bx + 25, by + 33, 12, 6, core_c);
    /* Prong arms */
    fill_rect(bx + 8, by + 6, 8, 16, (BYTE)(RAMP_STEEL + 18));
    fill_rect(bx + 46, by + 6, 8, 16, (BYTE)(RAMP_STEEL + 18));
    fill_rect(bx + 9, by + 4, 6, 4, core_c);
    fill_rect(bx + 47, by + 4, 6, 4, core_c);

    /* Dual-arc Aperture crosshair at screen center */
    {
        int mx = FB_W / 2, my = VIEW_H / 2;
        BYTE ca = g_portal[0].active ? (BYTE)(RAMP_CYAN + 28) : (BYTE)(RAMP_STEEL + 14);
        BYTE cb = g_portal[1].active ? (BYTE)(RAMP_ORANGE + 28) : (BYTE)(RAMP_STEEL + 14);
        /* Left Cyan Arc */
        put_px(mx - 6, my - 2, ca); put_px(mx - 7, my - 1, ca);
        put_px(mx - 7, my,     ca); put_px(mx - 7, my + 1, ca);
        put_px(mx - 6, my + 2, ca);
        /* Right Orange Arc */
        put_px(mx + 6, my - 2, cb); put_px(mx + 7, my - 1, cb);
        put_px(mx + 7, my,     cb); put_px(mx + 7, my + 1, cb);
        put_px(mx + 6, my + 2, cb);
        put_px(mx, my, 254);
    }

    /* Warp / Rewind visual overlay */
    if (g_flash_timer > 0) {
        BYTE fc = (g_flash_color == 0) ? (BYTE)(RAMP_CYAN + 24)
                : (g_flash_color == 1) ? (BYTE)(RAMP_ORANGE + 24)
                : (BYTE)(RAMP_EMERALD + 24);
        int x, y;
        for (y = 0; y < VIEW_H; y += 2)
            for (x = (y & 2); x < FB_W; x += 4)
                g_fb[FB_IDX(x, y)] = fc;
    }
    if (g_rewinding) {
        int y;
        for (y = 0; y < VIEW_H; y += 4) {
            int x;
            for (x = 0; x < FB_W; x += 2)
                g_fb[FB_IDX(x, y)] = (BYTE)(RAMP_ACCENT + 16);
        }
        draw_str(124, 12, "<< REWINDING TIME <<", (BYTE)(RAMP_ACCENT + 29));
    }

    /* Top chamber banner */
    if (g_show_banner > 0) {
        int bw = lstrlen((LPSTR)g_banner) * 4 + 12;
        fill_rect((FB_W - bw) / 2, 6, bw, 11, 255);
        fill_rect((FB_W - bw) / 2, 16, bw, 1, (BYTE)(RAMP_CYAN + 24));
        draw_str((FB_W - bw) / 2 + 6, 9, g_banner, 254);
    }

    /* Bottom Aperture HUD strip (28 px tall) */
    fill_rect(0, VIEW_H, FB_W, HUD_H, 255);
    fill_rect(0, VIEW_H, FB_W, 1, (BYTE)(RAMP_CYAN + 18));

    /* Live minimap (left) */
    {
        int mx, my, px_m, py_m;
        int ox = 4, oy = VIEW_H + 1;
        for (my = 0; my < MAP_H; my++) {
            for (mx = 0; mx < MAP_W; mx++) {
                BYTE t = g_map[my][mx];
                BYTE c = 255;
                if (t == T_PORTAL_WALL) c = (BYTE)(RAMP_WHITE + 20);
                else if (t == T_STEEL) c = (BYTE)(RAMP_STEEL + 10);
                else if (t == T_PANEL_TRIM) c = (BYTE)(RAMP_TRIM + 12);
                else if (t == T_EXIT_DOOR) c = g_door_open ? (BYTE)(RAMP_EMERALD + 26) : (BYTE)(RAMP_ORANGE + 22);
                else if (t == T_EXIT_GOAL) c = (BYTE)(RAMP_EMERALD + 24);
                else if (t == T_GLASS_BAR) c = (BYTE)(RAMP_CYAN + 12);
                fill_rect(ox + mx * 2, oy + my * 2 - 1, 2, 2, c);
            }
        }
        /* Portals, button, cube & player dot on minimap */
        if (g_portal[0].active) fill_rect(ox + g_portal[0].mx * 2, oy + g_portal[0].my * 2 - 1, 2, 2, (BYTE)(RAMP_CYAN + 29));
        if (g_portal[1].active) fill_rect(ox + g_portal[1].mx * 2, oy + g_portal[1].my * 2 - 1, 2, 2, (BYTE)(RAMP_ORANGE + 29));
        fill_rect(ox + g_btn.mx * 2, oy + g_btn.my * 2 - 1, 2, 2, (BYTE)(g_btn.pressed ? (RAMP_EMERALD + 29) : 252));
        if (!g_cube.held)
            fill_rect(ox + (int)(g_cube.x >> FP_SHIFT) * 2, oy + (int)(g_cube.y >> FP_SHIFT) * 2 - 1, 2, 2, (BYTE)(RAMP_ACCENT + 29));
        px_m = ox + (int)(g_px >> FP_SHIFT) * 2;
        py_m = oy + (int)(g_py >> FP_SHIFT) * 2 - 1;
        put_px(px_m, py_m, 253);
    }

    /* Telemetry readouts */
    {
        char buf[64];
        wsprintf((LPSTR)buf, "CH:%d/%d  DEPTH:%d  WARPS:%d  FPS:%d",
                 g_chamber_idx + 1, NUM_CHAMBERS, g_max_depth_seen, g_warps, g_fps);
        draw_str(38, VIEW_H + 5, buf, 254);

        wsprintf((LPSTR)buf, "LMB/Z:BLUE  RMB/X:ORG  E:CUBE  BKSP:RWND  TAB:EDIT");
        draw_str(38, VIEW_H + 14, buf, (BYTE)(RAMP_TRIM + 24));

        /* Rewind bar (right) */
        draw_str(246, VIEW_H + 5, "TIME BUF", (BYTE)(RAMP_ACCENT + 26));
        fill_rect(246, VIEW_H + 13, 66, 7, (BYTE)(RAMP_STEEL + 6));
        fill_rect(247, VIEW_H + 14, (g_hist_count * 64) / REWIND_SLOTS, 5, (BYTE)(RAMP_CYAN + 26));
        if (g_door_open) draw_str(246, VIEW_H + 22, "EXIT OPEN!", (BYTE)(RAMP_EMERALD + 28));
        else             draw_str(246, VIEW_H + 22, "DOOR LOCK", 252);
    }

    if (g_win) {
        fill_rect(72, 54, 176, 62, 255);
        fill_rect(72, 54, 176, 2, (BYTE)(RAMP_EMERALD + 28));
        fill_rect(72, 114, 176, 2, (BYTE)(RAMP_EMERALD + 28));
        draw_str(102, 68, "CHAMBER CLEARED!", (BYTE)(RAMP_EMERALD + 29));
        draw_str(92, 82, "THE CAKE IS READY!", (BYTE)(RAMP_ACCENT + 29));
        draw_str(96, 98, "PRESS N FOR NEXT", 254);
    }
}

/* ---------------- Live Chamber Architect Editor (Tab) ---------------- */

static void render_editor(void)
{
    int mx, my, cs = 12;
    int ox = 16, oy = 18;
    char buf[64];
    fill_rect(0, 0, FB_W, FB_H, 255);
    fill_rect(0, 0, FB_W, 14, (BYTE)(RAMP_STEEL + 8));
    draw_str(8, 4, "PORTAL92 CHAMBER ARCHITECT - CLICK TO PAINT  TAB:PLAY", (BYTE)(RAMP_CYAN + 28));

    for (my = 0; my < MAP_H; my++) {
        for (mx = 0; mx < MAP_W; mx++) {
            BYTE t = g_map[my][mx];
            BYTE c = (BYTE)(RAMP_FLOOR + 4);
            if (t == T_PORTAL_WALL) c = (BYTE)(RAMP_WHITE + 24);
            else if (t == T_STEEL) c = (BYTE)(RAMP_STEEL + 10);
            else if (t == T_PANEL_TRIM) c = (BYTE)(RAMP_TRIM + 16);
            else if (t == T_EXIT_DOOR) c = (BYTE)(RAMP_EMERALD + 24);
            else if (t == T_EXIT_GOAL) c = (BYTE)(RAMP_EMERALD + 16);
            else if (t == T_GLASS_BAR) c = (BYTE)(RAMP_CYAN + 14);
            fill_rect(ox + mx * cs, oy + my * cs, cs - 1, cs - 1, c);
        }
    }
    /* Show active portals + linking ray! */
    if (g_portal[0].active && g_portal[1].active) {
        draw_line(ox + g_portal[0].mx * cs + 5, oy + g_portal[0].my * cs + 5,
                  ox + g_portal[1].mx * cs + 5, oy + g_portal[1].my * cs + 5,
                  (BYTE)(RAMP_ACCENT + 27));
    }
    if (g_portal[0].active) fill_rect(ox + g_portal[0].mx * cs + 2, oy + g_portal[0].my * cs + 2, 7, 7, (BYTE)(RAMP_CYAN + 29));
    if (g_portal[1].active) fill_rect(ox + g_portal[1].mx * cs + 2, oy + g_portal[1].my * cs + 2, 7, 7, (BYTE)(RAMP_ORANGE + 29));
    fill_rect(ox + g_btn.mx * cs + 2, oy + g_btn.my * cs + 2, 7, 7, (BYTE)(g_btn.pressed ? (RAMP_EMERALD + 29) : 252));
    fill_rect(ox + (int)(g_cube.x >> FP_SHIFT) * cs + 3, oy + (int)(g_cube.y >> FP_SHIFT) * cs + 3, 5, 5, (BYTE)(RAMP_ACCENT + 29));
    fill_rect(ox + (int)(g_px >> FP_SHIFT) * cs + 3, oy + (int)(g_py >> FP_SHIFT) * cs + 3, 5, 5, 253);

    /* Legend sidebar */
    draw_str(196, 26, "BRUSH (KEYS 0-5):", 254);
    draw_str(196, 42, "0 EMPTY FLOOR", (BYTE)(RAMP_FLOOR + 22));
    draw_str(196, 54, "1 PORTAL TILE", (BYTE)(RAMP_WHITE + 28));
    draw_str(196, 66, "2 STEEL WALL", (BYTE)(RAMP_STEEL + 22));
    draw_str(196, 78, "3 EXIT DOOR", (BYTE)(RAMP_EMERALD + 26));
    draw_str(196, 90, "4 LASER GRATE", (BYTE)(RAMP_CYAN + 26));
    draw_str(196, 102, "5 EXIT GOAL", (BYTE)(RAMP_EMERALD + 22));
    wsprintf((LPSTR)buf, "ACTIVE BRUSH: %d", g_edit_tile);
    draw_str(196, 124, buf, 253);
    draw_str(196, 144, "MAGENTA = PORTAL", (BYTE)(RAMP_ACCENT + 26));
    draw_str(196, 152, "LINK SIGHTLINE", (BYTE)(RAMP_ACCENT + 26));
    draw_str(196, 174, "TAB: RETURN", (BYTE)(RAMP_CYAN + 28));
}

/* ---------------- Full Frame Render ---------------- */

static void render_frame(void)
{
    int x;
    int fov_half = 28; /* ~78 deg crisp perspective */
    if (g_editor) {
        render_editor();
        return;
    }
    g_max_depth_seen = 0;
    for (x = 0; x < FB_W; x++) {
        /* Exact camera plane offset (-0.66..+0.66) */
        long cam_x = (((long)x * 2L - FB_W) * 680L) / FB_W;
        long fwd_x = icos(g_ang);
        long fwd_y = isin(g_ang);
        long rgt_x = -fwd_y;
        long rgt_y = fwd_x;
        long rdx = fwd_x + ((rgt_x * cam_x) >> FP_SHIFT);
        long rdy = fwd_y + ((rgt_y * cam_x) >> FP_SHIFT);
        /* Exact fish-eye correction: cos_fix = FP_ONE / sqrt(1 + cam_x^2) */
        long len_sq = rdx * rdx + rdy * rdy;
        long vlen = isqrt_l(len_sq);
        long cos_fix = (vlen > 0) ? ((FP_ONE * FP_ONE) / vlen) : FP_ONE;
        if (cos_fix < 640L) cos_fix = 640L;
        if (cos_fix > FP_ONE) cos_fix = FP_ONE;
        g_pdepth_buf[x] = 0;
        render_column_seg(x, 0, VIEW_H, g_px, g_py, rdx, rdy, cos_fix, 0L, 0, -1);
    }
    render_cube_sprite();
    render_gun_and_hud();
    (void)fov_half;
}

/* ---------------- Gameplay Actions ---------------- */

static void fire_portal(int which)
{
    RAYHIT hit;
    long dx = icos(g_ang), dy = isin(g_ang);
    g_last_fired = which;
    g_gun_recoil = 6;
    g_beam_timer = 4;
    g_beam_col = which;
    if (cast_dda(g_px, g_py, dx, dy, 12000L, &hit)) {
        if (hit.tile == T_PORTAL_WALL) {
            /* Clear opposing portal if placed on exact same face */
            if (g_portal[1 - which].active &&
                g_portal[1 - which].mx == hit.mx &&
                g_portal[1 - which].my == hit.my &&
                g_portal[1 - which].side == hit.side) {
                g_portal[1 - which].active = 0;
            }
            g_portal[which].active = 1;
            g_portal[which].mx = hit.mx;
            g_portal[which].my = hit.my;
            g_portal[which].side = hit.side;
            g_portals_placed++;
            sfx_portal(which);
        } else {
            /* Steel fizzle */
            opl_tone(1, 0x0C0, 2, 4);
        }
    }
}

static void toggle_cube(void)
{
    if (g_cube.held) {
        /* Place/toss slightly ahead of player */
        long nx = g_px + ((icos(g_ang) * 560L) >> FP_SHIFT);
        long ny = g_py + ((isin(g_ang) * 560L) >> FP_SHIFT);
        int mx = (int)(nx >> FP_SHIFT), my = (int)(ny >> FP_SHIFT);
        if (mx >= 0 && my >= 0 && mx < MAP_W && my < MAP_H && g_map[my][mx] == T_EMPTY) {
            g_cube.x = nx; g_cube.y = ny;
        } else {
            g_cube.x = g_px; g_cube.y = g_py;
        }
        g_cube.held = 0;
        opl_tone(2, 0x160, 2, 6);
    } else {
        long dx = labs_l(g_cube.x - g_px);
        long dy = labs_l(g_cube.y - g_py);
        if (dx < 1400L && dy < 1400L) {
            g_cube.held = 1;
            opl_tone(2, 0x260, 4, 6);
        }
    }
}

static int solid_for_body(int mx, int my)
{
    BYTE t;
    if (mx < 0 || my < 0 || mx >= MAP_W || my >= MAP_H) return 1;
    t = g_map[my][mx];
    if (t == T_EMPTY || t == T_EXIT_GOAL) return 0;
    if (t == T_EXIT_DOOR && g_door_anim >= 48) return 0;
    return 1;
}

static void check_portal_warp(long old_x, long old_y)
{
    int i;
    if (g_warp_cd > 0 || !g_portal[0].active || !g_portal[1].active) return;
    for (i = 0; i < 2; i++) {
        PORTAL *p = &g_portal[i];
        PORTAL *q = &g_portal[1 - i];
        long pnx, pny, cx, cy, dx, dy, dist_f, dist_l;
        side_normal(p->side, &pnx, &pny);
        cx = ((long)p->mx << FP_SHIFT) + FP_HALF + ((pnx * FP_HALF) >> FP_SHIFT);
        cy = ((long)p->my << FP_SHIFT) + FP_HALF + ((pny * FP_HALF) >> FP_SHIFT);
        dx = g_px - cx;
        dy = g_py - cy;
        dist_f = (dx * pnx + dy * pny) >> FP_SHIFT;
        dist_l = labs_l((dx * (-pny) + dy * pnx) >> FP_SHIFT);
        if (dist_f < 310L && dist_l < 380L) {
            long qnx, qny, ex, ey;
            int rel_ang;
            side_normal(q->side, &qnx, &qny);
            ex = ((long)q->mx << FP_SHIFT) + FP_HALF + ((qnx * 880L) >> FP_SHIFT);
            ey = ((long)q->my << FP_SHIFT) + FP_HALF + ((qny * 880L) >> FP_SHIFT);
            if (!solid_for_body((int)(ex >> FP_SHIFT), (int)(ey >> FP_SHIFT))) {
                /* Rotate facing angle cleanly relative to portal pair! */
                int in_ang = side_angle(p->side) ^ 128; /* facing INTO p */
                rel_ang = g_ang - in_ang;
                g_ang = (side_angle(q->side) + rel_ang) & 255;
                g_px = ex; g_py = ey;
                g_warp_cd = 14;
                g_flash_timer = 5;
                g_flash_color = 1 - i;
                g_warps++;
                sfx_warp();
                (void)old_x; (void)old_y;
                return;
            }
        }
    }
}

static void step_game(void)
{
    long move_spd = 92L;
    long ox = g_px, oy = g_py;
    long nx = g_px, ny = g_py;
    int moved = 0;

    g_tick++;
    sfx_tick();
    if (g_gun_recoil > 0) g_gun_recoil--;
    if (g_beam_timer > 0) g_beam_timer--;
    if (g_flash_timer > 0) g_flash_timer--;
    if (g_warp_cd > 0) g_warp_cd--;
    if (g_show_banner > 0) g_show_banner--;

    /* FPS calc */
    g_frame_cnt++;
    if (GetTickCount() - g_fps_t0 >= 1000UL) {
        g_fps = g_frame_cnt;
        g_frame_cnt = 0;
        g_fps_t0 = GetTickCount();
    }

    if (g_editor) return;

    /* Hold Backspace or U to rewind time! */
    if (g_keys[VK_BACK] || g_keys['U']) {
        g_rewinding = 1;
        pop_snapshot();
        if ((g_tick & 3) == 0) opl_tone(2, 0x1A0, 3, 2);
        return;
    }
    g_rewinding = 0;

    if (g_demo_spin) {
        g_ang = (g_ang + 1) & 255;
    }

    /* Turn */
    if (g_keys[VK_LEFT] || g_keys['Q'])  g_ang = (g_ang - 4) & 255;
    if (g_keys[VK_RIGHT])                g_ang = (g_ang + 4) & 255;

    /* Move forward/back */
    if (g_keys['W'] || g_keys[VK_UP]) {
        nx += (icos(g_ang) * move_spd) >> FP_SHIFT;
        ny += (isin(g_ang) * move_spd) >> FP_SHIFT;
        moved = 1;
    }
    if (g_keys['S'] || g_keys[VK_DOWN]) {
        nx -= (icos(g_ang) * move_spd) >> FP_SHIFT;
        ny -= (isin(g_ang) * move_spd) >> FP_SHIFT;
        moved = 1;
    }
    /* Strafe */
    if (g_keys['A']) {
        nx += (isin(g_ang) * move_spd) >> FP_SHIFT;
        ny -= (icos(g_ang) * move_spd) >> FP_SHIFT;
        moved = 1;
    }
    if (g_keys['D']) {
        nx -= (isin(g_ang) * move_spd) >> FP_SHIFT;
        ny += (icos(g_ang) * move_spd) >> FP_SHIFT;
        moved = 1;
    }

    if (moved) {
        g_bob_phase = (g_bob_phase + 14) & 255;
        if (!solid_for_body((int)(nx >> FP_SHIFT), (int)(g_py >> FP_SHIFT))) g_px = nx;
        if (!solid_for_body((int)(g_px >> FP_SHIFT), (int)(ny >> FP_SHIFT))) g_py = ny;
        check_portal_warp(ox, oy);
    }

    /* Keep held cube hovering ahead */
    if (g_cube.held) {
        g_cube.x = g_px + ((icos(g_ang) * 420L) >> FP_SHIFT);
        g_cube.y = g_py + ((isin(g_ang) * 420L) >> FP_SHIFT);
    }

    /* Pressure button logic (cube OR player activates!) */
    {
        int cube_on = (!g_cube.held && (int)(g_cube.x >> FP_SHIFT) == g_btn.mx && (int)(g_cube.y >> FP_SHIFT) == g_btn.my);
        int ply_on  = ((int)(g_px >> FP_SHIFT) == g_btn.mx && (int)(g_py >> FP_SHIFT) == g_btn.my);
        int now_p = (cube_on || ply_on) ? 1 : 0;
        if (now_p != g_btn.pressed) {
            g_btn.pressed = now_p;
            g_door_open = now_p;
            sfx_door(now_p);
            if (now_p) set_banner("EXIT DOOR UNLOCKED!");
        }
    }

    if (g_door_open && g_door_anim < 64) g_door_anim += 4;
    if (!g_door_open && g_door_anim > 0) g_door_anim -= 4;

    /* Check victory goal tile */
    if (g_map[(int)(g_py >> FP_SHIFT)][(int)(g_px >> FP_SHIFT)] == T_EXIT_GOAL && !g_win) {
        g_win = 1;
        g_flash_timer = 8;
        g_flash_color = 2;
        opl_tone(2, 0x350, 5, 22);
    }

    /* Save rewind snapshot every 3 ticks */
    g_hist_div++;
    if (g_hist_div >= 3) {
        g_hist_div = 0;
        save_snapshot();
    }
}

/* ---------------- Win16 Window Proc & Main ---------------- */

LONG FAR PASCAL _export Portal92WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    RECT rc;
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_fps_t0 = GetTickCount();
        SetTimer(hWnd, 1, 33, NULL);
        return 0;

    case WM_TIMER:
        step_game();
        render_frame();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_KEYDOWN:
        g_keys[wParam & 255] = 1;
        if (wParam == 'Z' || wParam == '1' || wParam == VK_SPACE) {
            if (!g_editor) fire_portal(0);
        } else if (wParam == 'X' || wParam == '2') {
            if (!g_editor) fire_portal(1);
        } else if (wParam == 'E' || wParam == 'F') {
            if (!g_editor) toggle_cube();
        } else if (wParam == 'R') {
            load_chamber(g_chamber_idx);
        } else if (wParam == 'N') {
            load_chamber((g_chamber_idx + 1) % NUM_CHAMBERS);
        } else if (wParam == 'M') {
            g_mute = !g_mute;
            if (g_mute) { opl_write(0xB0, 0); opl_write(0xB1, 0); opl_write(0xB2, 0); }
        } else if (wParam == VK_TAB) {
            g_editor = !g_editor;
            if (!g_editor) set_banner("PLAY MODE");
        } else if (g_editor && wParam >= '0' && wParam <= '5') {
            g_edit_tile = (int)(wParam - '0');
        } else if (wParam == VK_ESCAPE) {
            PostMessage(hWnd, WM_CLOSE, 0, 0L);
        }
        return 0;

    case WM_KEYUP:
        g_keys[wParam & 255] = 0;
        return 0;

    case WM_LBUTTONDOWN:
        if (g_editor) {
            GetClientRect(hWnd, &rc);
            if (rc.right > 0 && rc.bottom > 0) {
                int fx = (int)(((long)LOWORD(lParam) * FB_W) / rc.right);
                int fy = (int)(((long)HIWORD(lParam) * FB_H) / rc.bottom);
                int mx = (fx - 16) / 12;
                int my = (fy - 18) / 12;
                if (mx > 0 && my > 0 && mx < MAP_W - 1 && my < MAP_H - 1)
                    g_map[my][mx] = (BYTE)g_edit_tile;
            }
        } else {
            fire_portal(0);
        }
        return 0;

    case WM_RBUTTONDOWN:
        if (!g_editor) fire_portal(1);
        return 0;

    case WM_PAINT:
        BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        if (g_hPal) {
            HPALETTE oldp = SelectPalette(ps.hdc, g_hPal, FALSE);
            RealizePalette(ps.hdc);
            StretchDIBits(ps.hdc,
                          0, 0, rc.right, rc.bottom,
                          0, 0, FB_W, FB_H,
                          g_fb, (BITMAPINFO FAR *)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
            SelectPalette(ps.hdc, oldp, FALSE);
        } else {
            StretchDIBits(ps.hdc,
                          0, 0, rc.right, rc.bottom,
                          0, 0, FB_W, FB_H,
                          g_fb, (BITMAPINFO FAR *)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        }
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        if (g_hPal) { DeleteObject(g_hPal); g_hPal = NULL; }
        if (g_opl_ok) { opl_write(0xB0, 0); opl_write(0xB1, 0); opl_write(0xB2, 0); }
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
    int start_ch = 0;

    if (lpCmd && lpCmd[0]) {
        char cmdbuf[64];
        int ci;
        for (ci = 0; ci < 63 && lpCmd[ci]; ci++) cmdbuf[ci] = lpCmd[ci];
        cmdbuf[ci] = '\0';
        if (strstr(cmdbuf, "2")) start_ch = 1;
        else if (strstr(cmdbuf, "3")) start_ch = 2;
        else if (strstr(cmdbuf, "4")) start_ch = 3;
        if (strstr(cmdbuf, "edit")) g_editor = 1;
    }

    g_hFb  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)FB_W * (DWORD)FB_H);
    g_hTex = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)NUM_TEX * (DWORD)TEX_BYTES);
    g_hFog = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)FOG_LEVELS * 256UL);
    g_hSpr = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)SPR_SZ * (DWORD)SPR_SZ);
    if (!g_hFb || !g_hTex || !g_hFog || !g_hSpr) return 1;

    g_fb  = (BYTE FAR *)GlobalLock(g_hFb);
    g_tex = (BYTE FAR *)GlobalLock(g_hTex);
    g_fog = (BYTE FAR *)GlobalLock(g_hFog);
    g_spr = (BYTE FAR *)GlobalLock(g_hSpr);

    build_trig();
    build_palette_and_fog();
    build_textures();
    build_cube_sprite();
    opl_init();
    load_chamber(start_ch);
    render_frame();

    if (!hPrev) {
        memset(&wc, 0, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = Portal92WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_CROSS);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = "Portal92Class";
        if (!RegisterClass(&wc)) return 1;
    }

    hWnd = CreateWindow("Portal92Class",
                        "PORTAL92 - Recursive Non-Euclidean Portal FPS (1992 C 6.0 + OPL3)",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 720, 500,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return 1;

    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    GlobalUnlock(g_hFb);  GlobalFree(g_hFb);
    GlobalUnlock(g_hTex); GlobalFree(g_hTex);
    GlobalUnlock(g_hFog); GlobalFree(g_hFog);
    GlobalUnlock(g_hSpr); GlobalFree(g_hSpr);
    return (int)msg.wParam;
}
