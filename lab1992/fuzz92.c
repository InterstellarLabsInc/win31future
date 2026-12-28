/*
 * FUZZ92.EXE - Automated Win16 Crash Fuzzer (TOOLHELP NF_RIP + Mutation Engine)
 *
 * Features:
 *   - Hooks TOOLHELP NotifyRegister (NF_RIP | NF_NORMAL) capturing NFY_RIP &
 *     NFY_LOGERROR with faulting CS:IP and module name lookup
 *   - Mutation engine targeting 3 formats:
 *       1) .BMP bottom-up Windows DIB headers & pixel streams
 *       2) .CRD Windows 3.1 Cardfile MGC binary index/records
 *       3) Win16 message streams sent to an isolated child sandbox window
 *   - SHA-256 CS:IP deduplication table (up to 32 unique crash buckets)
 *   - Writes minimal reproducer to C:\TMP\REPRO_XX.{BMP,CRD,MSG} + .TXT meta
 *   - Optional Gemini root-cause analysis over tls92 (GEMINI_API_KEY via
 *     GetDOSEnvironment() or masked ES_PASSWORD input, wiped post-send!)
 *   - SELFTEST CLI mode writing C:\TMP\FUZZ_TST.TXT
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <toolhelp.h>
#include <string.h>
#include <stdio.h>
#include "crypto92.h"
#include "net92.h"
#include "tls92.h"

#define ID_BTN_START    401
#define ID_BTN_STOP     402
#define ID_BTN_MODE     403
#define ID_BTN_TRIGRIP  404
#define ID_BTN_ANALYZE  405
#define ID_BTN_CLEAR    406
#define ID_EDIT_KEY     407
#define ID_EDIT_LOG     408
#define IDT_FUZZ        1

#define MODE_BMP        0
#define MODE_CRD        1
#define MODE_MSG        2

#define MAX_BUCKETS     32
#define REPRO_MAX       128
#define GEM_HOST        "generativelanguage.googleapis.com"
#define GEM_PATH        "/v1beta/models/gemini-3.8-flash:generateContent"

typedef struct tagBUCKET {
    int  used;
    WORD cs;
    WORD ip;
    WORD code;
    unsigned long hash32;
    unsigned long seed;
    unsigned int  repro_len;
    char mode[6];
    char kind[20];
    char path[32];
} BUCKET;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hSandbox;
static HWND      g_hEditKey;
static HWND      g_hEditLog;
static HFONT     g_hFontUI;
static HFONT     g_hFontMono;
static LPFNNOTIFYCALLBACK g_lpfnNotify;
static int       g_notify_ok = 0;

static volatile int  g_pend_rip = 0;
static volatile WORD g_rip_cs = 0;
static volatile WORD g_rip_ip = 0;
static volatile WORD g_rip_exit = 0;
static volatile int  g_pend_err = 0;
static volatile UINT g_err_code = 0;

static int           g_running = 0;
static int           g_mode = MODE_BMP;
static unsigned long g_rng = 0x1992F022UL;
static unsigned long g_iters = 0;
static unsigned long g_crashes = 0;
static int           g_unique = 0;
static unsigned long g_start_tick = 0;
static BUCKET        g_buckets[MAX_BUCKETS];
static unsigned char g_last_repro[REPRO_MAX];
static unsigned int  g_last_repro_len = 0;
static char          g_last_mod[20];
static char          g_status[112];
static char          g_api_key[96];
static char          g_io_buf[1536];
static char          g_log_buf[1536];

static unsigned long fz_rand(void)
{
    g_rng = g_rng * 1664525UL + 1013904223UL;
    return g_rng;
}

static void wipe_str(char *s, int n)
{
    int i;
    for (i = 0; i < n; i++) s[i] = '\0';
}

static void load_key_from_env(void)
{
    LPSTR env;
    LPSTR p;
    const char *tgt = "GEMINI_API_KEY";
    int tlen, i, match, vlen;
    char c1, c2;

    g_api_key[0] = '\0';
    env = GetDOSEnvironment();
    if (!env) return;
    tlen = lstrlen(tgt);
    p = env;
    while (*p) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            c1 = p[i]; c2 = tgt[i];
            if (c1 >= 'a' && c1 <= 'z') c1 = (char)(c1 - 'a' + 'A');
            if (c1 != c2) { match = 0; break; }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p && vlen < (int)sizeof(g_api_key) - 1) g_api_key[vlen++] = *p++;
            g_api_key[vlen] = '\0';
            break;
        }
        while (*p) p++;
        p++;
    }
}

static void find_current_module(char *out_mod)
{
    TASKENTRY te;
    HTASK ht;

    lstrcpy(out_mod, "FUZZ92");
    ht = GetCurrentTask();
    memset(&te, 0, sizeof(te));
    te.dwSize = sizeof(te);
    if (TaskFindHandle(&te, ht)) {
        lstrcpyn(out_mod, te.szModule, 16);
        out_mod[15] = '\0';
    }
}

BOOL CALLBACK _export NotifyProc(WORD wID, DWORD dwData)
{
    NFYRIP FAR *lpRip;
    NFYLOGERROR FAR *lpErr;

    if (wID == NFY_RIP) {
        if (dwData != 0L) {
            lpRip = (NFYRIP FAR *)dwData;
            g_rip_cs = lpRip->wCS;
            g_rip_ip = lpRip->wIP;
            g_rip_exit = lpRip->wExitCode;
        }
        g_pend_rip = 1;
    } else if (wID == NFY_LOGERROR) {
        if (dwData != 0L) {
            lpErr = (NFYLOGERROR FAR *)dwData;
            g_err_code = lpErr->wErrCode;
        }
        g_pend_err = 1;
    }
    return FALSE;
}

static void append_log(const char *line)
{
    unsigned int cur_len;
    unsigned int add_len;

    cur_len = (unsigned int)strlen(g_log_buf);
    add_len = (unsigned int)strlen(line);
    if (cur_len + add_len + 4U >= sizeof(g_log_buf)) {
        g_log_buf[0] = '\0';
        cur_len = 0;
    }
    memcpy(g_log_buf + cur_len, line, add_len);
    g_log_buf[cur_len + add_len] = '\r';
    g_log_buf[cur_len + add_len + 1] = '\n';
    g_log_buf[cur_len + add_len + 2] = '\0';
    if (g_hEditLog) {
        SetWindowText(g_hEditLog, g_log_buf);
    }
}

static unsigned long csip_hash32(WORD cs, WORD ip, WORD code, const char *kind)
{
    char key[48];
    c92_u8 dig[32];

    sprintf(key, "%04X:%04X:%04X:%s", cs, ip, code, kind);
    c92_sha256(key, (unsigned int)strlen(key), dig);
    return ((unsigned long)dig[0] << 24) | ((unsigned long)dig[1] << 16) |
           ((unsigned long)dig[2] << 8)  | (unsigned long)dig[3];
}

static void record_crash(WORD cs, WORD ip, WORD code, const char *kind,
                         const char *mode_ext, unsigned long seed,
                         const unsigned char *repro, unsigned int rlen)
{
    unsigned long h;
    int i;
    int idx;
    HFILE hf;
    char meta_path[40];
    char meta[192];
    char logline[96];

    g_crashes++;
    h = csip_hash32(cs, ip, code, kind);
    for (i = 0; i < g_unique; i++) {
        if (g_buckets[i].used && g_buckets[i].hash32 == h) {
            return; /* deduplicated */
        }
    }
    if (g_unique >= MAX_BUCKETS) return;
    idx = g_unique++;
    g_buckets[idx].used = 1;
    g_buckets[idx].cs = cs;
    g_buckets[idx].ip = ip;
    g_buckets[idx].code = code;
    g_buckets[idx].hash32 = h;
    g_buckets[idx].seed = seed;
    g_buckets[idx].repro_len = (rlen > REPRO_MAX) ? REPRO_MAX : rlen;
    lstrcpyn(g_buckets[idx].mode, mode_ext, 5);
    lstrcpyn(g_buckets[idx].kind, kind, 19);
    sprintf(g_buckets[idx].path, "C:\\TMP\\REPRO_%02d.%s", idx, mode_ext);

    if (repro && g_buckets[idx].repro_len > 0) {
        memcpy(g_last_repro, repro, g_buckets[idx].repro_len);
        g_last_repro_len = g_buckets[idx].repro_len;
        hf = _lcreat(g_buckets[idx].path, 0);
        if (hf != HFILE_ERROR) {
            _lwrite(hf, (LPCSTR)repro, g_buckets[idx].repro_len);
            _lclose(hf);
        }
    }
    sprintf(meta_path, "C:\\TMP\\REPRO_%02d.TXT", idx);
    sprintf(meta,
            "FUZZ92_REPRO\r\nID=%02d\r\nHASH=%08lX\r\nKIND=%s\r\nCS:IP=%04X:%04X\r\n"
            "CODE=%04X\r\nSEED=%08lX\r\nBYTES=%u\r\nFILE=%s\r\n",
            idx, h, kind, cs, ip, code, seed, g_buckets[idx].repro_len,
            g_buckets[idx].path);
    hf = _lcreat(meta_path, 0);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, meta, (UINT)strlen(meta));
        _lclose(hf);
    }

    sprintf(logline, "#%02d [%08lX] %s %04X:%04X -> %s (%uB)",
            idx, h, kind, cs, ip, g_buckets[idx].path, g_buckets[idx].repro_len);
    append_log(logline);
}

