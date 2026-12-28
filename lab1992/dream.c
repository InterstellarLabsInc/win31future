#include <windows.h>
#include <stdlib.h>

#define NUM_STARS   64
#define MAX_CIRCLES 14
#define INIT_CIRCLES 8
#define NUM_COLORS  12
#define TIMER_ID    1
#define TIMER_MS    33

typedef struct {
    int x;
    int y;
    int z;
    int prev_sx;
    int prev_sy;
} STAR;

typedef struct {
    int x;
    int y;
    int vx;
    int vy;
    int r;
    int color_idx;
} CIRCLE;

static STAR g_stars[NUM_STARS];
static CIRCLE g_circles[MAX_CIRCLES];
static int g_num_circles = INIT_CIRCLES;
static int g_next_replace = 0;
static int g_warp = 4;
static int g_pulse_x = -1;
static int g_pulse_y = -1;
static int g_pulse_r = 0;
static int g_tick = 0;

static COLORREF g_rainbow[NUM_COLORS] = {
    RGB(255,  48,  48),
    RGB(255, 140,   0),
    RGB(255, 220,   0),
    RGB(160, 255,  40),
    RGB( 40, 255,  90),
    RGB(  0, 255, 190),
    RGB(  0, 210, 255),
    RGB( 40, 120, 255),
    RGB(120,  60, 255),
    RGB(200,  40, 255),
    RGB(255,  40, 190),
    RGB(255,  80, 120)
};

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static void ResetStar(STAR FAR *s, int initial)
{
    s->x = (rand() % 320) - 160;
    s->y = (rand() % 220) - 110;
    if (s->x == 0 && s->y == 0) {
        s->x = 12;
    }
    s->z = initial ? (rand() % 240) + 16 : 255;
    s->prev_sx = -1;
    s->prev_sy = -1;
}

static void InitScene(int w, int h)
{
    int i;
    int vx;
    int vy;

    if (w < 100) {
        w = 360;
    }
    if (h < 100) {
        h = 230;
    }

    srand((unsigned int)GetTickCount());

    for (i = 0; i < NUM_STARS; i++) {
        ResetStar(&g_stars[i], 1);
    }

    for (i = 0; i < MAX_CIRCLES; i++) {
        g_circles[i].r = 10 + (rand() % 14);
        g_circles[i].x = g_circles[i].r + (rand() % (w - g_circles[i].r * 2));
        g_circles[i].y = g_circles[i].r + (rand() % (h - g_circles[i].r * 2));
        vx = (rand() % 5) + 2;
        vy = (rand() % 4) + 2;
        if (rand() % 2) {
            vx = -vx;
        }
        if (rand() % 2) {
            vy = -vy;
        }
        g_circles[i].vx = vx;
        g_circles[i].vy = vy;
        g_circles[i].color_idx = i % NUM_COLORS;
    }
    g_num_circles = INIT_CIRCLES;
}

static void UpdateScene(int w, int h)
{
    int i;
    int cx;
    int cy;
    int sx;
    int sy;

    if (w <= 0 || h <= 0) {
        return;
    }

    cx = w / 2;
    cy = h / 2;
    g_tick++;

    for (i = 0; i < NUM_STARS; i++) {
        if (g_stars[i].z > g_warp) {
            sx = cx + (g_stars[i].x * 128) / g_stars[i].z;
            sy = cy + (g_stars[i].y * 128) / g_stars[i].z;
            g_stars[i].prev_sx = sx;
            g_stars[i].prev_sy = sy;
            g_stars[i].z -= g_warp;
        } else {
            ResetStar(&g_stars[i], 0);
        }

        sx = cx + (g_stars[i].x * 128) / g_stars[i].z;
        sy = cy + (g_stars[i].y * 128) / g_stars[i].z;
        if (sx < 0 || sx >= w || sy < 0 || sy >= h || g_stars[i].z <= 4) {
            ResetStar(&g_stars[i], 0);
        }
    }

    for (i = 0; i < g_num_circles; i++) {
        g_circles[i].x += g_circles[i].vx;
        g_circles[i].y += g_circles[i].vy;

        if (g_circles[i].x - g_circles[i].r < 0) {
            g_circles[i].x = g_circles[i].r;
            g_circles[i].vx = -g_circles[i].vx;
            g_circles[i].color_idx = (g_circles[i].color_idx + 1) % NUM_COLORS;
        } else if (g_circles[i].x + g_circles[i].r >= w) {
            g_circles[i].x = w - g_circles[i].r - 1;
            g_circles[i].vx = -g_circles[i].vx;
            g_circles[i].color_idx = (g_circles[i].color_idx + 1) % NUM_COLORS;
        }

        if (g_circles[i].y - g_circles[i].r < 0) {
            g_circles[i].y = g_circles[i].r;
            g_circles[i].vy = -g_circles[i].vy;
            g_circles[i].color_idx = (g_circles[i].color_idx + 1) % NUM_COLORS;
        } else if (g_circles[i].y + g_circles[i].r >= h) {
            g_circles[i].y = h - g_circles[i].r - 1;
            g_circles[i].vy = -g_circles[i].vy;
            g_circles[i].color_idx = (g_circles[i].color_idx + 1) % NUM_COLORS;
        }

        if ((g_tick % 6) == 0) {
            g_circles[i].color_idx = (g_circles[i].color_idx + 1) % NUM_COLORS;
        }
    }

    if (g_pulse_r > 0) {
        g_pulse_r += 6;
        if (g_pulse_r > 90) {
            g_pulse_r = 0;
        }
    }
}

