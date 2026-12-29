/*
 * gpt92.c - Genuine 1992 Windows 3.1 Offline Local Transformer LLM (GPT92.EXE)
 *
 * Streams 1 real INT8 Transformer token per WM_TIMER tick with live
 * multi-head causal attention heatmap, top-8 next-token probability bars,
 * live architecture telemetry, and optional PORTMON.386 hit counter.
 *
 * Strictly ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Zero FPU, zero float/double, zero 64-bit ints, zero networking.
 */

#include <windows.h>
#include <string.h>
#include "gpt92eng.h"

/* Optional Ring-0 PORTMON.386 VxD probe (Enhanced Mode only) */
#define PORTMON_ID        0x7A1A
#define PORTMON_SIG       0x504D3130UL
extern int FAR PASCAL CallPmApi(DWORD FAR *pEntry, WORD wFunc, DWORD FAR *pOut4);

/* Window class and control IDs */
#define APP_CLASS         "GPT92WinClass"
#define APP_TITLE         "GPT92 - Offline 16-bit Transformer LLM (INT8, Zero FPU)"

#define ID_BTN_GEN        101
#define ID_BTN_STOP       102
#define ID_BTN_CLEAR      103
#define ID_BTN_P0         110
#define ID_BTN_P1         111
#define ID_BTN_P2         112
#define ID_BTN_TEMP       120
#define ID_BTN_MAX        121
#define ID_BTN_HEAD       122
#define ID_EDIT_PROMPT    201

#define ID_TIMER_GEN      301
#define ID_TIMER_AUTO     302
#define ID_TIMER_PM       303

/* Generation state machine */
#define ST_IDLE           0
#define ST_PREFILL        1
#define ST_GEN            2
#define ST_DONE           3
#define ST_STOPPED        4
#define ST_ERROR          5

/* Capacities (all big arrays live in GlobalAlloc far segments) */
#define MAX_SEQ_CAP       64
#define MAX_LH_SLOTS      32
#define MAX_PROMPT_IDS    48
#define MAX_TOPK_UI       8
#define TEXT_BUF_CAP      4096U
#define MAX_TOK_ENTRIES   128
#define MAX_SPARK         40
#define MAX_TOK_STR       24
#define MAX_HIST_BYTES    (MAX_SEQ_CAP * MAX_SEQ_CAP)

/* Palette indices (0..63 heatmap ramp, 64..83 theme colors) */
#define PAL_HEAT_BASE     0
#define PAL_HEAT_COUNT    64

#define PI_BG             64
#define PI_PANEL          65
#define PI_CARD           66
#define PI_HDR_L          67
#define PI_HDR_R          68
#define PI_GRID           69
#define PI_CYAN           70
#define PI_MINT           71
#define PI_MAGENTA        72
#define PI_AMBER          73
#define PI_CORAL          74
#define PI_WHITE          75
#define PI_LAVENDER       76
#define PI_SLATE          77
#define PI_VIOLET         78
#define PI_BLUE_BAR       79
#define PI_PILL_BG        80
#define PI_TRACK          81
#define PI_BLACK          82
#define PI_SILVER         83
#define PI_DKGRAY         84
#define PI_NAVY_BADGE     85
#define PI_TOTAL          86

/* Color helpers using realized logical palette */
#define C_HEAT(i)         PALETTEINDEX((BYTE)(PAL_HEAT_BASE + (i)))
#define C_BG              PALETTEINDEX(PI_BG)
#define C_PANEL           PALETTEINDEX(PI_PANEL)
#define C_CARD            PALETTEINDEX(PI_CARD)
#define C_HDR_L           PALETTEINDEX(PI_HDR_L)
#define C_HDR_R           PALETTEINDEX(PI_HDR_R)
#define C_GRID            PALETTEINDEX(PI_GRID)
#define C_CYAN            PALETTEINDEX(PI_CYAN)
#define C_MINT            PALETTEINDEX(PI_MINT)
#define C_MAGENTA         PALETTEINDEX(PI_MAGENTA)
#define C_AMBER           PALETTEINDEX(PI_AMBER)
#define C_CORAL           PALETTEINDEX(PI_CORAL)
#define C_WHITE           PALETTEINDEX(PI_WHITE)
#define C_LAVENDER        PALETTEINDEX(PI_LAVENDER)
#define C_SLATE           PALETTEINDEX(PI_SLATE)
#define C_VIOLET          PALETTEINDEX(PI_VIOLET)
#define C_BLUE_BAR        PALETTEINDEX(PI_BLUE_BAR)
#define C_PILL_BG         PALETTEINDEX(PI_PILL_BG)
#define C_TRACK           PALETTEINDEX(PI_TRACK)
#define C_BLACK           PALETTEINDEX(PI_BLACK)
#define C_SILVER          PALETTEINDEX(PI_SILVER)
#define C_DKGRAY          PALETTEINDEX(PI_DKGRAY)
#define C_NAVY_BADGE      PALETTEINDEX(PI_NAVY_BADGE)

/* Token stream entry stored in far memory */
typedef struct TOK_ENTRY_S {
    int id;
    unsigned char is_prompt;
    unsigned char reserved;
    unsigned short off;
    unsigned short len;
    unsigned long ms;
} TOK_ENTRY;

/* Presets */
static const char *g_preset_labels[3] = {
    "Once upon...",
    "The little...",
    "In the mor..."
};

static const char *g_preset_texts[3] = {
    "Once upon a time",
    "The little girl",
    "In the morning"
};

/* Global UI handles */
static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEditPrompt;
static HWND      g_hBtnGen;
static HWND      g_hBtnStop;
static HWND      g_hBtnClear;
static HWND      g_hBtnPreset[3];
static HWND      g_hBtnTemp;
static HWND      g_hBtnMax;
static HWND      g_hBtnHead;

static HPALETTE  g_hPal;
static HFONT     g_hFontUI;
static HFONT     g_hFontBold;
static HFONT     g_hFontMono;
static HFONT     g_hFontSmall;
static HFONT     g_hFontTitle;

/* Offscreen double-buffer for flicker-free neural canvas */
static HDC       g_hdcBack;
static HBITMAP   g_hbmBack;
static HBITMAP   g_hbmOldBack;
static int       g_backW;
static int       g_backH;

/* Dynamic layout metrics (computed from client rect) */
static int       g_cliW;
static int       g_cliH;
static int       g_topBarH;
static int       g_statusH;

/* Far-memory state buffers (zero large DGROUP arrays) */
static HGLOBAL   g_hTextBuf;
static HGLOBAL   g_hTokList;
static HGLOBAL   g_hAttn[MAX_LH_SLOTS];

/* Engine & generation state */
static GPT92_INFO g_info;
static int        g_loaded;
static int        g_state;
static int        g_temp_q8;
static int        g_max_gen;
static int        g_auto_mode;
static int        g_sel_layer;
static int        g_sel_head;
static int        g_n_layers;
static int        g_n_heads;

static char       g_prompt_str[96];
static int        g_prompt_ids[MAX_PROMPT_IDS];
static int        g_prompt_len;
static int        g_prefill_idx;
static int        g_pending_tok;
static int        g_gen_count;
static int        g_tok_count;
static unsigned short g_text_len;
static int        g_last_chosen_id;
static int        g_last_step_num;
static unsigned long g_gen_ms_sum;
static unsigned long g_last_step_ms;
static unsigned long g_spark_ms[MAX_SPARK];
static int        g_spark_count;
static int        g_cursor_phase;

static int        g_top_ids[MAX_TOPK_UI];
static int        g_top_pct[MAX_TOPK_UI];
static char       g_top_str[MAX_TOPK_UI][MAX_TOK_STR];
static int        g_top_count;
static int        g_s0_ids[MAX_TOPK_UI];
static int        g_s0_pct[MAX_TOPK_UI];
static int        g_s0_count;
static int        g_auto_logged;

/* First-char labels for attention axes */
static char       g_axis_ch[MAX_SEQ_CAP];
static int        g_axis_len;

/* Error / status note */
static char       g_status_note[64];

/* Optional PORTMON.386 state */
static int        g_pm_checked;
static int        g_pm_online;
static DWORD      g_pm_entry;
static DWORD      g_pm_hits;

/* ---------- Palette & Helpers ---------- */

static void set_pal_entry(LOGPALETTE FAR *lp, int idx, int r, int g, int b)
{
    lp->palPalEntry[idx].peRed   = (BYTE)r;
    lp->palPalEntry[idx].peGreen = (BYTE)g;
    lp->palPalEntry[idx].peBlue  = (BYTE)b;
    lp->palPalEntry[idx].peFlags = 0;
}

static void build_heatmap_color(int i, int *out_r, int *out_g, int *out_b)
{
    /* 5-stop synthwave plasma ramp over 0..63 */
    static const int stops[6][3] = {
        {  10,  13,  30 },   /* 0: deep midnight obsidian */
        {  38,  20, 108 },   /* 1: electric indigo */
        { 112,  32, 168 },   /* 2: royal violet */
        { 230,  46, 140 },   /* 3: hot magenta */
        { 252, 162,  36 },   /* 4: neon amber */
        { 235, 250, 255 }    /* 5: incandescent ice-white */
    };
    int seg;
    int pos;
    int r0, g0, b0, r1, g1, b1;

    if (i < 0) i = 0;
    if (i > 63) i = 63;
    seg = (i * 5) / 63;
    if (seg >= 5) {
        *out_r = stops[5][0];
        *out_g = stops[5][1];
        *out_b = stops[5][2];
        return;
    }
    pos = (i * 5) - (seg * 63); /* 0..62 */
    r0 = stops[seg][0];     g0 = stops[seg][1];     b0 = stops[seg][2];
    r1 = stops[seg + 1][0]; g1 = stops[seg + 1][1]; b1 = stops[seg + 1][2];
    *out_r = r0 + ((r1 - r0) * pos) / 63;
    *out_g = g0 + ((g1 - g0) * pos) / 63;
    *out_b = b0 + ((b1 - b0) * pos) / 63;
}

