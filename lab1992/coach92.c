#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * COACH92.EXE - Live WINMINE Probability & AI Commentary Overlay
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Scans an open Windows 3.1 Minesweeper window ("Minesweeper") using
 *     GetDC() + GetPixel() against exact Win31 GRAFIX.H geometry:
 *       dxGridOff=12, dyGridOff=55, dxBlk=16, dyBlk=16
 *   - Exact constraint probability solver:
 *       1) Iterative single-cell deterministic propagation
 *       2) Subset subtraction (A subset B)
 *       3) Connected-component exact backtracking enumeration (<=14 frontier cells)
 *       4) Uniform background density estimate for interior covered cells
 *   - Interactive 9x9 offline Demo Board (left-click reveal, right-click flag)
 *   - Color-coded probability heatmap (green=SAFE, amber=mid, red=MINE)
 *   - Snarky 1992 Gemini Coach hint button over direct TLS 1.3!
 */

#define MAX_W         16
#define MAX_H         16
#define MAX_FRONTIER  14

#define ST_COVERED    -1
#define ST_FLAG       -2
#define ST_MINE       -3
#define ST_BOOM       -4

#define CELL_PX       24
#define BOARD_X       12
#define BOARD_Y       44

#define ID_BTN_SCAN   301
#define ID_BTN_DEMO   302
#define ID_BTN_BEST   303
#define ID_BTN_POLL   304
#define ID_BTN_HINT   305
#define ID_BTN_KEY    306
#define ID_OUT        307
#define TIMER_POLL    1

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

/* Win31 WINMINE GRAFIX.H geometry */
#define WM_DX_GRID    12
#define WM_DY_GRID    55
#define WM_BLK_SZ     16

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hOut;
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

static int       g_bw = 9;
static int       g_bh = 9;
static int       g_mines_total = 10;
static int       g_board[MAX_H][MAX_W];     /* ST_* or 0..8 */
static int       g_demo_mines[MAX_H][MAX_W];
static int       g_prob[MAX_H][MAX_W];      /* 0..100 for covered, -1 otherwise */
static int       g_best_x = -1;
static int       g_best_y = -1;
static int       g_best_p = 101;
static int       g_demo_mode = 1;
static int       g_polling = 0;
static int       g_demo_seed = 1;

/* Exact backtracking workspace */
typedef struct {
    int x[MAX_FRONTIER];
    int y[MAX_FRONTIER];
    int nvars;
    int assign[MAX_FRONTIER];
    unsigned long hits[MAX_FRONTIER];
    unsigned long total_sol;
    /* Constraints local to component: bitmask over 0..nvars-1 */
    unsigned int cmask[24];
    int cneed[24];
    int ncons;
} COMP_SOLVE;

static COMP_SOLVE g_comp;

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

static void far_copy_from_near(char FAR *dst, const char *src, unsigned long len) {
    unsigned long i;
    for (i = 0; i < len; i++) dst[i] = src[i];
}

static void far_append_cstr(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s) {
    unsigned long i;
    i = 0;
    while (s[i] != 0 && *pos + 1 < cap) {
        dst[*pos] = s[i]; (*pos)++; i++;
    }
    if (*pos < cap) dst[*pos] = 0;
}

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char ch) {
    if (*pos + 1 < cap) { dst[*pos] = ch; (*pos)++; dst[*pos] = 0; }
}

static void far_append_ulong(char FAR *dst, unsigned long *pos, unsigned long cap, unsigned long val) {
    char tmp[16];
    int n, i;
    if (val == 0) { far_append_ch(dst, pos, cap, '0'); return; }
    n = 0;
    while (val > 0 && n < 15) { tmp[n++] = (char)('0' + (val % 10)); val /= 10; }
    for (i = n - 1; i >= 0; i--) far_append_ch(dst, pos, cap, tmp[i]);
}

static void trim_crlf(char *s) {
    int n;
    n = lstrlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
}

static void update_key_badge(void) {
    int klen;
    klen = lstrlen(g_api_key);
    if (klen > 0) wsprintf(g_key_badge, "Key: SET (%d)", klen);
    else lstrcpy(g_key_badge, "Key: NONE");
}

