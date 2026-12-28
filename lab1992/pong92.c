#include <windows.h>
#include <conio.h>
#include <stdio.h>

/* PONG92.EXE - Crisp Pong vs AI with paddle spin, rally speed escalation,
 * arcade block-digit score readout, and Yamaha OPL3 (0x388/0x389) tones!
 */

#define SCALE      16
#define PAD_W      10
#define PAD_H      64
#define BALL_R     6
#define WIN_SCORE  7

static int g_w = 520;
static int g_h = 340;

static long g_p1Y;
static long g_p2Y;
static long g_p1Vel = 0L;
static long g_bx, g_by;
static long g_bvx, g_bvy;
static int g_score1 = 0;
static int g_score2 = 0;
static int g_rally = 0;
static int g_maxRally = 0;
static int g_serveWait = 20;
static int g_paused = 0;
static int g_winner = 0;
static int g_sndTimer = 0;
static int g_mouseMode = 0;
static int g_trailX[6];
static int g_trailY[6];
static DWORD g_seed = 0x1992C0DEL;

/* 3x5 bitmap font for digits 0..9 */
static const unsigned char g_digits[10][5] = {
    { 7, 5, 5, 5, 7 }, /* 0 */
    { 2, 6, 2, 2, 7 }, /* 1 */
    { 7, 1, 7, 4, 7 }, /* 2 */
    { 7, 1, 7, 1, 7 }, /* 3 */
    { 5, 5, 7, 1, 1 }, /* 4 */
    { 7, 4, 7, 1, 7 }, /* 5 */
    { 7, 4, 7, 5, 7 }, /* 6 */
    { 7, 1, 1, 1, 1 }, /* 7 */
    { 7, 5, 7, 5, 7 }, /* 8 */
    { 7, 5, 7, 1, 7 }  /* 9 */
};

static unsigned int rng(void) {
    g_seed = g_seed * 1103515245L + 12345L;
    return (unsigned int)((g_seed >> 16) & 0x7FFF);
}

static void opl_write(unsigned char reg, unsigned char val) {
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 24; i++) inp(0x388);
}

static void opl_init(void) {
    opl_write(0x20, 0x01);
    opl_write(0x40, 0x18);
    opl_write(0x60, 0xF0);
    opl_write(0x80, 0x55);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x00);
    opl_write(0x63, 0xF1);
    opl_write(0x83, 0x44);
    opl_write(0xC0, 0x02);
}

static void opl_tone(unsigned int fnum, int block, int ticks) {
    opl_write(0xB0, 0x00);
    opl_write(0xA0, (unsigned char)(fnum & 0xFF));
    opl_write(0xB0, (unsigned char)(0x20 | ((block & 7) << 2) | ((fnum >> 8) & 3)));
    g_sndTimer = ticks;
}

static void serve_ball(int dir) {
    int i;
    g_bx = ((long)g_w * SCALE) / 2L;
    g_by = ((long)g_h * SCALE) / 2L;
    g_bvx = (long)dir * 68L;
    g_bvy = (long)((int)(rng() % 56) - 28);
    if (g_bvy > -10L && g_bvy < 10L) g_bvy = 18L;
    g_rally = 0;
    g_serveWait = 18;
    for (i = 0; i < 6; i++) {
        g_trailX[i] = g_w / 2;
        g_trailY[i] = g_h / 2;
    }
}

static void reset_match(void) {
    g_score1 = 0;
    g_score2 = 0;
    g_maxRally = 0;
    g_winner = 0;
    g_paused = 0;
    g_p1Y = ((long)(g_h - PAD_H) * SCALE) / 2L;
    g_p2Y = g_p1Y;
    serve_ball(1);
}

static void draw_big_digit(HDC hdc, int x, int y, int d, int sz, COLORREF col) {
    HBRUSH br;
    RECT rc;
    int r, c;
    if (d < 0) d = 0;
    if (d > 9) d = 9;
    br = CreateSolidBrush(col);
    for (r = 0; r < 5; r++) {
        for (c = 0; c < 3; c++) {
            if (g_digits[d][r] & (1 << (2 - c))) {
                rc.left = x + c * sz;
                rc.top = y + r * sz;
                rc.right = rc.left + sz - 1;
                rc.bottom = rc.top + sz - 1;
                FillRect(hdc, &rc, br);
            }
        }
    }
    DeleteObject(br);
}

