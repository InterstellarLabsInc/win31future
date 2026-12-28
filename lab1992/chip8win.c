#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>

/* CHIP8WIN.EXE - Complete CHIP-8 Bytecode VM Interpreter with Phosphor CRT */

#define C8_W        64
#define C8_H        32
#define SCR_X       10
#define SCR_Y       40
#define SCR_W       320
#define SCR_H       160

#define ID_RUN      501
#define ID_PAUSE    502
#define ID_STEP     503
#define ID_RESET    504
#define ID_ROM      505

/* CHIP-8 VM state (total ~6.5 KB in DGROUP) */
static unsigned char g_mem[4096];
static unsigned char g_v[16];
static unsigned int g_i = 0;
static unsigned int g_pc = 0x200;
static unsigned int g_stack[16];
static int g_sp = 0;
static unsigned char g_dt = 0;
static unsigned char g_st = 0;
static unsigned char g_keys[16];
static unsigned char g_gfx[C8_W * C8_H];
static unsigned int g_last_op = 0;
static unsigned long g_cycles = 0;
static int g_wait_key = -1;

static int g_running = 1;
static int g_rom_idx = 0;
static unsigned int g_rng = 0xC892U;
static HINSTANCE g_hInst;

/* Bottom-up 8-bit DIB for StretchDIBits (biHeight = +32!) */
static unsigned char g_dib_bits[C8_W * C8_H];
static struct {
    BITMAPINFOHEADER h;
    RGBQUAD c[4];
} g_bmi = {
    { sizeof(BITMAPINFOHEADER), C8_W, C8_H, 1, 8, BI_RGB, 0, 0, 0, 4, 4 },
    {
        { 10,  22,   6, 0 },   /* 0: deep CRT dark */
        { 30, 120,  20, 0 },   /* 1: phosphor afterglow */
        { 90, 255,  60, 0 },   /* 2: bright phosphor green */
        {180, 255, 200, 0 }    /* 3: fresh beam core */
    }
};

/* Standard CHIP-8 4x5 hexadecimal fontset loaded at 0x050..0x09F */
static const unsigned char g_font[80] = {
    0xF0,0x90,0x90,0x90,0xF0, /* 0 */
    0x20,0x60,0x20,0x20,0x70, /* 1 */
    0xF0,0x10,0xF0,0x80,0xF0, /* 2 */
    0xF0,0x10,0xF0,0x10,0xF0, /* 3 */
    0x90,0x90,0xF0,0x10,0x10, /* 4 */
    0xF0,0x80,0xF0,0x10,0xF0, /* 5 */
    0xF0,0x80,0xF0,0x90,0xF0, /* 6 */
    0xF0,0x10,0x20,0x40,0x40, /* 7 */
    0xF0,0x90,0xF0,0x90,0xF0, /* 8 */
    0xF0,0x90,0xF0,0x10,0xF0, /* 9 */
    0xF0,0x90,0xF0,0x90,0x90, /* A */
    0xE0,0x90,0xE0,0x90,0xE0, /* B */
    0xF0,0x80,0x80,0x80,0xF0, /* C */
    0xE0,0x90,0x90,0x90,0xE0, /* D */
    0xF0,0x80,0xF0,0x80,0xF0, /* E */
    0xF0,0x80,0xF0,0x80,0x80  /* F */
};

/* ROM 0: Bouncing Ball + Controllable Paddle (keys 4=Q left, 6=E right) */
static const unsigned char g_rom_bounce[154] = {
    0x00, 0xE0, 0x60, 0x1E, 0x61, 0x0A, 0x62, 0x01, 0x63, 0x01, 0x65, 0x1A, 0x66, 0x1E, 0x67, 0x00,
    0x68, 0x02, 0xA2, 0x94, 0xD0, 0x14, 0xA2, 0x98, 0xD5, 0x62, 0x22, 0x8A, 0xA2, 0x94, 0xD0, 0x14,
    0xA2, 0x98, 0xD5, 0x62, 0x64, 0x04, 0xE4, 0xA1, 0x75, 0xFE, 0x64, 0x06, 0xE4, 0xA1, 0x75, 0x02,
    0x64, 0x00, 0x69, 0x38, 0x45, 0xFF, 0x65, 0x00, 0x45, 0xFE, 0x65, 0x00, 0x45, 0x3A, 0x65, 0x38,
    0x45, 0x39, 0x65, 0x38, 0x80, 0x24, 0x81, 0x34, 0x30, 0x00, 0x12, 0x52, 0x62, 0x01, 0xF8, 0x18,
    0x12, 0x5A, 0x30, 0x3C, 0x12, 0x5A, 0x62, 0xFF, 0xF8, 0x18, 0x31, 0x00, 0x12, 0x64, 0x63, 0x01,
    0xF8, 0x18, 0x12, 0x76, 0x31, 0x1A, 0x12, 0x76, 0x63, 0xFF, 0xF8, 0x18, 0x22, 0x8A, 0x77, 0x01,
    0x64, 0x0F, 0x87, 0x42, 0x22, 0x8A, 0xA2, 0x94, 0xD0, 0x14, 0xA2, 0x98, 0xD5, 0x62, 0x64, 0x02,
    0xF4, 0x15, 0xF4, 0x07, 0x34, 0x00, 0x12, 0x82, 0x12, 0x1C, 0xF7, 0x29, 0x6A, 0x02, 0x6B, 0x02,
    0xDA, 0xB5, 0x00, 0xEE, 0x60, 0xF0, 0xF0, 0x60, 0xFF, 0x81
};

