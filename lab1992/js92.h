#ifndef JS92_H
#define JS92_H

/*
 * js92.h - Clean-room ANSI C89 / 16-bit MSC 6.0 JavaScript engine (JS92)
 *          Far-memory pools (<64KB each), signed 32-bit integer math (zero FPU),
 *          execution gas guard, native C callbacks, and getter/setter hooks.
 */

#if defined(_MSC_VER) && defined(M_I86)
#include <windows.h>
#define J9_FAR far
#define J9_CALL FAR
#else
#include <stdlib.h>
#if !defined(HTML5_92_H) && !defined(CSS92_H)
typedef void *HGLOBAL;
#endif
#define J9_FAR
#define J9_CALL
#endif

/* Tagged value types */
#define J9_UNDEF 0
#define J9_NULL  1
#define J9_BOOL  2
#define J9_NUM   3  /* signed 32-bit long integer (no FPU!) */
#define J9_STR   4  /* i = offset into far str pool, len = byte length */
#define J9_OBJ   5  /* i = object pool index */
#define J9_ARR   6  /* i = array pool index */
#define J9_FN    7  /* i = JS function pool index */
#define J9_NFN   8  /* i = native C callback pool index */

/* Pool sentinel */
#define J9_NONE  0xFFFFU

/* Default execution step limit (prevents Win 3.1 freeze on infinite loops) */
#define J9_DEFAULT_GAS 200000UL

typedef struct {
    unsigned char type;
    unsigned char flags;
    unsigned int len;
    long i;
} J9_VAL;

typedef struct J9_VM J9_VM;

typedef J9_VAL (J9_CALL *J9_NATIVE_FN)(
    J9_VM J9_FAR *vm,
    void J9_FAR *user,
    J9_VAL J9_FAR *this_val,
    int argc,
    J9_VAL J9_FAR *argv
);

typedef void (J9_CALL *J9_LOG_FN)(
    void J9_FAR *user,
    const char J9_FAR *msg
);

/* VM state (~240 bytes; all pools allocated in far memory <64KB each) */
struct J9_VM {
    HGLOBAL h_src;
    HGLOBAL h_str;
    HGLOBAL h_objs;
    HGLOBAL h_props;
    HGLOBAL h_accs;
    HGLOBAL h_arrs;
    HGLOBAL h_aelems;
    HGLOBAL h_fns;
    HGLOBAL h_nfns;
    HGLOBAL h_scopes;
    HGLOBAL h_binds;
    HGLOBAL h_args;
    HGLOBAL h_scratch;

    char J9_FAR *src_pool;
    char J9_FAR *str_pool;
    void J9_FAR *objs;
    void J9_FAR *props;
    void J9_FAR *accs;
    void J9_FAR *arrs;
    void J9_FAR *aelems;
    void J9_FAR *fns;
    void J9_FAR *nfns;
    void J9_FAR *scopes;
    void J9_FAR *binds;
    J9_VAL J9_FAR *args;
    char J9_FAR *scratch;

    unsigned int src_len;
    unsigned int str_len;
    unsigned int n_objs;
    unsigned int n_props;
    unsigned int n_accs;
    unsigned int n_arrs;
    unsigned int n_aelems;
    unsigned int n_fns;
    unsigned int n_nfns;
    unsigned int n_scopes;
    unsigned int n_binds;
    unsigned int n_args;

    unsigned int cur_scope;
    int global_obj;

    unsigned long steps;
    unsigned long max_steps;
    unsigned long rng_state;

    unsigned char flow;
    unsigned char in_call_depth;
    J9_VAL flow_val;

    void J9_FAR *io_user;
    J9_LOG_FN log_fn;
    J9_LOG_FN alert_fn;

    char err[128];
};

/* Lifecycle & configuration */
int j9_init(J9_VM J9_FAR *vm);
void j9_free(J9_VM J9_FAR *vm);
void j9_reset(J9_VM J9_FAR *vm);
void j9_set_gas(J9_VM J9_FAR *vm, unsigned long max_steps);
void j9_set_io(J9_VM J9_FAR *vm, void J9_FAR *user, J9_LOG_FN log_fn, J9_LOG_FN alert_fn);

/* Value constructors & conversions */
J9_VAL j9_undef(void);
J9_VAL j9_null(void);
J9_VAL j9_bool(int b);
J9_VAL j9_num(long n);
J9_VAL j9_str(J9_VM J9_FAR *vm, const char J9_FAR *s);
J9_VAL j9_strn(J9_VM J9_FAR *vm, const char J9_FAR *s, unsigned int len);

int j9_to_str(J9_VM J9_FAR *vm, J9_VAL v, char J9_FAR *out, int out_max);
long j9_to_num(J9_VM J9_FAR *vm, J9_VAL v);
int j9_to_bool(J9_VM J9_FAR *vm, J9_VAL v);

/* Objects & arrays */
int j9_new_obj(J9_VM J9_FAR *vm);
int j9_new_arr(J9_VM J9_FAR *vm);
void j9_obj_set(J9_VM J9_FAR *vm, int obj, const char J9_FAR *key, J9_VAL val);
J9_VAL j9_obj_get(J9_VM J9_FAR *vm, int obj, const char J9_FAR *key);
void j9_obj_set_tag(J9_VM J9_FAR *vm, int obj, long tag);
long j9_obj_get_tag(J9_VM J9_FAR *vm, int obj);
void j9_set_getter_setter(J9_VM J9_FAR *vm, int obj, const char J9_FAR *key,
                          J9_NATIVE_FN getter, J9_NATIVE_FN setter, void J9_FAR *user);

void j9_arr_push(J9_VM J9_FAR *vm, int arr, J9_VAL val);
int j9_arr_len(J9_VM J9_FAR *vm, int arr);
J9_VAL j9_arr_get(J9_VM J9_FAR *vm, int arr, int idx);

/* Globals & native callbacks */
void j9_def_global(J9_VM J9_FAR *vm, const char J9_FAR *name, J9_VAL val);
J9_VAL j9_get_global(J9_VM J9_FAR *vm, const char J9_FAR *name);
void j9_def_native(J9_VM J9_FAR *vm, int obj, const char J9_FAR *name,
                   J9_NATIVE_FN fn, void J9_FAR *user);

/* Evaluation & invocation */
int j9_eval(J9_VM J9_FAR *vm, const char J9_FAR *src, unsigned int len, J9_VAL J9_FAR *out_val);
int j9_call(J9_VM J9_FAR *vm, J9_VAL fn_val, J9_VAL this_val,
            int argc, J9_VAL J9_FAR *argv, J9_VAL J9_FAR *out_val);

/* Diagnostics */
const char J9_FAR *j9_err(J9_VM J9_FAR *vm);
unsigned long j9_steps(J9_VM J9_FAR *vm);

#endif /* JS92_H */
