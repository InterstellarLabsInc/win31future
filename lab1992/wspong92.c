/*
 * WSPONG92.EXE - Over-the-internet multiplayer Pong over wss:// (TLS 1.3 + RFC 6455)
 *
 * Target: Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp), pure ANSI C89.
 * Uses read-only reusable stack: crypto92.h, net92.h, tls92.h, ws92.h.
 * Features:
 *   - Configurable wss:// / ws:// endpoint box
 *   - Live TLS 1.3 (X25519 + ChaCha20-Poly1305) + RFC 6455 Upgrade handshake
 *   - Echo/Relay multiplayer protocol: TX "P1 ...", RX "P2 <y>" (or echo RTT)
 *   - Seamless local AI fallback when offline or no remote P2 peer
 *   - 800x600-friendly retro phosphor CRT court, block digits, ball trail
 *   - Yamaha OPL3 (0x388/0x389) bounce/score tones
 */

#include <windows.h>
#include <conio.h>
#include <string.h>
#include "crypto92.h"
#include "net92.h"
#include "tls92.h"
#include "ws92.h"

#define ID_URL        101
#define ID_CONNECT    102
#define ID_PING       103
#define ID_RESET      104
#define ID_TIMER_GAME 1

#define SCALE         16
#define PAD_W         10
#define PAD_H         68
#define BALL_R        6
#define WIN_SCORE     7
#define TOP_BAR_H     66
#define BOT_BAR_H     28

#define DEFAULT_URL   "wss://ws.postman-echo.com/raw"

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hUrl;
static HWND      g_hBtnConn;
static HWND      g_hBtnPing;
static HWND      g_hBtnReset;
static HFONT     g_hFontUI;

/* Client area & court bounds */
static int g_cw = 680;
static int g_ch = 440;
static int g_court_x = 12;
static int g_court_y = TOP_BAR_H;
static int g_court_w = 656;
static int g_court_h = 340;

/* Game physics (fixed-point * SCALE) */
static long g_p1Y = 0L;
static long g_p2Y = 0L;
static long g_p1Vel = 0L;
static long g_bx = 0L;
static long g_by = 0L;
static long g_bvx = 0L;
static long g_bvy = 0L;
static int  g_score1 = 0;
static int  g_score2 = 0;
static int  g_rally = 0;
static int  g_maxRally = 0;
static int  g_serveWait = 18;
static int  g_paused = 0;
static int  g_winner = 0;
static int  g_sndTimer = 0;
static int  g_mouseMode = 0;
static int  g_trailX[6];
static int  g_trailY[6];
static DWORD g_seed = 0x1992BEEFL;

/* Networking state */
static NET92_TCP g_tcp;
static TLS92_CTX *g_tls = NULL;
static WS92_CONN g_ws;
static int       g_net_init = 0;
static int       g_ws_online = 0;
static int       g_ws_is_tls = 1;
static int       g_peer_active = 0;
static int       g_peer_p2Y = 140;
static DWORD     g_last_peer_tick = 0UL;
static DWORD     g_last_sync_tick = 0UL;
static DWORD     g_rtt_ms = 0UL;
static unsigned int g_tx_cnt = 0;
static unsigned int g_rx_cnt = 0;
static char      g_status[128] = "Offline - Local AI (enter wss:// URL and click Connect)";
static char      g_host[96];
static char      g_path[96];
static unsigned int g_port = 443U;
static unsigned char g_rx_buf[384];
static char      g_tx_buf[160];

/* 3x5 bitmap font for arcade block digits 0..9 */
static const unsigned char g_digits[10][5] = {
    { 7, 5, 5, 5, 7 },
    { 2, 6, 2, 2, 7 },
    { 7, 1, 7, 4, 7 },
    { 7, 1, 7, 1, 7 },
    { 5, 5, 7, 1, 1 },
    { 7, 4, 7, 1, 7 },
    { 7, 4, 7, 5, 7 },
    { 7, 1, 1, 1, 1 },
    { 7, 5, 7, 5, 7 },
    { 7, 5, 7, 1, 7 }
};

static unsigned int rng_next(void)
{
    g_seed = g_seed * 1103515245UL + 12345UL;
    return (unsigned int)((g_seed >> 16) & 0x7FFFU);
}

/* Yamaha OPL3 retro FM sound */
static void opl_write(unsigned char reg, unsigned char val)
{
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) (void)inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 24; i++) (void)inp(0x388);
}

