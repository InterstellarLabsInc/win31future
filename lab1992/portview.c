#include <windows.h>
#include <stdio.h>
#include <conio.h>

/* PORTVIEW.EXE - Live Ring-0 PORTMON.386 + LABVXD.386 Telemetry Viewer */

#define PORTMON_ID       0x7A1A
#define LABVXD_ID        0x7A19
#define PORTMON_SIG      0x504D3130UL
#define LABVXD_SIG       0x1992310AUL

#define IDC_BTN_RESET    101
#define IDC_BTN_PROBE    102
#define IDT_REFRESH      1

extern int FAR PASCAL CallPmApi(DWORD FAR *pEntry, WORD wFunc, DWORD FAR *pOut4);

typedef struct tagPORTMONDATA {
    BOOL  bPresent;
    DWORD dwHookMask;
    DWORD dwCnt[6];
    DWORD dwTotal;
    DWORD dwApiCalls;
    DWORD dwBootTick;
    DWORD dwCurTick;
} PORTMONDATA;

typedef struct tagLABVXDDATA {
    BOOL  bPresent;
    DWORD dwSig;
    DWORD dwMs;
    DWORD dwCalls;
    DWORD dwVmsActive;
    DWORD dwVmsCreated;
} LABVXDDATA;

static DWORD g_pm_entry = 0;
static BOOL  g_pm_checked = FALSE;
static DWORD g_lv_entry = 0;
static BOOL  g_lv_checked = FALSE;

static PORTMONDATA g_pm;
static LABVXDDATA  g_lv;
static DWORD       g_wf = 0;
static int         g_probes = 0;

static DWORD get_vxd_pm_api(WORD wDevId)
{
    WORD lo;
    WORD hi;

    lo = 0;
    hi = 0;
    _asm {
        mov ax, 1684h
        mov bx, wDevId
        xor di, di
        mov es, di
        int 2Fh
        mov lo, di
        mov hi, es
    }
    return MAKELONG(lo, hi);
}

static void poll_vxds(void)
{
    DWORD out[4];

    g_wf = GetWinFlags();

    if (!g_pm_checked) {
        g_pm_checked = TRUE;
        if (g_wf & WF_ENHANCED) {
            g_pm_entry = get_vxd_pm_api(PORTMON_ID);
        } else {
            g_pm_entry = 0;
        }
    }

    if (!g_lv_checked) {
        g_lv_checked = TRUE;
        if (g_wf & WF_ENHANCED) {
            g_lv_entry = get_vxd_pm_api(LABVXD_ID);
        } else {
            g_lv_entry = 0;
        }
    }

    g_pm.bPresent = FALSE;
    if (g_pm_entry) {
        out[0] = out[1] = out[2] = out[3] = 0;
        CallPmApi((DWORD FAR *)g_pm_entry, 0, (DWORD FAR *)out);
        if (out[0] == PORTMON_SIG) {
            g_pm.bPresent = TRUE;
            g_pm.dwHookMask = out[1];
            g_pm.dwCnt[0] = out[2];
            g_pm.dwCnt[1] = out[3];

            out[0] = out[1] = out[2] = out[3] = 0;
            CallPmApi((DWORD FAR *)g_pm_entry, 1, (DWORD FAR *)out);
            g_pm.dwCnt[2] = out[1];
            g_pm.dwCnt[3] = out[2];
            g_pm.dwCnt[4] = out[3];

            out[0] = out[1] = out[2] = out[3] = 0;
            CallPmApi((DWORD FAR *)g_pm_entry, 2, (DWORD FAR *)out);
            g_pm.dwCnt[5] = out[1];
            g_pm.dwTotal = out[2];
            g_pm.dwApiCalls = out[3];

            out[0] = out[1] = out[2] = out[3] = 0;
            CallPmApi((DWORD FAR *)g_pm_entry, 4, (DWORD FAR *)out);
            g_pm.dwBootTick = out[1];
            g_pm.dwCurTick = out[2];
        }
    }

    g_lv.bPresent = FALSE;
    if (g_lv_entry) {
        out[0] = out[1] = out[2] = out[3] = 0;
        CallPmApi((DWORD FAR *)g_lv_entry, 0, (DWORD FAR *)out);
        if (out[0] == LABVXD_SIG) {
            g_lv.bPresent = TRUE;
            g_lv.dwSig = out[0];
            g_lv.dwMs = out[1];
            g_lv.dwCalls = out[2];
            g_lv.dwVmsActive = out[3] & 0xFFFFUL;
            g_lv.dwVmsCreated = out[3] >> 16;
        }
    }
}

static void reset_portmon(void)
{
    DWORD out[4];

    if (!g_pm_entry) {
        return;
    }
    out[0] = out[1] = out[2] = out[3] = 0;
    CallPmApi((DWORD FAR *)g_pm_entry, 3, (DWORD FAR *)out);
}