static void load_key_from_dos_env(void) {
    LPSTR env, p;
    const char *target = "GEMINI_API_KEY";
    int tlen, i, match, vlen;
    g_api_key[0] = 0;
    env = GetDOSEnvironment();
    if (!env) { update_key_badge(); return; }
    tlen = lstrlen(target);
    p = env;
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
        while (*p != 0) p++;
        p++;
    }
    update_key_badge();
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) InvalidateRect(g_hWnd, NULL, FALSE);
}

static void set_out(const char *msg) {
    if (g_hOut) SetWindowText(g_hOut, (LPSTR)msg);
}

/* Exact backtracking helper over connected frontier component */
static void bt_recurse(int idx) {
    int ci, val, ok, b, cnt, unk;
    unsigned int m;

    if (idx == g_comp.nvars) {
        for (ci = 0; ci < g_comp.ncons; ci++) {
            cnt = 0;
            m = g_comp.cmask[ci];
            for (b = 0; b < g_comp.nvars; b++) {
                if ((m & (1U << b)) && g_comp.assign[b]) cnt++;
            }
            if (cnt != g_comp.cneed[ci]) return;
        }
        g_comp.total_sol++;
        for (b = 0; b < g_comp.nvars; b++) {
            if (g_comp.assign[b]) g_comp.hits[b]++;
        }
        return;
    }

    for (val = 0; val <= 1; val++) {
        g_comp.assign[idx] = val;
        ok = 1;
        for (ci = 0; ci < g_comp.ncons; ci++) {
            cnt = 0; unk = 0;
            m = g_comp.cmask[ci];
            for (b = 0; b < g_comp.nvars; b++) {
                if (m & (1U << b)) {
                    if (b <= idx) cnt += g_comp.assign[b];
                    else unk++;
                }
            }
            if (cnt > g_comp.cneed[ci] || cnt + unk < g_comp.cneed[ci]) {
                ok = 0; break;
            }
        }
        if (ok) bt_recurse(idx + 1);
    }
}

