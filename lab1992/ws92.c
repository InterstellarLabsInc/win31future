/*
 * ws92.c - Compact RFC 6455 WebSocket client (pure ANSI C89 / MSC 6.0).
 *
 * Implements:
 *   - Compact SHA-1 (RFC 3174) for Sec-WebSocket-Accept verification
 *   - Base64 encoding for Sec-WebSocket-Key / Accept
 *   - ws:// and wss:// URL parsing
 *   - HTTP/1.1 Upgrade handshake with case-insensitive header parsing
 *     and strict Sec-WebSocket-Accept validation
 *   - Masked client frames (text, binary, ping, pong, close) streamed in
 *     small chunks (zero large static buffers)
 *   - Server frame decoding with auto-PONG on PING and close handshake
 *
 * Zero // comments, zero C99 mid-block decls, zero 64-bit ints.
 */

#include <string.h>
#include "ws92.h"

#if defined(_MSC_VER) && defined(M_I86)
typedef unsigned long ws_u32;
#else
typedef unsigned int  ws_u32;
#endif

static const char WS92_GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
static const char WS92_B64[]  = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static ws_u32 g_ws_rng_state = 0x19920406UL;

static void ws_set_err(WS92_CONN *ws, const char *msg)
{
    unsigned int i;
    if (!ws) return;
    i = 0;
    while (msg && msg[i] && i < sizeof(ws->err) - 1) {
        ws->err[i] = msg[i];
        i++;
    }
    ws->err[i] = '\0';
}

const char *ws92_last_err(const WS92_CONN *ws)
{
    if (!ws || ws->err[0] == '\0') return "OK";
    return ws->err;
}

static char ws_lower(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static int ws_ieq_n(const char *a, const char *b, unsigned int n)
{
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (ws_lower(a[i]) != ws_lower(b[i])) return 0;
        if (a[i] == '\0') return 1;
    }
    return 1;
}

static int ws_icontains(const char *hay, unsigned int hay_len, const char *needle)
{
    unsigned int nlen;
    unsigned int i;
    nlen = (unsigned int)strlen(needle);
    if (nlen == 0) return 1;
    if (hay_len < nlen) return 0;
    for (i = 0; i + nlen <= hay_len; i++) {
        if (ws_ieq_n(hay + i, needle, nlen)) return 1;
    }
    return 0;
}

static void ws_default_rng(unsigned char *out, unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++) {
        g_ws_rng_state = g_ws_rng_state * 1103515245UL + 12345UL;
        out[i] = (unsigned char)((g_ws_rng_state >> 16) & 0xFF);
    }
}

/* ---------------- Compact SHA-1 (RFC 3174) ---------------- */

static ws_u32 sha1_rotl(ws_u32 x, unsigned int n)
{
    return (ws_u32)((x << n) | (x >> (32U - n)));
}

static void sha1_block(ws_u32 h[5], const unsigned char blk[64])
{
    ws_u32 w[80];
    ws_u32 a, b, c, d, e, f, k, tmp;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((ws_u32)blk[i * 4] << 24) |
               ((ws_u32)blk[i * 4 + 1] << 16) |
               ((ws_u32)blk[i * 4 + 2] << 8) |
               ((ws_u32)blk[i * 4 + 3]);
    }
    for (i = 16; i < 80; i++) {
        w[i] = sha1_rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    a = h[0];
    b = h[1];
    c = h[2];
    d = h[3];
    e = h[4];

    for (i = 0; i < 80; i++) {
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999UL;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1UL;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCUL;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6UL;
        }
        tmp = (ws_u32)(sha1_rotl(a, 5) + f + e + k + w[i]);
        e = d;
        d = c;
        c = sha1_rotl(b, 30);
        b = a;
        a = tmp;
    }

    h[0] = (ws_u32)(h[0] + a);
    h[1] = (ws_u32)(h[1] + b);
    h[2] = (ws_u32)(h[2] + c);
    h[3] = (ws_u32)(h[3] + d);
    h[4] = (ws_u32)(h[4] + e);
}

