/*
 * png92.c - Reusable zero-DGROUP far-memory PNG decoder for 16-bit
 *           Windows 3.1 (MSC 6.0 -AM) and host ANSI C89 testing.
 *
 * Reuses the proven RFC 1950/1951 DEFLATE + PNG filter architecture
 * from map92.c, with all state and scratch buffers placed in far
 * GlobalAlloc blocks (< 64 KB each) so DGROUP usage is zero.
 */

#include "png92.h"

#if defined(_MSC_VER) && defined(M_I86)
static HGLOBAL p9_alloc(unsigned long sz)
{
    return GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sz);
}
static void H5_FAR *p9_glock(HGLOBAL h)
{
    return h ? (void H5_FAR *)GlobalLock(h) : NULL;
}
static void p9_gunlock(HGLOBAL h)
{
    if (h) GlobalUnlock(h);
}
static void p9_gfree(HGLOBAL h)
{
    if (h) GlobalFree(h);
}
#define P9_FCONST far
#else
static HGLOBAL p9_alloc(unsigned long sz)
{
    return calloc(1U, (size_t)sz);
}
static void H5_FAR *p9_glock(HGLOBAL h)
{
    return (void H5_FAR *)h;
}
static void p9_gunlock(HGLOBAL h)
{
    (void)h;
}
static void p9_gfree(HGLOBAL h)
{
    if (h) free(h);
}
#define P9_FCONST
#endif

static void p9_fzero(void H5_FAR *ptr, unsigned long len)
{
    unsigned char H5_FAR *p;
    unsigned long i;
    p = (unsigned char H5_FAR *)ptr;
    for (i = 0UL; i < len; i++) p[i] = 0;
}

static unsigned long p9_be32(const unsigned char H5_FAR *p)
{
    return ((unsigned long)p[0] << 24) |
           ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8)  |
           ((unsigned long)p[3]);
}

static void p9_wr_le16(unsigned char H5_FAR *p, unsigned int v)
{
    p[0] = (unsigned char)(v & 0xFFU);
    p[1] = (unsigned char)((v >> 8) & 0xFFU);
}

static void p9_wr_le32(unsigned char H5_FAR *p, unsigned long v)
{
    p[0] = (unsigned char)(v & 0xFFUL);
    p[1] = (unsigned char)((v >> 8) & 0xFFUL);
    p[2] = (unsigned char)((v >> 16) & 0xFFUL);
    p[3] = (unsigned char)((v >> 24) & 0xFFUL);
}

static int p9_tag_eq(const unsigned char H5_FAR *p,
                     char a, char b, char c, char d)
{
    return ((char)p[0] == a && (char)p[1] == b &&
            (char)p[2] == c && (char)p[3] == d);
}

/* ---------- RFC 1950/1951 zlib/DEFLATE inflater ---------- */

#define P9_MAXBITS   15
#define P9_MAXLCODES 286
#define P9_MAXDCODES 30
#define P9_MAXCODES  (P9_MAXLCODES + P9_MAXDCODES)
#define P9_WINSIZE   32768U
#define P9_WINMASK   32767U

typedef struct {
    short count[P9_MAXBITS + 1];
    short symbol[P9_MAXLCODES];
} P9_HUFF;

typedef struct {
    unsigned int  width;
    unsigned int  height;
    unsigned int  stride;
    unsigned int  row_bytes;
    unsigned int  row_idx;
    unsigned int  col_pos;
    unsigned char bit_depth;
    unsigned char color_type;
    unsigned char bpp;
    unsigned char cur_filter;
    unsigned char has_trns;
    unsigned char trns_alpha[256];
    unsigned char trns_gray;
    unsigned char trns_r;
    unsigned char trns_g;
    unsigned char trns_b;
    unsigned char plte_rgb[256][3];
    int           plte_len;
    unsigned char row_cur[2052];
    unsigned char row_prev[2052];
    unsigned char H5_FAR *dib_bits;
    unsigned char H5_FAR *dib_pal;
    unsigned char accent_rgb[PNG92_MAX_ACCENTS][3];
    unsigned int  accent_count;
} P9_PNG;

