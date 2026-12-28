#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>

/* MOD92.EXE - Procedural 16-bit C 6.0 Chiptune/PCM Software Synth
 * Double-buffered 11025 Hz 8-bit mono unsigned PCM via waveOutOpen/waveOutWrite
 * Voices: Square lead + Saw/Pulse arpeggio + Triangle bass + LFSR noise drums
 */

#define ID_PLAY    201
#define ID_STOP    202
#define ID_SONG1   203
#define ID_SONG2   204
#define ID_SONG3   205

#define SAMPLE_RATE 11025L
#define BUF_BYTES   2048
#define NUM_BUFS    2
#define SCOPE_PTS   256

static HINSTANCE g_hInst;
static HWND g_hWnd;
static HWAVEOUT g_hwo = NULL;
static HGLOBAL g_hBuf[NUM_BUFS];
static LPSTR g_lpBuf[NUM_BUFS];
static WAVEHDR g_wh[NUM_BUFS];
static BOOL g_playing = FALSE;
static BOOL g_closing = FALSE;
static int g_song = 0;

/* Oscillator phase accumulators (16.16 fixed point? simple 0..65535 phase mod 65536) */
static unsigned int g_phLead = 0;
static unsigned int g_phArp  = 0;
static unsigned int g_phBass = 0;
static unsigned int g_lfsr   = 0xACE1u;

static DWORD g_samplePos = 0L;
static int g_row = 0;
static int g_arpTick = 0;
static int g_rowSamplesLeft = 0;
static int g_drumTimer = 0;
static int g_drumType = 0;
static unsigned char g_scope[SCOPE_PTS];
static char g_status[96] = "Stopped - 11025 Hz 8-bit mono PCM ready";

/* Phase increments for 11025 Hz: inc = freq * 65536 / 11025 = freq * 5.9443 */
/* Midi notes 36 (C2) to 84 (C6) */
static const unsigned int g_noteInc[49] = {
    /* C2..B2 */
    389, 412, 437, 463, 490, 519, 550, 583, 617, 654, 693, 734,
    /* C3..B3 */
    778, 824, 873, 925, 980, 1038, 1100, 1165, 1235, 1308, 1386, 1468,
    /* C4..B4 */
    1556, 1648, 1746, 1850, 1960, 2077, 2200, 2331, 2469, 2616, 2772, 2937,
    /* C5..B5 */
    3111, 3296, 3492, 3700, 3920, 4153, 4400, 4662, 4939, 5233, 5544, 5873,
    /* C6 */
    6223
};

/* 32-step patterns, values = offset into g_noteInc[], 99 = rest */
static const unsigned char g_leadPat[3][32] = {
    /* Track 0: Cyber 1992 (Am - F - C - G) */
    { 33, 99, 36, 33, 40, 99, 38, 36, 33, 99, 29, 33, 36, 99, 33, 99,
      36, 99, 40, 36, 43, 99, 40, 38, 35, 99, 38, 35, 31, 33, 35, 99 },
    /* Track 1: Space Arp (Dm - Bb - C - Am) */
    { 38, 41, 45, 41, 38, 99, 36, 38, 34, 38, 41, 38, 34, 99, 33, 34,
      36, 40, 43, 40, 36, 99, 38, 36, 33, 36, 40, 36, 33, 31, 33, 99 },
    /* Track 2: Boss Chip (Em - C - D - B) */
    { 40, 40, 43, 40, 47, 45, 43, 40, 36, 36, 40, 36, 43, 40, 38, 36,
      38, 38, 42, 38, 45, 42, 40, 38, 35, 38, 42, 38, 47, 99, 47, 99 }
};

static const unsigned char g_bassPat[3][32] = {
    {  9,  9, 21,  9,  9,  9, 21,  9,  5,  5, 17,  5,  5,  5, 17,  5,
      12, 12, 24, 12, 12, 12, 24, 12,  7,  7, 19,  7,  7,  7, 19,  7 },
    { 14, 14, 14, 26, 14, 14, 21, 14, 10, 10, 10, 22, 10, 10, 17, 10,
      12, 12, 12, 24, 12, 12, 19, 12,  9,  9,  9, 21,  9,  9, 16,  9 },
    { 16, 16, 28, 16, 16, 28, 16, 16, 12, 12, 24, 12, 12, 24, 12, 12,
      14, 14, 26, 14, 14, 26, 14, 14, 11, 11, 23, 11, 11, 23, 11, 11 }
};

