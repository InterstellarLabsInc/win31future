/*
 * HTTPD92.EXE - Passive Win16 HTTP/1.0 Server inside Windows 3.1
 *
 * Self-contained NE2000 port 0x300 polling TCP/80 listener (does NOT touch net92.c!).
 * Serves:
 *   GET /            -> Live HTML status dashboard (tasks, RAM, PORTMON.386, counters)
 *   GET /status      -> Same live HTML status page
 *   GET /api/status  -> JSON telemetry endpoint
 *   GET /screen.bmp  -> Live GetDIBits 320x200 4bpp Windows BMP desktop snapshot
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <conio.h>
#include <string.h>
#include <stdio.h>

#define ID_BTN_TOGGLE  301
#define ID_BTN_BMP     302
#define ID_BTN_COPY    303
#define ID_BTN_CLEAR   304
#define ID_LOG         305
#define IDT_POLL       1

/* PORTMON.386 ID */
#define PORTMON_ID     0x7A1A
#define PORTMON_SIG    0x504D3130UL

/* NE2000 I/O registers at 0x300 */
#define NE_BASE        0x300
#define NE_CMD         (NE_BASE + 0x00)
#define NE_PSTART      (NE_BASE + 0x01)
#define NE_PSTOP       (NE_BASE + 0x02)
#define NE_BNRY        (NE_BASE + 0x03)
#define NE_TPSR        (NE_BASE + 0x04)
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
#define NE_PAR0        (NE_BASE + 0x01)
#define NE_CURR        (NE_BASE + 0x07)
#define NE_MAR0        (NE_BASE + 0x08)

#define CR_STP         0x01
#define CR_STA         0x02
#define CR_TXP         0x04
#define CR_RD_READ     0x08
#define CR_RD_WRITE    0x10
#define CR_RD_ABORT    0x20
#define CR_PAGE0       0x00
#define CR_PAGE1       0x40
#define ISR_PRX        0x01
#define ISR_PTX        0x02
#define ISR_OVW        0x10
#define ISR_RDC        0x40

#define NE_TX_PAGE     0x40
#define NE_RX_START    0x4C
#define NE_RX_STOP     0x80

#define ETH_TYPE_IP    0x0800
#define ETH_TYPE_ARP   0x0806
#define IP_PROTO_ICMP  1
#define IP_PROTO_TCP   6
#define TCP_FIN        0x01
#define TCP_SYN        0x02
#define TCP_RST        0x04
#define TCP_PSH        0x08
#define TCP_ACK        0x10

#define PKT_MAX        1536
#define BMP_W          320
#define BMP_H          200
#define BMP_PIX_BYTES  ((unsigned long)(BMP_W / 2) * (unsigned long)BMP_H)
#define BMP_HDR_BYTES  (14UL + 40UL + 64UL)
#define BMP_TOTAL_CAP  (BMP_HDR_BYTES + BMP_PIX_BYTES + 256UL)

#define CS_LISTEN      0
#define CS_SYN_RCVD    1
#define CS_ESTAB       2
#define CS_CLOSING     3

#define HTTP_PORT      80

extern int FAR PASCAL CallPmApi(DWORD FAR *pEntry, WORD wFunc, DWORD FAR *pOut4);

typedef struct tagPORTMONSTAT {
    BOOL  present;
    DWORD hook_mask;
    DWORD cnt[6];
    DWORD total;
    DWORD api_calls;
} PORTMONSTAT;

static const unsigned char g_ip[4] = { 10, 0, 2, 15 };
static unsigned char g_mac[6];
static unsigned char g_next_pkt = NE_RX_START + 1;
static unsigned char g_rx[PKT_MAX];
static unsigned char g_tx[PKT_MAX];
static char          g_req[512];
static int           g_req_len = 0;

/* Single active passive TCP/80 session */
static int           g_cstate = CS_LISTEN;
static unsigned char g_peer_mac[6];
static unsigned char g_peer_ip[4];
static unsigned int  g_peer_port = 0;
static unsigned long g_snd_nxt = 0x19920001UL;
static unsigned long g_rcv_nxt = 0;
static unsigned long g_conn_tick = 0;
static unsigned int  g_ip_id = 1;

static int           g_nic_ok = 0;
static int           g_running = 1;
static unsigned long g_rx_pkts = 0;
static unsigned long g_tx_pkts = 0;
static unsigned long g_arp_hits = 0;
static unsigned long g_icmp_hits = 0;
static unsigned long g_http_hits = 0;
static unsigned long g_bmp_hits = 0;
static unsigned long g_start_tick = 0;
static unsigned long g_last_pm = 0;

static DWORD         g_pm_entry = 0;
static int           g_pm_checked = 0;
static PORTMONSTAT   g_pm;

static HINSTANCE     g_hInst;
static HWND          g_hWnd;
static HWND          g_hBtnToggle;
static HWND          g_hLog;
static HFONT         g_hFontUI;
static HGLOBAL       g_hResp;
static char          g_log[1536];
static char          g_status[112];

