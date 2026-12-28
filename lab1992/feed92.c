#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * FEED92.EXE - Bluesky & Mastodon Public JSON Feed Browser for Windows 3.1
 *
 * Fetches public feeds directly over NE2000 + net92 + native TLS 1.3:
 *   - Bluesky:  https://public.api.bsky.app/xrpc/app.bsky.feed.getAuthorFeed
 *   - Mastodon: https://mastodon.social/api/v1/timelines/public?limit=8
 * Strips HTML tags and decodes JSON UTF-8 / entities for crisp Win16 reading.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#define ID_ACTOR       401
#define ID_BSKY        402
#define ID_MASTODON    403
#define ID_COPY        404
#define ID_LIST        405
#define ID_DETAIL      406

#define RAW_CAP        32768UL
#define BODY_CAP       28672UL
#define REQ_CAP        1024UL
#define MAX_POSTS      12
#define LOG_PATH       "C:\\LOGS\\FEED92.LOG"

typedef struct {
    char author[48];
    char body[260];
    char stamp[28];
} FEED_POST;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hActor;
static HWND      g_hList;
static HWND      g_hDetail;
static HFONT     g_hFontUI;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hReq;

static FEED_POST g_posts[MAX_POSTS];
static int       g_post_cnt = 0;
static char      g_near[512];
static char      g_status[144];
static char      g_src_label[48];
static int       g_busy = 0;
static int       g_net_ready = 0;
static int       g_last_http = 0;
static int       g_auto_mode = 0;

static char to_lower_ch(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int far_ieq_n(const char FAR *a, const char *b, unsigned int n)
{
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (to_lower_ch(a[i]) != to_lower_ch(b[i])) return 0;
        if (a[i] == 0) return 1;
    }
    return 1;
}

static void far_append(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s)
{
    unsigned int i;
    i = 0;
    while (s[i] && *pos + 1 < cap) {
        dst[*pos] = s[i];
        (*pos)++;
        i++;
    }
    if (*pos < cap) dst[*pos] = 0;
}

static void log_line(const char *msg)
{
    HFILE hf;
    hf = _lopen(LOG_PATH, OF_WRITE);
    if (hf == HFILE_ERROR) hf = _lcreat(LOG_PATH, 0);
    else _llseek(hf, 0L, 2);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, msg, (UINT)lstrlen(msg));
        _lwrite(hf, "\r\n", 2);
        _lclose(hf);
    }
}

