/*
 * jsjitapp.c - Windows 3.1 Self-Hosted 16-bit x86 JIT Benchmark (JSJIT92.EXE)
 *
 * Races the clean-room JS92 interpreter against real 80286/386 machine code
 * emitted at runtime via AllocDStoCSAlias() and executed via FAR call.
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include "js92.h"
#include "jsjit92.h"

#define JS_GAS_LIMIT      500000UL
#define SRC_BUF_CAP       4096U
#define DIS_BUF_CAP       16384U

#define NUM_BENCHES       4

/* Control IDs */
#define ID_BTN_B0         101
#define ID_BTN_B1         102
#define ID_BTN_B2         103
#define ID_BTN_B3         104
#define ID_BTN_RACE       110
#define ID_BTN_RACE_ALL   111

#define ID_EDIT_SRC       201
#define ID_EDIT_DIS       202

#define ID_TIMER_AUTO     301
#define ID_TIMER_CLOSE    302

/* Startup modes */
#define MODE_NORMAL       0
#define MODE_AUTO         1
#define MODE_SHOT         2

/* Pure VGA 16-color palette (zero dithering across Win 3.1 drivers) */
#define COL_BLACK         RGB(0, 0, 0)
#define COL_NAVY          RGB(0, 0, 128)
#define COL_DARKGREEN     RGB(0, 128, 0)
#define COL_TEAL          RGB(0, 128, 128)
#define COL_MAROON        RGB(128, 0, 0)
#define COL_GRAY          RGB(128, 128, 128)
#define COL_SILVER        RGB(192, 192, 192)
#define COL_BLUE          RGB(0, 0, 255)
#define COL_GREEN         RGB(0, 255, 0)
#define COL_CYAN          RGB(0, 255, 255)
#define COL_RED           RGB(255, 0, 0)
#define COL_YELLOW        RGB(255, 255, 0)
#define COL_WHITE         RGB(255, 255, 255)

typedef struct {
    const char *btn;
    const char *name;
    const char *code;
} JJ_BENCH;

static const JJ_BENCH g_benches[NUM_BENCHES] = {
    {
        "1:Sum+XOR",
        "Sum+XOR Mix",
        "var n = 1200;\n"
        "var acc = 0;\n"
        "var i = 0;\n"
        "for (i = 0; i < n; i++) {\n"
        "  acc = acc + ((i * 31) ^ (i << 2));\n"
        "  if ((i & 7) == 0) {\n"
        "    acc = acc ^ 13579;\n"
        "  }\n"
        "}\n"
        "acc;\n"
    },
    {
        "2:LCG Hash",
        "LCG Hash Chain",
        "var n = 800;\n"
        "var acc = 12345;\n"
        "var i = 0;\n"
        "for (i = 0; i < n; i++) {\n"
        "  acc = (acc * 1103515 + 12345) & 0x7FFFFFFF;\n"
        "  acc = acc ^ (acc >> 13);\n"
        "}\n"
        "acc;\n"
    },
    {
        "3:Collatz",
        "Collatz / Bits",
        "var n = 400;\n"
        "var acc = 0;\n"
        "var t = 0;\n"
        "var i = 0;\n"
        "for (i = 1; i <= n; i++) {\n"
        "  t = i * 3 + 1;\n"
        "  while (t > 1) {\n"
        "    if ((t & 1) == 0) {\n"
        "      t = t >> 1;\n"
        "    } else {\n"
        "      t = (t * 3 + 1) >> 1;\n"
        "    }\n"
        "    acc = acc + 1;\n"
        "  }\n"
        "}\n"
        "acc;\n"
    },
    {
        "4:Fib(35)",
        "Fibonacci n=35",
        "var n = 35;\n"
        "var a = 0;\n"
        "var b = 1;\n"
        "var t = 0;\n"
        "var i = 0;\n"
        "for (i = 0; i < n; i++) {\n"
        "  t = a + b;\n"
        "  a = b;\n"
        "  b = t;\n"
        "}\n"
        "a;\n"
    }
};

typedef struct {
    int ran;
    int interp_ok;
    int jit_ok;
    int is_jit;
    int match;
    long interp_res;
    long jit_res;
    unsigned long interp_steps;
    unsigned long interp_reps;
    unsigned long interp_elapsed;
    unsigned long interp_ms_x100;
    unsigned long jit_reps;
    unsigned long jit_elapsed;
    unsigned long jit_ms_x100;
    unsigned long speedup_x10;
    unsigned int code_bytes;
    unsigned int ds_sel;
    unsigned int cs_sel;
    char err[64];
} BENCH_RES;

/* Globals */
static HINSTANCE g_hInst;
static HWND g_hWnd;
static HWND g_hBtn[NUM_BENCHES];
static HWND g_hBtnRace;
static HWND g_hBtnAll;
static HWND g_hSrc;
static HWND g_hDis;

static HFONT g_hFontFixed;
static HFONT g_hFontBold;
static HFONT g_hFontUI;
static HBRUSH g_hBrushBlack;
static HBRUSH g_hBrushNavy;
static HBRUSH g_hBrushSilver;

static J9_VM g_vm;
static int g_vm_ready = 0;
static JJ_CTX g_jit;
static int g_jit_ready = 0;

static HGLOBAL g_hDisBuf = (HGLOBAL)0;
static char FAR *g_disBuf = (char FAR *)0;
static char g_srcBuf[SRC_BUF_CAP];
static char g_crlfBuf[SRC_BUF_CAP];

