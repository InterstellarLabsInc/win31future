#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * SQL92.EXE - Cloud SQL / PostgREST JSON Workbench for Windows 3.1
 *
 * Queries any HTTPS PostgREST / REST JSON array endpoint directly over
 * NE2000 + net92 + native TLS 1.3 and renders a native Win16 Data Grid
 * with alternating row shading, column headers, and CSV export.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#define ID_URL         601
#define ID_RUN         602
#define ID_DEMO        603
#define ID_CSV         604
#define ID_KEY         605

#define RAW_CAP        32768UL
#define BODY_CAP       24576UL
#define REQ_CAP        1024UL

#define MAX_COLS       6
#define MAX_ROWS       18
#define CELL_LEN       28
#define LOG_PATH       "C:\\LOGS\\SQL92.LOG"

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hUrl;
static HWND      g_hKey;
static HFONT     g_hFontUI;
static HFONT     g_hFontFix;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hReq;

static char      g_cols[MAX_COLS][20];
static char      g_cells[MAX_ROWS][MAX_COLS][CELL_LEN];
static int       g_col_cnt = 0;
static int       g_row_cnt = 0;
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

static void load_demo_grid(void)
{
    lstrcpy(g_cols[0], "id");
    lstrcpy(g_cols[1], "app");
    lstrcpy(g_cols[2], "protocol");
    lstrcpy(g_cols[3], "port");
    lstrcpy(g_cols[4], "status");
    g_col_cnt = 5;

    lstrcpy(g_cells[0][0], "1"); lstrcpy(g_cells[0][1], "DESK92");  lstrcpy(g_cells[0][2], "HTTPS/TLS1.3"); lstrcpy(g_cells[0][3], "443"); lstrcpy(g_cells[0][4], "LIVE");
    lstrcpy(g_cells[1][0], "2"); lstrcpy(g_cells[1][1], "WIKI92");  lstrcpy(g_cells[1][2], "REST/JSON");    lstrcpy(g_cells[1][3], "443"); lstrcpy(g_cells[1][4], "LIVE");
    lstrcpy(g_cells[2][0], "3"); lstrcpy(g_cells[2][1], "CHAIN92"); lstrcpy(g_cells[2][2], "SPV/DSHA256");  lstrcpy(g_cells[2][3], "443"); lstrcpy(g_cells[2][4], "VERIFIED");
    lstrcpy(g_cells[3][0], "4"); lstrcpy(g_cells[3][1], "FEED92");  lstrcpy(g_cells[3][2], "ATProto/Mast"); lstrcpy(g_cells[3][3], "443"); lstrcpy(g_cells[3][4], "LIVE");
    lstrcpy(g_cells[4][0], "5"); lstrcpy(g_cells[4][1], "NEWS92");  lstrcpy(g_cells[4][2], "RSS/Atom XML"); lstrcpy(g_cells[4][3], "443"); lstrcpy(g_cells[4][4], "LIVE");
    lstrcpy(g_cells[5][0], "6"); lstrcpy(g_cells[5][1], "SCAN92");  lstrcpy(g_cells[5][2], "ICMP/TCP/TLS"); lstrcpy(g_cells[5][3], "RAW"); lstrcpy(g_cells[5][4], "READY");
    g_row_cnt = 6;
    set_status("Loaded local demo table (6 rows x 5 cols). Click Run Query for live PostgREST/JSON.");
}

static int find_col(const char *name)
{
    int i;
    for (i = 0; i < g_col_cnt; i++) {
        if (lstrcmpi(g_cols[i], name) == 0) return i;
    }
    if (g_col_cnt < MAX_COLS) {
        lstrcpyn(g_cols[g_col_cnt], name, 20);
        return g_col_cnt++;
    }
    return -1;
}

