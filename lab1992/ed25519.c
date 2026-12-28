/*
 * ed25519.c - Pure ANSI C89 SHA-512, SHA-384, and Ed25519 (RFC 8032)
 *
 * All 64-bit math for SHA-512/384 uses pairs of 32-bit unsigned integers.
 * All GF(2^255 - 19) math uses 32-byte limbs with signed 32-bit accumulators.
 * No 64-bit integer types, pure C89 block comments, all declarations at block tops.
 *
 * Target: Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp) and clang -std=c89.
 */

#include <stddef.h>
#include <string.h>
#include "ed25519.h"

/* ---------- 64-bit unsigned helpers (hi, lo) ---------- */

static ED_U64 u64_make(c92_u32 hi, c92_u32 lo)
{
    ED_U64 r;
    r.hi = hi;
    r.lo = lo;
    return r;
}

static ED_U64 u64_add(ED_U64 a, ED_U64 b)
{
    ED_U64 r;
    r.lo = a.lo + b.lo;
    r.hi = a.hi + b.hi + ((r.lo < a.lo) ? 1UL : 0UL);
    return r;
}

static ED_U64 u64_xor(ED_U64 a, ED_U64 b)
{
    ED_U64 r;
    r.hi = a.hi ^ b.hi;
    r.lo = a.lo ^ b.lo;
    return r;
}

static ED_U64 u64_and(ED_U64 a, ED_U64 b)
{
    ED_U64 r;
    r.hi = a.hi & b.hi;
    r.lo = a.lo & b.lo;
    return r;
}

static ED_U64 u64_not(ED_U64 a)
{
    ED_U64 r;
    r.hi = ~a.hi;
    r.lo = ~a.lo;
    return r;
}

static ED_U64 u64_shr(ED_U64 a, unsigned int n)
{
    ED_U64 r;
    if (n == 0U) {
        return a;
    }
    if (n < 32U) {
        r.lo = (a.lo >> n) | (a.hi << (32U - n));
        r.hi = a.hi >> n;
    } else {
        r.lo = a.hi >> (n - 32U);
        r.hi = 0UL;
    }
    return r;
}

static ED_U64 u64_rotr(ED_U64 a, unsigned int n)
{
    ED_U64 r;
    if (n == 0U) {
        return a;
    }
    if (n < 32U) {
        r.hi = (a.hi >> n) | (a.lo << (32U - n));
        r.lo = (a.lo >> n) | (a.hi << (32U - n));
    } else {
        unsigned int m = n - 32U;
        if (m == 0U) {
            r.hi = a.lo;
            r.lo = a.hi;
        } else {
            r.hi = (a.lo >> m) | (a.hi << (32U - m));
            r.lo = (a.hi >> m) | (a.lo << (32U - m));
        }
    }
    return r;
}

static ED_U64 u64_load_be(const c92_u8 *p)
{
    ED_U64 r;
    r.hi = ((c92_u32)p[0] << 24) | ((c92_u32)p[1] << 16) |
           ((c92_u32)p[2] << 8)  | ((c92_u32)p[3]);
    r.lo = ((c92_u32)p[4] << 24) | ((c92_u32)p[5] << 16) |
           ((c92_u32)p[6] << 8)  | ((c92_u32)p[7]);
    return r;
}

static void u64_store_be(c92_u8 *p, ED_U64 v)
{
    p[0] = (c92_u8)((v.hi >> 24) & 0xFFUL);
    p[1] = (c92_u8)((v.hi >> 16) & 0xFFUL);
    p[2] = (c92_u8)((v.hi >> 8)  & 0xFFUL);
    p[3] = (c92_u8)(v.hi & 0xFFUL);
    p[4] = (c92_u8)((v.lo >> 24) & 0xFFUL);
    p[5] = (c92_u8)((v.lo >> 16) & 0xFFUL);
    p[6] = (c92_u8)((v.lo >> 8)  & 0xFFUL);
    p[7] = (c92_u8)(v.lo & 0xFFUL);
}

static void ed_wipe(void *ptr, unsigned int len)
{
    volatile c92_u8 *p;
    unsigned int i;

    p = (volatile c92_u8 *)ptr;
    for (i = 0U; i < len; i++) {
        p[i] = 0U;
    }
}

/* ---------- SHA-512 / SHA-384 (FIPS 180-4) ---------- */

