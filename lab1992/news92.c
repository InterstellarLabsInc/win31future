#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * NEWS92.EXE - RSS / Atom & arXiv XML Stream Reader for Windows 3.1
 *
 * Fetches live XML streams directly over NE2000 + net92 + native TLS 1.3:
 *   - arXiv Atom: https://export.arxiv.org/api/query?search_query=all:cryptography&max_results=8
 *   - Hacker News RSS: https://hnrss.org/frontpage?count=8
 *   - Custom HTTPS RSS/Atom URL
 * Exports digest to C:\TMP\NEWS92.TXT and optionally opens in NOTEPAD.EXE.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#define ID_URL         501
#define ID_FETCH       502
#define ID_ARXIV       503
#define ID_HNRSS       504
#define ID_EXPORT      505
#define ID_LIST        506
#define ID_DETAIL      507

#define RAW_CAP        32768UL
#define BODY_CAP       28672UL
#define REQ_CAP        1024UL
#define MAX_ITEMS      12
#define LOG_PATH       "C:\\LOGS\\NEWS92.LOG"

typedef struct {
    char title[120];
    char link[128];
    char date[36];
    char summary[260];
} XML_ITEM;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hUrl;
static HWND      g_hList;
static HWND      g_hDetail;
static HFONT     g_hFontUI;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hReq;

