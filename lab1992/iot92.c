/*
 * IOT92.EXE - Native MQTT 3.1.1 over TLS 1.3 (:8883) Smart-Home Panel
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Implements real MQTT 3.1.1 wire framing:
 *   CONNECT (0x10), CONNACK (0x20), SUBSCRIBE (0x82), SUBACK (0x90),
 *   PUBLISH (0x30/0x32), PUBACK (0x40), PINGREQ (0xC0), PINGRESP (0xD0),
 *   DISCONNECT (0xE0) over NE2000 + net92 TCP + tls92 (TLS 1.3).
 *
 * Honest v1 note: TLS 1.3 X25519 + ChaCha20-Poly1305 + Finished HMAC verified;
 * full X.509 CA chain pinning is not yet bundled in v1 Win16.
 * Credentials are read from optional MQTT_HOST/MQTT_USER/MQTT_PASS DOS env
 * vars or an in-memory masked ES_PASSWORD dialog; never logged or saved.
 */

#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

#define ID_BTN_CONN    101
#define ID_BTN_DISC    102
#define ID_BTN_CFG     103
#define ID_BTN_PING    104
#define ID_BTN_SUB     105
#define ID_BTN_PUB     106
#define ID_PUB_TOPIC   107
#define ID_PUB_PAYLOAD 108
#define ID_LOG         109
#define ID_TOG0        110
#define ID_TOG1        111
#define ID_TOG2        112
#define ID_TOG3        113

#define ID_BDLG_HOST   201
#define ID_BDLG_PORT   202
#define ID_BDLG_CID    203
#define ID_BDLG_PREFIX 204
#define ID_BDLG_USER   205
#define ID_BDLG_PASS   206
#define ID_BDLG_OK     207
#define ID_BDLG_CLR    208
#define ID_BDLG_CANCEL 209

#define TIMER_POLL     1
#define TIMER_PING     2
#define LOG_CAP        12288UL
#define HIST_LEN       20

typedef struct {
    const char *label;
    const char *subtopic;
    int         state;
} IOT_SWITCH;

typedef struct {
    const char *label;
    const char *subtopic;
    const char *unit;
    int         value;
    int         min_v;
    int         max_v;
    int         hist[HIST_LEN];
    int         hist_pos;
} IOT_SENSOR;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hPubTopic;
static HWND      g_hPubPayload;
static HWND      g_hLog;
static HWND      g_hBrokerDlg;
static HFONT     g_hFontUI;
static HFONT     g_hFontBig;
static HFONT     g_hFontFixed;

static HGLOBAL   g_hLog;
static unsigned long g_log_len = 0;

static NET92_TCP  g_tcp;
static TLS92_CTX *g_tls = NULL;
static int        g_connected = 0;
static int        g_net_ready = 0;
static unsigned int g_pkt_id = 1;
static unsigned int g_keepalive_sec = 30;
static unsigned long g_rx_pkts = 0;
static unsigned long g_tx_pkts = 0;
static int        g_ping_pending = 0;
static char       g_broker[64];
static unsigned int g_port = 8883;
static char       g_client_id[40];
static char       g_prefix[32];
static char       g_user[48];
static char       g_pass[64];
static char       g_status[144];

static unsigned char g_rx_buf[1024];
static unsigned int  g_rx_len = 0;
static unsigned char g_tx_buf[512];

static IOT_SWITCH g_sw[4] = {
    { "Living Lamp",    "living/lamp",  0 },
    { "Desk Fan",       "office/fan",   0 },
    { "Porch Light",    "porch/light",  1 },
    { "Thermostat Eco", "hvac/eco",     0 }
};

static IOT_SENSOR g_sen[4] = {
    { "Temperature", "sensor/temp",     "C",   22, 10, 40, {0}, 0 },
    { "Humidity",    "sensor/humidity", "%",   48, 0, 100, {0}, 0 },
    { "Power Draw",  "sensor/watts",    "W",  184, 0, 500, {0}, 0 },
    { "Air Quality", "sensor/aqi",      "AQI", 27, 0, 150, {0}, 0 }
};

/* ---------- Utility helpers ---------- */

static char ch_lower(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static void zero_near(void *p, unsigned int n)
{
    unsigned char *b;
    unsigned int i;
    b = (unsigned char *)p;
    for (i = 0; i < n; i++) b[i] = 0;
}

static void trim_ws(char *s)
{
    int len;
    int st;
    int i;
    st = 0;
    while (s[st] == ' ' || s[st] == '\t' || s[st] == '\r' || s[st] == '\n') st++;
    if (st > 0) {
        i = 0;
        while (s[st + i] != 0) { s[i] = s[st + i]; i++; }
        s[i] = 0;
    }
    len = lstrlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = 0;
    }
}