static const c92_u32 SHA512_K[160] = {
    0x428A2F98UL, 0xD728AE22UL, 0x71374491UL, 0x23EF65CDUL,
    0xB5C0FBCFUL, 0xEC4D3B2FUL, 0xE9B5DBA5UL, 0x8189DBBCUL,
    0x3956C25BUL, 0xF348B538UL, 0x59F111F1UL, 0xB605D019UL,
    0x923F82A4UL, 0xAF194F9BUL, 0xAB1C5ED5UL, 0xDA6D8118UL,
    0xD807AA98UL, 0xA3030242UL, 0x12835B01UL, 0x45706FBEUL,
    0x243185BEUL, 0x4EE4B28CUL, 0x550C7DC3UL, 0xD5FFB4E2UL,
    0x72BE5D74UL, 0xF27B896FUL, 0x80DEB1FEUL, 0x3B1696B1UL,
    0x9BDC06A7UL, 0x25C71235UL, 0xC19BF174UL, 0xCF692694UL,
    0xE49B69C1UL, 0x9EF14AD2UL, 0xEFBE4786UL, 0x384F25E3UL,
    0x0FC19DC6UL, 0x8B8CD5B5UL, 0x240CA1CCUL, 0x77AC9C65UL,
    0x2DE92C6FUL, 0x592B0275UL, 0x4A7484AAUL, 0x6EA6E483UL,
    0x5CB0A9DCUL, 0xBD41FBD4UL, 0x76F988DAUL, 0x831153B5UL,
    0x983E5152UL, 0xEE66DFABUL, 0xA831C66DUL, 0x2DB43210UL,
    0xB00327C8UL, 0x98FB213FUL, 0xBF597FC7UL, 0xBEEF0EE4UL,
    0xC6E00BF3UL, 0x3DA88FC2UL, 0xD5A79147UL, 0x930AA725UL,
    0x06CA6351UL, 0xE003826FUL, 0x14292967UL, 0x0A0E6E70UL,
    0x27B70A85UL, 0x46D22FFCUL, 0x2E1B2138UL, 0x5C26C926UL,
    0x4D2C6DFCUL, 0x5AC42AEDUL, 0x53380D13UL, 0x9D95B3DFUL,
    0x650A7354UL, 0x8BAF63DEUL, 0x766A0ABBUL, 0x3C77B2A8UL,
    0x81C2C92EUL, 0x47EDAEE6UL, 0x92722C85UL, 0x1482353BUL,
    0xA2BFE8A1UL, 0x4CF10364UL, 0xA81A664BUL, 0xBC423001UL,
    0xC24B8B70UL, 0xD0F89791UL, 0xC76C51A3UL, 0x0654BE30UL,
    0xD192E819UL, 0xD6EF5218UL, 0xD6990624UL, 0x5565A910UL,
    0xF40E3585UL, 0x5771202AUL, 0x106AA070UL, 0x32BBD1B8UL,
    0x19A4C116UL, 0xB8D2D0C8UL, 0x1E376C08UL, 0x5141AB53UL,
    0x2748774CUL, 0xDF8EEB99UL, 0x34B0BCB5UL, 0xE19B48A8UL,
    0x391C0CB3UL, 0xC5C95A63UL, 0x4ED8AA4AUL, 0xE3418ACBUL,
    0x5B9CCA4FUL, 0x7763E373UL, 0x682E6FF3UL, 0xD6B2B8A3UL,
    0x748F82EEUL, 0x5DEFB2FCUL, 0x78A5636FUL, 0x43172F60UL,
    0x84C87814UL, 0xA1F0AB72UL, 0x8CC70208UL, 0x1A6439ECUL,
    0x90BEFFFAUL, 0x23631E28UL, 0xA4506CEBUL, 0xDE82BDE9UL,
    0xBEF9A3F7UL, 0xB2C67915UL, 0xC67178F2UL, 0xE372532BUL,
    0xCA273ECEUL, 0xEA26619CUL, 0xD186B8C7UL, 0x21C0C207UL,
    0xEADA7DD6UL, 0xCDE0EB1EUL, 0xF57D4F7FUL, 0xEE6ED178UL,
    0x06F067AAUL, 0x72176FBAUL, 0x0A637DC5UL, 0xA2C898A6UL,
    0x113F9804UL, 0xBEF90DAEUL, 0x1B710B35UL, 0x131C471BUL,
    0x28DB77F5UL, 0x23047D84UL, 0x32CAAB7BUL, 0x40C72493UL,
    0x3C9EBE0AUL, 0x15C9BEBCUL, 0x431D67C4UL, 0x9C100D4CUL,
    0x4CC5D4BEUL, 0xCB3E42B6UL, 0x597F299CUL, 0xFC657E2AUL,
    0x5FCB6FABUL, 0x3AD6FAECUL, 0x6C44198CUL, 0x4A475817UL
};

