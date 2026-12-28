#include <windows.h>
#include <string.h>
#include <dos.h>
#include <direct.h>
#include "net92.h"
#include "tls92.h"

/*
 * CLOUD92.EXE - Twin-Pane WINFILE-Style Cloud Browser (GitHub Gist & WebDAV)
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Talks directly over native TLS 1.3 (X25519 + ChaCha20-Poly1305) to:
 *   - GitHub Gist API (https://api.github.com/gists)
 *   - Configurable HTTPS WebDAV endpoint (PROPFIND / GET / PUT)
 * Reads optional GITHUB_TOKEN from GetDOSEnvironment() or masked ES_PASSWORD
 * Auth dialog (supports Bearer token for Gist and user:pass Basic for WebDAV).
 */

#define ID_MODE_GIST    101
#define ID_MODE_DAV     102
#define ID_ENDPOINT     103
#define ID_LOCAL_DIR    104
#define ID_BTN_REFRESH  105
#define ID_BTN_DOWN     106
#define ID_BTN_UP       107
#define ID_BTN_OPEN     108
#define ID_BTN_AUTH     109
#define ID_LIST_LOCAL   110
#define ID_LIST_CLOUD   111
#define ID_INFO         112

#define ID_AUTH_EDIT    201
#define ID_AUTH_OK      202
#define ID_AUTH_CLR     203
#define ID_AUTH_CANCEL  204

#define CL_MODE_GIST    0
#define CL_MODE_DAV     1

#define CL_DEF_GIST     "https://api.github.com/gists"
#define CL_DEF_LOCAL    "C:\\LAB1992"
#define CL_MAX_AUTH     160
#define CL_MAX_LOCAL    120
#define CL_MAX_REMOTE   48

#define CL_RAW_CAP      61440UL
#define CL_BODY_CAP     57344UL
#define CL_REQ_CAP      24576UL

typedef struct {
    char name[14];
    int  is_dir;
    unsigned long size;
} CL_LOCAL;

typedef struct {
    char name[64];
    char url[220];
    char desc[48];
    int  is_dir;
    unsigned long size;
} CL_REMOTE;

typedef struct {
    char host[96];
    unsigned int port;
    char path[220];
} CL_URL;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEndpoint;
static HWND      g_hLocalDir;
static HWND      g_hListLocal;
static HWND      g_hListCloud;
static HWND      g_hInfo;
static HWND      g_hBtnGist;
static HWND      g_hBtnDav;
static HWND      g_hAuthDlg;
static HWND      g_hAuthEdit;
static HFONT     g_hFontUI;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hReq;
static HGLOBAL   g_hLocal;
static HGLOBAL   g_hRemote;

static char      g_auth[CL_MAX_AUTH];
static char      g_auth_badge[48];
static char      g_local_dir[128];
static char      g_status[160];
static char      g_near_chunk[1024];

static int       g_mode = CL_MODE_GIST;
static int       g_local_count = 0;
static int       g_remote_count = 0;
static int       g_net_ready = 0;
static int       g_online = 0;
static int       g_waiting = 0;

static char to_lower_ch(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static char to_upper_ch(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - ('a' - 'A'));
    return c;
}

static int far_ieq_n(const char FAR *a, const char *b, unsigned int n) {
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (to_lower_ch(a[i]) != to_lower_ch(b[i])) return 0;
        if (a[i] == 0) return 1;
    }
    return 1;
}

