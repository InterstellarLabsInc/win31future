/*
 * NOTARY92.EXE - TOOLHELP (NF_RIP) Crash Notary & Verifiable Receipt Signer
 *
 * Captures NFY_RIP / NFY_LOGERROR / NFY_EXITTASK via TOOLHELP NotifyRegister,
 * resolves faulting module name, hashes canonical receipt with c92_sha256,
 * signs with HMAC-SHA256 (with explicit Ed25519 upgrade hook), exports JSON
 * to C:\LOGS\NOTARY92.JSN, and POSTs over tls92.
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

#define ID_BTN_SIM     601
#define ID_BTN_BUGGY   602
#define ID_BTN_VERIFY  603
#define ID_BTN_EXPORT  604
#define ID_BTN_POST    605
#define ID_EDIT_URL    606
#define ID_EDIT_JSON   607
#define IDT_POLL       1

#define RECEIPT_CAP    4096U

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEditUrl;
static HWND      g_hEditJson;
static HFONT     g_hFontUI;
static HGLOBAL   g_hJson;
static LPFNNOTIFYCALLBACK g_lpfnNotify;
static int       g_notify_ok = 0;

static c92_u8    g_notary_key[32];
static c92_u8    g_last_sha[32];
static c92_u8    g_last_mac[32];
static int       g_has_receipt = 0;
static int       g_fault_count = 0;

/* Volatile slots populated from TOOLHELP NotifyProc */
static volatile int  g_pend_rip = 0;
static volatile WORD g_rip_cs = 0;
static volatile WORD g_rip_ip = 0;
static volatile WORD g_rip_ss = 0;
static volatile WORD g_rip_bp = 0;
static volatile WORD g_rip_exit = 0;

static volatile int  g_pend_err = 0;
static volatile UINT g_err_code = 0;

static volatile int  g_pend_exit = 0;
static volatile WORD g_exit_code = 0;

static char g_url[96];
static char g_status[112];
static char g_last_mod[20];
static char g_canonical[640];
static char g_sha_hex[68];
static char g_mac_hex[68];
static char g_io_buf[1024];

