#ifndef ED25519_H
#define ED25519_H

/*
 * ed25519.h - Pure ANSI C89 Ed25519 (RFC 8032) and SHA-512 / SHA-384 (FIPS 180-4)
 *
 * Uses only 32-bit unsigned arithmetic (zero 64-bit integer types).
 * Compiles cleanly under 16-bit Microsoft C 6.0 (-AM) and host clang (-std=c89).
 */

#include "crypto92.h"

typedef struct {
    c92_u32 hi;
    c92_u32 lo;
} ED_U64;

typedef struct {
    ED_U64  h[8];
    c92_u32 count_lo;
    c92_u32 count_hi;
    c92_u8  buf[128];
} ED25519_SHA512;

/* SHA-512 and SHA-384 (FIPS 180-4) */
void ed25519_sha512_init(ED25519_SHA512 *ctx);
void ed25519_sha384_init(ED25519_SHA512 *ctx);
void ed25519_sha512_update(ED25519_SHA512 *ctx, const void *data, unsigned int len);
void ed25519_sha512_final(ED25519_SHA512 *ctx, c92_u8 out[64]);
void ed25519_sha384_final(ED25519_SHA512 *ctx, c92_u8 out[48]);
void ed25519_sha512(const void *data, unsigned int len, c92_u8 out[64]);
void ed25519_sha384(const void *data, unsigned int len, c92_u8 out[48]);

/* Ed25519 (RFC 8032 PureEdDSA) */
void ed25519_publickey(c92_u8 pk[32], const c92_u8 sk[32]);
void ed25519_sign(c92_u8 sig[64],
                  const c92_u8 *msg, unsigned int msg_len,
                  const c92_u8 sk[32], const c92_u8 pk[32]);
/* Returns 0 if signature is valid, -1 otherwise. */
int  ed25519_verify(const c92_u8 sig[64],
                    const c92_u8 *msg, unsigned int msg_len,
                    const c92_u8 pk[32]);

#endif
