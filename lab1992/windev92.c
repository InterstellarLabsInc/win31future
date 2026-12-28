#include <windows.h>
#include <stdio.h>
#include <string.h>

/* WINDEV92.EXE - Self-Hosted Mini C 6.0 IDE for Windows 3.1 */

#define ID_BTN_LOAD   101
#define ID_BTN_SAVE   102
#define ID_BTN_BUILD  103
#define ID_BTN_RUN    104
#define ID_BTN_CLEAR  105
#define ID_BTN_TMPL   106
#define ID_EDIT_SRC   201
#define ID_EDIT_OUT   202
#define ID_TIMER_BLD  301

#define SRC_PATH  "C:\\TMP\\SCRATCH.C"
#define DEF_PATH  "C:\\TMP\\SCRATCH.DEF"
#define BAT_PATH  "C:\\TMP\\BUILD92.BAT"
#define LOG_PATH  "C:\\TMP\\BUILD92.LOG"
#define DON_PATH  "C:\\TMP\\BUILD92.DON"
#define EXE_PATH  "C:\\TMP\\SCRATCH.EXE"

#define MAX_IO_BUF 8192

static HINSTANCE g_hInst = NULL;
static HWND g_hWnd = NULL;
static HWND g_hEditSrc = NULL;
static HWND g_hEditOut = NULL;
static int g_building = 0;
static int g_poll_ticks = 0;
static char g_status[96] = "Ready  |  C:\\TMP\\SCRATCH.C";

static char g_tmpl_src[] =
    "#include <windows.h>\r\n"
    "\r\n"
    "long FAR PASCAL _export WndProc(HWND hWnd, UINT msg,\r\n"
    "                                WPARAM wParam, LPARAM lParam)\r\n"
    "{\r\n"
    "    HDC hdc;\r\n"
    "    PAINTSTRUCT ps;\r\n"
    "    HBRUSH hBr;\r\n"
    "    RECT rc;\r\n"
    "    (void)wParam;\r\n"
    "    (void)lParam;\r\n"
    "    switch (msg) {\r\n"
    "    case WM_PAINT:\r\n"
    "        hdc = BeginPaint(hWnd, &ps);\r\n"
    "        GetClientRect(hWnd, &rc);\r\n"
    "        hBr = CreateSolidBrush(RGB(0, 64, 128));\r\n"
    "        FillRect(hdc, &rc, hBr);\r\n"
    "        DeleteObject(hBr);\r\n"
    "        SetBkMode(hdc, TRANSPARENT);\r\n"
    "        SetTextColor(hdc, RGB(0, 255, 192));\r\n"
    "        TextOut(hdc, 24, 28, \"Hello from WINDEV92!\", 20);\r\n"
    "        SetTextColor(hdc, RGB(255, 255, 128));\r\n"
    "        TextOut(hdc, 24, 52, \"Built inside Windows 3.1 C 6.0\", 30);\r\n"
    "        EndPaint(hWnd, &ps);\r\n"
    "        return 0;\r\n"
    "    case WM_DESTROY:\r\n"
    "        PostQuitMessage(0);\r\n"
    "        return 0;\r\n"
    "    }\r\n"
    "    return DefWindowProc(hWnd, msg, wParam, lParam);\r\n"
    "}\r\n"
    "\r\n"
    "int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev,\r\n"
    "                   LPSTR lpCmd, int nShow)\r\n"
    "{\r\n"
    "    WNDCLASS wc;\r\n"
    "    HWND hWnd;\r\n"
    "    MSG msg;\r\n"
    "    (void)hPrev;\r\n"
    "    (void)lpCmd;\r\n"
    "    wc.style = CS_HREDRAW | CS_VREDRAW;\r\n"
    "    wc.lpfnWndProc = WndProc;\r\n"
    "    wc.cbClsExtra = 0;\r\n"
    "    wc.cbWndExtra = 0;\r\n"
    "    wc.hInstance = hInst;\r\n"
    "    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);\r\n"
    "    wc.hCursor = LoadCursor(NULL, IDC_ARROW);\r\n"
    "    wc.hbrBackground = GetStockObject(WHITE_BRUSH);\r\n"
    "    wc.lpszMenuName = NULL;\r\n"
    "    wc.lpszClassName = \"Scratch92Class\";\r\n"
    "    RegisterClass(&wc);\r\n"
    "    hWnd = CreateWindow(\"Scratch92Class\", \"Scratch92 App\",\r\n"
    "        WS_OVERLAPPEDWINDOW, 100, 100, 320, 150,\r\n"
    "        NULL, NULL, hInst, NULL);\r\n"
    "    ShowWindow(hWnd, nShow);\r\n"
    "    UpdateWindow(hWnd);\r\n"
    "    while (GetMessage(&msg, NULL, 0, 0)) {\r\n"
    "        TranslateMessage(&msg);\r\n"
    "        DispatchMessage(&msg);\r\n"
    "    }\r\n"
    "    return msg.wParam;\r\n"
    "}\r\n";

