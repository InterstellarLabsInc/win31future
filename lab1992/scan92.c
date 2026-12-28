#include <windows.h>
#include <conio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * SCAN92.EXE - Visual Network Diagnostics Suite for Windows 3.1
 *
 * 1. Visual ICMP TTL=1..20 Traceroute:
 *    Self-contained raw IPv4 ICMP Echo sender directly over NE2000 (0x300)
 *    without modifying net92.c! Parses ICMP Time Exceeded (type 11) and
 *    Echo Reply (type 0) with live latency bar rendering.
 * 2. TCP Banner Grabber:
 *    Connects via net92_tcp_connect to any host:port and captures greeting.
 * 3. TLS 1.3 Cipher Prober:
 *    Runs tls92_connect handshake to host:443, measures handshake RTT, and
 *    reports negotiated cipher suite (0x1303 TLS_CHACHA20_POLY1305_SHA256).
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#define ID_HOST        701
#define ID_PORT        702
#define ID_TRACE       703
#define ID_BANNER      704
#define ID_TLSPROBE    705

/* NE2000 ISA base 0x300 constants (mirrors net92.c layout) */
#define NE_BASE        0x300
#define NE_CMD         (NE_BASE + 0x00)
#define NE_BNRY        (NE_BASE + 0x03)
#define NE_TPSR        (NE_BASE + 0x04)
#define NE_TBCR0       (NE_BASE + 0x05)
#define NE_TBCR1       (NE_BASE + 0x06)
#define NE_ISR         (NE_BASE + 0x07)
#define NE_RSAR0       (NE_BASE + 0x08)
#define NE_RSAR1       (NE_BASE + 0x09)
#define NE_RBCR0       (NE_BASE + 0x0A)
#define NE_RBCR1       (NE_BASE + 0x0B)
#define NE_DATA        (NE_BASE + 0x10)
#define NE_CURR        (NE_BASE + 0x07)
#define CR_STA         0x02
#define CR_TXP         0x04
#define CR_RD_READ     0x08
#define CR_RD_WRITE    0x10
#define CR_RD_ABORT    0x20
#define CR_PAGE0       0x00
#define CR_PAGE1       0x40
#define ISR_PRX        0x01
#define ISR_PTX        0x02
#define ISR_RDC        0x40
#define NE_TX_PAGE     0x40
#define NE_RX_START    0x4C
#define NE_RX_STOP     0x80

#define MAX_HOPS       20
#define LOG_PATH       "C:\\LOGS\\SCAN92.LOG"

typedef struct {
    int ttl;
    int got;
    int reached;
    unsigned char ip[4];
    unsigned int rtt_ms;
} TRACE_HOP;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hHost;
static HWND      g_hPort;
static HFONT     g_hFontUI;
static HFONT     g_hFontFix;

static TRACE_HOP g_hops[MAX_HOPS];
static int       g_hop_cnt = 0;
static int       g_mode = 0; /* 0=trace, 1=banner, 2=tls */
static int       g_net_ready = 0;
static int       g_busy = 0;
static int       g_auto_mode = 0;

static unsigned char g_tx[128];
static unsigned char g_rx[512];
static unsigned char g_local_mac[6];
static unsigned char g_local_ip[4];
static unsigned char g_gw_mac[6];
static int           g_have_gw = 0;
static char          g_near[512];
static char          g_status[144];
static char          g_banner_text[384];
static char          g_tls_report[384];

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

static unsigned int inet_csum(const unsigned char *buf, unsigned int len)
{
    unsigned long sum;
    unsigned int i;
    sum = 0UL;
    for (i = 0; i + 1 < len; i += 2) {
        sum += ((unsigned long)buf[i] << 8) | (unsigned long)buf[i + 1];
    }
    if (i < len) sum += ((unsigned long)buf[i] << 8);
    while (sum >> 16) sum = (sum & 0xFFFFUL) + (sum >> 16);
    return (unsigned int)((~sum) & 0xFFFFU);
}

