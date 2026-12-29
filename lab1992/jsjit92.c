/*
 * jsjit92.c - Self-hosted 16-bit x86 JIT compiler & disassembler for JS92.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Emits 100% pure 80286/386-compatible 16-bit machine code (no 386-only
 * prefixes, zero INT 6 risk on 286/386, zero FPU, zero 64-bit ints).
 */

#include "jsjit92.h"

/* ---- Far-safe utility helpers (no near CRT on JJ_FAR pointers) ---- */

static void jj_set_err(JJ_CTX JJ_FAR *ctx, const char *msg)
{
    unsigned int i = 0;
    if (!ctx) return;
    if (!msg) {
        ctx->err[0] = '\0';
        return;
    }
    while (msg[i] != '\0' && i + 1U < sizeof(ctx->err)) {
        ctx->err[i] = msg[i];
        i++;
    }
    ctx->err[i] = '\0';
}

static int jj_name_eq(const char JJ_FAR *a, const char JJ_FAR *b, unsigned int blen)
{
    unsigned int i;
    for (i = 0; i < blen; i++) {
        if (a[i] == '\0' || a[i] != b[i]) return 0;
    }
    return a[blen] == '\0';
}

static void jj_copy_name(char JJ_FAR *dst, const char JJ_FAR *src, unsigned int len)
{
    unsigned int i = 0;
    while (i < len && i + 1U < JJ_NAME_MAX) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int jj_is_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

static int jj_is_alpha(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static int jj_is_digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

static int jj_is_alnum(unsigned char c)
{
    return jj_is_alpha(c) || jj_is_digit(c);
}

static int jj_hex_val(unsigned char c)
{
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a') + 10;
    if (c >= 'A' && c <= 'F') return (int)(c - 'A') + 10;
    return -1;
}

static char jj_hex_ch(unsigned int n)
{
    n &= 0x0FU;
    return (char)((n < 10U) ? ('0' + n) : ('A' + (n - 10U)));
}

static void jj_buf_putc(char JJ_FAR *buf, unsigned int *pos, unsigned int cap, char c)
{
    if (*pos + 1U < cap) {
        buf[*pos] = c;
        (*pos)++;
        buf[*pos] = '\0';
    }
}

static void jj_buf_puts(char JJ_FAR *buf, unsigned int *pos, unsigned int cap, const char *s)
{
    while (*s != '\0') {
        jj_buf_putc(buf, pos, cap, *s++);
    }
}

static void jj_buf_hex8(char JJ_FAR *buf, unsigned int *pos, unsigned int cap, unsigned char v)
{
    jj_buf_putc(buf, pos, cap, jj_hex_ch((unsigned int)(v >> 4)));
    jj_buf_putc(buf, pos, cap, jj_hex_ch((unsigned int)v));
}

static void jj_buf_hex16(char JJ_FAR *buf, unsigned int *pos, unsigned int cap, unsigned int v)
{
    jj_buf_hex8(buf, pos, cap, (unsigned char)((v >> 8) & 0xFFU));
    jj_buf_hex8(buf, pos, cap, (unsigned char)(v & 0xFFU));
}

static void jj_buf_disp8(char JJ_FAR *buf, unsigned int *pos, unsigned int cap, signed char d)
{
    if (d < 0) {
        jj_buf_putc(buf, pos, cap, '-');
        jj_buf_hex8(buf, pos, cap, (unsigned char)(-d));
    } else {
        jj_buf_putc(buf, pos, cap, '+');
        jj_buf_hex8(buf, pos, cap, (unsigned char)d);
    }
    jj_buf_putc(buf, pos, cap, 'h');
}

/* ---- Context lifecycle & executable memory ---- */

void jj_release_code(JJ_CTX JJ_FAR *ctx)
{
    if (!ctx) return;
#if defined(_MSC_VER) && defined(M_I86)
    if (ctx->cs_sel != 0U) {
        FreeSelector((UINT)ctx->cs_sel);
        ctx->cs_sel = 0U;
    }
    if (ctx->code_ptr != (unsigned char JJ_FAR *)0 && ctx->h_code != (HGLOBAL)0) {
        GlobalUnlock(ctx->h_code);
        ctx->code_ptr = (unsigned char JJ_FAR *)0;
    }
    if (ctx->h_code != (HGLOBAL)0) {
        GlobalFree(ctx->h_code);
        ctx->h_code = (HGLOBAL)0;
    }
#else
    if (ctx->code_ptr != (unsigned char JJ_FAR *)0) {
        free(ctx->code_ptr);
        ctx->code_ptr = (unsigned char JJ_FAR *)0;
    }
    ctx->h_code = (HGLOBAL)0;
    ctx->cs_sel = 0U;
#endif
    ctx->ds_sel = 0U;
    ctx->code_cap = 0U;
    ctx->code_len = 0U;
    ctx->is_jit = 0;
}

int jj_init(JJ_CTX JJ_FAR *ctx)
{
    unsigned int i;
    if (!ctx) return 0;
    ctx->h_code = (HGLOBAL)0;
    ctx->code_ptr = (unsigned char JJ_FAR *)0;
    ctx->code_cap = 0U;
    ctx->code_len = 0U;
    ctx->ds_sel = 0U;
    ctx->cs_sel = 0U;
    ctx->is_jit = 0;
    ctx->n_locals = 0;
    for (i = 0; i < JJ_MAX_LOCALS; i++) {
        ctx->local_names[i][0] = '\0';
    }
    ctx->err[0] = '\0';
    return 1;
}

void jj_free(JJ_CTX JJ_FAR *ctx)
{
    if (!ctx) return;
    jj_release_code(ctx);
}

static int jj_alloc_code(JJ_CTX JJ_FAR *ctx, unsigned int cap)
{
    jj_release_code(ctx);
#if defined(_MSC_VER) && defined(M_I86)
    ctx->h_code = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)cap);
    if (!ctx->h_code) {
        jj_set_err(ctx, "GlobalAlloc failed for JIT buffer");
        return 0;
    }
    ctx->code_ptr = (unsigned char JJ_FAR *)GlobalLock(ctx->h_code);
    if (!ctx->code_ptr) {
        GlobalFree(ctx->h_code);
        ctx->h_code = (HGLOBAL)0;
        jj_set_err(ctx, "GlobalLock failed for JIT buffer");
        return 0;
    }
    ctx->ds_sel = (unsigned int)SELECTOROF(ctx->code_ptr);
#else
    ctx->code_ptr = (unsigned char JJ_FAR *)calloc(1, cap);
    if (!ctx->code_ptr) {
        jj_set_err(ctx, "calloc failed for JIT buffer");
        return 0;
    }
    ctx->ds_sel = 0U;
#endif
    ctx->code_cap = cap;
    ctx->code_len = 0U;
    ctx->cs_sel = 0U;
    ctx->is_jit = 0;
    return 1;
}

/* ---- Lexer ---- */

#define JT_EOF       0
#define JT_NUM       1
#define JT_ID        2
#define JT_SEMI      3
#define JT_COMMA     4
#define JT_LP        5
#define JT_RP        6
#define JT_LB        7
#define JT_RB        8
#define JT_EQ        9
#define JT_PLUS      10
#define JT_MINUS     11
#define JT_STAR      12
#define JT_AMP       13
#define JT_PIPE      14
#define JT_CARET     15
#define JT_TILDE     16
#define JT_BANG      17
#define JT_LT        18
#define JT_LE        19
#define JT_GT        20
#define JT_GE        21
#define JT_EQEQ      22
#define JT_NE        23
#define JT_SHL       24
#define JT_SHR       25
#define JT_PLUSEQ    26
#define JT_MINUSEQ   27
#define JT_STAREQ    28
#define JT_AMPEQ     29
#define JT_PIPEEQ    30
#define JT_CARETEQ   31
#define JT_SHLEQ     32
#define JT_SHREQ     33
#define JT_INC       34
#define JT_DEC       35
#define JT_EQEQEQ    36
#define JT_NEE       37