static int far_eq_n(const char FAR *a, const char *b, unsigned int n) {
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i]) return 0;
        if (a[i] == 0) return 1;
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
    if (*pos < cap) dst[*pos] = 0;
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
    while (s[start] == ' ' || s[start] == '\t') start++;
    if (start > 0) {
        for (i = 0; s[start + i] != 0; i++) s[i] = s[start + i];
        s[i] = 0;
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

static void update_auth_badge(void) {
    int len;
    len = lstrlen(g_auth);
    if (len > 0) {
        wsprintf(g_auth_badge, "Auth: SET (%d)", len);
    } else {
        lstrcpy(g_auth_badge, "Auth: NONE");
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

    g_auth[0] = 0;
    env = GetDOSEnvironment();
    if (!env) {
        update_auth_badge();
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
            while (*p != 0 && vlen < CL_MAX_AUTH - 1) g_auth[vlen++] = *p++;
            g_auth[vlen] = 0;
            trim_near(g_auth);
            break;
        }
        while (*p != 0) p++;
        p++;
    }
    update_auth_badge();
}

static void base64_encode(const char *in, char *out, int out_max) {
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int len;
    int i;
    int j;
    unsigned long v;

    len = lstrlen(in);
    i = 0;
    j = 0;
    while (i < len && j + 4 < out_max) {
        v = ((unsigned long)(unsigned char)in[i++]) << 16;
        if (i < len) v |= ((unsigned long)(unsigned char)in[i]) << 8;
        i++;
        if (i < len) v |= (unsigned long)(unsigned char)in[i];
        i++;
        out[j++] = b64[(v >> 18) & 0x3F];
        out[j++] = b64[(v >> 12) & 0x3F];
        out[j++] = (i - 1 <= len) ? b64[(v >> 6) & 0x3F] : '=';
        out[j++] = (i <= len) ? b64[v & 0x3F] : '=';
    }
    out[j] = 0;
}

static int cl_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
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

static int cl_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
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

static unsigned long header_content_length(const char FAR *raw, unsigned long hdr_end, int *found) {
    unsigned long ls;
    unsigned long i;
    unsigned long v;
    unsigned long cl;
    *found = 0;
    ls = 0;
    while (ls < hdr_end) {
        if (ls + 15 <= hdr_end && far_ieq_n(raw + ls, "content-length:", 15)) {
            v = ls + 15;
            while (v < hdr_end && (raw[v] == ' ' || raw[v] == '\t')) v++;
            cl = 0;
            while (v < hdr_end && raw[v] >= '0' && raw[v] <= '9') {
                cl = cl * 10 + (unsigned long)(raw[v] - '0');
                v++;
            }
            *found = 1;
            return cl;
        }
        i = ls;
        while (i < hdr_end && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static int header_get_location(const char FAR *raw, unsigned long hdr_end, char *out, int out_max) {
    unsigned long ls;
    unsigned long i;
    unsigned long v;
    int pos;
    ls = 0;
    while (ls < hdr_end) {
        if (ls + 9 <= hdr_end && far_ieq_n(raw + ls, "location:", 9)) {
            v = ls + 9;
            while (v < hdr_end && (raw[v] == ' ' || raw[v] == '\t')) v++;
            pos = 0;
            while (v < hdr_end && raw[v] != '\r' && raw[v] != '\n' && pos < out_max - 1) {
                out[pos++] = raw[v++];
            }
            out[pos] = 0;
            return pos > 0;
        }
        i = ls;
        while (i < hdr_end && raw[i] != '\n') i++;
        ls = i + 1;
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
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) p++;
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
            if (out + 1 < dcap) dst[out++] = src[p];
        }
        if (p < slen && src[p] == '\r') p++;
        if (p < slen && src[p] == '\n') p++;
    }
    dst[out] = 0;
    return out;
}

static int parse_url(const char *url, CL_URL *out) {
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

static void make_dos_name(const char *src, char *out, int out_max) {
    const char *base;
    const char *dot;
    int i;
    int j;
    char ch;
    base = src;
    for (i = 0; src[i] != 0; i++) {
        if (src[i] == '/' || src[i] == '\\') base = src + i + 1;
    }
    dot = NULL;
    for (i = 0; base[i] != 0; i++) {
        if (base[i] == '.') dot = base + i;
    }
    j = 0;
    for (i = 0; base[i] != 0 && (dot == NULL || base + i < dot) && j < 8 && j < out_max - 1; i++) {
        ch = to_upper_ch(base[i]);
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-') {
            out[j++] = ch;
        }
    }
    if (j == 0 && j < out_max - 1) out[j++] = 'C';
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

/* Generic HTTPS request (GET/POST/PUT/PROPFIND) over TLS 1.3 */
static int cl_https_req(const char *method, const char *url_in,
                        const char *content_type, const char *extra_hdr,
                        const char FAR *req_body, unsigned long req_body_len,
                        int send_auth, int basic_auth,
                        unsigned long *out_len, const char *save_file,
                        char *err_buf, int err_max) {
    CL_URL u;
    char cur_url[256];
    char orig_host[96];
    char loc[256];
    char b64[240];
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *lpReq;
    char FAR *lpRaw;
    char FAR *lpBody;
    unsigned long req_pos;
    unsigned long sent;
    unsigned long off;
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
    char msg[160];

    *out_len = 0;
    lstrcpyn(cur_url, url_in, sizeof(cur_url));
    if (!parse_url(cur_url, &u)) {
        lstrcpyn(err_buf, "Invalid HTTPS URL", err_max);
        return -1;
    }
    lstrcpyn(orig_host, u.host, sizeof(orig_host));

    for (hop = 0; hop < 3; hop++) {
        if (!parse_url(cur_url, &u)) {
            lstrcpyn(err_buf, "Invalid redirect URL", err_max);
            return -1;
        }
        tls = NULL;
        tcp.open = 0;
        wsprintf(msg, "DNS %s ...", (LPSTR)u.host);
        set_status(msg);
        r = net92_dns(u.host, ip);
        if (r != NET92_OK) {
            wsprintf(err_buf, "DNS failed: %s", (LPSTR)net92_last_err());
            return -2;
        }
        g_net_ready = 1;
        r = net92_tcp_connect(&tcp, ip, u.port, 10000);
        if (r != NET92_OK) {
            wsprintf(err_buf, "TCP connect failed: %s", (LPSTR)net92_last_err());
            return -3;
        }
        wsprintf(msg, "TLS 1.3 %s %s ...", (LPSTR)method, (LPSTR)u.host);
        set_status(msg);
        r = tls92_connect(&tls, cl_tls_send_cb, cl_tls_recv_cb, &tcp, u.host);
        if (r != TLS92_OK || !tls) {
            wsprintf(err_buf, "TLS 1.3 failed: %s", (LPSTR)tls92_last_err(tls));
            if (tls) tls92_close(tls);
            net92_tcp_close(&tcp);
            return -4;
        }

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
            return -5;
        }

        req_pos = 0;
        lpReq[0] = 0;
        far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, method);
        far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, " ");
        far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, u.path);
        far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, " HTTP/1.1\r\nHost: ");
        far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, u.host);
        far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, "\r\nUser-Agent: Cloud92/1.0 (Windows 3.1)\r\n");
        if (content_type && content_type[0]) {
            far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, "Content-Type: ");
            far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, content_type);
            far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, "\r\n");
        }
        if (extra_hdr && extra_hdr[0]) {
            far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, extra_hdr);
        }
        if (send_auth && lstrlen(g_auth) > 0 && lstrcmpi(u.host, orig_host) == 0) {
            if (basic_auth) {
                base64_encode(g_auth, b64, sizeof(b64));
                far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, "Authorization: Basic ");
                far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, b64);
                memset(b64, 0, sizeof(b64));
            } else {
                far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, "Authorization: Bearer ");
                far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, g_auth);
            }
            far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, "\r\n");
        }
        if (req_body && req_body_len > 0) {
            far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, "Content-Length: ");
            far_append_ulong(lpReq, &req_pos, CL_REQ_CAP, req_body_len);
            far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, "\r\n");
        }
        far_append_cstr(lpReq, &req_pos, CL_REQ_CAP, "Accept-Encoding: identity\r\nConnection: close\r\n\r\n");

        sent = 0;
        r = 0;
        while (sent < req_pos) {
            to_send = (unsigned int)((req_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (req_pos - sent));
            for (off = 0; off < to_send; off++) g_near_chunk[off] = lpReq[sent + off];
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) break;
            sent += (unsigned long)to_send;
        }
        /* Wipe header buffer holding auth credential immediately */
        for (off = 0; off < req_pos; off++) lpReq[off] = 0;

        if (r >= 0 && req_body && req_body_len > 0) {
            sent = 0;
            while (sent < req_body_len) {
                to_send = (unsigned int)((req_body_len - sent > sizeof(g_near_chunk)) ?
                                         sizeof(g_near_chunk) : (req_body_len - sent));
                for (off = 0; off < to_send; off++) g_near_chunk[off] = req_body[sent + off];
                r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
                if (r < 0) break;
                sent += (unsigned long)to_send;
            }
        }

        total = 0;
        got_hdr = 0;
        is_chunked = 0;
        has_cl = 0;
        clen = 0;
        hdr_end = 0;
        hdr_skip = 0;
        timeouts = 0;
        while (total + 1 < CL_RAW_CAP && r >= 0) {
            to_send = (unsigned int)((CL_RAW_CAP - 1 - total > sizeof(g_near_chunk)) ?
                                     sizeof(g_near_chunk) : (CL_RAW_CAP - 1 - total));
            r = tls92_recv(tls, (unsigned char *)g_near_chunk, to_send, 6000);
            if (r > 0) {
                timeouts = 0;
                for (i = 0; i < r; i++) lpRaw[total + (unsigned long)i] = g_near_chunk[i];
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
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) &&
            header_get_location(lpRaw, hdr_end, loc, sizeof(loc)) &&
            lstrcmpi(method, "GET") == 0) {
            GlobalUnlock(g_hReq);
            GlobalUnlock(g_hRaw);
            GlobalUnlock(g_hBody);
            lstrcpyn(cur_url, loc, sizeof(cur_url));
            continue;
        }

        if (is_chunked) {
            body_len = decode_chunked(lpRaw + hdr_end + hdr_skip,
                                      total - (hdr_end + hdr_skip),
                                      lpBody, CL_BODY_CAP);
        } else {
            body_len = total - (hdr_end + hdr_skip);
            if (has_cl && body_len > clen) body_len = clen;
            if (body_len >= CL_BODY_CAP) body_len = CL_BODY_CAP - 1;
            for (copy_n = 0; copy_n < body_len; copy_n++) {
                lpBody[copy_n] = lpRaw[hdr_end + hdr_skip + copy_n];
            }
            lpBody[body_len] = 0;
        }

        *out_len = body_len;
        if (save_file && save_file[0] && status >= 200 && status < 300) {
            hf = _lcreat(save_file, 0);
            if (hf != HFILE_ERROR) {
                sent = 0;
                while (sent < body_len) {
                    to_send = (unsigned int)((body_len - sent > sizeof(g_near_chunk)) ?
                                             sizeof(g_near_chunk) : (body_len - sent));
                    for (off = 0; off < to_send; off++) g_near_chunk[off] = lpBody[sent + off];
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

    lstrcpyn(err_buf, "Too many redirects", err_max);
    return -7;
}

static void refresh_local_pane(void) {
    struct find_t ft;
    char pattern[160];
    char row[64];
    CL_LOCAL FAR *lpL;
    unsigned rc;
    int len;

    GetWindowText(g_hLocalDir, g_local_dir, sizeof(g_local_dir));
    trim_near(g_local_dir);
    if (!g_local_dir[0]) lstrcpy(g_local_dir, CL_DEF_LOCAL);
    len = lstrlen(g_local_dir);
    if (len > 3 && g_local_dir[len - 1] == '\\') {
        g_local_dir[len - 1] = 0;
    }

    SendMessage(g_hListLocal, LB_RESETCONTENT, 0, 0L);
    g_local_count = 0;
    lpL = (CL_LOCAL FAR *)GlobalLock(g_hLocal);
    if (!lpL) return;

    wsprintf(pattern, "%s\\*.*", (LPSTR)g_local_dir);
    rc = _dos_findfirst(pattern, _A_NORMAL | _A_RDONLY | _A_SUBDIR, &ft);
    while (rc == 0 && g_local_count < CL_MAX_LOCAL) {
        if (lstrcmp(ft.name, ".") != 0) {
            lstrcpyn(lpL[g_local_count].name, ft.name, 14);
            lpL[g_local_count].is_dir = (ft.attrib & _A_SUBDIR) ? 1 : 0;
            lpL[g_local_count].size = (ft.size > 0) ? (unsigned long)ft.size : 0UL;
            if (lpL[g_local_count].is_dir) {
                wsprintf(row, "[DIR] %s", (LPSTR)ft.name);
            } else {
                wsprintf(row, "%-12s %8lu", (LPSTR)ft.name, lpL[g_local_count].size);
            }
            SendMessage(g_hListLocal, LB_ADDSTRING, 0, (LPARAM)(LPSTR)row);
            g_local_count++;
        }
        rc = _dos_findnext(&ft);
    }
    GlobalUnlock(g_hLocal);
}

static void skip_ws(const char FAR *j, unsigned long len, unsigned long *p) {
    char c;
    while (*p < len) {
        c = j[*p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') (*p)++;
        else break;
    }
}

static void read_json_str(const char FAR *j, unsigned long len, unsigned long *p, char *out, int out_max) {
    int pos;
    char esc;
    pos = 0;
    if (*p >= len || j[*p] != '"') {
        out[0] = 0;
        return;
    }
    (*p)++;
    while (*p < len) {
        if (j[*p] == '"') {
            (*p)++;
            break;
        }
        if (j[*p] == '\\' && *p + 1 < len) {
            (*p)++;
            esc = j[(*p)++];
            if (pos < out_max - 1) out[pos++] = (esc == 'n' || esc == 'r') ? ' ' : esc;
        } else {
            if (pos < out_max - 1) out[pos++] = j[*p];
            (*p)++;
        }
    }
    out[pos] = 0;
}

/* Parse GitHub /gists JSON array into CL_REMOTE entries (one per gist file) */
static int parse_gists_json(const char FAR *j, unsigned long len, CL_REMOTE FAR *out, int max_items) {
    unsigned long p;
    unsigned long ks;
    unsigned long kl;
    int depth;
    int in_files;
    int files_depth;
    int count;
    char c;
    char cur_desc[48];
    char cur_file[64];
    char cur_url[220];
    unsigned long cur_sz;
    unsigned long num;

    p = 0;
    depth = 0;
    in_files = 0;
    files_depth = -1;
    count = 0;
    cur_desc[0] = 0;
    cur_file[0] = 0;
    cur_url[0] = 0;
    cur_sz = 0;

    while (p < len && count < max_items) {
        skip_ws(j, len, &p);
        if (p >= len) break;
        c = j[p];
        if (c == '{') {
            depth++;
            if (depth == 2) {
                cur_desc[0] = 0;
                in_files = 0;
            }
            if (in_files && depth == files_depth + 1) {
                cur_url[0] = 0;
                cur_sz = 0;
            }
            p++;
        } else if (c == '[') {
            depth++;
            p++;
        } else if (c == '}' || c == ']') {
            if (c == '}' && in_files && depth == files_depth + 1) {
                if (cur_file[0] && cur_url[0]) {
                    lstrcpyn(out[count].name, cur_file, sizeof(out[count].name));
                    lstrcpyn(out[count].url, cur_url, sizeof(out[count].url));
                    lstrcpyn(out[count].desc, cur_desc, sizeof(out[count].desc));
                    out[count].is_dir = 0;
                    out[count].size = cur_sz;
                    count++;
                }
                cur_file[0] = 0;
                cur_url[0] = 0;
            }
            if (c == '}' && in_files && depth == files_depth) {
                in_files = 0;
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
                if (depth == 2 && kl == 11 && far_eq_n(j + ks, "description", 11) && j[p] == '"') {
                    read_json_str(j, len, &p, cur_desc, sizeof(cur_desc));
                } else if (depth == 2 && kl == 5 && far_eq_n(j + ks, "files", 5) && j[p] == '{') {
                    in_files = 1;
                    files_depth = depth + 1;
                } else if (in_files && depth == files_depth + 1 && kl == 8 && far_eq_n(j + ks, "filename", 8)) {
                    read_json_str(j, len, &p, cur_file, sizeof(cur_file));
                } else if (in_files && depth == files_depth + 1 && kl == 7 && far_eq_n(j + ks, "raw_url", 7)) {
                    read_json_str(j, len, &p, cur_url, sizeof(cur_url));
                } else if (in_files && depth == files_depth + 1 && kl == 4 && far_eq_n(j + ks, "size", 4)) {
                    num = 0;
                    while (p < len && j[p] >= '0' && j[p] <= '9') {
                        num = num * 10 + (unsigned long)(j[p] - '0');
                        p++;
                    }
                    cur_sz = num;
                }
            }
        } else {
            p++;
        }
    }
    return count;
}

/* Parse WebDAV PROPFIND XML response (<D:response> blocks) */
static int parse_webdav_xml(const char FAR *xml, unsigned long len, const char *base_url,
                            CL_REMOTE FAR *out, int max_items) {
    CL_URL bu;
    unsigned long p;
    unsigned long tag_end;
    int count;
    int is_dir;
    char href[220];
    char full[220];
    char name[64];
    unsigned long sz;
    int i;
    int j;

    parse_url(base_url, &bu);
    p = 0;
    count = 0;
    href[0] = 0;
    sz = 0;
    is_dir = 0;

    while (p < len && count < max_items) {
        if (xml[p] == '<') {
            p++;
            if (p + 8 < len && far_ieq_n(xml + p, "href>", 5)) {
                p += 5;
                i = 0;
                while (p < len && xml[p] != '<' && i < (int)sizeof(href) - 1) href[i++] = xml[p++];
                href[i] = 0;
            } else if (p + 10 < len && far_ieq_n(xml + p, "d:href>", 7)) {
                p += 7;
                i = 0;
                while (p < len && xml[p] != '<' && i < (int)sizeof(href) - 1) href[i++] = xml[p++];
                href[i] = 0;
            } else if (p + 12 < len && (far_ieq_n(xml + p, "collection", 10) ||
                       far_ieq_n(xml + p, "d:collection", 12))) {
                is_dir = 1;
            } else if (p + 20 < len && (far_ieq_n(xml + p, "getcontentlength>", 17) ||
                       far_ieq_n(xml + p, "d:getcontentlength>", 19))) {
                while (p < len && xml[p] != '>') p++;
                if (p < len) p++;
                sz = 0;
                while (p < len && xml[p] >= '0' && xml[p] <= '9') {
                    sz = sz * 10 + (unsigned long)(xml[p] - '0');
                    p++;
                }
            } else if (p + 12 < len && (far_ieq_n(xml + p, "/response>", 10) ||
                       far_ieq_n(xml + p, "/d:response>", 12))) {
                if (href[0]) {
                    if (strnicmp(href, "http", 4) == 0) {
                        lstrcpyn(full, href, sizeof(full));
                    } else {
                        wsprintf(full, "https://%s%s", (LPSTR)bu.host, (LPSTR)href);
                    }
                    j = lstrlen(href);
                    while (j > 0 && href[j - 1] == '/') j--;
                    i = j;
                    while (i > 0 && href[i - 1] != '/') i--;
                    if (j - i > 0) {
                        lstrcpyn(name, href + i, (j - i + 1 < 64) ? (j - i + 1) : 64);
                    } else {
                        lstrcpy(name, "/");
                    }
                    lstrcpyn(out[count].name, name, sizeof(out[count].name));
                    lstrcpyn(out[count].url, full, sizeof(out[count].url));
                    lstrcpy(out[count].desc, is_dir ? "WebDAV folder" : "WebDAV file");
                    out[count].is_dir = is_dir;
                    out[count].size = sz;
                    count++;
                }
                href[0] = 0;
                sz = 0;
                is_dir = 0;
            }
            tag_end = p;
            while (tag_end < len && xml[tag_end] != '>') tag_end++;
            p = (tag_end < len) ? tag_end + 1 : len;
        } else {
            p++;
        }
    }
    return count;
}

static void refresh_cloud_pane(void) {
    char url[256];
    char err[160];
    char row[160];
    char nm[64];
    unsigned long blen;
    unsigned long sz;
    int st;
    int i;
    int is_dir;
    HCURSOR old_cur;
    char FAR *lpBody;
    CL_REMOTE FAR *lpR;

    GetWindowText(g_hEndpoint, url, sizeof(url));
    trim_near(url);
    if (!url[0]) {
        set_status("Enter a GitHub Gist or HTTPS WebDAV endpoint URL.");
        return;
    }
    if (g_mode == CL_MODE_GIST && lstrcmpi(url, CL_DEF_GIST) == 0 && lstrlen(g_auth) == 0) {
        lstrcpy(url, "https://api.github.com/gists/public?per_page=15");
    }

    g_waiting = 1;
    g_online = 0;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (g_mode == CL_MODE_GIST) {
        st = cl_https_req("GET", url, NULL, "Accept: application/vnd.github+json\r\n",
                          NULL, 0, 1, 0, &blen, NULL, err, sizeof(err));
    } else {
        st = cl_https_req("PROPFIND", url, "application/xml", "Depth: 1\r\n",
                          NULL, 0, 1, 1, &blen, NULL, err, sizeof(err));
    }
    SetCursor(old_cur);
    g_waiting = 0;

    if (st <= 0) {
        set_status(err);
        SetWindowText(g_hInfo, (LPSTR)err);
        return;
    }

    g_online = (st >= 200 && st < 300);
    SendMessage(g_hListCloud, LB_RESETCONTENT, 0, 0L);
    g_remote_count = 0;

    lpBody = (char FAR *)GlobalLock(g_hBody);
    lpR = (CL_REMOTE FAR *)GlobalLock(g_hRemote);
    if (lpBody && lpR && st >= 200 && st < 300) {
        if (g_mode == CL_MODE_GIST) {
            g_remote_count = parse_gists_json(lpBody, blen, lpR, CL_MAX_REMOTE);
        } else {
            g_remote_count = parse_webdav_xml(lpBody, blen, url, lpR, CL_MAX_REMOTE);
        }
        for (i = 0; i < g_remote_count; i++) {
            lstrcpyn(nm, lpR[i].name, sizeof(nm));
            is_dir = lpR[i].is_dir;
            sz = lpR[i].size;
            if (is_dir) wsprintf(row, "[DIR] %s", (LPSTR)nm);
            else wsprintf(row, "%s (%lu B)", (LPSTR)nm, sz);
            SendMessage(g_hListCloud, LB_ADDSTRING, 0, (LPARAM)(LPSTR)row);
        }
        wsprintf(row, "%s HTTP %d | TLS 1.3 | %d cloud items (%lu B)",
                 (LPSTR)(g_mode == CL_MODE_GIST ? "Gist" : "WebDAV"), st, g_remote_count, blen);
        set_status(row);
    } else {
        wsprintf(row, "Cloud HTTP %d (%lu B)", st, blen);
        set_status(row);
    }
    if (lpR) GlobalUnlock(g_hRemote);
    if (lpBody) GlobalUnlock(g_hBody);
}

static void do_download(void) {
    int sel;
    char url[220];
    char name[64];
    char dos_name[16];
    char local_path[160];
    char err[160];
    char msg[180];
    unsigned long blen;
    int st;
    HCURSOR old_cur;
    CL_REMOTE FAR *lpR;

    sel = (int)SendMessage(g_hListCloud, LB_GETCURSEL, 0, 0L);
    if (sel < 0 || sel >= g_remote_count) {
        set_status("Select a file in the Cloud pane first.");
        return;
    }
    lpR = (CL_REMOTE FAR *)GlobalLock(g_hRemote);
    if (!lpR) return;
    if (lpR[sel].is_dir) {
        lstrcpyn(url, lpR[sel].url, sizeof(url));
        GlobalUnlock(g_hRemote);
        SetWindowText(g_hEndpoint, (LPSTR)url);
        refresh_cloud_pane();
        return;
    }
    lstrcpyn(name, lpR[sel].name, sizeof(name));
    lstrcpyn(url, lpR[sel].url, sizeof(url));
    GlobalUnlock(g_hRemote);

    make_dos_name(name, dos_name, sizeof(dos_name));
    wsprintf(local_path, "%s\\%s", (LPSTR)g_local_dir, (LPSTR)dos_name);

    g_waiting = 1;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    st = cl_https_req("GET", url, NULL, NULL, NULL, 0,
                      (g_mode == CL_MODE_DAV), (g_mode == CL_MODE_DAV),
                      &blen, local_path, err, sizeof(err));
    SetCursor(old_cur);
    g_waiting = 0;

    if (st >= 200 && st < 300) {
        g_online = 1;
        refresh_local_pane();
        wsprintf(msg, "Downloaded %s (%lu B, HTTP %d, TLS 1.3)", (LPSTR)local_path, blen, st);
        set_status(msg);
    } else if (st <= 0) {
        set_status(err);
    } else {
        wsprintf(msg, "Download HTTP %d (%lu B)", st, blen);
        set_status(msg);
    }
}

static void json_escape_append(char FAR *dst, unsigned long *pos, unsigned long cap,
                               const char *src, unsigned int slen) {
    static const char hex[] = "0123456789abcdef";
    unsigned int i;
    unsigned char ch;
    for (i = 0; i < slen; i++) {
        ch = (unsigned char)src[i];
        if (ch == '"') far_append_cstr(dst, pos, cap, "\\\"");
        else if (ch == '\\') far_append_cstr(dst, pos, cap, "\\\\");
        else if (ch == '\n') far_append_cstr(dst, pos, cap, "\\n");
        else if (ch == '\r') far_append_cstr(dst, pos, cap, "\\r");
        else if (ch == '\t') far_append_cstr(dst, pos, cap, "\\t");
        else if (ch < 0x20) {
            far_append_cstr(dst, pos, cap, "\\u00");
            far_append_ch(dst, pos, cap, hex[(ch >> 4) & 0x0F]);
            far_append_ch(dst, pos, cap, hex[ch & 0x0F]);
        } else {
            far_append_ch(dst, pos, cap, (char)ch);
        }
    }
}

static void do_upload(void) {
    int sel;
    char fname[14];
    char lpath[160];
    char url[256];
    char err[160];
    char msg[180];
    HFILE hf;
    HGLOBAL hUp;
    char FAR *lpUp;
    unsigned long up_pos;
    unsigned long blen;
    int n;
    int st;
    int ulen;
    HCURSOR old_cur;
    CL_LOCAL FAR *lpL;

    sel = (int)SendMessage(g_hListLocal, LB_GETCURSEL, 0, 0L);
    if (sel < 0 || sel >= g_local_count) {
        set_status("Select a file in the Local pane to upload.");
        return;
    }
    lpL = (CL_LOCAL FAR *)GlobalLock(g_hLocal);
    if (!lpL) return;
    if (lpL[sel].is_dir) {
        GlobalUnlock(g_hLocal);
        set_status("Cannot upload a directory; select a file.");
        return;
    }
    lstrcpyn(fname, lpL[sel].name, sizeof(fname));
    GlobalUnlock(g_hLocal);

    if (g_mode == CL_MODE_GIST && lstrlen(g_auth) == 0) {
        set_status("Gist upload requires GITHUB_TOKEN (click Auth).");
        return;
    }

    wsprintf(lpath, "%s\\%s", (LPSTR)g_local_dir, (LPSTR)fname);
    hf = _lopen(lpath, OF_READ);
    if (hf == HFILE_ERROR) {
        set_status("Failed to open local file.");
        return;
    }

    hUp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 24576UL);
    if (!hUp) {
        _lclose(hf);
        set_status("Out of memory for upload buffer.");
        return;
    }
    lpUp = (char FAR *)GlobalLock(hUp);
    up_pos = 0;

    if (g_mode == CL_MODE_GIST) {
        far_append_cstr(lpUp, &up_pos, 24576UL,
            "{\"description\":\"Uploaded from Windows 3.1 CLOUD92\",\"public\":false,\"files\":{\"");
        far_append_cstr(lpUp, &up_pos, 24576UL, fname);
        far_append_cstr(lpUp, &up_pos, 24576UL, "\":{\"content\":\"");
        while (up_pos + 16 < 24576UL) {
            n = _lread(hf, g_near_chunk, sizeof(g_near_chunk));
            if (n <= 0) break;
            json_escape_append(lpUp, &up_pos, 24576UL, g_near_chunk, (unsigned int)n);
        }
        far_append_cstr(lpUp, &up_pos, 24576UL, "\"}}}");
        _lclose(hf);

        GetWindowText(g_hEndpoint, url, sizeof(url));
        trim_near(url);
        if (!url[0]) lstrcpy(url, CL_DEF_GIST);
        old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
        st = cl_https_req("POST", url, "application/json",
                          "Accept: application/vnd.github+json\r\n",
                          lpUp, up_pos, 1, 0, &blen, NULL, err, sizeof(err));
        SetCursor(old_cur);
    } else {
        while (up_pos < 24576UL) {
            unsigned int want;
            want = (unsigned int)((24576UL - up_pos > sizeof(g_near_chunk)) ?
                                  sizeof(g_near_chunk) : (24576UL - up_pos));
            n = _lread(hf, g_near_chunk, want);
            if (n <= 0) break;
            for (st = 0; st < n; st++) lpUp[up_pos++] = g_near_chunk[st];
        }
        _lclose(hf);

        GetWindowText(g_hEndpoint, url, sizeof(url));
        trim_near(url);
        ulen = lstrlen(url);
        if (ulen > 0 && url[ulen - 1] != '/' && ulen + 1 < (int)sizeof(url)) {
            url[ulen++] = '/';
            url[ulen] = 0;
        }
        lstrcat(url, fname);
        old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
        st = cl_https_req("PUT", url, "application/octet-stream", NULL,
                          lpUp, up_pos, 1, 1, &blen, NULL, err, sizeof(err));
        SetCursor(old_cur);
    }

    GlobalUnlock(hUp);
    GlobalFree(hUp);

    if (st >= 200 && st < 300) {
        g_online = 1;
        wsprintf(msg, "Uploaded %s (HTTP %d, TLS 1.3)", (LPSTR)fname, st);
        set_status(msg);
        refresh_cloud_pane();
    } else if (st <= 0) {
        set_status(err);
    } else {
        wsprintf(msg, "Upload HTTP %d (%lu B)", st, blen);
        set_status(msg);
    }
}

static void launch_by_ext(const char *path) {
    const char *dot;
    char cmd[200];
    int i;
    dot = NULL;
    for (i = 0; path[i] != 0; i++) {
        if (path[i] == '.') dot = path + i;
    }
    if (dot && lstrcmpi(dot, ".WRI") == 0) {
        wsprintf(cmd, "WRITE.EXE %s", (LPSTR)path);
    } else if (dot && lstrcmpi(dot, ".BMP") == 0) {
        wsprintf(cmd, "PBRUSH.EXE %s", (LPSTR)path);
    } else {
        wsprintf(cmd, "NOTEPAD.EXE %s", (LPSTR)path);
    }
    WinExec(cmd, SW_SHOW);
    set_status(cmd);
}

static void do_open_file(void) {
    int sel;
    char fname[14];
    char path[160];
    CL_LOCAL FAR *lpL;
    CL_REMOTE FAR *lpR;
    char rurl[220];
    char rname[64];
    char dos_name[16];
    char err[160];
    unsigned long blen;
    int st;

    sel = (int)SendMessage(g_hListLocal, LB_GETCURSEL, 0, 0L);
    if (sel >= 0 && sel < g_local_count) {
        lpL = (CL_LOCAL FAR *)GlobalLock(g_hLocal);
        if (!lpL) return;
        lstrcpyn(fname, lpL[sel].name, sizeof(fname));
        if (lpL[sel].is_dir) {
            GlobalUnlock(g_hLocal);
            if (lstrcmp(fname, "..") == 0) {
                char *slash;
                slash = strrchr(g_local_dir, '\\');
                if (slash && slash > g_local_dir + 2) *slash = 0;
                else if (slash) slash[1] = 0;
            } else {
                wsprintf(path, "%s\\%s", (LPSTR)g_local_dir, (LPSTR)fname);
                lstrcpyn(g_local_dir, path, sizeof(g_local_dir));
            }
            SetWindowText(g_hLocalDir, (LPSTR)g_local_dir);
            refresh_local_pane();
            return;
        }
        GlobalUnlock(g_hLocal);
        wsprintf(path, "%s\\%s", (LPSTR)g_local_dir, (LPSTR)fname);
        launch_by_ext(path);
        return;
    }

    sel = (int)SendMessage(g_hListCloud, LB_GETCURSEL, 0, 0L);
    if (sel >= 0 && sel < g_remote_count) {
        lpR = (CL_REMOTE FAR *)GlobalLock(g_hRemote);
        if (!lpR) return;
        lstrcpyn(rname, lpR[sel].name, sizeof(rname));
        lstrcpyn(rurl, lpR[sel].url, sizeof(rurl));
        GlobalUnlock(g_hRemote);
        mkdir("C:\\WINDOWS\\TMP");
        make_dos_name(rname, dos_name, sizeof(dos_name));
        wsprintf(path, "C:\\WINDOWS\\TMP\\%s", (LPSTR)dos_name);
        st = cl_https_req("GET", rurl, NULL, NULL, NULL, 0,
                          (g_mode == CL_MODE_DAV), (g_mode == CL_MODE_DAV),
                          &blen, path, err, sizeof(err));
        if (st >= 200 && st < 300) {
            launch_by_ext(path);
        } else {
            set_status(st <= 0 ? err : "Failed to fetch remote file for viewing.");
        }
    }
}

/* Modal masked Auth dialog */
long FAR PASCAL _export AuthDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    char tmp[CL_MAX_AUTH];
    (void)lParam;
    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Gist PAT or WebDAV user:pass (memory only):",
            WS_CHILD | WS_VISIBLE, 12, 10, 316, 18, hDlg, NULL, g_hInst, NULL);
        g_hAuthEdit = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 32, 316, 24, hDlg, (HMENU)ID_AUTH_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            66, 66, 72, 24, hDlg, (HMENU)ID_AUTH_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE,
            148, 66, 72, 24, hDlg, (HMENU)ID_AUTH_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            230, 66, 72, 24, hDlg, (HMENU)ID_AUTH_CANCEL, g_hInst, NULL);
        if (g_hFontUI) SendMessage(g_hAuthEdit, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SetFocus(g_hAuthEdit);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_AUTH_OK) {
            GetWindowText(g_hAuthEdit, tmp, sizeof(tmp));
            trim_near(tmp);
            lstrcpyn(g_auth, tmp, sizeof(g_auth));
            memset(tmp, 0, sizeof(tmp));
            SetWindowText(g_hAuthEdit, "");
            update_auth_badge();
            set_status(lstrlen(g_auth) > 0 ? "Auth set in memory." : "Auth cleared.");
            DestroyWindow(hDlg);
        } else if (wParam == ID_AUTH_CLR) {
            memset(g_auth, 0, sizeof(g_auth));
            SetWindowText(g_hAuthEdit, "");
            update_auth_badge();
            set_status("Auth cleared.");
            DestroyWindow(hDlg);
        } else if (wParam == ID_AUTH_CANCEL) {
            SetWindowText(g_hAuthEdit, "");
            DestroyWindow(hDlg);
        }
        return 0;
    case WM_CLOSE:
        if (g_hAuthEdit) SetWindowText(g_hAuthEdit, "");
        DestroyWindow(hDlg);
        return 0;
    case WM_DESTROY:
        g_hAuthDlg = NULL;
        g_hAuthEdit = NULL;
        EnableWindow(g_hWnd, TRUE);
        SetActiveWindow(g_hWnd);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_auth_dialog(void) {
    RECT rc;
    int dx;
    int dy;
    if (g_hAuthDlg) {
        SetActiveWindow(g_hAuthDlg);
        return;
    }
    GetWindowRect(g_hWnd, &rc);
    dx = rc.left + 140;
    dy = rc.top + 80;
    if (dx < 0) dx = 20;
    if (dy < 0) dy = 20;
    g_hAuthDlg = CreateWindow("CloudAuthDlg", "Cloud Auth Credential",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        dx, dy, 346, 126, g_hWnd, NULL, g_hInst, NULL);
    if (g_hAuthDlg) {
        EnableWindow(g_hWnd, FALSE);
        ShowWindow(g_hAuthDlg, SW_SHOW);
        UpdateWindow(g_hAuthDlg);
    }
}