static void raw_ne_read(unsigned int addr, unsigned char *dst, unsigned int len)
{
    unsigned int count;
    unsigned int i;
    unsigned int w;
    count = (len + 1U) & ~1U;
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, ISR_RDC);
    outp(NE_RBCR0, (unsigned char)(count & 0xFF));
    outp(NE_RBCR1, (unsigned char)((count >> 8) & 0xFF));
    outp(NE_RSAR0, (unsigned char)(addr & 0xFF));
    outp(NE_RSAR1, (unsigned char)((addr >> 8) & 0xFF));
    outp(NE_CMD, CR_PAGE0 | CR_RD_READ | CR_STA);
    for (i = 0; i < count; i += 2) {
        w = inpw(NE_DATA);
        if (i < len) dst[i] = (unsigned char)(w & 0xFF);
        if (i + 1 < len) dst[i + 1] = (unsigned char)((w >> 8) & 0xFF);
    }
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, ISR_RDC);
}

static void raw_ne_send(const unsigned char *frame, unsigned int len)
{
    unsigned int tx_len;
    unsigned int count;
    unsigned int i;
    unsigned int w;
    unsigned long st;

    tx_len = len < 60 ? 60 : len;
    count = (tx_len + 1U) & ~1U;

    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, ISR_RDC);
    outp(NE_RBCR0, (unsigned char)(count & 0xFF));
    outp(NE_RBCR1, (unsigned char)((count >> 8) & 0xFF));
    outp(NE_RSAR0, 0);
    outp(NE_RSAR1, NE_TX_PAGE);
    outp(NE_CMD, CR_PAGE0 | CR_RD_WRITE | CR_STA);
    for (i = 0; i < count; i += 2) {
        w = (unsigned int)(i < len ? frame[i] : 0);
        if (i + 1 < len) w |= ((unsigned int)frame[i + 1] << 8);
        outpw(NE_DATA, w);
    }
    st = GetTickCount();
    while (((inp(NE_ISR) & ISR_RDC) == 0) && (unsigned long)(GetTickCount() - st) < 50UL) {
        (void)inp(0x80);
    }
    outp(NE_ISR, ISR_RDC);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_TPSR, NE_TX_PAGE);
    outp(NE_TBCR0, (unsigned char)(tx_len & 0xFF));
    outp(NE_TBCR1, (unsigned char)((tx_len >> 8) & 0xFF));
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA | CR_TXP);
    st = GetTickCount();
    while (((inp(NE_CMD) & CR_TXP) != 0) && (unsigned long)(GetTickCount() - st) < 100UL) {
        (void)inp(0x80);
    }
    outp(NE_ISR, ISR_PTX);
}

static int raw_ne_poll(unsigned char *next_page)
{
    unsigned char curr;
    unsigned char hdr[4];
    unsigned char np;
    unsigned int rlen;
    unsigned int plen;
    unsigned int saddr;
    unsigned int stop;
    unsigned int first;
    unsigned int bnry;

    outp(NE_CMD, CR_PAGE1 | CR_RD_ABORT | CR_STA);
    curr = (unsigned char)inp(NE_CURR);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    if (curr == *next_page) return 0;

    raw_ne_read(((unsigned int)(*next_page)) << 8, hdr, 4);
    np = hdr[1];
    rlen = (unsigned int)hdr[2] | ((unsigned int)hdr[3] << 8);
    if (np < NE_RX_START || np >= NE_RX_STOP || (hdr[0] & 0x01) == 0 || rlen < 18) {
        *next_page = curr;
        bnry = (curr == NE_RX_START) ? (NE_RX_STOP - 1) : (curr - 1);
        outp(NE_BNRY, (unsigned char)bnry);
        outp(NE_ISR, ISR_PRX);
        return 0;
    }

    plen = rlen - 4;
    if (plen > sizeof(g_rx)) plen = sizeof(g_rx);
    saddr = (((unsigned int)(*next_page)) << 8) + 4U;
    stop = ((unsigned int)NE_RX_STOP) << 8;
    if (saddr + plen <= stop) {
        raw_ne_read(saddr, g_rx, plen);
    } else {
        first = stop - saddr;
        raw_ne_read(saddr, g_rx, first);
        raw_ne_read(((unsigned int)NE_RX_START) << 8, g_rx + first, plen - first);
    }
    *next_page = np;
    bnry = (np == NE_RX_START) ? (NE_RX_STOP - 1) : (np - 1);
    outp(NE_BNRY, (unsigned char)bnry);
    outp(NE_ISR, ISR_PRX);
    return (int)plen;
}

static unsigned char get_rx_head(void)
{
    unsigned char curr;
    outp(NE_CMD, CR_PAGE1 | CR_RD_ABORT | CR_STA);
    curr = (unsigned char)inp(NE_CURR);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    return curr;
}

