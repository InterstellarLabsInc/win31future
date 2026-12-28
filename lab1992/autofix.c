#include <windows.h>
#include <toolhelp.h>
#include <string.h>
#include "net92.h"

/* AUTOFIX.EXE - Self-Healing Dr. Watson (TOOLHELP + NE2000 HTTP/1.0 Patch) */

#define ID_BTN_TEST   801
#define ID_BTN_HEAL   802
#define ID_BTN_PING   803
#define ID_BTN_CLEAR  804
#define ID_LOG_EDIT   805

static HINSTANCE g_hInst;
static HWND g_hWnd;
static HWND g_hLog;
static HWND g_hBtnTest;
static HWND g_hBtnHeal;
static HWND g_hBtnPing;

static const unsigned char g_srv_ip[4] = { 10, 0, 2, 2 };
static char g_rx[2048];
static int g_waiting = 0;
static int g_online = 0;
static int g_net_ready = 0;

static char g_log_buf[2048];
static char g_status[96] = "Monitoring TOOLHELP (HTTP 10.0.2.2:8080)...";

static int g_notify_ok = 0;
static int g_fault_count = 0;
static int g_heal_count = 0;
static int g_fault_seen = 0;

static volatile int g_pend_rip = 0;
static volatile WORD g_rip_cs = 0;
static volatile WORD g_rip_ip = 0;
static volatile WORD g_rip_ss = 0;
static volatile WORD g_rip_bp = 0;
static volatile WORD g_rip_exit = 0;

static volatile int g_pend_err = 0;
static volatile UINT g_log_err_code = 0;

static volatile int g_pend_exit = 0;
static volatile WORD g_exit_code = 0;

static void append_log(const char *line) {
    int cur_len;
    int add_len;
    int drop;
    cur_len = lstrlen(g_log_buf);
    add_len = lstrlen(line) + 2;
    if (cur_len + add_len >= (int)sizeof(g_log_buf) - 1) {
        drop = cur_len / 2;
        while (drop < cur_len && g_log_buf[drop] != '\n') {
            drop++;
        }
        if (drop < cur_len) {
            drop++;
        }
        lstrcpy(g_log_buf, g_log_buf + drop);
        cur_len = lstrlen(g_log_buf);
    }
    if (cur_len + add_len < (int)sizeof(g_log_buf) - 1) {
        lstrcat(g_log_buf, line);
        lstrcat(g_log_buf, "\r\n");
    }
    if (g_hLog) {
        SetWindowText(g_hLog, g_log_buf);
        SendMessage(g_hLog, EM_SETSEL, 0, MAKELONG(lstrlen(g_log_buf), lstrlen(g_log_buf)));
    }
}

BOOL CALLBACK _export NotifyProc(WORD wID, DWORD dwData) {
    NFYRIP FAR *lpRip;
    NFYLOGERROR FAR *lpErr;

    if (wID == NFY_RIP) {
        if (dwData != 0L) {
            lpRip = (NFYRIP FAR *)dwData;
            g_rip_cs = lpRip->wCS;
            g_rip_ip = lpRip->wIP;
            g_rip_ss = lpRip->wSS;
            g_rip_bp = lpRip->wBP;
            g_rip_exit = lpRip->wExitCode;
        }
        g_pend_rip = 1;
    } else if (wID == NFY_LOGERROR) {
        if (dwData != 0L) {
            lpErr = (NFYLOGERROR FAR *)dwData;
            g_log_err_code = lpErr->wErrCode;
        }
        g_pend_err = 1;
    } else if (wID == NFY_EXITTASK) {
        g_exit_code = (WORD)(dwData & 0x00FF);
        if (g_exit_code != 0) {
            g_pend_exit = 1;
        }
    }
    return FALSE;
}

static void trim_crlf(char *raw) {
    int len;
    len = lstrlen(raw);
    while (len > 0 && (raw[len - 1] == '\r' || raw[len - 1] == '\n' || raw[len - 1] == ' ')) {
        raw[--len] = 0;
    }
}

