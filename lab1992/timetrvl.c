#include <windows.h>
#include <stdio.h>

/* TIMETRVL.EXE - Real WH_JOURNALRECORD / WH_JOURNALPLAYBACK + Timeline Bar & Tape Save/Load */
#define MAX_EV  256
#define ID_REC  101
#define ID_STOP 102
#define ID_PLAY 103
#define ID_SAVE 104
#define ID_LOAD 105

static EVENTMSG g_events[MAX_EV];
static int g_count = 0;
static int g_pos = 0;
static HHOOK g_hook = NULL;
static int g_mode = 0;
static HINSTANCE g_hInst;
static HWND g_hWnd;
static char g_info[48] = "Ready.";

LRESULT CALLBACK _export RecordProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0 && g_count < MAX_EV) g_events[g_count++] = *(LPEVENTMSG)lParam;
    return CallNextHookEx(g_hook, code, wParam, lParam);
}

LRESULT CALLBACK _export PlayProc(int code, WPARAM wParam, LPARAM lParam) {
    (void)wParam;
    if (code == HC_GETNEXT) {
        if (g_pos < g_count) *(LPEVENTMSG)lParam = g_events[g_pos];
        return 0;
    } else if (code == HC_SKIP) {
        g_pos++;
        if (g_pos >= g_count) {
            UnhookWindowsHookEx(g_hook);
            g_hook = NULL; g_mode = 0;
            lstrcpy(g_info, "Replay complete.");
            InvalidateRect(g_hWnd, NULL, TRUE);
        }
        return 0;
    }
    return CallNextHookEx(g_hook, code, wParam, lParam);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT r;
    HBRUSH br;
    HFILE hf;
    char buf[80];
    int fillw;
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        CreateWindow("BUTTON", "Rec",    WS_CHILD|WS_VISIBLE, 8,   8, 56, 24, hWnd, (HMENU)ID_REC, g_hInst, NULL);
        CreateWindow("BUTTON", "Stop",   WS_CHILD|WS_VISIBLE, 68,  8, 56, 24, hWnd, (HMENU)ID_STOP, g_hInst, NULL);
        CreateWindow("BUTTON", "Replay", WS_CHILD|WS_VISIBLE, 128, 8, 66, 24, hWnd, (HMENU)ID_PLAY, g_hInst, NULL);
        CreateWindow("BUTTON", "Save",   WS_CHILD|WS_VISIBLE, 198, 8, 56, 24, hWnd, (HMENU)ID_SAVE, g_hInst, NULL);
        CreateWindow("BUTTON", "Load",   WS_CHILD|WS_VISIBLE, 258, 8, 56, 24, hWnd, (HMENU)ID_LOAD, g_hInst, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_REC && g_mode == 0) {
            g_count = 0; g_mode = 1;
            lstrcpy(g_info, "Recording events...");
            g_hook = SetWindowsHookEx(WH_JOURNALRECORD, RecordProc, g_hInst, 0);
        } else if (wParam == ID_STOP && g_hook) {
            UnhookWindowsHookEx(g_hook);
            g_hook = NULL; g_mode = 0;
            sprintf(g_info, "Stopped (%d events).", g_count);
        } else if (wParam == ID_PLAY && g_mode == 0 && g_count > 0) {
            g_pos = 0; g_mode = 2;
            lstrcpy(g_info, "Replaying...");
            g_hook = SetWindowsHookEx(WH_JOURNALPLAYBACK, PlayProc, g_hInst, 0);
        } else if (wParam == ID_SAVE && g_count > 0) {
            hf = _lcreat("C:\\WINDOWS\\TIMETRVL.TRP", 0);
            if (hf != HFILE_ERROR) {
                _lwrite(hf, (LPSTR)&g_count, sizeof(g_count));
                _lwrite(hf, (LPSTR)g_events, g_count * sizeof(EVENTMSG));
                _lclose(hf);
                lstrcpy(g_info, "Saved TIMETRVL.TRP");
            }
        } else if (wParam == ID_LOAD && g_mode == 0) {
            hf = _lopen("C:\\WINDOWS\\TIMETRVL.TRP", OF_READ);
            if (hf != HFILE_ERROR) {
                _lread(hf, (LPSTR)&g_count, sizeof(g_count));
                if (g_count > MAX_EV) g_count = MAX_EV;
                _lread(hf, (LPSTR)g_events, g_count * sizeof(EVENTMSG));
                _lclose(hf);
                sprintf(g_info, "Loaded %d events.", g_count);
            }
        }
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        sprintf(buf, "Mode: %s | Events: %d / %d | %s",
                g_mode == 1 ? "REC" : (g_mode == 2 ? "PLAY" : "IDLE"),
                g_mode == 2 ? g_pos : g_count, MAX_EV, g_info);
        TextOut(hdc, 10, 42, buf, lstrlen(buf));
        r.left = 10; r.top = 66; r.right = 314; r.bottom = 86;
        Rectangle(hdc, r.left, r.top, r.right, r.bottom);
        fillw = ((g_mode == 2 ? g_pos : g_count) * 300) / MAX_EV;
        if (fillw > 0) {
            br = CreateSolidBrush(g_mode == 1 ? RGB(192,0,0) : RGB(0,128,192));
            r.left = 12; r.top = 68; r.right = 12 + fillw; r.bottom = 84;
            FillRect(hdc, &r, br);
            DeleteObject(br);
        }
        TextOut(hdc, 10, 94, "USER.EXE WH_JOURNALRECORD / WH_JOURNALPLAYBACK", 46);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        if (g_hook) UnhookWindowsHookEx(g_hook);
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
    wc.hbrBackground = GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "TimeTrvlClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("TimeTrvlClass", "Time-Travel Journal Replay",
        WS_OVERLAPPEDWINDOW, 40, 290, 340, 155, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
