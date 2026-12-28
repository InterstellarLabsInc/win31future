/*
 * html5_92.c - Pure ANSI C89 HTML5 tokenizer & far-memory DOM tree
 *              for Windows 3.1 (MSC 6.0 -AM) and host testing.
 *
 * All DOM nodes, attributes, text, and captured CSS live in far GlobalAlloc
 * pools (< 64 KB each). Zero large static DGROUP arrays.
 */

#include <string.h>
#include "html5_92.h"

#if defined(_MSC_VER) && defined(M_I86)
static HGLOBAL h5_alloc(unsigned long sz)
{
    return GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sz);
}
static void H5_FAR *h5_glock(HGLOBAL h)
{
    return h ? (void H5_FAR *)GlobalLock(h) : NULL;
}
static void h5_gunlock(HGLOBAL h)
{
    if (h) GlobalUnlock(h);
}
static void h5_gfree(HGLOBAL h)
{
    if (h) GlobalFree(h);
}
#else
static HGLOBAL h5_alloc(unsigned long sz)
{
    return calloc(1U, (size_t)sz);
}
static void H5_FAR *h5_glock(HGLOBAL h)
{
    return (void H5_FAR *)h;
}
static void h5_gunlock(HGLOBAL h)
{
    (void)h;
}
static void h5_gfree(HGLOBAL h)
{
    if (h) free(h);
}
#endif

/* ---------- Character / string helpers ---------- */

static char h5_lower(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static int h5_is_space(char c)
{
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f');
}

static int h5_ci_eq(const char H5_FAR *a, const char H5_FAR *b)
{
    int i;
    for (i = 0; a[i] || b[i]; i++) {
        if (h5_lower(a[i]) != h5_lower(b[i])) return 0;
    }
    return 1;
}

static int h5_ci_eq_n(const char H5_FAR *a, const char H5_FAR *b, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        if (!a[i] || !b[i]) return 0;
        if (h5_lower(a[i]) != h5_lower(b[i])) return 0;
    }
    return 1;
}

static int h5_ci_starts(const char H5_FAR *s, const char H5_FAR *pref)
{
    int i;
    for (i = 0; pref[i]; i++) {
        if (!s[i] || h5_lower(s[i]) != h5_lower(pref[i])) return 0;
    }
    return 1;
}

static unsigned long h5_parse_dec(const char H5_FAR *s)
{
    unsigned long v;
    v = 0UL;
    while (*s >= '0' && *s <= '9') {
        v = v * 10UL + (unsigned long)(*s - '0');
        s++;
    }
    return v;
}

