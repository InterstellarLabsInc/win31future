#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "net92.h"
#include "tls92.h"

/*
 * MD92.EXE - Live Markdown GDI Previewer & HTTPS Webhook Publisher
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Split-pane live source editor + styled GDI preview
 *   - Supports # H1, ## H2, ### H3, **bold**, `code`, ```fences```,
 *     - bullets, > blockquotes, --- horizontal rules
 *   - Open/Save .MD/.TXT files
 *   - Optional HTTPS webhook POST via native TLS 1.3 (tls92)
 */

#define ID_EDIT       501
#define ID_BTN_NEW    502
#define ID_BTN_OPEN   503
#define ID_BTN_SAVE   504
#define ID_BTN_POST   505
#define ID_BTN_UP     506
#define ID_BTN_DN     507

#define ID_PD_EDIT    601
#define ID_PD_OK      602
#define ID_PD_CANCEL  603

#define DLG_OPEN      1
#define DLG_SAVE      2
#define DLG_WEBHOOK   3

#define MD_CAP        16384UL
#define REQ_CAP       18432UL

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEdit;
static HWND      g_hDlg;
static HWND      g_hDlgEdit;
static HFONT     g_hFontMono;
static HFONT     g_hFontH1;
static HFONT     g_hFontH2;
static HFONT     g_hFontBody;
static HFONT     g_hFontBold;
static HFONT     g_hFontCode;

static HGLOBAL   g_hSrc;
static HGLOBAL   g_hReq;
static int       g_scroll_y = 0;
static int       g_dlg_mode = 0;
static char      g_file_path[128] = "C:\\TMP\\README92.MD";
static char      g_webhook_url[128] = "https://httpbin.org/post";
static char      g_status[112] = "Ready | Live split-pane GDI Markdown preview";

static const char *g_sample_md =
    "# Windows 3.1 Future Edition\r\n"
    "\r\n"
    "Genuine **1992 Win16** meets native **TLS 1.3** and modern tools.\r\n"
    "\r\n"
    "## Highlights\r\n"
    "- Native `X25519` + `ChaCha20-Poly1305` HTTPS\r\n"
    "- Live **TrueType** Bezier glyph inspector\r\n"
    "- Split-pane `MD92` GDI previewer\r\n"
    "\r\n"
    "> Compiled with Microsoft C 6.0 in DOSBox-X.\r\n"
    "\r\n"
    "---\r\n"
    "\r\n"
    "```c\r\n"
    "tls92_connect(&ctx, send_fn, recv_fn, &tcp, host);\r\n"
    "```\r\n";

static void copy_s(char *dst, const char *src, int n) {
    int i;
    if (n <= 0) return;
    for (i = 0; i < n - 1 && src[i]; i++) dst[i] = src[i];
    dst[i] = '\0';
}

static void draw_inline_runs(HDC hdc, int x, int y, int max_x, const char *line, int base_bold, COLORREF base_col) {
    int i;
    int cx;
    int len;
    int bold;
    int code;
    SIZE sz;
    char seg[256];
    int slen;
    RECT pill;
    HBRUSH br;

    i = 0;
    cx = x;
    len = lstrlen((LPSTR)line);
    bold = base_bold;
    code = 0;

    while (i < len && cx < max_x) {
        if (!code && line[i] == '*' && i + 1 < len && line[i + 1] == '*') {
            bold = !bold;
            i += 2;
            continue;
        }
        if (line[i] == '`') {
            code = !code;
            i++;
            continue;
        }
        slen = 0;
        while (i < len && slen < 250) {
            if (!code && line[i] == '*' && i + 1 < len && line[i + 1] == '*') break;
            if (line[i] == '`') break;
            seg[slen++] = line[i++];
        }
        seg[slen] = '\0';
        if (slen == 0) continue;

        if (code) {
            SelectObject(hdc, g_hFontCode);
            GetTextExtentPoint(hdc, seg, slen, &sz);
            SetRect(&pill, cx - 2, y, cx + sz.cx + 2, y + sz.cy + 1);
            br = CreateSolidBrush(RGB(228, 234, 244));
            FillRect(hdc, &pill, br);
            DeleteObject(br);
            SetTextColor(hdc, RGB(144, 32, 72));
        } else {
            SelectObject(hdc, bold ? g_hFontBold : g_hFontBody);
            GetTextExtentPoint(hdc, seg, slen, &sz);
            SetTextColor(hdc, base_col);
        }
        TextOut(hdc, cx, y, seg, slen);
        cx += sz.cx;
    }
}