static BENCH_RES g_res[NUM_BENCHES];
static int g_curBench = 1;
static int g_mode = MODE_NORMAL;
static char g_status[160];

/* Cached layout rects */
static RECT g_rcSrcHdr;
static RECT g_rcDisHdr;
static RECT g_rcCard;
static RECT g_rcChart;
static RECT g_rcBoard;
static RECT g_rcStatus;

/* ---------- Helpers ---------- */

static void copy_str(char *dst, int cap, const char *src)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    if (src) {
        while (src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void fcopy_to_near(char *dst, int cap, const char FAR *src)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    if (src) {
        while (src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static unsigned int str_len_n(const char *s)
{
    unsigned int n = 0U;
    if (!s) return 0U;
    while (s[n] != '\0') n++;
    return n;
}

static int lf_to_crlf(const char *in, char *out, unsigned int cap)
{
    unsigned int i = 0U, o = 0U;
    while (in[i] != '\0' && o + 3U < cap) {
        if (in[i] == '\n') {
            out[o++] = '\r';
            out[o++] = '\n';
        } else if (in[i] != '\r') {
            out[o++] = in[i];
        }
        i++;
    }
    out[o] = '\0';
    return (int)o;
}

static void fmt_x100(unsigned long v, char *out)
{
    unsigned long whole = v / 100UL;
    unsigned long frac = v % 100UL;
    if (v == 0UL) {
        copy_str(out, 24, "<0.01");
        return;
    }
    wsprintf((LPSTR)out, (LPSTR)"%lu.%02lu", whole, frac);
}

static void fmt_x10(unsigned long v, char *out)
{
    unsigned long whole = v / 10UL;
    unsigned long frac = v % 10UL;
    wsprintf((LPSTR)out, (LPSTR)"%lu.%lu", whole, frac);
}

static void draw_bevel(HDC hdc, const RECT *r, int sunken)
{
    HPEN hHi = CreatePen(PS_SOLID, 1, sunken ? COL_GRAY : COL_WHITE);
    HPEN hLo = CreatePen(PS_SOLID, 1, sunken ? COL_WHITE : COL_GRAY);
    HPEN hOld = (HPEN)SelectObject(hdc, hHi);

    MoveTo(hdc, r->left, r->bottom - 1);
    LineTo(hdc, r->left, r->top);
    LineTo(hdc, r->right - 1, r->top);

    SelectObject(hdc, hLo);
    MoveTo(hdc, r->right - 1, r->top);
    LineTo(hdc, r->right - 1, r->bottom - 1);
    LineTo(hdc, r->left, r->bottom - 1);

    SelectObject(hdc, hOld);
    DeleteObject(hHi);
    DeleteObject(hLo);
}

static void draw_panel_hdr(HDC hdc, const RECT *r, const char *text, COLORREF bg, COLORREF fg)
{
    HBRUSH hb = CreateSolidBrush(bg);
    HFONT hfOld;
    RECT tr = *r;
    FillRect(hdc, r, hb);
    DeleteObject(hb);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    hfOld = (HFONT)SelectObject(hdc, g_hFontBold);
    tr.left += 6;
    DrawText(hdc, (LPSTR)text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, hfOld);
}

/* ---------- Core benchmark runner ---------- */

static void update_disasm_pane(void)
{
    if (!g_disBuf || !g_hDis) return;
    if (g_jit_ready && g_jit.code_len > 0U) {
        jj_disasm_all(&g_jit, g_disBuf, DIS_BUF_CAP);
        SetWindowText(g_hDis, (LPSTR)g_disBuf);
    } else {
        SetWindowText(g_hDis, (LPSTR)"(no machine code emitted)");
    }
}

static void load_bench_into_editor(int idx)
{
    if (idx < 0 || idx >= NUM_BENCHES) return;
    g_curBench = idx;
    lf_to_crlf(g_benches[idx].code, g_crlfBuf, SRC_BUF_CAP);
    SetWindowText(g_hSrc, (LPSTR)g_crlfBuf);
}

static void run_race_on_source(int bench_idx, const char *src, unsigned int slen, BENCH_RES *out)
{
    J9_VAL val;
    DWORD t0, dt;
    unsigned long reps;
    int ok;
    long jres = 0L;
    unsigned long sink = 0UL;

    out->ran = 1;
    out->interp_ok = 0;
    out->jit_ok = 0;
    out->is_jit = 0;
    out->match = 0;
    out->interp_res = 0L;
    out->jit_res = 0L;
    out->interp_steps = 0UL;
    out->interp_reps = 0UL;
    out->interp_elapsed = 0UL;
    out->interp_ms_x100 = 0UL;
    out->jit_reps = 0UL;
    out->jit_elapsed = 0UL;
    out->jit_ms_x100 = 0UL;
    out->speedup_x10 = 0UL;
    out->code_bytes = 0U;
    out->ds_sel = 0U;
    out->cs_sel = 0U;
    out->err[0] = '\0';
    (void)bench_idx;

    /* 1. Compile with JSJIT92 into real 16-bit x86 machine code */
    if (!g_jit_ready) {
        g_jit_ready = jj_init(&g_jit);
    }
    if (g_jit_ready) {
        if (jj_compile(&g_jit, (const char FAR *)src, slen)) {
            out->code_bytes = g_jit.code_len;
            out->ds_sel = g_jit.ds_sel;
            out->cs_sel = g_jit.cs_sel;
            out->is_jit = g_jit.is_jit;
            if (g_jit.is_jit) {
                if (jj_call(&g_jit, 0L, 0L, 0L, &jres)) {
                    out->jit_ok = 1;
                    out->jit_res = jres;
                }
            } else {
                fcopy_to_near(out->err, sizeof(out->err), jj_err(&g_jit));
            }
        } else {
            fcopy_to_near(out->err, sizeof(out->err), jj_err(&g_jit));
        }
    } else {
        copy_str(out->err, sizeof(out->err), "jj_init failed");
    }

    /* 2. Run interpreted JS92 on exact same source */
    if (!g_vm_ready) {
        g_vm_ready = (j9_init(&g_vm) == 0);
    }
    if (g_vm_ready) {
        j9_reset(&g_vm);
        j9_set_gas(&g_vm, JS_GAS_LIMIT);
        t0 = GetTickCount();
        ok = (j9_eval(&g_vm, (const char FAR *)src, slen, &val) == 0);
        dt = GetTickCount() - t0;
        reps = 1UL;
        if (ok) {
            out->interp_ok = 1;
            out->interp_res = j9_to_num(&g_vm, val);
            out->interp_steps = j9_steps(&g_vm);
            /* Repeat fast interpreted scripts so Win3.1 55ms tick resolves cleanly */
            while (dt < 220UL && reps < 10UL) {
                j9_reset(&g_vm);
                j9_set_gas(&g_vm, JS_GAS_LIMIT);
                if (j9_eval(&g_vm, (const char FAR *)src, slen, &val) != 0) break;
                reps++;
                dt = GetTickCount() - t0;
            }
            if (dt == 0UL) dt = 1UL;
            out->interp_reps = reps;
            out->interp_elapsed = (unsigned long)dt;
            out->interp_ms_x100 = ((unsigned long)dt * 100UL) / reps;
        } else {
            fcopy_to_near(out->err, sizeof(out->err), j9_err(&g_vm));
        }
    }

    /* 3. Time JIT-compiled x86 FAR function across many reps for clean ms resolution */
    if (out->jit_ok && out->is_jit) {
        unsigned long batch = 10UL;
        unsigned long max_reps = 10000UL;
        unsigned long k;
        t0 = GetTickCount();
        reps = 0UL;
        dt = 0UL;
        while (dt < 220UL && reps < max_reps) {
            for (k = 0UL; k < batch; k++) {
                jj_call(&g_jit, 0L, 0L, 0L, &jres);
                sink ^= (unsigned long)jres;
            }
            reps += batch;
            dt = GetTickCount() - t0;
            if (reps >= 20UL && dt < 55UL) {
                batch = 250UL;
            }
        }
        (void)sink;
        if (dt == 0UL) dt = 1UL;
        out->jit_reps = reps;
        out->jit_elapsed = (unsigned long)dt;
        out->jit_ms_x100 = ((unsigned long)dt * 100UL) / reps;
        /* Overflow-free fixed-point ratio_x10 */
        if (out->interp_ok && out->interp_reps > 0UL && dt > 0UL) {
            unsigned long i_x10 = (out->interp_elapsed * 10UL) / out->interp_reps;
            unsigned long q = out->jit_reps / (unsigned long)dt;
            unsigned long rem = out->jit_reps % (unsigned long)dt;
            out->speedup_x10 = i_x10 * q + (i_x10 * rem) / (unsigned long)dt;
        } else {
            out->speedup_x10 = 10UL;
        }
    } else if (out->interp_ok) {
        /* Honest fallback reporting: if CS alias failed, JS92 ran */
        out->jit_res = out->interp_res;
        out->jit_ms_x100 = out->interp_ms_x100;
        out->speedup_x10 = 10UL;
    }

    if (out->interp_ok && out->jit_ok && out->interp_res == out->jit_res) {
        out->match = 1;
    }
}

static void update_status_from_res(const BENCH_RES *r, const char *label)
{
    if (r->is_jit) {
        wsprintf((LPSTR)g_status,
                 (LPSTR)"%s | AllocDStoCSAlias(0x%04X) -> 0x%04X | %u bytes 80286 code | Zero FPU",
                 (LPSTR)label, (UINT)r->ds_sel, (UINT)r->cs_sel, (UINT)r->code_bytes);
    } else if (r->err[0] != '\0') {
        wsprintf((LPSTR)g_status,
                 (LPSTR)"%s | FALLBACK: %s",
                 (LPSTR)label, (LPSTR)r->err);
    } else {
        wsprintf((LPSTR)g_status,
                 (LPSTR)"%s | Ready | Click Compile & Race!",
                 (LPSTR)label);
    }
}

static void race_current_editor(void)
{
    int len;
    if (!g_hSrc) return;
    len = GetWindowText(g_hSrc, g_srcBuf, (int)(SRC_BUF_CAP - 1U));
    if (len < 0) len = 0;
    g_srcBuf[len] = '\0';
    run_race_on_source(g_curBench, g_srcBuf, (unsigned int)len, &g_res[g_curBench]);
    update_disasm_pane();
    update_status_from_res(&g_res[g_curBench], g_benches[g_curBench].name);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void race_all_benchmarks(int select_after)
{
    int i;
    for (i = 0; i < NUM_BENCHES; i++) {
        run_race_on_source(i, g_benches[i].code, str_len_n(g_benches[i].code), &g_res[i]);
    }
    load_bench_into_editor(select_after);
    /* Recompile selected bench so disassembly & CS selector match displayed code */
    if (g_jit_ready) {
        jj_compile(&g_jit, (const char FAR *)g_benches[select_after].code,
                   str_len_n(g_benches[select_after].code));
        g_res[select_after].ds_sel = g_jit.ds_sel;
        g_res[select_after].cs_sel = g_jit.cs_sel;
        g_res[select_after].code_bytes = g_jit.code_len;
        g_res[select_after].is_jit = g_jit.is_jit;
    }
    update_disasm_pane();
    update_status_from_res(&g_res[select_after], "All 4 raced");
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void write_auto_log(void)
{
    HFILE hf;
    char line[256];
    char ms_i[24], ms_j[24], spd[24];
    int i, pass = 0, all_match = 1, all_jit = 1;
    unsigned long min_spd = 0xFFFFFFFFUL, max_spd = 0UL;

    hf = _lcreat((LPSTR)"C:\\LOGS\\JSJIT92.LOG", 0);
    if (hf == (HFILE)-1) return;

    wsprintf((LPSTR)line, (LPSTR)"=== JSJIT92 BENCHMARK ===\r\n");
    _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));

    for (i = 0; i < NUM_BENCHES; i++) {
        BENCH_RES *r = &g_res[i];
        fmt_x100(r->interp_ms_x100, ms_i);
        fmt_x100(r->jit_ms_x100, ms_j);
        fmt_x10(r->speedup_x10, spd);
        if (r->match && r->is_jit) pass++;
        if (!r->match) all_match = 0;
        if (!r->is_jit) all_jit = 0;
        if (r->speedup_x10 < min_spd) min_spd = r->speedup_x10;
        if (r->speedup_x10 > max_spd) max_spd = r->speedup_x10;
        wsprintf((LPSTR)line,
                 (LPSTR)"BENCH=%d NAME=%s MATCH=%d INTERP_RES=%ld JIT_RES=%ld "
                 "INTERP_MS=%s JIT_MS=%s SPEEDUP=%sx CODE_BYTES=%u "
                 "DS_SEL=0x%04X CS_SEL=0x%04X IS_JIT=%d STEPS=%lu "
                 "IREPS=%lu IEL=%lu JREPS=%lu JEL=%lu\r\n",
                 i, (LPSTR)g_benches[i].name, r->match,
                 r->interp_res, r->jit_res,
                 (LPSTR)ms_i, (LPSTR)ms_j, (LPSTR)spd,
                 (UINT)r->code_bytes, (UINT)r->ds_sel, (UINT)r->cs_sel,
                 r->is_jit, r->interp_steps,
                 r->interp_reps, r->interp_elapsed,
                 r->jit_reps, r->jit_elapsed);
        _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));
    }

    if (min_spd == 0xFFFFFFFFUL) min_spd = 0UL;
    fmt_x10(min_spd, ms_i);
    fmt_x10(max_spd, ms_j);
    wsprintf((LPSTR)line,
             (LPSTR)"SUMMARY PASS=%d/%d ALL_MATCH=%d ALL_JIT=%d MIN_SPEEDUP=%sx MAX_SPEEDUP=%sx\r\n",
             pass, NUM_BENCHES, all_match, all_jit, (LPSTR)ms_i, (LPSTR)ms_j);
    _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));

    if (pass == NUM_BENCHES && all_match && all_jit) {
        wsprintf((LPSTR)line, (LPSTR)"JSJIT92_AUTO_OK\r\n");
    } else {
        wsprintf((LPSTR)line, (LPSTR)"JSJIT92_AUTO_FAIL\r\n");
    }
    _lwrite(hf, (LPSTR)line, lstrlen((LPSTR)line));
    _lclose(hf);
}