static void init_palette(void)
{
    HGLOBAL hLp;
    LOGPALETTE FAR *lp;
    int i;
    int r, g, b;
    DWORD sz;

    sz = (DWORD)sizeof(LOGPALETTE) + (DWORD)(PI_TOTAL * sizeof(PALETTEENTRY));
    hLp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sz);
    if (!hLp) return;
    lp = (LOGPALETTE FAR *)GlobalLock(hLp);
    if (!lp) {
        GlobalFree(hLp);
        return;
    }

    lp->palVersion    = 0x0300;
    lp->palNumEntries = (WORD)PI_TOTAL;

    for (i = 0; i < PAL_HEAT_COUNT; i++) {
        build_heatmap_color(i, &r, &g, &b);
        set_pal_entry(lp, PAL_HEAT_BASE + i, r, g, b);
    }

    set_pal_entry(lp, PI_BG,         11,  14,  29);
    set_pal_entry(lp, PI_PANEL,      17,  22,  43);
    set_pal_entry(lp, PI_CARD,       13,  17,  36);
    set_pal_entry(lp, PI_HDR_L,      27,  38,  84);
    set_pal_entry(lp, PI_HDR_R,      52,  28,  92);
    set_pal_entry(lp, PI_GRID,       34,  46,  80);
    set_pal_entry(lp, PI_CYAN,        0, 240, 255);
    set_pal_entry(lp, PI_MINT,       36, 229, 139);
    set_pal_entry(lp, PI_MAGENTA,   255,  60, 166);
    set_pal_entry(lp, PI_AMBER,     255, 200,  61);
    set_pal_entry(lp, PI_CORAL,     255,  84, 108);
    set_pal_entry(lp, PI_WHITE,     242, 246, 255);
    set_pal_entry(lp, PI_LAVENDER,  196, 206, 240);
    set_pal_entry(lp, PI_SLATE,     116, 130, 172);
    set_pal_entry(lp, PI_VIOLET,    156,  86, 255);
    set_pal_entry(lp, PI_BLUE_BAR,   66, 132, 255);
    set_pal_entry(lp, PI_PILL_BG,    56,  28,  98);
    set_pal_entry(lp, PI_TRACK,      26,  33,  62);
    set_pal_entry(lp, PI_BLACK,       0,   0,   0);
    set_pal_entry(lp, PI_SILVER,    192, 192, 192);
    set_pal_entry(lp, PI_DKGRAY,    128, 128, 128);
    set_pal_entry(lp, PI_NAVY_BADGE, 16,  54,  42);

    g_hPal = CreatePalette(lp);
    GlobalUnlock(hLp);
    GlobalFree(hLp);
}

static void init_fonts(void)
{
    g_hFontUI = CreateFont(
        -11, 0, 0, 0, FW_NORMAL, 0, 0, 0,
        ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, VARIABLE_PITCH | FF_SWISS, "MS Sans Serif");

    g_hFontBold = CreateFont(
        -11, 0, 0, 0, FW_BOLD, 0, 0, 0,
        ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, VARIABLE_PITCH | FF_SWISS, "MS Sans Serif");

    g_hFontTitle = CreateFont(
        -12, 0, 0, 0, FW_BOLD, 0, 0, 0,
        ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Fixedsys");

    g_hFontMono = CreateFont(
        -13, 0, 0, 0, FW_NORMAL, 0, 0, 0,
        ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Courier");

    g_hFontSmall = CreateFont(
        -10, 0, 0, 0, FW_NORMAL, 0, 0, 0,
        ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Terminal");

    if (!g_hFontUI)    g_hFontUI    = (HFONT)GetStockObject(SYSTEM_FONT);
    if (!g_hFontBold)  g_hFontBold  = g_hFontUI;
    if (!g_hFontTitle) g_hFontTitle = g_hFontBold;
    if (!g_hFontMono)  g_hFontMono  = (HFONT)GetStockObject(OEM_FIXED_FONT);
    if (!g_hFontSmall) g_hFontSmall = g_hFontUI;
}

static void fill_solid(HDC hdc, int x1, int y1, int x2, int y2, COLORREF col)
{
    HBRUSH hbr;
    RECT rc;

    if (x2 <= x1 || y2 <= y1) return;
    rc.left   = x1;
    rc.top    = y1;
    rc.right  = x2;
    rc.bottom = y2;
    hbr = CreateSolidBrush(col);
    if (hbr) {
        FillRect(hdc, &rc, hbr);
        DeleteObject(hbr);
    }
}

static void draw_line_col(HDC hdc, int x1, int y1, int x2, int y2, COLORREF col)
{
    HPEN hp, old_p;
    hp = CreatePen(PS_SOLID, 1, col);
    if (!hp) return;
    old_p = (HPEN)SelectObject(hdc, hp);
    MoveTo(hdc, x1, y1);
    LineTo(hdc, x2, y2);
    SelectObject(hdc, old_p);
    DeleteObject(hp);
}

static void draw_rect_border(HDC hdc, int x1, int y1, int x2, int y2, COLORREF col)
{
    HPEN hp, old_p;
    HBRUSH old_b;
    hp = CreatePen(PS_SOLID, 1, col);
    if (!hp) return;
    old_p = (HPEN)SelectObject(hdc, hp);
    old_b = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, x1, y1, x2, y2);
    SelectObject(hdc, old_b);
    SelectObject(hdc, old_p);
    DeleteObject(hp);
}

static void draw_bevel(HDC hdc, int x1, int y1, int x2, int y2, int raised)
{
    COLORREF tl, br;
    tl = raised ? RGB(255, 255, 255) : RGB(128, 128, 128);
    br = raised ? RGB(128, 128, 128) : RGB(255, 255, 255);
    draw_line_col(hdc, x1, y1, x2 - 1, y1, tl);
    draw_line_col(hdc, x1, y1, x1, y2 - 1, tl);
    draw_line_col(hdc, x1, y2 - 1, x2, y2 - 1, br);
    draw_line_col(hdc, x2 - 1, y1, x2 - 1, y2, br);
}

static void draw_text_at(HDC hdc, int x, int y, COLORREF col, HFONT hf, const char *s)
{
    HFONT old_f;
    old_f = (HFONT)SelectObject(hdc, hf);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, col);
    TextOut(hdc, x, y, (LPSTR)s, lstrlen((LPSTR)s));
    SelectObject(hdc, old_f);
}

static void draw_text_right(HDC hdc, int rx, int y, COLORREF col, HFONT hf, const char *s)
{
    HFONT old_f;
    DWORD ext;
    int tw;
    old_f = (HFONT)SelectObject(hdc, hf);
    ext = GetTextExtent(hdc, (LPSTR)s, lstrlen((LPSTR)s));
    tw = LOWORD(ext);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, col);
    TextOut(hdc, rx - tw, y, (LPSTR)s, lstrlen((LPSTR)s));
    SelectObject(hdc, old_f);
}

static void format_commas(unsigned long val, char *out)
{
    char tmp[24];
    int n, i, j, c;

    if (val == 0UL) {
        lstrcpy((LPSTR)out, "0");
        return;
    }
    n = 0;
    while (val > 0UL && n < 20) {
        tmp[n++] = (char)('0' + (int)(val % 10UL));
        val /= 10UL;
    }
    j = 0;
    c = 0;
    for (i = 0; i < n; i++) {
        if (c == 3) {
            out[j++] = ',';
            c = 0;
        }
        out[j++] = tmp[i];
        c++;
    }
    out[j] = '\0';
    /* reverse */
    for (i = 0, c = j - 1; i < c; i++, c--) {
        char t = out[i];
        out[i] = out[c];
        out[c] = t;
    }
}

static void format_tok_display(const char *raw, char *out, int out_sz)
{
    int i, j;
    unsigned char ch;

    j = 0;
    for (i = 0; raw[i] != '\0' && j + 2 < out_sz; i++) {
        ch = (unsigned char)raw[i];
        if (ch == ' ') {
            out[j++] = (char)0xB7; /* middle dot in Win1252 */
        } else if (ch == '\n') {
            if (j + 3 >= out_sz) break;
            out[j++] = '\\';
            out[j++] = 'n';
        } else if (ch == '\r') {
            if (j + 3 >= out_sz) break;
            out[j++] = '\\';
            out[j++] = 'r';
        } else if (ch == '\t') {
            if (j + 3 >= out_sz) break;
            out[j++] = '\\';
            out[j++] = 't';
        } else if (ch < 32 || ch >= 127) {
            out[j++] = '.';
        } else {
            out[j++] = (char)ch;
        }
    }
    out[j] = '\0';
}

static int ci_contains(const char *hay, const char *needle)
{
    int i, j;
    char a, b;

    if (!hay || !needle || !needle[0]) return 0;
    for (i = 0; hay[i] != '\0'; i++) {
        for (j = 0; needle[j] != '\0'; j++) {
            a = hay[i + j];
            b = needle[j];
            if (a == '\0') return 0;
            if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
            if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
            if (a != b) break;
        }
        if (needle[j] == '\0') return 1;
    }
    return 0;
}

/* ---------- PORTMON.386 Probe (graceful N/A in Standard Mode) ---------- */

static DWORD get_vxd_pm_api(WORD wDevId)
{
    WORD lo, hi;
    lo = 0;
    hi = 0;
    _asm {
        mov ax, 1684h
        mov bx, wDevId
        xor di, di
        mov es, di
        int 2Fh
        mov lo, di
        mov hi, es
    }
    return MAKELONG(lo, hi);
}

static void probe_portmon(void)
{
    DWORD wf;
    DWORD out4[4];

    wf = GetWinFlags();
    if (!g_pm_checked) {
        g_pm_checked = 1;
        if (wf & WF_ENHANCED) {
            g_pm_entry = get_vxd_pm_api(PORTMON_ID);
        } else {
            g_pm_entry = 0;
        }
    }
    g_pm_online = 0;
    g_pm_hits = 0;
    if ((wf & WF_ENHANCED) && g_pm_entry != 0UL) {
        out4[0] = out4[1] = out4[2] = out4[3] = 0;
        if (CallPmApi((DWORD FAR *)g_pm_entry, 2, (DWORD FAR *)out4) &&
            out4[0] == PORTMON_SIG) {
            g_pm_online = 1;
            g_pm_hits = out4[2];
        }
    }
}

/* ---------- Far Memory Allocation ---------- */

static int alloc_app_buffers(void)
{
    int i;

    g_hTextBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)TEXT_BUF_CAP);
    g_hTokList = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                             (DWORD)(MAX_TOK_ENTRIES * sizeof(TOK_ENTRY)));
    if (!g_hTextBuf || !g_hTokList) return 0;

    for (i = 0; i < MAX_LH_SLOTS; i++) {
        g_hAttn[i] = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                                 (DWORD)MAX_HIST_BYTES);
    }
    return 1;
}

static void free_app_buffers(void)
{
    int i;

    if (g_hTextBuf) { GlobalFree(g_hTextBuf); g_hTextBuf = NULL; }
    if (g_hTokList) { GlobalFree(g_hTokList); g_hTokList = NULL; }
    for (i = 0; i < MAX_LH_SLOTS; i++) {
        if (g_hAttn[i]) { GlobalFree(g_hAttn[i]); g_hAttn[i] = NULL; }
    }
}

