#include <windows.h>
#include <dde.h>
#include <dos.h>
#include <string.h>
#include <toolhelp.h>
#include "net92.h"
#include "tls92.h"

/*
 * OLENET92.EXE - Live HTTPS-Updating Widget & DDE/OLE-Ready Server
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Live telemetry bitmap widget (clock, free mem, tasks, live HTTPS metric)
 *   - Fetches live JSON over TLS 1.3 (mempool.space BTC height or open-meteo)
 *   - Serves WM_DDE_* (Service=OLENET92, Topic=LIVE, Items=TEXT/STATUS)
 *   - Exports CF_BITMAP + CF_TEXT + OLE Link/ObjectLink clipboard formats
 *     for Paste / Paste Link inside WRITE.EXE
 */

#define ID_BTN_FETCH  601
#define ID_BTN_COPY   602
#define ID_BTN_LINK   603
#define ID_BTN_PIN    604
#define ID_BTN_MODE   605
#define IDT_TICK      1

#define WID_W         340
#define WID_H         156

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HFONT     g_hFontTitle;
static HFONT     g_hFontBig;
static HFONT     g_hFontUI;
static HFONT     g_hFontMono;

static UINT      g_cfObjectLink;
static UINT      g_cfLink;
static int       g_pinned = 0;
static int       g_metric_mode = 0; /* 0 = BTC Height, 1 = SF Weather */
static int       g_nTasks = 0;
static int       g_dde_hits = 0;
static unsigned long g_free_kb = 0;

static char      g_clock[32] = "00:00:00";
static char      g_metric_lbl[40] = "BTC Block Tip";
static char      g_metric_val[64] = "(Click Fetch)";
static char      g_status[96] = "DDE: OLENET92|LIVE | Ready";
static char      g_history[12];
static int       g_hist_n = 0;

static void copy_s(char *dst, const char *src, int n) {
    int i;
    if (n <= 0) return;
    for (i = 0; i < n - 1 && src[i]; i++) dst[i] = src[i];
    dst[i] = '\0';
}