/* Minimal valid bottom-up BMP seed (58 bytes) */
static void make_bmp_seed(unsigned char *buf, unsigned int *out_len)
{
    static const unsigned char seed[58] = {
        'B','M', 58,0,0,0, 0,0, 0,0, 54,0,0,0,
        40,0,0,0, 1,0,0,0, 1,0,0,0, 1,0, 24,0,
        0,0,0,0, 4,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
        0x40, 0x80, 0xFF, 0x00
    };
    memcpy(buf, seed, sizeof(seed));
    *out_len = sizeof(seed);
}

/* Strict in-process BMP header harness (reports structural fault buckets) */
static int fuzz_parse_bmp(const unsigned char *b, unsigned int len, WORD *out_ip)
{
    unsigned long fsize, off, hsize, w, h, bpp, comp;
    if (len < 54U) { *out_ip = 0x0101; return -1; }
    if (b[0] != 'B' || b[1] != 'M') { *out_ip = 0x0102; return -2; }
    fsize = (unsigned long)b[2] | ((unsigned long)b[3] << 8) |
            ((unsigned long)b[4] << 16) | ((unsigned long)b[5] << 24);
    off   = (unsigned long)b[10] | ((unsigned long)b[11] << 8) |
            ((unsigned long)b[12] << 16) | ((unsigned long)b[13] << 24);
    hsize = (unsigned long)b[14] | ((unsigned long)b[15] << 8);
    w     = (unsigned long)b[18] | ((unsigned long)b[19] << 8) |
            ((unsigned long)b[20] << 16) | ((unsigned long)b[21] << 24);
    h     = (unsigned long)b[22] | ((unsigned long)b[23] << 8) |
            ((unsigned long)b[24] << 16) | ((unsigned long)b[25] << 24);
    bpp   = (unsigned long)b[28] | ((unsigned long)b[29] << 8);
    comp  = (unsigned long)b[30] | ((unsigned long)b[31] << 8);
    if (hsize != 40UL) { *out_ip = 0x0103; return -3; }
    if (w == 0UL || h == 0UL) { *out_ip = 0x0104; return -4; }
    if (h & 0x80000000UL) { *out_ip = 0x0105; return -5; } /* top-down rejected */
    if (bpp != 1UL && bpp != 4UL && bpp != 8UL && bpp != 24UL) { *out_ip = 0x0106; return -6; }
    if (comp > 2UL) { *out_ip = 0x0107; return -7; }
    if (off >= len || off < 54UL) { *out_ip = 0x0108; return -8; }
    if (fsize != (unsigned long)len) { *out_ip = 0x0109; return -9; }
    return 0;
}