void ws92_sha1(const unsigned char *data, unsigned int len, unsigned char out[20])
{
    ws_u32 h[5];
    unsigned char blk[64];
    unsigned int pos;
    unsigned int rem;
    ws_u32 bit_lo;
    ws_u32 bit_hi;
    int i;

    h[0] = 0x67452301UL;
    h[1] = 0xEFCDAB89UL;
    h[2] = 0x98BADCFEUL;
    h[3] = 0x10325476UL;
    h[4] = 0xC3D2E1F0UL;

    pos = 0;
    while (pos + 64U <= len) {
        sha1_block(h, data + pos);
        pos += 64U;
    }

    rem = len - pos;
    for (i = 0; i < 64; i++) {
        blk[i] = 0;
    }
    if (rem > 0) {
        memcpy(blk, data + pos, rem);
    }
    blk[rem] = 0x80;

    if (rem >= 56U) {
        sha1_block(h, blk);
        for (i = 0; i < 64; i++) {
            blk[i] = 0;
        }
    }

    bit_lo = (ws_u32)len << 3;
    bit_hi = (ws_u32)len >> 29;
    blk[56] = (unsigned char)((bit_hi >> 24) & 0xFF);
    blk[57] = (unsigned char)((bit_hi >> 16) & 0xFF);
    blk[58] = (unsigned char)((bit_hi >> 8) & 0xFF);
    blk[59] = (unsigned char)(bit_hi & 0xFF);
    blk[60] = (unsigned char)((bit_lo >> 24) & 0xFF);
    blk[61] = (unsigned char)((bit_lo >> 16) & 0xFF);
    blk[62] = (unsigned char)((bit_lo >> 8) & 0xFF);
    blk[63] = (unsigned char)(bit_lo & 0xFF);
    sha1_block(h, blk);

    for (i = 0; i < 5; i++) {
        out[i * 4]     = (unsigned char)((h[i] >> 24) & 0xFF);
        out[i * 4 + 1] = (unsigned char)((h[i] >> 16) & 0xFF);
        out[i * 4 + 2] = (unsigned char)((h[i] >> 8) & 0xFF);
        out[i * 4 + 3] = (unsigned char)(h[i] & 0xFF);
    }
}

/* ---------------- Base64 encoder ---------------- */

int ws92_base64_encode(const unsigned char *in, unsigned int len, char *out, unsigned int out_cap)
{
    unsigned int i;
    unsigned int o;
    ws_u32 v;

    if (!out || out_cap == 0) return WS92_ERR_PARAM;
    o = 0;
    i = 0;
    while (i < len) {
        if (o + 5U > out_cap) return WS92_ERR_TOOBIG;
        v = ((ws_u32)in[i]) << 16;
        if (i + 1U < len) v |= ((ws_u32)in[i + 1U]) << 8;
        if (i + 2U < len) v |= (ws_u32)in[i + 2U];

        out[o++] = WS92_B64[(v >> 18) & 0x3F];
        out[o++] = WS92_B64[(v >> 12) & 0x3F];
        out[o++] = (i + 1U < len) ? WS92_B64[(v >> 6) & 0x3F] : '=';
        out[o++] = (i + 2U < len) ? WS92_B64[v & 0x3F] : '=';
        i += 3U;
    }
    out[o] = '\0';
    return (int)o;
}

int ws92_compute_accept(const char *ws_key, char out_accept[32])
{
    unsigned char combo[128];
    unsigned char digest[20];
    unsigned int klen;
    unsigned int glen;

    if (!ws_key || !out_accept) return WS92_ERR_PARAM;
    klen = (unsigned int)strlen(ws_key);
    glen = (unsigned int)strlen(WS92_GUID);
    if (klen == 0 || klen + glen > sizeof(combo)) return WS92_ERR_PARAM;

    memcpy(combo, ws_key, klen);
    memcpy(combo + klen, WS92_GUID, glen);
    ws92_sha1(combo, klen + glen, digest);
    return ws92_base64_encode(digest, 20, out_accept, 32);
}

/* ---------------- URL parser ---------------- */

