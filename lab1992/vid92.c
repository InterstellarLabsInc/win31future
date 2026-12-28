#include <windows.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * VID92.EXE - Streaming FLI/FLC & Animated GIF (LZW) Palette-Cycling Player
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Built-in 256-color procedural Tunnel+Plasma & Vortex demo streams
 *   - Live 256-color palette cycling
 *   - Real Autodesk Animator .FLI / .FLC frame chunk decoder
 *   - Real GIF87a / GIF89a animated decoder with 12-bit LZW decompression
 *   - HTTP / HTTPS URL loader powered by net92 + tls92 (TLS 1.3)
 *   - Local file picker via COMMDLG + play/pause/step/FPS controls
 */

#define ID_URL       201
#define ID_LOAD_URL  202
#define ID_OPEN      203
#define ID_DEMO      204
#define ID_PLAY      205
#define ID_STEP      206
#define ID_FPS_DN    207
#define ID_FPS_UP    208
#define ID_CYCLE     209
#define ID_TIMER     1

#define VIEW_W       160
#define VIEW_H       100
#define MAX_STREAM   49152UL
#define MAX_FB_W     320
#define MAX_FB_H     240
#define MAX_FB_SZ    ((DWORD)MAX_FB_W * (DWORD)MAX_FB_H)
#define LZW_MAX_CODE 4096

#define SRC_DEMO_A   0
#define SRC_DEMO_B   1
#define SRC_GIF      2
#define SRC_FLI      3

typedef struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[256];
} BMI256;

typedef struct {
    char host[96];
    char path[160];
    unsigned int port;
    int use_tls;
} PARSED_URL;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hUrl;
static HWND      g_hBtnPlay;
static HWND      g_hBtnCycle;

static HGLOBAL   g_hStream = NULL;
static BYTE far *g_stream  = NULL;
static DWORD     g_streamLen = 0;

static HGLOBAL   g_hFb = NULL;
static BYTE far *g_fb  = NULL;

static HGLOBAL   g_hLut = NULL;
static BYTE far *g_lutAng  = NULL;
static BYTE far *g_lutDist = NULL;

/* LZW decoder tables in far memory to keep DGROUP tiny */
static HGLOBAL    g_hLzw = NULL;
static short far *g_lzwPrefix = NULL;
static BYTE  far *g_lzwSuffix = NULL;
static BYTE  far *g_lzwStack  = NULL;

static BMI256    g_bmi;
static RGBQUAD   g_basePal[256];

static int   g_srcMode   = SRC_DEMO_A;
static int   g_fbW       = VIEW_W;
static int   g_fbH       = VIEW_H;
static int   g_playing   = 1;
static int   g_palCycle  = 1;
static int   g_fps       = 15;
static int   g_tick      = 0;
static int   g_palShift  = 0;
static int   g_frameIdx  = 0;
static int   g_frameCnt  = 0;
static char  g_status[160];

/* GIF streaming decoder state */
static DWORD g_gifImgStart = 0;
static DWORD g_gifPos      = 0;
static int   g_gifW        = 0;
static int   g_gifH        = 0;
static RGBQUAD g_gifGct[256];
static int   g_gifGctSize  = 0;
static int   g_gifTrans    = -1;
static int   g_gifDelayMs  = 100;

/* FLI/FLC streaming decoder state */
static DWORD g_fliPos      = 0;
static int   g_fliW        = 0;
static int   g_fliH        = 0;
static int   g_fliFrames   = 0;
static int   g_fliSpeed    = 66;
static int   g_fliIsFlc    = 0;

/* Compact quarter-wave sine LUT (0..63 -> -127..127) */
static int sin256(int a)
{
    static const char q[17] = {
        0, 12, 25, 37, 49, 60, 71, 81, 90,
        98, 106, 112, 117, 121, 124, 126, 127
    };
    int idx;
    idx = ((a >> 2) & 63);
    if (idx <= 16) return (int)q[idx];
    if (idx <= 32) return (int)q[32 - idx];
    if (idx <= 48) return -(int)q[idx - 32];
    return -(int)q[64 - idx];
}