static void draw_bevel_box(HDC hdc, int l, int t, int r, int b, BOOL bSunken)
{
    HPEN hLight;
    HPEN hDark;
    HPEN hOld;

    hLight = CreatePen(PS_SOLID, 1, bSunken ? RGB(128, 128, 128) : RGB(255, 255, 255));
    hDark  = CreatePen(PS_SOLID, 1, bSunken ? RGB(255, 255, 255) : RGB(128, 128, 128));

    hOld = SelectObject(hdc, hLight);
    MoveTo(hdc, l, b - 1);
    LineTo(hdc, l, t);
    LineTo(hdc, r - 1, t);

    SelectObject(hdc, hDark);
    MoveTo(hdc, r - 1, t);
    LineTo(hdc, r - 1, b - 1);
    LineTo(hdc, l, b - 1);

    SelectObject(hdc, hOld);
    DeleteObject(hLight);
    DeleteObject(hDark);
}

static void paint_view(HWND hWnd, HDC hdc)
{
    static char *portNames[6] = {
        "3C8h  VGA Pal Idx",
        "3C9h  VGA Pal Dat",
        "388h  OPL3 Addr  ",
        "389h  OPL3 Data  ",
        "040h  PIT Ch0    ",
        "060h  KBD Data   "
    };
    RECT rc;
    HBRUSH hFace;
    HBRUSH hTitle;
    HBRUSH hBar;
    HBRUSH hDark;
    HFONT hFont;
    HFONT hOldFont;
    DWORD dwMax;
    DWORD dwFreeK;
    char buf[120];
    char *pszCpu;
    int i;
    int y;
    int barW;
    BOOL bHooked;

    GetClientRect(hWnd, &rc);
    hFace  = CreateSolidBrush(RGB(192, 192, 192));
    hTitle = CreateSolidBrush(RGB(0, 0, 128));
    hBar   = CreateSolidBrush(RGB(0, 128, 128));
    hDark  = CreateSolidBrush(RGB(24, 32, 40));

    FillRect(hdc, &rc, hFace);

    hFont = GetStockObject(SYSTEM_FIXED_FONT);
    hOldFont = SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);

    /* Header bar */
    rc.left = 8; rc.top = 8; rc.right = 492; rc.bottom = 34;
    FillRect(hdc, &rc, hTitle);
    draw_bevel_box(hdc, 8, 8, 492, 34, FALSE);
    SetTextColor(hdc, RGB(255, 255, 255));
    if (g_wf & WF_ENHANCED) {
        lstrcpy(buf, "MODE: 386 ENHANCED  |  RING-0 VXD MONITOR");
    } else if (g_wf & WF_STANDARD) {
        lstrcpy(buf, "MODE: STANDARD (286)  |  RING-0 VXDS OFFLINE");
    } else {
        lstrcpy(buf, "MODE: REAL/OTHER  |  RING-0 VXDS OFFLINE");
    }
    TextOut(hdc, 18, 14, buf, lstrlen(buf));

    /* System summary line */
    pszCpu = "286";
    if (g_wf & WF_CPU486) {
        pszCpu = "486";
    } else if (g_wf & WF_CPU386) {
        pszCpu = "386";
    }
    dwFreeK = GetFreeSpace(0) / 1024UL;
    SetTextColor(hdc, RGB(0, 0, 0));
    sprintf(buf, "CPU: %s  |  WinFlags: 0x%08lX  |  Free: %lu KB  |  Probes: %d",
            pszCpu, g_wf, dwFreeK, g_probes);
    TextOut(hdc, 12, 42, buf, lstrlen(buf));

    /* PORTMON panel */
    draw_bevel_box(hdc, 8, 64, 492, 224, TRUE);
    rc.left = 9; rc.top = 65; rc.right = 491; rc.bottom = 223;
    FillRect(hdc, &rc, hDark);

    SetTextColor(hdc, RGB(0, 255, 192));
    if (g_pm.bPresent) {
        sprintf(buf, "PORTMON.386 (7A1Ah) ONLINE  Mask=0x%02lX  Hits=%lu  API=%lu",
                g_pm.dwHookMask, g_pm.dwTotal, g_pm.dwApiCalls);
    } else if (g_wf & WF_ENHANCED) {
        lstrcpy(buf, "PORTMON.386 (7A1Ah): NOT LOADED IN SYSTEM.INI");
    } else {
        lstrcpy(buf, "PORTMON.386 (7A1Ah): REQUIRES 386 ENHANCED MODE (WIN /3)");
    }
    TextOut(hdc, 16, 72, buf, lstrlen(buf));

    dwMax = 1;
    for (i = 0; i < 6; i++) {
        if (g_pm.dwCnt[i] > dwMax) {
            dwMax = g_pm.dwCnt[i];
        }
    }

    y = 96;
    for (i = 0; i < 6; i++) {
        bHooked = g_pm.bPresent && ((g_pm.dwHookMask & (1UL << i)) != 0);
        if (g_pm.bPresent) {
            if (bHooked) {
                SetTextColor(hdc, RGB(128, 255, 128));
                sprintf(buf, "%s [HOOKED]   %9lu", portNames[i], g_pm.dwCnt[i]);
            } else {
                SetTextColor(hdc, RGB(255, 192, 96));
                sprintf(buf, "%s [SYS-VXD]        n/a", portNames[i]);
            }
        } else {
            SetTextColor(hdc, RGB(160, 176, 192));
            sprintf(buf, "%s [OFFLINE]        ---", portNames[i]);
        }
        TextOut(hdc, 16, y, buf, lstrlen(buf));

        rc.left = 340; rc.top = y + 2; rc.right = 482; rc.bottom = y + 14;
        draw_bevel_box(hdc, 339, y + 1, 483, y + 15, TRUE);
        if (bHooked && g_pm.dwCnt[i] > 0) {
            barW = (int)((g_pm.dwCnt[i] * 140UL) / dwMax);
            if (barW < 2) {
                barW = 2;
            }
            if (barW > 140) {
                barW = 140;
            }
            rc.left = 341; rc.top = y + 3; rc.right = 341 + barW; rc.bottom = y + 13;
            FillRect(hdc, &rc, hBar);
        }
        y += 20;
    }

    /* LABVXD panel */
    draw_bevel_box(hdc, 8, 234, 492, 294, TRUE);
    rc.left = 9; rc.top = 235; rc.right = 491; rc.bottom = 293;
    FillRect(hdc, &rc, hDark);

    if (g_lv.bPresent) {
        SetTextColor(hdc, RGB(128, 224, 255));
        sprintf(buf, "LABVXD.386 (7A19h) ONLINE   Sig=0x%08lX", g_lv.dwSig);
        TextOut(hdc, 16, 244, buf, lstrlen(buf));
        SetTextColor(hdc, RGB(224, 240, 255));
        sprintf(buf, "Uptime: %lu ms   VMs: %lu/%lu   API Calls: %lu",
                g_lv.dwMs, g_lv.dwVmsActive, g_lv.dwVmsCreated, g_lv.dwCalls);
        TextOut(hdc, 16, 266, buf, lstrlen(buf));
    } else if (g_wf & WF_ENHANCED) {
        SetTextColor(hdc, RGB(255, 192, 96));
        lstrcpy(buf, "LABVXD.386 (7A19h): NOT LOADED IN SYSTEM.INI");
        TextOut(hdc, 16, 244, buf, lstrlen(buf));
        SetTextColor(hdc, RGB(180, 196, 212));
        lstrcpy(buf, "Add device=labvxd.386 & device=portmon.386 to [386Enh].");
        TextOut(hdc, 16, 266, buf, lstrlen(buf));
    } else {
        SetTextColor(hdc, RGB(255, 224, 128));
        lstrcpy(buf, "LABVXD.386 (7A19h): STANDARD MODE (NO VMM/RING-0)");
        TextOut(hdc, 16, 244, buf, lstrlen(buf));
        SetTextColor(hdc, RGB(180, 196, 212));
        lstrcpy(buf, "Launch Windows with WIN /3 to activate Ring-0 VxDs.");
        TextOut(hdc, 16, 266, buf, lstrlen(buf));
    }

    SelectObject(hdc, hOldFont);
    DeleteObject(hFace);
    DeleteObject(hTitle);
    DeleteObject(hBar);
    DeleteObject(hDark);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    int v;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Reset Counters",
                     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     12, 304, 140, 26, hWnd, (HMENU)IDC_BTN_RESET,
                     ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        CreateWindow("BUTTON", "Probe OPL3 (388h)",
                     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     164, 304, 160, 26, hWnd, (HMENU)IDC_BTN_PROBE,
                     ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        poll_vxds();
        SetTimer(hWnd, IDT_REFRESH, 500, NULL);
        return 0;

    case WM_TIMER:
        poll_vxds();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_COMMAND:
        if (wParam == IDC_BTN_RESET) {
            reset_portmon();
            poll_vxds();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == IDC_BTN_PROBE) {
            v = inp(0x388);
            (void)v;
            g_probes++;
            poll_vxds();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_view(hWnd, hdc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_REFRESH);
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

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "PortViewClass";
    RegisterClass(&wc);

    hWnd = CreateWindow("PortViewClass",
                        "PortView - Ring-0 PORTMON + LABVXD Monitor",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        140, 100, 508, 368,
                        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