static int resolve_gw_mac(void)
{
    unsigned char np;
    unsigned long st;
    int plen;
    int i;
    static const unsigned char gw_ip[4] = { 10, 0, 2, 2 };

    if (g_have_gw) return 1;
    /* Build ARP Request for 10.0.2.2 */
    for (i = 0; i < 6; i++) g_tx[i] = 0xFF;
    for (i = 0; i < 6; i++) g_tx[6 + i] = g_local_mac[i];
    g_tx[12] = 0x08; g_tx[13] = 0x06;
    g_tx[14] = 0x00; g_tx[15] = 0x01;
    g_tx[16] = 0x08; g_tx[17] = 0x00;
    g_tx[18] = 6;    g_tx[19] = 4;
    g_tx[20] = 0x00; g_tx[21] = 0x01;
    for (i = 0; i < 6; i++) g_tx[22 + i] = g_local_mac[i];
    for (i = 0; i < 4; i++) g_tx[28 + i] = g_local_ip[i];
    for (i = 0; i < 6; i++) g_tx[32 + i] = 0;
    for (i = 0; i < 4; i++) g_tx[38 + i] = gw_ip[i];

    np = get_rx_head();
    raw_ne_send(g_tx, 42);

    st = GetTickCount();
    while ((unsigned long)(GetTickCount() - st) < 1500UL) {
        plen = raw_ne_poll(&np);
        if (plen >= 42 && g_rx[12] == 0x08 && g_rx[13] == 0x06 &&
            g_rx[20] == 0x00 && g_rx[21] == 0x02 &&
            g_rx[28] == 10 && g_rx[29] == 0 && g_rx[30] == 2 && g_rx[31] == 2) {
            for (i = 0; i < 6; i++) g_gw_mac[i] = g_rx[22 + i];
            g_have_gw = 1;
            return 1;
        }
        pump_ui();
    }
    return 0;
}

static void send_icmp_ttl(const unsigned char dst_ip[4], int ttl, unsigned int seq)
{
    unsigned int csum;
    int i;

    for (i = 0; i < 6; i++) g_tx[i] = g_gw_mac[i];
    for (i = 0; i < 6; i++) g_tx[6 + i] = g_local_mac[i];
    g_tx[12] = 0x08; g_tx[13] = 0x00;

    /* IPv4 header (20 bytes) */
    g_tx[14] = 0x45; g_tx[15] = 0x00;
    g_tx[16] = 0x00; g_tx[17] = 36; /* 20 IP + 16 ICMP */
    g_tx[18] = (unsigned char)((seq >> 8) & 0xFF);
    g_tx[19] = (unsigned char)(seq & 0xFF);
    g_tx[20] = 0x00; g_tx[21] = 0x00;
    g_tx[22] = (unsigned char)ttl;
    g_tx[23] = 1; /* ICMP */
    g_tx[24] = 0; g_tx[25] = 0;
    for (i = 0; i < 4; i++) g_tx[26 + i] = g_local_ip[i];
    for (i = 0; i < 4; i++) g_tx[30 + i] = dst_ip[i];
    csum = inet_csum(g_tx + 14, 20);
    g_tx[24] = (unsigned char)((csum >> 8) & 0xFF);
    g_tx[25] = (unsigned char)(csum & 0xFF);

    /* ICMP Echo Request (16 bytes) */
    g_tx[34] = 8; g_tx[35] = 0;
    g_tx[36] = 0; g_tx[37] = 0;
    g_tx[38] = 0x92; g_tx[39] = 0x01;
    g_tx[40] = (unsigned char)((seq >> 8) & 0xFF);
    g_tx[41] = (unsigned char)(seq & 0xFF);
    for (i = 0; i < 8; i++) g_tx[42 + i] = (unsigned char)('S' + i);
    csum = inet_csum(g_tx + 34, 16);
    g_tx[36] = (unsigned char)((csum >> 8) & 0xFF);
    g_tx[37] = (unsigned char)(csum & 0xFF);

    raw_ne_send(g_tx, 50);
}

static int ensure_net(void)
{
    if (!g_net_ready) {
        if (net92_init() != NET92_OK) {
            set_status("NE2000 init failed at 0x300.");
            return 0;
        }
        net92_get_mac(g_local_mac);
        net92_get_local_ip(g_local_ip);
        g_net_ready = 1;
    }
    return 1;
}

