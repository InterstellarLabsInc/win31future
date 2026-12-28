#include <windows.h>
#include <stdio.h>

/* PHYS92.EXE - 2D Integer Rigid-Ball Physics Sandbox
 * Fixed-point scale = 16 (1/16 px), NO floating point!
 * Elastic wall & ball-ball collisions, gravity toggle, click/drag to launch!
 */

#define ID_GRAV   301
#define ID_SPAWN5 302
#define ID_SHAKE  303
#define ID_CLEAR  304

#define MAX_BALLS 28
#define SCALE     16
#define ARENA_TOP 38

typedef struct tagBALL {
    int active;
    long x;
    long y;
    long vx;
    long vy;
    int r;
    int colorIdx;
} BALL;

static HINSTANCE g_hInst;
static HWND g_hWnd;
static HWND g_btnGrav;
static BALL g_balls[MAX_BALLS];
static int g_gravityOn = 1;
static int g_arenaW = 460;
static int g_arenaH = 290;
static DWORD g_seed = 0x1992BEEFL;
static int g_dragging = 0;
static int g_dragStartX = 0;
static int g_dragStartY = 0;
static int g_dragCurX = 0;
static int g_dragCurY = 0;

static const COLORREF g_neon[6] = {
    RGB(0, 255, 255),
    RGB(255, 64, 220),
    RGB(80, 255, 96),
    RGB(255, 220, 40),
    RGB(255, 96, 64),
    RGB(96, 160, 255)
};

static unsigned int rng(void) {
    g_seed = g_seed * 1103515245L + 12345L;
    return (unsigned int)((g_seed >> 16) & 0x7FFF);
}

static long isqrt(long n) {
    long x, y;
    if (n <= 0L) return 0L;
    x = n;
    if (x > 1024L) x = 1024L;
    while (1) {
        y = (x + n / x) >> 1;
        if (y >= x) return x;
        x = y;
    }
}

static void spawn_ball(int px, int py, long vx, long vy) {
    int i;
    int slot;
    slot = -1;
    for (i = 0; i < MAX_BALLS; i++) {
        if (!g_balls[i].active) { slot = i; break; }
    }
    if (slot < 0) slot = (int)(rng() % MAX_BALLS);
    g_balls[slot].active = 1;
    g_balls[slot].r = 10 + (int)(rng() % 9);
    if (px < g_balls[slot].r + 4) px = g_balls[slot].r + 4;
    if (px > g_arenaW - g_balls[slot].r - 4) px = g_arenaW - g_balls[slot].r - 4;
    if (py < ARENA_TOP + g_balls[slot].r + 4) py = ARENA_TOP + g_balls[slot].r + 4;
    if (py > ARENA_TOP + g_arenaH - g_balls[slot].r - 4) py = ARENA_TOP + g_arenaH - g_balls[slot].r - 4;
    g_balls[slot].x = (long)px * SCALE;
    g_balls[slot].y = (long)(py - ARENA_TOP) * SCALE;
    g_balls[slot].vx = vx;
    g_balls[slot].vy = vy;
    g_balls[slot].colorIdx = (int)(rng() % 6);
}

static void spawn_burst(int count) {
    int i;
    int px, py;
    long vx, vy;
    for (i = 0; i < count; i++) {
        px = 40 + (int)(rng() % (g_arenaW > 80 ? g_arenaW - 80 : 40));
        py = ARENA_TOP + 30 + (int)(rng() % (g_arenaH > 120 ? g_arenaH / 2 : 60));
        vx = (long)((int)(rng() % 180) - 90);
        vy = (long)((int)(rng() % 120) - 60);
        spawn_ball(px, py, vx, vy);
    }
}

