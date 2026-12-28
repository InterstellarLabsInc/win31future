#include <windows.h>
#include <stdio.h>

/* LIFELAB.EXE - Interactive Conway's Game of Life & HighLife Lab
 * Click/drag left mouse to draw cells, right mouse to erase.
 * Presets: Glider, Gosper Gun, Random, Clear. Rule: Life (B3/S23) / HighLife (B36/S23).
 */

#define ID_RUN    401
#define ID_STEP   402
#define ID_GLIDER 403
#define ID_GUN    404
#define ID_RANDOM 405
#define ID_CLEAR  406
#define ID_RULE   407

#define GW        48
#define GH        32
#define TOP_BAR   40
#define BOT_BAR   22

static HINSTANCE g_hInst;
static HWND g_hWnd;
static HWND g_btnRun;
static HWND g_btnRule;

static unsigned char g_grid[GH][GW];
static unsigned char g_next[GH][GW];
static unsigned char g_age[GH][GW];

static int g_running = 1;
static int g_highLife = 0;
static int g_wrap = 1;
static unsigned long g_gen = 0L;
static int g_live = 0;
static int g_cellW = 10;
static int g_cellH = 10;
static int g_painting = 0; /* 0=none, 1=draw, 2=erase */
static DWORD g_seed = 0x199211FEL;

static unsigned int rng(void) {
    g_seed = g_seed * 1103515245L + 12345L;
    return (unsigned int)((g_seed >> 16) & 0x7FFF);
}

static void recount_live(void) {
    int y, x, n;
    n = 0;
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            if (g_grid[y][x]) n++;
        }
    }
    g_live = n;
}

static void clear_grid(void) {
    int y, x;
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            g_grid[y][x] = 0;
            g_age[y][x] = 0;
        }
    }
    g_gen = 0L;
    g_live = 0;
}

static void set_cell(int x, int y, int val) {
    if (x >= 0 && x < GW && y >= 0 && y < GH) {
        g_grid[y][x] = (unsigned char)val;
        g_age[y][x] = (unsigned char)(val ? 1 : 0);
    }
}

static void load_glider(void) {
    int ox, oy;
    clear_grid();
    g_wrap = 1;
    ox = 6;
    oy = 6;
    set_cell(ox + 1, oy + 0, 1);
    set_cell(ox + 2, oy + 1, 1);
    set_cell(ox + 0, oy + 2, 1);
    set_cell(ox + 1, oy + 2, 1);
    set_cell(ox + 2, oy + 2, 1);
    /* Second glider opposite corner */
    ox = 22;
    oy = 12;
    set_cell(ox + 1, oy + 0, 1);
    set_cell(ox + 2, oy + 1, 1);
    set_cell(ox + 0, oy + 2, 1);
    set_cell(ox + 1, oy + 2, 1);
    set_cell(ox + 2, oy + 2, 1);
    recount_live();
}

static void load_gosper_gun(void) {
    static const int pts[36][2] = {
        {24,0},
        {22,1},{24,1},
        {12,2},{13,2},{20,2},{21,2},{34,2},{35,2},
        {11,3},{15,3},{20,3},{21,3},{34,3},{35,3},
        {0,4},{1,4},{10,4},{16,4},{20,4},{21,4},
        {0,5},{1,5},{10,5},{14,5},{16,5},{17,5},{22,5},{24,5},
        {10,6},{16,6},{24,6},
        {11,7},{15,7},
        {12,8},{13,8}
    };
    int i;
    clear_grid();
    g_wrap = 0; /* Keep gun gliders from wrapping back and destroying the gun */
    for (i = 0; i < 36; i++) {
        set_cell(pts[i][0] + 4, pts[i][1] + 4, 1);
    }
    recount_live();
}

static void load_random(void) {
    int y, x;
    clear_grid();
    g_wrap = 1;
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            if ((rng() % 4) == 0) {
                g_grid[y][x] = 1;
                g_age[y][x] = 1;
            }
        }
    }
    recount_live();
}

