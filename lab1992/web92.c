/*
 * web92.c - Windows 3.1 Future Edition Native HTTPS (TLS 1.3), HTTP/1.1,
 *           and HTML5 + CSS3 Web Browser.
 *
 * Connects DIRECTLY over NE2000 ISA Ethernet + net92 TCP/IP + tls92 TLS 1.3.
 * Renders HTML5 DOM + CSS3 cascade/variables/box/flex/table via HTML5_92 + CSS92.
 * Pure ANSI C89 / Microsoft C 6.0 (-AM).
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"
#include "html5_92.h"
#include "css92.h"
#include "png92.h"
#include "js92.h"
#include "js92dom.h"

/* Control IDs */
#define ID_BACK        100
#define ID_URL         101
#define ID_GO          102
#define ID_GOOGLE      103
#define ID_MSFT        104
#define ID_CHATGPT     105
#define ID_EXAMPLE     106
#define ID_DOC         107
#define ID_AI_SIMPLIFY 108
#define ID_JS_TOGGLE   109
#define ID_CON_TOGGLE  110
#define ID_CON_EDIT    111
#define ID_TIMER_NAV   201
#define ID_TIMER_JS    202
#define ID_KEY_EDIT    301
#define ID_KEY_OK      302
#define ID_KEY_CLR     303
#define ID_KEY_CANCEL  304

/* JS Console drawer limit (far memory) */
#define WEB_CON_CAP    4096U
#define CON_H          110

/* AI Simplify (Gemini direct TLS 1.3) */
#define WEB_GEM_HOST   "generativelanguage.googleapis.com"
#define WEB_GEM_PORT   443U
#define WEB_GEM_PATH   "/v1beta/models/gemini-3.8-flash:generateContent"
#define WEB_MAX_KEY    160
#define WEB_AI_SRC_CAP 3200U
#define WEB_AI_REQ_CAP 6144U
#define WEB_AI_RAW_CAP 24576U
#define WEB_AI_OUT_CAP 20480U

/* Network and HTTP limits */
#define IO_BUF_CAP       512U
#define HLINE_CAP        512U
#define MAX_REDIRECTS    3
#define MAX_HISTORY      8
#define TCP_TIMEOUT_MS   10000U
#define TLS_TIMEOUT_MS   15000U
#define RECV_TIMEOUT_MS  12000U
#define BODY_TIMEOUT_MS  8000U

/* Paged far raw HTML storage: 6 x 32 KB = 192 KB (no huge pointers needed) */
#define MAX_RAW_PAGES    6
#define RAW_PAGE_SIZE    32768U
#define RAW_MAX_BYTES    ((unsigned long)MAX_RAW_PAGES * (unsigned long)RAW_PAGE_SIZE)

/* Link pool limits (far memory) */
#define MAX_LINKS        512U
#define HREF_POOL_CAP    32768U

/* Chrome constants */
#define TOOLBAR_H        32
#define STATUS_H         24
#define HIST_URL_CAP     256

/* Static UI chrome colors */
#define COL_WHITE        RGB(255, 255, 255)
#define COL_FACE         RGB(192, 192, 192)
#define COL_DKGRAY       RGB(128, 128, 128)
#define COL_BLACK        RGB(0, 0, 0)
#define COL_TLS_GREEN    RGB(0, 128, 0)
#define COL_HTTP_AMBER   RGB(128, 128, 0)
#define COL_ERR_RED      RGB(128, 0, 0)
#define COL_RULE         RGB(128, 128, 128)

/* Buffered transport stream */
typedef struct {
    int is_tls;
    NET92_TCP tcp;
    TLS92_CTX *tls;
    unsigned int pos;
    unsigned int len;
    int eof;
    int err;
} WEB_STREAM;

/* HTTP parsed response metadata */
typedef struct {
    int status;
    int is_chunked;
    int has_content_len;
    unsigned long content_len;
    char location[256];
    char content_type[80];
    char content_enc[32];
    char server[64];
} HTTP_RESP;

/* Global UI handles and fonts */
static HINSTANCE g_hInst = NULL;
static HWND g_hMain = NULL;
static HWND g_hBack = NULL;
static HWND g_hUrl = NULL;
static HWND g_hDoc = NULL;
static HWND g_hJsBtn = NULL;
static HWND g_hConBtn = NULL;
static HWND g_hCon = NULL;
static HWND g_hKeyDlg = NULL;
static HWND g_hKeyEdit = NULL;

static HFONT g_fonts[CSS_FONT_COUNT];
static HPALETTE g_hPal = NULL;
static int g_is_pal_dev = 0;

/* Paged far raw buffer (192 KB) */
static HGLOBAL g_raw_pages[MAX_RAW_PAGES];
static int g_raw_locked_idx = -1;
static unsigned char far *g_raw_locked_ptr = NULL;
static unsigned long g_raw_len = 0UL;
static int g_raw_truncated = 0;

/* Far HTML5 DOM + CSS3 engine contexts */
static HGLOBAL g_hH5Doc = NULL;
static HGLOBAL g_hCssCtx = NULL;
static H5_DOC far *g_h5 = NULL;
static CSS_CTX far *g_css = NULL;
static HDC g_lay_hdc = NULL;

/* Remote / local inline PNG images (far memory, zero DGROUP arrays) */
#define WEB_MAX_IMGS     2
#define WEB_MAX_IMG_PAGE 120000UL

typedef struct {
    char url[256];
    int  req_w;
    int  req_h;
    int  loaded;
    int  cert_ok;
    unsigned long raw_bytes;
    PNG92_IMG img;
} WEB_IMG_SLOT;

static HGLOBAL g_hImgs = NULL;
static int g_img_count = 0;
static int g_img_ok_count = 0;
static unsigned long g_img_bytes_total = 0UL;
static char g_form_action[128];
static char g_form_qname[24];
static char g_form_qval[96];

/* Far link & history pools */
static HGLOBAL g_hHrefs = NULL;
static HGLOBAL g_hLinkOffs = NULL;
static HGLOBAL g_hHist = NULL;

static unsigned int g_href_used = 0U;
static unsigned int g_link_count = 0U;
static long g_doc_height = 0L;
static long g_scroll_y = 0L;
static int g_last_layout_w = 0;

/* Compact near buffers */
static unsigned char g_io[IO_BUF_CAP];
static char g_hline[HLINE_CAP];
static char g_status[160];
static char g_hover_url[160];
static char g_cur_url[224];
static char g_startup_url[192];
static char g_base_scheme[8];
static char g_base_host[96];
static unsigned int g_base_port = 443U;
static char g_base_path[160];
static char g_local_dir[128];
static char g_title[96];
static char g_ctype[64];
static char g_cenc[32];
static char g_server[48];
static char g_last_err[128];
static unsigned char g_peer_ip[4];
static unsigned int g_peer_port = 0U;
static int g_http_status = 0;
static int g_is_tls_page = 0;
static int g_is_local_file = 0;
static int g_tls_cipher = 0;
static int g_tls_cert_ok = 0;
static int g_roots_loaded = 0;
static int g_ai_page = 0;
static char g_api_key[WEB_MAX_KEY];
static int g_redirects = 0;
static int g_is_welcome = 1;
static int g_is_error_page = 0;
static int g_busy = 0;
static int g_hist_count = 0;
static int g_hist_pos = -1;
static int g_render_ok = 0;

/* Far JS92 engine, DOM bridge, script & console buffers */
static HGLOBAL g_hJsVm = NULL;
static HGLOBAL g_hJsDom = NULL;
static HGLOBAL g_hJsSrc = NULL;
static HGLOBAL g_hConBuf = NULL;
static J9_VM far *g_js = NULL;
static J9DOM_CTX far *g_dom = NULL;
static unsigned int g_con_used = 0U;
static int g_con_open = 0;
static int g_js_user_mode = -1; /* -1=auto(local ON), 0=OFF, 1=ON */
static int g_js_active = 0;
static int g_js_loaded = 0;
static int g_js_ok = 0;
static int g_js_scripts = 0;
static unsigned int g_js_bytes = 0U;
static unsigned long g_js_steps = 0UL;
static int g_js_clicks = 0;
static int g_js_dirty = 0;
static int g_js_title_dirty = 0;
static int g_js_in_tick = 0;
static int g_auto_jsclick = 0;
static int g_auto_con = 0;
static char g_js_err[96];
static char g_js_last_log[128];

static const char far g_welcome_html[] =
    "<!DOCTYPE html><html><head><title>Web92</title><style>"
    ":root{--a:#1d4ed8;--d:#1e3a8a;}"
    "body{background:#e2e8f0;color:#0f172a;font-size:13px;}"
    "header{background:var(--d);color:#fff;padding:8px 12px;margin-bottom:8px;display:flex;justify-content:space-between;}"
    ".cards{display:flex;gap:8px;margin-bottom:8px;}"
    ".card{background:#fff;border:1px solid #cbd5e1;border-radius:6px;padding:8px;}"
    "a{color:var(--a);}"
    "</style></head><body>"
    "<header><b>Web92 &mdash; Windows 3.1 Future Edition</b><span>HTML5 + CSS3 + TLS 1.3</span></header>"
    "<div class=\"cards\">"
    "<div class=\"card\"><h3>Quick Links</h3><ul>"
    "<li><a href=\"https://www.google.com/\">Google</a></li>"
    "<li><a href=\"https://www.microsoft.com/en-us/\">Microsoft</a></li>"
    "<li><a href=\"https://chatgpt.com/\">ChatGPT</a></li>"
    "<li><a href=\"https://example.com/\">Example</a></li>"
    "<li><a href=\"file://C:\\LAB1992\\TEST_CSS.HTM\">CSS3 Showcase</a></li>"
    "</ul></div>"
    "<div class=\"card\"><h3>Stack</h3>"
    "<p><b>TLS 1.3</b> + X.509 v3 via <code>tls92</code> (NE2000 <code>0x300</code>)</p>"
    "<p><mark>HTML5_92 + CSS92</mark> far-memory engine with 256-color palette.</p>"
    "<p><small>Use Up/Down/PgUp/PgDn to scroll. Open local <code>C:\\...HTM</code> or any URL.</small></p>"
    "</div></div></body></html>";

/* ---------- Small string & memory helpers ---------- */

static int ci_eq_char(char a, char b)
{
    if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
    if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
    return a == b;
}

static int ci_starts_with(const char *s, const char *prefix)
{
    int i;
    for (i = 0; prefix[i]; i++) {
        if (!s[i] || !ci_eq_char(s[i], prefix[i])) return 0;
    }
    return 1;
}

static int ci_equals(const char *a, const char *b)
{
    int i;
    for (i = 0; a[i] || b[i]; i++) {
        if (!ci_eq_char(a[i], b[i])) return 0;
    }
    return 1;
}

static int ci_contains(const char *hay, const char *needle)
{
    int i;
    if (!needle[0]) return 1;
    for (i = 0; hay[i]; i++) {
        if (ci_starts_with(hay + i, needle)) return 1;
    }
    return 0;
}

static void copy_str(char *dst, int max_len, const char *src)
{
    int i;
    if (max_len <= 0) return;
    i = 0;
    while (src && src[i] && i < max_len - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void trim_ws(char *s)
{
    int len;
    int start;
    int i;

    len = (int)strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    start = 0;
    while (s[start] == ' ' || s[start] == '\t' ||
           s[start] == '\r' || s[start] == '\n') {
        start++;
    }
    if (start > 0) {
        for (i = 0; s[start + i]; i++) s[i] = s[start + i];
        s[i] = '\0';
    }
}

static unsigned long parse_ulong(const char *s)
{
    unsigned long v;
    v = 0UL;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        v = v * 10UL + (unsigned long)(*s - '0');
        s++;
    }
    return v;
}

static int parse_hex_ulong(const char *s, unsigned long *out_val)
{
    unsigned long v;
    int digits;
    char c;

    v = 0UL;
    digits = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s) {
        c = *s;
        if (c >= '0' && c <= '9') {
            v = (v << 4) + (unsigned long)(c - '0');
            digits++;
        } else if (c >= 'a' && c <= 'f') {
            v = (v << 4) + (unsigned long)(c - 'a' + 10);
            digits++;
        } else if (c >= 'A' && c <= 'F') {
            v = (v << 4) + (unsigned long)(c - 'A' + 10);
            digits++;
        } else {
            break;
        }
        s++;
    }
    if (digits == 0) return 0;
    *out_val = v;
    return 1;
}

static void fcopy_to_near(char *dst, const char far *src, unsigned int len)
{
    unsigned int i;
    for (i = 0U; i < len; i++) dst[i] = src[i];
}