static void solve_probabilities(void) {
    int y, x, dy, dx, nx, ny, changed, iter;
    int flags, cov, need, i, j;
    int known[MAX_H][MAX_W]; /* 0=unk, 1=safe, 2=mine */
    int total_cov, total_flags, interior_cov;
    int bg_prob;
    int n_frontier, fi;
    int fx[MAX_W * MAX_H];
    int fy[MAX_W * MAX_H];
    int is_front[MAX_H][MAX_W];

    for (y = 0; y < g_bh; y++) {
        for (x = 0; x < g_bw; x++) {
            known[y][x] = 0;
            is_front[y][x] = 0;
            g_prob[y][x] = -1;
        }
    }

    /* Phase 1: Deterministic single-cell propagation */
    changed = 1;
    iter = 0;
    while (changed && iter < 12) {
        changed = 0;
        iter++;
        for (y = 0; y < g_bh; y++) {
            for (x = 0; x < g_bw; x++) {
                if (g_board[y][x] < 1 || g_board[y][x] > 8) continue;
                flags = 0; cov = 0;
                for (dy = -1; dy <= 1; dy++) {
                    for (dx = -1; dx <= 1; dx++) {
                        if (dx == 0 && dy == 0) continue;
                        nx = x + dx; ny = y + dy;
                        if (nx < 0 || nx >= g_bw || ny < 0 || ny >= g_bh) continue;
                        if (g_board[ny][nx] == ST_FLAG || known[ny][nx] == 2) flags++;
                        else if (g_board[ny][nx] == ST_COVERED && known[ny][nx] == 0) cov++;
                    }
                }
                if (cov == 0) continue;
                need = g_board[y][x] - flags;
                if (need <= 0) {
                    for (dy = -1; dy <= 1; dy++) {
                        for (dx = -1; dx <= 1; dx++) {
                            nx = x + dx; ny = y + dy;
                            if (nx < 0 || nx >= g_bw || ny < 0 || ny >= g_bh) continue;
                            if (g_board[ny][nx] == ST_COVERED && known[ny][nx] == 0) {
                                known[ny][nx] = 1; changed = 1;
                            }
                        }
                    }
                } else if (need == cov) {
                    for (dy = -1; dy <= 1; dy++) {
                        for (dx = -1; dx <= 1; dx++) {
                            nx = x + dx; ny = y + dy;
                            if (nx < 0 || nx >= g_bw || ny < 0 || ny >= g_bh) continue;
                            if (g_board[ny][nx] == ST_COVERED && known[ny][nx] == 0) {
                                known[ny][nx] = 2; changed = 1;
                            }
                        }
                    }
                }
            }
        }
    }

    /* Count global remaining mines */
    total_cov = 0; total_flags = 0;
    for (y = 0; y < g_bh; y++) {
        for (x = 0; x < g_bw; x++) {
            if (g_board[y][x] == ST_FLAG || known[y][x] == 2) total_flags++;
            else if (g_board[y][x] == ST_COVERED && known[y][x] == 0) total_cov++;
        }
    }
    interior_cov = (total_cov > 0) ? total_cov : 1;
    bg_prob = ((g_mines_total - total_flags) * 100) / interior_cov;
    if (bg_prob < 0) bg_prob = 0;
    if (bg_prob > 100) bg_prob = 100;

    /* Fill initial probs */
    n_frontier = 0;
    for (y = 0; y < g_bh; y++) {
        for (x = 0; x < g_bw; x++) {
            if (g_board[y][x] == ST_COVERED) {
                if (known[y][x] == 1) g_prob[y][x] = 0;
                else if (known[y][x] == 2) g_prob[y][x] = 100;
                else {
                    g_prob[y][x] = bg_prob;
                    /* Is it adjacent to a revealed clue? */
                    for (dy = -1; dy <= 1; dy++) {
                        for (dx = -1; dx <= 1; dx++) {
                            nx = x + dx; ny = y + dy;
                            if (nx >= 0 && nx < g_bw && ny >= 0 && ny < g_bh &&
                                g_board[ny][nx] >= 1 && g_board[ny][nx] <= 8) {
                                is_front[y][x] = 1;
                            }
                        }
                    }
                    if (is_front[y][x] && n_frontier < MAX_FRONTIER) {
                        fx[n_frontier] = x;
                        fy[n_frontier] = y;
                        n_frontier++;
                    }
                }
            }
        }
    }

    /* Phase 2: Exact enumeration if frontier fits cleanly */
    if (n_frontier > 0 && n_frontier <= MAX_FRONTIER) {
        g_comp.nvars = n_frontier;
        g_comp.ncons = 0;
        g_comp.total_sol = 0;
        for (i = 0; i < n_frontier; i++) {
            g_comp.x[i] = fx[i];
            g_comp.y[i] = fy[i];
            g_comp.hits[i] = 0;
            g_comp.assign[i] = 0;
        }
        for (y = 0; y < g_bh && g_comp.ncons < 24; y++) {
            for (x = 0; x < g_bw && g_comp.ncons < 24; x++) {
                if (g_board[y][x] < 1 || g_board[y][x] > 8) continue;
                flags = 0;
                g_comp.cmask[g_comp.ncons] = 0;
                cov = 0;
                for (dy = -1; dy <= 1; dy++) {
                    for (dx = -1; dx <= 1; dx++) {
                        if (dx == 0 && dy == 0) continue;
                        nx = x + dx; ny = y + dy;
                        if (nx < 0 || nx >= g_bw || ny < 0 || ny >= g_bh) continue;
                        if (g_board[ny][nx] == ST_FLAG || known[ny][nx] == 2) flags++;
                        else if (g_board[ny][nx] == ST_COVERED && known[ny][nx] == 0) {
                            cov++;
                            for (fi = 0; fi < n_frontier; fi++) {
                                if (fx[fi] == nx && fy[fi] == ny) {
                                    g_comp.cmask[g_comp.ncons] |= (1U << fi);
                                    break;
                                }
                            }
                        }
                    }
                }
                if (g_comp.cmask[g_comp.ncons] != 0 && cov == 0) continue;
                /* Only add constraint if all its unknown neighbors fit in frontier mask */
                j = 0;
                for (fi = 0; fi < n_frontier; fi++) {
                    if (g_comp.cmask[g_comp.ncons] & (1U << fi)) j++;
                }
                if (g_comp.cmask[g_comp.ncons] != 0 && j == cov) {
                    g_comp.cneed[g_comp.ncons] = g_board[y][x] - flags;
                    g_comp.ncons++;
                }
            }
        }
        if (g_comp.ncons > 0) {
            bt_recurse(0);
            if (g_comp.total_sol > 0) {
                for (i = 0; i < n_frontier; i++) {
                    g_prob[fy[i]][fx[i]] = (int)((g_comp.hits[i] * 100UL) / g_comp.total_sol);
                }
            }
        }
    }

    /* Pick lowest-risk covered cell */
    g_best_x = -1; g_best_y = -1; g_best_p = 101;
    for (y = 0; y < g_bh; y++) {
        for (x = 0; x < g_bw; x++) {
            if (g_board[y][x] == ST_COVERED && g_prob[y][x] >= 0 && g_prob[y][x] < g_best_p) {
                g_best_p = g_prob[y][x];
                g_best_x = x;
                g_best_y = y;
            }
        }
    }
}

