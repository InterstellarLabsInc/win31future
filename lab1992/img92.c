/*
 * img92.c - Direct TLS 1.3 AI Image Generator & Floyd-Steinberg BMP Studio
 *
 * Features:
 *   - Direct TLS 1.3 POST to Google Gemini image-generation endpoint over tls92.
 *   - Reads GEMINI_API_KEY via GetDOSEnvironment() or masked ES_PASSWORD dialog;
 *     request header wiped immediately after send, never written or logged.
 *   - Streaming Base64 decoder directly into far memory (<= 58 KB).
 *   - Native C89 BMP (8/24bpp) & PNG (DEFLATE + filters 0..4) decoders, plus
 *     honest JPEG save + prompt-seeded procedural fallback.
 *   - Built-in Synthwave Sunset, Mandelbrot Fractal, and Plasma generators.
 *   - Real Floyd-Steinberg 256-color error-diffusion dithering (7/16, 3/16,
 *     5/16, 1/16) into a genuine bottom-up (biHeight > 0) Windows .BMP.
 *   - One-click Open in PBRUSH (WinExec) and Set Wallpaper (SystemParametersInfo).
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "net92.h"
#include "tls92.h"

#define IMG_W          256
#define IMG_H          192
#define IMG_PLANE_SZ   49152UL /* 256 * 192 < 60 KB */
#define IMG_B64_CAP    57344UL
#define IMG_REQ_CAP    2048UL

#define IMG_HOST       "generativelanguage.googleapis.com"
#define IMG_PORT       443
#define IMG_PATH       "/v1beta/models/gemini-2.0-flash-exp-image-generation:generateContent"
#define IMG_BMP_PATH   "C:\\TMP\\IMG92.BMP"
#define IMG_JPG_PATH   "C:\\TMP\\IMG92.JPG"
#define IMG_LOG_PATH   "C:\\LOGS\\IMG92.LOG"

#define ID_PROMPT      301
#define ID_GEN_AI      302
#define ID_SYNTH       303
#define ID_MANDEL      304
#define ID_PLASMA      305
#define ID_DITHER      306
#define ID_SAVE        307
#define ID_PBRUSH      308
#define ID_WALLPAPER   309
#define ID_SETKEY      310

#define ID_DLG_EDIT    401
#define ID_DLG_OK      402
#define ID_DLG_CLR     403
#define ID_DLG_CANCEL  404

#define CANVAS_X       12
#define CANVAS_Y       74
#define CANVAS_W       512
#define CANVAS_H       384

#ifndef SPI_SETDESKWALLPAPER
#define SPI_SETDESKWALLPAPER 20
#endif
#ifndef SPIF_UPDATEINIFILE
#define SPIF_UPDATEINIFILE 1
#endif
#ifndef SPIF_SENDWININICHANGE
#define SPIF_SENDWININICHANGE 2
#endif

typedef struct {
    unsigned char r;
    unsigned char g;
    unsigned char b;
} IMG_RGB;

/* Fixed 256-color palette: 6x6x6 cube + 16 grays + 24 vivid accents */
static IMG_RGB g_pal[256];
static const IMG_RGB g_accents[24] = {
    { 255,  94,  28 }, { 255, 148,  36 }, { 255, 206,  64 }, { 255,  42, 128 },
    { 208,  26, 152 }, { 128,  18, 120 }, {  68,  12,  84 }, {  28,   8,  48 },
    {  14,  10,  34 }, {  36, 224, 240 }, {  22, 168, 224 }, {  18, 108, 196 },
    { 255, 120, 176 }, { 255, 180, 110 }, {  88, 244, 164 }, {  38, 198, 124 },
    {  16,  84,  68 }, { 244, 236, 188 }, { 192, 140, 255 }, { 144,  72, 240 },
    { 252,  64,  64 }, { 188,  24,  48 }, {  72,  42, 118 }, { 240, 248, 255 }
};

static unsigned char g_bmi_buf[sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD)];
static HGLOBAL       g_hR;
static HGLOBAL       g_hG;
static HGLOBAL       g_hB;
static HGLOBAL       g_hIdx;   /* 256x192 bottom-up (biHeight > 0) indexed DIB */
static HGLOBAL       g_hBin;   /* decoded binary image buffer (<= 56 KB) */
static HGLOBAL       g_hWin;   /* 32 KB DEFLATE sliding window */
static HGLOBAL       g_hIdat;  /* 48 KB IDAT scratch */
static HGLOBAL       g_hErr;   /* Floyd-Steinberg error rows */
static HGLOBAL       g_hIpng;  /* IMG_PNG decode state (keeps DGROUP small) */

static unsigned char g_near_chunk[1024];
static unsigned char g_req_buf[IMG_REQ_CAP];

static HINSTANCE     g_hInst;
static HWND          g_hWnd;
static HWND          g_hPrompt;
static HWND          g_hBtnDither;
static HWND          g_hKeyDlg;
static HWND          g_hKeyEdit;
static HFONT         g_hFontUI;
static HPALETTE      g_hPal;

static char          g_api_key[160];
static char          g_status[180];
static int           g_use_dither = 1;
static int           g_net_ready = 0;
static int           g_last_scene = 0;
static unsigned long g_last_bmp_bytes = 0;

/* Fast 64-entry sine LUT scaled -127..127 */
static const signed char g_sin64[64] = {
      0,  12,  25,  37,  49,  60,  71,  81,  90,  98, 106, 112, 117, 122, 125, 126,
    127, 126, 125, 122, 117, 112, 106,  98,  90,  81,  71,  60,  49,  37,  25,  12,
      0, -12, -25, -37, -49, -60, -71, -81, -90, -98,-106,-112,-117,-122,-125,-126,
   -127,-126,-125,-122,-117,-112,-106, -98, -90, -81, -71, -60, -49, -37, -25, -12
};

static char img_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static void img_init_palette(void) {
    BITMAPINFO *bmi;
    LOGPALETTE FAR *lp;
    HGLOBAL hLp;
    int ri;
    int gi;
    int bi;
    int idx;
    int i;

    idx = 0;
    for (ri = 0; ri < 6; ri++) {
        for (gi = 0; gi < 6; gi++) {
            for (bi = 0; bi < 6; bi++) {
                g_pal[idx].r = (unsigned char)(ri * 51);
                g_pal[idx].g = (unsigned char)(gi * 51);
                g_pal[idx].b = (unsigned char)(bi * 51);
                idx++;
            }
        }
    }
    for (i = 0; i < 16; i++) {
        g_pal[216 + i].r = (unsigned char)(i * 17);
        g_pal[216 + i].g = (unsigned char)(i * 17);
        g_pal[216 + i].b = (unsigned char)(i * 17);
    }
    for (i = 0; i < 24; i++) {
        g_pal[232 + i] = g_accents[i];
    }

    memset(g_bmi_buf, 0, sizeof(g_bmi_buf));
    bmi = (BITMAPINFO *)g_bmi_buf;
    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = IMG_W;
    bmi->bmiHeader.biHeight = IMG_H; /* bottom-up (Windows 3.1 native) */
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biBitCount = 8;
    bmi->bmiHeader.biCompression = BI_RGB;
    bmi->bmiHeader.biSizeImage = IMG_PLANE_SZ;
    bmi->bmiHeader.biClrUsed = 256;
    bmi->bmiHeader.biClrImportant = 256;
    for (i = 0; i < 256; i++) {
        bmi->bmiColors[i].rgbRed = g_pal[i].r;
        bmi->bmiColors[i].rgbGreen = g_pal[i].g;
        bmi->bmiColors[i].rgbBlue = g_pal[i].b;
        bmi->bmiColors[i].rgbReserved = 0;
    }

    hLp = GlobalAlloc(GMEM_MOVEABLE, sizeof(LOGPALETTE) + 255 * sizeof(PALETTEENTRY));
    if (hLp) {
        lp = (LOGPALETTE FAR *)GlobalLock(hLp);
        if (lp) {
            lp->palVersion = 0x0300;
            lp->palNumEntries = 256;
            for (i = 0; i < 256; i++) {
                lp->palPalEntry[i].peRed = g_pal[i].r;
                lp->palPalEntry[i].peGreen = g_pal[i].g;
                lp->palPalEntry[i].peBlue = g_pal[i].b;
                lp->palPalEntry[i].peFlags = 0;
            }
            g_hPal = CreatePalette(lp);
            GlobalUnlock(hLp);
        }
        GlobalFree(hLp);
    }
}