static void step_life(void) {
    int y, x, dy, dx, nx, ny, n, live;
    live = 0;
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            n = 0;
            for (dy = -1; dy <= 1; dy++) {
                for (dx = -1; dx <= 1; dx++) {
                    if (dx == 0 && dy == 0) continue;
                    nx = x + dx;
                    ny = y + dy;
                    if (g_wrap) {
                        if (nx < 0) nx = GW - 1;
                        else if (nx >= GW) nx = 0;
                        if (ny < 0) ny = GH - 1;
                        else if (ny >= GH) ny = 0;
                        if (g_grid[ny][nx]) n++;
                    } else {
                        if (nx >= 0 && nx < GW && ny >= 0 && ny < GH && g_grid[ny][nx]) n++;
                    }
                }
            }
            if (g_grid[y][x]) {
                g_next[y][x] = (unsigned char)((n == 2 || n == 3) ? 1 : 0);
            } else {
                if (g_highLife) {
                    g_next[y][x] = (unsigned char)((n == 3 || n == 6) ? 1 : 0);
                } else {
                    g_next[y][x] = (unsigned char)(n == 3 ? 1 : 0);
                }
            }
        }
    }
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            g_grid[y][x] = g_next[y][x];
            if (g_grid[y][x]) {
                live++;
                if (g_age[y][x] < 250) g_age[y][x]++;
            } else {
                g_age[y][x] = 0;
            }
        }
    }
    g_gen++;
    g_live = live;
}

static void paint_at_mouse(int mx, int my, int val) {
    int cx, cy;
    if (my < TOP_BAR) return;
    cx = mx / g_cellW;
    cy = (my - TOP_BAR) / g_cellH;
    if (cx >= 0 && cx < GW && cy >= 0 && cy < GH) {
        set_cell(cx, cy, val);
        recount_live();
        InvalidateRect(g_hWnd, NULL, FALSE);
    }
}