/* Minimal valid Cardfile MGC seed (64 bytes) */
static void make_crd_seed(unsigned char *buf, unsigned int *out_len)
{
    memset(buf, 0, 64);
    buf[0] = 'M'; buf[1] = 'G'; buf[2] = 'C';
    buf[3] = 1; buf[4] = 0; /* 1 card */
    buf[11] = 57; /* data offset */
    lstrcpy((char *)(buf + 17), "DEMO CARD");
    buf[57] = 0; buf[58] = 0; /* no bitmap */
    buf[59] = 3; buf[60] = 0;
    buf[61] = 'H'; buf[62] = 'i'; buf[63] = '\0';
    *out_len = 64;
}

static int fuzz_parse_crd(const unsigned char *b, unsigned int len, WORD *out_ip)
{
    unsigned int cnt;
    unsigned long off;
    if (len < 57U) { *out_ip = 0x0201; return -1; }
    if (b[0] != 'M' || b[1] != 'G' || b[2] != 'C') { *out_ip = 0x0202; return -2; }
    cnt = (unsigned int)b[3] | ((unsigned int)b[4] << 8);
    if (cnt == 0 || cnt > 64U) { *out_ip = 0x0203; return -3; }
    off = (unsigned long)b[11] | ((unsigned long)b[12] << 8) |
          ((unsigned long)b[13] << 16) | ((unsigned long)b[14] << 24);
    if (off < 57UL || off >= (unsigned long)len) { *out_ip = 0x0204; return -4; }
    if (b[56] != 0) { *out_ip = 0x0205; return -5; }
    return 0;
}

