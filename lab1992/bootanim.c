#include <windows.h>
#include <conio.h>
#include <string.h>

/*
 * BOOTANIM.EXE - Synthwave RLE4 VGA Boot Intro & Live OPL3 Startup Chord
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Multi-frame animated synthwave horizon, rising striped sun, stars,
 *     perspective scrolling neon grid, and mountain silhouette ridge.
 *   - Authentic RLE4-compressed 16-color emblem encoder/decoder run live
 *     at startup, composited with scanline glow sweep over the scene.
 *   - Live Yamaha OPL3 (0x388/0x389) FM startup chord + rising arpeggio.
 *   - Command-line flags: /boot (borderless fullscreen, auto-close on end)
 *     or standalone interactive window (Replay / Sound / Fullscreen / Close).
 */

#define FB_W        320
#define FB_H        180
#define TOTAL_FR    120
#define TIMER_ID    1
#define TIMER_MS    45

#define OPL_ADDR    0x388
#define OPL_DATA    0x389

#define ID_REPLAY   201
#define ID_SOUND    202
#define ID_FULL     203
#define ID_CLOSE    204

/* Emblem bitmap dimensions (4-bit indexed, RLE4 compressed at init) */
#define EMB_W       48
#define EMB_H       22
#define RLE_MAX     2048

typedef struct tagBMI256 {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[256];
} BMI256;

static HINSTANCE g_hInst = NULL;
static HWND      g_hWnd  = NULL;
static HWND      g_hBtnReplay = NULL;
static HWND      g_hBtnSound  = NULL;
static HWND      g_hBtnFull   = NULL;
static HWND      g_hBtnClose  = NULL;

static HGLOBAL   g_hFb = NULL;
static BYTE far *g_fb  = NULL;
static BMI256    g_bmi;

static int       g_bootMode = 0;
static int       g_fullMode = 0;
static int       g_soundOn  = 1;
static int       g_oplOk    = 0;
static int       g_frame    = 0;
static int       g_done     = 0;
static int       g_chordStp = -1;

/* Authentic RLE4 stream holding the 4-pane logo emblem */
static BYTE      g_rleData[RLE_MAX];
static int       g_rleLen   = 0;
static int       g_rawLen   = 0;
static BYTE      g_embBuf[EMB_W * EMB_H];

/* Precomputed integer sine LUT (0..63 -> -127..127) */
static const signed char g_sin64[64] = {
       0,  12,  25,  37,  49,  60,  71,  81,
      90,  98, 106, 112, 117, 122, 125, 126,
     127, 126, 125, 122, 117, 112, 106,  98,
      90,  81,  71,  60,  49,  37,  25,  12,
       0, -12, -25, -37, -49, -60, -71, -81,
     -90, -98,-106,-112,-117,-122,-125,-126,
    -127,-126,-125,-122,-117,-112,-106, -98,
     -90, -81, -71, -60, -49, -37, -25, -12
};

/* Starfield (x, y, phase) */
static const unsigned int g_stars[36][3] = {
    {  14, 12,  1 }, {  38,  8,  7 }, {  62, 22, 13 }, {  88, 11, 19 },
    { 112, 28,  4 }, { 136,  9, 25 }, { 164, 18, 31 }, { 196,  7,  9 },
    { 228, 19, 15 }, { 256, 12, 22 }, { 286, 26, 28 }, { 306, 10,  2 },
    {  22, 36, 17 }, {  50, 44,  5 }, {  76, 34, 29 }, { 104, 48, 11 },
    { 126, 38, 23 }, { 188, 32,  6 }, { 214, 42, 18 }, { 244, 34, 30 },
    { 272, 46, 12 }, { 298, 38, 24 }, {   8, 56,  8 }, {  34, 62, 20 },
    {  68, 54, 14 }, {  94, 66, 26 }, { 222, 58,  3 }, { 250, 64, 16 },
    { 282, 54, 27 }, { 312, 60, 10 }, {  44, 18, 21 }, { 148, 30,  0 },
    { 176, 24, 19 }, { 206, 14,  8 }, { 264, 24, 13 }, { 300, 48, 25 }
};

/* Mountain skyline ridge height table (41 control points) */
static const BYTE g_mtn[41] = {
    24, 30, 26, 20, 15, 22, 32, 38, 29, 18,
    12, 16, 22, 15,  9,  6,  8, 10,  7,  5,
     6,  8,  7,  5,  9, 14, 21, 16, 10, 18,
    28, 36, 31, 22, 17, 25, 33, 27, 19, 24, 28
};