/* ROM 1: 10PRINT Diagonal Maze Generator */
static const unsigned char g_rom_maze[54] = {
    0x00, 0xE0, 0x60, 0x00, 0x61, 0x00, 0xC2, 0x01, 0x32, 0x00, 0x12, 0x10, 0xA2, 0x2E, 0x12, 0x12,
    0xA2, 0x32, 0xD0, 0x14, 0x70, 0x04, 0x30, 0x40, 0x12, 0x06, 0x60, 0x00, 0x71, 0x04, 0x31, 0x20,
    0x12, 0x06, 0x63, 0x3C, 0xF3, 0x15, 0xF3, 0x07, 0x33, 0x00, 0x12, 0x26, 0x12, 0x00, 0x80, 0x40,
    0x20, 0x10, 0x10, 0x20, 0x40, 0x80
};

static const unsigned char g_key_layout[16] = {
    0x1, 0x2, 0x3, 0xC,
    0x4, 0x5, 0x6, 0xD,
    0x7, 0x8, 0x9, 0xE,
    0xA, 0x0, 0xB, 0xF
};

static const char *g_key_labels[16] = {
    "1","2","3","C",
    "4","5","6","D",
    "7","8","9","E",
    "A","0","B","F"
};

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
    opl_write(0x40, 0x10);
    opl_write(0x60, 0xF0);
    opl_write(0x80, 0xF7);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x0C);
    opl_write(0x63, 0xF0);
    opl_write(0x83, 0xF7);
    opl_write(0xC0, 0x04);
}

static void opl_tone(int on) {
    if (on) {
        opl_write(0xA0, 0x58);
        opl_write(0xB0, (unsigned char)(0x20 | (4 << 2) | 1));
    } else {
        opl_write(0xB0, 0x00);
    }
}

static unsigned char c8_rand(void) {
    g_rng = g_rng * 25173U + 13849U;
    return (unsigned char)(g_rng >> 8);
}

static void c8_reset(int rom_idx) {
    int i;
    g_rom_idx = rom_idx & 1;
    for (i = 0; i < 4096; i++) g_mem[i] = 0;
    for (i = 0; i < 80; i++) g_mem[0x050 + i] = g_font[i];
    if (g_rom_idx == 0) {
        for (i = 0; i < (int)sizeof(g_rom_bounce); i++) g_mem[0x200 + i] = g_rom_bounce[i];
    } else {
        for (i = 0; i < (int)sizeof(g_rom_maze); i++) g_mem[0x200 + i] = g_rom_maze[i];
    }
    for (i = 0; i < 16; i++) {
        g_v[i] = 0;
        g_stack[i] = 0;
        g_keys[i] = 0;
    }
    for (i = 0; i < C8_W * C8_H; i++) {
        g_gfx[i] = 0;
        g_dib_bits[i] = 0;
    }
    g_i = 0;
    g_pc = 0x200;
    g_sp = 0;
    g_dt = 0;
    g_st = 0;
    g_last_op = 0;
    g_cycles = 0;
    g_wait_key = -1;
    g_rng ^= (unsigned int)GetTickCount();
    opl_tone(0);
}

