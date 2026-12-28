/*
 * tls92.c - Clean-room RFC 8446 TLS 1.3 client implementation
 *
 * Implements:
 *   - Cipher suite: TLS_CHACHA20_POLY1305_SHA256 (0x1303)
 *   - Key exchange: X25519 (RFC 7748, group 0x001d)
 *   - Key schedule: HKDF-Extract, HKDF-Expand-Label, Derive-Secret (RFC 8446)
 *   - Full handshake: ClientHello (middlebox compat), ServerHello,
 *     EncryptedExtensions, Certificate (stream-hashed, any size),
 *     CertificateVerify (stream-hashed), Server Finished HMAC verify,
 *     middlebox CCS, Client Finished, application traffic keys.
 *   - Record layer: streaming decryption of records up to 16384+256+16 bytes,
 *     fragmented handshake reassembly without a 17KB hs buffer, outbound
 *     chunking (>16000B split across records), NewSessionTicket ignore,
 *     KeyUpdate (RFC 8446 sec 4.6.3), Alert/close_notify/clean EOF handling.
 *
 * Security:
 *   X25519 + ChaCha20-Poly1305 + Finished HMAC-SHA256 + X.509 v3 chain
 *   validation (SAN/wildcard, validity, CA constraints) + CertificateVerify
 *   proof-of-possession signature verification are all enforced when roots
 *   are loaded (or tls92_set_verify(1) is active).
 *
 * Portability:
 *   Pure ANSI C89, zero 64-bit integer types, zero C99 features.
 *   Compiles on macOS clang (-std=c89 -Wall -Wextra) and 16-bit Microsoft
 *   C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 *
 * Memory layout note:
 *   On Win16 (-AM medium model), crypto92 and send/recv callbacks take near
 *   pointers into DS/DGROUP, so one single shared 16704-byte record buffer
 *   lives in _BSS (zero EXE disk bloat) and TLS92_CTX (~580 bytes) is
 *   allocated via LocalAlloc(LPTR, ...). On host builds, both TLS92_CTX
 *   and its record buffer are allocated via calloc().
 */

#include <string.h>
#include "crypto92.h"
#include "ed25519.h"
#include "x509_92.h"
#include "tls92.h"

#if defined(_MSC_VER) && defined(M_I86)
#define TLS92_WIN16 1
#include <windows.h>
#else
#define TLS92_WIN16 0
#include <stdlib.h>
#endif

/* Record types */
#define RT_CCS            0x14
#define RT_ALERT          0x15
#define RT_HANDSHAKE      0x16
#define RT_APPDATA        0x17

/* Handshake message types */
#define HS_CLIENT_HELLO   1
#define HS_SERVER_HELLO   2
#define HS_NEW_TICKET     4
#define HS_ENC_EXT        8
#define HS_CERTIFICATE    11
#define HS_CERT_VERIFY    15
#define HS_FINISHED       20
#define HS_KEY_UPDATE     24

/* TLS 1.3 constants */
#define TLS92_MAX_PLAINTEXT   16384U
#define TLS92_MAX_SEND_CHUNK  16000U
#define TLS92_MAX_ENC_PAYLOAD (16384U + 256U + 16U)
#define TLS92_REC_BUF_SIZE    16704U
#define TLS92_HS_TIMEOUT_MS   15000U
#define TLS92_ERR_CAP         96
#define TLS92_MAX_CCS         4
#define TLS92_MAX_EMPTY_RECS  16

/* X.509 certificate store & handshake capture limits (stored in far memory) */
#define TLS92_MAX_ROOTS       8
#define TLS92_MAX_CERTS       6
#define TLS92_CERT_BUF_SIZE   16384U
#define TLS92_CV_BUF_SIZE     520U
#define TLS92_CAPTURE_SIZE    (TLS92_CERT_BUF_SIZE + TLS92_CV_BUF_SIZE)

/* TLS 1.3 SignatureScheme identifiers (RFC 8446 sec 4.2.3) */
#define TLS92_SIG_ECDSA_P256_SHA256 0x0403U
#define TLS92_SIG_ECDSA_P384_SHA384 0x0503U
#define TLS92_SIG_RSA_PSS_SHA256    0x0804U
#define TLS92_SIG_RSA_PSS_SHA384    0x0805U
#define TLS92_SIG_RSA_PSS_SHA512    0x0806U
#define TLS92_SIG_ED25519           0x0807U

/* Handshake state machine for server encrypted flight */
#define ST_EXPECT_EE          0
#define ST_EXPECT_CERT        1
#define ST_EXPECT_CV          2
#define ST_EXPECT_FIN         3
#define ST_DONE               4

struct TLS92_CTX {
#if TLS92_WIN16
    HLOCAL        hself;
#endif
    TLS92_SEND_FN send_fn;
    TLS92_RECV_FN recv_fn;
    void         *io;

    int           connected;
    int           peer_closed;
    int           io_error;
    int           cipher_id;
    int           cert_verified;
    int           hs_keys_ready;
    int           app_keys_ready;
    int           need_key_update;
    unsigned int  ccs_count;

    c92_u8        c_app_secret[32];
    c92_u8        s_app_secret[32];
    c92_u8        c_key[32];
    c92_u8        c_iv[12];
    c92_u8        s_key[32];
    c92_u8        s_iv[12];
    c92_u32       c_seq_lo;
    c92_u32       c_seq_hi;
    c92_u32       s_seq_lo;
    c92_u32       s_seq_hi;

    /* Streaming post-handshake parser state (NewSessionTicket / KeyUpdate) */
    unsigned int  post_hdr_pos;
    c92_u8        post_hdr[4];
    c92_u32       post_rem;
    c92_u8        post_type;
    c92_u32       post_total;
    c92_u8        post_ku_val;

    /* Buffered decrypted application data inside rec_buf */
    unsigned char *rec_buf;
    unsigned int   pt_off;
    unsigned int   pt_len;

    char           last_err[TLS92_ERR_CAP];
};

static char g_tls_last_err[TLS92_ERR_CAP] = "ok";

#if TLS92_WIN16
static unsigned char g_tls_rec_buf[TLS92_REC_BUF_SIZE];
static int           g_tls_rec_in_use = 0;
static HGLOBAL       g_roots_hmem = (HGLOBAL)0;
#else
static c92_u8       *g_roots_buf = NULL;
#endif
static unsigned int  g_roots_total = 0U;
static unsigned int  g_root_off[TLS92_MAX_ROOTS];
static unsigned int  g_root_len[TLS92_MAX_ROOTS];
static int           g_root_count = 0;
static int           g_verify_mode = -1; /* -1=auto when roots loaded, 0=off, 1=on */

/* RFC 8446 sec 4.1.3 HelloRetryRequest sentinel random */
static const c92_u8 TLS92_HRR_RANDOM[32] = {
    0xCF, 0x21, 0xAD, 0x74, 0xE5, 0x9A, 0x61, 0x11,
    0xBE, 0x1D, 0x8C, 0x02, 0x1E, 0x65, 0xB8, 0x91,
    0xC2, 0xA2, 0x11, 0x16, 0x7A, 0xBB, 0x8C, 0x5E,
    0x07, 0x9E, 0x09, 0xE2, 0xC8, 0xA8, 0x33, 0x9C
};

/* ---------- Small C89 helpers (no snprintf, no libc bloat) ---------- */

static void tls_zero(void *ptr, unsigned int len)
{
    unsigned char *p;
    unsigned int i;

    p = (unsigned char *)ptr;
    for (i = 0; i < len; i++) {
        p[i] = 0;
    }
}

static void tls_set_err(TLS92_CTX *ctx, const char *msg)
{
    unsigned int i;

    if (msg == NULL) {
        msg = "unknown tls error";
    }
    for (i = 0; i < (TLS92_ERR_CAP - 1) && msg[i] != '\0'; i++) {
        g_tls_last_err[i] = msg[i];
        if (ctx != NULL) {
            ctx->last_err[i] = msg[i];
        }
    }
    g_tls_last_err[i] = '\0';
    if (ctx != NULL) {
        ctx->last_err[i] = '\0';
    }
}

static void tls_append_str(char *dst, unsigned int cap, unsigned int *pos, const char *s)
{
    while (*pos < cap - 1 && *s != '\0') {
        dst[*pos] = *s;
        (*pos)++;
        s++;
    }
    dst[*pos] = '\0';
}

static void tls_append_uint(char *dst, unsigned int cap, unsigned int *pos, unsigned int v)
{
    char tmp[12];
    unsigned int n;

    n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0 && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (v % 10U));
            v /= 10U;
        }
    }
    while (n > 0 && *pos < cap - 1) {
        n--;
        dst[*pos] = tmp[n];
        (*pos)++;
    }
    dst[*pos] = '\0';
}

static void tls_set_alert_err(TLS92_CTX *ctx, const char *prefix,
                              unsigned int level, unsigned int desc)
{
    char buf[TLS92_ERR_CAP];
    unsigned int pos;

    pos = 0;
    buf[0] = '\0';
    tls_append_str(buf, sizeof(buf), &pos, prefix);
    tls_append_str(buf, sizeof(buf), &pos, " level=");
    tls_append_uint(buf, sizeof(buf), &pos, level);
    tls_append_str(buf, sizeof(buf), &pos, " desc=");
    tls_append_uint(buf, sizeof(buf), &pos, desc);
    tls_set_err(ctx, buf);
}

static int tls_ct_equal(const c92_u8 *a, const c92_u8 *b, unsigned int len)
{
    unsigned int i;
    c92_u8 diff;

    diff = 0;
    for (i = 0; i < len; i++) {
        diff |= (c92_u8)(a[i] ^ b[i]);
    }
    return (diff == 0) ? 1 : 0;
}

static int tls_is_all_zero(const c92_u8 *a, unsigned int len)
{
    unsigned int i;
    c92_u8 acc;

    acc = 0;
    for (i = 0; i < len; i++) {
        acc |= a[i];
    }
    return (acc == 0) ? 1 : 0;
}

static c92_u16 tls_get_u16(const c92_u8 *p)
{
    return (c92_u16)(((c92_u16)p[0] << 8) | (c92_u16)p[1]);
}

static c92_u32 tls_get_u24(const c92_u8 *p)
{
    return ((c92_u32)p[0] << 16) | ((c92_u32)p[1] << 8) | (c92_u32)p[2];
}

static void tls_put_u16(c92_u8 *p, unsigned int v)
{
    p[0] = (c92_u8)((v >> 8) & 0xFFU);
    p[1] = (c92_u8)(v & 0xFFU);
}

static void tls_put_u24(c92_u8 *p, unsigned int v)
{
    p[0] = 0;
    p[1] = (c92_u8)((v >> 8) & 0xFFU);
    p[2] = (c92_u8)(v & 0xFFU);
}

