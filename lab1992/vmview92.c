#include <windows.h>
#include <toolhelp.h>
#include <stdio.h>
#include <string.h>

/* VMVIEW92.EXE - Live 800x600x256 Memory / CR3 Page-Table Heatmap Visualizer */

#define SNAPVXD_ID      0x7A1B
#define CLKVXD_ID       0x7A1C
#define JAILVXD_ID      0x7A1D
#define PORTMON_ID      0x7A1A

#define SNAPVXD_SIG     0x534E3130UL
#define CLKVXD_SIG      0x434C4B31UL
#define JAILVXD_SIG     0x4A41494CUL
#define PORTMON_SIG     0x504D3130UL

#define IDC_BTN_SCAN    101
#define IDC_BTN_PAUSE   102
#define IDC_BTN_RESET   103
#define IDC_BTN_DUMP    104
#define IDC_BTN_JAIL    105
#define IDT_POLL        1

#define MAX_GHEAP_CELLS 256
#define MAX_TOP_BLOCKS  8

extern int FAR PASCAL CallPmApi(DWORD FAR *pEntry, WORD wFunc, DWORD FAR *pOut4);

typedef struct tagSNAPDATA {
    BOOL  bPresent;
    DWORD dwBootTick;
    DWORD dwCurTick;
    DWORD dwVmExecMs;
    DWORD dwPresentPgs;
    DWORD dwDirtyPgs;
    DWORD dwAccessedPgs;
    DWORD dwWritablePgs;
    DWORD dwFreePgs;
    DWORD dwSysPgs;
    DWORD dwVmPgs;
    DWORD dwCr3;
    DWORD dwSnapshots;
    DWORD dwApiCalls;
    WORD  wBuckets[16];
    DWORD dwPteMap[16];
} SNAPDATA;

typedef struct tagCLKDATA {
    BOOL  bPresent;
    DWORD dwOpen;
    DWORD dwRead;
    DWORD dwWrite;
    DWORD dwExec;
    DWORD dwOther;
    DWORD dwTotal;
    DWORD dwHooks;
    DWORD dwApiCalls;
    DWORD dwCurTick;
    DWORD dwCurBkt;
    DWORD dwPeakBkt;
    DWORD dwBktIdx;
    DWORD dwFaultGP;
    WORD  wBuckets[8];
} CLKDATA;

typedef struct tagPMDATA {
    BOOL  bPresent;
    DWORD dwHooks;
    DWORD dwCnt[6];
    DWORD dwTotal;
} PMDATA;

typedef struct tagJAILDATA {
    BOOL  bPresent;
    DWORD dwState;
    DWORD dwAllowed;
    DWORD dwOutside;
    DWORD dwChecked;
    DWORD dwWrites;
    DWORD dwBlocked;
    char  szLast[14];
} JAILDATA;

typedef struct tagBLOCKSUM {
    HGLOBAL hBlock;
    DWORD   dwAddr;
    DWORD   dwSize;
    WORD    wType;
    WORD    wcLock;
    HGLOBAL hOwner;
} BLOCKSUM;

static DWORD     g_wf = 0;
static BOOL      g_paused = FALSE;
static BOOL      g_probed = FALSE;
static DWORD     g_eSnap = 0;
static DWORD     g_eClk = 0;
static DWORD     g_ePm = 0;
static DWORD     g_eJail = 0;
static DWORD     g_polls = 0;

static SNAPDATA  g_snap;
static CLKDATA   g_clk;
static PMDATA    g_pm;
static JAILDATA  g_jail;

static BYTE      g_gheapMap[MAX_GHEAP_CELLS];
static WORD      g_gheapItems = 0;
static WORD      g_gheapFreeItems = 0;
static DWORD     g_gheapTotalBytes = 0;
static DWORD     g_gheapFreeBytes = 0;
static DWORD     g_gheapCodeBytes = 0;
static DWORD     g_gheapDataBytes = 0;
static DWORD     g_gheapResBytes = 0;
static WORD      g_userFreePct = 0;
static WORD      g_gdiFreePct = 0;
static DWORD     g_freeSpace = 0;
static MEMMANINFO g_mmi;
static BOOL      g_hasMmi = FALSE;
static BLOCKSUM  g_top[MAX_TOP_BLOCKS];
static int       g_topCnt = 0;

static char      g_szStatus[96];

/* Palette colors */
#define CLR_BG          RGB(10, 14, 22)
#define CLR_PANEL       RGB(18, 26, 38)
#define CLR_PANEL2      RGB(14, 20, 30)
#define CLR_BORDER      RGB(42, 62, 86)
#define CLR_TEXT        RGB(220, 232, 244)
#define CLR_MUTED       RGB(128, 150, 174)
#define CLR_CYAN        RGB(48, 208, 228)
#define CLR_GREEN       RGB(56, 208, 118)
#define CLR_AMBER       RGB(232, 184, 52)
#define CLR_RED         RGB(236, 86, 68)
#define CLR_VIOLET      RGB(168, 118, 232)
#define CLR_DARKCELL    RGB(26, 36, 50)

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

