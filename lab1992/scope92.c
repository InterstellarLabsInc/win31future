#include <windows.h>
#include <conio.h>
#include <stdio.h>

/* SCOPE92.EXE - Phosphor CRT Oscilloscope & 16-Band Spectrum Analyzer */

#define MODE_SINE   0
#define MODE_SQUARE 1
#define MODE_SAW    2
#define MODE_CHORD  3
#define MODE_NOISE  4

#define ID_SINE     201
#define ID_SQUARE   202
#define ID_SAW      203
#define ID_CHORD    204
#define ID_NOISE    205
#define ID_FREEZE   206
#define ID_FREQ_DN  207
#define ID_FREQ_UP  208
#define ID_TONE     209

#define NUM_BANDS   16
#define MAX_SAMPLES 256

static HINSTANCE g_hInst;
static int g_mode = MODE_SINE;
static int g_freeze = 0;
static int g_freq = 3;         /* visible harmonic cycles across CRT */
static int g_phase = 0;
static int g_tone_on = 0;
static unsigned int g_lfsr = 0xACE1U;

static int g_prev_y[MAX_SAMPLES];
static int g_has_prev = 0;
static int g_bands[NUM_BANDS];
static int g_peaks[NUM_BANDS];

/* 64-entry quarter-sine lookup scaled -127..+127 */
static const int g_sin_q[65] = {
      0,   3,   6,   9,  12,  16,  19,  22,
     25,  28,  31,  34,  37,  40,  43,  46,
     49,  51,  54,  57,  60,  63,  65,  68,
     71,  73,  76,  78,  81,  83,  85,  88,
     90,  92,  94,  96,  98, 100, 102, 104,
    106, 107, 109, 111, 112, 113, 115, 116,
    117, 118, 120, 121, 122, 122, 123, 124,
    125, 125, 126, 126, 126, 127, 127, 127, 127
};

static const char *g_mode_names[5] = {
    "SINE", "SQUARE", "SAWTOOTH", "CHORD", "NOISE"
};

static int sin256(int a) {
    a &= 255;
    if (a <= 64)  return  g_sin_q[a];
    if (a <= 128) return  g_sin_q[128 - a];
    if (a <= 192) return -g_sin_q[a - 128];
    return -g_sin_q[256 - a];
}

static int noise_step(void) {
    unsigned int bit;
    bit = ((g_lfsr >> 0) ^ (g_lfsr >> 2) ^ (g_lfsr >> 3) ^ (g_lfsr >> 5)) & 1U;
    g_lfsr = (g_lfsr >> 1) | (bit << 15);
    return (int)(g_lfsr & 255U) - 128;
}

static void opl_write(unsigned char reg, unsigned char val) {
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 35; i++) inp(0x388);
}

static void opl_sync_tone(void) {
    unsigned int fn;
    if (!g_tone_on) {
        opl_write(0xB0, 0x00);
        return;
    }
    opl_write(0x01, 0x20);
    opl_write(0x20, 0x01);
    opl_write(0x40, (unsigned char)(g_mode == MODE_SINE ? 0x3F : (g_mode == MODE_SQUARE ? 0x04 : 0x10)));
    opl_write(0x60, 0xF0);
    opl_write(0x80, 0xF7);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x10);
    opl_write(0x63, 0xF0);
    opl_write(0x83, 0xF7);
    opl_write(0xC0, (unsigned char)(g_mode == MODE_NOISE ? 0x0E : 0x04));
    opl_write(0xE3, (unsigned char)(g_mode == MODE_SAW ? 0x02 : 0x00));
    fn = (unsigned int)(260 + g_freq * 60);
    if (fn > 950) fn = 950;
    opl_write(0xB0, 0x00);
    opl_write(0xA0, (unsigned char)(fn & 0xFF));
    opl_write(0xB0, (unsigned char)(0x20 | (4 << 2) | ((fn >> 8) & 3)));
}

static int sample_wave(int idx, int n) {
    int a;
    long v;
    a = (idx * g_freq * 256) / n + g_phase;
    switch (g_mode) {
    case MODE_SINE:
        return sin256(a);
    case MODE_SQUARE:
        /* Odd harmonic synthesis (Gibbs overshoot look) */
        v = (long)sin256(a) * 100L;
        v += (long)sin256(a * 3) * 33L;
        v += (long)sin256(a * 5) * 20L;
        v += (long)sin256(a * 7) * 14L;
        v = v / 115L;
        if (v > 127) v = 127;
        if (v < -127) v = -127;
        return (int)v;
    case MODE_SAW:
        /* Harmonic sawtooth synthesis */
        v = (long)sin256(a) * 64L;
        v -= (long)sin256(a * 2) * 32L;
        v += (long)sin256(a * 3) * 21L;
        v -= (long)sin256(a * 4) * 16L;
        v += (long)sin256(a * 5) * 13L;
        v = v / 70L;
        if (v > 127) v = 127;
        if (v < -127) v = -127;
        return (int)v;
    case MODE_CHORD:
        /* Triad chord beating (1 : 1.25 : 1.5 ratio approximation) */
        v = (long)sin256(a);
        v += (long)sin256((a * 5) / 4 + (g_phase >> 1));
        v += (long)sin256((a * 3) / 2 - (g_phase >> 1));
        return (int)(v / 3L);
    case MODE_NOISE:
        return (noise_step() * 7) / 8;
    }
    return 0;
}