static unsigned int parse_uint(const char *s, unsigned int defval)
{
    unsigned int v;
    int any;
    v = 0;
    any = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        v = (unsigned int)(v * 10U + (unsigned int)(*s - '0'));
        s++;
        any = 1;
    }
    return any ? v : defval;
}

static int parse_int(const char *s)
{
    int neg;
    int v;
    neg = 0;
    v = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return neg ? -v : v;
}

static void load_env_var(const char *name, char *dst, int cap)
{
    LPSTR env;
    LPSTR p;
    int tlen;
    int i;
    int match;
    int vlen;

    env = GetDOSEnvironment();
    if (!env) return;
    tlen = lstrlen(name);
    p = env;
    while (*p != 0) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || ch_lower(p[i]) != ch_lower(name[i])) {
                match = 0;
                break;
            }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p != 0 && vlen < cap - 1) dst[vlen++] = *p++;
            dst[vlen] = 0;
            trim_ws(dst);
            return;
        }
        while (*p != 0) p++;
        p++;
    }
}

static void log_line(const char *msg)
{
    char FAR *lpLog;
    unsigned int mlen;
    unsigned long i;

    if (!g_hLog) return;
    lpLog = (char FAR *)GlobalLock(g_hLog);
    if (!lpLog) return;

    mlen = (unsigned int)lstrlen(msg);
    if (g_log_len + mlen + 4 >= LOG_CAP) {
        /* Keep last half of log */
        unsigned long keep;
        keep = g_log_len / 2;
        while (keep < g_log_len && lpLog[keep] != '\n') keep++;
        if (keep < g_log_len) keep++;
        for (i = keep; i < g_log_len; i++) {
            lpLog[i - keep] = lpLog[i];
        }
        g_log_len -= keep;
        lpLog[g_log_len] = 0;
    }
    for (i = 0; i < mlen && g_log_len + 3 < LOG_CAP; i++) {
        lpLog[g_log_len++] = msg[i];
    }
    lpLog[g_log_len++] = '\r';
    lpLog[g_log_len++] = '\n';
    lpLog[g_log_len] = 0;

    if (g_hLog) {
        SetWindowText(g_hLog, (LPCSTR)lpLog);
        SendMessage(g_hLog, EM_SETSEL, 0, MAKELPARAM(32767, 32767));
    }
    GlobalUnlock(g_hLog);
}

static void set_status(const char *msg)
{
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, FALSE);
    }
}

static void push_sensor_val(int idx, int val)
{
    int i;
    g_sen[idx].value = val;
    for (i = 0; i < HIST_LEN - 1; i++) {
        g_sen[idx].hist[i] = g_sen[idx].hist[i + 1];
    }
    g_sen[idx].hist[HIST_LEN - 1] = val;
    g_sen[idx].hist_pos = HIST_LEN;
}

static void seed_history(void)
{
    static const int s0[6] = { 21, 21, 22, 22, 23, 22 };
    static const int s1[6] = { 46, 47, 48, 49, 48, 48 };
    static const int s2[6] = { 165, 178, 192, 180, 188, 184 };
    static const int s3[6] = { 24, 25, 29, 28, 26, 27 };
    int i;
    for (i = 0; i < HIST_LEN; i++) {
        g_sen[0].hist[i] = s0[i % 6];
        g_sen[1].hist[i] = s1[i % 6];
        g_sen[2].hist[i] = s2[i % 6];
        g_sen[3].hist[i] = s3[i % 6];
    }
}

/* ---------- TLS 1.3 callbacks ---------- */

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
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

/* ---------- MQTT 3.1.1 wire codec ---------- */

static unsigned int put_remlen(unsigned char *out, unsigned long len)
{
    unsigned int n;
    n = 0;
    do {
        unsigned char b;
        b = (unsigned char)(len & 0x7FUL);
        len >>= 7;
        if (len > 0) b |= 0x80;
        out[n++] = b;
    } while (len > 0 && n < 4);
    return n;
}

static int get_remlen(const unsigned char *in, unsigned int avail,
                      unsigned long *out_len, unsigned int *out_hdr)
{
    unsigned long mult;
    unsigned long val;
    unsigned int pos;
    unsigned char b;

    mult = 1UL;
    val = 0UL;
    pos = 1;
    do {
        if (pos >= avail) return 0; /* need more bytes */
        b = in[pos++];
        val += (unsigned long)(b & 0x7F) * mult;
        mult *= 128UL;
        if (pos > 5) return -1;
    } while ((b & 0x80) != 0);
    *out_len = val;
    *out_hdr = pos;
    return 1;
}

static unsigned int put_str(unsigned char *out, const char *s)
{
    unsigned int len;
    unsigned int i;
    len = (unsigned int)lstrlen(s);
    out[0] = (unsigned char)((len >> 8) & 0xFF);
    out[1] = (unsigned char)(len & 0xFF);
    for (i = 0; i < len; i++) {
        out[2 + i] = (unsigned char)s[i];
    }
    return 2U + len;
}