static int tls_is_ipv4_literal(const char *s)
{
    unsigned int dots;
    unsigned int digits;
    unsigned int val;
    unsigned int i;
    char ch;

    if (s == NULL || s[0] == '\0') {
        return 1;
    }
    dots = 0;
    digits = 0;
    val = 0;
    for (i = 0; s[i] != '\0'; i++) {
        ch = s[i];
        if (ch >= '0' && ch <= '9') {
            val = val * 10U + (unsigned int)(ch - '0');
            if (val > 255U) {
                return 0;
            }
            digits++;
        } else if (ch == '.') {
            if (digits == 0 || dots >= 3) {
                return 0;
            }
            dots++;
            digits = 0;
            val = 0;
        } else {
            return 0;
        }
    }
    return (dots == 3 && digits > 0) ? 1 : 0;
}

static void tls_hash_snapshot(const C92_SHA256 *hs_ctx, c92_u8 out[32])
{
    C92_SHA256 copy;

    copy = *hs_ctx;
    c92_sha256_final(&copy, out);
    tls_zero(&copy, sizeof(copy));
}

static void tls_make_nonce(const c92_u8 iv[12], c92_u32 seq_hi, c92_u32 seq_lo, c92_u8 out[12])
{
    unsigned int i;

    for (i = 0; i < 12; i++) {
        out[i] = iv[i];
    }
    out[4]  ^= (c92_u8)((seq_hi >> 24) & 0xFFUL);
    out[5]  ^= (c92_u8)((seq_hi >> 16) & 0xFFUL);
    out[6]  ^= (c92_u8)((seq_hi >> 8)  & 0xFFUL);
    out[7]  ^= (c92_u8)(seq_hi         & 0xFFUL);
    out[8]  ^= (c92_u8)((seq_lo >> 24) & 0xFFUL);
    out[9]  ^= (c92_u8)((seq_lo >> 16) & 0xFFUL);
    out[10] ^= (c92_u8)((seq_lo >> 8)  & 0xFFUL);
    out[11] ^= (c92_u8)(seq_lo         & 0xFFUL);
}

static int tls_seq_inc(c92_u32 *hi, c92_u32 *lo)
{
    if (*hi == 0xFFFFFFFFUL && *lo == 0xFFFFFFFFUL) {
        return TLS92_ERR_PROTO;
    }
    (*lo)++;
    if (*lo == 0UL) {
        (*hi)++;
    }
    return TLS92_OK;
}

static void tls_derive_key_iv(const c92_u8 secret[32], c92_u8 key[32], c92_u8 iv[12])
{
    c92_hkdf_expand_label(secret, "key", NULL, 0, key, 32);
    c92_hkdf_expand_label(secret, "iv",  NULL, 0, iv,  12);
}

/* ---------- X.509 Root Store & Certificate Capture Helpers ---------- */

static void tls_far_copy(unsigned char TLS92_FAR *dst,
                         const unsigned char TLS92_FAR *src,
                         unsigned int len)
{
    unsigned int i;
    for (i = 0U; i < len; i++) {
        dst[i] = src[i];
    }
}

static unsigned int tls_der_total_len(const unsigned char TLS92_FAR *p,
                                      unsigned long max_len)
{
    unsigned int l;

    if (p == NULL || max_len < 4UL || p[0] != 0x30U) {
        return 0U;
    }
    if (p[1] == 0x82U) {
        l = 4U + (((unsigned int)p[2] << 8) | (unsigned int)p[3]);
    } else if (p[1] == 0x81U) {
        l = 3U + (unsigned int)p[2];
    } else if ((p[1] & 0x80U) == 0U) {
        l = 2U + (unsigned int)p[1];
    } else {
        return 0U;
    }
    return ((unsigned long)l <= max_len) ? l : 0U;
}

static void tls_free_roots(void)
{
#if TLS92_WIN16
    if (g_roots_hmem != (HGLOBAL)0) {
        GlobalFree(g_roots_hmem);
        g_roots_hmem = (HGLOBAL)0;
    }
#else
    if (g_roots_buf != NULL) {
        free(g_roots_buf);
        g_roots_buf = NULL;
    }
#endif
    g_roots_total = 0U;
    g_root_count = 0;
}

static const unsigned char TLS92_FAR *tls_lock_roots(void)
{
#if TLS92_WIN16
    if (g_roots_hmem == (HGLOBAL)0) {
        return NULL;
    }
    return (const unsigned char TLS92_FAR *)GlobalLock(g_roots_hmem);
#else
    return g_roots_buf;
#endif
}

static void tls_unlock_roots(void)
{
#if TLS92_WIN16
    if (g_roots_hmem != (HGLOBAL)0) {
        GlobalUnlock(g_roots_hmem);
    }
#endif
}

int tls92_set_roots(const unsigned char TLS92_FAR * const *ders,
                    const unsigned int *lens,
                    int count)
{
    unsigned long total;
    unsigned int dlen[TLS92_MAX_ROOTS];
    unsigned int off;
    unsigned char TLS92_FAR *dst;
    int i;

    if (count < 0 || count > TLS92_MAX_ROOTS) {
        tls_set_err(NULL, "invalid root CA count");
        return TLS92_ERR_PARAM;
    }
    if (count == 0) {
        tls_free_roots();
        return 0;
    }
    if (ders == NULL || lens == NULL) {
        tls_set_err(NULL, "NULL root CA array");
        return TLS92_ERR_PARAM;
    }

    total = 0UL;
    for (i = 0; i < count; i++) {
        if (ders[i] == NULL || lens[i] < 4U) {
            tls_set_err(NULL, "invalid root CA DER entry");
            return TLS92_ERR_PARAM;
        }
        dlen[i] = tls_der_total_len(ders[i], (unsigned long)lens[i]);
        if (dlen[i] == 0U) {
            tls_set_err(NULL, "malformed root CA DER length");
            return TLS92_ERR_PARAM;
        }
        total += (unsigned long)dlen[i];
        if (total > 32768UL) {
            tls_set_err(NULL, "root CA store exceeds 32 KB");
            return TLS92_ERR_MEM;
        }
    }

    tls_free_roots();
#if TLS92_WIN16
    g_roots_hmem = GlobalAlloc(GMEM_MOVEABLE, (DWORD)total);
    if (g_roots_hmem == (HGLOBAL)0) {
        tls_set_err(NULL, "GlobalAlloc failed for root CA store");
        return TLS92_ERR_MEM;
    }
    dst = (unsigned char TLS92_FAR *)GlobalLock(g_roots_hmem);
    if (dst == NULL) {
        tls_free_roots();
        tls_set_err(NULL, "GlobalLock failed for root CA store");
        return TLS92_ERR_MEM;
    }
#else
    g_roots_buf = (c92_u8 *)malloc((size_t)total);
    if (g_roots_buf == NULL) {
        tls_set_err(NULL, "malloc failed for root CA store");
        return TLS92_ERR_MEM;
    }
    dst = g_roots_buf;
#endif

    off = 0U;
    for (i = 0; i < count; i++) {
        tls_far_copy(dst + off, ders[i], dlen[i]);
        g_root_off[i] = off;
        g_root_len[i] = dlen[i];
        off += dlen[i];
    }
    g_roots_total = off;
    g_root_count = count;
    tls_unlock_roots();
    return count;
}

#if TLS92_WIN16
int tls92_load_win16_roots(HINSTANCE hInst)
{
    static const int res_ids[3] = {
        X509_RES_ISRG_X1,
        X509_RES_GTS_R1,
        X509_RES_DIGICERT_G2
    };
    HRSRC hRes[3];
    HGLOBAL hData[3];
    const unsigned char far *ptrs[3];
    unsigned int lens[3];
    int found;
    int i;
    int rc;

    found = 0;
    for (i = 0; i < 3; i++) {
        hRes[i] = FindResource(hInst, MAKEINTRESOURCE(res_ids[i]), RT_RCDATA);
        if (hRes[i] == (HRSRC)0) {
            hData[i] = (HGLOBAL)0;
            continue;
        }
        hData[i] = LoadResource(hInst, hRes[i]);
        if (hData[i] == (HGLOBAL)0) {
            continue;
        }
        ptrs[found] = (const unsigned char far *)LockResource(hData[i]);
        if (ptrs[found] == NULL) {
            FreeResource(hData[i]);
            hData[i] = (HGLOBAL)0;
            continue;
        }
        lens[found] = tls_der_total_len(ptrs[found], (unsigned long)SizeofResource(hInst, hRes[i]));
        if (lens[found] == 0U) {
            UnlockResource(hData[i]);
            FreeResource(hData[i]);
            hData[i] = (HGLOBAL)0;
            continue;
        }
        found++;
    }

    if (found == 0) {
        tls_set_err(NULL, "no RCDATA root CAs found in executable");
        return TLS92_ERR_AUTH;
    }

    rc = tls92_set_roots(ptrs, lens, found);

    for (i = 0; i < 3; i++) {
        if (hData[i] != (HGLOBAL)0) {
            UnlockResource(hData[i]);
            FreeResource(hData[i]);
        }
    }
    return rc;
}
#endif

int tls92_set_verify(int enable)
{
    g_verify_mode = enable ? 1 : 0;
    return TLS92_OK;
}

int tls92_cert_verified(TLS92_CTX *ctx)
{
    if (ctx == NULL) {
        return 0;
    }
    return ctx->cert_verified ? 1 : 0;
}

typedef struct {
#if TLS92_WIN16
    HGLOBAL       hbuf;
#endif
    unsigned char TLS92_FAR *buf;
    unsigned int  used;
    unsigned int  cert_off[TLS92_MAX_CERTS];
    unsigned int  cert_len[TLS92_MAX_CERTS];
    int           cert_count;
    int           overflow;
    /* Streaming RFC 8446 Certificate message parser */
    int           stage;
    c92_u32       rem;
    c92_u32       list_rem;
    c92_u8        tmp[3];
    unsigned int  tmp_pos;
    /* CertificateVerify capture (stored at buf + TLS92_CERT_BUF_SIZE) */
    c92_u8        cv_hash[32];
    unsigned int  cv_len;
    int           cv_overflow;
} TLS92_CERT_CAP;

static int tls_cap_alloc(TLS92_CERT_CAP *cap)
{
    tls_zero(cap, (unsigned int)sizeof(*cap));
#if TLS92_WIN16
    cap->hbuf = GlobalAlloc(GMEM_MOVEABLE, (DWORD)TLS92_CAPTURE_SIZE);
    if (cap->hbuf == (HGLOBAL)0) {
        return TLS92_ERR_MEM;
    }
    cap->buf = (unsigned char TLS92_FAR *)GlobalLock(cap->hbuf);
    if (cap->buf == NULL) {
        GlobalFree(cap->hbuf);
        cap->hbuf = (HGLOBAL)0;
        return TLS92_ERR_MEM;
    }
#else
    cap->buf = (unsigned char *)calloc(1U, TLS92_CAPTURE_SIZE);
    if (cap->buf == NULL) {
        return TLS92_ERR_MEM;
    }
#endif
    return TLS92_OK;
}

static void tls_cap_free(TLS92_CERT_CAP *cap)
{
#if TLS92_WIN16
    if (cap->hbuf != (HGLOBAL)0) {
        GlobalUnlock(cap->hbuf);
        GlobalFree(cap->hbuf);
        cap->hbuf = (HGLOBAL)0;
    }
    cap->buf = NULL;
#else
    if (cap->buf != NULL) {
        free(cap->buf);
        cap->buf = NULL;
    }
#endif
}

