/*
 * js92dom.c - Live DOM + CSSOM + Events + Timer bridge between JS92
 *             and HTML5_92 / CSS92 for 16-bit Windows 3.1 (MSC 6.0 -AM)
 *             and host ANSI C89 testing.
 *
 * All tables live in far GlobalAlloc blocks (< 64 KB each).
 * Mutations update H5_DOC directly (so css_compute_styles + css_layout
 * reflect them automatically) AND record entries in compact far override
 * tables queried by j9dom_style_override / j9dom_text_override.
 */

#include "js92dom.h"

/* ---------- Far memory allocators ---------- */

#if defined(_MSC_VER) && defined(M_I86)
static HGLOBAL jd_alloc(unsigned long sz)
{
    return GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sz);
}
static void J9_FAR *jd_glock(HGLOBAL h)
{
    return h ? (void J9_FAR *)GlobalLock(h) : 0;
}
static void jd_gunlock(HGLOBAL h)
{
    if (h) GlobalUnlock(h);
}
static void jd_gfree(HGLOBAL h)
{
    if (h) GlobalFree(h);
}
#else
static HGLOBAL jd_alloc(unsigned long sz)
{
    return calloc(1U, (size_t)sz);
}
static void J9_FAR *jd_glock(HGLOBAL h)
{
    return (void J9_FAR *)h;
}
static void jd_gunlock(HGLOBAL h)
{
    (void)h;
}
static void jd_gfree(HGLOBAL h)
{
    if (h) free(h);
}
#endif

/* ---------- Far string / memory helpers (-AM safe) ---------- */

static void jd_fmemset(void J9_FAR *dst, int val, unsigned long n)
{
    unsigned char J9_FAR *p;
    unsigned long i;
    p = (unsigned char J9_FAR *)dst;
    for (i = 0UL; i < n; i++) p[i] = (unsigned char)val;
}

static unsigned int jd_fstrlen(const char J9_FAR *s)
{
    unsigned int n;
    n = 0U;
    if (!s) return 0U;
    while (s[n]) n++;
    return n;
}

