#include <windows.h>
#include <shellapi.h>
#include <toolhelp.h>
#include <stdio.h>
#include <string.h>

/* TASKBAR.EXE - Start Menu, 4 Virtual Desktops, Task Bar & Tray for Win 3.1 */
#define ID_START     700
#define ID_TASK_BASE 710
#define MAX_TASKS    6

#define NUM_DESKTOPS 4
#define MAX_DESK_WIN 64
#define DESK_X0      68
#define DESK_W       20
#define DESK_GAP     2
#define DESK_Y       3
#define DESK_H       22
#define TASK_X0      (DESK_X0 + NUM_DESKTOPS * (DESK_W + DESK_GAP) + 8)
#define TASK_W       84
#define TASK_GAP     4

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
#define IDM_STORE92  814
#define IDM_AUTOFIX  815
#define IDM_MSGSPY   816
#define IDM_LOUPE92  817
#define IDM_PORTVIEW 818
#define IDM_WEB92    819
#define IDM_PING92   820

static HINSTANCE g_hInst;
static HWND g_hWnd;
static HWND g_hStart;
static HWND g_hTaskBtns[MAX_TASKS];
static HTASK g_taskHandles[MAX_TASKS];
static int g_nTasks = 0;
static HWND g_foundHwnd = NULL;
static HTASK g_targetTask = NULL;
static char g_tray[48];

static int g_curDesk = 0;
static HWND g_deskHwnd[MAX_DESK_WIN];
static int g_deskId[MAX_DESK_WIN];
static int g_nDeskWin = 0;
static int g_switching = 0;

static BOOL is_shell_hwnd(HWND hwnd) {
    TASKENTRY te;
    HTASK ht;
    char cls[32];

    if (!hwnd || !IsWindow(hwnd)) return TRUE;
    if (hwnd == g_hWnd) return TRUE;
    if (hwnd == GetDesktopWindow()) return TRUE;
    if (GetParent(hwnd) != NULL) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != NULL) return TRUE;

    cls[0] = 0;
    GetClassName(hwnd, cls, sizeof(cls));
    if (lstrcmpi(cls, "Progman") == 0) return TRUE;
    if (lstrcmpi(cls, "TaskBar92Class") == 0) return TRUE;

    ht = GetWindowTask(hwnd);
    if (ht) {
        te.dwSize = sizeof(TASKENTRY);
        if (TaskFindHandle(&te, ht)) {
            if (lstrcmpi(te.szModule, "TASKBAR") == 0 ||
                lstrcmpi(te.szModule, "PROGMAN") == 0) {
                return TRUE;
            }
        }
    }
    return FALSE;
}

static int find_desk_entry(HWND hwnd) {
    int i;
    for (i = 0; i < g_nDeskWin; i++) {
        if (g_deskHwnd[i] == hwnd) return i;
    }
    return -1;
}

static void prune_desk_entries(void) {
    int i;
    int dst;
    dst = 0;
    for (i = 0; i < g_nDeskWin; i++) {
        if (IsWindow(g_deskHwnd[i])) {
            g_deskHwnd[dst] = g_deskHwnd[i];
            g_deskId[dst] = g_deskId[i];
            dst++;
        }
    }
    g_nDeskWin = dst;
}

static void track_hwnd(HWND hwnd, int desk) {
    int idx;
    idx = find_desk_entry(hwnd);
    if (idx >= 0) {
        g_deskId[idx] = desk;
        return;
    }
    if (g_nDeskWin < MAX_DESK_WIN) {
        g_deskHwnd[g_nDeskWin] = hwnd;
        g_deskId[g_nDeskWin] = desk;
        g_nDeskWin++;
    }
}

BOOL CALLBACK _export CollectDeskWnd(HWND hwnd, LPARAM lParam) {
    (void)lParam;
    if (IsWindowVisible(hwnd) && !is_shell_hwnd(hwnd)) {
        track_hwnd(hwnd, g_curDesk);
    }
    return TRUE;
}

BOOL CALLBACK _export FindTaskWnd(HWND hwnd, LPARAM lParam) {
    int allowHidden;
    allowHidden = (int)lParam;
    if (GetParent(hwnd) == NULL && hwnd != g_hWnd) {
        if (allowHidden || IsWindowVisible(hwnd)) {
            if (GetWindowTask(hwnd) == g_targetTask && !is_shell_hwnd(hwnd)) {
                g_foundHwnd = hwnd;
                return FALSE;
            }
        }
    }
    return TRUE;
}

