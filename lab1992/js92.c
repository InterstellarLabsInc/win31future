/*
 * js92.c - Clean-room ANSI C89 / 16-bit MSC 6.0 JavaScript engine (JS92)
 *
 * Design:
 *   - Direct Pratt precedence-climbing parser/evaluator over far source pool
 *     (zero AST bloat, tiny C call stack safe for Win 3.1 12KB STACKSIZE).
 *   - All pools live in far memory (<64KB each via GlobalAlloc on Win16,
 *     calloc on host). Zero mutable static globals (DGROUP < 1KB).
 *   - Signed 32-bit long integer arithmetic (zero FPU / zero WIN87EM.DLL).
 *   - Gas step guard prevents infinite loops from freezing Windows 3.1.
 */

#include "js92.h"

#if defined(_MSC_VER) && defined(M_I86)
#include <dos.h>
#else
#include <time.h>
#endif

/* ---- Far-memory pool sizes (each strictly < 64 KB) ---- */
#define J9_SRC_CAP      49152U
#define J9_STR_CAP      32768U
#define J9_MAX_OBJS     256U
#define J9_MAX_PROPS    1536U
#define J9_MAX_ACCS     192U
#define J9_MAX_ARRS     128U
#define J9_MAX_AELEMS   1536U
#define J9_MAX_FNS      160U
#define J9_MAX_NFNS     160U
#define J9_MAX_SCOPES   256U
#define J9_MAX_BINDS    1536U
#define J9_MAX_ARGS     256U
#define J9_SCRATCH_CAP  4096U
#define J9_MAX_DEPTH    40U

/* Flow states */
#define J9_FLOW_NONE     0
#define J9_FLOW_RETURN   1
#define J9_FLOW_BREAK    2
#define J9_FLOW_CONTINUE 3
#define J9_FLOW_THROW    4
#define J9_FLOW_ERR      5
#define J9_FLOW_GAS      6

/* Property flags */
#define J9_PF_ACC        0x01
#define J9_PF_CONST      0x02

/* L-value kinds */
#define J9_LV_NONE       0
#define J9_LV_BIND       1
#define J9_LV_PROP       2
#define J9_LV_ARR        3

/* Tokens */
#define TK_EOF      0
#define TK_NUM      1
#define TK_STR      2
#define TK_TPL      3
#define TK_ID       4
#define TK_LP       5   /* ( */
#define TK_RP       6   /* ) */
#define TK_LB       7   /* { */
#define TK_RB       8   /* } */
#define TK_LK       9   /* [ */
#define TK_RK       10  /* ] */
#define TK_COMMA    11
#define TK_SEMI     12
#define TK_COLON    13
#define TK_QMARK    14
#define TK_DOT      15
#define TK_TILDE    16
#define TK_PLUS     17
#define TK_PP       18
#define TK_PLUSEQ   19
#define TK_MINUS    20
#define TK_MM       21
#define TK_MINUSEQ  22
#define TK_STAR     23
#define TK_STAREQ   24
#define TK_SLASH    25
#define TK_SLASHEQ  26
#define TK_PCT      27
#define TK_PCTEQ    28
#define TK_EQ       29
#define TK_EQEQ     30
#define TK_EQEQEQ   31
#define TK_ARROW    32
#define TK_BANG     33
#define TK_NE       34
#define TK_NEE      35
#define TK_LT       36
#define TK_LE       37
#define TK_SHL      38
#define TK_SHLEQ    39
#define TK_GT       40
#define TK_GE       41
#define TK_SHR      42
#define TK_SHREQ    43
#define TK_AMP      44
#define TK_AND      45
#define TK_AMPEQ    46
#define TK_PIPE     47
#define TK_OR       48
#define TK_PIPEEQ   49
#define TK_CARET    50
#define TK_CARETEQ  51
#define TK_ERR      52

/* Internal pool records */
typedef struct {
    unsigned int head_prop;
    long tag;
    unsigned char used;
    unsigned char pad;
} J9_OBJ_REC;

typedef struct {
    unsigned int key_off;
    unsigned int key_len;
    unsigned int next;
    unsigned char flags;
    unsigned char pad;
    int acc_idx;
    J9_VAL val;
} J9_PROP;

typedef struct {
    J9_NATIVE_FN getter;
    J9_NATIVE_FN setter;
    void J9_FAR *user;
} J9_ACC;

typedef struct {
    unsigned int head;
    unsigned int tail;
    unsigned int len;
} J9_ARR_REC;

typedef struct {
    J9_VAL val;
    unsigned int next;
} J9_AELEM;

typedef struct {
    unsigned int body_off;
    unsigned int body_len;
    unsigned int params_off;
    unsigned int params_len;
    unsigned int env_scope;
    unsigned char is_expr;
    unsigned char is_arrow;
    J9_VAL bound_this;
} J9_FN_REC;

typedef struct {
    J9_NATIVE_FN fn;
    void J9_FAR *user;
} J9_NFN_REC;

typedef struct {
    unsigned int parent;
    unsigned int head_bind;
    unsigned char used;
    unsigned char captured;
} J9_SCOPE;

typedef struct {
    unsigned int name_off;
    unsigned int name_len;
    unsigned int next;
    unsigned char flags;
    unsigned char pad;
    J9_VAL val;
} J9_BIND;

typedef struct {
    unsigned char kind;
    unsigned char is_new;
    unsigned char src_key;
    int obj;
    unsigned int idx;
    unsigned int key_off;
    unsigned int key_len;
    unsigned int bind_idx;
    J9_VAL base_val;
} J9_LVAL;

typedef struct {
    const char J9_FAR *src;
    unsigned int pos;
    unsigned int end;
    int skip;
    int tok;
    unsigned int tok_start;
    unsigned int tok_len;
    long tok_num;
} J9_P;

/* Pool pointer accessors */
#define OBJS(vm)    ((J9_OBJ_REC J9_FAR *)(vm)->objs)
#define PROPS(vm)   ((J9_PROP J9_FAR *)(vm)->props)
#define ACCS(vm)    ((J9_ACC J9_FAR *)(vm)->accs)
#define ARRS(vm)    ((J9_ARR_REC J9_FAR *)(vm)->arrs)
#define AELEMS(vm)  ((J9_AELEM J9_FAR *)(vm)->aelems)
#define FNS(vm)     ((J9_FN_REC J9_FAR *)(vm)->fns)
#define NFNS(vm)    ((J9_NFN_REC J9_FAR *)(vm)->nfns)
#define SCOPES(vm)  ((J9_SCOPE J9_FAR *)(vm)->scopes)
#define BINDS(vm)   ((J9_BIND J9_FAR *)(vm)->binds)

/* Forward declarations */
static int j9_eval_stmt(J9_VM J9_FAR *vm, J9_P *p, J9_VAL *out);
static J9_VAL j9_eval_expr(J9_VM J9_FAR *vm, J9_P *p, int min_prec, J9_LVAL *lv_out);
static J9_VAL j9_eval_block(J9_VM J9_FAR *vm, J9_P *p, int push_scope, J9_VAL *last_out);
static void j9_hoist_fns(J9_VM J9_FAR *vm, J9_P *p, unsigned int start, unsigned int end);
static int j9_invoke_val(J9_VM J9_FAR *vm, J9_VAL fn_val, J9_VAL this_val,
                         int argc, J9_VAL J9_FAR *argv, J9_VAL J9_FAR *out_val);
static void j9_register_builtins(J9_VM J9_FAR *vm);

/* ---- Far-pointer safe helpers (NO near CRT on J9_FAR pointers!) ---- */

static unsigned int j9_fstrlen(const char J9_FAR *s)
{
    unsigned int n = 0;
    if (!s) return 0;
    while (s[n] != '\0') n++;
    return n;
}

static void j9_fmemcpy(void J9_FAR *dst, const void J9_FAR *src, unsigned int n)
{
    unsigned char J9_FAR *d = (unsigned char J9_FAR *)dst;
    const unsigned char J9_FAR *s = (const unsigned char J9_FAR *)src;
    while (n > 0) {
        *d++ = *s++;
        n--;
    }
}

static void j9_fmemset(void J9_FAR *dst, int c, unsigned int n)
{
    unsigned char J9_FAR *d = (unsigned char J9_FAR *)dst;
    while (n > 0) {
        *d++ = (unsigned char)c;
        n--;
    }
}

static int j9_fmemeq(const char J9_FAR *a, const char J9_FAR *b, unsigned int n)
{
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i]) return 0;
    }
    return 1;
}

static int j9_fcstreq(const char J9_FAR *a, unsigned int alen, const char J9_FAR *b)
{
    unsigned int i;
    for (i = 0; i < alen; i++) {
        if (b[i] == '\0' || a[i] != b[i]) return 0;
    }
    return b[alen] == '\0';
}