static void jd_fstrcpy(char J9_FAR *dst, int dst_max, const char J9_FAR *src)
{
    int i;
    if (!dst || dst_max <= 0) return;
    i = 0;
    if (src) {
        while (src[i] && i < dst_max - 1) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void jd_fstrncpy(char J9_FAR *dst, int dst_max,
                        const char J9_FAR *src, int n)
{
    int i;
    if (!dst || dst_max <= 0) return;
    i = 0;
    if (src) {
        while (i < n && src[i] && i < dst_max - 1) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static char jd_lower(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static int jd_is_space(char c)
{
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f');
}

static int jd_ci_eq(const char J9_FAR *a, const char J9_FAR *b)
{
    int i;
    if (!a || !b) return 0;
    for (i = 0; a[i] || b[i]; i++) {
        if (jd_lower(a[i]) != jd_lower(b[i])) return 0;
    }
    return 1;
}

static int jd_ci_eq_n(const char J9_FAR *a, const char J9_FAR *b, int n)
{
    int i;
    if (!a || !b) return 0;
    for (i = 0; i < n; i++) {
        if (jd_lower(a[i]) != jd_lower(b[i])) return 0;
    }
    return 1;
}

static int jd_ci_starts(const char J9_FAR *s, const char J9_FAR *pref)
{
    int i;
    if (!s || !pref) return 0;
    for (i = 0; pref[i]; i++) {
        if (!s[i] || jd_lower(s[i]) != jd_lower(pref[i])) return 0;
    }
    return 1;
}

static void jd_trim(char J9_FAR *s)
{
    int len;
    int start;
    int i;
    if (!s) return;
    len = (int)jd_fstrlen(s);
    while (len > 0 && jd_is_space(s[len - 1])) s[--len] = '\0';
    start = 0;
    while (s[start] && jd_is_space(s[start])) start++;
    if (start > 0) {
        for (i = 0; s[start + i]; i++) s[i] = s[start + i];
        s[i] = '\0';
    }
}

/* ---------- Table lock / unlock helpers ---------- */

static int jd_lock(J9DOM_CTX J9_FAR *d)
{
    if (!d || !d->allocated) return 0;
    if (d->lock_depth == 0) {
        d->listeners = (J9DOM_LISTENER J9_FAR *)jd_glock(d->h_listeners);
        d->timers    = (J9DOM_TIMER J9_FAR *)jd_glock(d->h_timers);
        d->style_ov  = (J9DOM_STYLE_OV J9_FAR *)jd_glock(d->h_style_ov);
        d->text_ov   = (J9DOM_TEXT_OV J9_FAR *)jd_glock(d->h_text_ov);
        d->wrappers  = (J9DOM_WRAPPER J9_FAR *)jd_glock(d->h_wrappers);
        if (!d->listeners || !d->timers || !d->style_ov ||
            !d->text_ov || !d->wrappers) {
            jd_gunlock(d->h_listeners);
            jd_gunlock(d->h_timers);
            jd_gunlock(d->h_style_ov);
            jd_gunlock(d->h_text_ov);
            jd_gunlock(d->h_wrappers);
            d->listeners = 0;
            d->timers    = 0;
            d->style_ov  = 0;
            d->text_ov   = 0;
            d->wrappers  = 0;
            return 0;
        }
    }
    d->lock_depth++;
    return 1;
}

static void jd_unlock(J9DOM_CTX J9_FAR *d)
{
    if (!d || d->lock_depth <= 0) return;
    d->lock_depth--;
    if (d->lock_depth == 0) {
        jd_gunlock(d->h_listeners);
        jd_gunlock(d->h_timers);
        jd_gunlock(d->h_style_ov);
        jd_gunlock(d->h_text_ov);
        jd_gunlock(d->h_wrappers);
        d->listeners = 0;
        d->timers    = 0;
        d->style_ov  = 0;
        d->text_ov   = 0;
        d->wrappers  = 0;
    }
}

static int jd_ensure_alloc(J9DOM_CTX J9_FAR *d)
{
    if (d->allocated) return 1;
    d->h_listeners = jd_alloc((unsigned long)J9DOM_MAX_LISTENERS * sizeof(J9DOM_LISTENER));
    d->h_timers    = jd_alloc((unsigned long)J9DOM_MAX_TIMERS * sizeof(J9DOM_TIMER));
    d->h_style_ov  = jd_alloc((unsigned long)J9DOM_MAX_STYLE_OV * sizeof(J9DOM_STYLE_OV));
    d->h_text_ov   = jd_alloc((unsigned long)J9DOM_MAX_TEXT_OV * sizeof(J9DOM_TEXT_OV));
    d->h_wrappers  = jd_alloc((unsigned long)J9DOM_MAX_WRAPPERS * sizeof(J9DOM_WRAPPER));
    if (!d->h_listeners || !d->h_timers || !d->h_style_ov ||
        !d->h_text_ov || !d->h_wrappers) {
        j9dom_free(d);
        return 0;
    }
    d->allocated = 1;
    return 1;
}

static void jd_mark_dirty(J9DOM_CTX J9_FAR *d)
{
    if (!d) return;
    d->dirty_flag = 1;
    if (d->dirty_fn) {
        d->dirty_fn(d->user);
    }
}

/* ---------- Tag name lookup ---------- */

static void jd_tag_name(unsigned char tag, char J9_FAR *out, int out_max)
{
    static const char *names[] = {
        "UNKNOWN", "HTML", "HEAD", "TITLE", "META", "LINK", "STYLE", "BODY",
        "HEADER", "NAV", "MAIN", "ARTICLE", "SECTION", "ASIDE", "FOOTER",
        "FIGURE", "FIGCAPTION", "H1", "H2", "H3", "H4", "H5", "H6", "P",
        "DIV", "SPAN", "A", "UL", "OL", "LI", "DL", "DT", "DD", "TABLE",
        "THEAD", "TBODY", "TFOOT", "TR", "TH", "TD", "FORM", "INPUT",
        "BUTTON", "TEXTAREA", "SELECT", "OPTION", "LABEL", "CODE", "KBD",
        "SAMP", "TT", "PRE", "BLOCKQUOTE", "HR", "BR", "IMG", "STRONG",
        "B", "EM", "I", "U", "SMALL", "MARK", "SUB", "SUP", "DETAILS",
        "SUMMARY", "CENTER", "SCRIPT", "TEMPLATE", "SVG", "NOSCRIPT"
    };
    if ((int)tag >= 0 && (int)tag < H5_TAG_COUNT) {
        jd_fstrcpy(out, out_max, names[(int)tag]);
    } else {
        jd_fstrcpy(out, out_max, "DIV");
    }
}

static unsigned char jd_attr_key(const char J9_FAR *name)
{
    if (!name || !name[0]) return 0;
    if (jd_ci_eq(name, "id")) return H5_ATTR_ID;
    if (jd_ci_eq(name, "class") || jd_ci_eq(name, "className")) return H5_ATTR_CLASS;
    if (jd_ci_eq(name, "style")) return H5_ATTR_STYLE;
    if (jd_ci_eq(name, "href")) return H5_ATTR_HREF;
    if (jd_ci_eq(name, "src")) return H5_ATTR_SRC;
    if (jd_ci_eq(name, "alt")) return H5_ATTR_ALT;
    if (jd_ci_eq(name, "type")) return H5_ATTR_TYPE;
    if (jd_ci_eq(name, "placeholder")) return H5_ATTR_PLACEHOLDER;
    if (jd_ci_eq(name, "value")) return H5_ATTR_VALUE;
    if (jd_ci_eq(name, "aria-label")) return H5_ATTR_ARIA_LABEL;
    if (jd_ci_eq(name, "title")) return H5_ATTR_TITLE;
    if (jd_ci_eq(name, "colspan")) return H5_ATTR_COLSPAN;
    if (jd_ci_eq(name, "width")) return H5_ATTR_WIDTH;
    if (jd_ci_eq(name, "height")) return H5_ATTR_HEIGHT;
    if (jd_ci_eq(name, "hidden")) return H5_ATTR_HIDDEN;
    if (jd_ci_starts(name, "data-")) return H5_ATTR_DATA;
    return 0;
}

/* ---------- H5_DOC mutation helpers (safe far-pool reuse) ---------- */

static void jd_doc_set_flag_for_attr(H5_NODE H5_FAR *n, unsigned char key,
                                     int non_empty)
{
    unsigned char f;
    f = 0;
    if (key == H5_ATTR_ID) f = H5_FLAG_HAS_ID;
    else if (key == H5_ATTR_CLASS) f = H5_FLAG_HAS_CLS;
    else if (key == H5_ATTR_STYLE) f = H5_FLAG_HAS_STYLE;
    if (!f) return;
    if (non_empty) n->flags |= f;
    else n->flags &= (unsigned char)(~f);
}

static int jd_doc_set_attr(H5_DOC H5_FAR *doc, unsigned int node_idx,
                           unsigned char key, const char J9_FAR *val,
                           unsigned int reserve_pad)
{
    H5_NODE H5_FAR *n;
    H5_ATTR H5_FAR *a;
    unsigned int i;
    unsigned int end_a;
    unsigned int len;
    unsigned int alloc_len;
    unsigned int off;
    unsigned int new_first;

    if (!doc || !doc->nodes || !doc->attrs || !doc->attr_pool) return 0;
    if (node_idx >= doc->node_count || key == 0) return 0;
    if (!val) val = "";

    len = jd_fstrlen(val);
    if (len > 480U) len = 480U;
    alloc_len = len;
    if (reserve_pad > alloc_len && reserve_pad <= 240U) {
        alloc_len = reserve_pad;
    }

    n = &doc->nodes[node_idx];
    end_a = n->first_attr + (unsigned int)n->attr_count;

    /* Update existing attribute slot */
    for (i = n->first_attr; i < end_a; i++) {
        a = &doc->attrs[i];
        if (a->key == key) {
            if (len <= a->val_len) {
                /* Reuse existing pool slice in place (0 extra bytes!) */
                unsigned int k;
                for (k = 0U; k < len; k++) {
                    doc->attr_pool[a->val_off + k] = val[k];
                }
                if (key == H5_ATTR_STYLE) {
                    /* Keep trailing CSS whitespace inside reserved slot */
                    for (k = len; k < a->val_len; k++) {
                        doc->attr_pool[a->val_off + k] = ' ';
                    }
                    doc->attr_pool[a->val_off + a->val_len] = '\0';
                } else {
                    doc->attr_pool[a->val_off + len] = '\0';
                    a->val_len = len;
                }
                jd_doc_set_flag_for_attr(n, key, len > 0U);
                return 1;
            }
            if (doc->attr_pool_used + alloc_len + 1U > H5_ATTR_POOL_CAP) {
                /* Fall back to tight fit without padding */
                alloc_len = len;
                if (doc->attr_pool_used + alloc_len + 1U > H5_ATTR_POOL_CAP) {
                    return 0;
                }
            }
            off = doc->attr_pool_used;
            for (i = 0U; i < len; i++) {
                doc->attr_pool[off + i] = val[i];
            }
            if (key == H5_ATTR_STYLE && alloc_len > len) {
                for (i = len; i < alloc_len; i++) {
                    doc->attr_pool[off + i] = ' ';
                }
            }
            doc->attr_pool[off + alloc_len] = '\0';
            doc->attr_pool_used += alloc_len + 1U;
            a->val_off = off;
            a->val_len = (key == H5_ATTR_STYLE) ? alloc_len : len;
            jd_doc_set_flag_for_attr(n, key, len > 0U);
            return 1;
        }
    }

    /* Attribute does not exist yet: append (relocating node's attr run if needed) */
    if (doc->attr_count + (unsigned int)n->attr_count + 1U > H5_MAX_ATTRS) {
        return 0;
    }
    if (doc->attr_pool_used + alloc_len + 1U > H5_ATTR_POOL_CAP) {
        alloc_len = len;
        if (doc->attr_pool_used + alloc_len + 1U > H5_ATTR_POOL_CAP) {
            return 0;
        }
    }

    off = doc->attr_pool_used;
    for (i = 0U; i < len; i++) {
        doc->attr_pool[off + i] = val[i];
    }
    if (key == H5_ATTR_STYLE && alloc_len > len) {
        for (i = len; i < alloc_len; i++) {
            doc->attr_pool[off + i] = ' ';
        }
    }
    doc->attr_pool[off + alloc_len] = '\0';
    doc->attr_pool_used += alloc_len + 1U;

    if (n->attr_count > 0 && (n->first_attr + (unsigned int)n->attr_count) != doc->attr_count) {
        new_first = doc->attr_count;
        for (i = 0U; i < (unsigned int)n->attr_count; i++) {
            doc->attrs[new_first + i] = doc->attrs[n->first_attr + i];
        }
        doc->attr_count += (unsigned int)n->attr_count;
        n->first_attr = new_first;
    } else if (n->attr_count == 0) {
        n->first_attr = doc->attr_count;
    }

    a = &doc->attrs[doc->attr_count++];
    a->val_off = off;
    a->val_len = (key == H5_ATTR_STYLE) ? alloc_len : len;
    a->key = key;
    a->pad = 0;
    n->attr_count++;
    jd_doc_set_flag_for_attr(n, key, len > 0U);
    return 1;
}

static int jd_doc_alloc_text(H5_DOC H5_FAR *doc, const char J9_FAR *s,
                             unsigned int J9_FAR *out_off,
                             unsigned int J9_FAR *out_len)
{
    unsigned int len;
    unsigned int i;
    unsigned int off;

    if (!doc || !doc->text) return 0;
    if (!s) s = "";
    len = jd_fstrlen(s);
    if (doc->text_used + len + 1U > H5_TEXT_CAP) {
        if (doc->text_used + 1U >= H5_TEXT_CAP) return 0;
        len = H5_TEXT_CAP - doc->text_used - 1U;
    }
    off = doc->text_used;
    for (i = 0U; i < len; i++) doc->text[off + i] = s[i];
    doc->text[off + len] = '\0';
    doc->text_used += len + 1U;
    *out_off = off;
    *out_len = len;
    return 1;
}

static void jd_doc_collect_text(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                                char J9_FAR *out, int *olen, int omax)
{
    const H5_NODE H5_FAR *n;
    unsigned int ch;
    unsigned int i;

    if (!doc || !doc->nodes || node_idx >= doc->node_count) return;
    n = &doc->nodes[node_idx];
    if (n->node_type == H5_NODE_TEXT) {
        if (doc->text) {
            for (i = 0U; i < n->text_len && *olen < omax - 1; i++) {
                out[(*olen)++] = doc->text[n->text_off + i];
            }
        }
        out[*olen] = '\0';
        return;
    }
    ch = n->first_child;
    while (ch != H5_NONE && *olen < omax - 1) {
        jd_doc_collect_text(doc, ch, out, olen, omax);
        ch = doc->nodes[ch].next_sib;
    }
}

/* ---------- Override table helpers ---------- */

static J9DOM_STYLE_OV J9_FAR *jd_find_style_ov(J9DOM_CTX J9_FAR *d,
                                               unsigned int node_idx,
                                               int create)
{
    unsigned int i;
    int free_idx;
    if (!d->style_ov) return 0;
    free_idx = -1;
    for (i = 0U; i < J9DOM_MAX_STYLE_OV; i++) {
        if (d->style_ov[i].used && d->style_ov[i].node_idx == node_idx) {
            return &d->style_ov[i];
        }
        if (!d->style_ov[i].used && free_idx < 0) free_idx = (int)i;
    }
    if (create && free_idx >= 0) {
        J9DOM_STYLE_OV J9_FAR *ov;
        ov = &d->style_ov[free_idx];
        ov->used = 1;
        ov->node_idx = node_idx;
        ov->css[0] = '\0';
        return ov;
    }
    return 0;
}

static J9DOM_TEXT_OV J9_FAR *jd_find_text_ov(J9DOM_CTX J9_FAR *d,
                                             unsigned int node_idx,
                                             int create)
{
    unsigned int i;
    int free_idx;
    if (!d->text_ov) return 0;
    free_idx = -1;
    for (i = 0U; i < J9DOM_MAX_TEXT_OV; i++) {
        if (d->text_ov[i].used && d->text_ov[i].node_idx == node_idx) {
            return &d->text_ov[i];
        }
        if (!d->text_ov[i].used && free_idx < 0) free_idx = (int)i;
    }
    if (create && free_idx >= 0) {
        J9DOM_TEXT_OV J9_FAR *ov;
        ov = &d->text_ov[free_idx];
        ov->used = 1;
        ov->node_idx = node_idx;
        ov->text[0] = '\0';
        return ov;
    }
    return 0;
}

static int jd_get_style_str(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                            char J9_FAR *out, int out_max)
{
    J9DOM_STYLE_OV J9_FAR *ov;
    if (!out || out_max <= 0) return 0;
    out[0] = '\0';
    ov = jd_find_style_ov(d, node_idx, 0);
    if (ov) {
        jd_fstrcpy(out, out_max, ov->css);
        return 1;
    }
    if (d->doc && h5_get_attr(d->doc, node_idx, H5_ATTR_STYLE, out, out_max)) {
        jd_trim(out);
        return 1;
    }
    return 0;
}

static void jd_set_style_str(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                             const char J9_FAR *css)
{
    J9DOM_STYLE_OV J9_FAR *ov;
    ov = jd_find_style_ov(d, node_idx, 1);
    if (ov) {
        jd_fstrcpy(ov->css, J9DOM_STYLE_CAP, css);
    }
    if (d->doc) {
        /* Reserve 160 B on first JS style mutation so future tweaks stay in place */
        jd_doc_set_attr(d->doc, node_idx, H5_ATTR_STYLE, css, 160U);
    }
    jd_mark_dirty(d);
}

static void jd_merge_css_decl(char J9_FAR *buf, int buf_max,
                              const char J9_FAR *prop, const char J9_FAR *val)
{
    char out[J9DOM_STYLE_CAP];
    char key[48];
    char cur[J9DOM_STYLE_CAP];
    int o;
    int p;
    int s;
    int colon;
    int found;
    int i;
    int klen;
    int vlen;

    o = 0;
    out[0] = '\0';
    p = 0;
    found = 0;
    while (buf[p]) {
        while (buf[p] && (jd_is_space(buf[p]) || buf[p] == ';')) p++;
        if (!buf[p]) break;
        s = p;
        while (buf[p] && buf[p] != ';') p++;
        jd_fstrncpy(cur, (int)sizeof(cur), buf + s, p - s);
        jd_trim(cur);
        if (buf[p] == ';') p++;
        if (!cur[0]) continue;
        colon = -1;
        for (i = 0; cur[i]; i++) {
            if (cur[i] == ':') { colon = i; break; }
        }
        if (colon <= 0) continue;
        jd_fstrncpy(key, (int)sizeof(key), cur, colon);
        jd_trim(key);
        if (jd_ci_eq(key, prop)) {
            if (val && val[0] && !found) {
                klen = (int)jd_fstrlen(prop);
                vlen = (int)jd_fstrlen(val);
                if (o + klen + vlen + 4 < (int)sizeof(out)) {
                    for (i = 0; i < klen; i++) out[o++] = prop[i];
                    out[o++] = ':';
                    out[o++] = ' ';
                    for (i = 0; i < vlen; i++) out[o++] = val[i];
                    out[o++] = ';';
                    out[o++] = ' ';
                }
                found = 1;
            }
        } else {
            int clen;
            clen = (int)jd_fstrlen(cur);
            if (o + clen + 3 < (int)sizeof(out)) {
                for (i = 0; i < clen; i++) out[o++] = cur[i];
                out[o++] = ';';
                out[o++] = ' ';
            }
        }
    }
    if (!found && val && val[0]) {
        klen = (int)jd_fstrlen(prop);
        vlen = (int)jd_fstrlen(val);
        if (o + klen + vlen + 4 < (int)sizeof(out)) {
            for (i = 0; i < klen; i++) out[o++] = prop[i];
            out[o++] = ':';
            out[o++] = ' ';
            for (i = 0; i < vlen; i++) out[o++] = val[i];
            out[o++] = ';';
            out[o++] = ' ';
        }
    }
    out[o] = '\0';
    jd_trim(out);
    jd_fstrcpy(buf, buf_max, out);
}

static int jd_extract_css_decl(const char J9_FAR *buf, const char J9_FAR *prop,
                               char J9_FAR *out, int out_max)
{
    char key[48];
    char cur[J9DOM_STYLE_CAP];
    int p;
    int s;
    int colon;
    int i;
    int found;

    out[0] = '\0';
    found = 0;
    p = 0;
    while (buf[p]) {
        while (buf[p] && (jd_is_space(buf[p]) || buf[p] == ';')) p++;
        if (!buf[p]) break;
        s = p;
        while (buf[p] && buf[p] != ';') p++;
        jd_fstrncpy(cur, (int)sizeof(cur), buf + s, p - s);
        jd_trim(cur);
        if (buf[p] == ';') p++;
        colon = -1;
        for (i = 0; cur[i]; i++) {
            if (cur[i] == ':') { colon = i; break; }
        }
        if (colon <= 0) continue;
        jd_fstrncpy(key, (int)sizeof(key), cur, colon);
        jd_trim(key);
        if (jd_ci_eq(key, prop)) {
            jd_fstrcpy(out, out_max, cur + colon + 1);
            jd_trim(out);
            found = 1;
        }
    }
    return found;
}

static void jd_set_node_text(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                             const char J9_FAR *s)
{
    J9DOM_TEXT_OV J9_FAR *ov;
    H5_DOC J9_FAR *doc;
    H5_NODE H5_FAR *n;
    unsigned int len;
    unsigned int off;
    unsigned int tlen;
    unsigned int txt_idx;
    unsigned int i;

    if (!d || !d->doc || !d->doc->nodes) return;
    doc = d->doc;
    if (node_idx >= doc->node_count) return;
    if (!s) s = "";

    ov = jd_find_text_ov(d, node_idx, 1);
    if (ov) {
        jd_fstrcpy(ov->text, J9DOM_TEXT_CAP, s);
    }

    n = &doc->nodes[node_idx];
    len = jd_fstrlen(s);

    if (n->node_type == H5_NODE_TEXT) {
        if (len <= n->text_len && doc->text) {
            for (i = 0U; i < len; i++) doc->text[n->text_off + i] = s[i];
            doc->text[n->text_off + len] = '\0';
            n->text_len = len;
        } else if (jd_doc_alloc_text(doc, s, &off, &tlen)) {
            n->text_off = off;
            n->text_len = tlen;
        }
        jd_mark_dirty(d);
        return;
    }

    /* Element node: replace children with a single H5_NODE_TEXT node */
    if (n->first_child != H5_NONE &&
        n->first_child == n->last_child &&
        doc->nodes[n->first_child].node_type == H5_NODE_TEXT) {
        H5_NODE H5_FAR *tn;
        tn = &doc->nodes[n->first_child];
        if (len <= tn->text_len && doc->text) {
            for (i = 0U; i < len; i++) doc->text[tn->text_off + i] = s[i];
            doc->text[tn->text_off + len] = '\0';
            tn->text_len = len;
        } else if (jd_doc_alloc_text(doc, s, &off, &tlen)) {
            tn->text_off = off;
            tn->text_len = tlen;
        }
        jd_mark_dirty(d);
        return;
    }

    if (doc->node_count < H5_MAX_NODES && jd_doc_alloc_text(doc, s, &off, &tlen)) {
        txt_idx = doc->node_count++;
        doc->nodes[txt_idx].parent      = node_idx;
        doc->nodes[txt_idx].first_child = H5_NONE;
        doc->nodes[txt_idx].last_child  = H5_NONE;
        doc->nodes[txt_idx].next_sib    = H5_NONE;
        doc->nodes[txt_idx].text_off    = off;
        doc->nodes[txt_idx].text_len    = tlen;
        doc->nodes[txt_idx].first_attr  = 0U;
        doc->nodes[txt_idx].attr_count  = 0;
        doc->nodes[txt_idx].tag         = H5_TAG_UNKNOWN;
        doc->nodes[txt_idx].node_type   = H5_NODE_TEXT;
        doc->nodes[txt_idx].flags       = 0;
        n->first_child = txt_idx;
        n->last_child  = txt_idx;
    }
    jd_mark_dirty(d);
}

static void jd_get_node_text(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                             char J9_FAR *out, int out_max)
{
    J9DOM_TEXT_OV J9_FAR *ov;
    int olen;
    if (!out || out_max <= 0) return;
    out[0] = '\0';
    ov = jd_find_text_ov(d, node_idx, 0);
    if (ov) {
        jd_fstrcpy(out, out_max, ov->text);
        return;
    }
    olen = 0;
    jd_doc_collect_text(d->doc, node_idx, out, &olen, out_max);
}

/* ---------- Selector matching (tag, .class, #id, simple descendant) ---------- */

static int jd_match_simple_sel(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                               const char J9_FAR *part)
{
    const H5_NODE H5_FAR *n;
    char tok[64];
    int p;
    int t;
    char mode;
    unsigned char want_tag;

    if (!doc || !doc->nodes || node_idx >= doc->node_count) return 0;
    n = &doc->nodes[node_idx];
    if (n->node_type != H5_NODE_ELEM) return 0;
    if (!part || !part[0]) return 0;
    if (part[0] == '*' && part[1] == '\0') return 1;

    p = 0;
    while (part[p]) {
        mode = 't';
        if (part[p] == '#') {
            mode = '#';
            p++;
        } else if (part[p] == '.') {
            mode = '.';
            p++;
        }
        t = 0;
        while (part[p] && part[p] != '#' && part[p] != '.' && t < (int)sizeof(tok) - 1) {
            tok[t++] = part[p++];
        }
        tok[t] = '\0';
        if (!tok[0]) return 0;
        if (mode == '#') {
            if (!h5_node_has_id(doc, node_idx, tok)) return 0;
        } else if (mode == '.') {
            if (!h5_node_has_class(doc, node_idx, tok)) return 0;
        } else if (tok[0] != '*' || tok[1] != '\0') {
            want_tag = h5_lookup_tag(tok);
            if (want_tag == H5_TAG_UNKNOWN || n->tag != want_tag) return 0;
        }
    }
    return 1;
}

static int jd_match_sel(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                        const char J9_FAR *sel)
{
    char parts[3][64];
    int pcount;
    int p;
    int s;
    int cur_idx;
    unsigned int anc;
    int hops;

    if (!sel || !doc || !doc->nodes) return 0;
    pcount = 0;
    p = 0;
    while (sel[p] && pcount < 3) {
        while (sel[p] && jd_is_space(sel[p])) p++;
        if (!sel[p]) break;
        if (sel[p] == '>') { p++; continue; }
        s = p;
        while (sel[p] && !jd_is_space(sel[p]) && sel[p] != '>') p++;
        jd_fstrncpy(parts[pcount], (int)sizeof(parts[0]), sel + s, p - s);
        pcount++;
    }
    if (pcount <= 0) return 0;

    if (!jd_match_simple_sel(doc, node_idx, parts[pcount - 1])) return 0;
    if (pcount == 1) return 1;

    cur_idx = pcount - 2;
    anc = doc->nodes[node_idx].parent;
    hops = 0;
    while (anc != H5_NONE && anc < doc->node_count && hops < 32) {
        if (jd_match_simple_sel(doc, anc, parts[cur_idx])) {
            cur_idx--;
            if (cur_idx < 0) return 1;
        }
        anc = doc->nodes[anc].parent;
        hops++;
    }
    return 0;
}

static int jd_subtree_contains(const H5_DOC H5_FAR *doc, unsigned int root,
                               unsigned int node_idx)
{
    unsigned int cur;
    int hops;
    if (root == 0U) return 1;
    cur = node_idx;
    hops = 0;
    while (cur != H5_NONE && cur < doc->node_count && hops < 48) {
        if (cur == root) return 1;
        cur = doc->nodes[cur].parent;
        hops++;
    }
    return 0;
}

/* ---------- Helper to decode tagged element node index ---------- */

static int jd_this_node(J9_VM J9_FAR *vm, J9_VAL J9_FAR *this_val,
                        unsigned int J9_FAR *out_idx)
{
    long tag;
    if (!this_val || this_val->type != J9_OBJ) return 0;
    tag = j9_obj_get_tag(vm, (int)this_val->i);
    if (tag <= 0L) return 0;
    *out_idx = (unsigned int)(tag - 1L);
    return 1;
}

/* Forward decl for wrapper builder */
static J9_VAL jd_wrap_node(J9DOM_CTX J9_FAR *d, unsigned int node_idx);

/* ---------- Element property getters/setters ---------- */

static J9_VAL J9_CALL jd_get_text_content(J9_VM J9_FAR *vm, void J9_FAR *user,
                                          J9_VAL J9_FAR *this_val,
                                          int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char buf[J9DOM_TEXT_CAP];
    (void)argc;
    (void)argv;
    d = (J9DOM_CTX J9_FAR *)user;
    if (!jd_this_node(vm, this_val, &node_idx)) return j9_str(vm, "");
    if (!jd_lock(d)) return j9_str(vm, "");
    jd_get_node_text(d, node_idx, buf, (int)sizeof(buf));
    jd_unlock(d);
    return j9_str(vm, buf);
}

static J9_VAL J9_CALL jd_set_text_content(J9_VM J9_FAR *vm, void J9_FAR *user,
                                          J9_VAL J9_FAR *this_val,
                                          int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char buf[J9DOM_TEXT_CAP];
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx)) return j9_undef();
    j9_to_str(vm, argv[0], buf, (int)sizeof(buf));
    if (jd_lock(d)) {
        jd_set_node_text(d, node_idx, buf);
        jd_unlock(d);
    }
    return argv[0];
}

static J9_VAL J9_CALL jd_get_value(J9_VM J9_FAR *vm, void J9_FAR *user,
                                   J9_VAL J9_FAR *this_val,
                                   int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char buf[192];
    (void)argc;
    (void)argv;
    d = (J9DOM_CTX J9_FAR *)user;
    if (!jd_this_node(vm, this_val, &node_idx) || !d->doc) return j9_str(vm, "");
    buf[0] = '\0';
    h5_get_attr(d->doc, node_idx, H5_ATTR_VALUE, buf, (int)sizeof(buf));
    return j9_str(vm, buf);
}

static J9_VAL J9_CALL jd_set_value(J9_VM J9_FAR *vm, void J9_FAR *user,
                                   J9_VAL J9_FAR *this_val,
                                   int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char buf[192];
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx) || !d->doc) {
        return j9_undef();
    }
    j9_to_str(vm, argv[0], buf, (int)sizeof(buf));
    jd_doc_set_attr(d->doc, node_idx, H5_ATTR_VALUE, buf, 0U);
    jd_mark_dirty(d);
    return argv[0];
}

static J9_VAL J9_CALL jd_get_class_name(J9_VM J9_FAR *vm, void J9_FAR *user,
                                        J9_VAL J9_FAR *this_val,
                                        int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char buf[192];
    (void)argc;
    (void)argv;
    d = (J9DOM_CTX J9_FAR *)user;
    if (!jd_this_node(vm, this_val, &node_idx) || !d->doc) return j9_str(vm, "");
    buf[0] = '\0';
    h5_get_attr(d->doc, node_idx, H5_ATTR_CLASS, buf, (int)sizeof(buf));
    return j9_str(vm, buf);
}

static J9_VAL J9_CALL jd_set_class_name(J9_VM J9_FAR *vm, void J9_FAR *user,
                                        J9_VAL J9_FAR *this_val,
                                        int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char buf[192];
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx) || !d->doc) {
        return j9_undef();
    }
    j9_to_str(vm, argv[0], buf, (int)sizeof(buf));
    jd_doc_set_attr(d->doc, node_idx, H5_ATTR_CLASS, buf, 0U);
    jd_mark_dirty(d);
    return argv[0];
}