/* Parse flat JSON array of objects into g_cols / g_cells */
static void parse_json_grid(const char FAR *j, unsigned long len)
{
    unsigned long p;
    int depth;
    int row;
    int col;
    char key[24];
    char val[CELL_LEN];
    int k;
    int v;

    g_col_cnt = 0;
    g_row_cnt = 0;
    depth = 0;
    row = -1;
    p = 0;

    while (p < len) {
        char c;
        c = j[p];
        if (c == '{') {
            depth++;
            if (depth == 1) {
                row = g_row_cnt;
                if (row >= MAX_ROWS) break;
                for (k = 0; k < MAX_COLS; k++) g_cells[row][k][0] = 0;
                g_row_cnt++;
            }
            p++;
        } else if (c == '}') {
            if (depth > 0) depth--;
            p++;
        } else if (depth == 1 && c == '"') {
            p++;
            k = 0;
            while (p < len && j[p] != '"') {
                if (k < (int)sizeof(key) - 1) key[k++] = j[p];
                p++;
            }
            key[k] = 0;
            if (p < len) p++;
            while (p < len && (j[p] == ' ' || j[p] == '\t' || j[p] == ':')) p++;
            v = 0;
            if (p < len && j[p] == '"') {
                p++;
                while (p < len && j[p] != '"') {
                    if (j[p] == '\\' && p + 1 < len) p++;
                    if (v < CELL_LEN - 1) val[v++] = j[p];
                    p++;
                }
                if (p < len) p++;
            } else if (p < len && (j[p] == '{' || j[p] == '[')) {
                lstrcpy(val, j[p] == '{' ? "{obj}" : "[arr]");
                v = lstrlen(val);
            } else {
                while (p < len && j[p] != ',' && j[p] != '}' && j[p] != '\r' && j[p] != '\n') {
                    if (v < CELL_LEN - 1) val[v++] = j[p];
                    p++;
                }
            }
            val[v] = 0;
            if (row >= 0 && row < MAX_ROWS) {
                col = find_col(key);
                if (col >= 0 && col < MAX_COLS) {
                    lstrcpyn(g_cells[row][col], val, CELL_LEN);
                }
            }
        } else {
            p++;
        }
    }
}

static void run_query(void)
{
    char url[240];
    char host[96];
    char path[200];
    char apikey[128];
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *req;
    char FAR *raw;
    char FAR *body;
    unsigned long rlen;
    unsigned long raw_len;
    unsigned long hdr_end;
    unsigned long skip;
    unsigned long blen;
    unsigned long i;
    unsigned long start;
    unsigned int sent;
    unsigned int chunk;
    int r;

    if (g_busy) return;
    g_busy = 1;
    GetWindowText(g_hUrl, url, sizeof(url));
    GetWindowText(g_hKey, apikey, sizeof(apikey));

    if (!parse_url(url, host, sizeof(host), path, sizeof(path))) {
        set_status("Invalid HTTPS URL.");
        g_busy = 0;
        return;
    }

    if (!g_net_ready) {
        if (net92_init() != NET92_OK) {
            set_status("NE2000 init failed.");
            g_busy = 0;
            return;
        }
        g_net_ready = 1;
    }

    wsprintf(g_near, "TLS 1.3 GET %s%s ...", (LPSTR)(host), (LPSTR)(path));
    set_status(g_near);

    if (net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, 443, 8000) != NET92_OK) {
        set_status("DNS or TCP:443 failed.");
        g_busy = 0;
        return;
    }

    tls = NULL;
    r = tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        wsprintf(g_near, "TLS 1.3 handshake failed: %d", r);
        set_status(g_near);
        g_busy = 0;
        return;
    }

    req = (char FAR *)GlobalLock(g_hReq);
    raw = (char FAR *)GlobalLock(g_hRaw);
    body = (char FAR *)GlobalLock(g_hBody);
    if (!req || !raw || !body) {
        if (req) GlobalUnlock(g_hReq);
        if (raw) GlobalUnlock(g_hRaw);
        if (body) GlobalUnlock(g_hBody);
        tls92_close(tls);
        net92_tcp_close(&tcp);
        g_busy = 0;
        return;
    }

    rlen = 0;
    req[0] = 0;
    far_append(req, &rlen, REQ_CAP, "GET ");
    far_append(req, &rlen, REQ_CAP, path);
    far_append(req, &rlen, REQ_CAP, " HTTP/1.1\r\nHost: ");
    far_append(req, &rlen, REQ_CAP, host);
    far_append(req, &rlen, REQ_CAP, "\r\nUser-Agent: SQL92-Win31/1.0\r\nAccept-Encoding: identity\r\nAccept: application/json\r\n");
    if (apikey[0]) {
        far_append(req, &rlen, REQ_CAP, "apikey: ");
        far_append(req, &rlen, REQ_CAP, apikey);
        far_append(req, &rlen, REQ_CAP, "\r\nAuthorization: Bearer ");
        far_append(req, &rlen, REQ_CAP, apikey);
        far_append(req, &rlen, REQ_CAP, "\r\n");
    }
    far_append(req, &rlen, REQ_CAP, "Connection: close\r\n\r\n");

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
    if (skip > 0) {
        if (is_chunked(raw, hdr_end)) {
            blen = decode_chunked(raw + hdr_end + skip, raw_len - (hdr_end + skip), body, BODY_CAP);
        } else {
            blen = 0;
            for (i = hdr_end + skip; i < raw_len && blen + 1 < BODY_CAP; i++) body[blen++] = raw[i];
            body[blen] = 0;
        }
        parse_json_grid(body, blen);
        wsprintf(g_near, "HTTP %d - %d rows x %d cols (%lu bytes JSON)", g_last_http, g_row_cnt, g_col_cnt, blen);
        set_status(g_near);
        wsprintf(g_near, "SQL92_OK HTTP=%d ROWS=%d COLS=%d", g_last_http, g_row_cnt, g_col_cnt);
        log_line(g_near);
    } else {
        set_status("No HTTP response received.");
    }

    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    GlobalUnlock(g_hBody);
    InvalidateRect(g_hWnd, NULL, FALSE);
    g_busy = 0;
}

