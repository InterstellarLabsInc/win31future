/*
 * VAULT92.EXE - RFC 6238 TOTP Authenticator & ChaCha20-Poly1305 Vault
 *
 * Features:
 *   - Pure ANSI C89 SHA-1 (FIPS 180-4) + HMAC-SHA1 (RFC 2104)
 *   - RFC 4648 Base32 decoder (case-insensitive, skips spaces/'=')
 *   - RFC 6238 6-digit TOTP synced to DOS RTC (INT 21h AH=2Ah/2Ch)
 *   - Master-password ChaCha20-Poly1305 encrypted vault (C:\TMP\VAULT92.BIN)
 *     using iterated SHA-256 KDF + random 16B salt + random 12B nonce + AAD
 *   - Masked ES_PASSWORD master password box (wiped on lock/destroy)
 *   - 30-second countdown progress bar + 15-second clipboard auto-clear timer
 *   - Optional tls92 encrypted ciphertext blob sync endpoint
 *   - SELFTEST CLI mode writing C:\TMP\VLT_TEST.TXT
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "crypto92.h"
#include "net92.h"
#include "tls92.h"

#define ID_LIST_ENTRIES   101
#define ID_EDIT_MASTER    102
#define ID_BTN_UNLOCK     103
#define ID_BTN_SAVE       104
#define ID_BTN_LOCK       105
#define ID_EDIT_LABEL     106
#define ID_EDIT_USER      107
#define ID_EDIT_SECRET    108
#define ID_BTN_ADD_TOTP   109
#define ID_BTN_ADD_PASS   110
#define ID_BTN_DELETE     111
#define ID_BTN_COPY_TOTP  112
#define ID_BTN_COPY_SEC   113
#define ID_BTN_TZ_MINUS   114
#define ID_BTN_TZ_PLUS    115
#define ID_EDIT_URL       116
#define ID_BTN_SYNC       117
#define ID_BTN_REVEAL     118

#define IDT_TICK          1
#define MAX_ENTRIES       12
#define ENTRY_TYPE_TOTP   1
#define ENTRY_TYPE_PASS   2
#define VAULT_PATH        "C:\\TMP\\VAULT92.BIN"
#define VAULT_MAGIC       "VLT92\x01"
#define VAULT_HDR_LEN     36U
#define VAULT_TAG_LEN     16U
#define KDF_ROUNDS        512
#define CLIP_CLEAR_SECS   15

typedef struct tagVENTRY {
    unsigned char type;
    char label[24];
    char user[24];
    char secret[48];
} VENTRY;

typedef struct tagSHA1_CTX {
    c92_u32 h[5];
    c92_u32 count_lo;
    c92_u32 count_hi;
    c92_u8  buf[64];
} SHA1_CTX;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hList;
static HWND      g_hEditMaster;
static HWND      g_hEditLabel;
static HWND      g_hEditUser;
static HWND      g_hEditSecret;
static HWND      g_hEditUrl;
static HFONT     g_hFontUI;
static HFONT     g_hFontBig;
static HFONT     g_hFontMono;

static VENTRY    g_entries[MAX_ENTRIES];
static int       g_count = 0;
static int       g_sel = 0;
static int       g_unlocked = 1;
static int       g_reveal = 0;
static int       g_tz_offset = 0;
static int       g_clip_secs = 0;
static int       g_last_rem = -1;
static int       g_subtick = 0;
static c92_u32   g_last_step = 0xFFFFFFFFUL;
static char      g_cur_code[12];
static char      g_status[112];
static char      g_time_str[40];
static char      g_url[96];

/* Scratch near buffer for vault seal/open (kept modest for DGROUP) */
static c92_u8    g_pt_buf[MAX_ENTRIES * sizeof(VENTRY) + 16];
static c92_u8    g_ct_buf[MAX_ENTRIES * sizeof(VENTRY) + 64];

static c92_u32 rotl32(c92_u32 x, int n)
{
    return (x << n) | (x >> (32 - n));
}

static void sha1_transform(SHA1_CTX *ctx, const c92_u8 block[64])
{
    c92_u32 w[80];
    c92_u32 a, b, c, d, e, f, k, tmp;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((c92_u32)block[i * 4] << 24) |
               ((c92_u32)block[i * 4 + 1] << 16) |
               ((c92_u32)block[i * 4 + 2] << 8) |
               ((c92_u32)block[i * 4 + 3]);
    }
    for (i = 16; i < 80; i++) {
        w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    a = ctx->h[0];
    b = ctx->h[1];
    c = ctx->h[2];
    d = ctx->h[3];
    e = ctx->h[4];

    for (i = 0; i < 80; i++) {
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999UL;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1UL;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCUL;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6UL;
        }
        tmp = rotl32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl32(b, 30);
        b = a;
        a = tmp;
    }

    ctx->h[0] += a;
    ctx->h[1] += b;
    ctx->h[2] += c;
    ctx->h[3] += d;
    ctx->h[4] += e;
}

static void sha1_init(SHA1_CTX *ctx)
{
    ctx->h[0] = 0x67452301UL;
    ctx->h[1] = 0xEFCDAB89UL;
    ctx->h[2] = 0x98BADCFEUL;
    ctx->h[3] = 0x10325476UL;
    ctx->h[4] = 0xC3D2E1F0UL;
    ctx->count_lo = 0;
    ctx->count_hi = 0;
}

