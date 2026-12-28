#include <windows.h>
#include <stdio.h>
#include <string.h>

/* LOUPE92.EXE - Real-Time 4x/8x Desktop Pixel Magnifier & RGB Picker */

#define VIEW_X     8
#define VIEW_Y     36
#define VIEW_W     192
#define VIEW_H     160

#define ID_ZOOM    301
#define ID_FREEZE  302
#define ID_GRID    303
#define ID_COPY    304
#define ID_TIMER   1

static HINSTANCE g_hInst = NULL;
static HWND g_hWnd = NULL;
static HWND g_hZoomBtn = NULL;
static HWND g_hFreezeBtn = NULL;
static HWND g_hGridBtn = NULL;

static int g_zoom = 4;
static int g_frozen = 0;
static int g_grid = 1;
static POINT g_pt;
static COLORREF g_col = 0;

static void copy_hex_to_clip(HWND hWnd) {
    char hex[16];
    HGLOBAL hMem;
    LPSTR pMem;

    wsprintf(hex, "#%02X%02X%02X",
             GetRValue(g_col), GetGValue(g_col), GetBValue(g_col));
    if (!OpenClipboard(hWnd)) return;
    EmptyClipboard();
    hMem = GlobalAlloc(GMEM_MOVEABLE, lstrlen(hex) + 1);
    if (hMem) {
        pMem = GlobalLock(hMem);
        if (pMem) {
            lstrcpy(pMem, hex);
            GlobalUnlock(hMem);
            SetClipboardData(CF_TEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

static void draw_crosshair(HDC hdc) {
    int cx, cy;
    int cell;
    HPEN pBlk, pWht, oldP;

    cell = g_zoom;
    cx = VIEW_X + (VIEW_W / 2) - (cell / 2);
    cy = VIEW_Y + (VIEW_H / 2) - (cell / 2);

    pBlk = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    pWht = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));

    oldP = SelectObject(hdc, pBlk);
    MoveTo(hdc, cx - 1, cy - 1);
    LineTo(hdc, cx + cell + 1, cy - 1);
    LineTo(hdc, cx + cell + 1, cy + cell + 1);
    LineTo(hdc, cx - 1, cy + cell + 1);
    LineTo(hdc, cx - 1, cy - 1);

    SelectObject(hdc, pWht);
    MoveTo(hdc, cx, cy);
    LineTo(hdc, cx + cell, cy);
    LineTo(hdc, cx + cell, cy + cell);
    LineTo(hdc, cx, cy + cell);
    LineTo(hdc, cx, cy);

    /* Horizontal & vertical hair ticks */
    MoveTo(hdc, VIEW_X + 4, cy + cell / 2);
    LineTo(hdc, cx - 3, cy + cell / 2);
    MoveTo(hdc, cx + cell + 3, cy + cell / 2);
    LineTo(hdc, VIEW_X + VIEW_W - 4, cy + cell / 2);
    MoveTo(hdc, cx + cell / 2, VIEW_Y + 4);
    LineTo(hdc, cx + cell / 2, cy - 3);
    MoveTo(hdc, cx + cell / 2, cy + cell + 3);
    LineTo(hdc, cx + cell / 2, VIEW_Y + VIEW_H - 4);

    SelectObject(hdc, oldP);
    DeleteObject(pBlk);
    DeleteObject(pWht);
}

static void draw_pixel_grid(HDC hdc) {
    HPEN pen, oldP;
    int x, y;

    if (!g_grid || g_zoom < 4) return;
    pen = CreatePen(PS_SOLID, 1, RGB(96, 96, 96));
    oldP = SelectObject(hdc, pen);
    for (x = g_zoom; x < VIEW_W; x += g_zoom) {
        MoveTo(hdc, VIEW_X + x, VIEW_Y);
        LineTo(hdc, VIEW_X + x, VIEW_Y + VIEW_H);
    }
    for (y = g_zoom; y < VIEW_H; y += g_zoom) {
        MoveTo(hdc, VIEW_X, VIEW_Y + y);
        LineTo(hdc, VIEW_X + VIEW_W, VIEW_Y + y);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pen);
}

static void paint_loupe(HWND hWnd) {
    HDC hdc;
    HDC hdcScr;
    HDC hdcMem;
    HBITMAP hBm, oldBm;
    PAINTSTRUCT ps;
    RECT rc;
    HBRUSH br;
    HPEN pSh, pHi, oldP;
    HFONT hFont, oldF;
    int sw, sh;
    int srcW, srcH, srcX, srcY;
    char buf[64];

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);

    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    /* Sample screen around cursor */
    if (!g_frozen) {
        GetCursorPos(&g_pt);
    }
    hdcScr = GetDC(NULL);
    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    srcW = VIEW_W / g_zoom;
    srcH = VIEW_H / g_zoom;
    srcX = g_pt.x - srcW / 2;
    srcY = g_pt.y - srcH / 2;
    if (srcX < 0) srcX = 0;
    if (srcY < 0) srcY = 0;
    if (srcX + srcW > sw) srcX = sw - srcW;
    if (srcY + srcH > sh) srcY = sh - srcH;

    if (!g_frozen) {
        g_col = GetPixel(hdcScr, g_pt.x, g_pt.y);
    }

    hdcMem = CreateCompatibleDC(hdc);
    hBm = CreateCompatibleBitmap(hdc, VIEW_W, VIEW_H);
    oldBm = SelectObject(hdcMem, hBm);

    StretchBlt(hdcMem, 0, 0, VIEW_W, VIEW_H,
               hdcScr, srcX, srcY, srcW, srcH, SRCCOPY);
    ReleaseDC(NULL, hdcScr);

    BitBlt(hdc, VIEW_X, VIEW_Y, VIEW_W, VIEW_H, hdcMem, 0, 0, SRCCOPY);
    SelectObject(hdcMem, oldBm);
    DeleteObject(hBm);
    DeleteDC(hdcMem);

    draw_pixel_grid(hdc);
    draw_crosshair(hdc);

    /* Sunken frame around magnifier */
    pSh = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
    pHi = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    oldP = SelectObject(hdc, pSh);
    MoveTo(hdc, VIEW_X - 1, VIEW_Y + VIEW_H);
    LineTo(hdc, VIEW_X - 1, VIEW_Y - 1);
    LineTo(hdc, VIEW_X + VIEW_W, VIEW_Y - 1);
    SelectObject(hdc, pHi);
    MoveTo(hdc, VIEW_X + VIEW_W, VIEW_Y - 1);
    LineTo(hdc, VIEW_X + VIEW_W, VIEW_Y + VIEW_H);
    LineTo(hdc, VIEW_X - 1, VIEW_Y + VIEW_H);
    SelectObject(hdc, oldP);
    DeleteObject(pSh);
    DeleteObject(pHi);

    /* Swatch box */
    rc.left = VIEW_X;
    rc.top = VIEW_Y + VIEW_H + 8;
    rc.right = VIEW_X + 36;
    rc.bottom = VIEW_Y + VIEW_H + 40;
    br = CreateSolidBrush(g_col);
    FillRect(hdc, &rc, br);
    DeleteObject(br);
    pSh = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    oldP = SelectObject(hdc, pSh);
    MoveTo(hdc, rc.left, rc.top);
    LineTo(hdc, rc.right, rc.top);
    LineTo(hdc, rc.right, rc.bottom);
    LineTo(hdc, rc.left, rc.bottom);
    LineTo(hdc, rc.left, rc.top);
    SelectObject(hdc, oldP);
    DeleteObject(pSh);

    /* Live coordinates & RGB hex readout */
    hFont = GetStockObject(ANSI_FIXED_FONT);
    oldF = SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));

    wsprintf(buf, "X:%3d Y:%3d %dx%s",
             g_pt.x, g_pt.y, g_zoom, g_frozen ? (LPSTR)" F" : (LPSTR)"");
    TextOut(hdc, VIEW_X + 44, VIEW_Y + VIEW_H + 6, buf, lstrlen(buf));

    wsprintf(buf, "HEX:#%02X%02X%02X",
             GetRValue(g_col), GetGValue(g_col), GetBValue(g_col));
    TextOut(hdc, VIEW_X + 44, VIEW_Y + VIEW_H + 20, buf, lstrlen(buf));

    wsprintf(buf, "RGB:%3u,%3u,%3u",
             GetRValue(g_col), GetGValue(g_col), GetBValue(g_col));
    TextOut(hdc, VIEW_X + 44, VIEW_Y + VIEW_H + 34, buf, lstrlen(buf));

    SelectObject(hdc, oldF);
    EndPaint(hWnd, &ps);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hZoomBtn = CreateWindow("BUTTON", "8x",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8, 6, 36, 22, hWnd, (HMENU)ID_ZOOM, g_hInst, NULL);
        g_hFreezeBtn = CreateWindow("BUTTON", "Freeze",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            48, 6, 52, 22, hWnd, (HMENU)ID_FREEZE, g_hInst, NULL);
        g_hGridBtn = CreateWindow("BUTTON", "Grid",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            104, 6, 42, 22, hWnd, (HMENU)ID_GRID, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            150, 6, 50, 22, hWnd, (HMENU)ID_COPY, g_hInst, NULL);
        GetCursorPos(&g_pt);
        SetTimer(hWnd, ID_TIMER, 66, NULL);
        return 0;

    case WM_TIMER:
        if (!g_frozen) {
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_ZOOM) {
            g_zoom = (g_zoom == 4) ? 8 : 4;
            SetWindowText(g_hZoomBtn, (g_zoom == 4) ? "8x" : "4x");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_FREEZE) {
            g_frozen = !g_frozen;
            SetWindowText(g_hFreezeBtn, g_frozen ? "Live" : "Freeze");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_GRID) {
            g_grid = !g_grid;
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_COPY) {
            copy_hex_to_clip(hWnd);
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_SPACE) {
            g_frozen = !g_frozen;
            SetWindowText(g_hFreezeBtn, g_frozen ? "Live" : "Freeze");
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        paint_loupe(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER);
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
    wc.lpszClassName = "Loupe92Class";
    RegisterClass(&wc);

    hWnd = CreateWindowEx(WS_EX_TOPMOST, "Loupe92Class", "LOUPE92 Magnifier",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        540, 40, 216, 282, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