/* ---------- Painting ---------- */

static void paint_race_card(HDC hdc, const RECT *rc)
{
    BENCH_RES *r = &g_res[g_curBench];
    RECT hdr, badge, ban, tr;
    HBRUSH hb;
    HFONT hfOld;
    char buf[128], ms1[24], ms2[24], spd[24];

    FillRect(hdc, rc, g_hBrushBlack);
    draw_bevel(hdc, rc, 1);

    hdr.left = rc->left + 1;
    hdr.top = rc->top + 1;
    hdr.right = rc->right - 1;
    hdr.bottom = rc->top + 20;
    wsprintf((LPSTR)buf, (LPSTR)"RACE: %s", (LPSTR)g_benches[g_curBench].name);
    draw_panel_hdr(hdc, &hdr, buf, COL_NAVY, COL_YELLOW);

    if (!r->ran) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, COL_SILVER);
        hfOld = (HFONT)SelectObject(hdc, g_hFontFixed);
        TextOut(hdc, rc->left + 12, rc->top + 48, (LPSTR)"Click 'Compile & Race!' to run.", 31);
        SelectObject(hdc, hfOld);
        return;
    }

    /* Status badge in header right */
    badge.left = hdr.right - 92;
    badge.top = hdr.top + 2;
    badge.right = hdr.right - 4;
    badge.bottom = hdr.bottom - 2;
    hb = CreateSolidBrush(r->match ? COL_GREEN : COL_RED);
    FillRect(hdc, &badge, hb);
    DeleteObject(hb);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, r->match ? COL_BLACK : COL_WHITE);
    hfOld = (HFONT)SelectObject(hdc, g_hFontBold);
    DrawText(hdc, (LPSTR)(r->match ? "MATCH=1" : "MISMATCH"), -1, &badge,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Metrics lines */
    fmt_x100(r->interp_ms_x100, ms1);
    fmt_x100(r->jit_ms_x100, ms2);
    fmt_x10(r->speedup_x10, spd);

    SelectObject(hdc, g_hFontFixed);
    SetTextColor(hdc, COL_RED);
    wsprintf((LPSTR)buf, (LPSTR)"JS92: %9ld %6s ms (%lu st)",
             r->interp_res, (LPSTR)ms1, r->interp_steps);
    TextOut(hdc, rc->left + 10, rc->top + 28, (LPSTR)buf, lstrlen((LPSTR)buf));

    SetTextColor(hdc, COL_GREEN);
    wsprintf((LPSTR)buf, (LPSTR)"JIT : %9ld %6s ms (%u B)",
             r->jit_res, (LPSTR)ms2, (UINT)r->code_bytes);
    TextOut(hdc, rc->left + 10, rc->top + 48, (LPSTR)buf, lstrlen((LPSTR)buf));

    SetTextColor(hdc, COL_CYAN);
    if (r->is_jit) {
        wsprintf((LPSTR)buf, (LPSTR)"REAL 80286 JIT  CS=0x%04X  DS=0x%04X",
                 (UINT)r->cs_sel, (UINT)r->ds_sel);
    } else {
        wsprintf((LPSTR)buf, (LPSTR)"FALLBACK (%s)", (LPSTR)r->err);
    }
    TextOut(hdc, rc->left + 10, rc->top + 68, (LPSTR)buf, lstrlen((LPSTR)buf));

    /* Big speedup highlight banner */
    ban.left = rc->left + 10;
    ban.top = rc->top + 94;
    ban.right = rc->right - 10;
    ban.bottom = rc->bottom - 10;
    hb = CreateSolidBrush(r->is_jit ? COL_DARKGREEN : COL_MAROON);
    FillRect(hdc, &ban, hb);
    DeleteObject(hb);
    draw_bevel(hdc, &ban, 0);

    tr = ban;
    SelectObject(hdc, g_hFontBold);
    SetTextColor(hdc, COL_YELLOW);
    if (r->is_jit) {
        wsprintf((LPSTR)buf, (LPSTR)"%sx FASTER!   (%lu JIT reps / %lu ms)",
                 (LPSTR)spd, r->jit_reps, r->jit_elapsed);
    } else {
        wsprintf((LPSTR)buf, (LPSTR)"FALLBACK ACTIVE (1.0x)");
    }
    DrawText(hdc, (LPSTR)buf, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, hfOld);
}