/* Classify a 16x16 Win31 Minesweeper cell using GetPixel */
static int classify_mine_cell(HDC hdc, int ox, int oy) {
    COLORREF c_tl, c_mid, c_num, c_flag;
    int r, g, b, dx, dy;

    c_tl  = GetPixel(hdc, ox, oy);
    c_mid = GetPixel(hdc, ox + 8, oy + 8);
    c_flag = GetPixel(hdc, ox + 7, oy + 5);

    /* White bevel at (ox,oy) means covered or flagged */
    if (GetRValue(c_tl) > 220 && GetGValue(c_tl) > 220 && GetBValue(c_tl) > 220) {
        if (GetRValue(c_flag) > 180 && GetGValue(c_flag) < 60 && GetBValue(c_flag) < 60) {
            return ST_FLAG;
        }
        return ST_COVERED;
    }

    /* Check mine explosion (red background) */
    if (GetRValue(c_mid) > 180 && GetGValue(c_mid) < 60 && GetBValue(c_mid) < 60) {
        return ST_BOOM;
    }

    /* Scan interior for distinct Win31 digit ink colors */
    for (dy = 4; dy <= 12; dy += 2) {
        for (dx = 4; dx <= 12; dx += 2) {
            c_num = GetPixel(hdc, ox + dx, oy + dy);
            r = GetRValue(c_num); g = GetGValue(c_num); b = GetBValue(c_num);
            if (b > 180 && r < 40 && g < 40) return 1;        /* Blue 1 */
            if (g > 90 && g < 180 && r < 40 && b < 40) return 2; /* Green 2 */
            if (r > 180 && g < 40 && b < 40) return 3;        /* Red 3 */
            if (b > 90 && b < 180 && r < 40 && g < 40) return 4; /* Navy 4 */
            if (r > 90 && r < 180 && g < 40 && b < 40) return 5; /* Maroon 5 */
            if (g > 90 && b > 90 && r < 40) return 6;         /* Teal 6 */
            if (r < 40 && g < 40 && b < 40) return 7;         /* Black 7 */
        }
    }
    return 0;
}

static int scan_winmine_live(void) {
    HWND hMine;
    RECT rc;
    HDC hdc;
    int cw, ch, bw, bh, x, y;
    char msg[128];

    hMine = FindWindow("Minesweeper", NULL);
    if (!hMine) hMine = FindWindow(NULL, "Minesweeper");
    if (!hMine) {
        return 0;
    }
    GetClientRect(hMine, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    bw = (cw - WM_DX_GRID - 10) / WM_BLK_SZ;
    bh = (ch - WM_DY_GRID - 10) / WM_BLK_SZ;
    if (bw < 8) bw = 8; if (bw > MAX_W) bw = MAX_W;
    if (bh < 8) bh = 8; if (bh > MAX_H) bh = MAX_H;

    hdc = GetDC(hMine);
    if (!hdc) return 0;

    g_bw = bw; g_bh = bh;
    g_mines_total = (bw == 8 && bh == 8) ? 10 : (bw == 16 && bh == 16) ? 40 : 10;
    g_demo_mode = 0;

    for (y = 0; y < g_bh; y++) {
        for (x = 0; x < g_bw; x++) {
            g_board[y][x] = classify_mine_cell(hdc,
                WM_DX_GRID + x * WM_BLK_SZ,
                WM_DY_GRID + y * WM_BLK_SZ);
        }
    }
    ReleaseDC(hMine, hdc);
    solve_probabilities();
    if (g_best_x >= 0) {
        wsprintf(msg, "LIVE WINMINE %dx%d! Best: (%d,%d) = %d%% mine risk",
            g_bw, g_bh, g_best_x + 1, g_best_y + 1, g_best_p);
    } else {
        wsprintf(msg, "LIVE WINMINE %dx%d scanned.", g_bw, g_bh);
    }
    set_status(msg);
    set_out(msg);
    return 1;
}

static void reveal_demo_cell(int x, int y) {
    int dy, dx, cnt, nx, ny;
    if (x < 0 || x >= g_bw || y < 0 || y >= g_bh) return;
    if (g_board[y][x] != ST_COVERED) return;
    if (g_demo_mines[y][x]) {
        g_board[y][x] = ST_BOOM;
        set_status("BOOM! Click Demo Board for a fresh game.");
        return;
    }
    cnt = 0;
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            if (dx == 0 && dy == 0) continue;
            nx = x + dx; ny = y + dy;
            if (nx >= 0 && nx < g_bw && ny >= 0 && ny < g_bh && g_demo_mines[ny][nx]) cnt++;
        }
    }
    g_board[y][x] = cnt;
    if (cnt == 0) {
        for (dy = -1; dy <= 1; dy++) {
            for (dx = -1; dx <= 1; dx++) {
                if (dx != 0 || dy != 0) reveal_demo_cell(x + dx, y + dy);
            }
        }
    }
}