static J9_VAL J9_CALL jd_get_id(J9_VM J9_FAR *vm, void J9_FAR *user,
                                J9_VAL J9_FAR *this_val,
                                int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char buf[96];
    (void)argc;
    (void)argv;
    d = (J9DOM_CTX J9_FAR *)user;
    if (!jd_this_node(vm, this_val, &node_idx) || !d->doc) return j9_str(vm, "");
    buf[0] = '\0';
    h5_get_attr(d->doc, node_idx, H5_ATTR_ID, buf, (int)sizeof(buf));
    return j9_str(vm, buf);
}

static J9_VAL J9_CALL jd_set_id(J9_VM J9_FAR *vm, void J9_FAR *user,
                                J9_VAL J9_FAR *this_val,
                                int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char buf[96];
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx) || !d->doc) {
        return j9_undef();
    }
    j9_to_str(vm, argv[0], buf, (int)sizeof(buf));
    jd_doc_set_attr(d->doc, node_idx, H5_ATTR_ID, buf, 0U);
    jd_mark_dirty(d);
    return argv[0];
}

static J9_VAL J9_CALL jd_get_tag_name(J9_VM J9_FAR *vm, void J9_FAR *user,
                                      J9_VAL J9_FAR *this_val,
                                      int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char buf[24];
    (void)argc;
    (void)argv;
    d = (J9DOM_CTX J9_FAR *)user;
    if (!jd_this_node(vm, this_val, &node_idx) || !d->doc || !d->doc->nodes) {
        return j9_str(vm, "");
    }
    if (node_idx >= d->doc->node_count) return j9_str(vm, "");
    jd_tag_name(d->doc->nodes[node_idx].tag, buf, (int)sizeof(buf));
    return j9_str(vm, buf);
}

