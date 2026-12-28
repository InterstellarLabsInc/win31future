/*
 * jsrepl.c - Windows 3.1 Standalone JavaScript Console & IDE (JS92.EXE)
 *
 * Powered by the clean-room 16-bit JS92 engine (zero FPU, far memory pools).
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include "js92.h"

/* Gas limit per execution */
#define JS_GAS_LIMIT      200000UL

/* Far buffer sizes (kept < 32768 for Win16 GetWindowText / _lread signed int safety) */
#define SRC_BUF_CAP       32000U
#define CON_BUF_CAP       32000U
#define TMP_BUF_CAP       32000U
#define PATH_CAP          160

/* Control IDs */
#define ID_BTN_RUN        101
#define ID_BTN_CLEAR      102
#define ID_BTN_LOAD       103
#define ID_BTN_SAVE       104
#define ID_DEMO_FIB       110
#define ID_DEMO_MAP       111
#define ID_DEMO_JSON      112
#define ID_DEMO_GAS       113
#define ID_DEMO_OBJ       114

#define ID_EDIT_SRC       201
#define ID_EDIT_CON       202

#define ID_DLG_PATH       301
#define ID_DLG_OK         302
#define ID_DLG_CANCEL     303

#define ID_TIMER_AUTO     401
#define ID_TIMER_CLOSE    402

/* Layout metrics */
#define TOOLBAR_H         34
#define PANE_HDR_H        19
#define STATUS_H          22
#define PAD_X             4

/* Pure VGA 16-color palette (zero dithering across all Win 3.1 drivers) */
#define COL_NAVY          RGB(0, 0, 128)
#define COL_WHITE         RGB(255, 255, 255)
#define COL_BLACK         RGB(0, 0, 0)
#define COL_PHOSPHOR      RGB(0, 255, 0)
#define COL_FACE          RGB(192, 192, 192)
#define COL_HILITE        RGB(255, 255, 255)
#define COL_SHADOW        RGB(128, 128, 128)

/* Startup modes */
#define MODE_NORMAL       0
#define MODE_AUTO         1
#define MODE_FILE         2

#define NUM_DEMOS         5

typedef struct {
    const char *label;
    const char *title;
    const char *code;
} JS_DEMO;