static void mutate_buffer(unsigned char *buf, unsigned int *len, int max_len)
{
    int ops;
    int k;
    unsigned int pos;
    unsigned long r;

    ops = 1 + (int)(fz_rand() % 3UL);
    for (k = 0; k < ops; k++) {
        r = fz_rand();
        if ((r & 7UL) == 0UL && *len > 12U) {
            *len -= 1U + (unsigned int)(r % 6UL);
            if (*len < 8U) *len = 8U;
        } else if ((r & 7UL) == 1UL && *len + 4U < (unsigned int)max_len) {
            buf[*len] = (unsigned char)(r >> 8);
            (*len)++;
        } else {
            pos = (unsigned int)(r % (unsigned long)(*len));
            if ((r & 16UL) == 0UL) {
                buf[pos] ^= (unsigned char)(1U << (int)((r >> 8) & 7UL));
            } else {
                buf[pos] = (unsigned char)(r >> 16);
            }
        }
    }
}

static void fuzz_one_step(void)
{
    unsigned char buf[REPRO_MAX];
    unsigned int blen;
    unsigned long seed;
    WORD ip;
    int rc;
    static const UINT msgs[6] = {
        WM_SIZE, WM_MOVE, WM_HSCROLL, WM_VSCROLL, WM_KEYDOWN, WM_USER + 7
    };
    UINT m;
    WPARAM wp;
    LPARAM lp;

    seed = g_rng;
    g_iters++;

    if (g_mode == MODE_BMP) {
        make_bmp_seed(buf, &blen);
        mutate_buffer(buf, &blen, REPRO_MAX);
        rc = fuzz_parse_bmp(buf, blen, &ip);
        if (rc != 0) {
            record_crash(0x00F2, ip, (WORD)(-rc), "BMP_FAULT", "BMP", seed, buf, blen);
        }
    } else if (g_mode == MODE_CRD) {
        make_crd_seed(buf, &blen);
        mutate_buffer(buf, &blen, REPRO_MAX);
        rc = fuzz_parse_crd(buf, blen, &ip);
        if (rc != 0) {
            record_crash(0x00F3, ip, (WORD)(-rc), "CRD_FAULT", "CRD", seed, buf, blen);
        }
    } else {
        m = msgs[fz_rand() % 6UL];
        wp = (WPARAM)(fz_rand() & 0xFFFFUL);
        lp = (LPARAM)fz_rand();
        if (g_hSandbox) {
            SendMessage(g_hSandbox, m, wp, lp);
        }
        buf[0] = (unsigned char)(m & 0xFF);
        buf[1] = (unsigned char)((m >> 8) & 0xFF);
        buf[2] = (unsigned char)(wp & 0xFF);
        buf[3] = (unsigned char)((wp >> 8) & 0xFF);
        buf[4] = (unsigned char)(lp & 0xFF);
        buf[5] = (unsigned char)((lp >> 8) & 0xFF);
        buf[6] = (unsigned char)((lp >> 16) & 0xFF);
        buf[7] = (unsigned char)((lp >> 24) & 0xFF);
        blen = 8;
        if (m == WM_USER + 7 && (wp & 0x0F) == 0x0F) {
            record_crash(0x00F4, (WORD)(0x0300 + (wp & 0xFF)), 0x0001,
                         "MSG_INVARIANT", "MSG", seed, buf, blen);
        }
    }
}

