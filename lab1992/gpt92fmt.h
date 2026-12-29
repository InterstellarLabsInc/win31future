#ifndef GPT92FMT_H
#define GPT92FMT_H

/*
 * gpt92fmt.h - Exact binary format and fixed-point quantization contract
 *              shared between tmp/gen_gpt92_model.py and lab1992/gpt92eng.c.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-G2sw -W2 -AM -Oas -Zp).
 * Little-endian byte order everywhere. Zero floating point at inference.
 *
 * Every weight matrix is <= 65,536 bytes so Win16 GlobalAlloc() holds
 * each tensor in a single far segment.
 */

#define GPT92_MOD_MAGIC      "G92M"
#define GPT92_MOD_VERSION    1
#define GPT92_TOK_MAGIC      "G92T"
#define GPT92_TOK_VERSION    1

#define GPT92_FLAG_UNTIED_CLS  0x0001U

/* Compile-time upper bounds for static metadata / sanity checks */
#define GPT92_MAX_VOCAB      512
#define GPT92_MAX_DIM        128
#define GPT92_MAX_LAYERS     6
#define GPT92_MAX_HEADS      8
#define GPT92_MAX_HIDDEN     256
#define GPT92_MAX_SEQ_LEN    64

/* Fixed-point Q formats */
#define GPT92_ACT_Q          12       /* activations: 1.0 = 4096 (int32) */
#define GPT92_SCALE_Q        24       /* per-row scales: 1.0 = 16777216 (uint32) */
#define GPT92_ROPE_Q         14       /* RoPE cos/sin LUT: 1.0 = 16384 (int16) */
#define GPT92_SILU_Q         15       /* SiLU LUT: 1.0 = 32768 (int32) */
#define GPT92_EXP_Q          15       /* exp LUT: 1.0 = 32768 (uint16) */
#define GPT92_KV_Q           8        /* KV cache: 1.0 = 256 (int16) */

/* LUT domain specs */
#define GPT92_SILU_ENTRIES   257      /* x in [-8.0, +8.0], step 1/16 (256 in Q12) */
#define GPT92_EXP_ENTRIES    257      /* d in [ 0.0, -8.0], step 1/32 (128 in Q12) */

/* Optional sentinel for unused bos_id / eos_id */
#define GPT92_TOK_NONE       0xFFFFU

#if defined(_MSC_VER) || defined(__WATCOMC__)
#pragma pack(1)
#endif

/*
 * GPT92.MOD Header - EXACTLY 64 bytes
 * Python struct: '<4s16H7I'
 */
typedef struct GPT92_MOD_HDR_S {
    char           magic[4];         /* 0:  "G92M" */
    unsigned short version;          /* 4:  1 */
    unsigned short flags;            /* 6:  GPT92_FLAG_UNTIED_CLS if w_cls present */
    unsigned short vocab_size;       /* 8:  e.g. 512 */
    unsigned short dim;              /* 10: e.g. 64 or 96 */
    unsigned short n_layers;         /* 12: e.g. 4 or 6 */
    unsigned short n_heads;          /* 14: e.g. 4 or 6 */
    unsigned short head_dim;         /* 16: dim / n_heads, e.g. 16 */
    unsigned short hidden_dim;       /* 18: SwiGLU FFN dim, e.g. 192 or 256 */
    unsigned short max_seq_len;      /* 20: e.g. 64 */
    unsigned short quant_bits;       /* 22: 8 (symmetric per-row INT8) */
    unsigned short act_q_shift;      /* 24: 12 (Q12 activations) */
    unsigned short scale_q_shift;    /* 26: 24 (Q24 per-row scales) */
    unsigned short attn_scale_q12;   /* 28: round(4096 / sqrt(head_dim)) */
    unsigned short rope_entries;     /* 30: max_seq_len * (head_dim / 2) */
    unsigned short silu_entries;     /* 32: 257 */
    unsigned short exp_entries;      /* 34: 257 */
    unsigned long  total_params;     /* 36: total parameter count */
    unsigned long  weights_bytes;    /* 40: INT8 weight bytes (excl scales/norms/LUTs) */
    unsigned long  lut_offset;       /* 44: 64 */
    unsigned long  weights_offset;   /* 48: byte offset of tok_emb */
    unsigned long  rope_base;        /* 52: 10000 */
    unsigned long  reserved0;        /* 56: 0 */
    unsigned long  reserved1;        /* 60: 0 */
} GPT92_MOD_HDR;