static void fcopy_str_to_near(char *dst, int max_len, const char far *src)
{
    int i;
    if (max_len <= 0) return;
    i = 0;
    while (src && src[i] && i < max_len - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void ncopy_to_far(char far *dst, const char *src, unsigned int len)
{
    unsigned int i;
    for (i = 0U; i < len; i++) dst[i] = src[i];
}

static void fzero(void far *ptr, unsigned int len)
{
    unsigned char far *p;
    unsigned int i;
    p = (unsigned char far *)ptr;
    for (i = 0U; i < len; i++) p[i] = 0;
}

/* ---------- Paged far raw HTML buffer (192 KB) ---------- */

static void raw_unlock_cache(void)
{
    if (g_raw_locked_idx >= 0 && g_raw_pages[g_raw_locked_idx]) {
        GlobalUnlock(g_raw_pages[g_raw_locked_idx]);
    }
    g_raw_locked_idx = -1;
    g_raw_locked_ptr = NULL;
}

static unsigned char far *raw_get_page(int idx, int allow_alloc)
{
    if (idx < 0 || idx >= MAX_RAW_PAGES) return NULL;
    if (g_raw_locked_idx == idx && g_raw_locked_ptr) return g_raw_locked_ptr;
    raw_unlock_cache();
    if (!g_raw_pages[idx]) {
        if (!allow_alloc) return NULL;
        g_raw_pages[idx] = GlobalAlloc(GMEM_MOVEABLE, (DWORD)RAW_PAGE_SIZE);
        if (!g_raw_pages[idx]) return NULL;
    }
    g_raw_locked_ptr = (unsigned char far *)GlobalLock(g_raw_pages[idx]);
    if (!g_raw_locked_ptr) return NULL;
    g_raw_locked_idx = idx;
    return g_raw_locked_ptr;
}

static void raw_reset(void)
{
    raw_unlock_cache();
    g_raw_len = 0UL;
    g_raw_truncated = 0;
}

static void raw_free_all(void)
{
    int i;
    raw_unlock_cache();
    for (i = 0; i < MAX_RAW_PAGES; i++) {
        if (g_raw_pages[i]) {
            GlobalFree(g_raw_pages[i]);
            g_raw_pages[i] = NULL;
        }
    }
    g_raw_len = 0UL;
    g_raw_truncated = 0;
}

static int raw_append_byte(unsigned char b)
{
    int page_idx;
    unsigned int off;
    unsigned char far *p;

    if (g_raw_len >= RAW_MAX_BYTES) {
        g_raw_truncated = 1;
        return 0;
    }
    page_idx = (int)(g_raw_len >> 15);
    off = (unsigned int)(g_raw_len & 0x7FFFUL);
    p = raw_get_page(page_idx, 1);
    if (!p) {
        g_raw_truncated = 1;
        return 0;
    }
    p[off] = b;
    g_raw_len++;
    return 1;
}

static unsigned char raw_byte_at(unsigned long pos)
{
    int page_idx;
    unsigned int off;
    unsigned char far *p;

    if (pos >= g_raw_len) return 0;
    page_idx = (int)(pos >> 15);
    off = (unsigned int)(pos & 0x7FFFUL);
    p = raw_get_page(page_idx, 0);
    if (!p) return 0;
    return p[off];
}

static unsigned char FAR web_read_raw_cb(unsigned long pos)
{
    return raw_byte_at(pos);
}

static void raw_load_static_far(const char far *s)
{
    unsigned int i;
    raw_reset();
    for (i = 0U; s[i]; i++) {
        if (!raw_append_byte((unsigned char)s[i])) break;
    }
    raw_unlock_cache();
}

static void raw_load_static(const char *s)
{
    raw_load_static_far((const char far *)s);
}

/* ---------- Status bar, history, diagnostics ---------- */

static void set_status(const char *msg)
{
    RECT rc;
    copy_str(g_status, (int)sizeof(g_status), msg);
    if (g_hMain) {
        GetClientRect(g_hMain, &rc);
        rc.top = rc.bottom - STATUS_H;
        InvalidateRect(g_hMain, &rc, FALSE);
        UpdateWindow(g_hMain);
    }
}

static void format_default_status(void)
{
    char buf[192];
    unsigned int nodes;
    unsigned int rules;
    unsigned int boxes;

    nodes = g_h5 ? g_h5->node_count : 0U;
    rules = g_css ? g_css->rule_count : 0U;
    boxes = g_css ? g_css->box_count : 0U;

    if (g_is_welcome) {
        if (g_roots_loaded > 0) {
            sprintf(buf, "Ready | TLS 1.3 X.509 OK (%d CAs) | HTML5+CSS3", g_roots_loaded);
        } else {
            copy_str(buf, (int)sizeof(buf), "Ready | TLS 1.3 | HTML5+CSS3");
        }
        set_status(buf);
        return;
    }
    if (g_is_error_page) {
        sprintf(buf, "Error | %.120s", g_last_err);
        set_status(buf);
        return;
    }
    if (g_is_local_file) {
        if (g_js_active && g_js_scripts > 0) {
            sprintf(buf, "Local | %lu B | DOM %u CSS %u | JS %s (%lu st)",
                    g_raw_len, nodes, rules, g_js_ok ? "OK" : "ERR", g_js_steps);
        } else {
            sprintf(buf, "Local | %lu B | DOM %u | CSS %u | Box %u",
                    g_raw_len, nodes, rules, boxes);
        }
        set_status(buf);
        return;
    }
    if (g_is_tls_page) {
        if (g_tls_cert_ok) {
            sprintf(buf, "%sTLS 1.3 X.509 OK | HTTP %d | %lu B%s | DOM %u CSS %u",
                    g_ai_page ? "AI | " : "",
                    g_http_status, g_raw_len, g_raw_truncated ? "+" : "",
                    nodes, rules);
        } else {
            sprintf(buf, "%sTLS 1.3 (0x%04X) | HTTP %d | %lu B%s | DOM %u CSS %u",
                    g_ai_page ? "AI | " : "",
                    g_tls_cipher ? g_tls_cipher : 0x1303,
                    g_http_status, g_raw_len, g_raw_truncated ? "+" : "",
                    nodes, rules);
        }
    } else {
        sprintf(buf, "HTTP/1.1 | HTTP %d | %lu B%s | DOM %u CSS %u",
                g_http_status, g_raw_len, g_raw_truncated ? "+" : "",
                nodes, rules);
    }
    set_status(buf);
}

static void hist_push(const char *url)
{
    char far *hp;
    char prev[HIST_URL_CAP];

    if (!g_hHist || !url || !url[0]) return;
    hp = (char far *)GlobalLock(g_hHist);
    if (!hp) return;

    if (g_hist_pos >= 0 && g_hist_pos < g_hist_count) {
        fcopy_to_near(prev, hp + (unsigned int)(g_hist_pos * HIST_URL_CAP), HIST_URL_CAP);
        prev[HIST_URL_CAP - 1] = '\0';
        if (strcmp(prev, url) == 0) {
            GlobalUnlock(g_hHist);
            return;
        }
    }

    if (g_hist_pos + 1 < MAX_HISTORY) {
        g_hist_pos++;
    } else {
        int i;
        for (i = 0; i < MAX_HISTORY - 1; i++) {
            fcopy_to_near(prev, hp + (unsigned int)((i + 1) * HIST_URL_CAP), HIST_URL_CAP);
            ncopy_to_far(hp + (unsigned int)(i * HIST_URL_CAP), prev, HIST_URL_CAP);
        }
        g_hist_pos = MAX_HISTORY - 1;
    }
    fzero(hp + (unsigned int)(g_hist_pos * HIST_URL_CAP), HIST_URL_CAP);
    ncopy_to_far(hp + (unsigned int)(g_hist_pos * HIST_URL_CAP), url,
                 (unsigned int)(strlen(url) < (HIST_URL_CAP - 1) ? strlen(url) : (HIST_URL_CAP - 1)));
    g_hist_count = g_hist_pos + 1;
    GlobalUnlock(g_hHist);
    if (g_hBack) EnableWindow(g_hBack, (g_hist_pos > 0));
}

static int hist_get_prev(char *out_url, int max_len)
{
    char far *hp;
    char tmp[HIST_URL_CAP];

    if (!g_hHist || g_hist_pos <= 0) return 0;
    hp = (char far *)GlobalLock(g_hHist);
    if (!hp) return 0;
    g_hist_pos--;
    fcopy_to_near(tmp, hp + (unsigned int)(g_hist_pos * HIST_URL_CAP), HIST_URL_CAP);
    tmp[HIST_URL_CAP - 1] = '\0';
    GlobalUnlock(g_hHist);
    copy_str(out_url, max_len, tmp);
    if (g_hBack) EnableWindow(g_hBack, (g_hist_pos > 0));
    return 1;
}

static void write_diag_log(const char *req_url)
{
    FILE *fp;
    fp = fopen("C:\\LOGS\\WEB92.LOG", "w");
    if (!fp) return;
    fprintf(fp, "REQ_URL=%s\n", req_url ? req_url : "");
    fprintf(fp, "FINAL_URL=%s\n", g_cur_url);
    fprintf(fp, "TRANSPORT=%s\n", g_is_local_file ? "FILE" : (g_is_tls_page ? "TLS13" : "HTTP"));
    fprintf(fp, "CIPHER=0x%04X\n", g_tls_cipher);
    fprintf(fp, "X509_OK=%d\n", g_tls_cert_ok);
    fprintf(fp, "CERT_VERIFIED=%d\n", g_tls_cert_ok);
    fprintf(fp, "ROOTS=%d\n", g_roots_loaded);
    fprintf(fp, "IP=%u.%u.%u.%u\n", g_peer_ip[0], g_peer_ip[1], g_peer_ip[2], g_peer_ip[3]);
    fprintf(fp, "PORT=%u\n", g_peer_port);
    fprintf(fp, "HTTP_STATUS=%d\n", g_http_status);
    fprintf(fp, "BYTES=%lu\n", g_raw_len);
    fprintf(fp, "TRUNCATED=%d\n", g_raw_truncated);
    fprintf(fp, "REDIRECTS=%d\n", g_redirects);
    fprintf(fp, "CONTENT_TYPE=%s\n", g_ctype);
    fprintf(fp, "CONTENT_ENC=%s\n", g_cenc);
    fprintf(fp, "SERVER=%s\n", g_server);
    fprintf(fp, "TITLE=%s\n", g_title);
    fprintf(fp, "ENGINE=HTML5_CSS92\n");
    fprintf(fp, "HTML5_NODES=%u\n", g_h5 ? g_h5->node_count : 0U);
    fprintf(fp, "CSS_BYTES=%u\n", g_h5 ? g_h5->css_used : 0U);
    fprintf(fp, "CSS_STYLES=%d\n", g_h5 ? g_h5->css_style_blocks : 0);
    fprintf(fp, "CSS_RULES=%u\n", g_css ? g_css->rule_count : 0U);
    fprintf(fp, "CSS_VARS=%u\n", g_css ? g_css->var_count : 0U);
    fprintf(fp, "CSS_BOXES=%u\n", g_css ? g_css->box_count : 0U);
    fprintf(fp, "CSS_SPANS=%u\n", g_css ? g_css->span_count : 0U);
    fprintf(fp, "CSS_PAL_COLS=%u\n", g_css ? g_css->pal_col_count : 0U);
    fprintf(fp, "SPANS=%u\n", g_css ? g_css->span_count : 0U);
    fprintf(fp, "LINKS=%u\n", g_link_count);
    fprintf(fp, "IMG_TOTAL=%d\n", g_img_count);
    fprintf(fp, "IMG_OK=%d\n", g_img_ok_count);
    fprintf(fp, "IMG_BYTES=%lu\n", g_img_bytes_total);
    if (g_hImgs && g_img_count > 0) {
        WEB_IMG_SLOT far *isl;
        isl = (WEB_IMG_SLOT far *)GlobalLock(g_hImgs);
        if (isl) {
            fprintf(fp, "IMG0_SIZE=%ux%u\n", isl[0].img.width, isl[0].img.height);
            fprintf(fp, "IMG0_X509=%d\n", isl[0].cert_ok);
            GlobalUnlock(g_hImgs);
        }
    }
    fprintf(fp, "RENDER_OK=%d\n", g_render_ok);
    fprintf(fp, "JS_ACTIVE=%d\n", g_js_active);
    fprintf(fp, "JS_SCRIPTS=%d\n", g_js_scripts);
    fprintf(fp, "JS_BYTES=%u\n", g_js_bytes);
    fprintf(fp, "JS_OK=%d\n", g_js_ok);
    fprintf(fp, "JS_STEPS=%lu\n", g_js_steps);
    fprintf(fp, "JS_CLICKS=%d\n", g_js_clicks);
    fprintf(fp, "JS_LOG=%s\n", g_js_last_log);
    fprintf(fp, "JS_ERR=%s\n", g_js_err);
    fprintf(fp, "ERR=%s\n", g_last_err);
    fclose(fp);
}

/* ---------- URL & local file path helpers ---------- */

static int is_alpha(char c)
{
    return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'));
}

static int is_local_file_url(const char *raw_url, char *out_path, int out_max)
{
    const char *p;
    int i;

    p = raw_url;
    if (ci_starts_with(p, "file:///")) {
        p += 8;
    } else if (ci_starts_with(p, "file://")) {
        p += 7;
    } else if (!(is_alpha(p[0]) && p[1] == ':' && (p[2] == '\\' || p[2] == '/'))) {
        return 0;
    }
    i = 0;
    while (p[i] && p[i] != '#' && p[i] != '?' && i < out_max - 1) {
        out_path[i] = (p[i] == '/') ? '\\' : p[i];
        i++;
    }
    out_path[i] = '\0';
    return (i >= 3);
}

static int load_local_file(const char *dos_path)
{
    FILE *fp;
    int n;
    int i;
    int slash;

    raw_reset();
    fp = fopen(dos_path, "rb");
    if (!fp) {
        sprintf(g_last_err, "Cannot open local file: %.80s", dos_path);
        return -1;
    }
    while ((n = (int)fread(g_io, 1U, IO_BUF_CAP, fp)) > 0) {
        for (i = 0; i < n; i++) {
            if (!raw_append_byte(g_io[i])) {
                n = 0;
                break;
            }
        }
        if (n == 0) break;
    }
    fclose(fp);
    raw_unlock_cache();

    g_http_status = 200;
    g_is_tls_page = 0;
    g_is_local_file = 1;
    g_tls_cert_ok = 0;
    g_tls_cipher = 0;
    g_ai_page = 0;
    g_redirects = 0;
    g_peer_ip[0] = g_peer_ip[1] = g_peer_ip[2] = g_peer_ip[3] = 0;
    g_peer_port = 0U;
    g_cenc[0] = '\0';
    g_server[0] = '\0';
    g_last_err[0] = '\0';
    if (ci_contains(dos_path, ".txt") || ci_contains(dos_path, ".log") ||
        ci_contains(dos_path, ".json")) {
        copy_str(g_ctype, (int)sizeof(g_ctype), "text/plain");
    } else {
        copy_str(g_ctype, (int)sizeof(g_ctype), "text/html");
    }
    copy_str(g_cur_url, (int)sizeof(g_cur_url), dos_path);
    copy_str(g_local_dir, (int)sizeof(g_local_dir), dos_path);
    slash = -1;
    for (i = 0; g_local_dir[i]; i++) {
        if (g_local_dir[i] == '\\') slash = i;
    }
    if (slash >= 0) g_local_dir[slash + 1] = '\0';
    if (g_hUrl) SetWindowText(g_hUrl, (LPSTR)dos_path);
    return 0;
}

static int looks_like_ipv4_host(const char *host)
{
    int dots;
    int i;
    dots = 0;
    for (i = 0; host[i]; i++) {
        if (host[i] == '.') dots++;
        else if (host[i] < '0' || host[i] > '9') return 0;
    }
    return dots == 3;
}

static int parse_url(const char *raw_url,
                     char *scheme, int scheme_max,
                     char *host, int host_max,
                     unsigned int *out_port,
                     char *path, int path_max)
{
    char tmp[256];
    const char *p;
    int has_scheme;
    int i;
    unsigned int port;

    if (!raw_url || !raw_url[0]) return 0;
    copy_str(tmp, (int)sizeof(tmp), raw_url);
    trim_ws(tmp);
    if (!tmp[0]) return 0;

    p = tmp;
    has_scheme = 0;
    if (ci_starts_with(p, "https://")) {
        copy_str(scheme, scheme_max, "https");
        p += 8;
        has_scheme = 1;
    } else if (ci_starts_with(p, "http://")) {
        copy_str(scheme, scheme_max, "http");
        p += 7;
        has_scheme = 1;
    } else if (strstr(p, "://")) {
        return -1;
    }

    i = 0;
    while (*p && *p != '/' && *p != ':' && *p != '?' && *p != '#' &&
           *p != ' ' && i < host_max - 1) {
        host[i++] = *p++;
    }
    host[i] = '\0';
    if (i == 0) return 0;

    if (!has_scheme) {
        if (looks_like_ipv4_host(host) || ci_equals(host, "localhost")) {
            copy_str(scheme, scheme_max, "http");
        } else {
            copy_str(scheme, scheme_max, "https");
        }
    }

    port = ci_equals(scheme, "https") ? 443U : 80U;
    if (*p == ':') {
        p++;
        port = 0U;
        while (*p >= '0' && *p <= '9') {
            port = port * 10U + (unsigned int)(*p - '0');
            p++;
        }
        if (port == 0U) port = ci_equals(scheme, "https") ? 443U : 80U;
    }
    *out_port = port;

    i = 0;
    if (*p == '/') {
        while (*p && *p != '#' && *p != ' ' && i < path_max - 1) path[i++] = *p++;
        path[i] = '\0';
    } else if (*p == '?') {
        if (i < path_max - 1) path[i++] = '/';
        while (*p && *p != '#' && *p != ' ' && i < path_max - 1) path[i++] = *p++;
        path[i] = '\0';
    } else {
        path[0] = '/';
        path[1] = '\0';
    }
    return 1;
}

static void format_full_url(char *out, int out_max,
                            const char *scheme, const char *host,
                            unsigned int port, const char *path)
{
    int def_port;
    def_port = ci_equals(scheme, "https") ? 443 : 80;
    if ((int)port == def_port) {
        sprintf(out, "%s://%.90s%.140s", scheme, host, path);
    } else {
        sprintf(out, "%s://%.80s:%u%.140s", scheme, host, port, path);
    }
    out[out_max - 1] = '\0';
}

static int resolve_url(const char *rel, char *out_url, int out_max)
{
    char tmp[256];
    char dir[192];
    char prefix[128];
    int i;
    int slash;
    int def_port;

    if (!rel || !rel[0]) return 0;
    copy_str(tmp, (int)sizeof(tmp), rel);
    trim_ws(tmp);
    if (!tmp[0]) return 0;

    if (tmp[0] == '#' ||
        ci_starts_with(tmp, "javascript:") ||
        ci_starts_with(tmp, "mailto:") ||
        ci_starts_with(tmp, "data:") ||
        ci_starts_with(tmp, "tel:")) {
        return 0;
    }

    if (ci_starts_with(tmp, "http://") || ci_starts_with(tmp, "https://") ||
        ci_starts_with(tmp, "file://")) {
        copy_str(out_url, out_max, tmp);
        return 1;
    }
    if (tmp[0] == '/' && tmp[1] == '/') {
        sprintf(out_url, "%s:%.230s", g_base_scheme[0] ? g_base_scheme : "https", tmp);
        out_url[out_max - 1] = '\0';
        return 1;
    }

    if (g_is_local_file && g_local_dir[0]) {
        sprintf(out_url, "%.140s%.100s", g_local_dir, tmp);
        for (i = 0; out_url[i]; i++) {
            if (out_url[i] == '/') out_url[i] = '\\';
        }
        out_url[out_max - 1] = '\0';
        return 1;
    }

    if (!g_base_host[0]) return 0;
    def_port = ci_equals(g_base_scheme, "https") ? 443 : 80;
    if ((int)g_base_port == def_port) {
        sprintf(prefix, "%s://%.90s", g_base_scheme, g_base_host);
    } else {
        sprintf(prefix, "%s://%.80s:%u", g_base_scheme, g_base_host, g_base_port);
    }

    if (tmp[0] == '/') {
        sprintf(out_url, "%.120s%.128s", prefix, tmp);
        out_url[out_max - 1] = '\0';
        return 1;
    }

    copy_str(dir, (int)sizeof(dir), g_base_path);
    slash = -1;
    for (i = 0; dir[i]; i++) {
        if (dir[i] == '?') break;
        if (dir[i] == '/') slash = i;
    }
    if (slash >= 0) dir[slash + 1] = '\0';
    else copy_str(dir, (int)sizeof(dir), "/");
    sprintf(out_url, "%.110s%.64s%.64s", prefix, dir, tmp);
    out_url[out_max - 1] = '\0';
    return 1;
}

/* ---------- Link table helpers ---------- */

static void links_reset(void)
{
    g_href_used = 0U;
    g_link_count = 0U;
}

static unsigned int doc_add_link(const char *url)
{
    unsigned int len;
    unsigned int off;
    char far *hp;
    unsigned int far *lp;

    if (!url || !url[0] || !g_hHrefs || !g_hLinkOffs) return 0U;
    if (g_link_count >= MAX_LINKS) return 0U;
    len = (unsigned int)strlen(url);
    if (len == 0U || len >= 250U) return 0U;
    if (g_href_used + len + 1U > HREF_POOL_CAP) return 0U;

    hp = (char far *)GlobalLock(g_hHrefs);
    lp = (unsigned int far *)GlobalLock(g_hLinkOffs);
    if (!hp || !lp) {
        if (hp) GlobalUnlock(g_hHrefs);
        if (lp) GlobalUnlock(g_hLinkOffs);
        return 0U;
    }
    off = g_href_used;
    ncopy_to_far(hp + off, url, len);
    hp[off + len] = '\0';
    lp[g_link_count] = off;
    g_href_used += len + 1U;
    g_link_count++;
    GlobalUnlock(g_hHrefs);
    GlobalUnlock(g_hLinkOffs);
    return g_link_count;
}

static int doc_get_link(unsigned int idx, char *out, int out_max)
{
    char far *hp;
    unsigned int far *lp;
    unsigned int off;
    int i;

    out[0] = '\0';
    if (idx == 0U || idx > g_link_count || !g_hHrefs || !g_hLinkOffs) return 0;
    hp = (char far *)GlobalLock(g_hHrefs);
    lp = (unsigned int far *)GlobalLock(g_hLinkOffs);
    if (!hp || !lp) {
        if (hp) GlobalUnlock(g_hHrefs);
        if (lp) GlobalUnlock(g_hLinkOffs);
        return 0;
    }
    off = lp[idx - 1U];
    i = 0;
    while (off + (unsigned int)i < HREF_POOL_CAP && hp[off + (unsigned int)i] && i < out_max - 1) {
        out[i] = hp[off + (unsigned int)i];
        i++;
    }
    out[i] = '\0';
    GlobalUnlock(g_hHrefs);
    GlobalUnlock(g_hLinkOffs);
    return i > 0;
}

/* ---------- TLS / TCP stream callbacks & HTTP/1.1 client ---------- */

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static int stream_send_all(WEB_STREAM *ws, const char *data, unsigned int len)
{
    unsigned int sent;
    int n;

    sent = 0U;
    while (sent < len) {
        if (ws->is_tls) {
            n = tls92_send(ws->tls, (const unsigned char *)(data + sent), len - sent);
        } else {
            n = net92_tcp_send(&ws->tcp, (const unsigned char *)(data + sent), len - sent);
        }
        if (n <= 0) {
            ws->err = n ? n : -1;
            return -1;
        }
        sent += (unsigned int)n;
    }
    return 0;
}

static int stream_getc(WEB_STREAM *ws, unsigned int timeout_ms)
{
    int n;

    if (ws->pos < ws->len) return (int)g_io[ws->pos++];
    if (ws->eof) return -1;
    if (ws->is_tls) {
        n = tls92_recv(ws->tls, g_io, IO_BUF_CAP, timeout_ms);
    } else {
        n = net92_tcp_recv(&ws->tcp, g_io, IO_BUF_CAP, timeout_ms);
    }
    if (n == 0 || (ws->is_tls && n == TLS92_ERR_CLOSED)) {
        ws->eof = 1;
        return -1;
    }
    if (n < 0) {
        ws->err = n;
        ws->eof = 1;
        return -2;
    }
    ws->pos = 1U;
    ws->len = (unsigned int)n;
    return (int)g_io[0];
}

static int stream_readline(WEB_STREAM *ws, char *out, int out_max, unsigned int timeout_ms)
{
    int len;
    int c;

    len = 0;
    for (;;) {
        c = stream_getc(ws, timeout_ms);
        if (c < 0) {
            if (len == 0) return c;
            break;
        }
        if (c == '\n') break;
        if (c != '\r' && len < out_max - 1) out[len++] = (char)c;
    }
    out[len] = '\0';
    return len;
}

static void stream_close(WEB_STREAM *ws)
{
    if (ws->is_tls && ws->tls) {
        tls92_close(ws->tls);
        ws->tls = NULL;
    }
    if (ws->tcp.open) net92_tcp_close(&ws->tcp);
}

static int read_http_headers(WEB_STREAM *ws, HTTP_RESP *resp)
{
    int n;
    char *p;
    char *val;

    resp->status = 0;
    resp->is_chunked = 0;
    resp->has_content_len = 0;
    resp->content_len = 0UL;
    resp->location[0] = '\0';
    resp->content_type[0] = '\0';
    resp->content_enc[0] = '\0';
    resp->server[0] = '\0';

    n = stream_readline(ws, g_hline, (int)HLINE_CAP, RECV_TIMEOUT_MS);
    if (n < 0) return -1;
    p = strchr(g_hline, ' ');
    if (p) {
        while (*p == ' ') p++;
        resp->status = (int)parse_ulong(p);
    }
    if (resp->status <= 0) return -2;

    for (;;) {
        n = stream_readline(ws, g_hline, (int)HLINE_CAP, RECV_TIMEOUT_MS);
        if (n < 0) return -1;
        if (n == 0) break;
        if (ci_starts_with(g_hline, "transfer-encoding:")) {
            if (ci_contains(g_hline + 18, "chunked")) resp->is_chunked = 1;
        } else if (ci_starts_with(g_hline, "content-length:")) {
            resp->has_content_len = 1;
            resp->content_len = parse_ulong(g_hline + 15);
        } else if (ci_starts_with(g_hline, "location:")) {
            val = g_hline + 9;
            copy_str(resp->location, (int)sizeof(resp->location), val);
            trim_ws(resp->location);
        } else if (ci_starts_with(g_hline, "content-type:")) {
            val = g_hline + 13;
            copy_str(resp->content_type, (int)sizeof(resp->content_type), val);
            trim_ws(resp->content_type);
        } else if (ci_starts_with(g_hline, "content-encoding:")) {
            val = g_hline + 17;
            copy_str(resp->content_enc, (int)sizeof(resp->content_enc), val);
            trim_ws(resp->content_enc);
        } else if (ci_starts_with(g_hline, "server:")) {
            val = g_hline + 7;
            copy_str(resp->server, (int)sizeof(resp->server), val);
            trim_ws(resp->server);
        }
    }
    return 0;
}

static void read_http_body(WEB_STREAM *ws, const HTTP_RESP *resp)
{
    unsigned long chunk_size;
    unsigned long i;
    unsigned long read_total;
    int c;
    int n;

    raw_reset();
    read_total = 0UL;

    if (resp->is_chunked) {
        for (;;) {
            n = stream_readline(ws, g_hline, (int)HLINE_CAP, BODY_TIMEOUT_MS);
            if (n < 0) break;
            if (n == 0) continue;
            if (!parse_hex_ulong(g_hline, &chunk_size)) break;
            if (chunk_size == 0UL) break;
            for (i = 0UL; i < chunk_size; i++) {
                c = stream_getc(ws, BODY_TIMEOUT_MS);
                if (c < 0) break;
                if (!raw_append_byte((unsigned char)c)) {
                    raw_unlock_cache();
                    return;
                }
            }
            if (c < 0) break;
            c = stream_getc(ws, BODY_TIMEOUT_MS);
            if (c == '\r') (void)stream_getc(ws, BODY_TIMEOUT_MS);
        }
    } else if (resp->has_content_len) {
        while (read_total < resp->content_len) {
            c = stream_getc(ws, BODY_TIMEOUT_MS);
            if (c < 0) break;
            read_total++;
            if (!raw_append_byte((unsigned char)c)) {
                raw_unlock_cache();
                return;
            }
        }
    } else {
        for (;;) {
            c = stream_getc(ws, BODY_TIMEOUT_MS);
            if (c < 0) break;
            if (!raw_append_byte((unsigned char)c)) {
                raw_unlock_cache();
                return;
            }
        }
    }
    raw_unlock_cache();
}

static int fetch_url_with_redirects(const char *start_url)
{
    char cur[256];
    char next_url[256];
    char scheme[8];
    char host[96];
    char path[192];
    char host_hdr[112];
    char msg[192];
    unsigned int port;
    unsigned char ip[4];
    int hop;
    int pr;
    int rc;
    int is_tls;
    int req_len;
    WEB_STREAM ws;
    HTTP_RESP resp;

    copy_str(cur, (int)sizeof(cur), start_url);
    g_redirects = 0;
    g_last_err[0] = '\0';
    g_http_status = 0;
    g_ctype[0] = '\0';
    g_cenc[0] = '\0';
    g_server[0] = '\0';
    g_is_tls_page = 0;
    g_is_local_file = 0;
    g_tls_cipher = 0;
    g_peer_ip[0] = g_peer_ip[1] = g_peer_ip[2] = g_peer_ip[3] = 0;
    g_peer_port = 0U;

    for (hop = 0; hop <= MAX_REDIRECTS; hop++) {
        pr = parse_url(cur, scheme, (int)sizeof(scheme),
                       host, (int)sizeof(host), &port,
                       path, (int)sizeof(path));
        if (pr == -1) {
            copy_str(g_last_err, (int)sizeof(g_last_err), "Unsupported scheme (use https://, http://, or file://)");
            return -1;
        }
        if (pr <= 0) {
            copy_str(g_last_err, (int)sizeof(g_last_err), "Invalid URL syntax");
            return -1;
        }

        is_tls = ci_equals(scheme, "https");
        format_full_url(cur, (int)sizeof(cur), scheme, host, port, path);
        copy_str(g_base_scheme, (int)sizeof(g_base_scheme), scheme);
        copy_str(g_base_host, (int)sizeof(g_base_host), host);
        g_base_port = port;
        copy_str(g_base_path, (int)sizeof(g_base_path), path);
        copy_str(g_cur_url, (int)sizeof(g_cur_url), cur);
        if (g_hUrl) SetWindowText(g_hUrl, (LPSTR)cur);

        sprintf(msg, "Resolving %.70s ...", host);
        set_status(msg);
        rc = net92_dns(host, ip);
        if (rc != NET92_OK) {
            sprintf(g_last_err, "DNS failed for %.48s: %.48s", host, net92_last_err());
            return -2;
        }

        g_peer_ip[0] = ip[0]; g_peer_ip[1] = ip[1];
        g_peer_ip[2] = ip[2]; g_peer_ip[3] = ip[3];
        g_peer_port = port;
        g_is_tls_page = is_tls;
        g_tls_cert_ok = 0;
        g_ai_page = 0;

        memset(&ws, 0, sizeof(ws));
        ws.is_tls = is_tls;

        sprintf(msg, "Connecting TCP %u.%u.%u.%u:%u ...", ip[0], ip[1], ip[2], ip[3], port);
        set_status(msg);
        rc = net92_tcp_connect(&ws.tcp, ip, port, TCP_TIMEOUT_MS);
        if (rc != NET92_OK) {
            sprintf(g_last_err, "TCP connect %u.%u.%u.%u:%u failed: %.48s",
                    ip[0], ip[1], ip[2], ip[3], port, net92_last_err());
            return -3;
        }

        if (is_tls) {
            sprintf(msg, "TLS 1.3 handshake with %.70s ...", host);
            set_status(msg);
            rc = tls92_connect(&ws.tls, tls_send_cb, tls_recv_cb, &ws.tcp, host);
            if (rc != TLS92_OK) {
                sprintf(g_last_err, "TLS 1.3 handshake failed (%d): %.60s",
                        rc, tls92_last_err(ws.tls));
                stream_close(&ws);
                return -4;
            }
            g_tls_cipher = tls92_cipher_id(ws.tls);
            g_tls_cert_ok = tls92_cert_verified(ws.tls);
        }

        if ((is_tls && port == 443U) || (!is_tls && port == 80U)) {
            copy_str(host_hdr, (int)sizeof(host_hdr), host);
        } else {
            sprintf(host_hdr, "%.90s:%u", host, port);
        }

        sprintf(g_hline,
                "GET %.188s HTTP/1.1\r\n"
                "Host: %.104s\r\n"
                "User-Agent: Web92/2.0 (Windows 3.1 HTML5+CSS3)\r\n"
                "Accept: text/html,application/xhtml+xml,text/plain;q=0.9,*/*;q=0.8\r\n"
                "Accept-Encoding: identity\r\n"
                "Accept-Language: en-US,en;q=0.9\r\n"
                "Connection: close\r\n\r\n",
                path, host_hdr);
        req_len = (int)strlen(g_hline);

        sprintf(msg, "Sending %s GET %.60s ...", is_tls ? "HTTPS" : "HTTP", path);
        set_status(msg);
        if (stream_send_all(&ws, g_hline, (unsigned int)req_len) != 0) {
            sprintf(g_last_err, "Send failed: %.60s",
                    is_tls ? tls92_last_err(ws.tls) : net92_last_err());
            stream_close(&ws);
            return -5;
        }

        sprintf(msg, "Waiting for response from %.60s ...", host);
        set_status(msg);
        rc = read_http_headers(&ws, &resp);
        if (rc != 0) {
            sprintf(g_last_err, "HTTP header read failed (%d): %.56s",
                    rc, is_tls ? tls92_last_err(ws.tls) : net92_last_err());
            stream_close(&ws);
            return -6;
        }

        g_http_status = resp.status;
        copy_str(g_ctype, (int)sizeof(g_ctype), resp.content_type);
        copy_str(g_cenc, (int)sizeof(g_cenc), resp.content_enc);
        copy_str(g_server, (int)sizeof(g_server), resp.server);

        if ((resp.status == 301 || resp.status == 302 || resp.status == 303 ||
             resp.status == 307 || resp.status == 308) && resp.location[0]) {
            stream_close(&ws);
            if (hop >= MAX_REDIRECTS) {
                copy_str(g_last_err, (int)sizeof(g_last_err), "Too many redirects (>3)");
                return -7;
            }
            if (!resolve_url(resp.location, next_url, (int)sizeof(next_url))) {
                sprintf(g_last_err, "Bad redirect Location: %.64s", resp.location);
                return -7;
            }
            g_redirects++;
            copy_str(cur, (int)sizeof(cur), next_url);
            sprintf(msg, "Redirect %d -> %.90s", resp.status, cur);
            set_status(msg);
            continue;
        }

        sprintf(msg, "Downloading HTTP %d from %.60s ...", resp.status, host);
        set_status(msg);
        read_http_body(&ws, &resp);
        stream_close(&ws);
        return 0;
    }

    copy_str(g_last_err, (int)sizeof(g_last_err), "Redirect limit reached");
    return -7;
}

/* ---------- 8-bit 256-color Palette Builder ---------- */

static COLORREF map_col(CSS_RGB c)
{
    if (g_is_pal_dev && g_hPal) {
        return PALETTERGB(c.r, c.g, c.b);
    }
    return RGB(c.r, c.g, c.b);
}

static void rebuild_css_palette(void)
{
    HGLOBAL hLp;
    LOGPALETTE far *lp;
    unsigned int idx;
    unsigned int i;
    int r, g, b;
    unsigned int total;

    if (!g_is_pal_dev || !g_css) return;
    if (g_hPal) {
        DeleteObject(g_hPal);
        g_hPal = NULL;
    }

    /* Up to 40 exact page CSS colors + 24 PNG accents + 5x6x5 (150) web cube + 16 grays <= 230 */
    total = g_css->pal_col_count + 24U + 150U + 16U;
    if (total > 236U) total = 236U;

    hLp = GlobalAlloc(GMEM_MOVEABLE,
                      (DWORD)(sizeof(LOGPALETTE) + (total * sizeof(PALETTEENTRY))));
    if (!hLp) return;
    lp = (LOGPALETTE far *)GlobalLock(hLp);
    if (!lp) { GlobalFree(hLp); return; }

    lp->palVersion = 0x0300;
    idx = 0U;
    for (i = 0U; i < g_css->pal_col_count && idx < total; i++) {
        lp->palPalEntry[idx].peRed   = g_css->pal_cols[i].r;
        lp->palPalEntry[idx].peGreen = g_css->pal_cols[i].g;
        lp->palPalEntry[idx].peBlue  = g_css->pal_cols[i].b;
        lp->palPalEntry[idx].peFlags = 0;
        idx++;
    }
    if (g_hImgs && g_img_ok_count > 0) {
        WEB_IMG_SLOT far *isl;
        int si;
        unsigned int ai;
        isl = (WEB_IMG_SLOT far *)GlobalLock(g_hImgs);
        if (isl) {
            for (si = 0; si < g_img_count; si++) {
                if (!isl[si].loaded) continue;
                for (ai = 0U; ai < isl[si].img.accent_count && idx < 70U && idx < total; ai++) {
                    lp->palPalEntry[idx].peRed   = isl[si].img.accent_rgb[ai][0];
                    lp->palPalEntry[idx].peGreen = isl[si].img.accent_rgb[ai][1];
                    lp->palPalEntry[idx].peBlue  = isl[si].img.accent_rgb[ai][2];
                    lp->palPalEntry[idx].peFlags = 0;
                    idx++;
                }
            }
            GlobalUnlock(g_hImgs);
        }
    }
    for (r = 0; r < 5 && idx < total; r++) {
        for (g = 0; g < 6 && idx < total; g++) {
            for (b = 0; b < 5 && idx < total; b++) {
                lp->palPalEntry[idx].peRed   = (unsigned char)(r * 63);
                lp->palPalEntry[idx].peGreen = (unsigned char)(g * 51);
                lp->palPalEntry[idx].peBlue  = (unsigned char)(b * 63);
                lp->palPalEntry[idx].peFlags = 0;
                idx++;
            }
        }
    }
    for (i = 0U; i < 16U && idx < total; i++) {
        unsigned char gv;
        gv = (unsigned char)(i * 17U);
        lp->palPalEntry[idx].peRed   = gv;
        lp->palPalEntry[idx].peGreen = gv;
        lp->palPalEntry[idx].peBlue  = gv;
        lp->palPalEntry[idx].peFlags = 0;
        idx++;
    }
    lp->palNumEntries = (WORD)idx;
    g_hPal = CreatePalette(lp);
    GlobalUnlock(hLp);
    GlobalFree(hLp);
}

/* ---------- HTML5 + CSS3 Engine callbacks & layout ---------- */

static HFONT font_for_id(unsigned char fid)
{
    if (fid >= CSS_FONT_COUNT) fid = CSS_FONT_BODY;
    return g_fonts[fid] ? g_fonts[fid] : g_fonts[CSS_FONT_BODY];
}

static int FAR web_measure_cb(unsigned char font_id, const char H5_FAR *s, int len)
{
    HFONT old_f;
    DWORD ext;
    char tmp[140];
    int n;

    if (!g_lay_hdc || len <= 0) return len * 7;
    n = (len < (int)sizeof(tmp) - 1) ? len : ((int)sizeof(tmp) - 1);
    fcopy_to_near(tmp, s, (unsigned int)n);
    tmp[n] = '\0';
    old_f = (HFONT)SelectObject(g_lay_hdc, font_for_id(font_id));
    ext = GetTextExtent(g_lay_hdc, (LPSTR)tmp, n);
    SelectObject(g_lay_hdc, old_f);
    return (int)LOWORD(ext);
}

static int FAR web_line_h_cb(unsigned char font_id)
{
    switch (font_id) {
    case CSS_FONT_H1:     return 28;
    case CSS_FONT_H2:     return 23;
    case CSS_FONT_H3:     return 19;
    case CSS_FONT_CODE:   return 17;
    case CSS_FONT_SMALL:  return 15;
    case CSS_FONT_UI:     return 17;
    default:              return 18;
    }
}

static unsigned int FAR web_add_link_cb(const char H5_FAR *raw_href)
{
    char rel[256];
    char resolved[256];
    int i;

    i = 0;
    while (raw_href[i] && i < (int)sizeof(rel) - 1) {
        rel[i] = raw_href[i];
        i++;
    }
    rel[i] = '\0';
    if (!resolve_url(rel, resolved, (int)sizeof(resolved))) return 0U;
    return doc_add_link(resolved);
}

static void free_page_imgs(void)
{
    WEB_IMG_SLOT far *isl;
    int i;
    if (g_hImgs) {
        isl = (WEB_IMG_SLOT far *)GlobalLock(g_hImgs);
        if (isl) {
            for (i = 0; i < WEB_MAX_IMGS; i++) {
                png92_free(&isl[i].img);
                isl[i].loaded = 0;
                isl[i].url[0] = '\0';
            }
            GlobalUnlock(g_hImgs);
        }
    }
    g_img_count = 0;
    g_img_ok_count = 0;
    g_img_bytes_total = 0UL;
}

static int url_might_be_png(const char *url)
{
    if (!url || !url[0]) return 0;
    if (ci_starts_with(url, "data:")) return 0;
    if (ci_contains(url, ".gif") || ci_contains(url, ".jpg") ||
        ci_contains(url, ".jpeg") || ci_contains(url, ".webp") ||
        ci_contains(url, ".svg") || ci_contains(url, ".ico")) {
        return 0;
    }
    return 1;
}

static unsigned char FAR web_add_img_cb(const char H5_FAR *raw_src, int w, int h)
{
    char rel[256];
    char resolved[256];
    char existing[256];
    WEB_IMG_SLOT far *isl;
    int i;

    if (!g_hImgs || g_is_welcome || g_is_error_page) return 0;
    if (g_raw_len > WEB_MAX_IMG_PAGE) return 0;
    if (w < 24 && h < 24) return 0;

    i = 0;
    while (raw_src[i] && i < (int)sizeof(rel) - 1) {
        rel[i] = raw_src[i];
        i++;
    }
    rel[i] = '\0';
    if (!resolve_url(rel, resolved, (int)sizeof(resolved))) return 0;
    if (!url_might_be_png(resolved)) return 0;

    isl = (WEB_IMG_SLOT far *)GlobalLock(g_hImgs);
    if (!isl) return 0;
    for (i = 0; i < g_img_count; i++) {
        fcopy_str_to_near(existing, (int)sizeof(existing), isl[i].url);
        if (strcmp(existing, resolved) == 0) {
            GlobalUnlock(g_hImgs);
            return (unsigned char)(i + 1);
        }
    }
    if (g_img_count >= WEB_MAX_IMGS) {
        GlobalUnlock(g_hImgs);
        return 0;
    }
    i = g_img_count++;
    fzero(&isl[i], (unsigned int)sizeof(WEB_IMG_SLOT));
    ncopy_to_far(isl[i].url, resolved, (unsigned int)strlen(resolved));
    isl[i].req_w = w;
    isl[i].req_h = h;
    GlobalUnlock(g_hImgs);
    return (unsigned char)(i + 1);
}

static int fetch_png_to_far(const char *url, unsigned char far *dst,
                            unsigned long cap, unsigned long *out_len,
                            int *out_cert_ok)
{
    char local_path[192];
    char scheme[8];
    char host[96];
    char path[192];
    char host_hdr[112];
    unsigned int port;
    unsigned char ip[4];
    WEB_STREAM ws;
    HTTP_RESP resp;
    unsigned long total;
    unsigned long chunk_size;
    unsigned long i;
    int pr, rc, is_tls, req_len, c, n;
    FILE *fp;

    *out_len = 0UL;
    *out_cert_ok = 0;

    if (is_local_file_url(url, local_path, (int)sizeof(local_path))) {
        fp = fopen(local_path, "rb");
        if (!fp) return -1;
        total = 0UL;
        while ((n = (int)fread(g_io, 1U, IO_BUF_CAP, fp)) > 0) {
            if (total + (unsigned long)n > cap) { fclose(fp); return -2; }
            for (i = 0UL; i < (unsigned long)n; i++) dst[total + i] = g_io[i];
            total += (unsigned long)n;
        }
        fclose(fp);
        *out_len = total;
        return (total >= 33UL && dst[0] == 137 && dst[1] == 'P') ? 0 : -3;
    }

    pr = parse_url(url, scheme, (int)sizeof(scheme),
                   host, (int)sizeof(host), &port,
                   path, (int)sizeof(path));
    if (pr <= 0) return -1;
    is_tls = ci_equals(scheme, "https");

    rc = net92_dns(host, ip);
    if (rc != NET92_OK) return -2;

    memset(&ws, 0, sizeof(ws));
    ws.is_tls = is_tls;
    rc = net92_tcp_connect(&ws.tcp, ip, port, TCP_TIMEOUT_MS);
    if (rc != NET92_OK) return -3;

    if (is_tls) {
        rc = tls92_connect(&ws.tls, tls_send_cb, tls_recv_cb, &ws.tcp, host);
        if (rc != TLS92_OK) { stream_close(&ws); return -4; }
        *out_cert_ok = tls92_cert_verified(ws.tls);
    }

    if ((is_tls && port == 443U) || (!is_tls && port == 80U)) {
        copy_str(host_hdr, (int)sizeof(host_hdr), host);
    } else {
        sprintf(host_hdr, "%.90s:%u", host, port);
    }

    sprintf(g_hline,
            "GET %.188s HTTP/1.1\r\n"
            "Host: %.104s\r\n"
            "User-Agent: Web92/2.0 (Windows 3.1 HTML5+CSS3)\r\n"
            "Accept: image/png,*/*;q=0.5\r\n"
            "Accept-Encoding: identity\r\n"
            "Connection: close\r\n\r\n",
            path, host_hdr);
    req_len = (int)strlen(g_hline);
    if (stream_send_all(&ws, g_hline, (unsigned int)req_len) != 0) {
        stream_close(&ws);
        return -5;
    }

    rc = read_http_headers(&ws, &resp);
    if (rc != 0 || resp.status != 200) {
        stream_close(&ws);
        return -6;
    }
    if (resp.has_content_len && resp.content_len > cap) {
        stream_close(&ws);
        return -7;
    }

    total = 0UL;
    if (resp.is_chunked) {
        for (;;) {
            n = stream_readline(&ws, g_hline, (int)HLINE_CAP, BODY_TIMEOUT_MS);
            if (n < 0) break;
            if (n == 0) continue;
            if (!parse_hex_ulong(g_hline, &chunk_size)) break;
            if (chunk_size == 0UL) break;
            if (total + chunk_size > cap) { stream_close(&ws); return -8; }
            for (i = 0UL; i < chunk_size; i++) {
                c = stream_getc(&ws, BODY_TIMEOUT_MS);
                if (c < 0) break;
                dst[total++] = (unsigned char)c;
            }
            if (c < 0) break;
            c = stream_getc(&ws, BODY_TIMEOUT_MS);
            if (c == '\r') (void)stream_getc(&ws, BODY_TIMEOUT_MS);
        }
    } else if (resp.has_content_len) {
        while (total < resp.content_len) {
            c = stream_getc(&ws, BODY_TIMEOUT_MS);
            if (c < 0) break;
            if (total >= cap) { stream_close(&ws); return -8; }
            dst[total++] = (unsigned char)c;
        }
    } else {
        for (;;) {
            c = stream_getc(&ws, BODY_TIMEOUT_MS);
            if (c < 0) break;
            if (total >= cap) { stream_close(&ws); return -8; }
            dst[total++] = (unsigned char)c;
        }
    }
    stream_close(&ws);
    *out_len = total;
    if (total < 33UL || dst[0] != 137 || dst[1] != 'P' || dst[2] != 'N' || dst[3] != 'G') {
        return -9;
    }
    return 0;
}

static void fetch_page_imgs(void)
{
    HGLOBAL hBuf;
    unsigned char far *buf;
    WEB_IMG_SLOT far *isl;
    char iurl[256];
    char msg[128];
    unsigned long ilen;
    int cert_ok;
    int i;
    int rc;

    if (!g_hImgs || g_img_count <= 0 || g_is_welcome || g_is_error_page) return;
    hBuf = GlobalAlloc(GMEM_MOVEABLE, (DWORD)PNG92_MAX_FILE);
    if (!hBuf) return;
    buf = (unsigned char far *)GlobalLock(hBuf);
    isl = (WEB_IMG_SLOT far *)GlobalLock(g_hImgs);
    if (!buf || !isl) {
        if (buf) GlobalUnlock(hBuf);
        if (isl) GlobalUnlock(g_hImgs);
        GlobalFree(hBuf);
        return;
    }

    for (i = 0; i < g_img_count; i++) {
        fcopy_str_to_near(iurl, (int)sizeof(iurl), isl[i].url);
        sprintf(msg, "Loading image %d/%d ...", i + 1, g_img_count);
        set_status(msg);
        ilen = 0UL;
        cert_ok = 0;
        rc = fetch_png_to_far(iurl, buf, PNG92_MAX_FILE, &ilen, &cert_ok);
        if (rc == 0) {
            rc = png92_decode(buf, ilen, &isl[i].img);
            if (rc == 0) {
                isl[i].loaded = 1;
                isl[i].cert_ok = cert_ok;
                isl[i].raw_bytes = ilen;
                g_img_ok_count++;
                g_img_bytes_total += ilen;
            }
        }
    }

    GlobalUnlock(g_hImgs);
    GlobalUnlock(hBuf);
    GlobalFree(hBuf);

    if (g_img_ok_count > 0) {
        rebuild_css_palette();
        if (g_hDoc) {
            InvalidateRect(g_hDoc, NULL, FALSE);
            UpdateWindow(g_hDoc);
        }
    }
}

static void scan_first_form(void)
{
    unsigned int i;
    unsigned int j;
    char act[128];
    char ty[24];
    char nm[24];

    g_form_action[0] = '\0';
    g_form_qname[0] = '\0';
    g_form_qval[0] = '\0';
    if (!g_h5 || h5_lock(g_h5) != 0) return;

    for (i = 0U; i < g_h5->node_count; i++) {
        if (g_h5->nodes[i].node_type == H5_NODE_ELEM && g_h5->nodes[i].tag == H5_TAG_FORM) {
            act[0] = '\0';
            if (h5_get_attr(g_h5, i, H5_ATTR_ACTION, act, (int)sizeof(act)) && act[0]) {
                resolve_url(act, g_form_action, (int)sizeof(g_form_action));
                copy_str(g_form_qname, (int)sizeof(g_form_qname), "q");
                for (j = i + 1U; j < g_h5->node_count; j++) {
                    if (g_h5->nodes[j].node_type == H5_NODE_ELEM &&
                        g_h5->nodes[j].tag == H5_TAG_INPUT) {
                        ty[0] = '\0';
                        h5_get_attr(g_h5, j, H5_ATTR_TYPE, ty, (int)sizeof(ty));
                        if (!ci_equals(ty, "hidden") && !ci_equals(ty, "submit") &&
                            !ci_equals(ty, "button")) {
                            nm[0] = '\0';
                            if (h5_get_attr(g_h5, j, H5_ATTR_NAME, nm, (int)sizeof(nm)) && nm[0]) {
                                copy_str(g_form_qname, (int)sizeof(g_form_qname), nm);
                            }
                            break;
                        }
                    }
                }
                break;
            }
        }
    }
    h5_unlock(g_h5);
}

static void navigate_url(const char *url, int push_hist);

static void submit_active_form(void)
{
    char target[256];
    char enc[128];
    int i;
    int wi;
    unsigned char ch;

    if (!g_form_action[0]) return;
    wi = 0;
    for (i = 0; g_form_qval[i] && wi < (int)sizeof(enc) - 4; i++) {
        ch = (unsigned char)g_form_qval[i];
        if (ch == ' ') enc[wi++] = '+';
        else if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                 (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.') {
            enc[wi++] = (char)ch;
        } else {
            sprintf(enc + wi, "%%%02X", (unsigned int)ch);
            wi += 3;
        }
    }
    enc[wi] = '\0';
    if (enc[0]) {
        sprintf(target, "%.120s%s%.20s=%.96s",
                g_form_action,
                strchr(g_form_action, '?') ? "&" : "?",
                g_form_qname[0] ? g_form_qname : "q",
                enc);
    } else {
        copy_str(target, (int)sizeof(target), g_form_action);
    }
    navigate_url(target, 1);
}

static void build_fallback_html(const char *heading, const char *line1, const char *line2)
{
    char html[640];
    sprintf(html,
            "<!DOCTYPE html><html><head><title>%.60s</title></head>"
            "<body style=\"background:#f1f5f9;\">"
            "<div style=\"background:#fff;border:1px solid #94a3b8;border-left:4px solid #1d4ed8;padding:12px;\">"
            "<h1 style=\"margin-top:0;\">%.80s</h1>"
            "<p style=\"color:#334155;\"><b>%.140s</b></p>"
            "<p style=\"color:#475569;\">%.160s</p>"
            "</div></body></html>",
            heading, heading, line1 ? line1 : "", line2 ? line2 : "");
    raw_load_static(html);
}

static void update_window_title(void)
{
    char cap[128];
    if (g_title[0]) {
        sprintf(cap, "Web92 - %.90s", g_title);
    } else if (g_is_error_page) {
        copy_str(cap, (int)sizeof(cap), "Web92 - Error");
    } else {
        copy_str(cap, (int)sizeof(cap), "Web92 - HTML5/CSS3 TLS 1.3 Browser");
    }
    SetWindowText(g_hMain, (LPSTR)cap);
}

static void sync_scrollbar(HWND hDoc)
{
    RECT rc;
    int view_h;
    long max_scroll;
    int s_pos;

    GetClientRect(hDoc, &rc);
    view_h = rc.bottom - rc.top;
    if (view_h < 1) view_h = 1;
    max_scroll = g_doc_height - (long)view_h;
    if (max_scroll < 0L) max_scroll = 0L;
    if (g_scroll_y > max_scroll) g_scroll_y = max_scroll;
    if (g_scroll_y < 0L) g_scroll_y = 0L;

    if (max_scroll <= 0L) {
        SetScrollRange(hDoc, SB_VERT, 0, 0, TRUE);
        SetScrollPos(hDoc, SB_VERT, 0, TRUE);
    } else if (max_scroll <= 30000L) {
        SetScrollRange(hDoc, SB_VERT, 0, (int)max_scroll, TRUE);
        SetScrollPos(hDoc, SB_VERT, (int)g_scroll_y, TRUE);
    } else {
        SetScrollRange(hDoc, SB_VERT, 0, 30000, TRUE);
        s_pos = (int)((g_scroll_y * 30000L) / max_scroll);
        SetScrollPos(hDoc, SB_VERT, s_pos, TRUE);
    }
}

/* ---------- Console drawer & JS92 live runtime ---------- */

static void con_sync_ui(void)
{
    char far *cp;
    if (!g_hCon || !g_hConBuf) return;
    cp = (char far *)GlobalLock(g_hConBuf);
    if (!cp) return;
    SetWindowText(g_hCon, (LPSTR)cp);
    SendMessage(g_hCon, EM_SETSEL, 0, MAKELONG(g_con_used, g_con_used));
    SendMessage(g_hCon, WM_VSCROLL, SB_BOTTOM, 0L);
    GlobalUnlock(g_hConBuf);
}

static void con_clear(void)
{
    char far *cp;
    g_con_used = 0U;
    if (g_hConBuf) {
        cp = (char far *)GlobalLock(g_hConBuf);
        if (cp) { cp[0] = '\0'; GlobalUnlock(g_hConBuf); }
    }
    if (g_hCon && g_con_open) SetWindowText(g_hCon, (LPSTR)"");
}

static void con_append_far(const char *prefix, const char far *msg)
{
    char far *cp;
    unsigned int i;
    unsigned int plen;
    unsigned int mlen;

    if (!g_hConBuf) return;
    plen = prefix ? (unsigned int)strlen(prefix) : 0U;
    mlen = 0U;
    if (msg) {
        while (msg[mlen] && mlen < 512U) mlen++;
    }
    if (g_con_used + plen + mlen + 4U >= WEB_CON_CAP) {
        g_con_used = 0U;
    }
    cp = (char far *)GlobalLock(g_hConBuf);
    if (!cp) return;
    if (g_con_used > 0U && g_con_used + 2U < WEB_CON_CAP) {
        cp[g_con_used++] = '\r';
        cp[g_con_used++] = '\n';
    }
    for (i = 0U; i < plen && g_con_used + 1U < WEB_CON_CAP; i++) {
        cp[g_con_used++] = prefix[i];
    }
    for (i = 0U; i < mlen && g_con_used + 1U < WEB_CON_CAP; i++) {
        char ch;
        ch = msg[i];
        if (ch == '\r') continue;
        if (ch == '\n') ch = ' ';
        cp[g_con_used++] = ch;
    }
    cp[g_con_used] = '\0';
    GlobalUnlock(g_hConBuf);
    if (g_con_open) con_sync_ui();
}

static void con_append(const char *prefix, const char *msg)
{
    con_append_far(prefix, (const char far *)msg);
}

static void update_js_btn_label(void)
{
    int on;
    if (!g_hJsBtn) return;
    if (g_js_user_mode == 1) on = 1;
    else if (g_js_user_mode == 0) on = 0;
    else on = g_is_local_file;
    SetWindowText(g_hJsBtn, (LPSTR)(on ? "JS:ON" : "JS:off"));
}

static void J9_CALL web_js_log_cb(void J9_FAR *user, const char J9_FAR *msg)
{
    char tmp[128];
    (void)user;
    con_append_far("[log] ", msg);
    if (!g_js_last_log[0] && msg) {
        fcopy_str_to_near(tmp, (int)sizeof(tmp), msg);
        copy_str(g_js_last_log, (int)sizeof(g_js_last_log), tmp);
    }
}

static void J9_CALL web_js_alert_cb(void J9_FAR *user, const char J9_FAR *msg)
{
    char tmp[128];
    char sbuf[160];
    (void)user;
    con_append_far("[alert] ", msg);
    if (msg) {
        fcopy_str_to_near(tmp, (int)sizeof(tmp), msg);
        sprintf(sbuf, "Alert: %.140s", tmp);
        set_status(sbuf);
    }
}

static void J9_CALL web_js_dirty_cb(void J9_FAR *user)
{
    (void)user;
    g_js_dirty = 1;
}

static void J9_CALL web_js_title_cb(void J9_FAR *user, const char J9_FAR *title)
{
    (void)user;
    if (title) {
        fcopy_str_to_near(g_title, (int)sizeof(g_title), title);
        g_js_title_dirty = 1;
    }
}

static int js_ensure_vm(void)
{
    if (!g_hJsVm) {
        g_hJsVm = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(J9_VM));
        if (!g_hJsVm) return -1;
        g_js = (J9_VM far *)GlobalLock(g_hJsVm);
        if (!g_js) { GlobalFree(g_hJsVm); g_hJsVm = NULL; return -1; }
        if (j9_init(g_js) != 0) {
            GlobalUnlock(g_hJsVm);
            GlobalFree(g_hJsVm);
            g_hJsVm = NULL;
            g_js = NULL;
            return -1;
        }
    }
    if (!g_hJsDom) {
        g_hJsDom = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(J9DOM_CTX));
        if (!g_hJsDom) return -1;
        g_dom = (J9DOM_CTX far *)GlobalLock(g_hJsDom);
        if (!g_dom) { GlobalFree(g_hJsDom); g_hJsDom = NULL; return -1; }
    }
    if (!g_hJsSrc) {
        g_hJsSrc = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)H5_JS_CAP);
        if (!g_hJsSrc) return -1;
    }
    return 0;
}