static void sha512_compress(ED25519_SHA512 *ctx, const c92_u8 block[128])
{
    ED_U64 w[16];
    ED_U64 a;
    ED_U64 b;
    ED_U64 c;
    ED_U64 d;
    ED_U64 e;
    ED_U64 f;
    ED_U64 g;
    ED_U64 h;
    ED_U64 s0;
    ED_U64 s1;
    ED_U64 ch;
    ED_U64 maj;
    ED_U64 t1;
    ED_U64 t2;
    ED_U64 ki;
    ED_U64 wi;
    unsigned int i;

    for (i = 0U; i < 16U; i++) {
        w[i] = u64_load_be(block + (i * 8U));
    }

    a = ctx->h[0];
    b = ctx->h[1];
    c = ctx->h[2];
    d = ctx->h[3];
    e = ctx->h[4];
    f = ctx->h[5];
    g = ctx->h[6];
    h = ctx->h[7];

    for (i = 0U; i < 80U; i++) {
        if (i < 16U) {
            wi = w[i];
        } else {
            s0 = u64_xor(u64_xor(u64_rotr(w[(i + 1U) & 15U], 1U),
                                 u64_rotr(w[(i + 1U) & 15U], 8U)),
                         u64_shr(w[(i + 1U) & 15U], 7U));
            s1 = u64_xor(u64_xor(u64_rotr(w[(i + 14U) & 15U], 19U),
                                 u64_rotr(w[(i + 14U) & 15U], 61U)),
                         u64_shr(w[(i + 14U) & 15U], 6U));
            wi = u64_add(u64_add(w[i & 15U], s0),
                         u64_add(w[(i + 9U) & 15U], s1));
            w[i & 15U] = wi;
        }

        s1 = u64_xor(u64_xor(u64_rotr(e, 14U), u64_rotr(e, 18U)),
                     u64_rotr(e, 41U));
        ch = u64_xor(u64_and(e, f), u64_and(u64_not(e), g));
        ki = u64_make(SHA512_K[i * 2U], SHA512_K[i * 2U + 1U]);
        t1 = u64_add(u64_add(h, s1), u64_add(ch, u64_add(ki, wi)));

        s0 = u64_xor(u64_xor(u64_rotr(a, 28U), u64_rotr(a, 34U)),
                     u64_rotr(a, 39U));
        maj = u64_xor(u64_xor(u64_and(a, b), u64_and(a, c)), u64_and(b, c));
        t2 = u64_add(s0, maj);

        h = g;
        g = f;
        f = e;
        e = u64_add(d, t1);
        d = c;
        c = b;
        b = a;
        a = u64_add(t1, t2);
    }

    ctx->h[0] = u64_add(ctx->h[0], a);
    ctx->h[1] = u64_add(ctx->h[1], b);
    ctx->h[2] = u64_add(ctx->h[2], c);
    ctx->h[3] = u64_add(ctx->h[3], d);
    ctx->h[4] = u64_add(ctx->h[4], e);
    ctx->h[5] = u64_add(ctx->h[5], f);
    ctx->h[6] = u64_add(ctx->h[6], g);
    ctx->h[7] = u64_add(ctx->h[7], h);

    ed_wipe(w, (unsigned int)sizeof(w));
}

void ed25519_sha512_init(ED25519_SHA512 *ctx)
{
    ctx->h[0] = u64_make(0x6A09E667UL, 0xF3BCC908UL);
    ctx->h[1] = u64_make(0xBB67AE85UL, 0x84CAA73BUL);
    ctx->h[2] = u64_make(0x3C6EF372UL, 0xFE94F82BUL);
    ctx->h[3] = u64_make(0xA54FF53AUL, 0x5F1D36F1UL);
    ctx->h[4] = u64_make(0x510E527FUL, 0xADE682D1UL);
    ctx->h[5] = u64_make(0x9B05688CUL, 0x2B3E6C1FUL);
    ctx->h[6] = u64_make(0x1F83D9ABUL, 0xFB41BD6BUL);
    ctx->h[7] = u64_make(0x5BE0CD19UL, 0x137E2179UL);
    ctx->count_lo = 0UL;
    ctx->count_hi = 0UL;
    memset(ctx->buf, 0, sizeof(ctx->buf));
}

void ed25519_sha384_init(ED25519_SHA512 *ctx)
{
    ctx->h[0] = u64_make(0xCBBB9D5DUL, 0xC1059ED8UL);
    ctx->h[1] = u64_make(0x629A292AUL, 0x367CD507UL);
    ctx->h[2] = u64_make(0x9159015AUL, 0x3070DD17UL);
    ctx->h[3] = u64_make(0x152FECD8UL, 0xF70E5939UL);
    ctx->h[4] = u64_make(0x67332667UL, 0xFFC00B31UL);
    ctx->h[5] = u64_make(0x8EB44A87UL, 0x68581511UL);
    ctx->h[6] = u64_make(0xDB0C2E0DUL, 0x64F98FA7UL);
    ctx->h[7] = u64_make(0x47B5481DUL, 0xBEFA4FA4UL);
    ctx->count_lo = 0UL;
    ctx->count_hi = 0UL;
    memset(ctx->buf, 0, sizeof(ctx->buf));
}

