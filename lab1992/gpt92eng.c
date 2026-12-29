/*
 * gpt92eng.c - 100% offline 16-bit fixed-point Transformer inference engine.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Zero FPU, zero float/double, zero 64-bit integers, zero networking.
 *
 * All large buffers (weights, KV cache, activations, LUTs, tokenizer)
 * live in Win16 GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, ...) far
 * segments, each <= 65,536 bytes. DGROUP footprint stays tiny (< 8 KB).
 *
 * Links against genuine MASM 5.10A INT8 kernel (GPT92K.OBJ) on Win16,
 * or pure C fallback when compiled with -DGPT92_HOST for ASan/UBSan tests.
 */

#ifdef GPT92_HOST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#define G92_FAR
#define G92_HGLOBAL void *
#define G92_NULL_H  NULL
typedef int32_t        g92_i32;
typedef uint32_t       g92_u32;
typedef int16_t        g92_i16;
typedef uint16_t       g92_u16;
typedef signed char    g92_i8;
typedef unsigned char  g92_u8;
#else
#include <windows.h>
#include <string.h>
#define G92_FAR     far
#define G92_HGLOBAL HGLOBAL
#define G92_NULL_H  ((HGLOBAL)0)
typedef long           g92_i32;
typedef unsigned long  g92_u32;
typedef short          g92_i16;
typedef unsigned short g92_u16;
typedef signed char    g92_i8;
typedef unsigned char  g92_u8;
#endif

#include "gpt92fmt.h"
#include "gpt92k.h"
#include "gpt92eng.h"

#define G92_CHUNK_BYTES   16384U
#define G92_MAX_SEG_BYTES 65536UL
#define G92_MAX_ENC_WORK  256

typedef struct G92_BUF_S {
    G92_HGLOBAL h;
    void G92_FAR *ptr;
} G92_BUF;

typedef struct G92_MAT_S {
    G92_BUF scales;    /* g92_u32[rows] Q24 */
    G92_BUF data;      /* g92_i8[rows * cols] */
    unsigned int rows;
    unsigned int cols;
} G92_MAT;

typedef struct G92_NORM_S {
    G92_BUF gamma;     /* g92_i32[n] Q12 */
    unsigned int n;
} G92_NORM;

typedef struct G92_LAYER_S {
    G92_NORM rms_att;
    G92_MAT  wq;
    G92_MAT  wk;
    G92_MAT  wv;
    G92_MAT  wo;
    G92_NORM rms_ffn;
    G92_MAT  w1;
    G92_MAT  w2;
    G92_MAT  w3;
    G92_BUF  k_cache;  /* g92_i16[max_seq_len * dim] Q8 */
    G92_BUF  v_cache;  /* g92_i16[max_seq_len * dim] Q8 */
} G92_LAYER;

typedef struct G92_STATE_S {
    int loaded;
    int flags;
    int vocab;
    int dim;
    int n_layers;
    int n_heads;
    int head_dim;
    int hidden_dim;
    int max_seq_len;
    int quant_bits;
    int attn_scale_q12;
    int rope_entries;
    int silu_entries;
    int exp_entries;
    int n_merges;
    int bos_id;
    int eos_id;
    int max_tok_len;
    g92_u32 pool_bytes;
    g92_u32 total_params;
    g92_u32 weights_bytes;
    g92_u32 kv_bytes;

    int kv_pos;
    int attn_pos;
    unsigned long ms_last;
    unsigned long steps_total;
    unsigned long dot_calls;
    g92_u32 rng_state;

    /* LUTs */
    G92_BUF rope_cos;  /* g92_i16[rope_entries] Q14 */
    G92_BUF rope_sin;  /* g92_i16[rope_entries] Q14 */
    G92_BUF silu_lut;  /* g92_i32[silu_entries] Q15 */
    G92_BUF exp_lut;   /* g92_u16[exp_entries] Q15 */

    /* Weights */
    G92_MAT tok_emb;
    G92_LAYER layers[GPT92_MAX_LAYERS];
    G92_NORM rms_final;
    G92_MAT w_cls;

    /* Tokenizer */
    G92_BUF tok_merges;  /* GPT92_TOK_MERGE-like 6B raw entries */
    G92_BUF tok_entries; /* 4B raw entries */
    G92_BUF tok_pool;    /* raw bytes */
    G92_BUF tok_work;    /* g92_u16[G92_MAX_ENC_WORK] */
    G92_BUF tok_tmp;     /* g92_u16[G92_MAX_ENC_WORK] */

    /* Activations & scratch (all far memory) */
    G92_BUF h_act;     /* g92_i32[dim] */
    G92_BUF xn;        /* g92_i32[max(dim, hidden_dim)] */
    G92_BUF q_buf;     /* g92_i32[dim] */
    G92_BUF k_buf;     /* g92_i32[dim] */
    G92_BUF v_buf;     /* g92_i32[dim] */
    G92_BUF attn_out;  /* g92_i32[dim] */
    G92_BUF hb;        /* g92_i32[hidden_dim] */
    G92_BUF hb2;       /* g92_i32[hidden_dim] */
    G92_BUF xb;        /* g92_i32[dim] */
    G92_BUF xq;        /* g92_i8[max(dim, hidden_dim)] */
    G92_BUF dots;      /* g92_i32[max(vocab, hidden_dim, dim)] */
    G92_BUF q_q8;      /* g92_i16[dim] */
    G92_BUF scores;    /* g92_i32[max_seq_len] */
    G92_BUF probs;     /* g92_u16[max_seq_len] */
    G92_BUF logits;    /* g92_i32[vocab] */
    G92_BUF attn_u8;   /* g92_u8[n_layers * n_heads * max_seq_len] */

    /* Cached top-K from last step */
    int last_top_k;
    int last_top_ids[GPT92_MAX_TOPK];
    g92_i32 last_top_logits[GPT92_MAX_TOPK];

    /* Byte-to-token fast lookup (for encode) */
    g92_u16 byte_to_tok[256];

    char err[64];
} G92_STATE;

static G92_STATE g_s;

#ifdef GPT92_HOST
/* Host fallback for MASM 5.10A kernels */
long FAR PASCAL gpt92_dot_q8(signed char FAR *a, signed char FAR *b,
                             unsigned int n)
{
    unsigned int i;
    g92_i32 acc;
    acc = 0;
    for (i = 0; i < n; i++) {
        acc += (g92_i32)a[i] * (g92_i32)b[i];
    }
    return (long)acc;
}

void FAR PASCAL gpt92_matvec_q8(long FAR *out, signed char FAR *w,
                                signed char FAR *x, unsigned int rows,
                                unsigned int cols)
{
    unsigned int r;
    signed char FAR *row_ptr;
    row_ptr = w;
    for (r = 0; r < rows; r++) {
        out[r] = gpt92_dot_q8(row_ptr, x, cols);
        row_ptr += cols;
    }
}

void FAR PASCAL gpt92_matvec_q8_s(long FAR *out, signed char FAR *w,
                                  signed char FAR *x, unsigned int rows,
                                  unsigned int cols, unsigned int shift)
{
    unsigned int r;
    g92_i32 acc;
    signed char FAR *row_ptr;
    row_ptr = w;
    for (r = 0; r < rows; r++) {
        acc = (g92_i32)gpt92_dot_q8(row_ptr, x, cols);
        if (shift == 0U) {
            out[r] = (long)acc;
        } else if (shift >= 32U) {
            out[r] = (acc < 0) ? -1L : 0L;
        } else {
            g92_u32 rnd;
            g92_u32 u;
            rnd = ((g92_u32)1U) << (shift - 1U);
            u = (g92_u32)acc + rnd;
            if ((g92_i32)u < 0) {
                g92_u32 neg;
                neg = (g92_u32)(-(((g92_i32)u) + 1));
                out[r] = -(long)((neg >> shift) + 1U);
            } else {
                out[r] = (long)(u >> shift);
            }
        }
        row_ptr += cols;
    }
}
#endif

