/*
 * map92.c - Live Zoomable World Map Viewer for Windows 3.1 (1992)
 *
 * Features:
 *   - Pure ANSI C89 RFC 1950/1951 zlib/DEFLATE inflate (uncompressed, fixed
 *     Huffman, dynamic Huffman, 32 KB far-memory sliding window).
 *   - Pure ANSI C89 streaming PNG decoder (IHDR/PLTE/IDAT/IEND, all 5
 *     scanline filters None/Sub/Up/Avg/Paeth, color types 0/2/3/4/6).
 *   - Fixed 256-color map-optimized palette (6x6x6 cube + 16 gray + 24 OSM).
 *   - Direct TLS 1.3 fetching of https://tile.openstreetmap.org/{z}/{x}/{y}.png
 *     and city geocoding via https://nominatim.openstreetmap.org/search.
 *   - Built-in offline Web Mercator vector world coastline map + city pins.
 *
 * Compiles cleanly under Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp)
 * and macOS clang (-std=c89 -Wall -Wextra -Wpedantic -DMAP92_HOST_TEST).
 */

#ifndef MAP92_HOST_TEST
#include <windows.h>
#include "net92.h"
#include "tls92.h"
#else
#define FAR
#endif
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

/* =========================================================================
 * Fixed 256-color Map Palette (indices 0..255)
 *   0..215 : 6x6x6 RGB cube
 * 216..231 : 16 grayscale levels
 * 232..255 : 24 curated OSM / vector map colors
 * ========================================================================= */

typedef struct {
    unsigned char r;
    unsigned char g;
    unsigned char b;
} MAP_RGB;

static MAP_RGB g_pal[256];
static int     g_pal_ready = 0;

static const MAP_RGB g_osm_accents[24] = {
    {  75, 122, 168 }, /* 232 deep ocean */
    { 170, 211, 223 }, /* 233 OSM water */
    { 140, 190, 214 }, /* 234 shallow water */
    { 242, 239, 233 }, /* 235 OSM land */
    { 205, 235, 176 }, /* 236 OSM park */
    { 173, 209, 158 }, /* 237 OSM forest */
    { 245, 233, 198 }, /* 238 sand/desert */
    { 224, 223, 223 }, /* 239 urban */
    { 232, 146, 162 }, /* 240 motorway */
    { 252, 214, 164 }, /* 241 primary road */
    { 247, 250, 191 }, /* 242 secondary road */
    { 168, 140, 168 }, /* 243 border */
    { 212,  42,  42 }, /* 244 city pin red */
    {  36,  40,  48 }, /* 245 dark ink */
    { 138, 180, 204 }, /* 246 graticule */
    { 216, 234, 200 }, /* 247 light plains */
    { 226, 214, 190 }, /* 248 highland */
    { 248, 250, 252 }, /* 249 polar ice */
    {  52,  94, 138 }, /* 250 deep sea edge */
    { 116, 156,  98 }, /* 251 forest dark */
    { 255, 220,  64 }, /* 252 marker gold */
    {  60,  70,  86 }, /* 253 slate UI */
    { 100, 142, 196 }, /* 254 river blue */
    { 232, 240, 246 }  /* 255 crisp tint */
};

#define PAL_OCEAN_DEEP 232
#define PAL_WATER      233
#define PAL_LAND       235
#define PAL_PARK       236
#define PAL_FOREST     237
#define PAL_PIN        244
#define PAL_INK        245
#define PAL_GRAT       246
#define PAL_ICE        249
#define PAL_GOLD       252

static void map_init_palette(void) {
    int ri;
    int gi;
    int bi;
    int idx;
    int i;
    if (g_pal_ready) {
        return;
    }
    idx = 0;
    for (ri = 0; ri < 6; ri++) {
        for (gi = 0; gi < 6; gi++) {
            for (bi = 0; bi < 6; bi++) {
                g_pal[idx].r = (unsigned char)(ri * 51);
                g_pal[idx].g = (unsigned char)(gi * 51);
                g_pal[idx].b = (unsigned char)(bi * 51);
                idx++;
            }
        }
    }
    for (i = 0; i < 16; i++) {
        g_pal[216 + i].r = (unsigned char)(i * 17);
        g_pal[216 + i].g = (unsigned char)(i * 17);
        g_pal[216 + i].b = (unsigned char)(i * 17);
    }
    for (i = 0; i < 24; i++) {
        g_pal[232 + i] = g_osm_accents[i];
    }
    g_pal_ready = 1;
}

static unsigned char map_nearest_pal(unsigned char r, unsigned char g, unsigned char b) {
    int i;
    int dr;
    int dg;
    int db;
    long d;
    long best_d;
    int best;

    best = 0;
    best_d = 0x7FFFFFFFL;
    for (i = 0; i < 256; i++) {
        dr = (int)r - (int)g_pal[i].r;
        dg = (int)g - (int)g_pal[i].g;
        db = (int)b - (int)g_pal[i].b;
        d = (long)dr * dr * 2L + (long)dg * dg * 4L + (long)db * db;
        if (d < best_d) {
            best_d = d;
            best = i;
            if (d == 0) {
                break;
            }
        }
    }
    return (unsigned char)best;
}

static unsigned char map_fast_cube(unsigned char r, unsigned char g, unsigned char b) {
    int ri;
    int gi;
    int bi;
    ri = ((int)r + 25) / 51;
    gi = ((int)g + 25) / 51;
    bi = ((int)b + 25) / 51;
    if (ri > 5) ri = 5;
    if (gi > 5) gi = 5;
    if (bi > 5) bi = 5;
    return (unsigned char)(ri * 36 + gi * 6 + bi);
}

/* =========================================================================
 * Pure ANSI C89 RFC 1950/1951 zlib/DEFLATE Inflater
 * ========================================================================= */

#define INF_MAXBITS  15
#define INF_MAXLCODES 286
#define INF_MAXDCODES 30
#define INF_MAXCODES (INF_MAXLCODES + INF_MAXDCODES)
#define INF_WINSIZE  32768U
#define INF_WINMASK  32767U

typedef struct {
    short count[INF_MAXBITS + 1];
    short symbol[INF_MAXLCODES];
} INF_HUFF;

typedef int (*INF_EMIT_FN)(void *user, unsigned char b);

typedef struct {
    const unsigned char FAR *in;
    unsigned long            in_len;
    unsigned long            in_pos;
    unsigned long            bitbuf;
    int                      bitcnt;
    unsigned char FAR       *win;
    unsigned int             win_pos;
    unsigned long            out_total;
    INF_EMIT_FN              emit;
    void                    *user;
    INF_HUFF                 lit_huff;
    INF_HUFF                 dist_huff;
    short                    lens[INF_MAXCODES];
    int                      err;
} INF_STATE;

static int inf_build_huff(INF_HUFF *h, const short *lengths, int num) {
    int offs[INF_MAXBITS + 1];
    int len;
    int left;
    int sym;

    for (len = 0; len <= INF_MAXBITS; len++) {
        h->count[len] = 0;
    }
    for (sym = 0; sym < num; sym++) {
        if (lengths[sym] > INF_MAXBITS) {
            return -1;
        }
        h->count[lengths[sym]]++;
    }
    if (h->count[0] == num) {
        return 0;
    }
    left = 1;
    for (len = 1; len <= INF_MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) {
            return -2;
        }
    }
    offs[1] = 0;
    for (len = 1; len < INF_MAXBITS; len++) {
        offs[len + 1] = offs[len] + h->count[len];
    }
    for (sym = 0; sym < num; sym++) {
        if (lengths[sym] != 0) {
            h->symbol[offs[lengths[sym]]++] = (short)sym;
        }
    }
    return left;
}

static unsigned long inf_bits(INF_STATE *s, int need) {
    unsigned long val;
    val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_len) {
            s->err = -10;
            return 0;
        }
        val |= ((unsigned long)s->in[s->in_pos++]) << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return val & ((1UL << need) - 1UL);
}