static unsigned char clamp_u8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (unsigned char)v;
}

static unsigned char nearest_pal(int r, int g, int b) {
    int i;
    int dr;
    int dg;
    int db;
    long d;
    long best_d;
    int best;

    best = 0;
    best_d = 0x7FFFFFFFL;
    for (i = 0; i < 256; i++) {
        dr = r - (int)g_pal[i].r;
        dg = g - (int)g_pal[i].g;
        db = b - (int)g_pal[i].b;
        d = (long)dr * dr * 2L + (long)dg * dg * 4L + (long)db * db;
        if (d < best_d) {
            best_d = d;
            best = i;
            if (d == 0) break;
        }
    }
    return (unsigned char)best;
}

/* =========================================================================
 * Real Floyd-Steinberg 256-Color Error Diffusion -> Bottom-Up Indexed DIB
 * ========================================================================= */

static void img_quantize_to_dib(void) {
    unsigned char FAR *lpR;
    unsigned char FAR *lpG;
    unsigned char FAR *lpB;
    unsigned char FAR *lpIdx;
    short FAR *err_cur;
    short FAR *err_nxt;
    int err_cnt;
    int i;
    int y;
    int x;
    int r;
    int g;
    int b;
    int er;
    int eg;
    int eb;
    unsigned char pi;
    unsigned long src_off;
    unsigned long dst_off;

    lpR = (unsigned char FAR *)GlobalLock(g_hR);
    lpG = (unsigned char FAR *)GlobalLock(g_hG);
    lpB = (unsigned char FAR *)GlobalLock(g_hB);
    lpIdx = (unsigned char FAR *)GlobalLock(g_hIdx);
    err_cur = (short FAR *)GlobalLock(g_hErr);
    if (!lpR || !lpG || !lpB || !lpIdx || !err_cur) {
        if (err_cur) GlobalUnlock(g_hErr);
        if (lpR) GlobalUnlock(g_hR);
        if (lpG) GlobalUnlock(g_hG);
        if (lpB) GlobalUnlock(g_hB);
        if (lpIdx) GlobalUnlock(g_hIdx);
        return;
    }
    err_cnt = (IMG_W + 2) * 3;
    err_nxt = err_cur + err_cnt;
    for (i = 0; i < err_cnt; i++) {
        err_cur[i] = 0;
    }
    for (y = 0; y < IMG_H; y++) {
        for (i = 0; i < err_cnt; i++) {
            err_nxt[i] = 0;
        }
        src_off = (unsigned long)y * IMG_W;
        /* Bottom-up Windows 3.1 DIB: top row y=0 stored at row IMG_H-1 */
        dst_off = (unsigned long)(IMG_H - 1 - y) * IMG_W;
        for (x = 0; x < IMG_W; x++) {
            r = (int)lpR[src_off + x];
            g = (int)lpG[src_off + x];
            b = (int)lpB[src_off + x];
            if (g_use_dither) {
                r += err_cur[(x + 1) * 3] / 16;
                g += err_cur[(x + 1) * 3 + 1] / 16;
                b += err_cur[(x + 1) * 3 + 2] / 16;
                if (r < 0) r = 0; else if (r > 255) r = 255;
                if (g < 0) g = 0; else if (g > 255) g = 255;
                if (b < 0) b = 0; else if (b > 255) b = 255;
            }
            pi = nearest_pal(r, g, b);
            lpIdx[dst_off + x] = pi;
            if (g_use_dither) {
                er = r - (int)g_pal[pi].r;
                eg = g - (int)g_pal[pi].g;
                eb = b - (int)g_pal[pi].b;
                /* 7/16 right */
                err_cur[(x + 2) * 3]     += (short)(er * 7);
                err_cur[(x + 2) * 3 + 1] += (short)(eg * 7);
                err_cur[(x + 2) * 3 + 2] += (short)(eb * 7);
                /* 3/16 bottom-left */
                err_nxt[x * 3]           += (short)(er * 3);
                err_nxt[x * 3 + 1]       += (short)(eg * 3);
                err_nxt[x * 3 + 2]       += (short)(eb * 3);
                /* 5/16 bottom */
                err_nxt[(x + 1) * 3]     += (short)(er * 5);
                err_nxt[(x + 1) * 3 + 1] += (short)(eg * 5);
                err_nxt[(x + 1) * 3 + 2] += (short)(eb * 5);
                /* 1/16 bottom-right */
                err_nxt[(x + 2) * 3]     += (short)er;
                err_nxt[(x + 2) * 3 + 1] += (short)eg;
                err_nxt[(x + 2) * 3 + 2] += (short)eb;
            }
        }
        for (i = 0; i < err_cnt; i++) {
            err_cur[i] = err_nxt[i];
        }
    }

    GlobalUnlock(g_hErr);
    GlobalUnlock(g_hIdx);
    GlobalUnlock(g_hB);
    GlobalUnlock(g_hG);
    GlobalUnlock(g_hR);
}

/* =========================================================================
 * Built-in Procedural Image Generators (Offline Showcase + Fallback)
 * ========================================================================= */

static unsigned long img_seed_from_text(const char *s) {
    unsigned long h;
    int i;
    h = 5381UL;
    for (i = 0; s[i] != 0; i++) {
        h = ((h << 5) + h) + (unsigned long)(unsigned char)s[i];
    }
    return h;
}

static void img_gen_synthwave(unsigned long seed) {
    unsigned char FAR *lpR;
    unsigned char FAR *lpG;
    unsigned char FAR *lpB;
    int y;
    int x;
    unsigned long off;
    int dx;
    int dy;
    long d2;
    int horizon;
    int sun_cx;
    int sun_cy;
    int r;
    int g;
    int b;
    int band;
    int gx;
    int gy;
    int mtn;

    lpR = (unsigned char FAR *)GlobalLock(g_hR);
    lpG = (unsigned char FAR *)GlobalLock(g_hG);
    lpB = (unsigned char FAR *)GlobalLock(g_hB);
    if (!lpR || !lpG || !lpB) {
        if (lpR) GlobalUnlock(g_hR);
        if (lpG) GlobalUnlock(g_hG);
        if (lpB) GlobalUnlock(g_hB);
        return;
    }

    horizon = 112;
    sun_cx = IMG_W / 2 + (int)((seed % 31UL) - 15UL);
    sun_cy = 78;

    for (y = 0; y < IMG_H; y++) {
        off = (unsigned long)y * IMG_W;
        for (x = 0; x < IMG_W; x++) {
            if (y < horizon) {
                /* Sunset gradient sky */
                r = 18 + (y * 230) / horizon;
                g = 8 + (y * 74) / horizon;
                b = 58 + (y * 70) / horizon - (y > 60 ? ((y - 60) * 60) / 52 : 0);
                /* Stars in upper sky */
                if (y < 64 && (((unsigned long)(x * 37 + y * 91 + (int)(seed & 255)) % 211UL) == 0UL)) {
                    r = 250; g = 248; b = 255;
                }
                /* Synthwave striped sun */
                dx = x - sun_cx;
                dy = y - sun_cy;
                d2 = (long)dx * dx + (long)dy * dy;
                if (d2 < 36L * 36L) {
                    band = (y - (sun_cy - 36)) / 6;
                    if (y < sun_cy || ((y + 1) % 6 >= (band - 4) / 2)) {
                        r = 255;
                        g = 232 - (y - (sun_cy - 36)) * 3;
                        b = 96 - (y - (sun_cy - 36));
                    }
                }
                /* Horizon mountain ridge */
                mtn = horizon - 6 - (int)(abs(g_sin64[(x / 2 + (int)(seed & 15)) & 63]) / 6)
                                  - (int)(abs(g_sin64[(x / 5 + 17) & 63]) / 10);
                if (y >= mtn) {
                    r = 24; g = 10; b = 46;
                    if (y == mtn) { r = 210; g = 58; b = 178; }
                }
            } else {
                /* Perspective neon grid floor */
                gy = y - horizon;
                r = 18 + (gy * 18) / 80;
                g = 8;
                b = 44 + (gy * 56) / 80;
                gx = ((x - IMG_W / 2) * 48) / (gy + 12);
                if (gx < 0) gx = -gx;
                if ((gx % 16) <= 1 || ((gy * 18) / (gy + 26) != ((gy - 1) * 18) / (gy + 25))) {
                    r = 236;
                    g = 44 + (gy / 2);
                    b = 224;
                }
                if (gy < 3) {
                    r = 255; g = 128; b = 248;
                }
            }
            lpR[off + x] = clamp_u8(r);
            lpG[off + x] = clamp_u8(g);
            lpB[off + x] = clamp_u8(b);
        }
    }
    GlobalUnlock(g_hB);
    GlobalUnlock(g_hG);
    GlobalUnlock(g_hR);
    g_last_scene = 0;
}

