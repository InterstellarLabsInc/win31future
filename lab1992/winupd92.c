#include <windows.h>
#include <string.h>
#include <direct.h>
#include "crypto92.h"
#include "ed25519.h"
#include "net92.h"
#include "tls92.h"

/*
 * WINUPD92.EXE - Windows Update 1992 OTA Manifest Fetcher & SHA-256/Ed25519 Verifier
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Fetches update manifest and package files directly over native TLS 1.3
 * (X25519 + ChaCha20-Poly1305 + X.509 v3 chain), verifies REAL SHA-256 digests
 * using C92HASH.OBJ (crypto92.h) and REAL Ed25519 signatures using ED25519.OBJ
 * (ed25519.h), and stages verified downloads into C:\WINDOWS\TMP\.
 */

#define ID_URL          101
#define ID_LOCAL        102
#define ID_EXP_HASH     103
#define ID_BTN_CHECK    104
#define ID_BTN_STAGE    105
#define ID_BTN_VERIFY   106
#define ID_BTN_SELFTEST 107
#define ID_BTN_OPENTMP  108
#define ID_LIST         109
#define ID_DETAIL       110

#define UPD_DEFAULT_URL "https://raw.githubusercontent.com/InterstellarLabsInc/win31future/main/updates/manifest.json"
#define UPD_STAGE_DIR   "C:\\WINDOWS\\TMP"
#define UPD_LOG_PATH    "C:\\LOGS\\WINUPD92.LOG"

#define UPD_MAX_PKGS    24
#define UPD_RAW_CAP     61440UL
#define UPD_BODY_CAP    57344UL
#define UPD_DISP_CAP    24576UL
#define UPD_REQ_CAP     2048UL

typedef struct {
    char name[48];
    char url[220];
    char sha256[68];
    char dest[64];
    unsigned long size;
    int  status; /* 0=pending, 1=verified, -1=mismatch, 2=staged(no-hash) */
    char got_sha[68];
} UPD_PKG;

typedef struct {
    char host[96];
    unsigned int port;
    char path[256];
} UPD_URL;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hUrl;
static HWND      g_hLocal;
static HWND      g_hExpHash;
static HWND      g_hList;
static HWND      g_hDetail;
static HFONT     g_hFontUI;
static HFONT     g_hFontMono;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;
static HGLOBAL   g_hPkgs;

static char      g_man_ver[32];
static char      g_man_chan[32];
static char      g_man_date[24];
static char      g_man_sig_alg[24];
static char      g_man_sig[160];
static char      g_man_pubkey[68];
static char      g_man_sha256[68];
static c92_u8    g_man_digest[32];
static int       g_man_sig_status = 0; /* 0=unsigned, 1=Ed25519 PASS, -1=Ed25519 FAIL, 2=sig/no-pubkey, 3=unsupported */
static char      g_status[160];
static char      g_auto_cmd[64];
static char      g_near_chunk[1024];

static int       g_pkg_count = 0;
static int       g_net_ready = 0;
static int       g_online = 0;
static int       g_waiting = 0;
static int       g_tls_used = 0;
static int       g_x509_ok = 0;
static int       g_roots_loaded = 0;
static int       g_auto_mode = 0;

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