int ws92_parse_url(const char *url,
                   int *out_tls,
                   char *out_host, unsigned int host_cap,
                   unsigned int *out_port,
                   char *out_path, unsigned int path_cap)
{
    const char *p;
    int is_tls;
    unsigned int port;
    unsigned int i;
    ws_u32 pval;

    if (!url || !out_tls || !out_host || !out_port || !out_path) {
        return WS92_ERR_PARAM;
    }
    if (host_cap < 2 || path_cap < 2) return WS92_ERR_PARAM;

    if (ws_ieq_n(url, "wss://", 6)) {
        is_tls = 1;
        port = 443U;
        p = url + 6;
    } else if (ws_ieq_n(url, "ws://", 5)) {
        is_tls = 0;
        port = 80U;
        p = url + 5;
    } else {
        return WS92_ERR_PARAM;
    }

    i = 0;
    while (*p && *p != '/' && *p != ':' && *p != '?') {
        if (i + 1U >= host_cap) return WS92_ERR_TOOBIG;
        out_host[i++] = *p++;
    }
    out_host[i] = '\0';
    if (i == 0) return WS92_ERR_PARAM;

    if (*p == ':') {
        p++;
        pval = 0UL;
        if (*p < '0' || *p > '9') return WS92_ERR_PARAM;
        while (*p >= '0' && *p <= '9') {
            pval = pval * 10UL + (ws_u32)(*p - '0');
            if (pval > 65535UL) return WS92_ERR_PARAM;
            p++;
        }
        if (pval == 0UL) return WS92_ERR_PARAM;
        port = (unsigned int)pval;
    }

    i = 0;
    if (*p == '\0') {
        out_path[i++] = '/';
    } else {
        if (*p != '/') {
            out_path[i++] = '/';
        }
        while (*p && i + 1U < path_cap) {
            out_path[i++] = *p++;
        }
    }
    out_path[i] = '\0';

    *out_tls = is_tls;
    *out_port = port;
    return WS92_OK;
}

/* ---------------- Buffered IO helpers ---------------- */

static int ws_send_all(WS92_CONN *ws, const unsigned char *buf, unsigned int len)
{
    unsigned int sent;
    int r;

    sent = 0;
    while (sent < len) {
        r = ws->send_fn(ws->io, buf + sent, len - sent);
        if (r < 0) {
            ws_set_err(ws, "send error");
            return WS92_ERR_IO;
        }
        if (r == 0) {
            ws_set_err(ws, "send closed");
            return WS92_ERR_CLOSED;
        }
        sent += (unsigned int)r;
    }
    return WS92_OK;
}

static int ws_recv_some(WS92_CONN *ws, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    unsigned int avail;
    unsigned int n;
    int r;

    if (ws->stash_off < ws->stash_len) {
        avail = ws->stash_len - ws->stash_off;
        n = (avail < max_len) ? avail : max_len;
        memcpy(buf, ws->stash + ws->stash_off, n);
        ws->stash_off += n;
        if (ws->stash_off == ws->stash_len) {
            ws->stash_off = 0;
            ws->stash_len = 0;
        }
        return (int)n;
    }

    r = ws->recv_fn(ws->io, buf, max_len, timeout_ms);
    return r;
}

static int ws_recv_exact(WS92_CONN *ws, unsigned char *buf, unsigned int len, unsigned int timeout_ms)
{
    unsigned int got;
    int r;

    got = 0;
    while (got < len) {
        r = ws_recv_some(ws, buf + got, len - got, timeout_ms);
        if (r < 0) {
            ws_set_err(ws, (got == 0) ? "timeout" : "recv error");
            return WS92_ERR_IO;
        }
        if (r == 0) {
            ws_set_err(ws, "peer closed");
            ws->open = 0;
            return WS92_ERR_CLOSED;
        }
        got += (unsigned int)r;
    }
    return WS92_OK;
}

static void ws_append_str(char *dst, unsigned int *pos, unsigned int cap, const char *s)
{
    while (*s && *pos + 1U < cap) {
        dst[*pos] = *s++;
        (*pos)++;
    }
    dst[*pos] = '\0';
}