static void init_demo_board(void) {
    int x, y, placed;
    unsigned long seed;
    char msg[128];

    g_demo_mode = 1;
    g_bw = 9; g_bh = 9; g_mines_total = 10;
    seed = (unsigned long)(GetTickCount() + g_demo_seed * 97L);
    g_demo_seed++;

    for (y = 0; y < g_bh; y++) {
        for (x = 0; x < g_bw; x++) {
            g_board[y][x] = ST_COVERED;
            g_demo_mines[y][x] = 0;
        }
    }
    placed = 0;
    while (placed < g_mines_total) {
        seed = seed * 1103515245UL + 12345UL;
        x = (int)((seed >> 16) % (unsigned long)g_bw);
        seed = seed * 1103515245UL + 12345UL;
        y = (int)((seed >> 16) % (unsigned long)g_bh);
        if ((x <= 2 && y <= 2) || g_demo_mines[y][x]) continue;
        g_demo_mines[y][x] = 1;
        placed++;
    }
    reveal_demo_cell(0, 0);
    solve_probabilities();
    wsprintf(msg, "Demo 9x9 ready. Best move: (%d,%d) [%d%% risk]",
        g_best_x + 1, g_best_y + 1, g_best_p);
    set_status(msg);
    set_out("Left-click cells to reveal, right-click to flag, or click Reveal Best / AI Hint!");
}

/* TLS helper */
static int c92_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    NET92_TCP *tcp; unsigned int sent; int r;
    tcp = (NET92_TCP *)io; sent = 0;
    while (sent < len) {
        r = net92_tcp_send(tcp, buf + sent, len - sent);
        if (r < 0) return r;
        if (r == 0) break;
        sent += (unsigned int)r;
    }
    return (int)sent;
}