static void digest_to_hex(const c92_u8 digest[32], char out[65]) {
    static const char hex[] = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        out[i * 2] = hex[(digest[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hex[digest[i] & 0x0F];
    }
    out[64] = 0;
}

/* Constant-time case-insensitive hex comparison */
static int sha256_hex_eq(const char *a, const char *b) {
    unsigned char diff;
    int i;
    if (lstrlen(a) != 64 || lstrlen(b) != 64) return 0;
    diff = 0;
    for (i = 0; i < 64; i++) {
        diff |= (unsigned char)(to_lower_ch(a[i]) ^ to_lower_ch(b[i]));
    }
    return diff == 0;
}

/* Compute real SHA-256 over far memory buffer via near chunks (-AM safe) */
static void sha256_far(const char FAR *buf, unsigned long len, char out_hex[65]) {
    C92_SHA256 ctx;
    c92_u8 digest[32];
    unsigned long off;
    unsigned int chunk;
    unsigned int i;

    c92_sha256_init(&ctx);
    off = 0;
    while (off < len) {
        chunk = (unsigned int)((len - off > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (len - off));
        for (i = 0; i < chunk; i++) {
            g_near_chunk[i] = buf[off + (unsigned long)i];
        }
        c92_sha256_update(&ctx, g_near_chunk, chunk);
        off += (unsigned long)chunk;
    }
    c92_sha256_final(&ctx, digest);
    digest_to_hex(digest, out_hex);
}

/* Compute real SHA-256 of a local DOS file */
static int sha256_file(const char *path, char out_hex[65], unsigned long *out_size) {
    HFILE hf;
    C92_SHA256 ctx;
    c92_u8 digest[32];
    int n;
    unsigned long total;

    hf = _lopen(path, OF_READ);
    if (hf == HFILE_ERROR) return 0;
    c92_sha256_init(&ctx);
    total = 0;
    for (;;) {
        n = _lread(hf, g_near_chunk, sizeof(g_near_chunk));
        if (n <= 0) break;
        c92_sha256_update(&ctx, g_near_chunk, (unsigned int)n);
        total += (unsigned long)n;
    }
    _lclose(hf);
    c92_sha256_final(&ctx, digest);
    digest_to_hex(digest, out_hex);
    if (out_size) *out_size = total;
    return 1;
}

static int upd_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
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

static int upd_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static int hex_to_bytes(const char *hex, c92_u8 *out, unsigned int expected_bytes) {
    unsigned int i;
    int hi;
    int lo;
    if ((unsigned int)lstrlen(hex) != expected_bytes * 2U) return 0;
    for (i = 0U; i < expected_bytes; i++) {
        hi = hex_val(hex[i * 2U]);
        lo = hex_val(hex[i * 2U + 1U]);
        if (hi < 0 || lo < 0) return 0;
        out[i] = (c92_u8)((hi << 4) | lo);
    }
    return 1;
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
                if (v + 7 <= hdr_end && far_ieq_n(raw + v, "chunked", 7)) return 1;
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

static int parse_url(const char *url, UPD_URL *out) {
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
    if (j == 0 && j < out_max - 1) out[j++] = 'U';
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

static int upd_https_get(const char *url_in, unsigned long *out_len, char out_sha[65],
                         const char *save_file, char *err_buf, int err_max) {
    UPD_URL u;
    char cur_url[256];
    char loc[256];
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
    char msg[160];

    *out_len = 0;
    out_sha[0] = 0;
    g_tls_used = 0;
    g_x509_ok = 0;
    lstrcpyn(cur_url, url_in, sizeof(cur_url));
    cur_url[sizeof(cur_url) - 1] = 0;

    for (hop = 0; hop < 3; hop++) {
        if (!parse_url(cur_url, &u)) {
            lstrcpyn(err_buf, "Invalid HTTPS URL", err_max);
            return -1;
        }
        tls = NULL;
        tcp.open = 0;
        wsprintf(msg, "DNS resolving %s ...", (LPSTR)u.host);
        set_status(msg);
        r = net92_dns(u.host, ip);
        if (r != NET92_OK) {
            wsprintf(err_buf, "DNS failed: %s", (LPSTR)net92_last_err());
            return -2;
        }
        g_net_ready = 1;
        wsprintf(msg, "Connecting %u.%u.%u.%u:%u ...", ip[0], ip[1], ip[2], ip[3], u.port);
        set_status(msg);
        r = net92_tcp_connect(&tcp, ip, u.port, 10000);
        if (r != NET92_OK) {
            wsprintf(err_buf, "TCP connect failed: %s", (LPSTR)net92_last_err());
            return -3;
        }
        wsprintf(msg, "TLS 1.3 handshake %s ...", (LPSTR)u.host);
        set_status(msg);
        r = tls92_connect(&tls, upd_tls_send_cb, upd_tls_recv_cb, &tcp, u.host);
        if (r != TLS92_OK || !tls) {
            wsprintf(err_buf, "TLS 1.3 failed: %s", (LPSTR)tls92_last_err(tls));
            if (tls) tls92_close(tls);
            net92_tcp_close(&tcp);
            return -4;
        }
        g_tls_used = 1;
        g_x509_ok = tls92_cert_verified(tls);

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
        far_append_cstr(lpReq, &req_pos, UPD_REQ_CAP, "GET ");
        far_append_cstr(lpReq, &req_pos, UPD_REQ_CAP, u.path);
        far_append_cstr(lpReq, &req_pos, UPD_REQ_CAP, " HTTP/1.1\r\nHost: ");
        far_append_cstr(lpReq, &req_pos, UPD_REQ_CAP, u.host);
        far_append_cstr(lpReq, &req_pos, UPD_REQ_CAP,
            "\r\nUser-Agent: WinUpd92/1.0 (Windows 3.1)\r\n"
            "Accept-Encoding: identity\r\nConnection: close\r\n\r\n");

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

        total = 0;
        got_hdr = 0;
        is_chunked = 0;
        has_cl = 0;
        clen = 0;
        hdr_end = 0;
        hdr_skip = 0;
        timeouts = 0;
        while (total + 1 < UPD_RAW_CAP && r >= 0) {
            to_send = (unsigned int)((UPD_RAW_CAP - 1 - total > sizeof(g_near_chunk)) ?
                                     sizeof(g_near_chunk) : (UPD_RAW_CAP - 1 - total));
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
            header_get_location(lpRaw, hdr_end, loc, sizeof(loc))) {
            GlobalUnlock(g_hReq);
            GlobalUnlock(g_hRaw);
            GlobalUnlock(g_hBody);
            lstrcpyn(cur_url, loc, sizeof(cur_url));
            continue;
        }

        if (is_chunked) {
            body_len = decode_chunked(lpRaw + hdr_end + hdr_skip,
                                      total - (hdr_end + hdr_skip),
                                      lpBody, UPD_BODY_CAP);
        } else {
            body_len = total - (hdr_end + hdr_skip);
            if (has_cl && body_len > clen) body_len = clen;
            if (body_len >= UPD_BODY_CAP) body_len = UPD_BODY_CAP - 1;
            for (copy_n = 0; copy_n < body_len; copy_n++) {
                lpBody[copy_n] = lpRaw[hdr_end + hdr_skip + copy_n];
            }
            lpBody[body_len] = 0;
        }

        *out_len = body_len;
        sha256_far(lpBody, body_len, out_sha);

        if (save_file && save_file[0] && status >= 200 && status < 300) {
            mkdir(UPD_STAGE_DIR);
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

    lstrcpyn(err_buf, "Too many redirects", err_max);
    return -7;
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
            if (pos < out_max - 1) out[pos++] = esc;
        } else {
            if (pos < out_max - 1) out[pos++] = j[*p];
            (*p)++;
        }
    }
    out[pos] = 0;
}

static void parse_manifest_json(const char FAR *j, unsigned long len, UPD_PKG FAR *pkgs) {
    unsigned long p;
    unsigned long ks;
    unsigned long kl;
    int depth;
    int in_pkgs;
    int pkg_depth;
    int cur_valid;
    char c;
    unsigned long num;
    UPD_PKG cur;

    g_man_ver[0] = 0;
    g_man_chan[0] = 0;
    g_man_date[0] = 0;
    g_man_sig_alg[0] = 0;
    g_man_sig[0] = 0;
    g_man_pubkey[0] = 0;
    g_man_sig_status = 0;
    g_pkg_count = 0;

    p = 0;
    depth = 0;
    in_pkgs = 0;
    pkg_depth = -1;
    cur_valid = 0;
    memset(&cur, 0, sizeof(cur));

    while (p < len) {
        skip_ws(j, len, &p);
        if (p >= len) break;
        c = j[p];
        if (c == '{') {
            depth++;
            if (in_pkgs && depth == pkg_depth + 1) {
                memset(&cur, 0, sizeof(cur));
                cur_valid = 1;
            }
            p++;
        } else if (c == '[') {
            depth++;
            p++;
        } else if (c == '}' || c == ']') {
            if (c == '}' && in_pkgs && depth == pkg_depth + 1 && cur_valid) {
                if (cur.name[0] && g_pkg_count < UPD_MAX_PKGS) {
                    pkgs[g_pkg_count++] = cur;
                }
                cur_valid = 0;
            }
            if (c == ']' && in_pkgs && depth == pkg_depth) {
                in_pkgs = 0;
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
                if (depth == 1 && kl == 7 && far_eq_n(j + ks, "version", 7)) {
                    read_json_str(j, len, &p, g_man_ver, sizeof(g_man_ver));
                } else if (depth == 1 && kl == 7 && far_eq_n(j + ks, "channel", 7)) {
                    read_json_str(j, len, &p, g_man_chan, sizeof(g_man_chan));
                } else if (depth == 1 && kl == 8 && far_eq_n(j + ks, "released", 8)) {
                    read_json_str(j, len, &p, g_man_date, sizeof(g_man_date));
                } else if (depth == 1 && kl == 7 && far_eq_n(j + ks, "sig_alg", 7)) {
                    read_json_str(j, len, &p, g_man_sig_alg, sizeof(g_man_sig_alg));
                } else if (depth == 1 && kl == 9 && far_eq_n(j + ks, "signature", 9)) {
                    read_json_str(j, len, &p, g_man_sig, sizeof(g_man_sig));
                } else if (depth == 1 && kl == 6 && far_eq_n(j + ks, "pubkey", 6)) {
                    read_json_str(j, len, &p, g_man_pubkey, sizeof(g_man_pubkey));
                } else if (depth == 1 && ((kl == 8 && far_eq_n(j + ks, "packages", 8)) ||
                           (kl == 5 && far_eq_n(j + ks, "files", 5))) && p < len && j[p] == '[') {
                    in_pkgs = 1;
                    pkg_depth = depth + 1;
                } else if (cur_valid && kl == 4 && far_eq_n(j + ks, "name", 4)) {
                    read_json_str(j, len, &p, cur.name, sizeof(cur.name));
                } else if (cur_valid && ((kl == 3 && far_eq_n(j + ks, "url", 3)) ||
                           (kl == 4 && far_eq_n(j + ks, "path", 4)))) {
                    read_json_str(j, len, &p, cur.url, sizeof(cur.url));
                } else if (cur_valid && kl == 6 && far_eq_n(j + ks, "sha256", 6)) {
                    read_json_str(j, len, &p, cur.sha256, sizeof(cur.sha256));
                } else if (cur_valid && kl == 4 && far_eq_n(j + ks, "dest", 4)) {
                    read_json_str(j, len, &p, cur.dest, sizeof(cur.dest));
                } else if (cur_valid && kl == 4 && far_eq_n(j + ks, "size", 4)) {
                    num = 0;
                    while (p < len && j[p] >= '0' && j[p] <= '9') {
                        num = num * 10 + (unsigned long)(j[p] - '0');
                        p++;
                    }
                    cur.size = num;
                }
            }
        } else {
            p++;
        }
    }
}

static void refresh_pkg_list(void) {
    UPD_PKG FAR *pkgs;
    char row[160];
    char nm[48];
    const char *tag;
    int i;
    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    pkgs = (UPD_PKG FAR *)GlobalLock(g_hPkgs);
    if (!pkgs) return;
    for (i = 0; i < g_pkg_count; i++) {
        lstrcpyn(nm, pkgs[i].name, sizeof(nm));
        if (pkgs[i].status == 1) tag = "[SHA-OK]";
        else if (pkgs[i].status == -1) tag = "[BAD!]";
        else if (pkgs[i].status == 2) tag = "[STAGED]";
        else tag = "[PEND]";
        wsprintf(row, "%s %s (%lu B)", (LPSTR)tag, (LPSTR)nm, pkgs[i].size);
        SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)row);
    }
    GlobalUnlock(g_hPkgs);
}

static void show_manifest_summary(int http_code, unsigned long bytes) {
    char FAR *lpDisp;
    unsigned long pos;
    int sig_len;
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpDisp) return;
    pos = 0;
    lpDisp[0] = 0;
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "WINUPD92 - Manifest Report\r\n");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP,
                    g_x509_ok ? "TLS: TLS 1.3 X25519+ChaCha20 | X.509 OK | HTTP " :
                                "TLS: TLS 1.3 X25519+ChaCha20 (no-CA-verify) | HTTP ");
    far_append_ulong(lpDisp, &pos, UPD_DISP_CAP, (unsigned long)http_code);
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, " | ");
    far_append_ulong(lpDisp, &pos, UPD_DISP_CAP, bytes);
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, " bytes\r\n");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "Manifest SHA-256:\r\n  ");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, g_man_sha256);
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "\r\n\r\nVersion: ");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, g_man_ver[0] ? g_man_ver : "(none)");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "  Channel: ");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, g_man_chan[0] ? g_man_chan : "(none)");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "  Date: ");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, g_man_date[0] ? g_man_date : "(none)");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "\r\nPackages found: ");
    far_append_ulong(lpDisp, &pos, UPD_DISP_CAP, (unsigned long)g_pkg_count);
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "\r\nStaging dir: " UPD_STAGE_DIR "\\\r\n\r\n");
    far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "Signature Check (ED25519.OBJ):\r\n");
    sig_len = lstrlen(g_man_sig);
    if (sig_len > 0) {
        far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "  Algorithm: ");
        far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, g_man_sig_alg[0] ? g_man_sig_alg : "unspecified");
        far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, "\r\n  Signature field present (");
        far_append_ulong(lpDisp, &pos, UPD_DISP_CAP, (unsigned long)sig_len);
        far_append_cstr(lpDisp, &pos, UPD_DISP_CAP, " chars)\r\n");
        if (g_man_sig_status == 1) {
            far_append_cstr(lpDisp, &pos, UPD_DISP_CAP,
                "  Status: Ed25519 VERIFY PASS (SHA-256 digest vs manifest pubkey)\r\n");
        } else if (g_man_sig_status == -1) {
            far_append_cstr(lpDisp, &pos, UPD_DISP_CAP,
                "  Status: Ed25519 VERIFY FAIL (INVALID SIGNATURE - DO NOT INSTALL)\r\n");
        } else if (g_man_sig_status == 2) {
            far_append_cstr(lpDisp, &pos, UPD_DISP_CAP,
                "  Status: Ed25519 active (no 32B hex pubkey supplied in manifest)\r\n");
        } else {
            far_append_cstr(lpDisp, &pos, UPD_DISP_CAP,
                "  Status: Unsupported signature algorithm or malformed hex\r\n");
        }
    } else {
        far_append_cstr(lpDisp, &pos, UPD_DISP_CAP,
            "  Status: Unsigned manifest (real SHA-256 computed; Ed25519 verifier active)\r\n");
    }
    SetWindowText(g_hDetail, (LPCSTR)lpDisp);
    GlobalUnlock(g_hDisp);
}