static void img_gen_mandelbrot(void) {
    unsigned char FAR *lpR;
    unsigned char FAR *lpG;
    unsigned char FAR *lpB;
    int y;
    int x;
    int iter;
    long cr;
    long ci;
    long zr;
    long zi;
    long zr2;
    long zi2;
    long tmp;
    unsigned long off;

    lpR = (unsigned char FAR *)GlobalLock(g_hR);
    lpG = (unsigned char FAR *)GlobalLock(g_hG);
    lpB = (unsigned char FAR *)GlobalLock(g_hB);
    if (!lpR || !lpG || !lpB) {
        if (lpR) GlobalUnlock(g_hR);
        if (lpG) GlobalUnlock(g_hG);
        if (lpB) GlobalUnlock(g_hB);
        return;
    }

    for (y = 0; y < IMG_H; y++) {
        ci = -1126L + ((long)y * 2252L) / IMG_H;
        off = (unsigned long)y * IMG_W;
        for (x = 0; x < IMG_W; x++) {
            cr = -2250L + ((long)x * 3050L) / IMG_W;
            zr = 0;
            zi = 0;
            for (iter = 0; iter < 48; iter++) {
                zr2 = (zr * zr) >> 10;
                zi2 = (zi * zi) >> 10;
                if (zr2 + zi2 > 4096L) break;
                tmp = zr2 - zi2 + cr;
                zi = ((zr * zi) >> 9) + ci;
                zr = tmp;
            }
            if (iter == 48) {
                lpR[off + x] = 8;
                lpG[off + x] = 8;
                lpB[off + x] = 24;
            } else {
                lpR[off + x] = clamp_u8(20 + (iter * 19) % 235);
                lpG[off + x] = clamp_u8(12 + (iter * 11) % 220);
                lpB[off + x] = clamp_u8(64 + (iter * 23) % 190);
            }
        }
    }
    GlobalUnlock(g_hB);
    GlobalUnlock(g_hG);
    GlobalUnlock(g_hR);
    g_last_scene = 1;
}

static void img_gen_plasma(unsigned long seed) {
    unsigned char FAR *lpR;
    unsigned char FAR *lpG;
    unsigned char FAR *lpB;
    int y;
    int x;
    int v;
    int s;
    unsigned long off;

    lpR = (unsigned char FAR *)GlobalLock(g_hR);
    lpG = (unsigned char FAR *)GlobalLock(g_hG);
    lpB = (unsigned char FAR *)GlobalLock(g_hB);
    if (!lpR || !lpG || !lpB) {
        if (lpR) GlobalUnlock(g_hR);
        if (lpG) GlobalUnlock(g_hG);
        if (lpB) GlobalUnlock(g_hB);
        return;
    }
    s = (int)(seed & 63UL);
    for (y = 0; y < IMG_H; y++) {
        off = (unsigned long)y * IMG_W;
        for (x = 0; x < IMG_W; x++) {
            v = (int)g_sin64[(x / 4 + s) & 63]
              + (int)g_sin64[(y / 3 + s * 2) & 63]
              + (int)g_sin64[((x + y) / 5) & 63]
              + (int)g_sin64[((x - y + 512) / 6) & 63];
            lpR[off + x] = clamp_u8(128 + g_sin64[(v / 8 + 32) & 63]);
            lpG[off + x] = clamp_u8(128 + g_sin64[(v / 8 + 53) & 63]);
            lpB[off + x] = clamp_u8(128 + g_sin64[(v / 8 + 11) & 63]);
        }
    }
    GlobalUnlock(g_hB);
    GlobalUnlock(g_hG);
    GlobalUnlock(g_hR);
    g_last_scene = 2;
}

/* =========================================================================
 * Compact C89 BMP & PNG Image Decoders (for AI image payloads)
 * ========================================================================= */

static unsigned int rd_le16(const unsigned char FAR *p) {
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

static unsigned long rd_le32(const unsigned char FAR *p) {
    return (unsigned long)p[0] |
           ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) |
           ((unsigned long)p[3] << 24);
}

static int img_decode_bmp(const unsigned char FAR *buf, unsigned long len) {
    unsigned long pix_off;
    long sw;
    long sh;
    int top_down;
    unsigned int bpp;
    unsigned long stride;
    unsigned char FAR *lpR;
    unsigned char FAR *lpG;
    unsigned char FAR *lpB;
    unsigned int x;
    unsigned int y;
    unsigned long sx;
    unsigned long sy;
    unsigned long src_row;
    unsigned long dst_off;
    unsigned char r;
    unsigned char g;
    unsigned char b;
    unsigned char idx;
    const unsigned char FAR *pal_ptr;

    if (len < 54 || buf[0] != 'B' || buf[1] != 'M') {
        return -1;
    }
    pix_off = rd_le32(buf + 10);
    sw = (long)rd_le32(buf + 18);
    sh = (long)rd_le32(buf + 22);
    bpp = rd_le16(buf + 28);
    if (sw <= 0 || sh == 0 || (bpp != 24 && bpp != 8)) {
        return -2;
    }
    top_down = (sh < 0);
    if (top_down) sh = -sh;
    stride = (((unsigned long)sw * bpp + 31UL) / 32UL) * 4UL;
    if (pix_off + stride > len) {
        return -3;
    }
    pal_ptr = buf + 54;

    lpR = (unsigned char FAR *)GlobalLock(g_hR);
    lpG = (unsigned char FAR *)GlobalLock(g_hG);
    lpB = (unsigned char FAR *)GlobalLock(g_hB);
    if (!lpR || !lpG || !lpB) {
        if (lpR) GlobalUnlock(g_hR);
        if (lpG) GlobalUnlock(g_hG);
        if (lpB) GlobalUnlock(g_hB);
        return -4;
    }

    for (y = 0; y < IMG_H; y++) {
        sy = ((unsigned long)y * (unsigned long)sh) / IMG_H;
        if (!top_down) sy = (unsigned long)(sh - 1) - sy;
        src_row = pix_off + sy * stride;
        dst_off = (unsigned long)y * IMG_W;
        for (x = 0; x < IMG_W; x++) {
            sx = ((unsigned long)x * (unsigned long)sw) / IMG_W;
            if (bpp == 24 && src_row + sx * 3UL + 2UL < len) {
                b = buf[src_row + sx * 3UL];
                g = buf[src_row + sx * 3UL + 1UL];
                r = buf[src_row + sx * 3UL + 2UL];
            } else if (bpp == 8 && src_row + sx < len) {
                idx = buf[src_row + sx];
                b = pal_ptr[(unsigned long)idx * 4UL];
                g = pal_ptr[(unsigned long)idx * 4UL + 1UL];
                r = pal_ptr[(unsigned long)idx * 4UL + 2UL];
            } else {
                r = 0; g = 0; b = 0;
            }
            lpR[dst_off + x] = r;
            lpG[dst_off + x] = g;
            lpB[dst_off + x] = b;
        }
    }
    GlobalUnlock(g_hB);
    GlobalUnlock(g_hG);
    GlobalUnlock(g_hR);
    return 0;
}

/* Minimal RFC 1950/1951 inflate + PNG filter 0..4 decoder */
#define IINF_BITS 15
#define IINF_LC   286
#define IINF_DC   30

typedef struct {
    short count[IINF_BITS + 1];
    short symbol[IINF_LC];
} IINF_HUFF;

typedef struct {
    const unsigned char FAR *in;
    unsigned long in_len;
    unsigned long in_pos;
    unsigned long bitbuf;
    int bitcnt;
    unsigned char FAR *win;
    unsigned int win_pos;
    unsigned long out_total;
    int err;
    unsigned int w;
    unsigned int h;
    unsigned char ct;
    unsigned char bpp;
    unsigned int row_bytes;
    unsigned int row_idx;
    unsigned int col_pos;
    unsigned char cur_f;
    unsigned char plte[256][3];
    unsigned char row_cur[1540];
    unsigned char row_prev[1540];
    unsigned char FAR *lpR;
    unsigned char FAR *lpG;
    unsigned char FAR *lpB;
    IINF_HUFF lh;
    IINF_HUFF dh;
    short lens[IINF_LC + IINF_DC];
} IMG_PNG;

