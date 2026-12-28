/*
 * PKTSPY92.EXE - Native DNS-over-HTTPS (RFC 8484) + NE2000 TX/RX Ring &
 *                TLS 1.3 Record Visualizer for Windows 3.1 (1992)
 *
 * Target: Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp), pure ANSI C89.
 * Uses read-only reusable stack: net92.h, tls92.h, crypto92.h.
 *
 * Features:
 *   - Real RFC 8484 DoH POST (application/dns-message) over TLS 1.3
 *     to https://1.1.1.1/dns-query or https://dns.google/dns-query
 *   - Supports A, AAAA, TXT, MX, NS query types with DNS wire builder/parser
 *     (including 0xC0 compression pointers & chunked HTTP decoding)
 *   - Live 256-color NE2000 16KB ring buffer map (TX 0x40..0x4B, RX 0x4C..0x7F)
 *     reading real DP8390 BNRY/CURR/ISR/TSR registers at I/O 0x300
 *   - Real TLS 1.3 wire record interceptor capturing record type & length
 *     (0x16 Handshake, 0x14 CCS, 0x17 AppData, 0x15 Alert)
 *   - Wire hex dump toggle + decoded DNS answer readout
 */

#include <windows.h>
#include <conio.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

#define ID_DOMAIN     201
#define ID_PROV_CF    202
#define ID_PROV_GG    203
#define ID_TYPE       204
#define ID_QUERY      205
#define ID_HEX        206
#define ID_POLL       207
#define ID_OUT        208
#define ID_TIMER_NIC  2

#define QTYPE_A       1
#define QTYPE_NS      2
#define QTYPE_CNAME   5
#define QTYPE_MX      15
#define QTYPE_TXT     16
#define QTYPE_AAAA    28

/* NE2000 DP8390 registers for read-only ring snapshot */
#define NE_BASE       0x300
#define NE_CMD        (NE_BASE + 0x00)
#define NE_BNRY       (NE_BASE + 0x03)
#define NE_TSR        (NE_BASE + 0x04)
#define NE_ISR        (NE_BASE + 0x07)
#define NE_CURR       (NE_BASE + 0x07)
#define NE_TX_START   0x40
#define NE_RX_START   0x4C
#define NE_RX_STOP    0x80

#define MAX_TLS_LOG   48
#define RAW_CAP       8192UL
#define OUT_CAP       8192UL

typedef struct {
    unsigned char dir;   /* 0 = TX, 1 = RX */
    unsigned char rtype; /* 0x14 CCS, 0x15 Alert, 0x16 HS, 0x17 AppData */
    unsigned int  len;
} TLS_REC_EVT;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hDomain;
static HWND      g_hType;
static HWND      g_hOut;
static HWND      g_hBtnQuery;
static HWND      g_hBtnCF;
static HWND      g_hBtnGG;
static HWND      g_hBtnHex;
static HWND      g_hBtnPoll;
static HFONT     g_hFontUI;
static HFONT     g_hFontMono;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hOutBuf;

static int       g_provider = 0; /* 0 = 1.1.1.1, 1 = dns.google */
static int       g_qtype = QTYPE_A;
static int       g_show_hex = 0;
static int       g_poll_on = 1;
static int       g_net_init = 0;
static int       g_last_http = 0;
static unsigned int g_last_tx_bytes = 0;
static unsigned int g_last_rx_bytes = 0;
static DWORD     g_last_ms = 0UL;

/* Live NE2000 snapshot */
static unsigned char g_bnry = NE_RX_START;
static unsigned char g_curr = NE_RX_START + 1;
static unsigned char g_isr  = 0;
static unsigned char g_tsr  = 0;
static unsigned int  g_poll_ticks = 0;

/* Real TLS 1.3 record capture ring */
static TLS_REC_EVT   g_tls_log[MAX_TLS_LOG];
static unsigned int  g_tls_cnt = 0;
static unsigned int  g_tls_tx_recs = 0;
static unsigned int  g_tls_rx_recs = 0;
static unsigned char g_rx_hdr_acc[5];
static unsigned int  g_rx_hdr_pos = 0;
static unsigned int  g_rx_rec_rem = 0;

/* DNS wire buffers (compact static) */
static unsigned char g_dns_q[280];
static unsigned int  g_dns_q_len = 0;
static unsigned char g_dns_r[1536];
static unsigned int  g_dns_r_len = 0;
static char          g_status[128] = "Ready - Pick 1.1.1.1 or dns.google and click DoH Query";

