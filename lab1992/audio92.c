#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * AUDIO92.EXE - Live HTTPS Streaming Audio Player for Windows 3.1 (1992)
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Streams 8-bit mono 11,025 Hz PCM, RIFF/WAVE (8/16-bit PCM or 4-bit IMA ADPCM),
 * over NE2000 + TCP + native TLS 1.3 (X25519 + ChaCha20-Poly1305) into a 48KB
 * GlobalAlloc ring buffer driving double-buffered WAVEHDR output on SNDBLST2.DRV.
 * Includes a built-in harmonic synth test stream and an IMA ADPCM loopback mode.
 */

#define ID_URL        101
#define ID_STREAM     102
#define ID_TEST       103
#define ID_ADPCM_TEST 104
#define ID_PAUSE      105
#define ID_STOP       106
#define ID_RAW_MODE   107

#define SAMPLE_RATE   11025UL
#define RING_SIZE     49152UL
#define BUF_BYTES     2048
#define NUM_BUFS      2
#define SCOPE_PTS     256
#define PREBUF_BYTES  4096UL
#define NET_RX_CAP    1024
#define HDR_CAP       2048
#define URL_CAP       256
#define KEY_CAP       160
#define RAW_STAGE_CAP 4096

/* Stream source modes */
#define SRC_NONE      0
#define SRC_NET       1
#define SRC_SYNTH     2
#define SRC_ADPCM_LB  3

/* Detected audio payload format */
#define FMT_AUTO      0
#define FMT_RAW_PCM8  1
#define FMT_WAV_PCM8  2
#define FMT_WAV_PCM16 3
#define FMT_WAV_ADPCM 4

/* HTTP/stream state */
#define NET_IDLE      0
#define NET_HEADER    1
#define NET_BODY      2
#define NET_EOF       3
#define NET_ERROR     4

/* IMA ADPCM constants */
#define ADPCM_BLK_SZ  256
#define ADPCM_MAX_BLK 2048

static const int g_ima_index_tab[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

static const int g_ima_step_tab[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

/* Synth test notes: phase increment = freq * 65536 / 11025 */
static const unsigned int g_note_inc[25] = {
    778, 824, 873, 925, 980, 1038, 1100, 1165, 1235, 1308, 1386, 1468,
    1556, 1648, 1746, 1850, 1960, 2077, 2200, 2331, 2469, 2616, 2772, 2937,
    3111
};

static const unsigned char g_chord_roots[4] = { 0, 5, 9, 7 }; /* C3 F3 A3 G3 */
static const unsigned char g_chord_3rd[4]   = { 4, 4, 3, 4 };
static const unsigned char g_arp_seq[16]    = {
    12, 16, 19, 24, 19, 16, 12, 16,
    12, 15, 19, 22, 19, 15, 12, 19
};

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hUrl;
static HFONT     g_hFontUI;

static HWAVEOUT  g_hwo = NULL;
static HGLOBAL   g_hRing = NULL;
static unsigned char FAR *g_lpRing = NULL;
static HGLOBAL   g_hBuf[NUM_BUFS];
static LPSTR     g_lpBuf[NUM_BUFS];
static WAVEHDR   g_wh[NUM_BUFS];
static int       g_buf_queued[NUM_BUFS];

static unsigned long g_ring_head = 0UL;
static unsigned long g_ring_tail = 0UL;
static unsigned long g_ring_count = 0UL;

static int       g_src_mode = SRC_NONE;
static int       g_net_state = NET_IDLE;
static int       g_audio_fmt = FMT_RAW_PCM8;
static int       g_force_raw = 0;
static int       g_playing = 0;
static int       g_paused = 0;
static int       g_closing = 0;
static int       g_wave_started = 0;
static int       g_use_tls = 0;
static int       g_http_status = 0;
static int       g_is_chunked = 0;
static int       g_has_cl = 0;
static unsigned long g_content_len = 0UL;
static unsigned long g_body_rx = 0UL;
static unsigned long g_total_rx = 0UL;
static unsigned long g_samples_played = 0UL;
static unsigned long g_underruns = 0UL;
static unsigned long g_adpcm_blocks = 0UL;
static unsigned int  g_wav_rate = 11025U;
static unsigned int  g_wav_ch = 1U;
static unsigned int  g_wav_bits = 8U;
static unsigned int  g_wav_blk_align = ADPCM_BLK_SZ;
static int       g_wav_hdr_done = 0;
static unsigned long g_wav_data_left = 0UL;
static int       g_wav_in_data = 0;

/* Chunked decoder state */
static int       g_chk_state = 0; /* 0=size, 1=data, 2=cr, 3=lf */
static unsigned long g_chk_left = 0UL;

/* Network handles */
static NET92_TCP g_tcp;
static TLS92_CTX *g_tls = NULL;
static char      g_api_key[KEY_CAP];
static unsigned char g_rx_tmp[NET_RX_CAP];
static unsigned char g_hdr_buf[HDR_CAP];
static unsigned int  g_hdr_len = 0U;

/* Staging buffer for WAV header / ADPCM block / 16-bit sample decoding */
static unsigned char g_stage[RAW_STAGE_CAP];
static unsigned int  g_stage_len = 0U;
static unsigned int  g_pcm_decim_acc = 0U;

/* IMA ADPCM decoder state (single active block) */
static long      g_adpcm_pred = 0L;
static int       g_adpcm_idx = 0;
static int       g_adpcm_blk_pos = 0;

/* IMA ADPCM encoder state for loopback self-test */
static long      g_enc_pred = 0L;
static int       g_enc_idx = 0;
static unsigned char g_adpcm_pkt[ADPCM_BLK_SZ];

/* Built-in synth test state */
static unsigned int g_ph1 = 0U;
static unsigned int g_ph2 = 0U;
static unsigned int g_ph3 = 0U;
static unsigned int g_ph_bass = 0U;
static unsigned long g_syn_sample = 0UL;

/* Scope and telemetry */
static unsigned char g_scope[SCOPE_PTS];
static unsigned int  g_peak = 0U;
static unsigned int  g_vu_level = 0U;
static char      g_status[144];
static char      g_url_buf[URL_CAP];

static char to_lower_ch(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int ieq_n(const char *a, const char *b, unsigned int n) {
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (to_lower_ch(a[i]) != to_lower_ch(b[i])) {
            return 0;
        }
        if (a[i] == 0) {
            return 1;
        }
    }
    return 1;
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
}

static unsigned int read_u16_le(const unsigned char *p) {
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

static int read_s16_le(const unsigned char *p) {
    return (int)read_u16_le(p);
}

static unsigned long read_u32_le(const unsigned char *p) {
    return (unsigned long)p[0] |
           ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) |
           ((unsigned long)p[3] << 24);
}

/* Read optional GEMINI_API_KEY from Win16 DOS environment block (never logged). */
static void load_key_from_env(void) {
    LPSTR env;
    LPSTR p;
    const char *target = "GEMINI_API_KEY";
    int tlen;
    int i;
    int match;
    int vlen;

    g_api_key[0] = 0;
    env = GetDOSEnvironment();
    if (!env) {
        return;
    }
    tlen = lstrlen(target);
    p = env;
    while (*p != 0) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || to_lower_ch(p[i]) != to_lower_ch(target[i])) {
                match = 0;
                break;
            }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p != 0 && vlen < KEY_CAP - 1) {
                g_api_key[vlen++] = *p++;
            }
            g_api_key[vlen] = 0;
            while (vlen > 0 && (g_api_key[vlen - 1] == '\r' ||
                                g_api_key[vlen - 1] == '\n' ||
                                g_api_key[vlen - 1] == ' ')) {
                g_api_key[--vlen] = 0;
            }
            break;
        }
        while (*p != 0) {
            p++;
        }
        p++;
    }
}

