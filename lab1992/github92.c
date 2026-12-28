#include <windows.h>
#include <string.h>
#include <direct.h>
#include "net92.h"
#include "tls92.h"

/*
 * GITHUB92.EXE - Direct TLS 1.3 GitHub Client & Local C 6.0 Builder
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Connects directly from Windows 3.1 to:
 *   https://api.github.com
 *   https://raw.githubusercontent.com
 * over NE2000 + net92 raw TCP + native TLS 1.3 (X25519 + ChaCha20-Poly1305).
 * Reads optional GITHUB_TOKEN from GetDOSEnvironment() or masked ES_PASSWORD
 * dialog (memory only; never written to disk or logs).
 */

#define ID_REPO         101
#define ID_BRANCH       102
#define ID_PATH         103
#define ID_BTN_COMMITS  104
#define ID_BTN_FILES    105
#define ID_BTN_DOWN     106
#define ID_BTN_BUILD    107
#define ID_BTN_TOKEN    108
#define ID_BTN_PING     109
#define ID_BTN_COPY     110
#define ID_LIST         111
#define ID_DETAIL       112

#define ID_TOK_EDIT     201
#define ID_TOK_OK       202
#define ID_TOK_CLR      203
#define ID_TOK_CANCEL   204

#define GH_API_HOST     "api.github.com"
#define GH_RAW_HOST     "raw.githubusercontent.com"
#define GH_DEFAULT_REPO "InterstellarLabsInc/win31future"
#define GH_DEFAULT_BR   "main"
#define GH_DEFAULT_PATH "lab1992"
#define GH_LOG_PATH     "C:\\LOGS\\GITHUB92.LOG"

#define GH_MAX_TOK      160
#define GH_MAX_ITEMS    40
#define GH_RAW_CAP      61440UL
#define GH_BODY_CAP     57344UL
#define GH_DISP_CAP     28672UL
#define GH_REQ_CAP      4096UL

#define MODE_NONE       0
#define MODE_COMMITS    1
#define MODE_FILES      2

typedef struct {
    char sha[42];
    char msg[96];
    char author[40];
    char date[16];
} GH_COMMIT;

typedef struct {
    char name[48];
    char path[128];
    int  is_dir;
    unsigned long size;
} GH_FILE;

typedef struct {
    char host[96];
    unsigned int port;
    char path[256];
} GH_URL;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hRepo;
static HWND      g_hBranch;
static HWND      g_hPath;
static HWND      g_hList;
static HWND      g_hDetail;
static HWND      g_hTokDlg;
static HWND      g_hTokEdit;
static HFONT     g_hFontUI;
static HFONT     g_hFontMono;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;
static HGLOBAL   g_hCommits;
static HGLOBAL   g_hFiles;

static char      g_token[GH_MAX_TOK];
static char      g_tok_badge[48];
static char      g_status[160];
static char      g_auto_cmd[128];
static char      g_last_saved[128];
static char      g_near_chunk[1024];

static int       g_list_mode = MODE_NONE;
static int       g_commit_count = 0;
static int       g_file_count = 0;
static int       g_net_ready = 0;
static int       g_online = 0;
static int       g_waiting = 0;
static int       g_tls_used = 0;
static int       g_last_http = 0;
static int       g_auto_mode = 0;
static unsigned long g_last_bytes = 0;

static char to_lower_ch(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static char to_upper_ch(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static int far_ieq_n(const char FAR *a, const char *b, unsigned int n) {
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (to_lower_ch(a[i]) != to_lower_ch(b[i])) {
            return 0;
        }
        if (a[i] == 0) {
            return 1;
        }
    }
    return 1;
}

static int far_eq_n(const char FAR *a, const char *b, unsigned int n) {
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
        if (a[i] == 0) {
            return 1;
        }
    }
    return 1;
}

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char ch) {
    if (*pos + 1 < cap) {
        dst[*pos] = ch;
        (*pos)++;
        dst[*pos] = 0;
    }
}

static void far_append_cstr(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s) {
    unsigned long i;
    i = 0;
    while (s[i] != 0 && *pos + 1 < cap) {
        dst[*pos] = s[i];
        (*pos)++;
        i++;
    }
    if (*pos < cap) {
        dst[*pos] = 0;
    }
}

static void far_append_ulong(char FAR *dst, unsigned long *pos, unsigned long cap, unsigned long val) {
    char tmp[16];
    int n;
    int i;
    if (val == 0) {
        far_append_ch(dst, pos, cap, '0');
        return;
    }
    n = 0;
    while (val > 0 && n < 15) {
        tmp[n++] = (char)('0' + (val % 10));
        val /= 10;
    }
    for (i = n - 1; i >= 0; i--) {
        far_append_ch(dst, pos, cap, tmp[i]);
    }
}

static void trim_near(char *s) {
    int len;
    int start;
    int i;
    len = lstrlen(s);
    while (len > 0 && (s[len - 1] == '\r' || s[len - 1] == '\n' ||
           s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = 0;
    }
    start = 0;
    while (s[start] == ' ' || s[start] == '\t') {
        start++;
    }
    if (start > 0) {
        for (i = 0; s[start + i] != 0; i++) {
            s[i] = s[start + i];
        }
        s[i] = 0;
    }
}

static void update_tok_badge(void) {
    int len;
    len = lstrlen(g_token);
    if (len > 0) {
        wsprintf(g_tok_badge, "Token: SET (%d)", len);
    } else {
        lstrcpy(g_tok_badge, "Token: PUBLIC");
    }
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, TRUE);
        UpdateWindow(g_hWnd);
    }
}

static void set_detail_near(const char *s) {
    if (g_hDetail) {
        SetWindowText(g_hDetail, (LPSTR)s);
    }
}

static void set_detail_far(const char FAR *s) {
    if (g_hDetail) {
        SetWindowText(g_hDetail, (LPCSTR)s);
    }
}

static void load_token_from_env(void) {
    LPSTR env;
    LPSTR p;
    const char *target = "GITHUB_TOKEN";
    int tlen;
    int i;
    int match;
    int vlen;

    g_token[0] = 0;
    env = GetDOSEnvironment();
    if (!env) {
        update_tok_badge();
        return;
    }
    tlen = lstrlen(target);
    p = env;
    while (*p != 0) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || to_lower_ch(p[i]) != to_lower_ch(target[i])) {
                match = 0;
                break;
            }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p != 0 && vlen < GH_MAX_TOK - 1) {
                g_token[vlen++] = *p++;
            }
            g_token[vlen] = 0;
            trim_near(g_token);
            break;
        }
        while (*p != 0) {
            p++;
        }
        p++;
    }
    update_tok_badge();
}

static int gh_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    NET92_TCP *tcp;
    unsigned int sent;
    int r;
    tcp = (NET92_TCP *)io;
    sent = 0;
    while (sent < len) {
        r = net92_tcp_send(tcp, buf + sent, len - sent);
        if (r < 0) {
            return r;
        }
        if (r == 0) {
            break;
        }
        sent += (unsigned int)r;
    }
    return (int)sent;
}

static int gh_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static unsigned long find_hdr_end(const char FAR *raw, unsigned long len, unsigned long *hdr_skip) {
    unsigned long i;
    for (i = 0; i + 3 < len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            *hdr_skip = 4;
            return i;
        }
    }
    for (i = 0; i + 1 < len; i++) {
        if (raw[i] == '\n' && raw[i + 1] == '\n') {
            *hdr_skip = 2;
            return i;
        }
    }
    *hdr_skip = 0;
    return len;
}