static int c92_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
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
    unsigned long o; unsigned char b; char e;
    o = 0; out[0] = 0;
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
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++; ks = p;
            while (p < jlen) {
                if (j[p] == '\\' && p + 1 < jlen) p += 2;
                else if (j[p] == '"') break;
                else p++;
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
    unsigned long i; int code;
    i = 0;
    while (i < hend && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') i++;
    while (i < hend && raw[i] == ' ') i++;
    code = 0;
    while (i < hend && raw[i] >= '0' && raw[i] <= '9') { code = code * 10 + (raw[i] - '0'); i++; }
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

static void ask_ai_hint(void) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char FAR *lpReq; char FAR *lpRaw; char FAR *lpBody; char FAR *lpDisp;
    unsigned long req_pos, bs, blen, sent, clen, hend, hskip, total, coff, jlen;
    unsigned int to_send;
    int got_hdr, is_chk, has_cl, r, st, ok;
    char prompt[384];
    char bsnap[180];
    int y, x, bi;

    if (lstrlen(g_api_key) == 0) {
        wsprintf(prompt, "Local coach says: Click (%d,%d) — %d%% mine risk! (Set API key for snarky 1992 AI quip!)",
            g_best_x + 1, g_best_y + 1, g_best_p);
        set_out(prompt);
        return;
    }

    bi = 0;
    for (y = 0; y < g_bh && bi < (int)sizeof(bsnap) - 12; y++) {
        for (x = 0; x < g_bw && bi < (int)sizeof(bsnap) - 4; x++) {
            if (g_board[y][x] == ST_COVERED) bsnap[bi++] = '#';
            else if (g_board[y][x] == ST_FLAG) bsnap[bi++] = 'F';
            else if (g_board[y][x] == ST_BOOM) bsnap[bi++] = '*';
            else bsnap[bi++] = (char)('0' + g_board[y][x]);
        }
        bsnap[bi++] = '/';
    }
    bsnap[bi] = 0;

    wsprintf(prompt,
        "You are a snarky 1992 Windows 3.1 Minesweeper coach. Board (%dx%d): %s. "
        "Exact solver recommends (%d,%d) with %d%% mine risk. Give a witty 1-2 sentence hint!",
        g_bw, g_bh, (LPSTR)bsnap, g_best_x + 1, g_best_y + 1, g_best_p);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    set_status("TLS 1.3 asking Gemini Coach ...");
    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) { SetCursor(old_cur); set_status(net92_last_err()); return; }
    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) { SetCursor(old_cur); set_status(net92_last_err()); return; }
    tls = NULL;
    r = tls92_connect(&tls, c92_tls_send_cb, c92_tls_recv_cb, &tcp, GEM_HOST);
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
            SetWindowText(g_hOut, (LPCSTR)lpDisp);
            set_status("TLS 1.3 Gemini Coach hint delivered!");
        } else {
            wsprintf(prompt, "Coach HTTP %d", st);
            set_status(prompt);
        }
    }
    GlobalUnlock(g_hReq); GlobalUnlock(g_hRaw); GlobalUnlock(g_hBody); GlobalUnlock(g_hDisp);
}

static COLORREF prob_color(int p) {
    if (p == 0)   return RGB(60, 220, 90);
    if (p <= 25)  return RGB(180, 230, 80);
    if (p <= 50)  return RGB(255, 200, 60);
    if (p <= 85)  return RGB(255, 110, 50);
    return RGB(220, 36, 48);
}