static void clear_attn_hist(void)
{
    int i;
    BYTE FAR *p;
    unsigned int k;

    for (i = 0; i < MAX_LH_SLOTS; i++) {
        if (!g_hAttn[i]) continue;
        p = (BYTE FAR *)GlobalLock(g_hAttn[i]);
        if (p) {
            for (k = 0; k < (unsigned int)MAX_HIST_BYTES; k++) {
                p[k] = 0;
            }
            GlobalUnlock(g_hAttn[i]);
        }
    }
    g_axis_len = 0;
}

static void clear_output(void)
{
    char FAR *tb;
    g_tok_count = 0;
    g_text_len = 0;
    g_gen_count = 0;
    g_gen_ms_sum = 0;
    g_last_step_ms = 0;
    g_last_chosen_id = -1;
    g_last_step_num = 0;
    g_spark_count = 0;
    g_top_count = 0;
    g_s0_count = 0;
    g_auto_logged = 0;
    g_prefill_idx = 0;
    g_prompt_len = 0;
    g_pending_tok = -1;

    if (g_hTextBuf) {
        tb = (char FAR *)GlobalLock(g_hTextBuf);
        if (tb) {
            tb[0] = '\0';
            GlobalUnlock(g_hTextBuf);
        }
    }
    clear_attn_hist();
}

static void append_token_entry(int tok_id, int is_prompt, unsigned long ms)
{
    char piece[48];
    int plen;
    int i;
    char FAR *tb;
    TOK_ENTRY FAR *te;
    unsigned short off;
    char disp[4];

    if (tok_id < 0) return;
    plen = gpt92_decode_tok(tok_id, piece, sizeof(piece));
    if (plen < 0) plen = 0;
    piece[plen] = '\0';

    if (g_axis_len < MAX_SEQ_CAP) {
        format_tok_display(piece, disp, sizeof(disp));
        g_axis_ch[g_axis_len] = disp[0] ? disp[0] : '.';
        g_axis_len++;
    }

    if (!g_hTextBuf || !g_hTokList) return;
    if (g_tok_count >= MAX_TOK_ENTRIES) return;
    if ((unsigned int)g_text_len + (unsigned int)plen + 1U >= TEXT_BUF_CAP) return;

    off = g_text_len;
    tb = (char FAR *)GlobalLock(g_hTextBuf);
    if (tb) {
        for (i = 0; i < plen; i++) {
            tb[off + i] = piece[i];
        }
        tb[off + plen] = '\0';
        GlobalUnlock(g_hTextBuf);
    }
    g_text_len = (unsigned short)(off + (unsigned short)plen);

    te = (TOK_ENTRY FAR *)GlobalLock(g_hTokList);
    if (te) {
        te[g_tok_count].id        = tok_id;
        te[g_tok_count].is_prompt = (unsigned char)(is_prompt ? 1 : 0);
        te[g_tok_count].reserved  = 0;
        te[g_tok_count].off       = off;
        te[g_tok_count].len       = (unsigned short)plen;
        te[g_tok_count].ms        = ms;
        GlobalUnlock(g_hTokList);
    }
    g_tok_count++;
}

static void record_attn_row(void)
{
    int l, h, slot, row_idx, wlen, c;
    int row_vals[MAX_SEQ_CAP];
    BYTE FAR *mat;

    gpt92_get_info(&g_info);
    row_idx = g_info.attn_pos - 1;
    if (row_idx < 0 || row_idx >= MAX_SEQ_CAP) return;

    for (l = 0; l < g_n_layers && l < 6; l++) {
        for (h = 0; h < g_n_heads && h < 8; h++) {
            slot = l * g_n_heads + h;
            if (slot >= MAX_LH_SLOTS || !g_hAttn[slot]) continue;
            wlen = gpt92_get_attn(l, h, row_vals, MAX_SEQ_CAP);
            if (wlen <= 0) continue;
            mat = (BYTE FAR *)GlobalLock(g_hAttn[slot]);
            if (mat) {
                for (c = 0; c < wlen && c < MAX_SEQ_CAP; c++) {
                    int v = row_vals[c];
                    if (v < 0) v = 0;
                    if (v > 255) v = 255;
                    mat[row_idx * MAX_SEQ_CAP + c] = (BYTE)v;
                }
                GlobalUnlock(g_hAttn[slot]);
            }
        }
    }
}

/* ---------- Model Loading & Path Resolution ---------- */

static void build_sibling_path(const char *fname, char *out, int out_sz)
{
    char mod[160];
    int len, i, last_sep;

    len = GetModuleFileName(g_hInst, (LPSTR)mod, sizeof(mod) - 1);
    mod[len] = '\0';
    last_sep = -1;
    for (i = 0; i < len; i++) {
        if (mod[i] == '\\' || mod[i] == '/' || mod[i] == ':') last_sep = i;
    }
    if (last_sep >= 0 && last_sep + 1 + lstrlen((LPSTR)fname) < out_sz) {
        for (i = 0; i <= last_sep; i++) out[i] = mod[i];
        lstrcpy((LPSTR)(out + last_sep + 1), (LPSTR)fname);
    } else {
        lstrcpy((LPSTR)out, (LPSTR)fname);
    }
}

static void update_head_btn_label(void)
{
    char buf[24];
    if (!g_hBtnHead) return;
    wsprintf((LPSTR)buf, (LPSTR)"L%d H%d", g_sel_layer, g_sel_head);
    SetWindowText(g_hBtnHead, (LPSTR)buf);
}

static void try_load_model(void)
{
    char mod_path[160];
    char tok_path[160];

    build_sibling_path("GPT92.MOD", mod_path, sizeof(mod_path));
    build_sibling_path("GPT92.TOK", tok_path, sizeof(tok_path));

    g_loaded = gpt92_load(mod_path, tok_path);
    if (!g_loaded) {
        g_loaded = gpt92_load("GPT92.MOD", "GPT92.TOK");
    }

    gpt92_get_info(&g_info);
    if (g_loaded && g_info.loaded) {
        g_n_layers = (g_info.layers > 0 && g_info.layers <= 6) ? g_info.layers : 1;
        g_n_heads  = (g_info.heads > 0  && g_info.heads <= 8)  ? g_info.heads  : 1;
        if (g_n_layers * g_n_heads > MAX_LH_SLOTS) {
            g_n_heads = MAX_LH_SLOTS / g_n_layers;
            if (g_n_heads < 1) g_n_heads = 1;
        }
        g_sel_layer = g_n_layers - 1;
        g_sel_head  = 0;
        g_state = ST_IDLE;
        lstrcpy((LPSTR)g_status_note, (LPSTR)"Model ready");
    } else {
        g_n_layers = 1;
        g_n_heads  = 1;
        g_sel_layer = 0;
        g_sel_head  = 0;
        g_state = ST_ERROR;
        wsprintf((LPSTR)g_status_note, (LPSTR)"Load error: %s",
                 (LPSTR)(gpt92_get_err()[0] ? gpt92_get_err() : "missing GPT92.MOD"));
    }
    update_head_btn_label();
}

/* ---------- Generation Control ---------- */

static void update_buttons(void)
{
    int running;
    running = (g_state == ST_PREFILL || g_state == ST_GEN);
    if (g_hBtnGen)   EnableWindow(g_hBtnGen,   g_loaded && !running);
    if (g_hBtnStop)  EnableWindow(g_hBtnStop,  running);
    if (g_hBtnClear) EnableWindow(g_hBtnClear, !running);
}

static void start_generation(void)
{
    char buf[96];
    int n;

    if (!g_loaded) {
        try_load_model();
        if (!g_loaded) {
            InvalidateRect(g_hWnd, NULL, FALSE);
            return;
        }
    }

    if (g_state == ST_PREFILL || g_state == ST_GEN) {
        KillTimer(g_hWnd, ID_TIMER_GEN);
    }

    GetWindowText(g_hEditPrompt, (LPSTR)buf, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    if (buf[0] == '\0') {
        lstrcpy((LPSTR)buf, (LPSTR)g_preset_texts[0]);
        SetWindowText(g_hEditPrompt, (LPSTR)buf);
    }

    lstrcpy((LPSTR)g_prompt_str, (LPSTR)buf);
    clear_output();
    gpt92_reset();
    gpt92_seed_rng(GetTickCount() ^ 0x19920406UL);

    n = gpt92_encode(g_prompt_str, g_prompt_ids, MAX_PROMPT_IDS);
    if (n <= 0) {
        g_state = ST_ERROR;
        lstrcpy((LPSTR)g_status_note, (LPSTR)"Prompt encoded to 0 tokens");
        update_buttons();
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    g_prompt_len  = n;
    g_prefill_idx = 0;
    g_state       = ST_PREFILL;
    lstrcpy((LPSTR)g_status_note, (LPSTR)"Prefilling prompt...");
    update_buttons();
    SetTimer(g_hWnd, ID_TIMER_GEN, 15, NULL);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void stop_generation(void)
{
    if (g_state == ST_PREFILL || g_state == ST_GEN) {
        KillTimer(g_hWnd, ID_TIMER_GEN);
        g_state = ST_STOPPED;
        lstrcpy((LPSTR)g_status_note, (LPSTR)"Stopped");
        update_buttons();
        InvalidateRect(g_hWnd, NULL, FALSE);
    }
}

static void do_clear(void)
{
    if (g_state == ST_PREFILL || g_state == ST_GEN) {
        KillTimer(g_hWnd, ID_TIMER_GEN);
    }
    clear_output();
    if (g_loaded) {
        gpt92_reset();
        gpt92_get_info(&g_info);
        g_state = ST_IDLE;
        lstrcpy((LPSTR)g_status_note, (LPSTR)"Ready");
    }
    update_buttons();
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void write_auto_log(void)
{
    HFILE hf;
    char line[512];
    char num[24];
    int i, len;
    TOK_ENTRY FAR *te;
    char FAR *tb;

    if (!g_auto_mode || g_auto_logged) return;
    g_auto_logged = 1;

    hf = _lcreat((LPSTR)"C:\\LOGS\\GPT92.LOG", 0);
    if (hf == HFILE_ERROR) return;

    wsprintf((LPSTR)line, (LPSTR)"PROMPT=%s\r\n", (LPSTR)g_prompt_str);
    _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));

    lstrcpy((LPSTR)line, (LPSTR)"PROMPT_IDS=");
    for (i = 0; i < g_prompt_len; i++) {
        wsprintf((LPSTR)num, (LPSTR)"%s%d", (LPSTR)(i ? "," : ""), g_prompt_ids[i]);
        if (lstrlen((LPSTR)line) + lstrlen((LPSTR)num) < (int)sizeof(line) - 4) {
            lstrcat((LPSTR)line, (LPSTR)num);
        }
    }
    lstrcat((LPSTR)line, (LPSTR)"\r\n");
    _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));

    lstrcpy((LPSTR)line, (LPSTR)"STEP0_TOP8=");
    for (i = 0; i < g_s0_count && i < MAX_TOPK_UI; i++) {
        wsprintf((LPSTR)num, (LPSTR)"%s%d:%d%%", (LPSTR)(i ? "," : ""),
                 g_s0_ids[i], g_s0_pct[i]);
        if (lstrlen((LPSTR)line) + lstrlen((LPSTR)num) < (int)sizeof(line) - 4) {
            lstrcat((LPSTR)line, (LPSTR)num);
        }
    }
    lstrcat((LPSTR)line, (LPSTR)"\r\n");
    _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));

    lstrcpy((LPSTR)line, (LPSTR)"GEN_IDS=");
    if (g_hTokList && g_tok_count > 0) {
        int first = 1;
        te = (TOK_ENTRY FAR *)GlobalLock(g_hTokList);
        if (te) {
            for (i = 0; i < g_tok_count; i++) {
                if (!te[i].is_prompt) {
                    wsprintf((LPSTR)num, (LPSTR)"%s%d",
                             (LPSTR)(first ? "" : ","), te[i].id);
                    first = 0;
                    if (lstrlen((LPSTR)line) + lstrlen((LPSTR)num) < (int)sizeof(line) - 4) {
                        lstrcat((LPSTR)line, (LPSTR)num);
                    }
                }
            }
            GlobalUnlock(g_hTokList);
        }
    }
    lstrcat((LPSTR)line, (LPSTR)"\r\n");
    _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));

    _lwrite(hf, (LPSTR)"TEXT=", 5);
    if (g_hTextBuf && g_text_len > 0) {
        tb = (char FAR *)GlobalLock(g_hTextBuf);
        if (tb) {
            len = (int)g_text_len;
            _lwrite(hf, tb, len);
            GlobalUnlock(g_hTextBuf);
        }
    }
    _lwrite(hf, (LPSTR)"\r\n", 2);

    wsprintf((LPSTR)line,
             (LPSTR)"KV=%d/%d\r\nGEN_COUNT=%d\r\nMS_TOTAL=%lu\r\nKERNEL=%s\r\nPM386=",
             g_info.kv_pos, g_info.seq_len, g_gen_count, g_gen_ms_sum,
             (LPSTR)(g_info.kernel_name[0] ? g_info.kernel_name : "UNKNOWN"));
    _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));
    if (g_pm_online) {
        wsprintf((LPSTR)line, (LPSTR)"%lu\r\n", g_pm_hits);
    } else {
        lstrcpy((LPSTR)line, (LPSTR)"N/A\r\n");
    }
    _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));
    _lclose(hf);
}

