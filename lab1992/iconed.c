#include <windows.h>

/* ICONED.EXE - 16x16 Pixel Editor saving real Windows 3.x BMP AND ICO files */
#define SZ 16
#define CS 11
#define ID_SAVE_BMP 201
#define ID_SAVE_ICO 202
#define ID_CLR      203

static unsigned char g_px[SZ * SZ];
static int g_col = 12;
static HINSTANCE g_hInst;
static char g_status[56] = "Click pixels; Save BMP or ICO to C:\\WINDOWS\\";

static COLORREF pal16(int i) {
    static COLORREF p[16] = {
        RGB(0,0,0), RGB(128,0,0), RGB(0,128,0), RGB(128,128,0),
        RGB(0,0,128), RGB(128,0,128), RGB(0,128,128), RGB(192,192,192),
        RGB(128,128,128), RGB(255,0,0), RGB(0,255,0), RGB(255,255,0),
        RGB(0,0,255), RGB(255,0,255), RGB(0,255,255), RGB(255,255,255)
    };
    return p[i & 15];
}

static void save_bmp(void) {
    HFILE hf;
    BITMAPFILEHEADER bfh;
    BITMAPINFOHEADER bih;
    unsigned char row[SZ * 3];
    int y, x;
    hf = _lcreat("C:\\WINDOWS\\CUSTOM.BMP", 0);
    if (hf == HFILE_ERROR) { lstrcpy(g_status, "BMP save failed!"); return; }
    bfh.bfType = 0x4D42;
    bfh.bfSize = sizeof(bfh) + sizeof(bih) + (DWORD)SZ * SZ * 3;
    bfh.bfReserved1 = 0; bfh.bfReserved2 = 0;
    bfh.bfOffBits = sizeof(bfh) + sizeof(bih);
    bih.biSize = sizeof(bih);
    bih.biWidth = SZ; bih.biHeight = SZ;
    bih.biPlanes = 1; bih.biBitCount = 24;
    bih.biCompression = BI_RGB; bih.biSizeImage = (DWORD)SZ * SZ * 3;
    bih.biXPelsPerMeter = 0; bih.biYPelsPerMeter = 0;
    bih.biClrUsed = 0; bih.biClrImportant = 0;
    _lwrite(hf, (LPSTR)&bfh, sizeof(bfh));
    _lwrite(hf, (LPSTR)&bih, sizeof(bih));
    for (y = SZ - 1; y >= 0; y--) {
        for (x = 0; x < SZ; x++) {
            COLORREF c = pal16(g_px[y * SZ + x]);
            row[x * 3 + 0] = GetBValue(c);
            row[x * 3 + 1] = GetGValue(c);
            row[x * 3 + 2] = GetRValue(c);
        }
        _lwrite(hf, (LPSTR)row, sizeof(row));
    }
    _lclose(hf);
    lstrcpy(g_status, "Saved C:\\WINDOWS\\CUSTOM.BMP");
}