static void run_traceroute(void)
{
    char host[96];
    unsigned char dst_ip[4];
    unsigned char np;
    unsigned long st;
    int ttl;
    int plen;
    int got;
    unsigned char icmp_type;

    if (g_busy) return;
    g_busy = 1;
    g_mode = 0;
    g_hop_cnt = 0;

    if (!ensure_net()) { g_busy = 0; return; }
    GetWindowText(g_hHost, host, sizeof(host));
    if (!host[0]) lstrcpy(host, "1.1.1.1");

    set_status("Resolving target & gateway MAC...");
    if (net92_dns(host, dst_ip) != NET92_OK) {
        set_status("DNS resolution failed.");
        g_busy = 0;
        return;
    }
    if (!resolve_gw_mac()) {
        set_status("ARP for gateway 10.0.2.2 failed.");
        g_busy = 0;
        return;
    }

    for (ttl = 1; ttl <= MAX_HOPS; ttl++) {
        g_hops[g_hop_cnt].ttl = ttl;
        g_hops[g_hop_cnt].got = 0;
        g_hops[g_hop_cnt].reached = 0;
        g_hops[g_hop_cnt].rtt_ms = 0;

        wsprintf(g_near, "Traceroute %d.%d.%d.%d TTL=%d ...",
                 dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3], ttl);
        set_status(g_near);

        np = get_rx_head();
        st = GetTickCount();
        send_icmp_ttl(dst_ip, ttl, (unsigned int)(0x100 + ttl));

        got = 0;
        while ((unsigned long)(GetTickCount() - st) < 900UL) {
            plen = raw_ne_poll(&np);
            if (plen >= 42 && g_rx[12] == 0x08 && g_rx[13] == 0x00 && g_rx[23] == 1) {
                icmp_type = g_rx[34];
                if (icmp_type == 11 || icmp_type == 0) {
                    g_hops[g_hop_cnt].got = 1;
                    g_hops[g_hop_cnt].rtt_ms = (unsigned int)(GetTickCount() - st);
                    g_hops[g_hop_cnt].ip[0] = g_rx[26];
                    g_hops[g_hop_cnt].ip[1] = g_rx[27];
                    g_hops[g_hop_cnt].ip[2] = g_rx[28];
                    g_hops[g_hop_cnt].ip[3] = g_rx[29];
                    if (icmp_type == 0) g_hops[g_hop_cnt].reached = 1;
                    got = 1;
                    break;
                }
            }
            pump_ui();
        }
        g_hop_cnt++;
        InvalidateRect(g_hWnd, NULL, FALSE);
        if (got && g_hops[g_hop_cnt - 1].reached) break;
    }

    wsprintf(g_near, "Traceroute complete (%d hops probed).", g_hop_cnt);
    set_status(g_near);
    wsprintf(g_near, "SCAN92_TRACE_OK HOPS=%d", g_hop_cnt);
    log_line(g_near);
    g_busy = 0;
}

static void run_banner_grab(void)
{
    char host[96];
    char pstr[16];
    unsigned char ip[4];
    unsigned int port;
    NET92_TCP tcp;
    unsigned char buf[256];
    int n;
    int i;
    int j;

    if (g_busy) return;
    g_busy = 1;
    g_mode = 1;
    g_banner_text[0] = 0;

    if (!ensure_net()) { g_busy = 0; return; }
    GetWindowText(g_hHost, host, sizeof(host));
    GetWindowText(g_hPort, pstr, sizeof(pstr));
    port = (unsigned int)atoi(pstr);
    if (port == 0) port = 80;

    wsprintf(g_near, "TCP banner grab %s:%u ...", (LPSTR)(host), port);
    set_status(g_near);

    if (net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, port, 5000) != NET92_OK) {
        lstrcpy(g_banner_text, "Connection failed or refused.");
        set_status(g_banner_text);
        g_busy = 0;
        return;
    }

    if (port == 80 || port == 8080) {
        static const unsigned char hreq[] = "HEAD / HTTP/1.0\r\nHost: localhost\r\n\r\n";
        net92_tcp_send(&tcp, hreq, (unsigned int)sizeof(hreq) - 1);
    }

    n = net92_tcp_recv(&tcp, buf, sizeof(buf) - 1, 3500);
    net92_tcp_close(&tcp);

    if (n > 0) {
        j = 0;
        for (i = 0; i < n && j < (int)sizeof(g_banner_text) - 1; i++) {
            unsigned char b;
            b = buf[i];
            if (b == '\r' || b == '\n' || (b >= 0x20 && b <= 0x7E)) {
                g_banner_text[j++] = (char)b;
            } else {
                g_banner_text[j++] = '.';
            }
        }
        g_banner_text[j] = 0;
        wsprintf(g_near, "Captured %d-byte banner from %s:%u.", n, (LPSTR)(host), port);
        set_status(g_near);
    } else {
        wsprintf(g_banner_text, "Port %u opened cleanly (no unsolicited banner received).", port);
        set_status(g_banner_text);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
    g_busy = 0;
}

