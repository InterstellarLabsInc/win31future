#include <windows.h>
#include <toolhelp.h>
#include <stdio.h>
#include <string.h>

/* TASKPRO.EXE - Process Explorer 92: live TOOLHELP.DLL monitor
 * Tabs: Tasks | Modules | Global Heap
 * Gauges: FreeMem, USER%, GDI%, Tasks/Modules counts
 * Actions: Refresh, Kill Task (TerminateApp)
 */

#define ID_TAB_TASKS   101
#define ID_TAB_MODS    102
#define ID_TAB_HEAP    103
#define ID_BTN_REFRESH 104
#define ID_BTN_KILL    105

#define TAB_TASKS  0
#define TAB_MODS   1
#define TAB_HEAP   2

#define MAX_ITEMS  40
#define ROW_H      17
#define LIST_TOP   96

typedef struct tagTASKROW {
    HTASK hTask;
    HMODULE hModule;
    WORD wSS;
    WORD wSP;
    WORD wStackMin;
    WORD wcEvents;
    char szModule[12];
} TASKROW;

typedef struct tagMODROW {
    HMODULE hModule;
    WORD wcUsage;
    char szModule[12];
    char szPath[48];
} MODROW;

typedef struct tagHEAPROW {
    HGLOBAL hBlock;
    DWORD dwSize;
    WORD wType;
    WORD wcLock;
    HGLOBAL hOwner;
    WORD wFlags;
} HEAPROW;

static HINSTANCE g_hInst;
static HWND g_hWnd;
static HWND g_btnTab[3];
static int g_tab = TAB_TASKS;
static int g_sel = 0;
static int g_scroll = 0;

static TASKROW g_tasks[MAX_ITEMS];
static int g_nTasks = 0;

static MODROW g_mods[MAX_ITEMS];
static int g_nMods = 0;

static HEAPROW g_heaps[MAX_ITEMS];
static int g_nHeaps = 0;

static DWORD g_freeKB = 0L;
static WORD g_userFreePct = 0;
static WORD g_gdiFreePct = 0;
static WORD g_heapItems = 0;
static WORD g_heapFree = 0;
static WORD g_heapLRU = 0;
static int g_totalMods = 0;

static const char *heap_type_name(WORD wType) {
    switch (wType) {
    case GT_DGROUP:       return "DGROUP";
    case GT_DATA:         return "DATA";
    case GT_CODE:         return "CODE";
    case GT_TASK:         return "TASK";
    case GT_RESOURCE:     return "RES";
    case GT_MODULE:       return "MODULE";
    case GT_FREE:         return "FREE";
    case GT_INTERNAL:     return "KERN";
    case GT_SENTINEL:     return "SENT";
    case GT_BURGERMASTER: return "BURGR";
    default:              return "UNK";
    }
}

static void copy_short_path(char *dst, const char FAR *src, int maxlen) {
    int len;
    int start;
    int i;
    len = lstrlen(src);
    if (len < maxlen) {
        for (i = 0; i < len; i++) {
            dst[i] = src[i];
        }
        dst[len] = '\0';
        return;
    }
    start = len - (maxlen - 4);
    dst[0] = '.';
    dst[1] = '.';
    dst[2] = '.';
    for (i = 0; i < maxlen - 4; i++) {
        dst[3 + i] = src[start + i];
    }
    dst[maxlen - 1] = '\0';
}

