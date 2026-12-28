#ifndef CRYPTO92_H
#define CRYPTO92_H

/*
 * crypto92.h - Pure ANSI C89 cryptographic primitives for Windows 3.1 (1992)
 *              and host testing (LP64 / ILP32).
 *
 * Compiles cleanly under both 16-bit Microsoft C 6.0 (-AM medium model)
 * and modern ANSI C89 compilers (clang -std=c89).
 */

#if defined(_MSC_VER) && defined(M_I86)
typedef unsigned char  c92_u8;
typedef unsigned short c92_u16;
typedef unsigned long  c92_u32;
#else
typedef unsigned char  c92_u8;
typedef unsigned short c92_u16;
typedef unsigned int   c92_u32;
#endif

typedef struct {
    c92_u32 h[8];
    c92_u32 count_lo;
    c92_u32 count_hi;
    c92_u8  buf[64];
} C92_SHA256;

/* SHA-256 (FIPS 180-4) */
void c92_sha256_init(C92_SHA256 *ctx);
void c92_sha256_update(C92_SHA256 *ctx, const void *data, unsigned int len);
void c92_sha256_final(C92_SHA256 *ctx, c92_u8 out[32]);
void c92_sha256(const void *data, unsigned int len, c92_u8 out[32]);

/* HMAC-SHA256 (RFC 2104 / RFC 4231) and HKDF for TLS 1.3 (RFC 5869 / RFC 8446) */
void c92_hmac_sha256(const c92_u8 *key, unsigned int klen,
                     const c92_u8 *msg, unsigned int mlen,
                     c92_u8 out[32]);
void c92_hkdf_extract(const c92_u8 *salt, unsigned int slen,
                      const c92_u8 *ikm, unsigned int ikmlen,
                      c92_u8 prk[32]);
void c92_hkdf_expand_label(const c92_u8 prk[32], const char *label,
                           const c92_u8 *ctx, unsigned int ctxlen,
                           c92_u8 *out, unsigned int outlen);
void c92_derive_secret(const c92_u8 secret[32], const char *label,
                       const c92_u8 transcript_hash[32], c92_u8 out[32]);

/* X25519 elliptic curve Diffie-Hellman (RFC 7748) */
void c92_x25519(c92_u8 out[32], const c92_u8 scalar[32], const c92_u8 u[32]);
void c92_x25519_base(c92_u8 pub[32], const c92_u8 scalar[32]);

/* ChaCha20-Poly1305 AEAD (RFC 8439); in==NULL emits raw keystream */
void c92_chacha20_xor(const c92_u8 key[32], const c92_u8 nonce[12],
                      c92_u32 counter, const c92_u8 *in, c92_u8 *out,
                      unsigned int len);
int  c92_aead_seal(const c92_u8 key[32], const c92_u8 nonce[12],
                   const c92_u8 *aad, unsigned int aad_len,
                   const c92_u8 *pt, unsigned int pt_len,
                   c92_u8 *ct, c92_u8 tag[16]);
int  c92_aead_open(const c92_u8 key[32], const c92_u8 nonce[12],
                   const c92_u8 *aad, unsigned int aad_len,
                   const c92_u8 *ct, unsigned int ct_len,
                   const c92_u8 tag[16], c92_u8 *pt);

/* Pseudo-random byte generator (Win16 entropy pool or host /dev/urandom) */
void c92_rng_bytes(c92_u8 *out, unsigned int len);

#endif
