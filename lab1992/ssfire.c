#include <windows.h>

/* SSFIRE.SCR - Fullscreen DOOM Fire Screen Saver for Windows 3.1! */
#define W 160
#define H 96

static unsigned char g_bits[W * H];
static DWORD g_seed = 0xD00F1992L;
static POINT g_startPt;
static int g_gotPt = 0;

/* Classic 16-color DOOM fire palette (B, G, R, 0) */
static struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[16];
} g_bmi = {
    { sizeof(BITMAPINFOHEADER), W, H, 1, 8, BI_RGB, 0, 0, 0, 16, 16 },
    {
        {   0,   0,   8, 0 }, /* 0: black */
        {   0,   8,  32, 0 }, /* 1: dark ember */
        {   0,  12,  72, 0 }, /* 2: deep red */
        {   0,  16, 112, 0 }, /* 3: crimson */
        {   0,  28, 156, 0 }, /* 4: bright red */
        {   0,  48, 192, 0 }, /* 5: red-orange */
        {   0,  76, 224, 0 }, /* 6: orange */
        {   4, 108, 240, 0 }, /* 7: bright orange */
        {   8, 140, 248, 0 }, /* 8: amber */
        {  16, 172, 252, 0 }, /* 9: light amber */
        {  36, 200, 255, 0 }, /* 10: gold */
        {  76, 224, 255, 0 }, /* 11: yellow */
        { 128, 240, 255, 0 }, /* 12: bright yellow */
        { 180, 248, 255, 0 }, /* 13: pale yellow */
        { 224, 252, 255, 0 }, /* 14: hot cream */
        { 255, 255, 255, 0 }  /* 15: white heat */
    }
};

static unsigned int rnd(void) {
    g_seed = g_seed * 1103515245L + 12345L;
    return (unsigned int)((g_seed >> 16) & 0x7FFF);
}

static void init_fire(void) {
    int i, x;
    for (i = 0; i < W * H; i++) g_bits[i] = 0;
    for (x = 0; x < W; x++) g_bits[x] = 15;
}

static void step_fire(void) {
    int x, y, dx, nx, src, heat;
    for (x = 0; x < W; x++) {
        g_bits[x] = (unsigned char)(((rnd() & 7) == 0) ? 13 : 15);
    }
    for (y = 1; y < H; y++) {
        for (x = 0; x < W; x++) {
            src = g_bits[(y - 1) * W + x];
            dx = (int)(rnd() % 3) - 1;
            nx = x + dx;
            if (nx < 0) nx = 0;
            if (nx >= W) nx = W - 1;
            heat = src - (((rnd() & 3) == 0) ? 1 : 0);
            if (heat > 2 && (rnd() % 13) == 0) heat--;
            if (heat < 0) heat = 0;
            g_bits[y * W + nx] = (unsigned char)heat;
        }
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    switch (msg) {
    case WM_CREATE:
        init_fire();
        ShowCursor(FALSE);
        SetTimer(hWnd, 1, 50, NULL);
        return 0;
    case WM_TIMER:
        step_fire();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        StretchDIBits(hdc, 0, 0, rc.right, rc.bottom, 0, 0, W, H,
                      g_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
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
        if (!g_gotPt) {
            g_startPt = pt;
            g_gotPt = 1;
        } else if (pt.x != g_startPt.x || pt.y != g_startPt.y) {
            DestroyWindow(hWnd);
        }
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
    (void)hPrev;
    (void)nShow;
    if (lpCmd && (lpCmd[0] == '/' || lpCmd[0] == '-') && (lpCmd[1] == 'c' || lpCmd[1] == 'C')) {
        MessageBox(NULL, "DOOM Fire 1992 Screen Saver - No options needed.", "SSFIRE", MB_OK);
        return 0;
    }
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = NULL;
    wc.hCursor = NULL;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "SSFireClass";
    RegisterClass(&wc);
    hWnd = CreateWindowEx(WS_EX_TOPMOST, "SSFireClass", "DOOM Fire",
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
