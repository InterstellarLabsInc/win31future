#ifndef NET92_H
#define NET92_H

/*
 * net92.h - Clean-room 16-bit Win16 NE2000 Ethernet + TCP/IP + HTTP/1.0 API
 *
 * Pure ANSI C89 / Microsoft C 6.0 (medium model -AM).
 * Polls DOSBox-X NE2000 ISA adapter at I/O base 0x300 (no IRQ handler).
 * Static guest config: IP 10.0.2.15, Mask 255.255.255.0,
 *                      Gateway 10.0.2.2, DNS 10.0.2.3.
 */

#define NET92_OK           0
#define NET92_ERR_HW      -1
#define NET92_ERR_ARP     -2
#define NET92_ERR_DNS     -3
#define NET92_ERR_CONN    -4
#define NET92_ERR_TIMEOUT -5
#define NET92_ERR_PARAM   -6
#define NET92_ERR_PROTO   -7

#define NET92_DEFAULT_PORT 8080

/* Initialize NE2000 hardware (idempotent). Returns NET92_OK or negative err. */
int net92_init(void);

/* Send one ICMP Echo Request to ip; returns NET92_OK and sets *out_ms if non-NULL. */
int net92_ping(const unsigned char ip[4], unsigned int timeout_ms, unsigned int *out_ms);

/* Resolve IPv4 dotted quad or hostname via UDP DNS (10.0.2.3:53). */
int net92_dns(const char *host, unsigned char out_ip[4]);

/* Perform HTTP/1.0 request over TCP.
 * method: "GET" or "POST" (NULL defaults to "GET")
 * ip: 4-byte destination IPv4 address (host-order octets)
 * port: destination TCP port (e.g. 8080 or 80)
 * host_hdr: value for Host: header (NULL formats ip[:port])
 * path: request URI path starting with '/' (NULL defaults to "/")
 * body: optional POST body (NUL-terminated, may be NULL)
 * out_buf: receives NUL-terminated HTTP response body (headers stripped)
 * out_max: total capacity of out_buf in bytes
 * out_status: optional pointer receiving HTTP status code (e.g. 200)
 * Returns number of body bytes stored (>= 0) on success, or negative NET92_ERR_*.
 */
int net92_http_req(const char *method,
                   const unsigned char ip[4],
                   unsigned int port,
                   const char *host_hdr,
                   const char *path,
                   const char *body,
                   char *out_buf,
                   int out_max,
                   int *out_status);

/* Human-readable description of the most recent net92 error. */
const char *net92_last_err(void);

/* Utility helpers for Win16 network apps. */
int net92_parse_ip(const char *text, unsigned char out_ip[4]);
int net92_get_mac(unsigned char out_mac[6]);
int net92_get_local_ip(unsigned char out_ip[4]);

/* Raw streaming TCP connection state (single active receive stash). */
typedef struct {
    unsigned char dst_mac[6];
    unsigned char dst_ip[4];
    unsigned int  src_port;
    unsigned int  dst_port;
    unsigned long snd_nxt;
    unsigned long rcv_nxt;
    int           open;
    int           peer_fin;
} NET92_TCP;

/* Open a raw TCP connection to ip:port. Returns NET92_OK or negative NET92_ERR_*. */
int net92_tcp_connect(NET92_TCP *c, const unsigned char ip[4], unsigned int port, unsigned int timeout_ms);

/* Send up to len bytes (clamped to 32767 for 16-bit int).
 * Returns bytes sent (>= 0) on success, or negative NET92_ERR_*. */
int net92_tcp_send(NET92_TCP *c, const unsigned char *data, unsigned int len);

/* Receive up to max_len bytes (drains internal stash before polling NIC).
 * Returns >0 bytes copied, 0 on clean peer FIN/EOF (after stash is drained),
 * or negative NET92_ERR_* on timeout/reset/hw error. */
int net92_tcp_recv(NET92_TCP *c, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms);

/* Receive exactly len bytes (clamped error if len > 32767).
 * Returns len on success, 0 on clean EOF before any byte is read,
 * NET92_ERR_CONN on mid-read EOF/reset, or NET92_ERR_TIMEOUT on timeout. */
int net92_tcp_recv_exact(NET92_TCP *c, unsigned char *buf, unsigned int len, unsigned int timeout_ms);

/* Gracefully close TCP connection (sends FIN|ACK, clears receive stash). */
void net92_tcp_close(NET92_TCP *c);

#endif
