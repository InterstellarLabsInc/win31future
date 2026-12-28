#include <windows.h>
#include <string.h>
#include "net92.h"

/* GEMINI92.EXE - Live HTTP/1.0 Gemini Copilot & Dreamware App Generator */
#define ID_PROMPT 601
#define ID_PING   602
#define ID_ASK    603
#define ID_DREAM  604
#define ID_COPY   605
#define ID_OUTPUT 606

static const unsigned char g_srv_ip[4] = { 10, 0, 2, 2 };
static HWND g_hPrompt;
static HWND g_hOut;
static HWND g_hWnd;
static HINSTANCE g_hInst;
static char g_rx[2048];
static int g_waiting = 0;
static int g_online = 0;
static int g_net_ready = 0;
static char g_status[96] = "HTTP 10.0.2.2:8080 idle";
static char g_auto_cmd[256];

static void set_out(const char *txt) {
    SetWindowText(g_hOut, (LPSTR)txt);
}

static void trim_crlf(char *raw) {
    int len;
    len = lstrlen(raw);
    while (len > 0 && (raw[len - 1] == '\r' || raw[len - 1] == '\n' || raw[len - 1] == ' ')) {
        raw[--len] = 0;
    }
}

static void handle_reply(char *raw) {
    char path[96];
    char snippet[76];
    char *p1;
    char *p2;
    int plen;

    trim_crlf(raw);

    if (strncmp(raw, "READY|", 6) == 0) {
        g_online = 1;
        lstrcpy(g_status, "HTTP 10.0.2.2:8080 ONLINE");
        set_out(raw + 6);
    } else if (strncmp(raw, "PONG|", 5) == 0) {
        g_online = 1;
        lstrcpy(g_status, "HTTP 10.0.2.2:8080 ONLINE");
        set_out(raw + 5);
    } else if (strncmp(raw, "ANS|", 4) == 0) {
        g_online = 1;
        lstrcpy(g_status, "Reply received via HTTP/1.0");
        set_out(raw + 4);
    } else if (strncmp(raw, "BUILT|", 6) == 0) {
        p1 = raw + 6;
        p2 = strchr(p1, '|');
        if (p2) {
            plen = (int)(p2 - p1);
        } else {
            plen = lstrlen(p1);
        }
        if (plen > (int)sizeof(path) - 1) {
            plen = (int)sizeof(path) - 1;
        }
        strncpy(path, p1, plen);
        path[plen] = 0;
        g_online = 1;
        wsprintf(g_status, "Dreamware built! Launching %s", (LPSTR)path);
        set_out("Dreamware compiled with 1992 C 6.0 and launching live...");
        WinExec(path, SW_SHOW);
    } else if (strncmp(raw, "ERR|", 4) == 0) {
        lstrcpyn(snippet, raw + 4, sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        wsprintf(g_status, "Server error: %s", (LPSTR)snippet);
        set_out(raw + 4);
    } else if (lstrlen(raw) > 0) {
        g_online = 1;
        lstrcpy(g_status, "Reply received via HTTP/1.0");
        set_out(raw);
    } else {
        lstrcpy(g_status, "Empty HTTP response");
        set_out("Server returned an empty response.");
    }
}

static void do_http_call(const char *method, const char *path, const char *body, const char *status_msg) {
    int n;
    int http_st;
    char snippet[76];
    HCURSOR old_cur;

    g_waiting = 1;
    lstrcpyn(g_status, status_msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    InvalidateRect(g_hWnd, NULL, TRUE);
    UpdateWindow(g_hWnd);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    n = net92_http_req(method, g_srv_ip, NET92_DEFAULT_PORT,
                       "10.0.2.2:8080", path, body,
                       g_rx, sizeof(g_rx), &http_st);
    SetCursor(old_cur);

    g_waiting = 0;
    if (n >= 0) {
        g_net_ready = 1;
        handle_reply(g_rx);
    } else {
        g_online = 0;
        lstrcpyn(snippet, net92_last_err(), sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        wsprintf(g_status, "HTTP error: %s", (LPSTR)snippet);
        set_out(net92_last_err());
    }
    InvalidateRect(g_hWnd, NULL, TRUE);
}

static void run_cmd_string(const char *cmd) {
    char body[300];
    if (lstrcmp(cmd, "PING") == 0) {
        do_http_call("GET", "/ping", NULL, "Pinging http://10.0.2.2:8080/ping ...");
    } else if (strncmp(cmd, "ASK|", 4) == 0) {
        set_out("Sending prompt over NE2000 HTTP POST /ask...");
        do_http_call("POST", "/ask", cmd + 4, "Waiting for Gemini over HTTP...");
    } else if (strncmp(cmd, "NOTE|", 5) == 0) {
        wsprintf(body, "Respond concisely to this Windows 3.1 Notepad text:\n%s", (LPSTR)(cmd + 5));
        set_out("Sending Notepad note over NE2000 HTTP POST /ask...");
        do_http_call("POST", "/ask", body, "Waiting for Gemini over HTTP...");
    } else if (strncmp(cmd, "DREAM|", 6) == 0) {
        wsprintf(body, "DREAM|%s", (LPSTR)(cmd + 6));
        set_out("Asking Gemini to write C 6.0 Win16 code -> compiling DREAM.EXE -> launching...");
        do_http_call("POST", "/store", body, "Building DREAM.EXE via HTTP POST /store...");
    } else {
        set_out("Sending prompt over NE2000 HTTP POST /ask...");
        do_http_call("POST", "/ask", cmd, "Waiting for Gemini over HTTP...");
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
    if (!hg) {
        return;
    }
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
    char prompt[220];
    char body[260];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hPrompt = CreateWindow("EDIT", "Explain Windows 3.1 protected mode in 2 lines",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            10, 10, 385, 24, hWnd, (HMENU)ID_PROMPT, g_hInst, NULL);
        CreateWindow("BUTTON", "Ping",       WS_CHILD | WS_VISIBLE, 10,  42, 68,  24, hWnd, (HMENU)ID_PING,  g_hInst, NULL);
        CreateWindow("BUTTON", "Ask Gemini", WS_CHILD | WS_VISIBLE, 84,  42, 98,  24, hWnd, (HMENU)ID_ASK,   g_hInst, NULL);
        CreateWindow("BUTTON", "Dream App!", WS_CHILD | WS_VISIBLE, 188, 42, 108, 24, hWnd, (HMENU)ID_DREAM, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy",       WS_CHILD | WS_VISIBLE, 302, 42, 93,  24, hWnd, (HMENU)ID_COPY,  g_hInst, NULL);
        g_hOut = CreateWindow("EDIT", "Ready (NE2000 HTTP 10.0.2.2:8080). Click Ping, Ask Gemini, or Dream App!",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            10, 74, 385, 130, hWnd, (HMENU)ID_OUTPUT, g_hInst, NULL);

        if (net92_init() == NET92_OK) {
            g_net_ready = 1;
            lstrcpy(g_status, "NE2000 ready (http://10.0.2.2:8080)");
        } else {
            lstrcpy(g_status, "NE2000 unavailable (use dosbox-run-net.conf)");
        }
        if (g_auto_cmd[0]) {
            if (strncmp(g_auto_cmd, "ASK|", 4) == 0) {
                SetWindowText(g_hPrompt, g_auto_cmd + 4);
            } else if (strncmp(g_auto_cmd, "DREAM|", 6) == 0) {
                SetWindowText(g_hPrompt, g_auto_cmd + 6);
            }
            SetTimer(hWnd, 2, 1000, NULL);
        }
        return 0;

    case WM_TIMER:
        if (wParam == 2) {
            KillTimer(hWnd, 2);
            run_cmd_string(g_auto_cmd);
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_PING) {
            do_http_call("GET", "/ping", NULL, "Pinging http://10.0.2.2:8080/ping ...");
        } else if (wParam == ID_ASK) {
            GetWindowText(g_hPrompt, prompt, sizeof(prompt));
            set_out("Sending prompt over NE2000 HTTP POST /ask...");
            do_http_call("POST", "/ask", prompt, "Waiting for Gemini over HTTP...");
        } else if (wParam == ID_DREAM) {
            GetWindowText(g_hPrompt, prompt, sizeof(prompt));
            wsprintf(body, "DREAM|%s", (LPSTR)prompt);
            set_out("Asking Gemini to write C 6.0 Win16 code -> compiling DREAM.EXE -> launching...");
            do_http_call("POST", "/store", body, "Building DREAM.EXE via HTTP POST /store...");
        } else if (wParam == ID_COPY) {
            copy_out_clip();
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        br = CreateSolidBrush(g_online ? RGB(0, 200, 64) :
            (g_waiting ? RGB(255, 192, 0) :
            (g_net_ready ? RGB(180, 128, 0) : RGB(180, 0, 0))));
        r.left = 10;
        r.top = 212;
        r.right = 22;
        r.bottom = 224;
        FillRect(hdc, &r, br);
        DeleteObject(br);
        SetBkMode(hdc, TRANSPARENT);
        TextOut(hdc, 28, 210, g_status, lstrlen(g_status));
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 2);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

static void check_auto_file(void) {
    HFILE hf;
    int n;
    hf = _lopen("C:\\WINDOWS\\GEMCMD.TXT", OF_READ);
    if (hf != HFILE_ERROR) {
        n = _lread(hf, g_auto_cmd, sizeof(g_auto_cmd) - 1);
        _lclose(hf);
        if (n > 0) {
            g_auto_cmd[n] = 0;
            while (n > 0 && (g_auto_cmd[n - 1] == '\r' || g_auto_cmd[n - 1] == '\n' || g_auto_cmd[n - 1] == ' ')) {
                g_auto_cmd[--n] = 0;
            }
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
        lstrcpyn(g_auto_cmd, lpCmd, sizeof(g_auto_cmd));
        g_auto_cmd[sizeof(g_auto_cmd) - 1] = 0;
        /* Allow colon separator from DOS command line (e.g. ASK:hello) */
        if (strncmp(g_auto_cmd, "ASK:", 4) == 0) {
            g_auto_cmd[3] = '|';
        } else if (strncmp(g_auto_cmd, "DREAM:", 6) == 0) {
            g_auto_cmd[5] = '|';
        }
    } else {
        check_auto_file();
    }

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Gemini92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("Gemini92Class", "GEMINI92 - Windows 3.1 Future Edition (HTTP)",
        WS_OVERLAPPEDWINDOW, 18, 24, 415, 265, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