static unsigned int rd16(const unsigned char *p)
{
    return ((unsigned int)p[0] << 8) | (unsigned int)p[1];
}

static unsigned long rd32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8)  | (unsigned long)p[3];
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

static unsigned int csum_add(unsigned long sum, const unsigned char *buf, unsigned int len)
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
    return (unsigned int)((~csum_add(0UL, buf, len)) & 0xFFFFU);
}

static unsigned int tcp_csum(const unsigned char src_ip[4],
                             const unsigned char dst_ip[4],
                             const unsigned char *seg,
                             unsigned int len)
{
    unsigned long sum;
    sum = ((unsigned long)src_ip[0] << 8) | src_ip[1];
    sum += ((unsigned long)src_ip[2] << 8) | src_ip[3];
    sum += ((unsigned long)dst_ip[0] << 8) | dst_ip[1];
    sum += ((unsigned long)dst_ip[2] << 8) | dst_ip[3];
    sum += 6UL;
    sum += (unsigned long)len;
    while (sum >> 16) sum = (sum & 0xFFFFUL) + (sum >> 16);
    sum = (unsigned long)csum_add(sum, seg, len);
    return (unsigned int)((~sum) & 0xFFFFU);
}

static void append_log(const char *line)
{
    int cur;
    int add;
    int drop;
    cur = lstrlen(g_log);
    add = lstrlen(line) + 2;
    if (cur + add >= (int)sizeof(g_log) - 1) {
        drop = cur / 2;
        while (drop < cur && g_log[drop] != '\n') drop++;
        if (drop < cur) drop++;
        lstrcpy(g_log, g_log + drop);
    }
    lstrcat(g_log, line);
    lstrcat(g_log, "\r\n");
    if (g_hLog) {
        SetWindowText(g_hLog, g_log);
        SendMessage(g_hLog, EM_SETSEL, 0, MAKELONG(lstrlen(g_log), lstrlen(g_log)));
    }
}

static DWORD get_vxd_pm_api(WORD wDevId)
{
    WORD lo;
    WORD hi;
    lo = 0; hi = 0;
    _asm {
        mov ax, 1684h
        mov bx, wDevId
        xor di, di
        mov es, di
        int 2Fh
        mov lo, di
        mov hi, es
    }
    return MAKELONG(lo, hi);
}

static void poll_portmon(void)
{
    DWORD out[4];
    DWORD wf;

    wf = GetWinFlags();
    if (!g_pm_checked) {
        g_pm_checked = 1;
        g_pm_entry = (wf & WF_ENHANCED) ? get_vxd_pm_api(PORTMON_ID) : 0;
    }
    g_pm.present = FALSE;
    if (g_pm_entry) {
        out[0] = out[1] = out[2] = out[3] = 0;
        CallPmApi((DWORD FAR *)g_pm_entry, 0, (DWORD FAR *)out);
        if (out[0] == PORTMON_SIG) {
            g_pm.present = TRUE;
            g_pm.hook_mask = out[1];
            g_pm.cnt[0] = out[2];
            g_pm.cnt[1] = out[3];
            out[0] = out[1] = out[2] = out[3] = 0;
            CallPmApi((DWORD FAR *)g_pm_entry, 1, (DWORD FAR *)out);
            g_pm.cnt[2] = out[1];
            g_pm.cnt[3] = out[2];
            g_pm.cnt[4] = out[3];
            out[0] = out[1] = out[2] = out[3] = 0;
            CallPmApi((DWORD FAR *)g_pm_entry, 2, (DWORD FAR *)out);
            g_pm.cnt[5] = out[1];
            g_pm.total = out[2];
            g_pm.api_calls = out[3];
        }
    }
}

static void ne_read(unsigned int addr, unsigned char *dst, unsigned int len)
{
    unsigned int count;
    unsigned int i;
    unsigned int w;
    if (len == 0) return;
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

static void ne_write(unsigned int addr, const unsigned char *src, unsigned int len)
{
    unsigned int count;
    unsigned int i;
    unsigned int w;
    unsigned long t0;
    if (len == 0) return;
    count = (len + 1U) & ~1U;
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, ISR_RDC);
    outp(NE_RBCR0, (unsigned char)(count & 0xFF));
    outp(NE_RBCR1, (unsigned char)((count >> 8) & 0xFF));
    outp(NE_RSAR0, (unsigned char)(addr & 0xFF));
    outp(NE_RSAR1, (unsigned char)((addr >> 8) & 0xFF));
    outp(NE_CMD, CR_PAGE0 | CR_RD_WRITE | CR_STA);
    for (i = 0; i < count; i += 2) {
        w = (unsigned int)src[i];
        if (i + 1 < len) w |= ((unsigned int)src[i + 1] << 8);
        outpw(NE_DATA, w);
    }
    t0 = GetTickCount();
    while (((inp(NE_ISR) & ISR_RDC) == 0) && ((unsigned long)(GetTickCount() - t0) < 100UL)) {
        (void)inp(0x80);
    }
    outp(NE_ISR, ISR_RDC);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
}