static int ipng_build(IINF_HUFF FAR *h, const short FAR *lens, int num) {
    int offs[IINF_BITS + 1];
    int len;
    int left;
    int sym;
    for (len = 0; len <= IINF_BITS; len++) h->count[len] = 0;
    for (sym = 0; sym < num; sym++) h->count[lens[sym]]++;
    if (h->count[0] == num) return 0;
    left = 1;
    for (len = 1; len <= IINF_BITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;
    }
    offs[1] = 0;
    for (len = 1; len < IINF_BITS; len++) offs[len + 1] = offs[len] + h->count[len];
    for (sym = 0; sym < num; sym++) {
        if (lens[sym] != 0) h->symbol[offs[lens[sym]]++] = (short)sym;
    }
    return left;
}

static unsigned long ipng_bits(IMG_PNG FAR *s, int need) {
    unsigned long v;
    v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_len) { s->err = -1; return 0; }
        v |= ((unsigned long)s->in[s->in_pos++]) << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return v & ((1UL << need) - 1UL);
}

static int ipng_dec(IMG_PNG FAR *s, const IINF_HUFF FAR *h) {
    int len;
    int code;
    int first;
    int index;
    int count;
    code = 0; first = 0; index = 0;
    for (len = 1; len <= IINF_BITS; len++) {
        if (s->bitcnt == 0) {
            if (s->in_pos >= s->in_len) { s->err = -2; return -1; }
            s->bitbuf = (unsigned long)s->in[s->in_pos++];
            s->bitcnt = 8;
        }
        code |= (int)(s->bitbuf & 1UL);
        s->bitbuf >>= 1;
        s->bitcnt--;
        count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    s->err = -3;
    return -1;
}

static void ipng_flush_row(IMG_PNG FAR *s) {
    unsigned int i;
    unsigned int x;
    unsigned int dy;
    unsigned int sx;
    int a;
    int b;
    int c;
    int p;
    int pa;
    int pb;
    int pc;
    int v;
    unsigned long dst_off;

    for (i = 0; i < s->row_bytes; i++) {
        a = (i >= s->bpp) ? (int)s->row_cur[i - s->bpp] : 0;
        b = (int)s->row_prev[i];
        c = (i >= s->bpp) ? (int)s->row_prev[i - s->bpp] : 0;
        v = (int)s->row_cur[i];
        if (s->cur_f == 1) v = (v + a) & 255;
        else if (s->cur_f == 2) v = (v + b) & 255;
        else if (s->cur_f == 3) v = (v + ((a + b) >> 1)) & 255;
        else if (s->cur_f == 4) {
            p = a + b - c;
            pa = p - a; if (pa < 0) pa = -pa;
            pb = p - b; if (pb < 0) pb = -pb;
            pc = p - c; if (pc < 0) pc = -pc;
            v = (v + ((pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c))) & 255;
        }
        s->row_cur[i] = (unsigned char)v;
    }

    if (s->h > 0) {
        dy = (unsigned int)(((unsigned long)s->row_idx * IMG_H) / s->h);
        if (dy < IMG_H) {
            dst_off = (unsigned long)dy * IMG_W;
            for (x = 0; x < IMG_W; x++) {
                sx = (unsigned int)(((unsigned long)x * s->w) / IMG_W);
                if (s->ct == 3) {
                    unsigned char idx = s->row_cur[sx];
                    s->lpR[dst_off + x] = s->plte[idx][0];
                    s->lpG[dst_off + x] = s->plte[idx][1];
                    s->lpB[dst_off + x] = s->plte[idx][2];
                } else if (s->ct == 2 || s->ct == 6) {
                    s->lpR[dst_off + x] = s->row_cur[sx * s->bpp];
                    s->lpG[dst_off + x] = s->row_cur[sx * s->bpp + 1];
                    s->lpB[dst_off + x] = s->row_cur[sx * s->bpp + 2];
                } else {
                    unsigned char gv = s->row_cur[sx * s->bpp];
                    s->lpR[dst_off + x] = gv;
                    s->lpG[dst_off + x] = gv;
                    s->lpB[dst_off + x] = gv;
                }
            }
        }
    }
    for (i = 0; i < s->row_bytes; i++) {
        s->row_prev[i] = s->row_cur[i];
    }
    s->row_idx++;
}

static void ipng_emit(IMG_PNG FAR *s, unsigned char b) {
    s->win[s->win_pos] = b;
    s->win_pos = (unsigned int)((s->win_pos + 1U) & 32767U);
    s->out_total++;
    if (s->row_idx >= s->h) return;
    if (s->col_pos == 0) {
        s->cur_f = (unsigned char)(b <= 4 ? b : 0);
        s->col_pos = 1;
        return;
    }
    if (s->col_pos - 1 < 1536U) {
        s->row_cur[s->col_pos - 1] = b;
    }
    s->col_pos++;
    if (s->col_pos - 1 >= s->row_bytes) {
        ipng_flush_row(s);
        s->col_pos = 0;
    }
}

static int ipng_codes(IMG_PNG FAR *s) {
    static const unsigned short lb[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const unsigned char le[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const unsigned short db[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const unsigned char de[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    int sym;
    unsigned int len;
    unsigned int dist;
    for (;;) {
        sym = ipng_dec(s, &s->lh);
        if (sym < 0) return -1;
        if (sym < 256) ipng_emit(s, (unsigned char)sym);
        else if (sym == 256) return 0;
        else {
            sym -= 257;
            if (sym >= 29) return -2;
            len = lb[sym] + (unsigned int)ipng_bits(s, le[sym]);
            sym = ipng_dec(s, &s->dh);
            if (sym < 0 || sym >= 30) return -3;
            dist = db[sym] + (unsigned int)ipng_bits(s, de[sym]);
            if (dist == 0 || dist > 32768U) return -4;
            while (len-- > 0) {
                ipng_emit(s, s->win[(s->win_pos - dist) & 32767U]);
            }
        }
    }
}

static unsigned long rd_be32_f(const unsigned char FAR *p) {
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8) | (unsigned long)p[3];
}

static int img_decode_png(const unsigned char FAR *png, unsigned long plen) {
    static const unsigned char sig[8] = { 137,80,78,71,13,10,26,10 };
    static const unsigned char ord[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    unsigned char FAR *lpIdat;
    unsigned char FAR *lpWin;
    IMG_PNG FAR *sp;
    unsigned long pos;
    unsigned long clen;
    unsigned long idat_len;
    unsigned long i;
    int last;
    int type;
    int rc;
    int nlen;
    int ndist;
    int ncode;
    int sym;
    int rep;
    short val;
    char tag[5];

    if (plen < 33) return -1;
    for (i = 0; i < 8; i++) if (png[i] != sig[i]) return -2;

    lpIdat = (unsigned char FAR *)GlobalLock(g_hIdat);
    lpWin = (unsigned char FAR *)GlobalLock(g_hWin);
    sp = (IMG_PNG FAR *)GlobalLock(g_hIpng);
    if (!lpIdat || !lpWin || !sp) {
        if (sp) GlobalUnlock(g_hIpng);
        if (lpWin) GlobalUnlock(g_hWin);
        if (lpIdat) GlobalUnlock(g_hIdat);
        return -3;
    }
    for (i = 0; i < (unsigned long)sizeof(IMG_PNG); i++) {
        ((unsigned char FAR *)sp)[i] = 0;
    }
    sp->lpR = (unsigned char FAR *)GlobalLock(g_hR);
    sp->lpG = (unsigned char FAR *)GlobalLock(g_hG);
    sp->lpB = (unsigned char FAR *)GlobalLock(g_hB);
    sp->win = lpWin;
    if (!sp->lpR || !sp->lpG || !sp->lpB) {
        rc = -3;
        goto done;
    }

    pos = 8; idat_len = 0;
    while (pos + 12 <= plen) {
        clen = rd_be32_f(png + pos);
        for (i = 0; i < 4; i++) tag[i] = (char)png[pos + 4 + i];
        tag[4] = 0;
        pos += 8;
        if (pos + clen + 4 > plen) { rc = -4; goto done; }
        if (strcmp(tag, "IHDR") == 0 && clen == 13) {
            sp->w = (unsigned int)rd_be32_f(png + pos);
            sp->h = (unsigned int)rd_be32_f(png + pos + 4);
            if (png[pos + 8] != 8 || png[pos + 12] != 0) { rc = -5; goto done; }
            sp->ct = png[pos + 9];
            if (sp->ct == 0) sp->bpp = 1;
            else if (sp->ct == 2) sp->bpp = 3;
            else if (sp->ct == 3) sp->bpp = 1;
            else if (sp->ct == 4) sp->bpp = 2;
            else if (sp->ct == 6) sp->bpp = 4;
            else { rc = -6; goto done; }
            sp->row_bytes = sp->w * sp->bpp;
            if (sp->row_bytes > 1536U) { rc = -7; goto done; }
        } else if (strcmp(tag, "PLTE") == 0) {
            for (i = 0; i < clen / 3UL && i < 256; i++) {
                sp->plte[i][0] = png[pos + i * 3];
                sp->plte[i][1] = png[pos + i * 3 + 1];
                sp->plte[i][2] = png[pos + i * 3 + 2];
            }
        } else if (strcmp(tag, "IDAT") == 0) {
            if (idat_len + clen > 49152UL) { rc = -8; goto done; }
            for (i = 0; i < clen; i++) lpIdat[idat_len + i] = png[pos + i];
            idat_len += clen;
        } else if (strcmp(tag, "IEND") == 0) {
            break;
        }
        pos += clen + 4;
    }
    if (idat_len < 6 || sp->w == 0) { rc = -9; goto done; }

    sp->in = lpIdat;
    sp->in_len = idat_len;
    sp->in_pos = (lpIdat[1] & 0x20U) ? 6UL : 2UL;
    rc = 0;
    do {
        last = (int)ipng_bits(sp, 1);
        type = (int)ipng_bits(sp, 2);
        if (sp->err) { rc = -10; break; }
        if (type == 0) {
            unsigned int sl;
            sp->bitbuf = 0; sp->bitcnt = 0;
            sl = rd_le16(lpIdat + sp->in_pos);
            sp->in_pos += 4;
            while (sl-- > 0 && sp->in_pos < idat_len) {
                ipng_emit(sp, lpIdat[sp->in_pos++]);
            }
        } else if (type == 1) {
            for (i = 0; i <= 143; i++) sp->lens[i] = 8;
            for (; i <= 255; i++) sp->lens[i] = 9;
            for (; i <= 279; i++) sp->lens[i] = 7;
            for (; i <= 287; i++) sp->lens[i] = 8;
            ipng_build(&sp->lh, sp->lens, 288);
            for (i = 0; i < 30; i++) sp->lens[i] = 5;
            ipng_build(&sp->dh, sp->lens, 30);
            rc = ipng_codes(sp);
        } else if (type == 2) {
            nlen = (int)ipng_bits(sp, 5) + 257;
            ndist = (int)ipng_bits(sp, 5) + 1;
            ncode = (int)ipng_bits(sp, 4) + 4;
            for (i = 0; i < 19; i++) sp->lens[i] = 0;
            for (i = 0; i < (unsigned long)ncode; i++) sp->lens[ord[i]] = (short)ipng_bits(sp, 3);
            ipng_build(&sp->lh, sp->lens, 19);
            i = 0;
            while ((int)i < nlen + ndist) {
                sym = ipng_dec(sp, &sp->lh);
                if (sym < 0) { rc = -11; break; }
                if (sym < 16) sp->lens[i++] = (short)sym;
                else {
                    val = 0;
                    if (sym == 16) { val = sp->lens[i - 1]; rep = 3 + (int)ipng_bits(sp, 2); }
                    else if (sym == 17) rep = 3 + (int)ipng_bits(sp, 3);
                    else rep = 11 + (int)ipng_bits(sp, 7);
                    while (rep-- > 0 && (int)i < nlen + ndist) sp->lens[i++] = val;
                }
            }
            if (rc == 0) {
                ipng_build(&sp->lh, sp->lens, nlen);
                ipng_build(&sp->dh, sp->lens + nlen, ndist);
                rc = ipng_codes(sp);
            }
        } else {
            rc = -12;
        }
    } while (!last && rc == 0);

done:
    if (sp->lpB) GlobalUnlock(g_hB);
    if (sp->lpG) GlobalUnlock(g_hG);
    if (sp->lpR) GlobalUnlock(g_hR);
    GlobalUnlock(g_hIpng);
    if (lpWin) GlobalUnlock(g_hWin);
    if (lpIdat) GlobalUnlock(g_hIdat);
    return rc;
}

/* =========================================================================
 * Streaming Base64 Decoder
 * ========================================================================= */

typedef struct {
    unsigned char q[4];
    int qlen;
    unsigned char FAR *out;
    unsigned long cap;
    unsigned long len;
} B64_STREAM;

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= 'a' && c <= 'z') return 26 + (int)(c - 'a');
    if (c >= '0' && c <= '9') return 52 + (int)(c - '0');
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static void b64_feed(B64_STREAM *bs, unsigned char ch) {
    int v;
    unsigned char o0;
    unsigned char o1;
    unsigned char o2;
    if (ch == '=') {
        if (bs->qlen == 2) {
            o0 = (unsigned char)((bs->q[0] << 2) | (bs->q[1] >> 4));
            if (bs->len < bs->cap) bs->out[bs->len++] = o0;
            bs->qlen = 0;
        } else if (bs->qlen == 3) {
            o0 = (unsigned char)((bs->q[0] << 2) | (bs->q[1] >> 4));
            o1 = (unsigned char)(((bs->q[1] & 15) << 4) | (bs->q[2] >> 2));
            if (bs->len < bs->cap) bs->out[bs->len++] = o0;
            if (bs->len < bs->cap) bs->out[bs->len++] = o1;
            bs->qlen = 0;
        }
        return;
    }
    v = b64_val(ch);
    if (v < 0) return;
    bs->q[bs->qlen++] = (unsigned char)v;
    if (bs->qlen == 4) {
        o0 = (unsigned char)((bs->q[0] << 2) | (bs->q[1] >> 4));
        o1 = (unsigned char)(((bs->q[1] & 15) << 4) | (bs->q[2] >> 2));
        o2 = (unsigned char)(((bs->q[2] & 3) << 6) | bs->q[3]);
        if (bs->len < bs->cap) bs->out[bs->len++] = o0;
        if (bs->len < bs->cap) bs->out[bs->len++] = o1;
        if (bs->len < bs->cap) bs->out[bs->len++] = o2;
        bs->qlen = 0;
    }
}

/* =========================================================================
 * Windows 3.1 Bottom-Up BMP Writer (biHeight = 192 > 0)
 * ========================================================================= */

static int img_save_bmp(const char *path) {
    HFILE hf;
    BITMAPFILEHEADER bfh;
    unsigned char FAR *lpIdx;
    unsigned long file_size;
    unsigned long off;
    unsigned int chunk;

    file_size = (unsigned long)sizeof(BITMAPFILEHEADER) +
                (unsigned long)sizeof(g_bmi_buf) + IMG_PLANE_SZ;
    memset(&bfh, 0, sizeof(bfh));
    bfh.bfType = 0x4D42; /* 'BM' */
    bfh.bfSize = file_size;
    bfh.bfOffBits = (unsigned long)sizeof(BITMAPFILEHEADER) +
                    (unsigned long)sizeof(g_bmi_buf);

    hf = _lcreat(path, 0);
    if (hf == HFILE_ERROR) {
        return 0;
    }
    _lwrite(hf, (LPSTR)&bfh, sizeof(bfh));
    _lwrite(hf, (LPSTR)g_bmi_buf, sizeof(g_bmi_buf));

    lpIdx = (unsigned char FAR *)GlobalLock(g_hIdx);
    if (lpIdx) {
        off = 0;
        while (off < IMG_PLANE_SZ) {
            chunk = 16384U;
            if (IMG_PLANE_SZ - off < (unsigned long)chunk) {
                chunk = (unsigned int)(IMG_PLANE_SZ - off);
            }
            _lwrite(hf, (LPSTR)(lpIdx + off), chunk);
            off += (unsigned long)chunk;
        }
        GlobalUnlock(g_hIdx);
    }
    _lclose(hf);
    g_last_bmp_bytes = file_size;
    return 1;
}

static void img_write_log(const char *ev, int b64_ok) {
    HFILE hf;
    char line[256];
    hf = _lcreat(IMG_LOG_PATH, 0);
    if (hf == HFILE_ERROR) return;
    wsprintf(line, "EVENT=%s\r\nBMP=%s\r\nBYTES=%lu\r\nDIM=%dx%d\r\nDITHER=%s\r\nB64_TEST=%s\r\nSTATUS=%s\r\n",
             (LPSTR)ev, (LPSTR)IMG_BMP_PATH, g_last_bmp_bytes,
             IMG_W, IMG_H,
             (LPSTR)(g_use_dither ? "FLOYD_STEINBERG" : "NEAREST"),
             (LPSTR)(b64_ok ? "PASS" : "FAIL"),
             (LPSTR)g_status);
    _lwrite(hf, line, lstrlen(line));
    _lclose(hf);
}

/* =========================================================================
 * DOS Environment Key Loader & Masked In-Memory Dialog
 * ========================================================================= */

static void load_key_from_env(void) {
    LPSTR env;
    LPSTR p;
    const char *tgt = "GEMINI_API_KEY";
    int tlen;
    int i;
    int ok;
    int n;

    g_api_key[0] = 0;
    env = GetDOSEnvironment();
    if (!env) return;
    tlen = lstrlen(tgt);
    p = env;
    while (*p != 0) {
        ok = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || img_lower(p[i]) != img_lower(tgt[i])) { ok = 0; break; }
        }
        if (ok && p[tlen] == '=') {
            p += tlen + 1;
            n = 0;
            while (*p != 0 && n < (int)sizeof(g_api_key) - 1) g_api_key[n++] = *p++;
            g_api_key[n] = 0;
            while (n > 0 && (g_api_key[n - 1] == '\r' || g_api_key[n - 1] == '\n' || g_api_key[n - 1] == ' ')) {
                g_api_key[--n] = 0;
            }
            break;
        }
        while (*p != 0) p++;
        p++;
    }
}

LRESULT FAR PASCAL KeyDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Gemini API Key (in-memory only, never saved):",
                     WS_CHILD | WS_VISIBLE, 12, 10, 300, 18, hwnd, NULL, g_hInst, NULL);
        g_hKeyEdit = CreateWindow("EDIT", g_api_key,
                                  WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
                                  12, 32, 300, 22, hwnd, (HMENU)ID_DLG_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     90, 64, 68, 24, hwnd, (HMENU)ID_DLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     166, 64, 68, 24, hwnd, (HMENU)ID_DLG_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     242, 64, 68, 24, hwnd, (HMENU)ID_DLG_CANCEL, g_hInst, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hKeyEdit, (LPSTR)g_api_key, sizeof(g_api_key));
            DestroyWindow(hwnd);
            g_hKeyDlg = NULL;
            InvalidateRect(g_hWnd, NULL, TRUE);
            return 0;
        } else if (wParam == ID_DLG_CLR) {
            g_api_key[0] = 0;
            SetWindowText(g_hKeyEdit, "");
            return 0;
        } else if (wParam == ID_DLG_CANCEL) {
            DestroyWindow(hwnd);
            g_hKeyDlg = NULL;
            return 0;
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        g_hKeyDlg = NULL;
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

static void open_key_dialog(void) {
    WNDCLASS wc;
    if (g_hKeyDlg) {
        SetFocus(g_hKeyDlg);
        return;
    }
    wc.style = 0;
    wc.lpfnWndProc = KeyDlgProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = g_hInst;
    wc.hIcon = NULL;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "IMG92KeyDlg";
    RegisterClass(&wc);

    g_hKeyDlg = CreateWindow("IMG92KeyDlg", "Set GEMINI_API_KEY",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                             180, 180, 336, 128, g_hWnd, NULL, g_hInst, NULL);
    ShowWindow(g_hKeyDlg, SW_SHOW);
    UpdateWindow(g_hKeyDlg);
}

/* =========================================================================
 * Direct TLS 1.3 AI Image Generation Client
 * ========================================================================= */

static int img_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    NET92_TCP *tcp;
    unsigned int sent;
    int r;
    tcp = (NET92_TCP *)io;
    sent = 0;
    while (sent < len) {
        r = net92_tcp_send(tcp, buf + sent, len - sent);
        if (r < 0) return r;
        if (r == 0) break;
        sent += (unsigned int)r;
    }
    return (int)sent;
}

