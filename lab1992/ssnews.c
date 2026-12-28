#include <windows.h>
#include <string.h>

/*
 * SSNEWS.SCR - Native Windows 3.1 Screen Saver
 *
 * Exports ScreenSaverProc and ScreenSaverConfigureDialog (scrnsave style).
 * Renders a smooth 256-color integer plasma field via 8bpp DIB + logical
 * palette and scrolls live 2026 headlines loaded from C:\TMP\SSNEWS.TXT
 * (written by DESK92.EXE / NEWS92.EXE) with rich built-in fallback copy.
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#define PW 160
#define PH 120
#define MARQUEE_MAX 1024
#define SSNEWS_PATH "C:\\TMP\\SSNEWS.TXT"

static int g_sw = 800;
static int g_sh = 600;
static int g_phase = 0;
static int g_scroll_x = 800;
static int g_speed = 2;
static int g_got_pt = 0;
static POINT g_start_pt;
static char g_marquee[MARQUEE_MAX];

static HGLOBAL g_hPix = NULL;
static HGLOBAL g_hBmi = NULL;
static HPALETTE g_hPal = NULL;
static HFONT g_hBannerFont = NULL;

/* Integer sine table: 64 entries for full 2*PI mapped to [-63, 63] */
static const signed char g_sin64[64] = {
      0,  6, 12, 18, 24, 30, 35, 40,
     45, 49, 53, 56, 59, 61, 62, 63,
     63, 63, 62, 61, 59, 56, 53, 49,
     45, 40, 35, 30, 24, 18, 12,  6,
      0, -6,-12,-18,-24,-30,-35,-40,
    -45,-49,-53,-56,-59,-61,-62,-63,
    -63,-63,-62,-61,-59,-56,-53,-49,
    -45,-40,-35,-30,-24,-18,-12, -6
};

static int isin(int idx)
{
    return (int)g_sin64[idx & 63];
}

static void load_headlines(void)
{
    HFILE hf;
    int n;
    int i;
    int j;
    char buf[768];

    hf = _lopen(SSNEWS_PATH, OF_READ);
    if (hf != HFILE_ERROR) {
        n = (int)_lread(hf, buf, sizeof(buf) - 1);
        _lclose(hf);
        if (n > 8) {
            j = 0;
            for (i = 0; i < n && j < MARQUEE_MAX - 16; i++) {
                if (buf[i] == '\r' || buf[i] == '\n') {
                    if (j > 0 && g_marquee[j - 1] != ' ') {
                        g_marquee[j++] = ' ';
                        g_marquee[j++] = '*';
                        g_marquee[j++] = ' ';
                    }
                } else {
                    g_marquee[j++] = buf[i];
                }
            }
            g_marquee[j] = 0;
            return;
        }
    }

    lstrcpy(g_marquee,
        "2026 LIVE WIRE * Windows 3.1 running native TLS 1.3 X25519 + ChaCha20-Poly1305 on NE2000 * "
        "Run DESK92.EXE to pull live Hacker News & Open-Meteo headlines into C:\\TMP\\SSNEWS.TXT * "
        "CHAIN92 verifies Bitcoin double-SHA-256 block headers natively in 16-bit C89 * ");
}

static void init_plasma_resources(void)
{
    BITMAPINFO FAR *bmi;
    HGLOBAL hPalMem;
    LOGPALETTE FAR *lp;
    int i;
    int r;
    int g;
    int b;

    g_hPix = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)(PW * PH));
    g_hBmi = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                         (DWORD)(sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD)));
    if (!g_hBmi) return;

    bmi = (BITMAPINFO FAR *)GlobalLock(g_hBmi);
    if (!bmi) return;

    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = PW;
    bmi->bmiHeader.biHeight = -PH; /* top-down DIB */
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biBitCount = 8;
    bmi->bmiHeader.biCompression = BI_RGB;
    bmi->bmiHeader.biSizeImage = (DWORD)(PW * PH);
    bmi->bmiHeader.biClrUsed = 256;
    bmi->bmiHeader.biClrImportant = 256;

    hPalMem = GlobalAlloc(GMEM_MOVEABLE,
                          (DWORD)(sizeof(LOGPALETTE) + 256 * sizeof(PALETTEENTRY)));
    lp = hPalMem ? (LOGPALETTE FAR *)GlobalLock(hPalMem) : NULL;
    if (lp) {
        lp->palVersion = 0x0300;
        lp->palNumEntries = 256;
    }

    for (i = 0; i < 256; i++) {
        r = 128 + isin(i >> 2) * 2;
        g = 128 + isin((i >> 2) + 21) * 2;
        b = 128 + isin((i >> 2) + 42) * 2;
        if (r < 0) r = 0;
        if (r > 255) r = 255;
        if (g < 0) g = 0;
        if (g > 255) g = 255;
        if (b < 0) b = 0;
        if (b > 255) b = 255;
        /* Keep index 0 pure black and index 255 bright white for text crispness */
        if (i == 0) { r = 0; g = 0; b = 0; }
        if (i == 255) { r = 255; g = 255; b = 255; }
        bmi->bmiColors[i].rgbRed = (BYTE)r;
        bmi->bmiColors[i].rgbGreen = (BYTE)g;
        bmi->bmiColors[i].rgbBlue = (BYTE)b;
        bmi->bmiColors[i].rgbReserved = 0;
        if (lp) {
            lp->palPalEntry[i].peRed = (BYTE)r;
            lp->palPalEntry[i].peGreen = (BYTE)g;
            lp->palPalEntry[i].peBlue = (BYTE)b;
            lp->palPalEntry[i].peFlags = 0;
        }
    }

    GlobalUnlock(g_hBmi);
    if (lp) {
        g_hPal = CreatePalette(lp);
        GlobalUnlock(hPalMem);
        GlobalFree(hPalMem);
    }

    g_hBannerFont = CreateFont(28, 0, 0, 0, FW_BOLD, 0, 0, 0,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Helv");
}