static void ne_send(unsigned char *frame, unsigned int len)
{
    unsigned int tx_len;
    unsigned long t0;
    if (!g_nic_ok || len > 1514) return;
    tx_len = len;
    while (tx_len < 60) frame[tx_len++] = 0;
    t0 = GetTickCount();
    while (((inp(NE_CMD) & CR_TXP) != 0) && ((unsigned long)(GetTickCount() - t0) < 150UL)) {
        (void)inp(0x80);
    }
    outp(NE_ISR, ISR_PTX);
    ne_write(((unsigned int)NE_TX_PAGE) << 8, frame, tx_len);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_TPSR, NE_TX_PAGE);
    outp(NE_TBCR0, (unsigned char)(tx_len & 0xFF));
    outp(NE_TBCR1, (unsigned char)((tx_len >> 8) & 0xFF));
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA | CR_TXP);
    t0 = GetTickCount();
    while (((inp(NE_CMD) & CR_TXP) != 0) && ((unsigned long)(GetTickCount() - t0) < 200UL)) {
        (void)inp(0x80);
    }
    outp(NE_ISR, ISR_PTX);
    g_tx_pkts++;
}

static int ne_init_srv(void)
{
    unsigned char v;
    unsigned char prom[32];
    unsigned int i;
    unsigned long t0;

    v = (unsigned char)inp(NE_RESET);
    outp(NE_RESET, v);
    t0 = GetTickCount();
    while (((inp(NE_ISR) & 0x80) == 0) && ((unsigned long)(GetTickCount() - t0) < 200UL)) {
        (void)inp(0x80);
    }
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STP);
    if (inp(NE_CMD) == 0xFF) {
        return 0;
    }
    outp(NE_DCR, 0x49);
    outp(NE_RBCR0, 0);
    outp(NE_RBCR1, 0);
    outp(NE_RCR, 0x20);
    outp(NE_TCR, 0x02);
    outp(NE_TPSR, NE_TX_PAGE);
    outp(NE_PSTART, NE_RX_START);
    outp(NE_PSTOP, NE_RX_STOP);
    outp(NE_BNRY, NE_RX_START);
    outp(NE_ISR, 0xFF);
    outp(NE_IMR, 0x00);

    ne_read(0x0000, prom, 32);
    if (prom[0] == 0xFF && prom[1] == 0xFF && prom[2] == 0xFF && prom[3] == 0xFF) {
        return 0;
    }
    if (prom[0] == prom[1] && prom[2] == prom[3]) {
        for (i = 0; i < 6; i++) g_mac[i] = prom[i * 2];
    } else {
        for (i = 0; i < 6; i++) g_mac[i] = prom[i];
    }
    if ((g_mac[0] | g_mac[1] | g_mac[2] | g_mac[3] | g_mac[4] | g_mac[5]) == 0) {
        g_mac[0] = 0xAC; g_mac[1] = 0xDE; g_mac[2] = 0x48;
        g_mac[3] = 0x31; g_mac[4] = 0x80; g_mac[5] = 0x92;
    }

    g_next_pkt = NE_RX_START + 1;
    outp(NE_CMD, CR_PAGE1 | CR_RD_ABORT | CR_STP);
    for (i = 0; i < 6; i++) outp(NE_PAR0 + i, g_mac[i]);
    outp(NE_CURR, g_next_pkt);
    for (i = 0; i < 8; i++) outp(NE_MAR0 + i, 0x00);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    outp(NE_ISR, 0xFF);
    outp(NE_RCR, 0x04);
    outp(NE_TCR, 0x00);
    g_nic_ok = 1;
    return 1;
}

