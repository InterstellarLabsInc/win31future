#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>

/* TRACK92.EXE - 4-Channel x 16-Step Yamaha OPL3 FM Sequencer / Tracker */

#define NUM_CH      4
#define NUM_STEPS   16

#define ID_PLAY     101
#define ID_STOP     102
#define ID_BPM_DN   103
#define ID_BPM_UP   104
#define ID_PAT1     105
#define ID_PAT2     106
#define ID_CLEAR    107

#define GRID_X      88
#define GRID_Y      52
#define CELL_W      30
#define CELL_H      30
#define MUTE_X      62
#define MUTE_W      20

static HINSTANCE g_hInst;
static HWND g_hWnd;
static int g_playing = 0;
static int g_step = -1;
static int g_bpm = 124;
static int g_pat_idx = 0;
static int g_muted[NUM_CH];
static unsigned char g_grid[NUM_CH][NUM_STEPS];
static char g_status[80];

/* Operator slot offsets for OPL2/OPL3 channels 0..3 */
static const unsigned char g_mod_off[4] = { 0x00, 0x01, 0x02, 0x08 };
static const unsigned char g_car_off[4] = { 0x03, 0x04, 0x05, 0x0B };

/* Note F-Numbers (C..B) matching fm92.c tuning */
static const unsigned int g_fnum[12] = {
    344, 365, 387, 410, 435, 461, 488, 517, 547, 580, 615, 651
};

/* Scale palette: 0=off, 1..8 = C, D, Eb, F, G, Ab, Bb, C+1 */
static const int g_scale_semi[9] = { -1, 0, 2, 3, 5, 7, 8, 10, 12 };
static const char *g_note_lbl[9] = { "--", "C ", "D ", "Eb", "F ", "G ", "Ab", "Bb", "C+" };
static const char *g_perc_lbl[4] = { "--", "KD", "SN", "HH" };
static const char *g_ch_name[4]  = { "BASS", "LEAD", "PAD ", "PERC" };

/* Preset 1: Cyber Funk 92 */
static const unsigned char g_preset1[NUM_CH][NUM_STEPS] = {
    { 1,0,1,0, 4,0,1,0, 5,0,4,0, 1,0,7,0 },
    { 8,0,0,5, 0,4,3,0, 5,0,7,0, 8,0,5,0 },
    { 1,0,0,0, 4,0,0,0, 5,0,0,0, 3,0,0,0 },
    { 1,3,2,3, 1,3,2,3, 1,3,2,3, 1,2,3,2 }
};

/* Preset 2: Arcade Pulse */
static const unsigned char g_preset2[NUM_CH][NUM_STEPS] = {
    { 1,1,0,1, 3,0,3,0, 4,4,0,4, 5,0,7,0 },
    { 1,3,5,8, 7,5,3,1, 4,5,8,7, 5,4,3,2 },
    { 1,0,0,0, 0,0,0,0, 4,0,0,0, 5,0,0,0 },
    { 1,0,3,1, 2,0,3,0, 1,1,3,0, 2,3,2,3 }
};

static void opl_write(unsigned char reg, unsigned char val) {
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) {
        inp(0x388);
    }
    outp(0x389, val);
    for (i = 0; i < 35; i++) {
        inp(0x388);
    }
}

static void opl_setup_voice(int ch,
    unsigned char m20, unsigned char m40, unsigned char m60, unsigned char m80, unsigned char me0,
    unsigned char c20, unsigned char c40, unsigned char c60, unsigned char c80, unsigned char ce0,
    unsigned char fb) {
    unsigned char m;
    unsigned char c;
    m = g_mod_off[ch];
    c = g_car_off[ch];
    opl_write((unsigned char)(0x20 + m), m20);
    opl_write((unsigned char)(0x40 + m), m40);
    opl_write((unsigned char)(0x60 + m), m60);
    opl_write((unsigned char)(0x80 + m), m80);
    opl_write((unsigned char)(0xE0 + m), me0);
    opl_write((unsigned char)(0x20 + c), c20);
    opl_write((unsigned char)(0x40 + c), c40);
    opl_write((unsigned char)(0x60 + c), c60);
    opl_write((unsigned char)(0x80 + c), c80);
    opl_write((unsigned char)(0xE0 + c), ce0);
    opl_write((unsigned char)(0xC0 + ch), fb);
}

