#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos.h>

/* WINFIL92.EXE - Enhanced Twin-Pane File Manager: BMP/Hex, Treemap & ZIP Browser */

#define ID_BTN_COPY    101
#define ID_BTN_DEL     102
#define ID_BTN_REFR    103
#define ID_BTN_UP      104
#define ID_BTN_ZIP     105
#define ID_BTN_EXTR    106
#define ID_BTN_PREV    107
#define ID_BTN_TMAP    108
#define ID_BTN_DRVC    109
#define ID_BTN_DRVD    110

#define ID_LIST_L      201
#define ID_LIST_R      202
#define ID_EDIT_L      203
#define ID_EDIT_R      204

#define MAX_ENTRIES    256
#define MAX_ZIP_ENT    192
#define MAX_TMAP_NODE  64
#define PREV_RAW_CAP   65000UL
#define ZWIN_SIZE      32768U
#define ZWIN_MASK      32767U

#define PMODE_AUTO     0
#define PMODE_HEX      1
#define PMODE_BMP      2
#define PMODE_TEXT     3

#define PTYPE_NONE     0
#define PTYPE_HEX      1
#define PTYPE_BMP      2
#define PTYPE_TEXT     3

typedef struct {
    char name[16];
    unsigned long size;
    unsigned char is_dir;
    unsigned char is_zip_up;
    int zip_idx;
} DIR_ENT;

typedef struct {
    char name[64];
    unsigned int method;
    unsigned long crc;
    unsigned long comp_size;
    unsigned long uncomp_size;
    unsigned long lfh_off;
    unsigned char is_dir;
} ZIP_ENT;

typedef struct {
    char dir[128];
    int count;
    int in_zip;
    char zip_path[128];
    int zip_count;
} PANE_STATE;

typedef struct {
    char name[20];
    unsigned long size;
    unsigned char cat;
    RECT rc;
} TMAP_NODE;

typedef struct {
    int count[16];
    int symbol[288];
} ZHUFF;

typedef struct {
    unsigned char FAR *in_buf;
    unsigned long in_len;
    unsigned long in_pos;
    unsigned long bitbuf;
    int bitcnt;
    unsigned char FAR *win;
    unsigned int win_pos;
    unsigned char FAR *out_buf;
    unsigned long out_cap;
    unsigned long out_len;
    HFILE hf_out;
    unsigned long crc;
    int err;
} ZSTATE;

static HINSTANCE g_hInst = NULL;
static HWND g_hWnd = NULL;
static HWND g_hList[2] = { NULL, NULL };
static HWND g_hPath[2] = { NULL, NULL };
static HFONT g_hFixed = NULL;
static HFONT g_hSmall = NULL;

static PANE_STATE g_pane[2];
static HGLOBAL g_hDirEnt[2] = { NULL, NULL };
static HGLOBAL g_hZipEnt[2] = { NULL, NULL };
static HGLOBAL g_hPrevBuf = NULL;
static HGLOBAL g_hZWin = NULL;
static HGLOBAL g_hZIn = NULL;
static HGLOBAL g_hTmap = NULL;

static int g_active = 0;
static int g_prev_mode = PMODE_AUTO;
static int g_prev_type = PTYPE_NONE;
static unsigned long g_prev_len = 0;
static char g_prev_label[128] = "Select a file to preview (.BMP, hex, text, or .ZIP)";
static int g_show_tmap = 0;
static int g_tmap_count = 0;
static unsigned long g_tmap_total = 0;
static unsigned long g_disk_total_mb = 0;
static unsigned long g_disk_free_mb = 0;
static int g_tmap_sel = -1;
static char g_status[144] = "Ready  |  Twin-pane WinFil92 (original WINFILE.EXE untouched)";
static char g_io_chunk[2048];
static unsigned long g_crc_tab[256];
static int g_crc_ready = 0;

/* Layout geometry cache for WM_PAINT */
static RECT g_rcPrev;
static RECT g_rcTmap;

/* ---------------- Utility Helpers ---------------- */

static char to_lower_ch(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static char to_upper_ch(char c)
{
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static int stri_ends_with(const char *s, const char *sfx)
{
    int ls;
    int lx;
    int i;
    ls = lstrlen(s);
    lx = lstrlen(sfx);
    if (ls < lx) {
        return 0;
    }
    for (i = 0; i < lx; i++) {
        if (to_lower_ch(s[ls - lx + i]) != to_lower_ch(sfx[i])) {
            return 0;
        }
    }
    return 1;
}

static void set_status(const char *msg)
{
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, FALSE);
    }
}

static void norm_dir(char *d)
{
    int len;
    int i;
    for (i = 0; d[i] != 0; i++) {
        d[i] = to_upper_ch(d[i]);
        if (d[i] == '/') d[i] = '\\';
    }
    len = lstrlen(d);
    if (len < 2) {
        lstrcpy(d, "C:\\");
        return;
    }
    if (len == 2 && d[1] == ':') {
        d[2] = '\\';
        d[3] = 0;
        return;
    }
    if (len > 3 && d[len - 1] == '\\') {
        d[len - 1] = 0;
    }
}

static void join_path(char *out, int cap, const char *dir, const char *name)
{
    int len;
    lstrcpyn(out, dir, cap);
    out[cap - 1] = 0;
    len = lstrlen(out);
    if (len > 0 && out[len - 1] != '\\' && len + 1 < cap) {
        out[len++] = '\\';
        out[len] = 0;
    }
    lstrcpyn(out + len, name, cap - len);
    out[cap - 1] = 0;
}

static void dir_go_up(char *dir)
{
    int len;
    int i;
    norm_dir(dir);
    len = lstrlen(dir);
    if (len <= 3) {
        return;
    }
    for (i = len - 1; i >= 2; i--) {
        if (dir[i] == '\\') {
            if (i == 2) {
                dir[3] = 0;
            } else {
                dir[i] = 0;
            }
            return;
        }
    }
}

static WORD rd16(const unsigned char FAR *p)
{
    return (WORD)((WORD)p[0] | ((WORD)p[1] << 8));
}

static unsigned long rd32(const unsigned char FAR *p)
{
    return ((unsigned long)p[0]) |
           ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) |
           ((unsigned long)p[3] << 24);
}

static int file_cat(const char *name, int is_dir)
{
    if (is_dir) return 4;
    if (stri_ends_with(name, ".EXE") || stri_ends_with(name, ".DLL") ||
        stri_ends_with(name, ".DRV") || stri_ends_with(name, ".386") ||
        stri_ends_with(name, ".SYS") || stri_ends_with(name, ".COM")) return 0;
    if (stri_ends_with(name, ".BMP") || stri_ends_with(name, ".ICO") ||
        stri_ends_with(name, ".RLE") || stri_ends_with(name, ".GIF") ||
        stri_ends_with(name, ".PCX")) return 1;
    if (stri_ends_with(name, ".C") || stri_ends_with(name, ".H") ||
        stri_ends_with(name, ".ASM") || stri_ends_with(name, ".DEF") ||
        stri_ends_with(name, ".OBJ")) return 2;
    if (stri_ends_with(name, ".ZIP") || stri_ends_with(name, ".CAB") ||
        stri_ends_with(name, ".RES") || stri_ends_with(name, ".LIB")) return 3;
    if (stri_ends_with(name, ".INI") || stri_ends_with(name, ".BAT") ||
        stri_ends_with(name, ".TXT") || stri_ends_with(name, ".LOG") ||
        stri_ends_with(name, ".CRD") || stri_ends_with(name, ".CAL")) return 5;
    return 6;
}

static COLORREF cat_color(int cat)
{
    switch (cat) {
    case 0: return RGB(0, 148, 220);   /* EXE/DLL cyan-blue */
    case 1: return RGB(204, 68, 176);  /* BMP/media magenta */
    case 2: return RGB(40, 176, 92);   /* Source emerald */
    case 3: return RGB(232, 144, 32);  /* ZIP/archive amber */
    case 4: return RGB(0, 128, 128);   /* Subdir teal */
    case 5: return RGB(192, 176, 56);  /* Docs/INI gold */
    default: return RGB(128, 136, 168);/* Other steel */
    }
}

