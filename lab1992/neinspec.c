#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/* NEINSPEC.EXE - Win16 NE Header, 16-bit x86 Disassembler & Gemini Explainer */

#define ID_EDIT_PATH  101
#define ID_BTN_OPEN   102
#define ID_BTN_NEXT   103
#define ID_BTN_HDR    104
#define ID_BTN_SEGS   105
#define ID_BTN_DISASM 106
#define ID_BTN_PSEG   107
#define ID_BTN_NSEG   108
#define ID_BTN_EXPLAIN 109
#define ID_BTN_KEY    110
#define ID_EDIT_VIEW  201

#define ID_DLG_EDIT   701
#define ID_DLG_OK     702
#define ID_DLG_CLR    703
#define ID_DLG_CANCEL 704

#define GEM_HOST      "generativelanguage.googleapis.com"
#define GEM_PORT      443
#define GEM_PATH      "/v1beta/models/gemini-3.8-flash:generateContent"
#define GEM_MAX_KEY   160

#define GEM_REQ_CAP   4096UL
#define GEM_RAW_CAP   32768UL
#define GEM_BODY_CAP  24576UL
#define GEM_DISP_CAP  20480UL
#define SEG_BUF_CAP   4096UL
#define MAX_SEGS      32

#define VIEW_HDR      0
#define VIEW_SEGS     1
#define VIEW_DISASM   2
#define VIEW_AI       3

typedef struct {
    WORD offset;
    WORD length;
    WORD flags;
    WORD minalloc;
} NE_SEG;

static const char *g_targets[] = {
    "C:\\WINDOWS\\CALC.EXE",
    "C:\\WINDOWS\\PROGMAN.EXE",
    "C:\\WINDOWS\\KRNL386.EXE",
    "C:\\WINDOWS\\USER.EXE",
    "C:\\WINDOWS\\WINDEV92.EXE",
    "C:\\WINDOWS\\NEINSPEC.EXE"
};
#define NUM_TARGETS 6

static HINSTANCE g_hInst = NULL;
static HWND g_hWnd = NULL;
static HWND g_hEditPath = NULL;
static HWND g_hEditView = NULL;
static HWND g_hKeyDlg = NULL;
static HWND g_hKeyEdit = NULL;
static HFONT g_hFixed = NULL;

static HGLOBAL g_hReq = NULL;
static HGLOBAL g_hRaw = NULL;
static HGLOBAL g_hBody = NULL;
static HGLOBAL g_hDisp = NULL;
static HGLOBAL g_hSegBuf = NULL;
static HGLOBAL g_hDisBuf = NULL;

static int g_sel = 0;
static int g_view = VIEW_DISASM;
static int g_roots_loaded = 0;
static int g_explain_pending = 0;
static int g_x509_ok = 0;

static char g_cur_path[128];
static char g_mod_name[32];
static char g_api_key[GEM_MAX_KEY];
static char g_near_chunk[1024];
static char g_status[144] = "Ready";

static unsigned char g_mz[128];
static int g_mz_read = 0;
static int g_is_ne = 0;
static WORD g_ne_off = 0;
static WORD g_ne_flags = 0;
static WORD g_ne_align = 9;
static WORD g_ne_ent_cs = 0;
static WORD g_ne_ent_ip = 0;
static WORD g_ne_seg_cnt = 0;
static WORD g_ne_autodata = 0;
static WORD g_ne_heap = 0;
static WORD g_ne_stack = 0;
static WORD g_ne_segtab = 0;
static WORD g_ne_restab = 0;
static WORD g_ne_modref = 0;
static unsigned char g_ne_ver = 0;
static unsigned char g_ne_rev = 0;
static NE_SEG g_segs[MAX_SEGS];
static int g_seg_loaded = 0;
static int g_cur_seg = 1;
static unsigned long g_seg_bytes = 0;
static WORD g_dis_start = 0;

static char to_lower_ch(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int far_ieq_n(const char FAR *a, const char *b, unsigned int n)
{
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (to_lower_ch(a[i]) != to_lower_ch(b[i])) {
            return 0;
        }
        if (a[i] == 0) {
            return 1;
        }
    }
    return 1;
}

static unsigned long far_strlen(const char FAR *s)
{
    unsigned long n;
    n = 0;
    while (s[n] != 0) {
        n++;
    }
    return n;
}

static void far_copy_from_near(char FAR *dst, const char *src, unsigned long len)
{
    unsigned long i;
    for (i = 0; i < len; i++) {
        dst[i] = src[i];
    }
}

static void far_append_cstr(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s)
{
    unsigned long i;
    i = 0;
    while (s[i] != 0 && *pos + 1 < cap) {
        dst[*pos] = s[i];
        (*pos)++;
        i++;
    }
    if (*pos < cap) {
        dst[*pos] = 0;
    }
}

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char ch)
{
    if (*pos + 1 < cap) {
        dst[*pos] = ch;
        (*pos)++;
        dst[*pos] = 0;
    }
}

static void far_append_ulong(char FAR *dst, unsigned long *pos, unsigned long cap, unsigned long val)
{
    char tmp[16];
    int n;
    int i;
    if (val == 0) {
        far_append_ch(dst, pos, cap, '0');
        return;
    }
    n = 0;
    while (val > 0 && n < 15) {
        tmp[n++] = (char)('0' + (val % 10));
        val /= 10;
    }
    for (i = n - 1; i >= 0; i--) {
        far_append_ch(dst, pos, cap, tmp[i]);
    }
}

static void trim_crlf_near(char *raw)
{
    int len;
    len = lstrlen(raw);
    while (len > 0 && (raw[len - 1] == '\r' || raw[len - 1] == '\n' ||
           raw[len - 1] == ' ' || raw[len - 1] == '\t')) {
        raw[--len] = 0;
    }
}

static void set_status(const char *msg)
{
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, FALSE);
        UpdateWindow(g_hWnd);
    }
}

static WORD rd_u16(const unsigned char FAR *p)
{
    return (WORD)((WORD)p[0] | ((WORD)p[1] << 8));
}

/* ---------------- Compact 16-bit x86 (8086/286) Disassembler ---------------- */

static const char *g_reg8[8] = { "AL","CL","DL","BL","AH","CH","DH","BH" };
static const char *g_reg16[8] = { "AX","CX","DX","BX","SP","BP","SI","DI" };
static const char *g_sreg[4] = { "ES","CS","SS","DS" };
static const char *g_alu[8] = { "ADD","OR","ADC","SBB","AND","SUB","XOR","CMP" };
static const char *g_shf[8] = { "ROL","ROR","RCL","RCR","SHL","SHR","SAL","SAR" };
static const char *g_jcc[16] = {
    "JO","JNO","JB","JAE","JZ","JNZ","JBE","JA",
    "JS","JNS","JP","JNP","JL","JGE","JLE","JG"
};

static int fmt_rm(const unsigned char FAR *b, int len, int pos, int w,
                  const char *seg_ovr, char *out, int modrm)
{
    int mod;
    int rm;
    signed char d8;
    WORD d16;
    char disp[16];
    const char *base;

    mod = (modrm >> 6) & 3;
    rm = modrm & 7;
    if (mod == 3) {
        wsprintf(out, "%s", (LPSTR)(w ? g_reg16[rm] : g_reg8[rm]));
        return pos;
    }

    if (mod == 0 && rm == 6) {
        if (pos + 2 <= len) {
            d16 = rd_u16(b + pos);
            pos += 2;
        } else {
            d16 = 0;
        }
        wsprintf(out, "%s[%04X]", (LPSTR)(seg_ovr ? seg_ovr : ""), d16);
        return pos;
    }

    switch (rm) {
    case 0: base = "BX+SI"; break;
    case 1: base = "BX+DI"; break;
    case 2: base = "BP+SI"; break;
    case 3: base = "BP+DI"; break;
    case 4: base = "SI"; break;
    case 5: base = "DI"; break;
    case 6: base = "BP"; break;
    default: base = "BX"; break;
    }

    if (mod == 0) {
        wsprintf(out, "%s[%s]", (LPSTR)(seg_ovr ? seg_ovr : ""), (LPSTR)base);
    } else if (mod == 1) {
        d8 = (pos < len) ? (signed char)b[pos++] : 0;
        if (d8 < 0) {
            wsprintf(disp, "-%02X", (int)(-d8));
        } else {
            wsprintf(disp, "+%02X", (int)d8);
        }
        wsprintf(out, "%s[%s%s]", (LPSTR)(seg_ovr ? seg_ovr : ""), (LPSTR)base, (LPSTR)disp);
    } else {
        if (pos + 2 <= len) {
            d16 = rd_u16(b + pos);
            pos += 2;
        } else {
            d16 = 0;
        }
        wsprintf(out, "%s[%s+%04X]", (LPSTR)(seg_ovr ? seg_ovr : ""), (LPSTR)base, d16);
    }
    return pos;
}

