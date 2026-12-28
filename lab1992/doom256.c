#include <windows.h>
#include <conio.h>
#include <string.h>

/*
 * DOOM256.EXE - 256-Color Texture-Mapped Raycaster for Windows 3.1 (1992)
 *
 * Pure ANSI C89 / MSC 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - 320x200 8bpp bottom-up DIB (64,000 bytes, single 64KB segment)
 *   - Custom 256-color palette with 16-level precomputed RGB distance-fog LUT
 *   - Procedural 64x64 brick, tech, blast door, stone, terminal, floor, ceiling
 *   - Fixed-point DDA raycaster + perspective floor & ceiling casting
 *   - Sprite enemies with AI chase/attack, hitscan shooting (Space), pickups
 *   - Smooth keyboard state, mini-map, weapon bob/flash, FPS counter
 *   - Real-time Yamaha OPL3 (0x388/0x389) synth bassline & combat SFX
 */

#define FB_W        320
#define FB_H        200
#define VIEW_H      176
#define HUD_H       24
#define MAP_W       16
#define MAP_H       16
#define TEX_SZ      64
#define TEX_BYTES   4096
#define NUM_TEX     7
#define FOG_LEVELS  16
#define SPR_SZ      32
#define MAX_ENEMIES 6
#define MAX_ITEMS   4

#define FP_ONE      4096L
#define FP_SHIFT    12

/* Palette layout: 8 ramps x 32 shades = 256 colors (index 0 = deep fog black) */
#define RAMP_BRICK  0    /*   0..31: weathered red brick */
#define RAMP_STONE  32   /*  32..63: cool ashlar stone */
#define RAMP_TECH   64   /*  64..95: steel blue-gray tech panels */
#define RAMP_DOOR   96   /*  96..127: brass / amber caution door */
#define RAMP_GREEN  128  /* 128..159: bio-terminal / acid green */
#define RAMP_FLOOR  160  /* 160..191: warm slate floor & ceiling */
#define RAMP_FIRE   192  /* 192..223: plasma / muzzle flash / lava amber */
#define RAMP_DEMON  224  /* 224..255: enemy armor / blood / skin / UI */

typedef struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[256];
} DIB256;

typedef struct {
    long x;
    long y;
    int  hp;
    int  alive;
    int  state;      /* 0=patrol, 1=chase, 2=attack */
    int  hurt_timer;
    int  atk_timer;
    int  anim;
    int  type;       /* 0=security bot, 1=cyber-imp */
} ENEMY;

typedef struct {
    long x;
    long y;
    int  kind;       /* 0=medkit, 1=ammo */
    int  active;
} ITEM;

/* Far memory buffers (each strictly < 65536 bytes for safe FAR * indexing) */
static HGLOBAL      g_hFb = NULL;
static HGLOBAL      g_hTex = NULL;
static HGLOBAL      g_hFog = NULL;
static BYTE FAR    *g_fb = NULL;
static BYTE FAR    *g_tex = NULL;
static BYTE FAR    *g_fog = NULL;

static DIB256       g_bmi;
static int          g_zbuf[FB_W];
static BYTE         g_keys[256];
static int          g_sin[256];