static int probe_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int probe_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    pump_ui();
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void run_tls_probe(void)
{
    char host[96];
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    unsigned long t0;
    unsigned long dt;
    int r;
    int cid;

    if (g_busy) return;
    g_busy = 1;
    g_mode = 2;
    g_tls_report[0] = 0;

    if (!ensure_net()) { g_busy = 0; return; }
    GetWindowText(g_hHost, host, sizeof(host));
    if (!host[0]) lstrcpy(host, "en.wikipedia.org");

    wsprintf(g_near, "TLS 1.3 cipher probe %s:443 ...", (LPSTR)(host));
    set_status(g_near);

    if (net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, 443, 6000) != NET92_OK) {
        lstrcpy(g_tls_report, "DNS or TCP:443 connect failed.");
        set_status(g_tls_report);
        g_busy = 0;
        return;
    }

    t0 = GetTickCount();
    tls = NULL;
    r = tls92_connect(&tls, probe_send_cb, probe_recv_cb, &tcp, host);
    dt = (unsigned long)(GetTickCount() - t0);

    if (r == TLS92_OK && tls) {
        cid = tls92_cipher_id(tls);
        wsprintf(g_tls_report,
                 "Host   : %s (%d.%d.%d.%d:443)\r\n"
                 "Result : TLS 1.3 HANDSHAKE OK (%lu ms)\r\n"
                 "Cipher : 0x%04X (%s)\r\n"
                 "KEX    : X25519 (RFC 7748, group 0x001d)\r\n"
                 "Auth   : Server Finished HMAC-SHA256 VERIFIED",
                 (LPSTR)(host), ip[0], ip[1], ip[2], ip[3], dt, cid,
                 (LPSTR)(cid == 0x1303 ? "TLS_CHACHA20_POLY1305_SHA256" : "OTHER"));
        tls92_close(tls);
        wsprintf(g_near, "SCAN92_TLS_OK HOST=%s CIPHER=0x%04X MS=%lu", (LPSTR)(host), cid, dt);
        log_line(g_near);
        set_status("TLS 1.3 cipher probe PASSED!");
    } else {
        wsprintf(g_tls_report,
                 "Host   : %s (%d.%d.%d.%d:443)\r\n"
                 "Result : TLS 1.3 HANDSHAKE FAILED (err=%d, %lu ms)\r\n"
                 "Note   : Server may not support ChaCha20-Poly1305 (0x1303).",
                 (LPSTR)(host), ip[0], ip[1], ip[2], ip[3], r, dt);
        set_status("TLS 1.3 handshake failed.");
    }
    net92_tcp_close(&tcp);
    InvalidateRect(g_hWnd, NULL, FALSE);
    g_busy = 0;
}

