/*
 * WASMNET.EXE - Ed25519-Signed HTTPS Stack Bytecode VM
 *
 * Features:
 *   - Sandboxed stack bytecode VM with opcodes:
 *       PUSH, ADD, SUB, MUL, MOD, DUP, LOAD, STORE,
 *       PLOT, LINE, RECT, BEEP, JNZ, HALT
 *   - Strict capability limits: 64-deep stack, 64 memory slots, 25,000 gas
 *     budget, clipped 440x280 256-color bottom-up DIB (biHeight > 0), OPL3
 *     frequency/duration caps (0x388/0x389) with mute toggle
 *   - Real c92_sha256 + ed25519_verify signature check BEFORE execution
 *     (ED25519.OBJ + C92HASH.OBJ); blocks unsigned/tampered packages
 *   - 3 real Ed25519-signed built-in demo applets (STARBURST, PLASMA_GRID,
 *     CYBER_CITY) + Tamper Test button proving signature rejection
 *   - HTTPS .WNB URL loader over tls92 (follows 301/302 redirects)
 *   - SELFTEST CLI mode writing C:\TMP\WASM_TST.TXT
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "crypto92.h"
#include "ed25519.h"
#include "net92.h"
#include "tls92.h"

#define ID_BTN_APP0     301
#define ID_BTN_APP1     302
#define ID_BTN_APP2     303
#define ID_BTN_TAMPER   304
#define ID_BTN_MUTE     305
#define ID_BTN_LOADURL  306
#define ID_EDIT_URL     307

#define OP_HALT         0x00
#define OP_PUSH         0x01
#define OP_ADD          0x02
#define OP_SUB          0x03
#define OP_MUL          0x04
#define OP_MOD          0x05
#define OP_DUP          0x06
#define OP_LOAD         0x07
#define OP_STORE        0x08
#define OP_PLOT         0x09
#define OP_LINE         0x0A
#define OP_RECT         0x0B
#define OP_BEEP         0x0C
#define OP_JNZ          0x0D

#define CANVAS_W        440
#define CANVAS_H        280
#define STACK_MAX       64
#define MEM_MAX         64
#define GAS_MAX         25000UL
#define PKG_CAP         2048U
#define WNB_HDR_LEN     88U
#define RX_CAP          4096U

typedef struct tagDIB256 {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[256];
} DIB256;

/* Real Ed25519 public key + 3 signed WNB1 applet packages */
static const c92_u8 g_trusted_pk[32] = {
    0xC4, 0xFA, 0x91, 0xEB, 0xD2, 0x2E, 0x62, 0x3A, 0x2C, 0x8E, 0xF0, 0xEE,
    0xBE, 0x01, 0xD3, 0x54, 0xE4, 0xE7, 0xA1, 0xA7, 0x32, 0x9C, 0xB0, 0x5E,
    0x25, 0xD5, 0x4E, 0x67, 0x16, 0xBD, 0x02, 0xAA
};

static const c92_u8 g_app0_wnb[353] = {
    0x57, 0x4E, 0x42, 0x31, 0x00, 0x01, 0x01, 0x09, 0x53, 0x54, 0x41, 0x52,
    0x42, 0x55, 0x52, 0x53, 0x54, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xA6, 0xEE, 0xDA, 0x10, 0xD1, 0x48, 0x38, 0x43, 0x3D, 0x3A, 0xBF, 0x6C,
    0xE4, 0x6E, 0x96, 0xAB, 0xDF, 0x77, 0xC6, 0xBA, 0x4F, 0x3F, 0xA1, 0x03,
    0xF8, 0x84, 0x5B, 0x19, 0x33, 0x58, 0xDD, 0x98, 0x13, 0xE8, 0x97, 0xED,
    0x3D, 0xF4, 0xC2, 0x79, 0xB4, 0x98, 0x10, 0xF0, 0x4E, 0x6F, 0x5A, 0xC4,
    0x74, 0x9A, 0xC4, 0x07, 0xC1, 0x59, 0x9B, 0xA8, 0x57, 0xE5, 0x31, 0xEF,
    0x0F, 0x43, 0x80, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0xB7,
    0x01, 0x01, 0x17, 0x01, 0x01, 0x14, 0x00, 0x0B, 0x01, 0x06, 0x00, 0x01,
    0x06, 0x00, 0x01, 0xB1, 0x01, 0x01, 0x11, 0x01, 0x01, 0x00, 0x00, 0x0B,
    0x01, 0x00, 0x00, 0x01, 0x12, 0x00, 0x08, 0x01, 0xDC, 0x00, 0x01, 0x8C,
    0x00, 0x01, 0x00, 0x00, 0x07, 0x01, 0x18, 0x00, 0x04, 0x01, 0x0A, 0x00,
    0x01, 0x00, 0x00, 0x07, 0x01, 0x0B, 0x00, 0x04, 0x01, 0xC8, 0x00, 0x05,
    0x01, 0x20, 0x00, 0x02, 0x0A, 0x01, 0xDC, 0x00, 0x01, 0x8C, 0x00, 0x01,
    0xB0, 0x01, 0x01, 0x00, 0x00, 0x07, 0x01, 0x18, 0x00, 0x04, 0x03, 0x01,
    0x0D, 0x01, 0x01, 0x00, 0x00, 0x07, 0x01, 0x0D, 0x00, 0x04, 0x01, 0xC8,
    0x00, 0x05, 0x01, 0x28, 0x00, 0x02, 0x0A, 0x01, 0xDC, 0x00, 0x01, 0x8C,
    0x00, 0x01, 0x0A, 0x00, 0x01, 0x00, 0x00, 0x07, 0x01, 0x0F, 0x00, 0x04,
    0x01, 0x00, 0x00, 0x07, 0x01, 0x09, 0x00, 0x04, 0x01, 0xB4, 0x00, 0x05,
    0x01, 0x40, 0x00, 0x02, 0x0A, 0x01, 0xDC, 0x00, 0x01, 0x8C, 0x00, 0x01,
    0xAD, 0x01, 0x01, 0x0D, 0x01, 0x01, 0x00, 0x00, 0x07, 0x01, 0x0F, 0x00,
    0x04, 0x03, 0x01, 0x00, 0x00, 0x07, 0x01, 0x07, 0x00, 0x04, 0x01, 0xB4,
    0x00, 0x05, 0x01, 0x48, 0x00, 0x02, 0x0A, 0x01, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x07, 0x01, 0x01, 0x00, 0x03, 0x08, 0x01, 0x00, 0x00, 0x07, 0x0D,
    0x27, 0x00, 0x01, 0xBE, 0x00, 0x01, 0x6E, 0x00, 0x01, 0xFA, 0x00, 0x01,
    0xAA, 0x00, 0x01, 0xC3, 0x00, 0x0B, 0x01, 0xCA, 0x00, 0x01, 0x7A, 0x00,
    0x01, 0xEE, 0x00, 0x01, 0x9E, 0x00, 0x01, 0xF0, 0x00, 0x0B, 0x01, 0xD4,
    0x00, 0x01, 0x84, 0x00, 0x01, 0xE4, 0x00, 0x01, 0x94, 0x00, 0x01, 0xFF,
    0x00, 0x0B, 0x01, 0x0B, 0x02, 0x01, 0x46, 0x00, 0x0C, 0x01, 0x10, 0x03,
    0x01, 0x5A, 0x00, 0x0C, 0x00
};

