#define USECOMM
#include <windows.h>
#include <string.h>
#include <stdio.h>

/* GEMINI92.EXE - Live COM1 Gemini Copilot & Dreamware Win16 App Generator */
#define ID_PROMPT 601
#define ID_PING   602
#define ID_ASK    603
#define ID_DREAM  604
#define ID_COPY   605
#define ID_OUTPUT 606

static int g_com = -1;
static int g_last_err = 0;
static const char *g_port_name = "COM2";
static HWND g_hPrompt, g_hOut, g_hWnd;
static HINSTANCE g_hInst;
static char g_rx[2048];
static int g_rx_len = 0;
static int g_waiting = 0;
static int g_online = 0;
static char g_status[64] = "COM2 idle";
static char g_auto_cmd[256];

static int open_com1(void) {
    DCB dcb;
    if (g_com >= 0) return g_com;
    g_port_name = "COM2";
    g_com = OpenComm("COM2", 2048, 2048);
    if (g_com < 0) {
        g_last_err = g_com;
        g_port_name = "COM1";
        g_com = OpenComm("COM1", 2048, 2048);
    }
    if (g_com < 0) {
        g_last_err = g_com;
        return -1;
    }
    if (BuildCommDCB("19200,n,8,1", &dcb) == 0) {
        dcb.Id = (BYTE)g_com;
        dcb.fBinary = 1;
        dcb.fParity = 0;
        dcb.fOutxCtsFlow = 0;
        dcb.fOutxDsrFlow = 0;
        SetCommState(&dcb);
    }
    wsprintf(g_status, "%s open (id=%d)", (LPSTR)g_port_name, g_com);
    return g_com;
}

static void set_out(const char *txt) {
    SetWindowText(g_hOut, (LPSTR)txt);
}

static void send_cmd(const char *cmd) {
    char wire[320];
    if (open_com1() < 0) {
        char ebuf[120];
        wsprintf(ebuf, "Cannot open COM2/COM1 (err=%d). Start geminid.py + dosbox-run-gemini.conf.", g_last_err);
        set_out(ebuf);
        wsprintf(g_status, "COM open failed (%d)", g_last_err);
        InvalidateRect(g_hWnd, NULL, TRUE);
        return;
    }
    wsprintf(wire, "%s\r\n", (LPSTR)cmd);
    g_rx_len = 0;
    g_rx[0] = 0;
    WriteComm(g_com, wire, lstrlen(wire));
    g_waiting = 1;
    lstrcpy(g_status, "Waiting for Gemini over serial...");
    InvalidateRect(g_hWnd, NULL, TRUE);
}

static void handle_reply(char *raw) {
    char *endp;
    endp = strstr(raw, "END_REPLY");
    if (endp) *endp = 0;
    while (lstrlen(raw) > 0 && (raw[lstrlen(raw) - 1] == '\r' || raw[lstrlen(raw) - 1] == '\n'))
        raw[lstrlen(raw) - 1] = 0;

    if (strncmp(raw, "READY|", 6) == 0) {
        g_online = 1;
        wsprintf(g_status, "%s LINK ONLINE", (LPSTR)g_port_name);
        set_out(raw + 6);
    } else if (strncmp(raw, "PONG|", 5) == 0) {
        g_online = 1;
        wsprintf(g_status, "%s LINK ONLINE", (LPSTR)g_port_name);
        set_out(raw + 5);
    } else if (strncmp(raw, "ANS|", 4) == 0) {
        g_online = 1;
        wsprintf(g_status, "Reply received via %s", (LPSTR)g_port_name);
        set_out(raw + 4);
    } else if (strncmp(raw, "BUILT|", 6) == 0) {
        char path[80];
        char *p1 = raw + 6;
        char *p2 = strchr(p1, '|');
        int plen;
        if (p2) plen = (int)(p2 - p1);
        else plen = lstrlen(p1);
        if (plen > 78) plen = 78;
        strncpy(path, p1, plen);
        path[plen] = 0;
        g_online = 1;
        wsprintf(g_status, "Dreamware built! Launching %s", (LPSTR)path);
        set_out("Dreamware compiled with 1992 C 6.0 and launching live...");
        WinExec(path, SW_SHOW);
    } else if (strncmp(raw, "ERR|", 4) == 0) {
        lstrcpy(g_status, "Bridge returned error");
        set_out(raw + 4);
    } else if (lstrlen(raw) > 0) {
        set_out(raw);
    }
    InvalidateRect(g_hWnd, NULL, TRUE);
}

static void poll_com1(void) {
    char tmp[256];
    int n;
    COMSTAT cs;
    if (g_com < 0) return;
    n = ReadComm(g_com, tmp, sizeof(tmp) - 1);
    if (n < 0) {
        GetCommError(g_com, &cs);
        n = -n;
    }
    if (n > 0) {
        if (g_rx_len + n >= (int)sizeof(g_rx) - 1) n = (int)sizeof(g_rx) - 1 - g_rx_len;
        if (n > 0) {
            _fmemcpy(g_rx + g_rx_len, tmp, n);
            g_rx_len += n;
            g_rx[g_rx_len] = 0;
        }
        if (strstr(g_rx, "END_REPLY")) {
            g_waiting = 0;
            handle_reply(g_rx);
            g_rx_len = 0;
            g_rx[0] = 0;
        }
    }
}