static int mqtt_send_pkt(unsigned char type, const unsigned char *body, unsigned int blen, int wipe)
{
    unsigned char hdr[6];
    unsigned int hlen;
    int r;

    if (!g_tls) return -1;
    hdr[0] = type;
    hlen = 1U + put_remlen(hdr + 1, (unsigned long)blen);
    r = tls92_send(g_tls, hdr, hlen);
    if (r >= 0 && blen > 0) {
        r = tls92_send(g_tls, body, blen);
    }
    if (wipe && blen > 0) {
        zero_near((void *)body, blen);
    }
    if (r >= 0) g_tx_pkts++;
    return r;
}

static void mqtt_disconnect(void)
{
    KillTimer(g_hWnd, TIMER_POLL);
    KillTimer(g_hWnd, TIMER_PING);
    if (g_tls) {
        if (g_connected) {
            mqtt_send_pkt(0xE0, g_tx_buf, 0, 0);
            log_line("TX DISCONNECT");
        }
        tls92_close(g_tls);
        g_tls = NULL;
    }
    if (g_tcp.open) {
        net92_tcp_close(&g_tcp);
    }
    g_connected = 0;
    g_ping_pending = 0;
    g_rx_len = 0;
    set_status("Disconnected (switches work in local preview mode)");
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void mqtt_subscribe_prefix(void)
{
    unsigned int p;
    char filter[48];
    char msg[88];
    unsigned int pid;

    if (!g_connected || !g_tls) return;
    wsprintf(filter, "%s#", (LPSTR)g_prefix);
    pid = g_pkt_id++;
    if (g_pkt_id == 0) g_pkt_id = 1;
    p = 0;
    g_tx_buf[p++] = (unsigned char)((pid >> 8) & 0xFF);
    g_tx_buf[p++] = (unsigned char)(pid & 0xFF);
    p += put_str(g_tx_buf + p, filter);
    g_tx_buf[p++] = 0x00; /* QoS 0 */
    if (mqtt_send_pkt(0x82, g_tx_buf, p, 0) >= 0) {
        wsprintf(msg, "TX SUBSCRIBE id=%u topic=%s", pid, (LPSTR)filter);
        log_line(msg);
    }
}

static void mqtt_publish(const char *topic, const char *payload)
{
    unsigned int p;
    unsigned int plen;
    unsigned int i;
    char msg[128];

    if (!g_connected || !g_tls) {
        wsprintf(msg, "[local] %s = %s", (LPSTR)topic, (LPSTR)payload);
        log_line(msg);
        return;
    }
    p = 0;
    p += put_str(g_tx_buf + p, topic);
    plen = (unsigned int)lstrlen(payload);
    if (p + plen >= sizeof(g_tx_buf)) {
        plen = (unsigned int)(sizeof(g_tx_buf) - p - 1);
    }
    for (i = 0; i < plen; i++) {
        g_tx_buf[p++] = (unsigned char)payload[i];
    }
    if (mqtt_send_pkt(0x30, g_tx_buf, p, 0) >= 0) {
        wsprintf(msg, "TX PUBLISH %s = %s", (LPSTR)topic, (LPSTR)payload);
        log_line(msg);
    } else {
        log_line("TX PUBLISH failed");
        mqtt_disconnect();
    }
}

static void mqtt_pingreq(void)
{
    if (!g_connected || !g_tls) {
        log_line("PINGREQ skipped (offline)");
        return;
    }
    if (mqtt_send_pkt(0xC0, g_tx_buf, 0, 0) >= 0) {
        g_ping_pending = 1;
        log_line("TX PINGREQ");
    } else {
        mqtt_disconnect();
    }
}

static void apply_incoming_publish(const char *topic, const char *payload)
{
    int i;
    char full[64];
    int on_val;

    for (i = 0; i < 4; i++) {
        wsprintf(full, "%s%s", (LPSTR)g_prefix, (LPSTR)g_sw[i].subtopic);
        if (lstrcmpi(topic, full) == 0) {
            on_val = (lstrcmpi(payload, "ON") == 0 || lstrcmpi(payload, "1") == 0 ||
                      lstrcmpi(payload, "true") == 0) ? 1 : 0;
            g_sw[i].state = on_val;
            InvalidateRect(g_hWnd, NULL, FALSE);
            return;
        }
    }
    for (i = 0; i < 4; i++) {
        wsprintf(full, "%s%s", (LPSTR)g_prefix, (LPSTR)g_sen[i].subtopic);
        if (lstrcmpi(topic, full) == 0) {
            push_sensor_val(i, parse_int(payload));
            InvalidateRect(g_hWnd, NULL, FALSE);
            return;
        }
    }
}

static void handle_mqtt_packet(unsigned char type_byte, const unsigned char *body, unsigned int blen)
{
    unsigned char ptype;
    unsigned char qos;
    char msg[144];

    ptype = (unsigned char)(type_byte & 0xF0);
    qos = (unsigned char)((type_byte >> 1) & 0x03);
    g_rx_pkts++;

    if (ptype == 0x20 && blen >= 2) {
        /* CONNACK */
        if (body[1] == 0) {
            g_connected = 1;
            log_line("RX CONNACK accepted (0x00)");
            wsprintf(msg, "Connected %s:%u | TLS 1.3 (no-CA-verify v1)", (LPSTR)g_broker, g_port);
            set_status(msg);
            mqtt_subscribe_prefix();
            SetTimer(g_hWnd, TIMER_PING, g_keepalive_sec * 1000U, NULL);
            InvalidateRect(g_hWnd, NULL, FALSE);
        } else {
            wsprintf(msg, "RX CONNACK rejected rc=%u", (unsigned int)body[1]);
            log_line(msg);
            set_status(msg);
            mqtt_disconnect();
        }
    } else if (ptype == 0x90 && blen >= 3) {
        wsprintf(msg, "RX SUBACK id=%u qos=%u",
                 ((unsigned int)body[0] << 8) | body[1], (unsigned int)body[2]);
        log_line(msg);
    } else if (ptype == 0xD0) {
        g_ping_pending = 0;
        log_line("RX PINGRESP (alive)");
    } else if (ptype == 0x30 && blen >= 2) {
        /* PUBLISH */
        unsigned int tlen;
        unsigned int off;
        char topic[64];
        char payload[64];
        unsigned int i;
        unsigned int plen;

        tlen = ((unsigned int)body[0] << 8) | body[1];
        off = 2U;
        if (off + tlen > blen) return;
        for (i = 0; i < tlen && i < sizeof(topic) - 1; i++) {
            topic[i] = (char)body[off + i];
        }
        topic[(tlen < sizeof(topic) - 1) ? tlen : sizeof(topic) - 1] = 0;
        off += tlen;
        if (qos > 0 && off + 2 <= blen) {
            if (qos == 1) {
                unsigned char ack[2];
                ack[0] = body[off];
                ack[1] = body[off + 1];
                mqtt_send_pkt(0x40, ack, 2, 0);
            }
            off += 2;
        }
        plen = (off < blen) ? (blen - off) : 0;
        if (plen >= sizeof(payload)) plen = sizeof(payload) - 1;
        for (i = 0; i < plen; i++) {
            payload[i] = (char)body[off + i];
        }
        payload[plen] = 0;
        wsprintf(msg, "RX PUBLISH %s = %s", (LPSTR)topic, (LPSTR)payload);
        log_line(msg);
        apply_incoming_publish(topic, payload);
    } else if (ptype == 0x40 && blen >= 2) {
        wsprintf(msg, "RX PUBACK id=%u", ((unsigned int)body[0] << 8) | body[1]);
        log_line(msg);
    }
}

static void mqtt_poll_rx(unsigned int timeout_ms)
{
    int r;
    unsigned long rem_len;
    unsigned int hdr_len;
    int gr;

    if (!g_tls) return;
    if (g_rx_len < sizeof(g_rx_buf)) {
        r = tls92_recv(g_tls, g_rx_buf + g_rx_len,
                       (unsigned int)(sizeof(g_rx_buf) - g_rx_len), timeout_ms);
        if (r > 0) {
            g_rx_len += (unsigned int)r;
        } else if (r == TLS92_ERR_CLOSED) {
            log_line("Broker closed TLS connection");
            mqtt_disconnect();
            return;
        }
    }
    while (g_rx_len >= 2) {
        gr = get_remlen(g_rx_buf, g_rx_len, &rem_len, &hdr_len);
        if (gr < 0) {
            log_line("Invalid MQTT remaining length");
            mqtt_disconnect();
            return;
        }
        if (gr == 0) break;
        if ((unsigned long)hdr_len + rem_len > (unsigned long)g_rx_len) {
            if ((unsigned long)hdr_len + rem_len > (unsigned long)sizeof(g_rx_buf)) {
                log_line("MQTT packet too large; resetting buffer");
                g_rx_len = 0;
            }
            break;
        }
        handle_mqtt_packet(g_rx_buf[0], g_rx_buf + hdr_len, (unsigned int)rem_len);
        {
            unsigned int total;
            unsigned int i;
            total = hdr_len + (unsigned int)rem_len;
            for (i = total; i < g_rx_len; i++) {
                g_rx_buf[i - total] = g_rx_buf[i];
            }
            g_rx_len -= total;
        }
    }
}

static void mqtt_connect(void)
{
    unsigned char ip[4];
    int r;
    unsigned int p;
    unsigned char flags;
    char msg[144];
    HCURSOR old_cur;

    mqtt_disconnect();
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    wsprintf(msg, "DNS resolving %s ...", (LPSTR)g_broker);
    set_status(msg);
    r = net92_dns(g_broker, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg, "DNS failed: %s", (LPSTR)net92_last_err());
        set_status(msg);
        log_line(msg);
        return;
    }
    g_net_ready = 1;
    r = net92_tcp_connect(&g_tcp, ip, g_port, 10000);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg, "TCP %u.%u.%u.%u:%u failed", ip[0], ip[1], ip[2], ip[3], g_port);
        set_status(msg);
        log_line(msg);
        return;
    }
    r = tls92_connect(&g_tls, tls_send_cb, tls_recv_cb, &g_tcp, g_broker);
    if (r != TLS92_OK || !g_tls) {
        wsprintf(msg, "TLS 1.3 failed: %s", (LPSTR)tls92_last_err(g_tls));
        if (g_tls) { tls92_close(g_tls); g_tls = NULL; }
        net92_tcp_close(&g_tcp);
        SetCursor(old_cur);
        set_status(msg);
        log_line(msg);
        return;
    }

    /* Build MQTT 3.1.1 CONNECT packet */
    p = 0;
    p += put_str(g_tx_buf + p, "MQTT");
    g_tx_buf[p++] = 0x04; /* Protocol Level 4 = MQTT 3.1.1 */
    flags = 0x02; /* Clean Session */
    if (g_user[0]) flags |= 0x80;
    if (g_pass[0]) flags |= 0x40;
    g_tx_buf[p++] = flags;
    g_tx_buf[p++] = (unsigned char)((g_keepalive_sec >> 8) & 0xFF);
    g_tx_buf[p++] = (unsigned char)(g_keepalive_sec & 0xFF);
    p += put_str(g_tx_buf + p, g_client_id);
    if (g_user[0]) p += put_str(g_tx_buf + p, g_user);
    if (g_pass[0]) p += put_str(g_tx_buf + p, g_pass);

    r = mqtt_send_pkt(0x10, g_tx_buf, p, 1); /* wipe buffer containing password */
    SetCursor(old_cur);
    if (r < 0) {
        log_line("TX CONNECT failed");
        mqtt_disconnect();
        return;
    }
    wsprintf(msg, "TX CONNECT id=%s user=%s (pass=%s)",
             (LPSTR)g_client_id,
             (LPSTR)(g_user[0] ? g_user : "(anon)"),
             (LPSTR)(g_pass[0] ? "SET" : "NONE"));
    log_line(msg);
    set_status("Awaiting CONNACK ...");
    mqtt_poll_rx(4000);
    if (g_connected) {
        SetTimer(g_hWnd, TIMER_POLL, 150, NULL);
    }
}