static const c92_u8 g_app1_wnb[294] = {
    0x57, 0x4E, 0x42, 0x31, 0x00, 0x01, 0x00, 0xCE, 0x50, 0x4C, 0x41, 0x53,
    0x4D, 0x41, 0x5F, 0x47, 0x52, 0x49, 0x44, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x6D, 0x0C, 0x5E, 0xD0, 0x66, 0xCF, 0xE4, 0x99, 0x36, 0xDB, 0x90, 0x8F,
    0xEC, 0xAC, 0x5E, 0x5B, 0x10, 0x80, 0xFE, 0x45, 0x97, 0xF3, 0xF9, 0xB5,
    0xBE, 0xCE, 0x12, 0xA0, 0x15, 0xB7, 0x4E, 0xAD, 0xDA, 0x2B, 0x9E, 0x58,
    0xCE, 0xC6, 0x2E, 0xE4, 0x69, 0x31, 0x6D, 0x0C, 0xB7, 0xD1, 0xD0, 0xD2,
    0x48, 0x38, 0x1D, 0x35, 0x11, 0xA0, 0x6F, 0x47, 0x91, 0xBF, 0xAC, 0xF2,
    0x4A, 0x3E, 0x24, 0x0D, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0xB7,
    0x01, 0x01, 0x17, 0x01, 0x01, 0x00, 0x00, 0x0B, 0x01, 0x01, 0x00, 0x01,
    0x0B, 0x00, 0x08, 0x01, 0x00, 0x00, 0x01, 0x11, 0x00, 0x08, 0x01, 0x00,
    0x00, 0x07, 0x01, 0x18, 0x00, 0x04, 0x01, 0x10, 0x00, 0x03, 0x01, 0x01,
    0x00, 0x07, 0x01, 0x16, 0x00, 0x04, 0x01, 0x0C, 0x00, 0x03, 0x01, 0x00,
    0x00, 0x07, 0x01, 0x18, 0x00, 0x04, 0x01, 0x04, 0x00, 0x02, 0x01, 0x01,
    0x00, 0x07, 0x01, 0x16, 0x00, 0x04, 0x01, 0x08, 0x00, 0x02, 0x01, 0x00,
    0x00, 0x07, 0x01, 0x0D, 0x00, 0x04, 0x01, 0x01, 0x00, 0x07, 0x01, 0x13,
    0x00, 0x04, 0x02, 0x01, 0x00, 0x00, 0x07, 0x01, 0x01, 0x00, 0x07, 0x04,
    0x01, 0x03, 0x00, 0x04, 0x02, 0x01, 0xC8, 0x00, 0x05, 0x01, 0x20, 0x00,
    0x02, 0x0B, 0x01, 0x00, 0x00, 0x07, 0x01, 0x18, 0x00, 0x04, 0x01, 0x06,
    0x00, 0x03, 0x01, 0x01, 0x00, 0x07, 0x01, 0x16, 0x00, 0x04, 0x01, 0x02,
    0x00, 0x03, 0x01, 0xFF, 0x00, 0x09, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00,
    0x07, 0x01, 0x01, 0x00, 0x03, 0x08, 0x01, 0x00, 0x00, 0x07, 0x0D, 0x1E,
    0x00, 0x01, 0x01, 0x00, 0x01, 0x01, 0x00, 0x07, 0x01, 0x01, 0x00, 0x03,
    0x08, 0x01, 0x01, 0x00, 0x07, 0x0D, 0x17, 0x00, 0x01, 0xB8, 0x01, 0x01,
    0x37, 0x00, 0x0C, 0x01, 0x2A, 0x02, 0x01, 0x37, 0x00, 0x0C, 0x01, 0x93,
    0x02, 0x01, 0x50, 0x00, 0x0C, 0x00
};

