#ifndef CSS92_H
#define CSS92_H

/*
 * css92.h - Pure ANSI C89 CSS1/2/3-subset parser, cascade, custom properties,
 *           and Box + Flex + Table layout engine in far memory.
 */

#include "html5_92.h"

/* Limits (every GlobalAlloc block strictly < 64 KB) */
#define CSS_MAX_VARS      64U
#define CSS_MAX_RULES     512U
#define CSS_MAX_DECLS     2048U
#define CSS_VAL_POOL_CAP  32768U
#define CSS_MAX_BOXES     1024U
#define CSS_MAX_SPANS     2000U
#define CSS_SPAN_TEXT_CAP 49152U
#define CSS_MAX_PAL_COLS  40U

/* Display values */
#define CSS_DISP_BLOCK        0
#define CSS_DISP_INLINE       1
#define CSS_DISP_INLINE_BLOCK 2
#define CSS_DISP_FLEX         3
#define CSS_DISP_GRID         4
#define CSS_DISP_TABLE        5
#define CSS_DISP_TABLE_ROW    6
#define CSS_DISP_TABLE_CELL   7
#define CSS_DISP_LIST_ITEM    8
#define CSS_DISP_NONE         9

/* justify-content */
#define CSS_JUST_START    0
#define CSS_JUST_CENTER   1
#define CSS_JUST_END      2
#define CSS_JUST_BETWEEN  3
#define CSS_JUST_AROUND   4

/* text-align */
#define CSS_ALIGN_LEFT    0
#define CSS_ALIGN_CENTER  1
#define CSS_ALIGN_RIGHT   2

/* Style flags */
#define CSS_SF_BOLD       0x01
#define CSS_SF_ITALIC     0x02
#define CSS_SF_UNDERLINE  0x04
#define CSS_SF_NO_UL      0x08
#define CSS_SF_MONO       0x10
#define CSS_SF_LIST_NONE  0x20
#define CSS_SF_M_AUTO_LR  0x40
#define CSS_SF_HIDDEN     0x80

/* Extra style flags (CSS_STYLE.extra_flags) */
#define CSS_EF_NOWRAP      0x01
#define CSS_EF_FLOAT_RIGHT 0x02
#define CSS_EF_FLOAT_LEFT  0x04
#define CSS_EF_POS_ABS     0x08
#define CSS_EF_RIGHT_ZERO  0x10

/* Font IDs for GDI / measurement */
#define CSS_FONT_BODY     0
#define CSS_FONT_BOLD     1
#define CSS_FONT_ITALIC   2
#define CSS_FONT_LINK     3
#define CSS_FONT_H1       4
#define CSS_FONT_H2       5
#define CSS_FONT_H3       6
#define CSS_FONT_CODE     7
#define CSS_FONT_SMALL    8
#define CSS_FONT_UI       9
#define CSS_FONT_UI_BOLD  10
#define CSS_FONT_COUNT    11

/* Box kinds */
#define CSS_BOX_NORMAL    0
#define CSS_BOX_HR        1
#define CSS_BOX_IMG       2
#define CSS_BOX_BTN       3
#define CSS_BOX_INPUT     4
#define CSS_BOX_BULLET    5

/* Span kinds */
#define CSS_SP_TEXT       0
#define CSS_SP_BTN        1
#define CSS_SP_INPUT      2
#define CSS_SP_IMG        3

/* Span flags */
#define CSS_SPF_LINK      0x01
#define CSS_SPF_UNDERLINE 0x02
#define CSS_SPF_STRIKE    0x04
#define CSS_SPF_FIXED_Y   0x08

typedef struct {
    unsigned char r;
    unsigned char g;
    unsigned char b;
    unsigned char set; /* 1 = valid color, 0 = unset/transparent */
} CSS_RGB;

typedef struct {
    char name[32];
    char val[64];
} CSS_VAR;

typedef struct {
    unsigned int  id_off;
    unsigned int  cls_off;
    unsigned int  cls2_off;
    unsigned char tag;      /* H5_TAG_* or 0xFF wildcard */
    unsigned char comb;     /* 0=root/self, 1=descendant(' '), 2=child('>') */
} CSS_SEL_PART;

typedef struct {
    CSS_SEL_PART  parts[3];
    unsigned char part_count;
    unsigned char is_root;
    unsigned int  first_decl;
    unsigned int  decl_count;
    unsigned int  spec;
    unsigned int  order;
} CSS_RULE;

