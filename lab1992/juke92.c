#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * JUKE92.EXE - HTTPS .MID / .MOD Jukebox with Direct Yamaha OPL3 FM Engine
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Fetches compact .MID (SMF format 0/1) and .MOD (ProTracker 4-ch) files over
 * native TLS 1.3 (tls92 + net92) or local disk, and drives direct Yamaha OPL3
 * registers (0x388/0x389 outp) with 9 hardware FM voices, live piano-roll
 * history, per-voice VU meters, and OPL3 register write counters.
 * Includes 3 built-in classic demo tracks so it plays immediately offline.
 */

#define ID_URL        201
#define ID_FETCH      202
#define ID_LOCAL      203
#define ID_PREV       204
#define ID_PLAY       205
#define ID_PAUSE      206
#define ID_STOP       207
#define ID_NEXT       208
#define ID_DEMO1      209
#define ID_DEMO2      210
#define ID_DEMO3      211

#define OPL_BASE      0x388
#define OPL_VOICES    9
#define DATA_CAP      49152UL
#define URL_CAP       256
#define HDR_CAP       2048
#define NET_RX_CAP    1024
#define MAX_TRK       12
#define ROLL_COLS     64

/* Playback modes */
#define MODE_IDLE     0
#define MODE_DEMO     1
#define MODE_MIDI     2
#define MODE_MOD      3

/* OPL3 2-op operator register offsets for channels 0..8 */
static const unsigned char g_opl_mod[9] = { 0, 1, 2, 8, 9, 10, 16, 17, 18 };
static const unsigned char g_opl_car[9] = { 3, 4, 5, 11, 12, 13, 19, 20, 21 };

/* OPL3 F-numbers for one octave (C..B) at block 4 */
static const unsigned int g_opl_fnum[12] = {
    344, 365, 387, 410, 435, 461, 488, 517, 547, 580, 615, 651
};

