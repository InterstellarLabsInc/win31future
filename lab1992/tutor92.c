#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * TUTOR92.EXE - Interactive 16-bit x86 / Win16 Systems Tutor
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Includes 6 complete lessons + interactive quizzes + ASM16 snippet box:
 *   1. Real Mode Segmentation (SEG:OFF, 1MB limit, A20)
 *   2. Protected-Mode Selectors & LDT/GDT
 *   3. DGROUP 64KB Near Heap & Memory Models
 *   4. GDI Device Contexts & Resource Leaks
 *   5. NE (New Executable) Format
 *   6. Enhanced Mode VxDs & Ring-0 (INT 2Fh 1684h)
 *
 * ASM16 snippet box can be graded locally OR via direct TLS 1.3 Gemini API!
 */

#define NUM_LESSONS   6

#define ID_LESSONS    501
#define ID_LESSON_TXT 502
#define ID_QUIZ_A     503
#define ID_QUIZ_B     504
#define ID_QUIZ_C     505
#define ID_ASM_BOX    506
#define ID_BTN_LOCAL  507
#define ID_BTN_AI     508
#define ID_BTN_NEXTQ  509
#define ID_BTN_KEY    510
#define ID_FEEDBACK   511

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

typedef struct {
    const char *title;
    const char *body;
    const char *q;
    const char *optA;
    const char *optB;
    const char *optC;
    int         ans; /* 0=A, 1=B, 2=C */
    const char *explain;
    const char *challenge;
    const char *starter;
    const char *kw1;
    const char *kw2;
} LESSON;