static char g_tmpl_def[] =
    "NAME         SCRATCH\r\n"
    "DESCRIPTION  'WinDev92 Scratch Application'\r\n"
    "EXETYPE      WINDOWS\r\n"
    "STUB         'WINSTUB.EXE'\r\n"
    "CODE         PRELOAD MOVEABLE DISCARDABLE\r\n"
    "DATA         PRELOAD MOVEABLE MULTIPLE\r\n"
    "HEAPSIZE     4096\r\n"
    "STACKSIZE    8192\r\n"
    "EXPORTS\r\n"
    "    WndProc  @1\r\n";

static void copy_str(char *dst, const char *src, int max_len)
{
    int i;
    i = 0;
    while (i < max_len - 1 && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void set_status(const char *msg)
{
    copy_str(g_status, msg, (int)sizeof(g_status));
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, FALSE);
    }
}

static int file_exists(const char *path)
{
    HFILE hf;
    hf = _lopen(path, OF_READ);
    if (hf == HFILE_ERROR) {
        return 0;
    }
    _lclose(hf);
    return 1;
}

static void write_str_file(const char *path, const char *data, UINT len)
{
    HFILE hf;
    hf = _lcreat(path, 0);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, (LPSTR)data, len);
        _lclose(hf);
    }
}

static void read_file_to_edit(const char *path, HWND hEdit, int *out_bytes)
{
    HFILE hf;
    HGLOBAL hMem;
    LPSTR lpBuf;
    UINT got;
    UINT total;

    if (out_bytes) {
        *out_bytes = 0;
    }
    hf = _lopen(path, OF_READ);
    if (hf == HFILE_ERROR) {
        return;
    }
    hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, MAX_IO_BUF);
    if (!hMem) {
        _lclose(hf);
        return;
    }
    lpBuf = (LPSTR)GlobalLock(hMem);
    total = 0;
    if (lpBuf) {
        while (total < MAX_IO_BUF - 1) {
            got = _lread(hf, lpBuf + total, (UINT)(MAX_IO_BUF - 1 - total));
            if (got == 0 || got == (UINT)HFILE_ERROR) {
                break;
            }
            total += got;
        }
        lpBuf[total] = '\0';
        SetWindowText(hEdit, lpBuf);
        GlobalUnlock(hMem);
    }
    GlobalFree(hMem);
    _lclose(hf);
    if (out_bytes) {
        *out_bytes = (int)total;
    }
}

static int save_edit_to_file(HWND hEdit, const char *path, int *out_bytes)
{
    HFILE hf;
    HGLOBAL hMem;
    LPSTR lpBuf;
    int len;
    UINT wrote;

    if (out_bytes) {
        *out_bytes = 0;
    }
    len = GetWindowTextLength(hEdit);
    if (len >= MAX_IO_BUF) {
        len = MAX_IO_BUF - 1;
    }
    hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)(len + 2));
    if (!hMem) {
        return 0;
    }
    lpBuf = (LPSTR)GlobalLock(hMem);
    if (!lpBuf) {
        GlobalFree(hMem);
        return 0;
    }
    GetWindowText(hEdit, lpBuf, len + 1);
    hf = _lcreat(path, 0);
    if (hf == HFILE_ERROR) {
        GlobalUnlock(hMem);
        GlobalFree(hMem);
        return 0;
    }
    wrote = _lwrite(hf, lpBuf, (UINT)lstrlen(lpBuf));
    _lclose(hf);
    GlobalUnlock(hMem);
    GlobalFree(hMem);
    if (out_bytes) {
        *out_bytes = (int)wrote;
    }
    return 1;
}

static void do_load(void)
{
    int bytes;
    char msg[96];

    if (!file_exists(SRC_PATH)) {
        SetWindowText(g_hEditOut, "Cannot open C:\\TMP\\SCRATCH.C\r\nClick Template or Save to create it.");
        set_status("Load failed: file not found");
        return;
    }
    read_file_to_edit(SRC_PATH, g_hEditSrc, &bytes);
    sprintf(msg, "Loaded %s (%d bytes)", SRC_PATH, bytes);
    set_status(msg);
}

static void do_save(void)
{
    int bytes;
    char msg[96];

    if (save_edit_to_file(g_hEditSrc, SRC_PATH, &bytes)) {
        sprintf(msg, "Saved %s (%d bytes)", SRC_PATH, bytes);
        set_status(msg);
    } else {
        set_status("Save failed! Check C:\\TMP exists");
    }
}

