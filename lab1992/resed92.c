#include <windows.h>
#include <stdio.h>
#include <string.h>

/* RESED92.EXE - Win16 NE Header, Segment, Resource, Import & Name Inspector */

#define ID_BTN_PREV   101
#define ID_BTN_NEXT   102
#define ID_TAB_SUM    103
#define ID_TAB_SEG    104
#define ID_TAB_IMP    105
#define ID_TAB_NAME   106
#define ID_LIST_DIR   199

#define TAB_SUMMARY   0
#define TAB_SEGMENTS  1
#define TAB_IMPORTS   2
#define TAB_NAMES     3

#define MAX_SEGS      20
#define MAX_IMPS      20
#define MAX_NAMES     20
#define MAX_RESTYPES  12

typedef struct {
    WORD sector;
    WORD length;
    WORD flags;
    WORD min_alloc;
} NE_SEG;

typedef struct {
    WORD type_id;
    WORD count;
} NE_RESTYPE;

typedef struct {
    char name[24];
    WORD ordinal;
} NE_RESNAME;

static const char *g_fallback[] = {
    "C:\\WINDOWS\\PROGMAN.EXE",
    "C:\\WINDOWS\\CALC.EXE",
    "C:\\WINDOWS\\CLOCK.EXE",
    "C:\\WINDOWS\\NOTEPAD.EXE",
    "C:\\WINDOWS\\WINFILE.EXE",
    "C:\\WINDOWS\\CONTROL.EXE",
    "C:\\WINDOWS\\PBRUSH.EXE",
    "C:\\WINDOWS\\SOL.EXE",
    "C:\\WINDOWS\\WINMINE.EXE",
    "C:\\WINDOWS\\TASKBAR.EXE",
    "C:\\WINDOWS\\NEINSPEC.EXE",
    "C:\\WINDOWS\\WRITE.EXE"
};
#define NUM_FALLBACK 12

static HINSTANCE g_hInst = NULL;
static HWND g_hWnd = NULL;
static HWND g_hListDir = NULL;
static int g_dir_count = 0;
static int g_sel = 0;
static int g_tab = TAB_SUMMARY;
static char g_cur_path[64];

static int g_ok = 0;
static char g_err[64];
static WORD g_ne_off = 0;
static BYTE g_link_ver = 0, g_link_rev = 0;
static WORD g_flags = 0;
static WORD g_cs = 0, g_ip = 0, g_ss = 0, g_sp = 0;
static WORD g_heap = 0, g_stack = 0;
static WORD g_seg_cnt = 0, g_mod_cnt = 0, g_ent_cnt = 0;
static WORD g_align = 9;
static BYTE g_os = 0, g_exp_maj = 0, g_exp_min = 0;
static WORD g_seg_shown = 0;
static WORD g_imp_shown = 0;
static WORD g_name_shown = 0;
static WORD g_rt_shown = 0;
static LONG g_file_size = 0;

static NE_SEG g_segs[MAX_SEGS];
static char g_imps[MAX_IMPS][18];
static NE_RESNAME g_names[MAX_NAMES];
static NE_RESTYPE g_rtypes[MAX_RESTYPES];