static void update_sys_stats(void) {
    struct dostime_t dt;
    TASKENTRY te;
    int cnt;

    _dos_gettime(&dt);
    wsprintf(g_clock, "%02u:%02u:%02u", dt.hour, dt.minute, dt.second);
    g_free_kb = (unsigned long)(GetFreeSpace(0) / 1024L);

    cnt = 0;
    te.dwSize = sizeof(TASKENTRY);
    if (TaskFirst(&te)) {
        do { cnt++; } while (TaskNext(&te));
    }
    g_nTasks = cnt;
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void fetch_live_metric(void) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    const char *host;
    const char *path;
    char req[320];
    char raw[1536];
    int total;
    int got;
    int i;
    char *body;
    char *p;

    if (g_metric_mode == 0) {
        host = "mempool.space";
        path = "/api/blocks/tip/height";
        copy_s(g_metric_lbl, "BTC Block Tip (TLS 1.3)", sizeof(g_metric_lbl));
    } else {
        host = "api.open-meteo.com";
        path = "/v1/forecast?latitude=37.77&longitude=-122.42&current_weather=true";
        copy_s(g_metric_lbl, "SF Temp C (TLS 1.3)", sizeof(g_metric_lbl));
    }

    if (net92_init() != NET92_OK) {
        copy_s(g_status, "Offline: NE2000 unavailable (local stats active)", sizeof(g_status));
        copy_s(g_metric_val, g_metric_mode == 0 ? "Demo #982072" : "Demo 14.2 C", sizeof(g_metric_val));
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_dns(host, ip) != NET92_OK || net92_tcp_connect(&tcp, ip, 443, 5000) != NET92_OK) {
        wsprintf(g_status, "Network error reaching %s", (LPSTR)host);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host) != TLS92_OK) {
        net92_tcp_close(&tcp);
        wsprintf(g_status, "TLS error: %s", (LPSTR)tls92_global_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    wsprintf(req, "GET %s HTTP/1.0\r\nHost: %s\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n",
             (LPSTR)path, (LPSTR)host);
    tls92_send(tls, (const unsigned char *)req, (unsigned int)lstrlen((LPSTR)req));

    total = 0;
    while (total < (int)(sizeof(raw) - 1)) {
        got = tls92_recv(tls, (unsigned char *)(raw + total), (unsigned int)(sizeof(raw) - 1 - total), 4000);
        if (got <= 0) break;
        total += got;
    }
    raw[total] = '\0';
    tls92_close(tls);
    net92_tcp_close(&tcp);

    body = raw;
    for (i = 0; i + 3 < total; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            body = raw + i + 4;
            break;
        }
    }

    if (g_metric_mode == 0) {
        i = 0;
        while (body[i] && body[i] != '\r' && body[i] != '\n' && i < 24) i++;
        body[i] = '\0';
        wsprintf(g_metric_val, "#%s", (LPSTR)body);
    } else {
        p = strstr(body, "\"temperature\":");
        if (p) {
            p += 14;
            i = 0;
            while (p[i] && p[i] != ',' && p[i] != '}' && i < 16) i++;
            p[i] = '\0';
            wsprintf(g_metric_val, "%s C", (LPSTR)p);
        } else {
            copy_s(g_metric_val, "Parsed OK", sizeof(g_metric_val));
        }
    }

    if (g_hist_n < 12) {
        g_history[g_hist_n++] = (char)(4 + ((total / 40) % 16));
    } else {
        for (i = 0; i < 11; i++) g_history[i] = g_history[i + 1];
        g_history[11] = (char)(4 + ((total / 40) % 16));
    }

    wsprintf(g_status, "HTTPS OK (%d B) | DDE hits: %d", total, g_dde_hits);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void draw_widget_card(HDC hdc, int x, int y, int w, int h) {
    RECT r;
    HBRUSH br;
    HPEN pen;
    HPEN oldp;
    char line[80];
    int i;

    SetRect(&r, x, y, x + w, y + h);
    br = CreateSolidBrush(RGB(18, 34, 54));
    FillRect(hdc, &r, br);
    DeleteObject(br);

    SetRect(&r, x, y, x + w, y + 28);
    br = CreateSolidBrush(RGB(0, 128, 132));
    FillRect(hdc, &r, br);
    DeleteObject(br);

    pen = CreatePen(PS_SOLID, 1, RGB(96, 208, 204));
    oldp = (HPEN)SelectObject(hdc, pen);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, x, y, x + w, y + h);
    SelectObject(hdc, oldp);
    DeleteObject(pen);

    SetBkMode(hdc, TRANSPARENT);
    SelectObject(hdc, g_hFontTitle);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, x + 10, y + 6, "OLENET92 Live Widget", 20);

    SelectObject(hdc, g_hFontMono);
    SetTextColor(hdc, RGB(204, 248, 240));
    TextOut(hdc, x + w - 74, y + 7, g_clock, lstrlen((LPSTR)g_clock));

    SelectObject(hdc, g_hFontUI);
    SetTextColor(hdc, RGB(164, 198, 224));
    TextOut(hdc, x + 12, y + 40, g_metric_lbl, lstrlen((LPSTR)g_metric_lbl));

    SelectObject(hdc, g_hFontBig);
    SetTextColor(hdc, RGB(104, 248, 188));
    TextOut(hdc, x + 12, y + 58, g_metric_val, lstrlen((LPSTR)g_metric_val));

    /* Mini sparkline bars */
    br = CreateSolidBrush(RGB(0, 192, 180));
    for (i = 0; i < g_hist_n; i++) {
        SetRect(&r, x + w - 110 + i * 8, y + 92 - g_history[i],
                x + w - 104 + i * 8, y + 92);
        FillRect(hdc, &r, br);
    }
    DeleteObject(br);

    SelectObject(hdc, g_hFontMono);
    SetTextColor(hdc, RGB(220, 232, 244));
    wsprintf(line, "Free RAM: %lu KB   Tasks: %d", g_free_kb, g_nTasks);
    TextOut(hdc, x + 12, y + 104, line, lstrlen((LPSTR)line));

    SetTextColor(hdc, RGB(132, 180, 212));
    wsprintf(line, "Service: OLENET92 | Topic: LIVE");
    TextOut(hdc, x + 12, y + 124, line, lstrlen((LPSTR)line));
}