static void set_err(const char *msg)
{
    int i;
    i = 0;
    while (msg && msg[i] && i < 63) {
        g_s.err[i] = msg[i];
        i++;
    }
    g_s.err[i] = '\0';
}

static void zero_far(void G92_FAR *ptr, g92_u32 nbytes)
{
    g92_u8 G92_FAR *p;
    g92_u32 i;
    if (!ptr || nbytes == 0U) {
        return;
    }
    p = (g92_u8 G92_FAR *)ptr;
    for (i = 0; i < nbytes; i++) {
        p[i] = 0;
    }
}

static int buf_alloc(G92_BUF *b, g92_u32 nbytes)
{
    b->h = G92_NULL_H;
    b->ptr = (void G92_FAR *)0;
    if (nbytes == 0U || nbytes > G92_MAX_SEG_BYTES) {
        return 0;
    }
#ifdef GPT92_HOST
    b->h = calloc((size_t)nbytes, 1U);
    if (!b->h) {
        return 0;
    }
    b->ptr = b->h;
    return 1;
#else
    b->h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)nbytes);
    if (!b->h) {
        return 0;
    }
    b->ptr = GlobalLock(b->h);
    if (!b->ptr) {
        GlobalFree(b->h);
        b->h = G92_NULL_H;
        return 0;
    }
    return 1;
#endif
}

static void buf_free(G92_BUF *b)
{
#ifdef GPT92_HOST
    if (b->h) {
        free(b->h);
    }
#else
    if (b->h) {
        if (b->ptr) {
            GlobalUnlock(b->h);
        }
        GlobalFree(b->h);
    }
#endif
    b->h = G92_NULL_H;
    b->ptr = (void G92_FAR *)0;
}

static void mat_free(G92_MAT *m)
{
    buf_free(&m->scales);
    buf_free(&m->data);
    m->rows = 0U;
    m->cols = 0U;
}

static void norm_free(G92_NORM *nrm)
{
    buf_free(&nrm->gamma);
    nrm->n = 0U;
}

/* Portable little-endian decoding helpers */
static g92_u16 rd_u16(const g92_u8 G92_FAR *p)
{
    return (g92_u16)(((g92_u16)p[0]) | (((g92_u16)p[1]) << 8));
}

static g92_u32 rd_u32(const g92_u8 G92_FAR *p)
{
    return ((g92_u32)p[0]) |
           (((g92_u32)p[1]) << 8) |
           (((g92_u32)p[2]) << 16) |
           (((g92_u32)p[3]) << 24);
}

/* File I/O abstraction (FAR-pointer safe on Win16, stdio on host) */
#ifdef GPT92_HOST
typedef FILE *g92_file;
static g92_file f_open_rd(const char *path)
{
    return fopen(path, "rb");
}
static int f_ok(g92_file hf)
{
    return hf != NULL;
}
static void f_close(g92_file hf)
{
    if (hf) {
        fclose(hf);
    }
}
static int f_read_exact(g92_file hf, void G92_FAR *dst, g92_u32 nbytes)
{
    g92_u8 *p;
    g92_u32 rem;
    size_t chunk;
    size_t got;
    p = (g92_u8 *)dst;
    rem = nbytes;
    while (rem > 0U) {
        chunk = (rem > (g92_u32)G92_CHUNK_BYTES) ? G92_CHUNK_BYTES : (size_t)rem;
        got = fread(p, 1U, chunk, hf);
        if (got != chunk) {
            return 0;
        }
        rem -= (g92_u32)got;
        if (rem > 0U) {
            p += got;
        }
    }
    return 1;
}
static unsigned long g92_tick_ms(void)
{
    clock_t c;
    c = clock();
    if (c < 0) {
        return 0UL;
    }
    return (unsigned long)(((g92_u32)c * 1000UL) / (g92_u32)CLOCKS_PER_SEC);
}
#else
typedef int g92_file;
static g92_file f_open_rd(const char *path)
{
    return _lopen((LPSTR)path, OF_READ);
}
static int f_ok(g92_file hf)
{
    return hf != HFILE_ERROR;
}
static void f_close(g92_file hf)
{
    if (hf != HFILE_ERROR) {
        _lclose(hf);
    }
}
static int f_read_exact(g92_file hf, void G92_FAR *dst, g92_u32 nbytes)
{
    g92_u8 G92_FAR *p;
    g92_u32 rem;
    unsigned int chunk;
    unsigned int got;
    p = (g92_u8 G92_FAR *)dst;
    rem = nbytes;
    while (rem > 0U) {
        chunk = (rem > (g92_u32)G92_CHUNK_BYTES)
                ? G92_CHUNK_BYTES
                : (unsigned int)rem;
        got = _lread(hf, (LPSTR)p, (int)chunk);
        if (got == 0U || got == (unsigned int)HFILE_ERROR || got != chunk) {
            return 0;
        }
        rem -= (g92_u32)got;
        if (rem > 0U) {
            p += got;
        }
    }
    return 1;
}
static unsigned long g92_tick_ms(void)
{
    return (unsigned long)GetTickCount();
}
#endif

static int f_skip(g92_file hf, g92_u32 nbytes)
{
    g92_u8 tmp[64];
    g92_u32 rem;
    g92_u32 chunk;
    rem = nbytes;
    while (rem > 0U) {
        chunk = (rem > 64U) ? 64U : rem;
        if (!f_read_exact(hf, tmp, chunk)) {
            return 0;
        }
        rem -= chunk;
    }
    return 1;
}

static int read_u16_array(g92_file hf, G92_BUF *dst, unsigned int count)
{
    g92_u32 nbytes;
    g92_u8 G92_FAR *raw;
    g92_u16 G92_FAR *out;
    unsigned int i;
    nbytes = (g92_u32)count * 2U;
    if (!buf_alloc(dst, nbytes)) {
        return 0;
    }
    if (!f_read_exact(hf, dst->ptr, nbytes)) {
        return 0;
    }
    /* On little-endian targets (Win16 + x86/ARM64 host) in-place decode is clean */
    raw = (g92_u8 G92_FAR *)dst->ptr;
    out = (g92_u16 G92_FAR *)dst->ptr;
    for (i = 0; i < count; i++) {
        out[i] = rd_u16(raw + (i * 2U));
    }
    return 1;
}

static int read_i16_array(g92_file hf, G92_BUF *dst, unsigned int count)
{
    return read_u16_array(hf, dst, count);
}

static int read_u32_array(g92_file hf, G92_BUF *dst, unsigned int count)
{
    g92_u32 nbytes;
    g92_u8 G92_FAR *raw;
    g92_u32 G92_FAR *out;
    unsigned int i;
    nbytes = (g92_u32)count * 4U;
    if (!buf_alloc(dst, nbytes)) {
        return 0;
    }
    if (!f_read_exact(hf, dst->ptr, nbytes)) {
        return 0;
    }
    raw = (g92_u8 G92_FAR *)dst->ptr;
    out = (g92_u32 G92_FAR *)dst->ptr;
    for (i = 0; i < count; i++) {
        out[i] = rd_u32(raw + (i * 4U));
    }
    return 1;
}

static int read_i32_array(g92_file hf, G92_BUF *dst, unsigned int count)
{
    return read_u32_array(hf, dst, count);
}

static int load_norm(g92_file hf, G92_NORM *nrm, unsigned int n)
{
    nrm->n = n;
    return read_i32_array(hf, &nrm->gamma, n);
}

static int load_mat(g92_file hf, G92_MAT *m, unsigned int rows,
                    unsigned int cols)
{
    g92_u32 dbytes;
    dbytes = (g92_u32)rows * (g92_u32)cols;
    if (dbytes == 0U || dbytes > G92_MAX_SEG_BYTES) {
        return 0;
    }
    m->rows = rows;
    m->cols = cols;
    if (!read_u32_array(hf, &m->scales, rows)) {
        return 0;
    }
    if (!buf_alloc(&m->data, dbytes)) {
        return 0;
    }
    if (!f_read_exact(hf, m->data.ptr, dbytes)) {
        return 0;
    }
    return 1;
}