static int inf_decode(INF_STATE *s, const INF_HUFF *h) {
    int len;
    int code;
    int first;
    int index;
    int count;
    unsigned long bb;
    int bc;

    code = 0;
    first = 0;
    index = 0;
    bb = s->bitbuf;
    bc = s->bitcnt;
    for (len = 1; len <= INF_MAXBITS; len++) {
        if (bc == 0) {
            if (s->in_pos >= s->in_len) {
                s->err = -11;
                return -1;
            }
            bb = (unsigned long)s->in[s->in_pos++];
            bc = 8;
        }
        code |= (int)(bb & 1UL);
        bb >>= 1;
        bc--;
        count = h->count[len];
        if (code - count < first) {
            s->bitbuf = bb;
            s->bitcnt = bc;
            return h->symbol[index + (code - first)];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s->err = -12;
    return -1;
}

static int inf_put_byte(INF_STATE *s, unsigned char b) {
    s->win[s->win_pos] = b;
    s->win_pos = (unsigned int)((s->win_pos + 1U) & INF_WINMASK);
    s->out_total++;
    if (s->emit) {
        if (s->emit(s->user, b) != 0) {
            s->err = -13;
            return -1;
        }
    }
    return 0;
}

static int inf_codes(INF_STATE *s, const INF_HUFF *lcode, const INF_HUFF *dcode) {
    static const unsigned short lbase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const unsigned char lext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const unsigned short dbase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const unsigned char dext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    int sym;
    unsigned int len;
    unsigned int dist;
    unsigned int src;
    unsigned char b;

    for (;;) {
        sym = inf_decode(s, lcode);
        if (sym < 0) {
            return sym;
        }
        if (sym < 256) {
            if (inf_put_byte(s, (unsigned char)sym) != 0) {
                return -13;
            }
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) {
                s->err = -14;
                return -14;
            }
            len = (unsigned int)lbase[sym] + (unsigned int)inf_bits(s, lext[sym]);
            if (s->err) {
                return s->err;
            }
            sym = inf_decode(s, dcode);
            if (sym < 0 || sym >= 30) {
                s->err = -15;
                return -15;
            }
            dist = (unsigned int)dbase[sym] + (unsigned int)inf_bits(s, dext[sym]);
            if (s->err) {
                return s->err;
            }
            if (dist == 0 || dist > INF_WINSIZE || (unsigned long)dist > s->out_total) {
                s->err = -16;
                return -16;
            }
            while (len > 0) {
                src = (unsigned int)((s->win_pos - dist) & INF_WINMASK);
                b = s->win[src];
                if (inf_put_byte(s, b) != 0) {
                    return -13;
                }
                len--;
            }
        }
    }
}

static int inf_stored(INF_STATE *s) {
    unsigned int len;
    unsigned int nlen;
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->in_pos + 4 > s->in_len) {
        s->err = -20;
        return -20;
    }
    len = (unsigned int)s->in[s->in_pos] | ((unsigned int)s->in[s->in_pos + 1] << 8);
    nlen = (unsigned int)s->in[s->in_pos + 2] | ((unsigned int)s->in[s->in_pos + 3] << 8);
    s->in_pos += 4;
    if ((len ^ nlen) != 0xFFFFU) {
        s->err = -21;
        return -21;
    }
    if (s->in_pos + len > s->in_len) {
        s->err = -22;
        return -22;
    }
    while (len > 0) {
        if (inf_put_byte(s, s->in[s->in_pos++]) != 0) {
            return -13;
        }
        len--;
    }
    return 0;
}

static int inf_fixed(INF_STATE *s) {
    int sym;
    for (sym = 0; sym <= 143; sym++) s->lens[sym] = 8;
    for (; sym <= 255; sym++) s->lens[sym] = 9;
    for (; sym <= 279; sym++) s->lens[sym] = 7;
    for (; sym <= 287; sym++) s->lens[sym] = 8;
    if (inf_build_huff(&s->lit_huff, s->lens, 288) < 0) {
        return -30;
    }
    for (sym = 0; sym < 30; sym++) s->lens[sym] = 5;
    if (inf_build_huff(&s->dist_huff, s->lens, 30) < 0) {
        return -31;
    }
    return inf_codes(s, &s->lit_huff, &s->dist_huff);
}

static int inf_dynamic(INF_STATE *s) {
    static const unsigned char order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    int nlen;
    int ndist;
    int ncode;
    int i;
    int sym;
    int rep;
    short val;

    nlen = (int)inf_bits(s, 5) + 257;
    ndist = (int)inf_bits(s, 5) + 1;
    ncode = (int)inf_bits(s, 4) + 4;
    if (s->err) {
        return s->err;
    }
    if (nlen > INF_MAXLCODES || ndist > INF_MAXDCODES) {
        s->err = -40;
        return -40;
    }
    for (i = 0; i < 19; i++) s->lens[i] = 0;
    for (i = 0; i < ncode; i++) {
        s->lens[order[i]] = (short)inf_bits(s, 3);
    }
    if (s->err) {
        return s->err;
    }
    if (inf_build_huff(&s->lit_huff, s->lens, 19) < 0) {
        s->err = -41;
        return -41;
    }

    i = 0;
    while (i < nlen + ndist) {
        sym = inf_decode(s, &s->lit_huff);
        if (sym < 0) {
            return sym;
        }
        if (sym < 16) {
            s->lens[i++] = (short)sym;
        } else {
            val = 0;
            if (sym == 16) {
                if (i == 0) {
                    s->err = -42;
                    return -42;
                }
                val = s->lens[i - 1];
                rep = 3 + (int)inf_bits(s, 2);
            } else if (sym == 17) {
                rep = 3 + (int)inf_bits(s, 3);
            } else {
                rep = 11 + (int)inf_bits(s, 7);
            }
            if (s->err || i + rep > nlen + ndist) {
                s->err = -43;
                return -43;
            }
            while (rep-- > 0) {
                s->lens[i++] = val;
            }
        }
    }
    if (s->lens[256] == 0) {
        s->err = -44;
        return -44;
    }
    if (inf_build_huff(&s->lit_huff, s->lens, nlen) < 0) {
        s->err = -45;
        return -45;
    }
    if (inf_build_huff(&s->dist_huff, s->lens + nlen, ndist) < 0) {
        s->err = -46;
        return -46;
    }
    return inf_codes(s, &s->lit_huff, &s->dist_huff);
}

static int inf_zlib_stream(INF_STATE *s,
                           const unsigned char FAR *in,
                           unsigned long in_len,
                           unsigned char FAR *win32k,
                           INF_EMIT_FN emit,
                           void *user) {
    unsigned int cmf;
    unsigned int flg;
    int last;
    int type;
    int r;

    memset(s, 0, sizeof(*s));
    s->in = in;
    s->in_len = in_len;
    s->win = win32k;
    s->emit = emit;
    s->user = user;

    if (in_len < 6) {
        return -1;
    }
    cmf = in[0];
    flg = in[1];
    if ((cmf & 0x0FU) != 8U || (cmf >> 4) > 7U) {
        return -2;
    }
    if ((((cmf << 8) | flg) % 31U) != 0U) {
        return -3;
    }
    s->in_pos = 2;
    if (flg & 0x20U) {
        if (in_len < 10) {
            return -4;
        }
        s->in_pos = 6;
    }

    do {
        last = (int)inf_bits(s, 1);
        type = (int)inf_bits(s, 2);
        if (s->err) {
            return s->err;
        }
        if (type == 0) {
            r = inf_stored(s);
        } else if (type == 1) {
            r = inf_fixed(s);
        } else if (type == 2) {
            r = inf_dynamic(s);
        } else {
            return -5;
        }
        if (r != 0) {
            return r;
        }
    } while (!last);

    return 0;
}

/* =========================================================================
 * Streaming Pure-C89 PNG Decoder -> Fixed 256-Color Map Palette
 * ========================================================================= */

typedef struct {
    unsigned int width;
    unsigned int height;
    unsigned char bit_depth;
    unsigned char color_type;
    unsigned char bpp;
    unsigned int row_bytes;
    unsigned int row_idx;
    unsigned int col_pos;
    unsigned char cur_filter;
    unsigned char filter_hist[5];
    unsigned char plte_idx[256];
    int plte_len;
    unsigned char row_cur[1028];
    unsigned char row_prev[1028];
    unsigned char FAR *out_top; /* rows 0..127 (up to 256x128 = 32768 B) */
    unsigned char FAR *out_bot; /* rows 128..255 */
    unsigned int out_w;
    unsigned int out_h;
} PNG_CTX;

