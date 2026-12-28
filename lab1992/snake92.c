#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>

/* SNAKE92.EXE - Crisp Neon Snake with Gold Bonus Apples, OPL3 & INI High Score */

#define GW          24
#define GH          18
#define MAX_SNAKE   (GW * GH)
#define CELL        16
#define BOARD_X     10
#define BOARD_Y     34

#define ID_RESTART  401
#define ID_PAUSE    402
#define ID_SOUND    403

#define DIR_UP      0
#define DIR_RIGHT   1
#define DIR_DOWN    2
#define DIR_LEFT    3

#define INI_FILE    "SNAKE92.INI"

static HINSTANCE g_hInst;
static int g_sx[MAX_SNAKE];
static int g_sy[MAX_SNAKE];
static int g_len = 0;
static int g_dir = DIR_RIGHT;
static int g_next_dir = DIR_RIGHT;

static int g_food_x = 10;
static int g_food_y = 8;
static int g_gold_active = 0;
static int g_gold_x = 0;
static int g_gold_y = 0;
static int g_gold_ttl = 0;

static long g_score = 0;
static long g_high = 0;
static int g_level = 1;
static int g_paused = 0;
static int g_gameover = 0;
static int g_sound = 1;
static int g_tick_ms = 135;
static int g_tick_acc = 0;
static int g_anim = 0;
static int g_sfx_ticks = 0;
static unsigned int g_rng = 0x2F6BU;

static int rand_mod(int m) {
    g_rng = g_rng * 25173U + 13849U;
    return (int)((g_rng >> 7) % (unsigned int)m);
}

static void opl_write(unsigned char reg, unsigned char val) {
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 35; i++) inp(0x388);
}

static void opl_init(void) {
    int r;
    for (r = 0; r < 245; r++) opl_write((unsigned char)r, 0);
    opl_write(0x20, 0x02);
    opl_write(0x40, 0x10);
    opl_write(0x60, 0xF2);
    opl_write(0x80, 0x48);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x06);
    opl_write(0x63, 0xF4);
    opl_write(0x83, 0x48);
    opl_write(0xC0, 0x06);
}

static void opl_beep(unsigned int fnum, int oct, int ticks) {
    if (!g_sound) return;
    opl_write(0xB0, 0x00);
    opl_write(0xA0, (unsigned char)(fnum & 0xFF));
    opl_write(0xB0, (unsigned char)(0x20 | ((oct & 7) << 2) | ((fnum >> 8) & 3)));
    g_sfx_ticks = ticks;
}

static void opl_silence(void) {
    opl_write(0xB0, 0x00);
    g_sfx_ticks = 0;
}

static int cell_occupied(int x, int y) {
    int i;
    for (i = 0; i < g_len; i++) {
        if (g_sx[i] == x && g_sy[i] == y) return 1;
    }
    return 0;
}

static void spawn_food(void) {
    int tries;
    for (tries = 0; tries < 200; tries++) {
        g_food_x = rand_mod(GW);
        g_food_y = rand_mod(GH);
        if (!cell_occupied(g_food_x, g_food_y) &&
            !(g_gold_active && g_gold_x == g_food_x && g_gold_y == g_food_y)) {
            return;
        }
    }
}

static void spawn_gold(void) {
    int tries;
    for (tries = 0; tries < 200; tries++) {
        g_gold_x = rand_mod(GW);
        g_gold_y = rand_mod(GH);
        if (!cell_occupied(g_gold_x, g_gold_y) &&
            !(g_gold_x == g_food_x && g_gold_y == g_food_y)) {
            g_gold_active = 1;
            g_gold_ttl = 45;
            return;
        }
    }
}

static void save_high(void) {
    char buf[24];
    if (g_score > g_high) {
        g_high = g_score;
        sprintf(buf, "%ld", g_high);
        WritePrivateProfileString("Snake92", "HighScore", buf, INI_FILE);
    }
}

static void load_high(void) {
    char buf[24];
    GetPrivateProfileString("Snake92", "HighScore", "0", buf, sizeof(buf), INI_FILE);
    g_high = atol(buf);
}

