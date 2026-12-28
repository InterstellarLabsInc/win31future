/*
 * FARM92.EXE - Distributed 64x64 Tile Render Farm (RAY / FRACT)
 *              with RLE8 Packer, Ring-0 PORTMON.386 Telemetry & TLS Coordinator
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "net92.h"
#include "tls92.h"

#define ID_BTN_START   101
#define ID_BTN_RESET   102
#define ID_BTN_MODE    103
#define ID_BTN_BOOST   104
#define ID_BTN_SYNC    105
#define ID_EDIT_URL    106
#define IDT_TICK       1

#define PORTMON_ID     0x7A1A
#define PORTMON_SIG    0x504D3130UL

#define TILE_SIZE      64
#define TILE_PIXELS    4096
#define GRID_COLS      8
#define GRID_ROWS      5
#define TOTAL_TILES    (GRID_COLS * GRID_ROWS)
#define CANVAS_W       (GRID_COLS * TILE_SIZE)
#define CANVAS_H       (GRID_ROWS * TILE_SIZE)
#define CANVAS_BYTES   ((unsigned long)CANVAS_W * (unsigned long)CANVAS_H)

#define NUM_WORKERS    4

#define MODE_RAY       0
#define MODE_FRACT     1

#define TS_QUEUE       0
#define TS_WORK        1
#define TS_DONE        2

extern int FAR PASCAL CallPmApi(DWORD FAR *pEntry, WORD wFunc, DWORD FAR *pOut4);

typedef struct tagWORKER {
    int  tile_idx;
    int  row_y;
    int  done_count;
    int  rle_last_bytes;
    long total_raw;
    long total_rle;
} WORKER;

typedef struct tagPORTMONSTAT {
    BOOL  present;
    DWORD hook_mask;
    DWORD cnt[6];
    DWORD total;
    DWORD api_calls;
} PORTMONSTAT;

typedef struct tagDIB256 {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[256];
} DIB256;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hBtnStart;
static HWND      g_hBtnMode;
static HWND      g_hBtnBoost;
static HWND      g_hEditUrl;
static HFONT     g_hFontUI;

static HGLOBAL   g_hCanvas;
static HGLOBAL   g_hTileRaw;
static HGLOBAL   g_hTileRle;
static HGLOBAL   g_hTileChk;
static DIB256    g_dib;

static unsigned char g_tile_state[TOTAL_TILES];
static unsigned char g_tile_worker[TOTAL_TILES];
static unsigned int  g_tile_rle_sz[TOTAL_TILES];
static WORKER        g_wrk[NUM_WORKERS];
static PORTMONSTAT   g_pm;
static DWORD         g_pm_entry = 0;
static int           g_pm_checked = 0;
static DWORD         g_wf = 0;

static int           g_running = 1;
static int           g_mode = MODE_RAY;
static int           g_boost = 0;
static int           g_frame_num = 1;
static int           g_tiles_done = 0;
static int           g_next_tile = 0;
static int           g_rle_errors = 0;
static unsigned long g_sum_raw = 0;
static unsigned long g_sum_rle = 0;
static unsigned long g_start_tick = 0;
static unsigned long g_last_pm_tick = 0;
static int           g_tick_div = 0;

static char          g_url[96];
static char          g_status[112];
static char          g_tls_msg[80];
static char          g_io_buf[512];

static COLORREF g_wcol[NUM_WORKERS] = {
    RGB(255, 80, 80),
    RGB(80, 255, 120),
    RGB(80, 180, 255),
    RGB(255, 220, 60)
};

/* Fixed-point integer sqrt for raytracer */
static unsigned long isqrt32(unsigned long v)
{
    unsigned long bit;
    unsigned long res;

    res = 0;
    bit = 1UL << 30;
    while (bit > v) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static DWORD get_vxd_pm_api(WORD wDevId)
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

static void poll_portmon(void)
{
    DWORD out[4];

    g_wf = GetWinFlags();
    if (!g_pm_checked) {
        g_pm_checked = 1;
        if (g_wf & WF_ENHANCED) {
            g_pm_entry = get_vxd_pm_api(PORTMON_ID);
        } else {
            g_pm_entry = 0;
        }
    }

    g_pm.present = FALSE;
    if (g_pm_entry) {
        out[0] = out[1] = out[2] = out[3] = 0;
        CallPmApi((DWORD FAR *)g_pm_entry, 0, (DWORD FAR *)out);
        if (out[0] == PORTMON_SIG) {
            g_pm.present = TRUE;
            g_pm.hook_mask = out[1];
            g_pm.cnt[0] = out[2];
            g_pm.cnt[1] = out[3];

            out[0] = out[1] = out[2] = out[3] = 0;
            CallPmApi((DWORD FAR *)g_pm_entry, 1, (DWORD FAR *)out);
            g_pm.cnt[2] = out[1];
            g_pm.cnt[3] = out[2];
            g_pm.cnt[4] = out[3];

            out[0] = out[1] = out[2] = out[3] = 0;
            CallPmApi((DWORD FAR *)g_pm_entry, 2, (DWORD FAR *)out);
            g_pm.cnt[5] = out[1];
            g_pm.total = out[2];
            g_pm.api_calls = out[3];
        }
    }
}

/* Build 256-color palette: 0..63 cobalt/cyan sky, 64..127 fiery fract,
 * 128..191 metallic sphere shading, 192..255 emerald/gold accents */
static void init_palette(void)
{
    int i;
    int t;

    memset(&g_dib, 0, sizeof(g_dib));
    g_dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    g_dib.bmiHeader.biWidth = CANVAS_W;
    g_dib.bmiHeader.biHeight = -CANVAS_H;
    g_dib.bmiHeader.biPlanes = 1;
    g_dib.bmiHeader.biBitCount = 8;
    g_dib.bmiHeader.biCompression = BI_RGB;
    g_dib.bmiHeader.biSizeImage = CANVAS_BYTES;

    for (i = 0; i < 64; i++) {
        g_dib.bmiColors[i].rgbRed   = (BYTE)(i);
        g_dib.bmiColors[i].rgbGreen = (BYTE)(i * 3);
        g_dib.bmiColors[i].rgbBlue  = (BYTE)(48 + i * 3);
    }
    for (i = 0; i < 64; i++) {
        g_dib.bmiColors[64 + i].rgbRed   = (BYTE)(i * 4);
        g_dib.bmiColors[64 + i].rgbGreen = (BYTE)(i * 2);
        g_dib.bmiColors[64 + i].rgbBlue  = (BYTE)(120 + i * 2);
    }
    for (i = 0; i < 64; i++) {
        t = i * 4;
        g_dib.bmiColors[128 + i].rgbRed   = (BYTE)(t);
        g_dib.bmiColors[128 + i].rgbGreen = (BYTE)(t);
        g_dib.bmiColors[128 + i].rgbBlue  = (BYTE)((t * 7) / 8);
    }
    for (i = 0; i < 64; i++) {
        g_dib.bmiColors[192 + i].rgbRed   = (BYTE)(i * 3);
        g_dib.bmiColors[192 + i].rgbGreen = (BYTE)(64 + i * 3);
        g_dib.bmiColors[192 + i].rgbBlue  = (BYTE)(32 + i);
    }
    g_dib.bmiColors[0].rgbRed = 14;
    g_dib.bmiColors[0].rgbGreen = 18;
    g_dib.bmiColors[0].rgbBlue = 28;
    g_dib.bmiColors[255].rgbRed = 255;
    g_dib.bmiColors[255].rgbGreen = 255;
    g_dib.bmiColors[255].rgbBlue = 255;
}

/* PackBits-style RLE 8bpp encoder:
 *   ctrl 0..127  => literal run of (ctrl + 1) bytes
 *   ctrl 128..255 => repeat next byte (257 - ctrl) times */
static unsigned int rle8_encode(const unsigned char FAR *src,
                                unsigned int len,
                                unsigned char FAR *dst,
                                unsigned int cap)
{
    unsigned int i;
    unsigned int o;
    unsigned int run;
    unsigned int lit;
    unsigned int k;

    i = 0;
    o = 0;
    while (i < len) {
        run = 1;
        while (i + run < len && run < 128 && src[i + run] == src[i]) {
            run++;
        }
        if (run >= 3) {
            if (o + 2 > cap) {
                return 0;
            }
            dst[o++] = (unsigned char)(257U - run);
            dst[o++] = src[i];
            i += run;
        } else {
            lit = 0;
            while (i + lit < len && lit < 128) {
                if (i + lit + 2 < len &&
                    src[i + lit] == src[i + lit + 1] &&
                    src[i + lit] == src[i + lit + 2]) {
                    break;
                }
                lit++;
            }
            if (lit == 0) {
                lit = 1;
            }
            if (o + 1 + lit > cap) {
                return 0;
            }
            dst[o++] = (unsigned char)(lit - 1);
            for (k = 0; k < lit; k++) {
                dst[o++] = src[i + k];
            }
            i += lit;
        }
    }
    return o;
}

static unsigned int rle8_decode(const unsigned char FAR *src,
                                unsigned int slen,
                                unsigned char FAR *dst,
                                unsigned int dcap)
{
    unsigned int i;
    unsigned int o;
    unsigned int ctrl;
    unsigned int cnt;
    unsigned int k;
    unsigned char val;

    i = 0;
    o = 0;
    while (i < slen) {
        ctrl = (unsigned int)src[i++];
        if (ctrl < 128) {
            cnt = ctrl + 1;
            if (i + cnt > slen || o + cnt > dcap) {
                return 0;
            }
            for (k = 0; k < cnt; k++) {
                dst[o++] = src[i++];
            }
        } else {
            cnt = 257U - ctrl;
            if (i >= slen || o + cnt > dcap) {
                return 0;
            }
            val = src[i++];
            for (k = 0; k < cnt; k++) {
                dst[o++] = val;
            }
        }
    }
    return o;
}

/* Render one row of a 64x64 tile in RAY (fixed-point sphere + checker) */
static void render_ray_row(int tx, int ty, int ly, unsigned char FAR *row_out)
{
    int lx;
    int px;
    int py;
    long dx;
    long dy;
    long dz;
    long ox;
    long oy;
    long oz;
    long b;
    long c;
    long disc;
    long t;
    long hx;
    long hy;
    long hz;
    long nx;
    long ny;
    long nz;
    long diff;
    long spec;
    long phase;
    long sx0;
    long sy0;
    int check;
    unsigned char col;

    py = ty * TILE_SIZE + ly;
    phase = (long)((g_frame_num - 1) & 7);
    sx0 = -90L + phase * 22L;
    sy0 = -20L + ((phase & 3) - 1) * 14L;

    for (lx = 0; lx < TILE_SIZE; lx++) {
        px = tx * TILE_SIZE + lx;
        /* Ray direction in 8.8-ish integer units */
        dx = (long)(px - (CANVAS_W / 2));
        dy = (long)((CANVAS_H / 2) - py);
        dz = 220L;

        /* Sphere centered at (sx0, sy0, 320), radius 96 */
        ox = -sx0;
        oy = -sy0;
        oz = -320L;

        b = (ox * dx + oy * dy + oz * dz) >> 8;
        c = ((ox * ox + oy * oy + oz * oz) - (96L * 96L)) >> 8;
        disc = b * b - (((dx * dx + dy * dy + dz * dz) >> 8) * c);

        if (disc > 0) {
            t = (-b - (long)isqrt32((unsigned long)disc));
            if (t > 0) {
                hx = (dx * t) >> 9;
                hy = (dy * t) >> 9;
                hz = (dz * t) >> 9;
                nx = hx - sx0;
                ny = hy - sy0;
                nz = hz - 320L;
                /* Light from (140, 180, -140) */
                diff = (nx * 140L + ny * 180L - nz * 140L) >> 10;
                if (diff < 0) {
                    diff = 0;
                }
                if (diff > 58) {
                    diff = 58;
                }
                spec = (diff > 44) ? (diff - 44) : 0;
                col = (unsigned char)(128 + diff + (spec >> 1));
                if (col > 191) {
                    col = 191;
                }
                row_out[lx] = col;
                continue;
            }
        }

        /* Ground checker plane when dy < -8 */
        if (dy < -8) {
            hx = (dx * 160L) / (-dy);
            hz = (dz * 160L) / (-dy) + phase * 32L;
            check = (int)(((hx >> 6) + (hz >> 6)) & 1);
            diff = (-dy) >> 1;
            if (diff > 55) {
                diff = 55;
            }
            if (check) {
                row_out[lx] = (unsigned char)(192 + diff);
            } else {
                row_out[lx] = (unsigned char)(16 + (diff >> 1));
            }
        } else {
            /* Sky gradient */
            diff = (dy + 40L) >> 2;
            if (diff < 0) diff = 0;
            if (diff > 60) diff = 60;
            row_out[lx] = (unsigned char)diff;
        }
    }
}

/* Render one row of a 64x64 tile in FRACT (fixed-point 12-bit Mandelbrot) */
static void render_fract_row(int tx, int ty, int ly, unsigned char FAR *row_out)
{
    int lx;
    int px;
    int py;
    int iter;
    long cr;
    long ci;
    long zr;
    long zi;
    long zr2;
    long zi2;
    long zoom;
    long cx;
    long cy;

    py = ty * TILE_SIZE + ly;
    zoom = 4096L - (long)(((g_frame_num - 1) & 3) * 520L);
    cx = -2400L;
    cy = 0L;
    ci = cy + ((long)(py - CANVAS_H / 2) * zoom) / (CANVAS_H / 2);

    for (lx = 0; lx < TILE_SIZE; lx++) {
        px = tx * TILE_SIZE + lx;
        cr = cx + ((long)(px - CANVAS_W / 2) * zoom) / (CANVAS_W / 2) - 400L;
        zr = 0;
        zi = 0;
        iter = 0;
        while (iter < 48) {
            zr2 = (zr * zr) >> 12;
            zi2 = (zi * zi) >> 12;
            if (zr2 + zi2 > (4L << 12)) {
                break;
            }
            zi = ((zr * zi) >> 11) + ci;
            zr = zr2 - zi2 + cr;
            iter++;
        }
        if (iter == 48) {
            row_out[lx] = 0;
        } else {
            row_out[lx] = (unsigned char)(64 + ((iter * 3) & 63));
        }
    }
}

static void reset_farm(int new_frame)
{
    int i;
    unsigned char FAR *canvas;
    unsigned long k;

    if (new_frame) {
        g_frame_num++;
    } else {
        g_frame_num = 1;
        g_sum_raw = 0;
        g_sum_rle = 0;
        g_rle_errors = 0;
        for (i = 0; i < NUM_WORKERS; i++) {
            g_wrk[i].done_count = 0;
            g_wrk[i].total_raw = 0;
            g_wrk[i].total_rle = 0;
            g_wrk[i].rle_last_bytes = 0;
        }
    }

    for (i = 0; i < TOTAL_TILES; i++) {
        g_tile_state[i] = TS_QUEUE;
        g_tile_worker[i] = 0xFF;
        g_tile_rle_sz[i] = 0;
    }
    for (i = 0; i < NUM_WORKERS; i++) {
        g_wrk[i].tile_idx = -1;
        g_wrk[i].row_y = 0;
    }
    g_tiles_done = 0;
    g_next_tile = 0;
    g_start_tick = GetTickCount();

    if (g_hCanvas) {
        canvas = (unsigned char FAR *)GlobalLock(g_hCanvas);
        if (canvas) {
            for (k = 0; k < CANVAS_BYTES; k++) {
                canvas[k] = 0;
            }
            GlobalUnlock(g_hCanvas);
        }
    }
    wsprintf(g_status, "Frame #%d queued (%d tiles, %s mode)",
             g_frame_num, TOTAL_TILES,
             (LPSTR)(g_mode == MODE_RAY ? "RAY" : "FRACT"));
}

static void farm_step_workers(void)
{
    unsigned char FAR *canvas;
    unsigned char FAR *traw;
    unsigned char FAR *trle;
    unsigned char FAR *tchk;
    int w;
    int idx;
    int tx;
    int ty;
    int rows_per_tick;
    int r;
    int lx;
    int ly;
    unsigned long off;
    unsigned int rle_len;
    unsigned int dec_len;
    int mismatch;

    if (!g_running) {
        return;
    }
    if (g_tiles_done >= TOTAL_TILES) {
        reset_farm(1);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    canvas = (unsigned char FAR *)GlobalLock(g_hCanvas);
    traw   = (unsigned char FAR *)GlobalLock(g_hTileRaw);
    trle   = (unsigned char FAR *)GlobalLock(g_hTileRle);
    tchk   = (unsigned char FAR *)GlobalLock(g_hTileChk);
    if (!canvas || !traw || !trle || !tchk) {
        if (canvas) GlobalUnlock(g_hCanvas);
        if (traw) GlobalUnlock(g_hTileRaw);
        if (trle) GlobalUnlock(g_hTileRle);
        if (tchk) GlobalUnlock(g_hTileChk);
        return;
    }

    rows_per_tick = g_boost ? 16 : 6;
    for (w = 0; w < NUM_WORKERS; w++) {
        if (g_wrk[w].tile_idx < 0) {
            if (g_next_tile < TOTAL_TILES) {
                idx = g_next_tile++;
                g_tile_state[idx] = TS_WORK;
                g_tile_worker[idx] = (unsigned char)w;
                g_wrk[w].tile_idx = idx;
                g_wrk[w].row_y = 0;
            } else {
                continue;
            }
        }

        idx = g_wrk[w].tile_idx;
        tx = idx % GRID_COLS;
        ty = idx / GRID_COLS;
        for (r = 0; r < rows_per_tick && g_wrk[w].row_y < TILE_SIZE; r++) {
            ly = g_wrk[w].row_y;
            off = (unsigned long)(ty * TILE_SIZE + ly) * (unsigned long)CANVAS_W +
                  (unsigned long)(tx * TILE_SIZE);
            if (g_mode == MODE_RAY) {
                render_ray_row(tx, ty, ly, canvas + off);
            } else {
                render_fract_row(tx, ty, ly, canvas + off);
            }
            g_wrk[w].row_y++;
        }

        if (g_wrk[w].row_y >= TILE_SIZE) {
            /* Copy tile into contiguous 4KB scratch, RLE8 pack & verify */
            for (ly = 0; ly < TILE_SIZE; ly++) {
                off = (unsigned long)(ty * TILE_SIZE + ly) * (unsigned long)CANVAS_W +
                      (unsigned long)(tx * TILE_SIZE);
                for (lx = 0; lx < TILE_SIZE; lx++) {
                    traw[ly * TILE_SIZE + lx] = canvas[off + lx];
                }
            }
            rle_len = rle8_encode(traw, TILE_PIXELS, trle, TILE_PIXELS + 512);
            mismatch = 0;
            if (rle_len > 0) {
                dec_len = rle8_decode(trle, rle_len, tchk, TILE_PIXELS);
                if (dec_len != TILE_PIXELS) {
                    mismatch = 1;
                } else {
                    for (off = 0; off < TILE_PIXELS; off++) {
                        if (tchk[off] != traw[off]) {
                            mismatch = 1;
                            break;
                        }
                    }
                }
            } else {
                mismatch = 1;
            }
            if (mismatch) {
                g_rle_errors++;
            }

            g_tile_state[idx] = TS_DONE;
            g_tile_rle_sz[idx] = rle_len;
            g_wrk[w].done_count++;
            g_wrk[w].rle_last_bytes = (int)rle_len;
            g_wrk[w].total_raw += TILE_PIXELS;
            g_wrk[w].total_rle += (long)rle_len;
            g_sum_raw += TILE_PIXELS;
            g_sum_rle += (unsigned long)rle_len;
            g_wrk[w].tile_idx = -1;
            g_wrk[w].row_y = 0;
            g_tiles_done++;
        }
    }

    GlobalUnlock(g_hCanvas);
    GlobalUnlock(g_hTileRaw);
    GlobalUnlock(g_hTileRle);
    GlobalUnlock(g_hTileChk);
}

static int parse_https_url(const char *url, char *host, int hcap,
                           unsigned int *port, char *path, int pcap)
{
    const char *p;
    int i;
    unsigned int pv;

    *port = 443;
    p = url;
    if (strncmp(p, "https://", 8) == 0) {
        p += 8;
    } else if (strncmp(p, "http://", 7) == 0) {
        p += 7;
        *port = 80;
    }
    i = 0;
    while (*p && *p != ':' && *p != '/' && i < hcap - 1) {
        host[i++] = *p++;
    }
    host[i] = '\0';
    if (*p == ':') {
        p++;
        pv = 0;
        while (*p >= '0' && *p <= '9') {
            pv = pv * 10 + (unsigned int)(*p - '0');
            p++;
        }
        if (pv > 0) {
            *port = pv;
        }
    }
    i = 0;
    if (*p == '/') {
        while (*p && i < pcap - 1) {
            path[i++] = *p++;
        }
    } else {
        path[i++] = '/';
    }
    path[i] = '\0';
    return (host[0] != '\0') ? 1 : 0;
}

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void sync_tls_coordinator(void)
{
    char host[64];
    char path[64];
    char body[160];
    unsigned int port;
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    int r;
    int blen;
    int ratio_pct;
    char code[16];
    HCURSOR old_cur;

    GetWindowText(g_hEditUrl, g_url, sizeof(g_url));
    if (!parse_https_url(g_url, host, sizeof(host), &port, path, sizeof(path))) {
        lstrcpy(g_tls_msg, "TLS: invalid URL (standalone sim active)");
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    lstrcpy(g_tls_msg, "TLS: resolving coordinator...");
    InvalidateRect(g_hWnd, NULL, FALSE);
    UpdateWindow(g_hWnd);

    if (net92_init() != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_tls_msg, "TLS: %s (sim mode)", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    r = net92_dns(host, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_tls_msg, "TLS: DNS failed for %s (sim mode)", (LPSTR)host);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    if (net92_tcp_connect(&tcp, ip, port, 6000) != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(g_tls_msg, "TLS: connect %s:%u failed (sim)", (LPSTR)host, port);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    tls = NULL;
    r = tls92_connect(&tls, tls_send_cb, tls_recv_cb, &tcp, host);
    if (r != TLS92_OK) {
        wsprintf(g_tls_msg, "TLS HS fail: %s", (LPSTR)tls92_global_err());
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }

    ratio_pct = 0;
    if (g_sum_raw > 0) {
        ratio_pct = (int)((g_sum_rle * 100UL) / g_sum_raw);
    }
    sprintf(body,
            "{\"app\":\"farm92\",\"mode\":\"%s\",\"frame\":%d,\"done\":%d,\"rle_pct\":%d,\"pm_hits\":%lu}",
            g_mode == MODE_RAY ? "RAY" : "FRACT",
            g_frame_num, g_tiles_done, ratio_pct, g_pm.total);
    blen = (int)strlen(body);
    sprintf(g_io_buf,
            "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
            "Content-Length: %d\r\nConnection: close\r\n\r\n%s",
            path, host, blen, body);

    r = tls92_send(tls, (const unsigned char *)g_io_buf, (unsigned int)strlen(g_io_buf));
    if (r >= 0) {
        r = tls92_recv(tls, (unsigned char *)g_io_buf, sizeof(g_io_buf) - 1, 5000);
        if (r > 0) {
            g_io_buf[r] = '\0';
            if (strncmp(g_io_buf, "HTTP/", 5) == 0) {
                lstrcpyn(code, g_io_buf + 9, 12);
                code[12] = '\0';
                wsprintf(g_tls_msg, "TLS OK %s:%u -> HTTP %s", (LPSTR)host, port, (LPSTR)code);
            } else {
                wsprintf(g_tls_msg, "TLS OK %s:%u (%d B rx)", (LPSTR)host, port, r);
            }
        } else {
            wsprintf(g_tls_msg, "TLS sent (%s:%u), no reply", (LPSTR)host, port);
        }
    } else {
        wsprintf(g_tls_msg, "TLS send err: %s", (LPSTR)tls92_last_err(tls));
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void draw_bevel(HDC hdc, int l, int t, int r, int b, int sunken)
{
    HPEN p1;
    HPEN p2;
    HPEN oldp;

    p1 = CreatePen(PS_SOLID, 1, sunken ? RGB(128, 128, 128) : RGB(255, 255, 255));
    p2 = CreatePen(PS_SOLID, 1, sunken ? RGB(255, 255, 255) : RGB(128, 128, 128));
    oldp = SelectObject(hdc, p1);
    MoveTo(hdc, l, b - 1);
    LineTo(hdc, l, t);
    LineTo(hdc, r - 1, t);
    SelectObject(hdc, p2);
    MoveTo(hdc, r - 1, t);
    LineTo(hdc, r - 1, b - 1);
    LineTo(hdc, l, b - 1);
    SelectObject(hdc, oldp);
    DeleteObject(p1);
    DeleteObject(p2);
}

static void paint_ui(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    HFONT oldf;
    HBRUSH hDark;
    HBRUSH hHdr;
    HPEN hPen;
    HPEN oldp;
    HBRUSH oldb;
    unsigned char FAR *canvas;
    char buf[128];
    int i;
    int tx;
    int ty;
    int cx;
    int cy;
    int y;
    int ratio_pct;
    int wr;
    unsigned long elapsed_ms;
    static char *pm_names[6] = { "3C8 VGA Idx", "3C9 VGA Dat", "388 OPL Adr", "389 OPL Dat", "040 PIT Ch0", "060 KBD Dat" };

    hdc = BeginPaint(hWnd, &ps);
    oldf = SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);

    /* Top header banner */
    hHdr = CreateSolidBrush(RGB(0, 32, 96));
    rc.left = 8; rc.top = 6; rc.right = 768; rc.bottom = 32;
    FillRect(hdc, &rc, hHdr);
    DeleteObject(hHdr);
    draw_bevel(hdc, 8, 6, 768, 32, 0);
    SetTextColor(hdc, RGB(255, 255, 255));
    elapsed_ms = GetTickCount() - g_start_tick;
    if (elapsed_ms < 1) elapsed_ms = 1;
    ratio_pct = g_sum_raw ? (int)((g_sum_rle * 100UL) / g_sum_raw) : 0;
    sprintf(buf, "FARM92  |  64x64 Tile Render Farm (%s)  |  Frame #%d  %d/%d tiles  |  RLE8: %d%% (err=%d)  |  %lu.%lus",
            g_mode == MODE_RAY ? "RAY" : "FRACT",
            g_frame_num, g_tiles_done, TOTAL_TILES, ratio_pct, g_rle_errors,
            elapsed_ms / 1000UL, (elapsed_ms % 1000UL) / 100UL);
    TextOut(hdc, 16, 12, buf, lstrlen(buf));

    /* Live 512x320 render farm canvas */
    cx = 10;
    cy = 68;
    draw_bevel(hdc, cx - 2, cy - 2, cx + CANVAS_W + 2, cy + CANVAS_H + 2, 1);
    canvas = (unsigned char FAR *)GlobalLock(g_hCanvas);
    if (canvas) {
        SetDIBitsToDevice(hdc, cx, cy, CANVAS_W, CANVAS_H,
                          0, 0, 0, CANVAS_H, canvas,
                          (BITMAPINFO FAR *)&g_dib, DIB_RGB_COLORS);
        GlobalUnlock(g_hCanvas);
    }

    /* Draw subtle grid & active worker tile borders */
    oldb = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    for (i = 0; i < TOTAL_TILES; i++) {
        if (g_tile_state[i] == TS_WORK) {
            tx = cx + (i % GRID_COLS) * TILE_SIZE;
            ty = cy + (i / GRID_COLS) * TILE_SIZE;
            hPen = CreatePen(PS_SOLID, 2, g_wcol[g_tile_worker[i] & 3]);
            oldp = SelectObject(hdc, hPen);
            Rectangle(hdc, tx + 1, ty + 1, tx + TILE_SIZE - 1, ty + TILE_SIZE - 1);
            SelectObject(hdc, oldp);
            DeleteObject(hPen);
        }
    }
    SelectObject(hdc, oldb);

    /* Right panel: Workers + RLE8 + Ring-0 PORTMON.386 */
    hDark = CreateSolidBrush(RGB(18, 26, 36));
    rc.left = 532; rc.top = 66; rc.right = 768; rc.bottom = 222;
    FillRect(hdc, &rc, hDark);
    draw_bevel(hdc, 532, 66, 768, 222, 1);

    SetTextColor(hdc, RGB(0, 255, 192));
    lstrcpy(buf, "WORKERS (STANDALONE SIM)");
    TextOut(hdc, 540, 74, buf, lstrlen(buf));

    y = 94;
    for (i = 0; i < NUM_WORKERS; i++) {
        wr = g_wrk[i].total_raw ? (int)((g_wrk[i].total_rle * 100L) / g_wrk[i].total_raw) : 0;
        SetTextColor(hdc, g_wcol[i]);
        if (g_wrk[i].tile_idx >= 0) {
            sprintf(buf, "W%d: tile #%02d y=%02d  done=%d (%d%%)",
                    i, g_wrk[i].tile_idx, g_wrk[i].row_y, g_wrk[i].done_count, wr);
        } else {
            sprintf(buf, "W%d: IDLE          done=%d (%d%%)",
                    i, g_wrk[i].done_count, wr);
        }
        TextOut(hdc, 540, y, buf, lstrlen(buf));
        y += 18;
    }

    SetTextColor(hdc, RGB(210, 225, 240));
    sprintf(buf, "Raw: %lu B", g_sum_raw);
    TextOut(hdc, 540, 174, buf, lstrlen(buf));
    sprintf(buf, "RLE: %lu B (%d%%)", g_sum_rle, ratio_pct);
    TextOut(hdc, 540, 190, buf, lstrlen(buf));
    sprintf(buf, "FreeMem: %lu KB  Tasks: %u", GetFreeSpace(0) / 1024UL, GetNumTasks());
    TextOut(hdc, 540, 204, buf, lstrlen(buf));

    /* PORTMON.386 panel */
    rc.left = 532; rc.top = 230; rc.right = 768; rc.bottom = 390;
    FillRect(hdc, &rc, hDark);
    draw_bevel(hdc, 532, 230, 768, 390, 1);

    if (g_pm.present) {
        SetTextColor(hdc, RGB(120, 255, 140));
        sprintf(buf, "PORTMON.386 ONLINE  Hits=%lu", g_pm.total);
    } else if (g_wf & WF_ENHANCED) {
        SetTextColor(hdc, RGB(255, 200, 90));
        lstrcpy(buf, "PORTMON.386 (7A1Ah) NOT LOADED");
    } else {
        SetTextColor(hdc, RGB(255, 160, 120));
        lstrcpy(buf, "PORTMON: NEEDS 386 ENH (WIN /3)");
    }
    TextOut(hdc, 540, 238, buf, lstrlen(buf));

    y = 258;
    SetTextColor(hdc, RGB(180, 210, 230));
    for (i = 0; i < 6; i++) {
        sprintf(buf, "%s : %8lu", pm_names[i], g_pm.present ? g_pm.cnt[i] : 0UL);
        TextOut(hdc, 540, y, buf, lstrlen(buf));
        y += 17;
    }
    SetTextColor(hdc, RGB(0, 220, 255));
    sprintf(buf, "API Calls: %lu  Mask: 0x%02lX",
            g_pm.present ? g_pm.api_calls : 0UL,
            g_pm.present ? g_pm.hook_mask : 0UL);
    TextOut(hdc, 540, 364, buf, lstrlen(buf));
    DeleteObject(hDark);

    /* Status footer */
    draw_bevel(hdc, 8, 398, 768, 424, 1);
    SetTextColor(hdc, RGB(0, 0, 80));
    wsprintf(buf, "%s  |  %s", (LPSTR)g_status, (LPSTR)g_tls_msg);
    TextOut(hdc, 14, 405, buf, lstrlen(buf));

    SelectObject(hdc, oldf);
    EndPaint(hWnd, &ps);
}

LRESULT CALLBACK _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(ANSI_FIXED_FONT);

        g_hBtnStart = CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   10, 38, 62, 22, hWnd, (HMENU)ID_BTN_START, g_hInst, NULL);
        CreateWindow("BUTTON", "Reset", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     76, 38, 56, 22, hWnd, (HMENU)ID_BTN_RESET, g_hInst, NULL);
        g_hBtnMode = CreateWindow("BUTTON", "Mode: RAY", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  136, 38, 86, 22, hWnd, (HMENU)ID_BTN_MODE, g_hInst, NULL);
        g_hBtnBoost = CreateWindow("BUTTON", "Boost: OFF", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   226, 38, 82, 22, hWnd, (HMENU)ID_BTN_BOOST, g_hInst, NULL);
        g_hEditUrl = CreateWindow("EDIT", g_url,
                                  WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                  316, 38, 356, 22, hWnd, (HMENU)ID_EDIT_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Sync TLS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     676, 38, 90, 22, hWnd, (HMENU)ID_BTN_SYNC, g_hInst, NULL);

        g_hCanvas  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, CANVAS_BYTES);
        g_hTileRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, TILE_PIXELS);
        g_hTileRle = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, TILE_PIXELS + 512);
        g_hTileChk = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, TILE_PIXELS);
        init_palette();
        poll_portmon();
        reset_farm(0);
        SetTimer(hWnd, IDT_TICK, 55, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_START:
            g_running = !g_running;
            SetWindowText(g_hBtnStart, g_running ? "Pause" : "Resume");
            break;
        case ID_BTN_RESET:
            reset_farm(0);
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_BTN_MODE:
            g_mode = (g_mode == MODE_RAY) ? MODE_FRACT : MODE_RAY;
            SetWindowText(g_hBtnMode, g_mode == MODE_RAY ? "Mode: RAY" : "Mode: FRACT");
            reset_farm(0);
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        case ID_BTN_BOOST:
            g_boost = !g_boost;
            SetWindowText(g_hBtnBoost, g_boost ? "Boost: ON" : "Boost: OFF");
            break;
        case ID_BTN_SYNC:
            sync_tls_coordinator();
            break;
        }
        return 0;

    case WM_TIMER:
        if (wParam == IDT_TICK) {
            farm_step_workers();
            g_tick_div++;
            if ((GetTickCount() - g_last_pm_tick) >= 400UL || g_tick_div >= 8) {
                g_last_pm_tick = GetTickCount();
                g_tick_div = 0;
                poll_portmon();
            }
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        paint_ui(hWnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_TICK);
        if (g_hCanvas)  GlobalFree(g_hCanvas);
        if (g_hTileRaw) GlobalFree(g_hTileRaw);
        if (g_hTileRle) GlobalFree(g_hTileRle);
        if (g_hTileChk) GlobalFree(g_hTileChk);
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
    lstrcpy(g_url, "https://10.0.2.2:8443/farm");
    lstrcpy(g_tls_msg, "TLS: standalone 4-node sim");
    lstrcpy(g_status, "Initializing FARM92...");

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Farm92Class";
    if (!RegisterClass(&wc)) {
        return 0;
    }

    hWnd = CreateWindow("Farm92Class", "FARM92 - Distributed Tile Render Farm",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                        10, 40, 782, 460, NULL, NULL, hInst, NULL);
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