static int paeth_pred(int a, int b, int c) {
    int p;
    int pa;
    int pb;
    int pc;
    p = a + b - c;
    pa = p - a; if (pa < 0) pa = -pa;
    pb = p - b; if (pb < 0) pb = -pb;
    pc = p - c; if (pc < 0) pc = -pc;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

static void png_put_pixel(PNG_CTX *ctx, unsigned int x, unsigned int y, unsigned char pal_idx) {
    unsigned int ry;
    if (x >= ctx->out_w || y >= ctx->out_h) {
        return;
    }
    if (y < 128U) {
        if (ctx->out_top) {
#ifdef MAP92_HOST_TEST
            ry = y;
#else
            ry = 127U - y; /* Windows 3.1 requires bottom-up DIB (biHeight > 0) */
#endif
            ctx->out_top[(unsigned long)ry * ctx->out_w + x] = pal_idx;
        }
    } else {
        if (ctx->out_bot) {
#ifdef MAP92_HOST_TEST
            ry = y - 128U;
#else
            ry = 127U - (y - 128U);
#endif
            ctx->out_bot[(unsigned long)ry * ctx->out_w + x] = pal_idx;
        }
    }
}

static void png_flush_row(PNG_CTX *ctx) {
    unsigned int i;
    unsigned int x;
    int a;
    int b;
    int c;
    int v;
    int f;
    unsigned char r;
    unsigned char g;
    unsigned char bl;
    unsigned char pval;
    int shift;

    f = ctx->cur_filter;
    if (f >= 0 && f < 5) {
        ctx->filter_hist[f]++;
    }
    for (i = 0; i < ctx->row_bytes; i++) {
        a = (i >= ctx->bpp) ? (int)ctx->row_cur[i - ctx->bpp] : 0;
        b = (int)ctx->row_prev[i];
        c = (i >= ctx->bpp) ? (int)ctx->row_prev[i - ctx->bpp] : 0;
        v = (int)ctx->row_cur[i];
        if (f == 1) {
            v = (v + a) & 255;
        } else if (f == 2) {
            v = (v + b) & 255;
        } else if (f == 3) {
            v = (v + ((a + b) >> 1)) & 255;
        } else if (f == 4) {
            v = (v + paeth_pred(a, b, c)) & 255;
        }
        ctx->row_cur[i] = (unsigned char)v;
    }

    if (ctx->color_type == 3) {
        for (x = 0; x < ctx->width; x++) {
            if (ctx->bit_depth == 8) {
                pval = ctx->row_cur[x];
            } else if (ctx->bit_depth == 4) {
                shift = (x & 1) ? 0 : 4;
                pval = (unsigned char)((ctx->row_cur[x >> 1] >> shift) & 0x0FU);
            } else if (ctx->bit_depth == 2) {
                shift = 6 - (int)((x & 3) * 2);
                pval = (unsigned char)((ctx->row_cur[x >> 2] >> shift) & 0x03U);
            } else {
                shift = 7 - (int)(x & 7);
                pval = (unsigned char)((ctx->row_cur[x >> 3] >> shift) & 0x01U);
            }
            png_put_pixel(ctx, x, ctx->row_idx, ctx->plte_idx[pval]);
        }
    } else if (ctx->color_type == 2) {
        for (x = 0; x < ctx->width; x++) {
            r = ctx->row_cur[x * 3];
            g = ctx->row_cur[x * 3 + 1];
            bl = ctx->row_cur[x * 3 + 2];
            png_put_pixel(ctx, x, ctx->row_idx, map_fast_cube(r, g, bl));
        }
    } else if (ctx->color_type == 6) {
        for (x = 0; x < ctx->width; x++) {
            r = ctx->row_cur[x * 4];
            g = ctx->row_cur[x * 4 + 1];
            bl = ctx->row_cur[x * 4 + 2];
            png_put_pixel(ctx, x, ctx->row_idx, map_fast_cube(r, g, bl));
        }
    } else if (ctx->color_type == 0) {
        for (x = 0; x < ctx->width; x++) {
            r = ctx->row_cur[x];
            png_put_pixel(ctx, x, ctx->row_idx, (unsigned char)(216 + (r >> 4)));
        }
    } else if (ctx->color_type == 4) {
        for (x = 0; x < ctx->width; x++) {
            r = ctx->row_cur[x * 2];
            png_put_pixel(ctx, x, ctx->row_idx, (unsigned char)(216 + (r >> 4)));
        }
    }

    memcpy(ctx->row_prev, ctx->row_cur, ctx->row_bytes);
    ctx->row_idx++;
}

static int png_emit_byte(void *user, unsigned char b) {
    PNG_CTX *ctx;
    ctx = (PNG_CTX *)user;
    if (ctx->row_idx >= ctx->height) {
        return 0;
    }
    if (ctx->col_pos == 0) {
        if (b > 4) {
            return -1;
        }
        ctx->cur_filter = b;
        ctx->col_pos = 1;
        return 0;
    }
    ctx->row_cur[ctx->col_pos - 1] = b;
    ctx->col_pos++;
    if (ctx->col_pos - 1 >= ctx->row_bytes) {
        png_flush_row(ctx);
        ctx->col_pos = 0;
    }
    return 0;
}

static unsigned long rd_be32(const unsigned char FAR *p) {
    return ((unsigned long)p[0] << 24) |
           ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8)  |
           ((unsigned long)p[3]);
}

static INF_STATE g_inf_state;
static PNG_CTX   g_png_ctx;

static int map_decode_png(const unsigned char FAR *png,
                          unsigned long png_len,
                          unsigned char FAR *idat_scratch,
                          unsigned long idat_cap,
                          unsigned char FAR *win32k,
                          unsigned char FAR *out_top,
                          unsigned char FAR *out_bot,
                          unsigned int out_w,
                          unsigned int out_h,
                          unsigned long *out_inflated,
                          int *out_ct,
                          int *out_bd) {
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    unsigned long pos;
    unsigned long clen;
    unsigned long idat_len;
    unsigned long i;
    int got_ihdr;
    int interlace;
    int ch_count;
    int rc;
    char ct_tag[5];

    map_init_palette();
    memset(&g_png_ctx, 0, sizeof(g_png_ctx));
    g_png_ctx.out_top = out_top;
    g_png_ctx.out_bot = out_bot;
    g_png_ctx.out_w = out_w;
    g_png_ctx.out_h = out_h;

    if (png_len < 33) {
        return -1;
    }
    for (i = 0; i < 8; i++) {
        if (png[i] != sig[i]) {
            return -2;
        }
    }
    pos = 8;
    idat_len = 0;
    got_ihdr = 0;
    while (pos + 12 <= png_len) {
        clen = rd_be32(png + pos);
        for (i = 0; i < 4; i++) {
            ct_tag[i] = (char)png[pos + 4 + i];
        }
        ct_tag[4] = 0;
        pos += 8;
        if (pos + clen + 4 > png_len) {
            return -3;
        }
        if (strcmp(ct_tag, "IHDR") == 0 && clen == 13) {
            g_png_ctx.width = (unsigned int)rd_be32(png + pos);
            g_png_ctx.height = (unsigned int)rd_be32(png + pos + 4);
            g_png_ctx.bit_depth = png[pos + 8];
            g_png_ctx.color_type = png[pos + 9];
            interlace = png[pos + 12];
            if (interlace != 0) {
                return -4;
            }
            if (g_png_ctx.width == 0 || g_png_ctx.width > 256 ||
                g_png_ctx.height == 0 || g_png_ctx.height > 256) {
                return -5;
            }
            if (g_png_ctx.color_type == 3) {
                if (g_png_ctx.bit_depth != 1 && g_png_ctx.bit_depth != 2 &&
                    g_png_ctx.bit_depth != 4 && g_png_ctx.bit_depth != 8) {
                    return -6;
                }
                g_png_ctx.bpp = 1;
                g_png_ctx.row_bytes = (g_png_ctx.width * g_png_ctx.bit_depth + 7U) / 8U;
            } else {
                if (g_png_ctx.bit_depth != 8) {
                    return -6;
                }
                if (g_png_ctx.color_type == 0) ch_count = 1;
                else if (g_png_ctx.color_type == 2) ch_count = 3;
                else if (g_png_ctx.color_type == 4) ch_count = 2;
                else if (g_png_ctx.color_type == 6) ch_count = 4;
                else return -7;
                g_png_ctx.bpp = (unsigned char)ch_count;
                g_png_ctx.row_bytes = g_png_ctx.width * (unsigned int)ch_count;
            }
            if (g_png_ctx.row_bytes > 1024U) {
                return -8;
            }
            got_ihdr = 1;
        } else if (strcmp(ct_tag, "PLTE") == 0) {
            g_png_ctx.plte_len = (int)(clen / 3UL);
            if (g_png_ctx.plte_len > 256) {
                g_png_ctx.plte_len = 256;
            }
            for (i = 0; i < (unsigned long)g_png_ctx.plte_len; i++) {
                g_png_ctx.plte_idx[i] = map_nearest_pal(
                    png[pos + i * 3],
                    png[pos + i * 3 + 1],
                    png[pos + i * 3 + 2]);
            }
        } else if (strcmp(ct_tag, "IDAT") == 0) {
            if (idat_len + clen > idat_cap) {
                return -9;
            }
            for (i = 0; i < clen; i++) {
                idat_scratch[idat_len + i] = png[pos + i];
            }
            idat_len += clen;
        } else if (strcmp(ct_tag, "IEND") == 0) {
            break;
        }
        pos += clen + 4;
    }

    if (!got_ihdr || idat_len == 0) {
        return -10;
    }
    rc = inf_zlib_stream(&g_inf_state, idat_scratch, idat_len, win32k,
                         png_emit_byte, &g_png_ctx);
    if (out_inflated) {
        *out_inflated = g_inf_state.out_total;
    }
    if (out_ct) {
        *out_ct = g_png_ctx.color_type;
    }
    if (out_bd) {
        *out_bd = g_png_ctx.bit_depth;
    }
    return rc;
}

#ifdef MAP92_HOST_TEST

