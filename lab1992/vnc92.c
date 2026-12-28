/*
 * VNC92.EXE - Dirty-Tile 16x16 Desktop Snapshotter
 *             GetDIBits + CRC32 + XOR-RLE8 Diff Encoder + TLS Frame Protocol
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "net92.h"
#include "tls92.h"

#define ID_BTN_SNAP    201
#define ID_BTN_AUTO    202
#define ID_BTN_GRID    203
#define ID_BTN_SEND    204
#define ID_BTN_TEST    205
#define ID_EDIT_HOST   206
#define IDT_SNAP       1

#define CAP_W          256
#define CAP_H          192
#define CAP_BYTES      ((unsigned long)CAP_W * (unsigned long)CAP_H)
#define TILE_W         16
#define TILES_X        (CAP_W / TILE_W)
#define TILES_Y        (CAP_H / TILE_W)
#define TOTAL_TILES    (TILES_X * TILES_Y)
#define DIFF_CAP       32768UL
#define HIST_LEN       48

typedef struct tagDIB8 {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[256];
} DIB8;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hBtnAuto;
static HWND      g_hBtnGrid;
static HWND      g_hEditHost;
static HFONT     g_hFontUI;

static HGLOBAL   g_hPrev;
static HGLOBAL   g_hCurr;
static HGLOBAL   g_hDiff;
static DIB8      g_dib;
static unsigned long g_tile_crc[TOTAL_TILES];
static unsigned char g_tile_dirty[TOTAL_TILES];
static unsigned int  g_hist_bytes[HIST_LEN];
static int           g_hist_pos = 0;

static unsigned long g_crc_tab[16] = {
    0x00000000UL, 0x1DB71064UL, 0x3B6E20C8UL, 0x26D930ACUL,
    0x76DC4190UL, 0x6B6B51F4UL, 0x4DB26158UL, 0x5005713CUL,
    0xEDB88320UL, 0xF00F9344UL, 0xD6D6A3E8UL, 0xCB61B38CUL,
    0x9B64C2B0UL, 0x86D3D2D4UL, 0xA00AE278UL, 0xBDBDF21CUL
};

static int           g_auto = 1;
static int           g_show_grid = 1;
static int           g_has_prev = 0;
static unsigned long g_frame_seq = 0;
static int           g_last_dirty = 0;
static unsigned long g_last_enc_bytes = 0;
static unsigned long g_total_raw = 0;
static unsigned long g_total_enc = 0;
static unsigned long g_last_crc = 0;
static int           g_last_ms = 0;

static char          g_host_port[80];
static char          g_status[112];
static char          g_proto_msg[96];

static unsigned long crc32_update(unsigned long crc, const unsigned char FAR *buf, unsigned int len)
{
    unsigned int i;
    unsigned char b;

    for (i = 0; i < len; i++) {
        b = buf[i];
        crc = g_crc_tab[(crc ^ b) & 0x0F] ^ (crc >> 4);
        crc = g_crc_tab[(crc ^ (b >> 4)) & 0x0F] ^ (crc >> 4);
    }
    return crc;
}

static void init_dib8(void)
{
    int i;
    int r;
    int g;
    int b;

    memset(&g_dib, 0, sizeof(g_dib));
    g_dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    g_dib.bmiHeader.biWidth = CAP_W;
    g_dib.bmiHeader.biHeight = -CAP_H;
    g_dib.bmiHeader.biPlanes = 1;
    g_dib.bmiHeader.biBitCount = 8;
    g_dib.bmiHeader.biCompression = BI_RGB;
    g_dib.bmiHeader.biSizeImage = CAP_BYTES;

    /* 6x6x6 RGB cube + grayscale ramp */
    for (r = 0; r < 6; r++) {
        for (g = 0; g < 6; g++) {
            for (b = 0; b < 6; b++) {
                i = r * 36 + g * 6 + b;
                g_dib.bmiColors[i].rgbRed   = (BYTE)(r * 51);
                g_dib.bmiColors[i].rgbGreen = (BYTE)(g * 51);
                g_dib.bmiColors[i].rgbBlue  = (BYTE)(b * 51);
            }
        }
    }
    for (i = 216; i < 256; i++) {
        r = (i - 216) * 6;
        if (r > 255) r = 255;
        g_dib.bmiColors[i].rgbRed   = (BYTE)r;
        g_dib.bmiColors[i].rgbGreen = (BYTE)r;
        g_dib.bmiColors[i].rgbBlue  = (BYTE)r;
    }
}

