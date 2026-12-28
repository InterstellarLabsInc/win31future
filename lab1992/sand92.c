#include <windows.h>

/* SAND92.EXE - Real-Time Falling Sand Powder Toy Cellular Automata */
#define W       160
#define H       100
#define BAR_H   28

#define ID_SAND  201
#define ID_WATER 202
#define ID_FIRE  203
#define ID_WOOD  204
#define ID_STONE 205
#define ID_ERASE 206
#define ID_CLEAR 207
#define ID_SIZE  208

/* Material palette indices (0..15; high bit 0x80 used as step-moved flag) */
#define C_EMPTY  0
#define C_SAND1  1
#define C_SAND2  2
#define C_WATER1 3
#define C_WATER2 4
#define C_FIRE1  5
#define C_FIRE2  6
#define C_FIRE3  7
#define C_SMOKE1 8
#define C_SMOKE2 9
#define C_WOOD1  10
#define C_WOOD2  11
#define C_STONE1 12
#define C_STONE2 13
#define C_STEAM  14
#define C_SPARK  15

static unsigned char g_bits[W * H];
static HINSTANCE g_hInst;
static int g_tool = ID_SAND;
static int g_brush = 3;
static int g_drawing = 0;
static int g_eraseDrag = 0;
static int g_lastX = -1;
static int g_lastY = -1;
static int g_frame = 0;
static DWORD g_seed = 0x5A1D1992L;

/* 16-color powder toy palette (B, G, R, 0) */
static struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[16];
} g_bmi = {
    { sizeof(BITMAPINFOHEADER), W, H, 1, 8, BI_RGB, 0, 0, 0, 16, 16 },
    {
        {  20,  14,  14, 0 }, /* 0: empty dark backdrop */
        {  64, 200, 236, 0 }, /* 1: sand light gold */
        {  38, 152, 202, 0 }, /* 2: sand deep ochre */
        { 240, 138,  36, 0 }, /* 3: water light blue */
        { 204,  96,  20, 0 }, /* 4: water deep blue */
        { 100, 244, 255, 0 }, /* 5: fire yellow-white */
        {  24, 140, 255, 0 }, /* 6: fire orange */
        {  16,  52, 216, 0 }, /* 7: fire crimson */
        { 126, 122, 118, 0 }, /* 8: smoke light gray */
        {  72,  68,  64, 0 }, /* 9: smoke dark gray */
        {  28,  74, 132, 0 }, /* 10: wood light brown */
        {  18,  48,  94, 0 }, /* 11: wood bark brown */
        { 158, 162, 168, 0 }, /* 12: stone light gray */
        {  96, 100, 106, 0 }, /* 13: stone dark gray */
        { 228, 220, 206, 0 }, /* 14: steam pale mist */
        { 180, 255, 255, 0 }  /* 15: bright spark */
    }
};

static unsigned int rnd(void) {
    g_seed = g_seed * 1103515245L + 12345L;
    return (unsigned int)((g_seed >> 16) & 0x7FFF);
}

static int is_sand(unsigned char c)  { return (c == C_SAND1 || c == C_SAND2); }
static int is_water(unsigned char c) { return (c == C_WATER1 || c == C_WATER2); }
static int is_fire(unsigned char c)  { return (c == C_FIRE1 || c == C_FIRE2 || c == C_FIRE3 || c == C_SPARK); }
static int is_smoke(unsigned char c) { return (c == C_SMOKE1 || c == C_SMOKE2 || c == C_STEAM); }
static int is_wood(unsigned char c)  { return (c == C_WOOD1 || c == C_WOOD2); }

static unsigned char tool_pixel(int tool) {
    switch (tool) {
    case ID_SAND:  return (unsigned char)((rnd() & 1) ? C_SAND1 : C_SAND2);
    case ID_WATER: return (unsigned char)((rnd() & 1) ? C_WATER1 : C_WATER2);
    case ID_FIRE:  return (unsigned char)((rnd() % 3 == 0) ? C_FIRE1 : C_FIRE2);
    case ID_WOOD:  return (unsigned char)((rnd() & 1) ? C_WOOD1 : C_WOOD2);
    case ID_STONE: return (unsigned char)((rnd() & 1) ? C_STONE1 : C_STONE2);
    default:       return C_EMPTY;
    }
}

static void stamp_circle(int cx, int cy, int tool) {
    int dy, dx, px, py;
    unsigned char v;
    for (dy = -g_brush; dy <= g_brush; dy++) {
        for (dx = -g_brush; dx <= g_brush; dx++) {
            if (dx * dx + dy * dy <= g_brush * g_brush) {
                px = cx + dx;
                py = cy + dy;
                if (px >= 0 && px < W && py >= 0 && py < H) {
                    if (tool == ID_SAND || tool == ID_WATER || tool == ID_FIRE) {
                        if ((rnd() & 1) && g_brush > 1) continue;
                    }
                    v = tool_pixel(tool);
                    if (tool == ID_ERASE || tool == ID_WOOD || tool == ID_STONE || g_bits[py * W + px] == C_EMPTY || tool == ID_FIRE) {
                        g_bits[py * W + px] = v;
                    }
                }
            }
        }
    }
}