static void c8_step(void) {
    unsigned int op, nnn, sum;
    unsigned char x, y, n, nn;
    unsigned char row, px;
    int dy, dx, sx, sy, idx;
    int k;

    if (g_wait_key >= 0) {
        for (k = 0; k < 16; k++) {
            if (g_keys[k]) {
                g_v[g_wait_key] = (unsigned char)k;
                g_wait_key = -1;
                break;
            }
        }
        return;
    }

    if (g_pc >= 4094) g_pc = 0x200;
    op = ((unsigned int)g_mem[g_pc] << 8) | g_mem[g_pc + 1];
    g_last_op = op;
    g_pc += 2;
    g_cycles++;

    nnn = op & 0x0FFFU;
    nn  = (unsigned char)(op & 0x00FFU);
    n   = (unsigned char)(op & 0x000FU);
    x   = (unsigned char)((op >> 8) & 0x0FU);
    y   = (unsigned char)((op >> 4) & 0x0FU);

    switch (op & 0xF000U) {
    case 0x0000:
        if (op == 0x00E0) {
            for (k = 0; k < C8_W * C8_H; k++) g_gfx[k] = 0;
        } else if (op == 0x00EE) {
            if (g_sp > 0) {
                g_sp--;
                g_pc = g_stack[g_sp];
            }
        }
        break;
    case 0x1000: g_pc = nnn; break;
    case 0x2000:
        if (g_sp < 16) {
            g_stack[g_sp++] = g_pc;
            g_pc = nnn;
        }
        break;
    case 0x3000: if (g_v[x] == nn) g_pc += 2; break;
    case 0x4000: if (g_v[x] != nn) g_pc += 2; break;
    case 0x5000: if (g_v[x] == g_v[y]) g_pc += 2; break;
    case 0x6000: g_v[x] = nn; break;
    case 0x7000: g_v[x] = (unsigned char)(g_v[x] + nn); break;
    case 0x8000:
        switch (n) {
        case 0x0: g_v[x] = g_v[y]; break;
        case 0x1: g_v[x] |= g_v[y]; break;
        case 0x2: g_v[x] &= g_v[y]; break;
        case 0x3: g_v[x] ^= g_v[y]; break;
        case 0x4:
            sum = (unsigned int)g_v[x] + (unsigned int)g_v[y];
            g_v[0xF] = (sum > 255U) ? 1 : 0;
            g_v[x] = (unsigned char)(sum & 0xFFU);
            break;
        case 0x5:
            g_v[0xF] = (g_v[x] >= g_v[y]) ? 1 : 0;
            g_v[x] = (unsigned char)(g_v[x] - g_v[y]);
            break;
        case 0x6:
            g_v[0xF] = g_v[x] & 1;
            g_v[x] >>= 1;
            break;
        case 0x7:
            g_v[0xF] = (g_v[y] >= g_v[x]) ? 1 : 0;
            g_v[x] = (unsigned char)(g_v[y] - g_v[x]);
            break;
        case 0xE:
            g_v[0xF] = (g_v[x] & 0x80) ? 1 : 0;
            g_v[x] <<= 1;
            break;
        }
        break;
    case 0x9000: if (g_v[x] != g_v[y]) g_pc += 2; break;
    case 0xA000: g_i = nnn; break;
    case 0xB000: g_pc = nnn + g_v[0]; break;
    case 0xC000: g_v[x] = (unsigned char)(c8_rand() & nn); break;
    case 0xD000:
        g_v[0xF] = 0;
        for (dy = 0; dy < (int)n; dy++) {
            row = g_mem[(g_i + (unsigned int)dy) & 0x0FFFU];
            sy = (g_v[y] + dy) & (C8_H - 1);
            for (dx = 0; dx < 8; dx++) {
                px = (unsigned char)((row >> (7 - dx)) & 1);
                if (px) {
                    sx = (g_v[x] + dx) & (C8_W - 1);
                    idx = sy * C8_W + sx;
                    if (g_gfx[idx]) g_v[0xF] = 1;
                    g_gfx[idx] ^= 1;
                }
            }
        }
        break;
    case 0xE000:
        if (nn == 0x9E) {
            if (g_keys[g_v[x] & 0x0F]) g_pc += 2;
        } else if (nn == 0xA1) {
            if (!g_keys[g_v[x] & 0x0F]) g_pc += 2;
        }
        break;
    case 0xF000:
        switch (nn) {
        case 0x07: g_v[x] = g_dt; break;
        case 0x0A: g_wait_key = x; break;
        case 0x15: g_dt = g_v[x]; break;
        case 0x18: g_st = g_v[x]; break;
        case 0x1E: g_i = (g_i + g_v[x]) & 0x0FFFU; break;
        case 0x29: g_i = 0x050 + (unsigned int)(g_v[x] & 0x0F) * 5U; break;
        case 0x33:
            g_mem[g_i & 0x0FFFU]       = (unsigned char)(g_v[x] / 100);
            g_mem[(g_i + 1) & 0x0FFFU] = (unsigned char)((g_v[x] / 10) % 10);
            g_mem[(g_i + 2) & 0x0FFFU] = (unsigned char)(g_v[x] % 10);
            break;
        case 0x55:
            for (k = 0; k <= (int)x; k++) g_mem[(g_i + (unsigned int)k) & 0x0FFFU] = g_v[k];
            break;
        case 0x65:
            for (k = 0; k <= (int)x; k++) g_v[k] = g_mem[(g_i + (unsigned int)k) & 0x0FFFU];
            break;
        }
        break;
    }
}

