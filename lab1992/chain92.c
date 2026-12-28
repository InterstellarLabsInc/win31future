#include <windows.h>
#include <string.h>
#include "crypto92.h"
#include "net92.h"
#include "tls92.h"

/*
 * CHAIN92.EXE - Bitcoin SPV 80-byte Block-Header Verifier for Windows 3.1
 *
 * Fetches tip height, tip hash, and raw 80-byte block header hex from
 * https://mempool.space/api/... over NE2000 + net92 + native TLS 1.3.
 * Performs a real double-SHA-256 proof-of-work verification using c92_sha256
 * against the compact nBits target (with zero 64-bit math).
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#define ID_FETCH_TIP   101
#define ID_VERIFY_GEN  102
#define ID_FETCH_HT    103
#define ID_COPY        104
#define ID_EDIT_HT     105
#define ID_OUTPUT      106

#define RAW_CAP        16384UL
#define BODY_CAP       8192UL
#define DISP_CAP       12288UL
#define REQ_CAP        1024UL

#define LOG_PATH       "C:\\LOGS\\CHAIN92.LOG"
#define BTC_HOST       "mempool.space"

static const unsigned char g_dns_pub[4] = { 1, 1, 1, 1 };

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEditHt;
static HWND      g_hOut;
static HFONT     g_hFontUI;
static HFONT     g_hFontFix;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;

static char      g_near[512];
static char      g_status[144];
static char      g_height_str[24];
static char      g_hash_hex[68];
static char      g_calc_hex[68];
static char      g_prev_hex[68];
static char      g_merkle_hex[68];
static char      g_target_hex[68];
static unsigned char g_hdr80[80];
static unsigned char g_dsha[32];
static unsigned char g_target[32];
static int       g_have_hdr = 0;
static int       g_pow_ok = 0;
static int       g_hash_match = 0;
static int       g_busy = 0;
static int       g_net_ready = 0;
static int       g_last_http = 0;
static int       g_auto_mode = 0;
static unsigned long g_hdr_ver = 0;
static unsigned long g_hdr_time = 0;
static unsigned long g_hdr_bits = 0;
static unsigned long g_hdr_nonce = 0;
static int       g_lead_zeros = 0;

/* Real Bitcoin Block #0 Genesis Header (80 bytes, 2009-01-03) */
static const unsigned char g_genesis_hdr[80] = {
    0x01,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x3B,0xA3,0xED,0xFD,0x7A,0x7B,0x12,0xB2,0x7A,0xC7,0x2C,0x3E,
    0x67,0x76,0x8F,0x61,0x7F,0xC8,0x1B,0xC3,0x88,0x8A,0x51,0x32,
    0x3A,0x9F,0xB8,0xAA,0x4B,0x1E,0x5E,0x4A,
    0x29,0xAB,0x5F,0x49,
    0xFF,0xFF,0x00,0x1D,
    0x1D,0xAC,0x2B,0x7C
};

static const char g_gen_hash[] =
    "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f";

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

static void bytes_to_hex_rev(const unsigned char *in, int len, char *out)
{
    static const char hx[] = "0123456789abcdef";
    int i;
    for (i = 0; i < len; i++) {
        unsigned char b;
        b = in[len - 1 - i];
        out[i * 2]     = hx[(b >> 4) & 0x0F];
        out[i * 2 + 1] = hx[b & 0x0F];
    }
    out[len * 2] = 0;
}

static void bytes_to_hex_be(const unsigned char *in, int len, char *out)
{
    static const char hx[] = "0123456789abcdef";
    int i;
    for (i = 0; i < len; i++) {
        unsigned char b;
        b = in[i];
        out[i * 2]     = hx[(b >> 4) & 0x0F];
        out[i * 2 + 1] = hx[b & 0x0F];
    }
    out[len * 2] = 0;
}