static int parse_http_status(const char FAR *raw, unsigned long hdr_end) {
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

static int header_is_chunked(const char FAR *raw, unsigned long hdr_end) {
    unsigned long line_start;
    unsigned long i;
    unsigned long v;
    line_start = 0;
    while (line_start < hdr_end) {
        if (line_start + 18 <= hdr_end && far_ieq_n(raw + line_start, "transfer-encoding:", 18)) {
            v = line_start + 18;
            while (v < hdr_end && raw[v] != '\r' && raw[v] != '\n') {
                if (v + 7 <= hdr_end && far_ieq_n(raw + v, "chunked", 7)) {
                    return 1;
                }
                v++;
            }
        }
        i = line_start;
        while (i < hdr_end && raw[i] != '\n') i++;
        line_start = i + 1;
    }
    return 0;
}

static unsigned long header_content_length(const char FAR *raw, unsigned long hdr_end, int *found) {
    unsigned long line_start;
    unsigned long i;
    unsigned long v;
    unsigned long cl;
    *found = 0;
    line_start = 0;
    while (line_start < hdr_end) {
        if (line_start + 15 <= hdr_end && far_ieq_n(raw + line_start, "content-length:", 15)) {
            v = line_start + 15;
            while (v < hdr_end && (raw[v] == ' ' || raw[v] == '\t')) v++;
            cl = 0;
            while (v < hdr_end && raw[v] >= '0' && raw[v] <= '9') {
                cl = cl * 10 + (unsigned long)(raw[v] - '0');
                v++;
            }
            *found = 1;
            return cl;
        }
        i = line_start;
        while (i < hdr_end && raw[i] != '\n') i++;
        line_start = i + 1;
    }
    return 0;
}

static int header_get_location(const char FAR *raw, unsigned long hdr_end, char *out, int out_max) {
    unsigned long line_start;
    unsigned long i;
    unsigned long v;
    int pos;
    line_start = 0;
    while (line_start < hdr_end) {
        if (line_start + 9 <= hdr_end && far_ieq_n(raw + line_start, "location:", 9)) {
            v = line_start + 9;
            while (v < hdr_end && (raw[v] == ' ' || raw[v] == '\t')) v++;
            pos = 0;
            while (v < hdr_end && raw[v] != '\r' && raw[v] != '\n' && pos < out_max - 1) {
                out[pos++] = raw[v++];
            }
            out[pos] = 0;
            return pos > 0;
        }
        i = line_start;
        while (i < hdr_end && raw[i] != '\n') i++;
        line_start = i + 1;
    }
    return 0;
}

static int chunked_is_complete(const char FAR *src, unsigned long len) {
    unsigned long p;
    unsigned long csz;
    int d;
    p = 0;
    while (p < len) {
        csz = 0;
        d = hex_val(src[p]);
        if (d < 0) return 0;
        while (p < len) {
            d = hex_val(src[p]);
            if (d < 0) break;
            csz = (csz << 4) | (unsigned long)d;
            p++;
        }
        while (p < len && src[p] != '\n') p++;
        if (p >= len) return 0;
        p++;
        if (csz == 0) return 1;
        if (p + csz + 2 > len) return 0;
        p += csz;
        if (p < len && src[p] == '\r') p++;
        if (p < len && src[p] == '\n') p++;
    }
    return 0;
}

static unsigned long decode_chunked(const char FAR *src, unsigned long slen,
                                    char FAR *dst, unsigned long dcap) {
    unsigned long p;
    unsigned long out;
    unsigned long csz;
    unsigned long i;
    int d;
    p = 0;
    out = 0;
    while (p < slen) {
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) {
            p++;
        }
        if (p >= slen) break;
        csz = 0;
        d = hex_val(src[p]);
        if (d < 0) break;
        while (p < slen) {
            d = hex_val(src[p]);
            if (d < 0) break;
            csz = (csz << 4) | (unsigned long)d;
            p++;
        }
        while (p < slen && src[p] != '\n') p++;
        if (p < slen && src[p] == '\n') p++;
        if (csz == 0) break;
        for (i = 0; i < csz && p < slen; i++, p++) {
            if (out + 1 < dcap) {
                dst[out++] = src[p];
            }
        }
        if (p < slen && src[p] == '\r') p++;
        if (p < slen && src[p] == '\n') p++;
    }
    dst[out] = 0;
    return out;
}

static int parse_url(const char *url, GH_URL *out) {
    const char *p;
    int i;
    out->host[0] = 0;
    out->port = 443;
    out->path[0] = '/';
    out->path[1] = 0;
    p = url;
    if (strnicmp(p, "https://", 8) == 0) {
        p += 8;
        out->port = 443;
    } else if (strnicmp(p, "http://", 7) == 0) {
        p += 7;
        out->port = 80;
    }
    i = 0;
    while (*p && *p != '/' && *p != ':' && i < (int)sizeof(out->host) - 1) {
        out->host[i++] = *p++;
    }
    out->host[i] = 0;
    if (*p == ':') {
        unsigned int pt;
        p++;
        pt = 0;
        while (*p >= '0' && *p <= '9') {
            pt = pt * 10 + (unsigned int)(*p - '0');
            p++;
        }
        if (pt > 0) out->port = pt;
    }
    if (*p == '/') {
        lstrcpyn(out->path, p, sizeof(out->path));
        out->path[sizeof(out->path) - 1] = 0;
    }
    return out->host[0] != 0;
}

/* Convert filename/path basename to strict DOS 8.3 name inside C:\LAB1992\ */
static void make_dos_name(const char *src, char *out, int out_max) {
    const char *base;
    const char *dot;
    int i;
    int j;
    char ch;

    base = src;
    for (i = 0; src[i] != 0; i++) {
        if (src[i] == '/' || src[i] == '\\') {
            base = src + i + 1;
        }
    }
    dot = NULL;
    for (i = 0; base[i] != 0; i++) {
        if (base[i] == '.') {
            dot = base + i;
        }
    }
    j = 0;
    for (i = 0; base[i] != 0 && (dot == NULL || base + i < dot) && j < 8 && j < out_max - 1; i++) {
        ch = to_upper_ch(base[i]);
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-') {
            out[j++] = ch;
        }
    }
    if (j == 0 && j < out_max - 1) {
        out[j++] = 'F';
    }
    if (dot != NULL && dot[1] != 0 && j + 2 < out_max) {
        out[j++] = '.';
        for (i = 1; dot[i] != 0 && i <= 3 && j < out_max - 1; i++) {
            ch = to_upper_ch(dot[i]);
            if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-') {
                out[j++] = ch;
            }
        }
    }
    out[j] = 0;
}

/* Perform direct HTTPS GET over TLS 1.3 (handles redirects up to 2 hops).
 * If save_file != NULL, writes decoded bytes directly to disk too.
 * Returns HTTP status (>0) or negative on transport error. */