static void paint_bar_chart(HDC hdc, const RECT *rc)
{
    BENCH_RES *r = &g_res[g_curBench];
    RECT hdr, b1, b2;
    HBRUSH hb;
    HFONT hfOld;
    int plotL, plotR, plotW, barW1, barW2;
    char buf[96], ms1[24], ms2[24];
    unsigned long max_v;

    FillRect(hdc, rc, g_hBrushBlack);
    draw_bevel(hdc, rc, 1);

    hdr.left = rc->left + 1;
    hdr.top = rc->top + 1;
    hdr.right = rc->right - 1;
    hdr.bottom = rc->top + 20;
    draw_panel_hdr(hdc, &hdr, "SPEED COMPARISON (SHORTER BAR = FASTER)", COL_NAVY, COL_WHITE);

    if (!r->ran) return;

    plotL = rc->left + 50;
    plotR = rc->right - 14;
    plotW = plotR - plotL;
    if (plotW < 40) return;

    /* Grid lines */
    {
        HPEN hpGrid = CreatePen(PS_SOLID, 1, COL_GRAY);
        HPEN hpOld = (HPEN)SelectObject(hdc, hpGrid);
        int g;
        for (g = 0; g <= 4; g++) {
            int gx = plotL + (plotW * g) / 4;
            MoveTo(hdc, gx, rc->top + 30);
            LineTo(hdc, gx, rc->bottom - 30);
        }
        SelectObject(hdc, hpOld);
        DeleteObject(hpGrid);
    }

    max_v = r->interp_ms_x100;
    if (r->jit_ms_x100 > max_v) max_v = r->jit_ms_x100;
    if (max_v == 0UL) max_v = 1UL;

    barW1 = (int)((r->interp_ms_x100 * (unsigned long)plotW) / max_v);
    if (barW1 < 4) barW1 = 4;

    if (r->speedup_x10 >= 10UL) {
        barW2 = (int)(((unsigned long)plotW * 10UL) / r->speedup_x10);
    } else {
        barW2 = (int)((r->jit_ms_x100 * (unsigned long)plotW) / max_v);
    }
    if (barW2 < 4) barW2 = 4;
    if (barW2 > plotW) barW2 = plotW;

    fmt_x100(r->interp_ms_x100, ms1);
    fmt_x100(r->jit_ms_x100, ms2);

    hfOld = (HFONT)SelectObject(hdc, g_hFontBold);
    SetBkMode(hdc, TRANSPARENT);

    /* JS92 Interp bar */
    SetTextColor(hdc, COL_RED);
    TextOut(hdc, rc->left + 10, rc->top + 42, (LPSTR)"JS92", 4);
    b1.left = plotL;
    b1.top = rc->top + 36;
    b1.right = plotL + barW1;
    b1.bottom = rc->top + 66;
    hb = CreateSolidBrush(COL_RED);
    FillRect(hdc, &b1, hb);
    DeleteObject(hb);
    draw_bevel(hdc, &b1, 0);

    SetTextColor(hdc, COL_WHITE);
    wsprintf((LPSTR)buf, (LPSTR)"%s ms (Interpreter)", (LPSTR)ms1);
    TextOut(hdc, plotL + 6, rc->top + 44, (LPSTR)buf, lstrlen((LPSTR)buf));

    /* x86 JIT bar */
    SetTextColor(hdc, COL_GREEN);
    TextOut(hdc, rc->left + 10, rc->top + 88, (LPSTR)"x86", 3);
    b2.left = plotL;
    b2.top = rc->top + 82;
    b2.right = plotL + barW2;
    b2.bottom = rc->top + 112;
    hb = CreateSolidBrush(COL_GREEN);
    FillRect(hdc, &b2, hb);
    DeleteObject(hb);
    draw_bevel(hdc, &b2, 0);

    SetTextColor(hdc, COL_YELLOW);
    wsprintf((LPSTR)buf, (LPSTR)"%s ms (16-bit x86 JIT)", (LPSTR)ms2);
    TextOut(hdc, plotL + barW2 + 8, rc->top + 90, (LPSTR)buf, lstrlen((LPSTR)buf));

    /* Scale footer */
    SelectObject(hdc, g_hFontFixed);
    SetTextColor(hdc, COL_SILVER);
    wsprintf((LPSTR)buf, (LPSTR)"0 ms");
    TextOut(hdc, plotL, rc->bottom - 24, (LPSTR)buf, lstrlen((LPSTR)buf));
    wsprintf((LPSTR)buf, (LPSTR)"%s ms", (LPSTR)ms1);
    TextOut(hdc, plotR - 66, rc->bottom - 24, (LPSTR)buf, lstrlen((LPSTR)buf));

    SelectObject(hdc, hfOld);
}

