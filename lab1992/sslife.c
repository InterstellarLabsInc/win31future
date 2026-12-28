#include <windows.h>

/* SSLIFE.SCR - Conway's Game of Life Screen Saver for Windows 3.1! */
#define GW 40
#define GH 30

static unsigned char g_grid[GH][GW];
static unsigned char g_next[GH][GW];
static DWORD g_seed = 0xCAFE1992L;
static POINT g_startPt;
static int g_gotPt = 0;

static unsigned int rnd(void) {
    g_seed = g_seed * 1103515245L + 12345L;
    return (unsigned int)((g_seed >> 16) & 0x7FFF);
}

static void step_life(void) {
    int y, x, dy, dx, n;
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            n = 0;
            for (dy = -1; dy <= 1; dy++) {
                for (dx = -1; dx <= 1; dx++) {
                    if (dx == 0 && dy == 0) continue;
                    if (g_grid[(y + dy + GH) % GH][(x + dx + GW) % GW]) n++;
                }
            }
            if (g_grid[y][x]) g_next[y][x] = (unsigned char)((n == 2 || n == 3) ? 1 : 0);
            else g_next[y][x] = (unsigned char)(n == 3 ? 1 : 0);
        }
    }
    for (y = 0; y < GH; y++) for (x = 0; x < GW; x++) g_grid[y][x] = g_next[y][x];
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc, cell;
    HBRUSH br;
    int y, x, cw, ch;
    switch (msg) {
    case WM_CREATE:
        for (y = 0; y < GH; y++) for (x = 0; x < GW; x++) g_grid[y][x] = (unsigned char)((rnd() % 4) == 0);
        ShowCursor(FALSE);
        SetTimer(hWnd, 1, 140, NULL);
        return 0;
    case WM_TIMER:
        step_life();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        FillRect(hdc, &rc, GetStockObject(BLACK_BRUSH));
        cw = rc.right / GW;
        ch = rc.bottom / GH;
        br = CreateSolidBrush(RGB(0, 220, 255));
        for (y = 0; y < GH; y++) {
            for (x = 0; x < GW; x++) {
                if (g_grid[y][x]) {
                    cell.left = x * cw + 1; cell.top = y * ch + 1;
                    cell.right = cell.left + cw - 2; cell.bottom = cell.top + ch - 2;
                    FillRect(hdc, &cell, br);
                }
            }
        }
        DeleteObject(br);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_KEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        DestroyWindow(hWnd);
        return 0;
    case WM_MOUSEMOVE:
      {
        POINT pt;
        GetCursorPos(&pt);
        if (!g_gotPt) { g_startPt = pt; g_gotPt = 1; }
        else if (pt.x != g_startPt.x || pt.y != g_startPt.y) DestroyWindow(hWnd);
        return 0;
      }
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        ShowCursor(TRUE);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)hPrev; (void)nShow;
    if (lpCmd && (lpCmd[0] == '/' || lpCmd[0] == '-') && (lpCmd[1] == 'c' || lpCmd[1] == 'C')) {
        MessageBox(NULL, "Conway's Game of Life 1992 - No options needed.", "SSLIFE", MB_OK);
        return 0;
    }
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = NULL;
    wc.hCursor = NULL;
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "SSLifeClass";
    RegisterClass(&wc);
    hWnd = CreateWindowEx(WS_EX_TOPMOST, "SSLifeClass", "Life",
        WS_POPUP | WS_VISIBLE, 0, 0,
        GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, SW_SHOW);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