static void opl_init(void)
{
    opl_write(0x20, 0x01);
    opl_write(0x40, 0x18);
    opl_write(0x60, 0xF0);
    opl_write(0x80, 0x55);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x00);
    opl_write(0x63, 0xF1);
    opl_write(0x83, 0x44);
    opl_write(0xC0, 0x02);
}

static void opl_tone(unsigned int fnum, int block, int ticks)
{
    opl_write(0xB0, 0x00);
    opl_write(0xA0, (unsigned char)(fnum & 0xFF));
    opl_write(0xB0, (unsigned char)(0x20 | ((block & 7) << 2) | ((fnum >> 8) & 3)));
    g_sndTimer = ticks;
}

static void set_status(const char *msg)
{
    int i;
    i = 0;
    while (msg && msg[i] && i < (int)sizeof(g_status) - 1) {
        g_status[i] = msg[i];
        i++;
    }
    g_status[i] = '\0';
    if (g_hWnd) {
        RECT rc;
        rc.left = 0;
        rc.top = g_ch - BOT_BAR_H;
        rc.right = g_cw;
        rc.bottom = g_ch;
        InvalidateRect(g_hWnd, &rc, FALSE);
    }
}

static void pump_ui(void)
{
    MSG msg;
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

/* Transport callbacks for tls92 / ws92 */
static int tcp_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tcp_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return tls92_send((TLS92_CTX *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return tls92_recv((TLS92_CTX *)io, buf, max_len, timeout_ms);
}

static void rng_cb(unsigned char *out, unsigned int len)
{
    c92_rng_bytes(out, len);
}

static void ws_disconnect(const char *reason)
{
    if (g_ws_online) {
        (void)ws92_send_close(&g_ws, 1000U, "bye");
    }
    g_ws_online = 0;
    g_peer_active = 0;
    if (g_tls) {
        tls92_close(g_tls);
        g_tls = NULL;
    }
    if (g_tcp.open) {
        net92_tcp_close(&g_tcp);
    }
    if (g_hBtnConn) {
        SetWindowText(g_hBtnConn, "Connect");
    }
    if (reason) {
        set_status(reason);
    }
}

static int parse_int_token(const char **pp, int *out_val)
{
    const char *p;
    int neg;
    int v;
    int any;

    p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    neg = 0;
    if (*p == '-') {
        neg = 1;
        p++;
    }
    v = 0;
    any = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        p++;
        any = 1;
    }
    if (!any) return 0;
    *out_val = neg ? -v : v;
    *pp = p;
    return 1;
}

static unsigned long parse_ulong_token(const char **pp, int *ok)
{
    const char *p;
    unsigned long v;
    int any;

    p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    v = 0UL;
    any = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10UL + (unsigned long)(*p - '0');
        p++;
        any = 1;
    }
    *ok = any;
    *pp = p;
    return v;
}

static void handle_ws_message(const char *msg, unsigned int len)
{
    const char *p;
    int y;
    int ok;
    unsigned long ts;
    DWORD now;

    if (len < 2) return;
    now = GetTickCount();
    g_rx_cnt++;

    if (msg[0] == 'P' && msg[1] == '2') {
        p = msg + 2;
        if (parse_int_token(&p, &y)) {
            if (y < 0) y = 0;
            if (y > g_court_h - PAD_H) y = g_court_h - PAD_H;
            g_peer_p2Y = y;
            g_peer_active = 1;
            g_last_peer_tick = now;
        }
    } else if (msg[0] == 'P' && msg[1] == '1') {
        /* Echoed P1 packet: extract trailing timestamp for live RTT measurement */
        p = msg + 2;
        while (*p && *p != 'T') p++;
        if (*p == 'T') {
            p++;
            ts = parse_ulong_token(&p, &ok);
            if (ok && now >= ts && (now - ts) < 60000UL) {
                g_rtt_ms = now - ts;
            }
        }
    } else if (msg[0] == 'T' && msg[1] == ' ') {
        p = msg + 2;
        ts = parse_ulong_token(&p, &ok);
        if (ok && now >= ts && (now - ts) < 60000UL) {
            g_rtt_ms = now - ts;
        }
    }
}