static int gh_https_get(const char *host_in, const char *path_in, int send_auth,
                        const char *accept_hdr, unsigned long *out_len,
                        const char *save_file, char *err_buf, int err_max) {
    char cur_host[96];
    char cur_path[256];
    char loc[256];
    GH_URL parsed;
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *lpReq;
    char FAR *lpRaw;
    char FAR *lpBody;
    unsigned long req_pos;
    unsigned long sent;
    unsigned long chunk_off;
    unsigned int to_send;
    unsigned long total;
    unsigned long hdr_end;
    unsigned long hdr_skip;
    unsigned long clen;
    unsigned long body_len;
    unsigned long copy_n;
    int got_hdr;
    int is_chunked;
    int has_cl;
    int status;
    int r;
    int hop;
    int i;
    int timeouts;
    HFILE hf;
    char ip_str[20];
    char msg[160];

    *out_len = 0;
    g_tls_used = 0;
    g_last_http = 0;
    g_last_bytes = 0;
    lstrcpyn(cur_host, host_in, sizeof(cur_host));
    cur_host[sizeof(cur_host) - 1] = 0;
    lstrcpyn(cur_path, path_in, sizeof(cur_path));
    cur_path[sizeof(cur_path) - 1] = 0;

    for (hop = 0; hop < 3; hop++) {
        tls = NULL;
        tcp.open = 0;
        wsprintf(msg, "DNS resolving %s ...", (LPSTR)cur_host);
        set_status(msg);
        r = net92_dns(cur_host, ip);
        if (r != NET92_OK) {
            wsprintf(err_buf, "DNS failed for %s: %s", (LPSTR)cur_host, (LPSTR)net92_last_err());
            err_buf[err_max - 1] = 0;
            return -1;
        }
        g_net_ready = 1;
        wsprintf(ip_str, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
        wsprintf(msg, "TCP connecting %s:443 ...", (LPSTR)ip_str);
        set_status(msg);
        r = net92_tcp_connect(&tcp, ip, 443, 10000);
        if (r != NET92_OK) {
            wsprintf(err_buf, "TCP %s:443 failed: %s", (LPSTR)ip_str, (LPSTR)net92_last_err());
            err_buf[err_max - 1] = 0;
            return -2;
        }
        wsprintf(msg, "TLS 1.3 handshake %s ...", (LPSTR)cur_host);
        set_status(msg);
        r = tls92_connect(&tls, gh_tls_send_cb, gh_tls_recv_cb, &tcp, cur_host);
        if (r != TLS92_OK || !tls) {
            wsprintf(err_buf, "TLS 1.3 failed: %s", (LPSTR)tls92_last_err(tls));
            err_buf[err_max - 1] = 0;
            if (tls) tls92_close(tls);
            net92_tcp_close(&tcp);
            return -3;
        }
        g_tls_used = 1;

        lpReq = (char FAR *)GlobalLock(g_hReq);
        lpRaw = (char FAR *)GlobalLock(g_hRaw);
        lpBody = (char FAR *)GlobalLock(g_hBody);
        if (!lpReq || !lpRaw || !lpBody) {
            if (lpReq) GlobalUnlock(g_hReq);
            if (lpRaw) GlobalUnlock(g_hRaw);
            if (lpBody) GlobalUnlock(g_hBody);
            tls92_close(tls);
            net92_tcp_close(&tcp);
            lstrcpyn(err_buf, "Out of global memory", err_max);
            return -4;
        }

        req_pos = 0;
        lpReq[0] = 0;
        far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, "GET ");
        far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, cur_path);
        far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, " HTTP/1.1\r\nHost: ");
        far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, cur_host);
        far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, "\r\nUser-Agent: GitHub92/1.0 (Windows 3.1)\r\n");
        if (accept_hdr && accept_hdr[0]) {
            far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, "Accept: ");
            far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, accept_hdr);
            far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, "\r\n");
        }
        if (send_auth && lstrlen(g_token) > 0) {
            far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, "Authorization: Bearer ");
            far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, g_token);
            far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, "\r\n");
        }
        far_append_cstr(lpReq, &req_pos, GH_REQ_CAP, "Accept-Encoding: identity\r\nConnection: close\r\n\r\n");

        wsprintf(msg, "TLS 1.3 GET %s ...", (LPSTR)cur_host);
        set_status(msg);

        sent = 0;
        r = 0;
        while (sent < req_pos) {
            to_send = (unsigned int)((req_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (req_pos - sent));
            for (chunk_off = 0; chunk_off < to_send; chunk_off++) {
                g_near_chunk[chunk_off] = lpReq[sent + chunk_off];
            }
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) break;
            sent += (unsigned long)to_send;
        }
        /* Wipe Authorization header immediately after send */
        for (chunk_off = 0; chunk_off < req_pos; chunk_off++) {
            lpReq[chunk_off] = 0;
        }

        if (r < 0) {
            wsprintf(err_buf, "TLS send failed: %s", (LPSTR)tls92_last_err(tls));
            err_buf[err_max - 1] = 0;
            GlobalUnlock(g_hReq);
            GlobalUnlock(g_hRaw);
            GlobalUnlock(g_hBody);
            tls92_close(tls);
            net92_tcp_close(&tcp);
            return -5;
        }

        total = 0;
        got_hdr = 0;
        is_chunked = 0;
        has_cl = 0;
        clen = 0;
        hdr_end = 0;
        hdr_skip = 0;
        timeouts = 0;

        while (total + 1 < GH_RAW_CAP) {
            to_send = (unsigned int)((GH_RAW_CAP - 1 - total > sizeof(g_near_chunk)) ?
                                     sizeof(g_near_chunk) : (GH_RAW_CAP - 1 - total));
            r = tls92_recv(tls, (unsigned char *)g_near_chunk, to_send, 6000);
            if (r > 0) {
                timeouts = 0;
                for (i = 0; i < r; i++) {
                    lpRaw[total + (unsigned long)i] = g_near_chunk[i];
                }
                total += (unsigned long)r;
                lpRaw[total] = 0;
                if (!got_hdr) {
                    hdr_end = find_hdr_end(lpRaw, total, &hdr_skip);
                    if (hdr_skip > 0) {
                        got_hdr = 1;
                        is_chunked = header_is_chunked(lpRaw, hdr_end);
                        clen = header_content_length(lpRaw, hdr_end, &has_cl);
                    }
                }
                if (got_hdr) {
                    unsigned long have_body;
                    have_body = total - (hdr_end + hdr_skip);
                    if (has_cl && have_body >= clen) break;
                    if (is_chunked && chunked_is_complete(lpRaw + hdr_end + hdr_skip, have_body)) break;
                }
            } else if (r == 0 || r == TLS92_ERR_CLOSED) {
                break;
            } else {
                timeouts++;
                if (total > 0 || timeouts >= 2) break;
            }
        }

        tls92_close(tls);
        net92_tcp_close(&tcp);

        if (!got_hdr || total == 0) {
            GlobalUnlock(g_hReq);
            GlobalUnlock(g_hRaw);
            GlobalUnlock(g_hBody);
            lstrcpyn(err_buf, "Empty or incomplete HTTPS response", err_max);
            return -6;
        }

        status = parse_http_status(lpRaw, hdr_end);
        g_last_http = status;

        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) &&
            header_get_location(lpRaw, hdr_end, loc, sizeof(loc))) {
            GlobalUnlock(g_hReq);
            GlobalUnlock(g_hRaw);
            GlobalUnlock(g_hBody);
            if (parse_url(loc, &parsed)) {
                lstrcpyn(cur_host, parsed.host, sizeof(cur_host));
                lstrcpyn(cur_path, parsed.path, sizeof(cur_path));
                /* Never leak Authorization header to a different host on redirect */
                if (lstrcmpi(cur_host, host_in) != 0) {
                    send_auth = 0;
                }
                continue;
            }
            lstrcpyn(err_buf, "Invalid redirect Location URL", err_max);
            return -7;
        }

        if (is_chunked) {
            body_len = decode_chunked(lpRaw + hdr_end + hdr_skip,
                                      total - (hdr_end + hdr_skip),
                                      lpBody, GH_BODY_CAP);
        } else {
            body_len = total - (hdr_end + hdr_skip);
            if (has_cl && body_len > clen) {
                body_len = clen;
            }
            if (body_len >= GH_BODY_CAP) {
                body_len = GH_BODY_CAP - 1;
            }
            for (copy_n = 0; copy_n < body_len; copy_n++) {
                lpBody[copy_n] = lpRaw[hdr_end + hdr_skip + copy_n];
            }
            lpBody[body_len] = 0;
        }

        *out_len = body_len;
        g_last_bytes = body_len;

        if (save_file && save_file[0] && status >= 200 && status < 300) {
            hf = _lcreat(save_file, 0);
            if (hf != HFILE_ERROR) {
                sent = 0;
                while (sent < body_len) {
                    to_send = (unsigned int)((body_len - sent > sizeof(g_near_chunk)) ?
                                             sizeof(g_near_chunk) : (body_len - sent));
                    for (chunk_off = 0; chunk_off < to_send; chunk_off++) {
                        g_near_chunk[chunk_off] = lpBody[sent + chunk_off];
                    }
                    _lwrite(hf, g_near_chunk, to_send);
                    sent += (unsigned long)to_send;
                }
                _lclose(hf);
            }
        }

        GlobalUnlock(g_hReq);
        GlobalUnlock(g_hRaw);
        GlobalUnlock(g_hBody);
        return status;
    }

    lstrcpyn(err_buf, "Too many HTTP redirects", err_max);
    return -8;
}

/* JSON helpers */
static void skip_ws(const char FAR *j, unsigned long len, unsigned long *p) {
    char c;
    while (*p < len) {
        c = j[*p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            (*p)++;
        } else {
            break;
        }
    }
}

static void read_json_str(const char FAR *j, unsigned long len, unsigned long *p,
                          char *out, int out_max, int first_line_only) {
    int pos;
    char esc;
    unsigned char b;
    pos = 0;
    if (*p >= len || j[*p] != '"') {
        out[0] = 0;
        return;
    }
    (*p)++;
    while (*p < len) {
        b = (unsigned char)j[*p];
        if (b == '"') {
            (*p)++;
            break;
        }
        if (b == '\\' && *p + 1 < len) {
            (*p)++;
            esc = j[*p];
            (*p)++;
            if (esc == 'n' || esc == 'r') {
                if (first_line_only) {
                    /* skip rest of string cleanly */
                    while (*p < len) {
                        if (j[*p] == '\\' && *p + 1 < len) {
                            *p += 2;
                        } else if (j[*p] == '"') {
                            (*p)++;
                            break;
                        } else {
                            (*p)++;
                        }
                    }
                    break;
                }
                if (pos < out_max - 1) out[pos++] = ' ';
            } else if (esc == 't') {
                if (pos < out_max - 1) out[pos++] = ' ';
            } else if (esc == 'u' && *p + 4 <= len) {
                *p += 4;
                if (pos < out_max - 1) out[pos++] = '?';
            } else {
                if (pos < out_max - 1) out[pos++] = esc;
            }
        } else {
            (*p)++;
            if (b >= 0x20 && b <= 0x7E) {
                if (pos < out_max - 1) out[pos++] = (char)b;
            } else if (b == '\n' && first_line_only) {
                while (*p < len && j[*p] != '"') (*p)++;
                if (*p < len) (*p)++;
                break;
            } else if (b >= 0x80) {
                if (pos < out_max - 1) out[pos++] = '?';
            }
        }
    }
    out[pos] = 0;
}