static void capture_topk(void)
{
    int i;
    char raw[40];

    for (i = 0; i < g_top_count && i < MAX_TOPK_UI; i++) {
        if (gpt92_decode_tok(g_top_ids[i], raw, sizeof(raw)) >= 0) {
            format_tok_display(raw, g_top_str[i], MAX_TOK_STR);
        } else {
            wsprintf((LPSTR)g_top_str[i], (LPSTR)"#%d", g_top_ids[i]);
        }
    }
}

static void step_one_token(void)
{
    int next_tok;
    int cur_tok;
    int is_last_prefill;
    unsigned long ms;
    unsigned long t0, t1;
    int i;
    int k_out;

    if (g_state != ST_PREFILL && g_state != ST_GEN) {
        KillTimer(g_hWnd, ID_TIMER_GEN);
        return;
    }

    if (g_state == ST_PREFILL) {
        cur_tok = g_prompt_ids[g_prefill_idx];
        is_last_prefill = (g_prefill_idx == g_prompt_len - 1);
        if (is_last_prefill) {
            for (i = 0; i < MAX_TOPK_UI; i++) {
                g_top_ids[i] = -1;
                g_top_pct[i] = 0;
            }
        }
        t0 = GetTickCount();
        ms = 0;
        if (is_last_prefill) {
            next_tok = gpt92_step(cur_tok, g_top_ids, g_top_pct,
                                  MAX_TOPK_UI, g_temp_q8, &ms);
        } else {
            next_tok = gpt92_step(cur_tok, NULL, NULL, 0,
                                  GPT92_TEMP_GREEDY, &ms);
        }
        t1 = GetTickCount();
        if (ms == 0UL && t1 >= t0) ms = t1 - t0;
        gpt92_get_info(&g_info);

        append_token_entry(cur_tok, 1, ms);
        record_attn_row();
        if (g_spark_count < MAX_SPARK) {
            g_spark_ms[g_spark_count++] = ms;
        } else {
            for (i = 1; i < MAX_SPARK; i++) g_spark_ms[i - 1] = g_spark_ms[i];
            g_spark_ms[MAX_SPARK - 1] = ms;
        }

        g_prefill_idx++;
        if (is_last_prefill) {
            k_out = 0;
            for (i = 0; i < MAX_TOPK_UI; i++) {
                if (g_top_ids[i] >= 0) k_out++;
            }
            g_top_count = k_out;
            capture_topk();
            g_s0_count = k_out;
            for (i = 0; i < MAX_TOPK_UI; i++) {
                g_s0_ids[i] = g_top_ids[i];
                g_s0_pct[i] = g_top_pct[i];
            }

            g_last_step_ms   = ms;
            g_gen_ms_sum    += ms;
            g_last_chosen_id = next_tok;
            g_last_step_num  = g_info.kv_pos;

            if (next_tok < 0 || g_info.kv_pos >= g_info.seq_len) {
                KillTimer(g_hWnd, ID_TIMER_GEN);
                g_state = ST_DONE;
                lstrcpy((LPSTR)g_status_note, (LPSTR)"Context complete");
                update_buttons();
                write_auto_log();
            } else {
                append_token_entry(next_tok, 0, ms);
                g_gen_count++;
                g_pending_tok = next_tok;
                if (g_gen_count >= g_max_gen) {
                    KillTimer(g_hWnd, ID_TIMER_GEN);
                    g_state = ST_DONE;
                    lstrcpy((LPSTR)g_status_note, (LPSTR)"Done");
                    update_buttons();
                    write_auto_log();
                } else {
                    g_state = ST_GEN;
                    lstrcpy((LPSTR)g_status_note, (LPSTR)"Streaming tokens...");
                }
            }
        }
    } else {
        /* ST_GEN: 1 real generated token per WM_TIMER tick */
        cur_tok = g_pending_tok;
        for (i = 0; i < MAX_TOPK_UI; i++) {
            g_top_ids[i] = -1;
            g_top_pct[i] = 0;
        }
        t0 = GetTickCount();
        ms = 0;
        next_tok = gpt92_step(cur_tok, g_top_ids, g_top_pct,
                              MAX_TOPK_UI, g_temp_q8, &ms);
        t1 = GetTickCount();
        if (ms == 0UL && t1 >= t0) ms = t1 - t0;
        gpt92_get_info(&g_info);

        record_attn_row();
        k_out = 0;
        for (i = 0; i < MAX_TOPK_UI; i++) {
            if (g_top_ids[i] >= 0) k_out++;
        }
        g_top_count = k_out;
        capture_topk();

        g_last_step_ms   = ms;
        g_gen_ms_sum    += ms;
        g_last_chosen_id = next_tok;
        g_last_step_num  = g_info.kv_pos;

        if (g_spark_count < MAX_SPARK) {
            g_spark_ms[g_spark_count++] = ms;
        } else {
            for (i = 1; i < MAX_SPARK; i++) g_spark_ms[i - 1] = g_spark_ms[i];
            g_spark_ms[MAX_SPARK - 1] = ms;
        }

        if (next_tok < 0 || g_info.kv_pos >= g_info.seq_len) {
            KillTimer(g_hWnd, ID_TIMER_GEN);
            g_state = ST_DONE;
            lstrcpy((LPSTR)g_status_note, (LPSTR)"Context complete");
            update_buttons();
            write_auto_log();
        } else {
            append_token_entry(next_tok, 0, ms);
            g_gen_count++;
            g_pending_tok = next_tok;
            if (g_gen_count >= g_max_gen) {
                KillTimer(g_hWnd, ID_TIMER_GEN);
                g_state = ST_DONE;
                lstrcpy((LPSTR)g_status_note, (LPSTR)"Done");
                update_buttons();
                write_auto_log();
            }
        }
    }

    g_cursor_phase ^= 1;
    gpt92_get_info(&g_info);
    probe_portmon();
    InvalidateRect(g_hWnd, NULL, FALSE);
}

/* ---------- Neural Canvas Drawing Helpers ---------- */

static void draw_panel_header(HDC hdc, int x1, int y1, int x2, int y2,
                              COLORREF bg, COLORREF accent,
                              const char *title, const char *badge)
{
    fill_solid(hdc, x1, y1, x2, y2, bg);
    fill_solid(hdc, x1, y1, x1 + 4, y2, accent);
    draw_line_col(hdc, x1, y2 - 1, x2, y2 - 1, C_GRID);
    draw_text_at(hdc, x1 + 10, y1 + 4, C_WHITE, g_hFontBold, title);
    if (badge && badge[0]) {
        draw_text_right(hdc, x2 - 8, y1 + 5, accent, g_hFontUI, badge);
    }
}

