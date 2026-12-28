/*
 * qr92.c - Pure ANSI C89 Reed-Solomon QR Code Encoder for Windows 3.1 (1992)
 *
 * Implements ISO/IEC 18004 byte-mode QR Codes, Versions 1..6 (21x21..41x41),
 * ECC Level L and M, multi-block interleaving, GF(256) Reed-Solomon coding,
 * BCH(15,5) format information, and all 8 mask evaluations (N1..N4).
 *
 * Compiles cleanly under Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp)
 * and macOS clang (-std=c89 -Wall -Wextra -Wpedantic -DQR92_HOST_TEST).
 */

#ifndef QR92_HOST_TEST
#include <windows.h>
#endif
#include <string.h>
#include <stdio.h>

#define QR_MAX_VER    6
#define QR_MAX_DIM    41
#define QR_MAX_CW     172
#define QR_MAX_DATA   136
#define QR_MAX_EC     32
#define QR_MAX_BLOCKS 4
#define QR_QUIET      4

#define QR_ECC_L      0
#define QR_ECC_M      1

typedef struct {
    int version;
    int total_cw;
    int data_cw;
    int ec_per_block;
    int num_blocks;
} QR_SPEC;

static const QR_SPEC g_qr_specs[12] = {
    /* L: index = (version - 1) * 2 + 0 */
    { 1,  26,  19,  7, 1 }, { 1,  26,  16, 10, 1 },
    { 2,  44,  34, 10, 1 }, { 2,  44,  28, 16, 1 },
    { 3,  70,  55, 15, 1 }, { 3,  70,  44, 26, 1 },
    { 4, 100,  80, 20, 1 }, { 4, 100,  64, 18, 2 },
    { 5, 134, 108, 26, 1 }, { 5, 134,  86, 24, 2 },
    { 6, 172, 136, 18, 2 }, { 6, 172, 108, 16, 4 }
};

typedef struct {
    int version;
    int ecc;
    int dim;
    int mask;
    int penalty;
    int payload_len;
    int ok;
    unsigned char modules[QR_MAX_DIM][QR_MAX_DIM];
    unsigned char is_func[QR_MAX_DIM][QR_MAX_DIM];
} QR_STATE;

static unsigned char g_gf_exp[512];
static unsigned char g_gf_log[256];
static int           g_gf_ready = 0;

static QR_STATE      g_qr;
static unsigned char g_data_cw[QR_MAX_DATA];
static unsigned char g_block_ec[QR_MAX_BLOCKS][QR_MAX_EC];
static unsigned char g_interleaved[QR_MAX_CW];
static unsigned char g_work_mod[QR_MAX_DIM][QR_MAX_DIM];
static unsigned char g_best_mod[QR_MAX_DIM][QR_MAX_DIM];

static void gf_init(void) {
    int i;
    unsigned int x;
    if (g_gf_ready) {
        return;
    }
    x = 1;
    for (i = 0; i < 255; i++) {
        g_gf_exp[i] = (unsigned char)x;
        g_gf_log[x] = (unsigned char)i;
        x <<= 1;
        if (x & 0x100U) {
            x ^= 0x11DU;
        }
    }
    for (i = 255; i < 512; i++) {
        g_gf_exp[i] = g_gf_exp[i - 255];
    }
    g_gf_log[0] = 0;
    g_gf_ready = 1;
}

static unsigned char gf_mul(unsigned char a, unsigned char b) {
    if (a == 0 || b == 0) {
        return 0;
    }
    return g_gf_exp[(int)g_gf_log[a] + (int)g_gf_log[b]];
}

static void rs_gen_poly(int deg, unsigned char *gen) {
    int i;
    int j;
    unsigned char root;
    memset(gen, 0, (unsigned int)(deg + 1));
    gen[0] = 1;
    for (i = 0; i < deg; i++) {
        root = g_gf_exp[i];
        for (j = i + 1; j >= 1; j--) {
            gen[j] = (unsigned char)(gen[j] ^ gf_mul(gen[j - 1], root));
        }
    }
}

static void rs_encode_block(const unsigned char *data, int data_len,
                            int ec_len, unsigned char *out_ec) {
    unsigned char gen[QR_MAX_EC + 1];
    unsigned char rem[QR_MAX_EC];
    unsigned char factor;
    int i;
    int j;

    rs_gen_poly(ec_len, gen);
    memset(rem, 0, (unsigned int)ec_len);
    for (i = 0; i < data_len; i++) {
        factor = (unsigned char)(data[i] ^ rem[0]);
        for (j = 0; j < ec_len - 1; j++) {
            rem[j] = (unsigned char)(rem[j + 1] ^ gf_mul(gen[j + 1], factor));
        }
        rem[ec_len - 1] = gf_mul(gen[ec_len], factor);
    }
    memcpy(out_ec, rem, (unsigned int)ec_len);
}

