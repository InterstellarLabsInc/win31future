#include <windows.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * ANSI92.EXE - CP437 ANSI Art Studio & TLS/Telnet BBS Terminal
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Authentic 80x25 CP437 grid rendered with VGAOEM/OEM_FIXED_FONT
 *   - 16-color VGA palette + full ANSI/VT100 CSI escape parser
 *   - Telnet IAC option responder (safe WONT/DONT negotiation)
 *   - Direct net92 TCP / tls92 TLS 1.3 BBS connection (default telehack.com:23)
 *   - Built-in retro CP437 ANSI splash art screens + COMMDLG .ANS file viewer
 *   - Interactive ANSI Studio draw mode (paint CP437 block brushes on canvas!)
 */

#define ID_HOST      201
#define ID_PORT      202
#define ID_TLS       203
#define ID_CONN      204
#define ID_DISC      205
#define ID_ART       206
#define ID_OPEN      207
#define ID_DRAW      208
#define ID_CLEAR     209
#define ID_TIMER     1

#define COLS         80
#define ROWS         25
#define CELL_SZ      (COLS * ROWS)

/* ANSI parser states */
#define ST_NORM      0
#define ST_ESC       1
#define ST_CSI       2
#define ST_IAC       3
#define ST_IAC_OPT   4

static const COLORREF g_vga16[16] = {
    RGB(0, 0, 0),       /* 0 black */
    RGB(0, 0, 170),     /* 1 blue */
    RGB(0, 170, 0),     /* 2 green */
    RGB(0, 170, 170),   /* 3 cyan */
    RGB(170, 0, 0),     /* 4 red */
    RGB(170, 0, 170),   /* 5 magenta */
    RGB(170, 85, 0),    /* 6 brown */
    RGB(170, 170, 170), /* 7 light gray */
    RGB(85, 85, 85),    /* 8 dark gray */
    RGB(85, 85, 255),   /* 9 bright blue */
    RGB(85, 255, 85),   /* 10 bright green */
    RGB(85, 255, 255),  /* 11 bright cyan */
    RGB(255, 85, 85),   /* 12 bright red */
    RGB(255, 85, 255),  /* 13 bright magenta */
    RGB(255, 255, 85),  /* 14 yellow */
    RGB(255, 255, 255)  /* 15 white */
};