static void ws_send_ping_now(void)
{
    unsigned long now;
    unsigned char op;
    unsigned int rlen;
    int r;
    char msg[48];
    char sbuf[128];

    if (!g_ws_online) {
        set_status("Not connected - playing Local AI");
        return;
    }

    now = GetTickCount();
    wsprintf(msg, "T %lu", now);
    r = ws92_send_text(&g_ws, msg);
    if (r != WS92_OK) {
        ws_disconnect("WS send error - fallback Local AI");
        return;
    }
    g_tx_cnt++;

    r = ws92_recv_frame(&g_ws, &op, g_rx_buf, sizeof(g_rx_buf) - 1, &rlen, 1800U);
    if (r == WS92_OK) {
        g_rx_buf[rlen] = '\0';
        if (op == WS92_OP_TEXT || op == WS92_OP_BIN) {
            handle_ws_message((const char *)g_rx_buf, rlen);
        } else if (op == WS92_OP_PONG) {
            g_rx_cnt++;
        }
        if (g_rtt_ms == 0UL) g_rtt_ms = GetTickCount() - now;
        wsprintf(sbuf, "%s OK | RTT %lu ms | TX %u RX %u | %s",
                 g_ws_is_tls ? "WSS" : "WS",
                 g_rtt_ms, g_tx_cnt, g_rx_cnt,
                 g_peer_active ? "Peer P2" : "Echo/AI P2");
        set_status(sbuf);
    } else if (r == WS92_ERR_CLOSED) {
        ws_disconnect("WS closed by peer - Local AI");
    } else {
        ws_disconnect("WS timeout - fallback Local AI");
    }
}

static void ws_sync_tick(void)
{
    DWORD now;
    unsigned char op;
    unsigned int rlen;
    int r;
    int p1i, bxi, byi, vxi, vyi;
    char sbuf[128];

    if (!g_ws_online) return;
    now = GetTickCount();
    if ((unsigned long)(now - g_last_sync_tick) < 280UL) return;
    g_last_sync_tick = now;

    if (g_peer_active && (unsigned long)(now - g_last_peer_tick) > 4000UL) {
        g_peer_active = 0;
    }

    p1i = (int)(g_p1Y / SCALE);
    bxi = (int)(g_bx / SCALE);
    byi = (int)(g_by / SCALE);
    vxi = (int)g_bvx;
    vyi = (int)g_bvy;
    wsprintf(g_tx_buf, "P1 %d %d %d %d %d %d %d %d T %lu",
             p1i, bxi, byi, vxi, vyi, g_score1, g_score2, g_rally, now);

    r = ws92_send_text(&g_ws, g_tx_buf);
    if (r != WS92_OK) {
        ws_disconnect("WS lost - fallback Local AI");
        return;
    }
    g_tx_cnt++;

    if (!g_ws_is_tls) {
        /* Plain ws:// TCP recv does not poison TLS state on timeout */
        r = ws92_recv_frame(&g_ws, &op, g_rx_buf, sizeof(g_rx_buf) - 1, &rlen, 10U);
        if (r == WS92_OK) {
            g_rx_buf[rlen] = '\0';
            if (op == WS92_OP_TEXT || op == WS92_OP_BIN) {
                handle_ws_message((const char *)g_rx_buf, rlen);
            }
        } else if (r == WS92_ERR_CLOSED) {
            ws_disconnect("WS closed - Local AI");
            return;
        }
    } else {
        /* Over TLS 1.3: poll gently with a real wait expecting echo/relay reply */
        r = ws92_recv_frame(&g_ws, &op, g_rx_buf, sizeof(g_rx_buf) - 1, &rlen, 900U);
        if (r == WS92_OK) {
            g_rx_buf[rlen] = '\0';
            if (op == WS92_OP_TEXT || op == WS92_OP_BIN) {
                handle_ws_message((const char *)g_rx_buf, rlen);
            }
        } else if (r == WS92_ERR_CLOSED) {
            ws_disconnect("WSS closed - Local AI");
            return;
        } else {
            /* Keep game smooth offline without hammering dead connection */
            ws_disconnect("WSS timeout - fallback Local AI");
            return;
        }
    }

    wsprintf(sbuf, "%s %s | RTT %lu ms | TX %u RX %u | %s",
             g_ws_is_tls ? "WSS" : "WS",
             g_host, g_rtt_ms, g_tx_cnt, g_rx_cnt,
             g_peer_active ? "Remote P2" : "AI P2");
    set_status(sbuf);
}