static void draw_left_console(HDC hdc, int x1, int y1, int x2, int y2)
{
    const char *st_label;
    COLORREF st_col;
    char hdr_buf[48];
    char prompt_line[128];
    char piece[48];
    char FAR *tb;
    TOK_ENTRY FAR *te;
    int px, py, max_w, line_h;
    int tx1, ty1, tx2, ty2;
    int tape_y1, i, j, ch_start;
    int start_idx, chip_x;
    unsigned long max_spark, sv;
    int bar_x, bar_w, bh, sp_x1, sp_y1, sp_x2, sp_y2;

    fill_solid(hdc, x1, y1, x2, y2, C_CARD);
    draw_rect_border(hdc, x1, y1, x2, y2, C_GRID);

    switch (g_state) {
        case ST_PREFILL: st_label = "PREFILL"; st_col = C_AMBER;   break;
        case ST_GEN:     st_label = "STREAM";  st_col = C_MINT;    break;
        case ST_DONE:    st_label = "DONE";    st_col = C_CYAN;    break;
        case ST_STOPPED: st_label = "STOPPED"; st_col = C_CORAL;   break;
        case ST_ERROR:   st_label = "ERROR";   st_col = C_CORAL;   break;
        default:         st_label = "READY";   st_col = C_SLATE;   break;
    }
    wsprintf((LPSTR)hdr_buf, (LPSTR)"%s", (LPSTR)st_label);
    draw_panel_header(hdc, x1 + 1, y1 + 1, x2 - 1, y1 + 23,
                      C_HDR_L, st_col, "GPT92 OUTPUT STREAM", hdr_buf);

    /* Prompt echo strip */
    fill_solid(hdc, x1 + 1, y1 + 23, x2 - 1, y1 + 49, C_PANEL);
    draw_line_col(hdc, x1 + 1, y1 + 49, x2 - 1, y1 + 49, C_GRID);
    if (g_prompt_str[0]) {
        char pdisp[44];
        int pi;
        for (pi = 0; pi < 38 && g_prompt_str[pi] != '\0'; pi++) {
            pdisp[pi] = g_prompt_str[pi];
        }
        if (g_prompt_str[pi] != '\0' && pi >= 3) {
            pdisp[pi - 3] = '.'; pdisp[pi - 2] = '.'; pdisp[pi - 1] = '.';
        }
        pdisp[pi] = '\0';
        wsprintf((LPSTR)prompt_line, (LPSTR)"PROMPT (%d tok): \"%s\"",
                 g_prompt_len, (LPSTR)pdisp);
    } else {
        wsprintf((LPSTR)prompt_line, (LPSTR)"PROMPT: click Generate or a preset chip");
    }
    draw_text_at(hdc, x1 + 10, y1 + 30, C_CYAN, g_hFontUI, prompt_line);

    /* Main generated text area */
    tx1 = x1 + 10;
    ty1 = y1 + 58;
    tx2 = x2 - 10;
    tape_y1 = y2 - 86;
    ty2 = tape_y1 - 8;
    max_w = tx2 - tx1 - 4;
    line_h = 18;

    px = tx1;
    py = ty1;

    if (g_tok_count == 0) {
        draw_text_at(hdc, tx1 + 6, ty1 + 14, C_SLATE, g_hFontMono,
                     "100% offline local Transformer.");
        draw_text_at(hdc, tx1 + 6, ty1 + 34, C_SLATE, g_hFontMono,
                     "Zero FPU. Zero cloud. Zero network.");
        draw_text_at(hdc, tx1 + 6, ty1 + 62, C_CYAN, g_hFontUI,
                     "Click [Generate] to stream tokens via WM_TIMER.");
        draw_text_at(hdc, tx1 + 6, ty1 + 80, C_LAVENDER, g_hFontUI,
                     "Right pane renders live causal attention & top-8 bars.");
    } else if (g_hTextBuf && g_hTokList) {
        HFONT old_f;
        old_f = (HFONT)SelectObject(hdc, g_hFontMono);
        SetBkMode(hdc, TRANSPARENT);

        tb = (char FAR *)GlobalLock(g_hTextBuf);
        te = (TOK_ENTRY FAR *)GlobalLock(g_hTokList);
        if (tb && te) {
            for (i = 0; i < g_tok_count; i++) {
                int len = (int)te[i].len;
                unsigned short off = te[i].off;
                int is_p = te[i].is_prompt;
                int is_last = (i == g_tok_count - 1 && !is_p);
                COLORREF tc;
                DWORD ext;
                int pw;

                if (len > 44) len = 44;
                for (j = 0; j < len; j++) {
                    piece[j] = tb[off + j];
                }
                piece[len] = '\0';

                tc = is_p ? C_CYAN : C_WHITE;

                /* Draw segment by segment splitting on newlines */
                ch_start = 0;
                for (j = 0; j <= len; j++) {
                    if (j == len || piece[j] == '\n') {
                        int seg_len = j - ch_start;
                        if (seg_len > 0) {
                            char seg_buf[48];
                            int k;
                            for (k = 0; k < seg_len; k++) {
                                unsigned char c = (unsigned char)piece[ch_start + k];
                                seg_buf[k] = (c == '\r' || c == '\t') ? ' ' : (char)c;
                            }
                            seg_buf[seg_len] = '\0';
                            ext = GetTextExtent(hdc, (LPSTR)seg_buf, seg_len);
                            pw = LOWORD(ext);

                            if (px > tx1 && px + pw > tx1 + max_w) {
                                px = tx1;
                                py += line_h;
                            }
                            if (py + line_h > ty2) break;

                            if (is_last) {
                                fill_solid(hdc, px - 1, py - 1,
                                           px + pw + 2, py + line_h - 2,
                                           C_PILL_BG);
                                draw_rect_border(hdc, px - 1, py - 1,
                                                 px + pw + 2, py + line_h - 2,
                                                 C_MAGENTA);
                                tc = C_AMBER;
                            }
                            SetTextColor(hdc, tc);
                            TextOut(hdc, px, py, (LPSTR)seg_buf, seg_len);
                            px += pw;
                        }
                        if (j < len && piece[j] == '\n') {
                            px = tx1;
                            py += line_h;
                            ch_start = j + 1;
                        }
                    }
                }
                if (py + line_h > ty2) break;
            }
            GlobalUnlock(g_hTokList);
            GlobalUnlock(g_hTextBuf);
        } else {
            if (tb) GlobalUnlock(g_hTextBuf);
            if (te) GlobalUnlock(g_hTokList);
        }

        /* Blinking cursor during generation */
        if ((g_state == ST_GEN || g_state == ST_PREFILL) && g_cursor_phase &&
            py + line_h <= ty2) {
            fill_solid(hdc, px + 2, py + 1, px + 9, py + line_h - 4, C_MINT);
        }
        SelectObject(hdc, old_f);
    }

    /* Bottom sub-panel: Token Tape + Step Latency Sparkline */
    fill_solid(hdc, x1 + 1, tape_y1, x2 - 1, y2 - 1, C_PANEL);
    draw_line_col(hdc, x1 + 1, tape_y1, x2 - 1, tape_y1, C_GRID);
    draw_text_at(hdc, x1 + 8, tape_y1 + 4, C_SLATE, g_hFontUI,
                 "TOKEN TAPE (LATEST)");
    draw_text_right(hdc, x2 - 8, tape_y1 + 4, C_SLATE, g_hFontUI,
                    "STEP MS SPARKLINE");

    /* Token ID chips */
    chip_x = x1 + 8;
    if (g_hTokList && g_tok_count > 0) {
        te = (TOK_ENTRY FAR *)GlobalLock(g_hTokList);
        if (te) {
            start_idx = g_tok_count - 9;
            if (start_idx < 0) start_idx = 0;
            for (i = start_idx; i < g_tok_count; i++) {
                char chip[16];
                DWORD cext;
                int cw;
                COLORREF cbg, cfg;

                wsprintf((LPSTR)chip, (LPSTR)"%d", te[i].id);
                {
                    HFONT of = (HFONT)SelectObject(hdc, g_hFontUI);
                    cext = GetTextExtent(hdc, (LPSTR)chip, lstrlen((LPSTR)chip));
                    SelectObject(hdc, of);
                }
                cw = LOWORD(cext) + 10;
                if (chip_x + cw > x1 + 218) break;

                if (te[i].is_prompt) {
                    cbg = C_HDR_L; cfg = C_CYAN;
                } else if (i == g_tok_count - 1) {
                    cbg = C_PILL_BG; cfg = C_AMBER;
                } else {
                    cbg = C_TRACK; cfg = C_LAVENDER;
                }
                fill_solid(hdc, chip_x, tape_y1 + 22, chip_x + cw, tape_y1 + 42, cbg);
                draw_rect_border(hdc, chip_x, tape_y1 + 22, chip_x + cw, tape_y1 + 42,
                                 (i == g_tok_count - 1) ? C_MAGENTA : C_GRID);
                draw_text_at(hdc, chip_x + 5, tape_y1 + 25, cfg, g_hFontUI, chip);
                chip_x += cw + 3;
            }
            GlobalUnlock(g_hTokList);
        }
    } else {
        draw_text_at(hdc, x1 + 8, tape_y1 + 26, C_SLATE, g_hFontUI, "(empty)");
    }

    /* Compact summary beneath tape */
    {
        char sum[64];
        wsprintf((LPSTR)sum, (LPSTR)"P:%d  |  Gen:%d/%d  |  Tot:%d tok",
                 g_prompt_len, g_gen_count, g_max_gen, g_tok_count);
        draw_text_at(hdc, x1 + 8, tape_y1 + 54, C_LAVENDER, g_hFontUI, sum);
    }

    /* Sparkline on right half of bottom strip */
    sp_x1 = x2 - 134;
    sp_y1 = tape_y1 + 22;
    sp_x2 = x2 - 8;
    sp_y2 = y2 - 8;
    fill_solid(hdc, sp_x1, sp_y1, sp_x2, sp_y2, C_CARD);
    draw_rect_border(hdc, sp_x1, sp_y1, sp_x2, sp_y2, C_GRID);

    if (g_spark_count > 0) {
        max_spark = 1UL;
        for (i = 0; i < g_spark_count; i++) {
            if (g_spark_ms[i] > max_spark) max_spark = g_spark_ms[i];
        }
        bar_w = (sp_x2 - sp_x1 - 4) / MAX_SPARK;
        if (bar_w < 2) bar_w = 2;
        for (i = 0; i < g_spark_count; i++) {
            sv = g_spark_ms[i];
            bh = (int)((sv * (unsigned long)(sp_y2 - sp_y1 - 6)) / max_spark);
            if (bh < 2 && sv > 0UL) bh = 2;
            bar_x = sp_x1 + 2 + i * bar_w;
            if (bar_x + bar_w > sp_x2 - 1) break;
            fill_solid(hdc, bar_x, sp_y2 - 2 - bh, bar_x + bar_w - 1, sp_y2 - 2,
                       (i == g_spark_count - 1) ? C_AMBER : C_CYAN);
        }
    } else {
        draw_text_at(hdc, sp_x1 + 24, sp_y1 + 20, C_SLATE, g_hFontUI, "no steps");
    }
}

