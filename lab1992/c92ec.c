/*
 * c92ec.c - X25519, ChaCha20, Poly1305, and ChaCha20-Poly1305 AEAD
 * Pure ANSI C89 for 16-bit Windows 3.1 (Microsoft C 6.0) and LP64 hosts.
 * No 64-bit integer types used.
 */

#include "crypto92.h"

static const c92_u8 EC_P[32] = {
    0xEDU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x7FU
};

static const c92_u32 CHACHA_SIGMA[4] = {
    0x61707865UL, 0x3320646EUL, 0x79622D32UL, 0x6B206574UL
};

static void ec_zero(c92_u8 *dst, unsigned int len)
{
    unsigned int i;
    for (i = 0U; i < len; i++) {
        dst[i] = 0U;
    }
}

static void ec_copy(c92_u8 *dst, const c92_u8 *src, unsigned int len)
{
    unsigned int i;
    for (i = 0U; i < len; i++) {
        dst[i] = src[i];
    }
}

static c92_u32 ec_load32_le(const c92_u8 *p)
{
    return ((c92_u32)p[0]) |
           ((c92_u32)p[1] << 8) |
           ((c92_u32)p[2] << 16) |
           ((c92_u32)p[3] << 24);
}

static void ec_store32_le(c92_u8 *p, c92_u32 v)
{
    p[0] = (c92_u8)(v & 0xFFUL);
    p[1] = (c92_u8)((v >> 8) & 0xFFUL);
    p[2] = (c92_u8)((v >> 16) & 0xFFUL);
    p[3] = (c92_u8)((v >> 24) & 0xFFUL);
}

/* ---------- GF(2^255 - 19) field arithmetic ---------- */

/* Reduce non-negative limbs t[0..31] (each <= 10^8) mod 2^255 - 19
 * into canonical little-endian bytes out[0..31] in [0, p - 1]. */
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

    /* Canonical subtraction of p: compute u = t + 19 mod 2^255;
     * carry out of bit 254 is 1 iff t >= p. */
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

static void fe_reduce_bytes(c92_u8 out[32], const c92_u8 in[32])
{
    long t[32];
    int i;
    for (i = 0; i < 32; i++) {
        t[i] = (long)in[i];
    }
    fe_reduce_pos(out, t);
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

/* Constant-time canonical subtraction assuming a, b in [0, p - 1]. */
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
        d = (unsigned int)diff[i] + (unsigned int)(EC_P[i] & mask) + carry;
        out[i] = (c92_u8)(d & 0xFFU);
        carry = (d >> 8) & 1U;
    }
}

/* Fold 64 non-negative product limbs (each <= 2.08M) into [0, 31]
 * using 2^256 == 38 (mod p); max after fold is 81.15M < 2^31 - 1. */
static void fe_reduce_t64(c92_u8 out[32], long t[64])
{
    int i;
    for (i = 0; i < 32; i++) {
        t[i] += 38L * t[i + 32];
    }
    fe_reduce_pos(out, t);
}

static void fe_mul(c92_u8 out[32], const c92_u8 a[32], const c92_u8 b[32])
{
    long t[64];
    int i;
    int j;

    for (i = 0; i < 64; i++) {
        t[i] = 0L;
    }
    for (i = 0; i < 32; i++) {
        long ai = (long)a[i];
        for (j = 0; j < 32; j++) {
            t[i + j] += ai * (long)b[j];
        }
    }
    fe_reduce_t64(out, t);
}

static void fe_sq(c92_u8 out[32], const c92_u8 a[32])
{
    long t[64];
    int i;
    int j;

    for (i = 0; i < 64; i++) {
        t[i] = 0L;
    }
    for (i = 0; i < 32; i++) {
        long ai = (long)a[i];
        long two_ai = ai + ai;
        t[i + i] += ai * ai;
        for (j = i + 1; j < 32; j++) {
            t[i + j] += two_ai * (long)a[j];
        }
    }
    fe_reduce_t64(out, t);
}