static int rs_verify_block(const unsigned char *data, int data_len,
                           const unsigned char *ec, int ec_len) {
    int i;
    int j;
    unsigned char x;
    unsigned char s;
    for (i = 0; i < ec_len; i++) {
        x = g_gf_exp[i];
        s = 0;
        for (j = 0; j < data_len; j++) {
            s = (unsigned char)(gf_mul(s, x) ^ data[j]);
        }
        for (j = 0; j < ec_len; j++) {
            s = (unsigned char)(gf_mul(s, x) ^ ec[j]);
        }
        if (s != 0) {
            return 0;
        }
    }
    return 1;
}

static unsigned int qr_format_bits(int ecc, int mask) {
    unsigned int ecc_fmt;
    unsigned int data5;
    unsigned int v;
    int i;

    ecc_fmt = (ecc == QR_ECC_L) ? 1U : 0U;
    data5 = (ecc_fmt << 3) | ((unsigned int)mask & 7U);
    v = data5 << 10;
    for (i = 4; i >= 0; i--) {
        if (v & (1U << (i + 10))) {
            v ^= (0x537U << i);
        }
    }
    return ((data5 << 10) | (v & 0x3FFU)) ^ 0x5412U;
}

static int qr_bch_check(unsigned int fmt15) {
    unsigned int v;
    int i;
    v = fmt15 ^ 0x5412U;
    for (i = 4; i >= 0; i--) {
        if (v & (1U << (i + 10))) {
            v ^= (0x537U << i);
        }
    }
    return ((v & 0x3FFU) == 0);
}

static void qr_set_func(QR_STATE *st, int r, int c, int dark) {
    if (r >= 0 && r < st->dim && c >= 0 && c < st->dim) {
        st->modules[r][c] = (unsigned char)(dark ? 1 : 0);
        st->is_func[r][c] = 1;
    }
}

static void qr_draw_finder(QR_STATE *st, int top, int left) {
    int dr;
    int dc;
    int dark;
    for (dr = -1; dr <= 7; dr++) {
        for (dc = -1; dc <= 7; dc++) {
            if (top + dr < 0 || top + dr >= st->dim ||
                left + dc < 0 || left + dc >= st->dim) {
                continue;
            }
            if (dr == -1 || dr == 7 || dc == -1 || dc == 7) {
                dark = 0;
            } else if (dr == 0 || dr == 6 || dc == 0 || dc == 6) {
                dark = 1;
            } else if (dr >= 2 && dr <= 4 && dc >= 2 && dc <= 4) {
                dark = 1;
            } else {
                dark = 0;
            }
            qr_set_func(st, top + dr, left + dc, dark);
        }
    }
}

static void qr_draw_align(QR_STATE *st, int cr, int cc) {
    int dr;
    int dc;
    int dark;
    for (dr = -2; dr <= 2; dr++) {
        for (dc = -2; dc <= 2; dc++) {
            if (dr == -2 || dr == 2 || dc == -2 || dc == 2 ||
                (dr == 0 && dc == 0)) {
                dark = 1;
            } else {
                dark = 0;
            }
            qr_set_func(st, cr + dr, cc + dc, dark);
        }
    }
}

static void qr_place_format(unsigned char mat[QR_MAX_DIM][QR_MAX_DIM],
                            int dim, unsigned int fmt15) {
    int i;
    int bit;
    /* Copy 1 around top-left finder: bit 14 at (8,0) .. bit 0 at (0,8) */
    for (i = 0; i <= 5; i++) {
        bit = (int)((fmt15 >> (14 - i)) & 1U);
        mat[8][i] = (unsigned char)bit;
    }
    mat[8][7] = (unsigned char)((fmt15 >> 8) & 1U);
    mat[8][8] = (unsigned char)((fmt15 >> 7) & 1U);
    mat[7][8] = (unsigned char)((fmt15 >> 6) & 1U);
    for (i = 0; i <= 5; i++) {
        bit = (int)((fmt15 >> (5 - i)) & 1U);
        mat[5 - i][8] = (unsigned char)bit;
    }
    /* Copy 2: bottom-left vertical bits 14..8, top-right horizontal bits 7..0 */
    for (i = 0; i <= 6; i++) {
        bit = (int)((fmt15 >> (14 - i)) & 1U);
        mat[dim - 1 - i][8] = (unsigned char)bit;
    }
    for (i = 0; i <= 7; i++) {
        bit = (int)((fmt15 >> (7 - i)) & 1U);
        mat[8][dim - 8 + i] = (unsigned char)bit;
    }
}

