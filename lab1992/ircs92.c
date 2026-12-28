/*
 * IRCS92.EXE - Implicit-TLS IRC Client (irc.libera.chat:6697 default)
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Implicit TLS 1.3 via NE2000 + net92 + tls92 (X25519 + ChaCha20-Poly1305)
 *   - Tabbed channel pane (Status + up to 5 channels)
 *   - Nicklist sidebar (353 RPL_NAMREPLY / JOIN / PART / QUIT / NICK)
 *   - Yamaha OPL3 (0x388/0x389) highlight chime when nick is mentioned
 *   - Slash commands: /join, /part, /msg, /me, /nick, /topic, /quit, /key,
 *     /help, and /ask (sequential TLS 1.3 Gemini call — cleanly disconnects
 *     IRC, queries generativelanguage.googleapis.com:443, then reconnects!)
 *
 * Honest v1 security note: TLS 1.3 Finished HMAC-SHA256 verified; no X.509
 * CA chain pin yet in v1 Win16. GEMINI_API_KEY is read via GetDOSEnvironment()
 * or masked ES_PASSWORD dialog and is never logged or saved to disk.
 */

#include <windows.h>
#include <conio.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

#define ID_SERVER     101
#define ID_PORT       102
#define ID_NICK       103
#define ID_BTN_CONN   104
#define ID_BTN_DISC   105
#define ID_BTN_MUTE   106
#define ID_CHAT       107
#define ID_NICKS      108
#define ID_INPUT      109
#define ID_BTN_SEND   110
#define ID_TAB0       120

#define ID_KDLG_EDIT  201
#define ID_KDLG_OK    202
#define ID_KDLG_CLR   203
#define ID_KDLG_CAN   204

#define TIMER_POLL    1
#define MAX_TABS      6
#define MAX_NICKS     48
#define NICK_LEN      24
#define TAB_LOG_CAP   8192UL

#define GEM_HOST      "generativelanguage.googleapis.com"
#define GEM_PATH      "/v1beta/models/gemini-3.8-flash:generateContent"

typedef struct {
    char          name[32];
    int           active;
    int           unread;
    int           highlight;
    HGLOBAL       hLog;
    unsigned long log_len;
    int           nnicks;
    char          nicks[MAX_NICKS][NICK_LEN];
} IRC_TAB;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hServer;
static HWND      g_hPort;
static HWND      g_hNick;
static HWND      g_hChat;
static HWND      g_hNicks;
static HWND      g_hInput;
static HWND      g_hKeyDlg;
static HFONT     g_hFontUI;
static HFONT     g_hFontFixed;

static IRC_TAB   g_tabs[MAX_TABS];
static int       g_cur_tab = 0;

static NET92_TCP g_tcp;
static TLS92_CTX *g_tls = NULL;
static int       g_connected = 0;
static int       g_muted = 0;
static int       g_opl_ready = 0;

static char      g_server[64];
static unsigned int g_port = 6697;
static char      g_nick[NICK_LEN];
static char      g_api_key[160];
static char      g_line_buf[560];
static unsigned int g_line_pos = 0;
static char      g_near[512];
static char      g_status[144];

/* ---------- Small utilities ---------- */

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

static int str_contains_ci(const char *hay, const char *needle)
{
    int i;
    int j;
    int hl;
    int nl;
    hl = lstrlen(hay);
    nl = lstrlen(needle);
    if (nl == 0 || hl < nl) return 0;
    for (i = 0; i <= hl - nl; i++) {
        for (j = 0; j < nl; j++) {
            if (ch_lower(hay[i + j]) != ch_lower(needle[j])) break;
        }
        if (j == nl) return 1;
    }
    return 0;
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
    v = 0; any = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        v = (unsigned int)(v * 10U + (unsigned int)(*s - '0'));
        s++;
        any = 1;
    }
    return any ? v : defval;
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

/* ---------- Yamaha OPL3 (0x388/0x389) highlight chime ---------- */

static void opl_write(unsigned char reg, unsigned char val)
{
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 35; i++) inp(0x388);
}

static void opl_init(void)
{
    int r;
    for (r = 0; r < 245; r++) opl_write((unsigned char)r, 0);
    opl_write(0x20, 0x21);
    opl_write(0x40, 0x10);
    opl_write(0x60, 0xF2);
    opl_write(0x80, 0x77);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x04);
    opl_write(0x63, 0xF2);
    opl_write(0x83, 0x77);
    opl_write(0xC0, 0x04);
    g_opl_ready = 1;
}

