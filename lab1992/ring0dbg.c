#include <windows.h>
#include <toolhelp.h>
#include <dos.h>
#include <stdio.h>
#include <string.h>

/* RING0DBG.EXE - Hardware Breakpoint, Descriptor & Register Inspector */

#define CLKVXD_ID       0x7A1C
#define CLKVXD_SIG      0x434C4B31UL

#define IDC_BTN_REFRESH 101
#define IDC_BTN_ARM_WP  102
#define IDC_BTN_CLR_WP  103
#define IDC_BTN_TOUCH   104
#define IDC_BTN_NEXTSEL 105
#define IDC_BTN_DUMP    106
#define IDT_POLL        1

#define MAX_SELS        12
#define MAX_WPS         4

extern int FAR PASCAL CallPmApi(DWORD FAR *pEntry, WORD wFunc, DWORD FAR *pOut4);

typedef struct tagREGSTATE {
    WORD  wCS, wIP;
    WORD  wDS, wES, wSS, wSP, wBP;
    WORD  wFlags;
    WORD  wCPL;
    WORD  wMSW;          /* CR0 low 16 bits via unprivileged SMSW */
    WORD  wLDTR;         /* Unprivileged SLDT */
    BYTE  bGDTR[6];      /* Unprivileged SGDT (limit16 + base32) */
    BYTE  bIDTR[6];      /* Unprivileged SIDT (limit16 + base32) */
    BOOL  bRing0Direct;  /* True only if CPL==0 */
    DWORD dwCR0;
    DWORD dwDR[8];
    DWORD dwWinFlags;
    BOOL  bClkVxd;
    DWORD dwVxdGP;
} REGSTATE;

typedef struct tagDESCINFO {
    WORD  wSel;
    char  szName[10];
    BOOL  bValid;
    BYTE  raw[8];
    DWORD dwBase;
    DWORD dwLimit;
    WORD  wAccess;
    WORD  wFlags;
    BOOL  bCode;
    BOOL  bBig;
    BOOL  bGran;
    WORD  wDPL;
    BOOL  bPresent;
} DESCINFO;

typedef struct tagWPSLOT {
    BOOL  bArmed;
    BOOL  bTriggered;
    WORD  wHandle;
    DWORD dwLinAddr;
    BYTE  bSize;         /* 1, 2, or 4 */
    BYTE  bType;         /* 0=exec, 1=write, 2=rw */
    WORD  wLastErr;
} WPSLOT;

static REGSTATE  g_reg;
static DESCINFO  g_sels[MAX_SELS];
static int       g_selCnt = 0;
static int       g_selIdx = 0;
static WPSLOT    g_wp[MAX_WPS];
static volatile DWORD g_watchTarget = 0x19920001UL;
static DWORD     g_eClk = 0;
static BOOL      g_probed = FALSE;
static char      g_szStatus[96];

/* Palette */
#define CLR_BG          RGB(10, 14, 20)
#define CLR_PANEL       RGB(17, 24, 34)
#define CLR_PANEL2      RGB(13, 18, 28)
#define CLR_BORDER      RGB(44, 64, 88)
#define CLR_TEXT        RGB(220, 232, 244)
#define CLR_MUTED       RGB(128, 150, 174)
#define CLR_CYAN        RGB(52, 212, 230)
#define CLR_GREEN       RGB(60, 212, 120)
#define CLR_AMBER       RGB(238, 188, 56)
#define CLR_RED         RGB(238, 86, 68)

