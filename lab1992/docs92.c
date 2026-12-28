/*
 * DOCS92.EXE - Collaborative Diff Editor
 *              insert(pos,ch) / delete(pos,n) op-log + colored remote carets
 *              + SHA-256 checksum + HTTPS sync endpoint via tls92
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "crypto92.h"
#include "net92.h"
#include "tls92.h"

#define ID_BTN_SIM     401
#define ID_BTN_SYNC    402
#define ID_BTN_UNDO    403
#define ID_BTN_SAVE    404
#define ID_BTN_LOAD    405
#define ID_EDIT_URL    406
#define IDT_SIM        1

#define DOC_CAP        8192U
#define MAX_OPS        256
#define NUM_SITES      4

#define OP_INS         1
#define OP_DEL         2

typedef struct tagEDITOP {
    unsigned int  seq;
    unsigned char kind;
    unsigned char site;
    unsigned int  pos;
    unsigned int  len;
    char          ch;
} EDITOP;

typedef struct tagCARET {
    unsigned int pos;
    const char  *name;
    COLORREF     color;
} CARET;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hBtnSim;
static HWND      g_hEditUrl;
static HFONT     g_hFontUI;

static HGLOBAL   g_hDoc;
static HGLOBAL   g_hOps;
static unsigned int g_doc_len = 0;
static unsigned int g_op_count = 0;
static unsigned int g_op_seq = 1;

static CARET g_carets[NUM_SITES] = {
    { 0, "YOU",   RGB(0, 128, 255) },
    { 0, "ALICE", RGB(220, 48, 48) },
    { 0, "BOB",   RGB(0, 168, 72)  },
    { 0, "CAROL", RGB(160, 64, 210) }
};

static int  g_sim_on = 1;
static int  g_sim_step = 0;
static int  g_sim_site = 1;
static int  g_last_hl_pos = -1;
static int  g_last_hl_site = 0;
static char g_url[96];
static char g_status[112];
static char g_sha_hex[18];
static char g_io_buf[1024];

static const char *g_sim_phrases[3] = {
    " [Alice: TLS13 ok!]",
    " [Bob: ring0 green]",
    " [Carol: ship it!]"
};

static void update_doc_hash(void)
{
    unsigned char FAR *doc;
    unsigned char near_tmp[512];
    C92_SHA256 ctx;
    c92_u8 digest[32];
    unsigned int off;
    unsigned int n;
    unsigned int k;
    int i;
    static const char hx[] = "0123456789ABCDEF";

    doc = (unsigned char FAR *)GlobalLock(g_hDoc);
    if (!doc) return;
    c92_sha256_init(&ctx);
    off = 0;
    while (off < g_doc_len) {
        n = g_doc_len - off;
        if (n > sizeof(near_tmp)) n = sizeof(near_tmp);
        for (k = 0; k < n; k++) near_tmp[k] = doc[off + k];
        c92_sha256_update(&ctx, near_tmp, n);
        off += n;
    }
    c92_sha256_final(&ctx, digest);
    GlobalUnlock(g_hDoc);

    for (i = 0; i < 8; i++) {
        g_sha_hex[i * 2]     = hx[(digest[i] >> 4) & 0x0F];
        g_sha_hex[i * 2 + 1] = hx[digest[i] & 0x0F];
    }
    g_sha_hex[16] = '\0';
}

static void adjust_carets_insert(unsigned int pos, unsigned char actor)
{
    int s;
    for (s = 0; s < NUM_SITES; s++) {
        if (s == (int)actor) {
            g_carets[s].pos = pos + 1;
        } else if (g_carets[s].pos >= pos) {
            if (g_carets[s].pos < g_doc_len) {
                g_carets[s].pos++;
            }
        }
        if (g_carets[s].pos > g_doc_len) {
            g_carets[s].pos = g_doc_len;
        }
    }
}

static void adjust_carets_delete(unsigned int pos, unsigned int n, unsigned char actor)
{
    int s;
    for (s = 0; s < NUM_SITES; s++) {
        if (s == (int)actor) {
            g_carets[s].pos = pos;
        } else if (g_carets[s].pos >= pos + n) {
            g_carets[s].pos -= n;
        } else if (g_carets[s].pos > pos) {
            g_carets[s].pos = pos;
        }
        if (g_carets[s].pos > g_doc_len) {
            g_carets[s].pos = g_doc_len;
        }
    }
}

static void record_op(unsigned char kind, unsigned char site, unsigned int pos, char ch, unsigned int len)
{
    EDITOP FAR *ops;
    unsigned int i;

    ops = (EDITOP FAR *)GlobalLock(g_hOps);
    if (!ops) return;
    if (g_op_count >= MAX_OPS) {
        for (i = 1; i < MAX_OPS; i++) {
            ops[i - 1] = ops[i];
        }
        g_op_count = MAX_OPS - 1;
    }
    ops[g_op_count].seq = g_op_seq++;
    ops[g_op_count].kind = kind;
    ops[g_op_count].site = site;
    ops[g_op_count].pos = pos;
    ops[g_op_count].ch = ch;
    ops[g_op_count].len = len;
    g_op_count++;
    GlobalUnlock(g_hOps);
}

static void op_insert(unsigned char site, unsigned int pos, char ch, int log_it)
{
    char FAR *doc;
    unsigned int i;

    if (g_doc_len + 1 >= DOC_CAP) return;
    if (pos > g_doc_len) pos = g_doc_len;
    doc = (char FAR *)GlobalLock(g_hDoc);
    if (!doc) return;
    for (i = g_doc_len; i > pos; i--) {
        doc[i] = doc[i - 1];
    }
    doc[pos] = ch;
    g_doc_len++;
    doc[g_doc_len] = '\0';
    GlobalUnlock(g_hDoc);

    adjust_carets_insert(pos, site);
    if (log_it) {
        record_op(OP_INS, site, pos, ch, 1);
    }
    if (site != 0) {
        g_last_hl_pos = (int)pos;
        g_last_hl_site = (int)site;
    }
    update_doc_hash();
}

static void op_delete(unsigned char site, unsigned int pos, unsigned int n, int log_it)
{
    char FAR *doc;
    unsigned int i;
    char deleted_ch;

    if (pos >= g_doc_len || n == 0) return;
    if (pos + n > g_doc_len) n = g_doc_len - pos;
    doc = (char FAR *)GlobalLock(g_hDoc);
    if (!doc) return;
    deleted_ch = doc[pos];
    for (i = pos; i + n < g_doc_len; i++) {
        doc[i] = doc[i + n];
    }
    g_doc_len -= n;
    doc[g_doc_len] = '\0';
    GlobalUnlock(g_hDoc);

    adjust_carets_delete(pos, n, site);
    if (log_it) {
        record_op(OP_DEL, site, pos, deleted_ch, n);
    }
    update_doc_hash();
}

static void undo_last_op(void)
{
    EDITOP FAR *ops;
    EDITOP op;

    if (g_op_count == 0) {
        lstrcpy(g_status, "Undo: op-log empty");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    ops = (EDITOP FAR *)GlobalLock(g_hOps);
    if (!ops) return;
    op = ops[g_op_count - 1];
    g_op_count--;
    GlobalUnlock(g_hOps);

    if (op.kind == OP_INS) {
        op_delete(op.site, op.pos, 1, 0);
        wsprintf(g_status, "Undid INS #%u at pos %u", op.seq, op.pos);
    } else {
        op_insert(op.site, op.pos, op.ch, 0);
        wsprintf(g_status, "Undid DEL #%u at pos %u", op.seq, op.pos);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void seed_doc(void)
{
    const char *intro =
        "DOCS92 Collaborative Spec\n"
        "-------------------------\n"
        "Type anywhere! Backspace/Del edits op-log.\n"
        "Remote carets simulate peer insert/delete ops.\n"
        "Click Sync TLS to push ops over TLS 1.3.\n\n"
        "Notes: ";
    const char *p;
    g_doc_len = 0;
    g_op_count = 0;
    g_carets[0].pos = 0;
    for (p = intro; *p; p++) {
        op_insert(0, g_doc_len, *p, 0);
    }
    g_carets[0].pos = g_doc_len;
    g_carets[1].pos = 25;
    g_carets[2].pos = 78;
    g_carets[3].pos = g_doc_len;
    update_doc_hash();
}

static void sim_peer_tick(void)
{
    const char *phrase;
    int plen;
    unsigned int pos;
    char ch;

    if (!g_sim_on) return;
    phrase = g_sim_phrases[g_sim_site - 1];
    plen = lstrlen(phrase);
    if (g_sim_step < plen) {
        ch = phrase[g_sim_step++];
        pos = g_carets[g_sim_site].pos;
        op_insert((unsigned char)g_sim_site, pos, ch, 1);
        wsprintf(g_status, "Peer %s INS(%u, '%c') seq=%u",
                 (LPSTR)g_carets[g_sim_site].name, pos, ch, g_op_seq - 1);
    } else {
        /* Switch peer and pause a tick with one harmless backspace-retype style op */
        g_sim_step = 0;
        g_sim_site++;
        if (g_sim_site >= NUM_SITES) g_sim_site = 1;
        if (g_doc_len > 220 && g_carets[g_sim_site].pos > 180) {
            op_delete((unsigned char)g_sim_site, g_carets[g_sim_site].pos - 1, 1, 1);
            wsprintf(g_status, "Peer %s DEL(%u, 1) seq=%u",
                     (LPSTR)g_carets[g_sim_site].name, g_carets[g_sim_site].pos, g_op_seq - 1);
        }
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
        while (*p >= '0' && *p <= '9') { pv = pv * 10 + (unsigned int)(*p - '0'); p++; }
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

