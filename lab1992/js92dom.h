#ifndef JS92DOM_H
#define JS92DOM_H

/*
 * js92dom.h - Live DOM + CSSOM + Events + Timer bridge between JS92
 *             and HTML5_92 / CSS92 for 16-bit Windows 3.1 (MSC 6.0 -AM)
 *             and host ANSI C89 testing.
 *
 * Pure ANSI C89, zero floats, far-memory tables (< 64 KB each).
 */

#include "html5_92.h"
#include "js92.h"

#define J9DOM_MAX_LISTENERS  96U
#define J9DOM_MAX_TIMERS     32U
#define J9DOM_MAX_STYLE_OV   64U
#define J9DOM_MAX_TEXT_OV    64U
#define J9DOM_MAX_WRAPPERS   96U
#define J9DOM_STYLE_CAP      224
#define J9DOM_TEXT_CAP       192

typedef void (J9_CALL *J9DOM_DIRTY_FN)(void J9_FAR *user);
typedef void (J9_CALL *J9DOM_TITLE_FN)(void J9_FAR *user, const char J9_FAR *title);

typedef struct {
    unsigned int  node_idx;
    unsigned char used;
    unsigned char pad;
    char          type[16];
    J9_VAL        fn;
} J9DOM_LISTENER;

typedef struct {
    unsigned int  id;
    unsigned char active;
    unsigned char repeat;
    unsigned long next_ms;
    unsigned long interval_ms;
    J9_VAL        fn;
} J9DOM_TIMER;

typedef struct {
    unsigned int  node_idx;
    unsigned char used;
    unsigned char pad;
    char          css[J9DOM_STYLE_CAP];
} J9DOM_STYLE_OV;

typedef struct {
    unsigned int  node_idx;
    unsigned char used;
    unsigned char pad;
    char          text[J9DOM_TEXT_CAP];
} J9DOM_TEXT_OV;

typedef struct {
    unsigned int  node_idx;
    int           obj_idx;
    unsigned char used;
    unsigned char pad;
} J9DOM_WRAPPER;

typedef struct J9DOM_CTX {
    HGLOBAL        h_listeners;
    HGLOBAL        h_timers;
    HGLOBAL        h_style_ov;
    HGLOBAL        h_text_ov;
    HGLOBAL        h_wrappers;

    J9DOM_LISTENER J9_FAR *listeners;
    J9DOM_TIMER    J9_FAR *timers;
    J9DOM_STYLE_OV J9_FAR *style_ov;
    J9DOM_TEXT_OV  J9_FAR *text_ov;
    J9DOM_WRAPPER  J9_FAR *wrappers;

    J9_VM          J9_FAR *vm;
    H5_DOC         J9_FAR *doc;
    void           J9_FAR *user;
    J9DOM_DIRTY_FN dirty_fn;
    J9DOM_TITLE_FN title_fn;

    unsigned int   next_timer_id;
    unsigned long  last_now_ms;
    int            doc_obj;
    int            win_obj;
    int            lock_depth;
    int            dirty_flag;
    int            allocated;

    J9_VAL         fn_get_attr;
    J9_VAL         fn_set_attr;
    J9_VAL         fn_append_child;
    J9_VAL         fn_add_listener;
    J9_VAL         fn_rm_listener;
    J9_VAL         fn_query_one;
    J9_VAL         fn_query_all;
    J9_VAL         fn_cl_add;
    J9_VAL         fn_cl_remove;
    J9_VAL         fn_cl_toggle;
    J9_VAL         fn_cl_contains;
} J9DOM_CTX;

int  j9dom_attach(J9DOM_CTX J9_FAR *d, J9_VM J9_FAR *vm, H5_DOC J9_FAR *doc,
                  void J9_FAR *user, J9DOM_DIRTY_FN dirty_fn,
                  J9DOM_TITLE_FN title_fn);
void j9dom_free(J9DOM_CTX J9_FAR *d);
void j9dom_reset(J9DOM_CTX J9_FAR *d);

int  j9dom_fire_click(J9DOM_CTX J9_FAR *d, unsigned int node_idx);
int  j9dom_fire_event(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                      const char J9_FAR *type);
int  j9dom_tick(J9DOM_CTX J9_FAR *d, unsigned long now_ms);

int  j9dom_style_override(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                          char J9_FAR *out, int out_max);
int  j9dom_text_override(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                         char J9_FAR *out, int out_max);

int  j9dom_find_by_id(J9DOM_CTX J9_FAR *d, const char J9_FAR *id);
int  j9dom_find_by_selector(J9DOM_CTX J9_FAR *d, const char J9_FAR *sel);
int  j9dom_has_listener(J9DOM_CTX J9_FAR *d, unsigned int node_idx,
                        const char J9_FAR *type);

#endif
