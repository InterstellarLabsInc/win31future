#include <windows.h>
#include <stdio.h>

/* ASM16.EXE - Mini 16-bit x86 Assembler, Live Stepper & Real .COM Emitter */
#define ID_STEP 301
#define ID_EMIT 302

static unsigned char g_code[32];
static int g_len = 0;
static WORD g_ax = 0, g_ip = 0;
static HINSTANCE g_hInst;
static char g_msg[64] = "Click Step to run or Emit .COM to save C:\\TMP\\HELLO92.COM";

static void assemble_demo(void) {
    /* MOV AX, 30 ; ADD AX, 12 ; NOP ; HLT */
    g_len = 0;
    g_code[g_len++] = 0xB8; g_code[g_len++] = 30; g_code[g_len++] = 0;
    g_code[g_len++] = 0x05; g_code[g_len++] = 12; g_code[g_len++] = 0;
    g_code[g_len++] = 0x90;
    g_code[g_len++] = 0xF4;
    g_ax = 0; g_ip = 0;
}

static void emit_com(void) {
    /* Real runnable DOS .COM: MOV DX, 0109h ; MOV AH, 09h ; INT 21h ; MOV AX, 4C00h ; INT 21h ; "Hi from ASM16!\r\n$" */
    static const unsigned char com[] = {
        0xBA, 0x0C, 0x01,       /* MOV DX, 010Ch */
        0xB4, 0x09,             /* MOV AH, 09h   */
        0xCD, 0x21,             /* INT 21h       */
        0xB8, 0x00, 0x4C,       /* MOV AX, 4C00h */
        0xCD, 0x21,             /* INT 21h       */
        'H','i',' ','f','r','o','m',' ','A','S','M','1','6','!','\r','\n','$'
    };
    HFILE hf = _lcreat("C:\\TMP\\HELLO92.COM", 0);
    if (hf == HFILE_ERROR) { lstrcpy(g_msg, "Failed to write HELLO92.COM"); return; }
    _lwrite(hf, (LPSTR)com, sizeof(com));
    _lclose(hf);
    lstrcpy(g_msg, "Wrote runnable 29-byte C:\\TMP\\HELLO92.COM!");
}

static void step_cpu(void) {
    if (g_ip >= (WORD)g_len) return;
    if (g_code[g_ip] == 0xB8) {
        g_ax = g_code[g_ip + 1] | (g_code[g_ip + 2] << 8);
        g_ip += 3;
    } else if (g_code[g_ip] == 0x05) {
        g_ax += (WORD)(g_code[g_ip + 1] | (g_code[g_ip + 2] << 8));
        g_ip += 3;
    } else if (g_code[g_ip] == 0x90) {
        g_ip += 1;
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    char buf[96];
    int i, p;
    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Step / Reset", WS_CHILD|WS_VISIBLE, 10, 8, 92, 24, hWnd, (HMENU)ID_STEP, g_hInst, NULL);
        CreateWindow("BUTTON", "Emit .COM",    WS_CHILD|WS_VISIBLE, 110, 8, 92, 24, hWnd, (HMENU)ID_EMIT, g_hInst, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_STEP) {
            if (g_ip < (WORD)g_len && g_code[g_ip] != 0xF4) step_cpu();
            else assemble_demo();
        } else if (wParam == ID_EMIT) {
            emit_com();
        }
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        TextOut(hdc, 10, 42, "0000: MOV AX, 30   (B8 1E 00)", 29);
        TextOut(hdc, 10, 58, "0003: ADD AX, 12   (05 0C 00)", 29);
        TextOut(hdc, 10, 74, "0006: NOP          (90)", 23);
        TextOut(hdc, 10, 90, "0007: HLT          (F4)", 23);
        p = sprintf(buf, "Bytes: ");
        for (i = 0; i < g_len; i++) p += sprintf(buf + p, "%02X ", g_code[i]);
        TextOut(hdc, 10, 114, buf, lstrlen(buf));
        sprintf(buf, "CS:IP = 1000:%04X   AX = %u (0x%04X)%s",
                g_ip, g_ax, g_ax, g_code[g_ip] == 0xF4 ? "  [HALTED]" : "");
        TextOut(hdc, 10, 134, buf, lstrlen(buf));
        TextOut(hdc, 10, 156, g_msg, lstrlen(g_msg));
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
    g_hInst = hInst;
    assemble_demo();
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0; wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Asm16Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Asm16Class", "ASM16 Mini-Assembler Studio",
        WS_OVERLAPPEDWINDOW, 160, 180, 410, 220, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