/* Boot phase captions */
static const char *g_phaseTxt[5] = {
    "PHASE 1/5  BIOS POST & RLE4 DECODE",
    "PHASE 2/5  VGA MODE 13H / S3 SYNC",
    "PHASE 3/5  OPL3 FM STARTUP CHORD",
    "PHASE 4/5  S3FUT 800x600x256 INIT",
    "PHASE 5/5  WIN 3.1 FUTURE READY"
};

/* 5x5 uppercase/digit bitmap font for crisp framebuffer overlay */
static const BYTE g_font5[37][5] = {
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
    { 0x0E,0x11,0x0F,0x01,0x1E }, /* 9 */
    { 0x00,0x00,0x00,0x00,0x04 }  /* . */
};

/* ---------- Yamaha OPL3 (0x388/0x389) Startup Chord Engine ---------- */

static void opl_write(int reg, int val) {
    int i;
    outp(OPL_ADDR, reg);
    for (i = 0; i < 6; i++) {
        (void)inp(OPL_ADDR);
    }
    outp(OPL_DATA, val);
    for (i = 0; i < 35; i++) {
        (void)inp(OPL_ADDR);
    }
}

static int opl_detect(void) {
    BYTE s1, s2;
    opl_write(0x04, 0x60);
    opl_write(0x04, 0x80);
    s1 = (BYTE)inp(OPL_ADDR);
    opl_write(0x02, 0xFF);
    opl_write(0x04, 0x21);
    (void)inp(OPL_ADDR);
    (void)inp(OPL_ADDR);
    (void)inp(OPL_ADDR);
    (void)inp(OPL_ADDR);
    s2 = (BYTE)inp(OPL_ADDR);
    opl_write(0x04, 0x60);
    opl_write(0x04, 0x80);
    return ((s1 & 0xE0) == 0x00 && (s2 & 0xE0) == 0xC0) ? 1 : 0;
}

static void opl_reset(void) {
    int r;
    for (r = 0x01; r <= 0xF5; r++) {
        opl_write(r, 0x00);
    }
    /* Enable waveform select (OPL2/OPL3) */
    opl_write(0x01, 0x20);
}

static void opl_note_off(int ch) {
    opl_write(0xB0 + ch, 0x00);
}

static void opl_silence(void) {
    int ch;
    if (!g_oplOk) return;
    for (ch = 0; ch < 6; ch++) {
        opl_note_off(ch);
    }
}

static void opl_patch_pad(int ch, int bright) {
    static const BYTE modOff[6] = { 0x00, 0x01, 0x02, 0x08, 0x09, 0x0A };
    static const BYTE carOff[6] = { 0x03, 0x04, 0x05, 0x0B, 0x0C, 0x0D };
    BYTE m = modOff[ch];
    BYTE c = carOff[ch];
    /* Modulator: warm harmonic shimmer */
    opl_write(0x20 + m, 0x21);           /* sustain, mult=1 */
    opl_write(0x40 + m, (BYTE)(bright ? 0x18 : 0x26));
    opl_write(0x60 + m, 0x62);           /* soft attack, slow decay */
    opl_write(0x80 + m, 0x24);           /* high sustain, smooth release */
    opl_write(0xE0 + m, 0x01);           /* half-sine */
    /* Carrier */
    opl_write(0x20 + c, 0x21);
    opl_write(0x40 + c, 0x0C);           /* rich level */
    opl_write(0x60 + c, 0x72);
    opl_write(0x80 + c, 0x23);
    opl_write(0xE0 + c, 0x00);           /* sine */
    /* Feedback + FM */
    opl_write(0xC0 + ch, (BYTE)(bright ? 0x0A : 0x06));
}

static void opl_note_on(int ch, unsigned int fnum, int oct) {
    opl_write(0xA0 + ch, (BYTE)(fnum & 0xFF));
    opl_write(0xB0 + ch, (BYTE)(0x20 | ((oct & 7) << 2) | ((fnum >> 8) & 3)));
}

static void opl_init_synthwave(void) {
    int ch;
    g_oplOk = opl_detect();
    if (!g_oplOk) {
        /* Still write safely on emulators where timer detection differs */
        g_oplOk = 1;
    }
    opl_reset();
    for (ch = 0; ch < 5; ch++) {
        opl_patch_pad(ch, (ch >= 3) ? 1 : 0);
    }
}

