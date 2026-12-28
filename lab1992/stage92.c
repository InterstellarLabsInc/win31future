#include <windows.h>
#include <conio.h>
#include <string.h>

/*
 * STAGE92.EXE - Interactive Keynote Deck for Windows 3.1 Future Edition
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - 8 styled 800x600x256 presentation slides
 *   - Horizontal wipe transition animation (WM_TIMER)
 *   - Keyboard navigation (Left/Right/Space/Enter/1-8/M/Esc)
 *   - Yamaha OPL3 (0x388/0x389) slide transition stings
 *   - One-click launch buttons for WEB92, GEMINI92, DOOM256, PORTVIEW,
 *     GITHUB92, CHAIN92, SYNTH92
 */

#define NUM_SLIDES    8
#define IDT_WIPE      1

#define ID_BTN_PREV   901
#define ID_BTN_NEXT   902
#define ID_BTN_MUTE   903
#define ID_LN_WEB     910
#define ID_LN_GEM     911
#define ID_LN_DOOM    912
#define ID_LN_PORT    913
#define ID_LN_GH      914
#define ID_LN_CHAIN   915
#define ID_LN_SYNTH   916

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HFONT     g_hFontHero;
static HFONT     g_hFontSub;
static HFONT     g_hFontBody;
static HFONT     g_hFontBadge;
static HFONT     g_hFontMono;

static int       g_slide = 0;
static int       g_prev_slide = 0;
static int       g_wipe_pct = 100;
static int       g_mute = 0;
static char      g_last_launch[64] = "";

typedef struct {
    const char *kicker;
    const char *title;
    const char *subtitle;
    const char *b1;
    const char *b2;
    const char *b3;
    const char *b4;
    const char *tag;
    COLORREF    accent;
    COLORREF    bg;
} SLIDE_INFO;