static void ws_do_connect(void)
{
    char url[192];
    unsigned char ip[4];
    char sbuf[128];
    int r;

    if (g_ws_online) {
        ws_disconnect("Disconnected - Local AI");
        return;
    }

    GetWindowText(g_hUrl, url, sizeof(url));
    if (ws92_parse_url(url, &g_ws_is_tls, g_host, sizeof(g_host),
                       &g_port, g_path, sizeof(g_path)) != WS92_OK) {
        set_status("Invalid URL (use wss://host/path or ws://host:port/path)");
        return;
    }

    KillTimer(g_hWnd, ID_TIMER_GAME);
    EnableWindow(g_hBtnConn, FALSE);

    if (!g_net_init) {
        set_status("Initializing NE2000 at 0x300...");
        pump_ui();
        if (net92_init() != NET92_OK) {
            wsprintf(sbuf, "NE2000 error: %s (Local AI)", net92_last_err());
            set_status(sbuf);
            goto done;
        }
        g_net_init = 1;
    }

    wsprintf(sbuf, "Resolving %s...", g_host);
    set_status(sbuf);
    pump_ui();
    if (net92_dns(g_host, ip) != NET92_OK) {
        wsprintf(sbuf, "DNS failed: %s (Local AI)", net92_last_err());
        set_status(sbuf);
        goto done;
    }

    wsprintf(sbuf, "TCP %u.%u.%u.%u:%u...", ip[0], ip[1], ip[2], ip[3], g_port);
    set_status(sbuf);
    pump_ui();
    if (net92_tcp_connect(&g_tcp, ip, g_port, 6000U) != NET92_OK) {
        wsprintf(sbuf, "TCP failed: %s (Local AI)", net92_last_err());
        set_status(sbuf);
        goto done;
    }

    if (g_ws_is_tls) {
        set_status("TLS 1.3 handshake (X25519+ChaCha20)...");
        pump_ui();
        r = tls92_connect(&g_tls, tcp_send_cb, tcp_recv_cb, &g_tcp, g_host);
        if (r != TLS92_OK) {
            wsprintf(sbuf, "TLS failed: %s (Local AI)", tls92_global_err());
            net92_tcp_close(&g_tcp);
            g_tls = NULL;
            set_status(sbuf);
            goto done;
        }
        ws92_init(&g_ws, tls_send_cb, tls_recv_cb, rng_cb, g_tls);
    } else {
        ws92_init(&g_ws, tcp_send_cb, tcp_recv_cb, rng_cb, &g_tcp);
    }

    set_status("WebSocket RFC 6455 Upgrade...");
    pump_ui();
    r = ws92_handshake(&g_ws, g_host, g_port, g_ws_is_tls, g_path, 6000U);
    if (r != WS92_OK) {
        wsprintf(sbuf, "WS handshake failed: %s", ws92_last_err(&g_ws));
        if (g_tls) {
            tls92_close(g_tls);
            g_tls = NULL;
        }
        net92_tcp_close(&g_tcp);
        set_status(sbuf);
        goto done;
    }

    g_ws_online = 1;
    g_peer_active = 0;
    g_tx_cnt = 0;
    g_rx_cnt = 0;
    g_rtt_ms = 0UL;
    g_last_sync_tick = GetTickCount();
    SetWindowText(g_hBtnConn, "Disconnect");
    wsprintf(sbuf, "Connected %s://%s:%u%s",
             g_ws_is_tls ? "wss" : "ws", g_host, g_port, g_path);
    set_status(sbuf);
    ws_send_ping_now();

done:
    EnableWindow(g_hBtnConn, TRUE);
    SetTimer(g_hWnd, ID_TIMER_GAME, 33, NULL);
}

/* ---------------- Game logic ---------------- */

static void serve_ball(int dir)
{
    int i;
    g_bx = ((long)g_court_w * SCALE) / 2L;
    g_by = ((long)g_court_h * SCALE) / 2L;
    g_bvx = (long)dir * 72L;
    g_bvy = (long)((int)(rng_next() % 56U) - 28);
    if (g_bvy > -10L && g_bvy < 10L) g_bvy = 18L;
    g_rally = 0;
    g_serveWait = 18;
    for (i = 0; i < 6; i++) {
        g_trailX[i] = g_court_w / 2;
        g_trailY[i] = g_court_h / 2;
    }
}

static void reset_match(void)
{
    g_score1 = 0;
    g_score2 = 0;
    g_maxRally = 0;
    g_winner = 0;
    g_paused = 0;
    g_p1Y = ((long)(g_court_h - PAD_H) * SCALE) / 2L;
    g_p2Y = g_p1Y;
    serve_ball(1);
}

