/*
 * x509_92.c - Compact pure ANSI C89 X.509 v3 parser & cryptographic verifier
 *
 * Implements:
 *   - Strict ASN.1/DER TLV parser
 *   - Overflow-free 32-bit limb CIOS Montgomery multiplication (up to 4096-bit)
 *   - RSA PKCS#1 v1.5 and RSASSA-PSS verification (SHA-256 / SHA-384 / SHA-512)
 *   - ECDSA P-256 and P-384 verification (sharing the Montgomery engine)
 *   - Ed25519 certificate verification (via ed25519.h)
 *   - SAN / wildcard hostname checking (RFC 6125)
 *   - Validity checking against DOS RTC (INT 21h AH=2Ah/2Ch) or host UTC
 *
 * Dynamic workspace allocation keeps DGROUP = ~0 bytes and stack < 1 KB.
 * Target: Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp) and clang -std=c89.
 */

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#if defined(_MSC_VER) && defined(M_I86)
#include <dos.h>
#else
#include <time.h>
#endif
#include "x509_92.h"
#include "ed25519.h"

#define BN_MAX_LIMBS 128U   /* 4096 bits */
#define BN_MAX_BYTES 512U
#define EC_MAX_LIMBS 12U    /* 384 bits */

/* ---------- Memory helper (near heap calloc; RSA_WORK is only 4.6 KB) ---------- */

typedef struct {
    void *ptr;
} X509_ALLOC;

static void *x509_alloc(X509_ALLOC *a, unsigned int sz)
{
    a->ptr = calloc(1U, (size_t)sz);
    return a->ptr;
}

static void x509_free(X509_ALLOC *a)
{
    if (a->ptr != NULL) {
        free(a->ptr);
        a->ptr = NULL;
    }
}

static void x509_set_err(char *buf, unsigned int max, const char *msg)
{
    unsigned int n;
    if (buf == NULL || max == 0U) {
        return;
    }
    n = (unsigned int)strlen(msg);
    if (n >= max) {
        n = max - 1U;
    }
    memcpy(buf, msg, n);
    buf[n] = '\0';
}

const char *x509_strerror(int err)
{
    switch (err) {
    case X509_OK:                return "OK";
    case X509_ERR_PARAM:         return "invalid parameter";
    case X509_ERR_DER:           return "malformed ASN.1/DER";
    case X509_ERR_UNSUPPORTED:   return "unsupported algorithm or curve";
    case X509_ERR_SIG_MISMATCH:  return "signature algorithm mismatch";
    case X509_ERR_SIG_INVALID:   return "invalid certificate signature";
    case X509_ERR_EXPIRED:       return "certificate expired";
    case X509_ERR_NOT_YET_VALID: return "certificate not yet valid";
    case X509_ERR_HOSTNAME:      return "hostname mismatch";
    case X509_ERR_CA:            return "issuer is not a CA";
    case X509_ERR_KEY_USAGE:     return "issuer keyUsage lacks keyCertSign";
    case X509_ERR_UNTRUSTED:     return "untrusted root CA";
    case X509_ERR_MEM:           return "out of memory";
    default:                     return "unknown X.509 error";
    }
}

/* ---------- Hash dispatch ---------- */

static unsigned int hash_len_of(int alg)
{
    if (alg == X509_HASH_SHA256) return 32U;
    if (alg == X509_HASH_SHA384) return 48U;
    if (alg == X509_HASH_SHA512) return 64U;
    return 0U;
}

static int hash_compute(int alg, const c92_u8 *data, unsigned int len, c92_u8 *out)
{
    if (alg == X509_HASH_SHA256) {
        c92_sha256(data, len, out);
        return 0;
    }
    if (alg == X509_HASH_SHA384) {
        ed25519_sha384(data, len, out);
        return 0;
    }
    if (alg == X509_HASH_SHA512) {
        ed25519_sha512(data, len, out);
        return 0;
    }
    return X509_ERR_UNSUPPORTED;
}

/* ---------- Exact 32-bit limb big-integer Montgomery engine ---------- */

static void mul32_64(c92_u32 a, c92_u32 b, c92_u32 *lo, c92_u32 *hi)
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

static int bn_is_zero(const c92_u32 *a, unsigned int n)
{
    unsigned int i;
    for (i = 0U; i < n; i++) {
        if (a[i] != 0UL) {
            return 0;
        }
    }
    return 1;
}

static int bn_cmp(const c92_u32 *a, const c92_u32 *b, unsigned int n)
{
    unsigned int i;
    for (i = n; i > 0U; i--) {
        if (a[i - 1U] < b[i - 1U]) return -1;
        if (a[i - 1U] > b[i - 1U]) return 1;
    }
    return 0;
}

static void bn_copy(c92_u32 *dst, const c92_u32 *src, unsigned int n)
{
    memcpy(dst, src, (size_t)n * sizeof(c92_u32));
}

static void bn_zero(c92_u32 *dst, unsigned int n)
{
    memset(dst, 0, (size_t)n * sizeof(c92_u32));
}

static void bn_from_be(c92_u32 *out, unsigned int nlimbs,
                       const c92_u8 *in, unsigned int in_len)
{
    unsigned int i;
    unsigned int pos;
    unsigned int shift;

    bn_zero(out, nlimbs);
    for (i = 0U; i < in_len; i++) {
        pos = i >> 2;
        if (pos >= nlimbs) {
            break;
        }
        shift = (i & 3U) << 3;
        out[pos] |= ((c92_u32)in[in_len - 1U - i]) << shift;
    }
}

static void bn_to_be(c92_u8 *out, unsigned int out_len,
                     const c92_u32 *in, unsigned int nlimbs)
{
    unsigned int i;
    unsigned int pos;
    unsigned int shift;

    memset(out, 0, out_len);
    for (i = 0U; i < out_len; i++) {
        pos = i >> 2;
        shift = (i & 3U) << 3;
        if (pos < nlimbs) {
            out[out_len - 1U - i] = (c92_u8)((in[pos] >> shift) & 0xFFUL);
        }
    }
}

/* n0inv = -m0^(-1) mod 2^32 (m0 must be odd) */
static c92_u32 bn_mont_n0inv(c92_u32 m0)
{
    c92_u32 inv;
    unsigned int i;

    inv = 1UL;
    for (i = 0U; i < 5U; i++) {
        inv = inv * (2UL - m0 * inv);
    }
    return (c92_u32)(0UL - inv);
}

/* r = (a + b) mod m, assuming a < m, b < m */
static void bn_mod_add(c92_u32 *r, const c92_u32 *a, const c92_u32 *b,
                       const c92_u32 *m, unsigned int n)
{
    c92_u32 carry;
    c92_u32 borrow;
    c92_u32 s;
    c92_u32 c1;
    c92_u32 c2;
    unsigned int i;

    carry = 0UL;
    for (i = 0U; i < n; i++) {
        s = a[i] + b[i];
        c1 = (s < a[i]) ? 1UL : 0UL;
        r[i] = s + carry;
        c2 = (r[i] < s) ? 1UL : 0UL;
        carry = c1 | c2;
    }
    if (carry || bn_cmp(r, m, n) >= 0) {
        borrow = 0UL;
        for (i = 0U; i < n; i++) {
            s = r[i] - m[i];
            c1 = (r[i] < m[i]) ? 1UL : 0UL;
            c2 = (s < borrow) ? 1UL : 0UL;
            r[i] = s - borrow;
            borrow = c1 | c2;
        }
    }
}

/* r = (a - b) mod m, assuming a < m, b < m */
static void bn_mod_sub(c92_u32 *r, const c92_u32 *a, const c92_u32 *b,
                       const c92_u32 *m, unsigned int n)
{
    c92_u32 borrow;
    c92_u32 carry;
    c92_u32 s;
    c92_u32 c1;
    c92_u32 c2;
    unsigned int i;

    borrow = 0UL;
    for (i = 0U; i < n; i++) {
        s = a[i] - b[i];
        c1 = (a[i] < b[i]) ? 1UL : 0UL;
        c2 = (s < borrow) ? 1UL : 0UL;
        r[i] = s - borrow;
        borrow = c1 | c2;
    }
    if (borrow) {
        carry = 0UL;
        for (i = 0U; i < n; i++) {
            s = r[i] + m[i];
            c1 = (s < r[i]) ? 1UL : 0UL;
            r[i] = s + carry;
            c2 = (r[i] < s) ? 1UL : 0UL;
            carry = c1 | c2;
        }
    }
}

/*
 * CIOS Montgomery multiplication: r = a * b * R^(-1) mod m
 * Requires: a < m, b < m, m odd, t has length n + 2 limbs.
 * Safe to alias r with a or b.
 */
static void bn_mont_mul(c92_u32 *r, const c92_u32 *a, const c92_u32 *b,
                        const c92_u32 *m, c92_u32 n0inv,
                        unsigned int n, c92_u32 *t)
{
    unsigned int i;
    unsigned int j;
    c92_u32 lo;
    c92_u32 hi;
    c92_u32 carry;
    c92_u32 s1;
    c92_u32 s2;
    c92_u32 c1;
    c92_u32 c2;
    c92_u32 u;
    c92_u32 borrow;

    bn_zero(t, n + 2U);
    for (i = 0U; i < n; i++) {
        carry = 0UL;
        for (j = 0U; j < n; j++) {
            mul32_64(a[i], b[j], &lo, &hi);
            s1 = t[j] + lo;
            c1 = (s1 < t[j]) ? 1UL : 0UL;
            s2 = s1 + carry;
            c2 = (s2 < s1) ? 1UL : 0UL;
            t[j] = s2;
            carry = hi + c1 + c2;
        }
        s1 = t[n] + carry;
        c1 = (s1 < t[n]) ? 1UL : 0UL;
        t[n] = s1;
        t[n + 1U] = c1;

        u = t[0] * n0inv;
        mul32_64(u, m[0], &lo, &hi);
        s1 = t[0] + lo;
        c1 = (s1 < t[0]) ? 1UL : 0UL;
        carry = hi + c1;

        for (j = 1U; j < n; j++) {
            mul32_64(u, m[j], &lo, &hi);
            s1 = t[j] + lo;
            c1 = (s1 < t[j]) ? 1UL : 0UL;
            s2 = s1 + carry;
            c2 = (s2 < s1) ? 1UL : 0UL;
            t[j - 1U] = s2;
            carry = hi + c1 + c2;
        }
        s1 = t[n] + carry;
        c1 = (s1 < t[n]) ? 1UL : 0UL;
        t[n - 1U] = s1;
        t[n] = t[n + 1U] + c1;
        t[n + 1U] = 0UL;
    }

    if (t[n] != 0UL || bn_cmp(t, m, n) >= 0) {
        borrow = 0UL;
        for (i = 0U; i < n; i++) {
            s1 = t[i] - m[i];
            c1 = (t[i] < m[i]) ? 1UL : 0UL;
            c2 = (s1 < borrow) ? 1UL : 0UL;
            r[i] = s1 - borrow;
            borrow = c1 | c2;
        }
    } else {
        bn_copy(r, t, n);
    }
}