static void reset_game(void) {
    int i;
    g_rng ^= (unsigned int)GetTickCount();
    g_len = 4;
    for (i = 0; i < g_len; i++) {
        g_sx[i] = 8 - i;
        g_sy[i] = GH / 2;
    }
    g_dir = DIR_RIGHT;
    g_next_dir = DIR_RIGHT;
    g_score = 0;
    g_level = 1;
    g_tick_ms = 135;
    g_tick_acc = 0;
    g_paused = 0;
    g_gameover = 0;
    g_gold_active = 0;
    g_gold_ttl = 0;
    spawn_food();
}

static void step_snake(void) {
    int nx, ny, i, grow;
    g_dir = g_next_dir;
    nx = g_sx[0];
    ny = g_sy[0];
    if (g_dir == DIR_UP) ny--;
    else if (g_dir == DIR_DOWN) ny++;
    else if (g_dir == DIR_LEFT) nx--;
    else if (g_dir == DIR_RIGHT) nx++;

    /* Wall collision */
    if (nx < 0 || nx >= GW || ny < 0 || ny >= GH) {
        g_gameover = 1;
        save_high();
        opl_beep(280U, 2, 8);
        return;
    }
    /* Self collision */
    for (i = 0; i < g_len - 1; i++) {
        if (g_sx[i] == nx && g_sy[i] == ny) {
            g_gameover = 1;
            save_high();
            opl_beep(260U, 2, 8);
            return;
        }
    }

    grow = 0;
    if (nx == g_food_x && ny == g_food_y) {
        grow = 1;
        g_score += 10;
        opl_beep(517U, 4, 2);
        spawn_food();
        if (!g_gold_active && rand_mod(4) == 0) {
            spawn_gold();
        }
    } else if (g_gold_active && nx == g_gold_x && ny == g_gold_y) {
        grow = 2;
        g_score += 50;
        g_gold_active = 0;
        opl_beep(651U, 5, 4);
    }

    if (grow > 0) {
        g_level = 1 + (int)(g_score / 60L);
        g_tick_ms = 140 - (g_level - 1) * 10;
        if (g_tick_ms < 55) g_tick_ms = 55;
        save_high();
    }

    if (g_gold_active) {
        g_gold_ttl--;
        if (g_gold_ttl <= 0) {
            g_gold_active = 0;
        }
    }

    for (i = g_len; i > 0; i--) {
        if (i < MAX_SNAKE) {
            g_sx[i] = g_sx[i - 1];
            g_sy[i] = g_sy[i - 1];
        }
    }
    g_sx[0] = nx;
    g_sy[0] = ny;
    if (grow > 0 && g_len < MAX_SNAKE) {
        g_len += 1;
    }
}

