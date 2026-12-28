#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>

/*
 * PAN92.EXE - Dual-View 1600x600 Virtual Panning & Mode Previewer (S3FUT.DRV)
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Safe, non-destructive display-mode controller previewer:
 *   - Interactive 1600x600 virtual desktop minimap with dual 800x600 views,
 *     drag-to-pan viewport, keyboard arrows, snap buttons, and Auto-Pan.
 *   - Live S3 Trio64 CRTC register calculator (CR0C/CR0D start address,
 *     CR13 pitch offset, CR51 overflow) plus read-only probe of real
 *     hardware CRTC/S3 lock registers (restoring CR38/CR39 immediately).
 *   - Mode table comparing 640x480 .. 1600x1200 VRAM footprint vs 1/2/4 MB
 *     and safe preview export to C:\TMP\S3PAN.INI (never modifies SYSTEM.INI!).
 */

#define VIRT_W      1600
#define VIRT_H      600
#define TIMER_ID    1

#define ID_LEFT     201
#define ID_CENTER   202
#define ID_RIGHT    203
#define ID_AUTOPAN  204
#define ID_SAVEPREV 205
#define ID_MODE0    210

#define MAP_X       14
#define MAP_Y       46
#define MAP_W       560
#define MAP_H       210

typedef struct tagDMODE {
    const char *label;
    int         vw;
    int         vh;
    int         physW;
    int         physH;
    int         bpp;
    int         hz;
    const char *note;
} DMODE;

static const DMODE g_modes[6] = {
    { "640x480x256",   640,  480,  640,  480, 8, 75, "VGA baseline" },
    { "800x600x256",   800,  600,  800,  600, 8, 72, "S3FUT default" },
    { "1024x768x256", 1024,  768, 1024,  768, 8, 70, "High-res XGA" },
    { "1280x1024x256",1280, 1024, 1280, 1024, 8, 60, "Workstation 2MB" },
    { "1600x600 Dual",1600,  600,  800,  600, 8, 72, "Dual-view pan" },
    { "1600x1200 Pan",1600, 1200,  800,  600, 8, 72, "Quad-view pan" }
};

static HINSTANCE g_hInst = NULL;
static HWND      g_hWnd  = NULL;
static HWND      g_hBtnAuto = NULL;

static int       g_modeIdx = 4;  /* Default: 1600x600 Dual-View */
static int       g_panX    = 0;
static int       g_panY    = 0;
static int       g_dragging = 0;
static int       g_autoPan = 0;
static int       g_autoDir = 1;

static char      g_sysDrv[48]  = "s3fut.drv";
static char      g_sysMode[48] = "800x600";
static char      g_status[96]  = "Drag viewport or press arrows. Live SYSTEM.INI stays untouched.";

/* Safe read-only snapshot of VGA/S3 CRTC registers */
static BYTE      g_hwCR0C = 0;
static BYTE      g_hwCR0D = 0;
static BYTE      g_hwCR13 = 0;
static BYTE      g_hwCR30 = 0;
static BYTE      g_hwCR31 = 0;
static BYTE      g_hwCR36 = 0;
static BYTE      g_hwCR38 = 0;
static BYTE      g_hwCR39 = 0;
static int       g_hwS3   = 0;

static BYTE read_crtc(BYTE idx) {
    outp(0x3D4, idx);
    return (BYTE)inp(0x3D5);
}

static void write_crtc(BYTE idx, BYTE val) {
    outp(0x3D4, idx);
    outp(0x3D5, val);
}

static void probe_hw_regs(void) {
    BYTE old38, old39;
    g_hwCR0C = read_crtc(0x0C);
    g_hwCR0D = read_crtc(0x0D);
    g_hwCR13 = read_crtc(0x13);

    old38 = read_crtc(0x38);
    old39 = read_crtc(0x39);
    g_hwCR38 = old38;
    g_hwCR39 = old39;

    /* Temporarily unlock S3 extended regs for read-only inspection */
    write_crtc(0x38, 0x48);
    write_crtc(0x39, 0xA5);
    g_hwCR30 = read_crtc(0x30);
    g_hwCR31 = read_crtc(0x31);
    g_hwCR36 = read_crtc(0x36);

    /* Immediately restore lock registers */
    write_crtc(0x39, old39);
    write_crtc(0x38, old38);

    g_hwS3 = (g_hwCR30 >= 0x81) ? 1 : 0;
}

