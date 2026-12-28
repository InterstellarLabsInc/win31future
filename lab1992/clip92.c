#include <windows.h>
#include <dos.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * CLIP92.EXE - Visual Multi-Clipboard History for Windows 3.1
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Hooks SetClipboardViewer chain (cleanly unhooked via ChangeClipboardChain)
 *   - Stores last 16 CF_TEXT and CF_BITMAP entries in GlobalAlloc far memory
 *   - Search filter, bitmap thumbnail preview, multi-line text preview
 *   - One-click Restore, Delete, Clear All, and optional HTTPS GitHub Gist share
 */

#define ID_SEARCH     701
#define ID_LIST       702
#define ID_BTN_REST   703
#define ID_BTN_DEL    704
#define ID_BTN_CLR    705
#define ID_BTN_GIST   706
#define ID_BTN_TOK    707

#define ID_TK_EDIT    801
#define ID_TK_OK      802
#define ID_TK_CANCEL  803

#define MAX_CLIPS     16
#define MAX_TXT_LEN   4096UL

#define CK_TEXT       1
#define CK_BITMAP     2

typedef struct {
    int     used;
    int     kind;
    HGLOBAL hData;
    HBITMAP hThumb;
    DWORD   size;
    char    time[12];
    char    summary[48];
} CLIP_ENTRY;

static HINSTANCE  g_hInst;
static HWND       g_hWnd;
static HWND       g_hNextViewer;
static HWND       g_hSearch;
static HWND       g_hList;
static HWND       g_hTokDlg;
static HWND       g_hTokEdit;
static HFONT      g_hFontUI;
static HFONT      g_hFontMono;

static CLIP_ENTRY g_clips[MAX_CLIPS];
static int        g_map[MAX_CLIPS];
static int        g_nMap = 0;
static int        g_nClips = 0;
static int        g_reentrant = 0;
static char       g_token[160];
static char       g_status[112] = "Clipboard viewer active (0/16 entries)";

static char to_lo(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static int str_contains_i(const char *hay, const char *ndl) {
    int i;
    int j;
    if (!ndl[0]) return 1;
    for (i = 0; hay[i]; i++) {
        for (j = 0; ndl[j] && hay[i + j]; j++) {
            if (to_lo(hay[i + j]) != to_lo(ndl[j])) break;
        }
        if (!ndl[j]) return 1;
    }
    return 0;
}

static void free_entry(CLIP_ENTRY *e) {
    if (e->hData) { GlobalFree(e->hData); e->hData = NULL; }
    if (e->hThumb) { DeleteObject(e->hThumb); e->hThumb = NULL; }
    e->used = 0;
    e->kind = 0;
    e->size = 0;
    e->summary[0] = '\0';
}

static void rebuild_list(void) {
    char q[64];
    char line[80];
    int i;
    int keep;
    char FAR *txt;

    GetWindowText(g_hSearch, q, sizeof(q));
    g_nMap = 0;
    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);

    for (i = 0; i < g_nClips; i++) {
        keep = 1;
        if (q[0]) {
            keep = str_contains_i(g_clips[i].summary, q);
            if (!keep && g_clips[i].kind == CK_TEXT && g_clips[i].hData) {
                txt = (char FAR *)GlobalLock(g_clips[i].hData);
                if (txt) {
                    char near_s[160];
                    int k;
                    for (k = 0; k < 159 && txt[k]; k++) near_s[k] = txt[k];
                    near_s[k] = '\0';
                    keep = str_contains_i(near_s, q);
                    GlobalUnlock(g_clips[i].hData);
                }
            }
        }
        if (keep) {
            g_map[g_nMap++] = i;
            wsprintf(line, "[%s] %s %s",
                     (LPSTR)g_clips[i].time,
                     (LPSTR)(g_clips[i].kind == CK_BITMAP ? "BMP" : "TXT"),
                     (LPSTR)g_clips[i].summary);
            SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)line);
        }
    }
    if (g_nMap > 0) SendMessage(g_hList, LB_SETCURSEL, 0, 0L);
    wsprintf(g_status, "Viewer active (%d/%d entries) | %d shown", g_nClips, MAX_CLIPS, g_nMap);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void push_entry_slot(void) {
    int i;
    if (g_nClips == MAX_CLIPS) {
        free_entry(&g_clips[MAX_CLIPS - 1]);
        g_nClips--;
    }
    for (i = g_nClips; i > 0; i--) {
        g_clips[i] = g_clips[i - 1];
    }
    g_clips[0].used = 1;
    g_clips[0].hData = NULL;
    g_clips[0].hThumb = NULL;
    g_clips[0].size = 0;
    g_nClips++;
}

