#include <windows.h>

/* RAY92.EXE - Fixed-Point Wolfenstein-Style 3D DDA Raycaster (16-bit C 6.0!) */
#define W 160
#define H 100
#define MAPW 8
#define MAPH 8

static unsigned char g_bits[W * H];
static int g_posX = 384, g_posY = 384; /* 256 = 1.0 tile */
static int g_ang = 8;                  /* 0..63 */

static int g_map[MAPH][MAPW] = {
    {1,1,1,1,1,1,1,1},
    {1,0,0,0,2,0,0,1},
    {1,0,3,0,0,0,4,1},
    {1,0,0,0,0,0,0,1},
    {1,0,4,0,0,3,0,1},
    {1,0,0,0,2,0,0,1},
    {1,2,0,0,0,0,3,1},
    {1,1,1,1,1,1,1,1}
};

static int sin_q(int a) {
    static int q[17] = {0,25,50,74,98,120,142,162,181,197,212,225,236,245,251,255,256};
    a = ((a % 64) + 64) % 64;
    if (a <= 16) return q[a];
    if (a <= 32) return q[32 - a];
    if (a <= 48) return -q[a - 32];
    return -q[64 - a];
}
static int cos_q(int a) { return sin_q(a + 16); }

static void render_view(void) {
    int x, y, i;
    int col;
    /* Ceiling & floor */
    for (y = 0; y < H; y++) {
        unsigned char c = (y < H / 2) ? 8 : 7; /* bottom-up: y=0 floor, y=H-1 ceil */
        for (x = 0; x < W; x++) g_bits[y * W + x] = c;
    }
    for (x = 0; x < W; x++) {
        int rayAng = g_ang + ((x - W / 2) * 12) / W;
        int dx = cos_q(rayAng);
        int dy = sin_q(rayAng);
        int rx = g_posX, ry = g_posY;
        int dist = 0, hit = 0, mx, my;
        int lineH, y0, y1;
        for (i = 1; i < 64; i++) {
            rx += dx / 8;
            ry += dy / 8;
            mx = rx >> 8;
            my = ry >> 8;
            if (mx < 0 || mx >= MAPW || my < 0 || my >= MAPH) { hit = 1; dist = i * 32; break; }
            if (g_map[my][mx] != 0) { hit = g_map[my][mx]; dist = i * 32; break; }
        }
        if (dist < 16) dist = 16;
        lineH = (H * 140) / dist;
        if (lineH > H) lineH = H;
        y0 = (H - lineH) / 2;
        y1 = y0 + lineH;
        /* Bright vs shaded wall bands */
        col = (hit == 1) ? 9 : (hit == 2 ? 10 : (hit == 3 ? 12 : 14));
        if (((rx >> 5) & 1) ^ ((ry >> 5) & 1)) col -= 8; /* faux brick checker */
        if (col < 1) col = 1;
        for (y = y0; y < y1; y++) {
            g_bits[y * W + x] = (unsigned char)col;
        }
    }
    /* Minimap top-right (high y in bottom-up DIB) */
    for (y = 0; y < MAPH; y++) {
        for (x = 0; x < MAPW; x++) {
            unsigned char mc = g_map[y][x] ? 15 : 0;
            int px = W - 26 + x * 3;
            int py = H - 26 + (MAPH - 1 - y) * 3;
            g_bits[py * W + px] = mc; g_bits[py * W + px + 1] = mc;
            g_bits[(py+1) * W + px] = mc; g_bits[(py+1) * W + px + 1] = mc;
        }
    }
    {
        int px = W - 26 + (g_posX >> 8) * 3;
        int py = H - 26 + (MAPH - 1 - (g_posY >> 8)) * 3;
        g_bits[py * W + px] = 11; g_bits[py * W + px + 1] = 11;
    }
}

static struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[16];
} g_bmi = {
    { sizeof(BITMAPINFOHEADER), W, H, 1, 8, BI_RGB, 0, 0, 0, 16, 16 },
    {
        {24,24,24,0},{128,0,0,0},{0,128,0,0},{128,128,0,0},
        {0,0,128,0},{128,0,128,0},{0,128,128,0},{64,64,64,0},
        {110,110,110,0},{255,64,64,0},{64,220,64,0},{255,255,0,0},
        {64,128,255,0},{255,64,255,0},{64,255,255,0},{255,255,255,0}
    }
};

static void try_move(int dir) {
    int nx = g_posX + (cos_q(g_ang) * dir) / 6;
    int ny = g_posY + (sin_q(g_ang) * dir) / 6;
    if (g_map[ny >> 8][nx >> 8] == 0) { g_posX = nx; g_posY = ny; }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    switch (msg) {
    case WM_CREATE:
        render_view();
        SetTimer(hWnd, 1, 90, NULL);
        return 0;
    case WM_TIMER:
        g_ang = (g_ang + 1) & 63;
        render_view();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_KEYDOWN:
        KillTimer(hWnd, 1);
        if (wParam == VK_LEFT || wParam == 'A') g_ang = (g_ang - 2) & 63;
        else if (wParam == VK_RIGHT || wParam == 'D') g_ang = (g_ang + 2) & 63;
        else if (wParam == VK_UP || wParam == 'W') try_move(1);
        else if (wParam == VK_DOWN || wParam == 'S') try_move(-1);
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
        TextOut(hdc, 6, 4, "RAY92 - 3D Maze (WASD/Arrows)", 29);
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
    (void)hPrev; (void)lpCmd;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Ray92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Ray92Class", "RAY92 Wolfenstein-Style 3D Engine",
        WS_OVERLAPPEDWINDOW, 440, 24, 340, 245, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