int main(int argc, char **argv) {
    FILE *fp;
    unsigned char *png;
    unsigned char *idat;
    unsigned char *win;
    unsigned char *top;
    unsigned char *bot;
    long sz;
    unsigned long inf_bytes;
    int ct;
    int bd;
    int rc;
    int y;
    int x;
    unsigned char idx;

    if (argc < 2) {
        fprintf(stderr, "usage: map92_host <in.png> [out.ppm]\n");
        return 1;
    }
    fp = fopen(argv[1], "rb");
    if (!fp) {
        fprintf(stderr, "open fail\n");
        return 2;
    }
    fseek(fp, 0, SEEK_END);
    sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    png = (unsigned char *)malloc((unsigned int)sz);
    idat = (unsigned char *)malloc(60000U);
    win = (unsigned char *)malloc(32768U);
    top = (unsigned char *)calloc(1, 32768U);
    bot = (unsigned char *)calloc(1, 32768U);
    fread(png, 1, (unsigned int)sz, fp);
    fclose(fp);

    inf_bytes = 0; ct = 0; bd = 0;
    rc = map_decode_png(png, (unsigned long)sz, idat, 60000U, win,
                        top, bot, 256, 256, &inf_bytes, &ct, &bd);
    printf("PNG rc=%d %ux%u ct=%d bd=%d inflated=%lu filters=[%u,%u,%u,%u,%u]\n",
           rc, g_png_ctx.width, g_png_ctx.height, ct, bd, inf_bytes,
           g_png_ctx.filter_hist[0], g_png_ctx.filter_hist[1],
           g_png_ctx.filter_hist[2], g_png_ctx.filter_hist[3],
           g_png_ctx.filter_hist[4]);
    if (rc == 0 && argc >= 3) {
        fp = fopen(argv[2], "wb");
        fprintf(fp, "P6\n%u %u\n255\n", g_png_ctx.width, g_png_ctx.height);
        for (y = 0; y < (int)g_png_ctx.height; y++) {
            for (x = 0; x < (int)g_png_ctx.width; x++) {
                idx = (y < 128) ? top[(unsigned long)y * 256UL + x]
                                : bot[(unsigned long)(y - 128) * 256UL + x];
                fwrite(&g_pal[idx].r, 1, 1, fp);
                fwrite(&g_pal[idx].g, 1, 1, fp);
                fwrite(&g_pal[idx].b, 1, 1, fp);
            }
        }
        fclose(fp);
    }
    free(png); free(idat); free(win); free(top); free(bot);
    return rc == 0 ? 0 : 3;
}

#else /* Win16 GUI */

#define ID_SEARCH_EDIT 201
#define ID_SEARCH_BTN  202
#define ID_LIVE_BTN    203
#define ID_VEC_BTN     204
#define ID_ZOOM_IN     205
#define ID_ZOOM_OUT    206
#define ID_PAN_N       207
#define ID_PAN_S       208
#define ID_PAN_W       209
#define ID_PAN_E       210
#define ID_TEST_BTN    211

#define MAP_TILE_HOST  "tile.openstreetmap.org"
#define MAP_NOM_HOST   "nominatim.openstreetmap.org"
#define MAP_UA         "Win31MAP92/1.0"
#define MAP_RAW_CAP    56000UL
#define MAP_IDAT_CAP   50000UL
#define MAP_LOG_PATH   "C:\\LOGS\\MAP92.LOG"

#define MAP_CANVAS_X   12
#define MAP_CANVAS_Y   70
#define MAP_CANVAS_W   512
#define MAP_CANVAS_H   384

static const unsigned char g_host_gw[4] = { 10, 0, 2, 2 };
static const unsigned char g_dns_pub[4] = { 1, 1, 1, 1 };

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hSearch;
static HFONT     g_hFontUI;
static HPALETTE  g_hPal;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hIdat;
static HGLOBAL   g_hWin;
static HGLOBAL   g_hTileTop[4]; /* 2x2 tile grid, each half 256x128 = 32768 B */
static HGLOBAL   g_hTileBot[4];
static int       g_tile_valid[4];
static int       g_tile_z[4];
static long      g_tile_x[4];
static long      g_tile_y[4];

static unsigned char g_bmi_buf[sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD)];
static unsigned char g_near_chunk[1024];

static double    g_lat = 37.7749;   /* San Francisco */
static double    g_lon = -122.4194;
static int       g_zoom = 2;
static int       g_mode_live = 0;
static int       g_net_ready = 0;
static int       g_dragging = 0;
static int       g_drag_x = 0;
static int       g_drag_y = 0;
static char      g_status[180];
static char      g_place[96];

/* Coarse offline world coastline polygons (lat, lon pairs terminated by 999) */
static const short g_poly_na[] = {
    70,-162, 71,-135, 68,-110, 62,-82, 54,-62, 46,-60, 41,-71, 35,-76,
    25,-81, 29,-84, 29,-96, 21,-97, 15,-87, 9,-80, 14,-92, 22,-106,
    32,-117, 40,-124, 49,-125, 58,-136, 61,-150, 56,-160, 70,-162, 999,999
};
static const short g_poly_sa[] = {
    10,-75, 11,-62, 4,-51, -5,-35, -16,-39, -24,-42, -35,-57, -48,-66,
    -54,-70, -45,-75, -30,-72, -16,-75, -4,-81, 4,-77, 10,-75, 999,999
};
static const short g_poly_eu[] = {
    36,-9, 43,-9, 48,-4, 52,4, 56,10, 62,6, 70,22, 68,38, 60,30,
    54,28, 46,30, 42,26, 38,22, 40,15, 44,12, 41,2, 36,-5, 36,-9, 999,999
};
static const short g_poly_af[] = {
    36,-6, 37,10, 32,20, 31,32, 22,36, 12,44, 11,51, 2,46, -12,40,
    -26,33, -34,20, -28,15, -12,13, 4,9, 5,-7, 14,-17, 27,-13, 36,-6, 999,999
};
static const short g_poly_as[] = {
    68,38, 72,72, 72,115, 68,155, 60,165, 52,140, 42,130, 32,122,
    22,114, 12,109, 2,103, 14,98, 22,90, 8,77, 22,68, 26,56,
    22,59, 13,44, 30,34, 41,29, 46,30, 54,28, 68,38, 999,999
};
static const short g_poly_au[] = {
    -12,131, -12,142, -20,149, -28,153, -37,150, -35,137, -32,124,
    -25,113, -15,122, -12,131, 999,999
};
static const short g_poly_gl[] = {
    60,-44, 70,-22, 81,-20, 82,-52, 75,-68, 66,-54, 60,-44, 999,999
};

typedef struct {
    const char *name;
    double lat;
    double lon;
} MAP_CITY;

static const MAP_CITY g_cities[] = {
    { "SF",     37.77, -122.42 },
    { "NYC",    40.71,  -74.01 },
    { "London", 51.51,   -0.13 },
    { "Paris",  48.86,    2.35 },
    { "Cairo",  30.04,   31.24 },
    { "Tokyo",  35.68,  139.65 },
    { "Sydney",-33.87,  151.21 },
    { "Rio",   -22.91,  -43.17 }
};

static double clamp_lat(double lat) {
    if (lat > 85.0) return 85.0;
    if (lat < -85.0) return -85.0;
    return lat;
}

static double wrap_lon(double lon) {
    while (lon > 180.0) lon -= 360.0;
    while (lon < -180.0) lon += 360.0;
    return lon;
}

static double lon_to_wx(double lon, int z) {
    double n;
    n = (double)(1UL << z);
    return (lon + 180.0) / 360.0 * n;
}

static double lat_to_wy(double lat, int z) {
    double rad;
    double n;
    lat = clamp_lat(lat);
    rad = lat * 3.14159265358979 / 180.0;
    n = (double)(1UL << z);
    return (1.0 - log(tan(rad) + 1.0 / cos(rad)) / 3.14159265358979) * 0.5 * n;
}

static double wy_to_lat(double wy, int z) {
    double n;
    double a;
    n = (double)(1UL << z);
    a = 3.14159265358979 * (1.0 - 2.0 * wy / n);
    return atan(0.5 * (exp(a) - exp(-a))) * 180.0 / 3.14159265358979;
}

static void map_setup_palette_and_bmi(void) {
    BITMAPINFO *bmi;
    LOGPALETTE FAR *lp;
    HGLOBAL hLp;
    int i;

    map_init_palette();
    memset(g_bmi_buf, 0, sizeof(g_bmi_buf));
    bmi = (BITMAPINFO *)g_bmi_buf;
    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = 256;
    bmi->bmiHeader.biHeight = 128; /* Windows 3.1 bottom-up DIB strip */
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biBitCount = 8;
    bmi->bmiHeader.biCompression = BI_RGB;
    bmi->bmiHeader.biClrUsed = 256;
    bmi->bmiHeader.biClrImportant = 256;
    for (i = 0; i < 256; i++) {
        bmi->bmiColors[i].rgbRed = g_pal[i].r;
        bmi->bmiColors[i].rgbGreen = g_pal[i].g;
        bmi->bmiColors[i].rgbBlue = g_pal[i].b;
        bmi->bmiColors[i].rgbReserved = 0;
    }

    hLp = GlobalAlloc(GMEM_MOVEABLE, sizeof(LOGPALETTE) + 255 * sizeof(PALETTEENTRY));
    if (hLp) {
        lp = (LOGPALETTE FAR *)GlobalLock(hLp);
        if (lp) {
            lp->palVersion = 0x0300;
            lp->palNumEntries = 256;
            for (i = 0; i < 256; i++) {
                lp->palPalEntry[i].peRed = g_pal[i].r;
                lp->palPalEntry[i].peGreen = g_pal[i].g;
                lp->palPalEntry[i].peBlue = g_pal[i].b;
                lp->palPalEntry[i].peFlags = 0;
            }
            g_hPal = CreatePalette(lp);
            GlobalUnlock(hLp);
        }
        GlobalFree(hLp);
    }
}