/*
 * GPT92.MOD layout after header:
 *
 * At lut_offset (= 64):
 *   signed short   rope_cos[rope_entries]   (Q14, pos * (head_dim/2) + j)
 *   signed short   rope_sin[rope_entries]   (Q14, interleaved pair (2j, 2j+1))
 *   signed long    silu_lut[silu_entries]   (Q15, x = (i - 128) / 16.0)
 *   unsigned short exp_lut[exp_entries]     (Q15, d = -i / 32.0, d <= 0)
 *
 * At weights_offset:
 *   Each quantized matrix M[rows, cols]:
 *     unsigned long scales_q24[rows]   (round(max(|row|)/127.0 * 2^24))
 *     signed char   data[rows * cols]  (row-major symmetric INT8 in [-127,127])
 *   Each RMSNorm vector gamma[n]:
 *     signed long   gamma_q12[n]       (round(gamma_float * 4096))
 *
 *   Exact tensor order:
 *     1. tok_emb   : matrix(vocab_size, dim)
 *     2. For L = 0 .. n_layers - 1:
 *          rms_att : norm(dim)
 *          wq      : matrix(dim, dim)
 *          wk      : matrix(dim, dim)
 *          wv      : matrix(dim, dim)
 *          wo      : matrix(dim, dim)
 *          rms_ffn : norm(dim)
 *          w1      : matrix(hidden_dim, dim)   (SwiGLU gate)
 *          w2      : matrix(dim, hidden_dim)   (SwiGLU down)
 *          w3      : matrix(hidden_dim, dim)   (SwiGLU up)
 *     3. rms_final : norm(dim)
 *     4. If (flags & GPT92_FLAG_UNTIED_CLS):
 *          w_cls   : matrix(vocab_size, dim)
 */

/*
 * Exact integer forward-pass math (100% 32-bit long, ZERO 64-bit, ZERO FPU):
 *
 * Arithmetic right shift on signed int32:
 *   asr(v, s): logical floor shift (for v < 0: -(((-v - 1) >> s) + 1)).
 *
 * Exact rounding multiply-and-shift (unsigned 32-bit scale b >= 0):
 *   mul_s32_u32_shr(long a, unsigned long b, int sh):
 *     Computes sign(a) * ((|a| * b + (1UL << (sh-1))) >> sh)
 *     using 16-bit limb products so NO 64-bit integer is ever needed.
 *   mul_s32_s32_shr(long a, long b, int sh):
 *     Same, using sign(a)*sign(b) and |a|, |b|.
 *
 * 1. Embedding (output in Q12):
 *    h[i] = mul_s32_u32_shr((long)tok_emb[tok*dim + i], emb_scales[tok], 12)
 *
 * 2. Dynamic activation quantize (src_q12[0..n-1] -> x_q8[0..n-1], x_scale_q24):
 *    max_abs = max(|src_q12[i]|). If 0: zero x_q8, return x_scale_q24 = 0.
 *    While max_abs > 16000000L: shift? (never occurs in Q12; guard anyway)
 *    x_scale_q24 = ((unsigned long)max_abs << 12) / 127UL  (round: +63 before /127? NO: floor!)
 *    For exact parity use floor division:
 *      x_scale_q24 = ((unsigned long)max_abs << 12) / 127UL
 *      (if x_scale_q24 == 0, x_scale_q24 = 1)
 *      x_q8[i] = clamp(round_div(src_q12[i] * 127, max_abs), -127, 127)
 *      where round_div(a, m) for m > 0 is:
 *        a >= 0 ? (a + (m >> 1)) / m : -((-a + (m >> 1)) / m)
 *
 * 3. Linear layer y_q12 = matvec(W, x_q8, x_scale_q24):
 *    If x_scale_q24 == 0: y_q12[r] = 0 for all r.
 *    Else:
 *      dot = gpt92_dot_q8(W_row[r], x_q8, cols)   (exact signed int32 sum)
 *      t   = mul_s32_u32_shr(dot, w_scales_q24[r], 12)
 *      y_q12[r] = mul_s32_u32_shr(t, x_scale_q24, 24)
 *
 * 4. RMSNorm (src_q12[0..n-1], gamma_q12[0..n-1] -> out_q12[0..n-1]):
 *    m = max(|src_q12[i]|)
 *    s = 0; while ((m >> s) > 2048) s++;
 *    ss = sum(asr(src_q12[i], s) * asr(src_q12[i], s))   (unsigned long)
 *    ms = ss / (unsigned long)n
 *    rms_q12 = isqrt32(ms) << s
 *    if (rms_q12 == 0) rms_q12 = 1;
 *    inv_rms_q16 = 268435456UL / rms_q12   (i.e. (4096UL << 16) / rms_q12)
 *    norm_q12 = mul_s32_u32_shr(src_q12[i], inv_rms_q16, 16)
 *    out_q12[i] = mul_s32_s32_shr(norm_q12, gamma_q12[i], 12)
 *
 * 5. RoPE (interleaved pairs (2j, 2j+1) per head h, position pos):
 *    c = rope_cos[pos * (head_dim/2) + j]  (Q14)
 *    s = rope_sin[pos * (head_dim/2) + j]  (Q14)
 *    v0 = vec[h*head_dim + 2*j]; v1 = vec[h*head_dim + 2*j + 1]
 *    vec[h*head_dim + 2*j]     = mul_s32_s32_shr(v0, c, 14) - mul_s32_s32_shr(v1, s, 14)
 *    vec[h*head_dim + 2*j + 1] = mul_s32_s32_shr(v0, s, 14) + mul_s32_s32_shr(v1, c, 14)
 *
 * 6. KV Cache & Attention (stored as signed short in Q8: asr(q12, 4), clamped [-32767, 32767]):
 *    For t = 0..pos:
 *      dot_q16 = sum_{d=0}^{hd-1} ((long)q_q8[d] * (long)k_q8[t, d])
 *      score_q12[t] = mul_s32_u32_shr(dot_q16, (unsigned long)attn_scale_q12, 16)
 *    Softmax over t = 0..pos using exp_lut (Q15):
 *      neg_d = max_score - score_q12[t]   (>= 0)
 *      if (neg_d >= 32768L) e = 0
 *      else: idx = neg_d >> 7; frac = neg_d & 127;
 *            if (idx >= 256) e = exp_lut[256]
 *            else e = exp_lut[idx] + asr((long)(exp_lut[idx+1] - exp_lut[idx]) * frac, 7)
 *      p_q15[t] = (sum_e == 0) ? (32768UL / (pos+1)) : ((e * 32768UL) / sum_e)
 *    Weighted V sum:
 *      acc = sum_{t=0}^{pos} ((long)p_q15[t] * (long)v_q8[t, d])   (Q23)
 *      attn_out_q12[d] = asr(acc, 11)                              (Q12)
 *    Attention heatmap value:
 *      attn_u8[t] = (int)((p_q15[t] * 255UL + 16384UL) >> 15)
 *
 * 7. SwiGLU FFN:
 *    hb  = matvec(w1, xn_ffn)  (Q12)
 *    hb2 = matvec(w3, xn_ffn)  (Q12)
 *    SiLU(x_q12) using silu_lut (Q15):
 *      if (x_q12 >= 32768L) silu_q12 = x_q12
 *      else if (x_q12 <= -32768L) silu_q12 = 0
 *      else u = x_q12 + 32768L; idx = u >> 8; frac = u & 255;
 *           if (idx >= 256) s15 = silu_lut[256]
 *           else s15 = silu_lut[idx] + asr((silu_lut[idx+1] - silu_lut[idx]) * frac, 8)
 *           silu_q12 = asr(s15, 3)
 *    hb[i] = mul_s32_s32_shr(silu_q12, hb2[i], 12)
 *    xb = matvec(w2, hb)       (Q12)
 *    h[i] += xb[i]
 *
 * 8. Final norm + classifier logits:
 *    h = rmsnorm(h, rms_final)
 *    logits_q12 = matvec(w_cls, h)   (or tok_emb if untied flag == 0)
 *
 * 9. NOTE on gpt92_dot_q8:
 *    logits_q12 are exact signed int32 Q12 values (1.0 = 4096).
 *    Parity checks compare exact top-8 token IDs and logits_q12 values!
 */

