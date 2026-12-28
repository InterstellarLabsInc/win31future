/*
 * NTP92.EXE - Atomic NTPv4 (RFC 5905 UDP/123) Clock Sync for Windows 3.1 (1992)
 *
 * Target: Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp), pure ANSI C89.
 * Uses net92_init/net92_dns/net92_get_mac/net92_get_local_ip (read-only),
 * plus self-contained raw ARP + IPv4 + UDP/123 over NE2000 0x300 (zero edits
 * to net92.c!).
 *
 * Features:
 *   - Sends authentic 48-byte RFC 5905 NTPv4 client packet (LI=0, VN=4, Mode=3)
 *   - Presets: time.google.com, pool.ntp.org, time.cloudflare.com
 *   - Parses Stratum, RefID, Leap, Precision, Root Delay, T1/T2/T3/T4 timestamps
 *   - Computes RTT delay & signed offset using safe 32-bit math (no 64-bit ints)
 *   - Live analog dial + retro digital DOS Local vs NTP Atomic UTC readout
 *   - Optional UTC offset selector + confirmed DOS RTC sync (INT 21h AH=2Bh/2Dh)
 */

#include <windows.h>
#include <conio.h>
#include <dos.h>
#include <string.h>
#include "net92.h"

#define ID_SERVER     301
#define ID_SYNC       302
#define ID_SET_RTC    303
#define ID_PRE_GOOG   304
#define ID_PRE_POOL   305
#define ID_PRE_CF     306
#define ID_TZ         307
#define ID_TIMER_CLK  3

/* NE2000 DP8390 registers (polling only, word-mode DMA matching net92.c) */
#define NE_BASE       0x300
#define NE_CMD        (NE_BASE + 0x00)
#define NE_BNRY       (NE_BASE + 0x03)
#define NE_TPSR       (NE_BASE + 0x04)
#define NE_TBCR0      (NE_BASE + 0x05)
#define NE_TBCR1      (NE_BASE + 0x06)
#define NE_ISR        (NE_BASE + 0x07)
#define NE_RSAR0      (NE_BASE + 0x08)
#define NE_RSAR1      (NE_BASE + 0x09)
#define NE_RBCR0      (NE_BASE + 0x0A)
#define NE_RBCR1      (NE_BASE + 0x0B)
#define NE_DATA       (NE_BASE + 0x10)
#define NE_CURR       (NE_BASE + 0x07)

#define NE_TX_PAGE    0x40
#define NE_RX_START   0x4C
#define NE_RX_STOP    0x80

#define ETH_TYPE_IP   0x0800
#define ETH_TYPE_ARP  0x0806
#define IP_PROTO_UDP  17
#define NTP_PORT      123
#define NTP_EPOCH_D   2208988800UL

typedef struct {
    int year;
    int month;
    int day;
    int hour;
    int min;
    int sec;
    unsigned int ms;
} DT_INFO;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hServer;
static HWND      g_hTz;
static HWND      g_hBtnSync;
static HWND      g_hBtnRtc;
static HFONT     g_hFontUI;
static HFONT     g_hFontMono;

static int       g_net_init = 0;
static int       g_synced = 0;
static int       g_tz_hours = 0;
static unsigned char g_local_mac[6];
static unsigned char g_local_ip[4];
static unsigned char g_gw_ip[4] = { 10, 0, 2, 2 };
static unsigned char g_gw_mac[6];
static int       g_gw_arp_ok = 0;
static unsigned char g_rx[512];
static unsigned char g_tx[128];
static unsigned char g_next_pkt = NE_RX_START + 1;

/* Last NTP response metadata */
static char          g_srv_name[80] = "time.google.com";
static unsigned char g_srv_ip[4];
static unsigned int  g_stratum = 0;
static unsigned int  g_leap = 0;
static unsigned int  g_version = 4;
static int           g_precision = 0;
static char          g_refid[24] = "----";
static unsigned long g_ntp_unix_sec = 0UL;
static unsigned int  g_ntp_ms = 0U;
static DWORD         g_sync_tick = 0UL;
static long          g_offset_sec = 0L;
static long          g_offset_ms = 0L;
static int           g_offset_large = 0;
static unsigned long g_rtt_ms = 0UL;
static char          g_status[128] = "Ready - Click Sync NTP to query UDP/123";

/* Fixed-point sin/cos table (60 entries, scaled by 100) for analog clock dial */
static const int g_sin60[60] = {
      0,  10,  21,  31,  41,  50,  59,  67,  74,  81,
     87,  91,  95,  98,  99, 100,  99,  98,  95,  91,
     87,  81,  74,  67,  59,  50,  41,  31,  21,  10,
      0, -10, -21, -31, -41, -50, -59, -67, -74, -81,
    -87, -91, -95, -98, -99,-100, -99, -98, -95, -91,
    -87, -81, -74, -67, -59, -50, -41, -31, -21, -10
};

