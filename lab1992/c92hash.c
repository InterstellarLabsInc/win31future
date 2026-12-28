/*
 * c92hash.c - Pure ANSI C89 SHA-256, HMAC-SHA256, HKDF-Extract,
 *             TLS 1.3 HKDF-Expand-Label, Derive-Secret, and RNG.
 *
 * Derives SHA-256 initial words and round constants directly from the
 * fractional parts of sqrt and cbrt of the first 64 primes using 128-bit
 * integer arithmetic built from 32-bit limbs (no FPU, no 64-bit types).
 *
 * Target: Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp) and host ANSI C89.
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#if defined(_MSC_VER) && defined(M_I86)
#include <windows.h>
#include <conio.h>
#else
#include <time.h>
#endif
#include "crypto92.h"

#define C92_ROTR32(x, n) (((x) >> (n)) | ((x) << (32U - (n))))

/* Cached FIPS 180-4 constants derived once from primes (288 bytes DGROUP). */
static c92_u32 g_sha_h0[8];
static c92_u32 g_sha_k[64];
static int g_sha_ready = 0;

/* Compact RNG state (38 bytes DGROUP). */
static c92_u8 g_rng_state[32];
static c92_u32 g_rng_ctr = 0UL;
static int g_rng_seeded = 0;

static void c92_wipe(void *ptr, unsigned int len)
{
    volatile c92_u8 *p;
    unsigned int i;

    p = (volatile c92_u8 *)ptr;
    for (i = 0U; i < len; i++) {
        p[i] = 0U;
    }
}

static c92_u32 c92_get_be32(const c92_u8 *p)
{
    return ((c92_u32)p[0] << 24) |
           ((c92_u32)p[1] << 16) |
           ((c92_u32)p[2] << 8)  |
           ((c92_u32)p[3]);
}

static void c92_put_be32(c92_u8 *p, c92_u32 v)
{
    p[0] = (c92_u8)((v >> 24) & 0xFFUL);
    p[1] = (c92_u8)((v >> 16) & 0xFFUL);
    p[2] = (c92_u8)((v >> 8)  & 0xFFUL);
    p[3] = (c92_u8)(v & 0xFFUL);
}

/* Exact 32x32 -> 64-bit unsigned multiply using 16-bit half-words. */
static void mul32_to_64(c92_u32 a, c92_u32 b, c92_u32 *lo, c92_u32 *hi)
{
    c92_u32 al;
    c92_u32 ah;
    c92_u32 bl;
    c92_u32 bh;
    c92_u32 p0;
    c92_u32 p1;
    c92_u32 p2;
    c92_u32 p3;
    c92_u32 mid;

    al = a & 0xFFFFUL;
    ah = a >> 16;
    bl = b & 0xFFFFUL;
    bh = b >> 16;

    p0 = al * bl;
    p1 = al * bh;
    p2 = ah * bl;
    p3 = ah * bh;

    mid = (p0 >> 16) + (p1 & 0xFFFFUL) + (p2 & 0xFFFFUL);
    *lo = (p0 & 0xFFFFUL) | ((mid & 0xFFFFUL) << 16);
    *hi = p3 + (p1 >> 16) + (p2 >> 16) + (mid >> 16);
}

static void u128_add_limb(c92_u32 acc[4], unsigned int pos, c92_u32 val)
{
    c92_u32 old;
    c92_u32 carry;
    unsigned int i;

    carry = val;
    for (i = pos; i < 4U && carry != 0UL; i++) {
        old = acc[i];
        acc[i] = old + carry;
        carry = (acc[i] < old) ? 1UL : 0UL;
    }
}

