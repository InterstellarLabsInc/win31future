#include <windows.h>

/* SSMATRIX.SCR - Falling Green Digital Rain Screen Saver for Windows 3.1! */
#define COLS 50
#define CW   16
#define CH   18

static int g_y[COLS];
static int g_spd[COLS];
static int g_sw, g_sh;
static DWORD g_seed = 0x19920310L;
static POINT g_startPt;
static int g_gotPt = 0;

static unsigned int rnd(void) {
    g_seed = g_seed * 1103515245L + 12345L;
    return (unsigned int)((g_seed >> 16) & 0x7FFF);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    int i;
    char ch[2];
    switch (msg) {
    case WM_CREATE:
        g_sw = GetSystemMetrics(SM_CXSCREEN);
        g_sh = GetSystemMetrics(SM_CYSCREEN);
        for (i = 0; i < COLS; i++) {
            g_y[i] = -(int)(rnd() % 30) * CH;
            g_spd[i] = 1 + (int)(rnd() % 2);
        }
        ShowCursor(FALSE);
        SetTimer(hWnd, 1, 55, NULL);
        return 0;
    case WM_TIMER:
        hdc = GetDC(hWnd);
        SetBkMode(hdc, OPAQUE);
        SetBkColor(hdc, RGB(0, 0, 0));
        ch[1] = 0;
        for (i = 0; i < COLS && i * CW < g_sw; i++) {
            /* Bright head */
            SetTextColor(hdc, RGB(220, 255, 220));
            ch[0] = (char)('0' + (rnd() % 74));
            if (g_y[i] >= 0 && g_y[i] < g_sh) TextOut(hdc, i * CW, g_y[i], ch, 1);
            /* Green trail */
            SetTextColor(hdc, RGB(0, 200, 32));
            ch[0] = (char)('A' + (rnd() % 26));
            if (g_y[i] - CH >= 0 && g_y[i] - CH < g_sh) TextOut(hdc, i * CW, g_y[i] - CH, ch, 1);
            /* Dark fade tail */
            SetTextColor(hdc, RGB(0, 80, 0));
            if (g_y[i] - CH * 5 >= 0 && g_y[i] - CH * 5 < g_sh) TextOut(hdc, i * CW, g_y[i] - CH * 5, ch, 1);
            /* Erase */
            rc.left = i * CW; rc.right = rc.left + CW;
            rc.top = g_y[i] - CH * 12; rc.bottom = rc.top + CH;
            if (rc.bottom > 0) FillRect(hdc, &rc, GetStockObject(BLACK_BRUSH));
            g_y[i] += g_spd[i] * CH;
            if (g_y[i] - CH * 12 > g_sh) g_y[i] = -(int)(rnd() % 8) * CH;
        }
        ReleaseDC(hWnd, hdc);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        FillRect(hdc, &rc, GetStockObject(BLACK_BRUSH));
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
        MessageBox(NULL, "Matrix Digital Rain 1992 - No options needed.", "SSMATRIX", MB_OK);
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
    wc.lpszClassName = "SSMatrixClass";
    RegisterClass(&wc);
    hWnd = CreateWindowEx(WS_EX_TOPMOST, "SSMatrixClass", "Matrix",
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