static void sync_tls(void)
{
    char host[64];
    char path[64];
    char body[512];
    char item[48];
    unsigned int port;
    unsigned char ip[4];
    EDITOP FAR *ops;
    unsigned int start;
    unsigned int i;
    char safe_ch;
    NET92_TCP tcp;
    TLS92_CTX *tls;
    int r;
    HCURSOR old_cur;

    GetWindowText(g_hEditUrl, g_url, sizeof(g_url));
    if (!parse_url(g_url, host, sizeof(host), &port, path, sizeof(path))) {
        lstrcpy(g_status, "TLS Sync: invalid URL");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_status, "TLS Sync: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_dns(host, ip) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_status, "TLS Sync: DNS failed for %s", (LPSTR)host);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_tcp_connect(&tcp, ip, port, 5000) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_status, "TLS Sync: connect %s:%u failed", (LPSTR)host, port);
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

    /* Pack last 6 ops into compact JSON payload */
    sprintf(body, "{\"doc_sha\":\"%s\",\"len\":%u,\"ops\":[", g_sha_hex, g_doc_len);
    ops = (EDITOP FAR *)GlobalLock(g_hOps);
    start = (g_op_count > 6) ? (g_op_count - 6) : 0;
    for (i = start; ops && i < g_op_count; i++) {
        safe_ch = ops[i].ch;
        if (safe_ch < 32 || safe_ch == '"' || safe_ch == '\\') safe_ch = ' ';
        sprintf(item, "%s{\"q\":%u,\"s\":%u,\"t\":\"%c\",\"p\":%u,\"c\":\"%c\"}",
                (i > start) ? "," : "",
                ops[i].seq, (unsigned int)ops[i].site,
                ops[i].kind == OP_INS ? 'I' : 'D',
                ops[i].pos, safe_ch);
        if (strlen(body) + strlen(item) + 4 < sizeof(body)) {
            strcat(body, item);
        }
    }
    if (ops) GlobalUnlock(g_hOps);
    strcat(body, "]}");

    sprintf(g_io_buf,
            "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
            "Content-Length: %u\r\nConnection: close\r\n\r\n%s",
            path, host, (unsigned int)strlen(body), body);

    r = tls92_send(tls, (const unsigned char *)g_io_buf, (unsigned int)strlen(g_io_buf));
    if (r >= 0) {
        r = tls92_recv(tls, (unsigned char *)g_io_buf, sizeof(g_io_buf) - 1, 5000);
        if (r > 0) {
            wsprintf(g_status, "TLS Sync OK (%s:%u, %d B rx)", (LPSTR)host, port, r);
        } else {
            wsprintf(g_status, "TLS Sync sent %u ops to %s:%u", g_op_count - start, (LPSTR)host, port);
        }
    } else {
        wsprintf(g_status, "TLS send err: %s", (LPSTR)tls92_last_err(tls));
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void save_doc_file(void)
{
    char FAR *doc;
    HFILE hf;
    hf = _lcreat("C:\\LOGS\\DOCS92.TXT", 0);
    if (hf == HFILE_ERROR) {
        lstrcpy(g_status, "Save failed: C:\\LOGS\\DOCS92.TXT");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    doc = (char FAR *)GlobalLock(g_hDoc);
    if (doc) {
        _lwrite(hf, doc, g_doc_len);
        GlobalUnlock(g_hDoc);
    }
    _lclose(hf);
    wsprintf(g_status, "Saved C:\\LOGS\\DOCS92.TXT (%u B)", g_doc_len);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void load_doc_file(void)
{
    char FAR *doc;
    HFILE hf;
    UINT n;
    hf = _lopen("C:\\LOGS\\DOCS92.TXT", OF_READ);
    if (hf == HFILE_ERROR) {
        lstrcpy(g_status, "No C:\\LOGS\\DOCS92.TXT found");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    doc = (char FAR *)GlobalLock(g_hDoc);
    if (doc) {
        n = _lread(hf, doc, DOC_CAP - 1);
        if (n != HFILE_ERROR) {
            g_doc_len = n;
            doc[g_doc_len] = '\0';
            g_carets[0].pos = g_doc_len;
        }
        GlobalUnlock(g_hDoc);
    }
    _lclose(hf);
    update_doc_hash();
    wsprintf(g_status, "Loaded C:\\LOGS\\DOCS92.TXT (%u B)", g_doc_len);
    InvalidateRect(g_hWnd, NULL, FALSE);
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
    char FAR *doc;
    EDITOP FAR *ops;
    char ch_s[2];
    char line[80];
    int x;
    int y;
    int cw;
    int ch_h;
    unsigned int i;
    int s;
    unsigned int start;
    char sc;
    TEXTMETRIC tm;

    hdc = BeginPaint(hWnd, &ps);
    oldf = SelectObject(hdc, g_hFontUI);
    GetTextMetrics(hdc, &tm);
    cw = tm.tmAveCharWidth;
    if (cw < 6) cw = 8;
    ch_h = tm.tmHeight + 2;
    SetBkMode(hdc, TRANSPARENT);

    /* Header */
    hBr = CreateSolidBrush(RGB(40, 24, 96));
    rc.left = 8; rc.top = 6; rc.right = 638; rc.bottom = 32;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(255, 255, 255));
    sprintf(line, "DOCS92  |  Collaborative Op-Log Editor  |  %u B  |  Ops=%u  |  SHA=%s",
            g_doc_len, g_op_count, g_sha_hex);
    TextOut(hdc, 14, 12, line, lstrlen(line));

    /* Left document canvas */
    hBr = CreateSolidBrush(RGB(255, 255, 250));
    rc.left = 10; rc.top = 68; rc.right = 418; rc.bottom = 352;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    hPen = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
    oldp = SelectObject(hdc, hPen);
    MoveTo(hdc, 10, 352); LineTo(hdc, 10, 68); LineTo(hdc, 418, 68);
    SelectObject(hdc, oldp);
    DeleteObject(hPen);

    doc = (char FAR *)GlobalLock(g_hDoc);
    x = 16; y = 76;
    ch_s[1] = '\0';
    for (i = 0; doc && i <= g_doc_len; i++) {
        /* Draw any caret positioned at i */
        for (s = 0; s < NUM_SITES; s++) {
            if (g_carets[s].pos == i && y + ch_h < 350) {
                hPen = CreatePen(PS_SOLID, 2, g_carets[s].color);
                oldp = SelectObject(hdc, hPen);
                MoveTo(hdc, x, y);
                LineTo(hdc, x, y + ch_h - 1);
                SelectObject(hdc, oldp);
                DeleteObject(hPen);
                if (s > 0 && y > 72) {
                    hBr = CreateSolidBrush(g_carets[s].color);
                    rc.left = x; rc.top = y - 10; rc.right = x + 32; rc.bottom = y;
                    FillRect(hdc, &rc, hBr);
                    DeleteObject(hBr);
                    SetTextColor(hdc, RGB(255, 255, 255));
                    TextOut(hdc, x + 2, y - 11, g_carets[s].name, 3);
                }
            }
        }
        if (i == g_doc_len) break;
        if (doc[i] == '\n') {
            x = 16;
            y += ch_h;
            continue;
        }
        if (y + ch_h < 350) {
            if ((int)i == g_last_hl_pos && g_last_hl_site > 0) {
                SetTextColor(hdc, g_carets[g_last_hl_site].color);
            } else {
                SetTextColor(hdc, RGB(16, 16, 32));
            }
            ch_s[0] = doc[i];
            TextOut(hdc, x, y, ch_s, 1);
        }
        x += cw;
        if (x + cw > 410) {
            x = 16;
            y += ch_h;
        }
    }
    if (doc) GlobalUnlock(g_hDoc);

    /* Right Op-Log pane */
    hBr = CreateSolidBrush(RGB(18, 24, 34));
    rc.left = 426; rc.top = 68; rc.right = 638; rc.bottom = 352;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(0, 255, 192));
    lstrcpy(line, "LIVE OP-LOG (INS/DEL)");
    TextOut(hdc, 434, 74, line, lstrlen(line));

    ops = (EDITOP FAR *)GlobalLock(g_hOps);
    start = (g_op_count > 14) ? (g_op_count - 14) : 0;
    y = 96;
    for (i = start; ops && i < g_op_count; i++) {
        sc = ops[i].ch;
        if (sc < 32 || sc > 126) sc = '.';
        SetTextColor(hdc, g_carets[ops[i].site & 3].color);
        if (ops[i].kind == OP_INS) {
            sprintf(line, "#%03u %-5s INS(%u,'%c')",
                    ops[i].seq, g_carets[ops[i].site & 3].name, ops[i].pos, sc);
        } else {
            sprintf(line, "#%03u %-5s DEL(%u,%u)",
                    ops[i].seq, g_carets[ops[i].site & 3].name, ops[i].pos, ops[i].len);
        }
        TextOut(hdc, 434, y, line, lstrlen(line));
        y += 17;
    }
    if (ops) GlobalUnlock(g_hOps);

    /* Footer */
    SetTextColor(hdc, RGB(0, 0, 80));
    TextOut(hdc, 12, 360, g_status, lstrlen(g_status));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(ANSI_FIXED_FONT);
        g_hBtnSim = CreateWindow("BUTTON", "Sim: ON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                 10, 38, 68, 22, hWnd, (HMENU)ID_BTN_SIM, g_hInst, NULL);
        CreateWindow("BUTTON", "Undo", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     82, 38, 52, 22, hWnd, (HMENU)ID_BTN_UNDO, g_hInst, NULL);
        CreateWindow("BUTTON", "Save", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     138, 38, 50, 22, hWnd, (HMENU)ID_BTN_SAVE, g_hInst, NULL);
        CreateWindow("BUTTON", "Load", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     192, 38, 50, 22, hWnd, (HMENU)ID_BTN_LOAD, g_hInst, NULL);
        g_hEditUrl = CreateWindow("EDIT", g_url,
                                  WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                  248, 38, 296, 22, hWnd, (HMENU)ID_EDIT_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Sync TLS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     550, 38, 86, 22, hWnd, (HMENU)ID_BTN_SYNC, g_hInst, NULL);

        g_hDoc = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, DOC_CAP);
        g_hOps = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (unsigned long)MAX_OPS * sizeof(EDITOP));
        seed_doc();
        SetTimer(hWnd, IDT_SIM, 450, NULL);
        return 0;

    case WM_LBUTTONDOWN:
        SetFocus(hWnd);
        return 0;

    case WM_CHAR:
        if (wParam == 8) {
            if (g_carets[0].pos > 0) {
                op_delete(0, g_carets[0].pos - 1, 1, 1);
                wsprintf(g_status, "Local DEL(%u,1) seq=%u", g_carets[0].pos, g_op_seq - 1);
            }
        } else if (wParam == 13) {
            op_insert(0, g_carets[0].pos, '\n', 1);
            wsprintf(g_status, "Local INS(%u,'\\n') seq=%u", g_carets[0].pos - 1, g_op_seq - 1);
        } else if (wParam >= 32 && wParam < 127) {
            op_insert(0, g_carets[0].pos, (char)wParam, 1);
            wsprintf(g_status, "Local INS(%u,'%c') seq=%u",
                     g_carets[0].pos - 1, (char)wParam, g_op_seq - 1);
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_KEYDOWN:
        switch (wParam) {
        case VK_LEFT:
            if (g_carets[0].pos > 0) g_carets[0].pos--;
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case VK_RIGHT:
            if (g_carets[0].pos < g_doc_len) g_carets[0].pos++;
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case VK_HOME:
            g_carets[0].pos = 0;
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case VK_END:
            g_carets[0].pos = g_doc_len;
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case VK_DELETE:
            if (g_carets[0].pos < g_doc_len) {
                op_delete(0, g_carets[0].pos, 1, 1);
                InvalidateRect(hWnd, NULL, FALSE);
            }
            break;
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_SIM:
            g_sim_on = !g_sim_on;
            SetWindowText(g_hBtnSim, g_sim_on ? "Sim: ON" : "Sim: OFF");
            SetFocus(hWnd);
            break;
        case ID_BTN_UNDO:
            undo_last_op();
            SetFocus(hWnd);
            break;
        case ID_BTN_SAVE:
            save_doc_file();
            SetFocus(hWnd);
            break;
        case ID_BTN_LOAD:
            load_doc_file();
            SetFocus(hWnd);
            break;
        case ID_BTN_SYNC:
            sync_tls();
            SetFocus(hWnd);
            break;
        }
        return 0;

    case WM_TIMER:
        if (wParam == IDT_SIM) {
            sim_peer_tick();
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_SIM);
        if (g_hDoc) GlobalFree(g_hDoc);
        if (g_hOps) GlobalFree(g_hOps);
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
    lstrcpy(g_url, "https://10.0.2.2:8443/docs/sync");
    lstrcpy(g_status, "Ready - click canvas & type, or watch simulated peers");

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_IBEAM);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Docs92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Docs92Class", "DOCS92 - Collaborative Diff Editor",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                        50, 55, 654, 412, NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