typedef struct {
    JJ_CTX JJ_FAR *ctx;
    const char JJ_FAR *src;
    unsigned int len;
    unsigned int pos;
    int tok;
    unsigned int tok_start;
    unsigned int tok_len;
    long tok_num;
    int failed;
    int last_slot;
    int has_expr_val;
} JJ_P;

static void jp_fail(JJ_P *p, const char *msg)
{
    if (!p->failed) {
        p->failed = 1;
        jj_set_err(p->ctx, msg);
    }
}

static void jp_skip_ws(JJ_P *p)
{
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->src[p->pos];
        if (jj_is_space(c)) {
            p->pos++;
            continue;
        }
        if (c == '/' && p->pos + 1U < p->len && p->src[p->pos + 1U] == '/') {
            p->pos += 2U;
            while (p->pos < p->len && p->src[p->pos] != '\n') p->pos++;
            continue;
        }
        if (c == '/' && p->pos + 1U < p->len && p->src[p->pos + 1U] == '*') {
            p->pos += 2U;
            while (p->pos + 1U < p->len &&
                   !(p->src[p->pos] == '*' && p->src[p->pos + 1U] == '/')) {
                p->pos++;
            }
            if (p->pos + 1U < p->len) p->pos += 2U;
            else p->pos = p->len;
            continue;
        }
        break;
    }
}

static void jp_next(JJ_P *p)
{
    unsigned char c, c2, c3;
    jp_skip_ws(p);
    if (p->pos >= p->len) {
        p->tok = JT_EOF;
        p->tok_start = p->pos;
        p->tok_len = 0;
        return;
    }
    p->tok_start = p->pos;
    c = (unsigned char)p->src[p->pos];

    if (jj_is_digit(c)) {
        unsigned long acc = 0UL;
        if (c == '0' && p->pos + 1U < p->len &&
            (p->src[p->pos + 1U] == 'x' || p->src[p->pos + 1U] == 'X')) {
            p->pos += 2U;
            while (p->pos < p->len) {
                int hv = jj_hex_val((unsigned char)p->src[p->pos]);
                if (hv < 0) break;
                acc = (acc << 4) | (unsigned long)hv;
                p->pos++;
            }
        } else {
            while (p->pos < p->len && jj_is_digit((unsigned char)p->src[p->pos])) {
                acc = acc * 10UL + (unsigned long)(p->src[p->pos] - '0');
                p->pos++;
            }
        }
        p->tok = JT_NUM;
        p->tok_num = (long)acc;
        p->tok_len = p->pos - p->tok_start;
        return;
    }

    if (jj_is_alpha(c)) {
        p->pos++;
        while (p->pos < p->len && jj_is_alnum((unsigned char)p->src[p->pos])) {
            p->pos++;
        }
        p->tok = JT_ID;
        p->tok_len = p->pos - p->tok_start;
        return;
    }

    c2 = (p->pos + 1U < p->len) ? (unsigned char)p->src[p->pos + 1U] : 0;
    c3 = (p->pos + 2U < p->len) ? (unsigned char)p->src[p->pos + 2U] : 0;

    if (c == '<' && c2 == '<' && c3 == '=') { p->pos += 3U; p->tok = JT_SHLEQ; p->tok_len = 3; return; }
    if (c == '>' && c2 == '>' && c3 == '=') { p->pos += 3U; p->tok = JT_SHREQ; p->tok_len = 3; return; }
    if (c == '=' && c2 == '=' && c3 == '=') { p->pos += 3U; p->tok = JT_EQEQEQ; p->tok_len = 3; return; }
    if (c == '!' && c2 == '=' && c3 == '=') { p->pos += 3U; p->tok = JT_NEE; p->tok_len = 3; return; }

    if (c == '<' && c2 == '<') { p->pos += 2U; p->tok = JT_SHL; p->tok_len = 2; return; }
    if (c == '>' && c2 == '>') { p->pos += 2U; p->tok = JT_SHR; p->tok_len = 2; return; }
    if (c == '<' && c2 == '=') { p->pos += 2U; p->tok = JT_LE; p->tok_len = 2; return; }
    if (c == '>' && c2 == '=') { p->pos += 2U; p->tok = JT_GE; p->tok_len = 2; return; }
    if (c == '=' && c2 == '=') { p->pos += 2U; p->tok = JT_EQEQ; p->tok_len = 2; return; }
    if (c == '!' && c2 == '=') { p->pos += 2U; p->tok = JT_NE; p->tok_len = 2; return; }
    if (c == '+' && c2 == '=') { p->pos += 2U; p->tok = JT_PLUSEQ; p->tok_len = 2; return; }
    if (c == '-' && c2 == '=') { p->pos += 2U; p->tok = JT_MINUSEQ; p->tok_len = 2; return; }
    if (c == '*' && c2 == '=') { p->pos += 2U; p->tok = JT_STAREQ; p->tok_len = 2; return; }
    if (c == '&' && c2 == '=') { p->pos += 2U; p->tok = JT_AMPEQ; p->tok_len = 2; return; }
    if (c == '|' && c2 == '=') { p->pos += 2U; p->tok = JT_PIPEEQ; p->tok_len = 2; return; }
    if (c == '^' && c2 == '=') { p->pos += 2U; p->tok = JT_CARETEQ; p->tok_len = 2; return; }
    if (c == '+' && c2 == '+') { p->pos += 2U; p->tok = JT_INC; p->tok_len = 2; return; }
    if (c == '-' && c2 == '-') { p->pos += 2U; p->tok = JT_DEC; p->tok_len = 2; return; }

    p->pos++;
    p->tok_len = 1;
    switch (c) {
    case ';': p->tok = JT_SEMI; break;
    case ',': p->tok = JT_COMMA; break;
    case '(': p->tok = JT_LP; break;
    case ')': p->tok = JT_RP; break;
    case '{': p->tok = JT_LB; break;
    case '}': p->tok = JT_RB; break;
    case '=': p->tok = JT_EQ; break;
    case '+': p->tok = JT_PLUS; break;
    case '-': p->tok = JT_MINUS; break;
    case '*': p->tok = JT_STAR; break;
    case '&': p->tok = JT_AMP; break;
    case '|': p->tok = JT_PIPE; break;
    case '^': p->tok = JT_CARET; break;
    case '~': p->tok = JT_TILDE; break;
    case '!': p->tok = JT_BANG; break;
    case '<': p->tok = JT_LT; break;
    case '>': p->tok = JT_GT; break;
    default:
        jp_fail(p, "Unsupported token in JS loop");
        p->tok = JT_EOF;
        break;
    }
}

static int jp_is_kw(JJ_P *p, const char *kw)
{
    if (p->tok != JT_ID) return 0;
    return jj_name_eq((const char JJ_FAR *)kw, p->src + p->tok_start, p->tok_len);
}

static int jp_expect(JJ_P *p, int tok, const char *msg)
{
    if (p->tok != tok) {
        jp_fail(p, msg);
        return 0;
    }
    jp_next(p);
    return 1;
}

static int jp_get_local(JJ_P *p, const char JJ_FAR *name, unsigned int len)
{
    int i;
    JJ_CTX JJ_FAR *ctx = p->ctx;
    for (i = 0; i < ctx->n_locals; i++) {
        if (jj_name_eq(ctx->local_names[i], name, len)) {
            return i;
        }
    }
    if (ctx->n_locals >= JJ_MAX_LOCALS) {
        jp_fail(p, "Too many local vars (max 8)");
        return -1;
    }
    i = ctx->n_locals;
    jj_copy_name(ctx->local_names[i], name, len);
    ctx->n_locals++;
    return i;
}