static int ne_poll(void)
{
    unsigned char curr;
    unsigned char isr;
    unsigned char hdr[4];
    unsigned char next_pkt;
    unsigned int raw_len;
    unsigned int pkt_len;
    unsigned int sa;
    unsigned int ea;
    unsigned int fl;
    unsigned int bnry;

    if (!g_nic_ok) return 0;
    isr = (unsigned char)inp(NE_ISR);
    if (isr & ISR_OVW) {
        outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STP);
        outp(NE_RBCR0, 0); outp(NE_RBCR1, 0);
        outp(NE_TCR, 0x02);
        outp(NE_BNRY, NE_RX_START);
        g_next_pkt = NE_RX_START + 1;
        outp(NE_CMD, CR_PAGE1 | CR_RD_ABORT | CR_STP);
        outp(NE_CURR, g_next_pkt);
        outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
        outp(NE_ISR, 0xFF);
        outp(NE_RCR, 0x04);
        outp(NE_TCR, 0x00);
        return 0;
    }
    outp(NE_CMD, CR_PAGE1 | CR_RD_ABORT | CR_STA);
    curr = (unsigned char)inp(NE_CURR);
    outp(NE_CMD, CR_PAGE0 | CR_RD_ABORT | CR_STA);
    if (curr == g_next_pkt) {
        if (isr & ISR_PRX) outp(NE_ISR, ISR_PRX);
        return 0;
    }
    ne_read(((unsigned int)g_next_pkt) << 8, hdr, 4);
    next_pkt = hdr[1];
    raw_len = (unsigned int)hdr[2] | ((unsigned int)hdr[3] << 8);
    if (next_pkt < NE_RX_START || next_pkt >= NE_RX_STOP ||
        (hdr[0] & 0x01) == 0 || raw_len < 18 || raw_len > (PKT_MAX + 4)) {
        g_next_pkt = curr;
        bnry = (curr == NE_RX_START) ? (NE_RX_STOP - 1) : (curr - 1);
        outp(NE_BNRY, (unsigned char)bnry);
        outp(NE_ISR, ISR_PRX);
        return 0;
    }
    pkt_len = raw_len - 4;
    if (pkt_len > PKT_MAX) pkt_len = PKT_MAX;
    sa = (((unsigned int)g_next_pkt) << 8) + 4U;
    ea = ((unsigned int)NE_RX_STOP) << 8;
    if (sa + pkt_len <= ea) {
        ne_read(sa, g_rx, pkt_len);
    } else {
        fl = ea - sa;
        ne_read(sa, g_rx, fl);
        ne_read(((unsigned int)NE_RX_START) << 8, g_rx + fl, pkt_len - fl);
    }
    g_next_pkt = next_pkt;
    bnry = (next_pkt == NE_RX_START) ? (NE_RX_STOP - 1) : (next_pkt - 1);
    outp(NE_BNRY, (unsigned char)bnry);
    outp(NE_ISR, ISR_PRX);
    g_rx_pkts++;
    return (int)pkt_len;
}

static void send_tcp_seg(unsigned char flags, const unsigned char *payload, unsigned int plen)
{
    unsigned int ip_len;
    unsigned int tcp_len;
    unsigned char *ip;
    unsigned char *tcp;
    int i;

    if (plen > 1180) plen = 1180;
    tcp_len = 20 + plen;
    ip_len = 20 + tcp_len;

    for (i = 0; i < 6; i++) {
        g_tx[i] = g_peer_mac[i];
        g_tx[6 + i] = g_mac[i];
    }
    wr16(g_tx + 12, ETH_TYPE_IP);

    ip = g_tx + 14;
    ip[0] = 0x45; ip[1] = 0;
    wr16(ip + 2, ip_len);
    wr16(ip + 4, g_ip_id++);
    wr16(ip + 6, 0x4000);
    ip[8] = 64; ip[9] = IP_PROTO_TCP;
    wr16(ip + 10, 0);
    memcpy(ip + 12, g_ip, 4);
    memcpy(ip + 16, g_peer_ip, 4);
    wr16(ip + 10, inet_csum(ip, 20));

    tcp = ip + 20;
    wr16(tcp + 0, HTTP_PORT);
    wr16(tcp + 2, g_peer_port);
    wr32(tcp + 4, g_snd_nxt);
    wr32(tcp + 8, g_rcv_nxt);
    tcp[12] = 0x50;
    tcp[13] = flags;
    wr16(tcp + 14, 2048);
    wr16(tcp + 16, 0);
    wr16(tcp + 18, 0);
    if (plen > 0 && payload) {
        memcpy(tcp + 20, payload, plen);
    }
    wr16(tcp + 16, tcp_csum(g_ip, g_peer_ip, tcp, tcp_len));

    ne_send(g_tx, 14 + ip_len);
    if (plen > 0) g_snd_nxt += (unsigned long)plen;
    if (flags & (TCP_SYN | TCP_FIN)) g_snd_nxt += 1UL;
}

static void send_far_http_stream(const char *hdr, const unsigned char FAR *body, unsigned long blen)
{
    unsigned char chunk[1024];
    unsigned long sent;
    unsigned long rem;
    unsigned int hlen;
    unsigned int n;
    unsigned int k;

    hlen = (unsigned int)lstrlen(hdr);
    send_tcp_seg(TCP_ACK | TCP_PSH, (const unsigned char *)hdr, hlen);
    sent = 0;
    while (sent < blen) {
        rem = blen - sent;
        n = (rem > sizeof(chunk)) ? (unsigned int)sizeof(chunk) : (unsigned int)rem;
        for (k = 0; k < n; k++) chunk[k] = body[sent + k];
        send_tcp_seg(TCP_ACK, chunk, n);
        sent += (unsigned long)n;
        /* Brief pace so libslirp consumes smoothly */
        (void)inp(0x80);
    }
    send_tcp_seg(TCP_FIN | TCP_ACK, NULL, 0);
    g_cstate = CS_CLOSING;
    g_conn_tick = GetTickCount();
}