/* Chord root + 3rd + 5th offsets for each 8-step bar */
static const unsigned char g_chordRoot[3][4] = {
    { 21, 17, 24, 19 },
    { 26, 22, 24, 21 },
    { 28, 24, 26, 23 }
};

static const unsigned char g_chordThird[3][4] = {
    { 3, 4, 4, 4 },
    { 3, 4, 4, 3 },
    { 3, 4, 4, 4 }
};

static const char *g_songNames[3] = {
    "Cyber 1992 (Am-F-C-G)",
    "Space Arp (Dm-Bb-C-Am)",
    "Boss Chip (Em-C-D-B)"
};

static int g_rowLen[3] = { 1650, 1480, 1320 };

static unsigned int next_noise(void) {
    unsigned int bit;
    bit = ((g_lfsr >> 0) ^ (g_lfsr >> 2) ^ (g_lfsr >> 3) ^ (g_lfsr >> 5)) & 1u;
    g_lfsr = (g_lfsr >> 1) | (bit << 15);
    return g_lfsr & 0xFFu;
}

static void fill_pcm_buffer(LPSTR lpOut, int len) {
    int i;
    int leadNote, bassNote, arpNote;
    unsigned int incLead, incBass, incArp;
    int bar, arpSub;
    int sLead, sArp, sBass, sDrum, mix;
    int rowLen;
    int kickFreq;

    rowLen = g_rowLen[g_song];
    for (i = 0; i < len; i++) {
        if (g_rowSamplesLeft <= 0) {
            g_row = (g_row + 1) & 31;
            g_rowSamplesLeft = rowLen;
            if ((g_row & 3) == 0) {
                g_drumType = 1; /* Kick */
                g_drumTimer = 420;
            } else if ((g_row & 3) == 2) {
                g_drumType = 2; /* Snare */
                g_drumTimer = 360;
            } else {
                g_drumType = 3; /* Hat */
                g_drumTimer = 110;
            }
        }
        g_rowSamplesLeft--;
        g_arpTick++;

        leadNote = g_leadPat[g_song][g_row];
        bassNote = g_bassPat[g_song][g_row];
        bar = (g_row >> 3) & 3;
        arpSub = (g_arpTick / 440) % 3;
        if (arpSub == 0) arpNote = g_chordRoot[g_song][bar];
        else if (arpSub == 1) arpNote = g_chordRoot[g_song][bar] + g_chordThird[g_song][bar];
        else arpNote = g_chordRoot[g_song][bar] + 7;

        incLead = (leadNote < 49) ? g_noteInc[leadNote] : 0u;
        incBass = (bassNote < 49) ? g_noteInc[bassNote] : 0u;
        incArp  = (arpNote  < 49) ? g_noteInc[arpNote]  : 0u;

        /* Square lead with 25% / 50% duty */
        if (incLead) {
            g_phLead += incLead;
            sLead = (g_phLead < 20000u) ? 34 : -34;
            if (g_rowSamplesLeft < 180) sLead = sLead / 2;
        } else {
            sLead = 0;
        }

        /* Sawtooth arpeggio */
        g_phArp += incArp;
        sArp = (int)((g_phArp >> 10) & 63) - 32;
        sArp = (sArp * 2) / 3;

        /* Triangle/pulse bass */
        g_phBass += incBass;
        if (g_phBass < 32768u) sBass = (int)(g_phBass >> 10) - 16;
        else sBass = 48 - (int)(g_phBass >> 10);
        sBass = sBass * 2;

        /* Percussion */
        sDrum = 0;
        if (g_drumTimer > 0) {
            g_drumTimer--;
            if (g_drumType == 1) {
                kickFreq = (g_drumTimer * 3) + 60;
                sDrum = ((g_drumTimer & 31) < 16) ? (kickFreq / 32) : -(kickFreq / 32);
            } else if (g_drumType == 2) {
                sDrum = ((int)next_noise() - 128) / (6 + (360 - g_drumTimer) / 90);
            } else {
                sDrum = ((int)next_noise() - 128) / 10;
            }
        }

        mix = 128 + sLead + sArp + sBass + sDrum;
        if (mix < 4) mix = 4;
        if (mix > 251) mix = 251;
        lpOut[i] = (unsigned char)mix;
        if (i < SCOPE_PTS) g_scope[i] = (unsigned char)mix;
        g_samplePos++;
    }
}