static unsigned int rle_tile_encode(const unsigned char *xor_buf,
                                    unsigned char FAR *dst,
                                    unsigned int cap)
{
    unsigned int i;
    unsigned int o;
    unsigned int run;
    unsigned int lit;
    unsigned int k;

    i = 0;
    o = 0;
    while (i < 256) {
        run = 1;
        while (i + run < 256 && run < 128 && xor_buf[i + run] == xor_buf[i]) {
            run++;
        }
        if (run >= 3) {
            if (o + 2 > cap) return 0;
            dst[o++] = (unsigned char)(257U - run);
            dst[o++] = xor_buf[i];
            i += run;
        } else {
            lit = 0;
            while (i + lit < 256 && lit < 128) {
                if (i + lit + 2 < 256 &&
                    xor_buf[i + lit] == xor_buf[i + lit + 1] &&
                    xor_buf[i + lit] == xor_buf[i + lit + 2]) {
                    break;
                }
                lit++;
            }
            if (lit == 0) lit = 1;
            if (o + 1 + lit > cap) return 0;
            dst[o++] = (unsigned char)(lit - 1);
            for (k = 0; k < lit; k++) {
                dst[o++] = xor_buf[i + k];
            }
            i += lit;
        }
    }
    return o;
}

static unsigned int rle_tile_decode(const unsigned char FAR *src,
                                    unsigned int slen,
                                    unsigned char *dst)
{
    unsigned int i;
    unsigned int o;
    unsigned int ctrl;
    unsigned int cnt;
    unsigned int k;
    unsigned char val;

    i = 0;
    o = 0;
    while (i < slen && o < 256) {
        ctrl = (unsigned int)src[i++];
        if (ctrl < 128) {
            cnt = ctrl + 1;
            if (i + cnt > slen || o + cnt > 256) return 0;
            for (k = 0; k < cnt; k++) dst[o++] = src[i++];
        } else {
            cnt = 257U - ctrl;
            if (i >= slen || o + cnt > 256) return 0;
            val = src[i++];
            for (k = 0; k < cnt; k++) dst[o++] = val;
        }
    }
    return o;
}

static void wr_be32(unsigned char FAR *p, unsigned long v)
{
    p[0] = (unsigned char)((v >> 24) & 0xFF);
    p[1] = (unsigned char)((v >> 16) & 0xFF);
    p[2] = (unsigned char)((v >> 8) & 0xFF);
    p[3] = (unsigned char)(v & 0xFF);
}

static void wr_be16(unsigned char FAR *p, unsigned int v)
{
    p[0] = (unsigned char)((v >> 8) & 0xFF);
    p[1] = (unsigned char)(v & 0xFF);
}

static unsigned long rd_be32(const unsigned char FAR *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8)  | (unsigned long)p[3];
}

static unsigned int rd_be16(const unsigned char FAR *p)
{
    return ((unsigned int)p[0] << 8) | (unsigned int)p[1];
}

