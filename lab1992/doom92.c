#include <windows.h>
#include <conio.h>

/* DOOM92.EXE - Textured 16-bit 3D Raycaster with Sliding Doors & OPL3 Steps */
#define W        160
#define H        100
#define MAPW     12
#define MAPH     12
#define TEX_SZ   16

static unsigned char g_bits[W * H];
static unsigned char g_tex[5][TEX_SZ][TEX_SZ];
static unsigned char g_door[MAPH][MAPW];
static unsigned char g_doorTgt[MAPH][MAPW];

/* Player position: 256 = 1.0 tile; angle: 0..255 */
static int g_posX = 384;
static int g_posY = 384;
static int g_ang  = 24;
static int g_tick = 0;
static int g_stepCount = 0;
static int g_bob = 0;
static int g_doorTimer = 0;
static char g_hint[48] = "WASD/Arrows:Move  Space/E:Door";

/* 1=brick, 2=stone, 3=cyber-metal, 4=portal, 5=sliding door */
static unsigned char g_map[MAPH][MAPW] = {
    {1,1,1,1,2,2,2,2,3,3,3,3},
    {1,0,0,0,0,0,0,0,0,0,0,3},
    {1,0,0,0,0,5,0,2,0,3,0,3},
    {1,0,2,2,0,0,0,2,0,0,0,3},
    {1,0,2,0,0,0,0,5,0,3,0,3},
    {2,0,0,0,3,0,0,2,0,0,4,3},
    {2,0,1,0,3,0,0,2,2,5,2,2},
    {2,0,1,0,0,0,0,0,0,0,0,1},
    {1,0,1,5,1,1,0,1,0,4,0,1},
    {1,0,0,0,0,1,0,1,0,0,0,1},
    {1,0,2,0,0,0,0,0,0,2,0,1},
    {1,1,1,1,1,1,2,2,1,1,1,1}
};

/* 16-color palette (B, G, R, 0) */
static struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[16];
} g_bmi = {
    { sizeof(BITMAPINFOHEADER), W, H, 1, 8, BI_RGB, 0, 0, 0, 16, 16 },
    {
        { 14,  10,  10, 0 }, /* 0: deep fog black */
        { 22,  26, 118, 0 }, /* 1: dark brick red */
        { 38,  52, 206, 0 }, /* 2: lit brick red */
        {104, 112, 124, 0 }, /* 3: mortar / warm gray */
        { 58,  60,  66, 0 }, /* 4: dark stone */
        {134, 140, 150, 0 }, /* 5: lit stone */
        { 98,  54,  24, 0 }, /* 6: dark cyber-metal */
        {198, 144,  66, 0 }, /* 7: lit cyber-metal */
        { 52,  92,  18, 0 }, /* 8: dark portal teal */
        {196, 250,  56, 0 }, /* 9: bright portal cyan-green */
        { 20,  58, 102, 0 }, /* 10: dark door bronze */
        { 36, 156, 236, 0 }, /* 11: lit door amber */
        { 46,  42,  38, 0 }, /* 12: dark floor slate */
        { 78,  74,  70, 0 }, /* 13: mid floor slate */
        { 34,  28,  38, 0 }, /* 14: ceiling charcoal */
        {248, 248, 240, 0 }  /* 15: bright white */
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
    /* Voice 0: short percussive footstep thump */
    opl_write(0x20, 0x01);
    opl_write(0x40, 0x18);
    opl_write(0x60, 0xF5);
    opl_write(0x80, 0xF8);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x0C);
    opl_write(0x63, 0xF7);
    opl_write(0x83, 0xF8);
    opl_write(0xC0, 0x0E);
    /* Voice 1: metallic sliding door servo */
    opl_write(0x21, 0x02);
    opl_write(0x41, 0x12);
    opl_write(0x61, 0xC4);
    opl_write(0x81, 0x65);
    opl_write(0x24, 0x01);
    opl_write(0x44, 0x10);
    opl_write(0x64, 0xD3);
    opl_write(0x84, 0x64);
    opl_write(0xC1, 0x0A);
}

static void opl_step(void) {
    unsigned int fn;
    fn = (g_stepCount & 1) ? 260 : 290;
    opl_write(0xB0, 0x00);
    opl_write(0xA0, (unsigned char)(fn & 0xFF));
    opl_write(0xB0, (unsigned char)(0x20 | (1 << 2) | ((fn >> 8) & 3)));
}

static void opl_door(int opening) {
    unsigned int fn;
    fn = opening ? 420 : 310;
    opl_write(0xB1, 0x00);
    opl_write(0xA1, (unsigned char)(fn & 0xFF));
    opl_write(0xB1, (unsigned char)(0x20 | (3 << 2) | ((fn >> 8) & 3)));
    g_doorTimer = 6;
}