static int dial_sin(int s) { return g_sin60[((s % 60) + 60) % 60]; }
static int dial_cos(int s) { return -g_sin60[((s + 15) % 60 + 60) % 60]; }

static unsigned int rd16(const unsigned char *p)
{
    return ((unsigned int)p[0] << 8) | (unsigned int)p[1];
}

static unsigned long rd32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) |
           ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8)  |
           ((unsigned long)p[3]);
}

static void wr16(unsigned char *p, unsigned int v)
{
    p[0] = (unsigned char)((v >> 8) & 0xFF);
    p[1] = (unsigned char)(v & 0xFF);
}

static void wr32(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)((v >> 24) & 0xFF);
    p[1] = (unsigned char)((v >> 16) & 0xFF);
    p[2] = (unsigned char)((v >> 8) & 0xFF);
    p[3] = (unsigned char)(v & 0xFF);
}

static unsigned int inet_csum(const unsigned char *buf, unsigned int len)
{
    unsigned long sum;
    unsigned int i;
    sum = 0UL;
    i = 0;
    while (i + 1 < len) {
        sum += ((unsigned long)buf[i] << 8) | (unsigned long)buf[i + 1];
        i += 2;
    }
    if (i < len) sum += ((unsigned long)buf[i] << 8);
    while (sum >> 16) sum = (sum & 0xFFFFUL) + (sum >> 16);
    return (unsigned int)((~sum) & 0xFFFFU);
}

/* ---------------- Self-contained NE2000 helpers ---------------- */

static void ne_io_delay(unsigned int n)
{
    unsigned int i;
    for (i = 0; i < n; i++) (void)inp(0x80);
}

static void ne_dma_read(unsigned int addr, unsigned char *dst, unsigned int len)
{
    unsigned int count;
    unsigned int i;
    unsigned int w;
    if (len == 0) return;
    count = (len + 1U) & ~1U;
    outp(NE_CMD, 0x22);
    outp(NE_ISR, 0x40);
    outp(NE_RBCR0, (unsigned char)(count & 0xFF));
    outp(NE_RBCR1, (unsigned char)((count >> 8) & 0xFF));
    outp(NE_RSAR0, (unsigned char)(addr & 0xFF));
    outp(NE_RSAR1, (unsigned char)((addr >> 8) & 0xFF));
    outp(NE_CMD, 0x0A);
    for (i = 0; i < count; i += 2) {
        w = inpw(NE_DATA);
        if (i < len) dst[i] = (unsigned char)(w & 0xFF);
        if (i + 1 < len) dst[i + 1] = (unsigned char)((w >> 8) & 0xFF);
    }
    outp(NE_CMD, 0x22);
    outp(NE_ISR, 0x40);
}

static void ne_dma_write(unsigned int addr, const unsigned char *src, unsigned int len)
{
    unsigned int count;
    unsigned int i;
    unsigned int w;
    DWORD t0;
    if (len == 0) return;
    count = (len + 1U) & ~1U;
    outp(NE_CMD, 0x22);
    outp(NE_ISR, 0x40);
    outp(NE_RBCR0, (unsigned char)(count & 0xFF));
    outp(NE_RBCR1, (unsigned char)((count >> 8) & 0xFF));
    outp(NE_RSAR0, (unsigned char)(addr & 0xFF));
    outp(NE_RSAR1, (unsigned char)((addr >> 8) & 0xFF));
    outp(NE_CMD, 0x12);
    for (i = 0; i < count; i += 2) {
        w = (unsigned int)src[i];
        if (i + 1 < len) w |= ((unsigned int)src[i + 1] << 8);
        outpw(NE_DATA, w);
    }
    t0 = GetTickCount();
    while (((inp(NE_ISR) & 0x40) == 0) && ((unsigned long)(GetTickCount() - t0) < 80UL)) {
        ne_io_delay(1);
    }
    outp(NE_ISR, 0x40);
    outp(NE_CMD, 0x22);
}

static void ne_send(const unsigned char *frame, unsigned int len)
{
    unsigned int tx_len;
    DWORD t0;
    tx_len = (len < 60U) ? 60U : len;
    if (tx_len > sizeof(g_tx)) return;
    t0 = GetTickCount();
    while (((inp(NE_CMD) & 0x04) != 0) && ((unsigned long)(GetTickCount() - t0) < 150UL)) {
        ne_io_delay(2);
    }
    outp(NE_ISR, 0x02);
    ne_dma_write(((unsigned int)NE_TX_PAGE) << 8, frame, tx_len);
    outp(NE_CMD, 0x22);
    outp(NE_TPSR, NE_TX_PAGE);
    outp(NE_TBCR0, (unsigned char)(tx_len & 0xFF));
    outp(NE_TBCR1, (unsigned char)((tx_len >> 8) & 0xFF));
    outp(NE_CMD, 0x26);
    t0 = GetTickCount();
    while (((inp(NE_CMD) & 0x04) != 0) && ((unsigned long)(GetTickCount() - t0) < 200UL)) {
        ne_io_delay(1);
    }
    outp(NE_ISR, 0x02);
}