static void paint_scoreboard(HDC hdc, const RECT *rc)
{
    RECT hdr, row;
    HFONT hfOld;
    int i, y;
    char buf[128], ms1[24], ms2[24], spd[24];

    FillRect(hdc, rc, g_hBrushBlack);
    draw_bevel(hdc, rc, 1);

    hdr.left = rc->left + 1;
    hdr.top = rc->top + 1;
    hdr.right = rc->right - 1;
    hdr.bottom = rc->top + 20;
    draw_panel_hdr(hdc, &hdr, "ALL 4 BENCHMARKS SCOREBOARD", COL_NAVY, COL_WHITE);

    hfOld = (HFONT)SelectObject(hdc, g_hFontFixed);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, COL_CYAN);
    y = rc->top + 26;
    TextOut(hdc, rc->left + 6, y, (LPSTR)"BENCH     RESULT   OK INTERP  JIT  SPEED  SZ", 44);
    y += 18;

    for (i = 0; i < NUM_BENCHES; i++) {
        BENCH_RES *r = &g_res[i];
        row.left = rc->left + 3;
        row.top = y - 2;
        row.right = rc->right - 3;
        row.bottom = y + 22;

        if (i == g_curBench) {
            FillRect(hdc, &row, g_hBrushNavy);
        }

        if (r->ran) {
            fmt_x100(r->interp_ms_x100, ms1);
            fmt_x100(r->jit_ms_x100, ms2);
            fmt_x10(r->speedup_x10, spd);
            wsprintf((LPSTR)buf, (LPSTR)"%-8s %9ld %d %6s %5s %5sx %3u",
                     (LPSTR)(g_benches[i].btn + 2),
                     r->jit_res,
                     r->match,
                     (LPSTR)ms1,
                     (LPSTR)ms2,
                     (LPSTR)spd,
                     (UINT)r->code_bytes);
            SetTextColor(hdc, (i == g_curBench) ? COL_YELLOW : (r->match ? COL_GREEN : COL_RED));
        } else {
            wsprintf((LPSTR)buf, (LPSTR)"%-8s   (pending)", (LPSTR)(g_benches[i].btn + 2));
            SetTextColor(hdc, COL_GRAY);
        }
        TextOut(hdc, rc->left + 6, y + 2, (LPSTR)buf, lstrlen((LPSTR)buf));
        y += 26;
    }

    SelectObject(hdc, hfOld);
}