typedef struct {
    const unsigned char H5_FAR *in;
    unsigned long               in_len;
    unsigned long               in_pos;
    unsigned long               bitbuf;
    int                         bitcnt;
    unsigned char H5_FAR       *win;
    unsigned int                win_pos;
    unsigned long               out_total;
    P9_PNG H5_FAR              *png;
    P9_HUFF                     lit_huff;
    P9_HUFF                     dist_huff;
    short                       lens[P9_MAXCODES];
    int                         err;
} P9_INF;

static int p9_build_huff(P9_HUFF H5_FAR *h, const short H5_FAR *lengths, int num)
{
    int offs[P9_MAXBITS + 1];
    int len;
    int left;
    int sym;

    for (len = 0; len <= P9_MAXBITS; len++) {
        h->count[len] = 0;
    }
    for (sym = 0; sym < num; sym++) {
        if (lengths[sym] > P9_MAXBITS) return -1;
        h->count[lengths[sym]]++;
    }
    if (h->count[0] == num) return 0;
    left = 1;
    for (len = 1; len <= P9_MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -2;
    }
    offs[1] = 0;
    for (len = 1; len < P9_MAXBITS; len++) {
        offs[len + 1] = offs[len] + h->count[len];
    }
    for (sym = 0; sym < num; sym++) {
        if (lengths[sym] != 0) {
            h->symbol[offs[lengths[sym]]++] = (short)sym;
        }
    }
    return left;
}

static unsigned long p9_bits(P9_INF H5_FAR *s, int need)
{
    unsigned long val;
    val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_len) {
            s->err = -10;
            return 0UL;
        }
        val |= ((unsigned long)s->in[s->in_pos++]) << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return val & ((1UL << need) - 1UL);
}

