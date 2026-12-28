#include <windows.h>
#include <string.h>

/*
 * WIN95UI.EXE - Non-Destructive Win95 Shell Decorator & Theme Engine
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Keeps stock USER.EXE 100% untouched & boot-safe!
 * Features:
 *   - 6 live themes (incl. Dark Slate 95, Midnight Cyan, Win95 Teal,
 *     Obsidian Amber, Graphite Pro & Win 3.1 Stock restore) using
 *     SetSysColors across all 19 Win 3.1 system color indices.
 *   - Safe task-local WH_CALLWNDPROC hook (GetCurrentTask()) monitoring
 *     WM_NCPAINT / WM_NCACTIVATE + custom multi-band gradient titlebar
 *     & clickable Win95 [x] close button painted via GetWindowDC!
 *   - Non-destructive dithered checkerboard drop-shadow overlay (two
 *     WS_POPUP 50% dithered strips positioned right behind active window).
 *   - Floating Win95 [x] close-button overlay for active external windows
 *     (posts WM_CLOSE safely on click).
 *   - Live full-contents window-drag helper (drag Preview or Alt+Drag any
 *     top-level window with live MoveWindow repainting!).
 */

#define ID_SHADOW    201
#define ID_CLOSEOVL  202
#define ID_FULLDRAG  203
#define ID_PREVIEW   204
#define ID_RESTORE   205
#define ID_THEME0    210

#define TIMER_OVL    1
#define TIMER_DRAG   2

#define SHADOW_SZ    6
#define N_THEMES     6
#define N_SYSCOLS    19

typedef struct tagUITH {
    const char *name;
    COLORREF cols[N_SYSCOLS];
    COLORREF gradL;
    COLORREF gradR;
} UITH;

static const int g_colIds[N_SYSCOLS] = {
    COLOR_BACKGROUND,
    COLOR_SCROLLBAR,
    COLOR_ACTIVECAPTION,
    COLOR_INACTIVECAPTION,
    COLOR_MENU,
    COLOR_WINDOW,
    COLOR_WINDOWFRAME,
    COLOR_MENUTEXT,
    COLOR_WINDOWTEXT,
    COLOR_CAPTIONTEXT,
    COLOR_ACTIVEBORDER,
    COLOR_INACTIVEBORDER,
    COLOR_APPWORKSPACE,
    COLOR_HIGHLIGHT,
    COLOR_HIGHLIGHTTEXT,
    COLOR_BTNFACE,
    COLOR_BTNSHADOW,
    COLOR_BTNTEXT,
    COLOR_GRAYTEXT
};