/* Read-only NE2000 register snapshot (preserves CR Page 0) */
static void ne_snapshot(void)
{
    unsigned char cr;
    if (!g_net_init) return;
    cr = (unsigned char)inp(NE_CMD);
    /* Avoid interrupting active DMA */
    if ((cr & 0x38) != 0 && (cr & 0x38) != 0x20) return;

    outp(NE_CMD, 0x22); /* Page 0, DMA abort, STA */
    g_bnry = (unsigned char)inp(NE_BNRY);
    g_isr  = (unsigned char)inp(NE_ISR);
    g_tsr  = (unsigned char)inp(NE_TSR);

    outp(NE_CMD, 0x62); /* Page 1, DMA abort, STA */
    g_curr = (unsigned char)inp(NE_CURR);

    outp(NE_CMD, 0x22); /* Restore Page 0 */
    g_poll_ticks++;
}

static void log_tls_rec(unsigned char dir, unsigned char rtype, unsigned int len)
{
    unsigned int idx;
    if (g_tls_cnt < MAX_TLS_LOG) {
        idx = g_tls_cnt++;
    } else {
        for (idx = 0; idx + 1 < MAX_TLS_LOG; idx++) {
            g_tls_log[idx] = g_tls_log[idx + 1];
        }
        idx = MAX_TLS_LOG - 1;
    }
    g_tls_log[idx].dir = dir;
    g_tls_log[idx].rtype = rtype;
    g_tls_log[idx].len = len;
    if (dir == 0) g_tls_tx_recs++;
    else g_tls_rx_recs++;
}

static void reset_tls_log(void)
{
    g_tls_cnt = 0;
    g_tls_tx_recs = 0;
    g_tls_rx_recs = 0;
    g_rx_hdr_pos = 0;
    g_rx_rec_rem = 0;
}

/* Spying transport callbacks wrapping net92 TCP to capture actual TLS records */
static int spy_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    unsigned int off;
    unsigned int rlen;
    int r;

    off = 0;
    while (off + 5U <= len) {
        unsigned char rt = buf[off];
        if ((rt == 0x14 || rt == 0x15 || rt == 0x16 || rt == 0x17) && buf[off + 1] == 0x03) {
            rlen = ((unsigned int)buf[off + 3] << 8) | (unsigned int)buf[off + 4];
            log_tls_rec(0, rt, rlen);
            if (off + 5U + rlen <= len) {
                off += 5U + rlen;
                continue;
            }
        }
        break;
    }

    r = net92_tcp_send((NET92_TCP *)io, buf, len);
    if (r > 0) g_last_tx_bytes += (unsigned int)r;
    return r;
}

static int spy_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    int r;
    unsigned int i;
    unsigned int take;

    r = net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
    if (r > 0) {
        g_last_rx_bytes += (unsigned int)r;
        i = 0;
        while (i < (unsigned int)r) {
            if (g_rx_rec_rem > 0U) {
                take = (unsigned int)r - i;
                if (take > g_rx_rec_rem) take = g_rx_rec_rem;
                g_rx_rec_rem -= take;
                i += take;
            } else {
                g_rx_hdr_acc[g_rx_hdr_pos++] = buf[i++];
                if (g_rx_hdr_pos == 5U) {
                    unsigned int rl = ((unsigned int)g_rx_hdr_acc[3] << 8) | (unsigned int)g_rx_hdr_acc[4];
                    log_tls_rec(1, g_rx_hdr_acc[0], rl);
                    g_rx_rec_rem = rl;
                    g_rx_hdr_pos = 0;
                }
            }
        }
    }
    return r;
}

static void pump_ui(void)
{
    MSG msg;
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

static void set_status(const char *s)
{
    int i;
    i = 0;
    while (s && s[i] && i < (int)sizeof(g_status) - 1) {
        g_status[i] = s[i];
        i++;
    }
    g_status[i] = '\0';
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void far_append(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s)
{
    while (*s && *pos + 1UL < cap) {
        dst[*pos] = *s++;
        (*pos)++;
    }
    dst[*pos] = '\0';
}

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char c)
{
    if (*pos + 1UL < cap) {
        dst[*pos] = c;
        (*pos)++;
        dst[*pos] = '\0';
    }
}

/* ---------------- RFC 1035 Wire Query Builder & Parser ---------------- */

static unsigned int build_dns_query(const char *domain, unsigned int qtype, unsigned char *out, unsigned int cap)
{
    unsigned int pos;
    const char *p;
    unsigned int lpos;
    unsigned int llen;

    if (cap < 32) return 0;
    /* Header: 12 bytes */
    out[0] = 0x19; out[1] = 0x92; /* TXID */
    out[2] = 0x01; out[3] = 0x00; /* RD = 1 */
    out[4] = 0x00; out[5] = 0x01; /* QDCOUNT = 1 */
    out[6] = 0x00; out[7] = 0x00; /* ANCOUNT = 0 */
    out[8] = 0x00; out[9] = 0x00; /* NSCOUNT = 0 */
    out[10] = 0x00; out[11] = 0x00; /* ARCOUNT = 0 */

    pos = 12;
    p = domain;
    while (*p == ' ' || *p == '\t') p++;
    while (*p) {
        if (*p == '.') { p++; continue; }
        lpos = pos++;
        if (pos >= cap - 5) return 0;
        llen = 0;
        while (*p && *p != '.' && *p != ' ' && llen < 63 && pos < cap - 5) {
            out[pos++] = (unsigned char)*p++;
            llen++;
        }
        out[lpos] = (unsigned char)llen;
        if (*p == '.') p++;
    }
    out[pos++] = 0x00; /* Root label */
    out[pos++] = (unsigned char)((qtype >> 8) & 0xFF);
    out[pos++] = (unsigned char)(qtype & 0xFF);
    out[pos++] = 0x00; out[pos++] = 0x01; /* QCLASS = IN */
    return pos;
}

static unsigned int rd_u16(const unsigned char *p)
{
    return ((unsigned int)p[0] << 8) | (unsigned int)p[1];
}

static unsigned long rd_u32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) |
           ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8)  |
           ((unsigned long)p[3]);
}

