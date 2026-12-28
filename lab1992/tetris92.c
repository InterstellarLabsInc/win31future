#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>

/* TETRIS92.EXE - Full Playable Windows 3.1 Tetris with OPL3 & INI High Score */

#define BW          10
#define BH          20
#define CELL        18
#define BOARD_X     12
#define BOARD_Y     12
#define PANEL_X     (BOARD_X + BW * CELL + 16)

#define ID_NEW      301
#define ID_PAUSE    302
#define ID_SOUND    303

#define INI_FILE    "TETRIS92.INI"

static HINSTANCE g_hInst;
static unsigned char g_board[BH][BW];
static int g_piece = 0;
static int g_rot = 0;
static int g_px = 3;
static int g_py = 0;
static int g_next = 0;

static long g_score = 0;
static long g_high = 0;
static int g_lines = 0;
static int g_level = 1;
static int g_paused = 0;
static int g_gameover = 0;
static int g_sound = 1;

static int g_drop_acc = 0;
static int g_drop_ms = 500;
static int g_flash_ticks = 0;
static int g_flash_row[BH];
static int g_sfx_ticks = 0;

static unsigned int g_rng = 0x5A3CU;

/* 7 tetrominoes x 4 rotations x 16-bit row-major mask (bit 15 = (0,0), bit 0 = (3,3)) */
static const unsigned int g_shapes[7][4] = {
    /* I */ { 0x0F00, 0x2222, 0x00F0, 0x4444 },
    /* O */ { 0x6600, 0x6600, 0x6600, 0x6600 },
    /* T */ { 0x4E00, 0x4640, 0x0E40, 0x4C40 },
    /* S */ { 0x6C00, 0x4620, 0x06C0, 0x8C40 },
    /* Z */ { 0xC600, 0x2640, 0x0C60, 0x4C80 },
    /* J */ { 0x8E00, 0x6440, 0x0E20, 0x44C0 },
    /* L */ { 0x2E00, 0x4460, 0x0E80, 0xC440 }
};

static const COLORREF g_pcol[8] = {
    RGB(0, 0, 0),
    RGB(0, 220, 255),   /* I cyan */
    RGB(255, 220, 0),   /* O yellow */
    RGB(200, 80, 255),  /* T purple */
    RGB(60, 240, 60),   /* S green */
    RGB(255, 64, 64),   /* Z red */
    RGB(64, 128, 255),  /* J blue */
    RGB(255, 148, 32)   /* L orange */
};

static int rand_next(void) {
    g_rng = g_rng * 25173U + 13849U;
    return (int)((g_rng >> 8) % 7U);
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
    opl_write(0x20, 0x01);
    opl_write(0x40, 0x18);
    opl_write(0x60, 0xF2);
    opl_write(0x80, 0x48);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x08);
    opl_write(0x63, 0xF3);
    opl_write(0x83, 0x48);
    opl_write(0xC0, 0x04);
}