/* ---- 16-bit 80286 x86 machine code emitter ---- */

static void em_b(JJ_P *p, unsigned char b)
{
    JJ_CTX JJ_FAR *ctx = p->ctx;
    if (p->failed) return;
    if (ctx->code_len >= ctx->code_cap) {
        jp_fail(p, "JIT code buffer overflow");
        return;
    }
    ctx->code_ptr[ctx->code_len++] = b;
}

static void em_b2(JJ_P *p, unsigned char a, unsigned char b)
{
    em_b(p, a);
    em_b(p, b);
}

static void em_b3(JJ_P *p, unsigned char a, unsigned char b, unsigned char c)
{
    em_b(p, a);
    em_b(p, b);
    em_b(p, c);
}

static void em_w(JJ_P *p, unsigned int w)
{
    em_b(p, (unsigned char)(w & 0xFFU));
    em_b(p, (unsigned char)((w >> 8) & 0xFFU));
}

static void em_patch_w(JJ_P *p, unsigned int off, unsigned int w)
{
    JJ_CTX JJ_FAR *ctx = p->ctx;
    if (p->failed || off + 2U > ctx->code_cap) return;
    ctx->code_ptr[off] = (unsigned char)(w & 0xFFU);
    ctx->code_ptr[off + 1U] = (unsigned char)((w >> 8) & 0xFFU);
}

static void em_patch_rel16(JJ_P *p, unsigned int jmp_off, unsigned int target_off)
{
    int rel = (int)((long)target_off - (long)(jmp_off + 3U));
    em_patch_w(p, jmp_off + 1U, (unsigned int)rel);
}

/* Local stack slot offsets relative to BP:
 *   [BP+0] saved BP, [BP+2] ret IP, [BP+4] ret CS
 *   [BP+6/+8] arg n, [BP+10/+12] arg a, [BP+14/+16] arg b
 *   [BP-2] saved SI, [BP-4] saved DI
 *   slot k (0..7): low=[BP-(8+k*4)], high=[BP-(6+k*4)]
 */
static unsigned char slot_lo(int slot)
{
    return (unsigned char)(-(8 + slot * 4));
}

static unsigned char slot_hi(int slot)
{
    return (unsigned char)(-(6 + slot * 4));
}

static void em_prologue(JJ_P *p)
{
    int k;
    em_b(p, 0x55);                 /* PUSH BP       */
    em_b2(p, 0x89, 0xE5);          /* MOV BP, SP    */
    em_b(p, 0x56);                 /* PUSH SI       */
    em_b(p, 0x57);                 /* PUSH DI       */
    em_b3(p, 0x83, 0xEC, 0x20);    /* SUB SP, 20h   (8 x 32-bit locals) */

    /* Slot 0 = n from [BP+6/+8] */
    em_b3(p, 0x8B, 0x46, 0x06);    /* MOV AX, [BP+6] */
    em_b3(p, 0x8B, 0x56, 0x08);    /* MOV DX, [BP+8] */
    em_b3(p, 0x89, 0x46, slot_lo(0));
    em_b3(p, 0x89, 0x56, slot_hi(0));

    /* Slot 1 = a from [BP+10/+12] */
    em_b3(p, 0x8B, 0x46, 0x0A);    /* MOV AX, [BP+10] */
    em_b3(p, 0x8B, 0x56, 0x0C);    /* MOV DX, [BP+12] */
    em_b3(p, 0x89, 0x46, slot_lo(1));
    em_b3(p, 0x89, 0x56, slot_hi(1));

    /* Slot 2 = b from [BP+14/+16] */
    em_b3(p, 0x8B, 0x46, 0x0E);    /* MOV AX, [BP+14] */
    em_b3(p, 0x8B, 0x56, 0x10);    /* MOV DX, [BP+16] */
    em_b3(p, 0x89, 0x46, slot_lo(2));
    em_b3(p, 0x89, 0x56, slot_hi(2));

    /* Zero remaining slots 3..7 */
    em_b2(p, 0x31, 0xC0);          /* XOR AX, AX */
    for (k = 3; k < JJ_MAX_LOCALS; k++) {
        em_b3(p, 0x89, 0x46, slot_lo(k));
        em_b3(p, 0x89, 0x46, slot_hi(k));
    }
}

static void em_epilogue(JJ_P *p)
{
    em_b3(p, 0x8D, 0x66, 0xFC);    /* LEA SP, [BP-4] */
    em_b(p, 0x5F);                 /* POP DI         */
    em_b(p, 0x5E);                 /* POP SI         */
    em_b(p, 0x5D);                 /* POP BP         */
    em_b(p, 0xCB);                 /* RETF           */
}

static void em_load_const(JJ_P *p, long v)
{
    unsigned int lo = (unsigned int)((unsigned long)v & 0xFFFFUL);
    unsigned int hi = (unsigned int)(((unsigned long)v >> 16) & 0xFFFFUL);
    if (lo == 0U) {
        em_b2(p, 0x31, 0xC0);      /* XOR AX, AX */
    } else {
        em_b(p, 0xB8);             /* MOV AX, lo */
        em_w(p, lo);
    }
    if (hi == 0U) {
        em_b2(p, 0x31, 0xD2);      /* XOR DX, DX */
    } else if (hi == 0xFFFFU && (lo & 0x8000U) != 0U) {
        em_b(p, 0x99);             /* CWD */
    } else {
        em_b(p, 0xBA);             /* MOV DX, hi */
        em_w(p, hi);
    }
}

static void em_load_local(JJ_P *p, int slot)
{
    em_b3(p, 0x8B, 0x46, slot_lo(slot)); /* MOV AX, [BP+lo] */
    em_b3(p, 0x8B, 0x56, slot_hi(slot)); /* MOV DX, [BP+hi] */
}

static void em_store_local(JJ_P *p, int slot)
{
    em_b3(p, 0x89, 0x46, slot_lo(slot)); /* MOV [BP+lo], AX */
    em_b3(p, 0x89, 0x56, slot_hi(slot)); /* MOV [BP+hi], DX */
}

static void em_push_dxax(JJ_P *p)
{
    em_b(p, 0x52);                 /* PUSH DX */
    em_b(p, 0x50);                 /* PUSH AX */
}

static void em_pop_bxcx(JJ_P *p)
{
    em_b(p, 0x59);                 /* POP CX (lo) */
    em_b(p, 0x5B);                 /* POP BX (hi) */
}

