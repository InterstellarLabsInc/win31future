#include <windows.h>
#include <stdio.h>
#include <string.h>

/*
 * SHADE92.EXE - Live 16-bit x86 JIT-Compiled "ShaderToy 1992"
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Compiles user fixed-point pixel formulas using x, y, t and operators
 * (+, -, *, ^, &, |, ~, unary -) directly into real 16-bit x86 machine code
 * inside an executable code selector backed by AllocDStoCSAlias /
 * AllocCSToDSAlias! Cleanly falls back to a safe bytecode interpreter if
 * selector aliasing is unavailable.
 */

UINT FAR PASCAL AllocCSToDSAlias(UINT);
UINT FAR PASCAL AllocDStoCSAlias(UINT);

#define ID_EXPR      201
#define ID_COMPILE   202
#define ID_PAUSE     203
#define ID_PAL       204
#define ID_PRESET0   210
#define ID_TIMER     1

#define VIEW_W       128
#define VIEW_H       96
#define CODE_MAX     512
#define RPN_MAX      128

#define OP_IMM       1
#define OP_X         2
#define OP_Y         3
#define OP_T         4
#define OP_ADD       5
#define OP_SUB       6
#define OP_MUL       7
#define OP_XOR       8
#define OP_AND       9
#define OP_OR        10
#define OP_NEG       11
#define OP_NOT       12

typedef unsigned int (FAR PASCAL *JIT_FN)(unsigned int x, unsigned int y, unsigned int t);

typedef struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[256];
} BMI256;

typedef struct {
    BYTE op;
    WORD imm;
} RPN_OP;

static const char *g_presets[6] = {
    "(x ^ y) + t",
    "((x - 64) * (x - 64) + (y - 48) * (y - 48)) + t * 4",
    "((x + t) ^ (y + t)) & ((x - t) | y)",
    "(x * y) + t * 3",
    "((x ^ (y + t)) * 3) + (x & y)",
    "((x - 64) ^ (y - 48)) * (t | 1)"
};

static const char *g_presetNames[6] = {
    "XOR", "Rings", "Cyber", "Hyper", "Moire", "Star"
};

static const char *g_palNames[4] = { "Neon", "Fire", "Ice", "Matrix" };

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hExpr;
static HWND      g_hBtnPause;
static HWND      g_hBtnPal;

static HGLOBAL   g_hFb = NULL;
static BYTE far *g_fb  = NULL;
static BMI256    g_bmi;

/* JIT executable segment state */
static HGLOBAL   g_hJitMem = NULL;
static BYTE far *g_jitData = NULL;
static UINT      g_jitCsSel = 0;
static JIT_FN    g_jitFn = NULL;
static int       g_useJit = 0;
static int       g_codeLen = 0;
static BYTE      g_codeMirror[CODE_MAX];

/* Safe bytecode fallback */
static RPN_OP    g_rpn[RPN_MAX];
static int       g_rpnLen = 0;

/* Parser cursor */
static const char *g_p = NULL;
static int         g_parseErr = 0;
static char        g_errMsg[96];

static int   g_playing = 1;
static int   g_palIdx  = 0;
static WORD  g_t       = 0;
static DWORD g_lastMs  = 0;
static int   g_fps     = 0;
static int   g_frames  = 0;
static char  g_status[128];

static int sin256(int a)
{
    static const char q[17] = {
        0, 12, 25, 37, 49, 60, 71, 81, 90,
        98, 106, 112, 117, 121, 124, 126, 127
    };
    int idx;
    idx = (a & 255) >> 2;
    if (idx <= 16) return (int)q[idx];
    if (idx <= 32) return (int)q[32 - idx];
    if (idx <= 48) return -(int)q[idx - 32];
    return -(int)q[64 - idx];
}

static void build_palette(int idx)
{
    int i, r, g, b;
    for (i = 0; i < 256; i++) {
        if (idx == 0) {
            r = 128 + sin256(i);
            g = 128 + sin256(i + 85);
            b = 128 + sin256(i + 170);
        } else if (idx == 1) {
            r = (i < 128) ? i * 2 : 255;
            g = (i < 80) ? 0 : (i - 80) * 2;
            b = (i < 190) ? 0 : (i - 190) * 4;
        } else if (idx == 2) {
            r = (i < 160) ? i / 2 : (i - 160) * 2 + 80;
            g = (i < 80) ? i : 80 + (i - 80);
            b = 90 + (i * 2) / 3;
        } else {
            r = (i > 200) ? (i - 200) * 4 : 0;
            g = i;
            b = (i > 128) ? (i - 128) / 2 : 0;
        }
        if (r < 0) r = 0; if (r > 255) r = 255;
        if (g < 0) g = 0; if (g > 255) g = 255;
        if (b < 0) b = 0; if (b > 255) b = 255;
        g_bmi.bmiColors[i].rgbRed      = (BYTE)r;
        g_bmi.bmiColors[i].rgbGreen    = (BYTE)g;
        g_bmi.bmiColors[i].rgbBlue     = (BYTE)b;
        g_bmi.bmiColors[i].rgbReserved = 0;
    }
}

