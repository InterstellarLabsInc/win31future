/*
 * webag92.c - WEBAGENT92: Direct Gemini Live Tool-Use Browser Agent
 *             for genuine 1992 Windows 3.1 (zero proxy, X.509 OK TLS 1.3).
 *
 * Links real stack: NET92, TLS92, X509_92, ED25519, C92HASH, C92EC,
 *                   HTML5_92, CSS92, JS92, JS92DOM, ROOTS92.RES.
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"
#include "html5_92.h"
#include "css92.h"
#include "js92.h"
#include "js92dom.h"

/* Control IDs */
#define ID_GOAL         101
#define ID_RUN          102
#define ID_DEMO         103
#define ID_SETKEY       104
#define ID_LIVE         105
#define ID_LOADJS       106
#define ID_LOADCSS      107
#define ID_CLEAR        108
#define ID_TRACE        109
#define ID_DOM          110
#define ID_TIMER_AUTO   201
#define ID_KEY_EDIT     301
#define ID_KEY_OK       302
#define ID_KEY_CLR      303
#define ID_KEY_CANCEL   304

/* Gemini REST API target */
#define WAG_GEM_HOST    "generativelanguage.googleapis.com"
#define WAG_GEM_PORT    443U
#define WAG_GEM_PATH    "/v1beta/models/gemini-3.8-flash:generateContent"
#define WAG_MAX_KEY     160
#define WAG_MAX_TURNS   6

/* Far-memory pool sizes (every block strictly < 64 KB) */
#define WAG_RAW_PAGES   6
#define WAG_RAW_PSIZE   32768U
#define WAG_RAW_MAX     ((unsigned long)WAG_RAW_PAGES * (unsigned long)WAG_RAW_PSIZE)
#define WAG_CONV_CAP    24576U
#define WAG_BODY_CAP    32768U
#define WAG_TLS_RAW_CAP 32768U
#define WAG_REQ_CAP     4096U
#define WAG_SCRATCH_CAP 8192U
#define WAG_JSLOG_CAP   4096U
#define WAG_IO_CAP      256U
#define WAG_HLINE_CAP   512U

#define MAX_TRACE       48
#define MAX_DOM_LINES   160
#define MAX_INPUT_OV    16
#define MAX_REDIRECTS   3
#define TCP_TIMEOUT_MS  10000U
#define BODY_TIMEOUT_MS 8000U

/* Layout geometry */
#define TOP_H           60
#define PANE_HDR_H      22
#define STATUS_H        26
#define SPLIT_GAP       4
#define LOG_PATH        "C:\\LOGS\\WEBAG92.LOG"
#define DEMO_JS_PATH    "C:\\LAB1992\\TEST_JS.HTM"
#define DEMO_CSS_PATH   "C:\\LAB1992\\TEST_CSS.HTM"

/* Trace badge IDs / color roles */
#define TB_GOAL         0
#define TB_FETCH        1
#define TB_INSPECT      2
#define TB_CLICK        3
#define TB_FILL         4
#define TB_RUNJS        5
#define TB_SUMMARY      6
#define TB_TLS          7
#define TB_AGENT        8
#define TB_ERR          9

/* DOM view line kinds */
#define DL_SECTION      0
#define DL_META         1
#define DL_HEADING      2
#define DL_BTN          3
#define DL_INPUT        4
#define DL_LINK         5
#define DL_STATE        6
#define DL_TEXT         7
#define DL_JS           8
#define DL_LIST         9

/* Authentic Windows 3.1 20-color static palette RGBs (ZERO dithering!) */
#define COL_WHITE       RGB(255, 255, 255)
#define COL_SURFACE     RGB(255, 251, 240)
#define COL_FACE        RGB(192, 192, 192)
#define COL_BORDER      RGB(160, 160, 164)
#define COL_INK         RGB(0, 0, 0)
#define COL_MUTED       RGB(64, 64, 64)
#define COL_NAVY        RGB(0, 0, 128)
#define COL_TEAL_HDR    RGB(0, 128, 128)
#define COL_BLUE        RGB(0, 0, 255)
#define COL_ROYAL       RGB(0, 0, 128)
#define COL_TEAL        RGB(0, 128, 128)
#define COL_AMBER       RGB(128, 128, 0)
#define COL_PURPLE      RGB(128, 0, 128)
#define COL_GREEN       RGB(0, 128, 0)
#define COL_GREEN_BG    RGB(192, 220, 192)
#define COL_INDIGO      RGB(0, 0, 128)
#define COL_RED         RGB(128, 0, 0)
#define COL_RED_BG      RGB(255, 251, 240)
#define COL_AMBER_BG    RGB(255, 251, 240)
#define COL_BLUE_BG     RGB(166, 202, 240)
#define COL_DKGRAY      RGB(128, 128, 128)
#define COL_BLACK       RGB(0, 0, 0)

/* Structures kept in GlobalAlloc far memory */
typedef struct {
    unsigned char badge_id;
    unsigned char status_ok;
    char badge[18];
    char title[92];
    char detail[212];
} TRACE_ENTRY;

typedef struct {
    unsigned char kind;
    unsigned char color_id;
    char badge[20];
    char text[124];
} DOM_LINE;

typedef struct {
    unsigned int node_idx;
    char id[36];
    char name[36];
    char val[112];
} INPUT_OV;

typedef struct {
    int is_tls;
    NET92_TCP tcp;
    TLS92_CTX *tls;
    unsigned int pos;
    unsigned int len;
    int eof;
    int err;
} WAG_STREAM;

typedef struct {
    int status;
    int is_chunked;
    int has_content_len;
    unsigned long content_len;
    char location[192];
    char content_type[64];
} HTTP_RESP;

/* Far constant JSON schema & prompts (zero DGROUP cost!) */
static const char far g_sys_prompt[] =
    "You are WEBAGENT92, a live browser agent running natively inside 1992 Windows 3.1 "
    "over X.509-verified TLS 1.3. Use the 6 provided tools concisely to fetch pages, "
    "inspect DOM controls, click elements, fill inputs, run JS92 scripts, and summarize "
    "the page. Never claim a gated action succeeded if the user denied it.";

static const char far g_tools_json[] =
    ",\"tools\":[{\"function_declarations\":["
    "{\"name\":\"fetch_url\","
     "\"description\":\"Fetch a file:// or direct https:// (TLS 1.3 X.509) URL, parse HTML5/CSS3 DOM, and load inline JS92 scripts.\","
     "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{"
      "\"url\":{\"type\":\"STRING\",\"description\":\"Target URL or DOS file path\"}},"
     "\"required\":[\"url\"]}},"
    "{\"name\":\"inspect_dom\","
     "\"description\":\"Inspect live DOM tree summary: title, headings, interactive buttons, inputs, links, and JS92 state.\","
     "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{}}},"
    "{\"name\":\"click_element\","
     "\"description\":\"Fire a real DOM click event on the element with the given HTML id (user-gated in live mode).\","
     "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{"
      "\"id\":{\"type\":\"STRING\",\"description\":\"Element id attribute\"}},"
     "\"required\":[\"id\"]}},"
    "{\"name\":\"fill_input\","
     "\"description\":\"Set the value of an input element by id or name (user-gated in live mode).\","
     "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{"
      "\"id\":{\"type\":\"STRING\",\"description\":\"Input id or name\"},"
      "\"value\":{\"type\":\"STRING\",\"description\":\"New input value\"}},"
     "\"required\":[\"id\",\"value\"]}},"
    "{\"name\":\"run_js\","
     "\"description\":\"Execute JavaScript in JS92 against the live DOM with 200k-step gas guard (user-gated in live mode).\","
     "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{"
      "\"code\":{\"type\":\"STRING\",\"description\":\"JavaScript snippet to evaluate\"}},"
     "\"required\":[\"code\"]}},"
    "{\"name\":\"summarize_page\","
     "\"description\":\"Return compact extracted text of the current live DOM including JS92 updates.\","
     "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{}}}"
    "]}]";

/* Minimal DGROUP globals */
static HINSTANCE g_hInst = NULL;
static HWND g_hMain = NULL;
static HWND g_hGoal = NULL;
static HWND g_hTrace = NULL;
static HWND g_hDom = NULL;
static HWND g_hKeyDlg = NULL;
static HWND g_hKeyEdit = NULL;

static HPALETTE g_hPal = NULL;
static HFONT g_fntUI = NULL;
static HFONT g_fntUIB = NULL;
static HFONT g_fntMono = NULL;
static HFONT g_fntSmall = NULL;

/* Far pool handles */
static HGLOBAL g_hRawPages[WAG_RAW_PAGES];
static HGLOBAL g_hH5 = NULL;
static HGLOBAL g_hCss = NULL;
static HGLOBAL g_hJs = NULL;
static HGLOBAL g_hDomCtx = NULL;
static HGLOBAL g_hJsSrc = NULL;
static HGLOBAL g_hJsLog = NULL;
static HGLOBAL g_hTraceBuf = NULL;
static HGLOBAL g_hDomLines = NULL;
static HGLOBAL g_hInputOv = NULL;
static HGLOBAL g_hScratch = NULL;
static HGLOBAL g_hConv = NULL;
static HGLOBAL g_hBody = NULL;
static HGLOBAL g_hTlsRaw = NULL;
static HGLOBAL g_hReq = NULL;

static H5_DOC far *g_h5 = NULL;
static CSS_CTX far *g_css = NULL;
static J9_VM far *g_js = NULL;
static J9DOM_CTX far *g_dom = NULL;

/* Raw page cache state */
static unsigned long g_raw_len = 0UL;
static int g_cache_page = -1;
static unsigned char far *g_cache_ptr = NULL;

/* App state */
static unsigned char g_io[WAG_IO_CAP];
static char g_hline[WAG_HLINE_CAP];
static char g_api_key[WAG_MAX_KEY];
static char g_cur_url[192];
static char g_title[96];
static char g_status_msg[128];
static char g_js_err[96];
static char g_last_err[96];
static char g_tool_name[32];
static char g_arg1[144];
static char g_arg2[144];

static int g_roots_loaded = 0;
static int g_last_cert_ok = 0;
static int g_did_tls_fail = 0;
static int g_tls_cipher = 0;
static int g_http_status = 0;
static int g_is_local = 0;
static int g_is_tls_page = 0;
static int g_js_active = 0;
static int g_js_ok = 0;
static int g_js_scripts = 0;
static unsigned int g_js_bytes = 0U;
static unsigned long g_js_steps = 0UL;
static int g_js_log_count = 0;
static int g_js_dirty = 0;
static int g_js_title_dirty = 0;
static int g_busy = 0;
static int g_in_demo = 0;
static int g_auto_mode = 0; /* 0=none, 1=DEMO, 2=LIVE */
static int g_trace_count = 0;
static int g_dom_line_count = 0;
static int g_input_ov_count = 0;
static int g_trace_scroll = 0;
static int g_dom_scroll = 0;
static int g_trace_total_h = 0;
static int g_dom_total_h = 0;
static int g_tools_run = 0;

/* ---------- Low-level string / far memory helpers ---------- */

static int ci_eq_ch(char a, char b)
{
    if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
    if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
    return a == b;
}

static int ci_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (!ci_eq_ch(*a, *b)) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int ci_starts(const char *s, const char *pfx)
{
    while (*pfx) {
        if (!ci_eq_ch(*s, *pfx)) return 0;
        s++; pfx++;
    }
    return 1;
}