/* Capture desktop into 320x200 4bpp standard Windows BMP in far buffer */
static unsigned long capture_bmp_4bpp(unsigned char FAR *out_buf)
{
    HDC hScr;
    HDC hMem;
    HBITMAP hBmp;
    HBITMAP hOld;
    int sw;
    int sh;
    struct {
        BITMAPINFOHEADER bmiHeader;
        RGBQUAD          bmiColors[16];
    } bi;
    BITMAPFILEHEADER bfh;
    unsigned char FAR *p;
    static unsigned char pal16[16][3] = {
        {0,0,0}, {128,0,0}, {0,128,0}, {128,128,0},
        {0,0,128}, {128,0,128}, {0,128,128}, {192,192,192},
        {128,128,128}, {255,0,0}, {0,255,0}, {255,255,0},
        {0,0,255}, {255,0,255}, {0,255,255}, {255,255,255}
    };
    int i;

    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = BMP_W;
    bi.bmiHeader.biHeight = BMP_H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 4;
    bi.bmiHeader.biCompression = BI_RGB;
    bi.bmiHeader.biSizeImage = BMP_PIX_BYTES;
    for (i = 0; i < 16; i++) {
        bi.bmiColors[i].rgbRed   = pal16[i][0];
        bi.bmiColors[i].rgbGreen = pal16[i][1];
        bi.bmiColors[i].rgbBlue  = pal16[i][2];
    }

    hScr = GetDC(NULL);
    if (!hScr) return 0;
    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    hMem = CreateCompatibleDC(hScr);
    hBmp = CreateCompatibleBitmap(hScr, BMP_W, BMP_H);
    hOld = SelectObject(hMem, hBmp);
    StretchBlt(hMem, 0, 0, BMP_W, BMP_H, hScr, 0, 0, sw, sh, SRCCOPY);
    SelectObject(hMem, hOld);

    bfh.bfType = 0x4D42;
    bfh.bfSize = BMP_HDR_BYTES + BMP_PIX_BYTES;
    bfh.bfReserved1 = 0;
    bfh.bfReserved2 = 0;
    bfh.bfOffBits = BMP_HDR_BYTES;

    p = out_buf;
    _fmemcpy(p, &bfh, 14); p += 14;
    _fmemcpy(p, &bi.bmiHeader, 40); p += 40;
    _fmemcpy(p, bi.bmiColors, 64); p += 64;
    GetDIBits(hMem, hBmp, 0, BMP_H, p, (BITMAPINFO FAR *)&bi, DIB_RGB_COLORS);

    DeleteObject(hBmp);
    DeleteDC(hMem);
    ReleaseDC(NULL, hScr);
    return BMP_HDR_BYTES + BMP_PIX_BYTES;
}

static void handle_http_request(void)
{
    char hdr[192];
    char body[1024];
    char logmsg[96];
    unsigned char FAR *resp;
    unsigned long blen;
    unsigned long uptime_s;
    unsigned long free_kb;
    UINT tasks;
    UINT gdi_free;
    UINT usr_free;
    int is_bmp;
    int is_json;

    g_http_hits++;
    is_bmp = (strncmp(g_req, "GET /screen.bmp", 15) == 0);
    is_json = (strncmp(g_req, "GET /api/status", 15) == 0);
    poll_portmon();

    if (is_bmp) {
        g_bmp_hits++;
        resp = (unsigned char FAR *)GlobalLock(g_hResp);
        if (resp) {
            blen = capture_bmp_4bpp(resp);
            sprintf(hdr, "HTTP/1.0 200 OK\r\nContent-Type: image/bmp\r\n"
                         "Content-Length: %lu\r\nConnection: close\r\n\r\n", blen);
            send_far_http_stream(hdr, resp, blen);
            GlobalUnlock(g_hResp);
            wsprintf(logmsg, "200 GET /screen.bmp (%lu B)", blen);
            append_log(logmsg);
        }
        return;
    }

    uptime_s = (GetTickCount() - g_start_tick) / 1000UL;
    free_kb = GetFreeSpace(0) / 1024UL;
    tasks = GetNumTasks();
    gdi_free = GetFreeSystemResources(GFSR_GDIRESOURCES);
    usr_free = GetFreeSystemResources(GFSR_USERRESOURCES);

    if (is_json) {
        sprintf(body,
                "{\"server\":\"HTTPD92\",\"ip\":\"10.0.2.15\",\"uptime_s\":%lu,"
                "\"tasks\":%u,\"free_kb\":%lu,\"gdi_pct\":%u,\"user_pct\":%u,"
                "\"rx_pkts\":%lu,\"tx_pkts\":%lu,\"http_hits\":%lu,\"bmp_hits\":%lu,"
                "\"portmon\":%d,\"pm_hits\":%lu,\"pm_3c8\":%lu,\"pm_3c9\":%lu,"
                "\"pm_388\":%lu,\"pm_389\":%lu,\"pm_040\":%lu,\"pm_060\":%lu}",
                uptime_s, tasks, free_kb, gdi_free, usr_free,
                g_rx_pkts, g_tx_pkts, g_http_hits, g_bmp_hits,
                g_pm.present ? 1 : 0, g_pm.total,
                g_pm.cnt[0], g_pm.cnt[1], g_pm.cnt[2],
                g_pm.cnt[3], g_pm.cnt[4], g_pm.cnt[5]);
        sprintf(hdr, "HTTP/1.0 200 OK\r\nContent-Type: application/json\r\n"
                     "Content-Length: %u\r\nConnection: close\r\n\r\n", (unsigned int)strlen(body));
        send_far_http_stream(hdr, (const unsigned char FAR *)body, (unsigned long)strlen(body));
        append_log("200 GET /api/status");
        return;
    }

    sprintf(body,
            "<html><head><title>Windows 3.1 HTTPD92</title>"
            "<meta http-equiv=\"refresh\" content=\"5\"></head>"
            "<body bgcolor=\"#001830\" text=\"#d8f8e8\" link=\"#66ffcc\">"
            "<h2>Windows 3.1 Live HTTP Server (HTTPD92)</h2>"
            "<p>IP: 10.0.2.15:80 | Uptime: %lu s | Tasks: %u | Free RAM: %lu KB | "
            "GDI: %u%% | USER: %u%%</p>"
            "<p>NE2000 RX=%lu TX=%lu ARP=%lu ICMP=%lu HTTP=%lu BMP=%lu</p>"
            "<p>PORTMON.386: %s | Hits=%lu API=%lu | "
            "3C8=%lu 3C9=%lu 388=%lu 389=%lu 040=%lu 060=%lu</p>"
            "<p><a href=\"/api/status\">/api/status (JSON)</a> | "
            "<a href=\"/screen.bmp\">/screen.bmp (Live Desktop)</a></p>"
            "<img src=\"/screen.bmp\" width=\"320\" height=\"200\" border=\"1\">"
            "</body></html>",
            uptime_s, tasks, free_kb, gdi_free, usr_free,
            g_rx_pkts, g_tx_pkts, g_arp_hits, g_icmp_hits, g_http_hits, g_bmp_hits,
            g_pm.present ? "ONLINE" : "OFFLINE", g_pm.total, g_pm.api_calls,
            g_pm.cnt[0], g_pm.cnt[1], g_pm.cnt[2],
            g_pm.cnt[3], g_pm.cnt[4], g_pm.cnt[5]);
    sprintf(hdr, "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n"
                 "Content-Length: %u\r\nConnection: close\r\n\r\n", (unsigned int)strlen(body));
    send_far_http_stream(hdr, (const unsigned char FAR *)body, (unsigned long)strlen(body));
    append_log("200 GET / (HTML status)");
}