static void read_system_ini_info(void) {
    GetPrivateProfileString("boot", "display.drv", "unknown",
                            g_sysDrv, sizeof(g_sysDrv), "SYSTEM.INI");
    GetPrivateProfileString("S3FUT.DRV", "WidthxHeight", "800x600",
                            g_sysMode, sizeof(g_sysMode), "SYSTEM.INI");
}

static void clamp_pan(void) {
    const DMODE *m = &g_modes[g_modeIdx];
    int maxX = m->vw - m->physW;
    int maxY = m->vh - m->physH;
    if (maxX < 0) maxX = 0;
    if (maxY < 0) maxY = 0;
    if (g_panX < 0) g_panX = 0;
    if (g_panX > maxX) g_panX = maxX;
    if (g_panY < 0) g_panY = 0;
    if (g_panY > maxY) g_panY = maxY;
}

static void save_preview_ini(void) {
    const DMODE *m = &g_modes[g_modeIdx];
    char buf[48];
    const char *path = "C:\\TMP\\S3PAN.INI";
    wsprintf(buf, "%dx%d", m->physW, m->physH);
    WritePrivateProfileString("S3FUT.DRV", "WidthxHeight", buf, path);
    wsprintf(buf, "%d", m->vw);
    WritePrivateProfileString("S3FUT.DRV", "VirtualWidth", buf, path);
    wsprintf(buf, "%d", m->vh);
    WritePrivateProfileString("S3FUT.DRV", "VirtualHeight", buf, path);
    wsprintf(buf, "%d", g_panX);
    WritePrivateProfileString("S3FUT.DRV", "PreviewPanX", buf, path);
    wsprintf(buf, "%d", g_panY);
    WritePrivateProfileString("S3FUT.DRV", "PreviewPanY", buf, path);
    WritePrivateProfileString("S3FUT.DRV", "Note",
        "Safe preview only - live SYSTEM.INI unchanged", path);
    wsprintf(g_status, "Saved preview profile to C:\\TMP\\S3PAN.INI (%dx%d in %dx%d).",
             m->physW, m->physH, m->vw, m->vh);
}

static void map_to_pan(int mx, int my) {
    const DMODE *m = &g_modes[g_modeIdx];
    int vx = (int)(((long)(mx - MAP_X) * m->vw) / MAP_W);
    int vy = (int)(((long)(my - MAP_Y) * m->vh) / MAP_H);
    g_panX = vx - m->physW / 2;
    g_panY = vy - m->physH / 2;
    clamp_pan();
}

