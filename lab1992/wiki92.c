#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * WIKI92.EXE - Pocket Wikipedia Reader for Windows 3.1
 *
 * Fetches https://en.wikipedia.org/api/rest_v1/page/summary/<Topic>
 * directly over NE2000 + net92 TCP + native TLS 1.3 (X25519+ChaCha20).
 * Supports instant search, quick topic bookmarks, and export to .TXT
 * or authentic Windows 3.1 Cardfile (.CRD MGC format).
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#define ID_TOPIC       201
#define ID_GO          202
#define ID_RANDOM      203
#define ID_EXP_TXT     204
#define ID_EXP_CRD     205
#define ID_COPY        206
#define ID_OUTPUT      207
#define ID_B1          211
#define ID_B2          212
#define ID_B3          213
#define ID_B4          214

#define RAW_CAP        32768UL
#define BODY_CAP       24576UL
#define DISP_CAP       16384UL
#define REQ_CAP        1024UL

#define WIKI_HOST      "en.wikipedia.org"
#define LOG_PATH       "C:\\LOGS\\WIKI92.LOG"

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hTopic;
static HWND      g_hOut;
static HFONT     g_hFontUI;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;

static char      g_near[512];
static char      g_status[144];
static char      g_title[160];
static char      g_desc[200];
static char      g_url[256];
static char      g_topic[160];
static int       g_busy = 0;
static int       g_net_ready = 0;
static int       g_last_http = 0;
static int       g_auto_mode = 0;
static int       g_rand_idx = 0;

