#include <windows.h>
#include <dos.h>
#include <string.h>
#include <stdlib.h>

/*
 * SPOT92.EXE - Spotlight Quick Launcher for Windows 3.1 Future Edition
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Global hotkey: Ctrl+Space (edge-triggered GetAsyncKeyState timer).
 * Features:
 *   - Fuzzy search over C:\WINDOWS\*.EXE
 *   - Inline integer expression calculator (=expr or math expression)
 *   - http:// or https:// launches WEB92.EXE
 *   - ?query launches GEMINI92.EXE
 */

#define ID_EDIT        101
#define ID_LIST        102
#define ID_BTN_GO      103
#define ID_BTN_HIDE    104
#define ID_BTN_RESCAN  105
#define IDT_HOTKEY     1

#define MAX_EXES       180
#define MAX_RESULTS    40

#define KIND_EXE       1
#define KIND_CALC      2
#define KIND_WEB       3
#define KIND_GEMINI    4

typedef struct {
    int  kind;
    int  score;
    char label[64];
    char target[160];
} SPOT_RESULT;

static HINSTANCE   g_hInst;
static HWND        g_hWnd;
static HWND        g_hEdit;
static HWND        g_hList;
static HFONT       g_hFontTitle;
static HFONT       g_hFontUI;
static HFONT       g_hFontMono;
static WNDPROC     g_origEditProc;

static char        g_exes[MAX_EXES][14];
static int         g_nExes = 0;

static SPOT_RESULT g_res[MAX_RESULTS];
static int         g_nRes = 0;

static int         g_hotkey_down = 0;
static int         g_visible = 1;
static char        g_status[96];

/* Integer calculator state */
static const char *g_expr_p;
static int         g_expr_err;
static int         g_expr_ops;

