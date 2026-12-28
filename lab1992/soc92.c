/*
 * SOC92.EXE - Phosphor-Green 800x600x256 CRT Threat Radar & RDAP/ASN Inspector
 *
 * Features:
 *   - Live sweeping CRT radar arc (integer 256-entry sin/cos LUT, zero FPU)
 *   - Direct https://rdap.org/ip/<IP> lookup over tls92 (follows 301/302/307/308
 *     redirects to rdap.apnic.net / rdap.arin.net / etc.)
 *   - ICMP ping via net92_ping + 32-sample phosphor-green RTT sparkline
 *   - Real TLS 1.3 record/handshake stats (cipher 0x1303, TX/RX bytes, hops)
 *   - Real Ring-0 PORTMON.386 counters via portmon\callpm.obj (INT 2Fh 1684h/7A1Ah)
 *   - AUTO CLI flag: inspects 1.1.1.1 over live tls92 and logs C:\TMP\SOC_TEST.TXT
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "net92.h"
#include "tls92.h"

#define ID_EDIT_IP      201
#define ID_BTN_INSPECT  202
#define ID_BTN_PING     203
#define ID_BTN_SWEEP    204
#define ID_BTN_RESETPM  205
#define ID_BTN_PRESET1  206
#define ID_BTN_PRESET2  207
#define ID_BTN_PRESET3  208
#define IDT_RADAR       1

#define PORTMON_ID      0x7A1A
#define PORTMON_SIG     0x504D3130UL

#define RADAR_CX        176
#define RADAR_CY        236
#define RADAR_R         146
#define MAX_BLIPS       10
#define MAX_RTT         32
#define RX_CAP          16384U

extern int FAR PASCAL CallPmApi(DWORD FAR *pEntry, WORD wFunc, DWORD FAR *pOut4);

typedef struct tagBLIP {
    int  active;
    int  angle;
    int  dist;
    int  ttl;
    char ip[20];
    char tag[16];
} BLIP;

typedef struct tagPORTMONSTAT {
    BOOL  present;
    DWORD hook_mask;
    DWORD cnt[6];
    DWORD total;
    DWORD api_calls;
} PORTMONSTAT;

/* Quarter-wave scaled by 127 (0..64 -> 0..90 deg) */
static const signed char g_sin64[65] = {
      0,   3,   6,   9,  12,  16,  19,  22,
     25,  28,  31,  34,  37,  40,  43,  46,
     49,  51,  54,  57,  60,  63,  65,  68,
     71,  73,  76,  78,  81,  83,  85,  88,
     90,  92,  94,  96,  98, 100, 102, 104,
    106, 107, 109, 111, 112, 113, 115, 116,
    117, 118, 120, 121, 122, 122, 123, 124,
    125, 125, 126, 126, 126, 127, 127, 127, 127
};

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEditIp;
static HFONT     g_hFontMono;
static HFONT     g_hFontUI;
static HGLOBAL   g_hRx;

static int       g_sweep = 0;
static int       g_running = 1;
static int       g_tick_div = 0;
static BLIP      g_blips[MAX_BLIPS];
static int       g_blip_next = 0;

static unsigned int g_rtt[MAX_RTT];
static int          g_rtt_cnt = 0;
static unsigned int g_rtt_last = 0;

static PORTMONSTAT  g_pm;
static DWORD        g_pm_entry = 0;
static int          g_pm_checked = 0;
static DWORD        g_wf = 0;

/* RDAP / TLS stats */
static char      g_target_ip[24];
static char      g_rdap_handle[32];
static char      g_rdap_name[36];
static char      g_rdap_country[12];
static char      g_rdap_type[24];
static char      g_rdap_start[24];
static char      g_rdap_end[24];
static char      g_rdap_org[48];
static char      g_rdap_host[48];
static int       g_tls_cipher = 0;
static int       g_tls_http = 0;
static int       g_tls_hops = 0;
static unsigned int g_tls_tx = 0;
static unsigned int g_tls_rx = 0;
static unsigned int g_tls_recs = 0;
static unsigned long g_tls_hs_ms = 0;
static char      g_status[112];
static char      g_near_chunk[512];

static int isin256(int a)
{
    a &= 255;
    if (a < 64)  return  (int)g_sin64[a];
    if (a < 128) return  (int)g_sin64[128 - a];
    if (a < 192) return -(int)g_sin64[a - 128];
    return -(int)g_sin64[256 - a];
}

