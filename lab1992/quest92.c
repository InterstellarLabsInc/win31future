#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * QUEST92.EXE - Sierra-style 256-color AI Adventure Engine
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Renders a 320x160 vector scene from compact draw commands:
 *   PAL idx,r,g,b
 *   CLEAR c
 *   RECT x1,y1,x2,y2,c
 *   BOX x1,y1,x2,y2,c
 *   ELLIPSE x1,y1,x2,y2,c
 *   POLY c,x1,y1,x2,y2,...
 *   LINE x1,y1,x2,y2,c
 *   TEXT x,y,c,message
 *   ITEM name
 *   SAY narration
 *
 * Comes with 4 handcrafted opening rooms AND calls Gemini over direct TLS 1.3
 * to generate fresh adventure scenes + narration live!
 */

#define SCENE_W       320
#define SCENE_H       160
#define MAX_CMD_BUF   4096UL
#define MAX_INV       10
#define MAX_LOG       4096UL

#define ID_CMD        201
#define ID_BTN_SEND   202
#define ID_BTN_AI     203
#define ID_BTN_NEXT   204
#define ID_BTN_LOOK   205
#define ID_BTN_KEY    206
#define ID_LOG        207
#define ID_INV        208

#define ID_DLG_EDIT   701
#define ID_DLG_OK     702
#define ID_DLG_CLR    703
#define ID_DLG_CANCEL 704

#define GEM_HOST      "generativelanguage.googleapis.com"
#define GEM_PORT      443
#define GEM_PATH      "/v1beta/models/gemini-3.8-flash:generateContent"
#define GEM_MAX_KEY   160
#define GEM_RAW_CAP   24576UL
#define GEM_BODY_CAP  16384UL
#define GEM_DISP_CAP  16384UL
#define GEM_REQ_CAP   4096UL

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hCmd;
static HWND      g_hLog;
static HWND      g_hInv;
static HWND      g_hKeyDlg;
static HWND      g_hKeyEdit;
static HFONT     g_hFontUI;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;
static HGLOBAL   g_hScene;

static COLORREF  g_pal[16];
static char      g_api_key[GEM_MAX_KEY];
static char      g_near_chunk[768];
static char      g_status[144];
static char      g_key_badge[32];
static char      g_inv[MAX_INV][24];
static int       g_inv_count = 0;
static int       g_room_idx = 0;
static char      g_room_title[48];

static const char *g_rooms[4] = {
    /* Room 0: Moonlit 1992 Computer Lab */
    "PAL 0,10,14,38\n"
    "PAL 1,28,36,78\n"
    "PAL 2,64,74,116\n"
    "PAL 3,190,196,210\n"
    "PAL 4,240,244,180\n"
    "PAL 5,0,180,220\n"
    "PAL 6,0,220,120\n"
    "PAL 7,120,76,40\n"
    "PAL 8,160,108,60\n"
    "PAL 9,255,140,40\n"
    "PAL 10,40,46,62\n"
    "PAL 11,16,96,64\n"
    "CLEAR 0\n"
    "RECT 0,0,320,104,1\n"
    "RECT 0,104,320,160,7\n"
    "POLY 2,0,104,320,104,290,160,30,160\n"
    "RECT 210,14,292,78,0\n"
    "BOX 209,13,293,79,3\n"
    "ELLIPSE 246,24,274,52,4\n"
    "LINE 251,14,251,78,3\n"
    "LINE 210,46,292,46,3\n"
    "RECT 38,80,174,126,8\n"
    "RECT 42,126,52,146,7\n"
    "RECT 160,126,170,146,7\n"
    "RECT 64,46,126,88,3\n"
    "RECT 70,52,120,82,0\n"
    "LINE 75,60,108,60,6\n"
    "LINE 75,66,98,66,5\n"
    "LINE 75,72,114,72,6\n"
    "RECT 58,90,132,100,3\n"
    "RECT 142,84,162,98,5\n"
    "RECT 148,86,158,91,3\n"
    "RECT 14,18,52,96,10\n"
    "BOX 14,18,52,96,3\n"
    "ELLIPSE 44,56,48,60,9\n"
    "TEXT 10,6,4,ROOM 1: MOONLIT 1992 LAB\n"
    "SAY You stand in the quiet computer lab. A cyan CRT glows beside a blue DISKETTE. A door leads EAST. Try: TAKE DISKETTE, EAST, or AI Scene!",

    /* Room 1: Neon Server Vault */
    "PAL 0,8,10,24\n"
    "PAL 1,20,24,52\n"
    "PAL 2,42,48,84\n"
    "PAL 3,0,220,240\n"
    "PAL 4,255,60,160\n"
    "PAL 5,60,255,140\n"
    "PAL 6,255,210,40\n"
    "PAL 7,96,104,132\n"
    "PAL 8,16,32,48\n"
    "PAL 9,220,40,60\n"
    "CLEAR 0\n"
    "RECT 0,0,320,108,1\n"
    "POLY 2,0,108,320,108,320,160,0,160\n"
    "LINE 160,108,0,160,3\n"
    "LINE 160,108,80,160,3\n"
    "LINE 160,108,160,160,3\n"
    "LINE 160,108,240,160,3\n"
    "LINE 160,108,320,160,3\n"
    "RECT 26,22,82,118,8\n"
    "BOX 26,22,82,118,7\n"
    "RECT 34,34,42,38,5\n"
    "RECT 48,34,56,38,6\n"
    "RECT 34,50,74,54,3\n"
    "RECT 34,66,42,70,4\n"
    "RECT 238,22,294,118,8\n"
    "BOX 238,22,294,118,7\n"
    "RECT 246,34,254,38,3\n"
    "RECT 260,34,268,38,5\n"
    "RECT 246,52,286,56,4\n"
    "RECT 120,40,200,112,2\n"
    "BOX 120,40,200,112,3\n"
    "ELLIPSE 140,56,180,96,0\n"
    "ELLIPSE 148,64,172,88,3\n"
    "RECT 144,116,176,132,6\n"
    "TEXT 10,6,3,ROOM 2: NEON SERVER VAULT\n"
    "SAY Twin rack cabinets hum in the dark. A glowing KEYCARD rests before the core portal. Exits: WEST or EAST.",

    /* Room 2: Rooftop Dish Array */
    "PAL 0,12,8,34\n"
    "PAL 1,40,16,68\n"
    "PAL 2,110,36,88\n"
    "PAL 3,230,90,90\n"
    "PAL 4,255,180,90\n"
    "PAL 5,255,248,200\n"
    "PAL 6,44,50,68\n"
    "PAL 7,180,192,216\n"
    "PAL 8,24,28,44\n"
    "PAL 9,0,220,255\n"
    "CLEAR 0\n"
    "RECT 0,0,320,44,0\n"
    "RECT 0,44,320,82,1\n"
    "RECT 0,82,320,108,2\n"
    "RECT 0,108,320,124,3\n"
    "ELLIPSE 128,88,192,152,4\n"
    "RECT 0,120,320,160,8\n"
    "LINE 0,120,320,120,7\n"
    "ELLIPSE 34,24,38,28,5\n"
    "ELLIPSE 210,16,213,19,5\n"
    "ELLIPSE 278,32,282,36,5\n"
    "RECT 54,102,66,136,6\n"
    "POLY 7,34,62,92,48,88,108,42,102\n"
    "LINE 64,76,96,42,9\n"
    "LINE 96,42,140,26,9\n"
    "RECT 216,74,282,126,6\n"
    "RECT 226,84,238,96,4\n"
    "RECT 250,84,262,96,4\n"
    "RECT 226,104,238,116,9\n"
    "TEXT 10,6,5,ROOM 3: ROOFTOP DISH ARRAY\n"
    "SAY Sunset blazes over the city skyline. The satellite dish aims straight into deep space. A silver MODEM sits on the ledge. Exits: WEST or EAST.",

    /* Room 3: Quantum Control Room */
    "PAL 0,4,20,24\n"
    "PAL 1,10,42,48\n"
    "PAL 2,20,78,82\n"
    "PAL 3,0,255,180\n"
    "PAL 4,255,220,60\n"
    "PAL 5,180,255,250\n"
    "PAL 6,255,80,80\n"
    "PAL 7,60,90,110\n"
    "PAL 8,120,60,220\n"
    "CLEAR 0\n"
    "RECT 0,0,320,106,1\n"
    "POLY 2,0,106,320,106,320,160,0,160\n"
    "ELLIPSE 112,24,208,120,8\n"
    "ELLIPSE 126,38,194,106,0\n"
    "ELLIPSE 140,52,180,92,3\n"
    "ELLIPSE 150,62,170,82,5\n"
    "RECT 24,100,110,140,7\n"
    "RECT 34,106,52,118,3\n"
    "RECT 60,106,78,118,4\n"
    "RECT 86,106,100,118,6\n"
    "RECT 210,100,296,140,7\n"
    "LINE 220,112,286,112,3\n"
    "LINE 220,122,272,122,4\n"
    "POLY 4,154,116,166,116,160,94\n"
    "TEXT 10,6,5,ROOM 4: QUANTUM CONTROL\n"
    "SAY You reached the Quantum Core! A golden CRYSTAL floats over the pedestal. Type AI command to continue the adventure!"
};