/* ---- Emitter helpers (16-bit x86 + RPN fallback) ---- */

static void emit_b(BYTE b)
{
    if (g_codeLen < CODE_MAX) {
        g_codeMirror[g_codeLen++] = b;
    } else {
        g_parseErr = 1;
        lstrcpy(g_errMsg, "Code buffer overflow (>512 bytes).");
    }
}

static void emit_w(WORD w)
{
    emit_b((BYTE)(w & 0xFF));
    emit_b((BYTE)((w >> 8) & 0xFF));
}

static void emit_rpn(BYTE op, WORD imm)
{
    if (g_rpnLen < RPN_MAX) {
        g_rpn[g_rpnLen].op  = op;
        g_rpn[g_rpnLen].imm = imm;
        g_rpnLen++;
    } else {
        g_parseErr = 1;
        lstrcpy(g_errMsg, "Expression too complex.");
    }
}

static void skip_ws(void)
{
    while (*g_p == ' ' || *g_p == '\t' || *g_p == '\r' || *g_p == '\n') g_p++;
}

static void parse_or(void);

static void parse_primary(void)
{
    WORD val;
    char ch;
    skip_ws();
    if (g_parseErr) return;

    ch = *g_p;
    if (ch == '(') {
        g_p++;
        parse_or();
        skip_ws();
        if (*g_p == ')') g_p++;
        else { g_parseErr = 1; lstrcpy(g_errMsg, "Missing ')'"); }
        return;
    }
    if (ch == 'x' || ch == 'X') {
        g_p++;
        /* mov ax, [bp+10] */
        emit_b(0x8B); emit_b(0x46); emit_b(0x0A);
        emit_rpn(OP_X, 0);
        return;
    }
    if (ch == 'y' || ch == 'Y') {
        g_p++;
        /* mov ax, [bp+8] */
        emit_b(0x8B); emit_b(0x46); emit_b(0x08);
        emit_rpn(OP_Y, 0);
        return;
    }
    if (ch == 't' || ch == 'T') {
        g_p++;
        /* mov ax, [bp+6] */
        emit_b(0x8B); emit_b(0x46); emit_b(0x06);
        emit_rpn(OP_T, 0);
        return;
    }
    if (ch >= '0' && ch <= '9') {
        val = 0;
        if (ch == '0' && (g_p[1] == 'x' || g_p[1] == 'X')) {
            g_p += 2;
            while ((*g_p >= '0' && *g_p <= '9') ||
                   (*g_p >= 'a' && *g_p <= 'f') ||
                   (*g_p >= 'A' && *g_p <= 'F')) {
                val <<= 4;
                if (*g_p <= '9') val |= (WORD)(*g_p - '0');
                else if (*g_p <= 'F') val |= (WORD)(*g_p - 'A' + 10);
                else val |= (WORD)(*g_p - 'a' + 10);
                g_p++;
            }
        } else {
            while (*g_p >= '0' && *g_p <= '9') {
                val = (WORD)(val * 10U + (WORD)(*g_p - '0'));
                g_p++;
            }
        }
        /* mov ax, imm16 */
        emit_b(0xB8); emit_w(val);
        emit_rpn(OP_IMM, val);
        return;
    }
    g_parseErr = 1;
    lstrcpy(g_errMsg, "Expected x, y, t, number, or '('");
}

static void parse_unary(void)
{
    skip_ws();
    if (*g_p == '-') {
        g_p++;
        parse_unary();
        /* neg ax */
        emit_b(0xF7); emit_b(0xD8);
        emit_rpn(OP_NEG, 0);
        return;
    }
    if (*g_p == '~') {
        g_p++;
        parse_unary();
        /* not ax */
        emit_b(0xF7); emit_b(0xD0);
        emit_rpn(OP_NOT, 0);
        return;
    }
    parse_primary();
}

