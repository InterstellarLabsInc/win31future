#include <windows.h>
#include <string.h>

/*
 * TILE92.EXE - BSP & Master/Stack Tiling Window Manager for Windows 3.1
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Enumerates visible top-level Win16 windows via EnumWindows
 *   - Master/Stack and BSP recursive split modes with configurable gap
 *   - Alt+H/J/K/L focus & swap hotkeys (edge-triggered GetAsyncKeyState)
 *   - One-click Undo/Restore of saved original window RECTs
 *   - Live schematic preview inside the manager window
 */

#define ID_LIST        201
#define ID_BTN_TILE    202
#define ID_BTN_RESTORE 203
#define ID_BTN_MODE    204
#define ID_BTN_GAPM    205
#define ID_BTN_GAPP    206
#define ID_BTN_UP      207
#define ID_BTN_DOWN    208
#define ID_BTN_FOCUS   209
#define ID_BTN_REFRESH 210
#define IDT_HOTKEY     1

#define MAX_TILES      32
#define MODE_MASTER    0
#define MODE_BSP       1

typedef struct {
    HWND hwnd;
    RECT orig;
    RECT tiled;
    char title[48];
    char cls[24];
} TILE_WIN;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hList;
static HFONT     g_hFontTitle;
static HFONT     g_hFontUI;

static TILE_WIN  g_wins[MAX_TILES];
static int       g_nWins = 0;

static TILE_WIN  g_saved[MAX_TILES];
static int       g_nSaved = 0;

static int       g_mode = MODE_BSP;
static int       g_gap = 6;
static int       g_last_alt_key = 0;
static char      g_status[112];

static int is_tileable(HWND hwnd) {
    char cls[32];
    char title[64];
    LONG style;

    if (!hwnd || !IsWindow(hwnd)) return 0;
    if (hwnd == g_hWnd) return 0;
    if (hwnd == GetDesktopWindow()) return 0;
    if (!IsWindowVisible(hwnd)) return 0;
    if (IsIconic(hwnd)) return 0;
    if (GetParent(hwnd) != NULL) return 0;
    if (GetWindow(hwnd, GW_OWNER) != NULL) return 0;

    style = GetWindowLong(hwnd, GWL_STYLE);
    if (!(style & WS_CAPTION)) return 0;

    cls[0] = '\0';
    GetClassName(hwnd, cls, sizeof(cls));
    if (lstrcmpi((LPSTR)cls, "Progman") == 0) return 0;
    if (lstrcmpi((LPSTR)cls, "TaskBar92Class") == 0) return 0;
    if (lstrcmpi((LPSTR)cls, "Tile92Class") == 0) return 0;
    if (lstrcmpi((LPSTR)cls, "Expose92Class") == 0) return 0;
    if (lstrcmpi((LPSTR)cls, "Spot92Class") == 0) return 0;

    title[0] = '\0';
    GetWindowText(hwnd, title, sizeof(title));
    if (!title[0]) return 0;

    return 1;
}

BOOL CALLBACK EnumWinProc(HWND hwnd, LPARAM lParam) {
    (void)lParam;
    if (g_nWins >= MAX_TILES) return FALSE;
    if (!is_tileable(hwnd)) return TRUE;

    g_wins[g_nWins].hwnd = hwnd;
    GetWindowRect(hwnd, &g_wins[g_nWins].orig);
    g_wins[g_nWins].tiled = g_wins[g_nWins].orig;
    GetWindowText(hwnd, g_wins[g_nWins].title, 48);
    GetClassName(hwnd, g_wins[g_nWins].cls, 24);
    g_nWins++;
    return TRUE;
}