static char to_lo(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static void str_copy(char *dst, const char *src, int max_len) {
    int i;
    if (max_len <= 0) return;
    for (i = 0; i < max_len - 1 && src[i]; i++) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

static int str_starts_i(const char *s, const char *pfx) {
    int i;
    for (i = 0; pfx[i]; i++) {
        if (to_lo(s[i]) != to_lo(pfx[i])) return 0;
    }
    return 1;
}

static void scan_windows_exes(void) {
    struct find_t ff;
    int rc;
    int i;
    int j;
    char tmp[14];

    g_nExes = 0;
    rc = _dos_findfirst("C:\\WINDOWS\\*.EXE", _A_NORMAL | _A_RDONLY | _A_ARCH, &ff);
    while (rc == 0 && g_nExes < MAX_EXES) {
        str_copy(g_exes[g_nExes], ff.name, 14);
        g_nExes++;
        rc = _dos_findnext(&ff);
    }

    for (i = 0; i < g_nExes - 1; i++) {
        for (j = i + 1; j < g_nExes; j++) {
            if (lstrcmpi((LPSTR)g_exes[i], (LPSTR)g_exes[j]) > 0) {
                str_copy(tmp, g_exes[i], 14);
                str_copy(g_exes[i], g_exes[j], 14);
                str_copy(g_exes[j], tmp, 14);
            }
        }
    }
}

static int fuzzy_score(const char *query, const char *name) {
    int qi;
    int ni;
    int score;
    int streak;
    char qc;
    char nc;

    if (!query[0]) return 10;

    qi = 0;
    ni = 0;
    score = 0;
    streak = 0;

    while (query[qi] && name[ni]) {
        qc = to_lo(query[qi]);
        nc = to_lo(name[ni]);
        if (qc == nc) {
            score += 10;
            if (ni == 0) score += 20;
            else if (name[ni - 1] == '.' || name[ni - 1] == '_') score += 12;
            score += streak * 5;
            streak++;
            qi++;
        } else {
            streak = 0;
        }
        ni++;
    }

    if (query[qi] != '\0') return -1;

    if (str_starts_i(name, query)) score += 35;
    score -= ni / 4;
    if (score < 1) score = 1;
    return score;
}

static long parse_expr(void);

static void skip_ws(void) {
    while (*g_expr_p == ' ' || *g_expr_p == '\t') g_expr_p++;
}

static long parse_factor(void) {
    long val;
    int neg;
    int has_digit;

    skip_ws();
    if (g_expr_err) return 0;

    neg = 0;
    if (*g_expr_p == '-') {
        neg = 1;
        g_expr_p++;
        skip_ws();
    } else if (*g_expr_p == '+') {
        g_expr_p++;
        skip_ws();
    }

    if (*g_expr_p == '(') {
        g_expr_p++;
        g_expr_ops++;
        val = parse_expr();
        skip_ws();
        if (*g_expr_p != ')') {
            g_expr_err = 1;
            return 0;
        }
        g_expr_p++;
    } else {
        val = 0;
        has_digit = 0;
        if (g_expr_p[0] == '0' && (g_expr_p[1] == 'x' || g_expr_p[1] == 'X')) {
            g_expr_p += 2;
            while ((*g_expr_p >= '0' && *g_expr_p <= '9') ||
                   (*g_expr_p >= 'a' && *g_expr_p <= 'f') ||
                   (*g_expr_p >= 'A' && *g_expr_p <= 'F')) {
                char ch;
                ch = *g_expr_p++;
                has_digit = 1;
                if (ch >= '0' && ch <= '9') val = val * 16L + (long)(ch - '0');
                else if (ch >= 'a' && ch <= 'f') val = val * 16L + (long)(ch - 'a' + 10);
                else val = val * 16L + (long)(ch - 'A' + 10);
            }
        } else {
            while (*g_expr_p >= '0' && *g_expr_p <= '9') {
                has_digit = 1;
                val = val * 10L + (long)(*g_expr_p - '0');
                g_expr_p++;
            }
        }
        if (!has_digit) {
            g_expr_err = 1;
            return 0;
        }
    }

    return neg ? -val : val;
}

static long parse_term(void) {
    long lhs;
    long rhs;
    char op;

    lhs = parse_factor();
    while (!g_expr_err) {
        skip_ws();
        op = *g_expr_p;
        if (op != '*' && op != '/' && op != '%') break;
        g_expr_p++;
        g_expr_ops++;
        rhs = parse_factor();
        if (g_expr_err) return 0;
        if (op == '*') {
            lhs = lhs * rhs;
        } else if (op == '/') {
            if (rhs == 0L) { g_expr_err = 2; return 0; }
            lhs = lhs / rhs;
        } else {
            if (rhs == 0L) { g_expr_err = 2; return 0; }
            lhs = lhs % rhs;
        }
    }
    return lhs;
}

static long parse_expr(void) {
    long lhs;
    long rhs;
    char op;

    lhs = parse_term();
    while (!g_expr_err) {
        skip_ws();
        op = *g_expr_p;
        if (op != '+' && op != '-') break;
        g_expr_p++;
        g_expr_ops++;
        rhs = parse_term();
        if (g_expr_err) return 0;
        if (op == '+') lhs = lhs + rhs;
        else lhs = lhs - rhs;
    }
    return lhs;
}

static int try_calc(const char *query, long *out_val, int *out_div0) {
    int explicit_eq;
    long v;

    explicit_eq = 0;
    g_expr_p = query;
    skip_ws();
    if (*g_expr_p == '=') {
        explicit_eq = 1;
        g_expr_p++;
    }
    if (!*g_expr_p) return 0;

    g_expr_err = 0;
    g_expr_ops = 0;
    v = parse_expr();
    skip_ws();
    if (g_expr_err == 2) {
        *out_div0 = 1;
        *out_val = 0;
        return 1;
    }
    if (g_expr_err || *g_expr_p != '\0') return 0;
    if (!explicit_eq && g_expr_ops == 0) return 0;
    *out_div0 = 0;
    *out_val = v;
    return 1;
}

static void add_result(int kind, int score, const char *label, const char *target) {
    if (g_nRes >= MAX_RESULTS) return;
    g_res[g_nRes].kind = kind;
    g_res[g_nRes].score = score;
    str_copy(g_res[g_nRes].label, label, 64);
    str_copy(g_res[g_nRes].target, target, 160);
    g_nRes++;
}

static void sort_results(void) {
    int i;
    int j;
    SPOT_RESULT tmp;

    for (i = 0; i < g_nRes - 1; i++) {
        for (j = i + 1; j < g_nRes; j++) {
            if (g_res[j].score > g_res[i].score) {
                tmp = g_res[i];
                g_res[i] = g_res[j];
                g_res[j] = tmp;
            }
        }
    }
}

static void rebuild_results(void) {
    char query[160];
    char lbl[64];
    char cmd[160];
    long cval;
    int div0;
    int i;
    int sc;

    GetWindowText(g_hEdit, query, sizeof(query));
    g_nRes = 0;

    if (query[0] == '?') {
        const char *q;
        q = query + 1;
        while (*q == ' ') q++;
        wsprintf(lbl, "[AI] Ask Gemini: %s", (LPSTR)q);
        wsprintf(cmd, "C:\\WINDOWS\\GEMINI92.EXE %s", (LPSTR)q);
        add_result(KIND_GEMINI, 1000, lbl, cmd);
    } else if (str_starts_i(query, "http://") || str_starts_i(query, "https://")) {
        wsprintf(lbl, "[WEB] Open in WEB92: %s", (LPSTR)query);
        wsprintf(cmd, "C:\\WINDOWS\\WEB92.EXE %s", (LPSTR)query);
        add_result(KIND_WEB, 1000, lbl, cmd);
    }

    if (try_calc(query, &cval, &div0)) {
        if (div0) {
            add_result(KIND_CALC, 999, "[CALC] Error: divide by zero", "");
        } else {
            wsprintf(lbl, "[CALC] = %ld  (Enter to copy)", cval);
            wsprintf(cmd, "%ld", cval);
            add_result(KIND_CALC, 999, lbl, cmd);
        }
    }

    if (query[0] != '?' && !str_starts_i(query, "http://") && !str_starts_i(query, "https://")) {
        for (i = 0; i < g_nExes; i++) {
            sc = fuzzy_score(query, g_exes[i]);
            if (sc > 0) {
                wsprintf(lbl, "[EXE] %s", (LPSTR)g_exes[i]);
                wsprintf(cmd, "C:\\WINDOWS\\%s", (LPSTR)g_exes[i]);
                add_result(KIND_EXE, sc, lbl, cmd);
            }
        }
    }

    sort_results();

    SendMessage(g_hList, WM_SETREDRAW, FALSE, 0L);
    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    for (i = 0; i < g_nRes; i++) {
        SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)g_res[i].label);
    }
    if (g_nRes > 0) {
        SendMessage(g_hList, LB_SETCURSEL, 0, 0L);
    }
    SendMessage(g_hList, WM_SETREDRAW, TRUE, 0L);
    InvalidateRect(g_hList, NULL, TRUE);

    wsprintf(g_status, "%d matches | %d EXEs indexed | Ctrl+Space toggle | =calc | ?ai | http://", g_nRes, g_nExes);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void copy_text_to_clip(const char *txt) {
    HGLOBAL hg;
    LPSTR lp;
    int len;

    len = lstrlen((LPSTR)txt) + 1;
    hg = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, (DWORD)len);
    if (!hg) return;
    lp = (LPSTR)GlobalLock(hg);
    if (!lp) {
        GlobalFree(hg);
        return;
    }
    lstrcpy(lp, (LPSTR)txt);
    GlobalUnlock(hg);
    if (OpenClipboard(g_hWnd)) {
        EmptyClipboard();
        SetClipboardData(CF_TEXT, hg);
        CloseClipboard();
    } else {
        GlobalFree(hg);
    }
}

