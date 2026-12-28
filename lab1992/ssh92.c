/*
 * SSH92.EXE - Native SSH-2 Client + 80x25 VT100/ANSI Terminal for Windows 3.1
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Zero proxy! Direct TCP:22 over NE2000 (net92) with real RFC 4253/4252/4254:
 *   - KEX: curve25519-sha256 (RFC 8731, via c92_x25519_base / c92_x25519)
 *   - Cipher: chacha20-poly1305@openssh.com (dual-key K_main/K_header ChaCha20
 *             via c92_chacha20_xor + raw unpadded Poly1305 MAC)
 *   - Auth: RFC 4252 password auth (SSH_PASS env var or ES_PASSWORD dialog)
 *   - Terminal: 80x25 VT100/ANSI grid rendered in SYSTEM_FIXED_FONT
 *
 * Honest v1 security note: Host key fingerprint (SHA-256) is computed and
 * displayed on connect, using TOFU (no known_hosts pinning or host-key
 * signature verification in v1 Win16). Passwords stay strictly in RAM,
 * are wiped immediately after sending, and are never printed or logged.
 */

#include <windows.h>
#include <string.h>
#include "crypto92.h"
#include "net92.h"

#define ID_HOST      101
#define ID_PORT      102
#define ID_USER      103
#define ID_BTN_CONN  104
#define ID_BTN_DISC  105
#define ID_BTN_CLR   106
#define ID_BTN_TEST  107

#define ID_PDLG_PASS 201
#define ID_PDLG_OK   202
#define ID_PDLG_CAN  203

#define TIMER_POLL   1
#define TIMER_BLINK  2

#define TERM_COLS    80
#define TERM_ROWS    25
#define TERM_CELLS   (TERM_COLS * TERM_ROWS)

#define SSH_PKT_CAP  4096U
#define SSH_VER_STR  "SSH-2.0-SSH92_1.0"

/* SSH message numbers (RFC 4253 / 4252 / 4254) */
#define SSH_MSG_DISCONNECT          1
#define SSH_MSG_IGNORE              2
#define SSH_MSG_UNIMPLEMENTED       3
#define SSH_MSG_DEBUG               4
#define SSH_MSG_SERVICE_REQUEST     5
#define SSH_MSG_SERVICE_ACCEPT      6
#define SSH_MSG_EXT_INFO            7
#define SSH_MSG_KEXINIT             20
#define SSH_MSG_NEWKEYS             21
#define SSH_MSG_KEX_ECDH_INIT       30
#define SSH_MSG_KEX_ECDH_REPLY      31
#define SSH_MSG_USERAUTH_REQUEST    50
#define SSH_MSG_USERAUTH_FAILURE    51
#define SSH_MSG_USERAUTH_SUCCESS    52
#define SSH_MSG_USERAUTH_BANNER     53
#define SSH_MSG_GLOBAL_REQUEST      80
#define SSH_MSG_CHANNEL_OPEN        90
#define SSH_MSG_CHANNEL_CONFIRM     91
#define SSH_MSG_CHANNEL_OPEN_FAIL   92
#define SSH_MSG_CHANNEL_WIN_ADJ     93
#define SSH_MSG_CHANNEL_DATA        94
#define SSH_MSG_CHANNEL_EXT_DATA    95
#define SSH_MSG_CHANNEL_EOF         96
#define SSH_MSG_CHANNEL_CLOSE       97
#define SSH_MSG_CHANNEL_REQUEST     98
#define SSH_MSG_CHANNEL_SUCCESS     99
#define SSH_MSG_CHANNEL_FAILURE     100

/* VT100 parser states */
#define VT_NORM  0
#define VT_ESC   1
#define VT_CSI   2
#define VT_OSC   3

typedef struct {
    char          ch;
    unsigned char fg;
    unsigned char bg;
    unsigned char flags; /* 1=bold, 2=rev, 4=ul */
} VT_CELL;

/* ---------- Globals (kept lean in DGROUP) ---------- */

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hHost;
static HWND      g_hPort;
static HWND      g_hUser;
static HWND      g_hPassDlg;
static HFONT     g_hFontUI;
static HFONT     g_hFontTerm;
static int       g_char_w = 8;
static int       g_char_h = 14;
static int       g_term_top = 40;
static int       g_term_left = 8;

static HGLOBAL   g_hScreen;
static HGLOBAL   g_hKexBuf; /* Holds I_C (2048) + I_S (2048) */

static VT_CELL FAR *g_screen_locked = NULL;
static int       g_cur_x = 0;
static int       g_cur_y = 0;
static int       g_sav_x = 0;
static int       g_sav_y = 0;
static int       g_scr_top = 0;
static int       g_scr_bot = TERM_ROWS - 1;
static unsigned char g_cur_fg = 7;
static unsigned char g_cur_bg = 0;
static unsigned char g_cur_flags = 0;
static int       g_cur_vis = 1;
static int       g_blink = 1;
static int       g_vt_state = VT_NORM;
static int       g_csi_params[8];
static int       g_csi_nparam = 0;
static int       g_csi_priv = 0;
static int       g_csi_hasnum = 0;

/* SSH session state */
static NET92_TCP g_tcp;
static int       g_ssh_connected = 0;
static int       g_enc_tx = 0;
static int       g_enc_rx = 0;
static c92_u32   g_tx_seq_lo = 0;
static c92_u32   g_tx_seq_hi = 0;
static c92_u32   g_rx_seq_lo = 0;
static c92_u32   g_rx_seq_hi = 0;
static c92_u8    g_key_c2s[64];
static c92_u8    g_key_s2c[64];
static c92_u8    g_sess_id[32];
static c92_u32   g_chan_remote = 0;
static c92_u32   g_chan_win_rem = 32768UL;

static unsigned char g_tx_pkt[SSH_PKT_CAP];
static unsigned char g_rx_pkt[SSH_PKT_CAP];
static unsigned char g_near_scratch[512];

static char      g_host[64];
static unsigned int g_port = 22;
static char      g_user[48];
static char      g_pass[64];
static char      g_status[144];
static int       g_pass_ready = 0;

/* Classic 16-color ANSI palette */
static const COLORREF g_ansi_pal[16] = {
    RGB(12, 16, 20),    /* 0 black */
    RGB(170, 0, 0),     /* 1 red */
    RGB(0, 170, 0),     /* 2 green */
    RGB(170, 110, 0),   /* 3 yellow/brown */
    RGB(0, 64, 180),    /* 4 blue */
    RGB(170, 0, 170),   /* 5 magenta */
    RGB(0, 170, 170),   /* 6 cyan */
    RGB(196, 196, 196), /* 7 white */
    RGB(96, 96, 96),    /* 8 bright black */
    RGB(255, 85, 85),   /* 9 bright red */
    RGB(85, 255, 85),   /* 10 bright green */
    RGB(255, 255, 85),  /* 11 bright yellow */
    RGB(96, 144, 255),  /* 12 bright blue */
    RGB(255, 85, 255),  /* 13 bright magenta */
    RGB(85, 255, 255),  /* 14 bright cyan */
    RGB(255, 255, 255)  /* 15 bright white */
};

/* ---------- Small utilities ---------- */

static void zero_buf(void *p, unsigned int n)
{
    unsigned char *b;
    unsigned int i;
    b = (unsigned char *)p;
    for (i = 0; i < n; i++) b[i] = 0;
}

static char ch_lower(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static void trim_ws(char *s)
{
    int len;
    int st;
    int i;
    st = 0;
    while (s[st] == ' ' || s[st] == '\t' || s[st] == '\r' || s[st] == '\n') st++;
    if (st > 0) {
        i = 0;
        while (s[st + i] != 0) { s[i] = s[st + i]; i++; }
        s[i] = 0;
    }
    len = lstrlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = 0;
    }
}

static unsigned int parse_uint(const char *s, unsigned int defval)
{
    unsigned int v;
    int any;
    v = 0; any = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        v = (unsigned int)(v * 10U + (unsigned int)(*s - '0'));
        s++;
        any = 1;
    }
    return any ? v : defval;
}

static void load_env_var(const char *name, char *dst, int cap)
{
    LPSTR env;
    LPSTR p;
    int tlen;
    int i;
    int match;
    int vlen;

    env = GetDOSEnvironment();
    if (!env) return;
    tlen = lstrlen(name);
    p = env;
    while (*p != 0) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || ch_lower(p[i]) != ch_lower(name[i])) {
                match = 0;
                break;
            }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p != 0 && vlen < cap - 1) dst[vlen++] = *p++;
            dst[vlen] = 0;
            trim_ws(dst);
            return;
        }
        while (*p != 0) p++;
        p++;
    }
}

static c92_u32 rd_be32(const unsigned char *p)
{
    return ((c92_u32)p[0] << 24) |
           ((c92_u32)p[1] << 16) |
           ((c92_u32)p[2] << 8)  |
           (c92_u32)p[3];
}

static void wr_be32(unsigned char *p, c92_u32 v)
{
    p[0] = (unsigned char)((v >> 24) & 0xFFUL);
    p[1] = (unsigned char)((v >> 16) & 0xFFUL);
    p[2] = (unsigned char)((v >> 8) & 0xFFUL);
    p[3] = (unsigned char)(v & 0xFFUL);
}

static unsigned int put_ssh_str(unsigned char *dst, const void *src, unsigned int len)
{
    wr_be32(dst, (c92_u32)len);
    if (len > 0) memcpy(dst + 4, src, len);
    return 4U + len;
}

