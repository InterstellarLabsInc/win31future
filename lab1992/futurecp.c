#include <windows.h>
#include <cpl.h>
#include <toolhelp.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>

/* FUTURECP.CPL - Windows 3.1 Future Edition Control Panel Applet DLL */

#define ID_BTN_THEME    101
#define ID_BTN_TASKBAR  102
#define ID_BTN_GEMINI   103
#define ID_BTN_PORTVIEW 104
#define ID_BTN_STORE92  105
#define ID_BTN_MSGSPY   106
#define ID_BTN_LOUPE92  107
#define ID_BTN_WEB92    108
#define ID_BTN_PING92   109
#define ID_BTN_CLOSE    110

#define TIMER_REFRESH   1

static HINSTANCE g_hInst = NULL;
static BOOL g_fOpen = FALSE;
static HWND g_hwndDlg = NULL;

static int count_tasks(void) {
    TASKENTRY te;
    int count;
    BOOL ok;

    count = 0;
    te.dwSize = sizeof(TASKENTRY);
    ok = TaskFirst(&te);
    while (ok) {
        count++;
        ok = TaskNext(&te);
    }
    return count;
}

static int probe_ne2000(void) {
    BYTE cr;
    cr = (BYTE)inp(0x300);
    if (cr == 0xFF) return 0;
    return 1;
}

static int probe_opl3(void) {
    BYTE st;
    st = (BYTE)inp(0x388);
    if (st == 0xFF) return 0;
    return 1;
}

static void draw_bevel_box(HDC hdc, int x1, int y1, int x2, int y2, int sunken) {
    HPEN pTop, pBot, oldP;

    pTop = CreatePen(PS_SOLID, 1, sunken ? RGB(128, 128, 128) : RGB(255, 255, 255));
    pBot = CreatePen(PS_SOLID, 1, sunken ? RGB(255, 255, 255) : RGB(128, 128, 128));

    oldP = SelectObject(hdc, pTop);
    MoveTo(hdc, x1, y2);
    LineTo(hdc, x1, y1);
    LineTo(hdc, x2, y1);

    SelectObject(hdc, pBot);
    MoveTo(hdc, x2, y1);
    LineTo(hdc, x2, y2);
    LineTo(hdc, x1, y2);

    SelectObject(hdc, oldP);
    DeleteObject(pTop);
    DeleteObject(pBot);
}

