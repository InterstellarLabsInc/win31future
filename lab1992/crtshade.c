#include <windows.h>
#include <stdio.h>

/* CRTSHADE.EXE - P31 Green, Amber VT220, Trinitron RGB & Floyd-Steinberg 16-Color Dither */
static int g_mode = 0;

static void draw_fs_dither(HDC hdc, RECT rc) {
    static int bayer[4][4] = {
        { 0, 8, 2, 10 },
        { 12, 4, 14, 6 },
        { 3, 11, 1, 9 },
        { 15, 7, 13, 5 }
    };
    int w = rc.right, h = rc.bottom - 52;
    int x, y;
    static int err[320];
    if (w > 320) w = 320;
    if (h < 10) return;
    for (x = 0; x < w; x++) err[x] = 0;
    for (y = 0; y < h; y += 2) {
        int carry = 0;
        for (x = 0; x < w; x += 2) {
            int val = ((x * 255) / (w > 1 ? w : 1)) + carry + (err[x] >> 1);
            int q = (val > 128 + bayer[(y>>1)&3][(x>>1)&3] * 4) ? 255 : 0;
            int e = val - q;
            COLORREF c;
            carry = (e * 7) / 16;
            err[x] = (e * 5) / 16;
            if (q) c = (y < h / 2) ? RGB(255, 255, 0) : RGB(0, 255, 255);
            else c = (y < h / 2) ? RGB(128, 0, 0) : RGB(0, 0, 128);
            SetPixel(hdc, x, 52 + y, c);
            SetPixel(hdc, x + 1, 52 + y, c);
            SetPixel(hdc, x, 53 + y, c);
            SetPixel(hdc, x + 1, 53 + y, c);
        }
    }
}

static void draw_scene(HDC hdc, RECT rc) {
    int y, x;
    HBRUSH bg;
    COLORREF c1, c2, c3, fg;
    static const char *names[4] = {
        "P31 Green Phosphor CRT",
        "Amber Terminal (VT220)",
        "Trinitron RGB Scanlines",
        "Floyd-Steinberg 16-Color Dither"
    };
    if (g_mode == 3) {
        bg = CreateSolidBrush(RGB(0,0,0));
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);
        draw_fs_dither(hdc, rc);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255,255,255));
        TextOut(hdc, 14, 10, names[g_mode], lstrlen(names[g_mode]));
        TextOut(hdc, 14, 28, "Click window to cycle shader mode", 33);
        return;
    }
    if (g_mode == 0) { c1 = RGB(0,18,0); c2 = RGB(0,48,0); c3 = RGB(0,255,64); fg = c3; }
    else if (g_mode == 1) { c1 = RGB(24,10,0); c2 = RGB(56,28,0); c3 = RGB(255,176,0); fg = c3; }
    else { c1 = RGB(0,0,48); c2 = RGB(0,128,128); c3 = RGB(255,255,0); fg = RGB(255,255,255); }

    bg = CreateSolidBrush(c1);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);
    for (y = 0; y < rc.bottom; y += 2) {
        HPEN pen = CreatePen(PS_SOLID, 1, ((y / 2) & 1) ? c1 : c2);
        HPEN old = SelectObject(hdc, pen);
        MoveTo(hdc, 0, y);
        LineTo(hdc, rc.right, y);
        SelectObject(hdc, old);
        DeleteObject(pen);
    }
    for (x = 0; x < 6; x++) {
        RECT bar;
        HBRUSH b;
        bar.left = 18 + x * 42; bar.top = 56;
        bar.right = bar.left + 36; bar.bottom = 136;
        b = CreateSolidBrush(x % 2 == 0 ? c3 : c2);
        FillRect(hdc, &bar, b);
        DeleteObject(b);
    }
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    TextOut(hdc, 14, 14, names[g_mode], lstrlen(names[g_mode]));
    TextOut(hdc, 14, 34, "Click window to cycle CRT shader mode", 37);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    switch (msg) {
    case WM_LBUTTONDOWN:
        g_mode = (g_mode + 1) & 3;
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        draw_scene(hdc, rc);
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
    (void)hPrev; (void)lpCmd;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "CrtShadeClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("CrtShadeClass", "CRT Phosphor & Dither Lab",
        WS_OVERLAPPEDWINDOW, 200, 140, 310, 195, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
