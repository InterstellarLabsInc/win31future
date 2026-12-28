#include <windows.h>
#include <string.h>

/*
 * TTF92.EXE - Live TrueType Bezier Glyph Inspector for Windows 3.1
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Calls real GDI.EXE GetGlyphOutline(..., GGO_NATIVE, ...) on
 * Arial, Times New Roman, and Courier New. Renders quadratic Bezier
 * outlines, on-curve/off-curve control points, tangent hulls, and
 * hinting metric grid at 800x600x256.
 */

#define ID_BTN_ARIAL   301
#define ID_BTN_TIMES   302
#define ID_BTN_COUR    303
#define ID_BTN_PREV    304
#define ID_BTN_NEXT    305
#define ID_BTN_GRID    306
#define ID_BTN_PTS     307
#define ID_BTN_HULL    308
#define ID_BTN_BOLD    309
#define ID_EDIT_CH     310

#define GLYPH_EM       256
#define BUF_MAX        32768UL

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEditCh;
static HFONT     g_hFontUI;
static HFONT     g_hFontMono;

static char      g_face[32] = "Arial";
static UINT      g_ch = 'g';
static int       g_bold = 0;
static int       g_show_grid = 1;
static int       g_show_pts = 1;
static int       g_show_hull = 1;

static HGLOBAL      g_hBuf;
static DWORD        g_bufLen = 0;
static GLYPHMETRICS g_gm;
static TEXTMETRIC   g_tm;
static ABC          g_abc;
static int          g_has_abc = 0;
static int          g_nContours = 0;
static int          g_nLines = 0;
static int          g_nSplines = 0;
static int          g_nOnPts = 0;
static int          g_nOffPts = 0;
static int          g_err = 0;

static long fx_to_256(FIXED f) {
    return (long)f.value * 256L + (long)(f.fract >> 8);
}

static void inspect_glyph(void) {
    HDC hdc;
    HFONT hFont;
    HFONT hOld;
    MAT2 m;
    DWORD need;
    BYTE FAR *p;
    DWORD off;

    g_nContours = 0;
    g_nLines = 0;
    g_nSplines = 0;
    g_nOnPts = 0;
    g_nOffPts = 0;
    g_bufLen = 0;
    g_err = 0;
    g_has_abc = 0;

    m.eM11.value = 1; m.eM11.fract = 0;
    m.eM12.value = 0; m.eM12.fract = 0;
    m.eM21.value = 0; m.eM21.fract = 0;
    m.eM22.value = 1; m.eM22.fract = 0;

    hdc = GetDC(g_hWnd);
    hFont = CreateFont(-GLYPH_EM, 0, 0, 0, g_bold ? FW_BOLD : FW_NORMAL, 0, 0, 0,
                       ANSI_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, g_face);
    hOld = (HFONT)SelectObject(hdc, hFont);
    GetTextMetrics(hdc, &g_tm);
    g_has_abc = GetCharABCWidths(hdc, g_ch, g_ch, &g_abc) ? 1 : 0;

    need = GetGlyphOutline(hdc, g_ch, GGO_NATIVE, &g_gm, 0L, NULL, &m);
    if (need == (DWORD)-1L || need == 0L || need > BUF_MAX) {
        g_err = (need == (DWORD)-1L) ? 1 : 2;
        SelectObject(hdc, hOld);
        DeleteObject(hFont);
        ReleaseDC(g_hWnd, hdc);
        InvalidateRect(g_hWnd, NULL, TRUE);
        return;
    }

    p = (BYTE FAR *)GlobalLock(g_hBuf);
    if (p) {
        DWORD got;
        got = GetGlyphOutline(hdc, g_ch, GGO_NATIVE, &g_gm, need, p, &m);
        if (got != (DWORD)-1L) {
            g_bufLen = got;
            off = 0;
            while (off + sizeof(TTPOLYGONHEADER) <= g_bufLen) {
                TTPOLYGONHEADER FAR *hdr;
                DWORD c_end;
                DWORD coff;

                hdr = (TTPOLYGONHEADER FAR *)(p + off);
                if (hdr->cb == 0 || off + hdr->cb > g_bufLen) break;
                g_nContours++;
                g_nOnPts++;
                c_end = off + hdr->cb;
                coff = off + sizeof(TTPOLYGONHEADER);
                while (coff + sizeof(TTPOLYCURVE) - sizeof(POINTFX) <= c_end) {
                    TTPOLYCURVE FAR *pc;
                    DWORD step;

                    pc = (TTPOLYCURVE FAR *)(p + coff);
                    if (pc->wType == TT_PRIM_LINE) {
                        g_nLines += (int)pc->cpfx;
                        g_nOnPts += (int)pc->cpfx;
                    } else if (pc->wType == TT_PRIM_QSPLINE) {
                        if (pc->cpfx >= 2) {
                            g_nSplines += (int)(pc->cpfx - 1);
                            g_nOffPts += (int)(pc->cpfx - 1);
                            g_nOnPts += 1;
                        }
                    }
                    step = (DWORD)(sizeof(UINT) * 2 + (DWORD)pc->cpfx * sizeof(POINTFX));
                    if (step == 0) break;
                    coff += step;
                }
                off += hdr->cb;
            }
        } else {
            g_err = 1;
        }
        GlobalUnlock(g_hBuf);
    }

    SelectObject(hdc, hOld);
    DeleteObject(hFont);
    ReleaseDC(g_hWnd, hdc);
    InvalidateRect(g_hWnd, NULL, TRUE);
}

