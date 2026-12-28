/*
 * css92.c - Pure ANSI C89 CSS1/2/3-subset parser, cascade resolver,
 *           custom properties (--var / var()), and Box + Flex + Table layout.
 *
 * All tables and pools live in far GlobalAlloc memory (< 64 KB each).
 */

#include <string.h>
#include "css92.h"

#if defined(_MSC_VER) && defined(M_I86)
static HGLOBAL css_alloc(unsigned long sz)
{
    return GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sz);
}
static void H5_FAR *css_glock(HGLOBAL h)
{
    return h ? (void H5_FAR *)GlobalLock(h) : NULL;
}
static void css_gunlock(HGLOBAL h)
{
    if (h) GlobalUnlock(h);
}
static void css_gfree(HGLOBAL h)
{
    if (h) GlobalFree(h);
}
#else
static HGLOBAL css_alloc(unsigned long sz)
{
    return calloc(1U, (size_t)sz);
}
static void H5_FAR *css_glock(HGLOBAL h)
{
    return (void H5_FAR *)h;
}
static void css_gunlock(HGLOBAL h)
{
    (void)h;
}
static void css_gfree(HGLOBAL h)
{
    if (h) free(h);
}
#endif

/* ---------- Property IDs ---------- */
#define P_NONE          0
#define P_COLOR         1
#define P_BG            2
#define P_BG_COLOR      3
#define P_FONT_SIZE     4
#define P_FONT_WEIGHT   5
#define P_FONT_STYLE    6
#define P_FONT_FAMILY   7
#define P_TEXT_DEC      8
#define P_TEXT_ALIGN    9
#define P_DISPLAY       10
#define P_FLEX_DIR      11
#define P_JUSTIFY       12
#define P_FLEX          13
#define P_FLEX_GROW     14
#define P_GAP           15
#define P_MARGIN        16
#define P_MARGIN_T      17
#define P_MARGIN_R      18
#define P_MARGIN_B      19
#define P_MARGIN_L      20
#define P_PADDING       21
#define P_PADDING_T     22
#define P_PADDING_R     23
#define P_PADDING_B     24
#define P_PADDING_L     25
#define P_BORDER        26
#define P_BORDER_T      27
#define P_BORDER_R      28
#define P_BORDER_B      29
#define P_BORDER_L      30
#define P_BORDER_W      31
#define P_BORDER_COL    32
#define P_BORDER_STYLE  33
#define P_BORDER_RAD    34
#define P_WIDTH         35
#define P_MAX_WIDTH     36
#define P_HEIGHT        37
#define P_LINE_HEIGHT   38
#define P_LIST_STYLE    39
#define P_VISIBILITY    40
#define P_CUSTOM_VAR    41
#define P_WHITE_SPACE   42
#define P_FLOAT         43
#define P_POSITION      44
#define P_RIGHT         45
#define P_TOP           46

/* ---------- Small string / parsing helpers ---------- */