static void js_teardown_page(void)
{
    if (g_hMain) KillTimer(g_hMain, ID_TIMER_JS);
    if (g_dom) j9dom_reset(g_dom);
    if (g_js) j9_reset(g_js);
    g_js_active = 0;
    g_js_loaded = 0;
    g_js_ok = 0;
    g_js_scripts = 0;
    g_js_bytes = 0U;
    g_js_steps = 0UL;
    g_js_clicks = 0;
    g_js_dirty = 0;
    g_js_title_dirty = 0;
    g_js_err[0] = '\0';
    g_js_last_log[0] = '\0';
}

static void js_free_all(void)
{
    js_teardown_page();
    if (g_dom) { j9dom_free(g_dom); g_dom = NULL; }
    if (g_hJsDom) { GlobalUnlock(g_hJsDom); GlobalFree(g_hJsDom); g_hJsDom = NULL; }
    if (g_js) { j9_free(g_js); g_js = NULL; }
    if (g_hJsVm) { GlobalUnlock(g_hJsVm); GlobalFree(g_hJsVm); g_hJsVm = NULL; }
    if (g_hJsSrc) { GlobalFree(g_hJsSrc); g_hJsSrc = NULL; }
    if (g_hConBuf) { GlobalFree(g_hConBuf); g_hConBuf = NULL; }
}