static void draw_attention_card(HDC hdc, int x1, int y1, int x2, int y2)
{
    char badge[40];
    int gx1, gy1, gx2, gy2, gw, gh;
    int n, r, c, slot;
    int cell_x1, cell_y1, cell_x2, cell_y2;
    BYTE FAR *mat;
    int leg_x1, leg_y1, leg_x2, leg_y2, ly, ci;

    fill_solid(hdc, x1, y1, x2, y2, C_CARD);
    draw_rect_border(hdc, x1, y1, x2, y2, C_GRID);

    n = g_info.attn_pos;
    if (n > MAX_SEQ_CAP) n = MAX_SEQ_CAP;

    wsprintf((LPSTR)badge, (LPSTR)"L%d H%d  (%dx%d)", g_sel_layer, g_sel_head, n, n);
    draw_panel_header(hdc, x1 + 1, y1 + 1, x2 - 1, y1 + 23,
                      C_HDR_R, C_MAGENTA, "CAUSAL ATTENTION HEATMAP", badge);

    /* Legend bar on right */
    leg_x1 = x2 - 28;
    leg_x2 = x2 - 14;
    leg_y1 = y1 + 36;
    leg_y2 = y2 - 22;
    for (ly = leg_y1; ly < leg_y2; ly++) {
        long den = (leg_y2 - leg_y1 > 1) ? (long)(leg_y2 - leg_y1 - 1) : 1L;
        ci = (int)(((long)(leg_y2 - 1 - ly) * 63L) / den);
        draw_line_col(hdc, leg_x1, ly, leg_x2, ly, C_HEAT(ci));
    }
    draw_rect_border(hdc, leg_x1 - 1, leg_y1 - 1, leg_x2 + 1, leg_y2 + 1, C_GRID);
    draw_text_at(hdc, leg_x1 - 6, leg_y1 - 13, C_LAVENDER, g_hFontUI, "1.0");
    draw_text_at(hdc, leg_x1 - 4, leg_y2 + 3,  C_SLATE,    g_hFontUI, "0.0");

    /* Heatmap matrix area */
    gx1 = x1 + 22;
    gy1 = y1 + 30;
    gx2 = x2 - 42;
    gy2 = y2 - 20;
    gw = gx2 - gx1;
    gh = gy2 - gy1;

    fill_solid(hdc, gx1, gy1, gx2, gy2, C_BLACK);
    draw_rect_border(hdc, gx1 - 1, gy1 - 1, gx2 + 1, gy2 + 1, C_GRID);

    if (n <= 0) {
        draw_text_at(hdc, gx1 + 52, gy1 + gh / 2 - 10, C_SLATE, g_hFontUI,
                     "Waiting for first forward pass...");
        draw_text_at(hdc, gx1 + 42, gy1 + gh / 2 + 6, C_CYAN, g_hFontUI,
                     "(Real lower-triangular attention weights)");
        return;
    }

    slot = g_sel_layer * g_n_heads + g_sel_head;
    if (slot < 0 || slot >= MAX_LH_SLOTS || !g_hAttn[slot]) return;
    mat = (BYTE FAR *)GlobalLock(g_hAttn[slot]);
    if (!mat) return;

    for (r = 0; r < n; r++) {
        cell_y1 = gy1 + (int)(((long)r * (long)gh) / (long)n);
        cell_y2 = gy1 + (int)(((long)(r + 1) * (long)gh) / (long)n);
        if (cell_y2 <= cell_y1) cell_y2 = cell_y1 + 1;
        for (c = 0; c <= r; c++) {
            int val = (int)mat[r * MAX_SEQ_CAP + c];
            /* mild perceptual lift so subtle causal structure stays clear */
            int idx = (int)(((long)val * 63L) / 255L);
            if (idx < 0) idx = 0;
            if (idx > 63) idx = 63;

            cell_x1 = gx1 + (int)(((long)c * (long)gw) / (long)n);
            cell_x2 = gx1 + (int)(((long)(c + 1) * (long)gw) / (long)n);
            if (cell_x2 <= cell_x1) cell_x2 = cell_x1 + 1;
            fill_solid(hdc, cell_x1, cell_y1, cell_x2, cell_y2, C_HEAT(idx));
        }
        /* Masked future region subtle dark grid */
        if (r + 1 < n && n <= 32) {
            int mx = gx1 + (int)(((long)(r + 1) * (long)gw) / (long)n);
            fill_solid(hdc, mx, cell_y1, gx2, cell_y2, C_BG);
        }
    }
    GlobalUnlock(g_hAttn[slot]);

    /* Highlight latest active query row */
    {
        int ry1 = gy1 + (int)(((long)(n - 1) * (long)gh) / (long)n);
        draw_rect_border(hdc, gx1, ry1, gx2, gy2, C_CYAN);
    }

    /* Axis labels (chars when compact, indices when dense) */
    if (n <= 20) {
        for (c = 0; c < n; c++) {
            char lb[2];
            int cx = gx1 + (int)(((long)c * (long)gw) / (long)n) + (gw / n) / 2 - 3;
            int ry = gy1 + (int)(((long)c * (long)gh) / (long)n) + (gh / n) / 2 - 5;
            lb[0] = (c < g_axis_len) ? g_axis_ch[c] : '.';
            lb[1] = '\0';
            draw_text_at(hdc, cx, gy2 + 3, C_LAVENDER, g_hFontUI, lb);
            if (gh / n >= 8) {
                draw_text_at(hdc, x1 + 8, ry, C_SLATE, g_hFontUI, lb);
            }
        }
    } else {
        char a0[8], a1[8], a2[8];
        wsprintf((LPSTR)a0, (LPSTR)"0");
        wsprintf((LPSTR)a1, (LPSTR)"%d", n / 2);
        wsprintf((LPSTR)a2, (LPSTR)"%d", n - 1);
        draw_text_at(hdc, gx1, gy2 + 3, C_SLATE, g_hFontUI, a0);
        draw_text_at(hdc, gx1 + gw / 2 - 6, gy2 + 3, C_SLATE, g_hFontUI, a1);
        draw_text_right(hdc, gx2, gy2 + 3, C_CYAN, g_hFontUI, a2);
        draw_text_at(hdc, x1 + 6, gy1, C_SLATE, g_hFontUI, a0);
        draw_text_at(hdc, x1 + 4, gy2 - 12, C_CYAN, g_hFontUI, a2);
    }
}

static void draw_topk_card(HDC hdc, int x1, int y1, int x2, int y2)
{
    char badge[32];
    int i, row_y, row_h;
    int bar_x1, bar_x2, bar_max, bw;
    int pct;
    COLORREF bar_col;

    fill_solid(hdc, x1, y1, x2, y2, C_CARD);
    draw_rect_border(hdc, x1, y1, x2, y2, C_GRID);

    if (g_last_step_num > 0) {
        wsprintf((LPSTR)badge, (LPSTR)"step t=%d", g_last_step_num);
    } else {
        wsprintf((LPSTR)badge, (LPSTR)"top 8");
    }
    draw_panel_header(hdc, x1 + 1, y1 + 1, x2 - 1, y1 + 23,
                      C_HDR_L, C_CYAN, "TOP-8 NEXT-TOKEN PROBABILITIES", badge);

    if (g_top_count <= 0) {
        draw_text_at(hdc, x1 + 52, y1 + (y2 - y1) / 2, C_SLATE, g_hFontUI,
                     "Next-token distribution updates live per step.");
        return;
    }

    row_h = (y2 - y1 - 30) / MAX_TOPK_UI;
    if (row_h > 18) row_h = 18;
    if (row_h < 13) row_h = 13;

    bar_x1 = x1 + 114;
    bar_x2 = x2 - 46;
    bar_max = bar_x2 - bar_x1;

    for (i = 0; i < MAX_TOPK_UI && i < g_top_count; i++) {
        char pct_str[12];
        char tok_lbl[30];
        char tok_short[16];
        int ti;
        int is_chosen;

        row_y = y1 + 26 + i * row_h;
        pct = g_top_pct[i];
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        is_chosen = (g_top_ids[i] == g_last_chosen_id);

        if (is_chosen) {
            fill_solid(hdc, x1 + 4, row_y, x2 - 4, row_y + row_h - 1, C_PILL_BG);
        }

        for (ti = 0; ti < 13 && g_top_str[i][ti] != '\0'; ti++) {
            tok_short[ti] = g_top_str[i][ti];
        }
        tok_short[ti] = '\0';
        wsprintf((LPSTR)tok_lbl, (LPSTR)"%s%s",
                 (LPSTR)(is_chosen ? "> " : "  "),
                 (LPSTR)tok_short);
        draw_text_at(hdc, x1 + 8, row_y + 1,
                     is_chosen ? C_AMBER : C_LAVENDER, g_hFontUI, tok_lbl);

        /* Bar background track */
        fill_solid(hdc, bar_x1, row_y + 3, bar_x2, row_y + row_h - 3, C_TRACK);
        bw = (int)(((long)pct * (long)bar_max) / 100L);
        if (bw < 2 && pct > 0) bw = 2;

        if (is_chosen)       bar_col = C_MINT;
        else if (i == 0)     bar_col = C_CYAN;
        else if (i == 1)     bar_col = C_VIOLET;
        else if (i == 2)     bar_col = C_MAGENTA;
        else                 bar_col = C_BLUE_BAR;

        if (bw > 0) {
            fill_solid(hdc, bar_x1, row_y + 3, bar_x1 + bw, row_y + row_h - 3, bar_col);
        }

        wsprintf((LPSTR)pct_str, (LPSTR)"%d%%", pct);
        draw_text_right(hdc, x2 - 8, row_y + 1,
                        is_chosen ? C_MINT : C_WHITE, g_hFontUI, pct_str);
    }
}