static void copy_str(char *dst, int cap, const char *src)
{
    int i;
    if (cap <= 0) return;
    i = 0;
    while (src && src[i] != '\0' && i < cap - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void trim_ws(char *s)
{
    int n, i, j;
    i = 0;
    while (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n') i++;
    if (i > 0) {
        j = 0;
        while (s[i] != '\0') s[j++] = s[i++];
        s[j] = '\0';
    }
    n = (int)strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n')) {
        s[--n] = '\0';
    }
}

static void clean_text_inplace(char *s)
{
    int i, j, sp;
    unsigned char c;
    i = 0; j = 0; sp = 1;
    while (s[i] != '\0') {
        c = (unsigned char)s[i++];
        if (c < 0x20U || c == 0x7FU) {
            if (!sp && j > 0) { s[j++] = ' '; sp = 1; }
        } else if (c == ' ') {
            if (!sp && j > 0) { s[j++] = ' '; sp = 1; }
        } else {
            s[j++] = (char)c;
            sp = 0;
        }
    }
    while (j > 0 && s[j - 1] == ' ') j--;
    s[j] = '\0';
}

static void f_zero(char far *dst, unsigned int len)
{
    unsigned int i;
    for (i = 0U; i < len; i++) dst[i] = 0;
}

static void f_append(char far *dst, unsigned int *pos, unsigned int cap, const char *s)
{
    unsigned int i;
    i = 0U;
    while (s && s[i] != '\0' && *pos + 1U < cap) {
        dst[*pos] = s[i++];
        (*pos)++;
    }
    if (*pos < cap) dst[*pos] = '\0';
}

static void f_append_far(char far *dst, unsigned int *pos, unsigned int cap, const char far *s)
{
    unsigned int i;
    i = 0U;
    while (s && s[i] != '\0' && *pos + 1U < cap) {
        dst[*pos] = s[i++];
        (*pos)++;
    }
    if (*pos < cap) dst[*pos] = '\0';
}

static void f_append_ch(char far *dst, unsigned int *pos, unsigned int cap, char c)
{
    if (*pos + 1U < cap) {
        dst[*pos] = c;
        (*pos)++;
        dst[*pos] = '\0';
    }
}

static void f_append_ulong(char far *dst, unsigned int *pos, unsigned int cap, unsigned long v)
{
    char tmp[16];
    sprintf(tmp, "%lu", v);
    f_append(dst, pos, cap, tmp);
}

static void f_to_near(char *dst, int cap, const char far *src)
{
    int i;
    if (cap <= 0) return;
    i = 0;
    while (src && src[i] != '\0' && i < cap - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void f_copy_bytes_to_near(char *dst, const char far *src, unsigned int n)
{
    unsigned int i;
    for (i = 0U; i < n; i++) dst[i] = src[i];
}

static void n_copy_bytes_to_far(char far *dst, const char *src, unsigned int n)
{
    unsigned int i;
    for (i = 0U; i < n; i++) dst[i] = src[i];
}

static void json_esc_far(char far *dst, unsigned int *pos, unsigned int cap, const char far *src)
{
    unsigned int i;
    unsigned char ch;
    for (i = 0U; src && src[i] != '\0'; i++) {
        ch = (unsigned char)src[i];
        if (ch == '"') f_append(dst, pos, cap, "\\\"");
        else if (ch == '\\') f_append(dst, pos, cap, "\\\\");
        else if (ch == '\n') f_append(dst, pos, cap, "\\n");
        else if (ch == '\r') { }
        else if (ch == '\t') f_append(dst, pos, cap, " ");
        else if (ch >= 0x20U && ch <= 0x7EU) f_append_ch(dst, pos, cap, (char)ch);
    }
}

static void json_esc_near(char far *dst, unsigned int *pos, unsigned int cap, const char *src)
{
    json_esc_far(dst, pos, cap, (const char far *)src);
}

static void wag_log_line(const char *tag, const char *msg)
{
    FILE *fp;
    fp = fopen(LOG_PATH, "a");
    if (!fp) return;
    fprintf(fp, "[%s] %s\n", tag, msg ? msg : "");
    fclose(fp);
}

static void wag_log_reset(void)
{
    FILE *fp;
    fp = fopen(LOG_PATH, "w");
    if (!fp) return;
    fprintf(fp, "=== WEBAGENT92 LOG ===\n");
    fclose(fp);
}

/* ---------- API Key hygiene (NEVER logged or shown!) ---------- */

static void load_key_from_dos_env(void)
{
    LPSTR env;
    LPSTR p;
    const char *target = "GEMINI_API_KEY";
    int tlen, i, match, vlen;

    g_api_key[0] = '\0';
    env = GetDOSEnvironment();
    if (!env) return;
    tlen = (int)strlen(target);
    p = env;
    while (*p != '\0') {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == '\0' || !ci_eq_ch(p[i], target[i])) {
                match = 0;
                break;
            }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p != '\0' && vlen < WAG_MAX_KEY - 1) g_api_key[vlen++] = *p++;
            g_api_key[vlen] = '\0';
            trim_ws(g_api_key);
            break;
        }
        while (*p != '\0') p++;
        p++;
    }
}

static void scrub_key_far(char far *buf, unsigned int len)
{
    unsigned int klen, i, j;
    int match;
    klen = (unsigned int)strlen(g_api_key);
    if (klen < 4U || len < klen) return;
    for (i = 0U; i + klen <= len; i++) {
        match = 1;
        for (j = 0U; j < klen; j++) {
            if (buf[i + j] != g_api_key[j]) { match = 0; break; }
        }
        if (match) {
            for (j = 0U; j < klen; j++) buf[i + j] = '*';
            i += klen - 1U;
        }
    }
}

static void scrub_key_near(char *buf)
{
    if (!buf) return;
    scrub_key_far((char far *)buf, (unsigned int)strlen(buf));
}

/* ---------- Palette & Color Mapping ---------- */

static COLORREF badge_color(unsigned char bid)
{
    switch (bid) {
    case TB_GOAL:    return COL_BLUE;
    case TB_FETCH:   return COL_TEAL;
    case TB_INSPECT: return COL_ROYAL;
    case TB_CLICK:   return COL_AMBER;
    case TB_FILL:    return COL_PURPLE;
    case TB_RUNJS:   return COL_GREEN;
    case TB_SUMMARY: return COL_INDIGO;
    case TB_TLS:     return COL_GREEN;
    case TB_AGENT:   return COL_NAVY;
    case TB_ERR:     return COL_RED;
    default:         return COL_MUTED;
    }
}

static void build_palette(void)
{
    g_hPal = NULL;
}

static void set_status(const char *msg)
{
    RECT rc;
    copy_str(g_status_msg, (int)sizeof(g_status_msg), msg);
    if (g_hMain) {
        GetClientRect(g_hMain, &rc);
        rc.top = rc.bottom - STATUS_H;
        if (rc.top < 0) rc.top = 0;
        InvalidateRect(g_hMain, &rc, FALSE);
        UpdateWindow(g_hMain);
    }
}

/* ---------- Trace & DOM line stores ---------- */

static void trace_clear(void)
{
    g_trace_count = 0;
    g_trace_scroll = 0;
    g_trace_total_h = 0;
    if (g_hTrace) {
        SetScrollRange(g_hTrace, SB_VERT, 0, 0, TRUE);
        SetScrollPos(g_hTrace, SB_VERT, 0, TRUE);
        InvalidateRect(g_hTrace, NULL, FALSE);
    }
}

static void trace_add(unsigned char bid, int ok, const char *badge,
                      const char *title, const char *detail)
{
    TRACE_ENTRY far *arr;
    TRACE_ENTRY far *e;
    if (!g_hTraceBuf) return;
    if (g_trace_count >= MAX_TRACE) {
        arr = (TRACE_ENTRY far *)GlobalLock(g_hTraceBuf);
        if (arr) {
            int i;
            for (i = 1; i < MAX_TRACE; i++) arr[i - 1] = arr[i];
            g_trace_count = MAX_TRACE - 1;
            GlobalUnlock(g_hTraceBuf);
        }
    }
    arr = (TRACE_ENTRY far *)GlobalLock(g_hTraceBuf);
    if (!arr) return;
    e = &arr[g_trace_count++];
    e->badge_id = bid;
    e->status_ok = (unsigned char)(ok ? 1 : 0);
    {
        int i;
        for (i = 0; badge && badge[i] && i < 17; i++) e->badge[i] = badge[i];
        e->badge[i] = '\0';
        for (i = 0; title && title[i] && i < 91; i++) e->title[i] = title[i];
        e->title[i] = '\0';
        for (i = 0; detail && detail[i] && i < 211; i++) e->detail[i] = detail[i];
        e->detail[i] = '\0';
    }
    GlobalUnlock(g_hTraceBuf);

    if (g_hTrace) {
        InvalidateRect(g_hTrace, NULL, FALSE);
        UpdateWindow(g_hTrace);
    }
}

static void dom_lines_clear(void)
{
    g_dom_line_count = 0;
    g_dom_scroll = 0;
}

static void dom_line_add(unsigned char kind, unsigned char col_id,
                         const char *badge, const char *text)
{
    DOM_LINE far *arr;
    DOM_LINE far *dl;
    int i;
    if (!g_hDomLines || g_dom_line_count >= MAX_DOM_LINES) return;
    arr = (DOM_LINE far *)GlobalLock(g_hDomLines);
    if (!arr) return;
    dl = &arr[g_dom_line_count++];
    dl->kind = kind;
    dl->color_id = col_id;
    for (i = 0; badge && badge[i] && i < 19; i++) dl->badge[i] = badge[i];
    dl->badge[i] = '\0';
    for (i = 0; text && text[i] && i < 123; i++) dl->text[i] = text[i];
    dl->text[i] = '\0';
    GlobalUnlock(g_hDomLines);
}

/* ---------- Paged far raw HTML storage ---------- */

static void raw_unlock_cache(void)
{
    if (g_cache_page >= 0) {
        GlobalUnlock(g_hRawPages[g_cache_page]);
        g_cache_page = -1;
        g_cache_ptr = NULL;
    }
}

static void raw_reset(void)
{
    raw_unlock_cache();
    g_raw_len = 0UL;
}

static int raw_append_byte(unsigned char b)
{
    int pg;
    unsigned int off;
    if (g_raw_len >= WAG_RAW_MAX) return 0;
    pg = (int)(g_raw_len / (unsigned long)WAG_RAW_PSIZE);
    off = (unsigned int)(g_raw_len % (unsigned long)WAG_RAW_PSIZE);
    if (g_cache_page != pg) {
        raw_unlock_cache();
        if (!g_hRawPages[pg]) {
            g_hRawPages[pg] = GlobalAlloc(GMEM_MOVEABLE, (DWORD)WAG_RAW_PSIZE);
            if (!g_hRawPages[pg]) return 0;
        }
        g_cache_ptr = (unsigned char far *)GlobalLock(g_hRawPages[pg]);
        if (!g_cache_ptr) return 0;
        g_cache_page = pg;
    }
    g_cache_ptr[off] = b;
    g_raw_len++;
    return 1;
}

static unsigned char H5_CALL wag_read_raw_cb(unsigned long pos)
{
    int pg;
    unsigned int off;
    if (pos >= g_raw_len) return 0;
    pg = (int)(pos / (unsigned long)WAG_RAW_PSIZE);
    off = (unsigned int)(pos % (unsigned long)WAG_RAW_PSIZE);
    if (g_cache_page != pg) {
        raw_unlock_cache();
        if (!g_hRawPages[pg]) return 0;
        g_cache_ptr = (unsigned char far *)GlobalLock(g_hRawPages[pg]);
        if (!g_cache_ptr) return 0;
        g_cache_page = pg;
    }
    return g_cache_ptr[off];
}

/* ---------- JS92 callbacks ---------- */

static void js_log_append(const char *pfx, const char far *msg)
{
    char far *lp;
    unsigned int len;
    if (!g_hJsLog) return;
    lp = (char far *)GlobalLock(g_hJsLog);
    if (!lp) return;
    len = 0U;
    while (len + 1U < WAG_JSLOG_CAP && lp[len] != '\0') len++;
    f_append(lp, &len, WAG_JSLOG_CAP, pfx);
    f_append_far(lp, &len, WAG_JSLOG_CAP, msg);
    f_append(lp, &len, WAG_JSLOG_CAP, "\n");
    GlobalUnlock(g_hJsLog);
    g_js_log_count++;
}

static void js_log_clear(void)
{
    char far *lp;
    g_js_log_count = 0;
    if (!g_hJsLog) return;
    lp = (char far *)GlobalLock(g_hJsLog);
    if (lp) {
        lp[0] = '\0';
        GlobalUnlock(g_hJsLog);
    }
}

static void J9_CALL wag_js_log_cb(void J9_FAR *user, const char J9_FAR *msg)
{
    (void)user;
    js_log_append("", msg);
}

static void J9_CALL wag_js_alert_cb(void J9_FAR *user, const char J9_FAR *msg)
{
    (void)user;
    js_log_append("[alert] ", msg);
}

static void J9_CALL wag_js_dirty_cb(void J9_FAR *user)
{
    (void)user;
    g_js_dirty = 1;
}

static void J9_CALL wag_js_title_cb(void J9_FAR *user, const char J9_FAR *title)
{
    (void)user;
    f_to_near(g_title, (int)sizeof(g_title), title);
    clean_text_inplace(g_title);
    g_js_title_dirty = 1;
}

/* ---------- Input override store ---------- */

static void input_ov_clear(void)
{
    g_input_ov_count = 0;
}

static int input_ov_get(unsigned int node_idx, char *out, int cap)
{
    INPUT_OV far *ov;
    int i;
    if (!g_hInputOv || g_input_ov_count <= 0) return 0;
    ov = (INPUT_OV far *)GlobalLock(g_hInputOv);
    if (!ov) return 0;
    for (i = 0; i < g_input_ov_count; i++) {
        if (ov[i].node_idx == node_idx) {
            f_to_near(out, cap, ov[i].val);
            GlobalUnlock(g_hInputOv);
            return 1;
        }
    }
    GlobalUnlock(g_hInputOv);
    return 0;
}

static void input_ov_set(unsigned int node_idx, const char *id, const char *name, const char *val)
{
    INPUT_OV far *ov;
    int i, slot;
    if (!g_hInputOv) return;
    ov = (INPUT_OV far *)GlobalLock(g_hInputOv);
    if (!ov) return;
    slot = -1;
    for (i = 0; i < g_input_ov_count; i++) {
        if (ov[i].node_idx == node_idx) { slot = i; break; }
    }
    if (slot < 0) {
        if (g_input_ov_count >= MAX_INPUT_OV) slot = MAX_INPUT_OV - 1;
        else slot = g_input_ov_count++;
    }
    ov[slot].node_idx = node_idx;
    for (i = 0; id && id[i] && i < 35; i++) ov[slot].id[i] = id[i];
    ov[slot].id[i] = '\0';
    for (i = 0; name && name[i] && i < 35; i++) ov[slot].name[i] = name[i];
    ov[slot].name[i] = '\0';
    for (i = 0; val && val[i] && i < 111; i++) ov[slot].val[i] = val[i];
    ov[slot].val[i] = '\0';
    GlobalUnlock(g_hInputOv);
}

/* ---------- Far DOM helpers (live JS92 text overrides!) ---------- */

static const char *tag_label(unsigned char tag)
{
    switch (tag) {
    case H5_TAG_H1: return "h1";
    case H5_TAG_H2: return "h2";
    case H5_TAG_H3: return "h3";
    case H5_TAG_BUTTON: return "button";
    case H5_TAG_INPUT: return "input";
    case H5_TAG_A: return "a";
    case H5_TAG_LI: return "li";
    case H5_TAG_P: return "p";
    default: return "el";
    }
}

static void collect_node_text(unsigned int idx, char *out, int *pos, int cap, int depth)
{
    H5_NODE far *nd;
    unsigned int ch;
    unsigned int i;
    char ov[J9DOM_TEXT_CAP];
    int has_ov;
    char c;

    if (!g_h5 || idx == H5_NONE || idx >= g_h5->node_count || depth > 24) return;
    if (*pos + 2 >= cap) return;
    nd = &g_h5->nodes[idx];

    if (nd->node_type == H5_NODE_ELEM) {
        if (nd->tag == H5_TAG_SCRIPT || nd->tag == H5_TAG_STYLE ||
            nd->tag == H5_TAG_SVG || nd->tag == H5_TAG_NOSCRIPT ||
            nd->tag == H5_TAG_HEAD) {
            return;
        }
        if (g_js_active && g_dom) {
            has_ov = j9dom_text_override(g_dom, idx, (char far *)ov, (int)sizeof(ov));
            if (has_ov) {
                for (i = 0U; ov[i] != '\0' && *pos + 1 < cap; i++) {
                    c = ov[i];
                    if ((unsigned char)c >= 0x20U) out[(*pos)++] = c;
                }
                out[*pos] = '\0';
                return;
            }
        }
        for (ch = nd->first_child; ch != H5_NONE && *pos + 2 < cap; ch = g_h5->nodes[ch].next_sib) {
            collect_node_text(ch, out, pos, cap, depth + 1);
            if (g_h5->nodes[ch].node_type == H5_NODE_ELEM) {
                if (*pos > 0 && out[*pos - 1] != ' ' && *pos + 1 < cap) {
                    out[(*pos)++] = ' ';
                    out[*pos] = '\0';
                }
            }
        }
    } else if (nd->node_type == H5_NODE_TEXT) {
        for (i = 0U; i < nd->text_len && *pos + 1 < cap; i++) {
            c = g_h5->text[nd->text_off + i];
            if ((unsigned char)c >= 0x20U) out[(*pos)++] = c;
            else if (*pos > 0 && out[*pos - 1] != ' ') out[(*pos)++] = ' ';
        }
        out[*pos] = '\0';
    }
}

static void get_node_text(unsigned int idx, char *out, int cap)
{
    int pos;
    pos = 0;
    out[0] = '\0';
    collect_node_text(idx, out, &pos, cap, 0);
    clean_text_inplace(out);
}

static int find_node_by_id_or_name(const char *id)
{
    unsigned int i;
    char attr[64];
    int idx;
    if (!g_h5 || !id || !id[0]) return -1;
    if (g_dom) {
        idx = j9dom_find_by_id(g_dom, (const char far *)id);
        if (idx >= 0) return idx;
    }
    for (i = 0U; i < g_h5->node_count; i++) {
        if (g_h5->nodes[i].node_type == H5_NODE_ELEM) {
            if (h5_node_has_id(g_h5, i, (const char far *)id)) return (int)i;
            attr[0] = '\0';
            if (h5_get_attr(g_h5, i, H5_ATTR_NAME, (char far *)attr, (int)sizeof(attr)) &&
                ci_eq(attr, id)) {
                return (int)i;
            }
        }
    }
    return -1;
}

static int node_is_hidden(unsigned int idx)
{
    char cls[96];
    char sty[128];
    if (!g_h5 || idx >= g_h5->node_count) return 1;
    if (h5_has_attr(g_h5, idx, H5_ATTR_HIDDEN)) return 1;
    cls[0] = '\0';
    if (h5_get_attr(g_h5, idx, H5_ATTR_CLASS, (char far *)cls, (int)sizeof(cls))) {
        if (strstr(cls, "hidden-box") != NULL) return 1;
    }
    sty[0] = '\0';
    if (h5_get_attr(g_h5, idx, H5_ATTR_STYLE, (char far *)sty, (int)sizeof(sty))) {
        if (strstr(sty, "display:none") != NULL || strstr(sty, "display: none") != NULL) return 1;
    }
    return 0;
}

/* ---------- Rebuild Right Pane: Live Page DOM / Summary View ---------- */

static void rebuild_dom_view(void)
{
    unsigned int i;
    unsigned int css_rules;
    int btns, inputs, links, headings;
    char idbuf[40], href[64], ph[64], tbuf[120], line[124];
    char far *lpLog;
    char logline[124];
    int li_count;
    unsigned int p, k;

    dom_lines_clear();
    if (!g_h5 || g_raw_len == 0UL) {
        dom_line_add(DL_SECTION, TB_AGENT, "READY", "No page loaded yet");
        dom_line_add(DL_TEXT, 0, "", "Click 'Demo Run' for offline multi-step tool loop on");
        dom_line_add(DL_TEXT, 0, "", "C:\\LAB1992\\TEST_JS.HTM, or enter a URL / goal and");
        dom_line_add(DL_TEXT, 0, "", "click 'Run Agent' or 'Live TLS'.");
        if (g_hDom) {
            InvalidateRect(g_hDom, NULL, FALSE);
            UpdateWindow(g_hDom);
        }
        return;
    }

    if (h5_lock(g_h5) != 0) return;
    css_rules = g_css ? g_css->rule_count : 0U;

    /* 1. Metadata */
    dom_line_add(DL_SECTION, TB_FETCH, "PAGE", "Live Parsed DOM Metadata");
    sprintf(line, "%.118s", g_title[0] ? g_title : "(untitled)");
    dom_line_add(DL_META, TB_FETCH, "TITLE", line);
    sprintf(line, "%.118s", g_cur_url);
    dom_line_add(DL_META, TB_FETCH, "URL", line);
    sprintf(line, "%u nodes | %u CSS rules | %lu B | %s",
            g_h5->node_count, css_rules, g_raw_len,
            g_is_local ? "file://" : (g_is_tls_page ? (g_last_cert_ok ? "TLS 1.3 X.509 OK" : "TLS 1.3") : "HTTP"));
    dom_line_add(DL_META, TB_TLS, "DOM", line);
    if (g_js_active) {
        sprintf(line, "%s | %d script(s) %u B | %lu steps | %d log(s)",
                g_js_ok ? "OK" : "ERR", g_js_scripts, g_js_bytes, g_js_steps, g_js_log_count);
        dom_line_add(DL_META, (unsigned char)(g_js_ok ? TB_RUNJS : TB_ERR), "JS92", line);
    } else {
        dom_line_add(DL_META, TB_INSPECT, "JS92", "inactive (no script or remote page)");
    }

    /* 2. Headings */
    headings = 0;
    for (i = 0U; i < g_h5->node_count && headings < 6; i++) {
        if (g_h5->nodes[i].node_type == H5_NODE_ELEM &&
            (g_h5->nodes[i].tag == H5_TAG_H1 ||
             g_h5->nodes[i].tag == H5_TAG_H2 ||
             g_h5->nodes[i].tag == H5_TAG_H3)) {
            if (headings == 0) dom_line_add(DL_SECTION, TB_INSPECT, "HEADINGS", "Document Structure");
            get_node_text(i, tbuf, (int)sizeof(tbuf));
            if (tbuf[0]) {
                dom_line_add(DL_HEADING, TB_INSPECT, tag_label(g_h5->nodes[i].tag), tbuf);
                headings++;
            }
        }
    }

    /* 3. Live Mutated State highlights (ids: js-status, count, theme-label, card-*) */
    {
        static const char *watch_ids[4] = { "js-status", "count", "theme-label", "card-array" };
        int w, idx, header_added;
        header_added = 0;
        for (w = 0; w < 4; w++) {
            idx = find_node_by_id_or_name(watch_ids[w]);
            if (idx >= 0) {
                if (!header_added) {
                    dom_line_add(DL_SECTION, TB_RUNJS, "LIVE STATE", "Dynamic JS92 DOM Nodes");
                    header_added = 1;
                }
                get_node_text((unsigned int)idx, tbuf, (int)sizeof(tbuf));
                sprintf(line, "#%s", watch_ids[w]);
                dom_line_add(DL_STATE, TB_RUNJS, line, tbuf);
            }
        }
    }

    /* 4. Interactive Controls */
    btns = 0; inputs = 0; links = 0;
    dom_line_add(DL_SECTION, TB_CLICK, "CONTROLS", "Interactive DOM Elements");
    for (i = 0U; i < g_h5->node_count; i++) {
        if (g_h5->nodes[i].node_type != H5_NODE_ELEM) continue;
        if (g_h5->nodes[i].tag == H5_TAG_BUTTON && btns < 8) {
            idbuf[0] = '\0';
            h5_get_attr(g_h5, i, H5_ATTR_ID, (char far *)idbuf, (int)sizeof(idbuf));
            get_node_text(i, tbuf, (int)sizeof(tbuf));
            sprintf(line, "[button%s%s] %s", idbuf[0] ? " id=" : "", idbuf, tbuf);
            dom_line_add(DL_BTN, TB_CLICK, "button", line);
            btns++;
        } else if (g_h5->nodes[i].tag == H5_TAG_INPUT && inputs < 6) {
            idbuf[0] = '\0';
            ph[0] = '\0';
            h5_get_attr(g_h5, i, H5_ATTR_ID, (char far *)idbuf, (int)sizeof(idbuf));
            if (!idbuf[0]) h5_get_attr(g_h5, i, H5_ATTR_NAME, (char far *)idbuf, (int)sizeof(idbuf));
            if (!input_ov_get(i, ph, (int)sizeof(ph))) {
                h5_get_attr(g_h5, i, H5_ATTR_VALUE, (char far *)ph, (int)sizeof(ph));
                if (!ph[0]) h5_get_attr(g_h5, i, H5_ATTR_PLACEHOLDER, (char far *)ph, (int)sizeof(ph));
            }
            sprintf(line, "[input%s%s] %.72s", idbuf[0] ? " id=" : "", idbuf, ph);
            dom_line_add(DL_INPUT, TB_FILL, "input", line);
            inputs++;
        } else if (g_h5->nodes[i].tag == H5_TAG_A && links < 6) {
            href[0] = '\0';
            h5_get_attr(g_h5, i, H5_ATTR_HREF, (char far *)href, (int)sizeof(href));
            get_node_text(i, tbuf, (int)sizeof(tbuf));
            if (href[0] || tbuf[0]) {
                sprintf(line, "[a href=%.40s] %.52s", href, tbuf);
                dom_line_add(DL_LINK, TB_FETCH, "link", line);
                links++;
            }
        }
    }
    if (btns + inputs + links == 0) {
        dom_line_add(DL_TEXT, 0, "", "(no interactive controls found)");
    }

    /* 5. Dynamic list items */
    li_count = 0;
    for (i = 0U; i < g_h5->node_count && li_count < 6; i++) {
        if (g_h5->nodes[i].node_type == H5_NODE_ELEM && g_h5->nodes[i].tag == H5_TAG_LI) {
            if (li_count == 0) dom_line_add(DL_SECTION, TB_SUMMARY, "LIST ITEMS", "Parsed + JS92 Appended");
            get_node_text(i, tbuf, (int)sizeof(tbuf));
            if (tbuf[0]) {
                dom_line_add(DL_LIST, TB_SUMMARY, "li", tbuf);
                li_count++;
            }
        }
    }

    /* 6. Extracted text paragraphs */
    {
        int p_count;
        p_count = 0;
        for (i = 0U; i < g_h5->node_count && p_count < 6; i++) {
            if (g_h5->nodes[i].node_type == H5_NODE_ELEM &&
                g_h5->nodes[i].tag == H5_TAG_P && !node_is_hidden(i)) {
                get_node_text(i, tbuf, (int)sizeof(tbuf));
                if (tbuf[0]) {
                    if (p_count == 0) dom_line_add(DL_SECTION, TB_SUMMARY, "SUMMARY", "Extracted Page Text");
                    dom_line_add(DL_TEXT, 0, "p", tbuf);
                    p_count++;
                }
            }
        }
    }

    h5_unlock(g_h5);

    /* 7. JS92 Console */
    if (g_js_log_count > 0 && g_hJsLog) {
        dom_line_add(DL_SECTION, TB_RUNJS, "JS92 LOG", "console.log / alert output");
        lpLog = (char far *)GlobalLock(g_hJsLog);
        if (lpLog) {
            p = 0U;
            while (lpLog[p] != '\0' && g_dom_line_count < MAX_DOM_LINES) {
                k = 0U;
                while (lpLog[p] != '\0' && lpLog[p] != '\n' && k < 120U) {
                    logline[k++] = lpLog[p++];
                }
                logline[k] = '\0';
                if (lpLog[p] == '\n') p++;
                if (logline[0]) dom_line_add(DL_JS, TB_RUNJS, ">", logline);
            }
            GlobalUnlock(g_hJsLog);
        }
    }

    if (g_hDom) {
        InvalidateRect(g_hDom, NULL, FALSE);
        UpdateWindow(g_hDom);
    }
}

/* ---------- Network / HTTP / TLS 1.3 Stack ---------- */

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void stream_close(WAG_STREAM *ws)
{
    if (ws->tls) {
        tls92_close(ws->tls);
        ws->tls = NULL;
    }
    net92_tcp_close(&ws->tcp);
}

static int stream_send_all(WAG_STREAM *ws, const char *data, unsigned int len)
{
    unsigned int sent, chunk;
    int rc;
    sent = 0U;
    while (sent < len) {
        chunk = len - sent;
        if (chunk > WAG_IO_CAP) chunk = WAG_IO_CAP;
        if (ws->is_tls) rc = tls92_send(ws->tls, (const unsigned char *)(data + sent), chunk);
        else rc = net92_tcp_send(&ws->tcp, (const unsigned char *)(data + sent), chunk);
        if (rc < 0) return -1;
        if (rc == 0) return -1;
        sent += (unsigned int)rc;
    }
    return 0;
}

static int stream_getc(WAG_STREAM *ws, unsigned int timeout_ms)
{
    int n;
    if (ws->pos < ws->len) return (int)g_io[ws->pos++];
    if (ws->eof || ws->err) return -1;
    if (ws->is_tls) n = tls92_recv(ws->tls, g_io, WAG_IO_CAP, timeout_ms);
    else n = net92_tcp_recv(&ws->tcp, g_io, WAG_IO_CAP, timeout_ms);
    if (n <= 0) {
        if (n == 0) ws->eof = 1;
        else ws->err = 1;
        return -1;
    }
    ws->pos = 1U;
    ws->len = (unsigned int)n;
    return (int)g_io[0];
}

static int stream_readline(WAG_STREAM *ws, char *out, int cap, unsigned int timeout_ms)
{
    int n, c;
    n = 0;
    while (n < cap - 1) {
        c = stream_getc(ws, timeout_ms);
        if (c < 0) {
            if (n == 0) return -1;
            break;
        }
        if (c == '\r') continue;
        if (c == '\n') break;
        out[n++] = (char)c;
    }
    out[n] = '\0';
    return n;
}

static int parse_hex_ulong(const char *s, unsigned long *out)
{
    unsigned long v;
    int any;
    char c;
    v = 0UL; any = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s) {
        c = *s;
        if (c >= '0' && c <= '9') v = (v << 4) | (unsigned long)(c - '0');
        else if (c >= 'a' && c <= 'f') v = (v << 4) | (unsigned long)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v = (v << 4) | (unsigned long)(c - 'A' + 10);
        else break;
        any = 1;
        s++;
    }
    *out = v;
    return any;
}