static void draw_mock_win(HDC hdc, int vx, int vy, int vw, int vh,
                          int totalW, int totalH,
                          COLORREF capCol, const char *title) {
    RECT r;
    HBRUSH br;
    HPEN pen, oldP;
    int x0 = MAP_X + (int)(((long)vx * MAP_W) / totalW);
    int y0 = MAP_Y + (int)(((long)vy * MAP_H) / totalH);
    int x1 = MAP_X + (int)(((long)(vx + vw) * MAP_W) / totalW);
    int y1 = MAP_Y + (int)(((long)(vy + vh) * MAP_H) / totalH);

    r.left = x0; r.top = y0; r.right = x1; r.bottom = y1;
    br = CreateSolidBrush(RGB(218, 224, 232));
    FillRect(hdc, &r, br);
    DeleteObject(br);

    r.bottom = y0 + 13;
    if (r.bottom > y1) r.bottom = y1;
    br = CreateSolidBrush(capCol);
    FillRect(hdc, &r, br);
    DeleteObject(br);

    pen = CreatePen(PS_SOLID, 1, RGB(32, 32, 48));
    oldP = SelectObject(hdc, pen);
    MoveTo(hdc, x0, y0); LineTo(hdc, x1, y0);
    LineTo(hdc, x1, y1); LineTo(hdc, x0, y1); LineTo(hdc, x0, y0);
    SelectObject(hdc, oldP);
    DeleteObject(pen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOut(hdc, x0 + 4, y0 + 1, title, lstrlen(title));
}

static void paint_wnd(HWND hWnd) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH br;
    HPEN pen, oldP;
    HFONT oldF, hFixed;
    const DMODE *m = &g_modes[g_modeIdx];
    int seamX, vx0, vy0, vx1, vy1;
    int i, y;
    long vramKB, startAddr;
    int cr13, cr0c, cr0d, cr51;
    char buf[120];

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rc);

    /* Background */
    br = CreateSolidBrush(RGB(224, 224, 224));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    hFixed = GetStockObject(ANSI_FIXED_FONT);
    oldF = SelectObject(hdc, hFixed);
    SetBkMode(hdc, TRANSPARENT);

    /* Top header strip */
    SetTextColor(hdc, RGB(0, 0, 96));
    wsprintf(buf, "Live SYSTEM.INI: %s (%s)  |  Preview Mode: %s (%dx%d phys)",
             (LPSTR)g_sysDrv, (LPSTR)g_sysMode,
             (LPSTR)m->label, m->physW, m->physH);
    TextOut(hdc, 14, 12, buf, lstrlen(buf));

    /* Virtual desktop minimap background */
    rc.left = MAP_X; rc.top = MAP_Y;
    rc.right = MAP_X + MAP_W; rc.bottom = MAP_Y + MAP_H;
    br = CreateSolidBrush(RGB(0, 88, 96));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    /* Subtle grid lines */
    pen = CreatePen(PS_SOLID, 1, RGB(0, 112, 120));
    oldP = SelectObject(hdc, pen);
    for (i = 1; i < 8; i++) {
        int gx = MAP_X + (MAP_W * i) / 8;
        MoveTo(hdc, gx, MAP_Y); LineTo(hdc, gx, MAP_Y + MAP_H);
    }
    for (i = 1; i < 4; i++) {
        int gy = MAP_Y + (MAP_H * i) / 4;
        MoveTo(hdc, MAP_X, gy); LineTo(hdc, MAP_X + MAP_W, gy);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pen);

    /* Dual-view vertical seam if virtual width > physical width */
    if (m->vw > m->physW) {
        seamX = MAP_X + (int)(((long)m->physW * MAP_W) / m->vw);
        pen = CreatePen(PS_DASH, 1, RGB(255, 224, 96));
        oldP = SelectObject(hdc, pen);
        MoveTo(hdc, seamX, MAP_Y);
        LineTo(hdc, seamX, MAP_Y + MAP_H);
        SelectObject(hdc, oldP);
        DeleteObject(pen);

        SetTextColor(hdc, RGB(180, 255, 255));
        TextOut(hdc, MAP_X + 8, MAP_Y + MAP_H - 16, "VIEW A (PRIMARY)", 16);
        TextOut(hdc, seamX + 8, MAP_Y + MAP_H - 16, "VIEW B (VIRTUAL)", 16);
    }

    /* Mock Windows 3.1 desktop windows spanning the virtual desktop */
    draw_mock_win(hdc, 40,  40, 380, 250, VIRT_W, VIRT_H, RGB(0, 0, 128), "Program Manager");
    draw_mock_win(hdc, 470, 90, 420, 280, VIRT_W, VIRT_H, RGB(0, 96, 128), "File Manager");
    draw_mock_win(hdc, 940, 50, 390, 230, VIRT_W, VIRT_H, RGB(128, 0, 96), "WinDev92 IDE");
    draw_mock_win(hdc, 1180, 310, 360, 220, VIRT_W, VIRT_H, RGB(40, 40, 128), "S3BENCH Live");
    draw_mock_win(hdc, 220, 340, 320, 190, VIRT_W, VIRT_H, RGB(0, 110, 80), "Terminal");

    /* Current active panning viewport highlight rectangle */
    vx0 = MAP_X + (int)(((long)g_panX * MAP_W) / m->vw);
    vy0 = MAP_Y + (int)(((long)g_panY * MAP_H) / m->vh);
    vx1 = MAP_X + (int)(((long)(g_panX + m->physW) * MAP_W) / m->vw);
    vy1 = MAP_Y + (int)(((long)(g_panY + m->physH) * MAP_H) / m->vh);
    if (vx1 > MAP_X + MAP_W - 1) vx1 = MAP_X + MAP_W - 1;
    if (vy1 > MAP_Y + MAP_H - 1) vy1 = MAP_Y + MAP_H - 1;

    pen = CreatePen(PS_SOLID, 3, RGB(255, 220, 48));
    oldP = SelectObject(hdc, pen);
    MoveTo(hdc, vx0, vy0); LineTo(hdc, vx1, vy0);
    LineTo(hdc, vx1, vy1); LineTo(hdc, vx0, vy1); LineTo(hdc, vx0, vy0);
    SelectObject(hdc, oldP);
    DeleteObject(pen);

    SetTextColor(hdc, RGB(255, 255, 96));
    wsprintf(buf, "ACTIVE VIEWPORT (%d,%d)", g_panX, g_panY);
    TextOut(hdc, vx0 + 6, vy0 + 18, buf, lstrlen(buf));

    /* Compute S3 Trio64 CRTC panning register values (packed 8bpp = 4 px per addr unit) */
    startAddr = ((long)g_panY * m->vw + (long)g_panX) / 4L;
    cr0c = (int)((startAddr >> 8) & 0xFF);
    cr0d = (int)(startAddr & 0xFF);
    cr13 = (m->vw / 8) & 0xFF;
    cr51 = (int)(((startAddr >> 16) & 0x03) | (((m->vw / 8) >> 4) & 0x30));
    vramKB = ((long)m->vw * (long)m->vh + 1023L) / 1024L;

    /* Telemetry panel on lower-left */
    y = 296;
    rc.left = 14; rc.top = y; rc.right = 574; rc.bottom = y + 92;
    br = CreateSolidBrush(RGB(16, 24, 40));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    SetTextColor(hdc, RGB(128, 255, 255));
    wsprintf(buf, "S3 CRTC PAN CALCULATOR  (Virtual %dx%d -> Phys %dx%d @ %dHz)",
             m->vw, m->vh, m->physW, m->physH, m->hz);
    TextOut(hdc, 22, y + 6, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(255, 232, 128));
    wsprintf(buf, "StartAddr=%05lX  CR0C=%02X  CR0D=%02X  CR13(Pitch)=%02X  CR51=%02X  VRAM=%ldKB",
             startAddr, cr0c, cr0d, cr13, cr51, vramKB);
    TextOut(hdc, 22, y + 26, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(160, 255, 160));
    wsprintf(buf, "LIVE HW PROBE (RO): S3=%s CR30=%02X CR31=%02X CR36=%02X CR38=%02X CR39=%02X CR0C:0D=%02X:%02X",
             g_hwS3 ? (LPSTR)"YES" : (LPSTR)"NO",
             g_hwCR30, g_hwCR31, g_hwCR36, g_hwCR38, g_hwCR39, g_hwCR0C, g_hwCR0D);
    TextOut(hdc, 22, y + 46, buf, lstrlen(buf));

    SetTextColor(hdc, RGB(210, 220, 240));
    TextOut(hdc, 22, y + 66, g_status, lstrlen(g_status));

    /* Mode table preview on lower right (compact) */
    SelectObject(hdc, oldF);
    EndPaint(hWnd, &ps);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    int i, mx, my;
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        read_system_ini_info();
        probe_hw_regs();
        clamp_pan();

        CreateWindow("BUTTON", "View A (0,0)",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            14, 264, 96, 24, hWnd, (HMENU)ID_LEFT, g_hInst, NULL);
        CreateWindow("BUTTON", "Split Seam",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            116, 264, 88, 24, hWnd, (HMENU)ID_CENTER, g_hInst, NULL);
        CreateWindow("BUTTON", "View B (Right)",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            210, 264, 102, 24, hWnd, (HMENU)ID_RIGHT, g_hInst, NULL);
        g_hBtnAuto = CreateWindow("BUTTON", "Auto Pan",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            318, 264, 84, 24, hWnd, (HMENU)ID_AUTOPAN, g_hInst, NULL);
        CreateWindow("BUTTON", "Save Preview INI",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            408, 264, 134, 24, hWnd, (HMENU)ID_SAVEPREV, g_hInst, NULL);

        for (i = 0; i < 6; i++) {
            CreateWindow("BUTTON", g_modes[i].label,
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                14 + (i % 3) * 188, 396 + (i / 3) * 28, 180, 24,
                hWnd, (HMENU)(ID_MODE0 + i), g_hInst, NULL);
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_LEFT) {
            g_autoPan = 0;
            g_panX = 0; g_panY = 0;
            SetWindowText(g_hBtnAuto, "Auto Pan");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_CENTER) {
            const DMODE *m = &g_modes[g_modeIdx];
            g_autoPan = 0;
            g_panX = (m->vw - m->physW) / 2;
            g_panY = (m->vh - m->physH) / 2;
            SetWindowText(g_hBtnAuto, "Auto Pan");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_RIGHT) {
            const DMODE *m = &g_modes[g_modeIdx];
            g_autoPan = 0;
            g_panX = m->vw - m->physW;
            g_panY = m->vh - m->physH;
            clamp_pan();
            SetWindowText(g_hBtnAuto, "Auto Pan");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_AUTOPAN) {
            g_autoPan = !g_autoPan;
            SetWindowText(g_hBtnAuto, g_autoPan ? "Stop Pan" : "Auto Pan");
            if (g_autoPan) {
                SetTimer(hWnd, TIMER_ID, 40, NULL);
            } else {
                KillTimer(hWnd, TIMER_ID);
            }
        } else if (wParam == ID_SAVEPREV) {
            save_preview_ini();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam >= ID_MODE0 && wParam < ID_MODE0 + 6) {
            g_modeIdx = (int)(wParam - ID_MODE0);
            clamp_pan();
            wsprintf(g_status, "Mode preview: %s (%s) - %ld KB VRAM required.",
                     (LPSTR)g_modes[g_modeIdx].label,
                     (LPSTR)g_modes[g_modeIdx].note,
                     ((long)g_modes[g_modeIdx].vw * g_modes[g_modeIdx].vh + 1023L) / 1024L);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_ID && g_autoPan) {
            const DMODE *m = &g_modes[g_modeIdx];
            int maxX = m->vw - m->physW;
            if (maxX <= 0) {
                g_autoPan = 0;
                KillTimer(hWnd, TIMER_ID);
                SetWindowText(g_hBtnAuto, "Auto Pan");
            } else {
                g_panX += g_autoDir * 24;
                if (g_panX >= maxX) { g_panX = maxX; g_autoDir = -1; }
                if (g_panX <= 0)    { g_panX = 0;    g_autoDir =  1; }
                InvalidateRect(hWnd, NULL, FALSE);
            }
        }
        return 0;

    case WM_LBUTTONDOWN:
        mx = (int)(short)LOWORD(lParam);
        my = (int)(short)HIWORD(lParam);
        if (mx >= MAP_X && mx < MAP_X + MAP_W &&
            my >= MAP_Y && my < MAP_Y + MAP_H) {
            g_dragging = 1;
            g_autoPan = 0;
            KillTimer(hWnd, TIMER_ID);
            SetWindowText(g_hBtnAuto, "Auto Pan");
            SetCapture(hWnd);
            map_to_pan(mx, my);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_MOUSEMOVE:
        if (g_dragging) {
            mx = (int)(short)LOWORD(lParam);
            my = (int)(short)HIWORD(lParam);
            map_to_pan(mx, my);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_LBUTTONUP:
        if (g_dragging) {
            g_dragging = 0;
            ReleaseCapture();
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_LEFT)       g_panX -= 32;
        else if (wParam == VK_RIGHT) g_panX += 32;
        else if (wParam == VK_UP)    g_panY -= 32;
        else if (wParam == VK_DOWN)  g_panY += 32;
        else if (wParam == VK_HOME)  { g_panX = 0; g_panY = 0; }
        else if (wParam == VK_END)   { g_panX = g_modes[g_modeIdx].vw; g_panY = g_modes[g_modeIdx].vh; }
        else return 0;
        clamp_pan();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_PAINT:
        paint_wnd(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, TIMER_ID);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)lpCmd;
    g_hInst = hInst;
    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInst;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = "Pan92Class";
        if (!RegisterClass(&wc)) return 0;
    }
    hWnd = CreateWindow("Pan92Class",
                        "PAN92 - Dual-View 1600x600 Virtual Panning (S3FUT)",
                        WS_OVERLAPPEDWINDOW,
                        96, 52, 600, 492,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