static void capture_and_diff(void)
{
    HDC hScr;
    HDC hMem;
    HBITMAP hBmp;
    HBITMAP hOld;
    int sw;
    int sh;
    unsigned char FAR *prev;
    unsigned char FAR *curr;
    unsigned char FAR *diff;
    unsigned char tile_cur[256];
    unsigned char tile_xor[256];
    int tx;
    int ty;
    int ly;
    int lx;
    int tidx;
    int dirty_cnt;
    unsigned long off;
    unsigned long crc;
    unsigned long dpos;
    unsigned int enc_len;
    unsigned long t0;
    unsigned long fcrc;
    unsigned char pv_px;

    t0 = GetTickCount();
    hScr = GetDC(NULL);
    if (!hScr) {
        return;
    }
    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    hMem = CreateCompatibleDC(hScr);
    hBmp = CreateCompatibleBitmap(hScr, CAP_W, CAP_H);
    hOld = SelectObject(hMem, hBmp);
    StretchBlt(hMem, 0, 0, CAP_W, CAP_H, hScr, 0, 0, sw, sh, SRCCOPY);
    SelectObject(hMem, hOld);

    curr = (unsigned char FAR *)GlobalLock(g_hCurr);
    prev = (unsigned char FAR *)GlobalLock(g_hPrev);
    diff = (unsigned char FAR *)GlobalLock(g_hDiff);
    if (!curr || !prev || !diff) {
        if (curr) GlobalUnlock(g_hCurr);
        if (prev) GlobalUnlock(g_hPrev);
        if (diff) GlobalUnlock(g_hDiff);
        DeleteObject(hBmp);
        DeleteDC(hMem);
        ReleaseDC(NULL, hScr);
        return;
    }

    GetDIBits(hMem, hBmp, 0, CAP_H, curr, (BITMAPINFO FAR *)&g_dib, DIB_RGB_COLORS);
    DeleteObject(hBmp);
    DeleteDC(hMem);
    ReleaseDC(NULL, hScr);

    g_frame_seq++;
    /* Reserve 20-byte VNC92 protocol frame header:
     * [0..4] "VNC92" [5] ver=1 [6..9] seq [10..11] dirty_tiles
     * [12..15] payload_len [16..19] payload_crc32 */
    dpos = 20;
    dirty_cnt = 0;

    for (ty = 0; ty < TILES_Y; ty++) {
        for (tx = 0; tx < TILES_X; tx++) {
            tidx = ty * TILES_X + tx;
            for (ly = 0; ly < TILE_W; ly++) {
                off = (unsigned long)(ty * TILE_W + ly) * (unsigned long)CAP_W +
                      (unsigned long)(tx * TILE_W);
                for (lx = 0; lx < TILE_W; lx++) {
                    tile_cur[ly * TILE_W + lx] = curr[off + lx];
                }
            }
            crc = crc32_update(0xFFFFFFFFUL, (const unsigned char FAR *)tile_cur, 256) ^ 0xFFFFFFFFUL;
            if (!g_has_prev || crc != g_tile_crc[tidx]) {
                g_tile_dirty[tidx] = 1;
                dirty_cnt++;
                for (ly = 0; ly < TILE_W; ly++) {
                    off = (unsigned long)(ty * TILE_W + ly) * (unsigned long)CAP_W +
                          (unsigned long)(tx * TILE_W);
                    for (lx = 0; lx < TILE_W; lx++) {
                        pv_px = g_has_prev ? prev[off + lx] : 0;
                        tile_xor[ly * TILE_W + lx] = (unsigned char)(tile_cur[ly * TILE_W + lx] ^ pv_px);
                    }
                }
                if (dpos + 4 < DIFF_CAP) {
                    enc_len = rle_tile_encode(tile_xor, diff + dpos + 4, (unsigned int)(DIFF_CAP - dpos - 4));
                    if (enc_len > 0) {
                        diff[dpos] = (unsigned char)tx;
                        diff[dpos + 1] = (unsigned char)ty;
                        wr_be16(diff + dpos + 2, enc_len);
                        dpos += 4 + (unsigned long)enc_len;
                    }
                }
                g_tile_crc[tidx] = crc;
            } else {
                g_tile_dirty[tidx] = 0;
            }
        }
    }

    diff[0] = 'V'; diff[1] = 'N'; diff[2] = 'C'; diff[3] = '9'; diff[4] = '2'; diff[5] = 1;
    wr_be32(diff + 6, g_frame_seq);
    wr_be16(diff + 10, (unsigned int)dirty_cnt);
    wr_be32(diff + 12, dpos - 20);
    fcrc = crc32_update(0xFFFFFFFFUL, diff + 20, (unsigned int)(dpos - 20)) ^ 0xFFFFFFFFUL;
    wr_be32(diff + 16, fcrc);

    /* Keep current frame as prev for next delta */
    for (off = 0; off < CAP_BYTES; off++) {
        prev[off] = curr[off];
    }
    g_has_prev = 1;

    GlobalUnlock(g_hDiff);
    GlobalUnlock(g_hPrev);
    GlobalUnlock(g_hCurr);

    g_last_dirty = dirty_cnt;
    g_last_enc_bytes = dpos;
    g_last_crc = fcrc;
    g_total_raw += CAP_BYTES;
    g_total_enc += dpos;
    g_hist_bytes[g_hist_pos] = (unsigned int)dpos;
    g_hist_pos = (g_hist_pos + 1) % HIST_LEN;
    g_last_ms = (int)(GetTickCount() - t0);

    wsprintf(g_status, "Frame #%lu  dirty %d/%d  pkt=%lu B  CRC=%08lX  %dms",
             g_frame_seq, dirty_cnt, TOTAL_TILES, dpos, fcrc, g_last_ms);
}

