#include <windows.h>

/* FONTDUAL.EXE - Dual TrueType (.TTF) vs Raster (.FON) Font Showcase */
static int g_pair = 0;

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    HFONT hfTT, hfFon, old;
    const char *ttName, *fonName, *label;
    int sizes[3] = { 16, 26, 38 };
    int i, y = 40;
    switch (msg) {
    case WM_LBUTTONDOWN:
        g_pair = (g_pair + 1) % 3;
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        if (g_pair == 0) { ttName = "Arial"; fonName = "MS Sans Serif"; label = "Arial (TTF) vs MS Sans Serif (FON)"; }
        else if (g_pair == 1) { ttName = "Times New Roman"; fonName = "MS Serif"; label = "Times New Roman (TTF) vs MS Serif (FON)"; }
        else { ttName = "Courier New"; fonName = "Courier"; label = "Courier New (TTF) vs Courier (FON)"; }
        TextOut(hdc, 10, 10, label, lstrlen(label));
        TextOut(hdc, 280, 10, "(click to switch)", 17);
        for (i = 0; i < 3; i++) {
            hfTT = CreateFont(sizes[i], 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, PROOF_QUALITY, DEFAULT_PITCH, ttName);
            old = SelectObject(hdc, hfTT);
            TextOut(hdc, 10, y, "TrueType 1992", 13);
            SelectObject(hdc, old);
            DeleteObject(hfTT);

            hfFon = CreateFont(sizes[i], 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                OUT_RASTER_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, fonName);
            old = SelectObject(hdc, hfFon);
            TextOut(hdc, 225, y, "Raster .FON", 11);
            SelectObject(hdc, old);
            DeleteObject(hfFon);
            y += sizes[i] + 18;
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
    (void)hPrev; (void)lpCmd;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "FontDualClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("FontDualClass", "TrueType (.TTF) vs Raster (.FON)",
        WS_OVERLAPPEDWINDOW, 90, 90, 440, 220, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