/* Decode DNS name with compression pointer loop guard */
static unsigned int decode_dns_name(const unsigned char *pkt, unsigned int pkt_len,
                                    unsigned int off, char *out, unsigned int cap)
{
    unsigned int cur;
    unsigned int end_off;
    unsigned int jumped;
    unsigned int steps;
    unsigned int opos;
    unsigned int len;
    unsigned int i;

    cur = off;
    end_off = 0;
    jumped = 0;
    steps = 0;
    opos = 0;
    out[0] = '\0';

    while (cur < pkt_len && steps < 64) {
        steps++;
        len = (unsigned int)pkt[cur];
        if (len == 0) {
            if (!jumped) end_off = cur + 1;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (cur + 1 >= pkt_len) return pkt_len;
            if (!jumped) end_off = cur + 2;
            cur = ((len & 0x3F) << 8) | (unsigned int)pkt[cur + 1];
            jumped = 1;
            continue;
        }
        cur++;
        if (opos > 0 && opos + 1 < cap) out[opos++] = '.';
        for (i = 0; i < len && cur < pkt_len; i++, cur++) {
            if (opos + 1 < cap) out[opos++] = (char)pkt[cur];
        }
    }
    out[opos] = '\0';
    return jumped ? end_off : end_off;
}

static const char *qtype_name(unsigned int t)
{
    if (t == QTYPE_A) return "A";
    if (t == QTYPE_AAAA) return "AAAA";
    if (t == QTYPE_CNAME) return "CNAME";
    if (t == QTYPE_MX) return "MX";
    if (t == QTYPE_NS) return "NS";
    if (t == QTYPE_TXT) return "TXT";
    return "TYPE";
}

static const char *rcode_name(unsigned int rc)
{
    if (rc == 0) return "NOERROR";
    if (rc == 1) return "FORMERR";
    if (rc == 2) return "SERVFAIL";
    if (rc == 3) return "NXDOMAIN";
    if (rc == 5) return "REFUSED";
    return "ERR";
}

