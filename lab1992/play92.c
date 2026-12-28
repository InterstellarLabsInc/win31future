#include <windows.h>
#include <mmsystem.h>

/* PLAY92.EXE - Real Sound Blaster 16 / OPL3 Multimedia Player (WAV + MIDI) */
#define ID_TADA   401
#define ID_CHIMES 402
#define ID_CHORD  403
#define ID_DING   404
#define ID_CANYON 405
#define ID_STOP   406

static HINSTANCE g_hInst;
static char g_status[64] = "Sound Blaster 16 + OPL3 ready";

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "TADA.WAV",   WS_CHILD|WS_VISIBLE, 10,  10, 88, 24, hWnd, (HMENU)ID_TADA,   g_hInst, NULL);
        CreateWindow("BUTTON", "CHIMES.WAV", WS_CHILD|WS_VISIBLE, 106, 10, 88, 24, hWnd, (HMENU)ID_CHIMES, g_hInst, NULL);
        CreateWindow("BUTTON", "CHORD.WAV",  WS_CHILD|WS_VISIBLE, 202, 10, 88, 24, hWnd, (HMENU)ID_CHORD,  g_hInst, NULL);
        CreateWindow("BUTTON", "DING.WAV",   WS_CHILD|WS_VISIBLE, 10,  42, 88, 24, hWnd, (HMENU)ID_DING,   g_hInst, NULL);
        CreateWindow("BUTTON", "CANYON.MID", WS_CHILD|WS_VISIBLE, 106, 42, 88, 24, hWnd, (HMENU)ID_CANYON, g_hInst, NULL);
        CreateWindow("BUTTON", "Stop MIDI",  WS_CHILD|WS_VISIBLE, 202, 42, 88, 24, hWnd, (HMENU)ID_STOP,   g_hInst, NULL);
        return 0;
    case WM_COMMAND:
        switch (wParam) {
        case ID_TADA:
            sndPlaySound("C:\\WINDOWS\\TADA.WAV", SND_ASYNC);
            lstrcpy(g_status, "Playing TADA.WAV via SNDBLST2.DRV");
            break;
        case ID_CHIMES:
            sndPlaySound("C:\\WINDOWS\\CHIMES.WAV", SND_ASYNC);
            lstrcpy(g_status, "Playing CHIMES.WAV via SNDBLST2.DRV");
            break;
        case ID_CHORD:
            sndPlaySound("C:\\WINDOWS\\CHORD.WAV", SND_ASYNC);
            lstrcpy(g_status, "Playing CHORD.WAV via SNDBLST2.DRV");
            break;
        case ID_DING:
            sndPlaySound("C:\\WINDOWS\\DING.WAV", SND_ASYNC);
            lstrcpy(g_status, "Playing DING.WAV via SNDBLST2.DRV");
            break;
        case ID_CANYON:
            mciSendString("close mid", NULL, 0, NULL);
            mciSendString("open C:\\WINDOWS\\CANYON.MID type sequencer alias mid", NULL, 0, NULL);
            mciSendString("play mid", NULL, 0, NULL);
            lstrcpy(g_status, "Playing CANYON.MID via MSADLIB.DRV (OPL3)");
            break;
        case ID_STOP:
            mciSendString("stop mid", NULL, 0, NULL);
            mciSendString("close mid", NULL, 0, NULL);
            lstrcpy(g_status, "Stopped.");
            break;
        }
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        TextOut(hdc, 10, 78, g_status, lstrlen(g_status));
        TextOut(hdc, 10, 98, "MMSYSTEM.DLL + MCIWAVE + MCISEQ + OPL3", 38);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        mciSendString("close mid", NULL, 0, NULL);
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
    g_hInst = hInst;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Play92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Play92Class", "PLAY92 Audio & OPL3 Synth",
        WS_OVERLAPPEDWINDOW, 420, 40, 315, 160, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