static void paint_line(int x0, int y0, int x1, int y1, int tool) {
    int dx, dy, steps, i, px, py;
    dx = x1 - x0;
    dy = y1 - y0;
    steps = (dx < 0 ? -dx : dx);
    if ((dy < 0 ? -dy : dy) > steps) steps = (dy < 0 ? -dy : dy);
    if (steps < 1) steps = 1;
    for (i = 0; i <= steps; i++) {
        px = x0 + (int)(((long)dx * i) / steps);
        py = y0 + (int)(((long)dy * i) / steps);
        stamp_circle(px, py, tool);
    }
}

static void seed_scene(void) {
    int x, y;
    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) g_bits[y * W + x] = C_EMPTY;
    }
    /* Stone floor tray */
    for (x = 12; x < W - 12; x++) {
        g_bits[6 * W + x] = (unsigned char)((x & 1) ? C_STONE1 : C_STONE2);
        g_bits[7 * W + x] = (unsigned char)((x & 1) ? C_STONE2 : C_STONE1);
    }
    /* Left wooden cup filled with water */
    for (y = 8; y < 32; y++) {
        g_bits[y * W + 18] = C_WOOD1;
        g_bits[y * W + 19] = C_WOOD2;
        g_bits[y * W + 56] = C_WOOD1;
        g_bits[y * W + 57] = C_WOOD2;
    }
    for (x = 18; x <= 57; x++) {
        g_bits[8 * W + x] = C_WOOD1;
        g_bits[9 * W + x] = C_WOOD2;
    }
    for (y = 10; y < 26; y++) {
        for (x = 20; x < 56; x++) {
            g_bits[y * W + x] = (unsigned char)((rnd() & 1) ? C_WATER1 : C_WATER2);
        }
    }
    /* Diagonal stone funnel guiding falling sand */
    for (x = 0; x < 28; x++) {
        g_bits[(58 - x / 2) * W + (66 + x)] = C_STONE1;
        g_bits[(57 - x / 2) * W + (66 + x)] = C_STONE2;
        g_bits[(58 - x / 2) * W + (128 - x)] = C_STONE1;
        g_bits[(57 - x / 2) * W + (128 - x)] = C_STONE2;
    }
    /* Campfire log pile on right */
    for (y = 8; y < 14; y++) {
        for (x = 106; x < 140; x++) {
            g_bits[y * W + x] = (unsigned char)(((x + y) & 1) ? C_WOOD1 : C_WOOD2);
        }
    }
    for (x = 112; x < 134; x++) {
        g_bits[14 * W + x] = (unsigned char)((rnd() & 1) ? C_FIRE1 : C_FIRE2);
    }
    /* Sand pile above funnel */
    for (y = 66; y < 86; y++) {
        for (x = 84; x < 110; x++) {
            if ((rnd() % 3) != 0) {
                g_bits[y * W + x] = (unsigned char)((rnd() & 1) ? C_SAND1 : C_SAND2);
            }
        }
    }
}

static void swap_cells(int i1, int i2) {
    unsigned char tmp;
    tmp = g_bits[i1];
    g_bits[i1] = (unsigned char)(g_bits[i2] | 0x80);
    g_bits[i2] = (unsigned char)(tmp | 0x80);
}