/* Emits branchless 80286 32-bit shift of DX:AX by constant k (0..31) */
static void em_const_shift(JJ_P *p, int is_right, unsigned int k)
{
    k &= 31U;
    if (k == 0U) return;

    if (!is_right) {
        /* Logical left shift DX:AX << k */
        if (k >= 16U) {
            em_b2(p, 0x89, 0xC2);          /* MOV DX, AX */
            em_b2(p, 0x31, 0xC0);          /* XOR AX, AX */
            k -= 16U;
            if (k == 1U) {
                em_b2(p, 0xD1, 0xE2);      /* SHL DX, 1 */
            } else if (k > 1U) {
                em_b2(p, 0xB1, (unsigned char)k); /* MOV CL, k */
                em_b2(p, 0xD3, 0xE2);      /* SHL DX, CL */
            }
        } else if (k == 1U) {
            em_b2(p, 0xD1, 0xE0);          /* SHL AX, 1 */
            em_b2(p, 0xD1, 0xD2);          /* RCL DX, 1 */
        } else {
            em_b2(p, 0x89, 0xC6);          /* MOV SI, AX */
            em_b2(p, 0xB1, (unsigned char)k);      /* MOV CL, k */
            em_b2(p, 0xD3, 0xE2);          /* SHL DX, CL */
            em_b2(p, 0xD3, 0xE0);          /* SHL AX, CL */
            em_b2(p, 0xB1, (unsigned char)(16U - k)); /* MOV CL, 16-k */
            em_b2(p, 0xD3, 0xEE);          /* SHR SI, CL */
            em_b2(p, 0x09, 0xF2);          /* OR DX, SI */
        }
    } else {
        /* Signed arithmetic right shift DX:AX >> k */
        if (k >= 16U) {
            em_b2(p, 0x89, 0xD0);          /* MOV AX, DX */
            em_b(p, 0x99);                 /* CWD (sign-extend AX into DX) */
            k -= 16U;
            if (k == 1U) {
                em_b2(p, 0xD1, 0xF8);      /* SAR AX, 1 */
            } else if (k > 1U) {
                em_b2(p, 0xB1, (unsigned char)k); /* MOV CL, k */
                em_b2(p, 0xD3, 0xF8);      /* SAR AX, CL */
            }
        } else if (k == 1U) {
            em_b2(p, 0xD1, 0xFA);          /* SAR DX, 1 */
            em_b2(p, 0xD1, 0xD8);          /* RCR AX, 1 */
        } else {
            em_b2(p, 0x89, 0xD6);          /* MOV SI, DX */
            em_b2(p, 0xB1, (unsigned char)k);      /* MOV CL, k */
            em_b2(p, 0xD3, 0xE8);          /* SHR AX, CL */
            em_b2(p, 0xD3, 0xFA);          /* SAR DX, CL */
            em_b2(p, 0xB1, (unsigned char)(16U - k)); /* MOV CL, 16-k */
            em_b2(p, 0xD3, 0xE6);          /* SHL SI, CL */
            em_b2(p, 0x09, 0xF0);          /* OR AX, SI */
        }
    }
}

/* Variable shift: BX:CX shifted by (DX:AX & 31) -> DX:AX */
static void em_var_shift(JJ_P *p, int is_right)
{
    em_b2(p, 0x89, 0xC6);          /* MOV SI, AX (count) */
    em_b2(p, 0x89, 0xC8);          /* MOV AX, CX (lhs lo) */
    em_b2(p, 0x89, 0xDA);          /* MOV DX, BX (lhs hi) */
    em_b2(p, 0x89, 0xF1);          /* MOV CX, SI */
    em_b3(p, 0x83, 0xE1, 0x1F);    /* AND CX, 1Fh */
    em_b2(p, 0xE3, 0x06);          /* JCXZ +6 */
    if (!is_right) {
        em_b2(p, 0xD1, 0xE0);      /* SHL AX, 1 */
        em_b2(p, 0xD1, 0xD2);      /* RCL DX, 1 */
    } else {
        em_b2(p, 0xD1, 0xFA);      /* SAR DX, 1 */
        em_b2(p, 0xD1, 0xD8);      /* RCR AX, 1 */
    }
    em_b2(p, 0xE2, 0xFA);          /* LOOP -6 */
}

/* Low-32-bit multiply: BX:CX * DX:AX -> DX:AX (exact mod 2^32, pure 80286) */
static void em_mul32(JJ_P *p)
{
    em_b2(p, 0x89, 0xC6);          /* MOV SI, AX (rhs_lo) */
    em_b2(p, 0x89, 0xD7);          /* MOV DI, DX (rhs_hi) */
    em_b2(p, 0x89, 0xC8);          /* MOV AX, CX (lhs_lo) */
    em_b2(p, 0xF7, 0xE6);          /* MUL SI -> DX:AX */
    em_b(p, 0x50);                 /* PUSH AX (res_lo) */
    em_b(p, 0x52);                 /* PUSH DX (prod_hi) */
    em_b2(p, 0x89, 0xC8);          /* MOV AX, CX (lhs_lo) */
    em_b2(p, 0xF7, 0xE7);          /* MUL DI -> AX=cross1 */
    em_b2(p, 0x89, 0xC7);          /* MOV DI, AX */
    em_b2(p, 0x89, 0xD8);          /* MOV AX, BX (lhs_hi) */
    em_b2(p, 0xF7, 0xE6);          /* MUL SI -> AX=cross2 */
    em_b2(p, 0x01, 0xF8);          /* ADD AX, DI */
    em_b(p, 0x5A);                 /* POP DX (prod_hi) */
    em_b2(p, 0x01, 0xC2);          /* ADD DX, AX */
    em_b(p, 0x58);                 /* POP AX (res_lo) */
}

/* Signed 32-bit compare: BX:CX vs DX:AX -> DX:AX (0 or 1) */
static void em_cmp32(JJ_P *p, int op)
{
    em_b2(p, 0x39, 0xD3);          /* CMP BX, DX */
    if (op == JT_EQEQ || op == JT_EQEQEQ) {
        em_b2(p, 0x75, 0x09);      /* JNE false (+9: CMP(2)+JE(2)+MOV(3)+JMP(2)=9) */
        em_b2(p, 0x39, 0xC1);      /* CMP CX, AX */
        em_b2(p, 0x75, 0x05);      /* JNE false (+5: MOV(3)+JMP(2)=5) */
        em_b3(p, 0xB8, 0x01, 0x00);/* MOV AX, 1 */
        em_b2(p, 0xEB, 0x02);      /* JMP done (+2: XOR AX,AX) */
        em_b2(p, 0x31, 0xC0);      /* XOR AX, AX */
    } else if (op == JT_NE || op == JT_NEE) {
        em_b2(p, 0x75, 0x04);      /* JNE true (+4: CMP(2)+JE(2)=4) */
        em_b2(p, 0x39, 0xC1);      /* CMP CX, AX */
        em_b2(p, 0x74, 0x05);      /* JE false (+5: MOV(3)+JMP(2)=5) */
        em_b3(p, 0xB8, 0x01, 0x00);/* MOV AX, 1 */
        em_b2(p, 0xEB, 0x02);      /* JMP done (+2) */
        em_b2(p, 0x31, 0xC0);      /* XOR AX, AX */
    } else {
        unsigned char jhi_t = 0x7C, jhi_f = 0x7F, jlo_t = 0x72;
        if (op == JT_LT)      { jhi_t = 0x7C; jhi_f = 0x7F; jlo_t = 0x72; } /* JL, JG, JB */
        else if (op == JT_LE) { jhi_t = 0x7C; jhi_f = 0x7F; jlo_t = 0x76; } /* JL, JG, JBE */
        else if (op == JT_GT) { jhi_t = 0x7F; jhi_f = 0x7C; jlo_t = 0x77; } /* JG, JL, JA */
        else if (op == JT_GE) { jhi_t = 0x7F; jhi_f = 0x7C; jlo_t = 0x73; } /* JG, JL, JAE */

        /* Exact layout after jhi_t:
         * +0: jhi_f +4 -> false (+6)
         * +2: CMP CX, AX
         * +4: jlo_t +4 -> true (+10)
         * +6: false: XOR AX, AX
         * +8: JMP +3   -> done (+13)
         * +10: true: MOV AX, 1
         * +13: done: XOR DX, DX
         */
        em_b2(p, jhi_t, 0x0A);     /* Jhi_t true (+10) */
        em_b2(p, jhi_f, 0x04);     /* Jhi_f false (+4) */
        em_b2(p, 0x39, 0xC1);      /* CMP CX, AX */
        em_b2(p, jlo_t, 0x04);     /* Jlo_t true (+4) */
        em_b2(p, 0x31, 0xC0);      /* XOR AX, AX */
        em_b2(p, 0xEB, 0x03);      /* JMP done (+3) */
        em_b3(p, 0xB8, 0x01, 0x00);/* MOV AX, 1 */
    }
    em_b2(p, 0x31, 0xD2);          /* XOR DX, DX */
}