static void map_write_log(const char *ev, const char *detail) {
    HFILE hf;
    char line[256];
    hf = _lcreat(MAP_LOG_PATH, 0);
    if (hf == HFILE_ERROR) {
        return;
    }
    wsprintf(line, "EVENT=%s\r\nZOOM=%d\r\nMODE=%s\r\nPLACE=%s\r\nDETAIL=%s\r\n",
             (LPSTR)ev, g_zoom,
             (LPSTR)(g_mode_live ? "LIVE_OSM" : "OFFLINE_VEC"),
             (LPSTR)g_place, (LPSTR)detail);
    _lwrite(hf, line, lstrlen(line));
    _lclose(hf);
}

static int map_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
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

static int map_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static int map_resolve_host(const char *host, unsigned char out_ip[4]) {
    if (!g_net_ready) {
        if (net92_init() != NET92_OK) {
            return -1;
        }
        g_net_ready = 1;
    }
    if (net92_dns(host, out_ip) == NET92_OK) {
        return 0;
    }
    return -2;
}

static unsigned long map_find_hdr_end(const unsigned char FAR *buf, unsigned long len, unsigned long *skip) {
    unsigned long i;
    for (i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            *skip = 4;
            return i;
        }
    }
    *skip = 0;
    return len;
}

static int map_parse_status(const unsigned char FAR *buf, unsigned long hdr_end) {
    unsigned long i;
    int code;
    i = 0;
    while (i < hdr_end && buf[i] != ' ') i++;
    while (i < hdr_end && buf[i] == ' ') i++;
    code = 0;
    while (i < hdr_end && buf[i] >= '0' && buf[i] <= '9') {
        code = code * 10 + (int)(buf[i] - '0');
        i++;
    }
    return code;
}

static int map_ieq_n(const unsigned char FAR *a, const char *b, unsigned int n) {
    unsigned int i;
    char ca;
    char cb;
    for (i = 0; i < n; i++) {
        ca = (char)a[i];
        cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return 0;
    }
    return 1;
}

static int map_is_chunked(const unsigned char FAR *buf, unsigned long hdr_end) {
    unsigned long i;
    for (i = 0; i + 25 <= hdr_end; i++) {
        if (map_ieq_n(buf + i, "transfer-encoding:", 18)) {
            while (i < hdr_end && buf[i] != '\n') {
                if (i + 7 <= hdr_end && map_ieq_n(buf + i, "chunked", 7)) {
                    return 1;
                }
                i++;
            }
        }
    }
    return 0;
}

static int map_hex_digit(unsigned char c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return 10 + (int)(c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (int)(c - 'A');
    return -1;
}

static unsigned long map_unchunk_inplace(unsigned char FAR *buf, unsigned long len) {
    unsigned long rp;
    unsigned long wp;
    unsigned long csz;
    unsigned long i;
    int d;
    rp = 0; wp = 0;
    while (rp < len) {
        while (rp < len && (buf[rp] == '\r' || buf[rp] == '\n' || buf[rp] == ' ')) rp++;
        if (rp >= len) break;
        d = map_hex_digit(buf[rp]);
        if (d < 0) break;
        csz = 0;
        while (rp < len) {
            d = map_hex_digit(buf[rp]);
            if (d < 0) break;
            csz = (csz << 4) | (unsigned long)d;
            rp++;
        }
        while (rp < len && buf[rp] != '\n') rp++;
        if (rp < len) rp++;
        if (csz == 0) break;
        for (i = 0; i < csz && rp < len; i++) {
            buf[wp++] = buf[rp++];
        }
    }
    return wp;
}

static int map_https_get(const char *host, const char *path,
                         unsigned char FAR *out_body, unsigned long out_cap,
                         unsigned long *out_len, int *out_http) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char req[320];
    int rlen;
    int n;
    unsigned long total;
    unsigned long hdr_end;
    unsigned long skip;
    unsigned long body_len;
    unsigned long i;
    int chunked;

    *out_len = 0;
    *out_http = 0;
    if (map_resolve_host(host, ip) != 0) {
        return -1;
    }
    memset(&tcp, 0, sizeof(tcp));
    if (net92_tcp_connect(&tcp, ip, 443, 8000) != NET92_OK) {
        return -2;
    }
    tls = NULL;
    if (tls92_connect(&tls, map_tls_send_cb, map_tls_recv_cb, &tcp, host) != TLS92_OK) {
        net92_tcp_close(&tcp);
        return -3;
    }
    wsprintf(req,
             "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: %s\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n",
             (LPSTR)path, (LPSTR)host, (LPSTR)MAP_UA);
    rlen = lstrlen(req);
    if (tls92_send(tls, (const unsigned char *)req, (unsigned int)rlen) < 0) {
        tls92_close(tls);
        net92_tcp_close(&tcp);
        return -4;
    }
    total = 0;
    while (total < out_cap) {
        unsigned int want;
        want = sizeof(g_near_chunk);
        if (out_cap - total < (unsigned long)want) {
            want = (unsigned int)(out_cap - total);
        }
        n = tls92_recv(tls, g_near_chunk, want, 8000);
        if (n <= 0) {
            break;
        }
        for (i = 0; i < (unsigned long)n; i++) {
            out_body[total + i] = g_near_chunk[i];
        }
        total += (unsigned long)n;
    }
    tls92_close(tls);
    net92_tcp_close(&tcp);

    hdr_end = map_find_hdr_end(out_body, total, &skip);
    if (skip == 0) {
        return -5;
    }
    *out_http = map_parse_status(out_body, hdr_end);
    chunked = map_is_chunked(out_body, hdr_end);
    body_len = total - (hdr_end + skip);
    for (i = 0; i < body_len; i++) {
        out_body[i] = out_body[hdr_end + skip + i];
    }
    if (chunked) {
        body_len = map_unchunk_inplace(out_body, body_len);
    }
    *out_len = body_len;
    return 0;
}

static void map_fetch_tiles(void) {
    unsigned char FAR *lpRaw;
    unsigned char FAR *lpIdat;
    unsigned char FAR *lpWin;
    unsigned char FAR *lpTop;
    unsigned char FAR *lpBot;
    long n;
    long cx;
    long cy;
    long tx;
    long ty;
    int slot;
    int dx;
    int dy;
    char path[96];
    unsigned long blen;
    unsigned long inf_b;
    int http;
    int ct;
    int bd;
    int ok_cnt;
    int rc;

    n = (long)(1UL << g_zoom);
    cx = (long)lon_to_wx(g_lon, g_zoom);
    cy = (long)lat_to_wy(g_lat, g_zoom);
    if (cy < 0) cy = 0;
    if (cy > n - 2 && n >= 2) cy = n - 2;

    lpRaw = (unsigned char FAR *)GlobalLock(g_hRaw);
    lpIdat = (unsigned char FAR *)GlobalLock(g_hIdat);
    lpWin = (unsigned char FAR *)GlobalLock(g_hWin);
    if (!lpRaw || !lpIdat || !lpWin) {
        if (lpRaw) GlobalUnlock(g_hRaw);
        if (lpIdat) GlobalUnlock(g_hIdat);
        if (lpWin) GlobalUnlock(g_hWin);
        lstrcpy(g_status, "Out of far memory.");
        return;
    }

    ok_cnt = 0;
    for (dy = 0; dy < 2; dy++) {
        for (dx = 0; dx < 2; dx++) {
            slot = dy * 2 + dx;
            tx = (cx + dx) % n;
            if (tx < 0) tx += n;
            ty = cy + dy;
            if (ty < 0 || ty >= n) {
                g_tile_valid[slot] = 0;
                continue;
            }
            wsprintf(path, "/%d/%ld/%ld.png", g_zoom, tx, ty);
            wsprintf(g_status, "Fetching TLS 1.3 %s%s ...", (LPSTR)MAP_TILE_HOST, (LPSTR)path);
            InvalidateRect(g_hWnd, NULL, FALSE);
            UpdateWindow(g_hWnd);

            rc = map_https_get(MAP_TILE_HOST, path, lpRaw, MAP_RAW_CAP, &blen, &http);
            if (rc == 0 && http == 200 && blen > 64) {
                lpTop = (unsigned char FAR *)GlobalLock(g_hTileTop[slot]);
                lpBot = (unsigned char FAR *)GlobalLock(g_hTileBot[slot]);
                if (lpTop && lpBot) {
                    inf_b = 0; ct = 0; bd = 0;
                    rc = map_decode_png(lpRaw, blen, lpIdat, MAP_IDAT_CAP, lpWin,
                                        lpTop, lpBot, 256, 256, &inf_b, &ct, &bd);
                    if (rc == 0) {
                        g_tile_valid[slot] = 1;
                        g_tile_z[slot] = g_zoom;
                        g_tile_x[slot] = tx;
                        g_tile_y[slot] = ty;
                        ok_cnt++;
                        wsprintf(g_status, "OSM %s: HTTP %d, %lu B -> PNG ct=%d bd=%d, inflated %lu B",
                                 (LPSTR)path, http, blen, ct, bd, inf_b);
                    } else {
                        g_tile_valid[slot] = 0;
                        wsprintf(g_status, "PNG decode err %d on %s (%lu B)", rc, (LPSTR)path, blen);
                    }
                }
                if (lpTop) GlobalUnlock(g_hTileTop[slot]);
                if (lpBot) GlobalUnlock(g_hTileBot[slot]);
            } else {
                g_tile_valid[slot] = 0;
                wsprintf(g_status, "OSM fetch %s: rc=%d HTTP=%d B=%lu (using offline vector)",
                         (LPSTR)path, rc, http, blen);
            }
        }
    }

    GlobalUnlock(g_hWin);
    GlobalUnlock(g_hIdat);
    GlobalUnlock(g_hRaw);

    if (ok_cnt > 0) {
        g_mode_live = 1;
        wsprintf(g_status, "LIVE OSM z=%d (%d/4 tiles) | %s",
                 g_zoom, ok_cnt, (LPSTR)g_place);
    } else {
        g_mode_live = 0;
    }
    InvalidateRect(g_hWnd, NULL, TRUE);
}