/* Compute R^2 mod m where R = 2^(32*n). */
static void bn_compute_r2(c92_u32 *r2, const c92_u32 *m, unsigned int n)
{
    unsigned int total_bits;
    unsigned int i;

    bn_zero(r2, n);
    r2[0] = 1UL;
    total_bits = n * 64U;
    for (i = 0U; i < total_bits; i++) {
        bn_mod_add(r2, r2, r2, m, n);
    }
}

/* out = base^exp mod m (exp big-endian bytes). Requires base < m, m odd. */
static void bn_modexp(c92_u32 *out, const c92_u32 *base,
                      const c92_u8 *exp, unsigned int exp_len,
                      const c92_u32 *m, unsigned int n,
                      c92_u32 *r2, c92_u32 *acc, c92_u32 *bR,
                      c92_u32 *one, c92_u32 *tmp)
{
    c92_u32 n0inv;
    unsigned int i;
    int bit;
    int started;

    n0inv = bn_mont_n0inv(m[0]);
    bn_compute_r2(r2, m, n);
    bn_zero(one, n);
    one[0] = 1UL;
    bn_mont_mul(acc, one, r2, m, n0inv, n, tmp);
    bn_mont_mul(bR, base, r2, m, n0inv, n, tmp);

    started = 0;
    for (i = 0U; i < exp_len; i++) {
        for (bit = 7; bit >= 0; bit--) {
            if (started) {
                bn_mont_mul(acc, acc, acc, m, n0inv, n, tmp);
            }
            if ((exp[i] >> bit) & 1U) {
                bn_mont_mul(acc, acc, bR, m, n0inv, n, tmp);
                started = 1;
            }
        }
    }
    bn_mont_mul(out, acc, one, m, n0inv, n, tmp);
}

/* ---------- RSA PKCS#1 v1.5 and RSASSA-PSS verification ---------- */

typedef struct {
    c92_u32 m[BN_MAX_LIMBS];
    c92_u32 s[BN_MAX_LIMBS];
    c92_u32 r2[BN_MAX_LIMBS];
    c92_u32 acc[BN_MAX_LIMBS];
    c92_u32 bR[BN_MAX_LIMBS];
    c92_u32 one[BN_MAX_LIMBS];
    c92_u32 tmp[BN_MAX_LIMBS + 2U];
    c92_u8  em[BN_MAX_BYTES];
    c92_u8  db[BN_MAX_BYTES];
} RSA_WORK;

static int rsa_raw_verify(const c92_u8 *n_be, unsigned int n_len,
                          const c92_u8 *e_be, unsigned int e_len,
                          const c92_u8 *sig, unsigned int sig_len,
                          RSA_WORK *w, unsigned int *out_k)
{
    unsigned int k;
    unsigned int nlimbs;

    while (n_len > 0U && *n_be == 0U) {
        n_be++;
        n_len--;
    }
    while (e_len > 0U && *e_be == 0U) {
        e_be++;
        e_len--;
    }
    if (n_len < 64U || n_len > BN_MAX_BYTES || e_len == 0U || e_len > 16U) {
        return X509_ERR_UNSUPPORTED;
    }
    if ((n_be[n_len - 1U] & 1U) == 0U) {
        return X509_ERR_SIG_INVALID;
    }
    if (sig_len > n_len) {
        return X509_ERR_SIG_INVALID;
    }
    k = n_len;
    nlimbs = (k + 3U) >> 2;
    if (nlimbs > BN_MAX_LIMBS) {
        return X509_ERR_UNSUPPORTED;
    }

    bn_from_be(w->m, nlimbs, n_be, n_len);
    bn_from_be(w->s, nlimbs, sig, sig_len);
    if (bn_cmp(w->s, w->m, nlimbs) >= 0) {
        return X509_ERR_SIG_INVALID;
    }

    bn_modexp(w->s, w->s, e_be, e_len, w->m, nlimbs,
              w->r2, w->acc, w->bR, w->one, w->tmp);
    bn_to_be(w->em, k, w->s, nlimbs);
    *out_k = k;
    return X509_OK;
}

static const c92_u8 DIGESTINFO_SHA256[19] = {
    0x30U, 0x31U, 0x30U, 0x0DU, 0x06U, 0x09U, 0x60U, 0x86U, 0x48U, 0x01U,
    0x65U, 0x03U, 0x04U, 0x02U, 0x01U, 0x05U, 0x00U, 0x04U, 0x20U
};

static const c92_u8 DIGESTINFO_SHA384[19] = {
    0x30U, 0x41U, 0x30U, 0x0DU, 0x06U, 0x09U, 0x60U, 0x86U, 0x48U, 0x01U,
    0x65U, 0x03U, 0x04U, 0x02U, 0x02U, 0x05U, 0x00U, 0x04U, 0x30U
};

static const c92_u8 DIGESTINFO_SHA512[19] = {
    0x30U, 0x51U, 0x30U, 0x0DU, 0x06U, 0x09U, 0x60U, 0x86U, 0x48U, 0x01U,
    0x65U, 0x03U, 0x04U, 0x02U, 0x03U, 0x05U, 0x00U, 0x04U, 0x40U
};

int x509_rsa_verify_pkcs1(const c92_u8 *n, unsigned int n_len,
                          const c92_u8 *e, unsigned int e_len,
                          const c92_u8 *sig, unsigned int sig_len,
                          int hash_alg,
                          const c92_u8 *digest, unsigned int digest_len)
{
    X509_ALLOC al;
    RSA_WORK *w;
    unsigned int k;
    unsigned int hlen;
    unsigned int di_len;
    unsigned int pad_end;
    unsigned int i;
    const c92_u8 *di;
    int rc;

    hlen = hash_len_of(hash_alg);
    if (hlen == 0U || digest_len != hlen) {
        return X509_ERR_UNSUPPORTED;
    }
    if (hash_alg == X509_HASH_SHA256) {
        di = DIGESTINFO_SHA256;
    } else if (hash_alg == X509_HASH_SHA384) {
        di = DIGESTINFO_SHA384;
    } else {
        di = DIGESTINFO_SHA512;
    }
    di_len = 19U;

    w = (RSA_WORK *)x509_alloc(&al, (unsigned int)sizeof(RSA_WORK));
    if (w == NULL) {
        return X509_ERR_MEM;
    }

    rc = rsa_raw_verify(n, n_len, e, e_len, sig, sig_len, w, &k);
    if (rc != X509_OK) {
        x509_free(&al);
        return rc;
    }

    if (k < di_len + hlen + 11U) {
        x509_free(&al);
        return X509_ERR_SIG_INVALID;
    }
    if (w->em[0] != 0x00U || w->em[1] != 0x01U) {
        x509_free(&al);
        return X509_ERR_SIG_INVALID;
    }
    pad_end = k - di_len - hlen - 1U;
    for (i = 2U; i < pad_end; i++) {
        if (w->em[i] != 0xFFU) {
            x509_free(&al);
            return X509_ERR_SIG_INVALID;
        }
    }
    if (w->em[pad_end] != 0x00U) {
        x509_free(&al);
        return X509_ERR_SIG_INVALID;
    }
    if (memcmp(w->em + pad_end + 1U, di, di_len) != 0 ||
        memcmp(w->em + pad_end + 1U + di_len, digest, hlen) != 0) {
        x509_free(&al);
        return X509_ERR_SIG_INVALID;
    }

    x509_free(&al);
    return X509_OK;
}

static int mgf1_xor(c92_u8 *buf, unsigned int buf_len,
                    int hash_alg, const c92_u8 *seed, unsigned int seed_len)
{
    c92_u8 tmp[68];
    c92_u8 block[64];
    c92_u32 ctr;
    unsigned int hlen;
    unsigned int pos;
    unsigned int take;
    unsigned int i;

    hlen = hash_len_of(hash_alg);
    if (hlen == 0U || seed_len > 64U) {
        return X509_ERR_UNSUPPORTED;
    }
    memcpy(tmp, seed, seed_len);
    ctr = 0UL;
    pos = 0U;
    while (pos < buf_len) {
        tmp[seed_len]      = (c92_u8)((ctr >> 24) & 0xFFUL);
        tmp[seed_len + 1U] = (c92_u8)((ctr >> 16) & 0xFFUL);
        tmp[seed_len + 2U] = (c92_u8)((ctr >> 8)  & 0xFFUL);
        tmp[seed_len + 3U] = (c92_u8)(ctr & 0xFFUL);
        hash_compute(hash_alg, tmp, seed_len + 4U, block);
        take = buf_len - pos;
        if (take > hlen) {
            take = hlen;
        }
        for (i = 0U; i < take; i++) {
            buf[pos + i] = (c92_u8)(buf[pos + i] ^ block[i]);
        }
        pos += take;
        ctr++;
    }
    return X509_OK;
}