static void paint_ui(HWND hWnd, HDC hdc) {
    RECT rc, r;
    HBRUSH brBg, brTop, brFresh, brMid, brOld, brGrid;
    HPEN pGrid, oldP;
    int x, y, gwPx, ghPx;
    char buf[96];

    GetClientRect(hWnd, &rc);
    gwPx = rc.right;
    ghPx = rc.bottom - TOP_BAR - BOT_BAR;
    if (gwPx < GW * 4) gwPx = GW * 4;
    if (ghPx < GH * 4) ghPx = GH * 4;
    g_cellW = gwPx / GW;
    g_cellH = ghPx / GH;
    if (g_cellW < 4) g_cellW = 4;
    if (g_cellH < 4) g_cellH = 4;

    /* Top & bottom bars */
    brTop = CreateSolidBrush(RGB(192, 192, 192));
    r.left = 0; r.top = 0; r.right = rc.right; r.bottom = TOP_BAR;
    FillRect(hdc, &r, brTop);
    r.left = 0; r.top = rc.bottom - BOT_BAR; r.right = rc.right; r.bottom = rc.bottom;
    FillRect(hdc, &r, brTop);
    DeleteObject(brTop);

    /* Canvas background */
    brBg = CreateSolidBrush(RGB(10, 14, 22));
    r.left = 0; r.top = TOP_BAR; r.right = rc.right; r.bottom = rc.bottom - BOT_BAR;
    FillRect(hdc, &r, brBg);
    DeleteObject(brBg);

    /* Faint grid lines */
    pGrid = CreatePen(PS_SOLID, 1, RGB(22, 30, 44));
    oldP = SelectObject(hdc, pGrid);
    for (x = 0; x <= GW; x++) {
        MoveTo(hdc, x * g_cellW, TOP_BAR);
        LineTo(hdc, x * g_cellW, TOP_BAR + GH * g_cellH);
    }
    for (y = 0; y <= GH; y++) {
        MoveTo(hdc, 0, TOP_BAR + y * g_cellH);
        LineTo(hdc, GW * g_cellW, TOP_BAR + y * g_cellH);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pGrid);

    brFresh = CreateSolidBrush(RGB(0, 255, 220));
    brMid   = CreateSolidBrush(RGB(64, 220, 96));
    brOld   = CreateSolidBrush(RGB(255, 210, 40));

    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            if (g_grid[y][x]) {
                r.left = x * g_cellW + 1;
                r.top = TOP_BAR + y * g_cellH + 1;
                r.right = r.left + g_cellW - 1;
                r.bottom = r.top + g_cellH - 1;
                if (g_age[y][x] <= 2) brGrid = brFresh;
                else if (g_age[y][x] <= 10) brGrid = brMid;
                else brGrid = brOld;
                FillRect(hdc, &r, brGrid);
            }
        }
    }
    DeleteObject(brFresh);
    DeleteObject(brMid);
    DeleteObject(brOld);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));
    sprintf(buf, "Gen:%lu  Live:%d  Rule:%s  Wrap:%s  |  L-Drag:Draw  R-Drag:Erase",
             g_gen, g_live,
             g_highLife ? "HighLife (B36/S23)" : "Life (B3/S23)",
             g_wrap ? "ON" : "OFF");
    TextOut(hdc, 8, rc.bottom - BOT_BAR + 4, buf, lstrlen(buf));
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_btnRun = CreateWindow("BUTTON", "Pause",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            6, 7, 56, 25, hWnd, (HMENU)ID_RUN, g_hInst, NULL);
        CreateWindow("BUTTON", "Step",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            66, 7, 48, 25, hWnd, (HMENU)ID_STEP, g_hInst, NULL);
        CreateWindow("BUTTON", "Glider",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            122, 7, 54, 25, hWnd, (HMENU)ID_GLIDER, g_hInst, NULL);
        CreateWindow("BUTTON", "Gun",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            180, 7, 48, 25, hWnd, (HMENU)ID_GUN, g_hInst, NULL);
        CreateWindow("BUTTON", "Random",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            232, 7, 62, 25, hWnd, (HMENU)ID_RANDOM, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            298, 7, 52, 25, hWnd, (HMENU)ID_CLEAR, g_hInst, NULL);
        g_btnRule = CreateWindow("BUTTON", "Rule: Life",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            358, 7, 108, 25, hWnd, (HMENU)ID_RULE, g_hInst, NULL);
        load_gosper_gun();
        SetTimer(hWnd, 1, 110, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_RUN:
            g_running = !g_running;
            SetWindowText(g_btnRun, g_running ? "Pause" : "Run");
            break;
        case ID_STEP:
            step_life();
            break;
        case ID_GLIDER:
            load_glider();
            break;
        case ID_GUN:
            load_gosper_gun();
            break;
        case ID_RANDOM:
            load_random();
            break;
        case ID_CLEAR:
            clear_grid();
            break;
        case ID_RULE:
            g_highLife = !g_highLife;
            SetWindowText(g_btnRule, g_highLife ? "Rule: HighLife" : "Rule: Life");
            break;
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
        g_painting = 1;
        SetCapture(hWnd);
        paint_at_mouse((int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), 1);
        return 0;

    case WM_RBUTTONDOWN:
        g_painting = 2;
        SetCapture(hWnd);
        paint_at_mouse((int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), 0);
        return 0;

    case WM_MOUSEMOVE:
        if (g_painting == 1) {
            paint_at_mouse((int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), 1);
        } else if (g_painting == 2) {
            paint_at_mouse((int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), 0);
        }
        return 0;

    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        if (g_painting) {
            g_painting = 0;
            ReleaseCapture();
        }
        return 0;

    case WM_TIMER:
        if (g_running) {
            step_life();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_ui(hWnd, hdc);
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
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "LifeLabClass";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("LifeLabClass", "LIFELAB - Conway's Game of Life Lab",
        WS_OVERLAPPEDWINDOW, 70, 40, 496, 412, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