static void render_markdown(HDC hdc, int px, int py, int pw, int ph) {
    HRGN rgn;
    RECT r;
    HBRUSH br;
    HPEN pen;
    HPEN oldp;
    char FAR *src;
    char line[256];
    int in_code;
    int y;
    int max_x;
    DWORD pos;
    DWORD len;

    SetRect(&r, px, py, px + pw, py + ph);
    br = CreateSolidBrush(RGB(252, 252, 250));
    FillRect(hdc, &r, br);
    DeleteObject(br);

    rgn = CreateRectRgn(px, py, px + pw, py + ph);
    SelectClipRgn(hdc, rgn);

    src = (char FAR *)GlobalLock(g_hSrc);
    if (!src) {
        SelectClipRgn(hdc, NULL);
        DeleteObject(rgn);
        return;
    }

    SetBkMode(hdc, TRANSPARENT);
    in_code = 0;
    y = py + 12 - g_scroll_y;
    max_x = px + pw - 12;
    pos = 0;
    len = (DWORD)lstrlen(src);

    while (pos <= len) {
        int li;
        li = 0;
        while (pos < len && src[pos] != '\n' && li < 250) {
            if (src[pos] != '\r') line[li++] = src[pos];
            pos++;
        }
        line[li] = '\0';
        if (pos < len && src[pos] == '\n') pos++;
        else if (pos >= len && li == 0) break;

        if (strncmp(line, "```", 3) == 0) {
            in_code = !in_code;
            y += 6;
            continue;
        }
        if (in_code) {
            SetRect(&r, px + 10, y - 1, px + pw - 10, y + 17);
            br = CreateSolidBrush(RGB(34, 42, 56));
            FillRect(hdc, &r, br);
            DeleteObject(br);
            SelectObject(hdc, g_hFontCode);
            SetTextColor(hdc, RGB(164, 240, 192));
            TextOut(hdc, px + 16, y + 1, line, lstrlen((LPSTR)line));
            y += 18;
            continue;
        }

        if (strncmp(line, "---", 3) == 0 && li >= 3) {
            pen = CreatePen(PS_SOLID, 1, RGB(168, 178, 192));
            oldp = (HPEN)SelectObject(hdc, pen);
            MoveTo(hdc, px + 12, y + 8);
            LineTo(hdc, max_x, y + 8);
            SelectObject(hdc, oldp);
            DeleteObject(pen);
            y += 16;
        } else if (strncmp(line, "# ", 2) == 0) {
            SelectObject(hdc, g_hFontH1);
            SetTextColor(hdc, RGB(16, 62, 102));
            TextOut(hdc, px + 12, y, line + 2, lstrlen((LPSTR)(line + 2)));
            y += 28;
            pen = CreatePen(PS_SOLID, 2, RGB(0, 148, 152));
            oldp = (HPEN)SelectObject(hdc, pen);
            MoveTo(hdc, px + 12, y - 4);
            LineTo(hdc, max_x, y - 4);
            SelectObject(hdc, oldp);
            DeleteObject(pen);
        } else if (strncmp(line, "## ", 3) == 0) {
            SelectObject(hdc, g_hFontH2);
            SetTextColor(hdc, RGB(24, 88, 128));
            TextOut(hdc, px + 12, y, line + 3, lstrlen((LPSTR)(line + 3)));
            y += 24;
        } else if (strncmp(line, "### ", 4) == 0) {
            SelectObject(hdc, g_hFontBold);
            SetTextColor(hdc, RGB(36, 72, 104));
            TextOut(hdc, px + 12, y, line + 4, lstrlen((LPSTR)(line + 4)));
            y += 20;
        } else if (strncmp(line, "> ", 2) == 0) {
            SetRect(&r, px + 12, y, px + 16, y + 18);
            br = CreateSolidBrush(RGB(0, 148, 152));
            FillRect(hdc, &r, br);
            DeleteObject(br);
            SetRect(&r, px + 16, y, max_x, y + 18);
            br = CreateSolidBrush(RGB(236, 244, 246));
            FillRect(hdc, &r, br);
            DeleteObject(br);
            draw_inline_runs(hdc, px + 24, y + 2, max_x, line + 2, 0, RGB(44, 72, 84));
            y += 20;
        } else if ((line[0] == '-' || line[0] == '*') && line[1] == ' ') {
            br = CreateSolidBrush(RGB(0, 128, 132));
            SelectObject(hdc, br);
            Ellipse(hdc, px + 16, y + 6, px + 22, y + 12);
            DeleteObject(br);
            draw_inline_runs(hdc, px + 28, y + 1, max_x, line + 2, 0, RGB(32, 36, 44));
            y += 19;
        } else if (li == 0) {
            y += 10;
        } else {
            draw_inline_runs(hdc, px + 12, y + 1, max_x, line, 0, RGB(32, 36, 44));
            y += 18;
        }
    }

    GlobalUnlock(g_hSrc);
    SelectClipRgn(hdc, NULL);
    DeleteObject(rgn);
}