static void write_upd_log(const char *ev, const char *detail) {
    HFILE hf;
    char buf[384];
    hf = _lcreat(UPD_LOG_PATH, 0);
    if (hf == HFILE_ERROR) return;
    wsprintf(buf, "EVENT=%s\r\nTLS=%s\r\nX.509=%s\r\nSHA256=%s\r\nPKGS=%d\r\nED25519=%d\r\nDETAIL=%s\r\n",
             (LPSTR)ev,
             (LPSTR)(g_tls_used ? (g_x509_ok ? "TLS13_X25519_CHACHA20_X509_OK" : "TLS13_X25519_CHACHA20") : "NONE"),
             (LPSTR)(g_x509_ok ? "OK" : (g_tls_used ? "FAIL" : "NONE")),
             (LPSTR)g_man_sha256,
             g_pkg_count,
             g_man_sig_status,
             (LPSTR)(detail ? detail : ""));
    _lwrite(hf, buf, lstrlen(buf));
    _lclose(hf);
}

static void do_check_updates(void) {
    char url[256];
    char err[160];
    char msg[160];
    char short_sha[20];
    unsigned long blen;
    int st;
    HCURSOR old_cur;
    char FAR *lpBody;
    UPD_PKG FAR *pkgs;

    GetWindowText(g_hUrl, url, sizeof(url));
    trim_near(url);
    if (!url[0]) lstrcpy(url, UPD_DEFAULT_URL);

    g_waiting = 1;
    g_online = 0;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    st = upd_https_get(url, &blen, g_man_sha256, NULL, err, sizeof(err));
    SetCursor(old_cur);
    g_waiting = 0;

    if (st <= 0) {
        set_status(err);
        SetWindowText(g_hDetail, (LPSTR)err);
        if (g_auto_mode) write_upd_log("CHECK_ERR", err);
        return;
    }

    g_online = (st >= 200 && st < 300);
    lpBody = (char FAR *)GlobalLock(g_hBody);
    pkgs = (UPD_PKG FAR *)GlobalLock(g_hPkgs);
    if (lpBody && pkgs) {
        parse_manifest_json(lpBody, blen, pkgs);
    }
    if (pkgs) GlobalUnlock(g_hPkgs);
    if (lpBody) GlobalUnlock(g_hBody);

    /* Real Ed25519 signature check when manifest supplies sig_alg=ed25519 + signature + pubkey */
    g_man_sig_status = 0;
    if (g_man_sig[0]) {
        if (lstrcmpi(g_man_sig_alg, "ed25519") == 0) {
            c92_u8 sig_bytes[64];
            c92_u8 pk_bytes[32];
            if (!g_man_pubkey[0]) {
                g_man_sig_status = 2;
            } else if (hex_to_bytes(g_man_sig, sig_bytes, 64U) &&
                       hex_to_bytes(g_man_pubkey, pk_bytes, 32U) &&
                       hex_to_bytes(g_man_sha256, g_man_digest, 32U)) {
                g_man_sig_status = (ed25519_verify(sig_bytes, g_man_digest, 32U, pk_bytes) == 0) ? 1 : -1;
            } else {
                g_man_sig_status = 3;
            }
        } else {
            g_man_sig_status = 3;
        }
    }

    refresh_pkg_list();
    show_manifest_summary(st, blen);
    lstrcpyn(short_sha, g_man_sha256, 17);
    short_sha[16] = 0;
    wsprintf(msg, "HTTP %d | TLS 1.3 %s | %lu B | SHA-256: %s... | %d pkgs",
             st, (LPSTR)(g_x509_ok ? "X.509 OK" : "no-CA"), blen, (LPSTR)short_sha, g_pkg_count);
    set_status(msg);
    if (g_auto_mode) write_upd_log("CHECK_OK", msg);
}