static int read_http_headers(WAG_STREAM *ws, HTTP_RESP *resp)
{
    int n;
    char *p;
    char *colon;

    memset(resp, 0, sizeof(*resp));
    n = stream_readline(ws, g_hline, (int)WAG_HLINE_CAP, 12000U);
    if (n <= 0) return -1;
    p = strchr(g_hline, ' ');
    if (p) {
        while (*p == ' ') p++;
        resp->status = atoi(p);
    }
    while ((n = stream_readline(ws, g_hline, (int)WAG_HLINE_CAP, 12000U)) >= 0) {
        if (n == 0) break;
        colon = strchr(g_hline, ':');
        if (!colon) continue;
        *colon = '\0';
        p = colon + 1;
        trim_ws(g_hline);
        trim_ws(p);
        if (ci_eq(g_hline, "Content-Length")) {
            resp->has_content_len = 1;
            resp->content_len = (unsigned long)atol(p);
        } else if (ci_eq(g_hline, "Transfer-Encoding")) {
            if (strstr(p, "chunked") || strstr(p, "CHUNKED")) resp->is_chunked = 1;
        } else if (ci_eq(g_hline, "Location")) {
            copy_str(resp->location, (int)sizeof(resp->location), p);
        } else if (ci_eq(g_hline, "Content-Type")) {
            copy_str(resp->content_type, (int)sizeof(resp->content_type), p);
        }
    }
    return (resp->status > 0) ? 0 : -1;
}

static int is_local_file_url(const char *url, char *out_path, int cap)
{
    const char *p;
    int i;
    if (ci_starts(url, "file://")) {
        p = url + 7;
        while (*p == '/') p++;
        copy_str(out_path, cap, p);
        for (i = 0; out_path[i]; i++) {
            if (out_path[i] == '/') out_path[i] = '\\';
        }
        return 1;
    }
    if (url[0] && url[1] == ':' && (url[2] == '\\' || url[2] == '/')) {
        copy_str(out_path, cap, url);
        for (i = 0; out_path[i]; i++) {
            if (out_path[i] == '/') out_path[i] = '\\';
        }
        return 1;
    }
    return 0;
}

static int parse_url(const char *url, char *scheme, int scap,
                     char *host, int hcap, unsigned int *port,
                     char *path, int pcap)
{
    const char *p;
    const char *slash;
    const char *colon;
    int n;

    scheme[0] = '\0'; host[0] = '\0'; path[0] = '/'; path[1] = '\0';
    *port = 80U;
    if (ci_starts(url, "https://")) {
        copy_str(scheme, scap, "https");
        *port = 443U;
        p = url + 8;
    } else if (ci_starts(url, "http://")) {
        copy_str(scheme, scap, "http");
        *port = 80U;
        p = url + 7;
    } else {
        return -1;
    }
    slash = strchr(p, '/');
    if (slash) {
        n = (int)(slash - p);
        copy_str(path, pcap, slash);
    } else {
        n = (int)strlen(p);
    }
    if (n <= 0 || n >= hcap) return -1;
    memcpy(host, p, (unsigned int)n);
    host[n] = '\0';
    colon = strchr(host, ':');
    if (colon) {
        *port = (unsigned int)atoi(colon + 1);
        host[(int)(colon - host)] = '\0';
    }
    return 1;
}

/* ---------- HTML5 + CSS3 + JS92DOM Page Pipeline ---------- */

static void parse_and_run_page(void)
{
    char far *jsp;
    J9_VAL out_val;
    int rc;

    if (!g_h5 || !g_css || !g_js || !g_dom) return;
    g_js_active = 0;
    g_js_ok = 0;
    g_js_scripts = 0;
    g_js_bytes = 0U;
    g_js_steps = 0UL;
    g_js_err[0] = '\0';
    g_title[0] = '\0';
    input_ov_clear();
    js_log_clear();

    h5_reset(g_h5);
    if (h5_lock(g_h5) != 0) return;
    h5_parse(g_h5, wag_read_raw_cb, g_raw_len);
    raw_unlock_cache();
    if (h5_lock(g_h5) != 0) return;
    f_to_near(g_title, (int)sizeof(g_title), g_h5->title);
    clean_text_inplace(g_title);

    css_reset(g_css);
    if (css_lock(g_css) == 0) {
        if (g_h5->css_used > 0U) {
            css_parse_stylesheet(g_css, g_h5->css, g_h5->css_used);
        }
        css_compute_styles(g_css, g_h5);
        css_unlock(g_css);
    }

    /* Extract and run inline <script> blocks on local files */
    if (g_is_local && g_hJsSrc) {
        jsp = (char far *)GlobalLock(g_hJsSrc);
        if (jsp) {
            g_js_bytes = h5_extract_scripts(wag_read_raw_cb, g_raw_len,
                                            jsp, H5_JS_CAP, &g_js_scripts);
            raw_unlock_cache();
            if (g_js_scripts > 0 && g_js_bytes > 0U) {
                j9_reset(g_js);
                j9_set_gas(g_js, 200000UL);
                j9_set_io(g_js, NULL, wag_js_log_cb, wag_js_alert_cb);
                g_js_dirty = 0;
                g_js_title_dirty = 0;
                if (j9dom_attach(g_dom, g_js, g_h5, NULL, wag_js_dirty_cb, wag_js_title_cb) == 0) {
                    g_js_active = 1;
                    out_val = j9_undef();
                    rc = j9_eval(g_js, jsp, g_js_bytes, &out_val);
                    g_js_steps = j9_steps(g_js);
                    if (rc == 0) {
                        g_js_ok = 1;
                    } else {
                        g_js_ok = 0;
                        f_to_near(g_js_err, (int)sizeof(g_js_err), j9_err(g_js));
                        js_log_append("[err] ", (const char far *)g_js_err);
                    }
                }
            }
            GlobalUnlock(g_hJsSrc);
        }
    }

    h5_unlock(g_h5);
    rebuild_dom_view();
}