/* ---------- Listener helpers ---------- */

static void jd_add_listener_entry(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                                  const char J9_FAR *type, J9_VAL fn,
                                  int replace_first)
{
    unsigned int i;
    int free_idx;
    if (!d->listeners || !type || !type[0]) return;
    if (fn.type != J9_FN && fn.type != J9_NFN) return;

    free_idx = -1;
    for (i = 0U; i < J9DOM_MAX_LISTENERS; i++) {
        if (d->listeners[i].used && replace_first &&
            d->listeners[i].node_idx == node_idx &&
            jd_ci_eq(d->listeners[i].type, type)) {
            d->listeners[i].fn = fn;
            return;
        }
        if (!d->listeners[i].used && free_idx < 0) free_idx = (int)i;
    }
    if (free_idx >= 0) {
        d->listeners[free_idx].used = 1;
        d->listeners[free_idx].node_idx = node_idx;
        jd_fstrcpy(d->listeners[free_idx].type, 16, type);
        d->listeners[free_idx].fn = fn;
    }
}

static J9_VAL J9_CALL jd_get_onclick(J9_VM J9_FAR *vm, void J9_FAR *user,
                                     J9_VAL J9_FAR *this_val,
                                     int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    unsigned int i;
    J9_VAL res;
    (void)argc;
    (void)argv;
    d = (J9DOM_CTX J9_FAR *)user;
    res = j9_null();
    if (!jd_this_node(vm, this_val, &node_idx)) return res;
    if (jd_lock(d)) {
        for (i = 0U; i < J9DOM_MAX_LISTENERS; i++) {
            if (d->listeners[i].used &&
                d->listeners[i].node_idx == node_idx &&
                jd_ci_eq(d->listeners[i].type, "click")) {
                res = d->listeners[i].fn;
                break;
            }
        }
        jd_unlock(d);
    }
    return res;
}

static J9_VAL J9_CALL jd_set_onclick(J9_VM J9_FAR *vm, void J9_FAR *user,
                                     J9_VAL J9_FAR *this_val,
                                     int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    unsigned int i;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx)) return j9_undef();
    if (jd_lock(d)) {
        if (argv[0].type == J9_NULL || argv[0].type == J9_UNDEF) {
            for (i = 0U; i < J9DOM_MAX_LISTENERS; i++) {
                if (d->listeners[i].used &&
                    d->listeners[i].node_idx == node_idx &&
                    jd_ci_eq(d->listeners[i].type, "click")) {
                    d->listeners[i].used = 0;
                }
            }
        } else {
            jd_add_listener_entry(d, node_idx, "click", argv[0], 1);
        }
        jd_unlock(d);
    }
    return argv[0];
}

/* ---------- style.* getters / setters ---------- */

static J9_VAL jd_style_get_prop(J9_VM J9_FAR *vm, J9DOM_CTX J9_FAR *d,
                                J9_VAL J9_FAR *this_val, const char *prop)
{
    unsigned int node_idx;
    char css[J9DOM_STYLE_CAP];
    char val[96];
    if (!jd_this_node(vm, this_val, &node_idx)) return j9_str(vm, "");
    val[0] = '\0';
    if (jd_lock(d)) {
        if (jd_get_style_str(d, node_idx, css, (int)sizeof(css))) {
            jd_extract_css_decl(css, prop, val, (int)sizeof(val));
        }
        jd_unlock(d);
    }
    return j9_str(vm, val);
}

static J9_VAL jd_style_set_prop(J9_VM J9_FAR *vm, J9DOM_CTX J9_FAR *d,
                                J9_VAL J9_FAR *this_val, const char *prop,
                                int argc, J9_VAL J9_FAR *argv)
{
    unsigned int node_idx;
    char css[J9DOM_STYLE_CAP];
    char val[96];
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx)) return j9_undef();
    j9_to_str(vm, argv[0], val, (int)sizeof(val));
    if (jd_lock(d)) {
        css[0] = '\0';
        jd_get_style_str(d, node_idx, css, (int)sizeof(css));
        jd_merge_css_decl(css, (int)sizeof(css), prop, val);
        jd_set_style_str(d, node_idx, css);
        jd_unlock(d);
    }
    return argv[0];
}

#define JD_STYLE_PAIR(fn_base, css_prop)                                     \
static J9_VAL J9_CALL fn_base##_g(J9_VM J9_FAR *vm, void J9_FAR *u,          \
    J9_VAL J9_FAR *t, int ac, J9_VAL J9_FAR *av)                             \
{ (void)ac; (void)av; return jd_style_get_prop(vm, (J9DOM_CTX J9_FAR *)u, t, css_prop); } \
static J9_VAL J9_CALL fn_base##_s(J9_VM J9_FAR *vm, void J9_FAR *u,          \
    J9_VAL J9_FAR *t, int ac, J9_VAL J9_FAR *av)                             \
{ return jd_style_set_prop(vm, (J9DOM_CTX J9_FAR *)u, t, css_prop, ac, av); }

JD_STYLE_PAIR(jd_st_color,     "color")
JD_STYLE_PAIR(jd_st_bgcolor,   "background-color")
JD_STYLE_PAIR(jd_st_bg,        "background")
JD_STYLE_PAIR(jd_st_display,   "display")
JD_STYLE_PAIR(jd_st_fontsize,  "font-size")
JD_STYLE_PAIR(jd_st_fontweight,"font-weight")
JD_STYLE_PAIR(jd_st_padding,   "padding")
JD_STYLE_PAIR(jd_st_margin,    "margin")
JD_STYLE_PAIR(jd_st_border,    "border")
JD_STYLE_PAIR(jd_st_bdcol,     "border-color")
JD_STYLE_PAIR(jd_st_bdrad,     "border-radius")
JD_STYLE_PAIR(jd_st_textalign, "text-align")
JD_STYLE_PAIR(jd_st_width,     "width")
JD_STYLE_PAIR(jd_st_height,    "height")
JD_STYLE_PAIR(jd_st_vis,       "visibility")

