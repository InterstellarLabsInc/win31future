#ifndef GPT92ENG_H
#define GPT92ENG_H

/*
 * gpt92eng.h - Public API for the 100% offline 16-bit fixed-point
 *              Transformer inference engine (GPT92).
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Zero FPU, zero float/double, zero 64-bit integers, zero networking.
 *
 * All large buffers (weights, KV cache, activations, LUTs) live in
 * Win16 GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, ...) far segments,
 * each strictly < 65,536 bytes. DGROUP footprint stays tiny (< 8 KB).
 *
 * Define GPT92_HOST for host C compilation (malloc + pure C dot/matvec
 * fallback) with GCC ASan/UBSan parity testing.
 */

#define GPT92_OK          1
#define GPT92_ERR         0

#define GPT92_TEMP_GREEDY 0
#define GPT92_TEMP_07     179   /* round(0.7 * 256) */
#define GPT92_TEMP_10     256   /* 1.0 in Q8 */

#define GPT92_MAX_TOPK    16

typedef struct GPT92_INFO_S {
    unsigned long params;         /* total parameter count in model */
    unsigned long weights_bytes;  /* total INT8 weight bytes loaded */
    unsigned long kv_bytes;       /* total KV cache bytes allocated */
    int layers;                   /* transformer block count */
    int dim;                      /* model embedding dimension */
    int heads;                    /* attention head count */
    int head_dim;                 /* dim / heads */
    int hidden_dim;               /* SwiGLU FFN hidden dimension */
    int vocab;                    /* vocabulary size */
    int seq_len;                  /* max context length (KV slots) */
    int kv_pos;                   /* filled KV positions (0..seq_len) */
    int loaded;                   /* 1 if model + tokenizer ready */
    int quant_bits;               /* 8 for INT8 symmetric per-row */
    int attn_pos;                 /* valid length of last attn row */
    unsigned long ms_last;        /* elapsed ms of last gpt92_step() */
    unsigned long steps_total;    /* total steps run since reset */
    unsigned long dot_calls;      /* matvec/dot kernel calls last step */
    char kernel_name[32];         /* e.g. "MASM 5.10 INT8" or "HOST C" */
    char last_err[64];            /* last error message or "" */
} GPT92_INFO;

/*
 * Load binary model (GPT92.MOD) and tokenizer (GPT92.TOK) from disk.
 * Returns GPT92_OK (1) on success, GPT92_ERR (0) on failure.
 * On failure, call gpt92_get_info() or gpt92_get_err() for details.
 */
int gpt92_load(const char *mod_path, const char *tok_path);

/*
 * Free all GlobalAlloc / malloc buffers and reset engine state.
 */
void gpt92_free(void);

/*
 * Clear KV cache, attention snapshot, and reset position to 0.
 * Keeps loaded model weights and tokenizer resident.
 */
void gpt92_reset(void);

/*
 * Encode NUL-terminated ASCII/UTF-8 text into token IDs.
 * Writes up to max_ids IDs into out_ids.
 * Returns the number of tokens written (>= 0).
 */
int gpt92_encode(const char *text, int *out_ids, int max_ids);

/*
 * Decode a single token ID into a NUL-terminated printable/raw string.
 * Writes at most buf_sz bytes (including NUL terminator) into out_buf.
 * Returns byte length written excluding trailing NUL (>= 0).
 */
int gpt92_decode_tok(int tok_id, char *out_buf, int buf_sz);

/*
 * Run one full Transformer forward pass for tok_id at current kv_pos
 * using KV cache + INT8 matvec kernel (MASM 5.10 on Win16).
 *
 *   tok_id       : input token ID (0 .. vocab-1)
 *   out_top_ids  : optional array of length >= k receiving top-K token IDs
 *   out_top_pct  : optional array of length >= k receiving softmax % (0..100)
 *   k            : requested top-K candidates (clamped to 0..GPT92_MAX_TOPK)
 *   temp_q8      : sampling temperature in Q8 (0 = greedy argmax, 179 = 0.7)
 *   out_ms       : optional pointer receiving elapsed milliseconds for step
 *
 * Returns sampled/greedy next token ID (>= 0), or -1 on error / seq full.
 */
int gpt92_step(int tok_id,
               int *out_top_ids,
               int *out_top_pct,
               int k,
               int temp_q8,
               unsigned long *out_ms);

/*
 * Retrieve quantized causal attention weights (0..255) from the most
 * recent gpt92_step() call for the given (layer, head).
 * Writes min(attn_pos, max_len) values into out_w.
 * Returns number of values written (0 if unavailable/out of range).
 */
int gpt92_get_attn(int layer, int head, int *out_w, int max_len);

/*
 * Retrieve exact top-K token IDs and raw integer logits from the last step.
 * Useful for diagnostics and host parity verification.
 * Returns number of entries written (0..k).
 */
int gpt92_get_top_logits(int *out_ids, long *out_logits, int k);

/*
 * Populate engine metadata, live KV position, timing, and kernel name.
 */
void gpt92_get_info(GPT92_INFO *info);

/*
 * Return pointer to static last error string ("" if no error).
 */
const char *gpt92_get_err(void);

/*
 * Seed the deterministic 32-bit LCG/xorshift sampler used when temp_q8 > 0.
 */
void gpt92_seed_rng(unsigned long seed);

/*
 * Optional raw logit dump for parity testing (writes up to max_vocab entries).
 * Returns count written.
 */
int gpt92_get_logits(long *out_logits, int max_vocab);

#endif /* GPT92ENG_H */