static void update_dib(void) {
    int x, y;
    unsigned char v;
    for (y = 0; y < C8_H; y++) {
        for (x = 0; x < C8_W; x++) {
            v = g_gfx[(C8_H - 1 - y) * C8_W + x];
            if (v) {
                g_dib_bits[y * C8_W + x] = 2;
            } else if (g_dib_bits[y * C8_W + x] > 0) {
                g_dib_bits[y * C8_W + x] = (unsigned char)(g_dib_bits[y * C8_W + x] - 1);
            }
        }
    }
}

static int map_vk_to_chip8(WPARAM vk) {
    switch (vk) {
    case '1': return 0x1;
    case '2': return 0x2;
    case '3': return 0x3;
    case '4': return 0xC;
    case 'Q': case VK_LEFT:  return 0x4;
    case 'W': return 0x5;
    case 'E': case VK_RIGHT: return 0x6;
    case 'R': return 0xD;
    case 'A': return 0x7;
    case 'S': return 0x8;
    case 'D': return 0x9;
    case 'F': return 0xE;
    case 'Z': return 0xA;
    case 'X': return 0x0;
    case 'C': return 0xB;
    case 'V': return 0xF;
    }
    return -1;
}

static void paint_chip8(HDC hdc) {
    HBRUSH hBr;
    HFONT hFont, hOldFont;
    RECT rc;
    int i, kx, ky, col, row;
    char buf[80];

    /* CRT border + stretched bottom-up DIB */
    rc.left = SCR_X - 2; rc.top = SCR_Y - 2;
    rc.right = SCR_X + SCR_W + 2; rc.bottom = SCR_Y + SCR_H + 2;
    hBr = CreateSolidBrush(RGB(0, 96, 40));
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    StretchDIBits(hdc, SCR_X, SCR_Y, SCR_W, SCR_H, 0, 0, C8_W, C8_H,
                  g_dib_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);

    /* Register inspector box */
    hFont = CreateFont(13, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Courier");
    if (!hFont) hFont = GetStockObject(SYSTEM_FIXED_FONT);
    hOldFont = SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);

    rc.left = 342; rc.top = SCR_Y; rc.right = 510; rc.bottom = SCR_Y + SCR_H;
    hBr = CreateSolidBrush(RGB(16, 24, 18));
    FillRect(hdc, &rc, hBr);
    DeleteObject(hBr);

    SetTextColor(hdc, RGB(120, 255, 160));
    sprintf(buf, "PC:%03X OP:%04X", g_pc, g_last_op);
    TextOut(hdc, 348, SCR_Y + 6, buf, lstrlen(buf));
    sprintf(buf, "I :%03X SP:%02d", g_i, g_sp);
    TextOut(hdc, 348, SCR_Y + 22, buf, lstrlen(buf));
    sprintf(buf, "DT:%02X  ST:%02X", g_dt, g_st);
    TextOut(hdc, 348, SCR_Y + 38, buf, lstrlen(buf));
    sprintf(buf, "CYC:%lu", g_cycles);
    TextOut(hdc, 348, SCR_Y + 54, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(220, 255, 220));
    for (i = 0; i < 8; i++) {
        sprintf(buf, "V%X:%02X  V%X:%02X", i, g_v[i], i + 8, g_v[i + 8]);
        TextOut(hdc, 348, SCR_Y + 74 + i * 11, buf, lstrlen(buf));
    }

    /* On-screen 4x4 hex keypad map */
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, SCR_X, SCR_Y + SCR_H + 10,
        "HEX KEYPAD (PC: 1234 / QWER / ASDF / ZXCV | Arrows=4/6):", 56);
    for (i = 0; i < 16; i++) {
        col = i & 3;
        row = i >> 2;
        kx = SCR_X + col * 38;
        ky = SCR_Y + SCR_H + 28 + row * 22;
        rc.left = kx; rc.top = ky; rc.right = kx + 34; rc.bottom = ky + 19;
        hBr = CreateSolidBrush(g_keys[g_key_layout[i]] ? RGB(0, 220, 80) : RGB(210, 210, 210));
        FillRect(hdc, &rc, hBr);
        DeleteObject(hBr);
        FrameRect(hdc, &rc, GetStockObject(BLACK_BRUSH));
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, kx + 13, ky + 3, g_key_labels[i], 1);
    }

    sprintf(buf, "ROM: %s", g_rom_idx == 0 ? "BOUNCE PADDLE DEMO" : "10PRINT MAZE GEN");
    TextOut(hdc, 180, SCR_Y + SCR_H + 40, buf, lstrlen(buf));
    sprintf(buf, "STATE: %s", g_running ? "RUNNING" : "PAUSED");
    TextOut(hdc, 180, SCR_Y + SCR_H + 58, buf, lstrlen(buf));
    TextOut(hdc, 180, SCR_Y + SCR_H + 76, "4KB RAM | 64x32 Phosphor DIB", 28);

    SelectObject(hdc, hOldFont);
    if (hFont != GetStockObject(SYSTEM_FIXED_FONT)) DeleteObject(hFont);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    int i, k, mx, my, col, row;
    switch (msg) {
    case WM_CREATE:
        opl_init();
        c8_reset(0);
        CreateWindow("BUTTON", "Run",   WS_CHILD | WS_VISIBLE,  10, 8, 52, 24, hWnd, (HMENU)ID_RUN,   g_hInst, NULL);
        CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE,  66, 8, 54, 24, hWnd, (HMENU)ID_PAUSE, g_hInst, NULL);
        CreateWindow("BUTTON", "Step",  WS_CHILD | WS_VISIBLE, 124, 8, 52, 24, hWnd, (HMENU)ID_STEP,  g_hInst, NULL);
        CreateWindow("BUTTON", "Reset", WS_CHILD | WS_VISIBLE, 180, 8, 54, 24, hWnd, (HMENU)ID_RESET, g_hInst, NULL);
        CreateWindow("BUTTON", "Next ROM", WS_CHILD | WS_VISIBLE, 238, 8, 76, 24, hWnd, (HMENU)ID_ROM, g_hInst, NULL);
        SetTimer(hWnd, 1, 50, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_RUN) g_running = 1;
        else if (wParam == ID_PAUSE) { g_running = 0; opl_tone(0); }
        else if (wParam == ID_STEP) {
            g_running = 0;
            c8_step();
            update_dib();
        } else if (wParam == ID_RESET) {
            c8_reset(g_rom_idx);
        } else if (wParam == ID_ROM) {
            c8_reset(g_rom_idx ^ 1);
            g_running = 1;
        }
        SetFocus(hWnd);
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_KEYDOWN:
        k = map_vk_to_chip8(wParam);
        if (k >= 0) g_keys[k] = 1;
        else if (wParam == VK_SPACE) { g_running = !g_running; if (!g_running) opl_tone(0); }
        return 0;
    case WM_KEYUP:
        k = map_vk_to_chip8(wParam);
        if (k >= 0) g_keys[k] = 0;
        return 0;
    case WM_LBUTTONDOWN:
        mx = (int)(short)LOWORD(lParam);
        my = (int)(short)HIWORD(lParam);
        if (mx >= SCR_X && mx < SCR_X + 4 * 38 &&
            my >= SCR_Y + SCR_H + 28 && my < SCR_Y + SCR_H + 28 + 4 * 22) {
            col = (mx - SCR_X) / 38;
            row = (my - (SCR_Y + SCR_H + 28)) / 22;
            g_keys[g_key_layout[row * 4 + col]] = 1;
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        for (i = 0; i < 16; i++) g_keys[i] = 0;
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_TIMER:
        if (g_running) {
            for (i = 0; i < 10; i++) c8_step();
            if (g_dt > 0) g_dt = (g_dt > 3) ? (unsigned char)(g_dt - 3) : 0;
            if (g_st > 0) {
                opl_tone(1);
                g_st = (g_st > 3) ? (unsigned char)(g_st - 3) : 0;
                if (g_st == 0) opl_tone(0);
            } else {
                opl_tone(0);
            }
            update_dib();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_chip8(hdc);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        opl_tone(0);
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
    wc.lpszClassName = "Chip8WinClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("Chip8WinClass", "CHIP8WIN - CHIP-8 Bytecode VM",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        70, 50, 530, 360, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
