/*
 * web92.c - Windows 3.1 Future Edition Native HTTPS (TLS 1.3) & HTTP/1.1 Browser
 *
 * Connects DIRECTLY over NE2000 ISA Ethernet + net92 TCP/IP + tls92 TLS 1.3.
 * Zero proxy, zero COM ports. Pure ANSI C89 / Microsoft C 6.0 (-AM).
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/* Control IDs */
#define ID_BACK       100
#define ID_URL        101
#define ID_GO         102
#define ID_GOOGLE     103
#define ID_MSFT       104
#define ID_CHATGPT     105
#define ID_EXAMPLE     106
#define ID_DOC         107
#define ID_AI_SIMPLIFY 108
#define ID_TIMER_NAV   201
#define ID_KEY_EDIT    301
#define ID_KEY_OK      302
#define ID_KEY_CLR     303
#define ID_KEY_CANCEL  304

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
#define IO_BUF_CAP       2048U
#define HLINE_CAP        1024U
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

/* Far document model limits (each allocation < 64 KB) */
#define MAX_SPANS        2400U
#define MAX_LINES        1600U
#define MAX_LINKS        512U
#define TEXT_POOL_CAP    64000U
#define HREF_POOL_CAP    32768U

/* Span style flags */
#define ST_NORMAL        0
#define ST_H1            1
#define ST_H2            2
#define ST_H3            3
#define ST_BOLD          4
#define ST_ITALIC        5
#define ST_CODE          6
#define ST_LINK          7
#define ST_BTN           8
#define ST_INPUT         9
#define ST_META          10
#define ST_IMG           11
#define ST_SMALL         12
#define ST_FLAG_LINK     0x80

/* Line kinds */
#define LK_TEXT          0
#define LK_HR            1
#define LK_BULLET        2
#define LK_SPACE         3
#define LK_BANNER        4

/* Raw-text skip modes */
#define SKIP_NONE        0
#define SKIP_SCRIPT      1
#define SKIP_STYLE       2
#define SKIP_SVG         3
#define SKIP_NOSCRIPT    4
#define SKIP_COMMENT     5

/* Document margin / layout constants */
#define DOC_MARGIN_X     14
#define DOC_MARGIN_TOP   10
#define DOC_MARGIN_BOT   18
#define TOOLBAR_H        32
#define STATUS_H         24
#define HIST_URL_CAP     256

/* Colors (exact Win31 20-color static palette entries for crisp 256-color rendering) */
#define COL_WHITE        RGB(255, 255, 255)
#define COL_FACE         RGB(192, 192, 192)
#define COL_DKGRAY       RGB(128, 128, 128)
#define COL_SHADOW       RGB(128, 128, 128)
#define COL_BLACK        RGB(0, 0, 0)
#define COL_TEXT         RGB(0, 0, 0)
#define COL_H1           RGB(0, 0, 128)
#define COL_H2           RGB(0, 0, 128)
#define COL_H3           RGB(0, 0, 0)
#define COL_LINK         RGB(0, 0, 255)
#define COL_MUTED        RGB(128, 128, 128)
#define COL_CODE_BG      RGB(192, 192, 192)
#define COL_CODE_FG      RGB(0, 0, 0)
#define COL_BANNER_BG    RGB(192, 192, 192)
#define COL_BANNER_BD    RGB(128, 128, 128)
#define COL_TLS_GREEN    RGB(0, 128, 0)
#define COL_HTTP_AMBER   RGB(128, 128, 0)
#define COL_ERR_RED      RGB(128, 0, 0)
#define COL_RULE         RGB(128, 128, 128)
#define COL_IMG_BG       RGB(192, 192, 192)

/* Packed far structures */
typedef struct {
    unsigned int text_off;
    unsigned int text_len;
    unsigned int href_idx;
    unsigned int x;
    unsigned int w;
    unsigned char style;
    unsigned char pad;
} DOC_SPAN;

typedef struct {
    unsigned int first_span;
    unsigned int span_count;
    long y;
    unsigned int height;
    unsigned int indent;
    unsigned char kind;
    unsigned char flags;
} DOC_LINE;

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
    char location[320];
    char content_type[80];
    char content_enc[32];
    char server[64];
} HTTP_RESP;

/* Layout parser state (passed by pointer or kept in single static struct) */
typedef struct {
    HDC hdc;
    int doc_w;
    int cur_x;
    long cur_y;
    unsigned int cur_indent;
    unsigned int line_h;
    unsigned int first_span_on_line;
    unsigned char cur_kind;
    unsigned char base_style;
    unsigned int active_href;
    int bold_depth;
    int italic_depth;
    int code_depth;
    int pre_depth;
    int btn_depth;
    int list_depth;
    int in_head;
    int in_title;
    int in_link;
    int skip_mode;
    int svg_depth;
    int last_space;
    int line_has_content;
    int blank_count;
    int visible_chars;
    int has_html_tag;
    char word[128];
    int word_len;
    char btn_buf[64];
    char btn_aria[64];
    int btn_len;
    char last_char;
    unsigned char cur_style_word;
    unsigned int cur_href_word;
    int title_len;
    int meta_len;
} LAYOUT_ST;

/* Global UI handles and fonts */
static HINSTANCE g_hInst = NULL;
static HWND g_hMain = NULL;
static HWND g_hBack = NULL;
static HWND g_hUrl = NULL;
static HWND g_hDoc = NULL;
static HWND g_hKeyDlg = NULL;
static HWND g_hKeyEdit = NULL;

static HFONT g_fUI = NULL;
static HFONT g_fBody = NULL;
static HFONT g_fBold = NULL;
static HFONT g_fItalic = NULL;
static HFONT g_fLink = NULL;
static HFONT g_fH1 = NULL;
static HFONT g_fH2 = NULL;
static HFONT g_fH3 = NULL;
static HFONT g_fCode = NULL;
static HFONT g_fSmall = NULL;

/* Paged far raw buffer */
static HGLOBAL g_raw_pages[MAX_RAW_PAGES];
static int g_raw_locked_idx = -1;
static unsigned char far *g_raw_locked_ptr = NULL;
static unsigned long g_raw_len = 0UL;
static int g_raw_truncated = 0;

/* Far document layout pools */
static HGLOBAL g_hSpans = NULL;
static HGLOBAL g_hLines = NULL;
static HGLOBAL g_hText = NULL;
static HGLOBAL g_hHrefs = NULL;
static HGLOBAL g_hLinkOffs = NULL;
static HGLOBAL g_hHist = NULL;

static unsigned int g_span_count = 0U;
static unsigned int g_line_count = 0U;
static unsigned int g_text_used = 0U;
static unsigned int g_href_used = 0U;
static unsigned int g_link_count = 0U;
static long g_doc_height = 0L;
static long g_scroll_y = 0L;
static int g_last_layout_w = 0;

/* Compact near buffers */
static unsigned char g_io[IO_BUF_CAP];
static char g_hline[HLINE_CAP];
static char g_status[200];
static char g_hover_url[256];
static char g_cur_url[320];
static char g_startup_url[256];
static char g_base_scheme[8];
static char g_base_host[128];
static unsigned int g_base_port = 443U;
static char g_base_path[256];
static char g_title[96];
static char g_meta_desc[280];
static char g_ctype[80];
static char g_cenc[32];
static char g_server[64];
static char g_last_err[128];
static unsigned char g_peer_ip[4];
static unsigned int g_peer_port = 0U;
static int g_http_status = 0;
static int g_is_tls_page = 0;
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
static LAYOUT_ST g_lay;

static const char g_welcome_html[] =
    "<html><head><title>Welcome to Web92</title></head><body>"
    "<h1>Web92 &mdash; Windows 3.1 Future Edition</h1>"
    "<p>Native <b>TLS 1.3</b> &amp; <b>HTTP/1.1</b> Web Browser running directly inside "
    "16-bit Windows 3.1 over NE2000 ISA Ethernet (<code>0x300</code>) with zero proxy.</p>"
    "<hr>"
    "<h2>Quick Destinations</h2>"
    "<ul>"
    "<li><a href=\"https://www.google.com/\">Google</a> &mdash; https://www.google.com/</li>"
    "<li><a href=\"https://www.microsoft.com/en-us/\">Microsoft</a> &mdash; https://www.microsoft.com/en-us/</li>"
    "<li><a href=\"https://chatgpt.com/\">ChatGPT</a> &mdash; https://chatgpt.com/</li>"
    "<li><a href=\"https://example.com/\">Example Domain</a> &mdash; https://example.com/</li>"
    "</ul>"
    "<hr>"
    "<h2>Protocol Stack</h2>"
    "<ul>"
    "<li>Transport: Direct TCP/IP via clean-room <code>net92</code> (NE2000 polling + DNS UDP/53)</li>"
    "<li>Security: RFC 8446 <b>TLS 1.3</b> via <code>tls92</code> (X25519 + ChaCha20-Poly1305 + SHA-256)</li>"
    "<li>Trust: Full <b>X.509 v3 chain</b> + CertificateVerify + SAN/wildcard + DOS RTC (ISRG X1, GTS R1, DigiCert G2)</li>"
    "<li>AI Simplify: Sequential TLS 1.3 call to Gemini distills any fetched page into crisp 1992 HTML 2.0</li>"
    "<li>HTTP: HTTP/1.1, <code>Connection: close</code>, <code>Accept-Encoding: identity</code>, chunked decoder, 3 redirects</li>"
    "</ul>"
    "<p><small>Tip: Enter any hostname (defaults to https://) or click a link above. "
    "Use Up/Down/PgUp/PgDn to scroll.</small></p>"
    "</body></html>";

/* ---------- Small string and memory helpers (C89, near/far safe) ---------- */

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
        if (!s[i] || !ci_eq_char(s[i], prefix[i])) {
            return 0;
        }
    }
    return 1;
}

static int ci_equals(const char *a, const char *b)
{
    int i;
    for (i = 0; a[i] || b[i]; i++) {
        if (!ci_eq_char(a[i], b[i])) {
            return 0;
        }
    }
    return 1;
}

static int ci_contains(const char *hay, const char *needle)
{
    int i;
    if (!needle[0]) return 1;
    for (i = 0; hay[i]; i++) {
        if (ci_starts_with(hay + i, needle)) {
            return 1;
        }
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
        for (i = 0; s[start + i]; i++) {
            s[i] = s[start + i];
        }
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
    for (i = 0U; i < len; i++) {
        dst[i] = src[i];
    }
}

static void ncopy_to_far(char far *dst, const char *src, unsigned int len)
{
    unsigned int i;
    for (i = 0U; i < len; i++) {
        dst[i] = src[i];
    }
}

static void fzero(void far *ptr, unsigned int len)
{
    unsigned char far *p;
    unsigned int i;
    p = (unsigned char far *)ptr;
    for (i = 0U; i < len; i++) {
        p[i] = 0;
    }
}

/* ---------- Paged far raw HTML buffer ---------- */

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
    if (idx < 0 || idx >= MAX_RAW_PAGES) {
        return NULL;
    }
    if (g_raw_locked_idx == idx && g_raw_locked_ptr) {
        return g_raw_locked_ptr;
    }
    raw_unlock_cache();
    if (!g_raw_pages[idx]) {
        if (!allow_alloc) {
            return NULL;
        }
        g_raw_pages[idx] = GlobalAlloc(GMEM_MOVEABLE, (DWORD)RAW_PAGE_SIZE);
        if (!g_raw_pages[idx]) {
            return NULL;
        }
    }
    g_raw_locked_ptr = (unsigned char far *)GlobalLock(g_raw_pages[idx]);
    if (!g_raw_locked_ptr) {
        return NULL;
    }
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

static void raw_load_static(const char *s)
{
    unsigned int i;
    raw_reset();
    for (i = 0U; s[i]; i++) {
        if (!raw_append_byte((unsigned char)s[i])) {
            break;
        }
    }
    raw_unlock_cache();
}

/* ---------- Status bar & history ---------- */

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
    char buf[200];
    if (g_is_welcome) {
        if (g_roots_loaded > 0) {
            sprintf(buf, "Ready | TLS 1.3 X.509 OK (%d CAs) | NE2000 0x300", g_roots_loaded);
        } else {
            copy_str(buf, (int)sizeof(buf), "Ready | TLS 1.3 (no-CA-verify) | NE2000 0x300");
        }
        set_status(buf);
        return;
    }
    if (g_is_error_page) {
        sprintf(buf, "Error | %.150s", g_last_err);
        set_status(buf);
        return;
    }
    if (g_is_tls_page) {
        if (g_tls_cert_ok) {
            sprintf(buf, "%sTLS 1.3 X.509 OK | HTTP %d | %lu B%s | %u.%u.%u.%u:%u",
                    g_ai_page ? "AI Simplified | " : "",
                    g_http_status, g_raw_len, g_raw_truncated ? "+trunc" : "",
                    g_peer_ip[0], g_peer_ip[1], g_peer_ip[2], g_peer_ip[3], g_peer_port);
        } else {
            sprintf(buf, "%sTLS 1.3 (0x%04X, no-CA-verify) | HTTP %d | %lu B%s | %u.%u.%u.%u:%u",
                    g_ai_page ? "AI Simplified | " : "",
                    g_tls_cipher ? g_tls_cipher : 0x1303,
                    g_http_status, g_raw_len, g_raw_truncated ? "+trunc" : "",
                    g_peer_ip[0], g_peer_ip[1], g_peer_ip[2], g_peer_ip[3], g_peer_port);
        }
    } else {
        sprintf(buf, "HTTP/1.1 (plaintext) | HTTP %d | %lu B%s | %u.%u.%u.%u:%u",
                g_http_status, g_raw_len, g_raw_truncated ? "+trunc" : "",
                g_peer_ip[0], g_peer_ip[1], g_peer_ip[2], g_peer_ip[3], g_peer_port);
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
    if (g_hBack) {
        EnableWindow(g_hBack, (g_hist_pos > 0));
    }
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
    if (g_hBack) {
        EnableWindow(g_hBack, (g_hist_pos > 0));
    }
    return 1;
}

static void write_diag_log(const char *req_url)
{
    FILE *fp;
    fp = fopen("C:\\LOGS\\WEB92.LOG", "w");
    if (!fp) return;
    fprintf(fp, "REQ_URL=%s\n", req_url ? req_url : "");
    fprintf(fp, "FINAL_URL=%s\n", g_cur_url);
    fprintf(fp, "TRANSPORT=%s\n", g_is_tls_page ? "TLS13" : "HTTP");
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
    fprintf(fp, "LINES=%u\n", g_line_count);
    fprintf(fp, "SPANS=%u\n", g_span_count);
    fprintf(fp, "LINKS=%u\n", g_link_count);
    fprintf(fp, "ERR=%s\n", g_last_err);
    fclose(fp);
}

/* ---------- URL parsing and relative resolution ---------- */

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
    char tmp[320];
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
        return -1; /* unsupported scheme */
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
        if (port == 0U) {
            port = ci_equals(scheme, "https") ? 443U : 80U;
        }
    }
    *out_port = port;

    i = 0;
    if (*p == '/') {
        while (*p && *p != '#' && *p != ' ' && i < path_max - 1) {
            path[i++] = *p++;
        }
        path[i] = '\0';
    } else if (*p == '?') {
        if (i < path_max - 1) path[i++] = '/';
        while (*p && *p != '#' && *p != ' ' && i < path_max - 1) {
            path[i++] = *p++;
        }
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
        sprintf(out, "%s://%.120s%.180s", scheme, host, path);
    } else {
        sprintf(out, "%s://%.110s:%u%.180s", scheme, host, port, path);
    }
    out[out_max - 1] = '\0';
}