static int parse_json_num_after_key(const unsigned char FAR *buf, unsigned long len,
                                    const char *key, double *out_val) {
    unsigned int klen;
    unsigned long i;
    unsigned long j;
    char tmp[32];
    klen = (unsigned int)lstrlen(key);
    for (i = 0; i + klen + 4 < len; i++) {
        if (buf[i] == '"' && map_ieq_n(buf + i + 1, key, klen) && buf[i + 1 + klen] == '"') {
            j = i + 2 + klen;
            while (j < len && (buf[j] == ' ' || buf[j] == ':' || buf[j] == '"')) j++;
            if (j < len) {
                unsigned int t = 0;
                while (j < len && t < 30 &&
                       ((buf[j] >= '0' && buf[j] <= '9') || buf[j] == '-' || buf[j] == '.')) {
                    tmp[t++] = (char)buf[j++];
                }
                tmp[t] = 0;
                if (t > 0) {
                    *out_val = atof(tmp);
                    return 1;
                }
            }
        }
    }
    return 0;
}

static int parse_json_str_after_key(const unsigned char FAR *buf, unsigned long len,
                                    const char *key, char *out_s, int out_cap) {
    unsigned int klen;
    unsigned long i;
    unsigned long j;
    int t;
    klen = (unsigned int)lstrlen(key);
    for (i = 0; i + klen + 4 < len; i++) {
        if (buf[i] == '"' && map_ieq_n(buf + i + 1, key, klen) && buf[i + 1 + klen] == '"') {
            j = i + 2 + klen;
            while (j < len && (buf[j] == ' ' || buf[j] == ':')) j++;
            if (j < len && buf[j] == '"') {
                j++;
                t = 0;
                while (j < len && buf[j] != '"' && t < out_cap - 1) {
                    out_s[t++] = (char)buf[j++];
                }
                out_s[t] = 0;
                return t > 0;
            }
        }
    }
    return 0;
}

static void map_search_city(void) {
    char q[96];
    char enc[192];
    char path[256];
    unsigned char FAR *lpRaw;
    unsigned long blen;
    int http;
    int rc;
    int i;
    int e;
    double nlat;
    double nlon;
    static const char hex[] = "0123456789ABCDEF";

    GetWindowText(g_hSearch, (LPSTR)q, sizeof(q));
    if (lstrlen(q) == 0) {
        return;
    }
    e = 0;
    for (i = 0; q[i] != 0 && e < (int)sizeof(enc) - 4; i++) {
        unsigned char c = (unsigned char)q[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_') {
            enc[e++] = (char)c;
        } else if (c == ' ') {
            enc[e++] = '+';
        } else {
            enc[e++] = '%';
            enc[e++] = hex[(c >> 4) & 0x0F];
            enc[e++] = hex[c & 0x0F];
        }
    }
    enc[e] = 0;
    wsprintf(path, "/search?q=%s&format=json&limit=1", (LPSTR)enc);

    lpRaw = (unsigned char FAR *)GlobalLock(g_hRaw);
    if (!lpRaw) return;

    wsprintf(g_status, "Geocoding '%s' via %s ...", (LPSTR)q, (LPSTR)MAP_NOM_HOST);
    InvalidateRect(g_hWnd, NULL, FALSE);
    UpdateWindow(g_hWnd);

    rc = map_https_get(MAP_NOM_HOST, path, lpRaw, MAP_RAW_CAP, &blen, &http);
    if (rc == 0 && http == 200 && blen > 4) {
        nlat = g_lat;
        nlon = g_lon;
        if (parse_json_num_after_key(lpRaw, blen, "lat", &nlat) &&
            parse_json_num_after_key(lpRaw, blen, "lon", &nlon)) {
            g_lat = clamp_lat(nlat);
            g_lon = wrap_lon(nlon);
            if (!parse_json_str_after_key(lpRaw, blen, "display_name", g_place, sizeof(g_place))) {
                lstrcpyn(g_place, q, sizeof(g_place));
            }
            if (g_zoom < 10) g_zoom = 10;
            GlobalUnlock(g_hRaw);
            map_fetch_tiles();
            return;
        }
    }
    GlobalUnlock(g_hRaw);

    /* Fallback offline city lookup */
    for (i = 0; i < (int)(sizeof(g_cities) / sizeof(g_cities[0])); i++) {
        if (lstrcmpi(q, g_cities[i].name) == 0) {
            g_lat = g_cities[i].lat;
            g_lon = g_cities[i].lon;
            lstrcpy(g_place, g_cities[i].name);
            g_mode_live = 0;
            wsprintf(g_status, "Offline jump: %s (HTTP %d rc=%d)", (LPSTR)g_place, http, rc);
            InvalidateRect(g_hWnd, NULL, TRUE);
            return;
        }
    }
    wsprintf(g_status, "Nominatim HTTP %d (rc=%d, B=%lu)", http, rc, blen);
    InvalidateRect(g_hWnd, NULL, TRUE);
}

static void map_draw_poly(HDC hdc, const short *poly,
                          double center_wx, double center_wy, double scale_px) {
    POINT pts[32];
    int n;
    int i;
    double wx;
    double wy;
    int px;
    int py;

    n = 0;
    for (i = 0; poly[i] != 999 && n < 32; i += 2) {
        wx = lon_to_wx((double)poly[i + 1], g_zoom);
        wy = lat_to_wy((double)poly[i], g_zoom);
        px = MAP_CANVAS_X + MAP_CANVAS_W / 2 + (int)((wx - center_wx) * scale_px);
        py = MAP_CANVAS_Y + MAP_CANVAS_H / 2 + (int)((wy - center_wy) * scale_px);
        pts[n].x = px;
        pts[n].y = py;
        n++;
    }
    if (n >= 3) {
        Polygon(hdc, pts, n);
    }
}

static void map_paint_offline(HDC hdc) {
    HBRUSH hOcean;
    HBRUSH hLand;
    HBRUSH hPin;
    HPEN hGrat;
    HPEN hCoast;
    HGDIOBJ oldBr;
    HGDIOBJ oldPen;
    HFONT oldFont;
    double cwx;
    double cwy;
    double scale_px;
    double w;
    int lon;
    int lat;
    int px;
    int py;
    int i;
    RECT cr;

    cr.left = MAP_CANVAS_X;
    cr.top = MAP_CANVAS_Y;
    cr.right = MAP_CANVAS_X + MAP_CANVAS_W;
    cr.bottom = MAP_CANVAS_Y + MAP_CANVAS_H;

    SaveDC(hdc);
    IntersectClipRect(hdc, cr.left, cr.top, cr.right, cr.bottom);

    hOcean = CreateSolidBrush(RGB(140, 190, 214));
    hLand = CreateSolidBrush(RGB(224, 232, 196));
    hPin = CreateSolidBrush(RGB(212, 42, 42));
    hGrat = CreatePen(PS_DOT, 1, RGB(112, 158, 186));
    hCoast = CreatePen(PS_SOLID, 1, RGB(78, 108, 72));
    FillRect(hdc, &cr, hOcean);

    cwx = lon_to_wx(g_lon, g_zoom);
    cwy = lat_to_wy(g_lat, g_zoom);
    scale_px = 256.0;

    /* Graticule */
    oldPen = SelectObject(hdc, hGrat);
    for (lon = -180; lon <= 180; lon += 30) {
        w = lon_to_wx((double)lon, g_zoom);
        px = MAP_CANVAS_X + MAP_CANVAS_W / 2 + (int)((w - cwx) * scale_px);
        if (px >= cr.left && px <= cr.right) {
            MoveTo(hdc, px, cr.top);
            LineTo(hdc, px, cr.bottom);
        }
    }
    for (lat = -60; lat <= 75; lat += 30) {
        w = lat_to_wy((double)lat, g_zoom);
        py = MAP_CANVAS_Y + MAP_CANVAS_H / 2 + (int)((w - cwy) * scale_px);
        if (py >= cr.top && py <= cr.bottom) {
            MoveTo(hdc, cr.left, py);
            LineTo(hdc, cr.right, py);
        }
    }

    /* Continents */
    SelectObject(hdc, hCoast);
    oldBr = SelectObject(hdc, hLand);
    map_draw_poly(hdc, g_poly_na, cwx, cwy, scale_px);
    map_draw_poly(hdc, g_poly_sa, cwx, cwy, scale_px);
    map_draw_poly(hdc, g_poly_eu, cwx, cwy, scale_px);
    map_draw_poly(hdc, g_poly_af, cwx, cwy, scale_px);
    map_draw_poly(hdc, g_poly_as, cwx, cwy, scale_px);
    map_draw_poly(hdc, g_poly_au, cwx, cwy, scale_px);
    map_draw_poly(hdc, g_poly_gl, cwx, cwy, scale_px);

    /* City pins */
    SelectObject(hdc, hPin);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(36, 40, 48));
    oldFont = g_hFontUI ? (HFONT)SelectObject(hdc, g_hFontUI) : NULL;
    for (i = 0; i < (int)(sizeof(g_cities) / sizeof(g_cities[0])); i++) {
        px = MAP_CANVAS_X + MAP_CANVAS_W / 2 +
             (int)((lon_to_wx(g_cities[i].lon, g_zoom) - cwx) * scale_px);
        py = MAP_CANVAS_Y + MAP_CANVAS_H / 2 +
             (int)((lat_to_wy(g_cities[i].lat, g_zoom) - cwy) * scale_px);
        if (px >= cr.left - 8 && px <= cr.right + 8 && py >= cr.top - 8 && py <= cr.bottom + 8) {
            Ellipse(hdc, px - 4, py - 4, px + 4, py + 4);
            TextOut(hdc, px + 6, py - 7, (LPSTR)g_cities[i].name, lstrlen(g_cities[i].name));
        }
    }
    if (oldFont) SelectObject(hdc, oldFont);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(hCoast);
    DeleteObject(hGrat);
    DeleteObject(hPin);
    DeleteObject(hLand);
    DeleteObject(hOcean);
    RestoreDC(hdc, -1);
}