static void refresh_data(void) {
    TASKENTRY te;
    MODULEENTRY me;
    GLOBALENTRY ge;
    GLOBALINFO gi;
    SYSHEAPINFO shi;
    BOOL ok;
    int n;

    g_freeKB = GetFreeSpace(0) / 1024L;

    shi.dwSize = sizeof(SYSHEAPINFO);
    if (SystemHeapInfo(&shi)) {
        g_userFreePct = shi.wUserFreePercent;
        g_gdiFreePct = shi.wGDIFreePercent;
    }

    gi.dwSize = sizeof(GLOBALINFO);
    if (GlobalInfo(&gi)) {
        g_heapItems = gi.wcItems;
        g_heapFree = gi.wcItemsFree;
        g_heapLRU = gi.wcItemsLRU;
    }

    /* Tasks */
    n = 0;
    te.dwSize = sizeof(TASKENTRY);
    ok = TaskFirst(&te);
    while (ok && n < MAX_ITEMS) {
        g_tasks[n].hTask = te.hTask;
        g_tasks[n].hModule = te.hModule;
        g_tasks[n].wSS = te.wSS;
        g_tasks[n].wSP = te.wSP;
        g_tasks[n].wStackMin = te.wStackMinimum;
        g_tasks[n].wcEvents = te.wcEvents;
        lstrcpyn(g_tasks[n].szModule, te.szModule, 11);
        g_tasks[n].szModule[10] = '\0';
        n++;
        ok = TaskNext(&te);
    }
    g_nTasks = n;

    /* Modules */
    n = 0;
    g_totalMods = 0;
    me.dwSize = sizeof(MODULEENTRY);
    ok = ModuleFirst(&me);
    while (ok) {
        g_totalMods++;
        if (n < MAX_ITEMS) {
            g_mods[n].hModule = me.hModule;
            g_mods[n].wcUsage = me.wcUsage;
            lstrcpyn(g_mods[n].szModule, me.szModule, 11);
            g_mods[n].szModule[10] = '\0';
            copy_short_path(g_mods[n].szPath, me.szExePath, 46);
            n++;
        }
        ok = ModuleNext(&me);
    }
    g_nMods = n;

    /* Global Heap (first MAX_ITEMS blocks) */
    n = 0;
    ge.dwSize = sizeof(GLOBALENTRY);
    ok = GlobalFirst(&ge, GLOBAL_ALL);
    while (ok && n < MAX_ITEMS) {
        g_heaps[n].hBlock = ge.hBlock;
        g_heaps[n].dwSize = ge.dwBlockSize;
        g_heaps[n].wType = ge.wType;
        g_heaps[n].wcLock = ge.wcLock;
        g_heaps[n].hOwner = ge.hOwner;
        g_heaps[n].wFlags = ge.wFlags;
        n++;
        ok = GlobalNext(&ge, GLOBAL_ALL);
    }
    g_nHeaps = n;

    if (g_tab == TAB_TASKS && g_sel >= g_nTasks) g_sel = g_nTasks - 1;
    if (g_tab == TAB_MODS && g_sel >= g_nMods) g_sel = g_nMods - 1;
    if (g_tab == TAB_HEAP && g_sel >= g_nHeaps) g_sel = g_nHeaps - 1;
    if (g_sel < 0) g_sel = 0;
}

static void draw_gauge(HDC hdc, int x, int y, int w, int h, const char *label, int pct, COLORREF col) {
    RECT rc;
    RECT fill;
    HBRUSH br;
    HPEN pSh, pHi, oldP;
    char buf[40];
    int fw;

    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;

    TextOut(hdc, x, y, label, lstrlen(label));

    rc.left = x;
    rc.top = y + 16;
    rc.right = x + w;
    rc.bottom = y + 16 + h;
    br = CreateSolidBrush(RGB(24, 32, 42));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    fw = (int)(((long)(w - 2) * (long)pct) / 100L);
    if (fw > 0) {
        fill.left = rc.left + 1;
        fill.top = rc.top + 1;
        fill.right = fill.left + fw;
        fill.bottom = rc.bottom - 1;
        br = CreateSolidBrush(col);
        FillRect(hdc, &fill, br);
        DeleteObject(br);
    }

    pSh = CreatePen(PS_SOLID, 1, RGB(100, 100, 100));
    oldP = SelectObject(hdc, pSh);
    MoveTo(hdc, rc.left, rc.bottom);
    LineTo(hdc, rc.left, rc.top);
    LineTo(hdc, rc.right, rc.top);
    SelectObject(hdc, oldP);
    DeleteObject(pSh);

    pHi = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    oldP = SelectObject(hdc, pHi);
    MoveTo(hdc, rc.right, rc.top);
    LineTo(hdc, rc.right, rc.bottom);
    LineTo(hdc, rc.left, rc.bottom);
    SelectObject(hdc, oldP);
    DeleteObject(pHi);

    sprintf(buf, "%d%%", pct);
    SetTextColor(hdc, RGB(255, 255, 255));
    SetBkMode(hdc, TRANSPARENT);
    TextOut(hdc, rc.left + w / 2 - 12, rc.top + 1, buf, lstrlen(buf));
    SetTextColor(hdc, RGB(0, 0, 0));
}