static J9_VAL J9_CALL jd_st_csstext_g(J9_VM J9_FAR *vm, void J9_FAR *u,
                                      J9_VAL J9_FAR *t, int ac, J9_VAL J9_FAR *av)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char css[J9DOM_STYLE_CAP];
    (void)ac;
    (void)av;
    d = (J9DOM_CTX J9_FAR *)u;
    if (!jd_this_node(vm, t, &node_idx)) return j9_str(vm, "");
    css[0] = '\0';
    if (jd_lock(d)) {
        jd_get_style_str(d, node_idx, css, (int)sizeof(css));
        jd_unlock(d);
    }
    return j9_str(vm, css);
}

static J9_VAL J9_CALL jd_st_csstext_s(J9_VM J9_FAR *vm, void J9_FAR *u,
                                      J9_VAL J9_FAR *t, int ac, J9_VAL J9_FAR *av)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char css[J9DOM_STYLE_CAP];
    d = (J9DOM_CTX J9_FAR *)u;
    if (ac < 1 || !jd_this_node(vm, t, &node_idx)) return j9_undef();
    j9_to_str(vm, av[0], css, (int)sizeof(css));
    if (jd_lock(d)) {
        jd_set_style_str(d, node_idx, css);
        jd_unlock(d);
    }
    return av[0];
}

/* ---------- classList helpers ---------- */

static int jd_cls_contains_str(const char J9_FAR *list, const char J9_FAR *cls)
{
    int p;
    int s;
    int clen;
    if (!list || !cls || !cls[0]) return 0;
    clen = (int)jd_fstrlen(cls);
    p = 0;
    while (list[p]) {
        while (list[p] && jd_is_space(list[p])) p++;
        s = p;
        while (list[p] && !jd_is_space(list[p])) p++;
        if ((p - s) == clen && jd_ci_eq_n(list + s, cls, clen)) return 1;
    }
    return 0;
}

static void jd_cls_remove_str(char J9_FAR *list, int list_max, const char J9_FAR *cls)
{
    char out[192];
    int o;
    int p;
    int s;
    int clen;
    int wlen;
    int i;
    clen = (int)jd_fstrlen(cls);
    o = 0;
    p = 0;
    while (list[p]) {
        while (list[p] && jd_is_space(list[p])) p++;
        s = p;
        while (list[p] && !jd_is_space(list[p])) p++;
        wlen = p - s;
        if (wlen <= 0) continue;
        if (wlen == clen && jd_ci_eq_n(list + s, cls, clen)) continue;
        if (o > 0 && o < (int)sizeof(out) - 1) out[o++] = ' ';
        for (i = 0; i < wlen && o < (int)sizeof(out) - 1; i++) {
            out[o++] = list[s + i];
        }
    }
    out[o] = '\0';
    jd_fstrcpy(list, list_max, out);
}

static J9_VAL J9_CALL jd_cl_contains(J9_VM J9_FAR *vm, void J9_FAR *user,
                                     J9_VAL J9_FAR *this_val,
                                     int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char cls[64];
    char list[192];
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx) || !d->doc) {
        return j9_bool(0);
    }
    j9_to_str(vm, argv[0], cls, (int)sizeof(cls));
    list[0] = '\0';
    h5_get_attr(d->doc, node_idx, H5_ATTR_CLASS, list, (int)sizeof(list));
    return j9_bool(jd_cls_contains_str(list, cls));
}

static J9_VAL J9_CALL jd_cl_add(J9_VM J9_FAR *vm, void J9_FAR *user,
                                J9_VAL J9_FAR *this_val,
                                int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char cls[64];
    char list[192];
    int i;
    int len;
    int clen;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx) || !d->doc) {
        return j9_undef();
    }
    j9_to_str(vm, argv[0], cls, (int)sizeof(cls));
    jd_trim(cls);
    if (!cls[0]) return j9_undef();
    list[0] = '\0';
    h5_get_attr(d->doc, node_idx, H5_ATTR_CLASS, list, (int)sizeof(list));
    if (!jd_cls_contains_str(list, cls)) {
        len = (int)jd_fstrlen(list);
        clen = (int)jd_fstrlen(cls);
        if (len > 0 && len < (int)sizeof(list) - 1) list[len++] = ' ';
        for (i = 0; i < clen && len < (int)sizeof(list) - 1; i++) {
            list[len++] = cls[i];
        }
        list[len] = '\0';
        jd_doc_set_attr(d->doc, node_idx, H5_ATTR_CLASS, list, 0U);
        jd_mark_dirty(d);
    }
    return j9_undef();
}

static J9_VAL J9_CALL jd_cl_remove(J9_VM J9_FAR *vm, void J9_FAR *user,
                                   J9_VAL J9_FAR *this_val,
                                   int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char cls[64];
    char list[192];
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx) || !d->doc) {
        return j9_undef();
    }
    j9_to_str(vm, argv[0], cls, (int)sizeof(cls));
    jd_trim(cls);
    if (!cls[0]) return j9_undef();
    list[0] = '\0';
    h5_get_attr(d->doc, node_idx, H5_ATTR_CLASS, list, (int)sizeof(list));
    if (jd_cls_contains_str(list, cls)) {
        jd_cls_remove_str(list, (int)sizeof(list), cls);
        jd_doc_set_attr(d->doc, node_idx, H5_ATTR_CLASS, list, 0U);
        jd_mark_dirty(d);
    }
    return j9_undef();
}

static J9_VAL J9_CALL jd_cl_toggle(J9_VM J9_FAR *vm, void J9_FAR *user,
                                   J9_VAL J9_FAR *this_val,
                                   int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char cls[64];
    char list[192];
    int added;
    int len;
    int clen;
    int i;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx) || !d->doc) {
        return j9_bool(0);
    }
    j9_to_str(vm, argv[0], cls, (int)sizeof(cls));
    jd_trim(cls);
    if (!cls[0]) return j9_bool(0);
    list[0] = '\0';
    h5_get_attr(d->doc, node_idx, H5_ATTR_CLASS, list, (int)sizeof(list));
    if (jd_cls_contains_str(list, cls)) {
        jd_cls_remove_str(list, (int)sizeof(list), cls);
        added = 0;
    } else {
        len = (int)jd_fstrlen(list);
        clen = (int)jd_fstrlen(cls);
        if (len > 0 && len < (int)sizeof(list) - 1) list[len++] = ' ';
        for (i = 0; i < clen && len < (int)sizeof(list) - 1; i++) {
            list[len++] = cls[i];
        }
        list[len] = '\0';
        added = 1;
    }
    jd_doc_set_attr(d->doc, node_idx, H5_ATTR_CLASS, list, 0U);
    jd_mark_dirty(d);
    return j9_bool(added);
}

/* ---------- Element methods ---------- */

static J9_VAL J9_CALL jd_el_get_attr(J9_VM J9_FAR *vm, void J9_FAR *user,
                                     J9_VAL J9_FAR *this_val,
                                     int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char name[32];
    char buf[J9DOM_STYLE_CAP];
    unsigned char key;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !jd_this_node(vm, this_val, &node_idx) || !d->doc) {
        return j9_null();
    }
    j9_to_str(vm, argv[0], name, (int)sizeof(name));
    key = jd_attr_key(name);
    if (key == 0) return j9_null();
    if (key == H5_ATTR_STYLE && jd_lock(d)) {
        int ok;
        ok = jd_get_style_str(d, node_idx, buf, (int)sizeof(buf));
        jd_unlock(d);
        return ok ? j9_str(vm, buf) : j9_null();
    }
    buf[0] = '\0';
    if (h5_get_attr(d->doc, node_idx, key, buf, (int)sizeof(buf))) {
        return j9_str(vm, buf);
    }
    return j9_null();
}

static J9_VAL J9_CALL jd_el_set_attr(J9_VM J9_FAR *vm, void J9_FAR *user,
                                     J9_VAL J9_FAR *this_val,
                                     int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char name[32];
    char val[J9DOM_STYLE_CAP];
    unsigned char key;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 2 || !jd_this_node(vm, this_val, &node_idx) || !d->doc) {
        return j9_undef();
    }
    j9_to_str(vm, argv[0], name, (int)sizeof(name));
    j9_to_str(vm, argv[1], val, (int)sizeof(val));
    key = jd_attr_key(name);
    if (key == 0) return j9_undef();
    if (key == H5_ATTR_STYLE) {
        if (jd_lock(d)) {
            jd_set_style_str(d, node_idx, val);
            jd_unlock(d);
        }
    } else {
        jd_doc_set_attr(d->doc, node_idx, key, val, 0U);
        jd_mark_dirty(d);
    }
    return j9_undef();
}

static J9_VAL J9_CALL jd_el_append_child(J9_VM J9_FAR *vm, void J9_FAR *user,
                                         J9_VAL J9_FAR *this_val,
                                         int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    H5_DOC J9_FAR *doc;
    unsigned int parent_idx;
    unsigned int child_idx;
    H5_NODE H5_FAR *pnode;
    H5_NODE H5_FAR *cnode;
    unsigned int old_p;

    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !d->doc || !d->doc->nodes) return j9_null();
    doc = d->doc;
    if (!jd_this_node(vm, this_val, &parent_idx)) return argv[0];
    if (!jd_this_node(vm, &argv[0], &child_idx)) return argv[0];
    if (parent_idx >= doc->node_count || child_idx >= doc->node_count) return argv[0];
    if (parent_idx == child_idx) return argv[0];

    cnode = &doc->nodes[child_idx];
    /* Unlink from previous parent if attached */
    old_p = cnode->parent;
    if (old_p != H5_NONE && old_p < doc->node_count) {
        H5_NODE H5_FAR *op;
        unsigned int cur;
        op = &doc->nodes[old_p];
        if (op->first_child == child_idx) {
            op->first_child = cnode->next_sib;
            if (op->last_child == child_idx) op->last_child = H5_NONE;
        } else {
            cur = op->first_child;
            while (cur != H5_NONE && cur < doc->node_count) {
                if (doc->nodes[cur].next_sib == child_idx) {
                    doc->nodes[cur].next_sib = cnode->next_sib;
                    if (op->last_child == child_idx) op->last_child = cur;
                    break;
                }
                cur = doc->nodes[cur].next_sib;
            }
        }
    }

    pnode = &doc->nodes[parent_idx];
    cnode->parent   = parent_idx;
    cnode->next_sib = H5_NONE;
    if (pnode->first_child == H5_NONE) {
        pnode->first_child = child_idx;
        pnode->last_child  = child_idx;
    } else {
        if (pnode->last_child != H5_NONE && pnode->last_child < doc->node_count) {
            doc->nodes[pnode->last_child].next_sib = child_idx;
        }
        pnode->last_child = child_idx;
    }

    jd_mark_dirty(d);
    return argv[0];
}

