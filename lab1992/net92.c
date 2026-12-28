/*
 * net92.c - Clean-room 16-bit Win16 NE2000 ISA Ethernet + ARP + IPv4 +
 *           ICMP Echo + UDP/DNS + TCP/HTTP 1.0 client library.
 *
 * Written from scratch against the DP8390/NE2000 datasheet and standard RFCs
 * (RFC 791 IPv4, RFC 792 ICMP, RFC 793 TCP, RFC 768 UDP, RFC 826 ARP,
 *  RFC 1035 DNS, RFC 1945 HTTP/1.0).
 *
 * Target: Microsoft C 6.0 (-G2sw -AM -Oas -Zp), pure ANSI C89, no FPU.
 * Zero IRQ handlers (pure polling RX ring 0x4C..0x7F) for crash-proof
 * Windows 3.1 Standard & Enhanced Mode execution.
 */

#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"

/* NE2000 I/O base and DP8390 register offsets */
#define NE_BASE        0x300
#define NE_CMD         (NE_BASE + 0x00)
#define NE_PSTART      (NE_BASE + 0x01)
#define NE_PSTOP       (NE_BASE + 0x02)
#define NE_BNRY        (NE_BASE + 0x03)
#define NE_TPSR        (NE_BASE + 0x04)
#define NE_TSR         (NE_BASE + 0x04)
#define NE_TBCR0       (NE_BASE + 0x05)
#define NE_TBCR1       (NE_BASE + 0x06)
#define NE_ISR         (NE_BASE + 0x07)
#define NE_RSAR0       (NE_BASE + 0x08)
#define NE_RSAR1       (NE_BASE + 0x09)
#define NE_RBCR0       (NE_BASE + 0x0A)
#define NE_RBCR1       (NE_BASE + 0x0B)
#define NE_RCR         (NE_BASE + 0x0C)
#define NE_TCR         (NE_BASE + 0x0D)
#define NE_DCR         (NE_BASE + 0x0E)
#define NE_IMR         (NE_BASE + 0x0F)
#define NE_DATA        (NE_BASE + 0x10)
#define NE_RESET       (NE_BASE + 0x1F)

/* Page 1 register offsets */
#define NE_PAR0        (NE_BASE + 0x01)
#define NE_CURR        (NE_BASE + 0x07)
#define NE_MAR0        (NE_BASE + 0x08)

/* DP8390 Command Register bits */
#define CR_STP         0x01
#define CR_STA         0x02
#define CR_TXP         0x04
#define CR_RD_READ     0x08
#define CR_RD_WRITE    0x10
#define CR_RD_ABORT    0x20
#define CR_PAGE0       0x00
#define CR_PAGE1       0x40

/* DP8390 ISR bits */
#define ISR_PRX        0x01
#define ISR_PTX        0x02
#define ISR_OVW        0x10
#define ISR_RDC        0x40

/* NE2000 16KB ring buffer layout (256-byte pages 0x40..0x7F) */
#define NE_TX_PAGE     0x40
#define NE_RX_START    0x4C
#define NE_RX_STOP     0x80

/* Ethernet / IP / transport constants */
#define ETH_HDR_LEN    14
#define ETH_TYPE_IP    0x0800
#define ETH_TYPE_ARP   0x0806

#define IP_PROTO_ICMP  1
#define IP_PROTO_TCP   6
#define IP_PROTO_UDP   17

#define TCP_FIN        0x01
#define TCP_SYN        0x02
#define TCP_RST        0x04
#define TCP_PSH        0x08
#define TCP_ACK        0x10

#define PKT_MAX        1536
#define TCP_MSS        1200
#define TCP_RCV_WIN    4096
#define HTTP_HDR_CAP   1024

/* Default DOSBox-X libslirp static guest network configuration */
static const unsigned char g_local_ip[4] = { 10, 0, 2, 15 };
static const unsigned char g_netmask[4]  = { 255, 255, 255, 0 };
static const unsigned char g_gw_ip[4]    = { 10, 0, 2, 2 };
static const unsigned char g_dns_ip[4]   = { 10, 0, 2, 3 };

/* Compact static DGROUP (~5.5 KB total) */
static unsigned char g_rx[PKT_MAX];
static unsigned char g_tx[PKT_MAX];
static unsigned char g_tcp_rx[PKT_MAX];
static unsigned int g_tcp_rx_off = 0;
static unsigned int g_tcp_rx_len = 0;
static char g_hdr[HTTP_HDR_CAP];
static unsigned char g_mac[6];
static unsigned char g_arp_ip[4];
static unsigned char g_arp_mac[6];
static char g_err[80];
static int g_inited = 0;
static int g_arp_valid = 0;
static unsigned char g_next_pkt = NE_RX_START + 1;
static unsigned int g_ip_id = 1;
static unsigned int g_icmp_seq = 1;
static unsigned int g_dns_id = 0x1992;
static unsigned int g_src_port = 0;
static int g_word_mode = 1;
static unsigned int g_ovw_count = 0;

static void set_err(const char *msg)
{
    int i;
    i = 0;
    while (msg && msg[i] && i < (int)sizeof(g_err) - 1) {
        g_err[i] = msg[i];
        i++;
    }
    g_err[i] = '\0';
}

const char *net92_last_err(void)
{
    return g_err[0] ? g_err : "OK";
}

static unsigned int rd16(const unsigned char *p)
{
    return ((unsigned int)p[0] << 8) | (unsigned int)p[1];
}

static unsigned long rd32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) |
           ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8)  |
           (unsigned long)p[3];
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

static int ip_eq(const unsigned char a[4], const unsigned char b[4])
{
    return (a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3]);
}

static void ip_copy(unsigned char dst[4], const unsigned char src[4])
{
    dst[0] = src[0];
    dst[1] = src[1];
    dst[2] = src[2];
    dst[3] = src[3];
}

static void mac_copy(unsigned char dst[6], const unsigned char src[6])
{
    int i;
    for (i = 0; i < 6; i++) {
        dst[i] = src[i];
    }
}

static int mac_eq(const unsigned char a[6], const unsigned char b[6])
{
    int i;
    for (i = 0; i < 6; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

static unsigned int inet_csum_add(unsigned long sum, const unsigned char *buf, unsigned int len)
{
    unsigned int i;
    i = 0;
    while (i + 1 < len) {
        sum += ((unsigned long)buf[i] << 8) | (unsigned long)buf[i + 1];
        i += 2;
    }
    if (i < len) {
        sum += ((unsigned long)buf[i] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFUL) + (sum >> 16);
    }
    return (unsigned int)(sum & 0xFFFFUL);
}

static unsigned int inet_csum(const unsigned char *buf, unsigned int len)
{
    unsigned int s;
    s = inet_csum_add(0UL, buf, len);
    return (unsigned int)((~s) & 0xFFFFU);
}

static unsigned int pseudo_csum(const unsigned char src_ip[4],
                                const unsigned char dst_ip[4],
                                unsigned char proto,
                                const unsigned char *seg,
                                unsigned int seg_len)
{
    unsigned long sum;
    sum = 0UL;
    sum += ((unsigned long)src_ip[0] << 8) | (unsigned long)src_ip[1];
    sum += ((unsigned long)src_ip[2] << 8) | (unsigned long)src_ip[3];
    sum += ((unsigned long)dst_ip[0] << 8) | (unsigned long)dst_ip[1];
    sum += ((unsigned long)dst_ip[2] << 8) | (unsigned long)dst_ip[3];
    sum += (unsigned long)proto;
    sum += (unsigned long)seg_len;
    while (sum >> 16) {
        sum = (sum & 0xFFFFUL) + (sum >> 16);
    }
    sum = (unsigned long)inet_csum_add(sum, seg, seg_len);
    return (unsigned int)((~sum) & 0xFFFFU);
}

static int ci_equal_n(const char *a, const char *b, int n)
{
    int i;
    char ca;
    char cb;
    for (i = 0; i < n; i++) {
        ca = a[i];
        cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) {
            return 0;
        }
    }
    return 1;
}

static void io_delay(unsigned int loops)
{
    unsigned int i;
    for (i = 0; i < loops; i++) {
        (void)inp(0x80);
    }
}

/* NE2000 Remote DMA read/write helpers (handles word-mode 16-bit transfers) */
static void ne_remote_read(unsigned int addr, unsigned char *dst, unsigned int len)
{
    unsigned int count;
    unsigned int i;
    unsigned int w;

    if (len == 0) {
        return;
    }
    count = g_word_mode ? ((len + 1U) & ~1U) : len;

    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, ISR_RDC);
    outp(NE_RBCR0, (unsigned char)(count & 0xFF));
    outp(NE_RBCR1, (unsigned char)((count >> 8) & 0xFF));
    outp(NE_RSAR0, (unsigned char)(addr & 0xFF));
    outp(NE_RSAR1, (unsigned char)((addr >> 8) & 0xFF));
    outp(NE_CMD, CR_PAGE0 | CR_RD_READ | CR_STA);

    if (g_word_mode) {
        for (i = 0; i < count; i += 2) {
            w = inpw(NE_DATA);
            if (i < len) dst[i] = (unsigned char)(w & 0xFF);
            if (i + 1 < len) dst[i + 1] = (unsigned char)((w >> 8) & 0xFF);
        }
    } else {
        for (i = 0; i < count; i++) {
            dst[i] = (unsigned char)inp(NE_DATA);
        }
    }
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, ISR_RDC);
}