static void process_frame(int len)
{
    unsigned int etype;
    const unsigned char *ip;
    const unsigned char *arp;
    unsigned int ihl;
    unsigned int tot;
    const unsigned char *tcp;
    unsigned int thl;
    unsigned char flags;
    unsigned int dport;
    unsigned int plen;
    const unsigned char *pld;
    unsigned long seq;
    int i;

    if (len < 14) return;
    etype = rd16(g_rx + 12);

    /* ARP reply for our IP 10.0.2.15 */
    if (etype == ETH_TYPE_ARP && len >= 42) {
        arp = g_rx + 14;
        if (rd16(arp + 6) == 1 && memcmp(arp + 24, g_ip, 4) == 0) {
            g_arp_hits++;
            memcpy(g_tx, g_rx + 6, 6);
            memcpy(g_tx + 6, g_mac, 6);
            wr16(g_tx + 12, ETH_TYPE_ARP);
            wr16(g_tx + 14, 1);
            wr16(g_tx + 16, ETH_TYPE_IP);
            g_tx[18] = 6; g_tx[19] = 4;
            wr16(g_tx + 20, 2);
            memcpy(g_tx + 22, g_mac, 6);
            memcpy(g_tx + 28, g_ip, 4);
            memcpy(g_tx + 32, arp + 8, 6);
            memcpy(g_tx + 38, arp + 14, 4);
            ne_send(g_tx, 42);
        }
        return;
    }

    if (etype != ETH_TYPE_IP || len < 34) return;
    ip = g_rx + 14;
    if ((ip[0] >> 4) != 4) return;
    if (memcmp(ip + 16, g_ip, 4) != 0) return;
    ihl = (unsigned int)(ip[0] & 0x0F) * 4U;
    tot = rd16(ip + 2);
    if (ihl < 20 || tot > (unsigned int)(len - 14)) return;

    /* ICMP Echo Reply */
    if (ip[9] == IP_PROTO_ICMP && tot >= ihl + 8 && ip[ihl] == 8) {
        g_icmp_hits++;
        memcpy(g_tx, g_rx + 6, 6);
        memcpy(g_tx + 6, g_mac, 6);
        wr16(g_tx + 12, ETH_TYPE_IP);
        memcpy(g_tx + 14, ip, tot);
        memcpy(g_tx + 14 + 12, g_ip, 4);
        memcpy(g_tx + 14 + 16, ip + 12, 4);
        wr16(g_tx + 14 + 10, 0);
        wr16(g_tx + 14 + 10, inet_csum(g_tx + 14, ihl));
        g_tx[14 + ihl] = 0;
        wr16(g_tx + 14 + ihl + 2, 0);
        wr16(g_tx + 14 + ihl + 2, inet_csum(g_tx + 14 + ihl, tot - ihl));
        ne_send(g_tx, 14 + tot);
        return;
    }

    /* Minimal passive TCP/80 listener */
    if (ip[9] != IP_PROTO_TCP || tot < ihl + 20) return;
    tcp = ip + ihl;
    dport = rd16(tcp + 2);
    if (dport != HTTP_PORT) return;
    thl = (unsigned int)((tcp[12] >> 4) & 0x0F) * 4U;
    if (thl < 20 || ihl + thl > tot) return;
    flags = tcp[13];
    seq = rd32(tcp + 4);
    plen = tot - ihl - thl;
    pld = tcp + thl;

    if (flags & TCP_RST) {
        g_cstate = CS_LISTEN;
        g_req_len = 0;
        return;
    }
    if (flags & TCP_SYN) {
        memcpy(g_peer_mac, g_rx + 6, 6);
        memcpy(g_peer_ip, ip + 12, 4);
        g_peer_port = rd16(tcp + 0);
        g_rcv_nxt = seq + 1UL;
        g_snd_nxt = 0x19920001UL + GetTickCount();
        g_req_len = 0;
        g_cstate = CS_SYN_RCVD;
        g_conn_tick = GetTickCount();
        send_tcp_seg(TCP_SYN | TCP_ACK, NULL, 0);
        return;
    }
    if (g_cstate == CS_LISTEN) return;
    if (rd16(tcp + 0) != g_peer_port || memcmp(ip + 12, g_peer_ip, 4) != 0) return;

    if (g_cstate == CS_SYN_RCVD && (flags & TCP_ACK)) {
        g_cstate = CS_ESTAB;
    }
    if (plen > 0 && g_cstate == CS_ESTAB) {
        for (i = 0; i < (int)plen && g_req_len < (int)sizeof(g_req) - 1; i++) {
            g_req[g_req_len++] = (char)pld[i];
        }
        g_req[g_req_len] = '\0';
        g_rcv_nxt = seq + (unsigned long)plen;
        send_tcp_seg(TCP_ACK, NULL, 0);
        if (strstr(g_req, "\r\n\r\n") != NULL || strstr(g_req, "\n\n") != NULL) {
            handle_http_request();
            g_req_len = 0;
        }
    } else if (flags & TCP_FIN) {
        g_rcv_nxt = seq + 1UL;
        send_tcp_seg(TCP_ACK, NULL, 0);
        g_cstate = CS_LISTEN;
    }
}