static void layout_ui(HWND hWnd) {
    RECT rc;
    int cw;
    int ch;
    int mid;
    int py;
    int ph;
    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 440) cw = 440;
    if (ch < 260) ch = 260;
    mid = cw / 2;
    py = 86;
    ph = ch - py - 50;
    if (ph < 60) ph = 60;
    if (g_hLocalDir) MoveWindow(g_hLocalDir, 50, 34, mid - 60, 22, TRUE);
    if (g_hEndpoint) MoveWindow(g_hEndpoint, mid + 54, 34, cw - mid - 62, 22, TRUE);
    if (g_hListLocal) MoveWindow(g_hListLocal, 8, py, mid - 12, ph, TRUE);
    if (g_hListCloud) MoveWindow(g_hListCloud, mid + 4, py, cw - mid - 12, ph, TRUE);
    if (g_hInfo) MoveWindow(g_hInfo, 8, ch - 46, cw - 16, 18, TRUE);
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
    int mid;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");

        g_hBtnGist = CreateWindow("BUTTON", "GitHub Gist", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
            8, 8, 92, 20, hWnd, (HMENU)ID_MODE_GIST, g_hInst, NULL);
        g_hBtnDav = CreateWindow("BUTTON", "WebDAV HTTPS", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
            106, 8, 108, 20, hWnd, (HMENU)ID_MODE_DAV, g_hInst, NULL);
        SendMessage(g_hBtnGist, BM_SETCHECK, 1, 0L);

        hBtn = CreateWindow("BUTTON", "Refresh", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            224, 6, 66, 23, hWnd, (HMENU)ID_BTN_REFRESH, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "<< Download", WS_CHILD | WS_VISIBLE,
            296, 6, 86, 23, hWnd, (HMENU)ID_BTN_DOWN, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Upload >>", WS_CHILD | WS_VISIBLE,
            388, 6, 74, 23, hWnd, (HMENU)ID_BTN_UP, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Open", WS_CHILD | WS_VISIBLE,
            468, 6, 54, 23, hWnd, (HMENU)ID_BTN_OPEN, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Auth", WS_CHILD | WS_VISIBLE,
            528, 6, 50, 23, hWnd, (HMENU)ID_BTN_AUTH, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        g_hLocalDir = CreateWindow("EDIT", CL_DEF_LOCAL,
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            50, 34, 260, 22, hWnd, (HMENU)ID_LOCAL_DIR, g_hInst, NULL);
        g_hEndpoint = CreateWindow("EDIT", CL_DEF_GIST,
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            370, 34, 300, 22, hWnd, (HMENU)ID_ENDPOINT, g_hInst, NULL);

        g_hListLocal = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            8, 86, 320, 260, hWnd, (HMENU)ID_LIST_LOCAL, g_hInst, NULL);
        g_hListCloud = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            336, 86, 320, 260, hWnd, (HMENU)ID_LIST_CLOUD, g_hInst, NULL);
        g_hInfo = CreateWindow("STATIC", "Twin-pane WINFILE cloud browser ready. Click Refresh to list cloud files.",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            8, 354, 650, 18, hWnd, (HMENU)ID_INFO, g_hInst, NULL);

        if (g_hFontUI) {
            SendMessage(g_hBtnGist, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hBtnDav, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hLocalDir, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hEndpoint, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hListLocal, WM_SETFONT, (WPARAM)GetStockObject(SYSTEM_FIXED_FONT), FALSE);
            SendMessage(g_hListCloud, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hInfo, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }

        lstrcpy(g_local_dir, CL_DEF_LOCAL);
        load_token_from_env();
        refresh_local_pane();
        if (net92_init() == NET92_OK) {
            g_net_ready = 1;
            wsprintf(g_status, "NE2000 ready | %s | Direct TLS 1.3", (LPSTR)g_auth_badge);
        } else {
            lstrcpy(g_status, "NE2000 unavailable (local pane active)");
        }
        layout_ui(hWnd);
        return 0;

    case WM_SIZE:
        layout_ui(hWnd);
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_MODE_GIST) {
            g_mode = CL_MODE_GIST;
            SetWindowText(g_hEndpoint, CL_DEF_GIST);
        } else if (wParam == ID_MODE_DAV) {
            g_mode = CL_MODE_DAV;
            SetWindowText(g_hEndpoint, "https://example.com/webdav/");
        } else if (wParam == ID_BTN_REFRESH) {
            refresh_local_pane();
            refresh_cloud_pane();
        } else if (wParam == ID_BTN_DOWN) {
            do_download();
        } else if (wParam == ID_BTN_UP) {
            do_upload();
        } else if (wParam == ID_BTN_OPEN) {
            do_open_file();
        } else if (wParam == ID_BTN_AUTH) {
            open_auth_dialog();
        } else if (wParam == ID_LIST_LOCAL) {
            if (HIWORD(lParam) == LBN_DBLCLK) do_open_file();
            else if (HIWORD(lParam) == LBN_SELCHANGE) {
                SendMessage(g_hListCloud, LB_SETCURSEL, (WPARAM)-1, 0L);
            }
        } else if (wParam == ID_LIST_CLOUD) {
            if (HIWORD(lParam) == LBN_DBLCLK) do_download();
            else if (HIWORD(lParam) == LBN_SELCHANGE) {
                int s;
                CL_REMOTE FAR *lpR;
                char info[240];
                SendMessage(g_hListLocal, LB_SETCURSEL, (WPARAM)-1, 0L);
                s = (int)SendMessage(g_hListCloud, LB_GETCURSEL, 0, 0L);
                if (s >= 0 && s < g_remote_count) {
                    lpR = (CL_REMOTE FAR *)GlobalLock(g_hRemote);
                    if (lpR) {
                        wsprintf(info, "%s | %lu B | %s",
                                 (LPSTR)lpR[s].name, lpR[s].size, (LPSTR)lpR[s].desc);
                        SetWindowText(g_hInfo, (LPSTR)info);
                        GlobalUnlock(g_hRemote);
                    }
                }
            }
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cw = rc.right - rc.left;
        ch = rc.bottom - rc.top;
        mid = cw / 2;
        old_font = g_hFontUI ? (HFONT)SelectObject(hdc, g_hFontUI) : NULL;
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 8, 38, "Local:", 6);
        TextOut(hdc, mid + 6, 38, "Cloud:", 6);
        TextOut(hdc, 8, 66, "LOCAL FILES (WINFILE)", 21);
        TextOut(hdc, mid + 6, 66, g_mode == CL_MODE_GIST ? "CLOUD: GITHUB GISTS" : "CLOUD: WEBDAV HTTPS", 19);

        r.left = 584; r.top = 6; r.right = cw - 6; r.bottom = 30;
        FillRect(hdc, &r, (HBRUSH)GetStockObject(LTGRAY_BRUSH));
        TextOut(hdc, 588, 11, g_auth_badge, lstrlen(g_auth_badge));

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
        memset(g_auth, 0, sizeof(g_auth));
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
    (void)hPrev;
    (void)lpCmd;

    g_hInst = hInst;
    g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, CL_RAW_CAP);
    g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, CL_BODY_CAP);
    g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, CL_REQ_CAP);
    g_hLocal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)CL_MAX_LOCAL * sizeof(CL_LOCAL));
    g_hRemote = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)CL_MAX_REMOTE * sizeof(CL_REMOTE));
    if (!g_hRaw || !g_hBody || !g_hReq || !g_hLocal || !g_hRemote) {
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hReq) GlobalFree(g_hReq);
        if (g_hLocal) GlobalFree(g_hLocal);
        if (g_hRemote) GlobalFree(g_hRemote);
        MessageBox(NULL, "Insufficient global memory for CLOUD92.", "CLOUD92", MB_ICONSTOP | MB_OK);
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
    wc.lpszClassName = "Cloud92Class";
    RegisterClass(&wc);

    wc.lpfnWndProc = AuthDlgProc;
    wc.lpszClassName = "CloudAuthDlg";
    RegisterClass(&wc);

    hWnd = CreateWindow("Cloud92Class",
        "CLOUD92 - Twin-Pane Cloud Browser (Gist / WebDAV over TLS 1.3)",
        WS_OVERLAPPEDWINDOW, 36, 28, 720, 440, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    memset(g_auth, 0, sizeof(g_auth));
    GlobalFree(g_hRaw);
    GlobalFree(g_hBody);
    GlobalFree(g_hReq);
    GlobalFree(g_hLocal);
    GlobalFree(g_hRemote);
    return msg.wParam;
}
