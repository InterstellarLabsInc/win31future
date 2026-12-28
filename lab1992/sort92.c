#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>

/* SORT92.EXE - Live Sorting Algorithm Visualizer with Direct OPL3 FM Tones */

#define N_BARS        32
#define ID_BTN_BUBBLE 101
#define ID_BTN_INSERT 102
#define ID_BTN_QUICK  103
#define ID_BTN_SHUF   104
#define ID_BTN_RUN    105
#define ID_BTN_SND    106
#define ID_TIMER_SORT 201

#define ALG_BUBBLE    0
#define ALG_INSERT    1
#define ALG_QUICK     2

static HINSTANCE g_hInst = NULL;
static HWND g_hBtnRun = NULL;
static HWND g_hBtnSnd = NULL;

static int g_arr[N_BARS];
static int g_alg = ALG_QUICK;
static int g_running = 1;
static int g_done = 0;
static int g_sound = 1;
static int g_comps = 0;
static int g_swaps = 0;
static int g_cmp_a = -1, g_cmp_b = -1;
static int g_swp_a = -1, g_swp_b = -1;
static unsigned int g_last_fn = 0;
static int g_last_val = 0;
static unsigned long g_rng = 19921228UL;

/* Bubble state */
static int g_b_i = 0, g_b_j = 0;

/* Insertion state */
static int g_in_i = 1, g_in_j = 1;

/* Iterative QuickSort state */
static int g_qs_stack[64];
static int g_qs_top = 0;
static int g_qs_part = 0;
static int g_qs_lo = 0, g_qs_hi = 0;
static int g_qs_i = 0, g_qs_j = 0;
static int g_qs_pivot = 0;

static void opl_write(unsigned char reg, unsigned char val)
{
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 35; i++) inp(0x388);
}

static void opl_init(void)
{
    int r;
    for (r = 0; r < 245; r++) opl_write((unsigned char)r, 0);
    opl_write(0x20, 0x22); /* Modulator multiple */
    opl_write(0x40, 0x18); /* Modulator level */
    opl_write(0x60, 0xF4); /* Modulator fast attack/decay */
    opl_write(0x80, 0x55); /* Modulator sustain/release */
    opl_write(0x23, 0x01); /* Carrier multiple */
    opl_write(0x43, 0x00); /* Carrier max volume */
    opl_write(0x63, 0xF3); /* Carrier punchy decay */
    opl_write(0x83, 0x66); /* Carrier sustain/release */
    opl_write(0xC0, 0x02); /* Feedback + FM */
}

static void opl_off(void)
{
    opl_write(0xB0, 0x00);
}

static void opl_tone_for_val(int val)
{
    static unsigned int fnum[12] = {
        344, 365, 387, 410, 435, 461, 488, 517, 547, 580, 615, 651
    };
    int idx, note, oct;
    unsigned int fn;

    if (val < 1) val = 1;
    if (val > N_BARS) val = N_BARS;
    idx = val - 1;
    note = idx % 12;
    oct = 3 + (idx / 12);
    if (oct > 6) oct = 6;
    fn = fnum[note];
    g_last_fn = fn;
    g_last_val = val;

    if (!g_sound) {
        return;
    }
    opl_write(0xB0, 0x00);
    opl_write(0xA0, (unsigned char)(fn & 0xFF));
    opl_write(0xB0, (unsigned char)(0x20 | ((oct & 7) << 2) | ((fn >> 8) & 3)));
}

static int lcg_rand(void)
{
    g_rng = g_rng * 1103515245UL + 12345UL;
    return (int)((g_rng >> 16) & 0x7FFFUL);
}

static void reset_alg_state(void)
{
    g_comps = 0;
    g_swaps = 0;
    g_done = 0;
    g_cmp_a = -1; g_cmp_b = -1;
    g_swp_a = -1; g_swp_b = -1;
    g_b_i = 0; g_b_j = 0;
    g_in_i = 1; g_in_j = 1;
    g_qs_top = 0;
    g_qs_part = 0;
    g_qs_stack[g_qs_top++] = 0;
    g_qs_stack[g_qs_top++] = N_BARS - 1;
}

static void shuffle_arr(void)
{
    int i, j, t;
    for (i = 0; i < N_BARS; i++) {
        g_arr[i] = i + 1;
    }
    for (i = N_BARS - 1; i > 0; i--) {
        j = lcg_rand() % (i + 1);
        t = g_arr[i];
        g_arr[i] = g_arr[j];
        g_arr[j] = t;
    }
    reset_alg_state();
}