static void paint_panel(HWND hWnd) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    HBRUSH br;
    HFONT hFont, oldF;
    DWORD ver;
    DWORD wf;
    DWORD freeKB;
    int sw, sh, bpp, planes, nCols;
    int tasks;
    UINT resSys, resGdi, resUsr;
    int neOk, oplOk;
    char line[96];
    int y;

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);

    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    /* Banner header */
    rc.left = 10;
    rc.top = 10;
    rc.right = 408;
    rc.bottom = 44;
    br = CreateSolidBrush(RGB(0, 0, 128));
    FillRect(hdc, &rc, br);
    DeleteObject(br);
    draw_bevel_box(hdc, 10, 10, 408, 44, 0);

    SetBkMode(hdc, TRANSPARENT);
    hFont = GetStockObject(SYSTEM_FONT);
    oldF = SelectObject(hdc, hFont);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 20, 19, "Windows 3.1 Future Edition  -  Control Applet", 45);

    /* Info panel box */
    draw_bevel_box(hdc, 10, 52, 408, 194, 1);

    ver = GetVersion();
    wf = GetWinFlags();
    freeKB = GetFreeSpace(0) / 1024L;
    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    bpp = GetDeviceCaps(hdc, BITSPIXEL);
    planes = GetDeviceCaps(hdc, PLANES);
    nCols = GetDeviceCaps(hdc, NUMCOLORS);
    tasks = count_tasks();
    resSys = GetFreeSystemResources(GFSR_SYSTEMRESOURCES);
    resGdi = GetFreeSystemResources(GFSR_GDIRESOURCES);
    resUsr = GetFreeSystemResources(GFSR_USERRESOURCES);
    neOk = probe_ne2000();
    oplOk = probe_opl3();

    SetTextColor(hdc, RGB(0, 0, 0));
    y = 62;

    wsprintf(line, "Windows: %u.%02u  |  Mode: %s",
             (WORD)(ver & 0xFF), (WORD)((ver >> 8) & 0xFF),
             (wf & WF_ENHANCED) ? (LPSTR)"386 Enhanced" : (LPSTR)"Standard (286/386)");
    TextOut(hdc, 20, y, line, lstrlen(line));
    y += 20;

    wsprintf(line, "Display: %dx%d  (%d-bit, %d planes, %d colors)",
             sw, sh, bpp * planes, planes, nCols);
    TextOut(hdc, 20, y, line, lstrlen(line));
    y += 20;

    wsprintf(line, "Free Memory: %lu KB (%lu.%lu MB)  |  Active Tasks: %d",
             freeKB, freeKB / 1024L, (freeKB % 1024L) / 102L, tasks);
    TextOut(hdc, 20, y, line, lstrlen(line));
    y += 20;

    wsprintf(line, "Resources: Sys %u%%   GDI %u%%   USER %u%%",
             resSys, resGdi, resUsr);
    TextOut(hdc, 20, y, line, lstrlen(line));
    y += 20;

    wsprintf(line, "Network: NE2000 (300h)=%s  |  SLiRP NAT",
             neOk ? (LPSTR)"OK" : (LPSTR)"N/A");
    TextOut(hdc, 20, y, line, lstrlen(line));
    y += 20;

    wsprintf(line, "HTTP: 10.0.2.2:8080  |  OPL3 FM (388h): %s",
             oplOk ? (LPSTR)"Present" : (LPSTR)"Absent");
    TextOut(hdc, 20, y, line, lstrlen(line));

    SetTextColor(hdc, RGB(0, 0, 128));
    TextOut(hdc, 12, 200, "Quick Launch Future Edition Tools:", 34);

    SelectObject(hdc, oldF);
    EndPaint(hWnd, &ps);
}

long FAR PASCAL _export FutureCpWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Theme92",  WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            10,  220, 92, 24, hWnd, (HMENU)ID_BTN_THEME, g_hInst, NULL);
        CreateWindow("BUTTON", "Taskbar",  WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            110, 220, 92, 24, hWnd, (HMENU)ID_BTN_TASKBAR, g_hInst, NULL);
        CreateWindow("BUTTON", "Gemini92", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            210, 220, 92, 24, hWnd, (HMENU)ID_BTN_GEMINI, g_hInst, NULL);
        CreateWindow("BUTTON", "PortView", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            310, 220, 98, 24, hWnd, (HMENU)ID_BTN_PORTVIEW, g_hInst, NULL);

        CreateWindow("BUTTON", "Store92",  WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            10,  250, 92, 24, hWnd, (HMENU)ID_BTN_STORE92, g_hInst, NULL);
        CreateWindow("BUTTON", "Web92",    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            110, 250, 92, 24, hWnd, (HMENU)ID_BTN_WEB92, g_hInst, NULL);
        CreateWindow("BUTTON", "Ping92",   WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            210, 250, 92, 24, hWnd, (HMENU)ID_BTN_PING92, g_hInst, NULL);
        CreateWindow("BUTTON", "MsgSpy92", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            310, 250, 98, 24, hWnd, (HMENU)ID_BTN_MSGSPY, g_hInst, NULL);

        CreateWindow("BUTTON", "Loupe92",  WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            10,  280, 92, 24, hWnd, (HMENU)ID_BTN_LOUPE92, g_hInst, NULL);
        CreateWindow("BUTTON", "Close",    WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            310, 280, 98, 24, hWnd, (HMENU)ID_BTN_CLOSE, g_hInst, NULL);

        SetTimer(hWnd, TIMER_REFRESH, 1000, NULL);
        return 0;

    case WM_TIMER:
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_THEME:    WinExec("THEME92.EXE", SW_SHOW); break;
        case ID_BTN_TASKBAR:  WinExec("TASKBAR.EXE", SW_SHOW); break;
        case ID_BTN_GEMINI:   WinExec("GEMINI92.EXE", SW_SHOW); break;
        case ID_BTN_PORTVIEW: WinExec("PORTVIEW.EXE", SW_SHOW); break;
        case ID_BTN_STORE92:  WinExec("STORE92.EXE", SW_SHOW); break;
        case ID_BTN_WEB92:    WinExec("WEB92.EXE", SW_SHOW); break;
        case ID_BTN_PING92:   WinExec("PING92.EXE", SW_SHOW); break;
        case ID_BTN_MSGSPY:   WinExec("MSGSPY92.EXE", SW_SHOW); break;
        case ID_BTN_LOUPE92:  WinExec("LOUPE92.EXE", SW_SHOW); break;
        case ID_BTN_CLOSE:    DestroyWindow(hWnd); break;
        }
        return 0;

    case WM_PAINT:
        paint_panel(hWnd);
        return 0;

    case WM_CLOSE:
        DestroyWindow(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, TIMER_REFRESH);
        g_hwndDlg = NULL;
        g_fOpen = FALSE;
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

