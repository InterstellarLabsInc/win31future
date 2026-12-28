/*
 * crypt92.c - PGP-style Windows 3.1 file encryptor/decryptor (.C92 / .ASC)
 *
 * Cryptography (reusing crypto92.h / C92HASH.OBJ / C92EC.OBJ):
 *   - Ephemeral X25519 key agreement (RFC 7748) or passphrase KDF
 *   - HKDF-SHA256 per-file key derivation bound to 52-byte header
 *   - ChaCha20-Poly1305 AEAD in 16 KB authenticated chunks (RFC 8439)
 *   - Per-chunk nonce = 8-byte prefix || 32-bit chunk index LE
 *   - Final-chunk flag in AAD defeats truncation & reordering attacks
 *   - Streaming 64-char Base64 ASCII armor (.ASC) with zero heap blowup
 *
 * Target: Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp)
 */

#include <windows.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "crypto92.h"

#define APP_CLASS      "Crypt92Wnd"
#define APP_TITLE      "CRYPT92 - X25519 + ChaCha20-Poly1305 Encryptor"

#define C92_CHUNK_SZ   16384U
#define C92_HDR_SZ     52U
#define C92_MODE_X25519 1U
#define C92_MODE_PASS   2U
#define C92_FLAG_FINAL  1U

#define IDC_GENKEY     101
#define IDC_LOADPUB    102
#define IDC_LOADSEC    103
#define IDC_KEYINFO    104
#define IDC_MODE_X25   105
#define IDC_MODE_PASS  106
#define IDC_PASS_EDIT  107
#define IDC_FMT_BIN    108
#define IDC_FMT_ASC    109
#define IDC_IN_EDIT    110
#define IDC_IN_BROWSE  111
#define IDC_OUT_EDIT   112
#define IDC_OUT_BROWSE 113
#define IDC_ENCRYPT    114
#define IDC_DECRYPT    115
#define IDC_STATUS     116

#ifndef BST_CHECKED
#define BST_CHECKED    1
#endif

#define ASC_HEADER "-----BEGIN CRYPT92 MESSAGE-----\r\n" \
                   "Version: CRYPT92/1.0 (X25519+ChaCha20-Poly1305)\r\n\r\n"
#define ASC_FOOTER "-----END CRYPT92 MESSAGE-----\r\n"

static HINSTANCE g_hInst = NULL;
static HWND      g_hWnd  = NULL;
static c92_u8    g_pub[32];
static c92_u8    g_sec[32];
static int       g_has_pub = 0;
static int       g_has_sec = 0;
static int       g_progress = 0;
static char      g_status[160] = "Ready. Generate/load a keypair or choose Passphrase mode.";

static void put_le32(c92_u8 *p, c92_u32 v)
{
    p[0] = (c92_u8)(v & 0xFFUL);
    p[1] = (c92_u8)((v >> 8) & 0xFFUL);
    p[2] = (c92_u8)((v >> 16) & 0xFFUL);
    p[3] = (c92_u8)((v >> 24) & 0xFFUL);
}

static c92_u32 get_le32(const c92_u8 *p)
{
    return ((c92_u32)p[0]) |
           ((c92_u32)p[1] << 8) |
           ((c92_u32)p[2] << 16) |
           ((c92_u32)p[3] << 24);
}

static void wipe_bytes(void *p, unsigned int n)
{
    volatile c92_u8 *b;
    unsigned int i;
    b = (volatile c92_u8 *)p;
    for (i = 0U; i < n; i++) {
        b[i] = 0U;
    }
}

static void to_hex(const c92_u8 *in, unsigned int n, char *out)
{
    static const char hd[] = "0123456789ABCDEF";
    unsigned int i;
    for (i = 0U; i < n; i++) {
        out[i * 2U]      = hd[(in[i] >> 4) & 0x0FU];
        out[i * 2U + 1U] = hd[in[i] & 0x0FU];
    }
    out[n * 2U] = '\0';
}