static const char *g_note_names[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

/* 8 built-in classic 2-op OPL3 patches (11 bytes each):
 * m20, m40, m60, m80, mE0, c20, c40, c60, c80, cE0, cC0 */
static const unsigned char g_patches[8][11] = {
    /* 0: Bright FM Piano */
    { 0x21, 0x18, 0xF2, 0x74, 0x00, 0x21, 0x00, 0xF2, 0x75, 0x00, 0x04 },
    /* 1: Punchy FM Bass */
    { 0x20, 0x16, 0xF3, 0x65, 0x01, 0x21, 0x00, 0xF3, 0x76, 0x00, 0x06 },
    /* 2: Synth Brass */
    { 0x21, 0x12, 0xA2, 0x45, 0x00, 0x21, 0x00, 0xB2, 0x55, 0x02, 0x08 },
    /* 3: Glass Lead */
    { 0x22, 0x1A, 0xE3, 0x64, 0x00, 0x21, 0x00, 0xF2, 0x74, 0x01, 0x04 },
    /* 4: Warm String Pad */
    { 0x61, 0x1E, 0x61, 0x33, 0x00, 0x61, 0x04, 0x61, 0x43, 0x00, 0x02 },
    /* 5: Retro Square Chip */
    { 0x21, 0x20, 0xF0, 0xF2, 0x06, 0x21, 0x02, 0xF0, 0xF4, 0x06, 0x00 },
    /* 6: Crystal Bell */
    { 0x23, 0x0C, 0xF2, 0x32, 0x00, 0x21, 0x00, 0xF1, 0x52, 0x00, 0x02 },
    /* 7: FM Drum / Perc */
    { 0x01, 0x00, 0xFA, 0xFA, 0x03, 0x00, 0x00, 0xFB, 0xFA, 0x02, 0x0E }
};

static const char *g_demo_names[3] = {
    "Cyber Canyon 92 (Synth Fusion)",
    "Bach Invention #4 (D Minor)",
    "Midnight AdLib (DOS Groove)"
};

/* Demo track 0..2: 32-step 4-voice patterns (MIDI note, 0=rest) */
static const unsigned char g_demo_bpm[3] = { 132, 112, 124 };
static const unsigned char g_demo_patch[3][4] = {
    { 2, 1, 4, 3 }, /* Brass, Bass, Pad, Lead */
    { 6, 0, 6, 0 }, /* Harpsichord/Bell duet */
    { 3, 1, 5, 2 }  /* Lead, Bass, Square Arp, Brass */
};

static const unsigned char g_demo_v0[3][32] = {
    { 69,0,72,74, 76,0,74,72, 69,0,67,69, 72,0,0,0,
      74,0,76,79, 81,0,79,76, 74,0,72,69, 71,0,72,0 },
    { 62,64,65,67, 69,70,69,67, 65,69,74,69, 64,69,73,69,
      62,65,69,74, 76,74,72,70, 69,67,65,64, 62,0,62,0 },
    { 64,64,67,64, 71,69,67,64, 60,60,64,60, 67,64,62,60,
      62,62,66,62, 69,66,64,62, 59,62,66,71, 69,67,66,0 }
};

static const unsigned char g_demo_v1[3][32] = {
    { 45,45,57,45, 45,45,57,45, 41,41,53,41, 41,41,53,41,
      48,48,60,48, 48,48,60,48, 43,43,55,43, 43,45,47,43 },
    { 50,0,50,52, 53,55,57,55, 53,0,50,0, 45,0,57,45,
      50,53,57,50, 48,52,55,48, 45,49,52,45, 50,0,50,0 },
    { 40,40,52,40, 40,52,40,47, 36,36,48,36, 36,48,36,43,
      38,38,50,38, 38,50,38,45, 35,35,47,35, 35,47,43,40 }
};

static const unsigned char g_demo_v2[3][32] = {
    { 60,64,69,64, 60,64,69,64, 57,60,65,60, 57,60,65,60,
      60,64,67,64, 60,64,67,64, 59,62,67,62, 59,62,67,62 },
    { 0,0,57,0, 0,0,62,0, 0,0,57,0, 0,0,55,0,
      0,0,57,0, 0,0,60,0, 0,0,55,0, 0,0,57,0 },
    { 52,55,59,55, 52,55,59,55, 48,52,55,52, 48,52,55,52,
      50,54,57,54, 50,54,57,54, 47,50,54,50, 47,54,59,54 }
};

static const unsigned char g_demo_v3[3][32] = {
    { 0,0,0,0, 76,72,76,79, 0,0,0,0, 72,69,72,76,
      0,0,0,0, 79,76,79,84, 0,0,0,0, 74,71,67,71 },
    { 74,72,70,69, 67,65,64,62, 65,64,62,60, 57,61,64,69,
      74,70,67,65, 64,67,70,74, 73,69,64,61, 62,0,0,0 },
    { 0,71,0,67, 0,74,0,71, 0,67,0,64, 0,72,0,67,
      0,69,0,66, 0,74,0,69, 0,66,0,62, 71,0,67,0 }
};

/* Amiga ProTracker period table (octaves 1..3, 36 semitones) */
static const unsigned int g_mod_periods[36] = {
    856,808,762,720,678,640,604,570,538,508,480,453,
    428,404,381,360,339,320,302,285,269,254,240,226,
    214,202,190,180,170,160,151,143,135,127,120,113
};

typedef struct {
    int active;
    int midi_ch;
    int note;
    int vel;
    int meter;
    unsigned long age;
} OPL_VOICE;

typedef struct {
    unsigned long start;
    unsigned long end;
    unsigned long pos;
    unsigned long next_tick;
    unsigned char run_stat;
    int done;
} MIDI_TRK;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hUrl;
static HFONT     g_hFontUI;

static HGLOBAL   g_hData = NULL;
static unsigned char FAR *g_lpData = NULL;
static unsigned long g_data_len = 0UL;

static OPL_VOICE g_voices[OPL_VOICES];
static int       g_ch_patch[16];
static unsigned char g_roll[OPL_VOICES][ROLL_COLS];
static int       g_roll_col = 0;

/* OPL3 hardware counters */
static unsigned long g_opl_writes = 0UL;
static unsigned long g_opl_wps = 0UL;
static unsigned long g_opl_wps_acc = 0UL;
static unsigned long g_last_wps_ms = 0UL;
static unsigned char g_last_reg = 0;
static unsigned char g_last_val = 0;

/* Sequencer state */
static int       g_mode = MODE_IDLE;
static int       g_playing = 0;
static int       g_paused = 0;
static int       g_demo_idx = 0;
static unsigned long g_last_ms = 0UL;
static unsigned long g_step_acc = 0UL;
static int       g_step = 0;
static unsigned long g_tick_pos = 0UL;
static unsigned long g_voice_age = 1UL;
static unsigned long g_bpm = 120UL;

/* SMF MIDI state */
static MIDI_TRK  g_mtrk[MAX_TRK];
static int       g_midi_ntrks = 0;
static unsigned int  g_midi_tpqn = 120U;
static unsigned long g_midi_us_per_qn = 500000UL;
static unsigned long g_midi_us_rem = 0UL;

/* ProTracker MOD state */
static char      g_mod_title[24];
static int       g_mod_nch = 4;
static int       g_mod_song_len = 0;
static int       g_mod_num_pats = 0;
static unsigned char g_mod_orders[128];
static unsigned long g_mod_pat_off = 1084UL;
static int       g_mod_ord = 0;
static int       g_mod_row = 0;
static int       g_mod_speed = 6;
static int       g_mod_bpm = 125;

static char      g_url_buf[URL_CAP];
static char      g_status[144];
static char      g_track_label[96];
static unsigned char g_rx_tmp[NET_RX_CAP];
static unsigned char g_hdr_buf[HDR_CAP];

static char to_lower_ch(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static int ieq_n(const char *a, const char *b, unsigned int n) {
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (to_lower_ch(a[i]) != to_lower_ch(b[i])) return 0;
        if (a[i] == 0) return 1;
    }
    return 1;
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
}

/* Direct Yamaha OPL3 register write (0x388/0x389) with hardware delays */
static void opl_write(unsigned char reg, unsigned char val) {
    int i;
    outp(OPL_BASE, reg);
    for (i = 0; i < 6; i++) {
        (void)inp(OPL_BASE);
    }
    outp(OPL_BASE + 1, val);
    for (i = 0; i < 35; i++) {
        (void)inp(OPL_BASE);
    }
    g_opl_writes++;
    g_opl_wps_acc++;
    g_last_reg = reg;
    g_last_val = val;
}

static void opl_load_patch(int ch, int patch_idx) {
    const unsigned char *p;
    unsigned char m;
    unsigned char c;
    if (ch < 0 || ch >= OPL_VOICES) return;
    if (patch_idx < 0 || patch_idx >= 8) patch_idx = 0;
    p = g_patches[patch_idx];
    m = g_opl_mod[ch];
    c = g_opl_car[ch];
    opl_write((unsigned char)(0x20 + m), p[0]);
    opl_write((unsigned char)(0x40 + m), p[1]);
    opl_write((unsigned char)(0x60 + m), p[2]);
    opl_write((unsigned char)(0x80 + m), p[3]);
    opl_write((unsigned char)(0xE0 + m), p[4]);
    opl_write((unsigned char)(0x20 + c), p[5]);
    opl_write((unsigned char)(0x40 + c), p[6]);
    opl_write((unsigned char)(0x60 + c), p[7]);
    opl_write((unsigned char)(0x80 + c), p[8]);
    opl_write((unsigned char)(0xE0 + c), p[9]);
    opl_write((unsigned char)(0xC0 + ch), p[10]);
}

static void opl_init(void) {
    int r;
    int ch;
    for (r = 0; r < 245; r++) {
        opl_write((unsigned char)r, 0);
    }
    /* Enable waveform select (OPL2/OPL3) */
    opl_write(0x01, 0x20);
    for (ch = 0; ch < OPL_VOICES; ch++) {
        opl_load_patch(ch, ch % 6);
        g_voices[ch].active = 0;
        g_voices[ch].midi_ch = 0;
        g_voices[ch].note = 0;
        g_voices[ch].vel = 0;
        g_voices[ch].meter = 0;
        g_voices[ch].age = 0UL;
    }
    for (ch = 0; ch < 16; ch++) {
        g_ch_patch[ch] = ch % 6;
    }
    g_ch_patch[9] = 7; /* GM drum channel */
}

static void opl_voice_off(int ch) {
    if (ch < 0 || ch >= OPL_VOICES) return;
    opl_write((unsigned char)(0xB0 + ch), 0x00);
    g_voices[ch].active = 0;
    g_voices[ch].note = 0;
}

static void opl_all_off(void) {
    int ch;
    for (ch = 0; ch < OPL_VOICES; ch++) {
        opl_voice_off(ch);
        g_voices[ch].meter = 0;
    }
}

static void opl_note_on_voice(int v, int midi_ch, int note, int vel, int patch) {
    int oct;
    int semi;
    unsigned int fn;
    unsigned char tl;
    const unsigned char *p;

    if (v < 0 || v >= OPL_VOICES) return;
    if (note < 12) note = 12;
    if (note > 107) note = 107;
    if (vel < 1) vel = 96;
    if (vel > 127) vel = 127;

    opl_load_patch(v, patch);
    p = g_patches[patch & 7];
    /* Velocity attenuation on carrier total level */
    tl = (unsigned char)((p[6] & 0x3F) + ((127 - vel) >> 3));
    if (tl > 63) tl = 63;
    opl_write((unsigned char)(0x40 + g_opl_car[v]), (unsigned char)((p[6] & 0xC0) | tl));

    oct = (note / 12) - 1;
    if (oct < 0) oct = 0;
    if (oct > 7) oct = 7;
    semi = note % 12;
    fn = g_opl_fnum[semi];

    opl_write((unsigned char)(0xB0 + v), 0x00);
    opl_write((unsigned char)(0xA0 + v), (unsigned char)(fn & 0xFF));
    opl_write((unsigned char)(0xB0 + v),
              (unsigned char)(0x20 | ((oct & 7) << 2) | ((fn >> 8) & 3)));

    g_voices[v].active = 1;
    g_voices[v].midi_ch = midi_ch;
    g_voices[v].note = note;
    g_voices[v].vel = vel;
    g_voices[v].meter = vel;
    g_voices[v].age = g_voice_age++;
}

static int alloc_voice(int midi_ch, int note) {
    int i;
    int best;
    unsigned long oldest;
    /* Reuse same voice if retriggering */
    for (i = 0; i < OPL_VOICES; i++) {
        if (g_voices[i].active && g_voices[i].midi_ch == midi_ch && g_voices[i].note == note) {
            return i;
        }
    }
    for (i = 0; i < OPL_VOICES; i++) {
        if (!g_voices[i].active) return i;
    }
    best = 0;
    oldest = g_voices[0].age;
    for (i = 1; i < OPL_VOICES; i++) {
        if (g_voices[i].age < oldest) {
            oldest = g_voices[i].age;
            best = i;
        }
    }
    return best;
}

static void midi_note_on(int ch, int note, int vel) {
    int v;
    int patch;
    if (vel == 0) {
        for (v = 0; v < OPL_VOICES; v++) {
            if (g_voices[v].active && g_voices[v].midi_ch == ch && g_voices[v].note == note) {
                opl_voice_off(v);
            }
        }
        return;
    }
    v = alloc_voice(ch, note);
    patch = (ch == 9) ? 7 : g_ch_patch[ch & 15];
    opl_note_on_voice(v, ch, (ch == 9) ? (36 + (note % 18)) : note, vel, patch);
}

static void midi_note_off(int ch, int note) {
    int v;
    for (v = 0; v < OPL_VOICES; v++) {
        if (g_voices[v].active && g_voices[v].midi_ch == ch && g_voices[v].note == note) {
            opl_voice_off(v);
        }
    }
}

static int gm_to_opl_patch(int prog) {
    if (prog < 8)  return 0; /* Piano */
    if (prog < 16) return 6; /* Chromatic/Bell */
    if (prog < 24) return 0; /* Organ */
    if (prog < 32) return 5; /* Guitar */
    if (prog < 40) return 1; /* Bass */
    if (prog < 56) return 4; /* Strings */
    if (prog < 72) return 2; /* Brass */
    if (prog < 88) return 3; /* Lead */
    return 4;
}

static void push_roll_column(void) {
    int v;
    for (v = 0; v < OPL_VOICES; v++) {
        g_roll[v][g_roll_col] = g_voices[v].active ? (unsigned char)g_voices[v].note : 0;
    }
    g_roll_col = (g_roll_col + 1) % ROLL_COLS;
}

/* ---- Built-in Demo Sequencer ---- */
static void start_demo(int idx) {
    if (idx < 0) idx = 0;
    if (idx > 2) idx = 2;
    opl_all_off();
    memset(g_roll, 0, sizeof(g_roll));
    g_roll_col = 0;
    g_demo_idx = idx;
    g_mode = MODE_DEMO;
    g_playing = 1;
    g_paused = 0;
    g_step = 0;
    g_step_acc = 1000UL;
    g_tick_pos = 0UL;
    g_bpm = (unsigned long)g_demo_bpm[idx];
    g_last_ms = GetTickCount();
    wsprintf(g_track_label, "DEMO %d: %s", idx + 1, (LPSTR)g_demo_names[idx]);
    set_status("Playing offline demo track via direct OUT 388h/389h OPL3!");
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void tick_demo(unsigned long dt_ms) {
    unsigned long step_ms;
    int s;
    int n;

    step_ms = 60000UL / (g_bpm * 2UL); /* 8th-note steps */
    g_step_acc += dt_ms;
    if (g_step_acc < step_ms) return;
    g_step_acc -= step_ms;

    s = g_step & 31;
    n = (int)g_demo_v0[g_demo_idx][s];
    if (n > 0) opl_note_on_voice(0, 0, n, 118, g_demo_patch[g_demo_idx][0]);
    else opl_voice_off(0);

    n = (int)g_demo_v1[g_demo_idx][s];
    if (n > 0) opl_note_on_voice(1, 1, n, 108, g_demo_patch[g_demo_idx][1]);
    else opl_voice_off(1);

    n = (int)g_demo_v2[g_demo_idx][s];
    if (n > 0) opl_note_on_voice(2, 2, n, 82, g_demo_patch[g_demo_idx][2]);
    else opl_voice_off(2);

    n = (int)g_demo_v3[g_demo_idx][s];
    if (n > 0) opl_note_on_voice(3, 3, n, 96, g_demo_patch[g_demo_idx][3]);
    else opl_voice_off(3);

    /* Subtle FM kick/hihat groove on voices 4 & 5 */
    if ((s & 3) == 0) opl_note_on_voice(4, 9, 36, 90, 7);
    else if ((s & 1) == 1) opl_note_on_voice(5, 9, 60, 50, 7);
    else opl_voice_off(5);

    push_roll_column();
    g_step = (g_step + 1) & 31;
    g_tick_pos++;
}

/* ---- Standard MIDI File (.MID) Parser & Sequencer ---- */
static unsigned int read_be16(const unsigned char FAR *p) {
    return ((unsigned int)p[0] << 8) | (unsigned int)p[1];
}

static unsigned long read_be32(const unsigned char FAR *p) {
    return ((unsigned long)p[0] << 24) |
           ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8) |
           (unsigned long)p[3];
}

static unsigned long read_vlq(unsigned long *pos, unsigned long end) {
    unsigned long val;
    unsigned char b;
    int i;
    val = 0UL;
    for (i = 0; i < 4 && *pos < end; i++) {
        b = g_lpData[*pos];
        (*pos)++;
        val = (val << 7) | (unsigned long)(b & 0x7F);
        if ((b & 0x80) == 0) break;
    }
    return val;
}

static int parse_midi_data(unsigned long len) {
    unsigned long pos;
    unsigned long hdr_len;
    unsigned long trk_len;
    int ntrks;
    int t;
    unsigned int div;

    if (!g_lpData || len < 14UL) return 0;
    if (g_lpData[0] != 'M' || g_lpData[1] != 'T' || g_lpData[2] != 'h' || g_lpData[3] != 'd') {
        return 0;
    }
    hdr_len = read_be32(g_lpData + 4);
    ntrks = (int)read_be16(g_lpData + 10);
    div = read_be16(g_lpData + 12);
    if (div == 0U || (div & 0x8000U)) div = 120U;
    g_midi_tpqn = div;
    g_midi_us_per_qn = 500000UL;
    g_bpm = 120UL;
    g_midi_us_rem = 0UL;

    pos = 8UL + hdr_len;
    g_midi_ntrks = 0;
    for (t = 0; t < ntrks && g_midi_ntrks < MAX_TRK && pos + 8UL <= len; t++) {
        if (g_lpData[pos] != 'M' || g_lpData[pos + 1] != 'T' ||
            g_lpData[pos + 2] != 'r' || g_lpData[pos + 3] != 'k') {
            break;
        }
        trk_len = read_be32(g_lpData + pos + 4);
        pos += 8UL;
        if (pos + trk_len > len) trk_len = len - pos;
        g_mtrk[g_midi_ntrks].start = pos;
        g_mtrk[g_midi_ntrks].end = pos + trk_len;
        g_mtrk[g_midi_ntrks].pos = pos;
        g_mtrk[g_midi_ntrks].run_stat = 0;
        g_mtrk[g_midi_ntrks].done = 0;
        g_mtrk[g_midi_ntrks].next_tick = read_vlq(&g_mtrk[g_midi_ntrks].pos,
                                                  g_mtrk[g_midi_ntrks].end);
        g_midi_ntrks++;
        pos += trk_len;
    }
    if (g_midi_ntrks == 0) return 0;
    g_tick_pos = 0UL;
    g_mode = MODE_MIDI;
    g_playing = 1;
    g_paused = 0;
    g_last_ms = GetTickCount();
    memset(g_roll, 0, sizeof(g_roll));
    g_roll_col = 0;
    opl_all_off();
    return 1;
}

static void tick_midi(unsigned long dt_ms) {
    unsigned long ticks_add;
    unsigned long total_us;
    unsigned long us_per_tick;
    int t;
    int active_trks;
    unsigned char st;
    unsigned char d1;
    unsigned char d2;
    unsigned char meta;
    unsigned long mlen;
    MIDI_TRK *tr;

    if (g_midi_us_per_qn == 0UL) g_midi_us_per_qn = 500000UL;
    us_per_tick = g_midi_us_per_qn / (unsigned long)g_midi_tpqn;
    if (us_per_tick < 100UL) us_per_tick = 100UL;
    total_us = dt_ms * 1000UL + g_midi_us_rem;
    ticks_add = total_us / us_per_tick;
    g_midi_us_rem = total_us % us_per_tick;
    if (ticks_add > 200UL) ticks_add = 200UL;
    g_tick_pos += ticks_add;

    active_trks = 0;
    for (t = 0; t < g_midi_ntrks; t++) {
        tr = &g_mtrk[t];
        if (tr->done) continue;
        active_trks++;
        while (!tr->done && tr->next_tick <= g_tick_pos) {
            if (tr->pos >= tr->end) {
                tr->done = 1;
                break;
            }
            st = g_lpData[tr->pos];
            if (st & 0x80) {
                tr->pos++;
                if (st < 0xF0) tr->run_stat = st;
            } else {
                st = tr->run_stat;
            }
            if (st == 0xFF) {
                if (tr->pos >= tr->end) { tr->done = 1; break; }
                meta = g_lpData[tr->pos++];
                mlen = read_vlq(&tr->pos, tr->end);
                if (meta == 0x2F) {
                    tr->done = 1;
                    break;
                } else if (meta == 0x51 && mlen == 3UL && tr->pos + 3UL <= tr->end) {
                    g_midi_us_per_qn = ((unsigned long)g_lpData[tr->pos] << 16) |
                                       ((unsigned long)g_lpData[tr->pos + 1] << 8) |
                                       (unsigned long)g_lpData[tr->pos + 2];
                    if (g_midi_us_per_qn > 10000UL) {
                        g_bpm = 60000000UL / g_midi_us_per_qn;
                    }
                }
                tr->pos += mlen;
            } else if (st == 0xF0 || st == 0xF7) {
                mlen = read_vlq(&tr->pos, tr->end);
                tr->pos += mlen;
            } else {
                unsigned char hi = st & 0xF0;
                unsigned char ch = st & 0x0F;
                if (hi == 0xC0 || hi == 0xD0) {
                    d1 = (tr->pos < tr->end) ? g_lpData[tr->pos++] : 0;
                    if (hi == 0xC0 && ch != 9) {
                        g_ch_patch[ch] = gm_to_opl_patch((int)d1);
                    }
                } else {
                    d1 = (tr->pos < tr->end) ? g_lpData[tr->pos++] : 0;
                    d2 = (tr->pos < tr->end) ? g_lpData[tr->pos++] : 0;
                    if (hi == 0x90) midi_note_on((int)ch, (int)d1, (int)d2);
                    else if (hi == 0x80) midi_note_off((int)ch, (int)d1);
                }
            }
            if (!tr->done) {
                if (tr->pos >= tr->end) tr->done = 1;
                else tr->next_tick += read_vlq(&tr->pos, tr->end);
            }
        }
    }
    if (ticks_add > 0UL) {
        push_roll_column();
    }
    if (active_trks == 0) {
        /* Loop smoothly */
        parse_midi_data(g_data_len);
    }
}

/* ---- Compact ProTracker .MOD Parser & Sequencer ---- */
static int period_to_midi(unsigned int per) {
    int i;
    int best;
    unsigned int best_diff;
    unsigned int diff;
    if (per == 0U) return 0;
    best = 0;
    best_diff = 65535U;
    for (i = 0; i < 36; i++) {
        diff = (per > g_mod_periods[i]) ? (per - g_mod_periods[i]) : (g_mod_periods[i] - per);
        if (diff < best_diff) {
            best_diff = diff;
            best = i;
        }
    }
    return 48 + best; /* C3..B5 */
}

static int parse_mod_data(unsigned long len) {
    int i;
    int maxp;
    char sig[5];

    if (!g_lpData || len < 1084UL) return 0;
    for (i = 0; i < 4; i++) sig[i] = (char)g_lpData[1080UL + (unsigned long)i];
    sig[4] = 0;
    if (strcmp(sig, "M.K.") == 0 || strcmp(sig, "4CHN") == 0 || strcmp(sig, "FLT4") == 0) {
        g_mod_nch = 4;
    } else if (strcmp(sig, "6CHN") == 0) {
        g_mod_nch = 6;
    } else if (strcmp(sig, "8CHN") == 0) {
        g_mod_nch = 8;
    } else {
        return 0;
    }

    for (i = 0; i < 20; i++) {
        char c = (char)g_lpData[i];
        g_mod_title[i] = (c >= 32 && c < 127) ? c : ' ';
    }
    g_mod_title[20] = 0;

    g_mod_song_len = (int)g_lpData[950];
    if (g_mod_song_len < 1 || g_mod_song_len > 128) g_mod_song_len = 1;
    maxp = 0;
    for (i = 0; i < 128; i++) {
        g_mod_orders[i] = g_lpData[952 + i];
        if ((int)g_mod_orders[i] > maxp) maxp = (int)g_mod_orders[i];
    }
    g_mod_num_pats = maxp + 1;
    g_mod_pat_off = 1084UL;
    g_mod_ord = 0;
    g_mod_row = 0;
    g_mod_speed = 6;
    g_mod_bpm = 125;
    g_bpm = 125UL;
    g_step_acc = 0UL;
    g_tick_pos = 0UL;
    g_mode = MODE_MOD;
    g_playing = 1;
    g_paused = 0;
    g_last_ms = GetTickCount();
    memset(g_roll, 0, sizeof(g_roll));
    g_roll_col = 0;
    opl_all_off();
    return 1;
}

static void tick_mod(unsigned long dt_ms) {
    unsigned long row_ms;
    unsigned long pat_sz;
    unsigned long row_off;
    unsigned long cell_off;
    int pat;
    int ch;
    unsigned char b0, b1, b2, b3;
    unsigned int per;
    int samp;
    int eff;
    int eff_arg;
    int note;

    row_ms = (unsigned long)g_mod_speed * (2500UL / (unsigned long)(g_mod_bpm > 32 ? g_mod_bpm : 125));
    if (row_ms < 20UL) row_ms = 20UL;
    g_step_acc += dt_ms;
    if (g_step_acc < row_ms) return;
    g_step_acc -= row_ms;

    pat = (int)g_mod_orders[g_mod_ord];
    pat_sz = (unsigned long)g_mod_nch * 4UL * 64UL;
    row_off = g_mod_pat_off + (unsigned long)pat * pat_sz +
              (unsigned long)g_mod_row * (unsigned long)g_mod_nch * 4UL;
    if (row_off + (unsigned long)g_mod_nch * 4UL > g_data_len) {
        g_mod_ord = 0;
        g_mod_row = 0;
        return;
    }

    for (ch = 0; ch < g_mod_nch && ch < OPL_VOICES; ch++) {
        cell_off = row_off + (unsigned long)ch * 4UL;
        b0 = g_lpData[cell_off];
        b1 = g_lpData[cell_off + 1];
        b2 = g_lpData[cell_off + 2];
        b3 = g_lpData[cell_off + 3];
        per = (((unsigned int)b0 & 0x0FU) << 8) | (unsigned int)b1;
        samp = (int)((b0 & 0xF0) | ((b2 >> 4) & 0x0F));
        eff = (int)(b2 & 0x0F);
        eff_arg = (int)b3;
        if (per > 0U) {
            note = period_to_midi(per);
            opl_note_on_voice(ch, ch, note, 110, (samp > 0 ? samp : ch) % 7);
        }
        if (eff == 0x0F && eff_arg > 0) {
            if (eff_arg < 32) g_mod_speed = eff_arg;
            else { g_mod_bpm = eff_arg; g_bpm = (unsigned long)eff_arg; }
        }
    }
    push_roll_column();
    g_tick_pos++;
    g_mod_row++;
    if (g_mod_row >= 64) {
        g_mod_row = 0;
        g_mod_ord++;
        if (g_mod_ord >= g_mod_song_len) g_mod_ord = 0;
    }
}

/* ---- Local File Loader ---- */
static void load_local_file(HWND hWnd) {
    char path[128];
    HFILE hf;
    UINT rd;
    unsigned long total;
    char msg[144];

    GetWindowText(g_hUrl, path, sizeof(path) - 1);
    path[sizeof(path) - 1] = 0;
    if (ieq_n(path, "http://", 7U) || ieq_n(path, "https://", 8U)) {
        lstrcpy(path, "C:\\WINDOWS\\CANYON.MID");
    }
    hf = _lopen(path, OF_READ);
    if (hf == HFILE_ERROR) {
        wsprintf(msg, "Cannot open local file: %s", (LPSTR)path);
        set_status(msg);
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    total = 0UL;
    while (total < DATA_CAP) {
        rd = _lread(hf, g_rx_tmp, (UINT)((DATA_CAP - total > NET_RX_CAP) ? NET_RX_CAP : (DATA_CAP - total)));
        if (rd == 0U || rd == (UINT)HFILE_ERROR) break;
        _fmemcpy(g_lpData + total, g_rx_tmp, rd);
        total += (unsigned long)rd;
    }
    _lclose(hf);
    g_data_len = total;

    if (parse_midi_data(g_data_len)) {
        wsprintf(g_track_label, "MID: %s (%lu B, %d trks)", (LPSTR)path, g_data_len, g_midi_ntrks);
        set_status("Playing local .MID via direct Yamaha OPL3 (0x388/0x389)!");
    } else if (parse_mod_data(g_data_len)) {
        wsprintf(g_track_label, "MOD: %s (%d ch, %lu B)", (LPSTR)g_mod_title, g_mod_nch, g_data_len);
        set_status("Playing local .MOD via direct Yamaha OPL3 (0x388/0x389)!");
    } else {
        set_status("Unrecognized format (expected .MID MThd or .MOD M.K.).");
    }
    InvalidateRect(hWnd, NULL, FALSE);
}

/* ---- HTTPS Fetch via tls92 + net92 ---- */
static int juk_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    NET92_TCP *tcp;
    unsigned int sent;
    int r;
    tcp = (NET92_TCP *)io;
    sent = 0U;
    while (sent < len) {
        r = net92_tcp_send(tcp, buf + sent, len - sent);
        if (r < 0) return r;
        if (r == 0) break;
        sent += (unsigned int)r;
    }
    return (int)sent;
}

static int juk_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static int parse_url(const char *url, int *is_https, char *host, int hcap,
                     unsigned int *port, char *path, int pcap) {
    const char *p;
    int i;
    *is_https = 1;
    *port = 443U;
    p = url;
    if (ieq_n(p, "https://", 8U)) {
        *is_https = 1; *port = 443U; p += 8;
    } else if (ieq_n(p, "http://", 7U)) {
        *is_https = 0; *port = 80U; p += 7;
    }
    i = 0;
    while (*p != 0 && *p != '/' && *p != ':') {
        if (i < hcap - 1) host[i++] = *p;
        p++;
    }
    host[i] = 0;
    if (i == 0) return 0;
    if (*p == ':') {
        unsigned int prt = 0U;
        p++;
        while (*p >= '0' && *p <= '9') {
            prt = prt * 10U + (unsigned int)(*p - '0');
            p++;
        }
        if (prt > 0U) *port = prt;
    }
    i = 0;
    if (*p == '/') {
        while (*p != 0 && i < pcap - 1) path[i++] = *p++;
    } else {
        path[i++] = '/';
    }
    path[i] = 0;
    return 1;
}

static void fetch_url_and_play(HWND hWnd) {
    char host[128];
    char path[224];
    char req[512];
    char msg[144];
    unsigned char ip[4];
    unsigned int port;
    int is_https;
    int r;
    int got_hdr;
    unsigned int hdr_len;
    unsigned int body_off;
    unsigned int i;
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    unsigned long total;

    GetWindowText(g_hUrl, g_url_buf, URL_CAP - 1);
    g_url_buf[URL_CAP - 1] = 0;
    if (!parse_url(g_url_buf, &is_https, host, sizeof(host), &port, path, sizeof(path))) {
        set_status("Invalid URL. Use https://host/song.mid or .mod");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }

    opl_all_off();
    g_playing = 0;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    wsprintf(msg, "Resolving %s ...", (LPSTR)host);
    set_status(msg);
    UpdateWindow(hWnd);

    r = net92_dns(host, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg, "DNS failed: %s", (LPSTR)net92_last_err());
        set_status(msg);
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    tcp.open = 0;
    tls = NULL;
    r = net92_tcp_connect(&tcp, ip, port, 10000U);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg, "TCP failed: %s", (LPSTR)net92_last_err());
        set_status(msg);
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    if (is_https) {
        set_status("TLS 1.3 handshake...");
        UpdateWindow(hWnd);
        r = tls92_connect(&tls, juk_tls_send_cb, juk_tls_recv_cb, &tcp, host);
        if (r != TLS92_OK || !tls) {
            net92_tcp_close(&tcp);
            SetCursor(old_cur);
            wsprintf(msg, "TLS failed: %s", (LPSTR)tls92_last_err(tls));
            set_status(msg);
            InvalidateRect(hWnd, NULL, FALSE);
            return;
        }
    }

    wsprintf(req,
        "GET %s HTTP/1.0\r\n"
        "Host: %s\r\n"
        "User-Agent: JUKE92/1.0 (Win3.1)\r\n"
        "Connection: close\r\n\r\n",
        (LPSTR)path, (LPSTR)host);
    if (is_https) r = tls92_send(tls, (const unsigned char *)req, (unsigned int)lstrlen(req));
    else r = net92_tcp_send(&tcp, (const unsigned char *)req, (unsigned int)lstrlen(req));
    if (r < 0) {
        if (tls) tls92_close(tls);
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        set_status("HTTP GET send failed.");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }

    got_hdr = 0;
    hdr_len = 0U;
    total = 0UL;
    while (total < DATA_CAP) {
        if (is_https) r = tls92_recv(tls, g_rx_tmp, NET_RX_CAP, 6000U);
        else r = net92_tcp_recv(&tcp, g_rx_tmp, NET_RX_CAP, 6000U);
        if (r <= 0) break;
        if (!got_hdr) {
            for (i = 0U; i < (unsigned int)r && hdr_len < HDR_CAP - 1U; i++) {
                g_hdr_buf[hdr_len++] = g_rx_tmp[i];
            }
            for (i = 0U; i + 3U < hdr_len; i++) {
                if (g_hdr_buf[i] == '\r' && g_hdr_buf[i + 1] == '\n' &&
                    g_hdr_buf[i + 2] == '\r' && g_hdr_buf[i + 3] == '\n') {
                    got_hdr = 1;
                    body_off = i + 4U;
                    if (body_off < hdr_len) {
                        unsigned int take = hdr_len - body_off;
                        if (total + take > DATA_CAP) take = (unsigned int)(DATA_CAP - total);
                        _fmemcpy(g_lpData + total, g_hdr_buf + body_off, take);
                        total += (unsigned long)take;
                    }
                    break;
                }
            }
        } else {
            unsigned int take = (unsigned int)r;
            if (total + take > DATA_CAP) take = (unsigned int)(DATA_CAP - total);
            _fmemcpy(g_lpData + total, g_rx_tmp, take);
            total += (unsigned long)take;
        }
    }
    if (tls) tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);

    g_data_len = total;
    if (parse_midi_data(g_data_len)) {
        wsprintf(g_track_label, "HTTPS MID: %s (%lu B)", (LPSTR)path, g_data_len);
        set_status("Fetched .MID over TLS 1.3 - playing on OPL3!");
    } else if (parse_mod_data(g_data_len)) {
        wsprintf(g_track_label, "HTTPS MOD: %s (%lu B)", (LPSTR)g_mod_title, g_data_len);
        set_status("Fetched .MOD over TLS 1.3 - playing on OPL3!");
    } else {
        wsprintf(msg, "Fetched %lu B (not a valid .MID/.MOD file)", g_data_len);
        set_status(msg);
    }
    InvalidateRect(hWnd, NULL, FALSE);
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