static void fe_mul_a24(c92_u8 out[32], const c92_u8 a[32])
{
    long t[32];
    int i;
    for (i = 0; i < 32; i++) {
        t[i] = 121665L * (long)a[i];
    }
    fe_reduce_pos(out, t);
}

static void fe_cswap(c92_u8 a[32], c92_u8 b[32], unsigned int swap)
{
    c92_u8 mask;
    c92_u8 t;
    int i;

    mask = (c92_u8)(0U - (swap & 1U));
    for (i = 0; i < 32; i++) {
        t = (c92_u8)(mask & (c92_u8)(a[i] ^ b[i]));
        a[i] = (c92_u8)(a[i] ^ t);
        b[i] = (c92_u8)(b[i] ^ t);
    }
}

/* Modular inverse via Fermat's little theorem: z^(2^255 - 21) mod p.
 * Exponent bits 0..254 are all 1 except bits 2 and 4. */
static void fe_inv(c92_u8 out[32], const c92_u8 z[32])
{
    c92_u8 acc[32];
    c92_u8 base[32];
    int i;

    ec_zero(acc, 32U);
    acc[0] = 1U;
    ec_copy(base, z, 32U);

    for (i = 0; i < 255; i++) {
        if (i != 2 && i != 4) {
            fe_mul(acc, acc, base);
        }
        if (i < 254) {
            fe_sq(base, base);
        }
    }
    ec_copy(out, acc, 32U);
}

void c92_x25519(c92_u8 out[32], const c92_u8 scalar[32], const c92_u8 u[32])
{
    c92_u8 k[32];
    c92_u8 x1[32];
    c92_u8 x2[32];
    c92_u8 z2[32];
    c92_u8 x3[32];
    c92_u8 z3[32];
    c92_u8 a[32];
    c92_u8 aa[32];
    c92_u8 b[32];
    c92_u8 bb[32];
    c92_u8 e[32];
    c92_u8 c[32];
    c92_u8 d[32];
    c92_u8 da[32];
    c92_u8 cb[32];
    unsigned int swap;
    unsigned int kt;
    int t;

    ec_copy(k, scalar, 32U);
    k[0] &= 0xF8U;
    k[31] &= 0x7FU;
    k[31] |= 0x40U;

    ec_copy(x1, u, 32U);
    x1[31] &= 0x7FU;
    fe_reduce_bytes(x1, x1);

    ec_zero(x2, 32U);
    x2[0] = 1U;
    ec_zero(z2, 32U);
    ec_copy(x3, x1, 32U);
    ec_zero(z3, 32U);
    z3[0] = 1U;

    swap = 0U;
    for (t = 254; t >= 0; t--) {
        kt = (unsigned int)((k[t >> 3] >> (t & 7)) & 1U);
        swap ^= kt;
        fe_cswap(x2, x3, swap);
        fe_cswap(z2, z3, swap);
        swap = kt;

        fe_add(a, x2, z2);
        fe_sq(aa, a);
        fe_sub(b, x2, z2);
        fe_sq(bb, b);
        fe_sub(e, aa, bb);
        fe_add(c, x3, z3);
        fe_sub(d, x3, z3);
        fe_mul(da, d, a);
        fe_mul(cb, c, b);

        fe_add(x3, da, cb);
        fe_sq(x3, x3);

        fe_sub(z3, da, cb);
        fe_sq(z3, z3);
        fe_mul(z3, x1, z3);

        fe_mul(x2, aa, bb);

        fe_mul_a24(z2, e);
        fe_add(z2, aa, z2);
        fe_mul(z2, e, z2);
    }

    fe_cswap(x2, x3, swap);
    fe_cswap(z2, z3, swap);

    fe_inv(a, z2);
    fe_mul(out, x2, a);
    ec_zero(k, 32U);
}