static void swap_idx(int a, int b)
{
    int t;
    t = g_arr[a];
    g_arr[a] = g_arr[b];
    g_arr[b] = t;
    g_swaps++;
    g_swp_a = a;
    g_swp_b = b;
    opl_tone_for_val(g_arr[a]);
}

static void step_bubble(void)
{
    if (g_b_i >= N_BARS - 1) {
        g_done = 1;
        g_cmp_a = -1; g_cmp_b = -1;
        opl_off();
        return;
    }
    g_cmp_a = g_b_j;
    g_cmp_b = g_b_j + 1;
    g_comps++;
    if (g_arr[g_b_j] > g_arr[g_b_j + 1]) {
        swap_idx(g_b_j, g_b_j + 1);
    }
    g_b_j++;
    if (g_b_j >= N_BARS - 1 - g_b_i) {
        g_b_j = 0;
        g_b_i++;
    }
}

static void step_insert(void)
{
    if (g_in_i >= N_BARS) {
        g_done = 1;
        g_cmp_a = -1; g_cmp_b = -1;
        opl_off();
        return;
    }
    if (g_in_j > 0) {
        g_cmp_a = g_in_j - 1;
        g_cmp_b = g_in_j;
        g_comps++;
        if (g_arr[g_in_j - 1] > g_arr[g_in_j]) {
            swap_idx(g_in_j - 1, g_in_j);
            g_in_j--;
            return;
        }
    }
    g_in_i++;
    g_in_j = g_in_i;
}

static void step_quick(void)
{
    if (!g_qs_part) {
        if (g_qs_top < 2) {
            g_done = 1;
            g_cmp_a = -1; g_cmp_b = -1;
            opl_off();
            return;
        }
        g_qs_hi = g_qs_stack[--g_qs_top];
        g_qs_lo = g_qs_stack[--g_qs_top];
        if (g_qs_lo >= g_qs_hi) {
            return;
        }
        g_qs_pivot = g_arr[g_qs_hi];
        g_qs_i = g_qs_lo;
        g_qs_j = g_qs_lo;
        g_qs_part = 1;
    }

    if (g_qs_j < g_qs_hi) {
        g_cmp_a = g_qs_j;
        g_cmp_b = g_qs_hi;
        g_comps++;
        if (g_arr[g_qs_j] < g_qs_pivot) {
            if (g_qs_i != g_qs_j) {
                swap_idx(g_qs_i, g_qs_j);
            }
            g_qs_i++;
        }
        g_qs_j++;
    } else {
        if (g_qs_i != g_qs_hi) {
            swap_idx(g_qs_i, g_qs_hi);
        }
        if (g_qs_i - 1 > g_qs_lo && g_qs_top + 2 <= 64) {
            g_qs_stack[g_qs_top++] = g_qs_lo;
            g_qs_stack[g_qs_top++] = g_qs_i - 1;
        }
        if (g_qs_i + 1 < g_qs_hi && g_qs_top + 2 <= 64) {
            g_qs_stack[g_qs_top++] = g_qs_i + 1;
            g_qs_stack[g_qs_top++] = g_qs_hi;
        }
        g_qs_part = 0;
    }
}

static void step_sort(void)
{
    g_swp_a = -1;
    g_swp_b = -1;
    if (g_done) {
        return;
    }
    if (g_alg == ALG_BUBBLE) {
        step_bubble();
    } else if (g_alg == ALG_INSERT) {
        step_insert();
    } else {
        step_quick();
    }
}

static COLORREF bar_color(int val)
{
    int r, g, b;
    if (val < 11) {
        r = 0;
        g = 100 + val * 15;
        b = 255;
    } else if (val < 22) {
        r = (val - 11) * 23;
        g = 255;
        b = 255 - (val - 11) * 23;
    } else {
        r = 255;
        g = 255 - (val - 22) * 20;
        b = 40;
    }
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (b < 0) b = 0;
    return RGB(r, g, b);
}