static void opl_chime(void)
{
    unsigned long t;
    if (g_muted || !g_opl_ready) return;
    /* Crisp two-note bell (E5 -> B5) */
    opl_write(0xB0, 0x00);
    opl_write(0xA0, 0xE8); /* E5 */
    opl_write(0xB0, 0x20 | (5 << 2) | 1);
    t = GetTickCount();
    while (GetTickCount() - t < 75UL) { /* tiny delay */ }
    opl_write(0xB0, 0x00);
    opl_write(0xA0, 0x8B); /* B5 */
    opl_write(0xB0, 0x20 | (5 << 2) | 2);
    t = GetTickCount();
    while (GetTickCount() - t < 95UL) { /* tiny delay */ }
    opl_write(0xB0, 0x00);
}

/* ---------- Tab / log / nicklist management ---------- */

static void set_status(const char *msg)
{
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        RECT r;
        GetClientRect(g_hWnd, &r);
        r.top = r.bottom - 22;
        InvalidateRect(g_hWnd, &r, TRUE);
    }
}

static void update_tab_buttons(void)
{
    int i;
    HWND hB;
    char lbl[40];

    for (i = 0; i < MAX_TABS; i++) {
        hB = GetDlgItem(g_hWnd, ID_TAB0 + i);
        if (!hB) continue;
        if (g_tabs[i].active) {
            if (i == g_cur_tab) {
                wsprintf(lbl, "[%s]", (LPSTR)g_tabs[i].name);
            } else if (g_tabs[i].highlight) {
                wsprintf(lbl, "!%s!", (LPSTR)g_tabs[i].name);
            } else if (g_tabs[i].unread) {
                wsprintf(lbl, "*%s", (LPSTR)g_tabs[i].name);
            } else {
                lstrcpy(lbl, g_tabs[i].name);
            }
            SetWindowText(hB, lbl);
            ShowWindow(hB, SW_SHOW);
        } else {
            ShowWindow(hB, SW_HIDE);
        }
    }
}

static void refresh_nicklist_ui(void)
{
    int i;
    IRC_TAB *t;
    SendMessage(g_hNicks, LB_RESETCONTENT, 0, 0L);
    t = &g_tabs[g_cur_tab];
    for (i = 0; i < t->nnicks; i++) {
        SendMessage(g_hNicks, LB_ADDSTRING, 0, (LPARAM)(LPSTR)t->nicks[i]);
    }
}

static void refresh_chat_ui(void)
{
    char FAR *lpLog;
    IRC_TAB *t;
    t = &g_tabs[g_cur_tab];
    if (!t->hLog) return;
    lpLog = (char FAR *)GlobalLock(t->hLog);
    if (lpLog) {
        SetWindowText(g_hChat, (LPCSTR)lpLog);
        SendMessage(g_hChat, EM_SETSEL, 0, MAKELPARAM(32767, 32767));
        GlobalUnlock(t->hLog);
    }
    refresh_nicklist_ui();
}

static void switch_tab(int idx)
{
    if (idx < 0 || idx >= MAX_TABS || !g_tabs[idx].active) return;
    g_cur_tab = idx;
    g_tabs[idx].unread = 0;
    g_tabs[idx].highlight = 0;
    update_tab_buttons();
    refresh_chat_ui();
}

