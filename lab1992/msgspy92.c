#include <windows.h>
#include <stdio.h>
#include <string.h>

/* MSGSPY92.EXE - Live Win16 WH_CALLWNDPROC Message Spy */

#define MAX_LOG      64
#define VISIBLE_ROWS 14
#define ROW_H        16
#define TOP_Y        56

#define ID_PAUSE     201
#define ID_CLEAR     202
#define ID_SKIPTMR   203
#define ID_TEST      204
#define ID_TIMER_UI  1

/* Exact Win16 3.1 SendMessage stack frame layout passed in WH_CALLWNDPROC lParam */
typedef struct tagCWP16 {
    LPARAM lParam;
    WPARAM wParam;
    UINT   message;
    HWND   hwnd;
} CWP16, FAR *LPCWP16;

typedef struct tagSPYREC {
    DWORD  seq;
    HWND   hwnd;
    UINT   msg;
    WPARAM wParam;
    LPARAM lParam;
} SPYREC;

static HINSTANCE g_hInst = NULL;
static HWND g_hWnd = NULL;
static HWND g_hPause = NULL;
static HWND g_hSkipTmr = NULL;
static HHOOK g_hHook = NULL;
static HOOKPROC g_lpfnHook = NULL;

static SPYREC g_log[MAX_LOG];
static int g_head = 0;
static int g_count = 0;
static DWORD g_seq = 0;
static int g_inHook = 0;
static int g_paused = 0;
static int g_skipTimer = 0;
static int g_dirty = 0;

static const char *msg_name(UINT m) {
    switch (m) {
    case WM_NULL:           return "WM_NULL";
    case WM_CREATE:         return "WM_CREATE";
    case WM_DESTROY:        return "WM_DESTROY";
    case WM_MOVE:           return "WM_MOVE";
    case WM_SIZE:           return "WM_SIZE";
    case WM_ACTIVATE:       return "WM_ACTIVATE";
    case WM_SETFOCUS:       return "WM_SETFOCUS";
    case WM_KILLFOCUS:      return "WM_KILLFOCUS";
    case WM_ENABLE:         return "WM_ENABLE";
    case WM_SETTEXT:        return "WM_SETTEXT";
    case WM_GETTEXT:        return "WM_GETTEXT";
    case WM_PAINT:          return "WM_PAINT";
    case WM_CLOSE:          return "WM_CLOSE";
    case WM_ERASEBKGND:     return "WM_ERASEBKGND";
    case WM_SYSCOLORCHANGE: return "WM_SYSCOLCHG";
    case WM_SHOWWINDOW:     return "WM_SHOWWINDOW";
    case WM_ACTIVATEAPP:    return "WM_ACTIVATEAPP";
    case WM_SETCURSOR:      return "WM_SETCURSOR";
    case WM_MOUSEACTIVATE:  return "WM_MOUSEACT";
    case WM_GETMINMAXINFO:  return "WM_GETMINMAX";
    case WM_NCHITTEST:      return "WM_NCHITTEST";
    case WM_NCPAINT:        return "WM_NCPAINT";
    case WM_NCACTIVATE:     return "WM_NCACTIVATE";
    case WM_NCMOUSEMOVE:    return "WM_NCMOUSEMOV";
    case WM_KEYDOWN:        return "WM_KEYDOWN";
    case WM_KEYUP:          return "WM_KEYUP";
    case WM_CHAR:           return "WM_CHAR";
    case WM_SYSKEYDOWN:     return "WM_SYSKEYDOWN";
    case WM_SYSCOMMAND:     return "WM_SYSCOMMAND";
    case WM_INITMENU:       return "WM_INITMENU";
    case WM_COMMAND:        return "WM_COMMAND";
    case WM_TIMER:          return "WM_TIMER";
    case WM_HSCROLL:        return "WM_HSCROLL";
    case WM_VSCROLL:        return "WM_VSCROLL";
    case WM_MOUSEMOVE:      return "WM_MOUSEMOVE";
    case WM_LBUTTONDOWN:    return "WM_LBTNDOWN";
    case WM_LBUTTONUP:      return "WM_LBTNUP";
    case WM_RBUTTONDOWN:    return "WM_RBTNDOWN";
    case WM_RBUTTONUP:      return "WM_RBTNUP";
    case WM_CTLCOLOR:       return "WM_CTLCOLOR";
    case WM_PARENTNOTIFY:   return "WM_PARENTNTFY";
    case BM_SETSTATE:       return "BM_SETSTATE";
    case BM_GETSTATE:       return "BM_GETSTATE";
    }
    return NULL;
}

LRESULT CALLBACK _export SpyHookProc(int code, WPARAM wParam, LPARAM lParam) {
    LPCWP16 cwp;
    SPYREC *rec;

    if (code >= 0 && lParam && !g_inHook && !g_paused) {
        g_inHook = 1;
        cwp = (LPCWP16)lParam;
        if (!(g_skipTimer && cwp->message == WM_TIMER)) {
            if (cwp->message != WM_NCHITTEST && cwp->message != WM_SETCURSOR) {
                rec = &g_log[g_head];
                g_seq++;
                rec->seq = g_seq;
                rec->hwnd = cwp->hwnd;
                rec->msg = cwp->message;
                rec->wParam = cwp->wParam;
                rec->lParam = cwp->lParam;
                g_head = (g_head + 1) % MAX_LOG;
                if (g_count < MAX_LOG) g_count++;
                g_dirty = 1;
            }
        }
        g_inHook = 0;
    }
    return CallNextHookEx(g_hHook, code, wParam, lParam);
}

