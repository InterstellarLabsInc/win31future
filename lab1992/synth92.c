#include <windows.h>
#include <commdlg.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>

/*
 * SYNTH92.EXE - 4-Operator Yamaha OPL3 FM Patch Synthesizer for Windows 3.1
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Drives OPL3 primary (0x388/0x389) and secondary (0x38A/0x38B) registers in
 * true 4-operator mode (reg 0x104 = 0x07 pairs ch 0+3, 1+4, 2+5), with:
 *   - Live 2x2 ADSR envelope graphs + OPL3 waveform preview
 *   - Interactive 2-octave mouse + QWERTY piano keyboard
 *   - 4-mode Arpeggiator + Chorus Detune voice layering
 *   - Standard 52-byte .SBI patch load/save (+ extended 4-op tail)
 */

#define OPL_PRI       0x388
#define OPL_SEC       0x38A

#define ID_PRESET0    300
#define ID_ALGO       310
#define ID_CHORUS     311
#define ID_ARP        312
#define ID_CHORD      313
#define ID_OCT_DN     314
#define ID_OCT_UP     315
#define ID_LOAD_SBI   316
#define ID_SAVE_SBI   317
#define ID_PANIC      318

#define ID_OP0        320
#define ID_PARAM_BASE 340 /* 10 params x 2 (-/+) buttons */

#define NUM_PRESETS   6
#define P_AR          0
#define P_DR          1
#define P_SL          2
#define P_RR          3
#define P_TL          4
#define P_MULT        5
#define P_WS          6
#define P_FB          7
#define P_VIB         8
#define P_AM          9
#define NUM_PARAMS    10

#define KBD_TOP       296
#define KBD_H         92
#define NUM_WHITE     15 /* C..B, C..B, C (2 octaves + top C) */
#define WHITE_W       40

typedef struct {
    unsigned char ar;   /* 0..15 */
    unsigned char dr;   /* 0..15 */
    unsigned char sl;   /* 0..15 */
    unsigned char rr;   /* 0..15 */
    unsigned char tl;   /* 0..63 */
    unsigned char mult; /* 0..15 */
    unsigned char ws;   /* 0..7 */
    unsigned char am;   /* 0..1 */
    unsigned char vib;  /* 0..1 */
    unsigned char eg;   /* 0..1 */
    unsigned char ksr;  /* 0..1 */
    unsigned char ksl;  /* 0..3 */
} OPL_OP;

typedef struct {
    char name[24];
    unsigned char algo; /* 0..3: FM-FM, FM-AM, AM-FM, AM-AM */
    unsigned char fb;   /* 0..7 */
    OPL_OP op[4];
} FM4_PATCH;

/* 4-op register offsets for primary voice 0 (ch0+ch3) and chorus voice 1 (ch1+ch4) */
static const unsigned char g_op4_off[2][4] = {
    { 0x00, 0x03, 0x08, 0x0B }, /* Pair 0: ch0 (0,3) + ch3 (8,11) */
    { 0x01, 0x04, 0x09, 0x0C }  /* Pair 1: ch1 (1,4) + ch4 (9,12) */
};

static const unsigned int g_fnum[12] = {
    344, 365, 387, 410, 435, 461, 488, 517, 547, 580, 615, 651
};

static const char *g_algo_names[4] = {
    "0: FM-FM (1>2>3>4)",
    "1: FM-AM (1>2 + 3>4)",
    "2: AM-FM (1 + 2>3>4)",
    "3: AM-AM (1+2+3>4)"
};

static const char *g_arp_names[5] = { "OFF", "UP", "DOWN", "UP/DN", "RAND" };
static const char *g_chord_names[4] = { "Maj", "Min", "7th", "Oct" };
static const unsigned char g_chords[4][4] = {
    { 0, 4, 7, 12 },
    { 0, 3, 7, 12 },
    { 0, 4, 7, 10 },
    { 0, 12, 24, 12 }
};

static const char *g_param_names[NUM_PARAMS] = {
    "AR", "DR", "SL", "RR", "TL", "MLT", "WS", "FB", "VIB", "AM"
};