static int h5_parse_hex(const char H5_FAR *s, unsigned long *out_val)
{
    unsigned long v;
    int digits;
    char c;

    v = 0UL;
    digits = 0;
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

static void h5_trim(char H5_FAR *s)
{
    int len;
    int start;
    int i;

    len = 0;
    while (s[len]) len++;
    while (len > 0 && h5_is_space(s[len - 1])) {
        s[--len] = '\0';
    }
    start = 0;
    while (s[start] && h5_is_space(s[start])) start++;
    if (start > 0) {
        for (i = 0; s[start + i]; i++) {
            s[i] = s[start + i];
        }
        s[i] = '\0';
    }
}

/* ---------- Compact tag lookup table (packed string, minimal DGROUP) ---------- */

static const char g_h5_tags[] =
    "html\0" "head\0" "title\0" "meta\0" "link\0" "style\0" "body\0"
    "header\0" "nav\0" "main\0" "article\0" "section\0" "aside\0" "footer\0"
    "figure\0" "figcaption\0" "h1\0" "h2\0" "h3\0" "h4\0" "h5\0" "h6\0"
    "p\0" "div\0" "span\0" "a\0" "ul\0" "ol\0" "li\0" "dl\0" "dt\0" "dd\0"
    "table\0" "thead\0" "tbody\0" "tfoot\0" "tr\0" "th\0" "td\0"
    "form\0" "input\0" "button\0" "textarea\0" "select\0" "option\0" "label\0"
    "code\0" "kbd\0" "samp\0" "tt\0" "pre\0" "blockquote\0" "hr\0" "br\0"
    "img\0" "strong\0" "b\0" "em\0" "i\0" "u\0" "small\0" "mark\0"
    "sub\0" "sup\0" "details\0" "summary\0" "center\0"
    "script\0" "template\0" "svg\0" "noscript\0";

unsigned char h5_lookup_tag(const char H5_FAR *name)
{
    const char *p;
    unsigned char id;
    int i;

    if (!name || !name[0]) return H5_TAG_UNKNOWN;
    p = g_h5_tags;
    id = 1;
    while (id < H5_TAG_COUNT) {
        i = 0;
        while (p[i] && name[i] && p[i] == h5_lower(name[i])) i++;
        if (p[i] == '\0' && name[i] == '\0') return id;
        while (*p) p++;
        p++;
        id++;
    }
    return H5_TAG_UNKNOWN;
}

static int h5_is_void_tag(unsigned char tag, const char H5_FAR *raw_name)
{
    switch (tag) {
    case H5_TAG_META:
    case H5_TAG_LINK:
    case H5_TAG_INPUT:
    case H5_TAG_HR:
    case H5_TAG_BR:
    case H5_TAG_IMG:
        return 1;
    }
    if (tag == H5_TAG_UNKNOWN && raw_name) {
        if (h5_ci_eq(raw_name, "area") || h5_ci_eq(raw_name, "base") ||
            h5_ci_eq(raw_name, "col") || h5_ci_eq(raw_name, "embed") ||
            h5_ci_eq(raw_name, "param") || h5_ci_eq(raw_name, "source") ||
            h5_ci_eq(raw_name, "track") || h5_ci_eq(raw_name, "wbr")) {
            return 1;
        }
    }
    return 0;
}

static unsigned char h5_lookup_attr(const char H5_FAR *name)
{
    if (h5_ci_eq(name, "id")) return H5_ATTR_ID;
    if (h5_ci_eq(name, "class")) return H5_ATTR_CLASS;
    if (h5_ci_eq(name, "style")) return H5_ATTR_STYLE;
    if (h5_ci_eq(name, "href")) return H5_ATTR_HREF;
    if (h5_ci_eq(name, "src")) return H5_ATTR_SRC;
    if (h5_ci_eq(name, "alt")) return H5_ATTR_ALT;
    if (h5_ci_eq(name, "type")) return H5_ATTR_TYPE;
    if (h5_ci_eq(name, "placeholder")) return H5_ATTR_PLACEHOLDER;
    if (h5_ci_eq(name, "value")) return H5_ATTR_VALUE;
    if (h5_ci_eq(name, "aria-label")) return H5_ATTR_ARIA_LABEL;
    if (h5_ci_eq(name, "title")) return H5_ATTR_TITLE;
    if (h5_ci_eq(name, "colspan")) return H5_ATTR_COLSPAN;
    if (h5_ci_eq(name, "width")) return H5_ATTR_WIDTH;
    if (h5_ci_eq(name, "height")) return H5_ATTR_HEIGHT;
    if (h5_ci_eq(name, "hidden")) return H5_ATTR_HIDDEN;
    if (h5_ci_eq(name, "onclick")) return H5_ATTR_ONCLICK;
    if (h5_ci_eq(name, "border")) return H5_ATTR_BORDER;
    if (h5_ci_eq(name, "align")) return H5_ATTR_ALIGN;
    if (h5_ci_eq(name, "bgcolor")) return H5_ATTR_BGCOLOR;
    if (h5_ci_eq(name, "cellpadding")) return H5_ATTR_CELLPADDING;
    if (h5_ci_eq(name, "action")) return H5_ATTR_ACTION;
    if (h5_ci_eq(name, "name")) return H5_ATTR_NAME;
    if (h5_ci_starts(name, "data-")) return H5_ATTR_DATA;
    return 0;
}

/* ---------- UTF-8 & HTML entity decoding ---------- */

void h5_map_codepoint(unsigned long cp, char *out, int *out_len, int out_max)
{
    const char *rep;
    int i;

    rep = NULL;
    if (cp == 0x00A0UL) {
        rep = " ";
    } else if (cp >= 32UL && cp <= 126UL) {
        if (*out_len < out_max - 1) out[(*out_len)++] = (char)cp;
        return;
    } else if (cp == 0x00A9UL || cp == 0x00AEUL || cp == 0x00ABUL ||
               cp == 0x00BBUL || cp == 0x00B7UL || cp == 0x00D7UL ||
               cp == 0x00B0UL || cp == 0x00A3UL || cp == 0x00A5UL ||
               cp == 0x00A2UL || (cp >= 0x00C0UL && cp <= 0x00FFUL)) {
        if (*out_len < out_max - 1) out[(*out_len)++] = (char)(unsigned char)cp;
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
    } else if (cp == 0x2713UL || cp == 0x2714UL) {
        rep = "[x]";
    }
    if (rep) {
        for (i = 0; rep[i] && *out_len < out_max - 1; i++) {
            out[(*out_len)++] = rep[i];
        }
    }
}

void h5_decode_entity(const char H5_FAR *ent, char *out, int *out_len, int out_max)
{
    unsigned long cp;

    if (!ent || !ent[0]) return;
    if (ent[0] == '#') {
        if (ent[1] == 'x' || ent[1] == 'X') {
            if (h5_parse_hex(ent + 2, &cp)) {
                h5_map_codepoint(cp, out, out_len, out_max);
            }
        } else {
            cp = h5_parse_dec(ent + 1);
            if (cp > 0UL) {
                h5_map_codepoint(cp, out, out_len, out_max);
            }
        }
        return;
    }
    if (h5_ci_eq(ent, "amp")) cp = '&';
    else if (h5_ci_eq(ent, "lt")) cp = '<';
    else if (h5_ci_eq(ent, "gt")) cp = '>';
    else if (h5_ci_eq(ent, "quot")) cp = '"';
    else if (h5_ci_eq(ent, "apos")) cp = '\'';
    else if (h5_ci_eq(ent, "nbsp")) cp = 0x00A0UL;
    else if (h5_ci_eq(ent, "copy")) cp = 0x00A9UL;
    else if (h5_ci_eq(ent, "reg")) cp = 0x00AEUL;
    else if (h5_ci_eq(ent, "trade")) cp = 0x2122UL;
    else if (h5_ci_eq(ent, "mdash")) cp = 0x2014UL;
    else if (h5_ci_eq(ent, "ndash")) cp = 0x2013UL;
    else if (h5_ci_eq(ent, "hellip")) cp = 0x2026UL;
    else if (h5_ci_eq(ent, "bull")) cp = 0x2022UL;
    else if (h5_ci_eq(ent, "middot")) cp = 0x00B7UL;
    else if (h5_ci_eq(ent, "raquo")) cp = 0x00BBUL;
    else if (h5_ci_eq(ent, "laquo")) cp = 0x00ABUL;
    else if (h5_ci_eq(ent, "rsquo") || h5_ci_eq(ent, "lsquo")) cp = 0x2019UL;
    else if (h5_ci_eq(ent, "rdquo") || h5_ci_eq(ent, "ldquo")) cp = 0x201DUL;
    else if (h5_ci_eq(ent, "times")) cp = 0x00D7UL;
    else if (h5_ci_eq(ent, "euro")) cp = 0x20ACUL;
    else if (h5_ci_eq(ent, "rarr")) cp = 0x2192UL;
    else if (h5_ci_eq(ent, "larr")) cp = 0x2190UL;
    else if (h5_ci_eq(ent, "deg")) cp = 0x00B0UL;
    else if (h5_ci_eq(ent, "pound")) cp = 0x00A3UL;
    else if (h5_ci_eq(ent, "yen")) cp = 0x00A5UL;
    else if (h5_ci_eq(ent, "cent")) cp = 0x00A2UL;
    else if (h5_ci_eq(ent, "eacute")) cp = 0x00E9UL;
    else if (h5_ci_eq(ent, "egrave")) cp = 0x00E8UL;
    else if (h5_ci_eq(ent, "agrave")) cp = 0x00E0UL;
    else if (h5_ci_eq(ent, "uuml")) cp = 0x00FCUL;
    else if (h5_ci_eq(ent, "ouml")) cp = 0x00F6UL;
    else return;
    h5_map_codepoint(cp, out, out_len, out_max);
}

void h5_decode_str_inplace(char H5_FAR *s)
{
    int ri;
    int wi;
    int el;
    int dl;
    int k;
    unsigned char b;
    unsigned char b2;
    unsigned char b3;
    unsigned long cp;
    char ent[16];
    char dec[16];

    ri = 0;
    wi = 0;
    while (s[ri]) {
        b = (unsigned char)s[ri];
        if (b == '&') {
            el = 0;
            while (s[ri + 1 + el] && s[ri + 1 + el] != ';' && el < 14) {
                ent[el] = s[ri + 1 + el];
                el++;
            }
            if (s[ri + 1 + el] == ';' && el > 0) {
                ent[el] = '\0';
                dl = 0;
                h5_decode_entity(ent, dec, &dl, (int)sizeof(dec));
                for (k = 0; k < dl && wi <= ri + el + 1; k++) {
                    s[wi++] = dec[k];
                }
                ri += el + 2;
                continue;
            }
        }
        if (b >= 0xC2 && b <= 0xDF && s[ri + 1]) {
            b2 = (unsigned char)s[ri + 1];
            if ((b2 & 0xC0) == 0x80) {
                cp = (((unsigned long)(b & 0x1F)) << 6) | (unsigned long)(b2 & 0x3F);
                dl = 0;
                h5_map_codepoint(cp, dec, &dl, (int)sizeof(dec));
                for (k = 0; k < dl; k++) s[wi++] = dec[k];
                ri += 2;
                continue;
            }
        } else if (b >= 0xE0 && b <= 0xEF && s[ri + 1] && s[ri + 2]) {
            b2 = (unsigned char)s[ri + 1];
            b3 = (unsigned char)s[ri + 2];
            if ((b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
                cp = (((unsigned long)(b & 0x0F)) << 12) |
                     (((unsigned long)(b2 & 0x3F)) << 6) |
                     (unsigned long)(b3 & 0x3F);
                dl = 0;
                h5_map_codepoint(cp, dec, &dl, (int)sizeof(dec));
                for (k = 0; k < dl; k++) s[wi++] = dec[k];
                ri += 3;
                continue;
            }
        } else if (b >= 0xF0 && b <= 0xF7 && s[ri + 1] && s[ri + 2] && s[ri + 3]) {
            ri += 4;
            continue;
        } else if (b >= 0x80) {
            ri++;
            continue;
        }
        s[wi++] = s[ri++];
    }
    s[wi] = '\0';
}

/* ---------- Lifecycle & attribute accessors ---------- */

static void h5_fzero(void H5_FAR *ptr, unsigned int len)
{
    unsigned char H5_FAR *p;
    unsigned int i;
    p = (unsigned char H5_FAR *)ptr;
    for (i = 0U; i < len; i++) p[i] = 0;
}

int h5_init(H5_DOC H5_FAR *doc)
{
    h5_fzero(doc, (unsigned int)sizeof(*doc));
    doc->h_nodes     = h5_alloc((unsigned long)H5_MAX_NODES * (unsigned long)sizeof(H5_NODE));
    doc->h_attrs     = h5_alloc((unsigned long)H5_MAX_ATTRS * (unsigned long)sizeof(H5_ATTR));
    doc->h_text      = h5_alloc((unsigned long)H5_TEXT_CAP);
    doc->h_attr_pool = h5_alloc((unsigned long)H5_ATTR_POOL_CAP);
    doc->h_css       = h5_alloc((unsigned long)H5_CSS_CAP);
    if (!doc->h_nodes || !doc->h_attrs || !doc->h_text ||
        !doc->h_attr_pool || !doc->h_css) {
        h5_free(doc);
        return -1;
    }
    return 0;
}

void h5_free(H5_DOC H5_FAR *doc)
{
    h5_unlock(doc);
    h5_gfree(doc->h_nodes);     doc->h_nodes = NULL;
    h5_gfree(doc->h_attrs);     doc->h_attrs = NULL;
    h5_gfree(doc->h_text);      doc->h_text = NULL;
    h5_gfree(doc->h_attr_pool); doc->h_attr_pool = NULL;
    h5_gfree(doc->h_css);       doc->h_css = NULL;
}

int h5_lock(H5_DOC H5_FAR *doc)
{
    if (doc->nodes && doc->attrs && doc->text && doc->attr_pool && doc->css) {
        return 0;
    }
    doc->nodes     = (H5_NODE H5_FAR *)h5_glock(doc->h_nodes);
    doc->attrs     = (H5_ATTR H5_FAR *)h5_glock(doc->h_attrs);
    doc->text      = (char H5_FAR *)h5_glock(doc->h_text);
    doc->attr_pool = (char H5_FAR *)h5_glock(doc->h_attr_pool);
    doc->css       = (char H5_FAR *)h5_glock(doc->h_css);
    if (!doc->nodes || !doc->attrs || !doc->text || !doc->attr_pool || !doc->css) {
        h5_unlock(doc);
        return -1;
    }
    return 0;
}

void h5_unlock(H5_DOC H5_FAR *doc)
{
    if (doc->nodes)     { h5_gunlock(doc->h_nodes);     doc->nodes = NULL; }
    if (doc->attrs)     { h5_gunlock(doc->h_attrs);     doc->attrs = NULL; }
    if (doc->text)      { h5_gunlock(doc->h_text);      doc->text = NULL; }
    if (doc->attr_pool) { h5_gunlock(doc->h_attr_pool); doc->attr_pool = NULL; }
    if (doc->css)       { h5_gunlock(doc->h_css);       doc->css = NULL; }
}

void h5_reset(H5_DOC H5_FAR *doc)
{
    doc->node_count = 0U;
    doc->attr_count = 0U;
    doc->text_used = 0U;
    doc->attr_pool_used = 0U;
    doc->css_used = 0U;
    doc->css_style_blocks = 0;
    doc->has_doctype = 0;
    doc->has_html_tag = 0;
    doc->nodes_truncated = 0;
    doc->css_truncated = 0;
    doc->visible_chars = 0;
    doc->title[0] = '\0';
    doc->meta_desc[0] = '\0';
    if (doc->css) doc->css[0] = '\0';
}

int h5_get_attr(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                unsigned char key, char H5_FAR *out, int out_max)
{
    unsigned int i;
    unsigned int end_a;
    unsigned int len;
    unsigned int k;
    const H5_NODE H5_FAR *n;
    const H5_ATTR H5_FAR *a;

    if (out && out_max > 0) out[0] = '\0';
    if (!doc->nodes || !doc->attrs || !doc->attr_pool) return 0;
    if (node_idx >= doc->node_count) return 0;
    n = &doc->nodes[node_idx];
    end_a = n->first_attr + (unsigned int)n->attr_count;
    for (i = n->first_attr; i < end_a; i++) {
        a = &doc->attrs[i];
        if (a->key == key) {
            if (out && out_max > 0) {
                len = a->val_len;
                if ((int)len >= out_max) len = (unsigned int)(out_max - 1);
                for (k = 0U; k < len; k++) {
                    out[k] = doc->attr_pool[a->val_off + k];
                }
                out[len] = '\0';
            }
            return 1;
        }
    }
    return 0;
}

int h5_has_attr(const H5_DOC H5_FAR *doc, unsigned int node_idx, unsigned char key)
{
    return h5_get_attr(doc, node_idx, key, NULL, 0);
}

int h5_node_has_class(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                      const char H5_FAR *cls_name)
{
    unsigned int i;
    unsigned int end_a;
    unsigned int p;
    unsigned int s;
    unsigned int len;
    int clen;
    const H5_NODE H5_FAR *n;
    const H5_ATTR H5_FAR *a;
    const char H5_FAR *vp;

    if (!cls_name || !cls_name[0] || !doc->nodes) return 0;
    n = &doc->nodes[node_idx];
    if (!(n->flags & H5_FLAG_HAS_CLS)) return 0;
    clen = 0;
    while (cls_name[clen]) clen++;
    end_a = n->first_attr + (unsigned int)n->attr_count;
    for (i = n->first_attr; i < end_a; i++) {
        a = &doc->attrs[i];
        if (a->key != H5_ATTR_CLASS) continue;
        vp = doc->attr_pool + a->val_off;
        len = a->val_len;
        p = 0U;
        while (p < len) {
            while (p < len && h5_is_space(vp[p])) p++;
            s = p;
            while (p < len && !h5_is_space(vp[p])) p++;
            if ((int)(p - s) == clen && h5_ci_eq_n(vp + s, cls_name, clen)) {
                return 1;
            }
        }
    }
    return 0;
}

int h5_node_has_id(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                   const char H5_FAR *id_name)
{
    unsigned int i;
    unsigned int end_a;
    int ilen;
    const H5_NODE H5_FAR *n;
    const H5_ATTR H5_FAR *a;

    if (!id_name || !id_name[0] || !doc->nodes) return 0;
    n = &doc->nodes[node_idx];
    if (!(n->flags & H5_FLAG_HAS_ID)) return 0;
    ilen = 0;
    while (id_name[ilen]) ilen++;
    end_a = n->first_attr + (unsigned int)n->attr_count;
    for (i = n->first_attr; i < end_a; i++) {
        a = &doc->attrs[i];
        if (a->key == H5_ATTR_ID && (int)a->val_len == ilen) {
            if (h5_ci_eq_n(doc->attr_pool + a->val_off, id_name, ilen)) {
                return 1;
            }
        }
    }
    return 0;
}

/* ---------- DOM building helpers ---------- */

#define H5_STACK_MAX 40
#define H5_RAW_NONE  0
#define H5_RAW_SCRIPT 1
#define H5_RAW_STYLE  2
#define H5_RAW_SVG    3
#define H5_RAW_NOSCRIPT 4
#define H5_RAW_TEMPLATE 5
#define H5_RAW_COMMENT  6

typedef struct {
    unsigned int stack[H5_STACK_MAX];
    int sp;
    int raw_mode;
    int svg_depth;
    int pre_depth;
    int in_title;
    int title_len;
    int in_head;
    unsigned int pending_text_node;
    int last_was_space;
    int saw_body_tag;
} H5_PARSER;

static int h5_is_block_tag(unsigned char tag)
{
    switch (tag) {
    case H5_TAG_HTML:
    case H5_TAG_HEAD:
    case H5_TAG_BODY:
    case H5_TAG_HEADER:
    case H5_TAG_NAV:
    case H5_TAG_MAIN:
    case H5_TAG_ARTICLE:
    case H5_TAG_SECTION:
    case H5_TAG_ASIDE:
    case H5_TAG_FOOTER:
    case H5_TAG_FIGURE:
    case H5_TAG_FIGCAPTION:
    case H5_TAG_H1:
    case H5_TAG_H2:
    case H5_TAG_H3:
    case H5_TAG_H4:
    case H5_TAG_H5:
    case H5_TAG_H6:
    case H5_TAG_P:
    case H5_TAG_DIV:
    case H5_TAG_UL:
    case H5_TAG_OL:
    case H5_TAG_LI:
    case H5_TAG_DL:
    case H5_TAG_DT:
    case H5_TAG_DD:
    case H5_TAG_TABLE:
    case H5_TAG_THEAD:
    case H5_TAG_TBODY:
    case H5_TAG_TFOOT:
    case H5_TAG_TR:
    case H5_TAG_TH:
    case H5_TAG_TD:
    case H5_TAG_FORM:
    case H5_TAG_PRE:
    case H5_TAG_BLOCKQUOTE:
    case H5_TAG_HR:
    case H5_TAG_DETAILS:
    case H5_TAG_SUMMARY:
    case H5_TAG_CENTER:
        return 1;
    }
    return 0;
}

static unsigned int h5_new_node(H5_DOC H5_FAR *doc, unsigned int parent,
                                unsigned char node_type, unsigned char tag)
{
    unsigned int idx;
    H5_NODE H5_FAR *n;
    H5_NODE H5_FAR *p;

    if (doc->node_count >= H5_MAX_NODES) {
        doc->nodes_truncated = 1;
        return H5_NONE;
    }
    idx = doc->node_count++;
    n = &doc->nodes[idx];
    n->parent = parent;
    n->first_child = H5_NONE;
    n->last_child = H5_NONE;
    n->next_sib = H5_NONE;
    n->text_off = 0U;
    n->text_len = 0U;
    n->first_attr = doc->attr_count;
    n->attr_count = 0;
    n->tag = tag;
    n->node_type = node_type;
    n->flags = 0;

    if (parent != H5_NONE && parent < doc->node_count) {
        p = &doc->nodes[parent];
        if (p->first_child == H5_NONE) {
            p->first_child = idx;
            p->last_child = idx;
        } else {
            doc->nodes[p->last_child].next_sib = idx;
            p->last_child = idx;
        }
    }
    return idx;
}

static void h5_add_attr(H5_DOC H5_FAR *doc, unsigned int node_idx,
                        unsigned char key, const char H5_FAR *val)
{
    unsigned int len;
    unsigned int off;
    unsigned int i;
    H5_NODE H5_FAR *n;
    H5_ATTR H5_FAR *a;

    if (node_idx == H5_NONE || node_idx >= doc->node_count) return;
    if (key == 0) return;
    if (doc->attr_count >= H5_MAX_ATTRS) return;
    len = 0U;
    while (val[len] && len < 480U) len++;
    if (doc->attr_pool_used + len + 1U > H5_ATTR_POOL_CAP) return;

    off = doc->attr_pool_used;
    for (i = 0U; i < len; i++) {
        doc->attr_pool[off + i] = val[i];
    }
    doc->attr_pool[off + len] = '\0';
    doc->attr_pool_used += len + 1U;

    a = &doc->attrs[doc->attr_count++];
    a->val_off = off;
    a->val_len = len;
    a->key = key;
    a->pad = 0;

    n = &doc->nodes[node_idx];
    n->attr_count++;
    if (key == H5_ATTR_ID) n->flags |= H5_FLAG_HAS_ID;
    else if (key == H5_ATTR_CLASS) n->flags |= H5_FLAG_HAS_CLS;
    else if (key == H5_ATTR_STYLE) n->flags |= H5_FLAG_HAS_STYLE;
}

static void h5_css_append_ch(H5_DOC H5_FAR *doc, char c)
{
    if (doc->css_used + 1U >= H5_CSS_CAP) {
        doc->css_truncated = 1;
        return;
    }
    doc->css[doc->css_used++] = c;
    doc->css[doc->css_used] = '\0';
}

static int h5_skip_ws_parent(unsigned char tag)
{
    return (tag == H5_TAG_HTML || tag == H5_TAG_HEAD || tag == H5_TAG_TABLE ||
            tag == H5_TAG_THEAD || tag == H5_TAG_TBODY || tag == H5_TAG_TFOOT ||
            tag == H5_TAG_TR || tag == H5_TAG_UL || tag == H5_TAG_OL ||
            tag == H5_TAG_SELECT || tag == H5_TAG_DL);
}

static void h5_push_text_char(H5_DOC H5_FAR *doc, H5_PARSER *ps, char ch)
{
    unsigned int parent;
    unsigned char ptag;
    H5_NODE H5_FAR *tn;

    if (ps->in_title) {
        if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
        if (ch == ' ' && (ps->title_len == 0 || doc->title[ps->title_len - 1] == ' ')) return;
        if (ps->title_len < (int)sizeof(doc->title) - 1) {
            doc->title[ps->title_len++] = ch;
            doc->title[ps->title_len] = '\0';
        }
        return;
    }
    if (ps->in_head) return;

    parent = (ps->sp > 0) ? ps->stack[ps->sp - 1] : 0U;
    ptag = doc->nodes[parent].tag;
    if (ps->pre_depth == 0) {
        if (h5_is_space(ch)) {
            if (h5_skip_ws_parent(ptag)) return;
            if (ps->pending_text_node == H5_NONE) {
                /* Wait until non-ws or emit single space if previous sibling was inline */
                if (ps->last_was_space) return;
                ch = ' ';
                ps->last_was_space = 1;
            } else {
                if (ps->last_was_space) return;
                ch = ' ';
                ps->last_was_space = 1;
            }
        } else {
            ps->last_was_space = 0;
            doc->visible_chars++;
        }
    } else {
        if (ch == '\r') return;
        if (ch != '\n' && ch != ' ') doc->visible_chars++;
    }

    if (ps->pending_text_node == H5_NONE) {
        if (ch == ' ' && ps->pre_depth == 0 && doc->nodes[parent].last_child == H5_NONE &&
            h5_is_block_tag(ptag)) {
            return; /* ignore leading space inside block element */
        }
        if (doc->text_used + 2U >= H5_TEXT_CAP) return;
        ps->pending_text_node = h5_new_node(doc, parent, H5_NODE_TEXT, 0);
        if (ps->pending_text_node == H5_NONE) return;
        tn = &doc->nodes[ps->pending_text_node];
        tn->text_off = doc->text_used;
        tn->text_len = 0U;
        if (ps->pre_depth > 0) tn->flags |= H5_FLAG_PRE;
    }

    if (doc->text_used + 2U >= H5_TEXT_CAP) return;
    tn = &doc->nodes[ps->pending_text_node];
    doc->text[doc->text_used++] = ch;
    doc->text[doc->text_used] = '\0';
    tn->text_len++;
}

static void h5_flush_text(H5_DOC H5_FAR *doc, H5_PARSER *ps)
{
    H5_NODE H5_FAR *tn;
    if (ps->pending_text_node == H5_NONE) return;
    tn = &doc->nodes[ps->pending_text_node];
    if (tn->text_len == 0U) {
        ps->pending_text_node = H5_NONE;
        return;
    }
    ps->pending_text_node = H5_NONE;
    (void)doc;
}

static unsigned char h5_top_tag(const H5_DOC H5_FAR *doc, const H5_PARSER *ps)
{
    if (ps->sp <= 0) return 0;
    return doc->nodes[ps->stack[ps->sp - 1]].tag;
}

static void h5_pop_tag(H5_DOC H5_FAR *doc, H5_PARSER *ps, unsigned char tag)
{
    int i;
    int found;

    found = -1;
    for (i = ps->sp - 1; i >= 1; i--) {
        unsigned char t;
        t = doc->nodes[ps->stack[i]].tag;
        if (t == tag) {
            found = i;
            break;
        }
        /* Don't climb out of table or body when closing inline/cell tags */
        if ((tag == H5_TAG_TD || tag == H5_TAG_TH || tag == H5_TAG_TR) && t == H5_TAG_TABLE) break;
        if (tag == H5_TAG_LI && (t == H5_TAG_UL || t == H5_TAG_OL)) break;
    }
    if (found >= 1) {
        while (ps->sp > found) {
            unsigned char popped;
            ps->sp--;
            popped = doc->nodes[ps->stack[ps->sp]].tag;
            if (popped == H5_TAG_PRE && ps->pre_depth > 0) ps->pre_depth--;
            if (popped == H5_TAG_HEAD) ps->in_head = 0;
        }
    }
}

static void h5_autoclose_for(H5_DOC H5_FAR *doc, H5_PARSER *ps, unsigned char tag)
{
    unsigned char top;
    top = h5_top_tag(doc, ps);
    if (top == H5_TAG_P && (tag == H5_TAG_P || tag == H5_TAG_DIV ||
        (tag >= H5_TAG_H1 && tag <= H5_TAG_H6) ||
        tag == H5_TAG_HEADER || tag == H5_TAG_NAV || tag == H5_TAG_MAIN ||
        tag == H5_TAG_SECTION || tag == H5_TAG_ARTICLE || tag == H5_TAG_ASIDE ||
        tag == H5_TAG_FOOTER || tag == H5_TAG_UL || tag == H5_TAG_OL ||
        tag == H5_TAG_TABLE || tag == H5_TAG_FORM || tag == H5_TAG_PRE ||
        tag == H5_TAG_BLOCKQUOTE || tag == H5_TAG_HR || tag == H5_TAG_FIGURE ||
        tag == H5_TAG_DETAILS)) {
        ps->sp--;
    } else if (tag == H5_TAG_LI && top == H5_TAG_LI) {
        ps->sp--;
    } else if ((tag == H5_TAG_DT || tag == H5_TAG_DD) &&
               (top == H5_TAG_DT || top == H5_TAG_DD)) {
        ps->sp--;
    } else if ((tag == H5_TAG_TD || tag == H5_TAG_TH) &&
               (top == H5_TAG_TD || top == H5_TAG_TH)) {
        ps->sp--;
    } else if (tag == H5_TAG_TR) {
        top = h5_top_tag(doc, ps);
        if (top == H5_TAG_TD || top == H5_TAG_TH) ps->sp--;
        if (h5_top_tag(doc, ps) == H5_TAG_TR) ps->sp--;
    } else if (tag == H5_TAG_THEAD || tag == H5_TAG_TBODY || tag == H5_TAG_TFOOT) {
        top = h5_top_tag(doc, ps);
        if (top == H5_TAG_TD || top == H5_TAG_TH) ps->sp--;
        if (h5_top_tag(doc, ps) == H5_TAG_TR) ps->sp--;
        top = h5_top_tag(doc, ps);
        if (top == H5_TAG_THEAD || top == H5_TAG_TBODY || top == H5_TAG_TFOOT) ps->sp--;
    } else if (tag == H5_TAG_OPTION && top == H5_TAG_OPTION) {
        ps->sp--;
    }
}

static void h5_handle_tag(H5_DOC H5_FAR *doc, H5_PARSER *ps,
                          const char H5_FAR *raw, int raw_len)
{
    int p;
    int is_close;
    int self_close;
    char tname[24];
    int tnlen;
    unsigned char tag;
    unsigned int node_idx;
    unsigned int parent;
    char aname[28];
    int anlen;
    char aval[480];
    int avlen;
    char quote;
    int is_meta_desc;
    char meta_content[256];
    unsigned char akey;

    p = 0;
    while (p < raw_len && h5_is_space(raw[p])) p++;
    if (p >= raw_len) return;

    /* DOCTYPE / declarations */
    if (raw[p] == '!') {
        if (h5_ci_starts(raw + p, "!doctype")) {
            doc->has_doctype = 1;
        }
        return;
    }
    if (raw[p] == '?') return;

    is_close = 0;
    if (raw[p] == '/') {
        is_close = 1;
        p++;
        while (p < raw_len && h5_is_space(raw[p])) p++;
    }

    tnlen = 0;
    while (p < raw_len && !h5_is_space(raw[p]) && raw[p] != '/' && raw[p] != '>') {
        if (tnlen < (int)sizeof(tname) - 1) {
            tname[tnlen++] = h5_lower(raw[p]);
        }
        p++;
    }
    tname[tnlen] = '\0';
    if (tnlen == 0) return;

    tag = h5_lookup_tag(tname);
    if (tag == H5_TAG_HTML || tag == H5_TAG_BODY) {
        doc->has_html_tag = 1;
    }

    /* Raw-text skip triggers */
    if (!is_close) {
        if (tag == H5_TAG_SCRIPT)   { h5_flush_text(doc, ps); ps->raw_mode = H5_RAW_SCRIPT; return; }
        if (tag == H5_TAG_STYLE)    {
            h5_flush_text(doc, ps);
            if (doc->css_used > 0U) h5_css_append_ch(doc, '\n');
            doc->css_style_blocks++;
            ps->raw_mode = H5_RAW_STYLE;
            return;
        }
        if (tag == H5_TAG_SVG)      { h5_flush_text(doc, ps); ps->raw_mode = H5_RAW_SVG; ps->svg_depth = 1; return; }
        if (tag == H5_TAG_NOSCRIPT) { h5_flush_text(doc, ps); ps->raw_mode = H5_RAW_NOSCRIPT; return; }
        if (tag == H5_TAG_TEMPLATE) { h5_flush_text(doc, ps); ps->raw_mode = H5_RAW_TEMPLATE; return; }
    }

    if (tag == H5_TAG_TITLE) {
        h5_flush_text(doc, ps);
        if (!is_close) {
            ps->in_title = 1;
            if (ps->title_len == 0) doc->title[0] = '\0';
        } else {
            ps->in_title = 0;
            h5_trim(doc->title);
        }
        return;
    }

    if (tag == H5_TAG_HEAD) {
        h5_flush_text(doc, ps);
        ps->in_head = !is_close;
        return;
    }

    if (tag == H5_TAG_BODY && !is_close) {
        ps->in_head = 0;
        ps->saw_body_tag = 1;
    } else if (!is_close && ps->in_head &&
               (tag == H5_TAG_HEADER || tag == H5_TAG_NAV || tag == H5_TAG_MAIN ||
                tag == H5_TAG_DIV || tag == H5_TAG_H1 || tag == H5_TAG_H2 ||
                tag == H5_TAG_P || tag == H5_TAG_TABLE || tag == H5_TAG_SECTION)) {
        ps->in_head = 0;
        doc->has_html_tag = 1;
    }

    /* Check self-closing slash at end of tag */
    self_close = 0;
    {
        int ep;
        ep = raw_len - 1;
        while (ep >= p && h5_is_space(raw[ep])) ep--;
        if (ep >= p && raw[ep] == '/') self_close = 1;
    }

    if (is_close) {
        h5_flush_text(doc, ps);
        if (tag != H5_TAG_UNKNOWN) {
            h5_pop_tag(doc, ps, tag);
        }
        if (h5_is_block_tag(tag)) ps->last_was_space = 1;
        return;
    }

    /* Meta tag: extract description without bloating DOM */
    if (tag == H5_TAG_META) {
        is_meta_desc = 0;
        meta_content[0] = '\0';
        while (p < raw_len) {
            while (p < raw_len && (h5_is_space(raw[p]) || raw[p] == '/')) p++;
            anlen = 0;
            while (p < raw_len && !h5_is_space(raw[p]) && raw[p] != '=' && raw[p] != '/') {
                if (anlen < (int)sizeof(aname) - 1) aname[anlen++] = h5_lower(raw[p]);
                p++;
            }
            aname[anlen] = '\0';
            if (anlen == 0) break;
            while (p < raw_len && h5_is_space(raw[p])) p++;
            avlen = 0;
            if (p < raw_len && raw[p] == '=') {
                p++;
                while (p < raw_len && h5_is_space(raw[p])) p++;
                quote = 0;
                if (p < raw_len && (raw[p] == '"' || raw[p] == '\'')) quote = raw[p++];
                while (p < raw_len) {
                    if (quote) {
                        if (raw[p] == quote) { p++; break; }
                    } else if (h5_is_space(raw[p])) break;
                    if (avlen < (int)sizeof(aval) - 1) aval[avlen++] = raw[p];
                    p++;
                }
            }
            aval[avlen] = '\0';
            h5_decode_str_inplace(aval);
            if ((h5_ci_eq(aname, "name") || h5_ci_eq(aname, "property")) &&
                (h5_ci_eq(aval, "description") || h5_ci_eq(aval, "og:description"))) {
                is_meta_desc = 1;
            } else if (h5_ci_eq(aname, "content") && aval[0]) {
                int k;
                for (k = 0; aval[k] && k < (int)sizeof(meta_content) - 1; k++) {
                    meta_content[k] = aval[k];
                }
                meta_content[k] = '\0';
            }
        }
        if (is_meta_desc && meta_content[0] && !doc->meta_desc[0]) {
            int k;
            h5_trim(meta_content);
            for (k = 0; meta_content[k] && k < (int)sizeof(doc->meta_desc) - 1; k++) {
                doc->meta_desc[k] = meta_content[k];
            }
            doc->meta_desc[k] = '\0';
        }
        return;
    }

    if (ps->in_head || tag == H5_TAG_LINK) return;

    h5_flush_text(doc, ps);
    if (h5_is_block_tag(tag)) {
        ps->last_was_space = 1;
    }
    if (tag != H5_TAG_UNKNOWN) {
        h5_autoclose_for(doc, ps, tag);
    }

    parent = (ps->sp > 0) ? ps->stack[ps->sp - 1] : 0U;
    node_idx = h5_new_node(doc, parent, H5_NODE_ELEM, tag);
    if (node_idx == H5_NONE) return;

    /* Parse and store relevant attributes */
    while (p < raw_len) {
        while (p < raw_len && (h5_is_space(raw[p]) || raw[p] == '/')) p++;
        anlen = 0;
        while (p < raw_len && !h5_is_space(raw[p]) && raw[p] != '=' && raw[p] != '/') {
            if (anlen < (int)sizeof(aname) - 1) aname[anlen++] = h5_lower(raw[p]);
            p++;
        }
        aname[anlen] = '\0';
        if (anlen == 0) break;
        while (p < raw_len && h5_is_space(raw[p])) p++;
        avlen = 0;
        if (p < raw_len && raw[p] == '=') {
            p++;
            while (p < raw_len && h5_is_space(raw[p])) p++;
            quote = 0;
            if (p < raw_len && (raw[p] == '"' || raw[p] == '\'')) quote = raw[p++];
            while (p < raw_len) {
                if (quote) {
                    if (raw[p] == quote) { p++; break; }
                } else if (h5_is_space(raw[p])) break;
                if (avlen < (int)sizeof(aval) - 1) aval[avlen++] = raw[p];
                p++;
            }
        }
        aval[avlen] = '\0';
        akey = h5_lookup_attr(aname);
        if (akey != 0) {
            if (akey != H5_ATTR_STYLE && akey != H5_ATTR_HREF && akey != H5_ATTR_SRC) {
                h5_decode_str_inplace(aval);
            } else if (akey == H5_ATTR_HREF) {
                h5_decode_str_inplace(aval);
            }
            h5_add_attr(doc, node_idx, akey, aval);
        }
    }

    if (!self_close && !h5_is_void_tag(tag, tname)) {
        if (ps->sp < H5_STACK_MAX) {
            ps->stack[ps->sp++] = node_idx;
            if (tag == H5_TAG_PRE) ps->pre_depth++;
        }
    }
}

static int h5_raw_match_ci(H5_READ_BYTE_FN read_fn, unsigned long raw_len,
                           unsigned long pos, const char *lit)
{
    unsigned int i;
    for (i = 0U; lit[i]; i++) {
        if (pos + (unsigned long)i >= raw_len) return 0;
        if (h5_lower((char)read_fn(pos + (unsigned long)i)) != lit[i]) return 0;
    }
    return 1;
}

static int h5_raw_is_delim(H5_READ_BYTE_FN read_fn, unsigned long raw_len, unsigned long pos)
{
    unsigned char c;
    if (pos >= raw_len) return 1;
    c = read_fn(pos);
    return (c == '>' || c == '/' || h5_is_space((char)c));
}

int h5_parse(H5_DOC H5_FAR *doc, H5_READ_BYTE_FN read_fn, unsigned long raw_len)
{
    H5_PARSER ps;
    unsigned long i;
    unsigned char b;
    unsigned char b2;
    unsigned char b3;
    unsigned long cp;
    char tag_buf[768];
    int tlen;
    char ent[16];
    int el;
    char dec[16];
    int dl;
    int k;
    char q;

    if (h5_lock(doc) != 0) return -1;
    h5_reset(doc);
    memset(&ps, 0, sizeof(ps));
    ps.pending_text_node = H5_NONE;
    ps.last_was_space = 1;

    /* Node 0 = Document root */
    (void)h5_new_node(doc, H5_NONE, H5_NODE_DOC, 0);
    ps.stack[0] = 0U;
    ps.sp = 1;

    for (i = 0UL; i < raw_len; i++) {
        b = read_fn(i);

        if (ps.raw_mode == H5_RAW_COMMENT) {
            if (b == '-' && i + 2UL < raw_len &&
                read_fn(i + 1UL) == '-' && read_fn(i + 2UL) == '>') {
                ps.raw_mode = H5_RAW_NONE;
                i += 2UL;
            }
            continue;
        }
        if (ps.raw_mode == H5_RAW_SCRIPT) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</script") &&
                h5_raw_is_delim(read_fn, raw_len, i + 8UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                ps.raw_mode = H5_RAW_NONE;
            }
            continue;
        }
        if (ps.raw_mode == H5_RAW_STYLE) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</style") &&
                h5_raw_is_delim(read_fn, raw_len, i + 7UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                ps.raw_mode = H5_RAW_NONE;
            } else {
                h5_css_append_ch(doc, (char)b);
            }
            continue;
        }
        if (ps.raw_mode == H5_RAW_NOSCRIPT) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</noscript") &&
                h5_raw_is_delim(read_fn, raw_len, i + 10UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                ps.raw_mode = H5_RAW_NONE;
            }
            continue;
        }
        if (ps.raw_mode == H5_RAW_TEMPLATE) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</template") &&
                h5_raw_is_delim(read_fn, raw_len, i + 10UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                ps.raw_mode = H5_RAW_NONE;
            }
            continue;
        }
        if (ps.raw_mode == H5_RAW_SVG) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "<svg") &&
                h5_raw_is_delim(read_fn, raw_len, i + 4UL)) {
                ps.svg_depth++;
                i += 3UL;
            } else if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</svg") &&
                       h5_raw_is_delim(read_fn, raw_len, i + 5UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                ps.svg_depth--;
                if (ps.svg_depth <= 0) ps.raw_mode = H5_RAW_NONE;
            }
            continue;
        }

        if (b == '<') {
            if (h5_raw_match_ci(read_fn, raw_len, i, "<!--")) {
                ps.raw_mode = H5_RAW_COMMENT;
                i += 3UL;
                continue;
            }
            tlen = 0;
            q = 0;
            i++;
            while (i < raw_len) {
                b2 = read_fn(i);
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
            h5_handle_tag(doc, &ps, tag_buf, tlen);
            continue;
        }

        if (ps.in_head && !ps.in_title) continue;

        /* Entity decode */
        if (b == '&') {
            el = 0;
            while (i + 1UL + (unsigned long)el < raw_len && el < 14) {
                b2 = read_fn(i + 1UL + (unsigned long)el);
                if (b2 == ';') {
                    ent[el] = '\0';
                    dl = 0;
                    h5_decode_entity(ent, dec, &dl, (int)sizeof(dec));
                    for (k = 0; k < dl; k++) h5_push_text_char(doc, &ps, dec[k]);
                    i += (unsigned long)el + 1UL;
                    el = -1;
                    break;
                }
                if (b2 == ' ' || b2 == '<' || b2 == '&' || b2 == '\n') break;
                ent[el++] = (char)b2;
            }
            if (el == -1) continue;
        }

        /* UTF-8 decode */
        if (b >= 0xC2 && b <= 0xDF && i + 1UL < raw_len) {
            b2 = read_fn(i + 1UL);
            if ((b2 & 0xC0) == 0x80) {
                cp = (((unsigned long)(b & 0x1F)) << 6) | (unsigned long)(b2 & 0x3F);
                dl = 0;
                h5_map_codepoint(cp, dec, &dl, (int)sizeof(dec));
                for (k = 0; k < dl; k++) h5_push_text_char(doc, &ps, dec[k]);
                i += 1UL;
                continue;
            }
        } else if (b >= 0xE0 && b <= 0xEF && i + 2UL < raw_len) {
            b2 = read_fn(i + 1UL);
            b3 = read_fn(i + 2UL);
            if ((b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
                cp = (((unsigned long)(b & 0x0F)) << 12) |
                     (((unsigned long)(b2 & 0x3F)) << 6) |
                     (unsigned long)(b3 & 0x3F);
                dl = 0;
                h5_map_codepoint(cp, dec, &dl, (int)sizeof(dec));
                for (k = 0; k < dl; k++) h5_push_text_char(doc, &ps, dec[k]);
                i += 2UL;
                continue;
            }
        } else if (b >= 0xF0 && b <= 0xF7 && i + 3UL < raw_len) {
            i += 3UL;
            continue;
        } else if (b >= 0x80) {
            continue;
        }

        h5_push_text_char(doc, &ps, (char)b);
    }

    h5_flush_text(doc, &ps);
    h5_trim(doc->title);
    h5_unlock(doc);
    return 0;
}