static void hide_spotlight(void) {
    g_visible = 0;
    ShowWindow(g_hWnd, SW_HIDE);
}

static void show_spotlight(void) {
    g_visible = 1;
    ShowWindow(g_hWnd, SW_SHOW);
    SetWindowPos(g_hWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetActiveWindow(g_hWnd);
    SetFocus(g_hEdit);
    SendMessage(g_hEdit, EM_SETSEL, 0, MAKELONG(0, -1));
}

static void execute_selected(void) {
    int sel;
    UINT rc;

    sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
    if (sel < 0 || sel >= g_nRes) return;

    if (g_res[sel].kind == KIND_CALC) {
        if (g_res[sel].target[0]) {
            copy_text_to_clip(g_res[sel].target);
            wsprintf(g_status, "Copied %s to clipboard", (LPSTR)g_res[sel].target);
            InvalidateRect(g_hWnd, NULL, FALSE);
        }
        return;
    }

    rc = WinExec((LPSTR)g_res[sel].target, SW_SHOWNORMAL);
    if (rc < 32) {
        wsprintf(g_status, "Launch failed (rc=%u): %s", rc, (LPSTR)g_res[sel].target);
        InvalidateRect(g_hWnd, NULL, FALSE);
    } else {
        wsprintf(g_status, "Launched: %s", (LPSTR)g_res[sel].target);
        hide_spotlight();
    }
}

static void draw_bevel(HDC hdc, int x, int y, int w, int h, int sunken) {
    HPEN hi;
    HPEN lo;
    HPEN old;

    hi = CreatePen(PS_SOLID, 1, sunken ? RGB(90, 96, 108) : RGB(240, 244, 248));
    lo = CreatePen(PS_SOLID, 1, sunken ? RGB(240, 244, 248) : RGB(90, 96, 108));
    old = (HPEN)SelectObject(hdc, hi);
    MoveTo(hdc, x, y + h - 1);
    LineTo(hdc, x, y);
    LineTo(hdc, x + w - 1, y);
    SelectObject(hdc, lo);
    MoveTo(hdc, x + w - 1, y);
    LineTo(hdc, x + w - 1, y + h - 1);
    LineTo(hdc, x, y + h - 1);
    SelectObject(hdc, old);
    DeleteObject(hi);
    DeleteObject(lo);
}

LRESULT CALLBACK EditSubProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    int sel;
    int cnt;

    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            execute_selected();
            return 0L;
        } else if (wParam == VK_ESCAPE) {
            hide_spotlight();
            return 0L;
        } else if (wParam == VK_DOWN) {
            cnt = (int)SendMessage(g_hList, LB_GETCOUNT, 0, 0L);
            sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
            if (cnt > 0 && sel < cnt - 1) {
                SendMessage(g_hList, LB_SETCURSEL, sel + 1, 0L);
            }
            return 0L;
        } else if (wParam == VK_UP) {
            sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
            if (sel > 0) {
                SendMessage(g_hList, LB_SETCURSEL, sel - 1, 0L);
            }
            return 0L;
        }
    } else if (msg == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE)) {
        return 0L;
    }

    return CallWindowProc((FARPROC)g_origEditProc, hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH br;
    int ctrl;
    int space;
    int down;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hFontTitle = CreateFont(-16, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontUI = CreateFont(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        g_hEdit = CreateWindow("EDIT", "",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                               14, 48, 398, 28, hwnd, (HMENU)ID_EDIT, g_hInst, NULL);
        SendMessage(g_hEdit, WM_SETFONT, (WPARAM)g_hFontTitle, TRUE);
        g_origEditProc = (WNDPROC)SetWindowLong(g_hEdit, GWL_WNDPROC, (LONG)EditSubProc);

        CreateWindow("BUTTON", "Go", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     418, 48, 44, 28, hwnd, (HMENU)ID_BTN_GO, g_hInst, NULL);
        CreateWindow("BUTTON", "Hide", WS_CHILD | WS_VISIBLE,
                     466, 48, 46, 28, hwnd, (HMENU)ID_BTN_HIDE, g_hInst, NULL);

        g_hList = CreateWindow("LISTBOX", "",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                               14, 86, 498, 198, hwnd, (HMENU)ID_LIST, g_hInst, NULL);
        SendMessage(g_hList, WM_SETFONT, (WPARAM)g_hFontMono, TRUE);

        CreateWindow("BUTTON", "Rescan", WS_CHILD | WS_VISIBLE,
                     450, 10, 62, 24, hwnd, (HMENU)ID_BTN_RESCAN, g_hInst, NULL);

        scan_windows_exes();
        rebuild_results();
        SetTimer(hwnd, IDT_HOTKEY, 60, NULL);
        SetFocus(g_hEdit);
        return 0L;

    case WM_TIMER:
        if (wParam == IDT_HOTKEY) {
            ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) ? 1 : 0;
            space = (GetAsyncKeyState(VK_SPACE) & 0x8000) ? 1 : 0;
            down = (ctrl && space);
            if (down && !g_hotkey_down) {
                g_hotkey_down = 1;
                if (g_visible) hide_spotlight();
                else show_spotlight();
            } else if (!down) {
                g_hotkey_down = 0;
            }
        }
        return 0L;

    case WM_COMMAND:
        switch (wParam) {
        case ID_EDIT:
            if (HIWORD(lParam) == EN_CHANGE) {
                rebuild_results();
            }
            break;
        case ID_LIST:
            if (HIWORD(lParam) == LBN_DBLCLK) {
                execute_selected();
            }
            break;
        case ID_BTN_GO:
            execute_selected();
            break;
        case ID_BTN_HIDE:
            hide_spotlight();
            break;
        case ID_BTN_RESCAN:
            scan_windows_exes();
            rebuild_results();
            SetFocus(g_hEdit);
            break;
        }
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);

        br = CreateSolidBrush(RGB(212, 218, 226));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        /* Top header strip */
        SetRect(&rc, 0, 0, rc.right, 40);
        br = CreateSolidBrush(RGB(0, 84, 124));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        SelectObject(hdc, g_hFontTitle);
        TextOut(hdc, 14, 11, "SPOT92 Spotlight", 16);

        SelectObject(hdc, g_hFontUI);
        SetTextColor(hdc, RGB(180, 226, 245));
        TextOut(hdc, 168, 13, "Apps  |  =Calc  |  ?Gemini  |  http://", 38);

        /* Status bar */
        GetClientRect(hwnd, &rc);
        draw_bevel(hdc, 12, rc.bottom - 26, rc.right - 24, 20, 1);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(32, 40, 56));
        SelectObject(hdc, g_hFontUI);
        TextOut(hdc, 18, rc.bottom - 23, g_status, lstrlen((LPSTR)g_status));

        draw_bevel(hdc, 1, 1, rc.right - 2, rc.bottom - 2, 0);
        EndPaint(hwnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hwnd, IDT_HOTKEY);
        if (g_origEditProc && g_hEdit) {
            SetWindowLong(g_hEdit, GWL_WNDPROC, (LONG)g_origEditProc);
        }
        if (g_hFontTitle) DeleteObject(g_hFontTitle);
        if (g_hFontUI) DeleteObject(g_hFontUI);
        PostQuitMessage(0);
        return 0L;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hwnd;
    int sx;
    int sy;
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
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Spot92Class";

    if (!RegisterClass(&wc)) return 0;

    sx = GetSystemMetrics(SM_CXSCREEN);
    sy = GetSystemMetrics(SM_CYSCREEN);
    w = 532;
    h = 342;

    hwnd = CreateWindowEx(WS_EX_TOPMOST, "Spot92Class",
                          "SPOT92 - Quick Launcher (Ctrl+Space)",
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                          (sx - w) / 2, (sy - h) / 3, w, h,
                          NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);
    SetFocus(g_hEdit);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