static void css_layout_current(int view_w)
{
    HDC hdc;
    if (!g_h5 || !g_css || !g_hDoc) return;
    links_reset();
    css_reset(g_css);
    if (h5_lock(g_h5) == 0 && css_lock(g_css) == 0) {
        if (g_h5->css_used > 0U) {
            css_parse_stylesheet(g_css, g_h5->css, g_h5->css_used);
        }
        css_compute_styles(g_css, g_h5);
        hdc = GetDC(g_hDoc);
        if (hdc) {
            g_lay_hdc = hdc;
            css_set_img_cb(g_css, web_add_img_cb);
            css_layout(g_css, g_h5, view_w, web_measure_cb, web_line_h_cb, web_add_link_cb);
            g_lay_hdc = NULL;
            ReleaseDC(g_hDoc, hdc);
        }
        g_doc_height = g_css->doc_height;
        rebuild_css_palette();
        h5_unlock(g_h5);
        css_unlock(g_css);
    }
    g_last_layout_w = view_w;
    sync_scrollbar(g_hDoc);
    InvalidateRect(g_hDoc, NULL, FALSE);
    UpdateWindow(g_hDoc);
}

static void js_reflow_now(void)
{
    RECT rc;
    int doc_w;
    if (!g_hDoc) return;
    GetClientRect(g_hDoc, &rc);
    doc_w = rc.right - rc.left;
    if (doc_w < 160) doc_w = 160;
    css_layout_current(doc_w);
    g_js_dirty = 0;
}