static const FM4_PATCH g_presets[NUM_PRESETS] = {
    { "DX Brass", 1, 5, {
        { 12, 4, 3, 6, 22, 1, 0, 0, 1, 1, 0, 0 },
        { 13, 3, 2, 6,  2, 1, 0, 0, 0, 1, 0, 0 },
        { 10, 5, 4, 7, 26, 2, 1, 0, 1, 1, 0, 0 },
        { 11, 3, 2, 6,  4, 1, 0, 0, 1, 1, 0, 0 }
    }},
    { "Glass Bell", 1, 2, {
        { 15, 6, 12, 3, 18, 3, 0, 0, 0, 0, 0, 0 },
        { 15, 4,  9, 3,  0, 1, 0, 0, 0, 0, 0, 0 },
        { 15, 7, 11, 4, 24, 7, 2, 1, 0, 0, 0, 0 },
        { 15, 5,  8, 3,  8, 2, 0, 0, 1, 0, 0, 0 }
    }},
    { "Acid Bass", 0, 6, {
        { 15, 9,  6, 8, 12, 1, 6, 0, 0, 1, 0, 0 },
        { 15, 7,  4, 7, 18, 1, 2, 0, 0, 1, 0, 0 },
        { 14, 8,  5, 8, 16, 2, 1, 0, 0, 1, 0, 0 },
        { 15, 6,  3, 8,  0, 1, 6, 0, 0, 1, 0, 0 }
    }},
    { "Space Pad", 2, 3, {
        {  5, 2, 2, 3,  8, 1, 0, 0, 1, 1, 0, 0 },
        {  6, 3, 3, 3, 24, 2, 1, 1, 1, 1, 0, 0 },
        {  4, 2, 2, 3, 20, 1, 0, 0, 1, 1, 0, 0 },
        {  5, 2, 2, 2,  4, 1, 0, 1, 1, 1, 0, 0 }
    }},
    { "FM Organ", 3, 4, {
        { 14, 1, 0, 9,  8, 1, 0, 0, 0, 1, 0, 0 },
        { 14, 1, 0, 9, 10, 2, 0, 0, 0, 1, 0, 0 },
        { 14, 1, 0, 9, 14, 3, 0, 0, 1, 1, 0, 0 },
        { 14, 1, 0, 9,  0, 1, 0, 0, 0, 1, 0, 0 }
    }},
    { "Chip Lead", 0, 7, {
        { 15, 3, 2, 9, 14, 1, 6, 0, 1, 1, 0, 0 },
        { 15, 2, 2, 9, 16, 2, 6, 0, 0, 1, 0, 0 },
        { 15, 4, 3, 8, 22, 1, 7, 0, 0, 1, 0, 0 },
        { 15, 2, 1, 9,  0, 1, 6, 0, 1, 1, 0, 0 }
    }}
};

/* White key semitone offsets across 2 octaves + C */
static const int g_white_semi[NUM_WHITE] = {
    0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 17, 19, 21, 23, 24
};
static const int g_black_pos[10] = {
    0, 1, 3, 4, 5, 7, 8, 10, 11, 12
};
static const int g_black_semi[10] = {
    1, 3, 6, 8, 10, 13, 15, 18, 20, 22
};
static const char *g_white_lbl[NUM_WHITE] = {
    "Z","X","C","V","B","N","M","Q","W","E","R","T","Y","U","I"
};

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HFONT     g_hFontUI;

static FM4_PATCH g_patch;
static int       g_sel_op = 0;
static int       g_octave = 4;
static int       g_chorus = 1;
static int       g_chorus_detune = 6;
static int       g_arp_mode = 0;
static int       g_chord_idx = 0;
static int       g_arp_step = 0;
static int       g_arp_dir = 1;
static int       g_held_semi = -1;
static int       g_playing_semi = -1;
static int       g_mouse_down = 0;
static unsigned int g_rand_seed = 0x51A7U;
static unsigned long g_opl_writes = 0UL;
static char      g_status[144];
static char      g_sbi_path[128] = "PATCH.SBI";

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
}

static void opl_write_port(unsigned int base, unsigned char reg, unsigned char val) {
    int i;
    outp(base, reg);
    for (i = 0; i < 6; i++) (void)inp(OPL_PRI);
    outp(base + 1, val);
    for (i = 0; i < 35; i++) (void)inp(OPL_PRI);
    g_opl_writes++;
}

static void opl3_init(void) {
    int r;
    for (r = 0; r < 245; r++) {
        opl_write_port(OPL_PRI, (unsigned char)r, 0);
        opl_write_port(OPL_SEC, (unsigned char)r, 0);
    }
    /* Enable OPL3 NEW mode + 4-op pairing for ch 0+3 and 1+4 (0x03) */
    opl_write_port(OPL_PRI, 0x01, 0x20); /* waveform select */
    opl_write_port(OPL_SEC, 0x05, 0x01); /* OPL3 enable */
    opl_write_port(OPL_SEC, 0x04, 0x03); /* 4-op enable pairs 0+3 and 1+4 */
}

static unsigned char pack_op_20(const OPL_OP *o) {
    return (unsigned char)((o->am ? 0x80 : 0) |
                           (o->vib ? 0x40 : 0) |
                           (o->eg ? 0x20 : 0) |
                           (o->ksr ? 0x10 : 0) |
                           (o->mult & 0x0F));
}

static unsigned char pack_op_40(const OPL_OP *o) {
    return (unsigned char)(((o->ksl & 3) << 6) | (o->tl & 0x3F));
}