void ed25519_sha512_update(ED25519_SHA512 *ctx, const void *data, unsigned int len)
{
    const c92_u8 *p;
    c92_u32 old_lo;
    unsigned int idx;
    unsigned int fill;
    unsigned int rem;

    if (ctx == NULL || data == NULL || len == 0U) {
        return;
    }

    p = (const c92_u8 *)data;
    old_lo = ctx->count_lo;
    idx = (unsigned int)(old_lo & 127UL);
    ctx->count_lo = old_lo + (c92_u32)len;
    if (ctx->count_lo < old_lo) {
        ctx->count_hi++;
    }

    rem = len;
    if (idx != 0U) {
        fill = 128U - idx;
        if (rem < fill) {
            memcpy(ctx->buf + idx, p, rem);
            return;
        }
        memcpy(ctx->buf + idx, p, fill);
        sha512_compress(ctx, ctx->buf);
        p += fill;
        rem -= fill;
    }

    while (rem >= 128U) {
        sha512_compress(ctx, p);
        p += 128U;
        rem -= 128U;
    }

    if (rem != 0U) {
        memcpy(ctx->buf, p, rem);
    }
}

static void sha512_finish_n(ED25519_SHA512 *ctx, c92_u8 *out, unsigned int nwords)
{
    c92_u32 bit_lo;
    c92_u32 bit_hi;
    unsigned int idx;
    unsigned int i;

    bit_lo = ctx->count_lo << 3;
    bit_hi = (ctx->count_hi << 3) | (ctx->count_lo >> 29);
    idx = (unsigned int)(ctx->count_lo & 127UL);

    ctx->buf[idx++] = 0x80U;
    if (idx > 112U) {
        while (idx < 128U) {
            ctx->buf[idx++] = 0U;
        }
        sha512_compress(ctx, ctx->buf);
        idx = 0U;
    }
    while (idx < 112U) {
        ctx->buf[idx++] = 0U;
    }

    memset(ctx->buf + 112, 0, 8);
    u64_store_be(ctx->buf + 120, u64_make(bit_hi, bit_lo));
    sha512_compress(ctx, ctx->buf);

    for (i = 0U; i < nwords; i++) {
        u64_store_be(out + (i * 8U), ctx->h[i]);
    }
    ed_wipe(ctx, (unsigned int)sizeof(*ctx));
}

void ed25519_sha512_final(ED25519_SHA512 *ctx, c92_u8 out[64])
{
    sha512_finish_n(ctx, out, 8U);
}

void ed25519_sha384_final(ED25519_SHA512 *ctx, c92_u8 out[48])
{
    sha512_finish_n(ctx, out, 6U);
}

void ed25519_sha512(const void *data, unsigned int len, c92_u8 out[64])
{
    ED25519_SHA512 ctx;
    ed25519_sha512_init(&ctx);
    ed25519_sha512_update(&ctx, data, len);
    ed25519_sha512_final(&ctx, out);
}

void ed25519_sha384(const void *data, unsigned int len, c92_u8 out[48])
{
    ED25519_SHA512 ctx;
    ed25519_sha384_init(&ctx);
    ed25519_sha512_update(&ctx, data, len);
    ed25519_sha384_final(&ctx, out);
}

/* ---------- GF(2^255 - 19) field arithmetic (32-byte little-endian) ---------- */

static const c92_u8 ED_P[32] = {
    0xEDU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x7FU
};

/* d = -121665 / 121666 mod (2^255 - 19) */
static const c92_u8 ED_D[32] = {
    0xA3U, 0x78U, 0x59U, 0x13U, 0xCAU, 0x4DU, 0xEBU, 0x75U,
    0xABU, 0xD8U, 0x41U, 0x41U, 0x4DU, 0x0AU, 0x70U, 0x00U,
    0x98U, 0xE8U, 0x79U, 0x77U, 0x79U, 0x40U, 0xC7U, 0x8CU,
    0x73U, 0xFEU, 0x6FU, 0x2BU, 0xEEU, 0x6CU, 0x03U, 0x52U
};

/* 2 * d mod (2^255 - 19) */
static const c92_u8 ED_D2[32] = {
    0x59U, 0xF1U, 0xB2U, 0x26U, 0x94U, 0x9BU, 0xD6U, 0xEBU,
    0x56U, 0xB1U, 0x83U, 0x82U, 0x9AU, 0x14U, 0xE0U, 0x00U,
    0x30U, 0xD1U, 0xF3U, 0xEEU, 0xF2U, 0x80U, 0x8EU, 0x19U,
    0xE7U, 0xFCU, 0xDFU, 0x56U, 0xDCU, 0xD9U, 0x06U, 0x24U
};