static void skip_json_value(const char FAR *j, unsigned long len, unsigned long *p) {
    int depth;
    char c;
    skip_ws(j, len, p);
    if (*p >= len) return;
    c = j[*p];
    if (c == '"') {
        (*p)++;
        while (*p < len) {
            if (j[*p] == '\\' && *p + 1 < len) {
                *p += 2;
            } else if (j[*p] == '"') {
                (*p)++;
                break;
            } else {
                (*p)++;
            }
        }
    } else if (c == '{' || c == '[') {
        depth = 0;
        while (*p < len) {
            c = j[*p];
            if (c == '"') {
                (*p)++;
                while (*p < len) {
                    if (j[*p] == '\\' && *p + 1 < len) {
                        *p += 2;
                    } else if (j[*p] == '"') {
                        (*p)++;
                        break;
                    } else {
                        (*p)++;
                    }
                }
            } else {
                if (c == '{' || c == '[') depth++;
                else if (c == '}' || c == ']') {
                    depth--;
                    if (depth == 0) {
                        (*p)++;
                        break;
                    }
                }
                (*p)++;
            }
        }
    } else {
        while (*p < len && j[*p] != ',' && j[*p] != '}' && j[*p] != ']') {
            (*p)++;
        }
    }
}

/* Parse GitHub /commits JSON array cleanly using structural depth tracking */
static int parse_commits_json(const char FAR *j, unsigned long len, GH_COMMIT FAR *items, int max_items) {
    unsigned long p;
    unsigned long ks;
    unsigned long kl;
    int depth;
    int count;
    int cur_valid;
    int in_commit;
    int commit_depth;
    int in_author;
    int author_depth;
    char c;
    GH_COMMIT cur;

    p = 0;
    depth = 0;
    count = 0;
    cur_valid = 0;
    in_commit = 0;
    commit_depth = -1;
    in_author = 0;
    author_depth = -1;
    memset(&cur, 0, sizeof(cur));

    while (p < len && count < max_items) {
        skip_ws(j, len, &p);
        if (p >= len) break;
        c = j[p];
        if (c == '{') {
            depth++;
            if (depth == 2) {
                memset(&cur, 0, sizeof(cur));
                cur_valid = 1;
                in_commit = 0;
                in_author = 0;
            }
            p++;
        } else if (c == '[') {
            depth++;
            p++;
        } else if (c == '}' || c == ']') {
            if (in_author && depth == author_depth) {
                in_author = 0;
            }
            if (in_commit && depth == commit_depth) {
                in_commit = 0;
            }
            if (c == '}' && depth == 2 && cur_valid) {
                if (cur.sha[0] != 0) {
                    items[count++] = cur;
                }
                cur_valid = 0;
            }
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++;
            ks = p;
            while (p < len) {
                if (j[p] == '\\' && p + 1 < len) p += 2;
                else if (j[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < len) p++;
            skip_ws(j, len, &p);
            if (p < len && j[p] == ':') {
                p++;
                skip_ws(j, len, &p);
                if (cur_valid && depth == 2 && kl == 3 && far_eq_n(j + ks, "sha", 3)) {
                    read_json_str(j, len, &p, cur.sha, sizeof(cur.sha), 1);
                } else if (cur_valid && depth == 2 && kl == 6 && far_eq_n(j + ks, "commit", 6) &&
                           p < len && j[p] == '{') {
                    in_commit = 1;
                    commit_depth = depth + 1;
                } else if (in_commit && depth == commit_depth && kl == 7 &&
                           far_eq_n(j + ks, "message", 7)) {
                    read_json_str(j, len, &p, cur.msg, sizeof(cur.msg), 1);
                } else if (in_commit && depth == commit_depth && kl == 6 &&
                           far_eq_n(j + ks, "author", 6) && p < len && j[p] == '{') {
                    in_author = 1;
                    author_depth = depth + 1;
                } else if (in_author && depth == author_depth && kl == 4 &&
                           far_eq_n(j + ks, "name", 4)) {
                    read_json_str(j, len, &p, cur.author, sizeof(cur.author), 1);
                } else if (in_author && depth == author_depth && kl == 4 &&
                           far_eq_n(j + ks, "date", 4)) {
                    read_json_str(j, len, &p, cur.date, sizeof(cur.date), 1);
                    cur.date[10] = 0;
                } else {
                    skip_json_value(j, len, &p);
                }
            }
        } else {
            p++;
        }
    }
    return count;
}

/* Parse GitHub /contents JSON array */
static int parse_files_json(const char FAR *j, unsigned long len, GH_FILE FAR *items, int max_items) {
    unsigned long p;
    unsigned long ks;
    unsigned long kl;
    int depth;
    int count;
    int cur_valid;
    char c;
    char tbuf[16];
    unsigned long num;
    GH_FILE cur;

    p = 0;
    depth = 0;
    count = 0;
    cur_valid = 0;
    memset(&cur, 0, sizeof(cur));

    while (p < len && count < max_items) {
        skip_ws(j, len, &p);
        if (p >= len) break;
        c = j[p];
        if (c == '{') {
            depth++;
            if (depth == 2) {
                memset(&cur, 0, sizeof(cur));
                cur_valid = 1;
            }
            p++;
        } else if (c == '[') {
            depth++;
            p++;
        } else if (c == '}' || c == ']') {
            if (c == '}' && depth == 2 && cur_valid) {
                if (cur.name[0] != 0) {
                    items[count++] = cur;
                }
                cur_valid = 0;
            }
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++;
            ks = p;
            while (p < len) {
                if (j[p] == '\\' && p + 1 < len) p += 2;
                else if (j[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < len) p++;
            skip_ws(j, len, &p);
            if (p < len && j[p] == ':') {
                p++;
                skip_ws(j, len, &p);
                if (cur_valid && depth == 2 && kl == 4 && far_eq_n(j + ks, "name", 4)) {
                    read_json_str(j, len, &p, cur.name, sizeof(cur.name), 1);
                } else if (cur_valid && depth == 2 && kl == 4 && far_eq_n(j + ks, "path", 4)) {
                    read_json_str(j, len, &p, cur.path, sizeof(cur.path), 1);
                } else if (cur_valid && depth == 2 && kl == 4 && far_eq_n(j + ks, "type", 4)) {
                    read_json_str(j, len, &p, tbuf, sizeof(tbuf), 1);
                    cur.is_dir = (lstrcmpi(tbuf, "dir") == 0);
                } else if (cur_valid && depth == 2 && kl == 4 && far_eq_n(j + ks, "size", 4)) {
                    num = 0;
                    while (p < len && j[p] >= '0' && j[p] <= '9') {
                        num = num * 10 + (unsigned long)(j[p] - '0');
                        p++;
                    }
                    cur.size = num;
                } else {
                    skip_json_value(j, len, &p);
                }
            }
        } else {
            p++;
        }
    }
    return count;
}

static void write_auto_log(const char *event, int http_code, unsigned long bytes, const char *err) {
    HFILE hf;
    char line[256];
    GH_COMMIT FAR *lpC;
    int i;
    char sha7[8];
    char msg_s[96];
    char auth_s[40];
    char date_s[16];

    hf = _lcreat(GH_LOG_PATH, 0);
    if (hf == HFILE_ERROR) return;
    wsprintf(line, "EVENT=%s\r\nTLS=%s\r\nHTTP=%d\r\nBYTES=%lu\r\nCOMMITS=%d\r\nTOKEN=%s\r\n",
             (LPSTR)event,
             (LPSTR)(g_tls_used ? "TLS13_X25519_CHACHA20" : "NONE"),
             http_code,
             bytes,
             g_commit_count,
             (LPSTR)(lstrlen(g_token) > 0 ? "SET" : "PUBLIC"));
    _lwrite(hf, line, lstrlen(line));
    if (err && err[0]) {
        wsprintf(line, "ERR=%s\r\n", (LPSTR)err);
        _lwrite(hf, line, lstrlen(line));
    }
    lpC = (GH_COMMIT FAR *)GlobalLock(g_hCommits);
    if (lpC) {
        for (i = 0; i < g_commit_count; i++) {
            lstrcpyn(sha7, lpC[i].sha, 8);
            sha7[7] = 0;
            lstrcpyn(msg_s, lpC[i].msg, sizeof(msg_s));
            lstrcpyn(auth_s, lpC[i].author, sizeof(auth_s));
            lstrcpyn(date_s, lpC[i].date, sizeof(date_s));
            wsprintf(line, "C%d=%s|%s|%s|%s\r\n", i + 1,
                     (LPSTR)sha7, (LPSTR)date_s, (LPSTR)auth_s, (LPSTR)msg_s);
            _lwrite(hf, line, lstrlen(line));
        }
        GlobalUnlock(g_hCommits);
    }
    _lclose(hf);
}

static void show_raw_preview(const char FAR *lpBody, unsigned long blen) {
    char FAR *lpDisp;
    unsigned long i;
    unsigned long opos;
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpDisp) return;
    opos = 0;
    lpDisp[0] = 0;
    for (i = 0; i < blen && opos + 2 < GH_DISP_CAP; i++) {
        if (lpBody[i] == '\n') {
            if (i == 0 || lpBody[i - 1] != '\r') {
                far_append_cstr(lpDisp, &opos, GH_DISP_CAP, "\r\n");
            } else {
                far_append_ch(lpDisp, &opos, GH_DISP_CAP, '\n');
            }
        } else if (lpBody[i] != 0) {
            far_append_ch(lpDisp, &opos, GH_DISP_CAP, lpBody[i]);
        }
    }
    set_detail_far(lpDisp);
    GlobalUnlock(g_hDisp);
}

static void do_fetch_commits(int per_page) {
    char repo[128];
    char branch[64];
    char api_path[256];
    char err[160];
    char row[180];
    char sha7[8];
    char msg_s[96];
    char auth_s[40];
    char date_s[16];
    unsigned long blen;
    unsigned long dpos;
    int st;
    int i;
    HCURSOR old_cur;
    char FAR *lpBody;
    char FAR *lpDisp;
    GH_COMMIT FAR *lpC;

    GetWindowText(g_hRepo, repo, sizeof(repo));
    GetWindowText(g_hBranch, branch, sizeof(branch));
    trim_near(repo);
    trim_near(branch);
    if (!repo[0]) lstrcpy(repo, GH_DEFAULT_REPO);
    if (!branch[0]) lstrcpy(branch, GH_DEFAULT_BR);

    wsprintf(api_path, "/repos/%s/commits?sha=%s&per_page=%d",
             (LPSTR)repo, (LPSTR)branch, per_page);

    g_waiting = 1;
    g_online = 0;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    st = gh_https_get(GH_API_HOST, api_path, 1, "application/vnd.github+json",
                      &blen, NULL, err, sizeof(err));
    SetCursor(old_cur);
    g_waiting = 0;

    if (st <= 0) {
        g_online = 0;
        set_status(err);
        set_detail_near(err);
        if (g_auto_mode) write_auto_log("COMMITS_ERR", st, 0, err);
        return;
    }

    g_online = (st >= 200 && st < 300);
    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    g_list_mode = MODE_COMMITS;
    g_commit_count = 0;

    lpBody = (char FAR *)GlobalLock(g_hBody);
    lpC = (GH_COMMIT FAR *)GlobalLock(g_hCommits);
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (lpBody && lpC && lpDisp) {
        if (st >= 200 && st < 300) {
            g_commit_count = parse_commits_json(lpBody, blen, lpC, GH_MAX_ITEMS);
            dpos = 0;
            lpDisp[0] = 0;
            far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, "Repo: ");
            far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, repo);
            far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, " (branch: ");
            far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, branch);
            far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, ")\r\nTLS 1.3 X25519+ChaCha20 | HTTP ");
            far_append_ulong(lpDisp, &dpos, GH_DISP_CAP, (unsigned long)st);
            far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, " | ");
            far_append_ulong(lpDisp, &dpos, GH_DISP_CAP, blen);
            far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, " bytes\r\n\r\n");

            for (i = 0; i < g_commit_count; i++) {
                lstrcpyn(sha7, lpC[i].sha, 8);
                sha7[7] = 0;
                lstrcpyn(msg_s, lpC[i].msg, sizeof(msg_s));
                lstrcpyn(auth_s, lpC[i].author, sizeof(auth_s));
                lstrcpyn(date_s, lpC[i].date, sizeof(date_s));
                wsprintf(row, "%s  %s", (LPSTR)sha7, (LPSTR)msg_s);
                SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)row);
                far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, sha7);
                far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, " | ");
                far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, date_s);
                far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, " | ");
                far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, auth_s);
                far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, "\r\n  ");
                far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, msg_s);
                far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, "\r\n\r\n");
            }
            if (g_commit_count == 0) {
                far_append_cstr(lpDisp, &dpos, GH_DISP_CAP, "No commits parsed. Raw response:\r\n");
                GlobalUnlock(g_hDisp);
                GlobalUnlock(g_hCommits);
                show_raw_preview(lpBody, blen);
                GlobalUnlock(g_hBody);
                wsprintf(row, "HTTP %d | %lu B | 0 commits parsed", st, blen);
                set_status(row);
                if (g_auto_mode) write_auto_log("COMMITS_OK", st, blen, "");
                return;
            }
            set_detail_far(lpDisp);
            wsprintf(row, "HTTP %d | TLS 1.3 | %d commits | %lu B", st, g_commit_count, blen);
            set_status(row);
        } else {
            GlobalUnlock(g_hDisp);
            GlobalUnlock(g_hCommits);
            show_raw_preview(lpBody, blen);
            GlobalUnlock(g_hBody);
            wsprintf(row, "GitHub API HTTP %d (%lu B)", st, blen);
            set_status(row);
            if (g_auto_mode) write_auto_log("COMMITS_HTTP", st, blen, row);
            return;
        }
    }
    if (lpDisp) GlobalUnlock(g_hDisp);
    if (lpC) GlobalUnlock(g_hCommits);
    if (lpBody) GlobalUnlock(g_hBody);
    if (g_auto_mode) write_auto_log("COMMITS_OK", st, blen, "");
}