static const LESSON g_lessons[NUM_LESSONS] = {
    {
        "1. Real Mode SEG:OFF",
        "In 8086 Real Mode, a 20-bit physical address is formed by:\r\n"
        "  PHYS = (SEGMENT << 4) + OFFSET\r\n\r\n"
        "Each segment spans 64KB (0000h..FFFFh), overlapping every 16 bytes\r\n"
        "(one paragraph). Example: B800:0000 points to color text VRAM\r\n"
        "at physical address 0xB8000.\r\n\r\n"
        "The A20 gate controls address line 20: without it, FFFF:0010\r\n"
        "wraps back to 00000h. HIMEM.SYS enables A20 so DOS/Win31 gets HMA!",
        "What physical address does B800:0100 map to?",
        "A) 0xB8100",
        "B) 0xB9000",
        "C) 0x0B810",
        0,
        "Correct! (0xB800 << 4) + 0x0100 = 0xB8000 + 0x100 = 0xB8100.",
        "ASM16: Load B800h into ES and write 0741h ('A') to ES:[0].",
        "mov ax, 0B800h\r\nmov es, ax\r\n; store word here\r\n",
        "es", "0b800"
    },
    {
        "2. PM Selectors & LDT",
        "In 286/386 Protected Mode, segment registers hold 16-bit SELECTORS\r\n"
        "instead of raw paragraph numbers:\r\n"
        "  Bits 15..3: Descriptor Index\r\n"
        "  Bit 2:      TI (0=GDT, 1=LDT)\r\n"
        "  Bits 1..0:  RPL (Ring 0..3)\r\n\r\n"
        "The CPU checks base, limit, and access rights on every load.\r\n"
        "Writing past a segment limit triggers GP Fault (INT 0Dh)!\r\n"
        "Win16 apps run in Ring 3 (or Ring 1 under Standard Mode).",
        "What does bit 2 (TI) of a 16-bit selector pick?",
        "A) Read/Write flag",
        "B) GDT vs LDT table",
        "C) A20 gate state",
        1,
        "Right! TI=0 selects the GDT (Global), TI=1 selects the LDT (Local).",
        "ASM16: Show checking or calling GlobalAlloc / selector load safely.",
        "push ds\r\npop ax\r\ntest ax, 4\r\n; check LDT bit\r\n",
        "ax", "4"
    },
    {
        "3. DGROUP 64KB Heap",
        "In Microsoft C 6.0 Medium Model (-AM):\r\n"
        "  - Code uses FAR pointers (multiple 64KB segments)\r\n"
        "  - Static data, local heap, AND stack share ONE 64KB DGROUP!\r\n\r\n"
        "Putting large JSON/TLS buffers as static arrays overflows DGROUP!\r\n"
        "Solution: allocate big buffers with GlobalAlloc(GMEM_MOVEABLE, ...)\r\n"
        "and lock them temporarily with GlobalLock().",
        "Which memory region shares DGROUP's single 64KB?",
        "A) GlobalAlloc blocks",
        "B) Static data + stack",
        "C) VGA video RAM",
        1,
        "Spot on! Static globals, local heap, and SS:SP stack share DGROUP.",
        "C/ASM16: Write a GlobalAlloc + GlobalLock snippet for 32KB.",
        "HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, 32768UL);\r\n",
        "GlobalAlloc", "GlobalLock"
    },
    {
        "4. GDI Device Contexts",
        "Windows 3.1 shares a tiny 64KB GDI heap across ALL running apps!\r\n"
        "Every GetDC(hWnd) must be paired with ReleaseDC(hWnd, hdc).\r\n"
        "Every CreatePen / CreateSolidBrush MUST be deselected before\r\n"
        "calling DeleteObject() — or GDI leaks kill the whole desktop!\r\n\r\n"
        "Tip: Stock objects (GetStockObject) should never be deleted.",
        "What must you do before DeleteObject(hPen)?",
        "A) Call DestroyWindow",
        "B) Select old pen back",
        "C) Call GlobalFree",
        1,
        "Correct! Always restore the previous object before DeleteObject().",
        "Win16 C: Create a red pen, draw, restore, and delete cleanly.",
        "HPEN p = CreatePen(PS_SOLID, 1, RGB(255,0,0));\r\nHPEN old = SelectObject(hdc, p);\r\n",
        "SelectObject", "DeleteObject"
    },
    {
        "5. NE Executable Format",
        "A Windows 3.1 .EXE is a New Executable (NE) file:\r\n"
        "  - Starts with DOS 'MZ' header (prints 'This program requires...')\r\n"
        "  - Offset 0x3C points to the 'NE' header\r\n"
        "  - Segment table lists CODE/DATA flags (PRELOAD, MOVEABLE)\r\n"
        "  - RC -31 attaches icons/menus/version info and marks Win 3.1!\r\n"
        "  - .DEF file controls EXPORTS, HEAPSIZE, and STACKSIZE.",
        "Which MZ header offset points to the 'NE' header?",
        "A) 0x3C",
        "B) 0x10",
        "C) 0xFE",
        0,
        "Yes! DWORD at MZ+0x3C (e_lfanew) points directly to the 'NE' signature.",
        "ASM16: Read MZ offset 3Ch into AX to locate the NE header.",
        "mov bx, 3Ch\r\nmov ax, es:[bx]\r\n",
        "3c", "ax"
    },
    {
        "6. Enhanced VxD Ring-0",
        "Under Windows 3.1 Enhanced Mode (WIN386.EXE), Virtual Device\r\n"
        "Drivers (.386 VxDs) execute in 32-bit Ring-0 flat mode!\r\n"
        "VxDs can trap ISA I/O ports with Install_IO_Handler and expose\r\n"
        "a Protected-Mode API callback to Win16 apps via:\r\n"
        "  mov ax, 1684h\r\n  mov bx, <DeviceID>\r\n  int 2Fh\r\n"
        "ES:DI returns the far entry point to call directly from Ring-3.",
        "Which INT 2Fh function gets a VxD's PM API entry?",
        "A) AX=1684h",
        "B) AX=4C00h",
        "C) AX=3D00h",
        0,
        "Nailed it! INT 2Fh AX=1684h with BX=DeviceID returns ES:DI entry.",
        "ASM16: Call INT 2Fh to query VxD Device ID 7A1Ah entry point.",
        "mov ax, 1684h\r\nmov bx, 7A1Ah\r\n",
        "1684", "2fh"
    }
};

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hList;
static HWND      g_hLesson;
static HWND      g_hAsm;
static HWND      g_hFeed;
static HWND      g_hOptA;
static HWND      g_hOptB;
static HWND      g_hOptC;
static HWND      g_hKeyDlg;
static HWND      g_hKeyEdit;
static HFONT     g_hFontUI;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;

static char      g_api_key[GEM_MAX_KEY];
static char      g_near_chunk[768];
static char      g_status[144];
static char      g_key_badge[32];
static int       g_cur = 0;
static int       g_passed[NUM_LESSONS];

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

static int str_has_ci(const char *hay, const char *needle) {
    int i, j;
    for (i = 0; hay[i] != 0; i++) {
        j = 0;
        while (needle[j] != 0 && hay[i + j] != 0 &&
               to_lower_ch(hay[i + j]) == to_lower_ch(needle[j])) j++;
        if (needle[j] == 0) return 1;
    }
    return 0;
}