static void render_output(void)
{
    char FAR *out;
    unsigned long pos;
    unsigned int off;
    unsigned int qd, an, ns, ar, rcode, flags;
    unsigned int i, rtype, rclass, rdlen, pref, j, tlen;
    unsigned long ttl;
    char name[160];
    char line[256];
    char tmp[64];
    static const char hex[] = "0123456789ABCDEF";

    out = (char FAR *)GlobalLock(g_hOutBuf);
    if (!out) return;
    pos = 0;
    out[0] = '\0';

    wsprintf(line, "DoH Provider: https://%s/dns-query  |  HTTP %d  |  %lu ms  |  TLS TX:%u RX:%u recs\r\n",
             (g_provider == 0) ? "1.1.1.1" : "dns.google",
             g_last_http, g_last_ms, g_tls_tx_recs, g_tls_rx_recs);
    far_append(out, &pos, OUT_CAP, line);

    if (g_dns_r_len == 0) {
        far_append(out, &pos, OUT_CAP,
            "\r\nNo DNS-over-HTTPS response captured yet.\r\n"
            "Enter a domain (e.g. example.com) and click DoH Query.\r\n"
            "All queries are framed as RFC 8484 application/dns-message over native TLS 1.3.");
        SetWindowText(g_hOut, out);
        GlobalUnlock(g_hOutBuf);
        return;
    }

    if (g_show_hex) {
        wsprintf(line, "--- DNS Response Wire Hex (%u bytes) ---\r\n", g_dns_r_len);
        far_append(out, &pos, OUT_CAP, line);
        for (i = 0; i < g_dns_r_len; i += 16) {
            unsigned int col;
            wsprintf(line, "%04X: ", i);
            far_append(out, &pos, OUT_CAP, line);
            for (col = 0; col < 16; col++) {
                if (i + col < g_dns_r_len) {
                    unsigned char b = g_dns_r[i + col];
                    far_append_ch(out, &pos, OUT_CAP, hex[(b >> 4) & 0x0F]);
                    far_append_ch(out, &pos, OUT_CAP, hex[b & 0x0F]);
                    far_append_ch(out, &pos, OUT_CAP, ' ');
                } else {
                    far_append(out, &pos, OUT_CAP, "   ");
                }
            }
            far_append(out, &pos, OUT_CAP, " ");
            for (col = 0; col < 16 && i + col < g_dns_r_len; col++) {
                unsigned char b = g_dns_r[i + col];
                far_append_ch(out, &pos, OUT_CAP, (char)((b >= 32 && b <= 126) ? b : '.'));
            }
            far_append(out, &pos, OUT_CAP, "\r\n");
        }
        SetWindowText(g_hOut, out);
        GlobalUnlock(g_hOutBuf);
        return;
    }

    if (g_dns_r_len < 12) {
        far_append(out, &pos, OUT_CAP, "Malformed DNS message (< 12 bytes).\r\n");
        SetWindowText(g_hOut, out);
        GlobalUnlock(g_hOutBuf);
        return;
    }

    flags = rd_u16(g_dns_r + 2);
    rcode = flags & 0x000F;
    qd = rd_u16(g_dns_r + 4);
    an = rd_u16(g_dns_r + 6);
    ns = rd_u16(g_dns_r + 8);
    ar = rd_u16(g_dns_r + 10);

    wsprintf(line, "DNS Header: RCODE=%s(%u)  QD=%u  AN=%u  NS=%u  AR=%u  Wire=%u B\r\n",
             rcode_name(rcode), rcode, qd, an, ns, ar, g_dns_r_len);
    far_append(out, &pos, OUT_CAP, line);
    far_append(out, &pos, OUT_CAP, "------------------------------------------------------------\r\n");

    off = 12;
    for (i = 0; i < qd && off < g_dns_r_len; i++) {
        off = decode_dns_name(g_dns_r, g_dns_r_len, off, name, sizeof(name));
        if (off + 4 > g_dns_r_len) break;
        rtype = rd_u16(g_dns_r + off);
        off += 4;
        wsprintf(line, "Q:  %s  IN %s\r\n", name, qtype_name(rtype));
        far_append(out, &pos, OUT_CAP, line);
    }

    for (i = 0; i < an && off < g_dns_r_len; i++) {
        off = decode_dns_name(g_dns_r, g_dns_r_len, off, name, sizeof(name));
        if (off + 10 > g_dns_r_len) break;
        rtype  = rd_u16(g_dns_r + off);
        rclass = rd_u16(g_dns_r + off + 2);
        ttl    = rd_u32(g_dns_r + off + 4);
        rdlen  = rd_u16(g_dns_r + off + 8);
        off += 10;
        if (off + rdlen > g_dns_r_len) break;
        (void)rclass;

        wsprintf(line, "AN: %-26s  %5s  TTL=%-5lu  ", name, qtype_name(rtype), ttl);
        far_append(out, &pos, OUT_CAP, line);

        if (rtype == QTYPE_A && rdlen == 4) {
            wsprintf(tmp, "%u.%u.%u.%u\r\n",
                     g_dns_r[off], g_dns_r[off + 1], g_dns_r[off + 2], g_dns_r[off + 3]);
            far_append(out, &pos, OUT_CAP, tmp);
        } else if (rtype == QTYPE_AAAA && rdlen == 16) {
            for (j = 0; j < 16; j += 2) {
                wsprintf(tmp, "%02x%02x%s", g_dns_r[off + j], g_dns_r[off + j + 1],
                         (j < 14) ? ":" : "");
                far_append(out, &pos, OUT_CAP, tmp);
            }
            far_append(out, &pos, OUT_CAP, "\r\n");
        } else if (rtype == QTYPE_CNAME || rtype == QTYPE_NS) {
            decode_dns_name(g_dns_r, g_dns_r_len, off, tmp, sizeof(tmp));
            far_append(out, &pos, OUT_CAP, tmp);
            far_append(out, &pos, OUT_CAP, "\r\n");
        } else if (rtype == QTYPE_MX && rdlen >= 3) {
            pref = rd_u16(g_dns_r + off);
            decode_dns_name(g_dns_r, g_dns_r_len, off + 2, tmp, sizeof(tmp));
            wsprintf(line, "%u %s\r\n", pref, tmp);
            far_append(out, &pos, OUT_CAP, line);
        } else if (rtype == QTYPE_TXT) {
            j = 0;
            far_append_ch(out, &pos, OUT_CAP, '"');
            while (j < rdlen) {
                tlen = (unsigned int)g_dns_r[off + j++];
                while (tlen > 0 && j < rdlen) {
                    unsigned char ch = g_dns_r[off + j++];
                    far_append_ch(out, &pos, OUT_CAP, (char)((ch >= 32 && ch <= 126) ? ch : '.'));
                    tlen--;
                }
            }
            far_append(out, &pos, OUT_CAP, "\"\r\n");
        } else {
            wsprintf(tmp, "(%u raw bytes)\r\n", rdlen);
            far_append(out, &pos, OUT_CAP, tmp);
        }

        off += rdlen;
    }

    if (an == 0) {
        far_append(out, &pos, OUT_CAP, "(No answer records returned.)\r\n");
    }

    SetWindowText(g_hOut, out);
    GlobalUnlock(g_hOutBuf);
}