/* 48KB Ring buffer helpers */
static void ring_reset(void) {
    g_ring_head = 0UL;
    g_ring_tail = 0UL;
    g_ring_count = 0UL;
}

static unsigned long ring_free(void) {
    return RING_SIZE - g_ring_count;
}

static void ring_push_byte(unsigned char b) {
    if (!g_lpRing || g_ring_count >= RING_SIZE) {
        return;
    }
    g_lpRing[g_ring_head] = b;
    g_ring_head++;
    if (g_ring_head >= RING_SIZE) {
        g_ring_head = 0UL;
    }
    g_ring_count++;
}

static int ring_pop_byte(unsigned char *out) {
    if (!g_lpRing || g_ring_count == 0UL) {
        return 0;
    }
    *out = g_lpRing[g_ring_tail];
    g_ring_tail++;
    if (g_ring_tail >= RING_SIZE) {
        g_ring_tail = 0UL;
    }
    g_ring_count--;
    return 1;
}

/* IMA ADPCM single-nibble decode -> signed 16-bit predictor */
static long ima_decode_nibble(unsigned char nib) {
    int step;
    long diffq;

    nib &= 0x0Fu;
    step = g_ima_step_tab[g_adpcm_idx];
    diffq = (long)(step >> 3);
    if (nib & 4) diffq += (long)step;
    if (nib & 2) diffq += (long)(step >> 1);
    if (nib & 1) diffq += (long)(step >> 2);
    if (nib & 8) g_adpcm_pred -= diffq;
    else         g_adpcm_pred += diffq;

    if (g_adpcm_pred > 32767L)  g_adpcm_pred = 32767L;
    if (g_adpcm_pred < -32768L) g_adpcm_pred = -32768L;

    g_adpcm_idx += g_ima_index_tab[nib];
    if (g_adpcm_idx < 0)  g_adpcm_idx = 0;
    if (g_adpcm_idx > 88) g_adpcm_idx = 88;
    return g_adpcm_pred;
}

/* IMA ADPCM single-sample encode -> 4-bit nibble */
static unsigned char ima_encode_sample(long sample) {
    long diff;
    int step;
    long delta;
    unsigned char code;

    diff = sample - g_enc_pred;
    code = 0;
    if (diff < 0L) {
        code = 8;
        diff = -diff;
    }
    step = g_ima_step_tab[g_enc_idx];
    delta = (long)(step >> 3);
    if (diff >= (long)step) {
        code |= 4;
        diff -= (long)step;
        delta += (long)step;
    }
    step >>= 1;
    if (diff >= (long)step) {
        code |= 2;
        diff -= (long)step;
        delta += (long)step;
    }
    step >>= 1;
    if (diff >= (long)step) {
        code |= 1;
        delta += (long)step;
    }
    if (code & 8) g_enc_pred -= delta;
    else          g_enc_pred += delta;

    if (g_enc_pred > 32767L)  g_enc_pred = 32767L;
    if (g_enc_pred < -32768L) g_enc_pred = -32768L;

    g_enc_idx += g_ima_index_tab[code & 0x0Fu];
    if (g_enc_idx < 0)  g_enc_idx = 0;
    if (g_enc_idx > 88) g_enc_idx = 88;
    return code & 0x0Fu;
}

static unsigned char s16_to_u8(long s) {
    long v;
    v = (s >> 8) + 128L;
    if (v < 0L)   v = 0L;
    if (v > 255L) v = 255L;
    return (unsigned char)v;
}

/* Decode one complete IMA ADPCM mono block into the 48KB ring buffer */
static void decode_adpcm_block(const unsigned char *blk, unsigned int blen) {
    unsigned int i;
    long s;

    if (blen < 4U) {
        return;
    }
    g_adpcm_pred = (long)read_s16_le(blk);
    g_adpcm_idx = (int)blk[2];
    if (g_adpcm_idx < 0)  g_adpcm_idx = 0;
    if (g_adpcm_idx > 88) g_adpcm_idx = 88;
    ring_push_byte(s16_to_u8(g_adpcm_pred));
    for (i = 4U; i < blen; i++) {
        s = ima_decode_nibble((unsigned char)(blk[i] & 0x0Fu));
        ring_push_byte(s16_to_u8(s));
        s = ima_decode_nibble((unsigned char)((blk[i] >> 4) & 0x0Fu));
        ring_push_byte(s16_to_u8(s));
    }
    g_adpcm_blocks++;
}

/* Push decoded/raw audio payload bytes through WAV header parser & decoder */
static void stage_consume(unsigned int count) {
    unsigned int rem;
    if (count >= g_stage_len) {
        g_stage_len = 0U;
        return;
    }
    rem = g_stage_len - count;
    memmove(g_stage, g_stage + count, rem);
    g_stage_len = rem;
}

