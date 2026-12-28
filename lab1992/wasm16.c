#include <windows.h>
#include <stdio.h>

/* WASM16.EXE - WebAssembly MVP Bytecode Loader & Interpreter on Windows 3.1 */
static unsigned char g_wasm[256];
static int g_wasm_len = 0;
static char g_src[32] = "built-in";

static void load_wasm(void) {
    HFILE hf = _lopen("C:\\WINDOWS\\DEMO.WASM", OF_READ);
    if (hf != HFILE_ERROR) {
        g_wasm_len = _lread(hf, g_wasm, sizeof(g_wasm));
        _lclose(hf);
        if (g_wasm_len >= 9 && g_wasm[0] == 0 && g_wasm[1] == 'a') {
            lstrcpy(g_src, "DEMO.WASM");
            return;
        }
    }
    /* Fallback embedded module: local.get 0, const 6, mul, const 12, add, end */
    g_wasm[0] = 0; g_wasm[1] = 'a'; g_wasm[2] = 's'; g_wasm[3] = 'm';
    g_wasm[4] = 1; g_wasm[5] = 0; g_wasm[6] = 0; g_wasm[7] = 0;
    g_wasm[8] = 0x20; g_wasm[9] = 0x00; g_wasm[10] = 0x41; g_wasm[11] = 0x06;
    g_wasm[12] = 0x6C; g_wasm[13] = 0x41; g_wasm[14] = 0x0C; g_wasm[15] = 0x6A;
    g_wasm[16] = 0x0B;
    g_wasm_len = 17;
    lstrcpy(g_src, "embedded");
}

static long run_wasm_i32(long arg0, char *trace) {
    long stack[16];
    int sp = 0, pc = 8, tpos = 0;
    if (g_wasm_len < 9 || g_wasm[0] != 0 || g_wasm[1] != 'a' || g_wasm[2] != 's' || g_wasm[3] != 'm') {
        lstrcpy(trace, "Bad \\0asm magic");
        return -1;
    }
    while (pc < g_wasm_len) {
        unsigned char op = g_wasm[pc++];
        if (op == 0x20 && pc < g_wasm_len) {
            pc++; stack[sp++] = arg0;
            tpos += sprintf(trace + tpos, "local.get0 ");
        } else if (op == 0x41 && pc < g_wasm_len) {
            long v = (signed char)g_wasm[pc++];
            stack[sp++] = v;
            tpos += sprintf(trace + tpos, "const(%ld) ", v);
        } else if (op == 0x6A && sp >= 2) {
            long b = stack[--sp], a = stack[--sp];
            stack[sp++] = a + b;
            tpos += sprintf(trace + tpos, "add ");
        } else if (op == 0x6B && sp >= 2) {
            long b = stack[--sp], a = stack[--sp];
            stack[sp++] = a - b;
            tpos += sprintf(trace + tpos, "sub ");
        } else if (op == 0x6C && sp >= 2) {
            long b = stack[--sp], a = stack[--sp];
            stack[sp++] = a * b;
            tpos += sprintf(trace + tpos, "mul ");
        } else if (op == 0x0B) {
            tpos += sprintf(trace + tpos, "end");
            break;
        }
    }
    return (sp > 0) ? stack[sp - 1] : 0;
}

static long g_arg = 5;

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    char trace[160], out[96];
    long res;
    switch (msg) {
    case WM_LBUTTONDOWN:
        g_arg = (g_arg + 1) % 20;
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        res = run_wasm_i32(g_arg, trace);
        sprintf(out, "WASM16 Runtime  [Source: %s, %d bytes]", g_src, g_wasm_len);
        TextOut(hdc, 10, 10, out, lstrlen(out));
        sprintf(out, "Header: \\0asm v%u  (supports get/const/add/sub/mul)", (unsigned)g_wasm[4]);
        TextOut(hdc, 10, 34, out, lstrlen(out));
        sprintf(out, "Trace: %s", trace);
        TextOut(hdc, 10, 56, out, lstrlen(out));
        sprintf(out, "Input x=%ld  =>  Result = %ld   (click to step x)", g_arg, res);
        TextOut(hdc, 10, 82, out, lstrlen(out));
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
    load_wasm();
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Wasm16Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Wasm16Class", "WASM16 Runtime on Win 3.1",
        WS_OVERLAPPEDWINDOW, 390, 260, 410, 160, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