static void opl_chime(unsigned int fnum, int oct, int ticks) {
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

static int cell_set(int p, int r, int cx, int cy) {
    unsigned int m;
    m = g_shapes[p][r & 3];
    return (m & (0x8000U >> (cy * 4 + cx))) ? 1 : 0;
}

static int collides(int p, int r, int x, int y) {
    int cx, cy, bx, by;
    for (cy = 0; cy < 4; cy++) {
        for (cx = 0; cx < 4; cx++) {
            if (!cell_set(p, r, cx, cy)) continue;
            bx = x + cx;
            by = y + cy;
            if (bx < 0 || bx >= BW || by >= BH) return 1;
            if (by >= 0 && g_board[by][bx] != 0) return 1;
        }
    }
    return 0;
}

static int ghost_y(void) {
    int gy;
    gy = g_py;
    while (!collides(g_piece, g_rot, g_px, gy + 1)) {
        gy++;
    }
    return gy;
}

static void save_high(void) {
    char buf[24];
    if (g_score > g_high) {
        g_high = g_score;
        sprintf(buf, "%ld", g_high);
        WritePrivateProfileString("Tetris92", "HighScore", buf, INI_FILE);
    }
}

static void load_high(void) {
    char buf[24];
    GetPrivateProfileString("Tetris92", "HighScore", "0", buf, sizeof(buf), INI_FILE);
    g_high = atol(buf);
}

static void spawn_piece(void) {
    g_piece = g_next;
    g_next = rand_next();
    g_rot = 0;
    g_px = 3;
    g_py = 0;
    if (collides(g_piece, g_rot, g_px, g_py)) {
        g_gameover = 1;
        save_high();
        opl_chime(290, 2, 10);
    }
}

static void reset_game(void) {
    int x, y;
    for (y = 0; y < BH; y++) {
        g_flash_row[y] = 0;
        for (x = 0; x < BW; x++) {
            g_board[y][x] = 0;
        }
    }
    g_score = 0;
    g_lines = 0;
    g_level = 1;
    g_drop_ms = 500;
    g_drop_acc = 0;
    g_paused = 0;
    g_gameover = 0;
    g_flash_ticks = 0;
    g_rng ^= (unsigned int)GetTickCount();
    g_next = rand_next();
    spawn_piece();
}

static void collapse_lines(void) {
    int y, dy, x, cleared;
    static const long pts[5] = { 0, 100, 300, 500, 800 };
    cleared = 0;
    dy = BH - 1;
    for (y = BH - 1; y >= 0; y--) {
        if (g_flash_row[y]) {
            cleared++;
            g_flash_row[y] = 0;
            continue;
        }
        if (dy != y) {
            for (x = 0; x < BW; x++) {
                g_board[dy][x] = g_board[y][x];
            }
        }
        dy--;
    }
    while (dy >= 0) {
        for (x = 0; x < BW; x++) g_board[dy][x] = 0;
        dy--;
    }
    if (cleared > 0) {
        if (cleared > 4) cleared = 4;
        g_lines += cleared;
        g_score += pts[cleared] * (long)g_level;
        g_level = 1 + g_lines / 10;
        g_drop_ms = 520 - (g_level - 1) * 45;
        if (g_drop_ms < 80) g_drop_ms = 80;
        save_high();
    }
    spawn_piece();
}

static void lock_piece(void) {
    int cx, cy, bx, by, x, y, full, count;
    for (cy = 0; cy < 4; cy++) {
        for (cx = 0; cx < 4; cx++) {
            if (!cell_set(g_piece, g_rot, cx, cy)) continue;
            bx = g_px + cx;
            by = g_py + cy;
            if (by >= 0 && by < BH && bx >= 0 && bx < BW) {
                g_board[by][bx] = (unsigned char)(g_piece + 1);
            }
        }
    }
    count = 0;
    for (y = 0; y < BH; y++) {
        full = 1;
        for (x = 0; x < BW; x++) {
            if (g_board[y][x] == 0) {
                full = 0;
                break;
            }
        }
        g_flash_row[y] = full;
        if (full) count++;
    }
    if (count > 0) {
        g_flash_ticks = 4;
        opl_chime((count >= 4) ? 651U : 517U, (count >= 4) ? 5 : 4, 6);
    } else {
        opl_chime(344U, 3, 2);
        spawn_piece();
    }
}

static void try_rotate(int dir) {
    int nr;
    int k;
    static const int kicks[5] = { 0, -1, 1, -2, 2 };
    nr = (g_rot + dir + 4) & 3;
    for (k = 0; k < 5; k++) {
        if (!collides(g_piece, nr, g_px + kicks[k], g_py)) {
            g_rot = nr;
            g_px += kicks[k];
            opl_chime(461U, 4, 1);
            return;
        }
    }
}

static void draw_block(HDC hdc, int x, int y, int sz, COLORREF col) {
    RECT rc;
    HBRUSH hBr;
    HPEN pLight, pDark, pOld;
    rc.left = x; rc.top = y; rc.right = x + sz; rc.bottom = y + sz;
    hBr = CreateSolidBrush(col);
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);
    pLight = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    pDark = CreatePen(PS_SOLID, 1, RGB(40, 40, 40));
    pOld = SelectObject(hdc, pLight);
    MoveTo(hdc, x, y + sz - 2);
    LineTo(hdc, x, y);
    LineTo(hdc, x + sz - 1, y);
    SelectObject(hdc, pDark);
    MoveTo(hdc, x + sz - 1, y);
    LineTo(hdc, x + sz - 1, y + sz - 1);
    LineTo(hdc, x, y + sz - 1);
    SelectObject(hdc, pOld);
    DeleteObject(pLight);
    DeleteObject(pDark);
}