/* Map: 0=empty, 1=brick, 2=tech, 3=door, 4=stone, 5=terminal */
static BYTE g_map[MAP_H][MAP_W] = {
    {1,1,1,1,4,4,4,4,2,2,2,2,1,1,1,1},
    {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,0,0,0,2,5,2,0,0,0,1},
    {1,0,0,1,1,3,1,0,0,0,0,0,0,4,0,1},
    {4,0,0,1,0,0,1,0,0,0,0,0,0,4,0,4},
    {4,0,0,0,0,0,1,0,0,2,0,0,0,0,0,4},
    {4,0,0,1,0,0,3,0,0,2,0,0,2,2,0,4},
    {4,0,0,1,1,1,1,0,0,0,0,0,2,5,0,2},
    {2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2},
    {2,0,0,5,2,0,0,0,1,3,1,0,0,0,0,2},
    {2,0,0,0,2,0,0,0,1,0,1,0,0,4,0,2},
    {2,0,0,0,3,0,0,0,1,0,1,0,0,4,0,1},
    {1,0,0,0,2,0,0,0,0,0,0,0,0,0,0,1},
    {1,0,4,0,0,0,0,0,0,0,0,4,0,0,0,1},
    {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
    {1,1,1,1,4,4,4,2,2,2,2,1,1,1,1,1}
};

static BYTE g_door[MAP_H][MAP_W];
static BYTE g_door_tgt[MAP_H][MAP_W];

/* Player state in 20.12 fixed point */
static long g_px = 6144L;      /* tile 1.5 */
static long g_py = 6144L;      /* tile 1.5 */
static int  g_ang = 96;        /* 0..1023 */
static int  g_hp = 100;
static int  g_ammo = 24;
static int  g_score = 0;
static int  g_bob = 0;
static int  g_bob_phase = 0;
static int  g_flash_fire = 0;
static int  g_flash_hurt = 0;
static int  g_recoil = 0;
static int  g_fire_cd = 0;
static int  g_tick = 0;
static int  g_mute = 0;
static int  g_sfx_timer = 0;
static int  g_bass_step = 0;
static int  g_bass_div = 0;
static int  g_fps = 0;
static int  g_frame_cnt = 0;
static DWORD g_fps_tick = 0;
static int  g_enemies_left = MAX_ENEMIES;
static int  g_game_over = 0;
static int  g_victory = 0;

static ENEMY g_enemies[MAX_ENEMIES];
static ITEM  g_items[MAX_ITEMS];

/* Classic minor-key synth bass riff (F-number low/high pairs for octave 2) */
static WORD g_bass_notes[16] = {
    344, 344, 688, 344, 344, 612, 344, 344,
    546, 344, 344, 515, 344, 344, 546, 578
};

static void init_trig(void)
{
    /* Quarter-wave sine table scaled to 4096 (64 entries = 90 degrees) */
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

static long sin_fp(int a1024)
{
    int idx, frac, v0, v1;
    a1024 &= 1023;
    idx = a1024 >> 2;
    frac = a1024 & 3;
    v0 = g_sin[idx];
    v1 = g_sin[(idx + 1) & 255];
    return (long)(v0 + (((v1 - v0) * frac) >> 2));
}

static long cos_fp(int a1024)
{
    return sin_fp(a1024 + 256);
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

    /* Ch 0: Punchy sawtooth synth bass */
    opl_write(0x20, 0x01);
    opl_write(0x40, 0x10);
    opl_write(0x60, 0xF4);
    opl_write(0x80, 0x67);
    opl_write(0xE0, 0x01);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x0C);
    opl_write(0x63, 0xF5);
    opl_write(0x83, 0x57);
    opl_write(0xE3, 0x02);
    opl_write(0xC0, 0x08);

    /* Ch 1: Shotgun/plasma blast */
    opl_write(0x21, 0x00);
    opl_write(0x41, 0x04);
    opl_write(0x61, 0xF6);
    opl_write(0x81, 0xD8);
    opl_write(0x24, 0x01);
    opl_write(0x44, 0x02);
    opl_write(0x64, 0xF4);
    opl_write(0x84, 0xB6);
    opl_write(0xC1, 0x0E);

    /* Ch 2: Enemy hit / hurt chirp */
    opl_write(0x22, 0x03);
    opl_write(0x42, 0x0E);
    opl_write(0x62, 0xF5);
    opl_write(0x82, 0xA8);
    opl_write(0x25, 0x01);
    opl_write(0x45, 0x0A);
    opl_write(0x65, 0xF4);
    opl_write(0x85, 0x98);
    opl_write(0xC2, 0x0C);

    /* Ch 3: Door servo */
    opl_write(0x28, 0x02);
    opl_write(0x48, 0x16);
    opl_write(0x68, 0xC4);
    opl_write(0x88, 0x65);
    opl_write(0x2B, 0x01);
    opl_write(0x4B, 0x10);
    opl_write(0x6B, 0xD3);
    opl_write(0x8B, 0x64);
    opl_write(0xC3, 0x0A);
}

static void opl_silence(void)
{
    opl_write(0xB0, 0x00);
    opl_write(0xB1, 0x00);
    opl_write(0xB2, 0x00);
    opl_write(0xB3, 0x00);
}

static void opl_sfx_fire(void)
{
    if (g_mute) return;
    opl_write(0xB1, 0x00);
    opl_write(0xA1, 0xB8);
    opl_write(0xB1, 0x20 | (1 << 2) | 0x01);
    g_sfx_timer = 5;
}

static void opl_sfx_hit(int killed)
{
    WORD fn;
    if (g_mute) return;
    fn = killed ? 190 : 390;
    opl_write(0xB2, 0x00);
    opl_write(0xA2, (BYTE)(fn & 0xFF));
    opl_write(0xB2, (BYTE)(0x20 | ((killed ? 1 : 2) << 2) | ((fn >> 8) & 3)));
    g_sfx_timer = 6;
}

static void opl_sfx_door(int opening)
{
    WORD fn;
    if (g_mute) return;
    fn = opening ? 440 : 300;
    opl_write(0xB3, 0x00);
    opl_write(0xA3, (BYTE)(fn & 0xFF));
    opl_write(0xB3, (BYTE)(0x20 | (3 << 2) | ((fn >> 8) & 3)));
    g_sfx_timer = 8;
}

static void opl_bass_tick(void)
{
    WORD fn;
    if (g_mute || g_game_over) {
        opl_write(0xB0, 0x00);
        return;
    }
    g_bass_div++;
    if (g_bass_div < 4) {
        if (g_bass_div == 3) opl_write(0xB0, 0x00);
        return;
    }
    g_bass_div = 0;
    fn = g_bass_notes[g_bass_step & 15];
    g_bass_step = (g_bass_step + 1) & 15;
    opl_write(0xB0, 0x00);
    opl_write(0xA0, (BYTE)(fn & 0xFF));
    opl_write(0xB0, (BYTE)(0x20 | (1 << 2) | ((fn >> 8) & 3)));
}

static BYTE clamp_byte(int v)
{
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (BYTE)v;
}

static void build_palette_and_fog(void)
{
    static int base_rgb[8][3] = {
        { 210,  62,  46 }, /* 0: RAMP_BRICK */
        { 188, 192, 202 }, /* 1: RAMP_STONE */
        { 104, 158, 206 }, /* 2: RAMP_TECH  */
        { 238, 182,  52 }, /* 3: RAMP_DOOR  */
        {  56, 224, 118 }, /* 4: RAMP_GREEN */
        { 126, 118, 108 }, /* 5: RAMP_FLOOR */
        { 255, 210,  96 }, /* 6: RAMP_FIRE  */
        { 226,  84,  92 }  /* 7: RAMP_DEMON */
    };
    int ramp, shade, idx, r, g, b, fog, target_idx;
    int fog_r, fog_g, fog_b;

    fog_r = 10;
    fog_g = 10;
    fog_b = 20;

    memset(&g_bmi, 0, sizeof(g_bmi));
    g_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    g_bmi.bmiHeader.biWidth = FB_W;
    g_bmi.bmiHeader.biHeight = FB_H;
    g_bmi.bmiHeader.biPlanes = 1;
    g_bmi.bmiHeader.biBitCount = 8;
    g_bmi.bmiHeader.biCompression = BI_RGB;
    g_bmi.bmiHeader.biClrUsed = 256;
    g_bmi.bmiHeader.biClrImportant = 256;

    for (ramp = 0; ramp < 8; ramp++) {
        for (shade = 0; shade < 32; shade++) {
            idx = ramp * 32 + shade;
            r = fog_r + ((base_rgb[ramp][0] - fog_r) * shade) / 31;
            g = fog_g + ((base_rgb[ramp][1] - fog_g) * shade) / 31;
            b = fog_b + ((base_rgb[ramp][2] - fog_b) * shade) / 31;
            if (ramp == 6 && shade > 24) {
                /* Hot plasma core goes bright white-yellow */
                r = 255;
                g = clamp_byte(215 + (shade - 24) * 5);
                b = clamp_byte(110 + (shade - 24) * 20);
            }
            if (ramp == 1 && shade == 31) {
                r = 248; g = 248; b = 252;
            }
            if (ramp == 0 && shade == 0) {
                r = fog_r; g = fog_g; b = fog_b;
            }
            g_bmi.bmiColors[idx].rgbRed = clamp_byte(r);
            g_bmi.bmiColors[idx].rgbGreen = clamp_byte(g);
            g_bmi.bmiColors[idx].rgbBlue = clamp_byte(b);
            g_bmi.bmiColors[idx].rgbReserved = 0;
        }
    }

    /* Precompute 16-level distance fog LUT */
    for (fog = 0; fog < FOG_LEVELS; fog++) {
        for (ramp = 0; ramp < 8; ramp++) {
            for (shade = 0; shade < 32; shade++) {
                idx = ramp * 32 + shade;
                if (ramp == 6 && shade >= 22) {
                    /* Emissive plasma glows through fog slightly */
                    target_idx = ramp * 32 + ((shade * (22 - fog)) / 22);
                } else {
                    target_idx = (shade * (15 - fog)) / 15;
                    if (target_idx == 0) target_idx = 0;
                    else target_idx = ramp * 32 + target_idx;
                }
                g_fog[fog * 256 + idx] = (BYTE)target_idx;
            }
        }
    }
}

static int hash2d(int x, int y)
{
    int n;
    n = x * 37 + y * 91 + (x ^ y) * 13;
    return (n * 17) & 31;
}

static void build_textures(void)
{
    int t, x, y, n, bx, by, dx, dy, d;
    BYTE FAR *p;

    for (t = 0; t < NUM_TEX; t++) {
        p = g_tex + (DWORD)t * TEX_BYTES;
        for (y = 0; y < TEX_SZ; y++) {
            for (x = 0; x < TEX_SZ; x++) {
                n = hash2d(x, y);
                if (t == 0) {
                    /* 0: Running-bond weathered red brick */
                    by = y & 15;
                    bx = (x + ((y >> 4) & 1) * 16) & 31;
                    if (by == 0 || by == 1 || bx == 0 || bx == 1) {
                        p[y * 64 + x] = (BYTE)(RAMP_STONE + 9 + (n & 3));
                    } else {
                        d = 18 + (n & 7);
                        if (by == 2 || bx == 2) d += 5;
                        if (by == 15 || bx == 31) d -= 6;
                        if (((x * 3 + y * 5) & 31) == 0 && y > 40) {
                            p[y * 64 + x] = (BYTE)(RAMP_GREEN + 6 + (n & 3));
                        } else {
                            p[y * 64 + x] = (BYTE)(RAMP_BRICK + (d > 30 ? 30 : d));
                        }
                    }
                } else if (t == 1) {
                    /* 1: Tech beveled steel panel + hazard stripe + LEDs */
                    if (x == 0 || x == 63 || y == 0 || y == 63) {
                        p[y * 64 + x] = (BYTE)(RAMP_TECH + 4);
                    } else if (x == 1 || y == 1) {
                        p[y * 64 + x] = (BYTE)(RAMP_TECH + 27);
                    } else if (y >= 26 && y <= 34) {
                        p[y * 64 + x] = (BYTE)((((x + y) >> 3) & 1) ?
                                               (RAMP_DOOR + 25) : (RAMP_FLOOR + 3));
                    } else if ((x == 6 || x == 57) && (y == 6 || y == 57 || y == 48 || y == 16)) {
                        p[y * 64 + x] = (BYTE)(RAMP_STONE + 29);
                    } else if (y >= 10 && y <= 14 && x >= 18 && x <= 46) {
                        if ((x % 8) < 4) p[y * 64 + x] = (BYTE)(RAMP_GREEN + 28);
                        else p[y * 64 + x] = (BYTE)(RAMP_TECH + 5);
                    } else if (x == 31 || x == 32) {
                        p[y * 64 + x] = (BYTE)(RAMP_TECH + 8);
                    } else {
                        d = 16 + ((y & 7) == 0 ? -3 : 0) + (n & 3);
                        p[y * 64 + x] = (BYTE)(RAMP_TECH + d);
                    }
                } else if (t == 2) {
                    /* 2: Sliding blast door */
                    if (x == 0 || x == 63 || y == 0 || y == 63 || x == 31 || x == 32) {
                        p[y * 64 + x] = (BYTE)(RAMP_FLOOR + 2);
                    } else if (y >= 22 && y <= 36) {
                        p[y * 64 + x] = (BYTE)((((x + y) >> 2) & 1) ?
                                               (RAMP_DOOR + 27) : (RAMP_FLOOR + 4));
                    } else if ((x & 7) == 0) {
                        p[y * 64 + x] = (BYTE)(RAMP_DOOR + 8);
                    } else if (y >= 46 && y <= 50 && x >= 24 && x <= 40) {
                        p[y * 64 + x] = (BYTE)(RAMP_FIRE + 26);
                    } else {
                        d = 14 + ((x & 3) == 1 ? 6 : 0) + (n & 3);
                        p[y * 64 + x] = (BYTE)(RAMP_DOOR + d);
                    }
                } else if (t == 3) {
                    /* 3: Ashlar stone wall */
                    by = y & 15;
                    bx = (x + ((y >> 4) & 1) * 16) & 31;
                    if (by == 0 || bx == 0) {
                        p[y * 64 + x] = (BYTE)(RAMP_STONE + 3);
                    } else if (by == 1 || bx == 1) {
                        p[y * 64 + x] = (BYTE)(RAMP_STONE + 25);
                    } else if (by == 15 || bx == 31) {
                        p[y * 64 + x] = (BYTE)(RAMP_STONE + 8);
                    } else {
                        d = 14 + (n & 7) + (((x ^ y) & 4) ? 2 : 0);
                        p[y * 64 + x] = (BYTE)(RAMP_STONE + (d > 29 ? 29 : d));
                    }
                } else if (t == 4) {
                    /* 4: Bio-computer terminal */
                    if (x < 6 || x > 57 || y < 8 || y > 55) {
                        p[y * 64 + x] = (BYTE)(RAMP_TECH + 10 + (n & 3));
                    } else if (y < 10 || y > 53 || x < 8 || x > 55) {
                        p[y * 64 + x] = (BYTE)(RAMP_STONE + 22);
                    } else if (y >= 16 && y <= 46) {
                        d = 32 + (g_sin[(x * 4) & 255] >> 8);
                        if (y == d || y == d + 1) {
                            p[y * 64 + x] = (BYTE)(RAMP_GREEN + 31);
                        } else if ((y & 1) == 0) {
                            p[y * 64 + x] = (BYTE)(RAMP_GREEN + 12 + (n & 3));
                        } else {
                            p[y * 64 + x] = (BYTE)(RAMP_GREEN + 5);
                        }
                    } else {
                        p[y * 64 + x] = (BYTE)(RAMP_FLOOR + 4);
                    }
                } else if (t == 5) {
                    /* 5: Diamond-plate industrial floor tile */
                    if (x == 0 || y == 0 || x == 32 || y == 32) {
                        p[y * 64 + x] = (BYTE)(RAMP_FLOOR + 5);
                    } else if (((x + y) & 7) == 0 || ((x - y) & 7) == 0) {
                        p[y * 64 + x] = (BYTE)(RAMP_FLOOR + 18);
                    } else {
                        p[y * 64 + x] = (BYTE)(RAMP_FLOOR + 10 + (n & 5));
                    }
                } else {
                    /* 6: Coffered ceiling panel with warm center light */
                    dx = x - 32;
                    dy = y - 32;
                    if (dx < 0) dx = -dx;
                    if (dy < 0) dy = -dy;
                    if (dx < 10 && dy < 10) {
                        p[y * 64 + x] = (BYTE)(RAMP_FIRE + 24 + ((10 - dx) >> 2));
                    } else if (dx < 12 && dy < 12) {
                        p[y * 64 + x] = (BYTE)(RAMP_STONE + 20);
                    } else if (x < 3 || y < 3 || x > 60 || y > 60) {
                        p[y * 64 + x] = (BYTE)(RAMP_TECH + 6);
                    } else {
                        p[y * 64 + x] = (BYTE)(RAMP_FLOOR + 12 + (n & 3));
                    }
                }
            }
        }
    }
}

static void reset_game(void)
{
    int x, y;
    g_px = 6144L;      /* (1.5, 1.5) */
    g_py = 6144L;
    g_ang = 96;
    g_hp = 100;
    g_ammo = 24;
    g_score = 0;
    g_flash_fire = 0;
    g_flash_hurt = 0;
    g_recoil = 0;
    g_fire_cd = 0;
    g_game_over = 0;
    g_victory = 0;
    g_enemies_left = MAX_ENEMIES;

    for (y = 0; y < MAP_H; y++) {
        for (x = 0; x < MAP_W; x++) {
            g_door[y][x] = 0;
            g_door_tgt[y][x] = 0;
        }
    }

    g_enemies[0].x = 7L * FP_ONE + 2048L; g_enemies[0].y = 1L * FP_ONE + 2048L; g_enemies[0].type = 0;
    g_enemies[1].x = 11L * FP_ONE + 2048L; g_enemies[1].y = 5L * FP_ONE + 2048L; g_enemies[1].type = 1;
    g_enemies[2].x = 7L * FP_ONE + 2048L; g_enemies[2].y = 8L * FP_ONE + 2048L; g_enemies[2].type = 0;
    g_enemies[3].x = 2L * FP_ONE + 2048L; g_enemies[3].y = 12L * FP_ONE + 2048L; g_enemies[3].type = 1;
    g_enemies[4].x = 11L * FP_ONE + 2048L; g_enemies[4].y = 12L * FP_ONE + 2048L; g_enemies[4].type = 0;
    g_enemies[5].x = 14L * FP_ONE + 2048L; g_enemies[5].y = 14L * FP_ONE + 2048L; g_enemies[5].type = 1;

    for (x = 0; x < MAX_ENEMIES; x++) {
        g_enemies[x].hp = g_enemies[x].type ? 4 : 3;
        g_enemies[x].alive = 1;
        g_enemies[x].state = 0;
        g_enemies[x].hurt_timer = 0;
        g_enemies[x].atk_timer = 15;
        g_enemies[x].anim = x * 3;
    }

    g_items[0].x = 5L * FP_ONE; g_items[0].y = 5L * FP_ONE + 2048L; g_items[0].kind = 0; g_items[0].active = 1;
    g_items[1].x = 8L * FP_ONE + 2048L; g_items[1].y = 10L * FP_ONE + 2048L; g_items[1].kind = 1; g_items[1].active = 1;
    g_items[2].x = 13L * FP_ONE + 2048L; g_items[2].y = 2L * FP_ONE + 2048L; g_items[2].kind = 0; g_items[2].active = 1;
    g_items[3].x = 5L * FP_ONE + 2048L; g_items[3].y = 13L * FP_ONE + 2048L; g_items[3].kind = 1; g_items[3].active = 1;
}

static int is_blocked(int mx, int my)
{
    if (mx < 0 || mx >= MAP_W || my < 0 || my >= MAP_H) return 1;
    if (g_map[my][mx] == 0) return 0;
    if (g_map[my][mx] == 3 && g_door[my][mx] >= 200) return 0;
    return 1;
}

static void toggle_nearby_door(void)
{
    int px, py, mx, my, dx, dy, d, best_x, best_y, best_d;
    px = (int)(g_px >> FP_SHIFT);
    py = (int)(g_py >> FP_SHIFT);
    best_x = -1;
    best_y = -1;
    best_d = 99;
    for (my = 0; my < MAP_H; my++) {
        for (mx = 0; mx < MAP_W; mx++) {
            if (g_map[my][mx] == 3) {
                dx = mx - px;
                dy = my - py;
                d = dx * dx + dy * dy;
                if (d <= 6 && d < best_d) {
                    best_d = d;
                    best_x = mx;
                    best_y = my;
                }
            }
        }
    }
    if (best_x >= 0) {
        g_door_tgt[best_y][best_x] = (BYTE)(g_door_tgt[best_y][best_x] ? 0 : 240);
        opl_sfx_door(g_door_tgt[best_y][best_x] ? 1 : 0);
    }
}

static void fire_weapon(void)
{
    int i, best_i;
    long dir_x, dir_y, ex, ey, dist, proj, perp, best_dist;

    if (g_game_over || g_fire_cd > 0 || g_ammo <= 0) return;
    g_ammo--;
    g_fire_cd = 6;
    g_flash_fire = 3;
    g_recoil = 5;
    opl_sfx_fire();

    dir_x = cos_fp(g_ang);
    dir_y = sin_fp(g_ang);
    best_i = -1;
    best_dist = 0x7FFFFFFFL;

    for (i = 0; i < MAX_ENEMIES; i++) {
        if (!g_enemies[i].alive) continue;
        ex = g_enemies[i].x - g_px;
        ey = g_enemies[i].y - g_py;
        proj = (ex * dir_x + ey * dir_y) >> FP_SHIFT;
        if (proj < 1024L || proj > 36000L) continue;
        perp = (ex * (-dir_y) + ey * dir_x) >> FP_SHIFT;
        if (perp < 0) perp = -perp;
        /* Generous center cone scaled with distance */
        if (perp < (proj / 6) + 900L && proj < best_dist) {
            best_dist = proj;
            best_i = i;
        }
    }

    if (best_i >= 0) {
        /* Quick LOS check along ray to enemy */
        int steps, s, blocked;
        long sx, sy;
        steps = 16;
        blocked = 0;
        for (s = 1; s < steps; s++) {
            sx = g_px + ((g_enemies[best_i].x - g_px) * s) / steps;
            sy = g_py + ((g_enemies[best_i].y - g_py) * s) / steps;
            if (is_blocked((int)(sx >> FP_SHIFT), (int)(sy >> FP_SHIFT))) {
                blocked = 1;
                break;
            }
        }
        if (!blocked) {
            g_enemies[best_i].hp--;
            g_enemies[best_i].hurt_timer = 5;
            g_enemies[best_i].state = 1;
            dist = best_dist;
            (void)dist;
            if (g_enemies[best_i].hp <= 0) {
                g_enemies[best_i].alive = 0;
                g_enemies_left--;
                g_score += g_enemies[best_i].type ? 250 : 150;
                opl_sfx_hit(1);
                if (g_enemies_left <= 0) {
                    g_victory = 1;
                    g_game_over = 1;
                }
            } else {
                g_score += 25;
                opl_sfx_hit(0);
            }
        }
    }
}

static void update_sim(void)
{
    int moved, mx, my, i;
    long dir_x, dir_y, plane_x, plane_y, nx, ny, speed;
    long ex, ey, dsq, step;

    g_tick++;
    if (g_sfx_timer > 0) {
        g_sfx_timer--;
        if (g_sfx_timer == 0) {
            opl_write(0xB1, 0x00);
            opl_write(0xB2, 0x00);
            opl_write(0xB3, 0x00);
        }
    }
    opl_bass_tick();

    if (g_flash_fire > 0) g_flash_fire--;
    if (g_flash_hurt > 0) g_flash_hurt--;
    if (g_recoil > 0) g_recoil--;
    if (g_fire_cd > 0) g_fire_cd--;

    if (g_game_over) return;

    /* Doors */
    for (my = 0; my < MAP_H; my++) {
        for (mx = 0; mx < MAP_W; mx++) {
            if (g_map[my][mx] == 3) {
                if (g_door[my][mx] < g_door_tgt[my][mx]) {
                    if ((int)g_door[my][mx] + 20 >= g_door_tgt[my][mx])
                        g_door[my][mx] = g_door_tgt[my][mx];
                    else
                        g_door[my][mx] = (BYTE)(g_door[my][mx] + 20);
                } else if (g_door[my][mx] > g_door_tgt[my][mx]) {
                    if (g_door[my][mx] <= g_door_tgt[my][mx] + 20)
                        g_door[my][mx] = g_door_tgt[my][mx];
                    else
                        g_door[my][mx] = (BYTE)(g_door[my][mx] - 20);
                }
            }
        }
    }

    /* Turning */
    if (g_keys[VK_LEFT] || g_keys['A']) g_ang = (g_ang + 20) & 1023;
    if (g_keys[VK_RIGHT] || g_keys['D']) g_ang = (g_ang - 20) & 1023;

    /* Movement */
    dir_x = cos_fp(g_ang);
    dir_y = sin_fp(g_ang);
    plane_x = -dir_y;
    plane_y = dir_x;
    speed = 390L;
    moved = 0;
    nx = g_px;
    ny = g_py;

    if (g_keys[VK_UP] || g_keys['W']) {
        nx += (dir_x * speed) >> FP_SHIFT;
        ny += (dir_y * speed) >> FP_SHIFT;
        moved = 1;
    }
    if (g_keys[VK_DOWN] || g_keys['S']) {
        nx -= (dir_x * speed) >> FP_SHIFT;
        ny -= (dir_y * speed) >> FP_SHIFT;
        moved = 1;
    }
    if (g_keys['Q']) {
        nx += (plane_x * speed) >> FP_SHIFT;
        ny += (plane_y * speed) >> FP_SHIFT;
        moved = 1;
    }

    if (moved) {
        if (!is_blocked((int)((nx + (nx > g_px ? 768L : -768L)) >> FP_SHIFT),
                        (int)(g_py >> FP_SHIFT))) {
            g_px = nx;
        }
        if (!is_blocked((int)(g_px >> FP_SHIFT),
                        (int)((ny + (ny > g_py ? 768L : -768L)) >> FP_SHIFT))) {
            g_py = ny;
        }
        g_bob_phase = (g_bob_phase + 28) & 1023;
        g_bob = (int)(sin_fp(g_bob_phase) >> 10);
    } else {
        if (g_bob > 0) g_bob--;
        else if (g_bob < 0) g_bob++;
    }

    /* Pickups */
    for (i = 0; i < MAX_ITEMS; i++) {
        if (!g_items[i].active) continue;
        ex = (g_items[i].x - g_px) >> 6;
        ey = (g_items[i].y - g_py) >> 6;
        if (ex * ex + ey * ey < 2600L) {
            g_items[i].active = 0;
            if (g_items[i].kind == 0) {
                g_hp += 30;
                if (g_hp > 100) g_hp = 100;
            } else {
                g_ammo += 12;
            }
            g_score += 50;
            opl_sfx_door(1);
        }
    }

    /* Enemy AI */
    for (i = 0; i < MAX_ENEMIES; i++) {
        if (!g_enemies[i].alive) continue;
        g_enemies[i].anim++;
        if (g_enemies[i].hurt_timer > 0) g_enemies[i].hurt_timer--;
        ex = (g_px - g_enemies[i].x) >> 6;
        ey = (g_py - g_enemies[i].y) >> 6;
        dsq = ex * ex + ey * ey;
        if (dsq < 180000L) g_enemies[i].state = 1;
        if (g_enemies[i].state == 1 && dsq > 4200L) {
            step = g_enemies[i].type ? 95L : 115L;
            if (ex > 20) nx = g_enemies[i].x + step;
            else if (ex < -20) nx = g_enemies[i].x - step;
            else nx = g_enemies[i].x;
            if (ey > 20) ny = g_enemies[i].y + step;
            else if (ey < -20) ny = g_enemies[i].y - step;
            else ny = g_enemies[i].y;
            if (!is_blocked((int)(nx >> FP_SHIFT), (int)(g_enemies[i].y >> FP_SHIFT)))
                g_enemies[i].x = nx;
            if (!is_blocked((int)(g_enemies[i].x >> FP_SHIFT), (int)(ny >> FP_SHIFT)))
                g_enemies[i].y = ny;
        }
        if (dsq < 20000L) {
            g_enemies[i].atk_timer--;
            if (g_enemies[i].atk_timer <= 0) {
                g_enemies[i].atk_timer = 18;
                g_hp -= g_enemies[i].type ? 12 : 8;
                g_flash_hurt = 4;
                opl_sfx_hit(0);
                if (g_hp <= 0) {
                    g_hp = 0;
                    g_game_over = 1;
                    g_victory = 0;
                }
            }
        }
    }
}

static void draw_pixel(int x, int y, BYTE col)
{
    if (x >= 0 && x < FB_W && y >= 0 && y < FB_H) {
        g_fb[(DWORD)y * FB_W + x] = col;
    }
}

static void fill_rect(int x0, int y0, int x1, int y1, BYTE col)
{
    int x, y;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > FB_W) x1 = FB_W;
    if (y1 > FB_H) y1 = FB_H;
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            g_fb[(DWORD)y * FB_W + x] = col;
        }
    }
}