static void step_pong(HWND hWnd) {
    int i, bx, by, p1y, p2y, p1x, p2x, aiCenter;
    long maxY, maxX, offset, speed;

    if (g_sndTimer > 0) {
        g_sndTimer--;
        if (g_sndTimer == 0) opl_write(0xB0, 0x00);
    }

    if (g_paused || g_winner) return;

    maxY = (long)(g_h - PAD_H - 4) * SCALE;
    maxX = (long)g_w * SCALE;

    /* Player input */
    g_p1Vel = 0L;
    if (GetActiveWindow() == hWnd && !g_mouseMode) {
        if ((GetAsyncKeyState(VK_UP) & 0x8000) || (GetAsyncKeyState('W') & 0x8000)) {
            g_p1Vel = -96L;
        }
        if ((GetAsyncKeyState(VK_DOWN) & 0x8000) || (GetAsyncKeyState('S') & 0x8000)) {
            g_p1Vel = 96L;
        }
        g_p1Y += g_p1Vel;
    }
    if (g_p1Y < 4L * SCALE) g_p1Y = 4L * SCALE;
    if (g_p1Y > maxY) g_p1Y = maxY;

    /* AI paddle tracking with natural speed limit */
    aiCenter = (int)(g_p2Y / SCALE) + PAD_H / 2;
    by = (int)(g_by / SCALE);
    if (g_bvx > 0L) {
        if (aiCenter < by - 8) g_p2Y += 56L + (long)(g_score1 * 4);
        else if (aiCenter > by + 8) g_p2Y -= 56L + (long)(g_score1 * 4);
    } else {
        /* Return gently toward center */
        if (aiCenter < g_h / 2 - 6) g_p2Y += 28L;
        else if (aiCenter > g_h / 2 + 6) g_p2Y -= 28L;
    }
    if (g_p2Y < 4L * SCALE) g_p2Y = 4L * SCALE;
    if (g_p2Y > maxY) g_p2Y = maxY;

    if (g_serveWait > 0) {
        g_serveWait--;
        return;
    }

    /* Shift trail */
    for (i = 5; i > 0; i--) {
        g_trailX[i] = g_trailX[i - 1];
        g_trailY[i] = g_trailY[i - 1];
    }
    g_trailX[0] = (int)(g_bx / SCALE);
    g_trailY[0] = (int)(g_by / SCALE);

    g_bx += g_bvx;
    g_by += g_bvy;

    /* Top/bottom bounce */
    if (g_by < (long)(BALL_R + 4) * SCALE) {
        g_by = (long)(BALL_R + 4) * SCALE;
        g_bvy = -g_bvy;
        opl_tone(344, 4, 2);
    } else if (g_by > (long)(g_h - BALL_R - 4) * SCALE) {
        g_by = (long)(g_h - BALL_R - 4) * SCALE;
        g_bvy = -g_bvy;
        opl_tone(344, 4, 2);
    }

    bx = (int)(g_bx / SCALE);
    by = (int)(g_by / SCALE);
    p1x = 20;
    p2x = g_w - 20 - PAD_W;
    p1y = (int)(g_p1Y / SCALE);
    p2y = (int)(g_p2Y / SCALE);

    /* Player paddle collision */
    if (g_bvx < 0L && bx - BALL_R <= p1x + PAD_W && bx + BALL_R >= p1x &&
        by + BALL_R >= p1y && by - BALL_R <= p1y + PAD_H) {
        g_bx = (long)(p1x + PAD_W + BALL_R) * SCALE;
        g_rally++;
        if (g_rally > g_maxRally) g_maxRally = g_rally;
        speed = 70L + (long)g_rally * 8L;
        if (speed > 170L) speed = 170L;
        g_bvx = speed;
        offset = (long)(by - (p1y + PAD_H / 2));
        g_bvy = offset * 2L + (g_p1Vel / 5L);
        if (g_bvy > 120L) g_bvy = 120L;
        if (g_bvy < -120L) g_bvy = -120L;
        opl_tone(517, 5, 3);
    }

    /* AI paddle collision */
    if (g_bvx > 0L && bx + BALL_R >= p2x && bx - BALL_R <= p2x + PAD_W &&
        by + BALL_R >= p2y && by - BALL_R <= p2y + PAD_H) {
        g_bx = (long)(p2x - BALL_R) * SCALE;
        g_rally++;
        if (g_rally > g_maxRally) g_maxRally = g_rally;
        speed = 70L + (long)g_rally * 8L;
        if (speed > 170L) speed = 170L;
        g_bvx = -speed;
        offset = (long)(by - (p2y + PAD_H / 2));
        g_bvy = offset * 2L;
        if (g_bvy > 120L) g_bvy = 120L;
        if (g_bvy < -120L) g_bvy = -120L;
        opl_tone(440, 5, 3);
    }

    /* Scoring */
    if (g_bx < 0L) {
        g_score2++;
        opl_tone(240, 3, 7);
        if (g_score2 >= WIN_SCORE) g_winner = 2;
        else serve_ball(1);
    } else if (g_bx > maxX) {
        g_score1++;
        opl_tone(651, 5, 7);
        if (g_score1 >= WIN_SCORE) g_winner = 1;
        else serve_ball(-1);
    }
}