static void u128_mul(const c92_u32 a[4], const c92_u32 b[4], c92_u32 out[4])
{
    unsigned int i;
    unsigned int j;
    c92_u32 lo;
    c92_u32 hi;

    out[0] = 0UL;
    out[1] = 0UL;
    out[2] = 0UL;
    out[3] = 0UL;

    for (i = 0U; i < 4U; i++) {
        if (a[i] == 0UL) {
            continue;
        }
        for (j = 0U; j < 4U && (i + j) < 4U; j++) {
            if (b[j] == 0UL) {
                continue;
            }
            mul32_to_64(a[i], b[j], &lo, &hi);
            u128_add_limb(out, i + j, lo);
            if (i + j + 1U < 4U) {
                u128_add_limb(out, i + j + 1U, hi);
            }
        }
    }
}

static c92_u32 frac_sqrt_u32(c92_u32 p)
{
    c92_u32 m;
    c92_u32 f;
    c92_u32 cand;
    c92_u32 a[4];
    c92_u32 sq[4];
    int bit;

    m = 1UL;
    while ((m + 1UL) * (m + 1UL) <= p) {
        m++;
    }

    f = 0UL;
    a[2] = 0UL;
    a[3] = 0UL;
    for (bit = 31; bit >= 0; bit--) {
        cand = f | (1UL << (unsigned int)bit);
        a[0] = cand;
        a[1] = m;
        u128_mul(a, a, sq);
        if (sq[3] == 0UL &&
            (sq[2] < p || (sq[2] == p && sq[1] == 0UL && sq[0] == 0UL))) {
            f = cand;
        }
    }
    return f;
}

static c92_u32 frac_cbrt_u32(c92_u32 p)
{
    c92_u32 m;
    c92_u32 f;
    c92_u32 cand;
    c92_u32 a[4];
    c92_u32 sq[4];
    c92_u32 cu[4];
    int bit;

    m = 1UL;
    while ((m + 1UL) * (m + 1UL) * (m + 1UL) <= p) {
        m++;
    }

    f = 0UL;
    a[2] = 0UL;
    a[3] = 0UL;
    for (bit = 31; bit >= 0; bit--) {
        cand = f | (1UL << (unsigned int)bit);
        a[0] = cand;
        a[1] = m;
        u128_mul(a, a, sq);
        u128_mul(sq, a, cu);
        if (cu[3] < p ||
            (cu[3] == p && cu[2] == 0UL && cu[1] == 0UL && cu[0] == 0UL)) {
            f = cand;
        }
    }
    return f;
}

static int is_prime(c92_u32 n)
{
    c92_u32 d;

    if (n < 2UL) {
        return 0;
    }
    for (d = 2UL; d * d <= n; d++) {
        if ((n % d) == 0UL) {
            return 0;
        }
    }
    return 1;
}

static void sha256_ensure_constants(void)
{
    unsigned int found;
    c92_u32 n;

    if (g_sha_ready) {
        return;
    }

    found = 0U;
    n = 2UL;
    while (found < 64U) {
        if (is_prime(n)) {
            if (found < 8U) {
                g_sha_h0[found] = frac_sqrt_u32(n);
            }
            g_sha_k[found] = frac_cbrt_u32(n);
            found++;
        }
        n++;
    }
    g_sha_ready = 1;
}