static char c_low(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static int c_sp(char c)
{
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f');
}

static int c_is_digit(char c)
{
    return (c >= '0' && c <= '9');
}

static int c_hex_val(char c)
{
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

static int c_ci_eq(const char H5_FAR *a, const char H5_FAR *b)
{
    int i;
    for (i = 0; a[i] || b[i]; i++) {
        if (c_low(a[i]) != c_low(b[i])) return 0;
    }
    return 1;
}

static int c_ci_starts(const char H5_FAR *s, const char H5_FAR *pref)
{
    int i;
    for (i = 0; pref[i]; i++) {
        if (!s[i] || c_low(s[i]) != c_low(pref[i])) return 0;
    }
    return 1;
}

static int c_ci_contains(const char H5_FAR *hay, const char H5_FAR *needle)
{
    int i;
    if (!needle[0]) return 1;
    for (i = 0; hay[i]; i++) {
        if (c_ci_starts(hay + i, needle)) return 1;
    }
    return 0;
}

static void c_copy(char H5_FAR *dst, int cap, const char H5_FAR *src)
{
    int i;
    if (cap <= 0) return;
    i = 0;
    while (src && src[i] && i < cap - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void c_trim(char H5_FAR *s)
{
    int len;
    int st;
    int i;

    len = 0;
    while (s[len]) len++;
    while (len > 0 && c_sp(s[len - 1])) s[--len] = '\0';
    st = 0;
    while (s[st] && c_sp(s[st])) st++;
    if (st > 0) {
        for (i = 0; s[st + i]; i++) s[i] = s[st + i];
        s[i] = '\0';
    }
}

static int c_parse_int(const char H5_FAR *s, int *adv)
{
    int neg;
    int v;
    int i;
    int dec;
    int scale;

    i = 0;
    while (s[i] && c_sp(s[i])) i++;
    neg = 0;
    if (s[i] == '-') { neg = 1; i++; }
    else if (s[i] == '+') { i++; }
    v = 0;
    while (c_is_digit(s[i])) {
        if (v < 3000) v = v * 10 + (int)(s[i] - '0');
        i++;
    }
    if (s[i] == '.') {
        i++;
        dec = 0;
        scale = 1;
        while (c_is_digit(s[i])) {
            if (scale == 1) dec = (int)(s[i] - '0');
            scale = 10;
            i++;
        }
        if (dec >= 5) v++;
    }
    if (adv) *adv = i;
    return neg ? -v : v;
}

static CSS_RGB make_rgb(unsigned char r, unsigned char g, unsigned char b)
{
    CSS_RGB c;
    c.r = r; c.g = g; c.b = b; c.set = 1;
    return c;
}

static CSS_RGB no_rgb(void)
{
    CSS_RGB c;
    c.r = 0; c.g = 0; c.b = 0; c.set = 0;
    return c;
}

static void css_record_pal_col(CSS_CTX H5_FAR *ctx, CSS_RGB c)
{
    unsigned int i;
    if (!c.set) return;
    /* Ignore pure black/white (always in Win31 static 20 colors) */
    if ((c.r == 0 && c.g == 0 && c.b == 0) ||
        (c.r == 255 && c.g == 255 && c.b == 255)) {
        return;
    }
    for (i = 0U; i < ctx->pal_col_count; i++) {
        if (ctx->pal_cols[i].r == c.r &&
            ctx->pal_cols[i].g == c.g &&
            ctx->pal_cols[i].b == c.b) {
            return;
        }
    }
    if (ctx->pal_col_count < CSS_MAX_PAL_COLS) {
        ctx->pal_cols[ctx->pal_col_count++] = c;
    }
}

/* ---------- Compact named color table (single packed table, tiny DGROUP) ---------- */

static const unsigned char g_named_cols[] =
    "black\0\x00\x00\x00" "white\0\xff\xff\xff" "red\0\xff\x00\x00"
    "lime\0\x00\xff\x00" "green\0\x00\x80\x00" "blue\0\x00\x00\xff"
    "navy\0\x00\x00\x80" "yellow\0\xff\xff\x00" "gold\0\xff\xd7\x00"
    "orange\0\xff\xa5\x00" "cyan\0\x00\xff\xff" "aqua\0\x00\xff\xff"
    "teal\0\x00\x80\x80" "magenta\0\xff\x00\xff" "purple\0\x80\x00\x80"
    "maroon\0\x80\x00\x00" "olive\0\x80\x80\x00" "pink\0\xff\xc0\xcb"
    "gray\0\x80\x80\x80" "grey\0\x80\x80\x80" "silver\0\xc0\xc0\xc0"
    "darkgray\0\x64\x64\x64" "darkgrey\0\x64\x64\x64"
    "lightgray\0\xd3\xd3\xd3" "lightgrey\0\xd3\xd3\xd3"
    "whitesmoke\0\xf5\xf5\xf5" "aliceblue\0\xf0\xf8\xff"
    "beige\0\xf5\xf5\xdc" "ivory\0\xff\xff\xf0" "khaki\0\xf0\xe6\x8c"
    "cornsilk\0\xff\xf8\xdc" "crimson\0\xdc\x14\x3c" "coral\0\xff\x7f\x50"
    "indigo\0\x4b\x00\x82" "royalblue\0\x41\x69\xe1" "steelblue\0\x46\x82\xb4"
    "dodgerblue\0\x1e\x90\xff" "skyblue\0\x87\xce\xeb" "lightblue\0\xad\xd8\xe6"
    "darkblue\0\x00\x00\x8b" "midnightblue\0\x19\x19\x70"
    "slategray\0\x70\x80\x90" "slategrey\0\x70\x80\x90"
    "darkgreen\0\x00\x64\x00" "seagreen\0\x2e\x8b\x57"
    "brown\0\xa5\x2a\x2a" "salmon\0\xfa\x80\x72" "violet\0\xee\x82\xee"
    "\0";

static int css_parse_color_token(const char H5_FAR *s, CSS_RGB *out)
{
    const unsigned char *p;
    int i;
    int h0, h1, h2, h3, h4, h5;
    int r, g, b;
    int adv;

    while (*s && c_sp(*s)) s++;
    if (!*s) return 0;

    if (c_ci_starts(s, "transparent") || c_ci_starts(s, "none")) {
        *out = no_rgb();
        return 1;
    }

    if (s[0] == '#') {
        h0 = c_hex_val(s[1]);
        h1 = (h0 >= 0) ? c_hex_val(s[2]) : -1;
        h2 = (h1 >= 0) ? c_hex_val(s[3]) : -1;
        if (h0 < 0 || h1 < 0 || h2 < 0) return 0;
        h3 = c_hex_val(s[4]);
        h4 = (h3 >= 0) ? c_hex_val(s[5]) : -1;
        h5 = (h4 >= 0) ? c_hex_val(s[6]) : -1;
        if (h3 >= 0 && h4 >= 0 && h5 >= 0) {
            *out = make_rgb((unsigned char)((h0 << 4) | h1),
                            (unsigned char)((h2 << 4) | h3),
                            (unsigned char)((h4 << 4) | h5));
            return 1;
        }
        *out = make_rgb((unsigned char)((h0 << 4) | h0),
                        (unsigned char)((h1 << 4) | h1),
                        (unsigned char)((h2 << 4) | h2));
        return 1;
    }

    if (c_ci_starts(s, "rgb(") || c_ci_starts(s, "rgba(")) {
        const char H5_FAR *q;
        q = s;
        while (*q && *q != '(') q++;
        if (*q != '(') return 0;
        q++;
        r = c_parse_int(q, &adv); q += adv;
        while (*q && (*q == ',' || c_sp(*q))) q++;
        g = c_parse_int(q, &adv); q += adv;
        while (*q && (*q == ',' || c_sp(*q))) q++;
        b = c_parse_int(q, &adv); q += adv;
        if (r < 0) r = 0; if (r > 255) r = 255;
        if (g < 0) g = 0; if (g > 255) g = 255;
        if (b < 0) b = 0; if (b > 255) b = 255;
        *out = make_rgb((unsigned char)r, (unsigned char)g, (unsigned char)b);
        return 1;
    }

    /* Named color lookup */
    p = g_named_cols;
    while (*p) {
        i = 0;
        while (p[i] && s[i] && p[i] == (unsigned char)c_low(s[i])) i++;
        if (p[i] == '\0' && (s[i] == '\0' || c_sp(s[i]) || s[i] == ',' ||
                             s[i] == ')' || s[i] == ';')) {
            *out = make_rgb(p[i + 1], p[i + 2], p[i + 3]);
            return 1;
        }
        while (*p) p++;
        p += 4;
    }
    return 0;
}

static int css_parse_color_in_val(const char H5_FAR *s, CSS_RGB *out)
{
    int i;
    /* Try direct start first */
    if (css_parse_color_token(s, out)) return 1;
    /* Scan tokens (e.g. "1px solid #1d4ed8" or "linear-gradient(90deg, #1e3a8a, #3b82f6)") */
    for (i = 0; s[i]; i++) {
        if (s[i] == '#' ||
            (c_ci_starts(s + i, "rgb(") || c_ci_starts(s + i, "rgba("))) {
            if (css_parse_color_token(s + i, out)) return 1;
        }
        if ((i == 0 || c_sp(s[i - 1]) || s[i - 1] == ',' || s[i - 1] == '(') &&
            ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z'))) {
            if (css_parse_color_token(s + i, out)) return 1;
        }
    }
    return 0;
}

/* ---------- Length parsing ---------- */

static int css_parse_px(const char H5_FAR *s, int ref_px, int *out_px, int *is_pct, int *adv)
{
    int v;
    int a;
    int neg;
    const char H5_FAR *p;
    int frac;

    if (is_pct) *is_pct = 0;
    p = s;
    while (*p && c_sp(*p)) p++;
    if (c_ci_starts(p, "auto")) {
        if (adv) *adv = (int)(p - s) + 4;
        return 0;
    }
    neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    if (!c_is_digit(*p) && *p != '.') return 0;

    v = 0;
    while (c_is_digit(*p)) {
        if (v < 3000) v = v * 10 + (int)(*p - '0');
        p++;
    }
    frac = 0;
    if (*p == '.') {
        p++;
        if (c_is_digit(*p)) frac = (int)(*p - '0');
        while (c_is_digit(*p)) p++;
    }

    if (c_ci_starts(p, "px")) {
        p += 2;
        if (frac >= 5) v++;
    } else if (c_ci_starts(p, "pt")) {
        p += 2;
        v = (v * 4 + 1) / 3;
    } else if (c_ci_starts(p, "rem") || c_ci_starts(p, "em")) {
        a = c_ci_starts(p, "rem") ? 14 : (ref_px > 0 ? ref_px : 14);
        v = (v * 10 + frac) * a / 10;
        p += c_ci_starts(p, "rem") ? 3 : 2;
    } else if (*p == '%') {
        p++;
        if (is_pct) *is_pct = 1;
        if (ref_px > 0) {
            *out_px = neg ? -v : v;
            if (adv) *adv = (int)(p - s);
            return 1;
        }
    } else {
        if (frac >= 5) v++;
    }
    if (adv) *adv = (int)(p - s);
    *out_px = neg ? -v : v;
    return 1;
}

static int css_parse_box_4(const char H5_FAR *val, int out[4], int *auto_lr)
{
    int vals[4];
    int n;
    int adv;
    const char H5_FAR *p;
    int px;
    int is_auto;

    n = 0;
    if (auto_lr) *auto_lr = 0;
    p = val;
    while (*p && n < 4) {
        while (*p && c_sp(*p)) p++;
        if (!*p) break;
        is_auto = 0;
        if (c_ci_starts(p, "auto")) {
            is_auto = 1;
            px = 0;
            adv = 4;
            if (n == 1 || n == 3) {
                if (auto_lr) *auto_lr = 1;
            }
        } else if (!css_parse_px(p, 14, &px, NULL, &adv)) {
            while (*p && !c_sp(*p)) p++;
            continue;
        }
        vals[n++] = is_auto ? 0 : px;
        p += adv;
    }
    if (n == 0) return 0;
    if (n == 1) {
        out[0] = out[1] = out[2] = out[3] = vals[0];
    } else if (n == 2) {
        out[0] = out[2] = vals[0];
        out[1] = out[3] = vals[1];
    } else if (n == 3) {
        out[0] = vals[0];
        out[1] = out[3] = vals[1];
        out[2] = vals[2];
    } else {
        out[0] = vals[0]; out[1] = vals[1];
        out[2] = vals[2]; out[3] = vals[3];
    }
    return n;
}

/* ---------- Property name lookup ---------- */

static unsigned char css_lookup_prop(const char H5_FAR *name)
{
    if (name[0] == '-' && name[1] == '-') return P_CUSTOM_VAR;
    if (c_ci_eq(name, "color")) return P_COLOR;
    if (c_ci_eq(name, "background")) return P_BG;
    if (c_ci_eq(name, "background-color")) return P_BG_COLOR;
    if (c_ci_eq(name, "font-size")) return P_FONT_SIZE;
    if (c_ci_eq(name, "font-weight")) return P_FONT_WEIGHT;
    if (c_ci_eq(name, "font-style")) return P_FONT_STYLE;
    if (c_ci_eq(name, "font-family")) return P_FONT_FAMILY;
    if (c_ci_eq(name, "text-decoration")) return P_TEXT_DEC;
    if (c_ci_eq(name, "text-align")) return P_TEXT_ALIGN;
    if (c_ci_eq(name, "display")) return P_DISPLAY;
    if (c_ci_eq(name, "flex-direction")) return P_FLEX_DIR;
    if (c_ci_eq(name, "justify-content")) return P_JUSTIFY;
    if (c_ci_eq(name, "flex")) return P_FLEX;
    if (c_ci_eq(name, "flex-grow")) return P_FLEX_GROW;
    if (c_ci_eq(name, "gap") || c_ci_eq(name, "column-gap")) return P_GAP;
    if (c_ci_eq(name, "margin")) return P_MARGIN;
    if (c_ci_eq(name, "margin-top")) return P_MARGIN_T;
    if (c_ci_eq(name, "margin-right")) return P_MARGIN_R;
    if (c_ci_eq(name, "margin-bottom")) return P_MARGIN_B;
    if (c_ci_eq(name, "margin-left")) return P_MARGIN_L;
    if (c_ci_eq(name, "padding")) return P_PADDING;
    if (c_ci_eq(name, "padding-top")) return P_PADDING_T;
    if (c_ci_eq(name, "padding-right")) return P_PADDING_R;
    if (c_ci_eq(name, "padding-bottom")) return P_PADDING_B;
    if (c_ci_eq(name, "padding-left")) return P_PADDING_L;
    if (c_ci_eq(name, "border")) return P_BORDER;
    if (c_ci_eq(name, "border-top")) return P_BORDER_T;
    if (c_ci_eq(name, "border-right")) return P_BORDER_R;
    if (c_ci_eq(name, "border-bottom")) return P_BORDER_B;
    if (c_ci_eq(name, "border-left")) return P_BORDER_L;
    if (c_ci_eq(name, "border-width")) return P_BORDER_W;
    if (c_ci_eq(name, "border-color")) return P_BORDER_COL;
    if (c_ci_eq(name, "border-style")) return P_BORDER_STYLE;
    if (c_ci_eq(name, "border-radius")) return P_BORDER_RAD;
    if (c_ci_eq(name, "width")) return P_WIDTH;
    if (c_ci_eq(name, "max-width")) return P_MAX_WIDTH;
    if (c_ci_eq(name, "height")) return P_HEIGHT;
    if (c_ci_eq(name, "line-height")) return P_LINE_HEIGHT;
    if (c_ci_eq(name, "list-style") || c_ci_eq(name, "list-style-type")) return P_LIST_STYLE;
    if (c_ci_eq(name, "visibility")) return P_VISIBILITY;
    if (c_ci_eq(name, "white-space")) return P_WHITE_SPACE;
    if (c_ci_eq(name, "float")) return P_FLOAT;
    if (c_ci_eq(name, "position")) return P_POSITION;
    if (c_ci_eq(name, "right")) return P_RIGHT;
    if (c_ci_eq(name, "top")) return P_TOP;
    return P_NONE;
}

/* ---------- Lifecycle ---------- */

static void css_fzero(void H5_FAR *ptr, unsigned int len)
{
    unsigned char H5_FAR *p;
    unsigned int i;
    p = (unsigned char H5_FAR *)ptr;
    for (i = 0U; i < len; i++) p[i] = 0;
}

static unsigned int css_fstrlen(const char H5_FAR *s)
{
    unsigned int n;
    n = 0U;
    if (!s) return 0U;
    while (s[n]) n++;
    return n;
}

int css_init(CSS_CTX H5_FAR *ctx)
{
    css_fzero(ctx, (unsigned int)sizeof(*ctx));
    ctx->h_vars      = css_alloc((unsigned long)CSS_MAX_VARS * (unsigned long)sizeof(CSS_VAR));
    ctx->h_rules     = css_alloc((unsigned long)CSS_MAX_RULES * (unsigned long)sizeof(CSS_RULE));
    ctx->h_decls     = css_alloc((unsigned long)CSS_MAX_DECLS * (unsigned long)sizeof(CSS_DECL));
    ctx->h_vals      = css_alloc((unsigned long)CSS_VAL_POOL_CAP);
    ctx->h_styles    = css_alloc((unsigned long)H5_MAX_NODES * (unsigned long)sizeof(CSS_STYLE));
    ctx->h_boxes     = css_alloc((unsigned long)CSS_MAX_BOXES * (unsigned long)sizeof(CSS_BOX));
    ctx->h_spans     = css_alloc((unsigned long)CSS_MAX_SPANS * (unsigned long)sizeof(CSS_SPAN));
    ctx->h_span_text = css_alloc((unsigned long)CSS_SPAN_TEXT_CAP);
    if (!ctx->h_vars || !ctx->h_rules || !ctx->h_decls || !ctx->h_vals ||
        !ctx->h_styles || !ctx->h_boxes || !ctx->h_spans || !ctx->h_span_text) {
        css_free(ctx);
        return -1;
    }
    ctx->body_bg = make_rgb(255, 255, 255);
    return 0;
}

void css_free(CSS_CTX H5_FAR *ctx)
{
    css_unlock(ctx);
    css_gfree(ctx->h_vars);      ctx->h_vars = NULL;
    css_gfree(ctx->h_rules);     ctx->h_rules = NULL;
    css_gfree(ctx->h_decls);     ctx->h_decls = NULL;
    css_gfree(ctx->h_vals);      ctx->h_vals = NULL;
    css_gfree(ctx->h_styles);    ctx->h_styles = NULL;
    css_gfree(ctx->h_boxes);     ctx->h_boxes = NULL;
    css_gfree(ctx->h_spans);     ctx->h_spans = NULL;
    css_gfree(ctx->h_span_text); ctx->h_span_text = NULL;
}

int css_lock(CSS_CTX H5_FAR *ctx)
{
    if (ctx->vars && ctx->rules && ctx->decls && ctx->vals &&
        ctx->styles && ctx->boxes && ctx->spans && ctx->span_text) {
        return 0;
    }
    ctx->vars      = (CSS_VAR H5_FAR *)css_glock(ctx->h_vars);
    ctx->rules     = (CSS_RULE H5_FAR *)css_glock(ctx->h_rules);
    ctx->decls     = (CSS_DECL H5_FAR *)css_glock(ctx->h_decls);
    ctx->vals      = (char H5_FAR *)css_glock(ctx->h_vals);
    ctx->styles    = (CSS_STYLE H5_FAR *)css_glock(ctx->h_styles);
    ctx->boxes     = (CSS_BOX H5_FAR *)css_glock(ctx->h_boxes);
    ctx->spans     = (CSS_SPAN H5_FAR *)css_glock(ctx->h_spans);
    ctx->span_text = (char H5_FAR *)css_glock(ctx->h_span_text);
    if (!ctx->vars || !ctx->rules || !ctx->decls || !ctx->vals ||
        !ctx->styles || !ctx->boxes || !ctx->spans || !ctx->span_text) {
        css_unlock(ctx);
        return -1;
    }
    return 0;
}

void css_unlock(CSS_CTX H5_FAR *ctx)
{
    if (ctx->vars)      { css_gunlock(ctx->h_vars);      ctx->vars = NULL; }
    if (ctx->rules)     { css_gunlock(ctx->h_rules);     ctx->rules = NULL; }
    if (ctx->decls)     { css_gunlock(ctx->h_decls);     ctx->decls = NULL; }
    if (ctx->vals)      { css_gunlock(ctx->h_vals);      ctx->vals = NULL; }
    if (ctx->styles)    { css_gunlock(ctx->h_styles);    ctx->styles = NULL; }
    if (ctx->boxes)     { css_gunlock(ctx->h_boxes);     ctx->boxes = NULL; }
    if (ctx->spans)     { css_gunlock(ctx->h_spans);     ctx->spans = NULL; }
    if (ctx->span_text) { css_gunlock(ctx->h_span_text); ctx->span_text = NULL; }
}

void css_reset(CSS_CTX H5_FAR *ctx)
{
    ctx->var_count = 0U;
    ctx->rule_count = 0U;
    ctx->decl_count = 0U;
    ctx->val_used = 0U;
    ctx->box_count = 0U;
    ctx->span_count = 0U;
    ctx->span_text_used = 0U;
    ctx->rule_order = 0U;
    ctx->doc_height = 0L;
    ctx->visible_chars = 0;
    ctx->styled_boxes = 0;
    ctx->pal_col_count = 0U;
    ctx->body_bg = make_rgb(255, 255, 255);
}

void css_set_img_cb(CSS_CTX H5_FAR *ctx, CSS_ADD_IMG_FN add_img_fn)
{
    if (ctx) ctx->add_img_fn = add_img_fn;
}

/* ---------- Custom property (--var / var()) helpers ---------- */

static void css_set_var(CSS_CTX H5_FAR *ctx, const char H5_FAR *name, const char H5_FAR *val)
{
    unsigned int i;
    for (i = 0U; i < ctx->var_count; i++) {
        if (c_ci_eq(ctx->vars[i].name, name)) {
            c_copy(ctx->vars[i].val, 64, val);
            return;
        }
    }
    if (ctx->var_count < CSS_MAX_VARS) {
        c_copy(ctx->vars[ctx->var_count].name, 32, name);
        c_copy(ctx->vars[ctx->var_count].val, 64, val);
        ctx->var_count++;
    }
}

static const char H5_FAR *css_get_var(const CSS_CTX H5_FAR *ctx, const char H5_FAR *name)
{
    unsigned int i;
    for (i = 0U; i < ctx->var_count; i++) {
        if (c_ci_eq(ctx->vars[i].name, name)) {
            return ctx->vars[i].val;
        }
    }
    return NULL;
}

static void css_resolve_vars(const CSS_CTX H5_FAR *ctx, const char H5_FAR *in,
                             char *out, int out_max, int depth)
{
    int ri;
    int wi;
    int start;
    int par;
    int nlen;
    int flen;
    char vname[32];
    char fallback[64];
    const char H5_FAR *rep;
    int k;

    if (depth > 4) {
        c_copy(out, out_max, in);
        return;
    }
    ri = 0;
    wi = 0;
    while (in[ri] && wi < out_max - 1) {
        if (c_ci_starts(in + ri, "var(")) {
            ri += 4;
            while (in[ri] && c_sp(in[ri])) ri++;
            nlen = 0;
            while (in[ri] && in[ri] != ',' && in[ri] != ')' && !c_sp(in[ri])) {
                if (nlen < (int)sizeof(vname) - 1) vname[nlen++] = in[ri];
                ri++;
            }
            vname[nlen] = '\0';
            while (in[ri] && c_sp(in[ri])) ri++;
            fallback[0] = '\0';
            if (in[ri] == ',') {
                ri++;
                while (in[ri] && c_sp(in[ri])) ri++;
                start = ri;
                par = 1;
                flen = 0;
                while (in[ri] && par > 0) {
                    if (in[ri] == '(') par++;
                    else if (in[ri] == ')') {
                        par--;
                        if (par == 0) break;
                    }
                    if (flen < (int)sizeof(fallback) - 1) fallback[flen++] = in[ri];
                    ri++;
                }
                fallback[flen] = '\0';
                c_trim(fallback);
                (void)start;
            }
            if (in[ri] == ')') ri++;
            rep = css_get_var(ctx, vname);
            if (!rep && fallback[0]) rep = fallback;
            if (rep) {
                char sub[96];
                css_resolve_vars(ctx, rep, sub, (int)sizeof(sub), depth + 1);
                for (k = 0; sub[k] && wi < out_max - 1; k++) {
                    out[wi++] = sub[k];
                }
            }
            continue;
        }
        out[wi++] = in[ri++];
    }
    out[wi] = '\0';
}

/* ---------- Val pool helper ---------- */

static unsigned int css_intern_str(CSS_CTX H5_FAR *ctx, const char H5_FAR *s, unsigned int len)
{
    unsigned int off;
    unsigned int i;

    if (len == 0U || ctx->val_used + len + 1U > CSS_VAL_POOL_CAP) {
        return 0xFFFFU;
    }
    off = ctx->val_used;
    for (i = 0U; i < len; i++) {
        ctx->vals[off + i] = s[i];
    }
    ctx->vals[off + len] = '\0';
    ctx->val_used += len + 1U;
    return off;
}

/* ---------- Selector parsing ---------- */

static int css_parse_selector_item(CSS_CTX H5_FAR *ctx, const char H5_FAR *sel,
                                   CSS_RULE *rule)
{
    const char H5_FAR *p;
    int comb;
    int id_cnt;
    int cls_cnt;
    int tag_cnt;
    CSS_SEL_PART part;
    char tok[32];
    int tlen;
    unsigned int off;

    memset(rule, 0, sizeof(*rule));
    p = sel;
    comb = 0;
    id_cnt = 0;
    cls_cnt = 0;
    tag_cnt = 0;

    while (*p) {
        while (*p && c_sp(*p)) p++;
        if (!*p) break;
        if (*p == '>') {
            comb = 2;
            p++;
            continue;
        }
        if (*p == '+' || *p == '~') {
            /* Unsupported sibling combinator: skip safely */
            return 0;
        }

        memset(&part, 0, sizeof(part));
        part.id_off = 0xFFFFU;
        part.cls_off = 0xFFFFU;
        part.cls2_off = 0xFFFFU;
        part.tag = 0xFF;
        part.comb = (unsigned char)comb;
        comb = 1; /* next part defaults to descendant */

        while (*p && !c_sp(*p) && *p != '>' && *p != '+' && *p != '~') {
            if (*p == '*') {
                p++;
                part.tag = 0xFF;
            } else if (*p == '#') {
                p++;
                tlen = 0;
                while (*p && !c_sp(*p) && *p != '.' && *p != '#' && *p != ':' &&
                       *p != '[' && *p != '>') {
                    if (tlen < (int)sizeof(tok) - 1) tok[tlen++] = *p;
                    p++;
                }
                tok[tlen] = '\0';
                if (tlen > 0) {
                    off = css_intern_str(ctx, tok, (unsigned int)tlen);
                    part.id_off = off;
                    id_cnt++;
                }
            } else if (*p == '.') {
                p++;
                tlen = 0;
                while (*p && !c_sp(*p) && *p != '.' && *p != '#' && *p != ':' &&
                       *p != '[' && *p != '>') {
                    if (tlen < (int)sizeof(tok) - 1) tok[tlen++] = *p;
                    p++;
                }
                tok[tlen] = '\0';
                if (tlen > 0) {
                    off = css_intern_str(ctx, tok, (unsigned int)tlen);
                    if (part.cls_off == 0xFFFFU) part.cls_off = off;
                    else if (part.cls2_off == 0xFFFFU) part.cls2_off = off;
                    else return 0; /* Do not falsely match 3+ class selectors (e.g. dark-mode .gb_K) */
                    cls_cnt++;
                }
            } else if (*p == ':') {
                p++;
                if (*p == ':') return 0; /* skip ::before, ::after, etc. */
                tlen = 0;
                while (*p && !c_sp(*p) && *p != '.' && *p != '#' && *p != ':' &&
                       *p != '[' && *p != '>' && *p != '(') {
                    if (tlen < (int)sizeof(tok) - 1) tok[tlen++] = c_low(*p);
                    p++;
                }
                tok[tlen] = '\0';
                if (*p == '(') {
                    int par;
                    par = 1;
                    p++;
                    while (*p && par > 0) {
                        if (*p == '(') par++;
                        else if (*p == ')') par--;
                        p++;
                    }
                    return 0; /* skip :not(...), :nth-child(...) etc. */
                }
                if (c_ci_eq(tok, "root")) {
                    rule->is_root = 1;
                    part.tag = H5_TAG_HTML;
                    cls_cnt++;
                } else {
                    /* Ignore :hover, :focus, :active, :visited etc. statically */
                    return 0;
                }
            } else if (*p == '[') {
                /* Skip attribute selector rules conservatively */
                while (*p && *p != ']') p++;
                if (*p == ']') p++;
                return 0;
            } else {
                tlen = 0;
                while (*p && !c_sp(*p) && *p != '.' && *p != '#' && *p != ':' &&
                       *p != '[' && *p != '>') {
                    if (tlen < (int)sizeof(tok) - 1) tok[tlen++] = c_low(*p);
                    p++;
                }
                tok[tlen] = '\0';
                if (tlen > 0) {
                    part.tag = h5_lookup_tag(tok);
                    if (part.tag == H5_TAG_UNKNOWN) return 0;
                    tag_cnt++;
                }
            }
        }

        if (rule->part_count < 3) {
            rule->parts[rule->part_count++] = part;
        } else {
            /* Keep rightmost 3 parts for deep chains */
            rule->parts[0] = rule->parts[1];
            rule->parts[1] = rule->parts[2];
            rule->parts[2] = part;
        }
    }

    if (rule->part_count == 0) return 0;
    if (id_cnt > 30) id_cnt = 30;
    if (cls_cnt > 30) cls_cnt = 30;
    if (tag_cnt > 30) tag_cnt = 30;
    rule->spec = (((unsigned int)id_cnt) << 10) |
                 (((unsigned int)cls_cnt) << 5) |
                 (unsigned int)tag_cnt;
    return 1;
}

static unsigned int css_parse_decl_block(CSS_CTX H5_FAR *ctx,
                                         const char H5_FAR *blk, unsigned int blen,
                                         int is_root_only, unsigned int *out_count)
{
    unsigned int p;
    unsigned int first_decl;
    char pname[32];
    int plen;
    char pval[160];
    int vlen;
    unsigned char prop;
    int important;
    int il;
    unsigned int off;
    CSS_DECL H5_FAR *d;

    first_decl = ctx->decl_count;
    *out_count = 0U;
    p = 0U;

    while (p < blen) {
        while (p < blen && (c_sp(blk[p]) || blk[p] == ';')) p++;
        if (p >= blen) break;

        /* Skip inline CSS comments */
        if (blk[p] == '/' && p + 1U < blen && blk[p + 1U] == '*') {
            p += 2U;
            while (p + 1U < blen && !(blk[p] == '*' && blk[p + 1U] == '/')) p++;
            p += 2U;
            continue;
        }

        plen = 0;
        while (p < blen && blk[p] != ':' && blk[p] != ';' && blk[p] != '}') {
            if (plen < (int)sizeof(pname) - 1) pname[plen++] = blk[p];
            p++;
        }
        pname[plen] = '\0';
        c_trim(pname);
        if (p >= blen || blk[p] != ':') {
            while (p < blen && blk[p] != ';') p++;
            continue;
        }
        p++; /* skip ':' */

        vlen = 0;
        while (p < blen && blk[p] != ';' && blk[p] != '}') {
            if (blk[p] == '/' && p + 1U < blen && blk[p + 1U] == '*') {
                p += 2U;
                while (p + 1U < blen && !(blk[p] == '*' && blk[p + 1U] == '/')) p++;
                p += 2U;
                continue;
            }
            if (vlen < (int)sizeof(pval) - 1) pval[vlen++] = blk[p];
            p++;
        }
        pval[vlen] = '\0';
        c_trim(pval);
        if (p < blen && blk[p] == ';') p++;

        if (!pname[0] || !pval[0]) continue;
        prop = css_lookup_prop(pname);
        if (prop == P_NONE) continue;

        /* Check !important */
        important = 0;
        il = 0;
        while (pval[il]) il++;
        while (il >= 10 && c_sp(pval[il - 1])) il--;
        if (il >= 10 && c_ci_eq(pval + il - 10, "!important")) {
            important = 1;
            pval[il - 10] = '\0';
            c_trim(pval);
        }

        if (prop == P_CUSTOM_VAR) {
            /* Scope custom properties strictly to :root so unmatched dark-mode
               class selectors cannot overwrite global light-mode variables. */
            if (is_root_only && ctx->var_count < CSS_MAX_VARS) {
                char resv[96];
                css_resolve_vars(ctx, pval, resv, (int)sizeof(resv), 0);
                css_set_var(ctx, pname, resv);
            }
            continue;
        }

        if (is_root_only) continue;
        if (ctx->decl_count >= CSS_MAX_DECLS) break;
        vlen = (int)strlen(pval);
        off = css_intern_str(ctx, pval, (unsigned int)vlen);
        if (off == 0xFFFFU) continue;
        d = &ctx->decls[ctx->decl_count++];
        d->val_off = off;
        d->val_len = (unsigned int)vlen;
        d->prop = prop;
        d->important = (unsigned char)important;
        (*out_count)++;
    }
    return first_decl;
}

static unsigned int css_skip_block(const char H5_FAR *s, unsigned int len, unsigned int pos)
{
    int depth;
    depth = 0;
    while (pos < len) {
        if (s[pos] == '/' && pos + 1U < len && s[pos + 1U] == '*') {
            pos += 2U;
            while (pos + 1U < len && !(s[pos] == '*' && s[pos + 1U] == '/')) pos++;
            pos += 2U;
            continue;
        }
        if (s[pos] == '{') depth++;
        else if (s[pos] == '}') {
            depth--;
            if (depth <= 0) return pos + 1U;
        }
        pos++;
    }
    return len;
}

static void css_parse_range(CSS_CTX H5_FAR *ctx, const char H5_FAR *css,
                            unsigned int len, int depth)
{
    unsigned int p;
    unsigned int sel_start;
    unsigned int blk_start;
    unsigned int blk_end;
    unsigned int first_decl;
    unsigned int dcnt;
    char sel_buf[192];
    int slen;
    char part_buf[128];
    int plen;
    int sp;
    int is_root_only;
    CSS_RULE r;
    int bdepth;

    if (depth > 3) return;
    p = 0U;
    while (p < len) {
        while (p < len && c_sp(css[p])) p++;
        if (p >= len) break;

        if (css[p] == '/' && p + 1U < len && css[p + 1U] == '*') {
            p += 2U;
            while (p + 1U < len && !(css[p] == '*' && css[p + 1U] == '/')) p++;
            p += 2U;
            continue;
        }

        if (css[p] == '@') {
            sel_start = p;
            while (p < len && css[p] != '{' && css[p] != ';') p++;
            if (p >= len) break;
            if (css[p] == ';') { p++; continue; }
            slen = 0;
            while (sel_start < p && slen < (int)sizeof(sel_buf) - 1) {
                sel_buf[slen++] = css[sel_start++];
            }
            sel_buf[slen] = '\0';
            blk_start = p + 1U;
            blk_end = css_skip_block(css, len, p);
            if (c_ci_starts(sel_buf, "@media") &&
                !c_ci_contains(sel_buf, "print") &&
                !c_ci_contains(sel_buf, "dark") &&
                !c_ci_contains(sel_buf, "max-width: 4") &&
                !c_ci_contains(sel_buf, "max-width:4") &&
                !c_ci_contains(sel_buf, "max-width: 3") &&
                !c_ci_contains(sel_buf, "max-width:3")) {
                if (blk_end > blk_start + 1U) {
                    css_parse_range(ctx, css + blk_start, blk_end - blk_start - 1U, depth + 1);
                }
            }
            p = blk_end;
            continue;
        }

        /* Regular rule: selector { declarations } */
        slen = 0;
        while (p < len && css[p] != '{') {
            if (css[p] == '/' && p + 1U < len && css[p + 1U] == '*') {
                p += 2U;
                while (p + 1U < len && !(css[p] == '*' && css[p + 1U] == '/')) p++;
                p += 2U;
                continue;
            }
            if (slen < (int)sizeof(sel_buf) - 1) sel_buf[slen++] = css[p];
            p++;
        }
        sel_buf[slen] = '\0';
        c_trim(sel_buf);
        if (p >= len || css[p] != '{') break;

        blk_start = p + 1U;
        bdepth = 1;
        p++;
        while (p < len && bdepth > 0) {
            if (css[p] == '{') bdepth++;
            else if (css[p] == '}') bdepth--;
            p++;
        }
        blk_end = (p > blk_start) ? (p - 1U) : blk_start;

        is_root_only = c_ci_eq(sel_buf, ":root");
        first_decl = css_parse_decl_block(ctx, css + blk_start, blk_end - blk_start,
                                          is_root_only, &dcnt);
        if (dcnt == 0U || is_root_only) continue;

        /* Split comma-separated selector list */
        sp = 0;
        while (sel_buf[sp]) {
            plen = 0;
            while (sel_buf[sp] && sel_buf[sp] != ',') {
                if (plen < (int)sizeof(part_buf) - 1) part_buf[plen++] = sel_buf[sp];
                sp++;
            }
            part_buf[plen] = '\0';
            c_trim(part_buf);
            if (sel_buf[sp] == ',') sp++;
            if (!part_buf[0]) continue;
            if (ctx->rule_count >= CSS_MAX_RULES) break;
            if (css_parse_selector_item(ctx, part_buf, &r)) {
                r.first_decl = first_decl;
                r.decl_count = dcnt;
                r.order = ctx->rule_order++;
                ctx->rules[ctx->rule_count++] = r;
            }
        }
    }
}

int css_parse_stylesheet(CSS_CTX H5_FAR *ctx, const char H5_FAR *css, unsigned int len)
{
    if (!css || len == 0U) return 0;
    if (css_lock(ctx) != 0) return -1;
    css_parse_range(ctx, css, len, 0);
    return 0;
}

/* ---------- Selector matching ---------- */

static int css_match_part(const CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                          unsigned int node_idx, const CSS_SEL_PART H5_FAR *pt)
{
    const H5_NODE H5_FAR *n;
    if (node_idx == H5_NONE || node_idx >= doc->node_count) return 0;
    n = &doc->nodes[node_idx];
    if (n->node_type != H5_NODE_ELEM) return 0;
    if (pt->tag != 0xFF && n->tag != pt->tag) return 0;
    if (pt->id_off != 0xFFFFU) {
        if (!h5_node_has_id(doc, node_idx, ctx->vals + pt->id_off)) return 0;
    }
    if (pt->cls_off != 0xFFFFU) {
        if (!h5_node_has_class(doc, node_idx, ctx->vals + pt->cls_off)) return 0;
    }
    if (pt->cls2_off != 0xFFFFU) {
        if (!h5_node_has_class(doc, node_idx, ctx->vals + pt->cls2_off)) return 0;
    }
    return 1;
}

static int css_match_rule(const CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                          unsigned int node_idx, const CSS_RULE H5_FAR *r)
{
    int pi;
    unsigned int cur;
    unsigned char comb;

    pi = (int)r->part_count - 1;
    if (pi < 0) return 0;
    if (!css_match_part(ctx, doc, node_idx, &r->parts[pi])) return 0;

    cur = node_idx;
    while (pi > 0) {
        comb = r->parts[pi].comb;
        pi--;
        cur = doc->nodes[cur].parent;
        if (comb == 2) {
            /* Child combinator '>' */
            if (cur == H5_NONE || !css_match_part(ctx, doc, cur, &r->parts[pi])) return 0;
        } else {
            /* Descendant combinator ' ' */
            int found;
            found = 0;
            while (cur != H5_NONE && cur != 0U) {
                if (css_match_part(ctx, doc, cur, &r->parts[pi])) {
                    found = 1;
                    break;
                }
                cur = doc->nodes[cur].parent;
            }
            if (!found) return 0;
        }
    }
    return 1;
}

/* ---------- Apply declarations to CSS_STYLE ---------- */

static void css_parse_border_shorthand(const char H5_FAR *val,
                                       unsigned char *out_w, CSS_RGB *out_col)
{
    int w;
    int adv;
    const char H5_FAR *p;
    CSS_RGB col;

    if (c_ci_eq(val, "none") || c_ci_eq(val, "0")) {
        *out_w = 0;
        *out_col = no_rgb();
        return;
    }
    w = 1;
    p = val;
    while (*p) {
        while (*p && c_sp(*p)) p++;
        if (!*p) break;
        if (c_ci_starts(p, "none") || c_ci_starts(p, "hidden")) {
            *out_w = 0;
            return;
        }
        if (c_is_digit(*p)) {
            if (css_parse_px(p, 14, &w, NULL, &adv)) {
                if (w < 0) w = 0;
                if (w > 12) w = 12;
                p += adv;
                continue;
            }
        }
        while (*p && !c_sp(*p)) p++;
    }
    *out_w = (unsigned char)w;
    if (css_parse_color_in_val(val, &col)) {
        *out_col = col;
    }
}

static void css_apply_decl(CSS_CTX H5_FAR *ctx, CSS_STYLE H5_FAR *st,
                           unsigned char prop, const char H5_FAR *raw_val,
                           unsigned char parent_font_px)
{
    char val[160];
    int b[4];
    int auto_lr;
    int px;
    int is_pct;
    int adv;
    CSS_RGB col;

    css_resolve_vars(ctx, raw_val, val, (int)sizeof(val), 0);
    c_trim(val);
    if (!val[0]) return;

    switch (prop) {
    case P_COLOR:
        if (css_parse_color_in_val(val, &col)) {
            if (col.set) {
                st->fg = col;
                css_record_pal_col(ctx, col);
            }
        }
        break;
    case P_BG:
    case P_BG_COLOR:
        if (c_ci_starts(val, "transparent") || c_ci_eq(val, "none")) {
            st->bg = no_rgb();
        } else if (css_parse_color_in_val(val, &col)) {
            st->bg = col;
            if (col.set) css_record_pal_col(ctx, col);
        }
        break;
    case P_FONT_SIZE:
        if (c_ci_eq(val, "small") || c_ci_eq(val, "x-small") || c_ci_eq(val, "smaller")) {
            st->font_px = 11;
        } else if (c_ci_eq(val, "medium")) {
            st->font_px = 14;
        } else if (c_ci_eq(val, "large")) {
            st->font_px = 17;
        } else if (c_ci_eq(val, "x-large")) {
            st->font_px = 20;
        } else if (c_ci_eq(val, "xx-large")) {
            st->font_px = 24;
        } else if (c_ci_eq(val, "larger")) {
            st->font_px = (unsigned char)((parent_font_px < 26) ? (parent_font_px + 2) : 28);
        } else if (css_parse_px(val, (int)parent_font_px, &px, &is_pct, &adv)) {
            if (is_pct) px = ((int)parent_font_px * px) / 100;
            if (px < 9) px = 9;
            if (px > 32) px = 32;
            st->font_px = (unsigned char)px;
        }
        break;
    case P_FONT_WEIGHT:
        if (c_ci_eq(val, "bold") || c_ci_eq(val, "bolder")) {
            st->flags |= CSS_SF_BOLD;
        } else if (c_ci_eq(val, "normal") || c_ci_eq(val, "lighter")) {
            st->flags &= (unsigned char)(~CSS_SF_BOLD);
        } else {
            px = c_parse_int(val, &adv);
            if (px >= 600) st->flags |= CSS_SF_BOLD;
            else if (px > 0) st->flags &= (unsigned char)(~CSS_SF_BOLD);
        }
        break;
    case P_FONT_STYLE:
        if (c_ci_contains(val, "italic") || c_ci_contains(val, "oblique")) {
            st->flags |= CSS_SF_ITALIC;
        } else {
            st->flags &= (unsigned char)(~CSS_SF_ITALIC);
        }
        break;
    case P_FONT_FAMILY:
        if (c_ci_contains(val, "mono") || c_ci_contains(val, "courier") ||
            c_ci_contains(val, "consolas")) {
            st->flags |= CSS_SF_MONO;
        } else {
            st->flags &= (unsigned char)(~CSS_SF_MONO);
        }
        break;
    case P_TEXT_DEC:
        if (c_ci_contains(val, "underline")) {
            st->flags |= CSS_SF_UNDERLINE;
            st->flags &= (unsigned char)(~CSS_SF_NO_UL);
        } else if (c_ci_contains(val, "none")) {
            st->flags &= (unsigned char)(~CSS_SF_UNDERLINE);
            st->flags |= CSS_SF_NO_UL;
        }
        break;
    case P_TEXT_ALIGN:
        if (c_ci_eq(val, "center")) st->text_align = CSS_ALIGN_CENTER;
        else if (c_ci_eq(val, "right") || c_ci_eq(val, "end")) st->text_align = CSS_ALIGN_RIGHT;
        else st->text_align = CSS_ALIGN_LEFT;
        break;
    case P_DISPLAY:
        if (c_ci_eq(val, "none")) st->display = CSS_DISP_NONE;
        else if (c_ci_eq(val, "inline")) st->display = CSS_DISP_INLINE;
        else if (c_ci_eq(val, "inline-block")) st->display = CSS_DISP_INLINE_BLOCK;
        else if (c_ci_eq(val, "flex") || c_ci_eq(val, "inline-flex")) st->display = CSS_DISP_FLEX;
        else if (c_ci_eq(val, "grid") || c_ci_eq(val, "inline-grid")) st->display = CSS_DISP_GRID;
        else if (c_ci_eq(val, "table")) st->display = CSS_DISP_TABLE;
        else if (c_ci_eq(val, "table-row")) st->display = CSS_DISP_TABLE_ROW;
        else if (c_ci_eq(val, "table-cell")) st->display = CSS_DISP_TABLE_CELL;
        else if (c_ci_eq(val, "list-item")) st->display = CSS_DISP_LIST_ITEM;
        else st->display = CSS_DISP_BLOCK;
        break;
    case P_FLEX_DIR:
        if (c_ci_starts(val, "col")) st->flex_dir = 1;
        else st->flex_dir = 0;
        break;
    case P_JUSTIFY:
        if (c_ci_eq(val, "center")) st->justify = CSS_JUST_CENTER;
        else if (c_ci_eq(val, "space-between")) st->justify = CSS_JUST_BETWEEN;
        else if (c_ci_eq(val, "space-around") || c_ci_eq(val, "space-evenly")) st->justify = CSS_JUST_AROUND;
        else if (c_ci_eq(val, "flex-end") || c_ci_eq(val, "end") || c_ci_eq(val, "right")) st->justify = CSS_JUST_END;
        else st->justify = CSS_JUST_START;
        break;
    case P_FLEX:
    case P_FLEX_GROW:
        px = c_parse_int(val, &adv);
        if (px >= 0 && px <= 16) st->flex_grow = (unsigned char)px;
        break;
    case P_GAP:
        if (css_parse_px(val, 14, &px, NULL, &adv)) {
            if (px < 0) px = 0;
            if (px > 48) px = 48;
            st->gap = (unsigned char)px;
        }
        break;
    case P_MARGIN:
        if (css_parse_box_4(val, b, &auto_lr)) {
            int k;
            for (k = 0; k < 4; k++) { if (b[k] < -20) b[k] = -20; if (b[k] > 80) b[k] = 80; st->m[k] = b[k]; }
            if (auto_lr) st->flags |= CSS_SF_M_AUTO_LR;
        }
        break;
    case P_MARGIN_T: if (css_parse_px(val, 14, &px, NULL, &adv)) st->m[0] = (px > 80) ? 80 : px; break;
    case P_MARGIN_R:
        if (c_ci_eq(val, "auto")) st->flags |= CSS_SF_M_AUTO_LR;
        else if (css_parse_px(val, 14, &px, NULL, &adv)) st->m[1] = (px > 80) ? 80 : px;
        break;
    case P_MARGIN_B: if (css_parse_px(val, 14, &px, NULL, &adv)) st->m[2] = (px > 80) ? 80 : px; break;
    case P_MARGIN_L:
        if (c_ci_eq(val, "auto")) st->flags |= CSS_SF_M_AUTO_LR;
        else if (css_parse_px(val, 14, &px, NULL, &adv)) st->m[3] = (px > 80) ? 80 : px;
        break;
    case P_PADDING:
        if (css_parse_box_4(val, b, NULL)) {
            int k;
            for (k = 0; k < 4; k++) { if (b[k] < 0) b[k] = 0; if (b[k] > 60) b[k] = 60; st->p[k] = b[k]; }
        }
        break;
    case P_PADDING_T: if (css_parse_px(val, 14, &px, NULL, &adv) && px >= 0) st->p[0] = (px > 60) ? 60 : px; break;
    case P_PADDING_R: if (css_parse_px(val, 14, &px, NULL, &adv) && px >= 0) st->p[1] = (px > 60) ? 60 : px; break;
    case P_PADDING_B: if (css_parse_px(val, 14, &px, NULL, &adv) && px >= 0) st->p[2] = (px > 60) ? 60 : px; break;
    case P_PADDING_L: if (css_parse_px(val, 14, &px, NULL, &adv) && px >= 0) st->p[3] = (px > 60) ? 60 : px; break;
    case P_BORDER: {
        unsigned char bw;
        CSS_RGB bc;
        bw = st->bd_w[0]; bc = st->bd_col;
        css_parse_border_shorthand(val, &bw, &bc);
        st->bd_w[0] = st->bd_w[1] = st->bd_w[2] = st->bd_w[3] = bw;
        st->bd_col = bc;
        if (bc.set) {
            st->bd_left_col = bc;
            css_record_pal_col(ctx, bc);
        }
        break;
    }
    case P_BORDER_T: {
        unsigned char bw; CSS_RGB bc;
        bw = 1; bc = st->bd_col;
        css_parse_border_shorthand(val, &bw, &bc);
        st->bd_w[0] = bw;
        if (bc.set) { st->bd_col = bc; css_record_pal_col(ctx, bc); }
        break;
    }
    case P_BORDER_R: {
        unsigned char bw; CSS_RGB bc;
        bw = 1; bc = st->bd_col;
        css_parse_border_shorthand(val, &bw, &bc);
        st->bd_w[1] = bw;
        if (bc.set) { st->bd_col = bc; css_record_pal_col(ctx, bc); }
        break;
    }
    case P_BORDER_B: {
        unsigned char bw; CSS_RGB bc;
        bw = 1; bc = st->bd_col;
        css_parse_border_shorthand(val, &bw, &bc);
        st->bd_w[2] = bw;
        if (bc.set) { st->bd_col = bc; css_record_pal_col(ctx, bc); }
        break;
    }
    case P_BORDER_L: {
        unsigned char bw; CSS_RGB bc;
        bw = 1; bc = st->bd_left_col.set ? st->bd_left_col : st->bd_col;
        css_parse_border_shorthand(val, &bw, &bc);
        st->bd_w[3] = bw;
        if (bc.set) { st->bd_left_col = bc; css_record_pal_col(ctx, bc); }
        break;
    }
    case P_BORDER_W:
        if (css_parse_box_4(val, b, NULL)) {
            int k;
            for (k = 0; k < 4; k++) { if (b[k] < 0) b[k] = 0; if (b[k] > 12) b[k] = 12; st->bd_w[k] = (unsigned char)b[k]; }
        }
        break;
    case P_BORDER_COL:
        if (css_parse_color_in_val(val, &col) && col.set) {
            st->bd_col = col;
            st->bd_left_col = col;
            css_record_pal_col(ctx, col);
        }
        break;
    case P_BORDER_STYLE:
        if (c_ci_eq(val, "none") || c_ci_eq(val, "hidden")) {
            st->bd_w[0] = st->bd_w[1] = st->bd_w[2] = st->bd_w[3] = 0;
        }
        break;
    case P_BORDER_RAD:
        if (css_parse_px(val, 14, &px, NULL, &adv)) {
            if (px < 0) px = 0; if (px > 24) px = 24;
            st->bd_radius = (unsigned char)px;
        }
        break;
    case P_WIDTH:
        if (c_ci_eq(val, "auto")) { st->width_px = -1; st->width_pct = 0; }
        else if (css_parse_px(val, 100, &px, &is_pct, &adv)) {
            if (is_pct) { st->width_pct = (px > 100) ? 100 : px; st->width_px = -1; }
            else { st->width_px = px; st->width_pct = 0; }
        }
        break;
    case P_MAX_WIDTH:
        if (css_parse_px(val, 100, &px, &is_pct, &adv) && !is_pct && px > 0) {
            st->max_w_px = px;
        }
        break;
    case P_HEIGHT:
        if (c_ci_eq(val, "auto")) st->height_px = -1;
        else if (css_parse_px(val, 100, &px, &is_pct, &adv) && !is_pct && px >= 0) {
            st->height_px = px;
        }
        break;
    case P_LINE_HEIGHT:
        if (c_ci_contains(val, "px")) {
            if (css_parse_px(val, 14, &px, NULL, &adv) && px > 0 && st->font_px > 0) {
                int pct;
                pct = (px * 100) / (int)st->font_px;
                if (pct < 100) pct = 100; if (pct > 220) pct = 220;
                st->line_h_pct = (unsigned char)pct;
            }
        } else if (c_is_digit(val[0])) {
            int pct;
            int w; int f;
            w = c_parse_int(val, &adv);
            f = 0;
            if (val[0] == '1' && val[1] == '.' && c_is_digit(val[2])) {
                w = 1; f = (int)(val[2] - '0');
                pct = 100 + f * 10;
            } else if (val[0] == '2' && val[1] == '.' && c_is_digit(val[2])) {
                w = 2; f = (int)(val[2] - '0');
                pct = 200 + f * 10;
            } else if (w >= 1 && w <= 3) {
                pct = w * 100;
            } else {
                pct = w;
            }
            if (pct < 100) pct = 100; if (pct > 220) pct = 220;
            st->line_h_pct = (unsigned char)pct;
        }
        break;
    case P_LIST_STYLE:
        if (c_ci_contains(val, "none")) st->flags |= CSS_SF_LIST_NONE;
        else st->flags &= (unsigned char)(~CSS_SF_LIST_NONE);
        break;
    case P_VISIBILITY:
        if (c_ci_eq(val, "hidden")) st->flags |= CSS_SF_HIDDEN;
        else st->flags &= (unsigned char)(~CSS_SF_HIDDEN);
        break;
    case P_WHITE_SPACE:
        if (c_ci_eq(val, "nowrap") || c_ci_eq(val, "pre")) {
            st->extra_flags |= CSS_EF_NOWRAP;
        } else {
            st->extra_flags &= (unsigned char)(~CSS_EF_NOWRAP);
        }
        break;
    case P_FLOAT:
        if (c_ci_eq(val, "right")) {
            st->extra_flags |= CSS_EF_FLOAT_RIGHT;
            st->extra_flags &= (unsigned char)(~CSS_EF_FLOAT_LEFT);
        } else if (c_ci_eq(val, "left")) {
            st->extra_flags |= CSS_EF_FLOAT_LEFT;
            st->extra_flags &= (unsigned char)(~CSS_EF_FLOAT_RIGHT);
        } else {
            st->extra_flags &= (unsigned char)(~(CSS_EF_FLOAT_RIGHT | CSS_EF_FLOAT_LEFT));
        }
        break;
    case P_POSITION:
        if (c_ci_eq(val, "absolute") || c_ci_eq(val, "fixed")) {
            st->extra_flags |= CSS_EF_POS_ABS;
        } else {
            st->extra_flags &= (unsigned char)(~CSS_EF_POS_ABS);
        }
        break;
    case P_RIGHT:
        if (css_parse_px(val, 14, &px, NULL, &adv) && px == 0) {
            st->extra_flags |= CSS_EF_RIGHT_ZERO;
        }
        break;
    case P_TOP:
        /* Accepted cleanly; top-right bars flow at top of container */
        break;
    }
}

/* ---------- User-Agent HTML5 Default Stylesheet ---------- */

static void css_apply_ua_defaults(CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                                  unsigned int node_idx, CSS_STYLE H5_FAR *st,
                                  const CSS_STYLE H5_FAR *parent)
{
    unsigned char tag;
    char tbuf[24];

    tag = doc->nodes[node_idx].tag;
    css_fzero(st, (unsigned int)sizeof(*st));
    st->width_px = -1;
    st->max_w_px = -1;
    st->height_px = -1;

    /* Inherited properties */
    if (parent) {
        st->fg = parent->fg;
        st->font_px = parent->font_px;
        st->text_align = parent->text_align;
        st->line_h_pct = parent->line_h_pct;
        st->flags = (unsigned char)(parent->flags &
            (CSS_SF_BOLD | CSS_SF_ITALIC | CSS_SF_UNDERLINE | CSS_SF_NO_UL |
             CSS_SF_MONO | CSS_SF_LIST_NONE | CSS_SF_HIDDEN));
        st->extra_flags = (unsigned char)(parent->extra_flags & CSS_EF_NOWRAP);
    } else {
        st->fg = make_rgb(17, 24, 39);
        st->font_px = 14;
        st->text_align = CSS_ALIGN_LEFT;
        st->line_h_pct = 132;
        st->flags = 0;
        st->extra_flags = 0;
    }
    st->bg = no_rgb();
    st->bd_col = no_rgb();
    st->bd_left_col = no_rgb();
    st->display = CSS_DISP_BLOCK;

    switch (tag) {
    case H5_TAG_HEAD:
    case H5_TAG_TITLE:
    case H5_TAG_META:
    case H5_TAG_LINK:
    case H5_TAG_STYLE:
    case H5_TAG_SCRIPT:
    case H5_TAG_TEMPLATE:
    case H5_TAG_SVG:
    case H5_TAG_NOSCRIPT:
    case H5_TAG_OPTION:
        st->display = CSS_DISP_NONE;
        break;
    case H5_TAG_HTML:
    case H5_TAG_BODY:
        st->display = CSS_DISP_BLOCK;
        break;
    case H5_TAG_SPAN:
    case H5_TAG_LABEL:
    case H5_TAG_SUB:
    case H5_TAG_SUP:
    case H5_TAG_UNKNOWN:
        st->display = CSS_DISP_INLINE;
        break;
    case H5_TAG_A:
        st->display = CSS_DISP_INLINE;
        st->fg = make_rgb(0, 0, 238);
        st->flags |= CSS_SF_UNDERLINE;
        break;
    case H5_TAG_B:
    case H5_TAG_STRONG:
    case H5_TAG_SUMMARY:
        st->display = (tag == H5_TAG_SUMMARY) ? CSS_DISP_BLOCK : CSS_DISP_INLINE;
        st->flags |= CSS_SF_BOLD;
        break;
    case H5_TAG_I:
    case H5_TAG_EM:
        st->display = CSS_DISP_INLINE;
        st->flags |= CSS_SF_ITALIC;
        break;
    case H5_TAG_U:
        st->display = CSS_DISP_INLINE;
        st->flags |= CSS_SF_UNDERLINE;
        break;
    case H5_TAG_SMALL:
        st->display = CSS_DISP_INLINE;
        st->font_px = 11;
        break;
    case H5_TAG_MARK:
        st->display = CSS_DISP_INLINE;
        st->bg = make_rgb(255, 245, 157); /* #fff59d */
        st->fg = make_rgb(0, 0, 0);
        st->p[1] = 2; st->p[3] = 2;
        css_record_pal_col(ctx, st->bg);
        break;
    case H5_TAG_CODE:
    case H5_TAG_KBD:
    case H5_TAG_SAMP:
    case H5_TAG_TT:
        st->display = CSS_DISP_INLINE;
        st->flags |= CSS_SF_MONO;
        st->bg = make_rgb(229, 231, 235);
        st->fg = make_rgb(17, 24, 39);
        st->font_px = 13;
        css_record_pal_col(ctx, st->bg);
        break;
    case H5_TAG_PRE:
        st->display = CSS_DISP_BLOCK;
        st->flags |= CSS_SF_MONO;
        st->bg = make_rgb(229, 231, 235);
        st->fg = make_rgb(17, 24, 39);
        st->bd_col = make_rgb(156, 163, 175);
        st->bd_left_col = st->bd_col;
        st->bd_w[0] = st->bd_w[1] = st->bd_w[2] = st->bd_w[3] = 1;
        st->p[0] = 6; st->p[1] = 8; st->p[2] = 6; st->p[3] = 8;
        st->m[0] = 6; st->m[2] = 6;
        st->font_px = 13;
        css_record_pal_col(ctx, st->bg);
        break;
    case H5_TAG_H1:
        st->font_px = 23; st->flags |= CSS_SF_BOLD;
        st->fg = make_rgb(0, 0, 128);
        st->m[0] = 10; st->m[2] = 6;
        break;
    case H5_TAG_H2:
        st->font_px = 18; st->flags |= CSS_SF_BOLD;
        st->fg = make_rgb(0, 0, 128);
        st->m[0] = 9; st->m[2] = 5;
        break;
    case H5_TAG_H3:
        st->font_px = 15; st->flags |= CSS_SF_BOLD;
        st->m[0] = 7; st->m[2] = 4;
        break;
    case H5_TAG_H4:
    case H5_TAG_H5:
    case H5_TAG_H6:
        st->font_px = (unsigned char)((tag == H5_TAG_H4) ? 14 : (tag == H5_TAG_H5 ? 13 : 12));
        st->flags |= CSS_SF_BOLD;
        st->m[0] = 6; st->m[2] = 3;
        break;
    case H5_TAG_P:
        st->m[0] = 4; st->m[2] = 6;
        break;
    case H5_TAG_BLOCKQUOTE:
        st->m[0] = 6; st->m[2] = 6; st->m[3] = 8;
        st->p[0] = 6; st->p[1] = 10; st->p[2] = 6; st->p[3] = 12;
        st->bd_w[3] = 3;
        st->bd_left_col = make_rgb(29, 78, 216); /* blue accent bar */
        st->bg = make_rgb(241, 245, 249);
        css_record_pal_col(ctx, st->bd_left_col);
        css_record_pal_col(ctx, st->bg);
        break;
    case H5_TAG_UL:
    case H5_TAG_OL:
        st->m[0] = 4; st->m[2] = 4;
        st->p[3] = 20;
        break;
    case H5_TAG_LI:
        st->display = CSS_DISP_LIST_ITEM;
        st->m[2] = 2;
        break;
    case H5_TAG_TABLE:
        st->display = CSS_DISP_TABLE;
        st->m[0] = 4; st->m[2] = 4;
        st->bd_w[0] = st->bd_w[1] = st->bd_w[2] = st->bd_w[3] = 0;
        break;
    case H5_TAG_TR:
        st->display = CSS_DISP_TABLE_ROW;
        break;
    case H5_TAG_TH:
        st->display = CSS_DISP_TABLE_CELL;
        st->flags |= CSS_SF_BOLD;
        st->bd_w[0] = st->bd_w[1] = st->bd_w[2] = st->bd_w[3] = 0;
        st->p[0] = 4; st->p[1] = 6; st->p[2] = 4; st->p[3] = 6;
        break;
    case H5_TAG_TD:
        st->display = CSS_DISP_TABLE_CELL;
        st->bd_w[0] = st->bd_w[1] = st->bd_w[2] = st->bd_w[3] = 0;
        st->p[0] = 2; st->p[1] = 4; st->p[2] = 2; st->p[3] = 4;
        break;
    case H5_TAG_CENTER:
        st->text_align = CSS_ALIGN_CENTER;
        break;
    case H5_TAG_HR:
        st->m[0] = 6; st->m[2] = 6;
        st->height_px = 2;
        st->bd_w[0] = 1;
        st->bd_col = make_rgb(128, 128, 128);
        break;
    case H5_TAG_BUTTON:
        st->display = CSS_DISP_INLINE_BLOCK;
        st->p[0] = 3; st->p[1] = 10; st->p[2] = 3; st->p[3] = 10;
        st->m[1] = 4;
        break;
    case H5_TAG_INPUT:
    case H5_TAG_TEXTAREA:
    case H5_TAG_SELECT:
        if (tag == H5_TAG_INPUT &&
            h5_get_attr(doc, node_idx, H5_ATTR_TYPE, tbuf, (int)sizeof(tbuf)) &&
            c_ci_eq(tbuf, "hidden")) {
            st->display = CSS_DISP_NONE;
        } else {
            st->display = CSS_DISP_INLINE_BLOCK;
            st->p[0] = 3; st->p[1] = 6; st->p[2] = 3; st->p[3] = 6;
            st->m[1] = 4;
        }
        break;
    case H5_TAG_IMG:
        st->display = CSS_DISP_INLINE_BLOCK;
        break;
    default:
        break;
    }

    if (h5_has_attr(doc, node_idx, H5_ATTR_HIDDEN)) {
        st->display = CSS_DISP_NONE;
    }
}

/* ---------- Cascade computation ---------- */

#define MAX_MATCHED_RULES 64

typedef struct {
    unsigned int spec;
    unsigned int order;
    unsigned int rule_idx;
} RULE_HIT;

static void css_apply_inline_style(CSS_CTX H5_FAR *ctx, CSS_STYLE H5_FAR *st,
                                   const char H5_FAR *inline_css, unsigned char pfont)
{
    unsigned int p;
    unsigned int blen;
    char pname[32];
    int plen;
    char pval[160];
    int vlen;
    unsigned char prop;
    int il;

    blen = css_fstrlen(inline_css);
    p = 0U;
    while (p < blen) {
        while (p < blen && (c_sp(inline_css[p]) || inline_css[p] == ';')) p++;
        if (p >= blen) break;
        plen = 0;
        while (p < blen && inline_css[p] != ':' && inline_css[p] != ';') {
            if (plen < (int)sizeof(pname) - 1) pname[plen++] = inline_css[p];
            p++;
        }
        pname[plen] = '\0';
        c_trim(pname);
        if (p >= blen || inline_css[p] != ':') {
            while (p < blen && inline_css[p] != ';') p++;
            continue;
        }
        p++;
        vlen = 0;
        while (p < blen && inline_css[p] != ';') {
            if (vlen < (int)sizeof(pval) - 1) pval[vlen++] = inline_css[p];
            p++;
        }
        pval[vlen] = '\0';
        c_trim(pval);
        if (p < blen && inline_css[p] == ';') p++;
        if (!pname[0] || !pval[0]) continue;
        prop = css_lookup_prop(pname);
        if (prop == P_NONE) continue;
        il = 0;
        while (pval[il]) il++;
        if (il >= 10 && c_ci_eq(pval + il - 10, "!important")) {
            pval[il - 10] = '\0';
            c_trim(pval);
        }
        if (prop == P_CUSTOM_VAR) {
            char resv[96];
            css_resolve_vars(ctx, pval, resv, (int)sizeof(resv), 0);
            css_set_var(ctx, pname, resv);
        } else {
            css_apply_decl(ctx, st, prop, pval, pfont);
        }
    }
}

static void css_compute_node(CSS_CTX H5_FAR *ctx, H5_DOC H5_FAR *doc,
                             unsigned int node_idx, unsigned int parent_idx)
{
    H5_NODE H5_FAR *n;
    CSS_STYLE H5_FAR *st;
    CSS_STYLE H5_FAR *pst;
    RULE_HIT hits[MAX_MATCHED_RULES];
    int nhits;
    unsigned int ri;
    int i;
    int j;
    unsigned char pfont;
    char inline_buf[256];
    RULE_HIT tmp;
    int pass;
    unsigned int di;

    n = &doc->nodes[node_idx];
    st = &ctx->styles[node_idx];
    pst = (parent_idx != H5_NONE) ? &ctx->styles[parent_idx] : NULL;
    pfont = pst ? pst->font_px : 14;

    if (n->node_type == H5_NODE_TEXT) {
        if (pst) *st = *pst;
        else css_apply_ua_defaults(ctx, doc, node_idx, st, NULL);
        return;
    }

    css_apply_ua_defaults(ctx, doc, node_idx, st, pst);

    /* Apply HTML presentational attributes before author CSS cascade */
    if (n->node_type == H5_NODE_ELEM) {
        char abuf[48];
        int av;
        int is_pct;
        CSS_RGB acol;

        if (h5_get_attr(doc, node_idx, H5_ATTR_BGCOLOR, abuf, (int)sizeof(abuf))) {
            c_trim(abuf);
            if (css_parse_color_in_val(abuf, &acol) && acol.set) {
                st->bg = acol;
                css_record_pal_col(ctx, acol);
            }
        }
        if (h5_get_attr(doc, node_idx, H5_ATTR_ALIGN, abuf, (int)sizeof(abuf))) {
            c_trim(abuf);
            if (c_ci_eq(abuf, "center")) {
                st->text_align = CSS_ALIGN_CENTER;
                if (n->tag == H5_TAG_TABLE) st->flags |= CSS_SF_M_AUTO_LR;
            } else if (c_ci_eq(abuf, "right")) {
                st->text_align = CSS_ALIGN_RIGHT;
            } else if (c_ci_eq(abuf, "left")) {
                st->text_align = CSS_ALIGN_LEFT;
            }
        }
        if ((n->tag == H5_TAG_TABLE || n->tag == H5_TAG_TD || n->tag == H5_TAG_TH) &&
            h5_get_attr(doc, node_idx, H5_ATTR_WIDTH, abuf, (int)sizeof(abuf))) {
            c_trim(abuf);
            if (css_parse_px(abuf, 100, &av, &is_pct, NULL) && av > 0) {
                if (is_pct) st->width_pct = (av > 100) ? 100 : av;
                else st->width_px = av;
            }
        }
        if (n->tag == H5_TAG_TABLE &&
            h5_get_attr(doc, node_idx, H5_ATTR_BORDER, abuf, (int)sizeof(abuf))) {
            av = c_parse_int(abuf, NULL);
            if (av > 0) {
                if (av > 4) av = 4;
                st->bd_w[0] = st->bd_w[1] = st->bd_w[2] = st->bd_w[3] = (unsigned char)av;
                st->bd_col = make_rgb(148, 163, 184);
                st->bd_left_col = st->bd_col;
            }
        }
        if (n->tag == H5_TAG_TD || n->tag == H5_TAG_TH) {
            unsigned int anc;
            int depth_t;
            anc = parent_idx;
            for (depth_t = 0; depth_t < 3 && anc != H5_NONE; depth_t++) {
                if (doc->nodes[anc].tag == H5_TAG_TABLE) {
                    if (h5_get_attr(doc, anc, H5_ATTR_BORDER, abuf, (int)sizeof(abuf))) {
                        av = c_parse_int(abuf, NULL);
                        if (av > 0) {
                            st->bd_w[0] = st->bd_w[1] = st->bd_w[2] = st->bd_w[3] = 1;
                            st->bd_col = make_rgb(203, 213, 225);
                            st->bd_left_col = st->bd_col;
                        }
                    }
                    if (h5_get_attr(doc, anc, H5_ATTR_CELLPADDING, abuf, (int)sizeof(abuf))) {
                        av = c_parse_int(abuf, NULL);
                        if (av >= 0 && av <= 24) {
                            st->p[0] = st->p[1] = st->p[2] = st->p[3] = av;
                        }
                    }
                    break;
                }
                anc = doc->nodes[anc].parent;
            }
        }
    }

    /* Gather matching rules */
    nhits = 0;
    if (n->node_type == H5_NODE_ELEM) {
        for (ri = 0U; ri < ctx->rule_count; ri++) {
            if (css_match_rule(ctx, doc, node_idx, &ctx->rules[ri])) {
                if (nhits < MAX_MATCHED_RULES) {
                    hits[nhits].spec = ctx->rules[ri].spec;
                    hits[nhits].order = ctx->rules[ri].order;
                    hits[nhits].rule_idx = ri;
                    nhits++;
                }
            }
        }
        /* Insertion sort by (spec, order) ascending so later wins */
        for (i = 1; i < nhits; i++) {
            tmp = hits[i];
            j = i - 1;
            while (j >= 0 && (hits[j].spec > tmp.spec ||
                   (hits[j].spec == tmp.spec && hits[j].order > tmp.order))) {
                hits[j + 1] = hits[j];
                j--;
            }
            hits[j + 1] = tmp;
        }
        /* Pass 0: normal author declarations; inline style; Pass 1: !important */
        for (pass = 0; pass < 2; pass++) {
            for (i = 0; i < nhits; i++) {
                CSS_RULE H5_FAR *r;
                r = &ctx->rules[hits[i].rule_idx];
                for (di = 0U; di < r->decl_count; di++) {
                    CSS_DECL H5_FAR *d;
                    d = &ctx->decls[r->first_decl + di];
                    if ((int)d->important == pass) {
                        css_apply_decl(ctx, st, d->prop, ctx->vals + d->val_off, pfont);
                    }
                }
            }
            if (pass == 0 && (n->flags & H5_FLAG_HAS_STYLE)) {
                if (h5_get_attr(doc, node_idx, H5_ATTR_STYLE, inline_buf, (int)sizeof(inline_buf))) {
                    css_apply_inline_style(ctx, st, inline_buf, pfont);
                }
            }
        }

        if (n->tag == H5_TAG_BODY && st->bg.set) {
            ctx->body_bg = st->bg;
        }
        if (n->tag == H5_TAG_HTML && st->bg.set && !ctx->body_bg.set) {
            ctx->body_bg = st->bg;
        }
    }
}

static void css_compute_tree(CSS_CTX H5_FAR *ctx, H5_DOC H5_FAR *doc,
                             unsigned int node_idx, unsigned int parent_idx, int depth)
{
    unsigned int ch;
    if (depth > 28) return;
    css_compute_node(ctx, doc, node_idx, parent_idx);
    ch = doc->nodes[node_idx].first_child;
    while (ch != H5_NONE) {
        css_compute_tree(ctx, doc, ch, node_idx, depth + 1);
        ch = doc->nodes[ch].next_sib;
    }
}

int css_compute_styles(CSS_CTX H5_FAR *ctx, H5_DOC H5_FAR *doc)
{
    if (css_lock(ctx) != 0 || h5_lock(doc) != 0) return -1;
    if (doc->node_count == 0U) return 0;
    css_compute_tree(ctx, doc, 0U, H5_NONE, 0);
    return 0;
}

/* ---------- Layout Engine (Box + Flex-Row + Grid + Table + Inline) ---------- */

static unsigned char css_font_for(const CSS_STYLE H5_FAR *st, int is_link)
{
    if (st->flags & CSS_SF_MONO) return CSS_FONT_CODE;
    if (st->font_px >= 20) return CSS_FONT_H1;
    if (st->font_px >= 17) return CSS_FONT_H2;
    if (st->font_px >= 15 && (st->flags & CSS_SF_BOLD)) return CSS_FONT_H3;
    if (st->font_px <= 12) return CSS_FONT_SMALL;
    if (st->flags & CSS_SF_BOLD) return CSS_FONT_BOLD;
    if (st->flags & CSS_SF_ITALIC) return CSS_FONT_ITALIC;
    if ((is_link && !(st->flags & CSS_SF_NO_UL)) ||
        ((st->flags & CSS_SF_UNDERLINE) && !(st->flags & CSS_SF_NO_UL))) {
        return CSS_FONT_LINK;
    }
    return CSS_FONT_BODY;
}

static int css_measure(const CSS_CTX H5_FAR *ctx, unsigned char font_id,
                       const char H5_FAR *s, int len)
{
    if (len <= 0) return 0;
    if (ctx->measure_fn) return ctx->measure_fn(font_id, s, len);
    return len * 7;
}

static int css_line_h(const CSS_CTX H5_FAR *ctx, unsigned char font_id,
                      unsigned char line_h_pct)
{
    int base;
    if (ctx->line_h_fn) base = ctx->line_h_fn(font_id);
    else base = 18;
    if (line_h_pct > 132) {
        base = (base * (int)line_h_pct) / 132;
    }
    if (base < 14) base = 14;
    if (base > 40) base = 40;
    return base;
}

static unsigned int css_add_box(CSS_CTX H5_FAR *ctx, int x, long y, int w, int h,
                                const CSS_STYLE H5_FAR *st, unsigned char kind)
{
    CSS_BOX H5_FAR *bx;
    unsigned int idx;
    if (ctx->box_count >= CSS_MAX_BOXES) return H5_NONE;
    idx = ctx->box_count++;
    bx = &ctx->boxes[idx];
    bx->x = x;
    bx->y = y;
    bx->w = w;
    bx->h = h;
    bx->bg = st->bg;
    bx->bd_col = st->bd_col;
    bx->bd_left_col = st->bd_left_col.set ? st->bd_left_col : st->bd_col;
    bx->bd_w[0] = st->bd_w[0];
    bx->bd_w[1] = st->bd_w[1];
    bx->bd_w[2] = st->bd_w[2];
    bx->bd_w[3] = st->bd_w[3];
    bx->bd_radius = st->bd_radius;
    bx->kind = kind;
    bx->flags = 0;
    bx->pad = 0;
    if (st->bg.set || st->bd_w[0] || st->bd_w[1] || st->bd_w[2] || st->bd_w[3]) {
        ctx->styled_boxes++;
    }
    return idx;
}

static unsigned int css_add_span(CSS_CTX H5_FAR *ctx, const char H5_FAR *s, int len,
                                 int x, long y, int w, int h,
                                 CSS_RGB fg, CSS_RGB bg, unsigned char font_id,
                                 unsigned char kind, unsigned char flags,
                                 unsigned int href_idx)
{
    unsigned int off;
    unsigned int idx;
    int i;
    CSS_SPAN H5_FAR *sp;

    if (len <= 0) return H5_NONE;
    if (ctx->span_count >= CSS_MAX_SPANS) return H5_NONE;
    if (ctx->span_text_used + (unsigned int)len + 1U > CSS_SPAN_TEXT_CAP) return H5_NONE;

    off = ctx->span_text_used;
    for (i = 0; i < len; i++) {
        ctx->span_text[off + (unsigned int)i] = s[i];
    }
    ctx->span_text[off + (unsigned int)len] = '\0';
    ctx->span_text_used += (unsigned int)len + 1U;

    idx = ctx->span_count++;
    sp = &ctx->spans[idx];
    sp->text_off = off;
    sp->text_len = (unsigned int)len;
    sp->href_idx = href_idx;
    sp->x = x;
    sp->y = y;
    sp->w = w;
    sp->h = h;
    sp->fg = fg;
    sp->bg = bg;
    sp->font_id = font_id;
    sp->kind = kind;
    sp->flags = flags;
    sp->pad = 0;
    ctx->visible_chars += len;
    return idx;
}

/* Inline flow state */
typedef struct {
    int x0;
    int x1;
    int cur_x;
    long cur_y;
    int line_h;
    unsigned int line_first_span;
    unsigned int line_first_box;
    int line_has_content;
    int align;
    int last_space;
    int nowrap;
} FLOW_ST;

static void flow_finish_line(CSS_CTX H5_FAR *ctx, FLOW_ST *fl)
{
    int used_w;
    int dx;
    int max_x;
    unsigned int i;

    if (!fl->line_has_content) return;
    if (fl->align == CSS_ALIGN_CENTER || fl->align == CSS_ALIGN_RIGHT) {
        max_x = fl->x0;
        for (i = fl->line_first_span; i < ctx->span_count; i++) {
            int r;
            r = ctx->spans[i].x + ctx->spans[i].w;
            if (r > max_x) max_x = r;
        }
        for (i = fl->line_first_box; i < ctx->box_count; i++) {
            int r;
            r = ctx->boxes[i].x + ctx->boxes[i].w;
            if (r > max_x) max_x = r;
        }
        used_w = max_x - fl->x0;
        dx = (fl->x1 - fl->x0) - used_w;
        if (dx > 0) {
            if (fl->align == CSS_ALIGN_CENTER) dx /= 2;
            for (i = fl->line_first_span; i < ctx->span_count; i++) {
                ctx->spans[i].x += dx;
            }
            for (i = fl->line_first_box; i < ctx->box_count; i++) {
                ctx->boxes[i].x += dx;
            }
        }
    }
    /* Vertically align shorter plain text spans on same baseline */
    for (i = fl->line_first_span; i < ctx->span_count; i++) {
        if (ctx->spans[i].kind == CSS_SP_TEXT &&
            !(ctx->spans[i].flags & CSS_SPF_FIXED_Y) &&
            ctx->spans[i].h < fl->line_h) {
            ctx->spans[i].y += (long)((fl->line_h - ctx->spans[i].h) / 2);
        }
    }
    fl->cur_y += (long)fl->line_h;
    fl->cur_x = fl->x0;
    fl->line_h = 0;
    fl->line_first_span = ctx->span_count;
    fl->line_first_box = ctx->box_count;
    fl->line_has_content = 0;
}

static void flow_emit_word(CSS_CTX H5_FAR *ctx, FLOW_ST *fl,
                           const char H5_FAR *word, int wlen,
                           const CSS_STYLE H5_FAR *st,
                           unsigned int href_idx, int is_link)
{
    unsigned char fid;
    int w;
    int h;
    int sp_w;
    unsigned char sflags;
    CSS_RGB fg;
    CSS_RGB bg;

    if (wlen <= 0) return;
    fid = css_font_for(st, is_link);
    w = css_measure(ctx, fid, word, wlen);
    h = css_line_h(ctx, fid, st->line_h_pct);

    sp_w = 0;
    if (fl->line_has_content && fl->last_space) {
        if (word[0] == '.' || word[0] == ',' || word[0] == ';' ||
            word[0] == ':' || word[0] == '!' || word[0] == '?' || word[0] == ')') {
            sp_w = 0;
        } else {
            sp_w = css_measure(ctx, fid, " ", 1);
            if (sp_w < 3) sp_w = 4;
        }
    }

    if (!fl->nowrap && fl->line_has_content && (fl->cur_x + sp_w + w > fl->x1)) {
        flow_finish_line(ctx, fl);
        sp_w = 0;
    }
    fl->cur_x += sp_w;
    sflags = 0;
    if (is_link || href_idx > 0U) sflags |= CSS_SPF_LINK;
    if ((st->flags & CSS_SF_UNDERLINE) && !(st->flags & CSS_SF_NO_UL)) {
        sflags |= CSS_SPF_UNDERLINE;
    }
    fg = st->fg;
    bg = st->bg;
    css_add_span(ctx, word, wlen, fl->cur_x, fl->cur_y, w, h, fg, bg, fid,
                 CSS_SP_TEXT, sflags, href_idx);
    fl->cur_x += w;
    if (h > fl->line_h) fl->line_h = h;
    fl->line_has_content = 1;
    fl->last_space = 0;
}

static void flow_emit_text(CSS_CTX H5_FAR *ctx, FLOW_ST *fl,
                           const char H5_FAR *txt, unsigned int len,
                           int is_pre, const CSS_STYLE H5_FAR *st,
                           unsigned int href_idx, int is_link)
{
    unsigned int i;
    unsigned int s;
    char ch;

    if (is_pre) {
        i = 0U;
        while (i < len) {
            s = i;
            while (i < len && txt[i] != '\n') i++;
            if (i > s) {
                flow_emit_word(ctx, fl, txt + s, (int)(i - s), st, href_idx, is_link);
            }
            if (i < len && txt[i] == '\n') {
                if (fl->line_has_content) flow_finish_line(ctx, fl);
                else fl->cur_y += (long)css_line_h(ctx, CSS_FONT_CODE, 110);
                i++;
            }
        }
        return;
    }

    i = 0U;
    while (i < len) {
        ch = txt[i];
        if (c_sp(ch)) {
            fl->last_space = 1;
            i++;
            continue;
        }
        s = i;
        while (i < len && !c_sp(txt[i]) && (i - s) < 120U) i++;
        flow_emit_word(ctx, fl, txt + s, (int)(i - s), st, href_idx, is_link);
    }
}

static void collect_text_plain(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                               char *out, int *olen, int omax)
{
    unsigned int ch;
    const H5_NODE H5_FAR *n;
    unsigned int i;

    n = &doc->nodes[node_idx];
    if (n->node_type == H5_NODE_TEXT) {
        for (i = 0U; i < n->text_len && *olen < omax - 1; i++) {
            out[(*olen)++] = doc->text[n->text_off + i];
        }
        out[*olen] = '\0';
        return;
    }
    ch = n->first_child;
    while (ch != H5_NONE) {
        collect_text_plain(doc, ch, out, olen, omax);
        ch = doc->nodes[ch].next_sib;
    }
}

static int node_is_ws_text(const H5_DOC H5_FAR *doc, unsigned int node_idx)
{
    const H5_NODE H5_FAR *n;
    unsigned int i;
    n = &doc->nodes[node_idx];
    if (n->node_type != H5_NODE_TEXT) return 0;
    for (i = 0U; i < n->text_len; i++) {
        if (!c_sp(doc->text[n->text_off + i])) return 0;
    }
    return 1;
}

static int estimate_node_w_rec(CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                               unsigned int node_idx, int depth)
{
    const H5_NODE H5_FAR *n;
    const CSS_STYLE H5_FAR *st;
    unsigned char fid;
    unsigned int ch;
    int own_oh;
    int sum_w;
    int max_w;
    int cw;
    int cnt;
    int is_horiz;
    char buf[96];
    int len;

    if (depth > 14 || node_idx == H5_NONE || node_idx >= doc->node_count) return 0;
    n = &doc->nodes[node_idx];
    st = &ctx->styles[node_idx];
    if (st->display == CSS_DISP_NONE) return 0;
    if (n->tag == H5_TAG_SVG) return 0;

    if (n->node_type == H5_NODE_TEXT) {
        if (n->text_len == 0U) return 0;
        fid = css_font_for(st, 0);
        len = (n->text_len < (unsigned int)sizeof(buf) - 1U) ? (int)n->text_len : ((int)sizeof(buf) - 1);
        cw = css_measure(ctx, fid, doc->text + n->text_off, len);
        return cw;
    }

    own_oh = st->p[1] + st->p[3] + st->m[1] + st->m[3] + (int)st->bd_w[1] + (int)st->bd_w[3];

    if (n->tag == H5_TAG_BUTTON) {
        len = 0; buf[0] = '\0';
        collect_text_plain(doc, node_idx, buf, &len, (int)sizeof(buf));
        c_trim(buf);
        if (!buf[0]) h5_get_attr(doc, node_idx, H5_ATTR_ARIA_LABEL, buf, (int)sizeof(buf));
        len = (int)strlen(buf);
        return css_measure(ctx, CSS_FONT_UI, buf, len) + st->p[1] + st->p[3] + 10 + st->m[1] + st->m[3];
    }

    if (n->tag == H5_TAG_INPUT || n->tag == H5_TAG_TEXTAREA || n->tag == H5_TAG_SELECT) {
        buf[0] = '\0';
        h5_get_attr(doc, node_idx, H5_ATTR_TYPE, buf, (int)sizeof(buf));
        if (c_ci_eq(buf, "submit") || c_ci_eq(buf, "button") || c_ci_eq(buf, "reset")) {
            if (!h5_get_attr(doc, node_idx, H5_ATTR_VALUE, buf, (int)sizeof(buf)) || !buf[0]) {
                c_copy(buf, (int)sizeof(buf), "Submit");
            }
            return css_measure(ctx, CSS_FONT_UI, buf, (int)strlen(buf)) + 26 + st->m[1] + st->m[3];
        }
        if (c_ci_eq(buf, "hidden")) return 0;
        return ((st->width_px > 40) ? st->width_px : 170) + st->m[1] + st->m[3] + 6;
    }

    if (n->tag == H5_TAG_IMG) {
        int iw;
        iw = st->width_px;
        if (iw <= 0 && h5_get_attr(doc, node_idx, H5_ATTR_WIDTH, buf, (int)sizeof(buf))) {
            iw = c_parse_int(buf, NULL);
        }
        if (iw <= 0) iw = 48;
        return iw + st->m[1] + st->m[3] + st->p[1] + st->p[3];
    }

    if (st->width_px > 0 && st->display != CSS_DISP_INLINE) {
        return st->width_px + st->m[1] + st->m[3];
    }

    is_horiz = (st->display == CSS_DISP_INLINE ||
                st->display == CSS_DISP_INLINE_BLOCK ||
                (st->display == CSS_DISP_FLEX && st->flex_dir == 0) ||
                (st->extra_flags & CSS_EF_NOWRAP));
    sum_w = 0;
    max_w = 0;
    cnt = 0;
    ch = n->first_child;
    while (ch != H5_NONE) {
        const H5_NODE H5_FAR *cn;
        cn = &doc->nodes[ch];
        if (cn->node_type == H5_NODE_ELEM && ctx->styles[ch].display == CSS_DISP_NONE) {
            ch = cn->next_sib;
            continue;
        }
        if (cn->node_type == H5_NODE_TEXT && node_is_ws_text(doc, ch)) {
            ch = cn->next_sib;
            continue;
        }
        cw = estimate_node_w_rec(ctx, doc, ch, depth + 1);
        if (cw > 0) {
            sum_w += cw;
            if (cw > max_w) max_w = cw;
            cnt++;
            if (cn->node_type == H5_NODE_ELEM && cn->tag == H5_TAG_A &&
                cn->next_sib != H5_NONE && doc->nodes[cn->next_sib].tag == H5_TAG_A) {
                sum_w += 8;
            }
        }
        ch = cn->next_sib;
    }
    if (is_horiz && st->display == CSS_DISP_FLEX && cnt > 1) {
        sum_w += (cnt - 1) * ((int)st->gap + 4);
    }
    if (is_horiz) {
        cw = sum_w + own_oh;
    } else {
        cw = ((sum_w > 0 && max_w > 0) ? max_w : 0) + own_oh;
        /* If block only holds inline/inline-block children, treat horizontally */
        if (cnt > 1) {
            int all_inl;
            all_inl = 1;
            ch = n->first_child;
            while (ch != H5_NONE) {
                if (doc->nodes[ch].node_type == H5_NODE_ELEM &&
                    ctx->styles[ch].display == CSS_DISP_BLOCK) {
                    all_inl = 0;
                    break;
                }
                ch = doc->nodes[ch].next_sib;
            }
            if (all_inl) cw = sum_w + own_oh;
        }
    }
    if (cw == 0) return 0;
    return cw;
}

static int estimate_inline_node_w(CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                                  unsigned int node_idx)
{
    int w;
    w = estimate_node_w_rec(ctx, doc, node_idx, 0);
    return w;
}

static long layout_node_block(CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                              unsigned int node_idx, int x, long y, int avail_w,
                              unsigned int active_href, int depth, int list_num);

static void flow_emit_inline_node(CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                                  FLOW_ST *fl, unsigned int node_idx,
                                  unsigned int active_href, int depth)
{
    const H5_NODE H5_FAR *n;
    const CSS_STYLE H5_FAR *st;
    unsigned int href;
    unsigned int ch;
    char label[96];
    int llen;
    char abuf[96];
    int w;
    int h;
    CSS_STYLE b_st;

    if (depth > 18) return;
    n = &doc->nodes[node_idx];
    st = &ctx->styles[node_idx];
    if (st->display == CSS_DISP_NONE) return;

    if (n->node_type == H5_NODE_TEXT) {
        flow_emit_text(ctx, fl, doc->text + n->text_off, n->text_len,
                       (n->flags & H5_FLAG_PRE), st, active_href, (active_href > 0U));
        return;
    }

    if (n->tag == H5_TAG_BR) {
        if (fl->line_has_content) flow_finish_line(ctx, fl);
        else fl->cur_y += 14L;
        return;
    }

    href = active_href;
    if (n->tag == H5_TAG_A && ctx->add_link_fn) {
        if (h5_get_attr(doc, node_idx, H5_ATTR_HREF, abuf, (int)sizeof(abuf)) && abuf[0]) {
            href = ctx->add_link_fn(abuf);
        }
    }

    if (n->tag == H5_TAG_BUTTON) {
        llen = 0; label[0] = '\0';
        collect_text_plain(doc, node_idx, label, &llen, (int)sizeof(label));
        c_trim(label);
        if (!label[0]) {
            h5_get_attr(doc, node_idx, H5_ATTR_ARIA_LABEL, label, (int)sizeof(label));
        }
        if (!label[0]) c_copy(label, (int)sizeof(label), "Button");
        llen = (int)strlen(label);
        w = css_measure(ctx, CSS_FONT_UI, label, llen) + st->p[1] + st->p[3] + 8;
        h = (st->height_px > 18) ? st->height_px : (20 + st->p[0] + st->p[2]);
        if (h > 36) h = 36;
        if (fl->line_has_content && fl->cur_x + w > fl->x1) flow_finish_line(ctx, fl);
        b_st = *st;
        css_add_box(ctx, fl->cur_x, fl->cur_y, w, h, &b_st, CSS_BOX_BTN);
        css_add_span(ctx, label, llen, fl->cur_x + (st->p[3] + 4),
                     fl->cur_y + (h - 14) / 2, w - 8, 14,
                     st->fg, no_rgb(), CSS_FONT_UI, CSS_SP_BTN,
                     (unsigned char)((href > 0U) ? CSS_SPF_LINK : 0), href);
        fl->cur_x += w + 4 + st->m[1];
        if (h > fl->line_h) fl->line_h = h;
        fl->line_has_content = 1;
        fl->last_space = 1;
        return;
    }

    if (n->tag == H5_TAG_INPUT || n->tag == H5_TAG_TEXTAREA || n->tag == H5_TAG_SELECT) {
        abuf[0] = '\0';
        h5_get_attr(doc, node_idx, H5_ATTR_TYPE, abuf, (int)sizeof(abuf));
        if (c_ci_eq(abuf, "submit") || c_ci_eq(abuf, "button") || c_ci_eq(abuf, "reset")) {
            if (!h5_get_attr(doc, node_idx, H5_ATTR_VALUE, label, (int)sizeof(label)) || !label[0]) {
                c_copy(label, (int)sizeof(label), "Submit");
            }
            llen = (int)strlen(label);
            w = css_measure(ctx, CSS_FONT_UI, label, llen) + 20;
            h = 24;
            if (fl->line_has_content && fl->cur_x + w > fl->x1) flow_finish_line(ctx, fl);
            css_add_box(ctx, fl->cur_x, fl->cur_y, w, h, st, CSS_BOX_BTN);
            css_add_span(ctx, label, llen, fl->cur_x + 10, fl->cur_y + 5, w - 20, 14,
                         st->fg, no_rgb(), CSS_FONT_UI, CSS_SP_BTN, 0, 0U);
            fl->cur_x += w + 6;
            if (h > fl->line_h) fl->line_h = h;
            fl->line_has_content = 1;
            fl->last_space = 1;
            return;
        }
        if (c_ci_eq(abuf, "checkbox")) {
            flow_emit_word(ctx, fl, "[ ]", 3, st, 0U, 0);
            fl->last_space = 1;
            return;
        }
        if (c_ci_eq(abuf, "radio")) {
            flow_emit_word(ctx, fl, "( )", 3, st, 0U, 0);
            fl->last_space = 1;
            return;
        }
        if (!h5_get_attr(doc, node_idx, H5_ATTR_PLACEHOLDER, label, (int)sizeof(label)) || !label[0]) {
            if (!h5_get_attr(doc, node_idx, H5_ATTR_VALUE, label, (int)sizeof(label)) || !label[0]) {
                label[0] = '\0';
            }
        }
        llen = (int)strlen(label);
        w = (st->width_px > 40) ? st->width_px : 170;
        if (w > fl->x1 - fl->x0) w = fl->x1 - fl->x0;
        if (n->tag == H5_TAG_TEXTAREA) h = 42;
        else h = (st->height_px >= 20 && st->height_px <= 40) ? st->height_px : 26;
        if (!fl->nowrap && fl->line_has_content && fl->cur_x + w > fl->x1) flow_finish_line(ctx, fl);
        css_add_box(ctx, fl->cur_x, fl->cur_y, w, h, st, CSS_BOX_INPUT);
        if (llen > 0) {
            css_add_span(ctx, label, llen, fl->cur_x + 6, fl->cur_y + (h - 14) / 2, w - 12, 14,
                         make_rgb(100, 116, 139), no_rgb(), CSS_FONT_UI, CSS_SP_INPUT, 0, 0U);
        }
        fl->cur_x += w + 6;
        if (h + 6 > fl->line_h) fl->line_h = h + 6;
        fl->line_has_content = 1;
        fl->last_space = 1;
        return;
    }

    if (n->tag == H5_TAG_IMG) {
        int iw; int ih;
        unsigned char img_slot;
        unsigned int bidx;
        unsigned int sidx;
        char src_buf[256];
        int pt_off;
        int pb_off;

        abuf[0] = '\0';
        h5_get_attr(doc, node_idx, H5_ATTR_ALT, abuf, (int)sizeof(abuf));
        c_trim(abuf);
        src_buf[0] = '\0';
        h5_get_attr(doc, node_idx, H5_ATTR_SRC, src_buf, (int)sizeof(src_buf));
        c_trim(src_buf);
        iw = st->width_px;
        ih = st->height_px;
        if (iw <= 0 && h5_get_attr(doc, node_idx, H5_ATTR_WIDTH, label, (int)sizeof(label))) {
            iw = c_parse_int(label, NULL);
        }
        if (ih <= 0 && h5_get_attr(doc, node_idx, H5_ATTR_HEIGHT, label, (int)sizeof(label))) {
            ih = c_parse_int(label, NULL);
        }
        if (!abuf[0] && iw < 24 && ih < 24) return; /* ignore tiny tracking pixels */
        if (iw <= 0) iw = abuf[0] ? (css_measure(ctx, CSS_FONT_SMALL, abuf, (int)strlen(abuf)) + 20) : 64;
        if (ih <= 0) ih = 22;
        if (iw > fl->x1 - fl->x0) iw = fl->x1 - fl->x0;
        if (ih > 160) ih = 160;
        if (!fl->nowrap && fl->line_has_content && fl->cur_x + iw > fl->x1) flow_finish_line(ctx, fl);
        pt_off = (st->p[0] > 0 && st->p[0] <= 48) ? st->p[0] : 0;
        pb_off = (st->p[2] > 0 && st->p[2] <= 32) ? st->p[2] : 0;
        img_slot = 0;
        if (src_buf[0] && ctx->add_img_fn) {
            img_slot = ctx->add_img_fn(src_buf, iw, ih);
        }
        b_st = *st;
        if (!b_st.bg.set) b_st.bg = make_rgb(226, 232, 240);
        if (!b_st.bd_w[0]) {
            b_st.bd_w[0] = b_st.bd_w[1] = b_st.bd_w[2] = b_st.bd_w[3] = 1;
            b_st.bd_col = make_rgb(148, 163, 184);
            b_st.bd_left_col = b_st.bd_col;
        }
        bidx = css_add_box(ctx, fl->cur_x, fl->cur_y + (long)pt_off, iw, ih, &b_st, CSS_BOX_IMG);
        if (bidx != H5_NONE) ctx->boxes[bidx].pad = img_slot;
        if (abuf[0]) {
            label[0] = '[';
            c_copy(label + 1, (int)sizeof(label) - 2, abuf);
            llen = (int)strlen(label);
            if (llen < (int)sizeof(label) - 1) { label[llen++] = ']'; label[llen] = '\0'; }
            sidx = css_add_span(ctx, label, llen, fl->cur_x + 4, fl->cur_y + (long)pt_off + (ih - 14) / 2,
                                iw - 8, 14, (href > 0U) ? make_rgb(0, 0, 238) : make_rgb(71, 85, 105),
                                no_rgb(), CSS_FONT_SMALL, CSS_SP_IMG,
                                (unsigned char)((href > 0U) ? CSS_SPF_LINK : 0), href);
            if (sidx != H5_NONE) ctx->spans[sidx].pad = img_slot;
        }
        fl->cur_x += iw + 4;
        if (pt_off + ih + pb_off > fl->line_h) fl->line_h = pt_off + ih + pb_off;
        fl->line_has_content = 1;
        fl->last_space = 1;
        return;
    }

    if (st->display == CSS_DISP_INLINE_BLOCK &&
        (st->bg.set || st->bd_w[0] || st->p[1] > 2 || st->p[3] > 2 || st->width_px > 0)) {
        long h_used;
        int est_w;
        int saved_nw;
        int saved_fs;
        est_w = estimate_inline_node_w(ctx, doc, node_idx);
        if (est_w > fl->x1 - fl->x0) est_w = fl->x1 - fl->x0;
        if (est_w < 16) est_w = 16;
        if (!fl->nowrap && fl->line_has_content && fl->cur_x + est_w > fl->x1) flow_finish_line(ctx, fl);
        saved_nw = fl->nowrap;
        saved_fs = (int)ctx->span_count;
        h_used = layout_node_block(ctx, doc, node_idx, fl->cur_x, fl->cur_y, est_w, href, depth + 1, 0);
        {
            unsigned int si;
            for (si = (unsigned int)saved_fs; si < ctx->span_count; si++) {
                ctx->spans[si].flags |= CSS_SPF_FIXED_Y;
            }
        }
        fl->nowrap = saved_nw;
        fl->cur_x += est_w;
        if ((int)h_used > fl->line_h) fl->line_h = (int)h_used;
        fl->line_has_content = 1;
        fl->last_space = (n->tag == H5_TAG_A) ? 1 : 0;
        return;
    }

    /* Honor inline horizontal margin/padding on regular inline elements (e.g. footer links) */
    if (fl->line_has_content && (st->m[3] > 0 || st->p[3] > 0)) {
        fl->cur_x += st->m[3] + st->p[3];
        fl->last_space = 0;
    }

    /* Regular inline element: recurse over children */
    {
        int saved_nw;
        saved_nw = fl->nowrap;
        if (st->extra_flags & CSS_EF_NOWRAP) fl->nowrap = 1;
        ch = n->first_child;
        while (ch != H5_NONE) {
            flow_emit_inline_node(ctx, doc, fl, ch, href, depth + 1);
            ch = doc->nodes[ch].next_sib;
        }
        fl->nowrap = saved_nw;
    }

    if (st->m[1] > 0 || st->p[1] > 0) {
        fl->cur_x += st->m[1] + st->p[1];
        fl->last_space = 0;
    }
    /* Ensure spacing between adjacent inline <a> elements (e.g. footer nav) */
    if (n->tag == H5_TAG_A && n->next_sib != H5_NONE &&
        doc->nodes[n->next_sib].node_type == H5_NODE_ELEM &&
        doc->nodes[n->next_sib].tag == H5_TAG_A) {
        fl->last_space = 1;
    }
}

static int is_block_display(unsigned char d)
{
    return (d == CSS_DISP_BLOCK || d == CSS_DISP_FLEX || d == CSS_DISP_GRID ||
            d == CSS_DISP_TABLE || d == CSS_DISP_LIST_ITEM);
}

static long layout_table(CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                         unsigned int table_idx, int x, long y, int avail_w,
                         unsigned int active_href, int depth)
{
    unsigned int row_list[32];
    int row_count;
    int max_cols;
    unsigned int ch;
    unsigned int gch;
    unsigned int cell;
    int ri;
    int ci;
    int cols_in_row;
    int col_w[12];
    int col_spec[12];
    int fixed_sum;
    int unspec_cnt;
    int rem_w;
    int def_col_w;
    long cur_y;
    long row_h;
    int cx;
    unsigned int cell_b0[12];
    unsigned int cell_bidx[12];
    long cell_h[12];
    int ncells;
    char cs_buf[12];
    int span_n;
    int cw;

    row_count = 0;
    max_cols = 1;
    ch = doc->nodes[table_idx].first_child;
    while (ch != H5_NONE && row_count < 32) {
        if (doc->nodes[ch].node_type == H5_NODE_ELEM) {
            unsigned char t;
            t = doc->nodes[ch].tag;
            if (t == H5_TAG_TR) {
                row_list[row_count++] = ch;
            } else if (t == H5_TAG_THEAD || t == H5_TAG_TBODY || t == H5_TAG_TFOOT) {
                gch = doc->nodes[ch].first_child;
                while (gch != H5_NONE && row_count < 32) {
                    if (doc->nodes[gch].tag == H5_TAG_TR) row_list[row_count++] = gch;
                    gch = doc->nodes[gch].next_sib;
                }
            }
        }
        ch = doc->nodes[ch].next_sib;
    }

    for (ci = 0; ci < 12; ci++) {
        col_w[ci] = -1;
        col_spec[ci] = 0;
    }
    for (ri = 0; ri < row_count; ri++) {
        cols_in_row = 0;
        cell = doc->nodes[row_list[ri]].first_child;
        while (cell != H5_NONE) {
            if (doc->nodes[cell].tag == H5_TAG_TD || doc->nodes[cell].tag == H5_TAG_TH) {
                span_n = 1;
                if (h5_get_attr(doc, cell, H5_ATTR_COLSPAN, cs_buf, (int)sizeof(cs_buf))) {
                    span_n = c_parse_int(cs_buf, NULL);
                    if (span_n < 1) span_n = 1;
                    if (span_n > 8) span_n = 8;
                }
                if (span_n == 1 && cols_in_row < 10 && !col_spec[cols_in_row]) {
                    const CSS_STYLE H5_FAR *cs;
                    cs = &ctx->styles[cell];
                    if (cs->width_pct > 0 && cs->width_pct <= 90) {
                        col_w[cols_in_row] = (avail_w * cs->width_pct) / 100;
                        col_spec[cols_in_row] = 1;
                    } else if (cs->width_px > 20 && cs->width_px < avail_w) {
                        col_w[cols_in_row] = cs->width_px;
                        col_spec[cols_in_row] = 1;
                    }
                }
                cols_in_row += span_n;
            }
            cell = doc->nodes[cell].next_sib;
        }
        if (cols_in_row > max_cols) max_cols = cols_in_row;
    }
    if (max_cols > 10) max_cols = 10;
    fixed_sum = 0;
    unspec_cnt = 0;
    for (ci = 0; ci < max_cols; ci++) {
        if (col_spec[ci]) fixed_sum += col_w[ci];
        else unspec_cnt++;
    }
    rem_w = avail_w - fixed_sum;
    if (unspec_cnt > 0 && rem_w >= unspec_cnt * 32) {
        def_col_w = rem_w / unspec_cnt;
        for (ci = 0; ci < max_cols; ci++) {
            if (!col_spec[ci]) col_w[ci] = def_col_w;
        }
    } else {
        def_col_w = avail_w / max_cols;
        if (def_col_w < 32) def_col_w = 32;
        for (ci = 0; ci < max_cols; ci++) col_w[ci] = def_col_w;
    }

    cur_y = y;
    for (ri = 0; ri < row_count; ri++) {
        if (ctx->styles[row_list[ri]].display == CSS_DISP_NONE) continue;
        {
            unsigned int row_box_idx;
            int col_i;
            int k;
            row_box_idx = H5_NONE;
            if (ctx->styles[row_list[ri]].bg.set) {
                row_box_idx = css_add_box(ctx, x, cur_y, avail_w, 0,
                                          &ctx->styles[row_list[ri]], CSS_BOX_NORMAL);
            }
            cx = x;
            row_h = 0L;
            ncells = 0;
            col_i = 0;
            cell = doc->nodes[row_list[ri]].first_child;
            while (cell != H5_NONE && ncells < 12) {
                if (doc->nodes[cell].tag == H5_TAG_TD || doc->nodes[cell].tag == H5_TAG_TH) {
                    span_n = 1;
                    if (h5_get_attr(doc, cell, H5_ATTR_COLSPAN, cs_buf, (int)sizeof(cs_buf))) {
                        span_n = c_parse_int(cs_buf, NULL);
                        if (span_n < 1) span_n = 1;
                    }
                    cw = 0;
                    for (k = 0; k < span_n && col_i + k < max_cols; k++) {
                        cw += col_w[col_i + k];
                    }
                    if (cw < 32) cw = 32;
                    if (cx + cw > x + avail_w) cw = (x + avail_w) - cx;
                    cell_b0[ncells] = ctx->box_count;
                    cell_h[ncells] = layout_node_block(ctx, doc, cell, cx, cur_y, cw,
                                                       active_href, depth + 1, 0);
                    {
                        const CSS_STYLE H5_FAR *cs;
                        cs = &ctx->styles[cell];
                        if ((cs->bg.set || cs->bd_w[0] || cs->bd_w[1] || cs->bd_w[2] || cs->bd_w[3]) &&
                            ctx->box_count > cell_b0[ncells]) {
                            cell_bidx[ncells] = cell_b0[ncells];
                        } else {
                            cell_bidx[ncells] = H5_NONE;
                        }
                    }
                    if (cell_h[ncells] > row_h) row_h = cell_h[ncells];
                    cx += cw;
                    col_i += span_n;
                    ncells++;
                }
                cell = doc->nodes[cell].next_sib;
            }
            if (row_box_idx != H5_NONE) ctx->boxes[row_box_idx].h = (int)row_h;
            /* Stretch every cell box in this row to row_h */
            for (ci = 0; ci < ncells; ci++) {
                if (cell_bidx[ci] != H5_NONE) {
                    ctx->boxes[cell_bidx[ci]].h = (int)row_h;
                }
            }
            cur_y += row_h;
        }
    }
    return cur_y - y;
}

static long layout_flex_row(CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                            unsigned int node_idx, int x, long y, int avail_w,
                            unsigned int active_href, int depth)
{
    const CSS_STYLE H5_FAR *pst;
    unsigned int kids[16];
    int kid_w[16];
    unsigned int kid_bidx[16];
    unsigned int kid_b0[16];
    unsigned int kid_s0[16];
    long kid_h[16];
    int nkids;
    int i;
    int gap;
    int total_gap;
    int total_w;
    int grow_sum;
    int rem_w;
    int cx;
    int wrap_mode;
    long cur_y;
    long max_h;
    unsigned int ch;

    pst = &ctx->styles[node_idx];
    gap = (int)pst->gap;
    nkids = 0;
    ch = doc->nodes[node_idx].first_child;
    while (ch != H5_NONE && nkids < 16) {
        if (doc->nodes[ch].node_type == H5_NODE_ELEM) {
            if (ctx->styles[ch].display != CSS_DISP_NONE) {
                kids[nkids++] = ch;
            }
        } else if (!node_is_ws_text(doc, ch)) {
            kids[nkids++] = ch;
        }
        ch = doc->nodes[ch].next_sib;
    }
    if (nkids == 0) return 0L;

    total_gap = gap * (nkids - 1);
    wrap_mode = (pst->display == CSS_DISP_GRID && nkids > 1 && (avail_w - total_gap) / nkids < 90);

    if (pst->justify == CSS_JUST_BETWEEN || pst->justify == CSS_JUST_CENTER ||
        pst->justify == CSS_JUST_END || pst->justify == CSS_JUST_AROUND) {
        /* Try content-fit sizing first for navbars/toolbars */
        int any_grow;
        any_grow = 0;
        total_w = total_gap;
        for (i = 0; i < nkids; i++) {
            const CSS_STYLE H5_FAR *ks;
            ks = &ctx->styles[kids[i]];
            if (ks->flex_grow > 0) any_grow = 1;
            if (ks->width_px > 0) kid_w[i] = ks->width_px;
            else if (ks->width_pct > 0) kid_w[i] = (avail_w * ks->width_pct) / 100;
            else kid_w[i] = estimate_inline_node_w(ctx, doc, kids[i]);
            if (kid_w[i] < 0) kid_w[i] = 0;
            total_w += kid_w[i];
        }
        if (any_grow || total_w > avail_w) {
            /* Fall back to equal / flex-grow share across container */
            grow_sum = 0;
            for (i = 0; i < nkids; i++) {
                grow_sum += (ctx->styles[kids[i]].flex_grow > 0) ? (int)ctx->styles[kids[i]].flex_grow : 1;
            }
            rem_w = avail_w - total_gap;
            if (rem_w < nkids * 24) rem_w = nkids * 24;
            for (i = 0; i < nkids; i++) {
                int g;
                g = (ctx->styles[kids[i]].flex_grow > 0) ? (int)ctx->styles[kids[i]].flex_grow : 1;
                kid_w[i] = (rem_w * g) / grow_sum;
            }
            total_w = avail_w;
        }
    } else if (wrap_mode) {
        int cols;
        cols = avail_w / 140;
        if (cols < 2) cols = 2;
        if (cols > 3) cols = 3;
        for (i = 0; i < nkids; i++) {
            kid_w[i] = (avail_w - gap * (cols - 1)) / cols;
        }
        total_w = avail_w;
    } else {
        /* Equal or explicit/flex-grow column widths (classic cards / columns) */
        int fixed_w;
        int flex_cnt;
        fixed_w = 0;
        flex_cnt = 0;
        grow_sum = 0;
        for (i = 0; i < nkids; i++) {
            const CSS_STYLE H5_FAR *ks;
            ks = &ctx->styles[kids[i]];
            if (ks->width_px > 0) {
                kid_w[i] = ks->width_px;
                fixed_w += kid_w[i];
            } else if (ks->width_pct > 0) {
                kid_w[i] = (avail_w * ks->width_pct) / 100;
                fixed_w += kid_w[i];
            } else {
                kid_w[i] = -1;
                flex_cnt++;
                grow_sum += (ks->flex_grow > 0) ? (int)ks->flex_grow : 1;
            }
        }
        rem_w = avail_w - total_gap - fixed_w;
        if (flex_cnt > 0) {
            if (rem_w < flex_cnt * 30) rem_w = flex_cnt * 30;
            for (i = 0; i < nkids; i++) {
                if (kid_w[i] < 0) {
                    int g;
                    g = (ctx->styles[kids[i]].flex_grow > 0) ? (int)ctx->styles[kids[i]].flex_grow : 1;
                    kid_w[i] = (rem_w * g) / grow_sum;
                }
            }
        }
        total_w = total_gap;
        for (i = 0; i < nkids; i++) total_w += kid_w[i];
    }

    /* Compute starting x & extra spacing for justify-content */
    cx = x;
    if (!wrap_mode && total_w < avail_w) {
        int extra;
        extra = avail_w - total_w;
        if (pst->justify == CSS_JUST_CENTER) {
            cx = x + extra / 2;
        } else if (pst->justify == CSS_JUST_END) {
            cx = x + extra;
        } else if (pst->justify == CSS_JUST_BETWEEN && nkids > 1) {
            gap += extra / (nkids - 1);
        } else if (pst->justify == CSS_JUST_AROUND && nkids > 0) {
            int pad_each;
            pad_each = extra / (nkids * 2);
            cx = x + pad_each;
            gap += pad_each * 2;
        }
    }

    cur_y = y;
    max_h = 0L;
    for (i = 0; i < nkids; i++) {
        if (wrap_mode && i > 0 && cx + kid_w[i] > x + avail_w + 2) {
            cur_y += max_h + (long)pst->gap;
            cx = x;
            max_h = 0L;
        }
        kid_b0[i] = ctx->box_count;
        kid_s0[i] = ctx->span_count;
        if (doc->nodes[kids[i]].node_type == H5_NODE_TEXT) {
            FLOW_ST fl;
            memset(&fl, 0, sizeof(fl));
            fl.x0 = cx; fl.x1 = cx + kid_w[i];
            fl.cur_x = cx; fl.cur_y = cur_y;
            fl.line_first_span = ctx->span_count;
            fl.line_first_box = ctx->box_count;
            fl.align = pst->text_align;
            flow_emit_text(ctx, &fl, doc->text + doc->nodes[kids[i]].text_off,
                           doc->nodes[kids[i]].text_len, 0, &ctx->styles[kids[i]],
                           active_href, (active_href > 0U));
            if (fl.line_has_content) flow_finish_line(ctx, &fl);
            kid_h[i] = fl.cur_y - cur_y;
            kid_bidx[i] = H5_NONE;
        } else {
            kid_h[i] = layout_node_block(ctx, doc, kids[i], cx, cur_y, kid_w[i],
                                         active_href, depth + 1, 0);
            {
                const CSS_STYLE H5_FAR *ks;
                ks = &ctx->styles[kids[i]];
                if ((ks->bg.set || ks->bd_w[0] || ks->bd_w[1] || ks->bd_w[2] || ks->bd_w[3]) &&
                    ctx->box_count > kid_b0[i]) {
                    kid_bidx[i] = kid_b0[i];
                } else {
                    kid_bidx[i] = H5_NONE;
                }
            }
        }
        if (kid_h[i] > max_h) max_h = kid_h[i];
        cx += kid_w[i] + gap;
    }

    /* Stretch equal-height flex cards; or vertically center short nav items */
    if (!wrap_mode && nkids > 1) {
        for (i = 0; i < nkids; i++) {
            if (kid_bidx[i] != H5_NONE) {
                CSS_BOX H5_FAR *bx;
                int target_h;
                bx = &ctx->boxes[kid_bidx[i]];
                target_h = (int)(max_h - (long)ctx->styles[kids[i]].m[0] - (long)ctx->styles[kids[i]].m[2]);
                if ((bx->bg.set || bx->bd_w[0] || bx->bd_w[2]) && bx->h < target_h) {
                    bx->h = target_h;
                }
            } else if (pst->justify == CSS_JUST_END && kid_h[i] > 0L && kid_h[i] < max_h) {
                long dy;
                unsigned int si;
                dy = (max_h - kid_h[i]) / 2L;
                for (si = kid_s0[i]; si < ((i + 1 < nkids) ? kid_s0[i + 1] : ctx->span_count); si++) {
                    ctx->spans[si].y += dy;
                }
            }
        }
    }
    return (cur_y - y) + max_h;
}

static long layout_node_block(CSS_CTX H5_FAR *ctx, const H5_DOC H5_FAR *doc,
                              unsigned int node_idx, int x, long y, int avail_w,
                              unsigned int active_href, int depth, int list_num)
{
    const H5_NODE H5_FAR *n;
    const CSS_STYLE H5_FAR *st;
    int box_x;
    int box_w;
    long box_y;
    int inner_x;
    int inner_w;
    long cur_y;
    int has_bg_or_bd;
    unsigned int box_idx;
    unsigned int ch;
    int child_list_num;
    int in_flow;
    FLOW_ST fl;
    unsigned int href;
    char abuf[128];

    if (depth > 18) return 0L;
    n = &doc->nodes[node_idx];
    st = &ctx->styles[node_idx];
    if (st->display == CSS_DISP_NONE) return 0L;

    href = active_href;
    if (n->tag == H5_TAG_A && ctx->add_link_fn) {
        if (h5_get_attr(doc, node_idx, H5_ATTR_HREF, abuf, (int)sizeof(abuf)) && abuf[0]) {
            href = ctx->add_link_fn(abuf);
        }
    }

    /* Horizontal rule */
    if (n->tag == H5_TAG_HR) {
        long hy;
        hy = y + (long)st->m[0];
        css_add_box(ctx, x, hy, avail_w, (st->height_px > 0) ? st->height_px : 2,
                    st, CSS_BOX_HR);
        return (long)(st->m[0] + 2 + st->m[2]);
    }

    /* Compute box outer width & horizontal margins (with margin:0 auto centering!) */
    box_x = x + st->m[3];
    box_w = avail_w - st->m[3] - st->m[1];
    if (st->width_px > 0 && st->width_px < box_w) box_w = st->width_px;
    else if (st->width_pct > 0 && st->width_pct < 100) {
        int pw;
        pw = (avail_w * st->width_pct) / 100;
        if (pw < box_w) box_w = pw;
    }
    if (st->max_w_px > 0 && st->max_w_px < box_w) box_w = st->max_w_px;
    if (box_w < 16) box_w = 16;

    if ((st->flags & CSS_SF_M_AUTO_LR) && box_w < avail_w) {
        box_x = x + (avail_w - box_w) / 2;
    } else if (((st->extra_flags & CSS_EF_FLOAT_RIGHT) ||
                ((st->extra_flags & CSS_EF_POS_ABS) && (st->extra_flags & CSS_EF_RIGHT_ZERO))) &&
               st->display != CSS_DISP_FLEX && st->display != CSS_DISP_TABLE &&
               box_w >= avail_w - 4) {
        int fw;
        fw = estimate_node_w_rec(ctx, doc, node_idx, depth);
        if (fw > 24 && fw < avail_w) {
            box_w = fw;
            box_x = x + avail_w - box_w - st->m[1];
        }
    }

    box_y = y + (long)st->m[0];
    has_bg_or_bd = (st->bg.set || st->bd_w[0] || st->bd_w[1] || st->bd_w[2] || st->bd_w[3]);
    box_idx = H5_NONE;
    if (has_bg_or_bd && n->tag != H5_TAG_BODY && n->tag != H5_TAG_HTML) {
        box_idx = css_add_box(ctx, box_x, box_y, box_w, 0, st, CSS_BOX_NORMAL);
    }

    inner_x = box_x + (int)st->bd_w[3] + st->p[3];
    inner_w = box_w - (int)st->bd_w[3] - (int)st->bd_w[1] - st->p[3] - st->p[1];
    if (inner_w < 16) inner_w = 16;
    cur_y = box_y + (long)st->bd_w[0] + (long)st->p[0];

    /* List bullet / number */
    if (n->tag == H5_TAG_LI && !(st->flags & CSS_SF_LIST_NONE)) {
        if (list_num > 0) {
            char nbuf[12];
            int nl;
            nl = 0;
            if (list_num >= 10) nbuf[nl++] = (char)('0' + (list_num / 10) % 10);
            nbuf[nl++] = (char)('0' + (list_num % 10));
            nbuf[nl++] = '.';
            nbuf[nl] = '\0';
            css_add_span(ctx, nbuf, nl, inner_x - 16, cur_y, 14, 16,
                         st->fg, no_rgb(), CSS_FONT_SMALL, CSS_SP_TEXT, 0, 0U);
        } else {
            CSS_STYLE dst;
            memset(&dst, 0, sizeof(dst));
            dst.bg = st->fg.set ? st->fg : make_rgb(0, 0, 128);
            css_add_box(ctx, inner_x - 11, cur_y + 6, 5, 5, &dst, CSS_BOX_BULLET);
        }
    }

    /* Special containers */
    if (st->display == CSS_DISP_TABLE || n->tag == H5_TAG_TABLE) {
        cur_y += layout_table(ctx, doc, node_idx, inner_x, cur_y, inner_w, href, depth + 1);
    } else if ((st->display == CSS_DISP_FLEX && st->flex_dir == 0) ||
               st->display == CSS_DISP_GRID) {
        cur_y += layout_flex_row(ctx, doc, node_idx, inner_x, cur_y, inner_w, href, depth + 1);
    } else {
        /* Mixed block + inline children flow */
        in_flow = 0;
        child_list_num = (n->tag == H5_TAG_OL) ? 1 : 0;
        ch = n->first_child;
        while (ch != H5_NONE) {
            const H5_NODE H5_FAR *cn;
            const CSS_STYLE H5_FAR *cs;
            cn = &doc->nodes[ch];
            cs = &ctx->styles[ch];
            if (cs->display == CSS_DISP_NONE) {
                ch = cn->next_sib;
                continue;
            }
            if (cn->node_type == H5_NODE_ELEM && is_block_display(cs->display)) {
                if (in_flow) {
                    flow_finish_line(ctx, &fl);
                    cur_y = fl.cur_y;
                    in_flow = 0;
                }
                if (cn->tag == H5_TAG_LI && child_list_num > 0) {
                    cur_y += layout_node_block(ctx, doc, ch, inner_x, cur_y, inner_w,
                                               href, depth + 1, child_list_num++);
                } else {
                    cur_y += layout_node_block(ctx, doc, ch, inner_x, cur_y, inner_w,
                                               href, depth + 1, 0);
                }
            } else {
                if (cn->node_type == H5_NODE_TEXT && node_is_ws_text(doc, ch) && !in_flow) {
                    ch = cn->next_sib;
                    continue;
                }
                if (!in_flow) {
                    memset(&fl, 0, sizeof(fl));
                    fl.x0 = inner_x;
                    fl.x1 = inner_x + inner_w;
                    fl.cur_x = inner_x;
                    fl.cur_y = cur_y;
                    fl.line_first_span = ctx->span_count;
                    fl.line_first_box = ctx->box_count;
                    fl.align = st->text_align;
                    fl.nowrap = (st->extra_flags & CSS_EF_NOWRAP) ? 1 : 0;
                    in_flow = 1;
                }
                flow_emit_inline_node(ctx, doc, &fl, ch, href, depth + 1);
            }
            ch = cn->next_sib;
        }
        if (in_flow) {
            flow_finish_line(ctx, &fl);
            cur_y = fl.cur_y;
        }
    }

    /* Finish box height (honor min/explicit height) */
    {
        long content_h;
        long total_box_h;
        content_h = cur_y - (box_y + (long)st->bd_w[0] + (long)st->p[0]);
        total_box_h = content_h + (long)st->bd_w[0] + (long)st->bd_w[2] +
                      (long)st->p[0] + (long)st->p[2];
        if (st->height_px > 0 && (long)st->height_px > total_box_h) {
            total_box_h = (long)st->height_px;
        }
        if (box_idx != H5_NONE) {
            ctx->boxes[box_idx].h = (int)total_box_h;
        }
        return (long)st->m[0] + total_box_h + (long)st->m[2];
    }
}

int css_layout(CSS_CTX H5_FAR *ctx, H5_DOC H5_FAR *doc, int view_w,
               CSS_MEASURE_FN measure_fn, CSS_LINE_H_FN line_h_fn,
               CSS_ADD_LINK_FN add_link_fn)
{
    int margin_x;
    int avail_w;
    long h;

    if (css_lock(ctx) != 0 || h5_lock(doc) != 0) return -1;
    ctx->box_count = 0U;
    ctx->span_count = 0U;
    ctx->span_text_used = 0U;
    ctx->visible_chars = 0;
    ctx->styled_boxes = 0;
    ctx->measure_fn = measure_fn;
    ctx->line_h_fn = line_h_fn;
    ctx->add_link_fn = add_link_fn;
    ctx->doc_width = (view_w > 180) ? view_w : 180;

    margin_x = 12;
    avail_w = ctx->doc_width - margin_x * 2;
    if (avail_w < 120) avail_w = 120;

    h = layout_node_block(ctx, doc, 0U, margin_x, 10L, avail_w, 0U, 0, 0);
    ctx->doc_height = h + 24L;
    return 0;
}