static void do_fetch_files(void) {
    char repo[128];
    char branch[64];
    char rpath[128];
    char api_path[256];
    char err[160];
    char row[160];
    char fname[48];
    unsigned long blen;
    unsigned long fsz;
    int st;
    int i;
    int is_dir;
    HCURSOR old_cur;
    char FAR *lpBody;
    GH_FILE FAR *lpF;

    GetWindowText(g_hRepo, repo, sizeof(repo));
    GetWindowText(g_hBranch, branch, sizeof(branch));
    GetWindowText(g_hPath, rpath, sizeof(rpath));
    trim_near(repo);
    trim_near(branch);
    trim_near(rpath);
    if (!repo[0]) lstrcpy(repo, GH_DEFAULT_REPO);
    if (!branch[0]) lstrcpy(branch, GH_DEFAULT_BR);
    while (rpath[0] == '/') {
        lstrcpy(rpath, rpath + 1);
    }

    if (rpath[0]) {
        wsprintf(api_path, "/repos/%s/contents/%s?ref=%s",
                 (LPSTR)repo, (LPSTR)rpath, (LPSTR)branch);
    } else {
        wsprintf(api_path, "/repos/%s/contents?ref=%s",
                 (LPSTR)repo, (LPSTR)branch);
    }

    g_waiting = 1;
    g_online = 0;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    st = gh_https_get(GH_API_HOST, api_path, 1, "application/vnd.github+json",
                      &blen, NULL, err, sizeof(err));
    SetCursor(old_cur);
    g_waiting = 0;

    if (st <= 0) {
        set_status(err);
        set_detail_near(err);
        return;
    }

    g_online = (st >= 200 && st < 300);
    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    g_list_mode = MODE_FILES;
    g_file_count = 0;

    lpBody = (char FAR *)GlobalLock(g_hBody);
    lpF = (GH_FILE FAR *)GlobalLock(g_hFiles);
    if (lpBody && lpF) {
        if (st >= 200 && st < 300) {
            g_file_count = parse_files_json(lpBody, blen, lpF, GH_MAX_ITEMS);
            for (i = 0; i < g_file_count; i++) {
                lstrcpyn(fname, lpF[i].name, sizeof(fname));
                is_dir = lpF[i].is_dir;
                fsz = lpF[i].size;
                if (is_dir) {
                    wsprintf(row, "[DIR] %s", (LPSTR)fname);
                } else {
                    wsprintf(row, "%s (%lu B)", (LPSTR)fname, fsz);
                }
                SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)row);
            }
            wsprintf(row, "HTTP %d | TLS 1.3 | %d entries in /%s", st, g_file_count, (LPSTR)rpath);
            set_status(row);
            wsprintf(row, "Directory listing: %s/%s\r\nSelect a file and click Download to save to C:\\LAB1992\\.\r\nDouble-click [DIR] to enter.",
                     (LPSTR)repo, (LPSTR)rpath);
            set_detail_near(row);
        } else {
            show_raw_preview(lpBody, blen);
            wsprintf(row, "GitHub API HTTP %d (%lu B)", st, blen);
            set_status(row);
        }
    }
    if (lpF) GlobalUnlock(g_hFiles);
    if (lpBody) GlobalUnlock(g_hBody);
}

