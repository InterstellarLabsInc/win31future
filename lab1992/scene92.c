#include <windows.h>

/* SCENE92.EXE - Classic 90s Demoscene Megapack (5 Effects!) */
#define W        160
#define H        100
#define BAR_H    26
#define N_STARS  64

#define FX_FIRE   0
#define FX_COPPER 1
#define FX_ROTO   2
#define FX_TUNNEL 3
#define FX_PLASMA 4
#define FX_COUNT  5

#define ID_BTN0   300
#define ID_NEXT   305

typedef struct {
    int x, y, z;
} Star;

static unsigned char g_bits[W * H];
static Star g_stars[N_STARS];
static HINSTANCE g_hInst;
static int g_fx = FX_FIRE;
static int g_tick = 0;
static DWORD g_seed = 0x1992BEEFL;

static struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[16];
} g_bmi = {
    { sizeof(BITMAPINFOHEADER), W, H, 1, 8, BI_RGB, 0, 0, 0, 16, 16 },
    { {0,0,0,0} }
};

static unsigned int rnd(void) {
    g_seed = g_seed * 1103515245L + 12345L;
    return (unsigned int)((g_seed >> 16) & 0x7FFF);
}

static int sin_q(int a) {
    static int q[17] = {
        0, 25, 50, 74, 98, 120, 142, 162, 181,
        197, 212, 225, 236, 245, 251, 255, 256
    };
    int idx;
    idx = ((a >> 2) % 64 + 64) % 64;
    if (idx <= 16) return q[idx];
    if (idx <= 32) return q[32 - idx];
    if (idx <= 48) return -q[idx - 32];
    return -q[64 - idx];
}

static int cos_q(int a) {
    return sin_q(a + 64);
}

static void set_pal(int i, int r, int g, int b) {
    g_bmi.bmiColors[i].rgbRed = (BYTE)r;
    g_bmi.bmiColors[i].rgbGreen = (BYTE)g;
    g_bmi.bmiColors[i].rgbBlue = (BYTE)b;
    g_bmi.bmiColors[i].rgbReserved = 0;
}

static void load_palette(int fx) {
    int i, ph;
    if (fx == FX_FIRE) {
        set_pal( 0,   8,   0,   0);
        set_pal( 1,  32,   8,   0);
        set_pal( 2,  72,  12,   0);
        set_pal( 3, 112,  16,   0);
        set_pal( 4, 156,  28,   0);
        set_pal( 5, 192,  48,   0);
        set_pal( 6, 224,  76,   0);
        set_pal( 7, 240, 108,   4);
        set_pal( 8, 248, 140,   8);
        set_pal( 9, 252, 172,  16);
        set_pal(10, 255, 200,  36);
        set_pal(11, 255, 224,  76);
        set_pal(12, 255, 240, 128);
        set_pal(13, 255, 248, 180);
        set_pal(14, 255, 252, 224);
        set_pal(15, 255, 255, 255);
    } else if (fx == FX_COPPER) {
        set_pal( 0,   8,   8,  20);
        set_pal( 1,  48,  12,  12);
        set_pal( 2, 140,  28,  28);
        set_pal( 3, 232,  72,  60);
        set_pal( 4, 255, 228, 220);
        set_pal( 5,  12,  40,  64);
        set_pal( 6,  24, 128, 168);
        set_pal( 7,  64, 220, 240);
        set_pal( 8, 228, 255, 255);
        set_pal( 9,  48,  32,   8);
        set_pal(10, 148, 100,  16);
        set_pal(11, 244, 196,  44);
        set_pal(12, 255, 252, 208);
        set_pal(13,  20,  20,  44);
        set_pal(14,  88,  32, 128);
        set_pal(15, 220, 120, 255);
    } else if (fx == FX_ROTO) {
        set_pal( 0,  16,  12,  36);
        set_pal( 1,  32,  24,  76);
        set_pal( 2,  52,  40, 124);
        set_pal( 3,  24, 124, 180);
        set_pal( 4,  48, 208, 224);
        set_pal( 5, 196, 252, 255);
        set_pal( 6, 176,  32, 104);
        set_pal( 7, 244,  88, 156);
        set_pal( 8, 252, 192,  48);
        set_pal( 9, 255, 244, 140);
        set_pal(10,  28, 148,  84);
        set_pal(11,  84, 232, 128);
        set_pal(12,  80,  72, 112);
        set_pal(13, 140, 136, 176);
        set_pal(14, 220, 220, 240);
        set_pal(15, 255, 255, 255);
    } else if (fx == FX_TUNNEL) {
        set_pal( 0,   4,   4,  12);
        set_pal( 1,  12,   8,  32);
        set_pal( 2,  20,  16,  64);
        set_pal( 3,  24,  32, 104);
        set_pal( 4,  28,  56, 148);
        set_pal( 5,  32,  88, 192);
        set_pal( 6,  40, 124, 224);
        set_pal( 7,  64, 160, 244);
        set_pal( 8,  96, 196, 255);
        set_pal( 9, 136, 220, 255);
        set_pal(10, 176, 236, 255);
        set_pal(11, 208, 244, 255);
        set_pal(12, 232, 250, 255);
        set_pal(13, 255, 196, 255);
        set_pal(14, 255, 232, 180);
        set_pal(15, 255, 255, 255);
    } else {
        for (i = 0; i < 16; i++) {
            ph = (i * 16 + g_tick * 4) & 255;
            set_pal(i,
                (sin_q(ph) + 256) >> 1,
                (sin_q(ph + 85) + 256) >> 1,
                (sin_q(ph + 170) + 256) >> 1);
        }
    }
}

