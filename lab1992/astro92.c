#include <windows.h>
#include <conio.h>
#include <stdio.h>

/* ASTRO92.EXE - Vector Asteroids 1992 Arcade
 * Pure integer fixed-point math (NO float!), 32-direction sin/cos LUT.
 * Controls: Left/Right or A/D rotate, Up/W thrust, Space fire,
 *           H hyperspace, P pause, R restart.
 */

#define MAX_ROCKS   24
#define MAX_BULLETS 12
#define MAX_SPARKS  20
#define ROCK_VERTS  8
#define SCALE       16

typedef struct tagROCK {
    int active;
    int size;       /* 3=large, 2=med, 1=small */
    long x;
    long y;
    long vx;
    long vy;
    int ang;
    int spin;
    int rad[ROCK_VERTS];
} ROCK;

typedef struct tagBULLET {
    int active;
    long x;
    long y;
    long vx;
    long vy;
    int life;
} BULLET;

typedef struct tagSPARK {
    int active;
    long x;
    long y;
    long vx;
    long vy;
    int life;
} SPARK;

static int g_w = 560;
static int g_h = 400;

/* Ship state */
static long g_sx;
static long g_sy;
static long g_svx;
static long g_svy;
static int g_sang;       /* 0..31 */
static int g_thrusting = 0;
static int g_invuln = 0;
static int g_fireCool = 0;
static int g_lives = 3;
static long g_score = 0L;
static long g_hiScore = 0L;
static int g_wave = 1;
static int g_paused = 0;
static int g_gameOver = 0;
static int g_frame = 0;
static int g_sndTimer = 0;

static ROCK g_rocks[MAX_ROCKS];
static BULLET g_bullets[MAX_BULLETS];
static SPARK g_sparks[MAX_SPARKS];
static DWORD g_seed = 0x1992A570L;

/* 32-step sin/cos table scaled by 256 (0 = East, clockwise in screen coords) */
static const int g_cos[32] = {
     256,  251,  237,  213,  181,  142,   98,   50,
       0,  -50,  -98, -142, -181, -213, -237, -251,
    -256, -251, -237, -213, -181, -142,  -98,  -50,
       0,   50,   98,  142,  181,  213,  237,  251
};

static const int g_sin[32] = {
       0,   50,   98,  142,  181,  213,  237,  251,
     256,  251,  237,  213,  181,  142,   98,   50,
       0,  -50,  -98, -142, -181, -213, -237, -251,
    -256, -251, -237, -213, -181, -142,  -98,  -50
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
    opl_write(0x40, 0x10);
    opl_write(0x60, 0xF4);
    opl_write(0x80, 0x24);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x08);
    opl_write(0x63, 0xF3);
    opl_write(0x83, 0x25);
    opl_write(0xC0, 0x04);
}

static void opl_beep(unsigned int fnum, int block, int ticks) {
    opl_write(0xB0, 0x00);
    opl_write(0xA0, (unsigned char)(fnum & 0xFF));
    opl_write(0xB0, (unsigned char)(0x20 | ((block & 7) << 2) | ((fnum >> 8) & 3)));
    g_sndTimer = ticks;
}

static int rock_radius(int size) {
    if (size == 3) return 30;
    if (size == 2) return 18;
    return 10;
}

static void spawn_rock(int size, long x, long y, long vx, long vy) {
    int i, v, base;
    for (i = 0; i < MAX_ROCKS; i++) {
        if (!g_rocks[i].active) {
            g_rocks[i].active = 1;
            g_rocks[i].size = size;
            g_rocks[i].x = x;
            g_rocks[i].y = y;
            g_rocks[i].vx = vx;
            g_rocks[i].vy = vy;
            g_rocks[i].ang = (int)(rng() & 31);
            g_rocks[i].spin = (rng() & 1) ? 1 : -1;
            base = rock_radius(size);
            for (v = 0; v < ROCK_VERTS; v++) {
                g_rocks[i].rad[v] = base - (base / 4) + (int)(rng() % (base / 2 + 1));
            }
            return;
        }
    }
}