static void paint_spy(HWND hWnd) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    HBRUSH br;
    HFONT hFont, oldF;
    HPEN pen, oldP;
    char buf[96];
    const char *nm;
    char nbuf[16];
    int i, idx, rows, start, y;

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);

    /* Top control bar background */
    br = CreateSolidBrush(RGB(192, 192, 192));
    rc.bottom = TOP_Y;
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    /* Dark log console area */
    GetClientRect(hWnd, &rc);
    rc.top = TOP_Y;
    br = CreateSolidBrush(RGB(0, 24, 32));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    /* Header line */
    hFont = GetStockObject(ANSI_FIXED_FONT);
    oldF = SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));
    wsprintf(buf, "WH_CALLWNDPROC: %s  Total=%lu  Hook=%04X",
             g_paused ? (LPSTR)"PAUSED" : (LPSTR)"LIVE  ",
             g_seq, LOWORD(g_hHook));
    TextOut(hdc, 8, 36, buf, lstrlen(buf));

    pen = CreatePen(PS_SOLID, 1, RGB(0, 128, 128));
    oldP = SelectObject(hdc, pen);
    MoveTo(hdc, 0, TOP_Y);
    LineTo(hdc, rc.right, TOP_Y);
    SelectObject(hdc, oldP);
    DeleteObject(pen);

    SetTextColor(hdc, RGB(128, 255, 255));
    TextOut(hdc, 8, TOP_Y + 4,
            "SEQ   HWND  MESSAGE        WPARAM  LPARAM", 41);

    rows = (rc.bottom - TOP_Y - 24) / ROW_H;
    if (rows < 1) rows = 1;
    if (rows > MAX_LOG) rows = MAX_LOG;
    if (rows > g_count) rows = g_count;

    start = (g_head - rows + MAX_LOG) % MAX_LOG;
    y = TOP_Y + 22;

    for (i = 0; i < rows; i++) {
        idx = (start + i) % MAX_LOG;
        nm = msg_name(g_log[idx].msg);
        if (!nm) {
            wsprintf(nbuf, "WM_%04X", g_log[idx].msg);
            nm = nbuf;
        }
        wsprintf(buf, "%04lu  %04X  %-13s  %04X    %08lX",
                 g_log[idx].seq % 10000L,
                 g_log[idx].hwnd,
                 (LPSTR)nm,
                 g_log[idx].wParam,
                 (DWORD)g_log[idx].lParam);

        if (g_log[idx].msg == WM_COMMAND || g_log[idx].msg == WM_LBUTTONDOWN)
            SetTextColor(hdc, RGB(255, 255, 64));
        else if (g_log[idx].msg == WM_KEYDOWN || g_log[idx].msg == WM_CHAR)
            SetTextColor(hdc, RGB(255, 160, 64));
        else if (g_log[idx].msg == WM_PAINT)
            SetTextColor(hdc, RGB(64, 255, 128));
        else
            SetTextColor(hdc, RGB(192, 240, 192));

        TextOut(hdc, 8, y, buf, lstrlen(buf));
        y += ROW_H;
    }

    SelectObject(hdc, oldF);
    EndPaint(hWnd, &ps);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    RECT rc;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hPause = CreateWindow("BUTTON", "Pause",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8, 6, 72, 24, hWnd, (HMENU)ID_PAUSE, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            86, 6, 64, 24, hWnd, (HMENU)ID_CLEAR, g_hInst, NULL);
        g_hSkipTmr = CreateWindow("BUTTON", "Skip Timer",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            156, 6, 92, 24, hWnd, (HMENU)ID_SKIPTMR, g_hInst, NULL);
        CreateWindow("BUTTON", "Send Test",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            254, 6, 84, 24, hWnd, (HMENU)ID_TEST, g_hInst, NULL);

        g_lpfnHook = (HOOKPROC)MakeProcInstance((FARPROC)SpyHookProc, g_hInst);
        if (g_lpfnHook) {
            g_hHook = SetWindowsHookEx(WH_CALLWNDPROC, g_lpfnHook,
                                       g_hInst, GetCurrentTask());
        }
        SetTimer(hWnd, ID_TIMER_UI, 250, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_PAUSE) {
            g_paused = !g_paused;
            SetWindowText(g_hPause, g_paused ? "Resume" : "Pause");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_CLEAR) {
            g_head = 0;
            g_count = 0;
            g_dirty = 0;
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_SKIPTMR) {
            g_skipTimer = !g_skipTimer;
            SetWindowText(g_hSkipTmr, g_skipTimer ? "Show Timer" : "Skip Timer");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_TEST) {
            SendMessage(hWnd, WM_NULL, 0x1992, 0x3100CAFEL);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_TIMER:
        if (g_dirty) {
            g_dirty = 0;
            GetClientRect(hWnd, &rc);
            InvalidateRect(hWnd, &rc, FALSE);
        }
        return 0;

    case WM_KEYDOWN:
    case WM_LBUTTONDOWN:
        SetFocus(hWnd);
        return 0;

    case WM_PAINT:
        paint_spy(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER_UI);
        if (g_hHook) {
            UnhookWindowsHookEx(g_hHook);
            g_hHook = NULL;
        }
        if (g_lpfnHook) {
            FreeProcInstance((FARPROC)g_lpfnHook);
            g_lpfnHook = NULL;
        }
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
    wc.lpszClassName = "MsgSpy92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("MsgSpy92Class", "MSGSPY92 - WH_CALLWNDPROC Spy",
        WS_OVERLAPPEDWINDOW, 60, 120, 412, 320, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