int x509_rsa_verify_pss(const c92_u8 *n, unsigned int n_len,
                        const c92_u8 *e, unsigned int e_len,
                        const c92_u8 *sig, unsigned int sig_len,
                        int hash_alg, int mgf_hash, int salt_len,
                        const c92_u8 *digest, unsigned int digest_len)
{
    X509_ALLOC al;
    RSA_WORK *w;
    unsigned int k;
    unsigned int hlen;
    unsigned int db_len;
    unsigned int zero_len;
    unsigned int slen;
    unsigned int i;
    unsigned int mod_bits;
    unsigned int top_mask;
    c92_u8 mprime[8 + 64 + 128];
    c92_u8 h2[64];
    int rc;

    hlen = hash_len_of(hash_alg);
    if (hlen == 0U || digest_len != hlen || hash_len_of(mgf_hash) == 0U) {
        return X509_ERR_UNSUPPORTED;
    }
    if (salt_len < 0) {
        salt_len = (int)hlen;
    }
    slen = (unsigned int)salt_len;
    if (slen > 128U) {
        return X509_ERR_UNSUPPORTED;
    }

    w = (RSA_WORK *)x509_alloc(&al, (unsigned int)sizeof(RSA_WORK));
    if (w == NULL) {
        return X509_ERR_MEM;
    }

    rc = rsa_raw_verify(n, n_len, e, e_len, sig, sig_len, w, &k);
    if (rc != X509_OK) {
        x509_free(&al);
        return rc;
    }

    if (k < hlen + slen + 2U) {
        x509_free(&al);
        return X509_ERR_SIG_INVALID;
    }
    if (w->em[k - 1U] != 0xBCU) {
        x509_free(&al);
        return X509_ERR_SIG_INVALID;
    }

    /* Check leftmost unused bits of EM (for RSA modulus sizes divisible by 8, 1 bit) */
    while (n_len > 0U && *n == 0U) {
        n++;
        n_len--;
    }
    mod_bits = (n_len - 1U) * 8U;
    i = (unsigned int)n[0];
    while (i != 0U) {
        mod_bits++;
        i >>= 1;
    }
    top_mask = (8U * k > mod_bits - 1U)
        ? ((0xFFU << (8U - ((8U * k) - (mod_bits - 1U)))) & 0xFFU)
        : 0U;
    if ((w->em[0] & top_mask) != 0U) {
        x509_free(&al);
        return X509_ERR_SIG_INVALID;
    }

    db_len = k - hlen - 1U;
    memcpy(w->db, w->em, db_len);
    rc = mgf1_xor(w->db, db_len, mgf_hash, w->em + db_len, hlen);
    if (rc != X509_OK) {
        x509_free(&al);
        return rc;
    }
    w->db[0] = (c92_u8)(w->db[0] & (c92_u8)(~top_mask));

    zero_len = db_len - slen - 1U;
    for (i = 0U; i < zero_len; i++) {
        if (w->db[i] != 0x00U) {
            x509_free(&al);
            return X509_ERR_SIG_INVALID;
        }
    }
    if (w->db[zero_len] != 0x01U) {
        x509_free(&al);
        return X509_ERR_SIG_INVALID;
    }

    memset(mprime, 0, 8U);
    memcpy(mprime + 8U, digest, hlen);
    memcpy(mprime + 8U + hlen, w->db + zero_len + 1U, slen);
    hash_compute(hash_alg, mprime, 8U + hlen + slen, h2);

    rc = (memcmp(h2, w->em + db_len, hlen) == 0) ? X509_OK : X509_ERR_SIG_INVALID;
    x509_free(&al);
    return rc;
}

/* ---------- Generic Prime-Curve ECDSA (P-256 & P-384) ---------- */

typedef struct {
    unsigned int nlimbs;
    unsigned int nbytes;
    const c92_u8 *p;
    const c92_u8 *b;
    const c92_u8 *n;
    const c92_u8 *gx;
    const c92_u8 *gy;
} EC_CURVE;

static const c92_u8 P256_P[32] = {
    0xFFU,0xFFU,0xFFU,0xFFU,0x00U,0x00U,0x00U,0x01U,
    0x00U,0x00U,0x00U,0x00U,0x00U,0x00U,0x00U,0x00U,
    0x00U,0x00U,0x00U,0x00U,0xFFU,0xFFU,0xFFU,0xFFU,
    0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU
};
static const c92_u8 P256_B[32] = {
    0x5AU,0xC6U,0x35U,0xD8U,0xAAU,0x3AU,0x93U,0xE7U,
    0xB3U,0xEBU,0xBDU,0x55U,0x76U,0x98U,0x86U,0xBCU,
    0x65U,0x1DU,0x06U,0xB0U,0xCCU,0x53U,0xB0U,0xF6U,
    0x3BU,0xCEU,0x3CU,0x3EU,0x27U,0xD2U,0x60U,0x4BU
};
static const c92_u8 P256_N[32] = {
    0xFFU,0xFFU,0xFFU,0xFFU,0x00U,0x00U,0x00U,0x00U,
    0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
    0xBCU,0xE6U,0xFAU,0xADU,0xA7U,0x17U,0x9EU,0x84U,
    0xF3U,0xB9U,0xCAU,0xC2U,0xFCU,0x63U,0x25U,0x51U
};
static const c92_u8 P256_GX[32] = {
    0x6BU,0x17U,0xD1U,0xF2U,0xE1U,0x2CU,0x42U,0x47U,
    0xF8U,0xBCU,0xE6U,0xE5U,0x63U,0xA4U,0x40U,0xF2U,
    0x77U,0x03U,0x7DU,0x81U,0x2DU,0xEBU,0x33U,0xA0U,
    0xF4U,0xA1U,0x39U,0x45U,0xD8U,0x98U,0xC2U,0x96U
};
static const c92_u8 P256_GY[32] = {
    0x4FU,0xE3U,0x42U,0xE2U,0xFEU,0x1AU,0x7FU,0x9BU,
    0x8EU,0xE7U,0xEBU,0x4AU,0x7CU,0x0FU,0x9EU,0x16U,
    0x2BU,0xCEU,0x33U,0x57U,0x6BU,0x31U,0x5EU,0xCEU,
    0xCBU,0xB6U,0x40U,0x68U,0x37U,0xBFU,0x51U,0xF5U
};

static const c92_u8 P384_P[48] = {
    0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
    0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
    0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
    0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFEU,
    0xFFU,0xFFU,0xFFU,0xFFU,0x00U,0x00U,0x00U,0x00U,
    0x00U,0x00U,0x00U,0x00U,0xFFU,0xFFU,0xFFU,0xFFU
};
static const c92_u8 P384_B[48] = {
    0xB3U,0x31U,0x2FU,0xA7U,0xE2U,0x3EU,0xE7U,0xE4U,
    0x98U,0x8EU,0x05U,0x6BU,0xE3U,0xF8U,0x2DU,0x19U,
    0x18U,0x1DU,0x9CU,0x6EU,0xFEU,0x81U,0x41U,0x12U,
    0x03U,0x14U,0x08U,0x8FU,0x50U,0x13U,0x87U,0x5AU,
    0xC6U,0x56U,0x39U,0x8DU,0x8AU,0x2EU,0xD1U,0x9DU,
    0x2AU,0x85U,0xC8U,0xEDU,0xD3U,0xECU,0x2AU,0xEFU
};
static const c92_u8 P384_N[48] = {
    0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
    0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
    0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
    0xC7U,0x63U,0x4DU,0x81U,0xF4U,0x37U,0x2DU,0xDFU,
    0x58U,0x1AU,0x0DU,0xB2U,0x48U,0xB0U,0xA7U,0x7AU,
    0xECU,0xECU,0x19U,0x6AU,0xCCU,0xC5U,0x29U,0x73U
};
static const c92_u8 P384_GX[48] = {
    0xAAU,0x87U,0xCAU,0x22U,0xBEU,0x8BU,0x05U,0x37U,
    0x8EU,0xB1U,0xC7U,0x1EU,0xF3U,0x20U,0xADU,0x74U,
    0x6EU,0x1DU,0x3BU,0x62U,0x8BU,0xA7U,0x9BU,0x98U,
    0x59U,0xF7U,0x41U,0xE0U,0x82U,0x54U,0x2AU,0x38U,
    0x55U,0x02U,0xF2U,0x5DU,0xBFU,0x55U,0x29U,0x6CU,
    0x3AU,0x54U,0x5EU,0x38U,0x72U,0x76U,0x0AU,0xB7U
};
static const c92_u8 P384_GY[48] = {
    0x36U,0x17U,0xDEU,0x4AU,0x96U,0x26U,0x2CU,0x6FU,
    0x5DU,0x9EU,0x98U,0xBFU,0x92U,0x92U,0xDCU,0x29U,
    0xF8U,0xF4U,0x1DU,0xBDU,0x28U,0x9AU,0x14U,0x7CU,
    0xE9U,0xDAU,0x31U,0x13U,0xB5U,0xF0U,0xB8U,0xC0U,
    0x0AU,0x60U,0xB1U,0xCEU,0x1DU,0x7EU,0x81U,0x9DU,
    0x7AU,0x43U,0x1DU,0x7CU,0x90U,0xEAU,0x0EU,0x5FU
};

typedef struct {
    c92_u32 x[EC_MAX_LIMBS];
    c92_u32 y[EC_MAX_LIMBS];
    c92_u32 z[EC_MAX_LIMBS];
    int inf;
} EC_JAC;

typedef struct {
    c92_u32 p[EC_MAX_LIMBS];
    c92_u32 p0inv;
    c92_u32 r2[EC_MAX_LIMBS];
    c92_u32 t[EC_MAX_LIMBS + 2U];
    unsigned int n;
} EC_MOD;

static void ec_fp_mul(const EC_MOD *fm, c92_u32 *r, const c92_u32 *a, const c92_u32 *b, c92_u32 *t)
{
    bn_mont_mul(r, a, b, fm->p, fm->p0inv, fm->n, t);
}

static void ec_fp_add(const EC_MOD *fm, c92_u32 *r, const c92_u32 *a, const c92_u32 *b)
{
    bn_mod_add(r, a, b, fm->p, fm->n);
}

static void ec_fp_sub(const EC_MOD *fm, c92_u32 *r, const c92_u32 *a, const c92_u32 *b)
{
    bn_mod_sub(r, a, b, fm->p, fm->n);
}