static void spawn_sparks(long x, long y, int count) {
    int i, n, ang;
    long spd;
    n = 0;
    for (i = 0; i < MAX_SPARKS && n < count; i++) {
        if (!g_sparks[i].active) {
            ang = (int)(rng() & 31);
            spd = 20L + (long)(rng() % 55);
            g_sparks[i].active = 1;
            g_sparks[i].x = x;
            g_sparks[i].y = y;
            g_sparks[i].vx = (spd * (long)g_cos[ang]) / 256L;
            g_sparks[i].vy = (spd * (long)g_sin[ang]) / 256L;
            g_sparks[i].life = 12 + (int)(rng() % 14);
            n++;
        }
    }
}

static void spawn_wave(int wave) {
    int count, i;
    long rx, ry, vx, vy, maxW, maxH;
    int ang;
    maxW = (long)g_w * SCALE;
    maxH = (long)g_h * SCALE;
    count = 3 + wave;
    if (count > 9) count = 9;
    for (i = 0; i < count; i++) {
        if (i & 1) {
            rx = (long)(rng() % (g_w / 3)) * SCALE;
            ry = (long)(rng() % g_h) * SCALE;
        } else {
            rx = (long)(g_w - (int)(rng() % (g_w / 3))) * SCALE;
            ry = (long)(rng() % g_h) * SCALE;
        }
        if (rx < 0L) rx = 0L;
        if (rx > maxW) rx = maxW - SCALE;
        if (ry < 0L) ry = 0L;
        if (ry > maxH) ry = maxH - SCALE;
        ang = (int)(rng() & 31);
        vx = ((18L + (long)wave * 3L) * (long)g_cos[ang]) / 256L;
        vy = ((18L + (long)wave * 3L) * (long)g_sin[ang]) / 256L;
        spawn_rock(3, rx, ry, vx, vy);
    }
}

static void reset_ship(void) {
    g_sx = ((long)g_w * SCALE) / 2L;
    g_sy = ((long)g_h * SCALE) / 2L;
    g_svx = 0L;
    g_svy = 0L;
    g_sang = 24; /* pointing UP */
    g_invuln = 60;
}

static void reset_game(void) {
    int i;
    for (i = 0; i < MAX_ROCKS; i++) g_rocks[i].active = 0;
    for (i = 0; i < MAX_BULLETS; i++) g_bullets[i].active = 0;
    for (i = 0; i < MAX_SPARKS; i++) g_sparks[i].active = 0;
    g_score = 0L;
    g_lives = 3;
    g_wave = 1;
    g_paused = 0;
    g_gameOver = 0;
    reset_ship();
    spawn_wave(g_wave);
}

static void fire_bullet(void) {
    int i;
    for (i = 0; i < MAX_BULLETS; i++) {
        if (!g_bullets[i].active) {
            g_bullets[i].active = 1;
            g_bullets[i].x = g_sx + ((long)g_cos[g_sang] * 14L * SCALE) / 256L;
            g_bullets[i].y = g_sy + ((long)g_sin[g_sang] * 14L * SCALE) / 256L;
            g_bullets[i].vx = g_svx + ((long)g_cos[g_sang] * 140L) / 256L;
            g_bullets[i].vy = g_svy + ((long)g_sin[g_sang] * 140L) / 256L;
            g_bullets[i].life = 38;
            g_fireCool = 6;
            opl_beep(580, 5, 2);
            return;
        }
    }
}

static void wrap_pos(long *px, long *py) {
    long maxW, maxH;
    maxW = (long)g_w * SCALE;
    maxH = (long)g_h * SCALE;
    if (*px < 0L) *px += maxW;
    if (*px >= maxW) *px -= maxW;
    if (*py < 0L) *py += maxH;
    if (*py >= maxH) *py -= maxH;
}

