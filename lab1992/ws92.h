#ifndef WS92_H
#define WS92_H

/*
 * ws92.h - Compact RFC 6455 WebSocket client for Windows 3.1 (1992) & host.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Transport-agnostic via send/recv callbacks (plug in tls92 for wss:// or
 * net92_tcp for ws://, or BSD sockets on host tests).
 *
 * Includes self-contained FIPS 180-4 / RFC 3174 SHA-1 and Base64 encoder
 * solely for Sec-WebSocket-Accept verification during the HTTP Upgrade.
 */

#define WS92_OK          0
#define WS92_ERR_PARAM  -1
#define WS92_ERR_IO     -2
#define WS92_ERR_PROTO  -3
#define WS92_ERR_AUTH   -4
#define WS92_ERR_CLOSED -5
#define WS92_ERR_TOOBIG -6

/* RFC 6455 opcodes */
#define WS92_OP_CONT     0x00
#define WS92_OP_TEXT     0x01
#define WS92_OP_BIN      0x02
#define WS92_OP_CLOSE    0x08
#define WS92_OP_PING     0x09
#define WS92_OP_PONG     0x0A

#define WS92_STASH_CAP   512

typedef int (*WS92_SEND_FN)(void *io, const unsigned char *buf, unsigned int len);
typedef int (*WS92_RECV_FN)(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms);
typedef void (*WS92_RNG_FN)(unsigned char *out, unsigned int len);

typedef struct {
    WS92_SEND_FN  send_fn;
    WS92_RECV_FN  recv_fn;
    WS92_RNG_FN   rng_fn;
    void         *io;
    int           open;
    int           close_code;
    unsigned int  tx_frames;
    unsigned int  rx_frames;
    unsigned char stash[WS92_STASH_CAP];
    unsigned int  stash_off;
    unsigned int  stash_len;
    char          err[80];
} WS92_CONN;

/* Helpers (exposed for host unit testing) */
void ws92_sha1(const unsigned char *data, unsigned int len, unsigned char out[20]);
int  ws92_base64_encode(const unsigned char *in, unsigned int len, char *out, unsigned int out_cap);
int  ws92_compute_accept(const char *ws_key, char out_accept[32]);
int  ws92_parse_url(const char *url,
                    int *out_tls,
                    char *out_host, unsigned int host_cap,
                    unsigned int *out_port,
                    char *out_path, unsigned int path_cap);

/* Connection lifecycle */
int  ws92_init(WS92_CONN *ws,
               WS92_SEND_FN send_fn,
               WS92_RECV_FN recv_fn,
               WS92_RNG_FN rng_fn,
               void *io);

int  ws92_handshake(WS92_CONN *ws,
                    const char *host,
                    unsigned int port,
                    int is_tls,
                    const char *path,
                    unsigned int timeout_ms);

/* Frame send/recv */
int  ws92_send_frame(WS92_CONN *ws,
                     unsigned char opcode,
                     const unsigned char *payload,
                     unsigned int len);

int  ws92_send_text(WS92_CONN *ws, const char *text);
int  ws92_send_binary(WS92_CONN *ws, const unsigned char *data, unsigned int len);
int  ws92_send_ping(WS92_CONN *ws, const unsigned char *data, unsigned int len);
int  ws92_send_pong(WS92_CONN *ws, const unsigned char *data, unsigned int len);
int  ws92_send_close(WS92_CONN *ws, unsigned int code, const char *reason);

/* Receive one frame. Auto-answers PING with PONG and echoes CLOSE.
 * Returns WS92_OK with *out_opcode and *out_len populated,
 * WS92_ERR_CLOSED on close handshake, or negative error code.
 * Returns WS92_ERR_IO with err="timeout" if no data arrives before timeout_ms. */
int  ws92_recv_frame(WS92_CONN *ws,
                     unsigned char *out_opcode,
                     unsigned char *out_buf,
                     unsigned int buf_cap,
                     unsigned int *out_len,
                     unsigned int timeout_ms);

const char *ws92_last_err(const WS92_CONN *ws);

#endif
