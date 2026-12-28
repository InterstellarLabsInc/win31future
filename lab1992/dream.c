#include <windows.h>
#include <stdlib.h>

#define MAX_SPARKLES 24
#define NUM_BANDS    8

typedef struct tagSPARKLE {
    int x;
    int y;
    int vx;
    int vy;
    int size;
    COLORREF color;
    int active;
} SPARKLE;

static SPARKLE g_sparkles[MAX_SPARKLES];
static int g_tick = 0;
static int g_nightMode = 0;
static int g_hiIndex = 0;

static COLORREF g_dayColors[NUM_BANDS] = {
    RGB(40, 120, 220),
    RGB(60, 150, 235),
    RGB(90, 180, 245),
    RGB(130, 205, 250),
    RGB(175, 225, 255),
    RGB(220, 240, 255),
    RGB(255, 230, 210),
    RGB(255, 200, 190)
};

static COLORREF g_nightColors[NUM_BANDS] = {
    RGB(10, 10, 45),
    RGB(20, 18, 70),
    RGB(35, 25, 95),
    RGB(55, 35, 120),
    RGB(80, 45, 140),
    RGB(115, 60, 155),
    RGB(150, 80, 165),
    RGB(185, 105, 170)
};

static COLORREF g_sparkColors[6] = {
    RGB(255, 255, 85),
    RGB(255, 85, 255),
    RGB(85, 255, 255),
    RGB(255, 120, 85),
    RGB(120, 255, 120),
    RGB(255, 255, 255)
};

static char *g_greetings[4] = {
    "HI!",
    "HI THERE!",
    "DREAM ON!",
    "HELLO 1992!"
};

static void InitSparkles(int w, int h)
{
    int i;
    for (i = 0; i < MAX_SPARKLES; i++) {
        g_sparkles[i].x = rand() % (w > 20 ? w : 360);
        g_sparkles[i].y = rand() % (h > 20 ? h : 220);
        g_sparkles[i].vx = (rand() % 5) - 2;
        g_sparkles[i].vy = -1 - (rand() % 3);
        g_sparkles[i].size = 3 + (rand() % 5);
        g_sparkles[i].color = g_sparkColors[i % 6];
        g_sparkles[i].active = 1;
    }
}

static void SpawnBurst(int mx, int my)
{
    int i;
    int spawned;
    spawned = 0;
    for (i = 0; i < MAX_SPARKLES && spawned < 8; i++) {
        g_sparkles[i].x = mx;
        g_sparkles[i].y = my;
        g_sparkles[i].vx = (rand() % 9) - 4;
        g_sparkles[i].vy = (rand() % 9) - 5;
        if (g_sparkles[i].vx == 0 && g_sparkles[i].vy == 0) {
            g_sparkles[i].vy = -3;
        }
        g_sparkles[i].size = 4 + (rand() % 6);
        g_sparkles[i].color = g_sparkColors[rand() % 6];
        g_sparkles[i].active = 1;
        spawned++;
    }
}