static int hex_nibble(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* ---------- Streaming Base64 I/O for .ASC armor ---------- */

static const char B64_TAB[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64_val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

typedef struct {
    FILE  *fp;
    int    armor;
    c92_u8 enc_buf[3];
    int    enc_len;
    int    line_col;
    c92_u8 dec_buf[3];
    int    dec_pos;
    int    dec_len;
    int    dec_eof;
} STREAM_IO;

static void sio_enc_flush_triplet(STREAM_IO *s)
{
    char out[4];
    c92_u32 v;

    if (s->enc_len == 0) return;
    v = ((c92_u32)s->enc_buf[0] << 16);
    if (s->enc_len > 1) v |= ((c92_u32)s->enc_buf[1] << 8);
    if (s->enc_len > 2) v |= ((c92_u32)s->enc_buf[2]);

    out[0] = B64_TAB[(v >> 18) & 63UL];
    out[1] = B64_TAB[(v >> 12) & 63UL];
    out[2] = (s->enc_len > 1) ? B64_TAB[(v >> 6) & 63UL] : '=';
    out[3] = (s->enc_len > 2) ? B64_TAB[v & 63UL] : '=';
    fwrite(out, 1U, 4U, s->fp);
    s->line_col += 4;
    if (s->line_col >= 64) {
        fwrite("\r\n", 1U, 2U, s->fp);
        s->line_col = 0;
    }
    s->enc_len = 0;
}

static int sio_write(STREAM_IO *s, const c92_u8 *data, unsigned int len)
{
    unsigned int i;
    if (!s->armor) {
        return (fwrite(data, 1U, (size_t)len, s->fp) == (size_t)len) ? 0 : -1;
    }
    for (i = 0U; i < len; i++) {
        s->enc_buf[s->enc_len++] = data[i];
        if (s->enc_len == 3) {
            sio_enc_flush_triplet(s);
        }
    }
    return ferror(s->fp) ? -1 : 0;
}

static int sio_write_finish(STREAM_IO *s)
{
    if (s->armor) {
        if (s->enc_len > 0) {
            sio_enc_flush_triplet(s);
        }
        if (s->line_col > 0) {
            fwrite("\r\n", 1U, 2U, s->fp);
            s->line_col = 0;
        }
        fputs(ASC_FOOTER, s->fp);
    }
    return ferror(s->fp) ? -1 : 0;
}

static int sio_open_read_armor(STREAM_IO *s, FILE *fp)
{
    char line[128];
    int found_begin;

    s->fp = fp;
    s->armor = 1;
    s->dec_pos = 0;
    s->dec_len = 0;
    s->dec_eof = 0;

    found_begin = 0;
    while (fgets(line, (int)sizeof(line), fp) != NULL) {
        if (strncmp(line, "-----BEGIN CRYPT92 MESSAGE-----", 31) == 0) {
            found_begin = 1;
            break;
        }
    }
    if (!found_begin) return -1;

    /* Skip optional armor headers until blank line */
    while (fgets(line, (int)sizeof(line), fp) != NULL) {
        if (line[0] == '\r' || line[0] == '\n' || line[0] == '\0') {
            return 0;
        }
    }
    return -1;
}

static int sio_next_b64_char(STREAM_IO *s)
{
    int ch;
    for (;;) {
        ch = fgetc(s->fp);
        if (ch == EOF) {
            s->dec_eof = 1;
            return -1;
        }
        if (ch == '-') {
            s->dec_eof = 1;
            return -1;
        }
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            continue;
        }
        return ch;
    }
}

static int sio_read(STREAM_IO *s, c92_u8 *out, unsigned int len)
{
    unsigned int got;
    int q[4];
    int i;
    int ch;
    int pad;
    c92_u32 v;

    if (!s->armor) {
        return (int)fread(out, 1U, (size_t)len, s->fp);
    }

    got = 0U;
    while (got < len) {
        while (s->dec_pos < s->dec_len && got < len) {
            out[got++] = s->dec_buf[s->dec_pos++];
        }
        if (got >= len || s->dec_eof) {
            break;
        }
        pad = 0;
        for (i = 0; i < 4; i++) {
            ch = sio_next_b64_char(s);
            if (ch < 0) {
                if (i == 0) return (int)got;
                return -1;
            }
            if (ch == '=') {
                if (i < 2) return -1;
                q[i] = 0;
                pad++;
            } else {
                q[i] = b64_val(ch);
                if (q[i] < 0) return -1;
            }
        }
        v = ((c92_u32)q[0] << 18) | ((c92_u32)q[1] << 12) |
            ((c92_u32)q[2] << 6)  | ((c92_u32)q[3]);
        s->dec_buf[0] = (c92_u8)((v >> 16) & 0xFFUL);
        s->dec_buf[1] = (c92_u8)((v >> 8) & 0xFFUL);
        s->dec_buf[2] = (c92_u8)(v & 0xFFUL);
        s->dec_pos = 0;
        s->dec_len = 3 - pad;
        if (pad > 0) {
            s->dec_eof = 1;
        }
    }
    return (int)got;
}

/* ---------- Key derivation ---------- */

static void derive_pass_prk(const c92_u8 salt[32], const char *pass, c92_u8 prk[32])
{
    c92_u8 block[32];
    c92_u8 u[32];
    unsigned int plen;
    unsigned int iter;
    unsigned int j;

    plen = (unsigned int)strlen(pass);
    c92_hmac_sha256((const c92_u8 *)pass, plen, salt, 32U, u);
    memcpy(block, u, 32U);
    for (iter = 1U; iter < 512U; iter++) {
        c92_hmac_sha256((const c92_u8 *)pass, plen, u, 32U, u);
        for (j = 0U; j < 32U; j++) {
            block[j] = (c92_u8)(block[j] ^ u[j]);
        }
    }
    memcpy(prk, block, 32U);
    wipe_bytes(block, 32U);
    wipe_bytes(u, 32U);
}

static int is_all_zero(const c92_u8 b[32])
{
    unsigned int acc;
    unsigned int i;
    acc = 0U;
    for (i = 0U; i < 32U; i++) acc |= b[i];
    return (acc == 0U);
}

static void derive_file_key(const c92_u8 prk[32], const c92_u8 hdr[C92_HDR_SZ],
                            c92_u8 file_key[32])
{
    c92_u8 hhash[32];
    c92_sha256(hdr, C92_HDR_SZ, hhash);
    c92_hkdf_expand_label(prk, "crypt92 key", hhash, 32U, file_key, 32U);
    wipe_bytes(hhash, 32U);
}

/* ---------- UI status & repaint helpers ---------- */

static void set_status(const char *msg, int pct)
{
    RECT rc;
    lstrcpyn(g_status, msg, (int)sizeof(g_status));
    if (pct >= 0) g_progress = pct;
    if (g_hWnd != NULL) {
        SetDlgItemText(g_hWnd, IDC_STATUS, g_status);
        rc.left = 16; rc.top = 368; rc.right = 556; rc.bottom = 392;
        InvalidateRect(g_hWnd, &rc, TRUE);
        UpdateWindow(g_hWnd);
    }
}

static void update_key_info(void)
{
    char buf[128];
    char hex[20];
    c92_u8 fp[32];

    if (g_has_pub) {
        c92_sha256(g_pub, 32U, fp);
        to_hex(fp, 8U, hex);
        wsprintf(buf, "Key: %s  [PUB:%s  SEC:%s]",
                 (LPSTR)hex,
                 (LPSTR)(g_has_pub ? "OK" : "--"),
                 (LPSTR)(g_has_sec ? "OK" : "--"));
    } else {
        lstrcpy(buf, "Key: none loaded (Generate or Load .PUB / .KEY)");
    }
    SetDlgItemText(g_hWnd, IDC_KEYINFO, buf);
}

static void pump_messages(void)
{
    MSG msg;
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

/* ---------- Key file load/save (64 hex chars, easy to inspect/share) ---------- */

static int save_hex_key(const char *path, const char *label, const c92_u8 key[32])
{
    FILE *fp;
    char hex[68];
    fp = fopen(path, "wb");
    if (!fp) return -1;
    to_hex(key, 32U, hex);
    fprintf(fp, "%s\r\n%s\r\n", label, hex);
    fclose(fp);
    return 0;
}

static int load_hex_key(const char *path, c92_u8 out[32])
{
    FILE *fp;
    char line[160];
    int hi;
    int lo;
    unsigned int n;
    const char *p;

    fp = fopen(path, "rb");
    if (!fp) return -1;
    while (fgets(line, (int)sizeof(line), fp) != NULL) {
        p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (hex_nibble(*p) < 0) continue;
        n = 0U;
        while (n < 32U && p[0] && p[1]) {
            hi = hex_nibble(p[0]);
            lo = hex_nibble(p[1]);
            if (hi < 0 || lo < 0) break;
            out[n++] = (c92_u8)((hi << 4) | lo);
            p += 2;
        }
        if (n == 32U) {
            fclose(fp);
            return 0;
        }
    }
    fclose(fp);
    return -1;
}

/* ---------- Core streaming Encrypt / Decrypt ---------- */

static int do_encrypt(const char *in_path, const char *out_path,
                      int mode_pass, int armor, const char *pass)
{
    FILE *fin;
    FILE *fout;
    STREAM_IO sio;
    c92_u8 *buf;
    c92_u8 hdr[C92_HDR_SZ];
    c92_u8 eph_sk[32];
    c92_u8 eph_pub[32];
    c92_u8 shared[32];
    c92_u8 prk[32];
    c92_u8 file_key[32];
    c92_u8 nonce[12];
    c92_u8 aad[11];
    c92_u8 frame_hdr[5];
    c92_u8 tag[16];
    long total_sz;
    long done_sz;
    c92_u32 chunk_idx;
    unsigned int got;
    unsigned int next_byte_peek;
    int is_final;
    int ch_peek;
    DWORD t0;
    char msg[140];

    fin = fopen(in_path, "rb");
    if (!fin) {
        set_status("Error: Cannot open input file.", 0);
        return -1;
    }
    fseek(fin, 0L, SEEK_END);
    total_sz = ftell(fin);
    fseek(fin, 0L, SEEK_SET);
    if (total_sz < 0L) total_sz = 0L;

    fout = fopen(out_path, "wb");
    if (!fout) {
        fclose(fin);
        set_status("Error: Cannot create output file.", 0);
        return -1;
    }

    buf = (c92_u8 *)malloc((size_t)C92_CHUNK_SZ);
    if (!buf) {
        fclose(fin);
        fclose(fout);
        set_status("Error: Out of near heap memory (need 16 KB).", 0);
        return -1;
    }

    t0 = GetTickCount();
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, "C92E", 4U);
    hdr[4] = 0x01U;
    hdr[5] = mode_pass ? (c92_u8)C92_MODE_PASS : (c92_u8)C92_MODE_X25519;
    c92_rng_bytes(hdr + 40, 8U);
    put_le32(hdr + 48, (c92_u32)C92_CHUNK_SZ);

    if (mode_pass) {
        c92_rng_bytes(hdr + 8, 32U);
        derive_pass_prk(hdr + 8, pass, prk);
    } else {
        c92_rng_bytes(eph_sk, 32U);
        c92_x25519_base(eph_pub, eph_sk);
        c92_x25519(shared, eph_sk, g_pub);
        wipe_bytes(eph_sk, 32U);
        if (is_all_zero(shared)) {
            free(buf);
            fclose(fin); fclose(fout);
            set_status("Error: Invalid X25519 recipient public key.", 0);
            return -1;
        }
        memcpy(hdr + 8, eph_pub, 32U);
        c92_hkdf_extract(eph_pub, 32U, shared, 32U, prk);
        wipe_bytes(shared, 32U);
    }

    derive_file_key(prk, hdr, file_key);
    wipe_bytes(prk, 32U);

    memset(&sio, 0, sizeof(sio));
    sio.fp = fout;
    sio.armor = armor;
    if (armor) {
        fputs(ASC_HEADER, fout);
    }
    if (sio_write(&sio, hdr, C92_HDR_SZ) != 0) {
        goto io_err;
    }

    memcpy(nonce, hdr + 40, 8U);
    memcpy(aad, hdr, 6U);
    chunk_idx = 0UL;
    done_sz = 0L;
    next_byte_peek = 0U;

    for (;;) {
        got = (unsigned int)fread(buf, 1U, (size_t)C92_CHUNK_SZ, fin);
        if (ferror(fin)) goto io_err;
        if (got < C92_CHUNK_SZ) {
            is_final = 1;
        } else {
            ch_peek = fgetc(fin);
            if (ch_peek == EOF) {
                is_final = 1;
            } else {
                ungetc(ch_peek, fin);
                is_final = 0;
            }
        }
        next_byte_peek = (unsigned int)is_final;
        put_le32(nonce + 8, chunk_idx);
        put_le32(aad + 6, chunk_idx);
        aad[10] = (c92_u8)next_byte_peek;

        c92_aead_seal(file_key, nonce, aad, 11U, buf, got, buf, tag);

        put_le32(frame_hdr, (c92_u32)got);
        frame_hdr[4] = (c92_u8)next_byte_peek;
        if (sio_write(&sio, frame_hdr, 5U) != 0) goto io_err;
        if (got > 0U && sio_write(&sio, buf, got) != 0) goto io_err;
        if (sio_write(&sio, tag, 16U) != 0) goto io_err;

        done_sz += (long)got;
        chunk_idx++;
        if (total_sz > 0L) {
            set_status("Encrypting...", (int)((done_sz * 100L) / total_sz));
        }
        pump_messages();
        if (is_final) break;
    }

    if (sio_write_finish(&sio) != 0) goto io_err;

    wipe_bytes(file_key, 32U);
    wipe_bytes(buf, C92_CHUNK_SZ);
    free(buf);
    fclose(fin);
    fclose(fout);

    wsprintf(msg, "Encrypted %ld bytes (%lu chunk%s) in %lu ms.",
             done_sz, (unsigned long)chunk_idx,
             (LPSTR)((chunk_idx == 1UL) ? "" : "s"),
             (unsigned long)(GetTickCount() - t0));
    set_status(msg, 100);
    return 0;

io_err:
    wipe_bytes(file_key, 32U);
    wipe_bytes(buf, C92_CHUNK_SZ);
    free(buf);
    fclose(fin);
    fclose(fout);
    remove(out_path);
    set_status("Error: Disk write/read error during encryption.", 0);
    return -1;
}

static int do_decrypt(const char *in_path, const char *out_path, const char *pass)
{
    FILE *fin;
    FILE *fout;
    STREAM_IO sio;
    c92_u8 *buf;
    c92_u8 hdr[C92_HDR_SZ];
    c92_u8 shared[32];
    c92_u8 prk[32];
    c92_u8 file_key[32];
    c92_u8 nonce[12];
    c92_u8 aad[11];
    c92_u8 frame_hdr[5];
    c92_u8 tag[16];
    char sniff[32];
    int is_armor;
    int mode;
    long total_sz;
    long done_sz;
    c92_u32 chunk_sz;
    c92_u32 pt_len;
    c92_u32 chunk_idx;
    int flags;
    int r;
    DWORD t0;
    char msg[140];

    fin = fopen(in_path, "rb");
    if (!fin) {
        set_status("Error: Cannot open encrypted input file.", 0);
        return -1;
    }
    fseek(fin, 0L, SEEK_END);
    total_sz = ftell(fin);
    fseek(fin, 0L, SEEK_SET);
    if (total_sz < 0L) total_sz = 0L;

    memset(sniff, 0, sizeof(sniff));
    fread(sniff, 1U, 31U, fin);
    fseek(fin, 0L, SEEK_SET);
    is_armor = (strncmp(sniff, "-----BEGIN CRYPT92 MESSAGE-----", 31) == 0);

    memset(&sio, 0, sizeof(sio));
    if (is_armor) {
        if (sio_open_read_armor(&sio, fin) != 0) {
            fclose(fin);
            set_status("Error: Corrupt ASCII-armored header.", 0);
            return -1;
        }
    } else {
        sio.fp = fin;
        sio.armor = 0;
    }

    r = sio_read(&sio, hdr, C92_HDR_SZ);
    if (r != (int)C92_HDR_SZ || memcmp(hdr, "C92E", 4U) != 0 || hdr[4] != 0x01U) {
        fclose(fin);
        set_status("Error: Not a valid CRYPT92 (.C92/.ASC) file.", 0);
        return -1;
    }
    mode = (int)hdr[5];
    chunk_sz = get_le32(hdr + 48);
    if (chunk_sz == 0UL || chunk_sz > (c92_u32)C92_CHUNK_SZ) {
        fclose(fin);
        set_status("Error: Unsupported chunk size in header.", 0);
        return -1;
    }

    if (mode == (int)C92_MODE_PASS) {
        if (pass == NULL || pass[0] == '\0') {
            fclose(fin);
            set_status("Error: File requires a passphrase.", 0);
            return -1;
        }
        derive_pass_prk(hdr + 8, pass, prk);
    } else if (mode == (int)C92_MODE_X25519) {
        if (!g_has_sec) {
            fclose(fin);
            set_status("Error: Load recipient X25519 private key (.KEY) first.", 0);
            return -1;
        }
        c92_x25519(shared, g_sec, hdr + 8);
        if (is_all_zero(shared)) {
            fclose(fin);
            set_status("Error: Invalid ephemeral key in file header.", 0);
            return -1;
        }
        c92_hkdf_extract(hdr + 8, 32U, shared, 32U, prk);
        wipe_bytes(shared, 32U);
    } else {
        fclose(fin);
        set_status("Error: Unknown encryption mode.", 0);
        return -1;
    }

    derive_file_key(prk, hdr, file_key);
    wipe_bytes(prk, 32U);

    fout = fopen(out_path, "wb");
    if (!fout) {
        wipe_bytes(file_key, 32U);
        fclose(fin);
        set_status("Error: Cannot create output file.", 0);
        return -1;
    }

    buf = (c92_u8 *)malloc((size_t)C92_CHUNK_SZ);
    if (!buf) {
        wipe_bytes(file_key, 32U);
        fclose(fin); fclose(fout);
        remove(out_path);
        set_status("Error: Out of near heap memory (need 16 KB).", 0);
        return -1;
    }

    t0 = GetTickCount();
    memcpy(nonce, hdr + 40, 8U);
    memcpy(aad, hdr, 6U);
    chunk_idx = 0UL;
    done_sz = 0L;

    for (;;) {
        r = sio_read(&sio, frame_hdr, 5U);
        if (r != 5) goto auth_fail;
        pt_len = get_le32(frame_hdr);
        flags = (int)frame_hdr[4];
        if (pt_len > chunk_sz || (flags != 0 && flags != (int)C92_FLAG_FINAL)) {
            goto auth_fail;
        }
        if (pt_len > 0U) {
            r = sio_read(&sio, buf, (unsigned int)pt_len);
            if (r != (int)pt_len) goto auth_fail;
        }
        r = sio_read(&sio, tag, 16U);
        if (r != 16) goto auth_fail;

        put_le32(nonce + 8, chunk_idx);
        put_le32(aad + 6, chunk_idx);
        aad[10] = (c92_u8)flags;

        if (c92_aead_open(file_key, nonce, aad, 11U,
                          buf, (unsigned int)pt_len, tag, buf) != 0) {
            goto auth_fail;
        }
        if (pt_len > 0U && fwrite(buf, 1U, (size_t)pt_len, fout) != (size_t)pt_len) {
            goto auth_fail;
        }

        done_sz += (long)pt_len;
        chunk_idx++;
        if (total_sz > 0L) {
            int pct = (int)((done_sz * 100L) / total_sz);
            if (pct > 99) pct = 99;
            set_status("Decrypting & verifying Poly1305...", pct);
        }
        pump_messages();
        if (flags == (int)C92_FLAG_FINAL) break;
    }

    wipe_bytes(file_key, 32U);
    wipe_bytes(buf, C92_CHUNK_SZ);
    free(buf);
    fclose(fin);
    fclose(fout);

    wsprintf(msg, "Verified & decrypted %ld bytes (%lu chunk%s) in %lu ms.",
             done_sz, (unsigned long)chunk_idx,
             (LPSTR)((chunk_idx == 1UL) ? "" : "s"),
             (unsigned long)(GetTickCount() - t0));
    set_status(msg, 100);
    return 0;

auth_fail:
    wipe_bytes(file_key, 32U);
    wipe_bytes(buf, C92_CHUNK_SZ);
    free(buf);
    fclose(fin);
    fclose(fout);
    remove(out_path);
    set_status("AUTH FAILED: Wrong key/passphrase, truncated, or tampered!", 0);
    return -1;
}

/* ---------- Common file dialog helper ---------- */

static int browse_file(HWND hwnd, int save_dlg, const char *filter,
                       char *path_buf, unsigned int max_len)
{
    OPENFILENAME ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(OPENFILENAME);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = path_buf;
    ofn.nMaxFile = (DWORD)max_len;
    ofn.Flags = save_dlg
        ? (OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST)
        : (OFN_FILEMUSTEXIST | OFN_HIDEREADONLY);
    return save_dlg ? GetSaveFileName(&ofn) : GetOpenFileName(&ofn);
}

static void suggest_out_path(int is_encrypt)
{
    char in_path[128];
    char out_path[128];
    char *dot;
    int armor;

    GetDlgItemText(g_hWnd, IDC_IN_EDIT, in_path, sizeof(in_path));
    if (in_path[0] == '\0') return;
    lstrcpyn(out_path, in_path, sizeof(out_path) - 6);
    armor = (IsDlgButtonChecked(g_hWnd, IDC_FMT_ASC) == BST_CHECKED);
    dot = strrchr(out_path, '.');
    if (is_encrypt) {
        if (dot != NULL) *dot = '\0';
        lstrcat(out_path, armor ? ".ASC" : ".C92");
    } else {
        if (dot != NULL) *dot = '\0';
        lstrcat(out_path, ".DEC");
    }
    SetDlgItemText(g_hWnd, IDC_OUT_EDIT, out_path);
}

/* ---------- Win16 WndProc & WinMain ---------- */

static void draw_progress(HDC hdc)
{
    RECT rc;
    RECT fill;
    HBRUSH hbr;
    HPEN hDark;
    HPEN hLight;
    HPEN hOld;
    int w;

    rc.left = 16; rc.top = 368; rc.right = 556; rc.bottom = 392;
    hDark = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
    hLight = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    hbr = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(hdc, &rc, hbr);
    DeleteObject(hbr);

    hOld = (HPEN)SelectObject(hdc, hDark);
    MoveTo(hdc, rc.left, rc.bottom - 1);
    LineTo(hdc, rc.left, rc.top);
    LineTo(hdc, rc.right - 1, rc.top);
    SelectObject(hdc, hLight);
    MoveTo(hdc, rc.left, rc.bottom - 1);
    LineTo(hdc, rc.right - 1, rc.bottom - 1);
    LineTo(hdc, rc.right - 1, rc.top);
    SelectObject(hdc, hOld);
    DeleteObject(hDark);
    DeleteObject(hLight);

    if (g_progress > 0) {
        int pct = (g_progress > 100) ? 100 : g_progress;
        w = ((rc.right - rc.left - 4) * pct) / 100;
        if (w > 0) {
            fill.left = rc.left + 2;
            fill.top = rc.top + 2;
            fill.right = fill.left + w;
            fill.bottom = rc.bottom - 2;
            hbr = CreateSolidBrush(RGB(0, 0, 128));
            FillRect(hdc, &fill, hbr);
            DeleteObject(hbr);
        }
    }
}

static void create_controls(HWND hwnd)
{
    CreateWindow("BUTTON", "X25519 Keypair Management",
                 WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                 12, 8, 548, 86, hwnd, (HMENU)0, g_hInst, NULL);
    CreateWindow("BUTTON", "Generate Keypair...",
                 WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                 24, 28, 150, 26, hwnd, (HMENU)IDC_GENKEY, g_hInst, NULL);
    CreateWindow("BUTTON", "Load Public (.PUB)...",
                 WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                 186, 28, 160, 26, hwnd, (HMENU)IDC_LOADPUB, g_hInst, NULL);
    CreateWindow("BUTTON", "Load Private (.KEY)...",
                 WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                 358, 28, 160, 26, hwnd, (HMENU)IDC_LOADSEC, g_hInst, NULL);
    CreateWindow("STATIC", "Key: none loaded (Generate or Load .PUB / .KEY)",
                 WS_CHILD | WS_VISIBLE,
                 24, 64, 520, 20, hwnd, (HMENU)IDC_KEYINFO, g_hInst, NULL);

    CreateWindow("BUTTON", "Encryption Mode & Armor Format",
                 WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                 12, 102, 548, 96, hwnd, (HMENU)0, g_hInst, NULL);
    CreateWindow("BUTTON", "X25519 Public Key (.PUB / .KEY)",
                 WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
                 24, 124, 250, 20, hwnd, (HMENU)IDC_MODE_X25, g_hInst, NULL);
    CreateWindow("BUTTON", "Passphrase:",
                 WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                 24, 156, 110, 20, hwnd, (HMENU)IDC_MODE_PASS, g_hInst, NULL);
    CreateWindow("EDIT", "",
                 WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
                 136, 154, 210, 24, hwnd, (HMENU)IDC_PASS_EDIT, g_hInst, NULL);

    CreateWindow("BUTTON", ".C92 Binary",
                 WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
                 374, 124, 160, 20, hwnd, (HMENU)IDC_FMT_BIN, g_hInst, NULL);
    CreateWindow("BUTTON", ".ASC ASCII-Armored",
                 WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                 374, 156, 170, 20, hwnd, (HMENU)IDC_FMT_ASC, g_hInst, NULL);

    CheckRadioButton(hwnd, IDC_MODE_X25, IDC_MODE_PASS, IDC_MODE_X25);
    CheckRadioButton(hwnd, IDC_FMT_BIN, IDC_FMT_ASC, IDC_FMT_BIN);

    CreateWindow("BUTTON", "Files (16 KB ChaCha20-Poly1305 Authenticated Chunks)",
                 WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                 12, 206, 548, 102, hwnd, (HMENU)0, g_hInst, NULL);
    CreateWindow("STATIC", "Input:",
                 WS_CHILD | WS_VISIBLE,
                 24, 232, 60, 20, hwnd, (HMENU)0, g_hInst, NULL);
    CreateWindow("EDIT", "",
                 WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                 88, 228, 366, 24, hwnd, (HMENU)IDC_IN_EDIT, g_hInst, NULL);
    CreateWindow("BUTTON", "Browse...",
                 WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                 462, 228, 84, 24, hwnd, (HMENU)IDC_IN_BROWSE, g_hInst, NULL);

    CreateWindow("STATIC", "Output:",
                 WS_CHILD | WS_VISIBLE,
                 24, 268, 60, 20, hwnd, (HMENU)0, g_hInst, NULL);
    CreateWindow("EDIT", "",
                 WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                 88, 264, 366, 24, hwnd, (HMENU)IDC_OUT_EDIT, g_hInst, NULL);
    CreateWindow("BUTTON", "Browse...",
                 WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                 462, 264, 84, 24, hwnd, (HMENU)IDC_OUT_BROWSE, g_hInst, NULL);

    CreateWindow("BUTTON", "Encrypt File",
                 WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                 120, 322, 150, 32, hwnd, (HMENU)IDC_ENCRYPT, g_hInst, NULL);
    CreateWindow("BUTTON", "Decrypt File",
                 WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                 294, 322, 150, 32, hwnd, (HMENU)IDC_DECRYPT, g_hInst, NULL);

    CreateWindow("STATIC", g_status,
                 WS_CHILD | WS_VISIBLE,
                 16, 400, 540, 22, hwnd, (HMENU)IDC_STATUS, g_hInst, NULL);
}

LONG FAR PASCAL _export WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    char path[128];
    char out_path[128];
    char pass[128];
    char msgbuf[160];
    int mode_pass;
    int armor;

    switch (msg) {
    case WM_CREATE:
        create_controls(hwnd);
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        draw_progress(hdc);
        EndPaint(hwnd, &ps);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case IDC_GENKEY:
            c92_rng_bytes(g_sec, 32U);
            c92_x25519_base(g_pub, g_sec);
            g_has_pub = 1;
            g_has_sec = 1;
            update_key_info();
            lstrcpy(path, "MYKEY.PUB");
            if (browse_file(hwnd, 1, "Public Key (*.PUB)\0*.PUB\0All (*.*)\0*.*\0", path, sizeof(path))) {
                save_hex_key(path, "CRYPT92 X25519 PUBLIC KEY", g_pub);
            }
            lstrcpy(path, "MYKEY.KEY");
            if (browse_file(hwnd, 1, "Private Key (*.KEY)\0*.KEY\0All (*.*)\0*.*\0", path, sizeof(path))) {
                save_hex_key(path, "CRYPT92 X25519 PRIVATE KEY", g_sec);
            }
            set_status("Generated X25519 keypair. Keep .KEY secret, share .PUB!", 0);
            return 0;

        case IDC_LOADPUB:
            path[0] = '\0';
            if (browse_file(hwnd, 0, "Public Key (*.PUB)\0*.PUB\0All (*.*)\0*.*\0", path, sizeof(path))) {
                if (load_hex_key(path, g_pub) == 0) {
                    g_has_pub = 1;
                    update_key_info();
                    wsprintf(msgbuf, "Loaded public key from %s.", (LPSTR)path);
                    set_status(msgbuf, 0);
                } else {
                    set_status("Error: Invalid .PUB key file.", 0);
                }
            }
            return 0;

        case IDC_LOADSEC:
            path[0] = '\0';
            if (browse_file(hwnd, 0, "Private Key (*.KEY)\0*.KEY\0All (*.*)\0*.*\0", path, sizeof(path))) {
                if (load_hex_key(path, g_sec) == 0) {
                    c92_x25519_base(g_pub, g_sec);
                    g_has_sec = 1;
                    g_has_pub = 1;
                    update_key_info();
                    wsprintf(msgbuf, "Loaded private key from %s.", (LPSTR)path);
                    set_status(msgbuf, 0);
                } else {
                    set_status("Error: Invalid .KEY private key file.", 0);
                }
            }
            return 0;

        case IDC_IN_BROWSE:
            path[0] = '\0';
            if (browse_file(hwnd, 0, "All Files (*.*)\0*.*\0Encrypted (*.C92;*.ASC)\0*.C92;*.ASC\0", path, sizeof(path))) {
                SetDlgItemText(hwnd, IDC_IN_EDIT, path);
                suggest_out_path(1);
            }
            return 0;

        case IDC_OUT_BROWSE:
            GetDlgItemText(hwnd, IDC_OUT_EDIT, path, sizeof(path));
            if (browse_file(hwnd, 1, "All Files (*.*)\0*.*\0CRYPT92 (*.C92;*.ASC)\0*.C92;*.ASC\0", path, sizeof(path))) {
                SetDlgItemText(hwnd, IDC_OUT_EDIT, path);
            }
            return 0;

        case IDC_ENCRYPT:
            GetDlgItemText(hwnd, IDC_IN_EDIT, path, sizeof(path));
            GetDlgItemText(hwnd, IDC_OUT_EDIT, out_path, sizeof(out_path));
            if (path[0] == '\0' || out_path[0] == '\0') {
                set_status("Error: Specify both Input and Output file paths.", 0);
                return 0;
            }
            mode_pass = (IsDlgButtonChecked(hwnd, IDC_MODE_PASS) == BST_CHECKED);
            armor = (IsDlgButtonChecked(hwnd, IDC_FMT_ASC) == BST_CHECKED);
            pass[0] = '\0';
            if (mode_pass) {
                GetDlgItemText(hwnd, IDC_PASS_EDIT, pass, sizeof(pass));
                if (pass[0] == '\0') {
                    set_status("Error: Enter a passphrase first.", 0);
                    return 0;
                }
            } else if (!g_has_pub) {
                set_status("Error: Generate or load an X25519 .PUB key first.", 0);
                return 0;
            }
            SetCursor(LoadCursor(NULL, IDC_WAIT));
            do_encrypt(path, out_path, mode_pass, armor, pass);
            wipe_bytes(pass, (unsigned int)sizeof(pass));
            SetCursor(LoadCursor(NULL, IDC_ARROW));
            return 0;

        case IDC_DECRYPT:
            GetDlgItemText(hwnd, IDC_IN_EDIT, path, sizeof(path));
            GetDlgItemText(hwnd, IDC_OUT_EDIT, out_path, sizeof(out_path));
            if (path[0] == '\0' || out_path[0] == '\0') {
                set_status("Error: Specify both Input and Output file paths.", 0);
                return 0;
            }
            GetDlgItemText(hwnd, IDC_PASS_EDIT, pass, sizeof(pass));
            SetCursor(LoadCursor(NULL, IDC_WAIT));
            do_decrypt(path, out_path, pass);
            wipe_bytes(pass, (unsigned int)sizeof(pass));
            SetCursor(LoadCursor(NULL, IDC_ARROW));
            return 0;
        }
        break;

    case WM_DESTROY:
        wipe_bytes(g_sec, 32U);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    MSG msg;
    int sx;
    int sy;

    (void)lpCmd;
    g_hInst = hInst;
    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInst;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = APP_CLASS;
        if (!RegisterClass(&wc)) {
            return 1;
        }
    }

    sx = (GetSystemMetrics(SM_CXSCREEN) - 580) / 2;
    sy = (GetSystemMetrics(SM_CYSCREEN) - 460) / 2;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;

    g_hWnd = CreateWindow(APP_CLASS, APP_TITLE,
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                          sx, sy, 580, 460,
                          NULL, NULL, hInst, NULL);
    if (!g_hWnd) {
        return 1;
    }

    ShowWindow(g_hWnd, nShow);
    UpdateWindow(g_hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