static void ne_remote_write(unsigned int addr, const unsigned char *src, unsigned int len)
{
    unsigned int count;
    unsigned int i;
    unsigned int w;
    unsigned long start;

    if (len == 0) {
        return;
    }
    count = g_word_mode ? ((len + 1U) & ~1U) : len;

    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, ISR_RDC);
    outp(NE_RBCR0, (unsigned char)(count & 0xFF));
    outp(NE_RBCR1, (unsigned char)((count >> 8) & 0xFF));
    outp(NE_RSAR0, (unsigned char)(addr & 0xFF));
    outp(NE_RSAR1, (unsigned char)((addr >> 8) & 0xFF));
    outp(NE_CMD, CR_PAGE0 | CR_RD_WRITE | CR_STA);

    if (g_word_mode) {
        for (i = 0; i < count; i += 2) {
            w = (unsigned int)src[i];
            if (i + 1 < len) {
                w |= ((unsigned int)src[i + 1] << 8);
            }
            outpw(NE_DATA, w);
        }
    } else {
        for (i = 0; i < count; i++) {
            outp(NE_DATA, src[i]);
        }
    }

    start = GetTickCount();
    while (((inp(NE_ISR) & ISR_RDC) == 0) &&
           ((unsigned long)(GetTickCount() - start) < 100UL)) {
        io_delay(1);
    }
    outp(NE_ISR, ISR_RDC);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
}

static int ne_send_frame(const unsigned char *frame, unsigned int len)
{
    unsigned int tx_len;
    unsigned long start;

    if (!g_inited) {
        if (net92_init() != NET92_OK) {
            return NET92_ERR_HW;
        }
    }
    if (len > 1514) {
        set_err("Ethernet frame too large");
        return NET92_ERR_PARAM;
    }

    tx_len = len;
    if (tx_len < 60) {
        while (tx_len < 60) {
            g_tx[tx_len] = 0;
            tx_len++;
        }
    }

    start = GetTickCount();
    while (((inp(NE_CMD) & CR_TXP) != 0) &&
           ((unsigned long)(GetTickCount() - start) < 200UL)) {
        io_delay(2);
    }

    outp(NE_ISR, ISR_PTX);
    ne_remote_write(((unsigned int)NE_TX_PAGE) << 8, frame, tx_len);

    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_TPSR, NE_TX_PAGE);
    outp(NE_TBCR0, (unsigned char)(tx_len & 0xFF));
    outp(NE_TBCR1, (unsigned char)((tx_len >> 8) & 0xFF));
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA | CR_TXP);

    start = GetTickCount();
    while (((inp(NE_CMD) & CR_TXP) != 0) &&
           ((unsigned long)(GetTickCount() - start) < 300UL)) {
        io_delay(1);
    }
    outp(NE_ISR, ISR_PTX);
    return NET92_OK;
}

static void ne_recover_overflow(void)
{
    unsigned long start;

    g_ovw_count++;
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STP);
    start = GetTickCount();
    while (((inp(NE_ISR) & 0x80) == 0) &&
           ((unsigned long)(GetTickCount() - start) < 20UL)) {
        io_delay(4);
    }
    outp(NE_RBCR0, 0);
    outp(NE_RBCR1, 0);
    outp(NE_TCR, 0x02);
    outp(NE_BNRY, NE_RX_START);
    g_next_pkt = NE_RX_START + 1;
    outp(NE_CMD, CR_PAGE1 | CR_RD_ABORT | CR_STP);
    outp(NE_CURR, g_next_pkt);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, 0xFF);
    outp(NE_RCR, 0x04);
    outp(NE_TCR, 0x00);
}

/* Poll one Ethernet frame into g_rx; returns byte length (>0) or 0 if empty. */
static int ne_poll_frame(void)
{
    unsigned char curr;
    unsigned char isr;
    unsigned char hdr[4];
    unsigned char next_pkt;
    unsigned int raw_len;
    unsigned int pkt_len;
    unsigned int start_addr;
    unsigned int stop_addr;
    unsigned int first_len;
    unsigned int bnry;

    if (!g_inited) {
        return 0;
    }

    isr = (unsigned char)inp(NE_ISR);
    if (isr & ISR_OVW) {
        ne_recover_overflow();
        return 0;
    }

    outp(NE_CMD, CR_PAGE1 | CR_RD_ABORT | CR_STA);
    curr = (unsigned char)inp(NE_CURR);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);

    if (curr == g_next_pkt) {
        if (isr & ISR_PRX) {
            outp(NE_ISR, ISR_PRX);
        }
        return 0;
    }

    ne_remote_read(((unsigned int)g_next_pkt) << 8, hdr, 4);
    next_pkt = hdr[1];
    raw_len = (unsigned int)hdr[2] | ((unsigned int)hdr[3] << 8);

    if (next_pkt < NE_RX_START || next_pkt >= NE_RX_STOP ||
        (hdr[0] & 0x01) == 0 || raw_len < 18 || raw_len > (PKT_MAX + 4)) {
        /* Advance safely to CURR to resync */
        g_next_pkt = curr;
        bnry = (curr == NE_RX_START) ? (NE_RX_STOP - 1) : (curr - 1);
        outp(NE_BNRY, (unsigned char)bnry);
        outp(NE_ISR, ISR_PRX);
        return 0;
    }

    pkt_len = raw_len - 4;
    if (pkt_len > PKT_MAX) {
        pkt_len = PKT_MAX;
    }

    start_addr = (((unsigned int)g_next_pkt) << 8) + 4U;
    stop_addr = ((unsigned int)NE_RX_STOP) << 8;
    if (start_addr + pkt_len <= stop_addr) {
        ne_remote_read(start_addr, g_rx, pkt_len);
    } else {
        first_len = stop_addr - start_addr;
        ne_remote_read(start_addr, g_rx, first_len);
        ne_remote_read(((unsigned int)NE_RX_START) << 8,
                       g_rx + first_len,
                       pkt_len - first_len);
    }

    g_next_pkt = next_pkt;
    bnry = (next_pkt == NE_RX_START) ? (NE_RX_STOP - 1) : (next_pkt - 1);
    outp(NE_BNRY, (unsigned char)bnry);
    outp(NE_ISR, ISR_PRX);
    return (int)pkt_len;
}