void c92_x25519_base(c92_u8 pub[32], const c92_u8 scalar[32])
{
    c92_u8 base[32];
    ec_zero(base, 32U);
    base[0] = 9U;
    c92_x25519(pub, scalar, base);
}

/* ---------- ChaCha20 (RFC 8439 section 2.3) ---------- */

#define EC_ROTL32(v, n) (((v) << (n)) | ((v) >> (32 - (n))))

#define EC_QR(x, a, b, c, d) \
    x[a] += x[b]; x[d] ^= x[a]; x[d] = EC_ROTL32(x[d], 16); \
    x[c] += x[d]; x[b] ^= x[c]; x[b] = EC_ROTL32(x[b], 12); \
    x[a] += x[b]; x[d] ^= x[a]; x[d] = EC_ROTL32(x[d], 8);  \
    x[c] += x[d]; x[b] ^= x[c]; x[b] = EC_ROTL32(x[b], 7)

static void chacha20_block(const c92_u8 key[32], const c92_u8 nonce[12],
                           c92_u32 counter, c92_u8 out[64])
{
    c92_u32 st[16];
    c92_u32 x[16];
    int i;

    st[0] = CHACHA_SIGMA[0];
    st[1] = CHACHA_SIGMA[1];
    st[2] = CHACHA_SIGMA[2];
    st[3] = CHACHA_SIGMA[3];
    for (i = 0; i < 8; i++) {
        st[4 + i] = ec_load32_le(key + (unsigned int)(i * 4));
    }
    st[12] = counter;
    st[13] = ec_load32_le(nonce);
    st[14] = ec_load32_le(nonce + 4);
    st[15] = ec_load32_le(nonce + 8);

    for (i = 0; i < 16; i++) {
        x[i] = st[i];
    }
    for (i = 0; i < 10; i++) {
        EC_QR(x, 0, 4, 8, 12);
        EC_QR(x, 1, 5, 9, 13);
        EC_QR(x, 2, 6, 10, 14);
        EC_QR(x, 3, 7, 11, 15);
        EC_QR(x, 0, 5, 10, 15);
        EC_QR(x, 1, 6, 11, 12);
        EC_QR(x, 2, 7, 8, 13);
        EC_QR(x, 3, 4, 9, 14);
    }
    for (i = 0; i < 16; i++) {
        ec_store32_le(out + (unsigned int)(i * 4), x[i] + st[i]);
    }
}

void c92_chacha20_xor(const c92_u8 key[32], const c92_u8 nonce[12],
                      c92_u32 counter, const c92_u8 *in, c92_u8 *out,
                      unsigned int len)
{
    c92_u8 block[64];
    unsigned int pos;
    unsigned int rem;
    unsigned int take;
    unsigned int i;

    pos = 0U;
    while (pos < len) {
        rem = len - pos;
        take = (rem > 64U) ? 64U : rem;
        chacha20_block(key, nonce, counter, block);
        counter++;
        if (in != (const c92_u8 *)0) {
            for (i = 0U; i < take; i++) {
                out[pos + i] = (c92_u8)(in[pos + i] ^ block[i]);
            }
        } else {
            for (i = 0U; i < take; i++) {
                out[pos + i] = block[i];
            }
        }
        pos = (unsigned int)(pos + take);
    }
    ec_zero(block, 64U);
}

/* ---------- Poly1305 (RFC 8439 section 2.5, radix-256 17-byte) ---------- */

typedef struct {
    c92_u8 r[16];
    c92_u8 pad[16];
    c92_u8 h[17];
    c92_u8 buf[16];
    unsigned int buf_len;
} C92_POLY;

static void poly1305_init(C92_POLY *st, const c92_u8 key[32])
{
    ec_copy(st->r, key, 16U);
    st->r[3] &= 15U;
    st->r[7] &= 15U;
    st->r[11] &= 15U;
    st->r[15] &= 15U;
    st->r[4] &= 252U;
    st->r[8] &= 252U;
    st->r[12] &= 252U;

    ec_copy(st->pad, key + 16, 16U);
    ec_zero(st->h, 17U);
    ec_zero(st->buf, 16U);
    st->buf_len = 0U;
}