static unsigned int put_ssh_cstr(unsigned char *dst, const char *s)
{
    return put_ssh_str(dst, s, (unsigned int)lstrlen(s));
}

static void sha256_update_ssh_str(C92_SHA256 *ctx, const void *src, unsigned int len)
{
    unsigned char hdr[4];
    wr_be32(hdr, (c92_u32)len);
    c92_sha256_update(ctx, hdr, 4U);
    if (len > 0) c92_sha256_update(ctx, src, len);
}

static void sha256_update_ssh_far(C92_SHA256 *ctx, const unsigned char FAR *src, unsigned int len)
{
    unsigned char hdr[4];
    unsigned int off;
    unsigned int take;
    unsigned int i;

    wr_be32(hdr, (c92_u32)len);
    c92_sha256_update(ctx, hdr, 4U);
    off = 0;
    while (off < len) {
        take = (len - off > sizeof(g_near_scratch)) ? sizeof(g_near_scratch) : (len - off);
        for (i = 0; i < take; i++) g_near_scratch[i] = src[off + i];
        c92_sha256_update(ctx, g_near_scratch, take);
        off += take;
    }
}

/* Encode positive big-endian 32-byte value as RFC 4251 mpint (max 37 bytes). */
static unsigned int encode_mpint_32(const c92_u8 val[32], unsigned char out[37])
{
    unsigned int off;
    unsigned int len;
    unsigned int pos;

    off = 0;
    while (off < 32 && val[off] == 0) off++;
    if (off == 32) {
        wr_be32(out, 0UL);
        return 4U;
    }
    len = 32U - off;
    pos = 0U;
    if (val[off] & 0x80U) {
        wr_be32(out, (c92_u32)(len + 1U));
        pos = 4U;
        out[pos++] = 0x00U;
    } else {
        wr_be32(out, (c92_u32)len);
        pos = 4U;
    }
    memcpy(out + pos, val + off, len);
    return pos + len;
}

static int name_list_has(const unsigned char *list, unsigned int list_len, const char *target)
{
    unsigned int tlen;
    unsigned int p;
    unsigned int s;

    tlen = (unsigned int)lstrlen(target);
    p = 0;
    while (p <= list_len) {
        s = p;
        while (p < list_len && list[p] != ',') p++;
        if (p - s == tlen && memcmp(list + s, target, tlen) == 0) {
            return 1;
        }
        p++;
    }
    return 0;
}