static void render_game(HDC hdc, int w, int h) {
    HDC memDC;
    HBITMAP hBm, hOldBm;
    RECT rc;
    HBRUSH hBr;
    HPEN pBorder, pOld;
    HFONT hFont, hOldFont;
    int i, x, y, ex, ey;
    int shade;
    char buf[80];

    memDC = CreateCompatibleDC(hdc);
    hBm = CreateCompatibleBitmap(hdc, w, h);
    if (!memDC || !hBm) {
        if (hBm) DeleteObject(hBm);
        if (memDC) DeleteDC(memDC);
        memDC = hdc;
        hOldBm = NULL;
    } else {
        hOldBm = SelectObject(memDC, hBm);
    }

    rc.left = 0; rc.top = 0; rc.right = w; rc.bottom = h;
    hBr = CreateSolidBrush(RGB(12, 16, 28));
    FillRect(memDC, &rc, hBr);
    DeleteObject(hBr);

    /* Neon arena frame */
    pBorder = CreatePen(PS_SOLID, 2, RGB(0, 200, 180));
    pOld = SelectObject(memDC, pBorder);
    SelectObject(memDC, GetStockObject(NULL_BRUSH));
    Rectangle(memDC, BOARD_X - 2, BOARD_Y - 2, BOARD_X + GW * CELL + 2, BOARD_Y + GH * CELL + 2);
    SelectObject(memDC, pOld);
    DeleteObject(pBorder);

    /* Arena background & subtle grid dots */
    rc.left = BOARD_X; rc.top = BOARD_Y;
    rc.right = BOARD_X + GW * CELL; rc.bottom = BOARD_Y + GH * CELL;
    hBr = CreateSolidBrush(RGB(4, 10, 16));
    FillRect(memDC, &rc, hBr);
    DeleteObject(hBr);
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            SetPixel(memDC, BOARD_X + x * CELL + CELL / 2, BOARD_Y + y * CELL + CELL / 2, RGB(20, 48, 56));
        }
    }

    /* Normal apple (pulsing neon red) */
    x = BOARD_X + g_food_x * CELL;
    y = BOARD_Y + g_food_y * CELL;
    hBr = CreateSolidBrush((g_anim & 2) ? RGB(255, 60, 96) : RGB(255, 110, 140));
    SelectObject(memDC, hBr);
    SelectObject(memDC, GetStockObject(NULL_PEN));
    Ellipse(memDC, x + 2, y + 2, x + CELL - 1, y + CELL - 1);
    SelectObject(memDC, GetStockObject(NULL_BRUSH));
    DeleteObject(hBr);
    SetPixel(memDC, x + 5, y + 5, RGB(255, 255, 255));

    /* Bonus gold apple */
    if (g_gold_active) {
        x = BOARD_X + g_gold_x * CELL;
        y = BOARD_Y + g_gold_y * CELL;
        hBr = CreateSolidBrush((g_anim & 1) ? RGB(255, 235, 60) : RGB(255, 175, 0));
        SelectObject(memDC, hBr);
        Ellipse(memDC, x + 1, y + 1, x + CELL, y + CELL);
        SelectObject(memDC, GetStockObject(NULL_BRUSH));
        DeleteObject(hBr);
        SetPixel(memDC, x + 6, y + 5, RGB(255, 255, 255));
    }

    /* Snake segments */
    for (i = g_len - 1; i >= 0; i--) {
        x = BOARD_X + g_sx[i] * CELL;
        y = BOARD_Y + g_sy[i] * CELL;
        rc.left = x + 1; rc.top = y + 1;
        rc.right = x + CELL - 1; rc.bottom = y + CELL - 1;
        if (i == 0) {
            hBr = CreateSolidBrush(g_gameover ? RGB(255, 64, 64) : RGB(180, 255, 220));
        } else {
            shade = 235 - (i * 10);
            if (shade < 85) shade = 85;
            hBr = CreateSolidBrush(RGB(0, shade, (shade / 2) + 20));
        }
        FillRect(memDC, &rc, hBr);
        DeleteObject(hBr);

        /* Eyes on head */
        if (i == 0) {
            ex = x + ((g_dir == DIR_RIGHT) ? 10 : (g_dir == DIR_LEFT ? 4 : 5));
            ey = y + ((g_dir == DIR_DOWN)  ? 10 : (g_dir == DIR_UP   ? 4 : 5));
            SetPixel(memDC, ex, ey, RGB(0, 0, 0));
            SetPixel(memDC, ex + 1, ey, RGB(0, 0, 0));
            if (g_dir == DIR_LEFT || g_dir == DIR_RIGHT) {
                SetPixel(memDC, ex, ey + 5, RGB(0, 0, 0));
                SetPixel(memDC, ex + 1, ey + 5, RGB(0, 0, 0));
            } else {
                SetPixel(memDC, ex + 5, ey, RGB(0, 0, 0));
                SetPixel(memDC, ex + 6, ey, RGB(0, 0, 0));
            }
        }
    }

    /* HUD */
    hFont = CreateFont(13, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Courier");
    if (!hFont) hFont = GetStockObject(SYSTEM_FIXED_FONT);
    hOldFont = SelectObject(memDC, hFont);
    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, RGB(80, 255, 200));
    sprintf(buf, "SCORE:%5ld  HIGH:%5ld  LVL:%2d", g_score, g_high, g_level);
    TextOut(memDC, 12, 10, buf, lstrlen(buf));

    if (g_gold_active) {
        SetTextColor(memDC, RGB(255, 220, 40));
        sprintf(buf, "GOLD BONUS! TTL:%2d", g_gold_ttl);
        TextOut(memDC, BOARD_X, BOARD_Y + GH * CELL + 8, buf, lstrlen(buf));
    } else {
        SetTextColor(memDC, RGB(140, 180, 190));
        TextOut(memDC, BOARD_X, BOARD_Y + GH * CELL + 8, "Arrows/WASD | P:Pause | R:Restart", 33);
    }

    if (g_paused) {
        SetTextColor(memDC, RGB(255, 255, 0));
        TextOut(memDC, BOARD_X + 160, BOARD_Y + 132, "PAUSED", 6);
    } else if (g_gameover) {
        SetTextColor(memDC, RGB(255, 80, 80));
        TextOut(memDC, BOARD_X + 148, BOARD_Y + 124, "GAME OVER", 9);
        SetTextColor(memDC, RGB(255, 255, 255));
        TextOut(memDC, BOARD_X + 122, BOARD_Y + 144, "Press Enter or Restart", 22);
    }

    SelectObject(memDC, hOldFont);
    if (hFont != GetStockObject(SYSTEM_FIXED_FONT)) DeleteObject(hFont);

    if (memDC != hdc) {
        BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, hOldBm);
        DeleteObject(hBm);
        DeleteDC(memDC);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    switch (msg) {
    case WM_CREATE:
        opl_init();
        load_high();
        reset_game();
        CreateWindow("BUTTON", "Restart", WS_CHILD | WS_VISIBLE, 250, 6, 54, 22, hWnd, (HMENU)ID_RESTART, g_hInst, NULL);
        CreateWindow("BUTTON", "Pause",   WS_CHILD | WS_VISIBLE, 308, 6, 46, 22, hWnd, (HMENU)ID_PAUSE,   g_hInst, NULL);
        CreateWindow("BUTTON", "SFX",     WS_CHILD | WS_VISIBLE, 358, 6, 36, 22, hWnd, (HMENU)ID_SOUND,   g_hInst, NULL);
        SetTimer(hWnd, 1, 50, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_RESTART) {
            reset_game();
        } else if (wParam == ID_PAUSE) {
            if (!g_gameover) g_paused = !g_paused;
        } else if (wParam == ID_SOUND) {
            g_sound = !g_sound;
            if (!g_sound) opl_silence();
            SetWindowText(GetDlgItem(hWnd, ID_SOUND), g_sound ? "SFX" : "OFF");
        }
        SetFocus(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (wParam == 'P' && !g_gameover) {
            g_paused = !g_paused;
        } else if (wParam == 'R' || (g_gameover && wParam == VK_RETURN)) {
            reset_game();
        } else if (!g_paused && !g_gameover) {
            if ((wParam == VK_UP || wParam == 'W') && g_dir != DIR_DOWN) g_next_dir = DIR_UP;
            else if ((wParam == VK_DOWN || wParam == 'S') && g_dir != DIR_UP) g_next_dir = DIR_DOWN;
            else if ((wParam == VK_LEFT || wParam == 'A') && g_dir != DIR_RIGHT) g_next_dir = DIR_LEFT;
            else if ((wParam == VK_RIGHT || wParam == 'D') && g_dir != DIR_LEFT) g_next_dir = DIR_RIGHT;
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_TIMER:
        g_anim++;
        if (g_sfx_ticks > 0) {
            g_sfx_ticks--;
            if (g_sfx_ticks == 0) opl_silence();
        }
        if (!g_paused && !g_gameover) {
            g_tick_acc += 50;
            if (g_tick_acc >= g_tick_ms) {
                g_tick_acc = 0;
                step_snake();
            }
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        render_game(hdc, rc.right, rc.bottom);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        opl_silence();
        save_high();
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
    wc.lpszClassName = "Snake92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Snake92Class", "SNAKE92 - Neon Arcade",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        180, 48, 412, 382, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