/* Decode HTTP body supporting both Content-Length and Transfer-Encoding: chunked */
static unsigned int extract_http_body(const char FAR *raw, unsigned long raw_len,
                                      unsigned char *dst, unsigned int dst_cap,
                                      int *out_status)
{
    unsigned long hdr_end;
    unsigned long i;
    int status;
    int chunked;
    unsigned long p;
    unsigned int dlen;

    status = 0;
    hdr_end = 0;
    chunked = 0;

    for (i = 0; i + 4UL <= raw_len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' &&
            raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            hdr_end = i + 4UL;
            break;
        }
    }
    if (hdr_end == 0) return 0;

    /* Status code from "HTTP/1.x NNN" */
    for (i = 0; i + 12UL < hdr_end; i++) {
        if (raw[i] == ' ' && raw[i + 1] >= '1' && raw[i + 1] <= '5') {
            status = (raw[i + 1] - '0') * 100 +
                     (raw[i + 2] - '0') * 10 +
                     (raw[i + 3] - '0');
            break;
        }
    }
    *out_status = status;

    /* Detect chunked encoding */
    for (i = 0; i + 7UL < hdr_end; i++) {
        char c0 = raw[i], c1 = raw[i + 1], c2 = raw[i + 2], c3 = raw[i + 3];
        char c4 = raw[i + 4], c5 = raw[i + 5], c6 = raw[i + 6];
        if (c0 >= 'A' && c0 <= 'Z') c0 += 32;
        if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
        if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
        if (c3 >= 'A' && c3 <= 'Z') c3 += 32;
        if (c4 >= 'A' && c4 <= 'Z') c4 += 32;
        if (c5 >= 'A' && c5 <= 'Z') c5 += 32;
        if (c6 >= 'A' && c6 <= 'Z') c6 += 32;
        if (c0 == 'c' && c1 == 'h' && c2 == 'u' && c3 == 'n' &&
            c4 == 'k' && c5 == 'e' && c6 == 'd') {
            chunked = 1;
            break;
        }
    }

    p = hdr_end;
    dlen = 0;
    if (!chunked) {
        while (p < raw_len && dlen < dst_cap) {
            dst[dlen++] = (unsigned char)raw[p++];
        }
    } else {
        while (p < raw_len) {
            unsigned long csz = 0UL;
            while (p < raw_len && raw[p] != '\r' && raw[p] != '\n' && raw[p] != ';') {
                char c = raw[p++];
                if (c >= '0' && c <= '9') csz = (csz << 4) | (unsigned long)(c - '0');
                else if (c >= 'a' && c <= 'f') csz = (csz << 4) | (unsigned long)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') csz = (csz << 4) | (unsigned long)(c - 'A' + 10);
            }
            while (p < raw_len && raw[p] != '\n') p++;
            if (p < raw_len) p++;
            if (csz == 0UL) break;
            for (i = 0; i < csz && p < raw_len; i++, p++) {
                if (dlen < dst_cap) dst[dlen++] = (unsigned char)raw[p];
            }
            while (p < raw_len && (raw[p] == '\r' || raw[p] == '\n')) p++;
        }
    }
    return dlen;
}