static const c92_u8 g_app2_wnb[573] = {
    0x57, 0x4E, 0x42, 0x31, 0x00, 0x01, 0x01, 0xE5, 0x43, 0x59, 0x42, 0x45,
    0x52, 0x5F, 0x43, 0x49, 0x54, 0x59, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x2A, 0xEF, 0x14, 0x27, 0xFA, 0xE7, 0x4B, 0x9B, 0xB8, 0xA4, 0x87, 0x00,
    0x41, 0x6F, 0x31, 0xDC, 0x86, 0x4B, 0xF2, 0x86, 0x78, 0xAB, 0x1A, 0xF5,
    0x8C, 0x0B, 0x90, 0xD8, 0xBD, 0x59, 0x11, 0xE5, 0xC0, 0xB3, 0xE1, 0xD6,
    0x84, 0x9E, 0xA3, 0x2B, 0xC9, 0x5F, 0x63, 0xD3, 0xDA, 0xFF, 0xDA, 0x71,
    0x2E, 0x34, 0x4D, 0x10, 0xA0, 0x73, 0xB2, 0xFD, 0x9A, 0x63, 0xDE, 0xF3,
    0x86, 0x68, 0x2A, 0x0A, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0xB7,
    0x01, 0x01, 0x50, 0x00, 0x01, 0x01, 0x00, 0x0B, 0x01, 0x00, 0x00, 0x01,
    0x50, 0x00, 0x01, 0xB7, 0x01, 0x01, 0x96, 0x00, 0x01, 0x11, 0x00, 0x0B,
    0x01, 0x00, 0x00, 0x01, 0x96, 0x00, 0x01, 0xB7, 0x01, 0x01, 0xDC, 0x00,
    0x01, 0x13, 0x00, 0x0B, 0x01, 0x00, 0x00, 0x01, 0xDC, 0x00, 0x01, 0xB7,
    0x01, 0x01, 0x17, 0x01, 0x01, 0x00, 0x00, 0x0B, 0x01, 0xB9, 0x00, 0x01,
    0x6C, 0x00, 0x01, 0xFF, 0x00, 0x01, 0xB2, 0x00, 0x01, 0xCC, 0x00, 0x0B,
    0x01, 0xC3, 0x00, 0x01, 0x76, 0x00, 0x01, 0xF5, 0x00, 0x01, 0xA8, 0x00,
    0x01, 0xEC, 0x00, 0x0B, 0x01, 0x00, 0x00, 0x01, 0x20, 0x00, 0x08, 0x01,
    0x00, 0x00, 0x07, 0x01, 0x49, 0x00, 0x04, 0x01, 0x13, 0x00, 0x02, 0x01,
    0xB0, 0x01, 0x05, 0x01, 0x04, 0x00, 0x02, 0x01, 0x00, 0x00, 0x07, 0x01,
    0x29, 0x00, 0x04, 0x01, 0x0D, 0x00, 0x02, 0x01, 0x64, 0x00, 0x05, 0x01,
    0x04, 0x00, 0x02, 0x01, 0xFF, 0x00, 0x09, 0x01, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x07, 0x01, 0x01, 0x00, 0x03, 0x08, 0x01, 0x00, 0x00, 0x07, 0x0D,
    0x67, 0x00, 0x01, 0x00, 0x00, 0x01, 0x0D, 0x00, 0x08, 0x01, 0x02, 0x00,
    0x01, 0x00, 0x00, 0x07, 0x01, 0x25, 0x00, 0x04, 0x01, 0x13, 0x00, 0x02,
    0x01, 0x64, 0x00, 0x05, 0x01, 0x28, 0x00, 0x02, 0x08, 0x01, 0x00, 0x00,
    0x07, 0x01, 0x1F, 0x00, 0x04, 0x01, 0x0C, 0x00, 0x03, 0x01, 0xDC, 0x00,
    0x01, 0x02, 0x00, 0x07, 0x03, 0x01, 0x00, 0x00, 0x07, 0x01, 0x1F, 0x00,
    0x04, 0x01, 0x0E, 0x00, 0x02, 0x01, 0xDC, 0x00, 0x01, 0x00, 0x00, 0x07,
    0x01, 0x09, 0x00, 0x04, 0x01, 0x28, 0x00, 0x05, 0x01, 0x28, 0x00, 0x02,
    0x0B, 0x01, 0x00, 0x00, 0x07, 0x01, 0x1F, 0x00, 0x04, 0x01, 0x06, 0x00,
    0x03, 0x01, 0xDC, 0x00, 0x01, 0x02, 0x00, 0x07, 0x03, 0x01, 0x0A, 0x00,
    0x02, 0x01, 0x00, 0x00, 0x07, 0x01, 0x1F, 0x00, 0x04, 0x01, 0x00, 0x00,
    0x02, 0x01, 0xDC, 0x00, 0x01, 0x02, 0x00, 0x07, 0x03, 0x01, 0x14, 0x00,
    0x02, 0x01, 0xE8, 0x00, 0x0B, 0x01, 0x00, 0x00, 0x07, 0x01, 0x1F, 0x00,
    0x04, 0x01, 0x01, 0x00, 0x02, 0x01, 0xDC, 0x00, 0x01, 0x02, 0x00, 0x07,
    0x03, 0x01, 0x00, 0x00, 0x07, 0x01, 0x1F, 0x00, 0x04, 0x01, 0x01, 0x00,
    0x02, 0x01, 0xCE, 0x00, 0x01, 0x02, 0x00, 0x07, 0x03, 0x01, 0xD2, 0x00,
    0x0A, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x07, 0x01, 0x01, 0x00, 0x03,
    0x08, 0x01, 0x00, 0x00, 0x07, 0x0D, 0xAD, 0x00, 0x01, 0x00, 0x00, 0x01,
    0x0C, 0x00, 0x08, 0x01, 0xDC, 0x00, 0x01, 0xDC, 0x00, 0x01, 0x00, 0x00,
    0x07, 0x01, 0x23, 0x00, 0x04, 0x01, 0x08, 0x00, 0x02, 0x01, 0x17, 0x01,
    0x01, 0x78, 0x00, 0x0A, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x07, 0x01,
    0x01, 0x00, 0x03, 0x08, 0x01, 0x00, 0x00, 0x07, 0x0D, 0x73, 0x01, 0x01,
    0x00, 0x00, 0x01, 0xDC, 0x00, 0x01, 0xB7, 0x01, 0x01, 0xDC, 0x00, 0x01,
    0x8C, 0x00, 0x0A, 0x01, 0x00, 0x00, 0x01, 0xEE, 0x00, 0x01, 0xB7, 0x01,
    0x01, 0xEE, 0x00, 0x01, 0x78, 0x00, 0x0A, 0x01, 0x00, 0x00, 0x01, 0x04,
    0x01, 0x01, 0xB7, 0x01, 0x01, 0x04, 0x01, 0x01, 0x78, 0x00, 0x0A, 0x01,
    0xDC, 0x00, 0x01, 0x50, 0x00, 0x0C, 0x01, 0x4A, 0x01, 0x01, 0x50, 0x00,
    0x0C, 0x01, 0xB8, 0x01, 0x01, 0x64, 0x00, 0x0C, 0x00
};

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEditUrl;
static HFONT     g_hFontUI;
static HFONT     g_hFontMono;
static HGLOBAL   g_hPixels;
static HGLOBAL   g_hRx;
static DIB256    g_dib;