/* sqrt(-1) = 2^((p - 1) / 4) mod (2^255 - 19) */
static const c92_u8 ED_SQRTM1[32] = {
    0xB0U, 0xA0U, 0x0EU, 0x4AU, 0x27U, 0x1BU, 0xEEU, 0xC4U,
    0x78U, 0xE4U, 0x2FU, 0xADU, 0x06U, 0x18U, 0x43U, 0x2FU,
    0xA7U, 0xD7U, 0xFBU, 0x3DU, 0x99U, 0x00U, 0x4DU, 0x2BU,
    0x0BU, 0xDFU, 0xC1U, 0x4FU, 0x80U, 0x24U, 0x83U, 0x2BU
};

/* Base point B x and y coordinates (RFC 8032 section 5.1) */
static const c92_u8 ED_BX[32] = {
    0x1AU, 0xD5U, 0x25U, 0x8FU, 0x60U, 0x2DU, 0x56U, 0xC9U,
    0xB2U, 0xA7U, 0x25U, 0x95U, 0x60U, 0xC7U, 0x2CU, 0x69U,
    0x5CU, 0xDCU, 0xD6U, 0xFDU, 0x31U, 0xE2U, 0xA4U, 0xC0U,
    0xFEU, 0x53U, 0x6EU, 0xCDU, 0xD3U, 0x36U, 0x69U, 0x21U
};

static const c92_u8 ED_BY[32] = {
    0x58U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U,
    0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U,
    0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U,
    0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U, 0x66U
};

/* Group order L = 2^252 + 27742317777372353535851937790883648493 (LE) */
static const c92_u8 ED_L[32] = {
    0xEDU, 0xD3U, 0xF5U, 0x5CU, 0x1AU, 0x63U, 0x12U, 0x58U,
    0xD6U, 0x9CU, 0xF7U, 0xA2U, 0xDEU, 0xF9U, 0xDEU, 0x14U,
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x10U
};

static void fe_zero(c92_u8 out[32])
{
    memset(out, 0, 32U);
}

static void fe_one(c92_u8 out[32])
{
    memset(out, 0, 32U);
    out[0] = 1U;
}

static void fe_copy(c92_u8 out[32], const c92_u8 in[32])
{
    memcpy(out, in, 32U);
}

static int fe_iszero(const c92_u8 a[32])
{
    unsigned int acc;
    int i;
    acc = 0U;
    for (i = 0; i < 32; i++) {
        acc |= (unsigned int)a[i];
    }
    return (acc == 0U);
}

static int fe_equal(const c92_u8 a[32], const c92_u8 b[32])
{
    unsigned int diff;
    int i;
    diff = 0U;
    for (i = 0; i < 32; i++) {
        diff |= (unsigned int)(a[i] ^ b[i]);
    }
    return (diff == 0U);
}

static void fe_reduce_pos(c92_u8 out[32], long t[32])
{
    long carry;
    long v;
    c92_u8 u[32];
    c92_u8 mask;
    int i;
    int pass;

    for (pass = 0; pass < 2; pass++) {
        carry = 0L;
        for (i = 0; i < 31; i++) {
            v = t[i] + carry;
            t[i] = v & 0xFFL;
            carry = v >> 8;
        }
        v = t[31] + carry;
        t[31] = v & 0x7FL;
        carry = v >> 7;
        t[0] += 19L * carry;
    }

    carry = 0L;
    for (i = 0; i < 31; i++) {
        v = t[i] + carry;
        t[i] = v & 0xFFL;
        carry = v >> 8;
    }
    t[31] += carry;

    carry = 19L;
    for (i = 0; i < 31; i++) {
        v = t[i] + carry;
        u[i] = (c92_u8)(v & 0xFFL);
        carry = v >> 8;
    }
    v = t[31] + carry;
    u[31] = (c92_u8)(v & 0x7FL);
    carry = v >> 7;

    mask = (c92_u8)(0U - (unsigned int)(carry & 1L));
    for (i = 0; i < 32; i++) {
        c92_u8 ti = (c92_u8)(t[i] & 0xFFL);
        out[i] = (c92_u8)((ti & (c92_u8)(~mask)) | (u[i] & mask));
    }
}

static void fe_add(c92_u8 out[32], const c92_u8 a[32], const c92_u8 b[32])
{
    long t[32];
    int i;
    for (i = 0; i < 32; i++) {
        t[i] = (long)a[i] + (long)b[i];
    }
    fe_reduce_pos(out, t);
}

static void fe_sub(c92_u8 out[32], const c92_u8 a[32], const c92_u8 b[32])
{
    c92_u8 diff[32];
    unsigned int borrow;
    unsigned int carry;
    unsigned int d;
    c92_u8 mask;
    int i;

    borrow = 0U;
    for (i = 0; i < 32; i++) {
        d = (unsigned int)a[i] - (unsigned int)b[i] - borrow;
        diff[i] = (c92_u8)(d & 0xFFU);
        borrow = (d >> 8) & 1U;
    }
    mask = (c92_u8)(0U - borrow);
    carry = 0U;
    for (i = 0; i < 32; i++) {
        d = (unsigned int)diff[i] + (unsigned int)(ED_P[i] & mask) + carry;
        out[i] = (c92_u8)(d & 0xFFU);
        carry = (d >> 8) & 1U;
    }
}