static void sha1_update(SHA1_CTX *ctx, const c92_u8 *data, unsigned int len)
{
    unsigned int idx;
    unsigned int i;

    idx = (unsigned int)((ctx->count_lo >> 3) & 63U);
    ctx->count_lo += ((c92_u32)len << 3);
    if (ctx->count_lo < ((c92_u32)len << 3)) ctx->count_hi++;
    ctx->count_hi += ((c92_u32)len >> 29);

    for (i = 0; i < len; i++) {
        ctx->buf[idx++] = data[i];
        if (idx == 64U) {
            sha1_transform(ctx, ctx->buf);
            idx = 0;
        }
    }
}

static void sha1_final(SHA1_CTX *ctx, c92_u8 out[20])
{
    c92_u8 pad[64];
    c92_u8 len_bytes[8];
    unsigned int idx;
    unsigned int pad_len;
    int i;

    len_bytes[0] = (c92_u8)((ctx->count_hi >> 24) & 0xFF);
    len_bytes[1] = (c92_u8)((ctx->count_hi >> 16) & 0xFF);
    len_bytes[2] = (c92_u8)((ctx->count_hi >> 8) & 0xFF);
    len_bytes[3] = (c92_u8)(ctx->count_hi & 0xFF);
    len_bytes[4] = (c92_u8)((ctx->count_lo >> 24) & 0xFF);
    len_bytes[5] = (c92_u8)((ctx->count_lo >> 16) & 0xFF);
    len_bytes[6] = (c92_u8)((ctx->count_lo >> 8) & 0xFF);
    len_bytes[7] = (c92_u8)(ctx->count_lo & 0xFF);

    idx = (unsigned int)((ctx->count_lo >> 3) & 63U);
    pad_len = (idx < 56U) ? (56U - idx) : (120U - idx);
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    sha1_update(ctx, pad, pad_len);
    sha1_update(ctx, len_bytes, 8);

    for (i = 0; i < 5; i++) {
        out[i * 4]     = (c92_u8)((ctx->h[i] >> 24) & 0xFF);
        out[i * 4 + 1] = (c92_u8)((ctx->h[i] >> 16) & 0xFF);
        out[i * 4 + 2] = (c92_u8)((ctx->h[i] >> 8) & 0xFF);
        out[i * 4 + 3] = (c92_u8)(ctx->h[i] & 0xFF);
    }
}

static void hmac_sha1(const c92_u8 *key, unsigned int klen,
                      const c92_u8 *msg, unsigned int mlen,
                      c92_u8 out[20])
{
    c92_u8 kpad[64];
    c92_u8 ipad[64];
    c92_u8 opad[64];
    c92_u8 inner[20];
    SHA1_CTX ctx;
    unsigned int i;

    memset(kpad, 0, 64);
    if (klen > 64U) {
        sha1_init(&ctx);
        sha1_update(&ctx, key, klen);
        sha1_final(&ctx, kpad);
    } else if (klen > 0) {
        memcpy(kpad, key, klen);
    }
    for (i = 0; i < 64U; i++) {
        ipad[i] = (c92_u8)(kpad[i] ^ 0x36);
        opad[i] = (c92_u8)(kpad[i] ^ 0x5C);
    }
    sha1_init(&ctx);
    sha1_update(&ctx, ipad, 64U);
    sha1_update(&ctx, msg, mlen);
    sha1_final(&ctx, inner);

    sha1_init(&ctx);
    sha1_update(&ctx, opad, 64U);
    sha1_update(&ctx, inner, 20U);
    sha1_final(&ctx, out);

    memset(kpad, 0, 64);
    memset(ipad, 0, 64);
    memset(opad, 0, 64);
}

static int base32_decode(const char *src, c92_u8 *out, int out_cap)
{
    unsigned long bits;
    int bit_cnt;
    int o;
    int v;
    char ch;

    bits = 0;
    bit_cnt = 0;
    o = 0;
    while (*src) {
        ch = *src++;
        if (ch == ' ' || ch == '-' || ch == '=' || ch == '\t' || ch == '\r' || ch == '\n') {
            continue;
        }
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        if (ch >= 'A' && ch <= 'Z') {
            v = (int)(ch - 'A');
        } else if (ch >= '2' && ch <= '7') {
            v = (int)(ch - '2') + 26;
        } else {
            return -1;
        }
        bits = (bits << 5) | (unsigned long)(v & 31);
        bit_cnt += 5;
        if (bit_cnt >= 8) {
            bit_cnt -= 8;
            if (o < out_cap) {
                out[o++] = (c92_u8)((bits >> bit_cnt) & 0xFF);
            }
        }
    }
    return o;
}

/* RFC 6238 6-digit TOTP using 32-bit counter (hi=0, lo=step) */
static unsigned long totp_compute(const c92_u8 *key, int klen, c92_u32 step)
{
    c92_u8 ctr[8];
    c92_u8 digest[20];
    int off;
    unsigned long code;

    ctr[0] = 0; ctr[1] = 0; ctr[2] = 0; ctr[3] = 0;
    ctr[4] = (c92_u8)((step >> 24) & 0xFF);
    ctr[5] = (c92_u8)((step >> 16) & 0xFF);
    ctr[6] = (c92_u8)((step >> 8) & 0xFF);
    ctr[7] = (c92_u8)(step & 0xFF);

    hmac_sha1(key, (unsigned int)klen, ctr, 8, digest);
    off = digest[19] & 0x0F;
    code = (((unsigned long)(digest[off] & 0x7F)) << 24) |
           (((unsigned long)digest[off + 1]) << 16) |
           (((unsigned long)digest[off + 2]) << 8) |
           ((unsigned long)digest[off + 3]);
    memset(digest, 0, sizeof(digest));
    return code % 1000000UL;
}