static void stop_synth(void) {
    int i;
    if (!g_hwo && !g_playing) return;
    g_closing = TRUE;
    g_playing = FALSE;
    if (g_hwo) {
        waveOutReset(g_hwo);
        for (i = 0; i < NUM_BUFS; i++) {
            if (g_wh[i].dwFlags & WHDR_PREPARED) {
                waveOutUnprepareHeader(g_hwo, &g_wh[i], sizeof(WAVEHDR));
            }
        }
        waveOutClose(g_hwo);
        g_hwo = NULL;
    }
    g_closing = FALSE;
    lstrcpy(g_status, "Stopped.");
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void start_synth(HWND hWnd) {
    PCMWAVEFORMAT pcm;
    UINT err;
    char errTxt[80];
    int i;

    if (g_playing) stop_synth();

    if (waveOutGetNumDevs() == 0) {
        lstrcpy(g_status, "No waveform audio device found (check SNDBLST2.DRV).");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }

    pcm.wf.wFormatTag = WAVE_FORMAT_PCM;
    pcm.wf.nChannels = 1;
    pcm.wf.nSamplesPerSec = SAMPLE_RATE;
    pcm.wf.nAvgBytesPerSec = SAMPLE_RATE;
    pcm.wf.nBlockAlign = 1;
    pcm.wBitsPerSample = 8;

    err = waveOutOpen(&g_hwo, (UINT)WAVE_MAPPER, (LPWAVEFORMAT)&pcm,
                      (DWORD)hWnd, 0L, CALLBACK_WINDOW);
    if (err != MMSYSERR_NOERROR) {
        err = waveOutOpen(&g_hwo, 0, (LPWAVEFORMAT)&pcm,
                          (DWORD)hWnd, 0L, CALLBACK_WINDOW);
    }
    if (err != MMSYSERR_NOERROR) {
        waveOutGetErrorText(err, errTxt, sizeof(errTxt));
        sprintf(g_status, "waveOutOpen err %u: %s", err, errTxt);
        g_hwo = NULL;
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }

    g_row = 31;
    g_arpTick = 0;
    g_rowSamplesLeft = 0;
    g_samplePos = 0L;
    g_phLead = 0;
    g_phArp = 0;
    g_phBass = 0;
    g_closing = FALSE;
    g_playing = TRUE;

    for (i = 0; i < NUM_BUFS; i++) {
        memset(&g_wh[i], 0, sizeof(WAVEHDR));
        fill_pcm_buffer(g_lpBuf[i], BUF_BYTES);
        g_wh[i].lpData = g_lpBuf[i];
        g_wh[i].dwBufferLength = BUF_BYTES;
        waveOutPrepareHeader(g_hwo, &g_wh[i], sizeof(WAVEHDR));
        waveOutWrite(g_hwo, &g_wh[i], sizeof(WAVEHDR));
    }

    sprintf(g_status, "Playing: %s  [11025Hz 8-bit PCM]", g_songNames[g_song]);
    InvalidateRect(hWnd, NULL, FALSE);
}

static void paint_ui(HWND hWnd, HDC hdc) {
    RECT rc, scRc;
    HBRUSH br;
    HPEN pGrid, pWave, oldP;
    int i, x, y, midY, sw, sh;
    char buf[96];

    GetClientRect(hWnd, &rc);
    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    /* Waveform scope box */
    scRc.left = 10;
    scRc.top = 46;
    scRc.right = rc.right - 10;
    scRc.bottom = 178;
    br = CreateSolidBrush(RGB(8, 22, 14));
    FillRect(hdc, &scRc, br);
    DeleteObject(br);

    sw = scRc.right - scRc.left - 4;
    sh = scRc.bottom - scRc.top - 4;
    midY = scRc.top + 2 + sh / 2;

    pGrid = CreatePen(PS_SOLID, 1, RGB(24, 64, 40));
    oldP = SelectObject(hdc, pGrid);
    MoveTo(hdc, scRc.left + 2, midY);
    LineTo(hdc, scRc.right - 2, midY);
    for (i = 1; i < 8; i++) {
        x = scRc.left + 2 + (sw * i) / 8;
        MoveTo(hdc, x, scRc.top + 2);
        LineTo(hdc, x, scRc.bottom - 2);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pGrid);

    /* Waveform trace */
    pWave = CreatePen(PS_SOLID, 1, RGB(64, 255, 128));
    oldP = SelectObject(hdc, pWave);
    for (i = 0; i < SCOPE_PTS; i++) {
        x = scRc.left + 2 + (int)(((long)i * (long)sw) / (SCOPE_PTS - 1));
        y = midY - (int)(((long)((int)g_scope[i] - 128) * (long)(sh / 2)) / 128L);
        if (y < scRc.top + 2) y = scRc.top + 2;
        if (y > scRc.bottom - 2) y = scRc.bottom - 2;
        if (i == 0) MoveTo(hdc, x, y);
        else LineTo(hdc, x, y);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pWave);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 10, 186, g_status, lstrlen(g_status));
    sprintf(buf, "Row:%02d/31  Samples:%lu  Double-Buf: 2x%d bytes (SNDBLST2.DRV)",
             g_row, g_samplePos, BUF_BYTES);
    TextOut(hdc, 10, 206, buf, lstrlen(buf));
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    LPWAVEHDR pwh;
    int i;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        for (i = 0; i < SCOPE_PTS; i++) g_scope[i] = 128;
        for (i = 0; i < NUM_BUFS; i++) {
            g_hBuf[i] = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, BUF_BYTES);
            g_lpBuf[i] = g_hBuf[i] ? (LPSTR)GlobalLock(g_hBuf[i]) : NULL;
        }
        CreateWindow("BUTTON", "Play",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            10, 10, 68, 26, hWnd, (HMENU)ID_PLAY, g_hInst, NULL);
        CreateWindow("BUTTON", "Stop",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            84, 10, 68, 26, hWnd, (HMENU)ID_STOP, g_hInst, NULL);
        CreateWindow("BUTTON", "Cyber",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            170, 10, 74, 26, hWnd, (HMENU)ID_SONG1, g_hInst, NULL);
        CreateWindow("BUTTON", "Space",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            250, 10, 74, 26, hWnd, (HMENU)ID_SONG2, g_hInst, NULL);
        CreateWindow("BUTTON", "Boss",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            330, 10, 74, 26, hWnd, (HMENU)ID_SONG3, g_hInst, NULL);
        SetTimer(hWnd, 1, 80, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_PLAY) {
            start_synth(hWnd);
        } else if (wParam == ID_STOP) {
            stop_synth();
        } else if (wParam >= ID_SONG1 && wParam <= ID_SONG3) {
            g_song = (int)(wParam - ID_SONG1);
            if (g_playing) {
                sprintf(g_status, "Playing: %s  [11025Hz 8-bit PCM]", g_songNames[g_song]);
            } else {
                sprintf(g_status, "Selected: %s - click Play", g_songNames[g_song]);
            }
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case MM_WOM_DONE:
        if (g_playing && !g_closing && g_hwo) {
            pwh = (LPWAVEHDR)lParam;
            waveOutUnprepareHeader(g_hwo, pwh, sizeof(WAVEHDR));
            fill_pcm_buffer(pwh->lpData, BUF_BYTES);
            pwh->dwBufferLength = BUF_BYTES;
            pwh->dwFlags = 0;
            waveOutPrepareHeader(g_hwo, pwh, sizeof(WAVEHDR));
            waveOutWrite(g_hwo, pwh, sizeof(WAVEHDR));
        }
        return 0;

    case WM_TIMER:
        if (g_playing) {
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_ui(hWnd, hdc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        stop_synth();
        for (i = 0; i < NUM_BUFS; i++) {
            if (g_hBuf[i]) {
                GlobalUnlock(g_hBuf[i]);
                GlobalFree(g_hBuf[i]);
                g_hBuf[i] = NULL;
                g_lpBuf[i] = NULL;
            }
        }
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
    wc.lpszClassName = "Mod92Class";
    if (!RegisterClass(&wc)) return 0;

    hWnd = CreateWindow("Mod92Class", "MOD92 Procedural PCM Chiptune Synth",
        WS_OVERLAPPEDWINDOW, 120, 90, 434, 266, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