static void probe_vxds(void)
{
    g_wf = GetWinFlags();
    g_probed = TRUE;
    if (g_wf & WF_ENHANCED) {
        g_eSnap = get_vxd_api(SNAPVXD_ID);
        g_eClk  = get_vxd_api(CLKVXD_ID);
        g_ePm   = get_vxd_api(PORTMON_ID);
        g_eJail = get_vxd_api(JAILVXD_ID);
    } else {
        g_eSnap = 0;
        g_eClk  = 0;
        g_ePm   = 0;
        g_eJail = 0;
    }
}

static void unpack_words(DWORD dw, WORD *pLo, WORD *pHi)
{
    *pLo = (WORD)(dw & 0xFFFFUL);
    *pHi = (WORD)((dw >> 16) & 0xFFFFUL);
}

static void poll_vxds(void)
{
    DWORD out[4];
    int i;

    if (!g_probed) {
        probe_vxds();
    }

    /* SNAPVXD (0x7A1B) */
    g_snap.bPresent = FALSE;
    if (g_eSnap) {
        out[0] = out[1] = out[2] = out[3] = 0;
        CallPmApi((DWORD FAR *)g_eSnap, 0, (DWORD FAR *)out);
        if (out[0] == SNAPVXD_SIG) {
            g_snap.bPresent = TRUE;
            g_snap.dwBootTick = out[1];
            g_snap.dwCurTick = out[2];
            g_snap.dwVmExecMs = out[3];

            CallPmApi((DWORD FAR *)g_eSnap, 1, (DWORD FAR *)out);
            g_snap.dwPresentPgs = out[1];
            g_snap.dwDirtyPgs = out[2];
            g_snap.dwAccessedPgs = out[3];

            CallPmApi((DWORD FAR *)g_eSnap, 2, (DWORD FAR *)out);
            g_snap.dwFreePgs = out[1];
            g_snap.dwSysPgs = out[2];
            g_snap.dwVmPgs = out[3];

            CallPmApi((DWORD FAR *)g_eSnap, 3, (DWORD FAR *)out);
            g_snap.dwCr3 = out[1];
            g_snap.dwSnapshots = out[2];
            g_snap.dwWritablePgs = out[3];

            CallPmApi((DWORD FAR *)g_eSnap, 4, (DWORD FAR *)out);
            unpack_words(out[1], &g_snap.wBuckets[0], &g_snap.wBuckets[1]);
            unpack_words(out[2], &g_snap.wBuckets[2], &g_snap.wBuckets[3]);
            unpack_words(out[3], &g_snap.wBuckets[4], &g_snap.wBuckets[5]);

            CallPmApi((DWORD FAR *)g_eSnap, 5, (DWORD FAR *)out);
            unpack_words(out[1], &g_snap.wBuckets[6], &g_snap.wBuckets[7]);
            unpack_words(out[2], &g_snap.wBuckets[8], &g_snap.wBuckets[9]);
            unpack_words(out[3], &g_snap.wBuckets[10], &g_snap.wBuckets[11]);

            CallPmApi((DWORD FAR *)g_eSnap, 6, (DWORD FAR *)out);
            unpack_words(out[1], &g_snap.wBuckets[12], &g_snap.wBuckets[13]);
            unpack_words(out[2], &g_snap.wBuckets[14], &g_snap.wBuckets[15]);
            g_snap.dwApiCalls = out[3];

            for (i = 0; i < 6; i++) {
                CallPmApi((DWORD FAR *)g_eSnap, (WORD)(10 + i), (DWORD FAR *)out);
                if (i * 3 < 16) {
                    g_snap.dwPteMap[i * 3] = out[1];
                }
                if (i * 3 + 1 < 16) {
                    g_snap.dwPteMap[i * 3 + 1] = out[2];
                }
                if (i * 3 + 2 < 16) {
                    g_snap.dwPteMap[i * 3 + 2] = out[3];
                }
            }
        }
    }

    /* CLKVXD (0x7A1C) */
    g_clk.bPresent = FALSE;
    if (g_eClk) {
        out[0] = out[1] = out[2] = out[3] = 0;
        CallPmApi((DWORD FAR *)g_eClk, 0, (DWORD FAR *)out);
        if (out[0] == CLKVXD_SIG) {
            g_clk.bPresent = TRUE;
            g_clk.dwOpen = out[1];
            g_clk.dwRead = out[2];
            g_clk.dwWrite = out[3];

            CallPmApi((DWORD FAR *)g_eClk, 1, (DWORD FAR *)out);
            g_clk.dwExec = out[1];
            g_clk.dwOther = out[2];
            g_clk.dwTotal = out[3];

            CallPmApi((DWORD FAR *)g_eClk, 2, (DWORD FAR *)out);
            g_clk.dwHooks = out[1];
            g_clk.dwApiCalls = out[2];
            g_clk.dwCurTick = out[3];

            CallPmApi((DWORD FAR *)g_eClk, 3, (DWORD FAR *)out);
            g_clk.dwCurBkt = out[1];
            g_clk.dwPeakBkt = out[2];
            g_clk.dwBktIdx = out[3];

            CallPmApi((DWORD FAR *)g_eClk, 4, (DWORD FAR *)out);
            unpack_words(out[1], &g_clk.wBuckets[0], &g_clk.wBuckets[1]);
            unpack_words(out[2], &g_clk.wBuckets[2], &g_clk.wBuckets[3]);
            unpack_words(out[3], &g_clk.wBuckets[4], &g_clk.wBuckets[5]);

            CallPmApi((DWORD FAR *)g_eClk, 5, (DWORD FAR *)out);
            unpack_words(out[1], &g_clk.wBuckets[6], &g_clk.wBuckets[7]);
            g_clk.dwFaultGP = out[2];
        }
    }

    /* PORTMON (0x7A1A) */
    g_pm.bPresent = FALSE;
    if (g_ePm) {
        out[0] = out[1] = out[2] = out[3] = 0;
        CallPmApi((DWORD FAR *)g_ePm, 0, (DWORD FAR *)out);
        if (out[0] == PORTMON_SIG) {
            g_pm.bPresent = TRUE;
            g_pm.dwHooks = out[1];
            g_pm.dwCnt[0] = out[2];
            g_pm.dwCnt[1] = out[3];
            CallPmApi((DWORD FAR *)g_ePm, 1, (DWORD FAR *)out);
            g_pm.dwCnt[2] = out[1];
            g_pm.dwCnt[3] = out[2];
            g_pm.dwCnt[4] = out[3];
            CallPmApi((DWORD FAR *)g_ePm, 2, (DWORD FAR *)out);
            g_pm.dwCnt[5] = out[1];
            g_pm.dwTotal = out[2];
        }
    }

    /* JAILVXD (0x7A1D) */
    g_jail.bPresent = FALSE;
    if (g_eJail) {
        out[0] = out[1] = out[2] = out[3] = 0;
        CallPmApi((DWORD FAR *)g_eJail, 0, (DWORD FAR *)out);
        if (out[0] == JAILVXD_SIG) {
            g_jail.bPresent = TRUE;
            g_jail.dwState = out[1];
            g_jail.dwAllowed = out[2];
            g_jail.dwOutside = out[3];
            CallPmApi((DWORD FAR *)g_eJail, 1, (DWORD FAR *)out);
            g_jail.dwChecked = out[1];
            g_jail.dwWrites = out[2];
            g_jail.dwBlocked = out[3];
            CallPmApi((DWORD FAR *)g_eJail, 3, (DWORD FAR *)out);
            memcpy(g_jail.szLast, &out[1], 4);
            memcpy(g_jail.szLast + 4, &out[2], 4);
            memcpy(g_jail.szLast + 8, &out[3], 4);
            g_jail.szLast[12] = '\0';
            for (i = 0; i < 12; i++) {
                if (g_jail.szLast[i] != '\0' &&
                    ((BYTE)g_jail.szLast[i] < 32 || (BYTE)g_jail.szLast[i] > 126)) {
                    g_jail.szLast[i] = '.';
                }
            }
        }
    }
}

