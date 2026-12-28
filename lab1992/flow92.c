#include <windows.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "net92.h"
#include "tls92.h"

/*
 * FLOW92.EXE - Visual Workflow Node Graph Editor for Windows 3.1
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Nodes: TRIGGER, HTTP GET, GEMINI, FILE SAVE, EXEC, NOTIFY.
 * Features: draggable nodes, cubic Bezier wires, step-by-step live runner,
 *           save/load C:\TMP\FLOW92.FLW, real net92/tls92 HTTP GET & Gemini.
 */

#define ID_BTN_TRIG   401
#define ID_BTN_HTTP   402
#define ID_BTN_GEM    403
#define ID_BTN_FILE   404
#define ID_BTN_EXEC   405
#define ID_BTN_NOTE   406
#define ID_BTN_WIRE   407
#define ID_BTN_DEL    408
#define ID_BTN_RUN    409
#define ID_BTN_SAVE   410
#define ID_BTN_LOAD   411
#define ID_BTN_CLR    412
#define ID_BTN_EDIT   413

#define ID_ED_TITLE   501
#define ID_ED_PARAM   502
#define ID_ED_OK      503
#define ID_ED_CANCEL  504

#define IDT_RUN       1

#define NT_TRIGGER    0
#define NT_HTTP       1
#define NT_GEMINI     2
#define NT_FILE       3
#define NT_EXEC       4
#define NT_NOTIFY     5

#define ST_IDLE       0
#define ST_RUN        1
#define ST_OK         2
#define ST_ERR        3

#define MAX_NODES     14
#define MAX_EDGES     24
#define NODE_W        126
#define NODE_H        58
#define CANVAS_Y      38
#define LOG_H         74
#define FLOW_FILE     "C:\\TMP\\FLOW92.FLW"
#define FLOW_OUT      "C:\\TMP\\FLOWOUT.TXT"
#define RAW_CAP       16384UL
#define REQ_CAP       2048UL

typedef struct {
    int  active;
    int  type;
    int  x;
    int  y;
    int  status;
    char title[24];
    char param[96];
} FLOW_NODE;

typedef struct {
    int src;
    int dst;
} FLOW_EDGE;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hDlg;
static HWND      g_hEdTitle;
static HWND      g_hEdParam;
static HFONT     g_hFontTitle;
static HFONT     g_hFontUI;
static HFONT     g_hFontMono;

static FLOW_NODE g_nodes[MAX_NODES];
static FLOW_EDGE g_edges[MAX_EDGES];
static int       g_nEdges = 0;

static int       g_sel = -1;
static int       g_drag = -1;
static int       g_drag_dx = 0;
static int       g_drag_dy = 0;
static int       g_wire_mode = 0;
static int       g_wire_src = -1;
static int       g_edit_idx = -1;

static int       g_run_order[MAX_NODES];
static int       g_run_len = 0;
static int       g_run_pos = 0;
static int       g_running = 0;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hReq;
static char      g_payload[512];
static char      g_log[3][120];
static char      g_gem_key[160];

static void copy_s(char *dst, const char *src, int n) {
    int i;
    if (n <= 0) return;
    for (i = 0; i < n - 1 && src[i]; i++) dst[i] = src[i];
    dst[i] = '\0';
}