static char to_lower_ch(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static int far_ieq_n(const char FAR *a, const char *b, unsigned int n) {
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (to_lower_ch(a[i]) != to_lower_ch(b[i])) return 0;
        if (a[i] == 0) return 1;
    }
    return 1;
}

static void far_copy_from_near(char FAR *dst, const char *src, unsigned long len) {
    unsigned long i;
    for (i = 0; i < len; i++) dst[i] = src[i];
}

static void far_append_cstr(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s) {
    unsigned long i;
    i = 0;
    while (s[i] != 0 && *pos + 1 < cap) {
        dst[*pos] = s[i];
        (*pos)++;
        i++;
    }
    if (*pos < cap) dst[*pos] = 0;
}

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char ch) {
    if (*pos + 1 < cap) {
        dst[*pos] = ch;
        (*pos)++;
        dst[*pos] = 0;
    }
}

static void far_append_ulong(char FAR *dst, unsigned long *pos, unsigned long cap, unsigned long val) {
    char tmp[16];
    int n, i;
    if (val == 0) { far_append_ch(dst, pos, cap, '0'); return; }
    n = 0;
    while (val > 0 && n < 15) {
        tmp[n++] = (char)('0' + (val % 10));
        val /= 10;
    }
    for (i = n - 1; i >= 0; i--) far_append_ch(dst, pos, cap, tmp[i]);
}

static void trim_crlf(char *s) {
    int n;
    n = lstrlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = 0;
    }
}

static void update_key_badge(void) {
    int klen;
    klen = lstrlen(g_api_key);
    if (klen > 0) wsprintf(g_key_badge, "Key: SET (%d)", klen);
    else lstrcpy(g_key_badge, "Key: NONE");
}

static void load_key_from_dos_env(void) {
    LPSTR env, p;
    const char *target = "GEMINI_API_KEY";
    int tlen, i, match, vlen;

    g_api_key[0] = 0;
    env = GetDOSEnvironment();
    if (!env) { update_key_badge(); return; }
    tlen = lstrlen(target);
    p = env;
    while (*p != 0) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || to_lower_ch(p[i]) != to_lower_ch(target[i])) { match = 0; break; }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p != 0 && vlen < GEM_MAX_KEY - 1) g_api_key[vlen++] = *p++;
            g_api_key[vlen] = 0;
            trim_crlf(g_api_key);
            break;
        }
        while (*p != 0) p++;
        p++;
    }
    update_key_badge();
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, FALSE);
        UpdateWindow(g_hWnd);
    }
}

static void append_log(const char *txt) {
    int len;
    if (!g_hLog) return;
    len = GetWindowTextLength(g_hLog);
    if (len > 3000) {
        SetWindowText(g_hLog, "");
        len = 0;
    }
    SendMessage(g_hLog, EM_SETSEL, 0, MAKELONG(len, len));
    SendMessage(g_hLog, EM_REPLACESEL, FALSE, (LPARAM)(LPSTR)txt);
    SendMessage(g_hLog, EM_REPLACESEL, FALSE, (LPARAM)(LPSTR)"\r\n");
}