static unsigned char pack_op_60(const OPL_OP *o) {
    return (unsigned char)(((o->ar & 0x0F) << 4) | (o->dr & 0x0F));
}

static unsigned char pack_op_80(const OPL_OP *o) {
    return (unsigned char)(((o->sl & 0x0F) << 4) | (o->rr & 0x0F));
}

static unsigned char pack_op_e0(const OPL_OP *o) {
    return (unsigned char)(o->ws & 0x07);
}

static void apply_patch_to_pair(int pair) {
    int op_i;
    unsigned char off;
    unsigned char c0;
    unsigned char c1;
    const OPL_OP *o;

    if (pair < 0 || pair > 1) return;
    for (op_i = 0; op_i < 4; op_i++) {
        off = g_op4_off[pair][op_i];
        o = &g_patch.op[op_i];
        opl_write_port(OPL_PRI, (unsigned char)(0x20 + off), pack_op_20(o));
        opl_write_port(OPL_PRI, (unsigned char)(0x40 + off), pack_op_40(o));
        opl_write_port(OPL_PRI, (unsigned char)(0x60 + off), pack_op_60(o));
        opl_write_port(OPL_PRI, (unsigned char)(0x80 + off), pack_op_80(o));
        opl_write_port(OPL_PRI, (unsigned char)(0xE0 + off), pack_op_e0(o));
    }
    /* OPL3 4-op algorithm bits: bit0 of C0(ch) and bit0 of C0(ch+3) */
    c0 = (unsigned char)(0x30 | ((g_patch.fb & 7) << 1) | ((g_patch.algo >> 1) & 1));
    c1 = (unsigned char)(0x30 | (g_patch.algo & 1));
    opl_write_port(OPL_PRI, (unsigned char)(0xC0 + pair), c0);
    opl_write_port(OPL_PRI, (unsigned char)(0xC0 + pair + 3), c1);
}

static void apply_patch(void) {
    apply_patch_to_pair(0);
    apply_patch_to_pair(1);
}

static void opl_notes_off(void) {
    opl_write_port(OPL_PRI, 0xB0, 0x00);
    opl_write_port(OPL_PRI, 0xB1, 0x00);
    g_playing_semi = -1;
}

static void opl_note_on(int semi_rel) {
    int midi;
    int oct;
    unsigned int fn;
    unsigned int fn_det;

    apply_patch();
    midi = g_octave * 12 + semi_rel;
    if (midi < 12) midi = 12;
    if (midi > 107) midi = 107;
    oct = (midi / 12) - 1;
    if (oct < 0) oct = 0;
    if (oct > 7) oct = 7;
    fn = g_fnum[midi % 12];

    opl_write_port(OPL_PRI, 0xB0, 0x00);
    opl_write_port(OPL_PRI, 0xA0, (unsigned char)(fn & 0xFF));
    opl_write_port(OPL_PRI, 0xB0, (unsigned char)(0x20 | ((oct & 7) << 2) | ((fn >> 8) & 3)));

    if (g_chorus) {
        fn_det = fn + (unsigned int)g_chorus_detune;
        if (fn_det > 1023U) fn_det = 1023U;
        opl_write_port(OPL_PRI, 0xB1, 0x00);
        opl_write_port(OPL_PRI, 0xA1, (unsigned char)(fn_det & 0xFF));
        opl_write_port(OPL_PRI, 0xB1, (unsigned char)(0x20 | ((oct & 7) << 2) | ((fn_det >> 8) & 3)));
    } else {
        opl_write_port(OPL_PRI, 0xB1, 0x00);
    }
    g_playing_semi = semi_rel;
}