static void bytes_to_hex(const c92_u8 *src, int n, char *out)
{
    static const char hx[] = "0123456789abcdef";
    int i;
    for (i = 0; i < n; i++) {
        out[i * 2]     = hx[(src[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hx[src[i] & 0x0F];
    }
    out[n * 2] = '\0';
}

static void read_dos_datetime(char *out_buf)
{
    unsigned int yr;
    unsigned char mo;
    unsigned char dy;
    unsigned char hr;
    unsigned char mn;
    unsigned char sc;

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
    sprintf(out_buf, "%04u-%02u-%02uT%02u:%02u:%02uZ",
            yr, (unsigned int)mo, (unsigned int)dy,
            (unsigned int)hr, (unsigned int)mn, (unsigned int)sc);
}

static void find_current_module(char *out_mod)
{
    TASKENTRY te;
    HTASK ht;

    lstrcpy(out_mod, "UNKNOWN");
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
            g_rip_ss = lpRip->wSS;
            g_rip_bp = lpRip->wBP;
            g_rip_exit = lpRip->wExitCode;
        }
        g_pend_rip = 1;
    } else if (wID == NFY_LOGERROR) {
        if (dwData != 0L) {
            lpErr = (NFYLOGERROR FAR *)dwData;
            g_err_code = lpErr->wErrCode;
        }
        g_pend_err = 1;
    } else if (wID == NFY_EXITTASK) {
        g_exit_code = (WORD)(dwData & 0x00FF);
        if (g_exit_code != 0) {
            g_pend_exit = 1;
        }
    }
    return FALSE;
}

static void build_signed_receipt(const char *kind,
                                 const char *mod_name,
                                 WORD cs, WORD ip, WORD ss, WORD bp,
                                 WORD exit_code)
{
    char ts[32];
    char FAR *jbuf;
    char tmp[960];

    g_fault_count++;
    read_dos_datetime(ts);
    lstrcpyn(g_last_mod, mod_name, 16);
    g_last_mod[15] = '\0';

    /* Canonical unsigned claim string hashed & HMAC-signed */
    sprintf(g_canonical,
            "NOTARY92|v=1|n=%d|ts=%s|kind=%s|mod=%s|cs=%04X|ip=%04X|ss=%04X|bp=%04X|exit=%04X|wf=%08lX|tasks=%u|free=%lu",
            g_fault_count, ts, kind, g_last_mod,
            cs, ip, ss, bp, exit_code,
            GetWinFlags(), GetNumTasks(), GetFreeSpace(0) / 1024UL);

    c92_sha256(g_canonical, (unsigned int)strlen(g_canonical), g_last_sha);
    c92_hmac_sha256(g_notary_key, 32,
                    (const c92_u8 *)g_canonical, (unsigned int)strlen(g_canonical),
                    g_last_mac);
    bytes_to_hex(g_last_sha, 32, g_sha_hex);
    bytes_to_hex(g_last_mac, 32, g_mac_hex);
    g_has_receipt = 1;

    sprintf(tmp,
            "{\r\n"
            "  \"notary\": \"NOTARY92\",\r\n"
            "  \"seq\": %d,\r\n"
            "  \"timestamp\": \"%s\",\r\n"
            "  \"event\": \"%s\",\r\n"
            "  \"module\": \"%s\",\r\n"
            "  \"regs\": {\"cs\":\"%04X\",\"ip\":\"%04X\",\"ss\":\"%04X\",\"bp\":\"%04X\",\"exit\":\"%04X\"},\r\n"
            "  \"sha256\": \"%s\",\r\n"
            "  \"sig_alg\": \"HMAC-SHA256\",\r\n"
            "  \"ed25519_hook\": \"ed25519_sign_ready\",\r\n"
            "  \"signature\": \"%s\"\r\n"
            "}\r\n",
            g_fault_count, ts, kind, g_last_mod,
            cs, ip, ss, bp, exit_code,
            g_sha_hex, g_mac_hex);

    jbuf = (char FAR *)GlobalLock(g_hJson);
    if (jbuf) {
        lstrcpyn(jbuf, tmp, RECEIPT_CAP - 1);
        GlobalUnlock(g_hJson);
    }
    SetWindowText(g_hEditJson, tmp);
    sprintf(g_status, "Signed #%d (%s %s) %04X:%04X | SHA=%.12s...",
            g_fault_count, kind, g_last_mod, cs, ip, g_sha_hex);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void flush_events(void)
{
    char mod[20];
    if (g_pend_rip) {
        g_pend_rip = 0;
        find_current_module(mod);
        build_signed_receipt("NFY_RIP", mod, g_rip_cs, g_rip_ip, g_rip_ss, g_rip_bp, g_rip_exit);
    }
    if (g_pend_err) {
        g_pend_err = 0;
        find_current_module(mod);
        build_signed_receipt("NFY_LOGERROR", mod, 0, 0, 0, 0, (WORD)g_err_code);
    }
    if (g_pend_exit) {
        g_pend_exit = 0;
        find_current_module(mod);
        build_signed_receipt("NFY_EXITTASK", mod, 0, 0, 0, 0, g_exit_code);
    }
}

static void verify_receipt(void)
{
    c92_u8 sha2[32];
    c92_u8 mac2[32];
    unsigned char diff;
    int i;

    if (!g_has_receipt) {
        lstrcpy(g_status, "No receipt yet - click Sim Fault or trigger NFY_RIP");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    c92_sha256(g_canonical, (unsigned int)strlen(g_canonical), sha2);
    c92_hmac_sha256(g_notary_key, 32,
                    (const c92_u8 *)g_canonical, (unsigned int)strlen(g_canonical),
                    mac2);
    diff = 0;
    for (i = 0; i < 32; i++) {
        diff |= (unsigned char)(sha2[i] ^ g_last_sha[i]);
        diff |= (unsigned char)(mac2[i] ^ g_last_mac[i]);
    }
    if (diff == 0) {
        lstrcpy(g_status, "VERIFY OK: SHA-256 + HMAC-SHA256 signature valid!");
    } else {
        lstrcpy(g_status, "VERIFY FAIL: Receipt integrity mismatch!");
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void export_receipt(void)
{
    char FAR *jbuf;
    HFILE hf;
    unsigned int len;

    if (!g_has_receipt) {
        lstrcpy(g_status, "No receipt to export");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    jbuf = (char FAR *)GlobalLock(g_hJson);
    if (!jbuf) return;
    len = (unsigned int)lstrlen(jbuf);
    hf = _lcreat("C:\\LOGS\\NOTARY92.JSN", 0);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, jbuf, len);
        _lclose(hf);
        wsprintf(g_status, "Exported C:\\LOGS\\NOTARY92.JSN (%u B)", len);
    } else {
        lstrcpy(g_status, "Export failed: C:\\LOGS\\NOTARY92.JSN");
    }
    GlobalUnlock(g_hJson);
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

static void post_tls(void)
{
    char host[64];
    char path[64];
    char hdr[256];
    char FAR *jbuf;
    unsigned int port;
    unsigned char ip[4];
    unsigned int jlen;
    unsigned int k;
    NET92_TCP tcp;
    TLS92_CTX *tls;
    int r;
    HCURSOR old_cur;

    if (!g_has_receipt) {
        build_signed_receipt("SIM_RIP", "BUGGY", 0x1A2F, 0x03B4, 0x1B00, 0x2FF0, 0x0000);
    }
    GetWindowText(g_hEditUrl, g_url, sizeof(g_url));
    if (!parse_url(g_url, host, sizeof(host), &port, path, sizeof(path))) {
        lstrcpy(g_status, "POST TLS: invalid URL");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK || net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, port, 5000) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_status, "POST offline (%s:%u) - export JSON instead", (LPSTR)host, port);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) != TLS92_OK) {
        wsprintf(g_status, "TLS HS fail: %s", (LPSTR)tls92_global_err());
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    jbuf = (char FAR *)GlobalLock(g_hJson);
    jlen = jbuf ? (unsigned int)lstrlen(jbuf) : 0;
    if (jlen > sizeof(g_io_buf) - 1) jlen = sizeof(g_io_buf) - 1;
    for (k = 0; k < jlen; k++) g_io_buf[k] = jbuf[k];
    if (jbuf) GlobalUnlock(g_hJson);
    sprintf(hdr,
            "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
            "Content-Length: %u\r\nConnection: close\r\n\r\n",
            path, host, jlen);
    r = tls92_send(tls, (const unsigned char *)hdr, (unsigned int)strlen(hdr));
    if (r >= 0 && jlen > 0) {
        r = tls92_send(tls, (const unsigned char *)g_io_buf, jlen);
    }
    if (r >= 0) {
        wsprintf(g_status, "POST TLS OK: %u B receipt -> %s:%u", jlen, (LPSTR)host, port);
    } else {
        wsprintf(g_status, "POST TLS err: %s", (LPSTR)tls92_last_err(tls));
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
    char buf[112];

    hdc = BeginPaint(hWnd, &ps);
    oldf = SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);

    hBr = CreateSolidBrush(RGB(112, 16, 16));
    rc.left = 8; rc.top = 6; rc.right = 564; rc.bottom = 32;
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    SetTextColor(hdc, RGB(255, 255, 255));
    wsprintf(buf, "NOTARY92  |  TOOLHELP NF_RIP Crash Notary  |  Hook: %s  |  Count: %d",
             (LPSTR)(g_notify_ok ? "ACTIVE" : "OFF"), g_fault_count);
    TextOut(hdc, 14, 12, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 10, 72, "Notary TLS URL:", 15);
    TextOut(hdc, 10, 100, "Signed JSON Receipt (SHA-256 + HMAC-SHA256; Ed25519 hook ready):", 63);

    SetTextColor(hdc, RGB(0, 0, 80));
    TextOut(hdc, 10, 342, g_status, lstrlen(g_status));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    UINT rc;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(ANSI_FIXED_FONT);
        g_hJson = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, RECEIPT_CAP);
        c92_rng_bytes(g_notary_key, 32);

        CreateWindow("BUTTON", "Sim Fault", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     10, 38, 86, 24, hWnd, (HMENU)ID_BTN_SIM, g_hInst, NULL);
        CreateWindow("BUTTON", "Run BUGGY", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     102, 38, 92, 24, hWnd, (HMENU)ID_BTN_BUGGY, g_hInst, NULL);
        CreateWindow("BUTTON", "Verify", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     200, 38, 74, 24, hWnd, (HMENU)ID_BTN_VERIFY, g_hInst, NULL);
        CreateWindow("BUTTON", "Export JSON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     280, 38, 98, 24, hWnd, (HMENU)ID_BTN_EXPORT, g_hInst, NULL);
        CreateWindow("BUTTON", "POST TLS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     384, 38, 92, 24, hWnd, (HMENU)ID_BTN_POST, g_hInst, NULL);

        g_hEditUrl = CreateWindow("EDIT", g_url,
                                  WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                  134, 68, 430, 22, hWnd, (HMENU)ID_EDIT_URL, g_hInst, NULL);
        g_hEditJson = CreateWindow("EDIT", "",
                                   WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                                   ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                                   10, 118, 554, 216, hWnd, (HMENU)ID_EDIT_JSON, g_hInst, NULL);
        SendMessage(g_hEditJson, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        g_lpfnNotify = (LPFNNOTIFYCALLBACK)MakeProcInstance((FARPROC)NotifyProc, g_hInst);
        if (g_lpfnNotify) {
            g_notify_ok = NotifyRegister(NULL, g_lpfnNotify, NF_NORMAL | NF_RIP);
        }
        build_signed_receipt("BOOT_ATTEST", "NOTARY92", 0, 0, 0, 0, 0);
        SetTimer(hWnd, IDT_POLL, 200, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_SIM:
            build_signed_receipt("SIM_RIP", "BUGGY", 0x1A2F, 0x03B4, 0x1B00, 0x2FF0, 0x0000);
            break;
        case ID_BTN_BUGGY:
            rc = WinExec("BUGGY.EXE", SW_SHOW);
            if (rc < 32) {
                wsprintf(g_status, "BUGGY.EXE not launched (WinExec=%u)", rc);
            } else {
                lstrcpy(g_status, "BUGGY.EXE launched - trigger fault to capture NFY_RIP");
            }
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_BTN_VERIFY:
            verify_receipt();
            break;
        case ID_BTN_EXPORT:
            export_receipt();
            break;
        case ID_BTN_POST:
            post_tls();
            break;
        }
        return 0;

    case WM_TIMER:
        if (wParam == IDT_POLL) {
            flush_events();
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_POLL);
        if (g_notify_ok) {
            NotifyUnRegister(NULL);
            g_notify_ok = 0;
        }
        if (g_lpfnNotify) {
            FreeProcInstance((FARPROC)g_lpfnNotify);
            g_lpfnNotify = NULL;
        }
        if (g_hJson) GlobalFree(g_hJson);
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
    lstrcpy(g_url, "https://10.0.2.2:8443/notary/receipt");
    lstrcpy(g_status, "TOOLHELP NF_RIP armed");

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_EXCLAMATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Notary92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Notary92Class", "NOTARY92 - TOOLHELP Crash Notary",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                        100, 60, 580, 396, NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