static void step_game(HWND hWnd) {
    int i, j, activeRocks, rpx, rpy, hitR;
    long dx, dy, dist2, hr2;
    int ang1, ang2;

    if (g_sndTimer > 0) {
        g_sndTimer--;
        if (g_sndTimer == 0) opl_write(0xB0, 0x00);
    }

    if (g_paused || g_gameOver) return;
    g_frame++;

    /* Continuous keyboard polling when focused */
    if (GetActiveWindow() == hWnd) {
        if ((GetAsyncKeyState(VK_LEFT) & 0x8000) || (GetAsyncKeyState('A') & 0x8000)) {
            if ((g_frame & 1) == 0) g_sang = (g_sang + 31) & 31;
        }
        if ((GetAsyncKeyState(VK_RIGHT) & 0x8000) || (GetAsyncKeyState('D') & 0x8000)) {
            if ((g_frame & 1) == 0) g_sang = (g_sang + 1) & 31;
        }
        g_thrusting = ((GetAsyncKeyState(VK_UP) & 0x8000) || (GetAsyncKeyState('W') & 0x8000)) ? 1 : 0;
        if (g_thrusting) {
            g_svx += ((long)g_cos[g_sang] * 5L) / 256L;
            g_svy += ((long)g_sin[g_sang] * 5L) / 256L;
            if (g_svx > 110L) g_svx = 110L;
            if (g_svx < -110L) g_svx = -110L;
            if (g_svy > 110L) g_svy = 110L;
            if (g_svy < -110L) g_svy = -110L;
        }
        if (g_fireCool > 0) g_fireCool--;
        if ((GetAsyncKeyState(VK_SPACE) & 0x8000) && g_fireCool == 0) {
            fire_bullet();
        }
    } else {
        g_thrusting = 0;
        if (g_fireCool > 0) g_fireCool--;
    }

    /* Gentle space drag */
    g_svx = (g_svx * 63L) / 64L;
    g_svy = (g_svy * 63L) / 64L;
    g_sx += g_svx;
    g_sy += g_svy;
    wrap_pos(&g_sx, &g_sy);
    if (g_invuln > 0) g_invuln--;

    /* Update bullets */
    for (i = 0; i < MAX_BULLETS; i++) {
        if (!g_bullets[i].active) continue;
        g_bullets[i].x += g_bullets[i].vx;
        g_bullets[i].y += g_bullets[i].vy;
        wrap_pos(&g_bullets[i].x, &g_bullets[i].y);
        g_bullets[i].life--;
        if (g_bullets[i].life <= 0) g_bullets[i].active = 0;
    }

    /* Update sparks */
    for (i = 0; i < MAX_SPARKS; i++) {
        if (!g_sparks[i].active) continue;
        g_sparks[i].x += g_sparks[i].vx;
        g_sparks[i].y += g_sparks[i].vy;
        g_sparks[i].life--;
        if (g_sparks[i].life <= 0) g_sparks[i].active = 0;
    }

    /* Update rocks & collisions */
    activeRocks = 0;
    for (i = 0; i < MAX_ROCKS; i++) {
        if (!g_rocks[i].active) continue;
        activeRocks++;
        g_rocks[i].x += g_rocks[i].vx;
        g_rocks[i].y += g_rocks[i].vy;
        wrap_pos(&g_rocks[i].x, &g_rocks[i].y);
        if ((g_frame & 3) == 0) {
            g_rocks[i].ang = (g_rocks[i].ang + g_rocks[i].spin + 32) & 31;
        }

        rpx = (int)(g_rocks[i].x / SCALE);
        rpy = (int)(g_rocks[i].y / SCALE);
        hitR = rock_radius(g_rocks[i].size);
        hr2 = (long)hitR * (long)hitR;

        /* Bullet vs rock */
        for (j = 0; j < MAX_BULLETS; j++) {
            if (!g_bullets[j].active) continue;
            dx = (long)(int)(g_bullets[j].x / SCALE) - (long)rpx;
            dy = (long)(int)(g_bullets[j].y / SCALE) - (long)rpy;
            dist2 = dx * dx + dy * dy;
            if (dist2 <= hr2) {
                g_bullets[j].active = 0;
                g_rocks[i].active = 0;
                spawn_sparks(g_rocks[i].x, g_rocks[i].y, 8);
                if (g_rocks[i].size == 3) g_score += 20L;
                else if (g_rocks[i].size == 2) g_score += 50L;
                else g_score += 100L;
                if (g_score > g_hiScore) g_hiScore = g_score;
                opl_beep(280, 2 + g_rocks[i].size, 4);
                if (g_rocks[i].size > 1) {
                    ang1 = (int)(rng() & 31);
                    ang2 = (ang1 + 16) & 31;
                    spawn_rock(g_rocks[i].size - 1, g_rocks[i].x, g_rocks[i].y,
                        (36L * (long)g_cos[ang1]) / 256L,
                        (36L * (long)g_sin[ang1]) / 256L);
                    spawn_rock(g_rocks[i].size - 1, g_rocks[i].x, g_rocks[i].y,
                        (36L * (long)g_cos[ang2]) / 256L,
                        (36L * (long)g_sin[ang2]) / 256L);
                }
                break;
            }
        }

        /* Ship vs rock */
        if (g_rocks[i].active && g_invuln == 0) {
            dx = (long)(int)(g_sx / SCALE) - (long)rpx;
            dy = (long)(int)(g_sy / SCALE) - (long)rpy;
            dist2 = dx * dx + dy * dy;
            hr2 = (long)(hitR + 8) * (long)(hitR + 8);
            if (dist2 <= hr2) {
                spawn_sparks(g_sx, g_sy, 14);
                opl_beep(190, 2, 8);
                g_lives--;
                if (g_lives <= 0) {
                    g_gameOver = 1;
                } else {
                    reset_ship();
                }
            }
        }
    }

    if (activeRocks == 0) {
        g_wave++;
        spawn_wave(g_wave);
        g_invuln = 45;
    }
}