/* Emits pure-80286 jump-if-DX:AX-is-zero; returns offset of E9 JMP rel16 */
static unsigned int em_jz_near(JJ_P *p)
{
    unsigned int jmp_off;
    em_b2(p, 0x09, 0xD0);          /* OR AX, DX */
    em_b2(p, 0x75, 0x03);          /* JNE +3 (skip JMP rel16) */
    jmp_off = p->ctx->code_len;
    em_b3(p, 0xE9, 0x00, 0x00);    /* JMP rel16 (patched) */
    return jmp_off;
}

static unsigned int em_jmp_near(JJ_P *p)
{
    unsigned int jmp_off = p->ctx->code_len;
    em_b3(p, 0xE9, 0x00, 0x00);    /* JMP rel16 (patched) */
    return jmp_off;
}

static void em_binop(JJ_P *p, int op)
{
    switch (op) {
    case JT_PLUS:
        em_b2(p, 0x01, 0xC8);      /* ADD AX, CX */
        em_b2(p, 0x11, 0xDA);      /* ADC DX, BX */
        break;
    case JT_MINUS:
        em_b2(p, 0x29, 0xC1);      /* SUB CX, AX */
        em_b2(p, 0x19, 0xD3);      /* SBB BX, DX */
        em_b2(p, 0x89, 0xC8);      /* MOV AX, CX */
        em_b2(p, 0x89, 0xDA);      /* MOV DX, BX */
        break;
    case JT_STAR:
        em_mul32(p);
        break;
    case JT_AMP:
        em_b2(p, 0x21, 0xC8);      /* AND AX, CX */
        em_b2(p, 0x21, 0xDA);      /* AND DX, BX */
        break;
    case JT_PIPE:
        em_b2(p, 0x09, 0xC8);      /* OR AX, CX */
        em_b2(p, 0x09, 0xDA);      /* OR DX, BX */
        break;
    case JT_CARET:
        em_b2(p, 0x31, 0xC8);      /* XOR AX, CX */
        em_b2(p, 0x31, 0xDA);      /* XOR DX, BX */
        break;
    case JT_SHL:
        em_var_shift(p, 0);
        break;
    case JT_SHR:
        em_var_shift(p, 1);
        break;
    default:
        jp_fail(p, "Unsupported binary op");
        break;
    }
}

/* ---- Recursive-descent expression compiler (result in DX:AX) ---- */

static void parse_expr(JJ_P *p);

static void parse_primary(JJ_P *p)
{
    if (p->failed) return;
    if (p->tok == JT_NUM) {
        long v = p->tok_num;
        jp_next(p);
        em_load_const(p, v);
        return;
    }
    if (p->tok == JT_ID) {
        int slot;
        if (jp_is_kw(p, "true")) { jp_next(p); em_load_const(p, 1L); return; }
        if (jp_is_kw(p, "false")) { jp_next(p); em_load_const(p, 0L); return; }
        slot = jp_get_local(p, p->src + p->tok_start, p->tok_len);
        if (slot < 0) return;
        jp_next(p);
        em_load_local(p, slot);
        return;
    }
    if (p->tok == JT_LP) {
        jp_next(p);
        parse_expr(p);
        jp_expect(p, JT_RP, "Expected ')'");
        return;
    }
    jp_fail(p, "Expected number, variable, or '('");
}

static void parse_unary(JJ_P *p)
{
    if (p->failed) return;
    if (p->tok == JT_PLUS) {
        jp_next(p);
        parse_unary(p);
        return;
    }
    if (p->tok == JT_MINUS) {
        jp_next(p);
        parse_unary(p);
        em_b2(p, 0xF7, 0xD8);      /* NEG AX */
        em_b3(p, 0x83, 0xD2, 0x00);/* ADC DX, 0 */
        em_b2(p, 0xF7, 0xDA);      /* NEG DX */
        return;
    }
    if (p->tok == JT_TILDE) {
        jp_next(p);
        parse_unary(p);
        em_b2(p, 0xF7, 0xD0);      /* NOT AX */
        em_b2(p, 0xF7, 0xD2);      /* NOT DX */
        return;
    }
    if (p->tok == JT_BANG) {
        jp_next(p);
        parse_unary(p);
        em_b2(p, 0x09, 0xD0);      /* OR AX, DX */
        em_b2(p, 0x74, 0x04);      /* JE true (+4: XOR(2)+JMP(2)) */
        em_b2(p, 0x31, 0xC0);      /* XOR AX, AX */
        em_b2(p, 0xEB, 0x03);      /* JMP done (+3: MOV(3)) */
        em_b3(p, 0xB8, 0x01, 0x00);/* MOV AX, 1 */
        em_b2(p, 0x31, 0xD2);      /* XOR DX, DX */
        return;
    }
    parse_primary(p);
}

static void parse_mul(JJ_P *p)
{
    parse_unary(p);
    while (!p->failed && p->tok == JT_STAR) {
        jp_next(p);
        em_push_dxax(p);
        parse_unary(p);
        em_pop_bxcx(p);
        em_mul32(p);
    }
}

static void parse_add(JJ_P *p)
{
    parse_mul(p);
    while (!p->failed && (p->tok == JT_PLUS || p->tok == JT_MINUS)) {
        int op = p->tok;
        jp_next(p);
        em_push_dxax(p);
        parse_mul(p);
        em_pop_bxcx(p);
        em_binop(p, op);
    }
}

static void parse_shift(JJ_P *p)
{
    parse_add(p);
    while (!p->failed && (p->tok == JT_SHL || p->tok == JT_SHR)) {
        int op = p->tok;
        JJ_P save;
        jp_next(p);
        /* Fast path: constant shift count (e.g. << 2, >> 13) */
        save = *p;
        if (p->tok == JT_NUM) {
            unsigned int k = (unsigned int)((unsigned long)p->tok_num & 31UL);
            jp_next(p);
            if (p->tok != JT_STAR && p->tok != JT_PLUS && p->tok != JT_MINUS) {
                em_const_shift(p, op == JT_SHR, k);
                continue;
            }
            *p = save;
        }
        em_push_dxax(p);
        parse_add(p);
        em_pop_bxcx(p);
        em_binop(p, op);
    }
}

static void parse_rel(JJ_P *p)
{
    parse_shift(p);
    while (!p->failed &&
           (p->tok == JT_LT || p->tok == JT_LE ||
            p->tok == JT_GT || p->tok == JT_GE)) {
        int op = p->tok;
        jp_next(p);
        em_push_dxax(p);
        parse_shift(p);
        em_pop_bxcx(p);
        em_cmp32(p, op);
    }
}

static void parse_eq(JJ_P *p)
{
    parse_rel(p);
    while (!p->failed &&
           (p->tok == JT_EQEQ || p->tok == JT_NE ||
            p->tok == JT_EQEQEQ || p->tok == JT_NEE)) {
        int op = p->tok;
        jp_next(p);
        em_push_dxax(p);
        parse_rel(p);
        em_pop_bxcx(p);
        em_cmp32(p, op);
    }
}

static void parse_bitand(JJ_P *p)
{
    parse_eq(p);
    while (!p->failed && p->tok == JT_AMP) {
        jp_next(p);
        em_push_dxax(p);
        parse_eq(p);
        em_pop_bxcx(p);
        em_binop(p, JT_AMP);
    }
}

static void parse_bitxor(JJ_P *p)
{
    parse_bitand(p);
    while (!p->failed && p->tok == JT_CARET) {
        jp_next(p);
        em_push_dxax(p);
        parse_bitand(p);
        em_pop_bxcx(p);
        em_binop(p, JT_CARET);
    }
}