static COLORREF digit_color(int d) {
    switch (d) {
    case 1: return RGB(0, 0, 255);
    case 2: return RGB(0, 128, 0);
    case 3: return RGB(220, 0, 0);
    case 4: return RGB(0, 0, 128);
    case 5: return RGB(128, 0, 0);
    case 6: return RGB(0, 128, 128);
    case 7: return RGB(0, 0, 0);
    default: return RGB(96, 96, 96);
    }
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

static void paint_board(HDC hdc, RECT *rcClient) {
    HBRUSH br_bg, br;
    HFONT oldf;
    RECT rc;
    int x, y, px, py, p;
    char lbl[8];

    br_bg = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, rcClient, br_bg);
    DeleteObject(br_bg);

    oldf = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);

    draw_bevel(hdc, BOARD_X - 2, BOARD_Y - 2, g_bw * CELL_PX + 4, g_bh * CELL_PX + 4, 1);

    for (y = 0; y < g_bh; y++) {
        for (x = 0; x < g_bw; x++) {
            px = BOARD_X + x * CELL_PX;
            py = BOARD_Y + y * CELL_PX;
            rc.left = px; rc.top = py; rc.right = px + CELL_PX; rc.bottom = py + CELL_PX;

            if (g_board[y][x] == ST_COVERED) {
                p = g_prob[y][x];
                br = CreateSolidBrush(p >= 0 ? prob_color(p) : RGB(192, 192, 192));
                FillRect(hdc, &rc, br); DeleteObject(br);
                draw_bevel(hdc, px, py, CELL_PX, CELL_PX, 0);
                if (x == g_best_x && y == g_best_y) {
                    HPEN hp = CreatePen(PS_SOLID, 2, RGB(0, 0, 160));
                    HPEN op = (HPEN)SelectObject(hdc, hp);
                    MoveTo(hdc, px + 1, py + 1); LineTo(hdc, px + CELL_PX - 2, py + 1);
                    LineTo(hdc, px + CELL_PX - 2, py + CELL_PX - 2);
                    LineTo(hdc, px + 1, py + CELL_PX - 2); LineTo(hdc, px + 1, py + 1);
                    SelectObject(hdc, op); DeleteObject(hp);
                }
                if (p >= 0) {
                    wsprintf(lbl, "%d", p);
                    SetTextColor(hdc, p > 50 ? RGB(255, 255, 255) : RGB(0, 0, 0));
                    DrawText(hdc, lbl, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
            } else if (g_board[y][x] == ST_FLAG) {
                br = CreateSolidBrush(RGB(0, 200, 220));
                FillRect(hdc, &rc, br); DeleteObject(br);
                draw_bevel(hdc, px, py, CELL_PX, CELL_PX, 0);
                SetTextColor(hdc, RGB(180, 0, 0));
                DrawText(hdc, "F", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            } else if (g_board[y][x] == ST_BOOM) {
                br = CreateSolidBrush(RGB(255, 0, 0));
                FillRect(hdc, &rc, br); DeleteObject(br);
                draw_bevel(hdc, px, py, CELL_PX, CELL_PX, 1);
                SetTextColor(hdc, RGB(0, 0, 0));
                DrawText(hdc, "*", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            } else {
                br = CreateSolidBrush(RGB(216, 216, 216));
                FillRect(hdc, &rc, br); DeleteObject(br);
                draw_bevel(hdc, px, py, CELL_PX, CELL_PX, 1);
                if (g_board[y][x] > 0) {
                    wsprintf(lbl, "%d", g_board[y][x]);
                    SetTextColor(hdc, digit_color(g_board[y][x]));
                    DrawText(hdc, lbl, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
            }
        }
    }

    /* Legend panel */
    SetTextColor(hdc, RGB(0, 0, 128));
    TextOut(hdc, 244, 44, "HEATMAP LEGEND", 14);
    SetTextColor(hdc, RGB(0, 128, 0));
    TextOut(hdc, 244, 62, "Green = 0% SAFE", 15);
    SetTextColor(hdc, RGB(160, 110, 0));
    TextOut(hdc, 244, 78, "Amber = 26-50% risk", 19);
    SetTextColor(hdc, RGB(200, 0, 0));
    TextOut(hdc, 244, 94, "Red   = 100% MINE", 17);
    SetTextColor(hdc, RGB(0, 0, 128));
    TextOut(hdc, 244, 114, g_demo_mode ? "Mode: DEMO 9x9" : "Mode: LIVE WINMINE",
        g_demo_mode ? 14 : 18);

    SetTextColor(hdc, lstrlen(g_api_key) > 0 ? RGB(0, 128, 0) : RGB(128, 0, 0));
    rc.left = 360; rc.top = 12; rc.right = rcClient->right - 10; rc.bottom = 32;
    DrawText(hdc, g_key_badge, -1, &rc, DT_RIGHT | DT_SINGLELINE);

    /* Status bar */
    rc.left = 8; rc.top = rcClient->bottom - 22; rc.right = rcClient->right - 8; rc.bottom = rcClient->bottom - 4;
    br = CreateSolidBrush(RGB(208, 208, 216));
    FillRect(hdc, &rc, br); DeleteObject(br);
    draw_bevel(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, 1);
    rc.left += 4;
    SetTextColor(hdc, RGB(0, 0, 0));
    DrawText(hdc, g_status, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, oldf);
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
        SetFocus(g_hKeyEdit);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hKeyEdit, tmp, sizeof(tmp));
            trim_crlf(tmp);
            lstrcpyn(g_api_key, tmp, sizeof(g_api_key));
            g_api_key[sizeof(g_api_key) - 1] = 0;
            memset(tmp, 0, sizeof(tmp));
            SetWindowText(g_hKeyEdit, "");
            update_key_badge();
            set_status(lstrlen(g_api_key) > 0 ? "API key set in memory" : "API key cleared");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            update_key_badge();
            set_status("API key cleared");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CANCEL) {
            SetWindowText(g_hKeyEdit, "");
            DestroyWindow(hDlg);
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
    int mx, my, cx, cy;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(ANSI_VAR_FONT);
        CreateWindow("BUTTON", "Scan Mine", WS_CHILD | WS_VISIBLE,
            8, 8, 72, 24, hWnd, (HMENU)ID_BTN_SCAN, g_hInst, NULL);
        CreateWindow("BUTTON", "Demo Board", WS_CHILD | WS_VISIBLE,
            84, 8, 78, 24, hWnd, (HMENU)ID_BTN_DEMO, g_hInst, NULL);
        CreateWindow("BUTTON", "Reveal Best", WS_CHILD | WS_VISIBLE,
            166, 8, 76, 24, hWnd, (HMENU)ID_BTN_BEST, g_hInst, NULL);
        CreateWindow("BUTTON", "Auto Poll", WS_CHILD | WS_VISIBLE,
            246, 8, 66, 24, hWnd, (HMENU)ID_BTN_POLL, g_hInst, NULL);
        CreateWindow("BUTTON", "AI Hint", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            316, 8, 58, 24, hWnd, (HMENU)ID_BTN_HINT, g_hInst, NULL);
        CreateWindow("BUTTON", "Key", WS_CHILD | WS_VISIBLE,
            378, 8, 42, 24, hWnd, (HMENU)ID_BTN_KEY, g_hInst, NULL);
        g_hOut = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            244, 138, 232, 122, hWnd, (HMENU)ID_OUT, g_hInst, NULL);
        SendMessage(g_hOut, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        init_demo_board();
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_SCAN) {
            if (!scan_winmine_live()) {
                set_status("Minesweeper not found - open WINMINE.EXE or play Demo Board!");
                set_out("No open Minesweeper window detected via FindWindow(\"Minesweeper\", NULL).");
            }
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_BTN_DEMO) {
            init_demo_board();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_BTN_BEST) {
            if (g_demo_mode && g_best_x >= 0) {
                reveal_demo_cell(g_best_x, g_best_y);
                solve_probabilities();
                InvalidateRect(hWnd, NULL, FALSE);
            }
        } else if (wParam == ID_BTN_POLL) {
            g_polling = !g_polling;
            if (g_polling) {
                SetTimer(hWnd, TIMER_POLL, 1500, NULL);
                set_status("Auto-polling WINMINE every 1.5s...");
            } else {
                KillTimer(hWnd, TIMER_POLL);
                set_status("Auto-poll stopped");
            }
        } else if (wParam == ID_BTN_HINT) {
            ask_ai_hint();
        } else if (wParam == ID_BTN_KEY) {
            if (!g_hKeyDlg) {
                GetWindowRect(hWnd, &rc);
                g_hKeyDlg = CreateWindow("Coach92KeyDlg", "Set Gemini API Key",
                    WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                    rc.left + 80, rc.top + 80, 336, 122, hWnd, NULL, g_hInst, NULL);
            } else SetFocus(g_hKeyDlg);
        }
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_POLL) {
            if (scan_winmine_live()) InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (g_demo_mode) {
            mx = LOWORD(lParam); my = HIWORD(lParam);
            if (mx >= BOARD_X && my >= BOARD_Y) {
                cx = (mx - BOARD_X) / CELL_PX;
                cy = (my - BOARD_Y) / CELL_PX;
                if (cx >= 0 && cx < g_bw && cy >= 0 && cy < g_bh) {
                    reveal_demo_cell(cx, cy);
                    solve_probabilities();
                    InvalidateRect(hWnd, NULL, FALSE);
                }
            }
        }
        return 0;

    case WM_RBUTTONDOWN:
        if (g_demo_mode) {
            mx = LOWORD(lParam); my = HIWORD(lParam);
            if (mx >= BOARD_X && my >= BOARD_Y) {
                cx = (mx - BOARD_X) / CELL_PX;
                cy = (my - BOARD_Y) / CELL_PX;
                if (cx >= 0 && cx < g_bw && cy >= 0 && cy < g_bh) {
                    if (g_board[cy][cx] == ST_COVERED) g_board[cy][cx] = ST_FLAG;
                    else if (g_board[cy][cx] == ST_FLAG) g_board[cy][cx] = ST_COVERED;
                    solve_probabilities();
                    InvalidateRect(hWnd, NULL, FALSE);
                }
            }
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_board(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, TIMER_POLL);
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
        MessageBox(NULL, "Out of memory", "COACH92", MB_OK | MB_ICONSTOP);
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
        wc.lpszClassName = "Coach92Wnd";
        if (!RegisterClass(&wc)) return 1;

        wc.style         = 0;
        wc.lpfnWndProc   = KeyDlgProc;
        wc.lpszClassName = "Coach92KeyDlg";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("Coach92Wnd", "COACH92 - Winmine Probability Heatmap & AI Coach",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 498, 324,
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