static void ne_sync_ring_head(void)
{
    outp(NE_CMD, 0x62);
    g_next_pkt = (unsigned char)inp(NE_CURR);
    outp(NE_CMD, 0x22);
}

static int ne_poll(void)
{
    unsigned char curr;
    unsigned char hdr[4];
    unsigned char next_pkt;
    unsigned int raw_len;
    unsigned int pkt_len;
    unsigned int start_addr;
    unsigned int stop_addr;
    unsigned int first_len;
    unsigned int bnry;

    outp(NE_CMD, 0x62);
    curr = (unsigned char)inp(NE_CURR);
    outp(NE_CMD, 0x22);
    if (curr == g_next_pkt) return 0;

    ne_dma_read(((unsigned int)g_next_pkt) << 8, hdr, 4);
    next_pkt = hdr[1];
    raw_len = (unsigned int)hdr[2] | ((unsigned int)hdr[3] << 8);
    if (next_pkt < NE_RX_START || next_pkt >= NE_RX_STOP ||
        (hdr[0] & 0x01) == 0 || raw_len < 18U || raw_len > 1540U) {
        g_next_pkt = curr;
        bnry = (curr == NE_RX_START) ? (NE_RX_STOP - 1) : (curr - 1);
        outp(NE_BNRY, (unsigned char)bnry);
        outp(NE_ISR, 0x01);
        return 0;
    }

    pkt_len = raw_len - 4U;
    if (pkt_len > sizeof(g_rx)) pkt_len = (unsigned int)sizeof(g_rx);
    start_addr = (((unsigned int)g_next_pkt) << 8) + 4U;
    stop_addr = ((unsigned int)NE_RX_STOP) << 8;
    if (start_addr + pkt_len <= stop_addr) {
        ne_dma_read(start_addr, g_rx, pkt_len);
    } else {
        first_len = stop_addr - start_addr;
        ne_dma_read(start_addr, g_rx, first_len);
        ne_dma_read(((unsigned int)NE_RX_START) << 8, g_rx + first_len, pkt_len - first_len);
    }

    g_next_pkt = next_pkt;
    bnry = (next_pkt == NE_RX_START) ? (NE_RX_STOP - 1) : (next_pkt - 1);
    outp(NE_BNRY, (unsigned char)bnry);
    outp(NE_ISR, 0x01);
    return (int)pkt_len;
}

static int resolve_gw_arp(void)
{
    int i;
    DWORD t0;
    int len;

    if (g_gw_arp_ok) return 1;
    memset(g_tx, 0, sizeof(g_tx));
    for (i = 0; i < 6; i++) g_tx[i] = 0xFF;
    for (i = 0; i < 6; i++) g_tx[6 + i] = g_local_mac[i];
    wr16(g_tx + 12, ETH_TYPE_ARP);
    wr16(g_tx + 14, 1); /* HTYPE Ethernet */
    wr16(g_tx + 16, ETH_TYPE_IP);
    g_tx[18] = 6; g_tx[19] = 4;
    wr16(g_tx + 20, 1); /* Request */
    for (i = 0; i < 6; i++) g_tx[22 + i] = g_local_mac[i];
    for (i = 0; i < 4; i++) g_tx[28 + i] = g_local_ip[i];
    for (i = 0; i < 4; i++) g_tx[38 + i] = g_gw_ip[i];

    ne_sync_ring_head();
    ne_send(g_tx, 42);

    t0 = GetTickCount();
    while ((unsigned long)(GetTickCount() - t0) < 1500UL) {
        len = ne_poll();
        if (len >= 42 && rd16(g_rx + 12) == ETH_TYPE_ARP &&
            rd16(g_rx + 20) == 2 &&
            g_rx[28] == g_gw_ip[0] && g_rx[29] == g_gw_ip[1] &&
            g_rx[30] == g_gw_ip[2] && g_rx[31] == g_gw_ip[3]) {
            for (i = 0; i < 6; i++) g_gw_mac[i] = g_rx[22 + i];
            g_gw_arp_ok = 1;
            return 1;
        }
        ne_io_delay(16);
    }
    return 0;
}

/* ---------------- Date/Time & NTP Epoch Conversion ---------------- */

static int is_leap(int y)
{
    return ((y % 4 == 0) && (y % 100 != 0)) || (y % 400 == 0);
}

static const unsigned char g_mdays[12] = {
    31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
};

static unsigned long dt_to_unix(const DT_INFO *dt)
{
    unsigned long days;
    int y, m;
    days = 0UL;
    for (y = 1970; y < dt->year; y++) {
        days += is_leap(y) ? 366UL : 365UL;
    }
    for (m = 1; m < dt->month; m++) {
        days += (unsigned long)g_mdays[m - 1];
        if (m == 2 && is_leap(dt->year)) days += 1UL;
    }
    days += (unsigned long)(dt->day - 1);
    return days * 86400UL +
           (unsigned long)dt->hour * 3600UL +
           (unsigned long)dt->min * 60UL +
           (unsigned long)dt->sec;
}

