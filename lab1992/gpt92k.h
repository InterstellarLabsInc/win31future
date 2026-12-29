/*
 * gpt92k.h - 16-bit MASM 5.10A INT8 Matrix/Vector Kernel Interface
 *
 * Pure integer signed INT8 * signed INT8 -> signed INT32 kernels for
 * Windows 3.1 Medium memory model (-AM, FAR PASCAL). Zero FPU, zero DGROUP.
 *
 * All tensor buffers must fit within a single 64 KB Win16 segment
 * (<= 65,536 bytes per selector).
 */

#ifndef GPT92K_H
#define GPT92K_H

#ifdef GPT92_HOST
#ifndef FAR
#define FAR
#endif
#ifndef PASCAL
#define PASCAL
#endif
#else
#include <windows.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Exact signed INT8 dot product returning signed 32-bit sum.
 * Computes sum_{i=0..n-1} (long)a[i] * (long)b[i].
 * Returns 0L if n == 0.
 */
long FAR PASCAL gpt92_dot_q8(signed char FAR *a, signed char FAR *b,
                             unsigned int n);

/*
 * Signed INT8 matrix-vector multiply returning raw signed 32-bit sums.
 * w is row-major (rows * cols signed bytes); x has cols signed bytes;
 * out receives rows signed 32-bit longs.
 * Does nothing if rows == 0. Writes 0L per row if cols == 0.
 */
void FAR PASCAL gpt92_matvec_q8(long FAR *out, signed char FAR *w,
                                signed char FAR *x, unsigned int rows,
                                unsigned int cols);

/*
 * Signed INT8 matrix-vector multiply with rounded arithmetic right shift.
 * If shift == 0, identical to gpt92_matvec_q8.
 * If 1 <= shift <= 31, computes (acc + (1L << (shift - 1))) >> shift
 * (arithmetic shift right, rounding half toward +infinity; exact for
 * shift == 31 across the entire signed 32-bit range).
 * If shift >= 32, returns 0L for non-negative acc and -1L for negative acc.
 */
void FAR PASCAL gpt92_matvec_q8_s(long FAR *out, signed char FAR *w,
                                  signed char FAR *x, unsigned int rows,
                                  unsigned int cols, unsigned int shift);

#ifdef __cplusplus
}
#endif

#endif /* GPT92K_H */