static void draw_quad_bezier(HDC hdc, int ox, int oy, long scale_num, long scale_den,
                             long x0, long y0, long x1, long y1, long x2, long y2) {
    int i;
    int steps;
    int px;
    int py;

    steps = 12;
    px = ox + (int)((x0 * scale_num) / (scale_den * 256L));
    py = oy - (int)((y0 * scale_num) / (scale_den * 256L));
    MoveTo(hdc, px, py);
    for (i = 1; i <= steps; i++) {
        long t;
        long u;
        long bx;
        long by;

        t = ((long)i * 256L) / steps;
        u = 256L - t;
        bx = ((u * u / 256L) * x0 + 2L * u * t / 256L * x1 + (t * t / 256L) * x2) / 256L;
        by = ((u * u / 256L) * y0 + 2L * u * t / 256L * y1 + (t * t / 256L) * y2) / 256L;
        px = ox + (int)((bx * scale_num) / (scale_den * 256L));
        py = oy - (int)((by * scale_num) / (scale_den * 256L));
        LineTo(hdc, px, py);
    }
}

static void to_scr(int ox, int oy, long snum, long sden, long fx, long fy, int *sx, int *sy) {
    *sx = ox + (int)((fx * snum) / (sden * 256L));
    *sy = oy - (int)((fy * snum) / (sden * 256L));
}

