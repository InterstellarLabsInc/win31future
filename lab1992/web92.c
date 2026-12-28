/*
 * web92.c - Windows 3.1 Future Edition HTTP/1.0 Web Browser (WEB92.EXE)
 *
 * Uses clean-room net92 NE2000 TCP/IP + UDP/DNS + HTTP/1.0 library.
 * Zero COM ports, zero external TSRs. Pure ANSI C89 / Microsoft C 6.0.
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"

#define ID_URL      101
#define ID_GO       102
#define ID_HOME     103
#define ID_PING     104
#define ID_EXAMPLE  105
#define ID_STATUS   106
#define ID_VIEW     107

#define RAW_CAP     4608
#define TXT_CAP     6144

static HINSTANCE g_hInst = NULL;
static HWND g_hUrl = NULL;
static HWND g_hView = NULL;
static HWND g_hStat = NULL;
static char g_raw[RAW_CAP];
static HGLOBAL g_hText = NULL;
static int g_busy = 0;

static void set_status(const char *msg)
{
    if (g_hStat) {
        SetWindowText(g_hStat, (LPSTR)msg);
        UpdateWindow(g_hStat);
    }
}

static int ci_starts_with(const char *s, const char *prefix)
{
    int i;
    char a;
    char b;
    for (i = 0; prefix[i]; i++) {
        a = s[i];
        b = prefix[i];
        if (!a) return 0;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

static int parse_url(const char *url, char *host, int host_max, unsigned int *out_port, char *path, int path_max)
{
    const char *p;
    int i;
    unsigned int port;

    if (!url || !url[0]) {
        return 0;
    }
    p = url;
    while (*p == ' ' || *p == '\t') p++;

    if (ci_starts_with(p, "http://")) {
        p += 7;
    } else if (ci_starts_with(p, "https://")) {
        return -1; /* TLS not supported on 1992 Win16 */
    }

    i = 0;
    while (*p && *p != '/' && *p != ':' && *p != '?' && *p != ' ' && i < host_max - 1) {
        host[i++] = *p++;
    }
    host[i] = '\0';
    if (i == 0) {
        return 0;
    }

    port = 80U;
    if (*p == ':') {
        p++;
        port = 0U;
        while (*p >= '0' && *p <= '9') {
            port = port * 10U + (unsigned int)(*p - '0');
            p++;
        }
        if (port == 0U) {
            port = 80U;
        }
    }
    *out_port = port;

    i = 0;
    if (*p == '/') {
        while (*p && *p != ' ' && i < path_max - 1) {
            path[i++] = *p++;
        }
        path[i] = '\0';
    } else {
        path[0] = '/';
        path[1] = '\0';
    }
    return 1;
}

static void append_ch(char far *dst, int *io_pos, int max_len, char ch)
{
    if (*io_pos < max_len - 1) {
        dst[(*io_pos)++] = ch;
    }
}

static void append_str(char far *dst, int *io_pos, int max_len, const char *s)
{
    int i;
    for (i = 0; s[i]; i++) {
        append_ch(dst, io_pos, max_len, s[i]);
    }
}