static const SLIDE_INFO g_slides[NUM_SLIDES] = {
    {
        "KEYNOTE // 1992 -> 2026",
        "Windows 3.1 Future Edition",
        "Genuine Microsoft C 6.0 / MASM 5.10A Win16 - Upgraded for Today",
        "Compiled natively into real 16-bit NE executables on DOSBox-X",
        "Zero emulators inside Windows: real TLS 1.3, X.509, and Ring-0 VxDs",
        "Full 800x600x256 S3/VESA graphics, OPL3 FM synthesis & AI tools",
        "Press Right / Space / 1-8 to navigate, or click any demo button below",
        "SLIDE 1/8  |  INTRO",
        RGB(0, 212, 198), RGB(14, 24, 42)
    },
    {
        "CRYPTOGRAPHY & SECURITY",
        "Native RFC 8446 TLS 1.3 Stack",
        "100% Pure ANSI C89 on 16-bit Medium Model (-AM)",
        "X25519 elliptic curve key exchange (RFC 7748) & HKDF-SHA256",
        "ChaCha20-Poly1305 AEAD encrypted record layer (0x1303)",
        "Real ASN.1/DER X.509 verifier with bundled CA root certificates",
        "Ed25519 signatures (RFC 8032) & FIPS 180-4 SHA-256 / SHA-384 / SHA-512",
        "SLIDE 2/8  |  TLS 1.3",
        RGB(64, 224, 148), RGB(12, 30, 36)
    },
    {
        "THE MODERN WEB ON WIN16",
        "Direct HTTPS Without Proxies",
        "NE2000 0x300 Polling TCP/IP + Native TLS 1.3 Client",
        "WEB92.EXE: HTML 2.0/basic CSS GDI browser with live AI Simplify",
        "GITHUB92.EXE: Browse repos, commits & download source right to C:\\",
        "CHAIN92.EXE: Live Bitcoin SPV block header & double-SHA-256 PoW check",
        "WIKI92, DESK92, FEED92, NEWS92, SQL92, SCAN92 & CLOUD92",
        "SLIDE 3/8  |  WEB & NET",
        RGB(88, 178, 255), RGB(14, 26, 48)
    },
    {
        "AI-NATIVE 1992 DESKTOP",
        "Gemini Over Native Win16 TLS",
        "Seamless Automation, DDE Serving & Self-Healing Apps",
        "GEMINI92.EXE: Direct HTTPS chat & code assistant in 256 colors",
        "GEMDDE.EXE: Global Ctrl+Alt+G hotkey & native WM_DDE / DDEML server",
        "AGENT92.EXE: Tool-calling desktop agent (MB_YESNO safety-gated)",
        "STORE92 + AUTOFIX: Dreamware app builder & self-healing Dr. Watson",
        "SLIDE 4/8  |  AI SUITE",
        RGB(204, 132, 255), RGB(26, 18, 44)
    },
    {
        "GRAPHICS, 3D & TYPOGRAPHY",
        "800x600x256 Power Showcase",
        "Custom S3FUT.DRV + Hardware-Accelerated Feel in Pure C89",
        "DOOM256.EXE: Textured 256-color raycaster w/ fog LUT & OPL3 SFX",
        "KART92.EXE & GL92.DLL: Mode-7 racer & reusable Z-buffer Gouraud DLL",
        "TTF92.EXE: Live GDI GetGlyphOutline(GGO_NATIVE) quadratic Bezier lab",
        "IMG92 (Floyd-Steinberg dithering), MAP92 (PNG world map), QR92 (RS)",
        "SLIDE 5/8  |  GRAPHICS",
        RGB(255, 176, 72), RGB(34, 22, 18)
    },
    {
        "KERNEL & SHELL ENGINEERING",
        "Ring-0 VxDs & Modern Windowing",
        "Classic Win 3.1 Architecture Extended Cleanly",
        "PORTMON.386 + PORTVIEW.EXE: Live Ring-0 I/O trap telemetry (INT 2Fh)",
        "SPOT92.EXE: Ctrl+Space Spotlight launcher (fuzzy EXE, =calc, ?ai)",
        "TILE92.EXE & EXPOSE92.EXE: BSP tiling WM & live StretchBlt Alt+Tab",
        "TASKBAR (4 virtual desktops), FLOW92, MD92, OLENET92 & CLIP92",
        "SLIDE 6/8  |  SHELL & VXD",
        RGB(255, 108, 128), RGB(34, 18, 28)
    },
    {
        "HARDWARE AUDIO & COMMS",
        "OPL3 Synthesis & Encrypted Comms",
        "Direct I/O Sound & Modern Remote Protocols",
        "SYNTH92 / FM92 / JUKE92: Yamaha OPL3 (0x388/0x389) live FM synthesis",
        "SSH92.EXE: Native Curve25519 + ChaCha20-Poly1305 VT100 terminal",
        "MAIL92.EXE: IMAPS (993) + SMTPS (465) 3-pane mail client",
        "IRCS92.EXE (TLS IRC) & IOT92.EXE (MQTT 3.1.1 over TLS smart home)",
        "SLIDE 7/8  |  AUDIO & COMMS",
        RGB(255, 224, 96), RGB(26, 26, 18)
    },
    {
        "LIVE INTERACTIVE LAUNCHER",
        "Try Everything Right Now!",
        "Click Any Button Below to Launch Live Inside Windows 3.1",
        "Every button calls WinExec() directly to C:\\WINDOWS\\*.EXE",
        "Try WEB92 for TLS 1.3 HTTPS or CHAIN92 for live Bitcoin PoW check",
        "Try DOOM256 for 256-color raycasting + OPL3 or GEMINI92 for AI",
        "Thank you for exploring Windows 3.1 Future Edition!",
        "SLIDE 8/8  |  LIVE DEMO",
        RGB(0, 232, 184), RGB(12, 28, 38)
    }
};

static void opl_write(int reg, int val) {
    int i;
    outp(0x388, reg);
    for (i = 0; i < 6; i++) inp(0x388);
    outp(0x389, val);
    for (i = 0; i < 35; i++) inp(0x388);
}