static void add_log(const char *msg) {
    copy_s(g_log[0], g_log[1], 120);
    copy_s(g_log[1], g_log[2], 120);
    copy_s(g_log[2], msg, 120);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static const char *type_name(int t) {
    switch (t) {
    case NT_TRIGGER: return "TRIGGER";
    case NT_HTTP:    return "HTTP GET";
    case NT_GEMINI:  return "GEMINI";
    case NT_FILE:    return "FILE SAVE";
    case NT_EXEC:    return "EXEC";
    case NT_NOTIFY:  return "NOTIFY";
    }
    return "NODE";
}

static COLORREF type_color(int t) {
    switch (t) {
    case NT_TRIGGER: return RGB(0, 132, 118);
    case NT_HTTP:    return RGB(32, 92, 168);
    case NT_GEMINI:  return RGB(128, 64, 168);
    case NT_FILE:    return RGB(184, 112, 24);
    case NT_EXEC:    return RGB(176, 52, 52);
    case NT_NOTIFY:  return RGB(40, 132, 64);
    }
    return RGB(90, 90, 90);
}

static void read_env_key(const char *name, char *out, int out_max) {
    LPSTR env;
    int nlen;
    int i;

    out[0] = '\0';
    nlen = lstrlen((LPSTR)name);
    env = GetDOSEnvironment();
    if (!env) return;
    while (*env) {
        if (lstrlen(env) > nlen && env[nlen] == '=') {
            int ok;
            ok = 1;
            for (i = 0; i < nlen; i++) {
                char a;
                char b;
                a = env[i];
                b = name[i];
                if (a >= 'a' && a <= 'z') a = (char)(a - 32);
                if (b >= 'a' && b <= 'z') b = (char)(b - 32);
                if (a != b) { ok = 0; break; }
            }
            if (ok) {
                for (i = 0; i < out_max - 1 && env[nlen + 1 + i]; i++) {
                    out[i] = env[nlen + 1 + i];
                }
                out[i] = '\0';
                return;
            }
        }
        env += lstrlen(env) + 1;
    }
}

static int add_node(int type, int x, int y, const char *title, const char *param) {
    int i;
    for (i = 0; i < MAX_NODES; i++) {
        if (!g_nodes[i].active) {
            g_nodes[i].active = 1;
            g_nodes[i].type = type;
            g_nodes[i].x = x;
            g_nodes[i].y = y;
            g_nodes[i].status = ST_IDLE;
            copy_s(g_nodes[i].title, title ? title : type_name(type), 24);
            copy_s(g_nodes[i].param, param ? param : "", 96);
            g_sel = i;
            return i;
        }
    }
    return -1;
}

static void add_edge(int src, int dst) {
    int i;
    if (src < 0 || dst < 0 || src == dst) return;
    if (g_nEdges >= MAX_EDGES) return;
    for (i = 0; i < g_nEdges; i++) {
        if (g_edges[i].src == src && g_edges[i].dst == dst) return;
    }
    g_edges[g_nEdges].src = src;
    g_edges[g_nEdges].dst = dst;
    g_nEdges++;
}

static void load_demo_graph(void) {
    int i;
    int a, b, c, d;

    for (i = 0; i < MAX_NODES; i++) g_nodes[i].active = 0;
    g_nEdges = 0;

    a = add_node(NT_TRIGGER, 28,  100, "Start Trigger", "Manual / Timer");
    b = add_node(NT_HTTP,    204,  86, "Fetch Height",  "https://mempool.space/api/blocks/tip/height");
    c = add_node(NT_FILE,    392, 134, "Save Result",   FLOW_OUT);
    d = add_node(NT_NOTIFY,  574, 100, "Notify User",   "Flow finished!");

    add_edge(a, b);
    add_edge(b, c);
    add_edge(c, d);
    g_sel = a;
    add_log("Demo workflow loaded (4 nodes, 3 Bezier wires).");
}

static int parse_url(const char *url, char *host, int hmax, char *path, int pmax, int *is_tls, unsigned int *port) {
    const char *p;
    int i;

    *is_tls = 0;
    *port = 80;
    p = url;
    if (strncmp(p, "https://", 8) == 0) {
        *is_tls = 1;
        *port = 443;
        p += 8;
    } else if (strncmp(p, "http://", 7) == 0) {
        p += 7;
    }
    i = 0;
    while (*p && *p != '/' && *p != ':' && i < hmax - 1) {
        host[i++] = *p++;
    }
    host[i] = '\0';
    if (*p == ':') {
        unsigned int pv;
        p++;
        pv = 0;
        while (*p >= '0' && *p <= '9') {
            pv = pv * 10 + (unsigned int)(*p - '0');
            p++;
        }
        if (pv > 0) *port = pv;
    }
    if (*p == '/') {
        copy_s(path, p, pmax);
    } else {
        copy_s(path, "/", pmax);
    }
    return host[0] ? 1 : 0;
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static int do_http_get(const char *url, char *out_snippet, int out_max) {
    char host[80];
    char path[160];
    int is_tls;
    unsigned int port;
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *req;
    char FAR *raw;
    unsigned int rlen;
    unsigned int total;
    int got;
    char near_buf[512];
    char FAR *body;
    unsigned int i;

    if (!parse_url(url, host, sizeof(host), path, sizeof(path), &is_tls, &port)) {
        copy_s(out_snippet, "Invalid URL", out_max);
        return 0;
    }
    if (net92_init() != NET92_OK) {
        wsprintf(out_snippet, "Offline (NE2000 unavailable) - demo payload for %s", (LPSTR)host);
        return 1;
    }
    if (net92_dns(host, ip) != NET92_OK) {
        wsprintf(out_snippet, "DNS failed: %s", (LPSTR)host);
        return 0;
    }
    if (net92_tcp_connect(&tcp, ip, port, 5000) != NET92_OK) {
        wsprintf(out_snippet, "TCP connect failed: %s:%u", (LPSTR)host, port);
        return 0;
    }

    req = (char FAR *)GlobalLock(g_hReq);
    raw = (char FAR *)GlobalLock(g_hRaw);
    if (!req || !raw) {
        if (req) GlobalUnlock(g_hReq);
        if (raw) GlobalUnlock(g_hRaw);
        net92_tcp_close(&tcp);
        return 0;
    }

    wsprintf(req, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: FLOW92/1.0\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n",
             (LPSTR)path, (LPSTR)host);
    rlen = (unsigned int)lstrlen(req);
    total = 0;

    if (is_tls) {
        tls = NULL;
        if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) != TLS92_OK) {
            copy_s(out_snippet, tls92_global_err(), out_max);
            GlobalUnlock(g_hReq);
            GlobalUnlock(g_hRaw);
            net92_tcp_close(&tcp);
            return 0;
        }
        {
            unsigned int off;
            off = 0;
            while (off < rlen) {
                unsigned int ch;
                unsigned int k;
                ch = rlen - off;
                if (ch > sizeof(near_buf)) ch = sizeof(near_buf);
                for (k = 0; k < ch; k++) near_buf[k] = req[off + k];
                tls92_send(tls, (const unsigned char *)near_buf, ch);
                off += ch;
            }
        }
        while (total < (unsigned int)(RAW_CAP - 1)) {
            got = tls92_recv(tls, (unsigned char *)near_buf, sizeof(near_buf), 4000);
            if (got <= 0) break;
            if (total + (unsigned int)got >= (unsigned int)(RAW_CAP - 1)) {
                got = (int)((unsigned int)(RAW_CAP - 1) - total);
            }
            for (i = 0; i < (unsigned int)got; i++) raw[total + i] = near_buf[i];
            total += (unsigned int)got;
        }
        tls92_close(tls);
    } else {
        {
            unsigned int off;
            off = 0;
            while (off < rlen) {
                unsigned int ch;
                unsigned int k;
                ch = rlen - off;
                if (ch > sizeof(near_buf)) ch = sizeof(near_buf);
                for (k = 0; k < ch; k++) near_buf[k] = req[off + k];
                net92_tcp_send(&tcp, (const unsigned char *)near_buf, ch);
                off += ch;
            }
        }
        while (total < (unsigned int)(RAW_CAP - 1)) {
            got = net92_tcp_recv(&tcp, (unsigned char *)near_buf, sizeof(near_buf), 4000);
            if (got <= 0) break;
            if (total + (unsigned int)got >= (unsigned int)(RAW_CAP - 1)) {
                got = (int)((unsigned int)(RAW_CAP - 1) - total);
            }
            for (i = 0; i < (unsigned int)got; i++) raw[total + i] = near_buf[i];
            total += (unsigned int)got;
        }
    }
    raw[total] = '\0';
    net92_tcp_close(&tcp);

    body = raw;
    for (i = 0; i + 3 < total; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            body = raw + i + 4;
            break;
        }
    }
    for (i = 0; i < (unsigned int)(out_max - 1) && body[i]; i++) {
        char ch;
        ch = body[i];
        if (ch == '\r' || ch == '\n') ch = ' ';
        out_snippet[i] = ch;
    }
    out_snippet[i] = '\0';

    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    return total > 0 ? 1 : 0;
}