static void paint_pong(HWND hWnd, HDC hdc) {
    RECT rc, r;
    HBRUSH br;
    int i, y, p1y, p2y, bx, by;
    char buf[80];

    GetClientRect(hWnd, &rc);
    g_w = rc.right > 200 ? rc.right : 200;
    g_h = rc.bottom > 160 ? rc.bottom : 160;

    /* Court background */
    br = CreateSolidBrush(RGB(8, 12, 20));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    /* Center dashed net */
    br = CreateSolidBrush(RGB(56, 72, 96));
    for (y = 8; y < g_h - 8; y += 18) {
        r.left = g_w / 2 - 2;
        r.top = y;
        r.right = g_w / 2 + 2;
        r.bottom = y + 10;
        FillRect(hdc, &r, br);
    }
    DeleteObject(br);

    /* Big arcade score digits */
    draw_big_digit(hdc, g_w / 2 - 58, 18, g_score1 % 10, 7, RGB(0, 240, 255));
    draw_big_digit(hdc, g_w / 2 + 38, 18, g_score2 % 10, 7, RGB(255, 80, 200));

    /* Paddles */
    p1y = (int)(g_p1Y / SCALE);
    p2y = (int)(g_p2Y / SCALE);
    br = CreateSolidBrush(RGB(0, 240, 255));
    r.left = 20; r.top = p1y; r.right = 20 + PAD_W; r.bottom = p1y + PAD_H;
    FillRect(hdc, &r, br);
    DeleteObject(br);

    br = CreateSolidBrush(RGB(255, 80, 200));
    r.left = g_w - 20 - PAD_W; r.top = p2y; r.right = g_w - 20; r.bottom = p2y + PAD_H;
    FillRect(hdc, &r, br);
    DeleteObject(br);

    /* Ball trail */
    for (i = 5; i >= 1; i--) {
        int c = 180 - i * 28;
        br = CreateSolidBrush(RGB(c, c, c + 40));
        r.left = g_trailX[i] - (BALL_R - i / 2);
        r.top = g_trailY[i] - (BALL_R - i / 2);
        r.right = g_trailX[i] + (BALL_R - i / 2);
        r.bottom = g_trailY[i] + (BALL_R - i / 2);
        FillRect(hdc, &r, br);
        DeleteObject(br);
    }

    /* Ball */
    bx = (int)(g_bx / SCALE);
    by = (int)(g_by / SCALE);
    br = CreateSolidBrush(RGB(255, 255, 255));
    r.left = bx - BALL_R; r.top = by - BALL_R; r.right = bx + BALL_R; r.bottom = by + BALL_R;
    FillRect(hdc, &r, br);
    DeleteObject(br);

    /* HUD */
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(150, 170, 195));
    sprintf(buf, "Rally: %d  Max: %d  |  W/S or Arrows (or drag Mouse)  P:Pause  R:Reset",
             g_rally, g_maxRally);
    TextOut(hdc, 10, g_h - 19, buf, lstrlen(buf));

    if (g_paused) {
        SetTextColor(hdc, RGB(255, 255, 0));
        TextOut(hdc, g_w / 2 - 28, g_h / 2 - 8, "PAUSED", 6);
    } else if (g_winner) {
        SetTextColor(hdc, g_winner == 1 ? RGB(0, 255, 200) : RGB(255, 100, 160));
        TextOut(hdc, g_w / 2 - 42, g_h / 2 - 16,
                g_winner == 1 ? "YOU WIN!" : "AI WINS!", 8);
        SetTextColor(hdc, RGB(255, 255, 255));
        TextOut(hdc, g_w / 2 - 86, g_h / 2 + 6, "Press ENTER or R to play", 24);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;

    switch (msg) {
    case WM_CREATE:
        opl_init();
        reset_match();
        SetTimer(hWnd, 1, 28, NULL);
        return 0;

    case WM_TIMER:
        step_pong(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
    case WM_MOUSEMOVE:
        if (msg == WM_LBUTTONDOWN || (wParam & MK_LBUTTON)) {
            g_mouseMode = 1;
            g_p1Y = ((long)(int)(short)HIWORD(lParam) - (PAD_H / 2)) * SCALE;
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_UP || wParam == VK_DOWN || wParam == 'W' || wParam == 'S') {
            g_mouseMode = 0;
        } else if (wParam == 'P') {
            g_paused = !g_paused;
        } else if (wParam == 'R' || (g_winner && (wParam == VK_RETURN || wParam == VK_SPACE))) {
            reset_match();
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_pong(hWnd, hdc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        opl_write(0xB0, 0x00);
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

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Pong92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Pong92Class", "PONG92 Neon Pong vs AI (OPL3)",
        WS_OVERLAPPEDWINDOW, 100, 70, 536, 376, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