static void update_spectrum(void) {
    int i;
    int target;
    int jitter;
    for (i = 0; i < NUM_BANDS; i++) {
        jitter = ((int)((g_lfsr ^ (unsigned int)(i * 37 + g_phase * 3)) & 15U)) - 7;
        if (g_mode == MODE_SINE) {
            target = (i == g_freq) ? 100 : ((i == g_freq - 1 || i == g_freq + 1) ? 28 : 4);
        } else if (g_mode == MODE_SQUARE) {
            if (i >= g_freq && ((i - g_freq) % 2 == 0)) {
                target = 96 / (1 + (i - g_freq) / 2);
            } else {
                target = 6;
            }
        } else if (g_mode == MODE_SAW) {
            if (i >= g_freq) {
                target = 98 / (1 + (i - g_freq) / 2);
            } else {
                target = 8;
            }
        } else if (g_mode == MODE_CHORD) {
            if (i == g_freq || i == g_freq + 2 || i == g_freq + 4) {
                target = 88 + (sin256(g_phase * 2 + i * 40) >> 3);
            } else if (i == g_freq + 1 || i == g_freq + 3) {
                target = 28;
            } else {
                target = 5;
            }
        } else {
            target = 48 + (jitter * 5);
        }
        target += jitter;
        if (target < 2) target = 2;
        if (target > 100) target = 100;
        /* Smooth attack/decay */
        g_bands[i] = (g_bands[i] * 2 + target * 3) / 5;
        if (g_bands[i] >= g_peaks[i]) {
            g_peaks[i] = g_bands[i];
        } else if (g_peaks[i] > 2) {
            g_peaks[i] -= 2;
        }
    }
}