/* Jacobian point doubling for curves with a = -3 (P-256 and P-384). */
static void ec_jac_double(const EC_MOD *fm, EC_JAC *r, const EC_JAC *p)
{
    c92_u32 delta[EC_MAX_LIMBS];
    c92_u32 gamma[EC_MAX_LIMBS];
    c92_u32 beta[EC_MAX_LIMBS];
    c92_u32 alpha[EC_MAX_LIMBS];
    c92_u32 t1[EC_MAX_LIMBS];
    c92_u32 t2[EC_MAX_LIMBS];
    c92_u32 tmp[EC_MAX_LIMBS + 2U];
    EC_JAC out;

    if (p->inf || bn_is_zero(p->y, fm->n)) {
        r->inf = 1;
        return;
    }

    ec_fp_mul(fm, delta, p->z, p->z, tmp);
    ec_fp_mul(fm, gamma, p->y, p->y, tmp);
    ec_fp_mul(fm, beta, p->x, gamma, tmp);

    ec_fp_sub(fm, t1, p->x, delta);
    ec_fp_add(fm, t2, p->x, delta);
    ec_fp_mul(fm, t1, t1, t2, tmp);
    ec_fp_add(fm, alpha, t1, t1);
    ec_fp_add(fm, alpha, alpha, t1);

    /* X3 = alpha^2 - 8*beta */
    ec_fp_mul(fm, out.x, alpha, alpha, tmp);
    ec_fp_add(fm, t1, beta, beta);
    ec_fp_add(fm, t1, t1, t1); /* 4*beta */
    ec_fp_add(fm, t2, t1, t1); /* 8*beta */
    ec_fp_sub(fm, out.x, out.x, t2);

    /* Z3 = (Y + Z)^2 - gamma - delta */
    ec_fp_add(fm, t2, p->y, p->z);
    ec_fp_mul(fm, out.z, t2, t2, tmp);
    ec_fp_sub(fm, out.z, out.z, gamma);
    ec_fp_sub(fm, out.z, out.z, delta);

    /* Y3 = alpha * (4*beta - X3) - 8*gamma^2 */
    ec_fp_sub(fm, t1, t1, out.x);
    ec_fp_mul(fm, out.y, alpha, t1, tmp);
    ec_fp_mul(fm, t2, gamma, gamma, tmp);
    ec_fp_add(fm, t2, t2, t2);
    ec_fp_add(fm, t2, t2, t2);
    ec_fp_add(fm, t2, t2, t2);
    ec_fp_sub(fm, out.y, out.y, t2);

    out.inf = 0;
    *r = out;
}

static void ec_jac_add(const EC_MOD *fm, EC_JAC *r, const EC_JAC *p, const EC_JAC *q)
{
    c92_u32 z1z1[EC_MAX_LIMBS];
    c92_u32 z2z2[EC_MAX_LIMBS];
    c92_u32 u1[EC_MAX_LIMBS];
    c92_u32 u2[EC_MAX_LIMBS];
    c92_u32 s1[EC_MAX_LIMBS];
    c92_u32 s2[EC_MAX_LIMBS];
    c92_u32 h[EC_MAX_LIMBS];
    c92_u32 rr[EC_MAX_LIMBS];
    c92_u32 hh[EC_MAX_LIMBS];
    c92_u32 hhh[EC_MAX_LIMBS];
    c92_u32 v[EC_MAX_LIMBS];
    c92_u32 t1[EC_MAX_LIMBS];
    c92_u32 tmp[EC_MAX_LIMBS + 2U];
    EC_JAC out;

    if (p->inf) {
        *r = *q;
        return;
    }
    if (q->inf) {
        *r = *p;
        return;
    }

    ec_fp_mul(fm, z1z1, p->z, p->z, tmp);
    ec_fp_mul(fm, z2z2, q->z, q->z, tmp);
    ec_fp_mul(fm, u1, p->x, z2z2, tmp);
    ec_fp_mul(fm, u2, q->x, z1z1, tmp);
    ec_fp_mul(fm, s1, p->y, q->z, tmp);
    ec_fp_mul(fm, s1, s1, z2z2, tmp);
    ec_fp_mul(fm, s2, q->y, p->z, tmp);
    ec_fp_mul(fm, s2, s2, z1z1, tmp);

    ec_fp_sub(fm, h, u2, u1);
    ec_fp_sub(fm, rr, s2, s1);
    if (bn_is_zero(h, fm->n)) {
        if (bn_is_zero(rr, fm->n)) {
            ec_jac_double(fm, r, p);
        } else {
            r->inf = 1;
        }
        return;
    }

    ec_fp_mul(fm, hh, h, h, tmp);
    ec_fp_mul(fm, hhh, h, hh, tmp);
    ec_fp_mul(fm, v, u1, hh, tmp);

    ec_fp_mul(fm, out.x, rr, rr, tmp);
    ec_fp_sub(fm, out.x, out.x, hhh);
    ec_fp_add(fm, t1, v, v);
    ec_fp_sub(fm, out.x, out.x, t1);

    ec_fp_sub(fm, t1, v, out.x);
    ec_fp_mul(fm, out.y, rr, t1, tmp);
    ec_fp_mul(fm, t1, s1, hhh, tmp);
    ec_fp_sub(fm, out.y, out.y, t1);

    ec_fp_mul(fm, out.z, p->z, q->z, tmp);
    ec_fp_mul(fm, out.z, out.z, h, tmp);
    out.inf = 0;
    *r = out;
}

static void ec_jac_mul(const EC_MOD *fm, EC_JAC *r,
                       const c92_u32 *k, const EC_JAC *p)
{
    EC_JAC acc;
    int i;
    int bit;
    int started;

    acc.inf = 1;
    started = 0;
    for (i = (int)fm->n - 1; i >= 0; i--) {
        for (bit = 31; bit >= 0; bit--) {
            if (started) {
                ec_jac_double(fm, &acc, &acc);
            }
            if ((k[i] >> (unsigned int)bit) & 1UL) {
                if (!started) {
                    acc = *p;
                    started = 1;
                } else {
                    ec_jac_add(fm, &acc, &acc, p);
                }
            }
        }
    }
    *r = acc;
}

static void ec_fp_inv(const EC_MOD *fm, c92_u32 *out, const c92_u32 *x)
{
    c92_u32 pm2[EC_MAX_LIMBS];
    c92_u8 pm2_be[48];
    c92_u32 r2[EC_MAX_LIMBS];
    c92_u32 acc[EC_MAX_LIMBS];
    c92_u32 bR[EC_MAX_LIMBS];
    c92_u32 one[EC_MAX_LIMBS];
    c92_u32 tmp[EC_MAX_LIMBS + 2U];

    bn_copy(pm2, fm->p, fm->n);
    pm2[0] -= 2UL; /* safe: p ends in ...FFFFFFFF for P-256/P-384 and odd > 3 for n */
    bn_to_be(pm2_be, fm->n * 4U, pm2, fm->n);
    bn_modexp(out, x, pm2_be, fm->n * 4U, fm->p, fm->n,
              r2, acc, bR, one, tmp);
}

/* Minimal DER reader for ECDSA (r, s) and X.509 parsing */
typedef struct {
    unsigned int tag;
    const c92_u8 *val;
    unsigned int len;
    unsigned int total;
} DER_TLV;

static int der_read_tlv(const c92_u8 *buf, unsigned int avail, DER_TLV *out)
{
    unsigned int pos;
    unsigned int len;
    unsigned int nlen;
    unsigned int i;

    if (avail < 2U) {
        return X509_ERR_DER;
    }
    out->tag = (unsigned int)buf[0];
    pos = 1U;
    if ((buf[pos] & 0x80U) == 0U) {
        len = (unsigned int)buf[pos++];
    } else {
        nlen = (unsigned int)(buf[pos++] & 0x7FU);
        if (nlen == 0U || nlen > 4U || avail < pos + nlen) {
            return X509_ERR_DER;
        }
        len = 0U;
        for (i = 0U; i < nlen; i++) {
            if (i == 0U && buf[pos + i] == 0U) {
                return X509_ERR_DER;
            }
            if (len > 0x00FFFFFFUL) {
                return X509_ERR_DER;
            }
            len = (len << 8) | (unsigned int)buf[pos + i];
        }
        pos += nlen;
        if (len < 128U) {
            return X509_ERR_DER;
        }
    }
    if (len > avail - pos) {
        return X509_ERR_DER;
    }
    out->val = buf + pos;
    out->len = len;
    out->total = pos + len;
    return X509_OK;
}

static int der_parse_ec_int(const c92_u8 *val, unsigned int len,
                            c92_u32 *out, unsigned int nlimbs, unsigned int nbytes)
{
    if (len == 0U || (val[0] & 0x80U) != 0U) {
        return X509_ERR_SIG_INVALID;
    }
    if (len > 1U && val[0] == 0U && (val[1] & 0x80U) == 0U) {
        return X509_ERR_SIG_INVALID;
    }
    if (len > 1U && val[0] == 0U) {
        val++;
        len--;
    }
    if (len == 0U || len > nbytes) {
        return X509_ERR_SIG_INVALID;
    }
    bn_from_be(out, nlimbs, val, len);
    return X509_OK;
}

