#include <windows.h>
#include <stdio.h>
#include <string.h>

/* HEXDIFF.EXE - Side-by-Side Binary Hex Diff Tool for Win16 Executables */

#define ID_BTN_PAIR  101
#define ID_BTN_UP    102
#define ID_BTN_DN    103
#define ID_BTN_PGUP  104
#define ID_BTN_PGDN  105
#define ID_BTN_NEXT  106
#define ID_BTN_TOP   107

#define BYTES_ROW    8
#define ROWS_VIS     14
#define VIEW_BYTES   (BYTES_ROW * ROWS_VIS)
#define CHUNK_SZ     256

typedef struct {
    const char *label;
    const char *left_path;
    const char *right_path;
} DIFF_PAIR;

static DIFF_PAIR g_pairs[] = {
    { "CALC vs CLOCK",     "C:\\WINDOWS\\CALC.EXE",    "C:\\WINDOWS\\CLOCK.EXE"   },
    { "PROGMAN vs WINFILE","C:\\WINDOWS\\PROGMAN.EXE", "C:\\WINDOWS\\WINFILE.EXE" },
    { "NOTEPAD vs WRITE",  "C:\\WINDOWS\\NOTEPAD.EXE", "C:\\WINDOWS\\WRITE.EXE"   },
    { "TASKBAR vs THEME92","C:\\WINDOWS\\TASKBAR.EXE", "C:\\WINDOWS\\THEME92.EXE" },
    { "SOL vs WINMINE",    "C:\\WINDOWS\\SOL.EXE",     "C:\\WINDOWS\\WINMINE.EXE" }
};
#define NUM_PAIRS 5

static HINSTANCE g_hInst = NULL;
static int g_pair = 0;
static LONG g_offset = 0;
static LONG g_sz_l = 0, g_sz_r = 0;
static unsigned char g_buf_l[VIEW_BYTES];
static unsigned char g_buf_r[VIEW_BYTES];
static int g_len_l = 0, g_len_r = 0;
static LONG g_diffs_view = 0;
static LONG g_total_diffs = 0;

static void measure_pair(void)
{
    HFILE hfl, hfr;
    unsigned char cl[CHUNK_SZ];
    unsigned char cr[CHUNK_SZ];
    LONG pos, max_scan;
    int nl, nr, m, i;

    g_sz_l = 0;
    g_sz_r = 0;
    g_total_diffs = 0;

    hfl = _lopen(g_pairs[g_pair].left_path, OF_READ);
    hfr = _lopen(g_pairs[g_pair].right_path, OF_READ);
    if (hfl != HFILE_ERROR) {
        g_sz_l = _llseek(hfl, 0L, 2);
        _llseek(hfl, 0L, 0);
    }
    if (hfr != HFILE_ERROR) {
        g_sz_r = _llseek(hfr, 0L, 2);
        _llseek(hfr, 0L, 0);
    }

    max_scan = 4096L;
    pos = 0L;
    while (pos < max_scan && (hfl != HFILE_ERROR || hfr != HFILE_ERROR)) {
        nl = (hfl != HFILE_ERROR) ? (int)_lread(hfl, (LPSTR)cl, CHUNK_SZ) : 0;
        nr = (hfr != HFILE_ERROR) ? (int)_lread(hfr, (LPSTR)cr, CHUNK_SZ) : 0;
        if (nl <= 0 && nr <= 0) break;
        if (nl < 0) nl = 0;
        if (nr < 0) nr = 0;
        m = (nl > nr) ? nl : nr;
        for (i = 0; i < m; i++) {
            if (i >= nl || i >= nr || cl[i] != cr[i]) {
                g_total_diffs++;
            }
        }
        pos += m;
    }

    if (hfl != HFILE_ERROR) _lclose(hfl);
    if (hfr != HFILE_ERROR) _lclose(hfr);
}