static void refresh_tasks(void) {
    TASKENTRY te;
    BOOL ok;
    int idx;
    int x;
    int i;
    DWORD freeKB;
    DWORD secs;

    idx = 0;
    x = TASK_X0;
    freeKB = GetFreeSpace(0) / 1024L;
    secs = GetTickCount() / 1000L;
    wsprintf(g_tray, "D%d %lu.%luM %02lu:%02lu",
             g_curDesk + 1,
             freeKB / 1024L, (freeKB % 1024L) / 102L,
             (secs / 60L) % 60L, secs % 60L);

    te.dwSize = sizeof(TASKENTRY);
    ok = TaskFirst(&te);
    while (ok && idx < MAX_TASKS) {
        if (lstrcmpi(te.szModule, "TASKBAR") != 0 &&
            lstrcmpi(te.szModule, "PROGMAN") != 0) {
            if (!g_hTaskBtns[idx]) {
                g_hTaskBtns[idx] = CreateWindow("BUTTON", te.szModule,
                    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                    x, 3, TASK_W, 22, g_hWnd,
                    (HMENU)(ID_TASK_BASE + idx), g_hInst, NULL);
            } else {
                SetWindowText(g_hTaskBtns[idx], te.szModule);
                ShowWindow(g_hTaskBtns[idx], SW_SHOW);
            }
            g_taskHandles[idx] = te.hTask;
            x += TASK_W + TASK_GAP;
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

static void switch_desktop(int newDesk) {
    int i;
    HWND hwnd;

    if (newDesk < 0 || newDesk >= NUM_DESKTOPS) return;
    if (newDesk == g_curDesk || g_switching) return;

    g_switching = 1;
    prune_desk_entries();

    /* Capture all currently visible non-shell windows onto current desktop */
    EnumWindows(CollectDeskWnd, 0);

    /* Hide windows belonging to current desktop */
    for (i = 0; i < g_nDeskWin; i++) {
        hwnd = g_deskHwnd[i];
        if (g_deskId[i] == g_curDesk && IsWindow(hwnd) && !is_shell_hwnd(hwnd)) {
            if (IsWindowVisible(hwnd)) {
                ShowWindow(hwnd, SW_HIDE);
            }
        }
    }

    g_curDesk = newDesk;

    /* Show windows belonging to target desktop */
    for (i = 0; i < g_nDeskWin; i++) {
        hwnd = g_deskHwnd[i];
        if (g_deskId[i] == g_curDesk && IsWindow(hwnd) && !is_shell_hwnd(hwnd)) {
            ShowWindow(hwnd, SW_SHOW);
        }
    }

    g_switching = 0;
    refresh_tasks();
}

static void show_start_menu(void) {
    HMENU hMenu;
    RECT rc;

    hMenu = CreatePopupMenu();
    AppendMenu(hMenu, MF_STRING, IDM_WEB92,    "Web92 Browser (Internet)");
    AppendMenu(hMenu, MF_STRING, IDM_PING92,   "Ping92 ICMP Ping");
    AppendMenu(hMenu, MF_STRING, IDM_GEMINI,   "Gemini AI Copilot (HTTP)...");
    AppendMenu(hMenu, MF_STRING, IDM_STORE92,  "Dreamware App Store");
    AppendMenu(hMenu, MF_STRING, IDM_AUTOFIX,  "AutoFix Dr. Watson");
    AppendMenu(hMenu, MF_STRING, IDM_THEME92,  "Theme Studio");
    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenu(hMenu, MF_STRING, IDM_RAY92,    "RAY92 3D Raycaster");
    AppendMenu(hMenu, MF_STRING, IDM_CUBE3D,   "CUBE3D Wireframe");
    AppendMenu(hMenu, MF_STRING, IDM_PLASMA,   "Mode 13h Plasma");
    AppendMenu(hMenu, MF_STRING, IDM_FMTRACK,  "OPL3 FM Synthesizer");
    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenu(hMenu, MF_STRING, IDM_PORTVIEW, "PORTVIEW Ring-0 Stats");
    AppendMenu(hMenu, MF_STRING, IDM_SPYPRO,   "SPYPRO Profiler");
    AppendMenu(hMenu, MF_STRING, IDM_MSGSPY,   "MSGSPY92 Message Spy");
    AppendMenu(hMenu, MF_STRING, IDM_LOUPE92,  "LOUPE92 Magnifier");
    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenu(hMenu, MF_STRING, IDM_NOTEPAD,  "Notepad (Gemini Edition)");
    AppendMenu(hMenu, MF_STRING, IDM_WINFILE,  "File Manager");
    AppendMenu(hMenu, MF_STRING, IDM_CONTROL,  "Control Panel");
    AppendMenu(hMenu, MF_STRING, IDM_WINMINE,  "Minesweeper");
    AppendMenu(hMenu, MF_STRING, IDM_SOL,      "Solitaire");
    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenu(hMenu, MF_STRING, IDM_ABOUT,    "About Windows 3.1 Future...");
    GetWindowRect(g_hStart, &rc);
    TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_LEFTBUTTON,
                   rc.left, rc.top - 332, 0, g_hWnd, NULL);
    DestroyMenu(hMenu);
}

static void draw_desk_buttons(HDC hdc) {
    int i;
    int x;
    int active;
    RECT rc;
    HBRUSH br;
    HPEN pTop, pBot, oldP;
    char ch[2];

    ch[1] = 0;
    for (i = 0; i < NUM_DESKTOPS; i++) {
        x = DESK_X0 + i * (DESK_W + DESK_GAP);
        active = (i == g_curDesk);

        rc.left = x;
        rc.top = DESK_Y;
        rc.right = x + DESK_W;
        rc.bottom = DESK_Y + DESK_H;

        br = CreateSolidBrush(active ? RGB(0, 0, 128) : RGB(192, 192, 192));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        pTop = CreatePen(PS_SOLID, 1,
            active ? RGB(64, 64, 64) : RGB(255, 255, 255));
        pBot = CreatePen(PS_SOLID, 1,
            active ? RGB(255, 255, 255) : RGB(128, 128, 128));

        oldP = SelectObject(hdc, pTop);
        MoveTo(hdc, rc.left, rc.bottom - 1);
        LineTo(hdc, rc.left, rc.top);
        LineTo(hdc, rc.right - 1, rc.top);

        SelectObject(hdc, pBot);
        MoveTo(hdc, rc.right - 1, rc.top);
        LineTo(hdc, rc.right - 1, rc.bottom - 1);
        LineTo(hdc, rc.left, rc.bottom - 1);

        SelectObject(hdc, oldP);
        DeleteObject(pTop);
        DeleteObject(pBot);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, active ? RGB(255, 255, 255) : RGB(0, 0, 0));
        ch[0] = (char)('1' + i);
        DrawText(hdc, ch, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    HBRUSH br;
    HPEN pHi, pSh, oldP;
    int i, cx, mx, my, idx, deskIdx;
    int trayLeft;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hStart = CreateWindow("BUTTON", "Start",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            4, 3, 58, 22, hWnd, (HMENU)ID_START, g_hInst, NULL);
        for (i = 0; i < MAX_TASKS; i++) g_hTaskBtns[i] = NULL;
        g_nDeskWin = 0;
        g_curDesk = 0;
        refresh_tasks();
        SetTimer(hWnd, 1, 1000, NULL);
        return 0;

    case WM_TIMER:
        if (!g_switching) {
            prune_desk_entries();
            EnumWindows(CollectDeskWnd, 0);
            refresh_tasks();
        }
        return 0;

    case WM_LBUTTONDOWN:
        mx = LOWORD(lParam);
        my = HIWORD(lParam);
        if (my >= DESK_Y && my <= DESK_Y + DESK_H) {
            for (i = 0; i < NUM_DESKTOPS; i++) {
                int bx;
                bx = DESK_X0 + i * (DESK_W + DESK_GAP);
                if (mx >= bx && mx < bx + DESK_W) {
                    switch_desktop(i);
                    return 0;
                }
            }
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_START) {
            show_start_menu();
            return 0;
        }
        if (wParam >= ID_TASK_BASE && wParam < ID_TASK_BASE + MAX_TASKS) {
            idx = (int)(wParam - ID_TASK_BASE);
            if (idx < g_nTasks && g_taskHandles[idx]) {
                g_targetTask = g_taskHandles[idx];
                g_foundHwnd = NULL;
                EnumWindows(FindTaskWnd, 0);
                if (!g_foundHwnd) {
                    EnumWindows(FindTaskWnd, 1);
                }
                if (g_foundHwnd) {
                    deskIdx = find_desk_entry(g_foundHwnd);
                    if (deskIdx >= 0 && g_deskId[deskIdx] != g_curDesk) {
                        switch_desktop(g_deskId[deskIdx]);
                    }
                    ShowWindow(g_foundHwnd, SW_SHOW);
                    if (IsIconic(g_foundHwnd)) {
                        ShowWindow(g_foundHwnd, SW_RESTORE);
                    }
                    BringWindowToTop(g_foundHwnd);
                    SetFocus(g_foundHwnd);
                }
            }
            return 0;
        }
        switch (wParam) {
        case IDM_WEB92:    WinExec("WEB92.EXE", SW_SHOW); break;
        case IDM_PING92:   WinExec("PING92.EXE", SW_SHOW); break;
        case IDM_GEMINI:   WinExec("GEMINI92.EXE", SW_SHOW); break;
        case IDM_STORE92:  WinExec("STORE92.EXE", SW_SHOW); break;
        case IDM_AUTOFIX:  WinExec("AUTOFIX.EXE", SW_SHOW); break;
        case IDM_RAY92:    WinExec("RAY92.EXE", SW_SHOW); break;
        case IDM_FMTRACK:  WinExec("FM92.EXE", SW_SHOW); break;
        case IDM_THEME92:  WinExec("THEME92.EXE", SW_SHOW); break;
        case IDM_CUBE3D:   WinExec("CUBE3D.EXE", SW_SHOW); break;
        case IDM_PLASMA:   WinExec("PLASMA.EXE", SW_SHOW); break;
        case IDM_PORTVIEW: WinExec("PORTVIEW.EXE", SW_SHOW); break;
        case IDM_SPYPRO:   WinExec("SPYPRO.EXE", SW_SHOW); break;
        case IDM_MSGSPY:   WinExec("MSGSPY92.EXE", SW_SHOW); break;
        case IDM_LOUPE92:  WinExec("LOUPE92.EXE", SW_SHOW); break;
        case IDM_NOTEPAD:  WinExec("NOTEPAD.EXE", SW_SHOW); break;
        case IDM_WINFILE:  WinExec("WINFILE.EXE", SW_SHOW); break;
        case IDM_CONTROL:  WinExec("CONTROL.EXE", SW_SHOW); break;
        case IDM_WINMINE:  WinExec("WINMINE.EXE", SW_SHOW); break;
        case IDM_SOL:      WinExec("SOL.EXE", SW_SHOW); break;
        case IDM_ABOUT:
            ShellAbout(hWnd, "Windows 3.1 Future Edition",
                "4 Virtual Desktops + Start Bar + Dreamware + OPL3 Synth", NULL);
            break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cx = rc.right;
        trayLeft = cx - 150;

        br = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        pHi = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        oldP = SelectObject(hdc, pHi);
        MoveTo(hdc, 0, 0);
        LineTo(hdc, cx, 0);
        SelectObject(hdc, oldP);
        DeleteObject(pHi);

        /* Divider before desktop buttons */
        pSh = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
        oldP = SelectObject(hdc, pSh);
        MoveTo(hdc, DESK_X0 - 4, 4);
        LineTo(hdc, DESK_X0 - 4, 24);
        SelectObject(hdc, oldP);
        DeleteObject(pSh);

        /* Virtual Desktop selector buttons [1][2][3][4] */
        draw_desk_buttons(hdc);

        /* Divider after desktop buttons */
        pSh = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
        oldP = SelectObject(hdc, pSh);
        MoveTo(hdc, TASK_X0 - 5, 4);
        LineTo(hdc, TASK_X0 - 5, 24);
        SelectObject(hdc, oldP);
        DeleteObject(pSh);

        /* Recessed system tray */
        pSh = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
        oldP = SelectObject(hdc, pSh);
        MoveTo(hdc, trayLeft, 4);
        LineTo(hdc, cx - 4, 4);
        MoveTo(hdc, trayLeft, 4);
        LineTo(hdc, trayLeft, 24);
        SelectObject(hdc, oldP);
        DeleteObject(pSh);

        pHi = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        oldP = SelectObject(hdc, pHi);
        MoveTo(hdc, trayLeft, 24);
        LineTo(hdc, cx - 4, 24);
        MoveTo(hdc, cx - 4, 4);
        LineTo(hdc, cx - 4, 24);
        SelectObject(hdc, oldP);
        DeleteObject(pHi);

        /* Green NE2000 HTTP link LED dot */
        br = CreateSolidBrush(RGB(0, 192, 64));
        rc.left = trayLeft + 6;
        rc.top = 10;
        rc.right = trayLeft + 14;
        rc.bottom = 18;
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, trayLeft + 19, 7, g_tray, lstrlen(g_tray));
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        /* Restore any hidden windows before exiting Taskbar */
        for (i = 0; i < g_nDeskWin; i++) {
            if (IsWindow(g_deskHwnd[i]) && !is_shell_hwnd(g_deskHwnd[i])) {
                ShowWindow(g_deskHwnd[i], SW_SHOW);
            }
        }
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

    (void)hPrev;
    (void)lpCmd;
    (void)nShow;

    g_hInst = hInst;
    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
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