static void opl_sting(int idx) {
    static const int fnums[8] = { 0x16B, 0x181, 0x1B0, 0x1E6, 0x203, 0x241, 0x287, 0x2D6 };
    int f;
    if (g_mute) return;
    f = fnums[idx & 7];
    opl_write(0x20, 0x01);
    opl_write(0x40, 0x12);
    opl_write(0x60, 0xF4);
    opl_write(0x80, 0x77);
    opl_write(0x23, 0x01);
    opl_write(0x43, 0x00);
    opl_write(0x63, 0xF2);
    opl_write(0x83, 0x75);
    opl_write(0xA0, f & 0xFF);
    opl_write(0xB0, 0x20 | ((4 & 7) << 2) | ((f >> 8) & 3));
}

static void opl_off(void) {
    opl_write(0xB0, 0x00);
}

static void render_slide(HDC hdc, int idx, int w, int h) {
    const SLIDE_INFO *s;
    RECT r;
    HBRUSH br;
    HPEN pen;
    HPEN oldp;
    int y;

    s = &g_slides[idx];

    SetRect(&r, 0, 0, w, h);
    br = CreateSolidBrush(s->bg);
    FillRect(hdc, &r, br);
    DeleteObject(br);

    /* Decorative geometric accent bars */
    SetRect(&r, 0, 0, 12, h);
    br = CreateSolidBrush(s->accent);
    FillRect(hdc, &r, br);
    DeleteObject(br);

    SetRect(&r, 0, 0, w, 6);
    br = CreateSolidBrush(s->accent);
    FillRect(hdc, &r, br);
    DeleteObject(br);

    /* Subtle right-side decorative grid */
    pen = CreatePen(PS_SOLID, 1, RGB(44, 62, 86));
    oldp = (HPEN)SelectObject(hdc, pen);
    for (y = 80; y < h - 80; y += 44) {
        MoveTo(hdc, w - 180, y);
        LineTo(hdc, w - 24, y);
    }
    SelectObject(hdc, oldp);
    DeleteObject(pen);

    SetBkMode(hdc, TRANSPARENT);

    /* Kicker badge */
    SelectObject(hdc, g_hFontBadge);
    SetTextColor(hdc, s->accent);
    TextOut(hdc, 44, 42, s->kicker, lstrlen((LPSTR)s->kicker));

    /* Hero title */
    SelectObject(hdc, g_hFontHero);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, 44, 70, s->title, lstrlen((LPSTR)s->title));

    /* Subtitle */
    SelectObject(hdc, g_hFontSub);
    SetTextColor(hdc, RGB(196, 220, 240));
    TextOut(hdc, 44, 122, s->subtitle, lstrlen((LPSTR)s->subtitle));

    /* Divider rule */
    SetRect(&r, 44, 158, w - 44, 161);
    br = CreateSolidBrush(s->accent);
    FillRect(hdc, &r, br);
    DeleteObject(br);

    /* Bullets */
    SelectObject(hdc, g_hFontBody);
    y = 188;
    br = CreateSolidBrush(s->accent);
    SetRect(&r, 48, y + 6, 58, y + 16); FillRect(hdc, &r, br);
    SetTextColor(hdc, RGB(236, 242, 248));
    TextOut(hdc, 72, y, s->b1, lstrlen((LPSTR)s->b1)); y += 46;

    SetRect(&r, 48, y + 6, 58, y + 16); FillRect(hdc, &r, br);
    TextOut(hdc, 72, y, s->b2, lstrlen((LPSTR)s->b2)); y += 46;

    SetRect(&r, 48, y + 6, 58, y + 16); FillRect(hdc, &r, br);
    TextOut(hdc, 72, y, s->b3, lstrlen((LPSTR)s->b3)); y += 46;

    SetRect(&r, 48, y + 6, 58, y + 16); FillRect(hdc, &r, br);
    TextOut(hdc, 72, y, s->b4, lstrlen((LPSTR)s->b4));
    DeleteObject(br);

    /* Bottom metadata bar */
    SetRect(&r, 0, h - 78, w, h);
    br = CreateSolidBrush(RGB(10, 16, 26));
    FillRect(hdc, &r, br);
    DeleteObject(br);

    SelectObject(hdc, g_hFontMono);
    SetTextColor(hdc, s->accent);
    TextOut(hdc, 24, h - 24, s->tag, lstrlen((LPSTR)s->tag));
    if (g_last_launch[0]) {
        SetTextColor(hdc, RGB(196, 240, 200));
        TextOut(hdc, 240, h - 24, g_last_launch, lstrlen((LPSTR)g_last_launch));
    }
}