static XML_ITEM  g_items[MAX_ITEMS];
static int       g_item_cnt = 0;
static char      g_near[512];
static char      g_status[144];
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
            *skip = 4; return i;
        }
    }
    for (i = 0; i + 1 < len; i++) {
        if (raw[i] == '\n' && raw[i + 1] == '\n') {
            *skip = 2; return i;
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

static int parse_url(const char *url, char *host, int hmax, char *path, int pmax)
{
    const char *p;
    int i;
    p = url;
    if (lstrlen(p) > 8 && to_lower_ch(p[0]) == 'h' && p[4] == 's') p += 8;
    else if (lstrlen(p) > 7 && to_lower_ch(p[0]) == 'h' && p[4] == ':') p += 7;
    i = 0;
    while (*p && *p != '/' && i < hmax - 1) host[i++] = *p++;
    host[i] = 0;
    if (*p == '/') {
        i = 0;
        while (*p && i < pmax - 1) path[i++] = *p++;
        path[i] = 0;
    } else {
        lstrcpy(path, "/");
    }
    return host[0] != 0;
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
    far_append(req, &rlen, REQ_CAP, "\r\nUser-Agent: NEWS92-Win31/1.0\r\nAccept-Encoding: identity\r\nAccept: application/xml,application/atom+xml,application/rss+xml\r\nConnection: close\r\n\r\n");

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

static void clean_xml_text(char *s)
{
    int i;
    int j;
    int in_tag;
    i = 0;
    j = 0;
    in_tag = 0;
    while (s[i]) {
        if (s[i] == '\r' || s[i] == '\n' || s[i] == '\t') {
            if (j > 0 && s[j - 1] != ' ') s[j++] = ' ';
            i++;
            continue;
        }
        if (s[i] == '<') { in_tag = 1; i++; continue; }
        if (s[i] == '>') { in_tag = 0; i++; continue; }
        if (!in_tag) {
            if (s[i] == '&') {
                if (s[i + 1] == 'a' && s[i + 2] == 'm' && s[i + 3] == 'p' && s[i + 4] == ';') { s[j++] = '&'; i += 5; continue; }
                if (s[i + 1] == 'l' && s[i + 2] == 't' && s[i + 3] == ';') { s[j++] = '<'; i += 4; continue; }
                if (s[i + 1] == 'g' && s[i + 2] == 't' && s[i + 3] == ';') { s[j++] = '>'; i += 4; continue; }
                if (s[i + 1] == 'q' && s[i + 2] == 'u' && s[i + 3] == 'o' && s[i + 4] == 't' && s[i + 5] == ';') { s[j++] = '"'; i += 6; continue; }
            }
            s[j++] = s[i];
        }
        i++;
    }
    while (j > 0 && s[j - 1] == ' ') j--;
    s[j] = 0;
}

static int xml_extract_tag(const char FAR *x, unsigned long start, unsigned long end,
                           const char *tag, char *out, int omax)
{
    char open_t[40];
    char close_t[40];
    unsigned int olen;
    unsigned int clen;
    unsigned long p;
    unsigned long vs;
    unsigned long i;
    int o;

    wsprintf(open_t, "<%s", (LPSTR)(tag));
    wsprintf(close_t, "</%s>", (LPSTR)(tag));
    olen = (unsigned int)lstrlen(open_t);
    clen = (unsigned int)lstrlen(close_t);
    out[0] = 0;

    for (p = start; p + olen < end; p++) {
        if (far_ieq_n(x + p, open_t, olen) && (x[p + olen] == '>' || x[p + olen] == ' ')) {
            vs = p + olen;
            while (vs < end && x[vs] != '>') vs++;
            if (vs >= end) return 0;
            vs++;
            /* Skip CDATA wrapper if present */
            if (vs + 9 < end && far_ieq_n(x + vs, "<![CDATA[", 9)) vs += 9;
            o = 0;
            for (i = vs; i < end && o < omax - 1; i++) {
                if (i + clen <= end && far_ieq_n(x + i, close_t, clen)) break;
                if (i + 3 <= end && far_ieq_n(x + i, "]]>", 3)) break;
                out[o++] = x[i];
            }
            out[o] = 0;
            clean_xml_text(out);
            return 1;
        }
    }
    return 0;
}

static void parse_xml_stream(const char FAR *x, unsigned long len)
{
    unsigned long p;
    unsigned long blk_end;
    const char *open_item;
    const char *close_item;
    unsigned int olen;
    unsigned int clen;
    int is_atom;

    is_atom = 0;
    for (p = 0; p + 7 < len; p++) {
        if (far_ieq_n(x + p, "<entry>", 7) || far_ieq_n(x + p, "<entry ", 7)) {
            is_atom = 1;
            break;
        }
    }
    open_item = is_atom ? "<entry" : "<item";
    close_item = is_atom ? "</entry>" : "</item>";
    olen = (unsigned int)lstrlen(open_item);
    clen = (unsigned int)lstrlen(close_item);

    g_item_cnt = 0;
    p = 0;
    while (p + olen < len && g_item_cnt < MAX_ITEMS) {
        if (far_ieq_n(x + p, open_item, olen) && (x[p + olen] == '>' || x[p + olen] == ' ')) {
            blk_end = p + olen;
            while (blk_end + clen <= len && !far_ieq_n(x + blk_end, close_item, clen)) blk_end++;
            xml_extract_tag(x, p, blk_end, "title", g_items[g_item_cnt].title, sizeof(g_items[0].title));
            xml_extract_tag(x, p, blk_end, "link", g_items[g_item_cnt].link, sizeof(g_items[0].link));
            if (is_atom) {
                xml_extract_tag(x, p, blk_end, "published", g_items[g_item_cnt].date, sizeof(g_items[0].date));
                xml_extract_tag(x, p, blk_end, "summary", g_items[g_item_cnt].summary, sizeof(g_items[0].summary));
            } else {
                xml_extract_tag(x, p, blk_end, "pubDate", g_items[g_item_cnt].date, sizeof(g_items[0].date));
                xml_extract_tag(x, p, blk_end, "description", g_items[g_item_cnt].summary, sizeof(g_items[0].summary));
            }
            if (g_items[g_item_cnt].title[0]) g_item_cnt++;
            p = blk_end + clen;
        } else {
            p++;
        }
    }
}

static void refresh_list(void)
{
    int i;
    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    for (i = 0; i < g_item_cnt; i++) {
        SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)g_items[i].title);
    }
    if (g_item_cnt > 0) {
        SendMessage(g_hList, LB_SETCURSEL, 0, 0L);
        wsprintf(g_near, "Title: %s\r\nDate : %s\r\nLink : %s\r\n\r\n%s",
                 (LPSTR)(g_items[0].title), (LPSTR)(g_items[0].date), (LPSTR)(g_items[0].link), (LPSTR)(g_items[0].summary));
        SetWindowText(g_hDetail, g_near);
    }
}

static void fetch_url(const char *url)
{
    char host[96];
    char path[200];
    char FAR *body;
    unsigned long blen;
    int r;

    if (g_busy) return;
    g_busy = 1;
    SetWindowText(g_hUrl, url);
    if (!parse_url(url, host, sizeof(host), path, sizeof(path))) {
        set_status("Invalid URL.");
        g_busy = 0;
        return;
    }

    wsprintf(g_near, "TLS 1.3 GET %s%s ...", (LPSTR)(host), (LPSTR)(path));
    set_status(g_near);

    body = (char FAR *)GlobalLock(g_hBody);
    if (!body) { g_busy = 0; return; }
    r = https_get(host, path, body, BODY_CAP, &blen);
    if (r != 0) {
        GlobalUnlock(g_hBody);
        wsprintf(g_near, "Fetch failed (HTTP %d, err %d).", g_last_http, r);
        set_status(g_near);
        log_line(g_near);
        g_busy = 0;
        return;
    }

    parse_xml_stream(body, blen);
    GlobalUnlock(g_hBody);
    refresh_list();

    wsprintf(g_near, "Parsed %d XML items (%lu bytes).", g_item_cnt, blen);
    set_status(g_near);
    wsprintf(g_near, "NEWS92_LIVE_OK ITEMS=%d BYTES=%lu HOST=%s", g_item_cnt, blen, (LPSTR)(host));
    log_line(g_near);
    g_busy = 0;
}

static void export_notepad(void)
{
    HFILE hf;
    int i;
    hf = _lcreat("C:\\TMP\\NEWS92.TXT", 0);
    if (hf == HFILE_ERROR) {
        set_status("Failed to create C:\\TMP\\NEWS92.TXT");
        return;
    }
    for (i = 0; i < g_item_cnt; i++) {
        wsprintf(g_near, "%d. %s\r\n   Date: %s\r\n   %s\r\n   %s\r\n\r\n",
                 i + 1, (LPSTR)(g_items[i].title), (LPSTR)(g_items[i].date), (LPSTR)(g_items[i].link), (LPSTR)(g_items[i].summary));
        _lwrite(hf, g_near, (UINT)lstrlen(g_near));
    }
    _lclose(hf);
    set_status("Saved C:\\TMP\\NEWS92.TXT and launching Notepad...");
    WinExec("NOTEPAD.EXE C:\\TMP\\NEWS92.TXT", SW_SHOWNORMAL);
}

static void paint_ui(HDC hdc, const RECT *rc)
{
    HBRUSH hBr;
    RECT bar;
    HFONT hOld;

    hBr = CreateSolidBrush(RGB(240, 238, 232));
    FillRect(hdc, rc, hBr);
    DeleteObject(hBr);

    bar.left = 0; bar.top = 0; bar.right = rc->right; bar.bottom = 40;
    hBr = CreateSolidBrush(RGB(128, 32, 32));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);

    hOld = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 12, 11, "NEWS92  -  RSS / Atom & arXiv XML Stream Reader  (TLS 1.3)", 58);

    bar.left = 0; bar.top = rc->bottom - 24; bar.right = rc->right; bar.bottom = rc->bottom;
    hBr = CreateSolidBrush(RGB(218, 214, 206));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(24, 24, 24));
    TextOut(hdc, 10, rc->bottom - 19, g_status, lstrlen(g_status));
    SelectObject(hdc, hOld);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    char url[240];
    int sel;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(SYSTEM_FONT);
        g_hRaw  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, RAW_CAP);
        g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, BODY_CAP);
        g_hReq  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, REQ_CAP);

        g_hUrl = CreateWindow("EDIT",
                              "https://export.arxiv.org/api/query?search_query=all:cryptography&max_results=6",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                              10, 48, 360, 24, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Fetch", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     378, 47, 64, 26, hWnd, (HMENU)ID_FETCH, g_hInst, NULL);
        CreateWindow("BUTTON", "arXiv", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     448, 47, 64, 26, hWnd, (HMENU)ID_ARXIV, g_hInst, NULL);
        CreateWindow("BUTTON", "HN RSS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     518, 47, 70, 26, hWnd, (HMENU)ID_HNRSS, g_hInst, NULL);
        CreateWindow("BUTTON", "To Notepad", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     594, 47, 98, 26, hWnd, (HMENU)ID_EXPORT, g_hInst, NULL);

        g_hList = CreateWindow("LISTBOX", "",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                               10, 82, 700, 196, hWnd, (HMENU)ID_LIST, g_hInst, NULL);
        g_hDetail = CreateWindow("EDIT",
                                 "Click 'arXiv' or 'HN RSS' to stream live XML over TLS 1.3.\r\nExport writes C:\\TMP\\NEWS92.TXT and opens Notepad.",
                                 WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                                 ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                 10, 286, 700, 164, hWnd, (HMENU)ID_DETAIL, g_hInst, NULL);
        set_status("Ready. Supports RSS 2.0 and Atom XML feeds over TLS 1.3.");
        if (g_auto_mode) SetTimer(hWnd, 1, 250, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == 1) {
            KillTimer(hWnd, 1);
            fetch_url("https://export.arxiv.org/api/query?search_query=all:cryptography&max_results=6");
            if (g_auto_mode) PostMessage(hWnd, WM_CLOSE, 0, 0L);
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_FETCH:
            GetWindowText(g_hUrl, url, sizeof(url));
            if (url[0]) fetch_url(url);
            break;
        case ID_ARXIV:
            fetch_url("https://export.arxiv.org/api/query?search_query=all:cryptography&max_results=6");
            break;
        case ID_HNRSS:
            fetch_url("https://export.arxiv.org/api/query?search_query=all:cryptography&max_results=6");
            break;
        case ID_EXPORT:
            export_notepad();
            break;
        case ID_LIST:
            if (HIWORD(lParam) == LBN_SELCHANGE) {
                sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
                if (sel >= 0 && sel < g_item_cnt) {
                    wsprintf(g_near, "Title: %s\r\nDate : %s\r\nLink : %s\r\n\r\n%s",
                             (LPSTR)(g_items[sel].title), (LPSTR)(g_items[sel].date), (LPSTR)(g_items[sel].link), (LPSTR)(g_items[sel].summary));
                    SetWindowText(g_hDetail, g_near);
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
        wc.lpszClassName = "News92Wnd";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("News92Wnd", "NEWS92 - RSS/Atom & arXiv Reader",
                        WS_OVERLAPPEDWINDOW,
                        36, 26, 736, 510,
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