/* =====================================================================
 * Fixed-point arithmetic (100% 32-bit, zero 64-bit, zero FPU, zero UB)
 * ===================================================================== */

static g92_u32 abs_u32(g92_i32 v)
{
    if (v >= 0) {
        return (g92_u32)v;
    }
    return (g92_u32)(-(v + 1)) + (g92_u32)1U;
}

static g92_i32 asr32(g92_i32 v, int s)
{
    g92_u32 u;
    if (s <= 0) {
        return v;
    }
    if (s >= 31) {
        return (v < 0) ? -1 : 0;
    }
    if (v >= 0) {
        return (g92_i32)((g92_u32)v >> s);
    }
    u = (g92_u32)(-(v + 1));
    return -(g92_i32)((u >> s) + (g92_u32)1U);
}

static g92_u32 mul_u32_u32_shr(g92_u32 a, g92_u32 b, int sh)
{
    g92_u32 a0;
    g92_u32 a1;
    g92_u32 b0;
    g92_u32 b1;
    g92_u32 p00;
    g92_u32 p01;
    g92_u32 p10;
    g92_u32 p11;
    g92_u32 mid;
    g92_u32 lo;
    g92_u32 hi;
    g92_u32 rnd;
    g92_u32 lo2;

    a0 = a & (g92_u32)0xFFFFU;
    a1 = a >> 16;
    b0 = b & (g92_u32)0xFFFFU;
    b1 = b >> 16;

    p00 = a0 * b0;
    p01 = a0 * b1;
    p10 = a1 * b0;
    p11 = a1 * b1;

    mid = (p00 >> 16) + (p01 & (g92_u32)0xFFFFU) + (p10 & (g92_u32)0xFFFFU);
    lo = (p00 & (g92_u32)0xFFFFU) | ((mid & (g92_u32)0xFFFFU) << 16);
    hi = p11 + (p01 >> 16) + (p10 >> 16) + (mid >> 16);

    if (sh > 0 && sh <= 31) {
        rnd = ((g92_u32)1U) << (sh - 1);
        lo2 = lo + rnd;
        if (lo2 < lo) {
            hi += (g92_u32)1U;
        }
        lo = lo2;
        return (lo >> sh) | (hi << (32 - sh));
    }
    if (sh == 0) {
        return lo;
    }
    if (sh == 32) {
        lo2 = lo + (g92_u32)0x80000000UL;
        if (lo2 < lo) {
            hi += (g92_u32)1U;
        }
        return hi;
    }
    return 0U;
}

static g92_i32 mul_s32_u32_shr(g92_i32 a, g92_u32 b, int sh)
{
    g92_u32 mag;
    if (a == 0 || b == 0U) {
        return 0;
    }
    mag = mul_u32_u32_shr(abs_u32(a), b, sh);
    if (a < 0) {
        if (mag == (g92_u32)0x80000000UL) {
            return (g92_i32)0x80000000UL;
        }
        return -(g92_i32)mag;
    }
    return (g92_i32)mag;
}

static g92_i32 mul_s32_s32_shr(g92_i32 a, g92_i32 b, int sh)
{
    int neg;
    g92_u32 mag;
    if (a == 0 || b == 0) {
        return 0;
    }
    neg = ((a < 0) != (b < 0));
    mag = mul_u32_u32_shr(abs_u32(a), abs_u32(b), sh);
    if (neg) {
        if (mag == (g92_u32)0x80000000UL) {
            return (g92_i32)0x80000000UL;
        }
        return -(g92_i32)mag;
    }
    return (g92_i32)mag;
}

static g92_u32 isqrt32(g92_u32 n)
{
    g92_u32 op;
    g92_u32 res;
    g92_u32 one;
    op = n;
    res = 0U;
    one = ((g92_u32)1U) << 30;
    while (one > op) {
        one >>= 2;
    }
    while (one != 0U) {
        if (op >= res + one) {
            op -= res + one;
            res = (res >> 1) + one;
        } else {
            res >>= 1;
        }
        one >>= 2;
    }
    return res;
}