static void do_build(void)
{
    int bytes;
    UINT exec_ret;
    OFSTRUCT of;
    static char bat[] =
        "@echo off\r\n"
        "set PATH=C:\\WIN31\\DEV\\TOOLS;C:\\\r\n"
        "set INCLUDE=C:\\WIN31\\CORE\\INC;C:\\WIN31\\DEV\\INC\r\n"
        "set LIB=C:\\WIN31\\CORE\\LIBW;C:\\WIN31\\DEV\\LIB\r\n"
        "set TMP=C:\\TMP\r\n"
        "set TEMP=C:\\TMP\r\n"
        "cd \\TMP\r\n"
        "if exist SCRATCH.EXE del SCRATCH.EXE\r\n"
        "if exist SCRATCH.OBJ del SCRATCH.OBJ\r\n"
        "if exist BUILD92.DON del BUILD92.DON\r\n"
        "echo === CL C 6.0 BUILD === > C:\\TMP\\BUILD92.LOG\r\n"
        "cl -c -G2sw -W3 -AM -Oas -Zp SCRATCH.C < nul >> C:\\TMP\\BUILD92.LOG\r\n"
        "if not exist SCRATCH.OBJ goto end\r\n"
        "echo === LINK === >> C:\\TMP\\BUILD92.LOG\r\n"
        "link /NOD /AL:16 SCRATCH.OBJ, SCRATCH.EXE, SCRATCH.MAP, libw mlibcew toolhelp, SCRATCH.DEF; < nul >> C:\\TMP\\BUILD92.LOG\r\n"
        "if not exist SCRATCH.EXE goto end\r\n"
        "echo === RC -31 === >> C:\\TMP\\BUILD92.LOG\r\n"
        "rc -31 SCRATCH.EXE < nul >> C:\\TMP\\BUILD92.LOG\r\n"
        ":end\r\n"
        "echo DONE > C:\\TMP\\BUILD92.DON\r\n";

    if (g_building) {
        set_status("Build already in progress...");
        return;
    }
    if (!save_edit_to_file(g_hEditSrc, SRC_PATH, &bytes)) {
        set_status("Build aborted: could not save SCRATCH.C");
        return;
    }
    if (!file_exists(DEF_PATH)) {
        write_str_file(DEF_PATH, g_tmpl_def, (UINT)lstrlen(g_tmpl_def));
    }
    write_str_file(BAT_PATH, bat, (UINT)lstrlen(bat));
    write_str_file(LOG_PATH, "Invoking CL / LINK / RC via COMMAND.COM...\r\n", 44);
    OpenFile(DON_PATH, &of, OF_DELETE);
    SetWindowText(g_hEditOut, "Building C:\\TMP\\SCRATCH.C via C 6.0 toolchain...\r\nWaiting for C:\\TMP\\BUILD92.DON...");

    exec_ret = WinExec("COMMAND.COM /C C:\\TMP\\BUILD92.BAT", SW_SHOWMINNOACTIVE);
    if (exec_ret <= 31) {
        char emsg[96];
        sprintf(emsg, "WinExec failed (err=%u). Check C:\\TMP\\BUILD92.BAT", exec_ret);
        SetWindowText(g_hEditOut, emsg);
        set_status("Build launch failed");
        return;
    }
    g_building = 1;
    g_poll_ticks = 0;
    SetTimer(g_hWnd, ID_TIMER_BLD, 400, NULL);
    set_status("Building SCRATCH.C...");
}

static void do_run(void)
{
    UINT ret;
    char msg[96];

    if (!file_exists(EXE_PATH)) {
        SetWindowText(g_hEditOut, "C:\\TMP\\SCRATCH.EXE not found.\r\nClick Build first.");
        set_status("Run failed: SCRATCH.EXE missing");
        return;
    }
    ret = WinExec(EXE_PATH, SW_SHOWNORMAL);
    if (ret <= 31) {
        sprintf(msg, "Run failed (WinExec err=%u)", ret);
        set_status(msg);
    } else {
        set_status("Launched C:\\TMP\\SCRATCH.EXE");
    }
}