static void parse_expr(JJ_P *p)
{
    parse_bitxor(p);
    while (!p->failed && p->tok == JT_PIPE) {
        jp_next(p);
        em_push_dxax(p);
        parse_bitxor(p);
        em_pop_bxcx(p);
        em_binop(p, JT_PIPE);
    }
}

/* ---- Statements ---- */

static int compound_to_binop(int tok)
{
    switch (tok) {
    case JT_PLUSEQ:  return JT_PLUS;
    case JT_MINUSEQ: return JT_MINUS;
    case JT_STAREQ:  return JT_STAR;
    case JT_AMPEQ:   return JT_AMP;
    case JT_PIPEEQ:  return JT_PIPE;
    case JT_CARETEQ: return JT_CARET;
    case JT_SHLEQ:   return JT_SHL;
    case JT_SHREQ:   return JT_SHR;
    default:         return 0;
    }
}

static void em_inc_dec(JJ_P *p, int slot, int is_dec)
{
    em_load_local(p, slot);
    if (!is_dec) {
        em_b3(p, 0x83, 0xC0, 0x01); /* ADD AX, 1 */
        em_b3(p, 0x83, 0xD2, 0x00); /* ADC DX, 0 */
    } else {
        em_b3(p, 0x83, 0xE8, 0x01); /* SUB AX, 1 */
        em_b3(p, 0x83, 0xDA, 0x00); /* SBB DX, 0 */
    }
    em_store_local(p, slot);
    p->last_slot = slot;
    p->has_expr_val = 1;
}

static void parse_simple_stmt(JJ_P *p)
{
    if (p->failed) return;

    if (p->tok == JT_INC || p->tok == JT_DEC) {
        int is_dec = (p->tok == JT_DEC);
        int slot;
        jp_next(p);
        if (p->tok != JT_ID) {
            jp_fail(p, "Expected variable after ++/--");
            return;
        }
        slot = jp_get_local(p, p->src + p->tok_start, p->tok_len);
        if (slot < 0) return;
        jp_next(p);
        em_inc_dec(p, slot, is_dec);
        return;
    }

    if (p->tok == JT_ID) {
        JJ_P save = *p;
        int slot = jp_get_local(p, p->src + p->tok_start, p->tok_len);
        if (slot < 0) return;
        jp_next(p);
        if (p->tok == JT_EQ) {
            jp_next(p);
            parse_expr(p);
            em_store_local(p, slot);
            p->last_slot = slot;
            p->has_expr_val = 1;
            return;
        }
        if (p->tok == JT_INC || p->tok == JT_DEC) {
            int is_dec = (p->tok == JT_DEC);
            jp_next(p);
            em_inc_dec(p, slot, is_dec);
            return;
        }
        if (compound_to_binop(p->tok) != 0) {
            int bop = compound_to_binop(p->tok);
            jp_next(p);
            if ((bop == JT_SHL || bop == JT_SHR) && p->tok == JT_NUM) {
                unsigned int k = (unsigned int)((unsigned long)p->tok_num & 31UL);
                JJ_P s2 = *p;
                jp_next(p);
                if (p->tok != JT_STAR && p->tok != JT_PLUS && p->tok != JT_MINUS) {
                    em_load_local(p, slot);
                    em_const_shift(p, bop == JT_SHR, k);
                    em_store_local(p, slot);
                    p->last_slot = slot;
                    p->has_expr_val = 1;
                    return;
                }
                *p = s2;
            }
            em_load_local(p, slot);
            em_push_dxax(p);
            parse_expr(p);
            em_pop_bxcx(p);
            em_binop(p, bop);
            em_store_local(p, slot);
            p->last_slot = slot;
            p->has_expr_val = 1;
            return;
        }
        /* Otherwise backtrack and parse as expression statement */
        *p = save;
    }

    parse_expr(p);
    p->has_expr_val = 1;
}

static void parse_var_decl(JJ_P *p)
{
    for (;;) {
        int slot;
        if (p->tok != JT_ID) {
            jp_fail(p, "Expected variable name after var");
            return;
        }
        slot = jp_get_local(p, p->src + p->tok_start, p->tok_len);
        if (slot < 0) return;
        jp_next(p);
        if (p->tok == JT_EQ) {
            jp_next(p);
            parse_expr(p);
            em_store_local(p, slot);
            p->last_slot = slot;
            p->has_expr_val = 1;
        }
        if (p->tok == JT_COMMA) {
            jp_next(p);
            continue;
        }
        break;
    }
}

static void parse_stmt(JJ_P *p);

static void parse_block_or_stmt(JJ_P *p)
{
    if (p->failed) return;
    if (p->tok == JT_LB) {
        jp_next(p);
        while (!p->failed && p->tok != JT_RB && p->tok != JT_EOF) {
            parse_stmt(p);
        }
        jp_expect(p, JT_RB, "Expected '}'");
    } else {
        parse_stmt(p);
    }
}

static void parse_stmt(JJ_P *p)
{
    if (p->failed || p->tok == JT_EOF) return;

    if (p->tok == JT_SEMI) {
        jp_next(p);
        return;
    }
    if (p->tok == JT_LB) {
        parse_block_or_stmt(p);
        return;
    }
    if (jp_is_kw(p, "var") || jp_is_kw(p, "let") || jp_is_kw(p, "const")) {
        jp_next(p);
        parse_var_decl(p);
        if (p->tok == JT_SEMI) jp_next(p);
        return;
    }
    if (jp_is_kw(p, "if")) {
        unsigned int jz_off, jmp_end_off;
        jp_next(p);
        jp_expect(p, JT_LP, "Expected '(' after if");
        parse_expr(p);
        jp_expect(p, JT_RP, "Expected ')' after if condition");
        jz_off = em_jz_near(p);
        parse_block_or_stmt(p);
        if (jp_is_kw(p, "else")) {
            jp_next(p);
            jmp_end_off = em_jmp_near(p);
            em_patch_rel16(p, jz_off, p->ctx->code_len);
            parse_block_or_stmt(p);
            em_patch_rel16(p, jmp_end_off, p->ctx->code_len);
        } else {
            em_patch_rel16(p, jz_off, p->ctx->code_len);
        }
        return;
    }
    if (jp_is_kw(p, "while")) {
        unsigned int cond_off, jz_off;
        jp_next(p);
        jp_expect(p, JT_LP, "Expected '(' after while");
        cond_off = p->ctx->code_len;
        parse_expr(p);
        jp_expect(p, JT_RP, "Expected ')' after while condition");
        jz_off = em_jz_near(p);
        parse_block_or_stmt(p);
        {
            unsigned int back_jmp = em_jmp_near(p);
            em_patch_rel16(p, back_jmp, cond_off);
        }
        em_patch_rel16(p, jz_off, p->ctx->code_len);
        p->has_expr_val = 0;
        return;
    }
    if (jp_is_kw(p, "for")) {
        unsigned int cond_off, jz_off = 0U;
        unsigned int step_start = 0U, step_end = 0U;
        int has_cond = 0, has_step = 0;
        unsigned int body_start, body_end;
        JJ_P step_p;
        unsigned char step_bytes[128];
        unsigned int step_len = 0U;
        unsigned int i;

        jp_next(p);
        jp_expect(p, JT_LP, "Expected '(' after for");

        /* Init */
        if (p->tok != JT_SEMI) {
            if (jp_is_kw(p, "var") || jp_is_kw(p, "let")) {
                jp_next(p);
                parse_var_decl(p);
            } else {
                parse_simple_stmt(p);
            }
        }
        jp_expect(p, JT_SEMI, "Expected ';' after for init");

        /* Condition */
        cond_off = p->ctx->code_len;
        if (p->tok != JT_SEMI) {
            has_cond = 1;
            parse_expr(p);
            jz_off = em_jz_near(p);
        }
        jp_expect(p, JT_SEMI, "Expected ';' after for condition");

        /* Record step expression source range (skip emitting it yet) */
        step_p = *p;
        if (p->tok != JT_RP) {
            int depth = 0;
            has_step = 1;
            step_start = p->tok_start;
            while (!p->failed && p->tok != JT_EOF) {
                if (p->tok == JT_LP) depth++;
                else if (p->tok == JT_RP) {
                    if (depth == 0) break;
                    depth--;
                }
                step_end = p->pos;
                jp_next(p);
            }
        }
        jp_expect(p, JT_RP, "Expected ')' after for header");

        /* Body */
        body_start = p->ctx->code_len;
        (void)body_start;
        parse_block_or_stmt(p);

        /* Emit step expression now (single pass, no extra jump!) */
        if (has_step && !p->failed) {
            JJ_P sp;
            unsigned int slen = step_end - step_start;
            if (slen > 0U && slen < sizeof(step_bytes)) {
                for (i = 0; i < slen; i++) {
                    step_bytes[i] = p->src[step_start + i];
                }
                step_bytes[slen] = '\0';
                sp.ctx = p->ctx;
                sp.src = (const char JJ_FAR *)step_bytes;
                sp.len = slen;
                sp.pos = 0U;
                sp.failed = 0;
                sp.last_slot = p->last_slot;
                sp.has_expr_val = p->has_expr_val;
                jp_next(&sp);
                parse_simple_stmt(&sp);
                if (sp.failed) {
                    p->failed = 1;
                }
                (void)step_len;
                (void)step_p;
            } else if (slen >= sizeof(step_bytes)) {
                jp_fail(p, "for step expression too long");
            }
        }

        body_end = em_jmp_near(p);
        em_patch_rel16(p, body_end, cond_off);
        if (has_cond) {
            em_patch_rel16(p, jz_off, p->ctx->code_len);
        }
        p->has_expr_val = 0;
        return;
    }

    parse_simple_stmt(p);
    if (p->tok == JT_SEMI) jp_next(p);
}