static void refresh_windows(void) {
    int i;
    char line[80];

    g_nWins = 0;
    EnumWindows(EnumWinProc, 0L);

    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    for (i = 0; i < g_nWins; i++) {
        wsprintf(line, "%d. %s", i + 1, (LPSTR)g_wins[i].title);
        SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)line);
    }
    if (g_nWins > 0) {
        SendMessage(g_hList, LB_SETCURSEL, 0, 0L);
    }
    wsprintf(g_status, "%d windows | Mode: %s | Gap: %d px",
             g_nWins,
             (LPSTR)(g_mode == MODE_BSP ? "BSP Split" : "Master/Stack"),
             g_gap);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void bsp_layout(int start, int count, int x, int y, int w, int h, int depth) {
    int mid;
    int w1;
    int h1;
    int g;

    if (count <= 0) return;
    if (count == 1) {
        SetRect(&g_wins[start].tiled, x, y, x + w, y + h);
        return;
    }

    g = g_gap;
    mid = count / 2;
    if ((depth & 1) == 0 && w >= h) {
        w1 = (w - g) / 2;
        if (w1 < 60) w1 = w / 2;
        bsp_layout(start, mid, x, y, w1, h, depth + 1);
        bsp_layout(start + mid, count - mid, x + w1 + g, y, w - w1 - g, h, depth + 1);
    } else {
        h1 = (h - g) / 2;
        if (h1 < 50) h1 = h / 2;
        bsp_layout(start, mid, x, y, w, h1, depth + 1);
        bsp_layout(start + mid, count - mid, x, y + h1 + g, w, h - h1 - g, depth + 1);
    }
}

static void master_layout(int n, int x, int y, int w, int h) {
    int mw;
    int sx;
    int sw;
    int sh;
    int i;
    int g;
    int sy;

    if (n <= 0) return;
    if (n == 1) {
        SetRect(&g_wins[0].tiled, x, y, x + w, y + h);
        return;
    }

    g = g_gap;
    mw = ((w - g) * 55) / 100;
    SetRect(&g_wins[0].tiled, x, y, x + mw, y + h);

    sx = x + mw + g;
    sw = w - mw - g;
    sh = (h - g * (n - 2)) / (n - 1);
    sy = y;

    for (i = 1; i < n; i++) {
        int ch;
        ch = (i == n - 1) ? (y + h - sy) : sh;
        SetRect(&g_wins[i].tiled, sx, sy, sx + sw, sy + ch);
        sy += ch + g;
    }
}

static void apply_tile(int save_undo) {
    int sw;
    int sh;
    int i;
    RECT *r;

    if (g_nWins == 0) {
        refresh_windows();
    }
    if (g_nWins == 0) {
        wsprintf(g_status, "No tileable visible windows found.");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    if (save_undo && g_nSaved == 0) {
        g_nSaved = g_nWins;
        for (i = 0; i < g_nWins; i++) {
            g_saved[i] = g_wins[i];
        }
    }

    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN) - 28;
    if (sh < 200) sh = GetSystemMetrics(SM_CYSCREEN);

    if (g_mode == MODE_BSP) {
        bsp_layout(0, g_nWins, g_gap, g_gap, sw - g_gap * 2, sh - g_gap * 2, 0);
    } else {
        master_layout(g_nWins, g_gap, g_gap, sw - g_gap * 2, sh - g_gap * 2);
    }

    for (i = 0; i < g_nWins; i++) {
        if (IsWindow(g_wins[i].hwnd)) {
            r = &g_wins[i].tiled;
            MoveWindow(g_wins[i].hwnd, r->left, r->top,
                       r->right - r->left, r->bottom - r->top, TRUE);
        }
    }

    wsprintf(g_status, "Tiled %d windows (%s, gap %dpx) | Undo saved: %d",
             g_nWins,
             (LPSTR)(g_mode == MODE_BSP ? "BSP" : "Master"),
             g_gap, g_nSaved);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void restore_windows(void) {
    int i;
    RECT *r;
    int restored;

    restored = 0;
    for (i = 0; i < g_nSaved; i++) {
        if (IsWindow(g_saved[i].hwnd)) {
            r = &g_saved[i].orig;
            MoveWindow(g_saved[i].hwnd, r->left, r->top,
                       r->right - r->left, r->bottom - r->top, TRUE);
            restored++;
        }
    }
    g_nSaved = 0;
    wsprintf(g_status, "Restored %d window positions.", restored);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void swap_indices(int a, int b) {
    TILE_WIN tmp;
    int i;
    char line[80];

    if (a < 0 || b < 0 || a >= g_nWins || b >= g_nWins || a == b) return;
    tmp = g_wins[a];
    g_wins[a] = g_wins[b];
    g_wins[b] = tmp;

    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    for (i = 0; i < g_nWins; i++) {
        wsprintf(line, "%d. %s", i + 1, (LPSTR)g_wins[i].title);
        SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)line);
    }
    SendMessage(g_hList, LB_SETCURSEL, b, 0L);
    apply_tile(0);
}