static void step_physics(void) {
    int i, j;
    long maxW, maxH, rS;
    long dx, dy, dist2, minD, minD2, dist;
    long nx, ny, overlap, rvx, rvy, velAlongN, imp;

    maxW = (long)g_arenaW * SCALE;
    maxH = (long)g_arenaH * SCALE;

    /* Integrate + wall bounce */
    for (i = 0; i < MAX_BALLS; i++) {
        if (!g_balls[i].active) continue;
        if (g_gravityOn) {
            g_balls[i].vy += 9L;
        }
        g_balls[i].x += g_balls[i].vx;
        g_balls[i].y += g_balls[i].vy;

        rS = (long)g_balls[i].r * SCALE;
        if (g_balls[i].x < rS) {
            g_balls[i].x = rS;
            g_balls[i].vx = -g_balls[i].vx;
            if (g_gravityOn) g_balls[i].vx = (g_balls[i].vx * 15L) / 16L;
        } else if (g_balls[i].x > maxW - rS) {
            g_balls[i].x = maxW - rS;
            g_balls[i].vx = -g_balls[i].vx;
            if (g_gravityOn) g_balls[i].vx = (g_balls[i].vx * 15L) / 16L;
        }
        if (g_balls[i].y < rS) {
            g_balls[i].y = rS;
            g_balls[i].vy = -g_balls[i].vy;
            if (g_gravityOn) g_balls[i].vy = (g_balls[i].vy * 15L) / 16L;
        } else if (g_balls[i].y > maxH - rS) {
            g_balls[i].y = maxH - rS;
            g_balls[i].vy = -g_balls[i].vy;
            if (g_gravityOn) {
                g_balls[i].vy = (g_balls[i].vy * 14L) / 16L;
                if (g_balls[i].vy > -10L && g_balls[i].vy < 10L) g_balls[i].vy = 0L;
            }
        }
    }

    /* Ball-ball elastic collisions (equal mass) */
    for (i = 0; i < MAX_BALLS; i++) {
        if (!g_balls[i].active) continue;
        for (j = i + 1; j < MAX_BALLS; j++) {
            if (!g_balls[j].active) continue;
            dx = g_balls[j].x - g_balls[i].x;
            dy = g_balls[j].y - g_balls[i].y;
            minD = (long)(g_balls[i].r + g_balls[j].r) * SCALE;
            if (dx > minD || dx < -minD || dy > minD || dy < -minD) continue;
            /* Work in pixel-ish scale to avoid 32-bit overflow */
            dx /= 4L;
            dy /= 4L;
            minD /= 4L;
            dist2 = dx * dx + dy * dy;
            minD2 = minD * minD;
            if (dist2 > 0L && dist2 < minD2) {
                dist = isqrt(dist2);
                if (dist <= 0L) dist = 1L;
                /* Normal scaled by 256 */
                nx = (dx * 256L) / dist;
                ny = (dy * 256L) / dist;
                /* Separate overlap */
                overlap = ((minD - dist) * 4L) / 2L + 2L;
                g_balls[i].x -= (nx * overlap) / 256L;
                g_balls[i].y -= (ny * overlap) / 256L;
                g_balls[j].x += (nx * overlap) / 256L;
                g_balls[j].y += (ny * overlap) / 256L;
                /* Relative velocity along normal */
                rvx = g_balls[j].vx - g_balls[i].vx;
                rvy = g_balls[j].vy - g_balls[i].vy;
                velAlongN = (rvx * nx + rvy * ny) / 256L;
                if (velAlongN < 0L) {
                    imp = -velAlongN;
                    if (g_gravityOn) imp = (imp * 15L) / 16L;
                    g_balls[i].vx -= (imp * nx) / 256L;
                    g_balls[i].vy -= (imp * ny) / 256L;
                    g_balls[j].vx += (imp * nx) / 256L;
                    g_balls[j].vy += (imp * ny) / 256L;
                }
            }
        }
    }
}

