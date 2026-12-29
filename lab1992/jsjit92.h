#ifndef JSJIT92_H
#define JSJIT92_H

/*
 * jsjit92.h - Self-hosted 16-bit x86 JIT compiler for JS92 numeric loops.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Emits real 80286/386 16-bit machine code into a GlobalAlloc buffer,
 * aliases it as an executable code selector via Win16 AllocDStoCSAlias(),
 * executes it via a direct FAR function call, and disassembles the bytes.
 * Zero floating point, zero 64-bit ints.
 */

#if defined(_MSC_VER) && defined(M_I86)
#include <windows.h>
#define JJ_FAR far
#define JJ_CALL FAR
#else
#include <stdlib.h>
#ifndef HGLOBAL
typedef void *HGLOBAL;
#endif
#define JJ_FAR
#define JJ_CALL
#endif

#define JJ_CODE_CAP       8192U
#define JJ_MAX_LOCALS     8
#define JJ_NAME_MAX       16

typedef long (JJ_CALL *JJ_FN)(long n, long a, long b);

typedef struct {
    HGLOBAL h_code;
    unsigned char JJ_FAR *code_ptr;
    unsigned int code_cap;
    unsigned int code_len;
    unsigned int ds_sel;
    unsigned int cs_sel;
    int is_jit;
    int n_locals;
    char local_names[JJ_MAX_LOCALS][JJ_NAME_MAX];
    char err[128];
} JJ_CTX;

int jj_init(JJ_CTX JJ_FAR *ctx);
void jj_free(JJ_CTX JJ_FAR *ctx);
void jj_release_code(JJ_CTX JJ_FAR *ctx);

/*
 * Compiles JS numeric loop source (for/while/if/else, local integer vars,
 * 32-bit signed ops + - * & | ^ << >> == != < <= > >= unary - ~ !, constants)
 * into 16-bit x86 machine code and creates an executable CS selector alias.
 * Returns 1 on success (ctx->is_jit == 1 if AllocDStoCSAlias succeeded),
 * or 0 on compile/memory error with ctx->err populated.
 */
int jj_compile(JJ_CTX JJ_FAR *ctx, const char JJ_FAR *src, unsigned int len);

/*
 * Calls the compiled 16-bit x86 machine code directly via FAR pointer.
 * Returns 1 if executed via JIT, 0 if no valid CS alias exists.
 */
int jj_call(JJ_CTX JJ_FAR *ctx, long n, long a, long b, long JJ_FAR *out_val);

/*
 * Disassembles one 16-bit x86 instruction at offset `off` within code[0..len).
 * Writes formatted text ("0000: 55             PUSH BP") to out_line.
 * Returns the decoded instruction length in bytes (>= 1), or 0 at end.
 */
unsigned int jj_disasm_one(const unsigned char JJ_FAR *code,
                           unsigned int len,
                           unsigned int off,
                           char JJ_FAR *out_line,
                           int out_max);

/*
 * Disassembles entire emitted buffer into out_buf with CRLF line endings.
 * Returns number of bytes written (excluding trailing NUL).
 */
unsigned int jj_disasm_all(const JJ_CTX JJ_FAR *ctx,
                           char JJ_FAR *out_buf,
                           unsigned int out_cap);

const char JJ_FAR *jj_err(const JJ_CTX JJ_FAR *ctx);

#endif /* JSJIT92_H */