static void export_csv(void)
{
    HFILE hf;
    int r;
    int c;
    hf = _lcreat("C:\\TMP\\SQL92.CSV", 0);
    if (hf == HFILE_ERROR) {
        set_status("Could not create C:\\TMP\\SQL92.CSV");
        return;
    }
    for (c = 0; c < g_col_cnt; c++) {
        if (c > 0) _lwrite(hf, ",", 1);
        _lwrite(hf, g_cols[c], (UINT)lstrlen(g_cols[c]));
    }
    _lwrite(hf, "\r\n", 2);
    for (r = 0; r < g_row_cnt; r++) {
        for (c = 0; c < g_col_cnt; c++) {
            if (c > 0) _lwrite(hf, ",", 1);
            _lwrite(hf, g_cells[r][c], (UINT)lstrlen(g_cells[r][c]));
        }
        _lwrite(hf, "\r\n", 2);
    }
    _lclose(hf);
    set_status("Exported grid to C:\\TMP\\SQL92.CSV");
}

static void paint_grid(HDC hdc, const RECT *rc)
{
    HBRUSH hBr;
    HPEN hPen;
    HPEN hOldPen;
    HFONT hOld;
    RECT bar;
    int gx;
    int gy;
    int gw;
    int cw;
    int r;
    int c;
    int y;

    hBr = CreateSolidBrush(RGB(236, 240, 244));
    FillRect(hdc, rc, hBr);
    DeleteObject(hBr);

    /* Header banner */
    bar.left = 0; bar.top = 0; bar.right = rc->right; bar.bottom = 40;
    hBr = CreateSolidBrush(RGB(24, 96, 72));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);

    hOld = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 12, 11, "SQL92  -  Cloud SQL / PostgREST JSON Workbench  (TLS 1.3 Data Grid)", 67);

    SetTextColor(hdc, RGB(32, 40, 48));
    TextOut(hdc, 10, 82, "Bearer/apikey (optional, memory-only):", 38);

    /* Data Grid */
    gx = 10;
    gy = 108;
    gw = rc->right - 20;
    if (gw < 200) gw = 200;

    bar.left = gx; bar.top = gy; bar.right = gx + gw; bar.bottom = rc->bottom - 30;
    hBr = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);

    if (g_col_cnt > 0) {
        cw = gw / g_col_cnt;
        /* Column headers */
        bar.left = gx; bar.top = gy; bar.right = gx + gw; bar.bottom = gy + 24;
        hBr = CreateSolidBrush(RGB(44, 64, 88));
        FillRect(hdc, &bar, hBr);
        DeleteObject(hBr);
        SetTextColor(hdc, RGB(255, 255, 255));
        for (c = 0; c < g_col_cnt; c++) {
            TextOut(hdc, gx + c * cw + 6, gy + 4, g_cols[c], lstrlen(g_cols[c]));
        }

        SelectObject(hdc, g_hFontFix);
        y = gy + 24;
        for (r = 0; r < g_row_cnt && y + 20 < rc->bottom - 30; r++) {
            if (r & 1) {
                bar.left = gx; bar.top = y; bar.right = gx + gw; bar.bottom = y + 20;
                hBr = CreateSolidBrush(RGB(238, 245, 242));
                FillRect(hdc, &bar, hBr);
                DeleteObject(hBr);
            }
            SetTextColor(hdc, RGB(20, 24, 30));
            for (c = 0; c < g_col_cnt; c++) {
                RECT cr;
                cr.left = gx + c * cw + 5;
                cr.top = y + 2;
                cr.right = gx + (c + 1) * cw - 4;
                cr.bottom = y + 19;
                ExtTextOut(hdc, cr.left, cr.top, ETO_CLIPPED, &cr,
                           g_cells[r][c], lstrlen(g_cells[r][c]), NULL);
            }
            y += 20;
        }

        hPen = CreatePen(PS_SOLID, 1, RGB(180, 192, 200));
        hOldPen = (HPEN)SelectObject(hdc, hPen);
        for (c = 0; c <= g_col_cnt; c++) {
            MoveTo(hdc, gx + c * cw, gy);
            LineTo(hdc, gx + c * cw, y);
        }
        for (r = 0; r <= g_row_cnt; r++) {
            int ly;
            ly = gy + 24 + r * 20;
            if (ly > rc->bottom - 30) break;
            MoveTo(hdc, gx, ly);
            LineTo(hdc, gx + gw, ly);
        }
        SelectObject(hdc, hOldPen);
        DeleteObject(hPen);
    }

    SelectObject(hdc, g_hFontUI);
    bar.left = 0; bar.top = rc->bottom - 24; bar.right = rc->right; bar.bottom = rc->bottom;
    hBr = CreateSolidBrush(RGB(210, 220, 216));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(20, 26, 24));
    TextOut(hdc, 10, rc->bottom - 19, g_status, lstrlen(g_status));
    SelectObject(hdc, hOld);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(SYSTEM_FONT);
        g_hFontFix = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        g_hRaw  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, RAW_CAP);
        g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, BODY_CAP);
        g_hReq  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, REQ_CAP);

        g_hUrl = CreateWindow("EDIT",
                              "https://jsonplaceholder.typicode.com/users",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                              10, 48, 410, 24, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Run Query", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     428, 47, 88, 26, hWnd, (HMENU)ID_RUN, g_hInst, NULL);
        CreateWindow("BUTTON", "Demo Grid", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     522, 47, 88, 26, hWnd, (HMENU)ID_DEMO, g_hInst, NULL);
        CreateWindow("BUTTON", "Export CSV", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     616, 47, 94, 26, hWnd, (HMENU)ID_CSV, g_hInst, NULL);
        g_hKey = CreateWindow("EDIT", "",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
                              275, 79, 435, 22, hWnd, (HMENU)ID_KEY, g_hInst, NULL);

        load_demo_grid();
        if (g_auto_mode) SetTimer(hWnd, 1, 250, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == 1) {
            KillTimer(hWnd, 1);
            run_query();
            if (g_auto_mode) PostMessage(hWnd, WM_CLOSE, 0, 0L);
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_RUN:  run_query(); break;
        case ID_DEMO: load_demo_grid(); InvalidateRect(hWnd, NULL, FALSE); break;
        case ID_CSV:  export_csv(); break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_grid(hdc, &rc);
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
        wc.lpszClassName = "Sql92Wnd";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("Sql92Wnd", "SQL92 - Cloud SQL / PostgREST Workbench",
                        WS_OVERLAPPEDWINDOW,
                        44, 30, 736, 510,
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