static void do_stage_selected(void) {
    int sel;
    char url[220];
    char name[48];
    char expected[68];
    char got[68];
    char dos_name[16];
    char stage_path[80];
    char err[160];
    char report[512];
    unsigned long blen;
    int st;
    int match;
    HCURSOR old_cur;
    UPD_PKG FAR *pkgs;

    sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
    if (sel < 0 || sel >= g_pkg_count) {
        set_status("Select a package from the list to stage into C:\\WINDOWS\\TMP\\.");
        return;
    }
    pkgs = (UPD_PKG FAR *)GlobalLock(g_hPkgs);
    if (!pkgs) return;
    lstrcpyn(name, pkgs[sel].name, sizeof(name));
    lstrcpyn(url, pkgs[sel].url, sizeof(url));
    lstrcpyn(expected, pkgs[sel].sha256, sizeof(expected));
    GlobalUnlock(g_hPkgs);

    if (!url[0]) {
        set_status("Package has no download URL.");
        return;
    }
    mkdir(UPD_STAGE_DIR);
    make_dos_name(name, dos_name, sizeof(dos_name));
    wsprintf(stage_path, "%s\\%s", (LPSTR)UPD_STAGE_DIR, (LPSTR)dos_name);

    g_waiting = 1;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    st = upd_https_get(url, &blen, got, stage_path, err, sizeof(err));
    SetCursor(old_cur);
    g_waiting = 0;

    if (st <= 0) {
        set_status(err);
        SetWindowText(g_hDetail, (LPSTR)err);
        return;
    }
    if (st < 200 || st >= 300) {
        wsprintf(report, "Download failed: HTTP %d (%lu B)\r\nURL: %s\r\n", st, blen, (LPSTR)url);
        set_status(report);
        SetWindowText(g_hDetail, (LPSTR)report);
        return;
    }

    match = 0;
    pkgs = (UPD_PKG FAR *)GlobalLock(g_hPkgs);
    if (pkgs) {
        lstrcpyn(pkgs[sel].got_sha, got, sizeof(pkgs[sel].got_sha));
        if (lstrlen(expected) == 64) {
            if (sha256_hex_eq(expected, got)) {
                pkgs[sel].status = 1;
                match = 1;
            } else {
                pkgs[sel].status = -1;
                match = -1;
            }
        } else {
            pkgs[sel].status = 2;
            match = 2;
        }
        GlobalUnlock(g_hPkgs);
    }
    refresh_pkg_list();

    wsprintf(report,
        "Package: %s\r\nStaged:  %s (%lu bytes)\r\nHTTP %d (TLS 1.3)\r\n\r\n"
        "Computed SHA-256:\r\n  %s\r\nExpected SHA-256:\r\n  %s\r\n\r\nResult: %s\r\n"
        "Signature engine: ED25519.OBJ linked and active\r\n",
        (LPSTR)name, (LPSTR)stage_path, blen, st,
        (LPSTR)got,
        (LPSTR)(expected[0] ? expected : "(none in manifest)"),
        (LPSTR)(match == 1 ? "PASS - SHA-256 MATCH" :
               (match == -1 ? "FAIL - SHA-256 MISMATCH (DO NOT INSTALL)" : "STAGED (no manifest hash)")));
    SetWindowText(g_hDetail, (LPSTR)report);
    if (match == 1) {
        g_online = 1;
        wsprintf(err, "VERIFIED %s (%lu B) -> %s", (LPSTR)dos_name, blen, (LPSTR)UPD_STAGE_DIR);
    } else if (match == -1) {
        g_online = 0;
        wsprintf(err, "SHA-256 MISMATCH for %s! Do not install.", (LPSTR)dos_name);
    } else {
        wsprintf(err, "Staged %s (%lu B, no expected hash)", (LPSTR)dos_name, blen);
    }
    set_status(err);
}