static void hex_bytes(const unsigned char *in, unsigned int n, char *out)
{
    static const char hx[] = "0123456789abcdef";
    unsigned int i;
    for (i = 0; i < n; i++) {
        out[i * 2]     = hx[(in[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hx[in[i] & 0x0F];
    }
    out[n * 2] = 0;
}

static void set_status(const char *msg)
{
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        RECT r;
        GetClientRect(g_hWnd, &r);
        r.top = r.bottom - 22;
        InvalidateRect(g_hWnd, &r, TRUE);
    }
}

/* ---------- Poly1305 (radix-256 17-byte, pure 32-bit limbs) ---------- */

typedef struct {
    c92_u8       r[16];
    c92_u8       pad[16];
    c92_u8       h[17];
    c92_u8       buf[16];
    unsigned int buf_len;
} SSH_POLY;

static void spoly_init(SSH_POLY *st, const c92_u8 key[32])
{
    memcpy(st->r, key, 16U);
    st->r[3] &= 15U; st->r[7] &= 15U; st->r[11] &= 15U; st->r[15] &= 15U;
    st->r[4] &= 252U; st->r[8] &= 252U; st->r[12] &= 252U;
    memcpy(st->pad, key + 16, 16U);
    zero_buf(st->h, 17U);
    zero_buf(st->buf, 16U);
    st->buf_len = 0U;
}

static void spoly_block(SSH_POLY *st, const c92_u8 *msg, unsigned int len)
{
    c92_u32 a[17];
    c92_u32 t[32];
    c92_u32 carry;
    c92_u32 v;
    c92_u8  b[17];
    int i;
    int j;

    zero_buf(b, 17U);
    for (i = 0; (unsigned int)i < len; i++) b[i] = msg[i];
    b[len] = 1U;

    carry = 0UL;
    for (i = 0; i < 17; i++) {
        v = (c92_u32)st->h[i] + (c92_u32)b[i] + carry;
        a[i] = v & 0xFFUL;
        carry = v >> 8;
    }
    for (i = 0; i < 32; i++) t[i] = 0UL;
    for (i = 0; i < 17; i++) {
        c92_u32 ai;
        ai = a[i];
        for (j = 0; j < 16; j++) {
            t[i + j] += ai * (c92_u32)st->r[j];
        }
    }
    /* Fold bytes 17..31 into 0..14 using 2^136 = 64 * 2^130 == 320 (mod p). */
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

static void spoly_update(SSH_POLY *st, const c92_u8 *data, unsigned int len)
{
    unsigned int pos;
    pos = 0U;
    while (pos < len) {
        unsigned int take;
        take = 16U - st->buf_len;
        if (take > len - pos) take = len - pos;
        memcpy(st->buf + st->buf_len, data + pos, take);
        st->buf_len += take;
        pos += take;
        if (st->buf_len == 16U) {
            spoly_block(st, st->buf, 16U);
            st->buf_len = 0U;
        }
    }
}

static void spoly_final(SSH_POLY *st, c92_u8 tag[16])
{
    c92_u8  g[17];
    c92_u32 c;
    c92_u32 v;
    c92_u32 mask;
    c92_u32 nmask;
    int i;

    if (st->buf_len > 0U) {
        spoly_block(st, st->buf, st->buf_len);
    }
    c = 5UL;
    for (i = 0; i < 16; i++) {
        v = (c92_u32)st->h[i] + c;
        g[i] = (c92_u8)(v & 0xFFUL);
        c = v >> 8;
    }
    v = (c92_u32)st->h[16] + c;
    g[16] = (c92_u8)(v & 0xFFUL);
    mask = (g[16] >= 4U) ? 0xFFUL : 0x00UL;
    nmask = mask ^ 0xFFUL;
    for (i = 0; i < 16; i++) {
        st->h[i] = (c92_u8)(((c92_u32)st->h[i] & nmask) | ((c92_u32)g[i] & mask));
    }
    c = 0UL;
    for (i = 0; i < 16; i++) {
        v = (c92_u32)st->h[i] + (c92_u32)st->pad[i] + c;
        tag[i] = (c92_u8)(v & 0xFFUL);
        c = v >> 8;
    }
    zero_buf(st, sizeof(*st));
}

/* ---------- OpenSSH chacha20-poly1305@openssh.com ---------- */

static void ssh_make_nonce12(c92_u32 seq_lo, c92_u32 seq_hi, c92_u8 nonce12[12])
{
    nonce12[0] = 0; nonce12[1] = 0; nonce12[2] = 0; nonce12[3] = 0;
    wr_be32(nonce12 + 4, seq_hi);
    wr_be32(nonce12 + 8, seq_lo);
}

static void ssh_cp_seal(const c92_u8 key64[64], c92_u32 seq_lo, c92_u32 seq_hi,
                        const c92_u8 len_be4[4], const c92_u8 *pt, unsigned int pt_len,
                        c92_u8 enc_len4[4], c92_u8 *ct, c92_u8 tag[16])
{
    c92_u8 nonce12[12];
    c92_u8 poly_key[32];
    SSH_POLY poly;

    ssh_make_nonce12(seq_lo, seq_hi, nonce12);
    /* header_ctx = key64 + 32, counter = 0 */
    c92_chacha20_xor(key64 + 32, nonce12, 0UL, len_be4, enc_len4, 4U);
    /* main_ctx = key64 + 0, counter = 0 -> poly_key, counter = 1 -> payload */
    c92_chacha20_xor(key64, nonce12, 0UL, NULL, poly_key, 32U);
    c92_chacha20_xor(key64, nonce12, 1UL, pt, ct, pt_len);

    spoly_init(&poly, poly_key);
    spoly_update(&poly, enc_len4, 4U);
    spoly_update(&poly, ct, pt_len);
    spoly_final(&poly, tag);
    zero_buf(poly_key, sizeof(poly_key));
}

static int ssh_cp_open_len(const c92_u8 key64[64], c92_u32 seq_lo, c92_u32 seq_hi,
                           const c92_u8 enc_len4[4], c92_u8 out_len4[4])
{
    c92_u8 nonce12[12];
    ssh_make_nonce12(seq_lo, seq_hi, nonce12);
    c92_chacha20_xor(key64 + 32, nonce12, 0UL, enc_len4, out_len4, 4U);
    return 0;
}

static int ssh_cp_open_body(const c92_u8 key64[64], c92_u32 seq_lo, c92_u32 seq_hi,
                            const c92_u8 enc_len4[4], const c92_u8 *ct, unsigned int ct_len,
                            const c92_u8 tag[16], c92_u8 *pt)
{
    c92_u8 nonce12[12];
    c92_u8 poly_key[32];
    c92_u8 calc_tag[16];
    SSH_POLY poly;
    unsigned int diff;
    unsigned int i;

    ssh_make_nonce12(seq_lo, seq_hi, nonce12);
    c92_chacha20_xor(key64, nonce12, 0UL, NULL, poly_key, 32U);

    spoly_init(&poly, poly_key);
    spoly_update(&poly, enc_len4, 4U);
    spoly_update(&poly, ct, ct_len);
    spoly_final(&poly, calc_tag);
    zero_buf(poly_key, sizeof(poly_key));

    diff = 0U;
    for (i = 0; i < 16U; i++) {
        diff |= (unsigned int)(calc_tag[i] ^ tag[i]);
    }
    if (diff != 0U) return -1;

    c92_chacha20_xor(key64, nonce12, 1UL, ct, pt, ct_len);
    return 0;
}

/* ---------- 80x25 VT100/ANSI screen grid ---------- */

static void vt_clear_cell(int x, int y)
{
    int idx;
    idx = y * TERM_COLS + x;
    g_screen_locked[idx].ch = ' ';
    g_screen_locked[idx].fg = g_cur_fg;
    g_screen_locked[idx].bg = g_cur_bg;
    g_screen_locked[idx].flags = 0;
}

static void vt_clear_screen(void)
{
    int x;
    int y;
    g_screen_locked = (VT_CELL FAR *)GlobalLock(g_hScreen);
    if (!g_screen_locked) return;
    g_cur_fg = 7; g_cur_bg = 0; g_cur_flags = 0;
    for (y = 0; y < TERM_ROWS; y++) {
        for (x = 0; x < TERM_COLS; x++) {
            vt_clear_cell(x, y);
        }
    }
    g_cur_x = 0; g_cur_y = 0;
    g_scr_top = 0; g_scr_bot = TERM_ROWS - 1;
    GlobalUnlock(g_hScreen);
    g_screen_locked = NULL;
    if (g_hWnd) InvalidateRect(g_hWnd, NULL, FALSE);
}

static void vt_scroll_up_region(int top, int bot)
{
    int y;
    int x;
    for (y = top; y < bot; y++) {
        for (x = 0; x < TERM_COLS; x++) {
            g_screen_locked[y * TERM_COLS + x] = g_screen_locked[(y + 1) * TERM_COLS + x];
        }
    }
    for (x = 0; x < TERM_COLS; x++) vt_clear_cell(x, bot);
}

static void vt_scroll_down_region(int top, int bot)
{
    int y;
    int x;
    for (y = bot; y > top; y--) {
        for (x = 0; x < TERM_COLS; x++) {
            g_screen_locked[y * TERM_COLS + x] = g_screen_locked[(y - 1) * TERM_COLS + x];
        }
    }
    for (x = 0; x < TERM_COLS; x++) vt_clear_cell(x, top);
}

static void vt_newline(void)
{
    if (g_cur_y == g_scr_bot) {
        vt_scroll_up_region(g_scr_top, g_scr_bot);
    } else if (g_cur_y < TERM_ROWS - 1) {
        g_cur_y++;
    }
}

static void vt_apply_sgr(void)
{
    int i;
    int p;
    if (g_csi_nparam == 0) {
        g_cur_fg = 7; g_cur_bg = 0; g_cur_flags = 0;
        return;
    }
    for (i = 0; i < g_csi_nparam; i++) {
        p = g_csi_params[i];
        if (p == 0) {
            g_cur_fg = 7; g_cur_bg = 0; g_cur_flags = 0;
        } else if (p == 1) {
            g_cur_flags |= 1;
        } else if (p == 4) {
            g_cur_flags |= 4;
        } else if (p == 7) {
            g_cur_flags |= 2;
        } else if (p == 22) {
            g_cur_flags &= (unsigned char)~1;
        } else if (p == 24) {
            g_cur_flags &= (unsigned char)~4;
        } else if (p == 27) {
            g_cur_flags &= (unsigned char)~2;
        } else if (p >= 30 && p <= 37) {
            g_cur_fg = (unsigned char)(p - 30);
        } else if (p == 39) {
            g_cur_fg = 7;
        } else if (p >= 40 && p <= 47) {
            g_cur_bg = (unsigned char)(p - 40);
        } else if (p == 49) {
            g_cur_bg = 0;
        } else if (p >= 90 && p <= 97) {
            g_cur_fg = (unsigned char)(p - 90 + 8);
        } else if (p >= 100 && p <= 107) {
            g_cur_bg = (unsigned char)(p - 100 + 8);
        }
    }
}

static void vt_dispatch_csi(char cmd)
{
    int p0;
    int p1;
    int x;
    int y;

    p0 = (g_csi_nparam > 0 && g_csi_params[0] > 0) ? g_csi_params[0] : 1;
    p1 = (g_csi_nparam > 1 && g_csi_params[1] > 0) ? g_csi_params[1] : 1;

    if (g_csi_priv) {
        if (p0 == 25) {
            if (cmd == 'h') g_cur_vis = 1;
            else if (cmd == 'l') g_cur_vis = 0;
        }
        return;
    }

    switch (cmd) {
    case 'A': g_cur_y -= p0; if (g_cur_y < 0) g_cur_y = 0; break;
    case 'B': g_cur_y += p0; if (g_cur_y >= TERM_ROWS) g_cur_y = TERM_ROWS - 1; break;
    case 'C': g_cur_x += p0; if (g_cur_x >= TERM_COLS) g_cur_x = TERM_COLS - 1; break;
    case 'D': g_cur_x -= p0; if (g_cur_x < 0) g_cur_x = 0; break;
    case 'G': g_cur_x = p0 - 1; if (g_cur_x >= TERM_COLS) g_cur_x = TERM_COLS - 1; break;
    case 'H':
    case 'f':
        g_cur_y = p0 - 1;
        g_cur_x = p1 - 1;
        if (g_cur_y < 0) g_cur_y = 0;
        if (g_cur_y >= TERM_ROWS) g_cur_y = TERM_ROWS - 1;
        if (g_cur_x < 0) g_cur_x = 0;
        if (g_cur_x >= TERM_COLS) g_cur_x = TERM_COLS - 1;
        break;
    case 'J':
        p0 = (g_csi_nparam > 0) ? g_csi_params[0] : 0;
        if (p0 == 2) {
            for (y = 0; y < TERM_ROWS; y++)
                for (x = 0; x < TERM_COLS; x++) vt_clear_cell(x, y);
        } else if (p0 == 0) {
            for (x = g_cur_x; x < TERM_COLS; x++) vt_clear_cell(x, g_cur_y);
            for (y = g_cur_y + 1; y < TERM_ROWS; y++)
                for (x = 0; x < TERM_COLS; x++) vt_clear_cell(x, y);
        } else if (p0 == 1) {
            for (y = 0; y < g_cur_y; y++)
                for (x = 0; x < TERM_COLS; x++) vt_clear_cell(x, y);
            for (x = 0; x <= g_cur_x && x < TERM_COLS; x++) vt_clear_cell(x, g_cur_y);
        }
        break;
    case 'K':
        p0 = (g_csi_nparam > 0) ? g_csi_params[0] : 0;
        if (p0 == 0) {
            for (x = g_cur_x; x < TERM_COLS; x++) vt_clear_cell(x, g_cur_y);
        } else if (p0 == 1) {
            for (x = 0; x <= g_cur_x && x < TERM_COLS; x++) vt_clear_cell(x, g_cur_y);
        } else if (p0 == 2) {
            for (x = 0; x < TERM_COLS; x++) vt_clear_cell(x, g_cur_y);
        }
        break;
    case 'm':
        vt_apply_sgr();
        break;
    case 's':
        g_sav_x = g_cur_x; g_sav_y = g_cur_y;
        break;
    case 'u':
        g_cur_x = g_sav_x; g_cur_y = g_sav_y;
        break;
    case 'r':
        g_scr_top = (g_csi_nparam > 0 && g_csi_params[0] > 0) ? g_csi_params[0] - 1 : 0;
        g_scr_bot = (g_csi_nparam > 1 && g_csi_params[1] > 0) ? g_csi_params[1] - 1 : TERM_ROWS - 1;
        if (g_scr_top < 0) g_scr_top = 0;
        if (g_scr_bot >= TERM_ROWS) g_scr_bot = TERM_ROWS - 1;
        if (g_scr_top >= g_scr_bot) { g_scr_top = 0; g_scr_bot = TERM_ROWS - 1; }
        g_cur_x = 0; g_cur_y = g_scr_top;
        break;
    case 'L':
        for (y = 0; y < p0; y++) vt_scroll_down_region(g_cur_y, g_scr_bot);
        break;
    case 'M':
        for (y = 0; y < p0; y++) vt_scroll_up_region(g_cur_y, g_scr_bot);
        break;
    case 'P':
        for (x = g_cur_x; x < TERM_COLS - p0; x++) {
            g_screen_locked[g_cur_y * TERM_COLS + x] = g_screen_locked[g_cur_y * TERM_COLS + x + p0];
        }
        for (x = TERM_COLS - p0; x < TERM_COLS; x++) {
            if (x >= 0) vt_clear_cell(x, g_cur_y);
        }
        break;
    }
}

static void vt_write(const char *data, unsigned int len)
{
    unsigned int i;
    unsigned char ch;
    int idx;

    g_screen_locked = (VT_CELL FAR *)GlobalLock(g_hScreen);
    if (!g_screen_locked) return;

    for (i = 0; i < len; i++) {
        ch = (unsigned char)data[i];
        if (g_vt_state == VT_NORM) {
            if (ch == 0x1B) {
                g_vt_state = VT_ESC;
            } else if (ch == '\r') {
                g_cur_x = 0;
            } else if (ch == '\n') {
                vt_newline();
            } else if (ch == '\b') {
                if (g_cur_x > 0) g_cur_x--;
            } else if (ch == '\t') {
                g_cur_x = (g_cur_x + 8) & ~7;
                if (g_cur_x >= TERM_COLS) g_cur_x = TERM_COLS - 1;
            } else if (ch == 0x07) {
                MessageBeep(0);
            } else if (ch >= 0x20) {
                if (g_cur_x >= TERM_COLS) {
                    g_cur_x = 0;
                    vt_newline();
                }
                idx = g_cur_y * TERM_COLS + g_cur_x;
                g_screen_locked[idx].ch = (char)ch;
                g_screen_locked[idx].fg = g_cur_fg;
                g_screen_locked[idx].bg = g_cur_bg;
                g_screen_locked[idx].flags = g_cur_flags;
                g_cur_x++;
            }
        } else if (g_vt_state == VT_ESC) {
            if (ch == '[') {
                g_vt_state = VT_CSI;
                g_csi_nparam = 0;
                g_csi_priv = 0;
                g_csi_hasnum = 0;
                zero_buf(g_csi_params, sizeof(g_csi_params));
            } else if (ch == ']') {
                g_vt_state = VT_OSC;
            } else if (ch == 'D') {
                vt_newline(); g_vt_state = VT_NORM;
            } else if (ch == 'E') {
                g_cur_x = 0; vt_newline(); g_vt_state = VT_NORM;
            } else if (ch == 'M') {
                if (g_cur_y == g_scr_top) vt_scroll_down_region(g_scr_top, g_scr_bot);
                else if (g_cur_y > 0) g_cur_y--;
                g_vt_state = VT_NORM;
            } else if (ch == '7') {
                g_sav_x = g_cur_x; g_sav_y = g_cur_y; g_vt_state = VT_NORM;
            } else if (ch == '8') {
                g_cur_x = g_sav_x; g_cur_y = g_sav_y; g_vt_state = VT_NORM;
            } else if (ch == 'c') {
                int rx, ry;
                g_cur_fg = 7; g_cur_bg = 0; g_cur_flags = 0;
                for (ry = 0; ry < TERM_ROWS; ry++)
                    for (rx = 0; rx < TERM_COLS; rx++) vt_clear_cell(rx, ry);
                g_cur_x = 0; g_cur_y = 0; g_vt_state = VT_NORM;
            } else {
                g_vt_state = VT_NORM;
            }
        } else if (g_vt_state == VT_CSI) {
            if (ch == '?') {
                g_csi_priv = 1;
            } else if (ch >= '0' && ch <= '9') {
                if (g_csi_nparam == 0) g_csi_nparam = 1;
                g_csi_params[g_csi_nparam - 1] = g_csi_params[g_csi_nparam - 1] * 10 + (ch - '0');
                g_csi_hasnum = 1;
            } else if (ch == ';') {
                if (g_csi_nparam == 0) g_csi_nparam = 1;
                if (g_csi_nparam < 8) g_csi_nparam++;
                g_csi_hasnum = 0;
            } else if (ch >= 0x40 && ch <= 0x7E) {
                if (g_csi_hasnum && g_csi_nparam == 0) g_csi_nparam = 1;
                vt_dispatch_csi((char)ch);
                g_vt_state = VT_NORM;
            }
        } else if (g_vt_state == VT_OSC) {
            if (ch == 0x07 || ch == 0x1B) {
                g_vt_state = VT_NORM;
            }
        }
    }

    GlobalUnlock(g_hScreen);
    g_screen_locked = NULL;
    if (g_hWnd) {
        RECT tr;
        tr.left = g_term_left;
        tr.top = g_term_top;
        tr.right = g_term_left + TERM_COLS * g_char_w;
        tr.bottom = g_term_top + TERM_ROWS * g_char_h;
        InvalidateRect(g_hWnd, &tr, FALSE);
    }
}

static void vt_puts(const char *s)
{
    vt_write(s, (unsigned int)lstrlen(s));
}

/* ---------- SSH-2 packet transport ---------- */

static int tcp_send_all(const unsigned char *buf, unsigned int len)
{
    unsigned int sent;
    int r;
    sent = 0;
    while (sent < len) {
        r = net92_tcp_send(&g_tcp, buf + sent, len - sent);
        if (r < 0) return r;
        if (r == 0) return NET92_ERR_CONN;
        sent += (unsigned int)r;
    }
    return NET92_OK;
}

static void bump_seq(c92_u32 *lo, c92_u32 *hi)
{
    (*lo)++;
    if (*lo == 0UL) (*hi)++;
}

static int ssh_send_packet(const unsigned char *payload, unsigned int plen, int wipe)
{
    unsigned int inner;
    unsigned int pad_len;
    unsigned int pkt_len;
    unsigned char hdr[4];
    unsigned char enc_len[4];
    unsigned char tag[16];
    int r;

    if (plen + 32U > SSH_PKT_CAP) return -1;

    if (!g_enc_tx) {
        /* Plaintext RFC 4253: (4 + 1 + plen + pad) % 8 == 0 */
        inner = 5U + plen;
        pad_len = (8U - (inner & 7U)) & 7U;
        if (pad_len < 4U) pad_len += 8U;
        pkt_len = 1U + plen + pad_len;
        wr_be32(g_tx_pkt, (c92_u32)pkt_len);
        g_tx_pkt[4] = (unsigned char)pad_len;
        memcpy(g_tx_pkt + 5, payload, plen);
        c92_rng_bytes(g_tx_pkt + 5 + plen, pad_len);
        r = tcp_send_all(g_tx_pkt, 4U + pkt_len);
        if (wipe) zero_buf(g_tx_pkt, 4U + pkt_len);
    } else {
        /* OpenSSH chacha20-poly1305: (1 + plen + pad) % 8 == 0 */
        inner = 1U + plen;
        pad_len = (8U - (inner & 7U)) & 7U;
        if (pad_len < 4U) pad_len += 8U;
        pkt_len = 1U + plen + pad_len;
        wr_be32(hdr, (c92_u32)pkt_len);
        g_tx_pkt[0] = (unsigned char)pad_len;
        memcpy(g_tx_pkt + 1, payload, plen);
        c92_rng_bytes(g_tx_pkt + 1 + plen, pad_len);
        ssh_cp_seal(g_key_c2s, g_tx_seq_lo, g_tx_seq_hi, hdr,
                    g_tx_pkt, pkt_len, enc_len, g_tx_pkt, tag);
        r = tcp_send_all(enc_len, 4U);
        if (r == NET92_OK) r = tcp_send_all(g_tx_pkt, pkt_len);
        if (r == NET92_OK) r = tcp_send_all(tag, 16U);
        if (wipe) zero_buf(g_tx_pkt, pkt_len);
    }
    bump_seq(&g_tx_seq_lo, &g_tx_seq_hi);
    return (r == NET92_OK) ? 0 : -1;
}

/* Returns >0 payload length, 0 on timeout (when poll mode), <0 on error. */
static int ssh_recv_packet(unsigned char *out_payload, unsigned int out_cap, unsigned int timeout_ms)
{
    unsigned char hdr[4];
    unsigned char dec_hdr[4];
    unsigned char tag[16];
    c92_u32 pkt_len;
    unsigned int pad_len;
    unsigned int pay_len;
    int r;

    r = net92_tcp_recv_exact(&g_tcp, hdr, 4U, timeout_ms);
    if (r == NET92_ERR_TIMEOUT) return 0;
    if (r != 4) return -1;

    if (!g_enc_rx) {
        pkt_len = rd_be32(hdr);
        if (pkt_len < 2UL || pkt_len > (c92_u32)(SSH_PKT_CAP - 4U)) return -2;
        r = net92_tcp_recv_exact(&g_tcp, g_rx_pkt, (unsigned int)pkt_len, 8000);
        if (r != (int)pkt_len) return -3;
        pad_len = g_rx_pkt[0];
        if (pad_len + 1U > (unsigned int)pkt_len) return -4;
        pay_len = (unsigned int)pkt_len - 1U - pad_len;
        if (pay_len > out_cap) return -5;
        memcpy(out_payload, g_rx_pkt + 1, pay_len);
    } else {
        ssh_cp_open_len(g_key_s2c, g_rx_seq_lo, g_rx_seq_hi, hdr, dec_hdr);
        pkt_len = rd_be32(dec_hdr);
        if (pkt_len < 2UL || pkt_len > (c92_u32)(SSH_PKT_CAP - 20U)) return -2;
        r = net92_tcp_recv_exact(&g_tcp, g_rx_pkt, (unsigned int)pkt_len, 8000);
        if (r != (int)pkt_len) return -3;
        r = net92_tcp_recv_exact(&g_tcp, tag, 16U, 8000);
        if (r != 16) return -3;
        if (ssh_cp_open_body(g_key_s2c, g_rx_seq_lo, g_rx_seq_hi,
                             hdr, g_rx_pkt, (unsigned int)pkt_len, tag, g_rx_pkt) != 0) {
            set_status("SSH-2 Poly1305 authentication failed!");
            return -6;
        }
        pad_len = g_rx_pkt[0];
        if (pad_len + 1U > (unsigned int)pkt_len) return -4;
        pay_len = (unsigned int)pkt_len - 1U - pad_len;
        if (pay_len > out_cap) return -5;
        memcpy(out_payload, g_rx_pkt + 1, pay_len);
    }
    bump_seq(&g_rx_seq_lo, &g_rx_seq_hi);
    return (int)pay_len;
}

static void ssh_disconnect(const char *reason)
{
    KillTimer(g_hWnd, TIMER_POLL);
    if (g_tcp.open) {
        if (g_ssh_connected) {
            unsigned char d[16];
            d[0] = SSH_MSG_DISCONNECT;
            wr_be32(d + 1, 11UL); /* SSH_DISCONNECT_BY_APPLICATION */
            wr_be32(d + 5, 0UL);
            wr_be32(d + 9, 0UL);
            ssh_send_packet(d, 13U, 0);
        }
        net92_tcp_close(&g_tcp);
    }
    g_ssh_connected = 0;
    g_enc_tx = 0;
    g_enc_rx = 0;
    g_tx_seq_lo = 0; g_tx_seq_hi = 0;
    g_rx_seq_lo = 0; g_rx_seq_hi = 0;
    zero_buf(g_key_c2s, sizeof(g_key_c2s));
    zero_buf(g_key_s2c, sizeof(g_key_s2c));
    if (reason) set_status(reason);
}

static void derive_ssh_key(const c92_u8 mpint_k[37], unsigned int mpint_len,
                           const c92_u8 H[32], char letter, c92_u8 out64[64])
{
    C92_SHA256 ctx;
    c92_u8 k1[32];
    c92_u8 ch;

    ch = (c92_u8)letter;
    c92_sha256_init(&ctx);
    c92_sha256_update(&ctx, mpint_k, mpint_len);
    c92_sha256_update(&ctx, H, 32U);
    c92_sha256_update(&ctx, &ch, 1U);
    c92_sha256_update(&ctx, g_sess_id, 32U);
    c92_sha256_final(&ctx, k1);
    memcpy(out64, k1, 32U);

    c92_sha256_init(&ctx);
    c92_sha256_update(&ctx, mpint_k, mpint_len);
    c92_sha256_update(&ctx, H, 32U);
    c92_sha256_update(&ctx, k1, 32U);
    c92_sha256_final(&ctx, out64 + 32);
    zero_buf(k1, sizeof(k1));
}

static int read_server_banner(char *out_ver, unsigned int cap)
{
    char line[256];
    unsigned int lpos;
    unsigned char ch;
    int tries;
    int r;

    for (tries = 0; tries < 16; tries++) {
        lpos = 0;
        while (lpos + 1 < sizeof(line)) {
            r = net92_tcp_recv_exact(&g_tcp, &ch, 1U, 10000);
            if (r != 1) return -1;
            if (ch == '\n') break;
            if (ch != '\r') line[lpos++] = (char)ch;
        }
        line[lpos] = 0;
        if (strncmp(line, "SSH-2.0-", 8) == 0 || strncmp(line, "SSH-1.99-", 9) == 0) {
            lstrcpyn(out_ver, line, (int)cap);
            out_ver[cap - 1] = 0;
            return 0;
        }
    }
    return -1;
}

static int ssh_send_chan_data(const char *data, unsigned int len)
{
    unsigned int off;
    unsigned int chunk;
    unsigned char p[268];

    if (!g_ssh_connected) return -1;
    off = 0;
    while (off < len) {
        chunk = len - off;
        if (chunk > 256U) chunk = 256U;
        p[0] = SSH_MSG_CHANNEL_DATA;
        wr_be32(p + 1, g_chan_remote);
        wr_be32(p + 5, (c92_u32)chunk);
        memcpy(p + 9, data + off, chunk);
        if (ssh_send_packet(p, 9U + chunk, 0) != 0) {
            ssh_disconnect("SSH send error");
            return -1;
        }
        off += chunk;
    }
    return 0;
}

/* ---------- Password prompt dialog ---------- */

long FAR PASCAL _export PassDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char tmp[64];
    HWND hE;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        wsprintf(tmp, "Password for %s@%s:", (LPSTR)g_user, (LPSTR)g_host);
        CreateWindow("STATIC", tmp, WS_CHILD | WS_VISIBLE, 12, 10, 296, 18, hDlg, NULL, g_hInst, NULL);
        hE = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 32, 296, 22, hDlg, (HMENU)ID_PDLG_PASS, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hE, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        CreateWindow("BUTTON", "Connect", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            84, 62, 74, 24, hDlg, (HMENU)ID_PDLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            168, 62, 74, 24, hDlg, (HMENU)ID_PDLG_CAN, g_hInst, NULL);
        SetFocus(hE);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_PDLG_OK) {
            GetDlgItemText(hDlg, ID_PDLG_PASS, tmp, sizeof(tmp));
            lstrcpyn(g_pass, tmp, sizeof(g_pass));
            g_pass[sizeof(g_pass) - 1] = 0;
            zero_buf(tmp, sizeof(tmp));
            SetDlgItemText(hDlg, ID_PDLG_PASS, "");
            g_pass_ready = 1;
            DestroyWindow(hDlg);
        } else if (wParam == ID_PDLG_CAN) {
            zero_buf(g_pass, sizeof(g_pass));
            SetDlgItemText(hDlg, ID_PDLG_PASS, "");
            g_pass_ready = 0;
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        SetDlgItemText(hDlg, ID_PDLG_PASS, "");
        g_pass_ready = 0;
        DestroyWindow(hDlg);
        return 0;

    case WM_DESTROY:
        g_hPassDlg = NULL;
        EnableWindow(g_hWnd, TRUE);
        SetActiveWindow(g_hWnd);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static int prompt_password(void)
{
    RECT rc;
    MSG msg;

    g_pass_ready = 0;
    GetWindowRect(g_hWnd, &rc);
    g_hPassDlg = CreateWindow("Ssh92PassDlg", "SSH-2 Authentication",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        rc.left + 120, rc.top + 90, 326, 120, g_hWnd, NULL, g_hInst, NULL);
    if (!g_hPassDlg) return 0;
    EnableWindow(g_hWnd, FALSE);
    while (g_hPassDlg) {
        if (!GetMessage(&msg, NULL, 0, 0)) {
            PostQuitMessage((int)msg.wParam);
            return 0;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return g_pass_ready;
}

/* ---------- Full SSH-2 handshake & connect ---------- */

static unsigned int build_kexinit_pkt(unsigned char *pkt)
{
    unsigned int p;
    unsigned int n;

    p = 0;
    pkt[p++] = SSH_MSG_KEXINIT;
    c92_rng_bytes(pkt + p, 16U);
    p += 16U;
    n = put_ssh_cstr(pkt + p, "curve25519-sha256,curve25519-sha256@libssh.org");
    p += n;
    n = put_ssh_cstr(pkt + p, "ssh-ed25519,rsa-sha2-256,ssh-rsa");
    p += n;
    n = put_ssh_cstr(pkt + p, "chacha20-poly1305@openssh.com");
    p += n;
    n = put_ssh_cstr(pkt + p, "chacha20-poly1305@openssh.com");
    p += n;
    n = put_ssh_cstr(pkt + p, "hmac-sha2-256");
    p += n;
    n = put_ssh_cstr(pkt + p, "hmac-sha2-256");
    p += n;
    n = put_ssh_cstr(pkt + p, "none");
    p += n;
    n = put_ssh_cstr(pkt + p, "none");
    p += n;
    n = put_ssh_cstr(pkt + p, "");
    p += n;
    n = put_ssh_cstr(pkt + p, "");
    p += n;
    pkt[p] = 0;
    p++;
    wr_be32(pkt + p, 0UL);
    p += 4U;
    return p;
}

static void ssh_connect(void)
{
    unsigned char ip[4];
    char s_ver[160];
    char msg[160];
    char fp_hex[65];
    unsigned char FAR *lpKex;
    unsigned char FAR *lpIC;
    unsigned char FAR *lpIS;
    unsigned int ic_len;
    unsigned int is_len;
    unsigned char pkt[512];
    unsigned int p;
    unsigned int off;
    unsigned int l;
    c92_u8 priv[32];
    c92_u8 qc[32];
    c92_u8 qs[32];
    c92_u8 shared[32];
    c92_u8 mpint_k[37];
    c92_u8 H[32];
    c92_u8 fp[32];
    unsigned int mpint_len;
    unsigned char zero_or;
    unsigned int i;
    int r;
    int plen;
    C92_SHA256 hctx;
    HCURSOR old_cur;
    char port_s[12];

    ssh_disconnect(NULL);
    GetWindowText(g_hHost, g_host, sizeof(g_host));
    GetWindowText(g_hPort, port_s, sizeof(port_s));
    GetWindowText(g_hUser, g_user, sizeof(g_user));
    trim_ws(g_host);
    trim_ws(g_user);
    g_port = parse_uint(port_s, 22);
    if (g_host[0] == 0 || g_user[0] == 0) {
        set_status("Enter host and username");
        return;
    }

    if (g_pass[0] == 0) {
        load_env_var("SSH_PASS", g_pass, sizeof(g_pass));
    }
    if (g_pass[0] == 0) {
        if (!prompt_password()) {
            set_status("SSH connect cancelled");
            return;
        }
    }

    vt_clear_screen();
    vt_puts("\x1b[1;36mSSH92 Native SSH-2 Client\x1b[0m (curve25519-sha256 + chacha20-poly1305@openssh.com)\r\n");
    wsprintf(msg, "Resolving %s ...\r\n", (LPSTR)g_host);
    vt_puts(msg);
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));

    if (net92_dns(g_host, ip) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg, "DNS failed: %s\r\n", (LPSTR)net92_last_err());
        vt_puts(msg);
        set_status("DNS failed");
        return;
    }
    wsprintf(msg, "Connecting TCP %u.%u.%u.%u:%u ...\r\n", ip[0], ip[1], ip[2], ip[3], g_port);
    vt_puts(msg);
    if (net92_tcp_connect(&g_tcp, ip, g_port, 10000) != NET92_OK) {
        SetCursor(old_cur);
        vt_puts("TCP connect failed.\r\n");
        set_status("TCP connect failed");
        return;
    }

    /* 1. Version exchange */
    lstrcpy(msg, SSH_VER_STR "\r\n");
    if (tcp_send_all((const unsigned char *)msg, (unsigned int)lstrlen(msg)) != NET92_OK ||
        read_server_banner(s_ver, sizeof(s_ver)) != 0) {
        ssh_disconnect("SSH banner exchange failed");
        SetCursor(old_cur);
        vt_puts("Version exchange failed.\r\n");
        return;
    }
    wsprintf(msg, "Server: %s\r\n", (LPSTR)s_ver);
    vt_puts(msg);

    lpKex = (unsigned char FAR *)GlobalLock(g_hKexBuf);
    if (!lpKex) { ssh_disconnect("Out of memory"); SetCursor(old_cur); return; }
    lpIC = lpKex;
    lpIS = lpKex + 2048;

    /* 2. Send SSH_MSG_KEXINIT */
    ic_len = build_kexinit_pkt(pkt);
    for (i = 0; i < ic_len; i++) lpIC[i] = pkt[i];

    if (ssh_send_packet(pkt, ic_len, 0) != 0) {
        GlobalUnlock(g_hKexBuf);
        ssh_disconnect("Failed sending KEXINIT");
        SetCursor(old_cur);
        return;
    }

    /* 3. Receive server SSH_MSG_KEXINIT */
    plen = ssh_recv_packet(g_rx_pkt, SSH_PKT_CAP - 32U, 10000);
    if (plen <= 17 || g_rx_pkt[0] != SSH_MSG_KEXINIT || plen > 2048) {
        GlobalUnlock(g_hKexBuf);
        ssh_disconnect("Bad server KEXINIT");
        SetCursor(old_cur);
        vt_puts("Did not receive valid SSH_MSG_KEXINIT.\r\n");
        return;
    }
    is_len = (unsigned int)plen;
    for (i = 0; i < is_len; i++) lpIS[i] = g_rx_pkt[i];

    /* Verify server offers curve25519-sha256 and chacha20-poly1305@openssh.com */
    off = 17U;
    l = (unsigned int)rd_be32(g_rx_pkt + off); off += 4U;
    if (off + l > is_len ||
        (!name_list_has(g_rx_pkt + off, l, "curve25519-sha256") &&
         !name_list_has(g_rx_pkt + off, l, "curve25519-sha256@libssh.org"))) {
        GlobalUnlock(g_hKexBuf);
        ssh_disconnect("Server lacks curve25519-sha256");
        SetCursor(old_cur);
        vt_puts("Server does not offer curve25519-sha256.\r\n");
        return;
    }
    off += l; /* skip kex */
    l = (unsigned int)rd_be32(g_rx_pkt + off); off += 4U + l; /* skip host_key */
    l = (unsigned int)rd_be32(g_rx_pkt + off); off += 4U;
    if (off + l > is_len || !name_list_has(g_rx_pkt + off, l, "chacha20-poly1305@openssh.com")) {
        GlobalUnlock(g_hKexBuf);
        ssh_disconnect("Server lacks chacha20-poly1305@openssh.com");
        SetCursor(old_cur);
        vt_puts("Server does not offer chacha20-poly1305@openssh.com.\r\n");
        return;
    }

    /* 4. Ephemeral X25519 keygen & KEX_ECDH_INIT */
    c92_rng_bytes(priv, 32U);
    c92_x25519_base(qc, priv);
    pkt[0] = SSH_MSG_KEX_ECDH_INIT;
    p = 1U + put_ssh_str(pkt + 1, qc, 32U);
    if (ssh_send_packet(pkt, p, 0) != 0) {
        zero_buf(priv, sizeof(priv));
        GlobalUnlock(g_hKexBuf);
        ssh_disconnect("Failed sending KEX_ECDH_INIT");
        SetCursor(old_cur);
        return;
    }

    /* 5. Receive SSH_MSG_KEX_ECDH_REPLY */
    plen = ssh_recv_packet(g_rx_pkt, SSH_PKT_CAP - 32U, 10000);
    if (plen < 40 || g_rx_pkt[0] != SSH_MSG_KEX_ECDH_REPLY) {
        zero_buf(priv, sizeof(priv));
        GlobalUnlock(g_hKexBuf);
        ssh_disconnect("Bad KEX_ECDH_REPLY");
        SetCursor(old_cur);
        return;
    }
    {
        unsigned int ks_off;
        unsigned int ks_len;
        unsigned int qs_len;

        off = 1U;
        ks_len = (unsigned int)rd_be32(g_rx_pkt + off); off += 4U;
        ks_off = off;
        if (ks_off + ks_len + 4U > (unsigned int)plen) {
            zero_buf(priv, sizeof(priv));
            GlobalUnlock(g_hKexBuf);
            ssh_disconnect("Truncated K_S");
            SetCursor(old_cur);
            return;
        }
        off += ks_len;
        qs_len = (unsigned int)rd_be32(g_rx_pkt + off); off += 4U;
        if (qs_len != 32U || off + 32U > (unsigned int)plen) {
            zero_buf(priv, sizeof(priv));
            GlobalUnlock(g_hKexBuf);
            ssh_disconnect("Bad Q_S length");
            SetCursor(old_cur);
            return;
        }
        memcpy(qs, g_rx_pkt + off, 32U);

        /* Compute shared secret K = X25519(priv, Q_S) */
        c92_x25519(shared, priv, qs);
        zero_buf(priv, sizeof(priv));
        zero_or = 0;
        for (i = 0; i < 32U; i++) zero_or |= shared[i];
        if (zero_or == 0) {
            GlobalUnlock(g_hKexBuf);
            ssh_disconnect("Degenerate X25519 shared secret");
            SetCursor(old_cur);
            return;
        }
        mpint_len = encode_mpint_32(shared, mpint_k);
        zero_buf(shared, sizeof(shared));

        /* Exchange hash H */
        c92_sha256_init(&hctx);
        sha256_update_ssh_str(&hctx, SSH_VER_STR, (unsigned int)lstrlen(SSH_VER_STR));
        sha256_update_ssh_str(&hctx, s_ver, (unsigned int)lstrlen(s_ver));
        sha256_update_ssh_far(&hctx, lpIC, ic_len);
        sha256_update_ssh_far(&hctx, lpIS, is_len);
        sha256_update_ssh_str(&hctx, g_rx_pkt + ks_off, ks_len);
        sha256_update_ssh_str(&hctx, qc, 32U);
        sha256_update_ssh_str(&hctx, qs, 32U);
        c92_sha256_update(&hctx, mpint_k, mpint_len);
        c92_sha256_final(&hctx, H);
        memcpy(g_sess_id, H, 32U);

        /* Host key SHA-256 fingerprint (TOFU note) */
        c92_sha256(g_rx_pkt + ks_off, ks_len, fp);
        hex_bytes(fp, 16U, fp_hex);
        vt_puts("\x1b[33mHost key SHA256:\x1b[0m ");
        vt_puts(fp_hex);
        vt_puts("... \x1b[90m(TOFU / no known_hosts pin in v1)\x1b[0m\r\n");
    }
    GlobalUnlock(g_hKexBuf);

    derive_ssh_key(mpint_k, mpint_len, H, 'C', g_key_c2s);
    derive_ssh_key(mpint_k, mpint_len, H, 'D', g_key_s2c);
    zero_buf(mpint_k, sizeof(mpint_k));

    /* 6. NEWKEYS */
    pkt[0] = SSH_MSG_NEWKEYS;
    if (ssh_send_packet(pkt, 1U, 0) != 0) {
        ssh_disconnect("Failed sending NEWKEYS");
        SetCursor(old_cur);
        return;
    }
    plen = ssh_recv_packet(g_rx_pkt, SSH_PKT_CAP - 32U, 10000);
    if (plen < 1 || g_rx_pkt[0] != SSH_MSG_NEWKEYS) {
        ssh_disconnect("Did not receive NEWKEYS");
        SetCursor(old_cur);
        return;
    }
    g_enc_tx = 1;
    g_enc_rx = 1;
    vt_puts("\x1b[32mEncrypted: chacha20-poly1305@openssh.com active!\x1b[0m\r\n");

    /* 7. Service request: ssh-userauth */
    pkt[0] = SSH_MSG_SERVICE_REQUEST;
    p = 1U + put_ssh_cstr(pkt + 1, "ssh-userauth");
    if (ssh_send_packet(pkt, p, 0) != 0) {
        ssh_disconnect("SERVICE_REQUEST failed");
        SetCursor(old_cur);
        return;
    }
    for (;;) {
        plen = ssh_recv_packet(g_rx_pkt, SSH_PKT_CAP - 32U, 10000);
        if (plen <= 0) { ssh_disconnect("SERVICE_ACCEPT timeout"); SetCursor(old_cur); return; }
        if (g_rx_pkt[0] == SSH_MSG_SERVICE_ACCEPT) break;
        if (g_rx_pkt[0] == SSH_MSG_EXT_INFO || g_rx_pkt[0] == SSH_MSG_IGNORE || g_rx_pkt[0] == SSH_MSG_DEBUG) continue;
        ssh_disconnect("Unexpected msg before SERVICE_ACCEPT");
        SetCursor(old_cur);
        return;
    }

    /* 8. Password auth (RFC 4252) - wipe password immediately after send! */
    pkt[0] = SSH_MSG_USERAUTH_REQUEST;
    p = 1U;
    p += put_ssh_cstr(pkt + p, g_user);
    p += put_ssh_cstr(pkt + p, "ssh-connection");
    p += put_ssh_cstr(pkt + p, "password");
    pkt[p++] = 0; /* FALSE */
    p += put_ssh_cstr(pkt + p, g_pass);
    r = ssh_send_packet(pkt, p, 1);
    zero_buf(pkt, p);
    zero_buf(g_pass, sizeof(g_pass));
    if (r != 0) {
        ssh_disconnect("USERAUTH_REQUEST failed");
        SetCursor(old_cur);
        return;
    }
    for (;;) {
        plen = ssh_recv_packet(g_rx_pkt, SSH_PKT_CAP - 32U, 12000);
        if (plen <= 0) { ssh_disconnect("Auth response timeout"); SetCursor(old_cur); return; }
        if (g_rx_pkt[0] == SSH_MSG_USERAUTH_SUCCESS) break;
        if (g_rx_pkt[0] == SSH_MSG_USERAUTH_FAILURE) {
            ssh_disconnect("Authentication failed (password rejected)");
            vt_puts("\x1b[31mAuthentication failed.\x1b[0m\r\n");
            SetCursor(old_cur);
            return;
        }
        if (g_rx_pkt[0] == SSH_MSG_USERAUTH_BANNER && plen > 5) {
            unsigned int bl;
            bl = (unsigned int)rd_be32(g_rx_pkt + 1);
            if (bl + 5U <= (unsigned int)plen) vt_write((const char *)(g_rx_pkt + 5), bl);
        }
    }

    /* 9. Open session channel + PTY + shell (RFC 4254) */
    pkt[0] = SSH_MSG_CHANNEL_OPEN;
    p = 1U;
    p += put_ssh_cstr(pkt + p, "session");
    wr_be32(pkt + p, 0UL); p += 4U;       /* sender channel 0 */
    wr_be32(pkt + p, 32768UL); p += 4U;   /* initial window */
    wr_be32(pkt + p, 3072UL); p += 4U;    /* max packet */
    if (ssh_send_packet(pkt, p, 0) != 0) {
        ssh_disconnect("CHANNEL_OPEN failed");
        SetCursor(old_cur);
        return;
    }
    for (;;) {
        plen = ssh_recv_packet(g_rx_pkt, SSH_PKT_CAP - 32U, 10000);
        if (plen <= 0) { ssh_disconnect("CHANNEL_OPEN timeout"); SetCursor(old_cur); return; }
        if (g_rx_pkt[0] == SSH_MSG_CHANNEL_CONFIRM && plen >= 9) {
            g_chan_remote = rd_be32(g_rx_pkt + 5);
            break;
        }
        if (g_rx_pkt[0] == SSH_MSG_CHANNEL_OPEN_FAIL) {
            ssh_disconnect("CHANNEL_OPEN rejected");
            SetCursor(old_cur);
            return;
        }
    }

    /* Request vt100 80x25 PTY */
    pkt[0] = SSH_MSG_CHANNEL_REQUEST;
    p = 1U;
    wr_be32(pkt + p, g_chan_remote); p += 4U;
    p += put_ssh_cstr(pkt + p, "pty-req");
    pkt[p++] = 0; /* want_reply = FALSE */
    p += put_ssh_cstr(pkt + p, "vt100");
    wr_be32(pkt + p, 80UL); p += 4U;
    wr_be32(pkt + p, 25UL); p += 4U;
    wr_be32(pkt + p, 640UL); p += 4U;
    wr_be32(pkt + p, 350UL); p += 4U;
    p += put_ssh_str(pkt + p, "\x00", 1U); /* TTY_OP_END */
    ssh_send_packet(pkt, p, 0);

    /* Request shell */
    pkt[0] = SSH_MSG_CHANNEL_REQUEST;
    p = 1U;
    wr_be32(pkt + p, g_chan_remote); p += 4U;
    p += put_ssh_cstr(pkt + p, "shell");
    pkt[p++] = 0;
    ssh_send_packet(pkt, p, 0);

    g_ssh_connected = 1;
    g_chan_win_rem = 32768UL;
    SetCursor(old_cur);
    wsprintf(msg, "SSH-2 connected %s@%s:%u | X25519+ChaCha20-Poly1305 | TOFU v1",
             (LPSTR)g_user, (LPSTR)g_host, g_port);
    set_status(msg);
    SetTimer(g_hWnd, TIMER_POLL, 40, NULL);
}

static void ssh_poll(void)
{
    int plen;
    c92_u32 dlen;
    unsigned char adj[9];

    if (!g_ssh_connected) return;
    plen = ssh_recv_packet(g_rx_pkt, SSH_PKT_CAP - 32U, 10);
    if (plen == 0) return;
    if (plen < 0) {
        ssh_disconnect("SSH connection dropped");
        vt_puts("\r\n\x1b[31m[Disconnected]\x1b[0m\r\n");
        return;
    }
    if (g_rx_pkt[0] == SSH_MSG_CHANNEL_DATA && plen >= 9) {
        dlen = rd_be32(g_rx_pkt + 5);
        if (dlen + 9UL <= (c92_u32)plen) {
            vt_write((const char *)(g_rx_pkt + 9), (unsigned int)dlen);
            if (g_chan_win_rem > dlen) g_chan_win_rem -= dlen;
            else g_chan_win_rem = 0UL;
            if (g_chan_win_rem < 16384UL) {
                adj[0] = SSH_MSG_CHANNEL_WIN_ADJ;
                wr_be32(adj + 1, g_chan_remote);
                wr_be32(adj + 5, 16384UL);
                ssh_send_packet(adj, 9U, 0);
                g_chan_win_rem += 16384UL;
            }
        }
    } else if (g_rx_pkt[0] == SSH_MSG_CHANNEL_EXT_DATA && plen >= 13) {
        dlen = rd_be32(g_rx_pkt + 9);
        if (dlen + 13UL <= (c92_u32)plen) {
            vt_write((const char *)(g_rx_pkt + 13), (unsigned int)dlen);
        }
    } else if (g_rx_pkt[0] == SSH_MSG_CHANNEL_EOF || g_rx_pkt[0] == SSH_MSG_CHANNEL_CLOSE) {
        ssh_disconnect("Remote session closed");
        vt_puts("\r\n\x1b[33m[Session closed by remote host]\x1b[0m\r\n");
    } else if (g_rx_pkt[0] == SSH_MSG_DISCONNECT) {
        ssh_disconnect("Remote sent DISCONNECT");
        vt_puts("\r\n\x1b[31m[Remote disconnected]\x1b[0m\r\n");
    }
}

/* ---------- Built-in crypto + VT100 self-test ---------- */

static void run_selftest(void)
{
    c92_u8 k64[64];
    c92_u8 a_priv[32], a_pub[32], b_priv[32], b_pub[32], s1[32], s2[32];
    c92_u8 pt[24], ct[24], dec[24], len4[4], elen4[4], dlen4[4], tag[16];
    int ok_dh;
    int ok_aead;
    int ok_tamper;

    c92_rng_bytes(a_priv, 32U);
    c92_rng_bytes(b_priv, 32U);
    c92_x25519_base(a_pub, a_priv);
    c92_x25519_base(b_pub, b_priv);
    c92_x25519(s1, a_priv, b_pub);
    c92_x25519(s2, b_priv, a_pub);
    ok_dh = (memcmp(s1, s2, 32U) == 0);

    c92_rng_bytes(k64, 64U);
    memcpy(pt, "SSH92-CHACHAPOLY-TEST!\0\0", 24U);
    wr_be32(len4, 24UL);
    ssh_cp_seal(k64, 7UL, 0UL, len4, pt, 24U, elen4, ct, tag);
    ssh_cp_open_len(k64, 7UL, 0UL, elen4, dlen4);
    ok_aead = (memcmp(dlen4, len4, 4U) == 0) &&
              (ssh_cp_open_body(k64, 7UL, 0UL, elen4, ct, 24U, tag, dec) == 0) &&
              (memcmp(dec, pt, 24U) == 0);
    tag[0] ^= 0x01U;
    ok_tamper = (ssh_cp_open_body(k64, 7UL, 0UL, elen4, ct, 24U, tag, dec) != 0);

    vt_clear_screen();
    vt_puts("\x1b[1;36m=== SSH92 Native SSH-2 Self-Test ===\x1b[0m\r\n");
    vt_puts(ok_dh     ? "\x1b[32m[PASS]\x1b[0m curve25519-sha256 X25519 ECDH match\r\n"
                      : "\x1b[31m[FAIL]\x1b[0m curve25519-sha256 ECDH\r\n");
    vt_puts(ok_aead   ? "\x1b[32m[PASS]\x1b[0m chacha20-poly1305@openssh.com seal/open\r\n"
                      : "\x1b[31m[FAIL]\x1b[0m chacha20-poly1305@openssh.com\r\n");
    vt_puts(ok_tamper ? "\x1b[32m[PASS]\x1b[0m Poly1305 tamper rejection\r\n"
                      : "\x1b[31m[FAIL]\x1b[0m Poly1305 tamper check\r\n");
    vt_puts("\r\nANSI Color Grid: ");
    vt_puts("\x1b[31mRED \x1b[32mGRN \x1b[33mYEL \x1b[34mBLU \x1b[35mMAG \x1b[36mCYN \x1b[97mWHT\x1b[0m\r\n");
    vt_puts("\x1b[7m REVERSE \x1b[0m  \x1b[1;32mBOLD\x1b[0m  80x25 VT100 SYSTEM_FIXED_FONT\r\n\r\n");
    vt_puts("\x1b[33mSecurity note (v1):\x1b[0m Host key uses TOFU (no known_hosts pin in v1).\r\n");
    set_status((ok_dh && ok_aead && ok_tamper) ? "Self-test PASSED (3/3)" : "Self-test FAILED");
}

/* ---------- Painting & WinProc ---------- */

static void paint_terminal(HDC hdc)
{
    VT_CELL FAR *scr;
    HFONT old_f;
    int y;
    int x;
    int run_start;
    unsigned char fg;
    unsigned char bg;
    unsigned char fl;
    char row_buf[TERM_COLS + 1];
    RECT r;
    HBRUSH br;

    scr = (VT_CELL FAR *)GlobalLock(g_hScreen);
    if (!scr) return;

    old_f = (HFONT)SelectObject(hdc, g_hFontTerm);
    SetBkMode(hdc, OPAQUE);

    for (y = 0; y < TERM_ROWS; y++) {
        x = 0;
        while (x < TERM_COLS) {
            int n;
            fg = scr[y * TERM_COLS + x].fg;
            bg = scr[y * TERM_COLS + x].bg;
            fl = scr[y * TERM_COLS + x].flags;
            run_start = x;
            n = 0;
            while (x < TERM_COLS &&
                   scr[y * TERM_COLS + x].fg == fg &&
                   scr[y * TERM_COLS + x].bg == bg &&
                   scr[y * TERM_COLS + x].flags == fl) {
                row_buf[n++] = scr[y * TERM_COLS + x].ch;
                x++;
            }
            if ((fl & 1) && fg < 8) fg = (unsigned char)(fg + 8);
            if (fl & 2) {
                unsigned char t;
                t = fg; fg = bg; bg = t;
            }
            SetTextColor(hdc, g_ansi_pal[fg & 15]);
            SetBkColor(hdc, g_ansi_pal[bg & 15]);
            TextOut(hdc, g_term_left + run_start * g_char_w,
                    g_term_top + y * g_char_h, row_buf, n);
        }
    }

    if (g_cur_vis && g_blink) {
        r.left = g_term_left + g_cur_x * g_char_w;
        r.top = g_term_top + g_cur_y * g_char_h;
        r.right = r.left + g_char_w;
        r.bottom = r.top + g_char_h;
        br = CreateSolidBrush(RGB(120, 255, 160));
        FillRect(hdc, &r, br);
        DeleteObject(br);
    }

    SelectObject(hdc, old_f);
    GlobalUnlock(g_hScreen);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    TEXTMETRIC tm;
    RECT rc;
    RECT sr;
    HWND hB;
    char ch;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
        g_hFontTerm = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        hdc = GetDC(hWnd);
        SelectObject(hdc, g_hFontTerm);
        GetTextMetrics(hdc, &tm);
        g_char_w = tm.tmAveCharWidth;
        g_char_h = tm.tmHeight;
        if (g_char_w < 6) g_char_w = 8;
        if (g_char_h < 10) g_char_h = 14;
        ReleaseDC(hWnd, hdc);

        g_hHost = CreateWindow("EDIT", "10.0.2.2",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            8, 8, 128, 22, hWnd, (HMENU)ID_HOST, g_hInst, NULL);
        g_hPort = CreateWindow("EDIT", "22",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            140, 8, 42, 22, hWnd, (HMENU)ID_PORT, g_hInst, NULL);
        g_hUser = CreateWindow("EDIT", "user",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            186, 8, 86, 22, hWnd, (HMENU)ID_USER, g_hInst, NULL);
        hB = CreateWindow("BUTTON", "Connect", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            278, 7, 68, 24, hWnd, (HMENU)ID_BTN_CONN, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Disconnect", WS_CHILD | WS_VISIBLE,
            350, 7, 78, 24, hWnd, (HMENU)ID_BTN_DISC, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE,
            432, 7, 50, 24, hWnd, (HMENU)ID_BTN_CLR, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Self-Test", WS_CHILD | WS_VISIBLE,
            486, 7, 68, 24, hWnd, (HMENU)ID_BTN_TEST, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        if (g_hFontUI) {
            SendMessage(g_hHost, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hPort, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hUser, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }

        net92_init();
        vt_clear_screen();
        vt_puts("\x1b[1;32mSSH92 - Native SSH-2 Client for Windows 3.1 (1992)\x1b[0m\r\n");
        vt_puts("Crypto: curve25519-sha256 + chacha20-poly1305@openssh.com (zero proxy)\r\n");
        vt_puts("Auth:   RFC 4252 password (SSH_PASS env or masked ES_PASSWORD dialog)\r\n");
        vt_puts("\x1b[33mNote:   Host key is TOFU / no known_hosts pin in v1.\x1b[0m\r\n\r\n");
        vt_puts("Click Connect to open a live SSH-2 shell, or Self-Test to verify crypto.\r\n");
        set_status("Ready | curve25519-sha256 + chacha20-poly1305@openssh.com | TOFU v1");
        SetTimer(hWnd, TIMER_BLINK, 500, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_CONN) {
            ssh_connect();
            SetFocus(hWnd);
        } else if (wParam == ID_BTN_DISC) {
            ssh_disconnect("Disconnected by user");
            SetFocus(hWnd);
        } else if (wParam == ID_BTN_CLR) {
            vt_clear_screen();
            SetFocus(hWnd);
        } else if (wParam == ID_BTN_TEST) {
            run_selftest();
            SetFocus(hWnd);
        }
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_POLL) {
            ssh_poll();
        } else if (wParam == TIMER_BLINK) {
            RECT cr;
            g_blink = !g_blink;
            cr.left = g_term_left + g_cur_x * g_char_w;
            cr.top = g_term_top + g_cur_y * g_char_h;
            cr.right = cr.left + g_char_w;
            cr.bottom = cr.top + g_char_h;
            InvalidateRect(hWnd, &cr, FALSE);
        }
        return 0;

    case WM_CHAR:
        if (g_ssh_connected) {
            ch = (char)wParam;
            ssh_send_chan_data(&ch, 1U);
        }
        return 0;

    case WM_KEYDOWN:
        if (g_ssh_connected) {
            const char *seq;
            seq = NULL;
            if (wParam == VK_UP)    seq = "\x1b[A";
            else if (wParam == VK_DOWN)  seq = "\x1b[B";
            else if (wParam == VK_RIGHT) seq = "\x1b[C";
            else if (wParam == VK_LEFT)  seq = "\x1b[D";
            else if (wParam == VK_HOME)  seq = "\x1b[H";
            else if (wParam == VK_END)   seq = "\x1b[F";
            else if (wParam == VK_DELETE) seq = "\x1b[3~";
            else if (wParam == VK_PRIOR) seq = "\x1b[5~";
            else if (wParam == VK_NEXT)  seq = "\x1b[6~";
            if (seq) {
                ssh_send_chan_data(seq, (unsigned int)lstrlen(seq));
                return 0;
            }
        }
        break;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_terminal(hdc);

        sr.left = 8; sr.right = rc.right - 8;
        sr.top = rc.bottom - 22; sr.bottom = rc.bottom - 4;
        SetBkMode(hdc, TRANSPARENT);
        if (g_hFontUI) SelectObject(hdc, g_hFontUI);
        Rectangle(hdc, sr.left, sr.top, sr.right, sr.bottom);
        sr.left += 4;
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawText(hdc, g_status, -1, &sr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, TIMER_BLINK);
        ssh_disconnect(NULL);
        zero_buf(g_pass, sizeof(g_pass));
        if (g_hFontUI) DeleteObject(g_hFontUI);
        if (g_hScreen) GlobalFree(g_hScreen);
        if (g_hKexBuf) GlobalFree(g_hKexBuf);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    HDC hdc;
    TEXTMETRIC tm;
    int cw;
    int ch;
    int win_w;
    int win_h;

    (void)hPrev;
    (void)lpCmd;
    g_hInst = hInst;

    g_hScreen = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(VT_CELL) * TERM_CELLS);
    g_hKexBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 4096UL);
    if (!g_hScreen || !g_hKexBuf) return 1;

    zero_buf(&wc, sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(LTGRAY_BRUSH);
    wc.lpszClassName = "Ssh92WndClass";
    if (!RegisterClass(&wc)) return 1;

    wc.lpfnWndProc = PassDlgProc;
    wc.lpszClassName = "Ssh92PassDlg";
    RegisterClass(&wc);

    hdc = GetDC(NULL);
    SelectObject(hdc, GetStockObject(SYSTEM_FIXED_FONT));
    GetTextMetrics(hdc, &tm);
    cw = tm.tmAveCharWidth; if (cw < 6) cw = 8;
    ch = tm.tmHeight; if (ch < 10) ch = 14;
    ReleaseDC(NULL, hdc);

    win_w = TERM_COLS * cw + 28;
    win_h = TERM_ROWS * ch + 98;
    if (win_w < 600) win_w = 600;
    if (win_h < 420) win_h = 420;

    hWnd = CreateWindow("Ssh92WndClass", "SSH92 - Native SSH-2 VT100 Terminal",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, win_w, win_h,
        NULL, NULL, hInst, NULL);
    if (!hWnd) return 1;

    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