static void step_world(void) {
    int y, x, xi, dir, idx, nx, ny, nidx;
    unsigned char c, below;
    int flip;

    flip = g_frame & 1;

    /* Scan bottom-to-top (y=0 is bottom row in bottom-up DIB) */
    for (y = 0; y < H; y++) {
        for (xi = 0; xi < W; xi++) {
            x = flip ? (W - 1 - xi) : xi;
            idx = y * W + x;
            c = g_bits[idx];
            if (c == C_EMPTY || (c & 0x80)) continue;

            if (is_sand(c)) {
                if (y > 0) {
                    below = (unsigned char)(g_bits[(y - 1) * W + x] & 0x7F);
                    if (below == C_EMPTY || is_water(below) || is_smoke(below)) {
                        swap_cells(idx, (y - 1) * W + x);
                        continue;
                    }
                    dir = (rnd() & 1) ? 1 : -1;
                    nx = x + dir;
                    if (nx >= 0 && nx < W) {
                        below = (unsigned char)(g_bits[(y - 1) * W + nx] & 0x7F);
                        if (below == C_EMPTY || is_water(below) || is_smoke(below)) {
                            swap_cells(idx, (y - 1) * W + nx);
                            continue;
                        }
                    }
                    nx = x - dir;
                    if (nx >= 0 && nx < W) {
                        below = (unsigned char)(g_bits[(y - 1) * W + nx] & 0x7F);
                        if (below == C_EMPTY || is_water(below) || is_smoke(below)) {
                            swap_cells(idx, (y - 1) * W + nx);
                            continue;
                        }
                    }
                }
            } else if (is_water(c)) {
                if (y > 0) {
                    below = (unsigned char)(g_bits[(y - 1) * W + x] & 0x7F);
                    if (below == C_EMPTY || is_smoke(below)) {
                        swap_cells(idx, (y - 1) * W + x);
                        continue;
                    }
                    dir = (rnd() & 1) ? 1 : -1;
                    nx = x + dir;
                    if (nx >= 0 && nx < W) {
                        below = (unsigned char)(g_bits[(y - 1) * W + nx] & 0x7F);
                        if (below == C_EMPTY || is_smoke(below)) {
                            swap_cells(idx, (y - 1) * W + nx);
                            continue;
                        }
                    }
                    nx = x - dir;
                    if (nx >= 0 && nx < W) {
                        below = (unsigned char)(g_bits[(y - 1) * W + nx] & 0x7F);
                        if (below == C_EMPTY || is_smoke(below)) {
                            swap_cells(idx, (y - 1) * W + nx);
                            continue;
                        }
                    }
                }
                dir = (rnd() & 1) ? 1 : -1;
                nx = x + dir;
                if (nx >= 0 && nx < W && (g_bits[y * W + nx] & 0x7F) == C_EMPTY) {
                    swap_cells(idx, y * W + nx);
                } else {
                    nx = x - dir;
                    if (nx >= 0 && nx < W && (g_bits[y * W + nx] & 0x7F) == C_EMPTY) {
                        swap_cells(idx, y * W + nx);
                    }
                }
            } else if (is_fire(c)) {
                /* Interact with neighbors: ignite wood, boil water into steam */
                dir = (int)(rnd() % 3) - 1;
                ny = y + (int)(rnd() % 3) - 1;
                nx = x + dir;
                if (nx >= 0 && nx < W && ny >= 0 && ny < H) {
                    nidx = ny * W + nx;
                    below = (unsigned char)(g_bits[nidx] & 0x7F);
                    if (is_wood(below) && (rnd() % 6) == 0) {
                        g_bits[nidx] = (unsigned char)(C_FIRE1 | 0x80);
                    } else if (is_water(below)) {
                        g_bits[nidx] = (unsigned char)(C_STEAM | 0x80);
                        g_bits[idx] = (unsigned char)(C_STEAM | 0x80);
                        continue;
                    }
                }
                /* Cool & rise */
                if ((rnd() & 3) == 0) {
                    if (c == C_FIRE1 || c == C_SPARK) c = C_FIRE2;
                    else if (c == C_FIRE2) c = C_FIRE3;
                    else c = (unsigned char)((rnd() & 1) ? C_SMOKE1 : C_EMPTY);
                    g_bits[idx] = c;
                    if (c == C_EMPTY) continue;
                }
                if (y < H - 1) {
                    nx = x + (int)(rnd() % 3) - 1;
                    if (nx < 0) nx = 0;
                    if (nx >= W) nx = W - 1;
                    nidx = (y + 1) * W + nx;
                    below = (unsigned char)(g_bits[nidx] & 0x7F);
                    if (below == C_EMPTY || is_smoke(below)) {
                        swap_cells(idx, nidx);
                    }
                } else {
                    g_bits[idx] = C_EMPTY;
                }
            } else if (is_smoke(c)) {
                if ((rnd() % (c == C_STEAM ? 18 : 12)) == 0) {
                    g_bits[idx] = C_EMPTY;
                    continue;
                }
                if (y < H - 1) {
                    nx = x + (int)(rnd() % 3) - 1;
                    if (nx < 0) nx = 0;
                    if (nx >= W) nx = W - 1;
                    nidx = (y + 1) * W + nx;
                    if ((g_bits[nidx] & 0x7F) == C_EMPTY) {
                        swap_cells(idx, nidx);
                    }
                } else {
                    g_bits[idx] = C_EMPTY;
                }
            }
        }
    }

    /* Clear moved flags */
    for (idx = 0; idx < W * H; idx++) {
        g_bits[idx] = (unsigned char)(g_bits[idx] & 0x7F);
    }
    g_frame++;
}