static J9_VAL J9_CALL jd_el_add_listener(J9_VM J9_FAR *vm, void J9_FAR *user,
                                         J9_VAL J9_FAR *this_val,
                                         int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char type[16];
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 2) return j9_undef();
    node_idx = 0U;
    if (!jd_this_node(vm, this_val, &node_idx)) {
        node_idx = 0U; /* document-level listener */
    }
    j9_to_str(vm, argv[0], type, (int)sizeof(type));
    if (jd_lock(d)) {
        jd_add_listener_entry(d, node_idx, type, argv[1], 0);
        jd_unlock(d);
    }
    return j9_undef();
}

static J9_VAL J9_CALL jd_el_remove_listener(J9_VM J9_FAR *vm, void J9_FAR *user,
                                            J9_VAL J9_FAR *this_val,
                                            int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int node_idx;
    char type[16];
    unsigned int i;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 2) return j9_undef();
    node_idx = 0U;
    if (!jd_this_node(vm, this_val, &node_idx)) node_idx = 0U;
    j9_to_str(vm, argv[0], type, (int)sizeof(type));
    if (jd_lock(d)) {
        for (i = 0U; i < J9DOM_MAX_LISTENERS; i++) {
            if (d->listeners[i].used &&
                d->listeners[i].node_idx == node_idx &&
                jd_ci_eq(d->listeners[i].type, type) &&
                d->listeners[i].fn.type == argv[1].type &&
                d->listeners[i].fn.i == argv[1].i) {
                d->listeners[i].used = 0;
            }
        }
        jd_unlock(d);
    }
    return j9_undef();
}

static J9_VAL J9_CALL jd_query_one_cb(J9_VM J9_FAR *vm, void J9_FAR *user,
                                      J9_VAL J9_FAR *this_val,
                                      int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int root;
    unsigned int i;
    char sel[128];
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !d->doc || !d->doc->nodes) return j9_null();
    root = 0U;
    if (!jd_this_node(vm, this_val, &root)) root = 0U;
    j9_to_str(vm, argv[0], sel, (int)sizeof(sel));
    for (i = 1U; i < d->doc->node_count; i++) {
        if (root != 0U && i == root) continue;
        if (!jd_subtree_contains(d->doc, root, i)) continue;
        if (jd_match_sel(d->doc, i, sel)) {
            return jd_wrap_node(d, i);
        }
    }
    return j9_null();
}

static J9_VAL J9_CALL jd_query_all_cb(J9_VM J9_FAR *vm, void J9_FAR *user,
                                      J9_VAL J9_FAR *this_val,
                                      int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int root;
    unsigned int i;
    int arr;
    J9_VAL av;
    char sel[128];
    d = (J9DOM_CTX J9_FAR *)user;
    arr = j9_new_arr(vm);
    if (arr < 0) return j9_null();
    av.type = J9_ARR;
    av.flags = 0;
    av.len = 0;
    av.i = (long)arr;
    if (argc < 1 || !d->doc || !d->doc->nodes) return av;
    root = 0U;
    if (!jd_this_node(vm, this_val, &root)) root = 0U;
    j9_to_str(vm, argv[0], sel, (int)sizeof(sel));
    for (i = 1U; i < d->doc->node_count; i++) {
        if (root != 0U && i == root) continue;
        if (!jd_subtree_contains(d->doc, root, i)) continue;
        if (jd_match_sel(d->doc, i, sel)) {
            j9_arr_push(vm, arr, jd_wrap_node(d, i));
        }
    }
    return av;
}

/* ---------- Element wrapper builder ---------- */

static J9_VAL jd_wrap_node(J9DOM_CTX J9_FAR *d, unsigned int node_idx)
{
    J9_VM J9_FAR *vm;
    J9_VAL res;
    int obj;
    int st_obj;
    int cl_obj;
    int free_w;
    unsigned int i;
    J9_VAL sv;
    J9_VAL cv;

    vm = d->vm;
    if (!vm || !d->doc || node_idx >= d->doc->node_count) return j9_null();

    if (jd_lock(d)) {
        free_w = -1;
        for (i = 0U; i < J9DOM_MAX_WRAPPERS; i++) {
            if (d->wrappers[i].used && d->wrappers[i].node_idx == node_idx) {
                res.type = J9_OBJ;
                res.flags = 0;
                res.len = 0;
                res.i = (long)d->wrappers[i].obj_idx;
                jd_unlock(d);
                return res;
            }
            if (!d->wrappers[i].used && free_w < 0) free_w = (int)i;
        }
        jd_unlock(d);
    } else {
        free_w = -1;
    }

    obj = j9_new_obj(vm);
    if (obj < 0) return j9_null();
    j9_obj_set_tag(vm, obj, (long)node_idx + 1L);

    /* Properties */
    j9_set_getter_setter(vm, obj, "textContent", jd_get_text_content, jd_set_text_content, d);
    j9_set_getter_setter(vm, obj, "innerText",   jd_get_text_content, jd_set_text_content, d);
    j9_set_getter_setter(vm, obj, "value",       jd_get_value,        jd_set_value,        d);
    j9_set_getter_setter(vm, obj, "className",   jd_get_class_name,   jd_set_class_name,   d);
    j9_set_getter_setter(vm, obj, "id",          jd_get_id,           jd_set_id,           d);
    j9_set_getter_setter(vm, obj, "tagName",     jd_get_tag_name,     0,                   d);
    j9_set_getter_setter(vm, obj, "onclick",     jd_get_onclick,      jd_set_onclick,      d);

    /* style object */
    st_obj = j9_new_obj(vm);
    if (st_obj >= 0) {
        j9_obj_set_tag(vm, st_obj, (long)node_idx + 1L);
        j9_set_getter_setter(vm, st_obj, "color",           jd_st_color_g,      jd_st_color_s,      d);
        j9_set_getter_setter(vm, st_obj, "backgroundColor", jd_st_bgcolor_g,    jd_st_bgcolor_s,    d);
        j9_set_getter_setter(vm, st_obj, "background",      jd_st_bg_g,         jd_st_bg_s,         d);
        j9_set_getter_setter(vm, st_obj, "display",         jd_st_display_g,    jd_st_display_s,    d);
        j9_set_getter_setter(vm, st_obj, "fontSize",        jd_st_fontsize_g,   jd_st_fontsize_s,   d);
        j9_set_getter_setter(vm, st_obj, "fontWeight",      jd_st_fontweight_g, jd_st_fontweight_s, d);
        j9_set_getter_setter(vm, st_obj, "padding",         jd_st_padding_g,    jd_st_padding_s,    d);
        j9_set_getter_setter(vm, st_obj, "margin",          jd_st_margin_g,     jd_st_margin_s,     d);
        j9_set_getter_setter(vm, st_obj, "border",          jd_st_border_g,     jd_st_border_s,     d);
        j9_set_getter_setter(vm, st_obj, "borderColor",     jd_st_bdcol_g,      jd_st_bdcol_s,      d);
        j9_set_getter_setter(vm, st_obj, "borderRadius",    jd_st_bdrad_g,      jd_st_bdrad_s,      d);
        j9_set_getter_setter(vm, st_obj, "textAlign",       jd_st_textalign_g,  jd_st_textalign_s,  d);
        j9_set_getter_setter(vm, st_obj, "width",           jd_st_width_g,      jd_st_width_s,      d);
        j9_set_getter_setter(vm, st_obj, "height",          jd_st_height_g,     jd_st_height_s,     d);
        j9_set_getter_setter(vm, st_obj, "visibility",      jd_st_vis_g,        jd_st_vis_s,        d);
        j9_set_getter_setter(vm, st_obj, "cssText",         jd_st_csstext_g,    jd_st_csstext_s,    d);
        sv.type = J9_OBJ; sv.flags = 0; sv.len = 0; sv.i = (long)st_obj;
        j9_obj_set(vm, obj, "style", sv);
    }

    /* classList object */
    cl_obj = j9_new_obj(vm);
    if (cl_obj >= 0) {
        j9_obj_set_tag(vm, cl_obj, (long)node_idx + 1L);
        j9_obj_set(vm, cl_obj, "add",      d->fn_cl_add);
        j9_obj_set(vm, cl_obj, "remove",   d->fn_cl_remove);
        j9_obj_set(vm, cl_obj, "toggle",   d->fn_cl_toggle);
        j9_obj_set(vm, cl_obj, "contains", d->fn_cl_contains);
        cv.type = J9_OBJ; cv.flags = 0; cv.len = 0; cv.i = (long)cl_obj;
        j9_obj_set(vm, obj, "classList", cv);
    }

    /* Element methods (shared J9_NFN handles -> zero extra native slots!) */
    j9_obj_set(vm, obj, "getAttribute",        d->fn_get_attr);
    j9_obj_set(vm, obj, "setAttribute",        d->fn_set_attr);
    j9_obj_set(vm, obj, "appendChild",         d->fn_append_child);
    j9_obj_set(vm, obj, "addEventListener",    d->fn_add_listener);
    j9_obj_set(vm, obj, "removeEventListener", d->fn_rm_listener);
    j9_obj_set(vm, obj, "querySelector",       d->fn_query_one);
    j9_obj_set(vm, obj, "querySelectorAll",    d->fn_query_all);

    if (free_w >= 0 && jd_lock(d)) {
        d->wrappers[free_w].used = 1;
        d->wrappers[free_w].node_idx = node_idx;
        d->wrappers[free_w].obj_idx = obj;
        jd_unlock(d);
    }

    res.type = J9_OBJ;
    res.flags = 0;
    res.len = 0;
    res.i = (long)obj;
    return res;
}

/* ---------- document.* bindings ---------- */

static J9_VAL J9_CALL jd_doc_get_by_id(J9_VM J9_FAR *vm, void J9_FAR *user,
                                       J9_VAL J9_FAR *this_val,
                                       int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    char id[96];
    int idx;
    (void)this_val;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !d->doc) return j9_null();
    j9_to_str(vm, argv[0], id, (int)sizeof(id));
    idx = j9dom_find_by_id(d, id);
    if (idx < 0) return j9_null();
    return jd_wrap_node(d, (unsigned int)idx);
}