static const UITH g_themes[N_THEMES] = {
    { "Win95 Teal",
      { RGB(0,128,128), RGB(192,192,192), RGB(0,0,128), RGB(128,128,128),
        RGB(192,192,192), RGB(255,255,255), RGB(0,0,0), RGB(0,0,0),
        RGB(0,0,0), RGB(255,255,255), RGB(192,192,192), RGB(192,192,192),
        RGB(128,128,128), RGB(0,0,128), RGB(255,255,255), RGB(192,192,192),
        RGB(128,128,128), RGB(0,0,0), RGB(128,128,128) },
      RGB(0, 0, 128), RGB(16, 132, 208) },

    { "Dark Slate 95",
      { RGB(20,24,34), RGB(54,60,76), RGB(48,68,120), RGB(52,56,68),
        RGB(44,48,60), RGB(28,32,42), RGB(16,18,24), RGB(224,228,238),
        RGB(228,232,240), RGB(255,255,255), RGB(76,86,106), RGB(56,60,72),
        RGB(18,20,28), RGB(80,120,200), RGB(255,255,255), RGB(52,58,70),
        RGB(26,30,38), RGB(230,236,245), RGB(130,140,160) },
      RGB(36, 52, 108), RGB(96, 132, 200) },

    { "Midnight Cyan",
      { RGB(8,18,28), RGB(24,48,64), RGB(0,112,136), RGB(32,52,64),
        RGB(20,38,48), RGB(12,24,34), RGB(0,160,180), RGB(200,244,250),
        RGB(210,248,255), RGB(255,255,255), RGB(0,148,168), RGB(38,60,72),
        RGB(6,14,22), RGB(0,168,192), RGB(8,18,28), RGB(28,54,68),
        RGB(10,24,34), RGB(220,250,255), RGB(100,150,165) },
      RGB(0, 72, 112), RGB(0, 200, 224) },

    { "Obsidian Amber",
      { RGB(18,14,10), RGB(62,48,32), RGB(144,82,12), RGB(64,50,36),
        RGB(42,32,22), RGB(22,16,12), RGB(180,120,40), RGB(255,212,128),
        RGB(255,204,96), RGB(255,244,200), RGB(128,88,40), RGB(64,48,32),
        RGB(14,10,8), RGB(196,120,16), RGB(20,12,4), RGB(56,42,28),
        RGB(24,18,12), RGB(255,220,140), RGB(140,112,72) },
      RGB(112, 56, 8), RGB(224, 148, 32) },

    { "Graphite Pro",
      { RGB(64,68,74), RGB(164,168,176), RGB(76,84,98), RGB(132,136,144),
        RGB(204,208,214), RGB(242,244,248), RGB(48,52,60), RGB(20,24,32),
        RGB(20,24,32), RGB(255,255,255), RGB(144,148,158), RGB(164,168,176),
        RGB(92,96,104), RGB(72,96,136), RGB(255,255,255), RGB(196,200,208),
        RGB(120,124,132), RGB(16,20,26), RGB(128,132,140) },
      RGB(56, 64, 78), RGB(132, 146, 168) },

    { "Win 3.1 Stock",
      { RGB(192,192,192), RGB(192,192,192), RGB(0,0,128), RGB(255,255,255),
        RGB(255,255,255), RGB(255,255,255), RGB(0,0,0), RGB(0,0,0),
        RGB(0,0,0), RGB(255,255,255), RGB(192,192,192), RGB(255,255,255),
        RGB(255,255,255), RGB(0,0,128), RGB(255,255,255), RGB(192,192,192),
        RGB(128,128,128), RGB(0,0,0), RGB(128,128,128) },
      RGB(0, 0, 128), RGB(0, 0, 128) }
};

static HINSTANCE g_hInst     = NULL;
static HWND      g_hMain     = NULL;
static HWND      g_hPreview  = NULL;
static HWND      g_hShadR    = NULL;
static HWND      g_hShadB    = NULL;
static HWND      g_hCloseOvl = NULL;
static HWND      g_hTarget   = NULL;

static HWND      g_hBtnShad  = NULL;
static HWND      g_hBtnClose = NULL;
static HWND      g_hBtnDrag  = NULL;

static HBRUSH    g_hDitherBr = NULL;
static HBITMAP   g_hDitherBm = NULL;
static HHOOK     g_hHook     = NULL;
static HOOKPROC  g_lpfnHook  = NULL;

static COLORREF  g_origCols[N_SYSCOLS];
static int       g_themeIdx  = 0;
static int       g_shadowOn  = 1;
static int       g_closeOvlOn = 1;
static int       g_fullDragOn = 1;
static DWORD     g_ncCount   = 0;
static int       g_inNc      = 0;

/* Live full-contents drag state */
static int       g_dragAct   = 0;
static HWND      g_dragHwnd  = NULL;
static POINT     g_dragStartPt;
static RECT      g_dragStartRc;

/* Exact Win16 SendMessage stack frame layout for WH_CALLWNDPROC */
typedef struct tagCWP16 {
    LPARAM lParam;
    WPARAM wParam;
    UINT   message;
    HWND   hwnd;
} CWP16, FAR *LPCWP16;

static int is_our_overlay(HWND h) {
    return (h == g_hShadR || h == g_hShadB || h == g_hCloseOvl);
}

static void capture_orig_colors(void) {
    int i;
    for (i = 0; i < N_SYSCOLS; i++) {
        g_origCols[i] = GetSysColor(g_colIds[i]);
    }
}

static void apply_theme(int idx) {
    if (idx < 0 || idx >= N_THEMES) return;
    g_themeIdx = idx;
    SetSysColors(N_SYSCOLS, (const int FAR *)g_colIds,
                 (const COLORREF FAR *)g_themes[idx].cols);
    if (g_hMain) InvalidateRect(g_hMain, NULL, TRUE);
    if (g_hPreview) InvalidateRect(g_hPreview, NULL, TRUE);
}