static void pump_ui(void)
{
    MSG msg;
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

static void set_status(const char *s)
{
    lstrcpyn(g_status, s, sizeof(g_status));
    InvalidateRect(g_hWnd, NULL, FALSE);
    UpdateWindow(g_hWnd);
    pump_ui();
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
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

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    pump_ui();
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static unsigned long find_hdr_end(const char FAR *raw, unsigned long len, unsigned long *skip)
{
    unsigned long i;
    for (i = 0; i + 3 < len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            *skip = 4;
            return i;
        }
    }
    for (i = 0; i + 1 < len; i++) {
        if (raw[i] == '\n' && raw[i + 1] == '\n') {
            *skip = 2;
            return i;
        }
    }
    *skip = 0;
    return len;
}

static int parse_status(const char FAR *raw, unsigned long hdr_end)
{
    unsigned long i;
    int code;
    i = 0;
    while (i < hdr_end && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') i++;
    while (i < hdr_end && raw[i] == ' ') i++;
    code = 0;
    while (i < hdr_end && raw[i] >= '0' && raw[i] <= '9') {
        code = code * 10 + (raw[i] - '0');
        i++;
    }
    return code;
}

static int is_chunked(const char FAR *raw, unsigned long hdr_end)
{
    unsigned long ls;
    unsigned long i;
    unsigned long v;
    ls = 0;
    while (ls < hdr_end) {
        if (ls + 18 <= hdr_end && far_ieq_n(raw + ls, "transfer-encoding:", 18)) {
            v = ls + 18;
            while (v < hdr_end && raw[v] != '\r' && raw[v] != '\n') {
                if (v + 7 <= hdr_end && far_ieq_n(raw + v, "chunked", 7)) return 1;
                v++;
            }
        }
        i = ls;
        while (i < hdr_end && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static unsigned long decode_chunked(const char FAR *src, unsigned long slen,
                                    char FAR *dst, unsigned long dcap)
{
    unsigned long p;
    unsigned long out;
    unsigned long csz;
    unsigned long i;
    int d;
    p = 0;
    out = 0;
    while (p < slen) {
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) p++;
        if (p >= slen) break;
        d = hex_val(src[p]);
        if (d < 0) break;
        csz = 0;
        while (p < slen) {
            d = hex_val(src[p]);
            if (d < 0) break;
            csz = (csz << 4) | (unsigned long)d;
            p++;
        }
        while (p < slen && src[p] != '\n') p++;
        if (p < slen) p++;
        if (csz == 0) break;
        for (i = 0; i < csz && p < slen; i++, p++) {
            if (out + 1 < dcap) dst[out++] = src[p];
        }
        if (p < slen && src[p] == '\r') p++;
        if (p < slen && src[p] == '\n') p++;
    }
    dst[out] = 0;
    return out;
}

static int https_get(const char *host, const char *path,
                     char FAR *body, unsigned long body_cap, unsigned long *out_len)
{
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *raw;
    char FAR *req;
    unsigned long rlen;
    unsigned long raw_len;
    unsigned long hdr_end;
    unsigned long skip;
    unsigned long i;
    unsigned long blen;
    unsigned long start;
    unsigned int chunk;
    unsigned int sent;
    int r;

    *out_len = 0;
    body[0] = 0;
    g_last_http = 0;

    if (!g_net_ready) {
        if (net92_init() != NET92_OK) return -1;
        g_net_ready = 1;
    }
    if (net92_dns(host, ip) != NET92_OK) return -2;
    if (net92_tcp_connect(&tcp, ip, 443, 8000) != NET92_OK) return -3;
    tls = NULL;
    r = tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        return -4;
    }

    req = (char FAR *)GlobalLock(g_hReq);
    raw = (char FAR *)GlobalLock(g_hRaw);
    if (!req || !raw) {
        if (req) GlobalUnlock(g_hReq);
        if (raw) GlobalUnlock(g_hRaw);
        tls92_close(tls);
        net92_tcp_close(&tcp);
        return -5;
    }

    rlen = 0;
    req[0] = 0;
    far_append(req, &rlen, REQ_CAP, "GET ");
    far_append(req, &rlen, REQ_CAP, path);
    far_append(req, &rlen, REQ_CAP, " HTTP/1.1\r\nHost: ");
    far_append(req, &rlen, REQ_CAP, host);
    far_append(req, &rlen, REQ_CAP, "\r\nUser-Agent: FEED92-Win31/1.0\r\nAccept-Encoding: identity\r\nAccept: application/json\r\nConnection: close\r\n\r\n");

    sent = 0;
    while (sent < (unsigned int)rlen) {
        chunk = (unsigned int)rlen - sent;
        if (chunk > sizeof(g_near)) chunk = sizeof(g_near);
        for (i = 0; i < (unsigned long)chunk; i++) g_near[i] = req[sent + i];
        r = tls92_send(tls, (const unsigned char *)g_near, chunk);
        if (r < 0) break;
        sent += (unsigned int)r;
    }

    raw_len = 0;
    start = GetTickCount();
    while (raw_len + 1 < RAW_CAP && (unsigned long)(GetTickCount() - start) < 12000UL) {
        r = tls92_recv(tls, (unsigned char *)g_near, sizeof(g_near), 3000);
        if (r > 0) {
            for (i = 0; i < (unsigned long)r && raw_len + 1 < RAW_CAP; i++) raw[raw_len++] = g_near[i];
            raw[raw_len] = 0;
            start = GetTickCount();
        } else {
            break;
        }
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);

    hdr_end = find_hdr_end(raw, raw_len, &skip);
    g_last_http = parse_status(raw, hdr_end);
    if (skip == 0) {
        GlobalUnlock(g_hReq);
        GlobalUnlock(g_hRaw);
        return -6;
    }

    if (is_chunked(raw, hdr_end)) {
        blen = decode_chunked(raw + hdr_end + skip, raw_len - (hdr_end + skip), body, body_cap);
    } else {
        blen = 0;
        for (i = hdr_end + skip; i < raw_len && blen + 1 < body_cap; i++) body[blen++] = raw[i];
        body[blen] = 0;
    }
    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    *out_len = blen;
    return g_last_http == 200 ? 0 : -7;
}

static void strip_html_entities(char *s)
{
    int i;
    int j;
    int in_tag;
    i = 0;
    j = 0;
    in_tag = 0;
    while (s[i]) {
        if (s[i] == '<') {
            in_tag = 1;
            if (j > 0 && s[j - 1] != ' ') s[j++] = ' ';
            i++;
            continue;
        }
        if (s[i] == '>') {
            in_tag = 0;
            i++;
            continue;
        }
        if (!in_tag) {
            if (s[i] == '&') {
                if (s[i + 1] == 'a' && s[i + 2] == 'm' && s[i + 3] == 'p' && s[i + 4] == ';') {
                    s[j++] = '&'; i += 5; continue;
                } else if (s[i + 1] == 'l' && s[i + 2] == 't' && s[i + 3] == ';') {
                    s[j++] = '<'; i += 4; continue;
                } else if (s[i + 1] == 'g' && s[i + 2] == 't' && s[i + 3] == ';') {
                    s[j++] = '>'; i += 4; continue;
                } else if (s[i + 1] == 'q' && s[i + 2] == 'u' && s[i + 3] == 'o' && s[i + 4] == 't' && s[i + 5] == ';') {
                    s[j++] = '"'; i += 6; continue;
                } else if (s[i + 1] == '#' && s[i + 2] == '3' && s[i + 3] == '9' && s[i + 4] == ';') {
                    s[j++] = '\''; i += 5; continue;
                }
            }
            s[j++] = s[i];
        }
        i++;
    }
    s[j] = 0;
}

static unsigned long decode_json_near(const char FAR *j, unsigned long len, unsigned long p, char *out, int omax)
{
    int o;
    unsigned char b;
    o = 0;
    while (p < len && j[p] != '"') {
        b = (unsigned char)j[p++];
        if (b == '\\' && p < len) {
            char e;
            e = j[p++];
            if (e == 'n' || e == 'r') {
                if (o < omax - 1) out[o++] = ' ';
            } else if (e == 'u' && p + 4 <= len) {
                p += 4;
                if (o < omax - 1) out[o++] = '?';
            } else {
                if (o < omax - 1) out[o++] = e;
            }
        } else if (b >= 0x20 && b <= 0x7E) {
            if (o < omax - 1) out[o++] = (char)b;
        } else if (b >= 0xC0) {
            if (o < omax - 1) out[o++] = '?';
        }
    }
    out[o] = 0;
    if (p < len && j[p] == '"') p++;
    return p;
}

static int find_next_key_str(const char FAR *j, unsigned long len, unsigned long *cursor,
                             const char *key, char *out, int omax)
{
    unsigned long p;
    unsigned int klen;
    klen = (unsigned int)lstrlen(key);
    for (p = *cursor; p + klen + 3 < len; p++) {
        if (j[p] == '"' && far_ieq_n(j + p + 1, key, klen) && j[p + 1 + klen] == '"') {
            p += 2 + klen;
            while (p < len && (j[p] == ' ' || j[p] == '\t' || j[p] == ':')) p++;
            if (p < len && j[p] == '"') {
                *cursor = decode_json_near(j, len, p + 1, out, omax);
                return 1;
            }
        }
    }
    return 0;
}

static void populate_ui(void)
{
    int i;
    char line[128];
    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    for (i = 0; i < g_post_cnt; i++) {
        wsprintf(line, "@%s: %s", (LPSTR)(g_posts[i].author), (LPSTR)(g_posts[i].body));
        if (lstrlen(line) > 84) { line[81] = '.'; line[82] = '.'; line[83] = '.'; line[84] = 0; }
        SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)line);
    }
    if (g_post_cnt > 0) {
        SendMessage(g_hList, LB_SETCURSEL, 0, 0L);
        wsprintf(g_near, "Author: @%s\r\nTime  : %s\r\nSource: %s\r\n\r\n%s",
                 (LPSTR)(g_posts[0].author), (LPSTR)(g_posts[0].stamp), (LPSTR)(g_src_label), (LPSTR)(g_posts[0].body));
        SetWindowText(g_hDetail, g_near);
    } else {
        SetWindowText(g_hDetail, "No posts parsed from feed response.");
    }
}

static void fetch_bluesky(void)
{
    char actor[96];
    char path[180];
    char FAR *body;
    unsigned long blen;
    unsigned long cur;
    int r;

    if (g_busy) return;
    g_busy = 1;
    GetWindowText(g_hActor, actor, sizeof(actor));
    if (!actor[0]) lstrcpy(actor, "bsky.app");
    wsprintf(path, "/xrpc/app.bsky.feed.getAuthorFeed?actor=%s&limit=8", (LPSTR)(actor));
    lstrcpy(g_src_label, "Bluesky (public.api.bsky.app)");
    set_status("TLS 1.3 GET public.api.bsky.app ...");

    body = (char FAR *)GlobalLock(g_hBody);
    if (!body) { g_busy = 0; return; }
    r = https_get("public.api.bsky.app", path, body, BODY_CAP, &blen);
    if (r != 0) {
        GlobalUnlock(g_hBody);
        wsprintf(g_near, "Bluesky fetch failed (HTTP %d, err %d).", g_last_http, r);
        set_status(g_near);
        log_line(g_near);
        g_busy = 0;
        return;
    }

    g_post_cnt = 0;
    cur = 0;
    while (g_post_cnt < MAX_POSTS) {
        if (!find_next_key_str(body, blen, &cur, "handle", g_posts[g_post_cnt].author, sizeof(g_posts[0].author))) break;
        if (!find_next_key_str(body, blen, &cur, "text", g_posts[g_post_cnt].body, sizeof(g_posts[0].body))) break;
        find_next_key_str(body, blen, &cur, "createdAt", g_posts[g_post_cnt].stamp, sizeof(g_posts[0].stamp));
        g_post_cnt++;
    }
    GlobalUnlock(g_hBody);
    populate_ui();
    wsprintf(g_near, "Loaded %d Bluesky posts (%lu bytes JSON).", g_post_cnt, blen);
    set_status(g_near);
    wsprintf(g_near, "FEED92_BSKY_OK POSTS=%d BYTES=%lu", g_post_cnt, blen);
    log_line(g_near);
    g_busy = 0;
}

static void fetch_mastodon(void)
{
    char FAR *body;
    unsigned long blen;
    unsigned long cur;
    int r;

    if (g_busy) return;
    g_busy = 1;
    lstrcpy(g_src_label, "Mastodon (mastodon.social)");
    set_status("TLS 1.3 GET mastodon.social/api/v1/timelines/public ...");

    body = (char FAR *)GlobalLock(g_hBody);
    if (!body) { g_busy = 0; return; }
    r = https_get("mastodon.social", "/api/v1/timelines/public?limit=8", body, BODY_CAP, &blen);
    if (r != 0) {
        GlobalUnlock(g_hBody);
        wsprintf(g_near, "Mastodon fetch failed (HTTP %d, err %d).", g_last_http, r);
        set_status(g_near);
        log_line(g_near);
        g_busy = 0;
        return;
    }

    g_post_cnt = 0;
    cur = 0;
    while (g_post_cnt < MAX_POSTS) {
        if (!find_next_key_str(body, blen, &cur, "created_at", g_posts[g_post_cnt].stamp, sizeof(g_posts[0].stamp))) break;
        if (!find_next_key_str(body, blen, &cur, "content", g_posts[g_post_cnt].body, sizeof(g_posts[0].body))) break;
        strip_html_entities(g_posts[g_post_cnt].body);
        find_next_key_str(body, blen, &cur, "acct", g_posts[g_post_cnt].author, sizeof(g_posts[0].author));
        if (g_posts[g_post_cnt].body[0]) g_post_cnt++;
    }
    GlobalUnlock(g_hBody);
    populate_ui();
    wsprintf(g_near, "Loaded %d Mastodon posts (%lu bytes JSON).", g_post_cnt, blen);
    set_status(g_near);
    wsprintf(g_near, "FEED92_MAST_OK POSTS=%d BYTES=%lu", g_post_cnt, blen);
    log_line(g_near);
    g_busy = 0;
}

static void paint_ui(HDC hdc, const RECT *rc)
{
    HBRUSH hBr;
    RECT bar;
    HFONT hOld;

    hBr = CreateSolidBrush(RGB(236, 240, 246));
    FillRect(hdc, rc, hBr);
    DeleteObject(hBr);

    bar.left = 0; bar.top = 0; bar.right = rc->right; bar.bottom = 40;
    hBr = CreateSolidBrush(RGB(0, 110, 205));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);

    hOld = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 12, 11, "FEED92  -  Bluesky & Mastodon Public JSON Feed Browser  (TLS 1.3)", 65);

    bar.left = 0; bar.top = rc->bottom - 24; bar.right = rc->right; bar.bottom = rc->bottom;
    hBr = CreateSolidBrush(RGB(210, 218, 228));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(20, 26, 36));
    TextOut(hdc, 10, rc->bottom - 19, g_status, lstrlen(g_status));
    SelectObject(hdc, hOld);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    int sel;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(SYSTEM_FONT);
        g_hRaw  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, RAW_CAP);
        g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, BODY_CAP);
        g_hReq  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, REQ_CAP);

        g_hActor = CreateWindow("EDIT", "bsky.app",
                                WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                10, 48, 190, 24, hWnd, (HMENU)ID_ACTOR, g_hInst, NULL);
        CreateWindow("BUTTON", "Load Bluesky", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     208, 47, 104, 26, hWnd, (HMENU)ID_BSKY, g_hInst, NULL);
        CreateWindow("BUTTON", "Load Mastodon", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     318, 47, 118, 26, hWnd, (HMENU)ID_MASTODON, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy Post", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     444, 47, 92, 26, hWnd, (HMENU)ID_COPY, g_hInst, NULL);

        g_hList = CreateWindow("LISTBOX", "",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                               10, 82, 700, 210, hWnd, (HMENU)ID_LIST, g_hInst, NULL);
        g_hDetail = CreateWindow("EDIT",
                                 "Choose 'Load Bluesky' or 'Load Mastodon' to browse live 2026 public JSON feeds over TLS 1.3.",
                                 WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                                 ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                 10, 300, 700, 150, hWnd, (HMENU)ID_DETAIL, g_hInst, NULL);
        set_status("Ready. Bluesky handle editable above; Mastodon fetches public timeline.");
        if (g_auto_mode) SetTimer(hWnd, 1, 250, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == 1) {
            KillTimer(hWnd, 1);
            fetch_bluesky();
            if (g_auto_mode) PostMessage(hWnd, WM_CLOSE, 0, 0L);
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BSKY: fetch_bluesky(); break;
        case ID_MASTODON: fetch_mastodon(); break;
        case ID_LIST:
            if (HIWORD(lParam) == LBN_SELCHANGE) {
                sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
                if (sel >= 0 && sel < g_post_cnt) {
                    wsprintf(g_near, "Author: @%s\r\nTime  : %s\r\nSource: %s\r\n\r\n%s",
                             (LPSTR)(g_posts[sel].author), (LPSTR)(g_posts[sel].stamp), (LPSTR)(g_src_label), (LPSTR)(g_posts[sel].body));
                    SetWindowText(g_hDetail, g_near);
                }
            }
            break;
        case ID_COPY:
            {
                int len;
                HGLOBAL hg;
                LPSTR p;
                len = (int)SendMessage(g_hDetail, WM_GETTEXTLENGTH, 0, 0L);
                if (len > 0) {
                    hg = GlobalAlloc(GMEM_MOVEABLE, (DWORD)(len + 1));
                    if (hg) {
                        p = (LPSTR)GlobalLock(hg);
                        if (p) {
                            SendMessage(g_hDetail, WM_GETTEXT, (WPARAM)(len + 1), (LPARAM)p);
                            GlobalUnlock(hg);
                            if (OpenClipboard(hWnd)) {
                                EmptyClipboard();
                                SetClipboardData(CF_TEXT, hg);
                                CloseClipboard();
                                set_status("Post copied to clipboard.");
                            } else {
                                GlobalFree(hg);
                            }
                        } else {
                            GlobalFree(hg);
                        }
                    }
                }
            }
            break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_ui(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        if (g_hRaw)  GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hReq)  GlobalFree(g_hReq);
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

    g_hInst = hInst;
    if (lpCmd && (lpCmd[0] == 'A' || lpCmd[0] == 'a' || lpCmd[0] == '/')) g_auto_mode = 1;

    if (!hPrev) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "Feed92Wnd";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("Feed92Wnd", "FEED92 - Bluesky & Mastodon Browser",
                        WS_OVERLAPPEDWINDOW,
                        28, 22, 736, 510,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