/* Built-in demos showcasing JS92 features (LF line endings; converted to CRLF for EDIT) */
static const JS_DEMO g_demos[NUM_DEMOS] = {
    {
        "Fib",
        "Demo: Fib / Closures",
        "/* Recursive Fibonacci, closures, arrows & templates */\n"
        "function fib(n) {\n"
        "  if (n <= 1) return n;\n"
        "  return fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "function makeCounter(start) {\n"
        "  var c = start;\n"
        "  return function(step) {\n"
        "    c += step;\n"
        "    return c;\n"
        "  };\n"
        "}\n"
        "var sq = x => x * x;\n"
        "var ctr = makeCounter(10);\n"
        "var f12 = fib(12);\n"
        "console.log(`fib(12) = ${f12}`);\n"
        "console.log(`sq(7) = ${sq(7)}, ctr(+5) = ${ctr(5)}, ctr(+27) = ${ctr(27)}`);\n"
        "console.log('Math.sqrt(144) = ' + Math.sqrt(144));\n"
        "f12;\n"
    },
    {
        "Map/Filter",
        "Demo: Array Map/Filter/Reduce",
        "/* Functional arrays + arrow functions + for..of */\n"
        "var nums = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];\n"
        "var evens = nums.filter(x => x % 2 === 0);\n"
        "var squares = evens.map(x => x * x);\n"
        "var total = squares.reduce((acc, x) => acc + x, 0);\n"
        "console.log('evens   = [' + evens.join(', ') + ']');\n"
        "console.log('squares = [' + squares.join(', ') + ']');\n"
        "var sumOdd = 0;\n"
        "for (var n of nums) {\n"
        "  if (n % 2 !== 0) sumOdd += n;\n"
        "}\n"
        "console.log('sum(odd) = ' + sumOdd);\n"
        "console.log('sum(even^2) = ' + total);\n"
        "total;\n"
    },
    {
        "JSON",
        "Demo: JSON & Strings",
        "/* JSON parse/stringify, Object.keys & String methods */\n"
        "var raw = '{\"os\":\"Win 3.1\",\"year\":1992,\"engine\":\"JS92\",\"tags\":[\"16bit\",\"zero-fpu\"]}';\n"
        "var cfg = JSON.parse(raw);\n"
        "cfg.year = 2026;\n"
        "cfg.engine = cfg.engine.toLowerCase().trim();\n"
        "cfg.tags.push('dos');\n"
        "console.log('keys: ' + Object.keys(cfg).join(', '));\n"
        "console.log('os upper: ' + cfg.os.toUpperCase());\n"
        "var out = JSON.stringify(cfg);\n"
        "console.log('json: ' + out);\n"
        "var parts = 'alpha,beta,gamma'.split(',');\n"
        "console.log('split len: ' + parts.length + ', [1]=' + parts[1]);\n"
        "out;\n"
    },
    {
        "Loop/Gas",
        "Demo: Infinite Loop Gas Guard",
        "/* Gas limiter protects Windows 3.1 from infinite loops! */\n"
        "var i = 0;\n"
        "console.log('Starting infinite loop (gas limit = 200,000 steps)...');\n"
        "while (true) {\n"
        "  i++;\n"
        "}\n"
        "i;\n"
    },
    {
        "Objects",
        "Demo: Objects, Switch & Try/Catch",
        "/* Objects, methods, for..in, switch & try/catch/throw */\n"
        "var calc = {\n"
        "  base: 100,\n"
        "  add: function(x) { return this.base + x; },\n"
        "  label: 'JS92'\n"
        "};\n"
        "for (var k in calc) {\n"
        "  console.log('prop ' + k + ' type=' + (typeof calc[k]));\n"
        "}\n"
        "console.log('calc.add(23) = ' + calc.add(23));\n"
        "function describe(n) {\n"
        "  switch (n) {\n"
        "    case 1: return 'one';\n"
        "    case 2: return 'two';\n"
        "    default: return 'other:' + n;\n"
        "  }\n"
        "}\n"
        "console.log('switch(2) = ' + describe(2) + ', switch(9) = ' + describe(9));\n"
        "try {\n"
        "  throw 'boom';\n"
        "} catch (e) {\n"
        "  console.log('caught: ' + e);\n"
        "}\n"
        "calc.add(23);\n"
    }
};

/* Globals (kept tiny for DGROUP discipline) */
static HINSTANCE g_hInst = NULL;
static HWND g_hMain = NULL;
static HWND g_hEdit = NULL;
static HWND g_hConsole = NULL;
static HWND g_hBtnRun = NULL;
static HWND g_hBtnClear = NULL;
static HWND g_hBtnLoad = NULL;
static HWND g_hBtnSave = NULL;
static HWND g_hBtnDemo[NUM_DEMOS];

static HWND g_hFileDlg = NULL;
static HWND g_hFileEdit = NULL;
static int g_fileDlgSave = 0;

static HFONT g_hFixedFont = NULL;
static HFONT g_hUiFont = NULL;
static HBRUSH g_hBrBlack = NULL;
static HBRUSH g_hBrWhite = NULL;
static HBRUSH g_hBrNavy = NULL;
static HBRUSH g_hBrFace = NULL;

static HGLOBAL g_hVm = NULL;
static HGLOBAL g_hSrcBuf = NULL;
static HGLOBAL g_hConBuf = NULL;
static HGLOBAL g_hTmpBuf = NULL;

static char FAR *g_srcBuf = NULL;
static char FAR *g_conBuf = NULL;
static char FAR *g_tmpBuf = NULL;
static unsigned int g_conLen = 0;
static int g_logLines = 0;
static int g_alertLines = 0;

static char g_statusText[192];
static char g_srcLabel[96];
static char g_curPath[PATH_CAP];
static char g_startupArg[PATH_CAP];
static int g_startupMode = MODE_NORMAL;
static int g_vmReady = 0;

static RECT g_rcEdHdr;
static RECT g_rcConHdr;
static RECT g_rcStatus;

/* ---------- Far-pointer helpers (safe under MSC 6.0 -AM) ---------- */

static unsigned int f_strlen(const char FAR *s)
{
    unsigned int n = 0;
    if (!s) return 0;
    while (s[n] != '\0') n++;
    return n;
}

static void f_copy_str(char FAR *dst, unsigned int cap, const char FAR *src)
{
    unsigned int i = 0;
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    while (i + 1U < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int f_stricmp_ascii(const char FAR *a, const char FAR *b)
{
    unsigned char ca, cb;
    while (*a && *b) {
        ca = (unsigned char)*a++;
        cb = (unsigned char)*b++;
        if (ca >= 'a' && ca <= 'z') ca = (unsigned char)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (unsigned char)(cb - 32);
        if (ca != cb) return (int)ca - (int)cb;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static void trim_near(char *s)
{
    int i, len;
    if (!s) return;
    i = 0;
    while (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n') i++;
    if (i > 0) {
        len = 0;
        while (s[i + len] != '\0') {
            s[len] = s[i + len];
            len++;
        }
        s[len] = '\0';
    }
    len = 0;
    while (s[len] != '\0') len++;
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
           s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
}

/* Format unsigned 32-bit integer with thousands commas (e.g. 200,000) */
static void fmt_u32_comma(unsigned long v, char FAR *out)
{
    char rev[16];
    int n = 0;
    int o = 0;
    int group = 0;
    if (v == 0UL) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    while (v > 0UL && n < 15) {
        if (group == 3) {
            rev[n++] = ',';
            group = 0;
        }
        rev[n++] = (char)('0' + (int)(v % 10UL));
        v /= 10UL;
        group++;
    }
    while (n > 0) {
        out[o++] = rev[--n];
    }
    out[o] = '\0';
}

/* Convert LF (or CRLF) text into clean CRLF for Win 3.1 EDIT controls */
static unsigned int to_crlf(char FAR *dst, unsigned int dst_cap, const char FAR *src, unsigned int src_len)
{
    unsigned int i = 0;
    unsigned int o = 0;
    while (i < src_len && o + 2U < dst_cap) {
        if (src[i] == '\r') {
            dst[o++] = '\r';
            dst[o++] = '\n';
            i++;
            if (i < src_len && src[i] == '\n') i++;
        } else if (src[i] == '\n') {
            dst[o++] = '\r';
            dst[o++] = '\n';
            i++;
        } else {
            dst[o++] = src[i++];
        }
    }
    if (dst_cap > 0) dst[o] = '\0';
    return o;
}

/* Append raw string with LF->CRLF conversion into the far console buffer */
static void con_clear(void)
{
    g_conLen = 0;
    if (g_conBuf) g_conBuf[0] = '\0';
}

static void con_append_raw(const char FAR *s)
{
    unsigned int i = 0;
    if (!g_conBuf || !s) return;
    while (s[i] != '\0' && g_conLen + 3U < CON_BUF_CAP) {
        if (s[i] == '\r') {
            g_conBuf[g_conLen++] = '\r';
            g_conBuf[g_conLen++] = '\n';
            i++;
            if (s[i] == '\n') i++;
        } else if (s[i] == '\n') {
            g_conBuf[g_conLen++] = '\r';
            g_conBuf[g_conLen++] = '\n';
            i++;
        } else {
            g_conBuf[g_conLen++] = s[i++];
        }
    }
    g_conBuf[g_conLen] = '\0';
}

static void con_append_line(const char FAR *prefix, const char FAR *msg)
{
    if (prefix && prefix[0]) con_append_raw(prefix);
    if (msg && msg[0]) con_append_raw(msg);
    con_append_raw((const char FAR *)"\n");
}

static void con_flush(void)
{
    if (!g_hConsole || !g_conBuf) return;
    SetWindowText(g_hConsole, (LPSTR)g_conBuf);
    SendMessage(g_hConsole, EM_SETSEL, 0, MAKELONG(g_conLen, g_conLen));
    SendMessage(g_hConsole, EM_LINESCROLL, 0, MAKELONG(4096, 0));
}

static void set_status(const char *msg)
{
    f_copy_str((char FAR *)g_statusText, sizeof(g_statusText), (const char FAR *)msg);
    if (g_hMain) InvalidateRect(g_hMain, &g_rcStatus, TRUE);
}

static void set_src_label(const char *msg)
{
    f_copy_str((char FAR *)g_srcLabel, sizeof(g_srcLabel), (const char FAR *)msg);
    if (g_hMain) InvalidateRect(g_hMain, &g_rcEdHdr, TRUE);
}

static void set_editor_text(const char FAR *src, unsigned int len)
{
    if (!g_hEdit || !g_tmpBuf) return;
    to_crlf(g_tmpBuf, TMP_BUF_CAP, src, len);
    SetWindowText(g_hEdit, (LPSTR)g_tmpBuf);
}

/* ---------- JS92 callbacks (FAR for Win16 -AM cross-segment calls) ---------- */

void FAR js_log_cb(void FAR *user, const char FAR *msg)
{
    (void)user;
    g_logLines++;
    con_append_line((const char FAR *)"> ", msg ? msg : (const char FAR *)"");
}

void FAR js_alert_cb(void FAR *user, const char FAR *msg)
{
    (void)user;
    g_alertLines++;
    con_append_line((const char FAR *)"[ALERT] ", msg ? msg : (const char FAR *)"");
}

/* ---------- File I/O helpers (Win16 _lopen / _lcreat) ---------- */

static int load_script_file(const char *path)
{
    HFILE hf;
    unsigned int total = 0;
    int rd;
    char lbl[96];

    if (!path || !path[0] || !g_srcBuf) return -1;
    hf = _lopen((LPSTR)path, OF_READ);
    if (hf == (HFILE)-1) {
        wsprintf((LPSTR)lbl, (LPSTR)"Open failed: %s", (LPSTR)path);
        set_status(lbl);
        con_clear();
        con_append_line((const char FAR *)"[ERROR] Cannot open file: ", (const char FAR *)path);
        con_flush();
        return -1;
    }
    while (total < SRC_BUF_CAP - 1U) {
        rd = _lread(hf, (LPSTR)(g_srcBuf + total), (UINT)(SRC_BUF_CAP - 1U - total));
        if (rd <= 0) break;
        total += (unsigned int)rd;
    }
    _lclose(hf);
    g_srcBuf[total] = '\0';

    f_copy_str((char FAR *)g_curPath, sizeof(g_curPath), (const char FAR *)path);
    set_editor_text(g_srcBuf, total);
    wsprintf((LPSTR)lbl, (LPSTR)"File: %s (%u B)", (LPSTR)path, (UINT)total);
    set_src_label(lbl);
    wsprintf((LPSTR)lbl, (LPSTR)"Loaded %u bytes from %s | Gas: 200,000 | Zero FPU", (UINT)total, (LPSTR)path);
    set_status(lbl);
    return 0;
}

static int save_script_file(const char *path)
{
    HFILE hf;
    int len;
    UINT wr;
    char lbl[128];

    if (!path || !path[0] || !g_hEdit || !g_srcBuf) return -1;
    len = GetWindowText(g_hEdit, (LPSTR)g_srcBuf, (int)(SRC_BUF_CAP - 1U));
    if (len < 0) len = 0;
    g_srcBuf[len] = '\0';

    hf = _lcreat((LPSTR)path, 0);
    if (hf == (HFILE)-1) {
        wsprintf((LPSTR)lbl, (LPSTR)"Save failed: %s", (LPSTR)path);
        set_status(lbl);
        return -1;
    }
    if (len > 0) {
        wr = _lwrite(hf, (LPSTR)g_srcBuf, (UINT)len);
        if (wr != (UINT)len) {
            _lclose(hf);
            wsprintf((LPSTR)lbl, (LPSTR)"Write incomplete: %s", (LPSTR)path);
            set_status(lbl);
            return -1;
        }
    }
    _lclose(hf);

    f_copy_str((char FAR *)g_curPath, sizeof(g_curPath), (const char FAR *)path);
    wsprintf((LPSTR)lbl, (LPSTR)"File: %s (%d B)", (LPSTR)path, len);
    set_src_label(lbl);
    wsprintf((LPSTR)lbl, (LPSTR)"Saved %d bytes to %s | Zero FPU", len, (LPSTR)path);
    set_status(lbl);
    return 0;
}

/* ---------- Engine execution ---------- */

static int run_js_code(const char FAR *src, unsigned int len,
                       int *out_rc, unsigned long *out_steps, unsigned long *out_ms,
                       char FAR *out_ret, int ret_max,
                       char FAR *out_err, int err_max)
{
    J9_VM FAR *vm;
    J9_VAL res;
    DWORD t0, t1;
    unsigned long steps, ms;
    int rc;
    char stepsStr[20];
    char line[256];
    char retShort[80];
    char errShort[96];
    const char FAR *ep;

    if (out_rc) *out_rc = -1;
    if (out_steps) *out_steps = 0;
    if (out_ms) *out_ms = 0;
    if (out_ret && ret_max > 0) out_ret[0] = '\0';
    if (out_err && err_max > 0) out_err[0] = '\0';

    con_clear();
    g_logLines = 0;
    g_alertLines = 0;

    if (!g_hVm) {
        con_append_line((const char FAR *)"[ERROR] ", (const char FAR *)"VM buffer allocation failed");
        con_flush();
        set_status("ERR | VM not initialized | Zero FPU");
        return -1;
    }

    vm = (J9_VM FAR *)GlobalLock(g_hVm);
    if (!vm) {
        con_append_line((const char FAR *)"[ERROR] ", (const char FAR *)"GlobalLock(VM) failed");
        con_flush();
        set_status("ERR | GlobalLock failed | Zero FPU");
        return -1;
    }

    if (!g_vmReady) {
        if (j9_init(vm) != 0) {
            GlobalUnlock(g_hVm);
            con_append_line((const char FAR *)"[ERROR] ", (const char FAR *)"j9_init() failed (out of far memory?)");
            con_flush();
            set_status("ERR | j9_init failed | Zero FPU");
            return -1;
        }
        g_vmReady = 1;
    } else {
        j9_reset(vm);
    }

    j9_set_gas(vm, JS_GAS_LIMIT);
    j9_set_io(vm, (void FAR *)NULL, js_log_cb, js_alert_cb);

    res.type = J9_UNDEF;
    res.flags = 0;
    res.len = 0;
    res.i = 0;

    t0 = GetTickCount();
    rc = j9_eval(vm, src, len, &res);
    t1 = GetTickCount();

    ms = (unsigned long)(t1 - t0);
    steps = j9_steps(vm);
    fmt_u32_comma(steps, (char FAR *)stepsStr);

    if (out_rc) *out_rc = rc;
    if (out_steps) *out_steps = steps;
    if (out_ms) *out_ms = ms;

    if (rc == 0) {
        if (g_tmpBuf) {
            j9_to_str(vm, res, g_tmpBuf, 512);
            if (out_ret && ret_max > 0) f_copy_str(out_ret, (unsigned int)ret_max, g_tmpBuf);
            con_append_line((const char FAR *)"=> ", g_tmpBuf);
            f_copy_str((char FAR *)retShort, sizeof(retShort), g_tmpBuf);
        } else {
            retShort[0] = '\0';
        }
        wsprintf((LPSTR)line,
                 (LPSTR)"--- OK | %s steps | %lu ms | logs=%d | alerts=%d ---\n",
                 (LPSTR)stepsStr, ms, g_logLines, g_alertLines);
        con_append_raw((const char FAR *)line);

        wsprintf((LPSTR)line,
                 (LPSTR)"OK | %s steps | %lu ms | Ret: %s | Gas: 200,000 | Zero FPU",
                 (LPSTR)stepsStr, ms, (LPSTR)retShort);
        set_status(line);
    } else {
        ep = j9_err(vm);
        if (!ep || !ep[0]) ep = (const char FAR *)"Runtime or syntax error";
        if (out_err && err_max > 0) f_copy_str(out_err, (unsigned int)err_max, ep);
        f_copy_str((char FAR *)errShort, sizeof(errShort), ep);

        con_append_line((const char FAR *)"[ERROR] ", ep);
        wsprintf((LPSTR)line,
                 (LPSTR)"--- ERR (rc=%d) | %s steps | %lu ms | logs=%d ---\n",
                 rc, (LPSTR)stepsStr, ms, g_logLines);
        con_append_raw((const char FAR *)line);

        wsprintf((LPSTR)line,
                 (LPSTR)"ERR (%d) | %s steps | %lu ms | %s | Zero FPU",
                 rc, (LPSTR)stepsStr, ms, (LPSTR)errShort);
        set_status(line);
    }

    GlobalUnlock(g_hVm);
    con_flush();
    return rc;
}

static int run_editor_script(void)
{
    int len;
    if (!g_hEdit || !g_srcBuf) return -1;
    len = GetWindowText(g_hEdit, (LPSTR)g_srcBuf, (int)(SRC_BUF_CAP - 1U));
    if (len < 0) len = 0;
    g_srcBuf[len] = '\0';
    return run_js_code(g_srcBuf, (unsigned int)len, NULL, NULL, NULL, NULL, 0, NULL, 0);
}

static void load_demo(int idx)
{
    unsigned int len;
    if (idx < 0 || idx >= NUM_DEMOS) return;
    len = f_strlen((const char FAR *)g_demos[idx].code);
    set_editor_text((const char FAR *)g_demos[idx].code, len);
    set_src_label(g_demos[idx].title);
    wsprintf((LPSTR)g_statusText, (LPSTR)"Loaded %s - press Run [F5] | Gas: 200,000 | Zero FPU",
             (LPSTR)g_demos[idx].label);
    InvalidateRect(g_hMain, &g_rcStatus, TRUE);
}

/* ---------- AUTO mode E2E verification -> C:\LOGS\JS92.LOG ---------- */

static void log_write_str(HFILE hf, const char FAR *s)
{
    unsigned int n;
    if (hf == (HFILE)-1 || !s) return;
    n = f_strlen(s);
    if (n > 0) _lwrite(hf, (LPSTR)s, (UINT)n);
}

static void run_auto_e2e(HWND hWnd)
{
    HFILE hf;
    int i, rc;
    int all_ok = 1;
    unsigned long steps, ms;
    char retBuf[128];
    char errBuf[128];
    char line[320];
    int pass;

    hf = _lcreat((LPSTR)"C:\\LOGS\\JS92.LOG", 0);
    if (hf != (HFILE)-1) {
        log_write_str(hf, (const char FAR *)"=== JS92.EXE AUTO E2E LOG ===\r\n");
    }

    /* Run demos 1..4 first, then finish on demo 0 (Fib) so it remains visible */
    for (i = 1; i <= NUM_DEMOS; i++) {
        int d = (i == NUM_DEMOS) ? 0 : i;
        load_demo(d);
        UpdateWindow(hWnd);
        rc = run_js_code((const char FAR *)g_demos[d].code,
                         f_strlen((const char FAR *)g_demos[d].code),
                         NULL, &steps, &ms,
                         (char FAR *)retBuf, (int)sizeof(retBuf),
                         (char FAR *)errBuf, (int)sizeof(errBuf));
        UpdateWindow(hWnd);

        /* Demo 3 (Loop/Gas) MUST abort via the gas limiter; all others MUST return 0 */
        if (d == 3) {
            pass = (rc != 0 && steps >= JS_GAS_LIMIT);
        } else {
            pass = (rc == 0);
        }
        if (!pass) all_ok = 0;

        if (hf != (HFILE)-1) {
            wsprintf((LPSTR)line,
                     (LPSTR)"[DEMO %d: %s] %s | rc=%d | steps=%lu | ms=%lu | logs=%d | ret=%s | err=%s\r\n",
                     d, (LPSTR)g_demos[d].label, (LPSTR)(pass ? "PASS" : "FAIL"),
                     rc, steps, ms, g_logLines,
                     (LPSTR)retBuf, (LPSTR)errBuf);
            log_write_str(hf, (const char FAR *)line);
            if (d == 0 && g_conBuf) {
                log_write_str(hf, (const char FAR *)"--- DEFAULT DEMO CONSOLE ---\r\n");
                log_write_str(hf, g_conBuf);
                log_write_str(hf, (const char FAR *)"--- END DEFAULT DEMO CONSOLE ---\r\n");
            }
        }
    }

    if (hf != (HFILE)-1) {
        log_write_str(hf, (const char FAR *)(all_ok ? "JS92_AUTO_OK\r\n" : "JS92_AUTO_FAIL\r\n"));
        _lclose(hf);
    }

    /* Briefly keep window visible, then exit cleanly for automated runs */
    SetTimer(hWnd, ID_TIMER_CLOSE, 400, NULL);
}

/* ---------- Modal Load/Save .JS dialog ---------- */

long FAR PASCAL _export FileDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char path[PATH_CAP];
    const char *prompt;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        prompt = g_fileDlgSave ? "Save JavaScript file path:" : "Load JavaScript file path:";
        CreateWindow("STATIC", prompt,
            WS_CHILD | WS_VISIBLE, 12, 10, 316, 18, hDlg, NULL, g_hInst, NULL);
        g_hFileEdit = CreateWindow("EDIT", g_curPath[0] ? g_curPath : "C:\\TMP\\SCRIPT.JS",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            12, 32, 316, 22, hDlg, (HMENU)ID_DLG_PATH, g_hInst, NULL);
        CreateWindow("BUTTON", g_fileDlgSave ? "Save" : "Load",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            168, 64, 74, 24, hDlg, (HMENU)ID_DLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel",
            WS_CHILD | WS_VISIBLE,
            254, 64, 74, 24, hDlg, (HMENU)ID_DLG_CANCEL, g_hInst, NULL);
        if (g_hFixedFont) {
            SendMessage(g_hFileEdit, WM_SETFONT, (WPARAM)g_hFixedFont, FALSE);
        }
        SendMessage(g_hFileEdit, EM_LIMITTEXT, PATH_CAP - 1, 0L);
        SetFocus(g_hFileEdit);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hFileEdit, (LPSTR)path, (int)sizeof(path));
            trim_near(path);
            DestroyWindow(hDlg);
            if (path[0]) {
                if (g_fileDlgSave) save_script_file(path);
                else load_script_file(path);
            }
        } else if (wParam == ID_DLG_CANCEL) {
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(hDlg);
        return 0;

    case WM_DESTROY:
        g_hFileDlg = NULL;
        g_hFileEdit = NULL;
        EnableWindow(g_hMain, TRUE);
        SetActiveWindow(g_hMain);
        if (g_hEdit) SetFocus(g_hEdit);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_file_dialog(int is_save)
{
    RECT rc;
    int dx, dy;
    if (g_hFileDlg) {
        SetActiveWindow(g_hFileDlg);
        return;
    }
    g_fileDlgSave = is_save;
    GetWindowRect(g_hMain, &rc);
    dx = rc.left + 160;
    dy = rc.top + 140;
    if (dx < 8) dx = 8;
    if (dy < 8) dy = 8;

    EnableWindow(g_hMain, FALSE);
    g_hFileDlg = CreateWindow("Js92FileDlgClass",
        is_save ? "Save .JS File" : "Load .JS File",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        dx, dy, 348, 126, g_hMain, NULL, g_hInst, NULL);
    ShowWindow(g_hFileDlg, SW_SHOW);
    UpdateWindow(g_hFileDlg);
}

/* ---------- Layout & GDI painting ---------- */

static void layout_controls(int cw, int ch)
{
    int body_top, body_h, avail, ed_h, con_h;
    int ed_hdr_y, ed_y, con_hdr_y, con_y, st_y;

    if (cw < 200) cw = 200;
    if (ch < 160) ch = 160;

    body_top = TOOLBAR_H;
    st_y = ch - STATUS_H;
    body_h = st_y - body_top;
    avail = body_h - (2 * PANE_HDR_H) - 6;
    if (avail < 80) avail = 80;

    ed_h = (avail * 56) / 100;
    con_h = avail - ed_h;

    ed_hdr_y = body_top + 2;
    ed_y = ed_hdr_y + PANE_HDR_H;
    con_hdr_y = ed_y + ed_h + 2;
    con_y = con_hdr_y + PANE_HDR_H;

    g_rcEdHdr.left = PAD_X;
    g_rcEdHdr.top = ed_hdr_y;
    g_rcEdHdr.right = cw - PAD_X;
    g_rcEdHdr.bottom = ed_hdr_y + PANE_HDR_H;

    g_rcConHdr.left = PAD_X;
    g_rcConHdr.top = con_hdr_y;
    g_rcConHdr.right = cw - PAD_X;
    g_rcConHdr.bottom = con_hdr_y + PANE_HDR_H;

    g_rcStatus.left = 0;
    g_rcStatus.top = st_y;
    g_rcStatus.right = cw;
    g_rcStatus.bottom = ch;

    if (g_hEdit) {
        MoveWindow(g_hEdit, PAD_X, ed_y, cw - (2 * PAD_X), ed_h, TRUE);
    }
    if (g_hConsole) {
        MoveWindow(g_hConsole, PAD_X, con_y, cw - (2 * PAD_X), con_h, TRUE);
    }
}

static void draw_bevel_rect(HDC hdc, RECT *rc, int sunken)
{
    HPEN pTop, pBot, pOld;
    pTop = CreatePen(PS_SOLID, 1, sunken ? COL_SHADOW : COL_HILITE);
    pBot = CreatePen(PS_SOLID, 1, sunken ? COL_HILITE : COL_SHADOW);
    pOld = (HPEN)SelectObject(hdc, pTop);
    MoveTo(hdc, rc->left, rc->bottom - 1);
    LineTo(hdc, rc->left, rc->top);
    LineTo(hdc, rc->right - 1, rc->top);
    SelectObject(hdc, pBot);
    MoveTo(hdc, rc->right - 1, rc->top);
    LineTo(hdc, rc->right - 1, rc->bottom - 1);
    LineTo(hdc, rc->left, rc->bottom - 1);
    SelectObject(hdc, pOld);
    DeleteObject(pTop);
    DeleteObject(pBot);
}

static void paint_main(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rcClient, rcBar, rcIn;
    HFONT oldFont;
    HPEN pOld, pDk, pLt;
    int oldBk;
    COLORREF oldTxt;

    hdc = BeginPaint(hWnd, &ps);
    GetClientRect(hWnd, &rcClient);

    /* Toolbar background + bottom etched rule */
    rcBar.left = 0;
    rcBar.top = 0;
    rcBar.right = rcClient.right;
    rcBar.bottom = TOOLBAR_H;
    FillRect(hdc, &rcBar, g_hBrFace);

    pDk = CreatePen(PS_SOLID, 1, COL_SHADOW);
    pLt = CreatePen(PS_SOLID, 1, COL_HILITE);
    pOld = (HPEN)SelectObject(hdc, pDk);
    MoveTo(hdc, 0, TOOLBAR_H - 2);
    LineTo(hdc, rcClient.right, TOOLBAR_H - 2);
    /* Vertical separator between action buttons and demo buttons */
    MoveTo(hdc, 278, 5);
    LineTo(hdc, 278, TOOLBAR_H - 6);
    SelectObject(hdc, pLt);
    MoveTo(hdc, 0, TOOLBAR_H - 1);
    LineTo(hdc, rcClient.right, TOOLBAR_H - 1);
    MoveTo(hdc, 279, 5);
    LineTo(hdc, 279, TOOLBAR_H - 6);
    SelectObject(hdc, pOld);
    DeleteObject(pDk);
    DeleteObject(pLt);

    oldFont = (HFONT)SelectObject(hdc, g_hUiFont);
    oldBk = SetBkMode(hdc, TRANSPARENT);
    oldTxt = SetTextColor(hdc, COL_WHITE);

    /* Editor header bar */
    FillRect(hdc, &g_rcEdHdr, g_hBrNavy);
    rcIn = g_rcEdHdr;
    rcIn.left += 6;
    rcIn.right -= 6;
    DrawText(hdc, (LPSTR)"EDITOR - JS92 Source (F5 to Run)", -1, &rcIn,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    DrawText(hdc, (LPSTR)g_srcLabel, -1, &rcIn,
             DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    /* Console header bar */
    FillRect(hdc, &g_rcConHdr, g_hBrNavy);
    rcIn = g_rcConHdr;
    rcIn.left += 6;
    rcIn.right -= 6;
    DrawText(hdc, (LPSTR)"CONSOLE - Output / Return / Errors (Read-Only)", -1, &rcIn,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    DrawText(hdc, (LPSTR)"Gas: 200,000 steps", -1, &rcIn,
             DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    /* Status bar */
    FillRect(hdc, &g_rcStatus, g_hBrFace);
    rcIn = g_rcStatus;
    rcIn.left += 2;
    rcIn.top += 2;
    rcIn.right -= 2;
    rcIn.bottom -= 2;
    draw_bevel_rect(hdc, &rcIn, 1);
    rcIn.left += 6;
    rcIn.right -= 6;
    SetTextColor(hdc, COL_BLACK);
    DrawText(hdc, (LPSTR)g_statusText, -1, &rcIn,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SetTextColor(hdc, oldTxt);
    SetBkMode(hdc, oldBk);
    SelectObject(hdc, oldFont);
    EndPaint(hWnd, &ps);
}

/* ---------- Main Window Procedure ---------- */

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    int i, x;
    int demoW[NUM_DEMOS];
    RECT rc;
    HWND hCtrl;
    int ctlType;

    switch (msg) {
    case WM_CREATE:
        g_hMain = hWnd;
        g_hFixedFont = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        g_hUiFont = (HFONT)GetStockObject(SYSTEM_FONT);
        g_hBrBlack = CreateSolidBrush(COL_BLACK);
        g_hBrWhite = CreateSolidBrush(COL_WHITE);
        g_hBrNavy = CreateSolidBrush(COL_NAVY);
        g_hBrFace = CreateSolidBrush(COL_FACE);

        g_hVm = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(J9_VM));
        g_hSrcBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)SRC_BUF_CAP);
        g_hConBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)CON_BUF_CAP);
        g_hTmpBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)TMP_BUF_CAP);
        if (g_hSrcBuf) g_srcBuf = (char FAR *)GlobalLock(g_hSrcBuf);
        if (g_hConBuf) g_conBuf = (char FAR *)GlobalLock(g_hConBuf);
        if (g_hTmpBuf) g_tmpBuf = (char FAR *)GlobalLock(g_hTmpBuf);

        /* Top toolbar action buttons */
        g_hBtnRun = CreateWindow("BUTTON", "Run [F5]",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            6, 5, 76, 23, hWnd, (HMENU)ID_BTN_RUN, g_hInst, NULL);
        g_hBtnClear = CreateWindow("BUTTON", "Clear",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            86, 5, 52, 23, hWnd, (HMENU)ID_BTN_CLEAR, g_hInst, NULL);
        g_hBtnLoad = CreateWindow("BUTTON", "Load .JS",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            142, 5, 64, 23, hWnd, (HMENU)ID_BTN_LOAD, g_hInst, NULL);
        g_hBtnSave = CreateWindow("BUTTON", "Save .JS",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            210, 5, 64, 23, hWnd, (HMENU)ID_BTN_SAVE, g_hInst, NULL);

        /* Demo quick-load buttons */
        demoW[0] = 38;  /* Fib */
        demoW[1] = 74;  /* Map/Filter */
        demoW[2] = 48;  /* JSON */
        demoW[3] = 68;  /* Loop/Gas */
        demoW[4] = 60;  /* Objects */
        x = 286;
        for (i = 0; i < NUM_DEMOS; i++) {
            g_hBtnDemo[i] = CreateWindow("BUTTON", g_demos[i].label,
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                x, 5, demoW[i], 23, hWnd, (HMENU)(ID_DEMO_FIB + i), g_hInst, NULL);
            x += demoW[i] + 4;
        }

        /* Upper source EDIT pane */
        g_hEdit = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN,
            4, 56, 660, 200, hWnd, (HMENU)ID_EDIT_SRC, g_hInst, NULL);

        /* Lower read-only console EDIT pane */
        g_hConsole = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
            4, 280, 660, 140, hWnd, (HMENU)ID_EDIT_CON, g_hInst, NULL);

        SendMessage(g_hEdit, WM_SETFONT, (WPARAM)g_hFixedFont, FALSE);
        SendMessage(g_hConsole, WM_SETFONT, (WPARAM)g_hFixedFont, FALSE);
        SendMessage(g_hEdit, EM_LIMITTEXT, (WPARAM)(SRC_BUF_CAP - 1U), 0L);
        SendMessage(g_hConsole, EM_LIMITTEXT, (WPARAM)(CON_BUF_CAP - 1U), 0L);

        GetClientRect(hWnd, &rc);
        layout_controls(rc.right, rc.bottom);

        /* Initial banner */
        con_clear();
        con_append_raw((const char FAR *)"JS92 - Clean-Room 16-bit JavaScript Console for Windows 3.1\n");
        con_append_raw((const char FAR *)"Engine: integer long VM | Zero FPU | Far memory pools | Gas: 200,000 steps\n");
        con_append_raw((const char FAR *)"Press Run [F5] or choose a demo button above.\n");
        con_flush();

        if (g_startupMode == MODE_FILE && g_startupArg[0]) {
            load_script_file(g_startupArg);
            SetTimer(hWnd, ID_TIMER_AUTO, 150, NULL);
        } else {
            load_demo(0);
            f_copy_str((char FAR *)g_statusText, sizeof(g_statusText),
                       (const char FAR *)"JS92 Ready | Gas: 200,000 steps | Zero FPU");
            if (g_startupMode == MODE_AUTO) {
                SetTimer(hWnd, ID_TIMER_AUTO, 150, NULL);
            }
        }
        return 0;

    case WM_SIZE:
        layout_controls((int)LOWORD(lParam), (int)HIWORD(lParam));
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;

    case WM_CTLCOLOR:
        /* Note: in Win 3.1, ES_READONLY EDIT sends CTLCOLOR_STATIC! */
        hCtrl = (HWND)LOWORD(lParam);
        ctlType = (int)HIWORD(lParam);
        if (hCtrl == g_hConsole && (ctlType == CTLCOLOR_STATIC || ctlType == CTLCOLOR_EDIT)) {
            SetTextColor((HDC)wParam, COL_PHOSPHOR);
            SetBkColor((HDC)wParam, COL_BLACK);
            return (long)(WORD)g_hBrBlack;
        }
        if (hCtrl == g_hEdit && ctlType == CTLCOLOR_EDIT) {
            SetTextColor((HDC)wParam, COL_BLACK);
            SetBkColor((HDC)wParam, COL_WHITE);
            return (long)(WORD)g_hBrWhite;
        }
        break;

    case WM_COMMAND:
        if (wParam == ID_BTN_RUN) {
            run_editor_script();
            return 0;
        } else if (wParam == ID_BTN_CLEAR) {
            con_clear();
            con_flush();
            set_status("Console cleared | Gas: 200,000 steps | Zero FPU");
            return 0;
        } else if (wParam == ID_BTN_LOAD) {
            open_file_dialog(0);
            return 0;
        } else if (wParam == ID_BTN_SAVE) {
            open_file_dialog(1);
            return 0;
        } else if (wParam >= ID_DEMO_FIB && wParam < ID_DEMO_FIB + NUM_DEMOS) {
            load_demo((int)(wParam - ID_DEMO_FIB));
            return 0;
        }
        break;

    case WM_TIMER:
        if (wParam == ID_TIMER_AUTO) {
            KillTimer(hWnd, ID_TIMER_AUTO);
            if (g_startupMode == MODE_AUTO) {
                run_auto_e2e(hWnd);
            } else if (g_startupMode == MODE_FILE) {
                run_editor_script();
            }
            return 0;
        } else if (wParam == ID_TIMER_CLOSE) {
            KillTimer(hWnd, ID_TIMER_CLOSE);
            PostMessage(hWnd, WM_CLOSE, 0, 0L);
            return 0;
        }
        break;

    case WM_PAINT:
        paint_main(hWnd);
        return 0;

    case WM_DESTROY:
        if (g_hVm) {
            if (g_vmReady) {
                J9_VM FAR *vm = (J9_VM FAR *)GlobalLock(g_hVm);
                if (vm) {
                    j9_free(vm);
                    GlobalUnlock(g_hVm);
                }
                g_vmReady = 0;
            }
            GlobalFree(g_hVm);
            g_hVm = NULL;
        }
        if (g_hSrcBuf) { GlobalUnlock(g_hSrcBuf); GlobalFree(g_hSrcBuf); g_hSrcBuf = NULL; g_srcBuf = NULL; }
        if (g_hConBuf) { GlobalUnlock(g_hConBuf); GlobalFree(g_hConBuf); g_hConBuf = NULL; g_conBuf = NULL; }
        if (g_hTmpBuf) { GlobalUnlock(g_hTmpBuf); GlobalFree(g_hTmpBuf); g_hTmpBuf = NULL; g_tmpBuf = NULL; }
        if (g_hBrBlack) { DeleteObject(g_hBrBlack); g_hBrBlack = NULL; }
        if (g_hBrWhite) { DeleteObject(g_hBrWhite); g_hBrWhite = NULL; }
        if (g_hBrNavy)  { DeleteObject(g_hBrNavy);  g_hBrNavy  = NULL; }
        if (g_hBrFace)  { DeleteObject(g_hBrFace);  g_hBrFace  = NULL; }
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProc(hWnd, msg, wParam, lParam);
}

/* ---------- WinMain ---------- */

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    int i, n;

    g_hInst = hInst;
    g_curPath[0] = '\0';
    g_startupArg[0] = '\0';
    g_startupMode = MODE_NORMAL;

    for (i = 0; i < NUM_DEMOS; i++) g_hBtnDemo[i] = NULL;
    f_copy_str((char FAR *)g_statusText, sizeof(g_statusText),
               (const char FAR *)"JS92 Ready | Gas: 200,000 steps | Zero FPU");
    f_copy_str((char FAR *)g_srcLabel, sizeof(g_srcLabel),
               (const char FAR *)"Demo: Fib");

    if (lpCmd && lpCmd[0]) {
        i = 0;
        n = 0;
        while (lpCmd[i] == ' ' || lpCmd[i] == '\t' || lpCmd[i] == '"') i++;
        while (lpCmd[i] && lpCmd[i] != '"' && n < (int)sizeof(g_startupArg) - 1) {
            g_startupArg[n++] = lpCmd[i++];
        }
        g_startupArg[n] = '\0';
        trim_near(g_startupArg);
        if (g_startupArg[0]) {
            if (f_stricmp_ascii((const char FAR *)g_startupArg, (const char FAR *)"AUTO") == 0) {
                g_startupMode = MODE_AUTO;
            } else {
                g_startupMode = MODE_FILE;
            }
        }
    }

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
        wc.lpszClassName = "Js92ReplClass";
        if (!RegisterClass(&wc)) return 1;

        wc.style = 0;
        wc.lpfnWndProc = FileDlgProc;
        wc.hIcon = NULL;
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = "Js92FileDlgClass";
        if (!RegisterClass(&wc)) return 1;
    }

    hWnd = CreateWindow("Js92ReplClass", "JS92 - Windows 3.1 JavaScript Console & IDE",
                        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                        60, 40, 680, 480,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return 1;

    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        if (g_hFileDlg && msg.message == WM_KEYDOWN) {
            if (msg.wParam == VK_RETURN) {
                SendMessage(g_hFileDlg, WM_COMMAND, ID_DLG_OK, 0L);
                continue;
            } else if (msg.wParam == VK_ESCAPE) {
                SendMessage(g_hFileDlg, WM_COMMAND, ID_DLG_CANCEL, 0L);
                continue;
            }
        } else if (!g_hFileDlg && msg.message == WM_KEYDOWN && msg.wParam == VK_F5) {
            run_editor_script();
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    return (int)msg.wParam;
}