/* ---------------- IEEE 802.3 CRC-32 & Pure-C89 RFC 1951 Inflate ---------------- */

static void crc32_init(void)
{
    unsigned long i;
    unsigned long c;
    int k;
    if (g_crc_ready) return;
    for (i = 0; i < 256UL; i++) {
        c = i;
        for (k = 0; k < 8; k++) {
            if (c & 1UL) {
                c = 0xEDB88320UL ^ (c >> 1);
            } else {
                c >>= 1;
            }
        }
        g_crc_tab[i] = c;
    }
    g_crc_ready = 1;
}

static void z_emit_byte(ZSTATE *s, unsigned char b)
{
    s->crc = g_crc_tab[(unsigned char)(s->crc ^ (unsigned long)b)] ^ (s->crc >> 8);
    s->win[s->win_pos] = b;
    s->win_pos = (unsigned int)((s->win_pos + 1U) & ZWIN_MASK);
    if (s->out_buf) {
        if (s->out_len < s->out_cap) {
            s->out_buf[s->out_len] = b;
        }
        s->out_len++;
    } else if (s->hf_out != HFILE_ERROR) {
        char ch;
        ch = (char)b;
        _lwrite(s->hf_out, &ch, 1);
        s->out_len++;
    }
}

static unsigned int z_bits(ZSTATE *s, int n)
{
    unsigned int val;
    if (n == 0) {
        return 0;
    }
    while (s->bitcnt < n) {
        if (s->in_pos >= s->in_len) {
            s->err = -1;
            return 0;
        }
        s->bitbuf |= ((unsigned long)s->in_buf[s->in_pos++]) << s->bitcnt;
        s->bitcnt += 8;
    }
    val = (unsigned int)(s->bitbuf & ((1UL << n) - 1UL));
    s->bitbuf >>= n;
    s->bitcnt -= n;
    return val;
}

static int z_construct(ZHUFF *h, const short *lengths, int n)
{
    int len;
    int sym;
    int left;
    int offs[16];

    for (len = 0; len <= 15; len++) {
        h->count[len] = 0;
    }
    for (sym = 0; sym < n; sym++) {
        if (lengths[sym] >= 0 && lengths[sym] <= 15) {
            h->count[lengths[sym]]++;
        }
    }
    if (h->count[0] == n) {
        return 0;
    }
    left = 1;
    for (len = 1; len <= 15; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) {
            return -1;
        }
    }
    offs[1] = 0;
    for (len = 1; len < 15; len++) {
        offs[len + 1] = offs[len] + h->count[len];
    }
    for (sym = 0; sym < n; sym++) {
        if (lengths[sym] != 0) {
            h->symbol[offs[lengths[sym]]++] = sym;
        }
    }
    return left;
}

