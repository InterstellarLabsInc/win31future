#include <windows.h>

/* CUBE3D.EXE - Pure 1992 16-bit C Z-buffered 3D Cube (zero FPU!) */
#define W 160
#define H 120

static int g_frame = 0;
static unsigned char g_bits[W * H];
static signed char g_zbuf[W * H];

static int sin_q(int a) {
    static int q[17] = {0,10,20,29,39,48,57,65,72,79,85,90,94,97,100,101,102};
    a = ((a % 64) + 64) % 64;
    if (a <= 16) return q[a];
    if (a <= 32) return q[32 - a];
    if (a <= 48) return -q[a - 32];
    return -q[64 - a];
}
static int cos_q(int a) { return sin_q(a + 16); }

typedef struct { int x, y, z; } V3;
static V3 rot_xy(V3 v, int ax, int ay) {
    long sx, cx, sy, cy, x1, z1, y2, z2;
    sy = sin_q(ay); cy = cos_q(ay);
    x1 = (v.x * cy + v.z * sy) / 102;
    z1 = (-v.x * sy + v.z * cy) / 102;
    sx = sin_q(ax); cx = cos_q(ax);
    y2 = (v.y * cx - z1 * sx) / 102;
    z2 = (v.y * sx + z1 * cx) / 102;
    v.x = (int)x1; v.y = (int)y2; v.z = (int)z2;
    return v;
}

static long edge(int ax, int ay, int bx, int by, int px, int py) {
    return (long)(px - ax) * (by - ay) - (long)(py - ay) * (bx - ax);
}

static void draw_tri(int x0, int y0, int z0, int x1, int y1, int z1,
                     int x2, int y2, int z2, unsigned char col) {
    long area, w0, w1, w2;
    int minx, maxx, miny, maxy, x, y, sign, z;
    area = edge(x0, y0, x1, y1, x2, y2);
    if (area == 0) return;
    sign = (area > 0) ? 1 : -1;
    area *= sign;
    minx = x0; if (x1 < minx) minx = x1; if (x2 < minx) minx = x2;
    maxx = x0; if (x1 > maxx) maxx = x1; if (x2 > maxx) maxx = x2;
    miny = y0; if (y1 < miny) miny = y1; if (y2 < miny) miny = y2;
    maxy = y0; if (y1 > maxy) maxy = y1; if (y2 > maxy) maxy = y2;
    if (minx < 0) minx = 0; if (maxx >= W) maxx = W - 1;
    if (miny < 0) miny = 0; if (maxy >= H) maxy = H - 1;
    for (y = miny; y <= maxy; y++) {
        for (x = minx; x <= maxx; x++) {
            w0 = edge(x1, y1, x2, y2, x, y) * sign;
            w1 = edge(x2, y2, x0, y0, x, y) * sign;
            w2 = edge(x0, y0, x1, y1, x, y) * sign;
            if (w0 >= 0 && w1 >= 0 && w2 >= 0) {
                z = (int)((w0 * z0 + w1 * z1 + w2 * z2) / area);
                if (z < (int)g_zbuf[y * W + x]) {
                    g_zbuf[y * W + x] = (signed char)z;
                    g_bits[y * W + x] = col;
                }
            }
        }
    }
}

static void render_cube(void) {
    static V3 verts[8] = {
        {-32,-32,-32},{32,-32,-32},{32,32,-32},{-32,32,-32},
        {-32,-32, 32},{32,-32, 32},{32,32, 32},{-32,32, 32}
    };
    static int faces[12][4] = {
        {0,1,2,9},{0,2,3,9},{5,4,7,10},{5,7,6,10},
        {4,0,3,12},{4,3,7,12},{1,5,6,14},{1,6,2,14},
        {4,5,1,11},{4,1,0,11},{3,2,6,13},{3,6,7,13}
    };
    V3 tv[8];
    int px[8], py[8], pz[8];
    int i, ax, ay;
    for (i = 0; i < W * H; i++) {
        g_bits[i] = ((i / W) % 12 == 0) ? 8 : 0;
        g_zbuf[i] = 127;
    }
    ax = g_frame + 7;
    ay = g_frame * 2 + 11;
    for (i = 0; i < 8; i++) {
        tv[i] = rot_xy(verts[i], ax, ay);
        tv[i].z += 110;
        px[i] = W / 2 + (tv[i].x * 115) / tv[i].z;
        py[i] = H / 2 - (tv[i].y * 115) / tv[i].z;
        pz[i] = tv[i].z / 2;
    }
    for (i = 0; i < 12; i++) {
        int a = faces[i][0], b = faces[i][1], c = faces[i][2];
        draw_tri(px[a], py[a], pz[a], px[b], py[b], pz[b],
                 px[c], py[c], pz[c], (unsigned char)faces[i][3]);
    }
}

static struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[16];
} g_bmi = {
    { sizeof(BITMAPINFOHEADER), W, H, 1, 8, BI_RGB, 0, 0, 0, 16, 16 },
    {
        {24,12,8,0},{128,0,0,0},{0,128,0,0},{128,128,0,0},
        {0,0,128,0},{128,0,128,0},{0,128,128,0},{192,192,192,0},
        {48,32,20,0},{255,64,64,0},{64,255,64,0},{255,255,64,0},
        {64,64,255,0},{255,64,255,0},{64,255,255,0},{255,255,255,0}
    }
};

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    switch (msg) {
    case WM_CREATE:
        SetTimer(hWnd, 1, 55, NULL);
        return 0;
    case WM_TIMER:
        g_frame = (g_frame + 1) & 63;
        render_cube();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        StretchDIBits(hdc, 0, 0, rc.right, rc.bottom, 0, 0, W, H,
                      g_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        TextOut(hdc, 6, 4, "OPENGL92 - Z-Buffered 3D (16-bit C 6.0)", 39);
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
    render_cube();
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Cube3DClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("Cube3DClass", "OPENGL92 3D Cube",
        WS_OVERLAPPEDWINDOW, 30, 30, 340, 265, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
