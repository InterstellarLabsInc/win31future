/*
 * DROP92.EXE - End-to-End Encrypted "AirDrop 1992"
 *
 * Short pairing code -> X25519 ECDH -> HKDF-SHA256 -> ChaCha20-Poly1305
 * sealed .DRP file format + TLS 1.3 beam over tls92.
 *
 * .DRP binary format (AAD = header bytes 0..79):
 *   [0..3]   "DRP1" magic
 *   [4..7]   version=1 (u16), flags=0 (u16)
 *   [8..39]  sender X25519 ephemeral pubkey (32B)
 *   [40..47] pairing code SHA-256 tag (8B)
 *   [48..63] filename (16B NUL-padded 8.3)
 *   [64..67] payload plaintext len (u32 BE)
 *   [68..79] ChaCha20-Poly1305 nonce (12B)
 *   [80..80+len-1] ciphertext
 *   [80+len..95+len] Poly1305 tag (16B)
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "crypto92.h"
#include "net92.h"
#include "tls92.h"

#define ID_BTN_PAIR    501
#define ID_BTN_SEAL    502
#define ID_BTN_OPEN    503
#define ID_BTN_TEST    504
#define ID_BTN_BEAM    505
#define ID_EDIT_CODE   506
#define ID_EDIT_FILE   507
#define ID_EDIT_URL    508
#define IDT_RADAR      1

#define DRP_HDR_LEN    80U
#define DRP_TAG_LEN    16U
#define FILE_CAP       16384U

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEditCode;
static HWND      g_hEditFile;
static HWND      g_hEditUrl;
static HFONT     g_hFontUI;

static HGLOBAL   g_hPt;
static HGLOBAL   g_hCt;

static c92_u8    g_my_priv[32];
static c92_u8    g_my_pub[32];
static char      g_pair_code[16];
static char      g_pub_hex[20];
static char      g_file_path[64];
static char      g_url[96];
static char      g_status[112];
static char      g_last_op[112];
static unsigned long g_last_drp_len = 0;
static int       g_radar_step = 0;

static void bytes_to_hex(const c92_u8 *src, int n, char *out)
{
    static const char hx[] = "0123456789ABCDEF";
    int i;
    for (i = 0; i < n; i++) {
        out[i * 2]     = hx[(src[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hx[src[i] & 0x0F];
    }
    out[n * 2] = '\0';
}

static void wr_be32(c92_u8 *p, unsigned long v)
{
    p[0] = (c92_u8)((v >> 24) & 0xFF);
    p[1] = (c92_u8)((v >> 16) & 0xFF);
    p[2] = (c92_u8)((v >> 8) & 0xFF);
    p[3] = (c92_u8)(v & 0xFF);
}

static unsigned long rd_be32(const c92_u8 *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8)  | (unsigned long)p[3];
}

static void derive_drop_key(const c92_u8 shared[32],
                            const char *pair_code,
                            c92_u8 out_key[32],
                            c92_u8 out_pair_tag[8])
{
    c92_u8 salt[32];
    c92_u8 prk[32];

    c92_sha256(pair_code, (unsigned int)strlen(pair_code), salt);
    memcpy(out_pair_tag, salt, 8);
    c92_hkdf_extract(salt, 32, shared, 32, prk);
    c92_hkdf_expand_label(prk, "drp92 key", salt, 8, out_key, 32);
}

static void new_pairing_identity(void)
{
    c92_u8 rnd[4];
    unsigned int a;
    unsigned int b;

    c92_rng_bytes(g_my_priv, 32);
    c92_x25519_base(g_my_pub, g_my_priv);
    bytes_to_hex(g_my_pub, 8, g_pub_hex);

    c92_rng_bytes(rnd, 4);
    a = ((unsigned int)rnd[0] * 256U + rnd[1]) % 1000U;
    b = ((unsigned int)rnd[2] * 256U + rnd[3]) % 1000U;
    sprintf(g_pair_code, "%03u-%03u", a, b);

    if (g_hEditCode) {
        SetWindowText(g_hEditCode, g_pair_code);
    }
    wsprintf(g_status, "New X25519 keypair ready | Code: %s | FP: %s",
             (LPSTR)g_pair_code, (LPSTR)g_pub_hex);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static c92_u8    g_pt_near[1024];
static c92_u8    g_ct_near[1024];

static int seal_drp_mem(const c92_u8 *peer_pub,
                        const c92_u8 *sender_priv,
                        const c92_u8 *sender_pub,
                        const char *pair_code,
                        const char *fname,
                        const c92_u8 FAR *pt_far,
                        unsigned int pt_len,
                        c92_u8 FAR *drp_far,
                        unsigned int *out_drp_len)
{
    c92_u8 shared[32];
    c92_u8 key[32];
    c92_u8 pair_tag[8];
    c92_u8 hdr[DRP_HDR_LEN];
    c92_u8 tag[DRP_TAG_LEN];
    unsigned int i;
    int rc;

    if (pt_len > sizeof(g_pt_near)) {
        pt_len = sizeof(g_pt_near);
    }
    c92_x25519(shared, sender_priv, peer_pub);
    derive_drop_key(shared, pair_code, key, pair_tag);

    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'D'; hdr[1] = 'R'; hdr[2] = 'P'; hdr[3] = '1';
    hdr[4] = 0; hdr[5] = 1;
    memcpy(hdr + 8, sender_pub, 32);
    memcpy(hdr + 40, pair_tag, 8);
    lstrcpyn((char *)(hdr + 48), fname, 15);
    wr_be32(hdr + 64, (unsigned long)pt_len);
    c92_rng_bytes(hdr + 68, 12);

    for (i = 0; i < pt_len; i++) g_pt_near[i] = pt_far[i];
    rc = c92_aead_seal(key, hdr + 68, hdr, DRP_HDR_LEN, g_pt_near, pt_len, g_ct_near, tag);
    if (rc != 0) {
        return -1;
    }

    for (i = 0; i < DRP_HDR_LEN; i++) drp_far[i] = hdr[i];
    for (i = 0; i < pt_len; i++) drp_far[DRP_HDR_LEN + i] = g_ct_near[i];
    for (i = 0; i < DRP_TAG_LEN; i++) drp_far[DRP_HDR_LEN + pt_len + i] = tag[i];
    *out_drp_len = DRP_HDR_LEN + pt_len + DRP_TAG_LEN;
    return 0;
}

static int open_drp_mem(const c92_u8 *recv_priv,
                        const char *pair_code,
                        const c92_u8 FAR *drp_far,
                        unsigned int drp_len,
                        c92_u8 FAR *pt_far,
                        unsigned int *out_pt_len,
                        char *out_name)
{
    c92_u8 hdr[DRP_HDR_LEN];
    c92_u8 shared[32];
    c92_u8 key[32];
    c92_u8 pair_tag[8];
    c92_u8 tag[DRP_TAG_LEN];
    unsigned int pt_len;
    unsigned int i;
    int rc;

    if (drp_len < DRP_HDR_LEN + DRP_TAG_LEN) return -1;
    for (i = 0; i < DRP_HDR_LEN; i++) hdr[i] = drp_far[i];
    if (hdr[0] != 'D' || hdr[1] != 'R' || hdr[2] != 'P' || hdr[3] != '1') return -2;
    pt_len = (unsigned int)rd_be32(hdr + 64);
    if (pt_len > sizeof(g_ct_near) || DRP_HDR_LEN + pt_len + DRP_TAG_LEN > drp_len) return -3;

    c92_x25519(shared, recv_priv, hdr + 8);
    derive_drop_key(shared, pair_code, key, pair_tag);
    if (memcmp(pair_tag, hdr + 40, 8) != 0) return -4;

    for (i = 0; i < pt_len; i++) g_ct_near[i] = drp_far[DRP_HDR_LEN + i];
    for (i = 0; i < DRP_TAG_LEN; i++) tag[i] = drp_far[DRP_HDR_LEN + pt_len + i];
    rc = c92_aead_open(key, hdr + 68, hdr, DRP_HDR_LEN, g_ct_near, pt_len, tag, g_pt_near);
    if (rc != 0) return -5;

    for (i = 0; i < pt_len; i++) pt_far[i] = g_pt_near[i];
    if (out_name) {
        lstrcpyn(out_name, (const char *)(hdr + 48), 16);
        out_name[15] = '\0';
    }
    *out_pt_len = pt_len;
    return 0;
}

static void run_crypto_selftest(void)
{
    static c92_u8 alice_priv[32];
    static c92_u8 alice_pub[32];
    static c92_u8 bob_priv[32];
    static c92_u8 bob_pub[32];
    c92_u8 FAR *pt;
    c92_u8 FAR *drp;
    const char *msg;
    unsigned int mlen;
    unsigned int dlen;
    unsigned int olen;
    unsigned int i;
    char fname[20];
    int r1;
    int r2;

    msg = "AirDrop 1992 E2EE test: X25519+HKDF+ChaCha20-Poly1305!";
    c92_rng_bytes(alice_priv, 32);
    c92_x25519_base(alice_pub, alice_priv);
    c92_rng_bytes(bob_priv, 32);
    c92_x25519_base(bob_pub, bob_priv);

    pt = (c92_u8 FAR *)GlobalLock(g_hPt);
    drp = (c92_u8 FAR *)GlobalLock(g_hCt);
    if (!pt || !drp) {
        if (pt) GlobalUnlock(g_hPt);
        if (drp) GlobalUnlock(g_hCt);
        return;
    }

    mlen = (unsigned int)strlen(msg);
    for (i = 0; i < mlen; i++) pt[i] = (c92_u8)msg[i];
    dlen = 0;
    r1 = seal_drp_mem(bob_pub, alice_priv, alice_pub, g_pair_code, "HELLO.TXT",
                      pt, mlen, drp, &dlen);
    if (r1 != 0) {
        lstrcpy(g_last_op, "Self-Test FAIL: seal error");
    } else {
        olen = 0;
        r1 = open_drp_mem(bob_priv, g_pair_code, drp, dlen, pt, &olen, fname);
        /* Flip one ciphertext byte to prove Poly1305 tamper detection */
        drp[DRP_HDR_LEN] ^= 0x55;
        r2 = open_drp_mem(bob_priv, g_pair_code, drp, dlen, pt, &olen, fname);
        if (r1 == 0 && olen == mlen && r2 != 0) {
            wsprintf(g_last_op, "Self-Test PASS: %uB sealed/opened, tamper REJECTED (%d)", dlen, r2);
        } else {
            wsprintf(g_last_op, "Self-Test FAIL: open=%d tamper=%d", r1, r2);
        }
    }
    GlobalUnlock(g_hCt);
    GlobalUnlock(g_hPt);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void seal_local_file(void)
{
    c92_u8 FAR *pt;
    c92_u8 FAR *drp;
    HFILE hf;
    UINT n;
    unsigned int dlen;
    const char *sample;

    GetWindowText(g_hEditCode, g_pair_code, sizeof(g_pair_code));
    GetWindowText(g_hEditFile, g_file_path, sizeof(g_file_path));

    pt = (c92_u8 FAR *)GlobalLock(g_hPt);
    drp = (c92_u8 FAR *)GlobalLock(g_hCt);
    if (!pt || !drp) {
        if (pt) GlobalUnlock(g_hPt);
        if (drp) GlobalUnlock(g_hCt);
        return;
    }

    hf = _lopen(g_file_path, OF_READ);
    if (hf != HFILE_ERROR) {
        n = _lread(hf, (LPSTR)pt, 1024);
        _lclose(hf);
        if (n == HFILE_ERROR) n = 0;
    } else {
        sample = "Hello from Windows 3.1 AirDrop 1992!\r\n";
        n = (UINT)strlen(sample);
        _fmemcpy(pt, sample, n);
    }

    dlen = 0;
    if (seal_drp_mem(g_my_pub, g_my_priv, g_my_pub, g_pair_code, "DROP.TXT",
                     pt, (unsigned int)n, drp, &dlen) == 0) {
        g_last_drp_len = dlen;
        hf = _lcreat("C:\\LOGS\\OUT.DRP", 0);
        if (hf != HFILE_ERROR) {
            _lwrite(hf, (LPCSTR)drp, dlen);
            _lclose(hf);
            wsprintf(g_last_op, "Sealed C:\\LOGS\\OUT.DRP (%u B, code %s)", dlen, (LPSTR)g_pair_code);
        } else {
            wsprintf(g_last_op, "Sealed in RAM (%u B) - file write err", dlen);
        }
    } else {
        lstrcpy(g_last_op, "Seal failed");
    }

    GlobalUnlock(g_hCt);
    GlobalUnlock(g_hPt);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void open_local_file(void)
{
    c92_u8 FAR *pt;
    c92_u8 FAR *drp;
    HFILE hf;
    UINT n;
    unsigned int olen;
    char fname[20];
    int rc;

    GetWindowText(g_hEditCode, g_pair_code, sizeof(g_pair_code));
    pt = (c92_u8 FAR *)GlobalLock(g_hPt);
    drp = (c92_u8 FAR *)GlobalLock(g_hCt);
    if (!pt || !drp) {
        if (pt) GlobalUnlock(g_hPt);
        if (drp) GlobalUnlock(g_hCt);
        return;
    }

    hf = _lopen("C:\\LOGS\\OUT.DRP", OF_READ);
    if (hf == HFILE_ERROR) {
        GlobalUnlock(g_hCt);
        GlobalUnlock(g_hPt);
        lstrcpy(g_last_op, "No C:\\LOGS\\OUT.DRP found (click Seal first)");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    n = _lread(hf, (LPSTR)drp, 1200);
    _lclose(hf);
    if (n == HFILE_ERROR) n = 0;

    olen = 0;
    rc = open_drp_mem(g_my_priv, g_pair_code, drp, (unsigned int)n, pt, &olen, fname);
    if (rc == 0) {
        hf = _lcreat("C:\\LOGS\\OPENED.TXT", 0);
        if (hf != HFILE_ERROR) {
            _lwrite(hf, (LPCSTR)pt, olen);
            _lclose(hf);
        }
        wsprintf(g_last_op, "OPEN OK! %s (%u B) Poly1305 AUTH PASS", (LPSTR)fname, olen);
    } else {
        wsprintf(g_last_op, "OPEN REJECTED (err=%d) - bad code or tampered!", rc);
    }

    GlobalUnlock(g_hCt);
    GlobalUnlock(g_hPt);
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
        while (*p >= '0' && *p <= '9') { pv = pv * 10 + (unsigned int)(*p - '0'); p++; }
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

static void beam_tls(void)
{
    char host[64];
    char path[64];
    char hdr[256];
    unsigned char chunk[512];
    unsigned int port;
    unsigned char ip[4];
    c92_u8 FAR *drp;
    unsigned long sent;
    unsigned long rem;
    unsigned int n;
    unsigned int k;
    NET92_TCP tcp;
    TLS92_CTX *tls;
    int r;
    HCURSOR old_cur;

    if (g_last_drp_len == 0) {
        seal_local_file();
    }
    GetWindowText(g_hEditUrl, g_url, sizeof(g_url));
    if (!parse_url(g_url, host, sizeof(host), &port, path, sizeof(path))) {
        lstrcpy(g_last_op, "Beam: invalid URL");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK || net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, port, 5000) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_last_op, "Beam offline (%s:%u) - .DRP saved locally", (LPSTR)host, port);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) != TLS92_OK) {
        wsprintf(g_last_op, "Beam TLS fail: %s", (LPSTR)tls92_global_err());
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    sprintf(hdr,
            "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/octet-stream\r\n"
            "X-Drop-Code: %s\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
            path, host, g_pair_code, g_last_drp_len);
    r = tls92_send(tls, (const unsigned char *)hdr, (unsigned int)strlen(hdr));
    drp = (c92_u8 FAR *)GlobalLock(g_hCt);
    sent = 0;
    while (r >= 0 && drp && sent < g_last_drp_len) {
        rem = g_last_drp_len - sent;
        n = (rem > sizeof(chunk)) ? (unsigned int)sizeof(chunk) : (unsigned int)rem;
        for (k = 0; k < n; k++) chunk[k] = drp[sent + k];
        r = tls92_send(tls, chunk, n);
        if (r < 0) break;
        sent += n;
    }
    if (drp) GlobalUnlock(g_hCt);
    if (r >= 0) {
        wsprintf(g_last_op, "Beamed %lu B E2EE .DRP to %s:%u!", sent, (LPSTR)host, port);
    } else {
        wsprintf(g_last_op, "Beam send error: %s", (LPSTR)tls92_last_err(tls));
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void paint_ui(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HFONT oldf;
    HBRUSH hBr;
    HPEN hPen;
    HPEN oldp;
    HBRUSH oldb;
    int cx;
    int cy;
    int r;
    int i;
    char buf[112];

    hdc = BeginPaint(hWnd, &ps);
    oldf = SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);

    /* Header */
    hBr = CreateSolidBrush(RGB(0, 64, 128));
    rc.left = 8; rc.top = 6; rc.right = 548; rc.bottom = 32;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(255, 255, 255));
    lstrcpy(buf, "DROP92  |  AirDrop 1992  |  X25519 + HKDF + ChaCha20-Poly1305");
    TextOut(hdc, 14, 12, buf, lstrlen(buf));

    /* Radar box */
    hBr = CreateSolidBrush(RGB(10, 26, 40));
    rc.left = 10; rc.top = 128; rc.right = 204; rc.bottom = 304;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    cx = 107; cy = 216;
    oldb = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    hPen = CreatePen(PS_SOLID, 1, RGB(0, 140, 180));
    oldp = SelectObject(hdc, hPen);
    for (i = 1; i <= 3; i++) {
        r = i * 24;
        Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    }
    r = 12 + (g_radar_step % 64);
    SelectObject(hdc, oldp);
    DeleteObject(hPen);
    hPen = CreatePen(PS_SOLID, 1, RGB(0, 255, 192));
    oldp = SelectObject(hdc, hPen);
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(hdc, oldp);
    DeleteObject(hPen);
    SelectObject(hdc, oldb);

    hBr = CreateSolidBrush(RGB(0, 255, 220));
    rc.left = cx - 4; rc.top = cy - 4; rc.right = cx + 4; rc.bottom = cy + 4;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(120, 255, 220));
    wsprintf(buf, "CODE %s", (LPSTR)g_pair_code);
    TextOut(hdc, 58, 282, buf, lstrlen(buf));

    /* Right info card */
    hBr = CreateSolidBrush(RGB(18, 26, 36));
    rc.left = 214; rc.top = 128; rc.right = 548; rc.bottom = 304;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    SetTextColor(hdc, RGB(0, 255, 192));
    lstrcpy(buf, "CRYPTOGRAPHIC ENVELOPE (.DRP v1)");
    TextOut(hdc, 224, 138, buf, lstrlen(buf));
    SetTextColor(hdc, RGB(220, 232, 244));
    wsprintf(buf, "Keypair:  X25519 (RFC 7748)");
    TextOut(hdc, 224, 160, buf, lstrlen(buf));
    wsprintf(buf, "Pub FP:   %s", (LPSTR)g_pub_hex);
    TextOut(hdc, 224, 178, buf, lstrlen(buf));
    lstrcpy(buf, "KDF:      HKDF-SHA256 (code-salted)");
    TextOut(hdc, 224, 196, buf, lstrlen(buf));
    lstrcpy(buf, "AEAD:     ChaCha20-Poly1305 (16B tag)");
    TextOut(hdc, 224, 214, buf, lstrlen(buf));
    lstrcpy(buf, "Output:   C:\\LOGS\\OUT.DRP");
    TextOut(hdc, 224, 232, buf, lstrlen(buf));
    sprintf(buf, "Last DRP: %lu bytes", g_last_drp_len);
    TextOut(hdc, 224, 250, buf, lstrlen(buf));
    SetTextColor(hdc, RGB(255, 220, 100));
    lstrcpy(buf, "Transport: tls92 TLS 1.3 stream");
    TextOut(hdc, 224, 272, buf, lstrlen(buf));

    /* Labels */
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 12, 42, "Code:", 5);
    TextOut(hdc, 160, 42, "File:", 5);
    TextOut(hdc, 12, 72, "TLS Relay:", 10);

    SetTextColor(hdc, RGB(0, 0, 80));
    TextOut(hdc, 12, 314, g_status, lstrlen(g_status));
    SetTextColor(hdc, RGB(0, 96, 0));
    TextOut(hdc, 12, 336, g_last_op, lstrlen(g_last_op));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    RECT rr;
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(ANSI_FIXED_FONT);
        g_hEditCode = CreateWindow("EDIT", g_pair_code,
                                   WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                   56, 38, 92, 22, hWnd, (HMENU)ID_EDIT_CODE, g_hInst, NULL);
        g_hEditFile = CreateWindow("EDIT", g_file_path,
                                   WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                   204, 38, 342, 22, hWnd, (HMENU)ID_EDIT_FILE, g_hInst, NULL);
        g_hEditUrl  = CreateWindow("EDIT", g_url,
                                   WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                   96, 68, 450, 22, hWnd, (HMENU)ID_EDIT_URL, g_hInst, NULL);

        CreateWindow("BUTTON", "New Pair", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     10, 98, 96, 24, hWnd, (HMENU)ID_BTN_PAIR, g_hInst, NULL);
        CreateWindow("BUTTON", "Seal .DRP", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     114, 98, 98, 24, hWnd, (HMENU)ID_BTN_SEAL, g_hInst, NULL);
        CreateWindow("BUTTON", "Open .DRP", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     220, 98, 98, 24, hWnd, (HMENU)ID_BTN_OPEN, g_hInst, NULL);
        CreateWindow("BUTTON", "Self-Test", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     326, 98, 98, 24, hWnd, (HMENU)ID_BTN_TEST, g_hInst, NULL);
        CreateWindow("BUTTON", "Beam TLS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     432, 98, 114, 24, hWnd, (HMENU)ID_BTN_BEAM, g_hInst, NULL);

        g_hPt = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, FILE_CAP);
        g_hCt = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, FILE_CAP);
        new_pairing_identity();
        SetTimer(hWnd, IDT_RADAR, 180, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_PAIR: new_pairing_identity(); break;
        case ID_BTN_SEAL: seal_local_file(); break;
        case ID_BTN_OPEN: open_local_file(); break;
        case ID_BTN_TEST: run_crypto_selftest(); break;
        case ID_BTN_BEAM: beam_tls(); break;
        }
        return 0;

    case WM_TIMER:
        if (wParam == IDT_RADAR) {
            g_radar_step += 5;
            rr.left = 10; rr.top = 128; rr.right = 204; rr.bottom = 304;
            InvalidateRect(hWnd, &rr, FALSE);
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_RADAR);
        if (g_hPt) GlobalFree(g_hPt);
        if (g_hCt) GlobalFree(g_hCt);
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
    (void)hPrev;
    (void)lpCmd;

    g_hInst = hInst;
    lstrcpy(g_file_path, "C:\\AUTOEXEC.BAT");
    lstrcpy(g_url, "https://10.0.2.2:8443/drop");
    lstrcpy(g_last_op, "Click Self-Test to verify X25519 + ChaCha20-Poly1305!");

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Drop92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Drop92Class", "DROP92 - Encrypted AirDrop 1992",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                        90, 65, 564, 392, NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