static void DrawScene(HWND hWnd, HDC hdc)
{
    RECT rc;
    RECT rcBand;
    int w;
    int h;
    int i;
    int bandH;
    int bobY;
    int faceX;
    int faceY;
    int bubX;
    int bubY;
    HBRUSH hBr;
    HBRUSH hOldBr;
    HPEN hPen;
    HPEN hOldPen;
    COLORREF *pal;
    char *greet;

    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    pal = g_nightMode ? g_nightColors : g_dayColors;
    bandH = (h / NUM_BANDS) + 1;
    for (i = 0; i < NUM_BANDS; i++) {
        rcBand.left = 0;
        rcBand.right = w;
        rcBand.top = i * bandH;
        rcBand.bottom = (i + 1) * bandH;
        hBr = CreateSolidBrush(pal[i]);
        FillRect(hdc, &rcBand, hBr);
        DeleteObject(hBr);
    }

    /* Rolling dream hills */
    hPen = CreatePen(PS_SOLID, 1, g_nightMode ? RGB(40, 110, 90) : RGB(40, 165, 75));
    hOldPen = (HPEN)SelectObject(hdc, hPen);
    hBr = CreateSolidBrush(g_nightMode ? RGB(30, 90, 75) : RGB(60, 195, 95));
    hOldBr = (HBRUSH)SelectObject(hdc, hBr);
    Ellipse(hdc, -40, h - 75, w / 2 + 60, h + 65);
    Ellipse(hdc, w / 2 - 40, h - 65, w + 50, h + 75);
    SelectObject(hdc, hOldBr);
    DeleteObject(hBr);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    /* Floating sparkles and stars */
    for (i = 0; i < MAX_SPARKLES; i++) {
        if (g_sparkles[i].active) {
            int sx;
            int sy;
            int sz;
            sx = g_sparkles[i].x;
            sy = g_sparkles[i].y;
            sz = g_sparkles[i].size;

            hPen = CreatePen(PS_SOLID, 1, g_sparkles[i].color);
            hOldPen = (HPEN)SelectObject(hdc, hPen);
            hBr = CreateSolidBrush(g_sparkles[i].color);
            hOldBr = (HBRUSH)SelectObject(hdc, hBr);

            Ellipse(hdc, sx - sz, sy - sz, sx + sz, sy + sz);
            MoveTo(hdc, sx - sz - 3, sy);
            LineTo(hdc, sx + sz + 4, sy);
            MoveTo(hdc, sx, sy - sz - 3);
            LineTo(hdc, sx, sy + sz + 4);

            SelectObject(hdc, hOldBr);
            DeleteObject(hBr);
            SelectObject(hdc, hOldPen);
            DeleteObject(hPen);
        }
    }

    /* Bouncing smiley character */
    bobY = ((g_tick / 2) % 12) - 6;
    if (bobY < 0) {
        bobY = -bobY;
    }
    faceX = w / 3;
    faceY = (h / 2) + 10 + bobY;

    hPen = CreatePen(PS_SOLID, 2, RGB(80, 50, 0));
    hOldPen = (HPEN)SelectObject(hdc, hPen);
    hBr = CreateSolidBrush(RGB(255, 225, 65));
    hOldBr = (HBRUSH)SelectObject(hdc, hBr);
    Ellipse(hdc, faceX - 34, faceY - 34, faceX + 34, faceY + 34);
    SelectObject(hdc, hOldBr);
    DeleteObject(hBr);

    /* Eyes */
    hBr = CreateSolidBrush(RGB(40, 30, 20));
    hOldBr = (HBRUSH)SelectObject(hdc, hBr);
    Ellipse(hdc, faceX - 15, faceY - 14, faceX - 7, faceY - 4);
    Ellipse(hdc, faceX + 7, faceY - 14, faceX + 15, faceY - 4);
    SelectObject(hdc, hOldBr);
    DeleteObject(hBr);

    /* Smile */
    MoveTo(hdc, faceX - 15, faceY + 6);
    LineTo(hdc, faceX - 8, faceY + 14);
    LineTo(hdc, faceX + 8, faceY + 14);
    LineTo(hdc, faceX + 15, faceY + 6);

    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    /* Speech bubble */
    bubX = faceX + 46;
    bubY = faceY - 58;
    hPen = CreatePen(PS_SOLID, 2, RGB(40, 40, 90));
    hOldPen = (HPEN)SelectObject(hdc, hPen);
    hBr = CreateSolidBrush(RGB(255, 255, 255));
    hOldBr = (HBRUSH)SelectObject(hdc, hBr);
    Rectangle(hdc, bubX, bubY, bubX + 128, bubY + 42);
    SelectObject(hdc, hOldBr);
    DeleteObject(hBr);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    SetBkMode(hdc, TRANSPARENT);
    greet = g_greetings[g_hiIndex % 4];
    SetTextColor(hdc, RGB(220, 40, 120));
    TextOut(hdc, bubX + 14, bubY + 12, greet, lstrlen(greet));

    /* Footer hint */
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 10, h - 20, "Click: Sparkle & Greet  |  Right-Click: Day/Night", 49);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    int i;
    int w;
    int h;

    switch (msg) {
    case WM_CREATE:
        srand(1992);
        InitSparkles(380, 260);
        SetTimer(hWnd, 1, 65, NULL);
        return 0L;

    case WM_TIMER:
        g_tick++;
        GetClientRect(hWnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        if (w < 40) {
            w = 380;
        }
        if (h < 40) {
            h = 260;
        }
        for (i = 0; i < MAX_SPARKLES; i++) {
            g_sparkles[i].x += g_sparkles[i].vx;
            g_sparkles[i].y += g_sparkles[i].vy;
            if (g_sparkles[i].y < -10 || g_sparkles[i].y > h + 10 ||
                g_sparkles[i].x < -10 || g_sparkles[i].x > w + 10) {
                g_sparkles[i].x = rand() % w;
                g_sparkles[i].y = h + 5;
                g_sparkles[i].vx = (rand() % 5) - 2;
                g_sparkles[i].vy = -1 - (rand() % 3);
                g_sparkles[i].color = g_sparkColors[rand() % 6];
            }
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0L;

    case WM_LBUTTONDOWN:
        g_hiIndex = (g_hiIndex + 1) % 4;
        SpawnBurst(LOWORD(lParam), HIWORD(lParam));
        InvalidateRect(hWnd, NULL, FALSE);
        return 0L;

    case WM_RBUTTONDOWN:
        g_nightMode = !g_nightMode;
        InvalidateRect(hWnd, NULL, FALSE);
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        DrawScene(hWnd, hdc);
        EndPaint(hWnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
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
        wc.lpszClassName = "DreamHiClass";
        if (!RegisterClass(&wc)) {
            return 0;
        }
    }

    hWnd = CreateWindow(
        "DreamHiClass",
        "DREAM.EXE - Hi!",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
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

    return msg.wParam;
}