int net92_init(void)
{
    unsigned char v;
    unsigned char prom[32];
    unsigned int i;
    unsigned long start;

    if (g_inited) {
        return NET92_OK;
    }

    /* Reset NE2000 card */
    v = (unsigned char)inp(NE_RESET);
    outp(NE_RESET, v);

    start = GetTickCount();
    while (((inp(NE_ISR) & 0x80) == 0) &&
           ((unsigned long)(GetTickCount() - start) < 250UL)) {
        io_delay(4);
    }
    if ((inp(NE_ISR) & 0x80) == 0) {
        /* Some virtual adapters clear RST quickly; verify CR responds */
        outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STP);
        if (inp(NE_CMD) == 0xFF) {
            set_err("NE2000 not detected at 0x300");
            return NET92_ERR_HW;
        }
    }

    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STP);
    outp(NE_DCR, 0x49);   /* Word-wide DMA, FIFO 8 bytes, normal mode */
    g_word_mode = 1;
    outp(NE_RBCR0, 0x00);
    outp(NE_RBCR1, 0x00);
    outp(NE_RCR, 0x20);   /* Monitor mode during init */
    outp(NE_TCR, 0x02);   /* Internal loopback during init */
    outp(NE_TPSR, NE_TX_PAGE);
    outp(NE_PSTART, NE_RX_START);
    outp(NE_PSTOP, NE_RX_STOP);
    outp(NE_BNRY, NE_RX_START);
    outp(NE_ISR, 0xFF);
    outp(NE_IMR, 0x00);   /* Polling only: mask all IRQs */

    /* Read MAC PROM (bytes 0..31 at remote addr 0x0000).
     * In word mode, DOSBox-X/NE2000 repeats each byte in word low/high. */
    ne_remote_read(0x0000, prom, 32);
    if (prom[0] == 0xFF && prom[1] == 0xFF && prom[2] == 0xFF &&
        prom[3] == 0xFF && prom[4] == 0xFF && prom[5] == 0xFF) {
        set_err("NE2000 PROM invalid at 0x300");
        return NET92_ERR_HW;
    }

    /* Check NE2000 signature: bytes 14..15 (single) or 28..31 (doubled) == 0x57.
     * Check doubled layout FIRST because DOSBox-X/Bochs NE2000 stores each PROM
     * byte twice in 16-bit word-mode memory (so prom[28..31] are all 0x57). */
    if (prom[28] == 0x57 && prom[29] == 0x57 &&
        prom[0] == prom[1] && prom[2] == prom[3]) {
        for (i = 0; i < 6; i++) {
            g_mac[i] = prom[i * 2];
        }
    } else if (prom[14] == 0x57 && prom[15] == 0x57) {
        for (i = 0; i < 6; i++) {
            g_mac[i] = prom[i];
        }
    } else {
        /* Fallback: if byte 0==byte 1 and byte 2==byte 3 assume doubled */
        if (prom[0] == prom[1] && prom[2] == prom[3] && prom[4] == prom[5]) {
            for (i = 0; i < 6; i++) {
                g_mac[i] = prom[i * 2];
            }
        } else {
            for (i = 0; i < 6; i++) {
                g_mac[i] = prom[i];
            }
        }
    }

    /* Guard against all-zero MAC */
    if ((g_mac[0] | g_mac[1] | g_mac[2] | g_mac[3] | g_mac[4] | g_mac[5]) == 0) {
        g_mac[0] = 0xAC; g_mac[1] = 0xDE; g_mac[2] = 0x48;
        g_mac[3] = 0x31; g_mac[4] = 0x19; g_mac[5] = 0x92;
    }

    /* Program Page 1 PAR0..PAR5, CURR, MAR0..MAR7 */
    g_next_pkt = NE_RX_START + 1;
    outp(NE_CMD, CR_PAGE1 | CR_RD_ABORT | CR_STP);
    for (i = 0; i < 6; i++) {
        outp(NE_PAR0 + i, g_mac[i]);
    }
    outp(NE_CURR, g_next_pkt);
    for (i = 0; i < 8; i++) {
        outp(NE_MAR0 + i, 0x00);
    }

    /* Start NIC in normal mode accepting unicast + broadcast */
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, 0xFF);
    outp(NE_RCR, 0x04);
    outp(NE_TCR, 0x00);

    g_src_port = (unsigned int)(49152U + ((unsigned int)GetTickCount() & 0x07FFU));
    g_arp_valid = 0;
    g_inited = 1;
    set_err("OK");
    return NET92_OK;
}

int net92_get_mac(unsigned char out_mac[6])
{
    if (!out_mac) return NET92_ERR_PARAM;
    if (!g_inited) {
        if (net92_init() != NET92_OK) return NET92_ERR_HW;
    }
    mac_copy(out_mac, g_mac);
    return NET92_OK;
}

int net92_get_local_ip(unsigned char out_ip[4])
{
    if (!out_ip) return NET92_ERR_PARAM;
    ip_copy(out_ip, g_local_ip);
    return NET92_OK;
}

int net92_parse_ip(const char *text, unsigned char out_ip[4])
{
    int part;
    unsigned int val;
    int digits;
    const char *p;

    if (!text || !out_ip) {
        return 0;
    }
    p = text;
    for (part = 0; part < 4; part++) {
        val = 0;
        digits = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10U + (unsigned int)(*p - '0');
            if (val > 255U) {
                return 0;
            }
            digits++;
            p++;
        }
        if (digits == 0) {
            return 0;
        }
        out_ip[part] = (unsigned char)val;
        if (part < 3) {
            if (*p != '.') {
                return 0;
            }
            p++;
        }
    }
    return (*p == '\0') ? 1 : 0;
}

/* Handle incoming ARP packets (replies populate cache; requests for us answered). */
static void handle_arp_packet(const unsigned char *frame, int len)
{
    unsigned int oper;
    unsigned char reply[42];
    int i;

    if (len < 42) {
        return;
    }
    if (rd16(frame + 14) != 0x0001 || rd16(frame + 16) != ETH_TYPE_IP) {
        return;
    }
    if (frame[18] != 6 || frame[19] != 4) {
        return;
    }
    oper = rd16(frame + 20);
    if (oper == 2) {
        /* ARP reply */
        ip_copy(g_arp_ip, frame + 28);
        mac_copy(g_arp_mac, frame + 22);
        g_arp_valid = 1;
    } else if (oper == 1 && ip_eq(frame + 38, g_local_ip)) {
        /* ARP request asking for our IP: answer immediately */
        mac_copy(reply + 0, frame + 22);
        mac_copy(reply + 6, g_mac);
        wr16(reply + 12, ETH_TYPE_ARP);
        wr16(reply + 14, 0x0001);
        wr16(reply + 16, ETH_TYPE_IP);
        reply[18] = 6;
        reply[19] = 4;
        wr16(reply + 20, 2);
        mac_copy(reply + 22, g_mac);
        ip_copy(reply + 28, g_local_ip);
        mac_copy(reply + 32, frame + 22);
        ip_copy(reply + 38, frame + 28);
        for (i = 0; i < 42; i++) {
            g_tx[i] = reply[i];
        }
        (void)ne_send_frame(g_tx, 42);
    }
}

static void next_hop_ip(const unsigned char dst_ip[4], unsigned char out_hop[4])
{
    int i;
    int same_subnet;
    same_subnet = 1;
    for (i = 0; i < 4; i++) {
        if ((dst_ip[i] & g_netmask[i]) != (g_local_ip[i] & g_netmask[i])) {
            same_subnet = 0;
            break;
        }
    }
    ip_copy(out_hop, same_subnet ? dst_ip : g_gw_ip);
}

static int arp_resolve(const unsigned char dst_ip[4], unsigned char out_mac[6])
{
    unsigned char hop[4];
    int attempt;
    int i;
    int len;
    unsigned long start;

    next_hop_ip(dst_ip, hop);
    if (g_arp_valid && ip_eq(g_arp_ip, hop)) {
        mac_copy(out_mac, g_arp_mac);
        return NET92_OK;
    }

    for (attempt = 0; attempt < 3; attempt++) {
        for (i = 0; i < 6; i++) g_tx[i] = 0xFF;
        mac_copy(g_tx + 6, g_mac);
        wr16(g_tx + 12, ETH_TYPE_ARP);
        wr16(g_tx + 14, 0x0001);
        wr16(g_tx + 16, ETH_TYPE_IP);
        g_tx[18] = 6;
        g_tx[19] = 4;
        wr16(g_tx + 20, 1); /* Request */
        mac_copy(g_tx + 22, g_mac);
        ip_copy(g_tx + 28, g_local_ip);
        for (i = 0; i < 6; i++) g_tx[32 + i] = 0x00;
        ip_copy(g_tx + 38, hop);

        if (ne_send_frame(g_tx, 42) != NET92_OK) {
            return NET92_ERR_HW;
        }

        start = GetTickCount();
        while ((unsigned long)(GetTickCount() - start) < 700UL) {
            len = ne_poll_frame();
            if (len > 0 && rd16(g_rx + 12) == ETH_TYPE_ARP) {
                handle_arp_packet(g_rx, len);
                if (g_arp_valid && ip_eq(g_arp_ip, hop)) {
                    mac_copy(out_mac, g_arp_mac);
                    return NET92_OK;
                }
            }
        }
    }

    set_err("ARP timeout resolving gateway/host");
    return NET92_ERR_ARP;
}

static int send_ip_packet(const unsigned char dst_mac[6],
                          const unsigned char dst_ip[4],
                          unsigned char proto,
                          const unsigned char *payload,
                          unsigned int payload_len)
{
    unsigned int ip_len;
    unsigned int csum;

    if (ETH_HDR_LEN + 20 + payload_len > PKT_MAX) {
        set_err("IP packet exceeds MTU");
        return NET92_ERR_PARAM;
    }

    mac_copy(g_tx + 0, dst_mac);
    mac_copy(g_tx + 6, g_mac);
    wr16(g_tx + 12, ETH_TYPE_IP);

    ip_len = 20U + payload_len;
    g_tx[14] = 0x45;          /* IPv4, IHL=5 (20 bytes) */
    g_tx[15] = 0x00;          /* TOS */
    wr16(g_tx + 16, ip_len);
    wr16(g_tx + 18, g_ip_id++);
    wr16(g_tx + 20, 0x0000);  /* Flags/frag */
    g_tx[22] = 64;            /* TTL */
    g_tx[23] = proto;
    wr16(g_tx + 24, 0x0000);
    ip_copy(g_tx + 26, g_local_ip);
    ip_copy(g_tx + 30, dst_ip);
    csum = inet_csum(g_tx + 14, 20);
    wr16(g_tx + 24, csum);

    if (payload && payload_len > 0 && payload != (g_tx + 34)) {
        memcpy(g_tx + 34, payload, payload_len);
    }

    return ne_send_frame(g_tx, ETH_HDR_LEN + ip_len);
}