static void load_view(void)
{
    HFILE hf;
    int i, max_len;

    g_len_l = 0;
    g_len_r = 0;
    g_diffs_view = 0;

    hf = _lopen(g_pairs[g_pair].left_path, OF_READ);
    if (hf != HFILE_ERROR) {
        _llseek(hf, g_offset, 0);
        g_len_l = (int)_lread(hf, (LPSTR)g_buf_l, VIEW_BYTES);
        if (g_len_l < 0) g_len_l = 0;
        _lclose(hf);
    }

    hf = _lopen(g_pairs[g_pair].right_path, OF_READ);
    if (hf != HFILE_ERROR) {
        _llseek(hf, g_offset, 0);
        g_len_r = (int)_lread(hf, (LPSTR)g_buf_r, VIEW_BYTES);
        if (g_len_r < 0) g_len_r = 0;
        _lclose(hf);
    }

    max_len = (g_len_l > g_len_r) ? g_len_l : g_len_r;
    for (i = 0; i < max_len; i++) {
        if (i >= g_len_l || i >= g_len_r || g_buf_l[i] != g_buf_r[i]) {
            g_diffs_view++;
        }
    }
}

static void jump_next_diff(void)
{
    HFILE hfl, hfr;
    unsigned char cl[CHUNK_SZ];
    unsigned char cr[CHUNK_SZ];
    LONG scan;
    int nl, nr, m, i;

    scan = g_offset + VIEW_BYTES;
    hfl = _lopen(g_pairs[g_pair].left_path, OF_READ);
    hfr = _lopen(g_pairs[g_pair].right_path, OF_READ);
    if (hfl == HFILE_ERROR || hfr == HFILE_ERROR) {
        if (hfl != HFILE_ERROR) _lclose(hfl);
        if (hfr != HFILE_ERROR) _lclose(hfr);
        return;
    }
    _llseek(hfl, scan, 0);
    _llseek(hfr, scan, 0);

    while (scan < 65536L) {
        nl = (int)_lread(hfl, (LPSTR)cl, CHUNK_SZ);
        nr = (int)_lread(hfr, (LPSTR)cr, CHUNK_SZ);
        if (nl <= 0 && nr <= 0) break;
        if (nl < 0) nl = 0;
        if (nr < 0) nr = 0;
        m = (nl > nr) ? nl : nr;
        for (i = 0; i < m; i++) {
            if (i >= nl || i >= nr || cl[i] != cr[i]) {
                g_offset = ((scan + (LONG)i) / BYTES_ROW) * BYTES_ROW;
                _lclose(hfl);
                _lclose(hfr);
                load_view();
                return;
            }
        }
        scan += m;
    }
    _lclose(hfl);
    _lclose(hfr);
}