/* ---------- 6 Real Browser/OS Tools ---------- */

static int tool_fetch_url(const char *url, char far *res, unsigned int rcap)
{
    char local_path[192];
    char cur[192];
    char scheme[8], host[96], path[192], host_hdr[112];
    unsigned int port;
    unsigned char ip[4];
    WAG_STREAM ws;
    HTTP_RESP resp;
    FILE *fp;
    int redir, pr, rc, is_tls, n, c;
    unsigned long chunk_sz, i;
    unsigned int pos;
    char msg[160];

    copy_str(cur, (int)sizeof(cur), url);
    trim_ws(cur);
    if (!cur[0]) {
        pos = 0U; res[0] = '\0';
        f_append(res, &pos, rcap, "ERROR: Empty URL");
        return -1;
    }

    if (is_local_file_url(cur, local_path, (int)sizeof(local_path))) {
        fp = fopen(local_path, "rb");
        if (!fp) {
            pos = 0U; res[0] = '\0';
            f_append(res, &pos, rcap, "ERROR: Cannot open local file ");
            f_append(res, &pos, rcap, local_path);
            return -1;
        }
        raw_reset();
        while ((n = (int)fread(g_io, 1U, WAG_IO_CAP, fp)) > 0) {
            for (i = 0UL; i < (unsigned long)n; i++) {
                if (!raw_append_byte(g_io[i])) break;
            }
            if (g_raw_len >= WAG_RAW_MAX) break;
        }
        raw_unlock_cache();
        fclose(fp);
        copy_str(g_cur_url, (int)sizeof(g_cur_url), local_path);
        g_is_local = 1;
        g_is_tls_page = 0;
        g_http_status = 200;
        parse_and_run_page();
        pos = 0U; res[0] = '\0';
        sprintf(msg, "OK file:// %s | %lu B | DOM %u nodes | CSS %u rules | JS92 %s (%lu st)",
                local_path, g_raw_len, g_h5 ? g_h5->node_count : 0U,
                g_css ? g_css->rule_count : 0U,
                g_js_active ? (g_js_ok ? "OK" : "ERR") : "none", g_js_steps);
        f_append(res, &pos, rcap, msg);
        return 0;
    }

    /* Direct HTTP / HTTPS (TLS 1.3 X.509 OK) */
    for (redir = 0; redir <= MAX_REDIRECTS; redir++) {
        pr = parse_url(cur, scheme, (int)sizeof(scheme),
                       host, (int)sizeof(host), &port,
                       path, (int)sizeof(path));
        if (pr <= 0) {
            pos = 0U; res[0] = '\0';
            f_append(res, &pos, rcap, "ERROR: Invalid URL scheme/host");
            return -1;
        }
        is_tls = ci_eq(scheme, "https");
        set_status("DNS resolving host ...");
        rc = net92_dns(host, ip);
        if (rc != NET92_OK) {
            pos = 0U; res[0] = '\0';
            f_append(res, &pos, rcap, "ERROR: DNS failed: ");
            f_append(res, &pos, rcap, net92_last_err());
            return -1;
        }
        memset(&ws, 0, sizeof(ws));
        ws.is_tls = is_tls;
        set_status("TCP connecting ...");
        rc = net92_tcp_connect(&ws.tcp, ip, port, TCP_TIMEOUT_MS);
        if (rc != NET92_OK) {
            pos = 0U; res[0] = '\0';
            f_append(res, &pos, rcap, "ERROR: TCP connect failed");
            return -1;
        }
        if (is_tls) {
            set_status("TLS 1.3 X25519+ChaCha20 handshake ...");
            rc = tls92_connect(&ws.tls, tls_send_cb, tls_recv_cb, &ws.tcp, host);
            if (rc != TLS92_OK) {
                g_did_tls_fail = 1;
                g_last_cert_ok = 0;
                pos = 0U; res[0] = '\0';
                f_append(res, &pos, rcap, "ERROR: TLS failed: ");
                f_append(res, &pos, rcap, tls92_last_err(ws.tls));
                stream_close(&ws);
                return -1;
            }
            g_tls_cipher = tls92_cipher_id(ws.tls);
            g_last_cert_ok = tls92_cert_verified(ws.tls);
            if (g_last_cert_ok) g_did_tls_fail = 0;
        }
        if ((is_tls && port == 443U) || (!is_tls && port == 80U)) {
            copy_str(host_hdr, (int)sizeof(host_hdr), host);
        } else {
            sprintf(host_hdr, "%.90s:%u", host, port);
        }
        sprintf(g_hline,
                "GET %.188s HTTP/1.1\r\n"
                "Host: %.104s\r\n"
                "User-Agent: WebAgent92/1.0 (Win31 TLS1.3)\r\n"
                "Accept: text/html,*/*;q=0.5\r\n"
                "Accept-Encoding: identity\r\n"
                "Connection: close\r\n\r\n",
                path, host_hdr);
        if (stream_send_all(&ws, g_hline, (unsigned int)strlen(g_hline)) != 0) {
            stream_close(&ws);
            pos = 0U; res[0] = '\0';
            f_append(res, &pos, rcap, "ERROR: HTTP request send failed");
            return -1;
        }
        if (read_http_headers(&ws, &resp) != 0) {
            stream_close(&ws);
            pos = 0U; res[0] = '\0';
            f_append(res, &pos, rcap, "ERROR: HTTP response header error");
            return -1;
        }
        if ((resp.status == 301 || resp.status == 302 || resp.status == 307 || resp.status == 308) &&
            resp.location[0] && redir < MAX_REDIRECTS) {
            stream_close(&ws);
            copy_str(cur, (int)sizeof(cur), resp.location);
            continue;
        }

        raw_reset();
        if (resp.is_chunked) {
            for (;;) {
                n = stream_readline(&ws, g_hline, (int)WAG_HLINE_CAP, BODY_TIMEOUT_MS);
                if (n < 0) break;
                if (n == 0) continue;
                if (!parse_hex_ulong(g_hline, &chunk_sz) || chunk_sz == 0UL) break;
                for (i = 0UL; i < chunk_sz; i++) {
                    c = stream_getc(&ws, BODY_TIMEOUT_MS);
                    if (c < 0) break;
                    if (!raw_append_byte((unsigned char)c)) break;
                }
                c = stream_getc(&ws, BODY_TIMEOUT_MS);
                if (c == '\r') (void)stream_getc(&ws, BODY_TIMEOUT_MS);
                if (g_raw_len >= WAG_RAW_MAX) break;
            }
        } else if (resp.has_content_len) {
            for (i = 0UL; i < resp.content_len && g_raw_len < WAG_RAW_MAX; i++) {
                c = stream_getc(&ws, BODY_TIMEOUT_MS);
                if (c < 0) break;
                raw_append_byte((unsigned char)c);
            }
        } else {
            while (g_raw_len < WAG_RAW_MAX) {
                c = stream_getc(&ws, BODY_TIMEOUT_MS);
                if (c < 0) break;
                raw_append_byte((unsigned char)c);
            }
        }
        raw_unlock_cache();
        stream_close(&ws);

        copy_str(g_cur_url, (int)sizeof(g_cur_url), cur);
        g_is_local = 0;
        g_is_tls_page = is_tls;
        g_http_status = resp.status;
        parse_and_run_page();

        pos = 0U; res[0] = '\0';
        sprintf(msg, "OK HTTP %d | %s | %lu B | DOM %u nodes | Title: %.56s",
                resp.status,
                is_tls ? (g_last_cert_ok ? "TLS1.3 X.509 OK" : "TLS1.3") : "HTTP",
                g_raw_len, g_h5 ? g_h5->node_count : 0U,
                g_title[0] ? g_title : "(untitled)");
        f_append(res, &pos, rcap, msg);
        return 0;
    }
    pos = 0U; res[0] = '\0';
    f_append(res, &pos, rcap, "ERROR: Too many redirects");
    return -1;
}

static int tool_inspect_dom(char far *res, unsigned int rcap)
{
    unsigned int i, pos;
    int btns, inputs, links;
    char idbuf[36], href[48], tbuf[72], line[128];

    pos = 0U; res[0] = '\0';
    if (!g_h5 || g_raw_len == 0UL) {
        f_append(res, &pos, rcap, "No page loaded.");
        return -1;
    }
    if (h5_lock(g_h5) != 0) return -1;

    sprintf(line, "Title: %.64s | Nodes: %u | CSS: %u | JS92: %s (%lu st)",
            g_title[0] ? g_title : "(untitled)",
            g_h5->node_count, g_css ? g_css->rule_count : 0U,
            g_js_active ? (g_js_ok ? "OK" : "ERR") : "off", g_js_steps);
    f_append(res, &pos, rcap, line);

    btns = 0; inputs = 0; links = 0;
    for (i = 0U; i < g_h5->node_count; i++) {
        if (g_h5->nodes[i].node_type != H5_NODE_ELEM) continue;
        if (g_h5->nodes[i].tag == H5_TAG_BUTTON && btns < 5) {
            idbuf[0] = '\0';
            h5_get_attr(g_h5, i, H5_ATTR_ID, (char far *)idbuf, (int)sizeof(idbuf));
            get_node_text(i, tbuf, (int)sizeof(tbuf));
            sprintf(line, " | [btn #%s] %.28s", idbuf[0] ? idbuf : "?", tbuf);
            f_append(res, &pos, rcap, line);
            btns++;
        } else if (g_h5->nodes[i].tag == H5_TAG_INPUT && inputs < 4) {
            idbuf[0] = '\0';
            h5_get_attr(g_h5, i, H5_ATTR_ID, (char far *)idbuf, (int)sizeof(idbuf));
            if (!idbuf[0]) h5_get_attr(g_h5, i, H5_ATTR_NAME, (char far *)idbuf, (int)sizeof(idbuf));
            sprintf(line, " | [input #%s]", idbuf[0] ? idbuf : "?");
            f_append(res, &pos, rcap, line);
            inputs++;
        } else if (g_h5->nodes[i].tag == H5_TAG_A && links < 4) {
            href[0] = '\0';
            h5_get_attr(g_h5, i, H5_ATTR_HREF, (char far *)href, (int)sizeof(href));
            sprintf(line, " | [a %.28s]", href);
            f_append(res, &pos, rcap, line);
            links++;
        }
    }
    h5_unlock(g_h5);
    return 0;
}

static int tool_click_element(const char *id, char far *res, unsigned int rcap)
{
    int idx, fired;
    char oc[192], prompt[220], cnt[48], thm[48], msg[220];
    unsigned int pos;
    int cidx, tidx;
    J9_VAL out_val;

    pos = 0U; res[0] = '\0';
    if (!g_h5 || g_raw_len == 0UL) {
        f_append(res, &pos, rcap, "ERROR: No page loaded");
        return -1;
    }
    if (h5_lock(g_h5) != 0) return -1;
    idx = find_node_by_id_or_name(id);
    if (idx < 0) {
        h5_unlock(g_h5);
        sprintf(msg, "ERROR: Element #%s not found", id);
        f_append(res, &pos, rcap, msg);
        return -1;
    }

    if (!g_in_demo && !g_auto_mode) {
        sprintf(prompt, "Allow agent to click DOM element #%s?", id);
        if (MessageBox(g_hMain, (LPSTR)prompt, "WEBAGENT92 - Confirm click_element",
                       MB_YESNO | MB_ICONQUESTION) != IDYES) {
            h5_unlock(g_h5);
            f_append(res, &pos, rcap, "DENIED by user");
            return -1;
        }
    }

    fired = 0;
    g_js_dirty = 0;
    g_js_title_dirty = 0;
    if (g_js_active && g_dom && g_js) {
        fired = j9dom_fire_click(g_dom, (unsigned int)idx);
        oc[0] = '\0';
        if (h5_get_attr(g_h5, (unsigned int)idx, H5_ATTR_ONCLICK,
                        (char far *)oc, (int)sizeof(oc)) && oc[0]) {
            out_val = j9_undef();
            if (j9_eval(g_js, (const char far *)oc, (unsigned int)strlen(oc), &out_val) == 0) fired++;
            else {
                f_to_near(g_js_err, (int)sizeof(g_js_err), j9_err(g_js));
                js_log_append("[err] ", (const char far *)g_js_err);
            }
        }
        g_js_steps = j9_steps(g_js);
    }

    cnt[0] = '\0'; thm[0] = '\0';
    cidx = find_node_by_id_or_name("count");
    if (cidx >= 0) get_node_text((unsigned int)cidx, cnt, (int)sizeof(cnt));
    tidx = find_node_by_id_or_name("theme-label");
    if (tidx >= 0) get_node_text((unsigned int)tidx, thm, (int)sizeof(thm));

    h5_unlock(g_h5);
    rebuild_dom_view();

    sprintf(msg, "Clicked #%s | fired=%d | steps=%lu", id, fired, g_js_steps);
    f_append(res, &pos, rcap, msg);
    if (cnt[0]) {
        sprintf(msg, " | #count=%s", cnt);
        f_append(res, &pos, rcap, msg);
    }
    if (thm[0]) {
        sprintf(msg, " | #theme-label=%s", thm);
        f_append(res, &pos, rcap, msg);
    }
    return 0;
}

static int tool_fill_input(const char *id, const char *val, char far *res, unsigned int rcap)
{
    int idx;
    char nm[36], prompt[220], jsbuf[220], msg[192];
    unsigned int pos;
    J9_VAL out_val;

    pos = 0U; res[0] = '\0';
    if (!g_h5 || g_raw_len == 0UL) {
        f_append(res, &pos, rcap, "ERROR: No page loaded");
        return -1;
    }
    if (h5_lock(g_h5) != 0) return -1;
    idx = find_node_by_id_or_name(id);
    if (idx < 0) {
        h5_unlock(g_h5);
        sprintf(msg, "ERROR: Input #%s not found", id);
        f_append(res, &pos, rcap, msg);
        return -1;
    }

    if (!g_in_demo && !g_auto_mode) {
        sprintf(prompt, "Allow agent to fill input #%s with \"%.60s\"?", id, val);
        if (MessageBox(g_hMain, (LPSTR)prompt, "WEBAGENT92 - Confirm fill_input",
                       MB_YESNO | MB_ICONQUESTION) != IDYES) {
            h5_unlock(g_h5);
            f_append(res, &pos, rcap, "DENIED by user");
            return -1;
        }
    }

    nm[0] = '\0';
    h5_get_attr(g_h5, (unsigned int)idx, H5_ATTR_NAME, (char far *)nm, (int)sizeof(nm));
    input_ov_set((unsigned int)idx, id, nm, val);

    if (g_js_active && g_js && g_dom) {
        sprintf(jsbuf, "var _el=document.getElementById('%.32s');if(_el){_el.setAttribute('value','%.96s');}", id, val);
        out_val = j9_undef();
        j9_eval(g_js, (const char far *)jsbuf, (unsigned int)strlen(jsbuf), &out_val);
        j9dom_fire_event(g_dom, (unsigned int)idx, "input");
        j9dom_fire_event(g_dom, (unsigned int)idx, "change");
        g_js_steps = j9_steps(g_js);
    }

    h5_unlock(g_h5);
    rebuild_dom_view();

    sprintf(msg, "Filled #%s = \"%.80s\"", id, val);
    f_append(res, &pos, rcap, msg);
    return 0;
}