static void launch_buggy(void) {
    UINT rc;
    char msg[80];
    rc = WinExec("BUGGY.EXE", SW_SHOW);
    if (rc < 32) {
        rc = WinExec("C:\\WINDOWS\\BUGGY.EXE", SW_SHOW);
    }
    if (rc >= 32) {
        append_log("[LAUNCH] Started BUGGY.EXE. Click 'Compute 100 / x' with x=0 to trigger fault.");
        lstrcpy(g_status, "BUGGY.EXE running - click Compute to test.");
    } else {
        wsprintf(msg, "[ERR] Could not launch BUGGY.EXE (WinExec=%u).", rc);
        append_log(msg);
        lstrcpy(g_status, "Failed to launch BUGGY.EXE");
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void handle_reply(char *raw) {
    char *p1;
    char *p2;
    char path[96];
    char snippet[76];
    char msg[128];
    int plen;
    UINT rc;

    trim_crlf(raw);

    if (strncmp(raw, "PONG|", 5) == 0 || strncmp(raw, "READY|", 6) == 0) {
        g_online = 1;
        lstrcpyn(snippet, strncmp(raw, "PONG|", 5) == 0 ? raw + 5 : raw + 6, sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        wsprintf(msg, "[HTTP] ONLINE: %s", (LPSTR)snippet);
        append_log(msg);
        lstrcpy(g_status, "HTTP 10.0.2.2:8080 ONLINE - Ready to heal");
    } else if (strncmp(raw, "FIXED|", 6) == 0) {
        g_online = 1;
        g_heal_count++;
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
        lstrcpyn(snippet, p2 ? p2 + 1 : "?", 24);
        snippet[23] = 0;
        wsprintf(msg, "[HEALED] %s patched & recompiled (%s bytes)!",
            (LPSTR)path, (LPSTR)snippet);
        append_log(msg);
        rc = WinExec(path, SW_SHOW);
        if (rc >= 32) {
            append_log("[RELAUNCH] Healed BUGGY.EXE launched live!");
            wsprintf(g_status, "HEALED! Relaunched %s", (LPSTR)path);
        } else {
            wsprintf(msg, "[WARN] WinExec(%s) returned %u", (LPSTR)path, rc);
            append_log(msg);
            wsprintf(g_status, "Healed %s (WinExec=%u)", (LPSTR)path, rc);
        }
    } else if (strncmp(raw, "ERR|", 4) == 0) {
        lstrcpyn(snippet, raw + 4, sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        wsprintf(msg, "[ERR] %s", (LPSTR)snippet);
        append_log(msg);
        wsprintf(g_status, "Server error: %s", (LPSTR)snippet);
    } else if (lstrlen(raw) > 0) {
        lstrcpyn(snippet, raw, sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        append_log(snippet);
    }
}

static void do_http_req(const char *method, const char *path, const char *body, const char *wait_msg) {
    int n;
    int http_st;
    char snippet[68];
    char msg[120];
    HCURSOR old_cur;

    g_waiting = 1;
    lstrcpyn(g_status, wait_msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    EnableWindow(g_hBtnHeal, FALSE);
    EnableWindow(g_hBtnPing, FALSE);
    InvalidateRect(g_hWnd, NULL, FALSE);
    UpdateWindow(g_hWnd);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    n = net92_http_req(method, g_srv_ip, NET92_DEFAULT_PORT,
                       "10.0.2.2:8080", path, body,
                       g_rx, sizeof(g_rx), &http_st);
    SetCursor(old_cur);

    g_waiting = 0;
    EnableWindow(g_hBtnHeal, TRUE);
    EnableWindow(g_hBtnPing, TRUE);

    if (n >= 0) {
        g_net_ready = 1;
        handle_reply(g_rx);
    } else {
        g_online = 0;
        lstrcpyn(snippet, net92_last_err(), sizeof(snippet));
        snippet[sizeof(snippet) - 1] = 0;
        wsprintf(msg, "[ERR] HTTP %s failed: %s", (LPSTR)path, (LPSTR)snippet);
        append_log(msg);
        wsprintf(g_status, "HTTP error: %s", (LPSTR)snippet);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void flush_toolhelp_events(void) {
    char msg[120];
    int dirty;
    dirty = 0;

    if (g_pend_rip) {
        g_pend_rip = 0;
        g_fault_count++;
        g_fault_seen = 1;
        wsprintf(msg, "[NFY_RIP] Fault #%d CS:IP=%04X:%04X SS:BP=%04X:%04X exit=0x%04X",
            g_fault_count, g_rip_cs, g_rip_ip, g_rip_ss, g_rip_bp, g_rip_exit);
        append_log(msg);
        wsprintf(g_status, "FAULT CAPTURED at %04X:%04X - Click Heal & Relaunch!",
            g_rip_cs, g_rip_ip);
        dirty = 1;
    }
    if (g_pend_err) {
        g_pend_err = 0;
        g_fault_count++;
        g_fault_seen = 1;
        wsprintf(msg, "[NFY_LOGERROR] Error code=0x%04X", g_log_err_code);
        append_log(msg);
        wsprintf(g_status, "LOGERROR 0x%04X captured - Click Heal & Relaunch!", g_log_err_code);
        dirty = 1;
    }
    if (g_pend_exit) {
        g_pend_exit = 0;
        wsprintf(msg, "[NFY_EXITTASK] Task exited abnormally (code=0x%02X)", g_exit_code);
        append_log(msg);
        dirty = 1;
    }
    if (dirty) {
        InvalidateRect(g_hWnd, NULL, FALSE);
    }
}

static void draw_bevel(HDC hdc, int l, int t, int r, int b, BOOL sunken) {
    HPEN hi;
    HPEN sh;
    HPEN oldp;
    HBRUSH br;
    RECT rc;
    rc.left = l;
    rc.top = t;
    rc.right = r;
    rc.bottom = b;
    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    hi = CreatePen(PS_SOLID, 1, sunken ? RGB(128, 128, 128) : RGB(255, 255, 255));
    sh = CreatePen(PS_SOLID, 1, sunken ? RGB(255, 255, 255) : RGB(128, 128, 128));
    oldp = SelectObject(hdc, hi);
    MoveTo(hdc, l, b - 1);
    LineTo(hdc, l, t);
    LineTo(hdc, r - 1, t);
    SelectObject(hdc, sh);
    MoveTo(hdc, r - 1, t);
    LineTo(hdc, r - 1, b - 1);
    LineTo(hdc, l, b - 1);
    SelectObject(hdc, oldp);
    DeleteObject(hi);
    DeleteObject(sh);
}

static void paint_ui(HWND hWnd) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    RECT bar;
    HBRUSH br;
    HFONT hFont;
    HFONT hOld;
    char stats[80];

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);

    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    bar.left = 0;
    bar.top = 0;
    bar.right = rc.right;
    bar.bottom = 42;
    br = CreateSolidBrush(RGB(128, 0, 0));
    FillRect(hdc, &bar, br);
    DeleteObject(br);

    SetBkMode(hdc, TRANSPARENT);
    hFont = CreateFont(18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    hOld = SelectObject(hdc, hFont);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 12, 6, "SELF-HEALING DR. WATSON", 23);
    SelectObject(hdc, hOld);
    DeleteObject(hFont);

    SetTextColor(hdc, RGB(255, 224, 192));
    TextOut(hdc, 12, 24, "TOOLHELP NFY_RIP Monitor + NE2000 HTTP Auto-Patcher", 51);

    draw_bevel(hdc, 12, 86, 444, 112, TRUE);
    SetTextColor(hdc, RGB(0, 0, 0));
    wsprintf(stats, "TOOLHELP: %s   |   Faults: %d   |   Healed: %d",
        (LPSTR)(g_notify_ok ? "ACTIVE" : "FAILED"), g_fault_count, g_heal_count);
    TextOut(hdc, 20, 92, stats, lstrlen(stats));

    draw_bevel(hdc, 12, 268, 444, 294, TRUE);
    bar.left = 20;
    bar.top = 275;
    bar.right = 32;
    bar.bottom = 287;
    br = CreateSolidBrush(g_waiting ? RGB(255, 192, 0) :
        (g_fault_seen && g_heal_count == 0 ? RGB(220, 0, 0) :
        (g_online || g_heal_count > 0 ? RGB(0, 200, 64) :
        (g_net_ready ? RGB(180, 128, 0) : RGB(128, 128, 128)))));
    FillRect(hdc, &bar, br);
    DeleteObject(br);
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 38, 273, g_status, lstrlen(g_status));

    EndPaint(hWnd, &ps);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    char body[128];
    char msgbuf[144];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_log_buf[0] = 0;

        g_hBtnTest = CreateWindow("BUTTON", "Test Buggy App",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            12, 52, 118, 26, hWnd, (HMENU)ID_BTN_TEST, g_hInst, NULL);
        g_hBtnHeal = CreateWindow("BUTTON", "Heal && Relaunch",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            138, 52, 124, 26, hWnd, (HMENU)ID_BTN_HEAL, g_hInst, NULL);
        g_hBtnPing = CreateWindow("BUTTON", "Ping HTTP",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            270, 52, 86, 26, hWnd, (HMENU)ID_BTN_PING, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear Log",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            364, 52, 80, 26, hWnd, (HMENU)ID_BTN_CLEAR, g_hInst, NULL);

        g_hLog = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            12, 120, 432, 140, hWnd, (HMENU)ID_LOG_EDIT, g_hInst, NULL);

        g_notify_ok = NotifyRegister(NULL, (LPFNNOTIFYCALLBACK)NotifyProc, NF_NORMAL | NF_RIP);
        if (g_notify_ok) {
            append_log("[INIT] TOOLHELP NotifyRegister(NF_RIP) active.");
        } else {
            append_log("[WARN] NotifyRegister returned FALSE.");
        }
        if (net92_init() == NET92_OK) {
            g_net_ready = 1;
            append_log("[INIT] NE2000 ready. Patch endpoint: http://10.0.2.2:8080/fix");
        } else {
            append_log("[WARN] NE2000 unavailable. Launch with dosbox-run-net.conf.");
        }
        append_log("[INFO] 1) Click 'Test Buggy App'  2) Trigger Div/0  3) Click 'Heal & Relaunch'.");

        SetTimer(hWnd, 1, 150, NULL);
        return 0;

    case WM_TIMER:
        if (wParam == 1) {
            flush_toolhelp_events();
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_TEST) {
            launch_buggy();
        } else if (wParam == ID_BTN_HEAL) {
            if (!g_waiting) {
                if (g_fault_seen && (g_rip_cs != 0 || g_rip_ip != 0)) {
                    wsprintf(body, "buggy.c|Divide by zero at CS:IP %04X:%04X (exit 0x%04X)",
                        g_rip_cs, g_rip_ip, g_rip_exit);
                } else {
                    lstrcpy(body, "buggy.c|Divide by zero at CS:IP");
                }
                wsprintf(msgbuf, "[POST /fix] %s", (LPSTR)body);
                append_log(msgbuf);
                do_http_req("POST", "/fix", body, "Sending buggy.c to 10.0.2.2:8080/fix...");
            }
        } else if (wParam == ID_BTN_PING) {
            if (!g_waiting) {
                do_http_req("GET", "/ping", NULL, "Pinging http://10.0.2.2:8080/ping ...");
            }
        } else if (wParam == ID_BTN_CLEAR) {
            g_log_buf[0] = 0;
            SetWindowText(g_hLog, "");
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        if (g_notify_ok) {
            NotifyUnRegister(NULL);
            g_notify_ok = 0;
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
    wc.hIcon = LoadIcon(NULL, IDI_EXCLAMATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Autofix92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("Autofix92Class", "Self-Healing Dr. Watson 1992 (HTTP)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
        150, 90, 464, 332, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