static void load_preset(int idx) {
    if (idx < 0 || idx >= NUM_PRESETS) return;
    g_patch = g_presets[idx];
    apply_patch();
    sprintf(g_status, "Loaded 4-op preset: %s  (%s)", g_patch.name, g_algo_names[g_patch.algo & 3]);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void unpack_op(OPL_OP *o, const unsigned char *b) {
    o->am   = (unsigned char)((b[0] >> 7) & 1);
    o->vib  = (unsigned char)((b[0] >> 6) & 1);
    o->eg   = (unsigned char)((b[0] >> 5) & 1);
    o->ksr  = (unsigned char)((b[0] >> 4) & 1);
    o->mult = (unsigned char)(b[0] & 0x0F);
    o->ksl  = (unsigned char)((b[1] >> 6) & 3);
    o->tl   = (unsigned char)(b[1] & 0x3F);
    o->ar   = (unsigned char)((b[2] >> 4) & 0x0F);
    o->dr   = (unsigned char)(b[2] & 0x0F);
    o->sl   = (unsigned char)((b[3] >> 4) & 0x0F);
    o->rr   = (unsigned char)(b[3] & 0x0F);
    o->ws   = (unsigned char)(b[4] & 0x07);
}

static void pack_op_bytes(const OPL_OP *o, unsigned char *b) {
    b[0] = pack_op_20(o);
    b[1] = pack_op_40(o);
    b[2] = pack_op_60(o);
    b[3] = pack_op_80(o);
    b[4] = pack_op_e0(o);
}

/* Standard 52-byte .SBI load (+ optional 4-op extended bytes 47..56) */
static void load_sbi_dialog(HWND hWnd) {
    OPENFILENAME ofn;
    char szFile[128];
    HFILE hf;
    unsigned char buf[64];
    UINT rd;
    unsigned char m[5], c[5];

    lstrcpy(szFile, g_sbi_path);
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hWnd;
    ofn.lpstrFilter = "Sound Blaster Instrument (*.SBI)\0*.SBI\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = sizeof(szFile);
    ofn.lpstrDefExt = "SBI";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileName(&ofn)) return;

    hf = _lopen(szFile, OF_READ);
    if (hf == HFILE_ERROR) {
        set_status("Could not open .SBI file.");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    rd = _lread(hf, buf, sizeof(buf));
    _lclose(hf);
    if (rd < 47U || buf[0] != 'S' || buf[1] != 'B' || buf[2] != 'I' || buf[3] != 0x1A) {
        set_status("Invalid .SBI header (expected SBI\\x1A).");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    memcpy(g_patch.name, buf + 4, 23);
    g_patch.name[23] = 0;

    /* Standard .SBI ordering: m20, c20, m40, c40, m60, c60, m80, c80, mE0, cE0, C0 */
    m[0] = buf[36]; c[0] = buf[37];
    m[1] = buf[38]; c[1] = buf[39];
    m[2] = buf[40]; c[2] = buf[41];
    m[3] = buf[42]; c[3] = buf[43];
    m[4] = buf[44]; c[4] = buf[45];
    unpack_op(&g_patch.op[0], m);
    unpack_op(&g_patch.op[1], c);
    g_patch.fb = (unsigned char)((buf[46] >> 1) & 7);
    g_patch.algo = (unsigned char)(buf[46] & 3);
    if (rd >= 57U) {
        unpack_op(&g_patch.op[2], buf + 47);
        unpack_op(&g_patch.op[3], buf + 52);
    } else {
        g_patch.op[2] = g_patch.op[0];
        g_patch.op[3] = g_patch.op[1];
    }
    lstrcpy(g_sbi_path, szFile);
    apply_patch();
    sprintf(g_status, "Loaded .SBI: %s (%u bytes)", szFile, rd);
    InvalidateRect(hWnd, NULL, FALSE);
}

static void save_sbi_dialog(HWND hWnd) {
    OPENFILENAME ofn;
    char szFile[128];
    HFILE hf;
    unsigned char buf[57];
    unsigned char m[5], c[5];

    lstrcpy(szFile, g_sbi_path);
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hWnd;
    ofn.lpstrFilter = "Sound Blaster Instrument (*.SBI)\0*.SBI\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = sizeof(szFile);
    ofn.lpstrDefExt = "SBI";
    ofn.Flags = OFN_OVERWRITEPROMPT;
    if (!GetSaveFileName(&ofn)) return;

    memset(buf, 0, sizeof(buf));
    buf[0] = 'S'; buf[1] = 'B'; buf[2] = 'I'; buf[3] = 0x1A;
    lstrcpyn((char *)(buf + 4), g_patch.name, 23);
    pack_op_bytes(&g_patch.op[0], m);
    pack_op_bytes(&g_patch.op[1], c);
    buf[36] = m[0]; buf[37] = c[0];
    buf[38] = m[1]; buf[39] = c[1];
    buf[40] = m[2]; buf[41] = c[2];
    buf[42] = m[3]; buf[43] = c[3];
    buf[44] = m[4]; buf[45] = c[4];
    buf[46] = (unsigned char)(((g_patch.fb & 7) << 1) | (g_patch.algo & 3));
    pack_op_bytes(&g_patch.op[2], buf + 47);
    pack_op_bytes(&g_patch.op[3], buf + 52);

    hf = _lcreat(szFile, 0);
    if (hf == HFILE_ERROR) {
        set_status("Could not create .SBI file.");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    _lwrite(hf, (LPCSTR)buf, sizeof(buf));
    _lclose(hf);
    lstrcpy(g_sbi_path, szFile);
    sprintf(g_status, "Saved .SBI: %s (57 B, std header + 4-op)", szFile);
    InvalidateRect(hWnd, NULL, FALSE);
}

static void adjust_param(int p_idx, int delta) {
    OPL_OP *o = &g_patch.op[g_sel_op];
    int v;
    switch (p_idx) {
    case P_AR:
        v = (int)o->ar + delta;
        if (v < 0) v = 0;
        if (v > 15) v = 15;
        o->ar = (unsigned char)v;
        break;
    case P_DR:
        v = (int)o->dr + delta;
        if (v < 0) v = 0;
        if (v > 15) v = 15;
        o->dr = (unsigned char)v;
        break;
    case P_SL:
        v = (int)o->sl + delta;
        if (v < 0) v = 0;
        if (v > 15) v = 15;
        o->sl = (unsigned char)v;
        break;
    case P_RR:
        v = (int)o->rr + delta;
        if (v < 0) v = 0;
        if (v > 15) v = 15;
        o->rr = (unsigned char)v;
        break;
    case P_TL:
        v = (int)o->tl + delta * 2;
        if (v < 0) v = 0;
        if (v > 63) v = 63;
        o->tl = (unsigned char)v;
        break;
    case P_MULT:
        v = (int)o->mult + delta;
        if (v < 0) v = 0;
        if (v > 15) v = 15;
        o->mult = (unsigned char)v;
        break;
    case P_WS:
        v = (int)o->ws + delta;
        if (v < 0) v = 7;
        if (v > 7) v = 0;
        o->ws = (unsigned char)v;
        break;
    case P_FB:
        v = (int)g_patch.fb + delta;
        if (v < 0) v = 0;
        if (v > 7) v = 7;
        g_patch.fb = (unsigned char)v;
        break;
    case P_VIB:
        o->vib = (unsigned char)(!o->vib);
        break;
    case P_AM:
        o->am = (unsigned char)(!o->am);
        break;
    }
    apply_patch();
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static int get_param_val(int p_idx) {
    const OPL_OP *o = &g_patch.op[g_sel_op];
    switch (p_idx) {
    case P_AR:   return (int)o->ar;
    case P_DR:   return (int)o->dr;
    case P_SL:   return (int)o->sl;
    case P_RR:   return (int)o->rr;
    case P_TL:   return (int)o->tl;
    case P_MULT: return (int)o->mult;
    case P_WS:   return (int)o->ws;
    case P_FB:   return (int)g_patch.fb;
    case P_VIB:  return (int)o->vib;
    case P_AM:   return (int)o->am;
    }
    return 0;
}

/* QWERTY key mapping -> semitone offset (0..24) or -1 */
static int vkey_to_semi(WPARAM vk) {
    switch (vk) {
    case 'Z': return 0;  case 'S': return 1;  case 'X': return 2;  case 'D': return 3;
    case 'C': return 4;  case 'V': return 5;  case 'G': return 6;  case 'B': return 7;
    case 'H': return 8;  case 'N': return 9;  case 'J': return 10; case 'M': return 11;
    case 'Q': return 12; case '2': return 13; case 'W': return 14; case '3': return 15;
    case 'E': return 16; case 'R': return 17; case '5': return 18; case 'T': return 19;
    case '6': return 20; case 'Y': return 21; case '7': return 22; case 'U': return 23;
    case 'I': return 24;
    }
    return -1;
}

/* Hit-test piano keyboard coordinates */
static int pt_to_semi(int x, int y) {
    int i, kx, kw, kh;
    if (y < KBD_TOP || y >= KBD_TOP + KBD_H) return -1;
    x -= 14;
    if (x < 0 || x >= NUM_WHITE * WHITE_W) return -1;
    /* Check black keys first */
    kh = (KBD_H * 6) / 10;
    kw = (WHITE_W * 6) / 10;
    if (y < KBD_TOP + kh) {
        for (i = 0; i < 10; i++) {
            kx = (g_black_pos[i] + 1) * WHITE_W - kw / 2;
            if (x >= kx && x < kx + kw) {
                return g_black_semi[i];
            }
        }
    }
    i = x / WHITE_W;
    if (i >= 0 && i < NUM_WHITE) return g_white_semi[i];
    return -1;
}

static void draw_sunken(HDC hdc, const RECT *rc) {
    HPEN pD, pL, oldP;
    pD = CreatePen(PS_SOLID, 1, RGB(96, 96, 96));
    pL = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    oldP = SelectObject(hdc, pD);
    MoveTo(hdc, rc->left, rc->bottom - 1);
    LineTo(hdc, rc->left, rc->top);
    LineTo(hdc, rc->right - 1, rc->top);
    SelectObject(hdc, pL);
    MoveTo(hdc, rc->left, rc->bottom - 1);
    LineTo(hdc, rc->right - 1, rc->bottom - 1);
    LineTo(hdc, rc->right - 1, rc->top);
    SelectObject(hdc, oldP);
    DeleteObject(pD);
    DeleteObject(pL);
}

/* Draw one operator ADSR envelope curve inside rc */
static void draw_adsr(HDC hdc, int op_i, const RECT *rc, COLORREF col) {
    HBRUSH br;
    HPEN pGrid, pEnv, oldP;
    const OPL_OP *o;
    int x0, y0, w, h;
    int ax, dx, sx, rx, sy;
    char lbl[32];

    br = CreateSolidBrush(RGB(8, 18, 14));
    FillRect(hdc, rc, br);
    DeleteObject(br);
    draw_sunken(hdc, rc);

    o = &g_patch.op[op_i];
    x0 = rc->left + 6;
    y0 = rc->bottom - 8;
    w = rc->right - rc->left - 12;
    h = rc->bottom - rc->top - 22;

    pGrid = CreatePen(PS_SOLID, 1, RGB(22, 48, 36));
    oldP = SelectObject(hdc, pGrid);
    MoveTo(hdc, x0, y0);
    LineTo(hdc, x0 + w, y0);
    SelectObject(hdc, oldP);
    DeleteObject(pGrid);

    /* Compute segment lengths from OPL3 AR/DR/SL/RR */
    ax = x0 + 4 + ((15 - (int)o->ar) * (w / 4)) / 15;
    dx = ax + 6 + ((15 - (int)o->dr) * (w / 4)) / 15;
    sx = dx + w / 4;
    rx = sx + 6 + ((15 - (int)o->rr) * (w / 4)) / 15;
    if (rx > x0 + w) rx = x0 + w;
    sy = y0 - (((15 - (int)o->sl) * h) / 15);

    pEnv = CreatePen(PS_SOLID, op_i == g_sel_op ? 2 : 1, col);
    oldP = SelectObject(hdc, pEnv);
    MoveTo(hdc, x0, y0);
    LineTo(hdc, ax, y0 - h);
    LineTo(hdc, dx, sy);
    LineTo(hdc, sx, sy);
    LineTo(hdc, rx, y0);
    SelectObject(hdc, oldP);
    DeleteObject(pEnv);

    SetTextColor(hdc, col);
    sprintf(lbl, "OP%d%s TL:%02u M:%u W:%u", op_i + 1,
            op_i == g_sel_op ? "*" : "",
            (unsigned int)o->tl, (unsigned int)o->mult, (unsigned int)o->ws);
    TextOut(hdc, rc->left + 6, rc->top + 3, lbl, lstrlen(lbl));
}

static void draw_piano(HDC hdc) {
    RECT krc;
    HBRUSH brW, brB, brHi;
    HPEN pBlk, oldP;
    int i, kx, kw, kh;

    brW = CreateSolidBrush(RGB(252, 252, 252));
    brB = CreateSolidBrush(RGB(24, 24, 28));
    brHi = CreateSolidBrush(RGB(64, 224, 160));
    pBlk = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    oldP = SelectObject(hdc, pBlk);

    for (i = 0; i < NUM_WHITE; i++) {
        krc.left = 14 + i * WHITE_W;
        krc.top = KBD_TOP;
        krc.right = krc.left + WHITE_W;
        krc.bottom = KBD_TOP + KBD_H;
        FillRect(hdc, &krc, (g_playing_semi == g_white_semi[i]) ? brHi : brW);
        Rectangle(hdc, krc.left, krc.top, krc.right, krc.bottom);
        SetTextColor(hdc, RGB(96, 96, 96));
        TextOut(hdc, krc.left + 14, krc.bottom - 18, g_white_lbl[i], 1);
    }

    kw = (WHITE_W * 6) / 10;
    kh = (KBD_H * 6) / 10;
    for (i = 0; i < 10; i++) {
        kx = 14 + (g_black_pos[i] + 1) * WHITE_W - kw / 2;
        krc.left = kx;
        krc.top = KBD_TOP;
        krc.right = kx + kw;
        krc.bottom = KBD_TOP + kh;
        FillRect(hdc, &krc, (g_playing_semi == g_black_semi[i]) ? brHi : brB);
        Rectangle(hdc, krc.left, krc.top, krc.right, krc.bottom);
    }

    SelectObject(hdc, oldP);
    DeleteObject(pBlk);
    DeleteObject(brW);
    DeleteObject(brB);
    DeleteObject(brHi);
}

static void paint_ui(HWND hWnd, HDC hdc) {
    static const COLORREF op_cols[4] = {
        RGB(64, 255, 128), RGB(64, 224, 255), RGB(255, 200, 64), RGB(255, 112, 200)
    };
    RECT rc, adsr, sRc;
    HBRUSH br;
    HFONT oldF;
    int i, r, c;
    char buf[96];

    GetClientRect(hWnd, &rc);
    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    oldF = SelectObject(hdc, g_hFontUI ? g_hFontUI : GetStockObject(SYSTEM_FONT));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));

    /* Current patch info strip */
    sprintf(buf, "Patch: %-12s | %s | Chorus:%s(+%d) | Arp:%s(%s) | Oct:%d",
            g_patch.name, g_algo_names[g_patch.algo & 3],
            g_chorus ? "ON" : "OFF", g_chorus_detune,
            g_arp_names[g_arp_mode], g_chord_names[g_chord_idx], g_octave);
    TextOut(hdc, 14, 66, buf, lstrlen(buf));

    /* Left column parameter value readouts */
    for (i = 0; i < NUM_PARAMS; i++) {
        int y = 114 + i * 17;
        sprintf(buf, "%-3s: %2d", g_param_names[i], get_param_val(i));
        TextOut(hdc, 14, y + 2, buf, lstrlen(buf));
    }

    /* 2x2 ADSR Envelope Graphs on right */
    for (r = 0; r < 2; r++) {
        for (c = 0; c < 2; c++) {
            i = r * 2 + c;
            adsr.left = 200 + c * 212;
            adsr.top = 90 + r * 96;
            adsr.right = adsr.left + 204;
            adsr.bottom = adsr.top + 88;
            draw_adsr(hdc, i, &adsr, op_cols[i]);
        }
    }

    /* Interactive 2-octave Piano Keyboard */
    draw_piano(hdc);

    /* Status bar */
    sRc.left = 14; sRc.top = 394; sRc.right = rc.right - 14; sRc.bottom = 414;
    draw_sunken(hdc, &sRc);
    sprintf(buf, "%s  [OPL3 writes: %lu]", g_status, g_opl_writes);
    TextOut(hdc, 20, 398, buf, lstrlen(buf));

    SelectObject(hdc, oldF);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    int i, semi, x, y, step;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(ANSI_VAR_FONT);
        opl3_init();
        g_patch = g_presets[0];
        apply_patch();
        set_status("4-op OPL3 active (0x388/0x38A). Click piano or press Z..M / Q..I.");

        /* Top row: 6 Preset buttons */
        for (i = 0; i < NUM_PRESETS; i++) {
            CreateWindow("BUTTON", g_presets[i].name, WS_CHILD | WS_VISIBLE,
                14 + i * 100, 8, 96, 22, hWnd, (HMENU)(ID_PRESET0 + i), g_hInst, NULL);
        }
        /* Second row: Algorithm, Chorus, Arp, Chord, Octave, SBI Load/Save, Panic */
        CreateWindow("BUTTON", "Algo", WS_CHILD | WS_VISIBLE,
            14, 34, 52, 24, hWnd, (HMENU)ID_ALGO, g_hInst, NULL);
        CreateWindow("BUTTON", "Chorus", WS_CHILD | WS_VISIBLE,
            70, 34, 62, 24, hWnd, (HMENU)ID_CHORUS, g_hInst, NULL);
        CreateWindow("BUTTON", "Arp", WS_CHILD | WS_VISIBLE,
            136, 34, 48, 24, hWnd, (HMENU)ID_ARP, g_hInst, NULL);
        CreateWindow("BUTTON", "Chord", WS_CHILD | WS_VISIBLE,
            188, 34, 56, 24, hWnd, (HMENU)ID_CHORD, g_hInst, NULL);
        CreateWindow("BUTTON", "Oct-", WS_CHILD | WS_VISIBLE,
            248, 34, 48, 24, hWnd, (HMENU)ID_OCT_DN, g_hInst, NULL);
        CreateWindow("BUTTON", "Oct+", WS_CHILD | WS_VISIBLE,
            300, 34, 48, 24, hWnd, (HMENU)ID_OCT_UP, g_hInst, NULL);
        CreateWindow("BUTTON", "Load .SBI", WS_CHILD | WS_VISIBLE,
            364, 34, 82, 24, hWnd, (HMENU)ID_LOAD_SBI, g_hInst, NULL);
        CreateWindow("BUTTON", "Save .SBI", WS_CHILD | WS_VISIBLE,
            450, 34, 82, 24, hWnd, (HMENU)ID_SAVE_SBI, g_hInst, NULL);
        CreateWindow("BUTTON", "Panic", WS_CHILD | WS_VISIBLE,
            536, 34, 74, 24, hWnd, (HMENU)ID_PANIC, g_hInst, NULL);

        /* Operator selector tabs */
        for (i = 0; i < 4; i++) {
            char lbl[8];
            sprintf(lbl, "OP%d", i + 1);
            CreateWindow("BUTTON", lbl, WS_CHILD | WS_VISIBLE,
                14 + i * 44, 88, 42, 22, hWnd, (HMENU)(ID_OP0 + i), g_hInst, NULL);
        }
        /* Parameter -/+ stepper buttons */
        for (i = 0; i < NUM_PARAMS; i++) {
            int py = 114 + i * 17;
            CreateWindow("BUTTON", "-", WS_CHILD | WS_VISIBLE,
                92, py, 32, 16, hWnd, (HMENU)(ID_PARAM_BASE + i * 2), g_hInst, NULL);
            CreateWindow("BUTTON", "+", WS_CHILD | WS_VISIBLE,
                128, py, 32, 16, hWnd, (HMENU)(ID_PARAM_BASE + i * 2 + 1), g_hInst, NULL);
        }

        SetTimer(hWnd, 1, 110, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam >= ID_PRESET0 && wParam < ID_PRESET0 + NUM_PRESETS) {
            load_preset((int)(wParam - ID_PRESET0));
        } else if (wParam == ID_ALGO) {
            g_patch.algo = (unsigned char)((g_patch.algo + 1) & 3);
            apply_patch();
            sprintf(g_status, "Algorithm: %s", g_algo_names[g_patch.algo]);
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_CHORUS) {
            g_chorus = !g_chorus;
            sprintf(g_status, "Chorus detune: %s", g_chorus ? "ON (dual 4-op)" : "OFF");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_ARP) {
            g_arp_mode = (g_arp_mode + 1) % 5;
            sprintf(g_status, "Arpeggiator: %s", g_arp_names[g_arp_mode]);
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_CHORD) {
            g_chord_idx = (g_chord_idx + 1) & 3;
            sprintf(g_status, "Arp chord: %s", g_chord_names[g_chord_idx]);
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_OCT_DN) {
            if (g_octave > 2) g_octave--;
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_OCT_UP) {
            if (g_octave < 6) g_octave++;
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_LOAD_SBI) {
            load_sbi_dialog(hWnd);
        } else if (wParam == ID_SAVE_SBI) {
            save_sbi_dialog(hWnd);
        } else if (wParam == ID_PANIC) {
            g_held_semi = -1;
            opl_notes_off();
            set_status("All OPL3 voices silenced.");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam >= ID_OP0 && wParam < ID_OP0 + 4) {
            g_sel_op = (int)(wParam - ID_OP0);
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam >= ID_PARAM_BASE && wParam < ID_PARAM_BASE + NUM_PARAMS * 2) {
            int p_idx = (int)(wParam - ID_PARAM_BASE) / 2;
            int delta = ((int)(wParam - ID_PARAM_BASE) & 1) ? 1 : -1;
            adjust_param(p_idx, delta);
        }
        SetFocus(hWnd);
        return 0;

    case WM_LBUTTONDOWN:
        x = (int)LOWORD(lParam);
        y = (int)HIWORD(lParam);
        semi = pt_to_semi(x, y);
        if (semi >= 0) {
            g_mouse_down = 1;
            g_held_semi = semi;
            g_arp_step = 0;
            g_arp_dir = 1;
            opl_note_on(semi);
            SetCapture(hWnd);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_MOUSEMOVE:
        if (g_mouse_down) {
            x = (int)LOWORD(lParam);
            y = (int)HIWORD(lParam);
            semi = pt_to_semi(x, y);
            if (semi >= 0 && semi != g_held_semi) {
                g_held_semi = semi;
                opl_note_on(semi);
                InvalidateRect(hWnd, NULL, FALSE);
            }
        }
        return 0;

    case WM_LBUTTONUP:
        if (g_mouse_down) {
            g_mouse_down = 0;
            g_held_semi = -1;
            opl_notes_off();
            ReleaseCapture();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_KEYDOWN:
        if ((lParam & 0x40000000L) != 0) return 0; /* ignore repeat */
        semi = vkey_to_semi(wParam);
        if (semi >= 0) {
            g_held_semi = semi;
            g_arp_step = 0;
            g_arp_dir = 1;
            opl_note_on(semi);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_KEYUP:
        semi = vkey_to_semi(wParam);
        if (semi >= 0 && semi == g_held_semi) {
            g_held_semi = -1;
            opl_notes_off();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_TIMER:
        if (g_arp_mode != 0 && g_held_semi >= 0) {
            if (g_arp_mode == 1) { /* UP */
                step = g_arp_step & 3;
                g_arp_step++;
            } else if (g_arp_mode == 2) { /* DOWN */
                step = 3 - (g_arp_step & 3);
                g_arp_step++;
            } else if (g_arp_mode == 3) { /* UP/DN */
                step = g_arp_step;
                g_arp_step += g_arp_dir;
                if (g_arp_step >= 3) g_arp_dir = -1;
                if (g_arp_step <= 0) g_arp_dir = 1;
            } else { /* RAND */
                g_rand_seed = g_rand_seed * 25173U + 13849U;
                step = (int)((g_rand_seed >> 8) & 3U);
            }
            opl_note_on(g_held_semi + (int)g_chords[g_chord_idx][step & 3]);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_ui(hWnd, hdc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        opl_notes_off();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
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
    wc.lpszClassName = "Synth92Class";
    if (!RegisterClass(&wc)) {
        return 0;
    }

    hWnd = CreateWindow("Synth92Class", "SYNTH92 4-Operator OPL3 FM Patch Synthesizer",
        WS_OVERLAPPEDWINDOW, 30, 20, 636, 448, NULL, NULL, hInst, NULL);
    if (!hWnd) {
        return 0;
    }
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
