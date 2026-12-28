#include <windows.h>
#include <stdio.h>

/* FRACT92.EXE - Fixed-Point Mandelbrot Explorer (Bottom-Up 160x120 16-Color DIB) */

#define FW          160
#define FH          120
#define ROW_BYTES   (FW / 2)       /* 4bpp: 80 bytes/row (DWORD-aligned) */
#define DIB_BYTES   (ROW_BYTES * FH) /* 9600 bytes */

#define IMG_X       10
#define IMG_Y       40
#define IMG_W       320
#define IMG_H       240

#define ID_RESET    601
#define ID_PAL      602
#define ID_ITER     603
#define ID_SAVE     604

/* Fixed-point scale: 1.0 = 16384L (14 fractional bits).
 * Guarding |x|,|y| < 32768L ensures x*x + y*y <= 2,147,352,578 < LONG_MAX. */
#define FP_SHIFT    14
#define FP_ONE      16384L
#define FP_HALF     8192L
#define FP_LIMIT    32768L
#define FP_ESCAPE   (4L * FP_ONE * FP_ONE)

static HINSTANCE g_hInst;
static unsigned char g_bits[DIB_BYTES];
static struct {
    BITMAPINFOHEADER h;
    RGBQUAD c[16];
} g_bmi;

static long g_cx_min = -36864L; /* -2.25 */
static long g_cx_max =  13926L; /* +0.85 */
static long g_cy_min = -18842L; /* -1.15 */
static long g_cy_max =  18842L; /* +1.15 */

static int g_max_iter = 48;
static int g_pal_idx = 0;
static int g_cur_row = 0;
static int g_rendering = 0;
static int g_zoom_lvl = 1;
static char g_status[80] = "Click to zoom IN | Right-click: zoom OUT";

static const char *g_pal_names[5] = {
    "Electric", "Fire", "Emerald", "Sunset", "MonoCRT"
};

static void set_rgb(int i, BYTE r, BYTE g, BYTE b) {
    g_bmi.c[i].rgbRed = r;
    g_bmi.c[i].rgbGreen = g;
    g_bmi.c[i].rgbBlue = b;
    g_bmi.c[i].rgbReserved = 0;
}

static void apply_palette(int idx) {
    int i;
    BYTE v;
    g_pal_idx = idx % 5;
    set_rgb(0, 0, 0, 0); /* Interior of Mandelbrot set is always black */
    for (i = 1; i < 16; i++) {
        v = (BYTE)(i * 17);
        switch (g_pal_idx) {
        case 0: /* Electric blue -> cyan -> white -> gold */
            if (i < 6)       set_rgb(i, 0, (BYTE)(i * 22), (BYTE)(80 + i * 32));
            else if (i < 11) set_rgb(i, (BYTE)((i - 5) * 40), (BYTE)(140 + (i - 5) * 22), 255);
            else             set_rgb(i, 255, (BYTE)(255 - (i - 11) * 28), (BYTE)(255 - (i - 11) * 55));
            break;
        case 1: /* Fire plasma */
            if (i < 6)       set_rgb(i, (BYTE)(i * 48), 0, 0);
            else if (i < 12) set_rgb(i, 255, (BYTE)((i - 5) * 40), 0);
            else             set_rgb(i, 255, 255, (BYTE)((i - 11) * 60));
            break;
        case 2: /* Emerald matrix */
            if (i < 9) set_rgb(i, 0, (BYTE)(i * 30), (BYTE)(i * 8));
            else       set_rgb(i, (BYTE)((i - 8) * 32), 255, (BYTE)(72 + (i - 8) * 24));
            break;
        case 3: /* Sunset purple -> magenta -> orange -> yellow */
            if (i < 6)       set_rgb(i, (BYTE)(i * 32), 0, (BYTE)(64 + i * 30));
            else if (i < 11) set_rgb(i, 255, (BYTE)((i - 6) * 32), (BYTE)(180 - (i - 6) * 30));
            else             set_rgb(i, 255, (BYTE)(160 + (i - 10) * 18), (BYTE)((i - 10) * 40));
            break;
        case 4: /* Monochrome green/gray CRT */
            set_rgb(i, (BYTE)(v / 2), v, (BYTE)(v / 2));
            break;
        }
    }
}

static void start_render(HWND hWnd) {
    g_cur_row = 0;
    g_rendering = 1;
    sprintf(g_status, "Rendering %dx%d (zoom %dx, iter %d)...", FW, FH, g_zoom_lvl, g_max_iter);
    SetTimer(hWnd, 1, 20, NULL);
}