static void tls_cap_feed_cert(TLS92_CERT_CAP *cap, const c92_u8 *data, unsigned int len)
{
    unsigned int i;
    c92_u8 b;

    if (cap->buf == NULL || cap->overflow) {
        return;
    }
    i = 0U;
    while (i < len) {
        if (cap->stage == 4) {
            /* Bulk copy DER cert bytes */
            unsigned int take;
            take = len - i;
            if ((c92_u32)take > cap->rem) {
                take = (unsigned int)cap->rem;
            }
            if ((unsigned long)cap->used + (unsigned long)take > (unsigned long)TLS92_CERT_BUF_SIZE) {
                cap->overflow = 1;
                return;
            }
            tls_far_copy(cap->buf + cap->used, data + i, take);
            cap->used += take;
            i += take;
            cap->rem -= (c92_u32)take;
            cap->list_rem -= (c92_u32)take;
            if (cap->rem == 0UL) {
                cap->cert_count++;
                cap->tmp_pos = 0U;
                cap->stage = 5; /* ext_len (2B) */
            }
            continue;
        }
        if (cap->stage == 1 || cap->stage == 6) {
            /* Skip certificate_request_context or CertificateEntry.extensions */
            unsigned int take;
            take = len - i;
            if ((c92_u32)take > cap->rem) {
                take = (unsigned int)cap->rem;
            }
            i += take;
            cap->rem -= (c92_u32)take;
            if (cap->stage == 6) {
                cap->list_rem -= (c92_u32)take;
            }
            if (cap->rem == 0UL) {
                if (cap->stage == 1) {
                    cap->tmp_pos = 0U;
                    cap->stage = 2; /* list_len (3B) */
                } else {
                    if (cap->list_rem == 0UL) {
                        cap->stage = 7;
                    } else {
                        cap->tmp_pos = 0U;
                        cap->stage = 3; /* next cert_len (3B) */
                    }
                }
            }
            continue;
        }

        b = data[i++];
        if (cap->stage == 0) {
            /* certificate_request_context length (1B) */
            cap->rem = (c92_u32)b;
            cap->tmp_pos = 0U;
            cap->stage = (cap->rem == 0UL) ? 2 : 1;
        } else if (cap->stage == 2) {
            /* certificate_list length (3B) */
            cap->tmp[cap->tmp_pos++] = b;
            if (cap->tmp_pos == 3U) {
                cap->list_rem = tls_get_u24(cap->tmp);
                cap->tmp_pos = 0U;
                cap->stage = (cap->list_rem == 0UL) ? 7 : 3;
            }
        } else if (cap->stage == 3) {
            /* cert_data length (3B) */
            if (cap->list_rem == 0UL) {
                cap->overflow = 1;
                return;
            }
            cap->list_rem--;
            cap->tmp[cap->tmp_pos++] = b;
            if (cap->tmp_pos == 3U) {
                c92_u32 clen;
                clen = tls_get_u24(cap->tmp);
                if (clen == 0UL || clen > cap->list_rem || clen > (c92_u32)TLS92_CERT_BUF_SIZE) {
                    cap->overflow = 1;
                    return;
                }
                if (cap->cert_count >= TLS92_MAX_CERTS) {
                    cap->overflow = 1;
                    return;
                }
                if ((unsigned long)cap->used + (unsigned long)clen > (unsigned long)TLS92_CERT_BUF_SIZE) {
                    cap->overflow = 1;
                    return;
                }
                cap->cert_off[cap->cert_count] = cap->used;
                cap->cert_len[cap->cert_count] = (unsigned int)clen;
                cap->rem = clen;
                cap->stage = 4;
            }
        } else if (cap->stage == 5) {
            /* extensions length (2B) */
            if (cap->list_rem == 0UL) {
                cap->overflow = 1;
                return;
            }
            cap->list_rem--;
            cap->tmp[cap->tmp_pos++] = b;
            if (cap->tmp_pos == 2U) {
                cap->rem = (c92_u32)tls_get_u16(cap->tmp);
                if (cap->rem > cap->list_rem) {
                    cap->overflow = 1;
                    return;
                }
                if (cap->rem == 0UL) {
                    cap->stage = (cap->list_rem == 0UL) ? 7 : 3;
                    cap->tmp_pos = 0U;
                } else {
                    cap->stage = 6;
                }
            }
        } else {
            /* Extra trailing bytes after list */
            return;
        }
    }
}

static void tls_cap_feed_cv(TLS92_CERT_CAP *cap, const c92_u8 *data, unsigned int len)
{
    if (cap->buf == NULL || cap->cv_overflow) {
        return;
    }
    if ((unsigned long)cap->cv_len + (unsigned long)len > (unsigned long)TLS92_CV_BUF_SIZE) {
        cap->cv_overflow = 1;
        return;
    }
    tls_far_copy(cap->buf + TLS92_CERT_BUF_SIZE + cap->cv_len, data, len);
    cap->cv_len += len;
}

static int tls_check_ca(const X509_CERT *ca, unsigned int intermediates_below)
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

static int tls_verify_cert_verify(TLS92_CTX *ctx,
                                  const X509_CERT *leaf,
                                  const TLS92_CERT_CAP *cap,
                                  c92_u8 *cv_near)
{
    c92_u8 content[130];
    c92_u8 digest[64];
    c92_u16 alg;
    unsigned int sig_len;
    unsigned int i;
    int rc;

    if (cap->cv_overflow || cap->cv_len < 4U) {
        tls_set_err(ctx, "TLS CertificateVerify missing or oversized");
        return TLS92_ERR_AUTH;
    }
    tls_far_copy(cv_near, cap->buf + TLS92_CERT_BUF_SIZE, cap->cv_len);
    alg = tls_get_u16(cv_near);
    sig_len = (unsigned int)tls_get_u16(cv_near + 2);
    if (4U + sig_len != cap->cv_len) {
        tls_set_err(ctx, "TLS CertificateVerify length mismatch");
        return TLS92_ERR_AUTH;
    }

    /* RFC 8446 sec 4.4.3 signed content (130 bytes) */
    for (i = 0U; i < 64U; i++) {
        content[i] = 0x20U;
    }
    memcpy(content + 64, "TLS 1.3, server CertificateVerify", 33U);
    content[97] = 0x00U;
    memcpy(content + 98, cap->cv_hash, 32U);

    rc = X509_ERR_UNSUPPORTED;
    if (alg == TLS92_SIG_ECDSA_P256_SHA256) {
        if (leaf->key_type == X509_KEY_EC_P256) {
            c92_sha256(content, 130U, digest);
            rc = x509_ecdsa_verify(X509_KEY_EC_P256, leaf->ec_pt, leaf->ec_pt_len,
                                   digest, 32U, cv_near + 4, sig_len);
        }
    } else if (alg == TLS92_SIG_ECDSA_P384_SHA384) {
        if (leaf->key_type == X509_KEY_EC_P384) {
            ed25519_sha384(content, 130U, digest);
            rc = x509_ecdsa_verify(X509_KEY_EC_P384, leaf->ec_pt, leaf->ec_pt_len,
                                   digest, 48U, cv_near + 4, sig_len);
        }
    } else if (alg == TLS92_SIG_RSA_PSS_SHA256) {
        if (leaf->key_type == X509_KEY_RSA) {
            c92_sha256(content, 130U, digest);
            rc = x509_rsa_verify_pss(leaf->rsa_n, leaf->rsa_n_len,
                                     leaf->rsa_e, leaf->rsa_e_len,
                                     cv_near + 4, sig_len,
                                     X509_HASH_SHA256, X509_HASH_SHA256, 32,
                                     digest, 32U);
        }
    } else if (alg == TLS92_SIG_RSA_PSS_SHA384) {
        if (leaf->key_type == X509_KEY_RSA) {
            ed25519_sha384(content, 130U, digest);
            rc = x509_rsa_verify_pss(leaf->rsa_n, leaf->rsa_n_len,
                                     leaf->rsa_e, leaf->rsa_e_len,
                                     cv_near + 4, sig_len,
                                     X509_HASH_SHA384, X509_HASH_SHA384, 48,
                                     digest, 48U);
        }
    } else if (alg == TLS92_SIG_RSA_PSS_SHA512) {
        if (leaf->key_type == X509_KEY_RSA) {
            ed25519_sha512(content, 130U, digest);
            rc = x509_rsa_verify_pss(leaf->rsa_n, leaf->rsa_n_len,
                                     leaf->rsa_e, leaf->rsa_e_len,
                                     cv_near + 4, sig_len,
                                     X509_HASH_SHA512, X509_HASH_SHA512, 64,
                                     digest, 64U);
        }
    } else if (alg == TLS92_SIG_ED25519) {
        if (leaf->key_type == X509_KEY_ED25519 && leaf->ec_pt_len == 32U && sig_len == 64U) {
            rc = (ed25519_verify(cv_near + 4, content, 130U, leaf->ec_pt) == 0)
                 ? X509_OK : X509_ERR_SIG_INVALID;
        }
    }

    if (rc != X509_OK) {
        tls_set_err(ctx, "TLS CertificateVerify signature invalid");
        return TLS92_ERR_AUTH;
    }
    return TLS92_OK;
}