static void restore_orig_colors(void) {
    g_themeIdx = 5;
    SetSysColors(N_SYSCOLS, (const int FAR *)g_colIds,
                 (const COLORREF FAR *)g_origCols);
}

/* Paint a multi-band Win95 gradient titlebar + crisp [x] close button */
static void paint_win95_caption(HWND hWnd) {
    HDC hdc;
    RECT rc, bx;
    int bw, capH, fx, fy, steps, i, r0, g0, b0, r1, g1, b1;
    int x0, x1;
    HBRUSH br;
    HPEN pen, oldP;
    HFONT oldF;
    char title[64];
    COLORREF cL = g_themes[g_themeIdx].gradL;
    COLORREF cR = g_themes[g_themeIdx].gradR;

    if (IsIconic(hWnd)) return;
    hdc = GetWindowDC(hWnd);
    if (!hdc) return;

    GetWindowRect(hWnd, &rc);
    bw = rc.right - rc.left;
    fx = GetSystemMetrics(SM_CXFRAME);
    fy = GetSystemMetrics(SM_CYFRAME);
    capH = GetSystemMetrics(SM_CYCAPTION);

    /* Horizontal gradient caption strip between sysmenu icon and right buttons */
    x0 = fx + GetSystemMetrics(SM_CXSIZE) + 1;
    x1 = bw - fx - 3 * GetSystemMetrics(SM_CXSIZE) - 2;
    if (x1 > x0 + 20) {
        r0 = GetRValue(cL); g0 = GetGValue(cL); b0 = GetBValue(cL);
        r1 = GetRValue(cR); g1 = GetGValue(cR); b1 = GetBValue(cR);
        steps = 16;
        for (i = 0; i < steps; i++) {
            RECT s;
            int cr = r0 + ((r1 - r0) * i) / (steps - 1);
            int cg = g0 + ((g1 - g0) * i) / (steps - 1);
            int cb = b0 + ((b1 - b0) * i) / (steps - 1);
            s.left   = x0 + ((x1 - x0) * i) / steps;
            s.right  = x0 + ((x1 - x0) * (i + 1)) / steps;
            s.top    = fy;
            s.bottom = fy + capH - 1;
            br = CreateSolidBrush(RGB(cr, cg, cb));
            FillRect(hdc, &s, br);
            DeleteObject(br);
        }
        title[0] = 0;
        GetWindowText(hWnd, title, sizeof(title));
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        oldF = SelectObject(hdc, GetStockObject(ANSI_VAR_FONT));
        TextOut(hdc, x0 + 6, fy + 2, title, lstrlen(title));
        SelectObject(hdc, oldF);
    }

    /* Raised 3D Win95 [x] close button painted at top-right of caption */
    bx.right  = bw - fx - 2;
    bx.left   = bx.right - (capH - 3);
    bx.top    = fy + 2;
    bx.bottom = fy + capH - 2;
    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &bx, br);
    DeleteObject(br);

    pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    oldP = SelectObject(hdc, pen);
    MoveTo(hdc, bx.left, bx.bottom); LineTo(hdc, bx.left, bx.top);
    LineTo(hdc, bx.right, bx.top);
    SelectObject(hdc, oldP); DeleteObject(pen);

    pen = CreatePen(PS_SOLID, 1, RGB(64, 64, 64));
    oldP = SelectObject(hdc, pen);
    MoveTo(hdc, bx.right, bx.top); LineTo(hdc, bx.right, bx.bottom);
    LineTo(hdc, bx.left, bx.bottom);
    SelectObject(hdc, oldP); DeleteObject(pen);

    /* Crisp 'X' glyph */
    pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    oldP = SelectObject(hdc, pen);
    MoveTo(hdc, bx.left + 4, bx.top + 4);
    LineTo(hdc, bx.right - 3, bx.bottom - 3);
    MoveTo(hdc, bx.right - 4, bx.top + 4);
    LineTo(hdc, bx.left + 3, bx.bottom - 3);
    SelectObject(hdc, oldP); DeleteObject(pen);

    ReleaseDC(hWnd, hdc);
}