/* ---- Public compile & invoke API ---- */

int jj_compile(JJ_CTX JJ_FAR *ctx, const char JJ_FAR *src, unsigned int len)
{
    JJ_P p;
    unsigned int i;

    if (!ctx || !src) return 0;
    jj_set_err(ctx, "");
    if (!jj_alloc_code(ctx, JJ_CODE_CAP)) return 0;

    ctx->n_locals = 3;
    jj_copy_name(ctx->local_names[0], (const char JJ_FAR *)"n", 1U);
    jj_copy_name(ctx->local_names[1], (const char JJ_FAR *)"a", 1U);
    jj_copy_name(ctx->local_names[2], (const char JJ_FAR *)"b", 1U);
    for (i = 3U; i < JJ_MAX_LOCALS; i++) {
        ctx->local_names[i][0] = '\0';
    }

    p.ctx = ctx;
    p.src = src;
    p.len = len;
    p.pos = 0U;
    p.tok = JT_EOF;
    p.tok_start = 0U;
    p.tok_len = 0U;
    p.tok_num = 0L;
    p.failed = 0;
    p.last_slot = 1;
    p.has_expr_val = 0;

    em_prologue(&p);
    jp_next(&p);
    while (!p.failed && p.tok != JT_EOF) {
        parse_stmt(&p);
    }
    if (!p.failed && !p.has_expr_val) {
        em_load_local(&p, p.last_slot);
    }
    em_epilogue(&p);

    if (p.failed) {
        jj_release_code(ctx);
        return 0;
    }

#if defined(_MSC_VER) && defined(M_I86)
    ctx->cs_sel = (unsigned int)AllocDStoCSAlias((UINT)ctx->ds_sel);
    if (ctx->cs_sel != 0U) {
        ctx->is_jit = 1;
    } else {
        ctx->is_jit = 0;
        jj_set_err(ctx, "AllocDStoCSAlias failed; fallback required");
    }
#else
    ctx->cs_sel = 0U;
    ctx->is_jit = 0;
#endif
    return 1;
}

int jj_call(JJ_CTX JJ_FAR *ctx, long n, long a, long b, long JJ_FAR *out_val)
{
    if (!ctx || !out_val) return 0;
#if defined(_MSC_VER) && defined(M_I86)
    if (ctx->is_jit && ctx->cs_sel != 0U && ctx->code_ptr != (unsigned char JJ_FAR *)0) {
        UINT off = (UINT)OFFSETOF(ctx->code_ptr);
        JJ_FN fn = (JJ_FN)MAKELP((UINT)ctx->cs_sel, off);
        *out_val = fn(n, a, b);
        return 1;
    }
#else
    (void)n; (void)a; (void)b;
#endif
    return 0;
}

const char JJ_FAR *jj_err(const JJ_CTX JJ_FAR *ctx)
{
    if (!ctx) return (const char JJ_FAR *)"";
    return (const char JJ_FAR *)ctx->err;
}

/* ---- Compact 16-bit 80286 x86 disassembler ---- */

static const char *reg16_name(int r)
{
    switch (r & 7) {
    case 0: return "AX";
    case 1: return "CX";
    case 2: return "DX";
    case 3: return "BX";
    case 4: return "SP";
    case 5: return "BP";
    case 6: return "SI";
    case 7: return "DI";
    default: return "??";
    }
}

static const char *jcc_name(unsigned char op)
{
    switch (op & 0x0FU) {
    case 0x2: return "JB";
    case 0x3: return "JAE";
    case 0x4: return "JE";
    case 0x5: return "JNE";
    case 0x6: return "JBE";
    case 0x7: return "JA";
    case 0xC: return "JL";
    case 0xF: return "JG";
    default:  return "JCC";
    }
}

static const char *grp83_name(int ext)
{
    switch (ext & 7) {
    case 0: return "ADD";
    case 1: return "OR";
    case 2: return "ADC";
    case 3: return "SBB";
    case 4: return "AND";
    case 5: return "SUB";
    case 6: return "XOR";
    case 7: return "CMP";
    default: return "???";
    }
}

static const char *shift_name(int ext)
{
    switch (ext & 7) {
    case 0: return "ROL";
    case 1: return "ROR";
    case 2: return "RCL";
    case 3: return "RCR";
    case 4: return "SHL";
    case 5: return "SHR";
    case 7: return "SAR";
    default: return "SHF";
    }
}

static void fmt_rm16(char *mn, unsigned int *mp, unsigned int mcap,
                     int mod, int rm, signed char disp8)
{
    if (mod == 3) {
        jj_buf_puts((char JJ_FAR *)mn, mp, mcap, reg16_name(rm));
    } else if (mod == 1 && rm == 6) {
        jj_buf_puts((char JJ_FAR *)mn, mp, mcap, "[BP");
        jj_buf_disp8((char JJ_FAR *)mn, mp, mcap, disp8);
        jj_buf_putc((char JJ_FAR *)mn, mp, mcap, ']');
    } else {
        jj_buf_puts((char JJ_FAR *)mn, mp, mcap, "[RM]");
    }
}