static void fe_neg(c92_u8 out[32], const c92_u8 a[32])
{
    c92_u8 z[32];
    fe_zero(z);
    fe_sub(out, z, a);
}

static void fe_mul(c92_u8 out[32], const c92_u8 a[32], const c92_u8 b[32])
{
    long t[64];
    long ai;
    int i;
    int j;

    for (i = 0; i < 64; i++) {
        t[i] = 0L;
    }
    for (i = 0; i < 32; i++) {
        ai = (long)a[i];
        for (j = 0; j < 32; j++) {
            t[i + j] += ai * (long)b[j];
        }
    }
    for (i = 0; i < 32; i++) {
        t[i] += 38L * t[i + 32];
    }
    fe_reduce_pos(out, t);
}

static void fe_sq(c92_u8 out[32], const c92_u8 a[32])
{
    fe_mul(out, a, a);
}

static void fe_inv(c92_u8 out[32], const c92_u8 z[32])
{
    c92_u8 acc[32];
    c92_u8 base[32];
    int i;

    fe_one(acc);
    fe_copy(base, z);
    for (i = 0; i < 255; i++) {
        if (i != 2 && i != 4) {
            fe_mul(acc, acc, base);
        }
        if (i < 254) {
            fe_sq(base, base);
        }
    }
    fe_copy(out, acc);
}

/* Compute z^((p - 5) / 8) = z^(2^252 - 3); bits 0..251 all 1 except bit 1. */
static void fe_pow22523(c92_u8 out[32], const c92_u8 z[32])
{
    c92_u8 acc[32];
    c92_u8 base[32];
    int i;

    fe_one(acc);
    fe_copy(base, z);
    for (i = 0; i < 252; i++) {
        if (i != 1) {
            fe_mul(acc, acc, base);
        }
        if (i < 251) {
            fe_sq(base, base);
        }
    }
    fe_copy(out, acc);
}

/* Strict canonical check: returns 1 if a < ED_P, 0 otherwise. */
static int fe_is_canonical(const c92_u8 a[32])
{
    int i;
    for (i = 31; i >= 0; i--) {
        if (a[i] < ED_P[i]) {
            return 1;
        }
        if (a[i] > ED_P[i]) {
            return 0;
        }
    }
    return 0;
}

/* ---------- Extended Twisted Edwards point ops ---------- */

typedef struct {
    c92_u8 x[32];
    c92_u8 y[32];
    c92_u8 z[32];
    c92_u8 t[32];
} ED_PT;

static void ge_identity(ED_PT *r)
{
    fe_zero(r->x);
    fe_one(r->y);
    fe_one(r->z);
    fe_zero(r->t);
}

static void ge_base(ED_PT *r)
{
    fe_copy(r->x, ED_BX);
    fe_copy(r->y, ED_BY);
    fe_one(r->z);
    fe_mul(r->t, r->x, r->y);
}

/* Complete unified addition on -x^2 + y^2 = 1 + d*x^2*y^2 */
static void ge_add(ED_PT *r, const ED_PT *p, const ED_PT *q)
{
    c92_u8 t1[32];
    c92_u8 t2[32];
    c92_u8 a[32];
    c92_u8 b[32];
    c92_u8 c[32];
    c92_u8 d[32];
    c92_u8 e[32];
    c92_u8 f[32];
    c92_u8 g[32];
    c92_u8 h[32];

    fe_sub(t1, p->y, p->x);
    fe_sub(t2, q->y, q->x);
    fe_mul(a, t1, t2);

    fe_add(t1, p->y, p->x);
    fe_add(t2, q->y, q->x);
    fe_mul(b, t1, t2);

    fe_mul(t1, p->t, q->t);
    fe_mul(c, t1, ED_D2);

    fe_mul(t1, p->z, q->z);
    fe_add(d, t1, t1);

    fe_sub(e, b, a);
    fe_sub(f, d, c);
    fe_add(g, d, c);
    fe_add(h, b, a);

    fe_mul(r->x, e, f);
    fe_mul(r->y, g, h);
    fe_mul(r->t, e, h);
    fe_mul(r->z, f, g);
}

static void ge_scalarmult(ED_PT *r, const c92_u8 s[32], const ED_PT *p)
{
    ED_PT acc;
    ED_PT addend;
    int i;
    int bit;

    ge_identity(&acc);
    addend = *p;
    for (i = 0; i < 32; i++) {
        for (bit = 0; bit < 8; bit++) {
            if ((s[i] >> bit) & 1U) {
                ge_add(&acc, &acc, &addend);
            }
            ge_add(&addend, &addend, &addend);
        }
    }
    *r = acc;
}