static void paint_ui(HWND hWnd, HDC hdc) {
    static const COLORREF vcols[9] = {
        RGB(64, 255, 128), RGB(64, 224, 255), RGB(255, 200, 64),
        RGB(255, 108, 196), RGB(160, 255, 64), RGB(255, 128, 64),
        RGB(128, 160, 255), RGB(224, 224, 255), RGB(64, 255, 200)
    };
    RECT rc, prRc, cell, bar;
    HBRUSH br, vbr;
    HFONT oldF;
    HPEN pGrid, oldP;
    int v, c, idx, active_cnt;
    int rowH, colW, meterX, meterW, barW;
    char buf[128];
    const char *mstr;

    GetClientRect(hWnd, &rc);
    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    oldF = SelectObject(hdc, g_hFontUI ? g_hFontUI : GetStockObject(SYSTEM_FONT));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 10, 11, "URL:", 4);

    /* Now playing header */
    sprintf(buf, "%s", g_track_label);
    TextOut(hdc, 10, 72, buf, lstrlen(buf));

    /* Piano-roll & Voice Meters panel */
    prRc.left = 10; prRc.top = 92; prRc.right = rc.right - 10; prRc.bottom = 292;
    br = CreateSolidBrush(RGB(10, 16, 22));
    FillRect(hdc, &prRc, br);
    DeleteObject(br);
    draw_sunken(hdc, &prRc);

    rowH = (prRc.bottom - prRc.top - 8) / OPL_VOICES;
    meterX = prRc.left + 72;
    meterW = 68;
    colW = (prRc.right - (meterX + meterW + 10)) / ROLL_COLS;
    if (colW < 4) colW = 4;

    pGrid = CreatePen(PS_SOLID, 1, RGB(24, 38, 52));
    oldP = SelectObject(hdc, pGrid);
    active_cnt = 0;
    for (v = 0; v < OPL_VOICES; v++) {
        int y0 = prRc.top + 4 + v * rowH;
        MoveTo(hdc, prRc.left + 4, y0 + rowH);
        LineTo(hdc, prRc.right - 4, y0 + rowH);

        if (g_voices[v].active) {
            active_cnt++;
            sprintf(buf, "FM%d %s%d", v, g_note_names[g_voices[v].note % 12],
                    (g_voices[v].note / 12) - 1);
            SetTextColor(hdc, vcols[v]);
        } else {
            sprintf(buf, "FM%d ---", v);
            SetTextColor(hdc, RGB(88, 108, 128));
        }
        TextOut(hdc, prRc.left + 8, y0 + 2, buf, lstrlen(buf));

        /* Live velocity meter bar */
        bar.left = meterX; bar.top = y0 + 4;
        bar.right = meterX + meterW; bar.bottom = y0 + rowH - 4;
        br = CreateSolidBrush(RGB(22, 30, 40));
        FillRect(hdc, &bar, br);
        DeleteObject(br);
        barW = (g_voices[v].meter * meterW) / 127;
        if (barW > 0) {
            bar.right = meterX + barW;
            vbr = CreateSolidBrush(vcols[v]);
            FillRect(hdc, &bar, vbr);
            DeleteObject(vbr);
        }

        /* Scrolling piano-roll history cells */
        vbr = CreateSolidBrush(vcols[v]);
        for (c = 0; c < ROLL_COLS; c++) {
            idx = (g_roll_col + c) % ROLL_COLS;
            if (g_roll[v][idx] > 0) {
                int pitch_off;
                int x0 = meterX + meterW + 8 + c * colW;
                pitch_off = (int)((g_roll[v][idx] % 12) * (rowH - 6)) / 12;
                cell.left = x0;
                cell.right = x0 + colW - 1;
                cell.top = y0 + rowH - 5 - pitch_off;
                cell.bottom = cell.top + 3;
                if (cell.top < y0 + 2) cell.top = y0 + 2;
                FillRect(hdc, &cell, vbr);
            }
        }
        DeleteObject(vbr);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pGrid);

    /* OPL3 Register Telemetry */
    SetTextColor(hdc, RGB(0, 0, 0));
    mstr = (g_mode == MODE_MIDI) ? "MID" : (g_mode == MODE_MOD ? "MOD" :
           (g_mode == MODE_DEMO ? "DEMO" : "IDLE"));
    sprintf(buf, "Mode:%s  BPM:%lu  Voices:%d/9  Step/Tick:%lu  Data:%luB",
            mstr, g_bpm, active_cnt, g_tick_pos, g_data_len);
    TextOut(hdc, 10, 300, buf, lstrlen(buf));

    sprintf(buf, "OPL3 OUT 388h/389h Writes:%lu  (%lu/sec)  Last: REG=0x%02X VAL=0x%02X",
            g_opl_writes, g_opl_wps, (unsigned int)g_last_reg, (unsigned int)g_last_val);
    TextOut(hdc, 10, 317, buf, lstrlen(buf));

    rc.left = 10; rc.top = 338; rc.right = rc.right - 10; rc.bottom = 359;
    draw_sunken(hdc, &rc);
    TextOut(hdc, 16, 342, g_status, lstrlen(g_status));

    SelectObject(hdc, oldF);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    unsigned long now;
    unsigned long dt;
    int v;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(ANSI_VAR_FONT);
        g_hData = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, DATA_CAP);
        g_lpData = g_hData ? (unsigned char FAR *)GlobalLock(g_hData) : NULL;
        opl_init();
        lstrcpy(g_track_label, "No track loaded - click Play or Demo 1/2/3");
        set_status("Direct Yamaha OPL3 (0x388/0x389) initialized.");

        g_hUrl = CreateWindow("EDIT", "C:\\WINDOWS\\CANYON.MID",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            46, 8, 412, 22, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        SendMessage(g_hUrl, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("BUTTON", "Fetch URL", WS_CHILD | WS_VISIBLE,
            464, 7, 72, 24, hWnd, (HMENU)ID_FETCH, g_hInst, NULL);
        CreateWindow("BUTTON", "Local", WS_CHILD | WS_VISIBLE,
            540, 7, 60, 24, hWnd, (HMENU)ID_LOCAL, g_hInst, NULL);

        CreateWindow("BUTTON", "Prev", WS_CHILD | WS_VISIBLE,
            10, 38, 52, 26, hWnd, (HMENU)ID_PREV, g_hInst, NULL);
        CreateWindow("BUTTON", "Play", WS_CHILD | WS_VISIBLE,
            66, 38, 56, 26, hWnd, (HMENU)ID_PLAY, g_hInst, NULL);
        CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE,
            126, 38, 56, 26, hWnd, (HMENU)ID_PAUSE, g_hInst, NULL);
        CreateWindow("BUTTON", "Stop", WS_CHILD | WS_VISIBLE,
            186, 38, 52, 26, hWnd, (HMENU)ID_STOP, g_hInst, NULL);
        CreateWindow("BUTTON", "Next", WS_CHILD | WS_VISIBLE,
            242, 38, 52, 26, hWnd, (HMENU)ID_NEXT, g_hInst, NULL);

        CreateWindow("BUTTON", "1:Canyon92", WS_CHILD | WS_VISIBLE,
            310, 38, 92, 26, hWnd, (HMENU)ID_DEMO1, g_hInst, NULL);
        CreateWindow("BUTTON", "2:Bach #4", WS_CHILD | WS_VISIBLE,
            408, 38, 92, 26, hWnd, (HMENU)ID_DEMO2, g_hInst, NULL);
        CreateWindow("BUTTON", "3:AdLib", WS_CHILD | WS_VISIBLE,
            506, 38, 94, 26, hWnd, (HMENU)ID_DEMO3, g_hInst, NULL);

        g_last_ms = GetTickCount();
        g_last_wps_ms = g_last_ms;
        SetTimer(hWnd, 1, 25, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_FETCH) {
            fetch_url_and_play(hWnd);
        } else if (wParam == ID_LOCAL) {
            load_local_file(hWnd);
        } else if (wParam == ID_PLAY) {
            if (g_playing && g_paused) {
                g_paused = 0;
                g_last_ms = GetTickCount();
                set_status("Resumed.");
            } else if (g_mode == MODE_MIDI && g_data_len > 0UL) {
                parse_midi_data(g_data_len);
            } else if (g_mode == MODE_MOD && g_data_len > 0UL) {
                parse_mod_data(g_data_len);
            } else {
                start_demo(g_demo_idx);
            }
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_PAUSE) {
            if (g_playing) {
                g_paused = !g_paused;
                if (g_paused) opl_all_off();
                g_last_ms = GetTickCount();
                set_status(g_paused ? "Paused." : "Resumed.");
                InvalidateRect(hWnd, NULL, FALSE);
            }
        } else if (wParam == ID_STOP) {
            g_playing = 0;
            g_paused = 0;
            opl_all_off();
            set_status("Stopped (all OPL3 voices silenced).");
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_PREV) {
            start_demo((g_demo_idx + 2) % 3);
        } else if (wParam == ID_NEXT) {
            start_demo((g_demo_idx + 1) % 3);
        } else if (wParam >= ID_DEMO1 && wParam <= ID_DEMO3) {
            start_demo((int)(wParam - ID_DEMO1));
        }
        return 0;

    case WM_TIMER:
        now = GetTickCount();
        dt = now - g_last_ms;
        g_last_ms = now;
        if (dt > 250UL) dt = 250UL;

        if (now - g_last_wps_ms >= 1000UL) {
            g_opl_wps = g_opl_wps_acc;
            g_opl_wps_acc = 0UL;
            g_last_wps_ms = now;
        }
        for (v = 0; v < OPL_VOICES; v++) {
            if (!g_voices[v].active && g_voices[v].meter > 0) {
                g_voices[v].meter -= 8;
                if (g_voices[v].meter < 0) g_voices[v].meter = 0;
            } else if (g_voices[v].active && g_voices[v].meter > 36) {
                g_voices[v].meter -= 2;
            }
        }
        if (g_playing && !g_paused) {
            if (g_mode == MODE_DEMO) tick_demo(dt);
            else if (g_mode == MODE_MIDI) tick_midi(dt);
            else if (g_mode == MODE_MOD) tick_mod(dt);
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
        g_playing = 0;
        opl_all_off();
        if (g_hData) {
            GlobalUnlock(g_hData);
            GlobalFree(g_hData);
            g_hData = NULL;
            g_lpData = NULL;
        }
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
    wc.lpszClassName = "Juke92Class";
    if (!RegisterClass(&wc)) {
        return 0;
    }

    hWnd = CreateWindow("Juke92Class", "JUKE92 HTTPS MID/MOD OPL3 Jukebox",
        WS_OVERLAPPEDWINDOW, 50, 50, 620, 398, NULL, NULL, hInst, NULL);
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