static void far_copy_from_near(char FAR *dst, const char *src, unsigned long len) {
    unsigned long i; for (i = 0; i < len; i++) dst[i] = src[i];
}

static void far_append_cstr(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s) {
    unsigned long i; i = 0;
    while (s[i] != 0 && *pos + 1 < cap) { dst[*pos] = s[i]; (*pos)++; i++; }
    if (*pos < cap) dst[*pos] = 0;
}

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char ch) {
    if (*pos + 1 < cap) { dst[*pos] = ch; (*pos)++; dst[*pos] = 0; }
}

static void far_append_ulong(char FAR *dst, unsigned long *pos, unsigned long cap, unsigned long val) {
    char tmp[16]; int n, i;
    if (val == 0) { far_append_ch(dst, pos, cap, '0'); return; }
    n = 0; while (val > 0 && n < 15) { tmp[n++] = (char)('0' + (val % 10)); val /= 10; }
    for (i = n - 1; i >= 0; i--) far_append_ch(dst, pos, cap, tmp[i]);
}

static void trim_crlf(char *s) {
    int n; n = lstrlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
}

static void update_key_badge(void) {
    int klen; klen = lstrlen(g_api_key);
    if (klen > 0) wsprintf(g_key_badge, "Key: SET (%d)", klen);
    else lstrcpy(g_key_badge, "Key: NONE");
}

static void load_key_from_dos_env(void) {
    LPSTR env, p; const char *target = "GEMINI_API_KEY"; int tlen, i, match, vlen;
    g_api_key[0] = 0;
    env = GetDOSEnvironment();
    if (!env) { update_key_badge(); return; }
    tlen = lstrlen(target); p = env;
    while (*p != 0) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || to_lower_ch(p[i]) != to_lower_ch(target[i])) { match = 0; break; }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1; vlen = 0;
            while (*p != 0 && vlen < GEM_MAX_KEY - 1) g_api_key[vlen++] = *p++;
            g_api_key[vlen] = 0; trim_crlf(g_api_key); break;
        }
        while (*p != 0) p++; p++;
    }
    update_key_badge();
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) InvalidateRect(g_hWnd, NULL, FALSE);
}

static void load_lesson(int idx) {
    char buf[700];
    int i, done;
    if (idx < 0 || idx >= NUM_LESSONS) return;
    g_cur = idx;
    wsprintf(buf, "%s\r\n----------------------------------------\r\n%s\r\n\r\nQUIZ: %s\r\nCHALLENGE: %s",
        (LPSTR)g_lessons[idx].title, (LPSTR)g_lessons[idx].body,
        (LPSTR)g_lessons[idx].q, (LPSTR)g_lessons[idx].challenge);
    SetWindowText(g_hLesson, (LPSTR)buf);
    SetWindowText(g_hOptA, (LPSTR)g_lessons[idx].optA);
    SetWindowText(g_hOptB, (LPSTR)g_lessons[idx].optB);
    SetWindowText(g_hOptC, (LPSTR)g_lessons[idx].optC);
    SetWindowText(g_hAsm, (LPSTR)g_lessons[idx].starter);
    SetWindowText(g_hFeed, "Pick quiz answer A/B/C, or edit the ASM16 box and click Grade Local / AI Grade!");
    done = 0;
    for (i = 0; i < NUM_LESSONS; i++) if (g_passed[i]) done++;
    wsprintf(buf, "Lesson %d/%d | Quizzes Passed: %d/%d", idx + 1, NUM_LESSONS, done, NUM_LESSONS);
    set_status(buf);
}

static void check_quiz(int pick) {
    char msg[200];
    if (pick == g_lessons[g_cur].ans) {
        g_passed[g_cur] = 1;
        SetWindowText(g_hFeed, (LPSTR)g_lessons[g_cur].explain);
        wsprintf(msg, "PASS! Lesson %d quiz correct.", g_cur + 1);
        set_status(msg);
    } else {
        SetWindowText(g_hFeed, "Not quite! Re-read the lesson summary above and try another option.");
        set_status("Try again!");
    }
}