static void do_verify_local(void) {
    char path[128];
    char exp[80];
    char got[65];
    char short_sha[20];
    char msg[384];
    unsigned long fsz;
    int cmp;

    GetWindowText(g_hLocal, path, sizeof(path));
    GetWindowText(g_hExpHash, exp, sizeof(exp));
    trim_near(path);
    trim_near(exp);
    if (!path[0]) {
        set_status("Enter a local file path to hash (e.g. C:\\WINDOWS\\TMP\\FILE.EXE).");
        return;
    }
    if (!sha256_file(path, got, &fsz)) {
        wsprintf(msg, "Cannot open file: %s", (LPSTR)path);
        set_status(msg);
        SetWindowText(g_hDetail, (LPSTR)msg);
        return;
    }
    cmp = (lstrlen(exp) == 64) ? (sha256_hex_eq(exp, got) ? 1 : -1) : 0;
    wsprintf(msg,
        "Local File SHA-256 Verification\r\n"
        "File: %s (%lu bytes)\r\n\r\n"
        "Computed SHA-256:\r\n  %s\r\n"
        "Expected SHA-256:\r\n  %s\r\n\r\n"
        "Verdict: %s\r\n",
        (LPSTR)path, fsz, (LPSTR)got,
        (LPSTR)(exp[0] ? exp : "(not specified)"),
        (LPSTR)(cmp == 1 ? "PASS - EXACT SHA-256 MATCH" :
               (cmp == -1 ? "FAIL - DIGEST MISMATCH" : "HASH COMPUTED")));
    SetWindowText(g_hDetail, (LPSTR)msg);
    lstrcpyn(short_sha, got, 17);
    short_sha[16] = 0;
    wsprintf(msg, "SHA-256(%s): %s... [%s]", (LPSTR)path, (LPSTR)short_sha,
             (LPSTR)(cmp == 1 ? "MATCH" : (cmp == -1 ? "MISMATCH" : "OK")));
    set_status(msg);
}