static int tls_verify_server_identity(TLS92_CTX *ctx,
                                      const TLS92_CERT_CAP *cap,
                                      const char *sni_host)
{
    const unsigned char TLS92_FAR *roots_ptr;
    X509_TIME now;
    X509_CERT cur;
    X509_CERT cand;
    unsigned int cur_len;
    unsigned int cand_len;
    unsigned int depth;
    unsigned int max_depth;
    int used_mask;
    int i;
    int rc;
    int verified_root;
    char msg[TLS92_ERR_CAP];
    unsigned int mpos;

    if (g_root_count <= 0) {
        tls_set_err(ctx, "X.509 verification enabled but no root CAs loaded");
        return TLS92_ERR_AUTH;
    }
    if (cap->buf == NULL || cap->overflow || cap->cert_count <= 0) {
        tls_set_err(ctx, "X.509 certificate chain missing or too large");
        return TLS92_ERR_AUTH;
    }

    rc = x509_get_now(&now);
    if (rc != X509_OK) {
        tls_set_err(ctx, "X.509 failed to read system UTC time");
        return TLS92_ERR_AUTH;
    }

    /* Use ctx->rec_buf (already in DGROUP) as near scratch for cur + cand DER */
    cur_len = cap->cert_len[0];
    if (cur_len == 0U || cur_len > TLS92_REC_BUF_SIZE) {
        tls_set_err(ctx, "X.509 leaf certificate exceeds buffer");
        return TLS92_ERR_AUTH;
    }
    tls_far_copy(ctx->rec_buf, cap->buf + cap->cert_off[0], cur_len);

    rc = x509_parse(ctx->rec_buf, cur_len, &cur);
    if (rc != X509_OK) {
        mpos = 0U;
        msg[0] = '\0';
        tls_append_str(msg, sizeof(msg), &mpos, "X.509 leaf parse: ");
        tls_append_str(msg, sizeof(msg), &mpos, x509_strerror(rc));
        tls_set_err(ctx, msg);
        return TLS92_ERR_AUTH;
    }

    rc = x509_check_time(&cur, &now);
    if (rc != X509_OK) {
        mpos = 0U;
        msg[0] = '\0';
        tls_append_str(msg, sizeof(msg), &mpos, "X.509 leaf ");
        tls_append_str(msg, sizeof(msg), &mpos, x509_strerror(rc));
        tls_set_err(ctx, msg);
        return TLS92_ERR_AUTH;
    }

    if (sni_host != NULL && sni_host[0] != '\0' && !tls_is_ipv4_literal(sni_host)) {
        rc = x509_check_hostname(&cur, sni_host);
        if (rc != X509_OK) {
            tls_set_err(ctx, "X.509 hostname mismatch");
            return TLS92_ERR_AUTH;
        }
    }

    /* Verify TLS 1.3 CertificateVerify proof-of-possession using leaf pubkey */
    if (cur_len + cap->cv_len > TLS92_REC_BUF_SIZE) {
        tls_set_err(ctx, "TLS CertificateVerify exceeds scratch buffer");
        return TLS92_ERR_AUTH;
    }
    rc = tls_verify_cert_verify(ctx, &cur, cap, ctx->rec_buf + cur_len);
    if (rc != TLS92_OK) {
        return rc;
    }

    roots_ptr = tls_lock_roots();
    if (roots_ptr == NULL) {
        tls_set_err(ctx, "X.509 root CA lock failed");
        return TLS92_ERR_AUTH;
    }

    verified_root = 0;
    used_mask = 1;
    max_depth = (unsigned int)cap->cert_count;

    for (depth = 0U; depth <= max_depth && !verified_root; depth++) {
        /* 1. Direct DER match against trusted root */
        for (i = 0; i < g_root_count; i++) {
            cand_len = g_root_len[i];
            if (cur.der_len == cand_len && (cur_len + cand_len <= TLS92_REC_BUF_SIZE)) {
                tls_far_copy(ctx->rec_buf + cur_len, roots_ptr + g_root_off[i], cand_len);
                if (memcmp(cur.der, ctx->rec_buf + cur_len, cur.der_len) == 0) {
                    verified_root = 1;
                    break;
                }
            }
        }
        if (verified_root) {
            break;
        }

        /* 2. Signed directly by a trusted root */
        for (i = 0; i < g_root_count; i++) {
            cand_len = g_root_len[i];
            if (cur_len + cand_len > TLS92_REC_BUF_SIZE) {
                continue;
            }
            tls_far_copy(ctx->rec_buf + cur_len, roots_ptr + g_root_off[i], cand_len);
            if (x509_parse(ctx->rec_buf + cur_len, cand_len, &cand) != X509_OK) {
                continue;
            }
            if (cur.issuer_len != cand.subject_len ||
                memcmp(cur.issuer, cand.subject, cur.issuer_len) != 0) {
                continue;
            }
            if (x509_check_time(&cand, &now) != X509_OK) {
                continue;
            }
            if (tls_check_ca(&cand, depth) != X509_OK) {
                continue;
            }
            if (x509_verify_sig(&cur, &cand) == X509_OK) {
                verified_root = 1;
                break;
            }
        }
        if (verified_root) {
            break;
        }

        /* 3. Walk to matching intermediate certificate */
        for (i = 1; i < cap->cert_count; i++) {
            if ((used_mask & (1 << i)) != 0) {
                continue;
            }
            cand_len = cap->cert_len[i];
            if (cand_len == 0U || cur_len + cand_len > TLS92_REC_BUF_SIZE) {
                continue;
            }
            tls_far_copy(ctx->rec_buf + cur_len, cap->buf + cap->cert_off[i], cand_len);
            if (x509_parse(ctx->rec_buf + cur_len, cand_len, &cand) != X509_OK) {
                continue;
            }
            if (cur.issuer_len != cand.subject_len ||
                memcmp(cur.issuer, cand.subject, cur.issuer_len) != 0) {
                continue;
            }
            if (x509_check_time(&cand, &now) != X509_OK) {
                continue;
            }
            if (tls_check_ca(&cand, depth) != X509_OK) {
                continue;
            }
            if (x509_verify_sig(&cur, &cand) == X509_OK) {
                used_mask |= (1 << i);
                memmove(ctx->rec_buf, ctx->rec_buf + cur_len, cand_len);
                cur_len = cand_len;
                if (x509_parse(ctx->rec_buf, cur_len, &cur) != X509_OK) {
                    tls_unlock_roots();
                    tls_set_err(ctx, "X.509 intermediate re-parse failed");
                    return TLS92_ERR_AUTH;
                }
                break;
            }
        }
        if (i == cap->cert_count) {
            break;
        }
    }

    tls_unlock_roots();
    if (!verified_root) {
        tls_set_err(ctx, "X.509 untrusted certificate chain");
        return TLS92_ERR_AUTH;
    }
    return TLS92_OK;
}

/* ---------- Low-level I/O helpers ---------- */

static int tls_send_all(TLS92_CTX *ctx, const unsigned char *buf, unsigned int len)
{
    unsigned int sent;
    int rc;

    sent = 0;
    while (sent < len) {
        rc = ctx->send_fn(ctx->io, buf + sent, len - sent);
        if (rc <= 0) {
            ctx->io_error = 1;
            tls_set_err(ctx, "transport send failed");
            return TLS92_ERR_IO;
        }
        sent += (unsigned int)rc;
    }
    return TLS92_OK;
}

/*
 * Read exactly len bytes into buf.
 * If allow_eof_at_zero is non-zero and EOF occurs before any byte is read,
 * returns 0 (clean EOF). Otherwise returns 1 on full read, or negative err.
 */
static int tls_recv_exact(TLS92_CTX *ctx, unsigned char *buf, unsigned int len,
                          unsigned int timeout_ms, int allow_eof_at_zero)
{
    unsigned int got;
    int rc;

    got = 0;
    while (got < len) {
        rc = ctx->recv_fn(ctx->io, buf + got, len - got, timeout_ms);
        if (rc == 0) {
            if (got == 0 && allow_eof_at_zero) {
                return 0;
            }
            ctx->io_error = 1;
            tls_set_err(ctx, "unexpected EOF reading TLS record");
            return TLS92_ERR_IO;
        }
        if (rc < 0) {
            ctx->io_error = 1;
            tls_set_err(ctx, "transport recv failed or timed out");
            return TLS92_ERR_IO;
        }
        got += (unsigned int)rc;
    }
    return 1;
}

/* ---------- Record encryption / decryption ---------- */

static int tls_send_encrypted_small(TLS92_CTX *ctx, c92_u8 inner_type,
                                    const c92_u8 *payload, unsigned int plen)
{
    c92_u8 out[80];
    c92_u8 nonce[12];
    unsigned int ct_len;
    unsigned int i;
    int rc;

    if (plen > 56U) {
        tls_set_err(ctx, "internal small record overflow");
        return TLS92_ERR_PROTO;
    }
    ct_len = plen + 1U;
    out[0] = RT_APPDATA;
    out[1] = 0x03;
    out[2] = 0x03;
    tls_put_u16(out + 3, ct_len + 16U);

    for (i = 0; i < plen; i++) {
        out[5 + i] = payload[i];
    }
    out[5 + plen] = inner_type;

    tls_make_nonce(ctx->c_iv, ctx->c_seq_hi, ctx->c_seq_lo, nonce);
    rc = c92_aead_seal(ctx->c_key, nonce, out, 5, out + 5, ct_len, out + 5, out + 5 + ct_len);
    tls_zero(nonce, sizeof(nonce));
    if (rc != 0) {
        tls_set_err(ctx, "aead seal failed");
        return TLS92_ERR_PROTO;
    }
    rc = tls_seq_inc(&ctx->c_seq_hi, &ctx->c_seq_lo);
    if (rc != TLS92_OK) {
        tls_set_err(ctx, "client sequence overflow");
        return rc;
    }
    return tls_send_all(ctx, out, 5U + ct_len + 16U);
}

/*
 * Reads one TLS record into ctx->rec_buf.
 * Returns:
 *   1  : decrypted or plaintext record ready (*out_type, *out_len)
 *   0  : clean EOF before record header (only when allow_eof != 0)
 *  <0  : TLS92_ERR_*
 */
static int tls_read_record(TLS92_CTX *ctx, unsigned int timeout_ms,
                           int allow_eof, int encrypted_only,
                           c92_u8 *out_type, unsigned int *out_len,
                           int *out_was_enc)
{
    c92_u8 hdr[5];
    c92_u8 nonce[12];
    c92_u8 rec_type;
    unsigned int rec_len;
    unsigned int ct_len;
    unsigned int idx;
    int rc;

    if (out_was_enc != NULL) {
        *out_was_enc = 0;
    }
    rc = tls_recv_exact(ctx, hdr, 5U, timeout_ms, allow_eof);
    if (rc <= 0) {
        return rc;
    }
    rec_type = hdr[0];
    if (hdr[1] != 0x03 || hdr[2] > 0x04) {
        tls_set_err(ctx, "invalid TLS record legacy version");
        return TLS92_ERR_VER;
    }
    rec_len = (unsigned int)tls_get_u16(hdr + 3);
    if (rec_len > TLS92_MAX_ENC_PAYLOAD || rec_len > TLS92_REC_BUF_SIZE) {
        tls_set_err(ctx, "TLS record exceeds maximum length");
        return TLS92_ERR_PROTO;
    }

    if (rec_len > 0U) {
        rc = tls_recv_exact(ctx, ctx->rec_buf, rec_len, timeout_ms, 0);
        if (rc <= 0) {
            return (rc == 0) ? TLS92_ERR_IO : rc;
        }
    }

    if (rec_type == RT_APPDATA) {
        if (!ctx->hs_keys_ready && !ctx->app_keys_ready) {
            tls_set_err(ctx, "unexpected encrypted record before key setup");
            return TLS92_ERR_PROTO;
        }
        if (rec_len < 17U) {
            tls_set_err(ctx, "truncated encrypted TLS record");
            return TLS92_ERR_PROTO;
        }
        ct_len = rec_len - 16U;
        tls_make_nonce(ctx->s_iv, ctx->s_seq_hi, ctx->s_seq_lo, nonce);
        rc = c92_aead_open(ctx->s_key, nonce, hdr, 5U,
                           ctx->rec_buf, ct_len, ctx->rec_buf + ct_len,
                           ctx->rec_buf);
        tls_zero(nonce, sizeof(nonce));
        if (rc != 0) {
            tls_set_err(ctx, "TLS record AEAD authentication failed");
            return TLS92_ERR_AUTH;
        }
        rc = tls_seq_inc(&ctx->s_seq_hi, &ctx->s_seq_lo);
        if (rc != TLS92_OK) {
            tls_set_err(ctx, "server sequence overflow");
            return rc;
        }
        /* Strip zero padding and find inner ContentType (RFC 8446 sec 5.4) */
        idx = ct_len;
        while (idx > 0U && ctx->rec_buf[idx - 1U] == 0x00) {
            idx--;
        }
        if (idx == 0U) {
            tls_set_err(ctx, "TLS 1.3 record missing inner content type");
            return TLS92_ERR_PROTO;
        }
        *out_type = ctx->rec_buf[idx - 1U];
        *out_len = idx - 1U;
        if (*out_len > TLS92_MAX_PLAINTEXT) {
            tls_set_err(ctx, "decrypted TLS plaintext exceeds 16384 bytes");
            return TLS92_ERR_PROTO;
        }
        if (out_was_enc != NULL) {
            *out_was_enc = 1;
        }
        return 1;
    }

    if (encrypted_only) {
        if (rec_type == RT_ALERT && rec_len == 2U) {
            tls_set_alert_err(ctx, "plaintext alert",
                              (unsigned int)ctx->rec_buf[0],
                              (unsigned int)ctx->rec_buf[1]);
            return TLS92_ERR_ALERT;
        }
        tls_set_err(ctx, "unexpected plaintext record after encryption active");
        return TLS92_ERR_PROTO;
    }

    *out_type = rec_type;
    *out_len = rec_len;
    return 1;
}