static void draw_arch_card(HDC hdc, int x1, int y1, int x2, int y2)
{
    int cw, ch, gx, gy, i;
    char v_params[32], v_arch[32], v_vocab[32];
    char v_wbytes[32], v_kv[32], v_speed[32];
    char pbuf[24];
    const char *labels[6];
    const char *vals[6];
    COLORREF cols[6];
    unsigned long kb;
    unsigned long tps_x100;
    unsigned long ms_avg;

    fill_solid(hdc, x1, y1, x2, y2, C_CARD);
    draw_rect_border(hdc, x1, y1, x2, y2, C_GRID);
    draw_panel_header(hdc, x1 + 1, y1 + 1, x2 - 1, y1 + 21,
                      C_HDR_L, C_MINT, "MODEL ARCHITECTURE", "INT8 / 0 FPU");

    if (g_loaded && g_info.loaded) {
        format_commas(g_info.params, pbuf);
        wsprintf((LPSTR)v_params, (LPSTR)"%s", (LPSTR)pbuf);
        wsprintf((LPSTR)v_arch,   (LPSTR)"%dL / %dD / %dH",
                 g_info.layers, g_info.dim, g_info.heads);
        wsprintf((LPSTR)v_vocab,  (LPSTR)"%d / %d",
                 g_info.vocab, g_info.seq_len);

        kb = (g_info.weights_bytes + 512UL) / 1024UL;
        if (kb > 0UL) {
            wsprintf((LPSTR)v_wbytes, (LPSTR)"%lu KB (%d-bit)", kb, g_info.quant_bits);
        } else {
            wsprintf((LPSTR)v_wbytes, (LPSTR)"%lu B (%d-bit)",
                     g_info.weights_bytes, g_info.quant_bits);
        }

        wsprintf((LPSTR)v_kv, (LPSTR)"%d / %d", g_info.kv_pos, g_info.seq_len);

        if (g_gen_count > 0 && g_gen_ms_sum > 0UL) {
            tps_x100 = ((unsigned long)g_gen_count * 100000UL) / g_gen_ms_sum;
            ms_avg = g_gen_ms_sum / (unsigned long)g_gen_count;
            wsprintf((LPSTR)v_speed, (LPSTR)"%lu.%02lu t/s (%lu ms)",
                     tps_x100 / 100UL, tps_x100 % 100UL, ms_avg);
        } else if (g_gen_count > 0) {
            wsprintf((LPSTR)v_speed, (LPSTR)"<1 ms/tok");
        } else {
            wsprintf((LPSTR)v_speed, (LPSTR)"--");
        }
    } else {
        lstrcpy((LPSTR)v_params, "--");
        lstrcpy((LPSTR)v_arch,   "--");
        lstrcpy((LPSTR)v_vocab,  "--");
        lstrcpy((LPSTR)v_wbytes, "--");
        lstrcpy((LPSTR)v_kv,     "--");
        lstrcpy((LPSTR)v_speed,  "not loaded");
    }

    labels[0] = "PARAMS";        vals[0] = v_params; cols[0] = C_CYAN;
    labels[1] = "ARCH (L/D/H)";  vals[1] = v_arch;   cols[1] = C_WHITE;
    labels[2] = "VOCAB / CTX";   vals[2] = v_vocab;  cols[2] = C_LAVENDER;
    labels[3] = "INT8 WEIGHTS";  vals[3] = v_wbytes; cols[3] = C_AMBER;
    labels[4] = "KV CACHE POS";  vals[4] = v_kv;     cols[4] = C_MINT;
    labels[5] = "LIVE SPEED";    vals[5] = v_speed;  cols[5] = C_MAGENTA;

    cw = (x2 - x1 - 12) / 3;
    ch = (y2 - y1 - 28) / 2;

    for (i = 0; i < 6; i++) {
        gx = x1 + 6 + (i % 3) * cw;
        gy = y1 + 25 + (i / 3) * ch;
        fill_solid(hdc, gx + 1, gy + 1, gx + cw - 2, gy + ch - 2, C_PANEL);
        draw_rect_border(hdc, gx + 1, gy + 1, gx + cw - 2, gy + ch - 2, C_GRID);
        draw_text_at(hdc, gx + 6, gy + 3,  C_SLATE, g_hFontUI,   labels[i]);
        draw_text_at(hdc, gx + 6, gy + 16, cols[i], g_hFontBold, vals[i]);
    }
}

static void draw_status_strip(HDC hdc, int w, int y1, int h)
{
    int y2;
    char p1[32], p2[20], p3[44], p4[24], p5[44], p6[28];
    unsigned long tps_x100, ms_avg;
    int x0, x1, x2, x3, x4, x5, x6;

    y2 = y1 + h;
    fill_solid(hdc, 0, y1, w, y2, C_SILVER);
    draw_line_col(hdc, 0, y1, w, y1, RGB(255, 255, 255));

    wsprintf((LPSTR)p1, (LPSTR)"Offline (0 B net)");
    wsprintf((LPSTR)p2, (LPSTR)"Zero FPU");
    wsprintf((LPSTR)p3, (LPSTR)"Kernel: %s",
             (LPSTR)(g_info.kernel_name[0] ? g_info.kernel_name : "MASM 5.10 INT8"));
    wsprintf((LPSTR)p4, (LPSTR)"KV: %d/%d",
             g_info.kv_pos, g_info.seq_len > 0 ? g_info.seq_len : 64);

    if (g_gen_count > 0 && g_gen_ms_sum > 0UL) {
        tps_x100 = ((unsigned long)g_gen_count * 100000UL) / g_gen_ms_sum;
        ms_avg = g_gen_ms_sum / (unsigned long)g_gen_count;
        wsprintf((LPSTR)p5, (LPSTR)"%lu.%02lu tok/s | %lu ms/tok",
                 tps_x100 / 100UL, tps_x100 % 100UL, ms_avg);
    } else if (g_gen_count > 0) {
        wsprintf((LPSTR)p5, (LPSTR)"<1 ms/tok");
    } else {
        wsprintf((LPSTR)p5, (LPSTR)"-- tok/s | -- ms/tok");
    }

    if (g_pm_online) {
        wsprintf((LPSTR)p6, (LPSTR)"PM386: %lu", g_pm_hits);
    } else {
        wsprintf((LPSTR)p6, (LPSTR)"PM386: N/A");
    }

    x0 = 4;
    x1 = 132;
    x2 = 198;
    x3 = 372;
    x4 = 454;
    x5 = 686;
    x6 = w - 4;
    if (x5 > x6 - 76) x5 = x6 - 76;

    draw_bevel(hdc, x0, y1 + 3, x1 - 3, y2 - 2, 0);
    fill_solid(hdc, x0 + 5, y1 + 9, x0 + 12, y1 + 16, C_MINT);
    draw_text_at(hdc, x0 + 16, y1 + 5, C_BLACK, g_hFontBold, p1);

    draw_bevel(hdc, x1, y1 + 3, x2 - 3, y2 - 2, 0);
    draw_text_at(hdc, x1 + 6, y1 + 5, C_BLACK, g_hFontUI, p2);

    draw_bevel(hdc, x2, y1 + 3, x3 - 3, y2 - 2, 0);
    draw_text_at(hdc, x2 + 6, y1 + 5, C_BLACK, g_hFontUI, p3);

    draw_bevel(hdc, x3, y1 + 3, x4 - 3, y2 - 2, 0);
    draw_text_at(hdc, x3 + 6, y1 + 5, C_BLACK, g_hFontBold, p4);

    draw_bevel(hdc, x4, y1 + 3, x5 - 3, y2 - 2, 0);
    draw_text_at(hdc, x4 + 6, y1 + 5, C_BLACK, g_hFontUI, p5);

    draw_bevel(hdc, x5, y1 + 3, x6, y2 - 2, 0);
    draw_text_at(hdc, x5 + 6, y1 + 5,
                 g_pm_online ? RGB(0, 96, 0) : C_DKGRAY, g_hFontUI, p6);
}

