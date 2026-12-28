#include <windows.h>

/* PLASMA.EXE - Real 1992 Mode 13h / 256-Color VGA Plasma Demo */
#define PW 128
#define PH 96

static int g_t = 0;
static unsigned char g_bits[PW * PH];
static struct {
    BITMAPINFOHEADER h;
    RGBQUAD c[256];
} g_bmi;

static int tri_wave(int x) {
    int m = ((x % 256) + 256) % 256;
    return (m < 128) ? m * 2 : (255 - m) * 2;
}

static void init_palette(int shift) {
    int i;
    for (i = 0; i < 256; i++) {
        int ph = (i + shift) & 255;
        g_bmi.c[i].rgbRed = (BYTE)tri_wave(ph);
        g_bmi.c[i].rgbGreen = (BYTE)tri_wave(ph + 85);
        g_bmi.c[i].rgbBlue = (BYTE)tri_wave(ph + 170);
        g_bmi.c[i].rgbReserved = 0;
    }
}

static void build_plasma(void) {
    int x, y;
    for (y = 0; y < PH; y++) {
        for (x = 0; x < PW; x++) {
            int a = tri_wave(x * 3);
            int b = tri_wave(y * 4);
            int c = tri_wave((x + y) * 2);
            g_bits[y * PW + x] = (unsigned char)((a + b + c) / 3);
        }
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    switch (msg) {
    case WM_CREATE:
        SetTimer(hWnd, 1, 55, NULL);
        return 0;
    case WM_TIMER:
        g_t = (g_t + 6) & 255;
        init_palette(g_t);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        StretchDIBits(hdc, 0, 0, rc.right, rc.bottom, 0, 0, PW, PH,
                      g_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        TextOut(hdc, 6, 4, "VGA Mode 13h DAC Palette Cycling", 32);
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
    (void)hPrev; (void)lpCmd;
    g_bmi.h.biSize = sizeof(BITMAPINFOHEADER);
    g_bmi.h.biWidth = PW;
    g_bmi.h.biHeight = PH;
    g_bmi.h.biPlanes = 1;
    g_bmi.h.biBitCount = 8;
    g_bmi.h.biCompression = BI_RGB;
    g_bmi.h.biClrUsed = 256;
    init_palette(0);
    build_plasma();
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "PlasmaClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("PlasmaClass", "Mode 13h Plasma",
        WS_OVERLAPPEDWINDOW, 380, 30, 300, 230, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