static void reset_view(HWND hWnd) {
    g_cx_min = -36864L;
    g_cx_max =  13926L;
    g_cy_min = -18842L;
    g_cy_max =  18842L;
    g_zoom_lvl = 1;
    start_render(hWnd);
}

static long fp_mul_half(long x, long y) {
    /* Computes (2 * x * y) >> FP_SHIFT safely using (x * y) >> (FP_SHIFT - 1) */
    long p;
    p = x * y;
    if (p >= 0) return p >> (FP_SHIFT - 1);
    return -((-p) >> (FP_SHIFT - 1));
}

static long fp_div(long n) {
    if (n >= 0) return n >> FP_SHIFT;
    return -((-n) >> FP_SHIFT);
}

static void render_row(int y) {
    int x, iter;
    long cx, cy, zx, zy, xx, yy, nz;
    unsigned char col;
    unsigned char b;
    unsigned char *rowp;

    cy = g_cy_min + ((g_cy_max - g_cy_min) * (long)y) / (long)(FH - 1);
    rowp = &g_bits[y * ROW_BYTES];

    for (x = 0; x < FW; x += 2) {
        int sub;
        b = 0;
        for (sub = 0; sub < 2; sub++) {
            cx = g_cx_min + ((g_cx_max - g_cx_min) * (long)(x + sub)) / (long)(FW - 1);
            zx = 0;
            zy = 0;
            iter = 0;
            while (iter < g_max_iter) {
                if (zx >= FP_LIMIT || zx <= -FP_LIMIT || zy >= FP_LIMIT || zy <= -FP_LIMIT) {
                    break;
                }
                xx = zx * zx;
                yy = zy * zy;
                if (xx > FP_ESCAPE - yy) {
                    break;
                }
                nz = fp_div(xx - yy) + cx;
                zy = fp_mul_half(zx, zy) + cy;
                zx = nz;
                iter++;
            }
            if (iter >= g_max_iter) {
                col = 0;
            } else {
                col = (unsigned char)(1 + (iter % 15));
            }
            if (sub == 0) b = (unsigned char)(col << 4);
            else          b |= col;
        }
        rowp[x >> 1] = b;
    }
}

static void zoom_at(HWND hWnd, int mx, int my, int zoom_in) {
    long cx, cy, w, h, nw, nh;
    int px, py;
    if (mx < IMG_X || mx >= IMG_X + IMG_W || my < IMG_Y || my >= IMG_Y + IMG_H) {
        return;
    }
    px = (mx - IMG_X) * FW / IMG_W;
    /* Window Y=0 is top; bottom-up DIB y=FH-1 is top */
    py = (FH - 1) - ((my - IMG_Y) * FH / IMG_H);

    w = g_cx_max - g_cx_min;
    h = g_cy_max - g_cy_min;
    cx = g_cx_min + (w * (long)px) / (long)(FW - 1);
    cy = g_cy_min + (h * (long)py) / (long)(FH - 1);

    if (zoom_in) {
        if (w < 400L || h < 300L) {
            lstrcpy(g_status, "Max fixed-point zoom reached! Press Reset.");
            InvalidateRect(hWnd, NULL, FALSE);
            return;
        }
        nw = w / 2L;
        nh = h / 2L;
        g_zoom_lvl *= 2;
    } else {
        nw = w * 2L;
        nh = h * 2L;
        if (nw > 100000L) {
            reset_view(hWnd);
            return;
        }
        if (g_zoom_lvl > 1) g_zoom_lvl /= 2;
    }
    g_cx_min = cx - nw / 2L;
    g_cx_max = cx + nw / 2L;
    g_cy_min = cy - nh / 2L;
    g_cy_max = cy + nh / 2L;
    start_render(hWnd);
}