static void poly1305_block(C92_POLY *st, const c92_u8 *msg, unsigned int len)
{
    c92_u32 a[17];
    c92_u32 t[32];
    c92_u32 carry;
    c92_u32 v;
    c92_u8 b[17];
    int i;
    int j;

    ec_zero(b, 17U);
    for (i = 0; (unsigned int)i < len; i++) {
        b[i] = msg[i];
    }
    b[len] = 1U;

    /* h is kept in [0, 2^130 - 1], so a[16] <= 5 with carry == 0. */
    carry = 0UL;
    for (i = 0; i < 17; i++) {
        v = (c92_u32)st->h[i] + (c92_u32)b[i] + carry;
        a[i] = v & 0xFFUL;
        carry = v >> 8;
    }

    /* Schoolbook 17x16 multiply: max limb <= 16*255*255 = 1,040,400. */
    for (i = 0; i < 32; i++) {
        t[i] = 0UL;
    }
    for (i = 0; i < 17; i++) {
        c92_u32 ai = a[i];
        for (j = 0; j < 16; j++) {
            t[i + j] += ai * (c92_u32)st->r[j];
        }
    }

    /* Fold bytes 17..31 into 0..14 using 2^136 = 64 * 2^130 == 320 (mod p).
     * Max limb <= 334M << 2^32 - 1. */
    for (i = 0; i < 15; i++) {
        t[i] += 320UL * t[i + 17];
    }

    carry = 0UL;
    for (i = 0; i < 16; i++) {
        v = t[i] + carry;
        st->h[i] = (c92_u8)(v & 0xFFUL);
        carry = v >> 8;
    }
    v = t[16] + carry;
    st->h[16] = (c92_u8)(v & 3UL);
    carry = (v >> 2) * 5UL;

    for (i = 0; i < 16; i++) {
        v = (c92_u32)st->h[i] + carry;
        st->h[i] = (c92_u8)(v & 0xFFUL);
        carry = v >> 8;
    }
    v = (c92_u32)st->h[16] + carry;
    st->h[16] = (c92_u8)(v & 3UL);
    carry = (v >> 2) * 5UL;

    for (i = 0; i < 16; i++) {
        v = (c92_u32)st->h[i] + carry;
        st->h[i] = (c92_u8)(v & 0xFFUL);
        carry = v >> 8;
    }
    st->h[16] = (c92_u8)((c92_u32)st->h[16] + carry);
}

static void poly1305_update(C92_POLY *st, const c92_u8 *data, unsigned int len)
{
    unsigned int pos;
    unsigned int rem;
    unsigned int take;

    pos = 0U;
    if (st->buf_len > 0U && len > 0U) {
        take = 16U - st->buf_len;
        if (take > len) {
            take = len;
        }
        ec_copy(st->buf + st->buf_len, data, take);
        st->buf_len = (unsigned int)(st->buf_len + take);
        pos = take;
        if (st->buf_len == 16U) {
            poly1305_block(st, st->buf, 16U);
            st->buf_len = 0U;
        }
    }

    while (pos < len) {
        rem = len - pos;
        if (rem >= 16U) {
            poly1305_block(st, data + pos, 16U);
            pos = (unsigned int)(pos + 16U);
        } else {
            ec_copy(st->buf, data + pos, rem);
            st->buf_len = rem;
            pos = len;
        }
    }
}