/* ANSI SGR 0..7 -> VGA color index */
static const BYTE g_sgrMap[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

static const BYTE g_brushes[8] = {
    0xDB, 0xB2, 0xB1, 0xB0, 0xDC, 0xDF, 0x04, '*'
};

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hHost;
static HWND      g_hPort;
static HWND      g_hTls;
static HWND      g_hBtnDraw;

static BYTE      g_ch[CELL_SZ];
static BYTE      g_attr[CELL_SZ];

static int       g_curX = 0, g_curY = 0;
static int       g_savX = 0, g_savY = 0;
static BYTE      g_fg = 7, g_bg = 0, g_bold = 0;

/* Parser state */
static int       g_st = ST_NORM;
static int       g_csiParams[8];
static int       g_csiCnt = 0;
static int       g_csiCur = 0;
static int       g_csiHas = 0;
static BYTE      g_iacCmd = 0;

/* Network state */
static NET92_TCP  g_tcp;
static TLS92_CTX *g_tls = NULL;
static int        g_connected = 0;

/* Studio state */
static int       g_drawMode = 0;
static int       g_brushIdx = 0;
static BYTE      g_drawFg   = 11;
static BYTE      g_drawBg   = 1;
static int       g_artIdx   = 0;
static int       g_cellW    = 8;
static int       g_cellH    = 14;
static int       g_gridTop  = 58;
static int       g_gridLeft = 8;
static char      g_status[128];

static void clear_screen(void)
{
    int i;
    BYTE a = (BYTE)((g_bg << 4) | (g_fg & 15));
    for (i = 0; i < CELL_SZ; i++) {
        g_ch[i] = ' ';
        g_attr[i] = a;
    }
    g_curX = 0;
    g_curY = 0;
}

static void scroll_up(void)
{
    int x, y;
    BYTE a = (BYTE)((g_bg << 4) | (g_fg & 15));
    for (y = 0; y < ROWS - 1; y++) {
        for (x = 0; x < COLS; x++) {
            g_ch[y * COLS + x]   = g_ch[(y + 1) * COLS + x];
            g_attr[y * COLS + x] = g_attr[(y + 1) * COLS + x];
        }
    }
    for (x = 0; x < COLS; x++) {
        g_ch[(ROWS - 1) * COLS + x]   = ' ';
        g_attr[(ROWS - 1) * COLS + x] = a;
    }
}

static void apply_sgr(void)
{
    int i, p;
    if (g_csiCnt == 0) {
        g_csiParams[0] = 0;
        g_csiCnt = 1;
    }
    for (i = 0; i < g_csiCnt; i++) {
        p = g_csiParams[i];
        if (p == 0) {
            g_fg = 7; g_bg = 0; g_bold = 0;
        } else if (p == 1) {
            g_bold = 1;
            if (g_fg < 8) g_fg |= 8;
        } else if (p == 22) {
            g_bold = 0;
            g_fg &= 7;
        } else if (p >= 30 && p <= 37) {
            g_fg = (BYTE)(g_sgrMap[p - 30] | (g_bold ? 8 : 0));
        } else if (p >= 40 && p <= 47) {
            g_bg = g_sgrMap[p - 40];
        } else if (p >= 90 && p <= 97) {
            g_fg = (BYTE)(g_sgrMap[p - 90] | 8);
        } else if (p >= 100 && p <= 107) {
            g_bg = g_sgrMap[p - 100];
        }
    }
}

static void dispatch_csi(char cmd)
{
    int n, r, c, i;
    BYTE a = (BYTE)((g_bg << 4) | (g_fg & 15));

    if (g_csiHas && g_csiCnt < 8) g_csiParams[g_csiCnt++] = g_csiCur;
    n = (g_csiCnt > 0 && g_csiParams[0] > 0) ? g_csiParams[0] : 1;

    switch (cmd) {
    case 'A': g_curY -= n; if (g_curY < 0) g_curY = 0; break;
    case 'B': g_curY += n; if (g_curY >= ROWS) g_curY = ROWS - 1; break;
    case 'C': g_curX += n; if (g_curX >= COLS) g_curX = COLS - 1; break;
    case 'D': g_curX -= n; if (g_curX < 0) g_curX = 0; break;
    case 'H':
    case 'f':
        r = (g_csiCnt >= 1 && g_csiParams[0] > 0) ? g_csiParams[0] - 1 : 0;
        c = (g_csiCnt >= 2 && g_csiParams[1] > 0) ? g_csiParams[1] - 1 : 0;
        if (r < 0) r = 0; if (r >= ROWS) r = ROWS - 1;
        if (c < 0) c = 0; if (c >= COLS) c = COLS - 1;
        g_curY = r; g_curX = c;
        break;
    case 'J':
        if (g_csiCnt > 0 && g_csiParams[0] == 2) clear_screen();
        break;
    case 'K':
        for (i = g_curX; i < COLS; i++) {
            g_ch[g_curY * COLS + i]   = ' ';
            g_attr[g_curY * COLS + i] = a;
        }
        break;
    case 's': g_savX = g_curX; g_savY = g_curY; break;
    case 'u': g_curX = g_savX; g_curY = g_savY; break;
    case 'm': apply_sgr(); break;
    }
}

static void term_send_raw(const BYTE *buf, int len)
{
    if (!g_connected || len <= 0) return;
    if (g_tls) tls92_send(g_tls, buf, (unsigned int)len);
    else net92_tcp_send(&g_tcp, buf, (unsigned int)len);
}

static void put_ansi_byte(BYTE b)
{
    BYTE reply[3];

    if (g_st == ST_IAC) {
        if (b == 0xFF) { g_st = ST_NORM; goto emit_char; }
        if (b == 0xFB || b == 0xFC || b == 0xFD || b == 0xFE) {
            g_iacCmd = b;
            g_st = ST_IAC_OPT;
            return;
        }
        g_st = ST_NORM;
        return;
    }
    if (g_st == ST_IAC_OPT) {
        if (g_connected && !g_tls) {
            reply[0] = 0xFF;
            reply[1] = (g_iacCmd == 0xFD) ? 0xFC : (g_iacCmd == 0xFB ? 0xFE : 0xFC);
            reply[2] = b;
            if (g_iacCmd == 0xFD || g_iacCmd == 0xFB) term_send_raw(reply, 3);
        }
        g_st = ST_NORM;
        return;
    }
    if (g_st == ST_NORM && b == 0xFF && g_connected && !g_tls) {
        g_st = ST_IAC;
        return;
    }
    if (g_st == ST_ESC) {
        if (b == '[') {
            g_st = ST_CSI;
            g_csiCnt = 0; g_csiCur = 0; g_csiHas = 0;
        } else {
            g_st = ST_NORM;
        }
        return;
    }
    if (g_st == ST_CSI) {
        if (b >= '0' && b <= '9') {
            g_csiCur = g_csiCur * 10 + (b - '0');
            g_csiHas = 1;
            return;
        }
        if (b == ';') {
            if (g_csiCnt < 8) g_csiParams[g_csiCnt++] = g_csiHas ? g_csiCur : 0;
            g_csiCur = 0; g_csiHas = 0;
            return;
        }
        if (b == '?' || b == ' ') return;
        dispatch_csi((char)b);
        g_st = ST_NORM;
        return;
    }

emit_char:
    if (b == 0x1B) { g_st = ST_ESC; return; }
    if (b == '\r') { g_curX = 0; return; }
    if (b == '\n') {
        g_curY++;
        if (g_curY >= ROWS) { scroll_up(); g_curY = ROWS - 1; }
        return;
    }
    if (b == '\b') {
        if (g_curX > 0) g_curX--;
        return;
    }
    if (b == '\t') {
        g_curX = (g_curX + 8) & ~7;
        if (g_curX >= COLS) g_curX = COLS - 1;
        return;
    }
    if (b == 0x0C) { clear_screen(); return; }

    g_ch[g_curY * COLS + g_curX]   = b;
    g_attr[g_curY * COLS + g_curX] = (BYTE)((g_bg << 4) | (g_fg & 15));
    g_curX++;
    if (g_curX >= COLS) {
        g_curX = 0;
        g_curY++;
        if (g_curY >= ROWS) { scroll_up(); g_curY = ROWS - 1; }
    }
}

static void feed_ansi(const char *s)
{
    while (*s) put_ansi_byte((BYTE)*s++);
}

static void draw_cp437_box(int x, int y, int w, int h, BYTE fg, BYTE bg)
{
    int i;
    BYTE a = (BYTE)((bg << 4) | (fg & 15));
    g_ch[y * COLS + x] = 0xC9; g_attr[y * COLS + x] = a;
    g_ch[y * COLS + x + w - 1] = 0xBB; g_attr[y * COLS + x + w - 1] = a;
    g_ch[(y + h - 1) * COLS + x] = 0xC8; g_attr[(y + h - 1) * COLS + x] = a;
    g_ch[(y + h - 1) * COLS + x + w - 1] = 0xBC; g_attr[(y + h - 1) * COLS + x + w - 1] = a;
    for (i = 1; i < w - 1; i++) {
        g_ch[y * COLS + x + i] = 0xCD; g_attr[y * COLS + x + i] = a;
        g_ch[(y + h - 1) * COLS + x + i] = 0xCD; g_attr[(y + h - 1) * COLS + x + i] = a;
    }
    for (i = 1; i < h - 1; i++) {
        g_ch[(y + i) * COLS + x] = 0xBA; g_attr[(y + i) * COLS + x] = a;
        g_ch[(y + i) * COLS + x + w - 1] = 0xBA; g_attr[(y + i) * COLS + x + w - 1] = a;
    }
}

static void load_builtin_art(int idx)
{
    int x, y;
    g_fg = 7; g_bg = 0; g_bold = 0;
    clear_screen();

    if (idx == 0) {
        /* Retro BBS Welcome Screen */
        for (x = 0; x < COLS; x++) {
            g_ch[x] = 0xB0; g_attr[x] = 0x19;
            g_ch[(ROWS - 1) * COLS + x] = 0xB0; g_attr[(ROWS - 1) * COLS + x] = 0x19;
        }
        draw_cp437_box(4, 2, 72, 20, 11, 1);
        g_curY = 4; g_curX = 14;
        feed_ansi("\x1B[1;36;44m\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB  WIN31 FUTURE BBS // 1992  \xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\x1B[0m");
        g_curY = 6; g_curX = 12;
        feed_ansi("\x1B[1;35m\xB0\xB1\xB2\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xDB\xB2\xB1\xB0\x1B[0m");
        g_curY = 8; g_curX = 10;
        feed_ansi("\x1B[1;33m[SYSOP]\x1B[0;37m  Welcome to ANSI92 CP437 Art Studio & TLS/Telnet Terminal");
        g_curY = 10; g_curX = 10;
        feed_ansi("\x1B[1;32m[NET]\x1B[0;37m    Direct NE2000 TCP + TLS 1.3 (net92 + tls92)");
        g_curY = 12; g_curX = 10;
        feed_ansi("\x1B[1;36m[HOSTS]\x1B[0;37m  Try \x1B[1;37mtelehack.com:23\x1B[0;37m or any live Telnet/TLS BBS!");
        g_curY = 14; g_curX = 10;
        feed_ansi("\x1B[1;35m[DRAW]\x1B[0;37m   Click \x1B[1;33mDraw:ON\x1B[0;37m to paint CP437 blocks directly on canvas!");
        g_curY = 17; g_curX = 18;
        feed_ansi("\x1B[1;34m\xDB\xDB\x1B[1;36m\xDB\xDB\x1B[1;32m\xDB\xDB\x1B[1;33m\xDB\xDB\x1B[1;31m\xDB\xDB\x1B[1;35m\xDB\xDB  \x1B[1;37m2400..115200 BPS  //  8-N-1  \x1B[1;35m\xDB\xDB\x1B[1;31m\xDB\xDB\x1B[1;33m\xDB\xDB\x1B[1;32m\xDB\xDB\x1B[1;36m\xDB\xDB\x1B[1;34m\xDB\xDB\x1B[0m");
        g_curY = 19; g_curX = 24;
        feed_ansi("\x1B[0;36mPress \x1B[1;37mArt\x1B[0;36m to cycle scenes or \x1B[1;37mConnect\x1B[0;36m\x1B[0m");
    } else if (idx == 1) {
        /* Cyber City '92 ANSI Skyline */
        for (y = 0; y < 16; y++) {
            for (x = 0; x < COLS; x++) {
                g_ch[y * COLS + x] = (y < 6) ? 0xB0 : ((y < 12) ? 0xB1 : 0xB2);
                g_attr[y * COLS + x] = (y < 8) ? 0x05 : 0x0D;
            }
        }
        /* Stars */
        for (x = 3; x < COLS; x += 9) {
            g_ch[((x * 3) % 7) * COLS + x] = '.';
            g_attr[((x * 3) % 7) * COLS + x] = 0x0F;
        }
        /* Skyline silhouettes */
        for (x = 2; x < COLS - 2; x++) {
            int bh = 5 + ((x * 7 + (x / 5) * 13) % 12);
            for (y = ROWS - 2; y >= ROWS - 2 - bh; y--) {
                int lit = ((x % 2 == 1) && (y % 2 == 0) && ((x + y) % 5 != 0));
                g_ch[y * COLS + x] = lit ? 0xFE : 0xDB;
                g_attr[y * COLS + x] = lit ? 0x1E : 0x01;
            }
        }
        g_curY = 2; g_curX = 22;
        feed_ansi("\x1B[1;36;45m  \xC9\xCD\xCD\xCD CYBER CITY 1992 \xCD\xCD\xCD\xBB  \x1B[0m");
    } else {
        /* CP437 Color Chart & Box Test */
        draw_cp437_box(2, 1, 76, 22, 14, 0);
        g_curY = 3; g_curX = 22;
        feed_ansi("\x1B[1;37mANSI92 // VGA 16-COLOR & CP437 TEST CARD\x1B[0m");
        for (y = 0; y < 8; y++) {
            g_curY = 5 + y * 2;
            g_curX = 6;
            for (x = 0; x < 16; x++) {
                g_attr[g_curY * COLS + g_curX + x * 4]     = (BYTE)((y << 4) | x);
                g_attr[g_curY * COLS + g_curX + x * 4 + 1] = (BYTE)((y << 4) | x);
                g_attr[g_curY * COLS + g_curX + x * 4 + 2] = (BYTE)((y << 4) | x);
                g_ch[g_curY * COLS + g_curX + x * 4]       = 0xB2;
                g_ch[g_curY * COLS + g_curX + x * 4 + 1]   = 'A';
                g_ch[g_curY * COLS + g_curX + x * 4 + 2]   = 0xB2;
            }
        }
        g_curY = 21; g_curX = 10;
        feed_ansi("\x1B[1;36mShades: \xB0\xB1\xB2\xDB  Box: \xDA\xC4\xBF\xB3\xC0\xD9  Double: \xC9\xCD\xBB\xBA\xC8\xBC  Sym: \x01\x02\x03\x04\x05\x06\x0E\x0F\x1B[0m");
    }
    g_fg = 7; g_bg = 0;
}

static int ansi_tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int ansi_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void do_disconnect(void)
{
    if (g_tls) { tls92_close(g_tls); g_tls = NULL; }
    if (g_connected) { net92_tcp_close(&g_tcp); g_connected = 0; }
    lstrcpy(g_status, "Disconnected.");
}

static void do_connect(void)
{
    char host[96], portBuf[16];
    unsigned int port;
    int useTls;
    unsigned char ip[4];
    HCURSOR hOld;

    do_disconnect();
    GetWindowText(g_hHost, host, sizeof(host));
    GetWindowText(g_hPort, portBuf, sizeof(portBuf));
    port = (unsigned int)atoi(portBuf);
    useTls = (SendMessage(g_hTls, BM_GETCHECK, 0, 0L) == 1);
    if (port == 0) port = useTls ? 443 : 23;

    hOld = SetCursor(LoadCursor(NULL, IDC_WAIT));
    wsprintf(g_status, "Connecting to %s:%u%s ...",
             (LPSTR)host, port, (LPSTR)(useTls ? " (TLS)" : ""));
    UpdateWindow(g_hWnd);

    if (net92_init() != NET92_OK) {
        SetCursor(hOld);
        wsprintf(g_status, "NET92 err: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_dns(host, ip) != NET92_OK) {
        SetCursor(hOld);
        wsprintf(g_status, "DNS fail: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_tcp_connect(&g_tcp, ip, port, 8000U) != NET92_OK) {
        SetCursor(hOld);
        wsprintf(g_status, "TCP fail: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (useTls) {
        if (tls92_connect(&g_tls, ansi_tls_send_cb, ansi_tls_recv_cb, &g_tcp, host) != TLS92_OK) {
            net92_tcp_close(&g_tcp);
            SetCursor(hOld);
            wsprintf(g_status, "TLS1.3 fail: %s", (LPSTR)tls92_global_err());
            InvalidateRect(g_hWnd, NULL, FALSE);
            return;
        }
    }
    SetCursor(hOld);
    g_connected = 1;
    clear_screen();
    wsprintf(g_status, "CONNECTED %s:%u (%s)",
             (LPSTR)host, port, (LPSTR)(useTls ? "TLS 1.3" : "Telnet"));
    feed_ansi("\x1B[1;32m[ANSI92] Connected! Type to interact.\x1B[0m\r\n");
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void open_ans_file(void)
{
    OPENFILENAME ofn;
    char file[260];
    static BYTE buf[1024];
    HFILE hf;
    UINT got, i;

    memset(&ofn, 0, sizeof(ofn));
    file[0] = '\0';
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = g_hWnd;
    ofn.lpstrFilter = "ANSI Art (*.ANS;*.ASC;*.TXT)\0*.ANS;*.ASC;*.TXT\0All (*.*)\0*.*\0";
    ofn.lpstrFile   = file;
    ofn.nMaxFile    = sizeof(file);
    ofn.Flags       = OFN_FILEMUSTEXIST;
    if (!GetOpenFileName(&ofn)) return;

    hf = _lopen(file, OF_READ);
    if (hf == HFILE_ERROR) return;
    clear_screen();
    while ((got = _lread(hf, buf, sizeof(buf))) > 0 && got != HFILE_ERROR) {
        for (i = 0; i < got; i++) {
            if (buf[i] == 0x1A) goto done_ans; /* SAUCE EOF */
            put_ansi_byte(buf[i]);
        }
    }
done_ans:
    _lclose(hf);
    wsprintf(g_status, "Loaded %s", (LPSTR)file);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void paint_grid(HDC hdc, const RECT *rc)
{
    HFONT hFont, hOld;
    HBRUSH hBg;
    RECT r;
    int x, y, i;
    char line[COLS];
    BYTE curA, a;

    hBg = CreateSolidBrush(RGB(18, 22, 34));
    FillRect(hdc, rc, hBg);
    DeleteObject(hBg);

    r.left = 0; r.top = 0; r.right = rc->right; r.bottom = 54;
    hBg = CreateSolidBrush(RGB(34, 40, 56));
    FillRect(hdc, &r, hBg);
    DeleteObject(hBg);

    /* Studio color swatch strip (y=32..50) */
    for (i = 0; i < 16; i++) {
        r.left = 8 + i * 20; r.top = 33; r.right = r.left + 18; r.bottom = 49;
        hBg = CreateSolidBrush(g_vga16[i]);
        FillRect(hdc, &r, hBg);
        DeleteObject(hBg);
        if (i == g_drawFg) FrameRect(hdc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    }

    hFont = (HFONT)GetStockObject(OEM_FIXED_FONT);
    hOld = (HFONT)SelectObject(hdc, hFont);
    SetBkMode(hdc, OPAQUE);

    /* Draw 80x25 CP437 screen grouped by attribute runs */
    for (y = 0; y < ROWS; y++) {
        x = 0;
        while (x < COLS) {
            int run = 0;
            curA = g_attr[y * COLS + x];
            while (x + run < COLS && g_attr[y * COLS + x + run] == curA) {
                line[run] = (char)g_ch[y * COLS + x + run];
                run++;
            }
            SetTextColor(hdc, g_vga16[curA & 15]);
            SetBkColor(hdc, g_vga16[(curA >> 4) & 7]);
            TextOut(hdc, g_gridLeft + x * g_cellW, g_gridTop + y * g_cellH, line, run);
            x += run;
        }
    }

    /* Highlight cursor */
    if (!g_drawMode) {
        a = g_attr[g_curY * COLS + g_curX];
        r.left = g_gridLeft + g_curX * g_cellW;
        r.top  = g_gridTop + g_curY * g_cellH + g_cellH - 2;
        r.right = r.left + g_cellW;
        r.bottom = r.top + 2;
        hBg = CreateSolidBrush(g_vga16[(a & 15) ^ 15]);
        FillRect(hdc, &r, hBg);
        DeleteObject(hBg);
    }

    SelectObject(hdc, hOld);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(140, 235, 255));
    TextOut(hdc, 8, rc->bottom - 20, g_status, lstrlen(g_status));
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    TEXTMETRIC tm;
    HFONT hFont, hOld;
    static BYTE rxBuf[256];
    int n, i, gx, gy, mx, my;
    BYTE tx;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        hdc = GetDC(hWnd);
        hFont = (HFONT)GetStockObject(OEM_FIXED_FONT);
        hOld = (HFONT)SelectObject(hdc, hFont);
        GetTextMetrics(hdc, &tm);
        g_cellW = tm.tmAveCharWidth;
        g_cellH = tm.tmHeight;
        SelectObject(hdc, hOld);
        ReleaseDC(hWnd, hdc);

        g_hHost = CreateWindow("EDIT", "telehack.com",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                               8, 5, 160, 22, hWnd, (HMENU)ID_HOST, g_hInst, NULL);
        g_hPort = CreateWindow("EDIT", "23",
                               WS_CHILD | WS_VISIBLE | WS_BORDER,
                               174, 5, 44, 22, hWnd, (HMENU)ID_PORT, g_hInst, NULL);
        g_hTls = CreateWindow("BUTTON", "TLS",
                              WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                              224, 6, 46, 20, hWnd, (HMENU)ID_TLS, g_hInst, NULL);
        CreateWindow("BUTTON", "Connect", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     274, 5, 68, 22, hWnd, (HMENU)ID_CONN, g_hInst, NULL);
        CreateWindow("BUTTON", "Disc", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     346, 5, 48, 22, hWnd, (HMENU)ID_DISC, g_hInst, NULL);
        CreateWindow("BUTTON", "Art", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     400, 5, 44, 22, hWnd, (HMENU)ID_ART, g_hInst, NULL);
        CreateWindow("BUTTON", "Open .ANS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     448, 5, 76, 22, hWnd, (HMENU)ID_OPEN, g_hInst, NULL);
        g_hBtnDraw = CreateWindow("BUTTON", "Draw:OFF", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  528, 5, 70, 22, hWnd, (HMENU)ID_DRAW, g_hInst, NULL);
        CreateWindow("BUTTON", "Clr", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     602, 5, 40, 22, hWnd, (HMENU)ID_CLEAR, g_hInst, NULL);

        load_builtin_art(0);
        lstrcpy(g_status, "CP437 ANSI92 Ready | Click swatches (top) + Draw:ON to paint | Connect for BBS");
        SetTimer(hWnd, ID_TIMER, 100, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_CONN: do_connect(); break;
        case ID_DISC: do_disconnect(); break;
        case ID_ART:
            g_artIdx = (g_artIdx + 1) % 3;
            load_builtin_art(g_artIdx);
            wsprintf(g_status, "Built-in CP437 Art #%d", g_artIdx + 1);
            break;
        case ID_OPEN: open_ans_file(); break;
        case ID_DRAW:
            g_drawMode = !g_drawMode;
            SetWindowText(g_hBtnDraw, g_drawMode ? "Draw:ON" : "Draw:OFF");
            wsprintf(g_status, "%s | Brush idx %d",
                     (LPSTR)(g_drawMode ? "STUDIO DRAW ON (click canvas)" : "TERM MODE"),
                     g_brushIdx);
            break;
        case ID_CLEAR:
            clear_screen();
            break;
        }
        SetFocus(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
    case WM_MOUSEMOVE:
        if (msg == WM_MOUSEMOVE && !(wParam & MK_LBUTTON)) return 0;
        mx = LOWORD(lParam);
        my = HIWORD(lParam);
        if (my >= 33 && my <= 49 && mx >= 8 && mx < 8 + 16 * 20) {
            g_drawFg = (BYTE)((mx - 8) / 20);
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;
        }
        if (g_drawMode) {
            gx = (mx - g_gridLeft) / g_cellW;
            gy = (my - g_gridTop) / g_cellH;
            if (gx >= 0 && gx < COLS && gy >= 0 && gy < ROWS) {
                g_ch[gy * COLS + gx]   = g_brushes[g_brushIdx];
                g_attr[gy * COLS + gx] = (BYTE)((g_drawBg << 4) | g_drawFg);
                InvalidateRect(hWnd, NULL, FALSE);
            }
        }
        return 0;

    case WM_RBUTTONDOWN:
        if (g_drawMode) {
            g_brushIdx = (g_brushIdx + 1) & 7;
            wsprintf(g_status, "Brush changed: #%d (0x%02X)", g_brushIdx, (int)g_brushes[g_brushIdx]);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_CHAR:
        tx = (BYTE)wParam;
        if (g_connected) {
            term_send_raw(&tx, 1);
            if (tx == '\r') {
                BYTE lf = '\n';
                term_send_raw(&lf, 1);
            }
        } else {
            put_ansi_byte(tx);
            if (tx == '\r') put_ansi_byte('\n');
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER && g_connected) {
            if (g_tls) n = tls92_recv(g_tls, rxBuf, sizeof(rxBuf), 20U);
            else n = net92_tcp_recv(&g_tcp, rxBuf, sizeof(rxBuf), 20U);
            if (n > 0) {
                for (i = 0; i < n; i++) put_ansi_byte(rxBuf[i]);
                InvalidateRect(hWnd, NULL, FALSE);
            } else if (n == 0) {
                do_disconnect();
                feed_ansi("\r\n\x1B[1;31m[Remote closed connection]\x1B[0m\r\n");
                InvalidateRect(hWnd, NULL, FALSE);
            }
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_grid(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER);
        do_disconnect();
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
        wc.lpszClassName = "ANSI92Class";
        if (!RegisterClass(&wc)) return FALSE;
    }

    hWnd = CreateWindow("ANSI92Class", "ANSI92 - CP437 Art Studio & TLS/Telnet BBS",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 668, 446,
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