static unsigned long read_le32(const unsigned char *p)
{
    return (unsigned long)p[0] |
           ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) |
           ((unsigned long)p[3] << 24);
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
    if (hf == HFILE_ERROR) {
        hf = _lcreat(LOG_PATH, 0);
    } else {
        _llseek(hf, 0L, 2);
    }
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
        if (net92_init() != NET92_OK) {
            set_status("NE2000 hardware init failed at 0x300.");
            return -1;
        }
        g_net_ready = 1;
    }

    if (net92_dns(host, ip) != NET92_OK) {
        if (net92_dns(host, ip) != NET92_OK) {
            set_status("DNS resolution failed for mempool.space.");
            log_line("HTTPS_ERR_DNS");
            return -2;
        }
    }

    if (net92_tcp_connect(&tcp, ip, 443, 8000) != NET92_OK) {
        set_status("TCP:443 connect failed.");
        wsprintf(g_near, "HTTPS_ERR_TCP path=%s", (LPSTR)(path));
        log_line(g_near);
        return -3;
    }

    tls = NULL;
    r = tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host);
    if (r != TLS92_OK || !tls) {
        wsprintf(g_near, "TLS 1.3 failed: %d", r);
        set_status(g_near);
        wsprintf(g_near, "HTTPS_ERR_TLS path=%s err=%d", (LPSTR)(path), r);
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
    far_append(req, &rlen, REQ_CAP, "\r\nUser-Agent: CHAIN92-Win31/1.0\r\nAccept-Encoding: identity\r\nAccept: */*\r\nConnection: close\r\n\r\n");

    sent = 0;
    while (sent < (unsigned int)rlen) {
        chunk = (unsigned int)rlen - sent;
        if (chunk > (unsigned int)sizeof(g_near)) chunk = (unsigned int)sizeof(g_near);
        for (i = 0; i < (unsigned long)chunk; i++) g_near[i] = req[sent + i];
        r = tls92_send(tls, (const unsigned char *)g_near, chunk);
        if (r < 0) {
            GlobalUnlock(g_hReq);
            GlobalUnlock(g_hRaw);
            tls92_close(tls);
            net92_tcp_close(&tcp);
            return -6;
        }
        sent += (unsigned int)r;
    }

    raw_len = 0;
    start = GetTickCount();
    while (raw_len + 1 < RAW_CAP && (unsigned long)(GetTickCount() - start) < 12000UL) {
        r = tls92_recv(tls, (unsigned char *)g_near, sizeof(g_near), 3000);
        if (r > 0) {
            for (i = 0; i < (unsigned long)r && raw_len + 1 < RAW_CAP; i++) {
                raw[raw_len++] = g_near[i];
            }
            raw[raw_len] = 0;
            start = GetTickCount();
        } else if (r == 0 || r == TLS92_ERR_CLOSED) {
            break;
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
        wsprintf(g_near, "HTTPS_ERR_NOHDR path=%s raw=%lu", (LPSTR)(path), raw_len);
        log_line(g_near);
        return -7;
    }

    if (is_chunked(raw, hdr_end)) {
        blen = decode_chunked(raw + hdr_end + skip, raw_len - (hdr_end + skip), body, body_cap);
    } else {
        blen = 0;
        for (i = hdr_end + skip; i < raw_len && blen + 1 < body_cap; i++) {
            body[blen++] = raw[i];
        }
        body[blen] = 0;
    }

    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    if (g_last_http != 200) {
        wsprintf(g_near, "HTTP_ERR path=%s http=%d raw=%lu", (LPSTR)(path), g_last_http, raw_len);
        log_line(g_near);
    }
    *out_len = blen;
    return g_last_http == 200 ? 0 : -8;
}

/* Expand Bitcoin compact nBits target into 32-byte big-endian unsigned integer */
static void expand_nbits(unsigned long bits, unsigned char target[32])
{
    int exp;
    unsigned long mant;
    int pos;
    int i;

    for (i = 0; i < 32; i++) target[i] = 0;
    exp = (int)((bits >> 24) & 0xFFUL);
    mant = bits & 0x007FFFFFUL;
    if (exp <= 0) return;
    if (exp <= 3) {
        mant >>= (8 * (3 - exp));
        target[31] = (unsigned char)(mant & 0xFFUL);
        target[30] = (unsigned char)((mant >> 8) & 0xFFUL);
        target[29] = (unsigned char)((mant >> 16) & 0xFFUL);
    } else if (exp <= 32) {
        pos = 32 - exp;
        target[pos]     = (unsigned char)((mant >> 16) & 0xFFUL);
        target[pos + 1] = (unsigned char)((mant >> 8) & 0xFFUL);
        target[pos + 2] = (unsigned char)(mant & 0xFFUL);
    }
}

/* Verify 80-byte header using real double-SHA-256 (c92_sha256) */
static void verify_header_80(const unsigned char hdr[80], const char *expected_hash)
{
    unsigned char h1[32];
    unsigned char hash_be[32];
    int i;
    int cmp;

    for (i = 0; i < 80; i++) g_hdr80[i] = hdr[i];
    g_hdr_ver   = read_le32(hdr + 0);
    g_hdr_time  = read_le32(hdr + 68);
    g_hdr_bits  = read_le32(hdr + 72);
    g_hdr_nonce = read_le32(hdr + 76);

    bytes_to_hex_rev(hdr + 4, 32, g_prev_hex);
    bytes_to_hex_rev(hdr + 36, 32, g_merkle_hex);

    /* Double-SHA-256 */
    c92_sha256(hdr, 80, h1);
    c92_sha256(h1, 32, g_dsha);

    bytes_to_hex_rev(g_dsha, 32, g_calc_hex);
    for (i = 0; i < 32; i++) hash_be[i] = g_dsha[31 - i];

    expand_nbits(g_hdr_bits, g_target);
    bytes_to_hex_be(g_target, 32, g_target_hex);

    cmp = 0;
    for (i = 0; i < 32; i++) {
        if (hash_be[i] < g_target[i]) { cmp = -1; break; }
        if (hash_be[i] > g_target[i]) { cmp = 1; break; }
    }
    g_pow_ok = (cmp <= 0) ? 1 : 0;

    g_lead_zeros = 0;
    for (i = 0; i < 64 && g_calc_hex[i] == '0'; i++) g_lead_zeros++;

    if (expected_hash && lstrlen(expected_hash) == 64) {
        g_hash_match = 1;
        lstrcpyn(g_hash_hex, expected_hash, sizeof(g_hash_hex));
        for (i = 0; i < 64; i++) {
            if (to_lower_ch(g_calc_hex[i]) != to_lower_ch(expected_hash[i])) {
                g_hash_match = 0;
                break;
            }
        }
    } else {
        g_hash_match = 1;
        lstrcpyn(g_hash_hex, g_calc_hex, sizeof(g_hash_hex));
    }
    g_have_hdr = 1;
}

static void render_report(const char *source_label)
{
    char FAR *disp;
    unsigned long pos;
    char tmp[128];

    disp = (char FAR *)GlobalLock(g_hDisp);
    if (!disp) return;
    pos = 0;
    disp[0] = 0;

    far_append(disp, &pos, DISP_CAP, "CHAIN92 - Bitcoin SPV 80-Byte Block-Header Verifier\r\n");
    far_append(disp, &pos, DISP_CAP, "Source: ");
    far_append(disp, &pos, DISP_CAP, source_label);
    far_append(disp, &pos, DISP_CAP, "\r\n============================================================\r\n");

    wsprintf(tmp, "Block Height : %s\r\n", (LPSTR)(g_height_str));
    far_append(disp, &pos, DISP_CAP, tmp);

    wsprintf(tmp, "Version      : 0x%08lX  Timestamp: %lu  Nonce: %lu\r\n",
             g_hdr_ver, g_hdr_time, g_hdr_nonce);
    far_append(disp, &pos, DISP_CAP, tmp);

    wsprintf(tmp, "Compact Bits : 0x%08lX  Leading Zero Hex Digits: %d\r\n\r\n",
             g_hdr_bits, g_lead_zeros);
    far_append(disp, &pos, DISP_CAP, tmp);

    far_append(disp, &pos, DISP_CAP, "Prev Block   : ");
    far_append(disp, &pos, DISP_CAP, g_prev_hex);
    far_append(disp, &pos, DISP_CAP, "\r\nMerkle Root  : ");
    far_append(disp, &pos, DISP_CAP, g_merkle_hex);
    far_append(disp, &pos, DISP_CAP, "\r\n\r\nExpected Hash: ");
    far_append(disp, &pos, DISP_CAP, g_hash_hex);
    far_append(disp, &pos, DISP_CAP, "\r\nDouble-SHA256: ");
    far_append(disp, &pos, DISP_CAP, g_calc_hex);
    far_append(disp, &pos, DISP_CAP, "\r\nTarget (nBit): ");
    far_append(disp, &pos, DISP_CAP, g_target_hex);
    far_append(disp, &pos, DISP_CAP, "\r\n\r\nSPV Result   : ");
    if (g_pow_ok && g_hash_match) {
        far_append(disp, &pos, DISP_CAP, "PASS - REAL DOUBLE-SHA-256 <= TARGET & HASH MATCHES!\r\n");
    } else if (g_pow_ok) {
        far_append(disp, &pos, DISP_CAP, "WARN - PoW OK, but hash differs from expected!\r\n");
    } else {
        far_append(disp, &pos, DISP_CAP, "FAIL - Computed hash exceeds compact target!\r\n");
    }

    SendMessage(g_hOut, WM_SETTEXT, 0, (LPARAM)(LPSTR)disp);
    GlobalUnlock(g_hDisp);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void trim_far_to_near(const char FAR *src, unsigned long slen, char *dst, int dmax)
{
    unsigned long i;
    int j;
    j = 0;
    for (i = 0; i < slen && j < dmax - 1; i++) {
        char c = src[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        dst[j++] = c;
    }
    dst[j] = 0;
}

static void do_verify_genesis(void)
{
    lstrcpy(g_height_str, "0 (Genesis)");
    verify_header_80(g_genesis_hdr, g_gen_hash);
    render_report("Built-in Bitcoin Block #0 Genesis Header (2009-01-03)");
    set_status(g_pow_ok ? "Genesis PoW VERIFIED via real c92_sha256 double-SHA-256." : "Genesis verify failed!");
}

static void do_fetch_block(int use_custom_height)
{
    char FAR *body;
    unsigned long blen;
    char path[128];
    char hex160[180];
    unsigned char hdr[80];
    int i;
    int hi;
    int lo;

    if (g_busy) return;
    g_busy = 1;

    body = (char FAR *)GlobalLock(g_hBody);
    if (!body) {
        g_busy = 0;
        return;
    }

    if (use_custom_height) {
        GetWindowText(g_hEditHt, g_height_str, sizeof(g_height_str));
    } else {
        set_status("TLS 1.3 GET mempool.space/api/blocks/tip/height ...");
        if (https_get(BTC_HOST, "/api/blocks/tip/height", body, BODY_CAP, &blen) != 0) {
            GlobalUnlock(g_hBody);
            wsprintf(g_near, "CHAIN92_FETCH_TIP_FAIL HTTP=%d", g_last_http);
            log_line(g_near);
            g_busy = 0;
            return;
        }
        trim_far_to_near(body, blen, g_height_str, sizeof(g_height_str));
        SetWindowText(g_hEditHt, g_height_str);
    }

    wsprintf(path, "/api/block-height/%s", (LPSTR)(g_height_str));
    wsprintf(g_near, "TLS 1.3 GET %s ...", (LPSTR)(path));
    set_status(g_near);
    if (https_get(BTC_HOST, path, body, BODY_CAP, &blen) != 0) {
        GlobalUnlock(g_hBody);
        wsprintf(g_near, "CHAIN92_FETCH_HASH_FAIL HT=%s HTTP=%d", (LPSTR)(g_height_str), g_last_http);
        log_line(g_near);
        g_busy = 0;
        return;
    }
    trim_far_to_near(body, blen, g_hash_hex, sizeof(g_hash_hex));
    if (lstrlen(g_hash_hex) != 64) {
        GlobalUnlock(g_hBody);
        set_status("Unexpected block hash length.");
        log_line("CHAIN92_BAD_HASH_LEN");
        g_busy = 0;
        return;
    }

    wsprintf(path, "/api/block/%s/header", (LPSTR)(g_hash_hex));
    wsprintf(g_near, "TLS 1.3 GET block header hex ...");
    set_status(g_near);
    if (https_get(BTC_HOST, path, body, BODY_CAP, &blen) != 0) {
        GlobalUnlock(g_hBody);
        log_line("CHAIN92_FETCH_HDR_FAIL");
        g_busy = 0;
        return;
    }
    trim_far_to_near(body, blen, hex160, sizeof(hex160));
    GlobalUnlock(g_hBody);

    if (lstrlen(hex160) != 160) {
        set_status("Header hex was not 160 chars (80 bytes).");
        log_line("CHAIN92_BAD_HDR_LEN");
        g_busy = 0;
        return;
    }

    for (i = 0; i < 80; i++) {
        hi = hex_val(hex160[i * 2]);
        lo = hex_val(hex160[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            set_status("Invalid hex byte in block header.");
            g_busy = 0;
            return;
        }
        hdr[i] = (unsigned char)((hi << 4) | lo);
    }

    verify_header_80(hdr, g_hash_hex);
    render_report("https://mempool.space (Live TLS 1.3 X25519+ChaCha20)");

    if (g_pow_ok && g_hash_match) {
        wsprintf(g_near, "LIVE SPV PASS! Height #%s (%d leading zeros)", (LPSTR)(g_height_str), g_lead_zeros);
        set_status(g_near);
        wsprintf(g_near, "CHAIN92_LIVE_OK HEIGHT=%s HASH=%s POW=%d MATCH=%d",
                 (LPSTR)(g_height_str), (LPSTR)(g_calc_hex), g_pow_ok, g_hash_match);
        log_line(g_near);
    } else {
        set_status("SPV check completed with mismatch.");
        wsprintf(g_near, "CHAIN92_LIVE_MISMATCH HEIGHT=%s POW=%d MATCH=%d",
                 (LPSTR)(g_height_str), g_pow_ok, g_hash_match);
        log_line(g_near);
    }
    g_busy = 0;
}

static void copy_report_clipboard(void)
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
            set_status("Copied SPV verification report to clipboard.");
            return;
        }
    }
    GlobalFree(hg);
}

static void paint_chrome(HDC hdc, const RECT *rc)
{
    HBRUSH hBg;
    HBRUSH hBar;
    RECT band;
    HFONT hOld;
    int bx;
    int i;

    hBg = CreateSolidBrush(RGB(22, 27, 38));
    FillRect(hdc, rc, hBg);
    DeleteObject(hBg);

    /* Top orange Bitcoin header bar */
    band.left = 0; band.top = 0; band.right = rc->right; band.bottom = 42;
    hBar = CreateSolidBrush(RGB(247, 147, 26));
    FillRect(hdc, &band, hBar);
    DeleteObject(hBar);

    hOld = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(18, 18, 22));
    TextOut(hdc, 12, 6, "CHAIN92  -  Bitcoin SPV 80-Byte Block-Header Verifier", 53);
    TextOut(hdc, 12, 22, "TLS 1.3 (X25519 + ChaCha20-Poly1305)  |  Double-SHA-256 via c92_sha256", 70);

    /* Status badge & PoW visual bar */
    band.left = 10; band.top = 82; band.right = rc->right - 10; band.bottom = 122;
    hBar = CreateSolidBrush(g_have_hdr ? (g_pow_ok && g_hash_match ? RGB(16, 72, 36) : RGB(110, 28, 28)) : RGB(40, 48, 64));
    FillRect(hdc, &band, hBar);
    DeleteObject(hBar);

    SetTextColor(hdc, RGB(255, 255, 255));
    if (g_have_hdr) {
        wsprintf(g_near, "PoW: %s  |  Height: %s  |  Zero hex digits: %d  |  Bits: 0x%08lX",
                 (LPSTR)((g_pow_ok && g_hash_match) ? "VERIFIED" : "INVALID"),
                 (LPSTR)(g_height_str), g_lead_zeros, g_hdr_bits);
        TextOut(hdc, 18, 88, g_near, lstrlen(g_near));

        /* Visual 32-byte hash bar */
        bx = 18;
        for (i = 0; i < 32 && bx + 16 < rc->right - 18; i++) {
            unsigned char v;
            RECT cell;
            HBRUSH hCell;
            v = g_dsha[31 - i];
            cell.left = bx; cell.top = 106; cell.right = bx + 14; cell.bottom = 117;
            if (v == 0) {
                hCell = CreateSolidBrush(RGB(40, 235, 110));
            } else {
                hCell = CreateSolidBrush(RGB(60 + (v / 2), 90 + (v / 3), 180));
            }
            FillRect(hdc, &cell, hCell);
            DeleteObject(hCell);
            bx += 17;
        }
    } else {
        TextOut(hdc, 18, 94, "Click 'Fetch Live Tip' to verify the current Bitcoin block over TLS 1.3.", 72);
    }

    /* Bottom status bar */
    band.left = 0; band.top = rc->bottom - 24; band.right = rc->right; band.bottom = rc->bottom;
    hBar = CreateSolidBrush(RGB(36, 44, 62));
    FillRect(hdc, &band, hBar);
    DeleteObject(hBar);
    SetTextColor(hdc, RGB(230, 235, 245));
    TextOut(hdc, 10, rc->bottom - 20, g_status, lstrlen(g_status));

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
        g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, DISP_CAP);
        g_hReq  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, REQ_CAP);

        CreateWindow("BUTTON", "Fetch Live Tip", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     10, 48, 125, 26, hWnd, (HMENU)ID_FETCH_TIP, g_hInst, NULL);
        g_hEditHt = CreateWindow("EDIT", "0", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                 145, 50, 90, 22, hWnd, (HMENU)ID_EDIT_HT, g_hInst, NULL);
        CreateWindow("BUTTON", "Verify Height", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     242, 48, 110, 26, hWnd, (HMENU)ID_FETCH_HT, g_hInst, NULL);
        CreateWindow("BUTTON", "Verify Genesis", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     360, 48, 115, 26, hWnd, (HMENU)ID_VERIFY_GEN, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy Report", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     483, 48, 100, 26, hWnd, (HMENU)ID_COPY, g_hInst, NULL);

        g_hOut = CreateWindow("EDIT", "",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                              ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                              10, 128, 700, 320, hWnd, (HMENU)ID_OUTPUT, g_hInst, NULL);
        SendMessage(g_hOut, WM_SETFONT, (WPARAM)g_hFontFix, 0L);

        do_verify_genesis();
        if (g_auto_mode) {
            SetTimer(hWnd, 1, 250, NULL);
        }
        return 0;

    case WM_TIMER:
        if (wParam == 1) {
            KillTimer(hWnd, 1);
            do_fetch_block(0);
            if (g_auto_mode) {
                PostMessage(hWnd, WM_CLOSE, 0, 0L);
            }
        }
        return 0;

    case WM_SIZE:
        if (g_hOut) {
            int w;
            int h;
            w = LOWORD(lParam);
            h = HIWORD(lParam);
            if (w < 200) w = 200;
            if (h < 220) h = 220;
            MoveWindow(g_hOut, 10, 128, w - 20, h - 158, TRUE);
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_FETCH_TIP:  do_fetch_block(0); break;
        case ID_FETCH_HT:   do_fetch_block(1); break;
        case ID_VERIFY_GEN: do_verify_genesis(); break;
        case ID_COPY:       copy_report_clipboard(); break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_chrome(hdc, &rc);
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
    if (lpCmd && (lpCmd[0] == 'A' || lpCmd[0] == 'a' || lpCmd[0] == '/')) {
        g_auto_mode = 1;
    }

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
        wc.lpszClassName = "Chain92Wnd";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("Chain92Wnd", "CHAIN92 - Bitcoin SPV Verifier",
                        WS_OVERLAPPEDWINDOW,
                        32, 24, 736, 510,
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