static void save_bmp(HWND hWnd) {
    HFILE hf;
    BITMAPFILEHEADER bfh;
    DWORD hdr_size;
    hdr_size = (DWORD)sizeof(BITMAPINFOHEADER) + (DWORD)(16 * sizeof(RGBQUAD));
    bfh.bfType = 0x4D42; /* 'BM' */
    bfh.bfSize = (DWORD)sizeof(BITMAPFILEHEADER) + hdr_size + (DWORD)DIB_BYTES;
    bfh.bfReserved1 = 0;
    bfh.bfReserved2 = 0;
    bfh.bfOffBits = (DWORD)sizeof(BITMAPFILEHEADER) + hdr_size;

    hf = _lcreat("C:\\WINDOWS\\FRACT.BMP", 0);
    if (hf == HFILE_ERROR) {
        lstrcpy(g_status, "Error saving C:\\WINDOWS\\FRACT.BMP");
    } else {
        _lwrite(hf, (LPCSTR)&bfh, sizeof(BITMAPFILEHEADER));
        _lwrite(hf, (LPCSTR)&g_bmi, (UINT)hdr_size);
        _lwrite(hf, (LPCSTR)g_bits, DIB_BYTES);
        _lclose(hf);
        lstrcpy(g_status, "Saved C:\\WINDOWS\\FRACT.BMP (16-color DIB)");
    }
    InvalidateRect(hWnd, NULL, TRUE);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    int i;
    char buf[80];
    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Reset",    WS_CHILD | WS_VISIBLE,  10, 8, 56, 24, hWnd, (HMENU)ID_RESET, g_hInst, NULL);
        CreateWindow("BUTTON", "Palette",  WS_CHILD | WS_VISIBLE,  72, 8, 66, 24, hWnd, (HMENU)ID_PAL,   g_hInst, NULL);
        CreateWindow("BUTTON", "Iters",    WS_CHILD | WS_VISIBLE, 144, 8, 54, 24, hWnd, (HMENU)ID_ITER,  g_hInst, NULL);
        CreateWindow("BUTTON", "Save BMP", WS_CHILD | WS_VISIBLE, 204, 8, 76, 24, hWnd, (HMENU)ID_SAVE,  g_hInst, NULL);
        start_render(hWnd);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_RESET) {
            reset_view(hWnd);
        } else if (wParam == ID_PAL) {
            apply_palette(g_pal_idx + 1);
            sprintf(g_status, "Palette: %s (16-color)", g_pal_names[g_pal_idx]);
        } else if (wParam == ID_ITER) {
            if (g_max_iter == 48) g_max_iter = 96;
            else if (g_max_iter == 96) g_max_iter = 24;
            else g_max_iter = 48;
            start_render(hWnd);
        } else if (wParam == ID_SAVE) {
            save_bmp(hWnd);
        }
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_TIMER:
        if (g_rendering) {
            for (i = 0; i < 6 && g_cur_row < FH; i++) {
                render_row(g_cur_row++);
            }
            if (g_cur_row >= FH) {
                g_rendering = 0;
                KillTimer(hWnd, 1);
                sprintf(g_status, "Ready | Zoom:%dx | Pal:%s | Iter:%d",
                    g_zoom_lvl, g_pal_names[g_pal_idx], g_max_iter);
            }
            rc.left = IMG_X; rc.top = IMG_Y; rc.right = IMG_X + IMG_W; rc.bottom = IMG_Y + IMG_H;
            InvalidateRect(hWnd, &rc, FALSE);
            rc.left = 0; rc.top = IMG_Y + IMG_H + 2; rc.right = 350; rc.bottom = IMG_Y + IMG_H + 40;
            InvalidateRect(hWnd, &rc, TRUE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        zoom_at(hWnd, (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), 1);
        return 0;
    case WM_RBUTTONDOWN:
        zoom_at(hWnd, (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), 0);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        rc.left = IMG_X - 2; rc.top = IMG_Y - 2;
        rc.right = IMG_X + IMG_W + 2; rc.bottom = IMG_Y + IMG_H + 2;
        FrameRect(hdc, &rc, GetStockObject(BLACK_BRUSH));
        StretchDIBits(hdc, IMG_X, IMG_Y, IMG_W, IMG_H, 0, 0, FW, FH,
                      g_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        TextOut(hdc, IMG_X, IMG_Y + IMG_H + 8, g_status, lstrlen(g_status));
        sprintf(buf, "L-Click: Zoom In 2x | R-Click: Zoom Out 2x | 14-bit fixed-pt");
        TextOut(hdc, IMG_X, IMG_Y + IMG_H + 24, buf, lstrlen(buf));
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
    g_bmi.h.biSize = sizeof(BITMAPINFOHEADER);
    g_bmi.h.biWidth = FW;
    g_bmi.h.biHeight = FH; /* Positive = bottom-up DIB */
    g_bmi.h.biPlanes = 1;
    g_bmi.h.biBitCount = 4;
    g_bmi.h.biCompression = BI_RGB;
    g_bmi.h.biSizeImage = DIB_BYTES;
    g_bmi.h.biClrUsed = 16;
    g_bmi.h.biClrImportant = 16;
    apply_palette(0);

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_CROSS);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Fract92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Fract92Class", "FRACT92 - Mandelbrot Explorer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        150, 40, 356, 358, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