static void qr_init_function_patterns(QR_STATE *st) {
    int i;
    int dim;
    dim = st->dim;
    memset(st->modules, 0, sizeof(st->modules));
    memset(st->is_func, 0, sizeof(st->is_func));

    qr_draw_finder(st, 0, 0);
    qr_draw_finder(st, 0, dim - 7);
    qr_draw_finder(st, dim - 7, 0);

    for (i = 8; i < dim - 8; i++) {
        qr_set_func(st, 6, i, (i & 1) == 0);
        qr_set_func(st, i, 6, (i & 1) == 0);
    }

    if (st->version >= 2) {
        qr_draw_align(st, dim - 7, dim - 7);
    }

    /* Dark module */
    qr_set_func(st, 4 * st->version + 9, 8, 1);

    /* Reserve format info modules */
    for (i = 0; i <= 8; i++) {
        if (i != 6) {
            st->is_func[8][i] = 1;
            st->is_func[i][8] = 1;
        }
    }
    for (i = 0; i < 8; i++) {
        st->is_func[8][dim - 1 - i] = 1;
        st->is_func[dim - 1 - i][8] = 1;
    }
}

static void qr_place_data_bits(QR_STATE *st, const unsigned char *cw, int cw_len) {
    int dim;
    int right;
    int vert;
    int j;
    int r;
    int c;
    int bit_idx;
    int total_bits;
    unsigned char bit;

    dim = st->dim;
    bit_idx = 0;
    total_bits = cw_len * 8;
    for (right = dim - 1; right >= 1; right -= 2) {
        if (right == 6) {
            right = 5;
        }
        for (vert = 0; vert < dim; vert++) {
            for (j = 0; j < 2; j++) {
                c = right - j;
                r = (((right + 1) & 2) == 0) ? (dim - 1 - vert) : vert;
                if (!st->is_func[r][c]) {
                    bit = 0;
                    if (bit_idx < total_bits) {
                        bit = (unsigned char)((cw[bit_idx >> 3] >> (7 - (bit_idx & 7))) & 1U);
                        bit_idx++;
                    }
                    st->modules[r][c] = bit;
                }
            }
        }
    }
}

static int qr_mask_bit(int mask, int r, int c) {
    switch (mask) {
    case 0: return ((r + c) % 2) == 0;
    case 1: return (r % 2) == 0;
    case 2: return (c % 3) == 0;
    case 3: return ((r + c) % 3) == 0;
    case 4: return (((r / 2) + (c / 3)) % 2) == 0;
    case 5: return (((r * c) % 2) + ((r * c) % 3)) == 0;
    case 6: return ((((r * c) % 2) + ((r * c) % 3)) % 2) == 0;
    case 7: return ((((r + c) % 2) + ((r * c) % 3)) % 2) == 0;
    default: return 0;
    }
}

static int qr_eval_n3_line(const unsigned char *line, int len) {
    static const unsigned char pat1[11] = { 1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0 };
    static const unsigned char pat2[11] = { 0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1 };
    int i;
    int k;
    int pen;
    int m1;
    int m2;

    pen = 0;
    for (i = 0; i + 11 <= len; i++) {
        m1 = 1;
        m2 = 1;
        for (k = 0; k < 11; k++) {
            if (line[i + k] != pat1[k]) {
                m1 = 0;
            }
            if (line[i + k] != pat2[k]) {
                m2 = 0;
            }
            if (!m1 && !m2) {
                break;
            }
        }
        if (m1 || m2) {
            pen += 40;
        }
    }
    return pen;
}

static int qr_calc_penalty(const unsigned char mat[QR_MAX_DIM][QR_MAX_DIM], int dim) {
    int r;
    int c;
    int run;
    int pen;
    int dark;
    int pct;
    int diff;
    unsigned char col_buf[QR_MAX_DIM];

    pen = 0;
    dark = 0;

    /* N1 rows + N3 rows */
    for (r = 0; r < dim; r++) {
        run = 1;
        dark += mat[r][0];
        for (c = 1; c < dim; c++) {
            dark += mat[r][c];
            if (mat[r][c] == mat[r][c - 1]) {
                run++;
            } else {
                if (run >= 5) {
                    pen += 3 + (run - 5);
                }
                run = 1;
            }
        }
        if (run >= 5) {
            pen += 3 + (run - 5);
        }
        pen += qr_eval_n3_line(mat[r], dim);
    }

    /* N1 cols + N3 cols */
    for (c = 0; c < dim; c++) {
        col_buf[0] = mat[0][c];
        run = 1;
        for (r = 1; r < dim; r++) {
            col_buf[r] = mat[r][c];
            if (mat[r][c] == mat[r - 1][c]) {
                run++;
            } else {
                if (run >= 5) {
                    pen += 3 + (run - 5);
                }
                run = 1;
            }
        }
        if (run >= 5) {
            pen += 3 + (run - 5);
        }
        pen += qr_eval_n3_line(col_buf, dim);
    }

    /* N2: 2x2 same-color blocks */
    for (r = 0; r < dim - 1; r++) {
        for (c = 0; c < dim - 1; c++) {
            if (mat[r][c] == mat[r][c + 1] &&
                mat[r][c] == mat[r + 1][c] &&
                mat[r][c] == mat[r + 1][c + 1]) {
                pen += 3;
            }
        }
    }

    /* N4: dark ratio balance */
    pct = (int)(((unsigned long)dark * 100UL) / (unsigned long)(dim * dim));
    diff = pct - 50;
    if (diff < 0) {
        diff = -diff;
    }
    pen += (diff / 5) * 10;
    return pen;
}