static DWORD get_vxd_api(WORD wDevId)
{
    WORD lo;
    WORD hi;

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

static BOOL dpmi_get_descriptor(WORD wSel, BYTE FAR *lpBuf8)
{
    WORD failed;

    failed = 0;
    _asm {
        push es
        push di
        mov ax, 000Bh
        mov bx, wSel
        les di, lpBuf8
        int 31h
        jnc dgd_ok
        mov failed, 1
    dgd_ok:
        pop di
        pop es
    }
    return (failed == 0);
}

static WORD dpmi_get_seg_base(WORD wSel, DWORD FAR *lpBase)
{
    WORD hi;
    WORD lo;
    WORD failed;

    hi = 0;
    lo = 0;
    failed = 0;
    _asm {
        mov ax, 0006h
        mov bx, wSel
        int 31h
        jnc dsb_ok
        mov failed, 1
        jmp dsb_done
    dsb_ok:
        mov hi, cx
        mov lo, dx
    dsb_done:
    }
    if (failed) {
        return 1;
    }
    *lpBase = MAKELONG(lo, hi);
    return 0;
}

static BOOL dpmi_set_watchpoint(DWORD dwLin, BYTE bSize, BYTE bType,
                                WORD *pwHandle, WORD *pwErr)
{
    WORD bxh;
    WORD cxl;
    WORD dxv;
    WORD hdl;
    WORD err;
    WORD failed;

    bxh = HIWORD(dwLin);
    cxl = LOWORD(dwLin);
    dxv = (WORD)(((WORD)bType << 8) | bSize);
    hdl = 0;
    err = 0;
    failed = 0;
    _asm {
        mov ax, 0B00h
        mov bx, bxh
        mov cx, cxl
        mov dx, dxv
        int 31h
        jnc dsw_ok
        mov failed, 1
        mov err, ax
        jmp dsw_done
    dsw_ok:
        mov hdl, bx
    dsw_done:
    }
    if (failed) {
        *pwErr = err;
        return FALSE;
    }
    *pwHandle = hdl;
    *pwErr = 0;
    return TRUE;
}

static void dpmi_clear_watchpoint(WORD wHandle)
{
    _asm {
        mov ax, 0B01h
        mov bx, wHandle
        int 31h
    }
}

static BOOL dpmi_get_wp_state(WORD wHandle, BOOL *pbHit)
{
    WORD wpst;
    WORD failed;

    wpst = 0;
    failed = 0;
    _asm {
        mov ax, 0B02h
        mov bx, wHandle
        int 31h
        jnc dgw_ok
        mov failed, 1
        jmp dgw_done
    dgw_ok:
        mov wpst, ax
    dgw_done:
    }
    if (failed) {
        return FALSE;
    }
    *pbHit = ((wpst & 1) != 0);
    return TRUE;
}

static void dpmi_reset_wp(WORD wHandle)
{
    _asm {
        mov ax, 0B03h
        mov bx, wHandle
        int 31h
    }
}

static void decode_desc(DESCINFO *pd, WORD wSel, LPSTR name)
{
    BYTE b[8];
    DWORD base;
    DWORD limit;
    BYTE access;
    BYTE gran;

    memset(pd, 0, sizeof(DESCINFO));
    pd->wSel = wSel;
    lstrcpyn(pd->szName, name, 10);
    if (wSel == 0) {
        return;
    }
    if (!dpmi_get_descriptor(wSel, (BYTE FAR *)b)) {
        return;
    }
    pd->bValid = TRUE;
    memcpy(pd->raw, b, 8);
    limit = (DWORD)b[0] | ((DWORD)b[1] << 8) | ((DWORD)(b[6] & 0x0F) << 16);
    base  = (DWORD)b[2] | ((DWORD)b[3] << 8) | ((DWORD)b[4] << 16) | ((DWORD)b[7] << 24);
    access = b[5];
    gran = b[6];
    pd->dwBase = base;
    pd->bGran = ((gran & 0x80) != 0);
    pd->bBig = ((gran & 0x40) != 0);
    pd->dwLimit = pd->bGran ? ((limit << 12) | 0xFFFUL) : limit;
    pd->wAccess = access;
    pd->wFlags = gran;
    pd->bPresent = ((access & 0x80) != 0);
    pd->wDPL = (WORD)((access >> 5) & 3);
    pd->bCode = ((access & 0x18) == 0x18);
}

static void sample_registers(void)
{
    WORD cs_v, ip_v, ds_v, es_v, ss_v, sp_v, bp_v, fl_v;
    WORD msw_v, ldtr_v;
    BYTE FAR *pg;
    BYTE FAR *pi;
    TASKENTRY te;
    DWORD out[4];
    int i;

    g_reg.dwWinFlags = GetWinFlags();
    pg = (BYTE FAR *)g_reg.bGDTR;
    pi = (BYTE FAR *)g_reg.bIDTR;
    cs_v = ip_v = ds_v = es_v = ss_v = sp_v = bp_v = fl_v = 0;
    msw_v = ldtr_v = 0;

    _asm {
        mov cs_v, cs
        mov ds_v, ds
        mov es_v, es
        mov ss_v, ss
        mov sp_v, sp
        mov bp_v, bp
        pushf
        pop ax
        mov fl_v, ax
        call sr_next
    sr_next:
        pop ax
        mov ip_v, ax
        smsw ax
        mov msw_v, ax
        sldt ax
        mov ldtr_v, ax
        push es
        push bx
        les bx, pg
        sgdt fword ptr es:[bx]
        les bx, pi
        sidt fword ptr es:[bx]
        pop bx
        pop es
    }

    g_reg.wCS = cs_v;
    g_reg.wIP = ip_v;
    g_reg.wDS = ds_v;
    g_reg.wES = es_v;
    g_reg.wSS = ss_v;
    g_reg.wSP = sp_v;
    g_reg.wBP = bp_v;
    g_reg.wFlags = fl_v;
    g_reg.wCPL = (WORD)(cs_v & 3);
    g_reg.wMSW = msw_v;
    g_reg.wLDTR = ldtr_v;
    g_reg.bRing0Direct = (g_reg.wCPL == 0);

    /* Only execute CR0/DR0-DR7 reads when genuinely at CPL=0 (never #GP!) */
    g_reg.dwCR0 = (DWORD)msw_v;
    memset(g_reg.dwDR, 0, sizeof(g_reg.dwDR));
    if (g_reg.bRing0Direct) {
        WORD lo, hi;
        /* Read CR0 (0F 20 C0), DR0..DR3 (0F 21 C0..D8), DR6 (0F 21 F0), DR7 (0F 21 F8)
           using 32-bit operand prefix 66h and shr eax, 16 via _emit for MSC 6.0 compat */
        lo = hi = 0;
        _asm _emit 0x66
        _asm _emit 0x0F
        _asm _emit 0x20
        _asm _emit 0xC0
        _asm mov lo, ax
        _asm _emit 0x66
        _asm _emit 0xC1
        _asm _emit 0xE8
        _asm _emit 0x10
        _asm mov hi, ax
        g_reg.dwCR0 = MAKELONG(lo, hi);

        _asm _emit 0x66
        _asm _emit 0x0F
        _asm _emit 0x21
        _asm _emit 0xC0
        _asm mov lo, ax
        _asm _emit 0x66
        _asm _emit 0xC1
        _asm _emit 0xE8
        _asm _emit 0x10
        _asm mov hi, ax
        g_reg.dwDR[0] = MAKELONG(lo, hi);

        _asm _emit 0x66
        _asm _emit 0x0F
        _asm _emit 0x21
        _asm _emit 0xC8
        _asm mov lo, ax
        _asm _emit 0x66
        _asm _emit 0xC1
        _asm _emit 0xE8
        _asm _emit 0x10
        _asm mov hi, ax
        g_reg.dwDR[1] = MAKELONG(lo, hi);

        _asm _emit 0x66
        _asm _emit 0x0F
        _asm _emit 0x21
        _asm _emit 0xD0
        _asm mov lo, ax
        _asm _emit 0x66
        _asm _emit 0xC1
        _asm _emit 0xE8
        _asm _emit 0x10
        _asm mov hi, ax
        g_reg.dwDR[2] = MAKELONG(lo, hi);

        _asm _emit 0x66
        _asm _emit 0x0F
        _asm _emit 0x21
        _asm _emit 0xD8
        _asm mov lo, ax
        _asm _emit 0x66
        _asm _emit 0xC1
        _asm _emit 0xE8
        _asm _emit 0x10
        _asm mov hi, ax
        g_reg.dwDR[3] = MAKELONG(lo, hi);

        _asm _emit 0x66
        _asm _emit 0x0F
        _asm _emit 0x21
        _asm _emit 0xF0
        _asm mov lo, ax
        _asm _emit 0x66
        _asm _emit 0xC1
        _asm _emit 0xE8
        _asm _emit 0x10
        _asm mov hi, ax
        g_reg.dwDR[6] = MAKELONG(lo, hi);

        _asm _emit 0x66
        _asm _emit 0x0F
        _asm _emit 0x21
        _asm _emit 0xF8
        _asm mov lo, ax
        _asm _emit 0x66
        _asm _emit 0xC1
        _asm _emit 0xE8
        _asm _emit 0x10
        _asm mov hi, ax
        g_reg.dwDR[7] = MAKELONG(lo, hi);
    }

    /* Probe CLKVXD #GP fault counter if in Enhanced Mode */
    if (!g_probed) {
        g_probed = TRUE;
        if (g_reg.dwWinFlags & WF_ENHANCED) {
            g_eClk = get_vxd_api(CLKVXD_ID);
        }
    }
    g_reg.bClkVxd = FALSE;
    if (g_eClk) {
        out[0] = out[1] = out[2] = out[3] = 0;
        CallPmApi((DWORD FAR *)g_eClk, 5, (DWORD FAR *)out);
        if (out[0] == CLKVXD_SIG) {
            g_reg.bClkVxd = TRUE;
            g_reg.dwVxdGP = out[2];
        }
    }

    /* Build selector descriptor table */
    g_selCnt = 0;
    decode_desc(&g_sels[g_selCnt++], cs_v, "CS");
    decode_desc(&g_sels[g_selCnt++], ds_v, "DS");
    decode_desc(&g_sels[g_selCnt++], es_v, "ES");
    decode_desc(&g_sels[g_selCnt++], ss_v, "SS");
    decode_desc(&g_sels[g_selCnt++], ldtr_v, "LDTR");

    te.dwSize = sizeof(TASKENTRY);
    if (TaskFirst(&te)) {
        do {
            if (g_selCnt < MAX_SELS) {
                char nm[10];
                lstrcpyn(nm, te.szModule, 9);
                decode_desc(&g_sels[g_selCnt++], te.wSS, nm);
            }
        } while (TaskNext(&te) && g_selCnt < MAX_SELS);
    }

    if (g_selIdx >= g_selCnt) {
        g_selIdx = 0;
    }

    /* Poll armed DPMI hardware watchpoints */
    for (i = 0; i < MAX_WPS; i++) {
        if (g_wp[i].bArmed) {
            BOOL hit = FALSE;
            if (dpmi_get_wp_state(g_wp[i].wHandle, &hit) && hit) {
                g_wp[i].bTriggered = TRUE;
                dpmi_reset_wp(g_wp[i].wHandle);
            }
        }
    }
}

static void arm_sample_wp(HWND hWnd)
{
    DWORD base;
    DWORD lin;
    WORD hdl;
    WORD err;
    int slot;
    int i;

    slot = -1;
    for (i = 0; i < MAX_WPS; i++) {
        if (!g_wp[i].bArmed) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        lstrcpy(g_szStatus, "All 4 DPMI watchpoint slots armed (Clear first)");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    if (dpmi_get_seg_base(g_reg.wDS, &base) != 0) {
        lstrcpy(g_szStatus, "DPMI 0006h get DS base failed");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    {
        void FAR *lpWt = (void FAR *)&g_watchTarget;
        lin = base + (DWORD)FP_OFF(lpWt);
    }
    if (dpmi_set_watchpoint(lin, 4, 1, &hdl, &err)) {
        g_wp[slot].bArmed = TRUE;
        g_wp[slot].bTriggered = FALSE;
        g_wp[slot].wHandle = hdl;
        g_wp[slot].dwLinAddr = lin;
        g_wp[slot].bSize = 4;
        g_wp[slot].bType = 1;
        g_wp[slot].wLastErr = 0;
        wsprintf(g_szStatus, "Armed WP%d (h=%04X) WRITE4 @ %08lX", slot, hdl, lin);
    } else {
        g_wp[slot].wLastErr = err;
        wsprintf(g_szStatus, "DPMI 0B00h denied (err=%04X) - host may not expose DRx", err);
    }
    InvalidateRect(hWnd, NULL, FALSE);
}

static void clear_all_wps(HWND hWnd)
{
    int i;

    for (i = 0; i < MAX_WPS; i++) {
        if (g_wp[i].bArmed) {
            dpmi_clear_watchpoint(g_wp[i].wHandle);
            g_wp[i].bArmed = FALSE;
            g_wp[i].bTriggered = FALSE;
        }
    }
    lstrcpy(g_szStatus, "Cleared all DPMI hardware watchpoints");
    InvalidateRect(hWnd, NULL, FALSE);
}

static void touch_watch_var(HWND hWnd)
{
    g_watchTarget++;
    sample_registers();
    wsprintf(g_szStatus, "Wrote g_watchTarget = %08lX (polling DPMI 0B02h)", g_watchTarget);
    InvalidateRect(hWnd, NULL, FALSE);
}

static void dump_report(HWND hWnd)
{
    HFILE hf;
    char buf[256];
    int i;

    hf = _lcreat("C:\\TMP\\RING0DBG.TXT", 0);
    if (hf == HFILE_ERROR) {
        lstrcpy(g_szStatus, "Cannot create C:\\TMP\\RING0DBG.TXT");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    wsprintf(buf, "RING0DBG Snapshot\r\nCS:IP=%04X:%04X DS=%04X ES=%04X SS:SP=%04X:%04X BP=%04X FL=%04X CPL=%u MSW=%04X\r\n",
        g_reg.wCS, g_reg.wIP, g_reg.wDS, g_reg.wES, g_reg.wSS, g_reg.wSP,
        g_reg.wBP, g_reg.wFlags, g_reg.wCPL, g_reg.wMSW);
    _lwrite(hf, buf, lstrlen(buf));
    for (i = 0; i < g_selCnt; i++) {
        wsprintf(buf, "SEL %s %04X base=%08lX lim=%08lX acc=%02X DPL=%u P=%d\r\n",
            (LPSTR)g_sels[i].szName, g_sels[i].wSel, g_sels[i].dwBase,
            g_sels[i].dwLimit, g_sels[i].wAccess, g_sels[i].wDPL, g_sels[i].bPresent);
        _lwrite(hf, buf, lstrlen(buf));
    }
    _lclose(hf);
    lstrcpy(g_szStatus, "Saved snapshot to C:\\TMP\\RING0DBG.TXT");
    InvalidateRect(hWnd, NULL, FALSE);
}

static void draw_box(HDC hdc, int x, int y, int w, int h, COLORREF fill, COLORREF border)
{
    HBRUSH hbr;
    HBRUSH hOldB;
    HPEN hp;
    HPEN hOldP;

    hbr = CreateSolidBrush(fill);
    hp = CreatePen(PS_SOLID, 1, border);
    hOldB = SelectObject(hdc, hbr);
    hOldP = SelectObject(hdc, hp);
    Rectangle(hdc, x, y, x + w, y + h);
    SelectObject(hdc, hOldB);
    SelectObject(hdc, hOldP);
    DeleteObject(hbr);
    DeleteObject(hp);
}

static void draw_fill(HDC hdc, int x, int y, int w, int h, COLORREF clr)
{
    RECT rc;
    HBRUSH hbr;

    rc.left = x;
    rc.top = y;
    rc.right = x + w;
    rc.bottom = y + h;
    hbr = CreateSolidBrush(clr);
    FillRect(hdc, &rc, hbr);
    DeleteObject(hbr);
}

static void draw_text_at(HDC hdc, int x, int y, COLORREF clr, LPSTR s)
{
    SetTextColor(hdc, clr);
    TextOut(hdc, x, y, s, lstrlen(s));
}

static void paint_scene(HDC hdc, int cw, int ch)
{
    HFONT hFont;
    HFONT hOldFont;
    char buf[128];
    DWORD gdtBase, idtBase;
    WORD gdtLim, idtLim;
    DESCINFO *psel;
    int i;

    draw_fill(hdc, 0, 0, cw, ch, CLR_BG);
    SetBkMode(hdc, TRANSPARENT);
    hFont = GetStockObject(SYSTEM_FIXED_FONT);
    hOldFont = SelectObject(hdc, hFont);

    /* Top Header */
    draw_box(hdc, 8, 6, cw - 16, 32, CLR_PANEL, CLR_BORDER);
    draw_text_at(hdc, 18, 14, CLR_CYAN, "RING0DBG  16-BIT REGISTER & WATCHPOINT INSPECTOR");

    /* Left Top: Core Registers & CR0/MSW */
    draw_box(hdc, 8, 44, 356, 200, CLR_PANEL, CLR_BORDER);
    draw_text_at(hdc, 18, 52, CLR_CYAN, "LIVE REGISTERS & SYSTEM TABLES");
    wsprintf(buf, "CS:IP = %04X:%04X    SS:SP = %04X:%04X",
        g_reg.wCS, g_reg.wIP, g_reg.wSS, g_reg.wSP);
    draw_text_at(hdc, 18, 72, CLR_TEXT, buf);
    wsprintf(buf, "DS    = %04X         ES    = %04X",
        g_reg.wDS, g_reg.wES);
    draw_text_at(hdc, 18, 88, CLR_TEXT, buf);
    wsprintf(buf, "BP    = %04X         FLAGS = %04X",
        g_reg.wBP, g_reg.wFlags);
    draw_text_at(hdc, 18, 104, CLR_TEXT, buf);

    wsprintf(buf, "FLAGS: %cO %cI %cS %cZ %cA %cP %cC",
        (g_reg.wFlags & 0x0800) ? '1' : '0',
        (g_reg.wFlags & 0x0200) ? '1' : '0',
        (g_reg.wFlags & 0x0080) ? '1' : '0',
        (g_reg.wFlags & 0x0040) ? '1' : '0',
        (g_reg.wFlags & 0x0010) ? '1' : '0',
        (g_reg.wFlags & 0x0004) ? '1' : '0',
        (g_reg.wFlags & 0x0001) ? '1' : '0');
    draw_text_at(hdc, 18, 122, CLR_GREEN, buf);

    gdtLim = *(WORD *)&g_reg.bGDTR[0];
    gdtBase = *(DWORD *)&g_reg.bGDTR[2];
    idtLim = *(WORD *)&g_reg.bIDTR[0];
    idtBase = *(DWORD *)&g_reg.bIDTR[2];
    wsprintf(buf, "GDTR  = %08lX:%04X  LDTR = %04X", gdtBase, gdtLim, g_reg.wLDTR);
    draw_text_at(hdc, 18, 144, CLR_AMBER, buf);
    wsprintf(buf, "IDTR  = %08lX:%04X  CPL  = %u", idtBase, idtLim, g_reg.wCPL);
    draw_text_at(hdc, 18, 160, CLR_AMBER, buf);

    wsprintf(buf, "MSW(CR0.L) = %04X  [PE=%u MP=%u EM=%u TS=%u]",
        g_reg.wMSW,
        g_reg.wMSW & 1, (g_reg.wMSW >> 1) & 1,
        (g_reg.wMSW >> 2) & 1, (g_reg.wMSW >> 3) & 1);
    draw_text_at(hdc, 18, 180, CLR_CYAN, buf);

    wsprintf(buf, "Mode: %s  CPU:%s  CLKVXD #GP:%lu",
        (LPSTR)((g_reg.dwWinFlags & WF_ENHANCED) ? "ENHANCED" : "STANDARD"),
        (LPSTR)((g_reg.dwWinFlags & WF_CPU486) ? "486+" :
                ((g_reg.dwWinFlags & WF_CPU386) ? "386" : "286")),
        g_reg.dwVxdGP);
    draw_text_at(hdc, 18, 200, CLR_MUTED, buf);

    /* Left Bottom: DR0-DR7 + DPMI Hardware Watchpoints */
    draw_box(hdc, 8, 250, 356, 250, CLR_PANEL, CLR_BORDER);
    if (g_reg.bRing0Direct) {
        draw_text_at(hdc, 18, 258, CLR_GREEN, "CR0 / DR0-DR7 (DIRECT CPL=0 READ)");
        wsprintf(buf, "CR0=%08lX  DR6=%08lX  DR7=%08lX",
            g_reg.dwCR0, g_reg.dwDR[6], g_reg.dwDR[7]);
        draw_text_at(hdc, 18, 276, CLR_TEXT, buf);
        wsprintf(buf, "DR0=%08lX  DR1=%08lX", g_reg.dwDR[0], g_reg.dwDR[1]);
        draw_text_at(hdc, 18, 294, CLR_TEXT, buf);
        wsprintf(buf, "DR2=%08lX  DR3=%08lX", g_reg.dwDR[2], g_reg.dwDR[3]);
        draw_text_at(hdc, 18, 312, CLR_TEXT, buf);
    } else {
        draw_text_at(hdc, 18, 258, CLR_AMBER, "DR0-DR7 (GUARDED: #GP AT CPL!=0)");
        wsprintf(buf, "CPL=%u blocks MOV EAX,CR0 / DRx; using SMSW", g_reg.wCPL);
        draw_text_at(hdc, 18, 276, CLR_MUTED, buf);
        draw_text_at(hdc, 18, 294, CLR_CYAN, "+ DPMI INT 31h 0B00h-0B03h Watchpoints");
    }

    draw_text_at(hdc, 18, 326, CLR_GREEN, "HARDWARE WATCHPOINT SLOTS (DPMI 0B0xh)");
    for (i = 0; i < MAX_WPS; i++) {
        COLORREF sc;
        LPSTR st;
        if (!g_wp[i].bArmed) {
            st = "FREE";
            sc = CLR_MUTED;
            wsprintf(buf, "WP%d: %s  (last err=%04X)", i, (LPSTR)st, g_wp[i].wLastErr);
        } else {
            st = g_wp[i].bTriggered ? "HIT!" : "ARM ";
            sc = g_wp[i].bTriggered ? CLR_RED : CLR_GREEN;
            wsprintf(buf, "WP%d: %s h=%04X @ %08lX WR4",
                i, (LPSTR)st, g_wp[i].wHandle, g_wp[i].dwLinAddr);
        }
        draw_text_at(hdc, 18, 346 + i * 18, sc, buf);
    }

    {
        void FAR *lpWt = (void FAR *)&g_watchTarget;
        wsprintf(buf, "Watch target (%04X:%04X) = %08lX",
            g_reg.wDS, FP_OFF(lpWt), g_watchTarget);
    }
    draw_text_at(hdc, 18, 430, CLR_TEXT, buf);
    draw_text_at(hdc, 18, 452, CLR_MUTED, "Use Arm WP -> Touch Var -> watch HIT! latch");
    draw_text_at(hdc, 18, 470, CLR_MUTED, "Graceful fallback if DPMI host denies 0B00h");

    /* Right Panel: Selector Descriptor Table & Detail Decoder */
    draw_box(hdc, 372, 44, cw - 380, 456, CLR_PANEL, CLR_BORDER);
    draw_text_at(hdc, 382, 52, CLR_CYAN, "SELECTOR DESCRIPTORS (DPMI 000Bh / TOOLHELP)");
    draw_text_at(hdc, 382, 72, CLR_MUTED, "NAME     SEL  BASE     LIMIT    AC DP P");
    for (i = 0; i < g_selCnt && i < 12; i++) {
        COLORREF rc = (i == g_selIdx) ? CLR_CYAN : CLR_TEXT;
        if (i == g_selIdx) {
            draw_fill(hdc, 380, 90 + i * 18, cw - 396, 17, RGB(26, 44, 64));
        }
        if (g_sels[i].bValid) {
            wsprintf(buf, "%-8s %04X %08lX %08lX %02X  %u %c",
                (LPSTR)g_sels[i].szName, g_sels[i].wSel,
                g_sels[i].dwBase, g_sels[i].dwLimit,
                g_sels[i].wAccess, g_sels[i].wDPL,
                g_sels[i].bPresent ? 'Y' : 'N');
        } else {
            wsprintf(buf, "%-8s %04X (unavailable / null)",
                (LPSTR)g_sels[i].szName, g_sels[i].wSel);
            rc = CLR_MUTED;
        }
        draw_text_at(hdc, 382, 91 + i * 18, rc, buf);
    }

    /* Selected Descriptor Raw Breakdown */
    draw_box(hdc, 382, 322, cw - 400, 164, CLR_PANEL2, CLR_BORDER);
    if (g_selCnt > 0) {
        psel = &g_sels[g_selIdx];
        wsprintf(buf, "DECODED: %s (%04X)", (LPSTR)psel->szName, psel->wSel);
        draw_text_at(hdc, 392, 332, CLR_AMBER, buf);
        if (psel->bValid) {
            wsprintf(buf, "Raw: %02X %02X %02X %02X %02X %02X %02X %02X",
                psel->raw[0], psel->raw[1], psel->raw[2], psel->raw[3],
                psel->raw[4], psel->raw[5], psel->raw[6], psel->raw[7]);
            draw_text_at(hdc, 392, 354, CLR_TEXT, buf);
            wsprintf(buf, "Base : 0x%08lX", psel->dwBase);
            draw_text_at(hdc, 392, 376, CLR_CYAN, buf);
            wsprintf(buf, "Limit: 0x%08lX (%s)", psel->dwLimit,
                (LPSTR)(psel->bGran ? "4KB Pages" : "Bytes"));
            draw_text_at(hdc, 392, 394, CLR_CYAN, buf);
            wsprintf(buf, "Type : %s | %s | DPL=%u | Present=%s",
                (LPSTR)(psel->bCode ? "CODE" : "DATA"),
                (LPSTR)(psel->bBig ? "32-BIT" : "16-BIT"),
                psel->wDPL,
                (LPSTR)(psel->bPresent ? "YES" : "NO"));
            draw_text_at(hdc, 392, 416, CLR_GREEN, buf);
            wsprintf(buf, "Access=0x%02X  Flags=0x%02X  RPL=%u",
                psel->wAccess, psel->wFlags, psel->wSel & 3);
            draw_text_at(hdc, 392, 438, CLR_MUTED, buf);
            wsprintf(buf, "TI=%s  Index=%u",
                (LPSTR)((psel->wSel & 4) ? "LDT" : "GDT"),
                psel->wSel >> 3);
            draw_text_at(hdc, 392, 456, CLR_MUTED, buf);
        } else {
            draw_text_at(hdc, 392, 366, CLR_MUTED, "Selector descriptor not readable.");
        }
    }

    /* Footer */
    draw_box(hdc, 8, ch - 26, cw - 16, 20, CLR_PANEL2, CLR_BORDER);
    draw_text_at(hdc, 18, ch - 23, CLR_TEXT, g_szStatus);

    SelectObject(hdc, hOldFont);
}

LRESULT FAR PASCAL WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    int cw;
    int ch;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Refresh", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            416, 10, 62, 24, hWnd, (HMENU)IDC_BTN_REFRESH,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        CreateWindow("BUTTON", "Arm WP", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            482, 10, 58, 24, hWnd, (HMENU)IDC_BTN_ARM_WP,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            544, 10, 52, 24, hWnd, (HMENU)IDC_BTN_CLR_WP,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        CreateWindow("BUTTON", "Touch", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            600, 10, 52, 24, hWnd, (HMENU)IDC_BTN_TOUCH,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        CreateWindow("BUTTON", "NextSel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            656, 10, 62, 24, hWnd, (HMENU)IDC_BTN_NEXTSEL,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        sample_registers();
        lstrcpy(g_szStatus, "Ready - SMSW/SGDT/SIDT/SLDT/DPMI 000Bh+0B0xh active (no #GP)");
        SetTimer(hWnd, IDT_POLL, 1500, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case IDC_BTN_REFRESH:
            sample_registers();
            lstrcpy(g_szStatus, "Registers & descriptors refreshed");
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case IDC_BTN_ARM_WP:
            arm_sample_wp(hWnd);
            break;
        case IDC_BTN_CLR_WP:
            clear_all_wps(hWnd);
            break;
        case IDC_BTN_TOUCH:
            touch_watch_var(hWnd);
            break;
        case IDC_BTN_NEXTSEL:
            if (g_selCnt > 0) {
                g_selIdx = (g_selIdx + 1) % g_selCnt;
            }
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case IDC_BTN_DUMP:
            dump_report(hWnd);
            break;
        }
        return 0;

    case WM_TIMER:
        sample_registers();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cw = rc.right - rc.left;
        ch = rc.bottom - rc.top;
        paint_scene(hdc, cw, ch);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_POLL);
        clear_all_wps(hWnd);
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

    (void)lpCmd;
    if (!hPrev) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "Ring0DbgClass";
        if (!RegisterClass(&wc)) {
            return 0;
        }
    }

    hWnd = CreateWindow("Ring0DbgClass",
        "RING0DBG - Hardware Breakpoint & Register Inspector",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        16, 12, 756, 566,
        NULL, NULL, hInst, NULL);
    if (!hWnd) {
        return 0;
    }
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