static void sha256_compress(C92_SHA256 *ctx, const c92_u8 block[64])
{
    c92_u32 w[64];
    c92_u32 a;
    c92_u32 b;
    c92_u32 c;
    c92_u32 d;
    c92_u32 e;
    c92_u32 f;
    c92_u32 g;
    c92_u32 h;
    c92_u32 s0;
    c92_u32 s1;
    c92_u32 ch;
    c92_u32 maj;
    c92_u32 t1;
    c92_u32 t2;
    unsigned int i;

    for (i = 0U; i < 16U; i++) {
        w[i] = c92_get_be32(block + (i * 4U));
    }
    for (i = 16U; i < 64U; i++) {
        s0 = C92_ROTR32(w[i - 15U], 7U) ^
             C92_ROTR32(w[i - 15U], 18U) ^
             (w[i - 15U] >> 3);
        s1 = C92_ROTR32(w[i - 2U], 17U) ^
             C92_ROTR32(w[i - 2U], 19U) ^
             (w[i - 2U] >> 10);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    a = ctx->h[0];
    b = ctx->h[1];
    c = ctx->h[2];
    d = ctx->h[3];
    e = ctx->h[4];
    f = ctx->h[5];
    g = ctx->h[6];
    h = ctx->h[7];

    for (i = 0U; i < 64U; i++) {
        s1 = C92_ROTR32(e, 6U) ^ C92_ROTR32(e, 11U) ^ C92_ROTR32(e, 25U);
        ch = (e & f) ^ ((~e) & g);
        t1 = h + s1 + ch + g_sha_k[i] + w[i];
        s0 = C92_ROTR32(a, 2U) ^ C92_ROTR32(a, 13U) ^ C92_ROTR32(a, 22U);
        maj = (a & b) ^ (a & c) ^ (b & c);
        t2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    ctx->h[0] += a;
    ctx->h[1] += b;
    ctx->h[2] += c;
    ctx->h[3] += d;
    ctx->h[4] += e;
    ctx->h[5] += f;
    ctx->h[6] += g;
    ctx->h[7] += h;

    c92_wipe(w, (unsigned int)sizeof(w));
}

void c92_sha256_init(C92_SHA256 *ctx)
{
    unsigned int i;

    if (ctx == NULL) {
        return;
    }
    sha256_ensure_constants();
    for (i = 0U; i < 8U; i++) {
        ctx->h[i] = g_sha_h0[i];
    }
    ctx->count_lo = 0UL;
    ctx->count_hi = 0UL;
    memset(ctx->buf, 0, sizeof(ctx->buf));
}

void c92_sha256_update(C92_SHA256 *ctx, const void *data, unsigned int len)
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
    idx = (unsigned int)(old_lo & 63UL);
    ctx->count_lo = old_lo + (c92_u32)len;
    if (ctx->count_lo < old_lo) {
        ctx->count_hi++;
    }

    rem = len;
    if (idx != 0U) {
        fill = 64U - idx;
        if (rem < fill) {
            memcpy(ctx->buf + idx, p, rem);
            return;
        }
        memcpy(ctx->buf + idx, p, fill);
        sha256_compress(ctx, ctx->buf);
        p += fill;
        rem -= fill;
    }

    while (rem >= 64U) {
        sha256_compress(ctx, p);
        p += 64U;
        rem -= 64U;
    }

    if (rem != 0U) {
        memcpy(ctx->buf, p, rem);
    }
}

void c92_sha256_final(C92_SHA256 *ctx, c92_u8 out[32])
{
    c92_u32 bit_lo;
    c92_u32 bit_hi;
    unsigned int idx;
    unsigned int i;

    if (ctx == NULL || out == NULL) {
        return;
    }

    bit_lo = ctx->count_lo << 3;
    bit_hi = (ctx->count_hi << 3) | (ctx->count_lo >> 29);
    idx = (unsigned int)(ctx->count_lo & 63UL);

    ctx->buf[idx++] = 0x80U;
    if (idx > 56U) {
        while (idx < 64U) {
            ctx->buf[idx++] = 0U;
        }
        sha256_compress(ctx, ctx->buf);
        idx = 0U;
    }
    while (idx < 56U) {
        ctx->buf[idx++] = 0U;
    }

    c92_put_be32(ctx->buf + 56, bit_hi);
    c92_put_be32(ctx->buf + 60, bit_lo);
    sha256_compress(ctx, ctx->buf);

    for (i = 0U; i < 8U; i++) {
        c92_put_be32(out + (i * 4U), ctx->h[i]);
    }
    c92_wipe(ctx, (unsigned int)sizeof(*ctx));
}

void c92_sha256(const void *data, unsigned int len, c92_u8 out[32])
{
    C92_SHA256 ctx;

    c92_sha256_init(&ctx);
    if (data != NULL && len != 0U) {
        c92_sha256_update(&ctx, data, len);
    }
    c92_sha256_final(&ctx, out);
}

static void hmac_prepare_key(const c92_u8 *key, unsigned int klen,
                             c92_u8 ipad[64], c92_u8 opad[64])
{
    c92_u8 kbuf[64];
    unsigned int i;

    memset(kbuf, 0, sizeof(kbuf));
    if (key != NULL && klen != 0U) {
        if (klen > 64U) {
            c92_sha256(key, klen, kbuf);
        } else {
            memcpy(kbuf, key, klen);
        }
    }
    for (i = 0U; i < 64U; i++) {
        ipad[i] = (c92_u8)(kbuf[i] ^ 0x36U);
        opad[i] = (c92_u8)(kbuf[i] ^ 0x5CU);
    }
    c92_wipe(kbuf, (unsigned int)sizeof(kbuf));
}

void c92_hmac_sha256(const c92_u8 *key, unsigned int klen,
                     const c92_u8 *msg, unsigned int mlen,
                     c92_u8 out[32])
{
    c92_u8 ipad[64];
    c92_u8 opad[64];
    c92_u8 inner[32];
    C92_SHA256 ctx;

    if (out == NULL) {
        return;
    }

    hmac_prepare_key(key, klen, ipad, opad);

    c92_sha256_init(&ctx);
    c92_sha256_update(&ctx, ipad, 64U);
    if (msg != NULL && mlen != 0U) {
        c92_sha256_update(&ctx, msg, mlen);
    }
    c92_sha256_final(&ctx, inner);

    c92_sha256_init(&ctx);
    c92_sha256_update(&ctx, opad, 64U);
    c92_sha256_update(&ctx, inner, 32U);
    c92_sha256_final(&ctx, out);

    c92_wipe(ipad, (unsigned int)sizeof(ipad));
    c92_wipe(opad, (unsigned int)sizeof(opad));
    c92_wipe(inner, (unsigned int)sizeof(inner));
}

void c92_hkdf_extract(const c92_u8 *salt, unsigned int slen,
                      const c92_u8 *ikm, unsigned int ikmlen,
                      c92_u8 prk[32])
{
    c92_u8 zeros[32];

    if (prk == NULL) {
        return;
    }
    if (salt == NULL || slen == 0U) {
        memset(zeros, 0, sizeof(zeros));
        c92_hmac_sha256(zeros, 32U, ikm, ikmlen, prk);
    } else {
        c92_hmac_sha256(salt, slen, ikm, ikmlen, prk);
    }
}

/* Streaming HMAC helper for HKDF-Expand-Label to avoid a large stack buffer. */
static void hkdf_label_block(const c92_u8 ipad[64], const c92_u8 opad[64],
                             const c92_u8 *prev, unsigned int prev_len,
                             unsigned int outlen,
                             const char *label, unsigned int llen,
                             const c92_u8 *ctx_bytes, unsigned int ctxlen,
                             c92_u8 counter, c92_u8 out[32])
{
    C92_SHA256 h;
    c92_u8 inner[32];
    c92_u8 hdr[3];
    c92_u8 clen_byte;
    static const char prefix[] = "tls13 ";

    hdr[0] = (c92_u8)((outlen >> 8) & 0xFFU);
    hdr[1] = (c92_u8)(outlen & 0xFFU);
    hdr[2] = (c92_u8)(6U + llen);
    clen_byte = (c92_u8)ctxlen;

    c92_sha256_init(&h);
    c92_sha256_update(&h, ipad, 64U);
    if (prev != NULL && prev_len != 0U) {
        c92_sha256_update(&h, prev, prev_len);
    }
    c92_sha256_update(&h, hdr, 3U);
    c92_sha256_update(&h, prefix, 6U);
    if (llen != 0U) {
        c92_sha256_update(&h, label, llen);
    }
    c92_sha256_update(&h, &clen_byte, 1U);
    if (ctxlen != 0U) {
        c92_sha256_update(&h, ctx_bytes, ctxlen);
    }
    c92_sha256_update(&h, &counter, 1U);
    c92_sha256_final(&h, inner);

    c92_sha256_init(&h);
    c92_sha256_update(&h, opad, 64U);
    c92_sha256_update(&h, inner, 32U);
    c92_sha256_final(&h, out);

    c92_wipe(inner, (unsigned int)sizeof(inner));
}

void c92_hkdf_expand_label(const c92_u8 prk[32], const char *label,
                           const c92_u8 *ctx, unsigned int ctxlen,
                           c92_u8 *out, unsigned int outlen)
{
    c92_u8 ipad[64];
    c92_u8 opad[64];
    c92_u8 t_block[32];
    unsigned int llen;
    unsigned int pos;
    unsigned int take;
    c92_u8 counter;

    if (prk == NULL || out == NULL || outlen == 0U || outlen > 255U) {
        return;
    }

    llen = (label != NULL) ? (unsigned int)strlen(label) : 0U;
    if (llen > 249U) {
        llen = 249U;
    }
    if (ctx == NULL) {
        ctxlen = 0U;
    } else if (ctxlen > 255U) {
        ctxlen = 255U;
    }

    hmac_prepare_key(prk, 32U, ipad, opad);
    memset(t_block, 0, sizeof(t_block));

    pos = 0U;
    counter = 1U;
    while (pos < outlen) {
        hkdf_label_block(ipad, opad,
                         (counter == 1U) ? NULL : t_block,
                         (counter == 1U) ? 0U : 32U,
                         outlen, label, llen, ctx, ctxlen,
                         counter, t_block);
        take = outlen - pos;
        if (take > 32U) {
            take = 32U;
        }
        memcpy(out + pos, t_block, take);
        pos += take;
        counter++;
    }

    c92_wipe(ipad, (unsigned int)sizeof(ipad));
    c92_wipe(opad, (unsigned int)sizeof(opad));
    c92_wipe(t_block, (unsigned int)sizeof(t_block));
}

void c92_derive_secret(const c92_u8 secret[32], const char *label,
                       const c92_u8 transcript_hash[32], c92_u8 out[32])
{
    c92_u8 empty_hash[32];

    if (secret == NULL || out == NULL) {
        return;
    }
    if (transcript_hash == NULL) {
        c92_sha256("", 0U, empty_hash);
        c92_hkdf_expand_label(secret, label, empty_hash, 32U, out, 32U);
    } else {
        c92_hkdf_expand_label(secret, label, transcript_hash, 32U, out, 32U);
    }
}

/*
 * Mix platform entropy into g_rng_state via SHA-256.
 * Note: 1992 Win16 lacks a hardware CSPRNG, so this combines timer, PIT,
 * cursor, stack address, and free memory into a SHA-256 counter DRBG.
 */
static void rng_mix_entropy(unsigned int extra_hint)
{
    C92_SHA256 ctx;
    c92_u8 tag[4];
    c92_u32 word;
#if defined(_MSC_VER) && defined(M_I86)
    POINT pt;
    c92_u8 pit0;
    c92_u8 pit1;
    unsigned long addr;
    unsigned int k;
#else
    FILE *fp;
    c92_u8 seed[32];
    size_t got;
    time_t now;
    clock_t clk;
    unsigned long addr;
#endif

    c92_sha256_init(&ctx);
    c92_sha256_update(&ctx, g_rng_state, 32U);
    c92_put_be32(tag, g_rng_ctr);
    c92_sha256_update(&ctx, tag, 4U);
    word = (c92_u32)extra_hint;
    c92_put_be32(tag, word);
    c92_sha256_update(&ctx, tag, 4U);

#if defined(_MSC_VER) && defined(M_I86)
    word = (c92_u32)GetTickCount();
    c92_put_be32(tag, word);
    c92_sha256_update(&ctx, tag, 4U);

    pit0 = (c92_u8)inp(0x40);
    pit1 = 0U;
    for (k = 0U; k < 17U; k++) {
        pit1 = (c92_u8)(pit1 ^ (c92_u8)inp(0x40));
    }
    tag[0] = pit0;
    tag[1] = pit1;
    tag[2] = (c92_u8)inp(0x40);
    tag[3] = (c92_u8)inp(0x40);
    c92_sha256_update(&ctx, tag, 4U);

    pt.x = 0;
    pt.y = 0;
    GetCursorPos(&pt);
    tag[0] = (c92_u8)(pt.x & 0xFF);
    tag[1] = (c92_u8)((pt.x >> 8) & 0xFF);
    tag[2] = (c92_u8)(pt.y & 0xFF);
    tag[3] = (c92_u8)((pt.y >> 8) & 0xFF);
    c92_sha256_update(&ctx, tag, 4U);

    addr = (unsigned long)(void far *)&pt;
    c92_put_be32(tag, (c92_u32)addr);
    c92_sha256_update(&ctx, tag, 4U);

    word = (c92_u32)GetFreeSpace(0);
    c92_put_be32(tag, word);
    c92_sha256_update(&ctx, tag, 4U);
#else
    memset(seed, 0, sizeof(seed));
    fp = fopen("/dev/urandom", "rb");
    if (fp != NULL) {
        got = fread(seed, 1U, sizeof(seed), fp);
        fclose(fp);
        if (got > 0U) {
            c92_sha256_update(&ctx, seed, (unsigned int)got);
        }
    }
    now = time(NULL);
    clk = clock();
    addr = (unsigned long)(size_t)&now;
    c92_put_be32(tag, (c92_u32)now);
    c92_sha256_update(&ctx, tag, 4U);
    c92_put_be32(tag, (c92_u32)clk);
    c92_sha256_update(&ctx, tag, 4U);
    c92_put_be32(tag, (c92_u32)addr);
    c92_sha256_update(&ctx, tag, 4U);
    c92_wipe(seed, (unsigned int)sizeof(seed));
#endif

    c92_sha256_final(&ctx, g_rng_state);
    g_rng_seeded = 1;
}

void c92_rng_bytes(c92_u8 *out, unsigned int len)
{
#if !(defined(_MSC_VER) && defined(M_I86))
    FILE *fp;
    unsigned int done;
    size_t got;
#endif
    C92_SHA256 ctx;
    c92_u8 block[32];
    c92_u8 ctr_be[4];
    unsigned int pos;
    unsigned int take;

    if (out == NULL || len == 0U) {
        return;
    }

#if !(defined(_MSC_VER) && defined(M_I86))
    fp = fopen("/dev/urandom", "rb");
    if (fp != NULL) {
        done = 0U;
        while (done < len) {
            got = fread(out + done, 1U, (size_t)(len - done), fp);
            if (got == 0U) {
                break;
            }
            done += (unsigned int)got;
        }
        fclose(fp);
        if (done == len) {
            return;
        }
    }
#endif

    if (!g_rng_seeded) {
        rng_mix_entropy(len);
    } else {
        rng_mix_entropy(len ^ (unsigned int)g_rng_ctr);
    }

    pos = 0U;
    while (pos < len) {
        g_rng_ctr++;
        c92_put_be32(ctr_be, g_rng_ctr);

        c92_sha256_init(&ctx);
        c92_sha256_update(&ctx, g_rng_state, 32U);
        c92_sha256_update(&ctx, ctr_be, 4U);
        c92_sha256_update(&ctx, "out", 3U);
        c92_sha256_final(&ctx, block);

        take = len - pos;
        if (take > 32U) {
            take = 32U;
        }
        memcpy(out + pos, block, take);
        pos += take;

        c92_sha256_init(&ctx);
        c92_sha256_update(&ctx, g_rng_state, 32U);
        c92_sha256_update(&ctx, ctr_be, 4U);
        c92_sha256_update(&ctx, "key", 3U);
        c92_sha256_final(&ctx, g_rng_state);
    }

    c92_wipe(block, (unsigned int)sizeof(block));
}