/* ---------- Allocation helpers ---------- */

static TLS92_CTX *tls_alloc_ctx(void)
{
    TLS92_CTX *ctx;
#if TLS92_WIN16
    HLOCAL hmem;

    if (g_tls_rec_in_use) {
        tls_set_err(NULL, "Win16 record buffer busy (one active TLS conn)");
        return NULL;
    }
    hmem = LocalAlloc(LPTR, sizeof(TLS92_CTX));
    if (hmem == (HLOCAL)0) {
        tls_set_err(NULL, "LocalAlloc failed for TLS context");
        return NULL;
    }
    ctx = (TLS92_CTX *)LocalLock(hmem);
    if (ctx == NULL) {
        LocalFree(hmem);
        tls_set_err(NULL, "LocalLock failed for TLS context");
        return NULL;
    }
    tls_zero(ctx, sizeof(TLS92_CTX));
    ctx->hself = hmem;
    ctx->rec_buf = g_tls_rec_buf;
    g_tls_rec_in_use = 1;
    tls_zero(ctx->rec_buf, TLS92_REC_BUF_SIZE);
    return ctx;
#else
    ctx = (TLS92_CTX *)calloc(1, sizeof(TLS92_CTX));
    if (ctx == NULL) {
        tls_set_err(NULL, "calloc failed for TLS context");
        return NULL;
    }
    ctx->rec_buf = (unsigned char *)calloc(1, TLS92_REC_BUF_SIZE);
    if (ctx->rec_buf == NULL) {
        free(ctx);
        tls_set_err(NULL, "calloc failed for TLS record buffer");
        return NULL;
    }
    return ctx;
#endif
}

static void tls_free_ctx(TLS92_CTX *ctx)
{
#if TLS92_WIN16
    HLOCAL hmem;
#endif
    if (ctx == NULL) {
        return;
    }
    if (ctx->rec_buf != NULL) {
        tls_zero(ctx->rec_buf, TLS92_REC_BUF_SIZE);
#if TLS92_WIN16
        g_tls_rec_in_use = 0;
#else
        free(ctx->rec_buf);
#endif
        ctx->rec_buf = NULL;
    }
#if TLS92_WIN16
    hmem = ctx->hself;
    tls_zero(ctx, sizeof(TLS92_CTX));
    if (hmem != (HLOCAL)0) {
        LocalUnlock(hmem);
        LocalFree(hmem);
    }
#else
    tls_zero(ctx, sizeof(TLS92_CTX));
    free(ctx);
#endif
}

/* ---------- Handshake: ClientHello ---------- */

static int tls_send_client_hello(TLS92_CTX *ctx,
                                 const char *sni_host,
                                 const c92_u8 session_id[32],
                                 const c92_u8 client_pub[32],
                                 C92_SHA256 *transcript)
{
    c92_u8 *buf;
    c92_u8 client_random[32];
    unsigned int pos;
    unsigned int ext_len_pos;
    unsigned int ext_start;
    unsigned int ch_len;
    unsigned int sni_len;
    unsigned int i;

    buf = ctx->rec_buf;
    c92_rng_bytes(client_random, 32);

    pos = 5; /* reserve 5-byte TLS record header */
    buf[pos++] = HS_CLIENT_HELLO;
    buf[pos++] = 0; /* 3-byte handshake length placeholder */
    buf[pos++] = 0;
    buf[pos++] = 0;

    /* legacy_version = 0x0303 (TLS 1.2) */
    buf[pos++] = 0x03;
    buf[pos++] = 0x03;

    /* random (32B) */
    for (i = 0; i < 32; i++) {
        buf[pos++] = client_random[i];
    }
    tls_zero(client_random, sizeof(client_random));

    /* legacy_session_id (32B random for middlebox compat) */
    buf[pos++] = 32;
    for (i = 0; i < 32; i++) {
        buf[pos++] = session_id[i];
    }

    /* cipher_suites: TLS_CHACHA20_POLY1305_SHA256 (0x1303) */
    buf[pos++] = 0x00;
    buf[pos++] = 0x02;
    buf[pos++] = 0x13;
    buf[pos++] = 0x03;

    /* legacy_compression_methods: null (0x00) */
    buf[pos++] = 0x01;
    buf[pos++] = 0x00;

    /* extensions length placeholder */
    ext_len_pos = pos;
    buf[pos++] = 0;
    buf[pos++] = 0;
    ext_start = pos;

    /* server_name (SNI) - omit for IPv4 literals per RFC 6066 sec 3 */
    if (sni_host != NULL && sni_host[0] != '\0' && !tls_is_ipv4_literal(sni_host)) {
        sni_len = (unsigned int)strlen(sni_host);
        if (sni_len > 253U) {
            tls_set_err(ctx, "SNI hostname too long");
            return TLS92_ERR_PARAM;
        }
        buf[pos++] = 0x00; /* ext type 0x0000 */
        buf[pos++] = 0x00;
        tls_put_u16(buf + pos, sni_len + 5U);
        pos += 2;
        tls_put_u16(buf + pos, sni_len + 3U);
        pos += 2;
        buf[pos++] = 0x00; /* host_name */
        tls_put_u16(buf + pos, sni_len);
        pos += 2;
        for (i = 0; i < sni_len; i++) {
            buf[pos++] = (c92_u8)sni_host[i];
        }
    }

    /* supported_groups (0x000a): x25519 (0x001d) */
    buf[pos++] = 0x00;
    buf[pos++] = 0x0a;
    buf[pos++] = 0x00;
    buf[pos++] = 0x04;
    buf[pos++] = 0x00;
    buf[pos++] = 0x02;
    buf[pos++] = 0x00;
    buf[pos++] = 0x1d;

    /* signature_algorithms (0x000d):
     * ecdsa_secp256r1_sha256 (0x0403), rsa_pss_rsae_sha256 (0x0804),
     * ed25519 (0x0807), rsa_pkcs1_sha256 (0x0401),
     * ecdsa_secp384r1_sha384 (0x0503), rsa_pss_rsae_sha384 (0x0805) */
    buf[pos++] = 0x00;
    buf[pos++] = 0x0d;
    buf[pos++] = 0x00;
    buf[pos++] = 0x0e;
    buf[pos++] = 0x00;
    buf[pos++] = 0x0c;
    buf[pos++] = 0x04; buf[pos++] = 0x03;
    buf[pos++] = 0x08; buf[pos++] = 0x04;
    buf[pos++] = 0x08; buf[pos++] = 0x07;
    buf[pos++] = 0x04; buf[pos++] = 0x01;
    buf[pos++] = 0x05; buf[pos++] = 0x03;
    buf[pos++] = 0x08; buf[pos++] = 0x05;

    /* supported_versions (0x002b): TLS 1.3 (0x0304) */
    buf[pos++] = 0x00;
    buf[pos++] = 0x2b;
    buf[pos++] = 0x00;
    buf[pos++] = 0x03;
    buf[pos++] = 0x02;
    buf[pos++] = 0x03;
    buf[pos++] = 0x04;

    /* key_share (0x0033): x25519 (0x001d) 32-byte public key */
    buf[pos++] = 0x00;
    buf[pos++] = 0x33;
    buf[pos++] = 0x00;
    buf[pos++] = 0x26;
    buf[pos++] = 0x00;
    buf[pos++] = 0x24;
    buf[pos++] = 0x00;
    buf[pos++] = 0x1d;
    buf[pos++] = 0x00;
    buf[pos++] = 0x20;
    for (i = 0; i < 32; i++) {
        buf[pos++] = client_pub[i];
    }

    tls_put_u16(buf + ext_len_pos, pos - ext_start);
    ch_len = pos - 9U; /* body after 5B rec hdr + 4B hs hdr */
    tls_put_u24(buf + 6, ch_len);

    /* Record header: legacy record version 0x0301 for initial ClientHello */
    buf[0] = RT_HANDSHAKE;
    buf[1] = 0x03;
    buf[2] = 0x01;
    tls_put_u16(buf + 3, 4U + ch_len);

    /* Hash ClientHello handshake message (without 5B record header) */
    c92_sha256_update(transcript, buf + 5, 4U + ch_len);

    return tls_send_all(ctx, buf, pos);
}

/* ---------- Handshake: ServerHello ---------- */