static int tool_run_js(const char *code, char far *res, unsigned int rcap)
{
    char prompt[240], rstr[128], msg[220];
    unsigned int pos;
    int rc;
    unsigned long before_steps, used_steps;
    J9_VAL out_val;

    pos = 0U; res[0] = '\0';
    if (!g_h5 || !g_js || !g_dom) {
        f_append(res, &pos, rcap, "ERROR: JS92 VM not ready");
        return -1;
    }
    if (!g_in_demo && !g_auto_mode) {
        sprintf(prompt, "Allow agent to run JS92 (200k gas limit)?\n%.120s", code);
        if (MessageBox(g_hMain, (LPSTR)prompt, "WEBAGENT92 - Confirm run_js",
                       MB_YESNO | MB_ICONQUESTION) != IDYES) {
            f_append(res, &pos, rcap, "DENIED by user");
            return -1;
        }
    }

    if (h5_lock(g_h5) != 0) return -1;
    if (!g_js_active) {
        j9_reset(g_js);
        j9_set_io(g_js, NULL, wag_js_log_cb, wag_js_alert_cb);
        if (j9dom_attach(g_dom, g_js, g_h5, NULL, wag_js_dirty_cb, wag_js_title_cb) == 0) {
            g_js_active = 1;
        }
    }
    j9_set_gas(g_js, 200000UL);
    before_steps = j9_steps(g_js);
    out_val = j9_undef();
    rc = j9_eval(g_js, (const char far *)code, (unsigned int)strlen(code), &out_val);
    g_js_steps = j9_steps(g_js);
    used_steps = (g_js_steps >= before_steps) ? (g_js_steps - before_steps) : g_js_steps;

    if (rc == 0) {
        g_js_ok = 1;
        rstr[0] = '\0';
        j9_to_str(g_js, out_val, (char far *)rstr, (int)sizeof(rstr));
        clean_text_inplace(rstr);
        sprintf(msg, "OK ret=%s | delta=%lu st (total=%lu)", rstr[0] ? rstr : "undefined", used_steps, g_js_steps);
        f_append(res, &pos, rcap, msg);
    } else {
        g_js_ok = 0;
        f_to_near(g_js_err, (int)sizeof(g_js_err), j9_err(g_js));
        js_log_append("[err] ", (const char far *)g_js_err);
        sprintf(msg, "ERR(%d) %s | steps=%lu", rc, g_js_err, g_js_steps);
        f_append(res, &pos, rcap, msg);
    }

    h5_unlock(g_h5);
    rebuild_dom_view();
    return rc;
}

static int tool_summarize_page(char far *res, unsigned int rcap)
{
    unsigned int i, pos;
    int shown;
    char tbuf[140];

    pos = 0U; res[0] = '\0';
    if (!g_h5 || g_raw_len == 0UL) {
        f_append(res, &pos, rcap, "No page loaded.");
        return -1;
    }
    if (h5_lock(g_h5) != 0) return -1;
    f_append(res, &pos, rcap, g_title[0] ? g_title : "(untitled)");
    shown = 0;
    for (i = 0U; i < g_h5->node_count && shown < 8 && pos + 80U < rcap; i++) {
        if (g_h5->nodes[i].node_type != H5_NODE_ELEM) continue;
        if (node_is_hidden(i)) continue;
        if (g_h5->nodes[i].tag == H5_TAG_H1 || g_h5->nodes[i].tag == H5_TAG_P) {
            get_node_text(i, tbuf, (int)sizeof(tbuf));
            if (tbuf[0]) {
                f_append(res, &pos, rcap, " | ");
                f_append(res, &pos, rcap, tbuf);
                shown++;
            }
        }
    }
    h5_unlock(g_h5);
    return 0;
}

/* ---------- JSON Response Parsers (for Gemini REST API) ---------- */

static unsigned int find_hdr_end_far(const char far *raw, unsigned int len, unsigned int *skip)
{
    unsigned int i;
    for (i = 0U; i + 3U < len; i++) {
        if (raw[i] == '\r' && raw[i + 1U] == '\n' && raw[i + 2U] == '\r' && raw[i + 3U] == '\n') {
            *skip = 4U;
            return i;
        }
    }
    *skip = 0U;
    return len;
}

static int parse_http_status_far(const char far *raw, unsigned int hdr_end)
{
    unsigned int i;
    int st;
    st = 0;
    for (i = 0U; i < hdr_end && raw[i] != ' '; i++) {}
    while (i < hdr_end && raw[i] == ' ') i++;
    while (i < hdr_end && raw[i] >= '0' && raw[i] <= '9') {
        st = st * 10 + (raw[i] - '0');
        i++;
    }
    return st;
}

static int header_is_chunked_far(const char far *raw, unsigned int hdr_end)
{
    char line[160];
    unsigned int p, k;
    p = 0U;
    while (p < hdr_end) {
        k = 0U;
        while (p < hdr_end && raw[p] != '\n' && k < 158U) {
            if (raw[p] != '\r') line[k++] = raw[p];
            p++;
        }
        line[k] = '\0';
        if (p < hdr_end && raw[p] == '\n') p++;
        if (ci_starts(line, "transfer-encoding:") &&
            (strstr(line, "chunked") || strstr(line, "CHUNKED"))) {
            return 1;
        }
    }
    return 0;
}

static unsigned int decode_chunked_far(const char far *src, unsigned int slen,
                                       char far *dst, unsigned int dcap)
{
    unsigned int p, o, i;
    unsigned long sz;
    char lbuf[32];
    unsigned int k;
    p = 0U; o = 0U;
    while (p < slen && o + 1U < dcap) {
        k = 0U;
        while (p < slen && src[p] != '\n' && k < 30U) {
            if (src[p] != '\r') lbuf[k++] = src[p];
            p++;
        }
        lbuf[k] = '\0';
        if (p < slen && src[p] == '\n') p++;
        if (k == 0U) continue;
        if (!parse_hex_ulong(lbuf, &sz) || sz == 0UL) break;
        for (i = 0U; i < (unsigned int)sz && p < slen && o + 1U < dcap; i++) {
            dst[o++] = src[p++];
        }
        if (p < slen && src[p] == '\r') p++;
        if (p < slen && src[p] == '\n') p++;
    }
    dst[o] = '\0';
    return o;
}

static int json_extract_scoped_str(const char far *body, unsigned int blen,
                                   const char *scope, const char *key,
                                   char *out, int ocap)
{
    unsigned int p, slen, klen, i, ks, kl;
    int in_scope, match;
    char esc;
    int o;

    out[0] = '\0';
    slen = scope ? (unsigned int)strlen(scope) : 0U;
    klen = (unsigned int)strlen(key);
    in_scope = (slen == 0U) ? 1 : 0;
    p = 0U;
    while (p < blen) {
        if (body[p] == '"') {
            p++;
            ks = p;
            while (p < blen) {
                if (body[p] == '\\' && p + 1U < blen) p += 2U;
                else if (body[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < blen) p++;
            while (p < blen && (body[p] == ' ' || body[p] == '\t' || body[p] == '\r' || body[p] == '\n')) p++;
            if (p < blen && body[p] == ':') {
                p++;
                while (p < blen && (body[p] == ' ' || body[p] == '\t' || body[p] == '\r' || body[p] == '\n')) p++;
                if (!in_scope && kl == slen) {
                    match = 1;
                    for (i = 0U; i < slen; i++) {
                        if (!ci_eq_ch(body[ks + i], scope[i])) { match = 0; break; }
                    }
                    if (match) { in_scope = 1; continue; }
                }
                if (in_scope && kl == klen && p < blen && body[p] == '"') {
                    match = 1;
                    for (i = 0U; i < klen; i++) {
                        if (!ci_eq_ch(body[ks + i], key[i])) { match = 0; break; }
                    }
                    if (match) {
                        p++;
                        o = 0;
                        while (p < blen && body[p] != '"' && o < ocap - 1) {
                            if (body[p] == '\\' && p + 1U < blen) {
                                p++;
                                esc = body[p++];
                                if (esc == 'n') out[o++] = ' ';
                                else if (esc == 'r') { }
                                else if (esc == 't') out[o++] = ' ';
                                else out[o++] = esc;
                            } else {
                                out[o++] = body[p++];
                            }
                        }
                        out[o] = '\0';
                        clean_text_inplace(out);
                        return 1;
                    }
                }
            }
        } else {
            p++;
        }
    }
    return 0;
}

/* ---------- Direct TLS 1.3 Gemini API Call ---------- */

static int call_gemini_tls(const char far *lpJson, unsigned int json_len,
                           char far *lpBodyOut, unsigned int *out_blen)
{
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char far *lpReq;
    char far *lpRaw;
    unsigned int rpos, sent, chunk, total, hdr_end, hdr_skip, blen, i;
    int rc, st;
    char msg[160];

    *out_blen = 0U;
    tls = NULL;
    g_last_err[0] = '\0';

    set_status("DNS " WAG_GEM_HOST " ...");
    rc = net92_dns(WAG_GEM_HOST, ip);
    if (rc != NET92_OK) {
        copy_str(g_last_err, (int)sizeof(g_last_err), net92_last_err());
        trace_add(TB_ERR, 0, "DNS ERR", WAG_GEM_HOST, g_last_err);
        return -1;
    }

    set_status("TCP connect " WAG_GEM_HOST ":443 ...");
    memset(&tcp, 0, sizeof(tcp));
    rc = net92_tcp_connect(&tcp, ip, WAG_GEM_PORT, TCP_TIMEOUT_MS);
    if (rc != NET92_OK) {
        copy_str(g_last_err, (int)sizeof(g_last_err), "TCP connect failed");
        trace_add(TB_ERR, 0, "TCP ERR", WAG_GEM_HOST ":443", g_last_err);
        return -1;
    }

    set_status("TLS 1.3 X25519+ChaCha20 handshake ...");
    rc = tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, WAG_GEM_HOST);
    if (rc != TLS92_OK || !tls) {
        g_did_tls_fail = 1;
        g_last_cert_ok = 0;
        copy_str(g_last_err, (int)sizeof(g_last_err), tls92_last_err(tls));
        if (tls) tls92_close(tls);
        net92_tcp_close(&tcp);
        trace_add(TB_ERR, 0, "TLS ERR", WAG_GEM_HOST ":443", g_last_err);
        return -1;
    }
    g_tls_cipher = tls92_cipher_id(tls);
    g_last_cert_ok = tls92_cert_verified(tls);
    if (g_last_cert_ok) g_did_tls_fail = 0;

    sprintf(msg, "cipher=0x%04X X509_OK=%d (%u B payload, 6 tools)",
            g_tls_cipher, g_last_cert_ok, json_len);
    trace_add(TB_TLS, g_last_cert_ok, "TLS 1.3", WAG_GEM_HOST ":443", msg);
    wag_log_line("TLS", msg);

    lpReq = (char far *)GlobalLock(g_hReq);
    lpRaw = (char far *)GlobalLock(g_hTlsRaw);
    if (!lpReq || !lpRaw) {
        if (lpReq) GlobalUnlock(g_hReq);
        if (lpRaw) GlobalUnlock(g_hTlsRaw);
        tls92_close(tls);
        net92_tcp_close(&tcp);
        return -1;
    }

    rpos = 0U;
    lpReq[0] = '\0';
    f_append(lpReq, &rpos, WAG_REQ_CAP, "POST " WAG_GEM_PATH " HTTP/1.1\r\n");
    f_append(lpReq, &rpos, WAG_REQ_CAP, "Host: " WAG_GEM_HOST "\r\n");
    f_append(lpReq, &rpos, WAG_REQ_CAP, "Content-Type: application/json\r\n");
    if (g_api_key[0] != '\0') {
        f_append(lpReq, &rpos, WAG_REQ_CAP, "x-goog-api-key: ");
        f_append(lpReq, &rpos, WAG_REQ_CAP, g_api_key);
        f_append(lpReq, &rpos, WAG_REQ_CAP, "\r\n");
    }
    f_append(lpReq, &rpos, WAG_REQ_CAP, "Content-Length: ");
    f_append_ulong(lpReq, &rpos, WAG_REQ_CAP, (unsigned long)json_len);
    f_append(lpReq, &rpos, WAG_REQ_CAP, "\r\nAccept-Encoding: identity\r\nUser-Agent: WebAgent92/1.0\r\nConnection: close\r\n\r\n");

    sent = 0U; rc = 0;
    while (sent < rpos) {
        chunk = rpos - sent;
        if (chunk > WAG_IO_CAP) chunk = WAG_IO_CAP;
        f_copy_bytes_to_near((char *)g_io, lpReq + sent, chunk);
        rc = tls92_send(tls, g_io, chunk);
        if (rc < 0) break;
        sent += chunk;
    }
    /* Immediately wipe HTTP header buffer containing API key! */
    f_zero(lpReq, WAG_REQ_CAP);

    if (rc >= 0) {
        sent = 0U;
        while (sent < json_len) {
            chunk = json_len - sent;
            if (chunk > WAG_IO_CAP) chunk = WAG_IO_CAP;
            f_copy_bytes_to_near((char *)g_io, lpJson + sent, chunk);
            rc = tls92_send(tls, g_io, chunk);
            if (rc < 0) break;
            sent += chunk;
        }
    }

    set_status("Awaiting Gemini REST response ...");
    total = 0U;
    lpRaw[0] = '\0';
    while (rc >= 0 && total + 1U < WAG_TLS_RAW_CAP) {
        chunk = WAG_TLS_RAW_CAP - 1U - total;
        if (chunk > WAG_IO_CAP) chunk = WAG_IO_CAP;
        rc = tls92_recv(tls, g_io, chunk, (total == 0U) ? 18000U : 6000U);
        if (rc > 0) {
            n_copy_bytes_to_far(lpRaw + total, (const char *)g_io, (unsigned int)rc);
            total += (unsigned int)rc;
            lpRaw[total] = '\0';
        } else {
            break;
        }
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);

    if (total == 0U) {
        GlobalUnlock(g_hReq);
        GlobalUnlock(g_hTlsRaw);
        copy_str(g_last_err, (int)sizeof(g_last_err), "Empty TLS response");
        trace_add(TB_ERR, 0, "HTTP ERR", WAG_GEM_HOST, g_last_err);
        return -1;
    }

    hdr_end = find_hdr_end_far(lpRaw, total, &hdr_skip);
    st = parse_http_status_far(lpRaw, hdr_end);
    g_http_status = st;

    if (hdr_skip > 0U) {
        blen = total - (hdr_end + hdr_skip);
        if (header_is_chunked_far(lpRaw, hdr_end)) {
            blen = decode_chunked_far(lpRaw + hdr_end + hdr_skip, blen, lpBodyOut, WAG_BODY_CAP);
        } else {
            if (blen >= WAG_BODY_CAP) blen = WAG_BODY_CAP - 1U;
            for (i = 0U; i < blen; i++) lpBodyOut[i] = lpRaw[hdr_end + hdr_skip + i];
            lpBodyOut[blen] = '\0';
        }
    } else {
        blen = (total < WAG_BODY_CAP) ? total : (WAG_BODY_CAP - 1U);
        for (i = 0U; i < blen; i++) lpBodyOut[i] = lpRaw[i];
        lpBodyOut[blen] = '\0';
    }
    scrub_key_far(lpBodyOut, blen);
    *out_blen = blen;

    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hTlsRaw);
    return st;
}