static void do_download_selected(void) {
    int sel;
    char repo[128];
    char branch[64];
    char fpath[128];
    char raw_path[256];
    char dos_name[16];
    char save_path[128];
    char err[160];
    char msg[180];
    unsigned long blen;
    int st;
    HCURSOR old_cur;
    GH_FILE FAR *lpF;
    char FAR *lpBody;

    GetWindowText(g_hRepo, repo, sizeof(repo));
    GetWindowText(g_hBranch, branch, sizeof(branch));
    trim_near(repo);
    trim_near(branch);
    if (!repo[0]) lstrcpy(repo, GH_DEFAULT_REPO);
    if (!branch[0]) lstrcpy(branch, GH_DEFAULT_BR);

    fpath[0] = 0;
    sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
    if (g_list_mode == MODE_FILES && sel >= 0 && sel < g_file_count) {
        lpF = (GH_FILE FAR *)GlobalLock(g_hFiles);
        if (lpF) {
            if (lpF[sel].is_dir) {
                lstrcpyn(fpath, lpF[sel].path, sizeof(fpath));
                GlobalUnlock(g_hFiles);
                SetWindowText(g_hPath, (LPSTR)fpath);
                do_fetch_files();
                return;
            }
            lstrcpyn(fpath, lpF[sel].path, sizeof(fpath));
            GlobalUnlock(g_hFiles);
        }
    } else {
        GetWindowText(g_hPath, fpath, sizeof(fpath));
        trim_near(fpath);
    }

    if (!fpath[0]) {
        set_status("Select a file from Files list or enter a file path.");
        return;
    }
    while (fpath[0] == '/') lstrcpy(fpath, fpath + 1);

    mkdir("C:\\LAB1992");
    make_dos_name(fpath, dos_name, sizeof(dos_name));
    wsprintf(save_path, "C:\\LAB1992\\%s", (LPSTR)dos_name);
    wsprintf(raw_path, "/%s/%s/%s", (LPSTR)repo, (LPSTR)branch, (LPSTR)fpath);

    g_waiting = 1;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    st = gh_https_get(GH_RAW_HOST, raw_path, 0, "*/*",
                      &blen, save_path, err, sizeof(err));
    SetCursor(old_cur);
    g_waiting = 0;

    if (st <= 0) {
        set_status(err);
        set_detail_near(err);
        return;
    }

    lpBody = (char FAR *)GlobalLock(g_hBody);
    if (lpBody) {
        show_raw_preview(lpBody, blen);
        GlobalUnlock(g_hBody);
    }
    if (st >= 200 && st < 300) {
        g_online = 1;
        lstrcpyn(g_last_saved, save_path, sizeof(g_last_saved));
        wsprintf(msg, "Saved %s (%lu B, HTTP %d, TLS 1.3)", (LPSTR)save_path, blen, st);
        set_status(msg);
    } else {
        wsprintf(msg, "Raw fetch HTTP %d (%lu B)", st, blen);
        set_status(msg);
    }
}

static void do_build_c6(void) {
    char target[128];
    char base[16];
    char bat[512];
    char prompt[256];
    char def_path[64];
    HFILE hf;
    const char *p;
    const char *dot;
    int i;
    int has_def;

    if (g_last_saved[0] == 0) {
        set_status("Download a .C file into C:\\LAB1992\\ first.");
        return;
    }
    lstrcpyn(target, g_last_saved, sizeof(target));
    p = target;
    for (i = 0; target[i] != 0; i++) {
        if (target[i] == '\\' || target[i] == '/') p = target + i + 1;
    }
    dot = NULL;
    for (i = 0; p[i] != 0; i++) {
        if (p[i] == '.') dot = p + i;
    }
    if (!dot || lstrcmpi(dot, ".C") != 0) {
        wsprintf(prompt, "Last downloaded file (%s) is not a .C source file.", (LPSTR)p);
        set_status(prompt);
        return;
    }
    i = (int)(dot - p);
    if (i > 8) i = 8;
    lstrcpyn(base, p, i + 1);
    base[i] = 0;

    wsprintf(def_path, "C:\\LAB1992\\%s.DEF", (LPSTR)base);
    hf = _lopen(def_path, OF_READ);
    has_def = (hf != HFILE_ERROR);
    if (has_def) _lclose(hf);

    wsprintf(prompt, "Compile C:\\LAB1992\\%s.C with Microsoft C 6.0?\nOutput log: C:\\LOGS\\GHBUILD.LOG",
             (LPSTR)base);
    if (MessageBox(g_hWnd, prompt, "GITHUB92 - Build C6", MB_ICONQUESTION | MB_YESNO) != IDYES) {
        return;
    }

    mkdir("C:\\TMP");
    mkdir("C:\\LOGS");
    wsprintf(bat,
        "@echo off\r\n"
        "set PATH=D:\\WIN31\\DEV\\TOOLS;C:\\\r\n"
        "set LIB=D:\\WIN31\\CORE\\LIBW;D:\\WIN31\\DEV\\LIB\r\n"
        "set INCLUDE=D:\\WIN31\\CORE\\INC;D:\\WIN31\\DEV\\INC\r\n"
        "cd C:\\LAB1992\r\n"
        "cl -c -G2sw -W2 -AM -Oas -Zp %s.C > C:\\LOGS\\GHBUILD.LOG\r\n"
        "if errorlevel 1 goto done\r\n"
        "%s"
        "type C:\\LOGS\\GHBUILD.LOG\r\n"
        ":done\r\n"
        "pause\r\n",
        (LPSTR)base,
        (LPSTR)(has_def ? "echo Linking with DEF...\r\n" : "echo Compiled OBJ only (no .DEF found).\r\n"));

    hf = _lcreat("C:\\TMP\\GHBUILD.BAT", 0);
    if (hf == HFILE_ERROR) {
        set_status("Failed to create C:\\TMP\\GHBUILD.BAT");
        return;
    }
    _lwrite(hf, bat, lstrlen(bat));
    _lclose(hf);

    if (has_def) {
        char lnk_buf[160];
        wsprintf(lnk_buf, "%s.OBJ\r\n%s.EXE\r\n%s.MAP\r\nlibw mlibcew\r\n%s.DEF\r\n",
                 (LPSTR)base, (LPSTR)base, (LPSTR)base, (LPSTR)base);
        hf = _lcreat("C:\\TMP\\GHBUILD.LNK", 0);
        if (hf != HFILE_ERROR) {
            _lwrite(hf, lnk_buf, lstrlen(lnk_buf));
            _lclose(hf);
        }
        hf = _lcreat("C:\\TMP\\GHBUILD.BAT", 0);
        if (hf != HFILE_ERROR) {
            wsprintf(bat,
                "@echo off\r\n"
                "set PATH=D:\\WIN31\\DEV\\TOOLS;C:\\\r\n"
                "set LIB=D:\\WIN31\\CORE\\LIBW;D:\\WIN31\\DEV\\LIB\r\n"
                "set INCLUDE=D:\\WIN31\\CORE\\INC;D:\\WIN31\\DEV\\INC\r\n"
                "cd C:\\LAB1992\r\n"
                "cl -c -G2sw -W2 -AM -Oas -Zp %s.C > C:\\LOGS\\GHBUILD.LOG\r\n"
                "if errorlevel 1 goto fail\r\n"
                "link /NOD /AL:16 @C:\\TMP\\GHBUILD.LNK >> C:\\LOGS\\GHBUILD.LOG\r\n"
                "if errorlevel 1 goto fail\r\n"
                "rc -31 %s.EXE >> C:\\LOGS\\GHBUILD.LOG\r\n"
                "echo BUILD_OK >> C:\\LOGS\\GHBUILD.LOG\r\n"
                ":fail\r\n"
                "type C:\\LOGS\\GHBUILD.LOG\r\n"
                "pause\r\n",
                (LPSTR)base, (LPSTR)base);
            _lwrite(hf, bat, lstrlen(bat));
            _lclose(hf);
        }
    }

    WinExec("COMMAND.COM /C C:\\TMP\\GHBUILD.BAT", SW_SHOW);
    wsprintf(prompt, "Launched C 6.0 build for %s.C", (LPSTR)base);
    set_status(prompt);
}