static void js_run_page_scripts(void)
{
    char far *jsp;
    J9_VAL out_val;
    int rc;
    char sbuf[160];

    con_clear();
    if (g_js_user_mode == 1) g_js_active = 1;
    else if (g_js_user_mode == 0) g_js_active = 0;
    else g_js_active = g_is_local_file;
    update_js_btn_label();

    if (!g_js_active || g_is_error_page || g_raw_len == 0UL) return;
    if (js_ensure_vm() != 0) {
        copy_str(g_js_err, (int)sizeof(g_js_err), "JS92 alloc failed");
        con_append("[err] ", g_js_err);
        return;
    }

    jsp = (char far *)GlobalLock(g_hJsSrc);
    if (!jsp) return;
    g_js_bytes = h5_extract_scripts(web_read_raw_cb, g_raw_len, jsp, H5_JS_CAP, &g_js_scripts);
    raw_unlock_cache();

    if (g_js_scripts <= 0 || g_js_bytes == 0U) {
        GlobalUnlock(g_hJsSrc);
        con_append("[js] ", "No inline <script> blocks.");
        return;
    }

    j9_reset(g_js);
    j9_set_gas(g_js, 200000UL);
    j9_set_io(g_js, NULL, web_js_log_cb, web_js_alert_cb);

    g_js_dirty = 0;
    g_js_title_dirty = 0;
    if (h5_lock(g_h5) != 0) {
        GlobalUnlock(g_hJsSrc);
        return;
    }
    if (j9dom_attach(g_dom, g_js, g_h5, NULL, web_js_dirty_cb, web_js_title_cb) != 0) {
        h5_unlock(g_h5);
        GlobalUnlock(g_hJsSrc);
        copy_str(g_js_err, (int)sizeof(g_js_err), "JS92DOM attach failed");
        con_append("[err] ", g_js_err);
        return;
    }

    out_val = j9_undef();
    rc = j9_eval(g_js, jsp, g_js_bytes, &out_val);
    g_js_steps = j9_steps(g_js);
    g_js_loaded = 1;
    if (rc == 0) {
        g_js_ok = 1;
        g_js_err[0] = '\0';
        sprintf(sbuf, "OK: %d script(s), %u B, %lu steps", g_js_scripts, g_js_bytes, g_js_steps);
        con_append("[js] ", sbuf);
    } else {
        g_js_ok = 0;
        fcopy_str_to_near(g_js_err, (int)sizeof(g_js_err), j9_err(g_js));
        sprintf(sbuf, "ERR (%d): %.80s (%lu st)", rc, g_js_err, g_js_steps);
        con_append("[err] ", sbuf);
    }
    h5_unlock(g_h5);
    GlobalUnlock(g_hJsSrc);

    if (g_js_dirty) js_reflow_now();
    if (g_js_title_dirty) { update_window_title(); g_js_title_dirty = 0; }
    if (g_hMain && g_js_ok) SetTimer(g_hMain, ID_TIMER_JS, 100, NULL);
}

static int js_fire_node_click(unsigned int node_idx)
{
    int fired;
    char oc[256];
    char sbuf[128];
    J9_VAL out_val;

    if (!g_js_active || !g_js || !g_dom || !g_h5) return 0;
    fired = 0;
    g_js_dirty = 0;
    g_js_title_dirty = 0;
    if (h5_lock(g_h5) != 0) return 0;

    fired = j9dom_fire_click(g_dom, node_idx);
    if (h5_get_attr(g_h5, node_idx, H5_ATTR_ONCLICK, oc, (int)sizeof(oc)) && oc[0]) {
        out_val = j9_undef();
        if (j9_eval(g_js, (const char far *)oc, (unsigned int)strlen(oc), &out_val) != 0) {
            fcopy_str_to_near(g_js_err, (int)sizeof(g_js_err), j9_err(g_js));
            con_append("[err] ", g_js_err);
        }
        fired++;
    }
    g_js_steps = j9_steps(g_js);
    h5_unlock(g_h5);

    if (fired > 0) {
        g_js_clicks += fired;
        sprintf(sbuf, "click node=%u fired=%d steps=%lu", node_idx, fired, g_js_steps);
        con_append("[evt] ", sbuf);
        if (g_js_dirty) js_reflow_now();
        if (g_js_title_dirty) { update_window_title(); g_js_title_dirty = 0; }
        format_default_status();
    }
    return fired;
}

static void js_run_auto_clicks(void)
{
    static const char *ids[] = {
        "btn-count", "btn-count", "btn-count",
        "btn-theme",
        "btn-add", "btn-add"
    };
    int i;
    int node_idx;

    if (!g_js_active || !g_js_ok || !g_dom || !g_h5) return;
    for (i = 0; i < (int)(sizeof(ids) / sizeof(ids[0])); i++) {
        if (h5_lock(g_h5) != 0) break;
        node_idx = j9dom_find_by_id(g_dom, (const char far *)ids[i]);
        h5_unlock(g_h5);
        if (node_idx >= 0) {
            js_fire_node_click((unsigned int)node_idx);
        }
    }
}

static void node_collect_text_rec(H5_DOC far *doc, unsigned int node_idx,
                                  char *out, int *pos, int max_len, int depth)
{
    H5_NODE far *n;
    unsigned int ch;
    unsigned int k;
    char c;

    if (depth > 10 || node_idx >= doc->node_count || *pos >= max_len - 1) return;
    n = &doc->nodes[node_idx];
    if (n->node_type == H5_NODE_TEXT) {
        for (k = 0U; k < n->text_len && *pos < max_len - 1; k++) {
            c = doc->text[n->text_off + k];
            out[(*pos)++] = c;
        }
        out[*pos] = '\0';
        return;
    }
    ch = n->first_child;
    while (ch != H5_NONE && ch < doc->node_count && *pos < max_len - 1) {
        node_collect_text_rec(doc, ch, out, pos, max_len, depth + 1);
        ch = doc->nodes[ch].next_sib;
    }
}

static int find_node_for_click_label(const char *label, int is_btn)
{
    unsigned int i;
    char buf[128];
    char val[64];
    int pos;
    int found;

    if (!g_h5 || !g_dom || !label || !label[0]) return -1;
    if (h5_lock(g_h5) != 0) return -1;
    found = -1;

    for (i = 0U; i < g_h5->node_count; i++) {
        H5_NODE far *n;
        n = &g_h5->nodes[i];
        if (n->node_type != H5_NODE_ELEM) continue;
        if (is_btn) {
            if (n->tag == H5_TAG_BUTTON) {
                pos = 0; buf[0] = '\0';
                node_collect_text_rec(g_h5, i, buf, &pos, (int)sizeof(buf), 0);
                trim_ws(buf);
                if (!buf[0]) h5_get_attr(g_h5, i, H5_ATTR_ARIA_LABEL, buf, (int)sizeof(buf));
                if (ci_equals(buf, label)) { found = (int)i; break; }
            } else if (n->tag == H5_TAG_INPUT) {
                val[0] = '\0';
                h5_get_attr(g_h5, i, H5_ATTR_VALUE, val, (int)sizeof(val));
                if (ci_equals(val, label)) { found = (int)i; break; }
            }
        } else {
            if (j9dom_has_listener(g_dom, i, "click") ||
                h5_has_attr(g_h5, i, H5_ATTR_ONCLICK)) {
                pos = 0; buf[0] = '\0';
                node_collect_text_rec(g_h5, i, buf, &pos, (int)sizeof(buf), 0);
                trim_ws(buf);
                if (buf[0] && ci_contains(buf, label)) {
                    found = (int)i;
                    break;
                }
            }
        }
    }
    h5_unlock(g_h5);
    return found;
}

static int hit_test_js_node(int mx, int my)
{
    long doc_y;
    unsigned int i;
    unsigned int len;
    char label[96];
    int is_btn;
    int bx_l, bx_r;
    long bx_t, bx_b;

    if (!g_js_active || !g_dom || !g_css || g_css->span_count == 0U) return -1;
    if (css_lock(g_css) != 0) return -1;
    doc_y = (long)my + g_scroll_y;
    label[0] = '\0';
    is_btn = 0;

    /* Pass 1: direct hit on CSS_SP_BTN */
    for (i = 0U; i < g_css->span_count; i++) {
        CSS_SPAN far *sp;
        sp = &g_css->spans[i];
        if (sp->kind == CSS_SP_BTN &&
            mx >= sp->x - 6 && mx <= sp->x + sp->w + 10 &&
            doc_y >= sp->y - 6 && doc_y <= sp->y + (long)sp->h + 6) {
            len = sp->text_len;
            if (len >= (unsigned int)sizeof(label)) len = (unsigned int)sizeof(label) - 1U;
            fcopy_to_near(label, g_css->span_text + sp->text_off, len);
            label[len] = '\0';
            is_btn = 1;
            break;
        }
    }

    /* Pass 2: hit anywhere inside CSS_BOX_BTN padding */
    if (!label[0]) {
        for (i = 0U; i < g_css->box_count; i++) {
            CSS_BOX far *bx;
            bx = &g_css->boxes[i];
            if (bx->kind == CSS_BOX_BTN &&
                mx >= bx->x && mx <= bx->x + bx->w &&
                doc_y >= bx->y && doc_y <= bx->y + (long)bx->h) {
                unsigned int j;
                bx_l = bx->x; bx_r = bx->x + bx->w;
                bx_t = bx->y; bx_b = bx->y + (long)bx->h;
                for (j = 0U; j < g_css->span_count; j++) {
                    CSS_SPAN far *sp;
                    sp = &g_css->spans[j];
                    if (sp->kind == CSS_SP_BTN &&
                        sp->x >= bx_l - 2 && sp->x <= bx_r + 2 &&
                        sp->y >= bx_t - 2 && sp->y <= bx_b + 2) {
                        len = sp->text_len;
                        if (len >= (unsigned int)sizeof(label)) len = (unsigned int)sizeof(label) - 1U;
                        fcopy_to_near(label, g_css->span_text + sp->text_off, len);
                        label[len] = '\0';
                        is_btn = 1;
                        break;
                    }
                }
                if (label[0]) break;
            }
        }
    }

    /* Pass 3: hit on non-button text span (for element listeners / onclick) */
    if (!label[0]) {
        for (i = 0U; i < g_css->span_count; i++) {
            CSS_SPAN far *sp;
            sp = &g_css->spans[i];
            if (sp->text_len > 0U &&
                mx >= sp->x && mx <= sp->x + sp->w &&
                doc_y >= sp->y && doc_y <= sp->y + (long)sp->h) {
                len = sp->text_len;
                if (len >= (unsigned int)sizeof(label)) len = (unsigned int)sizeof(label) - 1U;
                fcopy_to_near(label, g_css->span_text + sp->text_off, len);
                label[len] = '\0';
                is_btn = 0;
                break;
            }
        }
    }

    css_unlock(g_css);
    trim_ws(label);
    if (!label[0]) return -1;
    return find_node_for_click_label(label, is_btn);
}

static void relayout_doc(int reset_scroll)
{
    HDC hdc;
    RECT rc;
    int doc_w;
    int is_plain;
    char info1[160];
    char info2[160];

    if (!g_hDoc || !g_h5 || !g_css) return;
    GetClientRect(g_hDoc, &rc);
    doc_w = rc.right - rc.left;
    if (doc_w < 160) doc_w = 160;

    /* On resize/reflow without reloading, keep live JS-mutated DOM intact */
    if (!reset_scroll && g_js_loaded && !g_is_error_page) {
        css_layout_current(doc_w);
        return;
    }

    js_teardown_page();
    links_reset();
    if (reset_scroll) free_page_imgs();
    css_reset(g_css);

    if (g_is_error_page) {
        build_fallback_html("Unable to load page", g_cur_url, g_last_err);
    }

    is_plain = (g_ctype[0] && (ci_contains(g_ctype, "application/json") ||
                               ci_contains(g_ctype, "text/plain")));

    h5_parse(g_h5, web_read_raw_cb, g_raw_len);
    raw_unlock_cache();

    if (!g_is_error_page) {
        int ti;
        for (ti = 0; ti < (int)sizeof(g_title) - 1 && g_h5->title[ti]; ti++) {
            g_title[ti] = g_h5->title[ti];
        }
        g_title[ti] = '\0';
    }

    if (is_plain && !g_is_error_page) {
        /* Wrap plain text up to 16 KB safely inside minimal HTML */
        sprintf(info1, "HTTP %d | %lu B | %.48s", g_http_status, g_raw_len, g_ctype);
        build_fallback_html(g_base_host[0] ? g_base_host : "Plain Text", info1, g_cur_url);
        h5_parse(g_h5, web_read_raw_cb, g_raw_len);
        raw_unlock_cache();
    }

    if (h5_lock(g_h5) == 0 && css_lock(g_css) == 0) {
        if (g_h5->css_used > 0U) {
            css_parse_stylesheet(g_css, g_h5->css, g_h5->css_used);
        }
        css_compute_styles(g_css, g_h5);

        hdc = GetDC(g_hDoc);
        if (hdc) {
            g_lay_hdc = hdc;
            css_set_img_cb(g_css, web_add_img_cb);
            css_layout(g_css, g_h5, doc_w, web_measure_cb, web_line_h_cb, web_add_link_cb);
            g_lay_hdc = NULL;
            ReleaseDC(g_hDoc, hdc);
        }

        /* Honest fallback card for JS-only / minimal-HTML / 403 responses */
        if (!g_is_welcome && !g_is_error_page && !g_is_local_file && g_css->visible_chars < 32) {
            sprintf(info1, "HTTP %d | %lu B%s | %.40s",
                    g_http_status, g_raw_len, g_raw_truncated ? " (trunc)" : "",
                    g_ctype[0] ? g_ctype : "unknown");
            sprintf(info2, "%s | %u.%u.%u.%u:%u - Requires JS or modern engine for full content.",
                    g_server[0] ? g_server : "TLS 1.3 OK",
                    g_peer_ip[0], g_peer_ip[1], g_peer_ip[2], g_peer_ip[3], g_peer_port);
            build_fallback_html(g_title[0] ? g_title : g_base_host, info1, info2);
            h5_unlock(g_h5);
            css_unlock(g_css);
            h5_parse(g_h5, web_read_raw_cb, g_raw_len);
            raw_unlock_cache();
            links_reset();
            css_reset(g_css);
            if (h5_lock(g_h5) == 0 && css_lock(g_css) == 0) {
                css_compute_styles(g_css, g_h5);
                hdc = GetDC(g_hDoc);
                if (hdc) {
                    g_lay_hdc = hdc;
                    css_layout(g_css, g_h5, doc_w, web_measure_cb, web_line_h_cb, web_add_link_cb);
                    g_lay_hdc = NULL;
                    ReleaseDC(g_hDoc, hdc);
                }
            }
        }

        g_doc_height = g_css->doc_height;
        rebuild_css_palette();
        h5_unlock(g_h5);
        css_unlock(g_css);
    }

    g_last_layout_w = doc_w;
    if (reset_scroll) g_scroll_y = 0L;
    update_window_title();
    sync_scrollbar(g_hDoc);
    InvalidateRect(g_hDoc, NULL, FALSE);
    UpdateWindow(g_hDoc);
    g_render_ok = 1;

    if (reset_scroll && !is_plain && !g_is_error_page && !g_is_welcome) {
        scan_first_form();
        fetch_page_imgs();
        js_run_page_scripts();
    } else {
        update_js_btn_label();
    }
}

/* ---------- AI Simplify (Gemini direct TLS 1.3, preserved intact) ---------- */