static void run_doh_query(void)
{
    char domain[128];
    const char *host;
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char req_hdr[320];
    unsigned char FAR *raw;
    unsigned long raw_len;
    unsigned char tmp[512];
    DWORD t0;
    int sel, r, hlen;
    char sbuf[128];

    GetWindowText(g_hDomain, domain, sizeof(domain));
    if (domain[0] == '\0') {
        set_status("Please enter a domain name.");
        return;
    }

    sel = (int)SendMessage(g_hType, CB_GETCURSEL, 0, 0L);
    if (sel == 1) g_qtype = QTYPE_AAAA;
    else if (sel == 2) g_qtype = QTYPE_TXT;
    else if (sel == 3) g_qtype = QTYPE_MX;
    else if (sel == 4) g_qtype = QTYPE_NS;
    else g_qtype = QTYPE_A;

    g_dns_q_len = build_dns_query(domain, (unsigned int)g_qtype, g_dns_q, sizeof(g_dns_q));
    if (g_dns_q_len == 0) {
        set_status("Failed to encode DNS wire query.");
        return;
    }

    EnableWindow(g_hBtnQuery, FALSE);
    reset_tls_log();
    g_last_tx_bytes = 0;
    g_last_rx_bytes = 0;
    g_dns_r_len = 0;
    g_last_http = 0;
    t0 = GetTickCount();

    host = (g_provider == 0) ? "1.1.1.1" : "dns.google";

    if (!g_net_init) {
        set_status("Initializing NE2000 at 0x300...");
        pump_ui();
        if (net92_init() != NET92_OK) {
            wsprintf(sbuf, "NE2000 error: %s", net92_last_err());
            set_status(sbuf);
            goto done;
        }
        g_net_init = 1;
    }

    if (g_provider == 0) {
        ip[0] = 1; ip[1] = 1; ip[2] = 1; ip[3] = 1;
    } else {
        set_status("Resolving dns.google...");
        pump_ui();
        if (net92_dns("dns.google", ip) != NET92_OK) {
            ip[0] = 8; ip[1] = 8; ip[2] = 8; ip[3] = 8;
        }
    }

    wsprintf(sbuf, "TCP %u.%u.%u.%u:443...", ip[0], ip[1], ip[2], ip[3]);
    set_status(sbuf);
    pump_ui();
    if (net92_tcp_connect(&tcp, ip, 443U, 6000U) != NET92_OK) {
        wsprintf(sbuf, "TCP connect failed: %s", net92_last_err());
        set_status(sbuf);
        goto done;
    }

    wsprintf(sbuf, "TLS 1.3 handshake -> %s...", host);
    set_status(sbuf);
    pump_ui();
    tls = NULL;
    r = tls92_connect(&tls, spy_send_cb, spy_recv_cb, &tcp, host);
    if (r != TLS92_OK) {
        wsprintf(sbuf, "TLS 1.3 failed: %s", tls92_global_err());
        net92_tcp_close(&tcp);
        set_status(sbuf);
        goto done;
    }

    wsprintf(req_hdr,
        "POST /dns-query HTTP/1.1\r\n"
        "Host: %s\r\n"
        "Content-Type: application/dns-message\r\n"
        "Accept: application/dns-message\r\n"
        "Content-Length: %u\r\n"
        "Connection: close\r\n\r\n",
        host, g_dns_q_len);
    hlen = lstrlen(req_hdr);

    set_status("Sending RFC 8484 DoH wire query...");
    pump_ui();
    (void)tls92_send(tls, (const unsigned char *)req_hdr, (unsigned int)hlen);
    (void)tls92_send(tls, g_dns_q, g_dns_q_len);

    raw = (unsigned char FAR *)GlobalLock(g_hRaw);
    raw_len = 0UL;
    if (raw) {
        for (;;) {
            r = tls92_recv(tls, tmp, sizeof(tmp), 4000U);
            if (r <= 0) break;
            if (raw_len + (unsigned long)r > RAW_CAP) break;
            {
                int k;
                for (k = 0; k < r; k++) raw[raw_len + (unsigned long)k] = tmp[k];
            }
            raw_len += (unsigned long)r;
        }
        g_dns_r_len = extract_http_body((const char FAR *)raw, raw_len,
                                        g_dns_r, sizeof(g_dns_r), &g_last_http);
        GlobalUnlock(g_hRaw);
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);
    ne_snapshot();

    g_last_ms = GetTickCount() - t0;
    wsprintf(sbuf, "DoH HTTP %d | %uB wire reply | %u TX / %u RX TLS recs | %lu ms",
             g_last_http, g_dns_r_len, g_tls_tx_recs, g_tls_rx_recs, g_last_ms);
    set_status(sbuf);
    render_output();

done:
    EnableWindow(g_hBtnQuery, TRUE);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

/* ---------------- 256-Color NE2000 Ring & TLS Visualizer ---------------- */

static void draw_visualizer(HDC hdc, int w, int h)
{
    HBRUSH brBg, brBox, brCell, brBar;
    HPEN penBorder, oldPen;
    HFONT oldFont;
    RECT rc;
    int px, py, pw, ph;
    int p;
    int cell_x, cell_w;
    int tx_end, i, bx, bh;
    unsigned int max_len;
    char buf[128];

    brBg = CreateSolidBrush(RGB(192, 192, 192));
    rc.left = 0; rc.top = 0; rc.right = w; rc.bottom = h;
    FillRect(hdc, &rc, brBg);
    DeleteObject(brBg);

    oldFont = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 10, 14, "Domain:", 7);

    /* Visualizer dark instrument panel */
    px = 10;
    py = 66;
    pw = w - 20;
    ph = 148;

    brBox = CreateSolidBrush(RGB(14, 18, 26));
    rc.left = px; rc.top = py; rc.right = px + pw; rc.bottom = py + ph;
    FillRect(hdc, &rc, brBox);
    DeleteObject(brBox);

    penBorder = CreatePen(PS_SOLID, 1, RGB(70, 96, 128));
    oldPen = (HPEN)SelectObject(hdc, penBorder);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, px, py, px + pw, py + ph);
    SelectObject(hdc, oldPen);
    DeleteObject(penBorder);

    /* NE2000 16KB ring buffer map: pages 0x40..0x7F (64 pages) */
    SetTextColor(hdc, RGB(160, 220, 255));
    wsprintf(buf, "NE2000 16KB Ring (0x300)  TX:0x40-4B  RX:0x4C-7F  BNRY=0x%02X  CURR=0x%02X  ISR=0x%02X  TSR=0x%02X",
             (unsigned int)g_bnry, (unsigned int)g_curr,
             (unsigned int)g_isr, (unsigned int)g_tsr);
    TextOut(hdc, px + 8, py + 6, buf, lstrlen(buf));

    cell_w = (pw - 24) / 64;
    if (cell_w < 3) cell_w = 3;
    tx_end = NE_RX_START;
    for (p = NE_TX_START; p < NE_RX_STOP; p++) {
        COLORREF col;
        if (p < tx_end) {
            col = (p == NE_TX_START) ? RGB(255, 160, 64) : RGB(110, 60, 24);
        } else if (p == (int)g_curr) {
            col = RGB(255, 64, 96);   /* CURR write ptr */
        } else if (p == (int)g_bnry) {
            col = RGB(64, 255, 140);  /* BNRY read ptr */
        } else {
            /* Check if page falls in active unread span BNRY..CURR */
            int in_use = 0;
            if (g_curr >= g_bnry) {
                if (p > (int)g_bnry && p < (int)g_curr) in_use = 1;
            } else {
                if (p > (int)g_bnry || p < (int)g_curr) in_use = 1;
            }
            col = in_use ? RGB(48, 170, 255) : RGB(28, 48, 68);
        }
        cell_x = px + 10 + (p - NE_TX_START) * cell_w;
        brCell = CreateSolidBrush(col);
        rc.left = cell_x;
        rc.top = py + 26;
        rc.right = cell_x + cell_w - 1;
        rc.bottom = py + 48;
        FillRect(hdc, &rc, brCell);
        DeleteObject(brCell);
    }

    SetTextColor(hdc, RGB(150, 170, 195));
    TextOut(hdc, px + 10, py + 52, "Orange=TX  Green=BNRY  Red=CURR  Cyan=ActiveRX", 46);

    /* TLS 1.3 Wire Record Timeline */
    SetTextColor(hdc, RGB(255, 220, 130));
    wsprintf(buf, "TLS 1.3 Record Capture  (TX %u B / RX %u B)   [Blue=HS  Gold=CCS  Green=AppData  Red=Alert]",
             g_last_tx_bytes, g_last_rx_bytes);
    TextOut(hdc, px + 8, py + 70, buf, lstrlen(buf));

    max_len = 256U;
    for (i = 0; i < (int)g_tls_cnt; i++) {
        if (g_tls_log[i].len > max_len) max_len = g_tls_log[i].len;
    }

    if (g_tls_cnt == 0) {
        SetTextColor(hdc, RGB(110, 130, 150));
        TextOut(hdc, px + 12, py + 108, "(No TLS records captured yet — click DoH Query)", 47);
    } else {
        int slot_w = (pw - 24) / MAX_TLS_LOG;
        if (slot_w < 4) slot_w = 4;
        for (i = 0; i < (int)g_tls_cnt; i++) {
            COLORREF col;
            if (g_tls_log[i].rtype == 0x16) col = RGB(80, 170, 255);      /* Handshake */
            else if (g_tls_log[i].rtype == 0x14) col = RGB(255, 210, 72); /* CCS */
            else if (g_tls_log[i].rtype == 0x17) col = RGB(72, 240, 140); /* AppData */
            else col = RGB(255, 80, 80);                                  /* Alert */

            bh = (int)(((unsigned long)g_tls_log[i].len * 44UL) / max_len);
            if (bh < 5) bh = 5;
            if (bh > 44) bh = 44;

            bx = px + 12 + i * slot_w;
            brBar = CreateSolidBrush(col);
            rc.left = bx;
            rc.right = bx + slot_w - 2;
            if (g_tls_log[i].dir == 0) {
                rc.top = py + 112 - bh;
                rc.bottom = py + 112;
            } else {
                rc.top = py + 114;
                rc.bottom = py + 114 + (bh * 3) / 4;
                if (rc.bottom > py + ph - 6) rc.bottom = py + ph - 6;
            }
            FillRect(hdc, &rc, brBar);
            DeleteObject(brBar);
        }
    }

    /* Footer status bar */
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 12, h - 22, g_status, lstrlen(g_status));
    SelectObject(hdc, oldFont);
}

