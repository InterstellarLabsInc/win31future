#include <windows.h>

/* VOXEL92.EXE - Comanche-Style 3D Voxel Heightfield Terrain Flyover */
#define W       160
#define H       100
#define TSIZE   64
#define TMASK   63

static unsigned char g_bits[W * H];
static unsigned char g_hmap[TSIZE * TSIZE];
static unsigned char g_ybuf[W];

/* Camera in 24.8 fixed point */
static long g_camX = 8192L;
static long g_camY = 8192L;
static int  g_camH = 128;
static int  g_ang  = 0; /* 0..255 */
static int  g_auto = 1;
static int  g_tick = 0;

/* 16-color Comanche canyon/alpine palette (B, G, R, 0) */
static struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[16];
} g_bmi = {
    { sizeof(BITMAPINFOHEADER), W, H, 1, 8, BI_RGB, 0, 0, 0, 16, 16 },
    {
        { 92,  38,  12, 0 }, /* 0: deep water */
        {188, 112,  36, 0 }, /* 1: bright water */
        { 96, 152, 178, 0 }, /* 2: shoreline sand */
        { 26,  70,  22, 0 }, /* 3: dark valley grass */
        { 42, 128,  48, 0 }, /* 4: sunlit grass */
        { 20,  56,  18, 0 }, /* 5: pine forest */
        { 52, 120,  96, 0 }, /* 6: highland olive */
        { 46,  54,  68, 0 }, /* 7: dark cliff rock */
        { 72, 102, 140, 0 }, /* 8: mid sandstone */
        { 96, 148, 192, 0 }, /* 9: sunlit ochre peak */
        {192, 176, 164, 0 }, /* 10: shaded snow */
        {248, 248, 248, 0 }, /* 11: bright snow */
        {138,  60,  20, 0 }, /* 12: deep zenith sky */
        {208, 140,  76, 0 }, /* 13: mid sky blue */
        {234, 196, 156, 0 }, /* 14: horizon haze */
        {222, 232, 242, 0 }  /* 15: bright mist */
    }
};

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

static void generate_terrain(void) {
    int y, x, v;
    int s1, s2, s3, s4, ridge;
    for (y = 0; y < TSIZE; y++) {
        for (x = 0; x < TSIZE; x++) {
            s1 = sin_q(x * 4) + cos_q(y * 4);
            s2 = sin_q((x + y) * 8) / 2;
            s3 = cos_q((x - y) * 8) / 2;
            s4 = sin_q(x * 16 + y * 8) / 4;
            ridge = (int)(((long)sin_q(x * 12) * (long)cos_q(y * 12)) >> 8);
            v = 68 + (int)(((long)s1 * 34L) >> 8) + (int)(((long)s2 * 22L) >> 8)
                + (int)(((long)s3 * 18L) >> 8) + (int)(((long)s4 * 14L) >> 8)
                + (int)(((long)ridge * 26L) >> 8);
            /* Carve a central river valley */
            if (x > 26 && x < 38) {
                int dv;
                dv = x - 32;
                if (dv < 0) dv = -dv;
                v -= (6 - dv) * 9;
            }
            if (v < 24) v = 24;
            if (v > 180) v = 180;
            g_hmap[y * TSIZE + x] = (unsigned char)v;
        }
    }
}

static unsigned char terrain_color(int tx, int ty, int h, int z, int x) {
    int hl, hr, slope;
    unsigned char col;
    hl = g_hmap[ty * TSIZE + ((tx - 1) & TMASK)];
    hr = g_hmap[ty * TSIZE + ((tx + 1) & TMASK)];
    slope = hr - hl;

    if (h <= 32) {
        col = (unsigned char)(((tx + ty + g_tick) & 3) == 0 ? 1 : 0);
    } else if (h <= 40) {
        col = 2;
    } else if (h <= 64) {
        col = (unsigned char)((slope > 2) ? 4 : ((slope < -2) ? 5 : 3));
    } else if (h <= 88) {
        col = (unsigned char)((slope > 3) ? 6 : 5);
    } else if (h <= 118) {
        col = (unsigned char)((slope > 4) ? 9 : ((slope < -3) ? 7 : 8));
    } else if (h <= 140) {
        col = (unsigned char)((slope > 2) ? 10 : 7);
    } else {
        col = (unsigned char)((slope >= 0) ? 11 : 10);
    }

    /* Horizon atmospheric fog blend using checkerboard dither */
    if (z > 58) {
        return 14;
    } else if (z > 48) {
        if (((x + z) & 1) == 0) return 14;
    } else if (z > 40) {
        if (((x + z) & 3) == 0) return 15;
    }
    return col;
}