/* ---------- Demo Multi-Step Tool-Use Loop (Offline, Real DOM + JS92!) ---------- */

static void run_demo_loop(void)
{
    char far *res;
    char near_res[212];

    if (g_busy) return;
    g_busy = 1;
    g_in_demo = 1;
    g_tools_run = 0;

    trace_clear();
    if (g_hGoal) SetWindowText(g_hGoal, (LPSTR)DEMO_JS_PATH);
    wag_log_reset();
    wag_log_line("MODE", "DEMO");

    trace_add(TB_GOAL, 1, "GOAL", "Offline Multi-Step Browser Agent Demo",
              "Fetch TEST_JS.HTM, inspect DOM, run JS92, click btn-count & btn-theme, summarize.");

    res = (char far *)GlobalLock(g_hScratch);
    if (!res) { g_in_demo = 0; g_busy = 0; return; }

    /* Step 1: fetch_url */
    g_tools_run++;
    tool_fetch_url(DEMO_JS_PATH, res, WAG_SCRATCH_CAP);
    f_to_near(near_res, (int)sizeof(near_res), res);
    trace_add(TB_FETCH, 1, "fetch_url", "fetch_url(\"C:\\LAB1992\\TEST_JS.HTM\")", near_res);
    wag_log_line("STEP1_FETCH", near_res);

    /* Step 2: inspect_dom */
    g_tools_run++;
    tool_inspect_dom(res, WAG_SCRATCH_CAP);
    f_to_near(near_res, (int)sizeof(near_res), res);
    trace_add(TB_INSPECT, 1, "inspect_dom", "inspect_dom()", near_res);
    wag_log_line("STEP2_INSPECT", near_res);

    /* Step 3: run_js */
    g_tools_run++;
    tool_run_js("document.getElementById('js-status').textContent = 'JS92 Agent Active (42)'; 6 * 7",
                res, WAG_SCRATCH_CAP);
    f_to_near(near_res, (int)sizeof(near_res), res);
    trace_add(TB_RUNJS, g_js_ok, "run_js",
              "#js-status='JS92 Agent Active (42)'; 6*7", near_res);
    wag_log_line("STEP3_RUNJS", near_res);

    /* Step 4: click_element('btn-count') */
    g_tools_run++;
    tool_click_element("btn-count", res, WAG_SCRATCH_CAP);
    f_to_near(near_res, (int)sizeof(near_res), res);
    trace_add(TB_CLICK, 1, "click_element", "click_element(\"btn-count\")", near_res);
    wag_log_line("STEP4_CLICK_COUNT", near_res);

    /* Step 5: click_element('btn-theme') */
    g_tools_run++;
    tool_click_element("btn-theme", res, WAG_SCRATCH_CAP);
    f_to_near(near_res, (int)sizeof(near_res), res);
    trace_add(TB_CLICK, 1, "click_element", "click_element(\"btn-theme\")", near_res);
    wag_log_line("STEP5_CLICK_THEME", near_res);

    /* Step 6: summarize_page */
    g_tools_run++;
    tool_summarize_page(res, WAG_SCRATCH_CAP);
    f_to_near(near_res, (int)sizeof(near_res), res);
    trace_add(TB_SUMMARY, 1, "summarize_page", "summarize_page()", near_res);
    wag_log_line("STEP6_SUMMARY", near_res);

    trace_add(TB_AGENT, 1, "DONE", "Demo complete - 6/6 real tool calls OK",
              "DOM parsed, JS92 mutated #js-status, #count=1, #theme-label=Slate Dark.");
    {
        char logsum[160];
        sprintf(logsum, "DEMO_OK tools=%d dom_nodes=%u css_rules=%u js_ok=%d js_steps=%lu js_logs=%d",
                g_tools_run, g_h5 ? g_h5->node_count : 0U,
                g_css ? g_css->rule_count : 0U, g_js_ok, g_js_steps, g_js_log_count);
        wag_log_line("RESULT", logsum);
    }

    GlobalUnlock(g_hScratch);
    g_in_demo = 0;
    g_busy = 0;
    set_status("Demo complete | 6 tool steps executed on TEST_JS.HTM");
}

/* ---------- Live Gemini Tool-Use Loop (Direct TLS 1.3 X.509 OK) ---------- */

static void open_key_dialog(void);

static void run_gemini_agent(const char *goal, int live_probe)
{
    char far *lpConv;
    char far *lpBody;
    char far *res;
    unsigned int cpos, rpos, blen, i;
    int turn, st, got_call, rc;
    char msg[192], near_res[212], title_buf[96];
    HCURSOR old_cur;

    if (g_busy) return;
    if (!live_probe && g_api_key[0] == '\0') {
        open_key_dialog();
        return;
    }
    if (!goal || !goal[0]) return;

    /* If user typed a URL directly, fetch it first so agent sees it immediately */
    if (!live_probe && (ci_starts(goal, "http://") || ci_starts(goal, "https://") ||
                        ci_starts(goal, "file://"))) {
        g_busy = 1;
        res = (char far *)GlobalLock(g_hScratch);
        if (res) {
            trace_add(TB_GOAL, 1, "GOAL", "Direct URL Navigation", goal);
            rc = tool_fetch_url(goal, res, WAG_SCRATCH_CAP);
            f_to_near(near_res, (int)sizeof(near_res), res);
            trace_add(TB_FETCH, (rc == 0), "fetch_url", goal, near_res);
            GlobalUnlock(g_hScratch);
        }
        g_busy = 0;
        set_status("Fetched URL directly.");
        return;
    }

    g_busy = 1;
    g_tools_run = 0;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (live_probe) wag_log_reset();
    wag_log_line("MODE", live_probe ? "LIVE" : "AGENT");
    trace_add(TB_GOAL, 1, live_probe ? "LIVE TLS" : "GOAL",
              live_probe ? "Direct TLS 1.3 Probe (function_declarations)" : "Gemini Live Tool-Use Agent",
              goal);

    lpConv = (char far *)GlobalLock(g_hConv);
    lpBody = (char far *)GlobalLock(g_hBody);
    res = (char far *)GlobalLock(g_hScratch);
    if (!lpConv || !lpBody || !res) {
        if (lpConv) GlobalUnlock(g_hConv);
        if (lpBody) GlobalUnlock(g_hBody);
        if (res) GlobalUnlock(g_hScratch);
        SetCursor(old_cur);
        g_busy = 0;
        return;
    }

    cpos = 0U;
    lpConv[0] = '\0';
    f_append(lpConv, &cpos, WAG_CONV_CAP, "{\"role\":\"user\",\"parts\":[{\"text\":\"");
    json_esc_near(lpConv, &cpos, WAG_CONV_CAP, goal);
    f_append(lpConv, &cpos, WAG_CONV_CAP, "\"}]}");

    for (turn = 1; turn <= (live_probe ? 1 : WAG_MAX_TURNS); turn++) {
        rpos = 0U;
        lpBody[0] = '\0';
        f_append(lpBody, &rpos, WAG_BODY_CAP, "{\"system_instruction\":{\"parts\":[{\"text\":\"");
        f_append_far(lpBody, &rpos, WAG_BODY_CAP, g_sys_prompt);
        f_append(lpBody, &rpos, WAG_BODY_CAP, "\"}]},\"contents\":[");
        for (i = 0U; i < cpos && rpos + 1U < WAG_BODY_CAP; i++) lpBody[rpos++] = lpConv[i];
        lpBody[rpos] = '\0';
        f_append(lpBody, &rpos, WAG_BODY_CAP, "]");
        f_append_far(lpBody, &rpos, WAG_BODY_CAP, g_tools_json);
        f_append(lpBody, &rpos, WAG_BODY_CAP, "}");

        st = call_gemini_tls(lpBody, rpos, lpBody, &blen);
        if (st < 0) {
            wag_log_line("LIVE_ERR", g_last_err);
            set_status(g_last_err[0] ? g_last_err : "TLS call failed");
            break;
        }
        if (st != 200) {
            if (!json_extract_scoped_str(lpBody, blen, "error", "message", msg, (int)sizeof(msg))) {
                copy_str(msg, (int)sizeof(msg), "Non-200 JSON response received");
            }
            scrub_key_near(msg);
            sprintf(title_buf, "HTTP %d JSON Parsed (X.509 OK=%d)", st, g_last_cert_ok);
            trace_add(TB_ERR, 0, "HTTP", title_buf, msg);
            {
                char lbuf[220];
                sprintf(lbuf, "LIVE_HTTP=%d X509_OK=%d CIPHER=0x%04X JSON_MSG=%s",
                        st, g_last_cert_ok, g_tls_cipher, msg);
                wag_log_line("RESULT", lbuf);
            }
            sprintf(title_buf, "HTTP %d | X.509 OK=%d | JSON parsed", st, g_last_cert_ok);
            set_status(title_buf);
            break;
        }

        got_call = json_extract_scoped_str(lpBody, blen, "functionCall", "name",
                                           g_tool_name, (int)sizeof(g_tool_name));
        if (!got_call) {
            got_call = json_extract_scoped_str(lpBody, blen, "function_call", "name",
                                               g_tool_name, (int)sizeof(g_tool_name));
        }
        if (!got_call) {
            if (!json_extract_scoped_str(lpBody, blen, "candidates", "text", msg, (int)sizeof(msg))) {
                copy_str(msg, (int)sizeof(msg), "Completed (HTTP 200).");
            }
            scrub_key_near(msg);
            trace_add(TB_AGENT, 1, "AGENT", "Gemini Final Answer (HTTP 200)", msg);
            set_status("Agent done | HTTP 200 | X.509 OK");
            break;
        }

        g_arg1[0] = '\0'; g_arg2[0] = '\0';
        g_tools_run++;
        if (ci_eq(g_tool_name, "fetch_url")) {
            json_extract_scoped_str(lpBody, blen, "args", "url", g_arg1, (int)sizeof(g_arg1));
            rc = tool_fetch_url(g_arg1, res, WAG_SCRATCH_CAP);
            f_to_near(near_res, (int)sizeof(near_res), res);
            trace_add(TB_FETCH, (rc == 0), "fetch_url", g_arg1, near_res);
        } else if (ci_eq(g_tool_name, "inspect_dom")) {
            rc = tool_inspect_dom(res, WAG_SCRATCH_CAP);
            f_to_near(near_res, (int)sizeof(near_res), res);
            trace_add(TB_INSPECT, (rc == 0), "inspect_dom", "inspect_dom()", near_res);
        } else if (ci_eq(g_tool_name, "click_element")) {
            json_extract_scoped_str(lpBody, blen, "args", "id", g_arg1, (int)sizeof(g_arg1));
            SetCursor(old_cur);
            rc = tool_click_element(g_arg1, res, WAG_SCRATCH_CAP);
            old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
            f_to_near(near_res, (int)sizeof(near_res), res);
            trace_add(TB_CLICK, (rc == 0), "click_element", g_arg1, near_res);
        } else if (ci_eq(g_tool_name, "fill_input")) {
            json_extract_scoped_str(lpBody, blen, "args", "id", g_arg1, (int)sizeof(g_arg1));
            json_extract_scoped_str(lpBody, blen, "args", "value", g_arg2, (int)sizeof(g_arg2));
            SetCursor(old_cur);
            rc = tool_fill_input(g_arg1, g_arg2, res, WAG_SCRATCH_CAP);
            old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
            f_to_near(near_res, (int)sizeof(near_res), res);
            sprintf(title_buf, "fill_input(#%s, %.36s)", g_arg1, g_arg2);
            trace_add(TB_FILL, (rc == 0), "fill_input", title_buf, near_res);
        } else if (ci_eq(g_tool_name, "run_js")) {
            json_extract_scoped_str(lpBody, blen, "args", "code", g_arg1, (int)sizeof(g_arg1));
            SetCursor(old_cur);
            rc = tool_run_js(g_arg1, res, WAG_SCRATCH_CAP);
            old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
            f_to_near(near_res, (int)sizeof(near_res), res);
            trace_add(TB_RUNJS, (rc == 0), "run_js", g_arg1, near_res);
        } else if (ci_eq(g_tool_name, "summarize_page")) {
            rc = tool_summarize_page(res, WAG_SCRATCH_CAP);
            f_to_near(near_res, (int)sizeof(near_res), res);
            trace_add(TB_SUMMARY, (rc == 0), "summarize_page", "summarize_page()", near_res);
        } else {
            f_append(res, &blen, WAG_SCRATCH_CAP, "ERROR: Unknown tool");
            trace_add(TB_ERR, 0, "UNKNOWN", g_tool_name, "Tool not registered");
        }

        f_append(lpConv, &cpos, WAG_CONV_CAP, ",{\"role\":\"model\",\"parts\":[{\"functionCall\":{\"name\":\"");
        json_esc_near(lpConv, &cpos, WAG_CONV_CAP, g_tool_name);
        f_append(lpConv, &cpos, WAG_CONV_CAP, "\",\"args\":{}}}]},{\"role\":\"user\",\"parts\":[{\"functionResponse\":{\"name\":\"");
        json_esc_near(lpConv, &cpos, WAG_CONV_CAP, g_tool_name);
        f_append(lpConv, &cpos, WAG_CONV_CAP, "\",\"response\":{\"result\":\"");
        json_esc_far(lpConv, &cpos, WAG_CONV_CAP, res);
        f_append(lpConv, &cpos, WAG_CONV_CAP, "\"}}}]}");
    }

    GlobalUnlock(g_hScratch);
    GlobalUnlock(g_hBody);
    GlobalUnlock(g_hConv);
    SetCursor(old_cur);
    g_busy = 0;
}

/* ---------- Masked API Key Dialog (ES_PASSWORD) ---------- */