static void layout_controls(HWND hwnd)
{
    RECT rc;
    int cw, ch, midX, rightL, srcH, disTop, disH, i, bx;

    GetClientRect(hwnd, &rc);
    cw = rc.right;
    ch = rc.bottom;
    if (cw < 320) cw = 320;
    if (ch < 260) ch = 260;

    /* Toolbar buttons (generous widths so bold Win 3.1 SYSTEM_FONT never clips) */
    bx = 6;
    for (i = 0; i < NUM_BENCHES; i++) {
        int bw = (i == 0) ? 122 : ((i == 1) ? 122 : ((i == 2) ? 100 : 96));
        MoveWindow(g_hBtn[i], bx, 5, bw, 26, TRUE);
        bx += bw + 4;
    }
    MoveWindow(g_hBtnRace, bx + 12, 5, 152, 26, TRUE);
    MoveWindow(g_hBtnAll, bx + 170, 5, 104, 26, TRUE);

    /* Two columns (32-bit long math avoids 16-bit int overflow: 792*49 > 32767!) */
    midX = (int)(((long)cw * 48L) / 100L);
    rightL = midX + 6;

    /* Left: Source editor + x86 disassembly */
    g_rcSrcHdr.left = 6;
    g_rcSrcHdr.top = 38;
    g_rcSrcHdr.right = midX - 2;
    g_rcSrcHdr.bottom = 57;

    srcH = (int)(((long)(ch - 92) * 38L) / 100L);
    if (srcH < 100) srcH = 100;
    MoveWindow(g_hSrc, 6, 58, (midX - 8), srcH, TRUE);

    disTop = 58 + srcH + 6;
    g_rcDisHdr.left = 6;
    g_rcDisHdr.top = disTop;
    g_rcDisHdr.right = midX - 2;
    g_rcDisHdr.bottom = disTop + 19;

    disH = (ch - 26) - (disTop + 20);
    if (disH < 80) disH = 80;
    MoveWindow(g_hDis, 6, disTop + 20, (midX - 8), disH, TRUE);

    /* Right: Race card + Bar chart + Scoreboard */
    g_rcCard.left = rightL;
    g_rcCard.top = 38;
    g_rcCard.right = cw - 6;
    g_rcCard.bottom = 186;

    g_rcChart.left = rightL;
    g_rcChart.top = 192;
    g_rcChart.right = cw - 6;
    g_rcChart.bottom = 342;

    g_rcBoard.left = rightL;
    g_rcBoard.top = 348;
    g_rcBoard.right = cw - 6;
    g_rcBoard.bottom = ch - 26;

    g_rcStatus.left = 4;
    g_rcStatus.top = ch - 22;
    g_rcStatus.right = cw - 4;
    g_rcStatus.bottom = ch - 2;
}

