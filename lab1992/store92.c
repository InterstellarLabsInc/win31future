#include <windows.h>
#include <string.h>
#include "net92.h"

/* STORE92.EXE - Dreamware App Store (NE2000 HTTP/1.0 Build & Launch) */

#define ID_INST_BASE  700
#define ID_EDIT_NAME  720
#define ID_EDIT_SPEC  721
#define ID_BTN_CUSTOM 722
#define ID_BTN_PING   723

#define APP_COUNT     6

typedef struct tagSTOREAPP {
    char title[24];
    char exe[10];
    char subtitle[40];
    char spec[140];
    COLORREF accent;
    int icon_kind;
    int installed;
} STOREAPP;

static HINSTANCE g_hInst;
static HWND g_hWnd;
static HWND g_hNameEdit;
static HWND g_hSpecEdit;
static HWND g_hBtnInst[APP_COUNT];
static HWND g_hBtnCustom;
static HWND g_hBtnPing;

static const unsigned char g_srv_ip[4] = { 10, 0, 2, 2 };
static char g_rx[2048];
static int g_waiting = 0;
static int g_online = 0;
static int g_net_ready = 0;
static char g_status[96] = "Ready. HTTP 10.0.2.2:8080 (NE2000 SLiRP).";

static STOREAPP g_apps[APP_COUNT] = {
    {
        "Snake Pro",
        "SNAKEPRO",
        "Neon arcade snake + score",
        "classic neon snake arcade game with arrow keys, growing tail, food, score display, game over and restart button",
        RGB(0, 160, 0),
        0,
        0
    },
    {
        "Unit Converter",
        "UNITCONV",
        "Length, weight, temp calc",
        "unit converter utility with edit box and buttons converting km to miles, kg to lbs, and celsius to fahrenheit with clear result readout",
        RGB(0, 128, 128),
        1,
        0
    },
    {
        "Retro Stopwatch",
        "STOPW92",
        "Timer with Start/Stop/Lap",
        "digital retro stopwatch with large LED-style timer readout, Start, Stop, Lap, and Reset buttons plus lap list",
        RGB(0, 0, 160),
        2,
        0
    },
    {
        "Dice Roller",
        "DICEROLL",
        "D6/D12/D20 colorful rolls",
        "colorful dice roller game with buttons for D6, D12, and D20, drawn die face, big roll number, and recent roll history",
        RGB(180, 0, 0),
        3,
        0
    },
    {
        "Color Picker",
        "COLPICK",
        "RGB bars + hex swatch",
        "interactive RGB color picker with R G B adjustment buttons or scrollbars, big live color swatch rectangle, and hex RGB readout",
        RGB(160, 0, 160),
        4,
        0
    },
    {
        "ASCII Art Pad",
        "ASCIIPAD",
        "Draw retro text canvases",
        "retro ASCII art drawing pad with clickable character grid, brush buttons for hash star plus dot and erase, and clear button",
        RGB(160, 120, 0),
        5,
        0
    }
};

static void sanitize_exe_local(const char *src, char *dst, int max_chars) {
    int i;
    int j;
    char ch;
    j = 0;
    for (i = 0; src[i] != 0 && j < max_chars; i++) {
        ch = src[i];
        if (ch == '.') {
            break;
        }
        if (ch >= 'a' && ch <= 'z') {
            ch = (char)(ch - 'a' + 'A');
        }
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_') {
            dst[j++] = ch;
        }
    }
    if (j == 0) {
        lstrcpy(dst, "MYAPP92");
    } else {
        dst[j] = 0;
    }
}

static void set_buttons_enabled(BOOL en) {
    int i;
    for (i = 0; i < APP_COUNT; i++) {
        if (g_hBtnInst[i]) {
            EnableWindow(g_hBtnInst[i], en);
        }
    }
    if (g_hBtnCustom) {
        EnableWindow(g_hBtnCustom, en);
    }
    if (g_hBtnPing) {
        EnableWindow(g_hBtnPing, en);
    }
}

static void trim_crlf(char *raw) {
    int len;
    len = lstrlen(raw);
    while (len > 0 && (raw[len - 1] == '\r' || raw[len - 1] == '\n' || raw[len - 1] == ' ')) {
        raw[--len] = 0;
    }
}