static int hit_win95_close(HWND hWnd, POINT screenPt) {
    RECT rc;
    int fx, fy, capH, bxL, bxR, bxT, bxB;
    GetWindowRect(hWnd, &rc);
    fx = GetSystemMetrics(SM_CXFRAME);
    fy = GetSystemMetrics(SM_CYFRAME);
    capH = GetSystemMetrics(SM_CYCAPTION);
    bxR = rc.right - fx - 2;
    bxL = bxR - (capH - 3);
    bxT = rc.top + fy + 2;
    bxB = rc.top + fy + capH - 2;
    return (screenPt.x >= bxL && screenPt.x <= bxR &&
            screenPt.y >= bxT && screenPt.y <= bxB);
}

/* Safe task-local WH_CALLWNDPROC hook monitoring WM_NCPAINT / WM_NCACTIVATE */
LRESULT CALLBACK _export NcHookProc(int code, WPARAM wParam, LPARAM lParam) {
    LPCWP16 cwp;
    if (code >= 0 && lParam && !g_inNc) {
        cwp = (LPCWP16)lParam;
        if (cwp->message == WM_NCPAINT || cwp->message == WM_NCACTIVATE) {
            g_ncCount++;
        }
    }
    return CallNextHookEx(g_hHook, code, wParam, lParam);
}

/* Find top-most visible overlapped captioned window (excluding our overlays) */
static HWND find_target_window(void) {
    HWND h = GetTopWindow(NULL);
    while (h) {
        if (IsWindowVisible(h) && !IsIconic(h) && !is_our_overlay(h)) {
            LONG style = GetWindowLong(h, GWL_STYLE);
            if ((style & WS_CAPTION) == WS_CAPTION && !(style & WS_CHILD)) {
                return h;
            }
        }
        h = GetWindow(h, GW_HWNDNEXT);
    }
    return NULL;
}

static void hide_overlays(void) {
    if (g_hShadR)    ShowWindow(g_hShadR, SW_HIDE);
    if (g_hShadB)    ShowWindow(g_hShadB, SW_HIDE);
    if (g_hCloseOvl) ShowWindow(g_hCloseOvl, SW_HIDE);
}

