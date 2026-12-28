#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>

/*
 * S3BENCH.EXE - S3 Trio64 Register Inspector & 2D Blitter Benchmark
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Safe CR38/CR39 unlock/save/restore S3 Trio64 register inspector
 *     (CR2E, CR2F, CR30, CR31, CR32, CR36, CR37, CR38, CR39, CR3A,
 *      CR40, CR43, CR51, CR58, CR69, CR0C, CR0D, CR13 + GP_STAT 0x9AE8).
 *   - Live 256-color VGA DAC palette matrix (read via 0x3C7/0x3C9) with
 *     click-to-inspect RGB swatch readout.
 *   - 6-stage 2D blitter benchmark comparing software fills/scrolls vs
 *     GDI/S3FUT accelerated PatBlt, FillRect, BitBlt scroll & DIB sweep,
 *     rendering a color-coded MPix/s bar chart + report export.
 */

#define ID_RUN      201
#define ID_REFRESH  202
#define ID_SAVE     203

#define STAGE_X     14
#define STAGE_Y     212
#define STAGE_W     240
#define STAGE_H     144

#define PAL_X       412
#define PAL_Y       44
#define PAL_CELL    10

#define N_BENCH     6

typedef struct tagBMI256 {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[256];
} BMI256;

typedef struct tagBREC {
    const char *name;
    DWORD       ms;
    DWORD       mpix10;  /* MPix/s * 10 (fixed point) */
    DWORD       pixels;
    COLORREF    col;
    int         valid;
} BREC;

static HINSTANCE g_hInst = NULL;
static HWND      g_hWnd  = NULL;

static BREC g_res[N_BENCH] = {
    { "SW Byte PatFill",   0, 0, 0, RGB(220,  80,  80), 0 },
    { "SW Solid Fill",     0, 0, 0, RGB(230, 140,  60), 0 },
    { "GDI PatBlt (S3)",   0, 0, 0, RGB( 60, 200, 120), 0 },
    { "GDI FillRect (S3)", 0, 0, 0, RGB( 60, 190, 230), 0 },
    { "GDI BitBlt Scroll", 0, 0, 0, RGB(120, 140, 255), 0 },
    { "DIB Stretch Sweep", 0, 0, 0, RGB(210, 110, 250), 0 }
};

static BYTE g_cr[20];
static BYTE g_dac[256][3];
static WORD g_gpStat = 0;
static WORD g_advFunc = 0;
static int  g_isS3 = 0;
static int  g_selPal = 0;
static char g_status[96] = "Click 'Run Benchmark' to compare SW vs GDI/S3 accelerated fills.";

static const BYTE g_crIdx[18] = {
    0x38, 0x39, 0x30, 0x2E, 0x2F, 0x31,
    0x32, 0x36, 0x37, 0x3A, 0x40, 0x43,
    0x51, 0x58, 0x69, 0x0C, 0x0D, 0x13
};

static const char *g_crName[18] = {
    "CR38", "CR39", "CR30", "CR2E", "CR2F", "CR31",
    "CR32", "CR36", "CR37", "CR3A", "CR40", "CR43",
    "CR51", "CR58", "CR69", "CR0C", "CR0D", "CR13"
};

static BYTE read_crtc(BYTE idx) {
    outp(0x3D4, idx);
    return (BYTE)inp(0x3D5);
}

static void write_crtc(BYTE idx, BYTE val) {
    outp(0x3D4, idx);
    outp(0x3D5, val);
}

static const char *chip_name(BYTE cr30, BYTE cr2e) {
    if (cr30 == 0xE1) {
        if (cr2e == 0x11) return "S3 Trio64 (86C764)";
        if (cr2e == 0x10) return "S3 Trio32 (86C732)";
        return "S3 Trio64/32 Family";
    }
    if (cr30 == 0xC0) return "S3 Vision864";
    if (cr30 == 0xD0) return "S3 Vision964";
    if (cr30 == 0x90) return "S3 86C928";
    if (cr30 == 0xA0) return "S3 86C801/805";
    if (cr30 == 0x81) return "S3 86C911";
    if (cr30 == 0x82) return "S3 86C924";
    if (cr30 >= 0x80) return "S3 Compatible SVGA";
    return "Standard VGA / Non-S3";
}

static const char *vram_size(BYTE cr36) {
    switch ((cr36 >> 5) & 7) {
    case 0: return "4 MB";
    case 2: return "3 MB";
    case 4: return "2 MB";
    case 6: return "1 MB";
    case 7: return "512 KB";
    default: return "Auto/2MB";
    }
}