static int img_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void img_generate_ai(void) {
    char prompt[256];
    char body[512];
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    B64_STREAM bs;
    unsigned char FAR *lpBin;
    int plen;
    int blen;
    int hlen;
    int i;
    int n;
    int http;
    int http_stage;
    int in_hdr;
    int in_data;
    int match_pos;
    unsigned long seed;
    unsigned char c;
    static const char needle[] = "\"data\":\"";
    int nlen;
    char hdr_tail[4];

    GetWindowText(g_hPrompt, (LPSTR)prompt, sizeof(prompt));
    seed = img_seed_from_text(prompt);

    if (lstrlen(g_api_key) == 0) {
        img_gen_synthwave(seed);
        img_quantize_to_dib();
        img_save_bmp(IMG_BMP_PATH);
        lstrcpy(g_status, "No GEMINI_API_KEY set; rendered offline Synthwave + Floyd-Steinberg BMP.");
        InvalidateRect(g_hWnd, NULL, TRUE);
        return;
    }

    if (!g_net_ready) {
        if (net92_init() != NET92_OK) {
            img_gen_synthwave(seed);
            img_quantize_to_dib();
            lstrcpy(g_status, "NE2000 unavailable; rendered offline Synthwave preview.");
            InvalidateRect(g_hWnd, NULL, TRUE);
            return;
        }
        g_net_ready = 1;
    }

    lstrcpy(g_status, "Resolving & connecting TLS 1.3 to generativelanguage.googleapis.com ...");
    InvalidateRect(g_hWnd, NULL, FALSE);
    UpdateWindow(g_hWnd);

    if (net92_dns(IMG_HOST, ip) != NET92_OK) {
        img_gen_synthwave(seed);
        img_quantize_to_dib();
        lstrcpy(g_status, "DNS failed; rendered offline Synthwave preview.");
        InvalidateRect(g_hWnd, NULL, TRUE);
        return;
    }
    memset(&tcp, 0, sizeof(tcp));
    if (net92_tcp_connect(&tcp, ip, IMG_PORT, 8000) != NET92_OK) {
        img_gen_synthwave(seed);
        img_quantize_to_dib();
        lstrcpy(g_status, "TCP:443 connect failed; rendered offline Synthwave preview.");
        InvalidateRect(g_hWnd, NULL, TRUE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, img_tls_send_cb, img_tls_recv_cb, &tcp, IMG_HOST) != TLS92_OK) {
        net92_tcp_close(&tcp);
        img_gen_synthwave(seed);
        img_quantize_to_dib();
        lstrcpy(g_status, "TLS 1.3 handshake failed; rendered offline Synthwave preview.");
        InvalidateRect(g_hWnd, NULL, TRUE);
        return;
    }

    /* Escape prompt lightly for JSON */
    blen = 0;
    lstrcpy(body, "{\"contents\":[{\"parts\":[{\"text\":\"");
    blen = lstrlen(body);
    plen = lstrlen(prompt);
    for (i = 0; i < plen && blen < (int)sizeof(body) - 96; i++) {
        c = (unsigned char)prompt[i];
        if (c == '"' || c == '\\') { body[blen++] = '\\'; body[blen++] = (char)c; }
        else if (c >= 0x20) body[blen++] = (char)c;
    }
    lstrcpy(body + blen, "\"}]}],\"generationConfig\":{\"responseModalities\":[\"IMAGE\"]}}");
    blen = lstrlen(body);

    wsprintf((LPSTR)g_req_buf,
             "POST %s HTTP/1.0\r\nHost: %s\r\nx-goog-api-key: %s\r\n"
             "Content-Type: application/json\r\nAccept-Encoding: identity\r\n"
             "Content-Length: %d\r\nConnection: close\r\n\r\n",
             (LPSTR)IMG_PATH, (LPSTR)IMG_HOST, (LPSTR)g_api_key, blen);
    hlen = lstrlen((LPSTR)g_req_buf);
    memcpy(g_req_buf + hlen, body, (unsigned int)blen);

    tls92_send(tls, g_req_buf, (unsigned int)(hlen + blen));
    /* Wipe header containing API key immediately after send */
    memset(g_req_buf, 0, sizeof(g_req_buf));

    lpBin = (unsigned char FAR *)GlobalLock(g_hBin);
    memset(&bs, 0, sizeof(bs));
    bs.out = lpBin;
    bs.cap = IMG_B64_CAP;

    in_hdr = 1;
    in_data = 0;
    match_pos = 0;
    http = 0;
    http_stage = 0;
    nlen = (int)strlen(needle);
    memset(hdr_tail, 0, sizeof(hdr_tail));

    while ((n = tls92_recv(tls, g_near_chunk, sizeof(g_near_chunk), 10000)) > 0) {
        for (i = 0; i < n; i++) {
            c = g_near_chunk[i];
            if (in_hdr) {
                if (http_stage == 0 && c >= '0' && c <= '9' && hdr_tail[3] == ' ') {
                    http = (int)(c - '0');
                    http_stage = 1;
                } else if (http_stage >= 1 && http_stage < 3 && c >= '0' && c <= '9') {
                    http = http * 10 + (int)(c - '0');
                    http_stage++;
                } else if (http_stage >= 1 && http_stage < 3) {
                    http_stage = 3;
                }
                hdr_tail[0] = hdr_tail[1];
                hdr_tail[1] = hdr_tail[2];
                hdr_tail[2] = hdr_tail[3];
                hdr_tail[3] = (char)c;
                if (hdr_tail[0] == '\r' && hdr_tail[1] == '\n' &&
                    hdr_tail[2] == '\r' && hdr_tail[3] == '\n') {
                    in_hdr = 0;
                }
            } else if (!in_data) {
                if (c == (unsigned char)needle[match_pos]) {
                    match_pos++;
                    if (match_pos == nlen) {
                        in_data = 1;
                    }
                } else if (c == (unsigned char)needle[0]) {
                    match_pos = 1;
                } else {
                    match_pos = 0;
                }
            } else {
                if (c == '"') {
                    in_data = 2;
                    break;
                }
                b64_feed(&bs, c);
            }
        }
        if (in_data == 2) break;
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);

    if (lpBin && bs.len > 32) {
        if (lpBin[0] == 'B' && lpBin[1] == 'M' && img_decode_bmp(lpBin, bs.len) == 0) {
            img_quantize_to_dib();
            img_save_bmp(IMG_BMP_PATH);
            wsprintf(g_status, "AI BMP decoded (%lu B) -> Floyd-Steinberg %s", bs.len, (LPSTR)IMG_BMP_PATH);
        } else if (lpBin[0] == 137 && lpBin[1] == 80 && img_decode_png(lpBin, bs.len) == 0) {
            img_quantize_to_dib();
            img_save_bmp(IMG_BMP_PATH);
            wsprintf(g_status, "AI PNG decoded (%lu B) -> Floyd-Steinberg %s", bs.len, (LPSTR)IMG_BMP_PATH);
        } else if (lpBin[0] == 0xFF && lpBin[1] == 0xD8) {
            HFILE hf = _lcreat(IMG_JPG_PATH, 0);
            if (hf != HFILE_ERROR) {
                unsigned long off = 0;
                while (off < bs.len) {
                    unsigned int ch = (bs.len - off > 16384UL) ? 16384U : (unsigned int)(bs.len - off);
                    _lwrite(hf, (LPSTR)(lpBin + off), ch);
                    off += (unsigned long)ch;
                }
                _lclose(hf);
            }
            img_gen_synthwave(seed);
            img_quantize_to_dib();
            img_save_bmp(IMG_BMP_PATH);
            wsprintf(g_status, "AI JPEG saved (%lu B -> %s); procedural fallback dithered.",
                     bs.len, (LPSTR)IMG_JPG_PATH);
        } else {
            img_gen_synthwave(seed);
            img_quantize_to_dib();
            img_save_bmp(IMG_BMP_PATH);
            wsprintf(g_status, "HTTP %d | AI image %lu B unsupported fmt; offline fallback rendered.",
                     http, bs.len);
        }
    } else {
        img_gen_synthwave(seed);
        img_quantize_to_dib();
        img_save_bmp(IMG_BMP_PATH);
        wsprintf(g_status, "HTTP %d | No inline image payload (fallback Synthwave dithered).", http);
    }

    if (lpBin) GlobalUnlock(g_hBin);
    InvalidateRect(g_hWnd, NULL, TRUE);
}