static void load_key_from_dos_env(void)
{
    LPSTR env;
    LPSTR p;
    const char *target = "GEMINI_API_KEY";
    int tlen;
    int i;
    int match;
    int vlen;

    g_api_key[0] = '\0';
    env = GetDOSEnvironment();
    if (!env) return;
    tlen = (int)strlen(target);
    p = env;
    while (*p != '\0') {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == '\0' || !ci_eq_char(p[i], target[i])) {
                match = 0;
                break;
            }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p != '\0' && vlen < WEB_MAX_KEY - 1) g_api_key[vlen++] = *p++;
            g_api_key[vlen] = '\0';
            trim_ws(g_api_key);
            break;
        }
        while (*p != '\0') p++;
        p++;
    }
}

static void ai_far_append(char far *dst, unsigned int *pos, unsigned int cap, const char *s)
{
    unsigned int i;
    i = 0U;
    while (s[i] != '\0' && *pos + 1U < cap) {
        dst[*pos] = s[i];
        (*pos)++;
        i++;
    }
    if (*pos < cap) dst[*pos] = '\0';
}

static void ai_far_append_ch(char far *dst, unsigned int *pos, unsigned int cap, char c)
{
    if (*pos + 1U < cap) {
        dst[*pos] = c;
        (*pos)++;
        dst[*pos] = '\0';
    }
}

static void ai_far_append_json_esc(char far *dst, unsigned int *pos, unsigned int cap, const char far *src)
{
    unsigned int i;
    unsigned char ch;
    for (i = 0U; src[i] != '\0'; i++) {
        ch = (unsigned char)src[i];
        if (ch == '"') ai_far_append(dst, pos, cap, "\\\"");
        else if (ch == '\\') ai_far_append(dst, pos, cap, "\\\\");
        else if (ch == '\n') ai_far_append(dst, pos, cap, "\\n");
        else if (ch == '\r') { }
        else if (ch == '\t') ai_far_append(dst, pos, cap, " ");
        else if (ch >= 0x20U && ch <= 0x7EU) ai_far_append_ch(dst, pos, cap, (char)ch);
    }
}

static void ai_scrub_key_far(char far *buf, unsigned int len)
{
    unsigned int klen;
    unsigned int i;
    unsigned int j;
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

static unsigned int ai_extract_page_text(char far *out, unsigned int cap)
{
    unsigned long pos;
    unsigned int opos;
    int in_tag;
    int skip_tag;
    int last_sp;
    unsigned char c;
    char tbuf[12];
    int tlen;
    int is_end;

    opos = 0U;
    out[0] = '\0';
    in_tag = 0;
    skip_tag = 0;
    last_sp = 1;
    tlen = 0;
    is_end = 0;

    for (pos = 0UL; pos < g_raw_len && opos + 2U < cap; pos++) {
        c = raw_byte_at(pos);
        if (c == '<') { in_tag = 1; tlen = 0; is_end = 0; continue; }
        if (in_tag) {
            if (tlen == 0 && c == '/') is_end = 1;
            else if (c == '>') {
                tbuf[tlen] = '\0';
                if (ci_equals(tbuf, "script") || ci_equals(tbuf, "style") ||
                    ci_equals(tbuf, "svg") || ci_equals(tbuf, "noscript")) {
                    skip_tag = !is_end;
                }
                if (!skip_tag && !last_sp) {
                    ai_far_append_ch(out, &opos, cap, ' ');
                    last_sp = 1;
                }
                in_tag = 0;
            } else if (tlen < (int)sizeof(tbuf) - 1 && c != ' ' && c != '\t' && c != '\r' && c != '\n') {
                tbuf[tlen++] = (char)c;
            }
            continue;
        }
        if (skip_tag) continue;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!last_sp) { ai_far_append_ch(out, &opos, cap, ' '); last_sp = 1; }
        } else if (c >= 0x20U && c < 0x7FU) {
            ai_far_append_ch(out, &opos, cap, (char)c);
            last_sp = 0;
        }
    }
    raw_unlock_cache();
    out[opos] = '\0';
    return opos;
}

static unsigned int ai_find_hdr_end_far(const char far *raw, unsigned int len, unsigned int *skip)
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

static int ai_extract_json_text(const char far *body, unsigned int blen,
                                const char *key, char far *out, unsigned int ocap)
{
    unsigned int p;
    unsigned int ks;
    unsigned int kl;
    unsigned int klen;
    unsigned int opos;
    unsigned int i;
    char esc;
    int match;

    klen = (unsigned int)strlen(key);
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
            if (p < blen && body[p] == ':' && kl == klen) {
                match = 1;
                for (i = 0U; i < klen; i++) {
                    if (!ci_eq_char(body[ks + i], key[i])) { match = 0; break; }
                }
                if (match) {
                    p++;
                    while (p < blen && (body[p] == ' ' || body[p] == '\t' || body[p] == '\r' || body[p] == '\n')) p++;
                    if (p < blen && body[p] == '"') {
                        p++;
                        opos = 0U;
                        out[0] = '\0';
                        while (p < blen && body[p] != '"' && opos + 2U < ocap) {
                            if (body[p] == '\\' && p + 1U < blen) {
                                p++;
                                esc = body[p++];
                                if (esc == 'n') ai_far_append_ch(out, &opos, ocap, '\n');
                                else if (esc == 'r') { }
                                else if (esc == 't') ai_far_append_ch(out, &opos, ocap, ' ');
                                else if (esc == 'u' && p + 4U <= blen) {
                                    p += 4U;
                                    ai_far_append_ch(out, &opos, ocap, ' ');
                                } else ai_far_append_ch(out, &opos, ocap, esc);
                            } else ai_far_append_ch(out, &opos, ocap, body[p++]);
                        }
                        out[opos] = '\0';
                        return 1;
                    }
                }
            }
        } else p++;
    }
    return 0;
}

static void ai_load_html_far(const char far *html, unsigned int len)
{
    unsigned int start;
    unsigned int end;
    unsigned int i;

    start = 0U;
    end = len;
    while (start < end && (html[start] == ' ' || html[start] == '\r' || html[start] == '\n')) start++;
    if (start + 3U <= end && html[start] == '`' && html[start + 1U] == '`' && html[start + 2U] == '`') {
        start += 3U;
        while (start < end && html[start] != '\n') start++;
        if (start < end) start++;
    }
    while (end > start && (html[end - 1U] == ' ' || html[end - 1U] == '\r' || html[end - 1U] == '\n')) end--;
    if (end >= start + 3U && html[end - 1U] == '`' && html[end - 2U] == '`' && html[end - 3U] == '`') end -= 3U;

    raw_reset();
    for (i = start; i < end; i++) {
        if (!raw_append_byte((unsigned char)html[i])) break;
    }
    raw_unlock_cache();
}

static void do_ai_simplify(void);

long FAR PASCAL _export KeyDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char tmp[WEB_MAX_KEY];
    int run_after;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Gemini API key (memory only, never saved):",
            WS_CHILD | WS_VISIBLE, 12, 10, 316, 18, hDlg, NULL, g_hInst, NULL);
        g_hKeyEdit = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 32, 316, 24, hDlg, (HMENU)ID_KEY_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "OK",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            66, 66, 72, 24, hDlg, (HMENU)ID_KEY_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",
            WS_CHILD | WS_VISIBLE,
            148, 66, 72, 24, hDlg, (HMENU)ID_KEY_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel",
            WS_CHILD | WS_VISIBLE,
            230, 66, 72, 24, hDlg, (HMENU)ID_KEY_CANCEL, g_hInst, NULL);
        if (g_fonts[CSS_FONT_UI]) SendMessage(g_hKeyEdit, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);
        SetFocus(g_hKeyEdit);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_KEY_OK) {
            GetWindowText(g_hKeyEdit, (LPSTR)tmp, sizeof(tmp));
            trim_ws(tmp);
            copy_str(g_api_key, (int)sizeof(g_api_key), tmp);
            memset(tmp, 0, sizeof(tmp));
            SetWindowText(g_hKeyEdit, "");
            run_after = (g_api_key[0] != '\0');
            DestroyWindow(hDlg);
            if (run_after) do_ai_simplify();
        } else if (wParam == ID_KEY_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            DestroyWindow(hDlg);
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
    dx = rc.left + 120;
    dy = rc.top + 100;
    if (dx < 0) dx = 20;
    if (dy < 0) dy = 20;
    g_hKeyDlg = CreateWindow("Web92KeyDlgClass", "Gemini API Key for AI Simplify",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        dx, dy, 346, 126, g_hMain, NULL, g_hInst, NULL);
    if (g_hKeyDlg) {
        EnableWindow(g_hMain, FALSE);
        ShowWindow(g_hKeyDlg, SW_SHOW);
        UpdateWindow(g_hKeyDlg);
    }
}

static void do_ai_simplify(void)
{
    HGLOBAL hSrc, hReq, hRaw, hOut;
    char far *lpSrc;
    char far *lpReq;
    char far *lpRaw;
    char far *lpOut;
    unsigned char ip[4];
    WEB_STREAM ws;
    HCURSOR old_cur;
    unsigned int src_len, jpos, rpos, sent, chunk, i, total, hdr_end, hdr_skip, blen;
    int rc, status, ok_txt;
    char clbuf[24];
    char err_html[380];

    if (g_busy) return;
    if (g_api_key[0] == '\0') { open_key_dialog(); return; }
    if (g_raw_len == 0UL) { set_status("Load a page before AI Simplify."); return; }

    hSrc = GlobalAlloc(GMEM_MOVEABLE, (DWORD)WEB_AI_SRC_CAP);
    hReq = GlobalAlloc(GMEM_MOVEABLE, (DWORD)WEB_AI_REQ_CAP);
    hRaw = GlobalAlloc(GMEM_MOVEABLE, (DWORD)WEB_AI_RAW_CAP);
    hOut = GlobalAlloc(GMEM_MOVEABLE, (DWORD)WEB_AI_OUT_CAP);
    if (!hSrc || !hReq || !hRaw || !hOut) {
        if (hSrc) GlobalFree(hSrc); if (hReq) GlobalFree(hReq);
        if (hRaw) GlobalFree(hRaw); if (hOut) GlobalFree(hOut);
        set_status("Out of memory for AI Simplify.");
        return;
    }

    lpSrc = (char far *)GlobalLock(hSrc);
    lpReq = (char far *)GlobalLock(hReq);
    lpRaw = (char far *)GlobalLock(hRaw);
    lpOut = (char far *)GlobalLock(hOut);
    if (!lpSrc || !lpReq || !lpRaw || !lpOut) {
        if (lpSrc) GlobalUnlock(hSrc); if (lpReq) GlobalUnlock(hReq);
        if (lpRaw) GlobalUnlock(hRaw); if (lpOut) GlobalUnlock(hOut);
        GlobalFree(hSrc); GlobalFree(hReq); GlobalFree(hRaw); GlobalFree(hOut);
        return;
    }

    g_busy = 1;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    src_len = ai_extract_page_text(lpSrc, WEB_AI_SRC_CAP - 1U);
    if (src_len == 0U) ai_far_append(lpSrc, &src_len, WEB_AI_SRC_CAP, "Empty page");

    jpos = 0U;
    lpOut[0] = '\0';
    ai_far_append(lpOut, &jpos, WEB_AI_OUT_CAP,
        "{\"contents\":[{\"parts\":[{\"text\":\"Distill this web page into clean minimal HTML 2.0 (h1, h2, p, ul, li, a). No markdown. URL: ");
    ai_far_append(lpOut, &jpos, WEB_AI_OUT_CAP, g_cur_url);
    ai_far_append(lpOut, &jpos, WEB_AI_OUT_CAP, "\\n\\n");
    ai_far_append_json_esc(lpOut, &jpos, WEB_AI_OUT_CAP, lpSrc);
    ai_far_append(lpOut, &jpos, WEB_AI_OUT_CAP, "\"}]}]}");

    sprintf(clbuf, "%u", jpos);
    rpos = 0U;
    lpReq[0] = '\0';
    ai_far_append(lpReq, &rpos, WEB_AI_REQ_CAP, "POST " WEB_GEM_PATH " HTTP/1.1\r\n");
    ai_far_append(lpReq, &rpos, WEB_AI_REQ_CAP, "Host: " WEB_GEM_HOST "\r\n");
    ai_far_append(lpReq, &rpos, WEB_AI_REQ_CAP, "Content-Type: application/json\r\n");
    ai_far_append(lpReq, &rpos, WEB_AI_REQ_CAP, "x-goog-api-key: ");
    ai_far_append(lpReq, &rpos, WEB_AI_REQ_CAP, g_api_key);
    ai_far_append(lpReq, &rpos, WEB_AI_REQ_CAP, "\r\nContent-Length: ");
    ai_far_append(lpReq, &rpos, WEB_AI_REQ_CAP, clbuf);
    ai_far_append(lpReq, &rpos, WEB_AI_REQ_CAP, "\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n");

    set_status("AI Simplify: DNS " WEB_GEM_HOST " ...");
    rc = net92_dns(WEB_GEM_HOST, ip);
    if (rc != NET92_OK) {
        copy_str(g_last_err, (int)sizeof(g_last_err), "AI Simplify DNS failed");
        g_is_error_page = 1;
        goto cleanup;
    }
    memset(&ws, 0, sizeof(ws));
    ws.is_tls = 1;
    g_peer_ip[0] = ip[0]; g_peer_ip[1] = ip[1]; g_peer_ip[2] = ip[2]; g_peer_ip[3] = ip[3];
    g_peer_port = WEB_GEM_PORT;
    g_is_tls_page = 1;
    g_is_local_file = 0;
    g_tls_cert_ok = 0;

    set_status("AI Simplify: TCP connect ...");
    rc = net92_tcp_connect(&ws.tcp, ip, WEB_GEM_PORT, TCP_TIMEOUT_MS);
    if (rc != NET92_OK) {
        copy_str(g_last_err, (int)sizeof(g_last_err), "AI Simplify TCP failed");
        g_is_error_page = 1;
        goto cleanup;
    }

    set_status("AI Simplify: TLS 1.3 handshake ...");
    rc = tls92_connect(&ws.tls, tls_send_cb, tls_recv_cb, &ws.tcp, WEB_GEM_HOST);
    if (rc != TLS92_OK) {
        copy_str(g_last_err, (int)sizeof(g_last_err), tls92_last_err(ws.tls));
        stream_close(&ws);
        g_is_error_page = 1;
        goto cleanup;
    }
    g_tls_cipher = tls92_cipher_id(ws.tls);
    g_tls_cert_ok = tls92_cert_verified(ws.tls);

    set_status("AI Simplify: Querying Gemini ...");
    sent = 0U; rc = 0;
    while (sent < rpos) {
        chunk = rpos - sent;
        if (chunk > IO_BUF_CAP) chunk = IO_BUF_CAP;
        fcopy_to_near((char *)g_io, lpReq + sent, chunk);
        rc = tls92_send(ws.tls, g_io, chunk);
        if (rc < 0) break;
        sent += chunk;
    }
    fzero(lpReq, rpos);
    if (rc >= 0) {
        sent = 0U;
        while (sent < jpos) {
            chunk = jpos - sent;
            if (chunk > IO_BUF_CAP) chunk = IO_BUF_CAP;
            fcopy_to_near((char *)g_io, lpOut + sent, chunk);
            rc = tls92_send(ws.tls, g_io, chunk);
            if (rc < 0) break;
            sent += chunk;
        }
    }
    total = 0U; lpRaw[0] = '\0';
    while (rc >= 0 && total + 1U < WEB_AI_RAW_CAP) {
        chunk = WEB_AI_RAW_CAP - 1U - total;
        if (chunk > IO_BUF_CAP) chunk = IO_BUF_CAP;
        rc = tls92_recv(ws.tls, g_io, chunk, (total == 0U) ? 18000U : 8000U);
        if (rc > 0) {
            ncopy_to_far(lpRaw + total, (const char *)g_io, (unsigned int)rc);
            total += (unsigned int)rc;
            lpRaw[total] = '\0';
        } else break;
    }
    stream_close(&ws);
    if (total == 0U) {
        copy_str(g_last_err, (int)sizeof(g_last_err), "Empty Gemini response");
        g_is_error_page = 1;
        goto cleanup;
    }

    hdr_end = ai_find_hdr_end_far(lpRaw, total, &hdr_skip);
    status = 0;
    for (i = 0U; i < hdr_end && lpRaw[i] != ' '; i++) {}
    while (i < hdr_end && lpRaw[i] == ' ') i++;
    while (i < hdr_end && lpRaw[i] >= '0' && lpRaw[i] <= '9') {
        status = status * 10 + (lpRaw[i] - '0');
        i++;
    }
    g_http_status = status;
    blen = (hdr_skip > 0U) ? (total - (hdr_end + hdr_skip)) : total;
    ai_scrub_key_far(lpRaw + (hdr_end + hdr_skip), blen);

    if (status == 200) {
        ok_txt = ai_extract_json_text(lpRaw + (hdr_end + hdr_skip), blen, "text", lpOut, WEB_AI_OUT_CAP);
        if (ok_txt) {
            ai_scrub_key_far(lpOut, (unsigned int)lstrlen((LPCSTR)lpOut));
            ai_load_html_far(lpOut, (unsigned int)lstrlen((LPCSTR)lpOut));
            g_ai_page = 1; g_is_welcome = 0; g_is_error_page = 0;
            copy_str(g_title, (int)sizeof(g_title), "AI Simplified");
        } else {
            copy_str(g_last_err, (int)sizeof(g_last_err), "No text in response");
            g_is_error_page = 1;
        }
    } else {
        ok_txt = ai_extract_json_text(lpRaw + (hdr_end + hdr_skip), blen, "message", lpOut, 240U);
        if (!ok_txt) lpOut[0] = '\0';
        ai_scrub_key_far(lpOut, (unsigned int)lstrlen((LPCSTR)lpOut));
        sprintf(err_html, "<html><body><h1>AI Simplify HTTP %d</h1><p>%.180Fs</p></body></html>",
                status, (LPSTR)lpOut);
        raw_load_static(err_html);
        g_is_error_page = 0; g_is_welcome = 0; g_ai_page = 1;
    }

cleanup:
    fzero(lpReq, WEB_AI_REQ_CAP);
    GlobalUnlock(hSrc); GlobalUnlock(hReq); GlobalUnlock(hRaw); GlobalUnlock(hOut);
    GlobalFree(hSrc); GlobalFree(hReq); GlobalFree(hRaw); GlobalFree(hOut);
    relayout_doc(1);
    format_default_status();
    SetCursor(old_cur);
    g_busy = 0;
}