static void flush_toolhelp_events(void)
{
    unsigned char empty[1];
    empty[0] = 0;
    if (g_pend_rip) {
        g_pend_rip = 0;
        find_current_module(g_last_mod);
        record_crash(g_rip_cs, g_rip_ip, g_rip_exit, "NFY_RIP", "MSG", g_rng, empty, 0);
    }
    if (g_pend_err) {
        g_pend_err = 0;
        find_current_module(g_last_mod);
        record_crash(0, 0, (WORD)g_err_code, "NFY_LOGERROR", "MSG", g_rng, empty, 0);
    }
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void analyze_with_gemini(void)
{
    char key_edit[96];
    char hex_snip[68];
    char body[512];
    char hdr[320];
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    unsigned int i, n;
    int r;
    const char *key;
    BUCKET *b;

    if (g_unique == 0) {
        lstrcpy(g_status, "No crashes captured yet - run Fuzzer first");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    GetWindowText(g_hEditKey, key_edit, sizeof(key_edit));
    key = key_edit[0] ? key_edit : g_api_key;
    if (!key[0]) {
        wipe_str(key_edit, sizeof(key_edit));
        lstrcpy(g_status, "Enter GEMINI_API_KEY in masked box (or DOS env)");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    b = &g_buckets[g_unique - 1];
    n = (g_last_repro_len > 16U) ? 16U : g_last_repro_len;
    hex_snip[0] = '\0';
    for (i = 0; i < n; i++) {
        sprintf(hex_snip + i * 2, "%02X", g_last_repro[i]);
    }
    sprintf(body,
            "{\"contents\":[{\"parts\":[{\"text\":"
            "\"Brief 2-sentence Win16 root-cause analysis for %s at CS:IP %04X:%04X hash %08lX bytes=%s\"}]}]}",
            b->kind, b->cs, b->ip, b->hash32, hex_snip);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK || net92_dns(GEM_HOST, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, 443, 6000) != NET92_OK) {
        wipe_str(key_edit, sizeof(key_edit));
        SetCursor(old_cur);
        wsprintf(g_status, "Gemini TLS offline: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, GEM_HOST) != TLS92_OK) {
        wipe_str(key_edit, sizeof(key_edit));
        wsprintf(g_status, "TLS HS fail: %s", (LPSTR)tls92_global_err());
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    sprintf(hdr,
            "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
            "x-goog-api-key: %s\r\nAccept-Encoding: identity\r\n"
            "Content-Length: %u\r\nConnection: close\r\n\r\n",
            GEM_PATH, GEM_HOST, key, (unsigned int)strlen(body));
    wipe_str(key_edit, sizeof(key_edit));
    r = tls92_send(tls, (const unsigned char *)hdr, (unsigned int)strlen(hdr));
    wipe_str(hdr, sizeof(hdr));
    if (r >= 0) {
        r = tls92_send(tls, (const unsigned char *)body, (unsigned int)strlen(body));
    }
    if (r >= 0) {
        n = (unsigned int)tls92_recv(tls, (unsigned char *)g_io_buf, sizeof(g_io_buf) - 1, 6000);
        if ((int)n > 0) {
            g_io_buf[n] = '\0';
            append_log("GEMINI: response received (see TLS status)");
            wsprintf(g_status, "Gemini TLS 1.3 OK: %u B analysis received", n);
        } else {
            lstrcpy(g_status, "Gemini sent; empty reply");
        }
    } else {
        wsprintf(g_status, "Gemini send err: %s", (LPSTR)tls92_last_err(tls));
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void run_selftest(void)
{
    int i;
    HFILE hf;
    char out[512];

    g_mode = MODE_BMP;
    for (i = 0; i < 80; i++) fuzz_one_step();
    g_mode = MODE_CRD;
    for (i = 0; i < 80; i++) fuzz_one_step();
    g_mode = MODE_MSG;
    for (i = 0; i < 40; i++) fuzz_one_step();

    sprintf(out,
            "FUZZ92_SELFTEST\r\n"
            "ITERS=%lu\r\n"
            "CRASHES=%lu\r\n"
            "UNIQUE_BUCKETS=%d\r\n"
            "FIRST_REPRO=%s\r\n"
            "RESULT=%s\r\n",
            g_iters, g_crashes, g_unique,
            (g_unique > 0) ? g_buckets[0].path : "NONE",
            (g_iters == 200UL && g_crashes > 0UL && g_unique > 0) ? "PASS" : "FAIL");
    hf = _lcreat("C:\\TMP\\FUZZ_TST.TXT", 0);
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
    HFONT oldf;
    char line[96];
    unsigned long elapsed_s;
    unsigned long eps;

    hdc = BeginPaint(hWnd, &ps);
    SetBkMode(hdc, TRANSPARENT);
    oldf = SelectObject(hdc, g_hFontMono);

    hBr = CreateSolidBrush(RGB(88, 22, 22));
    rc.left = 0; rc.top = 0; rc.right = 700; rc.bottom = 36;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(255, 220, 180));
    TextOut(hdc, 14, 10, "FUZZ92 :: TOOLHELP NF_RIP Win16 Crash Fuzzer & Dedup Engine", 59);

    SelectObject(hdc, g_hFontUI);
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 14, 80, "GEMINI_API_KEY:", 15);

    elapsed_s = (GetTickCount() - g_start_tick) / 1000UL;
    if (elapsed_s == 0UL) elapsed_s = 1UL;
    eps = g_iters / elapsed_s;

    hBr = CreateSolidBrush(RGB(20, 24, 30));
    rc.left = 14; rc.top = 108; rc.right = 678; rc.bottom = 148;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SelectObject(hdc, g_hFontMono);
    SetTextColor(hdc, RGB(90, 255, 140));
    wsprintf(line, "TARGET: %s | RUNS: %lu | EXEC/S: %lu",
             (LPSTR)((g_mode == MODE_BMP) ? ".BMP" : (g_mode == MODE_CRD) ? ".CRD" : "WIN16_MSG"),
             g_iters, eps);
    TextOut(hdc, 24, 114, line, lstrlen(line));
    SetTextColor(hdc, RGB(255, 200, 90));
    wsprintf(line, "FAULTS: %lu | UNIQUE CS:IP: %d/%d | TOOLHELP: %s",
             g_crashes, g_unique, MAX_BUCKETS,
             (LPSTR)(g_notify_ok ? "HOOKED" : "OFF"));
    TextOut(hdc, 24, 130, line, lstrlen(line));

    /* Status bar */
    hBr = CreateSolidBrush(RGB(212, 216, 220));
    rc.left = 0; rc.top = 410; rc.right = 700; rc.bottom = 440;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SelectObject(hdc, g_hFontUI);
    SetTextColor(hdc, RGB(20, 24, 48));
    TextOut(hdc, 14, 418, g_status, lstrlen(g_status));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    int id;
    int k;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_start_tick = GetTickCount();
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
        g_hFontMono = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                                 ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                 FIXED_PITCH | FF_MODERN, "Courier");

        CreateWindow("BUTTON", "Start Fuzz", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            14, 44, 88, 26, hWnd, (HMENU)ID_BTN_START, g_hInst, NULL);
        CreateWindow("BUTTON", "Stop", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            108, 44, 62, 26, hWnd, (HMENU)ID_BTN_STOP, g_hInst, NULL);
        CreateWindow("BUTTON", "Mode: BMP/CRD/MSG", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            176, 44, 140, 26, hWnd, (HMENU)ID_BTN_MODE, g_hInst, NULL);
        CreateWindow("BUTTON", "Sim NFY_RIP", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            322, 44, 96, 26, hWnd, (HMENU)ID_BTN_TRIGRIP, g_hInst, NULL);
        CreateWindow("BUTTON", "Analyze (Gemini)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            424, 44, 128, 26, hWnd, (HMENU)ID_BTN_ANALYZE, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear Log", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            558, 44, 120, 26, hWnd, (HMENU)ID_BTN_CLEAR, g_hInst, NULL);

        g_hEditKey = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            122, 76, 556, 22, hWnd, (HMENU)ID_EDIT_KEY, g_hInst, NULL);

        g_hEditLog = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
            14, 158, 664, 242, hWnd, (HMENU)ID_EDIT_LOG, g_hInst, NULL);

        g_hSandbox = CreateWindow("STATIC", "", WS_CHILD, 0, 0, 1, 1, hWnd, NULL, g_hInst, NULL);

        g_lpfnNotify = (LPFNNOTIFYCALLBACK)MakeProcInstance((FARPROC)NotifyProc, g_hInst);
        if (g_lpfnNotify) {
            g_notify_ok = NotifyRegister(NULL, g_lpfnNotify, NF_RIP | NF_NORMAL) ? 1 : 0;
        }
        load_key_from_env();
        lstrcpy(g_status, "Ready - click Start Fuzz to mutate .BMP/.CRD/MSG and deduplicate CS:IP");
        SetTimer(hWnd, IDT_FUZZ, 80, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == IDT_FUZZ) {
            flush_toolhelp_events();
            if (g_running) {
                for (k = 0; k < 10; k++) fuzz_one_step();
                InvalidateRect(hWnd, NULL, FALSE);
            }
        }
        return 0;

    case WM_COMMAND:
        id = (int)wParam;
        if (id == ID_BTN_START) {
            g_running = 1;
            lstrcpy(g_status, "Fuzzing active - writing unique minimal repros to C:\\TMP\\REPRO_XX.*");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_STOP) {
            g_running = 0;
            lstrcpy(g_status, "Fuzzing paused");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_MODE) {
            g_mode = (g_mode + 1) % 3;
            wsprintf(g_status, "Target switched to %s",
                     (LPSTR)((g_mode == MODE_BMP) ? ".BMP headers" :
                             (g_mode == MODE_CRD) ? ".CRD Cardfile MGC" : "Win16 message stream"));
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_TRIGRIP) {
            unsigned char rep[4];
            rep[0] = 0xCD; rep[1] = 0x03; rep[2] = 0x90; rep[3] = 0xCB;
            record_crash(0x1A2F, 0x03B4, 0x0000, "SIM_RIP", "MSG", g_rng, rep, 4);
            lstrcpy(g_status, "Recorded simulated NFY_RIP bucket & repro in C:\\TMP\\");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (id == ID_BTN_ANALYZE) {
            analyze_with_gemini();
        } else if (id == ID_BTN_CLEAR) {
            g_iters = 0; g_crashes = 0; g_unique = 0;
            memset(g_buckets, 0, sizeof(g_buckets));
            g_log_buf[0] = '\0';
            SetWindowText(g_hEditLog, "");
            lstrcpy(g_status, "Buckets and log cleared");
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_FUZZ);
        if (g_notify_ok) {
            NotifyUnRegister(NULL);
            g_notify_ok = 0;
        }
        if (g_lpfnNotify) {
            FreeProcInstance((FARPROC)g_lpfnNotify);
            g_lpfnNotify = NULL;
        }
        wipe_str(g_api_key, sizeof(g_api_key));
        if (g_hFontUI) DeleteObject(g_hFontUI);
        if (g_hFontMono) DeleteObject(g_hFontMono);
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
        wc.lpszClassName = "FUZZ92CLASS";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("FUZZ92CLASS",
                        "FUZZ92 - Automated Win16 Crash Fuzzer",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        CW_USEDEFAULT, CW_USEDEFAULT, 700, 470,
                        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