static void save_test_bmp(void)
{
    unsigned char FAR *resp;
    unsigned long sz;
    HFILE hf;
    char msg[96];

    resp = (unsigned char FAR *)GlobalLock(g_hResp);
    if (!resp) return;
    sz = capture_bmp_4bpp(resp);
    hf = _lcreat("C:\\LOGS\\HTTPD92.BMP", 0);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, (LPCSTR)resp, (UINT)sz);
        _lclose(hf);
        wsprintf(msg, "Saved C:\\LOGS\\HTTPD92.BMP (%lu B)", sz);
    } else {
        wsprintf(msg, "Captured BMP (%lu B) - save failed", sz);
    }
    GlobalUnlock(g_hResp);
    append_log(msg);
    lstrcpy(g_status, msg);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void copy_url(void)
{
    HGLOBAL hg;
    char FAR *p;
    if (!OpenClipboard(g_hWnd)) return;
    EmptyClipboard();
    hg = GlobalAlloc(GMEM_MOVEABLE, 32);
    if (hg) {
        p = (char FAR *)GlobalLock(hg);
        lstrcpy(p, "http://10.0.2.15/");
        GlobalUnlock(hg);
        SetClipboardData(CF_TEXT, hg);
    }
    CloseClipboard();
    append_log("Copied http://10.0.2.15/ to clipboard");
}