static void render_plasma(HDC hdc)
{
    unsigned char FAR *pix;
    BITMAPINFO FAR *bmi;
    unsigned char row[PW];
    int y;
    int x;
    int v1;
    int v;
    int t;
    RECT band;
    HBRUSH hBr;
    HFONT hOldFont;
    DWORD ext;
    int tw;
    HPALETTE hOldPal;

    if (!g_hPix || !g_hBmi) return;
    pix = (unsigned char FAR *)GlobalLock(g_hPix);
    bmi = (BITMAPINFO FAR *)GlobalLock(g_hBmi);
    if (!pix || !bmi) {
        if (pix) GlobalUnlock(g_hPix);
        if (bmi) GlobalUnlock(g_hBmi);
        return;
    }

    t = g_phase;
    for (y = 0; y < PH; y++) {
        v1 = isin((y >> 1) + (t >> 1));
        for (x = 0; x < PW; x++) {
            v = v1 + isin((x >> 1) + t) + isin(((x + y) >> 2) - t);
            row[x] = (unsigned char)(1 + (((v + 192 + (t << 1)) & 0xFF) % 254));
        }
        _fmemcpy(pix + (unsigned long)y * PW, row, PW);
    }

    hOldPal = NULL;
    if (g_hPal) {
        hOldPal = SelectPalette(hdc, g_hPal, FALSE);
        RealizePalette(hdc);
    }

    StretchDIBits(hdc, 0, 0, g_sw, g_sh, 0, 0, PW, PH,
                  pix, bmi, DIB_RGB_COLORS, SRCCOPY);

    GlobalUnlock(g_hPix);
    GlobalUnlock(g_hBmi);

    /* Translucent-style dark ticker band at bottom */
    band.left = 0; band.top = g_sh / 2 - 28; band.right = g_sw; band.bottom = g_sh / 2 + 28;
    hBr = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(hdc, &band, hBr);
    DeleteObject(hBr);

    hOldFont = (HFONT)SelectObject(hdc, g_hBannerFont ? g_hBannerFont : GetStockObject(SYSTEM_FONT));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 160));
    TextOut(hdc, g_scroll_x, g_sh / 2 - 14, g_marquee, lstrlen(g_marquee));

    ext = GetTextExtent(hdc, g_marquee, lstrlen(g_marquee));
    tw = (int)LOWORD(ext);
    g_scroll_x -= (4 * g_speed);
    if (g_scroll_x + tw < 0) g_scroll_x = g_sw;

    SetTextColor(hdc, RGB(180, 220, 255));
    TextOut(hdc, 18, 16, "SSNEWS 2026 - Plasma Headlines", 30);

    SelectObject(hdc, hOldFont);
    if (hOldPal) SelectPalette(hdc, hOldPal, FALSE);
    g_phase = (g_phase + g_speed) & 255;
}

BOOL FAR PASCAL _export ScreenSaverConfigureDialog(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg) {
    case WM_INITDIALOG:
        return TRUE;
    case WM_COMMAND:
        if (wParam == IDOK || wParam == IDCANCEL) {
            EndDialog(hDlg, wParam == IDOK);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

long FAR PASCAL _export ScreenSaverProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    POINT pt;

    switch (msg) {
    case WM_CREATE:
        g_sw = GetSystemMetrics(SM_CXSCREEN);
        g_sh = GetSystemMetrics(SM_CYSCREEN);
        g_scroll_x = g_sw;
        load_headlines();
        init_plasma_resources();
        ShowCursor(FALSE);
        SetTimer(hWnd, 1, 55, NULL);
        return 0;

    case WM_TIMER:
        hdc = GetDC(hWnd);
        if (hdc) {
            render_plasma(hdc);
            ReleaseDC(hWnd, hdc);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        render_plasma(hdc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_KEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        DestroyWindow(hWnd);
        return 0;

    case WM_MOUSEMOVE:
        GetCursorPos(&pt);
        if (!g_got_pt) {
            g_start_pt = pt;
            g_got_pt = 1;
        } else if (pt.x != g_start_pt.x || pt.y != g_start_pt.y) {
            DestroyWindow(hWnd);
        }
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        ShowCursor(TRUE);
        if (g_hBannerFont) DeleteObject(g_hBannerFont);
        if (g_hPal) DeleteObject(g_hPal);
        if (g_hPix) GlobalFree(g_hPix);
        if (g_hBmi) GlobalFree(g_hBmi);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)hPrev;
    (void)nShow;

    if (lpCmd && (lpCmd[0] == '/' || lpCmd[0] == '-') && (lpCmd[1] == 'c' || lpCmd[1] == 'C')) {
        MessageBox(NULL,
            "SSNEWS.SCR - Live 2026 Headlines Plasma Screen Saver\r\n"
            "Reads live headlines from C:\\TMP\\SSNEWS.TXT.\r\n"
            "Use DESK92.EXE -> 'Export -> SSNEWS' to refresh headlines.",
            "SSNEWS Setup", MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = ScreenSaverProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = NULL;
    wc.hCursor = NULL;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "SSNewsClass";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindowEx(WS_EX_TOPMOST, "SSNewsClass", "SSNEWS",
                          WS_POPUP | WS_VISIBLE, 0, 0,
                          GetSystemMetrics(SM_CXSCREEN),
                          GetSystemMetrics(SM_CYSCREEN),
                          NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, SW_SHOW);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
