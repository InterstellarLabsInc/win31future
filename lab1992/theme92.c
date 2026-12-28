#include <windows.h>
#include <stdio.h>
#include <string.h>

/* THEME92.EXE - Instant Hot-Swappable Windows 3.1 Themes (+ COM1 AI Theme) */
#define ID_T0 901
#define ID_T1 902
#define ID_T2 903
#define ID_T3 904
#define ID_T4 905
#define ID_T5 906
#define ID_T6 907

typedef struct {
    const char *name;
    COLORREF desktop, winBg, winTxt, capAct, capTxt, btnFace;
} THEME;

static THEME g_themes[7] = {
    { "Win 3.1 Classic",  RGB(192,192,192), RGB(255,255,255), RGB(0,0,0),       RGB(0,0,128),    RGB(255,255,255), RGB(192,192,192) },
    { "Win95 Teal",       RGB(0,128,128),   RGB(255,255,255), RGB(0,0,0),       RGB(0,0,128),    RGB(255,255,255), RGB(192,192,192) },
    { "Hot Dog Stand 2",  RGB(255,255,0),   RGB(255,255,0),   RGB(0,0,0),       RGB(255,0,0),    RGB(255,255,255), RGB(255,0,0)     },
    { "Dracula 1992",     RGB(32,32,64),    RGB(48,48,64),    RGB(255,255,255), RGB(128,0,128),  RGB(255,255,255), RGB(128,128,128) },
    { "Amber VT220",      RGB(0,0,0),       RGB(0,0,0),       RGB(255,192,0),   RGB(128,64,0),   RGB(255,255,0),   RGB(128,128,0)   },
    { "Matrix Phosphor",  RGB(0,0,0),       RGB(0,0,0),       RGB(0,255,0),     RGB(0,128,0),    RGB(255,255,255), RGB(0,128,0)     },
    { "Blueprint",        RGB(0,0,128),     RGB(0,0,128),     RGB(255,255,255), RGB(0,128,128),  RGB(255,255,255), RGB(0,128,128)   }
};

static HINSTANCE g_hInst;
static char g_cur[48] = "Win 3.1 Classic";

static void apply_theme(int idx) {
    int elems[6];
    COLORREF cols[6];
    THEME *t = &g_themes[idx];
    elems[0] = COLOR_BACKGROUND;    cols[0] = t->desktop;
    elems[1] = COLOR_WINDOW;        cols[1] = t->winBg;
    elems[2] = COLOR_WINDOWTEXT;    cols[2] = t->winTxt;
    elems[3] = COLOR_ACTIVECAPTION; cols[3] = t->capAct;
    elems[4] = COLOR_CAPTIONTEXT;   cols[4] = t->capTxt;
    elems[5] = COLOR_BTNFACE;       cols[5] = t->btnFace;
    SetSysColors(6, elems, cols);
    lstrcpy(g_cur, t->name);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    int i;
    char buf[72];
    switch (msg) {
    case WM_CREATE:
        for (i = 0; i < 7; i++) {
            CreateWindow("BUTTON", g_themes[i].name, WS_CHILD|WS_VISIBLE,
                10 + (i % 2) * 140, 10 + (i / 2) * 28, 132, 24,
                hWnd, (HMENU)(ID_T0 + i), g_hInst, NULL);
        }
        return 0;
    case WM_COMMAND:
        if (wParam >= ID_T0 && wParam <= ID_T6) {
            apply_theme((int)(wParam - ID_T0));
            InvalidateRect(hWnd, NULL, TRUE);
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        SetBkMode(hdc, TRANSPARENT);
        sprintf(buf, "Active Theme: %s", g_cur);
        TextOut(hdc, 10, 130, buf, lstrlen(buf));
        TextOut(hdc, 10, 150, "Broadcasts WM_SYSCOLORCHANGE live!", 34);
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
    int initTheme = -1;
    (void)hPrev;
    g_hInst = hInst;
    if (lpCmd && lpCmd[0] >= '0' && lpCmd[0] <= '6') initTheme = lpCmd[0] - '0';
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Theme92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Theme92Class", "THEME92 Instant Theme Studio",
        WS_OVERLAPPEDWINDOW, 440, 300, 308, 210, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    if (initTheme >= 0) apply_theme(initTheme);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