static int disasm_one(const unsigned char FAR *code, int len, WORD ip, char *mnem)
{
    int p;
    unsigned char op;
    unsigned char op2;
    unsigned char modrm;
    int reg;
    int w;
    int d;
    int s;
    signed char rel8;
    WORD rel16;
    WORD imm16;
    WORD off16;
    WORD seg16;
    unsigned char imm8;
    const char *seg_ovr;
    const char *rep_pfx;
    char rm_s[32];
    int sz_ptr;
    const char *ptr_s;

    if (len <= 0) {
        lstrcpy(mnem, "DB ??");
        return 0;
    }

    p = 0;
    seg_ovr = NULL;
    rep_pfx = NULL;
    while (p < len && p < 4) {
        op = code[p];
        if (op == 0x26) { seg_ovr = "ES:"; p++; }
        else if (op == 0x2E) { seg_ovr = "CS:"; p++; }
        else if (op == 0x36) { seg_ovr = "SS:"; p++; }
        else if (op == 0x3E) { seg_ovr = "DS:"; p++; }
        else if (op == 0xF2) { rep_pfx = "REPNE "; p++; }
        else if (op == 0xF3) { rep_pfx = "REP "; p++; }
        else if (op == 0xF0) { rep_pfx = "LOCK "; p++; }
        else { break; }
    }
    if (p >= len) {
        wsprintf(mnem, "DB %02X", (int)code[0]);
        return 1;
    }

    op = code[p++];

    /* ALU r/m, r and r, r/m (00..3B excluding segment overrides) */
    if ((op & 0xC4) == 0x00 && (op & 7) <= 3 && p < len) {
        modrm = code[p++];
        reg = (modrm >> 3) & 7;
        w = op & 1;
        d = (op >> 1) & 1;
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        if (d) {
            wsprintf(mnem, "%s %s, %s", (LPSTR)g_alu[(op >> 3) & 7],
                     (LPSTR)(w ? g_reg16[reg] : g_reg8[reg]), (LPSTR)rm_s);
        } else {
            wsprintf(mnem, "%s %s, %s", (LPSTR)g_alu[(op >> 3) & 7],
                     (LPSTR)rm_s, (LPSTR)(w ? g_reg16[reg] : g_reg8[reg]));
        }
        return p;
    }
    /* ALU AL/AX, imm */
    if ((op & 0xC6) == 0x04) {
        w = op & 1;
        if (!w && p < len) {
            imm8 = code[p++];
            wsprintf(mnem, "%s AL, %02X", (LPSTR)g_alu[(op >> 3) & 7], (int)imm8);
            return p;
        }
        if (w && p + 2 <= len) {
            imm16 = rd_u16(code + p);
            p += 2;
            wsprintf(mnem, "%s AX, %04X", (LPSTR)g_alu[(op >> 3) & 7], imm16);
            return p;
        }
    }

    /* PUSH/POP sreg */
    if (op == 0x06 || op == 0x0E || op == 0x16 || op == 0x1E) {
        wsprintf(mnem, "PUSH %s", (LPSTR)g_sreg[(op >> 3) & 3]);
        return p;
    }
    if (op == 0x07 || op == 0x17 || op == 0x1F) {
        wsprintf(mnem, "POP %s", (LPSTR)g_sreg[(op >> 3) & 3]);
        return p;
    }

    /* INC/DEC/PUSH/POP r16 */
    if (op >= 0x40 && op <= 0x47) { wsprintf(mnem, "INC %s", (LPSTR)g_reg16[op & 7]); return p; }
    if (op >= 0x48 && op <= 0x4F) { wsprintf(mnem, "DEC %s", (LPSTR)g_reg16[op & 7]); return p; }
    if (op >= 0x50 && op <= 0x57) { wsprintf(mnem, "PUSH %s", (LPSTR)g_reg16[op & 7]); return p; }
    if (op >= 0x58 && op <= 0x5F) { wsprintf(mnem, "POP %s", (LPSTR)g_reg16[op & 7]); return p; }
    if (op == 0x60) { lstrcpy(mnem, "PUSHA"); return p; }
    if (op == 0x61) { lstrcpy(mnem, "POPA"); return p; }
    if (op == 0x68 && p + 2 <= len) {
        imm16 = rd_u16(code + p); p += 2;
        wsprintf(mnem, "PUSH %04X", imm16); return p;
    }
    if (op == 0x6A && p < len) {
        imm8 = code[p++];
        wsprintf(mnem, "PUSH %02X", (int)imm8); return p;
    }

    /* Jcc short */
    if (op >= 0x70 && op <= 0x7F && p < len) {
        rel8 = (signed char)code[p++];
        wsprintf(mnem, "%s %04X", (LPSTR)g_jcc[op & 15], (WORD)(ip + p + rel8));
        return p;
    }

    /* Group 80..83 ALU r/m, imm */
    if (op >= 0x80 && op <= 0x83 && p < len) {
        modrm = code[p++];
        reg = (modrm >> 3) & 7;
        w = op & 1;
        s = (op == 0x83);
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        sz_ptr = ((modrm >> 6) & 3) != 3;
        ptr_s = sz_ptr ? (w ? "WORD " : "BYTE ") : "";
        if (!w || s) {
            imm8 = (p < len) ? code[p++] : 0;
            wsprintf(mnem, "%s %s%s, %02X", (LPSTR)g_alu[reg], (LPSTR)ptr_s, (LPSTR)rm_s, (int)imm8);
        } else {
            imm16 = (p + 2 <= len) ? rd_u16(code + p) : 0;
            if (p + 2 <= len) p += 2;
            wsprintf(mnem, "%s %s%s, %04X", (LPSTR)g_alu[reg], (LPSTR)ptr_s, (LPSTR)rm_s, imm16);
        }
        return p;
    }

    /* TEST / XCHG / MOV r/m, r */
    if ((op == 0x84 || op == 0x85) && p < len) {
        modrm = code[p++]; w = op & 1; reg = (modrm >> 3) & 7;
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        wsprintf(mnem, "TEST %s, %s", (LPSTR)rm_s, (LPSTR)(w ? g_reg16[reg] : g_reg8[reg]));
        return p;
    }
    if ((op == 0x86 || op == 0x87) && p < len) {
        modrm = code[p++]; w = op & 1; reg = (modrm >> 3) & 7;
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        wsprintf(mnem, "XCHG %s, %s", (LPSTR)(w ? g_reg16[reg] : g_reg8[reg]), (LPSTR)rm_s);
        return p;
    }
    if (op >= 0x88 && op <= 0x8B && p < len) {
        modrm = code[p++]; w = op & 1; d = (op >> 1) & 1; reg = (modrm >> 3) & 7;
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        if (d) {
            wsprintf(mnem, "MOV %s, %s", (LPSTR)(w ? g_reg16[reg] : g_reg8[reg]), (LPSTR)rm_s);
        } else {
            wsprintf(mnem, "MOV %s, %s", (LPSTR)rm_s, (LPSTR)(w ? g_reg16[reg] : g_reg8[reg]));
        }
        return p;
    }
    if ((op == 0x8C || op == 0x8E) && p < len) {
        modrm = code[p++]; reg = (modrm >> 3) & 3;
        p = fmt_rm(code, len, p, 1, seg_ovr, rm_s, modrm);
        if (op == 0x8C) {
            wsprintf(mnem, "MOV %s, %s", (LPSTR)rm_s, (LPSTR)g_sreg[reg]);
        } else {
            wsprintf(mnem, "MOV %s, %s", (LPSTR)g_sreg[reg], (LPSTR)rm_s);
        }
        return p;
    }
    if (op == 0x8D && p < len) {
        modrm = code[p++]; reg = (modrm >> 3) & 7;
        p = fmt_rm(code, len, p, 1, seg_ovr, rm_s, modrm);
        wsprintf(mnem, "LEA %s, %s", (LPSTR)g_reg16[reg], (LPSTR)rm_s);
        return p;
    }
    if (op == 0x90) { lstrcpy(mnem, "NOP"); return p; }
    if (op >= 0x91 && op <= 0x97) { wsprintf(mnem, "XCHG AX, %s", (LPSTR)g_reg16[op & 7]); return p; }
    if (op == 0x98) { lstrcpy(mnem, "CBW"); return p; }
    if (op == 0x99) { lstrcpy(mnem, "CWD"); return p; }
    if (op == 0x9A && p + 4 <= len) {
        off16 = rd_u16(code + p); seg16 = rd_u16(code + p + 2); p += 4;
        wsprintf(mnem, "CALL FAR %04X:%04X", seg16, off16); return p;
    }
    if (op == 0x9C) { lstrcpy(mnem, "PUSHF"); return p; }
    if (op == 0x9D) { lstrcpy(mnem, "POPF"); return p; }
    if (op == 0x9E) { lstrcpy(mnem, "SAHF"); return p; }
    if (op == 0x9F) { lstrcpy(mnem, "LAHF"); return p; }

    /* MOV acc, moffs */
    if (op >= 0xA0 && op <= 0xA3 && p + 2 <= len) {
        off16 = rd_u16(code + p); p += 2;
        if (op == 0xA0) wsprintf(mnem, "MOV AL, %s[%04X]", (LPSTR)(seg_ovr ? seg_ovr : ""), off16);
        else if (op == 0xA1) wsprintf(mnem, "MOV AX, %s[%04X]", (LPSTR)(seg_ovr ? seg_ovr : ""), off16);
        else if (op == 0xA2) wsprintf(mnem, "MOV %s[%04X], AL", (LPSTR)(seg_ovr ? seg_ovr : ""), off16);
        else wsprintf(mnem, "MOV %s[%04X], AX", (LPSTR)(seg_ovr ? seg_ovr : ""), off16);
        return p;
    }
    if (op == 0xA4) { wsprintf(mnem, "%sMOVSB", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }
    if (op == 0xA5) { wsprintf(mnem, "%sMOVSW", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }
    if (op == 0xA6) { wsprintf(mnem, "%sCMPSB", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }
    if (op == 0xA7) { wsprintf(mnem, "%sCMPSW", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }
    if (op == 0xA8 && p < len) { wsprintf(mnem, "TEST AL, %02X", (int)code[p++]); return p; }
    if (op == 0xA9 && p + 2 <= len) { imm16 = rd_u16(code + p); p += 2; wsprintf(mnem, "TEST AX, %04X", imm16); return p; }
    if (op == 0xAA) { wsprintf(mnem, "%sSTOSB", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }
    if (op == 0xAB) { wsprintf(mnem, "%sSTOSW", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }
    if (op == 0xAC) { wsprintf(mnem, "%sLODSB", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }
    if (op == 0xAD) { wsprintf(mnem, "%sLODSW", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }
    if (op == 0xAE) { wsprintf(mnem, "%sSCASB", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }
    if (op == 0xAF) { wsprintf(mnem, "%sSCASW", (LPSTR)(rep_pfx ? rep_pfx : "")); return p; }

    /* MOV r, imm */
    if (op >= 0xB0 && op <= 0xB7 && p < len) {
        wsprintf(mnem, "MOV %s, %02X", (LPSTR)g_reg8[op & 7], (int)code[p++]);
        return p;
    }
    if (op >= 0xB8 && op <= 0xBF && p + 2 <= len) {
        imm16 = rd_u16(code + p); p += 2;
        wsprintf(mnem, "MOV %s, %04X", (LPSTR)g_reg16[op & 7], imm16);
        return p;
    }

    /* Shifts */
    if ((op == 0xC0 || op == 0xC1) && p < len) {
        modrm = code[p++]; w = op & 1; reg = (modrm >> 3) & 7;
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        imm8 = (p < len) ? code[p++] : 0;
        wsprintf(mnem, "%s %s, %02X", (LPSTR)g_shf[reg], (LPSTR)rm_s, (int)imm8);
        return p;
    }
    if (op >= 0xD0 && op <= 0xD3 && p < len) {
        modrm = code[p++]; w = op & 1; reg = (modrm >> 3) & 7;
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        wsprintf(mnem, "%s %s, %s", (LPSTR)g_shf[reg], (LPSTR)rm_s,
                 (LPSTR)((op & 2) ? "CL" : "1"));
        return p;
    }

    /* RET / RETF / LES / LDS / MOV r/m,imm / ENTER / LEAVE */
    if (op == 0xC2 && p + 2 <= len) { imm16 = rd_u16(code + p); p += 2; wsprintf(mnem, "RET %04X", imm16); return p; }
    if (op == 0xC3) { lstrcpy(mnem, "RET"); return p; }
    if ((op == 0xC4 || op == 0xC5) && p < len) {
        modrm = code[p++]; reg = (modrm >> 3) & 7;
        p = fmt_rm(code, len, p, 1, seg_ovr, rm_s, modrm);
        wsprintf(mnem, "%s %s, %s", (LPSTR)(op == 0xC4 ? "LES" : "LDS"), (LPSTR)g_reg16[reg], (LPSTR)rm_s);
        return p;
    }
    if ((op == 0xC6 || op == 0xC7) && p < len) {
        modrm = code[p++]; w = op & 1;
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        if (!w) {
            imm8 = (p < len) ? code[p++] : 0;
            wsprintf(mnem, "MOV BYTE %s, %02X", (LPSTR)rm_s, (int)imm8);
        } else {
            imm16 = (p + 2 <= len) ? rd_u16(code + p) : 0;
            if (p + 2 <= len) p += 2;
            wsprintf(mnem, "MOV WORD %s, %04X", (LPSTR)rm_s, imm16);
        }
        return p;
    }
    if (op == 0xC8 && p + 3 <= len) {
        imm16 = rd_u16(code + p); imm8 = code[p + 2]; p += 3;
        wsprintf(mnem, "ENTER %04X, %02X", imm16, (int)imm8); return p;
    }
    if (op == 0xC9) { lstrcpy(mnem, "LEAVE"); return p; }
    if (op == 0xCA && p + 2 <= len) { imm16 = rd_u16(code + p); p += 2; wsprintf(mnem, "RETF %04X", imm16); return p; }
    if (op == 0xCB) { lstrcpy(mnem, "RETF"); return p; }
    if (op == 0xCC) { lstrcpy(mnem, "INT 3"); return p; }
    if (op == 0xCD && p < len) { wsprintf(mnem, "INT %02X", (int)code[p++]); return p; }
    if (op == 0xCF) { lstrcpy(mnem, "IRET"); return p; }

    /* LOOP / JCXZ / IN / OUT / CALL / JMP */
    if (op == 0xE0 && p < len) { rel8 = (signed char)code[p++]; wsprintf(mnem, "LOOPNE %04X", (WORD)(ip + p + rel8)); return p; }
    if (op == 0xE1 && p < len) { rel8 = (signed char)code[p++]; wsprintf(mnem, "LOOPE %04X", (WORD)(ip + p + rel8)); return p; }
    if (op == 0xE2 && p < len) { rel8 = (signed char)code[p++]; wsprintf(mnem, "LOOP %04X", (WORD)(ip + p + rel8)); return p; }
    if (op == 0xE3 && p < len) { rel8 = (signed char)code[p++]; wsprintf(mnem, "JCXZ %04X", (WORD)(ip + p + rel8)); return p; }
    if (op == 0xE4 && p < len) { wsprintf(mnem, "IN AL, %02X", (int)code[p++]); return p; }
    if (op == 0xE5 && p < len) { wsprintf(mnem, "IN AX, %02X", (int)code[p++]); return p; }
    if (op == 0xE6 && p < len) { wsprintf(mnem, "OUT %02X, AL", (int)code[p++]); return p; }
    if (op == 0xE7 && p < len) { wsprintf(mnem, "OUT %02X, AX", (int)code[p++]); return p; }
    if (op == 0xE8 && p + 2 <= len) {
        rel16 = rd_u16(code + p); p += 2;
        wsprintf(mnem, "CALL %04X", (WORD)(ip + p + rel16)); return p;
    }
    if (op == 0xE9 && p + 2 <= len) {
        rel16 = rd_u16(code + p); p += 2;
        wsprintf(mnem, "JMP %04X", (WORD)(ip + p + rel16)); return p;
    }
    if (op == 0xEA && p + 4 <= len) {
        off16 = rd_u16(code + p); seg16 = rd_u16(code + p + 2); p += 4;
        wsprintf(mnem, "JMP FAR %04X:%04X", seg16, off16); return p;
    }
    if (op == 0xEB && p < len) {
        rel8 = (signed char)code[p++];
        wsprintf(mnem, "JMP SHORT %04X", (WORD)(ip + p + rel8)); return p;
    }
    if (op == 0xEC) { lstrcpy(mnem, "IN AL, DX"); return p; }
    if (op == 0xED) { lstrcpy(mnem, "IN AX, DX"); return p; }
    if (op == 0xEE) { lstrcpy(mnem, "OUT DX, AL"); return p; }
    if (op == 0xEF) { lstrcpy(mnem, "OUT DX, AX"); return p; }

    /* Flags / HLT */
    if (op == 0xF4) { lstrcpy(mnem, "HLT"); return p; }
    if (op == 0xF5) { lstrcpy(mnem, "CMC"); return p; }
    if (op == 0xF8) { lstrcpy(mnem, "CLC"); return p; }
    if (op == 0xF9) { lstrcpy(mnem, "STC"); return p; }
    if (op == 0xFA) { lstrcpy(mnem, "CLI"); return p; }
    if (op == 0xFB) { lstrcpy(mnem, "STI"); return p; }
    if (op == 0xFC) { lstrcpy(mnem, "CLD"); return p; }
    if (op == 0xFD) { lstrcpy(mnem, "STD"); return p; }

    /* Group F6/F7 */
    if ((op == 0xF6 || op == 0xF7) && p < len) {
        static const char *g3[8] = { "TEST","TEST","NOT","NEG","MUL","IMUL","DIV","IDIV" };
        modrm = code[p++]; w = op & 1; reg = (modrm >> 3) & 7;
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        if (reg == 0 || reg == 1) {
            if (!w) {
                imm8 = (p < len) ? code[p++] : 0;
                wsprintf(mnem, "TEST BYTE %s, %02X", (LPSTR)rm_s, (int)imm8);
            } else {
                imm16 = (p + 2 <= len) ? rd_u16(code + p) : 0;
                if (p + 2 <= len) p += 2;
                wsprintf(mnem, "TEST WORD %s, %04X", (LPSTR)rm_s, imm16);
            }
        } else {
            wsprintf(mnem, "%s %s%s", (LPSTR)g3[reg], (LPSTR)(w ? "WORD " : "BYTE "), (LPSTR)rm_s);
        }
        return p;
    }

    /* Group FE/FF */
    if ((op == 0xFE || op == 0xFF) && p < len) {
        static const char *g5[8] = { "INC","DEC","CALL","CALL FAR","JMP","JMP FAR","PUSH","??" };
        modrm = code[p++]; w = op & 1; reg = (modrm >> 3) & 7;
        p = fmt_rm(code, len, p, w, seg_ovr, rm_s, modrm);
        wsprintf(mnem, "%s %s", (LPSTR)g5[reg], (LPSTR)rm_s);
        return p;
    }

    /* Two-byte 0F subset (286/386 near Jcc) */
    if (op == 0x0F && p < len) {
        op2 = code[p++];
        if (op2 >= 0x80 && op2 <= 0x8F && p + 2 <= len) {
            rel16 = rd_u16(code + p); p += 2;
            wsprintf(mnem, "%s %04X", (LPSTR)g_jcc[op2 & 15], (WORD)(ip + p + rel16));
            return p;
        }
        wsprintf(mnem, "DB 0F %02X", (int)op2);
        return p;
    }

    wsprintf(mnem, "DB %02X", (int)op);
    return p;
}

/* ---------------- NE File Parsing & Views ---------------- */

static void load_segment_data(int seg_idx)
{
    HFILE hf;
    unsigned long foff;
    unsigned long slen;
    unsigned char FAR *lpSeg;
    UINT got;
    UINT to_read;
    unsigned long total;

    g_seg_bytes = 0;
    if (!g_is_ne || seg_idx < 1 || seg_idx > g_seg_loaded) {
        return;
    }
    if (g_segs[seg_idx - 1].offset == 0) {
        return;
    }
    foff = (unsigned long)g_segs[seg_idx - 1].offset << g_ne_align;
    slen = g_segs[seg_idx - 1].length;
    if (slen == 0) {
        slen = 65536UL;
    }
    if (slen > SEG_BUF_CAP) {
        slen = SEG_BUF_CAP;
    }
    hf = _lopen(g_cur_path, OF_READ);
    if (hf == HFILE_ERROR) {
        return;
    }
    lpSeg = (unsigned char FAR *)GlobalLock(g_hSegBuf);
    if (lpSeg) {
        _llseek(hf, (LONG)foff, 0);
        total = 0;
        while (total < slen) {
            to_read = (UINT)((slen - total > 1024UL) ? 1024U : (slen - total));
            got = _lread(hf, g_near_chunk, to_read);
            if (got == 0 || got == (UINT)HFILE_ERROR) {
                break;
            }
            far_copy_from_near((char FAR *)(lpSeg + total), g_near_chunk, (unsigned long)got);
            total += (unsigned long)got;
        }
        g_seg_bytes = total;
        GlobalUnlock(g_hSegBuf);
    }
    _lclose(hf);
}

static void build_disasm_text(void)
{
    unsigned char FAR *lpSeg;
    char FAR *lpDis;
    unsigned long pos;
    unsigned long off;
    unsigned long end;
    WORD ip;
    int insn_len;
    int count;
    int i;
    char mnem[64];
    char hex_col[28];
    char line[128];
    int hp;

    lpDis = (char FAR *)GlobalLock(g_hDisBuf);
    if (!lpDis) {
        return;
    }
    pos = 0;
    lpDis[0] = 0;
    if (!g_is_ne || g_seg_loaded == 0) {
        far_append_cstr(lpDis, &pos, 8192UL, "Not a Win16 NE binary or no segments loaded.\r\n");
        GlobalUnlock(g_hDisBuf);
        return;
    }
    if (g_cur_seg < 1 || g_cur_seg > g_seg_loaded) {
        g_cur_seg = 1;
    }
    wsprintf(line, "Module: %s  |  File: %s\r\n", (LPSTR)g_mod_name, (LPSTR)g_cur_path);
    far_append_cstr(lpDis, &pos, 8192UL, line);
    wsprintf(line, "Seg #%d (%s, flags=0x%04X, fileOff=0x%06lX, len=%u B)\r\n",
             g_cur_seg,
             (LPSTR)((g_segs[g_cur_seg - 1].flags & 1) ? "DATA" : "CODE"),
             g_segs[g_cur_seg - 1].flags,
             (unsigned long)g_segs[g_cur_seg - 1].offset << g_ne_align,
             g_segs[g_cur_seg - 1].length);
    far_append_cstr(lpDis, &pos, 8192UL, line);
    if (g_segs[g_cur_seg - 1].flags & 1) {
        far_append_cstr(lpDis, &pos, 8192UL, "(Note: DATA segment - click Next Seg for CODE)\r\n");
    }
    far_append_cstr(lpDis, &pos, 8192UL, "------------------------------------------------------------\r\n");

    lpSeg = (unsigned char FAR *)GlobalLock(g_hSegBuf);
    if (!lpSeg || g_seg_bytes == 0) {
        if (lpSeg) GlobalUnlock(g_hSegBuf);
        far_append_cstr(lpDis, &pos, 8192UL, "(Segment has 0 bytes on disk)\r\n");
        GlobalUnlock(g_hDisBuf);
        return;
    }

    off = (unsigned long)g_dis_start;
    if (off >= g_seg_bytes) {
        off = 0;
    }
    end = g_seg_bytes;
    count = 0;
    while (off < end && count < 44) {
        ip = (WORD)off;
        insn_len = disasm_one(lpSeg + off, (int)(end - off), ip, mnem);
        if (insn_len <= 0) {
            break;
        }
        hp = 0;
        for (i = 0; i < insn_len && i < 6; i++) {
            hp += wsprintf(hex_col + hp, "%02X ", (int)lpSeg[off + (unsigned long)i]);
        }
        while (hp < 18) {
            hex_col[hp++] = ' ';
        }
        hex_col[hp] = 0;
        wsprintf(line, "%04X:%04X  %s %s\r\n", (WORD)g_cur_seg, ip, (LPSTR)hex_col, (LPSTR)mnem);
        far_append_cstr(lpDis, &pos, 8192UL, line);
        off += (unsigned long)insn_len;
        count++;
    }
    GlobalUnlock(g_hSegBuf);
    GlobalUnlock(g_hDisBuf);
}

static void render_view(void)
{
    char FAR *lpOut;
    char FAR *lpDis;
    unsigned long pos;
    int r;
    int c;
    int p;
    int off;
    char line[128];

    if (g_view == VIEW_AI) {
        return;
    }
    lpOut = (char FAR *)GlobalLock(g_hDisp);
    if (!lpOut) {
        return;
    }
    pos = 0;
    lpOut[0] = 0;

    if (g_view == VIEW_HDR) {
        wsprintf(line, "File: %s\r\n", (LPSTR)g_cur_path);
        far_append_cstr(lpOut, &pos, GEM_DISP_CAP, line);
        if (g_is_ne) {
            wsprintf(line, "Format: Win16 NE @ 0x%04X  Module: %s  Linker: %u.%u\r\n",
                     g_ne_off, (LPSTR)g_mod_name, (UINT)g_ne_ver, (UINT)g_ne_rev);
            far_append_cstr(lpOut, &pos, GEM_DISP_CAP, line);
            wsprintf(line, "Flags=0x%04X [%s%s%s]\r\n",
                     g_ne_flags,
                     (LPSTR)((g_ne_flags & 0x8000) ? "DLL " : "EXE "),
                     (LPSTR)((g_ne_flags & 0x0002) ? "MULTIDATA " : ""),
                     (LPSTR)((g_ne_flags & 0x0008) ? "PROTMODE " : ""));
            far_append_cstr(lpOut, &pos, GEM_DISP_CAP, line);
            wsprintf(line, "Segs=%u  AutoData=%u  Entry=%04X:%04X  Align=1<<%u\r\n",
                     g_ne_seg_cnt, g_ne_autodata, g_ne_ent_cs, g_ne_ent_ip, g_ne_align);
            far_append_cstr(lpOut, &pos, GEM_DISP_CAP, line);
            wsprintf(line, "Heap=%u B  Stack=%u B\r\n\r\n", g_ne_heap, g_ne_stack);
            far_append_cstr(lpOut, &pos, GEM_DISP_CAP, line);
        } else {
            far_append_cstr(lpOut, &pos, GEM_DISP_CAP, "Format: MZ DOS Executable (or raw binary)\r\n\r\n");
        }
        far_append_cstr(lpOut, &pos, GEM_DISP_CAP, "Header Hex Dump:\r\n");
        for (r = 0; r < 12; r++) {
            off = r * 8;
            if (off >= g_mz_read) break;
            p = wsprintf(line, "%04X: ", off);
            for (c = 0; c < 8 && off + c < g_mz_read; c++) {
                p += wsprintf(line + p, "%02X ", (int)g_mz[off + c]);
            }
            while (c < 8) {
                p += wsprintf(line + p, "   ");
                c++;
            }
            line[p++] = ' ';
            for (c = 0; c < 8 && off + c < g_mz_read; c++) {
                unsigned char ch = g_mz[off + c];
                line[p++] = (ch >= 32 && ch < 127) ? (char)ch : '.';
            }
            line[p++] = '\r';
            line[p++] = '\n';
            line[p] = 0;
            far_append_cstr(lpOut, &pos, GEM_DISP_CAP, line);
        }
        SetWindowText(g_hEditView, (LPCSTR)lpOut);
    } else if (g_view == VIEW_SEGS) {
        wsprintf(line, "Module: %s  |  Segments: %u (showing %d)\r\n",
                 (LPSTR)g_mod_name, g_ne_seg_cnt, g_seg_loaded);
        far_append_cstr(lpOut, &pos, GEM_DISP_CAP, line);
        far_append_cstr(lpOut, &pos, GEM_DISP_CAP, "Seg  Type  FileOff   Len     MinAlloc  Flags\r\n");
        far_append_cstr(lpOut, &pos, GEM_DISP_CAP, "-----------------------------------------------------\r\n");
        for (r = 0; r < g_seg_loaded; r++) {
            wsprintf(line, "%02d   %s  %06lX    %5u   %5u     %04X %s%s%s%s\r\n",
                     r + 1,
                     (LPSTR)((g_segs[r].flags & 1) ? "DATA" : "CODE"),
                     (unsigned long)g_segs[r].offset << g_ne_align,
                     g_segs[r].length,
                     g_segs[r].minalloc,
                     g_segs[r].flags,
                     (LPSTR)((g_segs[r].flags & 0x0010) ? "MOV " : ""),
                     (LPSTR)((g_segs[r].flags & 0x0040) ? "PRE " : ""),
                     (LPSTR)((g_segs[r].flags & 0x1000) ? "DIS " : ""),
                     (LPSTR)((r + 1 == (int)g_ne_ent_cs) ? "<ENTRY" : ""));
            far_append_cstr(lpOut, &pos, GEM_DISP_CAP, line);
        }
        SetWindowText(g_hEditView, (LPCSTR)lpOut);
    } else if (g_view == VIEW_DISASM) {
        build_disasm_text();
        lpDis = (char FAR *)GlobalLock(g_hDisBuf);
        if (lpDis) {
            SetWindowText(g_hEditView, (LPCSTR)lpDis);
            GlobalUnlock(g_hDisBuf);
        }
    }
    GlobalUnlock(g_hDisp);
}

static void inspect_path(const char *path)
{
    HFILE hf;
    unsigned char ne[64];
    unsigned char segraw[8];
    unsigned char rname[34];
    int i;
    int rlen;
    char stbuf[144];

    lstrcpyn(g_cur_path, path, sizeof(g_cur_path));
    g_cur_path[sizeof(g_cur_path) - 1] = 0;
    if (g_hEditPath) {
        SetWindowText(g_hEditPath, g_cur_path);
    }
    g_is_ne = 0;
    g_seg_loaded = 0;
    g_mz_read = 0;
    g_mod_name[0] = 0;
    g_cur_seg = 1;
    g_dis_start = 0;

    hf = _lopen(path, OF_READ);
    if (hf == HFILE_ERROR) {
        wsprintf(stbuf, "Cannot open %s", (LPSTR)path);
        SetWindowText(g_hEditView, stbuf);
        set_status(stbuf);
        return;
    }
    g_mz_read = _lread(hf, g_mz, sizeof(g_mz));
    if (g_mz_read >= 64 && g_mz[0] == 'M' && g_mz[1] == 'Z') {
        g_ne_off = rd_u16(g_mz + 0x3C);
        _llseek(hf, (LONG)g_ne_off, 0);
        if (_lread(hf, ne, sizeof(ne)) >= 48 && ne[0] == 'N' && ne[1] == 'E') {
            g_is_ne = 1;
            g_ne_ver = ne[0x02];
            g_ne_rev = ne[0x03];
            g_ne_flags = rd_u16(ne + 0x0C);
            g_ne_autodata = rd_u16(ne + 0x0E);
            g_ne_heap = rd_u16(ne + 0x10);
            g_ne_stack = rd_u16(ne + 0x12);
            g_ne_ent_ip = rd_u16(ne + 0x14);
            g_ne_ent_cs = rd_u16(ne + 0x16);
            g_ne_seg_cnt = rd_u16(ne + 0x1C);
            g_ne_segtab = rd_u16(ne + 0x22);
            g_ne_restab = rd_u16(ne + 0x26);
            g_ne_modref = rd_u16(ne + 0x28);
            g_ne_align = rd_u16(ne + 0x32);
            if (g_ne_align == 0) {
                g_ne_align = 9;
            }

            /* Resident name table first entry is module name */
            _llseek(hf, (LONG)(g_ne_off + g_ne_restab), 0);
            rlen = _lread(hf, rname, sizeof(rname));
            if (rlen > 1 && rname[0] > 0) {
                int nl = rname[0];
                if (nl > (int)sizeof(g_mod_name) - 1) nl = (int)sizeof(g_mod_name) - 1;
                if (nl > rlen - 1) nl = rlen - 1;
                for (i = 0; i < nl; i++) {
                    g_mod_name[i] = (char)rname[1 + i];
                }
                g_mod_name[nl] = 0;
            }

            /* Read Segment Table */
            g_seg_loaded = (int)g_ne_seg_cnt;
            if (g_seg_loaded > MAX_SEGS) g_seg_loaded = MAX_SEGS;
            _llseek(hf, (LONG)(g_ne_off + g_ne_segtab), 0);
            for (i = 0; i < g_seg_loaded; i++) {
                if (_lread(hf, segraw, 8) != 8) {
                    g_seg_loaded = i;
                    break;
                }
                g_segs[i].offset = rd_u16(segraw + 0);
                g_segs[i].length = rd_u16(segraw + 2);
                g_segs[i].flags = rd_u16(segraw + 4);
                g_segs[i].minalloc = rd_u16(segraw + 6);
            }

            if (g_ne_ent_cs >= 1 && (int)g_ne_ent_cs <= g_seg_loaded) {
                g_cur_seg = (int)g_ne_ent_cs;
                g_dis_start = g_ne_ent_ip;
            } else {
                for (i = 0; i < g_seg_loaded; i++) {
                    if (!(g_segs[i].flags & 1) && g_segs[i].offset != 0) {
                        g_cur_seg = i + 1;
                        break;
                    }
                }
            }
        }
    }
    _lclose(hf);

    if (g_is_ne) {
        load_segment_data(g_cur_seg);
        if (g_dis_start >= g_seg_bytes) {
            g_dis_start = 0;
        }
        wsprintf(stbuf, "%s [NE@0x%04X] %u segs | Entry=%04X:%04X | Seg %d",
                 (LPSTR)g_mod_name, g_ne_off, g_ne_seg_cnt, g_ne_ent_cs, g_ne_ent_ip, g_cur_seg);
    } else {
        wsprintf(stbuf, "%s [MZ/Raw %d B read]", (LPSTR)path, g_mz_read);
    }
    if (g_view == VIEW_AI) {
        g_view = VIEW_DISASM;
    }
    render_view();
    set_status(stbuf);
}

/* ---------------- TLS 1.3 + Gemini Explain ---------------- */

static void load_key_from_dos_env(void)
{
    LPSTR env;
    LPSTR p;
    const char *target;
    int tlen;
    int i;
    int match;
    int vlen;

    target = "GEMINI_API_KEY";
    g_api_key[0] = 0;
    env = GetDOSEnvironment();
    if (!env) return;
    tlen = lstrlen(target);
    p = env;
    while (*p != 0) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || to_lower_ch(p[i]) != to_lower_ch(target[i])) {
                match = 0;
                break;
            }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p != 0 && vlen < GEM_MAX_KEY - 1) {
                g_api_key[vlen++] = *p++;
            }
            g_api_key[vlen] = 0;
            trim_crlf_near(g_api_key);
            break;
        }
        while (*p != 0) p++;
        p++;
    }
}

static void scrub_key_in_far(char FAR *buf, unsigned long cap)
{
    unsigned int klen;
    unsigned long i;
    unsigned long j;
    unsigned long slen;
    int match;

    klen = (unsigned int)lstrlen(g_api_key);
    if (klen < 4) return;
    slen = far_strlen(buf);
    if (slen > cap) slen = cap;
    if (slen < (unsigned long)klen) return;
    for (i = 0; i + klen <= slen; i++) {
        match = 1;
        for (j = 0; j < klen; j++) {
            if (buf[i + j] != g_api_key[j]) {
                match = 0;
                break;
            }
        }
        if (match) {
            for (j = 0; j < klen; j++) buf[i + j] = '*';
            i += (unsigned long)klen - 1;
        }
    }
}

static int ni_tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    NET92_TCP *tcp;
    unsigned int sent;
    int r;

    tcp = (NET92_TCP *)io;
    sent = 0;
    while (sent < len) {
        r = net92_tcp_send(tcp, buf + sent, len - sent);
        if (r < 0) return r;
        if (r == 0) break;
        sent += (unsigned int)r;
    }
    return (int)sent;
}

static int ni_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void json_append_escaped_far(char FAR *dst, unsigned long *pos, unsigned long cap,
                                    const char FAR *src, unsigned long max_src)
{
    static const char hex[] = "0123456789abcdef";
    unsigned char ch;
    unsigned long i;

    for (i = 0; i < max_src && src[i] != 0; i++) {
        ch = (unsigned char)src[i];
        if (ch == '"') far_append_cstr(dst, pos, cap, "\\\"");
        else if (ch == '\\') far_append_cstr(dst, pos, cap, "\\\\");
        else if (ch == '\n') far_append_cstr(dst, pos, cap, "\\n");
        else if (ch == '\r') { /* skip */ }
        else if (ch == '\t') far_append_cstr(dst, pos, cap, "\\t");
        else if (ch < 0x20) {
            far_append_cstr(dst, pos, cap, "\\u00");
            far_append_ch(dst, pos, cap, hex[(ch >> 4) & 0x0F]);
            far_append_ch(dst, pos, cap, hex[ch & 0x0F]);
        } else {
            far_append_ch(dst, pos, cap, (char)ch);
        }
    }
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static void decode_json_string(const char FAR *json, unsigned long jlen, unsigned long pos,
                               char FAR *out, unsigned long out_cap)
{
    unsigned long opos;
    unsigned char b0;
    char esc;
    opos = 0;
    out[0] = 0;
    while (pos < jlen) {
        b0 = (unsigned char)json[pos];
        if (b0 == '"') break;
        if (b0 == '\\' && pos + 1 < jlen) {
            pos++;
            esc = json[pos++];
            if (esc == '"') far_append_ch(out, &opos, out_cap, '"');
            else if (esc == '\\') far_append_ch(out, &opos, out_cap, '\\');
            else if (esc == '/') far_append_ch(out, &opos, out_cap, '/');
            else if (esc == 'n') far_append_cstr(out, &opos, out_cap, "\r\n");
            else if (esc == 'r' || esc == 'b') { /* skip */ }
            else if (esc == 't') far_append_cstr(out, &opos, out_cap, "    ");
            else if (esc == 'u' && pos + 4 <= jlen) { pos += 4; far_append_ch(out, &opos, out_cap, '?'); }
            else far_append_ch(out, &opos, out_cap, esc);
        } else if (b0 < 0x80) {
            pos++;
            if (b0 == '\n') far_append_cstr(out, &opos, out_cap, "\r\n");
            else if (b0 != '\r') far_append_ch(out, &opos, out_cap, (char)b0);
        } else {
            pos++;
            far_append_ch(out, &opos, out_cap, '?');
        }
    }
    out[opos] = 0;
}

static void skip_json_ws(const char FAR *json, unsigned long jlen, unsigned long *p)
{
    char c;
    while (*p < jlen) {
        c = json[*p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') (*p)++;
        else break;
    }
}

static int json_find_str(const char FAR *json, unsigned long jlen,
                         const char *scope_key, const char *target_key,
                         char FAR *out, unsigned long out_cap)
{
    unsigned long p;
    unsigned long ks;
    unsigned long kl;
    unsigned int slen;
    unsigned int tlen;
    int depth;
    int sdepth;
    int in_s;
    char c;

    slen = scope_key ? (unsigned int)lstrlen(scope_key) : 0;
    tlen = (unsigned int)lstrlen(target_key);
    depth = 0; sdepth = -1; in_s = scope_key ? 0 : 1; p = 0;
    while (p < jlen) {
        c = json[p];
        if (c == '{' || c == '[') { depth++; p++; }
        else if (c == '}' || c == ']') {
            if (scope_key && in_s && depth <= sdepth) { in_s = 0; sdepth = -1; }
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++; ks = p;
            while (p < jlen) {
                if (json[p] == '\\' && p + 1 < jlen) p += 2;
                else if (json[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < jlen) p++;
            skip_json_ws(json, jlen, &p);
            if (p < jlen && json[p] == ':') {
                p++;
                skip_json_ws(json, jlen, &p);
                if (scope_key && !in_s && kl == (unsigned long)slen && far_ieq_n(json + ks, scope_key, slen)) {
                    in_s = 1; sdepth = depth; continue;
                }
                if (in_s && kl == (unsigned long)tlen && far_ieq_n(json + ks, target_key, tlen) &&
                    p < jlen && json[p] == '"') {
                    decode_json_string(json, jlen, p + 1, out, out_cap);
                    return 1;
                }
            }
        } else { p++; }
    }
    return 0;
}

static unsigned long find_hdr_end(const char FAR *raw, unsigned long len, unsigned long *hdr_skip)
{
    unsigned long i;
    for (i = 0; i + 3 < len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            *hdr_skip = 4; return i;
        }
    }
    *hdr_skip = 0;
    return len;
}

static int parse_http_status(const char FAR *raw, unsigned long hdr_end)
{
    unsigned long i;
    int code;
    i = 0;
    while (i < hdr_end && raw[i] != ' ') i++;
    while (i < hdr_end && raw[i] == ' ') i++;
    code = 0;
    while (i < hdr_end && raw[i] >= '0' && raw[i] <= '9') {
        code = code * 10 + (raw[i] - '0');
        i++;
    }
    return code;
}

static int header_is_chunked(const char FAR *raw, unsigned long hdr_end)
{
    unsigned long i;
    unsigned long ls;
    unsigned long v;
    ls = 0;
    while (ls < hdr_end) {
        if (ls + 18 <= hdr_end && far_ieq_n(raw + ls, "transfer-encoding:", 18)) {
            v = ls + 18;
            while (v < hdr_end && raw[v] != '\r' && raw[v] != '\n') {
                if (v + 7 <= hdr_end && far_ieq_n(raw + v, "chunked", 7)) return 1;
                v++;
            }
        }
        i = ls;
        while (i < hdr_end && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static unsigned long decode_chunked(const char FAR *src, unsigned long slen, char FAR *dst, unsigned long dcap)
{
    unsigned long p;
    unsigned long out;
    unsigned long csz;
    unsigned long i;
    int d;
    p = 0; out = 0;
    while (p < slen) {
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ')) p++;
        if (p >= slen) break;
        csz = 0;
        d = hex_val(src[p]);
        if (d < 0) break;
        while (p < slen && (d = hex_val(src[p])) >= 0) { csz = (csz << 4) | (unsigned long)d; p++; }
        while (p < slen && src[p] != '\n') p++;
        if (p < slen) p++;
        if (csz == 0) break;
        for (i = 0; i < csz && p < slen; i++, p++) {
            if (out + 1 < dcap) dst[out++] = src[p];
        }
    }
    dst[out] = 0;
    return out;
}

static void open_key_dialog(void)
{
    if (g_hKeyDlg && IsWindow(g_hKeyDlg)) {
        SetActiveWindow(g_hKeyDlg);
        return;
    }
    g_hKeyDlg = CreateWindow("NeInspecKeyDlg", "Gemini API Key (Memory Only)",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        120, 120, 348, 126, g_hWnd, NULL, g_hInst, NULL);
}

static void do_explain_gemini(void)
{
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char FAR *lpReq;
    char FAR *lpRaw;
    char FAR *lpBody;
    char FAR *lpDisp;
    char FAR *lpDis;
    unsigned long req_pos;
    unsigned long body_pos;
    unsigned long body_len;
    unsigned long sent;
    unsigned long hdr_end;
    unsigned long hdr_skip;
    unsigned long total;
    unsigned long off;
    unsigned int to_send;
    int r;
    int st;
    int ok_text;
    char hdr_summary[192];
    char msg_buf[160];

    if (lstrlen(g_api_key) == 0) {
        g_explain_pending = 1;
        set_status("Enter GEMINI_API_KEY in memory (or set DOS env)");
        open_key_dialog();
        return;
    }
    g_explain_pending = 0;

    if (g_is_ne) {
        build_disasm_text();
    }

    lpReq = (char FAR *)GlobalLock(g_hReq);
    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    lpBody = (char FAR *)GlobalLock(g_hBody);
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    lpDis = (char FAR *)GlobalLock(g_hDisBuf);
    if (!lpReq || !lpRaw || !lpBody || !lpDisp || !lpDis) {
        if (lpReq) GlobalUnlock(g_hReq);
        if (lpRaw) GlobalUnlock(g_hRaw);
        if (lpBody) GlobalUnlock(g_hBody);
        if (lpDisp) GlobalUnlock(g_hDisp);
        if (lpDis) GlobalUnlock(g_hDisBuf);
        set_status("Out of global memory");
        return;
    }

    wsprintf(hdr_summary,
        "Explain this 16-bit Windows 3.1 NE disassembly concisely (prologue, calling convention, key ops, purpose).\n"
        "File: %s  Module: %s  Flags: 0x%04X  Segs: %u  Entry: %04X:%04X\n\n",
        (LPSTR)g_cur_path, (LPSTR)g_mod_name, g_ne_flags, g_ne_seg_cnt, g_ne_ent_cs, g_ne_ent_ip);

    body_pos = 0;
    lpBody[0] = 0;
    far_append_cstr(lpBody, &body_pos, GEM_BODY_CAP, "{\"contents\":[{\"parts\":[{\"text\":\"");
    json_append_escaped_far(lpBody, &body_pos, GEM_BODY_CAP, (const char FAR *)hdr_summary, (unsigned long)lstrlen(hdr_summary));
    json_append_escaped_far(lpBody, &body_pos, GEM_BODY_CAP, lpDis, 3600UL);
    far_append_cstr(lpBody, &body_pos, GEM_BODY_CAP, "\"}]}]}");

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    SetWindowText(g_hEditView, "Connecting to " GEM_HOST ":443 over TLS 1.3...");
    set_status("DNS resolving " GEM_HOST " ...");

    tls = NULL;
    tcp.open = 0;
    g_x509_ok = 0;

    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg_buf, "DNS failed: %s", (LPSTR)net92_last_err());
        SetWindowText(g_hEditView, msg_buf);
        set_status(msg_buf);
        goto cleanup;
    }
    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg_buf, "TCP failed: %s", (LPSTR)net92_last_err());
        SetWindowText(g_hEditView, msg_buf);
        set_status(msg_buf);
        goto cleanup;
    }
    set_status("TLS 1.3 handshake (X25519 + ChaCha20 + X.509) ...");
    r = tls92_connect(&tls, ni_tls_send_cb, ni_tls_recv_cb, &tcp, GEM_HOST);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        wsprintf(msg_buf, "TLS failed: %s", (LPSTR)tls92_last_err(tls));
        if (tls) tls92_close(tls);
        SetWindowText(g_hEditView, msg_buf);
        set_status(msg_buf);
        goto cleanup;
    }
    g_x509_ok = tls92_cert_verified(tls);

    req_pos = 0;
    lpReq[0] = 0;
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "POST " GEM_PATH " HTTP/1.1\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Host: " GEM_HOST "\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Content-Type: application/json\r\n");
    if (lstrlen(g_api_key) > 0) {
        far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "x-goog-api-key: ");
        far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, g_api_key);
        far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "\r\n");
    }
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Content-Length: ");
    far_append_ulong(lpReq, &req_pos, GEM_REQ_CAP, body_pos);
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "\r\nAccept-Encoding: identity\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "User-Agent: NeInspec/2.0 (Windows 3.1)\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Connection: close\r\n\r\n");

    sent = 0; r = 0;
    while (sent < req_pos) {
        to_send = (unsigned int)((req_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (req_pos - sent));
        for (off = 0; off < to_send; off++) g_near_chunk[off] = lpReq[sent + off];
        r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
        if (r < 0) break;
        sent += (unsigned long)r;
    }
    if (r >= 0) {
        sent = 0;
        while (sent < body_pos) {
            to_send = (unsigned int)((body_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (body_pos - sent));
            for (off = 0; off < to_send; off++) g_near_chunk[off] = lpBody[sent + off];
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) break;
            sent += (unsigned long)r;
        }
    }
    for (off = 0; off < req_pos; off++) lpReq[off] = 0;

    if (r < 0) {
        wsprintf(msg_buf, "TLS send failed: %s", (LPSTR)tls92_last_err(tls));
        tls92_close(tls);
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        SetWindowText(g_hEditView, msg_buf);
        set_status(msg_buf);
        goto cleanup;
    }

    set_status("Awaiting Gemini x86 analysis ...");
    total = 0; lpRaw[0] = 0;
    while (total + 1 < GEM_RAW_CAP) {
        to_send = (unsigned int)((GEM_RAW_CAP - 1 - total > sizeof(g_near_chunk)) ?
                                 sizeof(g_near_chunk) : (GEM_RAW_CAP - 1 - total));
        r = tls92_recv(tls, (unsigned char *)g_near_chunk, to_send, (total > 0) ? 8000 : 18000);
        if (r > 0) {
            far_copy_from_near(lpRaw + total, g_near_chunk, (unsigned long)r);
            total += (unsigned long)r;
            lpRaw[total] = 0;
        } else {
            break;
        }
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);

    if (total == 0) {
        set_status("Empty TLS response");
        SetWindowText(g_hEditView, "Empty response from Gemini API.");
        goto cleanup;
    }

    hdr_end = find_hdr_end(lpRaw, total, &hdr_skip);
    st = parse_http_status(lpRaw, hdr_end);
    if (hdr_skip > 0) {
        body_len = total - (hdr_end + hdr_skip);
        if (header_is_chunked(lpRaw, hdr_end)) {
            body_len = decode_chunked(lpRaw + hdr_end + hdr_skip, body_len, lpBody, GEM_BODY_CAP);
        } else {
            if (body_len >= GEM_BODY_CAP) body_len = GEM_BODY_CAP - 1;
            for (off = 0; off < body_len; off++) lpBody[off] = lpRaw[hdr_end + hdr_skip + off];
            lpBody[body_len] = 0;
        }
    } else {
        body_len = (total < GEM_BODY_CAP) ? total : (GEM_BODY_CAP - 1);
        for (off = 0; off < body_len; off++) lpBody[off] = lpRaw[off];
        lpBody[body_len] = 0;
    }

    lpDisp[0] = 0;
    if (st == 200) {
        ok_text = json_find_str(lpBody, body_len, "candidates", "text", lpDisp, GEM_DISP_CAP);
        if (!ok_text) ok_text = json_find_str(lpBody, body_len, NULL, "text", lpDisp, GEM_DISP_CAP);
    } else {
        ok_text = json_find_str(lpBody, body_len, "error", "message", lpDisp, GEM_DISP_CAP);
    }
    scrub_key_in_far(lpDisp, GEM_DISP_CAP);
    g_view = VIEW_AI;
    SetWindowText(g_hEditView, (LPCSTR)(ok_text ? lpDisp : lpBody));
    wsprintf(msg_buf, "Gemini HTTP %d | %s | %lu B", st,
             (LPSTR)(g_x509_ok ? "X.509 OK" : "TLS 1.3"), total);
    set_status(msg_buf);

cleanup:
    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    GlobalUnlock(g_hBody);
    GlobalUnlock(g_hDisp);
    GlobalUnlock(g_hDisBuf);
}

static void layout_controls(HWND hWnd)
{
    RECT rc;
    int w;
    int h;
    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 300) w = 300;
    if (h < 180) h = 180;
    if (g_hEditView) {
        MoveWindow(g_hEditView, 8, 56, w - 16, h - 78, TRUE);
    }
}

long FAR PASCAL _export KeyDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char tmp[GEM_MAX_KEY];
    int retry;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Gemini API key (memory only, never saved):",
            WS_CHILD | WS_VISIBLE, 12, 10, 316, 18, hDlg, NULL, g_hInst, NULL);
        g_hKeyEdit = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 32, 316, 24, hDlg, (HMENU)ID_DLG_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            66, 66, 72, 24, hDlg, (HMENU)ID_DLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE,
            148, 66, 72, 24, hDlg, (HMENU)ID_DLG_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            230, 66, 72, 24, hDlg, (HMENU)ID_DLG_CANCEL, g_hInst, NULL);
        SetFocus(g_hKeyEdit);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hKeyEdit, tmp, sizeof(tmp));
            trim_crlf_near(tmp);
            lstrcpyn(g_api_key, tmp, sizeof(g_api_key));
            g_api_key[sizeof(g_api_key) - 1] = 0;
            memset(tmp, 0, sizeof(tmp));
            SetWindowText(g_hKeyEdit, "");
            retry = g_explain_pending;
            g_explain_pending = 0;
            DestroyWindow(hDlg);
            g_hKeyDlg = NULL;
            if (lstrlen(g_api_key) > 0 && retry) {
                PostMessage(g_hWnd, WM_COMMAND, ID_BTN_EXPLAIN, 0);
            } else {
                set_status(lstrlen(g_api_key) > 0 ? "API key set in memory" : "API key cleared");
            }
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            g_explain_pending = 0;
            DestroyWindow(hDlg);
            g_hKeyDlg = NULL;
            set_status("API key cleared");
        } else if (wParam == ID_DLG_CANCEL) {
            SetWindowText(g_hKeyEdit, "");
            g_explain_pending = 0;
            DestroyWindow(hDlg);
            g_hKeyDlg = NULL;
        }
        return 0;

    case WM_CLOSE:
        SetWindowText(g_hKeyEdit, "");
        g_explain_pending = 0;
        DestroyWindow(hDlg);
        g_hKeyDlg = NULL;
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    RECT bar;
    HBRUSH hBr;
    char pathbuf[128];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hEditPath = CreateWindow("EDIT", g_targets[0],
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            8, 6, 250, 22, hWnd, (HMENU)ID_EDIT_PATH, g_hInst, NULL);
        CreateWindow("BUTTON", "Open", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            262, 6, 52, 22, hWnd, (HMENU)ID_BTN_OPEN, g_hInst, NULL);
        CreateWindow("BUTTON", "Next File", WS_CHILD | WS_VISIBLE,
            318, 6, 72, 22, hWnd, (HMENU)ID_BTN_NEXT, g_hInst, NULL);
        CreateWindow("BUTTON", "Explain w/ Gemini", WS_CHILD | WS_VISIBLE,
            396, 6, 126, 22, hWnd, (HMENU)ID_BTN_EXPLAIN, g_hInst, NULL);
        CreateWindow("BUTTON", "Key", WS_CHILD | WS_VISIBLE,
            526, 6, 44, 22, hWnd, (HMENU)ID_BTN_KEY, g_hInst, NULL);

        CreateWindow("BUTTON", "Header+Hex", WS_CHILD | WS_VISIBLE,
            8, 32, 82, 20, hWnd, (HMENU)ID_BTN_HDR, g_hInst, NULL);
        CreateWindow("BUTTON", "Segments", WS_CHILD | WS_VISIBLE,
            94, 32, 72, 20, hWnd, (HMENU)ID_BTN_SEGS, g_hInst, NULL);
        CreateWindow("BUTTON", "Disasm 16-bit", WS_CHILD | WS_VISIBLE,
            170, 32, 96, 20, hWnd, (HMENU)ID_BTN_DISASM, g_hInst, NULL);
        CreateWindow("BUTTON", "< Prev Seg", WS_CHILD | WS_VISIBLE,
            274, 32, 78, 20, hWnd, (HMENU)ID_BTN_PSEG, g_hInst, NULL);
        CreateWindow("BUTTON", "Next Seg >", WS_CHILD | WS_VISIBLE,
            356, 32, 78, 20, hWnd, (HMENU)ID_BTN_NSEG, g_hInst, NULL);

        g_hEditView = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
            8, 56, 560, 300, hWnd, (HMENU)ID_EDIT_VIEW, g_hInst, NULL);

        g_hFixed = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        SendMessage(g_hEditView, WM_SETFONT, (WPARAM)g_hFixed, MAKELPARAM(TRUE, 0));
        SendMessage(g_hEditPath, WM_SETFONT, (WPARAM)g_hFixed, MAKELPARAM(TRUE, 0));

        inspect_path(g_targets[g_sel]);
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_LBUTTONDOWN:
        g_sel = (g_sel + 1) % NUM_TARGETS;
        inspect_path(g_targets[g_sel]);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_OPEN:
            GetWindowText(g_hEditPath, pathbuf, sizeof(pathbuf));
            trim_crlf_near(pathbuf);
            inspect_path(pathbuf);
            break;
        case ID_BTN_NEXT:
            g_sel = (g_sel + 1) % NUM_TARGETS;
            inspect_path(g_targets[g_sel]);
            break;
        case ID_BTN_HDR:
            g_view = VIEW_HDR;
            render_view();
            break;
        case ID_BTN_SEGS:
            g_view = VIEW_SEGS;
            render_view();
            break;
        case ID_BTN_DISASM:
            g_view = VIEW_DISASM;
            render_view();
            break;
        case ID_BTN_PSEG:
            if (g_is_ne && g_seg_loaded > 0 && g_cur_seg > 1) {
                g_cur_seg--;
                g_dis_start = 0;
                load_segment_data(g_cur_seg);
                g_view = VIEW_DISASM;
                render_view();
            }
            break;
        case ID_BTN_NSEG:
            if (g_is_ne && g_seg_loaded > 0 && g_cur_seg < g_seg_loaded) {
                g_cur_seg++;
                g_dis_start = 0;
                load_segment_data(g_cur_seg);
                g_view = VIEW_DISASM;
                render_view();
            }
            break;
        case ID_BTN_EXPLAIN:
            do_explain_gemini();
            break;
        case ID_BTN_KEY:
            g_explain_pending = 0;
            open_key_dialog();
            break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        bar.left = 0;
        bar.right = rc.right;
        bar.top = rc.bottom - 20;
        bar.bottom = rc.bottom;
        hBr = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &bar, hBr);
        DeleteObject(hBr);
        MoveTo(hdc, 0, bar.top);
        LineTo(hdc, rc.right, bar.top);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 8, bar.top + 3, g_status, lstrlen(g_status));
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        memset(g_api_key, 0, sizeof(g_api_key));
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)hPrev;
    (void)lpCmd;

    g_hInst = hInst;
    g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);
    g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
    g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
    g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
    g_hSegBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, SEG_BUF_CAP);
    g_hDisBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 8192UL);

    load_key_from_dos_env();
    g_roots_loaded = tls92_load_win16_roots(hInst);

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "NeInspecClass";
    RegisterClass(&wc);

    wc.lpfnWndProc = KeyDlgProc;
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszClassName = "NeInspecKeyDlg";
    RegisterClass(&wc);

    hWnd = CreateWindow("NeInspecClass", "NE Header, 16-bit Disassembler & Gemini Inspector",
        WS_OVERLAPPEDWINDOW, 36, 28, 600, 400, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    if (g_hReq) GlobalFree(g_hReq);
    if (g_hRaw) GlobalFree(g_hRaw);
    if (g_hBody) GlobalFree(g_hBody);
    if (g_hDisp) GlobalFree(g_hDisp);
    if (g_hSegBuf) GlobalFree(g_hSegBuf);
    if (g_hDisBuf) GlobalFree(g_hDisBuf);
    return msg.wParam;
}