static void unix_to_dt(unsigned long sec, DT_INFO *dt)
{
    unsigned long days;
    unsigned long rem;
    unsigned long yd;
    int y, m, md;

    days = sec / 86400UL;
    rem = sec % 86400UL;
    dt->hour = (int)(rem / 3600UL);
    rem %= 3600UL;
    dt->min = (int)(rem / 60UL);
    dt->sec = (int)(rem % 60UL);
    dt->ms = 0U;

    y = 1970;
    for (;;) {
        yd = is_leap(y) ? 366UL : 365UL;
        if (days < yd) break;
        days -= yd;
        y++;
    }
    dt->year = y;
    for (m = 1; m <= 12; m++) {
        md = (int)g_mdays[m - 1];
        if (m == 2 && is_leap(y)) md++;
        if (days < (unsigned long)md) break;
        days -= (unsigned long)md;
    }
    dt->month = m;
    dt->day = (int)days + 1;
}

static void get_dos_dt(DT_INFO *dt)
{
    union REGS r;
    r.h.ah = 0x2A;
    intdos(&r, &r);
    dt->year = (int)r.x.cx;
    dt->month = (int)r.h.dh;
    dt->day = (int)r.h.dl;

    r.h.ah = 0x2C;
    intdos(&r, &r);
    dt->hour = (int)r.h.ch;
    dt->min = (int)r.h.cl;
    dt->sec = (int)r.h.dh;
    dt->ms = (unsigned int)r.h.dl * 10U;
}

static int set_dos_dt(const DT_INFO *dt)
{
    union REGS r;
    r.h.ah = 0x2B;
    r.x.cx = (unsigned int)dt->year;
    r.h.dh = (unsigned char)dt->month;
    r.h.dl = (unsigned char)dt->day;
    intdos(&r, &r);
    if (r.h.al != 0) return 0;

    r.h.ah = 0x2D;
    r.h.ch = (unsigned char)dt->hour;
    r.h.cl = (unsigned char)dt->min;
    r.h.dh = (unsigned char)dt->sec;
    r.h.dl = (unsigned char)(dt->ms / 10U);
    intdos(&r, &r);
    return (r.h.al == 0);
}

static unsigned int ntp_frac_to_ms(unsigned long frac)
{
    unsigned long hi;
    hi = (frac >> 16) & 0xFFFFUL;
    return (unsigned int)((hi * 1000UL) >> 16);
}