static void opl_silence(void) {
    opl_write(0xB0, 0x00);
    opl_write(0xB1, 0x00);
}

static void build_textures(void) {
    int y, x, dx, dy, r, h;
    for (y = 0; y < TEX_SZ; y++) {
        for (x = 0; x < TEX_SZ; x++) {
            /* 0: Brick wall (running bond + mortar) */
            if ((y & 3) == 0 || ((x + ((y >> 2) & 1) * 4) & 7) == 0) {
                g_tex[0][y][x] = 3;
            } else {
                h = (x * 13 + y * 29) & 7;
                g_tex[0][y][x] = (unsigned char)((h < 5) ? 2 : 1);
            }

            /* 1: Ashlar stone wall */
            if (y == 0 || y == 8 || (y < 8 && x == 0) || (y >= 8 && x == 8)) {
                g_tex[1][y][x] = 0;
            } else if (y == 1 || y == 9 || (y < 8 && x == 1) || (y >= 8 && x == 9)) {
                g_tex[1][y][x] = 15;
            } else {
                h = (x * 7 + y * 19 + (x ^ y)) & 7;
                g_tex[1][y][x] = (unsigned char)((h < 4) ? 5 : 4);
            }

            /* 2: Cyber-metal riveted panel */
            if (x == 0 || x == 15 || y == 0 || y == 15) {
                g_tex[2][y][x] = 0;
            } else if ((x == 2 || x == 13) && (y == 2 || y == 13)) {
                g_tex[2][y][x] = 15;
            } else if (y == 7 || y == 8) {
                g_tex[2][y][x] = (unsigned char)(((x + y) & 3) < 2 ? 11 : 0);
            } else if (x == 7 || x == 8) {
                g_tex[2][y][x] = 6;
            } else if (y == 4 && (x == 4 || x == 11)) {
                g_tex[2][y][x] = 9;
            } else {
                g_tex[2][y][x] = (unsigned char)((((x + y) & 3) == 0) ? 6 : 7);
            }

            /* 3: Portal energy ring base */
            dx = x * 2 - 15;
            dy = y * 2 - 15;
            r = dx * dx + dy * dy;
            if (x == 0 || x == 15 || y == 0 || y == 15) {
                g_tex[3][y][x] = 7;
            } else if (r < 28) {
                g_tex[3][y][x] = 15;
            } else if (r < 92) {
                g_tex[3][y][x] = 9;
            } else if (r < 176) {
                g_tex[3][y][x] = 8;
            } else {
                g_tex[3][y][x] = 6;
            }

            /* 4: Sliding blast door */
            if (x == 0 || x == 15 || y == 0 || y == 15) {
                g_tex[4][y][x] = 0;
            } else if (y >= 6 && y <= 9 && ((x + y) & 3) < 2) {
                g_tex[4][y][x] = 11;
            } else if ((x & 3) == 0) {
                g_tex[4][y][x] = 10;
            } else if (x == 12 && y == 4) {
                g_tex[4][y][x] = 9;
            } else {
                g_tex[4][y][x] = (unsigned char)((x & 1) ? 10 : 5);
            }
        }
    }
}

static unsigned char shade_color(unsigned char c, int dist, int side) {
    if (dist > 1550) return 0;
    if (dist > 1300) {
        if (c == 9 || c == 15) return 8;
        return 0;
    }
    if (dist > 1050) {
        if (c == 2 || c == 1) return 1;
        if (c == 5 || c == 3) return 4;
        if (c == 7) return 6;
        if (c == 11) return 10;
        if (c == 9) return 8;
        if (c == 15) return 4;
    }
    if (side && dist > 620) {
        if (c == 2) return 1;
        if (c == 5) return 4;
        if (c == 7) return 6;
        if (c == 11) return 10;
        if (c == 3) return 4;
        if (c == 15) return 5;
    }
    return c;
}