static void paint_ui(HWND hWnd, HDC hdc) {
    RECT rc, arena;
    HBRUSH br, oldBr;
    HPEN pGrid, pAim, pBall, oldP;
    int i, x, y, r, count;
    char buf[80];

    GetClientRect(hWnd, &rc);
    g_arenaW = rc.right;
    g_arenaH = rc.bottom - ARENA_TOP;
    if (g_arenaW < 80) g_arenaW = 80;
    if (g_arenaH < 60) g_arenaH = 60;

    /* Toolbar background */
    arena.left = 0; arena.top = 0; arena.right = rc.right; arena.bottom = ARENA_TOP;
    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &arena, br);
    DeleteObject(br);

    /* Dark physics arena */
    arena.left = 0; arena.top = ARENA_TOP; arena.right = rc.right; arena.bottom = rc.bottom;
    br = CreateSolidBrush(RGB(10, 14, 24));
    FillRect(hdc, &arena, br);
    DeleteObject(br);

    /* Subtle grid */
    pGrid = CreatePen(PS_SOLID, 1, RGB(22, 30, 48));
    oldP = SelectObject(hdc, pGrid);
    for (x = 40; x < rc.right; x += 40) {
        MoveTo(hdc, x, ARENA_TOP);
        LineTo(hdc, x, rc.bottom);
    }
    for (y = ARENA_TOP + 40; y < rc.bottom; y += 40) {
        MoveTo(hdc, 0, y);
        LineTo(hdc, rc.right, y);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pGrid);

    /* Balls */
    count = 0;
    for (i = 0; i < MAX_BALLS; i++) {
        if (!g_balls[i].active) continue;
        count++;
        x = (int)(g_balls[i].x / SCALE);
        y = ARENA_TOP + (int)(g_balls[i].y / SCALE);
        r = g_balls[i].r;

        br = CreateSolidBrush(g_neon[g_balls[i].colorIdx]);
        pBall = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        oldBr = SelectObject(hdc, br);
        oldP = SelectObject(hdc, pBall);
        Ellipse(hdc, x - r, y - r, x + r, y + r);
        SelectObject(hdc, oldBr);
        SelectObject(hdc, oldP);
        DeleteObject(br);
        DeleteObject(pBall);

        /* Specular highlight dot */
        br = CreateSolidBrush(RGB(255, 255, 255));
        oldBr = SelectObject(hdc, br);
        oldP = SelectObject(hdc, GetStockObject(NULL_PEN));
        Ellipse(hdc, x - r / 2, y - r / 2, x - r / 2 + 5, y - r / 2 + 5);
        SelectObject(hdc, oldBr);
        SelectObject(hdc, oldP);
        DeleteObject(br);
    }

    /* Slingshot aim line */
    if (g_dragging) {
        pAim = CreatePen(PS_SOLID, 2, RGB(255, 255, 0));
        oldP = SelectObject(hdc, pAim);
        MoveTo(hdc, g_dragStartX, g_dragStartY);
        LineTo(hdc, g_dragCurX, g_dragCurY);
        SelectObject(hdc, oldP);
        DeleteObject(pAim);
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));
    sprintf(buf, "Balls: %d/%d", count, MAX_BALLS);
    TextOut(hdc, 376, 11, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(140, 175, 220));
    TextOut(hdc, 8, ARENA_TOP + 6, "Click or drag to launch neon balls (pure integer physics)", 57);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    int i, mx, my;
    long vx, vy;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_btnGrav = CreateWindow("BUTTON", "Gravity: ON",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8, 7, 94, 24, hWnd, (HMENU)ID_GRAV, g_hInst, NULL);
        CreateWindow("BUTTON", "Spawn 5",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            108, 7, 78, 24, hWnd, (HMENU)ID_SPAWN5, g_hInst, NULL);
        CreateWindow("BUTTON", "Bounce!",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            192, 7, 78, 24, hWnd, (HMENU)ID_SHAKE, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            276, 7, 78, 24, hWnd, (HMENU)ID_CLEAR, g_hInst, NULL);
        spawn_burst(8);
        SetTimer(hWnd, 1, 33, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_GRAV) {
            g_gravityOn = !g_gravityOn;
            SetWindowText(g_btnGrav, g_gravityOn ? "Gravity: ON" : "Gravity: OFF");
        } else if (wParam == ID_SPAWN5) {
            spawn_burst(5);
        } else if (wParam == ID_SHAKE) {
            for (i = 0; i < MAX_BALLS; i++) {
                if (g_balls[i].active) {
                    g_balls[i].vy -= 140L + (long)(rng() % 80);
                    g_balls[i].vx += (long)((int)(rng() % 120) - 60);
                }
            }
        } else if (wParam == ID_CLEAR) {
            for (i = 0; i < MAX_BALLS; i++) g_balls[i].active = 0;
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
        mx = (int)(short)LOWORD(lParam);
        my = (int)(short)HIWORD(lParam);
        if (my > ARENA_TOP) {
            g_dragging = 1;
            g_dragStartX = mx;
            g_dragStartY = my;
            g_dragCurX = mx;
            g_dragCurY = my;
            SetCapture(hWnd);
        }
        return 0;

    case WM_MOUSEMOVE:
        if (g_dragging) {
            g_dragCurX = (int)(short)LOWORD(lParam);
            g_dragCurY = (int)(short)HIWORD(lParam);
        }
        return 0;

    case WM_LBUTTONUP:
        if (g_dragging) {
            g_dragging = 0;
            ReleaseCapture();
            vx = (long)(g_dragStartX - g_dragCurX) * 2L;
            vy = (long)(g_dragStartY - g_dragCurY) * 2L;
            if (vx == 0L && vy == 0L) {
                vx = (long)((int)(rng() % 140) - 70);
                vy = -80L;
            }
            if (vx > 260L) vx = 260L;
            if (vx < -260L) vx = -260L;
            if (vy > 260L) vy = 260L;
            if (vy < -260L) vy = -260L;
            spawn_ball(g_dragStartX, g_dragStartY, vx, vy);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_TIMER:
        step_physics();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_ui(hWnd, hdc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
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
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Phys92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Phys92Class", "PHYS92 Integer Ball Physics Sandbox",
        WS_OVERLAPPEDWINDOW, 90, 50, 484, 360, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