static int tls_recv_server_hello(TLS92_CTX *ctx,
                                 const c92_u8 session_id[32],
                                 c92_u8 server_pub[32],
                                 C92_SHA256 *transcript)
{
    c92_u8 rtype;
    unsigned int rlen;
    unsigned int pos;
    unsigned int total;
    unsigned int sid_len;
    unsigned int ext_end;
    unsigned int ext_len;
    unsigned int ext_type;
    unsigned int ext_pos;
    unsigned int grp;
    unsigned int klen;
    unsigned int i;
    int got_ver;
    int got_ks;
    int rc;
    c92_u8 *sh;
    c92_u32 hs_len;

    /* Read ServerHello (skip optional CCS, fail on plaintext Alert) */
    for (;;) {
        rc = tls_read_record(ctx, TLS92_HS_TIMEOUT_MS, 0, 0, &rtype, &rlen, NULL);
        if (rc <= 0) {
            return (rc == 0) ? TLS92_ERR_IO : rc;
        }
        if (rtype == RT_CCS) {
            if (rlen != 1U || ctx->rec_buf[0] != 0x01 || ctx->ccs_count >= TLS92_MAX_CCS) {
                tls_set_err(ctx, "invalid ChangeCipherSpec before ServerHello");
                return TLS92_ERR_PROTO;
            }
            ctx->ccs_count++;
            continue;
        }
        if (rtype == RT_ALERT) {
            if (rlen == 2U) {
                tls_set_alert_err(ctx, "server alert after ClientHello",
                                  (unsigned int)ctx->rec_buf[0],
                                  (unsigned int)ctx->rec_buf[1]);
            } else {
                tls_set_err(ctx, "malformed alert after ClientHello");
            }
            return TLS92_ERR_ALERT;
        }
        if (rtype != RT_HANDSHAKE) {
            tls_set_err(ctx, "expected Handshake record for ServerHello");
            return TLS92_ERR_PROTO;
        }
        break;
    }

    /* Handle rare case where ServerHello is fragmented across 0x16 records */
    total = rlen;
    sh = ctx->rec_buf;
    if (total < 4U) {
        tls_set_err(ctx, "truncated ServerHello header");
        return TLS92_ERR_PROTO;
    }
    if (sh[0] != HS_SERVER_HELLO) {
        tls_set_err(ctx, "expected ServerHello handshake message");
        return TLS92_ERR_PROTO;
    }
    hs_len = tls_get_u24(sh + 1);
    if (hs_len < 38U || hs_len > 2048U) {
        tls_set_err(ctx, "invalid ServerHello length");
        return TLS92_ERR_PROTO;
    }
    while (total < 4U + (unsigned int)hs_len) {
        c92_u8 hdr[5];
        unsigned int chunk;

        rc = tls_recv_exact(ctx, hdr, 5U, TLS92_HS_TIMEOUT_MS, 0);
        if (rc <= 0) {
            return (rc == 0) ? TLS92_ERR_IO : rc;
        }
        if (hdr[0] != RT_HANDSHAKE) {
            tls_set_err(ctx, "non-handshake record during ServerHello");
            return TLS92_ERR_PROTO;
        }
        chunk = (unsigned int)tls_get_u16(hdr + 3);
        if (chunk == 0U || total + chunk > TLS92_REC_BUF_SIZE) {
            tls_set_err(ctx, "invalid fragmented ServerHello record");
            return TLS92_ERR_PROTO;
        }
        rc = tls_recv_exact(ctx, sh + total, chunk, TLS92_HS_TIMEOUT_MS, 0);
        if (rc <= 0) {
            return (rc == 0) ? TLS92_ERR_IO : rc;
        }
        total += chunk;
    }
    if (total != 4U + (unsigned int)hs_len) {
        tls_set_err(ctx, "unexpected trailing bytes after ServerHello");
        return TLS92_ERR_PROTO;
    }

    pos = 4;
    if (sh[pos] != 0x03 || sh[pos + 1] != 0x03) {
        tls_set_err(ctx, "ServerHello legacy_version is not 0x0303");
        return TLS92_ERR_VER;
    }
    pos += 2;

    if (tls_ct_equal(sh + pos, TLS92_HRR_RANDOM, 32)) {
        tls_set_err(ctx, "server sent HelloRetryRequest (unsupported in v1)");
        return TLS92_ERR_HRR;
    }
    pos += 32;

    sid_len = (unsigned int)sh[pos++];
    if (pos + sid_len + 3U > total) {
        tls_set_err(ctx, "truncated ServerHello session_id");
        return TLS92_ERR_PROTO;
    }
    if (sid_len != 32U || !tls_ct_equal(sh + pos, session_id, 32)) {
        tls_set_err(ctx, "ServerHello session_id echo mismatch");
        return TLS92_ERR_PROTO;
    }
    pos += sid_len;

    if (sh[pos] != 0x13 || sh[pos + 1] != 0x03) {
        tls_set_err(ctx, "server did not select TLS_CHACHA20_POLY1305_SHA256");
        return TLS92_ERR_CIPHER;
    }
    pos += 2;

    if (sh[pos++] != 0x00) {
        tls_set_err(ctx, "invalid ServerHello compression method");
        return TLS92_ERR_PROTO;
    }

    if (pos + 2U > total) {
        tls_set_err(ctx, "missing ServerHello extensions");
        return TLS92_ERR_VER;
    }
    ext_len = (unsigned int)tls_get_u16(sh + pos);
    pos += 2;
    if (pos + ext_len != total) {
        tls_set_err(ctx, "ServerHello extension length mismatch");
        return TLS92_ERR_PROTO;
    }
    ext_end = pos + ext_len;

    got_ver = 0;
    got_ks = 0;
    while (pos < ext_end) {
        if (pos + 4U > ext_end) {
            tls_set_err(ctx, "truncated ServerHello extension header");
            return TLS92_ERR_PROTO;
        }
        ext_type = (unsigned int)tls_get_u16(sh + pos);
        ext_len = (unsigned int)tls_get_u16(sh + pos + 2);
        pos += 4;
        if (pos + ext_len > ext_end) {
            tls_set_err(ctx, "truncated ServerHello extension body");
            return TLS92_ERR_PROTO;
        }
        ext_pos = pos;
        if (ext_type == 0x002bU) { /* supported_versions */
            if (got_ver || ext_len != 2U) {
                tls_set_err(ctx, "invalid supported_versions in ServerHello");
                return TLS92_ERR_VER;
            }
            if (sh[ext_pos] != 0x03 || sh[ext_pos + 1] != 0x04) {
                tls_set_err(ctx, "server did not negotiate TLS 1.3 (0x0304)");
                return TLS92_ERR_VER;
            }
            got_ver = 1;
        } else if (ext_type == 0x0033U) { /* key_share */
            if (got_ks || ext_len < 4U) {
                tls_set_err(ctx, "invalid key_share in ServerHello");
                return TLS92_ERR_PROTO;
            }
            grp = (unsigned int)tls_get_u16(sh + ext_pos);
            klen = (unsigned int)tls_get_u16(sh + ext_pos + 2);
            if (grp != 0x001dU || klen != 32U || ext_len != 36U) {
                tls_set_err(ctx, "server key_share is not 32-byte X25519");
                return TLS92_ERR_PROTO;
            }
            for (i = 0; i < 32; i++) {
                server_pub[i] = sh[ext_pos + 4 + i];
            }
            got_ks = 1;
        }
        pos += ext_len;
    }

    if (!got_ver) {
        tls_set_err(ctx, "ServerHello missing supported_versions (not TLS 1.3)");
        return TLS92_ERR_VER;
    }
    if (!got_ks) {
        tls_set_err(ctx, "ServerHello missing X25519 key_share");
        return TLS92_ERR_PROTO;
    }

    /* Hash ServerHello handshake message (4B header + body) */
    c92_sha256_update(transcript, sh, total);
    return TLS92_OK;
}

/* ---------- Handshake: Encrypted server flight ---------- */

static int tls_recv_server_flight(TLS92_CTX *ctx,
                                  const c92_u8 s_fin_key[32],
                                  const char *sni_host,
                                  C92_SHA256 *transcript,
                                  c92_u8 out_after_sfin_hash[32])
{
    int state;
    int do_verify;
    TLS92_CERT_CAP cap;
    c92_u8 hdr[4];
    unsigned int hdr_pos;
    c92_u8 cur_type;
    c92_u32 cur_rem;
    c92_u32 cur_total;
    c92_u8 fin_body[32];
    unsigned int fin_pos;
    c92_u8 pre_fin_hash[32];
    c92_u8 expected_fin[32];
    c92_u8 rtype;
    unsigned int rlen;
    unsigned int off;
    unsigned int take;
    unsigned int avail;
    int rc;

    state = ST_EXPECT_EE;
    hdr_pos = 0;
    cur_type = 0;
    cur_rem = 0;
    cur_total = 0;
    fin_pos = 0;
    do_verify = (g_verify_mode == 1) || (g_verify_mode == -1 && g_root_count > 0);
    tls_zero(&cap, (unsigned int)sizeof(cap));
    if (do_verify) {
        rc = tls_cap_alloc(&cap);
        if (rc != TLS92_OK) {
            tls_set_err(ctx, "X.509 GlobalAlloc failed for cert capture");
            return rc;
        }
    }

    while (state != ST_DONE) {
        int was_enc;

        rc = tls_read_record(ctx, TLS92_HS_TIMEOUT_MS, 0, 0, &rtype, &rlen, &was_enc);
        if (rc <= 0) {
            tls_cap_free(&cap);
            return (rc == 0) ? TLS92_ERR_IO : rc;
        }
        if (rtype == RT_CCS) {
            if (was_enc || rlen != 1U || ctx->rec_buf[0] != 0x01 || ctx->ccs_count >= TLS92_MAX_CCS) {
                tls_cap_free(&cap);
                tls_set_err(ctx, "invalid ChangeCipherSpec during handshake");
                return TLS92_ERR_PROTO;
            }
            ctx->ccs_count++;
            continue;
        }
        if (rtype == RT_ALERT) {
            if (rlen == 2U) {
                tls_set_alert_err(ctx, "handshake alert",
                                  (unsigned int)ctx->rec_buf[0],
                                  (unsigned int)ctx->rec_buf[1]);
            } else {
                tls_set_err(ctx, "malformed handshake alert");
            }
            tls_cap_free(&cap);
            return TLS92_ERR_ALERT;
        }
        if (!was_enc || rtype != RT_HANDSHAKE) {
            tls_cap_free(&cap);
            tls_set_err(ctx, "expected encrypted handshake message");
            return TLS92_ERR_PROTO;
        }

        off = 0;
        while (off < rlen && state != ST_DONE) {
            if (hdr_pos < 4U) {
                take = 4U - hdr_pos;
                avail = rlen - off;
                if (take > avail) {
                    take = avail;
                }
                memcpy(hdr + hdr_pos, ctx->rec_buf + off, take);
                hdr_pos += take;
                off += take;
                if (hdr_pos < 4U) {
                    break;
                }
                cur_type = hdr[0];
                cur_total = tls_get_u24(hdr + 1);
                cur_rem = cur_total;

                if (state == ST_EXPECT_EE) {
                    if (cur_type != HS_ENC_EXT) {
                        tls_cap_free(&cap);
                        tls_set_err(ctx, "expected EncryptedExtensions");
                        return TLS92_ERR_PROTO;
                    }
                    c92_sha256_update(transcript, hdr, 4U);
                } else if (state == ST_EXPECT_CERT) {
                    if (cur_type != HS_CERTIFICATE) {
                        tls_cap_free(&cap);
                        tls_set_err(ctx, "expected Certificate message");
                        return TLS92_ERR_PROTO;
                    }
                    if (cur_total == 0UL || cur_total > 131072UL) {
                        tls_cap_free(&cap);
                        tls_set_err(ctx, "invalid Certificate length");
                        return TLS92_ERR_PROTO;
                    }
                    c92_sha256_update(transcript, hdr, 4U);
                } else if (state == ST_EXPECT_CV) {
                    if (cur_type != HS_CERT_VERIFY) {
                        tls_cap_free(&cap);
                        tls_set_err(ctx, "expected CertificateVerify");
                        return TLS92_ERR_PROTO;
                    }
                    if (cur_total < 4UL || cur_total > 4096UL) {
                        tls_cap_free(&cap);
                        tls_set_err(ctx, "invalid CertificateVerify length");
                        return TLS92_ERR_PROTO;
                    }
                    c92_sha256_update(transcript, hdr, 4U);
                } else if (state == ST_EXPECT_FIN) {
                    if (cur_type != HS_FINISHED || cur_total != 32UL) {
                        tls_cap_free(&cap);
                        tls_set_err(ctx, "expected 32-byte server Finished");
                        return TLS92_ERR_PROTO;
                    }
                    fin_pos = 0;
                    /* Do NOT hash Finished into transcript until verified */
                }
            }

            if (cur_rem > 0UL && off < rlen) {
                avail = rlen - off;
                if ((c92_u32)avail > cur_rem) {
                    take = (unsigned int)cur_rem;
                } else {
                    take = avail;
                }
                if (state == ST_EXPECT_FIN) {
                    memcpy(fin_body + fin_pos, ctx->rec_buf + off, take);
                    fin_pos += take;
                } else {
                    if (do_verify) {
                        if (state == ST_EXPECT_CERT) {
                            tls_cap_feed_cert(&cap, ctx->rec_buf + off, take);
                        } else if (state == ST_EXPECT_CV) {
                            tls_cap_feed_cv(&cap, ctx->rec_buf + off, take);
                        }
                    }
                    c92_sha256_update(transcript, ctx->rec_buf + off, take);
                }
                off += take;
                cur_rem -= (c92_u32)take;
            }

            if (cur_rem == 0UL) {
                if (state == ST_EXPECT_EE) {
                    state = ST_EXPECT_CERT;
                } else if (state == ST_EXPECT_CERT) {
                    if (do_verify) {
                        tls_hash_snapshot(transcript, cap.cv_hash);
                    }
                    state = ST_EXPECT_CV;
                } else if (state == ST_EXPECT_CV) {
                    state = ST_EXPECT_FIN;
                } else if (state == ST_EXPECT_FIN) {
                    tls_hash_snapshot(transcript, pre_fin_hash);
                    c92_hmac_sha256(s_fin_key, 32U, pre_fin_hash, 32U, expected_fin);
                    if (!tls_ct_equal(expected_fin, fin_body, 32U)) {
                        tls_zero(pre_fin_hash, sizeof(pre_fin_hash));
                        tls_zero(expected_fin, sizeof(expected_fin));
                        tls_zero(fin_body, sizeof(fin_body));
                        tls_cap_free(&cap);
                        tls_set_err(ctx, "server Finished HMAC verification failed");
                        return TLS92_ERR_AUTH;
                    }
                    tls_zero(pre_fin_hash, sizeof(pre_fin_hash));
                    tls_zero(expected_fin, sizeof(expected_fin));
                    /* Now include Server Finished in transcript */
                    c92_sha256_update(transcript, hdr, 4U);
                    c92_sha256_update(transcript, fin_body, 32U);
                    tls_zero(fin_body, sizeof(fin_body));
                    tls_hash_snapshot(transcript, out_after_sfin_hash);
                    state = ST_DONE;
                }
                hdr_pos = 0;
            }
        }

        if (state == ST_DONE && off < rlen) {
            tls_cap_free(&cap);
            tls_set_err(ctx, "unexpected bytes trailing server Finished");
            return TLS92_ERR_PROTO;
        }
    }

    if (do_verify) {
        rc = tls_verify_server_identity(ctx, &cap, sni_host);
        tls_cap_free(&cap);
        if (rc != TLS92_OK) {
            return rc;
        }
        ctx->cert_verified = 1;
    }

    return TLS92_OK;
}