static void render_view(void) {
    int x, y, i;
    int px, py, mx, my;
    int bobOff;
    int rayAng, cosA, sinA;
    int rx, ry, stepX, stepY;
    int hit, side, dist, perp, cosDiff;
    int lineH, y0, y1;
    int texId, tx, ty, slideOff;
    unsigned char col;
    int midY;
    int mc, mpx, mpy;

    bobOff = g_bob ? ((g_tick & 1) ? 2 : -2) : 0;
    midY = H / 2 + bobOff;
    if (midY < 30) midY = 30;
    if (midY > 70) midY = 70;

    /* Ceiling & floor with subtle distance banding */
    for (y = 0; y < H; y++) {
        if (y < midY) {
            col = (y < midY - 22) ? 13 : ((y < midY - 10) ? 12 : 0);
        } else {
            col = (y > midY + 22) ? 14 : ((y > midY + 10) ? 4 : 0);
        }
        for (x = 0; x < W; x++) {
            g_bits[y * W + x] = col;
        }
    }

    for (x = 0; x < W; x++) {
        rayAng = g_ang + (int)(((long)(x - W / 2) * 44L) / W);
        cosA = cos_q(rayAng);
        sinA = sin_q(rayAng);
        stepX = cosA / 12;
        stepY = sinA / 12;
        if (stepX == 0 && stepY == 0) stepX = 1;

        rx = g_posX;
        ry = g_posY;
        hit = 0;
        side = 0;
        dist = 1600;
        tx = 0;
        slideOff = 0;

        for (i = 1; i < 88; i++) {
            int pmx;
            pmx = rx >> 8;
            rx += stepX;
            ry += stepY;
            mx = rx >> 8;
            my = ry >> 8;
            if (mx < 0 || mx >= MAPW || my < 0 || my >= MAPH) {
                hit = 1;
                dist = i * 21;
                break;
            }
            if (g_map[my][mx] == 5) {
                int frac;
                int localX, localY;
                side = (mx != pmx) ? 1 : 0;
                localX = rx & 255;
                localY = ry & 255;
                frac = side ? localY : localX;
                slideOff = g_door[my][mx];
                if (frac < 255 - slideOff) {
                    hit = 5;
                    dist = i * 21;
                    tx = (((frac + slideOff) & 255) >> 4) & 15;
                    break;
                }
            } else if (g_map[my][mx] != 0) {
                hit = g_map[my][mx];
                side = (mx != pmx) ? 1 : 0;
                dist = i * 21;
                tx = ((side ? ry : rx) >> 4) & 15;
                break;
            }
        }

        if (hit == 0) continue;

        /* Fisheye correction using cos(rayAng - g_ang) */
        cosDiff = cos_q(rayAng - g_ang);
        if (cosDiff < 64) cosDiff = 64;
        perp = (int)(((long)dist * (long)cosDiff) >> 8);
        if (perp < 28) perp = 28;

        lineH = (int)(((long)H * 210L) / (long)perp);
        if (lineH > H * 3) lineH = H * 3;
        y0 = midY - lineH / 2;
        y1 = y0 + lineH;
        texId = hit - 1;
        if (texId < 0 || texId > 4) texId = 0;

        for (y = y0; y < y1; y++) {
            if (y < 0 || y >= H) continue;
            ty = (int)(((long)(y - y0) * TEX_SZ) / (long)lineH);
            if (ty < 0) ty = 0;
            if (ty >= TEX_SZ) ty = TEX_SZ - 1;
            if (texId == 3) {
                /* Animate portal energy rings */
                int pdx, pdy, pr;
                pdx = tx * 2 - 15;
                pdy = ty * 2 - 15;
                pr = pdx * pdx + pdy * pdy;
                if (pr > 180) {
                    col = g_tex[3][ty][tx];
                } else {
                    col = (unsigned char)((((pr >> 4) + g_tick) & 3) == 0 ? 15 :
                          ((((pr >> 4) + g_tick) & 1) ? 9 : 8));
                }
            } else {
                col = g_tex[texId][ty][tx];
            }
            g_bits[y * W + x] = shade_color(col, perp, side);
        }
    }

    /* Minimap top-right (high y in bottom-up DIB) */
    for (my = 0; my < MAPH; my++) {
        for (mx = 0; mx < MAPW; mx++) {
            if (g_map[my][mx] == 0) mc = 0;
            else if (g_map[my][mx] == 1) mc = 2;
            else if (g_map[my][mx] == 2) mc = 5;
            else if (g_map[my][mx] == 3) mc = 7;
            else if (g_map[my][mx] == 4) mc = 9;
            else mc = (g_door[my][mx] > 180) ? 8 : 11;
            mpx = W - MAPW * 2 - 4 + mx * 2;
            mpy = H - MAPH * 2 - 4 + (MAPH - 1 - my) * 2;
            g_bits[mpy * W + mpx] = (unsigned char)mc;
            g_bits[mpy * W + mpx + 1] = (unsigned char)mc;
            g_bits[(mpy + 1) * W + mpx] = (unsigned char)mc;
            g_bits[(mpy + 1) * W + mpx + 1] = (unsigned char)mc;
        }
    }
    px = W - MAPW * 2 - 4 + (g_posX >> 8) * 2;
    py = H - MAPH * 2 - 4 + (MAPH - 1 - (g_posY >> 8)) * 2;
    if (px >= 0 && px < W - 1 && py >= 0 && py < H - 1) {
        g_bits[py * W + px] = 15;
        g_bits[py * W + px + 1] = 15;
        g_bits[(py + 1) * W + px] = 15;
        g_bits[(py + 1) * W + px + 1] = 15;
    }
}

