#include <windows.h>
#include <string.h>

/*
 * EXPOSE92.EXE - Live Alt+Tab Expose Thumbnail Switcher for Win 3.1
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Captures live StretchBlt miniatures of all visible top-level windows
 * into an 800x600x256 overview grid with title overlays. Click any
 * thumbnail (or press 1-9 / Arrow keys + Enter) to focus that window.
 */

#define MAX_EX_WINS   16
#define THUMB_W       220
#define THUMB_H       146

#define ID_BTN_REFR   301
#define ID_BTN_HIDE   302
#define IDT_POLL      1

typedef struct {
    HWND    hwnd;
    HBITMAP hBmp;
    RECT    card;
    RECT    src;
    char    title[48];
    int     iconic;
} EX_ITEM;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HFONT     g_hFontTitle;
static HFONT     g_hFontLabel;

static EX_ITEM   g_items[MAX_EX_WINS];
static int       g_nItems = 0;
static int       g_hover = 0;
static int       g_cols = 3;
static int       g_hotkey_down = 0;

static void free_thumbs(void) {
    int i;
    for (i = 0; i < g_nItems; i++) {
        if (g_items[i].hBmp) {
            DeleteObject(g_items[i].hBmp);
            g_items[i].hBmp = NULL;
        }
    }
    g_nItems = 0;
}

static int is_expose_target(HWND hwnd) {
    char cls[32];
    char title[48];

    if (!hwnd || !IsWindow(hwnd)) return 0;
    if (hwnd == g_hWnd) return 0;
    if (hwnd == GetDesktopWindow()) return 0;
    if (!IsWindowVisible(hwnd)) return 0;
    if (GetParent(hwnd) != NULL) return 0;
    if (GetWindow(hwnd, GW_OWNER) != NULL) return 0;

    cls[0] = '\0';
    GetClassName(hwnd, cls, sizeof(cls));
    if (lstrcmpi((LPSTR)cls, "Expose92Class") == 0) return 0;
    if (lstrcmpi((LPSTR)cls, "TaskBar92Class") == 0) return 0;

    title[0] = '\0';
    GetWindowText(hwnd, title, sizeof(title));
    if (!title[0] && lstrcmpi((LPSTR)cls, "Progman") != 0) return 0;

    return 1;
}

BOOL CALLBACK ExposeEnumProc(HWND hwnd, LPARAM lParam) {
    RECT r;
    (void)lParam;

    if (g_nItems >= MAX_EX_WINS) return FALSE;
    if (!is_expose_target(hwnd)) return TRUE;

    g_items[g_nItems].hwnd = hwnd;
    g_items[g_nItems].hBmp = NULL;
    g_items[g_nItems].iconic = IsIconic(hwnd) ? 1 : 0;
    GetWindowRect(hwnd, &r);
    g_items[g_nItems].src = r;
    GetWindowText(hwnd, g_items[g_nItems].title, 48);
    if (!g_items[g_nItems].title[0]) {
        lstrcpy((LPSTR)g_items[g_nItems].title, "Program Manager");
    }
    g_nItems++;
    return TRUE;
}

static void capture_all(int hide_first) {
    HDC hdcScr;
    HDC hdcMem;
    HDC hdcWin;
    HBITMAP hOld;
    int i;
    int sw;
    int sh;
    int cw;
    int ch;
    int rows;
    int col;
    int row;
    int cell_w;
    int cell_h;
    int x0;
    int y0;
    int tw;
    int th;
    RECT wrc;

    free_thumbs();

    if (hide_first && g_hWnd) {
        ShowWindow(g_hWnd, SW_HIDE);
        UpdateWindow(GetDesktopWindow());
    }

    EnumWindows(ExposeEnumProc, 0L);

    hdcScr = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdcScr);

    for (i = 0; i < g_nItems; i++) {
        if (!g_items[i].iconic) {
            sw = g_items[i].src.right - g_items[i].src.left;
            sh = g_items[i].src.bottom - g_items[i].src.top;
            if (sw > 8 && sh > 8) {
                g_items[i].hBmp = CreateCompatibleBitmap(hdcScr, THUMB_W, THUMB_H);
                if (g_items[i].hBmp) {
                    hOld = (HBITMAP)SelectObject(hdcMem, g_items[i].hBmp);
                    PatBlt(hdcMem, 0, 0, THUMB_W, THUMB_H, BLACKNESS);
                    hdcWin = GetWindowDC(g_items[i].hwnd);
                    if (hdcWin) {
                        SetStretchBltMode(hdcMem, COLORONCOLOR);
                        StretchBlt(hdcMem, 0, 0, THUMB_W, THUMB_H,
                                   hdcWin, 0, 0, sw, sh, SRCCOPY);
                        ReleaseDC(g_items[i].hwnd, hdcWin);
                    }
                    SelectObject(hdcMem, hOld);
                }
            }
        }
    }

    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScr);

    GetClientRect(g_hWnd, &wrc);
    cw = wrc.right;
    ch = wrc.bottom - 52;
    if (cw < 320) cw = 760;
    if (ch < 200) ch = 500;

    if (g_nItems <= 1) g_cols = 1;
    else if (g_nItems <= 4) g_cols = 2;
    else if (g_nItems <= 9) g_cols = 3;
    else g_cols = 4;

    rows = (g_nItems + g_cols - 1) / g_cols;
    if (rows < 1) rows = 1;

    cell_w = cw / g_cols;
    cell_h = ch / rows;
    tw = cell_w - 28;
    th = cell_h - 38;
    if (tw > THUMB_W) tw = THUMB_W;
    if (th > THUMB_H) th = THUMB_H;
    if (tw < 80) tw = 80;
    if (th < 60) th = 60;

    for (i = 0; i < g_nItems; i++) {
        row = i / g_cols;
        col = i % g_cols;
        x0 = col * cell_w + (cell_w - tw) / 2;
        y0 = 48 + row * cell_h + (cell_h - th - 20) / 2;
        SetRect(&g_items[i].card, x0, y0, x0 + tw, y0 + th);
    }

    if (g_hover >= g_nItems) g_hover = g_nItems - 1;
    if (g_hover < 0) g_hover = 0;

    if (hide_first && g_hWnd) {
        ShowWindow(g_hWnd, SW_SHOW);
        SetWindowPos(g_hWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetActiveWindow(g_hWnd);
    }
    InvalidateRect(g_hWnd, NULL, TRUE);
}