static void render_voxels(void) {
    int x, y, z, dz;
    int horizon;
    int cosA, sinA;
    long pleftX, pleftY, prightX, prightY;
    long dx, dy, px, py;
    int tx, ty, h, sy, topY;
    unsigned char col;
    int band;

    horizon = 58;

    /* Fill sky gradient (bottom-up DIB: y=H-1 is top) */
    for (y = 0; y < H; y++) {
        band = y;
        for (x = 0; x < W; x++) {
            if (band >= 86) {
                col = 12;
            } else if (band >= 78) {
                col = (unsigned char)((((x + y) & 1) == 0) ? 12 : 13);
            } else if (band >= 66) {
                col = 13;
            } else if (band >= 56) {
                col = (unsigned char)((((x + y) & 1) == 0) ? 13 : 14);
            } else {
                col = 14;
            }
            g_bits[y * W + x] = col;
        }
    }

    for (x = 0; x < W; x++) g_ybuf[x] = 0;

    cosA = cos_q(g_ang);
    sinA = sin_q(g_ang);

    /* Front-to-back heightfield ray projection */
    dz = 1;
    for (z = 4; z < 68; z += dz) {
        if (z > 24) dz = 2;
        if (z > 44) dz = 3;

        /* FOV cone endpoints at depth z */
        pleftX  = g_camX + (long)z * (long)(cosA + sinA);
        pleftY  = g_camY + (long)z * (long)(sinA - cosA);
        prightX = g_camX + (long)z * (long)(cosA - sinA);
        prightY = g_camY + (long)z * (long)(sinA + cosA);

        dx = (prightX - pleftX) / W;
        dy = (prightY - pleftY) / W;
        px = pleftX;
        py = pleftY;

        for (x = 0; x < W; x++) {
            tx = (int)((px >> 8) & TMASK);
            ty = (int)((py >> 8) & TMASK);
            h = g_hmap[ty * TSIZE + tx];
            if (h < 30) h = 30; /* flat water level */

            sy = horizon + (int)(((long)(h - g_camH) * 28L) / (long)z);
            if (sy > H - 1) sy = H - 1;
            topY = g_ybuf[x];
            if (sy > topY) {
                col = terrain_color(tx, ty, h, z, x);
                for (y = topY; y < sy; y++) {
                    g_bits[y * W + x] = col;
                }
                g_ybuf[x] = (unsigned char)sy;
            }
            px += dx;
            py += dy;
        }
    }
}

static void step_camera(int speed) {
    int ground, tx, ty;
    g_camX += (long)cos_q(g_ang) * (long)speed;
    g_camY += (long)sin_q(g_ang) * (long)speed;
    tx = (int)((g_camX >> 8) & TMASK);
    ty = (int)((g_camY >> 8) & TMASK);
    ground = g_hmap[ty * TSIZE + tx] + 24;
    if (g_camH < ground) g_camH = ground;
    if (g_camH > 195) g_camH = 195;
}

static const char *compass_name(int ang) {
    static const char *dirs[8] = {
        "E", "SE", "S", "SW", "W", "NW", "N", "NE"
    };
    return dirs[((ang + 16) >> 5) & 7];
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    char hud[64];
    int deg;
    switch (msg) {
    case WM_CREATE:
        generate_terrain();
        step_camera(0);
        render_voxels();
        SetTimer(hWnd, 1, 75, NULL);
        return 0;
    case WM_TIMER:
        g_tick++;
        if (g_auto) {
            if ((g_tick & 7) == 0) g_ang = (g_ang + 1) & 255;
            step_camera(1);
        }
        render_voxels();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_LEFT || wParam == 'A') { g_auto = 0; g_ang = (g_ang - 6) & 255; }
        else if (wParam == VK_RIGHT || wParam == 'D') { g_auto = 0; g_ang = (g_ang + 6) & 255; }
        else if (wParam == VK_UP || wParam == 'W') { g_auto = 0; step_camera(2); }
        else if (wParam == VK_DOWN || wParam == 'S') { g_auto = 0; step_camera(-2); }
        else if (wParam == 'Q' || wParam == VK_PRIOR) g_camH += 6;
        else if (wParam == 'E' || wParam == VK_NEXT) g_camH -= 6;
        else if (wParam == VK_SPACE) g_auto = !g_auto;
        if (g_camH < 48) g_camH = 48;
        if (g_camH > 200) g_camH = 200;
        render_voxels();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        StretchDIBits(hdc, 0, 0, rc.right, rc.bottom, 0, 0, W, H,
                      g_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 240, 120));
        deg = (int)(((long)g_ang * 360L) / 256L);
        wsprintf(hud, "HDG %s %d%c  ALT %d  %s",
                 (LPSTR)compass_name(g_ang), deg, 176, g_camH,
                 (LPSTR)(g_auto ? "AUTO" : "MAN"));
        TextOut(hdc, 6, 4, hud, lstrlen(hud));
        TextOut(hdc, 6, rc.bottom - 18, "Arrows/WASD:Fly  Q/E:Alt  Space:Auto", 36);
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
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Voxel92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Voxel92Class", "VOXEL92 Comanche Terrain",
        WS_OVERLAPPEDWINDOW, 420, 30, 380, 270, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
