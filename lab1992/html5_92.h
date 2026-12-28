#ifndef HTML5_92_H
#define HTML5_92_H

/*
 * html5_92.h - Pure ANSI C89 HTML5 tokenizer and far-memory DOM tree
 *              for 16-bit Windows 3.1 (MSC 6.0 -AM) and host testing.
 */

#if defined(_MSC_VER) && defined(M_I86)
#include <windows.h>
#define H5_FAR far
#define H5_CALL FAR
#else
#include <stdlib.h>
typedef void *HGLOBAL;
#define H5_FAR
#define H5_CALL
#endif

#define H5_NONE           0xFFFFU
#define H5_MAX_NODES      1024U
#define H5_MAX_ATTRS      1600U
#define H5_TEXT_CAP       49152U
#define H5_ATTR_POOL_CAP  32768U
#define H5_CSS_CAP        49152U
#define H5_JS_CAP         32768U

/* Node types */
#define H5_NODE_DOC       0
#define H5_NODE_ELEM      1
#define H5_NODE_TEXT      2

/* Node flags */
#define H5_FLAG_HAS_ID    0x01
#define H5_FLAG_HAS_CLS   0x02
#define H5_FLAG_HAS_STYLE 0x04
#define H5_FLAG_PRE       0x08

/* Tag IDs */
#define H5_TAG_UNKNOWN    0
#define H5_TAG_HTML       1
#define H5_TAG_HEAD       2
#define H5_TAG_TITLE      3
#define H5_TAG_META       4
#define H5_TAG_LINK       5
#define H5_TAG_STYLE      6
#define H5_TAG_BODY       7
#define H5_TAG_HEADER     8
#define H5_TAG_NAV        9
#define H5_TAG_MAIN       10
#define H5_TAG_ARTICLE    11
#define H5_TAG_SECTION    12
#define H5_TAG_ASIDE      13
#define H5_TAG_FOOTER     14
#define H5_TAG_FIGURE     15
#define H5_TAG_FIGCAPTION 16
#define H5_TAG_H1         17
#define H5_TAG_H2         18
#define H5_TAG_H3         19
#define H5_TAG_H4         20
#define H5_TAG_H5         21
#define H5_TAG_H6         22
#define H5_TAG_P          23
#define H5_TAG_DIV        24
#define H5_TAG_SPAN       25
#define H5_TAG_A          26
#define H5_TAG_UL         27
#define H5_TAG_OL         28
#define H5_TAG_LI         29
#define H5_TAG_DL         30
#define H5_TAG_DT         31
#define H5_TAG_DD         32
#define H5_TAG_TABLE      33
#define H5_TAG_THEAD      34
#define H5_TAG_TBODY      35
#define H5_TAG_TFOOT      36
#define H5_TAG_TR         37
#define H5_TAG_TH         38
#define H5_TAG_TD         39
#define H5_TAG_FORM       40
#define H5_TAG_INPUT      41
#define H5_TAG_BUTTON     42
#define H5_TAG_TEXTAREA   43
#define H5_TAG_SELECT     44
#define H5_TAG_OPTION     45
#define H5_TAG_LABEL      46
#define H5_TAG_CODE       47
#define H5_TAG_KBD        48
#define H5_TAG_SAMP       49
#define H5_TAG_TT         50
#define H5_TAG_PRE        51
#define H5_TAG_BLOCKQUOTE 52
#define H5_TAG_HR         53
#define H5_TAG_BR         54
#define H5_TAG_IMG        55
#define H5_TAG_STRONG     56
#define H5_TAG_B          57
#define H5_TAG_EM         58
#define H5_TAG_I          59
#define H5_TAG_U          60
#define H5_TAG_SMALL      61
#define H5_TAG_MARK       62
#define H5_TAG_SUB        63
#define H5_TAG_SUP        64
#define H5_TAG_DETAILS    65
#define H5_TAG_SUMMARY    66
#define H5_TAG_CENTER     67
#define H5_TAG_SCRIPT     68
#define H5_TAG_TEMPLATE   69
#define H5_TAG_SVG        70
#define H5_TAG_NOSCRIPT   71
#define H5_TAG_COUNT      72