static void do_ping(void) {
    static const unsigned char gw[4] = { 10, 0, 2, 2 };
    static const unsigned char dns[4] = { 1, 1, 1, 1 };
    unsigned int ms1;
    unsigned int ms2;
    int r1;
    int r2;
    char msg[160];
    HCURSOR old_cur;
    ms1 = 0;
    ms2 = 0;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    r1 = net92_ping(gw, 1500, &ms1);
    r2 = net92_ping(dns, 2000, &ms2);
    SetCursor(old_cur);
    if (r1 == NET92_OK || r2 == NET92_OK) {
        g_net_ready = 1;
        g_online = 1;
    }
    wsprintf(msg, "Ping 10.0.2.2: %s (%ums) | 1.1.1.1: %s (%ums)",
             (LPSTR)(r1 == NET92_OK ? "OK" : "ERR"), ms1,
             (LPSTR)(r2 == NET92_OK ? "OK" : "ERR"), ms2);
    set_status(msg);
    set_detail_near(msg);
}

static void do_copy(void) {
    HGLOBAL hg;
    char FAR *lp;
    int len;
    len = GetWindowTextLength(g_hDetail);
    if (len <= 0) return;
    if (len > (int)GH_DISP_CAP - 1) len = (int)GH_DISP_CAP - 1;
    hg = GlobalAlloc(GMEM_MOVEABLE, (DWORD)(len + 1));
    if (!hg) return;
    lp = (char FAR *)GlobalLock(hg);
    GetWindowText(g_hDetail, (LPSTR)lp, len + 1);
    GlobalUnlock(hg);
    if (OpenClipboard(g_hWnd)) {
        EmptyClipboard();
        SetClipboardData(CF_TEXT, hg);
        CloseClipboard();
        set_status("Copied detail pane to Clipboard.");
    } else {
        GlobalFree(hg);
    }
}

static void show_selected_item(void) {
    int sel;
    char buf[320];
    char sha[42];
    char msg[96];
    char auth[40];
    char date[16];
    char name[48];
    char path[128];
    unsigned long fsz;
    int is_dir;
    GH_COMMIT FAR *lpC;
    GH_FILE FAR *lpF;

    sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
    if (sel < 0) return;
    if (g_list_mode == MODE_COMMITS && sel < g_commit_count) {
        lpC = (GH_COMMIT FAR *)GlobalLock(g_hCommits);
        if (lpC) {
            lstrcpyn(sha, lpC[sel].sha, sizeof(sha));
            lstrcpyn(msg, lpC[sel].msg, sizeof(msg));
            lstrcpyn(auth, lpC[sel].author, sizeof(auth));
            lstrcpyn(date, lpC[sel].date, sizeof(date));
            GlobalUnlock(g_hCommits);
            wsprintf(buf, "Commit: %s\r\nAuthor: %s\r\nDate:   %s\r\n\r\n%s\r\n",
                     (LPSTR)sha, (LPSTR)auth, (LPSTR)date, (LPSTR)msg);
            set_detail_near(buf);
        }
    } else if (g_list_mode == MODE_FILES && sel < g_file_count) {
        lpF = (GH_FILE FAR *)GlobalLock(g_hFiles);
        if (lpF) {
            lstrcpyn(name, lpF[sel].name, sizeof(name));
            lstrcpyn(path, lpF[sel].path, sizeof(path));
            fsz = lpF[sel].size;
            is_dir = lpF[sel].is_dir;
            GlobalUnlock(g_hFiles);
            wsprintf(buf, "Entry: %s\r\nPath:  %s\r\nType:  %s\r\nSize:  %lu bytes\r\n\r\n"
                          "Click Download to save straight into C:\\LAB1992\\.",
                     (LPSTR)name, (LPSTR)path, (LPSTR)(is_dir ? "directory" : "file"), fsz);
            set_detail_near(buf);
        }
    }
}

/* Modal masked PAT dialog */
long FAR PASCAL _export TokenDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    char tmp[GH_MAX_TOK];
    (void)lParam;
    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "GitHub PAT (memory only, never saved):",
            WS_CHILD | WS_VISIBLE, 12, 10, 316, 18, hDlg, NULL, g_hInst, NULL);
        g_hTokEdit = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 32, 316, 24, hDlg, (HMENU)ID_TOK_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            66, 66, 72, 24, hDlg, (HMENU)ID_TOK_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE,
            148, 66, 72, 24, hDlg, (HMENU)ID_TOK_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            230, 66, 72, 24, hDlg, (HMENU)ID_TOK_CANCEL, g_hInst, NULL);
        if (g_hFontUI) SendMessage(g_hTokEdit, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SetFocus(g_hTokEdit);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_TOK_OK) {
            GetWindowText(g_hTokEdit, tmp, sizeof(tmp));
            trim_near(tmp);
            lstrcpyn(g_token, tmp, sizeof(g_token));
            g_token[sizeof(g_token) - 1] = 0;
            memset(tmp, 0, sizeof(tmp));
            SetWindowText(g_hTokEdit, "");
            update_tok_badge();
            set_status(lstrlen(g_token) > 0 ? "GitHub PAT set in memory." : "GitHub PAT cleared (public mode).");
            DestroyWindow(hDlg);
        } else if (wParam == ID_TOK_CLR) {
            memset(g_token, 0, sizeof(g_token));
            SetWindowText(g_hTokEdit, "");
            update_tok_badge();
            set_status("GitHub PAT cleared (public mode).");
            DestroyWindow(hDlg);
        } else if (wParam == ID_TOK_CANCEL) {
            SetWindowText(g_hTokEdit, "");
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        if (g_hTokEdit) SetWindowText(g_hTokEdit, "");
        DestroyWindow(hDlg);
        return 0;

    case WM_DESTROY:
        g_hTokDlg = NULL;
        g_hTokEdit = NULL;
        EnableWindow(g_hWnd, TRUE);
        SetActiveWindow(g_hWnd);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_token_dialog(void) {
    RECT rc;
    int dx;
    int dy;
    if (g_hTokDlg) {
        SetActiveWindow(g_hTokDlg);
        return;
    }
    GetWindowRect(g_hWnd, &rc);
    dx = rc.left + 120;
    dy = rc.top + 80;
    if (dx < 0) dx = 20;
    if (dy < 0) dy = 20;
    g_hTokDlg = CreateWindow("GitHubTokDlg", "Set GitHub Token",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        dx, dy, 346, 126, g_hWnd, NULL, g_hInst, NULL);
    if (g_hTokDlg) {
        EnableWindow(g_hWnd, FALSE);
        ShowWindow(g_hTokDlg, SW_SHOW);
        UpdateWindow(g_hTokDlg);
    }
}

static void layout_ui(HWND hWnd) {
    RECT rc;
    int cw;
    int ch;
    int list_w;
    int pane_y;
    int pane_h;
    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 400) cw = 400;
    if (ch < 240) ch = 240;
    pane_y = 68;
    pane_h = ch - pane_y - 30;
    if (pane_h < 60) pane_h = 60;
    list_w = cw * 42 / 100;
    if (g_hList) MoveWindow(g_hList, 8, pane_y, list_w, pane_h, TRUE);
    if (g_hDetail) MoveWindow(g_hDetail, 14 + list_w, pane_y, cw - list_w - 22, pane_h, TRUE);
}