static int z_decode_sym(ZSTATE *s, const ZHUFF *h)
{
    int len;
    int code;
    int first;
    int index;
    int count;
    int bit;

    code = 0;
    first = 0;
    index = 0;
    for (len = 1; len <= 15; len++) {
        if (s->bitcnt == 0) {
            if (s->in_pos >= s->in_len) {
                s->err = -1;
                return -1;
            }
            s->bitbuf = (unsigned long)s->in_buf[s->in_pos++];
            s->bitcnt = 8;
        }
        bit = (int)(s->bitbuf & 1UL);
        s->bitbuf >>= 1;
        s->bitcnt--;
        code |= bit;
        count = h->count[len];
        if (code - count < first) {
            return h->symbol[index + (code - first)];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s->err = -2;
    return -1;
}

static int z_codes(ZSTATE *s, const ZHUFF *lencode, const ZHUFF *distcode)
{
    static const short lens[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const short lext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const short dists[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const short dext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    int sym;
    unsigned int len;
    unsigned int dist;
    unsigned int k;
    unsigned char b;

    for (;;) {
        sym = z_decode_sym(s, lencode);
        if (sym < 0) return -1;
        if (sym < 256) {
            z_emit_byte(s, (unsigned char)sym);
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -2;
            len = (unsigned int)lens[sym] + z_bits(s, lext[sym]);
            if (s->err) return -1;
            sym = z_decode_sym(s, distcode);
            if (sym < 0 || sym >= 30) return -2;
            dist = (unsigned int)dists[sym] + z_bits(s, dext[sym]);
            if (s->err || dist == 0 || dist > ZWIN_SIZE) return -3;
            for (k = 0; k < len; k++) {
                b = s->win[(unsigned int)((s->win_pos - dist) & ZWIN_MASK)];
                z_emit_byte(s, b);
            }
        }
    }
}

static int z_inflate_fixed(ZSTATE *s)
{
    short lengths[320];
    ZHUFF lencode;
    ZHUFF distcode;
    int sym;

    for (sym = 0; sym < 144; sym++) lengths[sym] = 8;
    for (; sym < 256; sym++) lengths[sym] = 9;
    for (; sym < 280; sym++) lengths[sym] = 7;
    for (; sym < 288; sym++) lengths[sym] = 8;
    z_construct(&lencode, lengths, 288);
    for (sym = 0; sym < 30; sym++) lengths[sym] = 5;
    z_construct(&distcode, lengths, 30);
    return z_codes(s, &lencode, &distcode);
}

static int z_inflate_dynamic(ZSTATE *s)
{
    static const short order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    int nlen;
    int ndist;
    int ncode;
    int idx;
    int sym;
    int rep;
    short len_val;
    short lengths[320];
    ZHUFF lencode;
    ZHUFF distcode;

    nlen = (int)z_bits(s, 5) + 257;
    ndist = (int)z_bits(s, 5) + 1;
    ncode = (int)z_bits(s, 4) + 4;
    if (s->err || nlen > 286 || ndist > 30) {
        return -1;
    }
    for (idx = 0; idx < 19; idx++) {
        lengths[idx] = 0;
    }
    for (idx = 0; idx < ncode; idx++) {
        lengths[order[idx]] = (short)z_bits(s, 3);
    }
    if (s->err || z_construct(&lencode, lengths, 19) != 0) {
        return -2;
    }
    idx = 0;
    while (idx < nlen + ndist) {
        sym = z_decode_sym(s, &lencode);
        if (sym < 0) return -3;
        if (sym < 16) {
            lengths[idx++] = (short)sym;
        } else {
            len_val = 0;
            if (sym == 16) {
                if (idx == 0) return -4;
                len_val = lengths[idx - 1];
                rep = 3 + (int)z_bits(s, 2);
            } else if (sym == 17) {
                rep = 3 + (int)z_bits(s, 3);
            } else {
                rep = 11 + (int)z_bits(s, 7);
            }
            if (s->err || idx + rep > nlen + ndist) return -5;
            while (rep--) {
                lengths[idx++] = len_val;
            }
        }
    }
    if (lengths[256] == 0) {
        return -6;
    }
    if (z_construct(&lencode, lengths, nlen) < 0) {
        return -7;
    }
    if (z_construct(&distcode, lengths + nlen, ndist) < 0) {
        return -8;
    }
    return z_codes(s, &lencode, &distcode);
}

static int z_inflate_stored(ZSTATE *s)
{
    unsigned int len;
    unsigned int nlen;
    unsigned int i;

    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->in_pos + 4 > s->in_len) {
        return -1;
    }
    len = rd16(s->in_buf + s->in_pos);
    nlen = rd16(s->in_buf + s->in_pos + 2);
    s->in_pos += 4;
    if ((len ^ 0xFFFFU) != nlen) {
        return -2;
    }
    if (s->in_pos + len > s->in_len) {
        return -3;
    }
    for (i = 0; i < len; i++) {
        z_emit_byte(s, s->in_buf[s->in_pos++]);
    }
    return 0;
}

static int z_inflate(ZSTATE *s)
{
    int last;
    int type;
    int r;

    crc32_init();
    s->crc = 0xFFFFFFFFUL;
    s->bitbuf = 0;
    s->bitcnt = 0;
    s->win_pos = 0;
    s->out_len = 0;
    s->err = 0;

    do {
        last = (int)z_bits(s, 1);
        type = (int)z_bits(s, 2);
        if (s->err) return -1;
        if (type == 0) {
            r = z_inflate_stored(s);
        } else if (type == 1) {
            r = z_inflate_fixed(s);
        } else if (type == 2) {
            r = z_inflate_dynamic(s);
        } else {
            return -2;
        }
        if (r != 0) return r;
    } while (!last);

    s->crc ^= 0xFFFFFFFFUL;
    return 0;
}

/* ---------------- PKZIP Central Directory Parser ---------------- */

static int zip_load_dir(int p, const char *zip_path)
{
    HFILE hf;
    LONG fsize;
    LONG scan_start;
    unsigned int scan_len;
    unsigned int i;
    int found;
    unsigned long cd_off;
    unsigned int cd_cnt;
    unsigned char hdr[46];
    unsigned int fname_len;
    unsigned int extra_len;
    unsigned int comm_len;
    ZIP_ENT FAR *lpZ;
    int idx;
    char msg[128];

    hf = _lopen(zip_path, OF_READ);
    if (hf == HFILE_ERROR) {
        return 0;
    }
    fsize = _llseek(hf, 0L, 2);
    if (fsize < 22L) {
        _lclose(hf);
        return 0;
    }
    scan_len = (fsize > 2048L) ? 2048U : (unsigned int)fsize;
    scan_start = fsize - (LONG)scan_len;
    _llseek(hf, scan_start, 0);
    scan_len = _lread(hf, g_io_chunk, scan_len);

    found = 0;
    cd_off = 0;
    cd_cnt = 0;
    if (scan_len >= 22) {
        for (i = scan_len - 22; ; i--) {
            if ((unsigned char)g_io_chunk[i] == 0x50 &&
                (unsigned char)g_io_chunk[i + 1] == 0x4B &&
                (unsigned char)g_io_chunk[i + 2] == 0x05 &&
                (unsigned char)g_io_chunk[i + 3] == 0x06) {
                cd_cnt = rd16((unsigned char FAR *)(g_io_chunk + i + 10));
                cd_off = rd32((unsigned char FAR *)(g_io_chunk + i + 16));
                found = 1;
                break;
            }
            if (i == 0) break;
        }
    }
    if (!found) {
        _lclose(hf);
        return 0;
    }

    lpZ = (ZIP_ENT FAR *)GlobalLock(g_hZipEnt[p]);
    if (!lpZ) {
        _lclose(hf);
        return 0;
    }
    _llseek(hf, (LONG)cd_off, 0);
    idx = 0;
    for (i = 0; i < cd_cnt && idx < MAX_ZIP_ENT; i++) {
        if (_lread(hf, hdr, 46) != 46) break;
        if (hdr[0] != 0x50 || hdr[1] != 0x4B || hdr[2] != 0x01 || hdr[3] != 0x02) break;
        lpZ[idx].method = rd16(hdr + 10);
        lpZ[idx].crc = rd32(hdr + 16);
        lpZ[idx].comp_size = rd32(hdr + 20);
        lpZ[idx].uncomp_size = rd32(hdr + 24);
        fname_len = rd16(hdr + 28);
        extra_len = rd16(hdr + 30);
        comm_len = rd16(hdr + 32);
        lpZ[idx].lfh_off = rd32(hdr + 42);
        {
            unsigned int rn;
            rn = (fname_len > 63) ? 63U : fname_len;
            _lread(hf, lpZ[idx].name, rn);
            lpZ[idx].name[rn] = 0;
            if (fname_len > rn) {
                _llseek(hf, (LONG)(fname_len - rn), 1);
            }
            lpZ[idx].is_dir = (rn > 0 && (lpZ[idx].name[rn - 1] == '/' || lpZ[idx].name[rn - 1] == '\\')) ? 1 : 0;
        }
        if (extra_len || comm_len) {
            _llseek(hf, (LONG)(extra_len + comm_len), 1);
        }
        idx++;
    }
    GlobalUnlock(g_hZipEnt[p]);
    _lclose(hf);

    g_pane[p].in_zip = 1;
    lstrcpyn(g_pane[p].zip_path, zip_path, sizeof(g_pane[p].zip_path));
    g_pane[p].zip_count = idx;
    wsprintf(msg, "ZIP opened: %s (%d entries)", (LPSTR)zip_path, idx);
    set_status(msg);
    return 1;
}

static int zip_extract_entry(const char *zip_path, const ZIP_ENT FAR *ze,
                             unsigned char FAR *out_buf, unsigned long out_cap,
                             const char *out_file, unsigned long *out_bytes, int *crc_ok)
{
    HFILE hf;
    unsigned char lfh[30];
    unsigned int fname_len;
    unsigned int extra_len;
    unsigned long data_off;
    unsigned char FAR *lpIn;
    unsigned char FAR *lpWin;
    unsigned long got_tot;
    UINT got;
    UINT to_read;
    ZSTATE zs;
    int rc;
    unsigned long i;

    *out_bytes = 0;
    *crc_ok = 0;
    if (ze->is_dir) {
        return -1;
    }
    if (ze->comp_size > 65000UL) {
        return -2;
    }

    hf = _lopen(zip_path, OF_READ);
    if (hf == HFILE_ERROR) {
        return -3;
    }
    _llseek(hf, (LONG)ze->lfh_off, 0);
    if (_lread(hf, lfh, 30) != 30 ||
        lfh[0] != 0x50 || lfh[1] != 0x4B || lfh[2] != 0x03 || lfh[3] != 0x04) {
        _lclose(hf);
        return -4;
    }
    fname_len = rd16(lfh + 26);
    extra_len = rd16(lfh + 28);
    data_off = ze->lfh_off + 30UL + (unsigned long)fname_len + (unsigned long)extra_len;
    _llseek(hf, (LONG)data_off, 0);

    lpIn = (unsigned char FAR *)GlobalLock(g_hZIn);
    lpWin = (unsigned char FAR *)GlobalLock(g_hZWin);
    if (!lpIn || !lpWin) {
        if (lpIn) GlobalUnlock(g_hZIn);
        if (lpWin) GlobalUnlock(g_hZWin);
        _lclose(hf);
        return -5;
    }
    got_tot = 0;
    while (got_tot < ze->comp_size) {
        to_read = (UINT)((ze->comp_size - got_tot > sizeof(g_io_chunk)) ?
                         sizeof(g_io_chunk) : (ze->comp_size - got_tot));
        got = _lread(hf, g_io_chunk, to_read);
        if (got == 0 || got == (UINT)HFILE_ERROR) break;
        for (i = 0; i < (unsigned long)got; i++) {
            lpIn[got_tot + i] = (unsigned char)g_io_chunk[i];
        }
        got_tot += (unsigned long)got;
    }
    _lclose(hf);

    zs.in_buf = lpIn;
    zs.in_len = got_tot;
    zs.in_pos = 0;
    zs.win = lpWin;
    zs.out_buf = out_buf;
    zs.out_cap = out_cap;
    zs.out_len = 0;
    zs.hf_out = HFILE_ERROR;
    if (!out_buf && out_file) {
        zs.hf_out = _lcreat(out_file, 0);
        if (zs.hf_out == HFILE_ERROR) {
            GlobalUnlock(g_hZIn);
            GlobalUnlock(g_hZWin);
            return -6;
        }
    }

    if (ze->method == 0) {
        crc32_init();
        zs.crc = 0xFFFFFFFFUL;
        zs.win_pos = 0;
        for (i = 0; i < got_tot; i++) {
            z_emit_byte(&zs, lpIn[i]);
        }
        zs.crc ^= 0xFFFFFFFFUL;
        rc = 0;
    } else if (ze->method == 8) {
        rc = z_inflate(&zs);
    } else {
        rc = -7;
    }

    if (zs.hf_out != HFILE_ERROR) {
        _lclose(zs.hf_out);
    }
    GlobalUnlock(g_hZIn);
    GlobalUnlock(g_hZWin);

    *out_bytes = zs.out_len;
    *crc_ok = (rc == 0 && zs.crc == ze->crc) ? 1 : 0;
    return rc;
}

/* ---------------- Pane Population & Preview ---------------- */

static void refresh_pane(int p)
{
    DIR_ENT FAR *lpD;
    ZIP_ENT FAR *lpZ;
    struct find_t ft;
    char pattern[140];
    char row[96];
    int n;
    int i;
    unsigned rc;

    SendMessage(g_hList[p], WM_SETREDRAW, FALSE, 0);
    SendMessage(g_hList[p], LB_RESETCONTENT, 0, 0);
    lpD = (DIR_ENT FAR *)GlobalLock(g_hDirEnt[p]);
    if (!lpD) {
        SendMessage(g_hList[p], WM_SETREDRAW, TRUE, 0);
        return;
    }
    n = 0;

    if (g_pane[p].in_zip) {
        SetWindowText(g_hPath[p], g_pane[p].zip_path);
        lstrcpy(lpD[n].name, "..");
        lpD[n].size = 0;
        lpD[n].is_dir = 1;
        lpD[n].is_zip_up = 1;
        lpD[n].zip_idx = -1;
        SendMessage(g_hList[p], LB_ADDSTRING, 0, (LPARAM)(LPSTR)"[EXIT ZIP] ..");
        n++;

        lpZ = (ZIP_ENT FAR *)GlobalLock(g_hZipEnt[p]);
        if (lpZ) {
            for (i = 0; i < g_pane[p].zip_count && n < MAX_ENTRIES; i++) {
                lstrcpyn(lpD[n].name, lpZ[i].name, sizeof(lpD[n].name));
                lpD[n].size = lpZ[i].uncomp_size;
                lpD[n].is_dir = lpZ[i].is_dir;
                lpD[n].is_zip_up = 0;
                lpD[n].zip_idx = i;
                wsprintf(row, "%s %-22s %6lu %s",
                         (LPSTR)(lpZ[i].is_dir ? "[D]" : "[Z]"),
                         (LPSTR)lpZ[i].name,
                         lpZ[i].uncomp_size,
                         (LPSTR)(lpZ[i].method == 8 ? "DEF" : (lpZ[i].method == 0 ? "STR" : "???")));
                SendMessage(g_hList[p], LB_ADDSTRING, 0, (LPARAM)(LPSTR)row);
                n++;
            }
            GlobalUnlock(g_hZipEnt[p]);
        }
    } else {
        norm_dir(g_pane[p].dir);
        SetWindowText(g_hPath[p], g_pane[p].dir);
        join_path(pattern, sizeof(pattern), g_pane[p].dir, "*.*");

        rc = _dos_findfirst(pattern, _A_SUBDIR | _A_RDONLY | _A_ARCH | _A_NORMAL, &ft);
        while (rc == 0 && n < MAX_ENTRIES) {
            if (ft.name[0] == '.' && ft.name[1] == 0) {
                rc = _dos_findnext(&ft);
                continue;
            }
            if (ft.attrib & _A_SUBDIR) {
                lstrcpyn(lpD[n].name, ft.name, sizeof(lpD[n].name));
                lpD[n].size = 0;
                lpD[n].is_dir = 1;
                lpD[n].is_zip_up = 0;
                lpD[n].zip_idx = -1;
                wsprintf(row, "[DIR]  %-14s", (LPSTR)ft.name);
                SendMessage(g_hList[p], LB_ADDSTRING, 0, (LPARAM)(LPSTR)row);
                n++;
            }
            rc = _dos_findnext(&ft);
        }

        rc = _dos_findfirst(pattern, _A_RDONLY | _A_ARCH | _A_NORMAL, &ft);
        while (rc == 0 && n < MAX_ENTRIES) {
            if (!(ft.attrib & _A_SUBDIR)) {
                lstrcpyn(lpD[n].name, ft.name, sizeof(lpD[n].name));
                lpD[n].size = (unsigned long)ft.size;
                lpD[n].is_dir = 0;
                lpD[n].is_zip_up = 0;
                lpD[n].zip_idx = -1;
                wsprintf(row, "%-14s %9lu%s",
                         (LPSTR)ft.name,
                         (unsigned long)ft.size,
                         (LPSTR)(stri_ends_with(ft.name, ".ZIP") ? " <ZIP>" : ""));
                SendMessage(g_hList[p], LB_ADDSTRING, 0, (LPARAM)(LPSTR)row);
                n++;
            }
            rc = _dos_findnext(&ft);
        }
    }

    g_pane[p].count = n;
    GlobalUnlock(g_hDirEnt[p]);
    SendMessage(g_hList[p], WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_hList[p], NULL, TRUE);
}

static int is_text_ext(const char *name)
{
    return stri_ends_with(name, ".TXT") || stri_ends_with(name, ".C") ||
           stri_ends_with(name, ".H") || stri_ends_with(name, ".DEF") ||
           stri_ends_with(name, ".BAT") || stri_ends_with(name, ".INI") ||
           stri_ends_with(name, ".LOG") || stri_ends_with(name, ".ASM") ||
           stri_ends_with(name, ".MD") || stri_ends_with(name, ".CSV");
}

static void decide_preview_type(const char *name, unsigned char FAR *buf, unsigned long len)
{
    int is_bmp;
    is_bmp = (len >= 54UL && buf[0] == 'B' && buf[1] == 'M');
    if (g_prev_mode == PMODE_BMP) {
        g_prev_type = is_bmp ? PTYPE_BMP : PTYPE_HEX;
    } else if (g_prev_mode == PMODE_HEX) {
        g_prev_type = PTYPE_HEX;
    } else if (g_prev_mode == PMODE_TEXT) {
        g_prev_type = PTYPE_TEXT;
    } else {
        if (is_bmp) {
            g_prev_type = PTYPE_BMP;
        } else if (is_text_ext(name)) {
            g_prev_type = PTYPE_TEXT;
        } else {
            g_prev_type = PTYPE_HEX;
        }
    }
}

static void update_preview(void)
{
    int sel;
    DIR_ENT FAR *lpD;
    ZIP_ENT FAR *lpZ;
    unsigned char FAR *lpP;
    char full[148];
    char entry_name[64];
    int is_dir;
    int is_zip_up;
    int zip_idx;
    unsigned long out_b;
    int crc_ok;
    int rc;
    HFILE hf;
    UINT got;
    UINT to_read;
    unsigned long i;

    sel = (int)SendMessage(g_hList[g_active], LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel < 0 || sel >= g_pane[g_active].count) {
        return;
    }
    lpD = (DIR_ENT FAR *)GlobalLock(g_hDirEnt[g_active]);
    if (!lpD) return;
    lstrcpyn(entry_name, lpD[sel].name, sizeof(entry_name));
    is_dir = lpD[sel].is_dir;
    is_zip_up = lpD[sel].is_zip_up;
    zip_idx = lpD[sel].zip_idx;
    GlobalUnlock(g_hDirEnt[g_active]);

    if (is_dir || is_zip_up) {
        g_prev_type = PTYPE_NONE;
        wsprintf(g_prev_label, "Directory: %s", (LPSTR)entry_name);
        InvalidateRect(g_hWnd, &g_rcPrev, TRUE);
        return;
    }

    lpP = (unsigned char FAR *)GlobalLock(g_hPrevBuf);
    if (!lpP) return;
    g_prev_len = 0;

    if (g_pane[g_active].in_zip && zip_idx >= 0) {
        lpZ = (ZIP_ENT FAR *)GlobalLock(g_hZipEnt[g_active]);
        if (lpZ) {
            lstrcpyn(entry_name, lpZ[zip_idx].name, sizeof(entry_name));
            rc = zip_extract_entry(g_pane[g_active].zip_path, &lpZ[zip_idx],
                                   lpP, PREV_RAW_CAP, NULL, &out_b, &crc_ok);
            GlobalUnlock(g_hZipEnt[g_active]);
            if (rc == 0) {
                g_prev_len = (out_b < PREV_RAW_CAP) ? out_b : PREV_RAW_CAP;
                decide_preview_type(entry_name, lpP, g_prev_len);
                wsprintf(g_prev_label, "ZIP Preview: %s (%lu B, CRC %s)",
                         (LPSTR)entry_name, out_b, (LPSTR)(crc_ok ? "OK" : "BAD"));
            } else {
                g_prev_type = PTYPE_NONE;
                wsprintf(g_prev_label, "ZIP Preview error %d on %s", rc, (LPSTR)entry_name);
            }
        }
    } else {
        join_path(full, sizeof(full), g_pane[g_active].dir, entry_name);
        hf = _lopen(full, OF_READ);
        if (hf != HFILE_ERROR) {
            while (g_prev_len < PREV_RAW_CAP) {
                to_read = (UINT)((PREV_RAW_CAP - g_prev_len > sizeof(g_io_chunk)) ?
                                 sizeof(g_io_chunk) : (PREV_RAW_CAP - g_prev_len));
                got = _lread(hf, g_io_chunk, to_read);
                if (got == 0 || got == (UINT)HFILE_ERROR) break;
                for (i = 0; i < (unsigned long)got; i++) {
                    lpP[g_prev_len + i] = (unsigned char)g_io_chunk[i];
                }
                g_prev_len += (unsigned long)got;
            }
            _lclose(hf);
            decide_preview_type(entry_name, lpP, g_prev_len);
            wsprintf(g_prev_label, "%s (%lu B loaded%s)",
                     (LPSTR)full, g_prev_len,
                     (LPSTR)(g_prev_type == PTYPE_BMP ? ", BMP" :
                             (g_prev_type == PTYPE_TEXT ? ", Text" : ", Hex")));
        } else {
            g_prev_type = PTYPE_NONE;
            wsprintf(g_prev_label, "Cannot read %s", (LPSTR)full);
        }
    }
    GlobalUnlock(g_hPrevBuf);
    InvalidateRect(g_hWnd, &g_rcPrev, TRUE);
}

/* ---------------- 256-Color Disk-Usage Treemap ---------------- */

static unsigned long subdir_size(const char *dir)
{
    struct find_t ft;
    char pat[148];
    unsigned long sum;
    unsigned rc;
    int seen;

    sum = 0;
    seen = 0;
    join_path(pat, sizeof(pat), dir, "*.*");
    rc = _dos_findfirst(pat, _A_RDONLY | _A_ARCH | _A_NORMAL, &ft);
    while (rc == 0 && seen < 128) {
        if (!(ft.attrib & _A_SUBDIR)) {
            sum += (unsigned long)ft.size;
        }
        seen++;
        rc = _dos_findnext(&ft);
    }
    return sum;
}

static void layout_tmap_rec(TMAP_NODE FAR *nodes, int l, int r, RECT rc, int horiz)
{
    unsigned long total;
    unsigned long acc;
    int i;
    int split;
    RECT a;
    RECT b;
    int w;
    int h;

    if (l >= r) {
        return;
    }
    if (l + 1 == r) {
        nodes[l].rc = rc;
        return;
    }
    total = 0;
    for (i = l; i < r; i++) {
        total += nodes[i].size;
    }
    if (total == 0) {
        nodes[l].rc = rc;
        return;
    }
    acc = 0;
    split = l;
    for (i = l; i < r - 1; i++) {
        acc += nodes[i].size;
        split = i + 1;
        if (acc * 2UL >= total) {
            break;
        }
    }
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w >= h) {
        horiz = 1;
    } else {
        horiz = 0;
    }
    a = rc;
    b = rc;
    if (horiz) {
        int aw = (int)((acc * (unsigned long)w) / total);
        if (aw < 2) aw = 2;
        if (aw > w - 2) aw = w - 2;
        a.right = rc.left + aw;
        b.left = a.right;
    } else {
        int ah = (int)((acc * (unsigned long)h) / total);
        if (ah < 2) ah = 2;
        if (ah > h - 2) ah = h - 2;
        a.bottom = rc.top + ah;
        b.top = a.bottom;
    }
    layout_tmap_rec(nodes, l, split, a, !horiz);
    layout_tmap_rec(nodes, split, r, b, !horiz);
}

static void build_treemap(void)
{
    TMAP_NODE FAR *nodes;
    DIR_ENT FAR *lpD;
    struct diskfree_t df;
    unsigned drv;
    int i;
    int j;
    int n;
    char sub[148];
    unsigned long sz;
    TMAP_NODE tmp;
    char msg[128];

    nodes = (TMAP_NODE FAR *)GlobalLock(g_hTmap);
    lpD = (DIR_ENT FAR *)GlobalLock(g_hDirEnt[g_active]);
    if (!nodes || !lpD) {
        if (nodes) GlobalUnlock(g_hTmap);
        if (lpD) GlobalUnlock(g_hDirEnt[g_active]);
        return;
    }

    drv = (unsigned)(to_upper_ch(g_pane[g_active].dir[0]) - 'A' + 1);
    g_disk_total_mb = 0;
    g_disk_free_mb = 0;
    if (drv >= 1 && drv <= 26 && _dos_getdiskfree(drv, &df) == 0) {
        unsigned long bpc = (unsigned long)df.sectors_per_cluster * (unsigned long)df.bytes_per_sector;
        unsigned long t_kb = ((unsigned long)df.total_clusters * (bpc >> 8)) >> 2;
        unsigned long f_kb = ((unsigned long)df.avail_clusters * (bpc >> 8)) >> 2;
        g_disk_total_mb = t_kb >> 10;
        g_disk_free_mb = f_kb >> 10;
    }

    n = 0;
    g_tmap_total = 0;
    for (i = 0; i < g_pane[g_active].count && n < MAX_TMAP_NODE; i++) {
        char ent_name[20];
        if (lpD[i].is_zip_up || (lpD[i].name[0] == '.' && lpD[i].name[1] == '.')) {
            continue;
        }
        lstrcpyn(ent_name, lpD[i].name, sizeof(ent_name));
        ent_name[sizeof(ent_name) - 1] = 0;
        if (lpD[i].is_dir && !g_pane[g_active].in_zip) {
            join_path(sub, sizeof(sub), g_pane[g_active].dir, ent_name);
            sz = subdir_size(sub);
            if (sz == 0) sz = 1;
        } else {
            sz = lpD[i].size;
            if (sz == 0) sz = 1;
        }
        lstrcpyn(nodes[n].name, lpD[i].name, sizeof(nodes[n].name));
        nodes[n].size = sz;
        nodes[n].cat = (unsigned char)file_cat(ent_name, lpD[i].is_dir);
        g_tmap_total += sz;
        n++;
    }
    GlobalUnlock(g_hDirEnt[g_active]);

    /* Sort descending by size for clean treemap proportions */
    for (i = 0; i < n; i++) {
        for (j = i + 1; j < n; j++) {
            if (nodes[j].size > nodes[i].size) {
                tmp = nodes[i];
                nodes[i] = nodes[j];
                nodes[j] = tmp;
            }
        }
    }

    g_tmap_count = n;
    g_tmap_sel = -1;
    layout_tmap_rec(nodes, 0, n, g_rcTmap, 1);
    GlobalUnlock(g_hTmap);
    wsprintf(msg, "Treemap: %s | %d items | %lu KB | Drive %lu/%lu MB free",
             (LPSTR)g_pane[g_active].dir, n, g_tmap_total >> 10, g_disk_free_mb, g_disk_total_mb);
    set_status(msg);
}

static void draw_preview(HDC hdc)
{
    HBRUSH hBr;
    HFONT hOldF;
    unsigned char FAR *lpP;
    RECT inner;
    int y;
    int r;
    int c;
    int p;
    char line[96];

    hBr = CreateSolidBrush(RGB(24, 28, 36));
    FillRect(hdc, &g_rcPrev, hBr);
    DeleteObject(hBr);
    DrawFocusRect(hdc, &g_rcPrev);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(192, 232, 255));
    hOldF = (HFONT)SelectObject(hdc, g_hFixed);
    TextOut(hdc, g_rcPrev.left + 8, g_rcPrev.top + 4, g_prev_label, lstrlen(g_prev_label));

    inner.left = g_rcPrev.left + 8;
    inner.top = g_rcPrev.top + 22;
    inner.right = g_rcPrev.right - 8;
    inner.bottom = g_rcPrev.bottom - 6;

    lpP = (unsigned char FAR *)GlobalLock(g_hPrevBuf);
    if (!lpP || g_prev_len == 0) {
        if (lpP) GlobalUnlock(g_hPrevBuf);
        SelectObject(hdc, hOldF);
        return;
    }

    if (g_prev_type == PTYPE_BMP && g_prev_len >= 54UL && lpP[0] == 'B' && lpP[1] == 'M') {
        DWORD bfOffBits;
        BITMAPINFO FAR *bmi;
        long bw;
        long bh;
        WORD bpp;
        int iw;
        int ih;
        int dw;
        int dh;
        int dx;
        int dy;

        bfOffBits = rd32(lpP + 10);
        bmi = (BITMAPINFO FAR *)(lpP + 14);
        bw = (long)rd32(lpP + 18);
        bh = (long)rd32(lpP + 22);
        if (bh < 0) bh = -bh;
        bpp = rd16(lpP + 28);
        if (bw > 0 && bh > 0 && bfOffBits < g_prev_len) {
            iw = inner.right - inner.left - 180;
            ih = inner.bottom - inner.top;
            if (iw < 60) iw = inner.right - inner.left;
            dw = (int)bw;
            dh = (int)bh;
            if (dw > iw) { dh = (int)(((long)dh * iw) / dw); dw = iw; }
            if (dh > ih) { dw = (int)(((long)dw * ih) / dh); dh = ih; }
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
            dx = inner.left;
            dy = inner.top + (ih - dh) / 2;
            SetStretchBltMode(hdc, COLORONCOLOR);
            StretchDIBits(hdc, dx, dy, dw, dh,
                          0, 0, (int)bw, (int)bh,
                          lpP + bfOffBits, bmi, DIB_RGB_COLORS, SRCCOPY);
            wsprintf(line, "%ld x %ld  %u-bit DIB", bw, bh, bpp);
            SetTextColor(hdc, RGB(255, 255, 160));
            TextOut(hdc, dx + dw + 12, inner.top + 8, line, lstrlen(line));
            wsprintf(line, "Pixel offset: 0x%lX", bfOffBits);
            SetTextColor(hdc, RGB(192, 224, 192));
            TextOut(hdc, dx + dw + 12, inner.top + 26, line, lstrlen(line));
        }
    } else if (g_prev_type == PTYPE_TEXT) {
        unsigned long pos;
        int lp;
        SetTextColor(hdc, RGB(160, 255, 192));
        y = inner.top;
        pos = 0;
        while (pos < g_prev_len && y + 14 <= inner.bottom) {
            lp = 0;
            while (pos < g_prev_len && lp < 86) {
                unsigned char ch = lpP[pos++];
                if (ch == '\r') continue;
                if (ch == '\n') break;
                line[lp++] = (ch >= 32 && ch < 127) ? (char)ch : ' ';
            }
            line[lp] = 0;
            TextOut(hdc, inner.left, y, line, lp);
            y += 14;
        }
    } else if (g_prev_type == PTYPE_HEX) {
        SetTextColor(hdc, RGB(224, 224, 224));
        y = inner.top;
        for (r = 0; r < 8 && y + 14 <= inner.bottom; r++) {
            unsigned long off = (unsigned long)r * 16UL;
            if (off >= g_prev_len) break;
            p = wsprintf(line, "%04lX: ", off);
            for (c = 0; c < 16 && off + (unsigned long)c < g_prev_len; c++) {
                p += wsprintf(line + p, "%02X ", (int)lpP[off + (unsigned long)c]);
            }
            while (c < 16) {
                p += wsprintf(line + p, "   ");
                c++;
            }
            line[p++] = ' ';
            for (c = 0; c < 16 && off + (unsigned long)c < g_prev_len; c++) {
                unsigned char ch = lpP[off + (unsigned long)c];
                line[p++] = (ch >= 32 && ch < 127) ? (char)ch : '.';
            }
            line[p] = 0;
            TextOut(hdc, inner.left, y, line, p);
            y += 14;
        }
    }
    GlobalUnlock(g_hPrevBuf);
    SelectObject(hdc, hOldF);
}

static void draw_treemap(HDC hdc)
{
    TMAP_NODE FAR *nodes;
    HBRUSH hBr;
    HPEN hPen;
    HPEN hOldPen;
    HFONT hOldF;
    int i;
    int w;
    int h;
    char lbl[40];

    hBr = CreateSolidBrush(RGB(16, 20, 28));
    FillRect(hdc, &g_rcTmap, hBr);
    DeleteObject(hBr);

    nodes = (TMAP_NODE FAR *)GlobalLock(g_hTmap);
    if (!nodes) return;
    hOldF = (HFONT)SelectObject(hdc, g_hSmall);
    hPen = CreatePen(PS_SOLID, 1, RGB(240, 240, 240));
    hOldPen = (HPEN)SelectObject(hdc, hPen);
    SetBkMode(hdc, TRANSPARENT);

    for (i = 0; i < g_tmap_count; i++) {
        w = nodes[i].rc.right - nodes[i].rc.left;
        h = nodes[i].rc.bottom - nodes[i].rc.top;
        if (w < 2 || h < 2) continue;
        hBr = CreateSolidBrush(cat_color(nodes[i].cat));
        FillRect(hdc, &nodes[i].rc, hBr);
        DeleteObject(hBr);
        Rectangle(hdc, nodes[i].rc.left, nodes[i].rc.top, nodes[i].rc.right, nodes[i].rc.bottom);
        if (i == g_tmap_sel) {
            DrawFocusRect(hdc, &nodes[i].rc);
        }
        if (w >= 46 && h >= 16) {
            SetTextColor(hdc, RGB(255, 255, 255));
            lstrcpyn(lbl, nodes[i].name, sizeof(lbl));
            TextOut(hdc, nodes[i].rc.left + 4, nodes[i].rc.top + 3, lbl, lstrlen(lbl));
            if (h >= 32) {
                wsprintf(lbl, "%luK", nodes[i].size >> 10);
                if (nodes[i].size < 1024UL) wsprintf(lbl, "%luB", nodes[i].size);
                SetTextColor(hdc, RGB(255, 255, 192));
                TextOut(hdc, nodes[i].rc.left + 4, nodes[i].rc.top + 17, lbl, lstrlen(lbl));
            }
        }
    }
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);
    SelectObject(hdc, hOldF);
    GlobalUnlock(g_hTmap);
}