/* Strip basic HTML tags into crisp CRLF plain text for Win 3.1 viewer. */
static void render_html(HWND hWnd, const char *raw, int raw_len, char far *out, int out_max)
{
    int i;
    int pos;
    int in_tag;
    int in_pre;
    int in_skip;
    int in_title;
    int in_link;
    int last_space;
    int last_nl;
    char tag[128];
    int tlen;
    char title[80];
    int title_len;
    char href[128];
    char ent[12];
    int elen;
    char ch;
    int is_close;
    const char *tp;
    const char *hp;
    int hi;

    pos = 0;
    in_tag = 0;
    in_pre = 0;
    in_skip = 0;
    in_title = 0;
    in_link = 0;
    last_space = 1;
    last_nl = 1;
    tlen = 0;
    title[0] = '\0';
    title_len = 0;
    href[0] = '\0';

    /* Quick plain-text pass if content does not contain '<' */
    {
        int has_lt;
        has_lt = 0;
        for (i = 0; i < raw_len; i++) {
            if (raw[i] == '<') {
                has_lt = 1;
                break;
            }
        }
        if (!has_lt) {
            for (i = 0; i < raw_len && pos < out_max - 2; i++) {
                ch = raw[i];
                if (ch == '\n' && (i == 0 || raw[i - 1] != '\r')) {
                    append_ch(out, &pos, out_max, '\r');
                }
                append_ch(out, &pos, out_max, ch);
            }
            out[pos] = '\0';
            SetWindowText(hWnd, "Web92 - HTTP/1.0 Browser");
            return;
        }
    }

    for (i = 0; i < raw_len && pos < out_max - 4; i++) {
        ch = raw[i];
        if (in_tag) {
            if (ch == '>') {
                tag[tlen] = '\0';
                in_tag = 0;
                tp = tag;
                while (*tp == ' ' || *tp == '\t') tp++;
                is_close = 0;
                if (*tp == '/') {
                    is_close = 1;
                    tp++;
                }

                if (ci_starts_with(tp, "title")) {
                    in_title = !is_close;
                } else if (ci_starts_with(tp, "script") || ci_starts_with(tp, "style")) {
                    in_skip = !is_close;
                } else if (ci_starts_with(tp, "pre")) {
                    in_pre = !is_close;
                    if (!last_nl) {
                        append_str(out, &pos, out_max, "\r\n");
                        last_nl = 1;
                    }
                } else if (ci_starts_with(tp, "br")) {
                    append_str(out, &pos, out_max, "\r\n");
                    last_nl = 1;
                    last_space = 1;
                } else if (ci_starts_with(tp, "hr")) {
                    if (!last_nl) append_str(out, &pos, out_max, "\r\n");
                    append_str(out, &pos, out_max, "----------------------------------------\r\n");
                    last_nl = 1;
                    last_space = 1;
                } else if (ci_starts_with(tp, "h1") || ci_starts_with(tp, "h2") ||
                           ci_starts_with(tp, "h3")) {
                    if (!last_nl) append_str(out, &pos, out_max, "\r\n");
                    if (!is_close) {
                        append_str(out, &pos, out_max, "\r\n=== ");
                    } else {
                        append_str(out, &pos, out_max, " ===\r\n");
                        last_nl = 1;
                    }
                    last_space = 1;
                } else if (ci_starts_with(tp, "p") &&
                           (tp[1] == '\0' || tp[1] == ' ')) {
                    if (!last_nl) append_str(out, &pos, out_max, "\r\n");
                    append_str(out, &pos, out_max, "\r\n");
                    last_nl = 1;
                    last_space = 1;
                } else if (ci_starts_with(tp, "div") || ci_starts_with(tp, "tr")) {
                    if (!last_nl) append_str(out, &pos, out_max, "\r\n");
                    last_nl = 1;
                    last_space = 1;
                } else if (ci_starts_with(tp, "li") &&
                           (tp[2] == '\0' || tp[2] == ' ')) {
                    if (!is_close) {
                        if (!last_nl) append_str(out, &pos, out_max, "\r\n");
                        append_str(out, &pos, out_max, " * ");
                        last_nl = 0;
                        last_space = 1;
                    }
                } else if (ci_starts_with(tp, "a ") && !is_close) {
                    in_link = 1;
                    href[0] = '\0';
                    hp = tp + 2;
                    while (*hp) {
                        if (ci_starts_with(hp, "href=")) {
                            hp += 5;
                            if (*hp == '"' || *hp == '\'') hp++;
                            hi = 0;
                            while (*hp && *hp != '"' && *hp != '\'' && *hp != ' ' &&
                                   hi < (int)sizeof(href) - 1) {
                                href[hi++] = *hp++;
                            }
                            href[hi] = '\0';
                            break;
                        }
                        hp++;
                    }
                } else if (ci_starts_with(tp, "a") && is_close && in_link) {
                    in_link = 0;
                    if (href[0]) {
                        append_str(out, &pos, out_max, " [");
                        append_str(out, &pos, out_max, href);
                        append_str(out, &pos, out_max, "]");
                        last_nl = 0;
                        last_space = 0;
                    }
                }
            } else if (tlen < (int)sizeof(tag) - 1) {
                tag[tlen++] = ch;
            }
            continue;
        }

        if (ch == '<') {
            in_tag = 1;
            tlen = 0;
            continue;
        }
        if (in_skip) {
            continue;
        }
        if (in_title) {
            if (title_len < (int)sizeof(title) - 1 && ch >= 32 && ch <= 126) {
                title[title_len++] = ch;
                title[title_len] = '\0';
            }
            continue;
        }

        if (ch == '&') {
            elen = 0;
            while (i + 1 + elen < raw_len && elen < 10) {
                char ec;
                ec = raw[i + 1 + elen];
                if (ec == ';') {
                    ent[elen] = '\0';
                    i += elen + 1;
                    if (ci_starts_with(ent, "amp")) ch = '&';
                    else if (ci_starts_with(ent, "lt")) ch = '<';
                    else if (ci_starts_with(ent, "gt")) ch = '>';
                    else if (ci_starts_with(ent, "quot")) ch = '"';
                    else if (ci_starts_with(ent, "nbsp")) ch = ' ';
                    else if (ci_starts_with(ent, "#39")) ch = '\'';
                    else ch = '?';
                    break;
                }
                ent[elen++] = ec;
            }
        }

        if (in_pre) {
            if (ch == '\n') {
                append_str(out, &pos, out_max, "\r\n");
                last_nl = 1;
            } else if (ch != '\r') {
                append_ch(out, &pos, out_max, ch);
                last_nl = 0;
            }
        } else {
            if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ') {
                if (!last_space && !last_nl) {
                    append_ch(out, &pos, out_max, ' ');
                    last_space = 1;
                }
            } else if ((unsigned char)ch >= 32 && (unsigned char)ch <= 126) {
                append_ch(out, &pos, out_max, ch);
                last_space = 0;
                last_nl = 0;
            }
        }
    }

    out[pos] = '\0';
    if (title[0]) {
        char cap[112];
        sprintf(cap, "Web92 - %.70s", title);
        SetWindowText(hWnd, (LPSTR)cap);
    } else {
        SetWindowText(hWnd, "Web92 - HTTP/1.0 Browser");
    }
}