static void parse_mul(void)
{
    parse_unary();
    for (;;) {
        skip_ws();
        if (*g_p == '*') {
            g_p++;
            /* push ax */
            emit_b(0x50);
            parse_unary();
            /* pop bx; imul bx (low 16 bits in ax) */
            emit_b(0x5B);
            emit_b(0xF7); emit_b(0xEB);
            emit_rpn(OP_MUL, 0);
        } else break;
    }
}

static void parse_add(void)
{
    char op;
    parse_mul();
    for (;;) {
        skip_ws();
        if (*g_p == '+' || *g_p == '-') {
            op = *g_p++;
            /* push ax */
            emit_b(0x50);
            parse_mul();
            /* pop bx */
            emit_b(0x5B);
            if (op == '+') {
                /* add ax, bx */
                emit_b(0x01); emit_b(0xD8);
                emit_rpn(OP_ADD, 0);
            } else {
                /* sub bx, ax; mov ax, bx */
                emit_b(0x29); emit_b(0xC3);
                emit_b(0x89); emit_b(0xD8);
                emit_rpn(OP_SUB, 0);
            }
        } else break;
    }
}

static void parse_and(void)
{
    parse_add();
    for (;;) {
        skip_ws();
        if (*g_p == '&') {
            g_p++;
            emit_b(0x50);
            parse_add();
            emit_b(0x5B);
            /* and ax, bx */
            emit_b(0x21); emit_b(0xD8);
            emit_rpn(OP_AND, 0);
        } else break;
    }
}

static void parse_xor(void)
{
    parse_and();
    for (;;) {
        skip_ws();
        if (*g_p == '^') {
            g_p++;
            emit_b(0x50);
            parse_and();
            emit_b(0x5B);
            /* xor ax, bx */
            emit_b(0x31); emit_b(0xD8);
            emit_rpn(OP_XOR, 0);
        } else break;
    }
}

static void parse_or(void)
{
    parse_xor();
    for (;;) {
        skip_ws();
        if (*g_p == '|') {
            g_p++;
            emit_b(0x50);
            parse_xor();
            emit_b(0x5B);
            /* or ax, bx */
            emit_b(0x09); emit_b(0xD8);
            emit_rpn(OP_OR, 0);
        } else break;
    }
}

static WORD eval_rpn(WORD x, WORD y, WORD t)
{
    WORD stk[64];
    int sp = 0;
    int i;
    WORD a, b;

    for (i = 0; i < g_rpnLen; i++) {
        switch (g_rpn[i].op) {
        case OP_IMM: stk[sp++] = g_rpn[i].imm; break;
        case OP_X:   stk[sp++] = x; break;
        case OP_Y:   stk[sp++] = y; break;
        case OP_T:   stk[sp++] = t; break;
        case OP_NEG: if (sp > 0) stk[sp - 1] = (WORD)(-(int)stk[sp - 1]); break;
        case OP_NOT: if (sp > 0) stk[sp - 1] = (WORD)(~stk[sp - 1]); break;
        default:
            if (sp >= 2) {
                b = stk[--sp];
                a = stk[--sp];
                if (g_rpn[i].op == OP_ADD) stk[sp++] = (WORD)(a + b);
                else if (g_rpn[i].op == OP_SUB) stk[sp++] = (WORD)(a - b);
                else if (g_rpn[i].op == OP_MUL) stk[sp++] = (WORD)(a * b);
                else if (g_rpn[i].op == OP_XOR) stk[sp++] = (WORD)(a ^ b);
                else if (g_rpn[i].op == OP_AND) stk[sp++] = (WORD)(a & b);
                else if (g_rpn[i].op == OP_OR)  stk[sp++] = (WORD)(a | b);
            }
            break;
        }
        if (sp >= 63) break;
    }
    return (sp > 0) ? stk[sp - 1] : 0;
}