static void activate_item(int idx) {
    HWND target;
    if (idx < 0 || idx >= g_nItems) return;
    target = g_items[idx].hwnd;
    if (!IsWindow(target)) return;

    ShowWindow(g_hWnd, SW_MINIMIZE);
    if (IsIconic(target)) {
        ShowWindow(target, SW_RESTORE);
    }
    BringWindowToTop(target);
    SetActiveWindow(target);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    HDC hdcMem;
    HBITMAP hOld;
    RECT rc;
    RECT tr;
    HBRUSH br;
    HPEN pen;
    HPEN oldp;
    int i;
    int mx;
    int my;
    int alt;
    int tab;
    int hit;
    char lbl[64];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hFontTitle = CreateFont(-16, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontLabel = CreateFont(-12, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");

        CreateWindow("BUTTON", "Refresh (F5)", WS_CHILD | WS_VISIBLE,
                     580, 9, 96, 26, hwnd, (HMENU)ID_BTN_REFR, g_hInst, NULL);
        CreateWindow("BUTTON", "Close", WS_CHILD | WS_VISIBLE,
                     684, 9, 76, 26, hwnd, (HMENU)ID_BTN_HIDE, g_hInst, NULL);

        SetTimer(hwnd, IDT_POLL, 90, NULL);
        capture_all(0);
        return 0L;

    case WM_TIMER:
        if (wParam == IDT_POLL) {
            alt = (GetAsyncKeyState(VK_MENU) & 0x8000) ? 1 : 0;
            tab = (GetAsyncKeyState(VK_TAB) & 0x8000) ? 1 : 0;
            if (alt && tab && !g_hotkey_down) {
                g_hotkey_down = 1;
                if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
                capture_all(1);
            } else if (!(alt && tab)) {
                g_hotkey_down = 0;
            }
        }
        return 0L;

    case WM_COMMAND:
        if (wParam == ID_BTN_REFR) capture_all(1);
        else if (wParam == ID_BTN_HIDE) ShowWindow(hwnd, SW_MINIMIZE);
        return 0L;

    case WM_MOUSEMOVE:
        mx = LOWORD(lParam);
        my = HIWORD(lParam);
        hit = -1;
        for (i = 0; i < g_nItems; i++) {
            tr = g_items[i].card;
            tr.bottom += 22;
            if (mx >= tr.left && mx <= tr.right && my >= tr.top && my <= tr.bottom) {
                hit = i;
                break;
            }
        }
        if (hit >= 0 && hit != g_hover) {
            g_hover = hit;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0L;

    case WM_LBUTTONDOWN:
        mx = LOWORD(lParam);
        my = HIWORD(lParam);
        for (i = 0; i < g_nItems; i++) {
            tr = g_items[i].card;
            tr.bottom += 22;
            if (mx >= tr.left && mx <= tr.right && my >= tr.top && my <= tr.bottom) {
                activate_item(i);
                break;
            }
        }
        return 0L;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            ShowWindow(hwnd, SW_MINIMIZE);
        } else if (wParam == VK_F5 || wParam == 'R') {
            capture_all(1);
        } else if (wParam == VK_RETURN || wParam == VK_SPACE) {
            activate_item(g_hover);
        } else if (wParam == VK_RIGHT && g_nItems > 0) {
            g_hover = (g_hover + 1) % g_nItems;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wParam == VK_LEFT && g_nItems > 0) {
            g_hover = (g_hover + g_nItems - 1) % g_nItems;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wParam == VK_DOWN && g_hover + g_cols < g_nItems) {
            g_hover += g_cols;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wParam == VK_UP && g_hover - g_cols >= 0) {
            g_hover -= g_cols;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wParam >= '1' && wParam <= '9') {
            hit = (int)(wParam - '1');
            if (hit < g_nItems) activate_item(hit);
        }
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);

        br = CreateSolidBrush(RGB(18, 28, 44));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        /* Top bar */
        SetRect(&tr, 0, 0, rc.right, 44);
        br = CreateSolidBrush(RGB(0, 68, 102));
        FillRect(hdc, &tr, br);
        DeleteObject(br);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        SelectObject(hdc, g_hFontTitle);
        wsprintf(lbl, "EXPOSE92 Live Window Overview (%d open)", g_nItems);
        TextOut(hdc, 14, 12, lbl, lstrlen((LPSTR)lbl));

        hdcMem = CreateCompatibleDC(hdc);
        SelectObject(hdc, g_hFontLabel);

        for (i = 0; i < g_nItems; i++) {
            int cw;
            int ch;

            tr = g_items[i].card;
            cw = tr.right - tr.left;
            ch = tr.bottom - tr.top;

            /* Drop shadow */
            SetRect(&rc, tr.left + 5, tr.top + 5, tr.right + 5, tr.bottom + 25);
            br = CreateSolidBrush(RGB(8, 12, 20));
            FillRect(hdc, &rc, br);
            DeleteObject(br);

            if (g_items[i].hBmp) {
                hOld = (HBITMAP)SelectObject(hdcMem, g_items[i].hBmp);
                SetStretchBltMode(hdc, COLORONCOLOR);
                StretchBlt(hdc, tr.left, tr.top, cw, ch,
                           hdcMem, 0, 0, THUMB_W, THUMB_H, SRCCOPY);
                SelectObject(hdcMem, hOld);
            } else {
                br = CreateSolidBrush(RGB(42, 62, 88));
                FillRect(hdc, &tr, br);
                DeleteObject(br);
                SetTextColor(hdc, RGB(200, 224, 244));
                TextOut(hdc, tr.left + 12, tr.top + ch / 2 - 6,
                        g_items[i].iconic ? "(Minimized Window)" : "(Live Window)",
                        g_items[i].iconic ? 18 : 13);
            }

            /* Title overlay strip */
            SetRect(&rc, tr.left, tr.bottom, tr.right, tr.bottom + 20);
            br = CreateSolidBrush(i == g_hover ? RGB(0, 148, 152) : RGB(32, 48, 68));
            FillRect(hdc, &rc, br);
            DeleteObject(br);

            SetTextColor(hdc, RGB(255, 255, 255));
            wsprintf(lbl, "%d. %s", i + 1, (LPSTR)g_items[i].title);
            TextOut(hdc, tr.left + 6, tr.bottom + 3, lbl, lstrlen((LPSTR)lbl));

            /* Frame highlight */
            pen = CreatePen(PS_SOLID, i == g_hover ? 2 : 1,
                            i == g_hover ? RGB(0, 232, 214) : RGB(104, 136, 168));
            oldp = (HPEN)SelectObject(hdc, pen);
            SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, tr.left - 1, tr.top - 1, tr.right + 1, tr.bottom + 21);
            SelectObject(hdc, oldp);
            DeleteObject(pen);
        }

        DeleteDC(hdcMem);

        if (g_nItems == 0) {
            SetTextColor(hdc, RGB(210, 226, 240));
            SelectObject(hdc, g_hFontTitle);
            TextOut(hdc, 240, 260, "No other open windows detected.", 31);
        }

        EndPaint(hwnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hwnd, IDT_POLL);
        free_thumbs();
        if (g_hFontTitle) DeleteObject(g_hFontTitle);
        if (g_hFontLabel) DeleteObject(g_hFontLabel);
        PostQuitMessage(0);
        return 0L;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hwnd;
    int sw;
    int sh;
    int w;
    int h;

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
    wc.hbrBackground = NULL;
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Expose92Class";

    if (!RegisterClass(&wc)) return 0;

    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    w = (sw >= 800) ? 780 : sw - 16;
    h = (sh >= 600) ? 560 : sh - 32;

    hwnd = CreateWindow("Expose92Class",
                        "EXPOSE92 - Live Alt+Tab Expose Switcher",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        (sw - w) / 2, (sh - h) / 2, w, h,
                        NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