static void ge_encode(c92_u8 out[32], const ED_PT *p)
{
    c92_u8 zi[32];
    c92_u8 x[32];
    c92_u8 y[32];

    fe_inv(zi, p->z);
    fe_mul(x, p->x, zi);
    fe_mul(y, p->y, zi);
    fe_copy(out, y);
    out[31] = (c92_u8)(out[31] | ((x[0] & 1U) << 7));
}

/* Strict RFC 8032 section 5.1.3 point decoding. Returns 0 on success, -1 invalid. */
static int ge_decode(ED_PT *r, const c92_u8 s[32])
{
    c92_u8 y[32];
    c92_u8 y2[32];
    c92_u8 u[32];
    c92_u8 v[32];
    c92_u8 v3[32];
    c92_u8 v7[32];
    c92_u8 uv3[32];
    c92_u8 uv7[32];
    c92_u8 x[32];
    c92_u8 x2[32];
    c92_u8 vx2[32];
    c92_u8 nu[32];
    c92_u8 one[32];
    unsigned int sign;

    fe_copy(y, s);
    sign = (unsigned int)((y[31] >> 7) & 1U);
    y[31] &= 0x7FU;
    if (!fe_is_canonical(y)) {
        return -1;
    }

    fe_one(one);
    fe_sq(y2, y);
    fe_sub(u, y2, one);
    fe_mul(v, y2, ED_D);
    fe_add(v, v, one);

    fe_sq(v3, v);
    fe_mul(v3, v3, v);
    fe_sq(v7, v3);
    fe_mul(v7, v7, v);

    fe_mul(uv3, u, v3);
    fe_mul(uv7, u, v7);
    fe_pow22523(x, uv7);
    fe_mul(x, x, uv3);

    fe_sq(x2, x);
    fe_mul(vx2, v, x2);
    if (!fe_equal(vx2, u)) {
        fe_neg(nu, u);
        if (fe_equal(vx2, nu)) {
            fe_mul(x, x, ED_SQRTM1);
        } else {
            return -1;
        }
    }

    if (fe_iszero(x) && sign) {
        return -1;
    }
    if ((unsigned int)(x[0] & 1U) != sign) {
        fe_neg(x, x);
    }

    fe_copy(r->x, x);
    fe_copy(r->y, y);
    fe_one(r->z);
    fe_mul(r->t, r->x, r->y);
    return 0;
}

/* ---------- Scalar arithmetic modulo L ---------- */

static int sc_is_canonical(const c92_u8 s[32])
{
    int i;
    for (i = 31; i >= 0; i--) {
        if (s[i] < ED_L[i]) {
            return 1;
        }
        if (s[i] > ED_L[i]) {
            return 0;
        }
    }
    return 0;
}

/* Reduce 64-byte little-endian integer mod L via bit-by-bit shift-subtract. */
static void sc_reduce(c92_u8 out[32], const c92_u8 in[64])
{
    c92_u8 rem[33];
    c92_u8 tmp[33];
    unsigned int carry;
    unsigned int borrow;
    unsigned int bit;
    unsigned int d;
    int i;
    int j;

    memset(rem, 0, sizeof(rem));
    for (i = 63; i >= 0; i--) {
        for (bit = 7U; ; bit--) {
            carry = (unsigned int)((in[i] >> bit) & 1U);
            for (j = 0; j < 33; j++) {
                d = ((unsigned int)rem[j] << 1) | carry;
                rem[j] = (c92_u8)(d & 0xFFU);
                carry = d >> 8;
            }
            borrow = 0U;
            for (j = 0; j < 32; j++) {
                d = (unsigned int)rem[j] - (unsigned int)ED_L[j] - borrow;
                tmp[j] = (c92_u8)(d & 0xFFU);
                borrow = (d >> 8) & 1U;
            }
            d = (unsigned int)rem[32] - borrow;
            tmp[32] = (c92_u8)(d & 0xFFU);
            borrow = (d >> 8) & 1U;
            if (!borrow) {
                memcpy(rem, tmp, 33U);
            }
            if (bit == 0U) {
                break;
            }
        }
    }
    memcpy(out, rem, 32U);
}

static void sc_muladd(c92_u8 out[32], const c92_u8 a[32],
                      const c92_u8 b[32], const c92_u8 c[32])
{
    c92_u8 prod[64];
    c92_u32 carry;
    c92_u32 v;
    int i;
    int j;

    memset(prod, 0, sizeof(prod));
    for (i = 0; i < 32; i++) {
        prod[i] = c[i];
    }
    for (i = 0; i < 32; i++) {
        carry = 0UL;
        for (j = 0; j < 32; j++) {
            v = (c92_u32)prod[i + j] +
                (c92_u32)a[i] * (c92_u32)b[j] + carry;
            prod[i + j] = (c92_u8)(v & 0xFFUL);
            carry = v >> 8;
        }
        j = i + 32;
        while (carry != 0UL && j < 64) {
            v = (c92_u32)prod[j] + carry;
            prod[j] = (c92_u8)(v & 0xFFUL);
            carry = v >> 8;
            j++;
        }
    }
    sc_reduce(out, prod);
    ed_wipe(prod, (unsigned int)sizeof(prod));
}