int net92_ping(const unsigned char ip[4], unsigned int timeout_ms, unsigned int *out_ms)
{
    unsigned char dst_mac[6];
    unsigned char icmp[40];
    unsigned int seq;
    unsigned int id;
    unsigned int csum;
    unsigned long start;
    unsigned long elapsed;
    int len;
    int ihl;
    int ip_total;
    int i;

    if (!ip) {
        set_err("Invalid ping IP");
        return NET92_ERR_PARAM;
    }
    if (timeout_ms == 0) {
        timeout_ms = 2000;
    }
    if (net92_init() != NET92_OK) {
        return NET92_ERR_HW;
    }
    if (arp_resolve(ip, dst_mac) != NET92_OK) {
        return NET92_ERR_ARP;
    }

    id = 0x3192U;
    seq = g_icmp_seq++;
    icmp[0] = 8;  /* Echo Request */
    icmp[1] = 0;  /* Code 0 */
    icmp[2] = 0;
    icmp[3] = 0;
    wr16(icmp + 4, id);
    wr16(icmp + 6, seq);
    for (i = 0; i < 32; i++) {
        icmp[8 + i] = (unsigned char)('A' + (i % 26));
    }
    csum = inet_csum(icmp, 40);
    wr16(icmp + 2, csum);

    start = GetTickCount();
    if (send_ip_packet(dst_mac, ip, IP_PROTO_ICMP, icmp, 40) != NET92_OK) {
        return NET92_ERR_HW;
    }

    while ((unsigned long)(GetTickCount() - start) < (unsigned long)timeout_ms) {
        len = ne_poll_frame();
        if (len <= 0) {
            continue;
        }
        if (rd16(g_rx + 12) == ETH_TYPE_ARP) {
            handle_arp_packet(g_rx, len);
            continue;
        }
        if (rd16(g_rx + 12) != ETH_TYPE_IP || len < 34) {
            continue;
        }
        if (g_rx[23] != IP_PROTO_ICMP) {
            continue;
        }
        if (!ip_eq(g_rx + 26, ip) || !ip_eq(g_rx + 30, g_local_ip)) {
            continue;
        }
        ihl = (int)(g_rx[14] & 0x0F) * 4;
        ip_total = (int)rd16(g_rx + 16);
        if (ihl < 20 || ip_total < ihl + 8 || ETH_HDR_LEN + ihl + 8 > len) {
            continue;
        }
        if (g_rx[ETH_HDR_LEN + ihl] == 0 &&
            rd16(g_rx + ETH_HDR_LEN + ihl + 4) == id &&
            rd16(g_rx + ETH_HDR_LEN + ihl + 6) == seq) {
            elapsed = (unsigned long)(GetTickCount() - start);
            if (out_ms) {
                *out_ms = (unsigned int)elapsed;
            }
            set_err("OK");
            return NET92_OK;
        }
    }

    set_err("ICMP ping timed out");
    return NET92_ERR_TIMEOUT;
}

static int dns_skip_name(const unsigned char *msg, int msg_len, int off)
{
    unsigned char lab;
    int jumps;

    jumps = 0;
    while (off < msg_len && jumps < 16) {
        lab = msg[off];
        if (lab == 0) {
            return off + 1;
        }
        if ((lab & 0xC0) == 0xC0) {
            if (off + 1 >= msg_len) {
                return -1;
            }
            return off + 2;
        }
        off += 1 + (int)lab;
        jumps++;
    }
    return -1;
}

int net92_dns(const char *host, unsigned char out_ip[4])
{
    unsigned char dst_mac[6];
    unsigned char pkt[280];
    unsigned int qid;
    unsigned int src_port;
    unsigned int qlen;
    unsigned int ulen;
    unsigned int csum;
    unsigned int ancount;
    unsigned int rtype;
    unsigned int rclass;
    unsigned int rdlen;
    unsigned int ai;
    int pos;
    int label_pos;
    int label_len;
    int i;
    int len;
    int ihl;
    int udp_off;
    int dns_off;
    int dns_len;
    int off;
    unsigned long start;

    if (!host || !host[0] || !out_ip) {
        set_err("Invalid hostname");
        return NET92_ERR_PARAM;
    }

    /* Fast path: numeric dotted quad */
    if (net92_parse_ip(host, out_ip)) {
        set_err("OK");
        return NET92_OK;
    }

    if (net92_init() != NET92_OK) {
        return NET92_ERR_HW;
    }
    if (arp_resolve(g_dns_ip, dst_mac) != NET92_OK) {
        return NET92_ERR_ARP;
    }

    qid = g_dns_id++;
    src_port = g_src_port++;
    if (g_src_port > 60000U || g_src_port < 49152U) g_src_port = 49152U;

    /* Build DNS query starting at pkt + 8 (leave room for UDP header) */
    pos = 8;
    wr16(pkt + pos + 0, qid);
    wr16(pkt + pos + 2, 0x0100); /* RD=1 standard query */
    wr16(pkt + pos + 4, 1);      /* QDCOUNT=1 */
    wr16(pkt + pos + 6, 0);
    wr16(pkt + pos + 8, 0);
    wr16(pkt + pos + 10, 0);
    pos += 12;

    i = 0;
    while (host[i] && pos < 250) {
        label_pos = pos++;
        label_len = 0;
        while (host[i] && host[i] != '.' && label_len < 63 && pos < 255) {
            pkt[pos++] = (unsigned char)host[i++];
            label_len++;
        }
        pkt[label_pos] = (unsigned char)label_len;
        if (host[i] == '.') {
            i++;
        }
    }
    pkt[pos++] = 0;        /* Root label */
    wr16(pkt + pos, 1);    /* QTYPE = A */
    pos += 2;
    wr16(pkt + pos, 1);    /* QCLASS = IN */
    pos += 2;

    qlen = (unsigned int)(pos - 8);
    ulen = 8U + qlen;
    wr16(pkt + 0, src_port);
    wr16(pkt + 2, 53);
    wr16(pkt + 4, ulen);
    wr16(pkt + 6, 0);
    csum = pseudo_csum(g_local_ip, g_dns_ip, IP_PROTO_UDP, pkt, ulen);
    if (csum == 0) csum = 0xFFFFU;
    wr16(pkt + 6, csum);

    if (send_ip_packet(dst_mac, g_dns_ip, IP_PROTO_UDP, pkt, ulen) != NET92_OK) {
        return NET92_ERR_HW;
    }

    start = GetTickCount();
    while ((unsigned long)(GetTickCount() - start) < 3000UL) {
        len = ne_poll_frame();
        if (len <= 0) continue;
        if (rd16(g_rx + 12) == ETH_TYPE_ARP) {
            handle_arp_packet(g_rx, len);
            continue;
        }
        if (rd16(g_rx + 12) != ETH_TYPE_IP || len < 42) continue;
        if (g_rx[23] != IP_PROTO_UDP) continue;
        if (!ip_eq(g_rx + 30, g_local_ip)) continue;

        ihl = (int)(g_rx[14] & 0x0F) * 4;
        udp_off = ETH_HDR_LEN + ihl;
        if (udp_off + 20 > len) continue;
        if (rd16(g_rx + udp_off + 2) != src_port) continue;

        dns_off = udp_off + 8;
        dns_len = (int)rd16(g_rx + udp_off + 4) - 8;
        if (dns_len < 12 || dns_off + dns_len > len) continue;
        if (rd16(g_rx + dns_off) != qid) continue;
        if ((rd16(g_rx + dns_off + 2) & 0x000FU) != 0) {
            set_err("DNS lookup failed (no such host)");
            return NET92_ERR_DNS;
        }

        ancount = rd16(g_rx + dns_off + 6);
        off = 12;
        for (ai = 0; ai < rd16(g_rx + dns_off + 4); ai++) {
            off = dns_skip_name(g_rx + dns_off, dns_len, off);
            if (off < 0 || off + 4 > dns_len) {
                set_err("Malformed DNS question");
                return NET92_ERR_DNS;
            }
            off += 4;
        }

        for (ai = 0; ai < ancount; ai++) {
            off = dns_skip_name(g_rx + dns_off, dns_len, off);
            if (off < 0 || off + 10 > dns_len) break;
            rtype = rd16(g_rx + dns_off + off);
            rclass = rd16(g_rx + dns_off + off + 2);
            rdlen = rd16(g_rx + dns_off + off + 8);
            off += 10;
            if (off + (int)rdlen > dns_len) break;
            if (rtype == 1 && rclass == 1 && rdlen == 4) {
                ip_copy(out_ip, g_rx + dns_off + off);
                set_err("OK");
                return NET92_OK;
            }
            off += (int)rdlen;
        }

        set_err("DNS returned no IPv4 A record");
        return NET92_ERR_DNS;
    }

    set_err("DNS query timed out (10.0.2.3)");
    return NET92_ERR_TIMEOUT;
}