static void paint_bars(HDC hdc, RECT *rc)
{
    RECT stage, bar;
    HBRUSH hBr;
    int i, sw, sh, bw, bh;
    COLORREF c;
    const char *aname;
    char info[96];

    stage.left = 8;
    stage.top = 36;
    stage.right = rc->right - 8;
    stage.bottom = rc->bottom - 38;
    hBr = CreateSolidBrush(RGB(12, 16, 36));
    FillRect(hdc, &stage, hBr);
    DeleteObject(hBr);
    FrameRect(hdc, &stage, (HBRUSH)GetStockObject(BLACK_BRUSH));

    sw = stage.right - stage.left - 8;
    sh = stage.bottom - stage.top - 10;
    if (sw < 64) sw = 64;
    if (sh < 40) sh = 40;
    bw = sw / N_BARS;
    if (bw < 3) bw = 3;

    for (i = 0; i < N_BARS; i++) {
        bh = (g_arr[i] * sh) / N_BARS;
        if (bh < 3) bh = 3;
        bar.left = stage.left + 4 + i * bw;
        bar.right = bar.left + bw - 1;
        bar.bottom = stage.bottom - 4;
        bar.top = bar.bottom - bh;

        if (g_done) {
            c = RGB(32, 240, 128);
        } else if (i == g_swp_a || i == g_swp_b) {
            c = RGB(255, 64, 64);
        } else if (i == g_cmp_a || i == g_cmp_b) {
            c = RGB(255, 255, 64);
        } else {
            c = bar_color(g_arr[i]);
        }
        hBr = CreateSolidBrush(c);
        FillRect(hdc, &bar, hBr);
        DeleteObject(hBr);
    }

    aname = (g_alg == ALG_BUBBLE) ? "Bubble" :
            (g_alg == ALG_INSERT ? "Insertion" : "QuickSort");

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 128));
    sprintf(info, "Alg: %s   Cmp: %d   Swp: %d   OPL3: v=%d (FN=%u)   [%s]",
        aname, g_comps, g_swaps, g_last_val, g_last_fn,
        g_done ? "SORTED" : (g_running ? "RUN" : "PAUSE"));
    TextOut(hdc, 10, rc->bottom - 30, info, lstrlen(info));
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        opl_init();
        shuffle_arr();
        CreateWindow("BUTTON", "Bubble",    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8,   6, 62, 24, hWnd, (HMENU)ID_BTN_BUBBLE, g_hInst, NULL);
        CreateWindow("BUTTON", "Insertion", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            74,  6, 74, 24, hWnd, (HMENU)ID_BTN_INSERT, g_hInst, NULL);
        CreateWindow("BUTTON", "QuickSort", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            152, 6, 78, 24, hWnd, (HMENU)ID_BTN_QUICK,  g_hInst, NULL);
        CreateWindow("BUTTON", "Shuffle",   WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            234, 6, 66, 24, hWnd, (HMENU)ID_BTN_SHUF,   g_hInst, NULL);
        g_hBtnRun = CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            304, 6, 60, 24, hWnd, (HMENU)ID_BTN_RUN,    g_hInst, NULL);
        g_hBtnSnd = CreateWindow("BUTTON", "Snd:ON", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            368, 6, 66, 24, hWnd, (HMENU)ID_BTN_SND,    g_hInst, NULL);
        SetTimer(hWnd, ID_TIMER_SORT, 45, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_BUBBLE) {
            g_alg = ALG_BUBBLE;
            shuffle_arr();
            g_running = 1;
            if (g_hBtnRun) SetWindowText(g_hBtnRun, "Pause");
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_INSERT) {
            g_alg = ALG_INSERT;
            shuffle_arr();
            g_running = 1;
            if (g_hBtnRun) SetWindowText(g_hBtnRun, "Pause");
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_QUICK) {
            g_alg = ALG_QUICK;
            shuffle_arr();
            g_running = 1;
            if (g_hBtnRun) SetWindowText(g_hBtnRun, "Pause");
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_SHUF) {
            shuffle_arr();
            g_running = 1;
            if (g_hBtnRun) SetWindowText(g_hBtnRun, "Pause");
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_RUN) {
            g_running = !g_running;
            if (!g_running) opl_off();
            if (g_hBtnRun) SetWindowText(g_hBtnRun, g_running ? "Pause" : "Run");
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_SND) {
            g_sound = !g_sound;
            if (!g_sound) opl_off();
            if (g_hBtnSnd) SetWindowText(g_hBtnSnd, g_sound ? "Snd:ON" : "Snd:OFF");
        }
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER_SORT && g_running && !g_done) {
            step_sort();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_bars(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER_SORT);
        opl_off();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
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
    wc.lpszClassName = "Sort92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("Sort92Class", "Sort92 - Live OPL3 Sorting Visualizer",
        WS_OVERLAPPEDWINDOW, 80, 60, 462, 290,
        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