static void parse_and_decode_stage(void) {
    unsigned int pos;
    unsigned long chunk_sz;
    unsigned int fmt_tag;
    unsigned int blk_sz;
    unsigned int frame_sz;
    unsigned int i;
    long acc;
    int s16;

    if (!g_force_raw && !g_wav_hdr_done) {
        if (g_stage_len < 12U) {
            return;
        }
        if (g_stage[0] == 'R' && g_stage[1] == 'I' &&
            g_stage[2] == 'F' && g_stage[3] == 'F' &&
            g_stage[8] == 'W' && g_stage[9] == 'A' &&
            g_stage[10] == 'V' && g_stage[11] == 'E') {
            pos = 12U;
            while (pos + 8U <= g_stage_len) {
                chunk_sz = read_u32_le(g_stage + pos + 4U);
                if (g_stage[pos] == 'f' && g_stage[pos + 1] == 'm' &&
                    g_stage[pos + 2] == 't' && g_stage[pos + 3] == ' ') {
                    if (pos + 8U + chunk_sz > g_stage_len) {
                        return; /* wait for more header bytes */
                    }
                    if (chunk_sz >= 16UL) {
                        fmt_tag = read_u16_le(g_stage + pos + 8U);
                        g_wav_ch = read_u16_le(g_stage + pos + 10U);
                        g_wav_rate = (unsigned int)read_u32_le(g_stage + pos + 12U);
                        g_wav_blk_align = read_u16_le(g_stage + pos + 20U);
                        g_wav_bits = read_u16_le(g_stage + pos + 22U);
                        if (g_wav_ch == 0U) g_wav_ch = 1U;
                        if (fmt_tag == 17U) { /* WAVE_FORMAT_IMA_ADPCM / DVI_ADPCM */
                            g_audio_fmt = FMT_WAV_ADPCM;
                            if (g_wav_blk_align < 4U || g_wav_blk_align > ADPCM_MAX_BLK) {
                                g_wav_blk_align = ADPCM_BLK_SZ;
                            }
                        } else if (g_wav_bits == 16U) {
                            g_audio_fmt = FMT_WAV_PCM16;
                        } else {
                            g_audio_fmt = FMT_WAV_PCM8;
                        }
                    }
                    pos += 8U + (unsigned int)chunk_sz + (unsigned int)(chunk_sz & 1UL);
                } else if (g_stage[pos] == 'd' && g_stage[pos + 1] == 'a' &&
                           g_stage[pos + 2] == 't' && g_stage[pos + 3] == 'a') {
                    g_wav_data_left = chunk_sz;
                    g_wav_in_data = 1;
                    g_wav_hdr_done = 1;
                    stage_consume(pos + 8U);
                    break;
                } else {
                    if (pos + 8U + chunk_sz > g_stage_len) {
                        if (g_stage_len > RAW_STAGE_CAP - 256U) {
                            g_wav_hdr_done = 1;
                            break;
                        }
                        return;
                    }
                    pos += 8U + (unsigned int)chunk_sz + (unsigned int)(chunk_sz & 1UL);
                }
            }
            if (!g_wav_hdr_done) {
                return;
            }
        } else {
            g_audio_fmt = FMT_RAW_PCM8;
            g_wav_hdr_done = 1;
        }
    }

    if (g_audio_fmt == FMT_WAV_ADPCM) {
        blk_sz = g_wav_blk_align;
        while (g_stage_len >= blk_sz && ring_free() >= (unsigned long)(blk_sz * 2U)) {
            decode_adpcm_block(g_stage, blk_sz);
            stage_consume(blk_sz);
        }
    } else if (g_audio_fmt == FMT_WAV_PCM16) {
        frame_sz = g_wav_ch * 2U;
        if (frame_sz == 0U) frame_sz = 2U;
        while (g_stage_len >= frame_sz && ring_free() > 0UL) {
            acc = 0L;
            for (i = 0U; i < g_wav_ch; i++) {
                s16 = read_s16_le(g_stage + i * 2U);
                acc += (long)s16;
            }
            acc /= (long)g_wav_ch;
            /* Downsample 22050Hz -> 11025Hz if needed */
            if (g_wav_rate >= 20000U) {
                g_pcm_decim_acc++;
                if (g_pcm_decim_acc & 1U) {
                    ring_push_byte(s16_to_u8(acc));
                }
            } else {
                ring_push_byte(s16_to_u8(acc));
            }
            stage_consume(frame_sz);
        }
    } else {
        /* 8-bit unsigned PCM (mono or stereo downmix) */
        frame_sz = g_wav_ch;
        if (frame_sz == 0U) frame_sz = 1U;
        while (g_stage_len >= frame_sz && ring_free() > 0UL) {
            acc = 0L;
            for (i = 0U; i < g_wav_ch; i++) {
                acc += (long)g_stage[i];
            }
            acc /= (long)g_wav_ch;
            if (g_wav_rate >= 20000U) {
                g_pcm_decim_acc++;
                if (g_pcm_decim_acc & 1U) {
                    ring_push_byte((unsigned char)acc);
                }
            } else {
                ring_push_byte((unsigned char)acc);
            }
            stage_consume(frame_sz);
        }
    }
}

static void feed_audio_bytes(const unsigned char *data, unsigned int len) {
    unsigned int idx;
    unsigned int room;
    unsigned int take;

    idx = 0U;
    while (idx < len) {
        room = RAW_STAGE_CAP - g_stage_len;
        if (room == 0U) {
            parse_and_decode_stage();
            room = RAW_STAGE_CAP - g_stage_len;
            if (room == 0U) {
                break;
            }
        }
        take = len - idx;
        if (take > room) {
            take = room;
        }
        memcpy(g_stage + g_stage_len, data + idx, take);
        g_stage_len += take;
        idx += take;
        parse_and_decode_stage();
    }
}

/* Generate one warm polyphonic synth sample (signed 16-bit -32000..32000) */
static long next_synth_sample16(void) {
    int bar;
    int step;
    int root;
    int third;
    int arp_note;
    unsigned int inc1;
    unsigned int inc2;
    unsigned int inc3;
    unsigned int inc_b;
    long v1;
    long v2;
    long v3;
    long vb;
    long env;
    unsigned long beat_pos;
    long mix;

    bar = (int)((g_syn_sample / 22050UL) & 3UL);
    step = (int)((g_syn_sample / 1378UL) & 15UL);
    beat_pos = g_syn_sample % 1378UL;

    root = (int)g_chord_roots[bar];
    third = (int)g_chord_3rd[bar];
    arp_note = (int)g_arp_seq[step] + (bar == 1 ? 5 : (bar == 2 ? -3 : (bar == 3 ? -5 : 0)));
    if (arp_note < 0)  arp_note = 0;
    if (arp_note > 24) arp_note = 24;

    inc1 = g_note_inc[root];
    inc2 = g_note_inc[root + third];
    inc3 = g_note_inc[arp_note];
    inc_b = g_note_inc[root] >> 1;

    g_ph1 = (unsigned int)(g_ph1 + inc1);
    g_ph2 = (unsigned int)(g_ph2 + inc2);
    g_ph3 = (unsigned int)(g_ph3 + inc3);
    g_ph_bass = (unsigned int)(g_ph_bass + inc_b);

    /* Soft sawtooth pad */
    v1 = (long)((int)(g_ph1 >> 8) - 128);
    v2 = (long)((int)(g_ph2 >> 8) - 128);
    /* Crisp pulse lead arpeggio with envelope */
    env = (long)(1378UL - beat_pos) / 11L;
    if (env > 110L) env = 110L;
    if (env < 10L)  env = 10L;
    v3 = (g_ph3 & 0x6000U) ? env : -env;
    /* Triangle sub bass */
    if (g_ph_bass & 0x8000U) {
        vb = 128L - (long)((g_ph_bass >> 7) & 0xFFU);
    } else {
        vb = (long)((g_ph_bass >> 7) & 0xFFU) - 128L;
    }

    mix = v1 * 48L + v2 * 44L + v3 * 88L + vb * 64L;
    if (mix > 30000L)  mix = 30000L;
    if (mix < -30000L) mix = -30000L;
    g_syn_sample++;
    return mix;
}