static void bit_put(unsigned char *buf, int *bit_pos, unsigned int val, int nbits) {
    int i;
    int bp;
    bp = *bit_pos;
    for (i = nbits - 1; i >= 0; i--) {
        if (val & (1U << i)) {
            buf[bp >> 3] |= (unsigned char)(1U << (7 - (bp & 7)));
        }
        bp++;
    }
    *bit_pos = bp;
}

static int qr_select_spec(int payload_len, int ecc) {
    int v;
    int idx;
    int max_bytes;
    for (v = 1; v <= QR_MAX_VER; v++) {
        idx = (v - 1) * 2 + (ecc == QR_ECC_M ? 1 : 0);
        /* 4-bit mode + 8-bit count = 12 bits; ceil((12 + 8*len)/8) = len + 2 */
        max_bytes = g_qr_specs[idx].data_cw - 2;
        if (payload_len <= max_bytes) {
            return idx;
        }
    }
    return -1;
}

static int qr_encode(QR_STATE *st, const unsigned char *data, int len,
                     int ecc, int forced_ver) {
    int idx;
    int v;
    int bit_pos;
    int i;
    int b;
    int max_bits;
    int block_data;
    int out_pos;
    int pad_toggle;
    int mask;
    int r;
    int c;
    int pen;
    int best_pen;
    int best_mask;
    unsigned int fmt;
    const QR_SPEC *sp;

    gf_init();
    memset(st, 0, sizeof(*st));
    if (len < 0) {
        return 0;
    }
    if (forced_ver >= 1 && forced_ver <= QR_MAX_VER) {
        idx = (forced_ver - 1) * 2 + (ecc == QR_ECC_M ? 1 : 0);
        if (len > g_qr_specs[idx].data_cw - 2) {
            return 0;
        }
    } else {
        idx = qr_select_spec(len, ecc);
        if (idx < 0) {
            return 0;
        }
    }

    sp = &g_qr_specs[idx];
    v = sp->version;
    st->version = v;
    st->ecc = ecc;
    st->dim = 17 + 4 * v;
    st->payload_len = len;

    /* Encode byte-mode bitstream into data codewords */
    memset(g_data_cw, 0, sizeof(g_data_cw));
    bit_pos = 0;
    bit_put(g_data_cw, &bit_pos, 0x4U, 4); /* Byte mode */
    bit_put(g_data_cw, &bit_pos, (unsigned int)len, 8);
    for (i = 0; i < len; i++) {
        bit_put(g_data_cw, &bit_pos, (unsigned int)data[i], 8);
    }
    max_bits = sp->data_cw * 8;
    for (i = 0; i < 4 && bit_pos < max_bits; i++) {
        bit_put(g_data_cw, &bit_pos, 0U, 1);
    }
    while ((bit_pos & 7) != 0 && bit_pos < max_bits) {
        bit_put(g_data_cw, &bit_pos, 0U, 1);
    }
    pad_toggle = 0;
    while (bit_pos < max_bits) {
        bit_put(g_data_cw, &bit_pos, pad_toggle ? 0x11U : 0xECU, 8);
        pad_toggle = !pad_toggle;
    }

    /* Split into equal blocks and compute Reed-Solomon ECC */
    block_data = sp->data_cw / sp->num_blocks;
    for (b = 0; b < sp->num_blocks; b++) {
        rs_encode_block(g_data_cw + b * block_data, block_data,
                        sp->ec_per_block, g_block_ec[b]);
    }

    /* Interleave data then ECC codewords */
    out_pos = 0;
    for (i = 0; i < block_data; i++) {
        for (b = 0; b < sp->num_blocks; b++) {
            g_interleaved[out_pos++] = g_data_cw[b * block_data + i];
        }
    }
    for (i = 0; i < sp->ec_per_block; i++) {
        for (b = 0; b < sp->num_blocks; b++) {
            g_interleaved[out_pos++] = g_block_ec[b][i];
        }
    }

    qr_init_function_patterns(st);
    qr_place_data_bits(st, g_interleaved, out_pos);

    /* Evaluate all 8 masks with ISO/IEC 18004 penalty rules */
    best_pen = 32767;
    best_mask = 0;
    for (mask = 0; mask < 8; mask++) {
        for (r = 0; r < st->dim; r++) {
            for (c = 0; c < st->dim; c++) {
                if (!st->is_func[r][c] && qr_mask_bit(mask, r, c)) {
                    g_work_mod[r][c] = (unsigned char)(st->modules[r][c] ^ 1);
                } else {
                    g_work_mod[r][c] = st->modules[r][c];
                }
            }
        }
        fmt = qr_format_bits(ecc, mask);
        qr_place_format(g_work_mod, st->dim, fmt);
        pen = qr_calc_penalty(g_work_mod, st->dim);
        if (pen < best_pen) {
            best_pen = pen;
            best_mask = mask;
            memcpy(g_best_mod, g_work_mod, sizeof(g_best_mod));
        }
    }

    memcpy(st->modules, g_best_mod, sizeof(g_best_mod));
    st->mask = best_mask;
    st->penalty = best_pen;
    st->ok = 1;
    return 1;
}