static void client_to_grid(HWND hWnd, int mx, int my, int *gx, int *gy) {
    RECT rc;
    int ch;
    GetClientRect(hWnd, &rc);
    ch = rc.bottom - BAR_H;
    if (rc.right < 1) rc.right = 1;
    if (ch < 1) ch = 1;
    *gx = (int)(((long)mx * W) / rc.right);
    *gy = H - 1 - (int)(((long)(my - BAR_H) * H) / ch);
}

static const char *tool_label(int tool) {
    switch (tool) {
    case ID_SAND:  return "Sand";
    case ID_WATER: return "Water";
    case ID_FIRE:  return "Fire";
    case ID_WOOD:  return "Wood";
    case ID_STONE: return "Stone";
    case ID_ERASE: return "Erase";
    default:       return "Sand";
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    int gx, gy, tool;
    char hud[48];
    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Sand",  WS_CHILD | WS_VISIBLE,   4, 3, 44, 22, hWnd, (HMENU)ID_SAND,  g_hInst, NULL);
        CreateWindow("BUTTON", "Water", WS_CHILD | WS_VISIBLE,  50, 3, 46, 22, hWnd, (HMENU)ID_WATER, g_hInst, NULL);
        CreateWindow("BUTTON", "Fire",  WS_CHILD | WS_VISIBLE,  98, 3, 40, 22, hWnd, (HMENU)ID_FIRE,  g_hInst, NULL);
        CreateWindow("BUTTON", "Wood",  WS_CHILD | WS_VISIBLE, 140, 3, 44, 22, hWnd, (HMENU)ID_WOOD,  g_hInst, NULL);
        CreateWindow("BUTTON", "Stone", WS_CHILD | WS_VISIBLE, 186, 3, 46, 22, hWnd, (HMENU)ID_STONE, g_hInst, NULL);
        CreateWindow("BUTTON", "Erase", WS_CHILD | WS_VISIBLE, 234, 3, 44, 22, hWnd, (HMENU)ID_ERASE, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE, 280, 3, 44, 22, hWnd, (HMENU)ID_CLEAR, g_hInst, NULL);
        CreateWindow("BUTTON", "Sz+",   WS_CHILD | WS_VISIBLE, 326, 3, 34, 22, hWnd, (HMENU)ID_SIZE,  g_hInst, NULL);
        seed_scene();
        SetTimer(hWnd, 1, 45, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam >= ID_SAND && wParam <= ID_ERASE) {
            g_tool = (int)wParam;
        } else if (wParam == ID_CLEAR) {
            int i;
            for (i = 0; i < W * H; i++) g_bits[i] = C_EMPTY;
        } else if (wParam == ID_SIZE) {
            g_brush++;
            if (g_brush > 5) g_brush = 1;
        }
        SetFocus(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        if ((int)(short)HIWORD(lParam) >= BAR_H) {
            g_drawing = 1;
            g_eraseDrag = 0;
            SetCapture(hWnd);
            client_to_grid(hWnd, (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), &gx, &gy);
            g_lastX = gx; g_lastY = gy;
            stamp_circle(gx, gy, g_tool);
        }
        return 0;
    case WM_RBUTTONDOWN:
        if ((int)(short)HIWORD(lParam) >= BAR_H) {
            g_drawing = 1;
            g_eraseDrag = 1;
            SetCapture(hWnd);
            client_to_grid(hWnd, (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), &gx, &gy);
            g_lastX = gx; g_lastY = gy;
            stamp_circle(gx, gy, ID_ERASE);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (g_drawing) {
            client_to_grid(hWnd, (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), &gx, &gy);
            tool = g_eraseDrag ? ID_ERASE : g_tool;
            paint_line(g_lastX, g_lastY, gx, gy, tool);
            g_lastX = gx; g_lastY = gy;
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        if (g_drawing) {
            g_drawing = 0;
            ReleaseCapture();
        }
        return 0;
    case WM_TIMER:
        if (g_drawing) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hWnd, &pt);
            if (pt.y >= BAR_H) {
                client_to_grid(hWnd, pt.x, pt.y, &gx, &gy);
                stamp_circle(gx, gy, g_eraseDrag ? ID_ERASE : g_tool);
            }
        }
        step_world();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        StretchDIBits(hdc, 0, BAR_H, rc.right, rc.bottom - BAR_H, 0, 0, W, H,
                      g_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 160));
        wsprintf(hud, "Tool: %s  Brush:%d", (LPSTR)tool_label(g_tool), g_brush);
        TextOut(hdc, 6, BAR_H + 4, hud, lstrlen(hud));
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
    wc.hCursor = LoadCursor(NULL, IDC_CROSS);
    wc.hbrBackground = (HBRUSH)GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Sand92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Sand92Class", "SAND92 Falling Sand Powder Toy",
        WS_OVERLAPPEDWINDOW, 420, 260, 380, 285, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