/* Build and transmit a TCP segment directly into g_tx + 34. */
static int tcp_send_seg(const unsigned char dst_mac[6],
                        const unsigned char dst_ip[4],
                        unsigned int src_port,
                        unsigned int dst_port,
                        unsigned long seq,
                        unsigned long ack,
                        unsigned char flags,
                        const unsigned char *data,
                        unsigned int data_len)
{
    unsigned char *seg;
    unsigned int hdr_len;
    unsigned int seg_len;
    unsigned int csum;

    seg = g_tx + 34;
    hdr_len = (flags & TCP_SYN) ? 24U : 20U;
    seg_len = hdr_len + data_len;
    if (34U + seg_len > PKT_MAX) {
        set_err("TCP segment too large");
        return NET92_ERR_PARAM;
    }

    wr16(seg + 0, src_port);
    wr16(seg + 2, dst_port);
    wr32(seg + 4, seq);
    wr32(seg + 8, ack);
    seg[12] = (unsigned char)((hdr_len / 4U) << 4);
    seg[13] = flags;
    wr16(seg + 14, TCP_RCV_WIN);
    wr16(seg + 16, 0);
    wr16(seg + 18, 0);

    if (flags & TCP_SYN) {
        /* MSS option: kind=2, len=4, value=TCP_MSS (1200) */
        seg[20] = 2;
        seg[21] = 4;
        wr16(seg + 22, TCP_MSS);
    }

    if (data && data_len > 0) {
        memcpy(seg + hdr_len, data, data_len);
    }

    csum = pseudo_csum(g_local_ip, dst_ip, IP_PROTO_TCP, seg, seg_len);
    wr16(seg + 16, csum);
    return send_ip_packet(dst_mac, dst_ip, IP_PROTO_TCP, seg, seg_len);
}

/* Poll for a TCP segment belonging to this connection.
 * Returns 1 if matched, 0 otherwise. */
static int tcp_poll_seg(const unsigned char dst_ip[4],
                        unsigned int src_port,
                        unsigned int dst_port,
                        unsigned long *out_seq,
                        unsigned long *out_ack,
                        unsigned char *out_flags,
                        const unsigned char **out_data,
                        unsigned int *out_data_len)
{
    int len;
    int ihl;
    int ip_total;
    int tcp_off;
    int tcp_hdr_len;
    int data_len;

    len = ne_poll_frame();
    if (len <= 0) {
        return 0;
    }
    if (rd16(g_rx + 12) == ETH_TYPE_ARP) {
        handle_arp_packet(g_rx, len);
        return 0;
    }
    if (rd16(g_rx + 12) != ETH_TYPE_IP || len < 54) {
        return 0;
    }
    if ((g_rx[14] & 0xF0) != 0x40 || (rd16(g_rx + 20) & 0x3FFFU) != 0) {
        return 0;
    }
    if (g_rx[23] != IP_PROTO_TCP) {
        return 0;
    }
    if (!ip_eq(g_rx + 26, dst_ip) || !ip_eq(g_rx + 30, g_local_ip)) {
        return 0;
    }

    ihl = (int)(g_rx[14] & 0x0F) * 4;
    ip_total = (int)rd16(g_rx + 16);
    if (ihl < 20 || ip_total < ihl + 20 || ETH_HDR_LEN + ip_total > len) {
        return 0;
    }

    tcp_off = ETH_HDR_LEN + ihl;
    if (rd16(g_rx + tcp_off) != dst_port || rd16(g_rx + tcp_off + 2) != src_port) {
        return 0;
    }

    tcp_hdr_len = (int)((g_rx[tcp_off + 12] >> 4) & 0x0F) * 4;
    if (tcp_hdr_len < 20 || ihl + tcp_hdr_len > ip_total) {
        return 0;
    }

    data_len = ip_total - ihl - tcp_hdr_len;
    *out_seq = rd32(g_rx + tcp_off + 4);
    *out_ack = rd32(g_rx + tcp_off + 8);
    *out_flags = g_rx[tcp_off + 13];
    *out_data = g_rx + tcp_off + tcp_hdr_len;
    *out_data_len = (unsigned int)data_len;
    return 1;
}

/* Parse HTTP status code and Content-Length (returns -1 if absent). */
static void parse_http_headers(const char *hdr, int hdr_len, int *out_status, long *out_clen)
{
    int i;
    int status;
    long clen;
    const char *p;

    status = 0;
    clen = -1L;

    /* Status line: HTTP/1.x NNN ... */
    i = 0;
    while (i < hdr_len && hdr[i] != ' ' && hdr[i] != '\r' && hdr[i] != '\n') {
        i++;
    }
    while (i < hdr_len && hdr[i] == ' ') {
        i++;
    }
    while (i < hdr_len && hdr[i] >= '0' && hdr[i] <= '9') {
        status = status * 10 + (hdr[i] - '0');
        i++;
    }

    /* Scan header lines for Content-Length: */
    for (i = 0; i + 16 < hdr_len; i++) {
        if ((i == 0 || hdr[i - 1] == '\n') &&
            ci_equal_n(hdr + i, "content-length:", 15)) {
            p = hdr + i + 15;
            while ((p - hdr) < hdr_len && (*p == ' ' || *p == '\t')) {
                p++;
            }
            clen = 0L;
            while ((p - hdr) < hdr_len && *p >= '0' && *p <= '9') {
                clen = clen * 10L + (long)(*p - '0');
                p++;
            }
            break;
        }
    }

    if (out_status) *out_status = status;
    if (out_clen) *out_clen = clen;
}

static int find_hdr_end(const char *buf, int len, int *out_sep_len)
{
    int i;
    for (i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' &&
            buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            *out_sep_len = 4;
            return i;
        }
    }
    for (i = 0; i + 1 < len; i++) {
        if (buf[i] == '\n' && buf[i + 1] == '\n') {
            *out_sep_len = 2;
            return i;
        }
    }
    return -1;
}

/* Send a contiguous TCP data buffer reliably (waits for ACKs, handles retransmits). */
static int tcp_send_all(const unsigned char dst_mac[6],
                        const unsigned char dst_ip[4],
                        unsigned int src_port,
                        unsigned int dst_port,
                        unsigned long *io_snd_nxt,
                        unsigned long rcv_nxt,
                        const unsigned char *buf,
                        unsigned int total_len)
{
    unsigned int offset;
    unsigned int chunk;
    unsigned long target_ack;
    unsigned long seg_seq;
    unsigned long seg_ack;
    unsigned char seg_flags;
    const unsigned char *seg_data;
    unsigned int seg_data_len;
    unsigned long sent_at;
    int retries;

    offset = 0;
    while (offset < total_len) {
        chunk = total_len - offset;
        if (chunk > TCP_MSS) {
            chunk = TCP_MSS;
        }
        target_ack = *io_snd_nxt + (unsigned long)chunk;

        for (retries = 0; retries < 3; retries++) {
            if (tcp_send_seg(dst_mac, dst_ip, src_port, dst_port,
                             *io_snd_nxt, rcv_nxt,
                             (unsigned char)(TCP_ACK | TCP_PSH),
                             buf + offset, chunk) != NET92_OK) {
                return NET92_ERR_HW;
            }
            sent_at = GetTickCount();
            while ((unsigned long)(GetTickCount() - sent_at) < 1500UL) {
                if (!tcp_poll_seg(dst_ip, src_port, dst_port,
                                  &seg_seq, &seg_ack, &seg_flags,
                                  &seg_data, &seg_data_len)) {
                    continue;
                }
                if (seg_flags & TCP_RST) {
                    set_err("Connection reset during send");
                    return NET92_ERR_CONN;
                }
                if ((seg_flags & TCP_ACK) && (long)(seg_ack - target_ack) >= 0L) {
                    *io_snd_nxt = target_ack;
                    offset += chunk;
                    goto next_chunk;
                }
            }
        }
        set_err("TCP send ACK timed out");
        return NET92_ERR_TIMEOUT;
next_chunk:
        ;
    }
    return NET92_OK;
}