static void pump_synth_to_ring(void) {
    unsigned int i;
    unsigned int n;
    long s0;
    long s1;
    unsigned char lo;
    unsigned char hi;

    if (g_src_mode == SRC_SYNTH) {
        while (ring_free() >= 16UL) {
            for (i = 0U; i < 16U; i++) {
                ring_push_byte(s16_to_u8(next_synth_sample16()));
            }
            if (g_ring_count >= 16384UL) {
                break;
            }
        }
    } else if (g_src_mode == SRC_ADPCM_LB) {
        /* Encode synth audio into real 256-byte IMA ADPCM blocks & decode! */
        while (ring_free() >= (unsigned long)(ADPCM_BLK_SZ * 2U) && g_ring_count < 16384UL) {
            s0 = next_synth_sample16();
            g_enc_pred = s0;
            g_adpcm_pkt[0] = (unsigned char)(s0 & 0xFFL);
            g_adpcm_pkt[1] = (unsigned char)((s0 >> 8) & 0xFFL);
            g_adpcm_pkt[2] = (unsigned char)g_enc_idx;
            g_adpcm_pkt[3] = 0;
            n = (ADPCM_BLK_SZ - 4U);
            for (i = 0U; i < n; i++) {
                s0 = next_synth_sample16();
                s1 = next_synth_sample16();
                lo = ima_encode_sample(s0);
                hi = ima_encode_sample(s1);
                g_adpcm_pkt[4U + i] = (unsigned char)(lo | (hi << 4));
            }
            decode_adpcm_block(g_adpcm_pkt, ADPCM_BLK_SZ);
        }
    }
}

/* TLS transport adapters over net92 streaming TCP */
static int aud_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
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