static void refresh_inv(void) {
    int i;
    if (!g_hInv) return;
    SendMessage(g_hInv, LB_RESETCONTENT, 0, 0L);
    for (i = 0; i < g_inv_count; i++) {
        SendMessage(g_hInv, LB_ADDSTRING, 0, (LPARAM)(LPSTR)g_inv[i]);
    }
}

static void add_inv_item(const char *name) {
    int i;
    char clean[24];
    lstrcpyn(clean, name, sizeof(clean));
    clean[sizeof(clean) - 1] = 0;
    trim_crlf(clean);
    if (clean[0] == 0) return;
    for (i = 0; i < g_inv_count; i++) {
        if (lstrcmpi(g_inv[i], clean) == 0) return;
    }
    if (g_inv_count < MAX_INV) {
        lstrcpy(g_inv[g_inv_count++], clean);
        refresh_inv();
    }
}

static void init_default_pal(void) {
    g_pal[0]  = RGB(0, 0, 0);
    g_pal[1]  = RGB(0, 0, 160);
    g_pal[2]  = RGB(0, 160, 0);
    g_pal[3]  = RGB(0, 160, 160);
    g_pal[4]  = RGB(160, 0, 0);
    g_pal[5]  = RGB(160, 0, 160);
    g_pal[6]  = RGB(160, 96, 0);
    g_pal[7]  = RGB(192, 192, 192);
    g_pal[8]  = RGB(96, 96, 96);
    g_pal[9]  = RGB(80, 80, 255);
    g_pal[10] = RGB(80, 255, 80);
    g_pal[11] = RGB(80, 255, 255);
    g_pal[12] = RGB(255, 80, 80);
    g_pal[13] = RGB(255, 80, 255);
    g_pal[14] = RGB(255, 255, 80);
    g_pal[15] = RGB(255, 255, 255);
}

static int parse_int_tok(const char **pp, int *out) {
    const char *p;
    int sign, val, any;
    p = *pp;
    while (*p == ' ' || *p == '\t' || *p == ',') p++;
    sign = 1; val = 0; any = 0;
    if (*p == '-') { sign = -1; p++; }
    while (*p >= '0' && *p <= '9') {
        any = 1;
        val = val * 10 + (*p - '0');
        p++;
    }
    if (!any) return 0;
    *out = sign * val;
    *pp = p;
    return 1;
}

static COLORREF pal_color(int idx) {
    if (idx < 0) idx = 0;
    return g_pal[idx & 15];
}

static void render_scene_script(HDC hdc, int ox, int oy, int draw_w, int draw_h) {
    char FAR *lpScene;
    char line[256];
    char cmd[16];
    const char *p;
    int i, li, ci;
    int v[26];
    int nvals;
    POINT pts[12];
    HBRUSH br, oldb;
    HPEN pn, oldp;
    HFONT oldf;
    RECT rc;
    int sx, sy;

    lpScene = (char FAR *)GlobalLock(g_hScene);
    if (!lpScene) return;

    rc.left = ox; rc.top = oy; rc.right = ox + draw_w; rc.bottom = oy + draw_h;
    br = CreateSolidBrush(pal_color(0));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    oldf = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);

    sx = draw_w;
    sy = draw_h;
    i = 0;
    while (lpScene[i] != 0) {
        li = 0;
        while (lpScene[i] != 0 && lpScene[i] != '\n' && lpScene[i] != '\r' && li < (int)sizeof(line) - 1) {
            line[li++] = lpScene[i++];
        }
        line[li] = 0;
        while (lpScene[i] == '\r' || lpScene[i] == '\n') i++;

        p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0 || *p == '#') continue;

        ci = 0;
        while (*p != 0 && *p != ' ' && *p != '\t' && *p != ',' && ci < (int)sizeof(cmd) - 1) {
            cmd[ci++] = *p++;
        }
        cmd[ci] = 0;

        if (lstrcmpi(cmd, "PAL") == 0) {
            int idx, r, g, b;
            if (parse_int_tok(&p, &idx) && parse_int_tok(&p, &r) &&
                parse_int_tok(&p, &g) && parse_int_tok(&p, &b)) {
                if (idx >= 0 && idx < 16) {
                    if (r < 0) r = 0; if (r > 255) r = 255;
                    if (g < 0) g = 0; if (g > 255) g = 255;
                    if (b < 0) b = 0; if (b > 255) b = 255;
                    g_pal[idx] = RGB(r, g, b);
                }
            }
        } else if (lstrcmpi(cmd, "CLEAR") == 0) {
            int c;
            if (parse_int_tok(&p, &c)) {
                br = CreateSolidBrush(pal_color(c));
                FillRect(hdc, &rc, br);
                DeleteObject(br);
            }
        } else if (lstrcmpi(cmd, "RECT") == 0) {
            int x1, y1, x2, y2, c;
            if (parse_int_tok(&p, &x1) && parse_int_tok(&p, &y1) &&
                parse_int_tok(&p, &x2) && parse_int_tok(&p, &y2) &&
                parse_int_tok(&p, &c)) {
                RECT rr;
                rr.left = ox + (int)(((long)x1 * sx) / SCENE_W);
                rr.top  = oy + (int)(((long)y1 * sy) / SCENE_H);
                rr.right = ox + (int)(((long)x2 * sx) / SCENE_W);
                rr.bottom = oy + (int)(((long)y2 * sy) / SCENE_H);
                br = CreateSolidBrush(pal_color(c));
                FillRect(hdc, &rr, br);
                DeleteObject(br);
            }
        } else if (lstrcmpi(cmd, "BOX") == 0) {
            int x1, y1, x2, y2, c;
            if (parse_int_tok(&p, &x1) && parse_int_tok(&p, &y1) &&
                parse_int_tok(&p, &x2) && parse_int_tok(&p, &y2) &&
                parse_int_tok(&p, &c)) {
                int rx1 = ox + (int)(((long)x1 * sx) / SCENE_W);
                int ry1 = oy + (int)(((long)y1 * sy) / SCENE_H);
                int rx2 = ox + (int)(((long)x2 * sx) / SCENE_W);
                int ry2 = oy + (int)(((long)y2 * sy) / SCENE_H);
                pn = CreatePen(PS_SOLID, 1, pal_color(c));
                oldp = (HPEN)SelectObject(hdc, pn);
                MoveTo(hdc, rx1, ry1); LineTo(hdc, rx2, ry1);
                LineTo(hdc, rx2, ry2); LineTo(hdc, rx1, ry2); LineTo(hdc, rx1, ry1);
                SelectObject(hdc, oldp);
                DeleteObject(pn);
            }
        } else if (lstrcmpi(cmd, "ELLIPSE") == 0) {
            int x1, y1, x2, y2, c;
            if (parse_int_tok(&p, &x1) && parse_int_tok(&p, &y1) &&
                parse_int_tok(&p, &x2) && parse_int_tok(&p, &y2) &&
                parse_int_tok(&p, &c)) {
                br = CreateSolidBrush(pal_color(c));
                pn = CreatePen(PS_SOLID, 1, pal_color(c));
                oldb = (HBRUSH)SelectObject(hdc, br);
                oldp = (HPEN)SelectObject(hdc, pn);
                Ellipse(hdc,
                    ox + (int)(((long)x1 * sx) / SCENE_W),
                    oy + (int)(((long)y1 * sy) / SCENE_H),
                    ox + (int)(((long)x2 * sx) / SCENE_W),
                    oy + (int)(((long)y2 * sy) / SCENE_H));
                SelectObject(hdc, oldb);
                SelectObject(hdc, oldp);
                DeleteObject(br);
                DeleteObject(pn);
            }
        } else if (lstrcmpi(cmd, "LINE") == 0) {
            int x1, y1, x2, y2, c;
            if (parse_int_tok(&p, &x1) && parse_int_tok(&p, &y1) &&
                parse_int_tok(&p, &x2) && parse_int_tok(&p, &y2) &&
                parse_int_tok(&p, &c)) {
                pn = CreatePen(PS_SOLID, 1, pal_color(c));
                oldp = (HPEN)SelectObject(hdc, pn);
                MoveTo(hdc, ox + (int)(((long)x1 * sx) / SCENE_W), oy + (int)(((long)y1 * sy) / SCENE_H));
                LineTo(hdc, ox + (int)(((long)x2 * sx) / SCENE_W), oy + (int)(((long)y2 * sy) / SCENE_H));
                SelectObject(hdc, oldp);
                DeleteObject(pn);
            }
        } else if (lstrcmpi(cmd, "POLY") == 0) {
            nvals = 0;
            while (nvals < 25 && parse_int_tok(&p, &v[nvals])) nvals++;
            if (nvals >= 7) {
                int np = (nvals - 1) / 2;
                int k;
                if (np > 12) np = 12;
                for (k = 0; k < np; k++) {
                    pts[k].x = ox + (int)(((long)v[1 + k * 2] * sx) / SCENE_W);
                    pts[k].y = oy + (int)(((long)v[2 + k * 2] * sy) / SCENE_H);
                }
                br = CreateSolidBrush(pal_color(v[0]));
                pn = CreatePen(PS_SOLID, 1, pal_color(v[0]));
                oldb = (HBRUSH)SelectObject(hdc, br);
                oldp = (HPEN)SelectObject(hdc, pn);
                Polygon(hdc, pts, np);
                SelectObject(hdc, oldb);
                SelectObject(hdc, oldp);
                DeleteObject(br);
                DeleteObject(pn);
            }
        } else if (lstrcmpi(cmd, "TEXT") == 0) {
            int tx, ty, c;
            if (parse_int_tok(&p, &tx) && parse_int_tok(&p, &ty) && parse_int_tok(&p, &c)) {
                while (*p == ' ' || *p == ',') p++;
                SetTextColor(hdc, pal_color(c));
                TextOut(hdc,
                    ox + (int)(((long)tx * sx) / SCENE_W),
                    oy + (int)(((long)ty * sy) / SCENE_H),
                    (LPSTR)p, lstrlen(p));
            }
        }
    }

    SelectObject(hdc, oldf);
    GlobalUnlock(g_hScene);
}