static void navigate_url(HWND hWnd, const char *url)
{
    char host[96];
    char path[128];
    char host_hdr[112];
    char msg[160];
    unsigned int port;
    unsigned char ip[4];
    int pr;
    int rc;
    int status;
    char far *txt;
    HCURSOR old_cur;

    if (g_busy) return;
    g_busy = 1;

    SetWindowText(g_hUrl, (LPSTR)url);
    pr = parse_url(url, host, sizeof(host), &port, path, sizeof(path));
    if (pr == -1) {
        set_status("HTTPS/TLS is not supported in 1992 Win16. Use http://");
        g_busy = 0;
        return;
    }
    if (pr <= 0) {
        set_status("Invalid URL. Example: http://10.0.2.2:8080/");
        g_busy = 0;
        return;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    sprintf(msg, "Resolving %.60s...", host);
    set_status(msg);

    rc = net92_dns(host, ip);
    if (rc != NET92_OK) {
        sprintf(msg, "DNS error: %s", net92_last_err());
        set_status(msg);
        SetWindowText(g_hView, (LPSTR)msg);
        SetCursor(old_cur);
        g_busy = 0;
        return;
    }

    if (port == 80U) {
        sprintf(host_hdr, "%s", host);
    } else {
        sprintf(host_hdr, "%s:%u", host, port);
    }
    sprintf(msg, "HTTP GET %u.%u.%u.%u:%u%.40s ...", ip[0], ip[1], ip[2], ip[3], port, path);
    set_status(msg);

    txt = (char far *)GlobalLock(g_hText);
    if (!txt) {
        set_status("Out of global memory");
        SetCursor(old_cur);
        g_busy = 0;
        return;
    }

    status = 0;
    rc = net92_http_req("GET", ip, port, host_hdr, path, NULL, g_raw, RAW_CAP, &status);
    if (rc < 0) {
        sprintf(msg, "HTTP failed (%d): %s", rc, net92_last_err());
        set_status(msg);
        SetWindowText(g_hView, (LPSTR)msg);
    } else {
        render_html(hWnd, g_raw, rc, txt, TXT_CAP);
        SetWindowText(g_hView, (LPSTR)txt);
        sprintf(msg, "HTTP %d | %d bytes | %u.%u.%u.%u:%u%s",
                status, rc, ip[0], ip[1], ip[2], ip[3], port, path);
        set_status(msg);
    }

    GlobalUnlock(g_hText);
    SetCursor(old_cur);
    g_busy = 0;
}

static void layout_controls(HWND hWnd)
{
    RECT rc;
    int w;
    int h;
    int url_w;

    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    url_w = w - 266;
    if (url_w < 80) url_w = 80;

    MoveWindow(g_hUrl, 4, 5, url_w, 22, TRUE);
    MoveWindow(GetDlgItem(hWnd, ID_GO), url_w + 8, 4, 34, 24, TRUE);
    MoveWindow(GetDlgItem(hWnd, ID_HOME), url_w + 45, 4, 46, 24, TRUE);
    MoveWindow(GetDlgItem(hWnd, ID_STATUS), url_w + 94, 4, 50, 24, TRUE);
    MoveWindow(GetDlgItem(hWnd, ID_PING), url_w + 147, 4, 42, 24, TRUE);
    MoveWindow(GetDlgItem(hWnd, ID_EXAMPLE), url_w + 192, 4, 68, 24, TRUE);
    MoveWindow(g_hView, 4, 32, w - 8, (h > 60) ? (h - 56) : 20, TRUE);
    MoveWindow(g_hStat, 4, h - 20, w - 8, 18, TRUE);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char url[220];
    HFONT hFont;
    PAINTSTRUCT ps;
    RECT rc;
    HBRUSH hBr;

    switch (msg) {
    case WM_CREATE:
        g_hText = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, TXT_CAP);
        hFont = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        g_hUrl = CreateWindow("EDIT", "http://10.0.2.2:8080/",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                              4, 5, 250, 22, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Go", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     258, 4, 34, 24, hWnd, (HMENU)ID_GO, g_hInst, NULL);
        CreateWindow("BUTTON", "Home", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     295, 4, 46, 24, hWnd, (HMENU)ID_HOME, g_hInst, NULL);
        CreateWindow("BUTTON", "Status", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     344, 4, 50, 24, hWnd, (HMENU)ID_STATUS, g_hInst, NULL);
        CreateWindow("BUTTON", "Ping", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     397, 4, 42, 24, hWnd, (HMENU)ID_PING, g_hInst, NULL);
        CreateWindow("BUTTON", "Example", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     442, 4, 68, 24, hWnd, (HMENU)ID_EXAMPLE, g_hInst, NULL);

        g_hView = CreateWindow("EDIT",
                               "Windows 3.1 Future Edition - Web92 HTTP/1.0 Browser\r\n"
                               "-------------------------------------------------\r\n"
                               "NE2000 ISA Ethernet (0x300) + libslirp TCP/IP\r\n"
                               "Guest IP: 10.0.2.15  Gateway: 10.0.2.2  DNS: 10.0.2.3\r\n\r\n"
                               "Click Home, Status, Ping, or Example to browse!\r\n",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                               ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                               4, 32, 508, 260, hWnd, (HMENU)ID_VIEW, g_hInst, NULL);
        g_hStat = CreateWindow("STATIC", "NE2000 Ready (click Home to connect to 10.0.2.2:8080)",
                               WS_CHILD | WS_VISIBLE | SS_LEFT,
                               4, 296, 508, 18, hWnd, NULL, g_hInst, NULL);

        SendMessage(g_hUrl, WM_SETFONT, (WPARAM)hFont, FALSE);
        SendMessage(g_hView, WM_SETFONT, (WPARAM)hFont, FALSE);
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_PAINT:
        BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        hBr = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(ps.hdc, &rc, hBr);
        DeleteObject(hBr);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_GO:
            GetWindowText(g_hUrl, (LPSTR)url, sizeof(url));
            navigate_url(hWnd, url);
            return 0;
        case ID_HOME:
            navigate_url(hWnd, "http://10.0.2.2:8080/");
            return 0;
        case ID_STATUS:
            navigate_url(hWnd, "http://10.0.2.2:8080/status");
            return 0;
        case ID_PING:
            navigate_url(hWnd, "http://10.0.2.2:8080/ping");
            return 0;
        case ID_EXAMPLE:
            navigate_url(hWnd, "http://example.com/");
            return 0;
        }
        break;

    case WM_DESTROY:
        if (g_hText) GlobalFree(g_hText);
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
    (void)lpCmd;

    g_hInst = hInst;
    if (!hPrev) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "Web92Class";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("Web92Class", "Web92 - HTTP/1.0 Browser",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 540, 360,
                        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetFocus() == g_hUrl) {
            SendMessage(hWnd, WM_COMMAND, ID_GO, 0L);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