/* ---------------- File Ops ---------------- */

static void do_activate_entry(int p)
{
    int sel;
    DIR_ENT FAR *lpD;
    char name[64];
    char full[148];
    int is_dir;
    int is_zip_up;

    sel = (int)SendMessage(g_hList[p], LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel < 0 || sel >= g_pane[p].count) return;
    lpD = (DIR_ENT FAR *)GlobalLock(g_hDirEnt[p]);
    if (!lpD) return;
    lstrcpyn(name, lpD[sel].name, sizeof(name));
    is_dir = lpD[sel].is_dir;
    is_zip_up = lpD[sel].is_zip_up;
    GlobalUnlock(g_hDirEnt[p]);

    if (is_zip_up) {
        g_pane[p].in_zip = 0;
        refresh_pane(p);
        set_status("Exited ZIP archive");
        return;
    }
    if (g_pane[p].in_zip) {
        update_preview();
        return;
    }
    if (is_dir) {
        if (name[0] == '.' && name[1] == '.') {
            dir_go_up(g_pane[p].dir);
        } else {
            join_path(full, sizeof(full), g_pane[p].dir, name);
            lstrcpyn(g_pane[p].dir, full, sizeof(g_pane[p].dir));
        }
        refresh_pane(p);
        return;
    }
    join_path(full, sizeof(full), g_pane[p].dir, name);
    if (stri_ends_with(name, ".ZIP")) {
        if (zip_load_dir(p, full)) {
            refresh_pane(p);
        } else {
            set_status("Not a valid PKZIP archive");
        }
    } else if (stri_ends_with(name, ".EXE")) {
        WinExec(full, SW_SHOWNORMAL);
    } else {
        update_preview();
    }
}