static int qr_self_test(char *msg, int msg_cap) {
    int b;
    int idx;
    int block_data;
    int i;
    unsigned int fmt;
    int ok_rs;
    int ok_bch;
    int ok_pat;
    QR_STATE t;
    const char *sample = "WIN31-QR92-TEST";

    ok_rs = 1;
    ok_bch = 1;
    ok_pat = 1;
    if (!qr_encode(&t, (const unsigned char *)sample, (int)strlen(sample), QR_ECC_M, 0)) {
        if (msg) {
            strcpy(msg, "FAIL: encode");
        }
        return 0;
    }
    idx = (t.version - 1) * 2 + (t.ecc == QR_ECC_M ? 1 : 0);
    block_data = g_qr_specs[idx].data_cw / g_qr_specs[idx].num_blocks;
    for (b = 0; b < g_qr_specs[idx].num_blocks; b++) {
        if (!rs_verify_block(g_data_cw + b * block_data, block_data,
                             g_block_ec[b], g_qr_specs[idx].ec_per_block)) {
            ok_rs = 0;
        }
    }
    for (i = 0; i < 8; i++) {
        fmt = qr_format_bits(QR_ECC_L, i);
        if (!qr_bch_check(fmt)) {
            ok_bch = 0;
        }
        fmt = qr_format_bits(QR_ECC_M, i);
        if (!qr_bch_check(fmt)) {
            ok_bch = 0;
        }
    }
    /* Finder top-left corner and timing row 6 */
    if (!t.modules[0][0] || !t.modules[3][3] || t.modules[1][1] ||
        !t.modules[6][8] || t.modules[6][9] || !t.modules[4 * t.version + 9][8]) {
        ok_pat = 0;
    }
    if (msg && msg_cap > 0) {
        if (ok_rs && ok_bch && ok_pat) {
            sprintf(msg, "PASS RS+BCH+PAT (V%d-M M%d P%d)", t.version, t.mask, t.penalty);
        } else {
            sprintf(msg, "FAIL RS=%d BCH=%d PAT=%d", ok_rs, ok_bch, ok_pat);
        }
    }
    return ok_rs && ok_bch && ok_pat;
}

static int qr_save_bmp(const QR_STATE *st, const char *path, int scale) {
    int total_px;
    int img_w;
    int img_h;
    int stride;
    unsigned long img_bytes;
    unsigned long file_size;
    unsigned char hdr[54];
    unsigned char pal[8];
    unsigned char row_buf[512];
    int y;
    int x;
    int mr;
    int mc;
    int dark;
    FILE *fp;

    if (!st->ok) {
        return 0;
    }
    if (scale < 2) {
        scale = 6;
    }
    total_px = (st->dim + QR_QUIET * 2) * scale;
    if (total_px > 508) {
        scale = 508 / (st->dim + QR_QUIET * 2);
        total_px = (st->dim + QR_QUIET * 2) * scale;
    }
    img_w = total_px;
    img_h = total_px;
    stride = (img_w + 3) & ~3;
    img_bytes = (unsigned long)stride * (unsigned long)img_h;
    file_size = 54UL + 8UL + img_bytes;

    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = (unsigned char)(file_size & 0xFFU);
    hdr[3] = (unsigned char)((file_size >> 8) & 0xFFU);
    hdr[4] = (unsigned char)((file_size >> 16) & 0xFFU);
    hdr[5] = (unsigned char)((file_size >> 24) & 0xFFU);
    hdr[10] = 62; /* 14 + 40 + 8 (2-color 8bpp palette) */
    hdr[14] = 40; /* BITMAPINFOHEADER */
    hdr[18] = (unsigned char)(img_w & 0xFF);
    hdr[19] = (unsigned char)((img_w >> 8) & 0xFF);
    hdr[22] = (unsigned char)(img_h & 0xFF);
    hdr[23] = (unsigned char)((img_h >> 8) & 0xFF);
    hdr[26] = 1;  /* biPlanes */
    hdr[28] = 8;  /* biBitCount = 8bpp */
    hdr[34] = (unsigned char)(img_bytes & 0xFFU);
    hdr[35] = (unsigned char)((img_bytes >> 8) & 0xFFU);
    hdr[36] = (unsigned char)((img_bytes >> 16) & 0xFFU);
    hdr[37] = (unsigned char)((img_bytes >> 24) & 0xFFU);
    hdr[46] = 2;  /* biClrUsed */
    hdr[50] = 2;  /* biClrImportant */

    /* Index 0 = white, Index 1 = black */
    pal[0] = 255; pal[1] = 255; pal[2] = 255; pal[3] = 0;
    pal[4] = 0;   pal[5] = 0;   pal[6] = 0;   pal[7] = 0;

    fp = fopen(path, "wb");
    if (!fp) {
        return 0;
    }
    fwrite(hdr, 1, 54, fp);
    fwrite(pal, 1, 8, fp);

    /* Bottom-up rows (biHeight > 0) */
    for (y = img_h - 1; y >= 0; y--) {
        memset(row_buf, 0, (unsigned int)stride);
        mr = (y / scale) - QR_QUIET;
        if (mr >= 0 && mr < st->dim) {
            for (x = 0; x < img_w; x++) {
                mc = (x / scale) - QR_QUIET;
                if (mc >= 0 && mc < st->dim) {
                    dark = st->modules[mr][mc];
                    row_buf[x] = (unsigned char)(dark ? 1 : 0);
                }
            }
        }
        fwrite(row_buf, 1, (unsigned int)stride, fp);
    }
    fclose(fp);
    return 1;
}