static int resolve_url(const char *rel, char *out_url, int out_max)
{
    char tmp[320];
    char dir[256];
    char prefix[160];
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

    if (ci_starts_with(tmp, "http://") || ci_starts_with(tmp, "https://")) {
        copy_str(out_url, out_max, tmp);
        return 1;
    }
    if (tmp[0] == '/' && tmp[1] == '/') {
        sprintf(out_url, "%s:%.280s", g_base_scheme[0] ? g_base_scheme : "https", tmp);
        out_url[out_max - 1] = '\0';
        return 1;
    }

    if (!g_base_host[0]) {
        return 0;
    }
    def_port = ci_equals(g_base_scheme, "https") ? 443 : 80;
    if ((int)g_base_port == def_port) {
        sprintf(prefix, "%s://%.120s", g_base_scheme, g_base_host);
    } else {
        sprintf(prefix, "%s://%.110s:%u", g_base_scheme, g_base_host, g_base_port);
    }

    if (tmp[0] == '/') {
        sprintf(out_url, "%.150s%.160s", prefix, tmp);
        out_url[out_max - 1] = '\0';
        return 1;
    }

    copy_str(dir, (int)sizeof(dir), g_base_path);
    slash = -1;
    for (i = 0; dir[i]; i++) {
        if (dir[i] == '?') break;
        if (dir[i] == '/') slash = i;
    }
    if (slash >= 0) {
        dir[slash + 1] = '\0';
    } else {
        copy_str(dir, (int)sizeof(dir), "/");
    }
    sprintf(out_url, "%.140s%.90s%.80s", prefix, dir, tmp);
    out_url[out_max - 1] = '\0';
    return 1;
}