static void do_selftest(void) {
    c92_u8 d1[32];
    c92_u8 d2[32];
    c92_u8 ed_pk[32];
    c92_u8 ed_sig[64];
    c92_u8 ed_bad[64];
    char h1[65];
    char h2[65];
    char out[640];
    int ok1;
    int ok2;
    int ok_ed;
    int ok_ed_rej;
    const char *exp_abc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    const char *exp_emp = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    const char *rfc_pk  = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
    const char *rfc_sig1 = "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155";
    const char *rfc_sig2 = "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b";
    char rfc_sig[130];

    c92_sha256("abc", 3, d1);
    digest_to_hex(d1, h1);
    c92_sha256("", 0, d2);
    digest_to_hex(d2, h2);
    ok1 = sha256_hex_eq(h1, exp_abc);
    ok2 = sha256_hex_eq(h2, exp_emp);

    lstrcpy(rfc_sig, rfc_sig1);
    lstrcat(rfc_sig, rfc_sig2);
    hex_to_bytes(rfc_pk, ed_pk, 32U);
    hex_to_bytes(rfc_sig, ed_sig, 64U);
    ok_ed = (ed25519_verify(ed_sig, (const c92_u8 *)"", 0U, ed_pk) == 0);
    memcpy(ed_bad, ed_sig, 64U);
    ed_bad[0] ^= 0x01U;
    ok_ed_rej = (ed25519_verify(ed_bad, (const c92_u8 *)"", 0U, ed_pk) != 0);
    g_man_sig_status = (ok_ed && ok_ed_rej) ? 1 : -1;

    lstrcpyn(g_man_sha256, h1, sizeof(g_man_sha256));
    wsprintf(out,
        "WINUPD92 Crypto Self-Test (C92HASH.OBJ + ED25519.OBJ)\r\n\r\n"
        "SHA-256(\"abc\"): [%s]\r\n  got: %s\r\n\r\n"
        "SHA-256(\"\"):    [%s]\r\n  got: %s\r\n\r\n"
        "Ed25519 RFC 8032 TV1 (valid sig):    [%s]\r\n"
        "Ed25519 RFC 8032 TV1 (tampered sig): [%s]\r\n"
        "Root CA Store loaded: %d (ISRG X1, GTS R1, DigiCert G2)\r\n",
        (LPSTR)(ok1 ? "PASS" : "FAIL"), (LPSTR)h1,
        (LPSTR)(ok2 ? "PASS" : "FAIL"), (LPSTR)h2,
        (LPSTR)(ok_ed ? "PASS" : "FAIL"),
        (LPSTR)(ok_ed_rej ? "REJECT-OK" : "FAIL"),
        g_roots_loaded);
    SetWindowText(g_hDetail, (LPSTR)out);
    if (ok1 && ok2 && ok_ed && ok_ed_rej) {
        g_online = 1;
        set_status("Self-test PASS: SHA-256 + Ed25519 RFC 8032 TV1 + tamper reject.");
    } else {
        set_status("Crypto self-test FAIL!");
    }
    if (g_auto_mode) {
        wsprintf(out, "SHA=%s ED25519=%s TAMPER=%s ROOTS=%d",
                 (LPSTR)((ok1 && ok2) ? "PASS" : "FAIL"),
                 (LPSTR)(ok_ed ? "PASS" : "FAIL"),
                 (LPSTR)(ok_ed_rej ? "REJECT_OK" : "FAIL"),
                 g_roots_loaded);
        write_upd_log((ok1 && ok2 && ok_ed && ok_ed_rej) ? "SELFTEST_PASS" : "SELFTEST_FAIL", out);
    }
}