int x509_ecdsa_verify(int key_type,
                      const c92_u8 *pub_pt, unsigned int pub_pt_len,
                      const c92_u8 *hash, unsigned int hash_len,
                      const c92_u8 *der_sig, unsigned int der_sig_len)
{
    EC_CURVE cv;
    EC_MOD fm;
    EC_MOD nm;
    DER_TLV seq;
    DER_TLV rt;
    DER_TLV st;
    c92_u32 r[EC_MAX_LIMBS];
    c92_u32 s[EC_MAX_LIMBS];
    c92_u32 z[EC_MAX_LIMBS];
    c92_u32 w[EC_MAX_LIMBS];
    c92_u32 u1[EC_MAX_LIMBS];
    c92_u32 u2[EC_MAX_LIMBS];
    c92_u32 qx[EC_MAX_LIMBS];
    c92_u32 qy[EC_MAX_LIMBS];
    c92_u32 b_mont[EC_MAX_LIMBS];
    c92_u32 three[EC_MAX_LIMBS];
    c92_u32 lhs[EC_MAX_LIMBS];
    c92_u32 rhs[EC_MAX_LIMBS];
    c92_u32 one[EC_MAX_LIMBS];
    c92_u32 tmp[EC_MAX_LIMBS + 2U];
    EC_JAC g_pt;
    EC_JAC q_pt;
    EC_JAC p1;
    EC_JAC p2;
    unsigned int n;
    unsigned int nb;
    unsigned int take;

    if (key_type == X509_KEY_EC_P256) {
        cv.nlimbs = 8U; cv.nbytes = 32U;
        cv.p = P256_P; cv.b = P256_B; cv.n = P256_N;
        cv.gx = P256_GX; cv.gy = P256_GY;
    } else if (key_type == X509_KEY_EC_P384) {
        cv.nlimbs = 12U; cv.nbytes = 48U;
        cv.p = P384_P; cv.b = P384_B; cv.n = P384_N;
        cv.gx = P384_GX; cv.gy = P384_GY;
    } else {
        return X509_ERR_UNSUPPORTED;
    }

    n = cv.nlimbs;
    nb = cv.nbytes;
    if (pub_pt == NULL || pub_pt_len != 1U + 2U * nb || pub_pt[0] != 0x04U) {
        return X509_ERR_UNSUPPORTED;
    }

    /* Parse DER SEQUENCE { r INTEGER, s INTEGER } */
    if (der_read_tlv(der_sig, der_sig_len, &seq) != X509_OK ||
        seq.tag != 0x30U || seq.total != der_sig_len) {
        return X509_ERR_SIG_INVALID;
    }
    if (der_read_tlv(seq.val, seq.len, &rt) != X509_OK || rt.tag != 0x02U) {
        return X509_ERR_SIG_INVALID;
    }
    if (der_read_tlv(seq.val + rt.total, seq.len - rt.total, &st) != X509_OK ||
        st.tag != 0x02U || rt.total + st.total != seq.len) {
        return X509_ERR_SIG_INVALID;
    }
    if (der_parse_ec_int(rt.val, rt.len, r, n, nb) != X509_OK ||
        der_parse_ec_int(st.val, st.len, s, n, nb) != X509_OK) {
        return X509_ERR_SIG_INVALID;
    }

    fm.n = n;
    bn_from_be(fm.p, n, cv.p, nb);
    fm.p0inv = bn_mont_n0inv(fm.p[0]);
    bn_compute_r2(fm.r2, fm.p, n);

    nm.n = n;
    bn_from_be(nm.p, n, cv.n, nb);
    nm.p0inv = bn_mont_n0inv(nm.p[0]);
    bn_compute_r2(nm.r2, nm.p, n);

    if (bn_is_zero(r, n) || bn_cmp(r, nm.p, n) >= 0 ||
        bn_is_zero(s, n) || bn_cmp(s, nm.p, n) >= 0) {
        return X509_ERR_SIG_INVALID;
    }

    /* Decode and validate Q on curve: y^2 == x^3 - 3x + b (mod p) */
    bn_from_be(qx, n, pub_pt + 1U, nb);
    bn_from_be(qy, n, pub_pt + 1U + nb, nb);
    if (bn_cmp(qx, fm.p, n) >= 0 || bn_cmp(qy, fm.p, n) >= 0) {
        return X509_ERR_SIG_INVALID;
    }
    bn_mont_mul(q_pt.x, qx, fm.r2, fm.p, fm.p0inv, n, tmp);
    bn_mont_mul(q_pt.y, qy, fm.r2, fm.p, fm.p0inv, n, tmp);
    bn_zero(one, n); one[0] = 1UL;
    bn_mont_mul(q_pt.z, one, fm.r2, fm.p, fm.p0inv, n, tmp);
    q_pt.inf = 0;

    bn_from_be(rhs, n, cv.b, nb);
    bn_mont_mul(b_mont, rhs, fm.r2, fm.p, fm.p0inv, n, tmp);
    ec_fp_mul(&fm, lhs, q_pt.y, q_pt.y, tmp);
    ec_fp_mul(&fm, rhs, q_pt.x, q_pt.x, tmp);
    ec_fp_mul(&fm, rhs, rhs, q_pt.x, tmp);
    ec_fp_add(&fm, three, q_pt.x, q_pt.x);
    ec_fp_add(&fm, three, three, q_pt.x);
    ec_fp_sub(&fm, rhs, rhs, three);
    ec_fp_add(&fm, rhs, rhs, b_mont);
    if (bn_cmp(lhs, rhs, n) != 0) {
        return X509_ERR_SIG_INVALID;
    }

    /* z = leftmost nbytes of hash (mod n) */
    take = (hash_len > nb) ? nb : hash_len;
    bn_from_be(z, n, hash, take);
    if (bn_cmp(z, nm.p, n) >= 0) {
        bn_mod_sub(z, z, nm.p, nm.p, n);
    }

    /* w = s^(-1) mod n; u1 = z*w mod n; u2 = r*w mod n */
    ec_fp_inv(&nm, w, s);
    bn_mont_mul(lhs, z, nm.r2, nm.p, nm.p0inv, n, tmp);
    bn_mont_mul(rhs, w, nm.r2, nm.p, nm.p0inv, n, tmp);
    bn_mont_mul(u1, lhs, rhs, nm.p, nm.p0inv, n, tmp);
    bn_mont_mul(u1, u1, one, nm.p, nm.p0inv, n, tmp);

    bn_mont_mul(lhs, r, nm.r2, nm.p, nm.p0inv, n, tmp);
    bn_mont_mul(u2, lhs, rhs, nm.p, nm.p0inv, n, tmp);
    bn_mont_mul(u2, u2, one, nm.p, nm.p0inv, n, tmp);

    /* G in Montgomery form */
    bn_from_be(lhs, n, cv.gx, nb);
    bn_from_be(rhs, n, cv.gy, nb);
    bn_mont_mul(g_pt.x, lhs, fm.r2, fm.p, fm.p0inv, n, tmp);
    bn_mont_mul(g_pt.y, rhs, fm.r2, fm.p, fm.p0inv, n, tmp);
    bn_copy(g_pt.z, q_pt.z, n);
    g_pt.inf = 0;

    ec_jac_mul(&fm, &p1, u1, &g_pt);
    ec_jac_mul(&fm, &p2, u2, &q_pt);
    ec_jac_add(&fm, &p1, &p1, &p2);
    if (p1.inf) {
        return X509_ERR_SIG_INVALID;
    }

    /* Convert Z from Montgomery, invert mod p, compute x = X/Z^2 mod p */
    bn_mont_mul(lhs, p1.z, one, fm.p, fm.p0inv, n, tmp);
    ec_fp_inv(&fm, rhs, lhs);
    bn_mont_mul(rhs, rhs, fm.r2, fm.p, fm.p0inv, n, tmp);
    ec_fp_mul(&fm, rhs, rhs, rhs, tmp);
    ec_fp_mul(&fm, lhs, p1.x, rhs, tmp);
    bn_mont_mul(lhs, lhs, one, fm.p, fm.p0inv, n, tmp);
    if (bn_cmp(lhs, nm.p, n) >= 0) {
        bn_mod_sub(lhs, lhs, nm.p, nm.p, n);
    }

    return (bn_cmp(lhs, r, n) == 0) ? X509_OK : X509_ERR_SIG_INVALID;
}

/* ---------- OID tables ---------- */

static int oid_eq(const DER_TLV *t, const c92_u8 *oid, unsigned int oid_len)
{
    return (t->tag == 0x06U && t->len == oid_len && memcmp(t->val, oid, oid_len) == 0);
}

static const c92_u8 OID_RSA_ENC[]     = { 0x2AU,0x86U,0x48U,0x86U,0xF7U,0x0DU,0x01U,0x01U,0x01U };
static const c92_u8 OID_RSA_PSS[]     = { 0x2AU,0x86U,0x48U,0x86U,0xF7U,0x0DU,0x01U,0x01U,0x0AU };
static const c92_u8 OID_MGF1[]        = { 0x2AU,0x86U,0x48U,0x86U,0xF7U,0x0DU,0x01U,0x01U,0x08U };
static const c92_u8 OID_RSA_SHA256[]  = { 0x2AU,0x86U,0x48U,0x86U,0xF7U,0x0DU,0x01U,0x01U,0x0BU };
static const c92_u8 OID_RSA_SHA384[]  = { 0x2AU,0x86U,0x48U,0x86U,0xF7U,0x0DU,0x01U,0x01U,0x0CU };
static const c92_u8 OID_RSA_SHA512[]  = { 0x2AU,0x86U,0x48U,0x86U,0xF7U,0x0DU,0x01U,0x01U,0x0DU };
static const c92_u8 OID_EC_PUBKEY[]   = { 0x2AU,0x86U,0x48U,0xCEU,0x3DU,0x02U,0x01U };
static const c92_u8 OID_PRIME256V1[]  = { 0x2AU,0x86U,0x48U,0xCEU,0x3DU,0x03U,0x01U,0x07U };
static const c92_u8 OID_SECP384R1[]   = { 0x2BU,0x81U,0x04U,0x00U,0x22U };
static const c92_u8 OID_ECDSA_SHA256[]= { 0x2AU,0x86U,0x48U,0xCEU,0x3DU,0x04U,0x03U,0x02U };
static const c92_u8 OID_ECDSA_SHA384[]= { 0x2AU,0x86U,0x48U,0xCEU,0x3DU,0x04U,0x03U,0x03U };
static const c92_u8 OID_ECDSA_SHA512[]= { 0x2AU,0x86U,0x48U,0xCEU,0x3DU,0x04U,0x03U,0x04U };
static const c92_u8 OID_ED25519[]     = { 0x2BU,0x65U,0x70U };
static const c92_u8 OID_SHA256[]      = { 0x60U,0x86U,0x48U,0x01U,0x65U,0x03U,0x04U,0x02U,0x01U };
static const c92_u8 OID_SHA384[]      = { 0x60U,0x86U,0x48U,0x01U,0x65U,0x03U,0x04U,0x02U,0x02U };
static const c92_u8 OID_SHA512[]      = { 0x60U,0x86U,0x48U,0x01U,0x65U,0x03U,0x04U,0x02U,0x03U };
static const c92_u8 OID_EXT_KU[]      = { 0x55U,0x1DU,0x0FU };
static const c92_u8 OID_EXT_SAN[]     = { 0x55U,0x1DU,0x11U };
static const c92_u8 OID_EXT_BC[]      = { 0x55U,0x1DU,0x13U };
static const c92_u8 OID_AT_CN[]       = { 0x55U,0x04U,0x03U };

static int parse_hash_oid(const DER_TLV *oid)
{
    if (oid_eq(oid, OID_SHA256, (unsigned int)sizeof(OID_SHA256))) return X509_HASH_SHA256;
    if (oid_eq(oid, OID_SHA384, (unsigned int)sizeof(OID_SHA384))) return X509_HASH_SHA384;
    if (oid_eq(oid, OID_SHA512, (unsigned int)sizeof(OID_SHA512))) return X509_HASH_SHA512;
    return 0;
}

static int parse_small_uint(const DER_TLV *t, int *out)
{
    int v;
    unsigned int i;
    if (t->tag != 0x02U || t->len == 0U || t->len > 3U) {
        return X509_ERR_DER;
    }
    v = 0;
    for (i = 0U; i < t->len; i++) {
        v = (v << 8) | (int)t->val[i];
    }
    *out = v;
    return X509_OK;
}