/* ---------- TLS / TCP stream callbacks & HTTP/1.1 client ---------- */

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    NET92_TCP *tcp;
    tcp = (NET92_TCP *)io;
    return net92_tcp_send(tcp, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    NET92_TCP *tcp;
    tcp = (NET92_TCP *)io;
    return net92_tcp_recv(tcp, buf, max_len, timeout_ms);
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

    if (ws->pos < ws->len) {
        return (int)g_io[ws->pos++];
    }
    if (ws->eof) {
        return -1;
    }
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
        if (c == '\n') {
            break;
        }
        if (c != '\r' && len < out_max - 1) {
            out[len++] = (char)c;
        }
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
    if (ws->tcp.open) {
        net92_tcp_close(&ws->tcp);
    }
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
    if (n < 0) {
        return -1;
    }
    /* Parse status line: HTTP/1.x NNN ... */
    p = strchr(g_hline, ' ');
    if (p) {
        while (*p == ' ') p++;
        resp->status = (int)parse_ulong(p);
    }
    if (resp->status <= 0) {
        return -2;
    }

    for (;;) {
        n = stream_readline(ws, g_hline, (int)HLINE_CAP, RECV_TIMEOUT_MS);
        if (n < 0) {
            return -1;
        }
        if (n == 0) {
            break;
        }
        if (ci_starts_with(g_hline, "transfer-encoding:")) {
            val = g_hline + 18;
            if (ci_contains(val, "chunked")) {
                resp->is_chunked = 1;
            }
        } else if (ci_starts_with(g_hline, "content-length:")) {
            val = g_hline + 15;
            resp->has_content_len = 1;
            resp->content_len = parse_ulong(val);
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
            /* Consume trailing CRLF after chunk */
            c = stream_getc(ws, BODY_TIMEOUT_MS);
            if (c == '\r') {
                (void)stream_getc(ws, BODY_TIMEOUT_MS);
            }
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
    char cur[320];
    char next_url[320];
    char scheme[8];
    char host[128];
    char path[256];
    char host_hdr[144];
    char msg[200];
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
    g_tls_cipher = 0;
    g_peer_ip[0] = 0; g_peer_ip[1] = 0; g_peer_ip[2] = 0; g_peer_ip[3] = 0;
    g_peer_port = 0U;

    for (hop = 0; hop <= MAX_REDIRECTS; hop++) {
        pr = parse_url(cur, scheme, (int)sizeof(scheme),
                       host, (int)sizeof(host), &port,
                       path, (int)sizeof(path));
        if (pr == -1) {
            copy_str(g_last_err, (int)sizeof(g_last_err), "Unsupported URL scheme (use https:// or http://)");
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
        if (g_hUrl) {
            SetWindowText(g_hUrl, (LPSTR)cur);
        }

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
            sprintf(host_hdr, "%.120s:%u", host, port);
        }

        sprintf(g_hline,
                "GET %.250s HTTP/1.1\r\n"
                "Host: %.136s\r\n"
                "User-Agent: Web92/1.0 (Windows 3.1 Future Edition)\r\n"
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

/* ---------- Unicode / UTF-8 / HTML entity helpers ---------- */

static void map_codepoint_to_text(unsigned long cp, char *out, int *out_len, int out_max)
{
    const char *rep;
    int i;

    rep = NULL;
    if (cp == 0x00A0UL) {
        rep = " ";
    } else if (cp >= 32UL && cp <= 126UL) {
        if (*out_len < out_max - 1) {
            out[(*out_len)++] = (char)cp;
        }
        return;
    } else if (cp == 0x00A9UL || cp == 0x00AEUL || cp == 0x00ABUL ||
               cp == 0x00BBUL || cp == 0x00B7UL || cp == 0x00D7UL ||
               cp == 0x00B0UL || (cp >= 0x00C0UL && cp <= 0x00FFUL)) {
        if (*out_len < out_max - 1) {
            out[(*out_len)++] = (char)(unsigned char)cp;
        }
        return;
    } else if (cp == 0x2013UL) {
        rep = "-";
    } else if (cp == 0x2014UL) {
        rep = "--";
    } else if (cp == 0x2018UL || cp == 0x2019UL || cp == 0x2032UL) {
        rep = "'";
    } else if (cp == 0x201CUL || cp == 0x201DUL || cp == 0x2033UL) {
        rep = "\"";
    } else if (cp == 0x2022UL) {
        rep = "*";
    } else if (cp == 0x2026UL) {
        rep = "...";
    } else if (cp == 0x2122UL) {
        rep = "TM";
    } else if (cp == 0x20ACUL) {
        rep = "EUR";
    } else if (cp == 0x2190UL) {
        rep = "<-";
    } else if (cp == 0x2192UL) {
        rep = "->";
    } else if (cp == 0x25B8UL || cp == 0x25BAUL || cp == 0x203AUL) {
        rep = ">";
    } else if (cp == 0x2039UL) {
        rep = "<";
    } else if (cp == 0x00A3UL) {
        if (*out_len < out_max - 1) out[(*out_len)++] = (char)0xA3;
        return;
    } else if (cp == 0x00A5UL) {
        if (*out_len < out_max - 1) out[(*out_len)++] = (char)0xA5;
        return;
    } else if (cp == 0x00A2UL) {
        if (*out_len < out_max - 1) out[(*out_len)++] = (char)0xA2;
        return;
    }
    if (rep) {
        for (i = 0; rep[i] && *out_len < out_max - 1; i++) {
            out[(*out_len)++] = rep[i];
        }
    }
}

static void decode_entity_to_text(const char *ent, char *out, int *out_len, int out_max)
{
    unsigned long cp;
    int i;

    if (ent[0] == '#') {
        if (ent[1] == 'x' || ent[1] == 'X') {
            if (parse_hex_ulong(ent + 2, &cp)) {
                map_codepoint_to_text(cp, out, out_len, out_max);
            }
        } else {
            cp = parse_ulong(ent + 1);
            if (cp > 0UL) {
                map_codepoint_to_text(cp, out, out_len, out_max);
            }
        }
        return;
    }
    if (ci_equals(ent, "amp")) cp = '&';
    else if (ci_equals(ent, "lt")) cp = '<';
    else if (ci_equals(ent, "gt")) cp = '>';
    else if (ci_equals(ent, "quot")) cp = '"';
    else if (ci_equals(ent, "apos")) cp = '\'';
    else if (ci_equals(ent, "nbsp")) cp = 0x00A0UL;
    else if (ci_equals(ent, "copy")) cp = 0x00A9UL;
    else if (ci_equals(ent, "reg")) cp = 0x00AEUL;
    else if (ci_equals(ent, "trade")) cp = 0x2122UL;
    else if (ci_equals(ent, "mdash")) cp = 0x2014UL;
    else if (ci_equals(ent, "ndash")) cp = 0x2013UL;
    else if (ci_equals(ent, "hellip")) cp = 0x2026UL;
    else if (ci_equals(ent, "bull")) cp = 0x2022UL;
    else if (ci_equals(ent, "middot")) cp = 0x00B7UL;
    else if (ci_equals(ent, "raquo")) cp = 0x00BBUL;
    else if (ci_equals(ent, "laquo")) cp = 0x00ABUL;
    else if (ci_equals(ent, "rsquo") || ci_equals(ent, "lsquo")) cp = 0x2019UL;
    else if (ci_equals(ent, "rdquo") || ci_equals(ent, "ldquo")) cp = 0x201DUL;
    else if (ci_equals(ent, "times")) cp = 0x00D7UL;
    else if (ci_equals(ent, "euro")) cp = 0x20ACUL;
    else if (ci_equals(ent, "rarr")) cp = 0x2192UL;
    else if (ci_equals(ent, "larr")) cp = 0x2190UL;
    else if (ci_equals(ent, "deg")) cp = 0x00B0UL;
    else if (ci_equals(ent, "pound")) cp = 0x00A3UL;
    else if (ci_equals(ent, "yen")) cp = 0x00A5UL;
    else if (ci_equals(ent, "cent")) cp = 0x00A2UL;
    else if (ci_equals(ent, "eacute")) cp = 0x00E9UL;
    else {
        /* Keep unknown short entity clean without crashing */
        for (i = 0; ent[i] && i < 6 && *out_len < out_max - 1; i++) {
            /* skip unknown named entity */
        }
        return;
    }
    map_codepoint_to_text(cp, out, out_len, out_max);
}

static void decode_entities_inplace(char *s)
{
    char dst[320];
    int i;
    int j;
    int el;
    unsigned char b;
    unsigned char b2;
    unsigned char b3;
    unsigned long cp;
    char ent[16];

    i = 0;
    j = 0;
    while (s[i] && j < (int)sizeof(dst) - 1) {
        b = (unsigned char)s[i];
        if (b == '&') {
            el = 0;
            while (s[i + 1 + el] && s[i + 1 + el] != ';' && el < 14) {
                ent[el] = s[i + 1 + el];
                el++;
            }
            if (s[i + 1 + el] == ';' && el > 0) {
                ent[el] = '\0';
                decode_entity_to_text(ent, dst, &j, (int)sizeof(dst));
                i += el + 2;
                continue;
            }
        }
        if (b >= 0xC2 && b <= 0xDF && s[i + 1]) {
            b2 = (unsigned char)s[i + 1];
            if ((b2 & 0xC0) == 0x80) {
                cp = (((unsigned long)(b & 0x1F)) << 6) | (unsigned long)(b2 & 0x3F);
                map_codepoint_to_text(cp, dst, &j, (int)sizeof(dst));
                i += 2;
                continue;
            }
        } else if (b >= 0xE0 && b <= 0xEF && s[i + 1] && s[i + 2]) {
            b2 = (unsigned char)s[i + 1];
            b3 = (unsigned char)s[i + 2];
            if ((b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
                cp = (((unsigned long)(b & 0x0F)) << 12) |
                     (((unsigned long)(b2 & 0x3F)) << 6) |
                     (unsigned long)(b3 & 0x3F);
                map_codepoint_to_text(cp, dst, &j, (int)sizeof(dst));
                i += 3;
                continue;
            }
        } else if (b >= 0xF0 && b <= 0xF7 && s[i + 1] && s[i + 2] && s[i + 3]) {
            i += 4;
            continue;
        } else if (b >= 0x80) {
            i++;
            continue;
        }
        dst[j++] = s[i++];
    }
    dst[j] = '\0';
    copy_str(s, 320, dst);
}

/* ---------- HTML tag & attribute helpers ---------- */

static int tag_is_name(const char *tp, const char *name)
{
    int i;
    for (i = 0; name[i]; i++) {
        if (!tp[i] || !ci_eq_char(tp[i], name[i])) return 0;
    }
    return (tp[i] == '\0' || tp[i] == ' ' || tp[i] == '\t' ||
            tp[i] == '\r' || tp[i] == '\n' || tp[i] == '/');
}

static int get_attr(const char *tag, const char *name, char *out, int out_max)
{
    const char *p;
    int nlen;
    char quote;
    int i;

    out[0] = '\0';
    nlen = (int)strlen(name);
    p = tag;
    while (*p) {
        if ((*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') && p[1]) {
            p++;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (ci_starts_with(p, name) &&
                (p[nlen] == '=' || p[nlen] == ' ' || p[nlen] == '\t')) {
                p += nlen;
                while (*p == ' ' || *p == '\t') p++;
                if (*p != '=') continue;
                p++;
                while (*p == ' ' || *p == '\t') p++;
                quote = 0;
                if (*p == '"' || *p == '\'') {
                    quote = *p++;
                }
                i = 0;
                while (*p && i < out_max - 1) {
                    if (quote) {
                        if (*p == quote) break;
                    } else {
                        if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '>') {
                            break;
                        }
                    }
                    out[i++] = *p++;
                }
                out[i] = '\0';
                decode_entities_inplace(out);
                return 1;
            }
            continue;
        }
        p++;
    }
    return 0;
}

/* ---------- Font selection & GDI measurement ---------- */

static HFONT font_for_style(unsigned char style)
{
    unsigned char base;
    base = (unsigned char)(style & 0x7F);
    if ((style & ST_FLAG_LINK) && base == ST_NORMAL) return g_fLink;
    switch (base) {
    case ST_H1:     return g_fH1;
    case ST_H2:     return g_fH2;
    case ST_H3:     return g_fH3;
    case ST_BOLD:   return g_fBold;
    case ST_ITALIC: return g_fItalic;
    case ST_CODE:   return g_fCode;
    case ST_LINK:   return g_fLink;
    case ST_BTN:    return g_fUI;
    case ST_INPUT:  return g_fUI;
    case ST_META:   return g_fSmall;
    case ST_IMG:    return g_fSmall;
    case ST_SMALL:  return g_fSmall;
    default:        return g_fBody;
    }
}

static unsigned int height_for_style(unsigned char style)
{
    unsigned char base;
    base = (unsigned char)(style & 0x7F);
    switch (base) {
    case ST_H1:     return 30U;
    case ST_H2:     return 24U;
    case ST_H3:     return 20U;
    case ST_BTN:    return 24U;
    case ST_INPUT:  return 24U;
    case ST_CODE:   return 17U;
    case ST_META:   return 16U;
    case ST_IMG:    return 18U;
    case ST_SMALL:  return 16U;
    default:        return 19U;
    }
}

static int measure_str_w(HDC hdc, unsigned char style, const char *s, int len)
{
    HFONT old_f;
    DWORD ext;
    int w;

    if (len <= 0) return 0;
    old_f = (HFONT)SelectObject(hdc, font_for_style(style));
    ext = GetTextExtent(hdc, (LPSTR)s, len);
    SelectObject(hdc, old_f);
    w = (int)LOWORD(ext);
    if ((style & 0x7F) == ST_BTN) w += 18;
    else if ((style & 0x7F) == ST_INPUT) w += 20;
    else if ((style & 0x7F) == ST_IMG) w += 8;
    return w;
}

/* ---------- Document model builders ---------- */

static void doc_reset(void)
{
    g_span_count = 0U;
    g_line_count = 0U;
    g_text_used = 0U;
    g_href_used = 0U;
    g_link_count = 0U;
    g_doc_height = 0L;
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
    if (len == 0U || len >= 300U) return 0U;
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
    return g_link_count; /* 1-based */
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

static void lay_finish_line(void)
{
    DOC_LINE far *lines;
    unsigned int count;

    if (g_line_count >= MAX_LINES) return;
    count = g_span_count - g_lay.first_span_on_line;
    if (count == 0U && (g_lay.cur_kind == LK_TEXT || g_lay.cur_kind == LK_BULLET)) {
        g_lay.cur_kind = LK_TEXT;
        return;
    }

    lines = (DOC_LINE far *)GlobalLock(g_hLines);
    if (!lines) return;
    lines[g_line_count].first_span = g_lay.first_span_on_line;
    lines[g_line_count].span_count = count;
    lines[g_line_count].y = g_lay.cur_y;
    lines[g_line_count].height = g_lay.line_h;
    lines[g_line_count].indent = g_lay.cur_indent;
    lines[g_line_count].kind = g_lay.cur_kind;
    lines[g_line_count].flags = 0;
    GlobalUnlock(g_hLines);

    g_line_count++;
    g_lay.cur_y += (long)g_lay.line_h;
    g_lay.first_span_on_line = g_span_count;
    g_lay.cur_x = DOC_MARGIN_X + (int)g_lay.cur_indent;
    g_lay.line_h = height_for_style(g_lay.base_style);
    g_lay.cur_kind = LK_TEXT;
    g_lay.line_has_content = 0;
}

static void lay_add_gap(unsigned int px)
{
    DOC_LINE far *lines;
    if (g_lay.blank_count >= 1 && px <= 10U) return;
    if (g_line_count >= MAX_LINES) return;
    lines = (DOC_LINE far *)GlobalLock(g_hLines);
    if (!lines) return;
    lines[g_line_count].first_span = g_span_count;
    lines[g_line_count].span_count = 0U;
    lines[g_line_count].y = g_lay.cur_y;
    lines[g_line_count].height = px;
    lines[g_line_count].indent = 0U;
    lines[g_line_count].kind = LK_SPACE;
    lines[g_line_count].flags = 0;
    GlobalUnlock(g_hLines);
    g_line_count++;
    g_lay.cur_y += (long)px;
    g_lay.first_span_on_line = g_span_count;
    g_lay.blank_count++;
}

static void lay_add_hr(void)
{
    DOC_LINE far *lines;
    if (g_lay.line_has_content) lay_finish_line();
    if (g_line_count >= MAX_LINES) return;
    lines = (DOC_LINE far *)GlobalLock(g_hLines);
    if (!lines) return;
    lines[g_line_count].first_span = g_span_count;
    lines[g_line_count].span_count = 0U;
    lines[g_line_count].y = g_lay.cur_y;
    lines[g_line_count].height = 14U;
    lines[g_line_count].indent = g_lay.cur_indent;
    lines[g_line_count].kind = LK_HR;
    lines[g_line_count].flags = 0;
    GlobalUnlock(g_hLines);
    g_line_count++;
    g_lay.cur_y += 14L;
    g_lay.first_span_on_line = g_span_count;
    g_lay.cur_x = DOC_MARGIN_X + (int)g_lay.cur_indent;
    g_lay.cur_kind = LK_TEXT;
    g_lay.line_has_content = 0;
    g_lay.blank_count = 0;
}

static unsigned char current_inline_style(void)
{
    unsigned char st;
    if (g_lay.base_style == ST_H1 || g_lay.base_style == ST_H2 ||
        g_lay.base_style == ST_H3) {
        st = g_lay.base_style;
    } else if (g_lay.code_depth > 0 || g_lay.pre_depth > 0) {
        st = ST_CODE;
    } else if (g_lay.base_style == ST_SMALL) {
        st = ST_SMALL;
    } else if (g_lay.bold_depth > 0) {
        st = ST_BOLD;
    } else if (g_lay.italic_depth > 0) {
        st = ST_ITALIC;
    } else if (g_lay.in_link) {
        st = ST_LINK;
    } else {
        st = ST_NORMAL;
    }
    if (g_lay.in_link && g_lay.active_href > 0U) {
        st = (unsigned char)(st | ST_FLAG_LINK);
    }
    return st;
}

static void lay_emit_span_raw(const char *s, int len, unsigned char style, unsigned int href_idx)
{
    int w;
    int max_x;
    unsigned int off;
    unsigned int sh;
    DOC_SPAN far *spans;
    char far *tp;
    int space_w;

    if (len <= 0) return;
    if (g_span_count >= MAX_SPANS || g_text_used + (unsigned int)len >= TEXT_POOL_CAP) {
        return;
    }

    max_x = g_lay.doc_w - DOC_MARGIN_X;
    if (max_x < DOC_MARGIN_X + 60) max_x = DOC_MARGIN_X + 60;

    w = measure_str_w(g_lay.hdc, style, s, len);
    if ((style & 0x7F) == ST_INPUT) {
        if (w < 130) w = 130;
        if (w > max_x - (DOC_MARGIN_X + (int)g_lay.cur_indent)) {
            w = max_x - (DOC_MARGIN_X + (int)g_lay.cur_indent);
        }
    }

    /* Space before word if needed (skip auto-space before closing punctuation) */
    if (g_lay.line_has_content && g_lay.last_space && g_lay.pre_depth == 0) {
        if (s[0] == '.' || s[0] == ',' || s[0] == ';' || s[0] == ':' ||
            s[0] == '!' || s[0] == '?' || s[0] == ')') {
            space_w = 0;
        } else {
            space_w = measure_str_w(g_lay.hdc, style, " ", 1);
            if (space_w < 3) space_w = 4;
        }
    } else {
        space_w = 0;
    }

    if (g_lay.line_has_content && (g_lay.cur_x + space_w + w > max_x)) {
        lay_finish_line();
        space_w = 0;
    }
    g_lay.cur_x += space_w;

    tp = (char far *)GlobalLock(g_hText);
    spans = (DOC_SPAN far *)GlobalLock(g_hSpans);
    if (!tp || !spans) {
        if (tp) GlobalUnlock(g_hText);
        if (spans) GlobalUnlock(g_hSpans);
        return;
    }

    off = g_text_used;
    ncopy_to_far(tp + off, s, (unsigned int)len);
    g_text_used += (unsigned int)len;

    spans[g_span_count].text_off = off;
    spans[g_span_count].text_len = (unsigned int)len;
    spans[g_span_count].href_idx = href_idx;
    spans[g_span_count].x = (unsigned int)g_lay.cur_x;
    spans[g_span_count].w = (unsigned int)w;
    spans[g_span_count].style = style;
    spans[g_span_count].pad = 0;
    g_span_count++;

    GlobalUnlock(g_hText);
    GlobalUnlock(g_hSpans);

    g_lay.cur_x += w;
    if ((style & 0x7F) == ST_BTN || (style & 0x7F) == ST_INPUT) {
        g_lay.cur_x += 4;
    }
    sh = height_for_style(style);
    if (sh > g_lay.line_h) g_lay.line_h = sh;
    g_lay.line_has_content = 1;
    g_lay.last_space = 0;
    g_lay.last_char = s[len - 1];
    g_lay.blank_count = 0;
    g_lay.visible_chars += len;
}

static void lay_flush_word(void)
{
    if (g_lay.word_len <= 0) return;
    g_lay.word[g_lay.word_len] = '\0';
    lay_emit_span_raw(g_lay.word, g_lay.word_len, g_lay.cur_style_word, g_lay.cur_href_word);
    g_lay.word_len = 0;
}

static void lay_flush_button(void)
{
    trim_ws(g_lay.btn_buf);
    if (!g_lay.btn_buf[0] && g_lay.btn_aria[0]) {
        copy_str(g_lay.btn_buf, (int)sizeof(g_lay.btn_buf), g_lay.btn_aria);
        trim_ws(g_lay.btn_buf);
    }
    if (g_lay.btn_buf[0]) {
        lay_emit_span_raw(g_lay.btn_buf, (int)strlen(g_lay.btn_buf), ST_BTN, 0U);
        g_lay.last_space = 1;
    }
    g_lay.btn_len = 0;
    g_lay.btn_buf[0] = '\0';
    g_lay.btn_aria[0] = '\0';
}

static void lay_break_block(unsigned int gap_px)
{
    lay_flush_word();
    if (g_lay.line_has_content) {
        lay_finish_line();
    }
    if (gap_px > 0U && g_line_count > 0U) {
        lay_add_gap(gap_px);
    }
    g_lay.last_space = 0;
}

static void lay_push_char(char ch)
{
    unsigned char st;
    unsigned int href;

    if (g_lay.in_title) {
        if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
        if (ch == ' ' && g_lay.title_len > 0 && g_title[g_lay.title_len - 1] == ' ') return;
        if (ch == ' ' && g_lay.title_len == 0) return;
        if (g_lay.title_len < (int)sizeof(g_title) - 1) {
            g_title[g_lay.title_len++] = ch;
            g_title[g_lay.title_len] = '\0';
        }
        return;
    }

    if (g_lay.in_head) return;

    if (g_lay.btn_depth > 0) {
        if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
        if (ch == ' ' && (g_lay.btn_len == 0 || g_lay.btn_buf[g_lay.btn_len - 1] == ' ')) return;
        if (g_lay.btn_len < (int)sizeof(g_lay.btn_buf) - 1) {
            g_lay.btn_buf[g_lay.btn_len++] = ch;
            g_lay.btn_buf[g_lay.btn_len] = '\0';
        }
        return;
    }

    if (g_lay.pre_depth > 0) {
        if (ch == '\r') return;
        if (ch == '\n') {
            lay_flush_word();
            if (g_lay.line_has_content) {
                lay_finish_line();
            } else {
                lay_add_gap(15U);
            }
            return;
        }
        if (ch == '\t') {
            int k;
            for (k = 0; k < 4; k++) lay_push_char(' ');
            return;
        }
        st = ST_CODE;
        if (g_lay.word_len == 0) {
            g_lay.cur_style_word = st;
            g_lay.cur_href_word = 0U;
        }
        if (g_lay.word_len >= 60) {
            lay_flush_word();
            g_lay.cur_style_word = st;
            g_lay.cur_href_word = 0U;
        }
        g_lay.word[g_lay.word_len++] = ch;
        return;
    }

    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
        lay_flush_word();
        g_lay.last_space = 1;
        return;
    }

    st = current_inline_style();
    href = g_lay.in_link ? g_lay.active_href : 0U;
    if (g_lay.word_len > 0 && (st != g_lay.cur_style_word || href != g_lay.cur_href_word)) {
        lay_flush_word();
    }
    if (g_lay.word_len == 0) {
        g_lay.cur_style_word = st;
        g_lay.cur_href_word = href;
    }
    if (g_lay.word_len >= (int)sizeof(g_lay.word) - 2) {
        lay_flush_word();
        g_lay.cur_style_word = st;
        g_lay.cur_href_word = href;
    }
    g_lay.word[g_lay.word_len++] = ch;
}

static void lay_push_str(const char *s)
{
    int i;
    for (i = 0; s[i]; i++) {
        lay_push_char(s[i]);
    }
}

static void lay_add_raw_text_line(const char *text, unsigned char style)
{
    int len;
    int pos;
    int chunk;
    int max_chars;

    len = (int)strlen(text);
    if (len == 0) {
        lay_add_gap(10U);
        return;
    }
    max_chars = (g_lay.doc_w - DOC_MARGIN_X * 2) / ((style == ST_CODE) ? 8 : 7);
    if (max_chars < 28) max_chars = 28;
    if (max_chars > 110) max_chars = 110;

    pos = 0;
    while (pos < len) {
        chunk = len - pos;
        if (chunk > max_chars) {
            int sp;
            sp = max_chars;
            while (sp > 16 && text[pos + sp] != ' ') sp--;
            if (text[pos + sp] == ' ') chunk = sp;
            else chunk = max_chars;
        }
        lay_emit_span_raw(text + pos, chunk, style, 0U);
        lay_finish_line();
        pos += chunk;
        while (pos < len && text[pos] == ' ') pos++;
    }
}

static void handle_html_tag(const char *raw_tag)
{
    const char *tp;
    int is_close;
    char attr1[256];
    char attr2[160];
    char resolved[320];

    tp = raw_tag;
    while (*tp == ' ' || *tp == '\t' || *tp == '\r' || *tp == '\n') tp++;
    if (!*tp) return;
    is_close = 0;
    if (*tp == '/') {
        is_close = 1;
        tp++;
        while (*tp == ' ' || *tp == '\t') tp++;
    }

    if (tag_is_name(tp, "html") || tag_is_name(tp, "body")) {
        g_lay.has_html_tag = 1;
        if (tag_is_name(tp, "body") && !is_close) {
            g_lay.in_head = 0;
        }
        return;
    }
    if (tag_is_name(tp, "head")) {
        g_lay.in_head = !is_close;
        return;
    }
    if (tag_is_name(tp, "title")) {
        if (!is_close) {
            g_lay.in_title = 1;
            if (g_lay.title_len == 0) g_title[0] = '\0';
        } else {
            g_lay.in_title = 0;
            trim_ws(g_title);
        }
        return;
    }
    if (tag_is_name(tp, "meta") && !is_close) {
        if ((get_attr(tp, "name", attr1, (int)sizeof(attr1)) && ci_equals(attr1, "description")) ||
            (get_attr(tp, "property", attr1, (int)sizeof(attr1)) && ci_equals(attr1, "og:description"))) {
            if (get_attr(tp, "content", attr2, (int)sizeof(attr2)) && attr2[0] && !g_meta_desc[0]) {
                copy_str(g_meta_desc, (int)sizeof(g_meta_desc), attr2);
                trim_ws(g_meta_desc);
            }
        }
        return;
    }

    if (tag_is_name(tp, "script") && !is_close) {
        g_lay.skip_mode = SKIP_SCRIPT;
        return;
    }
    if (tag_is_name(tp, "style") && !is_close) {
        g_lay.skip_mode = SKIP_STYLE;
        return;
    }
    if (tag_is_name(tp, "svg") && !is_close) {
        g_lay.skip_mode = SKIP_SVG;
        g_lay.svg_depth = 1;
        return;
    }
    if (tag_is_name(tp, "noscript") && !is_close) {
        g_lay.skip_mode = SKIP_NOSCRIPT;
        return;
    }

    /* Any content tag ends implicit head */
    if (!is_close && (tag_is_name(tp, "h1") || tag_is_name(tp, "h2") ||
                      tag_is_name(tp, "h3") || tag_is_name(tp, "p") ||
                      tag_is_name(tp, "div") || tag_is_name(tp, "main") ||
                      tag_is_name(tp, "table") || tag_is_name(tp, "header"))) {
        g_lay.in_head = 0;
        g_lay.has_html_tag = 1;
    }
    if (g_lay.in_head) return;

    if (tag_is_name(tp, "h1")) {
        if (!is_close) {
            lay_break_block(8U);
            g_lay.base_style = ST_H1;
            g_lay.line_h = height_for_style(ST_H1);
        } else {
            lay_break_block(6U);
            g_lay.base_style = ST_NORMAL;
            g_lay.line_h = height_for_style(ST_NORMAL);
        }
    } else if (tag_is_name(tp, "h2")) {
        if (!is_close) {
            lay_break_block(7U);
            g_lay.base_style = ST_H2;
            g_lay.line_h = height_for_style(ST_H2);
        } else {
            lay_break_block(5U);
            g_lay.base_style = ST_NORMAL;
            g_lay.line_h = height_for_style(ST_NORMAL);
        }
    } else if (tag_is_name(tp, "h3") || tag_is_name(tp, "h4") ||
               tag_is_name(tp, "h5") || tag_is_name(tp, "h6")) {
        if (!is_close) {
            lay_break_block(5U);
            g_lay.base_style = ST_H3;
            g_lay.line_h = height_for_style(ST_H3);
        } else {
            lay_break_block(3U);
            g_lay.base_style = ST_NORMAL;
            g_lay.line_h = height_for_style(ST_NORMAL);
        }
    } else if (tag_is_name(tp, "p")) {
        lay_break_block(is_close ? 6U : 5U);
    } else if (tag_is_name(tp, "br")) {
        lay_flush_word();
        if (g_lay.line_has_content) lay_finish_line();
        else lay_add_gap(10U);
    } else if (tag_is_name(tp, "hr")) {
        lay_flush_word();
        lay_add_hr();
    } else if (tag_is_name(tp, "div") || tag_is_name(tp, "section") ||
               tag_is_name(tp, "article") || tag_is_name(tp, "header") ||
               tag_is_name(tp, "footer") || tag_is_name(tp, "nav") ||
               tag_is_name(tp, "main") || tag_is_name(tp, "aside") ||
               tag_is_name(tp, "form") || tag_is_name(tp, "table") ||
               tag_is_name(tp, "tr") || tag_is_name(tp, "center") ||
               tag_is_name(tp, "blockquote") || tag_is_name(tp, "dt") ||
               tag_is_name(tp, "dd")) {
        lay_break_block(0U);
    } else if (tag_is_name(tp, "ul") || tag_is_name(tp, "ol")) {
        lay_break_block(is_close ? 4U : 2U);
        if (!is_close) {
            g_lay.list_depth++;
            if (g_lay.list_depth <= 3) {
                g_lay.cur_indent = (unsigned int)(g_lay.list_depth * 18);
            }
        } else {
            if (g_lay.list_depth > 0) g_lay.list_depth--;
            g_lay.cur_indent = (unsigned int)((g_lay.list_depth <= 3 ? g_lay.list_depth : 3) * 18);
        }
        g_lay.cur_x = DOC_MARGIN_X + (int)g_lay.cur_indent;
    } else if (tag_is_name(tp, "li")) {
        lay_break_block(0U);
        if (!is_close) {
            g_lay.cur_kind = LK_BULLET;
            g_lay.cur_x = DOC_MARGIN_X + (int)g_lay.cur_indent;
            g_lay.last_space = 0;
        }
    } else if (tag_is_name(tp, "b") || tag_is_name(tp, "strong") || tag_is_name(tp, "th")) {
        lay_flush_word();
        if (!is_close) g_lay.bold_depth++;
        else if (g_lay.bold_depth > 0) g_lay.bold_depth--;
    } else if (tag_is_name(tp, "i") || tag_is_name(tp, "em")) {
        lay_flush_word();
        if (!is_close) g_lay.italic_depth++;
        else if (g_lay.italic_depth > 0) g_lay.italic_depth--;
    } else if (tag_is_name(tp, "small")) {
        lay_flush_word();
        if (!is_close) g_lay.base_style = ST_SMALL;
        else if (g_lay.base_style == ST_SMALL) g_lay.base_style = ST_NORMAL;
    } else if (tag_is_name(tp, "code") || tag_is_name(tp, "kbd") ||
               tag_is_name(tp, "samp") || tag_is_name(tp, "tt")) {
        lay_flush_word();
        if (!is_close) g_lay.code_depth++;
        else if (g_lay.code_depth > 0) g_lay.code_depth--;
    } else if (tag_is_name(tp, "pre")) {
        lay_break_block(4U);
        if (!is_close) g_lay.pre_depth++;
        else if (g_lay.pre_depth > 0) g_lay.pre_depth--;
    } else if (tag_is_name(tp, "span")) {
        lay_flush_word();
        if (g_lay.line_has_content &&
            (g_lay.last_char == '?' || g_lay.last_char == '!' ||
             g_lay.last_char == '.' || g_lay.last_char == ':' ||
             g_lay.last_char == ';' || g_lay.last_char == ')' ||
             g_lay.last_char == ']')) {
            g_lay.last_space = 1;
        }
    } else if (tag_is_name(tp, "a")) {
        lay_flush_word();
        if (!is_close) {
            if (g_lay.line_has_content) {
                g_lay.last_space = 1;
            }
            g_lay.in_link = 1;
            g_lay.active_href = 0U;
            if (get_attr(tp, "href", attr1, (int)sizeof(attr1)) && attr1[0]) {
                if (resolve_url(attr1, resolved, (int)sizeof(resolved))) {
                    g_lay.active_href = doc_add_link(resolved);
                }
            }
        } else {
            g_lay.in_link = 0;
            g_lay.active_href = 0U;
            if (g_lay.line_has_content) {
                g_lay.last_space = 1;
            }
        }
    } else if (tag_is_name(tp, "button")) {
        lay_flush_word();
        if (!is_close) {
            g_lay.btn_depth++;
            g_lay.btn_len = 0;
            g_lay.btn_buf[0] = '\0';
            g_lay.btn_aria[0] = '\0';
            if (!get_attr(tp, "aria-label", g_lay.btn_aria, (int)sizeof(g_lay.btn_aria)) ||
                !g_lay.btn_aria[0]) {
                get_attr(tp, "title", g_lay.btn_aria, (int)sizeof(g_lay.btn_aria));
            }
        } else if (g_lay.btn_depth > 0) {
            g_lay.btn_depth--;
            if (g_lay.btn_depth == 0) {
                lay_flush_button();
            }
        }
    } else if (tag_is_name(tp, "input") && !is_close) {
        lay_flush_word();
        attr1[0] = '\0';
        get_attr(tp, "type", attr1, (int)sizeof(attr1));
        if (ci_equals(attr1, "hidden")) {
            return;
        }
        if (ci_equals(attr1, "submit") || ci_equals(attr1, "button") ||
            ci_equals(attr1, "reset")) {
            if (!get_attr(tp, "value", attr2, (int)sizeof(attr2)) || !attr2[0]) {
                if (!get_attr(tp, "aria-label", attr2, (int)sizeof(attr2)) || !attr2[0]) {
                    copy_str(attr2, (int)sizeof(attr2), "Submit");
                }
            }
            lay_emit_span_raw(attr2, (int)strlen(attr2), ST_BTN, 0U);
            g_lay.last_space = 1;
        } else if (ci_equals(attr1, "checkbox")) {
            lay_push_str("[ ] ");
        } else if (ci_equals(attr1, "radio")) {
            lay_push_str("( ) ");
        } else {
            if (!get_attr(tp, "placeholder", attr2, (int)sizeof(attr2)) || !attr2[0]) {
                if (!get_attr(tp, "value", attr2, (int)sizeof(attr2)) || !attr2[0]) {
                    if (!get_attr(tp, "title", attr2, (int)sizeof(attr2)) || !attr2[0]) {
                        copy_str(attr2, (int)sizeof(attr2), "Search / input");
                    }
                }
            }
            lay_emit_span_raw(attr2, (int)strlen(attr2), ST_INPUT, 0U);
            g_lay.last_space = 1;
        }
    } else if (tag_is_name(tp, "textarea") && !is_close) {
        lay_flush_word();
        if (!get_attr(tp, "placeholder", attr2, (int)sizeof(attr2)) || !attr2[0]) {
            copy_str(attr2, (int)sizeof(attr2), "Text input...");
        }
        lay_emit_span_raw(attr2, (int)strlen(attr2), ST_INPUT, 0U);
        g_lay.last_space = 1;
    } else if (tag_is_name(tp, "img") && !is_close) {
        if (get_attr(tp, "alt", attr1, (int)sizeof(attr1))) {
            trim_ws(attr1);
            if ((int)strlen(attr1) >= 2) {
                char chip[80];
                sprintf(chip, "[%.64s]", attr1);
                lay_flush_word();
                lay_emit_span_raw(chip, (int)strlen(chip), ST_IMG,
                                  g_lay.in_link ? g_lay.active_href : 0U);
                g_lay.last_space = 1;
            }
        }
    } else if (tag_is_name(tp, "td")) {
        if (!is_close) {
            lay_flush_word();
            g_lay.last_space = 1;
        }
    }
}

static int raw_match_ci_at(unsigned long pos, const char *lit)
{
    unsigned int i;
    for (i = 0U; lit[i]; i++) {
        if (pos + (unsigned long)i >= g_raw_len) return 0;
        if (!ci_eq_char((char)raw_byte_at(pos + (unsigned long)i), lit[i])) {
            return 0;
        }
    }
    return 1;
}

static int raw_is_close_delim(unsigned long pos)
{
    unsigned char c;
    if (pos >= g_raw_len) return 1;
    c = raw_byte_at(pos);
    return (c == '>' || c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '/');
}

static void add_info_banner(const char *line1, const char *line2)
{
    lay_break_block(2U);
    g_lay.cur_kind = LK_BANNER;
    lay_emit_span_raw(line1, (int)strlen(line1), ST_META, 0U);
    lay_finish_line();
    if (line2 && line2[0]) {
        g_lay.cur_kind = LK_BANNER;
        lay_emit_span_raw(line2, (int)strlen(line2), ST_META, 0U);
        lay_finish_line();
    }
    lay_add_gap(6U);
}

static void build_plain_document(void)
{
    unsigned long i;
    unsigned char b;
    char line[160];
    int ll;

    ll = 0;
    for (i = 0UL; i < g_raw_len && g_line_count < MAX_LINES; i++) {
        b = raw_byte_at(i);
        if (b == '\r') continue;
        if (b == '\n') {
            line[ll] = '\0';
            lay_add_raw_text_line(line, ST_CODE);
            ll = 0;
            continue;
        }
        if (b >= 32 && b <= 126) {
            if (ll < (int)sizeof(line) - 1) {
                line[ll++] = (char)b;
            }
        } else if (b == '\t') {
            int k;
            for (k = 0; k < 4 && ll < (int)sizeof(line) - 1; k++) line[ll++] = ' ';
        }
    }
    if (ll > 0) {
        line[ll] = '\0';
        lay_add_raw_text_line(line, ST_CODE);
    }
    raw_unlock_cache();
}

static void build_document(HDC hdc, int doc_w)
{
    unsigned long i;
    unsigned char b;
    unsigned char b2;
    unsigned char b3;
    unsigned long cp;
    char tag_buf[512];
    int tlen;
    char ent[16];
    int el;
    char dec[16];
    int dl;
    int k;
    int plain_mode;
    char info1[180];
    char info2[180];

    doc_reset();
    memset(&g_lay, 0, sizeof(g_lay));
    g_lay.hdc = hdc;
    g_lay.doc_w = (doc_w > 180) ? doc_w : 180;
    g_lay.cur_x = DOC_MARGIN_X;
    g_lay.cur_y = DOC_MARGIN_TOP;
    g_lay.base_style = ST_NORMAL;
    g_lay.line_h = height_for_style(ST_NORMAL);
    g_lay.cur_kind = LK_TEXT;

    if (!g_is_error_page) {
        g_title[0] = '\0';
        g_meta_desc[0] = '\0';
    }

    if (g_is_error_page) {
        lay_emit_span_raw("Unable to load page", 19, ST_H1, 0U);
        lay_finish_line();
        lay_add_hr();
        lay_add_raw_text_line(g_cur_url, ST_META);
        lay_add_gap(8U);
        lay_add_raw_text_line(g_last_err, ST_BOLD);
        lay_add_gap(10U);
        lay_add_raw_text_line("Check that the host resolves, NE2000 networking is active, and port 443/80 is reachable.", ST_NORMAL);
        g_doc_height = g_lay.cur_y + DOC_MARGIN_BOT;
        g_last_layout_w = doc_w;
        return;
    }

    plain_mode = 0;
    if (g_ctype[0] && (ci_contains(g_ctype, "application/json") ||
                       ci_contains(g_ctype, "text/plain"))) {
        plain_mode = 1;
    }

    if (plain_mode) {
        sprintf(info1, "HTTP %d | %lu B | %.60s", g_http_status, g_raw_len, g_ctype);
        sprintf(info2, "URL: %.140s", g_cur_url);
        add_info_banner(info1, info2);
        build_plain_document();
        g_doc_height = g_lay.cur_y + DOC_MARGIN_BOT;
        g_last_layout_w = doc_w;
        return;
    }

    /* Warn honestly if server ignored Accept-Encoding: identity */
    if (g_cenc[0] && !ci_equals(g_cenc, "identity")) {
        sprintf(info1, "Note: Server sent Content-Encoding: %.24s (not decompressed by Web92).", g_cenc);
        sprintf(info2, "HTTP %d | %lu bytes | %.60s", g_http_status, g_raw_len, g_ctype);
        add_info_banner(info1, info2);
    }

    for (i = 0UL; i < g_raw_len && g_line_count < MAX_LINES; i++) {
        b = raw_byte_at(i);

        /* Handle raw-text skip states without letting JS/CSS '<' break tag parsing */
        if (g_lay.skip_mode == SKIP_COMMENT) {
            if (b == '-' && i + 2UL < g_raw_len &&
                raw_byte_at(i + 1UL) == '-' && raw_byte_at(i + 2UL) == '>') {
                g_lay.skip_mode = SKIP_NONE;
                i += 2UL;
            }
            continue;
        }
        if (g_lay.skip_mode == SKIP_SCRIPT) {
            if (b == '<' && raw_match_ci_at(i, "</script") && raw_is_close_delim(i + 8UL)) {
                while (i < g_raw_len && raw_byte_at(i) != '>') i++;
                g_lay.skip_mode = SKIP_NONE;
            }
            continue;
        }
        if (g_lay.skip_mode == SKIP_STYLE) {
            if (b == '<' && raw_match_ci_at(i, "</style") && raw_is_close_delim(i + 7UL)) {
                while (i < g_raw_len && raw_byte_at(i) != '>') i++;
                g_lay.skip_mode = SKIP_NONE;
            }
            continue;
        }
        if (g_lay.skip_mode == SKIP_NOSCRIPT) {
            if (b == '<' && raw_match_ci_at(i, "</noscript") && raw_is_close_delim(i + 10UL)) {
                while (i < g_raw_len && raw_byte_at(i) != '>') i++;
                g_lay.skip_mode = SKIP_NONE;
            }
            continue;
        }
        if (g_lay.skip_mode == SKIP_SVG) {
            if (b == '<' && raw_match_ci_at(i, "<svg") && raw_is_close_delim(i + 4UL)) {
                g_lay.svg_depth++;
                i += 3UL;
            } else if (b == '<' && raw_match_ci_at(i, "</svg") && raw_is_close_delim(i + 5UL)) {
                while (i < g_raw_len && raw_byte_at(i) != '>') i++;
                g_lay.svg_depth--;
                if (g_lay.svg_depth <= 0) {
                    g_lay.skip_mode = SKIP_NONE;
                }
            }
            continue;
        }

        if (b == '<') {
            if (raw_match_ci_at(i, "<!--")) {
                g_lay.skip_mode = SKIP_COMMENT;
                i += 3UL;
                continue;
            }
            /* Collect tag up to '>' (respecting quoted attributes) */
            tlen = 0;
            {
                char q;
                q = 0;
                i++;
                while (i < g_raw_len) {
                    b2 = raw_byte_at(i);
                    if (q) {
                        if ((char)b2 == q) q = 0;
                    } else {
                        if (b2 == '"' || b2 == '\'') q = (char)b2;
                        else if (b2 == '>') break;
                    }
                    if (tlen < (int)sizeof(tag_buf) - 1) {
                        tag_buf[tlen++] = (char)b2;
                    }
                    i++;
                }
                tag_buf[tlen] = '\0';
            }
            if (tag_buf[0] != '!' && tag_buf[0] != '?') {
                handle_html_tag(tag_buf);
            }
            continue;
        }

        if (g_lay.in_head && !g_lay.in_title) {
            continue;
        }

        /* Decode HTML entities */
        if (b == '&') {
            el = 0;
            while (i + 1UL + (unsigned long)el < g_raw_len && el < 14) {
                b2 = raw_byte_at(i + 1UL + (unsigned long)el);
                if (b2 == ';') {
                    ent[el] = '\0';
                    dl = 0;
                    decode_entity_to_text(ent, dec, &dl, (int)sizeof(dec));
                    for (k = 0; k < dl; k++) lay_push_char(dec[k]);
                    i += (unsigned long)el + 1UL;
                    el = -1;
                    break;
                }
                if (b2 == ' ' || b2 == '<' || b2 == '&' || b2 == '\n') break;
                ent[el++] = (char)b2;
            }
            if (el == -1) continue;
        }

        /* Decode UTF-8 cleanly into CP1252 / ASCII */
        if (b >= 0xC2 && b <= 0xDF && i + 1UL < g_raw_len) {
            b2 = raw_byte_at(i + 1UL);
            if ((b2 & 0xC0) == 0x80) {
                cp = (((unsigned long)(b & 0x1F)) << 6) | (unsigned long)(b2 & 0x3F);
                dl = 0;
                map_codepoint_to_text(cp, dec, &dl, (int)sizeof(dec));
                for (k = 0; k < dl; k++) lay_push_char(dec[k]);
                i += 1UL;
                continue;
            }
        } else if (b >= 0xE0 && b <= 0xEF && i + 2UL < g_raw_len) {
            b2 = raw_byte_at(i + 1UL);
            b3 = raw_byte_at(i + 2UL);
            if ((b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
                cp = (((unsigned long)(b & 0x0F)) << 12) |
                     (((unsigned long)(b2 & 0x3F)) << 6) |
                     (unsigned long)(b3 & 0x3F);
                dl = 0;
                map_codepoint_to_text(cp, dec, &dl, (int)sizeof(dec));
                for (k = 0; k < dl; k++) lay_push_char(dec[k]);
                i += 2UL;
                continue;
            }
        } else if (b >= 0xF0 && b <= 0xF7 && i + 3UL < g_raw_len) {
            i += 3UL; /* skip 4-byte emoji cleanly */
            continue;
        } else if (b >= 0x80) {
            continue; /* skip stray high bytes / continuation bytes */
        }

        lay_push_char((char)b);
    }

    raw_unlock_cache();
    if (g_lay.btn_depth > 0) {
        lay_flush_button();
    }
    lay_flush_word();
    if (g_lay.line_has_content) {
        lay_finish_line();
    }

    /* Honest fallback card for JS-only / minimal-HTML / 403 responses */
    if (!g_is_welcome && g_lay.visible_chars < 32) {
        const char *heading;
        doc_reset();
        g_lay.cur_x = DOC_MARGIN_X;
        g_lay.cur_y = DOC_MARGIN_TOP;
        g_lay.first_span_on_line = 0U;
        g_lay.line_has_content = 0;
        g_lay.blank_count = 0;
        g_lay.cur_indent = 0U;
        g_lay.cur_kind = LK_TEXT;
        g_lay.base_style = ST_NORMAL;
        g_lay.line_h = height_for_style(ST_H1);

        heading = g_title[0] ? g_title : g_base_host;
        if (!heading[0]) heading = "Response";
        lay_add_raw_text_line(heading, ST_H1);
        lay_add_hr();

        sprintf(info1, "HTTP %d | %lu bytes%s | %.48s",
                g_http_status, g_raw_len, g_raw_truncated ? " (truncated)" : "",
                g_ctype[0] ? g_ctype : "unknown type");
        sprintf(info2, "Server: %.48s | Host: %u.%u.%u.%u:%u",
                g_server[0] ? g_server : "(not reported)",
                g_peer_ip[0], g_peer_ip[1], g_peer_ip[2], g_peer_ip[3], g_peer_port);
        add_info_banner(info1, info2);

        if (g_meta_desc[0]) {
            lay_add_raw_text_line(g_meta_desc, ST_BOLD);
            lay_add_gap(8U);
        }

        if (g_raw_len == 0UL) {
            lay_add_raw_text_line("The server returned an empty response body.", ST_NORMAL);
        } else if (!g_lay.has_html_tag) {
            build_plain_document();
        } else {
            lay_add_raw_text_line("This site returned minimal static HTML (it requires JavaScript, cookies, or a modern browser engine to render interactive content).", ST_NORMAL);
            lay_add_gap(8U);
            lay_add_raw_text_line("Direct TLS 1.3 handshake and HTTP/1.1 transfer succeeded cleanly from Windows 3.1.", ST_SMALL);
        }
    } else if (g_raw_truncated && !g_is_welcome) {
        sprintf(info1, "Page exceeded 192 KB buffer (%lu B shown).", g_raw_len);
        lay_add_gap(6U);
        lay_add_hr();
        lay_add_raw_text_line(info1, ST_META);
    }

    g_doc_height = g_lay.cur_y + DOC_MARGIN_BOT;
    g_last_layout_w = doc_w;
}

static void update_window_title(void)
{
    char cap[128];
    if (g_title[0]) {
        sprintf(cap, "Web92 - %.90s", g_title);
    } else if (g_is_error_page) {
        copy_str(cap, (int)sizeof(cap), "Web92 - Error");
    } else {
        copy_str(cap, (int)sizeof(cap), "Web92 - Windows 3.1 TLS 1.3 Browser");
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

static void relayout_doc(int reset_scroll)
{
    HDC hdc;
    RECT rc;
    int doc_w;

    if (!g_hDoc) return;
    GetClientRect(g_hDoc, &rc);
    doc_w = rc.right - rc.left;
    if (doc_w < 120) doc_w = 120;

    hdc = GetDC(g_hDoc);
    if (hdc) {
        build_document(hdc, doc_w);
        ReleaseDC(g_hDoc, hdc);
    }
    if (reset_scroll) {
        g_scroll_y = 0L;
    }
    update_window_title();
    sync_scrollbar(g_hDoc);
    InvalidateRect(g_hDoc, NULL, FALSE);
    UpdateWindow(g_hDoc);
}

/* ---------- Navigation entry point ---------- */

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
            while (*p != '\0' && vlen < WEB_MAX_KEY - 1) {
                g_api_key[vlen++] = *p++;
            }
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
        else if (ch == '\r') { /* skip */ }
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
        if (c == '<') {
            in_tag = 1;
            tlen = 0;
            is_end = 0;
            continue;
        }
        if (in_tag) {
            if (tlen == 0 && c == '/') {
                is_end = 1;
            } else if (c == '>') {
                tbuf[tlen] = '\0';
                if (!is_end) {
                    if (ci_equals(tbuf, "script") || ci_equals(tbuf, "style") ||
                        ci_equals(tbuf, "svg") || ci_equals(tbuf, "noscript")) {
                        skip_tag = 1;
                    }
                } else {
                    if (ci_equals(tbuf, "script") || ci_equals(tbuf, "style") ||
                        ci_equals(tbuf, "svg") || ci_equals(tbuf, "noscript")) {
                        skip_tag = 0;
                    }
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
            if (!last_sp) {
                ai_far_append_ch(out, &opos, cap, ' ');
                last_sp = 1;
            }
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
                                else if (esc == 'r') { /* skip */ }
                                else if (esc == 't') ai_far_append_ch(out, &opos, ocap, ' ');
                                else if (esc == 'u' && p + 4U <= blen) {
                                    p += 4U;
                                    ai_far_append_ch(out, &opos, ocap, ' ');
                                } else {
                                    ai_far_append_ch(out, &opos, ocap, esc);
                                }
                            } else {
                                ai_far_append_ch(out, &opos, ocap, body[p++]);
                            }
                        }
                        out[opos] = '\0';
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

static void ai_load_html_far(const char far *html, unsigned int len)
{
    unsigned int start;
    unsigned int end;
    unsigned int i;

    start = 0U;
    end = len;
    /* Strip optional ```html ... ``` markdown fences */
    while (start < end && (html[start] == ' ' || html[start] == '\r' || html[start] == '\n')) start++;
    if (start + 3U <= end && html[start] == '`' && html[start + 1U] == '`' && html[start + 2U] == '`') {
        start += 3U;
        while (start < end && html[start] != '\n') start++;
        if (start < end) start++;
    }
    while (end > start && (html[end - 1U] == ' ' || html[end - 1U] == '\r' || html[end - 1U] == '\n')) end--;
    if (end >= start + 3U && html[end - 1U] == '`' && html[end - 2U] == '`' && html[end - 3U] == '`') {
        end -= 3U;
    }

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
        if (g_fUI) SendMessage(g_hKeyEdit, WM_SETFONT, (WPARAM)g_fUI, FALSE);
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
    int dx;
    int dy;

    if (g_hKeyDlg) {
        SetActiveWindow(g_hKeyDlg);
        return;
    }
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
    HGLOBAL hSrc;
    HGLOBAL hReq;
    HGLOBAL hRaw;
    HGLOBAL hOut;
    char far *lpSrc;
    char far *lpReq;
    char far *lpRaw;
    char far *lpOut;
    unsigned char ip[4];
    WEB_STREAM ws;
    HCURSOR old_cur;
    unsigned int src_len;
    unsigned int jpos;
    unsigned int rpos;
    unsigned int sent;
    unsigned int chunk;
    unsigned int i;
    unsigned int total;
    unsigned int hdr_end;
    unsigned int hdr_skip;
    unsigned int blen;
    int rc;
    int status;
    int ok_txt;
    char msg[160];
    char clbuf[24];
    char err_html[420];

    if (g_busy) return;
    if (g_api_key[0] == '\0') {
        open_key_dialog();
        return;
    }
    if (g_raw_len == 0UL) {
        set_status("Load a page before clicking AI Simplify.");
        return;
    }

    hSrc = GlobalAlloc(GMEM_MOVEABLE, (DWORD)WEB_AI_SRC_CAP);
    hReq = GlobalAlloc(GMEM_MOVEABLE, (DWORD)WEB_AI_REQ_CAP);
    hRaw = GlobalAlloc(GMEM_MOVEABLE, (DWORD)WEB_AI_RAW_CAP);
    hOut = GlobalAlloc(GMEM_MOVEABLE, (DWORD)WEB_AI_OUT_CAP);
    if (!hSrc || !hReq || !hRaw || !hOut) {
        if (hSrc) GlobalFree(hSrc);
        if (hReq) GlobalFree(hReq);
        if (hRaw) GlobalFree(hRaw);
        if (hOut) GlobalFree(hOut);
        set_status("Out of global memory for AI Simplify.");
        return;
    }

    lpSrc = (char far *)GlobalLock(hSrc);
    lpReq = (char far *)GlobalLock(hReq);
    lpRaw = (char far *)GlobalLock(hRaw);
    lpOut = (char far *)GlobalLock(hOut);
    if (!lpSrc || !lpReq || !lpRaw || !lpOut) {
        if (lpSrc) GlobalUnlock(hSrc);
        if (lpReq) GlobalUnlock(hReq);
        if (lpRaw) GlobalUnlock(hRaw);
        if (lpOut) GlobalUnlock(hOut);
        GlobalFree(hSrc); GlobalFree(hReq); GlobalFree(hRaw); GlobalFree(hOut);
        set_status("GlobalLock failed for AI Simplify.");
        return;
    }

    g_busy = 1;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    src_len = ai_extract_page_text(lpSrc, WEB_AI_SRC_CAP - 1U);
    if (src_len == 0U) {
        ai_far_append(lpSrc, &src_len, WEB_AI_SRC_CAP, "Empty page");
    }

    /* Build JSON request body in lpOut temporarily to measure Content-Length */
    jpos = 0U;
    lpOut[0] = '\0';
    ai_far_append(lpOut, &jpos, WEB_AI_OUT_CAP,
        "{\"contents\":[{\"parts\":[{\"text\":\"Distill this web page into clean minimal 1992 HTML 2.0 using only <h1>, <h2>, <p>, <ul>, <li>, and <a href>. No markdown, no CSS, no scripts. Page URL: ");
    ai_far_append(lpOut, &jpos, WEB_AI_OUT_CAP, g_cur_url);
    ai_far_append(lpOut, &jpos, WEB_AI_OUT_CAP, "\\n\\n");
    ai_far_append_json_esc(lpOut, &jpos, WEB_AI_OUT_CAP, lpSrc);
    ai_far_append(lpOut, &jpos, WEB_AI_OUT_CAP, "\"}]}]}");

    /* Build HTTP/1.1 POST request in lpReq (x-goog-api-key sent strictly inside TLS 1.3) */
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

    set_status("AI Simplify: DNS resolving " WEB_GEM_HOST " ...");
    rc = net92_dns(WEB_GEM_HOST, ip);
    if (rc != NET92_OK) {
        sprintf(err_html, "<html><body><h1>AI Simplify Error</h1><p>DNS failed: %.100s</p></body></html>",
                net92_last_err());
        raw_load_static(err_html);
        g_is_error_page = 1;
        copy_str(g_last_err, (int)sizeof(g_last_err), "AI Simplify DNS failed");
        goto cleanup;
    }

    memset(&ws, 0, sizeof(ws));
    ws.is_tls = 1;
    g_peer_ip[0] = ip[0]; g_peer_ip[1] = ip[1]; g_peer_ip[2] = ip[2]; g_peer_ip[3] = ip[3];
    g_peer_port = WEB_GEM_PORT;
    g_is_tls_page = 1;
    g_tls_cert_ok = 0;

    set_status("AI Simplify: Connecting TCP to " WEB_GEM_HOST ":443 ...");
    rc = net92_tcp_connect(&ws.tcp, ip, WEB_GEM_PORT, TCP_TIMEOUT_MS);
    if (rc != NET92_OK) {
        sprintf(err_html, "<html><body><h1>AI Simplify Error</h1><p>TCP connect failed: %.100s</p></body></html>",
                net92_last_err());
        raw_load_static(err_html);
        g_is_error_page = 1;
        copy_str(g_last_err, (int)sizeof(g_last_err), "AI Simplify TCP connect failed");
        goto cleanup;
    }

    set_status("AI Simplify: TLS 1.3 handshake + X.509 verify ...");
    rc = tls92_connect(&ws.tls, tls_send_cb, tls_recv_cb, &ws.tcp, WEB_GEM_HOST);
    if (rc != TLS92_OK) {
        sprintf(err_html, "<html><body><h1>AI Simplify Error</h1><p>TLS 1.3 handshake failed (%d): %.120s</p></body></html>",
                rc, tls92_last_err(ws.tls));
        stream_close(&ws);
        raw_load_static(err_html);
        g_is_error_page = 1;
        copy_str(g_last_err, (int)sizeof(g_last_err), tls92_last_err(ws.tls));
        goto cleanup;
    }
    g_tls_cipher = tls92_cipher_id(ws.tls);
    g_tls_cert_ok = tls92_cert_verified(ws.tls);

    set_status("AI Simplify: Asking Gemini to distill page into HTML 2.0 ...");
    sent = 0U;
    rc = 0;
    while (sent < rpos) {
        chunk = rpos - sent;
        if (chunk > IO_BUF_CAP) chunk = IO_BUF_CAP;
        fcopy_to_near((char *)g_io, lpReq + sent, chunk);
        rc = tls92_send(ws.tls, g_io, chunk);
        if (rc < 0) break;
        sent += chunk;
    }
    /* Wipe request header containing API key immediately */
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

    total = 0U;
    lpRaw[0] = '\0';
    while (rc >= 0 && total + 1U < WEB_AI_RAW_CAP) {
        chunk = WEB_AI_RAW_CAP - 1U - total;
        if (chunk > IO_BUF_CAP) chunk = IO_BUF_CAP;
        rc = tls92_recv(ws.tls, g_io, chunk, (total == 0U) ? 18000U : 8000U);
        if (rc > 0) {
            ncopy_to_far(lpRaw + total, (const char *)g_io, (unsigned int)rc);
            total += (unsigned int)rc;
            lpRaw[total] = '\0';
        } else {
            break;
        }
    }
    stream_close(&ws);

    if (total == 0U) {
        raw_load_static("<html><body><h1>AI Simplify Error</h1><p>Empty response from Gemini API.</p></body></html>");
        g_is_error_page = 1;
        copy_str(g_last_err, (int)sizeof(g_last_err), "Empty Gemini response");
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
            g_ai_page = 1;
            g_is_welcome = 0;
            g_is_error_page = 0;
            copy_str(g_title, (int)sizeof(g_title), "AI Simplified (HTML 2.0)");
            sprintf(msg, "AI Simplify complete (TLS 1.3 %s, HTTP 200)",
                    g_tls_cert_ok ? "X.509 OK" : "no-CA-verify");
        } else {
            raw_load_static("<html><body><h1>AI Simplify</h1><p>Gemini returned HTTP 200 but no text field.</p></body></html>");
            g_is_error_page = 1;
            copy_str(g_last_err, (int)sizeof(g_last_err), "No text field in response");
        }
    } else {
        ok_txt = ai_extract_json_text(lpRaw + (hdr_end + hdr_skip), blen, "message", lpOut, 300U);
        if (!ok_txt) {
            lpOut[0] = '\0';
        }
        ai_scrub_key_far(lpOut, (unsigned int)lstrlen((LPCSTR)lpOut));
        sprintf(err_html,
                "<html><body><h1>AI Simplify - HTTP %d</h1>"
                "<p>Transport: TLS 1.3 %s</p><p>%.200Fs</p>"
                "<p><small>Check GEMINI_API_KEY in DOS environment or click AI Simplify again.</small></p>"
                "</body></html>",
                status, g_tls_cert_ok ? "X.509 OK" : "no-CA-verify", (LPSTR)lpOut);
        raw_load_static(err_html);
        g_is_error_page = 0;
        g_is_welcome = 0;
        g_ai_page = 1;
        copy_str(g_title, (int)sizeof(g_title), "AI Simplify Response");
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

static void navigate_url(const char *url, int push_hist)
{
    char req_url[320];
    HCURSOR old_cur;
    int rc;

    if (g_busy) return;
    copy_str(req_url, (int)sizeof(req_url), url);
    trim_ws(req_url);
    if (!req_url[0]) return;

    g_busy = 1;
    g_is_welcome = 0;
    g_is_error_page = 0;
    g_hover_url[0] = '\0';
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));

    rc = fetch_url_with_redirects(req_url);
    if (rc != 0) {
        g_is_error_page = 1;
        raw_reset();
    } else if (push_hist) {
        hist_push(g_cur_url);
    }

    relayout_doc(1);
    format_default_status();
    write_diag_log(req_url);

    SetCursor(old_cur);
    g_busy = 0;
}

/* ---------- Document canvas painting & hit-testing ---------- */

static void draw_bevel_rect(HDC hdc, int l, int t, int r, int b, int sunken)
{
    HPEN p_tl;
    HPEN p_br;
    HPEN old_p;

    p_tl = CreatePen(PS_SOLID, 1, sunken ? COL_DKGRAY : COL_WHITE);
    p_br = CreatePen(PS_SOLID, 1, sunken ? COL_WHITE : COL_DKGRAY);
    old_p = (HPEN)SelectObject(hdc, p_tl);
    MoveTo(hdc, l, b - 1);
    LineTo(hdc, l, t);
    LineTo(hdc, r - 1, t);
    SelectObject(hdc, p_br);
    MoveTo(hdc, r - 1, t);
    LineTo(hdc, r - 1, b - 1);
    LineTo(hdc, l, b - 1);
    SelectObject(hdc, old_p);
    DeleteObject(p_tl);
    DeleteObject(p_br);
}

static unsigned int hit_test_link(int mx, int my)
{
    DOC_LINE far *lines;
    DOC_SPAN far *spans;
    long doc_y;
    unsigned int li;
    unsigned int si;
    unsigned int end_s;
    unsigned int href;

    if (!g_hLines || !g_hSpans || g_line_count == 0U) return 0U;
    doc_y = (long)my + g_scroll_y;
    lines = (DOC_LINE far *)GlobalLock(g_hLines);
    spans = (DOC_SPAN far *)GlobalLock(g_hSpans);
    if (!lines || !spans) {
        if (lines) GlobalUnlock(g_hLines);
        if (spans) GlobalUnlock(g_hSpans);
        return 0U;
    }
    href = 0U;
    for (li = 0U; li < g_line_count; li++) {
        if (doc_y >= lines[li].y && doc_y < lines[li].y + (long)lines[li].height) {
            end_s = lines[li].first_span + lines[li].span_count;
            for (si = lines[li].first_span; si < end_s; si++) {
                if (spans[si].href_idx > 0U &&
                    mx >= (int)spans[si].x &&
                    mx <= (int)(spans[si].x + spans[si].w)) {
                    href = spans[si].href_idx;
                    break;
                }
            }
            break;
        }
    }
    GlobalUnlock(g_hLines);
    GlobalUnlock(g_hSpans);
    return href;
}

static void paint_document(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    RECT brc;
    HBRUSH hWhite;
    HBRUSH hFace;
    HBRUSH hCode;
    HBRUSH hBanner;
    HBRUSH hDot;
    HBRUSH old_b;
    HPEN hRule;
    HPEN hBanPen;
    HPEN old_p;
    HFONT old_f;
    DOC_LINE far *lines;
    DOC_SPAN far *spans;
    char far *tp;
    char buf[192];
    unsigned int li;
    unsigned int si;
    unsigned int end_s;
    unsigned int len;
    unsigned char st;
    unsigned char base;
    int view_w;
    int view_h;
    int sy;
    int sx;
    int sw;
    int sh;
    int tx;
    int ty;
    int baseline_off;

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);
    view_w = rc.right - rc.left;
    view_h = rc.bottom - rc.top;

    hWhite = CreateSolidBrush(COL_WHITE);
    FillRect(hdc, &rc, hWhite);

    if (!g_hLines || !g_hSpans || !g_hText || g_line_count == 0U) {
        DeleteObject(hWhite);
        EndPaint(hWnd, &ps);
        return;
    }

    lines = (DOC_LINE far *)GlobalLock(g_hLines);
    spans = (DOC_SPAN far *)GlobalLock(g_hSpans);
    tp = (char far *)GlobalLock(g_hText);
    if (!lines || !spans || !tp) {
        if (lines) GlobalUnlock(g_hLines);
        if (spans) GlobalUnlock(g_hSpans);
        if (tp) GlobalUnlock(g_hText);
        DeleteObject(hWhite);
        EndPaint(hWnd, &ps);
        return;
    }

    hFace = CreateSolidBrush(COL_FACE);
    hCode = CreateSolidBrush(COL_CODE_BG);
    hBanner = CreateSolidBrush(COL_BANNER_BG);
    hDot = CreateSolidBrush(COL_H2);
    hRule = CreatePen(PS_SOLID, 1, COL_RULE);
    hBanPen = CreatePen(PS_SOLID, 1, COL_BANNER_BD);
    SetBkMode(hdc, TRANSPARENT);
    old_f = (HFONT)SelectObject(hdc, g_fBody);

    for (li = 0U; li < g_line_count; li++) {
        sy = (int)(lines[li].y - g_scroll_y);
        sh = (int)lines[li].height;
        if (sy + sh < 0) continue;
        if (sy > view_h) break;

        if (lines[li].kind == LK_SPACE) {
            continue;
        }
        if (lines[li].kind == LK_HR) {
            old_p = (HPEN)SelectObject(hdc, hRule);
            MoveTo(hdc, DOC_MARGIN_X + (int)lines[li].indent, sy + 7);
            LineTo(hdc, view_w - DOC_MARGIN_X, sy + 7);
            SelectObject(hdc, old_p);
            continue;
        }
        if (lines[li].kind == LK_BANNER) {
            brc.left = DOC_MARGIN_X - 4;
            brc.top = sy;
            brc.right = view_w - DOC_MARGIN_X + 4;
            brc.bottom = sy + sh;
            FillRect(hdc, &brc, hBanner);
            old_p = (HPEN)SelectObject(hdc, hBanPen);
            MoveTo(hdc, brc.left, brc.top);
            LineTo(hdc, brc.left, brc.bottom);
            SelectObject(hdc, old_p);
        }
        if (lines[li].kind == LK_BULLET) {
            int bx;
            int by;
            bx = DOC_MARGIN_X + (int)lines[li].indent - 10;
            by = sy + (sh / 2) - 2;
            old_b = (HBRUSH)SelectObject(hdc, hDot);
            old_p = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
            Ellipse(hdc, bx, by, bx + 5, by + 5);
            SelectObject(hdc, old_p);
            SelectObject(hdc, old_b);
        }

        end_s = lines[li].first_span + lines[li].span_count;
        for (si = lines[li].first_span; si < end_s; si++) {
            len = spans[si].text_len;
            if (len == 0U) continue;
            if (len >= (unsigned int)sizeof(buf)) len = (unsigned int)sizeof(buf) - 1U;
            fcopy_to_near(buf, tp + spans[si].text_off, len);
            buf[len] = '\0';

            st = spans[si].style;
            base = (unsigned char)(st & 0x7F);
            sx = (int)spans[si].x;
            sw = (int)spans[si].w;

            SelectObject(hdc, font_for_style(st));
            baseline_off = 0;
            if (base == ST_H1) baseline_off = 1;
            else if (base == ST_H2) baseline_off = 2;
            else if (base == ST_H3) baseline_off = 2;
            else if (base == ST_META || base == ST_SMALL) baseline_off = sh - 15;
            else baseline_off = sh - 17;
            if (baseline_off < 0) baseline_off = 0;

            if (base == ST_BTN) {
                brc.left = sx;
                brc.top = sy + 1;
                brc.right = sx + sw;
                brc.bottom = sy + sh - 1;
                FillRect(hdc, &brc, hFace);
                draw_bevel_rect(hdc, brc.left, brc.top, brc.right, brc.bottom, 0);
                SetTextColor(hdc, COL_BLACK);
                TextOut(hdc, sx + 9, sy + 5, (LPSTR)buf, (int)len);
            } else if (base == ST_INPUT) {
                brc.left = sx;
                brc.top = sy + 1;
                brc.right = sx + sw;
                brc.bottom = sy + sh - 1;
                FillRect(hdc, &brc, hWhite);
                old_p = (HPEN)SelectObject(hdc, hRule);
                MoveTo(hdc, brc.left, brc.bottom - 1);
                LineTo(hdc, brc.left, brc.top);
                LineTo(hdc, brc.right - 1, brc.top);
                SelectObject(hdc, old_p);
                old_p = (HPEN)SelectObject(hdc, (HPEN)GetStockObject(BLACK_PEN));
                MoveTo(hdc, brc.left + 1, brc.bottom - 2);
                LineTo(hdc, brc.left + 1, brc.top + 1);
                LineTo(hdc, brc.right - 2, brc.top + 1);
                SelectObject(hdc, old_p);
                old_p = (HPEN)SelectObject(hdc, hBanPen);
                MoveTo(hdc, brc.right - 1, brc.top);
                LineTo(hdc, brc.right - 1, brc.bottom - 1);
                LineTo(hdc, brc.left - 1, brc.bottom - 1);
                SelectObject(hdc, old_p);
                SetTextColor(hdc, COL_MUTED);
                tx = sx + 6;
                ty = sy + 5;
                ExtTextOut(hdc, tx, ty, ETO_CLIPPED, &brc, (LPSTR)buf, (int)len, NULL);
            } else if (base == ST_IMG) {
                brc.left = sx;
                brc.top = sy + 1;
                brc.right = sx + sw;
                brc.bottom = sy + sh - 2;
                FillRect(hdc, &brc, hBanner);
                old_p = (HPEN)SelectObject(hdc, hBanPen);
                Rectangle(hdc, brc.left, brc.top, brc.right, brc.bottom);
                SelectObject(hdc, old_p);
                SetTextColor(hdc, (st & ST_FLAG_LINK) ? COL_LINK : COL_MUTED);
                TextOut(hdc, sx + 4, sy + 3, (LPSTR)buf, (int)len);
            } else if (base == ST_CODE) {
                brc.left = sx - 1;
                brc.top = sy + 1;
                brc.right = sx + sw + 1;
                brc.bottom = sy + sh - 1;
                FillRect(hdc, &brc, hCode);
                SetTextColor(hdc, (st & ST_FLAG_LINK) ? COL_LINK : COL_CODE_FG);
                TextOut(hdc, sx, sy + baseline_off, (LPSTR)buf, (int)len);
            } else {
                if (st & ST_FLAG_LINK || base == ST_LINK) {
                    SetTextColor(hdc, COL_LINK);
                } else if (base == ST_H1) {
                    SetTextColor(hdc, COL_H1);
                } else if (base == ST_H2) {
                    SetTextColor(hdc, COL_H2);
                } else if (base == ST_H3) {
                    SetTextColor(hdc, COL_H3);
                } else if (base == ST_META || base == ST_SMALL) {
                    SetTextColor(hdc, COL_MUTED);
                } else {
                    SetTextColor(hdc, COL_TEXT);
                }
                TextOut(hdc, sx, sy + baseline_off, (LPSTR)buf, (int)len);
            }
        }
    }

    SelectObject(hdc, old_f);
    GlobalUnlock(g_hText);
    GlobalUnlock(g_hSpans);
    GlobalUnlock(g_hLines);
    DeleteObject(hRule);
    DeleteObject(hBanPen);
    DeleteObject(hDot);
    DeleteObject(hBanner);
    DeleteObject(hCode);
    DeleteObject(hFace);
    DeleteObject(hWhite);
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
    char target[320];
    char msgbuf[200];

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
            if (max_scroll <= 30000L) {
                g_scroll_y = (long)pos;
            } else {
                g_scroll_y = ((long)pos * max_scroll) / 30000L;
            }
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
        href = hit_test_link((int)LOWORD(lParam), (int)HIWORD(lParam));
        if (href > 0U && doc_get_link(href, target, (int)sizeof(target))) {
            navigate_url(target, 1);
        }
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

/* ---------- Main window layout, painting & WndProc ---------- */

static void create_fonts(void)
{
    g_fUI     = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    g_fBody   = CreateFont(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fBold   = CreateFont(-14, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fItalic = CreateFont(-14, 0, 0, 0, FW_NORMAL, 1, 0, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fLink   = CreateFont(-14, 0, 0, 0, FW_NORMAL, 0, 1, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fH1     = CreateFont(-23, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fH2     = CreateFont(-18, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fH3     = CreateFont(-15, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "Arial");
    g_fCode   = CreateFont(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           FIXED_PITCH | FF_MODERN, "Courier New");
    g_fSmall  = CreateFont(-11, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
}

static void destroy_fonts(void)
{
    if (g_fUI)     DeleteObject(g_fUI);
    if (g_fBody)   DeleteObject(g_fBody);
    if (g_fBold)   DeleteObject(g_fBold);
    if (g_fItalic) DeleteObject(g_fItalic);
    if (g_fLink)   DeleteObject(g_fLink);
    if (g_fH1)     DeleteObject(g_fH1);
    if (g_fH2)     DeleteObject(g_fH2);
    if (g_fH3)     DeleteObject(g_fH3);
    if (g_fCode)   DeleteObject(g_fCode);
    if (g_fSmall)  DeleteObject(g_fSmall);
}

static void layout_main(HWND hWnd)
{
    RECT rc;
    int w;
    int h;
    int btn_block;
    int url_w;
    int x;
    int doc_h;

    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    btn_block = 31 + 3 + 34 + 3 + 52 + 3 + 44 + 3 + 58 + 3 + 58 + 3 + 68 + 4;
    url_w = w - btn_block;
    if (url_w < 80) url_w = 80;

    MoveWindow(g_hBack, 4, 4, 24, 24, TRUE);
    MoveWindow(g_hUrl, 31, 5, url_w, 22, TRUE);
    x = 34 + url_w;
    MoveWindow(GetDlgItem(hWnd, ID_GO),          x, 4, 34, 24, TRUE); x += 37;
    MoveWindow(GetDlgItem(hWnd, ID_GOOGLE),      x, 4, 52, 24, TRUE); x += 55;
    MoveWindow(GetDlgItem(hWnd, ID_MSFT),        x, 4, 44, 24, TRUE); x += 47;
    MoveWindow(GetDlgItem(hWnd, ID_CHATGPT),     x, 4, 58, 24, TRUE); x += 61;
    MoveWindow(GetDlgItem(hWnd, ID_EXAMPLE),     x, 4, 58, 24, TRUE); x += 61;
    MoveWindow(GetDlgItem(hWnd, ID_AI_SIMPLIFY), x, 4, 68, 24, TRUE);

    doc_h = h - TOOLBAR_H - STATUS_H - 6;
    if (doc_h < 40) doc_h = 40;
    MoveWindow(g_hDoc, 5, TOOLBAR_H + 2, w - 10, doc_h, TRUE);
}

static void paint_main_chrome(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    RECT src;
    HBRUSH hFace;
    HBRUSH hLock;
    HPEN pPen;
    HPEN old_p;
    HFONT old_f;
    int w;
    int h;
    int sy;
    COLORREF lock_col;

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;

    hFace = CreateSolidBrush(COL_FACE);
    FillRect(hdc, &rc, hFace);
    DeleteObject(hFace);

    /* Sunken frame around document canvas */
    draw_bevel_rect(hdc, 3, TOOLBAR_H, w - 3, h - STATUS_H - 2, 1);

    /* Status bar recessed pane */
    sy = h - STATUS_H;
    draw_bevel_rect(hdc, 3, sy + 2, w - 3, h - 2, 1);

    /* Tiny padlock/globe security indicator */
    if (g_is_error_page) lock_col = COL_ERR_RED;
    else if (g_is_tls_page || g_is_welcome) lock_col = COL_TLS_GREEN;
    else lock_col = COL_HTTP_AMBER;

    hLock = CreateSolidBrush(lock_col);
    src.left = 10;
    src.top = sy + 10;
    src.right = 19;
    src.bottom = sy + 18;
    FillRect(hdc, &src, hLock);
    DeleteObject(hLock);
    pPen = CreatePen(PS_SOLID, 1, lock_col);
    old_p = (HPEN)SelectObject(hdc, pPen);
    if (g_is_tls_page || g_is_welcome) {
        MoveTo(hdc, 12, sy + 10);
        LineTo(hdc, 12, sy + 6);
        LineTo(hdc, 16, sy + 6);
        LineTo(hdc, 16, sy + 10);
    }
    SelectObject(hdc, old_p);
    DeleteObject(pPen);

    /* Status text */
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, g_is_error_page ? COL_ERR_RED : COL_BLACK);
    old_f = (HFONT)SelectObject(hdc, g_fUI);
    src.left = 24;
    src.top = sy + 4;
    src.right = w - 6;
    src.bottom = h - 3;
    ExtTextOut(hdc, 24, sy + 6, ETO_CLIPPED, &src,
               (LPSTR)g_status, (int)strlen(g_status), NULL);
    SelectObject(hdc, old_f);

    EndPaint(hWnd, &ps);
}

static void init_doc_pools(void)
{
    g_hSpans    = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)MAX_SPANS * (DWORD)sizeof(DOC_SPAN));
    g_hLines    = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)MAX_LINES * (DWORD)sizeof(DOC_LINE));
    g_hText     = GlobalAlloc(GMEM_MOVEABLE, (DWORD)TEXT_POOL_CAP);
    g_hHrefs    = GlobalAlloc(GMEM_MOVEABLE, (DWORD)HREF_POOL_CAP);
    g_hLinkOffs = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)MAX_LINKS * (DWORD)sizeof(unsigned int));
    g_hHist     = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)MAX_HISTORY * (DWORD)HIST_URL_CAP);
}

static void free_doc_pools(void)
{
    if (g_hSpans)    { GlobalFree(g_hSpans);    g_hSpans = NULL; }
    if (g_hLines)    { GlobalFree(g_hLines);    g_hLines = NULL; }
    if (g_hText)     { GlobalFree(g_hText);     g_hText = NULL; }
    if (g_hHrefs)    { GlobalFree(g_hHrefs);    g_hHrefs = NULL; }
    if (g_hLinkOffs) { GlobalFree(g_hLinkOffs); g_hLinkOffs = NULL; }
    if (g_hHist)     { GlobalFree(g_hHist);     g_hHist = NULL; }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char url[320];
    HWND hBtn;

    switch (msg) {
    case WM_CREATE:
        g_hMain = hWnd;
        create_fonts();
        init_doc_pools();

        g_hBack = CreateWindow("BUTTON", "<", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_DISABLED,
                               4, 4, 24, 24, hWnd, (HMENU)ID_BACK, g_hInst, NULL);
        SendMessage(g_hBack, WM_SETFONT, (WPARAM)g_fUI, FALSE);

        g_hUrl = CreateWindow("EDIT", "https://www.google.com/",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                              31, 5, 360, 22, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        SendMessage(g_hUrl, WM_SETFONT, (WPARAM)g_fUI, FALSE);

        hBtn = CreateWindow("BUTTON", "Go", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                            394, 4, 34, 24, hWnd, (HMENU)ID_GO, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Google", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            431, 4, 52, 24, hWnd, (HMENU)ID_GOOGLE, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fUI, FALSE);
        hBtn = CreateWindow("BUTTON", "MSFT", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            486, 4, 44, 24, hWnd, (HMENU)ID_MSFT, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fUI, FALSE);
        hBtn = CreateWindow("BUTTON", "ChatGPT", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            533, 4, 58, 24, hWnd, (HMENU)ID_CHATGPT, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Example", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            594, 4, 58, 24, hWnd, (HMENU)ID_EXAMPLE, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fUI, FALSE);
        hBtn = CreateWindow("BUTTON", "AI Simplify", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            655, 4, 68, 24, hWnd, (HMENU)ID_AI_SIMPLIFY, g_hInst, NULL);
        SendMessage(hBtn, WM_SETFONT, (WPARAM)g_fUI, FALSE);

        g_hDoc = CreateWindow("Web92DocClass", "",
                              WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP,
                              5, TOOLBAR_H + 2, 680, 400, hWnd, (HMENU)ID_DOC, g_hInst, NULL);

        layout_main(hWnd);
        raw_load_static(g_welcome_html);
        g_is_welcome = 1;
        g_is_tls_page = 0;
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
            if (hist_get_prev(url, (int)sizeof(url))) {
                navigate_url(url, 0);
            }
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
    int i;
    int cmd_len;

    g_hInst = hInst;
    g_roots_loaded = tls92_load_win16_roots(hInst);
    if (g_roots_loaded < 0) {
        g_roots_loaded = 0;
    }
    load_key_from_dos_env();
    g_startup_url[0] = '\0';
    if (lpCmd && lpCmd[0]) {
        i = 0;
        cmd_len = 0;
        while (lpCmd[i] == ' ' || lpCmd[i] == '\t' || lpCmd[i] == '"') i++;
        while (lpCmd[i] && lpCmd[i] != '"' && cmd_len < (int)sizeof(g_startup_url) - 1) {
            g_startup_url[cmd_len++] = lpCmd[i++];
        }
        g_startup_url[cmd_len] = '\0';
        trim_ws(g_startup_url);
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

        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = DocProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = NULL;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "Web92DocClass";
        RegisterClass(&wc);

        wc.lpfnWndProc = KeyDlgProc;
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = "Web92KeyDlgClass";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("Web92Class", "Web92 - Windows 3.1 TLS 1.3 Browser",
                        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                        32, 24, 728, 508,
                        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetFocus() == g_hUrl) {
            SendMessage(hWnd, WM_COMMAND, ID_GO, 0L);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