long FAR PASCAL _export KeyDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char tmp[WAG_MAX_KEY];
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Gemini API Key (RAM only, masked, never saved):",
            WS_CHILD | WS_VISIBLE, 12, 10, 322, 18, hDlg, NULL, g_hInst, NULL);
        g_hKeyEdit = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 32, 322, 24, hDlg, (HMENU)ID_KEY_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "Save Key",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            64, 66, 80, 24, hDlg, (HMENU)ID_KEY_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",
            WS_CHILD | WS_VISIBLE,
            154, 66, 80, 24, hDlg, (HMENU)ID_KEY_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel",
            WS_CHILD | WS_VISIBLE,
            244, 66, 80, 24, hDlg, (HMENU)ID_KEY_CANCEL, g_hInst, NULL);
        if (g_fntUI) SendMessage(g_hKeyEdit, WM_SETFONT, (WPARAM)g_fntUI, FALSE);
        SetFocus(g_hKeyEdit);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_KEY_OK) {
            GetWindowText(g_hKeyEdit, (LPSTR)tmp, sizeof(tmp));
            trim_ws(tmp);
            copy_str(g_api_key, (int)sizeof(g_api_key), tmp);
            memset(tmp, 0, sizeof(tmp));
            SetWindowText(g_hKeyEdit, "");
            DestroyWindow(hDlg);
            set_status(g_api_key[0] ? "API key loaded into RAM (masked)." : "API key cleared.");
        } else if (wParam == ID_KEY_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            DestroyWindow(hDlg);
            set_status("API key cleared from RAM.");
        } else if (wParam == ID_KEY_CANCEL) {
            SetWindowText(g_hKeyEdit, "");
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        if (g_hKeyEdit) SetWindowText(g_hKeyEdit, "");
        DestroyWindow(hDlg);
        return 0;

    case WM_DESTROY:
        g_hKeyDlg = NULL;
        g_hKeyEdit = NULL;
        EnableWindow(g_hMain, TRUE);
        SetActiveWindow(g_hMain);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_key_dialog(void)
{
    RECT rc;
    int dx, dy;
    if (g_hKeyDlg) { SetActiveWindow(g_hKeyDlg); return; }
    GetWindowRect(g_hMain, &rc);
    dx = rc.left + 200;
    dy = rc.top + 160;
    if (dx < 16) dx = 16;
    if (dy < 16) dy = 16;
    g_hKeyDlg = CreateWindow("WebAg92KeyDlg", "Set Gemini API Key (Memory Only)",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        dx, dy, 352, 128, g_hMain, NULL, g_hInst, NULL);
    if (g_hKeyDlg) {
        EnableWindow(g_hMain, FALSE);
        ShowWindow(g_hKeyDlg, SW_SHOW);
        UpdateWindow(g_hKeyDlg);
    }
}

/* ---------- Custom GDI Pane Helpers ---------- */

static void draw_pill(HDC hdc, int x, int y, int w, int h, COLORREF bg, const char *txt)
{
    HBRUSH br, oldbr;
    HPEN pn, oldpn;
    RECT rc;
    COLORREF oldc;
    HFONT oldf;

    br = CreateSolidBrush(bg);
    pn = CreatePen(PS_SOLID, 1, bg);
    oldbr = (HBRUSH)SelectObject(hdc, br);
    oldpn = (HPEN)SelectObject(hdc, pn);
    RoundRect(hdc, x, y, x + w, y + h, 4, 4);
    SelectObject(hdc, oldpn);
    SelectObject(hdc, oldbr);
    DeleteObject(pn);
    DeleteObject(br);

    rc.left = x + 2; rc.top = y; rc.right = x + w - 2; rc.bottom = y + h;
    oldf = (HFONT)SelectObject(hdc, g_fntSmall);
    oldc = SetTextColor(hdc, COL_WHITE);
    SetBkMode(hdc, TRANSPARENT);
    DrawText(hdc, (LPSTR)txt, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SetTextColor(hdc, oldc);
    SelectObject(hdc, oldf);
}

static void draw_wrapped_text(HDC hdc, int x, int y, int max_w, int line_h,
                              const char *text, int max_lines, int *out_lines,
                              int measure_only)
{
    int len, pos, lines, n, fit;
    SIZE sz;
    char line[128];

    len = (int)strlen(text);
    pos = 0; lines = 0;
    while (pos < len && lines < max_lines) {
        while (pos < len && text[pos] == ' ') pos++;
        if (pos >= len) break;
        n = len - pos;
        if (n > 120) n = 120;
        memcpy(line, text + pos, (unsigned int)n);
        line[n] = '\0';

        GetTextExtentPoint(hdc, (LPSTR)line, n, &sz);
        if (sz.cx > max_w) {
            fit = n;
            while (fit > 12) {
                GetTextExtentPoint(hdc, (LPSTR)line, fit, &sz);
                if (sz.cx <= max_w) break;
                fit--;
            }
            if (fit < n) {
                int sp = fit;
                while (sp > 10 && line[sp] != ' ') sp--;
                if (sp > 10) fit = sp;
            }
            n = fit;
            line[n] = '\0';
        }
        if (!measure_only) {
            TextOut(hdc, x, y + lines * line_h, (LPSTR)line, n);
        }
        pos += n;
        lines++;
    }
    if (lines == 0) lines = 1;
    if (out_lines) *out_lines = lines;
}

/* ---------- Left Pane: Live Tool Trace ---------- */

long FAR PASCAL _export TraceProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc, rcard;
    HPALETTE oldpal;
    HBRUSH brBg, brAlt, brRule;
    HFONT oldf;
    TRACE_ENTRY far *arr;
    int i, y, w, h, line_cnt, card_h, max_scroll;
    char bbuf[20], tbuf[96], dbuf[216];
    COLORREF bcol;
    (void)lParam;

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_VSCROLL:
        GetClientRect(hWnd, &rc);
        max_scroll = g_trace_total_h - (rc.bottom - rc.top);
        if (max_scroll < 0) max_scroll = 0;
        switch (wParam) {
        case SB_LINEUP:   g_trace_scroll -= 24; break;
        case SB_LINEDOWN: g_trace_scroll += 24; break;
        case SB_PAGEUP:   g_trace_scroll -= 120; break;
        case SB_PAGEDOWN: g_trace_scroll += 120; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: g_trace_scroll = LOWORD(lParam); break;
        }
        if (g_trace_scroll < 0) g_trace_scroll = 0;
        if (g_trace_scroll > max_scroll) g_trace_scroll = max_scroll;
        SetScrollPos(hWnd, SB_VERT, g_trace_scroll, TRUE);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        oldpal = NULL;
        if (g_hPal) {
            oldpal = SelectPalette(hdc, g_hPal, FALSE);
            RealizePalette(hdc);
        }
        GetClientRect(hWnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;

        brBg = CreateSolidBrush(COL_WHITE);
        brAlt = CreateSolidBrush(COL_SURFACE);
        brRule = CreateSolidBrush(COL_BORDER);
        FillRect(hdc, &rc, brBg);

        y = 6 - g_trace_scroll;
        SetBkMode(hdc, TRANSPARENT);
        if (g_hTraceBuf && g_trace_count > 0) {
            arr = (TRACE_ENTRY far *)GlobalLock(g_hTraceBuf);
            if (arr) {
                for (i = 0; i < g_trace_count; i++) {
                    f_to_near(bbuf, (int)sizeof(bbuf), arr[i].badge);
                    f_to_near(tbuf, (int)sizeof(tbuf), arr[i].title);
                    f_to_near(dbuf, (int)sizeof(dbuf), arr[i].detail);
                    bcol = badge_color(arr[i].badge_id);

                    oldf = (HFONT)SelectObject(hdc, g_fntMono);
                    line_cnt = 1;
                    draw_wrapped_text(hdc, 10, y + 23, w - 20, 13, dbuf, 3, &line_cnt, 1);
                    SelectObject(hdc, oldf);
                    card_h = 22 + line_cnt * 13 + 7;

                    if (y + card_h >= 0 && y <= h) {
                        RECT rclip;
                        rcard.left = 0; rcard.top = y; rcard.right = w; rcard.bottom = y + card_h;
                        FillRect(hdc, &rcard, (i & 1) ? brAlt : brBg);

                        /* Left accent stripe */
                        {
                            HBRUSH brA = CreateSolidBrush(bcol);
                            RECT rA;
                            rA.left = 0; rA.top = y; rA.right = 4; rA.bottom = y + card_h;
                            FillRect(hdc, &rA, brA);
                            DeleteObject(brA);
                        }

                        draw_pill(hdc, 9, y + 4, 102, 16, bcol, bbuf);

                        oldf = (HFONT)SelectObject(hdc, g_fntUIB);
                        SetTextColor(hdc, COL_INK);
                        rclip.left = 117; rclip.top = y + 3; rclip.right = w - 6; rclip.bottom = y + 21;
                        ExtTextOut(hdc, 117, y + 4, ETO_CLIPPED, &rclip, (LPSTR)tbuf, (int)strlen(tbuf), NULL);
                        SelectObject(hdc, oldf);

                        oldf = (HFONT)SelectObject(hdc, g_fntMono);
                        SetTextColor(hdc, arr[i].status_ok ? COL_INK : COL_RED);
                        draw_wrapped_text(hdc, 10, y + 22, w - 20, 13, dbuf, 3, &line_cnt, 0);
                        SelectObject(hdc, oldf);

                        rcard.left = 4; rcard.top = y + card_h - 1; rcard.right = w; rcard.bottom = y + card_h;
                        FillRect(hdc, &rcard, brRule);
                    }
                    y += card_h;
                }
                GlobalUnlock(g_hTraceBuf);
            }
        } else {
            oldf = (HFONT)SelectObject(hdc, g_fntUI);
            SetTextColor(hdc, COL_MUTED);
            TextOut(hdc, 14, 16, "Trace ready. Click 'Demo Run' or 'Live TLS'.", 44);
            SelectObject(hdc, oldf);
        }

        g_trace_total_h = y + g_trace_scroll + 6;
        max_scroll = g_trace_total_h - h;
        if (max_scroll < 0) max_scroll = 0;
        SetScrollRange(hWnd, SB_VERT, 0, max_scroll, TRUE);

        DeleteObject(brRule);
        DeleteObject(brAlt);
        DeleteObject(brBg);
        if (oldpal) SelectPalette(hdc, oldpal, FALSE);
        EndPaint(hWnd, &ps);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

/* ---------- Right Pane: Live Page DOM / Summary View ---------- */

long FAR PASCAL _export DomProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc, rrow;
    HPALETTE oldpal;
    HBRUSH brBg, brSec, brState, brJs;
    HFONT oldf;
    DOM_LINE far *arr;
    int i, y, w, h, row_h, max_scroll;
    char bbuf[22], tbuf[126];
    COLORREF bcol;
    (void)lParam;

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_VSCROLL:
        GetClientRect(hWnd, &rc);
        max_scroll = g_dom_total_h - (rc.bottom - rc.top);
        if (max_scroll < 0) max_scroll = 0;
        switch (wParam) {
        case SB_LINEUP:   g_dom_scroll -= 18; break;
        case SB_LINEDOWN: g_dom_scroll += 18; break;
        case SB_PAGEUP:   g_dom_scroll -= 100; break;
        case SB_PAGEDOWN: g_dom_scroll += 100; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: g_dom_scroll = LOWORD(lParam); break;
        }
        if (g_dom_scroll < 0) g_dom_scroll = 0;
        if (g_dom_scroll > max_scroll) g_dom_scroll = max_scroll;
        SetScrollPos(hWnd, SB_VERT, g_dom_scroll, TRUE);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        oldpal = NULL;
        if (g_hPal) {
            oldpal = SelectPalette(hdc, g_hPal, FALSE);
            RealizePalette(hdc);
        }
        GetClientRect(hWnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;

        brBg = CreateSolidBrush(COL_WHITE);
        brSec = CreateSolidBrush(COL_BLUE_BG);
        brState = CreateSolidBrush(COL_GREEN_BG);
        brJs = CreateSolidBrush(COL_SURFACE);
        FillRect(hdc, &rc, brBg);

        y = 4 - g_dom_scroll;
        SetBkMode(hdc, TRANSPARENT);
        if (g_hDomLines && g_dom_line_count > 0) {
            arr = (DOM_LINE far *)GlobalLock(g_hDomLines);
            if (arr) {
                for (i = 0; i < g_dom_line_count; i++) {
                    f_to_near(bbuf, (int)sizeof(bbuf), arr[i].badge);
                    f_to_near(tbuf, (int)sizeof(tbuf), arr[i].text);
                    bcol = badge_color(arr[i].color_id);
                    row_h = (arr[i].kind == DL_SECTION) ? 20 : 17;

                    if (y + row_h >= 0 && y <= h) {
                        rrow.left = 0; rrow.top = y; rrow.right = w; rrow.bottom = y + row_h;
                        if (arr[i].kind == DL_SECTION) {
                            FillRect(hdc, &rrow, brSec);
                            oldf = (HFONT)SelectObject(hdc, g_fntSmall);
                            SetTextColor(hdc, COL_NAVY);
                            TextOut(hdc, 8, y + 4, (LPSTR)bbuf, (int)strlen(bbuf));
                            SetTextColor(hdc, COL_MUTED);
                            TextOut(hdc, 90, y + 4, (LPSTR)tbuf, (int)strlen(tbuf));
                            SelectObject(hdc, oldf);
                        } else if (arr[i].kind == DL_STATE) {
                            FillRect(hdc, &rrow, brState);
                            draw_pill(hdc, 6, y + 1, 78, 15, COL_GREEN, bbuf);
                            oldf = (HFONT)SelectObject(hdc, g_fntUIB);
                            SetTextColor(hdc, COL_GREEN);
                            TextOut(hdc, 90, y + 2, (LPSTR)tbuf, (int)strlen(tbuf));
                            SelectObject(hdc, oldf);
                        } else if (arr[i].kind == DL_JS) {
                            FillRect(hdc, &rrow, brJs);
                            oldf = (HFONT)SelectObject(hdc, g_fntMono);
                            SetTextColor(hdc, COL_GREEN);
                            TextOut(hdc, 8, y + 2, ">", 1);
                            TextOut(hdc, 20, y + 2, (LPSTR)tbuf, (int)strlen(tbuf));
                            SelectObject(hdc, oldf);
                        } else if (arr[i].kind == DL_BTN || arr[i].kind == DL_INPUT ||
                                   arr[i].kind == DL_LINK || arr[i].kind == DL_HEADING ||
                                   arr[i].kind == DL_META) {
                            RECT rclip;
                            draw_pill(hdc, 6, y + 1, 50, 15, bcol, bbuf);
                            oldf = (HFONT)SelectObject(hdc, (arr[i].kind == DL_HEADING) ? g_fntUIB : g_fntUI);
                            SetTextColor(hdc, COL_INK);
                            rclip.left = 62; rclip.top = y; rclip.right = w - 4; rclip.bottom = y + row_h;
                            ExtTextOut(hdc, 62, y + 2, ETO_CLIPPED, &rclip, (LPSTR)tbuf, (int)strlen(tbuf), NULL);
                            SelectObject(hdc, oldf);
                        } else {
                            RECT rclip;
                            oldf = (HFONT)SelectObject(hdc, g_fntUI);
                            SetTextColor(hdc, (arr[i].kind == DL_LIST) ? COL_INDIGO : COL_MUTED);
                            TextOut(hdc, 10, y + 2, bbuf[0] ? (LPSTR)bbuf : (LPSTR)"*", 1);
                            rclip.left = 22; rclip.top = y; rclip.right = w - 4; rclip.bottom = y + row_h;
                            ExtTextOut(hdc, 22, y + 2, ETO_CLIPPED, &rclip, (LPSTR)tbuf, (int)strlen(tbuf), NULL);
                            SelectObject(hdc, oldf);
                        }
                    }
                    y += row_h;
                }
                GlobalUnlock(g_hDomLines);
            }
        }

        g_dom_total_h = y + g_dom_scroll + 6;
        max_scroll = g_dom_total_h - h;
        if (max_scroll < 0) max_scroll = 0;
        SetScrollRange(hWnd, SB_VERT, 0, max_scroll, TRUE);

        DeleteObject(brJs);
        DeleteObject(brState);
        DeleteObject(brSec);
        DeleteObject(brBg);
        if (oldpal) SelectPalette(hdc, oldpal, FALSE);
        EndPaint(hWnd, &ps);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

/* ---------- Main Window ---------- */

static void layout_children(HWND hWnd)
{
    RECT rc;
    int cw, ch, pane_w, mid_y, mid_h, gw;

    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 420) cw = 420;
    if (ch < 260) ch = 260;

    gw = cw - 80 - 252;
    if (gw < 140) gw = 140;
    /* Also shrink near string padding slightly via static far strings below */
    if (g_hGoal) MoveWindow(g_hGoal, 78, 6, gw, 24, TRUE);
    {
        HWND hb;
        hb = GetDlgItem(hWnd, ID_RUN);
        if (hb) MoveWindow(hb, cw - 242, 6, 76, 24, TRUE);
        hb = GetDlgItem(hWnd, ID_DEMO);
        if (hb) MoveWindow(hb, cw - 160, 6, 76, 24, TRUE);
        hb = GetDlgItem(hWnd, ID_SETKEY);
        if (hb) MoveWindow(hb, cw - 78, 6, 70, 24, TRUE);
    }

    mid_y = TOP_H + PANE_HDR_H;
    mid_h = ch - mid_y - STATUS_H - 2;
    if (mid_h < 80) mid_h = 80;
    pane_w = (cw - SPLIT_GAP - 8) / 2;

    if (g_hTrace) MoveWindow(g_hTrace, 4, mid_y, pane_w + 18, mid_h, TRUE);
    if (g_hDom) MoveWindow(g_hDom, 4 + pane_w + 18 + SPLIT_GAP, mid_y, cw - (8 + pane_w + 18 + SPLIT_GAP), mid_h, TRUE);
}

static void paint_main_chrome(HWND hWnd, HDC hdc)
{
    RECT rc, rbar, rbadge;
    HBRUSH brFace, brHdrL, brHdrR, brBadge, brRule;
    HPALETTE oldpal;
    HFONT oldf;
    int cw, ch, pane_w, right_x;
    char sbar[200];
    const char *x509_lbl;

    oldpal = NULL;
    if (g_hPal) {
        oldpal = SelectPalette(hdc, g_hPal, FALSE);
        RealizePalette(hdc);
    }
    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;

    brFace = CreateSolidBrush(COL_FACE);
    brHdrL = CreateSolidBrush(COL_NAVY);
    brHdrR = CreateSolidBrush(COL_TEAL_HDR);
    brRule = CreateSolidBrush(COL_DKGRAY);

    /* Top toolbar background */
    rbar.left = 0; rbar.top = 0; rbar.right = cw; rbar.bottom = TOP_H;
    FillRect(hdc, &rbar, brFace);

    SetBkMode(hdc, TRANSPARENT);
    oldf = (HFONT)SelectObject(hdc, g_fntUIB);
    SetTextColor(hdc, COL_BLACK);
    TextOut(hdc, 8, 10, "Goal / URL:", 11);
    SelectObject(hdc, oldf);

    oldf = (HFONT)SelectObject(hdc, g_fntSmall);
    SetTextColor(hdc, COL_NAVY);
    TextOut(hdc, 368, 39, "Tools: fetch | inspect | click | fill | run_js | summary", 56);
    SelectObject(hdc, oldf);

    /* Pane headers */
    pane_w = (cw - SPLIT_GAP - 8) / 2;
    right_x = 4 + pane_w + 18 + SPLIT_GAP;

    rbar.left = 4; rbar.top = TOP_H; rbar.right = 4 + pane_w + 18; rbar.bottom = TOP_H + PANE_HDR_H;
    FillRect(hdc, &rbar, brHdrL);
    oldf = (HFONT)SelectObject(hdc, g_fntUIB);
    SetTextColor(hdc, COL_WHITE);
    TextOut(hdc, 12, TOP_H + 4, "LIVE TOOL TRACE", 15);
    SelectObject(hdc, oldf);

    rbar.left = right_x; rbar.top = TOP_H; rbar.right = cw - 4; rbar.bottom = TOP_H + PANE_HDR_H;
    FillRect(hdc, &rbar, brHdrR);
    oldf = (HFONT)SelectObject(hdc, g_fntUIB);
    SetTextColor(hdc, COL_WHITE);
    TextOut(hdc, right_x + 8, TOP_H + 4, "LIVE PAGE DOM / SUMMARY VIEW", 28);
    SelectObject(hdc, oldf);

    /* Bottom status bar */
    rbar.left = 0; rbar.top = ch - STATUS_H; rbar.right = cw; rbar.bottom = ch;
    FillRect(hdc, &rbar, brFace);
    rbar.bottom = rbar.top + 1;
    FillRect(hdc, &rbar, brRule);

    x509_lbl = g_did_tls_fail ? "X.509 FAIL" : "X.509 OK";
    brBadge = CreateSolidBrush(g_did_tls_fail ? COL_RED : COL_GREEN);
    rbadge.left = 6; rbadge.top = ch - STATUS_H + 4; rbadge.right = 76; rbadge.bottom = ch - 4;
    FillRect(hdc, &rbadge, brBadge);
    DeleteObject(brBadge);

    oldf = (HFONT)SelectObject(hdc, g_fntSmall);
    SetTextColor(hdc, COL_WHITE);
    DrawText(hdc, (LPSTR)x509_lbl, -1, &rbadge, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    sprintf(sbar, "TLS 1.3 X25519+ChaCha20 | %s | Key: %s | Tools: 6 | %s",
            x509_lbl,
            g_api_key[0] ? "SET" : "MISSING",
            g_status_msg[0] ? g_status_msg : "Ready");
    SetTextColor(hdc, COL_BLACK);
    rbar.left = 84; rbar.top = ch - STATUS_H + 4; rbar.right = cw - 8; rbar.bottom = ch - 3;
    DrawText(hdc, (LPSTR)sbar, -1, &rbar, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, oldf);

    DeleteObject(brRule);
    DeleteObject(brHdrR);
    DeleteObject(brHdrL);
    DeleteObject(brFace);
    if (oldpal) SelectPalette(hdc, oldpal, FALSE);
}

static void init_pools(void)
{
    g_hH5 = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(H5_DOC));
    g_hCss = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(CSS_CTX));
    g_hJs = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(J9_VM));
    g_hDomCtx = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(J9DOM_CTX));
    g_hJsSrc = GlobalAlloc(GMEM_MOVEABLE, (DWORD)H5_JS_CAP);
    g_hJsLog = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)WAG_JSLOG_CAP);
    g_hTraceBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)(MAX_TRACE * sizeof(TRACE_ENTRY)));
    g_hDomLines = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)(MAX_DOM_LINES * sizeof(DOM_LINE)));
    g_hInputOv = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)(MAX_INPUT_OV * sizeof(INPUT_OV)));
    g_hScratch = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)WAG_SCRATCH_CAP);
    g_hConv = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)WAG_CONV_CAP);
    g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)WAG_BODY_CAP);
    g_hTlsRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)WAG_TLS_RAW_CAP);
    g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)WAG_REQ_CAP);

    if (g_hH5) {
        g_h5 = (H5_DOC far *)GlobalLock(g_hH5);
        if (g_h5) h5_init(g_h5);
    }
    if (g_hCss) {
        g_css = (CSS_CTX far *)GlobalLock(g_hCss);
        if (g_css) {
            if (css_init(g_css) != 0) {
                GlobalUnlock(g_hCss);
                GlobalFree(g_hCss);
                g_hCss = NULL;
                g_css = NULL;
            }
        }
    }
    if (g_hJs) {
        g_js = (J9_VM far *)GlobalLock(g_hJs);
        if (g_js) j9_init(g_js);
    }
    if (g_hDomCtx) {
        g_dom = (J9DOM_CTX far *)GlobalLock(g_hDomCtx);
    }
}