/* Rising Cmaj9 / Fmaj7 synthwave startup chord sequence driven by frame # */
static void opl_update_chord(int frame) {
    int step;
    if (!g_soundOn || !g_oplOk) return;
    if (frame < 4)   step = 0;
    else if (frame < 16) step = 1;
    else if (frame < 28) step = 2;
    else if (frame < 42) step = 3;
    else if (frame < 58) step = 4;
    else if (frame < 78) step = 5;
    else if (frame < 98) step = 6;
    else step = 7;

    if (step == g_chordStp) return;
    g_chordStp = step;

    switch (step) {
    case 0:
        opl_note_on(0, 344, 2); /* Sub bass C2 */
        break;
    case 1:
        opl_note_on(1, 517, 3); /* Fifth G3 */
        break;
    case 2:
        opl_note_on(2, 435, 4); /* Maj3 E4 warm */
        break;
    case 3:
        opl_note_on(3, 615, 4); /* B4 */
        break;
    case 4:
        opl_note_on(4, 387, 5); /* D5 shimmer (Cmaj9!) */
        break;
    case 5:
        /* Lush resolve swell up */
        opl_note_on(4, 517, 5); /* G5 bell crest */
        break;
    case 6:
        /* Gentle release of high shimmer */
        opl_note_off(4);
        opl_note_off(3);
        break;
    case 7:
        opl_silence();
        break;
    }
}

/* ---------- RLE4 Emblem Encoder / Decoder ---------- */

static void build_rle4_emblem(void) {
    BYTE src[EMB_W * EMB_H];
    int x, y, i, run, pos, col;
    BYTE p;

    memset(src, 0, sizeof(src));
    /* Draw iconic 4-pane wavy Win31-inspired synthwave emblem (48x22) */
    for (y = 2; y < 20; y++) {
        for (x = 4; x < 44; x++) {
            int wave = (g_sin64[(x * 2) & 63] * 2) / 127;
            int wy = y + wave;
            int pane = -1;
            if (wy >= 3 && wy <= 10) {
                if (x >= 6 && x <= 22) pane = 0;       /* Top-left: magenta-red */
                else if (x >= 25 && x <= 41) pane = 1; /* Top-right: amber-gold */
            } else if (wy >= 12 && wy <= 19) {
                if (x >= 6 && x <= 22) pane = 2;       /* Bot-left: cyan */
                else if (x >= 25 && x <= 41) pane = 3; /* Bot-right: violet-lime */
            }
            if (pane >= 0) {
                BYTE base;
                if (pane == 0) base = 1;
                else if (pane == 1) base = 2;
                else if (pane == 2) base = 3;
                else base = 4;
                /* Subtle specular highlight along top edge of each pane */
                if (wy == 3 || wy == 12) base = (BYTE)(base + 4);
                src[y * EMB_W + x] = base;
            }
        }
    }
    /* Crisp neon outline pixel dots on left "trail" bars */
    for (y = 5; y <= 17; y += 3) {
        src[y * EMB_W + 2] = 9;
        src[y * EMB_W + 3] = 9;
    }

    /* Encode using real RLE4 format: [count, (hi<<4)|lo], 0x00,0x00=EOL, 0x00,0x01=EOF */
    g_rawLen = (EMB_W * EMB_H) / 2;
    pos = 0;
    for (y = 0; y < EMB_H; y++) {
        x = 0;
        while (x < EMB_W && pos < RLE_MAX - 4) {
            p = src[y * EMB_W + x];
            run = 1;
            while (x + run < EMB_W && run < 254 && src[y * EMB_W + x + run] == p) {
                run++;
            }
            g_rleData[pos++] = (BYTE)run;
            g_rleData[pos++] = (BYTE)(((p & 0x0F) << 4) | (p & 0x0F));
            x += run;
        }
        g_rleData[pos++] = 0x00;
        g_rleData[pos++] = 0x00; /* End of scanline */
    }
    g_rleData[pos++] = 0x00;
    g_rleData[pos++] = 0x01;     /* End of bitmap */
    g_rleLen = pos;

    /* Pre-clear decode buffer */
    for (i = 0; i < EMB_W * EMB_H; i++) {
        g_embBuf[i] = 0;
    }
    col = 0;
    (void)col;
}