static int icos256(int a)
{
    return isin256(a + 64);
}

static DWORD get_vxd_pm_api(WORD wDevId)
{
    WORD lo;
    WORD hi;

    lo = 0;
    hi = 0;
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

static void poll_portmon(int do_reset)
{
    DWORD out[4];

    g_wf = GetWinFlags();
    if (!g_pm_checked) {
        g_pm_checked = 1;
        if (g_wf & WF_ENHANCED) {
            g_pm_entry = get_vxd_pm_api(PORTMON_ID);
        } else {
            g_pm_entry = 0;
        }
    }

    g_pm.present = FALSE;
    if (g_pm_entry) {
        if (do_reset) {
            out[0] = out[1] = out[2] = out[3] = 0;
            CallPmApi((DWORD FAR *)g_pm_entry, 3, (DWORD FAR *)out);
        }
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

static void add_rtt_sample(unsigned int ms)
{
    int i;
    g_rtt_last = ms;
    if (g_rtt_cnt < MAX_RTT) {
        g_rtt[g_rtt_cnt++] = ms;
    } else {
        for (i = 0; i < MAX_RTT - 1; i++) g_rtt[i] = g_rtt[i + 1];
        g_rtt[MAX_RTT - 1] = ms;
    }
}

static void add_blip(const char *ip, const char *tag, unsigned int dist_hint)
{
    unsigned int h;
    int i;
    BLIP *b;

    h = 0;
    for (i = 0; ip[i]; i++) h = h * 33U + (unsigned char)ip[i];
    b = &g_blips[g_blip_next];
    g_blip_next = (g_blip_next + 1) % MAX_BLIPS;
    b->active = 1;
    b->angle = (int)(h & 255U);
    b->dist = 28 + (int)((dist_hint > 0 ? dist_hint : (h >> 8)) % 104U);
    b->ttl = 255;
    lstrcpyn(b->ip, ip, 19);
    lstrcpyn(b->tag, tag, 15);
}

static int parse_url(const char *url, char *host, int hcap,
                     unsigned int *port, char *path, int pcap)
{
    const char *p;
    int i;
    unsigned int pv;

    *port = 443;
    p = url;
    if (strncmp(p, "https://", 8) == 0) p += 8;
    else if (strncmp(p, "http://", 7) == 0) { p += 7; *port = 80; }
    i = 0;
    while (*p && *p != ':' && *p != '/' && i < hcap - 1) host[i++] = *p++;
    host[i] = '\0';
    if (*p == ':') {
        p++; pv = 0;
        while (*p >= '0' && *p <= '9') {
            pv = pv * 10 + (unsigned int)(*p - '0');
            p++;
        }
        if (pv > 0) *port = pv;
    }
    i = 0;
    if (*p == '/') {
        while (*p && i < pcap - 1) path[i++] = *p++;
    } else {
        path[i++] = '/';
    }
    path[i] = '\0';
    return host[0] != '\0';
}

/* Search JSON string value for "key":"value" inside far buffer */
static int far_json_str(const char FAR *buf, unsigned int len,
                        const char *key, char *out, int out_cap)
{
    char pat[32];
    unsigned int plen;
    unsigned int i;
    unsigned int j;
    int o;
    int match;

    wsprintf(pat, "\"%s\"", (LPSTR)key);
    plen = (unsigned int)strlen(pat);
    if (len <= plen + 2U) return 0;
    for (i = 0; i + plen + 2U < len; i++) {
        match = 1;
        for (j = 0; j < plen; j++) {
            if (buf[i + j] != pat[j]) { match = 0; break; }
        }
        if (!match) continue;
        j = i + plen;
        while (j < len && (buf[j] == ' ' || buf[j] == '\t' || buf[j] == '\r' || buf[j] == '\n')) j++;
        if (j >= len || buf[j] != ':') continue;
        j++;
        while (j < len && (buf[j] == ' ' || buf[j] == '\t' || buf[j] == '\r' || buf[j] == '\n')) j++;
        if (j >= len || buf[j] != '"') continue;
        j++;
        o = 0;
        while (j < len && buf[j] != '"' && o < out_cap - 1) {
            if (buf[j] == '\\' && j + 1 < len) {
                j++;
            }
            out[o++] = buf[j++];
        }
        out[o] = '\0';
        return o > 0;
    }
    return 0;
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static int far_find_hdr_end(const char FAR *buf, unsigned int len)
{
    unsigned int i;
    for (i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            return (int)(i + 4);
        }
    }
    return -1;
}

static int far_extract_location(const char FAR *buf, int hdr_len, char *out, int cap)
{
    int i;
    int j;
    int o;
    const char *lbl = "location:";
    char c1, c2;

    for (i = 0; i + 10 < hdr_len; i++) {
        if (i != 0 && buf[i - 1] != '\n') continue;
        for (j = 0; j < 9; j++) {
            c1 = buf[i + j];
            c2 = lbl[j];
            if (c1 >= 'A' && c1 <= 'Z') c1 = (char)(c1 - 'A' + 'a');
            if (c1 != c2) break;
        }
        if (j == 9) {
            j = i + 9;
            while (j < hdr_len && (buf[j] == ' ' || buf[j] == '\t')) j++;
            o = 0;
            while (j < hdr_len && buf[j] != '\r' && buf[j] != '\n' && o < cap - 1) {
                out[o++] = buf[j++];
            }
            out[o] = '\0';
            return o > 0;
        }
    }
    return 0;
}

static int do_rdap_inspect(const char *ip_str)
{
    char url[128];
    char host[64];
    char path[96];
    char hdr[256];
    char loc[128];
    unsigned char ip[4];
    unsigned int port;
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *rx;
    unsigned int total;
    unsigned int k;
    int n;
    int hdr_end;
    int status;
    int hop;
    unsigned long t0;
    unsigned long t1;
    const char FAR *body;
    unsigned int body_len;
    HCURSOR old_cur;

    lstrcpyn(g_target_ip, ip_str, 23);
    g_rdap_handle[0] = g_rdap_name[0] = g_rdap_country[0] = '\0';
    g_rdap_type[0] = g_rdap_start[0] = g_rdap_end[0] = g_rdap_org[0] = '\0';
    g_tls_http = 0;
    g_tls_hops = 0;
    g_tls_tx = 0;
    g_tls_rx = 0;
    g_tls_recs = 0;
    g_tls_cipher = 0;
    g_tls_hs_ms = 0;

    sprintf(url, "https://rdap.org/ip/%s", ip_str);
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_status, "NE2000 init err: %s", (LPSTR)net92_last_err());
        return -1;
    }

    rx = (char FAR *)GlobalLock(g_hRx);
    if (!rx) {
        SetCursor(old_cur);
        return -2;
    }

    for (hop = 0; hop < 4; hop++) {
        if (!parse_url(url, host, sizeof(host), &port, path, sizeof(path))) {
            GlobalUnlock(g_hRx);
            SetCursor(old_cur);
            lstrcpy(g_status, "Invalid RDAP URL");
            return -3;
        }
        lstrcpyn(g_rdap_host, host, 47);
        if (net92_dns(host, ip) != NET92_OK ||
            net92_tcp_connect(&tcp, ip, port, 6000) != NET92_OK) {
            wsprintf(g_status, "Connect fail: %s (%s)", (LPSTR)host, (LPSTR)net92_last_err());
            GlobalUnlock(g_hRx);
            SetCursor(old_cur);
            return -4;
        }
        t0 = GetTickCount();
        tls = NULL;
        if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) != TLS92_OK) {
            wsprintf(g_status, "TLS HS fail: %s", (LPSTR)tls92_global_err());
            net92_tcp_close(&tcp);
            GlobalUnlock(g_hRx);
            SetCursor(old_cur);
            return -5;
        }
        t1 = GetTickCount();
        g_tls_hs_ms = t1 - t0;
        g_tls_cipher = tls92_cipher_id(tls);

        sprintf(hdr,
                "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: SOC92/1.0\r\n"
                "Accept: application/rdap+json, application/json\r\n"
                "Accept-Encoding: identity\r\nConnection: close\r\n\r\n",
                path, host);
        g_tls_tx += (unsigned int)strlen(hdr);
        g_tls_recs++;
        if (tls92_send(tls, (const unsigned char *)hdr, (unsigned int)strlen(hdr)) < 0) {
            wsprintf(g_status, "TLS send err: %s", (LPSTR)tls92_last_err(tls));
            tls92_close(tls);
            net92_tcp_close(&tcp);
            GlobalUnlock(g_hRx);
            SetCursor(old_cur);
            return -6;
        }

        total = 0;
        while (total + 1U < RX_CAP) {
            unsigned int want = RX_CAP - 1U - total;
            if (want > sizeof(g_near_chunk)) want = sizeof(g_near_chunk);
            n = tls92_recv(tls, (unsigned char *)g_near_chunk, want, 6000);
            if (n <= 0) break;
            for (k = 0; k < (unsigned int)n; k++) rx[total + k] = g_near_chunk[k];
            total += (unsigned int)n;
            g_tls_rx += (unsigned int)n;
            g_tls_recs++;
        }
        rx[total] = '\0';
        tls92_close(tls);
        net92_tcp_close(&tcp);

        hdr_end = far_find_hdr_end(rx, total);
        status = 0;
        if (total > 12U && rx[0] == 'H' && rx[1] == 'T' && rx[2] == 'T' && rx[3] == 'P') {
            status = (rx[9] - '0') * 100 + (rx[10] - '0') * 10 + (rx[11] - '0');
        }
        g_tls_http = status;
        g_tls_hops = hop + 1;

        if ((status == 301 || status == 302 || status == 307 || status == 308) && hdr_end > 0) {
            if (far_extract_location(rx, hdr_end, loc, sizeof(loc))) {
                lstrcpyn(url, loc, sizeof(url) - 1);
                continue;
            }
        }
        break;
    }

    if (hdr_end > 0 && total > (unsigned int)hdr_end) {
        body = rx + hdr_end;
        body_len = total - (unsigned int)hdr_end;
    } else {
        body = rx;
        body_len = total;
    }

    far_json_str(body, body_len, "handle", g_rdap_handle, sizeof(g_rdap_handle));
    far_json_str(body, body_len, "name", g_rdap_name, sizeof(g_rdap_name));
    far_json_str(body, body_len, "country", g_rdap_country, sizeof(g_rdap_country));
    far_json_str(body, body_len, "type", g_rdap_type, sizeof(g_rdap_type));
    far_json_str(body, body_len, "startAddress", g_rdap_start, sizeof(g_rdap_start));
    far_json_str(body, body_len, "endAddress", g_rdap_end, sizeof(g_rdap_end));
    /* Extract org name from vCard "fn" if present, else reuse name */
    if (!far_json_str(body, body_len, "title", g_rdap_org, sizeof(g_rdap_org))) {
        lstrcpyn(g_rdap_org, g_rdap_name, sizeof(g_rdap_org) - 1);
    }
    GlobalUnlock(g_hRx);
    SetCursor(old_cur);

    add_rtt_sample((unsigned int)(g_tls_hs_ms > 999UL ? 999U : g_tls_hs_ms));
    add_blip(ip_str, g_rdap_country[0] ? g_rdap_country : g_rdap_name, (unsigned int)g_tls_hs_ms);
    wsprintf(g_status, "RDAP HTTP %d (%d hop%s) %s [%s] | %u B RX",
             g_tls_http, g_tls_hops, (LPSTR)((g_tls_hops == 1) ? "" : "s"),
             (LPSTR)g_rdap_name, (LPSTR)g_rdap_country, g_tls_rx);
    return (g_tls_http == 200) ? 0 : -7;
}