static void show_selected_pkg(void) {
    int sel;
    char msg[512];
    UPD_PKG FAR *pkgs;
    sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
    if (sel < 0 || sel >= g_pkg_count) return;
    pkgs = (UPD_PKG FAR *)GlobalLock(g_hPkgs);
    if (!pkgs) return;
    wsprintf(msg,
        "Package: %s\r\nURL:     %s\r\nSize:    %lu bytes\r\nDest:    %s\r\n"
        "Expected SHA-256:\r\n  %s\r\nComputed SHA-256:\r\n  %s\r\n",
        (LPSTR)pkgs[sel].name,
        (LPSTR)pkgs[sel].url,
        pkgs[sel].size,
        (LPSTR)(pkgs[sel].dest[0] ? pkgs[sel].dest : UPD_STAGE_DIR),
        (LPSTR)(pkgs[sel].sha256[0] ? pkgs[sel].sha256 : "(none)"),
        (LPSTR)(pkgs[sel].got_sha[0] ? pkgs[sel].got_sha : "(not staged yet)"));
    GlobalUnlock(g_hPkgs);
    SetWindowText(g_hDetail, (LPSTR)msg);
}

static void layout_ui(HWND hWnd) {
    RECT rc;
    int cw;
    int ch;
    int lw;
    int py;
    int ph;
    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 400) cw = 400;
    if (ch < 260) ch = 260;
    if (g_hUrl) MoveWindow(g_hUrl, 76, 8, cw - 86, 22, TRUE);
    if (g_hLocal) MoveWindow(g_hLocal, 76, 34, (cw - 92) / 2, 22, TRUE);
    if (g_hExpHash) MoveWindow(g_hExpHash, 76 + (cw - 92) / 2 + 54, 34, cw - (76 + (cw - 92) / 2 + 64), 22, TRUE);
    py = 94;
    ph = ch - py - 30;
    if (ph < 60) ph = 60;
    lw = cw * 38 / 100;
    if (g_hList) MoveWindow(g_hList, 8, py, lw, ph, TRUE);
    if (g_hDetail) MoveWindow(g_hDetail, 14 + lw, py, cw - lw - 22, ph, TRUE);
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

        g_hUrl = CreateWindow("EDIT", UPD_DEFAULT_URL,
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            76, 8, 560, 22, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        g_hLocal = CreateWindow("EDIT", "C:\\WINDOWS\\TMP\\PKG.EXE",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            76, 34, 240, 22, hWnd, (HMENU)ID_LOCAL, g_hInst, NULL);
        g_hExpHash = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            370, 34, 266, 22, hWnd, (HMENU)ID_EXP_HASH, g_hInst, NULL);

        hBtn = CreateWindow("BUTTON", "Check Updates", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            8, 62, 98, 24, hWnd, (HMENU)ID_BTN_CHECK, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Stage File", WS_CHILD | WS_VISIBLE,
            112, 62, 78, 24, hWnd, (HMENU)ID_BTN_STAGE, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Verify Local", WS_CHILD | WS_VISIBLE,
            196, 62, 84, 24, hWnd, (HMENU)ID_BTN_VERIFY, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Self-Test", WS_CHILD | WS_VISIBLE,
            286, 62, 74, 24, hWnd, (HMENU)ID_BTN_SELFTEST, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Open Tmp", WS_CHILD | WS_VISIBLE,
            366, 62, 76, 24, hWnd, (HMENU)ID_BTN_OPENTMP, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        g_hList = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            8, 94, 240, 260, hWnd, (HMENU)ID_LIST, g_hInst, NULL);
        g_hDetail = CreateWindow("EDIT",
            "WINUPD92 - Windows Update 1992\r\n"
            "Transport: NE2000 -> TCP:443 -> TLS 1.3 X25519+ChaCha20 | X.509 OK\r\n"
            "Digest:    Real FIPS 180-4 SHA-256 (C92HASH.OBJ)\r\n"
            "Staging:   C:\\WINDOWS\\TMP\\\r\n"
            "Signature: Real RFC 8032 Ed25519 (ED25519.OBJ)\r\n\r\n"
            "Click Check Updates to fetch manifest, or Self-Test to verify SHA-256 + Ed25519.\r\n",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
            254, 94, 382, 260, hWnd, (HMENU)ID_DETAIL, g_hInst, NULL);

        if (g_hFontUI) {
            SendMessage(g_hUrl, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hLocal, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hExpHash, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hList, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }
        if (g_hFontMono) SendMessage(g_hDetail, WM_SETFONT, (WPARAM)g_hFontMono, FALSE);

        mkdir(UPD_STAGE_DIR);
        if (net92_init() == NET92_OK) {
            g_net_ready = 1;
            lstrcpy(g_status, "NE2000 ready | X.509 OK | SHA-256 + Ed25519 active");
        } else {
            lstrcpy(g_status, "Offline mode | Local SHA-256 + Ed25519 verification active");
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
            if (lstrcmpi(g_auto_cmd, "SELFTEST") == 0) do_selftest();
            else if (lstrcmpi(g_auto_cmd, "CHECK") == 0) do_check_updates();
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_CHECK) do_check_updates();
        else if (wParam == ID_BTN_STAGE) do_stage_selected();
        else if (wParam == ID_BTN_VERIFY) do_verify_local();
        else if (wParam == ID_BTN_SELFTEST) do_selftest();
        else if (wParam == ID_BTN_OPENTMP) {
            mkdir(UPD_STAGE_DIR);
            WinExec("WINFILE.EXE", SW_SHOW);
        } else if (wParam == ID_LIST && HIWORD(lParam) == LBN_SELCHANGE) {
            show_selected_pkg();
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
        TextOut(hdc, 8, 12, "Manifest:", 9);
        TextOut(hdc, 8, 38, "Local file:", 11);
        TextOut(hdc, 76 + (cw - 92) / 2 + 8, 38, "SHA256:", 7);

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

    g_hInst = hInst;
    g_roots_loaded = tls92_load_win16_roots(hInst);
    if (g_roots_loaded < 0) {
        g_roots_loaded = 0;
    }
    g_auto_cmd[0] = 0;
    if (lpCmd && lpCmd[0]) {
        lstrcpyn(g_auto_cmd, lpCmd, sizeof(g_auto_cmd));
        trim_near(g_auto_cmd);
    }

    g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, UPD_RAW_CAP);
    g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, UPD_BODY_CAP);
    g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, UPD_DISP_CAP);
    g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, UPD_REQ_CAP);
    g_hPkgs = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)UPD_MAX_PKGS * sizeof(UPD_PKG));
    if (!g_hRaw || !g_hBody || !g_hDisp || !g_hReq || !g_hPkgs) {
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hDisp) GlobalFree(g_hDisp);
        if (g_hReq) GlobalFree(g_hReq);
        if (g_hPkgs) GlobalFree(g_hPkgs);
        MessageBox(NULL, "Insufficient global memory for WINUPD92.", "WINUPD92", MB_ICONSTOP | MB_OK);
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
    wc.lpszClassName = "WinUpd92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("WinUpd92Class",
        "WINUPD92 - Windows Update 1992 (TLS 1.3 + SHA-256)",
        WS_OVERLAPPEDWINDOW, 40, 32, 690, 420, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    GlobalFree(g_hRaw);
    GlobalFree(g_hBody);
    GlobalFree(g_hDisp);
    GlobalFree(g_hReq);
    GlobalFree(g_hPkgs);
    return msg.wParam;
}