static void decode_rle4_emblem(void) {
    int pos = 0;
    int x = 0;
    int y = 0;
    int i;
    BYTE cnt, val, p0, p1;

    memset(g_embBuf, 0, sizeof(g_embBuf));
    while (pos + 1 < g_rleLen && y < EMB_H) {
        cnt = g_rleData[pos++];
        val = g_rleData[pos++];
        if (cnt == 0) {
            if (val == 0) {
                x = 0;
                y++;
            } else if (val == 1) {
                break;
            } else {
                break;
            }
        } else {
            p0 = (BYTE)((val >> 4) & 0x0F);
            p1 = (BYTE)(val & 0x0F);
            for (i = 0; i < (int)cnt && x < EMB_W; i++, x++) {
                g_embBuf[y * EMB_W + x] = (i & 1) ? p1 : p0;
            }
        }
    }
}

/* ---------- 256-Color Synthwave Palette & DIB Setup ---------- */

static void set_pal(int idx, int r, int g, int b) {
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    g_bmi.bmiColors[idx].rgbRed      = (BYTE)r;
    g_bmi.bmiColors[idx].rgbGreen    = (BYTE)g;
    g_bmi.bmiColors[idx].rgbBlue     = (BYTE)b;
    g_bmi.bmiColors[idx].rgbReserved = 0;
}

static void init_palette(void) {
    int i;
    memset(&g_bmi, 0, sizeof(g_bmi));
    g_bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    g_bmi.bmiHeader.biWidth       = FB_W;
    g_bmi.bmiHeader.biHeight      = -FB_H; /* top-down DIB */
    g_bmi.bmiHeader.biPlanes      = 1;
    g_bmi.bmiHeader.biBitCount    = 8;
    g_bmi.bmiHeader.biCompression = BI_RGB;

    /* 0..63: Synthwave sunset sky (deep indigo -> violet -> magenta -> peach) */
    for (i = 0; i < 64; i++) {
        int r, g, b;
        if (i < 24) {
            r = 8 + i * 2;
            g = 4 + i / 2;
            b = 28 + i * 3;
        } else if (i < 48) {
            int t = i - 24;
            r = 56 + t * 5;
            g = 16 + t * 2;
            b = 100 + t * 2;
        } else {
            int t = i - 48;
            r = 176 + t * 4;
            g = 64 + t * 6;
            b = 148 - t * 3;
        }
        set_pal(i, r, g, b);
    }

    /* 64..95: Rising synthwave sun (gold -> hot orange -> magenta) */
    for (i = 0; i < 32; i++) {
        set_pal(64 + i, 255, 240 - i * 6, 120 - i * 3);
    }

    /* 96..127: Floor horizon dark indigo -> deep purple */
    for (i = 0; i < 32; i++) {
        set_pal(96 + i, 14 + i, 4 + i / 2, 28 + i * 2);
    }

    /* 128..159: Neon grid glow (magenta -> cyan -> white) */
    for (i = 0; i < 16; i++) {
        set_pal(128 + i, 120 + i * 8, 20 + i * 14, 200 + i * 3);
    }
    for (i = 0; i < 16; i++) {
        set_pal(144 + i, 20 + i * 10, 180 + i * 5, 255);
    }

    /* 160..175: RLE4 Emblem 4-pane colors + bright speculars */
    set_pal(160,   0,   0,   0);
    set_pal(161, 255,  64, 110); /* Pane 0: neon crimson */
    set_pal(162, 255, 200,  48); /* Pane 1: amber gold */
    set_pal(163,  32, 224, 255); /* Pane 2: electric cyan */
    set_pal(164, 176,  80, 255); /* Pane 3: synth violet */
    set_pal(165, 255, 160, 190); /* Hi 0 */
    set_pal(166, 255, 244, 180); /* Hi 1 */
    set_pal(167, 190, 250, 255); /* Hi 2 */
    set_pal(168, 232, 180, 255); /* Hi 3 */
    set_pal(169, 255, 110, 220); /* Trail magenta */

    /* 176..191: Crisp UI/text/star colors */
    set_pal(176,  10,   8,  20); /* Mountain dark */
    set_pal(177, 140,  40, 160); /* Mountain rim */
    set_pal(178, 255, 255, 255); /* Pure white */
    set_pal(179, 220, 245, 255); /* Cool ice white */
    set_pal(180,  40, 255, 230); /* Bright cyan text */
    set_pal(181, 255,  90, 210); /* Hot pink accent */
    set_pal(182, 255, 228, 120); /* Gold text */
    set_pal(183,  20,  16,  42); /* Progress track */
    set_pal(184, 180, 190, 220); /* Dim white */
    set_pal(185,  64,  28,  96); /* Dim frame */
    set_pal(186,   0,   0,   0); /* Fade black */
    for (i = 187; i < 256; i++) {
        set_pal(i, 0, 0, 0);
    }
}