static void do_copy_or_extract(void)
{
    int src;
    int dst;
    int sel;
    DIR_ENT FAR *lpD;
    ZIP_ENT FAR *lpZ;
    char name[64];
    char spath[148];
    char dpath[148];
    int is_dir;
    int is_zip_up;
    int zip_idx;
    unsigned long out_b;
    int crc_ok;
    int rc;
    HFILE hIn;
    HFILE hOut;
    UINT got;
    unsigned long total;
    char msg[144];

    src = g_active;
    dst = 1 - g_active;
    if (g_pane[dst].in_zip) {
        set_status("Cannot copy/extract into a ZIP archive");
        return;
    }
    sel = (int)SendMessage(g_hList[src], LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel < 0 || sel >= g_pane[src].count) return;
    lpD = (DIR_ENT FAR *)GlobalLock(g_hDirEnt[src]);
    if (!lpD) return;
    lstrcpyn(name, lpD[sel].name, sizeof(name));
    is_dir = lpD[sel].is_dir;
    is_zip_up = lpD[sel].is_zip_up;
    zip_idx = lpD[sel].zip_idx;
    GlobalUnlock(g_hDirEnt[src]);
    if (is_dir || is_zip_up) {
        set_status("Select a file (not directory) to copy/extract");
        return;
    }

    if (g_pane[src].in_zip && zip_idx >= 0) {
        /* Strip any folder prefix for flat 8.3 DOS output */
        char FAR *base;
        char FAR *q;
        char base_near[64];
        lpZ = (ZIP_ENT FAR *)GlobalLock(g_hZipEnt[src]);
        if (!lpZ) return;
        base = lpZ[zip_idx].name;
        for (q = base; *q; q++) {
            if (*q == '/' || *q == '\\') base = q + 1;
        }
        lstrcpyn(base_near, base, sizeof(base_near));
        base_near[sizeof(base_near) - 1] = 0;
        join_path(dpath, sizeof(dpath), g_pane[dst].dir, base_near);
        rc = zip_extract_entry(g_pane[src].zip_path, &lpZ[zip_idx], NULL, 0, dpath, &out_b, &crc_ok);
        GlobalUnlock(g_hZipEnt[src]);
        if (rc == 0) {
            wsprintf(msg, "Extracted %s (%lu B, CRC %s)", (LPSTR)dpath, out_b, (LPSTR)(crc_ok ? "OK" : "MISMATCH"));
            refresh_pane(dst);
        } else {
            wsprintf(msg, "ZIP extract failed (err=%d)", rc);
        }
        set_status(msg);
        return;
    }

    join_path(spath, sizeof(spath), g_pane[src].dir, name);
    join_path(dpath, sizeof(dpath), g_pane[dst].dir, name);
    if (lstrcmpi(spath, dpath) == 0) {
        set_status("Source and destination are identical");
        return;
    }
    hIn = _lopen(spath, OF_READ);
    if (hIn == HFILE_ERROR) {
        set_status("Copy failed: cannot open source");
        return;
    }
    hOut = _lcreat(dpath, 0);
    if (hOut == HFILE_ERROR) {
        _lclose(hIn);
        set_status("Copy failed: cannot create destination");
        return;
    }
    total = 0;
    while ((got = _lread(hIn, g_io_chunk, sizeof(g_io_chunk))) > 0 && got != (UINT)HFILE_ERROR) {
        _lwrite(hOut, g_io_chunk, got);
        total += (unsigned long)got;
    }
    _lclose(hIn);
    _lclose(hOut);
    wsprintf(msg, "Copied %s -> %s (%lu B)", (LPSTR)name, (LPSTR)g_pane[dst].dir, total);
    refresh_pane(dst);
    set_status(msg);
}