/* ---------- Post-handshake KeyUpdate & NewSessionTicket ---------- */

static void tls_roll_traffic_secret(c92_u8 secret[32], c92_u8 key[32],
                                    c92_u8 iv[12], c92_u32 *hi, c92_u32 *lo)
{
    c92_u8 next_secret[32];

    c92_hkdf_expand_label(secret, "traffic upd", NULL, 0, next_secret, 32U);
    memcpy(secret, next_secret, 32U);
    tls_zero(next_secret, sizeof(next_secret));
    tls_derive_key_iv(secret, key, iv);
    *hi = 0UL;
    *lo = 0UL;
}

static int tls_send_key_update_reply(TLS92_CTX *ctx)
{
    c92_u8 msg[5];
    int rc;

    msg[0] = HS_KEY_UPDATE;
    msg[1] = 0x00;
    msg[2] = 0x00;
    msg[3] = 0x01;
    msg[4] = 0x00; /* update_not_requested */
    rc = tls_send_encrypted_small(ctx, RT_HANDSHAKE, msg, 5U);
    if (rc != TLS92_OK) {
        return rc;
    }
    tls_roll_traffic_secret(ctx->c_app_secret, ctx->c_key, ctx->c_iv,
                            &ctx->c_seq_hi, &ctx->c_seq_lo);
    ctx->need_key_update = 0;
    return TLS92_OK;
}

static int tls_consume_post_handshake(TLS92_CTX *ctx, const c92_u8 *data, unsigned int len)
{
    unsigned int off;
    unsigned int take;
    unsigned int avail;

    off = 0;
    while (off < len) {
        if (ctx->post_hdr_pos < 4U) {
            take = 4U - ctx->post_hdr_pos;
            avail = len - off;
            if (take > avail) {
                take = avail;
            }
            memcpy(ctx->post_hdr + ctx->post_hdr_pos, data + off, take);
            ctx->post_hdr_pos += take;
            off += take;
            if (ctx->post_hdr_pos < 4U) {
                break;
            }
            ctx->post_type = ctx->post_hdr[0];
            ctx->post_total = tls_get_u24(ctx->post_hdr + 1);
            ctx->post_rem = ctx->post_total;
            ctx->post_ku_val = 0xFF;

            if (ctx->post_type == HS_NEW_TICKET) {
                if (ctx->post_total > 65536UL) {
                    tls_set_err(ctx, "NewSessionTicket exceeds limit");
                    return TLS92_ERR_PROTO;
                }
            } else if (ctx->post_type == HS_KEY_UPDATE) {
                if (ctx->post_total != 1UL) {
                    tls_set_err(ctx, "invalid KeyUpdate length");
                    return TLS92_ERR_PROTO;
                }
            } else {
                tls_set_err(ctx, "unexpected post-handshake message type");
                return TLS92_ERR_PROTO;
            }
        }

        if (ctx->post_rem > 0UL && off < len) {
            avail = len - off;
            if ((c92_u32)avail > ctx->post_rem) {
                take = (unsigned int)ctx->post_rem;
            } else {
                take = avail;
            }
            if (ctx->post_type == HS_KEY_UPDATE) {
                ctx->post_ku_val = data[off];
            }
            off += take;
            ctx->post_rem -= (c92_u32)take;
        }

        if (ctx->post_rem == 0UL) {
            if (ctx->post_type == HS_KEY_UPDATE) {
                if (ctx->post_ku_val > 1) {
                    tls_set_err(ctx, "invalid KeyUpdate request value");
                    return TLS92_ERR_PROTO;
                }
                tls_roll_traffic_secret(ctx->s_app_secret, ctx->s_key, ctx->s_iv,
                                        &ctx->s_seq_hi, &ctx->s_seq_lo);
                if (ctx->post_ku_val == 1) {
                    ctx->need_key_update = 1;
                }
            }
            ctx->post_hdr_pos = 0;
        }
    }

    if (ctx->need_key_update) {
        return tls_send_key_update_reply(ctx);
    }
    return TLS92_OK;
}

/* ---------- Public API ---------- */