static int cos256(int a)
{
    return sin256(a + 64);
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

static int iatan2_256(int y, int x)
{
    int ax, ay, num, den, r;
    ax = (x < 0) ? -x : x;
    ay = (y < 0) ? -y : y;
    if (ax == 0 && ay == 0) return 0;
    if (ax >= ay) {
        num = ay * 32;
        den = ax;
        r = num / den;
    } else {
        num = ax * 32;
        den = ay;
        r = 64 - (num / den);
    }
    if (x < 0 && y >= 0) r = 128 - r;
    else if (x < 0 && y < 0) r = 128 + r;
    else if (x >= 0 && y < 0) r = 256 - r;
    return r & 255;
}

static void init_demo_palette(int variant)
{
    int i;
    int r, g, b;
    for (i = 0; i < 256; i++) {
        if (variant == 0) {
            /* Neon cyber plasma rainbow */
            r = 128 + sin256(i);
            g = 128 + sin256(i + 85);
            b = 128 + sin256(i + 170);
        } else {
            /* Molten copper / violet vortex */
            r = 128 + sin256(i);
            g = (i < 128) ? (i * 2) : ((255 - i) * 2);
            b = 128 + cos256(i + 40);
        }
        if (r < 0) r = 0; if (r > 255) r = 255;
        if (g < 0) g = 0; if (g > 255) g = 255;
        if (b < 0) b = 0; if (b > 255) b = 255;
        g_basePal[i].rgbRed      = (BYTE)r;
        g_basePal[i].rgbGreen    = (BYTE)g;
        g_basePal[i].rgbBlue     = (BYTE)b;
        g_basePal[i].rgbReserved = 0;
        g_bmi.bmiColors[i]       = g_basePal[i];
    }
}

static void apply_pal_cycle(void)
{
    int i, src;
    for (i = 0; i < 256; i++) {
        src = (i + g_palShift) & 255;
        g_bmi.bmiColors[i] = g_basePal[src];
    }
}

static void build_tunnel_lut(void)
{
    int x, y, dx, dy;
    unsigned int dist;
    DWORD idx;
    if (!g_lutAng || !g_lutDist) return;
    for (y = 0; y < VIEW_H; y++) {
        dy = y - (VIEW_H / 2);
        for (x = 0; x < VIEW_W; x++) {
            dx = x - (VIEW_W / 2);
            dist = isqrt_u((unsigned long)((long)dx * (long)dx + (long)dy * (long)dy));
            idx = (DWORD)y * (DWORD)VIEW_W + (DWORD)x;
            g_lutAng[idx] = (BYTE)iatan2_256(dy, dx);
            if (dist < 1) dist = 1;
            g_lutDist[idx] = (BYTE)((1600U / dist) & 255U);
        }
    }
}

static void set_bmi_size(int w, int h)
{
    g_fbW = w;
    g_fbH = h;
    g_bmi.bmiHeader.biSize          = sizeof(BITMAPINFOHEADER);
    g_bmi.bmiHeader.biWidth         = w;
    g_bmi.bmiHeader.biHeight        = h;
    g_bmi.bmiHeader.biPlanes        = 1;
    g_bmi.bmiHeader.biBitCount      = 8;
    g_bmi.bmiHeader.biCompression   = BI_RGB;
    g_bmi.bmiHeader.biSizeImage     = 0;
    g_bmi.bmiHeader.biXPelsPerMeter = 0;
    g_bmi.bmiHeader.biYPelsPerMeter = 0;
    g_bmi.bmiHeader.biClrUsed       = 256;
    g_bmi.bmiHeader.biClrImportant  = 256;
}

static void render_demo_frame(void)
{
    int x, y, t, a, d, p, val;
    DWORD rowOff, srcOff;
    if (!g_fb || !g_lutAng || !g_lutDist) return;
    t = g_tick;
    if (g_fbW != VIEW_W || g_fbH != VIEW_H) {
        set_bmi_size(VIEW_W, VIEW_H);
    }
    for (y = 0; y < VIEW_H; y++) {
        rowOff = (DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W;
        srcOff = (DWORD)y * (DWORD)VIEW_W;
        if (g_srcMode == SRC_DEMO_A) {
            /* Procedural rotating tunnel + plasma interference */
            for (x = 0; x < VIEW_W; x++) {
                a = (int)g_lutAng[srcOff + x] + t * 2;
                d = (int)g_lutDist[srcOff + x] + t * 4;
                p = sin256(x * 3 + t * 2) + sin256(y * 4 - t * 3);
                val = ((a ^ d) & 255) + (p >> 2);
                g_fb[rowOff + x] = (BYTE)(val & 255);
            }
        } else {
            /* Swirling polar vortex + concentric moire rings */
            for (x = 0; x < VIEW_W; x++) {
                a = (int)g_lutAng[srcOff + x];
                d = (int)g_lutDist[srcOff + x];
                p = sin256(a * 3 + d * 2 - t * 5) + cos256(d * 3 - t * 4);
                val = (p + 256) >> 1;
                g_fb[rowOff + x] = (BYTE)((val + t * 2) & 255);
            }
        }
    }
    g_frameIdx = (g_tick & 255);
}

static WORD read_le16(const BYTE far *p)
{
    return (WORD)((WORD)p[0] | ((WORD)p[1] << 8));
}

static DWORD read_le32(const BYTE far *p)
{
    return (DWORD)p[0] | ((DWORD)p[1] << 8) |
           ((DWORD)p[2] << 16) | ((DWORD)p[3] << 24);
}

static void put_fb_pixel(int x, int y, BYTE col)
{
    if (x < 0 || y < 0 || x >= g_fbW || y >= g_fbH) return;
    g_fb[(DWORD)(g_fbH - 1 - y) * (DWORD)g_fbW + (DWORD)x] = col;
}

static void clear_fb(BYTE col)
{
    DWORD n, i;
    n = (DWORD)g_fbW * (DWORD)g_fbH;
    if (n > MAX_FB_SZ) n = MAX_FB_SZ;
    for (i = 0; i < n; i++) g_fb[i] = col;
}

/* ---- GIF87a / GIF89a LZW Decoder ---- */

static int gif_load_header(void)
{
    BYTE packed;
    int gctFlag, gctBits, i;
    DWORD p;

    if (!g_stream || g_streamLen < 13) return 0;
    if (g_stream[0] != 'G' || g_stream[1] != 'I' || g_stream[2] != 'F') return 0;
    g_gifW = (int)read_le16(g_stream + 6);
    g_gifH = (int)read_le16(g_stream + 8);
    if (g_gifW <= 0 || g_gifH <= 0) return 0;
    if (g_gifW > MAX_FB_W) g_gifW = MAX_FB_W;
    if (g_gifH > MAX_FB_H) g_gifH = MAX_FB_H;

    packed = g_stream[10];
    gctFlag = (packed & 0x80) ? 1 : 0;
    gctBits = (packed & 0x07) + 1;
    g_gifGctSize = gctFlag ? (1 << gctBits) : 0;
    p = 13;
    memset(g_gifGct, 0, sizeof(g_gifGct));
    if (gctFlag) {
        if (p + (DWORD)g_gifGctSize * 3UL > g_streamLen) return 0;
        for (i = 0; i < g_gifGctSize; i++) {
            g_gifGct[i].rgbRed      = g_stream[p++];
            g_gifGct[i].rgbGreen    = g_stream[p++];
            g_gifGct[i].rgbBlue     = g_stream[p++];
            g_gifGct[i].rgbReserved = 0;
        }
    }
    for (i = 0; i < 256; i++) {
        g_basePal[i] = g_gifGct[i];
        g_bmi.bmiColors[i] = g_gifGct[i];
    }
    g_gifImgStart = p;
    g_gifPos = p;
    g_gifTrans = -1;
    g_gifDelayMs = 100;
    g_frameIdx = 0;
    g_frameCnt = 0;
    set_bmi_size(g_gifW, g_gifH);
    clear_fb(g_stream[11]);
    return 1;
}

static int gif_decode_image_lzw(int left, int top, int iw, int ih, int interlaced)
{
    BYTE minCodeSize;
    int clearCode, eoiCode, codeSize, nextCode, maxCode;
    int oldCode, code, inCode, firstChar, stackTop;
    DWORD bitBuf;
    int bitCnt;
    BYTE subLen;
    int subIdx;
    int px, py, pass, passStart[4], passStep[4];
    int realY;
    BYTE col;

    if (!g_lzwPrefix || !g_lzwSuffix || !g_lzwStack) return 0;
    if (g_gifPos >= g_streamLen) return 0;
    minCodeSize = g_stream[g_gifPos++];
    if (minCodeSize < 2 || minCodeSize > 11) return 0;

    clearCode = 1 << minCodeSize;
    eoiCode   = clearCode + 1;
    codeSize  = minCodeSize + 1;
    nextCode  = eoiCode + 1;
    maxCode   = 1 << codeSize;
    oldCode   = -1;
    firstChar = 0;
    bitBuf    = 0UL;
    bitCnt    = 0;
    subLen    = 0;
    subIdx    = 0;

    passStart[0] = 0; passStep[0] = 8;
    passStart[1] = 4; passStep[1] = 8;
    passStart[2] = 2; passStep[2] = 4;
    passStart[3] = 1; passStep[3] = 2;
    pass = 0;
    px = 0;
    py = 0;

    for (;;) {
        while (bitCnt < codeSize) {
            if (subIdx >= (int)subLen) {
                if (g_gifPos >= g_streamLen) goto done_lzw;
                subLen = g_stream[g_gifPos++];
                subIdx = 0;
                if (subLen == 0) goto done_lzw;
            }
            if (g_gifPos >= g_streamLen) goto done_lzw;
            bitBuf |= ((DWORD)g_stream[g_gifPos++] << bitCnt);
            bitCnt += 8;
        }
        code = (int)(bitBuf & ((1UL << codeSize) - 1UL));
        bitBuf >>= codeSize;
        bitCnt -= codeSize;

        if (code == clearCode) {
            codeSize = minCodeSize + 1;
            nextCode = eoiCode + 1;
            maxCode  = 1 << codeSize;
            oldCode  = -1;
            continue;
        }
        if (code == eoiCode) break;

        inCode = code;
        stackTop = 0;
        if (oldCode == -1) {
            if (code >= LZW_MAX_CODE) break;
            g_lzwStack[stackTop++] = (BYTE)code;
            oldCode = code;
            firstChar = code;
        } else {
            if (code >= nextCode) {
                g_lzwStack[stackTop++] = (BYTE)firstChar;
                code = oldCode;
            }
            while (code >= clearCode && stackTop < LZW_MAX_CODE - 1) {
                if (code >= LZW_MAX_CODE) break;
                g_lzwStack[stackTop++] = g_lzwSuffix[code];
                code = (int)g_lzwPrefix[code];
            }
            if (code < 0) code = 0;
            firstChar = code & 255;
            g_lzwStack[stackTop++] = (BYTE)firstChar;

            if (nextCode < LZW_MAX_CODE) {
                g_lzwPrefix[nextCode] = (short)oldCode;
                g_lzwSuffix[nextCode] = (BYTE)firstChar;
                nextCode++;
                if (nextCode >= maxCode && codeSize < 12) {
                    codeSize++;
                    maxCode = 1 << codeSize;
                }
            }
            oldCode = inCode;
        }

        while (stackTop > 0) {
            col = g_lzwStack[--stackTop];
            if (py < ih) {
                realY = top + py;
                if (col != (BYTE)g_gifTrans || g_gifTrans < 0) {
                    put_fb_pixel(left + px, realY, col);
                }
            }
            px++;
            if (px >= iw) {
                px = 0;
                if (interlaced) {
                    py += passStep[pass];
                    while (py >= ih && pass < 3) {
                        pass++;
                        py = passStart[pass];
                    }
                } else {
                    py++;
                }
            }
        }
    }

done_lzw:
    /* Skip remaining sub-blocks up to 0 terminator */
    if (subLen != 0) {
        while (g_gifPos < g_streamLen) {
            subLen = g_stream[g_gifPos++];
            if (subLen == 0) break;
            g_gifPos += subLen;
        }
    }
    return 1;
}

static int gif_step_frame(void)
{
    BYTE tag, ext, blen, packed;
    int left, top, iw, ih, lctFlag, lctSize, i, interlaced;
    int looped = 0;

    for (;;) {
        if (g_gifPos >= g_streamLen) {
            if (looped) return 0;
            looped = 1;
            g_gifPos = g_gifImgStart;
            g_frameIdx = 0;
            continue;
        }
        tag = g_stream[g_gifPos++];
        if (tag == 0x3B) { /* Trailer: loop back */
            if (looped) return 0;
            looped = 1;
            g_gifPos = g_gifImgStart;
            g_frameIdx = 0;
            continue;
        }
        if (tag == 0x21) { /* Extension */
            if (g_gifPos >= g_streamLen) return 0;
            ext = g_stream[g_gifPos++];
            if (ext == 0xF9 && g_gifPos + 5 <= g_streamLen) {
                blen = g_stream[g_gifPos++];
                if (blen >= 4) {
                    packed = g_stream[g_gifPos];
                    g_gifDelayMs = (int)read_le16(g_stream + g_gifPos + 1) * 10;
                    if (g_gifDelayMs < 20) g_gifDelayMs = 80;
                    g_gifTrans = (packed & 0x01) ? (int)g_stream[g_gifPos + 3] : -1;
                }
                g_gifPos += blen;
            }
            while (g_gifPos < g_streamLen) {
                blen = g_stream[g_gifPos++];
                if (blen == 0) break;
                g_gifPos += blen;
            }
            continue;
        }
        if (tag == 0x2C) { /* Image descriptor */
            if (g_gifPos + 9 > g_streamLen) return 0;
            left = (int)read_le16(g_stream + g_gifPos);
            top  = (int)read_le16(g_stream + g_gifPos + 2);
            iw   = (int)read_le16(g_stream + g_gifPos + 4);
            ih   = (int)read_le16(g_stream + g_gifPos + 6);
            packed = g_stream[g_gifPos + 8];
            g_gifPos += 9;
            lctFlag = (packed & 0x80) ? 1 : 0;
            interlaced = (packed & 0x40) ? 1 : 0;
            if (lctFlag) {
                lctSize = 1 << ((packed & 0x07) + 1);
                if (g_gifPos + (DWORD)lctSize * 3UL > g_streamLen) return 0;
                for (i = 0; i < lctSize; i++) {
                    g_basePal[i].rgbRed      = g_stream[g_gifPos++];
                    g_basePal[i].rgbGreen    = g_stream[g_gifPos++];
                    g_basePal[i].rgbBlue     = g_stream[g_gifPos++];
                    g_basePal[i].rgbReserved = 0;
                    g_bmi.bmiColors[i]       = g_basePal[i];
                }
            }
            gif_decode_image_lzw(left, top, iw, ih, interlaced);
            g_frameIdx++;
            if (g_frameIdx > g_frameCnt) g_frameCnt = g_frameIdx;
            return 1;
        }
        return 0;
    }
}

/* ---- Autodesk Animator .FLI / .FLC Decoder ---- */

static int fli_load_header(void)
{
    WORD magic;
    if (!g_stream || g_streamLen < 128) return 0;
    magic = read_le16(g_stream + 4);
    if (magic != 0xAF11 && magic != 0xAF12) return 0;
    g_fliIsFlc  = (magic == 0xAF12) ? 1 : 0;
    g_fliFrames = (int)read_le16(g_stream + 6);
    g_fliW      = (int)read_le16(g_stream + 8);
    g_fliH      = (int)read_le16(g_stream + 10);
    if (g_fliW <= 0 || g_fliH <= 0) return 0;
    if (g_fliW > MAX_FB_W) g_fliW = MAX_FB_W;
    if (g_fliH > MAX_FB_H) g_fliH = MAX_FB_H;
    g_fliSpeed = (int)(g_fliIsFlc ? read_le32(g_stream + 16) : read_le16(g_stream + 16) * 14);
    if (g_fliSpeed < 20) g_fliSpeed = 66;
    g_fliPos = 128;
    g_frameIdx = 0;
    g_frameCnt = g_fliFrames;
    set_bmi_size(g_fliW, g_fliH);
    clear_fb(0);
    return 1;
}

static void fli_decode_color(const BYTE far *p, DWORD sz, int shift2)
{
    WORD packets, i, idx, count;
    DWORD pos;
    int j;
    BYTE r, g, b;
    pos = 0;
    idx = 0;
    if (sz < 2) return;
    packets = read_le16(p);
    pos += 2;
    for (i = 0; i < packets && pos + 2 <= sz; i++) {
        idx += p[pos++];
        count = p[pos++];
        if (count == 0) count = 256;
        for (j = 0; j < (int)count && pos + 3 <= sz; j++) {
            r = p[pos++];
            g = p[pos++];
            b = p[pos++];
            if (shift2) {
                r = (BYTE)((r << 2) | (r >> 4));
                g = (BYTE)((g << 2) | (g >> 4));
                b = (BYTE)((b << 2) | (b >> 4));
            }
            if (idx < 256) {
                g_basePal[idx].rgbRed      = r;
                g_basePal[idx].rgbGreen    = g;
                g_basePal[idx].rgbBlue     = b;
                g_basePal[idx].rgbReserved = 0;
                g_bmi.bmiColors[idx]       = g_basePal[idx];
            }
            idx++;
        }
    }
}

static void fli_decode_brun(const BYTE far *p, DWORD sz)
{
    int y, x, pkts, i, cnt, k;
    signed char sc;
    BYTE col;
    DWORD pos;
    pos = 0;
    for (y = 0; y < g_fliH && pos < sz; y++) {
        pkts = (int)p[pos++];
        x = 0;
        for (i = 0; i < pkts && pos < sz; i++) {
            sc = (signed char)p[pos++];
            if (sc >= 0) {
                cnt = (int)sc;
                if (pos >= sz) break;
                col = p[pos++];
                for (k = 0; k < cnt; k++) put_fb_pixel(x++, y, col);
            } else {
                cnt = -(int)sc;
                for (k = 0; k < cnt && pos < sz; k++) put_fb_pixel(x++, y, p[pos++]);
            }
        }
    }
}

static void fli_decode_lc(const BYTE far *p, DWORD sz)
{
    int firstY, lines, y, x, pkts, i, cnt, k;
    signed char sc;
    BYTE col;
    DWORD pos;
    if (sz < 4) return;
    firstY = (int)read_le16(p);
    lines  = (int)read_le16(p + 2);
    pos = 4;
    for (y = firstY; y < firstY + lines && pos < sz; y++) {
        pkts = (int)p[pos++];
        x = 0;
        for (i = 0; i < pkts && pos + 2 <= sz; i++) {
            x += (int)p[pos++];
            sc = (signed char)p[pos++];
            if (sc >= 0) {
                cnt = (int)sc;
                for (k = 0; k < cnt && pos < sz; k++) put_fb_pixel(x++, y, p[pos++]);
            } else {
                cnt = -(int)sc;
                if (pos >= sz) break;
                col = p[pos++];
                for (k = 0; k < cnt; k++) put_fb_pixel(x++, y, col);
            }
        }
    }
}

static int fli_step_frame(void)
{
    DWORD fSize, off, cSize;
    WORD fType, chunks, ci, cType;
    int y, x;

    if (g_fliPos + 16 > g_streamLen) {
        g_fliPos = 128;
        g_frameIdx = 0;
    }
    fSize = read_le32(g_stream + g_fliPos);
    fType = read_le16(g_stream + g_fliPos + 4);
    chunks = read_le16(g_stream + g_fliPos + 6);
    if (fSize < 16 || g_fliPos + fSize > g_streamLen) return 0;
    if (fType == 0xF1FA) {
        off = g_fliPos + 16;
        for (ci = 0; ci < chunks && off + 6 <= g_fliPos + fSize; ci++) {
            cSize = read_le32(g_stream + off);
            cType = read_le16(g_stream + off + 4);
            if (cSize < 6 || off + cSize > g_fliPos + fSize) break;
            if (cType == 11) fli_decode_color(g_stream + off + 6, cSize - 6, 1);
            else if (cType == 4) fli_decode_color(g_stream + off + 6, cSize - 6, 0);
            else if (cType == 15) fli_decode_brun(g_stream + off + 6, cSize - 6);
            else if (cType == 12) fli_decode_lc(g_stream + off + 6, cSize - 6);
            else if (cType == 13) clear_fb(0);
            else if (cType == 16) {
                for (y = 0; y < g_fliH; y++) {
                    for (x = 0; x < g_fliW; x++) {
                        DWORD s = off + 6 + (DWORD)y * (DWORD)g_fliW + (DWORD)x;
                        if (s < off + cSize) put_fb_pixel(x, y, g_stream[s]);
                    }
                }
            }
            off += cSize;
        }
    }
    g_fliPos += fSize;
    g_frameIdx++;
    if (g_frameIdx >= g_fliFrames && g_fliFrames > 0) {
        g_fliPos = 128;
        g_frameIdx = 0;
    }
    return 1;
}

/* ---- URL & TLS 1.3 Loader ---- */

static int parse_url(const char *url, PARSED_URL *out)
{
    const char *p;
    int i;
    memset(out, 0, sizeof(*out));
    out->port = 80;
    out->use_tls = 0;
    p = url;
    if (strnicmp(p, "https://", 8) == 0) {
        out->use_tls = 1;
        out->port = 443;
        p += 8;
    } else if (strnicmp(p, "http://", 7) == 0) {
        p += 7;
    }
    i = 0;
    while (*p && *p != '/' && *p != ':' && i < 94) {
        out->host[i++] = *p++;
    }
    out->host[i] = '\0';
    if (i == 0) return 0;
    if (*p == ':') {
        p++;
        out->port = (unsigned int)atoi(p);
        while (*p && *p != '/') p++;
        if (out->port == 0) out->port = out->use_tls ? 443 : 80;
    }
    i = 0;
    if (*p == '/') {
        while (*p && i < 158) out->path[i++] = *p++;
        out->path[i] = '\0';
    } else {
        lstrcpy(out->path, "/");
    }
    return 1;
}

static int vid_tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int vid_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void activate_loaded_stream(const char *label)
{
    if (gif_load_header()) {
        g_srcMode = SRC_GIF;
        g_palCycle = 0;
        SetWindowText(g_hBtnCycle, "Pal:OFF");
        gif_step_frame();
        wsprintf(g_status, "GIF %dx%d (%lu B) - %s", g_gifW, g_gifH, g_streamLen, (LPSTR)label);
    } else if (fli_load_header()) {
        g_srcMode = SRC_FLI;
        g_palCycle = 0;
        SetWindowText(g_hBtnCycle, "Pal:OFF");
        fli_step_frame();
        wsprintf(g_status, "%s %dx%d %df - %s",
                 (LPSTR)(g_fliIsFlc ? "FLC" : "FLI"),
                 g_fliW, g_fliH, g_fliFrames, (LPSTR)label);
    } else {
        wsprintf(g_status, "Unknown format (%lu B). Need GIF87a/89a or FLI/FLC.", g_streamLen);
    }
}

static void load_url_stream(void)
{
    char url[256];
    char req[384];
    static BYTE rxBuf[512];
    static BYTE hdrBuf[1024];
    int hdrLen, hdrDone, n, i, copyLen;
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    PARSED_URL pu;
    HCURSOR hOld;

    GetWindowText(g_hUrl, url, sizeof(url));
    if (!parse_url(url, &pu)) {
        lstrcpy(g_status, "Invalid URL. Use http:// or https://host/file.gif");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    hOld = SetCursor(LoadCursor(NULL, IDC_WAIT));
    wsprintf(g_status, "Resolving %s ...", (LPSTR)pu.host);
    UpdateWindow(g_hWnd);

    if (net92_init() != NET92_OK) {
        SetCursor(hOld);
        wsprintf(g_status, "NET92 init err: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_dns(pu.host, ip) != NET92_OK) {
        SetCursor(hOld);
        wsprintf(g_status, "DNS fail: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_tcp_connect(&tcp, ip, pu.port, 8000U) != NET92_OK) {
        SetCursor(hOld);
        wsprintf(g_status, "TCP connect fail: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    tls = NULL;
    if (pu.use_tls) {
        if (tls92_connect(&tls, vid_tls_send_cb, vid_tls_recv_cb, &tcp, pu.host) != TLS92_OK) {
            net92_tcp_close(&tcp);
            SetCursor(hOld);
            wsprintf(g_status, "TLS1.3 fail: %s", (LPSTR)tls92_global_err());
            InvalidateRect(g_hWnd, NULL, FALSE);
            return;
        }
    }

    wsprintf(req, "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n",
             (LPSTR)pu.path, (LPSTR)pu.host);
    if (tls) tls92_send(tls, (const unsigned char *)req, (unsigned int)lstrlen(req));
    else net92_tcp_send(&tcp, (const unsigned char *)req, (unsigned int)lstrlen(req));

    g_streamLen = 0;
    hdrLen = 0;
    hdrDone = 0;
    while (g_streamLen < MAX_STREAM) {
        if (tls) n = tls92_recv(tls, rxBuf, sizeof(rxBuf), 5000U);
        else n = net92_tcp_recv(&tcp, rxBuf, sizeof(rxBuf), 5000U);
        if (n <= 0) break;
        if (!hdrDone) {
            for (i = 0; i < n; i++) {
                if (hdrLen < (int)sizeof(hdrBuf)) hdrBuf[hdrLen++] = rxBuf[i];
                if (hdrLen >= 4 &&
                    hdrBuf[hdrLen - 4] == '\r' && hdrBuf[hdrLen - 3] == '\n' &&
                    hdrBuf[hdrLen - 2] == '\r' && hdrBuf[hdrLen - 1] == '\n') {
                    hdrDone = 1;
                    copyLen = n - (i + 1);
                    if (copyLen > 0 && g_stream) {
                        if ((DWORD)copyLen > MAX_STREAM) copyLen = (int)MAX_STREAM;
                        _fmemcpy(g_stream, rxBuf + i + 1, (size_t)copyLen);
                        g_streamLen = (DWORD)copyLen;
                    }
                    break;
                }
            }
        } else {
            copyLen = n;
            if (g_streamLen + (DWORD)copyLen > MAX_STREAM)
                copyLen = (int)(MAX_STREAM - g_streamLen);
            if (copyLen > 0 && g_stream) {
                _fmemcpy(g_stream + g_streamLen, rxBuf, (size_t)copyLen);
                g_streamLen += (DWORD)copyLen;
            }
        }
    }

    if (tls) tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(hOld);

    if (g_streamLen == 0) {
        lstrcpy(g_status, "No body received from server.");
    } else {
        activate_loaded_stream(pu.host);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void open_local_stream(void)
{
    OPENFILENAME ofn;
    char file[260];
    HFILE hf;
    UINT got;

    memset(&ofn, 0, sizeof(ofn));
    file[0] = '\0';
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = g_hWnd;
    ofn.lpstrFilter = "Animations (*.GIF;*.FLI;*.FLC)\0*.GIF;*.FLI;*.FLC\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile   = file;
    ofn.nMaxFile    = sizeof(file);
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileName(&ofn)) return;

    hf = _lopen(file, OF_READ);
    if (hf == HFILE_ERROR) {
        lstrcpy(g_status, "Failed to open file.");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    g_streamLen = 0;
    while (g_streamLen < MAX_STREAM) {
        UINT chunk = 4096;
        if (g_streamLen + chunk > MAX_STREAM) chunk = (UINT)(MAX_STREAM - g_streamLen);
        got = _lread(hf, g_stream + g_streamLen, chunk);
        if (got == 0 || got == HFILE_ERROR) break;
        g_streamLen += (DWORD)got;
    }
    _lclose(hf);
    activate_loaded_stream(file);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void restart_timer(void)
{
    int ms;
    KillTimer(g_hWnd, ID_TIMER);
    if (g_fps < 1) g_fps = 1;
    if (g_fps > 30) g_fps = 30;
    ms = 1000 / g_fps;
    if (ms < 30) ms = 30;
    SetTimer(g_hWnd, ID_TIMER, (UINT)ms, NULL);
}

static void step_playback(void)
{
    if (g_srcMode == SRC_DEMO_A || g_srcMode == SRC_DEMO_B) {
        g_tick++;
        render_demo_frame();
    } else if (g_srcMode == SRC_GIF) {
        gif_step_frame();
    } else if (g_srcMode == SRC_FLI) {
        fli_step_frame();
    }
    if (g_palCycle) {
        g_palShift = (g_palShift + 3) & 255;
        apply_pal_cycle();
    }
}

static void paint_window(HDC hdc, const RECT *rc)
{
    int vx, vy, vw, vh, statusY;
    HBRUSH hBg, hBar;
    RECT r;
    char info[160];

    hBg = CreateSolidBrush(RGB(14, 18, 28));
    FillRect(hdc, rc, hBg);
    DeleteObject(hBg);

    hBar = CreateSolidBrush(RGB(26, 32, 48));
    r.left = 0; r.top = 0; r.right = rc->right; r.bottom = 62;
    FillRect(hdc, &r, hBar);
    DeleteObject(hBar);

    vx = 12;
    vy = 70;
    vw = rc->right - 24;
    vh = rc->bottom - vy - 32;
    if (vw < 64) vw = 64;
    if (vh < 64) vh = 64;

    if (g_fb) {
        StretchDIBits(hdc, vx, vy, vw, vh,
                      0, 0, g_fbW, g_fbH,
                      g_fb, (BITMAPINFO FAR *)&g_bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    }

    statusY = rc->bottom - 24;
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(140, 235, 255));
    wsprintf(info, "FPS:%d  Frame:%d  %s  |  %s",
             g_fps, g_frameIdx,
             (LPSTR)(g_playing ? "PLAY" : "PAUSE"),
             (LPSTR)g_status);
    TextOut(hdc, 12, statusY, info, lstrlen(info));
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hStream = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, MAX_STREAM);
        g_hFb     = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, MAX_FB_SZ);
        g_hLut    = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)VIEW_W * (DWORD)VIEW_H * 2UL);
        g_hLzw    = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                (DWORD)LZW_MAX_CODE * (sizeof(short) + 2));

        if (g_hStream) g_stream = (BYTE far *)GlobalLock(g_hStream);
        if (g_hFb)     g_fb     = (BYTE far *)GlobalLock(g_hFb);
        if (g_hLut) {
            BYTE far *p = (BYTE far *)GlobalLock(g_hLut);
            g_lutAng  = p;
            g_lutDist = p + (DWORD)VIEW_W * (DWORD)VIEW_H;
        }
        if (g_hLzw) {
            BYTE far *p = (BYTE far *)GlobalLock(g_hLzw);
            g_lzwPrefix = (short far *)p;
            g_lzwSuffix = p + (DWORD)LZW_MAX_CODE * sizeof(short);
            g_lzwStack  = g_lzwSuffix + LZW_MAX_CODE;
        }

        g_hUrl = CreateWindow("EDIT", "https://example.com/anim.gif",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                              8, 6, 360, 22, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Load URL", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     374, 5, 76, 24, hWnd, (HMENU)ID_LOAD_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Open File", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     456, 5, 78, 24, hWnd, (HMENU)ID_OPEN, g_hInst, NULL);
        CreateWindow("BUTTON", "Demo A/B", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     540, 5, 76, 24, hWnd, (HMENU)ID_DEMO, g_hInst, NULL);

        g_hBtnPlay = CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  8, 34, 68, 22, hWnd, (HMENU)ID_PLAY, g_hInst, NULL);
        CreateWindow("BUTTON", "Step", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     82, 34, 54, 22, hWnd, (HMENU)ID_STEP, g_hInst, NULL);
        CreateWindow("BUTTON", "FPS-", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     142, 34, 52, 22, hWnd, (HMENU)ID_FPS_DN, g_hInst, NULL);
        CreateWindow("BUTTON", "FPS+", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     200, 34, 52, 22, hWnd, (HMENU)ID_FPS_UP, g_hInst, NULL);
        g_hBtnCycle = CreateWindow("BUTTON", "Pal:ON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   258, 34, 68, 22, hWnd, (HMENU)ID_CYCLE, g_hInst, NULL);

        set_bmi_size(VIEW_W, VIEW_H);
        init_demo_palette(0);
        build_tunnel_lut();
        render_demo_frame();
        lstrcpy(g_status, "Built-in Tunnel+Plasma 256c Demo | Ready for GIF/FLI/HTTPS");
        restart_timer();
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_LOAD_URL:
            load_url_stream();
            break;
        case ID_OPEN:
            open_local_stream();
            break;
        case ID_DEMO:
            if (g_srcMode == SRC_DEMO_A) {
                g_srcMode = SRC_DEMO_B;
                init_demo_palette(1);
                lstrcpy(g_status, "Demo B: Molten Vortex Moire (256-color palette cycling)");
            } else {
                g_srcMode = SRC_DEMO_A;
                init_demo_palette(0);
                lstrcpy(g_status, "Demo A: Rotating Tunnel + Plasma (256-color palette cycling)");
            }
            set_bmi_size(VIEW_W, VIEW_H);
            g_palCycle = 1;
            SetWindowText(g_hBtnCycle, "Pal:ON");
            render_demo_frame();
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_PLAY:
            g_playing = !g_playing;
            SetWindowText(g_hBtnPlay, g_playing ? "Pause" : "Play");
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_STEP:
            g_playing = 0;
            SetWindowText(g_hBtnPlay, "Play");
            step_playback();
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_FPS_DN:
            g_fps -= 3;
            if (g_fps < 1) g_fps = 1;
            restart_timer();
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_FPS_UP:
            g_fps += 3;
            if (g_fps > 30) g_fps = 30;
            restart_timer();
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_CYCLE:
            g_palCycle = !g_palCycle;
            SetWindowText(g_hBtnCycle, g_palCycle ? "Pal:ON" : "Pal:OFF");
            if (!g_palCycle) { g_palShift = 0; apply_pal_cycle(); }
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_SPACE) {
            SendMessage(hWnd, WM_COMMAND, ID_PLAY, 0L);
        } else if (wParam == 'C') {
            SendMessage(hWnd, WM_COMMAND, ID_CYCLE, 0L);
        } else if (wParam == 'D') {
            SendMessage(hWnd, WM_COMMAND, ID_DEMO, 0L);
        } else if (wParam == VK_LEFT) {
            SendMessage(hWnd, WM_COMMAND, ID_FPS_DN, 0L);
        } else if (wParam == VK_RIGHT) {
            SendMessage(hWnd, WM_COMMAND, ID_FPS_UP, 0L);
        }
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER && g_playing) {
            step_playback();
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
        if (g_hStream) { GlobalUnlock(g_hStream); GlobalFree(g_hStream); }
        if (g_hFb)     { GlobalUnlock(g_hFb);     GlobalFree(g_hFb); }
        if (g_hLut)    { GlobalUnlock(g_hLut);    GlobalFree(g_hLut); }
        if (g_hLzw)    { GlobalUnlock(g_hLzw);    GlobalFree(g_hLzw); }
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
        wc.lpszClassName = "VID92Class";
        if (!RegisterClass(&wc)) return FALSE;
    }

    hWnd = CreateWindow("VID92Class", "VID92 - FLI / Animated GIF (LZW) Player",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 640, 440,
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