static int parse_sig_alg(const DER_TLV *alg_seq, int *out_alg,
                         int *pss_hash, int *pss_mgf_hash, int *pss_salt_len)
{
    DER_TLV oid;
    DER_TLV params;
    DER_TLV p;
    DER_TLV inner;
    DER_TLV inner2;
    unsigned int pos;

    *out_alg = X509_ALG_UNKNOWN;
    *pss_hash = X509_HASH_SHA256;
    *pss_mgf_hash = X509_HASH_SHA256;
    *pss_salt_len = 20;

    if (alg_seq->tag != 0x30U) return X509_ERR_DER;
    if (der_read_tlv(alg_seq->val, alg_seq->len, &oid) != X509_OK) return X509_ERR_DER;

    if (oid_eq(&oid, OID_RSA_SHA256, (unsigned int)sizeof(OID_RSA_SHA256))) {
        *out_alg = X509_ALG_RSA_SHA256; return X509_OK;
    }
    if (oid_eq(&oid, OID_RSA_SHA384, (unsigned int)sizeof(OID_RSA_SHA384))) {
        *out_alg = X509_ALG_RSA_SHA384; return X509_OK;
    }
    if (oid_eq(&oid, OID_RSA_SHA512, (unsigned int)sizeof(OID_RSA_SHA512))) {
        *out_alg = X509_ALG_RSA_SHA512; return X509_OK;
    }
    if (oid_eq(&oid, OID_ECDSA_SHA256, (unsigned int)sizeof(OID_ECDSA_SHA256))) {
        *out_alg = X509_ALG_ECDSA_SHA256; return X509_OK;
    }
    if (oid_eq(&oid, OID_ECDSA_SHA384, (unsigned int)sizeof(OID_ECDSA_SHA384))) {
        *out_alg = X509_ALG_ECDSA_SHA384; return X509_OK;
    }
    if (oid_eq(&oid, OID_ECDSA_SHA512, (unsigned int)sizeof(OID_ECDSA_SHA512))) {
        *out_alg = X509_ALG_ECDSA_SHA512; return X509_OK;
    }
    if (oid_eq(&oid, OID_ED25519, (unsigned int)sizeof(OID_ED25519))) {
        *out_alg = X509_ALG_ED25519; return X509_OK;
    }
    if (oid_eq(&oid, OID_RSA_PSS, (unsigned int)sizeof(OID_RSA_PSS))) {
        *out_alg = X509_ALG_RSA_PSS;
        if (oid.total < alg_seq->len) {
            if (der_read_tlv(alg_seq->val + oid.total, alg_seq->len - oid.total, &params) != X509_OK ||
                params.tag != 0x30U) {
                return X509_ERR_DER;
            }
            pos = 0U;
            while (pos < params.len) {
                if (der_read_tlv(params.val + pos, params.len - pos, &p) != X509_OK) {
                    return X509_ERR_DER;
                }
                if (p.tag == 0xA0U) {
                    if (der_read_tlv(p.val, p.len, &inner) != X509_OK || inner.tag != 0x30U ||
                        der_read_tlv(inner.val, inner.len, &inner2) != X509_OK) {
                        return X509_ERR_DER;
                    }
                    *pss_hash = parse_hash_oid(&inner2);
                    if (*pss_hash == 0) return X509_ERR_UNSUPPORTED;
                } else if (p.tag == 0xA1U) {
                    if (der_read_tlv(p.val, p.len, &inner) != X509_OK || inner.tag != 0x30U ||
                        der_read_tlv(inner.val, inner.len, &inner2) != X509_OK ||
                        !oid_eq(&inner2, OID_MGF1, (unsigned int)sizeof(OID_MGF1))) {
                        return X509_ERR_UNSUPPORTED;
                    }
                    if (inner2.total < inner.len) {
                        DER_TLV hseq;
                        DER_TLV hoid;
                        if (der_read_tlv(inner.val + inner2.total, inner.len - inner2.total, &hseq) != X509_OK ||
                            hseq.tag != 0x30U ||
                            der_read_tlv(hseq.val, hseq.len, &hoid) != X509_OK) {
                            return X509_ERR_DER;
                        }
                        *pss_mgf_hash = parse_hash_oid(&hoid);
                        if (*pss_mgf_hash == 0) return X509_ERR_UNSUPPORTED;
                    }
                } else if (p.tag == 0xA2U) {
                    if (der_read_tlv(p.val, p.len, &inner) != X509_OK ||
                        parse_small_uint(&inner, pss_salt_len) != X509_OK) {
                        return X509_ERR_DER;
                    }
                }
                pos += p.total;
            }
        }
        return X509_OK;
    }
    return X509_OK;
}

/* ---------- Time parsing & DOS RTC ---------- */

static int parse_digits(const c92_u8 *p, unsigned int n)
{
    int v;
    unsigned int i;
    v = 0;
    for (i = 0U; i < n; i++) {
        if (p[i] < '0' || p[i] > '9') {
            return -1;
        }
        v = v * 10 + (int)(p[i] - '0');
    }
    return v;
}

static int parse_asn1_time(const DER_TLV *t, X509_TIME *out)
{
    unsigned int off;
    int yy;

    if (t->tag == 0x17U) { /* UTCTime: YYMMDDHHMMSSZ */
        if (t->len != 13U || t->val[12] != 'Z') return X509_ERR_DER;
        yy = parse_digits(t->val, 2U);
        if (yy < 0) return X509_ERR_DER;
        out->year = (yy >= 50) ? (1900 + yy) : (2000 + yy);
        off = 2U;
    } else if (t->tag == 0x18U) { /* GeneralizedTime: YYYYMMDDHHMMSSZ */
        if (t->len != 15U || t->val[14] != 'Z') return X509_ERR_DER;
        out->year = parse_digits(t->val, 4U);
        if (out->year < 0) return X509_ERR_DER;
        off = 4U;
    } else {
        return X509_ERR_DER;
    }
    out->month = parse_digits(t->val + off, 2U);
    out->day   = parse_digits(t->val + off + 2U, 2U);
    out->hour  = parse_digits(t->val + off + 4U, 2U);
    out->min   = parse_digits(t->val + off + 6U, 2U);
    out->sec   = parse_digits(t->val + off + 8U, 2U);
    if (out->month < 1 || out->month > 12 ||
        out->day < 1 || out->day > 31 ||
        out->hour < 0 || out->hour > 23 ||
        out->min < 0 || out->min > 59 ||
        out->sec < 0 || out->sec > 59) {
        return X509_ERR_DER;
    }
    return X509_OK;
}

static int cmp_time(const X509_TIME *a, const X509_TIME *b)
{
    if (a->year  != b->year)  return (a->year  < b->year)  ? -1 : 1;
    if (a->month != b->month) return (a->month < b->month) ? -1 : 1;
    if (a->day   != b->day)   return (a->day   < b->day)   ? -1 : 1;
    if (a->hour  != b->hour)  return (a->hour  < b->hour)  ? -1 : 1;
    if (a->min   != b->min)   return (a->min   < b->min)   ? -1 : 1;
    if (a->sec   != b->sec)   return (a->sec   < b->sec)   ? -1 : 1;
    return 0;
}

int x509_get_now(X509_TIME *out)
{
#if defined(_MSC_VER) && defined(M_I86)
    union REGS r;
    if (out == NULL) return X509_ERR_PARAM;
    /* DOS INT 21h AH=2Ah: Get Date */
    r.h.ah = 0x2A;
    intdos(&r, &r);
    out->year  = (int)r.x.cx;
    out->month = (int)r.h.dh;
    out->day   = (int)r.h.dl;
    /* DOS INT 21h AH=2Ch: Get Time */
    r.h.ah = 0x2C;
    intdos(&r, &r);
    out->hour = (int)r.h.ch;
    out->min  = (int)r.h.cl;
    out->sec  = (int)r.h.dh;
    return X509_OK;
#else
    time_t now;
    struct tm *gt;
    if (out == NULL) return X509_ERR_PARAM;
    now = time(NULL);
    gt = gmtime(&now);
    if (gt == NULL) return X509_ERR_PARAM;
    out->year  = gt->tm_year + 1900;
    out->month = gt->tm_mon + 1;
    out->day   = gt->tm_mday;
    out->hour  = gt->tm_hour;
    out->min   = gt->tm_min;
    out->sec   = gt->tm_sec;
    return X509_OK;
#endif
}

int x509_check_time(const X509_CERT *cert, const X509_TIME *now)
{
    X509_TIME cur;
    if (cert == NULL) return X509_ERR_PARAM;
    if (now == NULL) {
        if (x509_get_now(&cur) != X509_OK) return X509_ERR_PARAM;
        now = &cur;
    }
    if (cmp_time(now, &cert->not_before) < 0) return X509_ERR_NOT_YET_VALID;
    if (cmp_time(now, &cert->not_after) > 0)  return X509_ERR_EXPIRED;
    return X509_OK;
}

/* ---------- X.509 v3 DER parser ---------- */

static void parse_subject_cn(const c92_u8 *subj, unsigned int subj_len, X509_CERT *c)
{
    DER_TLV rdn;
    DER_TLV attr;
    DER_TLV oid;
    DER_TLV val;
    unsigned int pos;
    unsigned int apos;

    pos = 0U;
    while (pos < subj_len) {
        if (der_read_tlv(subj + pos, subj_len - pos, &rdn) != X509_OK) break;
        if (rdn.tag == 0x31U) {
            apos = 0U;
            while (apos < rdn.len) {
                if (der_read_tlv(rdn.val + apos, rdn.len - apos, &attr) != X509_OK) break;
                if (attr.tag == 0x30U &&
                    der_read_tlv(attr.val, attr.len, &oid) == X509_OK &&
                    oid_eq(&oid, OID_AT_CN, (unsigned int)sizeof(OID_AT_CN)) &&
                    der_read_tlv(attr.val + oid.total, attr.len - oid.total, &val) == X509_OK) {
                    c->cn_ptr = val.val;
                    c->cn_len = val.len;
                }
                apos += attr.total;
            }
        }
        pos += rdn.total;
    }
}

