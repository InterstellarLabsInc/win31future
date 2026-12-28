#include <windows.h>
#include <stdlib.h>

/* BUGGY.EXE - Intentional Divide-By-Zero Demo for AUTOFIX.EXE */

#define ID_EDIT_X   901
#define ID_BTN_CALC 902

static HINSTANCE g_hInst;
static HWND g_hEdit;
static volatile int g_x = 0;
static int g_has_result = 0;
static int g_result = 0;

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    HBRUSH br;
    char buf[32];
    char line[80];
    int divisor;

    switch (msg) {
    case WM_CREATE:
        g_hEdit = CreateWindow("EDIT", "0",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            78, 48, 70, 24, hWnd, (HMENU)ID_EDIT_X, g_hInst, NULL);
        CreateWindow("BUTTON", "Compute 100 / x",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            160, 48, 138, 24, hWnd, (HMENU)ID_BTN_CALC, g_hInst, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_CALC) {
            GetWindowText(g_hEdit, buf, sizeof(buf));
            g_x = atoi(buf);

            /* INTENTIONAL BUG FOR AUTOFIX DEMO */
            divisor = g_x;
            g_result = 100 / divisor;
            g_has_result = 1;

            InvalidateRect(hWnd, NULL, TRUE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        br = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(128, 0, 0));
        TextOut(hdc, 16, 16, "Buggy Divider Demo (100 / x)", 28);

        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 16, 52, "Value x:", 8);

        rc.left = 16;
        rc.top = 92;
        rc.right = 298;
        rc.bottom = 148;
        br = CreateSolidBrush(g_has_result ? RGB(0, 128, 0) : RGB(255, 255, 255));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        if (g_has_result) {
            SetTextColor(hdc, RGB(255, 255, 255));
            wsprintf(line, "100 / %d = %d", g_x, g_result);
            TextOut(hdc, 28, 112, line, lstrlen(line));
        } else {
            SetTextColor(hdc, RGB(128, 0, 0));
            TextOut(hdc, 26, 102, "Warning: x starts at 0.", 23);
            TextOut(hdc, 26, 122, "Click Compute to test divide by 0.", 34);
        }
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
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
    wc.lpszClassName = "Buggy92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("Buggy92Class", "BuggyCalc - 100 / x",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        210, 130, 326, 194, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