static void opl_init(void) {
    int r;
    for (r = 0; r < 245; r++) {
        opl_write((unsigned char)r, 0);
    }
    opl_write(0x01, 0x20); /* Enable waveform select */
    /* Ch 0: Punchy FM Bass */
    opl_setup_voice(0,
        0x01, 0x16, 0xF2, 0x45, 0x00,
        0x01, 0x04, 0xF3, 0x56, 0x02,
        0x06);
    /* Ch 1: Bright Synth Lead */
    opl_setup_voice(1,
        0x22, 0x18, 0xE2, 0x65, 0x01,
        0x21, 0x08, 0xF1, 0x76, 0x00,
        0x08);
    /* Ch 2: Warm Sustained Pad */
    opl_setup_voice(2,
        0x21, 0x28, 0x71, 0x35, 0x00,
        0x21, 0x10, 0x62, 0x25, 0x00,
        0x02);
    /* Ch 3: Percussion placeholder */
    opl_setup_voice(3,
        0x00, 0x00, 0xF8, 0x0F, 0x00,
        0x00, 0x02, 0xF7, 0x0F, 0x00,
        0x0E);
}

static void opl_note_off(int ch) {
    opl_write((unsigned char)(0xB0 + ch), 0x00);
}

static void opl_all_off(void) {
    int ch;
    for (ch = 0; ch < NUM_CH; ch++) {
        opl_note_off(ch);
    }
}

static void opl_trigger_melodic(int ch, int note_idx, int base_oct) {
    int semi;
    int oct;
    unsigned int fn;
    semi = g_scale_semi[note_idx];
    if (semi < 0) {
        return;
    }
    oct = base_oct;
    while (semi >= 12) {
        semi -= 12;
        oct++;
    }
    fn = g_fnum[semi];
    opl_note_off(ch);
    opl_write((unsigned char)(0xA0 + ch), (unsigned char)(fn & 0xFF));
    opl_write((unsigned char)(0xB0 + ch), (unsigned char)(0x20 | ((oct & 7) << 2) | ((fn >> 8) & 3)));
}

static void opl_trigger_perc(int kind) {
    opl_note_off(3);
    if (kind == 1) {
        /* Kick drum */
        opl_setup_voice(3,
            0x00, 0x08, 0xF9, 0x0F, 0x00,
            0x00, 0x00, 0xF7, 0x0F, 0x00,
            0x06);
        opl_write(0xA3, 0x90);
        opl_write(0xB3, (unsigned char)(0x20 | (1 << 2) | 0));
    } else if (kind == 2) {
        /* Snare */
        opl_setup_voice(3,
            0x0C, 0x00, 0xF8, 0x0F, 0x02,
            0x07, 0x04, 0xF6, 0x0F, 0x03,
            0x0E);
        opl_write(0xA3, 0xF0);
        opl_write(0xB3, (unsigned char)(0x20 | (3 << 2) | 1));
    } else if (kind == 3) {
        /* Hi-hat */
        opl_setup_voice(3,
            0x0F, 0x00, 0xFB, 0x0F, 0x03,
            0x0E, 0x10, 0xFA, 0x0F, 0x03,
            0x0E);
        opl_write(0xA3, 0x40);
        opl_write(0xB3, (unsigned char)(0x20 | (5 << 2) | 2));
    }
}

static void load_preset(int idx) {
    int c;
    int s;
    g_pat_idx = idx;
    for (c = 0; c < NUM_CH; c++) {
        for (s = 0; s < NUM_STEPS; s++) {
            if (idx == 0) {
                g_grid[c][s] = g_preset1[c][s];
            } else if (idx == 1) {
                g_grid[c][s] = g_preset2[c][s];
            } else {
                g_grid[c][s] = 0;
            }
        }
    }
    if (idx == 0) {
        lstrcpy(g_status, "Loaded Pattern 1: Cyber Funk 92");
    } else if (idx == 1) {
        lstrcpy(g_status, "Loaded Pattern 2: Arcade Pulse");
    } else {
        lstrcpy(g_status, "Pattern Cleared");
    }
}