static int parse_extensions(const c92_u8 *ext_seq, unsigned int ext_len, X509_CERT *c)
{
    DER_TLV ext;
    DER_TLV oid;
    DER_TLV next;
    DER_TLV val;
    DER_TLV inner;
    DER_TLV item;
    unsigned int pos;
    unsigned int epos;
    unsigned int ipos;

    pos = 0U;
    while (pos < ext_len) {
        if (der_read_tlv(ext_seq + pos, ext_len - pos, &ext) != X509_OK || ext.tag != 0x30U) {
            return X509_ERR_DER;
        }
        epos = 0U;
        if (der_read_tlv(ext.val + epos, ext.len - epos, &oid) != X509_OK) return X509_ERR_DER;
        epos += oid.total;
        if (der_read_tlv(ext.val + epos, ext.len - epos, &next) != X509_OK) return X509_ERR_DER;
        if (next.tag == 0x01U) { /* optional critical BOOLEAN */
            epos += next.total;
            if (der_read_tlv(ext.val + epos, ext.len - epos, &next) != X509_OK) return X509_ERR_DER;
        }
        if (next.tag != 0x04U) return X509_ERR_DER;
        val = next;

        if (oid_eq(&oid, OID_EXT_SAN, (unsigned int)sizeof(OID_EXT_SAN))) {
            c->san_der = val.val;
            c->san_der_len = val.len;
        } else if (oid_eq(&oid, OID_EXT_BC, (unsigned int)sizeof(OID_EXT_BC))) {
            c->has_basic_constraints = 1;
            if (der_read_tlv(val.val, val.len, &inner) != X509_OK || inner.tag != 0x30U) {
                return X509_ERR_DER;
            }
            ipos = 0U;
            if (ipos < inner.len && der_read_tlv(inner.val, inner.len, &item) == X509_OK) {
                if (item.tag == 0x01U && item.len == 1U) {
                    c->is_ca = (item.val[0] != 0U) ? 1 : 0;
                    ipos += item.total;
                }
                if (ipos < inner.len && der_read_tlv(inner.val + ipos, inner.len - ipos, &item) == X509_OK) {
                    if (item.tag == 0x02U) {
                        c->has_path_len = 1;
                        parse_small_uint(&item, &c->path_len);
                    }
                }
            }
        } else if (oid_eq(&oid, OID_EXT_KU, (unsigned int)sizeof(OID_EXT_KU))) {
            if (der_read_tlv(val.val, val.len, &inner) != X509_OK || inner.tag != 0x03U || inner.len < 2U) {
                return X509_ERR_DER;
            }
            c->has_key_usage = 1;
            /* Bit 0 (digitalSignature) = 0x80, bit 5 (keyCertSign) = 0x04 */
            c->key_usage = (unsigned int)inner.val[1];
            if (inner.len >= 3U) {
                c->key_usage |= ((unsigned int)inner.val[2] << 8);
            }
        }
        pos += ext.total;
    }
    return X509_OK;
}

int x509_parse(const c92_u8 *der, unsigned int der_len, X509_CERT *out)
{
    DER_TLV root;
    DER_TLV tbs;
    DER_TLV alg_outer;
    DER_TLV sig_bit;
    DER_TLV t;
    DER_TLV alg_inner;
    DER_TLV spki;
    DER_TLV spki_alg;
    DER_TLV spki_oid;
    DER_TLV spki_param;
    DER_TLV spki_bits;
    DER_TLV rsa_seq;
    DER_TLV rsa_n;
    DER_TLV rsa_e;
    DER_TLV v_nb;
    DER_TLV v_na;
    DER_TLV ext_seq;
    unsigned int pos;
    int outer_alg;
    int o_ph;
    int o_pm;
    int o_ps;

    if (der == NULL || der_len == 0U || out == NULL) {
        return X509_ERR_PARAM;
    }
    memset(out, 0, sizeof(*out));
    out->der = der;
    out->der_len = der_len;

    if (der_read_tlv(der, der_len, &root) != X509_OK || root.tag != 0x30U || root.total != der_len) {
        return X509_ERR_DER;
    }
    pos = 0U;
    if (der_read_tlv(root.val + pos, root.len - pos, &tbs) != X509_OK || tbs.tag != 0x30U) {
        return X509_ERR_DER;
    }
    out->tbs = root.val + pos;
    out->tbs_len = tbs.total;
    pos += tbs.total;

    if (der_read_tlv(root.val + pos, root.len - pos, &alg_outer) != X509_OK) return X509_ERR_DER;
    pos += alg_outer.total;

    if (der_read_tlv(root.val + pos, root.len - pos, &sig_bit) != X509_OK ||
        sig_bit.tag != 0x03U || sig_bit.len < 2U || sig_bit.val[0] != 0x00U ||
        pos + sig_bit.total != root.len) {
        return X509_ERR_DER;
    }
    out->sig_bits = sig_bit.val + 1U;
    out->sig_bits_len = sig_bit.len - 1U;

    /* Parse TBSCertificate */
    pos = 0U;
    if (der_read_tlv(tbs.val + pos, tbs.len - pos, &t) != X509_OK) return X509_ERR_DER;
    if (t.tag == 0xA0U) { /* optional [0] version */
        pos += t.total;
        if (der_read_tlv(tbs.val + pos, tbs.len - pos, &t) != X509_OK) return X509_ERR_DER;
    }
    if (t.tag != 0x02U) return X509_ERR_DER; /* serialNumber */
    pos += t.total;

    if (der_read_tlv(tbs.val + pos, tbs.len - pos, &alg_inner) != X509_OK) return X509_ERR_DER;
    pos += alg_inner.total;

    if (parse_sig_alg(&alg_inner, &out->sig_alg, &out->pss_hash, &out->pss_mgf_hash, &out->pss_salt_len) != X509_OK ||
        parse_sig_alg(&alg_outer, &outer_alg, &o_ph, &o_pm, &o_ps) != X509_OK) {
        return X509_ERR_UNSUPPORTED;
    }
    if (out->sig_alg != outer_alg) {
        return X509_ERR_SIG_MISMATCH;
    }

    /* issuer (keep full TLV bytes for exact DER equality matching) */
    if (der_read_tlv(tbs.val + pos, tbs.len - pos, &t) != X509_OK || t.tag != 0x30U) return X509_ERR_DER;
    out->issuer = tbs.val + pos;
    out->issuer_len = t.total;
    pos += t.total;

    /* validity */
    if (der_read_tlv(tbs.val + pos, tbs.len - pos, &t) != X509_OK || t.tag != 0x30U) return X509_ERR_DER;
    if (der_read_tlv(t.val, t.len, &v_nb) != X509_OK ||
        der_read_tlv(t.val + v_nb.total, t.len - v_nb.total, &v_na) != X509_OK ||
        parse_asn1_time(&v_nb, &out->not_before) != X509_OK ||
        parse_asn1_time(&v_na, &out->not_after) != X509_OK) {
        return X509_ERR_DER;
    }
    pos += t.total;

    /* subject */
    if (der_read_tlv(tbs.val + pos, tbs.len - pos, &t) != X509_OK || t.tag != 0x30U) return X509_ERR_DER;
    out->subject = tbs.val + pos;
    out->subject_len = t.total;
    parse_subject_cn(t.val, t.len, out);
    pos += t.total;

    /* SubjectPublicKeyInfo */
    if (der_read_tlv(tbs.val + pos, tbs.len - pos, &spki) != X509_OK || spki.tag != 0x30U) return X509_ERR_DER;
    pos += spki.total;

    if (der_read_tlv(spki.val, spki.len, &spki_alg) != X509_OK || spki_alg.tag != 0x30U ||
        der_read_tlv(spki_alg.val, spki_alg.len, &spki_oid) != X509_OK ||
        der_read_tlv(spki.val + spki_alg.total, spki.len - spki_alg.total, &spki_bits) != X509_OK ||
        spki_bits.tag != 0x03U || spki_bits.len < 2U || spki_bits.val[0] != 0x00U) {
        return X509_ERR_DER;
    }

    if (oid_eq(&spki_oid, OID_RSA_ENC, (unsigned int)sizeof(OID_RSA_ENC))) {
        if (der_read_tlv(spki_bits.val + 1U, spki_bits.len - 1U, &rsa_seq) != X509_OK || rsa_seq.tag != 0x30U ||
            der_read_tlv(rsa_seq.val, rsa_seq.len, &rsa_n) != X509_OK || rsa_n.tag != 0x02U ||
            der_read_tlv(rsa_seq.val + rsa_n.total, rsa_seq.len - rsa_n.total, &rsa_e) != X509_OK || rsa_e.tag != 0x02U) {
            return X509_ERR_DER;
        }
        out->key_type = X509_KEY_RSA;
        out->rsa_n = rsa_n.val;
        out->rsa_n_len = rsa_n.len;
        out->rsa_e = rsa_e.val;
        out->rsa_e_len = rsa_e.len;
    } else if (oid_eq(&spki_oid, OID_EC_PUBKEY, (unsigned int)sizeof(OID_EC_PUBKEY))) {
        if (der_read_tlv(spki_alg.val + spki_oid.total, spki_alg.len - spki_oid.total, &spki_param) != X509_OK) {
            return X509_ERR_DER;
        }
        if (oid_eq(&spki_param, OID_PRIME256V1, (unsigned int)sizeof(OID_PRIME256V1))) {
            out->key_type = X509_KEY_EC_P256;
        } else if (oid_eq(&spki_param, OID_SECP384R1, (unsigned int)sizeof(OID_SECP384R1))) {
            out->key_type = X509_KEY_EC_P384;
        }
        out->ec_pt = spki_bits.val + 1U;
        out->ec_pt_len = spki_bits.len - 1U;
    } else if (oid_eq(&spki_oid, OID_ED25519, (unsigned int)sizeof(OID_ED25519))) {
        out->key_type = X509_KEY_ED25519;
        out->ec_pt = spki_bits.val + 1U;
        out->ec_pt_len = spki_bits.len - 1U;
    }

    /* Optional uniqueIDs and [3] extensions */
    while (pos < tbs.len) {
        if (der_read_tlv(tbs.val + pos, tbs.len - pos, &t) != X509_OK) return X509_ERR_DER;
        if (t.tag == 0xA3U) {
            if (der_read_tlv(t.val, t.len, &ext_seq) != X509_OK || ext_seq.tag != 0x30U) {
                return X509_ERR_DER;
            }
            if (parse_extensions(ext_seq.val, ext_seq.len, out) != X509_OK) {
                return X509_ERR_DER;
            }
        }
        pos += t.total;
    }

    return X509_OK;
}

/* ---------- Hostname / SAN wildcard matching (RFC 6125) ---------- */

static int ascii_lower(int ch)
{
    if (ch >= 'A' && ch <= 'Z') {
        return ch + ('a' - 'A');
    }
    return ch;
}