static void save_ico(void) {
    HFILE hf;
    unsigned char hdr[22];
    BITMAPINFOHEADER bih;
    RGBQUAD quad[16];
    unsigned char xorbuf[SZ * 8];
    unsigned char andbuf[SZ * 4];
    int i, y, x;
    DWORD imgSize;
    hf = _lcreat("C:\\WINDOWS\\CUSTOM.ICO", 0);
    if (hf == HFILE_ERROR) { lstrcpy(g_status, "ICO save failed!"); return; }
    imgSize = sizeof(bih) + sizeof(quad) + sizeof(xorbuf) + sizeof(andbuf);
    for (i = 0; i < 22; i++) hdr[i] = 0;
    hdr[2] = 1; hdr[4] = 1; /* type=ICO, count=1 */
    hdr[6] = SZ; hdr[7] = SZ; hdr[8] = 16; /* 16x16, 16 colors */
    hdr[10] = 1; hdr[12] = 4; /* planes=1, bpp=4 */
    *(DWORD *)(hdr + 14) = imgSize;
    *(DWORD *)(hdr + 18) = 22;
    bih.biSize = sizeof(bih);
    bih.biWidth = SZ; bih.biHeight = SZ * 2;
    bih.biPlanes = 1; bih.biBitCount = 4;
    bih.biCompression = BI_RGB; bih.biSizeImage = sizeof(xorbuf) + sizeof(andbuf);
    bih.biXPelsPerMeter = 0; bih.biYPelsPerMeter = 0;
    bih.biClrUsed = 16; bih.biClrImportant = 0;
    for (i = 0; i < 16; i++) {
        COLORREF c = pal16(i);
        quad[i].rgbBlue = GetBValue(c);
        quad[i].rgbGreen = GetGValue(c);
        quad[i].rgbRed = GetRValue(c);
        quad[i].rgbReserved = 0;
    }
    for (i = 0; i < (int)sizeof(andbuf); i++) andbuf[i] = 0;
    for (y = 0; y < SZ; y++) {
        int sy = SZ - 1 - y;
        for (x = 0; x < 8; x++) {
            xorbuf[y * 8 + x] = (unsigned char)(((g_px[sy * SZ + x * 2] & 15) << 4) |
                                                (g_px[sy * SZ + x * 2 + 1] & 15));
        }
    }
    _lwrite(hf, (LPSTR)hdr, sizeof(hdr));
    _lwrite(hf, (LPSTR)&bih, sizeof(bih));
    _lwrite(hf, (LPSTR)quad, sizeof(quad));
    _lwrite(hf, (LPSTR)xorbuf, sizeof(xorbuf));
    _lwrite(hf, (LPSTR)andbuf, sizeof(andbuf));
    _lclose(hf);
    lstrcpy(g_status, "Saved C:\\WINDOWS\\CUSTOM.ICO");
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    int x, y, mx, my;
    HBRUSH br;
    RECT r;
    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Save BMP", WS_CHILD|WS_VISIBLE, 200, 10, 78, 22, hWnd, (HMENU)ID_SAVE_BMP, g_hInst, NULL);
        CreateWindow("BUTTON", "Save ICO", WS_CHILD|WS_VISIBLE, 200, 36, 78, 22, hWnd, (HMENU)ID_SAVE_ICO, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",    WS_CHILD|WS_VISIBLE, 200, 62, 78, 22, hWnd, (HMENU)ID_CLR, g_hInst, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_SAVE_BMP) save_bmp();
        else if (wParam == ID_SAVE_ICO) save_ico();
        else if (wParam == ID_CLR) {
            int i;
            for (i = 0; i < SZ * SZ; i++) g_px[i] = 15;
            lstrcpy(g_status, "Cleared.");
        }
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_LBUTTONDOWN:
        mx = LOWORD(lParam); my = HIWORD(lParam);
        if (mx >= 10 && mx < 10 + SZ * CS && my >= 10 && my < 10 + SZ * CS) {
            x = (mx - 10) / CS; y = (my - 10) / CS;
            g_px[y * SZ + x] = (unsigned char)g_col;
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (mx >= 200 && mx < 280 && my >= 94 && my < 174) {
            g_col = ((my - 94) / 20) * 4 + ((mx - 200) / 20);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        for (y = 0; y < SZ; y++) {
            for (x = 0; x < SZ; x++) {
                br = CreateSolidBrush(pal16(g_px[y * SZ + x]));
                r.left = 10 + x * CS; r.top = 10 + y * CS;
                r.right = r.left + CS; r.bottom = r.top + CS;
                FillRect(hdc, &r, br);
                DeleteObject(br);
            }
        }
        for (y = 0; y < 4; y++) {
            for (x = 0; x < 4; x++) {
                br = CreateSolidBrush(pal16(y * 4 + x));
                r.left = 200 + x * 20; r.top = 94 + y * 20;
                r.right = r.left + 18; r.bottom = r.top + 18;
                FillRect(hdc, &r, br);
                DeleteObject(br);
            }
        }
        TextOut(hdc, 10, 194, g_status, lstrlen(g_status));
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
    int i, x, y;
    (void)hPrev; (void)lpCmd;
    g_hInst = hInst;
    for (i = 0; i < SZ * SZ; i++) g_px[i] = 15;
    for (y = 2; y < 7; y++) for (x = 2; x < 7; x++) g_px[y * SZ + x] = 9;
    for (y = 2; y < 7; y++) for (x = 9; x < 14; x++) g_px[y * SZ + x] = 10;
    for (y = 9; y < 14; y++) for (x = 2; x < 7; x++) g_px[y * SZ + x] = 12;
    for (y = 9; y < 14; y++) for (x = 9; x < 14; x++) g_px[y * SZ + x] = 11;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "IconEdClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("IconEdClass", "Icon & BMP Editor (Win 3.x)",
        WS_OVERLAPPEDWINDOW, 100, 120, 310, 250, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