/* ---------- Public Ed25519 API (RFC 8032 PureEdDSA) ---------- */

void ed25519_publickey(c92_u8 pk[32], const c92_u8 sk[32])
{
    c92_u8 h[64];
    ED_PT b;
    ED_PT a;

    ed25519_sha512(sk, 32U, h);
    h[0] &= 0xF8U;
    h[31] &= 0x7FU;
    h[31] |= 0x40U;

    ge_base(&b);
    ge_scalarmult(&a, h, &b);
    ge_encode(pk, &a);
    ed_wipe(h, (unsigned int)sizeof(h));
}

void ed25519_sign(c92_u8 sig[64],
                  const c92_u8 *msg, unsigned int msg_len,
                  const c92_u8 sk[32], const c92_u8 pk[32])
{
    ED25519_SHA512 ctx;
    c92_u8 az[64];
    c92_u8 hram[64];
    c92_u8 r_hash[64];
    c92_u8 r_sc[32];
    c92_u8 k_sc[32];
    c92_u8 pk_local[32];
    const c92_u8 *pk_use;
    ED_PT b;
    ED_PT r_pt;

    ed25519_sha512(sk, 32U, az);
    az[0] &= 0xF8U;
    az[31] &= 0x7FU;
    az[31] |= 0x40U;

    if (pk != NULL) {
        pk_use = pk;
    } else {
        ge_base(&b);
        ge_scalarmult(&r_pt, az, &b);
        ge_encode(pk_local, &r_pt);
        pk_use = pk_local;
    }

    ed25519_sha512_init(&ctx);
    ed25519_sha512_update(&ctx, az + 32, 32U);
    if (msg != NULL && msg_len > 0U) {
        ed25519_sha512_update(&ctx, msg, msg_len);
    }
    ed25519_sha512_final(&ctx, r_hash);
    sc_reduce(r_sc, r_hash);

    ge_base(&b);
    ge_scalarmult(&r_pt, r_sc, &b);
    ge_encode(sig, &r_pt);

    ed25519_sha512_init(&ctx);
    ed25519_sha512_update(&ctx, sig, 32U);
    ed25519_sha512_update(&ctx, pk_use, 32U);
    if (msg != NULL && msg_len > 0U) {
        ed25519_sha512_update(&ctx, msg, msg_len);
    }
    ed25519_sha512_final(&ctx, hram);
    sc_reduce(k_sc, hram);

    sc_muladd(sig + 32, k_sc, az, r_sc);

    ed_wipe(az, (unsigned int)sizeof(az));
    ed_wipe(r_hash, (unsigned int)sizeof(r_hash));
    ed_wipe(r_sc, (unsigned int)sizeof(r_sc));
}

int ed25519_verify(const c92_u8 sig[64],
                   const c92_u8 *msg, unsigned int msg_len,
                   const c92_u8 pk[32])
{
    ED25519_SHA512 ctx;
    ED_PT a_pt;
    ED_PT r_pt;
    ED_PT b_pt;
    ED_PT lhs;
    ED_PT rhs;
    c92_u8 hram[64];
    c92_u8 k_sc[32];
    c92_u8 lhs_enc[32];
    c92_u8 rhs_enc[32];

    if (sig == NULL || pk == NULL) {
        return -1;
    }
    if (!sc_is_canonical(sig + 32)) {
        return -1;
    }
    if (ge_decode(&a_pt, pk) != 0) {
        return -1;
    }
    if (ge_decode(&r_pt, sig) != 0) {
        return -1;
    }

    ed25519_sha512_init(&ctx);
    ed25519_sha512_update(&ctx, sig, 32U);
    ed25519_sha512_update(&ctx, pk, 32U);
    if (msg != NULL && msg_len > 0U) {
        ed25519_sha512_update(&ctx, msg, msg_len);
    }
    ed25519_sha512_final(&ctx, hram);
    sc_reduce(k_sc, hram);

    /* Verify [S]B == R + [k]A */
    ge_base(&b_pt);
    ge_scalarmult(&lhs, sig + 32, &b_pt);
    ge_scalarmult(&rhs, k_sc, &a_pt);
    ge_add(&rhs, &r_pt, &rhs);

    ge_encode(lhs_enc, &lhs);
    ge_encode(rhs_enc, &rhs);

    return fe_equal(lhs_enc, rhs_enc) ? 0 : -1;
}