/* ---------- Window Proc ---------- */

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        int i;
        g_hWnd = hwnd;
        g_hFontFixed = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        g_hFontBold = (HFONT)GetStockObject(SYSTEM_FONT);
        g_hFontUI = (HFONT)GetStockObject(ANSI_VAR_FONT);
        g_hBrushBlack = CreateSolidBrush(COL_BLACK);
        g_hBrushNavy = CreateSolidBrush(COL_NAVY);
        g_hBrushSilver = CreateSolidBrush(COL_SILVER);

        g_hDisBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)DIS_BUF_CAP);
        if (g_hDisBuf) {
            g_disBuf = (char FAR *)GlobalLock(g_hDisBuf);
        }

        for (i = 0; i < NUM_BENCHES; i++) {
            g_hBtn[i] = CreateWindow((LPSTR)"BUTTON", (LPSTR)g_benches[i].btn,
                                     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                     0, 0, 80, 24, hwnd, (HMENU)(ID_BTN_B0 + i), g_hInst, NULL);
            SendMessage(g_hBtn[i], WM_SETFONT, (WPARAM)g_hFontUI, 0L);
        }
        g_hBtnRace = CreateWindow((LPSTR)"BUTTON", (LPSTR)"Compile && Race!",
                                  WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                  0, 0, 120, 24, hwnd, (HMENU)ID_BTN_RACE, g_hInst, NULL);
        SendMessage(g_hBtnRace, WM_SETFONT, (WPARAM)g_hFontBold, 0L);

        g_hBtnAll = CreateWindow((LPSTR)"BUTTON", (LPSTR)"Race All 4",
                                 WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                 0, 0, 96, 24, hwnd, (HMENU)ID_BTN_RACE_ALL, g_hInst, NULL);
        SendMessage(g_hBtnAll, WM_SETFONT, (WPARAM)g_hFontUI, 0L);

        g_hSrc = CreateWindow((LPSTR)"EDIT", (LPSTR)"",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                              ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                              0, 0, 100, 100, hwnd, (HMENU)ID_EDIT_SRC, g_hInst, NULL);
        SendMessage(g_hSrc, WM_SETFONT, (WPARAM)g_hFontFixed, 0L);

        g_hDis = CreateWindow((LPSTR)"EDIT", (LPSTR)"",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
                              ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                              0, 0, 100, 100, hwnd, (HMENU)ID_EDIT_DIS, g_hInst, NULL);
        SendMessage(g_hDis, WM_SETFONT, (WPARAM)g_hFontFixed, 0L);

        copy_str(g_status, sizeof(g_status),
                 "JSJIT92 Ready | Win16 AllocDStoCSAlias() 80286 JIT | Zero FPU");
        load_bench_into_editor(g_curBench);
        layout_controls(hwnd);

        if (g_mode == MODE_AUTO || g_mode == MODE_SHOT) {
            SetTimer(hwnd, ID_TIMER_AUTO, 200, NULL);
        } else {
            /* Pre-compile initial benchmark so disassembly is immediately visible */
            if (jj_init(&g_jit)) {
                g_jit_ready = 1;
                jj_compile(&g_jit, (const char FAR *)g_benches[g_curBench].code,
                           str_len_n(g_benches[g_curBench].code));
                update_disasm_pane();
            }
        }
        return 0L;
    }

    case WM_SIZE:
        layout_controls(hwnd);
        InvalidateRect(hwnd, NULL, TRUE);
        return 0L;

    case WM_CTLCOLOR: {
        HDC hdc = (HDC)wParam;
        HWND hCtl = (HWND)LOWORD(lParam);
        WORD ctlType = HIWORD(lParam);
        if (hCtl == g_hDis && (ctlType == CTLCOLOR_STATIC || ctlType == CTLCOLOR_EDIT)) {
            SetTextColor(hdc, COL_CYAN);
            SetBkColor(hdc, COL_BLACK);
            return (LRESULT)(WORD)g_hBrushBlack;
        }
        if (hCtl == g_hSrc && ctlType == CTLCOLOR_EDIT) {
            SetTextColor(hdc, COL_YELLOW);
            SetBkColor(hdc, COL_BLACK);
            return (LRESULT)(WORD)g_hBrushBlack;
        }
        break;
    }

    case WM_COMMAND: {
        WORD id = (WORD)wParam;
        if (id >= ID_BTN_B0 && id < ID_BTN_B0 + NUM_BENCHES) {
            int idx = (int)(id - ID_BTN_B0);
            load_bench_into_editor(idx);
            if (!g_res[idx].ran) {
                race_current_editor();
            } else {
                if (g_jit_ready) {
                    jj_compile(&g_jit, (const char FAR *)g_benches[idx].code,
                               str_len_n(g_benches[idx].code));
                    update_disasm_pane();
                }
                update_status_from_res(&g_res[idx], g_benches[idx].name);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0L;
        }
        if (id == ID_BTN_RACE) {
            race_current_editor();
            return 0L;
        }
        if (id == ID_BTN_RACE_ALL) {
            race_all_benchmarks(g_curBench);
            return 0L;
        }
        break;
    }

    case WM_TIMER:
        if (wParam == ID_TIMER_AUTO) {
            KillTimer(hwnd, ID_TIMER_AUTO);
            race_all_benchmarks(1); /* Select LCG Hash Chain for crisp MUL/shift disasm */
            write_auto_log();
            if (g_mode == MODE_AUTO) {
                SetTimer(hwnd, ID_TIMER_CLOSE, 300, NULL);
            }
            return 0L;
        }
        if (wParam == ID_TIMER_CLOSE) {
            KillTimer(hwnd, ID_TIMER_CLOSE);
            DestroyWindow(hwnd);
            return 0L;
        }
        break;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rcClient, rcBar;
        char hdrBuf[96];

        GetClientRect(hwnd, &rcClient);
        rcBar.left = 0;
        rcBar.top = 0;
        rcBar.right = rcClient.right;
        rcBar.bottom = 36;
        FillRect(hdc, &rcBar, g_hBrushSilver);
        draw_bevel(hdc, &rcBar, 0);

        rcBar.top = 36;
        rcBar.bottom = rcClient.bottom;
        FillRect(hdc, &rcBar, g_hBrushSilver);

        draw_panel_hdr(hdc, &g_rcSrcHdr, "JS92 LOOP SOURCE (EDITABLE)", COL_NAVY, COL_WHITE);

        if (g_jit_ready && g_jit.is_jit) {
            wsprintf((LPSTR)hdrBuf,
                     (LPSTR)"EMITTED 80286 CODE  |  %u B  |  CS=0x%04X",
                     (UINT)g_jit.code_len, (UINT)g_jit.cs_sel);
            draw_panel_hdr(hdc, &g_rcDisHdr, hdrBuf, COL_TEAL, COL_YELLOW);
        } else {
            draw_panel_hdr(hdc, &g_rcDisHdr, "EMITTED 80286 CODE (HEX + ASM)", COL_NAVY, COL_WHITE);
        }

        paint_race_card(hdc, &g_rcCard);
        paint_bar_chart(hdc, &g_rcChart);
        paint_scoreboard(hdc, &g_rcBoard);

        /* Status bar */
        FillRect(hdc, &g_rcStatus, g_hBrushSilver);
        draw_bevel(hdc, &g_rcStatus, 1);
        {
            RECT tr = g_rcStatus;
            HFONT hfOld = (HFONT)SelectObject(hdc, g_hFontUI);
            tr.left += 6;
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, COL_BLACK);
            DrawText(hdc, (LPSTR)g_status, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(hdc, hfOld);
        }

        EndPaint(hwnd, &ps);
        return 0L;
    }

    case WM_DESTROY:
        if (g_jit_ready) {
            jj_free(&g_jit);
            g_jit_ready = 0;
        }
        if (g_vm_ready) {
            j9_free(&g_vm);
            g_vm_ready = 0;
        }
        if (g_disBuf && g_hDisBuf) {
            GlobalUnlock(g_hDisBuf);
            g_disBuf = (char FAR *)0;
        }
        if (g_hDisBuf) {
            GlobalFree(g_hDisBuf);
            g_hDisBuf = (HGLOBAL)0;
        }
        if (g_hBrushBlack) DeleteObject(g_hBrushBlack);
        if (g_hBrushNavy) DeleteObject(g_hBrushNavy);
        if (g_hBrushSilver) DeleteObject(g_hBrushSilver);
        PostQuitMessage(0);
        return 0L;
    }

    return DefWindowProc(hwnd, msg, wParam, lParam);
}

static int parse_mode(LPSTR cmd)
{
    char buf[32];
    int i = 0;
    if (!cmd) return MODE_NORMAL;
    while (*cmd == ' ' || *cmd == '\t') cmd++;
    while (cmd[i] != '\0' && cmd[i] != ' ' && i < 30) {
        char c = cmd[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - ('a' - 'A'));
        buf[i++] = c;
    }
    buf[i] = '\0';
    if (lstrcmp((LPSTR)buf, (LPSTR)"AUTO") == 0) return MODE_AUTO;
    if (lstrcmp((LPSTR)buf, (LPSTR)"SHOT") == 0) return MODE_SHOT;
    return MODE_NORMAL;
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASS wc;
    HWND hwnd;
    MSG msg;

    g_hInst = hInst;
    g_mode = parse_mode(lpCmdLine);

    if (!hPrev) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = (LPSTR)"JsJit92Class";
        if (!RegisterClass(&wc)) return 0;
    }

    hwnd = CreateWindow((LPSTR)"JsJit92Class",
                        (LPSTR)"JSJIT92 - Self-Hosted 16-bit x86 JIT Compiler for JS92",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 792, 580,
                        NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, (g_mode == MODE_SHOT) ? SW_SHOWMAXIMIZED : nCmdShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
