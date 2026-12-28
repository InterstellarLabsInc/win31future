#include <windows.h>
#include <conio.h>
#include <stdio.h>

/* FMTRACK92.EXE - Direct Hardware Yamaha OPL3 (0x388/0x389) FM Synth on Win 3.1! */
#define ID_ARP   950
#define ID_STOP  951
#define ID_NOTE0 960

static HINSTANCE g_hInst;
static HWND g_hWnd;
static int g_arp_step = -1;
static char g_status[64] = "Yamaha OPL3 (0x388/0x389) Ready";

static void opl_write(unsigned char reg, unsigned char val) {
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 35; i++) inp(0x388);
}

static void opl_init(void) {
    int r;
    for (r = 0; r < 245; r++) opl_write((unsigned char)r, 0);
    opl_write(0x20, 0x21); /* Modulator multiple=1 */
    opl_write(0x40, 0x10); /* Modulator level */
    opl_write(0x60, 0xF0); /* Modulator attack/decay */
    opl_write(0x80, 0x77); /* Modulator sustain/release */
    opl_write(0x23, 0x01); /* Carrier multiple=1 */
    opl_write(0x43, 0x00); /* Carrier max volume */
    opl_write(0x63, 0xF1); /* Carrier attack/decay */
    opl_write(0x83, 0x77); /* Carrier sustain/release */
    opl_write(0xC0, 0x04); /* Feedback + FM mode */
}

static void opl_note(int idx) {
    static unsigned int fnum[12] = { 344,365,387,410,435,461,488,517,547,580,615,651 };
    static const char *names[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
    unsigned int fn = fnum[idx % 12];
    opl_write(0xB0, 0x00);
    opl_write(0xA0, (unsigned char)(fn & 0xFF));
    opl_write(0xB0, (unsigned char)(0x20 | (4 << 2) | ((fn >> 8) & 3)));
    sprintf(g_status, "OPL3 Voice 0: %s4  (FNum=%u)", names[idx % 12], fn);
    InvalidateRect(g_hWnd, NULL, TRUE);
}

static void opl_off(void) {
    opl_write(0xB0, 0x00);
    lstrcpy(g_status, "OPL3 Voice 0: OFF");
    InvalidateRect(g_hWnd, NULL, TRUE);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    int i;
    static const char *knames[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
    static int arp[8] = { 0, 4, 7, 12, 7, 4, 9, 5 };
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        opl_init();
        for (i = 0; i < 12; i++) {
            CreateWindow("BUTTON", knames[i], WS_CHILD|WS_VISIBLE,
                8 + i * 28, 10, 26, 48, hWnd, (HMENU)(ID_NOTE0 + i), g_hInst, NULL);
        }
        CreateWindow("BUTTON", "Demo Arpeggio", WS_CHILD|WS_VISIBLE, 8,   66, 110, 24, hWnd, (HMENU)ID_ARP, g_hInst, NULL);
        CreateWindow("BUTTON", "Silence",       WS_CHILD|WS_VISIBLE, 126, 66, 80,  24, hWnd, (HMENU)ID_STOP, g_hInst, NULL);
        return 0;
    case WM_COMMAND:
        if (wParam >= ID_NOTE0 && wParam < ID_NOTE0 + 12) {
            g_arp_step = -1;
            KillTimer(hWnd, 1);
            opl_note((int)(wParam - ID_NOTE0));
        } else if (wParam == ID_ARP) {
            g_arp_step = 0;
            SetTimer(hWnd, 1, 180, NULL);
        } else if (wParam == ID_STOP) {
            g_arp_step = -1;
            KillTimer(hWnd, 1);
            opl_off();
        }
        return 0;
    case WM_TIMER:
        if (g_arp_step >= 0) {
            opl_note(arp[g_arp_step & 7]);
            g_arp_step++;
            if (g_arp_step >= 16) { g_arp_step = -1; KillTimer(hWnd, 1); opl_off(); }
        }
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        SetBkMode(hdc, TRANSPARENT);
        TextOut(hdc, 8, 98, g_status, lstrlen(g_status));
        TextOut(hdc, 8, 116, "Direct OUT 388h/389h Yamaha FM Registers", 40);
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        opl_off();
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
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "FmTrack92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("FmTrack92Class", "FMTRACK92 Direct OPL3 FM Synth",
        WS_OVERLAPPEDWINDOW, 40, 300, 360, 175, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