static void img_paint(HWND hwnd, HDC hdc) {
    RECT rc;
    RECT side;
    RECT bar;
    HBRUSH hBg;
    HBRUSH hWhite;
    HPEN hBorder;
    HGDIOBJ oldObj;
    HGDIOBJ oldBr;
    HPALETTE oldPal;
    HFONT oldFont;
    unsigned char FAR *lpIdx;
    char info[128];

    GetClientRect(hwnd, &rc);
    oldPal = g_hPal ? SelectPalette(hdc, g_hPal, FALSE) : NULL;
    if (g_hPal) RealizePalette(hdc);

    hBg = CreateSolidBrush(RGB(212, 208, 200));
    hWhite = CreateSolidBrush(RGB(255, 255, 255));
    hBorder = CreatePen(PS_SOLID, 1, RGB(88, 96, 108));
    FillRect(hdc, &rc, hBg);

    /* Render 256x192 bottom-up DIB at 2x scale (512x384) */
    lpIdx = (unsigned char FAR *)GlobalLock(g_hIdx);
    if (lpIdx) {
        StretchDIBits(hdc,
                      CANVAS_X, CANVAS_Y, CANVAS_W, CANVAS_H,
                      0, 0, IMG_W, IMG_H,
                      lpIdx, (BITMAPINFO FAR *)g_bmi_buf, DIB_RGB_COLORS, SRCCOPY);
        GlobalUnlock(g_hIdx);
    }

    oldObj = SelectObject(hdc, hBorder);
    oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, CANVAS_X - 1, CANVAS_Y - 1,
              CANVAS_X + CANVAS_W + 1, CANVAS_Y + CANVAS_H + 1);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldObj);

    /* Right panel */
    side.left = CANVAS_X + CANVAS_W + 14;
    side.top = CANVAS_Y;
    side.right = rc.right - 12;
    side.bottom = CANVAS_Y + CANVAS_H;
    FillRect(hdc, &side, hWhite);
    oldObj = SelectObject(hdc, hBorder);
    oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, side.left, side.top, side.right, side.bottom);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldObj);

    oldFont = g_hFontUI ? (HFONT)SelectObject(hdc, g_hFontUI) : NULL;
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(24, 30, 42));
    TextOut(hdc, side.left + 10, side.top + 10, "IMG92 STUDIO", 12);
    wsprintf(info, "Size: %dx%d 8bpp", IMG_W, IMG_H);
    TextOut(hdc, side.left + 10, side.top + 36, (LPSTR)info, lstrlen(info));
    TextOut(hdc, side.left + 10, side.top + 56, "Format: bottom-up", 17);
    wsprintf(info, "Dither: %s", (LPSTR)(g_use_dither ? "Floyd-Stb" : "Nearest"));
    TextOut(hdc, side.left + 10, side.top + 76, (LPSTR)info, lstrlen(info));
    wsprintf(info, "Key: %s", (LPSTR)(lstrlen(g_api_key) > 0 ? "SET" : "MISSING"));
    TextOut(hdc, side.left + 10, side.top + 102, (LPSTR)info, lstrlen(info));
    TextOut(hdc, side.left + 10, side.top + 130, "TLS 1.3:", 8);
    TextOut(hdc, side.left + 10, side.top + 148, "X25519+ChaCha20", 15);
    TextOut(hdc, side.left + 10, side.top + 174, "Output:", 7);
    TextOut(hdc, side.left + 10, side.top + 192, "C:\\TMP\\IMG92.BMP", 16);
    TextOut(hdc, side.left + 10, side.top + 220, "Palette:", 8);
    TextOut(hdc, side.left + 10, side.top + 238, "216 cube+16g+24", 15);

    /* Status bar */
    bar.left = 0;
    bar.top = rc.bottom - 26;
    bar.right = rc.right;
    bar.bottom = rc.bottom;
    FillRect(hdc, &bar, hWhite);
    oldObj = SelectObject(hdc, hBorder);
    MoveTo(hdc, 0, bar.top);
    LineTo(hdc, rc.right, bar.top);
    SelectObject(hdc, oldObj);
    TextOut(hdc, 10, bar.top + 5, (LPSTR)g_status, lstrlen(g_status));

    if (oldFont) SelectObject(hdc, oldFont);
    if (oldPal) SelectPalette(hdc, oldPal, FALSE);
    DeleteObject(hBorder);
    DeleteObject(hWhite);
    DeleteObject(hBg);
}