static void focus_index(int idx) {
    if (idx < 0 || idx >= g_nWins) return;
    if (!IsWindow(g_wins[idx].hwnd)) return;
    BringWindowToTop(g_wins[idx].hwnd);
    SetActiveWindow(g_wins[idx].hwnd);
    SendMessage(g_hList, LB_SETCURSEL, idx, 0L);
    wsprintf(g_status, "Focused: %s", (LPSTR)g_wins[idx].title);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void draw_preview(HDC hdc, int px, int py, int pw, int ph) {
    HBRUSH bg;
    HBRUSH box;
    HBRUSH selbr;
    HPEN pen;
    HPEN oldp;
    RECT r;
    int sw;
    int sh;
    int i;
    int sel;
    int rx1, ry1, rx2, ry2;
    char num[8];

    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    if (sw <= 0) sw = 800;
    if (sh <= 0) sh = 600;

    SetRect(&r, px, py, px + pw, py + ph);
    bg = CreateSolidBrush(RGB(22, 34, 52));
    FillRect(hdc, &r, bg);
    DeleteObject(bg);

    box = CreateSolidBrush(RGB(44, 96, 132));
    selbr = CreateSolidBrush(RGB(0, 148, 152));
    pen = CreatePen(PS_SOLID, 1, RGB(180, 224, 240));
    oldp = (HPEN)SelectObject(hdc, pen);

    sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    SelectObject(hdc, g_hFontUI);

    for (i = 0; i < g_nWins; i++) {
        rx1 = px + (int)(((long)g_wins[i].tiled.left * pw) / sw);
        ry1 = py + (int)(((long)g_wins[i].tiled.top * ph) / sh);
        rx2 = px + (int)(((long)g_wins[i].tiled.right * pw) / sw);
        ry2 = py + (int)(((long)g_wins[i].tiled.bottom * ph) / sh);
        if (rx2 <= rx1 + 4) rx2 = rx1 + 4;
        if (ry2 <= ry1 + 4) ry2 = ry1 + 4;
        SetRect(&r, rx1, ry1, rx2, ry2);
        FillRect(hdc, &r, i == sel ? selbr : box);
        Rectangle(hdc, rx1, ry1, rx2, ry2);
        wsprintf(num, "%d", i + 1);
        TextOut(hdc, rx1 + 4, ry1 + 2, num, lstrlen((LPSTR)num));
    }

    SelectObject(hdc, oldp);
    DeleteObject(pen);
    DeleteObject(box);
    DeleteObject(selbr);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH br;
    int sel;
    int alt;
    int code;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hFontTitle = CreateFont(-16, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");

        CreateWindow("BUTTON", "Tile Now", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     12, 46, 76, 26, hwnd, (HMENU)ID_BTN_TILE, g_hInst, NULL);
        CreateWindow("BUTTON", "Restore", WS_CHILD | WS_VISIBLE,
                     92, 46, 68, 26, hwnd, (HMENU)ID_BTN_RESTORE, g_hInst, NULL);
        CreateWindow("BUTTON", "Mode", WS_CHILD | WS_VISIBLE,
                     164, 46, 56, 26, hwnd, (HMENU)ID_BTN_MODE, g_hInst, NULL);
        CreateWindow("BUTTON", "Gap-", WS_CHILD | WS_VISIBLE,
                     224, 46, 46, 26, hwnd, (HMENU)ID_BTN_GAPM, g_hInst, NULL);
        CreateWindow("BUTTON", "Gap+", WS_CHILD | WS_VISIBLE,
                     274, 46, 46, 26, hwnd, (HMENU)ID_BTN_GAPP, g_hInst, NULL);
        CreateWindow("BUTTON", "Scan", WS_CHILD | WS_VISIBLE,
                     324, 46, 50, 26, hwnd, (HMENU)ID_BTN_REFRESH, g_hInst, NULL);

        g_hList = CreateWindow("LISTBOX", "",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                               12, 82, 232, 176, hwnd, (HMENU)ID_LIST, g_hInst, NULL);
        SendMessage(g_hList, WM_SETFONT, (WPARAM)g_hFontUI, TRUE);

        CreateWindow("BUTTON", "Up (K)", WS_CHILD | WS_VISIBLE,
                     12, 264, 72, 24, hwnd, (HMENU)ID_BTN_UP, g_hInst, NULL);
        CreateWindow("BUTTON", "Dn (J)", WS_CHILD | WS_VISIBLE,
                     90, 264, 72, 24, hwnd, (HMENU)ID_BTN_DOWN, g_hInst, NULL);
        CreateWindow("BUTTON", "Focus", WS_CHILD | WS_VISIBLE,
                     168, 264, 76, 24, hwnd, (HMENU)ID_BTN_FOCUS, g_hInst, NULL);

        refresh_windows();
        SetTimer(hwnd, IDT_HOTKEY, 80, NULL);
        return 0L;

    case WM_TIMER:
        if (wParam == IDT_HOTKEY) {
            alt = (GetAsyncKeyState(VK_MENU) & 0x8000) ? 1 : 0;
            code = 0;
            if (alt) {
                if (GetAsyncKeyState('H') & 0x8000) code = 'H';
                else if (GetAsyncKeyState('L') & 0x8000) code = 'L';
                else if (GetAsyncKeyState('J') & 0x8000) code = 'J';
                else if (GetAsyncKeyState('K') & 0x8000) code = 'K';
                else if (GetAsyncKeyState('T') & 0x8000) code = 'T';
                else if (GetAsyncKeyState('R') & 0x8000) code = 'R';
            }
            if (code && code != g_last_alt_key) {
                sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
                if (sel < 0) sel = 0;
                if (code == 'H') focus_index(sel > 0 ? sel - 1 : g_nWins - 1);
                else if (code == 'L') focus_index(sel + 1 < g_nWins ? sel + 1 : 0);
                else if (code == 'J') swap_indices(sel, sel + 1);
                else if (code == 'K') swap_indices(sel, sel - 1);
                else if (code == 'T') apply_tile(1);
                else if (code == 'R') restore_windows();
            }
            g_last_alt_key = code;
        }
        return 0L;

    case WM_COMMAND:
        sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
        switch (wParam) {
        case ID_BTN_TILE:    apply_tile(1); break;
        case ID_BTN_RESTORE: restore_windows(); break;
        case ID_BTN_MODE:
            g_mode = (g_mode == MODE_BSP) ? MODE_MASTER : MODE_BSP;
            apply_tile(1);
            break;
        case ID_BTN_GAPM:
            if (g_gap >= 2) g_gap -= 2;
            apply_tile(0);
            break;
        case ID_BTN_GAPP:
            if (g_gap < 20) g_gap += 2;
            apply_tile(0);
            break;
        case ID_BTN_REFRESH: refresh_windows(); break;
        case ID_BTN_UP:      swap_indices(sel, sel - 1); break;
        case ID_BTN_DOWN:    swap_indices(sel, sel + 1); break;
        case ID_BTN_FOCUS:   focus_index(sel); break;
        case ID_LIST:
            if (HIWORD(lParam) == LBN_SELCHANGE) InvalidateRect(hwnd, NULL, FALSE);
            else if (HIWORD(lParam) == LBN_DBLCLK) focus_index(sel);
            break;
        }
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);

        br = CreateSolidBrush(RGB(214, 220, 226));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        SetRect(&rc, 0, 0, rc.right, 38);
        br = CreateSolidBrush(RGB(18, 62, 92));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        SelectObject(hdc, g_hFontTitle);
        TextOut(hdc, 12, 10, "TILE92 Tiling WM", 16);

        SelectObject(hdc, g_hFontUI);
        SetTextColor(hdc, RGB(176, 224, 240));
        TextOut(hdc, 174, 12, "Alt+H/L Focus  Alt+J/K Swap  Alt+T Tile", 39);

        draw_preview(hdc, 256, 82, 220, 176);

        SetTextColor(hdc, RGB(32, 42, 58));
        SelectObject(hdc, g_hFontUI);
        TextOut(hdc, 256, 268, "Layout Schematic Preview", 24);

        GetClientRect(hwnd, &rc);
        SetRect(&rc, 0, rc.bottom - 22, rc.right, rc.bottom);
        br = CreateSolidBrush(RGB(234, 238, 242));
        FillRect(hdc, &rc, br);
        DeleteObject(br);
        SetTextColor(hdc, RGB(28, 36, 48));
        TextOut(hdc, 10, rc.top + 4, g_status, lstrlen((LPSTR)g_status));
        EndPaint(hwnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hwnd, IDT_HOTKEY);
        if (g_hFontTitle) DeleteObject(g_hFontTitle);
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
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Tile92Class";

    if (!RegisterClass(&wc)) return 0;

    hwnd = CreateWindow("Tile92Class", "TILE92 - BSP Window Tiler",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        20, 20, 496, 344, NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