static int compile_formula(const char *expr)
{
    UINT dsSel, dsAlias;
    BYTE far *aliasPtr;
    int i;

    g_codeLen  = 0;
    g_rpnLen   = 0;
    g_parseErr = 0;
    g_errMsg[0] = '\0';
    g_p = expr;

    /* Prologue: push bp; mov bp, sp */
    emit_b(0x55);
    emit_b(0x89); emit_b(0xE5);

    parse_or();
    skip_ws();
    if (!g_parseErr && *g_p != '\0') {
        g_parseErr = 1;
        lstrcpy(g_errMsg, "Unexpected trailing token.");
    }

    /* Epilogue: pop bp; retf 6 (PASCAL x,y,t) */
    emit_b(0x5D);
    emit_b(0xCA); emit_w(6);

    if (g_parseErr) {
        wsprintf(g_status, "Parse error: %s", (LPSTR)g_errMsg);
        return 0;
    }

    /* Copy emitted opcodes into executable segment via AllocCSToDSAlias */
    g_useJit = 0;
    if (g_hJitMem && !g_jitCsSel) {
        dsSel = SELECTOROF(g_jitData);
        g_jitCsSel = AllocDStoCSAlias(dsSel);
    }
    if (g_jitCsSel) {
        dsAlias = AllocCSToDSAlias(g_jitCsSel);
        if (dsAlias) {
            aliasPtr = (BYTE far *)MAKELP(dsAlias, 0);
            for (i = 0; i < g_codeLen; i++) aliasPtr[i] = g_codeMirror[i];
            FreeSelector(dsAlias);
            g_jitFn = (JIT_FN)MAKELP(g_jitCsSel, 0);
            g_useJit = 1;
        }
    }

    wsprintf(g_status, "OK: %d bytes x86 emitted | %s",
             g_codeLen,
             (LPSTR)(g_useJit ? "JIT LIVE (AllocCSToDSAlias)" : "Safe Interpreter Fallback"));
    return 1;
}

static void render_shader_frame(void)
{
    WORD x, y, t, v;
    DWORD rowOff;
    if (!g_fb) return;
    t = g_t;
    for (y = 0; y < VIEW_H; y++) {
        rowOff = (DWORD)(VIEW_H - 1 - y) * (DWORD)VIEW_W;
        for (x = 0; x < VIEW_W; x++) {
            if (g_useJit && g_jitFn) {
                v = g_jitFn(x, y, t);
            } else {
                v = eval_rpn(x, y, t);
            }
            g_fb[rowOff + x] = (BYTE)(v & 255);
        }
    }
}

static void draw_hex_dump(HDC hdc, int left, int top, int width, int height)
{
    HFONT hFont, hOld;
    RECT r;
    HBRUSH hBg;
    char line[80];
    int i, j, row, y, maxRows, bytesPerRow;

    hBg = CreateSolidBrush(RGB(12, 16, 24));
    r.left = left; r.top = top; r.right = left + width; r.bottom = top + height;
    FillRect(hdc, &r, hBg);
    DeleteObject(hBg);

    hFont = (HFONT)GetStockObject(OEM_FIXED_FONT);
    hOld = (HFONT)SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);

    SetTextColor(hdc, g_useJit ? RGB(100, 255, 160) : RGB(255, 210, 90));
    wsprintf(line, "BACKEND: %s",
             (LPSTR)(g_useJit ? "16-BIT x86 JIT" : "RPN FALLBACK"));
    TextOut(hdc, left + 8, top + 6, line, lstrlen(line));

    SetTextColor(hdc, RGB(150, 210, 255));
    wsprintf(line, "CS:%04X IP:0000  LEN:%d B  FPS:%d",
             g_useJit ? g_jitCsSel : 0, g_codeLen, g_fps);
    TextOut(hdc, left + 8, top + 22, line, lstrlen(line));

    SetTextColor(hdc, RGB(220, 220, 235));
    bytesPerRow = 8;
    maxRows = (height - 52) / 14;
    if (maxRows < 1) maxRows = 1;
    y = top + 44;
    for (row = 0; row < maxRows; row++) {
        i = row * bytesPerRow;
        if (i >= g_codeLen) break;
        wsprintf(line, "%03X: ", i);
        for (j = 0; j < bytesPerRow; j++) {
            char hx[6];
            if (i + j < g_codeLen) {
                wsprintf(hx, "%02X ", (int)g_codeMirror[i + j]);
                lstrcat(line, hx);
            }
        }
        TextOut(hdc, left + 8, y, line, lstrlen(line));
        y += 14;
    }

    SelectObject(hdc, hOld);
}