static void img_apply_font(HWND h) {
    if (h && g_hFontUI) SendMessage(h, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
}

static int img_test_b64(void) {
    static const char enc[] = "V2luMzEtSU1HOTI="; /* "Win31-IMG92" */
    unsigned char out[32];
    B64_STREAM bs;
    int i;
    memset(&bs, 0, sizeof(bs));
    bs.out = out;
    bs.cap = sizeof(out) - 1;
    for (i = 0; enc[i] != 0; i++) {
        b64_feed(&bs, (unsigned char)enc[i]);
    }
    out[bs.len] = 0;
    return (bs.len == 11 && strcmp((char *)out, "Win31-IMG92") == 0);
}

LRESULT FAR PASCAL WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    HWND h;
    char cmd[128];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");

        g_hPrompt = CreateWindow("EDIT", "Retro 1992 synthwave sunset over neon grid mountains",
                                 WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                 12, 10, 398, 24, hwnd, (HMENU)ID_PROMPT, g_hInst, NULL);
        img_apply_font(g_hPrompt);

        h = CreateWindow("BUTTON", "Generate AI", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                         416, 10, 90, 24, hwnd, (HMENU)ID_GEN_AI, g_hInst, NULL);
        img_apply_font(h);
        h = CreateWindow("BUTTON", "Set Key", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         512, 10, 72, 24, hwnd, (HMENU)ID_SETKEY, g_hInst, NULL);
        img_apply_font(h);
        h = CreateWindow("BUTTON", "Save BMP", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         590, 10, 78, 24, hwnd, (HMENU)ID_SAVE, g_hInst, NULL);
        img_apply_font(h);

        h = CreateWindow("BUTTON", "Synthwave", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         12, 42, 78, 24, hwnd, (HMENU)ID_SYNTH, g_hInst, NULL);
        img_apply_font(h);
        h = CreateWindow("BUTTON", "Mandelbrot", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         94, 42, 78, 24, hwnd, (HMENU)ID_MANDEL, g_hInst, NULL);
        img_apply_font(h);
        h = CreateWindow("BUTTON", "Plasma", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         176, 42, 64, 24, hwnd, (HMENU)ID_PLASMA, g_hInst, NULL);
        img_apply_font(h);
        g_hBtnDither = CreateWindow("BUTTON", "Dither: ON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    246, 42, 86, 24, hwnd, (HMENU)ID_DITHER, g_hInst, NULL);
        img_apply_font(g_hBtnDither);
        h = CreateWindow("BUTTON", "Open in PBRUSH", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         340, 42, 114, 24, hwnd, (HMENU)ID_PBRUSH, g_hInst, NULL);
        img_apply_font(h);
        h = CreateWindow("BUTTON", "Set Wallpaper", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         460, 42, 104, 24, hwnd, (HMENU)ID_WALLPAPER, g_hInst, NULL);
        img_apply_font(h);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_GEN_AI:
            img_generate_ai();
            return 0;
        case ID_SETKEY:
            open_key_dialog();
            return 0;
        case ID_SYNTH:
            img_gen_synthwave(1992UL);
            img_quantize_to_dib();
            lstrcpy(g_status, "Generated Synthwave Sunset (256x192 Floyd-Steinberg 256-color).");
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_MANDEL:
            img_gen_mandelbrot();
            img_quantize_to_dib();
            lstrcpy(g_status, "Generated Mandelbrot Fractal (256x192 Floyd-Steinberg 256-color).");
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_PLASMA:
            img_gen_plasma(1992UL);
            img_quantize_to_dib();
            lstrcpy(g_status, "Generated Aurora Plasma (256x192 Floyd-Steinberg 256-color).");
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_DITHER:
            g_use_dither = !g_use_dither;
            SetWindowText(g_hBtnDither, g_use_dither ? "Dither: ON" : "Dither: OFF");
            img_quantize_to_dib();
            lstrcpy(g_status, g_use_dither ? "Floyd-Steinberg error diffusion ENABLED." : "Nearest-color quantization (dither off).");
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_SAVE:
            if (img_save_bmp(IMG_BMP_PATH)) {
                wsprintf(g_status, "Saved %s (%lu B, bottom-up 256-color).", (LPSTR)IMG_BMP_PATH, g_last_bmp_bytes);
            } else {
                lstrcpy(g_status, "Failed to save C:\\TMP\\IMG92.BMP.");
            }
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_PBRUSH:
            img_save_bmp(IMG_BMP_PATH);
            wsprintf(cmd, "PBRUSH.EXE %s", (LPSTR)IMG_BMP_PATH);
            WinExec((LPSTR)cmd, SW_SHOWNORMAL);
            lstrcpy(g_status, "Launched PBRUSH.EXE with C:\\TMP\\IMG92.BMP.");
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_WALLPAPER:
            if (img_save_bmp(IMG_BMP_PATH)) {
                SystemParametersInfo(SPI_SETDESKWALLPAPER, 0, (LPSTR)IMG_BMP_PATH,
                                     SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE);
                lstrcpy(g_status, "Wallpaper set to C:\\TMP\\IMG92.BMP.");
            }
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        }
        return 0;

    case WM_QUERYNEWPALETTE:
        if (g_hPal) {
            hdc = GetDC(hwnd);
            SelectPalette(hdc, g_hPal, FALSE);
            RealizePalette(hdc);
            ReleaseDC(hwnd, hdc);
            InvalidateRect(hwnd, NULL, TRUE);
            return TRUE;
        }
        return FALSE;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        img_paint(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;

    case WM_DESTROY:
        if (g_hFontUI) DeleteObject(g_hFontUI);
        if (g_hPal) DeleteObject(g_hPal);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hwnd;
    int b64_ok;

    g_hInst = hInst;
    load_key_from_env();
    img_init_palette();

    g_hR = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, IMG_PLANE_SZ);
    g_hG = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, IMG_PLANE_SZ);
    g_hB = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, IMG_PLANE_SZ);
    g_hIdx = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, IMG_PLANE_SZ);
    g_hBin = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, IMG_B64_CAP);
    g_hWin = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 32768UL);
    g_hIdat = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 49152UL);
    g_hErr = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (unsigned long)((IMG_W + 2) * 3 * 2 * sizeof(short)));
    g_hIpng = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (unsigned long)sizeof(IMG_PNG));

    img_gen_synthwave(1992UL);
    img_quantize_to_dib();
    lstrcpy(g_status, "Ready. Offline Synthwave dithered (Floyd-Steinberg 256-color).");

    if (lpCmd && lstrcmpi(lpCmd, "SELFTEST") == 0) {
        b64_ok = img_test_b64();
        img_save_bmp(IMG_BMP_PATH);
        img_write_log((b64_ok && g_last_bmp_bytes > 50000UL) ? "SELFTEST_PASS" : "SELFTEST_FAIL", b64_ok);
        if (g_hIpng) GlobalFree(g_hIpng);
        if (g_hErr) GlobalFree(g_hErr);
        if (g_hIdat) GlobalFree(g_hIdat);
        if (g_hWin) GlobalFree(g_hWin);
        if (g_hBin) GlobalFree(g_hBin);
        if (g_hIdx) GlobalFree(g_hIdx);
        if (g_hB) GlobalFree(g_hB);
        if (g_hG) GlobalFree(g_hG);
        if (g_hR) GlobalFree(g_hR);
        return 0;
    }

    if (!hPrev) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_APPWORKSPACE + 1);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "IMG92WndClass";
        if (!RegisterClass(&wc)) return 0;
    }

    hwnd = CreateWindow("IMG92WndClass",
                        "IMG92 - AI Image Client & Floyd-Steinberg 256-Color BMP Studio",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 720, 520,
                        NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;
    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    if (g_hIpng) GlobalFree(g_hIpng);
    if (g_hErr) GlobalFree(g_hErr);
    if (g_hIdat) GlobalFree(g_hIdat);
    if (g_hWin) GlobalFree(g_hWin);
    if (g_hBin) GlobalFree(g_hBin);
    if (g_hIdx) GlobalFree(g_hIdx);
    if (g_hB) GlobalFree(g_hB);
    if (g_hG) GlobalFree(g_hG);
    if (g_hR) GlobalFree(g_hR);
    return (int)msg.wParam;
}