static J9_VAL J9_CALL jd_doc_create_el(J9_VM J9_FAR *vm, void J9_FAR *user,
                                       J9_VAL J9_FAR *this_val,
                                       int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    H5_DOC J9_FAR *doc;
    char tag_s[32];
    unsigned int idx;
    (void)this_val;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1 || !d->doc || !d->doc->nodes) return j9_null();
    doc = d->doc;
    if (doc->node_count >= H5_MAX_NODES) return j9_null();
    j9_to_str(vm, argv[0], tag_s, (int)sizeof(tag_s));
    idx = doc->node_count++;
    doc->nodes[idx].parent      = H5_NONE;
    doc->nodes[idx].first_child = H5_NONE;
    doc->nodes[idx].last_child  = H5_NONE;
    doc->nodes[idx].next_sib    = H5_NONE;
    doc->nodes[idx].text_off    = 0U;
    doc->nodes[idx].text_len    = 0U;
    doc->nodes[idx].first_attr  = 0U;
    doc->nodes[idx].attr_count  = 0;
    doc->nodes[idx].tag         = h5_lookup_tag(tag_s);
    doc->nodes[idx].node_type   = H5_NODE_ELEM;
    doc->nodes[idx].flags       = 0;
    return jd_wrap_node(d, idx);
}

static J9_VAL J9_CALL jd_doc_create_text(J9_VM J9_FAR *vm, void J9_FAR *user,
                                         J9_VAL J9_FAR *this_val,
                                         int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    H5_DOC J9_FAR *doc;
    char txt[J9DOM_TEXT_CAP];
    unsigned int idx;
    unsigned int off;
    unsigned int tlen;
    (void)this_val;
    d = (J9DOM_CTX J9_FAR *)user;
    if (!d->doc || !d->doc->nodes) return j9_null();
    doc = d->doc;
    if (doc->node_count >= H5_MAX_NODES) return j9_null();
    txt[0] = '\0';
    if (argc >= 1) j9_to_str(vm, argv[0], txt, (int)sizeof(txt));
    if (!jd_doc_alloc_text(doc, txt, &off, &tlen)) return j9_null();
    idx = doc->node_count++;
    doc->nodes[idx].parent      = H5_NONE;
    doc->nodes[idx].first_child = H5_NONE;
    doc->nodes[idx].last_child  = H5_NONE;
    doc->nodes[idx].next_sib    = H5_NONE;
    doc->nodes[idx].text_off    = off;
    doc->nodes[idx].text_len    = tlen;
    doc->nodes[idx].first_attr  = 0U;
    doc->nodes[idx].attr_count  = 0;
    doc->nodes[idx].tag         = H5_TAG_UNKNOWN;
    doc->nodes[idx].node_type   = H5_NODE_TEXT;
    doc->nodes[idx].flags       = 0;
    return jd_wrap_node(d, idx);
}

static J9_VAL J9_CALL jd_doc_get_body(J9_VM J9_FAR *vm, void J9_FAR *user,
                                      J9_VAL J9_FAR *this_val,
                                      int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int i;
    (void)vm;
    (void)this_val;
    (void)argc;
    (void)argv;
    d = (J9DOM_CTX J9_FAR *)user;
    if (!d->doc || !d->doc->nodes) return j9_null();
    for (i = 0U; i < d->doc->node_count; i++) {
        if (d->doc->nodes[i].node_type == H5_NODE_ELEM &&
            d->doc->nodes[i].tag == H5_TAG_BODY) {
            return jd_wrap_node(d, i);
        }
    }
    return j9_null();
}

static J9_VAL J9_CALL jd_doc_get_docelem(J9_VM J9_FAR *vm, void J9_FAR *user,
                                         J9_VAL J9_FAR *this_val,
                                         int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    unsigned int i;
    (void)vm;
    (void)this_val;
    (void)argc;
    (void)argv;
    d = (J9DOM_CTX J9_FAR *)user;
    if (!d->doc || !d->doc->nodes) return j9_null();
    for (i = 0U; i < d->doc->node_count; i++) {
        if (d->doc->nodes[i].node_type == H5_NODE_ELEM &&
            d->doc->nodes[i].tag == H5_TAG_HTML) {
            return jd_wrap_node(d, i);
        }
    }
    return j9_null();
}

static J9_VAL J9_CALL jd_doc_get_title(J9_VM J9_FAR *vm, void J9_FAR *user,
                                       J9_VAL J9_FAR *this_val,
                                       int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    (void)this_val;
    (void)argc;
    (void)argv;
    d = (J9DOM_CTX J9_FAR *)user;
    if (!d->doc) return j9_str(vm, "");
    return j9_str(vm, d->doc->title);
}

static J9_VAL J9_CALL jd_doc_set_title(J9_VM J9_FAR *vm, void J9_FAR *user,
                                       J9_VAL J9_FAR *this_val,
                                       int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    char buf[96];
    (void)this_val;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1) return j9_undef();
    j9_to_str(vm, argv[0], buf, (int)sizeof(buf));
    if (d->doc) {
        jd_fstrcpy(d->doc->title, (int)sizeof(d->doc->title), buf);
    }
    if (d->title_fn) {
        d->title_fn(d->user, buf);
    }
    return argv[0];
}

/* ---------- Timers (setTimeout / setInterval / clear*) ---------- */

static J9_VAL jd_schedule_timer(J9DOM_CTX J9_FAR *d, J9_VM J9_FAR *vm,
                                int argc, J9_VAL J9_FAR *argv, int repeat)
{
    long ms;
    unsigned long delay;
    unsigned int i;
    unsigned int tid;

    if (argc < 1) return j9_num(0L);
    if (argv[0].type != J9_FN && argv[0].type != J9_NFN) return j9_num(0L);
    ms = (argc >= 2) ? j9_to_num(vm, argv[1]) : 0L;
    if (ms < 0L) ms = 0L;
    delay = (unsigned long)ms;
    if (repeat && delay == 0UL) delay = 10UL;

    tid = 0U;
    if (jd_lock(d)) {
        for (i = 0U; i < J9DOM_MAX_TIMERS; i++) {
            if (!d->timers[i].active) {
                tid = d->next_timer_id++;
                if (tid == 0U) tid = d->next_timer_id++;
                d->timers[i].id = tid;
                d->timers[i].active = 1;
                d->timers[i].repeat = (unsigned char)(repeat ? 1 : 0);
                d->timers[i].interval_ms = delay;
                d->timers[i].next_ms = d->last_now_ms + delay;
                d->timers[i].fn = argv[0];
                break;
            }
        }
        jd_unlock(d);
    }
    return j9_num((long)tid);
}

static J9_VAL J9_CALL jd_set_timeout(J9_VM J9_FAR *vm, void J9_FAR *user,
                                     J9_VAL J9_FAR *this_val,
                                     int argc, J9_VAL J9_FAR *argv)
{
    (void)this_val;
    return jd_schedule_timer((J9DOM_CTX J9_FAR *)user, vm, argc, argv, 0);
}

static J9_VAL J9_CALL jd_set_interval(J9_VM J9_FAR *vm, void J9_FAR *user,
                                      J9_VAL J9_FAR *this_val,
                                      int argc, J9_VAL J9_FAR *argv)
{
    (void)this_val;
    return jd_schedule_timer((J9DOM_CTX J9_FAR *)user, vm, argc, argv, 1);
}

static J9_VAL J9_CALL jd_clear_timer(J9_VM J9_FAR *vm, void J9_FAR *user,
                                     J9_VAL J9_FAR *this_val,
                                     int argc, J9_VAL J9_FAR *argv)
{
    J9DOM_CTX J9_FAR *d;
    long id;
    unsigned int i;
    (void)this_val;
    d = (J9DOM_CTX J9_FAR *)user;
    if (argc < 1) return j9_undef();
    id = j9_to_num(vm, argv[0]);
    if (id <= 0L) return j9_undef();
    if (jd_lock(d)) {
        for (i = 0U; i < J9DOM_MAX_TIMERS; i++) {
            if (d->timers[i].active && d->timers[i].id == (unsigned int)id) {
                d->timers[i].active = 0;
                break;
            }
        }
        jd_unlock(d);
    }
    return j9_undef();
}

/* ---------- Public API ---------- */

int j9dom_attach(J9DOM_CTX J9_FAR *d, J9_VM J9_FAR *vm, H5_DOC J9_FAR *doc,
                 void J9_FAR *user, J9DOM_DIRTY_FN dirty_fn,
                 J9DOM_TITLE_FN title_fn)
{
    int doc_obj;
    int win_obj;
    J9_VAL dv;
    J9_VAL wv;
    J9_VAL tmp;

    if (!d || !vm) return -1;
    jd_fmemset(d, 0, sizeof(J9DOM_CTX));
    if (!jd_ensure_alloc(d)) return -1;

    d->vm            = vm;
    d->doc           = doc;
    d->user          = user;
    d->dirty_fn      = dirty_fn;
    d->title_fn      = title_fn;
    d->next_timer_id = 1U;
    d->last_now_ms   = 0UL;
    d->doc_obj       = -1;
    d->win_obj       = -1;

    /* Create document object */
    doc_obj = j9_new_obj(vm);
    if (doc_obj < 0) return -1;
    d->doc_obj = doc_obj;
    j9_def_native(vm, doc_obj, "getElementById",   jd_doc_get_by_id,   d);
    j9_def_native(vm, doc_obj, "querySelector",    jd_query_one_cb,    d);
    j9_def_native(vm, doc_obj, "querySelectorAll", jd_query_all_cb,    d);
    j9_def_native(vm, doc_obj, "createElement",    jd_doc_create_el,   d);
    j9_def_native(vm, doc_obj, "createTextNode",   jd_doc_create_text, d);
    j9_def_native(vm, doc_obj, "addEventListener", jd_el_add_listener, d);
    j9_def_native(vm, doc_obj, "removeEventListener", jd_el_remove_listener, d);
    j9_set_getter_setter(vm, doc_obj, "body",            jd_doc_get_body,    0,                d);
    j9_set_getter_setter(vm, doc_obj, "documentElement", jd_doc_get_docelem, 0,                d);
    j9_set_getter_setter(vm, doc_obj, "title",           jd_doc_get_title,   jd_doc_set_title, d);

    /* Cache reusable native method handles for element & classList wrappers */
    {
        int proto;
        proto = j9_new_obj(vm);
        if (proto >= 0) {
            j9_def_native(vm, proto, "ga", jd_el_get_attr,        d);
            j9_def_native(vm, proto, "sa", jd_el_set_attr,        d);
            j9_def_native(vm, proto, "ac", jd_el_append_child,    d);
            j9_def_native(vm, proto, "al", jd_el_add_listener,    d);
            j9_def_native(vm, proto, "rl", jd_el_remove_listener, d);
            j9_def_native(vm, proto, "q1", jd_query_one_cb,       d);
            j9_def_native(vm, proto, "qa", jd_query_all_cb,       d);
            j9_def_native(vm, proto, "ca", jd_cl_add,             d);
            j9_def_native(vm, proto, "cr", jd_cl_remove,          d);
            j9_def_native(vm, proto, "ct", jd_cl_toggle,          d);
            j9_def_native(vm, proto, "cc", jd_cl_contains,        d);
            d->fn_get_attr     = j9_obj_get(vm, proto, "ga");
            d->fn_set_attr     = j9_obj_get(vm, proto, "sa");
            d->fn_append_child = j9_obj_get(vm, proto, "ac");
            d->fn_add_listener = j9_obj_get(vm, proto, "al");
            d->fn_rm_listener  = j9_obj_get(vm, proto, "rl");
            d->fn_query_one    = j9_obj_get(vm, proto, "q1");
            d->fn_query_all    = j9_obj_get(vm, proto, "qa");
            d->fn_cl_add       = j9_obj_get(vm, proto, "ca");
            d->fn_cl_remove    = j9_obj_get(vm, proto, "cr");
            d->fn_cl_toggle    = j9_obj_get(vm, proto, "ct");
            d->fn_cl_contains  = j9_obj_get(vm, proto, "cc");
        }
    }

    dv.type = J9_OBJ; dv.flags = 0; dv.len = 0; dv.i = (long)doc_obj;
    j9_def_global(vm, "document", dv);

    /* Expose timers on global scope */
    j9_def_native(vm, -1, "setTimeout",    jd_set_timeout,  d);
    j9_def_native(vm, -1, "setInterval",   jd_set_interval, d);
    j9_def_native(vm, -1, "clearTimeout",  jd_clear_timer,  d);
    j9_def_native(vm, -1, "clearInterval", jd_clear_timer,  d);

    /* Create window object mirroring globals */
    win_obj = j9_new_obj(vm);
    if (win_obj >= 0) {
        d->win_obj = win_obj;
        j9_obj_set(vm, win_obj, "document", dv);
        j9_def_native(vm, win_obj, "setTimeout",    jd_set_timeout,  d);
        j9_def_native(vm, win_obj, "setInterval",   jd_set_interval, d);
        j9_def_native(vm, win_obj, "clearTimeout",  jd_clear_timer,  d);
        j9_def_native(vm, win_obj, "clearInterval", jd_clear_timer,  d);
        tmp = j9_get_global(vm, "alert");
        if (tmp.type != J9_UNDEF) j9_obj_set(vm, win_obj, "alert", tmp);
        tmp = j9_get_global(vm, "console");
        if (tmp.type != J9_UNDEF) j9_obj_set(vm, win_obj, "console", tmp);
        wv.type = J9_OBJ; wv.flags = 0; wv.len = 0; wv.i = (long)win_obj;
        j9_obj_set(vm, win_obj, "window", wv);
        j9_def_global(vm, "window", wv);
    }

    return 0;
}