static int do_gemini_step(const char *prompt, char *out_snippet, int out_max) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *req;
    char body[384];
    char hdr[384];
    char near_buf[256];
    int got;

    read_env_key("GEMINI_API_KEY", g_gem_key, sizeof(g_gem_key));
    if (!g_gem_key[0]) {
        wsprintf(out_snippet, "[Gemini offline/no key] Prompt: %s", (LPSTR)prompt);
        return 1;
    }
    if (net92_init() != NET92_OK || net92_dns("generativelanguage.googleapis.com", ip) != NET92_OK) {
        copy_s(out_snippet, "[Gemini] network unavailable", out_max);
        return 0;
    }
    if (net92_tcp_connect(&tcp, ip, 443, 5000) != NET92_OK) {
        copy_s(out_snippet, "[Gemini] TCP connect failed", out_max);
        return 0;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, "generativelanguage.googleapis.com") != TLS92_OK) {
        net92_tcp_close(&tcp);
        copy_s(out_snippet, tls92_global_err(), out_max);
        return 0;
    }

    req = (char FAR *)GlobalLock(g_hReq);
    wsprintf(body, "{\"contents\":[{\"parts\":[{\"text\":\"%s\"}]}]}", (LPSTR)prompt);
    wsprintf(hdr, "POST /v1beta/models/gemini-2.0-flash:generateContent HTTP/1.0\r\n"
                  "Host: generativelanguage.googleapis.com\r\n"
                  "x-goog-api-key: %s\r\n"
                  "Content-Type: application/json\r\n"
                  "Content-Length: %d\r\nConnection: close\r\n\r\n",
             (LPSTR)g_gem_key, lstrlen((LPSTR)body));
    if (req) {
        unsigned int off;
        unsigned int tlen;
        lstrcpy(req, (LPSTR)hdr);
        lstrcat(req, (LPSTR)body);
        tlen = (unsigned int)lstrlen(req);
        off = 0;
        while (off < tlen) {
            unsigned int ch;
            unsigned int k;
            ch = tlen - off;
            if (ch > sizeof(near_buf)) ch = sizeof(near_buf);
            for (k = 0; k < ch; k++) near_buf[k] = req[off + k];
            tls92_send(tls, (const unsigned char *)near_buf, ch);
            off += ch;
        }
        memset(hdr, 0, sizeof(hdr));
        GlobalUnlock(g_hReq);
    }
    got = tls92_recv(tls, (unsigned char *)near_buf, sizeof(near_buf) - 1, 5000);
    if (got > 0) {
        near_buf[got] = '\0';
        copy_s(out_snippet, near_buf, out_max);
    } else {
        copy_s(out_snippet, "Gemini empty reply", out_max);
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);
    memset(g_gem_key, 0, sizeof(g_gem_key));
    return got > 0 ? 1 : 0;
}

