#include <windows.h>
#include <shellapi.h>
#include <toolhelp.h>
#include <stdio.h>
#include <string.h>

/* TASKBAR.EXE - Windows 95-style Start Menu, Live Task Bar & System Tray for Win 3.1! */
#define ID_START     700
#define ID_TASK_BASE 710
#define MAX_TASKS    6

#define IDM_GEMINI   801
#define IDM_RAY92    802
#define IDM_FMTRACK  803
#define IDM_THEME92  804
#define IDM_NOTEPAD  805
#define IDM_CUBE3D   806
#define IDM_PLASMA   807
#define IDM_SPYPRO   808
#define IDM_WINFILE  809
#define IDM_CONTROL  810
#define IDM_WINMINE  811
#define IDM_SOL      812
#define IDM_ABOUT    813

static HINSTANCE g_hInst;
static HWND g_hWnd;
static HWND g_hStart;
static HWND g_hTaskBtns[MAX_TASKS];
static HTASK g_taskHandles[MAX_TASKS];
static int g_nTasks = 0;
static HWND g_foundHwnd = NULL;
static HTASK g_targetTask = NULL;
static char g_tray[48];

BOOL CALLBACK _export FindTaskWnd(HWND hwnd, LPARAM lParam) {
    (void)lParam;
    if (IsWindowVisible(hwnd) && GetParent(hwnd) == NULL && hwnd != g_hWnd) {
        if (GetWindowTask(hwnd) == g_targetTask) {
            g_foundHwnd = hwnd;
            return FALSE;
        }
    }
    return TRUE;
}