static void do_ping(const char *ip_str)
{
    unsigned char ip[4];
    unsigned int ms;
    HCURSOR old_cur;
    int r;

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK || net92_dns(ip_str, ip) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_status, "Ping err: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    ms = 0;
    r = net92_ping(ip, 3000, &ms);
    SetCursor(old_cur);
    if (r == NET92_OK) {
        add_rtt_sample(ms);
        add_blip(ip_str, "ICMP", ms);
        wsprintf(g_status, "ICMP ECHO %s -> %u ms", (LPSTR)ip_str, ms);
    } else {
        wsprintf(g_status, "ICMP timeout/err: %s", (LPSTR)net92_last_err());
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void paint_radar(HDC hdc)
{
    HBRUSH hBr;
    HPEN hPenRing, hPenGrid, hPenSweep, hPenBlip;
    RECT rc;
    int r;
    int x, y;
    int k;
    int trail;
    int a;
    COLORREF col;

    /* Radar frame */
    hBr = CreateSolidBrush(RGB(4, 18, 8));
    rc.left = 14; rc.top = 74; rc.right = 338; rc.bottom = 398;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    /* Subtle CRT scanlines */
    hPenGrid = CreatePen(PS_SOLID, 1, RGB(6, 26, 12));
    SelectObject(hdc, hPenGrid);
    for (y = 76; y < 398; y += 4) {
        MoveTo(hdc, 14, y); LineTo(hdc, 338, y);
    }
    DeleteObject(hPenGrid);

    /* Concentric range rings */
    hPenRing = CreatePen(PS_SOLID, 1, RGB(0, 96, 40));
    SelectObject(hdc, hPenRing);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    for (r = 36; r <= RADAR_R; r += 36) {
        Ellipse(hdc, RADAR_CX - r, RADAR_CY - r, RADAR_CX + r, RADAR_CY + r);
    }
    MoveTo(hdc, RADAR_CX - RADAR_R, RADAR_CY); LineTo(hdc, RADAR_CX + RADAR_R, RADAR_CY);
    MoveTo(hdc, RADAR_CX, RADAR_CY - RADAR_R); LineTo(hdc, RADAR_CX, RADAR_CY + RADAR_R);
    DeleteObject(hPenRing);

    /* Fading phosphor sweep arc */
    for (trail = 22; trail >= 0; trail -= 2) {
        a = (g_sweep - trail) & 255;
        if (trail == 0) col = RGB(120, 255, 160);
        else if (trail < 8) col = RGB(0, 190, 75);
        else col = RGB(0, 90, 35);
        hPenSweep = CreatePen(PS_SOLID, (trail == 0) ? 2 : 1, col);
        SelectObject(hdc, hPenSweep);
        x = RADAR_CX + (icos256(a) * RADAR_R) / 127;
        y = RADAR_CY + (isin256(a) * RADAR_R) / 127;
        MoveTo(hdc, RADAR_CX, RADAR_CY);
        LineTo(hdc, x, y);
        DeleteObject(hPenSweep);
    }

    /* Target blips */
    SetBkMode(hdc, TRANSPARENT);
    for (k = 0; k < MAX_BLIPS; k++) {
        if (!g_blips[k].active) continue;
        x = RADAR_CX + (icos256(g_blips[k].angle) * g_blips[k].dist) / 127;
        y = RADAR_CY + (isin256(g_blips[k].angle) * g_blips[k].dist) / 127;
        col = (g_blips[k].ttl > 120) ? RGB(80, 255, 130) : RGB(0, 160, 60);
        hBr = CreateSolidBrush(col);
        hPenBlip = CreatePen(PS_SOLID, 1, RGB(180, 255, 200));
        SelectObject(hdc, hBr);
        SelectObject(hdc, hPenBlip);
        Ellipse(hdc, x - 4, y - 4, x + 5, y + 5);
        DeleteObject(hBr);
        DeleteObject(hPenBlip);
        SetTextColor(hdc, RGB(110, 255, 150));
        TextOut(hdc, x + 7, y - 7, g_blips[k].tag, lstrlen(g_blips[k].tag));
    }

    /* Outer border */
    hPenRing = CreatePen(PS_SOLID, 2, RGB(0, 200, 80));
    SelectObject(hdc, hPenRing);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 14, 74, 338, 398);
    DeleteObject(hPenRing);
}

static void paint_ui(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH hBr;
    HPEN hPen;
    HFONT oldf;
    char line[112];
    int i, x, y, h, base_y;
    unsigned int mx;

    hdc = BeginPaint(hWnd, &ps);
    SetBkMode(hdc, TRANSPARENT);
    oldf = SelectObject(hdc, g_hFontMono);

    /* Full phosphor dark CRT background */
    GetClientRect(hWnd, &rc);
    hBr = CreateSolidBrush(RGB(6, 20, 12));
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    /* Header bar */
    hBr = CreateSolidBrush(RGB(10, 42, 22));
    rc.left = 0; rc.top = 0; rc.right = 770; rc.bottom = 34;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(90, 255, 145));
    TextOut(hdc, 14, 10, "SOC92 :: CRT THREAT RADAR  ::  TLS 1.3 RDAP/ASN + RING-0 PORTMON.386", 68);

    SetTextColor(hdc, RGB(0, 210, 90));
    TextOut(hdc, 14, 48, "TARGET:", 7);

    paint_radar(hdc);

    /* Right panel 1: RDAP / ASN Inspector */
    hBr = CreateSolidBrush(RGB(4, 16, 8));
    rc.left = 352; rc.top = 74; rc.right = 754; rc.bottom = 248;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    hPen = CreatePen(PS_SOLID, 1, RGB(0, 180, 75));
    SelectObject(hdc, hPen);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 352, 74, 754, 248);
    DeleteObject(hPen);

    SetTextColor(hdc, RGB(120, 255, 165));
    TextOut(hdc, 364, 84, "[ RDAP / ASN INSPECTOR ]", 24);
    SetTextColor(hdc, RGB(40, 235, 115));
    wsprintf(line, "IP       : %s", (LPSTR)(g_target_ip[0] ? g_target_ip : "-"));
    TextOut(hdc, 364, 106, line, lstrlen(line));
    wsprintf(line, "RDAP HOST: %s", (LPSTR)(g_rdap_host[0] ? g_rdap_host : "rdap.org"));
    TextOut(hdc, 364, 124, line, lstrlen(line));
    wsprintf(line, "NET NAME : %s", (LPSTR)(g_rdap_name[0] ? g_rdap_name : "-"));
    TextOut(hdc, 364, 142, line, lstrlen(line));
    wsprintf(line, "HANDLE   : %s", (LPSTR)(g_rdap_handle[0] ? g_rdap_handle : "-"));
    TextOut(hdc, 364, 160, line, lstrlen(line));
    wsprintf(line, "COUNTRY  : %s   TYPE: %s",
             (LPSTR)(g_rdap_country[0] ? g_rdap_country : "-"),
             (LPSTR)(g_rdap_type[0] ? g_rdap_type : "-"));
    TextOut(hdc, 364, 178, line, lstrlen(line));
    wsprintf(line, "RANGE    : %s - %s",
             (LPSTR)(g_rdap_start[0] ? g_rdap_start : "-"),
             (LPSTR)(g_rdap_end[0] ? g_rdap_end : "-"));
    TextOut(hdc, 364, 196, line, lstrlen(line));
    sprintf(line, "TLS 1.3  : 0x%04X | HTTP %d | %d hop | %lu ms",
            g_tls_cipher, g_tls_http, g_tls_hops, g_tls_hs_ms);
    TextOut(hdc, 364, 214, line, lstrlen(line));
    sprintf(line, "RECORDS  : %u | TX %u B | RX %u B",
            g_tls_recs, g_tls_tx, g_tls_rx);
    TextOut(hdc, 364, 230, line, lstrlen(line));

    /* Right panel 2: Ring-0 PORTMON.386 Telemetry */
    hBr = CreateSolidBrush(RGB(4, 16, 8));
    rc.left = 352; rc.top = 260; rc.right = 754; rc.bottom = 398;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    hPen = CreatePen(PS_SOLID, 1, RGB(0, 180, 75));
    SelectObject(hdc, hPen);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 352, 260, 754, 398);
    DeleteObject(hPen);

    SetTextColor(hdc, RGB(120, 255, 165));
    TextOut(hdc, 364, 270, "[ RING-0 PORTMON.386 TELEMETRY (7A1Ah) ]", 40);
    if (g_pm.present) {
        SetTextColor(hdc, RGB(60, 255, 130));
        sprintf(line, "MODE: ENHANCED  MASK: 0x%02lX  API: %lu",
                g_pm.hook_mask, g_pm.api_calls);
        TextOut(hdc, 364, 294, line, lstrlen(line));
        sprintf(line, "VGA 3C8h: %8lu   VGA 3C9h: %8lu", g_pm.cnt[0], g_pm.cnt[1]);
        TextOut(hdc, 364, 314, line, lstrlen(line));
        sprintf(line, "OPL 388h: %8lu   OPL 389h: %8lu", g_pm.cnt[2], g_pm.cnt[3]);
        TextOut(hdc, 364, 334, line, lstrlen(line));
        sprintf(line, "PIT 040h: %8lu   KBD 060h: %8lu", g_pm.cnt[4], g_pm.cnt[5]);
        TextOut(hdc, 364, 354, line, lstrlen(line));
        sprintf(line, "TOTAL RING-0 I/O TRAPS: %lu", g_pm.total);
        TextOut(hdc, 364, 376, line, lstrlen(line));
    } else {
        SetTextColor(hdc, RGB(220, 200, 60));
        wsprintf(line, "MODE: %s (WF=0x%04lX)",
                 (LPSTR)((g_wf & WF_ENHANCED) ? "386 Enh / VxD absent" : "Standard Mode"),
                 (unsigned long)(g_wf & 0xFFFFUL));
        TextOut(hdc, 364, 300, line, lstrlen(line));
        SetTextColor(hdc, RGB(40, 190, 95));
        TextOut(hdc, 364, 326, "PORTMON.386 not active in this session.", 39);
        TextOut(hdc, 364, 346, "Load device=PORTMON.386 under WIN /3 for", 40);
        TextOut(hdc, 364, 366, "live VGA/OPL3/PIT/KBD Ring-0 counters.", 38);
    }

    /* Bottom RTT Sparkline */
    hBr = CreateSolidBrush(RGB(4, 16, 8));
    rc.left = 14; rc.top = 410; rc.right = 754; rc.bottom = 472;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    hPen = CreatePen(PS_SOLID, 1, RGB(0, 150, 65));
    SelectObject(hdc, hPen);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 14, 410, 754, 472);
    DeleteObject(hPen);

    SetTextColor(hdc, RGB(120, 255, 165));
    sprintf(line, "RTT SPARKLINE (last=%u ms, n=%d):", g_rtt_last, g_rtt_cnt);
    TextOut(hdc, 24, 416, line, lstrlen(line));

    mx = 50U;
    for (i = 0; i < g_rtt_cnt; i++) {
        if (g_rtt[i] > mx) mx = g_rtt[i];
    }
    base_y = 466;
    for (i = 0; i < g_rtt_cnt; i++) {
        x = 26 + i * 22;
        h = (int)(((unsigned long)g_rtt[i] * 34UL) / mx);
        if (h < 2) h = 2;
        if (h > 34) h = 34;
        hBr = CreateSolidBrush((g_rtt[i] > 200U) ? RGB(240, 220, 40) : RGB(0, 235, 100));
        rc.left = x; rc.top = base_y - h; rc.right = x + 16; rc.bottom = base_y;
        FillRect(hdc, &rc, hBr);
        DeleteObject(hBr);
    }

    /* Status bar */
    hBr = CreateSolidBrush(RGB(12, 36, 20));
    rc.left = 0; rc.top = 480; rc.right = 770; rc.bottom = 508;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(140, 255, 180));
    TextOut(hdc, 14, 487, g_status, lstrlen(g_status));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