static void kill_selected_task(HWND hWnd) {
    char msg[96];
    HTASK ht;
    if (g_tab != TAB_TASKS || g_sel < 0 || g_sel >= g_nTasks) {
        MessageBox(hWnd, "Switch to the Tasks tab and select a task to terminate.", "TaskPro 92", MB_OK | MB_ICONINFORMATION);
        return;
    }
    ht = g_tasks[g_sel].hTask;
    if (ht == GetCurrentTask()) {
        MessageBox(hWnd, "Cannot terminate TaskPro itself.", "TaskPro 92", MB_OK | MB_ICONEXCLAMATION);
        return;
    }
    if (lstrcmpi(g_tasks[g_sel].szModule, "PROGMAN") == 0 ||
        lstrcmpi(g_tasks[g_sel].szModule, "TASKBAR") == 0) {
        sprintf(msg, "Terminate shell task %s (%04X)?", g_tasks[g_sel].szModule, ht);
    } else {
        sprintf(msg, "Terminate task %s (hTask=%04X)?", g_tasks[g_sel].szModule, ht);
    }
    if (MessageBox(hWnd, msg, "Confirm Kill", MB_YESNO | MB_ICONQUESTION) == IDYES) {
        TerminateApp(ht, NO_UAE_BOX);
        refresh_data();
        InvalidateRect(hWnd, NULL, TRUE);
    }
}

static int current_count(void) {
    if (g_tab == TAB_TASKS) return g_nTasks;
    if (g_tab == TAB_MODS) return g_nMods;
    return g_nHeaps;
}