static void grade_local(void) {
    char code[512];
    int h1, h2;
    GetWindowText(g_hAsm, code, sizeof(code));
    h1 = str_has_ci(code, g_lessons[g_cur].kw1);
    h2 = str_has_ci(code, g_lessons[g_cur].kw2);
    if (h1 && h2) {
        SetWindowText(g_hFeed, "LOCAL GRADER: 100/100! Both key constructs present. Click AI Grade for deeper review!");
        set_status("Local grade: PASS (100/100)");
    } else if (h1 || h2) {
        SetWindowText(g_hFeed, "LOCAL GRADER: 50/100. Halfway there — check your segment/register/API calls!");
        set_status("Local grade: PARTIAL (50/100)");
    } else {
        SetWindowText(g_hFeed, "LOCAL GRADER: 0/100. Missing required instructions for this challenge.");
        set_status("Local grade: NEEDS WORK");
    }
}

/* TLS helper */
static int t92_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    NET92_TCP *tcp; unsigned int sent; int r;
    tcp = (NET92_TCP *)io; sent = 0;
    while (sent < len) {
        r = net92_tcp_send(tcp, buf + sent, len - sent);
        if (r < 0) return r; if (r == 0) break; sent += (unsigned int)r;
    }
    return (int)sent;
}

static int t92_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void json_append_escaped(char FAR *dst, unsigned long *pos, unsigned long cap, const char *src) {
    static const char hex[] = "0123456789abcdef";
    unsigned char ch; int i;
    for (i = 0; src[i] != 0; i++) {
        ch = (unsigned char)src[i];
        if (ch == '"') far_append_cstr(dst, pos, cap, "\\\"");
        else if (ch == '\\') far_append_cstr(dst, pos, cap, "\\\\");
        else if (ch == '\n') far_append_cstr(dst, pos, cap, "\\n");
        else if (ch == '\r') far_append_cstr(dst, pos, cap, "\\r");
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
    unsigned long o; unsigned char b; char e; o = 0; out[0] = 0;
    while (pos < jlen) {
        b = (unsigned char)j[pos++];
        if (b == '"') break;
        if (b == '\\' && pos < jlen) {
            e = j[pos++];
            if (e == 'n' || e == 'r') far_append_cstr(out, &o, cap, "\r\n");
            else if (e == 't') far_append_ch(out, &o, cap, ' ');
            else if (e == 'u' && pos + 4 <= jlen) { pos += 4; far_append_ch(out, &o, cap, '?'); }
            else far_append_ch(out, &o, cap, e);
        } else if (b >= 0x20 && b <= 0x7E) far_append_ch(out, &o, cap, (char)b);
    }
    out[o] = 0;
}

static int json_find_str(const char FAR *j, unsigned long jlen, const char *sk, const char *tk, char FAR *out, unsigned long cap) {
    unsigned long p, ks, kl; unsigned int slen, tlen; int depth, sdepth, in_scope; char c;
    slen = sk ? (unsigned int)lstrlen(sk) : 0; tlen = (unsigned int)lstrlen(tk);
    depth = 0; sdepth = -1; in_scope = sk ? 0 : 1; p = 0;
    while (p < jlen) {
        c = j[p];
        if (c == '{' || c == '[') { depth++; p++; }
        else if (c == '}' || c == ']') {
            if (sk && in_scope && depth <= sdepth) { in_scope = 0; sdepth = -1; }
            if (depth > 0) depth--; p++;
        } else if (c == '"') {
            p++; ks = p;
            while (p < jlen) {
                if (j[p] == '\\' && p + 1 < jlen) p += 2;
                else if (j[p] == '"') break; else p++;
            }
            kl = p - ks; if (p < jlen) p++;
            skip_ws(j, jlen, &p);
            if (p < jlen && j[p] == ':') {
                p++; skip_ws(j, jlen, &p);
                if (sk && !in_scope && kl == (unsigned long)slen && far_ieq_n(j + ks, sk, slen)) {
                    in_scope = 1; sdepth = depth; continue;
                }
                if (in_scope && kl == (unsigned long)tlen && far_ieq_n(j + ks, tk, tlen) && p < jlen && j[p] == '"') {
                    decode_jstr(j, jlen, p + 1, out, cap); return 1;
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
    unsigned long i; int code; i = 0;
    while (i < hend && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') i++;
    while (i < hend && raw[i] == ' ') i++;
    code = 0; while (i < hend && raw[i] >= '0' && raw[i] <= '9') { code = code * 10 + (raw[i] - '0'); i++; }
    return code;
}

static int hdr_chunked(const char FAR *raw, unsigned long hend) {
    unsigned long ls, v, i; ls = 0;
    while (ls < hend) {
        if (ls + 18 <= hend && far_ieq_n(raw + ls, "transfer-encoding:", 18)) {
            v = ls + 18;
            while (v < hend && raw[v] != '\r' && raw[v] != '\n') {
                if (v + 7 <= hend && far_ieq_n(raw + v, "chunked", 7)) return 1;
                v++;
            }
        }
        i = ls; while (i < hend && raw[i] != '\n') i++; ls = i + 1;
    }
    return 0;
}

static unsigned long hdr_cl(const char FAR *raw, unsigned long hend, int *found) {
    unsigned long ls, v, i, cl; *found = 0; ls = 0;
    while (ls < hend) {
        if (ls + 15 <= hend && far_ieq_n(raw + ls, "content-length:", 15)) {
            v = ls + 15; while (v < hend && (raw[v] == ' ' || raw[v] == '\t')) v++;
            cl = 0; while (v < hend && raw[v] >= '0' && raw[v] <= '9') { cl = cl * 10 + (unsigned long)(raw[v] - '0'); v++; }
            *found = 1; return cl;
        }
        i = ls; while (i < hend && raw[i] != '\n') i++; ls = i + 1;
    }
    return 0;
}

static int chk_done(const char FAR *src, unsigned long len) {
    unsigned long p, csz; int d; p = 0;
    while (p < len) {
        d = hex_val(src[p]); if (d < 0) return 0;
        csz = 0; while (p < len) { d = hex_val(src[p]); if (d < 0) break; csz = (csz << 4) | (unsigned long)d; p++; }
        while (p < len && src[p] != '\n') p++;
        if (p >= len) return 0; p++;
        if (csz == 0) return 1;
        if (p + csz + 2 > len) return 0;
        p += csz; if (p < len && src[p] == '\r') p++; if (p < len && src[p] == '\n') p++;
    }
    return 0;
}

static unsigned long dec_chk(const char FAR *src, unsigned long slen, char FAR *dst, unsigned long dcap) {
    unsigned long p, out, csz, i; int d; p = 0; out = 0;
    while (p < slen) {
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) p++;
        if (p >= slen) break;
        d = hex_val(src[p]); if (d < 0) break;
        csz = 0; while (p < slen) { d = hex_val(src[p]); if (d < 0) break; csz = (csz << 4) | (unsigned long)d; p++; }
        while (p < slen && src[p] != '\n') p++;
        if (p < slen && src[p] == '\n') p++;
        if (csz == 0) break;
        for (i = 0; i < csz && p < slen; i++, p++) if (out + 1 < dcap) dst[out++] = src[p];
        if (p < slen && src[p] == '\r') p++; if (p < slen && src[p] == '\n') p++;
    }
    dst[out] = 0; return out;
}

static void grade_ai(void) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char FAR *lpReq; char FAR *lpRaw; char FAR *lpBody; char FAR *lpDisp;
    unsigned long req_pos, bs, blen, sent, clen, hend, hskip, total, coff, jlen;
    unsigned int to_send;
    int got_hdr, is_chk, has_cl, r, st, ok;
    char code[256];
    char prompt[460];

    if (lstrlen(g_api_key) == 0) {
        grade_local();
        set_status("No API key set - graded locally instead!");
        return;
    }

    GetWindowText(g_hAsm, code, sizeof(code));
    wsprintf(prompt,
        "You are a 1992 Windows 3.1 systems professor. Grade this student snippet for [%s] (%s). "
        "Student code: %s. Give score out of 100 and brief feedback (max 3 short sentences).",
        (LPSTR)g_lessons[g_cur].title, (LPSTR)g_lessons[g_cur].challenge, (LPSTR)code);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    set_status("TLS 1.3 sending snippet to Gemini grader ...");
    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) { SetCursor(old_cur); set_status(net92_last_err()); return; }
    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) { SetCursor(old_cur); set_status(net92_last_err()); return; }
    tls = NULL;
    r = tls92_connect(&tls, t92_tls_send_cb, t92_tls_recv_cb, &tcp, GEM_HOST);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp); SetCursor(old_cur);
        set_status(tls92_last_err(tls)); if (tls) tls92_close(tls); return;
    }

    lpReq = (char FAR *)GlobalLock(g_hReq);
    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    lpBody = (char FAR *)GlobalLock(g_hBody);
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpReq || !lpRaw || !lpBody || !lpDisp) {
        if (lpReq) GlobalUnlock(g_hReq); if (lpRaw) GlobalUnlock(g_hRaw);
        if (lpBody) GlobalUnlock(g_hBody); if (lpDisp) GlobalUnlock(g_hDisp);
        tls92_close(tls); net92_tcp_close(&tcp); SetCursor(old_cur); return;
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
        if (r < 0) break; sent += to_send;
    }
    if (r >= 0) {
        sent = 0;
        while (sent < jlen) {
            to_send = (unsigned int)((jlen - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (jlen - sent));
            for (coff = 0; coff < to_send; coff++) g_near_chunk[coff] = lpBody[sent + coff];
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) break; sent += to_send;
        }
    }
    for (coff = 0; coff < req_pos; coff++) lpReq[coff] = 0;

    total = 0; lpRaw[0] = 0; got_hdr = 0; is_chk = 0; has_cl = 0; clen = 0; hend = 0; hskip = 0;
    if (r >= 0) {
        while (total + 1 < GEM_RAW_CAP) {
            to_send = (unsigned int)((GEM_RAW_CAP - 1 - total > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (GEM_RAW_CAP - 1 - total));
            r = tls92_recv(tls, (unsigned char *)g_near_chunk, to_send, got_hdr ? 8000 : 18000);
            if (r > 0) {
                far_copy_from_near(lpRaw + total, g_near_chunk, (unsigned long)r);
                total += (unsigned long)r; lpRaw[total] = 0;
                if (!got_hdr) {
                    hend = find_hend(lpRaw, total, &hskip);
                    if (hskip > 0) { got_hdr = 1; is_chk = hdr_chunked(lpRaw, hend); clen = hdr_cl(lpRaw, hend, &has_cl); }
                }
                if (got_hdr) {
                    blen = total - (hend + hskip);
                    if (has_cl && blen >= clen) break;
                    if (is_chk && chk_done(lpRaw + hend + hskip, blen)) break;
                }
            } else break;
        }
    }
    tls92_close(tls); net92_tcp_close(&tcp); SetCursor(old_cur);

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
            SetWindowText(g_hFeed, (LPCSTR)lpDisp);
            set_status("TLS 1.3 Gemini grading complete!");
        } else {
            wsprintf(prompt, "Grader HTTP %d", st);
            set_status(prompt);
        }
    }
    GlobalUnlock(g_hReq); GlobalUnlock(g_hRaw); GlobalUnlock(g_hBody); GlobalUnlock(g_hDisp);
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
        SetFocus(g_hKeyEdit); return 0;
    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hKeyEdit, tmp, sizeof(tmp)); trim_crlf(tmp);
            lstrcpyn(g_api_key, tmp, sizeof(g_api_key)); g_api_key[sizeof(g_api_key) - 1] = 0;
            memset(tmp, 0, sizeof(tmp)); SetWindowText(g_hKeyEdit, "");
            update_key_badge();
            set_status(lstrlen(g_api_key) > 0 ? "API key set in memory" : "API key cleared");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key)); SetWindowText(g_hKeyEdit, "");
            update_key_badge(); set_status("API key cleared"); DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CANCEL) {
            SetWindowText(g_hKeyEdit, ""); DestroyWindow(hDlg);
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
    RECT rc;
    HBRUSH br;
    HFONT oldf;
    int i, sel;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(ANSI_VAR_FONT);
        g_hList = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | LBS_NOTIFY,
            8, 10, 152, 224, hWnd, (HMENU)ID_LESSONS, g_hInst, NULL);
        g_hLesson = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            168, 10, 444, 150, hWnd, (HMENU)ID_LESSON_TXT, g_hInst, NULL);
        g_hOptA = CreateWindow("BUTTON", "A", WS_CHILD | WS_VISIBLE,
            168, 166, 144, 24, hWnd, (HMENU)ID_QUIZ_A, g_hInst, NULL);
        g_hOptB = CreateWindow("BUTTON", "B", WS_CHILD | WS_VISIBLE,
            318, 166, 144, 24, hWnd, (HMENU)ID_QUIZ_B, g_hInst, NULL);
        g_hOptC = CreateWindow("BUTTON", "C", WS_CHILD | WS_VISIBLE,
            468, 166, 144, 24, hWnd, (HMENU)ID_QUIZ_C, g_hInst, NULL);
        g_hAsm = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL,
            168, 196, 444, 68, hWnd, (HMENU)ID_ASM_BOX, g_hInst, NULL);
        g_hFeed = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            168, 298, 444, 58, hWnd, (HMENU)ID_FEEDBACK, g_hInst, NULL);

        CreateWindow("BUTTON", "Grade Local", WS_CHILD | WS_VISIBLE,
            168, 269, 92, 24, hWnd, (HMENU)ID_BTN_LOCAL, g_hInst, NULL);
        CreateWindow("BUTTON", "AI Grade", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            266, 269, 86, 24, hWnd, (HMENU)ID_BTN_AI, g_hInst, NULL);
        CreateWindow("BUTTON", "Next Lesson", WS_CHILD | WS_VISIBLE,
            358, 269, 92, 24, hWnd, (HMENU)ID_BTN_NEXTQ, g_hInst, NULL);
        CreateWindow("BUTTON", "Set Key", WS_CHILD | WS_VISIBLE,
            456, 269, 72, 24, hWnd, (HMENU)ID_BTN_KEY, g_hInst, NULL);

        SendMessage(g_hList, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hLesson, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hAsm, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hFeed, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hOptA, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hOptB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hOptC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        for (i = 0; i < NUM_LESSONS; i++) {
            SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)g_lessons[i].title);
        }
        SendMessage(g_hList, LB_SETCURSEL, 0, 0L);
        load_lesson(0);
        return 0;

    case WM_COMMAND:
        if (LOWORD(wParam) == ID_LESSONS && HIWORD(wParam) == LBN_SELCHANGE) {
            sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
            if (sel >= 0 && sel < NUM_LESSONS) load_lesson(sel);
        } else if (wParam == ID_QUIZ_A) check_quiz(0);
        else if (wParam == ID_QUIZ_B) check_quiz(1);
        else if (wParam == ID_QUIZ_C) check_quiz(2);
        else if (wParam == ID_BTN_LOCAL) grade_local();
        else if (wParam == ID_BTN_AI) grade_ai();
        else if (wParam == ID_BTN_NEXTQ) {
            sel = (g_cur + 1) % NUM_LESSONS;
            SendMessage(g_hList, LB_SETCURSEL, sel, 0L);
            load_lesson(sel);
        } else if (wParam == ID_BTN_KEY) {
            if (!g_hKeyDlg) {
                GetWindowRect(hWnd, &rc);
                g_hKeyDlg = CreateWindow("Tutor92KeyDlg", "Set Gemini API Key",
                    WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                    rc.left + 90, rc.top + 80, 336, 122, hWnd, NULL, g_hInst, NULL);
            } else SetFocus(g_hKeyDlg);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        br = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &rc, br); DeleteObject(br);
        oldf = (HFONT)SelectObject(hdc, g_hFontUI);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 128));
        TextOut(hdc, 10, 246, "16-bit x86 / Win16", 18);
        TextOut(hdc, 10, 262, "6 Built-in Lessons", 18);
        TextOut(hdc, 10, 278, "Local + Gemini AI", 17);
        rc.left = 8; rc.top = rc.bottom - 22; rc.right = rc.right - 8; rc.bottom = rc.bottom - 4;
        br = CreateSolidBrush(RGB(208, 208, 216));
        FillRect(hdc, &rc, br); DeleteObject(br);
        draw_bevel(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, 1);
        rc.left += 4;
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawText(hdc, g_status, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(hdc, lstrlen(g_api_key) > 0 ? RGB(0, 128, 0) : RGB(128, 0, 0));
        rc.right -= 4;
        DrawText(hdc, g_key_badge, -1, &rc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldf);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        memset(g_api_key, 0, sizeof(g_api_key));
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hDisp) GlobalFree(g_hDisp);
        if (g_hReq) GlobalFree(g_hReq);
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

    g_hRaw  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
    g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
    g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
    g_hReq  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);
    if (!g_hRaw || !g_hBody || !g_hDisp || !g_hReq) {
        MessageBox(NULL, "Out of memory", "TUTOR92", MB_OK | MB_ICONSTOP);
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
        wc.lpszClassName = "Tutor92Wnd";
        if (!RegisterClass(&wc)) return 1;

        wc.style         = 0;
        wc.lpfnWndProc   = KeyDlgProc;
        wc.lpszClassName = "Tutor92KeyDlg";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("Tutor92Wnd", "TUTOR92 - Interactive x86-16 / Win16 Systems Tutor",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 628, 412,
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