static void draw_ship(HDC hdc, int cx, int cy, int ang, int flame) {
    POINT pts[4];
    int aL, aR, aB;

    aL = (ang + 11) & 31;
    aR = (ang + 21) & 31;
    aB = (ang + 16) & 31;

    pts[0].x = cx + (g_cos[ang] * 14) / 256;
    pts[0].y = cy + (g_sin[ang] * 14) / 256;
    pts[1].x = cx + (g_cos[aL] * 11) / 256;
    pts[1].y = cy + (g_sin[aL] * 11) / 256;
    pts[2].x = cx + (g_cos[aB] * 5) / 256;
    pts[2].y = cy + (g_sin[aB] * 5) / 256;
    pts[3].x = cx + (g_cos[aR] * 11) / 256;
    pts[3].y = cy + (g_sin[aR] * 11) / 256;

    MoveTo(hdc, pts[0].x, pts[0].y);
    LineTo(hdc, pts[1].x, pts[1].y);
    LineTo(hdc, pts[2].x, pts[2].y);
    LineTo(hdc, pts[3].x, pts[3].y);
    LineTo(hdc, pts[0].x, pts[0].y);

    if (flame && (g_frame & 1)) {
        HPEN pFlame, oldP;
        pFlame = CreatePen(PS_SOLID, 1, RGB(255, 190, 40));
        oldP = SelectObject(hdc, pFlame);
        MoveTo(hdc, cx + (g_cos[(ang + 13) & 31] * 7) / 256,
                      cy + (g_sin[(ang + 13) & 31] * 7) / 256);
        LineTo(hdc, cx + (g_cos[aB] * 17) / 256,
                      cy + (g_sin[aB] * 17) / 256);
        LineTo(hdc, cx + (g_cos[(ang + 19) & 31] * 7) / 256,
                      cy + (g_sin[(ang + 19) & 31] * 7) / 256);
        SelectObject(hdc, oldP);
        DeleteObject(pFlame);
    }
}