static void refresh_tasks(void) {
    TASKENTRY te;
    BOOL ok;
    int idx = 0;
    int x = 68;
    int i;
    DWORD freeKB = GetFreeSpace(0) / 1024L;
    DWORD secs = GetTickCount() / 1000L;
    wsprintf(g_tray, "%lu.%luM  %02lu:%02lu", freeKB / 1024L, (freeKB % 1024L) / 102L,
             (secs / 60L) % 60L, secs % 60L);

    te.dwSize = sizeof(TASKENTRY);
    ok = TaskFirst(&te);
    while (ok && idx < MAX_TASKS) {
        if (lstrcmpi(te.szModule, "TASKBAR") != 0 && lstrcmpi(te.szModule, "PROGMAN") != 0) {
            if (!g_hTaskBtns[idx]) {
                g_hTaskBtns[idx] = CreateWindow("BUTTON", te.szModule,
                    WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,
                    x, 3, 94, 22, g_hWnd, (HMENU)(ID_TASK_BASE + idx), g_hInst, NULL);
            } else {
                SetWindowText(g_hTaskBtns[idx], te.szModule);
                ShowWindow(g_hTaskBtns[idx], SW_SHOW);
            }
            g_taskHandles[idx] = te.hTask;
            x += 98;
            idx++;
        }
        ok = TaskNext(&te);
    }
    for (i = idx; i < MAX_TASKS; i++) {
        if (g_hTaskBtns[i]) ShowWindow(g_hTaskBtns[i], SW_HIDE);
        g_taskHandles[i] = NULL;
    }
    g_nTasks = idx;
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void show_start_menu(void) {
    HMENU hMenu = CreatePopupMenu();
    RECT rc;
    AppendMenu(hMenu, MF_STRING, IDM_GEMINI,  "Gemini AI Copilot (COM1)...");
    AppendMenu(hMenu, MF_STRING, IDM_RAY92,   "RAY92 3D Raycaster");
    AppendMenu(hMenu, MF_STRING, IDM_FMTRACK, "OPL3 FM Synthesizer");
    AppendMenu(hMenu, MF_STRING, IDM_THEME92, "Theme Studio (AI/Pro)");
    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenu(hMenu, MF_STRING, IDM_CUBE3D,  "OPENGL92 3D Cube");
    AppendMenu(hMenu, MF_STRING, IDM_PLASMA,  "Mode 13h Plasma");
    AppendMenu(hMenu, MF_STRING, IDM_SPYPRO,  "SPYPRO Profiler");
    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenu(hMenu, MF_STRING, IDM_NOTEPAD, "Notepad (Gemini Edition)");
    AppendMenu(hMenu, MF_STRING, IDM_WINFILE, "File Manager");
    AppendMenu(hMenu, MF_STRING, IDM_CONTROL, "Control Panel");
    AppendMenu(hMenu, MF_STRING, IDM_WINMINE, "Minesweeper");
    AppendMenu(hMenu, MF_STRING, IDM_SOL,     "Solitaire");
    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenu(hMenu, MF_STRING, IDM_ABOUT,   "About Windows 3.1 Lab...");
    GetWindowRect(g_hStart, &rc);
    TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_LEFTBUTTON, rc.left, rc.top - 220, 0, g_hWnd, NULL);
    DestroyMenu(hMenu);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    HBRUSH br;
    HPEN pHi, pSh, oldP;
    int i, cx;
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hStart = CreateWindow("BUTTON", "Start",
            WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,
            4, 3, 58, 22, hWnd, (HMENU)ID_START, g_hInst, NULL);
        for (i = 0; i < MAX_TASKS; i++) g_hTaskBtns[i] = NULL;
        refresh_tasks();
        SetTimer(hWnd, 1, 1000, NULL);
        return 0;
    case WM_TIMER:
        refresh_tasks();
        return 0;
    case WM_COMMAND:
        if (wParam == ID_START) { show_start_menu(); return 0; }
        if (wParam >= ID_TASK_BASE && wParam < ID_TASK_BASE + MAX_TASKS) {
            int idx = (int)(wParam - ID_TASK_BASE);
            if (idx < g_nTasks && g_taskHandles[idx]) {
                g_targetTask = g_taskHandles[idx];
                g_foundHwnd = NULL;
                EnumWindows(FindTaskWnd, 0);
                if (g_foundHwnd) {
                    ShowWindow(g_foundHwnd, SW_RESTORE);
                    BringWindowToTop(g_foundHwnd);
                    SetFocus(g_foundHwnd);
                }
            }
            return 0;
        }
        switch (wParam) {
        case IDM_GEMINI:  WinExec("GEMINI92.EXE", SW_SHOW); break;
        case IDM_RAY92:   WinExec("RAY92.EXE", SW_SHOW); break;
        case IDM_FMTRACK: WinExec("FM92.EXE", SW_SHOW); break;
        case IDM_THEME92: WinExec("THEME92.EXE", SW_SHOW); break;
        case IDM_CUBE3D:  WinExec("CUBE3D.EXE", SW_SHOW); break;
        case IDM_PLASMA:  WinExec("PLASMA.EXE", SW_SHOW); break;
        case IDM_SPYPRO:  WinExec("SPYPRO.EXE", SW_SHOW); break;
        case IDM_NOTEPAD: WinExec("NOTEPAD.EXE", SW_SHOW); break;
        case IDM_WINFILE: WinExec("WINFILE.EXE", SW_SHOW); break;
        case IDM_CONTROL: WinExec("CONTROL.EXE", SW_SHOW); break;
        case IDM_WINMINE: WinExec("WINMINE.EXE", SW_SHOW); break;
        case IDM_SOL:     WinExec("SOL.EXE", SW_SHOW); break;
        case IDM_ABOUT:
            ShellAbout(hWnd, "Windows 3.1 (1992+ Alternate Timeline)",
                "Start Bar + COM1 Gemini Dreamware + 3D Raycaster + OPL3 Synth", NULL);
            break;
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cx = rc.right;
        br = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &rc, br);
        DeleteObject(br);
        pHi = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        oldP = SelectObject(hdc, pHi);
        MoveTo(hdc, 0, 0); LineTo(hdc, cx, 0);
        SelectObject(hdc, oldP); DeleteObject(pHi);

        /* Recessed system tray */
        pSh = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
        oldP = SelectObject(hdc, pSh);
        MoveTo(hdc, cx - 134, 4); LineTo(hdc, cx - 4, 4);
        MoveTo(hdc, cx - 134, 4); LineTo(hdc, cx - 134, 24);
        SelectObject(hdc, oldP); DeleteObject(pSh);
        pHi = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        oldP = SelectObject(hdc, pHi);
        MoveTo(hdc, cx - 134, 24); LineTo(hdc, cx - 4, 24);
        MoveTo(hdc, cx - 4, 4); LineTo(hdc, cx - 4, 24);
        SelectObject(hdc, oldP); DeleteObject(pHi);

        /* Green COM1 link LED dot */
        br = CreateSolidBrush(RGB(0, 192, 64));
        rc.left = cx - 128; rc.top = 10; rc.right = cx - 120; rc.bottom = 18;
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, cx - 114, 7, g_tray, lstrlen(g_tray));
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    int sw, sh;
    (void)hPrev; (void)lpCmd; (void)nShow;
    g_hInst = hInst;
    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "TaskBar92Class";
    RegisterClass(&wc);
    hWnd = CreateWindowEx(WS_EX_TOPMOST, "TaskBar92Class", "TaskBar",
        WS_POPUP | WS_VISIBLE, 0, sh - 28, sw, 28, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, SW_SHOW);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