static void map_paint_live(HDC hdc) {
    int dx;
    int dy;
    int slot;
    int dst_x;
    int dst_y;
    unsigned char FAR *lpTop;
    unsigned char FAR *lpBot;
    RECT cr;

    cr.left = MAP_CANVAS_X;
    cr.top = MAP_CANVAS_Y;
    cr.right = MAP_CANVAS_X + MAP_CANVAS_W;
    cr.bottom = MAP_CANVAS_Y + MAP_CANVAS_H;
    SaveDC(hdc);
    IntersectClipRect(hdc, cr.left, cr.top, cr.right, cr.bottom);

    for (dy = 0; dy < 2; dy++) {
        for (dx = 0; dx < 2; dx++) {
            slot = dy * 2 + dx;
            dst_x = MAP_CANVAS_X + dx * 256;
            dst_y = MAP_CANVAS_Y + dy * 256;
            if (!g_tile_valid[slot]) {
                continue;
            }
            lpTop = (unsigned char FAR *)GlobalLock(g_hTileTop[slot]);
            lpBot = (unsigned char FAR *)GlobalLock(g_hTileBot[slot]);
            if (lpTop) {
                SetDIBitsToDevice(hdc, dst_x, dst_y, 256, 128, 0, 0, 0, 128,
                                  lpTop, (BITMAPINFO FAR *)g_bmi_buf, DIB_RGB_COLORS);
                GlobalUnlock(g_hTileTop[slot]);
            }
            if (lpBot) {
                SetDIBitsToDevice(hdc, dst_x, dst_y + 128, 256, 128, 0, 0, 0, 128,
                                  lpBot, (BITMAPINFO FAR *)g_bmi_buf, DIB_RGB_COLORS);
                GlobalUnlock(g_hTileBot[slot]);
            }
        }
    }
    RestoreDC(hdc, -1);
}

static void map_paint(HWND hwnd, HDC hdc) {
    RECT rc;
    RECT side;
    RECT bar;
    HBRUSH hBg;
    HBRUSH hWhite;
    HPEN hBorder;
    HGDIOBJ oldObj;
    HPALETTE oldPal;
    HFONT oldFont;
    char info[128];
    int ilat;
    int ilon;
    int i;

    GetClientRect(hwnd, &rc);
    oldPal = NULL;
    if (g_hPal) {
        oldPal = SelectPalette(hdc, g_hPal, FALSE);
        RealizePalette(hdc);
    }

    hBg = CreateSolidBrush(RGB(212, 208, 200));
    hWhite = CreateSolidBrush(RGB(255, 255, 255));
    hBorder = CreatePen(PS_SOLID, 1, RGB(88, 96, 108));
    FillRect(hdc, &rc, hBg);

    if (g_mode_live) {
        map_paint_live(hdc);
    } else {
        map_paint_offline(hdc);
    }

    oldObj = SelectObject(hdc, hBorder);
    {
        HGDIOBJ oldBr2;
        oldBr2 = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, MAP_CANVAS_X - 1, MAP_CANVAS_Y - 1,
                  MAP_CANVAS_X + MAP_CANVAS_W + 1, MAP_CANVAS_Y + MAP_CANVAS_H + 1);
        SelectObject(hdc, oldBr2);
    }
    SelectObject(hdc, oldObj);

    /* Right telemetry sidebar */
    side.left = MAP_CANVAS_X + MAP_CANVAS_W + 14;
    side.top = MAP_CANVAS_Y;
    side.right = rc.right - 12;
    side.bottom = MAP_CANVAS_Y + MAP_CANVAS_H;
    FillRect(hdc, &side, hWhite);
    oldObj = SelectObject(hdc, hBorder);
    Rectangle(hdc, side.left, side.top, side.right, side.bottom);
    SelectObject(hdc, oldObj);

    oldFont = g_hFontUI ? (HFONT)SelectObject(hdc, g_hFontUI) : NULL;
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(24, 30, 42));
    ilat = (int)(g_lat * 100.0);
    ilon = (int)(g_lon * 100.0);

    TextOut(hdc, side.left + 10, side.top + 10, "MAP92 TELEMETRY", 15);
    wsprintf(info, "Mode: %s", (LPSTR)(g_mode_live ? "LIVE OSM" : "OFFLINE VEC"));
    TextOut(hdc, side.left + 10, side.top + 34, (LPSTR)info, lstrlen(info));
    wsprintf(info, "Zoom: z=%d (2^%d tiles)", g_zoom, g_zoom);
    TextOut(hdc, side.left + 10, side.top + 54, (LPSTR)info, lstrlen(info));
    wsprintf(info, "Lat: %d.%02d", ilat / 100, (ilat < 0 ? -ilat : ilat) % 100);
    TextOut(hdc, side.left + 10, side.top + 74, (LPSTR)info, lstrlen(info));
    wsprintf(info, "Lon: %d.%02d", ilon / 100, (ilon < 0 ? -ilon : ilon) % 100);
    TextOut(hdc, side.left + 10, side.top + 94, (LPSTR)info, lstrlen(info));
    TextOut(hdc, side.left + 10, side.top + 122, "Decoder:", 8);
    TextOut(hdc, side.left + 10, side.top + 140, "Pure C89 DEFLATE", 16);
    TextOut(hdc, side.left + 10, side.top + 158, "PNG Filter 0..4", 15);
    TextOut(hdc, side.left + 10, side.top + 176, "Palette: 256-color", 18);
    TextOut(hdc, side.left + 10, side.top + 204, "Place:", 6);
    TextOut(hdc, side.left + 10, side.top + 222, (LPSTR)g_place, lstrlen(g_place) > 22 ? 22 : lstrlen(g_place));
    TextOut(hdc, side.left + 10, side.top + 252, "Quick cities:", 13);
    for (i = 0; i < 6; i++) {
        TextOut(hdc, side.left + 10, side.top + 272 + i * 16,
                (LPSTR)g_cities[i].name, lstrlen(g_cities[i].name));
    }

    /* Status bar */
    bar.left = 0;
    bar.top = rc.bottom - 26;
    bar.right = rc.right;
    bar.bottom = rc.bottom;
    FillRect(hdc, &bar, hWhite);
    oldObj = SelectObject(hdc, hBorder);
    MoveTo(hdc, 0, bar.top);
    LineTo(hdc, rc.right, bar.top);
    SelectObject(hdc, oldObj);
    TextOut(hdc, 10, bar.top + 5, (LPSTR)g_status, lstrlen(g_status));

    if (oldFont) SelectObject(hdc, oldFont);
    if (oldPal) SelectPalette(hdc, oldPal, FALSE);
    DeleteObject(hBorder);
    DeleteObject(hWhite);
    DeleteObject(hBg);
}