static BYTE enemy_pixel(int u, int v, int type, int frame, int hurt)
{
    int dx, dy, legs;
    BYTE armor, trim, visor;
    if (hurt) {
        armor = RAMP_FIRE + 29;
        trim = RAMP_FIRE + 24;
        visor = RAMP_STONE + 31;
    } else if (type == 0) {
        armor = RAMP_TECH + 20;
        trim = RAMP_STONE + 27;
        visor = RAMP_FIRE + 26;
    } else {
        armor = RAMP_DEMON + 20;
        trim = RAMP_DOOR + 23;
        visor = RAMP_GREEN + 29;
    }
    dx = u - 16;
    if (dx < 0) dx = -dx;
    dy = v;
    legs = (frame & 8) ? 2 : -2;

    /* Head & horns (high v = top) */
    if (v >= 22 && v <= 29 && dx <= 5) {
        if (v == 26 && (u == 13 || u == 14 || u == 18 || u == 19)) return visor;
        if (type == 1 && v >= 27 && dx >= 4) return trim;
        return (BYTE)(armor + ((dx < 3) ? 4 : -4));
    }
    if (type == 1 && v >= 28 && v <= 31 && (dx == 5 || dx == 6)) return trim;
    /* Torso */
    if (v >= 11 && v <= 22 && dx <= 8) {
        if (v >= 16 && v <= 19 && dx <= 2) return visor;
        if (v == 13 || v == 21) return trim;
        return (BYTE)(armor + ((dx < 4) ? 2 : -6));
    }
    /* Arms */
    if (v >= 12 && v <= 20 && dx >= 9 && dx <= 12) {
        if (v == 13 && u > 24) return RAMP_STONE + 28;
        return (BYTE)(armor - 4);
    }
    /* Legs */
    if (v >= 2 && v <= 10) {
        if ((u >= 9 && u <= 13 && v >= (frame & 8 ? 2 : 4)) ||
            (u >= 19 && u <= 23 && v >= (frame & 8 ? 4 : 2))) {
            (void)legs;
            return (BYTE)(v <= 4 ? RAMP_FLOOR + 6 : armor - 6);
        }
    }
    (void)dy;
    return 0; /* transparent */
}