static int h5_js_type_ok(const char *tval)
{
    if (!tval || !tval[0]) return 1;
    if (h5_ci_eq(tval, "text/javascript")) return 1;
    if (h5_ci_eq(tval, "application/javascript")) return 1;
    if (h5_ci_eq(tval, "text/ecmascript")) return 1;
    if (h5_ci_eq(tval, "application/ecmascript")) return 1;
    if (h5_ci_eq(tval, "module")) return 1;
    return 0;
}

static void h5_js_append_ch(char H5_FAR *out, unsigned int *used, unsigned int cap, char c)
{
    if (!out || cap == 0U) return;
    if (*used + 1U >= cap) return;
    out[*used] = c;
    (*used)++;
    out[*used] = '\0';
}

unsigned int h5_extract_scripts(H5_READ_BYTE_FN read_fn, unsigned long raw_len,
                                char H5_FAR *out_js, unsigned int max_js,
                                int H5_FAR *out_count)
{
    unsigned long i;
    unsigned char b;
    unsigned char b2;
    char tname[24];
    char aname[28];
    char aval[96];
    int tnlen;
    int anlen;
    int avlen;
    int is_close;
    int self_close;
    int has_src;
    int type_ok;
    int raw_mode;
    int skip_script;
    int svg_depth;
    int count;
    unsigned int used;
    char q;
    unsigned char tag;

    if (out_count) *out_count = 0;
    if (!read_fn || !out_js || max_js < 2U) return 0U;
    out_js[0] = '\0';

    used = 0U;
    count = 0;
    raw_mode = H5_RAW_NONE;
    skip_script = 0;
    svg_depth = 0;

    for (i = 0UL; i < raw_len; i++) {
        b = read_fn(i);

        if (raw_mode == H5_RAW_COMMENT) {
            if (b == '-' && i + 2UL < raw_len &&
                read_fn(i + 1UL) == '-' && read_fn(i + 2UL) == '>') {
                raw_mode = H5_RAW_NONE;
                i += 2UL;
            }
            continue;
        }
        if (raw_mode == H5_RAW_SCRIPT) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</script") &&
                h5_raw_is_delim(read_fn, raw_len, i + 8UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                raw_mode = H5_RAW_NONE;
                skip_script = 0;
            } else if (!skip_script) {
                h5_js_append_ch(out_js, &used, max_js, (char)b);
            }
            continue;
        }
        if (raw_mode == H5_RAW_STYLE) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</style") &&
                h5_raw_is_delim(read_fn, raw_len, i + 7UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                raw_mode = H5_RAW_NONE;
            }
            continue;
        }
        if (raw_mode == H5_RAW_NOSCRIPT) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</noscript") &&
                h5_raw_is_delim(read_fn, raw_len, i + 10UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                raw_mode = H5_RAW_NONE;
            }
            continue;
        }
        if (raw_mode == H5_RAW_TEMPLATE) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</template") &&
                h5_raw_is_delim(read_fn, raw_len, i + 10UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                raw_mode = H5_RAW_NONE;
            }
            continue;
        }
        if (raw_mode == H5_RAW_SVG) {
            if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "<svg") &&
                h5_raw_is_delim(read_fn, raw_len, i + 4UL)) {
                svg_depth++;
                i += 3UL;
            } else if (b == '<' && h5_raw_match_ci(read_fn, raw_len, i, "</svg") &&
                       h5_raw_is_delim(read_fn, raw_len, i + 5UL)) {
                while (i < raw_len && read_fn(i) != '>') i++;
                svg_depth--;
                if (svg_depth <= 0) raw_mode = H5_RAW_NONE;
            }
            continue;
        }

        if (b != '<') continue;
        if (h5_raw_match_ci(read_fn, raw_len, i, "<!--")) {
            raw_mode = H5_RAW_COMMENT;
            i += 3UL;
            continue;
        }

        i++;
        while (i < raw_len && h5_is_space((char)read_fn(i))) i++;
        if (i >= raw_len) break;
        b2 = read_fn(i);
        if (b2 == '!' || b2 == '?') {
            while (i < raw_len && read_fn(i) != '>') i++;
            continue;
        }
        is_close = 0;
        if (b2 == '/') {
            is_close = 1;
            i++;
            while (i < raw_len && h5_is_space((char)read_fn(i))) i++;
        }

        tnlen = 0;
        while (i < raw_len) {
            b2 = read_fn(i);
            if (h5_is_space((char)b2) || b2 == '/' || b2 == '>') break;
            if (tnlen < (int)sizeof(tname) - 1) tname[tnlen++] = h5_lower((char)b2);
            i++;
        }
        tname[tnlen] = '\0';
        tag = h5_lookup_tag(tname);

        if (is_close) {
            while (i < raw_len && read_fn(i) != '>') i++;
            continue;
        }

        if (tag == H5_TAG_STYLE || tag == H5_TAG_NOSCRIPT ||
            tag == H5_TAG_TEMPLATE || tag == H5_TAG_SVG) {
            q = 0;
            while (i < raw_len) {
                b2 = read_fn(i);
                if (q) { if ((char)b2 == q) q = 0; }
                else if (b2 == '"' || b2 == '\'') q = (char)b2;
                else if (b2 == '>') break;
                i++;
            }
            if (tag == H5_TAG_STYLE) raw_mode = H5_RAW_STYLE;
            else if (tag == H5_TAG_NOSCRIPT) raw_mode = H5_RAW_NOSCRIPT;
            else if (tag == H5_TAG_TEMPLATE) raw_mode = H5_RAW_TEMPLATE;
            else { raw_mode = H5_RAW_SVG; svg_depth = 1; }
            continue;
        }

        if (tag != H5_TAG_SCRIPT) {
            q = 0;
            while (i < raw_len) {
                b2 = read_fn(i);
                if (q) { if ((char)b2 == q) q = 0; }
                else if (b2 == '"' || b2 == '\'') q = (char)b2;
                else if (b2 == '>') break;
                i++;
            }
            continue;
        }

        /* Parse <script> attributes for src / type / self-close */
        has_src = 0;
        type_ok = 1;
        self_close = 0;
        while (i < raw_len) {
            while (i < raw_len && h5_is_space((char)read_fn(i))) i++;
            if (i >= raw_len) break;
            b2 = read_fn(i);
            if (b2 == '>') break;
            if (b2 == '/') {
                self_close = 1;
                i++;
                continue;
            }
            self_close = 0;
            anlen = 0;
            while (i < raw_len) {
                b2 = read_fn(i);
                if (h5_is_space((char)b2) || b2 == '=' || b2 == '/' || b2 == '>') break;
                if (anlen < (int)sizeof(aname) - 1) aname[anlen++] = h5_lower((char)b2);
                i++;
            }
            aname[anlen] = '\0';
            while (i < raw_len && h5_is_space((char)read_fn(i))) i++;
            avlen = 0;
            if (i < raw_len && read_fn(i) == '=') {
                i++;
                while (i < raw_len && h5_is_space((char)read_fn(i))) i++;
                q = 0;
                if (i < raw_len && (read_fn(i) == '"' || read_fn(i) == '\'')) {
                    q = (char)read_fn(i++);
                }
                while (i < raw_len) {
                    b2 = read_fn(i);
                    if (q) {
                        if ((char)b2 == q) { i++; break; }
                    } else if (h5_is_space((char)b2) || b2 == '>') {
                        break;
                    }
                    if (avlen < (int)sizeof(aval) - 1) aval[avlen++] = (char)b2;
                    i++;
                }
            }
            aval[avlen] = '\0';
            if (h5_ci_eq(aname, "src")) has_src = 1;
            else if (h5_ci_eq(aname, "type")) type_ok = h5_js_type_ok(aval);
        }

        if (!self_close) {
            raw_mode = H5_RAW_SCRIPT;
            skip_script = (has_src || !type_ok);
            if (!skip_script) {
                if (count > 0) {
                    h5_js_append_ch(out_js, &used, max_js, '\n');
                    h5_js_append_ch(out_js, &used, max_js, ';');
                    h5_js_append_ch(out_js, &used, max_js, '\n');
                }
                count++;
            }
        }
    }

    if (out_count) *out_count = count;
    return used;
}