static void render_frame(HDC hdcScreen)
{
    HDC hdc;
    int w, h;
    int top_h, st_y;
    int body_y1, body_y2, body_h;
    int left_x1, left_x2;
    int right_x1, right_x2;
    int c1_y1, c1_y2, c2_y1, c2_y2, c3_y1, c3_y2;
    HPALETTE old_p1, old_p2;

    w = g_cliW;
    h = g_cliH;
    if (w < 320 || h < 240) return;

    if (!g_hdcBack || g_backW != w || g_backH != h) {
        if (g_hdcBack) {
            if (g_hbmOldBack) SelectObject(g_hdcBack, g_hbmOldBack);
            if (g_hbmBack)    DeleteObject(g_hbmBack);
            DeleteDC(g_hdcBack);
        }
        g_hdcBack = CreateCompatibleDC(hdcScreen);
        g_hbmBack = CreateCompatibleBitmap(hdcScreen, w, h);
        g_hbmOldBack = (HBITMAP)SelectObject(g_hdcBack, g_hbmBack);
        g_backW = w;
        g_backH = h;
    }

    hdc = g_hdcBack;
    old_p1 = g_hPal ? SelectPalette(hdc, g_hPal, FALSE) : NULL;
    if (g_hPal) RealizePalette(hdc);

    top_h = g_topBarH;
    st_y  = h - g_statusH;

    /* Top control bar classic Win 3.1 silver chrome */
    fill_solid(hdc, 0, 0, w, top_h, C_SILVER);
    draw_line_col(hdc, 0, top_h - 2, w, top_h - 2, C_DKGRAY);
    draw_line_col(hdc, 0, top_h - 1, w, top_h - 1, RGB(255, 255, 255));

    /* Labels on top bar */
    draw_text_at(hdc, 8, 12, C_BLACK, g_hFontBold, "Prompt:");
    draw_text_at(hdc, 8, 42, C_BLACK, g_hFontUI,   "Presets:");
    draw_line_col(hdc, 366, 37, 366, 59, C_DKGRAY);
    draw_line_col(hdc, 367, 37, 367, 59, RGB(255, 255, 255));
    draw_text_at(hdc, 376, 42, C_BLACK, g_hFontUI, "Mode:");
    draw_text_at(hdc, 514, 42, C_BLACK, g_hFontUI, "Max:");

    /* Offline mint pill badge on top right */
    {
        int bx1 = w - 76;
        int bx2 = w - 8;
        if (bx1 > 700) {
            fill_solid(hdc, bx1, 37, bx2, 59, C_NAVY_BADGE);
            draw_rect_border(hdc, bx1, 37, bx2, 59, C_MINT);
            draw_text_at(hdc, bx1 + 10, 41, C_MINT, g_hFontBold, "OFFLINE");
        }
    }

    /* Dark synthwave workspace background */
    fill_solid(hdc, 0, top_h, w, st_y, C_BG);

    body_y1 = top_h + 6;
    body_y2 = st_y - 6;
    body_h  = body_y2 - body_y1;

    left_x1  = 6;
    left_x2  = (int)(((long)w * 47L) / 100L);
    right_x1 = left_x2 + 8;
    right_x2 = w - 6;

    /* Left Pane: Output console + token tape + sparkline */
    draw_left_console(hdc, left_x1, body_y1, left_x2, body_y2);

    /* Right Pane: 3 stacked live neural telemetry cards */
    c1_y1 = body_y1;
    c1_y2 = c1_y1 + (int)(((long)body_h * 45L) / 100L);
    c2_y1 = c1_y2 + 6;
    c2_y2 = c2_y1 + (int)(((long)body_h * 35L) / 100L);
    c3_y1 = c2_y2 + 6;
    c3_y2 = body_y2;

    draw_attention_card(hdc, right_x1, c1_y1, right_x2, c1_y2);
    draw_topk_card(hdc,      right_x1, c2_y1, right_x2, c2_y2);
    draw_arch_card(hdc,      right_x1, c3_y1, right_x2, c3_y2);

    /* Bottom status strip */
    draw_status_strip(hdc, w, st_y, g_statusH);

    /* Blit completed frame onto screen DC */
    old_p2 = g_hPal ? SelectPalette(hdcScreen, g_hPal, FALSE) : NULL;
    if (g_hPal) RealizePalette(hdcScreen);
    BitBlt(hdcScreen, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
    if (old_p2) SelectPalette(hdcScreen, old_p2, FALSE);
    if (old_p1) SelectPalette(hdc, old_p1, FALSE);
}

/* ---------- Layout & Control Creation ---------- */

static void layout_controls(int w, int h)
{
    int edit_w;
    g_cliW = w;
    g_cliH = h;

    if (!g_hEditPrompt) return;

    edit_w = w - 62 - 236;
    if (edit_w < 160) edit_w = 160;

    MoveWindow(g_hEditPrompt,  62,  7, edit_w, 24, TRUE);
    MoveWindow(g_hBtnGen,      w - 228, 6, 80, 26, TRUE);
    MoveWindow(g_hBtnStop,     w - 142, 6, 66, 26, TRUE);
    MoveWindow(g_hBtnClear,    w -  70, 6, 62, 26, TRUE);

    MoveWindow(g_hBtnPreset[0],  62, 37, 94, 22, TRUE);
    MoveWindow(g_hBtnPreset[1], 162, 37, 94, 22, TRUE);
    MoveWindow(g_hBtnPreset[2], 262, 37, 94, 22, TRUE);

    MoveWindow(g_hBtnTemp,      416, 37, 88, 22, TRUE);
    MoveWindow(g_hBtnMax,       548, 37, 68, 22, TRUE);
    MoveWindow(g_hBtnHead,      626, 37, 68, 22, TRUE);
}

static void create_controls(HWND hwnd)
{
    int i;

    g_hEditPrompt = CreateWindow("EDIT", (LPSTR)g_preset_texts[0],
        WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
        62, 7, 480, 24, hwnd, (HMENU)ID_EDIT_PROMPT, g_hInst, NULL);

    g_hBtnGen = CreateWindow("BUTTON", (LPSTR)"Generate",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        560, 6, 80, 26, hwnd, (HMENU)ID_BTN_GEN, g_hInst, NULL);

    g_hBtnStop = CreateWindow("BUTTON", (LPSTR)"Stop",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        646, 6, 66, 26, hwnd, (HMENU)ID_BTN_STOP, g_hInst, NULL);

    g_hBtnClear = CreateWindow("BUTTON", (LPSTR)"Clear",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        718, 6, 62, 26, hwnd, (HMENU)ID_BTN_CLEAR, g_hInst, NULL);

    for (i = 0; i < 3; i++) {
        g_hBtnPreset[i] = CreateWindow("BUTTON", (LPSTR)g_preset_labels[i],
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            62 + i * 100, 37, 94, 22, hwnd,
            (HMENU)(ID_BTN_P0 + i), g_hInst, NULL);
    }

    g_hBtnTemp = CreateWindow("BUTTON", (LPSTR)"Greedy",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        416, 37, 88, 22, hwnd, (HMENU)ID_BTN_TEMP, g_hInst, NULL);

    g_hBtnMax = CreateWindow("BUTTON", (LPSTR)"32 tok",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        548, 37, 68, 22, hwnd, (HMENU)ID_BTN_MAX, g_hInst, NULL);

    g_hBtnHead = CreateWindow("BUTTON", (LPSTR)"L0 H0",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        626, 37, 68, 22, hwnd, (HMENU)ID_BTN_HEAD, g_hInst, NULL);

    SendMessage(g_hEditPrompt, WM_SETFONT, (WPARAM)g_hFontUI, MAKELPARAM(TRUE, 0));
    SendMessage(g_hBtnGen,     WM_SETFONT, (WPARAM)g_hFontBold, MAKELPARAM(TRUE, 0));
    SendMessage(g_hBtnStop,    WM_SETFONT, (WPARAM)g_hFontUI, MAKELPARAM(TRUE, 0));
    SendMessage(g_hBtnClear,   WM_SETFONT, (WPARAM)g_hFontUI, MAKELPARAM(TRUE, 0));
    for (i = 0; i < 3; i++) {
        SendMessage(g_hBtnPreset[i], WM_SETFONT, (WPARAM)g_hFontUI, MAKELPARAM(TRUE, 0));
    }
    SendMessage(g_hBtnTemp, WM_SETFONT, (WPARAM)g_hFontUI, MAKELPARAM(TRUE, 0));
    SendMessage(g_hBtnMax,  WM_SETFONT, (WPARAM)g_hFontUI, MAKELPARAM(TRUE, 0));
    SendMessage(g_hBtnHead, WM_SETFONT, (WPARAM)g_hFontUI, MAKELPARAM(TRUE, 0));
}

/* ---------- Window Procedure ---------- */

long FAR PASCAL _export WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    int id;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        init_palette();
        init_fonts();
        alloc_app_buffers();
        create_controls(hwnd);
        GetClientRect(hwnd, &rc);
        layout_controls(rc.right, rc.bottom);
        try_load_model();
        probe_portmon();
        update_buttons();
        SetTimer(hwnd, ID_TIMER_PM, 1500, NULL);
        if (g_auto_mode) {
            SetTimer(hwnd, ID_TIMER_AUTO, 120, NULL);
        }
        return 0;

    case WM_SIZE:
        layout_controls(LOWORD(lParam), HIWORD(lParam));
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_QUERYNEWPALETTE:
        if (g_hPal) {
            UINT n;
            HPALETTE old_p;
            hdc = GetDC(hwnd);
            old_p = SelectPalette(hdc, g_hPal, FALSE);
            n = RealizePalette(hdc);
            SelectPalette(hdc, old_p, FALSE);
            ReleaseDC(hwnd, hdc);
            if (n) {
                InvalidateRect(hwnd, NULL, FALSE);
                return 1;
            }
        }
        return 0;

    case WM_PALETTECHANGED:
        if ((HWND)wParam != hwnd && g_hPal) {
            HPALETTE old_p;
            hdc = GetDC(hwnd);
            old_p = SelectPalette(hdc, g_hPal, FALSE);
            if (RealizePalette(hdc)) {
                InvalidateRect(hwnd, NULL, FALSE);
            }
            SelectPalette(hdc, old_p, FALSE);
            ReleaseDC(hwnd, hdc);
        }
        return 0;

    case WM_COMMAND:
        id = (int)wParam;
        if (id == ID_BTN_GEN || id == IDOK) {
            start_generation();
        } else if (id == ID_BTN_STOP) {
            stop_generation();
        } else if (id == ID_BTN_CLEAR) {
            do_clear();
        } else if (id >= ID_BTN_P0 && id <= ID_BTN_P2) {
            int p = id - ID_BTN_P0;
            SetWindowText(g_hEditPrompt, (LPSTR)g_preset_texts[p]);
            lstrcpy((LPSTR)g_prompt_str, (LPSTR)g_preset_texts[p]);
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (id == ID_BTN_TEMP) {
            if (g_temp_q8 == GPT92_TEMP_GREEDY) {
                g_temp_q8 = GPT92_TEMP_07;
                SetWindowText(g_hBtnTemp, (LPSTR)"Temp 0.7");
            } else {
                g_temp_q8 = GPT92_TEMP_GREEDY;
                SetWindowText(g_hBtnTemp, (LPSTR)"Greedy");
            }
        } else if (id == ID_BTN_MAX) {
            if (g_max_gen == 32) {
                g_max_gen = 48;
                SetWindowText(g_hBtnMax, (LPSTR)"48 tok");
            } else {
                g_max_gen = 32;
                SetWindowText(g_hBtnMax, (LPSTR)"32 tok");
            }
        } else if (id == ID_BTN_HEAD) {
            g_sel_head++;
            if (g_sel_head >= g_n_heads) {
                g_sel_head = 0;
                g_sel_layer++;
                if (g_sel_layer >= g_n_layers) g_sel_layer = 0;
            }
            update_head_btn_label();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER_GEN) {
            step_one_token();
        } else if (wParam == ID_TIMER_AUTO) {
            KillTimer(hwnd, ID_TIMER_AUTO);
            SetWindowText(g_hEditPrompt, (LPSTR)"Once upon a time");
            start_generation();
        } else if (wParam == ID_TIMER_PM) {
            probe_portmon();
            if (g_state != ST_PREFILL && g_state != ST_GEN) {
                RECT rcs;
                rcs.left = 0;
                rcs.top = g_cliH - g_statusH;
                rcs.right = g_cliW;
                rcs.bottom = g_cliH;
                InvalidateRect(hwnd, &rcs, FALSE);
            }
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        render_frame(hdc);
        EndPaint(hwnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, ID_TIMER_GEN);
        KillTimer(hwnd, ID_TIMER_AUTO);
        KillTimer(hwnd, ID_TIMER_PM);
        gpt92_free();
        free_app_buffers();
        if (g_hdcBack) {
            if (g_hbmOldBack) SelectObject(g_hdcBack, g_hbmOldBack);
            if (g_hbmBack)    DeleteObject(g_hbmBack);
            DeleteDC(g_hdcBack);
            g_hdcBack = NULL;
        }
        if (g_hPal) { DeleteObject(g_hPal); g_hPal = NULL; }
        if (g_hFontUI && g_hFontUI != (HFONT)GetStockObject(SYSTEM_FONT))
            DeleteObject(g_hFontUI);
        if (g_hFontBold && g_hFontBold != g_hFontUI)
            DeleteObject(g_hFontBold);
        if (g_hFontTitle && g_hFontTitle != g_hFontBold)
            DeleteObject(g_hFontTitle);
        if (g_hFontMono && g_hFontMono != (HFONT)GetStockObject(OEM_FIXED_FONT))
            DeleteObject(g_hFontMono);
        if (g_hFontSmall && g_hFontSmall != g_hFontUI)
            DeleteObject(g_hFontSmall);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProc(hwnd, msg, wParam, lParam);
}

/* ---------- Entry Point ---------- */

int PASCAL WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                   LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASS wc;
    HWND hwnd;
    MSG msg;
    char cmd[128];
    int i;

    g_hInst     = hInstance;
    g_topBarH   = 66;
    g_statusH   = 24;
    g_temp_q8   = GPT92_TEMP_GREEDY;
    g_max_gen   = 32;
    g_state     = ST_IDLE;
    g_last_chosen_id = -1;
    g_pending_tok    = -1;

    cmd[0] = '\0';
    if (lpCmdLine) {
        for (i = 0; i < (int)sizeof(cmd) - 1 && lpCmdLine[i] != '\0'; i++) {
            cmd[i] = lpCmdLine[i];
        }
        cmd[i] = '\0';
    }
    if (ci_contains(cmd, "/auto") || ci_contains(cmd, "-auto") ||
        ci_contains(cmd, "auto")) {
        g_auto_mode = 1;
    }

    if (!hPrevInstance) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInstance;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = (LPSTR)APP_CLASS;
        if (!RegisterClass(&wc)) return 0;
    }

    hwnd = CreateWindow(
        (LPSTR)APP_CLASS,
        (LPSTR)APP_TITLE,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        0, 0, 800, 600,
        NULL, NULL, hInstance, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        if (!IsDialogMessage(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }
    return (int)msg.wParam;
}
