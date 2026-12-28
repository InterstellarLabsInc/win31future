#include <windows.h>
#include <toolhelp.h>
#include <stdio.h>

/* GPFTEST.EXE - TOOLHELP NotifyRegister Monitor & Controlled Fault Demo (Dr. Watson) */
#define ID_DIV0 501
#define ID_GPF  502

static HINSTANCE g_hInst;
static HWND g_hWnd;
static int g_notifies = 0;
static char g_last[64] = "No TOOLHELP notifications yet.";

BOOL CALLBACK _export NotifyProc(WORD wID, DWORD dwData) {
    (void)dwData;
    g_notifies++;
    if (wID == NFY_RIP) lstrcpy(g_last, "NFY_RIP received!");
    else if (wID == NFY_TASKIN) lstrcpy(g_last, "NFY_TASKIN received");
    else if (wID == NFY_TASKOUT) lstrcpy(g_last, "NFY_TASKOUT received");
    else if (wID == NFY_EXITTASK) lstrcpy(g_last, "NFY_EXITTASK");
    else if (wID == NFY_LOGERROR) lstrcpy(g_last, "NFY_LOGERROR");
    else sprintf(g_last, "Notify ID = 0x%04X", wID);
    return FALSE;
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    char buf[80];
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        CreateWindow("BUTTON", "Trigger Div/0", WS_CHILD|WS_VISIBLE, 10, 10, 110, 26, hWnd, (HMENU)ID_DIV0, g_hInst, NULL);
        CreateWindow("BUTTON", "Trigger GPF",   WS_CHILD|WS_VISIBLE, 128, 10, 110, 26, hWnd, (HMENU)ID_GPF, g_hInst, NULL);
        NotifyRegister(NULL, (LPFNNOTIFYCALLBACK)NotifyProc, NF_NORMAL);
        SetTimer(hWnd, 1, 1000, NULL);
        return 0;
    case WM_TIMER:
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_DIV0) {
            volatile int z = 0;
            volatile int r = 42 / z;
            (void)r;
        } else if (wParam == ID_GPF) {
            BYTE FAR *bad = (BYTE FAR *)MAKELP(0x0000, 0x0000);
            *bad = 0xCC;
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        sprintf(buf, "TOOLHELP Notifications: %d", g_notifies);
        TextOut(hdc, 10, 48, buf, lstrlen(buf));
        TextOut(hdc, 10, 68, g_last, lstrlen(g_last));
        TextOut(hdc, 10, 92, "Run DRWATSON.EXE first to capture faults.", 41);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        NotifyUnRegister(NULL);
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
    wc.hIcon = LoadIcon(NULL, IDI_EXCLAMATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "GpfTestClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("GpfTestClass", "GPF / Dr. Watson Lab Tester",
        WS_OVERLAPPEDWINDOW, 140, 140, 320, 160, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