static void copy_out_clip(void) {
    char buf[1500];
    HGLOBAL hg;
    LPSTR lp;
    int len;
    GetWindowText(g_hOut, buf, sizeof(buf));
    len = lstrlen(buf) + 1;
    hg = GlobalAlloc(GMEM_MOVEABLE, len);
    if (!hg) return;
    lp = (LPSTR)GlobalLock(hg);
    lstrcpy(lp, buf);
    GlobalUnlock(hg);
    if (OpenClipboard(g_hWnd)) {
        EmptyClipboard();
        SetClipboardData(CF_TEXT, hg);
        CloseClipboard();
        lstrcpy(g_status, "Copied reply to Clipboard");
        InvalidateRect(g_hWnd, NULL, TRUE);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    HBRUSH br;
    RECT r;
    char prompt[220], wire[260];
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hPrompt = CreateWindow("EDIT", "Explain Windows 3.1 protected mode in 2 lines",
            WS_CHILD|WS_VISIBLE|WS_BORDER|ES_AUTOHSCROLL,
            10, 10, 385, 24, hWnd, (HMENU)ID_PROMPT, g_hInst, NULL);
        CreateWindow("BUTTON", "Ping",       WS_CHILD|WS_VISIBLE, 10,  42, 68, 24, hWnd, (HMENU)ID_PING,  g_hInst, NULL);
        CreateWindow("BUTTON", "Ask Gemini", WS_CHILD|WS_VISIBLE, 84,  42, 98, 24, hWnd, (HMENU)ID_ASK,   g_hInst, NULL);
        CreateWindow("BUTTON", "Dream App!", WS_CHILD|WS_VISIBLE, 188, 42, 108,24, hWnd, (HMENU)ID_DREAM, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy",       WS_CHILD|WS_VISIBLE, 302, 42, 93, 24, hWnd, (HMENU)ID_COPY,  g_hInst, NULL);
        g_hOut = CreateWindow("EDIT", "Ready. Click Ping, Ask Gemini, or Dream App! (e.g. 'bouncing neon balls demo').",
            WS_CHILD|WS_VISIBLE|WS_BORDER|WS_VSCROLL|ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL,
            10, 74, 385, 130, hWnd, (HMENU)ID_OUTPUT, g_hInst, NULL);
        open_com1();
        SetTimer(hWnd, 1, 100, NULL);
        if (g_auto_cmd[0]) {
            if (strncmp(g_auto_cmd, "ASK|", 4) == 0) SetWindowText(g_hPrompt, g_auto_cmd + 4);
            else if (strncmp(g_auto_cmd, "DREAM|", 6) == 0) SetWindowText(g_hPrompt, g_auto_cmd + 6);
            SetTimer(hWnd, 2, 1500, NULL);
        }
        return 0;
    case WM_TIMER:
        if (wParam == 1) poll_com1();
        else if (wParam == 2) {
            KillTimer(hWnd, 2);
            send_cmd(g_auto_cmd);
        }
        return 0;
    case WM_COMMAND:
        if (wParam == ID_PING) send_cmd("PING");
        else if (wParam == ID_ASK) {
            GetWindowText(g_hPrompt, prompt, sizeof(prompt));
            wsprintf(wire, "ASK|%s", (LPSTR)prompt);
            set_out("Sending prompt over COM1...");
            send_cmd(wire);
        } else if (wParam == ID_DREAM) {
            GetWindowText(g_hPrompt, prompt, sizeof(prompt));
            wsprintf(wire, "DREAM|%s", (LPSTR)prompt);
            set_out("Asking Gemini to write C 6.0 Win16 code -> compiling DREAM.EXE -> launching...");
            send_cmd(wire);
        } else if (wParam == ID_COPY) {
            copy_out_clip();
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        br = CreateSolidBrush(g_online ? RGB(0, 200, 64) : (g_waiting ? RGB(255, 192, 0) : RGB(180, 0, 0)));
        r.left = 10; r.top = 212; r.right = 22; r.bottom = 224;
        FillRect(hdc, &r, br);
        DeleteObject(br);
        SetBkMode(hdc, TRANSPARENT);
        TextOut(hdc, 28, 210, g_status, lstrlen(g_status));
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        if (g_com >= 0) CloseComm(g_com);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

static void check_auto_file(void) {
    HFILE hf = _lopen("C:\\WINDOWS\\GEMCMD.TXT", OF_READ);
    if (hf != HFILE_ERROR) {
        int n = _lread(hf, g_auto_cmd, sizeof(g_auto_cmd) - 1);
        _lclose(hf);
        if (n > 0) {
            g_auto_cmd[n] = 0;
            while (n > 0 && (g_auto_cmd[n - 1] == '\r' || g_auto_cmd[n - 1] == '\n' || g_auto_cmd[n - 1] == ' '))
                g_auto_cmd[--n] = 0;
        }
    }
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)hPrev;
    g_hInst = hInst;
    g_auto_cmd[0] = 0;
    if (lpCmd && lpCmd[0]) {
        lstrcpyn(g_auto_cmd, lpCmd, sizeof(g_auto_cmd) - 1);
        /* Allow colon separator from DOS command line (e.g. ASK:hello) */
        if (strncmp(g_auto_cmd, "ASK:", 4) == 0) g_auto_cmd[3] = '|';
        else if (strncmp(g_auto_cmd, "DREAM:", 6) == 0) g_auto_cmd[5] = '|';
    } else {
        check_auto_file();
    }
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Gemini92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Gemini92Class", "GEMINI92 - Windows 3.1 Future Edition",
        WS_OVERLAPPEDWINDOW, 18, 24, 415, 265, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