static void init_stars(void) {
    int i;
    for (i = 0; i < N_STARS; i++) {
        g_stars[i].x = (int)(rnd() % 640) - 320;
        g_stars[i].y = (int)(rnd() % 400) - 200;
        g_stars[i].z = 16 + (int)(rnd() % 240);
    }
}

static void init_effect(int fx) {
    int i, x;
    g_fx = fx % FX_COUNT;
    load_palette(g_fx);
    for (i = 0; i < W * H; i++) g_bits[i] = 0;
    if (g_fx == FX_FIRE) {
        for (x = 0; x < W; x++) g_bits[x] = 15;
    } else if (g_fx == FX_TUNNEL) {
        init_stars();
    }
}

static void fx_fire(void) {
    int x, y, dx, nx, src, heat;
    /* Keep hot ember bed alive along bottom row */
    for (x = 0; x < W; x++) {
        g_bits[x] = (unsigned char)(((rnd() & 7) == 0) ? 13 : 15);
    }
    for (y = 1; y < H; y++) {
        for (x = 0; x < W; x++) {
            src = g_bits[(y - 1) * W + x];
            dx = (int)(rnd() % 3) - 1;
            nx = x + dx;
            if (nx < 0) nx = 0;
            if (nx >= W) nx = W - 1;
            heat = src - (((rnd() & 3) == 0) ? 1 : 0);
            if (heat > 2 && (rnd() % 11) == 0) heat--;
            if (heat < 0) heat = 0;
            g_bits[y * W + nx] = (unsigned char)heat;
        }
    }
}

static void fx_copper(void) {
    int x, y, b, cy, d, idx;
    int barBase[4];
    int barCol[4];
    unsigned char col;

    /* Scanline raster backdrop with subtle metallic grid */
    for (y = 0; y < H; y++) {
        col = (unsigned char)(((y + g_tick) & 7) == 0 ? 13 : 0);
        for (x = 0; x < W; x++) g_bits[y * W + x] = col;
    }

    barBase[0] = 50 + (int)(((long)sin_q(g_tick * 5) * 32L) >> 8);
    barBase[1] = 50 + (int)(((long)sin_q(g_tick * 5 + 48) * 32L) >> 8);
    barBase[2] = 50 + (int)(((long)sin_q(g_tick * 5 + 96) * 32L) >> 8);
    barBase[3] = 50 + (int)(((long)sin_q(g_tick * 4 + 160) * 30L) >> 8);

    barCol[0] = 1;   /* crimson */
    barCol[1] = 5;   /* cyan */
    barCol[2] = 9;   /* gold */
    barCol[3] = 14;  /* magenta */

    for (b = 0; b < 4; b++) {
        cy = barBase[b];
        for (d = -8; d <= 8; d++) {
            y = cy + d;
            if (y < 0 || y >= H) continue;
            if (b == 3) {
                idx = (d >= -2 && d <= 2) ? 15 : 14;
            } else {
                int ad;
                ad = d < 0 ? -d : d;
                if (ad <= 1) idx = barCol[b] + 3;
                else if (ad <= 3) idx = barCol[b] + 2;
                else if (ad <= 6) idx = barCol[b] + 1;
                else idx = barCol[b];
            }
            for (x = 0; x < W; x++) {
                g_bits[y * W + x] = (unsigned char)idx;
            }
        }
    }
}