static void open_future_dialog(HWND hwndCpl) {
    WNDCLASS wc;
    MSG msg;
    int sx, sy, w, h;

    if (g_fOpen) {
        if (g_hwndDlg && IsWindow(g_hwndDlg)) {
            BringWindowToTop(g_hwndDlg);
            SetActiveWindow(g_hwndDlg);
        }
        return;
    }

    if (!GetClassInfo(g_hInst, "FutureCpWndClass", &wc)) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = FutureCpWndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = g_hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "FutureCpWndClass";
        if (!RegisterClass(&wc)) return;
    }

    w = 426;
    h = 340;
    sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;

    g_hwndDlg = CreateWindow("FutureCpWndClass",
        "Windows 3.1 Future Edition",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        sx, sy, w, h, hwndCpl, NULL, g_hInst, NULL);
    if (!g_hwndDlg) return;

    g_fOpen = TRUE;
    if (hwndCpl) EnableWindow(hwndCpl, FALSE);
    ShowWindow(g_hwndDlg, SW_SHOW);
    UpdateWindow(g_hwndDlg);

    while (g_fOpen && GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    if (hwndCpl) {
        EnableWindow(hwndCpl, TRUE);
        SetActiveWindow(hwndCpl);
    }
}

LRESULT FAR PASCAL _export CPlApplet(HWND hwndCpl, UINT msg,
                                     LPARAM lParam1, LPARAM lParam2) {
    LPNEWCPLINFO lpNew;

    (void)lParam1;
    switch (msg) {
    case CPL_INIT:
        return 1L;

    case CPL_GETCOUNT:
        return 1L;

    case CPL_NEWINQUIRE:
        lpNew = (LPNEWCPLINFO)lParam2;
        if (!lpNew) return 0L;
        lpNew->dwSize = sizeof(NEWCPLINFO);
        lpNew->dwFlags = 0;
        lpNew->dwHelpContext = 0;
        lpNew->lData = 0L;
        lpNew->hIcon = LoadIcon(NULL, IDI_ASTERISK);
        lstrcpy(lpNew->szName, "Future Ed.");
        lstrcpy(lpNew->szInfo, "Windows 3.1 Future Edition Info & Quick Launcher");
        lpNew->szHelpFile[0] = 0;
        return 1L;

    case CPL_INQUIRE:
        return 0L;

    case CPL_SELECT:
        return 0L;

    case CPL_DBLCLK:
        open_future_dialog(hwndCpl);
        return 0L;

    case CPL_STOP:
        return 0L;

    case CPL_EXIT:
        return 0L;
    }
    return 0L;
}

int FAR PASCAL LibMain(HINSTANCE hInstance, WORD wDataSeg,
                       WORD cbHeapSize, LPSTR lpszCmdLine) {
    (void)wDataSeg;
    (void)lpszCmdLine;
    g_hInst = hInstance;
    if (cbHeapSize > 0) {
        UnlockData(0);
    }
    return 1;
}

int FAR PASCAL _export WEP(int bSystemExit) {
    (void)bSystemExit;
    return 1;
}