unsigned int jj_disasm_one(const unsigned char JJ_FAR *code,
                           unsigned int len,
                           unsigned int off,
                           char JJ_FAR *out_line,
                           int out_max)
{
    unsigned char op, b1 = 0, b2 = 0;
    unsigned int ilen = 1U;
    char mn[64];
    unsigned int mp = 0U;
    unsigned int op_pos = 0U;
    unsigned int k;
    int mod, reg, rm;
    signed char disp8;
    unsigned int imm16;

    if (!code || !out_line || out_max < 8 || off >= len) return 0U;
    mn[0] = '\0';
    op = code[off];
    if (off + 1U < len) b1 = code[off + 1U];
    if (off + 2U < len) b2 = code[off + 2U];

    if (op >= 0x50 && op <= 0x57) {
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "PUSH ");
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(op - 0x50));
    } else if (op >= 0x58 && op <= 0x5F) {
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "POP ");
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(op - 0x58));
    } else if (op == 0xCB) {
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "RETF");
    } else if (op == 0x99) {
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "CWD");
    } else if (op == 0x90) {
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "NOP");
    } else if (op >= 0xB8 && op <= 0xBF && off + 3U <= len) {
        ilen = 3U;
        imm16 = (unsigned int)b1 | ((unsigned int)b2 << 8);
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "MOV ");
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(op - 0xB8));
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), ", ");
        jj_buf_hex16((char JJ_FAR *)mn, &mp, sizeof(mn), imm16);
        jj_buf_putc((char JJ_FAR *)mn, &mp, sizeof(mn), 'h');
    } else if (op == 0xB1 && off + 2U <= len) {
        ilen = 2U;
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "MOV CL, ");
        jj_buf_hex8((char JJ_FAR *)mn, &mp, sizeof(mn), b1);
        jj_buf_putc((char JJ_FAR *)mn, &mp, sizeof(mn), 'h');
    } else if (op == 0x89 && off + 2U <= len) {
        mod = (b1 >> 6) & 3; reg = (b1 >> 3) & 7; rm = b1 & 7;
        ilen = (mod == 1 && off + 3U <= len) ? 3U : 2U;
        disp8 = (signed char)b2;
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "MOV ");
        fmt_rm16(mn, &mp, sizeof(mn), mod, rm, disp8);
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), ", ");
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(reg));
    } else if (op == 0x8B && off + 2U <= len) {
        mod = (b1 >> 6) & 3; reg = (b1 >> 3) & 7; rm = b1 & 7;
        ilen = (mod == 1 && off + 3U <= len) ? 3U : 2U;
        disp8 = (signed char)b2;
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "MOV ");
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(reg));
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), ", ");
        fmt_rm16(mn, &mp, sizeof(mn), mod, rm, disp8);
    } else if (op == 0x8D && off + 3U <= len) {
        mod = (b1 >> 6) & 3; reg = (b1 >> 3) & 7; rm = b1 & 7;
        ilen = 3U;
        disp8 = (signed char)b2;
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "LEA ");
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(reg));
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), ", ");
        fmt_rm16(mn, &mp, sizeof(mn), mod, rm, disp8);
    } else if (op == 0x83 && off + 3U <= len) {
        ilen = 3U;
        reg = (b1 >> 3) & 7; rm = b1 & 7;
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), grp83_name(reg));
        jj_buf_putc((char JJ_FAR *)mn, &mp, sizeof(mn), ' ');
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(rm));
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), ", ");
        jj_buf_hex8((char JJ_FAR *)mn, &mp, sizeof(mn), b2);
        jj_buf_putc((char JJ_FAR *)mn, &mp, sizeof(mn), 'h');
    } else if ((op == 0x01 || op == 0x09 || op == 0x11 || op == 0x19 ||
                op == 0x21 || op == 0x29 || op == 0x31 || op == 0x39) && off + 2U <= len) {
        const char *name = "OP";
        if (op == 0x01) name = "ADD";
        else if (op == 0x09) name = "OR";
        else if (op == 0x11) name = "ADC";
        else if (op == 0x19) name = "SBB";
        else if (op == 0x21) name = "AND";
        else if (op == 0x29) name = "SUB";
        else if (op == 0x31) name = "XOR";
        else if (op == 0x39) name = "CMP";
        ilen = 2U;
        reg = (b1 >> 3) & 7; rm = b1 & 7;
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), name);
        jj_buf_putc((char JJ_FAR *)mn, &mp, sizeof(mn), ' ');
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(rm));
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), ", ");
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(reg));
    } else if ((op == 0xD1 || op == 0xD3) && off + 2U <= len) {
        ilen = 2U;
        reg = (b1 >> 3) & 7; rm = b1 & 7;
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), shift_name(reg));
        jj_buf_putc((char JJ_FAR *)mn, &mp, sizeof(mn), ' ');
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(rm));
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), (op == 0xD1) ? ", 1" : ", CL");
    } else if (op == 0xF7 && off + 2U <= len) {
        ilen = 2U;
        reg = (b1 >> 3) & 7; rm = b1 & 7;
        if (reg == 2) jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "NOT ");
        else if (reg == 3) jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "NEG ");
        else if (reg == 4) jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "MUL ");
        else jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "GRP3 ");
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), reg16_name(rm));
    } else if (op == 0xE9 && off + 3U <= len) {
        int rel = (int)((unsigned int)b1 | ((unsigned int)b2 << 8));
        unsigned int tgt = (unsigned int)((long)(off + 3U) + (long)rel);
        ilen = 3U;
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "JMP ");
        jj_buf_hex16((char JJ_FAR *)mn, &mp, sizeof(mn), tgt);
    } else if ((op == 0xEB || op == 0xE2 || op == 0xE3 ||
               (op >= 0x70 && op <= 0x7F)) && off + 2U <= len) {
        unsigned int tgt = (unsigned int)((long)(off + 2U) + (long)(signed char)b1);
        ilen = 2U;
        if (op == 0xEB) jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "JMP ");
        else if (op == 0xE2) jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "LOOP ");
        else if (op == 0xE3) jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "JCXZ ");
        else {
            jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), jcc_name(op));
            jj_buf_putc((char JJ_FAR *)mn, &mp, sizeof(mn), ' ');
        }
        jj_buf_hex16((char JJ_FAR *)mn, &mp, sizeof(mn), tgt);
    } else {
        jj_buf_puts((char JJ_FAR *)mn, &mp, sizeof(mn), "DB ");
        jj_buf_hex8((char JJ_FAR *)mn, &mp, sizeof(mn), op);
    }

    /* Format: "XXXX: AA BB CC    MNEMONIC" */
    jj_buf_hex16(out_line, &op_pos, (unsigned int)out_max, off);
    jj_buf_puts(out_line, &op_pos, (unsigned int)out_max, ": ");
    for (k = 0U; k < 4U; k++) {
        if (k < ilen && off + k < len) {
            jj_buf_hex8(out_line, &op_pos, (unsigned int)out_max, code[off + k]);
            jj_buf_putc(out_line, &op_pos, (unsigned int)out_max, ' ');
        } else {
            jj_buf_puts(out_line, &op_pos, (unsigned int)out_max, "   ");
        }
    }
    jj_buf_putc(out_line, &op_pos, (unsigned int)out_max, ' ');
    jj_buf_puts(out_line, &op_pos, (unsigned int)out_max, mn);
    return ilen;
}

unsigned int jj_disasm_all(const JJ_CTX JJ_FAR *ctx,
                           char JJ_FAR *out_buf,
                           unsigned int out_cap)
{
    unsigned int off = 0U;
    unsigned int pos = 0U;
    char line[80];
    unsigned int ilen;
    unsigned int i;

    if (!ctx || !ctx->code_ptr || !out_buf || out_cap < 4U) return 0U;
    out_buf[0] = '\0';
    while (off < ctx->code_len && pos + 40U < out_cap) {
        ilen = jj_disasm_one(ctx->code_ptr, ctx->code_len, off,
                             (char JJ_FAR *)line, sizeof(line));
        if (ilen == 0U) break;
        i = 0U;
        while (line[i] != '\0' && pos + 3U < out_cap) {
            out_buf[pos++] = line[i++];
        }
        if (pos + 3U < out_cap) {
            out_buf[pos++] = '\r';
            out_buf[pos++] = '\n';
        }
        out_buf[pos] = '\0';
        off += ilen;
    }
    return pos;
}