/* Decode self-test: verify frame header + CRC32 + tile RLE decode integrity */
static void run_loopback_test(void)
{
    unsigned char FAR *diff;
    unsigned char dec[256];
    unsigned long plen;
    unsigned long fcrc;
    unsigned long calc;
    unsigned long pos;
    unsigned int tiles;
    unsigned int t;
    unsigned int elen;
    int bad;

    if (g_frame_seq == 0) {
        capture_and_diff();
    }
    diff = (unsigned char FAR *)GlobalLock(g_hDiff);
    if (!diff) return;

    if (diff[0] != 'V' || diff[1] != 'N' || diff[2] != 'C' || diff[5] != 1) {
        GlobalUnlock(g_hDiff);
        lstrcpy(g_proto_msg, "Loopback FAIL: bad magic");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tiles = rd_be16(diff + 10);
    plen  = rd_be32(diff + 12);
    fcrc  = rd_be32(diff + 16);
    calc  = crc32_update(0xFFFFFFFFUL, diff + 20, (unsigned int)plen) ^ 0xFFFFFFFFUL;
    if (calc != fcrc) {
        GlobalUnlock(g_hDiff);
        lstrcpy(g_proto_msg, "Loopback FAIL: CRC32 mismatch");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    pos = 20;
    bad = 0;
    for (t = 0; t < tiles && pos + 4 <= 20 + plen; t++) {
        elen = rd_be16(diff + pos + 2);
        if (pos + 4 + elen > 20 + plen) {
            bad = 1;
            break;
        }
        if (rle_tile_decode(diff + pos + 4, elen, dec) != 256) {
            bad = 1;
            break;
        }
        pos += 4 + elen;
    }
    GlobalUnlock(g_hDiff);

    if (bad) {
        lstrcpy(g_proto_msg, "Loopback FAIL: tile RLE decode error");
    } else {
        wsprintf(g_proto_msg, "Loopback OK: %u tiles, %lu B, CRC %08lX verified",
                 tiles, plen, fcrc);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void send_frame_tls(void)
{
    char host[64];
    unsigned int port;
    char *colon;
    unsigned char ip[4];
    unsigned char chunk[512];
    unsigned char FAR *diff;
    unsigned long sent;
    unsigned long rem;
    unsigned int n;
    unsigned int k;
    NET92_TCP tcp;
    TLS92_CTX *tls;
    int r;
    HCURSOR old_cur;

    if (g_frame_seq == 0) {
        capture_and_diff();
    }
    GetWindowText(g_hEditHost, g_host_port, sizeof(g_host_port));
    lstrcpyn(host, g_host_port, sizeof(host));
    port = 5900;
    colon = strchr(host, ':');
    if (colon) {
        *colon = '\0';
        port = (unsigned int)atoi(colon + 1);
        if (port == 0) port = 5900;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_proto_msg, "TLS TX: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_dns(host, ip) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_proto_msg, "TLS TX: DNS fail %s", (LPSTR)host);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_tcp_connect(&tcp, ip, port, 5000) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_proto_msg, "TLS TX: connect %s:%u failed", (LPSTR)host, port);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) != TLS92_OK) {
        wsprintf(g_proto_msg, "TLS HS fail: %s", (LPSTR)tls92_global_err());
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    diff = (unsigned char FAR *)GlobalLock(g_hDiff);
    sent = 0;
    r = 0;
    while (diff && sent < g_last_enc_bytes) {
        rem = g_last_enc_bytes - sent;
        n = (rem > sizeof(chunk)) ? (unsigned int)sizeof(chunk) : (unsigned int)rem;
        for (k = 0; k < n; k++) chunk[k] = diff[sent + k];
        r = tls92_send(tls, chunk, n);
        if (r < 0) break;
        sent += n;
    }
    if (diff) GlobalUnlock(g_hDiff);

    if (r >= 0) {
        wsprintf(g_proto_msg, "TLS TX OK: sent %lu B to %s:%u", sent, (LPSTR)host, port);
    } else {
        wsprintf(g_proto_msg, "TLS TX err: %s", (LPSTR)tls92_last_err(tls));
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void draw_bevel(HDC hdc, int l, int t, int r, int b, int sunken)
{
    HPEN p1;
    HPEN p2;
    HPEN oldp;

    p1 = CreatePen(PS_SOLID, 1, sunken ? RGB(128, 128, 128) : RGB(255, 255, 255));
    p2 = CreatePen(PS_SOLID, 1, sunken ? RGB(255, 255, 255) : RGB(128, 128, 128));
    oldp = SelectObject(hdc, p1);
    MoveTo(hdc, l, b - 1);
    LineTo(hdc, l, t);
    LineTo(hdc, r - 1, t);
    SelectObject(hdc, p2);
    MoveTo(hdc, r - 1, t);
    LineTo(hdc, r - 1, b - 1);
    LineTo(hdc, l, b - 1);
    SelectObject(hdc, oldp);
    DeleteObject(p1);
    DeleteObject(p2);
}

static void paint_ui(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HFONT oldf;
    HBRUSH hBr;
    HPEN hPen;
    HPEN oldp;
    HBRUSH oldb;
    unsigned char FAR *curr;
    char buf[112];
    int i;
    int tx;
    int ty;
    int px;
    int py;
    int bx;
    int bh;
    int idx;
    unsigned long saved_pct;

    hdc = BeginPaint(hWnd, &ps);
    oldf = SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);

    hBr = CreateSolidBrush(RGB(0, 64, 96));
    rc.left = 8; rc.top = 6; rc.right = 636; rc.bottom = 32;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    draw_bevel(hdc, 8, 6, 636, 32, 0);
    SetTextColor(hdc, RGB(255, 255, 255));
    lstrcpy(buf, "VNC92  |  16x16 Dirty-Tile Snapshotter  |  CRC32 + XOR-RLE8 + TLS");
    TextOut(hdc, 16, 12, buf, lstrlen(buf));

    /* Scaled preview of captured 256x192 desktop (displayed at 384x288) */
    px = 10; py = 68;
    draw_bevel(hdc, px - 2, py - 2, px + 384 + 2, py + 288 + 2, 1);
    curr = (unsigned char FAR *)GlobalLock(g_hCurr);
    if (curr) {
        StretchDIBits(hdc, px, py, 384, 288, 0, 0, CAP_W, CAP_H,
                      curr, (BITMAPINFO FAR *)&g_dib, DIB_RGB_COLORS, SRCCOPY);
        GlobalUnlock(g_hCurr);
    }

    if (g_show_grid) {
        oldb = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        hPen = CreatePen(PS_SOLID, 1, RGB(0, 255, 100));
        oldp = SelectObject(hdc, hPen);
        for (ty = 0; ty < TILES_Y; ty++) {
            for (tx = 0; tx < TILES_X; tx++) {
                if (g_tile_dirty[ty * TILES_X + tx]) {
                    Rectangle(hdc, px + tx * 24, py + ty * 24,
                              px + (tx + 1) * 24, py + (ty + 1) * 24);
                }
            }
        }
        SelectObject(hdc, oldp);
        DeleteObject(hPen);
        SelectObject(hdc, oldb);
    }

    /* Right telemetry & sparkline panel */
    hBr = CreateSolidBrush(RGB(16, 24, 34));
    rc.left = 406; rc.top = 66; rc.right = 636; rc.bottom = 358;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    draw_bevel(hdc, 406, 66, 636, 358, 1);

    saved_pct = 0;
    if (g_total_raw > 0) {
        if (g_total_enc < g_total_raw) {
            saved_pct = ((g_total_raw - g_total_enc) * 100UL) / g_total_raw;
        }
    }

    SetTextColor(hdc, RGB(0, 255, 192));
    lstrcpy(buf, "FRAME ENCODER STATS");
    TextOut(hdc, 416, 76, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(220, 232, 244));
    sprintf(buf, "Canvas: %dx%d (8bpp)", CAP_W, CAP_H);
    TextOut(hdc, 416, 98, buf, lstrlen(buf));
    sprintf(buf, "Grid:   %dx%d (%d tiles)", TILES_X, TILES_Y, TOTAL_TILES);
    TextOut(hdc, 416, 114, buf, lstrlen(buf));
    sprintf(buf, "Frame:  #%lu (%d ms)", g_frame_seq, g_last_ms);
    TextOut(hdc, 416, 130, buf, lstrlen(buf));
    sprintf(buf, "Dirty:  %d / %d tiles", g_last_dirty, TOTAL_TILES);
    TextOut(hdc, 416, 146, buf, lstrlen(buf));
    sprintf(buf, "Raw:    %lu B/frame", CAP_BYTES);
    TextOut(hdc, 416, 162, buf, lstrlen(buf));
    sprintf(buf, "Diff:   %lu B/frame", g_last_enc_bytes);
    TextOut(hdc, 416, 178, buf, lstrlen(buf));
    SetTextColor(hdc, RGB(120, 255, 140));
    sprintf(buf, "BW Saved: %lu%%", saved_pct);
    TextOut(hdc, 416, 196, buf, lstrlen(buf));
    SetTextColor(hdc, RGB(180, 210, 255));
    sprintf(buf, "CRC32:  %08lX", g_last_crc);
    TextOut(hdc, 416, 214, buf, lstrlen(buf));

    /* Sparkline graph of bytes/frame */
    SetTextColor(hdc, RGB(255, 220, 100));
    lstrcpy(buf, "PAYLOAD SPARKLINE (B)");
    TextOut(hdc, 416, 244, buf, lstrlen(buf));
    draw_bevel(hdc, 416, 262, 626, 344, 1);
    hBr = CreateSolidBrush(RGB(0, 192, 128));
    for (i = 0; i < HIST_LEN; i++) {
        idx = (g_hist_pos + i) % HIST_LEN;
        bh = (int)(((unsigned long)g_hist_bytes[idx] * 76UL) / 24000UL);
        if (bh > 76) bh = 76;
        if (bh < 2 && g_hist_bytes[idx] > 0) bh = 2;
        bx = 420 + i * 4;
        rc.left = bx; rc.right = bx + 3;
        rc.top = 340 - bh; rc.bottom = 340;
        if (bh > 0) FillRect(hdc, &rc, hBr);
    }
    DeleteObject(hBr);

    /* Footer */
    draw_bevel(hdc, 8, 366, 636, 390, 1);
    SetTextColor(hdc, RGB(0, 0, 80));
    TextOut(hdc, 14, 372, g_status, lstrlen(g_status));
    draw_bevel(hdc, 8, 394, 636, 418, 1);
    SetTextColor(hdc, RGB(0, 96, 0));
    TextOut(hdc, 14, 400, g_proto_msg, lstrlen(g_proto_msg));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(ANSI_FIXED_FONT);
        CreateWindow("BUTTON", "Snap", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     10, 38, 52, 22, hWnd, (HMENU)ID_BTN_SNAP, g_hInst, NULL);
        g_hBtnAuto = CreateWindow("BUTTON", "Auto: ON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  66, 38, 72, 22, hWnd, (HMENU)ID_BTN_AUTO, g_hInst, NULL);
        g_hBtnGrid = CreateWindow("BUTTON", "Grid: ON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  142, 38, 70, 22, hWnd, (HMENU)ID_BTN_GRID, g_hInst, NULL);
        CreateWindow("BUTTON", "Self-Test", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     216, 38, 74, 22, hWnd, (HMENU)ID_BTN_TEST, g_hInst, NULL);
        g_hEditHost = CreateWindow("EDIT", g_host_port,
                                   WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                   296, 38, 240, 22, hWnd, (HMENU)ID_EDIT_HOST, g_hInst, NULL);
        CreateWindow("BUTTON", "Send TLS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     542, 38, 92, 22, hWnd, (HMENU)ID_BTN_SEND, g_hInst, NULL);

        g_hPrev = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, CAP_BYTES);
        g_hCurr = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, CAP_BYTES);
        g_hDiff = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, DIFF_CAP);
        init_dib8();
        capture_and_diff();
        SetTimer(hWnd, IDT_SNAP, 850, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_SNAP:
            capture_and_diff();
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_BTN_AUTO:
            g_auto = !g_auto;
            SetWindowText(g_hBtnAuto, g_auto ? "Auto: ON" : "Auto: OFF");
            break;
        case ID_BTN_GRID:
            g_show_grid = !g_show_grid;
            SetWindowText(g_hBtnGrid, g_show_grid ? "Grid: ON" : "Grid: OFF");
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_BTN_TEST:
            run_loopback_test();
            break;
        case ID_BTN_SEND:
            send_frame_tls();
            break;
        }
        return 0;

    case WM_TIMER:
        if (wParam == IDT_SNAP && g_auto) {
            capture_and_diff();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_SNAP);
        if (g_hPrev) GlobalFree(g_hPrev);
        if (g_hCurr) GlobalFree(g_hCurr);
        if (g_hDiff) GlobalFree(g_hDiff);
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

    g_hInst = hInst;
    lstrcpy(g_host_port, "10.0.2.2:5944");
    lstrcpy(g_status, "Ready to capture 16x16 dirty tiles");
    lstrcpy(g_proto_msg, "Proto: VNC92 v1 framed (click Self-Test or Send TLS)");

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Vnc92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Vnc92Class", "VNC92 - Dirty-Tile Desktop Snapshotter",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                        60, 50, 650, 454, NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