static void sync_from_edit(void) {
    char FAR *src;
    src = (char FAR *)GlobalLock(g_hSrc);
    if (src) {
        GetWindowText(g_hEdit, src, (int)(MD_CAP - 1));
        GlobalUnlock(g_hSrc);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void load_md_file(const char *path) {
    FILE *fp;
    char FAR *src;
    int ch;
    DWORD n;

    fp = fopen(path, "rb");
    if (!fp) {
        wsprintf(g_status, "Open failed: %s", (LPSTR)path);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    src = (char FAR *)GlobalLock(g_hSrc);
    if (src) {
        n = 0;
        while (n < MD_CAP - 2 && (ch = fgetc(fp)) != EOF) {
            if (ch == '\n' && (n == 0 || src[n - 1] != '\r')) {
                src[n++] = '\r';
            }
            src[n++] = (char)ch;
        }
        src[n] = '\0';
        SetWindowText(g_hEdit, src);
        GlobalUnlock(g_hSrc);
    }
    fclose(fp);
    copy_s(g_file_path, path, sizeof(g_file_path));
    g_scroll_y = 0;
    wsprintf(g_status, "Loaded %s", (LPSTR)path);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void save_md_file(const char *path) {
    FILE *fp;
    char FAR *src;
    DWORD i;

    sync_from_edit();
    fp = fopen(path, "wb");
    if (!fp) {
        wsprintf(g_status, "Save failed: %s", (LPSTR)path);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    src = (char FAR *)GlobalLock(g_hSrc);
    if (src) {
        for (i = 0; src[i]; i++) fputc((unsigned char)src[i], fp);
        GlobalUnlock(g_hSrc);
    }
    fclose(fp);
    copy_s(g_file_path, path, sizeof(g_file_path));
    wsprintf(g_status, "Saved %s", (LPSTR)path);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void post_webhook(const char *url) {
    char host[80];
    char path[160];
    const char *p;
    int i;
    int is_tls;
    unsigned int port;
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *src;
    char FAR *req;
    char body[1024];
    int blen;
    char resp[256];
    int got;

    sync_from_edit();
    copy_s(g_webhook_url, url, sizeof(g_webhook_url));

    is_tls = 0;
    port = 80;
    p = url;
    if (strncmp(p, "https://", 8) == 0) { is_tls = 1; port = 443; p += 8; }
    else if (strncmp(p, "http://", 7) == 0) { p += 7; }
    i = 0;
    while (*p && *p != '/' && i < 79) host[i++] = *p++;
    host[i] = '\0';
    copy_s(path, *p == '/' ? p : "/", sizeof(path));

    if (net92_init() != NET92_OK || net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, port, 5000) != NET92_OK) {
        wsprintf(g_status, "Webhook failed (offline/DNS/TCP): %s", (LPSTR)host);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    src = (char FAR *)GlobalLock(g_hSrc);
    req = (char FAR *)GlobalLock(g_hReq);
    blen = 0;
    body[blen++] = '{';
    lstrcpy((LPSTR)(body + blen), "\"markdown\":\"");
    blen += 12;
    if (src) {
        for (i = 0; src[i] && blen < 980; i++) {
            char c;
            c = src[i];
            if (c == '"' || c == '\\') { body[blen++] = '\\'; body[blen++] = c; }
            else if (c == '\r') continue;
            else if (c == '\n') { body[blen++] = '\\'; body[blen++] = 'n'; }
            else body[blen++] = c;
        }
    }
    lstrcpy((LPSTR)(body + blen), "\"}");
    blen += 2;
    body[blen] = '\0';

    wsprintf(req, "POST %s HTTP/1.0\r\nHost: %s\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
             (LPSTR)path, (LPSTR)host, blen);
    lstrcat(req, (LPSTR)body);

    got = 0;
    if (is_tls) {
        tls = NULL;
        if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) == TLS92_OK) {
            unsigned int off;
            unsigned int tlen;
            tlen = (unsigned int)lstrlen(req);
            off = 0;
            while (off < tlen) {
                unsigned int ch;
                unsigned int k;
                ch = tlen - off;
                if (ch > sizeof(resp)) ch = sizeof(resp);
                for (k = 0; k < ch; k++) resp[k] = req[off + k];
                tls92_send(tls, (const unsigned char *)resp, ch);
                off += ch;
            }
            got = tls92_recv(tls, (unsigned char *)resp, sizeof(resp) - 1, 4000);
            tls92_close(tls);
        }
    } else {
        unsigned int off;
        unsigned int tlen;
        tlen = (unsigned int)lstrlen(req);
        off = 0;
        while (off < tlen) {
            unsigned int ch;
            unsigned int k;
            ch = tlen - off;
            if (ch > sizeof(resp)) ch = sizeof(resp);
            for (k = 0; k < ch; k++) resp[k] = req[off + k];
            net92_tcp_send(&tcp, (const unsigned char *)resp, ch);
            off += ch;
        }
        got = net92_tcp_recv(&tcp, (unsigned char *)resp, sizeof(resp) - 1, 4000);
    }
    net92_tcp_close(&tcp);
    if (src) GlobalUnlock(g_hSrc);
    if (req) GlobalUnlock(g_hReq);

    if (got > 0) {
        resp[got] = '\0';
        for (i = 0; resp[i] && resp[i] != '\r' && resp[i] != '\n'; i++);
        resp[i] = '\0';
        wsprintf(g_status, "Webhook reply: %s", (LPSTR)resp);
    } else {
        wsprintf(g_status, "Webhook sent to %s (no reply).", (LPSTR)host);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

LRESULT CALLBACK PathDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    char buf[128];
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC",
                     g_dlg_mode == DLG_WEBHOOK ? "HTTPS Webhook URL:" : "File Path (.MD/.TXT):",
                     WS_CHILD | WS_VISIBLE, 12, 12, 260, 18, hwnd, NULL, g_hInst, NULL);
        g_hDlgEdit = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                  12, 34, 304, 22, hwnd, (HMENU)ID_PD_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     154, 66, 76, 24, hwnd, (HMENU)ID_PD_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
                     240, 66, 76, 24, hwnd, (HMENU)ID_PD_CANCEL, g_hInst, NULL);
        return 0L;
    case WM_COMMAND:
        if (wParam == ID_PD_OK) {
            GetWindowText(g_hDlgEdit, buf, sizeof(buf));
            DestroyWindow(hwnd);
            g_hDlg = NULL;
            if (g_dlg_mode == DLG_OPEN) load_md_file(buf);
            else if (g_dlg_mode == DLG_SAVE) save_md_file(buf);
            else if (g_dlg_mode == DLG_WEBHOOK) post_webhook(buf);
        } else if (wParam == ID_PD_CANCEL) {
            DestroyWindow(hwnd);
            g_hDlg = NULL;
        }
        return 0L;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        g_hDlg = NULL;
        return 0L;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

static void open_path_dlg(int mode) {
    g_dlg_mode = mode;
    if (g_hDlg && IsWindow(g_hDlg)) DestroyWindow(g_hDlg);
    g_hDlg = CreateWindow("Md92DlgClass",
                          mode == DLG_WEBHOOK ? "Publish Webhook" : (mode == DLG_OPEN ? "Open Markdown" : "Save Markdown"),
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                          180, 180, 340, 128, g_hWnd, NULL, g_hInst, NULL);
    if (g_hDlg) {
        SetWindowText(g_hDlgEdit, mode == DLG_WEBHOOK ? g_webhook_url : g_file_path);
        ShowWindow(g_hDlg, SW_SHOW);
        SetFocus(g_hDlgEdit);
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH br;
    int split;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hSrc = GlobalAlloc(GMEM_MOVEABLE, MD_CAP);
        g_hReq = GlobalAlloc(GMEM_MOVEABLE, REQ_CAP);
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        g_hFontCode = CreateFont(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Courier New");
        g_hFontH1 = CreateFont(-22, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontH2 = CreateFont(-17, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontBody = CreateFont(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontBold = CreateFont(-13, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");

        CreateWindow("BUTTON", "New",     WS_CHILD | WS_VISIBLE,   8, 6, 48, 24, hwnd, (HMENU)ID_BTN_NEW,  g_hInst, NULL);
        CreateWindow("BUTTON", "Open",    WS_CHILD | WS_VISIBLE,  60, 6, 52, 24, hwnd, (HMENU)ID_BTN_OPEN, g_hInst, NULL);
        CreateWindow("BUTTON", "Save",    WS_CHILD | WS_VISIBLE, 116, 6, 52, 24, hwnd, (HMENU)ID_BTN_SAVE, g_hInst, NULL);
        CreateWindow("BUTTON", "Webhook", WS_CHILD | WS_VISIBLE, 174, 6, 72, 24, hwnd, (HMENU)ID_BTN_POST, g_hInst, NULL);
        CreateWindow("BUTTON", "Scr Up",  WS_CHILD | WS_VISIBLE, 254, 6, 58, 24, hwnd, (HMENU)ID_BTN_UP,   g_hInst, NULL);
        CreateWindow("BUTTON", "Scr Dn",  WS_CHILD | WS_VISIBLE, 316, 6, 58, 24, hwnd, (HMENU)ID_BTN_DN,   g_hInst, NULL);

        g_hEdit = CreateWindow("EDIT", "",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                               ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                               8, 38, 340, 380, hwnd, (HMENU)ID_EDIT, g_hInst, NULL);
        SendMessage(g_hEdit, WM_SETFONT, (WPARAM)g_hFontMono, TRUE);
        SetWindowText(g_hEdit, (LPSTR)g_sample_md);
        sync_from_edit();
        return 0L;

    case WM_SIZE:
        GetClientRect(hwnd, &rc);
        split = rc.right / 2 - 4;
        if (g_hEdit) {
            MoveWindow(g_hEdit, 6, 36, split - 6, rc.bottom - 62, TRUE);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0L;

    case WM_COMMAND:
        switch (wParam) {
        case ID_EDIT:
            if (HIWORD(lParam) == EN_CHANGE) sync_from_edit();
            break;
        case ID_BTN_NEW:
            SetWindowText(g_hEdit, "# Untitled\r\n\r\nStart writing...\r\n");
            g_scroll_y = 0;
            sync_from_edit();
            break;
        case ID_BTN_OPEN: open_path_dlg(DLG_OPEN); break;
        case ID_BTN_SAVE: open_path_dlg(DLG_SAVE); break;
        case ID_BTN_POST: open_path_dlg(DLG_WEBHOOK); break;
        case ID_BTN_UP:
            g_scroll_y -= 40;
            if (g_scroll_y < 0) g_scroll_y = 0;
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case ID_BTN_DN:
            g_scroll_y += 40;
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        }
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        split = rc.right / 2;

        br = CreateSolidBrush(RGB(214, 222, 230));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        render_markdown(hdc, split + 4, 36, rc.right - split - 10, rc.bottom - 62);

        SetBkMode(hdc, TRANSPARENT);
        SelectObject(hdc, g_hFontBody);
        SetTextColor(hdc, RGB(24, 36, 52));
        TextOut(hdc, 10, rc.bottom - 20, g_status, lstrlen((LPSTR)g_status));
        EndPaint(hwnd, &ps);
        return 0L;

    case WM_DESTROY:
        if (g_hSrc) GlobalFree(g_hSrc);
        if (g_hReq) GlobalFree(g_hReq);
        if (g_hFontCode) DeleteObject(g_hFontCode);
        if (g_hFontH1) DeleteObject(g_hFontH1);
        if (g_hFontH2) DeleteObject(g_hFontH2);
        if (g_hFontBody) DeleteObject(g_hFontBody);
        if (g_hFontBold) DeleteObject(g_hFontBold);
        PostQuitMessage(0);
        return 0L;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    WNDCLASS dc;
    MSG msg;
    HWND hwnd;

    (void)hPrev;
    (void)lpCmd;

    g_hInst = hInst;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Md92Class";
    if (!RegisterClass(&wc)) return 0;

    dc.style = CS_HREDRAW | CS_VREDRAW;
    dc.lpfnWndProc = PathDlgProc;
    dc.cbClsExtra = 0;
    dc.cbWndExtra = 0;
    dc.hInstance = hInst;
    dc.hIcon = NULL;
    dc.hCursor = LoadCursor(NULL, IDC_ARROW);
    dc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    dc.lpszMenuName = NULL;
    dc.lpszClassName = "Md92DlgClass";
    RegisterClass(&dc);

    hwnd = CreateWindow("Md92Class",
                        "MD92 - Markdown GDI Previewer & Publisher",
                        WS_OVERLAPPEDWINDOW,
                        16, 16, 756, 480, NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