int net92_http_req(const char *method,
                   const unsigned char ip[4],
                   unsigned int port,
                   const char *host_hdr,
                   const char *path,
                   const char *body,
                   char *out_buf,
                   int out_max,
                   int *out_status)
{
    unsigned char dst_mac[6];
    unsigned int src_port;
    unsigned long iss;
    unsigned long snd_nxt;
    unsigned long rcv_nxt;
    unsigned long seg_seq;
    unsigned long seg_ack;
    unsigned char seg_flags;
    const unsigned char *seg_data;
    unsigned int seg_data_len;
    unsigned long start;
    unsigned long last_rx;
    unsigned long timeout_ms;
    int connected;
    int syn_try;
    int hdr_done;
    int hdr_len;
    int body_len;
    int status;
    long content_len;
    long body_seen;
    int sep_len;
    int end_idx;
    int trim;
    unsigned char last4[4];
    int last_n;
    unsigned int avail;
    unsigned int i;
    int req_len;
    int body_tx_len;
    char host_fallback[32];
    const char *m_str;
    const char *p_str;
    const char *h_str;
    int is_post;
    int server_fin;

    if (!ip || port == 0 || !out_buf || out_max <= 1) {
        set_err("Invalid HTTP parameters");
        return NET92_ERR_PARAM;
    }
    out_buf[0] = '\0';
    if (out_status) *out_status = 0;

    if (net92_init() != NET92_OK) {
        return NET92_ERR_HW;
    }
    if (arp_resolve(ip, dst_mac) != NET92_OK) {
        return NET92_ERR_ARP;
    }

    m_str = (method && method[0]) ? method : "GET";
    p_str = (path && path[0]) ? path : "/";
    if (host_hdr && host_hdr[0]) {
        h_str = host_hdr;
    } else if (port == 80U) {
        sprintf(host_fallback, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
        h_str = host_fallback;
    } else {
        sprintf(host_fallback, "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], port);
        h_str = host_fallback;
    }
    is_post = (m_str[0] == 'P' || m_str[0] == 'p');
    body_tx_len = (is_post && body) ? (int)strlen(body) : 0;

    src_port = g_src_port++;
    if (g_src_port > 60000U || g_src_port < 49152U) g_src_port = 49152U;
    iss = ((unsigned long)GetTickCount() * 131UL) ^ ((unsigned long)src_port << 12);
    snd_nxt = iss;
    rcv_nxt = 0UL;

    /* 1. TCP 3-way handshake */
    connected = 0;
    for (syn_try = 0; syn_try < 3 && !connected; syn_try++) {
        if (tcp_send_seg(dst_mac, ip, src_port, port, iss, 0UL, TCP_SYN, NULL, 0) != NET92_OK) {
            return NET92_ERR_HW;
        }
        start = GetTickCount();
        while ((unsigned long)(GetTickCount() - start) < 1500UL) {
            if (!tcp_poll_seg(ip, src_port, port, &seg_seq, &seg_ack, &seg_flags,
                              &seg_data, &seg_data_len)) {
                continue;
            }
            if (seg_flags & TCP_RST) {
                set_err("Connection refused (TCP RST)");
                return NET92_ERR_CONN;
            }
            if ((seg_flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK) &&
                seg_ack == iss + 1UL) {
                snd_nxt = iss + 1UL;
                rcv_nxt = seg_seq + 1UL;
                (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt,
                                   TCP_ACK, NULL, 0);
                connected = 1;
                break;
            }
        }
    }
    if (!connected) {
        set_err("TCP connect timed out");
        return NET92_ERR_TIMEOUT;
    }

    /* 2. Build and send HTTP/1.0 request headers (and optional POST body).
     * Reuse g_hdr briefly to format headers cleanly without huge stack frame. */
    if (is_post) {
        req_len = sprintf(g_hdr,
                          "%s %s HTTP/1.0\r\n"
                          "Host: %s\r\n"
                          "User-Agent: Win31-Net92/1.0\r\n"
                          "Content-Type: text/plain\r\n"
                          "Content-Length: %d\r\n"
                          "Connection: close\r\n\r\n",
                          m_str, p_str, h_str, body_tx_len);
    } else {
        req_len = sprintf(g_hdr,
                          "%s %s HTTP/1.0\r\n"
                          "Host: %s\r\n"
                          "User-Agent: Win31-Net92/1.0\r\n"
                          "Connection: close\r\n\r\n",
                          m_str, p_str, h_str);
    }
    if (req_len <= 0 || req_len >= HTTP_HDR_CAP) {
        (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt, TCP_RST, NULL, 0);
        set_err("HTTP request header overflow");
        return NET92_ERR_PARAM;
    }

    if (tcp_send_all(dst_mac, ip, src_port, port, &snd_nxt, rcv_nxt,
                     (const unsigned char *)g_hdr, (unsigned int)req_len) != NET92_OK) {
        (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt, TCP_RST, NULL, 0);
        return NET92_ERR_CONN;
    }
    if (body_tx_len > 0) {
        if (tcp_send_all(dst_mac, ip, src_port, port, &snd_nxt, rcv_nxt,
                         (const unsigned char *)body, (unsigned int)body_tx_len) != NET92_OK) {
            (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt, TCP_RST, NULL, 0);
            return NET92_ERR_CONN;
        }
    }

    /* 3. Receive HTTP response: allow longer wait for live /ask, /store, /fix */
    timeout_ms = (is_post || (p_str[0] == '/' && p_str[1] == 'a' &&
                  p_str[2] == 's' && p_str[3] == 'k')) ? 60000UL : 10000UL;
    hdr_done = 0;
    hdr_len = 0;
    last4[0] = 0; last4[1] = 0; last4[2] = 0; last4[3] = 0;
    last_n = 0;
    body_len = 0;
    body_seen = 0L;
    content_len = -1L;
    status = 0;
    server_fin = 0;
    last_rx = GetTickCount();

    while ((unsigned long)(GetTickCount() - last_rx) < timeout_ms) {
        if (!tcp_poll_seg(ip, src_port, port, &seg_seq, &seg_ack, &seg_flags,
                          &seg_data, &seg_data_len)) {
            continue;
        }

        if (seg_flags & TCP_RST) {
            if (hdr_done) {
                break;
            }
            set_err("Connection reset by server");
            return NET92_ERR_CONN;
        }

        if (seg_data_len > 0) {
            if ((long)(seg_seq - rcv_nxt) > 0L) {
                /* Out-of-order: ask peer to retransmit expected seq */
                (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt,
                                   TCP_ACK, NULL, 0);
                continue;
            }
            trim = (int)(rcv_nxt - seg_seq);
            if (trim < (int)seg_data_len) {
                seg_data += trim;
                avail = seg_data_len - (unsigned int)trim;
                rcv_nxt += (unsigned long)avail;
                last_rx = GetTickCount();

                for (i = 0; i < avail; i++) {
                    if (!hdr_done) {
                        if (hdr_len < HTTP_HDR_CAP - 1) {
                            g_hdr[hdr_len++] = (char)seg_data[i];
                            g_hdr[hdr_len] = '\0';
                        }
                        last4[0] = last4[1];
                        last4[1] = last4[2];
                        last4[2] = last4[3];
                        last4[3] = seg_data[i];
                        if (last_n < 4) last_n++;
                        if ((last_n >= 4 &&
                             last4[0] == '\r' && last4[1] == '\n' &&
                             last4[2] == '\r' && last4[3] == '\n') ||
                            (last_n >= 2 &&
                             last4[2] == '\n' && last4[3] == '\n')) {
                            end_idx = find_hdr_end(g_hdr, hdr_len, &sep_len);
                            if (end_idx < 0) {
                                end_idx = hdr_len;
                            }
                            parse_http_headers(g_hdr, end_idx, &status, &content_len);
                            hdr_done = 1;
                        }
                    } else {
                        body_seen++;
                        if (body_len < out_max - 1) {
                            out_buf[body_len++] = (char)seg_data[i];
                        }
                    }
                }

                (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt,
                                   TCP_ACK, NULL, 0);
            } else {
                /* Duplicate segment: re-ACK */
                (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt,
                                   TCP_ACK, NULL, 0);
            }
        }

        if (seg_flags & TCP_FIN) {
            if (seg_seq + (unsigned long)seg_data_len == rcv_nxt) {
                rcv_nxt += 1UL;
            }
            server_fin = 1;
            (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt,
                               (unsigned char)(TCP_FIN | TCP_ACK), NULL, 0);
            break;
        }

        if (hdr_done && content_len >= 0L && body_seen >= content_len) {
            (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt,
                               (unsigned char)(TCP_FIN | TCP_ACK), NULL, 0);
            snd_nxt += 1UL;
            /* Briefly wait for peer FIN/ACK to close cleanly without retries */
            start = GetTickCount();
            while ((unsigned long)(GetTickCount() - start) < 250UL) {
                if (!tcp_poll_seg(ip, src_port, port, &seg_seq, &seg_ack,
                                  &seg_flags, &seg_data, &seg_data_len)) {
                    continue;
                }
                if (seg_flags & TCP_FIN) {
                    rcv_nxt = seg_seq + (unsigned long)seg_data_len + 1UL;
                    (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt,
                                       TCP_ACK, NULL, 0);
                    break;
                }
                if ((seg_flags & TCP_ACK) && seg_ack == snd_nxt) {
                    break;
                }
            }
            break;
        }
    }

    if (!server_fin && !hdr_done) {
        (void)tcp_send_seg(dst_mac, ip, src_port, port, snd_nxt, rcv_nxt, TCP_RST, NULL, 0);
        set_err("HTTP response timed out");
        return NET92_ERR_TIMEOUT;
    }

    out_buf[body_len] = '\0';
    if (out_status) *out_status = status;
    set_err("OK");
    return body_len;
}

/* Streaming TCP single-connection receive stash helpers */
static void tcp_stash_clear(void)
{
    g_tcp_rx_off = 0;
    g_tcp_rx_len = 0;
}

static unsigned int tcp_stash_append(const unsigned char *data, unsigned int len)
{
    unsigned int i;

    if (!data || len == 0) {
        return 0;
    }
    if (g_tcp_rx_len == 0) {
        g_tcp_rx_off = 0;
    } else if (g_tcp_rx_off > 0 && g_tcp_rx_off + g_tcp_rx_len + len > PKT_MAX) {
        for (i = 0; i < g_tcp_rx_len; i++) {
            g_tcp_rx[i] = g_tcp_rx[g_tcp_rx_off + i];
        }
        g_tcp_rx_off = 0;
    }
    if (g_tcp_rx_len + len > PKT_MAX) {
        return 0;
    }
    memcpy(g_tcp_rx + g_tcp_rx_off + g_tcp_rx_len, data, len);
    g_tcp_rx_len += len;
    return len;
}

static unsigned int tcp_stash_take(unsigned char *buf, unsigned int max_len)
{
    unsigned int n;

    if (!buf || g_tcp_rx_len == 0 || max_len == 0) {
        return 0;
    }
    n = g_tcp_rx_len;
    if (n > max_len) {
        n = max_len;
    }
    memcpy(buf, g_tcp_rx + g_tcp_rx_off, n);
    g_tcp_rx_off += n;
    g_tcp_rx_len -= n;
    if (g_tcp_rx_len == 0) {
        g_tcp_rx_off = 0;
    }
    return n;
}

int net92_tcp_connect(NET92_TCP *c, const unsigned char ip[4], unsigned int port, unsigned int timeout_ms)
{
    unsigned int src_port;
    unsigned long iss;
    unsigned long start_all;
    unsigned long elapsed;
    unsigned long remain;
    unsigned long per_try;
    unsigned long try_start;
    unsigned long seg_seq;
    unsigned long seg_ack;
    unsigned char seg_flags;
    const unsigned char *seg_data;
    unsigned int seg_data_len;
    int syn_try;

    if (!c || !ip || port == 0) {
        set_err("Invalid TCP connect parameters");
        return NET92_ERR_PARAM;
    }

    memset(c, 0, sizeof(*c));
    tcp_stash_clear();

    if (timeout_ms == 0) {
        timeout_ms = 5000U;
    }
    if (net92_init() != NET92_OK) {
        return NET92_ERR_HW;
    }
    if (arp_resolve(ip, c->dst_mac) != NET92_OK) {
        return NET92_ERR_ARP;
    }

    src_port = g_src_port++;
    if (src_port < 49152U || src_port > 60000U) {
        src_port = 49152U;
        g_src_port = 49153U;
    } else if (g_src_port > 60000U) {
        g_src_port = 49152U;
    }

    ip_copy(c->dst_ip, ip);
    c->src_port = src_port;
    c->dst_port = port;

    iss = ((unsigned long)GetTickCount() * 131UL) ^
          ((unsigned long)src_port << 12) ^
          ((unsigned long)g_ip_id << 8) ^
          0x19920301UL;
    c->snd_nxt = iss;
    c->rcv_nxt = 0UL;

    start_all = GetTickCount();
    for (syn_try = 0; syn_try < 3; syn_try++) {
        elapsed = (unsigned long)(GetTickCount() - start_all);
        if (elapsed >= (unsigned long)timeout_ms) {
            break;
        }
        remain = (unsigned long)timeout_ms - elapsed;
        per_try = (unsigned long)timeout_ms / 3UL;
        if (per_try < 1000UL) per_try = 1000UL;
        if (per_try > 2000UL) per_try = 2000UL;
        if (per_try > remain) per_try = remain;

        if (tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                         iss, 0UL, TCP_SYN, NULL, 0) != NET92_OK) {
            return NET92_ERR_HW;
        }

        try_start = GetTickCount();
        while ((unsigned long)(GetTickCount() - try_start) < per_try) {
            if (!tcp_poll_seg(c->dst_ip, c->src_port, c->dst_port,
                              &seg_seq, &seg_ack, &seg_flags,
                              &seg_data, &seg_data_len)) {
                continue;
            }
            if (seg_flags & TCP_RST) {
                if (!(seg_flags & TCP_ACK) || seg_ack == iss + 1UL) {
                    set_err("Connection refused (TCP RST)");
                    return NET92_ERR_CONN;
                }
                continue;
            }
            if ((seg_flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK) &&
                seg_ack == iss + 1UL) {
                c->snd_nxt = iss + 1UL;
                c->rcv_nxt = seg_seq + 1UL;
                c->open = 1;
                c->peer_fin = 0;
                (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                                   c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
                set_err("OK");
                return NET92_OK;
            }
        }
    }

    set_err("TCP connect timed out");
    return NET92_ERR_TIMEOUT;
}

int net92_tcp_send(NET92_TCP *c, const unsigned char *data, unsigned int len)
{
    unsigned int to_send;
    unsigned int offset;
    unsigned int chunk;
    unsigned int ovw_seen;
    unsigned int avail;
    unsigned long trim;
    unsigned long target_ack;
    unsigned long seg_seq;
    unsigned long seg_ack;
    unsigned long sent_at;
    long ack_delta;
    unsigned char seg_flags;
    const unsigned char *seg_data;
    unsigned int seg_data_len;
    int retries;
    int need_ack;

    if (!c || (!data && len > 0)) {
        set_err("Invalid TCP send parameters");
        return NET92_ERR_PARAM;
    }
    if (!c->open) {
        set_err("TCP connection not open");
        return NET92_ERR_CONN;
    }
    if (len == 0) {
        set_err("OK");
        return 0;
    }

    to_send = (len > 32767U) ? 32767U : len;
    offset = 0;
    ovw_seen = g_ovw_count;

    while (offset < to_send) {
        chunk = to_send - offset;
        if (chunk > TCP_MSS) {
            chunk = TCP_MSS;
        }
        target_ack = c->snd_nxt + (unsigned long)chunk;

        for (retries = 0; retries < 4; retries++) {
            if (tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                             c->snd_nxt, c->rcv_nxt,
                             (unsigned char)(TCP_ACK | TCP_PSH),
                             data + offset, chunk) != NET92_OK) {
                return NET92_ERR_HW;
            }
            sent_at = GetTickCount();
            while ((unsigned long)(GetTickCount() - sent_at) < 2000UL) {
                if (g_ovw_count != ovw_seen) {
                    ovw_seen = g_ovw_count;
                    (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                                       target_ack, c->rcv_nxt, TCP_ACK, NULL, 0);
                }
                if (!tcp_poll_seg(c->dst_ip, c->src_port, c->dst_port,
                                  &seg_seq, &seg_ack, &seg_flags,
                                  &seg_data, &seg_data_len)) {
                    continue;
                }
                if (seg_flags & TCP_RST) {
                    c->open = 0;
                    set_err("Connection reset during send");
                    return NET92_ERR_CONN;
                }

                need_ack = 0;
                if (seg_data_len > 0) {
                    if ((long)(seg_seq - c->rcv_nxt) > 0L) {
                        need_ack = 1;
                    } else {
                        trim = (unsigned long)(c->rcv_nxt - seg_seq);
                        if (trim < (unsigned long)seg_data_len) {
                            avail = seg_data_len - (unsigned int)trim;
                            if (tcp_stash_append(seg_data + (unsigned int)trim, avail) == avail) {
                                c->rcv_nxt += (unsigned long)avail;
                                need_ack = 1;
                            }
                        } else {
                            need_ack = 1;
                        }
                    }
                }
                if ((seg_flags & TCP_FIN) && !c->peer_fin) {
                    if (seg_seq + (unsigned long)seg_data_len == c->rcv_nxt) {
                        c->peer_fin = 1;
                        c->rcv_nxt += 1UL;
                        need_ack = 1;
                    } else if ((long)(seg_seq - c->rcv_nxt) > 0L) {
                        need_ack = 1;
                    }
                }
                if ((seg_flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK) &&
                    seg_seq + 1UL == c->rcv_nxt) {
                    need_ack = 1;
                }
                if (need_ack) {
                    (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                                       target_ack, c->rcv_nxt, TCP_ACK, NULL, 0);
                }

                if (seg_flags & TCP_ACK) {
                    ack_delta = (long)(seg_ack - c->snd_nxt);
                    if (ack_delta > 0L && (unsigned long)ack_delta <= (unsigned long)chunk) {
                        c->snd_nxt = seg_ack;
                        offset += (unsigned int)ack_delta;
                        goto next_tcp_chunk;
                    }
                }
            }
        }
        set_err("TCP send ACK timed out");
        return NET92_ERR_TIMEOUT;
next_tcp_chunk:
        ;
    }

    set_err("OK");
    return (int)to_send;
}

int net92_tcp_recv(NET92_TCP *c, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    unsigned int cap;
    unsigned int n;
    unsigned int avail;
    unsigned int accept_len;
    unsigned int copy_len;
    unsigned int leftover;
    unsigned int ovw_seen;
    unsigned long trim;
    unsigned long start;
    unsigned long seg_seq;
    unsigned long seg_ack;
    unsigned char seg_flags;
    const unsigned char *seg_data;
    unsigned int seg_data_len;

    if (!c || !buf || max_len == 0) {
        set_err("Invalid TCP recv parameters");
        return NET92_ERR_PARAM;
    }

    cap = (max_len > 32767U) ? 32767U : max_len;

    /* Always drain stashed bytes first (even if peer FIN has already arrived). */
    if (g_tcp_rx_len > 0) {
        n = tcp_stash_take(buf, cap);
        set_err("OK");
        return (int)n;
    }

    if (c->peer_fin) {
        set_err("OK");
        return 0;
    }
    if (!c->open) {
        set_err("TCP connection closed");
        return NET92_ERR_CONN;
    }

    start = GetTickCount();
    ovw_seen = g_ovw_count;

    do {
        if (g_ovw_count != ovw_seen) {
            ovw_seen = g_ovw_count;
            (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                               c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
        }

        if (!tcp_poll_seg(c->dst_ip, c->src_port, c->dst_port,
                          &seg_seq, &seg_ack, &seg_flags,
                          &seg_data, &seg_data_len)) {
            continue;
        }

        if (seg_flags & TCP_RST) {
            c->open = 0;
            set_err("Connection reset by peer");
            return NET92_ERR_CONN;
        }

        if (seg_data_len > 0) {
            if ((long)(seg_seq - c->rcv_nxt) > 0L) {
                /* Out-of-order: re-ACK expected rcv_nxt to prompt retransmit */
                (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                                   c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
                continue;
            }
            trim = (unsigned long)(c->rcv_nxt - seg_seq);
            if (trim < (unsigned long)seg_data_len) {
                seg_data += (unsigned int)trim;
                avail = seg_data_len - (unsigned int)trim;
                accept_len = avail;
                if (accept_len > cap + PKT_MAX) {
                    accept_len = cap + PKT_MAX;
                }
                copy_len = (accept_len > cap) ? cap : accept_len;
                memcpy(buf, seg_data, copy_len);
                leftover = accept_len - copy_len;
                if (leftover > 0) {
                    (void)tcp_stash_append(seg_data + copy_len, leftover);
                }
                c->rcv_nxt += (unsigned long)accept_len;
                if ((seg_flags & TCP_FIN) && accept_len == avail &&
                    seg_seq + (unsigned long)seg_data_len == c->rcv_nxt) {
                    c->peer_fin = 1;
                    c->rcv_nxt += 1UL;
                }
                (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                                   c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
                set_err("OK");
                return (int)copy_len;
            }
            /* Duplicate segment: fall through if it also carries an unacked FIN */
            if (!(seg_flags & TCP_FIN) || c->peer_fin ||
                seg_seq + (unsigned long)seg_data_len != c->rcv_nxt) {
                (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                                   c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
                continue;
            }
        }

        if (seg_flags & TCP_FIN) {
            if (seg_seq + (unsigned long)seg_data_len == c->rcv_nxt) {
                if (!c->peer_fin) {
                    c->peer_fin = 1;
                    c->rcv_nxt += 1UL;
                }
                (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                                   c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
                set_err("OK");
                return 0;
            }
            /* Out-of-order or old duplicate FIN: re-ACK expected rcv_nxt */
            (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                               c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
            continue;
        }

        if ((seg_flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK) &&
            seg_seq + 1UL == c->rcv_nxt) {
            (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                               c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
        }
    } while ((unsigned long)(GetTickCount() - start) < (unsigned long)timeout_ms);

    set_err("TCP recv timed out");
    return NET92_ERR_TIMEOUT;
}

int net92_tcp_recv_exact(NET92_TCP *c, unsigned char *buf, unsigned int len, unsigned int timeout_ms)
{
    unsigned int got;
    unsigned long start;
    unsigned long elapsed;
    unsigned long remain;
    int n;

    if (!c || (!buf && len > 0) || len > 32767U) {
        set_err("Invalid TCP recv_exact parameters");
        return NET92_ERR_PARAM;
    }
    if (len == 0) {
        set_err("OK");
        return 0;
    }

    got = 0;
    start = GetTickCount();
    while (got < len) {
        elapsed = (unsigned long)(GetTickCount() - start);
        if (got > 0 && g_tcp_rx_len == 0 && elapsed >= (unsigned long)timeout_ms) {
            set_err("TCP recv_exact timed out");
            return NET92_ERR_TIMEOUT;
        }
        remain = (elapsed < (unsigned long)timeout_ms)
                 ? ((unsigned long)timeout_ms - elapsed)
                 : 0UL;
        if (remain > 60000UL) {
            remain = 60000UL;
        }
        n = net92_tcp_recv(c, buf + got, len - got, (unsigned int)remain);
        if (n < 0) {
            return n;
        }
        if (n == 0) {
            if (got == 0) {
                return 0;
            }
            set_err("Unexpected EOF during TCP recv_exact");
            return NET92_ERR_CONN;
        }
        got += (unsigned int)n;
    }

    set_err("OK");
    return (int)got;
}

void net92_tcp_close(NET92_TCP *c)
{
    unsigned long start;
    unsigned long seg_seq;
    unsigned long seg_ack;
    unsigned long end_seq;
    unsigned char seg_flags;
    const unsigned char *seg_data;
    unsigned int seg_data_len;
    int got_ack;

    if (!c) {
        return;
    }
    tcp_stash_clear();
    if (!c->open) {
        c->peer_fin = 0;
        return;
    }

    (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                       c->snd_nxt, c->rcv_nxt,
                       (unsigned char)(TCP_FIN | TCP_ACK), NULL, 0);
    c->snd_nxt += 1UL;

    got_ack = 0;
    start = GetTickCount();
    while ((unsigned long)(GetTickCount() - start) < 350UL) {
        if (!tcp_poll_seg(c->dst_ip, c->src_port, c->dst_port,
                          &seg_seq, &seg_ack, &seg_flags,
                          &seg_data, &seg_data_len)) {
            continue;
        }
        if (seg_flags & TCP_RST) {
            break;
        }
        if ((seg_flags & TCP_ACK) && (long)(seg_ack - c->snd_nxt) >= 0L) {
            got_ack = 1;
        }
        if (seg_data_len > 0) {
            end_seq = seg_seq + (unsigned long)seg_data_len;
            if ((long)(end_seq - c->rcv_nxt) > 0L) {
                c->rcv_nxt = end_seq;
            }
            if (!(seg_flags & TCP_FIN)) {
                (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                                   c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
            }
        }
        if (seg_flags & TCP_FIN) {
            end_seq = seg_seq + (unsigned long)seg_data_len;
            if (end_seq == c->rcv_nxt && !c->peer_fin) {
                c->peer_fin = 1;
                c->rcv_nxt += 1UL;
            }
            (void)tcp_send_seg(c->dst_mac, c->dst_ip, c->src_port, c->dst_port,
                               c->snd_nxt, c->rcv_nxt, TCP_ACK, NULL, 0);
        }
        if (got_ack && c->peer_fin) {
            break;
        }
    }

    c->open = 0;
    c->peer_fin = 0;
}