static int p9_decode_sym(P9_INF H5_FAR *s, const P9_HUFF H5_FAR *h)
{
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
    for (len = 1; len <= P9_MAXBITS; len++) {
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

static unsigned char p9_cube_idx(unsigned char r, unsigned char g, unsigned char b)
{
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

static unsigned char p9_blend_white(unsigned char c, unsigned char a)
{
    unsigned int v;
    if (a == 255) return c;
    if (a == 0) return 255;
    v = (unsigned int)c * (unsigned int)a + 255U * (unsigned int)(255U - a);
    return (unsigned char)((v + 127U) / 255U);
}

static int p9_paeth(int a, int b, int c)
{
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

static void p9_flush_row(P9_PNG H5_FAR *ctx)
{
    unsigned int i;
    unsigned int x;
    unsigned int ry;
    unsigned long dst_off;
    int a;
    int b;
    int c;
    int v;
    int f;
    int shift;
    unsigned char r;
    unsigned char g;
    unsigned char bl;
    unsigned char al;
    unsigned char pval;

    f = ctx->cur_filter;
    for (i = 0U; i < ctx->row_bytes; i++) {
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
            v = (v + p9_paeth(a, b, c)) & 255;
        }
        ctx->row_cur[i] = (unsigned char)v;
    }

    /* Windows 3.1 bottom-up DIB: row 0 in memory is bottom scanline */
    ry = (ctx->height - 1U) - ctx->row_idx;
    dst_off = (unsigned long)ry * (unsigned long)ctx->stride;

    if (ctx->color_type == 3) {
        for (x = 0U; x < ctx->width; x++) {
            if (ctx->bit_depth == 8) {
                pval = ctx->row_cur[x];
            } else if (ctx->bit_depth == 4) {
                shift = (x & 1U) ? 0 : 4;
                pval = (unsigned char)((ctx->row_cur[x >> 1] >> shift) & 0x0FU);
            } else if (ctx->bit_depth == 2) {
                shift = 6 - (int)((x & 3U) * 2U);
                pval = (unsigned char)((ctx->row_cur[x >> 2] >> shift) & 0x03U);
            } else {
                shift = 7 - (int)(x & 7U);
                pval = (unsigned char)((ctx->row_cur[x >> 3] >> shift) & 0x01U);
            }
            ctx->dib_bits[dst_off + x] = pval;
        }
    } else if (ctx->color_type == 2) {
        for (x = 0U; x < ctx->width; x++) {
            r = ctx->row_cur[x * 3U];
            g = ctx->row_cur[x * 3U + 1U];
            bl = ctx->row_cur[x * 3U + 2U];
            if (ctx->has_trns && r == ctx->trns_r &&
                g == ctx->trns_g && bl == ctx->trns_b) {
                r = g = bl = 255;
            }
            ctx->dib_bits[dst_off + x] = p9_cube_idx(r, g, bl);
        }
    } else if (ctx->color_type == 6) {
        for (x = 0U; x < ctx->width; x++) {
            r = ctx->row_cur[x * 4U];
            g = ctx->row_cur[x * 4U + 1U];
            bl = ctx->row_cur[x * 4U + 2U];
            al = ctx->row_cur[x * 4U + 3U];
            r = p9_blend_white(r, al);
            g = p9_blend_white(g, al);
            bl = p9_blend_white(bl, al);
            ctx->dib_bits[dst_off + x] = p9_cube_idx(r, g, bl);
        }
    } else if (ctx->color_type == 0) {
        for (x = 0U; x < ctx->width; x++) {
            r = ctx->row_cur[x];
            if (ctx->has_trns && r == ctx->trns_gray) r = 255;
            ctx->dib_bits[dst_off + x] = r;
        }
    } else if (ctx->color_type == 4) {
        for (x = 0U; x < ctx->width; x++) {
            r = ctx->row_cur[x * 2U];
            al = ctx->row_cur[x * 2U + 1U];
            ctx->dib_bits[dst_off + x] = p9_blend_white(r, al);
        }
    }

    for (i = 0U; i < ctx->row_bytes; i++) {
        ctx->row_prev[i] = ctx->row_cur[i];
    }
    ctx->row_idx++;
}

static int p9_emit_byte(P9_PNG H5_FAR *ctx, unsigned char b)
{
    if (ctx->row_idx >= ctx->height) return 0;
    if (ctx->col_pos == 0U) {
        if (b > 4) return -1;
        ctx->cur_filter = b;
        ctx->col_pos = 1U;
        return 0;
    }
    ctx->row_cur[ctx->col_pos - 1U] = b;
    ctx->col_pos++;
    if (ctx->col_pos - 1U >= ctx->row_bytes) {
        p9_flush_row(ctx);
        ctx->col_pos = 0U;
    }
    return 0;
}

static int p9_put_byte(P9_INF H5_FAR *s, unsigned char b)
{
    s->win[s->win_pos] = b;
    s->win_pos = (unsigned int)((s->win_pos + 1U) & P9_WINMASK);
    s->out_total++;
    if (p9_emit_byte(s->png, b) != 0) {
        s->err = -13;
        return -1;
    }
    return 0;
}

static int p9_codes(P9_INF H5_FAR *s,
                    const P9_HUFF H5_FAR *lcode,
                    const P9_HUFF H5_FAR *dcode)
{
    static const unsigned short P9_FCONST lbase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const unsigned char P9_FCONST lext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const unsigned short P9_FCONST dbase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const unsigned char P9_FCONST dext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    int sym;
    unsigned int len;
    unsigned int dist;
    unsigned int src;
    unsigned char b;

    for (;;) {
        sym = p9_decode_sym(s, lcode);
        if (sym < 0) return sym;
        if (sym < 256) {
            if (p9_put_byte(s, (unsigned char)sym) != 0) return -13;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) { s->err = -14; return -14; }
            len = (unsigned int)lbase[sym] + (unsigned int)p9_bits(s, lext[sym]);
            if (s->err) return s->err;
            sym = p9_decode_sym(s, dcode);
            if (sym < 0 || sym >= 30) { s->err = -15; return -15; }
            dist = (unsigned int)dbase[sym] + (unsigned int)p9_bits(s, dext[sym]);
            if (s->err) return s->err;
            if (dist == 0U || dist > P9_WINSIZE || (unsigned long)dist > s->out_total) {
                s->err = -16;
                return -16;
            }
            while (len > 0U) {
                src = (unsigned int)((s->win_pos - dist) & P9_WINMASK);
                b = s->win[src];
                if (p9_put_byte(s, b) != 0) return -13;
                len--;
            }
        }
    }
}

static int p9_stored(P9_INF H5_FAR *s)
{
    unsigned int len;
    unsigned int nlen;

    s->bitbuf = 0UL;
    s->bitcnt = 0;
    if (s->in_pos + 4UL > s->in_len) { s->err = -20; return -20; }
    len = (unsigned int)s->in[s->in_pos] |
          ((unsigned int)s->in[s->in_pos + 1UL] << 8);
    nlen = (unsigned int)s->in[s->in_pos + 2UL] |
           ((unsigned int)s->in[s->in_pos + 3UL] << 8);
    s->in_pos += 4UL;
    if ((len ^ nlen) != 0xFFFFU) { s->err = -21; return -21; }
    if (s->in_pos + (unsigned long)len > s->in_len) { s->err = -22; return -22; }
    while (len > 0U) {
        if (p9_put_byte(s, s->in[s->in_pos++]) != 0) return -13;
        len--;
    }
    return 0;
}

static int p9_fixed(P9_INF H5_FAR *s)
{
    int sym;
    for (sym = 0; sym <= 143; sym++) s->lens[sym] = 8;
    for (; sym <= 255; sym++) s->lens[sym] = 9;
    for (; sym <= 279; sym++) s->lens[sym] = 7;
    for (; sym <= 287; sym++) s->lens[sym] = 8;
    if (p9_build_huff(&s->lit_huff, s->lens, 288) < 0) return -30;
    for (sym = 0; sym < 30; sym++) s->lens[sym] = 5;
    if (p9_build_huff(&s->dist_huff, s->lens, 30) < 0) return -31;
    return p9_codes(s, &s->lit_huff, &s->dist_huff);
}

static int p9_dynamic(P9_INF H5_FAR *s)
{
    static const unsigned char P9_FCONST order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    int nlen;
    int ndist;
    int ncode;
    int i;
    int sym;
    int rep;
    short val;

    nlen = (int)p9_bits(s, 5) + 257;
    ndist = (int)p9_bits(s, 5) + 1;
    ncode = (int)p9_bits(s, 4) + 4;
    if (s->err) return s->err;
    if (nlen > P9_MAXLCODES || ndist > P9_MAXDCODES) { s->err = -40; return -40; }
    for (i = 0; i < 19; i++) s->lens[i] = 0;
    for (i = 0; i < ncode; i++) s->lens[order[i]] = (short)p9_bits(s, 3);
    if (s->err) return s->err;
    if (p9_build_huff(&s->lit_huff, s->lens, 19) < 0) { s->err = -41; return -41; }

    i = 0;
    while (i < nlen + ndist) {
        sym = p9_decode_sym(s, &s->lit_huff);
        if (sym < 0) return sym;
        if (sym < 16) {
            s->lens[i++] = (short)sym;
        } else {
            val = 0;
            if (sym == 16) {
                if (i == 0) { s->err = -42; return -42; }
                val = s->lens[i - 1];
                rep = 3 + (int)p9_bits(s, 2);
            } else if (sym == 17) {
                rep = 3 + (int)p9_bits(s, 3);
            } else {
                rep = 11 + (int)p9_bits(s, 7);
            }
            if (s->err || i + rep > nlen + ndist) { s->err = -43; return -43; }
            while (rep-- > 0) s->lens[i++] = val;
        }
    }
    if (s->lens[256] == 0) { s->err = -44; return -44; }
    if (p9_build_huff(&s->lit_huff, s->lens, nlen) < 0) { s->err = -45; return -45; }
    if (p9_build_huff(&s->dist_huff, s->lens + nlen, ndist) < 0) { s->err = -46; return -46; }
    return p9_codes(s, &s->lit_huff, &s->dist_huff);
}

static int p9_inflate_zlib(P9_INF H5_FAR *s)
{
    unsigned int cmf;
    unsigned int flg;
    int last;
    int type;
    int r;

    if (s->in_len < 6UL) return -1;
    cmf = (unsigned int)s->in[0];
    flg = (unsigned int)s->in[1];
    if ((cmf & 0x0FU) != 8U || (cmf >> 4) > 7U) return -2;
    if ((((cmf << 8) | flg) % 31U) != 0U) return -3;
    s->in_pos = 2UL;
    if (flg & 0x20U) {
        if (s->in_len < 10UL) return -4;
        s->in_pos = 6UL;
    }

    do {
        last = (int)p9_bits(s, 1);
        type = (int)p9_bits(s, 2);
        if (s->err) return s->err;
        if (type == 0) r = p9_stored(s);
        else if (type == 1) r = p9_fixed(s);
        else if (type == 2) r = p9_dynamic(s);
        else return -5;
        if (r != 0) return r;
    } while (!last);

    return 0;
}

static void p9_add_accent(P9_PNG H5_FAR *ctx, unsigned char r, unsigned char g, unsigned char b)
{
    unsigned int i;
    int dr;
    int dg;
    int db;
    int mx;
    int mn;

    if (ctx->accent_count >= PNG92_MAX_ACCENTS) return;
    /* Prioritize colorful non-white/non-black accents */
    mx = (int)r; if ((int)g > mx) mx = (int)g; if ((int)b > mx) mx = (int)b;
    mn = (int)r; if ((int)g < mn) mn = (int)g; if ((int)b < mn) mn = (int)b;
    if (mx - mn < 36) return;
    for (i = 0U; i < ctx->accent_count; i++) {
        dr = (int)r - (int)ctx->accent_rgb[i][0];
        dg = (int)g - (int)ctx->accent_rgb[i][1];
        db = (int)b - (int)ctx->accent_rgb[i][2];
        if (dr < 0) dr = -dr;
        if (dg < 0) dg = -dg;
        if (db < 0) db = -db;
        if (dr + dg + db < 42) return;
    }
    ctx->accent_rgb[ctx->accent_count][0] = r;
    ctx->accent_rgb[ctx->accent_count][1] = g;
    ctx->accent_rgb[ctx->accent_count][2] = b;
    ctx->accent_count++;
}

static void p9_fill_default_palette(P9_PNG H5_FAR *ctx)
{
    unsigned int idx;
    int ri;
    int gi;
    int bi;
    unsigned char H5_FAR *q;

    if (ctx->color_type == 0 || ctx->color_type == 4) {
        for (idx = 0U; idx < 256U; idx++) {
            q = ctx->dib_pal + idx * 4U;
            q[0] = (unsigned char)idx;
            q[1] = (unsigned char)idx;
            q[2] = (unsigned char)idx;
            q[3] = 0;
        }
        return;
    }
    if (ctx->color_type == 2 || ctx->color_type == 6) {
        idx = 0U;
        for (ri = 0; ri < 6; ri++) {
            for (gi = 0; gi < 6; gi++) {
                for (bi = 0; bi < 6; bi++) {
                    q = ctx->dib_pal + idx * 4U;
                    q[0] = (unsigned char)(bi * 51); /* B */
                    q[1] = (unsigned char)(gi * 51); /* G */
                    q[2] = (unsigned char)(ri * 51); /* R */
                    q[3] = 0;
                    idx++;
                }
            }
        }
        for (; idx < 256U; idx++) {
            q = ctx->dib_pal + idx * 4U;
            q[0] = 255; q[1] = 255; q[2] = 255; q[3] = 0;
        }
        return;
    }
    /* Indexed color type 3: fill from PLTE + tRNS composited on white */
    for (idx = 0U; idx < 256U; idx++) {
        q = ctx->dib_pal + idx * 4U;
        if ((int)idx < ctx->plte_len) {
            unsigned char r;
            unsigned char g;
            unsigned char bl;
            unsigned char al;
            r = ctx->plte_rgb[idx][0];
            g = ctx->plte_rgb[idx][1];
            bl = ctx->plte_rgb[idx][2];
            al = ctx->has_trns ? ctx->trns_alpha[idx] : 255;
            r = p9_blend_white(r, al);
            g = p9_blend_white(g, al);
            bl = p9_blend_white(bl, al);
            q[0] = bl; /* RGBQUAD order: B, G, R, Reserved */
            q[1] = g;
            q[2] = r;
            q[3] = 0;
            if (al > 180) p9_add_accent(ctx, r, g, bl);
        } else {
            q[0] = 255; q[1] = 255; q[2] = 255; q[3] = 0;
        }
    }
}

/* ---------- Public API ---------- */

void png92_free(PNG92_IMG H5_FAR *img)
{
    if (!img) return;
    if (img->h_dib) {
        p9_gfree(img->h_dib);
        img->h_dib = NULL;
    }
    img->width = 0U;
    img->height = 0U;
    img->stride = 0U;
    img->pal_used = 0U;
    img->accent_count = 0U;
}

int png92_decode(const unsigned char H5_FAR *png_data,
                 unsigned long png_len,
                 PNG92_IMG H5_FAR *out_img)
{
    static const unsigned char P9_FCONST sig[8] = {
        137, 80, 78, 71, 13, 10, 26, 10
    };
    HGLOBAL h_ctx;
    HGLOBAL h_inf;
    HGLOBAL h_win;
    HGLOBAL h_idat;
    HGLOBAL h_dib;
    P9_PNG H5_FAR *ctx;
    P9_INF H5_FAR *inf;
    unsigned char H5_FAR *win;
    unsigned char H5_FAR *idat;
    unsigned char H5_FAR *dib;
    unsigned long pos;
    unsigned long clen;
    unsigned long idat_len;
    unsigned long i;
    unsigned long dib_bits_sz;
    unsigned long dib_total_sz;
    int got_ihdr;
    int ch_count;
    int rc;

    if (!png_data || !out_img) return -1;
    p9_fzero(out_img, (unsigned long)sizeof(*out_img));
    if (png_len < 33UL || png_len > PNG92_MAX_FILE) return -2;
    for (i = 0UL; i < 8UL; i++) {
        if (png_data[i] != sig[i]) return -3;
    }

    h_ctx = p9_alloc((unsigned long)sizeof(P9_PNG));
    h_inf = p9_alloc((unsigned long)sizeof(P9_INF));
    h_win = p9_alloc((unsigned long)P9_WINSIZE);
    h_idat = p9_alloc(png_len);
    if (!h_ctx || !h_inf || !h_win || !h_idat) {
        p9_gfree(h_ctx); p9_gfree(h_inf); p9_gfree(h_win); p9_gfree(h_idat);
        return -4;
    }
    ctx = (P9_PNG H5_FAR *)p9_glock(h_ctx);
    inf = (P9_INF H5_FAR *)p9_glock(h_inf);
    win = (unsigned char H5_FAR *)p9_glock(h_win);
    idat = (unsigned char H5_FAR *)p9_glock(h_idat);
    h_dib = NULL;
    dib = NULL;
    if (!ctx || !inf || !win || !idat) {
        rc = -5;
        goto fail;
    }

    for (i = 0UL; i < 256UL; i++) ctx->trns_alpha[i] = 255;

    pos = 8UL;
    idat_len = 0UL;
    got_ihdr = 0;
    while (pos + 12UL <= png_len) {
        clen = p9_be32(png_data + pos);
        if (pos + 12UL + clen > png_len || clen > PNG92_MAX_FILE) {
            rc = -6;
            goto fail;
        }
        if (p9_tag_eq(png_data + pos + 4UL, 'I', 'H', 'D', 'R') && clen == 13UL) {
            unsigned long w;
            unsigned long h;
            w = p9_be32(png_data + pos + 8UL);
            h = p9_be32(png_data + pos + 12UL);
            ctx->bit_depth = png_data[pos + 16UL];
            ctx->color_type = png_data[pos + 17UL];
            if (png_data[pos + 20UL] != 0) { rc = -7; goto fail; } /* interlace unsupported */
            if (w == 0UL || w > PNG92_MAX_W || h == 0UL || h > PNG92_MAX_H) {
                rc = -8;
                goto fail;
            }
            ctx->width = (unsigned int)w;
            ctx->height = (unsigned int)h;
            ctx->stride = (unsigned int)((ctx->width + 3U) & ~3U);
            dib_bits_sz = (unsigned long)ctx->stride * (unsigned long)ctx->height;
            if (dib_bits_sz == 0UL || dib_bits_sz > PNG92_MAX_DIB_DATA) {
                rc = -9;
                goto fail;
            }
            if (ctx->color_type == 3) {
                if (ctx->bit_depth != 1 && ctx->bit_depth != 2 &&
                    ctx->bit_depth != 4 && ctx->bit_depth != 8) {
                    rc = -10;
                    goto fail;
                }
                ctx->bpp = 1;
                ctx->row_bytes = (ctx->width * (unsigned int)ctx->bit_depth + 7U) / 8U;
            } else {
                if (ctx->bit_depth != 8) { rc = -10; goto fail; }
                if (ctx->color_type == 0) ch_count = 1;
                else if (ctx->color_type == 2) ch_count = 3;
                else if (ctx->color_type == 4) ch_count = 2;
                else if (ctx->color_type == 6) ch_count = 4;
                else { rc = -11; goto fail; }
                ctx->bpp = (unsigned char)ch_count;
                ctx->row_bytes = ctx->width * (unsigned int)ch_count;
            }
            if (ctx->row_bytes > 2048U) { rc = -12; goto fail; }
            got_ihdr = 1;
        } else if (p9_tag_eq(png_data + pos + 4UL, 'P', 'L', 'T', 'E')) {
            ctx->plte_len = (int)(clen / 3UL);
            if (ctx->plte_len > 256) ctx->plte_len = 256;
            for (i = 0UL; i < (unsigned long)ctx->plte_len; i++) {
                ctx->plte_rgb[i][0] = png_data[pos + 8UL + i * 3UL];
                ctx->plte_rgb[i][1] = png_data[pos + 8UL + i * 3UL + 1UL];
                ctx->plte_rgb[i][2] = png_data[pos + 8UL + i * 3UL + 2UL];
            }
        } else if (p9_tag_eq(png_data + pos + 4UL, 't', 'R', 'N', 'S')) {
            ctx->has_trns = 1;
            if (ctx->color_type == 3) {
                for (i = 0UL; i < clen && i < 256UL; i++) {
                    ctx->trns_alpha[i] = png_data[pos + 8UL + i];
                }
            } else if (ctx->color_type == 0 && clen >= 2UL) {
                ctx->trns_gray = png_data[pos + 9UL];
            } else if (ctx->color_type == 2 && clen >= 6UL) {
                ctx->trns_r = png_data[pos + 9UL];
                ctx->trns_g = png_data[pos + 11UL];
                ctx->trns_b = png_data[pos + 13UL];
            }
        } else if (p9_tag_eq(png_data + pos + 4UL, 'I', 'D', 'A', 'T')) {
            if (idat_len + clen > png_len) { rc = -13; goto fail; }
            for (i = 0UL; i < clen; i++) {
                idat[idat_len + i] = png_data[pos + 8UL + i];
            }
            idat_len += clen;
        } else if (p9_tag_eq(png_data + pos + 4UL, 'I', 'E', 'N', 'D')) {
            break;
        }
        pos += clen + 12UL;
    }

    if (!got_ihdr || idat_len == 0UL) { rc = -14; goto fail; }

    dib_bits_sz = (unsigned long)ctx->stride * (unsigned long)ctx->height;
    dib_total_sz = PNG92_HDR_BYTES + dib_bits_sz;
    h_dib = p9_alloc(dib_total_sz);
    if (!h_dib) { rc = -15; goto fail; }
    dib = (unsigned char H5_FAR *)p9_glock(h_dib);
    if (!dib) { rc = -16; goto fail; }

    /* Fill BITMAPINFOHEADER (40 bytes, little-endian) */
    p9_wr_le32(dib + 0UL,  40UL);
    p9_wr_le32(dib + 4UL,  (unsigned long)ctx->width);
    p9_wr_le32(dib + 8UL,  (unsigned long)ctx->height); /* positive = bottom-up */
    p9_wr_le16(dib + 12UL, 1U);                         /* biPlanes */
    p9_wr_le16(dib + 14UL, 8U);                         /* biBitCount */
    p9_wr_le32(dib + 16UL, 0UL);                        /* BI_RGB */
    p9_wr_le32(dib + 20UL, dib_bits_sz);                /* biSizeImage */
    p9_wr_le32(dib + 32UL, 256UL);                      /* biClrUsed */
    p9_wr_le32(dib + 36UL, 0UL);                        /* biClrImportant */

    ctx->dib_pal = dib + 40UL;
    ctx->dib_bits = dib + PNG92_HDR_BYTES;
    p9_fill_default_palette(ctx);

    inf->in = idat;
    inf->in_len = idat_len;
    inf->win = win;
    inf->png = ctx;
    rc = p9_inflate_zlib(inf);
    if (rc != 0) goto fail;

    out_img->h_dib = h_dib;
    out_img->width = ctx->width;
    out_img->height = ctx->height;
    out_img->stride = ctx->stride;
    out_img->pal_used = 256U;
    out_img->color_type = ctx->color_type;
    out_img->bit_depth = ctx->bit_depth;
    out_img->accent_count = ctx->accent_count;
    for (i = 0UL; i < (unsigned long)ctx->accent_count; i++) {
        out_img->accent_rgb[i][0] = ctx->accent_rgb[i][0];
        out_img->accent_rgb[i][1] = ctx->accent_rgb[i][1];
        out_img->accent_rgb[i][2] = ctx->accent_rgb[i][2];
    }

    p9_gunlock(h_dib);
    p9_gunlock(h_idat); p9_gfree(h_idat);
    p9_gunlock(h_win);  p9_gfree(h_win);
    p9_gunlock(h_inf);  p9_gfree(h_inf);
    p9_gunlock(h_ctx);  p9_gfree(h_ctx);
    return 0;

fail:
    if (dib) p9_gunlock(h_dib);
    if (h_dib) p9_gfree(h_dib);
    p9_gunlock(h_idat); p9_gfree(h_idat);
    p9_gunlock(h_win);  p9_gfree(h_win);
    p9_gunlock(h_inf);  p9_gfree(h_inf);
    p9_gunlock(h_ctx);  p9_gfree(h_ctx);
    return rc;
}

#ifdef PNG92_HOST_TEST
#include <stdio.h>
int main(int argc, char **argv)
{
    FILE *fp;
    long sz;
    unsigned char *buf;
    PNG92_IMG img;
    unsigned char *dib;
    unsigned char *pal;
    unsigned char *bits;
    int rc;
    unsigned int x;
    unsigned int y;
    unsigned char idx;
    unsigned int ry;

    if (argc < 2) {
        fprintf(stderr, "usage: png92_test <in.png> [out.ppm]\n");
        return 1;
    }
    fp = fopen(argv[1], "rb");
    if (!fp) return 2;
    fseek(fp, 0, SEEK_END);
    sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    buf = (unsigned char *)malloc((size_t)sz);
    fread(buf, 1, (size_t)sz, fp);
    fclose(fp);

    rc = png92_decode(buf, (unsigned long)sz, &img);
    printf("png92_decode rc=%d %ux%u stride=%u ct=%u bd=%u accents=%u\n",
           rc, img.width, img.height, img.stride,
           (unsigned int)img.color_type, (unsigned int)img.bit_depth,
           img.accent_count);
    for (x = 0U; x < img.accent_count && x < 8U; x++) {
        printf("  accent[%u]=#%02X%02X%02X\n", x,
               img.accent_rgb[x][0], img.accent_rgb[x][1], img.accent_rgb[x][2]);
    }
    if (rc == 0 && argc >= 3) {
        dib = (unsigned char *)img.h_dib;
        pal = dib + 40;
        bits = dib + PNG92_HDR_BYTES;
        fp = fopen(argv[2], "wb");
        fprintf(fp, "P6\n%u %u\n255\n", img.width, img.height);
        for (y = 0U; y < img.height; y++) {
            ry = (img.height - 1U) - y;
            for (x = 0U; x < img.width; x++) {
                idx = bits[(unsigned long)ry * img.stride + x];
                fputc(pal[idx * 4 + 2], fp);
                fputc(pal[idx * 4 + 1], fp);
                fputc(pal[idx * 4 + 0], fp);
            }
        }
        fclose(fp);
    }
    png92_free(&img);
    free(buf);
    return (rc == 0) ? 0 : 3;
}
#endif