static void paint_game(HWND hWnd, HDC hdc) {
    RECT rc;
    HPEN pWhite, pRock, pSpark, oldP;
    int i, v, cx, cy, ang, x, y;
    POINT pts[ROCK_VERTS];
    char buf[96];

    GetClientRect(hWnd, &rc);
    g_w = rc.right > 160 ? rc.right : 160;
    g_h = rc.bottom > 120 ? rc.bottom : 120;

    FillRect(hdc, &rc, GetStockObject(BLACK_BRUSH));

    /* Asteroids */
    pRock = CreatePen(PS_SOLID, 1, RGB(210, 220, 235));
    oldP = SelectObject(hdc, pRock);
    for (i = 0; i < MAX_ROCKS; i++) {
        if (!g_rocks[i].active) continue;
        cx = (int)(g_rocks[i].x / SCALE);
        cy = (int)(g_rocks[i].y / SCALE);
        for (v = 0; v < ROCK_VERTS; v++) {
            ang = (g_rocks[i].ang + v * 4) & 31;
            pts[v].x = cx + (g_cos[ang] * g_rocks[i].rad[v]) / 256;
            pts[v].y = cy + (g_sin[ang] * g_rocks[i].rad[v]) / 256;
        }
        MoveTo(hdc, pts[0].x, pts[0].y);
        for (v = 1; v < ROCK_VERTS; v++) LineTo(hdc, pts[v].x, pts[v].y);
        LineTo(hdc, pts[0].x, pts[0].y);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pRock);

    /* Ship */
    pWhite = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    oldP = SelectObject(hdc, pWhite);
    if (!g_gameOver && (g_invuln == 0 || (g_invuln & 2) == 0)) {
        draw_ship(hdc, (int)(g_sx / SCALE), (int)(g_sy / SCALE), g_sang, g_thrusting);
    }

    /* Lives icons */
    for (i = 0; i < g_lives; i++) {
        draw_ship(hdc, 24 + i * 24, 42, 24, 0);
    }

    /* Bullets */
    for (i = 0; i < MAX_BULLETS; i++) {
        if (!g_bullets[i].active) continue;
        x = (int)(g_bullets[i].x / SCALE);
        y = (int)(g_bullets[i].y / SCALE);
        SetPixel(hdc, x, y, RGB(255, 255, 255));
        SetPixel(hdc, x + 1, y, RGB(255, 255, 255));
        SetPixel(hdc, x, y + 1, RGB(255, 255, 255));
        SetPixel(hdc, x + 1, y + 1, RGB(255, 255, 255));
    }
    SelectObject(hdc, oldP);
    DeleteObject(pWhite);

    /* Sparks */
    pSpark = CreatePen(PS_SOLID, 1, RGB(255, 220, 80));
    oldP = SelectObject(hdc, pSpark);
    for (i = 0; i < MAX_SPARKS; i++) {
        if (!g_sparks[i].active) continue;
        x = (int)(g_sparks[i].x / SCALE);
        y = (int)(g_sparks[i].y / SCALE);
        MoveTo(hdc, x, y);
        LineTo(hdc, x + 2, y + 2);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pSpark);

    /* HUD */
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    sprintf(buf, "SCORE %06lu   HI %06lu   WAVE %d", g_score, g_hiScore, g_wave);
    TextOut(hdc, 10, 8, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(140, 160, 180));
    TextOut(hdc, 10, rc.bottom - 20, "Arrows/WASD: Move  Space: Fire  H: Warp  P: Pause  R: Restart", 61);

    if (g_paused) {
        SetTextColor(hdc, RGB(255, 255, 0));
        TextOut(hdc, g_w / 2 - 36, g_h / 2 - 8, "PAUSED", 6);
    } else if (g_gameOver) {
        SetTextColor(hdc, RGB(255, 90, 90));
        TextOut(hdc, g_w / 2 - 48, g_h / 2 - 18, "GAME OVER", 9);
        SetTextColor(hdc, RGB(255, 255, 255));
        TextOut(hdc, g_w / 2 - 102, g_h / 2 + 4, "Press ENTER or R to restart", 27);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;

    switch (msg) {
    case WM_CREATE:
        opl_init();
        reset_game();
        SetTimer(hWnd, 1, 33, NULL);
        return 0;

    case WM_TIMER:
        step_game(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_KEYDOWN:
        if (wParam == 'P') {
            g_paused = !g_paused;
        } else if (wParam == 'R' || (g_gameOver && (wParam == VK_RETURN || wParam == VK_SPACE))) {
            reset_game();
        } else if (wParam == 'H' && !g_gameOver) {
            g_sx = (long)(rng() % g_w) * SCALE;
            g_sy = (long)(rng() % g_h) * SCALE;
            g_svx = 0L;
            g_svy = 0L;
            g_invuln = 30;
            opl_beep(420, 6, 3);
        } else if (wParam == VK_SPACE && !g_gameOver && !g_paused && g_fireCool == 0) {
            fire_bullet();
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_game(hWnd, hdc);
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
    wc.hCursor = LoadCursor(NULL, IDC_CROSS);
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Astro92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Astro92Class", "ASTRO92 Vector Asteroids",
        WS_OVERLAPPEDWINDOW, 60, 36, 576, 432, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