static void update_layout(int cw, int ch)
{
    g_cw = cw;
    g_ch = ch;
    g_court_x = 12;
    g_court_y = TOP_BAR_H;
    g_court_w = cw - 24;
    g_court_h = ch - TOP_BAR_H - BOT_BAR_H - 6;
    if (g_court_w < 200) g_court_w = 200;
    if (g_court_h < 140) g_court_h = 140;

    if (g_hUrl) {
        int btn_w = 72;
        int right_x = cw - 12;
        MoveWindow(g_hBtnReset, right_x - 54, 18, 54, 24, TRUE);
        right_x -= 60;
        MoveWindow(g_hBtnPing, right_x - 48, 18, 48, 24, TRUE);
        right_x -= 54;
        MoveWindow(g_hBtnConn, right_x - btn_w, 18, btn_w, 24, TRUE);
        right_x -= (btn_w + 8);
        MoveWindow(g_hUrl, 58, 19, (right_x > 160) ? (right_x - 58) : 102, 22, TRUE);
    }
}

static void game_tick(void)
{
    long prev1;
    long maxP;
    long target;
    long aiStep;
    long maxB;
    int bx, by, p1, p2;
    int i;

    if (g_sndTimer > 0) {
        g_sndTimer--;
        if (g_sndTimer == 0) opl_write(0xB0, 0x00);
    }

    if (g_paused || g_winner) return;

    prev1 = g_p1Y;
    if (!g_mouseMode) {
        if ((GetKeyState(VK_UP) & 0x8000) || (GetKeyState('W') & 0x8000)) {
            g_p1Y -= 8L * SCALE;
        }
        if ((GetKeyState(VK_DOWN) & 0x8000) || (GetKeyState('S') & 0x8000)) {
            g_p1Y += 8L * SCALE;
        }
    }
    maxP = (long)(g_court_h - PAD_H) * SCALE;
    if (g_p1Y < 0L) g_p1Y = 0L;
    if (g_p1Y > maxP) g_p1Y = maxP;
    g_p1Vel = g_p1Y - prev1;

    /* Right paddle: remote P2 over WebSocket, or smart local AI fallback */
    if (g_peer_active) {
        target = (long)g_peer_p2Y * SCALE;
        if (g_p2Y < target) {
            g_p2Y += 10L * SCALE;
            if (g_p2Y > target) g_p2Y = target;
        } else if (g_p2Y > target) {
            g_p2Y -= 10L * SCALE;
            if (g_p2Y < target) g_p2Y = target;
        }
    } else {
        target = g_by - ((long)PAD_H * SCALE) / 2L;
        if (g_bvx < 0L) target = maxP / 2L;
        aiStep = (5L + (long)(g_rally / 4)) * SCALE;
        if (aiStep > 8L * SCALE) aiStep = 8L * SCALE;
        if (g_p2Y < target - aiStep) g_p2Y += aiStep;
        else if (g_p2Y > target + aiStep) g_p2Y -= aiStep;
    }
    if (g_p2Y < 0L) g_p2Y = 0L;
    if (g_p2Y > maxP) g_p2Y = maxP;

    if (g_serveWait > 0) {
        g_serveWait--;
        ws_sync_tick();
        return;
    }

    for (i = 5; i > 0; i--) {
        g_trailX[i] = g_trailX[i - 1];
        g_trailY[i] = g_trailY[i - 1];
    }
    g_trailX[0] = (int)(g_bx / SCALE);
    g_trailY[0] = (int)(g_by / SCALE);

    g_bx += g_bvx;
    g_by += g_bvy;

    maxB = (long)(g_court_h - BALL_R) * SCALE;
    if (g_by < (long)BALL_R * SCALE) {
        g_by = (long)BALL_R * SCALE;
        g_bvy = -g_bvy;
        opl_tone(0x1E0, 4, 2);
    } else if (g_by > maxB) {
        g_by = maxB;
        g_bvy = -g_bvy;
        opl_tone(0x1E0, 4, 2);
    }

    bx = (int)(g_bx / SCALE);
    by = (int)(g_by / SCALE);
    p1 = (int)(g_p1Y / SCALE);
    p2 = (int)(g_p2Y / SCALE);

    if (g_bvx < 0L && bx - BALL_R <= 16 + PAD_W && bx >= 12) {
        if (by + BALL_R >= p1 && by - BALL_R <= p1 + PAD_H) {
            int offset = by - (p1 + PAD_H / 2);
            g_bx = (long)(16 + PAD_W + BALL_R) * SCALE;
            g_bvx = -g_bvx + 6L;
            if (g_bvx > 168L) g_bvx = 168L;
            g_bvy = (long)offset * 2L + g_p1Vel / 5L;
            if (g_bvy > 110L) g_bvy = 110L;
            if (g_bvy < -110L) g_bvy = -110L;
            g_rally++;
            if (g_rally > g_maxRally) g_maxRally = g_rally;
            opl_tone(0x280, 4, 3);
        }
    }

    if (g_bvx > 0L && bx + BALL_R >= g_court_w - 16 - PAD_W && bx <= g_court_w - 12) {
        if (by + BALL_R >= p2 && by - BALL_R <= p2 + PAD_H) {
            int offset = by - (p2 + PAD_H / 2);
            g_bx = (long)(g_court_w - 16 - PAD_W - BALL_R) * SCALE;
            g_bvx = -g_bvx - 6L;
            if (g_bvx < -168L) g_bvx = -168L;
            g_bvy = (long)offset * 2L;
            if (g_bvy > 110L) g_bvy = 110L;
            if (g_bvy < -110L) g_bvy = -110L;
            g_rally++;
            if (g_rally > g_maxRally) g_maxRally = g_rally;
            opl_tone(0x240, 4, 3);
        }
    }

    if (bx < 0) {
        g_score2++;
        opl_tone(0x140, 3, 8);
        if (g_score2 >= WIN_SCORE) g_winner = 2;
        else serve_ball(1);
    } else if (bx > g_court_w) {
        g_score1++;
        opl_tone(0x300, 5, 8);
        if (g_score1 >= WIN_SCORE) g_winner = 1;
        else serve_ball(-1);
    }

    ws_sync_tick();
}