/* Stored attribute keys */
#define H5_ATTR_ID          1
#define H5_ATTR_CLASS       2
#define H5_ATTR_STYLE       3
#define H5_ATTR_HREF        4
#define H5_ATTR_SRC         5
#define H5_ATTR_ALT         6
#define H5_ATTR_TYPE        7
#define H5_ATTR_PLACEHOLDER 8
#define H5_ATTR_VALUE       9
#define H5_ATTR_ARIA_LABEL  10
#define H5_ATTR_TITLE       11
#define H5_ATTR_COLSPAN     12
#define H5_ATTR_WIDTH       13
#define H5_ATTR_HEIGHT      14
#define H5_ATTR_DATA        15
#define H5_ATTR_HIDDEN      16
#define H5_ATTR_ONCLICK     17
#define H5_ATTR_BORDER      18
#define H5_ATTR_ALIGN       19
#define H5_ATTR_BGCOLOR     20
#define H5_ATTR_CELLPADDING 21
#define H5_ATTR_ACTION      22
#define H5_ATTR_NAME        23

typedef struct {
    unsigned int  parent;
    unsigned int  first_child;
    unsigned int  last_child;
    unsigned int  next_sib;
    unsigned int  text_off;
    unsigned int  text_len;
    unsigned int  first_attr;
    unsigned char attr_count;
    unsigned char tag;
    unsigned char node_type;
    unsigned char flags;
} H5_NODE;

typedef struct {
    unsigned int  val_off;
    unsigned int  val_len;
    unsigned char key;
    unsigned char pad;
} H5_ATTR;

typedef struct {
    HGLOBAL h_nodes;
    HGLOBAL h_attrs;
    HGLOBAL h_text;
    HGLOBAL h_attr_pool;
    HGLOBAL h_css;
    H5_NODE H5_FAR *nodes;
    H5_ATTR H5_FAR *attrs;
    char H5_FAR *text;
    char H5_FAR *attr_pool;
    char H5_FAR *css;
    unsigned int node_count;
    unsigned int attr_count;
    unsigned int text_used;
    unsigned int attr_pool_used;
    unsigned int css_used;
    int css_style_blocks;
    int has_doctype;
    int has_html_tag;
    int nodes_truncated;
    int css_truncated;
    int visible_chars;
    char title[96];
    char meta_desc[256];
} H5_DOC;

typedef unsigned char (H5_CALL *H5_READ_BYTE_FN)(unsigned long pos);

int  h5_init(H5_DOC H5_FAR *doc);
void h5_free(H5_DOC H5_FAR *doc);
int  h5_lock(H5_DOC H5_FAR *doc);
void h5_unlock(H5_DOC H5_FAR *doc);
void h5_reset(H5_DOC H5_FAR *doc);

int  h5_parse(H5_DOC H5_FAR *doc, H5_READ_BYTE_FN read_fn, unsigned long raw_len);
unsigned int h5_extract_scripts(H5_READ_BYTE_FN read_fn, unsigned long raw_len,
                                char H5_FAR *out_js, unsigned int max_js,
                                int H5_FAR *out_count);

unsigned char h5_lookup_tag(const char H5_FAR *name);
int  h5_get_attr(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                 unsigned char key, char H5_FAR *out, int out_max);
int  h5_has_attr(const H5_DOC H5_FAR *doc, unsigned int node_idx, unsigned char key);
int  h5_node_has_class(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                       const char H5_FAR *cls_name);
int  h5_node_has_id(const H5_DOC H5_FAR *doc, unsigned int node_idx,
                    const char H5_FAR *id_name);
void h5_decode_entity(const char H5_FAR *ent, char *out, int *out_len, int out_max);
void h5_map_codepoint(unsigned long cp, char *out, int *out_len, int out_max);
void h5_decode_str_inplace(char H5_FAR *s);

#endif