static void fx_roto(void) {
    int x, y, ang, zoom, ca, sa;
    int tx, ty, xorv;
    long du, dv, u, v, ru, rv;
    unsigned char col;

    ang = g_tick * 3;
    zoom = 160 + (int)(((long)sin_q(g_tick * 4) * 90L) >> 8);
    ca = (int)(((long)cos_q(ang) * zoom) >> 8);
    sa = (int)(((long)sin_q(ang) * zoom) >> 8);

    du = (long)ca;
    dv = (long)sa;
    for (y = 0; y < H; y++) {
        ru = (long)(-sa) * (long)(y - H / 2) - (long)ca * (long)(W / 2);
        rv = (long)ca * (long)(y - H / 2) - (long)sa * (long)(W / 2);
        u = ru;
        v = rv;
        for (x = 0; x < W; x++) {
            tx = (int)(u >> 8) & 31;
            ty = (int)(v >> 8) & 31;
            xorv = (tx ^ ty) & 31;
            if (((tx >> 4) ^ (ty >> 4)) & 1) {
                col = (unsigned char)(3 + (xorv >> 3) % 3);
                if (tx == 0 || ty == 0) col = 5;
            } else {
                col = (unsigned char)(6 + ((xorv >> 3) & 3));
                if (tx == 15 || ty == 15) col = 15;
            }
            g_bits[y * W + x] = col;
            u += du;
            v += dv;
        }
    }
}

static void put_px(int x, int y, unsigned char col) {
    if (x >= 0 && x < W && y >= 0 && y < H) {
        if (col > g_bits[y * W + x]) g_bits[y * W + x] = col;
    }
}

static void fx_tunnel(void) {
    int i, x, y, r, z, sx, sy, px, py, cx, cy;
    unsigned char col;

    /* Fade frame buffer toward deep space */
    for (i = 0; i < W * H; i++) {
        if (g_bits[i] > 2) g_bits[i] = (unsigned char)(g_bits[i] - 2);
        else g_bits[i] = 0;
    }

    cx = W / 2 + (int)(((long)sin_q(g_tick * 3) * 18L) >> 8);
    cy = H / 2 + (int)(((long)cos_q(g_tick * 4) * 12L) >> 8);

    /* Expanding warped perspective tunnel rings */
    for (r = 0; r < 9; r++) {
        z = ((r * 28 - g_tick * 4) % 252 + 252) % 252 + 12;
        col = (unsigned char)(15 - (z / 18));
        if (col < 1) col = 1;
        if (col > 15) col = 15;
        for (i = 0; i < 32; i++) {
            int a, rad;
            a = i * 8 + (r * 6);
            rad = 2200 / z;
            sx = cx + (int)(((long)cos_q(a) * rad) >> 8);
            sy = cy + (int)(((long)sin_q(a) * rad * 3L) >> 10);
            put_px(sx, sy, col);
            put_px(sx + 1, sy, col);
        }
    }

    /* Racing hyperspace star streaks */
    for (i = 0; i < N_STARS; i++) {
        px = cx + (int)(((long)g_stars[i].x * 48L) / g_stars[i].z);
        py = cy + (int)(((long)g_stars[i].y * 38L) / g_stars[i].z);
        g_stars[i].z -= 10;
        if (g_stars[i].z < 12) {
            g_stars[i].x = (int)(rnd() % 640) - 320;
            g_stars[i].y = (int)(rnd() % 400) - 200;
            g_stars[i].z = 240;
            continue;
        }
        sx = cx + (int)(((long)g_stars[i].x * 48L) / g_stars[i].z);
        sy = cy + (int)(((long)g_stars[i].y * 38L) / g_stars[i].z);
        col = (unsigned char)(15 - (g_stars[i].z / 18));
        if (col < 3) col = 3;
        if (col > 15) col = 15;
        put_px(px, py, (unsigned char)(col > 4 ? col - 4 : 1));
        put_px((px + sx) / 2, (py + sy) / 2, (unsigned char)(col > 2 ? col - 2 : 1));
        put_px(sx, sy, col);
        if (g_stars[i].z < 90) {
            x = sx; y = sy;
            put_px(x + 1, y, 15);
        }
    }
}