static void ws_append_u16(char *dst, unsigned int *pos, unsigned int cap, unsigned int v)
{
    char tmp[8];
    int n;
    n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0 && n < 7) {
            tmp[n++] = (char)('0' + (v % 10U));
            v /= 10U;
        }
    }
    while (n > 0 && *pos + 1U < cap) {
        dst[*pos] = tmp[--n];
        (*pos)++;
    }
    dst[*pos] = '\0';
}

/* ---------------- Public lifecycle ---------------- */

int ws92_init(WS92_CONN *ws,
              WS92_SEND_FN send_fn,
              WS92_RECV_FN recv_fn,
              WS92_RNG_FN rng_fn,
              void *io)
{
    if (!ws || !send_fn || !recv_fn) return WS92_ERR_PARAM;
    memset(ws, 0, sizeof(*ws));
    ws->send_fn = send_fn;
    ws->recv_fn = recv_fn;
    ws->rng_fn  = rng_fn ? rng_fn : ws_default_rng;
    ws->io      = io;
    ws->open    = 0;
    ws_set_err(ws, "OK");
    return WS92_OK;
}

static int parse_http_headers(WS92_CONN *ws, const char *hdr, unsigned int hdr_len, const char *expected_accept)
{
    unsigned int line_start;
    unsigned int line_end;
    unsigned int i;
    unsigned int colon;
    unsigned int vstart;
    unsigned int vlen;
    int got_101;
    int got_upgrade;
    int got_conn;
    int got_accept;
    char accept_val[48];
    unsigned int alen;

    got_101 = 0;
    got_upgrade = 0;
    got_conn = 0;
    got_accept = 0;
    accept_val[0] = '\0';

    /* Status line */
    line_start = 0;
    line_end = 0;
    while (line_end < hdr_len && hdr[line_end] != '\r' && hdr[line_end] != '\n') {
        line_end++;
    }
    if (line_end < 12) {
        ws_set_err(ws, "bad HTTP status line");
        return WS92_ERR_PROTO;
    }
    for (i = 0; i + 4 <= line_end; i++) {
        if (hdr[i] == ' ' && hdr[i + 1] == '1' && hdr[i + 2] == '0' && hdr[i + 3] == '1') {
            got_101 = 1;
            break;
        }
    }
    if (!got_101) {
        ws_set_err(ws, "server did not return 101");
        return WS92_ERR_PROTO;
    }

    line_start = line_end;
    while (line_start < hdr_len && (hdr[line_start] == '\r' || hdr[line_start] == '\n')) {
        line_start++;
    }

    /* Header lines */
    while (line_start < hdr_len) {
        line_end = line_start;
        while (line_end < hdr_len && hdr[line_end] != '\r' && hdr[line_end] != '\n') {
            line_end++;
        }
        if (line_end == line_start) break;

        colon = line_start;
        while (colon < line_end && hdr[colon] != ':') colon++;
        if (colon < line_end) {
            vstart = colon + 1;
            while (vstart < line_end && (hdr[vstart] == ' ' || hdr[vstart] == '\t')) {
                vstart++;
            }
            vlen = line_end - vstart;
            while (vlen > 0 && (hdr[vstart + vlen - 1] == ' ' || hdr[vstart + vlen - 1] == '\t')) {
                vlen--;
            }

            if ((colon - line_start) == 7U && ws_ieq_n(hdr + line_start, "Upgrade", 7)) {
                if (ws_icontains(hdr + vstart, vlen, "websocket")) {
                    got_upgrade = 1;
                }
            } else if ((colon - line_start) == 10U && ws_ieq_n(hdr + line_start, "Connection", 10)) {
                if (ws_icontains(hdr + vstart, vlen, "upgrade")) {
                    got_conn = 1;
                }
            } else if ((colon - line_start) == 20U && ws_ieq_n(hdr + line_start, "Sec-WebSocket-Accept", 20)) {
                alen = (vlen < sizeof(accept_val) - 1) ? vlen : (unsigned int)(sizeof(accept_val) - 1);
                memcpy(accept_val, hdr + vstart, alen);
                accept_val[alen] = '\0';
                got_accept = 1;
            }
        }

        line_start = line_end;
        while (line_start < hdr_len && (hdr[line_start] == '\r' || hdr[line_start] == '\n')) {
            line_start++;
        }
    }

    if (!got_upgrade || !got_conn) {
        ws_set_err(ws, "missing Upgrade/Connection header");
        return WS92_ERR_PROTO;
    }
    if (!got_accept || strcmp(accept_val, expected_accept) != 0) {
        ws_set_err(ws, "bad Sec-WebSocket-Accept");
        return WS92_ERR_AUTH;
    }
    return WS92_OK;
}