/*
 * GPT92.TOK Header - EXACTLY 24 bytes
 * Python struct: '<4s6H2I'
 */
typedef struct GPT92_TOK_HDR_S {
    char           magic[4];         /* 0:  "G92T" */
    unsigned short version;          /* 4:  1 */
    unsigned short vocab_size;       /* 6:  256 .. 512 */
    unsigned short n_merges;         /* 8:  vocab_size - 256 */
    unsigned short bos_id;           /* 10: GPT92_TOK_NONE (0xFFFF) if unused */
    unsigned short eos_id;           /* 12: e.g. 0 (ASCII NUL doc terminator) */
    unsigned short max_tok_len;      /* 14: max decoded byte length per token */
    unsigned long  pool_bytes;       /* 16: total bytes in raw string pool */
    unsigned long  reserved;         /* 20: 0 */
} GPT92_TOK_HDR;

/* Merge rule - EXACTLY 6 bytes (Python struct: '<3H') */
typedef struct GPT92_TOK_MERGE_S {
    unsigned short a;
    unsigned short b;
    unsigned short new_id;
} GPT92_TOK_MERGE;

/* Token entry - EXACTLY 4 bytes (Python struct: '<2H') */
typedef struct GPT92_TOK_ENTRY_S {
    unsigned short offset;           /* byte offset into string pool */
    unsigned short len;              /* byte length of decoded token */
} GPT92_TOK_ENTRY;

#if defined(_MSC_VER) || defined(__WATCOMC__)
#pragma pack()
#endif

#endif /* GPT92FMT_H */