/* ---------- Broker config dialog ---------- */

long FAR PASCAL _export BrokerDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char buf[64];
    HWND hC;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Broker Host:", WS_CHILD | WS_VISIBLE, 12, 14, 82, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", g_broker, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            98, 10, 174, 22, hDlg, (HMENU)ID_BDLG_HOST, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        wsprintf(buf, "%u", g_port);
        hC = CreateWindow("EDIT", buf, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            278, 10, 50, 22, hDlg, (HMENU)ID_BDLG_PORT, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("STATIC", "Client ID:", WS_CHILD | WS_VISIBLE, 12, 42, 82, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", g_client_id, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            98, 38, 230, 22, hDlg, (HMENU)ID_BDLG_CID, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("STATIC", "Topic Prefix:", WS_CHILD | WS_VISIBLE, 12, 70, 82, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", g_prefix, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            98, 66, 230, 22, hDlg, (HMENU)ID_BDLG_PREFIX, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("STATIC", "Username:", WS_CHILD | WS_VISIBLE, 12, 98, 82, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", g_user, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            98, 94, 230, 22, hDlg, (HMENU)ID_BDLG_USER, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("STATIC", "Password:", WS_CHILD | WS_VISIBLE, 12, 126, 82, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            98, 122, 230, 22, hDlg, (HMENU)ID_BDLG_PASS, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            64, 158, 72, 24, hDlg, (HMENU)ID_BDLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear Pass", WS_CHILD | WS_VISIBLE,
            144, 158, 84, 24, hDlg, (HMENU)ID_BDLG_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            236, 158, 72, 24, hDlg, (HMENU)ID_BDLG_CANCEL, g_hInst, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BDLG_OK) {
            GetDlgItemText(hDlg, ID_BDLG_HOST, g_broker, sizeof(g_broker));
            trim_ws(g_broker);
            GetDlgItemText(hDlg, ID_BDLG_PORT, buf, sizeof(buf));
            g_port = parse_uint(buf, 8883);
            GetDlgItemText(hDlg, ID_BDLG_CID, g_client_id, sizeof(g_client_id));
            trim_ws(g_client_id);
            GetDlgItemText(hDlg, ID_BDLG_PREFIX, g_prefix, sizeof(g_prefix));
            trim_ws(g_prefix);
            GetDlgItemText(hDlg, ID_BDLG_USER, g_user, sizeof(g_user));
            trim_ws(g_user);
            GetDlgItemText(hDlg, ID_BDLG_PASS, buf, sizeof(buf));
            if (buf[0]) {
                lstrcpyn(g_pass, buf, sizeof(g_pass));
                g_pass[sizeof(g_pass) - 1] = 0;
            }
            zero_near(buf, sizeof(buf));
            SetDlgItemText(hDlg, ID_BDLG_PASS, "");
            set_status("Broker config updated (password in RAM only)");
            InvalidateRect(g_hWnd, NULL, FALSE);
            DestroyWindow(hDlg);
        } else if (wParam == ID_BDLG_CLR) {
            zero_near(g_pass, sizeof(g_pass));
            SetDlgItemText(hDlg, ID_BDLG_PASS, "");
            set_status("MQTT password cleared from RAM");
            DestroyWindow(hDlg);
        } else if (wParam == ID_BDLG_CANCEL) {
            SetDlgItemText(hDlg, ID_BDLG_PASS, "");
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        SetDlgItemText(hDlg, ID_BDLG_PASS, "");
        DestroyWindow(hDlg);
        return 0;

    case WM_DESTROY:
        g_hBrokerDlg = NULL;
        EnableWindow(g_hWnd, TRUE);
        SetActiveWindow(g_hWnd);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_broker_dialog(void)
{
    RECT rc;
    if (g_hBrokerDlg) { SetActiveWindow(g_hBrokerDlg); return; }
    GetWindowRect(g_hWnd, &rc);
    g_hBrokerDlg = CreateWindow("Iot92BrokerDlg", "MQTT 3.1.1 Broker Config",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        rc.left + 90, rc.top + 50, 348, 218, g_hWnd, NULL, g_hInst, NULL);
    if (g_hBrokerDlg) {
        EnableWindow(g_hWnd, FALSE);
        UpdateWindow(g_hBrokerDlg);
    }
}

/* ---------- Painting ---------- */

static void draw_bevel_box(HDC hdc, int x, int y, int w, int h, COLORREF fill)
{
    HBRUSH br;
    HPEN pw;
    HPEN pd;
    HPEN op;
    RECT r;

    r.left = x; r.top = y; r.right = x + w; r.bottom = y + h;
    br = CreateSolidBrush(fill);
    FillRect(hdc, &r, br);
    DeleteObject(br);

    pw = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    pd = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
    op = (HPEN)SelectObject(hdc, pw);
    MoveTo(hdc, x, y + h - 1); LineTo(hdc, x, y); LineTo(hdc, x + w - 1, y);
    SelectObject(hdc, pd);
    MoveTo(hdc, x + w - 1, y); LineTo(hdc, x + w - 1, y + h - 1); LineTo(hdc, x, y + h - 1);
    SelectObject(hdc, op);
    DeleteObject(pw);
    DeleteObject(pd);
}

static void draw_dashboard(HDC hdc, int cw, int ch)
{
    int i;
    int card_w;
    int x;
    int y;
    HBRUSH br;
    RECT r;
    char buf[64];

    SetBkMode(hdc, TRANSPARENT);
    card_w = (cw - 40) / 4;
    if (card_w < 120) card_w = 120;

    /* Section 1: Switches */
    y = 42;
    for (i = 0; i < 4; i++) {
        x = 8 + i * (card_w + 8);
        draw_bevel_box(hdc, x, y, card_w, 78, RGB(212, 208, 200));

        /* Status LED */
        br = CreateSolidBrush(g_sw[i].state ? RGB(0, 196, 48) : RGB(96, 96, 96));
        SelectObject(hdc, br);
        Ellipse(hdc, x + card_w - 22, y + 10, x + card_w - 8, y + 24);
        DeleteObject(br);

        SelectObject(hdc, g_hFontUI);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, x + 8, y + 8, g_sw[i].label, lstrlen(g_sw[i].label));

        SetTextColor(hdc, RGB(64, 64, 64));
        wsprintf(buf, "%s%s", (LPSTR)g_prefix, (LPSTR)g_sw[i].subtopic);
        TextOut(hdc, x + 8, y + 26, buf, lstrlen(buf));

        SetTextColor(hdc, g_sw[i].state ? RGB(0, 120, 0) : RGB(96, 96, 96));
        wsprintf(buf, "State: %s", (LPSTR)(g_sw[i].state ? "ON" : "OFF"));
        TextOut(hdc, x + 8, y + 48, buf, lstrlen(buf));
    }

    /* Section 2: Sensors + Sparkline */
    y = 132;
    for (i = 0; i < 4; i++) {
        int j;
        int sx;
        int range;
        int bh;
        x = 8 + i * (card_w + 8);
        draw_bevel_box(hdc, x, y, card_w, 96, RGB(18, 28, 36));

        SelectObject(hdc, g_hFontUI);
        SetTextColor(hdc, RGB(160, 210, 220));
        TextOut(hdc, x + 8, y + 6, g_sen[i].label, lstrlen(g_sen[i].label));

        SelectObject(hdc, g_hFontBig);
        SetTextColor(hdc, RGB(80, 255, 160));
        wsprintf(buf, "%d %s", g_sen[i].value, (LPSTR)g_sen[i].unit);
        TextOut(hdc, x + 8, y + 24, buf, lstrlen(buf));

        /* Mini sparkline bars */
        range = g_sen[i].max_v - g_sen[i].min_v;
        if (range < 1) range = 1;
        br = CreateSolidBrush(RGB(40, 200, 140));
        for (j = 0; j < HIST_LEN; j++) {
            int v;
            v = g_sen[i].hist[j] - g_sen[i].min_v;
            if (v < 0) v = 0;
            if (v > range) v = range;
            bh = (int)(((long)v * 28L) / (long)range);
            if (bh < 2) bh = 2;
            sx = x + 8 + j * ((card_w - 16) / HIST_LEN);
            r.left = sx;
            r.right = sx + ((card_w - 16) / HIST_LEN) - 1;
            if (r.right <= r.left) r.right = r.left + 1;
            r.bottom = y + 86;
            r.top = r.bottom - bh;
            FillRect(hdc, &r, br);
        }
        DeleteObject(br);
    }

    /* Status bar */
    SelectObject(hdc, g_hFontUI);
    SetTextColor(hdc, RGB(0, 0, 0));
    r.left = 8; r.right = cw - 8; r.top = ch - 22; r.bottom = ch - 4;
    draw_bevel_box(hdc, r.left, r.top, r.right - r.left, r.bottom - r.top, RGB(212, 208, 200));
    r.left += 6;
    DrawText(hdc, g_status, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    wsprintf(buf, "TX:%lu RX:%lu", g_tx_pkts, g_rx_pkts);
    r.left = cw - 130; r.right = cw - 14;
    SetTextColor(hdc, g_connected ? RGB(0, 110, 0) : RGB(80, 80, 80));
    DrawText(hdc, buf, -1, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

static void layout_controls(HWND hWnd)
{
    RECT rc;
    int cw;
    int ch;
    int card_w;
    int i;
    int log_y;

    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 480) cw = 480;
    if (ch < 320) ch = 320;

    card_w = (cw - 40) / 4;
    for (i = 0; i < 4; i++) {
        HWND hT;
        hT = GetDlgItem(hWnd, ID_TOG0 + i);
        if (hT) MoveWindow(hT, 8 + i * (card_w + 8) + card_w - 64, 86, 56, 22, TRUE);
    }
    log_y = 266;
    if (g_hPubTopic)   MoveWindow(g_hPubTopic, 8, 238, (cw - 110) / 2, 22, TRUE);
    if (g_hPubPayload) MoveWindow(g_hPubPayload, 14 + (cw - 110) / 2, 238, (cw - 110) / 2 - 6, 22, TRUE);
    if (GetDlgItem(hWnd, ID_BTN_PUB)) {
        MoveWindow(GetDlgItem(hWnd, ID_BTN_PUB), cw - 88, 237, 80, 24, TRUE);
    }
    if (g_hLog) MoveWindow(g_hLog, 8, log_y, cw - 16, ch - log_y - 28, TRUE);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    HWND hB;
    int i;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
        g_hFontBig = CreateFont(-20, 0, 0, 0, FW_BOLD, 0, 0, 0,
            ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
        g_hFontFixed = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        hB = CreateWindow("BUTTON", "Connect", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            8, 8, 72, 24, hWnd, (HMENU)ID_BTN_CONN, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Disconnect", WS_CHILD | WS_VISIBLE,
            86, 8, 80, 24, hWnd, (HMENU)ID_BTN_DISC, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Broker Cfg", WS_CHILD | WS_VISIBLE,
            172, 8, 80, 24, hWnd, (HMENU)ID_BTN_CFG, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "PINGREQ", WS_CHILD | WS_VISIBLE,
            258, 8, 74, 24, hWnd, (HMENU)ID_BTN_PING, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Subscribe", WS_CHILD | WS_VISIBLE,
            338, 8, 76, 24, hWnd, (HMENU)ID_BTN_SUB, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        for (i = 0; i < 4; i++) {
            hB = CreateWindow("BUTTON", "Toggle", WS_CHILD | WS_VISIBLE,
                100, 86, 56, 22, hWnd, (HMENU)(ID_TOG0 + i), g_hInst, NULL);
            if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }

        g_hPubTopic = CreateWindow("EDIT", "home/living/lamp",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            8, 238, 220, 22, hWnd, (HMENU)ID_PUB_TOPIC, g_hInst, NULL);
        g_hPubPayload = CreateWindow("EDIT", "ON",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            236, 238, 220, 22, hWnd, (HMENU)ID_PUB_PAYLOAD, g_hInst, NULL);
        hB = CreateWindow("BUTTON", "Publish", WS_CHILD | WS_VISIBLE,
            464, 237, 80, 24, hWnd, (HMENU)ID_BTN_PUB, g_hInst, NULL);
        g_hLog = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            8, 266, 580, 120, hWnd, (HMENU)ID_LOG, g_hInst, NULL);

        if (g_hFontUI) {
            SendMessage(g_hPubTopic, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hPubPayload, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }
        if (g_hFontFixed) SendMessage(g_hLog, WM_SETFONT, (WPARAM)g_hFontFixed, FALSE);

        lstrcpy(g_broker, "test.mosquitto.org");
        lstrcpy(g_client_id, "win31-iot92");
        lstrcpy(g_prefix, "home/");
        load_env_var("MQTT_HOST", g_broker, sizeof(g_broker));
        load_env_var("MQTT_USER", g_user, sizeof(g_user));
        load_env_var("MQTT_PASS", g_pass, sizeof(g_pass));
        seed_history();
        if (net92_init() == NET92_OK) g_net_ready = 1;

        log_line("IOT92 - Native MQTT 3.1.1 over TLS 1.3 (:8883) ready.");
        log_line("Note (v1): Finished HMAC-SHA256 verified; no X.509 CA pin yet.");
        log_line("Click Connect to attach to broker, or toggle switches in preview mode.");
        wsprintf(g_status, "Ready | %s:%u | %s | no-CA-verify v1",
                 (LPSTR)g_broker, g_port, (LPSTR)(g_net_ready ? "NE2000 OK" : "Offline"));
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_POLL && g_connected) {
            mqtt_poll_rx(20);
        } else if (wParam == TIMER_PING && g_connected) {
            if (g_ping_pending) {
                log_line("Keepalive PINGRESP timeout; disconnecting");
                mqtt_disconnect();
            } else {
                mqtt_pingreq();
            }
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_CONN) {
            mqtt_connect();
        } else if (wParam == ID_BTN_DISC) {
            mqtt_disconnect();
        } else if (wParam == ID_BTN_CFG) {
            open_broker_dialog();
        } else if (wParam == ID_BTN_PING) {
            mqtt_pingreq();
        } else if (wParam == ID_BTN_SUB) {
            mqtt_subscribe_prefix();
        } else if (wParam == ID_BTN_PUB) {
            char topic[64];
            char payload[64];
            GetWindowText(g_hPubTopic, topic, sizeof(topic));
            GetWindowText(g_hPubPayload, payload, sizeof(payload));
            trim_ws(topic);
            trim_ws(payload);
            if (topic[0]) mqtt_publish(topic, payload);
        } else if (wParam >= ID_TOG0 && wParam <= ID_TOG3) {
            int idx;
            char topic[64];
            idx = (int)(wParam - ID_TOG0);
            g_sw[idx].state = !g_sw[idx].state;
            wsprintf(topic, "%s%s", (LPSTR)g_prefix, (LPSTR)g_sw[idx].subtopic);
            mqtt_publish(topic, g_sw[idx].state ? "ON" : "OFF");
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        draw_dashboard(hdc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        mqtt_disconnect();
        zero_near(g_pass, sizeof(g_pass));
        if (g_hFontUI) DeleteObject(g_hFontUI);
        if (g_hFontBig) DeleteObject(g_hFontBig);
        if (g_hLog) GlobalFree(g_hLog);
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
    g_hLog = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, LOG_CAP);
    if (!g_hLog) return 1;

    zero_near(&wc, sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(LTGRAY_BRUSH);
    wc.lpszClassName = "Iot92WndClass";
    if (!RegisterClass(&wc)) return 1;

    wc.lpfnWndProc = BrokerDlgProc;
    wc.lpszClassName = "Iot92BrokerDlg";
    RegisterClass(&wc);

    hWnd = CreateWindow("Iot92WndClass", "IOT92 - MQTT 3.1.1 over TLS 1.3 Smart-Home Panel",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 624, 446,
        NULL, NULL, hInst, NULL);
    if (!hWnd) return 1;

    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