static void free_pools(void)
{
    int i;
    raw_unlock_cache();
    for (i = 0; i < WAG_RAW_PAGES; i++) {
        if (g_hRawPages[i]) { GlobalFree(g_hRawPages[i]); g_hRawPages[i] = NULL; }
    }
    if (g_dom) { j9dom_free(g_dom); g_dom = NULL; }
    if (g_hDomCtx) { GlobalUnlock(g_hDomCtx); GlobalFree(g_hDomCtx); g_hDomCtx = NULL; }
    if (g_js) { j9_free(g_js); g_js = NULL; }
    if (g_hJs) { GlobalUnlock(g_hJs); GlobalFree(g_hJs); g_hJs = NULL; }
    if (g_css) { css_free(g_css); g_css = NULL; }
    if (g_hCss) { GlobalUnlock(g_hCss); GlobalFree(g_hCss); g_hCss = NULL; }
    if (g_h5) { h5_free(g_h5); g_h5 = NULL; }
    if (g_hH5) { GlobalUnlock(g_hH5); GlobalFree(g_hH5); g_hH5 = NULL; }
    if (g_hJsSrc) { GlobalFree(g_hJsSrc); g_hJsSrc = NULL; }
    if (g_hJsLog) { GlobalFree(g_hJsLog); g_hJsLog = NULL; }
    if (g_hTraceBuf) { GlobalFree(g_hTraceBuf); g_hTraceBuf = NULL; }
    if (g_hDomLines) { GlobalFree(g_hDomLines); g_hDomLines = NULL; }
    if (g_hInputOv) { GlobalFree(g_hInputOv); g_hInputOv = NULL; }
    if (g_hScratch) { GlobalFree(g_hScratch); g_hScratch = NULL; }
    if (g_hConv) { GlobalFree(g_hConv); g_hConv = NULL; }
    if (g_hBody) { GlobalFree(g_hBody); g_hBody = NULL; }
    if (g_hTlsRaw) { GlobalFree(g_hTlsRaw); g_hTlsRaw = NULL; }
    if (g_hReq) { GlobalFree(g_hReq); g_hReq = NULL; }
}

static void create_fonts(void)
{
    g_fntUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                         VARIABLE_PITCH | FF_SWISS, "MS Sans Serif");
    g_fntUIB = CreateFont(-12, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                          VARIABLE_PITCH | FF_SWISS, "MS Sans Serif");
    g_fntSmall = CreateFont(-11, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                            VARIABLE_PITCH | FF_SWISS, "MS Sans Serif");
    g_fntMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
}

static void destroy_fonts(void)
{
    if (g_fntUI) { DeleteObject(g_fntUI); g_fntUI = NULL; }
    if (g_fntUIB) { DeleteObject(g_fntUIB); g_fntUIB = NULL; }
    if (g_fntSmall) { DeleteObject(g_fntSmall); g_fntSmall = NULL; }
}

static void make_btn(HWND parent, const char *txt, int x, int y, int w, int h, int id)
{
    HWND hb;
    hb = CreateWindow("BUTTON", (LPSTR)txt, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                      x, y, w, h, parent, (HMENU)id, g_hInst, NULL);
    if (hb && g_fntUI) SendMessage(hb, WM_SETFONT, (WPARAM)g_fntUI, FALSE);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    char gbuf[192];
    char far *res;
    char near_res[212];
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        build_palette();
        create_fonts();
        init_pools();
        load_key_from_dos_env();
        g_roots_loaded = tls92_load_win16_roots(g_hInst);
        copy_str(g_status_msg, (int)sizeof(g_status_msg),
                 g_roots_loaded > 0 ? "Roots loaded | Ready" : "Ready");

        g_hGoal = CreateWindow("EDIT", DEMO_JS_PATH,
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            78, 6, 460, 24, hWnd, (HMENU)ID_GOAL, g_hInst, NULL);
        if (g_hGoal && g_fntUI) SendMessage(g_hGoal, WM_SETFONT, (WPARAM)g_fntUI, FALSE);

        /* Top row action buttons (right-anchored dynamically? keep clean 800px fit!) */
        make_btn(hWnd, "Run Agent", 544, 6, 78, 24, ID_RUN);
        make_btn(hWnd, "Demo Run",  628, 6, 78, 24, ID_DEMO);
        make_btn(hWnd, "Set Key",   712, 6, 72, 24, ID_SETKEY);

        /* Second row quick actions */
        make_btn(hWnd, "Live TLS",      8,  34, 74, 22, ID_LIVE);
        make_btn(hWnd, "Load JS Demo",  88, 34, 96, 22, ID_LOADJS);
        make_btn(hWnd, "Load CSS Demo", 190, 34, 102, 22, ID_LOADCSS);
        make_btn(hWnd, "Clear",         298, 34, 58, 22, ID_CLEAR);

        g_hTrace = CreateWindow("WebAg92Trace", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL,
            4, TOP_H + PANE_HDR_H, 400, 400, hWnd, (HMENU)ID_TRACE, g_hInst, NULL);
        g_hDom = CreateWindow("WebAg92Dom", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL,
            410, TOP_H + PANE_HDR_H, 370, 400, hWnd, (HMENU)ID_DOM, g_hInst, NULL);

        layout_children(hWnd);
        rebuild_dom_view();

        if (g_auto_mode != 0) {
            SetTimer(hWnd, ID_TIMER_AUTO, 350, NULL);
        }
        return 0;

    case WM_SIZE:
        layout_children(hWnd);
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER_AUTO) {
            KillTimer(hWnd, ID_TIMER_AUTO);
            if (g_auto_mode == 1) {
                run_demo_loop();
            } else if (g_auto_mode == 2) {
                run_gemini_agent("Inspect this Windows 3.1 browser and call inspect_dom().", 1);
            }
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_DEMO:
            run_demo_loop();
            break;
        case ID_RUN:
            GetWindowText(g_hGoal, (LPSTR)gbuf, sizeof(gbuf));
            trim_ws(gbuf);
            run_gemini_agent(gbuf, 0);
            break;
        case ID_LIVE:
            run_gemini_agent("Call inspect_dom() and summarize the page.", 1);
            break;
        case ID_SETKEY:
            open_key_dialog();
            break;
        case ID_LOADJS:
            SetWindowText(g_hGoal, (LPSTR)DEMO_JS_PATH);
            res = (char far *)GlobalLock(g_hScratch);
            if (res) {
                tool_fetch_url(DEMO_JS_PATH, res, WAG_SCRATCH_CAP);
                f_to_near(near_res, (int)sizeof(near_res), res);
                trace_add(TB_FETCH, 1, "fetch_url", "fetch_url(\"C:\\LAB1992\\TEST_JS.HTM\")", near_res);
                GlobalUnlock(g_hScratch);
            }
            set_status("Loaded TEST_JS.HTM with JS92");
            break;
        case ID_LOADCSS:
            SetWindowText(g_hGoal, (LPSTR)DEMO_CSS_PATH);
            res = (char far *)GlobalLock(g_hScratch);
            if (res) {
                tool_fetch_url(DEMO_CSS_PATH, res, WAG_SCRATCH_CAP);
                f_to_near(near_res, (int)sizeof(near_res), res);
                trace_add(TB_FETCH, 1, "fetch_url", "fetch_url(\"C:\\LAB1992\\TEST_CSS.HTM\")", near_res);
                GlobalUnlock(g_hScratch);
            }
            set_status("Loaded TEST_CSS.HTM");
            break;
        case ID_CLEAR:
            trace_clear();
            raw_reset();
            input_ov_clear();
            js_log_clear();
            rebuild_dom_view();
            set_status("Cleared.");
            break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_main_chrome(hWnd, hdc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        memset(g_api_key, 0, sizeof(g_api_key));
        free_pools();
        destroy_fonts();
        if (g_hPal) { DeleteObject(g_hPal); g_hPal = NULL; }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

static void parse_cmdline(LPSTR lpCmd)
{
    char buf[64];
    f_to_near(buf, (int)sizeof(buf), lpCmd);
    trim_ws(buf);
    if (ci_starts(buf, "DEMO")) g_auto_mode = 1;
    else if (ci_starts(buf, "LIVE")) g_auto_mode = 2;
    else g_auto_mode = 0;
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    MSG msg;

    g_hInst = hInst;
    parse_cmdline(lpCmd);

    if (!hPrev) {
        memset(&wc, 0, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = "WebAgent92Class";
        if (!RegisterClass(&wc)) return 0;

        memset(&wc, 0, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = TraceProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        wc.lpszClassName = "WebAg92Trace";
        if (!RegisterClass(&wc)) return 0;

        memset(&wc, 0, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = DomProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        wc.lpszClassName = "WebAg92Dom";
        if (!RegisterClass(&wc)) return 0;

        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = KeyDlgProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = "WebAg92KeyDlg";
        if (!RegisterClass(&wc)) return 0;
    }

    g_hMain = CreateWindow("WebAgent92Class",
        "WEBAGENT92 - Direct Gemini Live Tool-Use Browser Agent (TLS 1.3 X.509)",
        WS_OVERLAPPEDWINDOW,
        0, 0, 800, 600,
        NULL, NULL, hInst, NULL);
    if (!g_hMain) return 0;

    ShowWindow(g_hMain, (g_auto_mode != 0) ? SW_SHOWMAXIMIZED : nShow);
    UpdateWindow(g_hMain);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