static int is_leap_year(unsigned int y)
{
    return ((y % 4U == 0U) && (y % 100U != 0U)) || (y % 400U == 0U);
}

static c92_u32 dos_rtc_unix_epoch(int tz_hours, char *out_str, int *out_rem)
{
    static const unsigned char mdays[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    unsigned int yr;
    unsigned char mo;
    unsigned char dy;
    unsigned char hr;
    unsigned char mn;
    unsigned char sc;
    unsigned long days;
    unsigned int y;
    unsigned int m;
    long epoch;
    long tz_sec;

    yr = 2026; mo = 12; dy = 28; hr = 0; mn = 0; sc = 0;
    _asm {
        mov ah, 2Ah
        int 21h
        mov yr, cx
        mov mo, dh
        mov dy, dl
        mov ah, 2Ch
        int 21h
        mov hr, ch
        mov mn, cl
        mov sc, dh
    }
    if (out_str) {
        sprintf(out_str, "%04u-%02u-%02u %02u:%02u:%02u (TZ %+d)",
                yr, (unsigned int)mo, (unsigned int)dy,
                (unsigned int)hr, (unsigned int)mn, (unsigned int)sc,
                tz_hours);
    }
    if (yr < 1970U) yr = 1970U;
    days = 0UL;
    for (y = 1970U; y < yr; y++) {
        days += is_leap_year(y) ? 366UL : 365UL;
    }
    for (m = 1U; m < (unsigned int)mo && m <= 12U; m++) {
        days += (unsigned long)mdays[m - 1];
        if (m == 2U && is_leap_year(yr)) days += 1UL;
    }
    if (dy > 0) days += (unsigned long)(dy - 1U);

    epoch = (long)(days * 86400UL + (unsigned long)hr * 3600UL +
                   (unsigned long)mn * 60UL + (unsigned long)sc);
    tz_sec = (long)tz_hours * 3600L;
    epoch -= tz_sec;
    if (epoch < 0L) epoch = 0L;
    if (out_rem) {
        *out_rem = 30 - (int)((unsigned long)epoch % 30UL);
    }
    return (c92_u32)epoch;
}

static void derive_vault_key(const char *pass, const c92_u8 salt[16], c92_u8 out_key[32])
{
    c92_u8 buf[96];
    C92_SHA256 ctx;
    unsigned int plen;
    int r;

    plen = (unsigned int)strlen(pass);
    if (plen > 64U) plen = 64U;

    c92_sha256_init(&ctx);
    c92_sha256_update(&ctx, salt, 16);
    c92_sha256_update(&ctx, pass, plen);
    c92_sha256_update(&ctx, "VAULT92-KDF-V1", 14);
    c92_sha256_final(&ctx, out_key);

    for (r = 0; r < KDF_ROUNDS; r++) {
        memcpy(buf, out_key, 32);
        memcpy(buf + 32, salt, 16);
        buf[48] = (c92_u8)(r & 0xFF);
        buf[49] = (c92_u8)((r >> 8) & 0xFF);
        c92_sha256(buf, 50, out_key);
    }
    memset(buf, 0, sizeof(buf));
}

static void seed_demo_entries(void)
{
    memset(g_entries, 0, sizeof(g_entries));
    g_count = 3;

    g_entries[0].type = ENTRY_TYPE_TOTP;
    lstrcpy(g_entries[0].label, "RFC6238 Demo");
    lstrcpy(g_entries[0].user, "test@1992.lab");
    lstrcpy(g_entries[0].secret, "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ");

    g_entries[1].type = ENTRY_TYPE_TOTP;
    lstrcpy(g_entries[1].label, "Win31 Cloud");
    lstrcpy(g_entries[1].user, "admin");
    lstrcpy(g_entries[1].secret, "JBSWY3DPEHPK3PXP");

    g_entries[2].type = ENTRY_TYPE_PASS;
    lstrcpy(g_entries[2].label, "BBS SysOp Login");
    lstrcpy(g_entries[2].user, "sysop");
    lstrcpy(g_entries[2].secret, "Turbo1992!Vault");

    g_sel = 0;
}

static void refresh_listbox(void)
{
    int i;
    char line[64];

    if (!g_hList) return;
    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    if (!g_unlocked) {
        SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)"[VAULT LOCKED]");
        return;
    }
    for (i = 0; i < g_count; i++) {
        wsprintf(line, "[%s] %s (%s)",
                 (LPSTR)((g_entries[i].type == ENTRY_TYPE_TOTP) ? "2FA" : "PWD"),
                 (LPSTR)g_entries[i].label,
                 (LPSTR)g_entries[i].user);
        SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)line);
    }
    if (g_count > 0) {
        if (g_sel >= g_count) g_sel = g_count - 1;
        if (g_sel < 0) g_sel = 0;
        SendMessage(g_hList, LB_SETCURSEL, (WPARAM)g_sel, 0L);
    }
}