static void goto_slide(int next) {
    if (next < 0) next = 0;
    if (next >= NUM_SLIDES) next = NUM_SLIDES - 1;
    if (next == g_slide) return;
    g_prev_slide = g_slide;
    g_slide = next;
    g_wipe_pct = 0;
    opl_sting(g_slide);
    SetTimer(g_hWnd, IDT_WIPE, 28, NULL);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void launch_app(const char *exe) {
    char cmd[64];
    UINT rc;
    wsprintf(cmd, "C:\\WINDOWS\\%s", (LPSTR)exe);
    rc = WinExec((LPSTR)cmd, SW_SHOWNORMAL);
    if (rc >= 32) {
        wsprintf(g_last_launch, "Launched %s", (LPSTR)exe);
    } else {
        wsprintf(g_last_launch, "Failed %s (rc=%u)", (LPSTR)exe, rc);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    HDC hdcNew;
    HDC hdcOld;
    HBITMAP hBmpNew;
    HBITMAP hBmpOld;
    HBITMAP hOldN;
    HBITMAP hOldO;
    RECT rc;
    int split_x;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hFontHero = CreateFont(-36, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontSub = CreateFont(-18, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontBody = CreateFont(-18, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontBadge = CreateFont(-13, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        /* Persistent launcher bar above footer */
        CreateWindow("BUTTON", "< Prev",    WS_CHILD | WS_VISIBLE,  18, 466, 58, 26, hwnd, (HMENU)ID_BTN_PREV,  g_hInst, NULL);
        CreateWindow("BUTTON", "Next >",    WS_CHILD | WS_VISIBLE,  80, 466, 58, 26, hwnd, (HMENU)ID_BTN_NEXT,  g_hInst, NULL);
        CreateWindow("BUTTON", "Audio",     WS_CHILD | WS_VISIBLE, 142, 466, 52, 26, hwnd, (HMENU)ID_BTN_MUTE,  g_hInst, NULL);

        CreateWindow("BUTTON", "WEB92",     WS_CHILD | WS_VISIBLE, 210, 466, 68, 26, hwnd, (HMENU)ID_LN_WEB,    g_hInst, NULL);
        CreateWindow("BUTTON", "GEMINI92",  WS_CHILD | WS_VISIBLE, 282, 466, 80, 26, hwnd, (HMENU)ID_LN_GEM,    g_hInst, NULL);
        CreateWindow("BUTTON", "DOOM256",   WS_CHILD | WS_VISIBLE, 366, 466, 76, 26, hwnd, (HMENU)ID_LN_DOOM,   g_hInst, NULL);
        CreateWindow("BUTTON", "PORTVIEW",  WS_CHILD | WS_VISIBLE, 446, 466, 80, 26, hwnd, (HMENU)ID_LN_PORT,   g_hInst, NULL);
        CreateWindow("BUTTON", "GITHUB92",  WS_CHILD | WS_VISIBLE, 530, 466, 80, 26, hwnd, (HMENU)ID_LN_GH,     g_hInst, NULL);
        CreateWindow("BUTTON", "CHAIN92",   WS_CHILD | WS_VISIBLE, 614, 466, 72, 26, hwnd, (HMENU)ID_LN_CHAIN,  g_hInst, NULL);
        CreateWindow("BUTTON", "SYNTH92",   WS_CHILD | WS_VISIBLE, 690, 466, 72, 26, hwnd, (HMENU)ID_LN_SYNTH,  g_hInst, NULL);

        opl_sting(0);
        return 0L;

    case WM_TIMER:
        if (wParam == IDT_WIPE) {
            g_wipe_pct += 14;
            if (g_wipe_pct >= 100) {
                g_wipe_pct = 100;
                KillTimer(hwnd, IDT_WIPE);
                opl_off();
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0L;

    case WM_KEYDOWN:
        if (wParam == VK_RIGHT || wParam == VK_SPACE || wParam == VK_NEXT || wParam == VK_RETURN) {
            goto_slide(g_slide + 1);
        } else if (wParam == VK_LEFT || wParam == VK_PRIOR || wParam == VK_BACK) {
            goto_slide(g_slide - 1);
        } else if (wParam >= '1' && wParam <= '8') {
            goto_slide((int)(wParam - '1'));
        } else if (wParam == 'M') {
            g_mute = !g_mute;
            lstrcpy((LPSTR)g_last_launch, g_mute ? "OPL3 muted" : "OPL3 active");
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wParam == VK_ESCAPE) {
            PostMessage(hwnd, WM_CLOSE, 0, 0L);
        }
        return 0L;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_PREV:  goto_slide(g_slide - 1); break;
        case ID_BTN_NEXT:  goto_slide(g_slide + 1); break;
        case ID_BTN_MUTE:
            g_mute = !g_mute;
            lstrcpy((LPSTR)g_last_launch, g_mute ? "OPL3 muted" : "OPL3 active");
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case ID_LN_WEB:    launch_app("WEB92.EXE"); break;
        case ID_LN_GEM:    launch_app("GEMINI92.EXE"); break;
        case ID_LN_DOOM:   launch_app("DOOM256.EXE"); break;
        case ID_LN_PORT:   launch_app("PORTVIEW.EXE"); break;
        case ID_LN_GH:     launch_app("GITHUB92.EXE"); break;
        case ID_LN_CHAIN:  launch_app("CHAIN92.EXE"); break;
        case ID_LN_SYNTH:  launch_app("SYNTH92.EXE"); break;
        }
        SetFocus(hwnd);
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);

        if (g_wipe_pct < 100 && rc.right > 0 && rc.bottom > 0) {
            split_x = (int)(((long)rc.right * g_wipe_pct) / 100L);
            hdcNew = CreateCompatibleDC(hdc);
            hdcOld = CreateCompatibleDC(hdc);
            hBmpNew = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
            hBmpOld = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
            if (hBmpNew && hBmpOld) {
                hOldN = (HBITMAP)SelectObject(hdcNew, hBmpNew);
                hOldO = (HBITMAP)SelectObject(hdcOld, hBmpOld);
                render_slide(hdcNew, g_slide, rc.right, rc.bottom);
                render_slide(hdcOld, g_prev_slide, rc.right, rc.bottom);
                BitBlt(hdc, 0, 0, split_x, rc.bottom, hdcNew, 0, 0, SRCCOPY);
                BitBlt(hdc, split_x, 0, rc.right - split_x, rc.bottom, hdcOld, split_x, 0, SRCCOPY);
                SelectObject(hdcNew, hOldN);
                SelectObject(hdcOld, hOldO);
            } else {
                render_slide(hdc, g_slide, rc.right, rc.bottom);
            }
            if (hBmpNew) DeleteObject(hBmpNew);
            if (hBmpOld) DeleteObject(hBmpOld);
            DeleteDC(hdcNew);
            DeleteDC(hdcOld);
        } else {
            render_slide(hdc, g_slide, rc.right, rc.bottom);
        }

        EndPaint(hwnd, &ps);
        return 0L;

    case WM_DESTROY:
        KillTimer(hwnd, IDT_WIPE);
        opl_off();
        if (g_hFontHero) DeleteObject(g_hFontHero);
        if (g_hFontSub) DeleteObject(g_hFontSub);
        if (g_hFontBody) DeleteObject(g_hFontBody);
        if (g_hFontBadge) DeleteObject(g_hFontBadge);
        PostQuitMessage(0);
        return 0L;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hwnd;
    int sw;
    int sh;
    int w;
    int h;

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
    wc.hbrBackground = NULL;
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Stage92Class";
    if (!RegisterClass(&wc)) return 0;

    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    w = (sw >= 800) ? 788 : sw - 8;
    h = (sh >= 600) ? 560 : sh - 16;

    hwnd = CreateWindow("Stage92Class",
                        "STAGE92 - Windows 3.1 Future Edition Keynote",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        (sw - w) / 2, (sh - h) / 2, w, h,
                        NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