static void copy_str(char *dst, const char *src, int max_len)
{
    int i;
    i = 0;
    while (i < max_len - 1 && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static WORD rd_u16(const unsigned char *p)
{
    return (WORD)p[0] | ((WORD)p[1] << 8);
}

static const char *res_type_name(WORD tid)
{
    switch (tid) {
    case 0x8001: return "CURSOR";
    case 0x8002: return "BITMAP";
    case 0x8003: return "ICON";
    case 0x8004: return "MENU";
    case 0x8005: return "DIALOG";
    case 0x8006: return "STRING";
    case 0x8007: return "FONTDIR";
    case 0x8008: return "FONT";
    case 0x8009: return "ACCEL";
    case 0x800A: return "RCDATA";
    case 0x800C: return "GRPCUR";
    case 0x800E: return "GRPICON";
    case 0x8010: return "VERSION";
    }
    return "CUSTOM";
}

static void get_target_path(int idx, char *out)
{
    char fn[32];
    if (g_dir_count > 0 && g_hListDir) {
        if (idx < 0) idx = g_dir_count - 1;
        idx = idx % g_dir_count;
        SendMessage(g_hListDir, LB_GETTEXT, (WPARAM)idx, (LPARAM)(LPSTR)fn);
        sprintf(out, "C:\\WINDOWS\\%s", fn);
    } else {
        idx = ((idx % NUM_FALLBACK) + NUM_FALLBACK) % NUM_FALLBACK;
        lstrcpy(out, g_fallback[idx]);
    }
}

static void parse_ne(const char *path)
{
    HFILE hf;
    unsigned char mz[64];
    unsigned char ne[64];
    unsigned char tmp[64];
    WORD seg_off, res_off, rname_off, mod_off, imp_off;
    WORD mod_ptrs[MAX_IMPS];
    LONG pos;
    int i, n;
    BYTE slen;

    g_ok = 0;
    g_seg_shown = 0;
    g_imp_shown = 0;
    g_name_shown = 0;
    g_rt_shown = 0;
    g_err[0] = '\0';
    copy_str(g_cur_path, path, (int)sizeof(g_cur_path));

    hf = _lopen(path, OF_READ);
    if (hf == HFILE_ERROR) {
        lstrcpy(g_err, "Cannot open file");
        return;
    }
    g_file_size = _llseek(hf, 0L, 2);
    _llseek(hf, 0L, 0);

    n = (int)_lread(hf, (LPSTR)mz, sizeof(mz));
    if (n < 64 || mz[0] != 'M' || mz[1] != 'Z') {
        lstrcpy(g_err, "Not a valid MZ executable");
        _lclose(hf);
        return;
    }
    g_ne_off = rd_u16(mz + 0x3C);
    if ((LONG)g_ne_off + 64L > g_file_size) {
        lstrcpy(g_err, "DOS MZ executable (no NE header)");
        _lclose(hf);
        return;
    }
    _llseek(hf, (LONG)g_ne_off, 0);
    n = (int)_lread(hf, (LPSTR)ne, sizeof(ne));
    if (n < 64 || ne[0] != 'N' || ne[1] != 'E') {
        lstrcpy(g_err, "Not a Win16 NE binary");
        _lclose(hf);
        return;
    }

    g_link_ver = ne[0x02];
    g_link_rev = ne[0x03];
    g_flags    = rd_u16(ne + 0x0C);
    g_heap     = rd_u16(ne + 0x10);
    g_stack    = rd_u16(ne + 0x12);
    g_ip       = rd_u16(ne + 0x14);
    g_cs       = rd_u16(ne + 0x16);
    g_sp       = rd_u16(ne + 0x18);
    g_ss       = rd_u16(ne + 0x1A);
    g_seg_cnt  = rd_u16(ne + 0x1C);
    g_mod_cnt  = rd_u16(ne + 0x1E);
    g_ent_cnt  = rd_u16(ne + 0x06);
    seg_off    = rd_u16(ne + 0x22);
    res_off    = rd_u16(ne + 0x24);
    rname_off  = rd_u16(ne + 0x26);
    mod_off    = rd_u16(ne + 0x28);
    imp_off    = rd_u16(ne + 0x2A);
    g_align    = rd_u16(ne + 0x32);
    g_os       = ne[0x36];
    g_exp_min  = ne[0x3E];
    g_exp_maj  = ne[0x3F];

    /* Segment table */
    g_seg_shown = g_seg_cnt;
    if (g_seg_shown > MAX_SEGS) {
        g_seg_shown = MAX_SEGS;
    }
    _llseek(hf, (LONG)g_ne_off + (LONG)seg_off, 0);
    for (i = 0; i < (int)g_seg_shown; i++) {
        if (_lread(hf, (LPSTR)tmp, 8) != 8) {
            g_seg_shown = (WORD)i;
            break;
        }
        g_segs[i].sector    = rd_u16(tmp + 0);
        g_segs[i].length    = rd_u16(tmp + 2);
        g_segs[i].flags     = rd_u16(tmp + 4);
        g_segs[i].min_alloc = rd_u16(tmp + 6);
    }

    /* Resource table summary */
    if (res_off != rname_off && res_off > 0) {
        WORD rshift, tid, rcnt;
        _llseek(hf, (LONG)g_ne_off + (LONG)res_off, 0);
        if (_lread(hf, (LPSTR)tmp, 2) == 2) {
            rshift = rd_u16(tmp);
            (void)rshift;
            while (g_rt_shown < MAX_RESTYPES) {
                if (_lread(hf, (LPSTR)tmp, 8) != 8) break;
                tid = rd_u16(tmp + 0);
                if (tid == 0) break;
                rcnt = rd_u16(tmp + 2);
                g_rtypes[g_rt_shown].type_id = tid;
                g_rtypes[g_rt_shown].count = rcnt;
                g_rt_shown++;
                _llseek(hf, (LONG)rcnt * 12L, 1);
            }
        }
    }

    /* Imported module names */
    g_imp_shown = g_mod_cnt;
    if (g_imp_shown > MAX_IMPS) {
        g_imp_shown = MAX_IMPS;
    }
    if (g_imp_shown > 0) {
        _llseek(hf, (LONG)g_ne_off + (LONG)mod_off, 0);
        for (i = 0; i < (int)g_imp_shown; i++) {
            if (_lread(hf, (LPSTR)tmp, 2) != 2) {
                g_imp_shown = (WORD)i;
                break;
            }
            mod_ptrs[i] = rd_u16(tmp);
        }
        for (i = 0; i < (int)g_imp_shown; i++) {
            pos = (LONG)g_ne_off + (LONG)imp_off + (LONG)mod_ptrs[i];
            _llseek(hf, pos, 0);
            slen = 0;
            if (_lread(hf, (LPSTR)&slen, 1) == 1 && slen > 0) {
                if (slen > 16) slen = 16;
                _lread(hf, (LPSTR)g_imps[i], (UINT)slen);
                g_imps[i][slen] = '\0';
            } else {
                lstrcpy(g_imps[i], "(empty)");
            }
        }
    }

    /* Resident name table */
    _llseek(hf, (LONG)g_ne_off + (LONG)rname_off, 0);
    while (g_name_shown < MAX_NAMES) {
        slen = 0;
        if (_lread(hf, (LPSTR)&slen, 1) != 1 || slen == 0) {
            break;
        }
        n = (slen > 22) ? 22 : (int)slen;
        _lread(hf, (LPSTR)tmp, (UINT)slen);
        for (i = 0; i < n; i++) {
            g_names[g_name_shown].name[i] = (char)tmp[i];
        }
        g_names[g_name_shown].name[n] = '\0';
        if (_lread(hf, (LPSTR)tmp, 2) != 2) break;
        g_names[g_name_shown].ordinal = rd_u16(tmp);
        g_name_shown++;
    }

    _lclose(hf);
    g_ok = 1;
}

static void format_seg_flags(WORD f, char *out)
{
    out[0] = '\0';
    lstrcat(out, (f & 0x0001) ? "DATA " : "CODE ");
    if (f & 0x0010) lstrcat(out, "MOVE ");
    if (f & 0x0040) lstrcat(out, "PRELD ");
    if (f & 0x1000) lstrcat(out, "DISC ");
    if (f & 0x0100) lstrcat(out, "RELOC ");
}

static void paint_content(HDC hdc, RECT *rc)
{
    char line[96];
    char fbuf[40];
    int y, i, xcol;
    HFONT hOld, hFix;
    RECT hdr;
    HBRUSH hBr;

    hdr.left = 8; hdr.top = 34; hdr.right = rc->right - 8; hdr.bottom = 54;
    hBr = CreateSolidBrush(RGB(0, 0, 128));
    FillRect(hdc, &hdr, hBr);
    DeleteObject(hBr);

    hFix = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
    hOld = (HFONT)SelectObject(hdc, hFix);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 0));
    sprintf(line, " %s  (%ld bytes)  [NE @ 0x%04X]",
        g_cur_path, g_file_size, g_ne_off);
    TextOut(hdc, 10, 37, line, lstrlen(line));

    SetTextColor(hdc, RGB(0, 0, 0));
    y = 62;
    if (!g_ok) {
        SetTextColor(hdc, RGB(192, 0, 0));
        sprintf(line, "Error: %s", g_err);
        TextOut(hdc, 12, y, line, lstrlen(line));
        SelectObject(hdc, hOld);
        return;
    }

    if (g_tab == TAB_SUMMARY) {
        const char *osname;
        osname = (g_os == 2) ? "Windows" : (g_os == 1 ? "OS/2" : "Other");
        sprintf(line, "Linker: v%u.%u   Target OS: %s (%u)   WinVer: %u.%02u",
            (unsigned)g_link_ver, (unsigned)g_link_rev, osname,
            (unsigned)g_os, (unsigned)g_exp_maj, (unsigned)g_exp_min);
        TextOut(hdc, 12, y, line, lstrlen(line)); y += 16;

        sprintf(line, "Flags : 0x%04X  [%s%s%s%s]",
            g_flags,
            (g_flags & 0x8000) ? "DLL " : "EXE ",
            (g_flags & 0x0002) ? "MULTI " : "SINGLE ",
            (g_flags & 0x0008) ? "PROT " : "",
            (g_flags & 0x0300) == 0x0200 ? "GUI " : "");
        TextOut(hdc, 12, y, line, lstrlen(line)); y += 16;

        sprintf(line, "Entry : %04X:%04X   Stack: %04X:%04X   Align: 1<<%u",
            g_cs, g_ip, g_ss, g_sp, g_align);
        TextOut(hdc, 12, y, line, lstrlen(line)); y += 16;

        sprintf(line, "Heap  : %u B   StackSz: %u B   Segs: %u   Mods: %u   Ent: %u",
            g_heap, g_stack, g_seg_cnt, g_mod_cnt, g_ent_cnt);
        TextOut(hdc, 12, y, line, lstrlen(line)); y += 22;

        SetTextColor(hdc, RGB(0, 0, 128));
        TextOut(hdc, 12, y, "Resource Directory Summary:", 27); y += 16;
        SetTextColor(hdc, RGB(0, 0, 0));
        if (g_rt_shown == 0) {
            TextOut(hdc, 12, y, "  (No resources in NE table)", 28);
        } else {
            for (i = 0; i < (int)g_rt_shown; i++) {
                xcol = (i & 1) ? 260 : 12;
                sprintf(line, "  %-8s (0x%04X): %u",
                    res_type_name(g_rtypes[i].type_id),
                    g_rtypes[i].type_id, g_rtypes[i].count);
                TextOut(hdc, xcol, y, line, lstrlen(line));
                if (i & 1) y += 15;
            }
        }
    } else if (g_tab == TAB_SEGMENTS) {
        SetTextColor(hdc, RGB(0, 0, 128));
        TextOut(hdc, 12, y, "#  FileOff   Len     Alloc   Flags", 34);
        y += 16;
        SetTextColor(hdc, RGB(0, 0, 0));
        for (i = 0; i < (int)g_seg_shown && y < rc->bottom - 20; i++) {
            DWORD foff = (DWORD)g_segs[i].sector << g_align;
            format_seg_flags(g_segs[i].flags, fbuf);
            sprintf(line, "%2d 0x%06lX  0x%04X  0x%04X  %s",
                i + 1, foff, g_segs[i].length, g_segs[i].min_alloc, fbuf);
            TextOut(hdc, 12, y, line, lstrlen(line));
            y += 15;
        }
    } else if (g_tab == TAB_IMPORTS) {
        SetTextColor(hdc, RGB(0, 0, 128));
        sprintf(line, "Imported Modules (%u total, showing %u):", g_mod_cnt, g_imp_shown);
        TextOut(hdc, 12, y, line, lstrlen(line));
        y += 18;
        SetTextColor(hdc, RGB(0, 0, 0));
        for (i = 0; i < (int)g_imp_shown && y < rc->bottom - 20; i++) {
            xcol = (i >= 10) ? 240 : 12;
            if (i == 10) y = 80;
            sprintf(line, "%2d. %s", i + 1, g_imps[i]);
            TextOut(hdc, xcol, y, line, lstrlen(line));
            y += 16;
        }
    } else {
        SetTextColor(hdc, RGB(0, 0, 128));
        sprintf(line, "Resident Name Table (%u entries shown):", g_name_shown);
        TextOut(hdc, 12, y, line, lstrlen(line));
        y += 18;
        SetTextColor(hdc, RGB(0, 0, 0));
        for (i = 0; i < (int)g_name_shown && y < rc->bottom - 20; i++) {
            sprintf(line, "  Ord %3u : %s%s",
                g_names[i].ordinal, g_names[i].name,
                g_names[i].ordinal == 0 ? "  (module)" : "");
            TextOut(hdc, 12, y, line, lstrlen(line));
            y += 15;
        }
    }

    SelectObject(hdc, hOld);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    char path[64];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        CreateWindow("BUTTON", "< Prev",    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8,   6, 60, 22, hWnd, (HMENU)ID_BTN_PREV, g_hInst, NULL);
        CreateWindow("BUTTON", "Next >",    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            72,  6, 60, 22, hWnd, (HMENU)ID_BTN_NEXT, g_hInst, NULL);
        CreateWindow("BUTTON", "Summary",   WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            148, 6, 70, 22, hWnd, (HMENU)ID_TAB_SUM,  g_hInst, NULL);
        CreateWindow("BUTTON", "Segments",  WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            222, 6, 74, 22, hWnd, (HMENU)ID_TAB_SEG,  g_hInst, NULL);
        CreateWindow("BUTTON", "Imports",   WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            300, 6, 66, 22, hWnd, (HMENU)ID_TAB_IMP,  g_hInst, NULL);
        CreateWindow("BUTTON", "Names",     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            370, 6, 62, 22, hWnd, (HMENU)ID_TAB_NAME, g_hInst, NULL);

        g_hListDir = CreateWindow("LISTBOX", "", WS_CHILD | LBS_SORT,
            0, 0, 10, 10, hWnd, (HMENU)ID_LIST_DIR, g_hInst, NULL);
        if (g_hListDir) {
            SendMessage(g_hListDir, LB_DIR, 0, (LPARAM)(LPSTR)"C:\\WINDOWS\\*.EXE");
            g_dir_count = (int)SendMessage(g_hListDir, LB_GETCOUNT, 0, 0L);
            if (g_dir_count == LB_ERR) g_dir_count = 0;
        }
        g_sel = 0;
        get_target_path(g_sel, path);
        parse_ne(path);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_PREV) {
            g_sel--;
            if (g_sel < 0) {
                g_sel = (g_dir_count > 0 ? g_dir_count : NUM_FALLBACK) - 1;
            }
            get_target_path(g_sel, path);
            parse_ne(path);
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_BTN_NEXT) {
            g_sel++;
            if (g_sel >= (g_dir_count > 0 ? g_dir_count : NUM_FALLBACK)) {
                g_sel = 0;
            }
            get_target_path(g_sel, path);
            parse_ne(path);
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_TAB_SUM) {
            g_tab = TAB_SUMMARY;
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_TAB_SEG) {
            g_tab = TAB_SEGMENTS;
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_TAB_IMP) {
            g_tab = TAB_IMPORTS;
            InvalidateRect(hWnd, NULL, TRUE);
        } else if (wParam == ID_TAB_NAME) {
            g_tab = TAB_NAMES;
            InvalidateRect(hWnd, NULL, TRUE);
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_RIGHT) {
            SendMessage(hWnd, WM_COMMAND, ID_BTN_NEXT, 0L);
        } else if (wParam == VK_LEFT) {
            SendMessage(hWnd, WM_COMMAND, ID_BTN_PREV, 0L);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_content(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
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
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "ResEd92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("ResEd92Class", "ResEd92 - Win16 NE Inspector",
        WS_OVERLAPPEDWINDOW, 40, 30, 510, 315,
        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