int ws92_handshake(WS92_CONN *ws,
                   const char *host,
                   unsigned int port,
                   int is_tls,
                   const char *path,
                   unsigned int timeout_ms)
{
    unsigned char raw_key[16];
    char ws_key[32];
    char expected_accept[32];
    char req[512];
    char hdr[1024];
    unsigned int pos;
    unsigned int hdr_len;
    unsigned int hdr_end;
    unsigned int extra;
    unsigned int i;
    int found;
    int r;

    if (!ws || !host || !path) return WS92_ERR_PARAM;

    ws->rng_fn(raw_key, 16);
    if (ws92_base64_encode(raw_key, 16, ws_key, sizeof(ws_key)) < 0) {
        ws_set_err(ws, "key encode failed");
        return WS92_ERR_PROTO;
    }
    if (ws92_compute_accept(ws_key, expected_accept) < 0) {
        ws_set_err(ws, "accept compute failed");
        return WS92_ERR_PROTO;
    }

    pos = 0;
    req[0] = '\0';
    ws_append_str(req, &pos, sizeof(req), "GET ");
    ws_append_str(req, &pos, sizeof(req), path[0] ? path : "/");
    ws_append_str(req, &pos, sizeof(req), " HTTP/1.1\r\nHost: ");
    ws_append_str(req, &pos, sizeof(req), host);
    if ((is_tls && port != 443U) || (!is_tls && port != 80U)) {
        ws_append_str(req, &pos, sizeof(req), ":");
        ws_append_u16(req, &pos, sizeof(req), port);
    }
    ws_append_str(req, &pos, sizeof(req),
                  "\r\nUpgrade: websocket\r\n"
                  "Connection: Upgrade\r\n"
                  "Sec-WebSocket-Key: ");
    ws_append_str(req, &pos, sizeof(req), ws_key);
    ws_append_str(req, &pos, sizeof(req),
                  "\r\nSec-WebSocket-Version: 13\r\n"
                  "User-Agent: Win31-1992/WS92\r\n\r\n");

    r = ws_send_all(ws, (const unsigned char *)req, pos);
    if (r != WS92_OK) return r;

    hdr_len = 0;
    hdr_end = 0;
    found = 0;
    while (!found && hdr_len + 1U < sizeof(hdr)) {
        r = ws->recv_fn(ws->io, (unsigned char *)(hdr + hdr_len),
                        (unsigned int)(sizeof(hdr) - 1U - hdr_len), timeout_ms);
        if (r < 0) {
            ws_set_err(ws, "handshake recv error");
            return WS92_ERR_IO;
        }
        if (r == 0) {
            ws_set_err(ws, "handshake closed");
            return WS92_ERR_CLOSED;
        }
        hdr_len += (unsigned int)r;
        hdr[hdr_len] = '\0';

        for (i = 0; i + 4U <= hdr_len; i++) {
            if (hdr[i] == '\r' && hdr[i + 1] == '\n' &&
                hdr[i + 2] == '\r' && hdr[i + 3] == '\n') {
                hdr_end = i + 4U;
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        ws_set_err(ws, "handshake header overflow");
        return WS92_ERR_PROTO;
    }

    r = parse_http_headers(ws, hdr, hdr_end - 2U, expected_accept);
    if (r != WS92_OK) return r;

    /* Preserve any bytes that arrived after \r\n\r\n as start of WS frame stream */
    ws->stash_off = 0;
    ws->stash_len = 0;
    if (hdr_len > hdr_end) {
        extra = hdr_len - hdr_end;
        if (extra > WS92_STASH_CAP) {
            ws_set_err(ws, "stash overflow");
            return WS92_ERR_TOOBIG;
        }
        memcpy(ws->stash, hdr + hdr_end, extra);
        ws->stash_len = extra;
    }

    ws->open = 1;
    ws_set_err(ws, "OK");
    return WS92_OK;
}

/* ---------------- Framing ---------------- */

int ws92_send_frame(WS92_CONN *ws,
                    unsigned char opcode,
                    const unsigned char *payload,
                    unsigned int len)
{
    unsigned char hdr[14];
    unsigned char mask[4];
    unsigned char chunk[256];
    unsigned int hlen;
    unsigned int off;
    unsigned int n;
    unsigned int i;
    int r;

    if (!ws) return WS92_ERR_PARAM;
    if (!ws->open && opcode != WS92_OP_CLOSE) {
        ws_set_err(ws, "not open");
        return WS92_ERR_CLOSED;
    }

    hdr[0] = (unsigned char)(0x80 | (opcode & 0x0F));
    if (len < 126U) {
        hdr[1] = (unsigned char)(0x80 | len);
        hlen = 2U;
    } else {
        hdr[1] = (unsigned char)(0x80 | 126U);
        hdr[2] = (unsigned char)((len >> 8) & 0xFF);
        hdr[3] = (unsigned char)(len & 0xFF);
        hlen = 4U;
    }

    ws->rng_fn(mask, 4);
    hdr[hlen++] = mask[0];
    hdr[hlen++] = mask[1];
    hdr[hlen++] = mask[2];
    hdr[hlen++] = mask[3];

    r = ws_send_all(ws, hdr, hlen);
    if (r != WS92_OK) return r;

    off = 0;
    while (off < len) {
        n = len - off;
        if (n > sizeof(chunk)) n = (unsigned int)sizeof(chunk);
        for (i = 0; i < n; i++) {
            chunk[i] = (unsigned char)(payload[off + i] ^ mask[(off + i) & 3U]);
        }
        r = ws_send_all(ws, chunk, n);
        if (r != WS92_OK) return r;
        off += n;
    }

    ws->tx_frames++;
    return WS92_OK;
}

int ws92_send_text(WS92_CONN *ws, const char *text)
{
    if (!text) return ws92_send_frame(ws, WS92_OP_TEXT, (const unsigned char *)"", 0);
    return ws92_send_frame(ws, WS92_OP_TEXT, (const unsigned char *)text, (unsigned int)strlen(text));
}

int ws92_send_binary(WS92_CONN *ws, const unsigned char *data, unsigned int len)
{
    return ws92_send_frame(ws, WS92_OP_BIN, data, len);
}

int ws92_send_ping(WS92_CONN *ws, const unsigned char *data, unsigned int len)
{
    if (len > 125U) len = 125U;
    return ws92_send_frame(ws, WS92_OP_PING, data, len);
}

int ws92_send_pong(WS92_CONN *ws, const unsigned char *data, unsigned int len)
{
    if (len > 125U) len = 125U;
    return ws92_send_frame(ws, WS92_OP_PONG, data, len);
}

int ws92_send_close(WS92_CONN *ws, unsigned int code, const char *reason)
{
    unsigned char buf[125];
    unsigned int rlen;
    int r;

    if (!ws) return WS92_ERR_PARAM;
    buf[0] = (unsigned char)((code >> 8) & 0xFF);
    buf[1] = (unsigned char)(code & 0xFF);
    rlen = 0;
    if (reason) {
        rlen = (unsigned int)strlen(reason);
        if (rlen > 123U) rlen = 123U;
        memcpy(buf + 2, reason, rlen);
    }
    r = ws92_send_frame(ws, WS92_OP_CLOSE, buf, 2U + rlen);
    ws->open = 0;
    return r;
}

int ws92_recv_frame(WS92_CONN *ws,
                    unsigned char *out_opcode,
                    unsigned char *out_buf,
                    unsigned int buf_cap,
                    unsigned int *out_len,
                    unsigned int timeout_ms)
{
    unsigned char h2[2];
    unsigned char ext[8];
    unsigned char mask[4];
    unsigned char discard[64];
    unsigned char op;
    int masked;
    unsigned int len7;
    unsigned int plen;
    unsigned int copy_len;
    unsigned int rem;
    unsigned int n;
    unsigned int i;
    unsigned int off;
    int r;

    if (!ws || !out_opcode || !out_len) return WS92_ERR_PARAM;
    if (!ws->open) {
        ws_set_err(ws, "closed");
        return WS92_ERR_CLOSED;
    }

    for (;;) {
        r = ws_recv_exact(ws, h2, 2U, timeout_ms);
        if (r != WS92_OK) return r;

        op = (unsigned char)(h2[0] & 0x0F);
        masked = (h2[1] & 0x80) ? 1 : 0;
        len7 = (unsigned int)(h2[1] & 0x7F);

        if (len7 < 126U) {
            plen = len7;
        } else if (len7 == 126U) {
            r = ws_recv_exact(ws, ext, 2U, timeout_ms);
            if (r != WS92_OK) return r;
            plen = ((unsigned int)ext[0] << 8) | (unsigned int)ext[1];
        } else {
            r = ws_recv_exact(ws, ext, 8U, timeout_ms);
            if (r != WS92_OK) return r;
            /* Enforce 16-bit safe frame cap without 64-bit arithmetic */
            if (ext[0] || ext[1] || ext[2] || ext[3] || ext[4] || ext[5]) {
                ws_set_err(ws, "frame > 64KB unsupported");
                return WS92_ERR_TOOBIG;
            }
            plen = ((unsigned int)ext[6] << 8) | (unsigned int)ext[7];
        }

        if (masked) {
            r = ws_recv_exact(ws, mask, 4U, timeout_ms);
            if (r != WS92_OK) return r;
        }

        copy_len = plen;
        if (out_buf && buf_cap > 0) {
            if (copy_len > buf_cap) copy_len = buf_cap;
            if (copy_len > 0) {
                r = ws_recv_exact(ws, out_buf, copy_len, timeout_ms);
                if (r != WS92_OK) return r;
                if (masked) {
                    for (i = 0; i < copy_len; i++) {
                        out_buf[i] = (unsigned char)(out_buf[i] ^ mask[i & 3U]);
                    }
                }
            }
        } else {
            copy_len = 0;
        }

        /* Drain any excess payload cleanly to preserve stream framing */
        rem = plen - copy_len;
        off = copy_len;
        while (rem > 0) {
            n = (rem < sizeof(discard)) ? rem : (unsigned int)sizeof(discard);
            r = ws_recv_exact(ws, discard, n, timeout_ms);
            if (r != WS92_OK) return r;
            rem -= n;
            off += n;
        }
        (void)off;

        ws->rx_frames++;

        if (op == WS92_OP_PING) {
            if (copy_len <= 125U && out_buf) {
                (void)ws92_send_pong(ws, out_buf, copy_len);
            } else {
                (void)ws92_send_pong(ws, (const unsigned char *)"", 0);
            }
            /* Continue waiting for next non-PING frame */
            continue;
        }

        if (op == WS92_OP_CLOSE) {
            if (copy_len >= 2U && out_buf) {
                ws->close_code = (int)(((unsigned int)out_buf[0] << 8) | (unsigned int)out_buf[1]);
            } else {
                ws->close_code = 1000;
            }
            (void)ws92_send_close(ws, (unsigned int)ws->close_code, "");
            *out_opcode = op;
            *out_len = copy_len;
            ws_set_err(ws, "peer sent close");
            return WS92_ERR_CLOSED;
        }

        *out_opcode = op;
        *out_len = copy_len;
        ws_set_err(ws, "OK");
        return WS92_OK;
    }
}