static void insert_top_block(GLOBALENTRY FAR *lpGe)
{
    int i;
    int pos;

    if (lpGe->wType == GT_FREE || lpGe->wType == GT_SENTINEL) {
        return;
    }
    pos = -1;
    for (i = 0; i < g_topCnt; i++) {
        if (lpGe->dwBlockSize > g_top[i].dwSize) {
            pos = i;
            break;
        }
    }
    if (pos < 0) {
        if (g_topCnt < MAX_TOP_BLOCKS) {
            pos = g_topCnt;
            g_topCnt++;
        } else {
            return;
        }
    } else {
        if (g_topCnt < MAX_TOP_BLOCKS) {
            g_topCnt++;
        }
        for (i = g_topCnt - 1; i > pos; i--) {
            g_top[i] = g_top[i - 1];
        }
    }
    g_top[pos].hBlock = lpGe->hBlock;
    g_top[pos].dwAddr = lpGe->dwAddress;
    g_top[pos].dwSize = lpGe->dwBlockSize;
    g_top[pos].wType = lpGe->wType;
    g_top[pos].wcLock = lpGe->wcLock;
    g_top[pos].hOwner = lpGe->hOwner;
}

static void walk_global_heap(void)
{
    GLOBALINFO gi;
    GLOBALENTRY ge;
    SYSHEAPINFO shi;
    BOOL ok;
    int idx;
    int count;

    memset(g_gheapMap, 0, sizeof(g_gheapMap));
    g_gheapTotalBytes = 0;
    g_gheapFreeBytes = 0;
    g_gheapCodeBytes = 0;
    g_gheapDataBytes = 0;
    g_gheapResBytes = 0;
    g_topCnt = 0;

    g_freeSpace = GetFreeSpace(0);

    shi.dwSize = sizeof(SYSHEAPINFO);
    if (SystemHeapInfo(&shi)) {
        g_userFreePct = shi.wUserFreePercent;
        g_gdiFreePct = shi.wGDIFreePercent;
    }

    g_mmi.dwSize = sizeof(MEMMANINFO);
    g_hasMmi = MemManInfo(&g_mmi);

    gi.dwSize = sizeof(GLOBALINFO);
    if (GlobalInfo(&gi)) {
        g_gheapItems = gi.wcItems;
        g_gheapFreeItems = gi.wcItemsFree;
    }

    ge.dwSize = sizeof(GLOBALENTRY);
    ok = GlobalFirst(&ge, GLOBAL_ALL);
    idx = 0;
    count = 0;
    while (ok && count < 1024) {
        g_gheapTotalBytes += ge.dwBlockSize;
        if (ge.wType == GT_FREE) {
            g_gheapFreeBytes += ge.dwBlockSize;
        } else if (ge.wType == GT_CODE) {
            g_gheapCodeBytes += ge.dwBlockSize;
        } else if (ge.wType == GT_DATA || ge.wType == GT_DGROUP) {
            g_gheapDataBytes += ge.dwBlockSize;
        } else if (ge.wType == GT_RESOURCE) {
            g_gheapResBytes += ge.dwBlockSize;
        }
        if (idx < MAX_GHEAP_CELLS) {
            g_gheapMap[idx] = (BYTE)(ge.wType & 0x0F);
            idx++;
        }
        insert_top_block(&ge);
        count++;
        ok = GlobalNext(&ge, GLOBAL_ALL);
    }
}