static void paint_ui(HDC hdc, const RECT *rc)
{
    HBRUSH hBr;
    RECT bar;
    HFONT hOld;
    int i;
    int y;
    int bw;

    hBr = CreateSolidBrush(RGB(14, 20, 26));
    FillRect(hdc, rc, hBr);
    DeleteObject(hBr);

    bar.left = 0; bar.top = 0; bar.right = rc->right; bar.bottom = 40;
    hBr = CreateSolidBrush(RGB(0, 128, 128));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);

    hOld = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 12, 11, "SCAN92  -  Raw ICMP Traceroute, TCP Banner Grabber & TLS 1.3 Prober", 68);

    SelectObject(hdc, g_hFontFix);
    if (g_mode == 0) {
        SetTextColor(hdc, RGB(110, 245, 200));
        TextOut(hdc, 14, 86, "TTL   IP Address        RTT     Latency Bar", 43);
        y = 108;
        for (i = 0; i < g_hop_cnt && y + 18 < rc->bottom - 30; i++) {
            if (g_hops[i].got) {
                wsprintf(g_near, "%2d    %3d.%3d.%3d.%3d   %3u ms",
                         g_hops[i].ttl,
                         g_hops[i].ip[0], g_hops[i].ip[1], g_hops[i].ip[2], g_hops[i].ip[3],
                         g_hops[i].rtt_ms);
                SetTextColor(hdc, g_hops[i].reached ? RGB(80, 255, 140) : RGB(220, 238, 246));
                TextOut(hdc, 14, y, g_near, lstrlen(g_near));

                bw = (int)(g_hops[i].rtt_ms * 2);
                if (bw < 6) bw = 6;
                if (bw > 260) bw = 260;
                bar.left = 290; bar.top = y + 3; bar.right = 290 + bw; bar.bottom = y + 14;
                hBr = CreateSolidBrush(g_hops[i].reached ? RGB(40, 220, 110) : RGB(0, 180, 220));
                FillRect(hdc, &bar, hBr);
                DeleteObject(hBr);
            } else {
                wsprintf(g_near, "%2d    * * *  (timeout)", g_hops[i].ttl);
                SetTextColor(hdc, RGB(120, 134, 144));
                TextOut(hdc, 14, y, g_near, lstrlen(g_near));
            }
            y += 18;
        }
        if (g_hop_cnt == 0) {
            SetTextColor(hdc, RGB(180, 198, 210));
            TextOut(hdc, 14, 118, "Enter an IP or host and click 'Traceroute' (raw IPv4 TTL=1..20 on NE2000 0x300).", 80);
        }
    } else if (g_mode == 1) {
        RECT bx;
        bx.left = 12; bx.top = 88; bx.right = rc->right - 12; bx.bottom = rc->bottom - 36;
        SetTextColor(hdc, RGB(110, 245, 200));
        TextOut(hdc, 14, 86, "TCP Banner Response:", 20);
        bx.top = 110;
        SetTextColor(hdc, RGB(230, 240, 245));
        DrawText(hdc, g_banner_text, lstrlen(g_banner_text), &bx, DT_LEFT | DT_WORDBREAK);
    } else {
        RECT bx;
        bx.left = 14; bx.top = 112; bx.right = rc->right - 14; bx.bottom = rc->bottom - 36;
        SetTextColor(hdc, RGB(110, 245, 200));
        TextOut(hdc, 14, 86, "TLS 1.3 Cipher Suite Probe:", 27);
        SetTextColor(hdc, RGB(255, 232, 140));
        DrawText(hdc, g_tls_report, lstrlen(g_tls_report), &bx, DT_LEFT | DT_WORDBREAK);
    }

    SelectObject(hdc, g_hFontUI);
    bar.left = 0; bar.top = rc->bottom - 24; bar.right = rc->right; bar.bottom = rc->bottom;
    hBr = CreateSolidBrush(RGB(28, 42, 52));
    FillRect(hdc, &bar, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(220, 235, 240));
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

        g_hHost = CreateWindow("EDIT", "en.wikipedia.org",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                               10, 48, 220, 24, hWnd, (HMENU)ID_HOST, g_hInst, NULL);
        g_hPort = CreateWindow("EDIT", "80",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                               236, 48, 52, 24, hWnd, (HMENU)ID_PORT, g_hInst, NULL);
        CreateWindow("BUTTON", "Traceroute", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     296, 47, 96, 26, hWnd, (HMENU)ID_TRACE, g_hInst, NULL);
        CreateWindow("BUTTON", "TCP Banner", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     398, 47, 96, 26, hWnd, (HMENU)ID_BANNER, g_hInst, NULL);
        CreateWindow("BUTTON", "TLS 1.3 Probe", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     500, 47, 114, 26, hWnd, (HMENU)ID_TLSPROBE, g_hInst, NULL);

        set_status("Ready. NE2000 0x300 raw ICMP traceroute + TCP banner + TLS 1.3 cipher probe.");
        if (g_auto_mode) SetTimer(hWnd, 1, 250, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == 1) {
            KillTimer(hWnd, 1);
            run_tls_probe();
            if (g_auto_mode) PostMessage(hWnd, WM_CLOSE, 0, 0L);
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_TRACE:    run_traceroute(); break;
        case ID_BANNER:   run_banner_grab(); break;
        case ID_TLSPROBE: run_tls_probe(); break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_ui(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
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
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "Scan92Wnd";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("Scan92Wnd", "SCAN92 - Traceroute, Banner & TLS 1.3 Prober",
                        WS_OVERLAPPEDWINDOW,
                        50, 34, 736, 510,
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