static int bpm_to_ms(int bpm) {
    int ms;
    ms = 15000 / bpm;
    if (ms < 55) {
        ms = 55;
    }
    return ms;
}

static void trigger_step(int s) {
    unsigned char v;
    if (!g_muted[0]) {
        v = g_grid[0][s];
        if (v > 0 && v <= 8) {
            opl_trigger_melodic(0, v, 2);
        } else {
            opl_note_off(0);
        }
    } else {
        opl_note_off(0);
    }
    if (!g_muted[1]) {
        v = g_grid[1][s];
        if (v > 0 && v <= 8) {
            opl_trigger_melodic(1, v, 4);
        } else {
            opl_note_off(1);
        }
    } else {
        opl_note_off(1);
    }
    if (!g_muted[2]) {
        v = g_grid[2][s];
        if (v > 0 && v <= 8) {
            opl_trigger_melodic(2, v, 3);
        }
    } else {
        opl_note_off(2);
    }
    if (!g_muted[3]) {
        v = g_grid[3][s];
        if (v > 0 && v <= 3) {
            opl_trigger_perc(v);
        }
    } else {
        opl_note_off(3);
    }
}

static void draw_bevel(HDC hdc, int x, int y, int w, int h, int sunken) {
    HPEN pLight;
    HPEN pDark;
    HPEN pOld;
    pLight = CreatePen(PS_SOLID, 1, sunken ? RGB(64, 64, 64) : RGB(255, 255, 255));
    pDark  = CreatePen(PS_SOLID, 1, sunken ? RGB(255, 255, 255) : RGB(96, 96, 96));
    pOld = SelectObject(hdc, pLight);
    MoveTo(hdc, x, y + h - 1);
    LineTo(hdc, x, y);
    LineTo(hdc, x + w - 1, y);
    SelectObject(hdc, pDark);
    MoveTo(hdc, x + w - 1, y);
    LineTo(hdc, x + w - 1, y + h - 1);
    LineTo(hdc, x, y + h - 1);
    SelectObject(hdc, pOld);
    DeleteObject(pLight);
    DeleteObject(pDark);
}

