#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * DESK92.EXE - Live 2026 Desktop Dashboard for Windows 3.1 (800x600x256)
 *
 * Fetches live weather + 24-hour forecast sparkline from api.open-meteo.com
 * and live Top Stories from hacker-news.firebaseio.com over NE2000 + TLS 1.3.
 * Renders custom pixel-art weather icons and integer-scaled sparklines.
 * Exports live headlines to C:\TMP\SSNEWS.TXT for SSNEWS.SCR.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#define ID_REFRESH     301
#define ID_CITY_SF     302
#define ID_CITY_NY     303
#define ID_CITY_LON    304
#define ID_CITY_TYO    305
#define ID_SAVE_SS     306

#define RAW_CAP        32768UL
#define BODY_CAP       24576UL
#define REQ_CAP        1024UL
#define MAX_STORIES    6
#define MAX_HOURS      24

#define LOG_PATH       "C:\\LOGS\\DESK92.LOG"
#define SSNEWS_PATH    "C:\\TMP\\SSNEWS.TXT"

typedef struct {
    const char *label;
    const char *name;
    const char *lat;
    const char *lon;
} CITY_DEF;

typedef struct {
    unsigned long id;
    int score;
    char title[112];
    char by[32];
} HN_STORY;

static const CITY_DEF g_cities[4] = {
    { "SF",  "San Francisco", "37.77",  "-122.42" },
    { "NYC", "New York",      "40.71",  "-74.01"  },
    { "LON", "London",        "51.51",  "-0.13"   },
    { "TYO", "Tokyo",         "35.68",  "139.69"  }
};

/* 8x8 pixel-art weather icons (0=bg, 1=sun/gold, 2=cloud/light, 3=dark/shadow, 4=rain/cyan, 5=bolt/white) */
static const unsigned char g_ico_sun[8][8] = {
    {0,0,0,1,0,0,0,0},
    {0,1,0,1,0,1,0,0},
    {0,0,1,1,1,0,0,0},
    {1,1,1,1,1,1,1,0},
    {0,0,1,1,1,0,0,0},
    {0,1,0,1,0,1,0,0},
    {0,0,0,1,0,0,0,0},
    {0,0,0,0,0,0,0,0}
};
static const unsigned char g_ico_cloud[8][8] = {
    {0,0,1,1,0,0,0,0},
    {0,1,1,2,2,0,0,0},
    {0,0,2,2,2,2,0,0},
    {0,2,2,2,2,2,2,0},
    {2,2,2,2,2,2,2,2},
    {3,3,3,3,3,3,3,3},
    {0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0}
};
static const unsigned char g_ico_rain[8][8] = {
    {0,0,2,2,2,0,0,0},
    {0,2,2,2,2,2,0,0},
    {2,2,2,2,2,2,2,0},
    {3,3,3,3,3,3,3,0},
    {0,4,0,4,0,4,0,0},
    {4,0,4,0,4,0,0,0},
    {0,4,0,4,0,4,0,0},
    {0,0,0,0,0,0,0,0}
};
static const unsigned char g_ico_storm[8][8] = {
    {0,0,3,3,3,0,0,0},
    {0,3,3,3,3,3,0,0},
    {3,3,3,3,3,3,3,0},
    {0,0,0,1,1,0,0,0},
    {0,0,1,1,0,0,0,0},
    {0,0,0,1,1,0,0,0},
    {0,4,0,1,0,4,0,0},
    {0,0,0,0,0,0,0,0}
};

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HFONT     g_hFontUI;
static HFONT     g_hFontFix;
static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hReq;

static char      g_near[512];
static char      g_status[144];
static int       g_city_idx = 0;
static int       g_busy = 0;
static int       g_net_ready = 0;
static int       g_auto_mode = 0;

/* Weather state (tenths of degree F/mph to avoid floating point) */
static int       g_have_wx = 0;
static int       g_temp_f10 = 0;
static int       g_humid = 0;
static int       g_wind_10 = 0;
static int       g_wmo_code = 0;
static int       g_hourly[MAX_HOURS];
static int       g_hourly_cnt = 0;