static int aud_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void net_close_all(void) {
    if (g_tls) {
        tls92_close(g_tls);
        g_tls = NULL;
    }
    if (g_tcp.open) {
        net92_tcp_close(&g_tcp);
    }
    g_use_tls = 0;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Incremental HTTP chunked transfer-encoding decoder */
static void feed_body_bytes(const unsigned char *buf, unsigned int len) {
    unsigned int i;
    unsigned int start;
    unsigned int avail;
    int d;

    g_body_rx += (unsigned long)len;
    if (!g_is_chunked) {
        feed_audio_bytes(buf, len);
        return;
    }

    i = 0U;
    while (i < len) {
        if (g_chk_state == 0) {
            if (buf[i] == '\r' || buf[i] == '\n') {
                if (g_chk_left > 0UL) {
                    if (buf[i] == '\n') {
                        g_chk_state = 1;
                    }
                }
                i++;
            } else {
                d = hex_val((char)buf[i]);
                if (d >= 0) {
                    g_chk_left = (g_chk_left << 4) | (unsigned long)d;
                } else if (buf[i] == ';') {
                    /* ignore chunk extension until LF */
                }
                i++;
            }
        } else if (g_chk_state == 1) {
            if (g_chk_left == 0UL) {
                g_net_state = NET_EOF;
                return;
            }
            start = i;
            avail = len - i;
            if ((unsigned long)avail > g_chk_left) {
                avail = (unsigned int)g_chk_left;
            }
            feed_audio_bytes(buf + start, avail);
            g_chk_left -= (unsigned long)avail;
            i += avail;
            if (g_chk_left == 0UL) {
                g_chk_state = 2;
            }
        } else if (g_chk_state == 2) {
            if (buf[i] == '\n') {
                g_chk_state = 0;
            }
            i++;
        }
    }
}

static void parse_http_header(const unsigned char *hdr, unsigned int hlen) {
    unsigned int p;
    unsigned int line_end;
    unsigned int k;
    unsigned long v;

    g_http_status = 0;
    g_is_chunked = 0;
    g_has_cl = 0;
    g_content_len = 0UL;

    /* Status line: HTTP/1.x 200 OK */
    p = 0U;
    while (p < hlen && hdr[p] != ' ' && hdr[p] != '\r') p++;
    while (p < hlen && hdr[p] == ' ') p++;
    k = 0U;
    while (p < hlen && hdr[p] >= '0' && hdr[p] <= '9' && k < 3U) {
        g_http_status = g_http_status * 10 + (hdr[p] - '0');
        p++;
        k++;
    }

    /* Scan header lines */
    while (p < hlen && hdr[p] != '\n') p++;
    if (p < hlen) p++;
    while (p < hlen) {
        line_end = p;
        while (line_end < hlen && hdr[line_end] != '\r' && hdr[line_end] != '\n') {
            line_end++;
        }
        if (line_end == p) {
            break;
        }
        if (line_end - p >= 15U && ieq_n((const char *)(hdr + p), "content-length:", 15U)) {
            k = p + 15U;
            while (k < line_end && (hdr[k] == ' ' || hdr[k] == '\t')) k++;
            v = 0UL;
            while (k < line_end && hdr[k] >= '0' && hdr[k] <= '9') {
                v = v * 10UL + (unsigned long)(hdr[k] - '0');
                k++;
            }
            g_content_len = v;
            g_has_cl = 1;
        } else if (line_end - p >= 18U && ieq_n((const char *)(hdr + p), "transfer-encoding:", 18U)) {
            for (k = p + 18U; k + 7U <= line_end; k++) {
                if (ieq_n((const char *)(hdr + k), "chunked", 7U)) {
                    g_is_chunked = 1;
                    break;
                }
            }
        }
        p = line_end;
        while (p < hlen && (hdr[p] == '\r' || hdr[p] == '\n')) p++;
    }
}

static void pump_network_to_ring(void) {
    int r;
    unsigned int i;
    unsigned int body_off;
    unsigned int found;
    char msg[128];

    if (g_net_state != NET_HEADER && g_net_state != NET_BODY) {
        return;
    }
    if (g_net_state == NET_BODY && ring_free() < 2048UL) {
        return;
    }

    if (g_use_tls) {
        r = tls92_recv(g_tls, g_rx_tmp, NET_RX_CAP, 25U);
    } else {
        r = net92_tcp_recv(&g_tcp, g_rx_tmp, NET_RX_CAP, 25U);
    }

    if (r == 0) {
        g_net_state = NET_EOF;
        net_close_all();
        wsprintf(msg, "Stream EOF (%lu bytes RX) - draining buffer", g_body_rx);
        set_status(msg);
        return;
    }
    if (r < 0) {
        /* Timeout is normal during non-blocking polling */
        if (r == NET92_ERR_TIMEOUT) {
            return;
        }
        if (g_use_tls && r == TLS92_ERR_CLOSED) {
            g_net_state = NET_EOF;
            net_close_all();
            return;
        }
        /* Keep polling on soft I/O timeouts from tls92 */
        if (g_use_tls && r == TLS92_ERR_IO) {
            return;
        }
        g_net_state = NET_ERROR;
        wsprintf(msg, "RX error %d: %s", r,
                 (LPSTR)(g_use_tls ? tls92_last_err(g_tls) : net92_last_err()));
        set_status(msg);
        net_close_all();
        return;
    }

    g_total_rx += (unsigned long)r;
    if (g_net_state == NET_HEADER) {
        for (i = 0U; i < (unsigned int)r; i++) {
            if (g_hdr_len < HDR_CAP - 1U) {
                g_hdr_buf[g_hdr_len++] = g_rx_tmp[i];
            }
        }
        g_hdr_buf[g_hdr_len] = 0;
        found = 0U;
        body_off = 0U;
        for (i = 0U; i + 3U < g_hdr_len; i++) {
            if (g_hdr_buf[i] == '\r' && g_hdr_buf[i + 1] == '\n' &&
                g_hdr_buf[i + 2] == '\r' && g_hdr_buf[i + 3] == '\n') {
                found = 1U;
                body_off = i + 4U;
                break;
            }
        }
        if (found) {
            parse_http_header(g_hdr_buf, body_off);
            if (g_http_status != 200) {
                wsprintf(msg, "HTTP %d response from server", g_http_status);
                set_status(msg);
                g_net_state = NET_ERROR;
                net_close_all();
                return;
            }
            g_net_state = NET_BODY;
            wsprintf(msg, "Streaming HTTP 200 (%s, %s)",
                     (LPSTR)(g_use_tls ? "TLS 1.3" : "HTTP"),
                     (LPSTR)(g_is_chunked ? "chunked" : "direct"));
            set_status(msg);
            if (body_off < g_hdr_len) {
                feed_body_bytes(g_hdr_buf + body_off, g_hdr_len - body_off);
                if (g_has_cl && g_body_rx >= g_content_len) {
                    g_net_state = NET_EOF;
                    net_close_all();
                    wsprintf(msg, "Stream complete: %lu bytes", g_body_rx);
                    set_status(msg);
                }
            }
        }
    } else if (g_net_state == NET_BODY) {
        feed_body_bytes(g_rx_tmp, (unsigned int)r);
        if (g_has_cl && g_body_rx >= g_content_len) {
            g_net_state = NET_EOF;
            net_close_all();
            wsprintf(msg, "Stream complete: %lu bytes", g_body_rx);
            set_status(msg);
        }
    }
}

/* Fill a WAVEHDR buffer from the 48KB ring buffer and update oscilloscope */
static void fill_wave_buffer(LPSTR lpOut, int len) {
    int i;
    int sIdx;
    int dev;
    unsigned int maxDev;
    unsigned char b;

    maxDev = 0U;
    for (i = 0; i < len; i++) {
        if (!ring_pop_byte(&b)) {
            b = 128;
            if (g_src_mode != SRC_NONE && g_net_state != NET_EOF) {
                g_underruns++;
            }
        }
        lpOut[i] = (char)b;
        g_samples_played++;
        if (i < SCOPE_PTS * 4 && (i & 3) == 0) {
            sIdx = i >> 2;
            g_scope[sIdx] = b;
        }
        dev = (b >= 128) ? ((int)b - 128) : (128 - (int)b);
        if ((unsigned int)dev > maxDev) {
            maxDev = (unsigned int)dev;
        }
    }
    if (maxDev > g_peak) g_peak = maxDev;
    g_vu_level = maxDev;
}

static void stop_waveout(void) {
    int i;
    g_closing = 1;
    g_wave_started = 0;
    if (g_hwo) {
        waveOutReset(g_hwo);
        for (i = 0; i < NUM_BUFS; i++) {
            if (g_buf_queued[i]) {
                waveOutUnprepareHeader(g_hwo, &g_wh[i], sizeof(WAVEHDR));
                g_buf_queued[i] = 0;
            }
        }
        waveOutClose(g_hwo);
        g_hwo = NULL;
    }
    g_closing = 0;
}

static void stop_all(void) {
    g_playing = 0;
    g_paused = 0;
    g_src_mode = SRC_NONE;
    g_net_state = NET_IDLE;
    stop_waveout();
    net_close_all();
    ring_reset();
    g_stage_len = 0U;
    g_vu_level = 0U;
    set_status("Stopped. Enter HTTPS URL or click Test Synth / ADPCM Test.");
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static int open_waveout_device(HWND hWnd) {
    PCMWAVEFORMAT pcm;
    UINT err;
    char errTxt[80];
    char msg[128];

    if (g_hwo) {
        return 1;
    }
    if (waveOutGetNumDevs() == 0) {
        set_status("No waveOut device found (check SNDBLST2.DRV).");
        return 0;
    }
    pcm.wf.wFormatTag = WAVE_FORMAT_PCM;
    pcm.wf.nChannels = 1;
    pcm.wf.nSamplesPerSec = SAMPLE_RATE;
    pcm.wf.nAvgBytesPerSec = SAMPLE_RATE;
    pcm.wf.nBlockAlign = 1;
    pcm.wBitsPerSample = 8;

    err = waveOutOpen(&g_hwo, (UINT)WAVE_MAPPER, (LPWAVEFORMAT)&pcm,
                      (DWORD)hWnd, 0L, CALLBACK_WINDOW);
    if (err != MMSYSERR_NOERROR) {
        err = waveOutOpen(&g_hwo, 0, (LPWAVEFORMAT)&pcm,
                          (DWORD)hWnd, 0L, CALLBACK_WINDOW);
    }
    if (err != MMSYSERR_NOERROR) {
        waveOutGetErrorText(err, errTxt, sizeof(errTxt));
        wsprintf(msg, "waveOutOpen err %u: %s", err, (LPSTR)errTxt);
        set_status(msg);
        g_hwo = NULL;
        return 0;
    }
    return 1;
}

static void start_wave_playback(void) {
    int i;
    if (!g_hwo || g_wave_started) {
        return;
    }
    g_wave_started = 1;
    for (i = 0; i < NUM_BUFS; i++) {
        memset(&g_wh[i], 0, sizeof(WAVEHDR));
        fill_wave_buffer(g_lpBuf[i], BUF_BYTES);
        g_wh[i].lpData = g_lpBuf[i];
        g_wh[i].dwBufferLength = BUF_BYTES;
        waveOutPrepareHeader(g_hwo, &g_wh[i], sizeof(WAVEHDR));
        g_buf_queued[i] = 1;
        waveOutWrite(g_hwo, &g_wh[i], sizeof(WAVEHDR));
    }
}

static void start_synth_stream(HWND hWnd, int adpcm_loopback) {
    stop_all();
    if (!open_waveout_device(hWnd)) {
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }
    g_src_mode = adpcm_loopback ? SRC_ADPCM_LB : SRC_SYNTH;
    g_audio_fmt = adpcm_loopback ? FMT_WAV_ADPCM : FMT_RAW_PCM8;
    g_wav_rate = 11025U;
    g_wav_ch = 1U;
    g_wav_bits = adpcm_loopback ? 4U : 8U;
    g_syn_sample = 0UL;
    g_ph1 = 0U; g_ph2 = 0U; g_ph3 = 0U; g_ph_bass = 0U;
    g_enc_pred = 0L; g_enc_idx = 0;
    g_adpcm_pred = 0L; g_adpcm_idx = 0;
    g_adpcm_blocks = 0UL;
    g_samples_played = 0UL;
    g_underruns = 0UL;
    g_total_rx = 0UL;
    g_body_rx = 0UL;
    g_peak = 0U;
    g_playing = 1;
    g_paused = 0;
    pump_synth_to_ring();
    start_wave_playback();
    if (adpcm_loopback) {
        set_status("Playing IMA ADPCM 4-bit Loopback -> 48KB Ring -> SNDBLST2.DRV");
    } else {
        set_status("Playing Built-in Synth Stream -> 48KB Ring -> SNDBLST2.DRV");
    }
    InvalidateRect(hWnd, NULL, FALSE);
}

/* Parse http(s)://host[:port]/path */
static int parse_url(const char *url, int *is_https, char *host, int hcap,
                     unsigned int *port, char *path, int pcap) {
    const char *p;
    int i;

    *is_https = 0;
    p = url;
    if (ieq_n(p, "https://", 8U)) {
        *is_https = 1;
        *port = 443U;
        p += 8;
    } else if (ieq_n(p, "http://", 7U)) {
        *is_https = 0;
        *port = 80U;
        p += 7;
    } else {
        *is_https = 1;
        *port = 443U;
    }

    i = 0;
    while (*p != 0 && *p != '/' && *p != ':' && *p != '?') {
        if (i < hcap - 1) {
            host[i++] = *p;
        }
        p++;
    }
    host[i] = 0;
    if (i == 0) {
        return 0;
    }
    if (*p == ':') {
        unsigned int prt = 0U;
        p++;
        while (*p >= '0' && *p <= '9') {
            prt = prt * 10U + (unsigned int)(*p - '0');
            p++;
        }
        if (prt > 0U) {
            *port = prt;
        }
    }
    i = 0;
    if (*p == '/') {
        while (*p != 0 && i < pcap - 1) {
            path[i++] = *p++;
        }
    } else {
        path[i++] = '/';
        while (*p != 0 && i < pcap - 1) {
            path[i++] = *p++;
        }
    }
    path[i] = 0;
    return 1;
}

static void start_net_stream(HWND hWnd) {
    char host[128];
    char path[224];
    char req[768];
    char msg[144];
    unsigned char ip[4];
    unsigned int port;
    int is_https;
    int r;
    int rlen;
    HCURSOR old_cur;

    GetWindowText(g_hUrl, g_url_buf, URL_CAP - 1);
    g_url_buf[URL_CAP - 1] = 0;
    if (!parse_url(g_url_buf, &is_https, host, sizeof(host), &port, path, sizeof(path))) {
        set_status("Invalid URL. Use https://host/stream.wav");
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }

    stop_all();
    if (!open_waveout_device(hWnd)) {
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    wsprintf(msg, "Resolving %s via DNS...", (LPSTR)host);
    set_status(msg);
    UpdateWindow(hWnd);

    r = net92_dns(host, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg, "DNS failed: %s", (LPSTR)net92_last_err());
        set_status(msg);
        stop_waveout();
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }

    wsprintf(msg, "TCP connecting %u.%u.%u.%u:%u ...",
             ip[0], ip[1], ip[2], ip[3], port);
    set_status(msg);
    UpdateWindow(hWnd);

    r = net92_tcp_connect(&g_tcp, ip, port, 10000U);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg, "TCP connect failed: %s", (LPSTR)net92_last_err());
        set_status(msg);
        stop_waveout();
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }

    g_use_tls = is_https;
    if (is_https) {
        wsprintf(msg, "TLS 1.3 handshake with %s ...", (LPSTR)host);
        set_status(msg);
        UpdateWindow(hWnd);
        r = tls92_connect(&g_tls, aud_tls_send_cb, aud_tls_recv_cb, &g_tcp, host);
        if (r != TLS92_OK || !g_tls) {
            SetCursor(old_cur);
            wsprintf(msg, "TLS 1.3 failed: %s", (LPSTR)tls92_last_err(g_tls));
            set_status(msg);
            net_close_all();
            stop_waveout();
            InvalidateRect(hWnd, NULL, FALSE);
            return;
        }
    }

    /* Optional in-memory Gemini API key parameter for direct TTS audio endpoints */
    if (g_api_key[0] != 0 && strstr(host, "generativelanguage.googleapis.com") != NULL &&
        strstr(path, "key=") == NULL) {
        wsprintf(req,
            "GET %s%skey=%s HTTP/1.1\r\n"
            "Host: %s\r\n"
            "User-Agent: AUDIO92/1.0 (Win3.1)\r\n"
            "Connection: close\r\n\r\n",
            (LPSTR)path,
            (LPSTR)(strchr(path, '?') ? "&" : "?"),
            (LPSTR)g_api_key,
            (LPSTR)host);
    } else {
        wsprintf(req,
            "GET %s HTTP/1.1\r\n"
            "Host: %s\r\n"
            "User-Agent: AUDIO92/1.0 (Win3.1)\r\n"
            "Connection: close\r\n\r\n",
            (LPSTR)path,
            (LPSTR)host);
    }
    rlen = lstrlen(req);
    if (g_use_tls) {
        r = tls92_send(g_tls, (const unsigned char *)req, (unsigned int)rlen);
    } else {
        r = net92_tcp_send(&g_tcp, (const unsigned char *)req, (unsigned int)rlen);
    }
    SetCursor(old_cur);
    if (r < 0) {
        set_status("HTTP GET send failed.");
        net_close_all();
        stop_waveout();
        InvalidateRect(hWnd, NULL, FALSE);
        return;
    }

    g_src_mode = SRC_NET;
    g_net_state = NET_HEADER;
    g_hdr_len = 0U;
    g_stage_len = 0U;
    g_wav_hdr_done = 0;
    g_wav_in_data = 0;
    g_wav_rate = 11025U;
    g_wav_ch = 1U;
    g_wav_bits = 8U;
    g_audio_fmt = FMT_RAW_PCM8;
    g_chk_state = 0;
    g_chk_left = 0UL;
    g_http_status = 0;
    g_total_rx = 0UL;
    g_body_rx = 0UL;
    g_samples_played = 0UL;
    g_underruns = 0UL;
    g_adpcm_blocks = 0UL;
    g_peak = 0U;
    g_playing = 1;
    g_paused = 0;
    set_status("Connected! Pre-buffering 48KB ring buffer...");
    InvalidateRect(hWnd, NULL, FALSE);
}