static void paint_diff(HDC hdc, RECT *rc)
{
    HFONT hFix, hOld;
    HBRUSH hBrHdr, hBrDiff, hBrRow;
    RECT r;
    int row, col, idx, y, x;
    int has_l, has_r, diff;
    int row_diffs;
    char s[96];
    char hex[4];

    hFix = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
    hOld = (HFONT)SelectObject(hdc, hFix);

    r.left = 8; r.top = 34; r.right = rc->right - 8; r.bottom = 54;
    hBrHdr = CreateSolidBrush(RGB(0, 0, 128));
    FillRect(hdc, &r, hBrHdr);
    DeleteObject(hBrHdr);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 0));
    sprintf(s, " %s  |  Off: 0x%05lX  |  View diffs: %ld  (first 4KB: %ld)",
        g_pairs[g_pair].label, g_offset, g_diffs_view, g_total_diffs);
    TextOut(hdc, 10, 37, s, lstrlen(s));

    SetTextColor(hdc, RGB(0, 0, 128));
    sprintf(s, "OFF:  LEFT (%ld B)               | RIGHT (%ld B)              | #",
        g_sz_l, g_sz_r);
    TextOut(hdc, 10, 58, s, lstrlen(s));

    hBrDiff = CreateSolidBrush(RGB(255, 210, 210));
    hBrRow = CreateSolidBrush(RGB(240, 244, 250));

    y = 76;
    for (row = 0; row < ROWS_VIS; row++) {
        if (row & 1) {
            r.left = 8; r.top = y - 1; r.right = rc->right - 8; r.bottom = y + 14;
            FillRect(hdc, &r, hBrRow);
        }
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(64, 64, 64));
        sprintf(s, "%04lX:", g_offset + (LONG)(row * BYTES_ROW));
        TextOut(hdc, 10, y, s, 5);

        row_diffs = 0;
        for (col = 0; col < BYTES_ROW; col++) {
            idx = row * BYTES_ROW + col;
            has_l = (idx < g_len_l);
            has_r = (idx < g_len_r);
            diff = (has_l != has_r) || (has_l && has_r && g_buf_l[idx] != g_buf_r[idx]);
            if (diff) row_diffs++;

            /* Left byte */
            x = 58 + col * 24;
            if (diff) {
                r.left = x - 1; r.top = y; r.right = x + 19; r.bottom = y + 13;
                FillRect(hdc, &r, hBrDiff);
                SetTextColor(hdc, RGB(192, 0, 0));
            } else {
                SetTextColor(hdc, RGB(0, 0, 0));
            }
            if (has_l) sprintf(hex, "%02X", g_buf_l[idx]);
            else lstrcpy(hex, "--");
            TextOut(hdc, x, y, hex, 2);

            /* Right byte */
            x = 266 + col * 24;
            if (diff) {
                r.left = x - 1; r.top = y; r.right = x + 19; r.bottom = y + 13;
                FillRect(hdc, &r, hBrDiff);
                SetTextColor(hdc, RGB(192, 0, 0));
            } else {
                SetTextColor(hdc, RGB(0, 0, 0));
            }
            if (has_r) sprintf(hex, "%02X", g_buf_r[idx]);
            else lstrcpy(hex, "--");
            TextOut(hdc, x, y, hex, 2);
        }

        SetTextColor(hdc, RGB(96, 96, 96));
        TextOut(hdc, 253, y, "|", 1);
        TextOut(hdc, 462, y, "|", 1);

        if (row_diffs > 0) {
            SetTextColor(hdc, RGB(192, 0, 0));
        } else {
            SetTextColor(hdc, RGB(0, 128, 0));
        }
        sprintf(s, "%d", row_diffs);
        TextOut(hdc, 474, y, s, lstrlen(s));

        y += 15;
    }

    DeleteObject(hBrDiff);
    DeleteObject(hBrRow);
    SelectObject(hdc, hOld);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Next Pair", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8,   6, 82, 22, hWnd, (HMENU)ID_BTN_PAIR, g_hInst, NULL);
        CreateWindow("BUTTON", "Top",       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            96,  6, 46, 22, hWnd, (HMENU)ID_BTN_TOP,  g_hInst, NULL);
        CreateWindow("BUTTON", "-16",       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            148, 6, 46, 22, hWnd, (HMENU)ID_BTN_UP,   g_hInst, NULL);
        CreateWindow("BUTTON", "+16",       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            200, 6, 46, 22, hWnd, (HMENU)ID_BTN_DN,   g_hInst, NULL);
        CreateWindow("BUTTON", "-112",      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            252, 6, 52, 22, hWnd, (HMENU)ID_BTN_PGUP, g_hInst, NULL);
        CreateWindow("BUTTON", "+112",      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            310, 6, 52, 22, hWnd, (HMENU)ID_BTN_PGDN, g_hInst, NULL);
        CreateWindow("BUTTON", "Next Diff", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            368, 6, 80, 22, hWnd, (HMENU)ID_BTN_NEXT, g_hInst, NULL);
        g_pair = 0;
        g_offset = 0;
        measure_pair();
        load_view();
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_PAIR) {
            g_pair = (g_pair + 1) % NUM_PAIRS;
            g_offset = 0;
            measure_pair();
            load_view();
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_TOP) {
            g_offset = 0;
            load_view();
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_UP) {
            g_offset -= 16;
            if (g_offset < 0) g_offset = 0;
            load_view();
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_DN) {
            g_offset += 16;
            load_view();
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_PGUP) {
            g_offset -= VIEW_BYTES;
            if (g_offset < 0) g_offset = 0;
            load_view();
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_PGDN) {
            g_offset += VIEW_BYTES;
            load_view();
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_NEXT) {
            jump_next_diff();
            InvalidateRect(hWnd, NULL, TRUE);
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_DOWN) SendMessage(hWnd, WM_COMMAND, ID_BTN_DN, 0L);
        else if (wParam == VK_UP) SendMessage(hWnd, WM_COMMAND, ID_BTN_UP, 0L);
        else if (wParam == VK_NEXT) SendMessage(hWnd, WM_COMMAND, ID_BTN_PGDN, 0L);
        else if (wParam == VK_PRIOR) SendMessage(hWnd, WM_COMMAND, ID_BTN_PGUP, 0L);
        else if (wParam == VK_SPACE) SendMessage(hWnd, WM_COMMAND, ID_BTN_NEXT, 0L);
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_diff(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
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
    wc.hbrBackground = GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "HexDiff92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("HexDiff92Class", "HexDiff92 - Binary Side-by-Side Diff",
        WS_OVERLAPPEDWINDOW, 40, 40, 514, 330,
        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