static void capture_clipboard(void) {
    struct dostime_t dt;
    HANDLE hClip;
    LPSTR lpSrc;
    LPSTR lpDst;
    DWORD len;
    DWORD i;
    HBITMAP hBmp;
    BITMAP bm;
    HDC hdc;
    HDC hSrcDC;
    HDC hDstDC;
    HBITMAP hOldS;
    HBITMAP hOldD;
    char tbuf[12];
    char sum[48];
    int si;

    if (g_reentrant) return;
    if (!OpenClipboard(g_hWnd)) return;

    _dos_gettime(&dt);
    wsprintf(tbuf, "%02u:%02u:%02u", dt.hour, dt.minute, dt.second);

    if (IsClipboardFormatAvailable(CF_TEXT)) {
        hClip = GetClipboardData(CF_TEXT);
        if (hClip) {
            lpSrc = (LPSTR)GlobalLock(hClip);
            if (lpSrc) {
                len = (DWORD)lstrlen(lpSrc);
                if (len > MAX_TXT_LEN - 1) len = MAX_TXT_LEN - 1;
                if (len > 0) {
                    /* Deduplicate against top entry */
                    if (g_nClips > 0 && g_clips[0].kind == CK_TEXT && g_clips[0].hData && g_clips[0].size == len) {
                        LPSTR prev;
                        int same;
                        prev = (LPSTR)GlobalLock(g_clips[0].hData);
                        same = 1;
                        if (prev) {
                            for (i = 0; i < len; i++) {
                                if (prev[i] != lpSrc[i]) { same = 0; break; }
                            }
                            GlobalUnlock(g_clips[0].hData);
                        }
                        if (same) {
                            GlobalUnlock(hClip);
                            CloseClipboard();
                            return;
                        }
                    }

                    push_entry_slot();
                    g_clips[0].kind = CK_TEXT;
                    g_clips[0].size = len;
                    lstrcpy((LPSTR)g_clips[0].time, (LPSTR)tbuf);
                    g_clips[0].hData = GlobalAlloc(GMEM_MOVEABLE, len + 1);
                    if (g_clips[0].hData) {
                        lpDst = (LPSTR)GlobalLock(g_clips[0].hData);
                        if (lpDst) {
                            for (i = 0; i < len; i++) lpDst[i] = lpSrc[i];
                            lpDst[len] = '\0';
                            GlobalUnlock(g_clips[0].hData);
                        }
                    }
                    si = 0;
                    for (i = 0; i < len && si < 32; i++) {
                        char ch;
                        ch = lpSrc[i];
                        if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
                        sum[si++] = ch;
                    }
                    sum[si] = '\0';
                    lstrcpy((LPSTR)g_clips[0].summary, (LPSTR)sum);
                }
                GlobalUnlock(hClip);
            }
        }
    } else if (IsClipboardFormatAvailable(CF_BITMAP)) {
        hBmp = (HBITMAP)GetClipboardData(CF_BITMAP);
        if (hBmp && GetObject(hBmp, sizeof(BITMAP), &bm)) {
            push_entry_slot();
            g_clips[0].kind = CK_BITMAP;
            g_clips[0].size = (DWORD)bm.bmWidthBytes * (DWORD)bm.bmHeight;
            lstrcpy((LPSTR)g_clips[0].time, (LPSTR)tbuf);
            wsprintf(g_clips[0].summary, "%dx%d bitmap", bm.bmWidth, bm.bmHeight);

            hdc = GetDC(g_hWnd);
            hSrcDC = CreateCompatibleDC(hdc);
            hDstDC = CreateCompatibleDC(hdc);
            g_clips[0].hThumb = CreateCompatibleBitmap(hdc, 220, 140);
            if (g_clips[0].hThumb) {
                hOldS = (HBITMAP)SelectObject(hSrcDC, hBmp);
                hOldD = (HBITMAP)SelectObject(hDstDC, g_clips[0].hThumb);
                SetStretchBltMode(hDstDC, COLORONCOLOR);
                StretchBlt(hDstDC, 0, 0, 220, 140, hSrcDC, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
                SelectObject(hSrcDC, hOldS);
                SelectObject(hDstDC, hOldD);
            }
            DeleteDC(hSrcDC);
            DeleteDC(hDstDC);
            ReleaseDC(g_hWnd, hdc);
        }
    }

    CloseClipboard();
    rebuild_list();
}

static int get_sel_entry(void) {
    int lb;
    lb = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
    if (lb < 0 || lb >= g_nMap) return -1;
    return g_map[lb];
}

static void restore_selected(void) {
    int idx;
    CLIP_ENTRY *e;
    HGLOBAL hMem;
    LPSTR pSrc;
    LPSTR pDst;
    DWORD i;
    HDC hdc;
    HDC hSrcDC;
    HDC hDstDC;
    HBITMAP hCopy;
    HBITMAP hOldS;
    HBITMAP hOldD;

    idx = get_sel_entry();
    if (idx < 0) return;
    e = &g_clips[idx];

    g_reentrant = 1;
    if (OpenClipboard(g_hWnd)) {
        EmptyClipboard();
        if (e->kind == CK_TEXT && e->hData) {
            hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, e->size + 1);
            if (hMem) {
                pSrc = (LPSTR)GlobalLock(e->hData);
                pDst = (LPSTR)GlobalLock(hMem);
                if (pSrc && pDst) {
                    for (i = 0; i <= e->size; i++) pDst[i] = pSrc[i];
                }
                if (pSrc) GlobalUnlock(e->hData);
                if (pDst) GlobalUnlock(hMem);
                SetClipboardData(CF_TEXT, hMem);
            }
        } else if (e->kind == CK_BITMAP && e->hThumb) {
            hdc = GetDC(g_hWnd);
            hSrcDC = CreateCompatibleDC(hdc);
            hDstDC = CreateCompatibleDC(hdc);
            hCopy = CreateCompatibleBitmap(hdc, 220, 140);
            if (hCopy) {
                hOldS = (HBITMAP)SelectObject(hSrcDC, e->hThumb);
                hOldD = (HBITMAP)SelectObject(hDstDC, hCopy);
                BitBlt(hDstDC, 0, 0, 220, 140, hSrcDC, 0, 0, SRCCOPY);
                SelectObject(hSrcDC, hOldS);
                SelectObject(hDstDC, hOldD);
                SetClipboardData(CF_BITMAP, hCopy);
            }
            DeleteDC(hSrcDC);
            DeleteDC(hDstDC);
            ReleaseDC(g_hWnd, hdc);
        }
        CloseClipboard();
        wsprintf(g_status, "Restored entry %d to clipboard.", idx + 1);
    }
    g_reentrant = 0;
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void share_gist(void) {
    int idx;
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    LPSTR pSrc;
    char body[1024];
    char hdr[512];
    char resp[256];
    int blen;
    int got;
    DWORD i;

    idx = get_sel_entry();
    if (idx < 0 || g_clips[idx].kind != CK_TEXT || !g_clips[idx].hData) {
        lstrcpy((LPSTR)g_status, "Select a text clip to share as Gist.");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (!g_token[0]) {
        lstrcpy((LPSTR)g_status, "Click Token first to set GITHUB_TOKEN for Gist share.");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    if (net92_init() != NET92_OK || net92_dns("api.github.com", ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, 443, 5000) != NET92_OK) {
        lstrcpy((LPSTR)g_status, "Gist share failed: offline/DNS/TCP error.");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, "api.github.com") != TLS92_OK) {
        net92_tcp_close(&tcp);
        wsprintf(g_status, "TLS error: %s", (LPSTR)tls92_global_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    pSrc = (LPSTR)GlobalLock(g_clips[idx].hData);
    blen = 0;
    lstrcpy((LPSTR)body, "{\"public\":false,\"files\":{\"clip92.txt\":{\"content\":\"");
    blen = lstrlen((LPSTR)body);
    if (pSrc) {
        for (i = 0; pSrc[i] && blen < 960; i++) {
            char c;
            c = pSrc[i];
            if (c == '"' || c == '\\') { body[blen++] = '\\'; body[blen++] = c; }
            else if (c == '\r') continue;
            else if (c == '\n') { body[blen++] = '\\'; body[blen++] = 'n'; }
            else body[blen++] = c;
        }
        GlobalUnlock(g_clips[idx].hData);
    }
    lstrcpy((LPSTR)(body + blen), "\"}}}");
    blen += 4;
    body[blen] = '\0';

    wsprintf(hdr, "POST /gists HTTP/1.0\r\nHost: api.github.com\r\nUser-Agent: CLIP92/1.0\r\n"
                  "Authorization: Bearer %s\r\nContent-Type: application/json\r\n"
                  "Content-Length: %d\r\nConnection: close\r\n\r\n",
             (LPSTR)g_token, blen);
    tls92_send(tls, (const unsigned char *)hdr, (unsigned int)lstrlen((LPSTR)hdr));
    tls92_send(tls, (const unsigned char *)body, (unsigned int)blen);
    memset(hdr, 0, sizeof(hdr));

    got = tls92_recv(tls, (unsigned char *)resp, sizeof(resp) - 1, 5000);
    tls92_close(tls);
    net92_tcp_close(&tcp);
    if (got > 0) {
        resp[got] = '\0';
        for (i = 0; resp[i] && resp[i] != '\r' && resp[i] != '\n'; i++);
        resp[i] = '\0';
        wsprintf(g_status, "Gist reply: %s", (LPSTR)resp);
    } else {
        lstrcpy((LPSTR)g_status, "Gist sent (no response).");
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

LRESULT CALLBACK TokDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    (void)lParam;
    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "GitHub Token (memory only):", WS_CHILD | WS_VISIBLE,
                     12, 12, 260, 18, hwnd, NULL, g_hInst, NULL);
        g_hTokEdit = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
                                  12, 34, 286, 22, hwnd, (HMENU)ID_TK_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     140, 66, 74, 24, hwnd, (HMENU)ID_TK_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
                     224, 66, 74, 24, hwnd, (HMENU)ID_TK_CANCEL, g_hInst, NULL);
        return 0L;
    case WM_COMMAND:
        if (wParam == ID_TK_OK) {
            GetWindowText(g_hTokEdit, g_token, sizeof(g_token));
            SetWindowText(g_hTokEdit, "");
            DestroyWindow(hwnd);
            g_hTokDlg = NULL;
            lstrcpy((LPSTR)g_status, g_token[0] ? "Token stored in memory for Gist share." : "Token cleared.");
            InvalidateRect(g_hWnd, NULL, FALSE);
        } else if (wParam == ID_TK_CANCEL) {
            DestroyWindow(hwnd);
            g_hTokDlg = NULL;
        }
        return 0L;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        g_hTokDlg = NULL;
        return 0L;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    HDC hdcMem;
    HBITMAP hOld;
    RECT rc;
    RECT pr;
    HBRUSH br;
    int idx;
    int i;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        CreateWindow("STATIC", "Filter:", WS_CHILD | WS_VISIBLE,
                     10, 12, 42, 18, hwnd, NULL, g_hInst, NULL);
        g_hSearch = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                 54, 8, 178, 22, hwnd, (HMENU)ID_SEARCH, g_hInst, NULL);
        CreateWindow("BUTTON", "Restore", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                     242, 8, 66, 24, hwnd, (HMENU)ID_BTN_REST, g_hInst, NULL);
        CreateWindow("BUTTON", "Delete",  WS_CHILD | WS_VISIBLE,
                     312, 8, 56, 24, hwnd, (HMENU)ID_BTN_DEL,  g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",   WS_CHILD | WS_VISIBLE,
                     372, 8, 52, 24, hwnd, (HMENU)ID_BTN_CLR,  g_hInst, NULL);
        CreateWindow("BUTTON", "Gist",    WS_CHILD | WS_VISIBLE,
                     428, 8, 50, 24, hwnd, (HMENU)ID_BTN_GIST, g_hInst, NULL);
        CreateWindow("BUTTON", "Token",   WS_CHILD | WS_VISIBLE,
                     482, 8, 54, 24, hwnd, (HMENU)ID_BTN_TOK,  g_hInst, NULL);

        g_hList = CreateWindow("LISTBOX", "",
                               WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                               10, 40, 300, 294, hwnd, (HMENU)ID_LIST, g_hInst, NULL);
        SendMessage(g_hList, WM_SETFONT, (WPARAM)g_hFontMono, TRUE);

        g_hNextViewer = SetClipboardViewer(hwnd);
        return 0L;

    case WM_CHANGECBCHAIN:
        if ((HWND)wParam == g_hNextViewer) g_hNextViewer = (HWND)LOWORD(lParam);
        else if (g_hNextViewer) SendMessage(g_hNextViewer, msg, wParam, lParam);
        return 0L;

    case WM_DRAWCLIPBOARD:
        capture_clipboard();
        if (g_hNextViewer) SendMessage(g_hNextViewer, msg, wParam, lParam);
        return 0L;

    case WM_COMMAND:
        switch (wParam) {
        case ID_SEARCH:
            if (HIWORD(lParam) == EN_CHANGE) rebuild_list();
            break;
        case ID_LIST:
            if (HIWORD(lParam) == LBN_SELCHANGE) InvalidateRect(hwnd, NULL, FALSE);
            else if (HIWORD(lParam) == LBN_DBLCLK) restore_selected();
            break;
        case ID_BTN_REST: restore_selected(); break;
        case ID_BTN_DEL:
            idx = get_sel_entry();
            if (idx >= 0) {
                free_entry(&g_clips[idx]);
                for (i = idx; i < g_nClips - 1; i++) g_clips[i] = g_clips[i + 1];
                g_nClips--;
                rebuild_list();
            }
            break;
        case ID_BTN_CLR:
            for (i = 0; i < g_nClips; i++) free_entry(&g_clips[i]);
            g_nClips = 0;
            rebuild_list();
            break;
        case ID_BTN_GIST: share_gist(); break;
        case ID_BTN_TOK:
            if (g_hTokDlg && IsWindow(g_hTokDlg)) DestroyWindow(g_hTokDlg);
            g_hTokDlg = CreateWindow("Clip92DlgClass", "Gist Token",
                                     WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                                     180, 180, 322, 128, hwnd, NULL, g_hInst, NULL);
            if (g_hTokDlg) {
                ShowWindow(g_hTokDlg, SW_SHOW);
                SetFocus(g_hTokEdit);
            }
            break;
        }
        return 0L;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        br = CreateSolidBrush(RGB(214, 222, 230));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        SetRect(&pr, 322, 40, rc.right - 10, 334);
        br = CreateSolidBrush(RGB(252, 252, 250));
        FillRect(hdc, &pr, br);
        DeleteObject(br);
        FrameRect(hdc, &pr, (HBRUSH)GetStockObject(BLACK_BRUSH));

        idx = get_sel_entry();
        SetBkMode(hdc, TRANSPARENT);
        if (idx >= 0) {
            if (g_clips[idx].kind == CK_BITMAP && g_clips[idx].hThumb) {
                hdcMem = CreateCompatibleDC(hdc);
                hOld = (HBITMAP)SelectObject(hdcMem, g_clips[idx].hThumb);
                BitBlt(hdc, 330, 56, 220, 140, hdcMem, 0, 0, SRCCOPY);
                SelectObject(hdcMem, hOld);
                DeleteDC(hdcMem);
                SelectObject(hdc, g_hFontUI);
                SetTextColor(hdc, RGB(24, 36, 52));
                TextOut(hdc, 330, 206, g_clips[idx].summary, lstrlen((LPSTR)g_clips[idx].summary));
            } else if (g_clips[idx].kind == CK_TEXT && g_clips[idx].hData) {
                LPSTR txt;
                txt = (LPSTR)GlobalLock(g_clips[idx].hData);
                if (txt) {
                    InflateRect(&pr, -8, -8);
                    SelectObject(hdc, g_hFontMono);
                    SetTextColor(hdc, RGB(20, 28, 40));
                    DrawText(hdc, txt, -1, &pr, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
                    GlobalUnlock(g_clips[idx].hData);
                }
            }
        } else {
            SelectObject(hdc, g_hFontUI);
            SetTextColor(hdc, RGB(96, 108, 124));
            TextOut(hdc, 336, 160, "Copy text or bitmap anywhere.", 29);
        }

        SelectObject(hdc, g_hFontUI);
        SetTextColor(hdc, RGB(24, 36, 52));
        TextOut(hdc, 10, rc.bottom - 20, g_status, lstrlen((LPSTR)g_status));
        EndPaint(hwnd, &ps);
        return 0L;

    case WM_DESTROY:
        ChangeClipboardChain(hwnd, g_hNextViewer);
        for (i = 0; i < g_nClips; i++) free_entry(&g_clips[i]);
        memset(g_token, 0, sizeof(g_token));
        if (g_hFontUI) DeleteObject(g_hFontUI);
        PostQuitMessage(0);
        return 0L;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    WNDCLASS dc;
    MSG msg;
    HWND hwnd;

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
    wc.hbrBackground = NULL;
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Clip92Class";
    if (!RegisterClass(&wc)) return 0;

    dc.style = CS_HREDRAW | CS_VREDRAW;
    dc.lpfnWndProc = TokDlgProc;
    dc.cbClsExtra = 0;
    dc.cbWndExtra = 0;
    dc.hInstance = hInst;
    dc.hIcon = NULL;
    dc.hCursor = LoadCursor(NULL, IDC_ARROW);
    dc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    dc.lpszMenuName = NULL;
    dc.lpszClassName = "Clip92DlgClass";
    RegisterClass(&dc);

    hwnd = CreateWindow("Clip92Class",
                        "CLIP92 - Visual Multi-Clipboard History",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        20, 20, 578, 396, NULL, NULL, hInst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