static void handle_store_reply(char *raw, int app_idx) {
    char path[96];
    char snippet[72];
    char *p1;
    char *p2;
    int plen;
    UINT rc;

    trim_crlf(raw);

    if (strncmp(raw, "PONG|", 5) == 0 || strncmp(raw, "READY|", 6) == 0) {
        g_online = 1;
        lstrcpy(g_status, "HTTP 10.0.2.2:8080 ONLINE - Store ready!");
    } else if (strncmp(raw, "BUILT|", 6) == 0) {
        g_online = 1;
        p1 = raw + 6;
        p2 = strchr(p1, '|');
        if (p2) {
            plen = (int)(p2 - p1);
        } else {
            plen = lstrlen(p1);
        }
        if (plen > (int)sizeof(path) - 1) {
            plen = (int)sizeof(path) - 1;
        }
        strncpy(path, p1, plen);
        path[plen] = 0;
        if (app_idx >= 0 && app_idx < APP_COUNT) {
            g_apps[app_idx].installed = 1;
        }
        rc = WinExec(path, SW_SHOW);
        if (rc >= 32) {
            wsprintf(g_status, "Installed & launched %s!", (LPSTR)path);
        } else {
            wsprintf(g_status, "Built %s (WinExec=%u)", (LPSTR)path, rc);
        }
    } else if (strncmp(raw, "ERR|", 4) == 0) {
        lstrcpyn(snippet, raw + 4, sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        wsprintf(g_status, "Server error: %s", (LPSTR)snippet);
    } else if (lstrlen(raw) > 0) {
        lstrcpyn(snippet, raw, sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        wsprintf(g_status, "Reply: %s", (LPSTR)snippet);
    } else {
        lstrcpy(g_status, "Empty HTTP response from 10.0.2.2:8080");
    }
}

static void do_http_ping(void) {
    int n;
    int http_st;
    char snippet[64];
    HCURSOR old_cur;

    g_waiting = 1;
    lstrcpy(g_status, "Pinging http://10.0.2.2:8080/ping ...");
    set_buttons_enabled(FALSE);
    InvalidateRect(g_hWnd, NULL, FALSE);
    UpdateWindow(g_hWnd);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    n = net92_http_req("GET", g_srv_ip, NET92_DEFAULT_PORT,
                       "10.0.2.2:8080", "/ping", NULL,
                       g_rx, sizeof(g_rx), &http_st);
    SetCursor(old_cur);

    g_waiting = 0;
    set_buttons_enabled(TRUE);
    if (n >= 0) {
        g_net_ready = 1;
        handle_store_reply(g_rx, -1);
    } else {
        g_online = 0;
        lstrcpyn(snippet, net92_last_err(), sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        wsprintf(g_status, "HTTP error: %s", (LPSTR)snippet);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void do_http_store(int app_idx, const char *exe_name, const char *spec) {
    int n;
    int http_st;
    char body[260];
    char snippet[64];
    HCURSOR old_cur;

    wsprintf(body, "%s|%s", (LPSTR)exe_name, (LPSTR)spec);
    g_waiting = 1;
    wsprintf(g_status, "Building %s.EXE via HTTP POST /store...", (LPSTR)exe_name);
    set_buttons_enabled(FALSE);
    InvalidateRect(g_hWnd, NULL, FALSE);
    UpdateWindow(g_hWnd);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    n = net92_http_req("POST", g_srv_ip, NET92_DEFAULT_PORT,
                       "10.0.2.2:8080", "/store", body,
                       g_rx, sizeof(g_rx), &http_st);
    SetCursor(old_cur);

    g_waiting = 0;
    set_buttons_enabled(TRUE);
    if (n >= 0) {
        g_net_ready = 1;
        handle_store_reply(g_rx, app_idx);
    } else {
        g_online = 0;
        lstrcpyn(snippet, net92_last_err(), sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        wsprintf(g_status, "HTTP error: %s", (LPSTR)snippet);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void draw_bevel(HDC hdc, int l, int t, int r, int b, BOOL sunken) {
    HPEN hi;
    HPEN sh;
    HPEN oldp;
    HBRUSH br;
    RECT rc;

    rc.left = l;
    rc.top = t;
    rc.right = r;
    rc.bottom = b;
    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    hi = CreatePen(PS_SOLID, 1, sunken ? RGB(128, 128, 128) : RGB(255, 255, 255));
    sh = CreatePen(PS_SOLID, 1, sunken ? RGB(255, 255, 255) : RGB(128, 128, 128));
    oldp = SelectObject(hdc, hi);
    MoveTo(hdc, l, b - 1);
    LineTo(hdc, l, t);
    LineTo(hdc, r - 1, t);
    SelectObject(hdc, sh);
    MoveTo(hdc, r - 1, t);
    LineTo(hdc, r - 1, b - 1);
    LineTo(hdc, l, b - 1);
    SelectObject(hdc, oldp);
    DeleteObject(hi);
    DeleteObject(sh);
}

static void draw_app_icon(HDC hdc, int x, int y, COLORREF accent, int kind) {
    HBRUSH bg;
    HBRUSH fg;
    HBRUSH oldb;
    HPEN pen;
    HPEN oldp;
    RECT rc;
    RECT s;
    HBRUSH sb;

    rc.left = x;
    rc.top = y;
    rc.right = x + 32;
    rc.bottom = y + 32;
    bg = CreateSolidBrush(accent);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    oldp = SelectObject(hdc, pen);
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, x, y, x + 32, y + 32);
    DeleteObject(pen);

    fg = CreateSolidBrush(RGB(255, 255, 255));
    pen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
    oldb = SelectObject(hdc, fg);
    SelectObject(hdc, pen);

    if (kind == 0) {
        SelectObject(hdc, GetStockObject(NULL_BRUSH));
        MoveTo(hdc, x + 6, y + 22);
        LineTo(hdc, x + 16, y + 22);
        LineTo(hdc, x + 16, y + 10);
        LineTo(hdc, x + 25, y + 10);
        SelectObject(hdc, fg);
        Ellipse(hdc, x + 21, y + 18, x + 27, y + 24);
    } else if (kind == 1) {
        MoveTo(hdc, x + 6, y + 11);
        LineTo(hdc, x + 25, y + 11);
        MoveTo(hdc, x + 21, y + 7);
        LineTo(hdc, x + 25, y + 11);
        LineTo(hdc, x + 21, y + 15);
        MoveTo(hdc, x + 25, y + 21);
        LineTo(hdc, x + 6, y + 21);
        MoveTo(hdc, x + 10, y + 17);
        LineTo(hdc, x + 6, y + 21);
        LineTo(hdc, x + 10, y + 25);
    } else if (kind == 2) {
        SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Ellipse(hdc, x + 6, y + 8, x + 26, y + 28);
        MoveTo(hdc, x + 13, y + 5);
        LineTo(hdc, x + 19, y + 5);
        MoveTo(hdc, x + 16, y + 18);
        LineTo(hdc, x + 16, y + 12);
        MoveTo(hdc, x + 16, y + 18);
        LineTo(hdc, x + 21, y + 18);
    } else if (kind == 3) {
        Rectangle(hdc, x + 6, y + 6, x + 26, y + 26);
        SelectObject(hdc, GetStockObject(BLACK_BRUSH));
        Ellipse(hdc, x + 9, y + 9, x + 13, y + 13);
        Ellipse(hdc, x + 14, y + 14, x + 18, y + 18);
        Ellipse(hdc, x + 19, y + 19, x + 23, y + 23);
    } else if (kind == 4) {
        s.left = x + 5; s.top = y + 5; s.right = x + 15; s.bottom = y + 15;
        sb = CreateSolidBrush(RGB(255, 0, 0)); FillRect(hdc, &s, sb); DeleteObject(sb);
        s.left = x + 17; s.top = y + 5; s.right = x + 27; s.bottom = y + 15;
        sb = CreateSolidBrush(RGB(0, 255, 0)); FillRect(hdc, &s, sb); DeleteObject(sb);
        s.left = x + 5; s.top = y + 17; s.right = x + 15; s.bottom = y + 27;
        sb = CreateSolidBrush(RGB(0, 0, 255)); FillRect(hdc, &s, sb); DeleteObject(sb);
        s.left = x + 17; s.top = y + 17; s.right = x + 27; s.bottom = y + 27;
        sb = CreateSolidBrush(RGB(255, 255, 0)); FillRect(hdc, &s, sb); DeleteObject(sb);
    } else {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        TextOut(hdc, x + 6, y + 4, "#+*", 3);
        TextOut(hdc, x + 6, y + 15, "*@#", 3);
    }

    SelectObject(hdc, oldb);
    SelectObject(hdc, oldp);
    DeleteObject(fg);
    DeleteObject(pen);
}

static void get_card_rect(int idx, RECT *rc) {
    int col;
    int row;
    col = idx % 2;
    row = idx / 2;
    rc->left = 14 + col * 246;
    rc->top = 54 + row * 74;
    rc->right = rc->left + 236;
    rc->bottom = rc->top + 66;
}

static void paint_store(HWND hWnd) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    RECT card;
    HBRUSH br;
    HFONT hOldFont;
    HFONT hTitleFont;
    int i;
    char badge[32];

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);

    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    card.left = 0;
    card.top = 0;
    card.right = rc.right;
    card.bottom = 42;
    br = CreateSolidBrush(RGB(0, 0, 128));
    FillRect(hdc, &card, br);
    DeleteObject(br);

    SetBkMode(hdc, TRANSPARENT);
    hTitleFont = CreateFont(18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    hOldFont = SelectObject(hdc, hTitleFont);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 14, 6, "DREAMWARE APP STORE 1992", 24);
    SelectObject(hdc, hOldFont);
    DeleteObject(hTitleFont);

    SetTextColor(hdc, RGB(192, 255, 255));
    TextOut(hdc, 14, 24, "NE2000 HTTP/1.0 -> Microsoft C 6.0 Win16 Compiler", 49);

    for (i = 0; i < APP_COUNT; i++) {
        get_card_rect(i, &card);
        draw_bevel(hdc, card.left, card.top, card.right, card.bottom, FALSE);
        draw_app_icon(hdc, card.left + 8, card.top + 16, g_apps[i].accent, g_apps[i].icon_kind);

        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, card.left + 48, card.top + 7, g_apps[i].title, lstrlen(g_apps[i].title));

        SetTextColor(hdc, RGB(64, 64, 64));
        TextOut(hdc, card.left + 48, card.top + 24, g_apps[i].subtitle, lstrlen(g_apps[i].subtitle));

        if (g_apps[i].installed) {
            SetTextColor(hdc, RGB(0, 128, 0));
            wsprintf(badge, "[INSTALLED] %s.EXE", (LPSTR)g_apps[i].exe);
        } else {
            SetTextColor(hdc, RGB(0, 0, 128));
            wsprintf(badge, "%s.EXE", (LPSTR)g_apps[i].exe);
        }
        TextOut(hdc, card.left + 48, card.top + 42, badge, lstrlen(badge));
    }

    draw_bevel(hdc, 14, 282, 496, 360, FALSE);
    SetTextColor(hdc, RGB(0, 0, 128));
    TextOut(hdc, 24, 289, "Custom Dreamware Spec (builds C:\\WINDOWS\\<EXE>.EXE):", 52);
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 24, 311, "EXE:", 4);
    TextOut(hdc, 134, 311, "Spec:", 5);

    draw_bevel(hdc, 14, 368, 496, 396, TRUE);
    card.left = 22;
    card.top = 376;
    card.right = 34;
    card.bottom = 388;
    br = CreateSolidBrush(g_waiting ? RGB(255, 192, 0) :
        (g_online ? RGB(0, 200, 64) : (g_net_ready ? RGB(180, 128, 0) : RGB(180, 0, 0))));
    FillRect(hdc, &card, br);
    DeleteObject(br);

    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 42, 374, g_status, lstrlen(g_status));

    EndPaint(hWnd, &ps);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    int i;
    int idx;
    RECT card;
    char raw_exe[32];
    char exe_name[12];
    char spec[180];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        for (i = 0; i < APP_COUNT; i++) {
            get_card_rect(i, &card);
            g_hBtnInst[i] = CreateWindow("BUTTON", "Install",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                card.right - 68, card.top + 38, 60, 22,
                hWnd, (HMENU)(ID_INST_BASE + i), g_hInst, NULL);
        }
        g_hNameEdit = CreateWindow("EDIT", "MYAPP92",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            56, 308, 72, 22, hWnd, (HMENU)ID_EDIT_NAME, g_hInst, NULL);
        g_hSpecEdit = CreateWindow("EDIT", "colorful bouncing retro starfield clock",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            174, 308, 312, 22, hWnd, (HMENU)ID_EDIT_SPEC, g_hInst, NULL);
        g_hBtnCustom = CreateWindow("BUTTON", "Build && Launch Custom",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            24, 334, 176, 22, hWnd, (HMENU)ID_BTN_CUSTOM, g_hInst, NULL);
        g_hBtnPing = CreateWindow("BUTTON", "Ping HTTP",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            210, 334, 96, 22, hWnd, (HMENU)ID_BTN_PING, g_hInst, NULL);

        if (net92_init() == NET92_OK) {
            g_net_ready = 1;
            lstrcpy(g_status, "NE2000 ready. Click Install -> POST 10.0.2.2:8080/store");
        } else {
            lstrcpy(g_status, "NE2000 unavailable. Launch with dosbox-run-net.conf.");
        }
        return 0;

    case WM_COMMAND:
        if (wParam >= ID_INST_BASE && wParam < ID_INST_BASE + APP_COUNT) {
            if (!g_waiting) {
                idx = (int)(wParam - ID_INST_BASE);
                do_http_store(idx, g_apps[idx].exe, g_apps[idx].spec);
            }
        } else if (wParam == ID_BTN_CUSTOM) {
            if (!g_waiting) {
                GetWindowText(g_hNameEdit, raw_exe, sizeof(raw_exe));
                GetWindowText(g_hSpecEdit, spec, sizeof(spec));
                sanitize_exe_local(raw_exe, exe_name, 8);
                if (lstrlen(spec) == 0) {
                    lstrcpy(spec, "colorful bouncing ball demo");
                }
                do_http_store(-1, exe_name, spec);
            }
        } else if (wParam == ID_BTN_PING) {
            if (!g_waiting) {
                do_http_ping();
            }
        }
        return 0;

    case WM_PAINT:
        paint_store(hWnd);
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
    wc.lpszClassName = "Store92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("Store92Class", "Dreamware App Store 1992 (HTTP)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
        120, 60, 518, 430, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