static void run_node_step(int idx) {
    FLOW_NODE *n;
    FILE *fp;
    char msg[120];
    int ok;

    n = &g_nodes[idx];
    n->status = ST_RUN;
    InvalidateRect(g_hWnd, NULL, FALSE);
    UpdateWindow(g_hWnd);

    ok = 1;
    switch (n->type) {
    case NT_TRIGGER:
        wsprintf(g_payload, "Triggered: %s", (LPSTR)(n->param[0] ? n->param : "GO"));
        wsprintf(msg, "[OK] TRIGGER -> %s", (LPSTR)g_payload);
        break;
    case NT_HTTP:
        ok = do_http_get(n->param[0] ? n->param : "http://10.0.2.2/", g_payload, sizeof(g_payload));
        wsprintf(msg, "[%s] HTTP -> %.78s", (LPSTR)(ok ? "OK" : "ERR"), (LPSTR)g_payload);
        break;
    case NT_GEMINI:
        ok = do_gemini_step(n->param[0] ? n->param : g_payload, g_payload, sizeof(g_payload));
        wsprintf(msg, "[%s] GEMINI -> %.74s", (LPSTR)(ok ? "OK" : "ERR"), (LPSTR)g_payload);
        break;
    case NT_FILE:
        fp = fopen(n->param[0] ? n->param : FLOW_OUT, "w");
        if (fp) {
            fputs(g_payload, fp);
            fputs("\n", fp);
            fclose(fp);
            wsprintf(msg, "[OK] FILE SAVE -> %s", (LPSTR)(n->param[0] ? n->param : FLOW_OUT));
        } else {
            ok = 0;
            wsprintf(msg, "[ERR] Could not write %s", (LPSTR)(n->param[0] ? n->param : FLOW_OUT));
        }
        break;
    case NT_EXEC:
        if (n->param[0]) {
            wsprintf(msg, "Run command from EXEC node?\r\n%s", (LPSTR)n->param);
            if (MessageBox(g_hWnd, msg, "FLOW92 Exec Gate", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
                UINT rc;
                rc = WinExec((LPSTR)n->param, SW_SHOWNORMAL);
                ok = (rc >= 32) ? 1 : 0;
                wsprintf(msg, "[%s] EXEC rc=%u %s", (LPSTR)(ok ? "OK" : "ERR"), rc, (LPSTR)n->param);
            } else {
                wsprintf(msg, "[SKIP] EXEC cancelled by user");
            }
        } else {
            wsprintf(msg, "[OK] EXEC (empty command skipped)");
        }
        break;
    case NT_NOTIFY:
        wsprintf(msg, "[OK] NOTIFY: %s | %.54s",
                 (LPSTR)(n->param[0] ? n->param : "Done"), (LPSTR)g_payload);
        break;
    }

    n->status = ok ? ST_OK : ST_ERR;
    add_log(msg);
}

static void start_run(void) {
    int indeg[MAX_NODES];
    int used[MAX_NODES];
    int i;
    int j;
    int picked;

    g_run_len = 0;
    g_run_pos = 0;
    for (i = 0; i < MAX_NODES; i++) {
        indeg[i] = 0;
        used[i] = 0;
        if (g_nodes[i].active) g_nodes[i].status = ST_IDLE;
    }
    for (i = 0; i < g_nEdges; i++) {
        if (g_nodes[g_edges[i].src].active && g_nodes[g_edges[i].dst].active) {
            indeg[g_edges[i].dst]++;
        }
    }
    for (j = 0; j < MAX_NODES; j++) {
        picked = -1;
        for (i = 0; i < MAX_NODES; i++) {
            if (g_nodes[i].active && !used[i] && indeg[i] == 0) {
                picked = i;
                break;
            }
        }
        if (picked < 0) {
            for (i = 0; i < MAX_NODES; i++) {
                if (g_nodes[i].active && !used[i]) {
                    picked = i;
                    break;
                }
            }
        }
        if (picked < 0) break;
        used[picked] = 1;
        g_run_order[g_run_len++] = picked;
        for (i = 0; i < g_nEdges; i++) {
            if (g_edges[i].src == picked) indeg[g_edges[i].dst]--;
        }
    }

    if (g_run_len == 0) {
        add_log("No nodes to execute.");
        return;
    }
    g_running = 1;
    SetTimer(g_hWnd, IDT_RUN, 350, NULL);
    add_log("Running workflow step-by-step...");
}

static void save_flow(void) {
    FILE *fp;
    int i;

    fp = fopen(FLOW_FILE, "w");
    if (!fp) {
        add_log("Failed to save " FLOW_FILE);
        return;
    }
    for (i = 0; i < MAX_NODES; i++) {
        if (g_nodes[i].active) {
            fprintf(fp, "N|%d|%d|%d|%d|%s|%s\n",
                    i, g_nodes[i].type, g_nodes[i].x, g_nodes[i].y,
                    g_nodes[i].title, g_nodes[i].param);
        }
    }
    for (i = 0; i < g_nEdges; i++) {
        fprintf(fp, "E|%d|%d\n", g_edges[i].src, g_edges[i].dst);
    }
    fclose(fp);
    add_log("Saved workflow to " FLOW_FILE);
}

static void load_flow(void) {
    FILE *fp;
    char line[200];
    int i;
    int idx, t, x, y, s, d;
    char *p;
    char *q;

    fp = fopen(FLOW_FILE, "r");
    if (!fp) {
        add_log("No saved file found at " FLOW_FILE);
        return;
    }
    for (i = 0; i < MAX_NODES; i++) g_nodes[i].active = 0;
    g_nEdges = 0;

    while (fgets(line, sizeof(line), fp)) {
        int ln;
        ln = lstrlen((LPSTR)line);
        while (ln > 0 && (line[ln - 1] == '\r' || line[ln - 1] == '\n')) line[--ln] = '\0';
        if (line[0] == 'N' && line[1] == '|') {
            p = line + 2;
            idx = atoi(p);
            p = strchr(p, '|'); if (!p) continue; p++;
            t = atoi(p);
            p = strchr(p, '|'); if (!p) continue; p++;
            x = atoi(p);
            p = strchr(p, '|'); if (!p) continue; p++;
            y = atoi(p);
            p = strchr(p, '|'); if (!p) continue; p++;
            q = strchr(p, '|');
            if (idx >= 0 && idx < MAX_NODES) {
                g_nodes[idx].active = 1;
                g_nodes[idx].type = t;
                g_nodes[idx].x = x;
                g_nodes[idx].y = y;
                g_nodes[idx].status = ST_IDLE;
                if (q) {
                    *q = '\0';
                    copy_s(g_nodes[idx].title, p, 24);
                    copy_s(g_nodes[idx].param, q + 1, 96);
                } else {
                    copy_s(g_nodes[idx].title, p, 24);
                    g_nodes[idx].param[0] = '\0';
                }
            }
        } else if (line[0] == 'E' && line[1] == '|') {
            p = line + 2;
            s = atoi(p);
            p = strchr(p, '|'); if (!p) continue; p++;
            d = atoi(p);
            add_edge(s, d);
        }
    }
    fclose(fp);
    add_log("Loaded workflow from " FLOW_FILE);
}

static void draw_bezier_wire(HDC hdc, int x0, int y0, int x3, int y3, COLORREF col) {
    int dx;
    int x1, y1, x2, y2;
    int i;
    int steps;
    HPEN pen;
    HPEN oldp;

    dx = (x3 - x0) / 2;
    if (dx < 44 && dx > -44) dx = 44;
    if (dx < 0) dx = -dx;
    x1 = x0 + dx;
    y1 = y0;
    x2 = x3 - dx;
    y2 = y3;

    pen = CreatePen(PS_SOLID, 2, col);
    oldp = (HPEN)SelectObject(hdc, pen);
    MoveTo(hdc, x0, y0);
    steps = 18;
    for (i = 1; i <= steps; i++) {
        long t;
        long u;
        long b0, b1, b2, b3;
        int px, py;

        t = (long)i * 256L / steps;
        u = 256L - t;
        b0 = (u * u / 256L) * u / 256L;
        b1 = 3L * (u * u / 256L) * t / 256L;
        b2 = 3L * u * (t * t / 256L) / 256L;
        b3 = (t * t / 256L) * t / 256L;
        px = (int)((b0 * x0 + b1 * x1 + b2 * x2 + b3 * x3) / 256L);
        py = (int)((b0 * y0 + b1 * y1 + b2 * y2 + b3 * y3) / 256L);
        LineTo(hdc, px, py);
    }
    /* Arrowhead */
    LineTo(hdc, x3 - 6, y3 - 4);
    MoveTo(hdc, x3, y3);
    LineTo(hdc, x3 - 6, y3 + 4);
    SelectObject(hdc, oldp);
    DeleteObject(pen);
}

static int hit_node(int mx, int my) {
    int i;
    for (i = MAX_NODES - 1; i >= 0; i--) {
        if (g_nodes[i].active) {
            if (mx >= g_nodes[i].x && mx <= g_nodes[i].x + NODE_W &&
                my >= g_nodes[i].y && my <= g_nodes[i].y + NODE_H) {
                return i;
            }
        }
    }
    return -1;
}

LRESULT CALLBACK EditDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    (void)lParam;
    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Title:", WS_CHILD | WS_VISIBLE,
                     12, 14, 52, 18, hwnd, NULL, g_hInst, NULL);
        g_hEdTitle = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                  66, 12, 260, 22, hwnd, (HMENU)ID_ED_TITLE, g_hInst, NULL);
        CreateWindow("STATIC", "Param:", WS_CHILD | WS_VISIBLE,
                     12, 44, 52, 18, hwnd, NULL, g_hInst, NULL);
        g_hEdParam = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                  66, 42, 260, 22, hwnd, (HMENU)ID_ED_PARAM, g_hInst, NULL);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     166, 76, 76, 24, hwnd, (HMENU)ID_ED_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
                     250, 76, 76, 24, hwnd, (HMENU)ID_ED_CANCEL, g_hInst, NULL);
        return 0L;
    case WM_COMMAND:
        if (wParam == ID_ED_OK && g_edit_idx >= 0) {
            GetWindowText(g_hEdTitle, g_nodes[g_edit_idx].title, 24);
            GetWindowText(g_hEdParam, g_nodes[g_edit_idx].param, 96);
            DestroyWindow(hwnd);
            g_hDlg = NULL;
            InvalidateRect(g_hWnd, NULL, FALSE);
        } else if (wParam == ID_ED_CANCEL) {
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

static void open_edit_dlg(int idx) {
    if (idx < 0 || !g_nodes[idx].active) return;
    g_edit_idx = idx;
    if (g_hDlg && IsWindow(g_hDlg)) DestroyWindow(g_hDlg);
    g_hDlg = CreateWindow("Flow92DlgClass", "Edit Node",
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                          180, 160, 348, 138, g_hWnd, NULL, g_hInst, NULL);
    if (g_hDlg) {
        SetWindowText(g_hEdTitle, g_nodes[idx].title);
        SetWindowText(g_hEdParam, g_nodes[idx].param);
        ShowWindow(g_hDlg, SW_SHOW);
        SetFocus(g_hEdParam);
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    RECT nr;
    HBRUSH br;
    HPEN pen;
    HPEN oldp;
    int i;
    int mx;
    int my;
    int hit;
    int nx;
    int ny;
    char badge[16];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hRaw = GlobalAlloc(GMEM_MOVEABLE, RAW_CAP);
        g_hReq = GlobalAlloc(GMEM_MOVEABLE, REQ_CAP);
        g_hFontTitle = CreateFont(-12, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontUI = CreateFont(-11, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        CreateWindow("BUTTON", "+Trig",   WS_CHILD | WS_VISIBLE,   6, 6, 48, 24, hwnd, (HMENU)ID_BTN_TRIG, g_hInst, NULL);
        CreateWindow("BUTTON", "+HTTP",   WS_CHILD | WS_VISIBLE,  56, 6, 50, 24, hwnd, (HMENU)ID_BTN_HTTP, g_hInst, NULL);
        CreateWindow("BUTTON", "+Gem",    WS_CHILD | WS_VISIBLE, 108, 6, 48, 24, hwnd, (HMENU)ID_BTN_GEM,  g_hInst, NULL);
        CreateWindow("BUTTON", "+File",   WS_CHILD | WS_VISIBLE, 158, 6, 46, 24, hwnd, (HMENU)ID_BTN_FILE, g_hInst, NULL);
        CreateWindow("BUTTON", "+Exec",   WS_CHILD | WS_VISIBLE, 206, 6, 48, 24, hwnd, (HMENU)ID_BTN_EXEC, g_hInst, NULL);
        CreateWindow("BUTTON", "+Note",   WS_CHILD | WS_VISIBLE, 256, 6, 48, 24, hwnd, (HMENU)ID_BTN_NOTE, g_hInst, NULL);
        CreateWindow("BUTTON", "Wire",    WS_CHILD | WS_VISIBLE, 314, 6, 46, 24, hwnd, (HMENU)ID_BTN_WIRE, g_hInst, NULL);
        CreateWindow("BUTTON", "Edit",    WS_CHILD | WS_VISIBLE, 362, 6, 42, 24, hwnd, (HMENU)ID_BTN_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "Del",     WS_CHILD | WS_VISIBLE, 406, 6, 38, 24, hwnd, (HMENU)ID_BTN_DEL,  g_hInst, NULL);
        CreateWindow("BUTTON", "Run",     WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 454, 6, 48, 24, hwnd, (HMENU)ID_BTN_RUN, g_hInst, NULL);
        CreateWindow("BUTTON", "Save",    WS_CHILD | WS_VISIBLE, 510, 6, 46, 24, hwnd, (HMENU)ID_BTN_SAVE, g_hInst, NULL);
        CreateWindow("BUTTON", "Load",    WS_CHILD | WS_VISIBLE, 558, 6, 46, 24, hwnd, (HMENU)ID_BTN_LOAD, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",   WS_CHILD | WS_VISIBLE, 606, 6, 48, 24, hwnd, (HMENU)ID_BTN_CLR,  g_hInst, NULL);

        load_demo_graph();
        return 0L;

    case WM_TIMER:
        if (wParam == IDT_RUN && g_running) {
            if (g_run_pos < g_run_len) {
                run_node_step(g_run_order[g_run_pos++]);
            } else {
                g_running = 0;
                KillTimer(hwnd, IDT_RUN);
                add_log("Workflow completed.");
            }
        }
        return 0L;

    case WM_COMMAND:
        nx = 40 + (g_sel >= 0 ? (g_sel * 28) % 240 : 0);
        ny = 70 + (g_sel >= 0 ? (g_sel * 22) % 140 : 0);
        switch (wParam) {
        case ID_BTN_TRIG: add_node(NT_TRIGGER, nx, ny, "Trigger", "manual"); break;
        case ID_BTN_HTTP: add_node(NT_HTTP, nx, ny, "HTTP GET", "https://mempool.space/api/blocks/tip/height"); break;
        case ID_BTN_GEM:  add_node(NT_GEMINI, nx, ny, "Gemini", "Summarize in 1 line"); break;
        case ID_BTN_FILE: add_node(NT_FILE, nx, ny, "Save File", FLOW_OUT); break;
        case ID_BTN_EXEC: add_node(NT_EXEC, nx, ny, "Exec App", "C:\\WINDOWS\\NOTEPAD.EXE"); break;
        case ID_BTN_NOTE: add_node(NT_NOTIFY, nx, ny, "Notify", "Done"); break;
        case ID_BTN_WIRE:
            g_wire_mode = !g_wire_mode;
            g_wire_src = -1;
            add_log(g_wire_mode ? "Wire mode ON: click source node then target node." : "Wire mode OFF.");
            break;
        case ID_BTN_EDIT:
            open_edit_dlg(g_sel);
            break;
        case ID_BTN_DEL:
            if (g_sel >= 0 && g_nodes[g_sel].active) {
                int dst;
                g_nodes[g_sel].active = 0;
                dst = 0;
                for (i = 0; i < g_nEdges; i++) {
                    if (g_edges[i].src != g_sel && g_edges[i].dst != g_sel) {
                        g_edges[dst++] = g_edges[i];
                    }
                }
                g_nEdges = dst;
                g_sel = -1;
            }
            break;
        case ID_BTN_RUN:  start_run(); break;
        case ID_BTN_SAVE: save_flow(); break;
        case ID_BTN_LOAD: load_flow(); break;
        case ID_BTN_CLR:
            for (i = 0; i < MAX_NODES; i++) g_nodes[i].active = 0;
            g_nEdges = 0;
            g_sel = -1;
            add_log("Canvas cleared.");
            break;
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0L;

    case WM_LBUTTONDOWN:
        mx = LOWORD(lParam);
        my = HIWORD(lParam);
        hit = hit_node(mx, my);
        if (g_wire_mode) {
            if (hit >= 0) {
                if (g_wire_src < 0) {
                    g_wire_src = hit;
                    add_log("Wire source selected. Now click destination node.");
                } else {
                    add_edge(g_wire_src, hit);
                    g_wire_src = -1;
                    g_wire_mode = 0;
                    add_log("Wire connected.");
                }
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0L;
        }
        if (hit >= 0) {
            g_sel = hit;
            g_drag = hit;
            g_drag_dx = mx - g_nodes[hit].x;
            g_drag_dy = my - g_nodes[hit].y;
            SetCapture(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0L;

    case WM_LBUTTONDBLCLK:
        mx = LOWORD(lParam);
        my = HIWORD(lParam);
        hit = hit_node(mx, my);
        if (hit >= 0) open_edit_dlg(hit);
        return 0L;

    case WM_MOUSEMOVE:
        if (g_drag >= 0) {
            GetClientRect(hwnd, &rc);
            mx = LOWORD(lParam) - g_drag_dx;
            my = HIWORD(lParam) - g_drag_dy;
            if (mx < 4) mx = 4;
            if (my < CANVAS_Y + 4) my = CANVAS_Y + 4;
            if (mx > rc.right - NODE_W - 4) mx = rc.right - NODE_W - 4;
            if (my > rc.bottom - LOG_H - NODE_H - 4) my = rc.bottom - LOG_H - NODE_H - 4;
            g_nodes[g_drag].x = mx;
            g_nodes[g_drag].y = my;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0L;

    case WM_LBUTTONUP:
        if (g_drag >= 0) {
            g_drag = -1;
            ReleaseCapture();
        }
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);

        /* Toolbar strip */
        SetRect(&nr, 0, 0, rc.right, CANVAS_Y);
        br = CreateSolidBrush(RGB(210, 218, 226));
        FillRect(hdc, &nr, br);
        DeleteObject(br);

        /* Dark grid canvas */
        SetRect(&nr, 0, CANVAS_Y, rc.right, rc.bottom - LOG_H);
        br = CreateSolidBrush(RGB(24, 32, 46));
        FillRect(hdc, &nr, br);
        DeleteObject(br);

        pen = CreatePen(PS_DOT, 1, RGB(44, 58, 78));
        oldp = (HPEN)SelectObject(hdc, pen);
        for (i = 24; i < rc.right; i += 24) {
            MoveTo(hdc, i, CANVAS_Y);
            LineTo(hdc, i, rc.bottom - LOG_H);
        }
        for (i = CANVAS_Y + 24; i < rc.bottom - LOG_H; i += 24) {
            MoveTo(hdc, 0, i);
            LineTo(hdc, rc.right, i);
        }
        SelectObject(hdc, oldp);
        DeleteObject(pen);

        /* Draw Bezier wires */
        for (i = 0; i < g_nEdges; i++) {
            int s;
            int d;
            COLORREF wc;
            s = g_edges[i].src;
            d = g_edges[i].dst;
            if (g_nodes[s].active && g_nodes[d].active) {
                wc = (g_nodes[s].status == ST_OK) ? RGB(0, 224, 160) : RGB(96, 176, 232);
                draw_bezier_wire(hdc,
                                 g_nodes[s].x + NODE_W, g_nodes[s].y + NODE_H / 2,
                                 g_nodes[d].x, g_nodes[d].y + NODE_H / 2,
                                 wc);
            }
        }

        /* Draw nodes */
        SetBkMode(hdc, TRANSPARENT);
        for (i = 0; i < MAX_NODES; i++) {
            COLORREF hdr;
            COLORREF bdr;
            if (!g_nodes[i].active) continue;

            hdr = type_color(g_nodes[i].type);
            bdr = (i == g_sel) ? RGB(255, 224, 96) : RGB(156, 178, 204);
            if (g_nodes[i].status == ST_RUN) bdr = RGB(255, 196, 48);
            else if (g_nodes[i].status == ST_OK) bdr = RGB(64, 232, 148);
            else if (g_nodes[i].status == ST_ERR) bdr = RGB(255, 96, 96);

            /* Shadow */
            SetRect(&nr, g_nodes[i].x + 3, g_nodes[i].y + 3,
                    g_nodes[i].x + NODE_W + 3, g_nodes[i].y + NODE_H + 3);
            br = CreateSolidBrush(RGB(12, 16, 24));
            FillRect(hdc, &nr, br);
            DeleteObject(br);

            /* Body */
            SetRect(&nr, g_nodes[i].x, g_nodes[i].y,
                    g_nodes[i].x + NODE_W, g_nodes[i].y + NODE_H);
            br = CreateSolidBrush(RGB(238, 242, 248));
            FillRect(hdc, &nr, br);
            DeleteObject(br);

            /* Header */
            SetRect(&nr, g_nodes[i].x, g_nodes[i].y,
                    g_nodes[i].x + NODE_W, g_nodes[i].y + 18);
            br = CreateSolidBrush(hdr);
            FillRect(hdc, &nr, br);
            DeleteObject(br);

            pen = CreatePen(PS_SOLID, (i == g_sel || g_nodes[i].status == ST_RUN) ? 2 : 1, bdr);
            oldp = (HPEN)SelectObject(hdc, pen);
            SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, g_nodes[i].x, g_nodes[i].y,
                      g_nodes[i].x + NODE_W, g_nodes[i].y + NODE_H);
            SelectObject(hdc, oldp);
            DeleteObject(pen);

            /* Ports */
            br = CreateSolidBrush(RGB(255, 224, 96));
            SelectObject(hdc, br);
            Ellipse(hdc, g_nodes[i].x - 4, g_nodes[i].y + NODE_H / 2 - 4,
                    g_nodes[i].x + 4, g_nodes[i].y + NODE_H / 2 + 4);
            Ellipse(hdc, g_nodes[i].x + NODE_W - 4, g_nodes[i].y + NODE_H / 2 - 4,
                    g_nodes[i].x + NODE_W + 4, g_nodes[i].y + NODE_H / 2 + 4);
            DeleteObject(br);

            SelectObject(hdc, g_hFontTitle);
            SetTextColor(hdc, RGB(255, 255, 255));
            TextOut(hdc, g_nodes[i].x + 6, g_nodes[i].y + 2,
                    type_name(g_nodes[i].type), lstrlen((LPSTR)type_name(g_nodes[i].type)));

            badge[0] = '\0';
            if (g_nodes[i].status == ST_RUN) lstrcpy((LPSTR)badge, "RUN");
            else if (g_nodes[i].status == ST_OK) lstrcpy((LPSTR)badge, "OK");
            else if (g_nodes[i].status == ST_ERR) lstrcpy((LPSTR)badge, "ERR");
            if (badge[0]) {
                TextOut(hdc, g_nodes[i].x + NODE_W - 28, g_nodes[i].y + 2, badge, lstrlen((LPSTR)badge));
            }

            SelectObject(hdc, g_hFontUI);
            SetTextColor(hdc, RGB(20, 28, 40));
            TextOut(hdc, g_nodes[i].x + 6, g_nodes[i].y + 23,
                    g_nodes[i].title, lstrlen((LPSTR)g_nodes[i].title));
            SetTextColor(hdc, RGB(88, 100, 118));
            TextOut(hdc, g_nodes[i].x + 6, g_nodes[i].y + 39,
                    g_nodes[i].param, lstrlen((LPSTR)g_nodes[i].param) > 19 ? 19 : lstrlen((LPSTR)g_nodes[i].param));
        }

        /* Bottom execution log strip */
        SetRect(&nr, 0, rc.bottom - LOG_H, rc.right, rc.bottom);
        br = CreateSolidBrush(RGB(16, 22, 32));
        FillRect(hdc, &nr, br);
        DeleteObject(br);

        SelectObject(hdc, g_hFontMono);
        SetTextColor(hdc, RGB(144, 232, 180));
        TextOut(hdc, 10, rc.bottom - LOG_H + 6, "FLOW92 Log (dbl-click node to edit, drag to move):", 50);
        SetTextColor(hdc, RGB(220, 230, 244));
        for (i = 0; i < 3; i++) {
            TextOut(hdc, 10, rc.bottom - LOG_H + 24 + i * 16, g_log[i], lstrlen((LPSTR)g_log[i]));
        }

        EndPaint(hwnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hwnd, IDT_RUN);
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hReq) GlobalFree(g_hReq);
        if (g_hFontTitle) DeleteObject(g_hFontTitle);
        if (g_hFontUI) DeleteObject(g_hFontUI);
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
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Flow92Class";
    if (!RegisterClass(&wc)) return 0;

    dc.style = CS_HREDRAW | CS_VREDRAW;
    dc.lpfnWndProc = EditDlgProc;
    dc.cbClsExtra = 0;
    dc.cbWndExtra = 0;
    dc.hInstance = hInst;
    dc.hIcon = NULL;
    dc.hCursor = LoadCursor(NULL, IDC_ARROW);
    dc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    dc.lpszMenuName = NULL;
    dc.lpszClassName = "Flow92DlgClass";
    RegisterClass(&dc);

    hwnd = CreateWindow("Flow92Class",
                        "FLOW92 - Visual Workflow Graph Editor",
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