static void paint_ui(HWND hWnd, HDC hdc) {
    RECT rc, listRc, rowRc, hdrRc;
    HBRUSH br;
    HFONT oldF, monoF;
    HPEN pSh, pHi, oldP;
    char buf[120];
    char memLabel[40];
    int memPct;
    int i, y, visRows, count;
    int listW, listH;

    GetClientRect(hWnd, &rc);
    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));

    /* Top summary gauges */
    memPct = (int)((g_freeKB * 100L) / 16384L);
    if (memPct > 100) memPct = 100;
    sprintf(memLabel, "Free: %lu KB", g_freeKB);
    draw_gauge(hdc, 10, 6, 150, 16, memLabel, memPct, RGB(0, 180, 110));
    draw_gauge(hdc, 174, 6, 120, 16, "USER Free", (int)g_userFreePct, RGB(0, 132, 220));
    draw_gauge(hdc, 308, 6, 120, 16, "GDI Free", (int)g_gdiFreePct, RGB(210, 140, 20));

    sprintf(buf, "Tasks:%d  Mods:%d  Heap:%u (%u free)",
             g_nTasks, g_totalMods, g_heapItems, g_heapFree);
    TextOut(hdc, 442, 22, buf, lstrlen(buf));

    /* Tab bar baseline */
    pHi = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    oldP = SelectObject(hdc, pHi);
    MoveTo(hdc, 8, 72);
    LineTo(hdc, rc.right - 8, 72);
    SelectObject(hdc, oldP);
    DeleteObject(pHi);

    /* List panel */
    listRc.left = 8;
    listRc.top = LIST_TOP - 20;
    listRc.right = rc.right - 8;
    listRc.bottom = rc.bottom - 24;
    if (listRc.right <= listRc.left + 40) listRc.right = listRc.left + 40;
    if (listRc.bottom <= listRc.top + 40) listRc.bottom = listRc.top + 40;
    listW = listRc.right - listRc.left;
    listH = listRc.bottom - listRc.top;

    br = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(hdc, &listRc, br);
    DeleteObject(br);

    hdrRc.left = listRc.left + 1;
    hdrRc.top = listRc.top + 1;
    hdrRc.right = listRc.right - 1;
    hdrRc.bottom = LIST_TOP;
    br = CreateSolidBrush(RGB(0, 0, 128));
    FillRect(hdc, &hdrRc, br);
    DeleteObject(br);

    monoF = CreateFont(14, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Fixedsys");
    if (!monoF) monoF = GetStockObject(SYSTEM_FIXED_FONT);
    oldF = SelectObject(hdc, monoF);

    SetTextColor(hdc, RGB(255, 255, 255));
    if (g_tab == TAB_TASKS) {
        lstrcpy(buf, "MODULE     hTASK  hMOD   SS:SP      STKMIN  EV");
    } else if (g_tab == TAB_MODS) {
        lstrcpy(buf, "MODULE     hMOD   USE  PATH");
    } else {
        lstrcpy(buf, "hBLOCK  SIZE (B)   TYPE    LOCK  OWNER  FLAGS");
    }
    TextOut(hdc, listRc.left + 6, listRc.top + 3, buf, lstrlen(buf));

    visRows = (listH - 22) / ROW_H;
    count = current_count();
    if (g_scroll > count - visRows) g_scroll = count - visRows;
    if (g_scroll < 0) g_scroll = 0;

    y = LIST_TOP + 2;
    for (i = g_scroll; i < count && (i - g_scroll) < visRows; i++) {
        rowRc.left = listRc.left + 1;
        rowRc.top = y;
        rowRc.right = listRc.right - 1;
        rowRc.bottom = y + ROW_H;
        if (i == g_sel) {
            br = CreateSolidBrush(RGB(0, 128, 128));
            FillRect(hdc, &rowRc, br);
            DeleteObject(br);
            SetTextColor(hdc, RGB(255, 255, 255));
        } else {
            if ((i & 1) == 1) {
                br = CreateSolidBrush(RGB(238, 242, 248));
                FillRect(hdc, &rowRc, br);
                DeleteObject(br);
            }
            SetTextColor(hdc, RGB(0, 0, 0));
        }

        if (g_tab == TAB_TASKS) {
            sprintf(buf, "%-10s %04X   %04X   %04X:%04X  %5u   %2u",
                    g_tasks[i].szModule, g_tasks[i].hTask, g_tasks[i].hModule,
                    g_tasks[i].wSS, g_tasks[i].wSP,
                    g_tasks[i].wStackMin, g_tasks[i].wcEvents);
        } else if (g_tab == TAB_MODS) {
            sprintf(buf, "%-10s %04X   %3u  %s",
                    g_mods[i].szModule, g_mods[i].hModule,
                    g_mods[i].wcUsage, g_mods[i].szPath);
        } else {
            sprintf(buf, "%04X    %9lu  %-6s  %4u  %04X   %04X",
                    g_heaps[i].hBlock, g_heaps[i].dwSize,
                    heap_type_name(g_heaps[i].wType),
                    g_heaps[i].wcLock, g_heaps[i].hOwner, g_heaps[i].wFlags);
        }
        TextOut(hdc, listRc.left + 6, y + 1, buf, lstrlen(buf));
        y += ROW_H;
    }

    SelectObject(hdc, oldF);
    if (monoF != GetStockObject(SYSTEM_FIXED_FONT)) DeleteObject(monoF);

    /* Sunken border around list */
    pSh = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
    oldP = SelectObject(hdc, pSh);
    MoveTo(hdc, listRc.left, listRc.bottom);
    LineTo(hdc, listRc.left, listRc.top);
    LineTo(hdc, listRc.right, listRc.top);
    SelectObject(hdc, oldP);
    DeleteObject(pSh);

    pHi = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    oldP = SelectObject(hdc, pHi);
    MoveTo(hdc, listRc.right, listRc.top);
    LineTo(hdc, listRc.right, listRc.bottom);
    LineTo(hdc, listRc.left, listRc.bottom);
    SelectObject(hdc, oldP);
    DeleteObject(pHi);

    /* Status bar */
    SetTextColor(hdc, RGB(32, 32, 32));
    sprintf(buf, "Tab: %s | Showing %d items | LRU:%u | Arrows/Click select, Del=Kill, F5=Refresh",
             g_tab == TAB_TASKS ? "Tasks" : (g_tab == TAB_MODS ? "Modules" : "Global Heap"),
             count, g_heapLRU);
    TextOut(hdc, 10, rc.bottom - 19, buf, lstrlen(buf));
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    int mx, my, row, count;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_btnTab[0] = CreateWindow("BUTTON", "[Tasks]",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8, 46, 92, 24, hWnd, (HMENU)ID_TAB_TASKS, g_hInst, NULL);
        g_btnTab[1] = CreateWindow("BUTTON", "Modules",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            104, 46, 92, 24, hWnd, (HMENU)ID_TAB_MODS, g_hInst, NULL);
        g_btnTab[2] = CreateWindow("BUTTON", "Global Heap",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            200, 46, 104, 24, hWnd, (HMENU)ID_TAB_HEAP, g_hInst, NULL);
        CreateWindow("BUTTON", "Refresh",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            440, 46, 82, 24, hWnd, (HMENU)ID_BTN_REFRESH, g_hInst, NULL);
        CreateWindow("BUTTON", "Kill Task",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            528, 46, 82, 24, hWnd, (HMENU)ID_BTN_KILL, g_hInst, NULL);
        refresh_data();
        SetTimer(hWnd, 1, 1500, NULL);
        return 0;

    case WM_TIMER:
        refresh_data();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_TAB_TASKS:
        case ID_TAB_MODS:
        case ID_TAB_HEAP:
            g_tab = (int)(wParam - ID_TAB_TASKS);
            g_sel = 0;
            g_scroll = 0;
            SetWindowText(g_btnTab[0], g_tab == 0 ? "[Tasks]" : "Tasks");
            SetWindowText(g_btnTab[1], g_tab == 1 ? "[Modules]" : "Modules");
            SetWindowText(g_btnTab[2], g_tab == 2 ? "[Global Heap]" : "Global Heap");
            refresh_data();
            InvalidateRect(hWnd, NULL, TRUE);
            break;
        case ID_BTN_REFRESH:
            refresh_data();
            InvalidateRect(hWnd, NULL, TRUE);
            break;
        case ID_BTN_KILL:
            kill_selected_task(hWnd);
            break;
        }
        return 0;

    case WM_LBUTTONDOWN:
        mx = (int)(short)LOWORD(lParam);
        my = (int)(short)HIWORD(lParam);
        if (mx >= 8 && my >= LIST_TOP) {
            row = g_scroll + (my - LIST_TOP - 2) / ROW_H;
            count = current_count();
            if (row >= 0 && row < count) {
                g_sel = row;
                InvalidateRect(hWnd, NULL, FALSE);
            }
        }
        SetFocus(hWnd);
        return 0;

    case WM_KEYDOWN:
        count = current_count();
        if (wParam == VK_DOWN) {
            if (g_sel < count - 1) g_sel++;
            if (g_sel >= g_scroll + 14) g_scroll = g_sel - 13;
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == VK_UP) {
            if (g_sel > 0) g_sel--;
            if (g_sel < g_scroll) g_scroll = g_sel;
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == VK_F5) {
            refresh_data();
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == VK_DELETE) {
            kill_selected_task(hWnd);
        } else if (wParam == '1') {
            SendMessage(hWnd, WM_COMMAND, ID_TAB_TASKS, 0L);
        } else if (wParam == '2') {
            SendMessage(hWnd, WM_COMMAND, ID_TAB_MODS, 0L);
        } else if (wParam == '3') {
            SendMessage(hWnd, WM_COMMAND, ID_TAB_HEAP, 0L);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_ui(hWnd, hdc);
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
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "TaskPro92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("TaskPro92Class", "Process Explorer 92 (TOOLHELP.DLL)",
        WS_OVERLAPPEDWINDOW, 40, 30, 632, 390, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