static void map_selftest(void) {
    /* Minimal valid 1x1 RGB PNG (0,255,0 pure green, zlib stored block) */
    static const unsigned char tiny_png[72] = {
        137,80,78,71,13,10,26,10,
        0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,2,0,0,0,144,119,83,222,
        0,0,0,15,73,68,65,84,120,1,1,4,0,251,255,0,0,255,0,2,2,1,0,65,21,221,66,
        0,0,0,0,73,69,78,68,174,66,96,130
    };
    unsigned char FAR *lpIdat;
    unsigned char FAR *lpWin;
    unsigned char FAR *lpTop;
    unsigned long inf_b;
    int ct;
    int bd;
    int rc;
    unsigned char got;

    lpIdat = (unsigned char FAR *)GlobalLock(g_hIdat);
    lpWin = (unsigned char FAR *)GlobalLock(g_hWin);
    lpTop = (unsigned char FAR *)GlobalLock(g_hTileTop[0]);
    got = 0; inf_b = 0; ct = 0; bd = 0;
    rc = -99;
    if (lpIdat && lpWin && lpTop) {
        rc = map_decode_png(tiny_png, sizeof(tiny_png), lpIdat, MAP_IDAT_CAP, lpWin,
                            lpTop, NULL, 256, 256, &inf_b, &ct, &bd);
        got = lpTop[127UL * 256UL];
    }
    if (lpTop) GlobalUnlock(g_hTileTop[0]);
    if (lpWin) GlobalUnlock(g_hWin);
    if (lpIdat) GlobalUnlock(g_hIdat);

    wsprintf(g_status, "PNG/DEFLATE self-test rc=%d inflated=%lu px=%u (expect 30=pure green)",
             rc, inf_b, (unsigned int)got);
    map_write_log(rc == 0 && got == 30 ? "SELFTEST_PASS" : "SELFTEST_FAIL", g_status);
}

static void map_apply_font(HWND h) {
    if (h && g_hFontUI) {
        SendMessage(h, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
    }
}

static void map_pan_deg(double dlat, double dlon) {
    g_lat = clamp_lat(g_lat + dlat);
    g_lon = wrap_lon(g_lon + dlon);
    if (g_mode_live) {
        map_fetch_tiles();
    } else {
        InvalidateRect(g_hWnd, NULL, TRUE);
    }
}

LRESULT FAR PASCAL WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    HWND h;
    double step;
    int mx;
    int my;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");

        g_hSearch = CreateWindow("EDIT", "Tokyo",
                                 WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                 12, 10, 190, 24, hwnd, (HMENU)ID_SEARCH_EDIT, g_hInst, NULL);
        map_apply_font(g_hSearch);

        h = CreateWindow("BUTTON", "Search",
                         WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                         208, 10, 62, 24, hwnd, (HMENU)ID_SEARCH_BTN, g_hInst, NULL);
        map_apply_font(h);
        h = CreateWindow("BUTTON", "Fetch OSM",
                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         276, 10, 78, 24, hwnd, (HMENU)ID_LIVE_BTN, g_hInst, NULL);
        map_apply_font(h);
        h = CreateWindow("BUTTON", "Offline Vec",
                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         360, 10, 78, 24, hwnd, (HMENU)ID_VEC_BTN, g_hInst, NULL);
        map_apply_font(h);
        h = CreateWindow("BUTTON", "PNG Test",
                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         444, 10, 72, 24, hwnd, (HMENU)ID_TEST_BTN, g_hInst, NULL);
        map_apply_font(h);

        h = CreateWindow("BUTTON", "Z+", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         12, 40, 38, 22, hwnd, (HMENU)ID_ZOOM_IN, g_hInst, NULL);
        map_apply_font(h);
        h = CreateWindow("BUTTON", "Z-", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         54, 40, 38, 22, hwnd, (HMENU)ID_ZOOM_OUT, g_hInst, NULL);
        map_apply_font(h);
        h = CreateWindow("BUTTON", "N", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         106, 40, 32, 22, hwnd, (HMENU)ID_PAN_N, g_hInst, NULL);
        map_apply_font(h);
        h = CreateWindow("BUTTON", "S", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         142, 40, 32, 22, hwnd, (HMENU)ID_PAN_S, g_hInst, NULL);
        map_apply_font(h);
        h = CreateWindow("BUTTON", "W", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         178, 40, 32, 22, hwnd, (HMENU)ID_PAN_W, g_hInst, NULL);
        map_apply_font(h);
        h = CreateWindow("BUTTON", "E", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         214, 40, 32, 22, hwnd, (HMENU)ID_PAN_E, g_hInst, NULL);
        map_apply_font(h);
        return 0;

    case WM_COMMAND:
        step = 180.0 / (double)(1UL << g_zoom);
        switch (wParam) {
        case ID_SEARCH_BTN:
            map_search_city();
            return 0;
        case ID_LIVE_BTN:
            map_fetch_tiles();
            return 0;
        case ID_VEC_BTN:
            g_mode_live = 0;
            lstrcpy(g_status, "Offline vector Web Mercator world map.");
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_ZOOM_IN:
            if (g_zoom < 16) g_zoom++;
            if (g_mode_live) map_fetch_tiles();
            else InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_ZOOM_OUT:
            if (g_zoom > 1) g_zoom--;
            if (g_mode_live) map_fetch_tiles();
            else InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_PAN_N: map_pan_deg(step * 0.5, 0.0); return 0;
        case ID_PAN_S: map_pan_deg(-step * 0.5, 0.0); return 0;
        case ID_PAN_W: map_pan_deg(0.0, -step); return 0;
        case ID_PAN_E: map_pan_deg(0.0, step); return 0;
        case ID_TEST_BTN:
            map_selftest();
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        }
        return 0;

    case WM_LBUTTONDOWN:
        mx = LOWORD(lParam);
        my = HIWORD(lParam);
        if (mx >= MAP_CANVAS_X && mx < MAP_CANVAS_X + MAP_CANVAS_W &&
            my >= MAP_CANVAS_Y && my < MAP_CANVAS_Y + MAP_CANVAS_H) {
            g_dragging = 1;
            g_drag_x = mx;
            g_drag_y = my;
            SetCapture(hwnd);
        }
        return 0;

    case WM_LBUTTONUP:
        if (g_dragging) {
            ReleaseCapture();
            g_dragging = 0;
            mx = LOWORD(lParam);
            my = HIWORD(lParam);
            step = 360.0 / (double)(1UL << g_zoom) / 256.0;
            map_pan_deg((double)(my - g_drag_y) * step * 0.7,
                        (double)(g_drag_x - mx) * step);
        }
        return 0;

    case WM_KEYDOWN:
        step = 180.0 / (double)(1UL << g_zoom);
        if (wParam == VK_UP) map_pan_deg(step * 0.5, 0.0);
        else if (wParam == VK_DOWN) map_pan_deg(-step * 0.5, 0.0);
        else if (wParam == VK_LEFT) map_pan_deg(0.0, -step);
        else if (wParam == VK_RIGHT) map_pan_deg(0.0, step);
        return 0;

    case WM_QUERYNEWPALETTE:
        if (g_hPal) {
            hdc = GetDC(hwnd);
            SelectPalette(hdc, g_hPal, FALSE);
            RealizePalette(hdc);
            ReleaseDC(hwnd, hdc);
            InvalidateRect(hwnd, NULL, TRUE);
            return TRUE;
        }
        return FALSE;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        map_paint(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;

    case WM_DESTROY:
        if (g_hFontUI) DeleteObject(g_hFontUI);
        if (g_hPal) DeleteObject(g_hPal);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hwnd;
    int i;

    g_hInst = hInst;
    lstrcpy(g_place, "World (San Francisco)");
    lstrcpy(g_status, "Ready. Offline vector world map loaded; click Fetch OSM for live TLS 1.3 tiles.");

    g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, MAP_RAW_CAP);
    g_hIdat = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, MAP_IDAT_CAP);
    g_hWin = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, INF_WINSIZE);
    for (i = 0; i < 4; i++) {
        g_hTileTop[i] = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 32768UL);
        g_hTileBot[i] = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 32768UL);
    }
    map_setup_palette_and_bmi();

    if (lpCmd && lstrcmpi(lpCmd, "SELFTEST") == 0) {
        map_selftest();
        for (i = 0; i < 4; i++) {
            if (g_hTileTop[i]) GlobalFree(g_hTileTop[i]);
            if (g_hTileBot[i]) GlobalFree(g_hTileBot[i]);
        }
        if (g_hWin) GlobalFree(g_hWin);
        if (g_hIdat) GlobalFree(g_hIdat);
        if (g_hRaw) GlobalFree(g_hRaw);
        return 0;
    }

    if (!hPrev) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInst;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_APPWORKSPACE + 1);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "MAP92WndClass";
        if (!RegisterClass(&wc)) {
            return 0;
        }
    }

    hwnd = CreateWindow("MAP92WndClass",
                        "MAP92 - Live World Map Viewer (C89 PNG/DEFLATE + TLS 1.3)",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 756, 518,
                        NULL, NULL, hInst, NULL);
    if (!hwnd) {
        return 0;
    }
    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    for (i = 0; i < 4; i++) {
        if (g_hTileTop[i]) GlobalFree(g_hTileTop[i]);
        if (g_hTileBot[i]) GlobalFree(g_hTileBot[i]);
    }
    if (g_hWin) GlobalFree(g_hWin);
    if (g_hIdat) GlobalFree(g_hIdat);
    if (g_hRaw) GlobalFree(g_hRaw);
    return (int)msg.wParam;
}

#endif