static void render_crt(HDC hdc, int w, int h) {
    HDC memDC;
    HBITMAP hBm;
    HBITMAP hOldBm;
    HBRUSH hBr;
    HPEN pGrid;
    HPEN pTrail;
    HPEN pGlow;
    HPEN pCore;
    HPEN pOld;
    HFONT hFont;
    HFONT hOldFont;
    RECT rc;
    int sx, sy, sw, sh;
    int midY, ampY;
    int spx, spy, spw, sph;
    int i, x, y, py;
    int pts;
    int barW, barH;
    char buf[64];

    memDC = CreateCompatibleDC(hdc);
    hBm = CreateCompatibleBitmap(hdc, w, h);
    if (!memDC || !hBm) {
        if (hBm) DeleteObject(hBm);
        if (memDC) DeleteDC(memDC);
        memDC = hdc;
        hOldBm = NULL;
    } else {
        hOldBm = SelectObject(memDC, hBm);
    }

    /* Dark phosphor CRT backdrop */
    rc.left = 0; rc.top = 0; rc.right = w; rc.bottom = h;
    hBr = CreateSolidBrush(RGB(0, 12, 6));
    FillRect(memDC, &rc, hBr);
    DeleteObject(hBr);

    sx = 12; sy = 26; sw = w - 24; sh = (h - 90) * 58 / 100;
    if (sh < 60) sh = 60;
    midY = sy + sh / 2;
    ampY = sh / 2 - 10;

    /* Graticule box */
    pGrid = CreatePen(PS_SOLID, 1, RGB(0, 56, 28));
    pOld = SelectObject(memDC, pGrid);
    for (i = 0; i <= 8; i++) {
        x = sx + (i * sw) / 8;
        MoveTo(memDC, x, sy);
        LineTo(memDC, x, sy + sh);
    }
    for (i = 0; i <= 6; i++) {
        y = sy + (i * sh) / 6;
        MoveTo(memDC, sx, y);
        LineTo(memDC, sx + sw, y);
    }
    SelectObject(memDC, pOld);
    DeleteObject(pGrid);

    /* Center crosshair brighter */
    pGrid = CreatePen(PS_SOLID, 1, RGB(0, 96, 48));
    SelectObject(memDC, pGrid);
    MoveTo(memDC, sx, midY);
    LineTo(memDC, sx + sw, midY);
    MoveTo(memDC, sx + sw / 2, sy);
    LineTo(memDC, sx + sw / 2, sy + sh);
    SelectObject(memDC, pOld);
    DeleteObject(pGrid);

    /* Waveform trace */
    pts = sw / 2;
    if (pts > MAX_SAMPLES) pts = MAX_SAMPLES;
    if (pts < 16) pts = 16;

    /* Dim afterglow trail */
    if (g_has_prev) {
        pTrail = CreatePen(PS_SOLID, 1, RGB(0, 110, 44));
        SelectObject(memDC, pTrail);
        for (i = 0; i < pts; i++) {
            x = sx + (i * sw) / (pts - 1);
            y = midY - (g_prev_y[i] * ampY) / 127;
            if (i == 0) MoveTo(memDC, x, y);
            else LineTo(memDC, x, y);
        }
        SelectObject(memDC, pOld);
        DeleteObject(pTrail);
    }

    /* Bright outer glow */
    pGlow = CreatePen(PS_SOLID, 3, RGB(0, 190, 72));
    SelectObject(memDC, pGlow);
    for (i = 0; i < pts; i++) {
        x = sx + (i * sw) / (pts - 1);
        py = sample_wave(i, pts);
        y = midY - (py * ampY) / 127;
        if (i == 0) MoveTo(memDC, x, y);
        else LineTo(memDC, x, y);
        if (!g_freeze) {
            g_prev_y[i] = py;
        }
    }
    SelectObject(memDC, pOld);
    DeleteObject(pGlow);

    /* Crisp white-green phosphor core */
    pCore = CreatePen(PS_SOLID, 1, RGB(170, 255, 190));
    SelectObject(memDC, pCore);
    for (i = 0; i < pts; i++) {
        x = sx + (i * sw) / (pts - 1);
        py = g_prev_y[i];
        y = midY - (py * ampY) / 127;
        if (i == 0) MoveTo(memDC, x, y);
        else LineTo(memDC, x, y);
    }
    SelectObject(memDC, pOld);
    DeleteObject(pCore);
    g_has_prev = 1;

    /* 16-Band Spectrum Analyzer */
    spx = sx; spy = sy + sh + 16; spw = sw; sph = h - 46 - spy;
    if (sph < 36) sph = 36;
    pGrid = CreatePen(PS_SOLID, 1, RGB(0, 64, 32));
    SelectObject(memDC, pGrid);
    MoveTo(memDC, spx, spy + sph);
    LineTo(memDC, spx + spw, spy + sph);
    MoveTo(memDC, spx, spy);
    LineTo(memDC, spx, spy + sph);
    SelectObject(memDC, pOld);
    DeleteObject(pGrid);

    barW = spw / NUM_BANDS;
    for (i = 0; i < NUM_BANDS; i++) {
        x = spx + i * barW + 3;
        barH = (g_bands[i] * (sph - 4)) / 100;
        if (barH < 2) barH = 2;
        rc.left = x;
        rc.right = x + barW - 6;
        rc.bottom = spy + sph - 1;
        rc.top = rc.bottom - barH;
        hBr = CreateSolidBrush((g_bands[i] > 78) ? RGB(180, 255, 80) : RGB(0, 210, 80));
        FillRect(memDC, &rc, hBr);
        DeleteObject(hBr);

        /* Peak-hold cap */
        y = spy + sph - 2 - (g_peaks[i] * (sph - 4)) / 100;
        rc.top = y - 2;
        rc.bottom = y;
        hBr = CreateSolidBrush(RGB(220, 255, 160));
        FillRect(memDC, &rc, hBr);
        DeleteObject(hBr);
    }

    /* Telemetry header */
    hFont = CreateFont(13, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Courier");
    if (!hFont) hFont = GetStockObject(SYSTEM_FIXED_FONT);
    hOldFont = SelectObject(memDC, hFont);
    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, RGB(80, 255, 140));
    sprintf(buf, "SCOPE92  MODE:%-8s  HARMONIC:%2d  %s  20Hz",
        g_mode_names[g_mode], g_freq, g_freeze ? "[HOLD]" : "[LIVE]");
    TextOut(memDC, 12, 6, buf, lstrlen(buf));
    SetTextColor(memDC, RGB(0, 180, 90));
    TextOut(memDC, 12, spy - 13, "16-BAND SPECTRUM ANALYZER", 25);
    SelectObject(memDC, hOldFont);
    if (hFont != GetStockObject(SYSTEM_FIXED_FONT)) DeleteObject(hFont);

    if (memDC != hdc) {
        BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, hOldBm);
        DeleteObject(hBm);
        DeleteDC(memDC);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    int bh;
    switch (msg) {
    case WM_CREATE:
        GetClientRect(hWnd, &rc);
        bh = rc.bottom - 30;
        CreateWindow("BUTTON", "Sine",   WS_CHILD | WS_VISIBLE,   8, bh, 46, 24, hWnd, (HMENU)ID_SINE,    g_hInst, NULL);
        CreateWindow("BUTTON", "Square", WS_CHILD | WS_VISIBLE,  56, bh, 52, 24, hWnd, (HMENU)ID_SQUARE,  g_hInst, NULL);
        CreateWindow("BUTTON", "Saw",    WS_CHILD | WS_VISIBLE, 110, bh, 42, 24, hWnd, (HMENU)ID_SAW,     g_hInst, NULL);
        CreateWindow("BUTTON", "Chord",  WS_CHILD | WS_VISIBLE, 154, bh, 48, 24, hWnd, (HMENU)ID_CHORD,   g_hInst, NULL);
        CreateWindow("BUTTON", "Noise",  WS_CHILD | WS_VISIBLE, 204, bh, 48, 24, hWnd, (HMENU)ID_NOISE,   g_hInst, NULL);
        CreateWindow("BUTTON", "Hold",   WS_CHILD | WS_VISIBLE, 258, bh, 44, 24, hWnd, (HMENU)ID_FREEZE,  g_hInst, NULL);
        CreateWindow("BUTTON", "F-",     WS_CHILD | WS_VISIBLE, 306, bh, 30, 24, hWnd, (HMENU)ID_FREQ_DN, g_hInst, NULL);
        CreateWindow("BUTTON", "F+",     WS_CHILD | WS_VISIBLE, 338, bh, 30, 24, hWnd, (HMENU)ID_FREQ_UP, g_hInst, NULL);
        CreateWindow("BUTTON", "Tone",   WS_CHILD | WS_VISIBLE, 372, bh, 44, 24, hWnd, (HMENU)ID_TONE,    g_hInst, NULL);
        update_spectrum();
        SetTimer(hWnd, 1, 50, NULL); /* 20 Hz */
        return 0;
    case WM_SIZE:
        bh = HIWORD(lParam) - 30;
        if (bh < 40) bh = 40;
        MoveWindow(GetDlgItem(hWnd, ID_SINE),      8, bh, 46, 24, TRUE);
        MoveWindow(GetDlgItem(hWnd, ID_SQUARE),   56, bh, 52, 24, TRUE);
        MoveWindow(GetDlgItem(hWnd, ID_SAW),     110, bh, 42, 24, TRUE);
        MoveWindow(GetDlgItem(hWnd, ID_CHORD),   154, bh, 48, 24, TRUE);
        MoveWindow(GetDlgItem(hWnd, ID_NOISE),   204, bh, 48, 24, TRUE);
        MoveWindow(GetDlgItem(hWnd, ID_FREEZE),  258, bh, 44, 24, TRUE);
        MoveWindow(GetDlgItem(hWnd, ID_FREQ_DN), 306, bh, 30, 24, TRUE);
        MoveWindow(GetDlgItem(hWnd, ID_FREQ_UP), 338, bh, 30, 24, TRUE);
        MoveWindow(GetDlgItem(hWnd, ID_TONE),    372, bh, 44, 24, TRUE);
        return 0;
    case WM_COMMAND:
        switch (wParam) {
        case ID_SINE:    g_mode = MODE_SINE;   break;
        case ID_SQUARE:  g_mode = MODE_SQUARE; break;
        case ID_SAW:     g_mode = MODE_SAW;    break;
        case ID_CHORD:   g_mode = MODE_CHORD;  break;
        case ID_NOISE:   g_mode = MODE_NOISE;  break;
        case ID_FREEZE:  g_freeze = !g_freeze; break;
        case ID_FREQ_DN: if (g_freq > 1) g_freq--; break;
        case ID_FREQ_UP: if (g_freq < 10) g_freq++; break;
        case ID_TONE:    g_tone_on = !g_tone_on; break;
        }
        opl_sync_tone();
        InvalidateRect(hWnd, NULL, FALSE);
        SetFocus(hWnd);
        return 0;
    case WM_KEYDOWN:
        if (wParam >= '1' && wParam <= '5') {
            g_mode = (int)(wParam - '1');
            opl_sync_tone();
        } else if (wParam == VK_SPACE) {
            g_freeze = !g_freeze;
        } else if (wParam == VK_UP && g_freq < 10) {
            g_freq++;
            opl_sync_tone();
        } else if (wParam == VK_DOWN && g_freq > 1) {
            g_freq--;
            opl_sync_tone();
        }
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;
    case WM_TIMER:
        if (!g_freeze) {
            g_phase = (g_phase + 11) & 255;
            update_spectrum();
            GetClientRect(hWnd, &rc);
            rc.bottom -= 32;
            InvalidateRect(hWnd, &rc, FALSE);
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        render_crt(hdc, rc.right, rc.bottom);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        g_tone_on = 0;
        opl_sync_tone();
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
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Scope92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Scope92Class", "SCOPE92 - Phosphor CRT Oscilloscope",
        WS_OVERLAPPEDWINDOW, 60, 40, 440, 320, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