static void do_delete(void)
{
    int sel;
    DIR_ENT FAR *lpD;
    char name[64];
    char full[148];
    OFSTRUCT of;
    int is_dir;
    char msg[144];

    if (g_pane[g_active].in_zip) {
        set_status("ZIP archive is read-only");
        return;
    }
    sel = (int)SendMessage(g_hList[g_active], LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel < 0 || sel >= g_pane[g_active].count) return;
    lpD = (DIR_ENT FAR *)GlobalLock(g_hDirEnt[g_active]);
    if (!lpD) return;
    lstrcpyn(name, lpD[sel].name, sizeof(name));
    is_dir = lpD[sel].is_dir;
    GlobalUnlock(g_hDirEnt[g_active]);
    if (is_dir) {
        set_status("Select a file to delete");
        return;
    }
    join_path(full, sizeof(full), g_pane[g_active].dir, name);
    wsprintf(msg, "Delete %s?", (LPSTR)full);
    if (MessageBox(g_hWnd, msg, "WinFil92 Confirm Delete", MB_YESNO | MB_ICONQUESTION) == IDYES) {
        if (OpenFile(full, &of, OF_DELETE) != HFILE_ERROR) {
            refresh_pane(g_active);
            wsprintf(msg, "Deleted %s", (LPSTR)full);
        } else {
            wsprintf(msg, "Delete failed: %s", (LPSTR)full);
        }
        set_status(msg);
    }
}