static int cell_blocked(int tx, int ty) {
    if (tx < 0 || tx >= MAPW || ty < 0 || ty >= MAPH) return 1;
    if (g_map[ty][tx] == 0) return 0;
    if (g_map[ty][tx] == 5 && g_door[ty][tx] >= 200) return 0;
    return 1;
}

static void try_move(int dir) {
    int nx, ny;
    int moved;
    moved = 0;
    nx = g_posX + (cos_q(g_ang) * dir) / 5;
    ny = g_posY + (sin_q(g_ang) * dir) / 5;
    if (!cell_blocked(nx >> 8, g_posY >> 8)) {
        g_posX = nx;
        moved = 1;
    }
    if (!cell_blocked(g_posX >> 8, ny >> 8)) {
        g_posY = ny;
        moved = 1;
    }
    if (moved) {
        g_stepCount++;
        g_bob = 1;
        if ((g_stepCount & 1) == 0) opl_step();
    }
}

static void toggle_door(void) {
    int mx, my, bestX, bestY, bestD, d, dx, dy;
    int px, py;
    px = g_posX >> 8;
    py = g_posY >> 8;
    bestX = -1;
    bestY = -1;
    bestD = 99;
    for (my = 0; my < MAPH; my++) {
        for (mx = 0; mx < MAPW; mx++) {
            if (g_map[my][mx] == 5) {
                dx = mx - px;
                dy = my - py;
                d = dx * dx + dy * dy;
                if (d <= 10 && d < bestD) {
                    bestD = d;
                    bestX = mx;
                    bestY = my;
                }
            }
        }
    }
    if (bestX >= 0) {
        g_doorTgt[bestY][bestX] = (unsigned char)(g_doorTgt[bestY][bestX] ? 0 : 240);
        opl_door(g_doorTgt[bestY][bestX] ? 1 : 0);
        lstrcpy(g_hint, g_doorTgt[bestY][bestX] ? "Door OPENING..." : "Door CLOSING...");
    } else {
        lstrcpy(g_hint, "Move closer to amber door + Space/E");
    }
}

static void update_doors(void) {
    int mx, my;
    for (my = 0; my < MAPH; my++) {
        for (mx = 0; mx < MAPW; mx++) {
            if (g_map[my][mx] == 5) {
                if (g_door[my][mx] < g_doorTgt[my][mx]) {
                    if (g_door[my][mx] + 24 >= g_doorTgt[my][mx]) g_door[my][mx] = g_doorTgt[my][mx];
                    else g_door[my][mx] = (unsigned char)(g_door[my][mx] + 24);
                } else if (g_door[my][mx] > g_doorTgt[my][mx]) {
                    if (g_door[my][mx] <= g_doorTgt[my][mx] + 24) g_door[my][mx] = g_doorTgt[my][mx];
                    else g_door[my][mx] = (unsigned char)(g_door[my][mx] - 24);
                }
            }
        }
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    switch (msg) {
    case WM_CREATE:
        build_textures();
        opl_init();
        render_view();
        SetTimer(hWnd, 1, 80, NULL);
        return 0;
    case WM_TIMER:
        g_tick++;
        g_bob = 0;
        if (g_doorTimer > 0) {
            g_doorTimer--;
            if (g_doorTimer == 0) opl_write(0xB1, 0x00);
        }
        update_doors();
        render_view();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_LEFT || wParam == 'A') g_ang = (g_ang - 6) & 255;
        else if (wParam == VK_RIGHT || wParam == 'D') g_ang = (g_ang + 6) & 255;
        else if (wParam == VK_UP || wParam == 'W') try_move(1);
        else if (wParam == VK_DOWN || wParam == 'S') try_move(-1);
        else if (wParam == VK_SPACE || wParam == 'E') toggle_door();
        render_view();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        StretchDIBits(hdc, 0, 0, rc.right, rc.bottom, 0, 0, W, H,
                      g_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 0));
        TextOut(hdc, 6, 4, g_hint, lstrlen(g_hint));
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        opl_silence();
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
    wc.lpszClassName = "Doom92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Doom92Class", "DOOM92 Textured 3D Engine",
        WS_OVERLAPPEDWINDOW, 30, 30, 380, 270, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