static const char *fmt_name(void) {
    if (g_force_raw) return "RAW PCM8 (forced)";
    switch (g_audio_fmt) {
    case FMT_WAV_ADPCM: return "WAV IMA-ADPCM 4b";
    case FMT_WAV_PCM16: return "WAV PCM16->8b";
    case FMT_WAV_PCM8:  return "WAV PCM8";
    default:            return "RAW PCM8";
    }
}

static void draw_bevel_sunken(HDC hdc, const RECT *rc) {
    HPEN pDark;
    HPEN pLight;
    HPEN oldP;
    pDark = CreatePen(PS_SOLID, 1, RGB(96, 96, 96));
    pLight = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    oldP = SelectObject(hdc, pDark);
    MoveTo(hdc, rc->left, rc->bottom - 1);
    LineTo(hdc, rc->left, rc->top);
    LineTo(hdc, rc->right - 1, rc->top);
    SelectObject(hdc, pLight);
    MoveTo(hdc, rc->left, rc->bottom - 1);
    LineTo(hdc, rc->right - 1, rc->bottom - 1);
    LineTo(hdc, rc->right - 1, rc->top);
    SelectObject(hdc, oldP);
    DeleteObject(pDark);
    DeleteObject(pLight);
}

static void paint_ui(HWND hWnd, HDC hdc) {
    RECT rc;
    RECT scRc;
    RECT ringRc;
    RECT vuRc;
    RECT fillRc;
    HBRUSH br;
    HPEN pGrid;
    HPEN pWave;
    HPEN pPeak;
    HPEN oldP;
    HFONT oldF;
    int i;
    int x;
    int y;
    int midY;
    int sw;
    int sh;
    int fillW;
    int pct;
    int vuW;
    char buf[128];

    GetClientRect(hWnd, &rc);
    br = CreateSolidBrush(RGB(192, 192, 192));
    FillRect(hdc, &rc, br);
    DeleteObject(br);

    oldF = SelectObject(hdc, g_hFontUI ? g_hFontUI : GetStockObject(SYSTEM_FONT));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));
    TextOut(hdc, 10, 12, "URL:", 4);

    /* Phosphor CRT Oscilloscope */
    scRc.left = 10;
    scRc.top = 72;
    scRc.right = rc.right - 10;
    scRc.bottom = 224;
    br = CreateSolidBrush(RGB(6, 20, 12));
    FillRect(hdc, &scRc, br);
    DeleteObject(br);
    draw_bevel_sunken(hdc, &scRc);

    sw = scRc.right - scRc.left - 6;
    sh = scRc.bottom - scRc.top - 6;
    midY = scRc.top + 3 + sh / 2;

    pGrid = CreatePen(PS_SOLID, 1, RGB(20, 62, 36));
    oldP = SelectObject(hdc, pGrid);
    MoveTo(hdc, scRc.left + 3, midY);
    LineTo(hdc, scRc.right - 3, midY);
    for (i = 1; i < 8; i++) {
        x = scRc.left + 3 + (sw * i) / 8;
        MoveTo(hdc, x, scRc.top + 3);
        LineTo(hdc, x, scRc.bottom - 3);
    }
    for (i = 1; i < 4; i++) {
        y = scRc.top + 3 + (sh * i) / 4;
        if (i != 2) {
            MoveTo(hdc, scRc.left + 3, y);
            LineTo(hdc, scRc.right - 3, y);
        }
    }
    SelectObject(hdc, oldP);
    DeleteObject(pGrid);

    /* Peak-hold guide lines */
    if (g_peak > 4U) {
        int py;
        py = (int)(((long)g_peak * (long)(sh / 2)) / 128L);
        pPeak = CreatePen(PS_DOT, 1, RGB(255, 190, 48));
        oldP = SelectObject(hdc, pPeak);
        MoveTo(hdc, scRc.left + 3, midY - py);
        LineTo(hdc, scRc.right - 3, midY - py);
        MoveTo(hdc, scRc.left + 3, midY + py);
        LineTo(hdc, scRc.right - 3, midY + py);
        SelectObject(hdc, oldP);
        DeleteObject(pPeak);
    }

    /* Live phosphor waveform trace */
    pWave = CreatePen(PS_SOLID, 1, RGB(64, 255, 128));
    oldP = SelectObject(hdc, pWave);
    for (i = 0; i < SCOPE_PTS; i++) {
        x = scRc.left + 3 + (int)(((long)i * (long)sw) / (long)(SCOPE_PTS - 1));
        y = midY - (int)(((long)((int)g_scope[i] - 128) * (long)(sh / 2)) / 128L);
        if (y < scRc.top + 3) y = scRc.top + 3;
        if (y > scRc.bottom - 3) y = scRc.bottom - 3;
        if (i == 0) MoveTo(hdc, x, y);
        else LineTo(hdc, x, y);
    }
    SelectObject(hdc, oldP);
    DeleteObject(pWave);

    /* Scope corner labels */
    SetTextColor(hdc, RGB(80, 230, 140));
    TextOut(hdc, scRc.left + 8, scRc.top + 6, "CH1: 11025 Hz MONO 8-BIT PCM", 28);
    sprintf(buf, "FMT: %s", fmt_name());
    TextOut(hdc, scRc.right - 175, scRc.top + 6, buf, lstrlen(buf));

    /* 48KB Ring Buffer Fill Bar */
    SetTextColor(hdc, RGB(0, 0, 0));
    pct = (int)((g_ring_count * 100UL) / RING_SIZE);
    sprintf(buf, "48KB Ring Buffer: %lu / %lu B (%d%%)", g_ring_count, RING_SIZE, pct);
    TextOut(hdc, 10, 232, buf, lstrlen(buf));

    ringRc.left = 10;
    ringRc.top = 248;
    ringRc.right = 330;
    ringRc.bottom = 264;
    br = CreateSolidBrush(RGB(20, 20, 20));
    FillRect(hdc, &ringRc, br);
    DeleteObject(br);
    draw_bevel_sunken(hdc, &ringRc);
    fillW = (int)(((long)(ringRc.right - ringRc.left - 4) * (long)g_ring_count) / (long)RING_SIZE);
    if (fillW > 0) {
        fillRc.left = ringRc.left + 2;
        fillRc.top = ringRc.top + 2;
        fillRc.right = ringRc.left + 2 + fillW;
        fillRc.bottom = ringRc.bottom - 2;
        br = CreateSolidBrush(pct < 15 ? RGB(240, 64, 48) :
                              (pct < 40 ? RGB(240, 196, 32) : RGB(48, 224, 96)));
        FillRect(hdc, &fillRc, br);
        DeleteObject(br);
    }

    /* Live VU Level Meter */
    TextOut(hdc, 344, 232, "VU Level:", 9);
    vuRc.left = 344;
    vuRc.top = 248;
    vuRc.right = rc.right - 10;
    vuRc.bottom = 264;
    br = CreateSolidBrush(RGB(20, 20, 20));
    FillRect(hdc, &vuRc, br);
    DeleteObject(br);
    draw_bevel_sunken(hdc, &vuRc);
    vuW = (int)(((long)(vuRc.right - vuRc.left - 4) * (long)g_vu_level) / 128L);
    if (vuW > vuRc.right - vuRc.left - 4) vuW = vuRc.right - vuRc.left - 4;
    if (vuW > 0) {
        fillRc.left = vuRc.left + 2;
        fillRc.top = vuRc.top + 2;
        fillRc.right = vuRc.left + 2 + vuW;
        fillRc.bottom = vuRc.bottom - 2;
        br = CreateSolidBrush(g_vu_level > 110U ? RGB(255, 64, 48) :
                              (g_vu_level > 80U ? RGB(255, 200, 32) : RGB(64, 255, 128)));
        FillRect(hdc, &fillRc, br);
        DeleteObject(br);
    }

    /* Telemetry strip */
    sprintf(buf, "HTTP:%d  TLS:%s  RX:%luB  Played:%lu  Underruns:%lu  ADPCM:%lu blks",
            g_http_status,
            g_use_tls ? "1.3(0x1303)" : "OFF",
            g_body_rx, g_samples_played, g_underruns, g_adpcm_blocks);
    TextOut(hdc, 10, 272, buf, lstrlen(buf));

    sprintf(buf, "WAV: %uHz %uch %ub  DoubleBuf: 2x%dB  Key:%s",
            g_wav_rate, g_wav_ch, g_wav_bits, BUF_BYTES,
            g_api_key[0] ? "ENV" : "NONE");
    TextOut(hdc, 10, 289, buf, lstrlen(buf));

    /* Status bar */
    rc.left = 10; rc.top = 309; rc.right = rc.right - 10; rc.bottom = 330;
    draw_bevel_sunken(hdc, &rc);
    TextOut(hdc, 16, 313, g_status, lstrlen(g_status));

    SelectObject(hdc, oldF);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    LPWAVEHDR pwh;
    int i;
    int idx;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(ANSI_VAR_FONT);
        for (i = 0; i < SCOPE_PTS; i++) g_scope[i] = 128;

        /* 48KB GlobalAlloc ring buffer + double WAVEHDR buffers */
        g_hRing = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, RING_SIZE);
        g_lpRing = g_hRing ? (unsigned char FAR *)GlobalLock(g_hRing) : NULL;
        for (i = 0; i < NUM_BUFS; i++) {
            g_hBuf[i] = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, BUF_BYTES);
            g_lpBuf[i] = g_hBuf[i] ? (LPSTR)GlobalLock(g_hBuf[i]) : NULL;
            g_buf_queued[i] = 0;
        }
        g_tcp.open = 0;
        load_key_from_env();

        g_hUrl = CreateWindow("EDIT", "https://example.com/audio/demo11k.wav",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            46, 8, 534, 22, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        SendMessage(g_hUrl, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("BUTTON", "Stream URL",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            10, 38, 92, 26, hWnd, (HMENU)ID_STREAM, g_hInst, NULL);
        CreateWindow("BUTTON", "Test Synth",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            108, 38, 92, 26, hWnd, (HMENU)ID_TEST, g_hInst, NULL);
        CreateWindow("BUTTON", "ADPCM Test",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            206, 38, 94, 26, hWnd, (HMENU)ID_ADPCM_TEST, g_hInst, NULL);
        CreateWindow("BUTTON", "Pause",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            306, 38, 70, 26, hWnd, (HMENU)ID_PAUSE, g_hInst, NULL);
        CreateWindow("BUTTON", "Stop",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            382, 38, 70, 26, hWnd, (HMENU)ID_STOP, g_hInst, NULL);
        CreateWindow("BUTTON", "Force Raw PCM",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            464, 41, 118, 20, hWnd, (HMENU)ID_RAW_MODE, g_hInst, NULL);

        set_status("Ready - 48KB ring buffer allocated. Click Test Synth or ADPCM Test!");
        SetTimer(hWnd, 1, 35, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_STREAM) {
            start_net_stream(hWnd);
        } else if (wParam == ID_TEST) {
            start_synth_stream(hWnd, 0);
        } else if (wParam == ID_ADPCM_TEST) {
            start_synth_stream(hWnd, 1);
        } else if (wParam == ID_PAUSE) {
            if (g_playing && g_hwo) {
                g_paused = !g_paused;
                if (g_paused) {
                    waveOutPause(g_hwo);
                    set_status("Paused.");
                } else {
                    waveOutRestart(g_hwo);
                    set_status("Resumed.");
                }
                InvalidateRect(hWnd, NULL, FALSE);
            }
        } else if (wParam == ID_STOP) {
            stop_all();
        } else if (wParam == ID_RAW_MODE) {
            g_force_raw = (int)SendDlgItemMessage(hWnd, ID_RAW_MODE, BM_GETCHECK, 0, 0L);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case MM_WOM_DONE:
        if (g_playing && !g_closing && g_hwo) {
            pwh = (LPWAVEHDR)lParam;
            idx = (pwh == &g_wh[0]) ? 0 : 1;
            waveOutUnprepareHeader(g_hwo, pwh, sizeof(WAVEHDR));
            g_buf_queued[idx] = 0;
            if (g_src_mode == SRC_SYNTH || g_src_mode == SRC_ADPCM_LB) {
                pump_synth_to_ring();
            }
            if (g_net_state == NET_EOF && g_ring_count == 0UL) {
                stop_all();
                return 0;
            }
            fill_wave_buffer(pwh->lpData, BUF_BYTES);
            pwh->dwBufferLength = BUF_BYTES;
            pwh->dwFlags = 0;
            waveOutPrepareHeader(g_hwo, pwh, sizeof(WAVEHDR));
            g_buf_queued[idx] = 1;
            waveOutWrite(g_hwo, pwh, sizeof(WAVEHDR));
        }
        return 0;

    case WM_TIMER:
        if (g_playing && !g_paused) {
            if (g_src_mode == SRC_NET) {
                pump_network_to_ring();
                if (!g_wave_started && (g_ring_count >= PREBUF_BYTES ||
                    (g_net_state == NET_EOF && g_ring_count > 0UL))) {
                    start_wave_playback();
                }
            } else if (g_src_mode == SRC_SYNTH || g_src_mode == SRC_ADPCM_LB) {
                pump_synth_to_ring();
            }
            if (g_peak > 2U) g_peak -= 2U;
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
        stop_all();
        for (i = 0; i < NUM_BUFS; i++) {
            if (g_hBuf[i]) {
                GlobalUnlock(g_hBuf[i]);
                GlobalFree(g_hBuf[i]);
                g_hBuf[i] = NULL;
                g_lpBuf[i] = NULL;
            }
        }
        if (g_hRing) {
            GlobalUnlock(g_hRing);
            GlobalFree(g_hRing);
            g_hRing = NULL;
            g_lpRing = NULL;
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
    wc.lpszClassName = "Audio92Class";
    if (!RegisterClass(&wc)) {
        return 0;
    }

    hWnd = CreateWindow("Audio92Class", "AUDIO92 Live HTTPS Stream Player (PCM/WAV/ADPCM)",
        WS_OVERLAPPEDWINDOW, 40, 40, 600, 368, NULL, NULL, hInst, NULL);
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