static void paint_tracker(HDC hdc, HWND hWnd) {
    RECT rc;
    RECT cell;
    HBRUSH hBrBg;
    HBRUSH hBr;
    HFONT hFont;
    HFONT hOldFont;
    int c;
    int s;
    int x;
    int y;
    unsigned char v;
    char buf[48];
    const char *lbl;
    COLORREF chColor[4];
    COLORREF chDim[4];

    chColor[0] = RGB(0, 192, 255);
    chColor[1] = RGB(255, 192, 0);
    chColor[2] = RGB(128, 255, 128);
    chColor[3] = RGB(255, 96, 96);

    chDim[0] = RGB(0, 64, 96);
    chDim[1] = RGB(96, 64, 0);
    chDim[2] = RGB(32, 80, 32);
    chDim[3] = RGB(96, 24, 24);

    GetClientRect(hWnd, &rc);
    hFont = CreateFont(13, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Courier");
    if (!hFont) {
        hFont = GetStockObject(SYSTEM_FIXED_FONT);
    }
    hOldFont = SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);

    /* LCD readout box */
    hBrBg = CreateSolidBrush(RGB(12, 28, 18));
    cell.left = 368; cell.top = 8; cell.right = 570; cell.bottom = 36;
    FillRect(hdc, &cell, hBrBg);
    DeleteObject(hBrBg);
    draw_bevel(hdc, 368, 8, 202, 28, 1);
    SetTextColor(hdc, RGB(0, 255, 110));
    sprintf(buf, "BPM:%3d  STP:%02d/16 %s", g_bpm, (g_step >= 0 ? g_step + 1 : 0), g_playing ? "RUN" : "STP");
    TextOut(hdc, 376, 15, buf, lstrlen(buf));

    /* Matrix backdrop */
    hBrBg = CreateSolidBrush(RGB(20, 24, 32));
    cell.left = GRID_X - 4; cell.top = GRID_Y - 16;
    cell.right = GRID_X + NUM_STEPS * CELL_W + 4;
    cell.bottom = GRID_Y + NUM_CH * CELL_H + 6;
    FillRect(hdc, &cell, hBrBg);
    DeleteObject(hBrBg);
    draw_bevel(hdc, GRID_X - 4, GRID_Y - 16, NUM_STEPS * CELL_W + 8, NUM_CH * CELL_H + 22, 1);

    /* Step ruler numbers */
    for (s = 0; s < NUM_STEPS; s++) {
        x = GRID_X + s * CELL_W;
        if (s == g_step) {
            cell.left = x + 1; cell.top = GRID_Y - 14;
            cell.right = x + CELL_W - 1; cell.bottom = GRID_Y - 2;
            hBr = CreateSolidBrush(RGB(0, 220, 80));
            FillRect(hdc, &cell, hBr);
            DeleteObject(hBr);
            SetTextColor(hdc, RGB(0, 0, 0));
        } else {
            SetTextColor(hdc, (s % 4 == 0) ? RGB(255, 255, 255) : RGB(150, 160, 175));
        }
        sprintf(buf, "%02d", s + 1);
        TextOut(hdc, x + 7, GRID_Y - 14, buf, 2);
    }

    /* Channel rows */
    for (c = 0; c < NUM_CH; c++) {
        y = GRID_Y + c * CELL_H;
        /* Channel label box */
        cell.left = 8; cell.top = y + 2; cell.right = 58; cell.bottom = y + CELL_H - 2;
        hBr = CreateSolidBrush(g_muted[c] ? RGB(90, 90, 90) : chDim[c]);
        FillRect(hdc, &cell, hBr);
        DeleteObject(hBr);
        draw_bevel(hdc, 8, y + 2, 50, CELL_H - 4, 0);
        SetTextColor(hdc, g_muted[c] ? RGB(170, 170, 170) : chColor[c]);
        TextOut(hdc, 15, y + 9, g_ch_name[c], 4);

        /* Mute button */
        cell.left = MUTE_X; cell.top = y + 4; cell.right = MUTE_X + MUTE_W; cell.bottom = y + CELL_H - 4;
        hBr = CreateSolidBrush(g_muted[c] ? RGB(200, 40, 40) : RGB(192, 192, 192));
        FillRect(hdc, &cell, hBr);
        DeleteObject(hBr);
        draw_bevel(hdc, MUTE_X, y + 4, MUTE_W, CELL_H - 8, g_muted[c] ? 1 : 0);
        SetTextColor(hdc, g_muted[c] ? RGB(255, 255, 255) : RGB(0, 0, 0));
        TextOut(hdc, MUTE_X + 6, y + 9, "M", 1);

        /* 16 step cells */
        for (s = 0; s < NUM_STEPS; s++) {
            x = GRID_X + s * CELL_W;
            v = g_grid[c][s];
            cell.left = x + 2; cell.top = y + 2;
            cell.right = x + CELL_W - 2; cell.bottom = y + CELL_H - 2;

            if (s == g_step && v > 0) {
                hBr = CreateSolidBrush(RGB(255, 255, 255));
            } else if (v > 0) {
                hBr = CreateSolidBrush(g_muted[c] ? RGB(80, 80, 80) : chColor[c]);
            } else if (s == g_step) {
                hBr = CreateSolidBrush(RGB(48, 88, 60));
            } else {
                hBr = CreateSolidBrush((s % 4 == 0) ? RGB(52, 58, 72) : RGB(36, 40, 50));
            }
            FillRect(hdc, &cell, hBr);
            DeleteObject(hBr);
            draw_bevel(hdc, x + 2, y + 2, CELL_W - 4, CELL_H - 4, v > 0 ? 0 : 1);

            if (v > 0) {
                SetTextColor(hdc, RGB(0, 0, 0));
                if (c < 3 && v <= 8) {
                    lbl = g_note_lbl[v];
                } else if (c == 3 && v <= 3) {
                    lbl = g_perc_lbl[v];
                } else {
                    lbl = "--";
                }
                TextOut(hdc, x + 7, y + 9, lbl, 2);
            }
        }
    }

    SelectObject(hdc, hOldFont);
    if (hFont != GetStockObject(SYSTEM_FIXED_FONT)) {
        DeleteObject(hFont);
    }

    /* Footer status & hint */
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 8, GRID_Y + NUM_CH * CELL_H + 14, g_status, lstrlen(g_status));
    {
        const char *hint;
        hint = "Left-click cell: cycle note/drum | Right-click: clear | [M]: mute | OPL3 388h/389h";
        TextOut(hdc, 8, GRID_Y + NUM_CH * CELL_H + 32, hint, lstrlen(hint));
    }
}