void j9dom_free(J9DOM_CTX J9_FAR *d)
{
    if (!d) return;
    while (d->lock_depth > 0) jd_unlock(d);
    jd_gfree(d->h_listeners);
    jd_gfree(d->h_timers);
    jd_gfree(d->h_style_ov);
    jd_gfree(d->h_text_ov);
    jd_gfree(d->h_wrappers);
    d->h_listeners = 0;
    d->h_timers    = 0;
    d->h_style_ov  = 0;
    d->h_text_ov   = 0;
    d->h_wrappers  = 0;
    d->allocated   = 0;
}

void j9dom_reset(J9DOM_CTX J9_FAR *d)
{
    if (!d || !d->allocated) return;
    if (jd_lock(d)) {
        jd_fmemset(d->listeners, 0, (unsigned long)J9DOM_MAX_LISTENERS * sizeof(J9DOM_LISTENER));
        jd_fmemset(d->timers,    0, (unsigned long)J9DOM_MAX_TIMERS * sizeof(J9DOM_TIMER));
        jd_fmemset(d->style_ov,  0, (unsigned long)J9DOM_MAX_STYLE_OV * sizeof(J9DOM_STYLE_OV));
        jd_fmemset(d->text_ov,   0, (unsigned long)J9DOM_MAX_TEXT_OV * sizeof(J9DOM_TEXT_OV));
        jd_fmemset(d->wrappers,  0, (unsigned long)J9DOM_MAX_WRAPPERS * sizeof(J9DOM_WRAPPER));
        jd_unlock(d);
    }
    d->next_timer_id = 1U;
    d->dirty_flag    = 0;
}

int j9dom_fire_event(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                     const char J9_FAR *type)
{
    J9_VAL fns[16];
    unsigned int targets[16];
    int count;
    unsigned int cur;
    unsigned int i;
    int hops;
    int fired;
    int evt_obj;
    J9_VAL evt_val;
    J9_VAL out_val;
    J9_VAL this_val;

    if (!d || !d->vm || !d->doc || !d->doc->nodes || !type || !type[0]) return 0;
    if (node_idx >= d->doc->node_count) return 0;

    count = 0;
    if (jd_lock(d)) {
        cur = node_idx;
        hops = 0;
        while (hops < 24 && count < 16) {
            for (i = 0U; i < J9DOM_MAX_LISTENERS && count < 16; i++) {
                if (d->listeners[i].used &&
                    d->listeners[i].node_idx == cur &&
                    jd_ci_eq(d->listeners[i].type, type)) {
                    fns[count] = d->listeners[i].fn;
                    targets[count] = cur;
                    count++;
                }
            }
            if (cur == 0U || cur >= d->doc->node_count) break;
            cur = d->doc->nodes[cur].parent;
            if (cur == H5_NONE) break;
            hops++;
        }
        jd_unlock(d);
    }

    if (count == 0) return 0;

    evt_obj = j9_new_obj(d->vm);
    if (evt_obj >= 0) {
        j9_obj_set(d->vm, evt_obj, "type", j9_str(d->vm, type));
        j9_obj_set(d->vm, evt_obj, "target", jd_wrap_node(d, node_idx));
        evt_val.type = J9_OBJ; evt_val.flags = 0; evt_val.len = 0; evt_val.i = (long)evt_obj;
    } else {
        evt_val = j9_undef();
    }

    fired = 0;
    for (i = 0U; i < (unsigned int)count; i++) {
        this_val = jd_wrap_node(d, targets[i]);
        if (evt_obj >= 0) {
            j9_obj_set(d->vm, evt_obj, "currentTarget", this_val);
        }
        out_val = j9_undef();
        if (j9_call(d->vm, fns[i], this_val, 1, &evt_val, &out_val) == 0) {
            fired++;
        }
    }
    return fired;
}

int j9dom_fire_click(J9DOM_CTX J9_FAR *d, unsigned int node_idx)
{
    return j9dom_fire_event(d, node_idx, "click");
}

int j9dom_tick(J9DOM_CTX J9_FAR *d, unsigned long now_ms)
{
    J9_VAL fns[16];
    int count;
    int ran;
    unsigned int i;
    J9_VAL out_val;

    if (!d || !d->vm || !d->allocated) return 0;
    d->last_now_ms = now_ms;

    count = 0;
    if (jd_lock(d)) {
        for (i = 0U; i < J9DOM_MAX_TIMERS && count < 16; i++) {
            if (!d->timers[i].active) continue;
            if ((long)(now_ms - d->timers[i].next_ms) >= 0L) {
                fns[count++] = d->timers[i].fn;
                if (d->timers[i].repeat) {
                    d->timers[i].next_ms = now_ms + d->timers[i].interval_ms;
                } else {
                    d->timers[i].active = 0;
                }
            }
        }
        jd_unlock(d);
    }

    ran = 0;
    for (i = 0U; i < (unsigned int)count; i++) {
        out_val = j9_undef();
        if (j9_call(d->vm, fns[i], j9_undef(), 0, 0, &out_val) == 0) {
            ran++;
        }
    }
    return ran;
}

int j9dom_style_override(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                         char J9_FAR *out, int out_max)
{
    J9DOM_STYLE_OV J9_FAR *ov;
    int found;
    if (!out || out_max <= 0) return 0;
    out[0] = '\0';
    if (!d || !d->allocated) return 0;
    found = 0;
    if (jd_lock(d)) {
        ov = jd_find_style_ov(d, node_idx, 0);
        if (ov) {
            jd_fstrcpy(out, out_max, ov->css);
            found = 1;
        }
        jd_unlock(d);
    }
    return found;
}

int j9dom_text_override(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                        char J9_FAR *out, int out_max)
{
    J9DOM_TEXT_OV J9_FAR *ov;
    int found;
    if (!out || out_max <= 0) return 0;
    out[0] = '\0';
    if (!d || !d->allocated) return 0;
    found = 0;
    if (jd_lock(d)) {
        ov = jd_find_text_ov(d, node_idx, 0);
        if (ov) {
            jd_fstrcpy(out, out_max, ov->text);
            found = 1;
        }
        jd_unlock(d);
    }
    return found;
}

int j9dom_find_by_id(J9DOM_CTX J9_FAR *d, const char J9_FAR *id)
{
    unsigned int i;
    if (!d || !d->doc || !d->doc->nodes || !id || !id[0]) return -1;
    for (i = 0U; i < d->doc->node_count; i++) {
        if (d->doc->nodes[i].node_type == H5_NODE_ELEM &&
            h5_node_has_id(d->doc, i, id)) {
            return (int)i;
        }
    }
    return -1;
}

int j9dom_find_by_selector(J9DOM_CTX J9_FAR *d, const char J9_FAR *sel)
{
    unsigned int i;
    if (!d || !d->doc || !d->doc->nodes || !sel || !sel[0]) return -1;
    for (i = 1U; i < d->doc->node_count; i++) {
        if (jd_match_sel(d->doc, i, sel)) return (int)i;
    }
    return -1;
}

int j9dom_has_listener(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                       const char J9_FAR *type)
{
    unsigned int cur;
    unsigned int i;
    int hops;
    int found;
    if (!d || !d->doc || !d->doc->nodes || !type || !type[0]) return 0;
    found = 0;
    if (jd_lock(d)) {
        cur = node_idx;
        hops = 0;
        while (hops < 24 && !found) {
            for (i = 0U; i < J9DOM_MAX_LISTENERS; i++) {
                if (d->listeners[i].used &&
                    d->listeners[i].node_idx == cur &&
                    jd_ci_eq(d->listeners[i].type, type)) {
                    found = 1;
                    break;
                }
            }
            if (cur == 0U || cur >= d->doc->node_count) break;
            cur = d->doc->nodes[cur].parent;
            if (cur == H5_NONE) break;
            hops++;
        }
        jd_unlock(d);
    }
    return found;
}