static void paint_window(HDC hdc, const RECT *rc)
{
    HBRUSH hBg;
    RECT r;
    int viewW, viewH, paneX;

    hBg = CreateSolidBrush(RGB(22, 26, 38));
    FillRect(hdc, rc, hBg);
    DeleteObject(hBg);

    r.left = 0; r.top = 0; r.right = rc->right; r.bottom = 64;
    hBg = CreateSolidBrush(RGB(34, 40, 58));
    FillRect(hdc, &r, hBg);
    DeleteObject(hBg);

    paneX = rc->right - 252;
    if (paneX < 200) paneX = 200;
    viewW = paneX - 18;
    viewH = rc->bottom - 102;
    if (viewW < 64) viewW = 64;
    if (viewH < 64) viewH = 64;

    if (g_fb) {
        StretchDIBits(hdc, 10, 72, viewW, viewH,
                      0, 0, VIEW_W, VIEW_H,
                      g_fb, (BITMAPINFO FAR *)&g_bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    }

    draw_hex_dump(hdc, paneX, 72, rc->right - paneX - 10, viewH);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(210, 235, 255));
    TextOut(hdc, 10, rc->bottom - 22, g_status, lstrlen(g_status));
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    char expr[256];
    int i;
    DWORD now;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFb = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)VIEW_W * (DWORD)VIEW_H);
        if (g_hFb) g_fb = (BYTE far *)GlobalLock(g_hFb);

        g_hJitMem = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, CODE_MAX);
        if (g_hJitMem) g_jitData = (BYTE far *)GlobalLock(g_hJitMem);

        g_bmi.bmiHeader.biSize          = sizeof(BITMAPINFOHEADER);
        g_bmi.bmiHeader.biWidth         = VIEW_W;
        g_bmi.bmiHeader.biHeight        = VIEW_H;
        g_bmi.bmiHeader.biPlanes        = 1;
        g_bmi.bmiHeader.biBitCount      = 8;
        g_bmi.bmiHeader.biCompression   = BI_RGB;
        g_bmi.bmiHeader.biClrUsed       = 256;
        g_bmi.bmiHeader.biClrImportant  = 256;
        build_palette(0);

        g_hExpr = CreateWindow("EDIT", g_presets[0],
                               WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                               10, 6, 420, 22, hWnd, (HMENU)ID_EXPR, g_hInst, NULL);
        CreateWindow("BUTTON", "JIT Compile", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     438, 5, 92, 24, hWnd, (HMENU)ID_COMPILE, g_hInst, NULL);
        g_hBtnPause = CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   536, 5, 58, 24, hWnd, (HMENU)ID_PAUSE, g_hInst, NULL);
        g_hBtnPal = CreateWindow("BUTTON", "Neon", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                 600, 5, 54, 24, hWnd, (HMENU)ID_PAL, g_hInst, NULL);

        for (i = 0; i < 6; i++) {
            CreateWindow("BUTTON", g_presetNames[i], WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         10 + i * 74, 34, 68, 22, hWnd, (HMENU)(ID_PRESET0 + i), g_hInst, NULL);
        }

        compile_formula(g_presets[0]);
        render_shader_frame();
        g_lastMs = GetTickCount();
        SetTimer(hWnd, ID_TIMER, 40, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_COMPILE) {
            GetWindowText(g_hExpr, expr, sizeof(expr));
            compile_formula(expr);
            render_shader_frame();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_PAUSE) {
            g_playing = !g_playing;
            SetWindowText(g_hBtnPause, g_playing ? "Pause" : "Run");
        } else if (wParam == ID_PAL) {
            g_palIdx = (g_palIdx + 1) & 3;
            build_palette(g_palIdx);
            SetWindowText(g_hBtnPal, g_palNames[g_palIdx]);
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam >= ID_PRESET0 && wParam < ID_PRESET0 + 6) {
            i = (int)(wParam - ID_PRESET0);
            SetWindowText(g_hExpr, g_presets[i]);
            compile_formula(g_presets[i]);
            render_shader_frame();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER && g_playing) {
            g_t++;
            render_shader_frame();
            g_frames++;
            now = GetTickCount();
            if (now - g_lastMs >= 1000UL) {
                g_fps = g_frames;
                g_frames = 0;
                g_lastMs = now;
            }
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_window(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER);
        if (g_jitCsSel) { FreeSelector(g_jitCsSel); g_jitCsSel = 0; }
        if (g_hJitMem)  { GlobalUnlock(g_hJitMem); GlobalFree(g_hJitMem); }
        if (g_hFb)      { GlobalUnlock(g_hFb);     GlobalFree(g_hFb); }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;

    (void)lpCmdLine;
    g_hInst = hInst;
    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInst;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = "SHADE92Class";
        if (!RegisterClass(&wc)) return FALSE;
    }

    hWnd = CreateWindow("SHADE92Class", "SHADE92 - Live 16-bit x86 JIT ShaderToy",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 676, 440,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return FALSE;
    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