static void render_sprites(long dir_x, long dir_y, long plane_x, long plane_y)
{
    int order[MAX_ENEMIES + MAX_ITEMS];
    long dists[MAX_ENEMIES + MAX_ITEMS];
    int count, i, j, idx, sx, sy, spr_h, spr_w, x0, x1, y0, y1, u, v, fog;
    long spx, spy, inv_det, tx, ty, tmp;
    BYTE col;
    BYTE FAR *fog_row;

    count = 0;
    for (i = 0; i < MAX_ENEMIES; i++) {
        if (!g_enemies[i].alive) continue;
        spx = (g_enemies[i].x - g_px) >> 4;
        spy = (g_enemies[i].y - g_py) >> 4;
        order[count] = i;
        dists[count] = spx * spx + spy * spy;
        count++;
    }
    for (i = 0; i < MAX_ITEMS; i++) {
        if (!g_items[i].active) continue;
        spx = (g_items[i].x - g_px) >> 4;
        spy = (g_items[i].y - g_py) >> 4;
        order[count] = 100 + i;
        dists[count] = spx * spx + spy * spy;
        count++;
    }

    /* Sort back-to-front */
    for (i = 0; i < count; i++) {
        for (j = i + 1; j < count; j++) {
            if (dists[j] > dists[i]) {
                tmp = dists[i]; dists[i] = dists[j]; dists[j] = tmp;
                idx = order[i]; order[i] = order[j]; order[j] = idx;
            }
        }
    }

    inv_det = (plane_x * dir_y - dir_x * plane_y) >> FP_SHIFT;
    if (inv_det == 0) inv_det = 1;

    for (i = 0; i < count; i++) {
        idx = order[i];
        if (idx < 100) {
            spx = g_enemies[idx].x - g_px;
            spy = g_enemies[idx].y - g_py;
        } else {
            spx = g_items[idx - 100].x - g_px;
            spy = g_items[idx - 100].y - g_py;
        }
        tx = ((dir_y * spx - dir_x * spy) / inv_det);
        ty = ((-plane_y * spx + plane_x * spy) / inv_det);
        if (ty <= 512L) continue;

        sx = (int)((FB_W / 2) + ((tx * (FB_W / 2)) / ty));
        spr_h = (int)(((long)VIEW_H * FP_ONE) / ty);
        if (idx >= 100) spr_h /= 3;
        if (spr_h < 4) continue;
        if (spr_h > VIEW_H * 2) spr_h = VIEW_H * 2;
        spr_w = spr_h;

        y0 = HUD_H + (VIEW_H / 2) - (spr_h / 2) + g_bob;
        if (idx >= 100) y0 -= spr_h;
        y1 = y0 + spr_h;
        x0 = sx - spr_w / 2;
        x1 = x0 + spr_w;

        fog = (int)(ty >> 11);
        if (fog < 0) fog = 0;
        if (fog >= FOG_LEVELS) fog = FOG_LEVELS - 1;
        fog_row = g_fog + fog * 256;

        for (sy = x0; sy < x1; sy++) {
            if (sy < 0 || sy >= FB_W) continue;
            if ((int)(ty >> 4) >= g_zbuf[sy]) continue;
            u = ((sy - x0) * SPR_SZ) / spr_w;
            for (j = y0; j < y1; j++) {
                if (j < HUD_H || j >= FB_H) continue;
                v = ((j - y0) * SPR_SZ) / spr_h;
                if (idx < 100) {
                    col = enemy_pixel(u, v, g_enemies[idx].type,
                                      g_enemies[idx].anim, g_enemies[idx].hurt_timer);
                } else {
                    if (g_items[idx - 100].kind == 0) {
                        /* Medkit: white box + red cross */
                        if (u < 6 || u > 25 || v < 6 || v > 25) col = 0;
                        else if ((u >= 13 && u <= 18 && v >= 9 && v <= 22) ||
                                 (v >= 13 && v <= 18 && u >= 9 && u <= 22)) col = RAMP_BRICK + 28;
                        else col = RAMP_STONE + 28;
                    } else {
                        /* Ammo crate: olive/gold */
                        if (u < 5 || u > 26 || v < 6 || v > 23) col = 0;
                        else if (v >= 16 && v <= 18) col = RAMP_DOOR + 26;
                        else col = RAMP_GREEN + 16;
                    }
                }
                if (col != 0) {
                    g_fb[(DWORD)j * FB_W + sy] = fog_row[col];
                }
            }
        }
    }
}