static void layout_controls(HWND hWnd)
{
    RECT rc;
    int w;
    int h;
    int mid;
    int list_h;
    int prev_h;
    int vis;

    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 400) w = 400;
    if (h < 280) h = 280;

    prev_h = 148;
    list_h = h - 56 - prev_h - 24;
    if (list_h < 90) list_h = 90;
    mid = w / 2;

    g_rcTmap.left = 8;
    g_rcTmap.top = 34;
    g_rcTmap.right = w - 8;
    g_rcTmap.bottom = h - 24;

    g_rcPrev.left = 8;
    g_rcPrev.top = 56 + list_h + 4;
    g_rcPrev.right = w - 8;
    g_rcPrev.bottom = h - 24;

    vis = g_show_tmap ? SW_HIDE : SW_SHOW;
    if (g_hPath[0]) {
        MoveWindow(g_hPath[0], 8, 32, mid - 12, 20, TRUE);
        ShowWindow(g_hPath[0], vis);
    }
    if (g_hPath[1]) {
        MoveWindow(g_hPath[1], mid + 4, 32, w - mid - 12, 20, TRUE);
        ShowWindow(g_hPath[1], vis);
    }
    if (g_hList[0]) {
        MoveWindow(g_hList[0], 8, 54, mid - 12, list_h, TRUE);
        ShowWindow(g_hList[0], vis);
    }
    if (g_hList[1]) {
        MoveWindow(g_hList[1], mid + 4, 54, w - mid - 12, list_h, TRUE);
        ShowWindow(g_hList[1], vis);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    RECT bar;
    HBRUSH hBr;
    int id;
    int code;
    int x;
    int y;
    int i;
    TMAP_NODE FAR *nodes;
    char msgbuf[144];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        CreateWindow("BUTTON", "Copy",    WS_CHILD | WS_VISIBLE, 8,   5, 48, 22, hWnd, (HMENU)ID_BTN_COPY, g_hInst, NULL);
        CreateWindow("BUTTON", "Del",     WS_CHILD | WS_VISIBLE, 58,  5, 38, 22, hWnd, (HMENU)ID_BTN_DEL,  g_hInst, NULL);
        CreateWindow("BUTTON", "Up",      WS_CHILD | WS_VISIBLE, 98,  5, 34, 22, hWnd, (HMENU)ID_BTN_UP,   g_hInst, NULL);
        CreateWindow("BUTTON", "C:\\",    WS_CHILD | WS_VISIBLE, 134, 5, 36, 22, hWnd, (HMENU)ID_BTN_DRVC, g_hInst, NULL);
        CreateWindow("BUTTON", "D:\\",    WS_CHILD | WS_VISIBLE, 172, 5, 36, 22, hWnd, (HMENU)ID_BTN_DRVD, g_hInst, NULL);
        CreateWindow("BUTTON", "Refr",    WS_CHILD | WS_VISIBLE, 210, 5, 44, 22, hWnd, (HMENU)ID_BTN_REFR, g_hInst, NULL);
        CreateWindow("BUTTON", "ZIP Open",WS_CHILD | WS_VISIBLE, 258, 5, 72, 22, hWnd, (HMENU)ID_BTN_ZIP,  g_hInst, NULL);
        CreateWindow("BUTTON", "Extract", WS_CHILD | WS_VISIBLE, 332, 5, 64, 22, hWnd, (HMENU)ID_BTN_EXTR, g_hInst, NULL);
        CreateWindow("BUTTON", "Preview", WS_CHILD | WS_VISIBLE, 400, 5, 64, 22, hWnd, (HMENU)ID_BTN_PREV, g_hInst, NULL);
        CreateWindow("BUTTON", "Treemap", WS_CHILD | WS_VISIBLE, 466, 5, 68, 22, hWnd, (HMENU)ID_BTN_TMAP, g_hInst, NULL);

        g_hFixed = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        g_hSmall = (HFONT)GetStockObject(ANSI_VAR_FONT);
        if (!g_hSmall) g_hSmall = g_hFixed;

        g_hPath[0] = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_READONLY,
            8, 32, 280, 20, hWnd, (HMENU)ID_EDIT_L, g_hInst, NULL);
        g_hPath[1] = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_READONLY,
            300, 32, 280, 20, hWnd, (HMENU)ID_EDIT_R, g_hInst, NULL);

        g_hList[0] = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            8, 54, 280, 200, hWnd, (HMENU)ID_LIST_L, g_hInst, NULL);
        g_hList[1] = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            300, 54, 280, 200, hWnd, (HMENU)ID_LIST_R, g_hInst, NULL);

        SendMessage(g_hList[0], WM_SETFONT, (WPARAM)g_hFixed, FALSE);
        SendMessage(g_hList[1], WM_SETFONT, (WPARAM)g_hFixed, FALSE);
        SendMessage(g_hPath[0], WM_SETFONT, (WPARAM)g_hFixed, FALSE);
        SendMessage(g_hPath[1], WM_SETFONT, (WPARAM)g_hFixed, FALSE);

        lstrcpy(g_pane[0].dir, "C:\\WINDOWS");
        lstrcpy(g_pane[1].dir, "C:\\TMP");
        refresh_pane(0);
        refresh_pane(1);
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        if (g_show_tmap) {
            build_treemap();
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (g_show_tmap) {
            x = LOWORD(lParam);
            y = HIWORD(lParam);
            nodes = (TMAP_NODE FAR *)GlobalLock(g_hTmap);
            if (nodes) {
                for (i = 0; i < g_tmap_count; i++) {
                    if (x >= nodes[i].rc.left && x < nodes[i].rc.right &&
                        y >= nodes[i].rc.top && y < nodes[i].rc.bottom) {
                        unsigned long pct = (g_tmap_total > 0) ? (nodes[i].size * 100UL) / g_tmap_total : 0;
                        g_tmap_sel = i;
                        wsprintf(msgbuf, "Treemap: %s | %lu B (%lu%% of dir) | Drive %lu/%lu MB free",
                                 (LPSTR)nodes[i].name, nodes[i].size, pct, g_disk_free_mb, g_disk_total_mb);
                        set_status(msgbuf);
                        InvalidateRect(hWnd, &g_rcTmap, FALSE);
                        break;
                    }
                }
                GlobalUnlock(g_hTmap);
            }
        }
        return 0;

    case WM_COMMAND:
        id = (int)wParam;
        code = HIWORD(lParam);
        if (id == ID_LIST_L || id == ID_LIST_R) {
            int p = (id == ID_LIST_L) ? 0 : 1;
            if (code == LBN_SETFOCUS || code == LBN_SELCHANGE) {
                g_active = p;
                if (code == LBN_SELCHANGE) {
                    update_preview();
                }
            } else if (code == LBN_DBLCLK) {
                g_active = p;
                do_activate_entry(p);
            }
            return 0;
        }
        switch (id) {
        case ID_BTN_COPY:
        case ID_BTN_EXTR:
            do_copy_or_extract();
            break;
        case ID_BTN_DEL:
            do_delete();
            break;
        case ID_BTN_UP:
            if (g_pane[g_active].in_zip) {
                g_pane[g_active].in_zip = 0;
            } else {
                dir_go_up(g_pane[g_active].dir);
            }
            refresh_pane(g_active);
            if (g_show_tmap) {
                build_treemap();
                InvalidateRect(hWnd, &g_rcTmap, TRUE);
            }
            break;
        case ID_BTN_DRVC:
            g_pane[g_active].in_zip = 0;
            lstrcpy(g_pane[g_active].dir, "C:\\");
            refresh_pane(g_active);
            if (g_show_tmap) { build_treemap(); InvalidateRect(hWnd, &g_rcTmap, TRUE); }
            break;
        case ID_BTN_DRVD:
            g_pane[g_active].in_zip = 0;
            lstrcpy(g_pane[g_active].dir, "D:\\");
            refresh_pane(g_active);
            if (g_show_tmap) { build_treemap(); InvalidateRect(hWnd, &g_rcTmap, TRUE); }
            break;
        case ID_BTN_REFR:
            refresh_pane(0);
            refresh_pane(1);
            if (g_show_tmap) { build_treemap(); InvalidateRect(hWnd, &g_rcTmap, TRUE); }
            set_status("Refreshed both panes");
            break;
        case ID_BTN_ZIP:
            do_activate_entry(g_active);
            break;
        case ID_BTN_PREV:
            g_prev_mode = (g_prev_mode + 1) % 4;
            wsprintf(msgbuf, "Preview mode: %s",
                     (LPSTR)(g_prev_mode == PMODE_AUTO ? "AUTO" :
                             (g_prev_mode == PMODE_HEX ? "HEX" :
                              (g_prev_mode == PMODE_BMP ? "BMP" : "TEXT"))));
            set_status(msgbuf);
            update_preview();
            break;
        case ID_BTN_TMAP:
            g_show_tmap = !g_show_tmap;
            layout_controls(hWnd);
            if (g_show_tmap) {
                build_treemap();
            } else {
                set_status("Twin-pane view restored");
            }
            InvalidateRect(hWnd, NULL, TRUE);
            break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        if (g_show_tmap) {
            draw_treemap(hdc);
        } else {
            draw_preview(hdc);
        }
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
    g_hDirEnt[0] = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(DIR_ENT) * MAX_ENTRIES);
    g_hDirEnt[1] = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(DIR_ENT) * MAX_ENTRIES);
    g_hZipEnt[0] = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(ZIP_ENT) * MAX_ZIP_ENT);
    g_hZipEnt[1] = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(ZIP_ENT) * MAX_ZIP_ENT);
    g_hPrevBuf = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, PREV_RAW_CAP);
    g_hZWin = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, ZWIN_SIZE);
    g_hZIn = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 65500UL);
    g_hTmap = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(TMAP_NODE) * MAX_TMAP_NODE);

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "WinFil92Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("WinFil92Class", "WinFil92 - Twin-Pane File Manager + BMP/Hex + Treemap + ZIP",
        WS_OVERLAPPEDWINDOW, 20, 16, 660, 460, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    if (g_hDirEnt[0]) GlobalFree(g_hDirEnt[0]);
    if (g_hDirEnt[1]) GlobalFree(g_hDirEnt[1]);
    if (g_hZipEnt[0]) GlobalFree(g_hZipEnt[0]);
    if (g_hZipEnt[1]) GlobalFree(g_hZipEnt[1]);
    if (g_hPrevBuf) GlobalFree(g_hPrevBuf);
    if (g_hZWin) GlobalFree(g_hZWin);
    if (g_hZIn) GlobalFree(g_hZIn);
    if (g_hTmap) GlobalFree(g_hTmap);
    return msg.wParam;
}