static void j9_fstrncpy(char J9_FAR *dst, const char J9_FAR *src, unsigned int max)
{
    unsigned int i = 0;
    if (!dst || max == 0) return;
    if (src) {
        while (i + 1 < max && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static int j9_is_space(int c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

static int j9_is_alpha(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static int j9_is_digit(int c)
{
    return c >= '0' && c <= '9';
}

static int j9_is_alnum(int c)
{
    return j9_is_alpha(c) || j9_is_digit(c);
}

static int j9_hex_val(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int j9_to_lower_ch(int c)
{
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    return c;
}

static int j9_to_upper_ch(int c)
{
    if (c >= 'a' && c <= 'z') return c - ('a' - 'A');
    return c;
}

static unsigned int j9_ltoa(long v, char J9_FAR *out, unsigned int max)
{
    char buf[16];
    int neg = 0;
    unsigned long uv;
    unsigned int n = 0;
    unsigned int i = 0;

    if (max == 0) return 0;
    if (max == 1) { out[0] = '\0'; return 0; }
    if (v < 0) {
        neg = 1;
        uv = (unsigned long)(-(v + 1L)) + 1UL;
    } else {
        uv = (unsigned long)v;
    }
    if (uv == 0UL) {
        buf[n++] = '0';
    } else {
        while (uv > 0UL && n < 15) {
            buf[n++] = (char)('0' + (int)(uv % 10UL));
            uv /= 10UL;
        }
    }
    if (neg && i + 1 < max) out[i++] = '-';
    while (n > 0 && i + 1 < max) {
        out[i++] = buf[--n];
    }
    out[i] = '\0';
    return i;
}

static long j9_parse_long(const char J9_FAR *s, unsigned int len, int radix)
{
    unsigned int i = 0;
    int neg = 0;
    unsigned long acc = 0UL;
    int d;

    while (i < len && j9_is_space((unsigned char)s[i])) i++;
    if (i < len && (s[i] == '+' || s[i] == '-')) {
        neg = (s[i] == '-');
        i++;
    }
    if ((radix == 0 || radix == 16) && i + 1 < len &&
        s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
        radix = 16;
        i += 2;
    } else if (radix == 0) {
        radix = 10;
    }
    if (radix < 2 || radix > 36) return 0L;
    while (i < len) {
        int c = (unsigned char)s[i];
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'Z') d = c - 'A' + 10;
        else break;
        if (d >= radix) break;
        acc = acc * (unsigned long)radix + (unsigned long)d;
        i++;
    }
    if (neg) return -(long)acc;
    return (long)acc;
}

static int j9_str_is_num(const char J9_FAR *s, unsigned int len, long *out)
{
    unsigned int i = 0;
    int neg = 0;
    int saw_digit = 0;
    int radix = 10;
    unsigned long acc = 0UL;
    int d;

    while (i < len && j9_is_space((unsigned char)s[i])) i++;
    if (i == len) { *out = 0L; return 1; }
    if (s[i] == '+' || s[i] == '-') {
        neg = (s[i] == '-');
        i++;
    }
    if (i + 1 < len && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
        radix = 16;
        i += 2;
    }
    while (i < len) {
        int c = (unsigned char)s[i];
        if (c == '.' && radix == 10) {
            i++;
            while (i < len && j9_is_digit((unsigned char)s[i])) {
                saw_digit = 1;
                i++;
            }
            break;
        }
        if (c >= '0' && c <= '9') d = c - '0';
        else if (radix == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (radix == 16 && c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else break;
        if (d >= radix) break;
        acc = acc * (unsigned long)radix + (unsigned long)d;
        saw_digit = 1;
        i++;
    }
    while (i < len && j9_is_space((unsigned char)s[i])) i++;
    if (!saw_digit || i != len) return 0;
    *out = neg ? -(long)acc : (long)acc;
    return 1;
}

static unsigned long j9_now_ms(void)
{
#if defined(_MSC_VER) && defined(M_I86)
    struct dostime_t t;
    _dos_gettime(&t);
    return (unsigned long)t.hour * 3600000UL +
           (unsigned long)t.minute * 60000UL +
           (unsigned long)t.second * 1000UL +
           (unsigned long)t.hsecond * 10UL;
#else
    return (unsigned long)(time(NULL) % 86400L) * 1000UL;
#endif
}

/* ---- Far allocation wrappers ---- */

static void J9_FAR *j9_alloc(HGLOBAL J9_FAR *h_out, unsigned int bytes)
{
#if defined(_MSC_VER) && defined(M_I86)
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)bytes);
    void J9_FAR *p;
    if (!h) return (void J9_FAR *)0;
    p = GlobalLock(h);
    if (!p) {
        GlobalFree(h);
        return (void J9_FAR *)0;
    }
    *h_out = h;
    return p;
#else
    void *p = calloc(1, (size_t)bytes);
    *h_out = p;
    return p;
#endif
}

static void j9_dealloc(HGLOBAL J9_FAR *h_ptr, void J9_FAR * J9_FAR *p_ptr)
{
#if defined(_MSC_VER) && defined(M_I86)
    if (*h_ptr) {
        GlobalUnlock(*h_ptr);
        GlobalFree(*h_ptr);
        *h_ptr = (HGLOBAL)0;
    }
    *p_ptr = (void J9_FAR *)0;
#else
    if (*h_ptr) {
        free(*h_ptr);
        *h_ptr = (HGLOBAL)0;
    }
    *p_ptr = (void J9_FAR *)0;
#endif
}

/* ---- Error & gas ---- */

static void j9_set_err(J9_VM J9_FAR *vm, const char J9_FAR *msg, int flow_kind)
{
    if (vm->flow == J9_FLOW_ERR || vm->flow == J9_FLOW_GAS) return;
    j9_fstrncpy(vm->err, msg, sizeof(vm->err));
    vm->flow = (unsigned char)flow_kind;
}

static int j9_tick_gas(J9_VM J9_FAR *vm)
{
    vm->steps++;
    if (vm->max_steps > 0UL && vm->steps > vm->max_steps) {
        j9_set_err(vm, "Execution limit exceeded (gas)", J9_FLOW_GAS);
        return 0;
    }
    return 1;
}

/* ---- Lifecycle ---- */

int j9_init(J9_VM J9_FAR *vm)
{
    if (!vm) return -1;
    j9_fmemset(vm, 0, sizeof(J9_VM));
    vm->max_steps = J9_DEFAULT_GAS;
    vm->rng_state = 19920406UL;
    vm->global_obj = -1;

    vm->src_pool  = (char J9_FAR *)j9_alloc(&vm->h_src, J9_SRC_CAP);
    vm->str_pool  = (char J9_FAR *)j9_alloc(&vm->h_str, J9_STR_CAP);
    vm->objs      = j9_alloc(&vm->h_objs, J9_MAX_OBJS * (unsigned int)sizeof(J9_OBJ_REC));
    vm->props     = j9_alloc(&vm->h_props, J9_MAX_PROPS * (unsigned int)sizeof(J9_PROP));
    vm->accs      = j9_alloc(&vm->h_accs, J9_MAX_ACCS * (unsigned int)sizeof(J9_ACC));
    vm->arrs      = j9_alloc(&vm->h_arrs, J9_MAX_ARRS * (unsigned int)sizeof(J9_ARR_REC));
    vm->aelems    = j9_alloc(&vm->h_aelems, J9_MAX_AELEMS * (unsigned int)sizeof(J9_AELEM));
    vm->fns       = j9_alloc(&vm->h_fns, J9_MAX_FNS * (unsigned int)sizeof(J9_FN_REC));
    vm->nfns      = j9_alloc(&vm->h_nfns, J9_MAX_NFNS * (unsigned int)sizeof(J9_NFN_REC));
    vm->scopes    = j9_alloc(&vm->h_scopes, J9_MAX_SCOPES * (unsigned int)sizeof(J9_SCOPE));
    vm->binds     = j9_alloc(&vm->h_binds, J9_MAX_BINDS * (unsigned int)sizeof(J9_BIND));
    vm->args      = (J9_VAL J9_FAR *)j9_alloc(&vm->h_args, J9_MAX_ARGS * (unsigned int)sizeof(J9_VAL));
    vm->scratch   = (char J9_FAR *)j9_alloc(&vm->h_scratch, J9_SCRATCH_CAP);

    if (!vm->src_pool || !vm->str_pool || !vm->objs || !vm->props ||
        !vm->accs || !vm->arrs || !vm->aelems || !vm->fns || !vm->nfns ||
        !vm->scopes || !vm->binds || !vm->args || !vm->scratch) {
        j9_free(vm);
        return -1;
    }

    j9_reset(vm);
    return 0;
}

void j9_free(J9_VM J9_FAR *vm)
{
    void J9_FAR *tmp;
    if (!vm) return;
    tmp = (void J9_FAR *)vm->src_pool;  j9_dealloc(&vm->h_src, &tmp);  vm->src_pool = (char J9_FAR *)0;
    tmp = (void J9_FAR *)vm->str_pool;  j9_dealloc(&vm->h_str, &tmp);  vm->str_pool = (char J9_FAR *)0;
    j9_dealloc(&vm->h_objs, &vm->objs);
    j9_dealloc(&vm->h_props, &vm->props);
    j9_dealloc(&vm->h_accs, &vm->accs);
    j9_dealloc(&vm->h_arrs, &vm->arrs);
    j9_dealloc(&vm->h_aelems, &vm->aelems);
    j9_dealloc(&vm->h_fns, &vm->fns);
    j9_dealloc(&vm->h_nfns, &vm->nfns);
    j9_dealloc(&vm->h_scopes, &vm->scopes);
    j9_dealloc(&vm->h_binds, &vm->binds);
    tmp = (void J9_FAR *)vm->args;      j9_dealloc(&vm->h_args, &tmp); vm->args = (J9_VAL J9_FAR *)0;
    tmp = (void J9_FAR *)vm->scratch;   j9_dealloc(&vm->h_scratch, &tmp); vm->scratch = (char J9_FAR *)0;
}

void j9_reset(J9_VM J9_FAR *vm)
{
    if (!vm || !vm->objs) return;
    vm->src_len = 0;
    vm->str_len = 1; /* offset 0 is empty NUL string */
    vm->str_pool[0] = '\0';
    vm->n_objs = 0;
    vm->n_props = 0;
    vm->n_accs = 0;
    vm->n_arrs = 0;
    vm->n_aelems = 0;
    vm->n_fns = 0;
    vm->n_nfns = 0;
    vm->n_scopes = 0;
    vm->n_binds = 0;
    vm->n_args = 0;
    vm->steps = 0UL;
    vm->flow = J9_FLOW_NONE;
    vm->in_call_depth = 0;
    vm->flow_val = j9_undef();
    vm->err[0] = '\0';

    /* Global scope 0 */
    SCOPES(vm)[0].parent = J9_NONE;
    SCOPES(vm)[0].head_bind = J9_NONE;
    SCOPES(vm)[0].used = 1;
    SCOPES(vm)[0].captured = 1;
    vm->n_scopes = 1;
    vm->cur_scope = 0;

    /* Global object 0 */
    vm->global_obj = j9_new_obj(vm);
    j9_register_builtins(vm);
}

void j9_set_gas(J9_VM J9_FAR *vm, unsigned long max_steps)
{
    if (vm) vm->max_steps = max_steps;
}

void j9_set_io(J9_VM J9_FAR *vm, void J9_FAR *user, J9_LOG_FN log_fn, J9_LOG_FN alert_fn)
{
    if (!vm) return;
    vm->io_user = user;
    vm->log_fn = log_fn;
    vm->alert_fn = alert_fn;
}

const char J9_FAR *j9_err(J9_VM J9_FAR *vm)
{
    return vm ? (const char J9_FAR *)vm->err : (const char J9_FAR *)"";
}

unsigned long j9_steps(J9_VM J9_FAR *vm)
{
    return vm ? vm->steps : 0UL;
}

/* ---- Value constructors ---- */

J9_VAL j9_undef(void) { J9_VAL v; v.type = J9_UNDEF; v.flags = 0; v.len = 0; v.i = 0L; return v; }
J9_VAL j9_null(void)  { J9_VAL v; v.type = J9_NULL;  v.flags = 0; v.len = 0; v.i = 0L; return v; }
J9_VAL j9_bool(int b) { J9_VAL v; v.type = J9_BOOL;  v.flags = 0; v.len = 0; v.i = b ? 1L : 0L; return v; }
J9_VAL j9_num(long n) { J9_VAL v; v.type = J9_NUM;   v.flags = 0; v.len = 0; v.i = n; return v; }

static J9_VAL j9_make_obj_val(int obj) { J9_VAL v; v.type = J9_OBJ; v.flags = 0; v.len = 0; v.i = (long)obj; return v; }
static J9_VAL j9_make_arr_val(int arr) { J9_VAL v; v.type = J9_ARR; v.flags = 0; v.len = 0; v.i = (long)arr; return v; }
static J9_VAL j9_make_fn_val(unsigned int fi) { J9_VAL v; v.type = J9_FN; v.flags = 0; v.len = 0; v.i = (long)fi; return v; }
static J9_VAL j9_make_nfn_val(unsigned int ni) { J9_VAL v; v.type = J9_NFN; v.flags = 0; v.len = 0; v.i = (long)ni; return v; }

static unsigned int j9_intern_raw(J9_VM J9_FAR *vm, const char J9_FAR *s, unsigned int len)
{
    unsigned int off;
    if (len == 0) return 0;
    if (vm->str_len + len + 1U > J9_STR_CAP) {
        j9_set_err(vm, "Out of string memory", J9_FLOW_ERR);
        return 0;
    }
    off = vm->str_len;
    if (s) j9_fmemcpy(vm->str_pool + off, s, len);
    vm->str_pool[off + len] = '\0';
    vm->str_len += len + 1U;
    return off;
}

J9_VAL j9_strn(J9_VM J9_FAR *vm, const char J9_FAR *s, unsigned int len)
{
    J9_VAL v;
    v.type = J9_STR;
    v.flags = 0;
    if (!vm || !vm->str_pool || len == 0) {
        v.len = 0;
        v.i = 0L;
        return v;
    }
    if (len > J9_STR_CAP - 1U) len = J9_STR_CAP - 1U;
    v.i = (long)j9_intern_raw(vm, s, len);
    v.len = (vm->flow == J9_FLOW_ERR) ? 0 : len;
    return v;
}

J9_VAL j9_str(J9_VM J9_FAR *vm, const char J9_FAR *s)
{
    if (!s) return j9_strn(vm, "", 0);
    return j9_strn(vm, s, j9_fstrlen(s));
}

static J9_VAL j9_str_cat(J9_VM J9_FAR *vm, const char J9_FAR *a, unsigned int alen,
                         const char J9_FAR *b, unsigned int blen)
{
    J9_VAL v;
    unsigned int total = alen + blen;
    unsigned int off;
    if (total < alen || vm->str_len + total + 1U > J9_STR_CAP) {
        j9_set_err(vm, "Out of string memory", J9_FLOW_ERR);
        return j9_strn(vm, "", 0);
    }
    off = vm->str_len;
    if (alen > 0) j9_fmemcpy(vm->str_pool + off, a, alen);
    if (blen > 0) j9_fmemcpy(vm->str_pool + off + alen, b, blen);
    vm->str_pool[off + total] = '\0';
    vm->str_len += total + 1U;
    v.type = J9_STR;
    v.flags = 0;
    v.len = total;
    v.i = (long)off;
    return v;
}

static const char J9_FAR *j9_str_ptr(J9_VM J9_FAR *vm, J9_VAL v)
{
    if (v.type != J9_STR || !vm->str_pool) return (const char J9_FAR *)"";
    if ((unsigned long)v.i >= (unsigned long)J9_STR_CAP) return (const char J9_FAR *)"";
    return vm->str_pool + (unsigned int)v.i;
}

/* ---- Conversions ---- */

int j9_to_bool(J9_VM J9_FAR *vm, J9_VAL v)
{
    (void)vm;
    switch (v.type) {
    case J9_UNDEF:
    case J9_NULL:
        return 0;
    case J9_BOOL:
        return v.i != 0L;
    case J9_NUM:
        return v.i != 0L;
    case J9_STR:
        return v.len > 0;
    default:
        return 1;
    }
}

long j9_to_num(J9_VM J9_FAR *vm, J9_VAL v)
{
    switch (v.type) {
    case J9_NUM:
        return v.i;
    case J9_BOOL:
        return v.i ? 1L : 0L;
    case J9_NULL:
    case J9_UNDEF:
        return 0L;
    case J9_STR:
        return j9_parse_long(j9_str_ptr(vm, v), v.len, 0);
    default:
        return 0L;
    }
}

int j9_to_str(J9_VM J9_FAR *vm, J9_VAL v, char J9_FAR *out, int out_max)
{
    unsigned int n = 0;
    unsigned int max;
    if (!out || out_max <= 0) return 0;
    max = (unsigned int)out_max;
    out[0] = '\0';

    switch (v.type) {
    case J9_UNDEF:
        j9_fstrncpy(out, "undefined", max);
        return (int)j9_fstrlen(out);
    case J9_NULL:
        j9_fstrncpy(out, "null", max);
        return (int)j9_fstrlen(out);
    case J9_BOOL:
        j9_fstrncpy(out, v.i ? "true" : "false", max);
        return (int)j9_fstrlen(out);
    case J9_NUM:
        return (int)j9_ltoa(v.i, out, max);
    case J9_STR:
        n = v.len;
        if (n >= max) n = max - 1U;
        if (n > 0) j9_fmemcpy(out, j9_str_ptr(vm, v), n);
        out[n] = '\0';
        return (int)n;
    case J9_OBJ:
        j9_fstrncpy(out, "[object Object]", max);
        return (int)j9_fstrlen(out);
    case J9_ARR: {
        int arr = (int)v.i;
        int len = j9_arr_len(vm, arr);
        int i;
        unsigned int pos = 0;
        for (i = 0; i < len && pos + 1 < max; i++) {
            J9_VAL el;
            int w;
            if (i > 0 && pos + 1 < max) out[pos++] = ',';
            el = j9_arr_get(vm, arr, i);
            if (el.type == J9_UNDEF || el.type == J9_NULL) continue;
            w = j9_to_str(vm, el, out + pos, (int)(max - pos));
            pos += (unsigned int)w;
        }
        out[pos] = '\0';
        return (int)pos;
    }
    case J9_FN:
    case J9_NFN:
        j9_fstrncpy(out, "[Function]", max);
        return (int)j9_fstrlen(out);
    default:
        return 0;
    }
}

static J9_VAL j9_val_to_str_val(J9_VM J9_FAR *vm, J9_VAL v)
{
    int n;
    if (v.type == J9_STR) return v;
    if (v.type == J9_ARR) {
        n = j9_to_str(vm, v, vm->scratch, 2048);
        return j9_strn(vm, vm->scratch, (unsigned int)n);
    }
    n = j9_to_str(vm, v, vm->scratch, 64);
    return j9_strn(vm, vm->scratch, (unsigned int)n);
}

/* ---- Objects & Properties ---- */

int j9_new_obj(J9_VM J9_FAR *vm)
{
    int idx;
    if (!vm || !vm->objs || vm->n_objs >= J9_MAX_OBJS) {
        if (vm) j9_set_err(vm, "Out of object slots", J9_FLOW_ERR);
        return -1;
    }
    idx = (int)vm->n_objs++;
    OBJS(vm)[idx].head_prop = J9_NONE;
    OBJS(vm)[idx].tag = 0L;
    OBJS(vm)[idx].used = 1;
    OBJS(vm)[idx].pad = 0;
    return idx;
}

void j9_obj_set_tag(J9_VM J9_FAR *vm, int obj, long tag)
{
    if (!vm || obj < 0 || (unsigned int)obj >= vm->n_objs) return;
    OBJS(vm)[obj].tag = tag;
}

long j9_obj_get_tag(J9_VM J9_FAR *vm, int obj)
{
    if (!vm || obj < 0 || (unsigned int)obj >= vm->n_objs) return 0L;
    return OBJS(vm)[obj].tag;
}

static unsigned int j9_find_prop_raw(J9_VM J9_FAR *vm, int obj,
                                     const char J9_FAR *key, unsigned int klen)
{
    unsigned int pi;
    if (!vm || obj < 0 || (unsigned int)obj >= vm->n_objs) return J9_NONE;
    pi = OBJS(vm)[obj].head_prop;
    while (pi != J9_NONE) {
        J9_PROP J9_FAR *pr = &PROPS(vm)[pi];
        if (pr->key_len == klen && j9_fmemeq(vm->str_pool + pr->key_off, key, klen)) {
            return pi;
        }
        pi = pr->next;
    }
    return J9_NONE;
}

static void j9_obj_set_raw(J9_VM J9_FAR *vm, int obj,
                           const char J9_FAR *key, unsigned int klen, J9_VAL val)
{
    unsigned int pi;
    if (!vm || obj < 0 || (unsigned int)obj >= vm->n_objs) return;
    pi = j9_find_prop_raw(vm, obj, key, klen);
    if (pi != J9_NONE) {
        if (PROPS(vm)[pi].flags & J9_PF_ACC) {
            J9_ACC J9_FAR *acc = &ACCS(vm)[PROPS(vm)[pi].acc_idx];
            if (acc->setter) {
                J9_VAL this_v = j9_make_obj_val(obj);
                J9_VAL arg = val;
                acc->setter(vm, acc->user, &this_v, 1, &arg);
            }
            return;
        }
        PROPS(vm)[pi].val = val;
        return;
    }
    if (vm->n_props >= J9_MAX_PROPS) {
        j9_set_err(vm, "Out of property slots", J9_FLOW_ERR);
        return;
    }
    pi = vm->n_props++;
    PROPS(vm)[pi].key_off = j9_intern_raw(vm, key, klen);
    PROPS(vm)[pi].key_len = klen;
    PROPS(vm)[pi].next = OBJS(vm)[obj].head_prop;
    PROPS(vm)[pi].flags = 0;
    PROPS(vm)[pi].pad = 0;
    PROPS(vm)[pi].acc_idx = -1;
    PROPS(vm)[pi].val = val;
    OBJS(vm)[obj].head_prop = pi;
}

static J9_VAL j9_obj_get_raw(J9_VM J9_FAR *vm, int obj,
                             const char J9_FAR *key, unsigned int klen)
{
    unsigned int pi = j9_find_prop_raw(vm, obj, key, klen);
    if (pi == J9_NONE) return j9_undef();
    if (PROPS(vm)[pi].flags & J9_PF_ACC) {
        J9_ACC J9_FAR *acc = &ACCS(vm)[PROPS(vm)[pi].acc_idx];
        if (acc->getter) {
            J9_VAL this_v = j9_make_obj_val(obj);
            return acc->getter(vm, acc->user, &this_v, 0, (J9_VAL J9_FAR *)0);
        }
        return j9_undef();
    }
    return PROPS(vm)[pi].val;
}

void j9_obj_set(J9_VM J9_FAR *vm, int obj, const char J9_FAR *key, J9_VAL val)
{
    if (!key) return;
    j9_obj_set_raw(vm, obj, key, j9_fstrlen(key), val);
}

J9_VAL j9_obj_get(J9_VM J9_FAR *vm, int obj, const char J9_FAR *key)
{
    if (!key) return j9_undef();
    return j9_obj_get_raw(vm, obj, key, j9_fstrlen(key));
}

void j9_set_getter_setter(J9_VM J9_FAR *vm, int obj, const char J9_FAR *key,
                          J9_NATIVE_FN getter, J9_NATIVE_FN setter, void J9_FAR *user)
{
    unsigned int klen;
    unsigned int pi;
    unsigned int scan;
    int ai = -1;
    if (!vm || !key || obj < 0 || (unsigned int)obj >= vm->n_objs) return;
    klen = j9_fstrlen(key);
    /* Deduplicate matching {getter, setter, user} tuples across objects */
    for (scan = 0; scan < vm->n_accs; scan++) {
        if (ACCS(vm)[scan].getter == getter &&
            ACCS(vm)[scan].setter == setter &&
            ACCS(vm)[scan].user == user) {
            ai = (int)scan;
            break;
        }
    }
    if (ai < 0) {
        if (vm->n_accs >= J9_MAX_ACCS) {
            j9_set_err(vm, "Out of accessor slots", J9_FLOW_ERR);
            return;
        }
        ai = (int)vm->n_accs++;
        ACCS(vm)[ai].getter = getter;
        ACCS(vm)[ai].setter = setter;
        ACCS(vm)[ai].user = user;
    }
    pi = j9_find_prop_raw(vm, obj, key, klen);
    if (pi == J9_NONE) {
        if (vm->n_props >= J9_MAX_PROPS) {
            j9_set_err(vm, "Out of property slots", J9_FLOW_ERR);
            return;
        }
        pi = vm->n_props++;
        PROPS(vm)[pi].key_off = j9_intern_raw(vm, key, klen);
        PROPS(vm)[pi].key_len = klen;
        PROPS(vm)[pi].next = OBJS(vm)[obj].head_prop;
        OBJS(vm)[obj].head_prop = pi;
    }
    PROPS(vm)[pi].flags = J9_PF_ACC;
    PROPS(vm)[pi].acc_idx = ai;
    PROPS(vm)[pi].val = j9_undef();
}

/* ---- Arrays ---- */

int j9_new_arr(J9_VM J9_FAR *vm)
{
    int idx;
    if (!vm || !vm->arrs || vm->n_arrs >= J9_MAX_ARRS) {
        if (vm) j9_set_err(vm, "Out of array slots", J9_FLOW_ERR);
        return -1;
    }
    idx = (int)vm->n_arrs++;
    ARRS(vm)[idx].head = J9_NONE;
    ARRS(vm)[idx].tail = J9_NONE;
    ARRS(vm)[idx].len = 0;
    return idx;
}

int j9_arr_len(J9_VM J9_FAR *vm, int arr)
{
    if (!vm || arr < 0 || (unsigned int)arr >= vm->n_arrs) return 0;
    return (int)ARRS(vm)[arr].len;
}

void j9_arr_push(J9_VM J9_FAR *vm, int arr, J9_VAL val)
{
    unsigned int ei;
    if (!vm || arr < 0 || (unsigned int)arr >= vm->n_arrs) return;
    if (vm->n_aelems >= J9_MAX_AELEMS) {
        j9_set_err(vm, "Out of array elements", J9_FLOW_ERR);
        return;
    }
    ei = vm->n_aelems++;
    AELEMS(vm)[ei].val = val;
    AELEMS(vm)[ei].next = J9_NONE;
    if (ARRS(vm)[arr].tail == J9_NONE) {
        ARRS(vm)[arr].head = ei;
        ARRS(vm)[arr].tail = ei;
    } else {
        AELEMS(vm)[ARRS(vm)[arr].tail].next = ei;
        ARRS(vm)[arr].tail = ei;
    }
    ARRS(vm)[arr].len++;
}

J9_VAL j9_arr_get(J9_VM J9_FAR *vm, int arr, int idx)
{
    unsigned int ei;
    int i = 0;
    if (!vm || arr < 0 || (unsigned int)arr >= vm->n_arrs || idx < 0) return j9_undef();
    if ((unsigned int)idx >= ARRS(vm)[arr].len) return j9_undef();
    ei = ARRS(vm)[arr].head;
    while (ei != J9_NONE && i < idx) {
        ei = AELEMS(vm)[ei].next;
        i++;
    }
    return (ei != J9_NONE) ? AELEMS(vm)[ei].val : j9_undef();
}

static void j9_arr_set(J9_VM J9_FAR *vm, int arr, int idx, J9_VAL val)
{
    unsigned int ei;
    int i = 0;
    if (!vm || arr < 0 || (unsigned int)arr >= vm->n_arrs || idx < 0) return;
    while ((unsigned int)idx >= ARRS(vm)[arr].len) {
        j9_arr_push(vm, arr, j9_undef());
        if (vm->flow == J9_FLOW_ERR) return;
    }
    ei = ARRS(vm)[arr].head;
    while (ei != J9_NONE && i < idx) {
        ei = AELEMS(vm)[ei].next;
        i++;
    }
    if (ei != J9_NONE) AELEMS(vm)[ei].val = val;
}

static J9_VAL j9_arr_pop(J9_VM J9_FAR *vm, int arr)
{
    unsigned int ei, prev = J9_NONE;
    J9_VAL res;
    if (!vm || arr < 0 || (unsigned int)arr >= vm->n_arrs) return j9_undef();
    if (ARRS(vm)[arr].len == 0) return j9_undef();
    ei = ARRS(vm)[arr].head;
    while (AELEMS(vm)[ei].next != J9_NONE) {
        prev = ei;
        ei = AELEMS(vm)[ei].next;
    }
    res = AELEMS(vm)[ei].val;
    if (prev == J9_NONE) {
        ARRS(vm)[arr].head = J9_NONE;
        ARRS(vm)[arr].tail = J9_NONE;
    } else {
        AELEMS(vm)[prev].next = J9_NONE;
        ARRS(vm)[arr].tail = prev;
    }
    ARRS(vm)[arr].len--;
    return res;
}

static J9_VAL j9_arr_shift(J9_VM J9_FAR *vm, int arr)
{
    unsigned int ei;
    J9_VAL res;
    if (!vm || arr < 0 || (unsigned int)arr >= vm->n_arrs) return j9_undef();
    if (ARRS(vm)[arr].len == 0) return j9_undef();
    ei = ARRS(vm)[arr].head;
    res = AELEMS(vm)[ei].val;
    ARRS(vm)[arr].head = AELEMS(vm)[ei].next;
    if (ARRS(vm)[arr].head == J9_NONE) ARRS(vm)[arr].tail = J9_NONE;
    ARRS(vm)[arr].len--;
    return res;
}

/* ---- Scopes & Bindings ---- */

static unsigned int j9_push_scope(J9_VM J9_FAR *vm, unsigned int parent)
{
    unsigned int si;
    if (vm->n_scopes >= J9_MAX_SCOPES) {
        j9_set_err(vm, "Out of scope slots", J9_FLOW_ERR);
        return parent;
    }
    si = vm->n_scopes++;
    SCOPES(vm)[si].parent = parent;
    SCOPES(vm)[si].head_bind = J9_NONE;
    SCOPES(vm)[si].used = 1;
    SCOPES(vm)[si].captured = 0;
    return si;
}

static unsigned int j9_find_bind_in(J9_VM J9_FAR *vm, unsigned int si,
                                    const char J9_FAR *name, unsigned int nlen)
{
    unsigned int bi;
    if (si == J9_NONE || si >= vm->n_scopes) return J9_NONE;
    bi = SCOPES(vm)[si].head_bind;
    while (bi != J9_NONE) {
        J9_BIND J9_FAR *b = &BINDS(vm)[bi];
        if (b->name_len == nlen && j9_fmemeq(vm->str_pool + b->name_off, name, nlen)) {
            return bi;
        }
        bi = b->next;
    }
    return J9_NONE;
}

static unsigned int j9_find_bind(J9_VM J9_FAR *vm, unsigned int si,
                                 const char J9_FAR *name, unsigned int nlen)
{
    while (si != J9_NONE && si < vm->n_scopes) {
        unsigned int bi = j9_find_bind_in(vm, si, name, nlen);
        if (bi != J9_NONE) return bi;
        si = SCOPES(vm)[si].parent;
    }
    return J9_NONE;
}

static unsigned int j9_def_bind(J9_VM J9_FAR *vm, unsigned int si,
                                const char J9_FAR *name, unsigned int nlen,
                                J9_VAL val, unsigned char flags)
{
    unsigned int bi;
    if (si == J9_NONE || si >= vm->n_scopes) return J9_NONE;
    bi = j9_find_bind_in(vm, si, name, nlen);
    if (bi != J9_NONE) {
        BINDS(vm)[bi].val = val;
        if (flags) BINDS(vm)[bi].flags = flags;
        return bi;
    }
    if (vm->n_binds >= J9_MAX_BINDS) {
        j9_set_err(vm, "Out of variable slots", J9_FLOW_ERR);
        return J9_NONE;
    }
    bi = vm->n_binds++;
    BINDS(vm)[bi].name_off = j9_intern_raw(vm, name, nlen);
    BINDS(vm)[bi].name_len = nlen;
    BINDS(vm)[bi].next = SCOPES(vm)[si].head_bind;
    BINDS(vm)[bi].flags = flags;
    BINDS(vm)[bi].pad = 0;
    BINDS(vm)[bi].val = val;
    SCOPES(vm)[si].head_bind = bi;
    return bi;
}

void j9_def_global(J9_VM J9_FAR *vm, const char J9_FAR *name, J9_VAL val)
{
    unsigned int nlen;
    if (!vm || !name) return;
    nlen = j9_fstrlen(name);
    j9_def_bind(vm, 0, name, nlen, val, 0);
    if (vm->global_obj >= 0) {
        j9_obj_set_raw(vm, vm->global_obj, name, nlen, val);
    }
}

J9_VAL j9_get_global(J9_VM J9_FAR *vm, const char J9_FAR *name)
{
    unsigned int nlen;
    unsigned int bi;
    if (!vm || !name) return j9_undef();
    nlen = j9_fstrlen(name);
    bi = j9_find_bind_in(vm, 0, name, nlen);
    if (bi != J9_NONE) return BINDS(vm)[bi].val;
    if (vm->global_obj >= 0) return j9_obj_get_raw(vm, vm->global_obj, name, nlen);
    return j9_undef();
}

void j9_def_native(J9_VM J9_FAR *vm, int obj, const char J9_FAR *name,
                   J9_NATIVE_FN fn, void J9_FAR *user)
{
    unsigned int ni = J9_NONE;
    unsigned int scan;
    J9_VAL fv;
    if (!vm || !name || !fn) return;
    /* Deduplicate matching {fn, user} tuples across objects */
    for (scan = 0; scan < vm->n_nfns; scan++) {
        if (NFNS(vm)[scan].fn == fn && NFNS(vm)[scan].user == user) {
            ni = scan;
            break;
        }
    }
    if (ni == J9_NONE) {
        if (vm->n_nfns >= J9_MAX_NFNS) {
            j9_set_err(vm, "Out of native function slots", J9_FLOW_ERR);
            return;
        }
        ni = vm->n_nfns++;
        NFNS(vm)[ni].fn = fn;
        NFNS(vm)[ni].user = user;
    }
    fv = j9_make_nfn_val(ni);
    if (obj < 0) {
        j9_def_global(vm, name, fv);
    } else {
        j9_obj_set(vm, obj, name, fv);
    }
}

/* ---- Equality & Binary Comparison ---- */

static int j9_strict_eq(J9_VM J9_FAR *vm, J9_VAL a, J9_VAL b)
{
    if (a.type != b.type) return 0;
    switch (a.type) {
    case J9_UNDEF:
    case J9_NULL:
        return 1;
    case J9_BOOL:
    case J9_NUM:
    case J9_OBJ:
    case J9_ARR:
    case J9_FN:
    case J9_NFN:
        return a.i == b.i;
    case J9_STR:
        if (a.len != b.len) return 0;
        return j9_fmemeq(j9_str_ptr(vm, a), j9_str_ptr(vm, b), a.len);
    default:
        return 0;
    }
}

static int j9_loose_eq(J9_VM J9_FAR *vm, J9_VAL a, J9_VAL b)
{
    if (a.type == b.type) return j9_strict_eq(vm, a, b);
    if ((a.type == J9_NULL && b.type == J9_UNDEF) ||
        (a.type == J9_UNDEF && b.type == J9_NULL)) return 1;
    if (a.type == J9_BOOL) return j9_loose_eq(vm, j9_num(a.i), b);
    if (b.type == J9_BOOL) return j9_loose_eq(vm, a, j9_num(b.i));
    if (a.type == J9_NUM && b.type == J9_STR) {
        long n;
        if (!j9_str_is_num(j9_str_ptr(vm, b), b.len, &n)) return 0;
        return a.i == n;
    }
    if (a.type == J9_STR && b.type == J9_NUM) {
        long n;
        if (!j9_str_is_num(j9_str_ptr(vm, a), a.len, &n)) return 0;
        return n == b.i;
    }
    return 0;
}

static int j9_val_cmp(J9_VM J9_FAR *vm, J9_VAL a, J9_VAL b)
{
    if (a.type == J9_STR && b.type == J9_STR) {
        const char J9_FAR *pa = j9_str_ptr(vm, a);
        const char J9_FAR *pb = j9_str_ptr(vm, b);
        unsigned int m = (a.len < b.len) ? a.len : b.len;
        unsigned int i;
        for (i = 0; i < m; i++) {
            unsigned char ca = (unsigned char)pa[i];
            unsigned char cb = (unsigned char)pb[i];
            if (ca != cb) return (ca < cb) ? -1 : 1;
        }
        if (a.len == b.len) return 0;
        return (a.len < b.len) ? -1 : 1;
    }
    {
        long na = j9_to_num(vm, a);
        long nb = j9_to_num(vm, b);
        if (na < nb) return -1;
        if (na > nb) return 1;
        return 0;
    }
}

/* ---- Lexer ---- */

static void j9_skip_ws_comments(J9_P *p)
{
    while (p->pos < p->end) {
        int c = (unsigned char)p->src[p->pos];
        if (j9_is_space(c)) {
            p->pos++;
            continue;
        }
        if (c == '/' && p->pos + 1 < p->end) {
            int n = (unsigned char)p->src[p->pos + 1];
            if (n == '/') {
                p->pos += 2;
                while (p->pos < p->end && p->src[p->pos] != '\n') p->pos++;
                continue;
            }
            if (n == '*') {
                p->pos += 2;
                while (p->pos + 1 < p->end) {
                    if (p->src[p->pos] == '*' && p->src[p->pos + 1] == '/') {
                        p->pos += 2;
                        break;
                    }
                    p->pos++;
                }
                continue;
            }
        }
        break;
    }
}

static void j9_next(J9_P *p)
{
    int c, n;
    j9_skip_ws_comments(p);
    if (p->pos >= p->end) {
        p->tok = TK_EOF;
        p->tok_start = p->pos;
        p->tok_len = 0;
        return;
    }

    p->tok_start = p->pos;
    c = (unsigned char)p->src[p->pos++];
    n = (p->pos < p->end) ? (unsigned char)p->src[p->pos] : 0;

    if (j9_is_digit(c)) {
        unsigned long acc = 0UL;
        if (c == '0' && (n == 'x' || n == 'X')) {
            int hv;
            p->pos++;
            while (p->pos < p->end && (hv = j9_hex_val((unsigned char)p->src[p->pos])) >= 0) {
                acc = (acc << 4) | (unsigned long)hv;
                p->pos++;
            }
        } else {
            acc = (unsigned long)(c - '0');
            while (p->pos < p->end && j9_is_digit((unsigned char)p->src[p->pos])) {
                acc = acc * 10UL + (unsigned long)((unsigned char)p->src[p->pos] - '0');
                p->pos++;
            }
            if (p->pos < p->end && p->src[p->pos] == '.') {
                /* Skip fractional digits cleanly with zero FPU */
                p->pos++;
                while (p->pos < p->end && j9_is_digit((unsigned char)p->src[p->pos])) {
                    p->pos++;
                }
            }
        }
        p->tok = TK_NUM;
        p->tok_num = (long)acc;
        p->tok_len = p->pos - p->tok_start;
        return;
    }

    if (j9_is_alpha(c)) {
        while (p->pos < p->end && j9_is_alnum((unsigned char)p->src[p->pos])) {
            p->pos++;
        }
        p->tok = TK_ID;
        p->tok_len = p->pos - p->tok_start;
        return;
    }

    if (c == '\'' || c == '"') {
        p->tok_start = p->pos;
        while (p->pos < p->end) {
            int ch = (unsigned char)p->src[p->pos++];
            if (ch == '\\' && p->pos < p->end) {
                p->pos++;
                continue;
            }
            if (ch == c) break;
        }
        p->tok = TK_STR;
        p->tok_len = (p->pos > p->tok_start) ? (p->pos - p->tok_start - 1U) : 0;
        if (p->pos <= p->end && p->pos > 0 && p->src[p->pos - 1] != c) {
            p->tok_len = p->pos - p->tok_start;
        }
        return;
    }

    if (c == '`') {
        p->tok = TK_TPL;
        p->tok_start = p->pos;
        p->tok_len = 0;
        return;
    }

    switch (c) {
    case '(': p->tok = TK_LP; break;
    case ')': p->tok = TK_RP; break;
    case '{': p->tok = TK_LB; break;
    case '}': p->tok = TK_RB; break;
    case '[': p->tok = TK_LK; break;
    case ']': p->tok = TK_RK; break;
    case ',': p->tok = TK_COMMA; break;
    case ';': p->tok = TK_SEMI; break;
    case ':': p->tok = TK_COLON; break;
    case '?': p->tok = TK_QMARK; break;
    case '.': p->tok = TK_DOT; break;
    case '~': p->tok = TK_TILDE; break;
    case '+':
        if (n == '+') { p->pos++; p->tok = TK_PP; }
        else if (n == '=') { p->pos++; p->tok = TK_PLUSEQ; }
        else p->tok = TK_PLUS;
        break;
    case '-':
        if (n == '-') { p->pos++; p->tok = TK_MM; }
        else if (n == '=') { p->pos++; p->tok = TK_MINUSEQ; }
        else p->tok = TK_MINUS;
        break;
    case '*':
        if (n == '=') { p->pos++; p->tok = TK_STAREQ; }
        else p->tok = TK_STAR;
        break;
    case '/':
        if (n == '=') { p->pos++; p->tok = TK_SLASHEQ; }
        else p->tok = TK_SLASH;
        break;
    case '%':
        if (n == '=') { p->pos++; p->tok = TK_PCTEQ; }
        else p->tok = TK_PCT;
        break;
    case '=':
        if (n == '=') {
            p->pos++;
            if (p->pos < p->end && p->src[p->pos] == '=') { p->pos++; p->tok = TK_EQEQEQ; }
            else p->tok = TK_EQEQ;
        } else if (n == '>') {
            p->pos++;
            p->tok = TK_ARROW;
        } else p->tok = TK_EQ;
        break;
    case '!':
        if (n == '=') {
            p->pos++;
            if (p->pos < p->end && p->src[p->pos] == '=') { p->pos++; p->tok = TK_NEE; }
            else p->tok = TK_NE;
        } else p->tok = TK_BANG;
        break;
    case '<':
        if (n == '<') {
            p->pos++;
            if (p->pos < p->end && p->src[p->pos] == '=') { p->pos++; p->tok = TK_SHLEQ; }
            else p->tok = TK_SHL;
        } else if (n == '=') { p->pos++; p->tok = TK_LE; }
        else p->tok = TK_LT;
        break;
    case '>':
        if (n == '>') {
            p->pos++;
            if (p->pos < p->end && p->src[p->pos] == '>') { p->pos++; }
            if (p->pos < p->end && p->src[p->pos] == '=') { p->pos++; p->tok = TK_SHREQ; }
            else p->tok = TK_SHR;
        } else if (n == '=') { p->pos++; p->tok = TK_GE; }
        else p->tok = TK_GT;
        break;
    case '&':
        if (n == '&') { p->pos++; p->tok = TK_AND; }
        else if (n == '=') { p->pos++; p->tok = TK_AMPEQ; }
        else p->tok = TK_AMP;
        break;
    case '|':
        if (n == '|') { p->pos++; p->tok = TK_OR; }
        else if (n == '=') { p->pos++; p->tok = TK_PIPEEQ; }
        else p->tok = TK_PIPE;
        break;
    case '^':
        if (n == '=') { p->pos++; p->tok = TK_CARETEQ; }
        else p->tok = TK_CARET;
        break;
    default:
        p->tok = TK_ERR;
        break;
    }
    p->tok_len = p->pos - p->tok_start;
}

static int j9_kw(const J9_P *p, const char J9_FAR *kw)
{
    return p->tok == TK_ID && j9_fcstreq(p->src + p->tok_start, p->tok_len, kw);
}

static int j9_expect(J9_VM J9_FAR *vm, J9_P *p, int tk, const char J9_FAR *msg)
{
    if (p->tok != tk) {
        if (!p->skip) j9_set_err(vm, msg, J9_FLOW_ERR);
        return 0;
    }
    j9_next(p);
    return 1;
}

/* Decode escape sequences from src[start..start+len] into a JS string value */
static J9_VAL j9_decode_str(J9_VM J9_FAR *vm, const char J9_FAR *src, unsigned int len)
{
    unsigned int i = 0;
    unsigned int o = 0;
    unsigned int cap = J9_SCRATCH_CAP - 1U;
    char J9_FAR *dst = vm->scratch;

    while (i < len && o < cap) {
        int c = (unsigned char)src[i++];
        if (c == '\\' && i < len) {
            int e = (unsigned char)src[i++];
            switch (e) {
            case 'n': dst[o++] = '\n'; break;
            case 'r': dst[o++] = '\r'; break;
            case 't': dst[o++] = '\t'; break;
            case 'b': dst[o++] = '\b'; break;
            case 'f': dst[o++] = '\f'; break;
            case '0': dst[o++] = '\0'; break;
            case 'x':
                if (i + 1 < len) {
                    int h1 = j9_hex_val((unsigned char)src[i]);
                    int h2 = j9_hex_val((unsigned char)src[i + 1]);
                    if (h1 >= 0 && h2 >= 0) {
                        dst[o++] = (char)((h1 << 4) | h2);
                        i += 2;
                        break;
                    }
                }
                dst[o++] = (char)e;
                break;
            case 'u':
                if (i + 3 < len) {
                    int u0 = j9_hex_val((unsigned char)src[i]);
                    int u1 = j9_hex_val((unsigned char)src[i + 1]);
                    int u2 = j9_hex_val((unsigned char)src[i + 2]);
                    int u3 = j9_hex_val((unsigned char)src[i + 3]);
                    if (u0 >= 0 && u1 >= 0 && u2 >= 0 && u3 >= 0) {
                        int cp = (u0 << 12) | (u1 << 8) | (u2 << 4) | u3;
                        dst[o++] = (cp > 0 && cp < 128) ? (char)cp : '?';
                        i += 4;
                        break;
                    }
                }
                dst[o++] = (char)e;
                break;
            default: dst[o++] = (char)e; break;
            }
        } else {
            dst[o++] = (char)c;
        }
    }
    dst[o] = '\0';
    return j9_strn(vm, dst, o);
}

/* ---- L-value read/write helpers ---- */

static J9_VAL j9_lv_get(J9_VM J9_FAR *vm, const J9_LVAL *lv)
{
    if (lv->kind == J9_LV_BIND) {
        if (lv->bind_idx != J9_NONE) return BINDS(vm)[lv->bind_idx].val;
        return j9_undef();
    }
    if (lv->kind == J9_LV_PROP) {
        const char J9_FAR *kp = (lv->src_key ? vm->src_pool : vm->str_pool) + lv->key_off;
        return j9_obj_get_raw(vm, lv->obj, kp, lv->key_len);
    }
    if (lv->kind == J9_LV_ARR) {
        return j9_arr_get(vm, lv->obj, (int)lv->idx);
    }
    return j9_undef();
}

static void j9_lv_set(J9_VM J9_FAR *vm, const J9_LVAL *lv, J9_VAL val)
{
    if (lv->kind == J9_LV_BIND) {
        if (lv->bind_idx != J9_NONE) {
            if (!(BINDS(vm)[lv->bind_idx].flags & J9_PF_CONST)) {
                BINDS(vm)[lv->bind_idx].val = val;
            }
        } else {
            /* Implicit global assignment */
            const char J9_FAR *kp = (lv->src_key ? vm->src_pool : vm->str_pool) + lv->key_off;
            j9_def_bind(vm, 0, kp, lv->key_len, val, 0);
            if (vm->global_obj >= 0) {
                j9_obj_set_raw(vm, vm->global_obj, kp, lv->key_len, val);
            }
        }
    } else if (lv->kind == J9_LV_PROP) {
        const char J9_FAR *kp = (lv->src_key ? vm->src_pool : vm->str_pool) + lv->key_off;
        j9_obj_set_raw(vm, lv->obj, kp, lv->key_len, val);
    } else if (lv->kind == J9_LV_ARR) {
        j9_arr_set(vm, lv->obj, (int)lv->idx, val);
    }
}

/* ---- Built-in String methods ---- */

static J9_VAL j9_str_method(J9_VM J9_FAR *vm, J9_VAL sv,
                            const char J9_FAR *m, unsigned int mlen,
                            int argc, J9_VAL J9_FAR *argv)
{
    const char J9_FAR *s = j9_str_ptr(vm, sv);
    unsigned int slen = sv.len;

    if (j9_fcstreq(m, mlen, "charAt")) {
        long idx = (argc > 0) ? j9_to_num(vm, argv[0]) : 0L;
        if (idx < 0L || (unsigned long)idx >= (unsigned long)slen) return j9_strn(vm, "", 0);
        return j9_strn(vm, s + (unsigned int)idx, 1);
    }
    if (j9_fcstreq(m, mlen, "charCodeAt")) {
        long idx = (argc > 0) ? j9_to_num(vm, argv[0]) : 0L;
        if (idx < 0L || (unsigned long)idx >= (unsigned long)slen) return j9_num(-1L);
        return j9_num((long)(unsigned char)s[(unsigned int)idx]);
    }
    if (j9_fcstreq(m, mlen, "indexOf") || j9_fcstreq(m, mlen, "includes")) {
        int is_inc = j9_fcstreq(m, mlen, "includes");
        J9_VAL needle = (argc > 0) ? j9_val_to_str_val(vm, argv[0]) : j9_strn(vm, "", 0);
        const char J9_FAR *ns = j9_str_ptr(vm, needle);
        unsigned int nlen = needle.len;
        long from = (argc > 1) ? j9_to_num(vm, argv[1]) : 0L;
        unsigned int i;
        if (from < 0L) from = 0L;
        if (nlen == 0) return is_inc ? j9_bool(1) : j9_num(from);
        if ((unsigned long)from > (unsigned long)slen || nlen > slen) {
            return is_inc ? j9_bool(0) : j9_num(-1L);
        }
        for (i = (unsigned int)from; i + nlen <= slen; i++) {
            if (j9_fmemeq(s + i, ns, nlen)) return is_inc ? j9_bool(1) : j9_num((long)i);
        }
        return is_inc ? j9_bool(0) : j9_num(-1L);
    }
    if (j9_fcstreq(m, mlen, "startsWith")) {
        J9_VAL pfx = (argc > 0) ? j9_val_to_str_val(vm, argv[0]) : j9_strn(vm, "", 0);
        if (pfx.len > slen) return j9_bool(0);
        return j9_bool(j9_fmemeq(s, j9_str_ptr(vm, pfx), pfx.len));
    }
    if (j9_fcstreq(m, mlen, "endsWith")) {
        J9_VAL sfx = (argc > 0) ? j9_val_to_str_val(vm, argv[0]) : j9_strn(vm, "", 0);
        if (sfx.len > slen) return j9_bool(0);
        return j9_bool(j9_fmemeq(s + (slen - sfx.len), j9_str_ptr(vm, sfx), sfx.len));
    }
    if (j9_fcstreq(m, mlen, "slice") || j9_fcstreq(m, mlen, "substring")) {
        int is_sub = j9_fcstreq(m, mlen, "substring");
        long a = (argc > 0) ? j9_to_num(vm, argv[0]) : 0L;
        long b = (argc > 1 && argv[1].type != J9_UNDEF) ? j9_to_num(vm, argv[1]) : (long)slen;
        if (is_sub) {
            if (a < 0L) a = 0L;
            if (b < 0L) b = 0L;
            if (a > b) { long t = a; a = b; b = t; }
        } else {
            if (a < 0L) a = (long)slen + a;
            if (b < 0L) b = (long)slen + b;
            if (a < 0L) a = 0L;
            if (b < 0L) b = 0L;
        }
        if (a > (long)slen) a = (long)slen;
        if (b > (long)slen) b = (long)slen;
        if (b <= a) return j9_strn(vm, "", 0);
        return j9_strn(vm, s + (unsigned int)a, (unsigned int)(b - a));
    }
    if (j9_fcstreq(m, mlen, "toUpperCase") || j9_fcstreq(m, mlen, "toLowerCase")) {
        int up = j9_fcstreq(m, mlen, "toUpperCase");
        unsigned int i;
        unsigned int n = (slen < J9_SCRATCH_CAP - 1U) ? slen : (J9_SCRATCH_CAP - 1U);
        for (i = 0; i < n; i++) {
            int ch = (unsigned char)s[i];
            vm->scratch[i] = (char)(up ? j9_to_upper_ch(ch) : j9_to_lower_ch(ch));
        }
        vm->scratch[n] = '\0';
        return j9_strn(vm, vm->scratch, n);
    }
    if (j9_fcstreq(m, mlen, "trim")) {
        unsigned int a = 0, b = slen;
        while (a < b && j9_is_space((unsigned char)s[a])) a++;
        while (b > a && j9_is_space((unsigned char)s[b - 1U])) b--;
        return j9_strn(vm, s + a, b - a);
    }
    if (j9_fcstreq(m, mlen, "split")) {
        int arr = j9_new_arr(vm);
        J9_VAL sep;
        const char J9_FAR *sp;
        unsigned int splen;
        unsigned int i = 0, start = 0;
        if (arr < 0) return j9_undef();
        if (argc == 0 || argv[0].type == J9_UNDEF) {
            j9_arr_push(vm, arr, sv);
            return j9_make_arr_val(arr);
        }
        sep = j9_val_to_str_val(vm, argv[0]);
        sp = j9_str_ptr(vm, sep);
        splen = sep.len;
        if (splen == 0) {
            for (i = 0; i < slen; i++) {
                j9_arr_push(vm, arr, j9_strn(vm, s + i, 1));
                if (vm->flow == J9_FLOW_ERR) break;
            }
            return j9_make_arr_val(arr);
        }
        while (i <= slen) {
            if (i + splen <= slen && j9_fmemeq(s + i, sp, splen)) {
                j9_arr_push(vm, arr, j9_strn(vm, s + start, i - start));
                i += splen;
                start = i;
            } else {
                i++;
            }
            if (vm->flow == J9_FLOW_ERR) break;
        }
        if (start <= slen && vm->flow != J9_FLOW_ERR) {
            j9_arr_push(vm, arr, j9_strn(vm, s + start, slen - start));
        }
        return j9_make_arr_val(arr);
    }
    if (j9_fcstreq(m, mlen, "replace")) {
        J9_VAL find, rep;
        const char J9_FAR *fs;
        const char J9_FAR *rs;
        unsigned int flen, rlen, i;
        if (argc < 2) return sv;
        find = j9_val_to_str_val(vm, argv[0]);
        rep = j9_val_to_str_val(vm, argv[1]);
        fs = j9_str_ptr(vm, find);
        rs = j9_str_ptr(vm, rep);
        flen = find.len;
        rlen = rep.len;
        if (flen == 0) return j9_str_cat(vm, rs, rlen, s, slen);
        for (i = 0; i + flen <= slen; i++) {
            if (j9_fmemeq(s + i, fs, flen)) {
                unsigned int o = 0;
                unsigned int cap = J9_SCRATCH_CAP - 1U;
                unsigned int c1 = (i < cap) ? i : cap;
                unsigned int c2, c3;
                if (c1 > 0) j9_fmemcpy(vm->scratch, s, c1);
                o += c1;
                c2 = (rlen < cap - o) ? rlen : (cap - o);
                if (c2 > 0) j9_fmemcpy(vm->scratch + o, rs, c2);
                o += c2;
                c3 = ((slen - i - flen) < cap - o) ? (slen - i - flen) : (cap - o);
                if (c3 > 0) j9_fmemcpy(vm->scratch + o, s + i + flen, c3);
                o += c3;
                vm->scratch[o] = '\0';
                return j9_strn(vm, vm->scratch, o);
            }
        }
        return sv;
    }
    if (j9_fcstreq(m, mlen, "toString")) {
        return sv;
    }
    return j9_undef();
}

/* ---- Built-in Array methods ---- */

static J9_VAL j9_arr_method(J9_VM J9_FAR *vm, J9_VAL av,
                            const char J9_FAR *m, unsigned int mlen,
                            int argc, J9_VAL J9_FAR *argv)
{
    int arr = (int)av.i;
    int len = j9_arr_len(vm, arr);

    if (j9_fcstreq(m, mlen, "push")) {
        int i;
        for (i = 0; i < argc; i++) {
            j9_arr_push(vm, arr, argv[i]);
            if (vm->flow == J9_FLOW_ERR) break;
        }
        return j9_num((long)j9_arr_len(vm, arr));
    }
    if (j9_fcstreq(m, mlen, "pop")) {
        return j9_arr_pop(vm, arr);
    }
    if (j9_fcstreq(m, mlen, "shift")) {
        return j9_arr_shift(vm, arr);
    }
    if (j9_fcstreq(m, mlen, "reverse")) {
        int lo = 0, hi = len - 1;
        while (lo < hi) {
            J9_VAL tmp = j9_arr_get(vm, arr, lo);
            j9_arr_set(vm, arr, lo, j9_arr_get(vm, arr, hi));
            j9_arr_set(vm, arr, hi, tmp);
            lo++;
            hi--;
        }
        return av;
    }
    if (j9_fcstreq(m, mlen, "indexOf") || j9_fcstreq(m, mlen, "includes")) {
        int is_inc = j9_fcstreq(m, mlen, "includes");
        J9_VAL target = (argc > 0) ? argv[0] : j9_undef();
        int i;
        for (i = 0; i < len; i++) {
            if (j9_strict_eq(vm, j9_arr_get(vm, arr, i), target)) {
                return is_inc ? j9_bool(1) : j9_num((long)i);
            }
        }
        return is_inc ? j9_bool(0) : j9_num(-1L);
    }
    if (j9_fcstreq(m, mlen, "join")) {
        char sep_buf[64];
        unsigned int seplen;
        unsigned int pos = 0;
        unsigned int cap = J9_SCRATCH_CAP - 1U;
        int i;
        if (argc > 0 && argv[0].type != J9_UNDEF) {
            seplen = (unsigned int)j9_to_str(vm, argv[0], sep_buf, (int)sizeof(sep_buf));
        } else {
            sep_buf[0] = ',';
            sep_buf[1] = '\0';
            seplen = 1;
        }
        for (i = 0; i < len && pos < cap; i++) {
            J9_VAL el;
            int w;
            if (i > 0) {
                unsigned int c = (seplen < cap - pos) ? seplen : (cap - pos);
                j9_fmemcpy(vm->scratch + pos, sep_buf, c);
                pos += c;
            }
            el = j9_arr_get(vm, arr, i);
            if (el.type == J9_UNDEF || el.type == J9_NULL) continue;
            w = j9_to_str(vm, el, vm->scratch + pos, (int)(cap - pos + 1U));
            pos += (unsigned int)w;
        }
        vm->scratch[pos] = '\0';
        return j9_strn(vm, vm->scratch, pos);
    }
    if (j9_fcstreq(m, mlen, "slice")) {
        int out = j9_new_arr(vm);
        long a = (argc > 0) ? j9_to_num(vm, argv[0]) : 0L;
        long b = (argc > 1 && argv[1].type != J9_UNDEF) ? j9_to_num(vm, argv[1]) : (long)len;
        long i;
        if (out < 0) return j9_undef();
        if (a < 0L) a = (long)len + a;
        if (b < 0L) b = (long)len + b;
        if (a < 0L) a = 0L;
        if (b > (long)len) b = (long)len;
        for (i = a; i < b; i++) {
            j9_arr_push(vm, out, j9_arr_get(vm, arr, (int)i));
            if (vm->flow == J9_FLOW_ERR) break;
        }
        return j9_make_arr_val(out);
    }
    if (j9_fcstreq(m, mlen, "concat")) {
        int out = j9_new_arr(vm);
        int i, k;
        if (out < 0) return j9_undef();
        for (i = 0; i < len; i++) j9_arr_push(vm, out, j9_arr_get(vm, arr, i));
        for (k = 0; k < argc; k++) {
            if (argv[k].type == J9_ARR) {
                int a2 = (int)argv[k].i;
                int l2 = j9_arr_len(vm, a2);
                for (i = 0; i < l2; i++) j9_arr_push(vm, out, j9_arr_get(vm, a2, i));
            } else {
                j9_arr_push(vm, out, argv[k]);
            }
        }
        return j9_make_arr_val(out);
    }
    if (j9_fcstreq(m, mlen, "forEach")) {
        int i;
        if (argc < 1) return j9_undef();
        for (i = 0; i < len; i++) {
            J9_VAL cargs[3];
            J9_VAL ret;
            cargs[0] = j9_arr_get(vm, arr, i);
            cargs[1] = j9_num((long)i);
            cargs[2] = av;
            if (j9_invoke_val(vm, argv[0], j9_undef(), 3, cargs, &ret) != 0) break;
        }
        return j9_undef();
    }
    if (j9_fcstreq(m, mlen, "map")) {
        int out = j9_new_arr(vm);
        int i;
        if (out < 0 || argc < 1) return j9_undef();
        for (i = 0; i < len; i++) {
            J9_VAL cargs[3];
            J9_VAL ret = j9_undef();
            cargs[0] = j9_arr_get(vm, arr, i);
            cargs[1] = j9_num((long)i);
            cargs[2] = av;
            if (j9_invoke_val(vm, argv[0], j9_undef(), 3, cargs, &ret) != 0) break;
            j9_arr_push(vm, out, ret);
            if (vm->flow == J9_FLOW_ERR) break;
        }
        return j9_make_arr_val(out);
    }
    if (j9_fcstreq(m, mlen, "filter")) {
        int out = j9_new_arr(vm);
        int i;
        if (out < 0 || argc < 1) return j9_undef();
        for (i = 0; i < len; i++) {
            J9_VAL el = j9_arr_get(vm, arr, i);
            J9_VAL cargs[3];
            J9_VAL ret = j9_undef();
            cargs[0] = el;
            cargs[1] = j9_num((long)i);
            cargs[2] = av;
            if (j9_invoke_val(vm, argv[0], j9_undef(), 3, cargs, &ret) != 0) break;
            if (j9_to_bool(vm, ret)) j9_arr_push(vm, out, el);
            if (vm->flow == J9_FLOW_ERR) break;
        }
        return j9_make_arr_val(out);
    }
    if (j9_fcstreq(m, mlen, "reduce")) {
        J9_VAL acc;
        int start = 0;
        int i;
        if (argc < 1) return j9_undef();
        if (argc >= 2) {
            acc = argv[1];
        } else {
            if (len == 0) return j9_undef();
            acc = j9_arr_get(vm, arr, 0);
            start = 1;
        }
        for (i = start; i < len; i++) {
            J9_VAL cargs[4];
            J9_VAL ret = j9_undef();
            cargs[0] = acc;
            cargs[1] = j9_arr_get(vm, arr, i);
            cargs[2] = j9_num((long)i);
            cargs[3] = av;
            if (j9_invoke_val(vm, argv[0], j9_undef(), 4, cargs, &ret) != 0) break;
            acc = ret;
        }
        return acc;
    }
    if (j9_fcstreq(m, mlen, "toString")) {
        J9_VAL sep = j9_strn(vm, ",", 1);
        return j9_arr_method(vm, av, "join", 4, 1, &sep);
    }
    return j9_undef();
}

/* ---- Function creation & parameter binding ---- */

static void j9_skip_balanced(J9_P *p, int open_tk, int close_tk)
{
    int depth = 1;
    while (p->tok != TK_EOF && depth > 0) {
        if (p->tok == open_tk) depth++;
        else if (p->tok == close_tk) {
            depth--;
            if (depth == 0) break;
        }
        if (p->tok == TK_TPL) {
            /* Scan past template literal */
            int tdepth = 0;
            while (p->pos < p->end) {
                int ch = (unsigned char)p->src[p->pos++];
                if (ch == '\\' && p->pos < p->end) { p->pos++; continue; }
                if (ch == '$' && p->pos < p->end && p->src[p->pos] == '{') {
                    p->pos++;
                    tdepth++;
                    continue;
                }
                if (ch == '}' && tdepth > 0) { tdepth--; continue; }
                if (ch == '`' && tdepth == 0) break;
            }
        }
        j9_next(p);
    }
}

static unsigned int j9_new_fn(J9_VM J9_FAR *vm,
                              unsigned int params_off, unsigned int params_len,
                              unsigned int body_off, unsigned int body_len,
                              unsigned char is_expr, unsigned char is_arrow,
                              J9_VAL bound_this)
{
    unsigned int fi;
    if (vm->n_fns >= J9_MAX_FNS) {
        j9_set_err(vm, "Out of function slots", J9_FLOW_ERR);
        return J9_NONE;
    }
    fi = vm->n_fns++;
    FNS(vm)[fi].params_off = params_off;
    FNS(vm)[fi].params_len = params_len;
    FNS(vm)[fi].body_off = body_off;
    FNS(vm)[fi].body_len = body_len;
    FNS(vm)[fi].env_scope = vm->cur_scope;
    FNS(vm)[fi].is_expr = is_expr;
    FNS(vm)[fi].is_arrow = is_arrow;
    FNS(vm)[fi].bound_this = bound_this;
    /* Mark enclosing scopes as captured so closures keep their env alive */
    {
        unsigned int s = vm->cur_scope;
        while (s != J9_NONE && s < vm->n_scopes && !SCOPES(vm)[s].captured) {
            SCOPES(vm)[s].captured = 1;
            s = SCOPES(vm)[s].parent;
        }
    }
    return fi;
}

static J9_VAL j9_parse_fn_tail(J9_VM J9_FAR *vm, J9_P *p, J9_VAL *name_out,
                               unsigned int *name_off_out, unsigned int *name_len_out)
{
    unsigned int poff, plen, boff, blen, fi;
    if (name_off_out) *name_off_out = 0;
    if (name_len_out) *name_len_out = 0;
    if (name_out) *name_out = j9_undef();

    if (p->tok == TK_ID) {
        if (name_off_out) *name_off_out = p->tok_start;
        if (name_len_out) *name_len_out = p->tok_len;
        j9_next(p);
    }
    if (!j9_expect(vm, p, TK_LP, "Expected '(' in function")) return j9_undef();
    poff = p->tok_start;
    j9_skip_balanced(p, TK_LP, TK_RP);
    plen = (p->tok_start >= poff) ? (p->tok_start - poff) : 0;
    if (!j9_expect(vm, p, TK_RP, "Expected ')' after params")) return j9_undef();
    if (!j9_expect(vm, p, TK_LB, "Expected '{' in function body")) return j9_undef();
    boff = p->tok_start;
    j9_skip_balanced(p, TK_LB, TK_RB);
    blen = (p->tok_start >= boff) ? (p->tok_start - boff) : 0;
    if (!j9_expect(vm, p, TK_RB, "Expected '}' after function body")) return j9_undef();

    if (p->skip) return j9_undef();
    fi = j9_new_fn(vm, poff, plen, boff, blen, 0, 0, j9_undef());
    if (fi == J9_NONE) return j9_undef();
    return j9_make_fn_val(fi);
}

/* Check if current '(' starts an arrow function parameter list "(...) =>" */
static int j9_is_arrow_lp(const J9_P *p)
{
    J9_P tmp = *p;
    int depth = 1;
    j9_next(&tmp);
    while (tmp.tok != TK_EOF && depth > 0) {
        if (tmp.tok == TK_LP) depth++;
        else if (tmp.tok == TK_RP) {
            depth--;
            if (depth == 0) {
                j9_next(&tmp);
                return tmp.tok == TK_ARROW;
            }
        } else if (tmp.tok == TK_LB || tmp.tok == TK_RB || tmp.tok == TK_SEMI) {
            return 0;
        }
        j9_next(&tmp);
    }
    return 0;
}

static J9_VAL j9_parse_arrow_body(J9_VM J9_FAR *vm, J9_P *p,
                                  unsigned int poff, unsigned int plen, J9_VAL cur_this)
{
    unsigned int boff, blen, fi;
    unsigned char is_expr = 0;

    if (p->tok == TK_LB) {
        j9_next(p);
        boff = p->tok_start;
        j9_skip_balanced(p, TK_LB, TK_RB);
        blen = (p->tok_start >= boff) ? (p->tok_start - boff) : 0;
        j9_expect(vm, p, TK_RB, "Expected '}' in arrow function");
    } else {
        J9_P sp = *p;
        sp.skip = 1;
        boff = sp.tok_start;
        j9_eval_expr(vm, &sp, 2, (J9_LVAL *)0);
        blen = (sp.tok_start >= boff) ? (sp.tok_start - boff) : 0;
        *p = sp;
        p->skip = 0;
        is_expr = 1;
    }

    if (p->skip) return j9_undef();
    fi = j9_new_fn(vm, poff, plen, boff, blen, is_expr, 1, cur_this);
    if (fi == J9_NONE) return j9_undef();
    return j9_make_fn_val(fi);
}

/* ---- Call invocation ---- */

static int j9_invoke_val(J9_VM J9_FAR *vm, J9_VAL fn_val, J9_VAL this_val,
                         int argc, J9_VAL J9_FAR *argv, J9_VAL J9_FAR *out_val)
{
    J9_VAL res = j9_undef();
    if (out_val) *out_val = res;
    if (!j9_tick_gas(vm)) return -2;

    if (fn_val.type == J9_NFN) {
        unsigned int ni = (unsigned int)fn_val.i;
        unsigned char saved_flow = vm->flow;
        J9_VAL saved_fv = vm->flow_val;
        if (ni >= vm->n_nfns || !NFNS(vm)[ni].fn) {
            j9_set_err(vm, "Invalid native function", J9_FLOW_ERR);
            return -1;
        }
        vm->flow = J9_FLOW_NONE;
        res = NFNS(vm)[ni].fn(vm, NFNS(vm)[ni].user, &this_val, argc, argv);
        if (out_val) *out_val = res;
        if (vm->flow == J9_FLOW_GAS) return -2;
        if (vm->flow == J9_FLOW_ERR) return -1;
        if (vm->flow == J9_FLOW_THROW) return -3;
        vm->flow = saved_flow;
        vm->flow_val = saved_fv;
        return 0;
    }

    if (fn_val.type == J9_FN) {
        unsigned int fi = (unsigned int)fn_val.i;
        J9_FN_REC J9_FAR *fn;
        unsigned int saved_scope;
        unsigned int saved_n_scopes;
        unsigned int saved_n_binds;
        unsigned char saved_flow;
        J9_VAL saved_fv;
        unsigned int new_scope;
        J9_P pp, bp;
        int ai = 0;

        if (fi >= vm->n_fns) {
            j9_set_err(vm, "Invalid function", J9_FLOW_ERR);
            return -1;
        }
        if (vm->in_call_depth >= J9_MAX_DEPTH) {
            j9_set_err(vm, "Stack overflow (max call depth)", J9_FLOW_ERR);
            return -1;
        }
        fn = &FNS(vm)[fi];
        saved_scope = vm->cur_scope;
        saved_n_scopes = vm->n_scopes;
        saved_n_binds = vm->n_binds;
        saved_flow = vm->flow;
        saved_fv = vm->flow_val;
        new_scope = j9_push_scope(vm, fn->env_scope);
        if (vm->flow == J9_FLOW_ERR) return -1;

        vm->cur_scope = new_scope;
        vm->flow = J9_FLOW_NONE;
        vm->in_call_depth++;

        /* Bind 'this' */
        j9_def_bind(vm, new_scope, "this", 4,
                    fn->is_arrow ? fn->bound_this : this_val, 0);

        /* Bind parameters */
        pp.src = vm->src_pool;
        pp.pos = fn->params_off;
        pp.end = fn->params_off + fn->params_len;
        pp.skip = 0;
        j9_next(&pp);
        while (pp.tok == TK_ID) {
            J9_VAL av = (ai < argc) ? argv[ai] : j9_undef();
            j9_def_bind(vm, new_scope, pp.src + pp.tok_start, pp.tok_len, av, 0);
            ai++;
            j9_next(&pp);
            if (pp.tok == TK_COMMA) j9_next(&pp);
        }

        /* Execute body */
        bp.src = vm->src_pool;
        bp.pos = fn->body_off;
        bp.end = fn->body_off + fn->body_len;
        bp.skip = 0;
        j9_next(&bp);
        if (fn->is_expr) {
            res = j9_eval_expr(vm, &bp, 2, (J9_LVAL *)0);
        } else {
            j9_hoist_fns(vm, &bp, fn->body_off, fn->body_off + fn->body_len);
            while (bp.tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
                j9_eval_stmt(vm, &bp, (J9_VAL *)0);
            }
            if (vm->flow == J9_FLOW_RETURN) {
                res = vm->flow_val;
                vm->flow = J9_FLOW_NONE;
            }
        }

        vm->in_call_depth--;
        vm->cur_scope = saved_scope;
        /* Reclaim frame scope & bindings if no closure captured this scope */
        if (!SCOPES(vm)[new_scope].captured && vm->n_scopes == saved_n_scopes + 1U) {
            vm->n_scopes = saved_n_scopes;
            vm->n_binds = saved_n_binds;
        }
        if (out_val) *out_val = res;
        if (vm->flow == J9_FLOW_GAS) return -2;
        if (vm->flow == J9_FLOW_ERR) return -1;
        if (vm->flow == J9_FLOW_THROW) return -3;
        vm->flow = saved_flow;
        vm->flow_val = saved_fv;
        return 0;
    }

    j9_set_err(vm, "Value is not callable", J9_FLOW_ERR);
    return -1;
}

int j9_call(J9_VM J9_FAR *vm, J9_VAL fn_val, J9_VAL this_val,
            int argc, J9_VAL J9_FAR *argv, J9_VAL J9_FAR *out_val)
{
    if (!vm || !vm->src_pool) return -1;
    vm->flow = J9_FLOW_NONE;
    vm->err[0] = '\0';
    return j9_invoke_val(vm, fn_val, this_val, argc, argv, out_val);
}

/* ---- Template literal evaluation ---- */

static J9_VAL j9_eval_template(J9_VM J9_FAR *vm, J9_P *p)
{
    J9_VAL acc = j9_strn(vm, "", 0);
    unsigned int seg_start = p->tok_start;

    while (p->pos < p->end) {
        int ch = (unsigned char)p->src[p->pos];
        if (ch == '`') {
            if (!p->skip && p->pos > seg_start) {
                J9_VAL lit = j9_decode_str(vm, p->src + seg_start, p->pos - seg_start);
                acc = j9_str_cat(vm, j9_str_ptr(vm, acc), acc.len, j9_str_ptr(vm, lit), lit.len);
            }
            p->pos++;
            break;
        }
        if (ch == '\\' && p->pos + 1 < p->end) {
            p->pos += 2;
            continue;
        }
        if (ch == '$' && p->pos + 1 < p->end && p->src[p->pos + 1] == '{') {
            J9_VAL expr_val, s_val;
            int depth = 1;
            unsigned int expr_start, expr_end;
            if (!p->skip && p->pos > seg_start) {
                J9_VAL lit = j9_decode_str(vm, p->src + seg_start, p->pos - seg_start);
                acc = j9_str_cat(vm, j9_str_ptr(vm, acc), acc.len, j9_str_ptr(vm, lit), lit.len);
            }
            p->pos += 2;
            expr_start = p->pos;
            while (p->pos < p->end && depth > 0) {
                int ec = (unsigned char)p->src[p->pos];
                if (ec == '\'' || ec == '"') {
                    int q = ec;
                    p->pos++;
                    while (p->pos < p->end) {
                        int sc = (unsigned char)p->src[p->pos++];
                        if (sc == '\\' && p->pos < p->end) { p->pos++; continue; }
                        if (sc == q) break;
                    }
                    continue;
                }
                if (ec == '{') depth++;
                else if (ec == '}') {
                    depth--;
                    if (depth == 0) break;
                }
                p->pos++;
            }
            expr_end = p->pos;
            if (p->pos < p->end && p->src[p->pos] == '}') p->pos++;
            if (!p->skip) {
                J9_P ep;
                ep.src = p->src;
                ep.pos = expr_start;
                ep.end = expr_end;
                ep.skip = 0;
                j9_next(&ep);
                expr_val = j9_eval_expr(vm, &ep, 1, (J9_LVAL *)0);
                s_val = j9_val_to_str_val(vm, expr_val);
                acc = j9_str_cat(vm, j9_str_ptr(vm, acc), acc.len, j9_str_ptr(vm, s_val), s_val.len);
                if (vm->flow != J9_FLOW_NONE) break;
            }
            seg_start = p->pos;
            continue;
        }
        p->pos++;
    }
    j9_next(p);
    return acc;
}

/* ---- Pratt Expression Parser & Evaluator ---- */

static int j9_bin_prec(int tk)
{
    switch (tk) {
    case TK_COMMA:    return 1;
    case TK_EQ:
    case TK_PLUSEQ:
    case TK_MINUSEQ:
    case TK_STAREQ:
    case TK_SLASHEQ:
    case TK_PCTEQ:
    case TK_AMPEQ:
    case TK_PIPEEQ:
    case TK_CARETEQ:
    case TK_SHLEQ:
    case TK_SHREQ:    return 2;
    case TK_QMARK:    return 3;
    case TK_OR:       return 4;
    case TK_AND:      return 5;
    case TK_PIPE:     return 6;
    case TK_CARET:    return 7;
    case TK_AMP:      return 8;
    case TK_EQEQ:
    case TK_NE:
    case TK_EQEQEQ:
    case TK_NEE:      return 9;
    case TK_LT:
    case TK_LE:
    case TK_GT:
    case TK_GE:       return 10;
    case TK_SHL:
    case TK_SHR:      return 11;
    case TK_PLUS:
    case TK_MINUS:    return 12;
    case TK_STAR:
    case TK_SLASH:
    case TK_PCT:      return 13;
    default:          return 0;
    }
}

static J9_VAL j9_eval_primary(J9_VM J9_FAR *vm, J9_P *p, J9_LVAL *lv_out)
{
    J9_VAL val = j9_undef();
    if (lv_out) lv_out->kind = J9_LV_NONE;

    if (!j9_tick_gas(vm)) return j9_undef();

    /* Prefix unary operators */
    if (p->tok == TK_BANG) {
        j9_next(p);
        val = j9_eval_expr(vm, p, 14, (J9_LVAL *)0);
        return p->skip ? j9_undef() : j9_bool(!j9_to_bool(vm, val));
    }
    if (p->tok == TK_TILDE) {
        j9_next(p);
        val = j9_eval_expr(vm, p, 14, (J9_LVAL *)0);
        return p->skip ? j9_undef() : j9_num(~j9_to_num(vm, val));
    }
    if (p->tok == TK_MINUS) {
        j9_next(p);
        val = j9_eval_expr(vm, p, 14, (J9_LVAL *)0);
        return p->skip ? j9_undef() : j9_num(-j9_to_num(vm, val));
    }
    if (p->tok == TK_PLUS) {
        j9_next(p);
        val = j9_eval_expr(vm, p, 14, (J9_LVAL *)0);
        return p->skip ? j9_undef() : j9_num(j9_to_num(vm, val));
    }
    if (p->tok == TK_PP || p->tok == TK_MM) {
        int is_inc = (p->tok == TK_PP);
        J9_LVAL lv;
        lv.kind = J9_LV_NONE;
        j9_next(p);
        val = j9_eval_expr(vm, p, 14, &lv);
        if (!p->skip && lv.kind != J9_LV_NONE) {
            long n = j9_to_num(vm, j9_lv_get(vm, &lv)) + (is_inc ? 1L : -1L);
            val = j9_num(n);
            j9_lv_set(vm, &lv, val);
        }
        return val;
    }
    if (j9_kw(p, "typeof")) {
        j9_next(p);
        val = j9_eval_expr(vm, p, 14, (J9_LVAL *)0);
        if (p->skip) return j9_undef();
        switch (val.type) {
        case J9_UNDEF: return j9_str(vm, "undefined");
        case J9_NULL:
        case J9_OBJ:
        case J9_ARR:   return j9_str(vm, "object");
        case J9_BOOL:  return j9_str(vm, "boolean");
        case J9_NUM:   return j9_str(vm, "number");
        case J9_STR:   return j9_str(vm, "string");
        case J9_FN:
        case J9_NFN:   return j9_str(vm, "function");
        default:       return j9_str(vm, "undefined");
        }
    }
    if (j9_kw(p, "void")) {
        j9_next(p);
        j9_eval_expr(vm, p, 14, (J9_LVAL *)0);
        return j9_undef();
    }
    if (j9_kw(p, "delete")) {
        j9_next(p);
        j9_eval_expr(vm, p, 14, (J9_LVAL *)0);
        return j9_bool(1);
    }
    if (j9_kw(p, "new")) {
        j9_next(p);
        if (lv_out) lv_out->is_new = 1;
        val = j9_eval_expr(vm, p, 15, (J9_LVAL *)0);
        return val;
    }

    /* Atoms */
    if (p->tok == TK_NUM) {
        val = j9_num(p->tok_num);
        j9_next(p);
    } else if (p->tok == TK_STR) {
        if (!p->skip) val = j9_decode_str(vm, p->src + p->tok_start, p->tok_len);
        j9_next(p);
    } else if (p->tok == TK_TPL) {
        val = j9_eval_template(vm, p);
    } else if (j9_kw(p, "true")) {
        val = j9_bool(1);
        j9_next(p);
    } else if (j9_kw(p, "false")) {
        val = j9_bool(0);
        j9_next(p);
    } else if (j9_kw(p, "null")) {
        val = j9_null();
        j9_next(p);
    } else if (j9_kw(p, "undefined")) {
        val = j9_undef();
        j9_next(p);
    } else if (j9_kw(p, "function")) {
        j9_next(p);
        val = j9_parse_fn_tail(vm, p, (J9_VAL *)0, (unsigned int *)0, (unsigned int *)0);
    } else if (p->tok == TK_LP) {
        if (j9_is_arrow_lp(p)) {
            unsigned int poff, plen;
            J9_VAL cur_this = j9_undef();
            if (!p->skip) {
                unsigned int tbi = j9_find_bind(vm, vm->cur_scope, "this", 4);
                if (tbi != J9_NONE) cur_this = BINDS(vm)[tbi].val;
            }
            j9_next(p);
            poff = p->tok_start;
            j9_skip_balanced(p, TK_LP, TK_RP);
            plen = (p->tok_start >= poff) ? (p->tok_start - poff) : 0;
            j9_expect(vm, p, TK_RP, "Expected ')'");
            j9_expect(vm, p, TK_ARROW, "Expected '=>'");
            val = j9_parse_arrow_body(vm, p, poff, plen, cur_this);
        } else {
            j9_next(p);
            val = j9_eval_expr(vm, p, 1, (J9_LVAL *)0);
            j9_expect(vm, p, TK_RP, "Expected ')'");
        }
    } else if (p->tok == TK_LK) {
        /* Array literal */
        int arr = p->skip ? -1 : j9_new_arr(vm);
        j9_next(p);
        while (p->tok != TK_RK && p->tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
            J9_VAL el = j9_eval_expr(vm, p, 2, (J9_LVAL *)0);
            if (!p->skip && arr >= 0) j9_arr_push(vm, arr, el);
            if (p->tok == TK_COMMA) j9_next(p);
            else break;
        }
        j9_expect(vm, p, TK_RK, "Expected ']'");
        if (!p->skip && arr >= 0) val = j9_make_arr_val(arr);
    } else if (p->tok == TK_LB) {
        /* Object literal */
        int obj = p->skip ? -1 : j9_new_obj(vm);
        j9_next(p);
        while (p->tok != TK_RB && p->tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
            char key_buf[64];
            unsigned int klen = 0;
            J9_VAL kv, pv;
            int is_shorthand = 0;
            if (p->tok == TK_ID) {
                klen = (p->tok_len < 63U) ? p->tok_len : 63U;
                j9_fmemcpy(key_buf, p->src + p->tok_start, klen);
                key_buf[klen] = '\0';
                j9_next(p);
                if (p->tok != TK_COLON) is_shorthand = 1;
            } else if (p->tok == TK_STR) {
                if (!p->skip) {
                    kv = j9_decode_str(vm, p->src + p->tok_start, p->tok_len);
                    klen = (unsigned int)j9_to_str(vm, kv, key_buf, 64);
                }
                j9_next(p);
            } else if (p->tok == TK_NUM) {
                klen = j9_ltoa(p->tok_num, key_buf, 64);
                j9_next(p);
            } else {
                break;
            }
            if (is_shorthand) {
                pv = j9_undef();
                if (!p->skip) {
                    unsigned int bi = j9_find_bind(vm, vm->cur_scope, key_buf, klen);
                    if (bi != J9_NONE) pv = BINDS(vm)[bi].val;
                }
            } else {
                j9_expect(vm, p, TK_COLON, "Expected ':' in object literal");
                pv = j9_eval_expr(vm, p, 2, (J9_LVAL *)0);
            }
            if (!p->skip && obj >= 0) j9_obj_set_raw(vm, obj, key_buf, klen, pv);
            if (p->tok == TK_COMMA) j9_next(p);
            else break;
        }
        j9_expect(vm, p, TK_RB, "Expected '}'");
        if (!p->skip && obj >= 0) val = j9_make_obj_val(obj);
    } else if (p->tok == TK_ID) {
        unsigned int n_off = p->tok_start;
        unsigned int n_len = p->tok_len;
        j9_next(p);
        /* Single-param arrow function: x => ... */
        if (p->tok == TK_ARROW) {
            J9_VAL cur_this = j9_undef();
            if (!p->skip) {
                unsigned int tbi = j9_find_bind(vm, vm->cur_scope, "this", 4);
                if (tbi != J9_NONE) cur_this = BINDS(vm)[tbi].val;
            }
            j9_next(p);
            val = j9_parse_arrow_body(vm, p, n_off, n_len, cur_this);
        } else if (!p->skip) {
            unsigned int bi = j9_find_bind(vm, vm->cur_scope, p->src + n_off, n_len);
            if (bi != J9_NONE) {
                val = BINDS(vm)[bi].val;
            } else if (vm->global_obj >= 0) {
                val = j9_obj_get_raw(vm, vm->global_obj, p->src + n_off, n_len);
            }
            if (lv_out) {
                lv_out->kind = J9_LV_BIND;
                lv_out->bind_idx = bi;
                if (bi != J9_NONE) {
                    lv_out->src_key = 0;
                    lv_out->key_off = BINDS(vm)[bi].name_off;
                } else {
                    lv_out->src_key = 1;
                    lv_out->key_off = n_off;
                }
                lv_out->key_len = n_len;
            }
        }
    } else {
        if (!p->skip) j9_set_err(vm, "Unexpected token in expression", J9_FLOW_ERR);
        return j9_undef();
    }

    /* Postfix chain: .prop, [idx], (args), ++, -- */
    while (vm->flow == J9_FLOW_NONE) {
        if (p->tok == TK_DOT) {
            unsigned int k_off, k_len;
            j9_next(p);
            if (p->tok != TK_ID) {
                if (!p->skip) j9_set_err(vm, "Expected property name after '.'", J9_FLOW_ERR);
                return j9_undef();
            }
            k_off = p->tok_start;
            k_len = p->tok_len;
            j9_next(p);

            /* Direct method call on STR / ARR: s.slice(...), a.map(...) */
            if (p->tok == TK_LP && !p->skip && (val.type == J9_STR || val.type == J9_ARR)) {
                unsigned int arg_base = vm->n_args;
                int argc = 0;
                J9_VAL recv = val;
                j9_next(p);
                while (p->tok != TK_RP && p->tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
                    J9_VAL av = j9_eval_expr(vm, p, 2, (J9_LVAL *)0);
                    if (vm->n_args < J9_MAX_ARGS) vm->args[vm->n_args++] = av;
                    argc++;
                    if (p->tok == TK_COMMA) j9_next(p);
                    else break;
                }
                j9_expect(vm, p, TK_RP, "Expected ')'");
                if (vm->flow == J9_FLOW_NONE) {
                    if (recv.type == J9_STR) {
                        val = j9_str_method(vm, recv, p->src + k_off, k_len, argc, vm->args + arg_base);
                    } else {
                        val = j9_arr_method(vm, recv, p->src + k_off, k_len, argc, vm->args + arg_base);
                    }
                }
                vm->n_args = arg_base;
                if (lv_out) lv_out->kind = J9_LV_NONE;
                continue;
            }

            if (!p->skip) {
                J9_VAL this_prev = val;
                if (val.type == J9_OBJ) {
                    if (lv_out) {
                        lv_out->kind = J9_LV_PROP;
                        lv_out->src_key = 1;
                        lv_out->obj = (int)val.i;
                        lv_out->key_off = k_off;
                        lv_out->key_len = k_len;
                        lv_out->base_val = this_prev;
                    }
                    val = j9_obj_get_raw(vm, (int)val.i, p->src + k_off, k_len);
                } else if (val.type == J9_STR && j9_fcstreq(p->src + k_off, k_len, "length")) {
                    val = j9_num((long)val.len);
                    if (lv_out) lv_out->kind = J9_LV_NONE;
                } else if (val.type == J9_ARR && j9_fcstreq(p->src + k_off, k_len, "length")) {
                    val = j9_num((long)j9_arr_len(vm, (int)val.i));
                    if (lv_out) lv_out->kind = J9_LV_NONE;
                } else {
                    val = j9_undef();
                    if (lv_out) lv_out->kind = J9_LV_NONE;
                }
            }
        } else if (p->tok == TK_LK) {
            J9_VAL key_val;
            J9_VAL base = val;
            j9_next(p);
            key_val = j9_eval_expr(vm, p, 1, (J9_LVAL *)0);
            j9_expect(vm, p, TK_RK, "Expected ']'");
            if (!p->skip) {
                if (base.type == J9_ARR) {
                    if (key_val.type == J9_STR && j9_fcstreq(j9_str_ptr(vm, key_val), key_val.len, "length")) {
                        val = j9_num((long)j9_arr_len(vm, (int)base.i));
                        if (lv_out) lv_out->kind = J9_LV_NONE;
                    } else {
                        int idx = (int)j9_to_num(vm, key_val);
                        if (lv_out) {
                            lv_out->kind = J9_LV_ARR;
                            lv_out->obj = (int)base.i;
                            lv_out->idx = (unsigned int)(idx < 0 ? 0 : idx);
                            lv_out->base_val = base;
                        }
                        val = j9_arr_get(vm, (int)base.i, idx);
                    }
                } else if (base.type == J9_OBJ) {
                    char kb[64];
                    unsigned int kl = (unsigned int)j9_to_str(vm, key_val, kb, 64);
                    if (lv_out) {
                        unsigned int epi = j9_find_prop_raw(vm, (int)base.i, kb, kl);
                        lv_out->kind = J9_LV_PROP;
                        lv_out->src_key = 0;
                        lv_out->obj = (int)base.i;
                        lv_out->key_off = (epi != J9_NONE) ? PROPS(vm)[epi].key_off
                                                           : j9_intern_raw(vm, kb, kl);
                        lv_out->key_len = kl;
                        lv_out->base_val = base;
                    }
                    val = j9_obj_get_raw(vm, (int)base.i, kb, kl);
                } else if (base.type == J9_STR) {
                    int idx = (int)j9_to_num(vm, key_val);
                    if (idx >= 0 && (unsigned int)idx < base.len) {
                        val = j9_strn(vm, j9_str_ptr(vm, base) + (unsigned int)idx, 1);
                    } else {
                        val = j9_undef();
                    }
                    if (lv_out) lv_out->kind = J9_LV_NONE;
                } else {
                    val = j9_undef();
                    if (lv_out) lv_out->kind = J9_LV_NONE;
                }
            }
        } else if (p->tok == TK_LP) {
            unsigned int arg_base = vm->n_args;
            int argc = 0;
            J9_VAL this_v = j9_undef();
            J9_VAL callee = val;
            if (lv_out && lv_out->kind == J9_LV_PROP) this_v = lv_out->base_val;
            j9_next(p);
            while (p->tok != TK_RP && p->tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
                J9_VAL av = j9_eval_expr(vm, p, 2, (J9_LVAL *)0);
                if (!p->skip && vm->n_args < J9_MAX_ARGS) vm->args[vm->n_args++] = av;
                argc++;
                if (p->tok == TK_COMMA) j9_next(p);
                else break;
            }
            j9_expect(vm, p, TK_RP, "Expected ')'");
            if (!p->skip && vm->flow == J9_FLOW_NONE) {
                J9_VAL ret = j9_undef();
                j9_invoke_val(vm, callee, this_v, argc, vm->args + arg_base, &ret);
                val = ret;
            }
            vm->n_args = arg_base;
            if (lv_out) lv_out->kind = J9_LV_NONE;
        } else if (p->tok == TK_PP || p->tok == TK_MM) {
            int is_inc = (p->tok == TK_PP);
            j9_next(p);
            if (!p->skip && lv_out && lv_out->kind != J9_LV_NONE) {
                long old_n = j9_to_num(vm, j9_lv_get(vm, lv_out));
                j9_lv_set(vm, lv_out, j9_num(old_n + (is_inc ? 1L : -1L)));
                val = j9_num(old_n);
                lv_out->kind = J9_LV_NONE;
            }
        } else {
            break;
        }
    }
    return val;
}

static J9_VAL j9_eval_expr(J9_VM J9_FAR *vm, J9_P *p, int min_prec, J9_LVAL *lv_out)
{
    J9_LVAL lhs_lv;
    J9_VAL lhs;

    lhs_lv.kind = J9_LV_NONE;
    lhs_lv.is_new = 0;
    lhs = j9_eval_primary(vm, p, &lhs_lv);

    while (vm->flow == J9_FLOW_NONE) {
        int op = p->tok;
        int prec;
        /* Handle 'in' keyword operator at prec 10 */
        if (j9_kw(p, "in")) {
            J9_VAL rhs;
            prec = 10;
            if (prec < min_prec) break;
            j9_next(p);
            rhs = j9_eval_expr(vm, p, prec + 1, (J9_LVAL *)0);
            if (!p->skip) {
                char kb[64];
                unsigned int kl = (unsigned int)j9_to_str(vm, lhs, kb, 64);
                if (rhs.type == J9_OBJ) {
                    lhs = j9_bool(j9_find_prop_raw(vm, (int)rhs.i, kb, kl) != J9_NONE);
                } else if (rhs.type == J9_ARR) {
                    long idx = j9_parse_long(kb, kl, 10);
                    lhs = j9_bool(idx >= 0L && idx < (long)j9_arr_len(vm, (int)rhs.i));
                } else {
                    lhs = j9_bool(0);
                }
            }
            lhs_lv.kind = J9_LV_NONE;
            continue;
        }

        prec = j9_bin_prec(op);
        if (prec == 0 || prec < min_prec) break;

        if (op == TK_EQ || op == TK_PLUSEQ || op == TK_MINUSEQ ||
            op == TK_STAREQ || op == TK_SLASHEQ || op == TK_PCTEQ ||
            op == TK_AMPEQ || op == TK_PIPEEQ || op == TK_CARETEQ ||
            op == TK_SHLEQ || op == TK_SHREQ) {
            J9_VAL rhs;
            j9_next(p);
            rhs = j9_eval_expr(vm, p, 2, (J9_LVAL *)0);
            if (!p->skip && vm->flow == J9_FLOW_NONE && lhs_lv.kind != J9_LV_NONE) {
                if (op != TK_EQ) {
                    J9_VAL cur = j9_lv_get(vm, &lhs_lv);
                    if (op == TK_PLUSEQ) {
                        if (cur.type == J9_STR || rhs.type == J9_STR) {
                            J9_VAL sa = j9_val_to_str_val(vm, cur);
                            J9_VAL sb = j9_val_to_str_val(vm, rhs);
                            rhs = j9_str_cat(vm, j9_str_ptr(vm, sa), sa.len, j9_str_ptr(vm, sb), sb.len);
                        } else {
                            rhs = j9_num(j9_to_num(vm, cur) + j9_to_num(vm, rhs));
                        }
                    } else if (op == TK_MINUSEQ) rhs = j9_num(j9_to_num(vm, cur) - j9_to_num(vm, rhs));
                    else if (op == TK_STAREQ)  rhs = j9_num(j9_to_num(vm, cur) * j9_to_num(vm, rhs));
                    else if (op == TK_SLASHEQ) { long d = j9_to_num(vm, rhs); rhs = j9_num(d ? (j9_to_num(vm, cur) / d) : 0L); }
                    else if (op == TK_PCTEQ)   { long d = j9_to_num(vm, rhs); rhs = j9_num(d ? (j9_to_num(vm, cur) % d) : 0L); }
                    else if (op == TK_AMPEQ)   rhs = j9_num(j9_to_num(vm, cur) & j9_to_num(vm, rhs));
                    else if (op == TK_PIPEEQ)  rhs = j9_num(j9_to_num(vm, cur) | j9_to_num(vm, rhs));
                    else if (op == TK_CARETEQ) rhs = j9_num(j9_to_num(vm, cur) ^ j9_to_num(vm, rhs));
                    else if (op == TK_SHLEQ)   rhs = j9_num(j9_to_num(vm, cur) << (int)(j9_to_num(vm, rhs) & 31L));
                    else if (op == TK_SHREQ)   rhs = j9_num(j9_to_num(vm, cur) >> (int)(j9_to_num(vm, rhs) & 31L));
                }
                j9_lv_set(vm, &lhs_lv, rhs);
                lhs = rhs;
            }
            lhs_lv.kind = J9_LV_NONE;
            continue;
        }

        if (op == TK_QMARK) {
            int cond = p->skip ? 0 : j9_to_bool(vm, lhs);
            int saved_skip = p->skip;
            J9_VAL tval, fval;
            j9_next(p);
            p->skip = saved_skip || !cond;
            tval = j9_eval_expr(vm, p, 2, (J9_LVAL *)0);
            j9_expect(vm, p, TK_COLON, "Expected ':' in ternary");
            p->skip = saved_skip || cond;
            fval = j9_eval_expr(vm, p, 2, (J9_LVAL *)0);
            p->skip = saved_skip;
            lhs = cond ? tval : fval;
            lhs_lv.kind = J9_LV_NONE;
            continue;
        }

        if (op == TK_OR || op == TK_AND) {
            int saved_skip = p->skip;
            int take_rhs = 0;
            J9_VAL rhs;
            if (!saved_skip) {
                int b = j9_to_bool(vm, lhs);
                take_rhs = (op == TK_OR) ? !b : b;
            }
            j9_next(p);
            p->skip = saved_skip || !take_rhs;
            rhs = j9_eval_expr(vm, p, prec + 1, (J9_LVAL *)0);
            p->skip = saved_skip;
            if (!saved_skip && take_rhs) lhs = rhs;
            lhs_lv.kind = J9_LV_NONE;
            continue;
        }

        if (op == TK_COMMA) {
            j9_next(p);
            lhs = j9_eval_expr(vm, p, prec + 1, (J9_LVAL *)0);
            lhs_lv.kind = J9_LV_NONE;
            continue;
        }

        /* Standard left-associative binary operators */
        {
            J9_VAL rhs;
            j9_next(p);
            rhs = j9_eval_expr(vm, p, prec + 1, (J9_LVAL *)0);
            if (!p->skip && vm->flow == J9_FLOW_NONE) {
                switch (op) {
                case TK_PLUS:
                    if (lhs.type == J9_STR || rhs.type == J9_STR) {
                        J9_VAL sa = j9_val_to_str_val(vm, lhs);
                        J9_VAL sb = j9_val_to_str_val(vm, rhs);
                        lhs = j9_str_cat(vm, j9_str_ptr(vm, sa), sa.len, j9_str_ptr(vm, sb), sb.len);
                    } else {
                        lhs = j9_num(j9_to_num(vm, lhs) + j9_to_num(vm, rhs));
                    }
                    break;
                case TK_MINUS:  lhs = j9_num(j9_to_num(vm, lhs) - j9_to_num(vm, rhs)); break;
                case TK_STAR:   lhs = j9_num(j9_to_num(vm, lhs) * j9_to_num(vm, rhs)); break;
                case TK_SLASH:  { long d = j9_to_num(vm, rhs); lhs = j9_num(d ? (j9_to_num(vm, lhs) / d) : 0L); } break;
                case TK_PCT:    { long d = j9_to_num(vm, rhs); lhs = j9_num(d ? (j9_to_num(vm, lhs) % d) : 0L); } break;
                case TK_PIPE:   lhs = j9_num(j9_to_num(vm, lhs) | j9_to_num(vm, rhs)); break;
                case TK_CARET:  lhs = j9_num(j9_to_num(vm, lhs) ^ j9_to_num(vm, rhs)); break;
                case TK_AMP:    lhs = j9_num(j9_to_num(vm, lhs) & j9_to_num(vm, rhs)); break;
                case TK_SHL:    lhs = j9_num(j9_to_num(vm, lhs) << (int)(j9_to_num(vm, rhs) & 31L)); break;
                case TK_SHR:    lhs = j9_num(j9_to_num(vm, lhs) >> (int)(j9_to_num(vm, rhs) & 31L)); break;
                case TK_EQEQ:   lhs = j9_bool(j9_loose_eq(vm, lhs, rhs)); break;
                case TK_NE:     lhs = j9_bool(!j9_loose_eq(vm, lhs, rhs)); break;
                case TK_EQEQEQ: lhs = j9_bool(j9_strict_eq(vm, lhs, rhs)); break;
                case TK_NEE:    lhs = j9_bool(!j9_strict_eq(vm, lhs, rhs)); break;
                case TK_LT:     lhs = j9_bool(j9_val_cmp(vm, lhs, rhs) < 0); break;
                case TK_LE:     lhs = j9_bool(j9_val_cmp(vm, lhs, rhs) <= 0); break;
                case TK_GT:     lhs = j9_bool(j9_val_cmp(vm, lhs, rhs) > 0); break;
                case TK_GE:     lhs = j9_bool(j9_val_cmp(vm, lhs, rhs) >= 0); break;
                default: break;
                }
            }
            lhs_lv.kind = J9_LV_NONE;
        }
    }

    if (lv_out) *lv_out = lhs_lv;
    return lhs;
}

/* ---- Statement Parser & Evaluator ---- */

static void j9_skip_stmt(J9_VM J9_FAR *vm, J9_P *p)
{
    int saved = p->skip;
    unsigned char sf = vm->flow;
    J9_VAL sv = vm->flow_val;
    p->skip = 1;
    vm->flow = J9_FLOW_NONE;
    j9_eval_stmt(vm, p, (J9_VAL *)0);
    p->skip = saved;
    if (vm->flow != J9_FLOW_ERR && vm->flow != J9_FLOW_GAS) {
        vm->flow = sf;
        vm->flow_val = sv;
    }
}

static J9_VAL j9_eval_block(J9_VM J9_FAR *vm, J9_P *p, int push_scope, J9_VAL *last_out)
{
    J9_VAL last = j9_undef();
    unsigned int saved_scope = vm->cur_scope;
    (void)push_scope;
    if (!j9_expect(vm, p, TK_LB, "Expected '{'")) return last;
    while (p->tok != TK_RB && p->tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
        j9_eval_stmt(vm, p, &last);
    }
    if (vm->flow != J9_FLOW_NONE && !p->skip) {
        j9_skip_balanced(p, TK_LB, TK_RB);
    }
    j9_expect(vm, p, TK_RB, "Expected '}'");
    vm->cur_scope = saved_scope;
    if (last_out) *last_out = last;
    return last;
}

static void j9_eval_var_decl(J9_VM J9_FAR *vm, J9_P *p, unsigned char flags)
{
    while (p->tok == TK_ID) {
        unsigned int n_off = p->tok_start;
        unsigned int n_len = p->tok_len;
        J9_VAL init = j9_undef();
        j9_next(p);
        if (p->tok == TK_EQ) {
            j9_next(p);
            init = j9_eval_expr(vm, p, 2, (J9_LVAL *)0);
        }
        if (!p->skip) {
            j9_def_bind(vm, vm->cur_scope, p->src + n_off, n_len, init, flags);
            if (vm->cur_scope == 0 && vm->global_obj >= 0) {
                j9_obj_set_raw(vm, vm->global_obj, p->src + n_off, n_len, init);
            }
        }
        if (p->tok == TK_COMMA) j9_next(p);
        else break;
    }
}

/* Pre-scan direct 'function name(...){...}' declarations in [start, end) */
static void j9_hoist_fns(J9_VM J9_FAR *vm, J9_P *p, unsigned int start, unsigned int end)
{
    J9_P sp;
    int brace_depth = 0;
    sp.src = p->src;
    sp.pos = start;
    sp.end = end;
    sp.skip = 0;
    j9_next(&sp);
    while (sp.tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
        if (sp.tok == TK_LB) {
            brace_depth++;
            j9_next(&sp);
            continue;
        }
        if (sp.tok == TK_RB) {
            if (brace_depth > 0) brace_depth--;
            j9_next(&sp);
            continue;
        }
        if (brace_depth == 0 && j9_kw(&sp, "function")) {
            J9_P fp = sp;
            unsigned int noff = 0, nlen = 0;
            J9_VAL fv;
            j9_next(&fp);
            if (fp.tok == TK_ID) {
                fv = j9_parse_fn_tail(vm, &fp, (J9_VAL *)0, &noff, &nlen);
                if (nlen > 0 && fv.type == J9_FN) {
                    j9_def_bind(vm, vm->cur_scope, sp.src + noff, nlen, fv, 0);
                    if (vm->cur_scope == 0 && vm->global_obj >= 0) {
                        j9_obj_set_raw(vm, vm->global_obj, sp.src + noff, nlen, fv);
                    }
                }
                sp = fp;
                continue;
            }
        }
        if (sp.tok == TK_TPL) {
            int tdepth = 0;
            while (sp.pos < sp.end) {
                int ch = (unsigned char)sp.src[sp.pos++];
                if (ch == '\\' && sp.pos < sp.end) { sp.pos++; continue; }
                if (ch == '$' && sp.pos < sp.end && sp.src[sp.pos] == '{') { sp.pos++; tdepth++; continue; }
                if (ch == '}' && tdepth > 0) { tdepth--; continue; }
                if (ch == '`' && tdepth == 0) break;
            }
        }
        j9_next(&sp);
    }
}

static int j9_eval_for(J9_VM J9_FAR *vm, J9_P *p)
{
    J9_P save;
    int is_decl = 0;
    unsigned char dflags = 0;
    unsigned int k_off = 0, k_len = 0;

    j9_expect(vm, p, TK_LP, "Expected '(' after for");

    /* Detect for (var/let/const x in/of expr) OR for (x in/of expr) */
    save = *p;
    if (j9_kw(p, "var") || j9_kw(p, "let") || j9_kw(p, "const")) {
        is_decl = 1;
        dflags = j9_kw(p, "const") ? J9_PF_CONST : 0;
        j9_next(p);
    }
    if (p->tok == TK_ID) {
        J9_P after = *p;
        k_off = p->tok_start;
        k_len = p->tok_len;
        j9_next(&after);
        if (j9_kw(&after, "in") || j9_kw(&after, "of")) {
            int is_of = j9_kw(&after, "of");
            J9_VAL iterable;
            J9_P body_p, end_p;
            j9_next(&after);
            *p = after;
            iterable = j9_eval_expr(vm, p, 1, (J9_LVAL *)0);
            j9_expect(vm, p, TK_RP, "Expected ')' after for header");
            body_p = *p;
            end_p = *p;
            j9_skip_stmt(vm, &end_p);

            if (!p->skip && vm->flow == J9_FLOW_NONE) {
                int count = 0;
                int i;
                unsigned int bi = J9_NONE;
                if (is_of) {
                    if (iterable.type == J9_ARR) count = j9_arr_len(vm, (int)iterable.i);
                    else if (iterable.type == J9_STR) count = (int)iterable.len;
                } else {
                    if (iterable.type == J9_ARR) count = j9_arr_len(vm, (int)iterable.i);
                    else if (iterable.type == J9_OBJ) {
                        /* Snapshot keys via temp array to survive mutation */
                        unsigned int pi = OBJS(vm)[(int)iterable.i].head_prop;
                        while (pi != J9_NONE) { count++; pi = PROPS(vm)[pi].next; }
                    }
                }
                if (is_decl) {
                    bi = j9_def_bind(vm, vm->cur_scope, p->src + k_off, k_len, j9_undef(), dflags);
                } else {
                    bi = j9_find_bind(vm, vm->cur_scope, p->src + k_off, k_len);
                    if (bi == J9_NONE) {
                        bi = j9_def_bind(vm, 0, p->src + k_off, k_len, j9_undef(), 0);
                    }
                }
                for (i = 0; i < count && vm->flow == J9_FLOW_NONE; i++) {
                    J9_VAL elem = j9_undef();
                    J9_P bp;
                    if (!j9_tick_gas(vm)) break;
                    if (is_of) {
                        if (iterable.type == J9_ARR) elem = j9_arr_get(vm, (int)iterable.i, i);
                        else if (iterable.type == J9_STR) elem = j9_strn(vm, j9_str_ptr(vm, iterable) + i, 1);
                    } else {
                        if (iterable.type == J9_ARR) {
                            char nb[16];
                            unsigned int nl = j9_ltoa((long)i, nb, 16);
                            elem = j9_strn(vm, nb, nl);
                        } else if (iterable.type == J9_OBJ) {
                            unsigned int pi = OBJS(vm)[(int)iterable.i].head_prop;
                            int idx = 0;
                            while (pi != J9_NONE && idx < i) {
                                pi = PROPS(vm)[pi].next;
                                idx++;
                            }
                            if (pi != J9_NONE) {
                                elem = j9_strn(vm, vm->str_pool + PROPS(vm)[pi].key_off, PROPS(vm)[pi].key_len);
                            }
                        }
                    }
                    if (bi != J9_NONE) BINDS(vm)[bi].val = elem;
                    bp = body_p;
                    j9_eval_stmt(vm, &bp, (J9_VAL *)0);
                    if (vm->flow == J9_FLOW_BREAK) { vm->flow = J9_FLOW_NONE; break; }
                    if (vm->flow == J9_FLOW_CONTINUE) { vm->flow = J9_FLOW_NONE; continue; }
                }
            }
            *p = end_p;
            return 0;
        }
    }

    /* Classic C-style for (init; cond; step) body */
    *p = save;
    if (p->tok != TK_SEMI) {
        if (j9_kw(p, "var") || j9_kw(p, "let") || j9_kw(p, "const")) {
            unsigned char cf = j9_kw(p, "const") ? J9_PF_CONST : 0;
            j9_next(p);
            j9_eval_var_decl(vm, p, cf);
        } else {
            j9_eval_expr(vm, p, 1, (J9_LVAL *)0);
        }
    }
    j9_expect(vm, p, TK_SEMI, "Expected ';' in for header");
    {
        J9_P cond_p = *p;
        int has_cond = (p->tok != TK_SEMI);
        J9_P step_p, body_p, end_p;
        int has_step;
        if (has_cond) {
            J9_P sp = *p; sp.skip = 1;
            j9_eval_expr(vm, &sp, 1, (J9_LVAL *)0);
            *p = sp; p->skip = save.skip;
        }
        j9_expect(vm, p, TK_SEMI, "Expected ';' after for condition");
        step_p = *p;
        has_step = (p->tok != TK_RP);
        if (has_step) {
            J9_P sp = *p; sp.skip = 1;
            j9_eval_expr(vm, &sp, 1, (J9_LVAL *)0);
            *p = sp; p->skip = save.skip;
        }
        j9_expect(vm, p, TK_RP, "Expected ')' after for header");
        body_p = *p;
        end_p = *p;
        j9_skip_stmt(vm, &end_p);

        while (!save.skip && vm->flow == J9_FLOW_NONE) {
            J9_P cp, bp, stp;
            if (!j9_tick_gas(vm)) break;
            if (has_cond) {
                J9_VAL cv;
                cp = cond_p;
                cp.skip = 0;
                cv = j9_eval_expr(vm, &cp, 1, (J9_LVAL *)0);
                if (vm->flow != J9_FLOW_NONE || !j9_to_bool(vm, cv)) break;
            }
            bp = body_p;
            bp.skip = 0;
            j9_eval_stmt(vm, &bp, (J9_VAL *)0);
            if (vm->flow == J9_FLOW_BREAK) { vm->flow = J9_FLOW_NONE; break; }
            if (vm->flow == J9_FLOW_CONTINUE) vm->flow = J9_FLOW_NONE;
            if (vm->flow != J9_FLOW_NONE) break;
            if (has_step) {
                stp = step_p;
                stp.skip = 0;
                j9_eval_expr(vm, &stp, 1, (J9_LVAL *)0);
            }
        }
        *p = end_p;
    }
    return 0;
}

static int j9_eval_switch(J9_VM J9_FAR *vm, J9_P *p)
{
    J9_VAL disc;
    J9_P match_p, default_p, end_p, scan;
    int found_match = 0, found_default = 0;

    j9_expect(vm, p, TK_LP, "Expected '(' after switch");
    disc = j9_eval_expr(vm, p, 1, (J9_LVAL *)0);
    j9_expect(vm, p, TK_RP, "Expected ')' after switch");
    j9_expect(vm, p, TK_LB, "Expected '{' in switch");

    scan = *p;
    match_p = *p;
    default_p = *p;
    while (scan.tok != TK_RB && scan.tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
        if (j9_kw(&scan, "case")) {
            J9_VAL cv;
            j9_next(&scan);
            scan.skip = p->skip || found_match;
            cv = j9_eval_expr(vm, &scan, 1, (J9_LVAL *)0);
            scan.skip = p->skip;
            j9_expect(vm, &scan, TK_COLON, "Expected ':' after case");
            if (!p->skip && !found_match && j9_strict_eq(vm, disc, cv)) {
                found_match = 1;
                match_p = scan;
            }
        } else if (j9_kw(&scan, "default")) {
            j9_next(&scan);
            j9_expect(vm, &scan, TK_COLON, "Expected ':' after default");
            if (!found_default) {
                found_default = 1;
                default_p = scan;
            }
        } else {
            j9_skip_stmt(vm, &scan);
        }
    }
    end_p = scan;
    j9_expect(vm, &end_p, TK_RB, "Expected '}' after switch");

    if (!p->skip && vm->flow == J9_FLOW_NONE && (found_match || found_default)) {
        J9_P run = found_match ? match_p : default_p;
        run.skip = 0;
        while (run.tok != TK_RB && run.tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
            if (j9_kw(&run, "case")) {
                j9_next(&run);
                run.skip = 1;
                j9_eval_expr(vm, &run, 1, (J9_LVAL *)0);
                run.skip = 0;
                j9_expect(vm, &run, TK_COLON, "Expected ':'");
            } else if (j9_kw(&run, "default")) {
                j9_next(&run);
                j9_expect(vm, &run, TK_COLON, "Expected ':'");
            } else {
                j9_eval_stmt(vm, &run, (J9_VAL *)0);
            }
        }
        if (vm->flow == J9_FLOW_BREAK) vm->flow = J9_FLOW_NONE;
    }
    *p = end_p;
    return 0;
}

static int j9_eval_stmt(J9_VM J9_FAR *vm, J9_P *p, J9_VAL *out)
{
    J9_VAL v = j9_undef();
    if (!j9_tick_gas(vm)) return -2;

    if (p->tok == TK_SEMI) {
        j9_next(p);
        return 0;
    }
    if (p->tok == TK_LB) {
        j9_eval_block(vm, p, 0, &v);
        if (out) *out = v;
        return 0;
    }
    if (j9_kw(p, "var") || j9_kw(p, "let") || j9_kw(p, "const")) {
        unsigned char flags = j9_kw(p, "const") ? J9_PF_CONST : 0;
        j9_next(p);
        j9_eval_var_decl(vm, p, flags);
        if (p->tok == TK_SEMI) j9_next(p);
        return 0;
    }
    if (j9_kw(p, "function")) {
        unsigned int noff = 0, nlen = 0;
        J9_VAL fv;
        j9_next(p);
        fv = j9_parse_fn_tail(vm, p, (J9_VAL *)0, &noff, &nlen);
        if (!p->skip && nlen > 0 && fv.type == J9_FN) {
            j9_def_bind(vm, vm->cur_scope, p->src + noff, nlen, fv, 0);
            if (vm->cur_scope == 0 && vm->global_obj >= 0) {
                j9_obj_set_raw(vm, vm->global_obj, p->src + noff, nlen, fv);
            }
        }
        return 0;
    }
    if (j9_kw(p, "return")) {
        j9_next(p);
        if (p->tok != TK_SEMI && p->tok != TK_RB && p->tok != TK_EOF) {
            v = j9_eval_expr(vm, p, 1, (J9_LVAL *)0);
        }
        if (p->tok == TK_SEMI) j9_next(p);
        if (!p->skip && vm->flow == J9_FLOW_NONE) {
            vm->flow = J9_FLOW_RETURN;
            vm->flow_val = v;
        }
        return 0;
    }
    if (j9_kw(p, "break")) {
        j9_next(p);
        if (p->tok == TK_SEMI) j9_next(p);
        if (!p->skip && vm->flow == J9_FLOW_NONE) vm->flow = J9_FLOW_BREAK;
        return 0;
    }
    if (j9_kw(p, "continue")) {
        j9_next(p);
        if (p->tok == TK_SEMI) j9_next(p);
        if (!p->skip && vm->flow == J9_FLOW_NONE) vm->flow = J9_FLOW_CONTINUE;
        return 0;
    }
    if (j9_kw(p, "throw")) {
        j9_next(p);
        v = j9_eval_expr(vm, p, 1, (J9_LVAL *)0);
        if (p->tok == TK_SEMI) j9_next(p);
        if (!p->skip && vm->flow == J9_FLOW_NONE) {
            vm->flow = J9_FLOW_THROW;
            vm->flow_val = v;
        }
        return 0;
    }
    if (j9_kw(p, "if")) {
        int cond;
        int saved_skip = p->skip;
        j9_next(p);
        j9_expect(vm, p, TK_LP, "Expected '(' after if");
        v = j9_eval_expr(vm, p, 1, (J9_LVAL *)0);
        j9_expect(vm, p, TK_RP, "Expected ')' after if");
        cond = saved_skip ? 0 : j9_to_bool(vm, v);
        p->skip = saved_skip || !cond;
        j9_eval_stmt(vm, p, out);
        p->skip = saved_skip;
        if (j9_kw(p, "else")) {
            j9_next(p);
            p->skip = saved_skip || cond;
            j9_eval_stmt(vm, p, out);
            p->skip = saved_skip;
        }
        return 0;
    }
    if (j9_kw(p, "while")) {
        J9_P cond_p, body_p, end_p;
        int saved_skip = p->skip;
        j9_next(p);
        j9_expect(vm, p, TK_LP, "Expected '(' after while");
        cond_p = *p;
        {
            J9_P sp = *p; sp.skip = 1;
            j9_eval_expr(vm, &sp, 1, (J9_LVAL *)0);
            *p = sp; p->skip = saved_skip;
        }
        j9_expect(vm, p, TK_RP, "Expected ')' after while");
        body_p = *p;
        end_p = *p;
        j9_skip_stmt(vm, &end_p);

        while (!saved_skip && vm->flow == J9_FLOW_NONE) {
            J9_P cp = cond_p, bp;
            J9_VAL cv;
            if (!j9_tick_gas(vm)) break;
            cp.skip = 0;
            cv = j9_eval_expr(vm, &cp, 1, (J9_LVAL *)0);
            if (vm->flow != J9_FLOW_NONE || !j9_to_bool(vm, cv)) break;
            bp = body_p;
            bp.skip = 0;
            j9_eval_stmt(vm, &bp, out);
            if (vm->flow == J9_FLOW_BREAK) { vm->flow = J9_FLOW_NONE; break; }
            if (vm->flow == J9_FLOW_CONTINUE) { vm->flow = J9_FLOW_NONE; continue; }
        }
        *p = end_p;
        return 0;
    }
    if (j9_kw(p, "do")) {
        J9_P body_p, cond_p, end_p;
        int saved_skip = p->skip;
        j9_next(p);
        body_p = *p;
        j9_skip_stmt(vm, p);
        j9_expect(vm, p, TK_ID, "Expected 'while' after do");
        j9_expect(vm, p, TK_LP, "Expected '(' after while");
        cond_p = *p;
        {
            J9_P sp = *p; sp.skip = 1;
            j9_eval_expr(vm, &sp, 1, (J9_LVAL *)0);
            *p = sp; p->skip = saved_skip;
        }
        j9_expect(vm, p, TK_RP, "Expected ')' after while");
        if (p->tok == TK_SEMI) j9_next(p);
        end_p = *p;

        while (!saved_skip && vm->flow == J9_FLOW_NONE) {
            J9_P bp = body_p, cp;
            J9_VAL cv;
            if (!j9_tick_gas(vm)) break;
            bp.skip = 0;
            j9_eval_stmt(vm, &bp, out);
            if (vm->flow == J9_FLOW_BREAK) { vm->flow = J9_FLOW_NONE; break; }
            if (vm->flow == J9_FLOW_CONTINUE) vm->flow = J9_FLOW_NONE;
            if (vm->flow != J9_FLOW_NONE) break;
            cp = cond_p;
            cp.skip = 0;
            cv = j9_eval_expr(vm, &cp, 1, (J9_LVAL *)0);
            if (vm->flow != J9_FLOW_NONE || !j9_to_bool(vm, cv)) break;
        }
        *p = end_p;
        return 0;
    }
    if (j9_kw(p, "for")) {
        j9_next(p);
        return j9_eval_for(vm, p);
    }
    if (j9_kw(p, "switch")) {
        j9_next(p);
        return j9_eval_switch(vm, p);
    }
    if (j9_kw(p, "try")) {
        int saved_skip = p->skip;
        unsigned char pending_flow = J9_FLOW_NONE;
        J9_VAL pending_val = j9_undef();
        int caught = 0;
        j9_next(p);
        j9_eval_block(vm, p, 0, out);
        if (!saved_skip && vm->flow == J9_FLOW_THROW) {
            caught = 1;
            pending_val = vm->flow_val;
            vm->flow = J9_FLOW_NONE;
        } else if (!saved_skip && vm->flow != J9_FLOW_NONE) {
            pending_flow = vm->flow;
            pending_val = vm->flow_val;
        }
        if (j9_kw(p, "catch")) {
            unsigned int e_off = 0, e_len = 0;
            j9_next(p);
            if (p->tok == TK_LP) {
                j9_next(p);
                if (p->tok == TK_ID) {
                    e_off = p->tok_start;
                    e_len = p->tok_len;
                    j9_next(p);
                }
                j9_expect(vm, p, TK_RP, "Expected ')' after catch");
            }
            if (caught && pending_flow == J9_FLOW_NONE) {
                unsigned int saved_scope = vm->cur_scope;
                unsigned int cscope = j9_push_scope(vm, saved_scope);
                vm->cur_scope = cscope;
                if (e_len > 0) j9_def_bind(vm, cscope, p->src + e_off, e_len, pending_val, 0);
                p->skip = 0;
                j9_eval_block(vm, p, 0, out);
                vm->cur_scope = saved_scope;
                if (vm->flow != J9_FLOW_NONE) {
                    pending_flow = vm->flow;
                    pending_val = vm->flow_val;
                }
            } else {
                p->skip = 1;
                j9_eval_block(vm, p, 0, (J9_VAL *)0);
                p->skip = saved_skip;
            }
        }
        if (j9_kw(p, "finally")) {
            unsigned char sv_f = vm->flow;
            J9_VAL sv_v = vm->flow_val;
            j9_next(p);
            if (!saved_skip && sv_f != J9_FLOW_ERR && sv_f != J9_FLOW_GAS) {
                vm->flow = J9_FLOW_NONE;
                p->skip = 0;
                j9_eval_block(vm, p, 0, (J9_VAL *)0);
                if (vm->flow == J9_FLOW_NONE && pending_flow != J9_FLOW_NONE) {
                    vm->flow = pending_flow;
                    vm->flow_val = pending_val;
                }
            } else {
                p->skip = 1;
                j9_eval_block(vm, p, 0, (J9_VAL *)0);
                p->skip = saved_skip;
                vm->flow = sv_f;
                vm->flow_val = sv_v;
            }
        } else if (!saved_skip && pending_flow != J9_FLOW_NONE) {
            vm->flow = pending_flow;
            vm->flow_val = pending_val;
        }
        return 0;
    }

    /* Expression statement */
    v = j9_eval_expr(vm, p, 1, (J9_LVAL *)0);
    if (p->tok == TK_SEMI) j9_next(p);
    if (out && !p->skip) *out = v;
    return 0;
}

/* ---- Built-in native functions ---- */

static J9_VAL J9_CALL j9_bi_log(J9_VM J9_FAR *vm, void J9_FAR *user,
                                J9_VAL J9_FAR *this_v, int argc, J9_VAL J9_FAR *argv)
{
    int i;
    unsigned int pos = 0;
    unsigned int cap = J9_SCRATCH_CAP - 1U;
    (void)user;
    (void)this_v;
    for (i = 0; i < argc && pos < cap; i++) {
        int w;
        if (i > 0 && pos < cap) vm->scratch[pos++] = ' ';
        w = j9_to_str(vm, argv[i], vm->scratch + pos, (int)(cap - pos + 1U));
        pos += (unsigned int)w;
    }
    vm->scratch[pos] = '\0';
    if (vm->log_fn) vm->log_fn(vm->io_user, vm->scratch);
    return j9_undef();
}

static J9_VAL J9_CALL j9_bi_alert(J9_VM J9_FAR *vm, void J9_FAR *user,
                                  J9_VAL J9_FAR *this_v, int argc, J9_VAL J9_FAR *argv)
{
    (void)user;
    (void)this_v;
    if (argc > 0) j9_to_str(vm, argv[0], vm->scratch, J9_SCRATCH_CAP);
    else vm->scratch[0] = '\0';
    if (vm->alert_fn) vm->alert_fn(vm->io_user, vm->scratch);
    else if (vm->log_fn) vm->log_fn(vm->io_user, vm->scratch);
    return j9_undef();
}

static J9_VAL J9_CALL j9_bi_parseInt(J9_VM J9_FAR *vm, void J9_FAR *user,
                                     J9_VAL J9_FAR *this_v, int argc, J9_VAL J9_FAR *argv)
{
    int radix = 0;
    int len;
    (void)user; (void)this_v;
    if (argc < 1) return j9_num(0L);
    if (argc >= 2 && argv[1].type != J9_UNDEF) radix = (int)j9_to_num(vm, argv[1]);
    len = j9_to_str(vm, argv[0], vm->scratch, 128);
    return j9_num(j9_parse_long(vm->scratch, (unsigned int)len, radix));
}

static J9_VAL J9_CALL j9_bi_isNaN(J9_VM J9_FAR *vm, void J9_FAR *user,
                                  J9_VAL J9_FAR *this_v, int argc, J9_VAL J9_FAR *argv)
{
    long dummy;
    (void)user; (void)this_v;
    if (argc < 1) return j9_bool(1);
    if (argv[0].type == J9_NUM || argv[0].type == J9_BOOL || argv[0].type == J9_NULL) return j9_bool(0);
    if (argv[0].type == J9_STR) return j9_bool(!j9_str_is_num(j9_str_ptr(vm, argv[0]), argv[0].len, &dummy));
    return j9_bool(1);
}

static J9_VAL J9_CALL j9_bi_Number(J9_VM J9_FAR *vm, void J9_FAR *user,
                                   J9_VAL J9_FAR *this_v, int argc, J9_VAL J9_FAR *argv)
{
    (void)user; (void)this_v;
    return (argc > 0) ? j9_num(j9_to_num(vm, argv[0])) : j9_num(0L);
}

static J9_VAL J9_CALL j9_bi_String(J9_VM J9_FAR *vm, void J9_FAR *user,
                                   J9_VAL J9_FAR *this_v, int argc, J9_VAL J9_FAR *argv)
{
    (void)user; (void)this_v;
    return (argc > 0) ? j9_val_to_str_val(vm, argv[0]) : j9_strn(vm, "", 0);
}

static J9_VAL J9_CALL j9_bi_Boolean(J9_VM J9_FAR *vm, void J9_FAR *user,
                                    J9_VAL J9_FAR *this_v, int argc, J9_VAL J9_FAR *argv)
{
    (void)user; (void)this_v;
    return j9_bool((argc > 0) ? j9_to_bool(vm, argv[0]) : 0);
}

static J9_VAL J9_CALL j9_bi_math_abs(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    long n = (argc > 0) ? j9_to_num(vm, argv[0]) : 0L;
    (void)user; (void)tv;
    return j9_num(n < 0L ? -n : n);
}

static J9_VAL J9_CALL j9_bi_math_min(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    long m; int i;
    (void)user; (void)tv;
    if (argc < 1) return j9_num(0L);
    m = j9_to_num(vm, argv[0]);
    for (i = 1; i < argc; i++) {
        long v = j9_to_num(vm, argv[i]);
        if (v < m) m = v;
    }
    return j9_num(m);
}

static J9_VAL J9_CALL j9_bi_math_max(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    long m; int i;
    (void)user; (void)tv;
    if (argc < 1) return j9_num(0L);
    m = j9_to_num(vm, argv[0]);
    for (i = 1; i < argc; i++) {
        long v = j9_to_num(vm, argv[i]);
        if (v > m) m = v;
    }
    return j9_num(m);
}

static J9_VAL J9_CALL j9_bi_math_id(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    (void)user; (void)tv;
    return j9_num((argc > 0) ? j9_to_num(vm, argv[0]) : 0L);
}

static J9_VAL J9_CALL j9_bi_math_sqrt(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    unsigned long n, r = 0UL, bit = 1UL << 30;
    long x = (argc > 0) ? j9_to_num(vm, argv[0]) : 0L;
    (void)user; (void)tv;
    if (x <= 0L) return j9_num(0L);
    n = (unsigned long)x;
    while (bit > n) bit >>= 2;
    while (bit != 0UL) {
        if (n >= r + bit) {
            n -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return j9_num((long)r);
}

static J9_VAL J9_CALL j9_bi_math_pow(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    long b = (argc > 0) ? j9_to_num(vm, argv[0]) : 0L;
    long e = (argc > 1) ? j9_to_num(vm, argv[1]) : 0L;
    long res = 1L;
    (void)user; (void)tv;
    if (e < 0L) return j9_num(0L);
    while (e > 0L) {
        if (e & 1L) res *= b;
        b *= b;
        e >>= 1;
    }
    return j9_num(res);
}

static J9_VAL J9_CALL j9_bi_math_random(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    (void)user; (void)tv; (void)argc; (void)argv;
    /* Integer LCG (0..32767) since JS92 has zero FPU */
    vm->rng_state = vm->rng_state * 1103515245UL + 12345UL;
    return j9_num((long)((vm->rng_state >> 16) & 0x7FFFUL));
}

static J9_VAL J9_CALL j9_bi_obj_keys(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    int arr = j9_new_arr(vm);
    (void)user; (void)tv;
    if (arr < 0 || argc < 1) return j9_make_arr_val(arr < 0 ? 0 : arr);
    if (argv[0].type == J9_OBJ) {
        unsigned int pi = OBJS(vm)[(int)argv[0].i].head_prop;
        while (pi != J9_NONE) {
            j9_arr_push(vm, arr, j9_strn(vm, vm->str_pool + PROPS(vm)[pi].key_off, PROPS(vm)[pi].key_len));
            pi = PROPS(vm)[pi].next;
        }
    } else if (argv[0].type == J9_ARR) {
        int i, l = j9_arr_len(vm, (int)argv[0].i);
        for (i = 0; i < l; i++) {
            char nb[16];
            j9_arr_push(vm, arr, j9_strn(vm, nb, j9_ltoa((long)i, nb, 16)));
        }
    }
    return j9_make_arr_val(arr);
}

static J9_VAL J9_CALL j9_bi_arr_isArray(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    (void)vm; (void)user; (void)tv;
    return j9_bool(argc > 0 && argv[0].type == J9_ARR);
}

static J9_VAL J9_CALL j9_bi_date_now(J9_VM J9_FAR *vm, void J9_FAR *user, J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    (void)vm; (void)user; (void)tv; (void)argc; (void)argv;
    return j9_num((long)j9_now_ms());
}

/* ---- JSON.stringify / JSON.parse ---- */

static void j9_json_append(J9_VM J9_FAR *vm, unsigned int *pos, const char J9_FAR *s, unsigned int len)
{
    unsigned int cap = J9_SCRATCH_CAP - 1U;
    unsigned int c = (len < cap - *pos) ? len : (cap - *pos);
    if (c > 0) j9_fmemcpy(vm->scratch + *pos, s, c);
    *pos += c;
    vm->scratch[*pos] = '\0';
}

static void j9_json_str(J9_VM J9_FAR *vm, unsigned int *pos, const char J9_FAR *s, unsigned int len)
{
    unsigned int i;
    j9_json_append(vm, pos, "\"", 1);
    for (i = 0; i < len && *pos < J9_SCRATCH_CAP - 4U; i++) {
        char c = s[i];
        if (c == '"' || c == '\\') {
            j9_json_append(vm, pos, "\\", 1);
            j9_json_append(vm, pos, &c, 1);
        } else if (c == '\n') j9_json_append(vm, pos, "\\n", 2);
        else if (c == '\r') j9_json_append(vm, pos, "\\r", 2);
        else if (c == '\t') j9_json_append(vm, pos, "\\t", 2);
        else j9_json_append(vm, pos, &c, 1);
    }
    j9_json_append(vm, pos, "\"", 1);
}

static void j9_json_val(J9_VM J9_FAR *vm, unsigned int *pos, J9_VAL v, int depth)
{
    char nb[16];
    if (depth > 12 || *pos >= J9_SCRATCH_CAP - 8U) {
        j9_json_append(vm, pos, "null", 4);
        return;
    }
    switch (v.type) {
    case J9_UNDEF:
    case J9_NULL:
        j9_json_append(vm, pos, "null", 4);
        break;
    case J9_BOOL:
        if (v.i) j9_json_append(vm, pos, "true", 4);
        else j9_json_append(vm, pos, "false", 5);
        break;
    case J9_NUM:
        j9_json_append(vm, pos, nb, j9_ltoa(v.i, nb, 16));
        break;
    case J9_STR:
        j9_json_str(vm, pos, j9_str_ptr(vm, v), v.len);
        break;
    case J9_ARR: {
        int i, l = j9_arr_len(vm, (int)v.i);
        j9_json_append(vm, pos, "[", 1);
        for (i = 0; i < l; i++) {
            if (i > 0) j9_json_append(vm, pos, ",", 1);
            j9_json_val(vm, pos, j9_arr_get(vm, (int)v.i, i), depth + 1);
        }
        j9_json_append(vm, pos, "]", 1);
        break;
    }
    case J9_OBJ: {
        unsigned int pi = OBJS(vm)[(int)v.i].head_prop;
        int first = 1;
        j9_json_append(vm, pos, "{", 1);
        while (pi != J9_NONE) {
            J9_PROP J9_FAR *pr = &PROPS(vm)[pi];
            J9_VAL pv = pr->val;
            if (pr->flags & J9_PF_ACC) {
                J9_ACC J9_FAR *acc = &ACCS(vm)[pr->acc_idx];
                if (acc->getter) {
                    J9_VAL tv = v;
                    pv = acc->getter(vm, acc->user, &tv, 0, (J9_VAL J9_FAR *)0);
                } else pv = j9_undef();
            }
            if (pv.type != J9_UNDEF && pv.type != J9_FN && pv.type != J9_NFN) {
                if (!first) j9_json_append(vm, pos, ",", 1);
                first = 0;
                j9_json_str(vm, pos, vm->str_pool + pr->key_off, pr->key_len);
                j9_json_append(vm, pos, ":", 1);
                j9_json_val(vm, pos, pv, depth + 1);
            }
            pi = pr->next;
        }
        j9_json_append(vm, pos, "}", 1);
        break;
    }
    default:
        j9_json_append(vm, pos, "null", 4);
        break;
    }
}

static J9_VAL J9_CALL j9_bi_json_stringify(J9_VM J9_FAR *vm, void J9_FAR *user,
                                           J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    unsigned int pos = 0;
    (void)user; (void)tv;
    if (argc < 1) return j9_undef();
    vm->scratch[0] = '\0';
    j9_json_val(vm, &pos, argv[0], 0);
    return j9_strn(vm, vm->scratch, pos);
}

static J9_VAL j9_jp_val(J9_VM J9_FAR *vm, const char J9_FAR *s, unsigned int *pos, unsigned int len, int depth)
{
    while (*pos < len && j9_is_space((unsigned char)s[*pos])) (*pos)++;
    if (*pos >= len || depth > 16) return j9_undef();

    if (s[*pos] == '"') {
        unsigned int start = ++(*pos);
        while (*pos < len) {
            char c = s[(*pos)++];
            if (c == '\\' && *pos < len) { (*pos)++; continue; }
            if (c == '"') return j9_decode_str(vm, s + start, (*pos) - start - 1U);
        }
        return j9_undef();
    }
    if (s[*pos] == '{') {
        int obj = j9_new_obj(vm);
        (*pos)++;
        while (*pos < len) {
            J9_VAL k, val;
            char kb[64];
            unsigned int kl;
            while (*pos < len && j9_is_space((unsigned char)s[*pos])) (*pos)++;
            if (*pos < len && s[*pos] == '}') { (*pos)++; return j9_make_obj_val(obj); }
            k = j9_jp_val(vm, s, pos, len, depth + 1);
            if (k.type != J9_STR) break;
            kl = (unsigned int)j9_to_str(vm, k, kb, 64);
            while (*pos < len && j9_is_space((unsigned char)s[*pos])) (*pos)++;
            if (*pos < len && s[*pos] == ':') (*pos)++;
            val = j9_jp_val(vm, s, pos, len, depth + 1);
            if (obj >= 0) j9_obj_set_raw(vm, obj, kb, kl, val);
            while (*pos < len && j9_is_space((unsigned char)s[*pos])) (*pos)++;
            if (*pos < len && s[*pos] == ',') { (*pos)++; continue; }
            if (*pos < len && s[*pos] == '}') { (*pos)++; return j9_make_obj_val(obj); }
            break;
        }
        return j9_make_obj_val(obj);
    }
    if (s[*pos] == '[') {
        int arr = j9_new_arr(vm);
        (*pos)++;
        while (*pos < len) {
            J9_VAL el;
            while (*pos < len && j9_is_space((unsigned char)s[*pos])) (*pos)++;
            if (*pos < len && s[*pos] == ']') { (*pos)++; return j9_make_arr_val(arr); }
            el = j9_jp_val(vm, s, pos, len, depth + 1);
            if (arr >= 0) j9_arr_push(vm, arr, el);
            while (*pos < len && j9_is_space((unsigned char)s[*pos])) (*pos)++;
            if (*pos < len && s[*pos] == ',') { (*pos)++; continue; }
            if (*pos < len && s[*pos] == ']') { (*pos)++; return j9_make_arr_val(arr); }
            break;
        }
        return j9_make_arr_val(arr);
    }
    if (*pos + 4 <= len && j9_fmemeq(s + *pos, "true", 4)) { *pos += 4; return j9_bool(1); }
    if (*pos + 5 <= len && j9_fmemeq(s + *pos, "false", 5)) { *pos += 5; return j9_bool(0); }
    if (*pos + 4 <= len && j9_fmemeq(s + *pos, "null", 4)) { *pos += 4; return j9_null(); }
    if (s[*pos] == '-' || j9_is_digit((unsigned char)s[*pos])) {
        unsigned int start = *pos;
        if (s[*pos] == '-') (*pos)++;
        while (*pos < len && j9_is_digit((unsigned char)s[*pos])) (*pos)++;
        if (*pos < len && s[*pos] == '.') {
            (*pos)++;
            while (*pos < len && j9_is_digit((unsigned char)s[*pos])) (*pos)++;
        }
        return j9_num(j9_parse_long(s + start, *pos - start, 10));
    }
    return j9_undef();
}

static J9_VAL J9_CALL j9_bi_json_parse(J9_VM J9_FAR *vm, void J9_FAR *user,
                                       J9_VAL J9_FAR *tv, int argc, J9_VAL J9_FAR *argv)
{
    J9_VAL sv;
    unsigned int pos = 0;
    (void)user; (void)tv;
    if (argc < 1) return j9_undef();
    sv = j9_val_to_str_val(vm, argv[0]);
    return j9_jp_val(vm, j9_str_ptr(vm, sv), &pos, sv.len, 0);
}

static void j9_register_builtins(J9_VM J9_FAR *vm)
{
    int con = j9_new_obj(vm);
    int mth = j9_new_obj(vm);
    int jsn = j9_new_obj(vm);
    int obj = j9_new_obj(vm);
    int arr = j9_new_obj(vm);
    int dat = j9_new_obj(vm);

    j9_def_native(vm, con, "log", j9_bi_log, (void J9_FAR *)0);
    j9_def_native(vm, con, "warn", j9_bi_log, (void J9_FAR *)0);
    j9_def_native(vm, con, "error", j9_bi_log, (void J9_FAR *)0);
    j9_def_native(vm, con, "info", j9_bi_log, (void J9_FAR *)0);
    j9_def_global(vm, "console", j9_make_obj_val(con));

    j9_def_native(vm, -1, "alert", j9_bi_alert, (void J9_FAR *)0);
    j9_def_native(vm, -1, "parseInt", j9_bi_parseInt, (void J9_FAR *)0);
    j9_def_native(vm, -1, "isNaN", j9_bi_isNaN, (void J9_FAR *)0);
    j9_def_native(vm, -1, "Number", j9_bi_Number, (void J9_FAR *)0);
    j9_def_native(vm, -1, "String", j9_bi_String, (void J9_FAR *)0);
    j9_def_native(vm, -1, "Boolean", j9_bi_Boolean, (void J9_FAR *)0);

    j9_def_native(vm, mth, "abs", j9_bi_math_abs, (void J9_FAR *)0);
    j9_def_native(vm, mth, "min", j9_bi_math_min, (void J9_FAR *)0);
    j9_def_native(vm, mth, "max", j9_bi_math_max, (void J9_FAR *)0);
    j9_def_native(vm, mth, "floor", j9_bi_math_id, (void J9_FAR *)0);
    j9_def_native(vm, mth, "ceil", j9_bi_math_id, (void J9_FAR *)0);
    j9_def_native(vm, mth, "round", j9_bi_math_id, (void J9_FAR *)0);
    j9_def_native(vm, mth, "sqrt", j9_bi_math_sqrt, (void J9_FAR *)0);
    j9_def_native(vm, mth, "pow", j9_bi_math_pow, (void J9_FAR *)0);
    j9_def_native(vm, mth, "random", j9_bi_math_random, (void J9_FAR *)0);
    j9_obj_set(vm, mth, "PI", j9_num(3L));
    j9_def_global(vm, "Math", j9_make_obj_val(mth));

    j9_def_native(vm, jsn, "stringify", j9_bi_json_stringify, (void J9_FAR *)0);
    j9_def_native(vm, jsn, "parse", j9_bi_json_parse, (void J9_FAR *)0);
    j9_def_global(vm, "JSON", j9_make_obj_val(jsn));

    j9_def_native(vm, obj, "keys", j9_bi_obj_keys, (void J9_FAR *)0);
    j9_def_global(vm, "Object", j9_make_obj_val(obj));

    j9_def_native(vm, arr, "isArray", j9_bi_arr_isArray, (void J9_FAR *)0);
    j9_def_global(vm, "Array", j9_make_obj_val(arr));

    j9_def_native(vm, dat, "now", j9_bi_date_now, (void J9_FAR *)0);
    j9_def_global(vm, "Date", j9_make_obj_val(dat));
}

/* ---- Top-level evaluation ---- */

int j9_eval(J9_VM J9_FAR *vm, const char J9_FAR *src, unsigned int len, J9_VAL J9_FAR *out_val)
{
    unsigned int base;
    J9_P p;
    J9_VAL last = j9_undef();

    if (!vm || !vm->src_pool) return -1;
    if (out_val) *out_val = last;
    if (!src || len == 0) return 0;

    if (vm->src_len + len + 2U > J9_SRC_CAP) {
        j9_set_err(vm, "Out of source memory", J9_FLOW_ERR);
        return -1;
    }

    vm->flow = J9_FLOW_NONE;
    vm->err[0] = '\0';
    vm->steps = 0UL;

    base = vm->src_len;
    j9_fmemcpy(vm->src_pool + base, src, len);
    vm->src_pool[base + len] = '\0';
    vm->src_len += len + 1U;

    p.src = vm->src_pool;
    p.pos = base;
    p.end = base + len;
    p.skip = 0;

    j9_hoist_fns(vm, &p, base, base + len);
    j9_next(&p);
    while (p.tok != TK_EOF && vm->flow == J9_FLOW_NONE) {
        j9_eval_stmt(vm, &p, &last);
    }

    if (out_val) *out_val = last;

    if (vm->flow == J9_FLOW_GAS) return -2;
    if (vm->flow == J9_FLOW_ERR) return -1;
    if (vm->flow == J9_FLOW_THROW) {
        char tb[96];
        j9_to_str(vm, vm->flow_val, tb, 96);
        j9_fstrncpy(vm->err, "Uncaught: ", sizeof(vm->err));
        {
            unsigned int el = j9_fstrlen(vm->err);
            j9_fstrncpy(vm->err + el, tb, sizeof(vm->err) - el);
        }
        vm->flow = J9_FLOW_NONE;
        return -3;
    }
    return 0;
}