static void update_totp_display(void)
{
    c92_u32 epoch;
    c92_u32 step;
    int rem;
    c92_u8 key[40];
    int klen;
    unsigned long code;

    epoch = dos_rtc_unix_epoch(g_tz_offset, g_time_str, &rem);
    step = epoch / 30UL;
    g_last_rem = rem;
    g_last_step = step;

    if (!g_unlocked || g_count == 0 || g_sel < 0 || g_sel >= g_count) {
        lstrcpy(g_cur_code, "--- ---");
        return;
    }
    if (g_entries[g_sel].type == ENTRY_TYPE_TOTP) {
        klen = base32_decode(g_entries[g_sel].secret, key, sizeof(key));
        if (klen > 0) {
            code = totp_compute(key, klen, step);
            sprintf(g_cur_code, "%03lu %03lu", code / 1000UL, code % 1000UL);
        } else {
            lstrcpy(g_cur_code, "BAD B32");
        }
        memset(key, 0, sizeof(key));
    } else {
        if (g_reveal) {
            lstrcpyn(g_cur_code, g_entries[g_sel].secret, 11);
        } else {
            lstrcpy(g_cur_code, "*******");
        }
    }
}

static int seal_vault_to_mem(const char *pass, unsigned int *out_len)
{
    c92_u8 salt[16];
    c92_u8 nonce[12];
    c92_u8 key[32];
    c92_u8 hdr[VAULT_HDR_LEN];
    c92_u8 tag[VAULT_TAG_LEN];
    unsigned int pt_len;
    int rc;

    c92_rng_bytes(salt, 16);
    c92_rng_bytes(nonce, 12);
    derive_vault_key(pass, salt, key);

    g_pt_buf[0] = (c92_u8)g_count;
    g_pt_buf[1] = 0;
    pt_len = 2U + (unsigned int)g_count * (unsigned int)sizeof(VENTRY);
    if (g_count > 0) {
        memcpy(g_pt_buf + 2, g_entries, (unsigned int)g_count * sizeof(VENTRY));
    }

    memcpy(hdr, VAULT_MAGIC, 6);
    memcpy(hdr + 6, salt, 16);
    memcpy(hdr + 22, nonce, 12);
    hdr[34] = (c92_u8)((pt_len >> 8) & 0xFF);
    hdr[35] = (c92_u8)(pt_len & 0xFF);

    rc = c92_aead_seal(key, nonce, hdr, VAULT_HDR_LEN,
                       g_pt_buf, pt_len, g_ct_buf + VAULT_HDR_LEN, tag);
    memset(key, 0, sizeof(key));
    memset(g_pt_buf, 0, pt_len);
    if (rc != 0) return -1;

    memcpy(g_ct_buf, hdr, VAULT_HDR_LEN);
    memcpy(g_ct_buf + VAULT_HDR_LEN + pt_len, tag, VAULT_TAG_LEN);
    *out_len = VAULT_HDR_LEN + pt_len + VAULT_TAG_LEN;
    return 0;
}

static int open_vault_from_mem(const char *pass, const c92_u8 *blob, unsigned int blen)
{
    c92_u8 key[32];
    c92_u8 hdr[VAULT_HDR_LEN];
    unsigned int pt_len;
    int cnt;
    int rc;

    if (blen < VAULT_HDR_LEN + VAULT_TAG_LEN + 2U) return -1;
    memcpy(hdr, blob, VAULT_HDR_LEN);
    if (memcmp(hdr, VAULT_MAGIC, 6) != 0) return -2;
    pt_len = ((unsigned int)hdr[34] << 8) | (unsigned int)hdr[35];
    if (VAULT_HDR_LEN + pt_len + VAULT_TAG_LEN != blen || pt_len > sizeof(g_pt_buf)) return -3;

    derive_vault_key(pass, hdr + 6, key);
    rc = c92_aead_open(key, hdr + 22, hdr, VAULT_HDR_LEN,
                       blob + VAULT_HDR_LEN, pt_len,
                       blob + VAULT_HDR_LEN + pt_len, g_pt_buf);
    memset(key, 0, sizeof(key));
    if (rc != 0) {
        memset(g_pt_buf, 0, sizeof(g_pt_buf));
        return -4;
    }
    cnt = (int)g_pt_buf[0];
    if (cnt < 0 || cnt > MAX_ENTRIES ||
        2U + (unsigned int)cnt * (unsigned int)sizeof(VENTRY) != pt_len) {
        memset(g_pt_buf, 0, sizeof(g_pt_buf));
        return -5;
    }
    memset(g_entries, 0, sizeof(g_entries));
    if (cnt > 0) {
        memcpy(g_entries, g_pt_buf + 2, (unsigned int)cnt * sizeof(VENTRY));
    }
    g_count = cnt;
    g_sel = 0;
    memset(g_pt_buf, 0, sizeof(g_pt_buf));
    return 0;
}