static void paint_game(HDC hdc, int w, int h) {
    HDC memDC;
    HBITMAP hBm, hOldBm;
    RECT rc;
    HBRUSH hBr;
    HPEN pGhost, pOld;
    HFONT hFont, hOldFont;
    int x, y, cx, cy, gy;
    char buf[40];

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
    hBr = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(memDC, &rc, hBr);
    DeleteObject(hBr);

    /* Board frame & dark pit */
    rc.left = BOARD_X - 2; rc.top = BOARD_Y - 2;
    rc.right = BOARD_X + BW * CELL + 2; rc.bottom = BOARD_Y + BH * CELL + 2;
    hBr = CreateSolidBrush(RGB(16, 20, 28));
    FillRect(memDC, &rc, hBr);
    DeleteObject(hBr);
    DrawFocusRect(memDC, &rc);

    /* Locked cells */
    for (y = 0; y < BH; y++) {
        if (g_flash_ticks > 0 && g_flash_row[y]) {
            rc.left = BOARD_X; rc.top = BOARD_Y + y * CELL;
            rc.right = BOARD_X + BW * CELL; rc.bottom = rc.top + CELL;
            hBr = CreateSolidBrush((g_flash_ticks & 1) ? RGB(255, 255, 255) : RGB(0, 255, 255));
            FillRect(memDC, &rc, hBr);
            DeleteObject(hBr);
            continue;
        }
        for (x = 0; x < BW; x++) {
            if (g_board[y][x] != 0) {
                draw_block(memDC, BOARD_X + x * CELL, BOARD_Y + y * CELL, CELL, g_pcol[g_board[y][x]]);
            }
        }
    }

    /* Ghost & active piece */
    if (!g_gameover && g_flash_ticks == 0) {
        gy = ghost_y();
        pGhost = CreatePen(PS_SOLID, 1, RGB(120, 140, 160));
        pOld = SelectObject(memDC, pGhost);
        hBr = GetStockObject(NULL_BRUSH);
        SelectObject(memDC, hBr);
        for (cy = 0; cy < 4; cy++) {
            for (cx = 0; cx < 4; cx++) {
                if (cell_set(g_piece, g_rot, cx, cy) && gy + cy >= 0) {
                    Rectangle(memDC,
                        BOARD_X + (g_px + cx) * CELL + 2,
                        BOARD_Y + (gy + cy) * CELL + 2,
                        BOARD_X + (g_px + cx + 1) * CELL - 2,
                        BOARD_Y + (gy + cy + 1) * CELL - 2);
                }
            }
        }
        SelectObject(memDC, pOld);
        DeleteObject(pGhost);

        for (cy = 0; cy < 4; cy++) {
            for (cx = 0; cx < 4; cx++) {
                if (cell_set(g_piece, g_rot, cx, cy) && g_py + cy >= 0) {
                    draw_block(memDC,
                        BOARD_X + (g_px + cx) * CELL,
                        BOARD_Y + (g_py + cy) * CELL,
                        CELL, g_pcol[g_piece + 1]);
                }
            }
        }
    }

    /* Side panel */
    hFont = CreateFont(14, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Courier");
    if (!hFont) hFont = GetStockObject(SYSTEM_FIXED_FONT);
    hOldFont = SelectObject(memDC, hFont);
    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, RGB(0, 0, 128));
    TextOut(memDC, PANEL_X, BOARD_Y, "NEXT", 4);

    rc.left = PANEL_X; rc.top = BOARD_Y + 18;
    rc.right = PANEL_X + 76; rc.bottom = BOARD_Y + 90;
    hBr = CreateSolidBrush(RGB(16, 20, 28));
    FillRect(memDC, &rc, hBr);
    DeleteObject(hBr);
    for (cy = 0; cy < 4; cy++) {
        for (cx = 0; cx < 4; cx++) {
            if (cell_set(g_next, 0, cx, cy)) {
                draw_block(memDC, PANEL_X + 8 + cx * 15, BOARD_Y + 26 + cy * 15, 15, g_pcol[g_next + 1]);
            }
        }
    }

    SetTextColor(memDC, RGB(0, 0, 0));
    sprintf(buf, "SCORE");
    TextOut(memDC, PANEL_X, 114, buf, lstrlen(buf));
    sprintf(buf, "%ld", g_score);
    TextOut(memDC, PANEL_X, 130, buf, lstrlen(buf));

    TextOut(memDC, PANEL_X, 156, "HIGH", 4);
    sprintf(buf, "%ld", g_high);
    TextOut(memDC, PANEL_X, 172, buf, lstrlen(buf));

    sprintf(buf, "LINES: %d", g_lines);
    TextOut(memDC, PANEL_X, 198, buf, lstrlen(buf));
    sprintf(buf, "LEVEL: %d", g_level);
    TextOut(memDC, PANEL_X, 216, buf, lstrlen(buf));

    if (g_paused) {
        SetTextColor(memDC, RGB(255, 255, 0));
        TextOut(memDC, BOARD_X + 58, BOARD_Y + 160, "PAUSED", 6);
    } else if (g_gameover) {
        SetTextColor(memDC, RGB(255, 64, 64));
        TextOut(memDC, BOARD_X + 42, BOARD_Y + 152, "GAME OVER", 9);
        SetTextColor(memDC, RGB(255, 255, 255));
        TextOut(memDC, BOARD_X + 34, BOARD_Y + 172, "Press Enter", 11);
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
        CreateWindow("BUTTON", "New",   WS_CHILD | WS_VISIBLE, PANEL_X, 248, 76, 24, hWnd, (HMENU)ID_NEW,   g_hInst, NULL);
        CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE, PANEL_X, 276, 76, 24, hWnd, (HMENU)ID_PAUSE, g_hInst, NULL);
        CreateWindow("BUTTON", "Sound", WS_CHILD | WS_VISIBLE, PANEL_X, 304, 76, 24, hWnd, (HMENU)ID_SOUND, g_hInst, NULL);
        SetTimer(hWnd, 1, 50, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_NEW) {
            reset_game();
        } else if (wParam == ID_PAUSE) {
            if (!g_gameover) g_paused = !g_paused;
        } else if (wParam == ID_SOUND) {
            g_sound = !g_sound;
            if (!g_sound) opl_silence();
            SetWindowText(GetDlgItem(hWnd, ID_SOUND), g_sound ? "Sound" : "Muted");
        }
        SetFocus(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_TIMER:
        if (g_sfx_ticks > 0) {
            g_sfx_ticks--;
            if (g_sfx_ticks == 0) opl_silence();
        }
        if (g_paused || g_gameover) return 0;
        if (g_flash_ticks > 0) {
            g_flash_ticks--;
            if (g_flash_ticks == 0) {
                collapse_lines();
            }
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;
        }
        g_drop_acc += 50;
        if (g_drop_acc >= g_drop_ms) {
            g_drop_acc = 0;
            if (!collides(g_piece, g_rot, g_px, g_py + 1)) {
                g_py++;
            } else {
                lock_piece();
            }
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == 'P' && !g_gameover) {
            g_paused = !g_paused;
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;
        }
        if (g_gameover) {
            if (wParam == VK_RETURN || wParam == 'R') {
                reset_game();
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return 0;
        }
        if (g_paused || g_flash_ticks > 0) return 0;
        if (wParam == VK_LEFT || wParam == 'A') {
            if (!collides(g_piece, g_rot, g_px - 1, g_py)) g_px--;
        } else if (wParam == VK_RIGHT || wParam == 'D') {
            if (!collides(g_piece, g_rot, g_px + 1, g_py)) g_px++;
        } else if (wParam == VK_UP || wParam == 'W' || wParam == 'X') {
            try_rotate(1);
        } else if (wParam == 'Z') {
            try_rotate(-1);
        } else if (wParam == VK_DOWN || wParam == 'S') {
            if (!collides(g_piece, g_rot, g_px, g_py + 1)) {
                g_py++;
                g_score += 1;
                g_drop_acc = 0;
            }
        } else if (wParam == VK_SPACE) {
            while (!collides(g_piece, g_rot, g_px, g_py + 1)) {
                g_py++;
                g_score += 2;
            }
            lock_piece();
            g_drop_acc = 0;
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_game(hdc, rc.right, rc.bottom);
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
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Tetris92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Tetris92Class", "TETRIS92 - Classic Arcade",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        120, 24, 314, 412, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