static void probe_hardware(void) {
    BYTE old38, old39;
    int i;

    old38 = read_crtc(0x38);
    old39 = read_crtc(0x39);
    g_cr[0] = old38;
    g_cr[1] = old39;

    /* Unlock S3 extended registers safely */
    write_crtc(0x38, 0x48);
    write_crtc(0x39, 0xA5);

    for (i = 2; i < 18; i++) {
        g_cr[i] = read_crtc(g_crIdx[i]);
    }

    g_isS3 = (g_cr[2] >= 0x80) ? 1 : 0;
    if (g_isS3) {
        g_gpStat  = (WORD)inpw(0x9AE8);
        g_advFunc = (WORD)inpw(0x4AE8);
    } else {
        g_gpStat  = 0;
        g_advFunc = 0;
    }

    /* Restore original CR38/CR39 lock state immediately */
    write_crtc(0x39, old39);
    write_crtc(0x38, old38);

    /* Sample live 256-color VGA DAC palette (6-bit per channel -> 8-bit) */
    outp(0x3C7, 0);
    for (i = 0; i < 256; i++) {
        g_dac[i][0] = (BYTE)((inp(0x3C9) & 0x3F) << 2);
        g_dac[i][1] = (BYTE)((inp(0x3C9) & 0x3F) << 2);
        g_dac[i][2] = (BYTE)((inp(0x3C9) & 0x3F) << 2);
    }
}

static void record_bench(int idx, DWORD pixels, DWORD t0, DWORD t1) {
    DWORD ms = t1 - t0;
    if (ms == 0) ms = 1;
    g_res[idx].ms     = ms;
    g_res[idx].pixels = pixels;
    g_res[idx].mpix10 = (pixels / 100L) / ms;
    g_res[idx].valid  = 1;
}