static void render_weapon_and_map(void)
{
    int mx, my, rx, ry, x, y, wx, wy, bob_x, bob_y;
    BYTE col;

    /* First-person pixel-art shotgun/plasma rifle at bottom-center above HUD */
    bob_x = (g_bob * 2);
    bob_y = (g_bob < 0 ? -g_bob : g_bob) - g_recoil * 2;
    wx = FB_W / 2 - 22 + bob_x;
    wy = HUD_H + bob_y;

    /* Muzzle flash */
    if (g_flash_fire > 0) {
        for (y = -12; y <= 14; y++) {
            for (x = -14; x <= 14; x++) {
                if (x * x + y * y < (g_flash_fire == 3 ? 180 : 100)) {
                    draw_pixel(wx + 22 + x, wy + 52 + y,
                               (BYTE)((x * x + y * y < 40) ? (RAMP_FIRE + 31) : (RAMP_FIRE + 24)));
                }
            }
        }
    }

    /* Barrel & receiver */
    fill_rect(wx + 12, wy + 16, wx + 32, wy + 46, RAMP_TECH + 12);
    fill_rect(wx + 16, wy + 18, wx + 28, wy + 46, RAMP_STONE + 20);
    fill_rect(wx + 19, wy + 22, wx + 25, wy + 44, RAMP_GREEN + 22);
    fill_rect(wx + 6, wy, wx + 38, wy + 20, RAMP_FLOOR + 8);
    fill_rect(wx + 10, wy + 4, wx + 34, wy + 16, RAMP_TECH + 16);
    fill_rect(wx + 18, wy + 10, wx + 26, wy + 14, RAMP_FIRE + 25);

    /* Center crosshair */
    y = HUD_H + VIEW_H / 2;
    x = FB_W / 2;
    draw_pixel(x - 4, y, RAMP_GREEN + 30);
    draw_pixel(x - 3, y, RAMP_GREEN + 30);
    draw_pixel(x + 3, y, RAMP_GREEN + 30);
    draw_pixel(x + 4, y, RAMP_GREEN + 30);
    draw_pixel(x, y - 4, RAMP_GREEN + 30);
    draw_pixel(x, y - 3, RAMP_GREEN + 30);
    draw_pixel(x, y + 3, RAMP_GREEN + 30);
    draw_pixel(x, y + 4, RAMP_GREEN + 30);

    /* Top-left mini-map (high y in bottom-up DIB) */
    for (my = 0; my < MAP_H; my++) {
        for (mx = 0; mx < MAP_W; mx++) {
            if (g_map[my][mx] == 0) col = RAMP_FLOOR + 2;
            else if (g_map[my][mx] == 1) col = RAMP_BRICK + 22;
            else if (g_map[my][mx] == 2) col = RAMP_TECH + 22;
            else if (g_map[my][mx] == 3) col = (BYTE)(g_door[my][mx] > 180 ? RAMP_GREEN + 20 : RAMP_DOOR + 26);
            else if (g_map[my][mx] == 4) col = RAMP_STONE + 20;
            else col = RAMP_GREEN + 24;
            rx = 6 + mx * 3;
            ry = FB_H - 6 - (my + 1) * 3;
            fill_rect(rx, ry, rx + 3, ry + 3, col);
        }
    }
    for (x = 0; x < MAX_ENEMIES; x++) {
        if (!g_enemies[x].alive) continue;
        rx = 6 + (int)(g_enemies[x].x >> FP_SHIFT) * 3 + 1;
        ry = FB_H - 6 - ((int)(g_enemies[x].y >> FP_SHIFT) + 1) * 3 + 1;
        fill_rect(rx - 1, ry - 1, rx + 2, ry + 2, RAMP_FIRE + 28);
    }
    rx = 6 + (int)(g_px >> FP_SHIFT) * 3 + 1;
    ry = FB_H - 6 - ((int)(g_py >> FP_SHIFT) + 1) * 3 + 1;
    fill_rect(rx - 1, ry - 1, rx + 2, ry + 2, RAMP_STONE + 31);

    /* Damage red vignette border */
    if (g_flash_hurt > 0) {
        fill_rect(0, HUD_H, FB_W, HUD_H + 6, RAMP_BRICK + 29);
        fill_rect(0, FB_H - 6, FB_W, FB_H, RAMP_BRICK + 29);
        fill_rect(0, HUD_H, 6, FB_H, RAMP_BRICK + 29);
        fill_rect(FB_W - 6, HUD_H, FB_W, FB_H, RAMP_BRICK + 29);
    }

    /* HUD background bar (bottom 24 px of DIB) */
    fill_rect(0, 0, FB_W, HUD_H, RAMP_FLOOR + 5);
    fill_rect(0, HUD_H - 2, FB_W, HUD_H, RAMP_TECH + 20);
}