static const char *g_presets[6] = {
    "Windows_3.1x",
    "Intel_80486",
    "SHA-2",
    "Transport_Layer_Security",
    "Bitcoin",
    "NE2000"
};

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

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char ch)
{
    if (*pos + 1 < cap) {
        dst[*pos] = ch;
        (*pos)++;
        dst[*pos] = 0;
    }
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

static void append_cp(char FAR *out, unsigned long *opos, unsigned long cap, unsigned long cp)
{
    if (cp == '\n') far_append(out, opos, cap, "\r\n");
    else if (cp == '\r') return;
    else if (cp >= 0x20UL && cp <= 0x7EUL) far_append_ch(out, opos, cap, (char)cp);
    else if (cp >= 0xA1UL && cp <= 0xFFUL) far_append_ch(out, opos, cap, (char)cp);
    else if (cp == 0x2013UL || cp == 0x2014UL) far_append_ch(out, opos, cap, '-');
    else if (cp == 0x2018UL || cp == 0x2019UL) far_append_ch(out, opos, cap, '\'');
    else if (cp == 0x201CUL || cp == 0x201DUL) far_append_ch(out, opos, cap, '"');
    else if (cp == 0x2026UL) far_append(out, opos, cap, "...");
    else far_append_ch(out, opos, cap, '?');
}

static void decode_json_str(const char FAR *j, unsigned long jlen, unsigned long pos,
                            char FAR *out, unsigned long cap)
{
    unsigned long opos;
    unsigned char b0;
    unsigned char b1;
    unsigned char b2;
    unsigned long cp;
    int k;
    int d;
    opos = 0;
    out[0] = 0;
    while (pos < jlen && opos + 4 < cap) {
        b0 = (unsigned char)j[pos];
        if (b0 == '"') break;
        if (b0 == '\\' && pos + 1 < jlen) {
            char esc;
            pos++;
            esc = j[pos++];
            if (esc == 'n') far_append(out, &opos, cap, "\r\n");
            else if (esc == 'r') { }
            else if (esc == 't') far_append_ch(out, &opos, cap, '\t');
            else if (esc == 'u' && pos + 4 <= jlen) {
                cp = 0;
                for (k = 0; k < 4; k++) {
                    d = hex_val(j[pos++]);
                    if (d < 0) d = 0;
                    cp = (cp << 4) | (unsigned long)d;
                }
                append_cp(out, &opos, cap, cp);
            } else {
                far_append_ch(out, &opos, cap, esc);
            }
        } else if (b0 < 0x80) {
            pos++;
            append_cp(out, &opos, cap, (unsigned long)b0);
        } else if ((b0 & 0xE0) == 0xC0 && pos + 1 < jlen) {
            b1 = (unsigned char)j[pos + 1];
            cp = ((unsigned long)(b0 & 0x1F) << 6) | (unsigned long)(b1 & 0x3F);
            pos += 2;
            append_cp(out, &opos, cap, cp);
        } else if ((b0 & 0xF0) == 0xE0 && pos + 2 < jlen) {
            b1 = (unsigned char)j[pos + 1];
            b2 = (unsigned char)j[pos + 2];
            cp = ((unsigned long)(b0 & 0x0F) << 12) |
                 ((unsigned long)(b1 & 0x3F) << 6) |
                 (unsigned long)(b2 & 0x3F);
            pos += 3;
            append_cp(out, &opos, cap, cp);
        } else {
            pos++;
            far_append_ch(out, &opos, cap, '?');
        }
    }
    out[opos] = 0;
}

static int json_get_top_str(const char FAR *j, unsigned long jlen, const char *key,
                            char FAR *out, unsigned long cap)
{
    unsigned long p;
    unsigned long ks;
    unsigned long kl;
    unsigned int tlen;
    int depth;
    char c;

    tlen = (unsigned int)lstrlen(key);
    depth = 0;
    p = 0;
    out[0] = 0;
    while (p < jlen) {
        c = j[p];
        if (c == '{' || c == '[') { depth++; p++; }
        else if (c == '}' || c == ']') { if (depth > 0) depth--; p++; }
        else if (c == '"') {
            p++;
            ks = p;
            while (p < jlen) {
                if (j[p] == '\\' && p + 1 < jlen) p += 2;
                else if (j[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < jlen) p++;
            while (p < jlen && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
            if (depth == 1 && p < jlen && j[p] == ':') {
                p++;
                while (p < jlen && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) p++;
                if (kl == (unsigned long)tlen && far_ieq_n(j + ks, key, tlen) &&
                    p < jlen && j[p] == '"') {
                    decode_json_str(j, jlen, p + 1, out, cap);
                    return 1;
                }
            }
        } else {
            p++;
        }
    }
    return 0;
}

static void url_encode_topic(const char *in, char *out, int omax)
{
    static const char hx[] = "0123456789ABCDEF";
    int i;
    int j;
    unsigned char c;
    j = 0;
    for (i = 0; in[i] && j + 4 < omax; i++) {
        c = (unsigned char)in[i];
        if (c == ' ') {
            out[j++] = '_';
        } else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                   (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '(' || c == ')') {
            out[j++] = (char)c;
        } else {
            out[j++] = '%';
            out[j++] = hx[(c >> 4) & 0x0F];
            out[j++] = hx[c & 0x0F];
        }
    }
    out[j] = 0;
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
        if (net92_init() != NET92_OK) {
            set_status("NE2000 init failed at 0x300.");
            return -1;
        }
        g_net_ready = 1;
    }

    if (net92_dns(host, ip) != NET92_OK) {
        set_status("DNS failed for en.wikipedia.org.");
        log_line("WIKI_ERR_DNS");
        return -2;
    }
    if (net92_tcp_connect(&tcp, ip, 443, 8000) != NET92_OK) {
        set_status("TCP:443 connect failed.");
        log_line("WIKI_ERR_TCP");
        return -3;
    }
    tls = NULL;
    r = tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host);
    if (r != TLS92_OK || !tls) {
        wsprintf(g_near, "TLS 1.3 failed: %d", r);
        set_status(g_near);
        log_line(g_near);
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
    far_append(req, &rlen, REQ_CAP,
        "\r\nUser-Agent: WIKI92-Win31/1.0 (https://example.invalid)\r\n"
        "Accept-Encoding: identity\r\n"
        "Accept: application/json\r\nConnection: close\r\n\r\n");

    sent = 0;
    while (sent < (unsigned int)rlen) {
        chunk = (unsigned int)rlen - sent;
        if (chunk > (unsigned int)sizeof(g_near)) chunk = (unsigned int)sizeof(g_near);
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
    wsprintf(g_near, "WIKI_RAW http=%d raw=%lu blen=%lu", g_last_http, raw_len, blen);
    log_line(g_near);
    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    *out_len = blen;
    return g_last_http == 200 ? 0 : -7;
}

static void fetch_topic(const char *topic)
{
    char enc[220];
    char path[280];
    char FAR *body;
    char FAR *disp;
    char FAR *tmp;
    unsigned long blen;
    unsigned long pos;
    unsigned long i;
    int r;

    if (g_busy) return;
    g_busy = 1;
    lstrcpyn(g_topic, topic, sizeof(g_topic));
    SetWindowText(g_hTopic, g_topic);
    url_encode_topic(topic, enc, sizeof(enc));
    wsprintf(path, "/api/rest_v1/page/summary/%s", (LPSTR)(enc));
    wsprintf(g_near, "TLS 1.3 GET %s ...", (LPSTR)(path));
    set_status(g_near);

    body = (char FAR *)GlobalLock(g_hBody);
    disp = (char FAR *)GlobalLock(g_hDisp);
    if (!body || !disp) {
        if (body) GlobalUnlock(g_hBody);
        if (disp) GlobalUnlock(g_hDisp);
        g_busy = 0;
        return;
    }

    r = https_get(WIKI_HOST, path, body, BODY_CAP, &blen);
    if (r != 0) {
        wsprintf(g_near, "HTTP %d fetching '%s' (err %d)", g_last_http, (LPSTR)(topic), r);
        set_status(g_near);
        pos = 0;
        disp[0] = 0;
        far_append(disp, &pos, DISP_CAP, "WIKI92 could not load article: ");
        far_append(disp, &pos, DISP_CAP, topic);
        far_append(disp, &pos, DISP_CAP, "\r\n");
        far_append(disp, &pos, DISP_CAP, g_near);
        SendMessage(g_hOut, WM_SETTEXT, 0, (LPARAM)(LPSTR)disp);
        log_line(g_near);
        GlobalUnlock(g_hBody);
        GlobalUnlock(g_hDisp);
        g_busy = 0;
        return;
    }

    tmp = (char FAR *)GlobalLock(g_hReq);
    if (tmp) {
        json_get_top_str(body, blen, "title", tmp, 150);
        for (i = 0; i < 150 && tmp[i]; i++) g_title[i] = tmp[i];
        g_title[i] = 0;

        json_get_top_str(body, blen, "description", tmp, 190);
        for (i = 0; i < 190 && tmp[i]; i++) g_desc[i] = tmp[i];
        g_desc[i] = 0;

        json_get_top_str(body, blen, "extract", tmp, 900);

        pos = 0;
        disp[0] = 0;
        far_append(disp, &pos, DISP_CAP, g_title[0] ? g_title : topic);
        far_append(disp, &pos, DISP_CAP, "\r\n");
        if (g_desc[0]) {
            far_append(disp, &pos, DISP_CAP, g_desc);
            far_append(disp, &pos, DISP_CAP, "\r\n");
        }
        far_append(disp, &pos, DISP_CAP, "------------------------------------------------------------\r\n");
        for (i = 0; tmp[i] && pos + 1 < DISP_CAP; i++) disp[pos++] = tmp[i];
        disp[pos] = 0;
        far_append(disp, &pos, DISP_CAP, "\r\n\r\nSource: https://en.wikipedia.org/wiki/");
        far_append(disp, &pos, DISP_CAP, enc);
        wsprintf(g_url, "https://en.wikipedia.org/wiki/%s", (LPSTR)(enc));
        GlobalUnlock(g_hReq);
    }

    SendMessage(g_hOut, WM_SETTEXT, 0, (LPARAM)(LPSTR)disp);
    GlobalUnlock(g_hBody);
    GlobalUnlock(g_hDisp);

    wsprintf(g_near, "Loaded '%s' (%lu bytes JSON over TLS 1.3)", (LPSTR)(g_title[0] ? g_title : topic), blen);
    set_status(g_near);
    wsprintf(g_near, "WIKI92_LIVE_OK HTTP=%d TITLE=%s BYTES=%lu", g_last_http, (LPSTR)(g_title), blen);
    log_line(g_near);
    g_busy = 0;
}

static void export_txt(void)
{
    HFILE hf;
    char FAR *disp;
    unsigned long len;
    unsigned long off;
    unsigned int chunk;
    unsigned long i;

    disp = (char FAR *)GlobalLock(g_hDisp);
    if (!disp) return;
    len = (unsigned long)SendMessage(g_hOut, WM_GETTEXTLENGTH, 0, 0L);
    if (len >= DISP_CAP) len = DISP_CAP - 1;
    SendMessage(g_hOut, WM_GETTEXT, (WPARAM)(len + 1), (LPARAM)(LPSTR)disp);

    hf = _lcreat("C:\\TMP\\WIKI92.TXT", 0);
    if (hf == HFILE_ERROR) {
        GlobalUnlock(g_hDisp);
        set_status("Could not create C:\\TMP\\WIKI92.TXT");
        return;
    }
    off = 0;
    while (off < len) {
        chunk = (unsigned int)(len - off);
        if (chunk > sizeof(g_near)) chunk = sizeof(g_near);
        for (i = 0; i < chunk; i++) g_near[i] = disp[off + i];
        _lwrite(hf, g_near, chunk);
        off += chunk;
    }
    _lclose(hf);
    GlobalUnlock(g_hDisp);
    set_status("Exported C:\\TMP\\WIKI92.TXT");
}

/* Write an authentic Windows 3.1 Cardfile MGC (.CRD) file */
static void export_crd(void)
{
    HFILE hf;
    unsigned char hdr[5];
    unsigned char idx[52];
    unsigned char cardhdr[4];
    char FAR *disp;
    unsigned long len;
    unsigned long off;
    unsigned int chunk;
    unsigned long i;
    int tlen;

    disp = (char FAR *)GlobalLock(g_hDisp);
    if (!disp) return;
    len = (unsigned long)SendMessage(g_hOut, WM_GETTEXTLENGTH, 0, 0L);
    if (len > 4000UL) len = 4000UL;
    SendMessage(g_hOut, WM_GETTEXT, (WPARAM)(len + 1), (LPARAM)(LPSTR)disp);

    hf = _lcreat("C:\\TMP\\WIKI92.CRD", 0);
    if (hf == HFILE_ERROR) {
        GlobalUnlock(g_hDisp);
        set_status("Could not create C:\\TMP\\WIKI92.CRD");
        return;
    }

    hdr[0] = 'M'; hdr[1] = 'G'; hdr[2] = 'C';
    hdr[3] = 1;   hdr[4] = 0;
    _lwrite(hf, (LPCSTR)hdr, 5);

    for (i = 0; i < 52; i++) idx[i] = 0;
    idx[6] = 57; /* offset 5 + 52 = 57 */
    tlen = lstrlen(g_title[0] ? g_title : g_topic);
    if (tlen > 39) tlen = 39;
    for (i = 0; i < (unsigned long)tlen; i++) {
        idx[11 + i] = (unsigned char)(g_title[0] ? g_title[i] : g_topic[i]);
    }
    _lwrite(hf, (LPCSTR)idx, 52);

    cardhdr[0] = 0; cardhdr[1] = 0;
    cardhdr[2] = (unsigned char)(len & 0xFF);
    cardhdr[3] = (unsigned char)((len >> 8) & 0xFF);
    _lwrite(hf, (LPCSTR)cardhdr, 4);

    off = 0;
    while (off < len) {
        chunk = (unsigned int)(len - off);
        if (chunk > sizeof(g_near)) chunk = sizeof(g_near);
        for (i = 0; i < chunk; i++) g_near[i] = disp[off + i];
        _lwrite(hf, g_near, chunk);
        off += chunk;
    }
    _lclose(hf);
    GlobalUnlock(g_hDisp);
    set_status("Exported Win 3.1 Cardfile C:\\TMP\\WIKI92.CRD");
}

static void copy_clip(void)
{
    int len;
    HGLOBAL hg;
    LPSTR p;
    len = (int)SendMessage(g_hOut, WM_GETTEXTLENGTH, 0, 0L);
    if (len <= 0) return;
    hg = GlobalAlloc(GMEM_MOVEABLE, (DWORD)(len + 1));
    if (!hg) return;
    p = (LPSTR)GlobalLock(hg);
    if (p) {
        SendMessage(g_hOut, WM_GETTEXT, (WPARAM)(len + 1), (LPARAM)p);
        GlobalUnlock(hg);
        if (OpenClipboard(g_hWnd)) {
            EmptyClipboard();
            SetClipboardData(CF_TEXT, hg);
            CloseClipboard();
            set_status("Article copied to clipboard.");
            return;
        }
    }
    GlobalFree(hg);
}

static void paint_ui(HDC hdc, const RECT *rc)
{
    HBRUSH hBr;
    RECT bar;
    HFONT hOld;

    hBr = CreateSolidBrush(RGB(238, 240, 244));
    FillRect(hdc, rc, hBr);
    DeleteObject(hBr);

    bar.left = 0; bar.top = 0; bar.right = rc->right; bar.bottom = 40;
    hBr = CreateSolidBrush(RGB(34, 52, 88));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);

    hOld = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 12, 11, "WIKI92  -  Pocket Wikipedia Reader  (en.wikipedia.org REST v1 over TLS 1.3)", 75);

    bar.left = 0; bar.top = rc->bottom - 24; bar.right = rc->right; bar.bottom = rc->bottom;
    hBr = CreateSolidBrush(RGB(210, 214, 222));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(20, 20, 28));
    TextOut(hdc, 10, rc->bottom - 19, g_status, lstrlen(g_status));
    SelectObject(hdc, hOld);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    char buf[160];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(SYSTEM_FONT);
        g_hRaw  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, RAW_CAP);
        g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, BODY_CAP);
        g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, DISP_CAP);
        g_hReq  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, REQ_CAP);

        g_hTopic = CreateWindow("EDIT", "Windows_3.1x",
                                WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                10, 48, 250, 24, hWnd, (HMENU)ID_TOPIC, g_hInst, NULL);
        CreateWindow("BUTTON", "Search", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     268, 47, 72, 26, hWnd, (HMENU)ID_GO, g_hInst, NULL);
        CreateWindow("BUTTON", "Next Topic", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     346, 47, 88, 26, hWnd, (HMENU)ID_RANDOM, g_hInst, NULL);
        CreateWindow("BUTTON", "Save .TXT", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     440, 47, 82, 26, hWnd, (HMENU)ID_EXP_TXT, g_hInst, NULL);
        CreateWindow("BUTTON", "Save .CRD", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     528, 47, 82, 26, hWnd, (HMENU)ID_EXP_CRD, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     616, 47, 64, 26, hWnd, (HMENU)ID_COPY, g_hInst, NULL);

        CreateWindow("BUTTON", "Windows 3.1x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     10, 80, 108, 22, hWnd, (HMENU)ID_B1, g_hInst, NULL);
        CreateWindow("BUTTON", "Intel 80486", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     124, 80, 100, 22, hWnd, (HMENU)ID_B2, g_hInst, NULL);
        CreateWindow("BUTTON", "TLS 1.3", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     230, 80, 80, 22, hWnd, (HMENU)ID_B3, g_hInst, NULL);
        CreateWindow("BUTTON", "Bitcoin", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     316, 80, 80, 22, hWnd, (HMENU)ID_B4, g_hInst, NULL);

        g_hOut = CreateWindow("EDIT",
                              "WIKI92 - Pocket Wikipedia Reader for Windows 3.1\r\n"
                              "Enter any Wikipedia topic above and click Search.\r\n"
                              "Exports to plain .TXT or native Win 3.1 Cardfile .CRD.",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                              ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                              10, 110, 690, 340, hWnd, (HMENU)ID_OUTPUT, g_hInst, NULL);
        set_status("Ready. Click Search or a bookmark to fetch via TLS 1.3.");
        if (g_auto_mode) SetTimer(hWnd, 1, 250, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == 1) {
            KillTimer(hWnd, 1);
            fetch_topic("Windows_3.1x");
            if (g_auto_mode) PostMessage(hWnd, WM_CLOSE, 0, 0L);
        }
        return 0;

    case WM_SIZE:
        if (g_hOut) {
            int w;
            int h;
            w = LOWORD(lParam);
            h = HIWORD(lParam);
            if (w < 200) w = 200;
            if (h < 200) h = 200;
            MoveWindow(g_hOut, 10, 110, w - 20, h - 140, TRUE);
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_GO:
            GetWindowText(g_hTopic, buf, sizeof(buf));
            if (buf[0]) fetch_topic(buf);
            break;
        case ID_RANDOM:
            g_rand_idx = (g_rand_idx + 1) % 6;
            fetch_topic(g_presets[g_rand_idx]);
            break;
        case ID_B1: fetch_topic("Windows_3.1x"); break;
        case ID_B2: fetch_topic("Intel_80486"); break;
        case ID_B3: fetch_topic("Transport_Layer_Security"); break;
        case ID_B4: fetch_topic("Bitcoin"); break;
        case ID_EXP_TXT: export_txt(); break;
        case ID_EXP_CRD: export_crd(); break;
        case ID_COPY: copy_clip(); break;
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
        if (g_hDisp) GlobalFree(g_hDisp);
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
        wc.lpszClassName = "Wiki92Wnd";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("Wiki92Wnd", "WIKI92 - Pocket Wikipedia Reader",
                        WS_OVERLAPPEDWINDOW,
                        40, 28, 720, 495,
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