/* ---------------- Retro CRT Rendering ---------------- */

static void draw_big_digit(HDC hdc, int x, int y, int d, int sz, COLORREF col)
{
    HBRUSH br;
    RECT rc;
    int r, c;
    if (d < 0) d = 0;
    if (d > 9) d = 9;
    br = CreateSolidBrush(col);
    for (r = 0; r < 5; r++) {
        for (c = 0; c < 3; c++) {
            if (g_digits[d][r] & (1 << (2 - c))) {
                rc.left = x + c * sz;
                rc.top = y + r * sz;
                rc.right = rc.left + sz - 1;
                rc.bottom = rc.top + sz - 1;
                FillRect(hdc, &rc, br);
            }
        }
    }
    DeleteObject(br);
}

static void draw_scene(HDC hdc)
{
    HDC mem;
    HBITMAP bmp, oldBmp;
    HBRUSH brBg, brCourt, brPad1, brPad2, brBall, brNet, brTrail;
    HPEN penScan, penFrame, oldPen;
    HFONT oldFont;
    RECT rc;
    char buf[96];
    int i, y, p1, p2, bx, by;
    int cx, cy, cw, ch;

    mem = CreateCompatibleDC(hdc);
    bmp = CreateCompatibleBitmap(hdc, g_cw, g_ch);
    oldBmp = (HBITMAP)SelectObject(mem, bmp);

    /* Chrome header/footer background (classic Win 3.1 gray) */
    brBg = CreateSolidBrush(RGB(192, 192, 192));
    rc.left = 0; rc.top = 0; rc.right = g_cw; rc.bottom = g_ch;
    FillRect(mem, &rc, brBg);
    DeleteObject(brBg);

    oldFont = (HFONT)SelectObject(mem, g_hFontUI);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(0, 0, 0));
    TextOut(mem, 12, 22, "Endpoint:", 9);

    /* Header mode badge */
    SetTextColor(mem, g_ws_online ? RGB(0, 110, 0) : RGB(80, 80, 80));
    wsprintf(buf, "WSPONG92  |  Transport: %s  |  P2: %s  |  Keys: W/S or Arrows / Mouse  Space=Pause  R=Reset",
             g_ws_online ? (g_ws_is_tls ? "WSS TLS 1.3" : "WS Plain") : "Offline",
             g_peer_active ? "Remote Peer" : "Local AI");
    TextOut(mem, 12, 46, buf, lstrlen(buf));

    /* Retro CRT bevel frame around court */
    cx = g_court_x;
    cy = g_court_y;
    cw = g_court_w;
    ch = g_court_h;

    penFrame = CreatePen(PS_SOLID, 2, RGB(64, 64, 64));
    oldPen = (HPEN)SelectObject(mem, penFrame);
    Rectangle(mem, cx - 2, cy - 2, cx + cw + 2, cy + ch + 2);
    SelectObject(mem, oldPen);
    DeleteObject(penFrame);

    /* Dark phosphor green CRT court */
    brCourt = CreateSolidBrush(RGB(6, 20, 14));
    rc.left = cx; rc.top = cy; rc.right = cx + cw; rc.bottom = cy + ch;
    FillRect(mem, &rc, brCourt);
    DeleteObject(brCourt);

    /* Subtle CRT scanlines */
    penScan = CreatePen(PS_SOLID, 1, RGB(10, 30, 20));
    oldPen = (HPEN)SelectObject(mem, penScan);
    for (y = cy + 3; y < cy + ch; y += 4) {
        MoveTo(mem, cx, y);
        LineTo(mem, cx + cw, y);
    }
    SelectObject(mem, oldPen);
    DeleteObject(penScan);

    /* Center phosphor net */
    brNet = CreateSolidBrush(RGB(32, 110, 72));
    for (y = cy + 8; y < cy + ch - 8; y += 16) {
        rc.left = cx + cw / 2 - 2;
        rc.top = y;
        rc.right = rc.left + 4;
        rc.bottom = y + 9;
        FillRect(mem, &rc, brNet);
    }
    DeleteObject(brNet);

    /* Block-digit scores */
    draw_big_digit(mem, cx + cw / 2 - 58, cy + 16, g_score1, 8, RGB(88, 255, 160));
    draw_big_digit(mem, cx + cw / 2 + 34, cy + 16, g_score2, 8,
                   g_peer_active ? RGB(100, 220, 255) : RGB(255, 200, 88));

    /* Rally / speed / RTT overlay */
    SetTextColor(mem, RGB(70, 180, 120));
    if (g_ws_online) {
        wsprintf(buf, "RALLY %d  MAX %d  |  RTT %lu ms  TX %u RX %u",
                 g_rally, g_maxRally, g_rtt_ms, g_tx_cnt, g_rx_cnt);
    } else {
        wsprintf(buf, "RALLY %d  MAX %d  |  LOCAL AI", g_rally, g_maxRally);
    }
    TextOut(mem, cx + 10, cy + ch - 18, buf, lstrlen(buf));

    /* Ball trail */
    for (i = 5; i >= 1; i--) {
        int shade = 35 + (5 - i) * 32;
        int r = BALL_R - i / 2;
        if (r < 2) r = 2;
        brTrail = CreateSolidBrush(RGB(0, shade, shade / 2));
        rc.left = cx + g_trailX[i] - r;
        rc.top = cy + g_trailY[i] - r;
        rc.right = cx + g_trailX[i] + r;
        rc.bottom = cy + g_trailY[i] + r;
        FillRect(mem, &rc, brTrail);
        DeleteObject(brTrail);
    }

    /* Paddles */
    p1 = (int)(g_p1Y / SCALE);
    p2 = (int)(g_p2Y / SCALE);
    brPad1 = CreateSolidBrush(RGB(96, 255, 168));
    rc.left = cx + 16;
    rc.top = cy + p1;
    rc.right = cx + 16 + PAD_W;
    rc.bottom = cy + p1 + PAD_H;
    FillRect(mem, &rc, brPad1);
    DeleteObject(brPad1);

    brPad2 = CreateSolidBrush(g_peer_active ? RGB(96, 210, 255) : RGB(255, 196, 80));
    rc.left = cx + cw - 16 - PAD_W;
    rc.top = cy + p2;
    rc.right = cx + cw - 16;
    rc.bottom = cy + p2 + PAD_H;
    FillRect(mem, &rc, brPad2);
    DeleteObject(brPad2);

    /* Ball */
    bx = (int)(g_bx / SCALE);
    by = (int)(g_by / SCALE);
    brBall = CreateSolidBrush(RGB(230, 255, 240));
    rc.left = cx + bx - BALL_R;
    rc.top = cy + by - BALL_R;
    rc.right = cx + bx + BALL_R;
    rc.bottom = cy + by + BALL_R;
    FillRect(mem, &rc, brBall);
    DeleteObject(brBall);

    /* Overlay messages */
    if (g_winner) {
        SetTextColor(mem, RGB(255, 240, 120));
        wsprintf(buf, "%s WINS!  Press R or click Reset",
                 (g_winner == 1) ? "PLAYER 1" : (g_peer_active ? "REMOTE P2" : "LOCAL AI"));
        TextOut(mem, cx + cw / 2 - 110, cy + ch / 2 - 8, buf, lstrlen(buf));
    } else if (g_paused) {
        SetTextColor(mem, RGB(140, 255, 200));
        TextOut(mem, cx + cw / 2 - 34, cy + ch / 2 - 8, "PAUSED", 6);
    }

    /* Footer status bar */
    SetTextColor(mem, RGB(0, 0, 0));
    rc.left = 10; rc.top = g_ch - BOT_BAR_H + 3; rc.right = g_cw - 10; rc.bottom = g_ch - 3;
    Rectangle(mem, rc.left, rc.top, rc.right, rc.bottom);
    TextOut(mem, rc.left + 6, rc.top + 4, g_status, lstrlen(g_status));

    SelectObject(mem, oldFont);
    BitBlt(hdc, 0, 0, g_cw, g_ch, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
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

        g_hUrl = CreateWindow("EDIT", DEFAULT_URL,
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            58, 19, 360, 22, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        SendMessage(g_hUrl, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hBtnConn = CreateWindow("BUTTON", "Connect",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            426, 18, 72, 24, hWnd, (HMENU)ID_CONNECT, g_hInst, NULL);
        SendMessage(g_hBtnConn, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hBtnPing = CreateWindow("BUTTON", "Ping",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            504, 18, 48, 24, hWnd, (HMENU)ID_PING, g_hInst, NULL);
        SendMessage(g_hBtnPing, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hBtnReset = CreateWindow("BUTTON", "Reset",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            558, 18, 54, 24, hWnd, (HMENU)ID_RESET, g_hInst, NULL);
        SendMessage(g_hBtnReset, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        GetClientRect(hWnd, &rc);
        update_layout(rc.right, rc.bottom);
        reset_match();
        opl_init();
        SetTimer(hWnd, ID_TIMER_GAME, 33, NULL);
        return 0L;

    case WM_SIZE:
        update_layout(LOWORD(lParam), HIWORD(lParam));
        InvalidateRect(hWnd, NULL, FALSE);
        return 0L;

    case WM_COMMAND:
        switch (wParam) {
        case ID_CONNECT:
            ws_do_connect();
            SetFocus(hWnd);
            return 0L;
        case ID_PING:
            ws_send_ping_now();
            SetFocus(hWnd);
            return 0L;
        case ID_RESET:
            reset_match();
            SetFocus(hWnd);
            InvalidateRect(hWnd, NULL, FALSE);
            return 0L;
        }
        break;

    case WM_LBUTTONDOWN:
        g_mouseMode = 1;
        SetFocus(hWnd);
        return 0L;

    case WM_MOUSEMOVE:
        if (g_mouseMode && (wParam & MK_LBUTTON)) {
            int my = (int)HIWORD(lParam) - g_court_y - PAD_H / 2;
            if (my < 0) my = 0;
            if (my > g_court_h - PAD_H) my = g_court_h - PAD_H;
            g_p1Y = (long)my * SCALE;
        }
        return 0L;

    case WM_KEYDOWN:
        if (wParam == VK_UP || wParam == VK_DOWN || wParam == 'W' || wParam == 'S') {
            g_mouseMode = 0;
        } else if (wParam == VK_SPACE) {
            g_paused = !g_paused;
        } else if (wParam == 'R') {
            reset_match();
        } else if (wParam == VK_ESCAPE) {
            if (g_ws_online) ws_disconnect("Disconnected - Local AI");
            else PostMessage(hWnd, WM_CLOSE, 0, 0L);
        }
        return 0L;

    case WM_TIMER:
        if (wParam == ID_TIMER_GAME) {
            game_tick();
            rc.left = 0; rc.top = g_court_y - 2; rc.right = g_cw; rc.bottom = g_ch;
            InvalidateRect(hWnd, &rc, FALSE);
        }
        return 0L;

    case WM_ERASEBKGND:
        return 1L;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        draw_scene(hdc);
        EndPaint(hWnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER_GAME);
        opl_write(0xB0, 0x00);
        ws_disconnect(NULL);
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
        wc.lpszClassName = "WSPong92Class";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("WSPong92Class",
        "WSPONG92 - WebSocket (wss://) Multiplayer Pong",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 680, 460,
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