#ifdef QR92_HOST_TEST
#include <stdlib.h>

int main(int argc, char **argv) {
    char msg[128];
    const char *text;
    const char *out_path;
    int ecc;
    int ver;

    if (!qr_self_test(msg, sizeof(msg))) {
        fprintf(stderr, "SELFTEST %s\n", msg);
        return 1;
    }
    printf("SELFTEST %s\n", msg);
    if (argc >= 3) {
        text = argv[1];
        out_path = argv[2];
        ecc = (argc >= 4 && argv[3][0] == 'L') ? QR_ECC_L : QR_ECC_M;
        ver = (argc >= 5) ? atoi(argv[4]) : 0;
        if (!qr_encode(&g_qr, (const unsigned char *)text, (int)strlen(text), ecc, ver)) {
            fprintf(stderr, "ENCODE FAILED\n");
            return 2;
        }
        if (!qr_save_bmp(&g_qr, out_path, 8)) {
            fprintf(stderr, "SAVE FAILED\n");
            return 3;
        }
        printf("OK V%d %c %dx%d mask=%d pen=%d len=%d -> %s\n",
               g_qr.version, ecc == QR_ECC_L ? 'L' : 'M',
               g_qr.dim, g_qr.dim, g_qr.mask, g_qr.penalty, g_qr.payload_len, out_path);
    }
    return 0;
}

#else /* Win16 GUI */

#define ID_INPUT     101
#define ID_ENCODE    102
#define ID_PASTE     103
#define ID_SAVE      104
#define ID_TEST      105
#define ID_ECC_L     106
#define ID_ECC_M     107
#define ID_PRESET    108

#define QR_LOG_PATH  "C:\\LOGS\\QR92.LOG"
#define QR_BMP_PATH  "C:\\TMP\\QR92.BMP"

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hEdit;
static HWND      g_hRadL;
static HWND      g_hRadM;
static HFONT     g_hFontUI;
static int       g_ecc = QR_ECC_M;
static char      g_text[160];
static char      g_status[160];

static void qr_write_log(const char *event_name) {
    HFILE hf;
    char line[256];
    hf = _lcreat(QR_LOG_PATH, 0);
    if (hf == HFILE_ERROR) {
        return;
    }
    wsprintf(line,
             "EVENT=%s\r\nVER=%d\r\nECC=%s\r\nDIM=%d\r\nMASK=%d\r\nPENALTY=%d\r\nLEN=%d\r\nSTATUS=%s\r\n",
             (LPSTR)event_name,
             g_qr.version,
             (LPSTR)(g_ecc == QR_ECC_L ? "L" : "M"),
             g_qr.dim,
             g_qr.mask,
             g_qr.penalty,
             g_qr.payload_len,
             (LPSTR)g_status);
    _lwrite(hf, line, lstrlen(line));
    _lclose(hf);
}

static void qr_do_encode(void) {
    int len;
    int max_cap;
    char tmp[160];

    if (g_hEdit) {
        GetWindowText(g_hEdit, (LPSTR)g_text, sizeof(g_text));
    }
    len = lstrlen(g_text);
    max_cap = (g_ecc == QR_ECC_L) ? 134 : 106;
    if (qr_encode(&g_qr, (const unsigned char *)g_text, len, g_ecc, 0)) {
        wsprintf(tmp, "V%d-%s (%dx%d) | Mask %d | Penalty %d | %d bytes (max %d)",
                 g_qr.version,
                 (LPSTR)(g_ecc == QR_ECC_L ? "L" : "M"),
                 g_qr.dim, g_qr.dim, g_qr.mask, g_qr.penalty, len, max_cap);
        lstrcpy(g_status, tmp);
    } else {
        wsprintf(tmp, "Too long for V6-%s (len=%d, max=%d bytes).",
                 (LPSTR)(g_ecc == QR_ECC_L ? "L" : "M"), len, max_cap);
        lstrcpy(g_status, tmp);
    }
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, TRUE);
    }
}

