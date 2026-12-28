#include <windows.h>
#include <toolhelp.h>
#include <stdio.h>

/* SPYPRO.EXE - Live TOOLHELP.DLL Task/Heap + Ring-0 LABVXD.386 Telemetry Profiler */
extern int FAR PASCAL CallVxDStats(DWORD FAR *pEntry, DWORD FAR *pOut);

static DWORD g_vxd_entry = 0;
static BOOL g_vxd_checked = FALSE;

static int query_labvxd(DWORD *pSig, DWORD *pMs, DWORD *pCalls, DWORD *pVms) {
    DWORD out[4];
    if (!g_vxd_checked) {
        WORD lo = 0, hi = 0;
        g_vxd_checked = TRUE;
        _asm {
            mov ax, 1684h
            mov bx, 7A19h
            xor di, di
            mov es, di
            int 2Fh
            mov lo, di
            mov hi, es
        }
        g_vxd_entry = MAKELONG(lo, hi);
    }
    if (!g_vxd_entry) return 0;
    out[0] = out[1] = out[2] = out[3] = 0;
    CallVxDStats((DWORD FAR *)g_vxd_entry, (DWORD FAR *)out);
    if (out[0] != 0x1992310AL) return 0;
    *pSig = out[0]; *pMs = out[1]; *pCalls = out[2]; *pVms = out[3];
    return 1;
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    TASKENTRY te;
    GLOBALINFO gi;
    char buf[110];
    int y = 8;
    BOOL ok;
    HBRUSH hBr;
    RECT r;
    DWORD sig, ms, calls, vms;
    switch (msg) {
    case WM_CREATE:
        SetTimer(hWnd, 1, 750, NULL);
        return 0;
    case WM_TIMER:
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        gi.dwSize = sizeof(GLOBALINFO);
        if (GlobalInfo(&gi)) {
            sprintf(buf, "Global Heap: %u items (%u free) | FreeMem: %lu KB",
                    gi.wcItems, gi.wcItemsFree, GetFreeSpace(0) / 1024L);
            TextOut(hdc, 8, y, buf, lstrlen(buf));
            y += 18;
        }
        if (query_labvxd(&sig, &ms, &calls, &vms)) {
            sprintf(buf, "Ring-0 LABVXD: Up=%lums VMs=%lu/%lu API=%lu",
                    ms, vms & 0xFFFFL, vms >> 16, calls);
            TextOut(hdc, 8, y, buf, lstrlen(buf));
        } else {
            TextOut(hdc, 8, y, "Mode: Standard (800x600 SUPERVGA.DRV)", 37);
        }
        y += 22;
        te.dwSize = sizeof(TASKENTRY);
        ok = TaskFirst(&te);
        hBr = CreateSolidBrush(RGB(0, 128, 192));
        while (ok && y < 270) {
            int bw = 24 + (te.wcEvents * 10);
            if (bw > 130) bw = 130;
            sprintf(buf, "%-9s H=%04X Q=%5u Ev=%u",
                    te.szModule, te.hTask, te.wStackMinimum, te.wcEvents);
            TextOut(hdc, 8, y, buf, lstrlen(buf));
            r.left = 266; r.top = y + 2; r.right = 266 + bw; r.bottom = y + 14;
            FillRect(hdc, &r, hBr);
            y += 18;
            ok = TaskNext(&te);
        }
        DeleteObject(hBr);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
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
    wc.lpszClassName = "SpyProClass";
    RegisterClass(&wc);
    hWnd = CreateWindow("SpyProClass", "SPYPRO (TOOLHELP + Ring-0 VxD)",
        WS_OVERLAPPEDWINDOW, 30, 310, 440, 250, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