static void fx_plasma(void) {
    int x, y, v, t1, t2, t3;
    t1 = g_tick * 4;
    t2 = g_tick * 3;
    t3 = g_tick * 5;
    load_palette(FX_PLASMA);
    for (y = 0; y < H; y++) {
        int sy;
        sy = sin_q(y * 5 + t2);
        for (x = 0; x < W; x++) {
            v = sin_q(x * 4 + t1) + sy + sin_q((x + y) * 3 + t3);
            /* Map -768..768 to 0..15 with checkerboard dither */
            v = (v + 768) / 96;
            if (((x + y) & 1) && v < 15) v++;
            if (v < 0) v = 0;
            if (v > 15) v = 15;
            g_bits[y * W + x] = (unsigned char)v;
        }
    }
}

static const char *fx_title(int fx) {
    static const char *names[FX_COUNT] = {
        "1/5 DOOM Fire",
        "2/5 Copper Bars",
        "3/5 Rotozoomer",
        "4/5 Hyperspace Tunnel",
        "5/5 Real-Time Plasma"
    };
    return names[fx % FX_COUNT];
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    const char *lbl;
    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Fire",   WS_CHILD | WS_VISIBLE,   4, 3, 46, 20, hWnd, (HMENU)(ID_BTN0 + 0), g_hInst, NULL);
        CreateWindow("BUTTON", "Copper", WS_CHILD | WS_VISIBLE,  52, 3, 56, 20, hWnd, (HMENU)(ID_BTN0 + 1), g_hInst, NULL);
        CreateWindow("BUTTON", "Roto",   WS_CHILD | WS_VISIBLE, 110, 3, 46, 20, hWnd, (HMENU)(ID_BTN0 + 2), g_hInst, NULL);
        CreateWindow("BUTTON", "Tunnel", WS_CHILD | WS_VISIBLE, 158, 3, 54, 20, hWnd, (HMENU)(ID_BTN0 + 3), g_hInst, NULL);
        CreateWindow("BUTTON", "Plasma", WS_CHILD | WS_VISIBLE, 214, 3, 56, 20, hWnd, (HMENU)(ID_BTN0 + 4), g_hInst, NULL);
        CreateWindow("BUTTON", "Next>",  WS_CHILD | WS_VISIBLE, 272, 3, 52, 20, hWnd, (HMENU)ID_NEXT,       g_hInst, NULL);
        init_effect(FX_FIRE);
        SetTimer(hWnd, 1, 50, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam >= ID_BTN0 && wParam < ID_BTN0 + FX_COUNT) {
            init_effect((int)(wParam - ID_BTN0));
        } else if (wParam == ID_NEXT) {
            init_effect((g_fx + 1) % FX_COUNT);
        }
        SetFocus(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        if ((int)(short)HIWORD(lParam) >= BAR_H) {
            init_effect((g_fx + 1) % FX_COUNT);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_SPACE || wParam == VK_RIGHT) {
            init_effect((g_fx + 1) % FX_COUNT);
        } else if (wParam == VK_LEFT) {
            init_effect((g_fx + FX_COUNT - 1) % FX_COUNT);
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_TIMER:
        g_tick++;
        switch (g_fx) {
        case FX_FIRE:   fx_fire(); break;
        case FX_COPPER: fx_copper(); break;
        case FX_ROTO:   fx_roto(); break;
        case FX_TUNNEL: fx_tunnel(); break;
        case FX_PLASMA: fx_plasma(); break;
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        StretchDIBits(hdc, 0, BAR_H, rc.right, rc.bottom - BAR_H, 0, 0, W, H,
                      g_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        lbl = fx_title(g_fx);
        TextOut(hdc, 6, BAR_H + 4, lbl, lstrlen(lbl));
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
    wc.hbrBackground = (HBRUSH)GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Scene92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Scene92Class", "SCENE92 Demoscene Megapack",
        WS_OVERLAPPEDWINDOW, 160, 120, 350, 265, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