static void qr_do_paste(void) {
    HANDLE hClip;
    LPSTR lpTxt;
    int n;

    if (!OpenClipboard(g_hWnd)) {
        lstrcpy(g_status, "Clipboard unavailable.");
        InvalidateRect(g_hWnd, NULL, TRUE);
        return;
    }
    hClip = GetClipboardData(CF_TEXT);
    if (hClip) {
        lpTxt = (LPSTR)GlobalLock(hClip);
        if (lpTxt) {
            n = 0;
            while (lpTxt[n] != 0 && n < (int)sizeof(g_text) - 1) {
                if (lpTxt[n] == '\r' || lpTxt[n] == '\n') {
                    break;
                }
                g_text[n] = lpTxt[n];
                n++;
            }
            g_text[n] = 0;
            GlobalUnlock(hClip);
            SetWindowText(g_hEdit, (LPSTR)g_text);
            qr_do_encode();
        }
    } else {
        lstrcpy(g_status, "No CF_TEXT in clipboard.");
        InvalidateRect(g_hWnd, NULL, TRUE);
    }
    CloseClipboard();
}

static void qr_paint(HWND hwnd, HDC hdc) {
    RECT rc;
    RECT panel;
    RECT bar;
    HBRUSH hBg;
    HBRUSH hWhite;
    HBRUSH hBlack;
    HBRUSH hPanel;
    HPEN hBorder;
    HGDIOBJ oldObj;
    HGDIOBJ oldBrush;
    HFONT oldFont;
    int avail_w;
    int avail_h;
    int total_mods;
    int scale;
    int qr_px;
    int ox;
    int oy;
    int r;
    int c;
    char info[128];

    GetClientRect(hwnd, &rc);
    hBg = CreateSolidBrush(RGB(212, 208, 200));
    FillRect(hdc, &rc, hBg);
    DeleteObject(hBg);

    /* QR canvas panel */
    panel.left = 14;
    panel.top = 74;
    panel.right = rc.right - 14;
    panel.bottom = rc.bottom - 34;

    hWhite = CreateSolidBrush(RGB(255, 255, 255));
    hBlack = CreateSolidBrush(RGB(0, 0, 0));
    hPanel = CreateSolidBrush(RGB(238, 240, 244));
    hBorder = CreatePen(PS_SOLID, 1, RGB(96, 102, 112));
    FillRect(hdc, &panel, hPanel);
    oldObj = SelectObject(hdc, hBorder);
    oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, panel.left, panel.top, panel.right, panel.bottom);
    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldObj);

    if (g_qr.ok) {
        total_mods = g_qr.dim + QR_QUIET * 2;
        avail_w = (panel.right - panel.left) - 24;
        avail_h = (panel.bottom - panel.top) - 24;
        scale = avail_w / total_mods;
        if (avail_h / total_mods < scale) {
            scale = avail_h / total_mods;
        }
        if (scale < 2) {
            scale = 2;
        }
        qr_px = total_mods * scale;
        ox = panel.left + ((panel.right - panel.left) - qr_px) / 2;
        oy = panel.top + ((panel.bottom - panel.top) - qr_px) / 2;

        /* Crisp white quiet zone */
        oldObj = SelectObject(hdc, GetStockObject(NULL_PEN));
        oldBrush = SelectObject(hdc, hWhite);
        Rectangle(hdc, ox, oy, ox + qr_px + 1, oy + qr_px + 1);

        /* Draw dark modules */
        SelectObject(hdc, hBlack);
        for (r = 0; r < g_qr.dim; r++) {
            for (c = 0; c < g_qr.dim; c++) {
                if (g_qr.modules[r][c]) {
                    Rectangle(hdc,
                              ox + (c + QR_QUIET) * scale,
                              oy + (r + QR_QUIET) * scale,
                              ox + (c + QR_QUIET + 1) * scale + 1,
                              oy + (r + QR_QUIET + 1) * scale + 1);
                }
            }
        }
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldObj);

        if (g_hFontUI) {
            oldFont = (HFONT)SelectObject(hdc, g_hFontUI);
        } else {
            oldFont = NULL;
        }
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(30, 36, 48));
        wsprintf(info, "ISO 18004 | V%d-%s | %dx%d | %dpx/mod",
                 g_qr.version, (LPSTR)(g_ecc == QR_ECC_L ? "L" : "M"),
                 g_qr.dim, g_qr.dim, scale);
        TextOut(hdc, panel.left + 10, panel.top + 8, (LPSTR)info, lstrlen(info));
        if (oldFont) {
            SelectObject(hdc, oldFont);
        }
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

    if (g_hFontUI) {
        oldFont = (HFONT)SelectObject(hdc, g_hFontUI);
    } else {
        oldFont = NULL;
    }
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(20, 20, 28));
    TextOut(hdc, 10, bar.top + 5, (LPSTR)g_status, lstrlen(g_status));
    if (oldFont) {
        SelectObject(hdc, oldFont);
    }

    DeleteObject(hBorder);
    DeleteObject(hPanel);
    DeleteObject(hBlack);
    DeleteObject(hWhite);
}