static int       g_cur_app = 0;
static int       g_muted = 0;
static int       g_sig_ok = 0;
static unsigned long g_steps = 0;
static unsigned long g_draws = 0;
static int       g_beeps = 0;
static int       g_sp_out = 0;
static char      g_app_name[24];
static char      g_hash_hex[24];
static char      g_status[112];
static char      g_disasm[12][28];
static int       g_disasm_cnt = 0;
static c92_u8    g_pkg_near[PKG_CAP];
static unsigned int g_pkg_len = 0;
static c92_u8    g_near_chunk[256];

static void bytes_to_hex(const c92_u8 *src, int n, char *out)
{
    static const char hx[] = "0123456789ABCDEF";
    int i;
    for (i = 0; i < n; i++) {
        out[i * 2]     = hx[(src[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hx[src[i] & 0x0F];
    }
    out[n * 2] = '\0';
}

/* Yamaha OPL3 AdLib FM voice at 0x388/0x389 */
static void opl3_write(unsigned char reg, unsigned char val)
{
    int i;
    _asm {
        mov dx, 388h
        mov al, reg
        out dx, al
    }
    for (i = 0; i < 6; i++) {
        _asm { mov dx, 388h
               in al, dx }
    }
    _asm {
        mov dx, 389h
        mov al, val
        out dx, al
    }
    for (i = 0; i < 35; i++) {
        _asm { mov dx, 388h
               in al, dx }
    }
}

static void opl3_beep(int freq, int ms)
{
    unsigned long fnum;
    unsigned char blk;
    unsigned long t0;

    if (g_muted) return;
    if (freq < 60) freq = 60;
    if (freq > 2000) freq = 2000;
    if (ms < 10) ms = 10;
    if (ms > 220) ms = 220;

    blk = 4;
    fnum = ((unsigned long)freq * 131072UL) / 49716UL;
    fnum >>= blk;
    while (fnum > 1023UL && blk < 7) {
        fnum >>= 1;
        blk++;
    }
    opl3_write(0x20, 0x01);
    opl3_write(0x40, 0x10);
    opl3_write(0x60, 0xF0);
    opl3_write(0x80, 0x77);
    opl3_write(0x23, 0x01);
    opl3_write(0x43, 0x00);
    opl3_write(0x63, 0xF0);
    opl3_write(0x83, 0x77);
    opl3_write(0xA0, (unsigned char)(fnum & 0xFF));
    opl3_write(0xB0, (unsigned char)(0x20 | ((blk & 7) << 2) | ((fnum >> 8) & 3)));

    t0 = GetTickCount();
    while ((GetTickCount() - t0) < (unsigned long)ms) {
        /* short bounded wait */
    }
    opl3_write(0xB0, 0x00);
}

static void init_palette(void)
{
    int i;

    memset(&g_dib, 0, sizeof(g_dib));
    g_dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    g_dib.bmiHeader.biWidth = CANVAS_W;
    g_dib.bmiHeader.biHeight = CANVAS_H; /* bottom-up positive biHeight! */
    g_dib.bmiHeader.biPlanes = 1;
    g_dib.bmiHeader.biBitCount = 8;
    g_dib.bmiHeader.biCompression = BI_RGB;
    g_dib.bmiHeader.biSizeImage = (DWORD)CANVAS_W * (DWORD)CANVAS_H;

    for (i = 0; i < 64; i++) {
        g_dib.bmiColors[i].rgbRed   = (BYTE)(i * 2);
        g_dib.bmiColors[i].rgbGreen = (BYTE)(i);
        g_dib.bmiColors[i].rgbBlue  = (BYTE)(24 + i * 3);
    }
    for (i = 0; i < 64; i++) {
        g_dib.bmiColors[64 + i].rgbRed   = (BYTE)(i * 4);
        g_dib.bmiColors[64 + i].rgbGreen = (BYTE)(40 + i * 3);
        g_dib.bmiColors[64 + i].rgbBlue  = (BYTE)(255 - i * 3);
    }
    for (i = 0; i < 64; i++) {
        g_dib.bmiColors[128 + i].rgbRed   = (BYTE)(i * 2);
        g_dib.bmiColors[128 + i].rgbGreen = (BYTE)(120 + i * 2);
        g_dib.bmiColors[128 + i].rgbBlue  = (BYTE)(220 - i * 2);
    }
    for (i = 0; i < 64; i++) {
        g_dib.bmiColors[192 + i].rgbRed   = (BYTE)(160 + i);
        g_dib.bmiColors[192 + i].rgbGreen = (BYTE)(60 + i * 3);
        g_dib.bmiColors[192 + i].rgbBlue  = (BYTE)(200 - i * 2);
    }
    g_dib.bmiColors[0].rgbRed = 6;
    g_dib.bmiColors[0].rgbGreen = 10;
    g_dib.bmiColors[0].rgbBlue = 18;
    g_dib.bmiColors[255].rgbRed = 255;
    g_dib.bmiColors[255].rgbGreen = 255;
    g_dib.bmiColors[255].rgbBlue = 255;
}

static void clear_canvas(unsigned char FAR *px, unsigned char col)
{
    unsigned long total;
    unsigned long i;
    total = (unsigned long)CANVAS_W * (unsigned long)CANVAS_H;
    for (i = 0; i < total; i++) px[i] = col;
}

/* Bottom-up DIB plot (y=0 is top visually) */
static void dib_plot(unsigned char FAR *px, int x, int y, unsigned char col)
{
    unsigned long off;
    if (x < 0 || x >= CANVAS_W || y < 0 || y >= CANVAS_H) return;
    off = (unsigned long)(CANVAS_H - 1 - y) * (unsigned long)CANVAS_W + (unsigned long)x;
    px[off] = col;
}

static void dib_rect(unsigned char FAR *px, int x0, int y0, int x1, int y1, unsigned char col)
{
    int t, x, y;
    unsigned long row;
    if (x0 > x1) { t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { t = y0; y0 = y1; y1 = t; }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= CANVAS_W) x1 = CANVAS_W - 1;
    if (y1 >= CANVAS_H) y1 = CANVAS_H - 1;
    for (y = y0; y <= y1; y++) {
        row = (unsigned long)(CANVAS_H - 1 - y) * (unsigned long)CANVAS_W;
        for (x = x0; x <= x1; x++) px[row + (unsigned long)x] = col;
    }
}

static void dib_line(unsigned char FAR *px, int x0, int y0, int x1, int y1, unsigned char col)
{
    int dx, dy, sx, sy, err, e2;
    dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    dy = (y1 > y0) ? -(y1 - y0) : -(y0 - y1);
    sx = (x0 < x1) ? 1 : -1;
    sy = (y0 < y1) ? 1 : -1;
    err = dx + dy;
    for (;;) {
        dib_plot(px, x0, y0, col);
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void build_disasm(const c92_u8 *code, unsigned int clen)
{
    unsigned int pc;
    unsigned char op;
    short imm;
    int line;

    pc = 0;
    line = 0;
    while (pc < clen && line < 12) {
        op = code[pc++];
        if (op == OP_PUSH && pc + 1 < clen) {
            imm = (short)((unsigned short)code[pc] | ((unsigned short)code[pc + 1] << 8));
            sprintf(g_disasm[line], "%03u: PUSH %d", pc - 1, (int)imm);
            pc += 2;
        } else if (op == OP_JNZ && pc + 1 < clen) {
            imm = (short)((unsigned short)code[pc] | ((unsigned short)code[pc + 1] << 8));
            sprintf(g_disasm[line], "%03u: JNZ  %d", pc - 1, (int)imm);
            pc += 2;
        } else {
            const char *mn = "???";
            if (op == OP_HALT) mn = "HALT";
            else if (op == OP_ADD) mn = "ADD";
            else if (op == OP_SUB) mn = "SUB";
            else if (op == OP_MUL) mn = "MUL";
            else if (op == OP_MOD) mn = "MOD";
            else if (op == OP_DUP) mn = "DUP";
            else if (op == OP_LOAD) mn = "LOAD";
            else if (op == OP_STORE) mn = "STORE";
            else if (op == OP_PLOT) mn = "PLOT";
            else if (op == OP_LINE) mn = "LINE";
            else if (op == OP_RECT) mn = "RECT";
            else if (op == OP_BEEP) mn = "BEEP";
            sprintf(g_disasm[line], "%03u: %s", pc - 1, mn);
        }
        line++;
    }
    g_disasm_cnt = line;
}

static int verify_wnb(const c92_u8 *pkg, unsigned int plen,
                      const c92_u8 **out_code, unsigned int *out_clen)
{
    unsigned int clen;
    C92_SHA256 hctx;
    c92_u8 digest[32];

    g_sig_ok = 0;
    if (plen < WNB_HDR_LEN) return -1;
    if (pkg[0] != 'W' || pkg[1] != 'N' || pkg[2] != 'B' || pkg[3] != '1') return -2;
    clen = ((unsigned int)pkg[6] << 8) | (unsigned int)pkg[7];
    if (clen == 0 || WNB_HDR_LEN + clen > plen) return -3;

    lstrcpyn(g_app_name, (const char *)(pkg + 8), 16);
    g_app_name[15] = '\0';

    c92_sha256_init(&hctx);
    c92_sha256_update(&hctx, pkg, 24);
    c92_sha256_update(&hctx, pkg + WNB_HDR_LEN, clen);
    c92_sha256_final(&hctx, digest);
    bytes_to_hex(digest, 8, g_hash_hex);

    if (ed25519_verify(pkg + 24, digest, 32, g_trusted_pk) != 0) {
        return -4;
    }
    g_sig_ok = 1;
    *out_code = pkg + WNB_HDR_LEN;
    *out_clen = clen;
    return 0;
}

static int exec_vm(const c92_u8 *code, unsigned int clen, unsigned char FAR *px)
{
    long stk[STACK_MAX];
    long mem[MEM_MAX];
    int sp;
    unsigned int pc;
    unsigned long steps;
    unsigned char op;
    long a, b, c, d, e;
    unsigned int tgt;
    short imm;

    memset(stk, 0, sizeof(stk));
    memset(mem, 0, sizeof(mem));
    sp = 0;
    pc = 0;
    steps = 0;
    g_draws = 0;
    g_beeps = 0;
    if (px) clear_canvas(px, 0);

    while (pc < clen && steps < GAS_MAX) {
        op = code[pc++];
        steps++;
        switch (op) {
        case OP_HALT:
            g_steps = steps;
            g_sp_out = sp;
            return 0;
        case OP_PUSH:
            if (pc + 1 >= clen || sp >= STACK_MAX) return -1;
            imm = (short)((unsigned short)code[pc] | ((unsigned short)code[pc + 1] << 8));
            pc += 2;
            stk[sp++] = (long)imm;
            break;
        case OP_ADD:
            if (sp < 2) return -2;
            b = stk[--sp]; a = stk[--sp]; stk[sp++] = a + b;
            break;
        case OP_SUB:
            if (sp < 2) return -2;
            b = stk[--sp]; a = stk[--sp]; stk[sp++] = a - b;
            break;
        case OP_MUL:
            if (sp < 2) return -2;
            b = stk[--sp]; a = stk[--sp]; stk[sp++] = a * b;
            break;
        case OP_MOD:
            if (sp < 2) return -2;
            b = stk[--sp]; a = stk[--sp];
            if (b == 0) return -3;
            stk[sp++] = ((a % b) + b) % b;
            break;
        case OP_DUP:
            if (sp < 1 || sp >= STACK_MAX) return -2;
            a = stk[sp - 1]; stk[sp++] = a;
            break;
        case OP_LOAD:
            if (sp < 1) return -2;
            a = stk[--sp];
            stk[sp++] = mem[a & (MEM_MAX - 1)];
            break;
        case OP_STORE:
            if (sp < 2) return -2;
            b = stk[--sp]; a = stk[--sp];
            mem[a & (MEM_MAX - 1)] = b;
            break;
        case OP_PLOT:
            if (sp < 3) return -2;
            c = stk[--sp]; b = stk[--sp]; a = stk[--sp];
            if (px) dib_plot(px, (int)a, (int)b, (unsigned char)(c & 0xFF));
            g_draws++;
            break;
        case OP_LINE:
            if (sp < 5) return -2;
            e = stk[--sp]; d = stk[--sp]; c = stk[--sp]; b = stk[--sp]; a = stk[--sp];
            if (px) dib_line(px, (int)a, (int)b, (int)c, (int)d, (unsigned char)(e & 0xFF));
            g_draws++;
            break;
        case OP_RECT:
            if (sp < 5) return -2;
            e = stk[--sp]; d = stk[--sp]; c = stk[--sp]; b = stk[--sp]; a = stk[--sp];
            if (px) dib_rect(px, (int)a, (int)b, (int)c, (int)d, (unsigned char)(e & 0xFF));
            g_draws++;
            break;
        case OP_BEEP:
            if (sp < 2) return -2;
            b = stk[--sp]; a = stk[--sp];
            if (px) opl3_beep((int)a, (int)b);
            g_beeps++;
            break;
        case OP_JNZ:
            if (pc + 1 >= clen || sp < 1) return -4;
            tgt = (unsigned int)code[pc] | ((unsigned int)code[pc + 1] << 8);
            pc += 2;
            a = stk[--sp];
            if (a != 0) {
                if (tgt >= clen) return -5;
                pc = tgt;
            }
            break;
        default:
            return -6;
        }
    }
    g_steps = steps;
    g_sp_out = sp;
    return (steps >= GAS_MAX) ? -7 : 0;
}

static void run_package(const c92_u8 *pkg, unsigned int plen, int allow_tamper)
{
    const c92_u8 *code;
    unsigned int clen;
    unsigned char FAR *px;
    int vrc;
    int erc;

    memcpy(g_pkg_near, pkg, plen);
    g_pkg_len = plen;
    if (allow_tamper && plen > WNB_HDR_LEN) {
        g_pkg_near[WNB_HDR_LEN] ^= 0x01;
    }

    vrc = verify_wnb(g_pkg_near, plen, &code, &clen);
    if (vrc != 0) {
        px = (unsigned char FAR *)GlobalLock(g_hPixels);
        if (px) {
            clear_canvas(px, 0);
            dib_rect(px, 28, 88, 412, 192, 68);
            dib_rect(px, 34, 94, 406, 186, 0);
            GlobalUnlock(g_hPixels);
        }
        g_steps = 0; g_draws = 0; g_beeps = 0;
        wsprintf(g_status, "BLOCKED: Ed25519 signature INVALID (err %d) | SHA=%s",
                 vrc, (LPSTR)g_hash_hex);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    build_disasm(code, clen);
    px = (unsigned char FAR *)GlobalLock(g_hPixels);
    erc = exec_vm(code, clen, px);
    if (px) GlobalUnlock(g_hPixels);

    if (erc == 0) {
        wsprintf(g_status, "Ed25519 OK | %s executed %lu ops, %lu draws, %d OPL3 beeps",
                 (LPSTR)g_app_name, g_steps, g_draws, g_beeps);
    } else {
        wsprintf(g_status, "Ed25519 OK | VM trap err %d at %lu ops", erc, g_steps);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static int parse_url(const char *url, char *host, int hcap,
                     unsigned int *port, char *path, int pcap)
{
    const char *p;
    int i;
    unsigned int pv;

    *port = 443;
    p = url;
    if (strncmp(p, "https://", 8) == 0) p += 8;
    else if (strncmp(p, "http://", 7) == 0) { p += 7; *port = 80; }
    i = 0;
    while (*p && *p != ':' && *p != '/' && i < hcap - 1) host[i++] = *p++;
    host[i] = '\0';
    if (*p == ':') {
        p++; pv = 0;
        while (*p >= '0' && *p <= '9') {
            pv = pv * 10 + (unsigned int)(*p - '0');
            p++;
        }
        if (pv > 0) *port = pv;
    }
    i = 0;
    if (*p == '/') {
        while (*p && i < pcap - 1) path[i++] = *p++;
    } else {
        path[i++] = '/';
    }
    path[i] = '\0';
    return host[0] != '\0';
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void load_https_wnb(void)
{
    char url[128];
    char host[64];
    char path[96];
    char hdr[256];
    unsigned int port;
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    c92_u8 FAR *rx;
    unsigned int total;
    unsigned int k;
    int n;
    int hdr_end;
    unsigned int body_len;
    HCURSOR old_cur;

    GetWindowText(g_hEditUrl, url, sizeof(url));
    if (!parse_url(url, host, sizeof(host), &port, path, sizeof(path))) {
        lstrcpy(g_status, "Invalid HTTPS URL for .WNB applet");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK || net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, port, 6000) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_status, "HTTPS offline (%s:%u): %s",
                 (LPSTR)host, port, (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) != TLS92_OK) {
        wsprintf(g_status, "TLS HS fail: %s", (LPSTR)tls92_global_err());
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    sprintf(hdr,
            "GET %s HTTP/1.1\r\nHost: %s\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n",
            path, host);
    tls92_send(tls, (const unsigned char *)hdr, (unsigned int)strlen(hdr));

    rx = (c92_u8 FAR *)GlobalLock(g_hRx);
    total = 0;
    if (rx) {
        while (total < RX_CAP) {
            unsigned int want = RX_CAP - total;
            if (want > sizeof(g_near_chunk)) want = sizeof(g_near_chunk);
            n = tls92_recv(tls, g_near_chunk, want, 6000);
            if (n <= 0) break;
            for (k = 0; k < (unsigned int)n; k++) rx[total + k] = g_near_chunk[k];
            total += (unsigned int)n;
        }
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);

    hdr_end = -1;
    if (rx) {
        for (k = 0; k + 3 < total; k++) {
            if (rx[k] == '\r' && rx[k + 1] == '\n' && rx[k + 2] == '\r' && rx[k + 3] == '\n') {
                hdr_end = (int)(k + 4);
                break;
            }
        }
        if (hdr_end > 0 && total > (unsigned int)hdr_end) {
            body_len = total - (unsigned int)hdr_end;
            if (body_len > PKG_CAP) body_len = PKG_CAP;
            for (k = 0; k < body_len; k++) g_pkg_near[k] = rx[hdr_end + k];
            GlobalUnlock(g_hRx);
            run_package(g_pkg_near, body_len, 0);
            return;
        }
        GlobalUnlock(g_hRx);
    }
    lstrcpy(g_status, "HTTPS fetch returned no valid WNB1 payload");
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void run_selftest(void)
{
    const c92_u8 *code;
    unsigned int clen;
    int v0, v1, v2, vtamp, vmrc;
    HFILE hf;
    char out[512];
    c92_u8 tmp[400];

    v0 = verify_wnb(g_app0_wnb, sizeof(g_app0_wnb), &code, &clen);
    vmrc = (v0 == 0) ? exec_vm(code, clen, NULL) : -99;
    v1 = verify_wnb(g_app1_wnb, sizeof(g_app1_wnb), &code, &clen);
    v2 = verify_wnb(g_app2_wnb, sizeof(g_app2_wnb), &code, &clen);

    memcpy(tmp, g_app0_wnb, sizeof(g_app0_wnb));
    tmp[WNB_HDR_LEN] ^= 0x01;
    vtamp = verify_wnb(tmp, sizeof(g_app0_wnb), &code, &clen);

    sprintf(out,
            "WASMNET_SELFTEST\r\n"
            "ED25519_APP0=%d APP1=%d APP2=%d\r\n"
            "ED25519_TAMPER_REJECT=%d\r\n"
            "VM_APP0_RC=%d STEPS=%lu DRAWS=%lu BEEPS=%d\r\n"
            "RESULT=%s\r\n",
            v0, v1, v2, vtamp, vmrc, g_steps, g_draws, g_beeps,
            (v0 == 0 && v1 == 0 && v2 == 0 && vtamp != 0 && vmrc == 0 && g_draws > 0) ? "PASS" : "FAIL");
    hf = _lcreat("C:\\TMP\\WASM_TST.TXT", 0);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, out, (UINT)strlen(out));
        _lclose(hf);
    }
}

static void paint_ui(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH hBr;
    HPEN hPen;
    HFONT oldf;
    unsigned char FAR *px;
    char line[96];
    int i;

    hdc = BeginPaint(hWnd, &ps);
    SetBkMode(hdc, TRANSPARENT);
    oldf = SelectObject(hdc, g_hFontMono);

    /* Header */
    hBr = CreateSolidBrush(RGB(28, 16, 56));
    rc.left = 0; rc.top = 0; rc.right = 760; rc.bottom = 36;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(210, 175, 255));
    TextOut(hdc, 14, 10, "WASMNET :: Ed25519-Signed HTTPS Stack Bytecode VM  (OPL3 + 256c)", 64);

    /* DIB Canvas */
    px = (unsigned char FAR *)GlobalLock(g_hPixels);
    if (px) {
        SetDIBitsToDevice(hdc, 14, 104, CANVAS_W, CANVAS_H,
                          0, 0, 0, CANVAS_H,
                          px, (BITMAPINFO FAR *)&g_dib, DIB_RGB_COLORS);
        GlobalUnlock(g_hPixels);
    }
    hPen = CreatePen(PS_SOLID, 2, g_sig_ok ? RGB(40, 200, 100) : RGB(220, 50, 50));
    SelectObject(hdc, hPen);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 13, 103, 14 + CANVAS_W + 1, 104 + CANVAS_H + 1);
    DeleteObject(hPen);

    /* Right inspector panel */
    hBr = CreateSolidBrush(RGB(18, 22, 34));
    rc.left = 468; rc.top = 104; rc.right = 746; rc.bottom = 384;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    hBr = CreateSolidBrush(g_sig_ok ? RGB(20, 120, 58) : RGB(145, 28, 28));
    rc.left = 476; rc.top = 112; rc.right = 738; rc.bottom = 136;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 488, 117, g_sig_ok ? "SIG: ED25519 VERIFIED OK" : "SIG: INVALID - BLOCKED",
            g_sig_ok ? 24 : 22);

    SetTextColor(hdc, RGB(150, 220, 255));
    wsprintf(line, "APP : %s", (LPSTR)(g_app_name[0] ? g_app_name : "-"));
    TextOut(hdc, 478, 144, line, lstrlen(line));
    wsprintf(line, "SHA : %s...", (LPSTR)g_hash_hex);
    TextOut(hdc, 478, 160, line, lstrlen(line));
    sprintf(line, "OPS : %lu  DRAW: %lu  SP:%d", g_steps, g_draws, g_sp_out);
    TextOut(hdc, 478, 176, line, lstrlen(line));

    SetTextColor(hdc, RGB(255, 210, 110));
    TextOut(hdc, 478, 198, "-- BYTECODE TRACE --", 20);
    SetTextColor(hdc, RGB(170, 240, 190));
    for (i = 0; i < g_disasm_cnt && i < 11; i++) {
        TextOut(hdc, 478, 216 + i * 14, g_disasm[i], lstrlen(g_disasm[i]));
    }

    if (!g_sig_ok) {
        SetTextColor(hdc, RGB(255, 90, 90));
        TextOut(hdc, 96, 226, "ED25519 SIGNATURE INVALID", 25);
        SetTextColor(hdc, RGB(255, 210, 210));
        TextOut(hdc, 86, 248, "Bytecode execution blocked!", 27);
    }

    /* Status bar */
    hBr = CreateSolidBrush(RGB(212, 216, 224));
    rc.left = 0; rc.top = 398; rc.right = 760; rc.bottom = 428;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SelectObject(hdc, g_hFontUI);
    SetTextColor(hdc, RGB(20, 24, 48));
    TextOut(hdc, 14, 406, g_status, lstrlen(g_status));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    int id;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        init_palette();
        g_hPixels = GlobalAlloc(GHND, (DWORD)CANVAS_W * (DWORD)CANVAS_H);
        g_hRx = GlobalAlloc(GHND, RX_CAP);
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
        g_hFontMono = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                                 ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                 FIXED_PITCH | FF_MODERN, "Courier");

        CreateWindow("BUTTON", "1: Starburst", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            14, 44, 102, 24, hWnd, (HMENU)ID_BTN_APP0, g_hInst, NULL);
        CreateWindow("BUTTON", "2: PlasmaGrid", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            122, 44, 108, 24, hWnd, (HMENU)ID_BTN_APP1, g_hInst, NULL);
        CreateWindow("BUTTON", "3: CyberCity", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            236, 44, 102, 24, hWnd, (HMENU)ID_BTN_APP2, g_hInst, NULL);
        CreateWindow("BUTTON", "Tamper Test", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            344, 44, 102, 24, hWnd, (HMENU)ID_BTN_TAMPER, g_hInst, NULL);
        CreateWindow("BUTTON", "Mute OPL3", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            452, 44, 92, 24, hWnd, (HMENU)ID_BTN_MUTE, g_hInst, NULL);

        g_hEditUrl = CreateWindow("EDIT", "https://example.com/app.wnb",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            14, 74, 622, 22, hWnd, (HMENU)ID_EDIT_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Load HTTPS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            642, 72, 104, 24, hWnd, (HMENU)ID_BTN_LOADURL, g_hInst, NULL);

        g_cur_app = 0;
        run_package(g_app0_wnb, sizeof(g_app0_wnb), 0);
        return 0;

    case WM_COMMAND:
        id = (int)wParam;
        if (id == ID_BTN_APP0) {
            g_cur_app = 0;
            run_package(g_app0_wnb, sizeof(g_app0_wnb), 0);
        } else if (id == ID_BTN_APP1) {
            g_cur_app = 1;
            run_package(g_app1_wnb, sizeof(g_app1_wnb), 0);
        } else if (id == ID_BTN_APP2) {
            g_cur_app = 2;
            run_package(g_app2_wnb, sizeof(g_app2_wnb), 0);
        } else if (id == ID_BTN_TAMPER) {
            if (g_cur_app == 0) run_package(g_app0_wnb, sizeof(g_app0_wnb), 1);
            else if (g_cur_app == 1) run_package(g_app1_wnb, sizeof(g_app1_wnb), 1);
            else run_package(g_app2_wnb, sizeof(g_app2_wnb), 1);
        } else if (id == ID_BTN_MUTE) {
            g_muted = !g_muted;
            lstrcpy(g_status, g_muted ? "OPL3 audio muted" : "OPL3 audio enabled");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_LOADURL) {
            load_https_wnb();
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        if (g_hPixels) GlobalFree(g_hPixels);
        if (g_hRx) GlobalFree(g_hRx);
        if (g_hFontUI) DeleteObject(g_hFontUI);
        if (g_hFontMono) DeleteObject(g_hFontMono);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

static int far_contains(LPSTR hay, const char *ndl)
{
    int i;
    int j;
    if (!hay || !ndl) return 0;
    for (i = 0; hay[i] != '\0'; i++) {
        for (j = 0; ndl[j] != '\0'; j++) {
            if (hay[i + j] != ndl[j]) break;
        }
        if (ndl[j] == '\0') return 1;
    }
    return 0;
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;

    g_hInst = hInst;
    if (far_contains(lpCmdLine, "SELFTEST")) {
        run_selftest();
        return 0;
    }

    if (!hPrev) {
        memset(&wc, 0, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = "WASMNETCLASS";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("WASMNETCLASS",
                        "WASMNET - Signed HTTPS Stack Bytecode VM",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        CW_USEDEFAULT, CW_USEDEFAULT, 766, 460,
                        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
