#include <windows.h>
#include <stdio.h>

/* NEINSPEC.EXE - Live Win16 NE Header & Hex Inspector */
static const char *g_targets[] = {
    "C:\\WINDOWS\\CALC.EXE",
    "C:\\WINDOWS\\PROGMAN.EXE",
    "C:\\WINDOWS\\KRNL386.EXE",
    "C:\\WINDOWS\\USER.EXE"
};
static int g_sel = 0;

static void inspect_file(HDC hdc, const char *path) {
    HFILE hf;
    unsigned char hdr[128];
    unsigned char ne[64];
    int n, y = 44, r, c;
    char line[96];
    WORD ne_off, seg_cnt, ent_cs, ent_ip, flags;
    hf = _lopen(path, OF_READ);
    if (hf == HFILE_ERROR) {
        sprintf(line, "Cannot open %s", path);
        TextOut(hdc, 10, y, line, lstrlen(line));
        return;
    }
    n = _lread(hf, hdr, sizeof(hdr));
    if (n >= 64 && hdr[0] == 'M' && hdr[1] == 'Z') {
        ne_off = *(WORD *)(hdr + 0x3C);
        _llseek(hf, (LONG)ne_off, 0);
        if (_lread(hf, ne, sizeof(ne)) >= 40 && ne[0] == 'N' && ne[1] == 'E') {
            flags   = *(WORD *)(ne + 0x0C);
            ent_ip  = *(WORD *)(ne + 0x14);
            ent_cs  = *(WORD *)(ne + 0x16);
            seg_cnt = *(WORD *)(ne + 0x1C);
            sprintf(line, "%s  [NE @ 0x%04X]", path, ne_off);
            TextOut(hdc, 10, y, line, lstrlen(line)); y += 18;
            sprintf(line, "Flags=0x%04X  Segs=%u  Entry=%04X:%04X", flags, seg_cnt, ent_cs, ent_ip);
            TextOut(hdc, 10, y, line, lstrlen(line)); y += 22;
        } else {
            sprintf(line, "%s  [MZ DOS Executable]", path);
            TextOut(hdc, 10, y, line, lstrlen(line)); y += 22;
        }
    }
    for (r = 0; r < 6; r++) {
        int off = r * 8;
        int p = sprintf(line, "%04X: ", off);
        for (c = 0; c < 8 && off + c < n; c++) {
            p += sprintf(line + p, "%02X ", hdr[off + c]);
        }
        TextOut(hdc, 10, y, line, lstrlen(line));
        y += 16;
    }
    _lclose(hf);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    switch (msg) {
    case WM_LBUTTONDOWN:
        g_sel = (g_sel + 1) % 4;
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        TextOut(hdc, 10, 10, "Click window to cycle target NE binary", 38);
        inspect_file(hdc, g_targets[g_sel]);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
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
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "NeInspecClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("NeInspecClass", "NE Header & Hex Inspector",
        WS_OVERLAPPEDWINDOW, 40, 40, 390, 230, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