static void qr_apply_font(HWND hCtrl) {
    if (hCtrl && g_hFontUI) {
        SendMessage(hCtrl, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
    }
}

LRESULT FAR PASCAL WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    HWND hBtn;
    char tbuf[128];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hwnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");

        g_hEdit = CreateWindow("EDIT", g_text,
                               WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                               14, 12, 412, 24, hwnd, (HMENU)ID_INPUT, g_hInst, NULL);
        qr_apply_font(g_hEdit);

        hBtn = CreateWindow("BUTTON", "Encode",
                            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                            434, 12, 68, 24, hwnd, (HMENU)ID_ENCODE, g_hInst, NULL);
        qr_apply_font(hBtn);

        hBtn = CreateWindow("BUTTON", "Paste CLIP",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            508, 12, 82, 24, hwnd, (HMENU)ID_PASTE, g_hInst, NULL);
        qr_apply_font(hBtn);

        hBtn = CreateWindow("BUTTON", "Save BMP",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            596, 12, 74, 24, hwnd, (HMENU)ID_SAVE, g_hInst, NULL);
        qr_apply_font(hBtn);

        g_hRadL = CreateWindow("BUTTON", "ECC L (max 134B)",
                               WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
                               14, 42, 130, 22, hwnd, (HMENU)ID_ECC_L, g_hInst, NULL);
        qr_apply_font(g_hRadL);

        g_hRadM = CreateWindow("BUTTON", "ECC M (max 106B)",
                               WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                               150, 42, 130, 22, hwnd, (HMENU)ID_ECC_M, g_hInst, NULL);
        qr_apply_font(g_hRadM);
        SendMessage(g_hRadM, BM_SETCHECK, 1, 0);

        hBtn = CreateWindow("BUTTON", "Sample URL",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            300, 42, 90, 22, hwnd, (HMENU)ID_PRESET, g_hInst, NULL);
        qr_apply_font(hBtn);

        hBtn = CreateWindow("BUTTON", "RS Self-Test",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                            400, 42, 92, 22, hwnd, (HMENU)ID_TEST, g_hInst, NULL);
        qr_apply_font(hBtn);

        qr_do_encode();
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_ENCODE:
            qr_do_encode();
            return 0;
        case ID_PASTE:
            qr_do_paste();
            return 0;
        case ID_ECC_L:
            g_ecc = QR_ECC_L;
            qr_do_encode();
            return 0;
        case ID_ECC_M:
            g_ecc = QR_ECC_M;
            qr_do_encode();
            return 0;
        case ID_PRESET:
            lstrcpy(g_text, "https://github.com/InterstellarLabsInc/win31future");
            SetWindowText(g_hEdit, (LPSTR)g_text);
            qr_do_encode();
            return 0;
        case ID_SAVE:
            if (qr_save_bmp(&g_qr, QR_BMP_PATH, 8)) {
                wsprintf(tbuf, "Saved %s (V%d-%s %dx%d bottom-up 8bpp)",
                         (LPSTR)QR_BMP_PATH, g_qr.version,
                         (LPSTR)(g_ecc == QR_ECC_L ? "L" : "M"),
                         g_qr.dim, g_qr.dim);
                lstrcpy(g_status, tbuf);
            } else {
                lstrcpy(g_status, "Failed to save C:\\TMP\\QR92.BMP");
            }
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        case ID_TEST:
            qr_self_test(g_status, sizeof(g_status));
            qr_write_log("SELFTEST");
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hwnd, &ps);
        qr_paint(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;

    case WM_DESTROY:
        if (g_hFontUI) {
            DeleteObject(g_hFontUI);
            g_hFontUI = NULL;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hwnd;
    char tbuf[128];

    g_hInst = hInst;
    lstrcpy(g_text, "https://github.com/InterstellarLabsInc/win31future");
    lstrcpy(g_status, "Ready");

    if (lpCmd && lstrlen(lpCmd) > 0) {
        if (lstrcmpi(lpCmd, "SELFTEST") == 0) {
            qr_self_test(tbuf, sizeof(tbuf));
            qr_encode(&g_qr, (const unsigned char *)g_text, lstrlen(g_text), QR_ECC_M, 0);
            qr_save_bmp(&g_qr, QR_BMP_PATH, 8);
            lstrcpy(g_status, tbuf);
            qr_write_log(qr_self_test(NULL, 0) ? "SELFTEST_PASS" : "SELFTEST_FAIL");
            return 0;
        } else {
            lstrcpyn(g_text, lpCmd, sizeof(g_text));
            g_text[sizeof(g_text) - 1] = 0;
        }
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
        wc.lpszClassName = "QR92WndClass";
        if (!RegisterClass(&wc)) {
            return 0;
        }
    }

    hwnd = CreateWindow("QR92WndClass",
                        "QR92 - Pure C89 Reed-Solomon QR Code Encoder",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 696, 510,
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
    return (int)msg.wParam;
}

#endif