static g92_i32 clamp_i32(g92_i32 v, g92_i32 lo, g92_i32 hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

/* Dynamic symmetric INT8 activation quantization (Q12 -> INT8 + Q24 scale) */
static g92_u32 quant_q8(const g92_i32 G92_FAR *src, g92_i8 G92_FAR *dst,
                        unsigned int n)
{
    unsigned int i;
    g92_u32 max_abs;
    g92_u32 scale_q24;
    g92_u32 half_m;
    g92_u32 scaled_m;
    g92_i32 v;
    g92_u32 av;
    g92_u32 q;
    g92_i32 sq;
    int sh;

    max_abs = 0U;
    for (i = 0; i < n; i++) {
        av = abs_u32(src[i]);
        if (av > max_abs) {
            max_abs = av;
        }
    }
    if (max_abs == 0U) {
        for (i = 0; i < n; i++) {
            dst[i] = 0;
        }
        return 0U;
    }

    if (max_abs <= (g92_u32)0x000FFFFFUL) {
        scale_q24 = (max_abs << 12) / (g92_u32)127U;
    } else {
        scale_q24 = ((max_abs / (g92_u32)127U) << 12) +
                    (((max_abs % (g92_u32)127U) << 12) / (g92_u32)127U);
    }
    if (scale_q24 == 0U) {
        scale_q24 = 1U;
    }

    sh = 0;
    scaled_m = max_abs;
    while (scaled_m > (g92_u32)16777215UL) {
        scaled_m >>= 1;
        sh++;
    }
    half_m = scaled_m >> 1;

    for (i = 0; i < n; i++) {
        v = src[i];
        av = abs_u32(v) >> sh;
        q = (av * (g92_u32)127U + half_m) / scaled_m;
        if (q > 127U) {
            q = 127U;
        }
        sq = (v < 0) ? -(g92_i32)q : (g92_i32)q;
        dst[i] = (g92_i8)sq;
    }

    return scale_q24;
}

/* Linear layer y_q12 = W * x_q12 using INT8 matvec kernel (MASM 5.10 on Win16) */
static void linear_q12(g92_i32 G92_FAR *out, const G92_MAT *w,
                       const g92_i32 G92_FAR *x)
{
    g92_i8 G92_FAR *xq;
    long G92_FAR *dots;
    g92_u32 G92_FAR *scales;
    g92_u32 x_scale;
    unsigned int r;
    g92_i32 t;

    xq = (g92_i8 G92_FAR *)g_s.xq.ptr;
    dots = (long G92_FAR *)g_s.dots.ptr;
    scales = (g92_u32 G92_FAR *)w->scales.ptr;

    x_scale = quant_q8(x, xq, w->cols);
    if (x_scale == 0U) {
        for (r = 0; r < w->rows; r++) {
            out[r] = 0;
        }
        return;
    }

    gpt92_matvec_q8((long G92_FAR *)dots,
                    (signed char G92_FAR *)w->data.ptr,
                    (signed char G92_FAR *)xq,
                    w->rows, w->cols);
    g_s.dot_calls += 1UL;

    for (r = 0; r < w->rows; r++) {
        t = mul_s32_u32_shr((g92_i32)dots[r], scales[r], 12);
        out[r] = mul_s32_u32_shr(t, x_scale, 24);
    }
}

/* RMSNorm (Q12 -> Q12) */
static void rmsnorm_q12(g92_i32 G92_FAR *out, const g92_i32 G92_FAR *src,
                        const G92_NORM *nrm)
{
    unsigned int i;
    unsigned int n;
    g92_i32 G92_FAR *gamma;
    g92_u32 max_abs;
    g92_u32 av;
    g92_u32 ss;
    g92_u32 ms;
    g92_u32 rms_q12;
    g92_u32 inv_rms_q16;
    g92_i32 v;
    g92_i32 norm_q12;
    int s;

    n = nrm->n;
    gamma = (g92_i32 G92_FAR *)nrm->gamma.ptr;

    max_abs = 0U;
    for (i = 0; i < n; i++) {
        av = abs_u32(src[i]);
        if (av > max_abs) {
            max_abs = av;
        }
    }

    s = 0;
    while ((max_abs >> s) > 2048U) {
        s++;
    }

    ss = 0U;
    for (i = 0; i < n; i++) {
        v = asr32(src[i], s);
        av = abs_u32(v);
        ss += av * av;
    }

    ms = ss / (g92_u32)n;
    rms_q12 = isqrt32(ms) << s;
    if (rms_q12 == 0U) {
        rms_q12 = 1U;
    }
    inv_rms_q16 = (g92_u32)268435456UL / rms_q12;

    for (i = 0; i < n; i++) {
        norm_q12 = mul_s32_u32_shr(src[i], inv_rms_q16, 16);
        out[i] = mul_s32_s32_shr(norm_q12, gamma[i], 12);
    }
}

/* Exp LUT lookup: exp(-neg_d / 4096) in Q15 (0..32768) */
static g92_u32 exp_lut_q15(g92_i32 neg_d)
{
    g92_u16 G92_FAR *lut;
    int idx;
    g92_i32 frac;
    g92_i32 e0;
    g92_i32 e1;
    g92_i32 e;

    if (neg_d <= 0) {
        return (g92_u32)32768U;
    }
    if (neg_d >= (g92_i32)32768L) {
        return 0U;
    }
    lut = (g92_u16 G92_FAR *)g_s.exp_lut.ptr;
    idx = (int)(neg_d >> 7);
    frac = neg_d & (g92_i32)127L;
    if (idx >= g_s.exp_entries - 1) {
        return (g92_u32)lut[g_s.exp_entries - 1];
    }
    e0 = (g92_i32)lut[idx];
    e1 = (g92_i32)lut[idx + 1];
    e = e0 + asr32((e1 - e0) * frac, 7);
    if (e < 0) {
        return 0U;
    }
    if (e > 32768) {
        return 32768U;
    }
    return (g92_u32)e;
}

/* SiLU LUT lookup: SiLU(x_q12) -> Q12 */
static g92_i32 silu_q12(g92_i32 x_q12)
{
    g92_i32 G92_FAR *lut;
    g92_i32 u;
    int idx;
    g92_i32 frac;
    g92_i32 s15;

    if (x_q12 >= (g92_i32)32768L) {
        return x_q12;
    }
    if (x_q12 <= -(g92_i32)32768L) {
        return 0;
    }
    lut = (g92_i32 G92_FAR *)g_s.silu_lut.ptr;
    u = x_q12 + (g92_i32)32768L;
    idx = (int)(u >> 8);
    frac = u & (g92_i32)255L;
    if (idx >= g_s.silu_entries - 1) {
        s15 = lut[g_s.silu_entries - 1];
    } else {
        s15 = lut[idx] + asr32((lut[idx + 1] - lut[idx]) * frac, 8);
    }
    return asr32(s15, 3);
}

/* Apply interleaved RoPE rotation to q or k vector in place */
static void apply_rope(g92_i32 G92_FAR *vec, int pos)
{
    g92_i16 G92_FAR *rcos;
    g92_i16 G92_FAR *rsin;
    int half_hd;
    int base_lut;
    int h;
    int j;
    int hbase;
    g92_i32 c;
    g92_i32 s;
    g92_i32 v0;
    g92_i32 v1;

    half_hd = g_s.head_dim / 2;
    base_lut = pos * half_hd;
    rcos = (g92_i16 G92_FAR *)g_s.rope_cos.ptr;
    rsin = (g92_i16 G92_FAR *)g_s.rope_sin.ptr;

    for (h = 0; h < g_s.n_heads; h++) {
        hbase = h * g_s.head_dim;
        for (j = 0; j < half_hd; j++) {
            c = (g92_i32)rcos[base_lut + j];
            s = (g92_i32)rsin[base_lut + j];
            v0 = vec[hbase + 2 * j];
            v1 = vec[hbase + 2 * j + 1];
            vec[hbase + 2 * j]     = mul_s32_s32_shr(v0, c, 14) -
                                     mul_s32_s32_shr(v1, s, 14);
            vec[hbase + 2 * j + 1] = mul_s32_s32_shr(v0, s, 14) +
                                     mul_s32_s32_shr(v1, c, 14);
        }
    }
}

/* Simple deterministic xorshift32 PRNG */
static g92_u32 rng_next(void)
{
    g92_u32 x;
    x = g_s.rng_state;
    if (x == 0U) {
        x = (g92_u32)0x9E3779B9UL;
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_s.rng_state = x;
    return x;
}

/* =====================================================================
 * Public API
 * ===================================================================== */

void gpt92_free(void)
{
    int l;
    buf_free(&g_s.rope_cos);
    buf_free(&g_s.rope_sin);
    buf_free(&g_s.silu_lut);
    buf_free(&g_s.exp_lut);

    mat_free(&g_s.tok_emb);
    for (l = 0; l < GPT92_MAX_LAYERS; l++) {
        norm_free(&g_s.layers[l].rms_att);
        mat_free(&g_s.layers[l].wq);
        mat_free(&g_s.layers[l].wk);
        mat_free(&g_s.layers[l].wv);
        mat_free(&g_s.layers[l].wo);
        norm_free(&g_s.layers[l].rms_ffn);
        mat_free(&g_s.layers[l].w1);
        mat_free(&g_s.layers[l].w2);
        mat_free(&g_s.layers[l].w3);
        buf_free(&g_s.layers[l].k_cache);
        buf_free(&g_s.layers[l].v_cache);
    }
    norm_free(&g_s.rms_final);
    mat_free(&g_s.w_cls);

    buf_free(&g_s.tok_merges);
    buf_free(&g_s.tok_entries);
    buf_free(&g_s.tok_pool);
    buf_free(&g_s.tok_work);
    buf_free(&g_s.tok_tmp);

    buf_free(&g_s.h_act);
    buf_free(&g_s.xn);
    buf_free(&g_s.q_buf);
    buf_free(&g_s.k_buf);
    buf_free(&g_s.v_buf);
    buf_free(&g_s.attn_out);
    buf_free(&g_s.hb);
    buf_free(&g_s.hb2);
    buf_free(&g_s.xb);
    buf_free(&g_s.xq);
    buf_free(&g_s.dots);
    buf_free(&g_s.q_q8);
    buf_free(&g_s.scores);
    buf_free(&g_s.probs);
    buf_free(&g_s.logits);
    buf_free(&g_s.attn_u8);

    memset(&g_s, 0, sizeof(g_s));
    g_s.rng_state = (g92_u32)0x19920406UL;
}

static int load_mod_file(const char *path)
{
    g92_file hf;
    g92_u8 hdr[64];
    g92_u32 lut_off;
    g92_u32 weights_off;
    g92_u32 lut_bytes;
    g92_u32 cur_off;
    int l;
    int max_dim;
    int max_out;
    g92_u32 kv_per_layer;

    hf = f_open_rd(path);
    if (!f_ok(hf)) {
        set_err("Cannot open GPT92.MOD");
        return 0;
    }

    if (!f_read_exact(hf, hdr, 64U)) {
        f_close(hf);
        set_err("MOD header read failed");
        return 0;
    }

    if (hdr[0] != 'G' || hdr[1] != '9' || hdr[2] != '2' || hdr[3] != 'M') {
        f_close(hf);
        set_err("Bad MOD magic");
        return 0;
    }
    if (rd_u16(hdr + 4) != GPT92_MOD_VERSION) {
        f_close(hf);
        set_err("Unsupported MOD version");
        return 0;
    }

    g_s.flags          = (int)rd_u16(hdr + 6);
    g_s.vocab          = (int)rd_u16(hdr + 8);
    g_s.dim            = (int)rd_u16(hdr + 10);
    g_s.n_layers       = (int)rd_u16(hdr + 12);
    g_s.n_heads        = (int)rd_u16(hdr + 14);
    g_s.head_dim       = (int)rd_u16(hdr + 16);
    g_s.hidden_dim     = (int)rd_u16(hdr + 18);
    g_s.max_seq_len    = (int)rd_u16(hdr + 20);
    g_s.quant_bits     = (int)rd_u16(hdr + 22);
    g_s.attn_scale_q12 = (int)rd_u16(hdr + 28);
    g_s.rope_entries   = (int)rd_u16(hdr + 30);
    g_s.silu_entries   = (int)rd_u16(hdr + 32);
    g_s.exp_entries    = (int)rd_u16(hdr + 34);
    g_s.total_params   = rd_u32(hdr + 36);
    g_s.weights_bytes  = rd_u32(hdr + 40);
    lut_off            = rd_u32(hdr + 44);
    weights_off        = rd_u32(hdr + 48);

    if (g_s.vocab <= 0 || g_s.vocab > GPT92_MAX_VOCAB ||
        g_s.dim <= 0 || g_s.dim > GPT92_MAX_DIM ||
        g_s.n_layers <= 0 || g_s.n_layers > GPT92_MAX_LAYERS ||
        g_s.n_heads <= 0 || g_s.n_heads > GPT92_MAX_HEADS ||
        g_s.head_dim <= 0 || g_s.head_dim * g_s.n_heads != g_s.dim ||
        (g_s.head_dim & 1) != 0 ||
        g_s.hidden_dim <= 0 || g_s.hidden_dim > GPT92_MAX_HIDDEN ||
        g_s.max_seq_len <= 0 || g_s.max_seq_len > GPT92_MAX_SEQ_LEN ||
        g_s.quant_bits != 8 ||
        g_s.rope_entries != g_s.max_seq_len * (g_s.head_dim / 2) ||
        g_s.silu_entries != GPT92_SILU_ENTRIES ||
        g_s.exp_entries != GPT92_EXP_ENTRIES) {
        f_close(hf);
        set_err("Invalid MOD dimensions");
        return 0;
    }

    if (lut_off < 64U) {
        f_close(hf);
        set_err("Invalid MOD lut_offset");
        return 0;
    }
    if (lut_off > 64U && !f_skip(hf, lut_off - 64U)) {
        f_close(hf);
        set_err("MOD LUT seek failed");
        return 0;
    }

    if (!read_i16_array(hf, &g_s.rope_cos, (unsigned int)g_s.rope_entries) ||
        !read_i16_array(hf, &g_s.rope_sin, (unsigned int)g_s.rope_entries) ||
        !read_i32_array(hf, &g_s.silu_lut, (unsigned int)g_s.silu_entries) ||
        !read_u16_array(hf, &g_s.exp_lut,  (unsigned int)g_s.exp_entries)) {
        f_close(hf);
        set_err("MOD LUT load failed");
        return 0;
    }

    lut_bytes = (g92_u32)g_s.rope_entries * 4U +
                (g92_u32)g_s.silu_entries * 4U +
                (g92_u32)g_s.exp_entries * 2U;
    cur_off = lut_off + lut_bytes;
    if (weights_off < cur_off) {
        f_close(hf);
        set_err("Invalid MOD weights_offset");
        return 0;
    }
    if (weights_off > cur_off && !f_skip(hf, weights_off - cur_off)) {
        f_close(hf);
        set_err("MOD weights seek failed");
        return 0;
    }

    if (!load_mat(hf, &g_s.tok_emb, (unsigned int)g_s.vocab,
                  (unsigned int)g_s.dim)) {
        f_close(hf);
        set_err("MOD tok_emb load failed");
        return 0;
    }

    kv_per_layer = (g92_u32)g_s.max_seq_len * (g92_u32)g_s.dim * 2U;
    g_s.kv_bytes = 0U;

    for (l = 0; l < g_s.n_layers; l++) {
        G92_LAYER *ly;
        ly = &g_s.layers[l];
        if (!load_norm(hf, &ly->rms_att, (unsigned int)g_s.dim) ||
            !load_mat(hf, &ly->wq, (unsigned int)g_s.dim, (unsigned int)g_s.dim) ||
            !load_mat(hf, &ly->wk, (unsigned int)g_s.dim, (unsigned int)g_s.dim) ||
            !load_mat(hf, &ly->wv, (unsigned int)g_s.dim, (unsigned int)g_s.dim) ||
            !load_mat(hf, &ly->wo, (unsigned int)g_s.dim, (unsigned int)g_s.dim) ||
            !load_norm(hf, &ly->rms_ffn, (unsigned int)g_s.dim) ||
            !load_mat(hf, &ly->w1, (unsigned int)g_s.hidden_dim, (unsigned int)g_s.dim) ||
            !load_mat(hf, &ly->w2, (unsigned int)g_s.dim, (unsigned int)g_s.hidden_dim) ||
            !load_mat(hf, &ly->w3, (unsigned int)g_s.hidden_dim, (unsigned int)g_s.dim)) {
            f_close(hf);
            set_err("MOD layer load failed");
            return 0;
        }
        if (!buf_alloc(&ly->k_cache, kv_per_layer) ||
            !buf_alloc(&ly->v_cache, kv_per_layer)) {
            f_close(hf);
            set_err("KV cache alloc failed");
            return 0;
        }
        g_s.kv_bytes += kv_per_layer * 2U;
    }

    if (!load_norm(hf, &g_s.rms_final, (unsigned int)g_s.dim)) {
        f_close(hf);
        set_err("MOD rms_final load failed");
        return 0;
    }

    if (g_s.flags & GPT92_FLAG_UNTIED_CLS) {
        if (!load_mat(hf, &g_s.w_cls, (unsigned int)g_s.vocab,
                      (unsigned int)g_s.dim)) {
            f_close(hf);
            set_err("MOD w_cls load failed");
            return 0;
        }
    }

    f_close(hf);

    /* Allocate activation & scratch far segments */
    max_dim = (g_s.dim > g_s.hidden_dim) ? g_s.dim : g_s.hidden_dim;
    max_out = (g_s.vocab > max_dim) ? g_s.vocab : max_dim;

    if (!buf_alloc(&g_s.h_act,    (g92_u32)g_s.dim * 4U) ||
        !buf_alloc(&g_s.xn,       (g92_u32)max_dim * 4U) ||
        !buf_alloc(&g_s.q_buf,    (g92_u32)g_s.dim * 4U) ||
        !buf_alloc(&g_s.k_buf,    (g92_u32)g_s.dim * 4U) ||
        !buf_alloc(&g_s.v_buf,    (g92_u32)g_s.dim * 4U) ||
        !buf_alloc(&g_s.attn_out, (g92_u32)g_s.dim * 4U) ||
        !buf_alloc(&g_s.hb,       (g92_u32)g_s.hidden_dim * 4U) ||
        !buf_alloc(&g_s.hb2,      (g92_u32)g_s.hidden_dim * 4U) ||
        !buf_alloc(&g_s.xb,       (g92_u32)g_s.dim * 4U) ||
        !buf_alloc(&g_s.xq,       (g92_u32)max_dim) ||
        !buf_alloc(&g_s.dots,     (g92_u32)max_out * (g92_u32)sizeof(long)) ||
        !buf_alloc(&g_s.q_q8,     (g92_u32)g_s.dim * 2U) ||
        !buf_alloc(&g_s.scores,   (g92_u32)g_s.max_seq_len * 4U) ||
        !buf_alloc(&g_s.probs,    (g92_u32)g_s.max_seq_len * 2U) ||
        !buf_alloc(&g_s.logits,   (g92_u32)g_s.vocab * 4U) ||
        !buf_alloc(&g_s.attn_u8,  (g92_u32)g_s.n_layers *
                                  (g92_u32)g_s.n_heads *
                                  (g92_u32)g_s.max_seq_len)) {
        set_err("Activation alloc failed");
        return 0;
    }

    return 1;
}

static int load_tok_file(const char *path)
{
    g92_file hf;
    g92_u8 hdr[24];
    int tok_vocab;
    g92_u32 merges_bytes;
    g92_u32 entries_bytes;
    g92_u8 G92_FAR *entries_raw;
    g92_u8 G92_FAR *pool;
    int i;
    int off;
    int len;

    hf = f_open_rd(path);
    if (!f_ok(hf)) {
        set_err("Cannot open GPT92.TOK");
        return 0;
    }
    if (!f_read_exact(hf, hdr, 24U)) {
        f_close(hf);
        set_err("TOK header read failed");
        return 0;
    }
    if (hdr[0] != 'G' || hdr[1] != '9' || hdr[2] != '2' || hdr[3] != 'T') {
        f_close(hf);
        set_err("Bad TOK magic");
        return 0;
    }
    if (rd_u16(hdr + 4) != GPT92_TOK_VERSION) {
        f_close(hf);
        set_err("Unsupported TOK version");
        return 0;
    }

    tok_vocab       = (int)rd_u16(hdr + 6);
    g_s.n_merges    = (int)rd_u16(hdr + 8);
    g_s.bos_id      = (int)rd_u16(hdr + 10);
    g_s.eos_id      = (int)rd_u16(hdr + 12);
    g_s.max_tok_len = (int)rd_u16(hdr + 14);
    g_s.pool_bytes  = rd_u32(hdr + 16);

    if (tok_vocab != g_s.vocab || g_s.n_merges < 0 ||
        g_s.pool_bytes == 0U || g_s.pool_bytes > G92_MAX_SEG_BYTES) {
        f_close(hf);
        set_err("TOK mismatch or too large");
        return 0;
    }

    merges_bytes = (g92_u32)g_s.n_merges * 6U;
    entries_bytes = (g92_u32)tok_vocab * 4U;

    if (merges_bytes > 0U) {
        if (!buf_alloc(&g_s.tok_merges, merges_bytes) ||
            !f_read_exact(hf, g_s.tok_merges.ptr, merges_bytes)) {
            f_close(hf);
            set_err("TOK merges load failed");
            return 0;
        }
    }
    if (!buf_alloc(&g_s.tok_entries, entries_bytes) ||
        !f_read_exact(hf, g_s.tok_entries.ptr, entries_bytes)) {
        f_close(hf);
        set_err("TOK entries load failed");
        return 0;
    }
    if (!buf_alloc(&g_s.tok_pool, g_s.pool_bytes) ||
        !f_read_exact(hf, g_s.tok_pool.ptr, g_s.pool_bytes)) {
        f_close(hf);
        set_err("TOK pool load failed");
        return 0;
    }
    if (!buf_alloc(&g_s.tok_work, (g92_u32)G92_MAX_ENC_WORK * 2U) ||
        !buf_alloc(&g_s.tok_tmp,  (g92_u32)G92_MAX_ENC_WORK * 2U)) {
        f_close(hf);
        set_err("TOK work alloc failed");
        return 0;
    }

    f_close(hf);

    /* Build fast single-byte lookup table */
    for (i = 0; i < 256; i++) {
        g_s.byte_to_tok[i] = (g92_u16)i;
    }
    entries_raw = (g92_u8 G92_FAR *)g_s.tok_entries.ptr;
    pool = (g92_u8 G92_FAR *)g_s.tok_pool.ptr;
    for (i = 0; i < tok_vocab; i++) {
        off = (int)rd_u16(entries_raw + (i * 4));
        len = (int)rd_u16(entries_raw + (i * 4) + 2);
        if ((g92_u32)off + (g92_u32)len > g_s.pool_bytes) {
            set_err("TOK entry out of bounds");
            return 0;
        }
        if (len == 1) {
            g_s.byte_to_tok[pool[off]] = (g92_u16)i;
        }
    }

    return 1;
}

int gpt92_load(const char *mod_path, const char *tok_path)
{
    gpt92_free();
    if (!mod_path || !tok_path) {
        set_err("NULL path");
        return GPT92_ERR;
    }
    if (!load_mod_file(mod_path)) {
        char saved[64];
        strcpy(saved, g_s.err);
        gpt92_free();
        set_err(saved);
        return GPT92_ERR;
    }
    if (!load_tok_file(tok_path)) {
        char saved[64];
        strcpy(saved, g_s.err);
        gpt92_free();
        set_err(saved);
        return GPT92_ERR;
    }
    g_s.loaded = 1;
    g_s.err[0] = '\0';
    gpt92_reset();
    return GPT92_OK;
}

void gpt92_reset(void)
{
    int l;
    g92_u32 kv_per_layer;
    if (!g_s.loaded) {
        return;
    }
    kv_per_layer = (g92_u32)g_s.max_seq_len * (g92_u32)g_s.dim * 2U;
    for (l = 0; l < g_s.n_layers; l++) {
        zero_far(g_s.layers[l].k_cache.ptr, kv_per_layer);
        zero_far(g_s.layers[l].v_cache.ptr, kv_per_layer);
    }
    zero_far(g_s.attn_u8.ptr,
             (g92_u32)g_s.n_layers * (g92_u32)g_s.n_heads *
             (g92_u32)g_s.max_seq_len);
    g_s.kv_pos = 0;
    g_s.attn_pos = 0;
    g_s.ms_last = 0UL;
    g_s.steps_total = 0UL;
    g_s.dot_calls = 0UL;
    g_s.last_top_k = 0;
}

int gpt92_encode(const char *text, int *out_ids, int max_ids)
{
    g92_u16 G92_FAR *seq;
    g92_u16 G92_FAR *tmp;
    g92_u8 G92_FAR *merges;
    int len;
    int i;
    int m;
    int out_len;
    int changed;
    g92_u16 a;
    g92_u16 b;
    g92_u16 new_id;
    int copy_n;

    if (!g_s.loaded || !text || !out_ids || max_ids <= 0) {
        return 0;
    }

    seq = (g92_u16 G92_FAR *)g_s.tok_work.ptr;
    tmp = (g92_u16 G92_FAR *)g_s.tok_tmp.ptr;
    merges = (g92_u8 G92_FAR *)g_s.tok_merges.ptr;

    len = 0;
    for (i = 0; text[i] != '\0' && len < G92_MAX_ENC_WORK; i++) {
        seq[len++] = g_s.byte_to_tok[(unsigned char)text[i]];
    }

    /* Apply BPE merges: repeat smallest matching merge index m in [0..n_merges-1] */
    for (;;) {
        int found;
        found = 0;
        if (len < 2) {
            break;
        }
        for (m = 0; m < g_s.n_merges; m++) {
            a = rd_u16(merges + (m * 6));
            b = rd_u16(merges + (m * 6) + 2);
            new_id = rd_u16(merges + (m * 6) + 4);
            changed = 0;
            out_len = 0;
            i = 0;
            while (i < len) {
                if (i + 1 < len && seq[i] == a && seq[i + 1] == b) {
                    tmp[out_len++] = new_id;
                    i += 2;
                    changed = 1;
                } else {
                    tmp[out_len++] = seq[i];
                    i += 1;
                }
            }
            if (changed) {
                for (i = 0; i < out_len; i++) {
                    seq[i] = tmp[i];
                }
                len = out_len;
                found = 1;
                break;
            }
        }
        if (!found) {
            break;
        }
    }

    copy_n = (len < max_ids) ? len : max_ids;
    for (i = 0; i < copy_n; i++) {
        out_ids[i] = (int)seq[i];
    }
    return copy_n;
}

int gpt92_decode_tok(int tok_id, char *out_buf, int buf_sz)
{
    g92_u8 G92_FAR *entries_raw;
    g92_u8 G92_FAR *pool;
    int off;
    int len;
    int copy_n;
    int i;

    if (!out_buf || buf_sz <= 0) {
        return 0;
    }
    out_buf[0] = '\0';
    if (!g_s.loaded || tok_id < 0 || tok_id >= g_s.vocab) {
        return 0;
    }
    entries_raw = (g92_u8 G92_FAR *)g_s.tok_entries.ptr;
    pool = (g92_u8 G92_FAR *)g_s.tok_pool.ptr;
    off = (int)rd_u16(entries_raw + (tok_id * 4));
    len = (int)rd_u16(entries_raw + (tok_id * 4) + 2);
    copy_n = (len < buf_sz - 1) ? len : (buf_sz - 1);
    for (i = 0; i < copy_n; i++) {
        out_buf[i] = (char)pool[off + i];
    }
    out_buf[copy_n] = '\0';
    return copy_n;
}

static void forward_token(int tok_id, int pos)
{
    g92_i32 G92_FAR *h;
    g92_i32 G92_FAR *xn;
    g92_i32 G92_FAR *q;
    g92_i32 G92_FAR *k;
    g92_i32 G92_FAR *v;
    g92_i32 G92_FAR *attn_out;
    g92_i32 G92_FAR *hb;
    g92_i32 G92_FAR *hb2;
    g92_i32 G92_FAR *xb;
    g92_i16 G92_FAR *q_q8;
    g92_i32 G92_FAR *scores;
    g92_u16 G92_FAR *probs;
    g92_u8 G92_FAR *attn_u8;
    g92_i8 G92_FAR *emb_data;
    g92_u32 G92_FAR *emb_scales;
    g92_u32 escale;
    unsigned int row_off;
    int i;
    int l;
    int hd;
    int hh;
    int t;
    int d;
    int hbase;
    int kv_off;
    g92_i32 max_score;
    g92_u32 sum_e;
    g92_u32 e;
    g92_u32 p_val;
    g92_i32 acc;
    g92_i32 dot_q16;
    g92_i32 s_q12;
    g92_i32 G92_FAR *logits;
    const G92_MAT *cls_mat;

    h        = (g92_i32 G92_FAR *)g_s.h_act.ptr;
    xn       = (g92_i32 G92_FAR *)g_s.xn.ptr;
    q        = (g92_i32 G92_FAR *)g_s.q_buf.ptr;
    k        = (g92_i32 G92_FAR *)g_s.k_buf.ptr;
    v        = (g92_i32 G92_FAR *)g_s.v_buf.ptr;
    attn_out = (g92_i32 G92_FAR *)g_s.attn_out.ptr;
    hb       = (g92_i32 G92_FAR *)g_s.hb.ptr;
    hb2      = (g92_i32 G92_FAR *)g_s.hb2.ptr;
    xb       = (g92_i32 G92_FAR *)g_s.xb.ptr;
    q_q8     = (g92_i16 G92_FAR *)g_s.q_q8.ptr;
    scores   = (g92_i32 G92_FAR *)g_s.scores.ptr;
    probs    = (g92_u16 G92_FAR *)g_s.probs.ptr;
    attn_u8  = (g92_u8 G92_FAR *)g_s.attn_u8.ptr;
    logits   = (g92_i32 G92_FAR *)g_s.logits.ptr;

    /* 1. Embedding lookup -> Q12 */
    emb_data = (g92_i8 G92_FAR *)g_s.tok_emb.data.ptr;
    emb_scales = (g92_u32 G92_FAR *)g_s.tok_emb.scales.ptr;
    escale = emb_scales[tok_id];
    row_off = (unsigned int)tok_id * (unsigned int)g_s.dim;
    for (i = 0; i < g_s.dim; i++) {
        h[i] = mul_s32_u32_shr((g92_i32)emb_data[row_off + (unsigned int)i],
                               escale, 12);
    }

    hd = g_s.head_dim;

    /* 2. Transformer layers */
    for (l = 0; l < g_s.n_layers; l++) {
        G92_LAYER *ly;
        g92_i16 G92_FAR *k_cache;
        g92_i16 G92_FAR *v_cache;
        int attn_base;

        ly = &g_s.layers[l];
        k_cache = (g92_i16 G92_FAR *)ly->k_cache.ptr;
        v_cache = (g92_i16 G92_FAR *)ly->v_cache.ptr;

        /* Pre-attention RMSNorm */
        rmsnorm_q12(xn, h, &ly->rms_att);

        /* Q, K, V projections */
        linear_q12(q, &ly->wq, xn);
        linear_q12(k, &ly->wk, xn);
        linear_q12(v, &ly->wv, xn);

        /* RoPE on Q and K */
        apply_rope(q, pos);
        apply_rope(k, pos);

        /* Store K, V in Q8 KV cache; quantize Q to Q8 */
        kv_off = pos * g_s.dim;
        for (i = 0; i < g_s.dim; i++) {
            q_q8[i] = (g92_i16)clamp_i32(asr32(q[i], 4), -32767, 32767);
            k_cache[kv_off + i] = (g92_i16)clamp_i32(asr32(k[i], 4), -32767, 32767);
            v_cache[kv_off + i] = (g92_i16)clamp_i32(asr32(v[i], 4), -32767, 32767);
        }

        /* Multi-head causal self-attention */
        for (hh = 0; hh < g_s.n_heads; hh++) {
            hbase = hh * hd;
            max_score = (g92_i32)(-2147483647L - 1L);

            for (t = 0; t <= pos; t++) {
                int kbase;
                kbase = t * g_s.dim + hbase;
                dot_q16 = 0;
                for (d = 0; d < hd; d++) {
                    dot_q16 += (g92_i32)q_q8[hbase + d] *
                               (g92_i32)k_cache[kbase + d];
                }
                s_q12 = mul_s32_u32_shr(dot_q16,
                                        (g92_u32)g_s.attn_scale_q12, 16);
                scores[t] = s_q12;
                if (s_q12 > max_score) {
                    max_score = s_q12;
                }
            }

            /* Softmax using exp_lut */
            sum_e = 0U;
            for (t = 0; t <= pos; t++) {
                e = exp_lut_q15(max_score - scores[t]);
                scores[t] = (g92_i32)e;
                sum_e += e;
            }

            attn_base = (l * g_s.n_heads + hh) * g_s.max_seq_len;
            for (t = 0; t <= pos; t++) {
                if (sum_e == 0U) {
                    p_val = (g92_u32)32768U / (g92_u32)(pos + 1);
                } else {
                    p_val = ((g92_u32)scores[t] * (g92_u32)32768U) / sum_e;
                }
                probs[t] = (g92_u16)p_val;
                attn_u8[attn_base + t] = (g92_u8)((p_val * 255U + 16384U) >> 15);
            }

            /* Weighted V sum (Q15 * Q8 = Q23 -> asr 11 -> Q12) */
            for (d = 0; d < hd; d++) {
                acc = 0;
                for (t = 0; t <= pos; t++) {
                    acc += (g92_i32)probs[t] *
                           (g92_i32)v_cache[t * g_s.dim + hbase + d];
                }
                attn_out[hbase + d] = asr32(acc, 11);
            }
        }

        /* Attention output projection + residual */
        linear_q12(xb, &ly->wo, attn_out);
        for (i = 0; i < g_s.dim; i++) {
            h[i] += xb[i];
        }

        /* Pre-FFN RMSNorm */
        rmsnorm_q12(xn, h, &ly->rms_ffn);

        /* SwiGLU FFN */
        linear_q12(hb, &ly->w1, xn);
        linear_q12(hb2, &ly->w3, xn);
        for (i = 0; i < g_s.hidden_dim; i++) {
            hb[i] = mul_s32_s32_shr(silu_q12(hb[i]), hb2[i], 12);
        }
        linear_q12(xb, &ly->w2, hb);
        for (i = 0; i < g_s.dim; i++) {
            h[i] += xb[i];
        }
    }

    /* 3. Final RMSNorm + classifier logits */
    rmsnorm_q12(xn, h, &g_s.rms_final);
    cls_mat = (g_s.flags & GPT92_FLAG_UNTIED_CLS) ? &g_s.w_cls : &g_s.tok_emb;
    linear_q12(logits, cls_mat, xn);
}

int gpt92_step(int tok_id,
               int *out_top_ids,
               int *out_top_pct,
               int k,
               int temp_q8,
               unsigned long *out_ms)
{
    unsigned long t0;
    unsigned long t1;
    g92_i32 G92_FAR *logits;
    g92_i32 max_logit;
    g92_u32 sum_e;
    g92_u32 e;
    g92_u32 eff_temp;
    g92_u32 diff;
    g92_u32 neg_d;
    g92_u32 r_val;
    g92_u32 cdf;
    int i;
    int j;
    int m;
    int top_k;
    int sampled;

    if (!g_s.loaded) {
        set_err("Engine not loaded");
        return -1;
    }
    if (tok_id < 0 || tok_id >= g_s.vocab) {
        set_err("Token ID out of range");
        return -1;
    }
    if (g_s.kv_pos >= g_s.max_seq_len) {
        set_err("KV cache full");
        return -1;
    }

    t0 = g92_tick_ms();
    g_s.dot_calls = 0UL;

    forward_token(tok_id, g_s.kv_pos);
    g_s.kv_pos++;
    g_s.attn_pos = g_s.kv_pos;
    g_s.steps_total++;

    logits = (g92_i32 G92_FAR *)g_s.logits.ptr;

    /* Find top-K candidates (descending logit, ties broken by lower ID) */
    top_k = k;
    if (top_k < 1) {
        top_k = 1;
    }
    if (top_k > GPT92_MAX_TOPK) {
        top_k = GPT92_MAX_TOPK;
    }
    if (top_k > g_s.vocab) {
        top_k = g_s.vocab;
    }

    g_s.last_top_k = top_k;
    for (j = 0; j < top_k; j++) {
        g_s.last_top_ids[j] = -1;
        g_s.last_top_logits[j] = (g92_i32)(-2147483647L - 1L);
    }

    max_logit = logits[0];
    for (i = 0; i < g_s.vocab; i++) {
        g92_i32 lv;
        lv = logits[i];
        if (lv > max_logit) {
            max_logit = lv;
        }
        for (j = 0; j < top_k; j++) {
            if (g_s.last_top_ids[j] < 0 || lv > g_s.last_top_logits[j]) {
                for (m = top_k - 1; m > j; m--) {
                    g_s.last_top_ids[m] = g_s.last_top_ids[m - 1];
                    g_s.last_top_logits[m] = g_s.last_top_logits[m - 1];
                }
                g_s.last_top_ids[j] = i;
                g_s.last_top_logits[j] = lv;
                break;
            }
        }
    }

    eff_temp = (temp_q8 > 0) ? (g92_u32)temp_q8 : (g92_u32)256U;

    /* Compute softmax denominator using exp_lut */
    sum_e = 0U;
    for (i = 0; i < g_s.vocab; i++) {
        diff = (g92_u32)(max_logit - logits[i]);
        if (diff <= (g92_u32)0x00FFFFFFUL) {
            neg_d = (diff << 8) / eff_temp;
        } else {
            neg_d = (g92_u32)32768UL;
        }
        if (neg_d > (g92_u32)32768UL) {
            neg_d = (g92_u32)32768UL;
        }
        e = exp_lut_q15((g92_i32)neg_d);
        sum_e += e;
    }

    /* Fill top-K IDs and softmax integer percentages (0..100) */
    if (k > 0) {
        int out_n;
        out_n = (k > top_k) ? top_k : k;
        for (j = 0; j < out_n; j++) {
            if (out_top_ids) {
                out_top_ids[j] = g_s.last_top_ids[j];
            }
            if (out_top_pct) {
                diff = (g92_u32)(max_logit - g_s.last_top_logits[j]);
                if (diff <= (g92_u32)0x00FFFFFFUL) {
                    neg_d = (diff << 8) / eff_temp;
                } else {
                    neg_d = (g92_u32)32768UL;
                }
                if (neg_d > (g92_u32)32768UL) {
                    neg_d = (g92_u32)32768UL;
                }
                e = exp_lut_q15((g92_i32)neg_d);
                if (sum_e == 0U) {
                    out_top_pct[j] = 0;
                } else {
                    out_top_pct[j] = (int)((e * 100U + (sum_e >> 1)) / sum_e);
                }
            }
        }
    }

    /* Sample or greedy argmax */
    if (temp_q8 <= 0 || sum_e == 0U) {
        sampled = g_s.last_top_ids[0];
    } else {
        r_val = rng_next() % sum_e;
        cdf = 0U;
        sampled = g_s.last_top_ids[0];
        for (i = 0; i < g_s.vocab; i++) {
            diff = (g92_u32)(max_logit - logits[i]);
            if (diff <= (g92_u32)0x00FFFFFFUL) {
                neg_d = (diff << 8) / eff_temp;
            } else {
                neg_d = (g92_u32)32768UL;
            }
            if (neg_d > (g92_u32)32768UL) {
                neg_d = (g92_u32)32768UL;
            }
            e = exp_lut_q15((g92_i32)neg_d);
            cdf += e;
            if (cdf > r_val) {
                sampled = i;
                break;
            }
        }
    }

    t1 = g92_tick_ms();
    g_s.ms_last = (t1 >= t0) ? (t1 - t0) : 0UL;
    if (out_ms) {
        *out_ms = g_s.ms_last;
    }

    return sampled;
}

int gpt92_get_attn(int layer, int head, int *out_w, int max_len)
{
    g92_u8 G92_FAR *attn_u8;
    int base;
    int n;
    int i;
    if (!g_s.loaded || !out_w || max_len <= 0) {
        return 0;
    }
    if (layer < 0 || layer >= g_s.n_layers ||
        head < 0 || head >= g_s.n_heads) {
        return 0;
    }
    n = g_s.attn_pos;
    if (n > max_len) {
        n = max_len;
    }
    attn_u8 = (g92_u8 G92_FAR *)g_s.attn_u8.ptr;
    base = (layer * g_s.n_heads + head) * g_s.max_seq_len;
    for (i = 0; i < n; i++) {
        out_w[i] = (int)attn_u8[base + i];
    }
    return n;
}

int gpt92_get_top_logits(int *out_ids, long *out_logits, int k)
{
    int n;
    int i;
    if (!g_s.loaded || k <= 0) {
        return 0;
    }
    n = g_s.last_top_k;
    if (n > k) {
        n = k;
    }
    for (i = 0; i < n; i++) {
        if (out_ids) {
            out_ids[i] = g_s.last_top_ids[i];
        }
        if (out_logits) {
            out_logits[i] = (long)g_s.last_top_logits[i];
        }
    }
    return n;
}

int gpt92_get_logits(long *out_logits, int max_vocab)
{
    g92_i32 G92_FAR *logits;
    int n;
    int i;
    if (!g_s.loaded || !out_logits || max_vocab <= 0 || g_s.attn_pos == 0) {
        return 0;
    }
    n = g_s.vocab;
    if (n > max_vocab) {
        n = max_vocab;
    }
    logits = (g92_i32 G92_FAR *)g_s.logits.ptr;
    for (i = 0; i < n; i++) {
        out_logits[i] = (long)logits[i];
    }
    return n;
}

void gpt92_get_info(GPT92_INFO *info)
{
    if (!info) {
        return;
    }
    memset(info, 0, sizeof(*info));
    info->params        = (unsigned long)g_s.total_params;
    info->weights_bytes = (unsigned long)g_s.weights_bytes;
    info->kv_bytes      = (unsigned long)g_s.kv_bytes;
    info->layers        = g_s.n_layers;
    info->dim           = g_s.dim;
    info->heads         = g_s.n_heads;
    info->head_dim      = g_s.head_dim;
    info->hidden_dim    = g_s.hidden_dim;
    info->vocab         = g_s.vocab;
    info->seq_len       = g_s.max_seq_len;
    info->kv_pos        = g_s.kv_pos;
    info->loaded        = g_s.loaded;
    info->quant_bits    = g_s.quant_bits;
    info->attn_pos      = g_s.attn_pos;
    info->ms_last       = g_s.ms_last;
    info->steps_total   = g_s.steps_total;
    info->dot_calls     = g_s.dot_calls;
#ifdef GPT92_HOST
    strcpy(info->kernel_name, "HOST C INT8");
#else
    strcpy(info->kernel_name, "MASM 5.10 INT8");
#endif
    strcpy(info->last_err, g_s.err);
}

const char *gpt92_get_err(void)
{
    return g_s.err;
}

void gpt92_seed_rng(unsigned long seed)
{
    g_s.rng_state = (g92_u32)seed;
    if (g_s.rng_state == 0U) {
        g_s.rng_state = (g92_u32)0x19920406UL;
    }
}