static void render_frame(void)
{
    long dir_x, dir_y, plane_x, plane_y;
    long rdir_x0, rdir_y0, rdir_x1, rdir_y1;
    long pos_z, row_dist, fx_step, fy_step, fx, fy;
    long cam_x, rdx, rdy, ddx, ddy, sdx, sdy, perp;
    int y, cy, x, p, fog, tx, ty, map_x, map_y, step_x, step_y;
    int hit, side, tex_id, line_h, y0, y1, slide, mid_y;
    long wall_x;
    BYTE FAR *fog_row;
    BYTE FAR *floor_tex;
    BYTE FAR *ceil_tex;
    BYTE FAR *wall_tex;
    BYTE FAR *dst_f;
    BYTE FAR *dst_c;

    dir_x = cos_fp(g_ang);
    dir_y = sin_fp(g_ang);
    /* FOV ~66 deg: camera plane length = 0.66 */
    plane_x = (dir_y * 2700L) >> FP_SHIFT;
    plane_y = (-dir_x * 2700L) >> FP_SHIFT;

    mid_y = HUD_H + VIEW_H / 2 + g_bob;
    if (mid_y < HUD_H + 30) mid_y = HUD_H + 30;
    if (mid_y > FB_H - 30) mid_y = FB_H - 30;

    floor_tex = g_tex + (DWORD)5 * TEX_BYTES;
    ceil_tex  = g_tex + (DWORD)6 * TEX_BYTES;

    /* Textured floor & ceiling casting (mirrored per scanline) */
    rdir_x0 = dir_x - plane_x;
    rdir_y0 = dir_y - plane_y;
    rdir_x1 = dir_x + plane_x;
    rdir_y1 = dir_y + plane_y;
    pos_z = (long)(VIEW_H / 2);

    for (y = HUD_H; y < mid_y; y++) {
        p = mid_y - y;
        if (p < 1) p = 1;
        row_dist = (pos_z * FP_ONE) / p;
        fx_step = (((row_dist >> 4) * ((rdir_x1 - rdir_x0) >> 2)) >> 8) / FB_W;
        fy_step = (((row_dist >> 4) * ((rdir_y1 - rdir_y0) >> 2)) >> 8) / FB_W;
        /* Scale by 4 for 10-bit precision -> shift right 4 for 0..63 */
        fx = (g_px >> 2) + (((row_dist >> 4) * (rdir_x0 >> 2)) >> 8);
        fy = (g_py >> 2) + (((row_dist >> 4) * (rdir_y0 >> 2)) >> 8);
        fog = (int)(row_dist >> 11);
        if (fog < 0) fog = 0;
        if (fog >= FOG_LEVELS) fog = FOG_LEVELS - 1;
        fog_row = g_fog + fog * 256;

        dst_f = g_fb + (DWORD)y * FB_W;
        cy = mid_y + (mid_y - 1 - y);
        dst_c = (cy >= HUD_H && cy < FB_H) ? (g_fb + (DWORD)cy * FB_W) : NULL;

        for (x = 0; x < FB_W; x++) {
            tx = (int)((fx >> 4) & 63);
            ty = (int)((fy >> 4) & 63);
            dst_f[x] = fog_row[floor_tex[(ty << 6) + tx]];
            if (dst_c) {
                dst_c[x] = fog_row[ceil_tex[(ty << 6) + tx]];
            }
            fx += fx_step;
            fy += fy_step;
        }
    }

    /* Fill top leftover strip if mid_y shifted downward */
    for (y = mid_y; y < FB_H; y++) {
        if (mid_y + (mid_y - 1 - (HUD_H)) < y) {
            dst_c = g_fb + (DWORD)y * FB_W;
            for (x = 0; x < FB_W; x++) dst_c[x] = RAMP_FLOOR + 1;
        }
    }

    /* DDA Wall Raycasting */
    for (x = 0; x < FB_W; x++) {
        cam_x = (((long)x * 2L - FB_W) * FP_ONE) / FB_W;
        rdx = dir_x + ((plane_x * cam_x) >> FP_SHIFT);
        rdy = dir_y + ((plane_y * cam_x) >> FP_SHIFT);

        map_x = (int)(g_px >> FP_SHIFT);
        map_y = (int)(g_py >> FP_SHIFT);

        ddx = (rdx == 0) ? 0x00FFFFFFL : (16777216L / (rdx < 0 ? -rdx : rdx));
        ddy = (rdy == 0) ? 0x00FFFFFFL : (16777216L / (rdy < 0 ? -rdy : rdy));
        if (ddx > 0x00FFFFFFL) ddx = 0x00FFFFFFL;
        if (ddy > 0x00FFFFFFL) ddy = 0x00FFFFFFL;

        if (rdx < 0) {
            step_x = -1;
            sdx = ((g_px - ((long)map_x << FP_SHIFT)) * ddx) >> FP_SHIFT;
        } else {
            step_x = 1;
            sdx = ((((long)(map_x + 1) << FP_SHIFT) - g_px) * ddx) >> FP_SHIFT;
        }
        if (rdy < 0) {
            step_y = -1;
            sdy = ((g_py - ((long)map_y << FP_SHIFT)) * ddy) >> FP_SHIFT;
        } else {
            step_y = 1;
            sdy = ((((long)(map_y + 1) << FP_SHIFT) - g_py) * ddy) >> FP_SHIFT;
        }

        hit = 0;
        side = 0;
        slide = 0;
        for (p = 0; p < 40; p++) {
            if (sdx < sdy) {
                sdx += ddx;
                map_x += step_x;
                side = 0;
            } else {
                sdy += ddy;
                map_y += step_y;
                side = 1;
            }
            if (map_x < 0 || map_x >= MAP_W || map_y < 0 || map_y >= MAP_H) {
                hit = 1;
                break;
            }
            if (g_map[map_y][map_x] == 3) {
                long hit_dist, wpos;
                hit_dist = (side == 0) ? (sdx - ddx) : (sdy - ddy);
                wpos = (side == 0) ? (g_py + ((hit_dist * rdy) >> FP_SHIFT))
                                   : (g_px + ((hit_dist * rdx) >> FP_SHIFT));
                wpos &= 4095L;
                slide = (int)g_door[map_y][map_x] * 16;
                if (wpos < 4096L - slide) {
                    hit = 3;
                    break;
                }
            } else if (g_map[map_y][map_x] != 0) {
                hit = g_map[map_y][map_x];
                break;
            }
        }

        if (hit == 0) {
            g_zbuf[x] = 32767;
            continue;
        }
        perp = (side == 0) ? (sdx - ddx) : (sdy - ddy);
        if (perp < 256L) perp = 256L;
        g_zbuf[x] = (int)(perp >> 4);

        line_h = (int)(((long)VIEW_H * FP_ONE) / perp);
        if (line_h > VIEW_H * 4) line_h = VIEW_H * 4;
        y0 = mid_y - line_h / 2;
        y1 = y0 + line_h;

        if (side == 0) wall_x = g_py + ((perp * rdy) >> FP_SHIFT);
        else wall_x = g_px + ((perp * rdx) >> FP_SHIFT);
        wall_x &= 4095L;
        if (hit == 3) wall_x = (wall_x + slide) & 4095L;
        tx = (int)((wall_x >> 6) & 63);
        if ((side == 0 && rdx > 0) || (side == 1 && rdy < 0)) tx = 63 - tx;

        tex_id = hit - 1;
        if (tex_id < 0 || tex_id > 4) tex_id = 0;
        wall_tex = g_tex + (DWORD)tex_id * TEX_BYTES;

        fog = (int)(perp >> 11) + (side ? 2 : 0);
        if (fog < 0) fog = 0;
        if (fog >= FOG_LEVELS) fog = FOG_LEVELS - 1;
        fog_row = g_fog + fog * 256;

        for (y = (y0 < HUD_H ? HUD_H : y0); y < (y1 > FB_H ? FB_H : y1); y++) {
            ty = (int)(((long)(y - y0) * TEX_SZ) / (long)line_h);
            if (ty < 0) ty = 0;
            if (ty >= TEX_SZ) ty = TEX_SZ - 1;
            g_fb[(DWORD)y * FB_W + x] = fog_row[wall_tex[(ty << 6) + tx]];
        }
    }

    render_sprites(dir_x, dir_y, plane_x, plane_y);
    render_weapon_and_map();
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    char hud[128];
    DWORD now;

    switch (msg) {
    case WM_CREATE:
        g_hFb = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)FB_W * FB_H);
        g_hTex = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)NUM_TEX * TEX_BYTES);
        g_hFog = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)FOG_LEVELS * 256);
        if (!g_hFb || !g_hTex || !g_hFog) {
            MessageBox(hWnd, "Out of memory for 256-color buffers!", "DOOM256", MB_ICONSTOP);
            return -1;
        }
        g_fb = (BYTE FAR *)GlobalLock(g_hFb);
        g_tex = (BYTE FAR *)GlobalLock(g_hTex);
        g_fog = (BYTE FAR *)GlobalLock(g_hFog);
        init_trig();
        build_palette_and_fog();
        build_textures();
        reset_game();
        opl_init();
        g_fps_tick = GetTickCount();
        render_frame();
        SetTimer(hWnd, 1, 50, NULL);
        return 0;

    case WM_TIMER:
        update_sim();
        render_frame();
        g_frame_cnt++;
        now = GetTickCount();
        if (now - g_fps_tick >= 1000L) {
            g_fps = g_frame_cnt;
            g_frame_cnt = 0;
            g_fps_tick = now;
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_KEYDOWN:
        if (wParam < 256) g_keys[wParam] = 1;
        if (wParam == VK_SPACE) fire_weapon();
        else if (wParam == 'E' || wParam == 'F') toggle_nearby_door();
        else if (wParam == 'M') {
            g_mute = !g_mute;
            if (g_mute) opl_silence();
        } else if (wParam == 'R') {
            reset_game();
        }
        return 0;

    case WM_KEYUP:
        if (wParam < 256) g_keys[wParam] = 0;
        return 0;

    case WM_LBUTTONDOWN:
        fire_weapon();
        return 0;

    case WM_KILLFOCUS:
        memset(g_keys, 0, sizeof(g_keys));
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        StretchDIBits(hdc, 0, 0, rc.right, rc.bottom, 0, 0, FB_W, FB_H,
                      g_fb, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(120, 255, 160));
        if (g_game_over) {
            wsprintf(hud, "%s  SCORE:%d  [R] Restart",
                     (LPSTR)(g_victory ? "SECTOR CLEARED!" : "YOU DIED!"), g_score);
            SetTextColor(hdc, g_victory ? RGB(100, 255, 120) : RGB(255, 90, 90));
        } else {
            wsprintf(hud, "HP:%3d  AMMO:%2d  SCORE:%4d  FOES:%d  FPS:%2d  %s",
                     g_hp, g_ammo, g_score, g_enemies_left, g_fps,
                     (LPSTR)(g_mute ? "[M:OFF]" : "[M:OPL3]"));
        }
        TextOut(hdc, 10, rc.bottom - 34, hud, lstrlen(hud));
        SetTextColor(hdc, RGB(210, 220, 240));
        {
            static char hint[] = "WASD/Arrows:Move  Space/Click:Fire  E:Door  Q:Strafe  M:Audio  R:Reset";
            TextOut(hdc, 10, rc.bottom - 18, hint, lstrlen(hint));
        }
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        opl_silence();
        if (g_fb) { GlobalUnlock(g_hFb); g_fb = NULL; }
        if (g_tex) { GlobalUnlock(g_hTex); g_tex = NULL; }
        if (g_fog) { GlobalUnlock(g_hFog); g_fog = NULL; }
        if (g_hFb) { GlobalFree(g_hFb); g_hFb = NULL; }
        if (g_hTex) { GlobalFree(g_hTex); g_hTex = NULL; }
        if (g_hFog) { GlobalFree(g_hFog); g_hFog = NULL; }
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
    wc.hCursor = LoadCursor(NULL, IDC_CROSS);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Doom256Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Doom256Class", "DOOM256 - 256-Color Texture Raycaster (OPL3)",
                        WS_OVERLAPPEDWINDOW, 40, 30, 656, 444,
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