static void run_auto_test(void)
{
    int rc;
    HFILE hf;
    char out[512];

    g_hRx = GlobalAlloc(GHND, RX_CAP);
    if (!g_hRx) return;
    rc = do_rdap_inspect("1.1.1.1");
    GlobalFree(g_hRx);
    sprintf(out,
            "SOC92_AUTO_RDAP\r\n"
            "RC=%d HTTP=%d HOPS=%d CIPHER=0x%04X\r\n"
            "HOST=%s\r\n"
            "NAME=%s\r\n"
            "HANDLE=%s\r\n"
            "COUNTRY=%s\r\n"
            "RX=%u TX=%u HS_MS=%lu\r\n",
            rc, g_tls_http, g_tls_hops, g_tls_cipher,
            g_rdap_host, g_rdap_name, g_rdap_handle, g_rdap_country,
            g_tls_rx, g_tls_tx, g_tls_hs_ms);
    hf = _lcreat("C:\\TMP\\SOC_TEST.TXT", 0);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, out, (UINT)strlen(out));
        _lclose(hf);
    }
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char ip_buf[32];
    int id;
    int k;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hRx = GlobalAlloc(GHND, RX_CAP);
        g_hFontMono = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                                 ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                 FIXED_PITCH | FF_MODERN, "Courier");
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");

        g_hEditIp = CreateWindow("EDIT", "1.1.1.1",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            78, 44, 150, 22, hWnd, (HMENU)ID_EDIT_IP, g_hInst, NULL);
        CreateWindow("BUTTON", "Inspect RDAP", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            236, 43, 98, 24, hWnd, (HMENU)ID_BTN_INSPECT, g_hInst, NULL);
        CreateWindow("BUTTON", "Ping", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            340, 43, 56, 24, hWnd, (HMENU)ID_BTN_PING, g_hInst, NULL);
        CreateWindow("BUTTON", "Pause/Go", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            402, 43, 74, 24, hWnd, (HMENU)ID_BTN_SWEEP, g_hInst, NULL);
        CreateWindow("BUTTON", "Reset PM", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            482, 43, 74, 24, hWnd, (HMENU)ID_BTN_RESETPM, g_hInst, NULL);
        CreateWindow("BUTTON", "1.1.1.1", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            568, 43, 58, 24, hWnd, (HMENU)ID_BTN_PRESET1, g_hInst, NULL);
        CreateWindow("BUTTON", "8.8.8.8", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            630, 43, 58, 24, hWnd, (HMENU)ID_BTN_PRESET2, g_hInst, NULL);
        CreateWindow("BUTTON", "GH", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            692, 43, 58, 24, hWnd, (HMENU)ID_BTN_PRESET3, g_hInst, NULL);

        add_blip("1.1.1.1", "CF", 38);
        add_blip("8.8.8.8", "GOOG", 72);
        add_blip("140.82.121.4", "GH", 104);
        add_rtt_sample(22);
        add_rtt_sample(34);
        add_rtt_sample(28);
        add_rtt_sample(41);
        poll_portmon(0);
        lstrcpy(g_status, "Radar online - enter IP & click Inspect RDAP (TLS 1.3 -> rdap.org)");
        SetTimer(hWnd, IDT_RADAR, 90, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == IDT_RADAR && g_running) {
            g_sweep = (g_sweep + 4) & 255;
            for (k = 0; k < MAX_BLIPS; k++) {
                if (g_blips[k].active) {
                    if (abs(((g_blips[k].angle - g_sweep + 256) & 255)) < 6) {
                        g_blips[k].ttl = 255;
                    } else if (g_blips[k].ttl > 40) {
                        g_blips[k].ttl -= 3;
                    }
                }
            }
            g_tick_div++;
            if (g_tick_div >= 10) {
                g_tick_div = 0;
                poll_portmon(0);
            }
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_COMMAND:
        id = (int)wParam;
        if (id == ID_BTN_INSPECT) {
            GetWindowText(g_hEditIp, ip_buf, sizeof(ip_buf));
            if (ip_buf[0]) {
                do_rdap_inspect(ip_buf);
                InvalidateRect(hWnd, NULL, FALSE);
            }
        } else if (id == ID_BTN_PING) {
            GetWindowText(g_hEditIp, ip_buf, sizeof(ip_buf));
            if (ip_buf[0]) do_ping(ip_buf);
        } else if (id == ID_BTN_SWEEP) {
            g_running = !g_running;
            lstrcpy(g_status, g_running ? "Radar sweep active" : "Radar paused");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_RESETPM) {
            poll_portmon(1);
            lstrcpy(g_status, g_pm.present ? "PORTMON.386 counters reset" : "PORTMON.386 inactive");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_PRESET1) {
            SetWindowText(g_hEditIp, "1.1.1.1");
        } else if (id == ID_BTN_PRESET2) {
            SetWindowText(g_hEditIp, "8.8.8.8");
        } else if (id == ID_BTN_PRESET3) {
            SetWindowText(g_hEditIp, "140.82.121.4");
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_RADAR);
        if (g_hRx) GlobalFree(g_hRx);
        if (g_hFontMono) DeleteObject(g_hFontMono);
        if (g_hFontUI) DeleteObject(g_hFontUI);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

static int far_contains(LPSTR hay, const char *ndl)
{
    int i;
    int j;
    if (!hay || !ndl) return 0;
    for (i = 0; hay[i] != '\0'; i++) {
        for (j = 0; ndl[j] != '\0'; j++) {
            if (hay[i + j] != ndl[j]) break;
        }
        if (ndl[j] == '\0') return 1;
    }
    return 0;
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;

    g_hInst = hInst;
    if (far_contains(lpCmdLine, "AUTO")) {
        run_auto_test();
        return 0;
    }

    if (!hPrev) {
        memset(&wc, 0, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = "SOC92CLASS";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("SOC92CLASS",
                        "SOC92 - CRT Threat Radar & RDAP/ASN Inspector",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        CW_USEDEFAULT, CW_USEDEFAULT, 774, 540,
                        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