static void run_benchmarks(HWND hWnd) {
    HDC hdc;
    HGLOBAL hMem;
    BYTE far *buf;
    BMI256 bmi;
    HBITMAP hPatBmp;
    HBRUSH hPatBr, oldBr, hSolid[4];
    RECT r;
    WORD patBits[8];
    DWORD t0, t1, pix;
    int iter, x, y, i;
    BYTE col;

    hdc = GetDC(hWnd);
    hMem = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)STAGE_W * STAGE_H);
    if (!hMem) {
        ReleaseDC(hWnd, hdc);
        return;
    }
    buf = (BYTE far *)GlobalLock(hMem);

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = STAGE_W;
    bmi.bmiHeader.biHeight      = -STAGE_H;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 8;
    bmi.bmiHeader.biCompression = BI_RGB;
    for (i = 0; i < 256; i++) {
        bmi.bmiColors[i].rgbRed   = (BYTE)((i * 3) & 255);
        bmi.bmiColors[i].rgbGreen = (BYTE)((i * 5) & 255);
        bmi.bmiColors[i].rgbBlue  = (BYTE)((255 - i) & 255);
    }

    /* 8x8 checkerboard pattern brush */
    patBits[0] = 0xAA; patBits[1] = 0x55;
    patBits[2] = 0xAA; patBits[3] = 0x55;
    patBits[4] = 0xAA; patBits[5] = 0x55;
    patBits[6] = 0xAA; patBits[7] = 0x55;
    hPatBmp = CreateBitmap(8, 8, 1, 1, patBits);
    hPatBr  = CreatePatternBrush(hPatBmp);

    hSolid[0] = CreateSolidBrush(RGB(0, 128, 220));
    hSolid[1] = CreateSolidBrush(RGB(220, 64, 160));
    hSolid[2] = CreateSolidBrush(RGB(32, 200, 160));
    hSolid[3] = CreateSolidBrush(RGB(240, 180, 48));

    pix = (DWORD)STAGE_W * STAGE_H;

    /* 1. SW Byte-by-byte Pattern Fill */
    t0 = GetTickCount();
    for (iter = 0; iter < 40; iter++) {
        for (y = 0; y < STAGE_H; y++) {
            BYTE far *row = buf + (long)y * STAGE_W;
            for (x = 0; x < STAGE_W; x++) {
                row[x] = (BYTE)(((x ^ y) + iter) & 0xFF);
            }
        }
        SetDIBitsToDevice(hdc, STAGE_X, STAGE_Y, STAGE_W, STAGE_H,
                          0, 0, 0, STAGE_H, buf,
                          (BITMAPINFO FAR *)&bmi, DIB_RGB_COLORS);
    }
    t1 = GetTickCount();
    record_bench(0, pix * 40L, t0, t1);

    /* 2. SW Solid Memory Fill */
    t0 = GetTickCount();
    for (iter = 0; iter < 80; iter++) {
        col = (BYTE)((iter * 13) & 0xFF);
        for (y = 0; y < STAGE_H; y++) {
            _fmemset(buf + (long)y * STAGE_W, col, STAGE_W);
        }
        SetDIBitsToDevice(hdc, STAGE_X, STAGE_Y, STAGE_W, STAGE_H,
                          0, 0, 0, STAGE_H, buf,
                          (BITMAPINFO FAR *)&bmi, DIB_RGB_COLORS);
    }
    t1 = GetTickCount();
    record_bench(1, pix * 80L, t0, t1);

    /* 3. GDI PatBlt (routed through S3FUT.DRV accelerated path) */
    oldBr = SelectObject(hdc, hPatBr);
    t0 = GetTickCount();
    for (iter = 0; iter < 240; iter++) {
        SetTextColor(hdc, RGB((iter * 9) & 255, (iter * 5) & 255, 220));
        SetBkColor(hdc, RGB(16, 24, 48));
        PatBlt(hdc, STAGE_X, STAGE_Y, STAGE_W, STAGE_H, PATCOPY);
    }
    t1 = GetTickCount();
    SelectObject(hdc, oldBr);
    record_bench(2, pix * 240L, t0, t1);

    /* 4. GDI FillRect solid fills (S3FUT.DRV) */
    r.left = STAGE_X; r.top = STAGE_Y;
    r.right = STAGE_X + STAGE_W; r.bottom = STAGE_Y + STAGE_H;
    t0 = GetTickCount();
    for (iter = 0; iter < 240; iter++) {
        FillRect(hdc, &r, hSolid[iter & 3]);
    }
    t1 = GetTickCount();
    record_bench(3, pix * 240L, t0, t1);

    /* 5. GDI BitBlt SRCCOPY scroll */
    t0 = GetTickCount();
    for (iter = 0; iter < 160; iter++) {
        BitBlt(hdc, STAGE_X, STAGE_Y, STAGE_W, STAGE_H - 2,
               hdc, STAGE_X, STAGE_Y + 2, SRCCOPY);
        r.top = STAGE_Y + STAGE_H - 2;
        r.bottom = STAGE_Y + STAGE_H;
        FillRect(hdc, &r, hSolid[iter & 3]);
    }
    t1 = GetTickCount();
    record_bench(4, pix * 160L, t0, t1);

    /* 6. DIB StretchDIBits sweep */
    t0 = GetTickCount();
    for (iter = 0; iter < 60; iter++) {
        StretchDIBits(hdc, STAGE_X, STAGE_Y, STAGE_W, STAGE_H,
                      0, 0, STAGE_W / 2, STAGE_H / 2,
                      buf, (BITMAPINFO FAR *)&bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    }
    t1 = GetTickCount();
    record_bench(5, pix * 60L, t0, t1);

    DeleteObject(hPatBr);
    DeleteObject(hPatBmp);
    for (i = 0; i < 4; i++) DeleteObject(hSolid[i]);

    GlobalUnlock(hMem);
    GlobalFree(hMem);
    ReleaseDC(hWnd, hdc);

    lstrcpy(g_status, "Benchmark complete! Compare SW Byte PatFill vs GDI/S3 accelerated bars.");
    InvalidateRect(hWnd, NULL, FALSE);
}

static void save_report(void) {
    FILE *fp;
    int i;
    fp = fopen("C:\\LOGS\\S3BENCH.TXT", "wt");
    if (!fp) {
        lstrcpy(g_status, "Could not open C:\\LOGS\\S3BENCH.TXT for write.");
        return;
    }
    fprintf(fp, "S3BENCH Hardware Register & 2D Blitter Report\n");
    fprintf(fp, "Chip: %s  VRAM: %s  S3=%d\n",
            chip_name(g_cr[2], g_cr[3]), vram_size(g_cr[7]), g_isS3);
    fprintf(fp, "GP_STAT(9AE8)=%04X  ADVFUNC(4AE8)=%04X\n", g_gpStat, g_advFunc);
    for (i = 0; i < 18; i++) {
        fprintf(fp, "%s=%02X%s", g_crName[i], g_cr[i], (i % 6 == 5) ? "\n" : "  ");
    }
    fprintf(fp, "\n2D Blitter Benchmarks:\n");
    for (i = 0; i < N_BENCH; i++) {
        if (g_res[i].valid) {
            fprintf(fp, "%-18s %5lu ms  %4lu.%lu MPix/s\n",
                    g_res[i].name, g_res[i].ms,
                    g_res[i].mpix10 / 10L, g_res[i].mpix10 % 10L);
        }
    }
    fclose(fp);
    lstrcpy(g_status, "Saved report to C:\\LOGS\\S3BENCH.TXT");
}