typedef struct {
    unsigned int  val_off;
    unsigned int  val_len;
    unsigned char prop;
    unsigned char important;
} CSS_DECL;

typedef struct {
    CSS_RGB       fg;
    CSS_RGB       bg;
    CSS_RGB       bd_col;
    CSS_RGB       bd_left_col;
    int           m[4];     /* T, R, B, L */
    int           p[4];     /* T, R, B, L */
    unsigned char bd_w[4];  /* T, R, B, L */
    unsigned char bd_radius;
    unsigned char font_px;
    unsigned char display;
    unsigned char flex_dir; /* 0=row, 1=col */
    unsigned char justify;
    unsigned char text_align;
    unsigned char gap;
    unsigned char flex_grow;
    unsigned char flags;
    unsigned char extra_flags;
    unsigned char line_h_pct;
    int           width_px;
    int           width_pct;
    int           max_w_px;
    int           height_px;
} CSS_STYLE;

typedef struct {
    int           x;
    int           w;
    long          y;
    int           h;
    CSS_RGB       bg;
    CSS_RGB       bd_col;
    CSS_RGB       bd_left_col;
    unsigned char bd_w[4];
    unsigned char bd_radius;
    unsigned char kind;
    unsigned char flags;
    unsigned char pad;
} CSS_BOX;

typedef struct {
    unsigned int  text_off;
    unsigned int  text_len;
    unsigned int  href_idx;
    int           x;
    long          y;
    int           w;
    int           h;
    CSS_RGB       fg;
    CSS_RGB       bg;
    unsigned char font_id;
    unsigned char kind;
    unsigned char flags;
    unsigned char pad;
} CSS_SPAN;

typedef int          (H5_CALL *CSS_MEASURE_FN)(unsigned char font_id, const char H5_FAR *s, int len);
typedef int          (H5_CALL *CSS_LINE_H_FN)(unsigned char font_id);
typedef unsigned int (H5_CALL *CSS_ADD_LINK_FN)(const char H5_FAR *raw_href);
typedef unsigned char (H5_CALL *CSS_ADD_IMG_FN)(const char H5_FAR *raw_src, int w, int h);

typedef struct {
    HGLOBAL h_vars;
    HGLOBAL h_rules;
    HGLOBAL h_decls;
    HGLOBAL h_vals;
    HGLOBAL h_styles;
    HGLOBAL h_boxes;
    HGLOBAL h_spans;
    HGLOBAL h_span_text;

    CSS_VAR   H5_FAR *vars;
    CSS_RULE  H5_FAR *rules;
    CSS_DECL  H5_FAR *decls;
    char      H5_FAR *vals;
    CSS_STYLE H5_FAR *styles;
    CSS_BOX   H5_FAR *boxes;
    CSS_SPAN  H5_FAR *spans;
    char      H5_FAR *span_text;

    unsigned int var_count;
    unsigned int rule_count;
    unsigned int decl_count;
    unsigned int val_used;
    unsigned int box_count;
    unsigned int span_count;
    unsigned int span_text_used;
    unsigned int rule_order;

    long doc_height;
    int  doc_width;
    int  visible_chars;
    int  styled_boxes;

    CSS_RGB body_bg;
    CSS_RGB pal_cols[CSS_MAX_PAL_COLS];
    unsigned int pal_col_count;

    CSS_MEASURE_FN  measure_fn;
    CSS_LINE_H_FN   line_h_fn;
    CSS_ADD_LINK_FN add_link_fn;
    CSS_ADD_IMG_FN  add_img_fn;
} CSS_CTX;

int  css_init(CSS_CTX H5_FAR *ctx);
void css_free(CSS_CTX H5_FAR *ctx);
int  css_lock(CSS_CTX H5_FAR *ctx);
void css_unlock(CSS_CTX H5_FAR *ctx);
void css_reset(CSS_CTX H5_FAR *ctx);

void css_set_img_cb(CSS_CTX H5_FAR *ctx, CSS_ADD_IMG_FN add_img_fn);

int  css_parse_stylesheet(CSS_CTX H5_FAR *ctx, const char H5_FAR *css, unsigned int len);
int  css_compute_styles(CSS_CTX H5_FAR *ctx, H5_DOC H5_FAR *doc);
int  css_layout(CSS_CTX H5_FAR *ctx, H5_DOC H5_FAR *doc, int view_w,
                CSS_MEASURE_FN measure_fn, CSS_LINE_H_FN line_h_fn,
                CSS_ADD_LINK_FN add_link_fn);

#endif