static void run_auto_cmd(const char *cmd) {
    if (lstrcmpi(cmd, "COMMITS5") == 0) {
        do_fetch_commits(5);
    } else if (lstrcmpi(cmd, "COMMITS") == 0) {
        do_fetch_commits(10);
    } else if (lstrcmpi(cmd, "FILES") == 0) {
        do_fetch_files();
    } else if (lstrcmpi(cmd, "PING") == 0) {
        do_ping();
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    RECT r;
    HPEN pen_dk;
    HPEN pen_wh;
    HPEN old_pen;
    HBRUSH br;
    HFONT old_font;
    HWND hBtn;
    int cw;
    int ch;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        g_hRepo = CreateWindow("EDIT", GH_DEFAULT_REPO,
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            46, 8, 224, 22, hWnd, (HMENU)ID_REPO, g_hInst, NULL);
        g_hBranch = CreateWindow("EDIT", GH_DEFAULT_BR,
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            322, 8, 72, 22, hWnd, (HMENU)ID_BRANCH, g_hInst, NULL);
        g_hPath = CreateWindow("EDIT", GH_DEFAULT_PATH,
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            436, 8, 128, 22, hWnd, (HMENU)ID_PATH, g_hInst, NULL);

        hBtn = CreateWindow("BUTTON", "Commits", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            8, 36, 72, 24, hWnd, (HMENU)ID_BTN_COMMITS, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Files", WS_CHILD | WS_VISIBLE,
            86, 36, 56, 24, hWnd, (HMENU)ID_BTN_FILES, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Download", WS_CHILD | WS_VISIBLE,
            148, 36, 76, 24, hWnd, (HMENU)ID_BTN_DOWN, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Build C6", WS_CHILD | WS_VISIBLE,
            230, 36, 70, 24, hWnd, (HMENU)ID_BTN_BUILD, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Token", WS_CHILD | WS_VISIBLE,
            306, 36, 56, 24, hWnd, (HMENU)ID_BTN_TOKEN, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Ping", WS_CHILD | WS_VISIBLE,
            368, 36, 48, 24, hWnd, (HMENU)ID_BTN_PING, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Copy", WS_CHILD | WS_VISIBLE,
            422, 36, 48, 24, hWnd, (HMENU)ID_BTN_COPY, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        g_hList = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            8, 68, 260, 280, hWnd, (HMENU)ID_LIST, g_hInst, NULL);
        g_hDetail = CreateWindow("EDIT",
            "GITHUB92 - Direct TLS 1.3 GitHub Client\r\n"
            "API: https://" GH_API_HOST "\r\n"
            "Raw: https://" GH_RAW_HOST "\r\n"
            "Default repo: " GH_DEFAULT_REPO "\r\n\r\n"
            "Click Commits to fetch live commits or Files to browse & download .C/.DEF straight into C:\\LAB1992\\.\r\n",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
            274, 68, 390, 280, hWnd, (HMENU)ID_DETAIL, g_hInst, NULL);

        if (g_hFontUI) {
            SendMessage(g_hRepo, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hBranch, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hPath, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hList, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }
        if (g_hFontMono) {
            SendMessage(g_hDetail, WM_SETFONT, (WPARAM)g_hFontMono, FALSE);
        }

        load_token_from_env();
        if (net92_init() == NET92_OK) {
            g_net_ready = 1;
            wsprintf(g_status, "NE2000 ready | %s | Direct TLS 1.3 to api.github.com", (LPSTR)g_tok_badge);
        } else {
            lstrcpy(g_status, "NE2000 unavailable (check [ne2000] backend=slirp)");
        }
        layout_ui(hWnd);

        if (g_auto_cmd[0]) {
            g_auto_mode = 1;
            SetTimer(hWnd, 1, 700, NULL);
        }
        return 0;

    case WM_SIZE:
        layout_ui(hWnd);
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;

    case WM_TIMER:
        if (wParam == 1) {
            KillTimer(hWnd, 1);
            run_auto_cmd(g_auto_cmd);
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_COMMITS) do_fetch_commits(10);
        else if (wParam == ID_BTN_FILES) do_fetch_files();
        else if (wParam == ID_BTN_DOWN) do_download_selected();
        else if (wParam == ID_BTN_BUILD) do_build_c6();
        else if (wParam == ID_BTN_TOKEN) open_token_dialog();
        else if (wParam == ID_BTN_PING) do_ping();
        else if (wParam == ID_BTN_COPY) do_copy();
        else if (wParam == ID_LIST) {
            if (HIWORD(lParam) == LBN_SELCHANGE) show_selected_item();
            else if (HIWORD(lParam) == LBN_DBLCLK && g_list_mode == MODE_FILES) do_download_selected();
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cw = rc.right - rc.left;
        ch = rc.bottom - rc.top;
        old_font = g_hFontUI ? (HFONT)SelectObject(hdc, g_hFontUI) : NULL;
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 8, 12, "Repo:", 5);
        TextOut(hdc, 276, 12, "Branch:", 7);
        TextOut(hdc, 400, 12, "Path:", 5);

        r.left = 476; r.top = 36; r.right = cw - 6; r.bottom = 62;
        FillRect(hdc, &r, (HBRUSH)GetStockObject(LTGRAY_BRUSH));
        br = CreateSolidBrush(lstrlen(g_token) > 0 ? RGB(0, 128, 0) : RGB(0, 0, 128));
        r.left = 480; r.top = 42; r.right = 492; r.bottom = 54;
        FillRect(hdc, &r, br);
        DeleteObject(br);
        TextOut(hdc, 498, 41, g_tok_badge, lstrlen(g_tok_badge));

        r.left = 9; r.top = ch - 23; r.right = cw - 9; r.bottom = ch - 5;
        FillRect(hdc, &r, (HBRUSH)GetStockObject(LTGRAY_BRUSH));
        pen_dk = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
        pen_wh = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        old_pen = (HPEN)SelectObject(hdc, pen_dk);
        MoveTo(hdc, 8, ch - 24); LineTo(hdc, cw - 8, ch - 24);
        MoveTo(hdc, 8, ch - 24); LineTo(hdc, 8, ch - 5);
        SelectObject(hdc, pen_wh);
        MoveTo(hdc, 8, ch - 5); LineTo(hdc, cw - 8, ch - 5);
        LineTo(hdc, cw - 8, ch - 24);
        SelectObject(hdc, old_pen);
        DeleteObject(pen_dk);
        DeleteObject(pen_wh);

        br = CreateSolidBrush(g_online ? RGB(0, 128, 0) :
            (g_waiting ? RGB(128, 128, 0) :
            (g_net_ready ? RGB(128, 128, 0) : RGB(128, 0, 0))));
        r.left = 14; r.top = ch - 19; r.right = 24; r.bottom = ch - 9;
        FillRect(hdc, &r, br);
        DeleteObject(br);
        r.left = 28; r.top = ch - 22; r.right = cw - 10; r.bottom = ch - 6;
        ExtTextOut(hdc, 30, ch - 20, ETO_CLIPPED, &r, g_status, lstrlen(g_status), NULL);

        if (old_font) SelectObject(hdc, old_font);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        memset(g_token, 0, sizeof(g_token));
        if (g_hFontUI) {
            DeleteObject(g_hFontUI);
            g_hFontUI = NULL;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    HFILE hf;
    int n;
    (void)hPrev;

    g_hInst = hInst;
    g_auto_cmd[0] = 0;
    if (lpCmd && lpCmd[0]) {
        lstrcpyn(g_auto_cmd, lpCmd, sizeof(g_auto_cmd));
        g_auto_cmd[sizeof(g_auto_cmd) - 1] = 0;
        trim_near(g_auto_cmd);
    } else {
        hf = _lopen("C:\\WINDOWS\\GHCMD.TXT", OF_READ);
        if (hf != HFILE_ERROR) {
            n = _lread(hf, g_auto_cmd, sizeof(g_auto_cmd) - 1);
            _lclose(hf);
            if (n > 0) {
                g_auto_cmd[n] = 0;
                trim_near(g_auto_cmd);
            }
        }
    }

    g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GH_RAW_CAP);
    g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GH_BODY_CAP);
    g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GH_DISP_CAP);
    g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GH_REQ_CAP);
    g_hCommits = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)GH_MAX_ITEMS * sizeof(GH_COMMIT));
    g_hFiles = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)GH_MAX_ITEMS * sizeof(GH_FILE));
    if (!g_hRaw || !g_hBody || !g_hDisp || !g_hReq || !g_hCommits || !g_hFiles) {
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hDisp) GlobalFree(g_hDisp);
        if (g_hReq) GlobalFree(g_hReq);
        if (g_hCommits) GlobalFree(g_hCommits);
        if (g_hFiles) GlobalFree(g_hFiles);
        MessageBox(NULL, "Insufficient global memory for GITHUB92.", "GITHUB92", MB_ICONSTOP | MB_OK);
        return 1;
    }

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "GitHub92Class";
    RegisterClass(&wc);

    wc.lpfnWndProc = TokenDlgProc;
    wc.lpszClassName = "GitHubTokDlg";
    RegisterClass(&wc);

    hWnd = CreateWindow("GitHub92Class",
        "GITHUB92 - Direct TLS 1.3 GitHub Client (Windows 3.1)",
        WS_OVERLAPPEDWINDOW, 32, 28, 710, 420, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    memset(g_token, 0, sizeof(g_token));
    GlobalFree(g_hRaw);
    GlobalFree(g_hBody);
    GlobalFree(g_hDisp);
    GlobalFree(g_hReq);
    GlobalFree(g_hCommits);
    GlobalFree(g_hFiles);
    return msg.wParam;
}