static int dns_match(const char *pattern, unsigned int plen,
                     const char *host, unsigned int hlen)
{
    unsigned int i;
    const char *dot_pat;
    const char *dot_host;
    unsigned int tail_p;
    unsigned int tail_h;

    if (plen == 0U || hlen == 0U) return 0;
    if (pattern[plen - 1U] == '.') plen--;
    if (host[hlen - 1U] == '.') hlen--;

    /* Exact case-insensitive match */
    if (plen == hlen) {
        for (i = 0U; i < plen; i++) {
            if (ascii_lower((unsigned char)pattern[i]) != ascii_lower((unsigned char)host[i])) {
                break;
            }
        }
        if (i == plen) return 1;
    }

    /* Single left-most label wildcard: *.example.com */
    if (plen >= 3U && pattern[0] == '*' && pattern[1] == '.') {
        dot_pat = pattern + 1;
        tail_p = plen - 1U;
        /* Require at least two labels after '*' (reject * and *.com) */
        if (memchr(dot_pat + 1, '.', tail_p - 1U) == NULL) {
            return 0;
        }
        dot_host = (const char *)memchr(host, '.', hlen);
        if (dot_host == NULL || dot_host == host) {
            return 0;
        }
        tail_h = hlen - (unsigned int)(dot_host - host);
        if (tail_p != tail_h) return 0;
        for (i = 0U; i < tail_p; i++) {
            if (ascii_lower((unsigned char)dot_pat[i]) != ascii_lower((unsigned char)dot_host[i])) {
                return 0;
            }
        }
        return 1;
    }
    return 0;
}

int x509_check_hostname(const X509_CERT *cert, const char *hostname)
{
    DER_TLV seq;
    DER_TLV item;
    unsigned int pos;
    unsigned int hlen;

    if (cert == NULL || hostname == NULL || hostname[0] == '\0') {
        return X509_ERR_PARAM;
    }
    hlen = (unsigned int)strlen(hostname);

    if (cert->san_der != NULL && cert->san_der_len > 0U) {
        if (der_read_tlv(cert->san_der, cert->san_der_len, &seq) != X509_OK || seq.tag != 0x30U) {
            return X509_ERR_DER;
        }
        pos = 0U;
        while (pos < seq.len) {
            if (der_read_tlv(seq.val + pos, seq.len - pos, &item) != X509_OK) {
                return X509_ERR_DER;
            }
            /* [2] IMPLICIT IA5String dNSName */
            if (item.tag == 0x82U) {
                if (dns_match((const char *)item.val, item.len, hostname, hlen)) {
                    return X509_OK;
                }
            }
            pos += item.total;
        }
        return X509_ERR_HOSTNAME;
    }

    /* Fallback to CN only when SAN extension is absent */
    if (cert->cn_ptr != NULL && cert->cn_len > 0U) {
        if (dns_match((const char *)cert->cn_ptr, cert->cn_len, hostname, hlen)) {
            return X509_OK;
        }
    }
    return X509_ERR_HOSTNAME;
}

/* ---------- Signature & chain verification ---------- */

int x509_verify_sig(const X509_CERT *child, const X509_CERT *issuer)
{
    c92_u8 digest[64];
    int hash_alg;
    unsigned int hlen;

    if (child == NULL || issuer == NULL) {
        return X509_ERR_PARAM;
    }

    if (child->sig_alg == X509_ALG_ED25519) {
        if (issuer->key_type != X509_KEY_ED25519 ||
            issuer->ec_pt_len != 32U || child->sig_bits_len != 64U) {
            return X509_ERR_SIG_INVALID;
        }
        return (ed25519_verify(child->sig_bits, child->tbs, child->tbs_len, issuer->ec_pt) == 0)
               ? X509_OK : X509_ERR_SIG_INVALID;
    }

    if (child->sig_alg == X509_ALG_RSA_SHA256 || child->sig_alg == X509_ALG_ECDSA_SHA256) {
        hash_alg = X509_HASH_SHA256;
    } else if (child->sig_alg == X509_ALG_RSA_SHA384 || child->sig_alg == X509_ALG_ECDSA_SHA384) {
        hash_alg = X509_HASH_SHA384;
    } else if (child->sig_alg == X509_ALG_RSA_SHA512 || child->sig_alg == X509_ALG_ECDSA_SHA512) {
        hash_alg = X509_HASH_SHA512;
    } else if (child->sig_alg == X509_ALG_RSA_PSS) {
        hash_alg = child->pss_hash;
    } else {
        return X509_ERR_UNSUPPORTED;
    }

    hlen = hash_len_of(hash_alg);
    if (hlen == 0U || hash_compute(hash_alg, child->tbs, child->tbs_len, digest) != 0) {
        return X509_ERR_UNSUPPORTED;
    }

    if (child->sig_alg == X509_ALG_RSA_SHA256 ||
        child->sig_alg == X509_ALG_RSA_SHA384 ||
        child->sig_alg == X509_ALG_RSA_SHA512) {
        if (issuer->key_type != X509_KEY_RSA) return X509_ERR_SIG_INVALID;
        return x509_rsa_verify_pkcs1(issuer->rsa_n, issuer->rsa_n_len,
                                     issuer->rsa_e, issuer->rsa_e_len,
                                     child->sig_bits, child->sig_bits_len,
                                     hash_alg, digest, hlen);
    }

    if (child->sig_alg == X509_ALG_RSA_PSS) {
        if (issuer->key_type != X509_KEY_RSA) return X509_ERR_SIG_INVALID;
        return x509_rsa_verify_pss(issuer->rsa_n, issuer->rsa_n_len,
                                   issuer->rsa_e, issuer->rsa_e_len,
                                   child->sig_bits, child->sig_bits_len,
                                   hash_alg, child->pss_mgf_hash,
                                   child->pss_salt_len, digest, hlen);
    }

    if (issuer->key_type != X509_KEY_EC_P256 && issuer->key_type != X509_KEY_EC_P384) {
        return X509_ERR_SIG_INVALID;
    }
    return x509_ecdsa_verify(issuer->key_type,
                             issuer->ec_pt, issuer->ec_pt_len,
                             digest, hlen,
                             child->sig_bits, child->sig_bits_len);
}

static int name_eq(const c92_u8 *a, unsigned int alen,
                   const c92_u8 *b, unsigned int blen)
{
    return (alen == blen && memcmp(a, b, alen) == 0);
}

static int check_ca_constraints(const X509_CERT *ca, unsigned int intermediates_below)
{
    if (!ca->has_basic_constraints || !ca->is_ca) {
        return X509_ERR_CA;
    }
    if (ca->has_path_len && intermediates_below > (unsigned int)ca->path_len) {
        return X509_ERR_CA;
    }
    if (ca->has_key_usage && (ca->key_usage & 0x04U) == 0U) {
        return X509_ERR_KEY_USAGE;
    }
    return X509_OK;
}

int x509_verify_chain(const c92_u8 * const *certs,
                      const unsigned int *cert_lens,
                      unsigned int cert_count,
                      const c92_u8 * const *roots,
                      const unsigned int *root_lens,
                      unsigned int root_count,
                      const char *hostname,
                      const X509_TIME *now,
                      char *err_buf,
                      unsigned int err_max)
{
    X509_TIME cur_time;
    X509_CERT cur;
    X509_CERT cand;
    unsigned int depth;
    unsigned int i;
    unsigned int max_depth;
    int used_mask;
    int rc;

    if (certs == NULL || cert_lens == NULL || cert_count == 0U ||
        roots == NULL || root_lens == NULL || root_count == 0U) {
        x509_set_err(err_buf, err_max, x509_strerror(X509_ERR_PARAM));
        return X509_ERR_PARAM;
    }

    if (now == NULL) {
        rc = x509_get_now(&cur_time);
        if (rc != X509_OK) {
            x509_set_err(err_buf, err_max, x509_strerror(rc));
            return rc;
        }
        now = &cur_time;
    }

    rc = x509_parse(certs[0], cert_lens[0], &cur);
    if (rc != X509_OK) {
        x509_set_err(err_buf, err_max, x509_strerror(rc));
        return rc;
    }
    rc = x509_check_time(&cur, now);
    if (rc != X509_OK) {
        x509_set_err(err_buf, err_max, x509_strerror(rc));
        return rc;
    }
    if (hostname != NULL) {
        rc = x509_check_hostname(&cur, hostname);
        if (rc != X509_OK) {
            x509_set_err(err_buf, err_max, x509_strerror(rc));
            return rc;
        }
    }

    used_mask = 1;
    max_depth = (cert_count < 8U) ? cert_count : 8U;

    for (depth = 0U; depth <= max_depth; depth++) {
        /* 1. Check if current cert directly matches a trusted root DER */
        for (i = 0U; i < root_count; i++) {
            if (cur.der_len == root_lens[i] && memcmp(cur.der, roots[i], cur.der_len) == 0) {
                return X509_OK;
            }
        }

        /* 2. Check if current cert is directly signed by a trusted root */
        for (i = 0U; i < root_count; i++) {
            rc = x509_parse(roots[i], root_lens[i], &cand);
            if (rc != X509_OK) continue;
            if (!name_eq(cur.issuer, cur.issuer_len, cand.subject, cand.subject_len)) {
                continue;
            }
            if (x509_check_time(&cand, now) != X509_OK) continue;
            if (check_ca_constraints(&cand, depth) != X509_OK) continue;
            if (x509_verify_sig(&cur, &cand) == X509_OK) {
                return X509_OK;
            }
        }

        /* 3. Walk to next intermediate cert in chain matching cur.issuer */
        for (i = 1U; i < cert_count; i++) {
            if (i < 15U && (used_mask & (1 << (int)i)) != 0) continue;
            rc = x509_parse(certs[i], cert_lens[i], &cand);
            if (rc != X509_OK) continue;
            if (!name_eq(cur.issuer, cur.issuer_len, cand.subject, cand.subject_len)) {
                continue;
            }
            rc = x509_check_time(&cand, now);
            if (rc != X509_OK) continue;
            rc = check_ca_constraints(&cand, depth);
            if (rc != X509_OK) continue;
            rc = x509_verify_sig(&cur, &cand);
            if (rc == X509_OK) {
                if (i < 15U) used_mask |= (1 << (int)i);
                cur = cand;
                break;
            }
        }
        if (i == cert_count) {
            x509_set_err(err_buf, err_max, x509_strerror(X509_ERR_UNTRUSTED));
            return X509_ERR_UNTRUSTED;
        }
    }

    x509_set_err(err_buf, err_max, x509_strerror(X509_ERR_UNTRUSTED));
    return X509_ERR_UNTRUSTED;
}