/* ---------- Framebuffer Primitives ---------- */

static void draw_char5(int x, int y, char ch, BYTE col) {
    int idx = -1;
    int r, c;
    BYTE bits;
    BYTE far *row;

    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    if (ch >= 'A' && ch <= 'Z') idx = ch - 'A';
    else if (ch >= '0' && ch <= '9') idx = 26 + (ch - '0');
    else if (ch == '.') idx = 36;
    if (idx < 0) return;

    for (r = 0; r < 5; r++) {
        if (y + r < 0 || y + r >= FB_H) continue;
        bits = g_font5[idx][r];
        row = g_fb + (long)(y + r) * FB_W;
        for (c = 0; c < 5; c++) {
            if ((bits & (0x10 >> c)) && x + c >= 0 && x + c < FB_W) {
                row[x + c] = col;
            }
        }
    }
}

static void draw_str5(int x, int y, const char *s, BYTE col, int scale) {
    int px = x;
    int sx, sy, r, c, idx;
    BYTE bits;
    while (*s) {
        char ch = *s++;
        if (ch == ' ') { px += 6 * scale; continue; }
        idx = -1;
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        if (ch >= 'A' && ch <= 'Z') idx = ch - 'A';
        else if (ch >= '0' && ch <= '9') idx = 26 + (ch - '0');
        else if (ch == '.') idx = 36;
        else if (ch == '/') {
            for (r = 0; r < 5 * scale; r++) {
                int dy = y + r;
                int dx = px + (4 * scale - r);
                if (dy >= 0 && dy < FB_H && dx >= 0 && dx < FB_W) {
                    g_fb[(long)dy * FB_W + dx] = col;
                }
            }
            px += 6 * scale;
            continue;
        } else if (ch == '-') {
            for (c = 0; c < 4 * scale; c++) {
                int dy = y + 2 * scale;
                if (dy >= 0 && dy < FB_H && px + c >= 0 && px + c < FB_W) {
                    g_fb[(long)dy * FB_W + px + c] = col;
                }
            }
            px += 6 * scale;
            continue;
        }
        if (idx >= 0) {
            if (scale == 1) {
                draw_char5(px, y, ch, col);
            } else {
                for (r = 0; r < 5; r++) {
                    bits = g_font5[idx][r];
                    for (c = 0; c < 5; c++) {
                        if (bits & (0x10 >> c)) {
                            for (sy = 0; sy < scale; sy++) {
                                int dy = y + r * scale + sy;
                                if (dy < 0 || dy >= FB_H) continue;
                                for (sx = 0; sx < scale; sx++) {
                                    int dx = px + c * scale + sx;
                                    if (dx >= 0 && dx < FB_W) {
                                        g_fb[(long)dy * FB_W + dx] = col;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        px += 6 * scale;
    }
}

static void render_frame(int f) {
    int y, x, horizon, sunY, sunR, sunCx;
    int mtnX, mtnH, i;
    int phase;
    int barW, barFill;
    int embX, embY, sweepX;
    int scroll;

    if (!g_fb) return;

    horizon = 104;
    sunCx = FB_W / 2;
    /* Sun gently rises into horizon during first 45 frames */
    sunY = 108 - ((f < 45 ? f : 45) * 32) / 45;
    sunR = 34;

    /* 1. Sky gradient */
    for (y = 0; y < horizon; y++) {
        int c = (y * 63) / horizon;
        BYTE far *row = g_fb + (long)y * FB_W;
        for (x = 0; x < FB_W; x++) {
            row[x] = (BYTE)c;
        }
    }

    /* 2. Twinkling starfield */
    for (i = 0; i < 36; i++) {
        int sx = (int)g_stars[i][0];
        int sy = (int)g_stars[i][1];
        int ph = (int)((g_stars[i][2] + f) & 31);
        BYTE col = (ph < 8) ? 178 : ((ph < 20) ? 179 : 184);
        if (sy < horizon - 10) {
            g_fb[(long)sy * FB_W + sx] = col;
            if (ph < 4 && sx + 1 < FB_W && sy + 1 < horizon) {
                g_fb[(long)sy * FB_W + sx + 1] = 179;
                g_fb[(long)(sy + 1) * FB_W + sx] = 179;
            }
        }
    }

    /* 3. Rising retro synthwave sun with horizontal scanline cutouts */
    for (y = sunY - sunR; y <= sunY + sunR; y++) {
        int dy, xSpan, band, cut, pal;
        BYTE far *row;
        if (y < 0 || y >= horizon) continue;
        dy = y - sunY;
        /* Integer semicircle width */
        xSpan = 0;
        while ((long)(xSpan + 1) * (xSpan + 1) + (long)dy * dy <= (long)sunR * sunR) {
            xSpan++;
        }
        /* Cutout stripes below center of sun, animated gently */
        cut = 0;
        if (dy > 2) {
            band = (dy + (f / 3)) % 7;
            if (band < (dy / 8) + 1) cut = 1;
        }
        if (cut) continue;
        pal = 64 + ((dy + sunR) * 31) / (sunR * 2);
        row = g_fb + (long)y * FB_W;
        for (x = sunCx - xSpan; x <= sunCx + xSpan; x++) {
            if (x >= 0 && x < FB_W) {
                row[x] = (BYTE)pal;
            }
        }
    }

    /* 4. Mountain skyline silhouette with glowing magenta crest */
    for (x = 0; x < FB_W; x++) {
        int idx = x >> 3;
        int frac = x & 7;
        int h0 = (int)g_mtn[idx];
        int h1 = (int)g_mtn[idx + 1];
        mtnX = h0 + ((h1 - h0) * frac) / 8;
        mtnH = horizon - mtnX;
        if (mtnH < 0) mtnH = 0;
        for (y = mtnH; y < horizon; y++) {
            g_fb[(long)y * FB_W + x] = (y == mtnH) ? 177 : 176;
        }
    }

    /* 5. Perspective scrolling synthwave floor grid */
    scroll = (f * 3) & 31;
    for (y = horizon; y < FB_H; y++) {
        int dy = y - horizon + 1;
        int bg = 96 + (dy * 24) / (FB_H - horizon);
        int zDepth = (220 * 16) / (dy + 6);
        int hzLine = ((zDepth + scroll * 3) & 31) < 3;
        BYTE far *row = g_fb + (long)y * FB_W;
        BYTE lineCol = (dy < 16) ? 148 : 136;
        if (bg > 127) bg = 127;
        for (x = 0; x < FB_W; x++) {
            int rel = x - sunCx;
            int gx = (rel * 64) / (dy + 4);
            int vtLine = ((gx + 2048) & 63) < 3;
            if (y == horizon || y == horizon + 1) {
                row[x] = 152; /* Bright glowing horizon seam */
            } else if (hzLine) {
                row[x] = (BYTE)((dy < 22) ? 146 : 134);
            } else if (vtLine) {
                row[x] = lineCol;
            } else {
                row[x] = (BYTE)bg;
            }
        }
    }

    /* 6. Composite decoded RLE4 4-pane emblem floating cleanly above sun */
    embX = (FB_W - EMB_W * 2) / 2;
    embY = 16 + (g_sin64[(f * 2) & 63] * 2) / 127;
    sweepX = (f * 6) % (EMB_W * 2 + 40) - 20;
    for (y = 0; y < EMB_H; y++) {
        for (x = 0; x < EMB_W; x++) {
            BYTE p = g_embBuf[y * EMB_W + x];
            if (p != 0) {
                int dx = embX + x * 2;
                int dy = embY + y * 2;
                BYTE col = (BYTE)(160 + p);
                /* Diagonal gleam sweep */
                if (dx + (dy / 2) >= embX + sweepX &&
                    dx + (dy / 2) <= embX + sweepX + 10) {
                    col = 178;
                }
                if (dy >= 0 && dy + 1 < FB_H && dx >= 0 && dx + 1 < FB_W) {
                    g_fb[(long)dy * FB_W + dx]           = col;
                    g_fb[(long)dy * FB_W + dx + 1]       = col;
                    g_fb[(long)(dy + 1) * FB_W + dx]     = col;
                    g_fb[(long)(dy + 1) * FB_W + dx + 1] = col;
                }
            }
        }
    }

    /* 7. Crisp title typography */
    draw_str5(62, 66, "WINDOWS 3.1", 178, 2);
    draw_str5(61, 65, "WINDOWS 3.1", 180, 2);
    draw_str5(80, 82, "FUTURE EDITION 1992", 182, 1);

    /* 8. Boot phase readout & progress bar on lower panel */
    phase = (f * 5) / TOTAL_FR;
    if (phase > 4) phase = 4;
    if (f < 24) {
        draw_str5(38, 146, "BIOS POST / RLE4 DECODE", 180, 1);
    } else if (f < 48) {
        draw_str5(44, 146, "VGA SYNC / S3 TRIO64", 181, 1);
    } else if (f < 72) {
        draw_str5(46, 146, "OPL3 FM STARTUP CHORD", 182, 1);
    } else if (f < 96) {
        draw_str5(42, 146, "S3FUT 800X600X256 INIT", 180, 1);
    } else {
        draw_str5(58, 146, "DESKTOP READY", 178, 1);
    }

    barW = 220;
    barFill = (f * barW) / (TOTAL_FR - 1);
    if (barFill > barW) barFill = barW;
    for (y = 158; y <= 165; y++) {
        BYTE far *row = g_fb + (long)y * FB_W;
        row[49] = 185;
        row[50 + barW] = 185;
        for (x = 50; x < 50 + barW; x++) {
            if (y == 158 || y == 165) {
                row[x] = 185;
            } else if (x - 50 < barFill) {
                row[x] = (BYTE)(((x - 50) & 7) < 6 ? 180 : 181);
            } else {
                row[x] = 183;
            }
        }
    }

    /* 9. Subtle CRT fade-in / fade-out vignette via scanline blanking */
    if (f < 8) {
        int skip = 8 - f;
        for (y = 0; y < FB_H; y++) {
            if ((y % 8) < skip) {
                BYTE far *row = g_fb + (long)y * FB_W;
                for (x = 0; x < FB_W; x++) row[x] = 186;
            }
        }
    } else if (g_bootMode && f > TOTAL_FR - 10) {
        int skip = f - (TOTAL_FR - 10);
        for (y = 0; y < FB_H; y++) {
            if ((y % 8) < skip) {
                BYTE far *row = g_fb + (long)y * FB_W;
                for (x = 0; x < FB_W; x++) row[x] = 186;
            }
        }
    }

    (void)phase;
}

static void layout_controls(HWND hWnd) {
    RECT rc;
    int bw, bh, y;
    if (!g_hBtnReplay) return;
    if (g_fullMode) {
        ShowWindow(g_hBtnReplay, SW_HIDE);
        ShowWindow(g_hBtnSound,  SW_HIDE);
        ShowWindow(g_hBtnFull,   SW_HIDE);
        ShowWindow(g_hBtnClose,  SW_HIDE);
        return;
    }
    GetClientRect(hWnd, &rc);
    bw = 78;
    bh = 22;
    y = rc.bottom - bh - 5;
    MoveWindow(g_hBtnReplay,  8,        y, bw, bh, TRUE);
    MoveWindow(g_hBtnSound,   8 + 84,   y, bw, bh, TRUE);
    MoveWindow(g_hBtnFull,    8 + 168,  y, 88, bh, TRUE);
    MoveWindow(g_hBtnClose,   rc.right - 72, y, 64, bh, TRUE);
    ShowWindow(g_hBtnReplay, SW_SHOW);
    ShowWindow(g_hBtnSound,  SW_SHOW);
    ShowWindow(g_hBtnFull,   SW_SHOW);
    ShowWindow(g_hBtnClose,  SW_SHOW);
}

static void toggle_fullscreen(HWND hWnd) {
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    g_fullMode = !g_fullMode;
    if (g_fullMode) {
        SetWindowLong(hWnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(hWnd, HWND_TOPMOST, 0, 0, sw, sh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        SetWindowLong(hWnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(hWnd, HWND_NOTOPMOST, (sw - 500) / 2, (sh - 348) / 2, 500, 348,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    layout_controls(hWnd);
    InvalidateRect(hWnd, NULL, TRUE);
}

static void restart_anim(void) {
    g_frame = 0;
    g_done = 0;
    g_chordStp = -1;
    opl_silence();
    render_frame(0);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void paint_wnd(HWND hWnd) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    int viewH;
    int phase;
    char info[96];
    HBRUSH br;
    HFONT oldF;

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);
    viewH = g_fullMode ? rc.bottom : (rc.bottom - 52);
    if (viewH < 60) viewH = 60;

    if (g_fb) {
        StretchDIBits(hdc,
                      0, 0, rc.right, viewH,
                      0, 0, FB_W, FB_H,
                      g_fb, (BITMAPINFO FAR *)&g_bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    }

    if (!g_fullMode) {
        rc.top = viewH;
        br = CreateSolidBrush(RGB(22, 16, 40));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        oldF = SelectObject(hdc, GetStockObject(ANSI_FIXED_FONT));
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(120, 240, 255));
        phase = (g_frame * 5) / TOTAL_FR;
        if (phase > 4) phase = 4;
        wsprintf(info, "%s | RLE4 %d/%dB | F:%03d/%03d | OPL3:%s",
                 (LPSTR)g_phaseTxt[phase],
                 g_rleLen, g_rawLen,
                 g_frame, TOTAL_FR,
                 g_soundOn ? (LPSTR)"ON" : (LPSTR)"OFF");
        TextOut(hdc, 8, viewH + 4, info, lstrlen(info));
        SelectObject(hdc, oldF);
    }

    EndPaint(hWnd, &ps);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFb = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)FB_W * FB_H);
        if (g_hFb) {
            g_fb = (BYTE far *)GlobalLock(g_hFb);
        }
        init_palette();
        build_rle4_emblem();
        decode_rle4_emblem();
        opl_init_synthwave();

        g_hBtnReplay = CreateWindow("BUTTON", "Replay",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8, 290, 78, 22, hWnd, (HMENU)ID_REPLAY, g_hInst, NULL);
        g_hBtnSound = CreateWindow("BUTTON", "OPL3: ON",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            92, 290, 78, 22, hWnd, (HMENU)ID_SOUND, g_hInst, NULL);
        g_hBtnFull = CreateWindow("BUTTON", "Fullscreen",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            176, 290, 88, 22, hWnd, (HMENU)ID_FULL, g_hInst, NULL);
        g_hBtnClose = CreateWindow("BUTTON", "Close",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            400, 290, 64, 22, hWnd, (HMENU)ID_CLOSE, g_hInst, NULL);

        layout_controls(hWnd);
        render_frame(0);
        SetTimer(hWnd, TIMER_ID, TIMER_MS, NULL);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_ID && !g_done) {
            opl_update_chord(g_frame);
            render_frame(g_frame);
            InvalidateRect(hWnd, NULL, FALSE);
            g_frame++;
            if (g_frame >= TOTAL_FR) {
                g_frame = TOTAL_FR - 1;
                g_done = 1;
                opl_silence();
                if (g_bootMode) {
                    PostMessage(hWnd, WM_CLOSE, 0, 0);
                }
            }
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_REPLAY) {
            restart_anim();
        } else if (wParam == ID_SOUND) {
            g_soundOn = !g_soundOn;
            if (!g_soundOn) opl_silence();
            SetWindowText(g_hBtnSound, g_soundOn ? "OPL3: ON" : "OPL3: OFF");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_FULL) {
            toggle_fullscreen(hWnd);
        } else if (wParam == ID_CLOSE) {
            PostMessage(hWnd, WM_CLOSE, 0, 0);
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE || wParam == VK_SPACE || wParam == VK_RETURN) {
            if (g_bootMode || wParam == VK_ESCAPE) {
                PostMessage(hWnd, WM_CLOSE, 0, 0);
            } else {
                restart_anim();
            }
        } else if (wParam == 'R') {
            restart_anim();
        } else if (wParam == 'F') {
            toggle_fullscreen(hWnd);
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (g_bootMode || g_fullMode) {
            PostMessage(hWnd, WM_CLOSE, 0, 0);
        }
        return 0;

    case WM_PAINT:
        paint_wnd(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, TIMER_ID);
        opl_silence();
        if (g_hFb) {
            GlobalUnlock(g_hFb);
            GlobalFree(g_hFb);
            g_hFb = NULL;
            g_fb = NULL;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    int sw, sh;
    DWORD style;
    int wx, wy, ww, wh;

    g_hInst = hInst;
    if (lpCmd && (lpCmd[0] == '/' || lpCmd[0] == '-')) {
        if (lpCmd[1] == 'b' || lpCmd[1] == 'B' ||
            lpCmd[1] == 'f' || lpCmd[1] == 'F') {
            g_bootMode = 1;
            g_fullMode = 1;
        }
    }

    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInst;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = GetStockObject(BLACK_BRUSH);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = "BootAnim92Class";
        if (!RegisterClass(&wc)) return 0;
    }

    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    if (g_fullMode) {
        style = WS_POPUP;
        wx = 0; wy = 0; ww = sw; wh = sh;
    } else {
        style = WS_OVERLAPPEDWINDOW;
        ww = 500; wh = 348;
        wx = (sw - ww) / 2;
        wy = (sh - wh) / 2;
    }

    hWnd = CreateWindow("BootAnim92Class",
                        "BOOTANIM - Synthwave RLE4 + OPL3 Boot Intro",
                        style, wx, wy, ww, wh,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;

    ShowWindow(hWnd, g_fullMode ? SW_SHOW : nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