static void refresh_all(HWND hWnd)
{
    g_polls++;
    poll_vxds();
    walk_global_heap();
    wsprintf(g_szStatus,
        "Polls: %lu | Mode: %s | Heap: %u blk (%u free) | USER:%u%% GDI:%u%%",
        g_polls,
        (LPSTR)((g_wf & WF_ENHANCED) ? "ENHANCED" : "STANDARD"),
        g_gheapItems,
        g_gheapFreeItems,
        g_userFreePct,
        g_gdiFreePct);
    InvalidateRect(hWnd, NULL, FALSE);
}

static void reset_vxds(HWND hWnd)
{
    DWORD out[4];

    if (g_eSnap) {
        CallPmApi((DWORD FAR *)g_eSnap, 7, (DWORD FAR *)out);
    }
    if (g_eClk) {
        CallPmApi((DWORD FAR *)g_eClk, 6, (DWORD FAR *)out);
    }
    if (g_ePm) {
        CallPmApi((DWORD FAR *)g_ePm, 3, (DWORD FAR *)out);
    }
    if (g_eJail) {
        CallPmApi((DWORD FAR *)g_eJail, 6, (DWORD FAR *)out);
    }
    refresh_all(hWnd);
}

static void cycle_jail_mode(HWND hWnd)
{
    DWORD out[4];

    if (!g_eJail || !g_jail.bPresent) {
        lstrcpy(g_szStatus, "JAILVXD not loaded (Enhanced Mode VxD)");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    if ((g_jail.dwState & 1) == 0) {
        CallPmApi((DWORD FAR *)g_eJail, 4, (DWORD FAR *)out);
    } else if ((g_jail.dwState & 2) == 0) {
        CallPmApi((DWORD FAR *)g_eJail, 7, (DWORD FAR *)out);
    } else {
        CallPmApi((DWORD FAR *)g_eJail, 5, (DWORD FAR *)out);
    }
    refresh_all(hWnd);
}

static void dump_report(HWND hWnd)
{
    HFILE hf;
    char buf[1024];
    int i;

    hf = _lcreat("C:\\TMP\\VMVIEW92.TXT", 0);
    if (hf == HFILE_ERROR) {
        lstrcpy(g_szStatus, "Dump failed: cannot create C:\\TMP\\VMVIEW92.TXT");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    wsprintf(buf, "VMVIEW92 Telemetry Report\r\nMode: %s\r\nFreeSpace: %lu\r\nUSER Free: %u%%  GDI Free: %u%%\r\n",
        (LPSTR)((g_wf & WF_ENHANCED) ? "ENHANCED" : "STANDARD"),
        g_freeSpace, g_userFreePct, g_gdiFreePct);
    _lwrite(hf, buf, lstrlen(buf));

    wsprintf(buf, "GlobalHeap: %u items (%u free) total=%lu code=%lu data=%lu res=%lu free=%lu\r\n",
        g_gheapItems, g_gheapFreeItems, g_gheapTotalBytes,
        g_gheapCodeBytes, g_gheapDataBytes, g_gheapResBytes, g_gheapFreeBytes);
    _lwrite(hf, buf, lstrlen(buf));

    wsprintf(buf, "SNAPVXD: present=%d CR3=%08lX pres=%lu dirty=%lu acc=%lu wr=%lu freePg=%lu sysPg=%lu vmPg=%lu\r\n",
        g_snap.bPresent, g_snap.dwCr3, g_snap.dwPresentPgs, g_snap.dwDirtyPgs,
        g_snap.dwAccessedPgs, g_snap.dwWritablePgs, g_snap.dwFreePgs, g_snap.dwSysPgs, g_snap.dwVmPgs);
    _lwrite(hf, buf, lstrlen(buf));

    wsprintf(buf, "CLKVXD: present=%d open=%lu read=%lu write=%lu exec=%lu total=%lu gp=%lu\r\n",
        g_clk.bPresent, g_clk.dwOpen, g_clk.dwRead, g_clk.dwWrite, g_clk.dwExec, g_clk.dwTotal, g_clk.dwFaultGP);
    _lwrite(hf, buf, lstrlen(buf));

    wsprintf(buf, "JAILVXD: present=%d state=%04lX allow=%lu outside=%lu blocked=%lu last=%s\r\n",
        g_jail.bPresent, g_jail.dwState, g_jail.dwAllowed, g_jail.dwOutside, g_jail.dwBlocked,
        (LPSTR)(g_jail.szLast[0] ? g_jail.szLast : "(none)"));
    _lwrite(hf, buf, lstrlen(buf));

    for (i = 0; i < g_topCnt; i++) {
        wsprintf(buf, "TOP %d: h=%04X base=%08lX size=%lu type=%u lock=%u\r\n",
            i, g_top[i].hBlock, g_top[i].dwAddr, g_top[i].dwSize, g_top[i].wType, g_top[i].wcLock);
        _lwrite(hf, buf, lstrlen(buf));
    }
    _lclose(hf);
    lstrcpy(g_szStatus, "Saved report to C:\\TMP\\VMVIEW92.TXT");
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

static void draw_badge(HDC hdc, int x, int y, int w, LPSTR name, BOOL on)
{
    draw_box(hdc, x, y, w, 20, on ? RGB(18, 56, 38) : RGB(32, 24, 30),
        on ? CLR_GREEN : RGB(96, 54, 60));
    draw_text_at(hdc, x + 7, y + 3, on ? CLR_GREEN : RGB(200, 120, 128), name);
}

static COLORREF heap_type_color(BYTE t)
{
    switch (t) {
    case GT_CODE:         return CLR_CYAN;
    case GT_DGROUP:
    case GT_DATA:         return CLR_GREEN;
    case GT_RESOURCE:     return CLR_AMBER;
    case GT_TASK:
    case GT_MODULE:       return CLR_VIOLET;
    case GT_INTERNAL:
    case GT_BURGERMASTER:
    case GT_SENTINEL:     return CLR_RED;
    case GT_FREE:         return RGB(24, 36, 52);
    default:              return RGB(92, 114, 140);
    }
}

static LPSTR heap_type_name(WORD t)
{
    switch (t) {
    case GT_CODE:         return "CODE";
    case GT_DGROUP:       return "DGRP";
    case GT_DATA:         return "DATA";
    case GT_RESOURCE:     return "RSRC";
    case GT_TASK:         return "TASK";
    case GT_MODULE:       return "MOD ";
    case GT_INTERNAL:     return "INTL";
    case GT_BURGERMASTER: return "BMST";
    case GT_FREE:         return "FREE";
    default:              return "OTH ";
    }
}

static void draw_bar(HDC hdc, int x, int y, int w, int h, DWORD val, DWORD maxVal, COLORREF clr)
{
    int fw;

    draw_fill(hdc, x, y, w, h, RGB(22, 32, 46));
    if (maxVal == 0) {
        maxVal = 1;
    }
    if (val > maxVal) {
        val = maxVal;
    }
    fw = (int)((val * (DWORD)w) / maxVal);
    if (fw > 0) {
        draw_fill(hdc, x, y, fw, h, clr);
    }
}

static void paint_scene(HDC hdc, int cw, int ch)
{
    HFONT hFont;
    HFONT hOldFont;
    char buf[128];
    int i;
    int px;
    int py;
    int state;
    COLORREF c;
    WORD maxB;
    int bh;

    draw_fill(hdc, 0, 0, cw, ch, CLR_BG);
    SetBkMode(hdc, TRANSPARENT);
    hFont = GetStockObject(SYSTEM_FIXED_FONT);
    hOldFont = SelectObject(hdc, hFont);

    /* Header strip (buttons live in y=8..32 at right side) */
    draw_box(hdc, 8, 6, cw - 16, 32, CLR_PANEL, CLR_BORDER);
    draw_text_at(hdc, 18, 14, CLR_CYAN, "VMVIEW92");
    draw_badge(hdc, 108, 12, 74, "SNAPVXD", g_snap.bPresent);
    draw_badge(hdc, 188, 12, 68, "CLKVXD", g_clk.bPresent);
    draw_badge(hdc, 262, 12, 74, "PORTMON", g_pm.bPresent);
    draw_badge(hdc, 342, 12, 74, "JAILVXD", g_jail.bPresent);

    /* Left Top Panel: CR3 Page-Table Heatmap (16x16 = 256 linear pages 0..1MB) */
    draw_box(hdc, 8, 44, 340, 264, CLR_PANEL, CLR_BORDER);
    if (g_snap.bPresent) {
        wsprintf(buf, "CR3 PAGE HEATMAP  CR3=%08lX", g_snap.dwCr3);
        draw_text_at(hdc, 18, 52, CLR_CYAN, buf);
    } else {
        draw_text_at(hdc, 18, 52, CLR_AMBER, "PAGE HEATMAP (STD/SIM - LOAD SNAPVXD)");
    }

    for (i = 0; i < 256; i++) {
        px = 18 + (i & 15) * 19;
        py = 74 + (i >> 4) * 11;
        if (g_snap.bPresent) {
            state = (int)((g_snap.dwPteMap[i >> 4] >> ((i & 15) * 2)) & 3UL);
        } else {
            /* Standard mode: visualize real global heap activity across 256 buckets */
            BYTE gt = g_gheapMap[i];
            if (gt == GT_FREE || gt == 0) {
                state = 0;
            } else if (gt == GT_CODE || gt == GT_MODULE) {
                state = 1;
            } else if (gt == GT_RESOURCE || gt == GT_TASK) {
                state = 2;
            } else {
                state = 3;
            }
        }
        if (state == 0) {
            c = CLR_DARKCELL;
        } else if (state == 1) {
            c = CLR_CYAN;
        } else if (state == 2) {
            c = CLR_AMBER;
        } else {
            c = CLR_RED;
        }
        draw_fill(hdc, px, py, 16, 9, c);
    }

    /* Legend + summary below PTE map */
    draw_fill(hdc, 18, 256, 10, 10, CLR_DARKCELL);
    draw_text_at(hdc, 32, 254, CLR_MUTED, "ABS");
    draw_fill(hdc, 74, 256, 10, 10, CLR_CYAN);
    draw_text_at(hdc, 88, 254, CLR_MUTED, "PRES/CODE");
    draw_fill(hdc, 174, 256, 10, 10, CLR_AMBER);
    draw_text_at(hdc, 188, 254, CLR_MUTED, "ACC/RSRC");
    draw_fill(hdc, 266, 256, 10, 10, CLR_RED);
    draw_text_at(hdc, 280, 254, CLR_MUTED, "DRT/DATA");

    if (g_snap.bPresent) {
        wsprintf(buf, "P:%lu D:%lu A:%lu W:%lu | Free:%lu Sys:%lu VM:%lu",
            g_snap.dwPresentPgs, g_snap.dwDirtyPgs, g_snap.dwAccessedPgs,
            g_snap.dwWritablePgs, g_snap.dwFreePgs, g_snap.dwSysPgs, g_snap.dwVmPgs);
    } else if (g_hasMmi) {
        wsprintf(buf, "MMI Free:%lu Tot:%lu Swap:%lu PgSz:%u",
            g_mmi.dwFreePages, g_mmi.dwTotalPages, g_mmi.dwSwapFilePages, g_mmi.wPageSize);
    } else {
        wsprintf(buf, "FreeSpace:%luK Code:%luK Data:%luK Res:%luK",
            g_freeSpace >> 10, g_gheapCodeBytes >> 10,
            g_gheapDataBytes >> 10, g_gheapResBytes >> 10);
    }
    draw_text_at(hdc, 18, 276, CLR_TEXT, buf);

    /* Left Bottom Panel: TOOLHELP Global Heap Selector Map + Top Blocks */
    draw_box(hdc, 8, 314, 340, 200, CLR_PANEL, CLR_BORDER);
    wsprintf(buf, "TOOLHELP GLOBAL HEAP (%u BLKS / %u FREE)",
        g_gheapItems, g_gheapFreeItems);
    draw_text_at(hdc, 18, 322, CLR_GREEN, buf);

    for (i = 0; i < MAX_GHEAP_CELLS; i++) {
        px = 18 + (i & 31) * 10;
        py = 342 + (i >> 5) * 6;
        draw_fill(hdc, px, py, 9, 5, heap_type_color(g_gheapMap[i]));
    }

    draw_text_at(hdc, 18, 396, CLR_MUTED, "HDL  BASE     SIZE   TYP  LK  OWN");
    for (i = 0; i < g_topCnt && i < 6; i++) {
        wsprintf(buf, "%04X %08lX %5luK %s %2u %04X",
            g_top[i].hBlock, g_top[i].dwAddr,
            (g_top[i].dwSize + 1023UL) >> 10,
            (LPSTR)heap_type_name(g_top[i].wType),
            g_top[i].wcLock, g_top[i].hOwner);
        draw_text_at(hdc, 18, 412 + i * 14, CLR_TEXT, buf);
    }

    /* Right Top: SNAPVXD + Tick Histogram */
    draw_box(hdc, 356, 44, cw - 364, 130, CLR_PANEL, CLR_BORDER);
    draw_text_at(hdc, 366, 52, CLR_CYAN, "SNAPVXD (7A1Bh) - VM UPTIME & TICK BUCKETS");
    if (g_snap.bPresent) {
        wsprintf(buf, "Up:%lums VM:%lums Snaps:%lu API:%lu",
            g_snap.dwCurTick - g_snap.dwBootTick,
            g_snap.dwVmExecMs, g_snap.dwSnapshots, g_snap.dwApiCalls);
        draw_text_at(hdc, 366, 70, CLR_TEXT, buf);
        maxB = 1;
        for (i = 0; i < 16; i++) {
            if (g_snap.wBuckets[i] > maxB) {
                maxB = g_snap.wBuckets[i];
            }
        }
        for (i = 0; i < 16; i++) {
            bh = (int)(((DWORD)g_snap.wBuckets[i] * 56UL) / (DWORD)maxB);
            if (bh < 2 && g_snap.wBuckets[i] > 0) {
                bh = 2;
            }
            px = 368 + i * 22;
            draw_fill(hdc, px, 96, 16, 58, CLR_PANEL2);
            if (bh > 0) {
                draw_fill(hdc, px, 154 - bh, 16, bh, CLR_CYAN);
            }
        }
        draw_text_at(hdc, 366, 156, CLR_MUTED, "16 x 128ms snapshot delta histogram");
    } else {
        draw_text_at(hdc, 366, 76, CLR_MUTED, "Not active (Enhanced Mode + SNAPVXD.386)");
        draw_text_at(hdc, 366, 98, CLR_TEXT, "Live System Heap Gauges:");
        wsprintf(buf, "USER Heap Free: %3u%%", g_userFreePct);
        draw_text_at(hdc, 366, 118, CLR_GREEN, buf);
        draw_bar(hdc, 540, 120, 176, 12, g_userFreePct, 100, CLR_GREEN);
        wsprintf(buf, "GDI  Heap Free: %3u%%", g_gdiFreePct);
        draw_text_at(hdc, 366, 140, CLR_CYAN, buf);
        draw_bar(hdc, 540, 142, 176, 12, g_gdiFreePct, 100, CLR_CYAN);
    }

    /* Right Mid: CLKVXD INT 21h Syscall Counter + Sparkline */
    draw_box(hdc, 356, 180, cw - 364, 128, CLR_PANEL, CLR_BORDER);
    draw_text_at(hdc, 366, 188, CLR_AMBER, "CLKVXD (7A1Ch) - INT 21h SYSCALL TELEMETRY");
    if (g_clk.bPresent) {
        wsprintf(buf, "OPEN:%lu READ:%lu WRITE:%lu EXEC:%lu",
            g_clk.dwOpen, g_clk.dwRead, g_clk.dwWrite, g_clk.dwExec);
        draw_text_at(hdc, 366, 206, CLR_TEXT, buf);
        wsprintf(buf, "TOT:%lu OTH:%lu CUR/s:%lu PK:%lu #GP:%lu",
            g_clk.dwTotal, g_clk.dwOther, g_clk.dwCurBkt,
            g_clk.dwPeakBkt, g_clk.dwFaultGP);
        draw_text_at(hdc, 366, 222, CLR_GREEN, buf);
        maxB = 1;
        for (i = 0; i < 8; i++) {
            if (g_clk.wBuckets[i] > maxB) {
                maxB = g_clk.wBuckets[i];
            }
        }
        for (i = 0; i < 8; i++) {
            bh = (int)(((DWORD)g_clk.wBuckets[i] * 50UL) / (DWORD)maxB);
            px = 368 + i * 44;
            draw_fill(hdc, px, 242, 36, 52, CLR_PANEL2);
            if (bh > 0) {
                draw_fill(hdc, px, 294 - bh, 36, bh,
                    (i == (int)((g_clk.dwBktIdx + 7) & 7)) ? CLR_RED : CLR_AMBER);
            }
        }
    } else {
        draw_text_at(hdc, 366, 212, CLR_MUTED, "CLKVXD.386 offline (load in SYSTEM.INI)");
        wsprintf(buf, "USER:%u%% GDI:%u%% Free:%luK",
            g_userFreePct, g_gdiFreePct, g_freeSpace >> 10);
        draw_text_at(hdc, 366, 240, CLR_TEXT, buf);
        draw_text_at(hdc, 366, 260, CLR_MUTED, "Enhanced Mode hooks INT 21h + PM #GP");
    }

    /* Right Bottom 1: PORTMON */
    draw_box(hdc, 356, 314, cw - 364, 96, CLR_PANEL, CLR_BORDER);
    draw_text_at(hdc, 366, 322, CLR_VIOLET, "PORTMON (7A1Ah) - I/O PORT TRAPS");
    if (g_pm.bPresent) {
        wsprintf(buf, "3C8:%lu 3C9:%lu 388:%lu 389:%lu",
            g_pm.dwCnt[0], g_pm.dwCnt[1], g_pm.dwCnt[2], g_pm.dwCnt[3]);
        draw_text_at(hdc, 366, 342, CLR_TEXT, buf);
        wsprintf(buf, "040:%lu 060:%lu TOTAL:%lu MASK:%02lX",
            g_pm.dwCnt[4], g_pm.dwCnt[5], g_pm.dwTotal, g_pm.dwHooks);
        draw_text_at(hdc, 366, 360, CLR_CYAN, buf);
        draw_bar(hdc, 366, 382, 350, 14, g_pm.dwTotal & 0x3FFUL, 1024, CLR_VIOLET);
    } else {
        draw_text_at(hdc, 366, 350, CLR_MUTED, "PORTMON.386 offline");
        draw_text_at(hdc, 366, 370, CLR_MUTED, "Traps VGA 3C8/3C9, OPL 388/389, PIT 040, KBD 060");
    }

    /* Right Bottom 2: JAILVXD */
    draw_box(hdc, 356, 416, cw - 364, 98, CLR_PANEL, CLR_BORDER);
    draw_text_at(hdc, 366, 424, CLR_RED, "JAILVXD (7A1Dh) - C:\\TMP\\ WRITE POLICY");
    if (g_jail.bPresent) {
        wsprintf(buf, "Mode: %s  Chk:%lu Allow:%lu Out:%lu",
            (LPSTR)(((g_jail.dwState & 1) == 0) ? "OFF" :
                    ((g_jail.dwState & 2) ? "STRICT" : "MONITOR")),
            g_jail.dwChecked, g_jail.dwAllowed, g_jail.dwOutside);
        draw_text_at(hdc, 366, 444, CLR_TEXT, buf);
        wsprintf(buf, "Writes(40h):%lu Blocked:%lu Hook:%lu",
            g_jail.dwWrites, g_jail.dwBlocked, (g_jail.dwState >> 8) & 1);
        draw_text_at(hdc, 366, 462, CLR_AMBER, buf);
        wsprintf(buf, "Last outside: %s",
            (LPSTR)(g_jail.szLast[0] ? g_jail.szLast : "(none)"));
        draw_text_at(hdc, 366, 482, CLR_MUTED, buf);
    } else {
        draw_text_at(hdc, 366, 448, CLR_MUTED, "JAILVXD.386 offline");
        draw_text_at(hdc, 366, 468, CLR_MUTED, "Default: safe monitor/log mode for C:\\TMP\\");
    }

    /* Footer status bar */
    draw_box(hdc, 8, ch - 26, cw - 16, 20, CLR_PANEL2, CLR_BORDER);
    draw_text_at(hdc, 18, ch - 23, CLR_TEXT, g_szStatus);

    SelectObject(hdc, hOldFont);
}

LRESULT FAR PASCAL WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    HDC memDC;
    HBITMAP hBmp;
    HBITMAP hOldBmp;
    RECT rc;
    int cw;
    int ch;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("BUTTON", "Scan", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            426, 10, 56, 24, hWnd, (HMENU)IDC_BTN_SCAN,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            486, 10, 58, 24, hWnd, (HMENU)IDC_BTN_PAUSE,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        CreateWindow("BUTTON", "Reset", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            548, 10, 58, 24, hWnd, (HMENU)IDC_BTN_RESET,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        CreateWindow("BUTTON", "Jail", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            610, 10, 52, 24, hWnd, (HMENU)IDC_BTN_JAIL,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        CreateWindow("BUTTON", "Dump", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            666, 10, 58, 24, hWnd, (HMENU)IDC_BTN_DUMP,
            ((LPCREATESTRUCT)lParam)->hInstance, NULL);
        refresh_all(hWnd);
        SetTimer(hWnd, IDT_POLL, 1000, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case IDC_BTN_SCAN:
            refresh_all(hWnd);
            break;
        case IDC_BTN_PAUSE:
            g_paused = !g_paused;
            SetDlgItemText(hWnd, IDC_BTN_PAUSE, g_paused ? "Run" : "Pause");
            break;
        case IDC_BTN_RESET:
            reset_vxds(hWnd);
            break;
        case IDC_BTN_JAIL:
            cycle_jail_mode(hWnd);
            break;
        case IDC_BTN_DUMP:
            dump_report(hWnd);
            break;
        }
        return 0;

    case WM_TIMER:
        if (!g_paused) {
            refresh_all(hWnd);
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cw = rc.right - rc.left;
        ch = rc.bottom - rc.top;
        if (cw < 400) {
            cw = 400;
        }
        if (ch < 300) {
            ch = 300;
        }
        memDC = CreateCompatibleDC(hdc);
        if (memDC) {
            hBmp = CreateCompatibleBitmap(hdc, cw, ch);
            if (hBmp) {
                hOldBmp = SelectObject(memDC, hBmp);
                paint_scene(memDC, cw, ch);
                BitBlt(hdc, 0, 0, cw, ch, memDC, 0, 0, SRCCOPY);
                SelectObject(memDC, hOldBmp);
                DeleteObject(hBmp);
            } else {
                paint_scene(hdc, cw, ch);
            }
            DeleteDC(memDC);
        } else {
            paint_scene(hdc, cw, ch);
        }
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_POLL);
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
        wc.lpszClassName = "VMView92Class";
        if (!RegisterClass(&wc)) {
            return 0;
        }
    }

    hWnd = CreateWindow("VMView92Class",
        "VMVIEW92 - Ring-0 CR3 Page-Table & Global Heap Heatmap",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        16, 10, 756, 578,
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