static void paint_ui(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HFONT oldf;
    HBRUSH hBr;
    char buf[120];
    unsigned long free_kb;

    hdc = BeginPaint(hWnd, &ps);
    oldf = SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);

    hBr = CreateSolidBrush(g_nic_ok && g_running ? RGB(0, 96, 48) : RGB(96, 32, 0));
    rc.left = 8; rc.top = 6; rc.right = 532; rc.bottom = 32;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(255, 255, 255));
    if (g_nic_ok && g_running) {
        sprintf(buf, "HTTPD92  |  LISTENING 10.0.2.15:80  MAC %02X:%02X:%02X:%02X:%02X:%02X",
                g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5]);
    } else if (!g_nic_ok) {
        lstrcpy(buf, "HTTPD92  |  NE2000 0x300 OFFLINE (check dosbox-run-net.conf)");
    } else {
        lstrcpy(buf, "HTTPD92  |  PAUSED");
    }
    TextOut(hdc, 14, 12, buf, lstrlen(buf));

    hBr = CreateSolidBrush(RGB(18, 26, 36));
    rc.left = 8; rc.top = 66; rc.right = 532; rc.bottom = 172;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    free_kb = GetFreeSpace(0) / 1024UL;
    SetTextColor(hdc, RGB(0, 255, 192));
    sprintf(buf, "RX=%lu  TX=%lu  ARP=%lu  ICMP=%lu  HTTP=%lu  BMP=%lu",
            g_rx_pkts, g_tx_pkts, g_arp_hits, g_icmp_hits, g_http_hits, g_bmp_hits);
    TextOut(hdc, 16, 74, buf, lstrlen(buf));
    SetTextColor(hdc, RGB(220, 232, 244));
    sprintf(buf, "Tasks=%u  FreeRAM=%lu KB  GDI=%u%%  USER=%u%%  Uptime=%lu s",
            GetNumTasks(), free_kb,
            GetFreeSystemResources(GFSR_GDIRESOURCES),
            GetFreeSystemResources(GFSR_USERRESOURCES),
            (GetTickCount() - g_start_tick) / 1000UL);
    TextOut(hdc, 16, 94, buf, lstrlen(buf));
    SetTextColor(hdc, g_pm.present ? RGB(120, 255, 140) : RGB(255, 180, 90));
    sprintf(buf, "PORTMON.386: %s  Hits=%lu  API=%lu  Mask=0x%02lX",
            g_pm.present ? "ONLINE" : "OFFLINE", g_pm.total, g_pm.api_calls, g_pm.hook_mask);
    TextOut(hdc, 16, 114, buf, lstrlen(buf));
    SetTextColor(hdc, RGB(180, 210, 230));
    sprintf(buf, "3C8=%lu  3C9=%lu  388=%lu  389=%lu  040=%lu  060=%lu",
            g_pm.cnt[0], g_pm.cnt[1], g_pm.cnt[2], g_pm.cnt[3], g_pm.cnt[4], g_pm.cnt[5]);
    TextOut(hdc, 16, 132, buf, lstrlen(buf));
    SetTextColor(hdc, RGB(255, 220, 100));
    lstrcpy(buf, "Endpoints: /   /status   /api/status   /screen.bmp");
    TextOut(hdc, 16, 150, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(0, 0, 80));
    TextOut(hdc, 12, 344, g_status, lstrlen(g_status));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    int n;
    int loops;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(ANSI_FIXED_FONT);
        g_start_tick = GetTickCount();

        g_hBtnToggle = CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    10, 38, 72, 22, hWnd, (HMENU)ID_BTN_TOGGLE, g_hInst, NULL);
        CreateWindow("BUTTON", "Test BMP", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     88, 38, 82, 22, hWnd, (HMENU)ID_BTN_BMP, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy URL", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     176, 38, 82, 22, hWnd, (HMENU)ID_BTN_COPY, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear Log", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     264, 38, 84, 22, hWnd, (HMENU)ID_BTN_CLEAR, g_hInst, NULL);
        g_hLog = CreateWindow("EDIT", "",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                              ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                              8, 180, 524, 156, hWnd, (HMENU)ID_LOG, g_hInst, NULL);
        SendMessage(g_hLog, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        g_hResp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, BMP_TOTAL_CAP);
        poll_portmon();
        if (ne_init_srv()) {
            append_log("NE2000 initialized at 0x300 (polling RX ring, no IRQ)");
            append_log("Listening on 10.0.2.15:80 (/, /api/status, /screen.bmp)");
            lstrcpy(g_status, "HTTPD92 ready (own NE2000 stack, net92.c untouched)");
        } else {
            append_log("NE2000 not detected at 0x300 - local BMP test still works");
            lstrcpy(g_status, "NE2000 offline - start DOSBox-X with NE2000 enabled");
        }
        SetTimer(hWnd, IDT_POLL, 50, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_TOGGLE:
            g_running = !g_running;
            SetWindowText(g_hBtnToggle, g_running ? "Pause" : "Resume");
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_BTN_BMP:
            save_test_bmp();
            break;
        case ID_BTN_COPY:
            copy_url();
            break;
        case ID_BTN_CLEAR:
            g_log[0] = '\0';
            SetWindowText(g_hLog, "");
            break;
        }
        return 0;

    case WM_TIMER:
        if (wParam == IDT_POLL) {
            if (g_running && g_nic_ok) {
                for (loops = 0; loops < 8; loops++) {
                    n = ne_poll();
                    if (n <= 0) break;
                    process_frame(n);
                }
                if (g_cstate != CS_LISTEN && (unsigned long)(GetTickCount() - g_conn_tick) > 4000UL) {
                    g_cstate = CS_LISTEN;
                    g_req_len = 0;
                }
            }
            if ((GetTickCount() - g_last_pm) >= 600UL) {
                g_last_pm = GetTickCount();
                poll_portmon();
                InvalidateRect(hWnd, NULL, FALSE);
            }
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_POLL);
        if (g_hResp) GlobalFree(g_hResp);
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
    (void)hPrev;
    (void)lpCmd;

    g_hInst = hInst;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Httpd92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Httpd92Class", "HTTPD92 - Passive Win16 HTTP Server",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                        80, 70, 548, 392, NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
