#ifndef X509_92_H
#define X509_92_H

/*
 * x509_92.h - Compact pure ANSI C89 X.509 v3 certificate & chain verifier
 *
 * Features:
 *   - Bounds-checked strict ASN.1/DER parser
 *   - RSA-2048 / RSA-4096 PKCS#1 v1.5 and RSASSA-PSS (SHA-256 / SHA-384 / SHA-512)
 *   - ECDSA P-256 (prime256v1) and P-384 (secp384r1)
 *   - Ed25519 certificate signatures
 *   - SAN (dNSName) + RFC 6125 wildcard hostname matching
 *   - Validity window check against DOS RTC (INT 21h AH=2Ah/2Ch) or host UTC
 *   - Overflow-free 32-bit limb Montgomery multiplication (zero 64-bit types)
 *
 * Target: Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp) and clang -std=c89.
 */

#include "crypto92.h"

#define X509_OK                 0
#define X509_ERR_PARAM         -1
#define X509_ERR_DER           -2
#define X509_ERR_UNSUPPORTED   -3
#define X509_ERR_SIG_MISMATCH  -4
#define X509_ERR_SIG_INVALID   -5
#define X509_ERR_EXPIRED       -6
#define X509_ERR_NOT_YET_VALID -7
#define X509_ERR_HOSTNAME      -8
#define X509_ERR_CA            -9
#define X509_ERR_KEY_USAGE     -10
#define X509_ERR_UNTRUSTED     -11
#define X509_ERR_MEM           -12

#define X509_ALG_UNKNOWN        0
#define X509_ALG_RSA_SHA256     1
#define X509_ALG_RSA_SHA384     2
#define X509_ALG_RSA_SHA512     3
#define X509_ALG_RSA_PSS        4
#define X509_ALG_ECDSA_SHA256   5
#define X509_ALG_ECDSA_SHA384   6
#define X509_ALG_ECDSA_SHA512   7
#define X509_ALG_ED25519        8

#define X509_KEY_UNKNOWN        0
#define X509_KEY_RSA            1
#define X509_KEY_EC_P256        2
#define X509_KEY_EC_P384        3
#define X509_KEY_ED25519        4

#define X509_HASH_SHA256        1
#define X509_HASH_SHA384        2
#define X509_HASH_SHA512        3

typedef struct {
    int year;
    int month;
    int day;
    int hour;
    int min;
    int sec;
} X509_TIME;

typedef struct {
    /* Raw DER spans inside caller buffer */
    const c92_u8 *der;
    unsigned int  der_len;
    const c92_u8 *tbs;
    unsigned int  tbs_len;
    const c92_u8 *issuer;
    unsigned int  issuer_len;
    const c92_u8 *subject;
    unsigned int  subject_len;
    const c92_u8 *sig_bits;
    unsigned int  sig_bits_len;

    /* Parsed algorithms */
    int sig_alg;
    int pss_hash;
    int pss_mgf_hash;
    int pss_salt_len;

    /* Validity */
    X509_TIME not_before;
    X509_TIME not_after;

    /* SubjectPublicKeyInfo */
    int key_type;
    const c92_u8 *rsa_n;
    unsigned int  rsa_n_len;
    const c92_u8 *rsa_e;
    unsigned int  rsa_e_len;
    const c92_u8 *ec_pt;
    unsigned int  ec_pt_len;

    /* Extensions */
    int has_basic_constraints;
    int is_ca;
    int has_path_len;
    int path_len;
    int has_key_usage;
    unsigned int key_usage;
    const c92_u8 *san_der;
    unsigned int  san_der_len;
    const c92_u8 *cn_ptr;
    unsigned int  cn_len;
} X509_CERT;

/* Retrieve current UTC date/time (host gmtime or DOS INT 21h AH=2Ah/2Ch). */
int x509_get_now(X509_TIME *out);

/* Parse a DER-encoded X.509 certificate into *out (zero-copy into der). */
int x509_parse(const c92_u8 *der, unsigned int der_len, X509_CERT *out);

/* Check if cert is valid at given time t. */
int x509_check_time(const X509_CERT *cert, const X509_TIME *now);

/* Check SAN (or CN if no SAN present) against hostname (supports wildcard *.x). */
int x509_check_hostname(const X509_CERT *cert, const char *hostname);

/* Verify child certificate signature using issuer certificate public key. */
int x509_verify_sig(const X509_CERT *child, const X509_CERT *issuer);

/* Verify full certificate chain against trusted root DER certs.
 * certs[0] is leaf; certs[1..cert_count-1] are intermediates/cross-certs.
 * If now == NULL, uses x509_get_now().
 * If hostname != NULL, validates leaf hostname. */
int x509_verify_chain(const c92_u8 * const *certs,
                      const unsigned int *cert_lens,
                      unsigned int cert_count,
                      const c92_u8 * const *roots,
                      const unsigned int *root_lens,
                      unsigned int root_count,
                      const char *hostname,
                      const X509_TIME *now,
                      char *err_buf,
                      unsigned int err_max);

/* Raw algorithm verification helpers (also usable directly for testing). */
int x509_rsa_verify_pkcs1(const c92_u8 *n, unsigned int n_len,
                          const c92_u8 *e, unsigned int e_len,
                          const c92_u8 *sig, unsigned int sig_len,
                          int hash_alg,
                          const c92_u8 *digest, unsigned int digest_len);

int x509_rsa_verify_pss(const c92_u8 *n, unsigned int n_len,
                        const c92_u8 *e, unsigned int e_len,
                        const c92_u8 *sig, unsigned int sig_len,
                        int hash_alg, int mgf_hash, int salt_len,
                        const c92_u8 *digest, unsigned int digest_len);

int x509_ecdsa_verify(int key_type,
                      const c92_u8 *pub_pt, unsigned int pub_pt_len,
                      const c92_u8 *hash, unsigned int hash_len,
                      const c92_u8 *der_sig, unsigned int der_sig_len);

/* Human-readable error string for X509_ERR_* codes. */
const char *x509_strerror(int err);

/* Resource IDs matching lab1992/roots92.rc */
#define X509_RES_ISRG_X1      101
#define X509_RES_GTS_R1       102
#define X509_RES_DIGICERT_G2  103

#endif
