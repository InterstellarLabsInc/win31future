/*
 * ping92.c - Windows 3.1 Future Edition NE2000 ICMP Ping Tool (PING92.EXE)
 *
 * Uses clean-room net92 NE2000 Ethernet + ARP + UDP/DNS + ICMP Echo library.
 * Zero COM ports, zero external TSRs. Pure ANSI C89 / Microsoft C 6.0.
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"

#define ID_HOST     201
#define ID_PING     202
#define ID_PRESET1  203
#define ID_PRESET2  204
#define ID_PRESET3  205
#define ID_CLEAR    206
#define ID_LOG      207

static HINSTANCE g_hInst = NULL;
static HWND g_hHost = NULL;
static HWND g_hLog = NULL;
static HWND g_hInfo = NULL;
static char g_logbuf[2048];
static int g_busy = 0;

static void append_log(const char *line)
{
    int cur_len;
    int add_len;
    cur_len = (int)strlen(g_logbuf);
    add_len = (int)strlen(line);
    if (cur_len + add_len + 2 >= (int)sizeof(g_logbuf)) {
        g_logbuf[0] = '\0';
        cur_len = 0;
    }
    if (cur_len + add_len < (int)sizeof(g_logbuf) - 1) {
        strcat(g_logbuf, line);
    }
    SetWindowText(g_hLog, (LPSTR)g_logbuf);
    UpdateWindow(g_hLog);
}

static void refresh_nic_info(void)
{
    unsigned char mac[6];
    unsigned char ip[4];
    char buf[120];
    if (net92_init() == NET92_OK && net92_get_mac(mac) == NET92_OK) {
        net92_get_local_ip(ip);
        sprintf(buf, "NE2000 0x300 | MAC %02X:%02X:%02X:%02X:%02X:%02X | IP %u.%u.%u.%u",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                ip[0], ip[1], ip[2], ip[3]);
    } else {
        sprintf(buf, "NE2000 ERROR: %s", net92_last_err());
    }
    SetWindowText(g_hInfo, (LPSTR)buf);
}

static void run_ping(const char *target)
{
    unsigned char ip[4];
    unsigned int ms;
    int rc;
    int i;
    int recv;
    unsigned int sum_ms;
    char line[128];
    HCURSOR old_cur;

    if (g_busy || !target || !target[0]) {
        return;
    }
    g_busy = 1;
    SetWindowText(g_hHost, (LPSTR)target);
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));

    refresh_nic_info();
    sprintf(line, "Resolving %s...\r\n", target);
    append_log(line);

    rc = net92_dns(target, ip);
    if (rc != NET92_OK) {
        sprintf(line, "  FAIL: %s\r\n\r\n", net92_last_err());
        append_log(line);
        SetCursor(old_cur);
        g_busy = 0;
        return;
    }

    sprintf(line, "Pinging %s [%u.%u.%u.%u] with 32 bytes:\r\n",
            target, ip[0], ip[1], ip[2], ip[3]);
    append_log(line);

    recv = 0;
    sum_ms = 0;
    for (i = 1; i <= 4; i++) {
        ms = 0;
        rc = net92_ping(ip, 1800, &ms);
        if (rc == NET92_OK) {
            recv++;
            sum_ms += ms;
            sprintf(line, "  Reply #%d from %u.%u.%u.%u: bytes=32 time=%ums TTL=64\r\n",
                    i, ip[0], ip[1], ip[2], ip[3], ms);
        } else {
            sprintf(line, "  Reply #%d timeout (%s)\r\n", i, net92_last_err());
        }
        append_log(line);
    }

    if (recv > 0) {
        sprintf(line, "Stats: sent=4, recv=%d, lost=%d, avg=%ums\r\n\r\n",
                recv, 4 - recv, sum_ms / (unsigned int)recv);
    } else {
        sprintf(line, "Stats: sent=4, recv=0, lost=4 (SLiRP/firewall may drop ICMP)\r\n\r\n");
    }
    append_log(line);

    SetCursor(old_cur);
    g_busy = 0;
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char host[96];
    HFONT hFont;
    PAINTSTRUCT ps;
    RECT rc;
    HBRUSH hBr;

    switch (msg) {
    case WM_CREATE:
        hFont = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        g_hInfo = CreateWindow("STATIC", "NE2000 0x300 (initializing...)",
                               WS_CHILD | WS_VISIBLE | SS_LEFT,
                               8, 6, 444, 18, hWnd, NULL, g_hInst, NULL);
        g_hHost = CreateWindow("EDIT", "10.0.2.2",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                               8, 28, 300, 22, hWnd, (HMENU)ID_HOST, g_hInst, NULL);
        CreateWindow("BUTTON", "Ping", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     314, 27, 68, 24, hWnd, (HMENU)ID_PING, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     386, 27, 66, 24, hWnd, (HMENU)ID_CLEAR, g_hInst, NULL);

        CreateWindow("BUTTON", "10.0.2.2 (Host)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     8, 56, 144, 24, hWnd, (HMENU)ID_PRESET1, g_hInst, NULL);
        CreateWindow("BUTTON", "10.0.2.3 (DNS)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     158, 56, 144, 24, hWnd, (HMENU)ID_PRESET2, g_hInst, NULL);
        CreateWindow("BUTTON", "1.1.1.1 (Net)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     308, 56, 144, 24, hWnd, (HMENU)ID_PRESET3, g_hInst, NULL);

        g_hLog = CreateWindow("EDIT", "",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                              ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                              8, 86, 444, 198, hWnd, (HMENU)ID_LOG, g_hInst, NULL);

        SendMessage(g_hHost, WM_SETFONT, (WPARAM)hFont, FALSE);
        SendMessage(g_hLog, WM_SETFONT, (WPARAM)hFont, FALSE);

        g_logbuf[0] = '\0';
        append_log("Windows 3.1 Future Edition - Ping92 (NE2000 ICMP)\r\n"
                   "Click a preset button or enter a host/IP and click Ping.\r\n\r\n");
        refresh_nic_info();
        return 0;

    case WM_PAINT:
        BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        hBr = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(ps.hdc, &rc, hBr);
        DeleteObject(hBr);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_PING:
            GetWindowText(g_hHost, (LPSTR)host, sizeof(host));
            run_ping(host);
            return 0;
        case ID_PRESET1:
            run_ping("10.0.2.2");
            return 0;
        case ID_PRESET2:
            run_ping("10.0.2.3");
            return 0;
        case ID_PRESET3:
            run_ping("1.1.1.1");
            return 0;
        case ID_CLEAR:
            g_logbuf[0] = '\0';
            SetWindowText(g_hLog, "");
            return 0;
        }
        break;

    case WM_DESTROY:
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
    (void)lpCmd;

    g_hInst = hInst;
    if (!hPrev) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "Ping92Class";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("Ping92Class", "Ping92 - NE2000 ICMP Utility",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        CW_USEDEFAULT, CW_USEDEFAULT, 468, 324,
                        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetFocus() == g_hHost) {
            SendMessage(hWnd, WM_COMMAND, ID_PING, 0L);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