static int find_tab(const char *name)
{
    int i;
    for (i = 0; i < MAX_TABS; i++) {
        if (g_tabs[i].active && lstrcmpi(g_tabs[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int ensure_tab(const char *name)
{
    int idx;
    int i;
    idx = find_tab(name);
    if (idx >= 0) return idx;
    for (i = 1; i < MAX_TABS; i++) {
        if (!g_tabs[i].active) {
            g_tabs[i].active = 1;
            g_tabs[i].unread = 0;
            g_tabs[i].highlight = 0;
            g_tabs[i].nnicks = 0;
            g_tabs[i].log_len = 0;
            lstrcpyn(g_tabs[i].name, name, sizeof(g_tabs[i].name));
            g_tabs[i].name[sizeof(g_tabs[i].name) - 1] = 0;
            update_tab_buttons();
            return i;
        }
    }
    return g_cur_tab;
}

static void tab_append(int idx, const char *text)
{
    IRC_TAB *t;
    char FAR *lpLog;
    unsigned int len;
    unsigned long i;

    if (idx < 0 || idx >= MAX_TABS) idx = 0;
    t = &g_tabs[idx];
    if (!t->hLog) return;
    lpLog = (char FAR *)GlobalLock(t->hLog);
    if (!lpLog) return;

    len = (unsigned int)lstrlen(text);
    if (t->log_len + len + 4 >= TAB_LOG_CAP) {
        unsigned long keep;
        keep = t->log_len / 2;
        while (keep < t->log_len && lpLog[keep] != '\n') keep++;
        if (keep < t->log_len) keep++;
        for (i = keep; i < t->log_len; i++) lpLog[i - keep] = lpLog[i];
        t->log_len -= keep;
        lpLog[t->log_len] = 0;
    }
    for (i = 0; i < len && t->log_len + 3 < TAB_LOG_CAP; i++) {
        lpLog[t->log_len++] = text[i];
    }
    lpLog[t->log_len++] = '\r';
    lpLog[t->log_len++] = '\n';
    lpLog[t->log_len] = 0;

    if (idx == g_cur_tab) {
        SetWindowText(g_hChat, (LPCSTR)lpLog);
        SendMessage(g_hChat, EM_SETSEL, 0, MAKELPARAM(32767, 32767));
    } else {
        t->unread = 1;
        update_tab_buttons();
    }
    GlobalUnlock(t->hLog);
}

static void tab_add_nick(int idx, const char *nick)
{
    IRC_TAB *t;
    int i;
    if (idx < 0 || idx >= MAX_TABS) return;
    t = &g_tabs[idx];
    /* Strip leading mode prefixes */
    while (*nick == '@' || *nick == '+' || *nick == '%' || *nick == '~') nick++;
    if (*nick == 0) return;
    for (i = 0; i < t->nnicks; i++) {
        if (lstrcmpi(t->nicks[i], nick) == 0) return;
    }
    if (t->nnicks < MAX_NICKS) {
        lstrcpyn(t->nicks[t->nnicks], nick, NICK_LEN);
        t->nicks[t->nnicks][NICK_LEN - 1] = 0;
        t->nnicks++;
        if (idx == g_cur_tab) refresh_nicklist_ui();
    }
}

static void tab_remove_nick(int idx, const char *nick)
{
    IRC_TAB *t;
    int i;
    int j;
    if (idx < 0 || idx >= MAX_TABS) return;
    t = &g_tabs[idx];
    for (i = 0; i < t->nnicks; i++) {
        if (lstrcmpi(t->nicks[i], nick) == 0) {
            for (j = i; j < t->nnicks - 1; j++) lstrcpy(t->nicks[j], t->nicks[j + 1]);
            t->nnicks--;
            if (idx == g_cur_tab) refresh_nicklist_ui();
            return;
        }
    }
}

/* ---------- TLS 1.3 transport ---------- */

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

static void irc_send_raw(const char *line)
{
    char buf[540];
    if (!g_tls || !g_connected) return;
    wsprintf(buf, "%s\r\n", (LPSTR)line);
    tls92_send(g_tls, (const unsigned char *)buf, (unsigned int)lstrlen(buf));
}

static void irc_disconnect(int send_quit)
{
    KillTimer(g_hWnd, TIMER_POLL);
    if (g_tls) {
        if (send_quit && g_connected) {
            irc_send_raw("QUIT :IRCS92 Windows 3.1");
        }
        tls92_close(g_tls);
        g_tls = NULL;
    }
    if (g_tcp.open) net92_tcp_close(&g_tcp);
    g_connected = 0;
    g_line_pos = 0;
}

static int irc_connect(void)
{
    unsigned char ip[4];
    char port_s[12];
    char msg[160];
    HCURSOR old_cur;
    int r;

    irc_disconnect(0);
    GetWindowText(g_hServer, g_server, sizeof(g_server));
    GetWindowText(g_hPort, port_s, sizeof(port_s));
    GetWindowText(g_hNick, g_nick, sizeof(g_nick));
    trim_ws(g_server);
    trim_ws(g_nick);
    g_port = parse_uint(port_s, 6697);
    if (g_server[0] == 0 || g_nick[0] == 0) {
        set_status("Enter server and nick");
        return -1;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    wsprintf(msg, "[TLS] Resolving %s:%u ...", (LPSTR)g_server, g_port);
    tab_append(0, msg);
    set_status(msg);

    if (net92_dns(g_server, ip) != NET92_OK) {
        SetCursor(old_cur);
        tab_append(0, "[ERR] DNS lookup failed.");
        set_status("DNS failed");
        return -1;
    }
    if (net92_tcp_connect(&g_tcp, ip, g_port, 10000) != NET92_OK) {
        SetCursor(old_cur);
        tab_append(0, "[ERR] TCP connect failed.");
        set_status("TCP connect failed");
        return -1;
    }
    r = tls92_connect(&g_tls, tls_send_cb, tls_recv_cb, &g_tcp, g_server);
    SetCursor(old_cur);
    if (r != TLS92_OK || !g_tls) {
        if (g_tls) { tls92_close(g_tls); g_tls = NULL; }
        net92_tcp_close(&g_tcp);
        wsprintf(msg, "[ERR] TLS 1.3 failed: %s", (LPSTR)tls92_last_err(NULL));
        tab_append(0, msg);
        set_status("TLS 1.3 handshake failed");
        return -1;
    }

    g_connected = 1;
    wsprintf(msg, "NICK %s", (LPSTR)g_nick);
    irc_send_raw(msg);
    wsprintf(msg, "USER %s 0 * :IRCS92 Windows 3.1 TLS 1.3", (LPSTR)g_nick);
    irc_send_raw(msg);

    wsprintf(msg, "Connected %s:%u | TLS 1.3 X25519+ChaCha20 (no-CA-verify v1)", (LPSTR)g_server, g_port);
    set_status(msg);
    tab_append(0, msg);
    SetTimer(g_hWnd, TIMER_POLL, 80, NULL);
    return 0;
}

/* ---------- Sequential TLS 1.3 /ask Gemini command ---------- */

static void json_escape(const char *src, char *dst, int cap)
{
    int i;
    int o;
    o = 0;
    for (i = 0; src[i] != 0 && o + 2 < cap; i++) {
        char c;
        c = src[i];
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = c; }
        else if (c == '\n') { dst[o++] = '\\'; dst[o++] = 'n'; }
        else if (c == '\r') { /* skip */ }
        else if ((unsigned char)c >= 0x20) { dst[o++] = c; }
    }
    dst[o] = 0;
}

static void extract_gemini_text(const char *raw, int len, char *out, int cap)
{
    const char *p;
    const char *end;
    int o;

    end = raw + len;
    p = strstr(raw, "\"text\"");
    if (!p) {
        lstrcpyn(out, "(No text field in Gemini response; check API key.)", cap);
        out[cap - 1] = 0;
        return;
    }
    p += 6;
    while (p < end && *p != '"') p++;
    if (p < end) p++;
    o = 0;
    while (p < end && o < cap - 1) {
        if (*p == '"') break;
        if (*p == '\\' && p + 1 < end) {
            p++;
            if (*p == 'n') out[o++] = ' ';
            else if (*p == 'r' || *p == 't') out[o++] = ' ';
            else out[o++] = *p;
            p++;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = 0;
}

static void do_ask_gemini(int target_tab, const char *prompt)
{
    int was_conn;
    char saved_chans[MAX_TABS][32];
    int i;
    int n_rejoin;
    unsigned char ip[4];
    NET92_TCP gtcp;
    TLS92_CTX *gtls;
    char esc[240];
    char body[300];
    char req[460];
    char resp[512];
    char reply[360];
    int total;
    int r;

    if (g_api_key[0] == 0) {
        load_env_var("GEMINI_API_KEY", g_api_key, sizeof(g_api_key));
    }
    if (g_api_key[0] == 0) {
        tab_append(target_tab, "[AI] GEMINI_API_KEY not set. Type /key to enter in RAM.");
        return;
    }

    was_conn = g_connected;
    n_rejoin = 0;
    if (was_conn) {
        for (i = 1; i < MAX_TABS; i++) {
            if (g_tabs[i].active && g_tabs[i].name[0] == '#') {
                lstrcpy(saved_chans[n_rejoin++], g_tabs[i].name);
            }
        }
        tab_append(target_tab, "[AI] Pausing IRC for sequential TLS 1.3 Gemini call...");
        irc_disconnect(1);
    }

    if (net92_dns(GEM_HOST, ip) != NET92_OK ||
        net92_tcp_connect(&gtcp, ip, 443, 10000) != NET92_OK) {
        tab_append(target_tab, "[AI] Network connect to Gemini failed.");
        if (was_conn && irc_connect() == 0) {
            for (i = 0; i < n_rejoin; i++) {
                wsprintf(req, "JOIN %s", (LPSTR)saved_chans[i]);
                irc_send_raw(req);
            }
        }
        return;
    }
    gtls = NULL;
    if (tls92_connect(&gtls, tls_send_cb, tls_recv_cb, &gtcp, GEM_HOST) != TLS92_OK || !gtls) {
        if (gtls) tls92_close(gtls);
        net92_tcp_close(&gtcp);
        tab_append(target_tab, "[AI] TLS 1.3 handshake to Gemini failed.");
        if (was_conn) irc_connect();
        return;
    }

    json_escape(prompt, esc, sizeof(esc));
    wsprintf(body, "{\"contents\":[{\"parts\":[{\"text\":\"%s\"}]}]}", (LPSTR)esc);
    wsprintf(req, "POST " GEM_PATH " HTTP/1.1\r\n"
                  "Host: " GEM_HOST "\r\n"
                  "Content-Type: application/json\r\n"
                  "x-goog-api-key: %s\r\n"
                  "Content-Length: %d\r\n"
                  "Accept-Encoding: identity\r\n"
                  "Connection: close\r\n\r\n",
             (LPSTR)g_api_key, lstrlen(body));
    tls92_send(gtls, (const unsigned char *)req, (unsigned int)lstrlen(req));
    zero_near(req, sizeof(req)); /* wipe key immediately */
    tls92_send(gtls, (const unsigned char *)body, (unsigned int)lstrlen(body));

    total = 0;
    while (total + 1 < (int)sizeof(resp)) {
        r = tls92_recv(gtls, (unsigned char *)(resp + total),
                       (unsigned int)(sizeof(resp) - 1 - total), total == 0 ? 15000 : 3000);
        if (r > 0) total += r;
        else break;
    }
    resp[total] = 0;
    tls92_close(gtls);
    net92_tcp_close(&gtcp);

    extract_gemini_text(resp, total, reply, sizeof(reply));
    tab_append(target_tab, "[Gemini]:");
    tab_append(target_tab, reply);

    if (was_conn) {
        tab_append(target_tab, "[AI] Reconnecting IRC...");
        if (irc_connect() == 0) {
            for (i = 0; i < n_rejoin; i++) {
                wsprintf(req, "JOIN %s", (LPSTR)saved_chans[i]);
                irc_send_raw(req);
            }
        }
    }
}

/* ---------- IRC protocol parser ---------- */

static void handle_irc_line(char *line)
{
    char prefix[80];
    char sender[NICK_LEN];
    char cmd[24];
    char *p;
    char *bang;
    char *sp;
    char *trail;
    char msg[540];
    int tidx;

    p = line;
    prefix[0] = 0;
    sender[0] = 0;
    if (*p == ':') {
        p++;
        sp = strchr(p, ' ');
        if (!sp) return;
        *sp = 0;
        lstrcpyn(prefix, p, sizeof(prefix));
        prefix[sizeof(prefix) - 1] = 0;
        lstrcpyn(sender, prefix, sizeof(sender));
        sender[sizeof(sender) - 1] = 0;
        bang = strchr(sender, '!');
        if (bang) *bang = 0;
        p = sp + 1;
    }
    while (*p == ' ') p++;

    /* Server PING -> immediate PONG */
    if (strncmp(p, "PING ", 5) == 0) {
        wsprintf(msg, "PONG %s", (LPSTR)(p + 5));
        irc_send_raw(msg);
        return;
    }

    sp = strchr(p, ' ');
    if (sp) { *sp = 0; lstrcpyn(cmd, p, sizeof(cmd)); p = sp + 1; }
    else { lstrcpyn(cmd, p, sizeof(cmd)); p = ""; }
    cmd[sizeof(cmd) - 1] = 0;

    trail = strstr(p, " :");
    if (trail) { *trail = 0; trail += 2; }
    else if (*p == ':') { trail = p + 1; p = ""; }
    else { trail = ""; }
    trim_ws(p);

    if (lstrcmpi(cmd, "PRIVMSG") == 0) {
        int is_hl;
        tidx = (p[0] == '#') ? ensure_tab(p) : ensure_tab(sender[0] ? sender : "Status");
        is_hl = (g_nick[0] && str_contains_ci(trail, g_nick));
        wsprintf(msg, "<%s> %s", (LPSTR)sender, (LPSTR)trail);
        tab_append(tidx, msg);
        if (is_hl) {
            if (tidx != g_cur_tab) {
                g_tabs[tidx].highlight = 1;
                update_tab_buttons();
            }
            opl_chime();
            wsprintf(msg, "Highlight from %s in %s!", (LPSTR)sender, (LPSTR)g_tabs[tidx].name);
            set_status(msg);
        }
    } else if (lstrcmpi(cmd, "NOTICE") == 0) {
        wsprintf(msg, "-%s- %s", (LPSTR)(sender[0] ? sender : "srv"), (LPSTR)trail);
        tab_append(g_cur_tab, msg);
    } else if (lstrcmpi(cmd, "JOIN") == 0) {
        const char *chan;
        chan = (p[0] != 0) ? p : trail;
        tidx = ensure_tab(chan);
        tab_add_nick(tidx, sender);
        wsprintf(msg, "* %s joined %s", (LPSTR)sender, (LPSTR)chan);
        tab_append(tidx, msg);
        if (lstrcmpi(sender, g_nick) == 0) switch_tab(tidx);
    } else if (lstrcmpi(cmd, "PART") == 0) {
        tidx = find_tab(p);
        if (tidx >= 0) {
            tab_remove_nick(tidx, sender);
            wsprintf(msg, "* %s left %s", (LPSTR)sender, (LPSTR)p);
            tab_append(tidx, msg);
        }
    } else if (lstrcmpi(cmd, "QUIT") == 0) {
        int i;
        for (i = 1; i < MAX_TABS; i++) {
            if (g_tabs[i].active) tab_remove_nick(i, sender);
        }
    } else if (lstrcmpi(cmd, "NICK") == 0) {
        int i;
        if (lstrcmpi(sender, g_nick) == 0) {
            lstrcpyn(g_nick, trail, sizeof(g_nick));
            g_nick[sizeof(g_nick) - 1] = 0;
            SetWindowText(g_hNick, g_nick);
        }
        for (i = 1; i < MAX_TABS; i++) {
            if (g_tabs[i].active) {
                tab_remove_nick(i, sender);
                tab_add_nick(i, trail);
            }
        }
    } else if (lstrcmpi(cmd, "353") == 0) {
        /* RPL_NAMREPLY: nick = #chan :@op +voice user */
        char *hash;
        hash = strchr(p, '#');
        if (hash) {
            char *endh;
            char *tok;
            endh = strchr(hash, ' ');
            if (endh) *endh = 0;
            tidx = ensure_tab(hash);
            tok = trail;
            while (*tok) {
                char *nsp;
                while (*tok == ' ') tok++;
                if (*tok == 0) break;
                nsp = strchr(tok, ' ');
                if (nsp) *nsp = 0;
                tab_add_nick(tidx, tok);
                if (!nsp) break;
                tok = nsp + 1;
            }
        }
    } else if (lstrcmpi(cmd, "332") == 0) {
        char *hash;
        hash = strchr(p, '#');
        if (hash) {
            char *endh;
            endh = strchr(hash, ' ');
            if (endh) *endh = 0;
            tidx = ensure_tab(hash);
            wsprintf(msg, "* Topic: %s", (LPSTR)trail);
            tab_append(tidx, msg);
        }
    } else {
        if (trail[0]) {
            wsprintf(msg, "[%s] %s", (LPSTR)cmd, (LPSTR)trail);
            tab_append(0, msg);
        }
    }
}

static void irc_poll(void)
{
    int r;
    int i;
    char ch;

    if (!g_tls || !g_connected) return;
    r = tls92_recv(g_tls, (unsigned char *)g_near, sizeof(g_near), 15);
    if (r == TLS92_ERR_CLOSED) {
        irc_disconnect(0);
        tab_append(0, "[SYS] Connection closed by server.");
        set_status("Disconnected");
        return;
    }
    if (r <= 0) return;

    for (i = 0; i < r; i++) {
        ch = g_near[i];
        if (ch == '\n') {
            g_line_buf[g_line_pos] = 0;
            handle_irc_line(g_line_buf);
            g_line_pos = 0;
        } else if (ch != '\r' && g_line_pos + 1 < sizeof(g_line_buf)) {
            g_line_buf[g_line_pos++] = ch;
        }
    }
}

/* ---------- API key dialog for /ask ---------- */

long FAR PASCAL _export KeyDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char tmp[160];
    HWND hE;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Gemini API key for /ask (RAM only):",
            WS_CHILD | WS_VISIBLE, 12, 10, 296, 18, hDlg, NULL, g_hInst, NULL);
        hE = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 32, 296, 22, hDlg, (HMENU)ID_KDLG_EDIT, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hE, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            56, 62, 68, 24, hDlg, (HMENU)ID_KDLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE,
            132, 62, 68, 24, hDlg, (HMENU)ID_KDLG_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            208, 62, 68, 24, hDlg, (HMENU)ID_KDLG_CAN, g_hInst, NULL);
        SetFocus(hE);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_KDLG_OK) {
            GetDlgItemText(hDlg, ID_KDLG_EDIT, tmp, sizeof(tmp));
            trim_ws(tmp);
            lstrcpyn(g_api_key, tmp, sizeof(g_api_key));
            g_api_key[sizeof(g_api_key) - 1] = 0;
            zero_near(tmp, sizeof(tmp));
            SetDlgItemText(hDlg, ID_KDLG_EDIT, "");
            tab_append(g_cur_tab, "[AI] API key updated in RAM.");
            DestroyWindow(hDlg);
        } else if (wParam == ID_KDLG_CLR) {
            zero_near(g_api_key, sizeof(g_api_key));
            SetDlgItemText(hDlg, ID_KDLG_EDIT, "");
            tab_append(g_cur_tab, "[AI] API key cleared from RAM.");
            DestroyWindow(hDlg);
        } else if (wParam == ID_KDLG_CAN) {
            SetDlgItemText(hDlg, ID_KDLG_EDIT, "");
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        SetDlgItemText(hDlg, ID_KDLG_EDIT, "");
        DestroyWindow(hDlg);
        return 0;

    case WM_DESTROY:
        g_hKeyDlg = NULL;
        EnableWindow(g_hWnd, TRUE);
        SetActiveWindow(g_hWnd);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_key_dialog(void)
{
    RECT rc;
    if (g_hKeyDlg) { SetActiveWindow(g_hKeyDlg); return; }
    GetWindowRect(g_hWnd, &rc);
    g_hKeyDlg = CreateWindow("Ircs92KeyDlg", "IRCS92 Gemini Key",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        rc.left + 120, rc.top + 90, 326, 120, g_hWnd, NULL, g_hInst, NULL);
    if (g_hKeyDlg) {
        EnableWindow(g_hWnd, FALSE);
        UpdateWindow(g_hKeyDlg);
    }
}

/* ---------- Input command handler ---------- */

static void handle_input(void)
{
    char text[384];
    char cmdbuf[420];
    int tidx;

    GetWindowText(g_hInput, text, sizeof(text));
    trim_ws(text);
    SetWindowText(g_hInput, "");
    if (text[0] == 0) return;

    if (text[0] == '/') {
        if (strncmp(text, "/join ", 6) == 0) {
            wsprintf(cmdbuf, "JOIN %s", (LPSTR)(text + 6));
            irc_send_raw(cmdbuf);
            tidx = ensure_tab(text + 6);
            switch_tab(tidx);
        } else if (strncmp(text, "/part", 5) == 0) {
            const char *ch;
            ch = (text[5] == ' ' && text[6]) ? (text + 6) : g_tabs[g_cur_tab].name;
            wsprintf(cmdbuf, "PART %s", (LPSTR)ch);
            irc_send_raw(cmdbuf);
        } else if (strncmp(text, "/nick ", 6) == 0) {
            wsprintf(cmdbuf, "NICK %s", (LPSTR)(text + 6));
            irc_send_raw(cmdbuf);
        } else if (strncmp(text, "/msg ", 5) == 0) {
            char *sp;
            sp = strchr(text + 5, ' ');
            if (sp) {
                *sp = 0;
                wsprintf(cmdbuf, "PRIVMSG %s :%s", (LPSTR)(text + 5), (LPSTR)(sp + 1));
                irc_send_raw(cmdbuf);
                tidx = ensure_tab(text + 5);
                wsprintf(cmdbuf, "<%s> %s", (LPSTR)g_nick, (LPSTR)(sp + 1));
                tab_append(tidx, cmdbuf);
            }
        } else if (strncmp(text, "/me ", 4) == 0) {
            wsprintf(cmdbuf, "PRIVMSG %s :\x01" "ACTION %s\x01",
                     (LPSTR)g_tabs[g_cur_tab].name, (LPSTR)(text + 4));
            irc_send_raw(cmdbuf);
            wsprintf(cmdbuf, "* %s %s", (LPSTR)g_nick, (LPSTR)(text + 4));
            tab_append(g_cur_tab, cmdbuf);
        } else if (strncmp(text, "/topic ", 7) == 0) {
            wsprintf(cmdbuf, "TOPIC %s :%s", (LPSTR)g_tabs[g_cur_tab].name, (LPSTR)(text + 7));
            irc_send_raw(cmdbuf);
        } else if (strncmp(text, "/quit", 5) == 0) {
            irc_disconnect(1);
            tab_append(0, "[SYS] Quit.");
            set_status("Disconnected");
        } else if (strncmp(text, "/ask ", 5) == 0) {
            do_ask_gemini(g_cur_tab, text + 5);
        } else if (lstrcmpi(text, "/key") == 0) {
            open_key_dialog();
        } else if (lstrcmpi(text, "/help") == 0) {
            tab_append(g_cur_tab,
                "Commands: /join #ch | /part | /msg nick text | /me action | "
                "/nick name | /topic text | /quit | /ask prompt | /key");
        } else {
            tab_append(g_cur_tab, "Unknown command. Type /help");
        }
    } else if (g_cur_tab > 0 && g_connected) {
        wsprintf(cmdbuf, "PRIVMSG %s :%s", (LPSTR)g_tabs[g_cur_tab].name, (LPSTR)text);
        irc_send_raw(cmdbuf);
        wsprintf(cmdbuf, "<%s> %s", (LPSTR)g_nick, (LPSTR)text);
        tab_append(g_cur_tab, cmdbuf);
    } else {
        tab_append(g_cur_tab, "[SYS] Connect and /join #channel first (or use /ask prompt).");
    }
}

static void layout_controls(HWND hWnd)
{
    RECT rc;
    int cw;
    int ch;
    int nick_w;
    int i;

    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 360) cw = 360;
    if (ch < 260) ch = 260;

    for (i = 0; i < MAX_TABS; i++) {
        HWND hT;
        hT = GetDlgItem(hWnd, ID_TAB0 + i);
        if (hT) MoveWindow(hT, 8 + i * 96, 36, 92, 22, TRUE);
    }
    nick_w = 128;
    if (g_hChat)  MoveWindow(g_hChat, 8, 62, cw - nick_w - 22, ch - 122, TRUE);
    if (g_hNicks) MoveWindow(g_hNicks, cw - nick_w - 8, 62, nick_w, ch - 122, TRUE);
    if (g_hInput) MoveWindow(g_hInput, 8, ch - 54, cw - 82, 24, TRUE);
    if (GetDlgItem(hWnd, ID_BTN_SEND)) {
        MoveWindow(GetDlgItem(hWnd, ID_BTN_SEND), cw - 68, ch - 54, 60, 24, TRUE);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    RECT r;
    HWND hB;
    int i;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
        g_hFontFixed = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        g_hServer = CreateWindow("EDIT", "irc.libera.chat",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            8, 8, 148, 22, hWnd, (HMENU)ID_SERVER, g_hInst, NULL);
        g_hPort = CreateWindow("EDIT", "6697",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            160, 8, 48, 22, hWnd, (HMENU)ID_PORT, g_hInst, NULL);
        g_hNick = CreateWindow("EDIT", "win31user",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            212, 8, 96, 22, hWnd, (HMENU)ID_NICK, g_hInst, NULL);
        hB = CreateWindow("BUTTON", "Connect", WS_CHILD | WS_VISIBLE,
            314, 7, 68, 24, hWnd, (HMENU)ID_BTN_CONN, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Disconnect", WS_CHILD | WS_VISIBLE,
            386, 7, 76, 24, hWnd, (HMENU)ID_BTN_DISC, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Chime: ON", WS_CHILD | WS_VISIBLE,
            466, 7, 76, 24, hWnd, (HMENU)ID_BTN_MUTE, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        for (i = 0; i < MAX_TABS; i++) {
            hB = CreateWindow("BUTTON", "", WS_CHILD,
                8 + i * 96, 36, 92, 22, hWnd, (HMENU)(ID_TAB0 + i), g_hInst, NULL);
            if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }

        g_hChat = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            8, 62, 460, 260, hWnd, (HMENU)ID_CHAT, g_hInst, NULL);
        g_hNicks = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_SORT,
            474, 62, 128, 260, hWnd, (HMENU)ID_NICKS, g_hInst, NULL);
        g_hInput = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            8, 330, 520, 24, hWnd, (HMENU)ID_INPUT, g_hInst, NULL);
        hB = CreateWindow("BUTTON", "Send", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            534, 330, 60, 24, hWnd, (HMENU)ID_BTN_SEND, g_hInst, NULL);

        if (g_hFontUI) {
            SendMessage(g_hServer, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hPort, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hNick, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hNicks, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hInput, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }
        if (g_hFontFixed) SendMessage(g_hChat, WM_SETFONT, (WPARAM)g_hFontFixed, FALSE);

        g_tabs[0].active = 1;
        lstrcpy(g_tabs[0].name, "Status");
        load_env_var("GEMINI_API_KEY", g_api_key, sizeof(g_api_key));
        net92_init();
        opl_init();
        update_tab_buttons();
        tab_append(0, "IRCS92 - Implicit-TLS 1.3 IRC Client (default irc.libera.chat:6697)");
        tab_append(0, "OPL3 highlight chime active (ports 0x388/0x389).");
        tab_append(0, "Type /help for commands including /ask (sequential TLS 1.3 Gemini).");
        tab_append(0, "Note (v1): TLS 1.3 Finished HMAC verified; no X.509 CA pin yet.");
        set_status("Ready | irc.libera.chat:6697 | OPL3 Chime ON | no-CA-verify v1");
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_POLL) irc_poll();
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_CONN) {
            irc_connect();
        } else if (wParam == ID_BTN_DISC) {
            irc_disconnect(1);
            set_status("Disconnected");
        } else if (wParam == ID_BTN_MUTE) {
            g_muted = !g_muted;
            SetDlgItemText(hWnd, ID_BTN_MUTE, g_muted ? "Chime: OFF" : "Chime: ON");
            if (!g_muted) opl_chime();
        } else if (wParam == ID_BTN_SEND) {
            handle_input();
        } else if (wParam >= ID_TAB0 && wParam < ID_TAB0 + MAX_TABS) {
            switch_tab((int)(wParam - ID_TAB0));
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        r.left = 8; r.right = rc.right - 8;
        r.top = rc.bottom - 22; r.bottom = rc.bottom - 4;
        SetBkMode(hdc, TRANSPARENT);
        if (g_hFontUI) SelectObject(hdc, g_hFontUI);
        Rectangle(hdc, r.left, r.top, r.right, r.bottom);
        r.left += 4;
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawText(hdc, g_status, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        irc_disconnect(1);
        zero_near(g_api_key, sizeof(g_api_key));
        if (g_hFontUI) DeleteObject(g_hFontUI);
        for (i = 0; i < MAX_TABS; i++) {
            if (g_tabs[i].hLog) GlobalFree(g_tabs[i].hLog);
        }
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
    int i;

    (void)hPrev;
    (void)lpCmd;
    g_hInst = hInst;
    for (i = 0; i < MAX_TABS; i++) {
        g_tabs[i].hLog = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, TAB_LOG_CAP);
        if (!g_tabs[i].hLog) return 1;
    }

    zero_near(&wc, sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(LTGRAY_BRUSH);
    wc.lpszClassName = "Ircs92WndClass";
    if (!RegisterClass(&wc)) return 1;

    wc.lpfnWndProc = KeyDlgProc;
    wc.lpszClassName = "Ircs92KeyDlg";
    RegisterClass(&wc);

    hWnd = CreateWindow("Ircs92WndClass", "IRCS92 - Implicit-TLS 1.3 IRC Client",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 624, 424,
        NULL, NULL, hInst, NULL);
    if (!hWnd) return 1;

    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && msg.hwnd == g_hInput) {
            handle_input();
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