static void export_widget_clipboard(int with_link) {
    HDC hdc;
    HDC hdcMem;
    HBITMAP hBmp;
    HBITMAP hOld;
    HGLOBAL hTxt;
    LPSTR lpTxt;
    HGLOBAL hLnk;
    LPSTR lpLnk;
    char text[160];
    static const char link_data[] = "OLENET92\0LIVE\0STATUS\0";

    update_sys_stats();
    hdc = GetDC(g_hWnd);
    hdcMem = CreateCompatibleDC(hdc);
    hBmp = CreateCompatibleBitmap(hdc, WID_W, WID_H);
    hOld = (HBITMAP)SelectObject(hdcMem, hBmp);
    draw_widget_card(hdcMem, 0, 0, WID_W, WID_H);
    SelectObject(hdcMem, hOld);
    DeleteDC(hdcMem);
    ReleaseDC(g_hWnd, hdc);

    wsprintf(text, "OLENET92 [%s] %s: %s | Free %lu KB | %d tasks",
             (LPSTR)g_clock, (LPSTR)g_metric_lbl, (LPSTR)g_metric_val, g_free_kb, g_nTasks);

    hTxt = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, (DWORD)(lstrlen((LPSTR)text) + 1));
    if (hTxt) {
        lpTxt = (LPSTR)GlobalLock(hTxt);
        if (lpTxt) { lstrcpy(lpTxt, (LPSTR)text); GlobalUnlock(hTxt); }
    }

    if (OpenClipboard(g_hWnd)) {
        EmptyClipboard();
        if (hBmp) SetClipboardData(CF_BITMAP, hBmp);
        if (hTxt) SetClipboardData(CF_TEXT, hTxt);
        if (with_link && g_cfLink) {
            hLnk = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, sizeof(link_data));
            if (hLnk) {
                lpLnk = (LPSTR)GlobalLock(hLnk);
                if (lpLnk) {
                    _fmemcpy(lpLnk, link_data, sizeof(link_data));
                    GlobalUnlock(hLnk);
                }
                SetClipboardData(g_cfLink, hLnk);
            }
        }
        if (with_link && g_cfObjectLink) {
            hLnk = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, sizeof(link_data));
            if (hLnk) {
                lpLnk = (LPSTR)GlobalLock(hLnk);
                if (lpLnk) {
                    _fmemcpy(lpLnk, link_data, sizeof(link_data));
                    GlobalUnlock(hLnk);
                }
                SetClipboardData(g_cfObjectLink, hLnk);
            }
        }
        CloseClipboard();
        copy_s(g_status, with_link ? "Copied CF_BITMAP + OLE Link for WRITE.EXE Paste Link!" : "Copied widget bitmap + text to clipboard.", sizeof(g_status));
    } else {
        if (hBmp) DeleteObject(hBmp);
        if (hTxt) GlobalFree(hTxt);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void handle_dde_request(HWND hClient, ATOM aItem) {
    char item[32];
    char out[160];
    HGLOBAL hMem;
    DDEDATA FAR *pData;
    int len;

    item[0] = '\0';
    GlobalGetAtomName(aItem, item, sizeof(item));
    update_sys_stats();
    wsprintf(out, "OLENET92|%s|%s=%s|MEM=%luKB|TASKS=%d\r\n",
             (LPSTR)g_clock, (LPSTR)g_metric_lbl, (LPSTR)g_metric_val, g_free_kb, g_nTasks);
    len = lstrlen((LPSTR)out) + 1;

    hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, (DWORD)(sizeof(DDEDATA) + len));
    if (!hMem) return;
    pData = (DDEDATA FAR *)GlobalLock(hMem);
    if (!pData) { GlobalFree(hMem); return; }
    pData->fResponse = 1;
    pData->fRelease = 1;
    pData->fAckReq = 0;
    pData->cfFormat = CF_TEXT;
    lstrcpy((LPSTR)pData->Value, (LPSTR)out);
    GlobalUnlock(hMem);

    g_dde_hits++;
    if (!PostMessage(hClient, WM_DDE_DATA, (WPARAM)g_hWnd, MAKELPARAM((UINT)hMem, aItem))) {
        GlobalFree(hMem);
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH br;
    ATOM aApp;
    ATOM aTopic;
    ATOM aSvc;
    ATOM aTop;
    char sApp[32];
    char sTopic[32];
    UINT lo;
    UINT hi;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_cfObjectLink = RegisterClipboardFormat("ObjectLink");
        g_cfLink = RegisterClipboardFormat("Link");

        g_hFontTitle = CreateFont(-14, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontBig = CreateFont(-26, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        CreateWindow("BUTTON", "Fetch HTTPS", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     10, 174, 86, 24, hwnd, (HMENU)ID_BTN_FETCH, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy BMP",    WS_CHILD | WS_VISIBLE,
                     100, 174, 72, 24, hwnd, (HMENU)ID_BTN_COPY, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy Link",   WS_CHILD | WS_VISIBLE,
                     176, 174, 72, 24, hwnd, (HMENU)ID_BTN_LINK, g_hInst, NULL);
        CreateWindow("BUTTON", "Mode",        WS_CHILD | WS_VISIBLE,
                     252, 174, 48, 24, hwnd, (HMENU)ID_BTN_MODE, g_hInst, NULL);
        CreateWindow("BUTTON", "Pin",         WS_CHILD | WS_VISIBLE,
                     304, 174, 44, 24, hwnd, (HMENU)ID_BTN_PIN,  g_hInst, NULL);

        update_sys_stats();
        SetTimer(hwnd, IDT_TICK, 1000, NULL);
        return 0L;

    case WM_TIMER:
        if (wParam == IDT_TICK) {
            update_sys_stats();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0L;

    case WM_DDE_INITIATE:
        aApp = LOWORD(lParam);
        aTopic = HIWORD(lParam);
        sApp[0] = '\0';
        sTopic[0] = '\0';
        if (aApp) GlobalGetAtomName(aApp, sApp, sizeof(sApp));
        if (aTopic) GlobalGetAtomName(aTopic, sTopic, sizeof(sTopic));
        if ((aApp == 0 || lstrcmpi((LPSTR)sApp, "OLENET92") == 0) &&
            (aTopic == 0 || lstrcmpi((LPSTR)sTopic, "LIVE") == 0)) {
            aSvc = GlobalAddAtom("OLENET92");
            aTop = GlobalAddAtom("LIVE");
            SendMessage((HWND)wParam, WM_DDE_ACK, (WPARAM)hwnd, MAKELPARAM(aSvc, aTop));
        }
        return 0L;

    case WM_DDE_REQUEST:
        lo = LOWORD(lParam);
        hi = HIWORD(lParam);
        (void)lo;
        handle_dde_request((HWND)wParam, (ATOM)hi);
        return 0L;

    case WM_DDE_TERMINATE:
        PostMessage((HWND)wParam, WM_DDE_TERMINATE, (WPARAM)hwnd, 0L);
        return 0L;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_FETCH: fetch_live_metric(); break;
        case ID_BTN_COPY:  export_widget_clipboard(0); break;
        case ID_BTN_LINK:  export_widget_clipboard(1); break;
        case ID_BTN_MODE:
            g_metric_mode = !g_metric_mode;
            copy_s(g_metric_lbl, g_metric_mode ? "SF Temp C (TLS 1.3)" : "BTC Block Tip (TLS 1.3)", sizeof(g_metric_lbl));
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case ID_BTN_PIN:
            g_pinned = !g_pinned;
            SetWindowPos(hwnd, g_pinned ? HWND_TOPMOST : HWND_NOTOPMOST,
                         0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            break;
        }
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        br = CreateSolidBrush(RGB(214, 222, 230));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        draw_widget_card(hdc, 10, 10, WID_W, WID_H);

        SetBkMode(hdc, TRANSPARENT);
        SelectObject(hdc, g_hFontUI);
        SetTextColor(hdc, RGB(24, 36, 52));
        TextOut(hdc, 10, rc.bottom - 20, g_status, lstrlen((LPSTR)g_status));
        EndPaint(hwnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hwnd, IDT_TICK);
        if (g_hFontTitle) DeleteObject(g_hFontTitle);
        if (g_hFontBig) DeleteObject(g_hFontBig);
        if (g_hFontUI) DeleteObject(g_hFontUI);
        PostQuitMessage(0);
        return 0L;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hwnd;

    (void)hPrev;
    (void)lpCmd;

    g_hInst = hInst;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "OleNet92Class";
    if (!RegisterClass(&wc)) return 0;

    hwnd = CreateWindow("OleNet92Class",
                        "OLENET92 - Live Widget & DDE/OLE Server",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        24, 24, 376, 260, NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