static void update_overlays(void) {
    HWND target;
    RECT rc;
    int w, h, fx, fy, capH, btnSz;

    target = find_target_window();
    g_hTarget = target;
    if (!target || IsZoomed(target)) {
        hide_overlays();
        return;
    }

    GetWindowRect(target, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 60 || h < 40) {
        hide_overlays();
        return;
    }

    if (g_shadowOn && g_hShadR && g_hShadB) {
        SetWindowPos(g_hShadR, target,
                     rc.right, rc.top + SHADOW_SZ,
                     SHADOW_SZ, h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetWindowPos(g_hShadB, target,
                     rc.left + SHADOW_SZ, rc.bottom,
                     w, SHADOW_SZ,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        if (g_hShadR) ShowWindow(g_hShadR, SW_HIDE);
        if (g_hShadB) ShowWindow(g_hShadB, SW_HIDE);
    }

    if (g_closeOvlOn && g_hCloseOvl &&
        target != g_hMain && target != g_hPreview) {
        fx = GetSystemMetrics(SM_CXFRAME);
        fy = GetSystemMetrics(SM_CYFRAME);
        capH = GetSystemMetrics(SM_CYCAPTION);
        btnSz = capH - 3;
        SetWindowPos(g_hCloseOvl, HWND_TOPMOST,
                     rc.right - fx - btnSz - 2, rc.top + fy + 2,
                     btnSz, btnSz,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else if (g_hCloseOvl) {
        ShowWindow(g_hCloseOvl, SW_HIDE);
    }
}

/* ---------- Overlay & Preview Window Procs ---------- */

long FAR PASCAL _export ShadowWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        if (g_hDitherBr) {
            FillRect(hdc, &rc, g_hDitherBr);
        }
        EndPaint(hWnd, &ps);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

long FAR PASCAL _export CloseOvlWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH br;
    HPEN pen, oldP;
    switch (msg) {
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        br = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &rc, br);
        DeleteObject(br);
        pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        oldP = SelectObject(hdc, pen);
        MoveTo(hdc, 0, rc.bottom - 1); LineTo(hdc, 0, 0);
        LineTo(hdc, rc.right - 1, 0);
        SelectObject(hdc, oldP); DeleteObject(pen);
        pen = CreatePen(PS_SOLID, 1, RGB(64, 64, 64));
        oldP = SelectObject(hdc, pen);
        MoveTo(hdc, rc.right - 1, 0); LineTo(hdc, rc.right - 1, rc.bottom - 1);
        LineTo(hdc, 0, rc.bottom - 1);
        SelectObject(hdc, oldP); DeleteObject(pen);
        pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
        oldP = SelectObject(hdc, pen);
        MoveTo(hdc, 4, 4); LineTo(hdc, rc.right - 4, rc.bottom - 4);
        MoveTo(hdc, rc.right - 5, 4); LineTo(hdc, 3, rc.bottom - 4);
        SelectObject(hdc, oldP); DeleteObject(pen);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_LBUTTONDOWN:
        if (g_hTarget && IsWindow(g_hTarget) && !is_our_overlay(g_hTarget)) {
            PostMessage(g_hTarget, WM_CLOSE, 0, 0);
        }
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

long FAR PASCAL _export PreviewWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH br;
    POINT pt;
    LRESULT ret;
    switch (msg) {
    case WM_NCPAINT:
    case WM_NCACTIVATE:
        ret = DefWindowProc(hWnd, msg, wParam, lParam);
        if (!g_inNc) {
            g_inNc = 1;
            paint_win95_caption(hWnd);
            g_inNc = 0;
        }
        return ret;
    case WM_NCLBUTTONDOWN:
        pt.x = (int)(short)LOWORD(lParam);
        pt.y = (int)(short)HIWORD(lParam);
        if (hit_win95_close(hWnd, pt)) {
            ShowWindow(hWnd, SW_HIDE);
            return 0;
        }
        break;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        br = CreateSolidBrush(GetSysColor(COLOR_WINDOW));
        FillRect(hdc, &rc, br);
        DeleteObject(br);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
        TextOut(hdc, 12, 12, "Win95 Gradient Titlebar Preview", 31);
        TextOut(hdc, 12, 32, "- Click [x] top-right to close", 30);
        TextOut(hdc, 12, 50, "- Drag caption for live full-drag", 33);
        TextOut(hdc, 12, 68, "- Dithered shadow tracks behind", 31);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_CLOSE:
        ShowWindow(hWnd, SW_HIDE);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

/* Poll helper for smooth live full-contents drag (Alt+LeftDrag on any window) */
static void poll_full_drag(void) {
    int lbtn, alt;
    POINT pt;
    HWND hw, root;

    if (!g_fullDragOn) {
        g_dragAct = 0;
        return;
    }
    lbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) ? 1 : 0;
    alt  = (GetAsyncKeyState(VK_MENU)    & 0x8000) ? 1 : 0;
    GetCursorPos(&pt);

    if (!g_dragAct) {
        if (lbtn && alt) {
            hw = WindowFromPoint(pt);
            if (hw && !is_our_overlay(hw)) {
                root = hw;
                while (GetParent(root)) root = GetParent(root);
                if (!IsZoomed(root) && !IsIconic(root)) {
                    g_dragAct = 1;
                    g_dragHwnd = root;
                    g_dragStartPt = pt;
                    GetWindowRect(root, &g_dragStartRc);
                }
            }
        }
    } else {
        if (!lbtn || !IsWindow(g_dragHwnd)) {
            g_dragAct = 0;
            g_dragHwnd = NULL;
        } else {
            int nx = g_dragStartRc.left + (pt.x - g_dragStartPt.x);
            int ny = g_dragStartRc.top  + (pt.y - g_dragStartPt.y);
            int nw = g_dragStartRc.right - g_dragStartRc.left;
            int nh = g_dragStartRc.bottom - g_dragStartRc.top;
            MoveWindow(g_dragHwnd, nx, ny, nw, nh, TRUE);
            update_overlays();
        }
    }
}

static void paint_main(HWND hWnd) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH br;
    HFONT oldF;
    char buf[96];

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);
    br = CreateSolidBrush(GetSysColor(COLOR_BTNFACE));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    oldF = SelectObject(hdc, GetStockObject(ANSI_FIXED_FONT));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, GetSysColor(COLOR_BTNTEXT));

    TextOut(hdc, 12, 8, "WIN95UI NON-DESTRUCTIVE SHELL ENHANCER (USER.EXE untouched!)", 60);
    wsprintf(buf, "Theme: %s | Hook NC msgs: %lu",
             (LPSTR)g_themes[g_themeIdx].name, g_ncCount);
    TextOut(hdc, 12, 134, buf, lstrlen(buf));
    wsprintf(buf, "Shadow: %s  Close[x] Ovl: %s  Alt+Drag Full: %s",
             g_shadowOn   ? (LPSTR)"ON" : (LPSTR)"OFF",
             g_closeOvlOn ? (LPSTR)"ON" : (LPSTR)"OFF",
             g_fullDragOn ? (LPSTR)"ON" : (LPSTR)"OFF");
    TextOut(hdc, 12, 152, buf, lstrlen(buf));
    TextOut(hdc, 12, 170, "Tip: Hold ALT + Left-Drag any window for live full-drag.", 56);

    SelectObject(hdc, oldF);
    EndPaint(hWnd, &ps);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    int i;
    POINT pt;
    LRESULT ret;
    static const WORD ditherBits[8] = {
        0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA
    };

    switch (msg) {
    case WM_CREATE:
        g_hMain = hWnd;
        capture_orig_colors();

        g_hDitherBm = CreateBitmap(8, 8, 1, 1, ditherBits);
        g_hDitherBr = CreatePatternBrush(g_hDitherBm);

        for (i = 0; i < N_THEMES; i++) {
            CreateWindow("BUTTON", g_themes[i].name,
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                12 + (i % 3) * 144, 30 + (i / 3) * 28, 136, 24,
                hWnd, (HMENU)(ID_THEME0 + i), g_hInst, NULL);
        }

        g_hBtnShad = CreateWindow("BUTTON", "Shadow: ON",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            12, 94, 102, 24, hWnd, (HMENU)ID_SHADOW, g_hInst, NULL);
        g_hBtnClose = CreateWindow("BUTTON", "Close[x]: ON",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            120, 94, 106, 24, hWnd, (HMENU)ID_CLOSEOVL, g_hInst, NULL);
        g_hBtnDrag = CreateWindow("BUTTON", "FullDrag: ON",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            232, 94, 106, 24, hWnd, (HMENU)ID_FULLDRAG, g_hInst, NULL);
        CreateWindow("BUTTON", "Preview",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            344, 94, 68, 24, hWnd, (HMENU)ID_PREVIEW, g_hInst, NULL);
        CreateWindow("BUTTON", "Stock",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            418, 94, 56, 24, hWnd, (HMENU)ID_RESTORE, g_hInst, NULL);

        /* Non-destructive overlay windows */
        g_hShadR = CreateWindow("Win95ShadowClass", "",
            WS_POPUP, 0, 0, SHADOW_SZ, 100,
            NULL, NULL, g_hInst, NULL);
        g_hShadB = CreateWindow("Win95ShadowClass", "",
            WS_POPUP, 0, 0, 100, SHADOW_SZ,
            NULL, NULL, g_hInst, NULL);
        g_hCloseOvl = CreateWindow("Win95CloseClass", "",
            WS_POPUP, 0, 0, 16, 16,
            NULL, NULL, g_hInst, NULL);
        g_hPreview = CreateWindow("Win95PreviewClass", "Win95 Preview Window",
            WS_OVERLAPPEDWINDOW, 420, 260, 260, 140,
            NULL, NULL, g_hInst, NULL);

        g_lpfnHook = (HOOKPROC)MakeProcInstance((FARPROC)NcHookProc, g_hInst);
        if (g_lpfnHook) {
            g_hHook = SetWindowsHookEx(WH_CALLWNDPROC, g_lpfnHook,
                                       g_hInst, GetCurrentTask());
        }

        SetTimer(hWnd, TIMER_OVL, 120, NULL);
        SetTimer(hWnd, TIMER_DRAG, 25, NULL);
        return 0;

    case WM_NCPAINT:
    case WM_NCACTIVATE:
        ret = DefWindowProc(hWnd, msg, wParam, lParam);
        if (!g_inNc) {
            g_inNc = 1;
            paint_win95_caption(hWnd);
            g_inNc = 0;
        }
        return ret;

    case WM_NCLBUTTONDOWN:
        pt.x = (int)(short)LOWORD(lParam);
        pt.y = (int)(short)HIWORD(lParam);
        if (hit_win95_close(hWnd, pt)) {
            PostMessage(hWnd, WM_CLOSE, 0, 0);
            return 0;
        }
        break;

    case WM_TIMER:
        if (wParam == TIMER_OVL) {
            update_overlays();
        } else if (wParam == TIMER_DRAG) {
            poll_full_drag();
        }
        return 0;

    case WM_COMMAND:
        if (wParam >= ID_THEME0 && wParam < ID_THEME0 + N_THEMES) {
            apply_theme((int)(wParam - ID_THEME0));
        } else if (wParam == ID_SHADOW) {
            g_shadowOn = !g_shadowOn;
            SetWindowText(g_hBtnShad, g_shadowOn ? "Shadow: ON" : "Shadow: OFF");
            update_overlays();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_CLOSEOVL) {
            g_closeOvlOn = !g_closeOvlOn;
            SetWindowText(g_hBtnClose, g_closeOvlOn ? "Close[x]: ON" : "Close[x]: OFF");
            update_overlays();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_FULLDRAG) {
            g_fullDragOn = !g_fullDragOn;
            SetWindowText(g_hBtnDrag, g_fullDragOn ? "FullDrag: ON" : "FullDrag: OFF");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_PREVIEW) {
            if (g_hPreview) {
                ShowWindow(g_hPreview, SW_SHOW);
                InvalidateRect(g_hPreview, NULL, TRUE);
            }
        } else if (wParam == ID_RESTORE) {
            g_shadowOn = 0;
            g_closeOvlOn = 0;
            g_fullDragOn = 0;
            SetWindowText(g_hBtnShad,  "Shadow: OFF");
            SetWindowText(g_hBtnClose, "Close[x]: OFF");
            SetWindowText(g_hBtnDrag,  "FullDrag: OFF");
            hide_overlays();
            restore_orig_colors();
            InvalidateRect(hWnd, NULL, TRUE);
        }
        return 0;

    case WM_PAINT:
        paint_main(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, TIMER_OVL);
        KillTimer(hWnd, TIMER_DRAG);
        hide_overlays();
        if (g_hHook) {
            UnhookWindowsHookEx(g_hHook);
            g_hHook = NULL;
        }
        if (g_lpfnHook) {
            FreeProcInstance((FARPROC)g_lpfnHook);
            g_lpfnHook = NULL;
        }
        if (g_hShadR)    DestroyWindow(g_hShadR);
        if (g_hShadB)    DestroyWindow(g_hShadB);
        if (g_hCloseOvl) DestroyWindow(g_hCloseOvl);
        if (g_hPreview)  DestroyWindow(g_hPreview);
        if (g_hDitherBr) DeleteObject(g_hDitherBr);
        if (g_hDitherBm) DeleteObject(g_hDitherBm);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)lpCmd;
    g_hInst = hInst;
    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInst;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = "Win95UI92Class";
        if (!RegisterClass(&wc)) return 0;

        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = ShadowWndProc;
        wc.hIcon         = NULL;
        wc.hbrBackground = NULL;
        wc.lpszClassName = "Win95ShadowClass";
        if (!RegisterClass(&wc)) return 0;

        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = CloseOvlWndProc;
        wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
        wc.lpszClassName = "Win95CloseClass";
        if (!RegisterClass(&wc)) return 0;

        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = PreviewWndProc;
        wc.hbrBackground = GetStockObject(WHITE_BRUSH);
        wc.lpszClassName = "Win95PreviewClass";
        if (!RegisterClass(&wc)) return 0;
    }
    hWnd = CreateWindow("Win95UI92Class",
                        "WIN95UI - Shell Decorator & Theme Engine",
                        WS_OVERLAPPEDWINDOW,
                        120, 88, 500, 232,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