/* ---------- Navigation entry point ---------- */

static void navigate_url(const char *url, int push_hist)
{
    char req_url[256];
    char local_path[192];
    HCURSOR old_cur;
    int rc;

    if (g_busy) return;
    copy_str(req_url, (int)sizeof(req_url), url);
    trim_ws(req_url);
    if (!req_url[0]) return;

    g_busy = 1;
    g_is_welcome = 0;
    g_is_error_page = 0;
    g_render_ok = 0;
    g_hover_url[0] = '\0';
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));

    if (is_local_file_url(req_url, local_path, (int)sizeof(local_path))) {
        rc = load_local_file(local_path);
        if (rc != 0) {
            g_is_error_page = 1;
            copy_str(g_cur_url, (int)sizeof(g_cur_url), local_path);
            raw_reset();
        } else if (push_hist) {
            hist_push(g_cur_url);
        }
    } else {
        rc = fetch_url_with_redirects(req_url);
        if (rc != 0) {
            g_is_error_page = 1;
            raw_reset();
        } else if (push_hist) {
            hist_push(g_cur_url);
        }
    }

    relayout_doc(1);
    if (g_auto_jsclick && g_js_active && g_js_ok) {
        g_auto_jsclick = 0;
        js_run_auto_clicks();
    }
    format_default_status();
    write_diag_log(req_url);

    SetCursor(old_cur);
    g_busy = 0;
}

/* ---------- GDI Painting & Hit-testing ---------- */

static void draw_bevel_rect(HDC hdc, int l, int t, int r, int b, int sunken)
{
    HPEN p_tl, p_br, old_p;

    p_tl = CreatePen(PS_SOLID, 1, sunken ? COL_DKGRAY : COL_WHITE);
    p_br = CreatePen(PS_SOLID, 1, sunken ? COL_WHITE : COL_DKGRAY);
    old_p = (HPEN)SelectObject(hdc, p_tl);
    MoveTo(hdc, l, b - 1); LineTo(hdc, l, t); LineTo(hdc, r - 1, t);
    SelectObject(hdc, p_br);
    MoveTo(hdc, r - 1, t); LineTo(hdc, r - 1, b - 1); LineTo(hdc, l, b - 1);
    SelectObject(hdc, old_p);
    DeleteObject(p_tl);
    DeleteObject(p_br);
}

static unsigned int hit_test_link(int mx, int my)
{
    long doc_y;
    unsigned int i;
    unsigned int href;

    if (!g_css || g_css->span_count == 0U) return 0U;
    if (css_lock(g_css) != 0) return 0U;
    doc_y = (long)my + g_scroll_y;
    href = 0U;
    for (i = 0U; i < g_css->span_count; i++) {
        CSS_SPAN far *sp;
        sp = &g_css->spans[i];
        if (sp->href_idx > 0U &&
            mx >= sp->x && mx <= sp->x + sp->w &&
            doc_y >= sp->y && doc_y <= sp->y + (long)sp->h) {
            href = sp->href_idx;
            break;
        }
    }
    css_unlock(g_css);
    return href;
}

static void paint_box_border_side(HDC hdc, int x1, int y1, int x2, int y2,
                                  int w, COLORREF col)
{
    HPEN p, old_p;
    if (w <= 0) return;
    p = CreatePen(PS_SOLID, w, col);
    old_p = (HPEN)SelectObject(hdc, p);
    MoveTo(hdc, x1, y1);
    LineTo(hdc, x2, y2);
    SelectObject(hdc, old_p);
    DeleteObject(p);
}

static void paint_document(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc, brc;
    HPALETTE old_pal;
    HBRUSH hBg, hFace, hDot;
    HBRUSH old_b;
    HPEN old_p;
    HFONT old_f;
    unsigned int i;
    int view_h;
    int sy, sh;
    char buf[192];
    unsigned int len;

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);
    view_h = rc.bottom - rc.top;

    old_pal = NULL;
    if (g_is_pal_dev && g_hPal) {
        old_pal = SelectPalette(hdc, g_hPal, FALSE);
        RealizePalette(hdc);
    }

    if (!g_css || css_lock(g_css) != 0) {
        hBg = CreateSolidBrush(COL_WHITE);
        FillRect(hdc, &rc, hBg);
        DeleteObject(hBg);
        if (old_pal) SelectPalette(hdc, old_pal, FALSE);
        EndPaint(hWnd, &ps);
        return;
    }

    hBg = CreateSolidBrush(g_css->body_bg.set ? map_col(g_css->body_bg) : COL_WHITE);
    FillRect(hdc, &rc, hBg);
    DeleteObject(hBg);

    /* Pass 1: Paint CSS boxes (backgrounds, borders, cards, tables, buttons, inputs) */
    for (i = 0U; i < g_css->box_count; i++) {
        CSS_BOX far *bx;
        bx = &g_css->boxes[i];
        sy = (int)(bx->y - g_scroll_y);
        sh = bx->h;
        if (sy + sh < -4 || sy > view_h + 4) continue;

        if (bx->kind == CSS_BOX_HR) {
            paint_box_border_side(hdc, bx->x, sy, bx->x + bx->w, sy,
                                  1, bx->bd_col.set ? map_col(bx->bd_col) : COL_RULE);
            continue;
        }
        if (bx->kind == CSS_BOX_BULLET) {
            hDot = CreateSolidBrush(bx->bg.set ? map_col(bx->bg) : COL_BLACK);
            old_b = (HBRUSH)SelectObject(hdc, hDot);
            old_p = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
            Ellipse(hdc, bx->x, sy, bx->x + bx->w, sy + sh);
            SelectObject(hdc, old_p);
            SelectObject(hdc, old_b);
            DeleteObject(hDot);
            continue;
        }
        if (bx->kind == CSS_BOX_BTN) {
            brc.left = bx->x; brc.top = sy; brc.right = bx->x + bx->w; brc.bottom = sy + sh;
            if (bx->bg.set) {
                hFace = CreateSolidBrush(map_col(bx->bg));
                FillRect(hdc, &brc, hFace);
                DeleteObject(hFace);
                if (bx->bd_w[0] > 0 && bx->bd_col.set) {
                    paint_box_border_side(hdc, brc.left, brc.top, brc.right - 1, brc.top, bx->bd_w[0], map_col(bx->bd_col));
                    paint_box_border_side(hdc, brc.right - 1, brc.top, brc.right - 1, brc.bottom - 1, bx->bd_w[1], map_col(bx->bd_col));
                    paint_box_border_side(hdc, brc.right - 1, brc.bottom - 1, brc.left, brc.bottom - 1, bx->bd_w[2], map_col(bx->bd_col));
                    paint_box_border_side(hdc, brc.left, brc.bottom - 1, brc.left, brc.top, bx->bd_w[3], map_col(bx->bd_col));
                } else {
                    draw_bevel_rect(hdc, brc.left, brc.top, brc.right, brc.bottom, 0);
                }
            } else {
                hFace = CreateSolidBrush(COL_FACE);
                FillRect(hdc, &brc, hFace);
                DeleteObject(hFace);
                draw_bevel_rect(hdc, brc.left, brc.top, brc.right, brc.bottom, 0);
            }
            continue;
        }
        if (bx->kind == CSS_BOX_INPUT) {
            HPEN ipen;
            HBRUSH ibr;
            brc.left = bx->x; brc.top = sy; brc.right = bx->x + bx->w; brc.bottom = sy + sh;
            ibr = CreateSolidBrush(bx->bg.set ? map_col(bx->bg) : COL_WHITE);
            ipen = CreatePen(PS_SOLID, 1, RGB(192, 192, 192));
            old_b = (HBRUSH)SelectObject(hdc, ibr);
            old_p = (HPEN)SelectObject(hdc, ipen);
            Rectangle(hdc, brc.left, brc.top, brc.right, brc.bottom);
            SelectObject(hdc, old_p);
            SelectObject(hdc, old_b);
            DeleteObject(ipen);
            DeleteObject(ibr);
            continue;
        }
        if (bx->kind == CSS_BOX_IMG && bx->pad > 0 && bx->pad <= g_img_count && g_hImgs) {
            WEB_IMG_SLOT far *isl;
            isl = (WEB_IMG_SLOT far *)GlobalLock(g_hImgs);
            if (isl) {
                WEB_IMG_SLOT far *sl;
                sl = &isl[bx->pad - 1];
                if (sl->loaded && sl->img.h_dib) {
                    unsigned char far *dib;
                    dib = (unsigned char far *)GlobalLock(sl->img.h_dib);
                    if (dib) {
                        StretchDIBits(hdc, bx->x, sy, bx->w, sh,
                                      0, 0, (int)sl->img.width, (int)sl->img.height,
                                      (LPSTR)(dib + PNG92_HDR_BYTES),
                                      (LPBITMAPINFO)dib,
                                      DIB_RGB_COLORS, SRCCOPY);
                        GlobalUnlock(sl->img.h_dib);
                        GlobalUnlock(g_hImgs);
                        continue;
                    }
                }
                GlobalUnlock(g_hImgs);
            }
        }

        /* Normal / IMG fallback box: rounded if bd_radius >= 3 */
        brc.left = bx->x; brc.top = sy; brc.right = bx->x + bx->w; brc.bottom = sy + sh;
        if (bx->bd_radius >= 3 && bx->bg.set && bx->bd_w[0] == 0) {
            HBRUSH bb;
            bb = CreateSolidBrush(map_col(bx->bg));
            old_p = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
            old_b = (HBRUSH)SelectObject(hdc, bb);
            RoundRect(hdc, brc.left, brc.top, brc.right, brc.bottom,
                      (int)bx->bd_radius * 2, (int)bx->bd_radius * 2);
            SelectObject(hdc, old_b);
            SelectObject(hdc, old_p);
            DeleteObject(bb);
        } else if (bx->bd_radius >= 3 && bx->bg.set && bx->bd_w[0] == bx->bd_w[3] &&
            bx->bd_w[0] == bx->bd_w[1] && bx->bd_w[0] == bx->bd_w[2] && bx->bd_w[0] > 0 &&
            bx->bd_col.set) {
            HPEN bp;
            HBRUSH bb;
            bp = CreatePen(PS_SOLID, (int)bx->bd_w[0], map_col(bx->bd_col));
            bb = CreateSolidBrush(map_col(bx->bg));
            old_p = (HPEN)SelectObject(hdc, bp);
            old_b = (HBRUSH)SelectObject(hdc, bb);
            RoundRect(hdc, brc.left, brc.top, brc.right, brc.bottom,
                      (int)bx->bd_radius * 2, (int)bx->bd_radius * 2);
            SelectObject(hdc, old_b);
            SelectObject(hdc, old_p);
            DeleteObject(bb);
            DeleteObject(bp);
        } else {
            if (bx->bg.set) {
                hFace = CreateSolidBrush(map_col(bx->bg));
                FillRect(hdc, &brc, hFace);
                DeleteObject(hFace);
            }
            if (bx->bd_w[0] > 0) {
                paint_box_border_side(hdc, brc.left, brc.top, brc.right, brc.top,
                                      (int)bx->bd_w[0], bx->bd_col.set ? map_col(bx->bd_col) : COL_RULE);
            }
            if (bx->bd_w[1] > 0) {
                paint_box_border_side(hdc, brc.right - 1, brc.top, brc.right - 1, brc.bottom,
                                      (int)bx->bd_w[1], bx->bd_col.set ? map_col(bx->bd_col) : COL_RULE);
            }
            if (bx->bd_w[2] > 0) {
                paint_box_border_side(hdc, brc.left, brc.bottom - 1, brc.right, brc.bottom - 1,
                                      (int)bx->bd_w[2], bx->bd_col.set ? map_col(bx->bd_col) : COL_RULE);
            }
            if (bx->bd_w[3] > 0) {
                int lw;
                lw = (int)bx->bd_w[3];
                paint_box_border_side(hdc, brc.left + lw / 2, brc.top, brc.left + lw / 2, brc.bottom,
                                      lw, bx->bd_left_col.set ? map_col(bx->bd_left_col) : COL_RULE);
            }
        }
    }

    /* Pass 2: Paint positioned text spans */
    SetBkMode(hdc, TRANSPARENT);
    old_f = (HFONT)SelectObject(hdc, g_fonts[CSS_FONT_BODY]);
    for (i = 0U; i < g_css->span_count; i++) {
        CSS_SPAN far *sp;
        COLORREF fg_col;

        sp = &g_css->spans[i];
        if (sp->kind == CSS_SP_IMG && sp->pad > 0 && sp->pad <= g_img_count && g_hImgs) {
            WEB_IMG_SLOT far *isl;
            int skip_alt;
            skip_alt = 0;
            isl = (WEB_IMG_SLOT far *)GlobalLock(g_hImgs);
            if (isl) {
                skip_alt = isl[sp->pad - 1].loaded;
                GlobalUnlock(g_hImgs);
            }
            if (skip_alt) continue;
        }
        sy = (int)(sp->y - g_scroll_y);
        sh = sp->h;
        if (sy + sh < -4 || sy > view_h + 4) continue;
        len = sp->text_len;
        if (len == 0U) continue;
        if (len >= (unsigned int)sizeof(buf)) len = (unsigned int)sizeof(buf) - 1U;
        fcopy_to_near(buf, g_css->span_text + sp->text_off, len);
        buf[len] = '\0';
        {
            unsigned int bi;
            for (bi = 0U; bi < len; bi++) {
                if ((unsigned char)buf[bi] < 0x20U) buf[bi] = ' ';
            }
        }

        if (sp->bg.set && sp->kind == CSS_SP_TEXT) {
            brc.left = sp->x - 1;
            brc.top = sy + 1;
            brc.right = sp->x + sp->w + 1;
            brc.bottom = sy + sh - 1;
            hFace = CreateSolidBrush(map_col(sp->bg));
            FillRect(hdc, &brc, hFace);
            DeleteObject(hFace);
        }

        SelectObject(hdc, font_for_id(sp->font_id));
        fg_col = sp->fg.set ? map_col(sp->fg) : COL_BLACK;
        SetTextColor(hdc, fg_col);
        if (sp->kind == CSS_SP_INPUT || sp->kind == CSS_SP_IMG) {
            brc.left = sp->x; brc.top = sy; brc.right = sp->x + sp->w; brc.bottom = sy + sh;
            ExtTextOut(hdc, sp->x, sy, ETO_CLIPPED, &brc, (LPSTR)buf, (int)len, NULL);
        } else {
            TextOut(hdc, sp->x, sy, (LPSTR)buf, (int)len);
            if ((sp->flags & CSS_SPF_UNDERLINE) && sp->font_id != CSS_FONT_LINK) {
                paint_box_border_side(hdc, sp->x, sy + sh - 2, sp->x + sp->w, sy + sh - 2, 1, fg_col);
            }
        }
    }

    SelectObject(hdc, old_f);
    css_unlock(g_css);
    if (old_pal) SelectPalette(hdc, old_pal, FALSE);
    EndPaint(hWnd, &ps);
}

/* ---------- Document child window procedure ---------- */

static void scroll_by(HWND hWnd, long delta)
{
    RECT rc;
    long max_scroll;
    int view_h;

    GetClientRect(hWnd, &rc);
    view_h = rc.bottom - rc.top;
    max_scroll = g_doc_height - (long)view_h;
    if (max_scroll < 0L) max_scroll = 0L;
    g_scroll_y += delta;
    if (g_scroll_y < 0L) g_scroll_y = 0L;
    if (g_scroll_y > max_scroll) g_scroll_y = max_scroll;
    sync_scrollbar(hWnd);
    InvalidateRect(hWnd, NULL, FALSE);
}