static void draw_glyph_canvas(HDC hdc, int cx, int cy, int cw, int ch) {
    RECT r;
    HBRUSH br;
    HPEN penGrid, penAxis, penHull, penOutline, oldp;
    HBRUSH brOn, brOff;
    BYTE FAR *p;
    DWORD off;
    int ox;
    int oy;
    long snum;
    long sden;
    int gx, gy;

    SetRect(&r, cx, cy, cx + cw, cy + ch);
    br = CreateSolidBrush(RGB(18, 28, 42));
    FillRect(hdc, &r, br);
    DeleteObject(br);

    snum = 16L;
    sden = 10L;
    ox = cx + cw / 2 - (int)(((long)g_gm.gmCellIncX * snum) / (sden * 2));
    oy = cy + (ch * 72) / 100;

    if (g_show_grid) {
        penGrid = CreatePen(PS_DOT, 1, RGB(36, 54, 74));
        oldp = (HPEN)SelectObject(hdc, penGrid);
        for (gx = ox % 24; gx < cw; gx += 24) {
            MoveTo(hdc, cx + gx, cy);
            LineTo(hdc, cx + gx, cy + ch);
        }
        for (gy = oy % 24; gy < ch; gy += 24) {
            MoveTo(hdc, cx, cy + gy);
            LineTo(hdc, cx + cw, cy + gy);
        }
        SelectObject(hdc, oldp);
        DeleteObject(penGrid);

        /* Baseline + Ascender + Descender + Advance X */
        penAxis = CreatePen(PS_SOLID, 1, RGB(64, 132, 168));
        oldp = (HPEN)SelectObject(hdc, penAxis);
        MoveTo(hdc, cx, oy);
        LineTo(hdc, cx + cw, oy);
        MoveTo(hdc, ox, cy);
        LineTo(hdc, ox, cy + ch);
        gx = ox + (int)(((long)g_gm.gmCellIncX * snum) / sden);
        MoveTo(hdc, gx, cy);
        LineTo(hdc, gx, cy + ch);
        SelectObject(hdc, oldp);
        DeleteObject(penAxis);

        penGrid = CreatePen(PS_DASH, 1, RGB(96, 112, 132));
        oldp = (HPEN)SelectObject(hdc, penGrid);
        gy = oy - (int)(((long)g_tm.tmAscent * snum) / sden);
        if (gy > cy && gy < cy + ch) { MoveTo(hdc, cx, gy); LineTo(hdc, cx + cw, gy); }
        gy = oy + (int)(((long)g_tm.tmDescent * snum) / sden);
        if (gy > cy && gy < cy + ch) { MoveTo(hdc, cx, gy); LineTo(hdc, cx + cw, gy); }
        SelectObject(hdc, oldp);
        DeleteObject(penGrid);
    }

    if (g_err || g_bufLen == 0) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 196, 96));
        TextOut(hdc, cx + 28, cy + 40,
                g_err == 1 ? "GetGlyphOutline returned GDI_ERROR (non-TrueType font?)" : "No outline contours for this glyph.",
                g_err == 1 ? 55 : 35);
        return;
    }

    p = (BYTE FAR *)GlobalLock(g_hBuf);
    if (!p) return;

    penHull = CreatePen(PS_SOLID, 1, RGB(144, 72, 92));
    penOutline = CreatePen(PS_SOLID, 2, RGB(88, 240, 212));
    brOn = CreateSolidBrush(RGB(0, 224, 168));
    brOff = CreateSolidBrush(RGB(255, 112, 96));

    off = 0;
    while (off + sizeof(TTPOLYGONHEADER) <= g_bufLen) {
        TTPOLYGONHEADER FAR *hdr;
        DWORD c_end;
        DWORD coff;
        long sx, sy, cx0, cy0;
        int px0, py0, px1, py1, px2, py2;

        hdr = (TTPOLYGONHEADER FAR *)(p + off);
        if (hdr->cb == 0 || off + hdr->cb > g_bufLen) break;
        sx = fx_to_256(hdr->pfxStart.x);
        sy = fx_to_256(hdr->pfxStart.y);
        cx0 = sx;
        cy0 = sy;
        c_end = off + hdr->cb;
        coff = off + sizeof(TTPOLYGONHEADER);

        while (coff + sizeof(UINT) * 2 <= c_end) {
            TTPOLYCURVE FAR *pc;
            UINT k;

            pc = (TTPOLYCURVE FAR *)(p + coff);
            if (pc->wType == TT_PRIM_LINE) {
                oldp = (HPEN)SelectObject(hdc, penOutline);
                to_scr(ox, oy, snum, sden, cx0, cy0, &px0, &py0);
                MoveTo(hdc, px0, py0);
                for (k = 0; k < pc->cpfx; k++) {
                    long nx, ny;
                    nx = fx_to_256(pc->apfx[k].x);
                    ny = fx_to_256(pc->apfx[k].y);
                    to_scr(ox, oy, snum, sden, nx, ny, &px1, &py1);
                    LineTo(hdc, px1, py1);
                    if (g_show_pts) {
                        SelectObject(hdc, brOn);
                        Rectangle(hdc, px1 - 3, py1 - 3, px1 + 3, py1 + 3);
                    }
                    cx0 = nx;
                    cy0 = ny;
                }
                SelectObject(hdc, oldp);
            } else if (pc->wType == TT_PRIM_QSPLINE) {
                for (k = 0; k + 1 < pc->cpfx; k++) {
                    long ax, ay, bx, by;
                    ax = fx_to_256(pc->apfx[k].x);
                    ay = fx_to_256(pc->apfx[k].y);
                    if (k + 2 == pc->cpfx) {
                        bx = fx_to_256(pc->apfx[k + 1].x);
                        by = fx_to_256(pc->apfx[k + 1].y);
                    } else {
                        bx = (ax + fx_to_256(pc->apfx[k + 1].x)) / 2L;
                        by = (ay + fx_to_256(pc->apfx[k + 1].y)) / 2L;
                    }
                    if (g_show_hull) {
                        oldp = (HPEN)SelectObject(hdc, penHull);
                        to_scr(ox, oy, snum, sden, cx0, cy0, &px0, &py0);
                        to_scr(ox, oy, snum, sden, ax, ay, &px1, &py1);
                        to_scr(ox, oy, snum, sden, bx, by, &px2, &py2);
                        MoveTo(hdc, px0, py0);
                        LineTo(hdc, px1, py1);
                        LineTo(hdc, px2, py2);
                        SelectObject(hdc, oldp);
                    }
                    oldp = (HPEN)SelectObject(hdc, penOutline);
                    draw_quad_bezier(hdc, ox, oy, snum, sden, cx0, cy0, ax, ay, bx, by);
                    SelectObject(hdc, oldp);
                    if (g_show_pts) {
                        to_scr(ox, oy, snum, sden, ax, ay, &px1, &py1);
                        to_scr(ox, oy, snum, sden, bx, by, &px2, &py2);
                        SelectObject(hdc, brOff);
                        Ellipse(hdc, px1 - 3, py1 - 3, px1 + 3, py1 + 3);
                        SelectObject(hdc, brOn);
                        Rectangle(hdc, px2 - 3, py2 - 3, px2 + 3, py2 + 3);
                    }
                    cx0 = bx;
                    cy0 = by;
                }
            }
            coff += (DWORD)(sizeof(UINT) * 2 + (DWORD)pc->cpfx * sizeof(POINTFX));
        }

        /* Close contour back to pfxStart */
        oldp = (HPEN)SelectObject(hdc, penOutline);
        to_scr(ox, oy, snum, sden, cx0, cy0, &px0, &py0);
        to_scr(ox, oy, snum, sden, sx, sy, &px1, &py1);
        MoveTo(hdc, px0, py0);
        LineTo(hdc, px1, py1);
        SelectObject(hdc, oldp);
        if (g_show_pts) {
            SelectObject(hdc, brOn);
            Rectangle(hdc, px1 - 3, py1 - 3, px1 + 3, py1 + 3);
        }

        off += hdr->cb;
    }

    DeleteObject(penHull);
    DeleteObject(penOutline);
    DeleteObject(brOn);
    DeleteObject(brOff);
    GlobalUnlock(g_hBuf);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HBRUSH br;
    char line[80];
    char chbuf[4];
    int y;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hBuf = GlobalAlloc(GMEM_MOVEABLE, BUF_MAX);
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        CreateWindow("BUTTON", "Arial",       WS_CHILD | WS_VISIBLE,   8, 8, 56, 24, hwnd, (HMENU)ID_BTN_ARIAL, g_hInst, NULL);
        CreateWindow("BUTTON", "Times New",   WS_CHILD | WS_VISIBLE,  68, 8, 80, 24, hwnd, (HMENU)ID_BTN_TIMES, g_hInst, NULL);
        CreateWindow("BUTTON", "Courier New", WS_CHILD | WS_VISIBLE, 152, 8, 88, 24, hwnd, (HMENU)ID_BTN_COUR,  g_hInst, NULL);
        CreateWindow("BUTTON", "Bold",        WS_CHILD | WS_VISIBLE, 244, 8, 46, 24, hwnd, (HMENU)ID_BTN_BOLD,  g_hInst, NULL);

        CreateWindow("BUTTON", "<", WS_CHILD | WS_VISIBLE, 302, 8, 26, 24, hwnd, (HMENU)ID_BTN_PREV, g_hInst, NULL);
        g_hEditCh = CreateWindow("EDIT", "g", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_CENTER,
                                 332, 8, 30, 24, hwnd, (HMENU)ID_EDIT_CH, g_hInst, NULL);
        CreateWindow("BUTTON", ">", WS_CHILD | WS_VISIBLE, 366, 8, 26, 24, hwnd, (HMENU)ID_BTN_NEXT, g_hInst, NULL);

        CreateWindow("BUTTON", "Grid", WS_CHILD | WS_VISIBLE, 408, 8, 48, 24, hwnd, (HMENU)ID_BTN_GRID, g_hInst, NULL);
        CreateWindow("BUTTON", "Pts",  WS_CHILD | WS_VISIBLE, 460, 8, 44, 24, hwnd, (HMENU)ID_BTN_PTS,  g_hInst, NULL);
        CreateWindow("BUTTON", "Hull", WS_CHILD | WS_VISIBLE, 508, 8, 46, 24, hwnd, (HMENU)ID_BTN_HULL, g_hInst, NULL);

        inspect_glyph();
        return 0L;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_ARIAL: lstrcpy((LPSTR)g_face, "Arial"); inspect_glyph(); break;
        case ID_BTN_TIMES: lstrcpy((LPSTR)g_face, "Times New Roman"); inspect_glyph(); break;
        case ID_BTN_COUR:  lstrcpy((LPSTR)g_face, "Courier New"); inspect_glyph(); break;
        case ID_BTN_BOLD:  g_bold = !g_bold; inspect_glyph(); break;
        case ID_BTN_GRID:  g_show_grid = !g_show_grid; InvalidateRect(hwnd, NULL, FALSE); break;
        case ID_BTN_PTS:   g_show_pts = !g_show_pts; InvalidateRect(hwnd, NULL, FALSE); break;
        case ID_BTN_HULL:  g_show_hull = !g_show_hull; InvalidateRect(hwnd, NULL, FALSE); break;
        case ID_BTN_PREV:
            if (g_ch > 33) g_ch--;
            chbuf[0] = (char)g_ch; chbuf[1] = '\0';
            SetWindowText(g_hEditCh, chbuf);
            inspect_glyph();
            break;
        case ID_BTN_NEXT:
            if (g_ch < 126) g_ch++;
            chbuf[0] = (char)g_ch; chbuf[1] = '\0';
            SetWindowText(g_hEditCh, chbuf);
            inspect_glyph();
            break;
        case ID_EDIT_CH:
            if (HIWORD(lParam) == EN_CHANGE) {
                GetWindowText(g_hEditCh, chbuf, sizeof(chbuf));
                if (chbuf[0] >= 33 && chbuf[0] <= 126) {
                    g_ch = (UINT)(unsigned char)chbuf[0];
                    inspect_glyph();
                }
            }
            break;
        }
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);

        br = CreateSolidBrush(RGB(214, 222, 230));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        draw_glyph_canvas(hdc, 10, 42, rc.right - 224, rc.bottom - 52);

        /* Right metrics readout panel */
        SetBkMode(hdc, TRANSPARENT);
        SelectObject(hdc, g_hFontMono);
        SetTextColor(hdc, RGB(18, 32, 48));
        y = 46;
        wsprintf(line, "Font: %s", (LPSTR)g_face);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 18;
        wsprintf(line, "Glyph: '%c' (0x%02X)", (char)g_ch, g_ch);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 18;
        wsprintf(line, "Style: %s", (LPSTR)(g_bold ? "Bold" : "Regular"));
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 22;

        wsprintf(line, "Box: %u x %u", g_gm.gmBlackBoxX, g_gm.gmBlackBoxY);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 18;
        wsprintf(line, "Orig: %d, %d", g_gm.gmptGlyphOrigin.x, g_gm.gmptGlyphOrigin.y);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 18;
        wsprintf(line, "AdvX: %d", g_gm.gmCellIncX);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 18;
        if (g_has_abc) {
            wsprintf(line, "ABC: %d/%u/%d", g_abc.abcA, g_abc.abcB, g_abc.abcC);
            TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 22;
        }
        wsprintf(line, "Contours: %d", g_nContours);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 18;
        wsprintf(line, "Lines:    %d", g_nLines);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 18;
        wsprintf(line, "QSplines: %d", g_nSplines);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 18;
        wsprintf(line, "On-curve: %d", g_nOnPts);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 18;
        wsprintf(line, "Off-curv: %d", g_nOffPts);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 24;

        wsprintf(line, "GGO_NATIVE: %lu B", g_bufLen);
        TextOut(hdc, rc.right - 204, y, line, lstrlen((LPSTR)line)); y += 28;

        SetTextColor(hdc, RGB(0, 132, 96));
        TextOut(hdc, rc.right - 204, y, "[sq] On-curve pt", 16); y += 18;
        SetTextColor(hdc, RGB(192, 48, 48));
        TextOut(hdc, rc.right - 204, y, "(o)  Off-curve ctrl", 19); y += 18;
        SetTextColor(hdc, RGB(32, 84, 128));
        TextOut(hdc, rc.right - 204, y, "---  Hinting grid", 17);

        EndPaint(hwnd, &ps);
        return 0L;

    case WM_DESTROY:
        if (g_hBuf) GlobalFree(g_hBuf);
        if (g_hFontUI) DeleteObject(g_hFontUI);
        PostQuitMessage(0);
        return 0L;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hwnd;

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
    wc.lpszClassName = "Ttf92Class";
    if (!RegisterClass(&wc)) return 0;

    hwnd = CreateWindow("Ttf92Class",
                        "TTF92 - Live TrueType Bezier Glyph Inspector",
                        WS_OVERLAPPEDWINDOW,
                        16, 16, 760, 520, NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