static void layout_controls(HWND hWnd)
{
    RECT rc;
    int w;
    int h;
    int src_h;
    int out_y;
    int out_h;

    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 200) {
        w = 200;
    }
    if (h < 180) {
        h = 180;
    }
    src_h = ((h - 86) * 65) / 100;
    if (src_h < 60) {
        src_h = 60;
    }
    out_y = 48 + src_h + 18;
    out_h = h - out_y - 22;
    if (out_h < 40) {
        out_h = 40;
    }
    if (g_hEditSrc) {
        MoveWindow(g_hEditSrc, 8, 48, w - 16, src_h, TRUE);
    }
    if (g_hEditOut) {
        MoveWindow(g_hEditOut, 8, out_y, w - 16, out_h, TRUE);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    RECT bar;
    HFONT hFixed;
    HBRUSH hBr;
    int bytes;
    int out_y;
    int src_h;
    int h;
    char msgbuf[96];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        CreateWindow("BUTTON", "Load",     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8,   6, 56, 22, hWnd, (HMENU)ID_BTN_LOAD,  g_hInst, NULL);
        CreateWindow("BUTTON", "Save",     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            68,  6, 56, 22, hWnd, (HMENU)ID_BTN_SAVE,  g_hInst, NULL);
        CreateWindow("BUTTON", "Build",    WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            128, 6, 60, 22, hWnd, (HMENU)ID_BTN_BUILD, g_hInst, NULL);
        CreateWindow("BUTTON", "Run",      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            192, 6, 56, 22, hWnd, (HMENU)ID_BTN_RUN,   g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            252, 6, 56, 22, hWnd, (HMENU)ID_BTN_CLEAR, g_hInst, NULL);
        CreateWindow("BUTTON", "Template", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            312, 6, 74, 22, hWnd, (HMENU)ID_BTN_TMPL,  g_hInst, NULL);

        g_hEditSrc = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN,
            8, 48, 480, 180, hWnd, (HMENU)ID_EDIT_SRC, g_hInst, NULL);

        g_hEditOut = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
            8, 246, 480, 90, hWnd, (HMENU)ID_EDIT_OUT, g_hInst, NULL);

        hFixed = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        SendMessage(g_hEditSrc, WM_SETFONT, (WPARAM)hFixed, MAKELPARAM(TRUE, 0));
        SendMessage(g_hEditOut, WM_SETFONT, (WPARAM)hFixed, MAKELPARAM(TRUE, 0));

        if (file_exists(SRC_PATH)) {
            do_load();
        } else {
            SetWindowText(g_hEditSrc, g_tmpl_src);
            set_status("Loaded starter template  |  Click Build to compile");
        }
        SetWindowText(g_hEditOut,
            "WinDev92 C 6.0 Build Output\r\n"
            "Target: C:\\TMP\\SCRATCH.C -> C:\\TMP\\SCRATCH.EXE\r\n"
            "Ready.");
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_LOAD:
            do_load();
            break;
        case ID_BTN_SAVE:
            do_save();
            break;
        case ID_BTN_BUILD:
            do_build();
            break;
        case ID_BTN_RUN:
            do_run();
            break;
        case ID_BTN_CLEAR:
            SetWindowText(g_hEditSrc, "");
            set_status("Editor cleared");
            break;
        case ID_BTN_TMPL:
            SetWindowText(g_hEditSrc, g_tmpl_src);
            set_status("Template restored  |  Click Save or Build");
            break;
        }
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER_BLD && g_building) {
            g_poll_ticks++;
            if (file_exists(DON_PATH)) {
                KillTimer(hWnd, ID_TIMER_BLD);
                g_building = 0;
                read_file_to_edit(LOG_PATH, g_hEditOut, &bytes);
                if (file_exists(EXE_PATH)) {
                    set_status("Build OK! C:\\TMP\\SCRATCH.EXE ready  (click Run)");
                } else {
                    set_status("Build finished with errors (see output)");
                }
            } else if (g_poll_ticks > 100) {
                KillTimer(hWnd, ID_TIMER_BLD);
                g_building = 0;
                read_file_to_edit(LOG_PATH, g_hEditOut, &bytes);
                sprintf(msgbuf, "Build timed out (%d polls) - check log", g_poll_ticks);
                set_status(msgbuf);
            }
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        h = rc.bottom - rc.top;
        src_h = ((h - 86) * 65) / 100;
        if (src_h < 60) {
            src_h = 60;
        }
        out_y = 48 + src_h + 2;

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 128));
        TextOut(hdc, 10, 32, "Source: C:\\TMP\\SCRATCH.C", 24);
        TextOut(hdc, 10, out_y, "Build Output (CL / LINK / RC):", 30);

        bar.left = 0;
        bar.right = rc.right;
        bar.top = rc.bottom - 20;
        bar.bottom = rc.bottom;
        hBr = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &bar, hBr);
        DeleteObject(hBr);

        MoveTo(hdc, 0, bar.top);
        LineTo(hdc, rc.right, bar.top);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 8, bar.top + 3, g_status, lstrlen(g_status));
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        if (g_building) {
            KillTimer(hWnd, ID_TIMER_BLD);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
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
    wc.lpszClassName = "WinDev92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("WinDev92Class", "WinDev92 - Mini C 6.0 IDE",
        WS_OVERLAPPEDWINDOW, 30, 24, 540, 390,
        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