static void handle_grid_click(HWND hWnd, int mx, int my, int right_btn) {
    int c;
    int s;
    RECT rc;
    /* Check mute buttons */
    for (c = 0; c < NUM_CH; c++) {
        if (mx >= MUTE_X && mx < MUTE_X + MUTE_W &&
            my >= GRID_Y + c * CELL_H + 4 && my < GRID_Y + (c + 1) * CELL_H - 4) {
            g_muted[c] = !g_muted[c];
            if (g_muted[c]) {
                opl_note_off(c);
            }
            sprintf(g_status, "Channel %s %s", g_ch_name[c], g_muted[c] ? "MUTED" : "ACTIVE");
            rc.left = 8; rc.top = GRID_Y + c * CELL_H;
            rc.right = GRID_X + NUM_STEPS * CELL_W + 4; rc.bottom = rc.top + CELL_H;
            InvalidateRect(hWnd, &rc, FALSE);
            rc.left = 8; rc.top = GRID_Y + NUM_CH * CELL_H + 10;
            rc.right = 560; rc.bottom = rc.top + 22;
            InvalidateRect(hWnd, &rc, TRUE);
            return;
        }
    }
    /* Check matrix cells */
    if (mx >= GRID_X && mx < GRID_X + NUM_STEPS * CELL_W &&
        my >= GRID_Y && my < GRID_Y + NUM_CH * CELL_H) {
        s = (mx - GRID_X) / CELL_W;
        c = (my - GRID_Y) / CELL_H;
        if (right_btn) {
            g_grid[c][s] = 0;
        } else if (c < 3) {
            g_grid[c][s] = (unsigned char)((g_grid[c][s] + 1) % 9);
            if (g_grid[c][s] > 0 && !g_playing) {
                opl_trigger_melodic(c, g_grid[c][s], (c == 0) ? 2 : (c == 1 ? 4 : 3));
            }
        } else {
            g_grid[c][s] = (unsigned char)((g_grid[c][s] + 1) % 4);
            if (g_grid[c][s] > 0 && !g_playing) {
                opl_trigger_perc(g_grid[c][s]);
            }
        }
        sprintf(g_status, "Edited %s step %02d", g_ch_name[c], s + 1);
        rc.left = GRID_X + s * CELL_W; rc.top = GRID_Y + c * CELL_H;
        rc.right = rc.left + CELL_W; rc.bottom = rc.top + CELL_H;
        InvalidateRect(hWnd, &rc, FALSE);
        rc.left = 8; rc.top = GRID_Y + NUM_CH * CELL_H + 10;
        rc.right = 560; rc.bottom = rc.top + 22;
        InvalidateRect(hWnd, &rc, TRUE);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    int oldStep;
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        opl_init();
        load_preset(0);
        CreateWindow("BUTTON", "Play",  WS_CHILD | WS_VISIBLE,   8, 10, 52, 24, hWnd, (HMENU)ID_PLAY,   g_hInst, NULL);
        CreateWindow("BUTTON", "Stop",  WS_CHILD | WS_VISIBLE,  64, 10, 52, 24, hWnd, (HMENU)ID_STOP,   g_hInst, NULL);
        CreateWindow("BUTTON", "BPM -", WS_CHILD | WS_VISIBLE, 122, 10, 48, 24, hWnd, (HMENU)ID_BPM_DN, g_hInst, NULL);
        CreateWindow("BUTTON", "BPM +", WS_CHILD | WS_VISIBLE, 174, 10, 48, 24, hWnd, (HMENU)ID_BPM_UP, g_hInst, NULL);
        CreateWindow("BUTTON", "Pat 1", WS_CHILD | WS_VISIBLE, 228, 10, 44, 24, hWnd, (HMENU)ID_PAT1,   g_hInst, NULL);
        CreateWindow("BUTTON", "Pat 2", WS_CHILD | WS_VISIBLE, 276, 10, 44, 24, hWnd, (HMENU)ID_PAT2,   g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE, 324, 10, 40, 24, hWnd, (HMENU)ID_CLEAR,  g_hInst, NULL);
        return 0;
    case WM_COMMAND:
        switch (wParam) {
        case ID_PLAY:
            if (!g_playing) {
                g_playing = 1;
                g_step = -1;
                SetTimer(hWnd, 1, bpm_to_ms(g_bpm), NULL);
                lstrcpy(g_status, "Sequencer Running...");
                InvalidateRect(hWnd, NULL, TRUE);
            }
            break;
        case ID_STOP:
            g_playing = 0;
            g_step = -1;
            KillTimer(hWnd, 1);
            opl_all_off();
            lstrcpy(g_status, "Sequencer Stopped");
            InvalidateRect(hWnd, NULL, TRUE);
            break;
        case ID_BPM_DN:
            if (g_bpm > 80) {
                g_bpm -= 4;
                if (g_playing) {
                    KillTimer(hWnd, 1);
                    SetTimer(hWnd, 1, bpm_to_ms(g_bpm), NULL);
                }
                InvalidateRect(hWnd, NULL, FALSE);
            }
            break;
        case ID_BPM_UP:
            if (g_bpm < 200) {
                g_bpm += 4;
                if (g_playing) {
                    KillTimer(hWnd, 1);
                    SetTimer(hWnd, 1, bpm_to_ms(g_bpm), NULL);
                }
                InvalidateRect(hWnd, NULL, FALSE);
            }
            break;
        case ID_PAT1:
            load_preset(0);
            InvalidateRect(hWnd, NULL, TRUE);
            break;
        case ID_PAT2:
            load_preset(1);
            InvalidateRect(hWnd, NULL, TRUE);
            break;
        case ID_CLEAR:
            load_preset(2);
            InvalidateRect(hWnd, NULL, TRUE);
            break;
        }
        SetFocus(hWnd);
        return 0;
    case WM_TIMER:
        if (g_playing) {
            oldStep = g_step;
            g_step = (g_step + 1) & 15;
            trigger_step(g_step);
            if (oldStep >= 0) {
                rc.left = GRID_X + oldStep * CELL_W; rc.top = GRID_Y - 15;
                rc.right = rc.left + CELL_W; rc.bottom = GRID_Y + NUM_CH * CELL_H;
                InvalidateRect(hWnd, &rc, FALSE);
            }
            rc.left = GRID_X + g_step * CELL_W; rc.top = GRID_Y - 15;
            rc.right = rc.left + CELL_W; rc.bottom = GRID_Y + NUM_CH * CELL_H;
            InvalidateRect(hWnd, &rc, FALSE);
            rc.left = 368; rc.top = 8; rc.right = 570; rc.bottom = 36;
            InvalidateRect(hWnd, &rc, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        handle_grid_click(hWnd, (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), 0);
        return 0;
    case WM_RBUTTONDOWN:
        handle_grid_click(hWnd, (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam), 1);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_SPACE) {
            SendMessage(hWnd, WM_COMMAND, g_playing ? ID_STOP : ID_PLAY, 0L);
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_tracker(hdc, hWnd);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        opl_all_off();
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
    wc.lpszClassName = "Track92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Track92Class", "TRACK92 - OPL3 4-Channel FM Tracker",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        24, 60, 588, 258, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