static void paint_wnd(HWND hWnd) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc, cell;
    HBRUSH br;
    HPEN pen, oldP;
    HFONT oldF;
    int i, r, c, barW;
    DWORD maxM = 10;
    char buf[120];

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);

    br = CreateSolidBrush(RGB(20, 24, 36));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    oldF = SelectObject(hdc, GetStockObject(ANSI_FIXED_FONT));
    SetBkMode(hdc, TRANSPARENT);

    /* Top Register Inspector Box */
    rc.left = 14; rc.top = 42; rc.right = 398; rc.bottom = 198;
    br = CreateSolidBrush(RGB(12, 16, 28));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    SetTextColor(hdc, RGB(80, 240, 255));
    wsprintf(buf, "CHIP: %s  VRAM: %s",
             (LPSTR)chip_name(g_cr[2], g_cr[3]),
             (LPSTR)vram_size(g_cr[7]));
    TextOut(hdc, 22, 48, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(255, 224, 128));
    wsprintf(buf, "GP_STAT(9AE8)=%04X [%s]  ADVFUNC(4AE8)=%04X",
             g_gpStat,
             (g_gpStat & 0x0200) ? (LPSTR)"BUSY" : (LPSTR)"IDLE",
             g_advFunc);
    TextOut(hdc, 22, 66, buf, lstrlen(buf));

    /* 3 rows x 6 cols of CRTC/S3 registers */
    for (i = 0; i < 18; i++) {
        int colX = 22 + (i % 6) * 62;
        int rowY = 90 + (i / 6) * 20;
        SetTextColor(hdc, (i < 2) ? RGB(255, 160, 220) : RGB(170, 255, 180));
        wsprintf(buf, "%s:%02X", (LPSTR)g_crName[i], g_cr[i]);
        TextOut(hdc, colX, rowY, buf, lstrlen(buf));
    }

    SetTextColor(hdc, RGB(180, 196, 224));
    wsprintf(buf, "CR38/CR39 lock state restored safely after probe. S3=%s",
             g_isS3 ? (LPSTR)"YES" : (LPSTR)"NO");
    TextOut(hdc, 22, 156, buf, lstrlen(buf));
    wsprintf(buf, "CR13 Pitch=%d bytes/line  StartAddr=%02X%02X",
             (int)g_cr[17] * 8, g_cr[15], g_cr[16]);
    TextOut(hdc, 22, 174, buf, lstrlen(buf));

    /* Right: Live 256-color DAC Palette Matrix */
    for (r = 0; r < 16; r++) {
        for (c = 0; c < 16; c++) {
            int idx = r * 16 + c;
            cell.left   = PAL_X + c * PAL_CELL;
            cell.top    = PAL_Y + r * PAL_CELL;
            cell.right  = cell.left + PAL_CELL - 1;
            cell.bottom = cell.top + PAL_CELL - 1;
            br = CreateSolidBrush(RGB(g_dac[idx][0], g_dac[idx][1], g_dac[idx][2]));
            FillRect(hdc, &cell, br);
            DeleteObject(br);
            if (idx == g_selPal) {
                pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
                oldP = SelectObject(hdc, pen);
                MoveTo(hdc, cell.left, cell.top); LineTo(hdc, cell.right, cell.top);
                LineTo(hdc, cell.right, cell.bottom); LineTo(hdc, cell.left, cell.bottom);
                LineTo(hdc, cell.left, cell.top);
                SelectObject(hdc, oldP);
                DeleteObject(pen);
            }
        }
    }
    SetTextColor(hdc, RGB(220, 232, 255));
    wsprintf(buf, "DAC[%3d]=#%02X%02X%02X", g_selPal,
             g_dac[g_selPal][0], g_dac[g_selPal][1], g_dac[g_selPal][2]);
    TextOut(hdc, PAL_X, PAL_Y + 166, buf, lstrlen(buf));

    /* Stage frame */
    pen = CreatePen(PS_SOLID, 1, RGB(80, 120, 180));
    oldP = SelectObject(hdc, pen);
    MoveTo(hdc, STAGE_X - 1, STAGE_Y - 1);
    LineTo(hdc, STAGE_X + STAGE_W, STAGE_Y - 1);
    LineTo(hdc, STAGE_X + STAGE_W, STAGE_Y + STAGE_H);
    LineTo(hdc, STAGE_X - 1, STAGE_Y + STAGE_H);
    LineTo(hdc, STAGE_X - 1, STAGE_Y - 1);
    SelectObject(hdc, oldP);
    DeleteObject(pen);

    SetTextColor(hdc, RGB(140, 170, 210));
    TextOut(hdc, STAGE_X + 26, STAGE_Y + 64, "2D BLITTER TEST STAGE", 21);

    /* Right of stage: Benchmark Bar Chart */
    for (i = 0; i < N_BENCH; i++) {
        if (g_res[i].valid && g_res[i].mpix10 > maxM) {
            maxM = g_res[i].mpix10;
        }
    }
    for (i = 0; i < N_BENCH; i++) {
        int by = STAGE_Y + i * 24;
        SetTextColor(hdc, RGB(220, 230, 245));
        TextOut(hdc, 268, by, g_res[i].name, lstrlen(g_res[i].name));

        cell.left = 268; cell.top = by + 13;
        cell.right = 268 + 200; cell.bottom = by + 21;
        br = CreateSolidBrush(RGB(36, 42, 58));
        FillRect(hdc, &cell, br);
        DeleteObject(br);

        if (g_res[i].valid) {
            barW = (int)((g_res[i].mpix10 * 200L) / maxM);
            if (barW < 3) barW = 3;
            if (barW > 200) barW = 200;
            cell.right = cell.left + barW;
            br = CreateSolidBrush(g_res[i].col);
            FillRect(hdc, &cell, br);
            DeleteObject(br);

            SetTextColor(hdc, RGB(255, 248, 180));
            wsprintf(buf, "%lu.%lu MP/s (%lums)",
                     g_res[i].mpix10 / 10L, g_res[i].mpix10 % 10L, g_res[i].ms);
            TextOut(hdc, 474, by + 6, buf, lstrlen(buf));
        } else {
            SetTextColor(hdc, RGB(120, 130, 150));
            TextOut(hdc, 474, by + 6, "--", 2);
        }
    }

    /* Bottom status bar */
    SetTextColor(hdc, RGB(120, 255, 210));
    TextOut(hdc, 14, 368, g_status, lstrlen(g_status));

    SelectObject(hdc, oldF);
    EndPaint(hWnd, &ps);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    int mx, my;
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        probe_hardware();
        CreateWindow("BUTTON", "Run Benchmark",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            14, 10, 118, 24, hWnd, (HMENU)ID_RUN, g_hInst, NULL);
        CreateWindow("BUTTON", "Refresh S3 Regs",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            140, 10, 124, 24, hWnd, (HMENU)ID_REFRESH, g_hInst, NULL);
        CreateWindow("BUTTON", "Save Report",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            272, 10, 102, 24, hWnd, (HMENU)ID_SAVE, g_hInst, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_RUN) {
            run_benchmarks(hWnd);
        } else if (wParam == ID_REFRESH) {
            probe_hardware();
            lstrcpy(g_status, "S3 CRTC/DAC registers refreshed safely.");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_SAVE) {
            save_report();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN:
        mx = (int)(short)LOWORD(lParam);
        my = (int)(short)HIWORD(lParam);
        if (mx >= PAL_X && mx < PAL_X + 16 * PAL_CELL &&
            my >= PAL_Y && my < PAL_Y + 16 * PAL_CELL) {
            g_selPal = ((my - PAL_Y) / PAL_CELL) * 16 + ((mx - PAL_X) / PAL_CELL);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        paint_wnd(hWnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)lpCmd;
    g_hInst = hInst;
    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInst;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = GetStockObject(BLACK_BRUSH);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = "S3Bench92Class";
        if (!RegisterClass(&wc)) return 0;
    }
    hWnd = CreateWindow("S3Bench92Class",
                        "S3BENCH - S3 Trio64 Inspector & 2D Blitter Benchmark",
                        WS_OVERLAPPEDWINDOW,
                        88, 64, 616, 424,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