int tls92_connect(TLS92_CTX **out_ctx,
                  TLS92_SEND_FN send_fn,
                  TLS92_RECV_FN recv_fn,
                  void *io,
                  const char *sni_host)
{
    TLS92_CTX *ctx;
    C92_SHA256 transcript;
    c92_u8 session_id[32];
    c92_u8 client_priv[32];
    c92_u8 client_pub[32];
    c92_u8 server_pub[32];
    c92_u8 shared[32];
    c92_u8 zeros[32];
    c92_u8 empty_hash[32];
    c92_u8 early_secret[32];
    c92_u8 derived[32];
    c92_u8 hs_secret[32];
    c92_u8 master_secret[32];
    c92_u8 ch_sh_hash[32];
    c92_u8 after_sfin_hash[32];
    c92_u8 c_hs_secret[32];
    c92_u8 s_hs_secret[32];
    c92_u8 c_fin_key[32];
    c92_u8 s_fin_key[32];
    c92_u8 c_fin_msg[36];
    c92_u8 ccs_rec[6];
    int rc;

    if (out_ctx == NULL || send_fn == NULL || recv_fn == NULL) {
        tls_set_err(NULL, "invalid NULL argument to tls92_connect");
        return TLS92_ERR_PARAM;
    }
    *out_ctx = NULL;

    ctx = tls_alloc_ctx();
    if (ctx == NULL) {
        return TLS92_ERR_MEM;
    }
    ctx->send_fn = send_fn;
    ctx->recv_fn = recv_fn;
    ctx->io = io;
    ctx->cipher_id = TLS92_CIPHER_CHACHA20;

    tls_zero(zeros, sizeof(zeros));
    c92_sha256_init(&transcript);

    c92_rng_bytes(session_id, 32U);
    c92_rng_bytes(client_priv, 32U);
    c92_x25519_base(client_pub, client_priv);

    rc = tls_send_client_hello(ctx, sni_host, session_id, client_pub, &transcript);
    if (rc != TLS92_OK) {
        goto fail;
    }

    rc = tls_recv_server_hello(ctx, session_id, server_pub, &transcript);
    if (rc != TLS92_OK) {
        goto fail;
    }

    c92_x25519(shared, client_priv, server_pub);
    tls_zero(client_priv, sizeof(client_priv));
    if (tls_is_all_zero(shared, 32U)) {
        tls_set_err(ctx, "X25519 shared secret is all zero");
        rc = TLS92_ERR_AUTH;
        goto fail;
    }

    /* RFC 8446 sec 7.1 key schedule: handshake secrets */
    c92_sha256("", 0U, empty_hash);
    c92_hkdf_extract(zeros, 32U, zeros, 32U, early_secret);
    c92_derive_secret(early_secret, "derived", empty_hash, derived);
    c92_hkdf_extract(derived, 32U, shared, 32U, hs_secret);
    tls_zero(early_secret, sizeof(early_secret));
    tls_zero(shared, sizeof(shared));

    tls_hash_snapshot(&transcript, ch_sh_hash);
    c92_derive_secret(hs_secret, "c hs traffic", ch_sh_hash, c_hs_secret);
    c92_derive_secret(hs_secret, "s hs traffic", ch_sh_hash, s_hs_secret);
    tls_zero(ch_sh_hash, sizeof(ch_sh_hash));

    tls_derive_key_iv(c_hs_secret, ctx->c_key, ctx->c_iv);
    tls_derive_key_iv(s_hs_secret, ctx->s_key, ctx->s_iv);
    ctx->c_seq_lo = 0UL;
    ctx->c_seq_hi = 0UL;
    ctx->s_seq_lo = 0UL;
    ctx->s_seq_hi = 0UL;
    ctx->hs_keys_ready = 1;

    c92_hkdf_expand_label(c_hs_secret, "finished", NULL, 0U, c_fin_key, 32U);
    c92_hkdf_expand_label(s_hs_secret, "finished", NULL, 0U, s_fin_key, 32U);
    tls_zero(c_hs_secret, sizeof(c_hs_secret));
    tls_zero(s_hs_secret, sizeof(s_hs_secret));

    /* Decrypt and verify EE, Certificate, CertificateVerify, Server Finished */
    rc = tls_recv_server_flight(ctx, s_fin_key, sni_host, &transcript, after_sfin_hash);
    tls_zero(s_fin_key, sizeof(s_fin_key));
    if (rc != TLS92_OK) {
        goto fail;
    }

    /* Send middlebox compatibility ChangeCipherSpec */
    ccs_rec[0] = RT_CCS;
    ccs_rec[1] = 0x03;
    ccs_rec[2] = 0x03;
    ccs_rec[3] = 0x00;
    ccs_rec[4] = 0x01;
    ccs_rec[5] = 0x01;
    rc = tls_send_all(ctx, ccs_rec, 6U);
    if (rc != TLS92_OK) {
        goto fail;
    }

    /* Send encrypted Client Finished using handshake traffic keys */
    c_fin_msg[0] = HS_FINISHED;
    c_fin_msg[1] = 0x00;
    c_fin_msg[2] = 0x00;
    c_fin_msg[3] = 0x20;
    c92_hmac_sha256(c_fin_key, 32U, after_sfin_hash, 32U, c_fin_msg + 4);
    tls_zero(c_fin_key, sizeof(c_fin_key));
    rc = tls_send_encrypted_small(ctx, RT_HANDSHAKE, c_fin_msg, 36U);
    tls_zero(c_fin_msg, sizeof(c_fin_msg));
    if (rc != TLS92_OK) {
        goto fail;
    }

    /* RFC 8446 sec 7.1 key schedule: application traffic secrets */
    c92_derive_secret(hs_secret, "derived", empty_hash, derived);
    c92_hkdf_extract(derived, 32U, zeros, 32U, master_secret);
    tls_zero(hs_secret, sizeof(hs_secret));
    tls_zero(derived, sizeof(derived));

    c92_derive_secret(master_secret, "c ap traffic", after_sfin_hash, ctx->c_app_secret);
    c92_derive_secret(master_secret, "s ap traffic", after_sfin_hash, ctx->s_app_secret);
    tls_zero(master_secret, sizeof(master_secret));
    tls_zero(after_sfin_hash, sizeof(after_sfin_hash));
    tls_zero(&transcript, sizeof(transcript));

    tls_derive_key_iv(ctx->c_app_secret, ctx->c_key, ctx->c_iv);
    tls_derive_key_iv(ctx->s_app_secret, ctx->s_key, ctx->s_iv);
    ctx->c_seq_lo = 0UL;
    ctx->c_seq_hi = 0UL;
    ctx->s_seq_lo = 0UL;
    ctx->s_seq_hi = 0UL;
    ctx->app_keys_ready = 1;
    ctx->connected = 1;

    tls_set_err(ctx, "ok");
    *out_ctx = ctx;
    return TLS92_OK;

fail:
    tls_zero(client_priv, sizeof(client_priv));
    tls_zero(shared, sizeof(shared));
    tls_zero(early_secret, sizeof(early_secret));
    tls_zero(derived, sizeof(derived));
    tls_zero(hs_secret, sizeof(hs_secret));
    tls_zero(master_secret, sizeof(master_secret));
    tls_zero(c_hs_secret, sizeof(c_hs_secret));
    tls_zero(s_hs_secret, sizeof(s_hs_secret));
    tls_zero(c_fin_key, sizeof(c_fin_key));
    tls_zero(s_fin_key, sizeof(s_fin_key));
    tls_zero(c_fin_msg, sizeof(c_fin_msg));
    tls_zero(&transcript, sizeof(transcript));
    tls_free_ctx(ctx);
    return rc;
}

int tls92_send(TLS92_CTX *ctx, const unsigned char *data, unsigned int len)
{
    unsigned int sent;
    unsigned int chunk;
    unsigned int ct_len;
    c92_u8 nonce[12];
    c92_u8 *buf;
    int rc;

    if (ctx == NULL || (data == NULL && len > 0U)) {
        tls_set_err(ctx, "invalid argument to tls92_send");
        return TLS92_ERR_PARAM;
    }
    if (!ctx->connected || ctx->peer_closed || ctx->io_error) {
        tls_set_err(ctx, "TLS connection closed");
        return TLS92_ERR_CLOSED;
    }
    if (len > 32000U) {
        len = 32000U;
    }

    if (ctx->need_key_update) {
        rc = tls_send_key_update_reply(ctx);
        if (rc != TLS92_OK) {
            return rc;
        }
    }

    /* Discard any unread plaintext? No: only overwrite rec_buf when sending
     * if pt_len == 0; wait - caller may interleave recv and send! Preserve
     * queued plaintext by shifting nothing: wait if pt_len > 0, refuse to
     * clobber? In HTTP/TLS clients, send happens before recv. Guard cleanly. */
    if (ctx->pt_len > 0U) {
        /* Safe fallback for small writes without disturbing rec_buf */
        sent = 0;
        while (sent < len) {
            chunk = len - sent;
            if (chunk > 56U) {
                chunk = 56U;
            }
            rc = tls_send_encrypted_small(ctx, RT_APPDATA, data + sent, chunk);
            if (rc != TLS92_OK) {
                return rc;
            }
            sent += chunk;
        }
        return (int)sent;
    }

    buf = ctx->rec_buf;
    sent = 0;
    while (sent < len) {
        chunk = len - sent;
        if (chunk > TLS92_MAX_SEND_CHUNK) {
            chunk = TLS92_MAX_SEND_CHUNK;
        }
        ct_len = chunk + 1U;
        buf[0] = RT_APPDATA;
        buf[1] = 0x03;
        buf[2] = 0x03;
        tls_put_u16(buf + 3, ct_len + 16U);

        memcpy(buf + 5, data + sent, chunk);
        buf[5 + chunk] = RT_APPDATA;

        tls_make_nonce(ctx->c_iv, ctx->c_seq_hi, ctx->c_seq_lo, nonce);
        rc = c92_aead_seal(ctx->c_key, nonce, buf, 5U,
                           buf + 5, ct_len, buf + 5, buf + 5 + ct_len);
        tls_zero(nonce, sizeof(nonce));
        if (rc != 0) {
            tls_set_err(ctx, "aead seal failed in tls92_send");
            return TLS92_ERR_PROTO;
        }
        rc = tls_seq_inc(&ctx->c_seq_hi, &ctx->c_seq_lo);
        if (rc != TLS92_OK) {
            tls_set_err(ctx, "client sequence overflow");
            return rc;
        }
        rc = tls_send_all(ctx, buf, 5U + ct_len + 16U);
        if (rc != TLS92_OK) {
            return rc;
        }
        sent += chunk;
    }
    return (int)sent;
}

int tls92_recv(TLS92_CTX *ctx,
               unsigned char *buf,
               unsigned int max_len,
               unsigned int timeout_ms)
{
    c92_u8 rtype;
    unsigned int rlen;
    unsigned int copy_len;
    unsigned int empty_count;
    int rc;

    if (ctx == NULL || buf == NULL || max_len == 0U) {
        tls_set_err(ctx, "invalid argument to tls92_recv");
        return TLS92_ERR_PARAM;
    }

    if (ctx->pt_len > 0U) {
        copy_len = ctx->pt_len;
        if (copy_len > max_len) {
            copy_len = max_len;
        }
        memcpy(buf, ctx->rec_buf + ctx->pt_off, copy_len);
        ctx->pt_off += copy_len;
        ctx->pt_len -= copy_len;
        return (int)copy_len;
    }

    if (ctx->peer_closed) {
        return 0;
    }
    if (!ctx->connected || ctx->io_error) {
        tls_set_err(ctx, "TLS connection not open");
        return TLS92_ERR_CLOSED;
    }

    empty_count = 0;
    for (;;) {
        rc = tls_read_record(ctx, timeout_ms, 1, 1, &rtype, &rlen, NULL);
        if (rc == 0) {
            ctx->peer_closed = 1;
            return 0;
        }
        if (rc < 0) {
            return rc;
        }

        if (rtype == RT_APPDATA) {
            if (ctx->post_hdr_pos != 0U) {
                tls_set_err(ctx, "application data interleaved in handshake msg");
                return TLS92_ERR_PROTO;
            }
            if (rlen == 0U) {
                empty_count++;
                if (empty_count > TLS92_MAX_EMPTY_RECS) {
                    tls_set_err(ctx, "too many empty TLS application records");
                    return TLS92_ERR_PROTO;
                }
                continue;
            }
            copy_len = rlen;
            if (copy_len > max_len) {
                copy_len = max_len;
            }
            memcpy(buf, ctx->rec_buf, copy_len);
            ctx->pt_off = copy_len;
            ctx->pt_len = rlen - copy_len;
            return (int)copy_len;
        }

        if (rtype == RT_HANDSHAKE) {
            rc = tls_consume_post_handshake(ctx, ctx->rec_buf, rlen);
            if (rc != TLS92_OK) {
                return rc;
            }
            continue;
        }

        if (rtype == RT_ALERT) {
            if (rlen != 2U) {
                tls_set_err(ctx, "malformed TLS alert");
                return TLS92_ERR_ALERT;
            }
            if (ctx->rec_buf[1] == 0x00) { /* close_notify */
                ctx->peer_closed = 1;
                return 0;
            }
            if (ctx->rec_buf[0] == 0x01 && ctx->rec_buf[1] == 90) { /* user_canceled warning */
                continue;
            }
            tls_set_alert_err(ctx, "TLS alert",
                              (unsigned int)ctx->rec_buf[0],
                              (unsigned int)ctx->rec_buf[1]);
            return TLS92_ERR_ALERT;
        }

        tls_set_err(ctx, "unexpected inner TLS content type");
        return TLS92_ERR_PROTO;
    }
}

void tls92_close(TLS92_CTX *ctx)
{
    c92_u8 alert[2];

    if (ctx == NULL) {
        return;
    }
    if (ctx->connected && !ctx->peer_closed && !ctx->io_error && ctx->app_keys_ready) {
        alert[0] = 0x01; /* warning */
        alert[1] = 0x00; /* close_notify */
        (void)tls_send_encrypted_small(ctx, RT_ALERT, alert, 2U);
    }
    ctx->connected = 0;
    tls_free_ctx(ctx);
}

const char *tls92_last_err(TLS92_CTX *ctx)
{
    if (ctx != NULL && ctx->last_err[0] != '\0') {
        return ctx->last_err;
    }
    return g_tls_last_err;
}

const char *tls92_global_err(void)
{
    return g_tls_last_err;
}

int tls92_cipher_id(TLS92_CTX *ctx)
{
    if (ctx == NULL) {
        return 0;
    }
    return ctx->cipher_id;
}