/* HN stories state */
static HN_STORY  g_stories[MAX_STORIES];
static int       g_story_cnt = 0;

static char to_lower_ch(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int far_ieq_n(const char FAR *a, const char *b, unsigned int n)
{
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (to_lower_ch(a[i]) != to_lower_ch(b[i])) return 0;
        if (a[i] == 0) return 1;
    }
    return 1;
}

static void far_append(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s)
{
    unsigned int i;
    i = 0;
    while (s[i] && *pos + 1 < cap) {
        dst[*pos] = s[i];
        (*pos)++;
        i++;
    }
    if (*pos < cap) dst[*pos] = 0;
}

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
    pump_ui();
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static unsigned long find_hdr_end(const char FAR *raw, unsigned long len, unsigned long *skip)
{
    unsigned long i;
    for (i = 0; i + 3 < len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            *skip = 4;
            return i;
        }
    }
    for (i = 0; i + 1 < len; i++) {
        if (raw[i] == '\n' && raw[i + 1] == '\n') {
            *skip = 2;
            return i;
        }
    }
    *skip = 0;
    return len;
}

static int parse_status(const char FAR *raw, unsigned long hdr_end)
{
    unsigned long i;
    int code;
    i = 0;
    while (i < hdr_end && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') i++;
    while (i < hdr_end && raw[i] == ' ') i++;
    code = 0;
    while (i < hdr_end && raw[i] >= '0' && raw[i] <= '9') {
        code = code * 10 + (raw[i] - '0');
        i++;
    }
    return code;
}

static int is_chunked(const char FAR *raw, unsigned long hdr_end)
{
    unsigned long ls;
    unsigned long i;
    unsigned long v;
    ls = 0;
    while (ls < hdr_end) {
        if (ls + 18 <= hdr_end && far_ieq_n(raw + ls, "transfer-encoding:", 18)) {
            v = ls + 18;
            while (v < hdr_end && raw[v] != '\r' && raw[v] != '\n') {
                if (v + 7 <= hdr_end && far_ieq_n(raw + v, "chunked", 7)) return 1;
                v++;
            }
        }
        i = ls;
        while (i < hdr_end && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static unsigned long decode_chunked(const char FAR *src, unsigned long slen,
                                    char FAR *dst, unsigned long dcap)
{
    unsigned long p;
    unsigned long out;
    unsigned long csz;
    unsigned long i;
    int d;
    p = 0;
    out = 0;
    while (p < slen) {
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) p++;
        if (p >= slen) break;
        d = hex_val(src[p]);
        if (d < 0) break;
        csz = 0;
        while (p < slen) {
            d = hex_val(src[p]);
            if (d < 0) break;
            csz = (csz << 4) | (unsigned long)d;
            p++;
        }
        while (p < slen && src[p] != '\n') p++;
        if (p < slen) p++;
        if (csz == 0) break;
        for (i = 0; i < csz && p < slen; i++, p++) {
            if (out + 1 < dcap) dst[out++] = src[p];
        }
        if (p < slen && src[p] == '\r') p++;
        if (p < slen && src[p] == '\n') p++;
    }
    dst[out] = 0;
    return out;
}

static int https_get(const char *host, const char *path,
                     char FAR *body, unsigned long body_cap, unsigned long *out_len)
{
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *raw;
    char FAR *req;
    unsigned long rlen;
    unsigned long raw_len;
    unsigned long hdr_end;
    unsigned long skip;
    unsigned long i;
    unsigned long blen;
    unsigned long start;
    unsigned int chunk;
    unsigned int sent;
    int status;
    int r;

    *out_len = 0;
    body[0] = 0;

    if (!g_net_ready) {
        if (net92_init() != NET92_OK) return -1;
        g_net_ready = 1;
    }
    if (net92_dns(host, ip) != NET92_OK) return -2;
    if (net92_tcp_connect(&tcp, ip, 443, 8000) != NET92_OK) return -3;

    tls = NULL;
    r = tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        return -4;
    }

    req = (char FAR *)GlobalLock(g_hReq);
    raw = (char FAR *)GlobalLock(g_hRaw);
    if (!req || !raw) {
        if (req) GlobalUnlock(g_hReq);
        if (raw) GlobalUnlock(g_hRaw);
        tls92_close(tls);
        net92_tcp_close(&tcp);
        return -5;
    }

    rlen = 0;
    req[0] = 0;
    far_append(req, &rlen, REQ_CAP, "GET ");
    far_append(req, &rlen, REQ_CAP, path);
    far_append(req, &rlen, REQ_CAP, " HTTP/1.1\r\nHost: ");
    far_append(req, &rlen, REQ_CAP, host);
    far_append(req, &rlen, REQ_CAP, "\r\nUser-Agent: DESK92-Win31/1.0\r\nAccept-Encoding: identity\r\nAccept: application/json\r\nConnection: close\r\n\r\n");

    sent = 0;
    while (sent < (unsigned int)rlen) {
        chunk = (unsigned int)rlen - sent;
        if (chunk > sizeof(g_near)) chunk = sizeof(g_near);
        for (i = 0; i < (unsigned long)chunk; i++) g_near[i] = req[sent + i];
        r = tls92_send(tls, (const unsigned char *)g_near, chunk);
        if (r < 0) break;
        sent += (unsigned int)r;
    }

    raw_len = 0;
    start = GetTickCount();
    while (raw_len + 1 < RAW_CAP && (unsigned long)(GetTickCount() - start) < 12000UL) {
        r = tls92_recv(tls, (unsigned char *)g_near, sizeof(g_near), 3000);
        if (r > 0) {
            for (i = 0; i < (unsigned long)r && raw_len + 1 < RAW_CAP; i++) raw[raw_len++] = g_near[i];
            raw[raw_len] = 0;
            start = GetTickCount();
        } else {
            break;
        }
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);

    hdr_end = find_hdr_end(raw, raw_len, &skip);
    status = parse_status(raw, hdr_end);
    if (skip == 0) {
        GlobalUnlock(g_hReq);
        GlobalUnlock(g_hRaw);
        return -6;
    }

    if (is_chunked(raw, hdr_end)) {
        blen = decode_chunked(raw + hdr_end + skip, raw_len - (hdr_end + skip), body, body_cap);
    } else {
        blen = 0;
        for (i = hdr_end + skip; i < raw_len && blen + 1 < body_cap; i++) body[blen++] = raw[i];
        body[blen] = 0;
    }
    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    *out_len = blen;
    return status == 200 ? 0 : -7;
}

/* Parse decimal integer * 10 (e.g. "-3.4" -> -34, "68.2" -> 682) */
static int parse_fixed10(const char FAR *s, unsigned long len, unsigned long *pos)
{
    int neg;
    int val;
    int frac;
    neg = 0;
    val = 0;
    frac = 0;
    if (*pos < len && s[*pos] == '-') { neg = 1; (*pos)++; }
    while (*pos < len && s[*pos] >= '0' && s[*pos] <= '9') {
        val = val * 10 + (s[*pos] - '0');
        (*pos)++;
    }
    if (*pos < len && s[*pos] == '.') {
        (*pos)++;
        if (*pos < len && s[*pos] >= '0' && s[*pos] <= '9') {
            frac = s[*pos] - '0';
            (*pos)++;
        }
        while (*pos < len && s[*pos] >= '0' && s[*pos] <= '9') (*pos)++;
    }
    val = val * 10 + frac;
    return neg ? -val : val;
}

static int find_key_pos(const char FAR *j, unsigned long len, const char *key, unsigned long start, unsigned long *val_pos)
{
    unsigned long p;
    unsigned int klen;
    klen = (unsigned int)lstrlen(key);
    for (p = start; p + klen + 2 < len; p++) {
        if (j[p] == '"' && far_ieq_n(j + p + 1, key, klen) && j[p + 1 + klen] == '"') {
            p += 2 + klen;
            while (p < len && (j[p] == ' ' || j[p] == '\t' || j[p] == ':')) p++;
            *val_pos = p;
            return 1;
        }
    }
    return 0;
}

static int extract_str_near(const char FAR *j, unsigned long len, const char *key, char *out, int omax)
{
    unsigned long vp;
    int o;
    if (!find_key_pos(j, len, key, 0, &vp)) { out[0] = 0; return 0; }
    if (vp >= len || j[vp] != '"') { out[0] = 0; return 0; }
    vp++;
    o = 0;
    while (vp < len && j[vp] != '"' && o < omax - 1) {
        if (j[vp] == '\\' && vp + 1 < len) {
            vp++;
            if (j[vp] == 'u' && vp + 5 <= len) {
                out[o++] = '?';
                vp += 5;
            } else {
                out[o++] = j[vp++];
            }
        } else {
            unsigned char b;
            b = (unsigned char)j[vp++];
            out[o++] = (b >= 0x20 && b <= 0x7E) ? (char)b : ' ';
        }
    }
    out[o] = 0;
    return 1;
}

static const char *wmo_label(int code)
{
    if (code == 0) return "Clear Sky";
    if (code <= 3) return "Partly Cloudy";
    if (code == 45 || code == 48) return "Foggy";
    if (code >= 51 && code <= 67) return "Rain / Drizzle";
    if (code >= 71 && code <= 77) return "Snow";
    if (code >= 80 && code <= 82) return "Showers";
    if (code >= 95) return "Thunderstorm";
    return "Variable";
}

static void fetch_weather(void)
{
    char path[220];
    char FAR *body;
    unsigned long blen;
    unsigned long cur_pos;
    unsigned long hr_pos;
    unsigned long vp;
    int v;

    wsprintf(path,
        "/v1/forecast?latitude=%s&longitude=%s"
        "&current=temperature_2m,relative_humidity_2m,wind_speed_10m,weather_code"
        "&hourly=temperature_2m&forecast_days=1&temperature_unit=fahrenheit",
        (LPSTR)(g_cities[g_city_idx].lat), (LPSTR)(g_cities[g_city_idx].lon));

    wsprintf(g_near, "TLS 1.3 GET open-meteo (%s) ...", (LPSTR)(g_cities[g_city_idx].name));
    set_status(g_near);

    body = (char FAR *)GlobalLock(g_hBody);
    if (!body) return;
    if (https_get("api.open-meteo.com", path, body, BODY_CAP, &blen) != 0) {
        GlobalUnlock(g_hBody);
        set_status("Weather fetch failed.");
        log_line("DESK92_WX_FAIL");
        return;
    }

    if (find_key_pos(body, blen, "current", 0, &cur_pos)) {
        if (find_key_pos(body, blen, "temperature_2m", cur_pos, &vp)) {
            g_temp_f10 = parse_fixed10(body, blen, &vp);
        }
        if (find_key_pos(body, blen, "relative_humidity_2m", cur_pos, &vp)) {
            g_humid = parse_fixed10(body, blen, &vp) / 10;
        }
        if (find_key_pos(body, blen, "wind_speed_10m", cur_pos, &vp)) {
            g_wind_10 = parse_fixed10(body, blen, &vp);
        }
        if (find_key_pos(body, blen, "weather_code", cur_pos, &vp)) {
            g_wmo_code = parse_fixed10(body, blen, &vp) / 10;
        }
        g_have_wx = 1;
    }

    g_hourly_cnt = 0;
    if (find_key_pos(body, blen, "hourly", 0, &hr_pos) &&
        find_key_pos(body, blen, "temperature_2m", hr_pos, &vp)) {
        while (vp < blen && body[vp] != '[') vp++;
        if (vp < blen) vp++;
        while (vp < blen && g_hourly_cnt < MAX_HOURS) {
            while (vp < blen && (body[vp] == ' ' || body[vp] == ',' || body[vp] == '\r' || body[vp] == '\n')) vp++;
            if (vp >= blen || body[vp] == ']') break;
            if ((body[vp] >= '0' && body[vp] <= '9') || body[vp] == '-') {
                v = parse_fixed10(body, blen, &vp);
                g_hourly[g_hourly_cnt++] = v;
            } else {
                vp++;
            }
        }
    }

    GlobalUnlock(g_hBody);
    wsprintf(g_near, "DESK92_WX_OK CITY=%s TEMP10=%d HUMID=%d HOURS=%d",
             (LPSTR)(g_cities[g_city_idx].label), g_temp_f10, g_humid, g_hourly_cnt);
    log_line(g_near);
}

static void save_ssnews_headlines(void)
{
    HFILE hf;
    int i;
    hf = _lcreat(SSNEWS_PATH, 0);
    if (hf == HFILE_ERROR) return;
    if (g_have_wx) {
        wsprintf(g_near, "[WX %s %d.%dF %s] ",
                 (LPSTR)(g_cities[g_city_idx].label),
                 g_temp_f10 / 10, (g_temp_f10 < 0 ? -g_temp_f10 : g_temp_f10) % 10,
                 (LPSTR)(wmo_label(g_wmo_code)));
        _lwrite(hf, g_near, (UINT)lstrlen(g_near));
        _lwrite(hf, "\r\n", 2);
    }
    for (i = 0; i < g_story_cnt; i++) {
        wsprintf(g_near, "HN #%d (%d pts): %s\r\n", i + 1, g_stories[i].score, (LPSTR)(g_stories[i].title));
        _lwrite(hf, g_near, (UINT)lstrlen(g_near));
    }
    _lclose(hf);
    set_status("Saved live headlines to C:\\TMP\\SSNEWS.TXT for SSNEWS.SCR.");
}

static void fetch_hn(void)
{
    char FAR *body;
    unsigned long blen;
    unsigned long p;
    unsigned long ids[MAX_STORIES];
    unsigned long val;
    char path[64];
    unsigned long vp;
    int cnt;
    int i;

    set_status("TLS 1.3 GET hacker-news.firebaseio.com/v0/topstories.json ...");
    body = (char FAR *)GlobalLock(g_hBody);
    if (!body) return;

    if (https_get("hacker-news.firebaseio.com", "/v0/topstories.json", body, BODY_CAP, &blen) != 0) {
        GlobalUnlock(g_hBody);
        set_status("HN topstories fetch failed.");
        log_line("DESK92_HN_FAIL");
        return;
    }

    cnt = 0;
    p = 0;
    while (p < blen && cnt < MAX_STORIES) {
        while (p < blen && (body[p] < '0' || body[p] > '9')) p++;
        if (p >= blen) break;
        val = 0;
        while (p < blen && body[p] >= '0' && body[p] <= '9') {
            val = val * 10UL + (unsigned long)(body[p] - '0');
            p++;
        }
        if (val > 0) ids[cnt++] = val;
    }

    g_story_cnt = 0;
    for (i = 0; i < cnt; i++) {
        wsprintf(path, "/v0/item/%lu.json", ids[i]);
        wsprintf(g_near, "TLS 1.3 GET HN story %d/%d ...", i + 1, cnt);
        set_status(g_near);
        if (https_get("hacker-news.firebaseio.com", path, body, BODY_CAP, &blen) == 0) {
            g_stories[g_story_cnt].id = ids[i];
            extract_str_near(body, blen, "title", g_stories[g_story_cnt].title, sizeof(g_stories[g_story_cnt].title));
            extract_str_near(body, blen, "by", g_stories[g_story_cnt].by, sizeof(g_stories[g_story_cnt].by));
            g_stories[g_story_cnt].score = 0;
            if (find_key_pos(body, blen, "score", 0, &vp)) {
                g_stories[g_story_cnt].score = parse_fixed10(body, blen, &vp) / 10;
            }
            if (g_stories[g_story_cnt].title[0]) g_story_cnt++;
            InvalidateRect(g_hWnd, NULL, FALSE);
        }
    }

    GlobalUnlock(g_hBody);
    wsprintf(g_near, "DESK92_HN_OK STORIES=%d", g_story_cnt);
    log_line(g_near);
    if (g_story_cnt > 0) save_ssnews_headlines();
}

static void refresh_all(void)
{
    if (g_busy) return;
    g_busy = 1;
    fetch_weather();
    fetch_hn();
    wsprintf(g_near, "Updated %s + %d HN stories via TLS 1.3.",
             (LPSTR)(g_cities[g_city_idx].name), g_story_cnt);
    set_status(g_near);
    g_busy = 0;
}

static void draw_weather_icon(HDC hdc, int ox, int oy, int scale, int code)
{
    int x;
    int y;
    const unsigned char (*ico)[8];
    COLORREF col;
    HBRUSH hBr;
    RECT rc;

    if (code == 0) ico = g_ico_sun;
    else if (code <= 3 || code == 45 || code == 48) ico = g_ico_cloud;
    else if (code >= 95) ico = g_ico_storm;
    else ico = g_ico_rain;

    for (y = 0; y < 8; y++) {
        for (x = 0; x < 8; x++) {
            unsigned char v;
            v = ico[y][x];
            if (v == 0) continue;
            if (v == 1) col = RGB(255, 210, 48);
            else if (v == 2) col = RGB(224, 232, 244);
            else if (v == 3) col = RGB(120, 134, 158);
            else if (v == 4) col = RGB(64, 190, 255);
            else col = RGB(255, 255, 255);
            rc.left = ox + x * scale;
            rc.top = oy + y * scale;
            rc.right = rc.left + scale;
            rc.bottom = rc.top + scale;
            hBr = CreateSolidBrush(col);
            FillRect(hdc, &rc, hBr);
            DeleteObject(hBr);
        }
    }
}

static void draw_sparkline(HDC hdc, int x0, int y0, int w, int h)
{
    RECT box;
    HBRUSH hBr;
    HPEN hPen;
    HPEN hOldPen;
    int minv;
    int maxv;
    int span;
    int i;
    int px;
    int py;

    box.left = x0; box.top = y0; box.right = x0 + w; box.bottom = y0 + h;
    hBr = CreateSolidBrush(RGB(12, 20, 32));
    FillRect(hdc, &box, hBr);
    DeleteObject(hBr);

    if (g_hourly_cnt < 2) {
        SetTextColor(hdc, RGB(140, 156, 180));
        TextOut(hdc, x0 + 12, y0 + h / 2 - 8, "No forecast series loaded yet", 29);
        return;
    }

    minv = g_hourly[0];
    maxv = g_hourly[0];
    for (i = 1; i < g_hourly_cnt; i++) {
        if (g_hourly[i] < minv) minv = g_hourly[i];
        if (g_hourly[i] > maxv) maxv = g_hourly[i];
    }
    span = maxv - minv;
    if (span < 10) span = 10;

    /* Grid line */
    hPen = CreatePen(PS_SOLID, 1, RGB(34, 52, 76));
    hOldPen = (HPEN)SelectObject(hdc, hPen);
    MoveTo(hdc, x0, y0 + h / 2);
    LineTo(hdc, x0 + w, y0 + h / 2);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    /* Sparkline curve */
    hPen = CreatePen(PS_SOLID, 2, RGB(64, 232, 180));
    hOldPen = (HPEN)SelectObject(hdc, hPen);
    for (i = 0; i < g_hourly_cnt; i++) {
        px = x0 + 8 + (int)(((long)(w - 16) * (long)i) / (long)(g_hourly_cnt - 1));
        py = y0 + h - 10 - (int)(((long)(h - 24) * (long)(g_hourly[i] - minv)) / (long)span);
        if (i == 0) MoveTo(hdc, px, py);
        else LineTo(hdc, px, py);
    }
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    SetTextColor(hdc, RGB(180, 220, 240));
    wsprintf(g_near, "Lo %d.%dF", minv / 10, (minv < 0 ? -minv : minv) % 10);
    TextOut(hdc, x0 + 6, y0 + h - 18, g_near, lstrlen(g_near));
    wsprintf(g_near, "Hi %d.%dF", maxv / 10, (maxv < 0 ? -maxv : maxv) % 10);
    TextOut(hdc, x0 + w - 76, y0 + 4, g_near, lstrlen(g_near));
}

static void paint_dashboard(HDC hdc, const RECT *rc)
{
    HBRUSH hBr;
    RECT panel;
    HFONT hOld;
    int i;
    int ty;
    int abs_f;

    hBr = CreateSolidBrush(RGB(14, 18, 28));
    FillRect(hdc, rc, hBr);
    DeleteObject(hBr);

    /* Top banner */
    panel.left = 0; panel.top = 0; panel.right = rc->right; panel.bottom = 42;
    hBr = CreateSolidBrush(RGB(26, 78, 130));
    FillRect(hdc, &panel, hBr);
    DeleteObject(hBr);

    hOld = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 12, 6, "DESK92  -  Live Weather & Hacker News Dashboard  (800x600x256)", 62);
    TextOut(hdc, 12, 22, "TLS 1.3 Direct: api.open-meteo.com  +  hacker-news.firebaseio.com", 65);

    /* Weather left panel */
    panel.left = 12; panel.top = 86; panel.right = 316; panel.bottom = rc->bottom - 34;
    hBr = CreateSolidBrush(RGB(24, 34, 52));
    FillRect(hdc, &panel, hBr);
    DeleteObject(hBr);

    SetTextColor(hdc, RGB(255, 210, 64));
    TextOut(hdc, 24, 96, g_cities[g_city_idx].name, lstrlen(g_cities[g_city_idx].name));
    SetTextColor(hdc, RGB(200, 215, 235));
    TextOut(hdc, 24, 114, "LIVE WEATHER (OPEN-METEO)", 25);

    if (g_have_wx) {
        draw_weather_icon(hdc, 26, 140, 10, g_wmo_code);
        abs_f = g_temp_f10 < 0 ? -g_temp_f10 : g_temp_f10;
        SetTextColor(hdc, RGB(255, 255, 255));
        wsprintf(g_near, "Temp: %d.%d F", g_temp_f10 / 10, abs_f % 10);
        TextOut(hdc, 122, 142, g_near, lstrlen(g_near));
        TextOut(hdc, 122, 162, wmo_label(g_wmo_code), lstrlen(wmo_label(g_wmo_code)));
        wsprintf(g_near, "Humidity: %d%%", g_humid);
        TextOut(hdc, 122, 182, g_near, lstrlen(g_near));
        wsprintf(g_near, "Wind: %d.%d mph", g_wind_10 / 10, (g_wind_10 < 0 ? -g_wind_10 : g_wind_10) % 10);
        TextOut(hdc, 122, 202, g_near, lstrlen(g_near));
    } else {
        draw_weather_icon(hdc, 26, 140, 10, 1);
        SetTextColor(hdc, RGB(180, 195, 215));
        TextOut(hdc, 122, 164, "Click Refresh", 13);
        TextOut(hdc, 122, 182, "to load live", 12);
        TextOut(hdc, 122, 200, "weather!", 8);
    }

    SetTextColor(hdc, RGB(120, 232, 190));
    TextOut(hdc, 24, 246, "24-Hour Temperature Sparkline:", 30);
    draw_sparkline(hdc, 24, 268, 280, 148);

    /* HN right panel */
    panel.left = 328; panel.top = 86; panel.right = rc->right - 12; panel.bottom = rc->bottom - 34;
    hBr = CreateSolidBrush(RGB(24, 34, 52));
    FillRect(hdc, &panel, hBr);
    DeleteObject(hBr);

    SetTextColor(hdc, RGB(255, 132, 32));
    TextOut(hdc, 342, 96, "HACKER NEWS TOP STORIES (LIVE TLS 1.3)", 38);

    ty = 122;
    if (g_story_cnt == 0) {
        SetTextColor(hdc, RGB(180, 196, 218));
        TextOut(hdc, 342, ty, "Click 'Refresh Live' to load top HN stories.", 44);
    } else {
        for (i = 0; i < g_story_cnt && ty + 48 < rc->bottom - 40; i++) {
            RECT card;
            card.left = 338; card.top = ty; card.right = rc->right - 22; card.bottom = ty + 44;
            hBr = CreateSolidBrush(RGB(34, 48, 70));
            FillRect(hdc, &card, hBr);
            DeleteObject(hBr);

            SetTextColor(hdc, RGB(255, 255, 255));
            wsprintf(g_near, "%d. %s", i + 1, (LPSTR)(g_stories[i].title));
            if (lstrlen(g_near) > 54) g_near[54] = 0;
            TextOut(hdc, 346, ty + 6, g_near, lstrlen(g_near));

            SetTextColor(hdc, RGB(150, 210, 255));
            wsprintf(g_near, "%d pts  by %s  (id %lu)", g_stories[i].score, (LPSTR)(g_stories[i].by), g_stories[i].id);
            TextOut(hdc, 356, ty + 24, g_near, lstrlen(g_near));
            ty += 52;
        }
    }

    /* Status bar */
    panel.left = 0; panel.top = rc->bottom - 24; panel.right = rc->right; panel.bottom = rc->bottom;
    hBr = CreateSolidBrush(RGB(30, 42, 62));
    FillRect(hdc, &panel, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(230, 238, 248));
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
        g_hRaw  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, RAW_CAP);
        g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, BODY_CAP);
        g_hReq  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, REQ_CAP);

        CreateWindow("BUTTON", "Refresh Live", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     12, 49, 104, 26, hWnd, (HMENU)ID_REFRESH, g_hInst, NULL);
        CreateWindow("BUTTON", "SF", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     124, 49, 44, 26, hWnd, (HMENU)ID_CITY_SF, g_hInst, NULL);
        CreateWindow("BUTTON", "NYC", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     174, 49, 48, 26, hWnd, (HMENU)ID_CITY_NY, g_hInst, NULL);
        CreateWindow("BUTTON", "LON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     228, 49, 48, 26, hWnd, (HMENU)ID_CITY_LON, g_hInst, NULL);
        CreateWindow("BUTTON", "TYO", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     282, 49, 48, 26, hWnd, (HMENU)ID_CITY_TYO, g_hInst, NULL);
        CreateWindow("BUTTON", "Export -> SSNEWS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     338, 49, 140, 26, hWnd, (HMENU)ID_SAVE_SS, g_hInst, NULL);

        set_status("Ready. Click 'Refresh Live' to load weather + HN over TLS 1.3.");
        if (g_auto_mode) SetTimer(hWnd, 1, 250, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == 1) {
            KillTimer(hWnd, 1);
            refresh_all();
            if (g_auto_mode) PostMessage(hWnd, WM_CLOSE, 0, 0L);
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_REFRESH:  refresh_all(); break;
        case ID_CITY_SF:  g_city_idx = 0; fetch_weather(); InvalidateRect(hWnd, NULL, FALSE); break;
        case ID_CITY_NY:  g_city_idx = 1; fetch_weather(); InvalidateRect(hWnd, NULL, FALSE); break;
        case ID_CITY_LON: g_city_idx = 2; fetch_weather(); InvalidateRect(hWnd, NULL, FALSE); break;
        case ID_CITY_TYO: g_city_idx = 3; fetch_weather(); InvalidateRect(hWnd, NULL, FALSE); break;
        case ID_SAVE_SS:  save_ssnews_headlines(); break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_dashboard(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        if (g_hRaw)  GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hReq)  GlobalFree(g_hReq);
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
        wc.lpszClassName = "Desk92Wnd";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("Desk92Wnd", "DESK92 - Live Weather & HN Dashboard",
                        WS_OVERLAPPEDWINDOW,
                        16, 16, 768, 520,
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