static void do_save_vault(void)
{
    char pass[64];
    unsigned int blob_len;
    HFILE hf;

    GetWindowText(g_hEditMaster, pass, sizeof(pass));
    if (pass[0] == '\0') {
        lstrcpy(g_status, "Enter Master Password first to encrypt vault");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (seal_vault_to_mem(pass, &blob_len) != 0) {
        memset(pass, 0, sizeof(pass));
        lstrcpy(g_status, "AEAD seal failed");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    memset(pass, 0, sizeof(pass));
    hf = _lcreat(VAULT_PATH, 0);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, (LPCSTR)g_ct_buf, blob_len);
        _lclose(hf);
        wsprintf(g_status, "Saved ChaCha20-Poly1305 vault (%u B) -> %s",
                 blob_len, (LPSTR)VAULT_PATH);
    } else {
        lstrcpy(g_status, "Failed to write C:\\TMP\\VAULT92.BIN");
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void do_unlock_vault(void)
{
    char pass[64];
    HFILE hf;
    unsigned int n;
    int rc;

    GetWindowText(g_hEditMaster, pass, sizeof(pass));
    if (pass[0] == '\0') {
        lstrcpy(g_status, "Enter Master Password to unlock C:\\TMP\\VAULT92.BIN");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    hf = _lopen(VAULT_PATH, OF_READ);
    if (hf == HFILE_ERROR) {
        memset(pass, 0, sizeof(pass));
        lstrcpy(g_status, "No VAULT92.BIN yet - click Save to create encrypted vault");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    n = _lread(hf, (LPSTR)g_ct_buf, sizeof(g_ct_buf));
    _lclose(hf);
    rc = open_vault_from_mem(pass, g_ct_buf, n);
    memset(pass, 0, sizeof(pass));
    if (rc == 0) {
        g_unlocked = 1;
        g_reveal = 0;
        refresh_listbox();
        update_totp_display();
        wsprintf(g_status, "Unlocked %d entries (Poly1305 auth OK)", g_count);
    } else {
        wsprintf(g_status, "Unlock FAILED (err %d): wrong password or tampered file", rc);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void do_lock_vault(void)
{
    memset(g_entries, 0, sizeof(g_entries));
    memset(g_pt_buf, 0, sizeof(g_pt_buf));
    g_count = 0;
    g_unlocked = 0;
    g_reveal = 0;
    SetWindowText(g_hEditMaster, "");
    SetWindowText(g_hEditSecret, "");
    refresh_listbox();
    update_totp_display();
    lstrcpy(g_status, "Vault locked & memory wiped");
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void copy_with_autoclear(const char *text, const char *what)
{
    HGLOBAL hMem;
    LPSTR lp;
    int len;

    if (!text || !text[0]) return;
    len = lstrlen(text);
    hMem = GlobalAlloc(GMEM_MOVEABLE, (DWORD)(len + 1));
    if (!hMem) return;
    lp = (LPSTR)GlobalLock(hMem);
    if (!lp) {
        GlobalFree(hMem);
        return;
    }
    lstrcpy(lp, text);
    GlobalUnlock(hMem);
    if (OpenClipboard(g_hWnd)) {
        EmptyClipboard();
        SetClipboardData(CF_TEXT, hMem);
        CloseClipboard();
        g_clip_secs = CLIP_CLEAR_SECS;
        wsprintf(g_status, "Copied %s - clipboard auto-clears in %ds",
                 (LPSTR)what, CLIP_CLEAR_SECS);
    } else {
        GlobalFree(hMem);
        lstrcpy(g_status, "Clipboard busy");
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void clear_clipboard_now(void)
{
    if (OpenClipboard(g_hWnd)) {
        EmptyClipboard();
        CloseClipboard();
    }
    g_clip_secs = 0;
    lstrcpy(g_status, "Clipboard auto-cleared (15s timeout)");
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static int parse_url(const char *url, char *host, int hcap,
                     unsigned int *port, char *path, int pcap)
{
    const char *p;
    int i;
    unsigned int pv;

    *port = 443;
    p = url;
    if (strncmp(p, "https://", 8) == 0) p += 8;
    else if (strncmp(p, "http://", 7) == 0) { p += 7; *port = 80; }
    i = 0;
    while (*p && *p != ':' && *p != '/' && i < hcap - 1) host[i++] = *p++;
    host[i] = '\0';
    if (*p == ':') {
        p++; pv = 0;
        while (*p >= '0' && *p <= '9') {
            pv = pv * 10 + (unsigned int)(*p - '0');
            p++;
        }
        if (pv > 0) *port = pv;
    }
    i = 0;
    if (*p == '/') {
        while (*p && i < pcap - 1) path[i++] = *p++;
    } else {
        path[i++] = '/';
    }
    path[i] = '\0';
    return host[0] != '\0';
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void do_sync_tls(void)
{
    char pass[64];
    char host[64];
    char path[64];
    char hdr[256];
    unsigned int port;
    unsigned int blob_len;
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    int r;

    GetWindowText(g_hEditMaster, pass, sizeof(pass));
    if (pass[0] == '\0') {
        lstrcpy(g_status, "Enter Master Password before TLS encrypted blob sync");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (seal_vault_to_mem(pass, &blob_len) != 0) {
        memset(pass, 0, sizeof(pass));
        lstrcpy(g_status, "Vault seal failed");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    memset(pass, 0, sizeof(pass));

    GetWindowText(g_hEditUrl, g_url, sizeof(g_url));
    if (!parse_url(g_url, host, sizeof(host), &port, path, sizeof(path))) {
        lstrcpy(g_status, "Invalid sync URL");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK || net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, port, 5000) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_status, "Sync offline (%s:%u) - blob ready (%u B)",
                 (LPSTR)host, port, blob_len);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) != TLS92_OK) {
        wsprintf(g_status, "TLS HS err: %s", (LPSTR)tls92_global_err());
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    sprintf(hdr,
            "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/octet-stream\r\n"
            "Accept-Encoding: identity\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
            path, host, blob_len);
    r = tls92_send(tls, (const unsigned char *)hdr, (unsigned int)strlen(hdr));
    if (r >= 0) {
        r = tls92_send(tls, (const unsigned char *)g_ct_buf, blob_len);
    }
    if (r >= 0) {
        wsprintf(g_status, "TLS sync OK: %u B encrypted blob -> %s:%u",
                 blob_len, (LPSTR)host, port);
    } else {
        wsprintf(g_status, "TLS send err: %s", (LPSTR)tls92_last_err(tls));
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void run_selftest(void)
{
    c92_u8 key[32];
    int klen;
    unsigned long code59;
    unsigned long code1111;
    unsigned int blen;
    int rc_ok;
    int rc_bad;
    int rc_tamper;
    HFILE hf;
    char out[512];

    /* RFC 6238 Appendix B SHA-1 test vectors:
     * secret = "12345678901234567890" = GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ
     * T=59         -> step=1        -> 287082
     * T=1111111109 -> step=37037036 -> 081804 */
    klen = base32_decode("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", key, sizeof(key));
    code59 = (klen == 20) ? totp_compute(key, klen, 1UL) : 0UL;
    code1111 = (klen == 20) ? totp_compute(key, klen, 37037036UL) : 0UL;

    seed_demo_entries();
    rc_ok = -99;
    rc_bad = -99;
    rc_tamper = -99;
    if (seal_vault_to_mem("testpass92", &blen) == 0) {
        rc_ok = open_vault_from_mem("testpass92", g_ct_buf, blen);
        rc_bad = open_vault_from_mem("wrongpass!", g_ct_buf, blen);
        g_ct_buf[VAULT_HDR_LEN] ^= 0x40;
        rc_tamper = open_vault_from_mem("testpass92", g_ct_buf, blen);
    }

    sprintf(out,
            "VAULT92_SELFTEST\r\n"
            "B32_LEN=%d\r\n"
            "TOTP_59=%06lu EXPECT=287082\r\n"
            "TOTP_1111111109=%06lu EXPECT=081804\r\n"
            "AEAD_OK=%d BAD_PW=%d TAMPER=%d\r\n"
            "BLOB_BYTES=%u\r\n"
            "RESULT=%s\r\n",
            klen, code59, code1111, rc_ok, rc_bad, rc_tamper, blen,
            (klen == 20 && code59 == 287082UL && code1111 == 81804UL &&
             rc_ok == 0 && rc_bad != 0 && rc_tamper != 0) ? "PASS" : "FAIL");
    hf = _lcreat("C:\\TMP\\VLT_TEST.TXT", 0);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, out, (UINT)strlen(out));
        _lclose(hf);
    }
}

static void paint_ui(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH hBr;
    HPEN hPen;
    HFONT oldf;
    int bar_x, bar_y, bar_w, bar_h, fill_w;
    COLORREF bar_col;
    char line[80];

    hdc = BeginPaint(hWnd, &ps);
    oldf = SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);

    /* Top header band */
    hBr = CreateSolidBrush(RGB(18, 44, 72));
    rc.left = 0; rc.top = 0; rc.right = 710; rc.bottom = 42;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    SetTextColor(hdc, RGB(120, 224, 255));
    SelectObject(hdc, g_hFontMono);
    TextOut(hdc, 14, 7, "VAULT92  ::  RFC 6238 TOTP & ChaCha20-Poly1305 Vault", 52);
    SetTextColor(hdc, RGB(210, 232, 245));
    SelectObject(hdc, g_hFontUI);
    TextOut(hdc, 14, 24, g_time_str, lstrlen(g_time_str));

    /* Labels */
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 14, 54, "Master Password:", 16);
    TextOut(hdc, 14, 86, "Vault Entries (2FA / Password):", 31);
    TextOut(hdc, 290, 260, "Label:", 6);
    TextOut(hdc, 290, 288, "User:", 5);
    TextOut(hdc, 290, 316, "Secret/B32:", 11);
    TextOut(hdc, 14, 412, "TLS Sync URL:", 13);

    /* Big TOTP display panel */
    hBr = CreateSolidBrush(RGB(10, 20, 28));
    rc.left = 290; rc.top = 86; rc.right = 692; rc.bottom = 248;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    hPen = CreatePen(PS_SOLID, 2, RGB(40, 140, 170));
    SelectObject(hdc, hPen);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, 290, 86, 692, 248);
    DeleteObject(hPen);

    if (g_unlocked && g_count > 0 && g_sel >= 0 && g_sel < g_count) {
        SetTextColor(hdc, RGB(140, 210, 235));
        wsprintf(line, "%s  <%s>",
                 (LPSTR)g_entries[g_sel].label,
                 (LPSTR)g_entries[g_sel].user);
        TextOut(hdc, 308, 98, line, lstrlen(line));

        SetTextColor(hdc, (g_entries[g_sel].type == ENTRY_TYPE_TOTP) ?
                     RGB(80, 255, 140) : RGB(255, 220, 100));
    } else {
        SetTextColor(hdc, RGB(180, 180, 180));
        TextOut(hdc, 308, 98, "LOCKED / NO ENTRY SELECTED", 26);
        SetTextColor(hdc, RGB(140, 140, 140));
    }

    SelectObject(hdc, g_hFontBig);
    TextOut(hdc, 326, 128, g_cur_code, lstrlen(g_cur_code));
    SelectObject(hdc, g_hFontUI);

    /* 30-second countdown progress bar */
    bar_x = 308; bar_y = 196; bar_w = 364; bar_h = 18;
    hBr = CreateSolidBrush(RGB(28, 38, 48));
    rc.left = bar_x; rc.top = bar_y; rc.right = bar_x + bar_w; rc.bottom = bar_y + bar_h;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    if (g_last_rem > 10) bar_col = RGB(40, 210, 110);
    else if (g_last_rem > 5) bar_col = RGB(240, 180, 40);
    else bar_col = RGB(230, 60, 60);

    fill_w = (g_last_rem * bar_w) / 30;
    if (fill_w < 0) fill_w = 0;
    if (fill_w > bar_w) fill_w = bar_w;
    if (fill_w > 0) {
        hBr = CreateSolidBrush(bar_col);
        rc.left = bar_x; rc.top = bar_y; rc.right = bar_x + fill_w; rc.bottom = bar_y + bar_h;
        FillRect(hdc, &rc, hBr);
        DeleteObject(hBr);
    }

    SetTextColor(hdc, RGB(210, 225, 235));
    if (g_clip_secs > 0) {
        wsprintf(line, "TOTP step %lu | %ds left | Clip wipe: %ds",
                 (unsigned long)g_last_step, g_last_rem, g_clip_secs);
    } else {
        wsprintf(line, "TOTP step %lu | %ds remaining | DOS RTC synced",
                 (unsigned long)g_last_step, g_last_rem);
    }
    TextOut(hdc, 308, 222, line, lstrlen(line));

    /* Status bar */
    hBr = CreateSolidBrush(RGB(212, 216, 220));
    rc.left = 8; rc.top = 442; rc.right = 696; rc.bottom = 468;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    hPen = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
    SelectObject(hdc, hPen);
    MoveTo(hdc, 8, 442); LineTo(hdc, 696, 442);
    DeleteObject(hPen);
    SetTextColor(hdc, RGB(20, 30, 50));
    TextOut(hdc, 14, 449, g_status, lstrlen(g_status));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    int id;
    int code;
    char lbl[24];
    char usr[24];
    char sec[48];
    int rem;
    c92_u32 epoch;
    c92_u32 step;
    char copy_buf[48];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
        g_hFontMono = CreateFont(-13, 0, 0, 0, FW_BOLD, 0, 0, 0,
                                 ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                 FIXED_PITCH | FF_MODERN, "Courier");
        g_hFontBig = CreateFont(-36, 0, 0, 0, FW_BOLD, 0, 0, 0,
                                ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                FIXED_PITCH | FF_MODERN, "Courier");

        g_hEditMaster = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            118, 50, 178, 22, hWnd, (HMENU)ID_EDIT_MASTER, g_hInst, NULL);
        CreateWindow("BUTTON", "Unlock", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            304, 49, 64, 24, hWnd, (HMENU)ID_BTN_UNLOCK, g_hInst, NULL);
        CreateWindow("BUTTON", "Save Bin", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            372, 49, 72, 24, hWnd, (HMENU)ID_BTN_SAVE, g_hInst, NULL);
        CreateWindow("BUTTON", "Lock", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            448, 49, 54, 24, hWnd, (HMENU)ID_BTN_LOCK, g_hInst, NULL);
        CreateWindow("BUTTON", "TZ-", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            516, 49, 40, 24, hWnd, (HMENU)ID_BTN_TZ_MINUS, g_hInst, NULL);
        CreateWindow("BUTTON", "TZ+", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            560, 49, 40, 24, hWnd, (HMENU)ID_BTN_TZ_PLUS, g_hInst, NULL);
        CreateWindow("BUTTON", "Reveal", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            608, 49, 82, 24, hWnd, (HMENU)ID_BTN_REVEAL, g_hInst, NULL);

        g_hList = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
            14, 106, 266, 250, hWnd, (HMENU)ID_LIST_ENTRIES, g_hInst, NULL);

        CreateWindow("BUTTON", "Copy TOTP", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            14, 362, 86, 26, hWnd, (HMENU)ID_BTN_COPY_TOTP, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy Sec", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            104, 362, 86, 26, hWnd, (HMENU)ID_BTN_COPY_SEC, g_hInst, NULL);
        CreateWindow("BUTTON", "Delete", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            194, 362, 86, 26, hWnd, (HMENU)ID_BTN_DELETE, g_hInst, NULL);

        g_hEditLabel = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            366, 257, 326, 22, hWnd, (HMENU)ID_EDIT_LABEL, g_hInst, NULL);
        g_hEditUser = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            366, 285, 326, 22, hWnd, (HMENU)ID_EDIT_USER, g_hInst, NULL);
        g_hEditSecret = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            366, 313, 326, 22, hWnd, (HMENU)ID_EDIT_SECRET, g_hInst, NULL);

        CreateWindow("BUTTON", "+ Add TOTP (B32)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            366, 344, 156, 28, hWnd, (HMENU)ID_BTN_ADD_TOTP, g_hInst, NULL);
        CreateWindow("BUTTON", "+ Add Password", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            532, 344, 160, 28, hWnd, (HMENU)ID_BTN_ADD_PASS, g_hInst, NULL);

        g_hEditUrl = CreateWindow("EDIT", "https://example.com/vault/sync",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            104, 408, 480, 22, hWnd, (HMENU)ID_EDIT_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Sync TLS Blob", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            592, 406, 100, 26, hWnd, (HMENU)ID_BTN_SYNC, g_hInst, NULL);

        seed_demo_entries();
        refresh_listbox();
        update_totp_display();
        lstrcpy(g_status, "Ready (3 demo entries loaded; set Master Password to save VAULT92.BIN)");
        SetTimer(hWnd, IDT_TICK, 500, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == IDT_TICK) {
            g_subtick++;
            if (g_clip_secs > 0 && (g_subtick & 1) == 0) {
                g_clip_secs--;
                if (g_clip_secs == 0) {
                    clear_clipboard_now();
                }
            }
            epoch = dos_rtc_unix_epoch(g_tz_offset, g_time_str, &rem);
            step = epoch / 30UL;
            if (step != g_last_step || rem != g_last_rem) {
                update_totp_display();
                InvalidateRect(hWnd, NULL, FALSE);
            }
        }
        return 0;

    case WM_COMMAND:
        id = (int)wParam;
        code = HIWORD(lParam);
        if (id == ID_LIST_ENTRIES && code == LBN_SELCHANGE) {
            g_sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
            g_reveal = 0;
            update_totp_display();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_UNLOCK) {
            do_unlock_vault();
        } else if (id == ID_BTN_SAVE) {
            do_save_vault();
        } else if (id == ID_BTN_LOCK) {
            do_lock_vault();
        } else if (id == ID_BTN_TZ_MINUS) {
            if (g_tz_offset > -12) g_tz_offset--;
            update_totp_display();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_TZ_PLUS) {
            if (g_tz_offset < 12) g_tz_offset++;
            update_totp_display();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_REVEAL) {
            g_reveal = !g_reveal;
            update_totp_display();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_ADD_TOTP || id == ID_BTN_ADD_PASS) {
            if (!g_unlocked) {
                lstrcpy(g_status, "Unlock vault first");
                InvalidateRect(hWnd, NULL, FALSE);
                return 0;
            }
            if (g_count >= MAX_ENTRIES) {
                lstrcpy(g_status, "Vault full (max 12 entries)");
                InvalidateRect(hWnd, NULL, FALSE);
                return 0;
            }
            GetWindowText(g_hEditLabel, lbl, sizeof(lbl));
            GetWindowText(g_hEditUser, usr, sizeof(usr));
            GetWindowText(g_hEditSecret, sec, sizeof(sec));
            if (!lbl[0] || !sec[0]) {
                lstrcpy(g_status, "Label and Secret/Base32 required");
                InvalidateRect(hWnd, NULL, FALSE);
                return 0;
            }
            g_entries[g_count].type = (id == ID_BTN_ADD_TOTP) ? ENTRY_TYPE_TOTP : ENTRY_TYPE_PASS;
            lstrcpyn(g_entries[g_count].label, lbl, 23);
            lstrcpyn(g_entries[g_count].user, usr, 23);
            lstrcpyn(g_entries[g_count].secret, sec, 47);
            memset(sec, 0, sizeof(sec));
            SetWindowText(g_hEditSecret, "");
            g_sel = g_count;
            g_count++;
            refresh_listbox();
            update_totp_display();
            lstrcpy(g_status, "Entry added - click Save Bin to encrypt to VAULT92.BIN");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_DELETE) {
            if (g_unlocked && g_count > 0 && g_sel >= 0 && g_sel < g_count) {
                int i;
                for (i = g_sel; i < g_count - 1; i++) {
                    g_entries[i] = g_entries[i + 1];
                }
                memset(&g_entries[g_count - 1], 0, sizeof(VENTRY));
                g_count--;
                refresh_listbox();
                update_totp_display();
                lstrcpy(g_status, "Entry deleted");
                InvalidateRect(hWnd, NULL, FALSE);
            }
        } else if (id == ID_BTN_COPY_TOTP) {
            if (g_unlocked && g_count > 0 && g_entries[g_sel].type == ENTRY_TYPE_TOTP) {
                copy_buf[0] = g_cur_code[0];
                copy_buf[1] = g_cur_code[1];
                copy_buf[2] = g_cur_code[2];
                copy_buf[3] = g_cur_code[4];
                copy_buf[4] = g_cur_code[5];
                copy_buf[5] = g_cur_code[6];
                copy_buf[6] = '\0';
                copy_with_autoclear(copy_buf, "TOTP");
                memset(copy_buf, 0, sizeof(copy_buf));
            }
        } else if (id == ID_BTN_COPY_SEC) {
            if (g_unlocked && g_count > 0 && g_sel >= 0 && g_sel < g_count) {
                copy_with_autoclear(g_entries[g_sel].secret, "secret");
            }
        } else if (id == ID_BTN_SYNC) {
            do_sync_tls();
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_TICK);
        if (g_clip_secs > 0) {
            if (OpenClipboard(hWnd)) {
                EmptyClipboard();
                CloseClipboard();
            }
        }
        memset(g_entries, 0, sizeof(g_entries));
        memset(g_pt_buf, 0, sizeof(g_pt_buf));
        if (g_hFontUI) DeleteObject(g_hFontUI);
        if (g_hFontMono) DeleteObject(g_hFontMono);
        if (g_hFontBig) DeleteObject(g_hFontBig);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

static int far_contains(LPSTR hay, const char *ndl)
{
    int i;
    int j;
    if (!hay || !ndl) return 0;
    for (i = 0; hay[i] != '\0'; i++) {
        for (j = 0; ndl[j] != '\0'; j++) {
            if (hay[i + j] != ndl[j]) break;
        }
        if (ndl[j] == '\0') return 1;
    }
    return 0;
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;

    g_hInst = hInst;
    if (far_contains(lpCmdLine, "SELFTEST")) {
        run_selftest();
        return 0;
    }

    if (!hPrev) {
        memset(&wc, 0, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = "VAULT92CLASS";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("VAULT92CLASS",
                        "VAULT92 - TOTP & ChaCha20-Poly1305 Vault",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        CW_USEDEFAULT, CW_USEDEFAULT, 712, 504,
                        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