static void poly1305_finish(C92_POLY *st, c92_u8 tag[16])
{
    c92_u8 g[16];
    c92_u32 carry;
    c92_u32 s;
    c92_u8 mask;
    int i;

    if (st->buf_len > 0U) {
        poly1305_block(st, st->buf, st->buf_len);
        st->buf_len = 0U;
    }

    /* Final conditional subtract of p = 2^130 - 5 via g = h + 5. */
    carry = 5UL;
    for (i = 0; i < 16; i++) {
        s = (c92_u32)st->h[i] + carry;
        g[i] = (c92_u8)(s & 0xFFUL);
        carry = s >> 8;
    }
    carry += (c92_u32)st->h[16];
    mask = (c92_u8)(0U - (unsigned int)((carry >> 2) & 1UL));
    for (i = 0; i < 16; i++) {
        st->h[i] = (c92_u8)((st->h[i] & (c92_u8)(~mask)) | (g[i] & mask));
    }

    carry = 0UL;
    for (i = 0; i < 16; i++) {
        s = (c92_u32)st->h[i] + (c92_u32)st->pad[i] + carry;
        tag[i] = (c92_u8)(s & 0xFFUL);
        carry = s >> 8;
    }

    ec_zero(st->r, 16U);
    ec_zero(st->pad, 16U);
    ec_zero(st->h, 17U);
    ec_zero(st->buf, 16U);
}

/* ---------- ChaCha20-Poly1305 AEAD (RFC 8439 section 2.8) ---------- */

static void aead_mac(const c92_u8 key[32], const c92_u8 nonce[12],
                     const c92_u8 *aad, unsigned int aad_len,
                     const c92_u8 *ct, unsigned int ct_len,
                     c92_u8 tag[16])
{
    c92_u8 otk[32];
    c92_u8 zeros[16];
    c92_u8 lens[16];
    C92_POLY poly;
    unsigned int pad;

    ec_zero(zeros, 16U);
    c92_chacha20_xor(key, nonce, 0UL, (const c92_u8 *)0, otk, 32U);
    poly1305_init(&poly, otk);

    if (aad_len > 0U) {
        poly1305_update(&poly, aad, aad_len);
        pad = aad_len & 15U;
        if (pad != 0U) {
            poly1305_update(&poly, zeros, 16U - pad);
        }
    }
    if (ct_len > 0U) {
        poly1305_update(&poly, ct, ct_len);
        pad = ct_len & 15U;
        if (pad != 0U) {
            poly1305_update(&poly, zeros, 16U - pad);
        }
    }

    ec_store32_le(lens, (c92_u32)aad_len);
    ec_store32_le(lens + 4, 0UL);
    ec_store32_le(lens + 8, (c92_u32)ct_len);
    ec_store32_le(lens + 12, 0UL);
    poly1305_update(&poly, lens, 16U);

    poly1305_finish(&poly, tag);
    ec_zero(otk, 32U);
}

int c92_aead_seal(const c92_u8 key[32], const c92_u8 nonce[12],
                  const c92_u8 *aad, unsigned int aad_len,
                  const c92_u8 *pt, unsigned int pt_len,
                  c92_u8 *ct, c92_u8 tag[16])
{
    c92_chacha20_xor(key, nonce, 1UL, pt, ct, pt_len);
    aead_mac(key, nonce, aad, aad_len, ct, pt_len, tag);
    return 0;
}

int c92_aead_open(const c92_u8 key[32], const c92_u8 nonce[12],
                  const c92_u8 *aad, unsigned int aad_len,
                  const c92_u8 *ct, unsigned int ct_len,
                  const c92_u8 tag[16], c92_u8 *pt)
{
    c92_u8 expected[16];
    unsigned int diff;
    unsigned int i;

    aead_mac(key, nonce, aad, aad_len, ct, ct_len, expected);
    diff = 0U;
    for (i = 0U; i < 16U; i++) {
        diff |= (unsigned int)(expected[i] ^ tag[i]);
    }
    ec_zero(expected, 16U);
    if (diff != 0U) {
        return -1;
    }
    c92_chacha20_xor(key, nonce, 1UL, ct, pt, ct_len);
    return 0;
}