long FAR PASCAL _export DocProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    RECT rc;
    int view_h;
    long max_scroll;
    int pos;
    unsigned int href;
    char target[256];
    char msgbuf[192];

    switch (msg) {
    case WM_PAINT:
        paint_document(hWnd);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        GetClientRect(hWnd, &rc);
        if (rc.right - rc.left != g_last_layout_w && g_raw_len > 0UL) {
            relayout_doc(0);
        } else {
            sync_scrollbar(hWnd);
        }
        return 0;

    case WM_VSCROLL:
        GetClientRect(hWnd, &rc);
        view_h = rc.bottom - rc.top;
        if (view_h < 40) view_h = 40;
        max_scroll = g_doc_height - (long)view_h;
        if (max_scroll < 0L) max_scroll = 0L;
        switch (wParam) {
        case SB_LINEUP:      scroll_by(hWnd, -24L); break;
        case SB_LINEDOWN:    scroll_by(hWnd, 24L); break;
        case SB_PAGEUP:      scroll_by(hWnd, -(long)(view_h - 32)); break;
        case SB_PAGEDOWN:    scroll_by(hWnd, (long)(view_h - 32)); break;
        case SB_TOP:         scroll_by(hWnd, -max_scroll); break;
        case SB_BOTTOM:      scroll_by(hWnd, max_scroll); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            pos = (int)LOWORD(lParam);
            if (max_scroll <= 30000L) g_scroll_y = (long)pos;
            else g_scroll_y = ((long)pos * max_scroll) / 30000L;
            sync_scrollbar(hWnd);
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        }
        return 0;

    case WM_KEYDOWN:
        GetClientRect(hWnd, &rc);
        view_h = rc.bottom - rc.top;
        switch (wParam) {
        case VK_UP:    scroll_by(hWnd, -24L); return 0;
        case VK_DOWN:  scroll_by(hWnd, 24L); return 0;
        case VK_PRIOR: scroll_by(hWnd, -(long)(view_h - 32)); return 0;
        case VK_NEXT:  scroll_by(hWnd, (long)(view_h - 32)); return 0;
        case VK_HOME:  scroll_by(hWnd, -g_doc_height); return 0;
        case VK_END:   scroll_by(hWnd, g_doc_height); return 0;
        }
        break;

    case WM_MOUSEMOVE:
        href = hit_test_link((int)LOWORD(lParam), (int)HIWORD(lParam));
        if (href > 0U && doc_get_link(href, target, (int)sizeof(target))) {
            if (strcmp(g_hover_url, target) != 0) {
                copy_str(g_hover_url, (int)sizeof(g_hover_url), target);
                sprintf(msgbuf, "Link: %.175s", target);
                set_status(msgbuf);
            }
        } else if (g_hover_url[0]) {
            g_hover_url[0] = '\0';
            format_default_status();
        }
        return 0;

    case WM_LBUTTONDOWN:
        SetFocus(hWnd);
        {
            int jnode;
            jnode = hit_test_js_node((int)LOWORD(lParam), (int)HIWORD(lParam));
            if (jnode >= 0 && js_fire_node_click((unsigned int)jnode) > 0) {
                return 0;
            }
        }
        href = hit_test_link((int)LOWORD(lParam), (int)HIWORD(lParam));
        if (href > 0U && doc_get_link(href, target, (int)sizeof(target))) {
            navigate_url(target, 1);
            return 0;
        }
        if (g_form_action[0] && g_css && css_lock(g_css) == 0) {
            int mx, my;
            long doc_y;
            unsigned int si;
            int hit_submit;
            mx = (int)LOWORD(lParam);
            my = (int)HIWORD(lParam);
            doc_y = (long)my + g_scroll_y;
            hit_submit = 0;
            for (si = 0U; si < g_css->span_count; si++) {
                CSS_SPAN far *sp;
                sp = &g_css->spans[si];
                if (sp->kind == CSS_SP_BTN &&
                    mx >= sp->x - 6 && mx <= sp->x + sp->w + 10 &&
                    doc_y >= sp->y - 6 && doc_y <= sp->y + (long)sp->h + 6) {
                    hit_submit = 1;
                    break;
                }
            }
            css_unlock(g_css);
            if (hit_submit) {
                submit_active_form();
            }
        }
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

/* ---------- Main window layout, painting & WndProc ---------- */

static void create_fonts(void)
{
    g_fonts[CSS_FONT_UI]     = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    g_fonts[CSS_FONT_UI_BOLD]= CreateFont(-12, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    g_fonts[CSS_FONT_BODY]   = CreateFont(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fonts[CSS_FONT_BOLD]   = CreateFont(-14, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fonts[CSS_FONT_ITALIC] = CreateFont(-14, 0, 0, 0, FW_NORMAL, 1, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fonts[CSS_FONT_LINK]   = CreateFont(-14, 0, 0, 0, FW_NORMAL, 0, 1, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fonts[CSS_FONT_H1]     = CreateFont(-22, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fonts[CSS_FONT_H2]     = CreateFont(-18, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fonts[CSS_FONT_H3]     = CreateFont(-15, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fonts[CSS_FONT_CODE]   = CreateFont(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          FIXED_PITCH | FF_MODERN, "Courier New");
    g_fonts[CSS_FONT_SMALL]  = CreateFont(-11, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                          DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
}

static void destroy_fonts(void)
{
    int i;
    for (i = 0; i < CSS_FONT_COUNT; i++) {
        if (g_fonts[i]) { DeleteObject(g_fonts[i]); g_fonts[i] = NULL; }
    }
}

static void layout_main(HWND hWnd)
{
    RECT rc;
    int w, h, btn_block, url_w, x, doc_h;

    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    btn_block = 29 + 3 + 28 + 3 + 48 + 3 + 40 + 3 + 52 + 3 + 48 + 3 + 28 + 3 + 44 + 3 + 50 + 4;
    url_w = w - btn_block;
    if (url_w < 80) url_w = 80;

    MoveWindow(g_hBack, 4, 4, 22, 24, TRUE);
    MoveWindow(g_hUrl, 29, 5, url_w, 22, TRUE);
    x = 32 + url_w;
    MoveWindow(GetDlgItem(hWnd, ID_GO),          x, 4, 28, 24, TRUE); x += 31;
    MoveWindow(GetDlgItem(hWnd, ID_GOOGLE),      x, 4, 48, 24, TRUE); x += 51;
    MoveWindow(GetDlgItem(hWnd, ID_MSFT),        x, 4, 40, 24, TRUE); x += 43;
    MoveWindow(GetDlgItem(hWnd, ID_CHATGPT),     x, 4, 52, 24, TRUE); x += 55;
    MoveWindow(GetDlgItem(hWnd, ID_EXAMPLE),     x, 4, 48, 24, TRUE); x += 51;
    MoveWindow(GetDlgItem(hWnd, ID_AI_SIMPLIFY), x, 4, 28, 24, TRUE); x += 31;
    MoveWindow(g_hJsBtn,                         x, 4, 44, 24, TRUE); x += 47;
    MoveWindow(g_hConBtn,                        x, 4, 50, 24, TRUE);

    if (g_con_open && g_hCon) {
        doc_h = h - TOOLBAR_H - STATUS_H - CON_H - 10;
        if (doc_h < 40) doc_h = 40;
        MoveWindow(g_hDoc, 5, TOOLBAR_H + 2, w - 10, doc_h, TRUE);
        MoveWindow(g_hCon, 5, TOOLBAR_H + doc_h + 6, w - 10, CON_H, TRUE);
        ShowWindow(g_hCon, SW_SHOW);
    } else {
        doc_h = h - TOOLBAR_H - STATUS_H - 6;
        if (doc_h < 40) doc_h = 40;
        MoveWindow(g_hDoc, 5, TOOLBAR_H + 2, w - 10, doc_h, TRUE);
        if (g_hCon) ShowWindow(g_hCon, SW_HIDE);
    }
}

static void paint_main_chrome(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc, src;
    HBRUSH hFace, hLock;
    HPEN pPen, old_p;
    HFONT old_f;
    int w, h, sy;
    COLORREF lock_col;

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;

    hFace = CreateSolidBrush(COL_FACE);
    FillRect(hdc, &rc, hFace);
    DeleteObject(hFace);

    draw_bevel_rect(hdc, 3, TOOLBAR_H, w - 3, h - STATUS_H - 2, 1);
    sy = h - STATUS_H;
    draw_bevel_rect(hdc, 3, sy + 2, w - 3, h - 2, 1);

    if (g_is_error_page) lock_col = COL_ERR_RED;
    else if (g_is_tls_page || g_is_welcome) lock_col = COL_TLS_GREEN;
    else lock_col = COL_HTTP_AMBER;

    hLock = CreateSolidBrush(lock_col);
    src.left = 10; src.top = sy + 10; src.right = 19; src.bottom = sy + 18;
    FillRect(hdc, &src, hLock);
    DeleteObject(hLock);
    pPen = CreatePen(PS_SOLID, 1, lock_col);
    old_p = (HPEN)SelectObject(hdc, pPen);
    if (g_is_tls_page || g_is_welcome) {
        MoveTo(hdc, 12, sy + 10); LineTo(hdc, 12, sy + 6);
        LineTo(hdc, 16, sy + 6);  LineTo(hdc, 16, sy + 10);
    }
    SelectObject(hdc, old_p);
    DeleteObject(pPen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, g_is_error_page ? COL_ERR_RED : COL_BLACK);
    old_f = (HFONT)SelectObject(hdc, g_fonts[CSS_FONT_UI]);
    src.left = 24; src.top = sy + 4; src.right = w - 6; src.bottom = h - 3;
    ExtTextOut(hdc, 24, sy + 6, ETO_CLIPPED, &src,
               (LPSTR)g_status, (int)strlen(g_status), NULL);
    SelectObject(hdc, old_f);
    EndPaint(hWnd, &ps);
}

static void init_doc_pools(void)
{
    g_hHrefs    = GlobalAlloc(GMEM_MOVEABLE, (DWORD)HREF_POOL_CAP);
    g_hLinkOffs = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)MAX_LINKS * (DWORD)sizeof(unsigned int));
    g_hHist     = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)MAX_HISTORY * (DWORD)HIST_URL_CAP);
    g_hConBuf   = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)WEB_CON_CAP);
    g_hImgs     = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)WEB_MAX_IMGS * (DWORD)sizeof(WEB_IMG_SLOT));
    g_hH5Doc    = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(H5_DOC));
    g_hCssCtx   = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(CSS_CTX));
    if (g_hH5Doc) {
        g_h5 = (H5_DOC far *)GlobalLock(g_hH5Doc);
        if (g_h5) h5_init(g_h5);
    }
    if (g_hCssCtx) {
        g_css = (CSS_CTX far *)GlobalLock(g_hCssCtx);
        if (g_css) css_init(g_css);
    }
}

static void free_doc_pools(void)
{
    js_free_all();
    free_page_imgs();
    if (g_hImgs)     { GlobalFree(g_hImgs);     g_hImgs = NULL; }
    if (g_h5) { h5_free(g_h5); g_h5 = NULL; }
    if (g_hH5Doc) { GlobalUnlock(g_hH5Doc); GlobalFree(g_hH5Doc); g_hH5Doc = NULL; }
    if (g_css) { css_free(g_css); g_css = NULL; }
    if (g_hCssCtx) { GlobalUnlock(g_hCssCtx); GlobalFree(g_hCssCtx); g_hCssCtx = NULL; }
    if (g_hPal) { DeleteObject(g_hPal); g_hPal = NULL; }
    if (g_hHrefs)    { GlobalFree(g_hHrefs);    g_hHrefs = NULL; }
    if (g_hLinkOffs) { GlobalFree(g_hLinkOffs); g_hLinkOffs = NULL; }
    if (g_hHist)     { GlobalFree(g_hHist);     g_hHist = NULL; }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char url[256];
    HWND hBtn;
    HDC hdc;

    switch (msg) {
    case WM_CREATE:
        g_hMain = hWnd;
        hdc = GetDC(hWnd);
        if (hdc) {
            g_is_pal_dev = (GetDeviceCaps(hdc, RASTERCAPS) & RC_PALETTE) ? 1 : 0;
            ReleaseDC(hWnd, hdc);
        }
        create_fonts();
        init_doc_pools();

        g_hBack = CreateWindow("BUTTON", "<", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_DISABLED,
                               4, 4, 24, 24, hWnd, (HMENU)ID_BACK, g_hInst, NULL);
        SendMessage(g_hBack, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);

        g_hUrl = CreateWindow("EDIT", "https://www.google.com/",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                              31, 5, 360, 22, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        SendMessage(g_hUrl, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);

        hBtn = CreateWindow("BUTTON", "Go", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                            394, 4, 34, 24, hWnd, (HMENU)ID_GO, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);
        hBtn = CreateWindow("BUTTON", "Google", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            431, 4, 52, 24, hWnd, (HMENU)ID_GOOGLE, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);
        hBtn = CreateWindow("BUTTON", "MSFT", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            486, 4, 44, 24, hWnd, (HMENU)ID_MSFT, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);
        hBtn = CreateWindow("BUTTON", "ChatGPT", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            533, 4, 58, 24, hWnd, (HMENU)ID_CHATGPT, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);
        hBtn = CreateWindow("BUTTON", "Example", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            594, 4, 58, 24, hWnd, (HMENU)ID_EXAMPLE, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);
        hBtn = CreateWindow("BUTTON", "AI", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            655, 4, 28, 24, hWnd, (HMENU)ID_AI_SIMPLIFY, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);
        g_hJsBtn = CreateWindow("BUTTON", "JS:off", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                686, 4, 44, 24, hWnd, (HMENU)ID_JS_TOGGLE, g_hInst, NULL);
        SendMessage(g_hJsBtn, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);
        g_hConBtn = CreateWindow("BUTTON", "Console", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                 733, 4, 50, 24, hWnd, (HMENU)ID_CON_TOGGLE, g_hInst, NULL);
        SendMessage(g_hConBtn, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_UI], FALSE);

        g_hDoc = CreateWindow("Web92DocClass", "",
                              WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP,
                              5, TOOLBAR_H + 2, 680, 400, hWnd, (HMENU)ID_DOC, g_hInst, NULL);

        g_hCon = CreateWindow("EDIT", "",
                              WS_CHILD | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                              5, 440, 680, CON_H, hWnd, (HMENU)ID_CON_EDIT, g_hInst, NULL);
        SendMessage(g_hCon, WM_SETFONT, (WPARAM)g_fonts[CSS_FONT_CODE], FALSE);
        if (g_auto_con) g_con_open = 1;

        layout_main(hWnd);
        raw_load_static_far(g_welcome_html);
        g_is_welcome = 1;
        g_is_tls_page = 0;
        g_is_local_file = 0;
        copy_str(g_base_scheme, (int)sizeof(g_base_scheme), "https");
        copy_str(g_base_host, (int)sizeof(g_base_host), "web92.local");
        g_base_port = 443U;
        copy_str(g_base_path, (int)sizeof(g_base_path), "/");
        relayout_doc(1);
        format_default_status();

        if (g_startup_url[0]) {
            SetWindowText(g_hUrl, (LPSTR)g_startup_url);
            SetTimer(hWnd, ID_TIMER_NAV, 180, NULL);
        }
        return 0;

    case WM_QUERYNEWPALETTE:
        if (g_is_pal_dev && g_hPal) {
            int changed;
            HPALETTE old_pal;
            hdc = GetDC(g_hDoc ? g_hDoc : hWnd);
            old_pal = SelectPalette(hdc, g_hPal, FALSE);
            changed = RealizePalette(hdc);
            SelectPalette(hdc, old_pal, FALSE);
            ReleaseDC(g_hDoc ? g_hDoc : hWnd, hdc);
            if (changed && g_hDoc) InvalidateRect(g_hDoc, NULL, FALSE);
            return changed;
        }
        break;

    case WM_PALETTECHANGED:
        if ((HWND)wParam != hWnd && g_is_pal_dev && g_hPal && g_hDoc) {
            InvalidateRect(g_hDoc, NULL, FALSE);
        }
        break;

    case WM_TIMER:
        if (wParam == ID_TIMER_NAV) {
            KillTimer(hWnd, ID_TIMER_NAV);
            if (g_startup_url[0]) {
                copy_str(url, (int)sizeof(url), g_startup_url);
                g_startup_url[0] = '\0';
                navigate_url(url, 1);
            }
            return 0;
        }
        if (wParam == ID_TIMER_JS) {
            if (!g_js_in_tick && !g_busy && g_js_active && g_js_ok && g_dom && g_js && g_h5) {
                g_js_in_tick = 1;
                g_js_dirty = 0;
                g_js_title_dirty = 0;
                if (h5_lock(g_h5) == 0) {
                    (void)j9dom_tick(g_dom, GetTickCount());
                    g_js_steps = j9_steps(g_js);
                    h5_unlock(g_h5);
                }
                if (g_js_dirty) js_reflow_now();
                if (g_js_title_dirty) { update_window_title(); g_js_title_dirty = 0; }
                g_js_in_tick = 0;
            }
            return 0;
        }
        break;

    case WM_SIZE:
        layout_main(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_PAINT:
        paint_main_chrome(hWnd);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BACK:
            if (hist_get_prev(url, (int)sizeof(url))) navigate_url(url, 0);
            return 0;
        case ID_GO:
            GetWindowText(g_hUrl, (LPSTR)url, (int)sizeof(url));
            navigate_url(url, 1);
            return 0;
        case ID_GOOGLE:
            navigate_url("https://www.google.com/", 1);
            return 0;
        case ID_MSFT:
            navigate_url("https://www.microsoft.com/en-us/", 1);
            return 0;
        case ID_CHATGPT:
            navigate_url("https://chatgpt.com/", 1);
            return 0;
        case ID_EXAMPLE:
            navigate_url("https://example.com/", 1);
            return 0;
        case ID_AI_SIMPLIFY:
            do_ai_simplify();
            return 0;
        case ID_JS_TOGGLE:
            g_js_user_mode = g_js_active ? 0 : 1;
            update_js_btn_label();
            if (!g_is_welcome && !g_is_error_page && g_raw_len > 0UL) {
                relayout_doc(1);
                format_default_status();
            }
            return 0;
        case ID_CON_TOGGLE:
            g_con_open = !g_con_open;
            layout_main(hWnd);
            if (g_con_open) con_sync_ui();
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;
        }
        break;

    case WM_DESTROY:
        raw_free_all();
        free_doc_pools();
        destroy_fonts();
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
    int i, cmd_len;

    g_hInst = hInst;
    g_roots_loaded = tls92_load_win16_roots(hInst);
    if (g_roots_loaded < 0) g_roots_loaded = 0;
    load_key_from_dos_env();
    g_startup_url[0] = '\0';
    g_auto_jsclick = 0;
    g_auto_con = 0;
    if (lpCmd && lpCmd[0]) {
        char raw_cmd[256];
        char *p;
        i = 0; cmd_len = 0;
        while (lpCmd[i] && cmd_len < (int)sizeof(raw_cmd) - 1) {
            raw_cmd[cmd_len++] = lpCmd[i++];
        }
        raw_cmd[cmd_len] = '\0';
        trim_ws(raw_cmd);
        p = raw_cmd;
        while (*p) {
            char tok[256];
            int tlen;
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) break;
            tlen = 0;
            if (*p == '"') {
                p++;
                while (*p && *p != '"' && tlen < (int)sizeof(tok) - 1) tok[tlen++] = *p++;
                if (*p == '"') p++;
            } else {
                while (*p && *p != ' ' && *p != '\t' && tlen < (int)sizeof(tok) - 1) tok[tlen++] = *p++;
            }
            tok[tlen] = '\0';
            if (ci_equals(tok, "/jsclick") || ci_equals(tok, "-jsclick")) {
                g_auto_jsclick = 1;
            } else if (ci_equals(tok, "/con") || ci_equals(tok, "-con")) {
                g_auto_con = 1;
            } else if (!g_startup_url[0]) {
                copy_str(g_startup_url, (int)sizeof(g_startup_url), tok);
            }
        }
    }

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
        wc.lpszClassName = "Web92Class";
        RegisterClass(&wc);

        wc.lpfnWndProc = DocProc;
        wc.hIcon = NULL;
        wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        wc.lpszClassName = "Web92DocClass";
        RegisterClass(&wc);

        wc.lpfnWndProc = KeyDlgProc;
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = "Web92KeyDlgClass";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("Web92Class", "Web92 - HTML5/CSS3/JS92 TLS 1.3 Browser",
                        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                        28, 18, 744, 548,
                        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && GetFocus() == g_hUrl) {
            SendMessage(hWnd, WM_COMMAND, ID_GO, 0L);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
