#ifndef TLS92_H
#define TLS92_H

/*
 * tls92.h - Clean-room RFC 8446 TLS 1.3 client API
 *
 * Cipher suite: TLS_CHACHA20_POLY1305_SHA256 (0x1303)
 * Key exchange: X25519 (RFC 7748, group 0x001d)
 * Key schedule: HKDF-SHA256 + Finished HMAC-SHA256 verified
 * Certificate auth: X.509 v3 chain + SAN/wildcard + validity + CertificateVerify
 *
 * Target: Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp)
 *         and macOS clang (-std=c89 -Wall -Wextra).
 */

#if defined(_MSC_VER) && defined(M_I86)
#include <windows.h>
#define TLS92_FAR far
#else
#define TLS92_FAR
#endif

#define TLS92_OK          0
#define TLS92_ERR_PARAM  -1
#define TLS92_ERR_MEM    -2
#define TLS92_ERR_IO     -3
#define TLS92_ERR_PROTO  -4
#define TLS92_ERR_VER    -5
#define TLS92_ERR_CIPHER -6
#define TLS92_ERR_AUTH   -7
#define TLS92_ERR_ALERT  -8
#define TLS92_ERR_HRR    -9
#define TLS92_ERR_CLOSED -10

#define TLS92_CIPHER_CHACHA20 0x1303

typedef int (*TLS92_SEND_FN)(void *io, const unsigned char *buf, unsigned int len);
typedef int (*TLS92_RECV_FN)(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms);

typedef struct TLS92_CTX TLS92_CTX;

int tls92_set_roots(const unsigned char TLS92_FAR * const *ders,
                    const unsigned int *lens,
                    int count);
#if defined(_MSC_VER) && defined(M_I86)
int tls92_load_win16_roots(HINSTANCE hInst);
#endif
int tls92_set_verify(int enable);
int tls92_cert_verified(TLS92_CTX *ctx);

int tls92_connect(TLS92_CTX **out_ctx,
                  TLS92_SEND_FN send_fn,
                  TLS92_RECV_FN recv_fn,
                  void *io,
                  const char *sni_host);

int tls92_send(TLS92_CTX *ctx, const unsigned char *data, unsigned int len);

int tls92_recv(TLS92_CTX *ctx,
               unsigned char *buf,
               unsigned int max_len,
               unsigned int timeout_ms);

void tls92_close(TLS92_CTX *ctx);

const char *tls92_last_err(TLS92_CTX *ctx);
const char *tls92_global_err(void);

int tls92_cipher_id(TLS92_CTX *ctx);

#endif