static void layout_controls(int w, int h)
{
    int out_y = 222;
    int out_h = h - out_y - 28;
    if (out_h < 60) out_h = 60;
    if (g_hOut) {
        MoveWindow(g_hOut, 10, out_y, w - 20, out_h, TRUE);
    }
}

LONG FAR PASCAL WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(ANSI_VAR_FONT);
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, RAW_CAP);
        g_hOutBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, OUT_CAP);

        g_hDomain = CreateWindow("EDIT", "example.com",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            60, 10, 220, 22, hWnd, (HMENU)ID_DOMAIN, g_hInst, NULL);
        SendMessage(g_hDomain, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hType = CreateWindow("COMBOBOX", "",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            288, 10, 72, 120, hWnd, (HMENU)ID_TYPE, g_hInst, NULL);
        SendMessage(g_hType, WM_SETFONT, (WPARAM)g_hFontUI, 0L);
        SendMessage(g_hType, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"A");
        SendMessage(g_hType, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"AAAA");
        SendMessage(g_hType, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"TXT");
        SendMessage(g_hType, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"MX");
        SendMessage(g_hType, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"NS");
        SendMessage(g_hType, CB_SETCURSEL, 0, 0L);

        g_hBtnQuery = CreateWindow("BUTTON", "DoH Query",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            368, 9, 86, 24, hWnd, (HMENU)ID_QUERY, g_hInst, NULL);
        SendMessage(g_hBtnQuery, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hBtnCF = CreateWindow("BUTTON", "1.1.1.1",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
            10, 38, 80, 20, hWnd, (HMENU)ID_PROV_CF, g_hInst, NULL);
        SendMessage(g_hBtnCF, WM_SETFONT, (WPARAM)g_hFontUI, 0L);
        SendMessage(g_hBtnCF, BM_SETCHECK, 1, 0L);

        g_hBtnGG = CreateWindow("BUTTON", "dns.google",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
            96, 38, 94, 20, hWnd, (HMENU)ID_PROV_GG, g_hInst, NULL);
        SendMessage(g_hBtnGG, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hBtnHex = CreateWindow("BUTTON", "Hex View",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            210, 38, 86, 20, hWnd, (HMENU)ID_HEX, g_hInst, NULL);
        SendMessage(g_hBtnHex, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hBtnPoll = CreateWindow("BUTTON", "Poll NIC",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            304, 38, 80, 20, hWnd, (HMENU)ID_POLL, g_hInst, NULL);
        SendMessage(g_hBtnPoll, WM_SETFONT, (WPARAM)g_hFontUI, 0L);
        SendMessage(g_hBtnPoll, BM_SETCHECK, 1, 0L);

        g_hOut = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
            10, 222, 620, 170, hWnd, (HMENU)ID_OUT, g_hInst, NULL);
        SendMessage(g_hOut, WM_SETFONT, (WPARAM)g_hFontMono, 0L);

        GetClientRect(hWnd, &rc);
        layout_controls(rc.right, rc.bottom);
        render_output();
        SetTimer(hWnd, ID_TIMER_NIC, 250, NULL);
        return 0L;

    case WM_SIZE:
        layout_controls(LOWORD(lParam), HIWORD(lParam));
        InvalidateRect(hWnd, NULL, FALSE);
        return 0L;

    case WM_COMMAND:
        switch (wParam) {
        case ID_PROV_CF:
            g_provider = 0;
            return 0L;
        case ID_PROV_GG:
            g_provider = 1;
            return 0L;
        case ID_HEX:
            g_show_hex = (int)SendMessage(g_hBtnHex, BM_GETCHECK, 0, 0L);
            render_output();
            return 0L;
        case ID_POLL:
            g_poll_on = (int)SendMessage(g_hBtnPoll, BM_GETCHECK, 0, 0L);
            return 0L;
        case ID_QUERY:
            run_doh_query();
            return 0L;
        }
        break;

    case WM_TIMER:
        if (wParam == ID_TIMER_NIC && g_poll_on && g_net_init) {
            ne_snapshot();
            rc.left = 10; rc.top = 66; rc.right = 760; rc.bottom = 122;
            InvalidateRect(hWnd, &rc, FALSE);
        }
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        draw_visualizer(hdc, rc.right, rc.bottom);
        EndPaint(hWnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER_NIC);
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hOutBuf) GlobalFree(g_hOutBuf);
        PostQuitMessage(0);
        return 0L;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;

    (void)lpCmdLine;
    g_hInst = hInst;
    if (!hPrev) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "PktSpy92Class";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("PktSpy92Class",
        "PKTSPY92 - DNS-over-HTTPS (RFC 8484) & NE2000/TLS 1.3 Visualizer",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 680, 450,
        NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;

    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