static void DrawScene(HDC hdc, int w, int h)
{
    HDC hMemDC;
    HBITMAP hBmp;
    HBITMAP hOldBmp;
    RECT rc;
    HBRUSH hBgBrush;
    HBRUSH hBrush;
    HBRUSH hOldBrush;
    HPEN hPen;
    HPEN hOldPen;
    int i;
    int cx;
    int cy;
    int sx;
    int sy;
    int shade;
    COLORREF starColor;
    COLORREF col;
    int x;
    int y;
    int r;
    static char szBanner[] = "Click: Burst  |  Right-Click: Warp";

    if (w <= 0 || h <= 0) {
        return;
    }

    hMemDC = CreateCompatibleDC(hdc);
    hBmp = CreateCompatibleBitmap(hdc, w, h);
    hOldBmp = (HBITMAP)SelectObject(hMemDC, hBmp);

    rc.left = 0;
    rc.top = 0;
    rc.right = w;
    rc.bottom = h;
    hBgBrush = CreateSolidBrush(RGB(8, 8, 24));
    FillRect(hMemDC, &rc, hBgBrush);
    DeleteObject(hBgBrush);

    cx = w / 2;
    cy = h / 2;

    for (i = 0; i < NUM_STARS; i++) {
        sx = cx + (g_stars[i].x * 128) / g_stars[i].z;
        sy = cy + (g_stars[i].y * 128) / g_stars[i].z;
        shade = 255 - g_stars[i].z;
        if (shade < 60) {
            shade = 60;
        }
        if ((i % 5) == 0) {
            starColor = RGB(shade / 2, shade, 255);
        } else if ((i % 7) == 0) {
            starColor = RGB(255, shade, shade / 2);
        } else {
            starColor = RGB(shade, shade, shade);
        }

        hPen = CreatePen(PS_SOLID, (g_stars[i].z < 80) ? 2 : 1, starColor);
        hOldPen = (HPEN)SelectObject(hMemDC, hPen);
        if (g_stars[i].prev_sx >= 0 && g_stars[i].prev_sy >= 0) {
            MoveTo(hMemDC, g_stars[i].prev_sx, g_stars[i].prev_sy);
            LineTo(hMemDC, sx, sy);
        } else {
            MoveTo(hMemDC, sx, sy);
            LineTo(hMemDC, sx + 1, sy);
        }
        SelectObject(hMemDC, hOldPen);
        DeleteObject(hPen);
    }

    if (g_pulse_r > 0) {
        hPen = CreatePen(PS_SOLID, 2, g_rainbow[(g_tick / 2) % NUM_COLORS]);
        hOldPen = (HPEN)SelectObject(hMemDC, hPen);
        hOldBrush = (HBRUSH)SelectObject(hMemDC, GetStockObject(NULL_BRUSH));
        Ellipse(hMemDC,
                g_pulse_x - g_pulse_r,
                g_pulse_y - g_pulse_r,
                g_pulse_x + g_pulse_r,
                g_pulse_y + g_pulse_r);
        SelectObject(hMemDC, hOldBrush);
        SelectObject(hMemDC, hOldPen);
        DeleteObject(hPen);
    }

    for (i = 0; i < g_num_circles; i++) {
        x = g_circles[i].x;
        y = g_circles[i].y;
        r = g_circles[i].r;
        col = g_rainbow[g_circles[i].color_idx];

        hBrush = CreateSolidBrush(col);
        hPen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        hOldBrush = (HBRUSH)SelectObject(hMemDC, hBrush);
        hOldPen = (HPEN)SelectObject(hMemDC, hPen);
        Ellipse(hMemDC, x - r, y - r, x + r, y + r);
        SelectObject(hMemDC, hOldBrush);
        SelectObject(hMemDC, hOldPen);
        DeleteObject(hBrush);
        DeleteObject(hPen);

        if (r > 8) {
            hBrush = CreateSolidBrush(RGB(255, 255, 255));
            hOldBrush = (HBRUSH)SelectObject(hMemDC, hBrush);
            hOldPen = (HPEN)SelectObject(hMemDC, GetStockObject(NULL_PEN));
            Ellipse(hMemDC,
                    x - r / 2,
                    y - r / 2,
                    x - r / 6 + 2,
                    y - r / 6 + 2);
            SelectObject(hMemDC, hOldBrush);
            SelectObject(hMemDC, hOldPen);
            DeleteObject(hBrush);
        }
    }

    SetBkMode(hMemDC, TRANSPARENT);
    SetTextColor(hMemDC, RGB(190, 220, 255));
    TextOut(hMemDC, 8, h - 20, szBanner, lstrlen(szBanner));

    BitBlt(hdc, 0, 0, w, h, hMemDC, 0, 0, SRCCOPY);

    SelectObject(hMemDC, hOldBmp);
    DeleteObject(hBmp);
    DeleteDC(hMemDC);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    int idx;
    int mx;
    int my;

    switch (msg) {
    case WM_CREATE:
        GetClientRect(hWnd, &rc);
        InitScene(rc.right - rc.left, rc.bottom - rc.top);
        SetTimer(hWnd, TIMER_ID, TIMER_MS, NULL);
        return 0L;

    case WM_TIMER:
        GetClientRect(hWnd, &rc);
        UpdateScene(rc.right - rc.left, rc.bottom - rc.top);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0L;

    case WM_LBUTTONDOWN:
        mx = (int)LOWORD(lParam);
        my = (int)HIWORD(lParam);
        if (g_num_circles < MAX_CIRCLES) {
            idx = g_num_circles;
            g_num_circles++;
        } else {
            idx = g_next_replace;
            g_next_replace = (g_next_replace + 1) % MAX_CIRCLES;
        }
        g_circles[idx].x = mx;
        g_circles[idx].y = my;
        g_circles[idx].r = 10 + (rand() % 14);
        g_circles[idx].vx = (rand() % 7) - 3;
        g_circles[idx].vy = (rand() % 7) - 3;
        if (g_circles[idx].vx == 0) {
            g_circles[idx].vx = 3;
        }
        if (g_circles[idx].vy == 0) {
            g_circles[idx].vy = -3;
        }
        g_circles[idx].color_idx = rand() % NUM_COLORS;
        g_pulse_x = mx;
        g_pulse_y = my;
        g_pulse_r = 4;
        return 0L;

    case WM_RBUTTONDOWN:
        g_warp = (g_warp == 4) ? 10 : 4;
        return 0L;

    case WM_ERASEBKGND:
        return 1L;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        DrawScene(hdc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hWnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hWnd, TIMER_ID);
        PostQuitMessage(0);
        return 0L;
    }

    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    static char szClass[] = "Win31RainbowStarfield";
    static char szTitle[] = "Rainbow Circles & Starfield";

    if (!hPrev) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = szClass;
        if (!RegisterClass(&wc)) {
            return 0;
        }
    }

    hWnd = CreateWindow(
        szClass,
        szTitle,
        WS_OVERLAPPEDWINDOW,
        100,
        80,
        380,
        260,
        NULL,
        NULL,
        hInst,
        NULL
    );

    if (!hWnd) {
        return 0;
    }

    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    return (int)msg.wParam;
}