static void apply_scene_text(const char *script) {
    char FAR *lpScene;
    unsigned long len, i;
    const char *p;
    char line[256];
    int li;

    lpScene = (char FAR *)GlobalLock(g_hScene);
    if (!lpScene) return;
    len = (unsigned long)lstrlen(script);
    if (len >= MAX_CMD_BUF) len = MAX_CMD_BUF - 1;
    for (i = 0; i < len; i++) lpScene[i] = script[i];
    lpScene[len] = 0;
    GlobalUnlock(g_hScene);

    init_default_pal();
    p = script;
    while (*p != 0) {
        li = 0;
        while (*p != 0 && *p != '\r' && *p != '\n' && li < (int)sizeof(line) - 1) line[li++] = *p++;
        line[li] = 0;
        while (*p == '\r' || *p == '\n') p++;
        if (strncmp(line, "SAY ", 4) == 0 || strncmp(line, "say ", 4) == 0) {
            append_log(line + 4);
        } else if (strncmp(line, "ITEM ", 5) == 0 || strncmp(line, "item ", 5) == 0) {
            add_inv_item(line + 5);
        } else if (strncmp(line, "TEXT ", 5) == 0) {
            const char *q = strchr(line + 5, ',');
            if (q) q = strchr(q + 1, ',');
            if (q) q = strchr(q + 1, ',');
            if (q) {
                lstrcpyn(g_room_title, q + 1, sizeof(g_room_title));
                g_room_title[sizeof(g_room_title) - 1] = 0;
            }
        }
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

/* TLS helper */
static int q92_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    NET92_TCP *tcp;
    unsigned int sent;
    int r;
    tcp = (NET92_TCP *)io; sent = 0;
    while (sent < len) {
        r = net92_tcp_send(tcp, buf + sent, len - sent);
        if (r < 0) return r;
        if (r == 0) break;
        sent += (unsigned int)r;
    }
    return (int)sent;
}

static int q92_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void json_append_escaped(char FAR *dst, unsigned long *pos, unsigned long cap, const char *src) {
    static const char hex[] = "0123456789abcdef";
    unsigned char ch;
    int i;
    for (i = 0; src[i] != 0; i++) {
        ch = (unsigned char)src[i];
        if (ch == '"') far_append_cstr(dst, pos, cap, "\\\"");
        else if (ch == '\\') far_append_cstr(dst, pos, cap, "\\\\");
        else if (ch == '\n') far_append_cstr(dst, pos, cap, "\\n");
        else if (ch == '\r') far_append_cstr(dst, pos, cap, "\\r");
        else if (ch == '\t') far_append_cstr(dst, pos, cap, "\\t");
        else if (ch < 0x20) {
            far_append_cstr(dst, pos, cap, "\\u00");
            far_append_ch(dst, pos, cap, hex[(ch >> 4) & 0x0F]);
            far_append_ch(dst, pos, cap, hex[ch & 0x0F]);
        } else far_append_ch(dst, pos, cap, (char)ch);
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static void skip_ws(const char FAR *j, unsigned long jlen, unsigned long *p) {
    while (*p < jlen && (j[*p] == ' ' || j[*p] == '\t' || j[*p] == '\r' || j[*p] == '\n')) (*p)++;
}

static void decode_jstr(const char FAR *j, unsigned long jlen, unsigned long pos, char FAR *out, unsigned long cap) {
    unsigned long o;
    unsigned char b;
    char e;
    o = 0; out[0] = 0;
    while (pos < jlen) {
        b = (unsigned char)j[pos++];
        if (b == '"') break;
        if (b == '\\' && pos < jlen) {
            e = j[pos++];
            if (e == 'n') far_append_ch(out, &o, cap, '\n');
            else if (e == 'r') { /* skip */ }
            else if (e == 't') far_append_ch(out, &o, cap, ' ');
            else if (e == 'u' && pos + 4 <= jlen) { pos += 4; far_append_ch(out, &o, cap, '?'); }
            else far_append_ch(out, &o, cap, e);
        } else if (b >= 0x20 && b <= 0x7E) far_append_ch(out, &o, cap, (char)b);
        else if (b == '\n') far_append_ch(out, &o, cap, '\n');
    }
    out[o] = 0;
}

static int json_find_str(const char FAR *j, unsigned long jlen,
                         const char *scope_key, const char *target_key,
                         char FAR *out, unsigned long cap) {
    unsigned long p, ks, kl;
    unsigned int slen, tlen;
    int depth, sdepth, in_scope;
    char c;
    slen = scope_key ? (unsigned int)lstrlen(scope_key) : 0;
    tlen = (unsigned int)lstrlen(target_key);
    depth = 0; sdepth = -1; in_scope = scope_key ? 0 : 1; p = 0;
    while (p < jlen) {
        c = j[p];
        if (c == '{' || c == '[') { depth++; p++; }
        else if (c == '}' || c == ']') {
            if (scope_key && in_scope && depth <= sdepth) { in_scope = 0; sdepth = -1; }
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++; ks = p;
            while (p < jlen) {
                if (j[p] == '\\' && p + 1 < jlen) p += 2;
                else if (j[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < jlen) p++;
            skip_ws(j, jlen, &p);
            if (p < jlen && j[p] == ':') {
                p++; skip_ws(j, jlen, &p);
                if (scope_key && !in_scope && kl == (unsigned long)slen && far_ieq_n(j + ks, scope_key, slen)) {
                    in_scope = 1; sdepth = depth; continue;
                }
                if (in_scope && kl == (unsigned long)tlen && far_ieq_n(j + ks, target_key, tlen) &&
                    p < jlen && j[p] == '"') {
                    decode_jstr(j, jlen, p + 1, out, cap);
                    return 1;
                }
            }
        } else p++;
    }
    return 0;
}

static unsigned long find_hend(const char FAR *raw, unsigned long len, unsigned long *skip) {
    unsigned long i;
    for (i = 0; i + 3 < len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') { *skip = 4; return i; }
    }
    for (i = 0; i + 1 < len; i++) {
        if (raw[i] == '\n' && raw[i + 1] == '\n') { *skip = 2; return i; }
    }
    *skip = 0; return len;
}

static int parse_status(const char FAR *raw, unsigned long hend) {
    unsigned long i;
    int code;
    i = 0;
    while (i < hend && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') i++;
    while (i < hend && raw[i] == ' ') i++;
    code = 0;
    while (i < hend && raw[i] >= '0' && raw[i] <= '9') { code = code * 10 + (raw[i] - '0'); i++; }
    return code;
}

static int hdr_chunked(const char FAR *raw, unsigned long hend) {
    unsigned long ls, v, i;
    ls = 0;
    while (ls < hend) {
        if (ls + 18 <= hend && far_ieq_n(raw + ls, "transfer-encoding:", 18)) {
            v = ls + 18;
            while (v < hend && raw[v] != '\r' && raw[v] != '\n') {
                if (v + 7 <= hend && far_ieq_n(raw + v, "chunked", 7)) return 1;
                v++;
            }
        }
        i = ls;
        while (i < hend && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static unsigned long hdr_cl(const char FAR *raw, unsigned long hend, int *found) {
    unsigned long ls, v, i, cl;
    *found = 0; ls = 0;
    while (ls < hend) {
        if (ls + 15 <= hend && far_ieq_n(raw + ls, "content-length:", 15)) {
            v = ls + 15;
            while (v < hend && (raw[v] == ' ' || raw[v] == '\t')) v++;
            cl = 0;
            while (v < hend && raw[v] >= '0' && raw[v] <= '9') { cl = cl * 10 + (unsigned long)(raw[v] - '0'); v++; }
            *found = 1; return cl;
        }
        i = ls;
        while (i < hend && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static int chk_done(const char FAR *src, unsigned long len) {
    unsigned long p, csz;
    int d;
    p = 0;
    while (p < len) {
        d = hex_val(src[p]);
        if (d < 0) return 0;
        csz = 0;
        while (p < len) {
            d = hex_val(src[p]);
            if (d < 0) break;
            csz = (csz << 4) | (unsigned long)d; p++;
        }
        while (p < len && src[p] != '\n') p++;
        if (p >= len) return 0;
        p++;
        if (csz == 0) return 1;
        if (p + csz + 2 > len) return 0;
        p += csz;
        if (p < len && src[p] == '\r') p++;
        if (p < len && src[p] == '\n') p++;
    }
    return 0;
}

static unsigned long dec_chk(const char FAR *src, unsigned long slen, char FAR *dst, unsigned long dcap) {
    unsigned long p, out, csz, i;
    int d;
    p = 0; out = 0;
    while (p < slen) {
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) p++;
        if (p >= slen) break;
        d = hex_val(src[p]);
        if (d < 0) break;
        csz = 0;
        while (p < slen) { d = hex_val(src[p]); if (d < 0) break; csz = (csz << 4) | (unsigned long)d; p++; }
        while (p < slen && src[p] != '\n') p++;
        if (p < slen && src[p] == '\n') p++;
        if (csz == 0) break;
        for (i = 0; i < csz && p < slen; i++, p++) if (out + 1 < dcap) dst[out++] = src[p];
        if (p < slen && src[p] == '\r') p++;
        if (p < slen && src[p] == '\n') p++;
    }
    dst[out] = 0; return out;
}

static void ask_ai_scene(const char *action_text) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char FAR *lpReq;
    char FAR *lpRaw;
    char FAR *lpBody;
    char FAR *lpDisp;
    char FAR *lpScene;
    unsigned long req_pos, bs, blen, sent, clen, hend, hskip, total, coff, jlen;
    unsigned int to_send;
    int got_hdr, is_chk, has_cl, r, st, ok;
    char prompt[320];
    char line[256];
    int li;

    if (lstrlen(g_api_key) == 0) {
        set_status("No API key set - click Set Key for live AI scenes!");
        append_log("[Set Gemini API key to generate live Sierra vector scenes!]");
        return;
    }

    wsprintf(prompt,
        "Sierra 1992 EGA/VGA adventure engine. Current room: %s. Player action: %s. "
        "Reply ONLY with plain-text draw commands (no markdown, max 22 lines) on a 320x160 canvas: "
        "PAL idx,r,g,b | CLEAR c | RECT x1,y1,x2,y2,c | BOX x1,y1,x2,y2,c | "
        "ELLIPSE x1,y1,x2,y2,c | POLY c,x1,y1,x2,y2,x3,y3 | LINE x1,y1,x2,y2,c | "
        "TEXT x,y,c,title | ITEM name (optional) | SAY 1-sentence narration.",
        (LPSTR)g_room_title, (LPSTR)action_text);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    set_status("TLS 1.3 resolving " GEM_HOST " ...");
    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) { SetCursor(old_cur); set_status(net92_last_err()); return; }
    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) { SetCursor(old_cur); set_status(net92_last_err()); return; }
    tls = NULL;
    set_status("TLS 1.3 handshake for new scene ...");
    r = tls92_connect(&tls, q92_tls_send_cb, q92_tls_recv_cb, &tcp, GEM_HOST);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp); SetCursor(old_cur);
        set_status(tls92_last_err(tls));
        if (tls) tls92_close(tls);
        return;
    }

    lpReq = (char FAR *)GlobalLock(g_hReq);
    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    lpBody = (char FAR *)GlobalLock(g_hBody);
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpReq || !lpRaw || !lpBody || !lpDisp) {
        if (lpReq) GlobalUnlock(g_hReq);
        if (lpRaw) GlobalUnlock(g_hRaw);
        if (lpBody) GlobalUnlock(g_hBody);
        if (lpDisp) GlobalUnlock(g_hDisp);
        tls92_close(tls); net92_tcp_close(&tcp); SetCursor(old_cur);
        set_status("Out of memory"); return;
    }

    bs = 0; lpBody[0] = 0;
    far_append_cstr(lpBody, &bs, GEM_BODY_CAP, "{\"contents\":[{\"parts\":[{\"text\":\"");
    json_append_escaped(lpBody, &bs, GEM_BODY_CAP, prompt);
    far_append_cstr(lpBody, &bs, GEM_BODY_CAP, "\"}]}]}");
    jlen = bs;

    req_pos = 0; lpReq[0] = 0;
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "POST " GEM_PATH " HTTP/1.1\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Host: " GEM_HOST "\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Content-Type: application/json\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "x-goog-api-key: ");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, g_api_key);
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "\r\nContent-Length: ");
    far_append_ulong(lpReq, &req_pos, GEM_REQ_CAP, jlen);
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n");

    sent = 0; r = 0;
    while (sent < req_pos) {
        to_send = (unsigned int)((req_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (req_pos - sent));
        for (coff = 0; coff < to_send; coff++) g_near_chunk[coff] = lpReq[sent + coff];
        r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
        if (r < 0) break;
        sent += to_send;
    }
    if (r >= 0) {
        sent = 0;
        while (sent < jlen) {
            to_send = (unsigned int)((jlen - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (jlen - sent));
            for (coff = 0; coff < to_send; coff++) g_near_chunk[coff] = lpBody[sent + coff];
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) break;
            sent += to_send;
        }
    }
    for (coff = 0; coff < req_pos; coff++) lpReq[coff] = 0;

    set_status("TLS 1.3 painting AI scene commands ...");
    total = 0; lpRaw[0] = 0; got_hdr = 0; is_chk = 0; has_cl = 0; clen = 0; hend = 0; hskip = 0;
    if (r >= 0) {
        while (total + 1 < GEM_RAW_CAP) {
            to_send = (unsigned int)((GEM_RAW_CAP - 1 - total > sizeof(g_near_chunk)) ?
                                     sizeof(g_near_chunk) : (GEM_RAW_CAP - 1 - total));
            r = tls92_recv(tls, (unsigned char *)g_near_chunk, to_send, got_hdr ? 8000 : 18000);
            if (r > 0) {
                far_copy_from_near(lpRaw + total, g_near_chunk, (unsigned long)r);
                total += (unsigned long)r;
                lpRaw[total] = 0;
                if (!got_hdr) {
                    hend = find_hend(lpRaw, total, &hskip);
                    if (hskip > 0) {
                        got_hdr = 1;
                        is_chk = hdr_chunked(lpRaw, hend);
                        clen = hdr_cl(lpRaw, hend, &has_cl);
                    }
                }
                if (got_hdr) {
                    blen = total - (hend + hskip);
                    if (has_cl && blen >= clen) break;
                    if (is_chk && chk_done(lpRaw + hend + hskip, blen)) break;
                }
            } else break;
        }
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);

    ok = 0;
    if (total > 0) {
        hend = find_hend(lpRaw, total, &hskip);
        st = parse_status(lpRaw, hend);
        if (hskip > 0) {
            bs = hend + hskip; blen = total - bs;
            if (hdr_chunked(lpRaw, hend)) blen = dec_chk(lpRaw + bs, blen, lpBody, GEM_BODY_CAP);
            else {
                if (blen >= GEM_BODY_CAP) blen = GEM_BODY_CAP - 1;
                for (coff = 0; coff < blen; coff++) lpBody[coff] = lpRaw[bs + coff];
                lpBody[blen] = 0;
            }
        } else { blen = 0; lpBody[0] = 0; }
        lpDisp[0] = 0;
        if (st == 200) {
            ok = json_find_str(lpBody, blen, "candidates", "text", lpDisp, GEM_DISP_CAP);
            if (!ok) ok = json_find_str(lpBody, blen, NULL, "text", lpDisp, GEM_DISP_CAP);
        }
        if (ok) {
            lpScene = (char FAR *)GlobalLock(g_hScene);
            if (lpScene) {
                for (coff = 0; coff < MAX_CMD_BUF - 1 && lpDisp[coff] != 0; coff++) {
                    lpScene[coff] = lpDisp[coff];
                }
                lpScene[coff] = 0;
                GlobalUnlock(g_hScene);
            }
            init_default_pal();
            /* Scan SAY and ITEM lines */
            coff = 0;
            while (lpDisp[coff] != 0) {
                li = 0;
                while (lpDisp[coff] != 0 && lpDisp[coff] != '\n' && lpDisp[coff] != '\r' && li < (int)sizeof(line) - 1) {
                    line[li++] = lpDisp[coff++];
                }
                line[li] = 0;
                while (lpDisp[coff] == '\r' || lpDisp[coff] == '\n') coff++;
                if (strncmp(line, "SAY ", 4) == 0 || strncmp(line, "say ", 4) == 0) append_log(line + 4);
                else if (strncmp(line, "ITEM ", 5) == 0 || strncmp(line, "item ", 5) == 0) add_inv_item(line + 5);
            }
            set_status("TLS 1.3 rendered fresh AI vector scene!");
            InvalidateRect(g_hWnd, NULL, FALSE);
        } else {
            wsprintf(line, "AI scene HTTP %d", st);
            set_status(line);
        }
    } else {
        set_status("TLS recv empty");
    }

    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    GlobalUnlock(g_hBody);
    GlobalUnlock(g_hDisp);
}

static void handle_command(const char *raw_cmd) {
    char cmd[128];
    lstrcpyn(cmd, raw_cmd, sizeof(cmd));
    cmd[sizeof(cmd) - 1] = 0;
    trim_crlf(cmd);
    if (cmd[0] == 0) return;

    append_log(cmd);

    if (lstrcmpi(cmd, "EAST") == 0 || lstrcmpi(cmd, "E") == 0 || lstrcmpi(cmd, "NEXT") == 0) {
        g_room_idx = (g_room_idx + 1) % 4;
        apply_scene_text(g_rooms[g_room_idx]);
        set_status("Moved to next room");
    } else if (lstrcmpi(cmd, "WEST") == 0 || lstrcmpi(cmd, "W") == 0 || lstrcmpi(cmd, "BACK") == 0) {
        g_room_idx = (g_room_idx + 3) % 4;
        apply_scene_text(g_rooms[g_room_idx]);
        set_status("Moved to previous room");
    } else if (lstrcmpi(cmd, "LOOK") == 0 || lstrcmpi(cmd, "L") == 0) {
        apply_scene_text(g_rooms[g_room_idx]);
        set_status("Examined room");
    } else if (lstrcmpi(cmd, "INV") == 0 || lstrcmpi(cmd, "INVENTORY") == 0) {
        append_log(g_inv_count > 0 ? "Check your inventory list on the right." : "Your pockets are empty.");
    } else if (strncmp(cmd, "TAKE ", 5) == 0 || strncmp(cmd, "take ", 5) == 0 ||
               strncmp(cmd, "GET ", 4) == 0 || strncmp(cmd, "get ", 4) == 0) {
        const char *item = (cmd[0] == 'T' || cmd[0] == 't') ? cmd + 5 : cmd + 4;
        add_inv_item(item);
        append_log("Taken!");
        set_status("Added item to inventory");
    } else if (lstrcmpi(cmd, "HELP") == 0) {
        append_log("Commands: LOOK, EAST/WEST, TAKE <item>, INV, or click AI Scene!");
    } else {
        ask_ai_scene(cmd);
    }
}

static void draw_bevel(HDC hdc, int x, int y, int w, int h, int sunken) {
    HPEN hi, lo, oldp;
    hi = CreatePen(PS_SOLID, 1, sunken ? RGB(128, 128, 128) : RGB(255, 255, 255));
    lo = CreatePen(PS_SOLID, 1, sunken ? RGB(255, 255, 255) : RGB(128, 128, 128));
    oldp = (HPEN)SelectObject(hdc, hi);
    MoveTo(hdc, x, y + h - 1); LineTo(hdc, x, y); LineTo(hdc, x + w - 1, y);
    SelectObject(hdc, lo);
    LineTo(hdc, x + w - 1, y + h - 1); LineTo(hdc, x, y + h - 1);
    SelectObject(hdc, oldp);
    DeleteObject(hi); DeleteObject(lo);
}

long FAR PASCAL _export KeyDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    char tmp[GEM_MAX_KEY];
    (void)lParam;
    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Gemini API key (memory only, never saved):",
            WS_CHILD | WS_VISIBLE, 12, 10, 300, 18, hDlg, NULL, g_hInst, NULL);
        g_hKeyEdit = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 32, 300, 22, hDlg, (HMENU)ID_DLG_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            60, 62, 68, 24, hDlg, (HMENU)ID_DLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE,
            138, 62, 68, 24, hDlg, (HMENU)ID_DLG_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            216, 62, 68, 24, hDlg, (HMENU)ID_DLG_CANCEL, g_hInst, NULL);
        if (g_hFontUI) SendMessage(g_hKeyEdit, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SetFocus(g_hKeyEdit);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hKeyEdit, tmp, sizeof(tmp));
            trim_crlf(tmp);
            lstrcpyn(g_api_key, tmp, sizeof(g_api_key));
            g_api_key[sizeof(g_api_key) - 1] = 0;
            memset(tmp, 0, sizeof(tmp));
            SetWindowText(g_hKeyEdit, "");
            update_key_badge();
            set_status(lstrlen(g_api_key) > 0 ? "API key set in memory" : "API key cleared");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            update_key_badge();
            set_status("API key cleared");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CANCEL) {
            SetWindowText(g_hKeyEdit, "");
            DestroyWindow(hDlg);
        }
        return 0;
    case WM_CLOSE: DestroyWindow(hDlg); return 0;
    case WM_DESTROY: g_hKeyDlg = NULL; g_hKeyEdit = NULL; return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc, rstat;
    HBRUSH br;
    HFONT oldf;
    char cmd[128];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(ANSI_VAR_FONT);
        g_hInv = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
            458, 28, 146, 212, hWnd, (HMENU)ID_INV, g_hInst, NULL);
        g_hLog = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            8, 248, 596, 86, hWnd, (HMENU)ID_LOG, g_hInst, NULL);
        g_hCmd = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            8, 340, 290, 22, hWnd, (HMENU)ID_CMD, g_hInst, NULL);
        CreateWindow("BUTTON", "Send", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            304, 339, 54, 24, hWnd, (HMENU)ID_BTN_SEND, g_hInst, NULL);
        CreateWindow("BUTTON", "AI Scene", WS_CHILD | WS_VISIBLE,
            362, 339, 68, 24, hWnd, (HMENU)ID_BTN_AI, g_hInst, NULL);
        CreateWindow("BUTTON", "Next Room", WS_CHILD | WS_VISIBLE,
            434, 339, 72, 24, hWnd, (HMENU)ID_BTN_NEXT, g_hInst, NULL);
        CreateWindow("BUTTON", "Look", WS_CHILD | WS_VISIBLE,
            510, 339, 44, 24, hWnd, (HMENU)ID_BTN_LOOK, g_hInst, NULL);
        CreateWindow("BUTTON", "Key", WS_CHILD | WS_VISIBLE,
            558, 339, 46, 24, hWnd, (HMENU)ID_BTN_KEY, g_hInst, NULL);
        SendMessage(g_hInv, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hLog, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hCmd, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        add_inv_item("FLASHLIGHT");
        lstrcpy(g_room_title, "ROOM 1: MOONLIT LAB");
        apply_scene_text(g_rooms[0]);
        set_status("Ready - explore 4 built-in rooms or generate live scenes via TLS 1.3!");
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_SEND) {
            GetWindowText(g_hCmd, cmd, sizeof(cmd));
            SetWindowText(g_hCmd, "");
            handle_command(cmd);
        } else if (wParam == ID_BTN_AI) {
            GetWindowText(g_hCmd, cmd, sizeof(cmd));
            if (cmd[0] == 0) lstrcpy(cmd, "Enter a glowing secret underground 1992 computer bunker");
            ask_ai_scene(cmd);
        } else if (wParam == ID_BTN_NEXT) {
            g_room_idx = (g_room_idx + 1) % 4;
            apply_scene_text(g_rooms[g_room_idx]);
            set_status("Entered next room");
        } else if (wParam == ID_BTN_LOOK) {
            apply_scene_text(g_rooms[g_room_idx]);
            set_status("Examined room");
        } else if (wParam == ID_BTN_KEY) {
            if (!g_hKeyDlg) {
                GetWindowRect(hWnd, &rc);
                g_hKeyDlg = CreateWindow("Quest92KeyDlg", "Set Gemini API Key",
                    WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                    rc.left + 90, rc.top + 90, 336, 122, hWnd, NULL, g_hInst, NULL);
            } else {
                SetFocus(g_hKeyDlg);
            }
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        br = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        oldf = (HFONT)SelectObject(hdc, g_hFontUI);
        SetBkMode(hdc, TRANSPARENT);

        /* Inventory header */
        SetTextColor(hdc, RGB(0, 0, 128));
        TextOut(hdc, 460, 10, "INVENTORY", 9);

        /* Vector canvas frame (440x220 logical 320x160) */
        draw_bevel(hdc, 7, 19, 442, 222, 1);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 8, 3, g_room_title, lstrlen(g_room_title));
        render_scene_script(hdc, 8, 20, 440, 220);

        /* Key badge */
        SetTextColor(hdc, lstrlen(g_api_key) > 0 ? RGB(0, 128, 0) : RGB(128, 0, 0));
        rstat.left = 516; rstat.top = 6; rstat.right = 604; rstat.bottom = 24;
        DrawText(hdc, g_key_badge, -1, &rstat, DT_RIGHT | DT_SINGLELINE);

        /* Status bar */
        rstat.left = 8; rstat.top = rc.bottom - 20; rstat.right = rc.right - 8; rstat.bottom = rc.bottom - 2;
        br = CreateSolidBrush(RGB(208, 208, 216));
        FillRect(hdc, &rstat, br);
        DeleteObject(br);
        draw_bevel(hdc, rstat.left, rstat.top, rstat.right - rstat.left, rstat.bottom - rstat.top, 1);
        rstat.left += 4;
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawText(hdc, g_status, -1, &rstat, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        SelectObject(hdc, oldf);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        memset(g_api_key, 0, sizeof(g_api_key));
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hDisp) GlobalFree(g_hDisp);
        if (g_hReq) GlobalFree(g_hReq);
        if (g_hScene) GlobalFree(g_hScene);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpszCmdLine, int nCmdShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hWnd;

    (void)lpszCmdLine;
    g_hInst = hInstance;
    load_key_from_dos_env();
    init_default_pal();

    g_hRaw   = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
    g_hBody  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
    g_hDisp  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
    g_hReq   = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);
    g_hScene = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, MAX_CMD_BUF);
    if (!g_hRaw || !g_hBody || !g_hDisp || !g_hReq || !g_hScene) {
        MessageBox(NULL, "Out of memory", "QUEST92", MB_OK | MB_ICONSTOP);
        return 1;
    }

    if (!hPrevInstance) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInstance;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = "Quest92Wnd";
        if (!RegisterClass(&wc)) return 1;

        wc.style         = 0;
        wc.lpfnWndProc   = KeyDlgProc;
        wc.lpszClassName = "Quest92KeyDlg";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("Quest92Wnd", "QUEST92 - Sierra-Style AI Vector Adventure",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 622, 416,
        NULL, NULL, hInstance, NULL);
    if (!hWnd) return 1;

    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