static unsigned long ms_to_ntp_frac(unsigned int ms)
{
    return (((unsigned long)ms * 65536UL) / 1000UL) << 16;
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

static void do_ntp_sync(void)
{
    unsigned int sport;
    unsigned char pkt[48];
    DT_INFO dt1, dt4;
    unsigned long t1_sec, t2_sec, t3_sec, t4_sec;
    unsigned int t1_ms, t2_ms, t3_ms, t4_ms;
    DWORD tick0, tick1;
    int i, len, got;
    unsigned int ip_cs;
    char sbuf[128];

    GetWindowText(g_hServer, g_srv_name, sizeof(g_srv_name));
    if (g_srv_name[0] == '\0') {
        set_status("Enter an NTP server hostname or IP.");
        return;
    }

    EnableWindow(g_hBtnSync, FALSE);
    if (!g_net_init) {
        set_status("Initializing NE2000 at 0x300...");
        pump_ui();
        if (net92_init() != NET92_OK) {
            wsprintf(sbuf, "NE2000 error: %s", net92_last_err());
            set_status(sbuf);
            goto done;
        }
        (void)net92_get_mac(g_local_mac);
        (void)net92_get_local_ip(g_local_ip);
        g_net_init = 1;
    }

    wsprintf(sbuf, "Resolving %s...", g_srv_name);
    set_status(sbuf);
    pump_ui();
    if (net92_dns(g_srv_name, g_srv_ip) != NET92_OK) {
        wsprintf(sbuf, "DNS failed: %s", net92_last_err());
        set_status(sbuf);
        goto done;
    }

    set_status("Resolving gateway ARP (10.0.2.2)...");
    pump_ui();
    if (!resolve_gw_arp()) {
        set_status("ARP failed for gateway 10.0.2.2");
        goto done;
    }

    /* Build 48-byte RFC 5905 NTPv4 client request */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x23; /* LI=0, VN=4, Mode=3 (Client) */

    get_dos_dt(&dt1);
    t1_sec = dt_to_unix(&dt1);
    t1_ms = dt1.ms;
    wr32(pkt + 40, t1_sec + NTP_EPOCH_D);
    wr32(pkt + 44, ms_to_ntp_frac(t1_ms));

    sport = (unsigned int)(50123U + ((unsigned int)GetTickCount() & 0x03FFU));

    /* Wrap in Ethernet + IPv4 + UDP/123 */
    memset(g_tx, 0, sizeof(g_tx));
    for (i = 0; i < 6; i++) g_tx[i] = g_gw_mac[i];
    for (i = 0; i < 6; i++) g_tx[6 + i] = g_local_mac[i];
    wr16(g_tx + 12, ETH_TYPE_IP);

    /* IPv4 header (20 bytes at offset 14) */
    g_tx[14] = 0x45;
    g_tx[15] = 0x00;
    wr16(g_tx + 16, 20U + 8U + 48U);
    wr16(g_tx + 18, 0x1992);
    wr16(g_tx + 20, 0x0000);
    g_tx[22] = 64;
    g_tx[23] = IP_PROTO_UDP;
    wr16(g_tx + 24, 0);
    for (i = 0; i < 4; i++) g_tx[26 + i] = g_local_ip[i];
    for (i = 0; i < 4; i++) g_tx[30 + i] = g_srv_ip[i];
    ip_cs = inet_csum(g_tx + 14, 20);
    wr16(g_tx + 24, ip_cs);

    /* UDP header (8 bytes at offset 34) */
    wr16(g_tx + 34, sport);
    wr16(g_tx + 36, NTP_PORT);
    wr16(g_tx + 38, 8U + 48U);
    wr16(g_tx + 40, 0); /* IPv4 UDP checksum optional (0) */

    /* Payload (48 bytes at offset 42) */
    memcpy(g_tx + 42, pkt, 48);

    wsprintf(sbuf, "Querying NTP UDP/123 -> %u.%u.%u.%u...",
             g_srv_ip[0], g_srv_ip[1], g_srv_ip[2], g_srv_ip[3]);
    set_status(sbuf);
    pump_ui();

    ne_sync_ring_head();
    tick0 = GetTickCount();
    ne_send(g_tx, 90U);

    got = 0;
    while ((unsigned long)(GetTickCount() - tick0) < 3000UL) {
        len = ne_poll();
        if (len >= 90 &&
            rd16(g_rx + 12) == ETH_TYPE_IP &&
            g_rx[23] == IP_PROTO_UDP &&
            rd16(g_rx + 34) == NTP_PORT &&
            rd16(g_rx + 36) == sport) {
            got = 1;
            break;
        }
        ne_io_delay(12);
    }

    if (!got) {
        set_status("NTP timeout (no UDP/123 reply within 3000 ms)");
        goto done;
    }

    tick1 = GetTickCount();
    get_dos_dt(&dt4);
    t4_sec = dt_to_unix(&dt4);
    t4_ms = dt4.ms;

    memcpy(pkt, g_rx + 42, 48);
    g_leap = (unsigned int)((pkt[0] >> 6) & 0x03);
    g_version = (unsigned int)((pkt[0] >> 3) & 0x07);
    g_stratum = (unsigned int)pkt[1];
    g_precision = (int)((signed char)pkt[3]);

    if (g_stratum <= 1U) {
        for (i = 0; i < 4; i++) {
            unsigned char ch = pkt[12 + i];
            g_refid[i] = (ch >= 32 && ch <= 126) ? (char)ch : ' ';
        }
        g_refid[4] = '\0';
    } else {
        wsprintf(g_refid, "%u.%u.%u.%u", pkt[12], pkt[13], pkt[14], pkt[15]);
    }

    t2_sec = rd32(pkt + 32) - NTP_EPOCH_D;
    t2_ms  = ntp_frac_to_ms(rd32(pkt + 36));
    t3_sec = rd32(pkt + 40) - NTP_EPOCH_D;
    t3_ms  = ntp_frac_to_ms(rd32(pkt + 44));

    g_rtt_ms = (unsigned long)(tick1 - tick0);
    g_ntp_unix_sec = t3_sec;
    g_ntp_ms = t3_ms;
    g_sync_tick = tick1;

    /* Safe 32-bit offset computation */
    {
        long ds1 = (long)(t2_sec - t1_sec);
        long ds2 = (long)(t3_sec - t4_sec);
        long sum_s = ds1 + ds2;
        if (sum_s > 1800000L || sum_s < -1800000L) {
            g_offset_large = 1;
            g_offset_sec = sum_s / 2L;
            g_offset_ms = 0L;
        } else {
            long dm = ((long)t2_ms - (long)t1_ms) + ((long)t3_ms - (long)t4_ms);
            g_offset_large = 0;
            g_offset_sec = sum_s / 2L;
            g_offset_ms = sum_s * 500L + dm / 2L;
        }
    }

    g_synced = 1;
    EnableWindow(g_hBtnRtc, TRUE);
    wsprintf(sbuf, "Synced! Stratum %u (%s) | RTT %lu ms | %s",
             g_stratum, g_refid, g_rtt_ms, g_srv_name);
    set_status(sbuf);

done:
    EnableWindow(g_hBtnSync, TRUE);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static unsigned long current_ntp_utc(unsigned int *out_ms)
{
    unsigned long elapsed;
    unsigned long total_ms;
    if (!g_synced) return 0UL;
    elapsed = (unsigned long)(GetTickCount() - g_sync_tick);
    total_ms = elapsed + (unsigned long)g_ntp_ms;
    if (out_ms) *out_ms = (unsigned int)(total_ms % 1000UL);
    return g_ntp_unix_sec + (total_ms / 1000UL);
}

static void do_set_rtc(void)
{
    unsigned long utc;
    unsigned long adj;
    unsigned int ms;
    DT_INFO dt;
    char msg[220];

    if (!g_synced) {
        set_status("Sync NTP first before updating DOS RTC.");
        return;
    }

    utc = current_ntp_utc(&ms);
    adj = utc + (unsigned long)((long)g_tz_hours * 3600L);
    unix_to_dt(adj, &dt);
    dt.ms = ms;

    wsprintf(msg,
        "Update DOS Real-Time Clock (INT 21h AH=2Bh/2Dh) to:\r\n\r\n"
        "%04d-%02d-%02d  %02d:%02d:%02d  (UTC%s%d)\r\n\r\nProceed?",
        dt.year, dt.month, dt.day, dt.hour, dt.min, dt.sec,
        (g_tz_hours >= 0) ? "+" : "", g_tz_hours);

    if (MessageBox(g_hWnd, msg, "Confirm DOS RTC Sync", MB_YESNO | MB_ICONQUESTION) == IDYES) {
        if (set_dos_dt(&dt)) {
            g_offset_sec = 0L;
            g_offset_ms = 0L;
            g_offset_large = 0;
            set_status("DOS RTC updated via INT 21h AH=2Bh/2Dh.");
        } else {
            set_status("DOS rejected date/time update.");
        }
    }
}

static void draw_clock_ui(HDC hdc, int w, int h)
{
    HDC mem;
    HBITMAP bmp, oldBmp;
    HBRUSH brBg, brPanel, brDial, brBar;
    HPEN penFrame, penTick, penH, penM, penS, oldPen;
    HFONT oldFont;
    RECT rc;
    DT_INFO dos_dt, ntp_dt;
    unsigned long utc;
    unsigned int ms;
    int cx, cy, r;
    int i, tx1, ty1, tx2, ty2;
    int hpos, mpos, spos;
    char buf[128];

    mem = CreateCompatibleDC(hdc);
    bmp = CreateCompatibleBitmap(hdc, w, h);
    oldBmp = (HBITMAP)SelectObject(mem, bmp);

    brBg = CreateSolidBrush(RGB(192, 192, 192));
    rc.left = 0; rc.top = 0; rc.right = w; rc.bottom = h;
    FillRect(mem, &rc, brBg);
    DeleteObject(brBg);

    oldFont = (HFONT)SelectObject(mem, g_hFontUI);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(0, 0, 0));
    TextOut(mem, 10, 14, "NTP Host:", 9);
    TextOut(mem, 10, 42, "Presets:", 8);
    TextOut(mem, 304, 42, "TZ:", 3);

    /* Dark atomic observatory instrument panel */
    brPanel = CreateSolidBrush(RGB(12, 20, 28));
    rc.left = 10; rc.top = 68; rc.right = w - 10; rc.bottom = h - 30;
    FillRect(mem, &rc, brPanel);
    DeleteObject(brPanel);

    penFrame = CreatePen(PS_SOLID, 1, RGB(64, 110, 140));
    oldPen = (HPEN)SelectObject(mem, penFrame);
    SelectObject(mem, GetStockObject(NULL_BRUSH));
    Rectangle(mem, 10, 68, w - 10, h - 30);
    SelectObject(mem, oldPen);
    DeleteObject(penFrame);

    get_dos_dt(&dos_dt);
    if (g_synced) {
        utc = current_ntp_utc(&ms);
        unix_to_dt(utc, &ntp_dt);
        ntp_dt.ms = ms;
    } else {
        ntp_dt = dos_dt;
    }

    /* Analog clock dial on left */
    cx = 102;
    cy = 166;
    r = 76;
    brDial = CreateSolidBrush(RGB(18, 32, 46));
    oldPen = (HPEN)SelectObject(mem, CreatePen(PS_SOLID, 2, RGB(72, 180, 220)));
    SelectObject(mem, brDial);
    Ellipse(mem, cx - r, cy - r, cx + r, cy + r);
    DeleteObject(SelectObject(mem, oldPen));
    DeleteObject(brDial);

    penTick = CreatePen(PS_SOLID, 2, RGB(120, 220, 255));
    oldPen = (HPEN)SelectObject(mem, penTick);
    for (i = 0; i < 60; i += 5) {
        int ri = (i % 15 == 0) ? (r - 12) : (r - 7);
        tx1 = cx + (dial_sin(i) * ri) / 100;
        ty1 = cy + (dial_cos(i) * ri) / 100;
        tx2 = cx + (dial_sin(i) * (r - 2)) / 100;
        ty2 = cy + (dial_cos(i) * (r - 2)) / 100;
        MoveTo(mem, tx1, ty1);
        LineTo(mem, tx2, ty2);
    }
    SelectObject(mem, oldPen);
    DeleteObject(penTick);

    hpos = ((ntp_dt.hour % 12) * 5) + (ntp_dt.min / 12);
    mpos = ntp_dt.min;
    spos = ntp_dt.sec;

    penH = CreatePen(PS_SOLID, 4, RGB(230, 245, 255));
    oldPen = (HPEN)SelectObject(mem, penH);
    MoveTo(mem, cx, cy);
    LineTo(mem, cx + (dial_sin(hpos) * 40) / 100, cy + (dial_cos(hpos) * 40) / 100);
    SelectObject(mem, oldPen);
    DeleteObject(penH);

    penM = CreatePen(PS_SOLID, 2, RGB(100, 255, 175));
    oldPen = (HPEN)SelectObject(mem, penM);
    MoveTo(mem, cx, cy);
    LineTo(mem, cx + (dial_sin(mpos) * 58) / 100, cy + (dial_cos(mpos) * 58) / 100);
    SelectObject(mem, oldPen);
    DeleteObject(penM);

    penS = CreatePen(PS_SOLID, 1, RGB(255, 110, 96));
    oldPen = (HPEN)SelectObject(mem, penS);
    MoveTo(mem, cx, cy);
    LineTo(mem, cx + (dial_sin(spos) * 66) / 100, cy + (dial_cos(spos) * 66) / 100);
    SelectObject(mem, oldPen);
    DeleteObject(penS);

    /* Digital telemetry on right */
    SelectObject(mem, g_hFontMono);
    SetTextColor(mem, g_synced ? RGB(88, 255, 168) : RGB(180, 195, 210));
    wsprintf(buf, "NTP UTC : %04d-%02d-%02d  %02d:%02d:%02d.%03u",
             ntp_dt.year, ntp_dt.month, ntp_dt.day,
             ntp_dt.hour, ntp_dt.min, ntp_dt.sec, ntp_dt.ms);
    TextOut(mem, 200, 88, buf, lstrlen(buf));

    SetTextColor(mem, RGB(255, 215, 110));
    wsprintf(buf, "DOS RTC : %04d-%02d-%02d  %02d:%02d:%02d.%03u",
             dos_dt.year, dos_dt.month, dos_dt.day,
             dos_dt.hour, dos_dt.min, dos_dt.sec, dos_dt.ms);
    TextOut(mem, 200, 114, buf, lstrlen(buf));

    SetTextColor(mem, RGB(150, 215, 255));
    if (g_synced) {
        wsprintf(buf, "STRATUM : %u   REFID: %s   VN:%u  LI:%u",
                 g_stratum, g_refid, g_version, g_leap);
        TextOut(mem, 200, 146, buf, lstrlen(buf));

        wsprintf(buf, "SERVER  : %u.%u.%u.%u:123  RTT: %lu ms",
                 g_srv_ip[0], g_srv_ip[1], g_srv_ip[2], g_srv_ip[3], g_rtt_ms);
        TextOut(mem, 200, 168, buf, lstrlen(buf));

        if (g_offset_large) {
            wsprintf(buf, "OFFSET  : %ld sec (large skew)", g_offset_sec);
        } else {
            wsprintf(buf, "OFFSET  : %s%ld ms  (prec 2^%d s)",
                     (g_offset_ms >= 0L) ? "+" : "", g_offset_ms, g_precision);
        }
        TextOut(mem, 200, 190, buf, lstrlen(buf));
    } else {
        TextOut(mem, 200, 146, "STRATUM : -- (not synced yet)", 29);
        TextOut(mem, 200, 168, "PROTOCOL: RFC 5905 NTPv4 48-byte UDP/123", 40);
        TextOut(mem, 200, 190, "OFFSET  : Click Sync NTP above", 30);
    }

    /* Visual offset meter bar */
    rc.left = 200; rc.top = 222; rc.right = w - 30; rc.bottom = 240;
    brBar = CreateSolidBrush(RGB(28, 44, 62));
    FillRect(mem, &rc, brBar);
    DeleteObject(brBar);

    {
        int mid = (rc.left + rc.right) / 2;
        int half = (rc.right - rc.left) / 2 - 4;
        int off_px = 0;
        if (g_synced) {
            if (g_offset_large) {
                off_px = (g_offset_sec >= 0) ? half : -half;
            } else {
                long v = g_offset_ms / 10L;
                if (v > half) v = half;
                if (v < -half) v = -half;
                off_px = (int)v;
            }
            brBar = CreateSolidBrush((off_px == 0) ? RGB(64, 255, 140) : RGB(255, 190, 72));
            if (off_px >= 0) {
                rc.left = mid; rc.right = mid + off_px + 2;
            } else {
                rc.left = mid + off_px - 2; rc.right = mid;
            }
            rc.top = 224; rc.bottom = 238;
            FillRect(mem, &rc, brBar);
            DeleteObject(brBar);
        }
        brBar = CreateSolidBrush(RGB(220, 240, 255));
        rc.left = mid - 1; rc.right = mid + 1; rc.top = 220; rc.bottom = 242;
        FillRect(mem, &rc, brBar);
        DeleteObject(brBar);
    }

    SelectObject(mem, g_hFontUI);
    SetTextColor(mem, RGB(140, 170, 195));
    TextOut(mem, 200, 246, "Offset scale: -500ms .. 0 .. +500ms (clamped)", 45);
    TextOut(mem, 44, 250, g_synced ? "NTP ATOMIC DIAL" : "LOCAL DOS DIAL",
            g_synced ? 15 : 14);

    SetTextColor(mem, RGB(0, 0, 0));
    TextOut(mem, 12, h - 22, g_status, lstrlen(g_status));

    SelectObject(mem, oldFont);
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

LONG FAR PASCAL WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    int sel;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(ANSI_VAR_FONT);
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        g_hServer = CreateWindow("EDIT", "time.google.com",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            72, 10, 250, 22, hWnd, (HMENU)ID_SERVER, g_hInst, NULL);
        SendMessage(g_hServer, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hBtnSync = CreateWindow("BUTTON", "Sync NTP",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            330, 9, 86, 24, hWnd, (HMENU)ID_SYNC, g_hInst, NULL);
        SendMessage(g_hBtnSync, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hBtnRtc = CreateWindow("BUTTON", "Sync DOS RTC",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_DISABLED,
            422, 9, 104, 24, hWnd, (HMENU)ID_SET_RTC, g_hInst, NULL);
        SendMessage(g_hBtnRtc, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        CreateWindow("BUTTON", "Google",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            72, 38, 62, 22, hWnd, (HMENU)ID_PRE_GOOG, g_hInst, NULL);
        CreateWindow("BUTTON", "pool.ntp",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            138, 38, 70, 22, hWnd, (HMENU)ID_PRE_POOL, g_hInst, NULL);
        CreateWindow("BUTTON", "Cloudflare",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            212, 38, 82, 22, hWnd, (HMENU)ID_PRE_CF, g_hInst, NULL);

        g_hTz = CreateWindow("COMBOBOX", "",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
            326, 38, 88, 120, hWnd, (HMENU)ID_TZ, g_hInst, NULL);
        SendMessage(g_hTz, WM_SETFONT, (WPARAM)g_hFontUI, 0L);
        SendMessage(g_hTz, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"UTC+0");
        SendMessage(g_hTz, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"UTC-5 EST");
        SendMessage(g_hTz, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"UTC-8 PST");
        SendMessage(g_hTz, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"UTC+1 CET");
        SendMessage(g_hTz, CB_ADDSTRING, 0, (LPARAM)(LPSTR)"UTC+9 JST");
        SendMessage(g_hTz, CB_SETCURSEL, 0, 0L);

        SetTimer(hWnd, ID_TIMER_CLK, 250, NULL);
        return 0L;

    case WM_COMMAND:
        switch (wParam) {
        case ID_PRE_GOOG:
            SetWindowText(g_hServer, "time.google.com");
            return 0L;
        case ID_PRE_POOL:
            SetWindowText(g_hServer, "pool.ntp.org");
            return 0L;
        case ID_PRE_CF:
            SetWindowText(g_hServer, "time.cloudflare.com");
            return 0L;
        case ID_TZ:
            sel = (int)SendMessage(g_hTz, CB_GETCURSEL, 0, 0L);
            if (sel == 1) g_tz_hours = -5;
            else if (sel == 2) g_tz_hours = -8;
            else if (sel == 3) g_tz_hours = 1;
            else if (sel == 4) g_tz_hours = 9;
            else g_tz_hours = 0;
            return 0L;
        case ID_SYNC:
            do_ntp_sync();
            return 0L;
        case ID_SET_RTC:
            do_set_rtc();
            return 0L;
        }
        break;

    case WM_TIMER:
        if (wParam == ID_TIMER_CLK) {
            GetClientRect(hWnd, &rc);
            rc.top = 68;
            InvalidateRect(hWnd, &rc, FALSE);
        }
        return 0L;

    case WM_ERASEBKGND:
        return 1L;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        draw_clock_ui(hdc, rc.right, rc.bottom);
        EndPaint(hWnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER_CLK);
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
        wc.lpszClassName = "Ntp92Class";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("Ntp92Class",
        "NTP92 - Atomic NTPv4 Clock Sync (RFC 5905 UDP/123)",
        WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 580, 340,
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
