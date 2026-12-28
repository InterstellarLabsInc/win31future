#include <windows.h>
#include <dos.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * BRAIN92.EXE - AI-Searchable CARDFILE (.CRD) & CALENDAR (.CAL) Vault
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Real binary Windows 3.0/3.1 CARDFILE (.CRD) parser (MGC & RRG headers)
 *     and genuine binary MGC writer matching exact 52-byte CARDHEADER layout:
 *       reserved[6], unsigned long lfData, unsigned char flags, char line[41]
 *   - Real binary CALENDAR (.CAL) text extractor checking vrgbMagic header.
 *   - Scans C:\WINDOWS\*.CRD and C:\WINDOWS\*.CAL via _dos_findfirst/_dos_findnext.
 *   - Instant local full-text search across all loaded cards and calendar notes.
 *   - Natural-language Q&A via direct TLS 1.3 Gemini API using top matching cards.
 *   - "Save Card" writes AI answer straight into C:\WINDOWS\BRAIN92.CRD (real MGC!).
 */

#define MAX_CARDS     64
#define CARD_LINE_MAX 41
#define CARD_TEXT_MAX 256
#define VAULT_CRD     "C:\\WINDOWS\\BRAIN92.CRD"

#define ID_QUERY      401
#define ID_BTN_SCAN   402
#define ID_BTN_FIND   403
#define ID_BTN_ASK    404
#define ID_BTN_SAVE   405
#define ID_BTN_DEMO   406
#define ID_BTN_KEY    407
#define ID_LIST       408
#define ID_BODY       409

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

/* Exact Win31 CARDFILE.H CARDHEADER (packed 52 bytes under -Zp) */
typedef struct {
    char          reserved[6];
    unsigned long lfData;
    unsigned char flags;
    char          line[CARD_LINE_MAX];
} CRD_HDR;

typedef struct {
    char title[CARD_LINE_MAX];
    char body[CARD_TEXT_MAX];
    char source[16];
} VAULT_CARD;

static const unsigned char g_cal_magic[8] = {
    'C' + 'r', 'A' + 'a', 'L' + 'd', 'E' + 'n',
    'N' + 'e', 'D' + 'l', 'A' + 'a', 'R' + 'c'
};

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hQuery;
static HWND      g_hList;
static HWND      g_hBody;
static HWND      g_hKeyDlg;
static HWND      g_hKeyEdit;
static HFONT     g_hFontUI;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;
static HGLOBAL   g_hCards;

static char      g_api_key[GEM_MAX_KEY];
static char      g_near_chunk[768];
static char      g_status[144];
static char      g_key_badge[32];
static char      g_last_answer[CARD_TEXT_MAX];
static char      g_last_question[64];
static int       g_ncards = 0;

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

static int str_contains_ci(const char FAR *hay, const char *needle) {
    unsigned int i, j;
    if (!needle || needle[0] == 0) return 1;
    for (i = 0; hay[i] != 0; i++) {
        j = 0;
        while (needle[j] != 0 && hay[i + j] != 0 &&
               to_lower_ch(hay[i + j]) == to_lower_ch(needle[j])) {
            j++;
        }
        if (needle[j] == 0) return 1;
    }
    return 0;
}

static void far_copy_from_near(char FAR *dst, const char *src, unsigned long len) {
    unsigned long i;
    for (i = 0; i < len; i++) dst[i] = src[i];
}

static void far_append_cstr(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s) {
    unsigned long i;
    i = 0;
    while (s[i] != 0 && *pos + 1 < cap) { dst[*pos] = s[i]; (*pos)++; i++; }
    if (*pos < cap) dst[*pos] = 0;
}

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char ch) {
    if (*pos + 1 < cap) { dst[*pos] = ch; (*pos)++; dst[*pos] = 0; }
}

static void far_append_ulong(char FAR *dst, unsigned long *pos, unsigned long cap, unsigned long val) {
    char tmp[16]; int n, i;
    if (val == 0) { far_append_ch(dst, pos, cap, '0'); return; }
    n = 0; while (val > 0 && n < 15) { tmp[n++] = (char)('0' + (val % 10)); val /= 10; }
    for (i = n - 1; i >= 0; i--) far_append_ch(dst, pos, cap, tmp[i]);
}

static void trim_crlf(char *s) {
    int n; n = lstrlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
}

static void update_key_badge(void) {
    int klen; klen = lstrlen(g_api_key);
    if (klen > 0) wsprintf(g_key_badge, "Key: SET (%d)", klen);
    else lstrcpy(g_key_badge, "Key: NONE");
}

static void load_key_from_dos_env(void) {
    LPSTR env, p; const char *target = "GEMINI_API_KEY"; int tlen, i, match, vlen;
    g_api_key[0] = 0;
    env = GetDOSEnvironment();
    if (!env) { update_key_badge(); return; }
    tlen = lstrlen(target); p = env;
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
        while (*p != 0) p++; p++;
    }
    update_key_badge();
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) InvalidateRect(g_hWnd, NULL, FALSE);
}

static void add_vault_card(const char *title, const char *body, const char *src) {
    VAULT_CARD FAR *cards;
    int i;
    if (g_ncards >= MAX_CARDS) return;
    cards = (VAULT_CARD FAR *)GlobalLock(g_hCards);
    if (!cards) return;
    for (i = 0; i < CARD_LINE_MAX - 1 && title[i] != 0; i++) cards[g_ncards].title[i] = title[i];
    cards[g_ncards].title[i] = 0;
    for (i = 0; i < CARD_TEXT_MAX - 1 && body[i] != 0; i++) cards[g_ncards].body[i] = body[i];
    cards[g_ncards].body[i] = 0;
    for (i = 0; i < 15 && src[i] != 0; i++) cards[g_ncards].source[i] = src[i];
    cards[g_ncards].source[i] = 0;
    g_ncards++;
    GlobalUnlock(g_hCards);
}

static void refresh_listbox(const char *filter) {
    VAULT_CARD FAR *cards;
    char row[64];
    char ttl[41];
    char src[16];
    int i, j;
    if (!g_hList) return;
    SendMessage(g_hList, LB_RESETCONTENT, 0, 0L);
    cards = (VAULT_CARD FAR *)GlobalLock(g_hCards);
    if (!cards) return;
    for (i = 0; i < g_ncards; i++) {
        if (filter && filter[0] != 0) {
            if (!str_contains_ci(cards[i].title, filter) &&
                !str_contains_ci(cards[i].body, filter)) {
                continue;
            }
        }
        for (j = 0; j < 40 && cards[i].title[j]; j++) ttl[j] = cards[i].title[j];
        ttl[j] = 0;
        for (j = 0; j < 15 && cards[i].source[j]; j++) src[j] = cards[i].source[j];
        src[j] = 0;
        wsprintf(row, "%s  [%s]", (LPSTR)ttl, (LPSTR)src);
        SendMessage(g_hList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)row);
    }
    GlobalUnlock(g_hCards);
}

/* Genuine Win31 CARDFILE binary MGC / RRG parser */
static int load_crd_file(const char *fullpath, const char *short_name) {
    HFILE hf;
    char sig[4];
    unsigned long idMax;
    unsigned int count, i, bmSize, tSize;
    CRD_HDR hdr;
    char body[CARD_TEXT_MAX];
    int loaded;

    hf = _lopen(fullpath, OF_READ);
    if (hf == HFILE_ERROR) return 0;

    if (_lread(hf, sig, 3) != 3) { _lclose(hf); return 0; }
    sig[3] = 0;
    if (lstrcmp(sig, "RRG") == 0) {
        if (_lread(hf, &idMax, 4) != 4) { _lclose(hf); return 0; }
    } else if (lstrcmp(sig, "MGC") != 0) {
        _lclose(hf);
        return 0;
    }

    count = 0;
    if (_lread(hf, &count, 2) != 2) { _lclose(hf); return 0; }
    if (count > MAX_CARDS) count = MAX_CARDS;

    loaded = 0;
    for (i = 0; i < count; i++) {
        long cur_pos;
        if (_llseek(hf, (lstrcmp(sig, "RRG") == 0 ? 9L : 5L) + (long)i * (long)sizeof(CRD_HDR), 0) == -1) break;
        if (_lread(hf, &hdr, sizeof(CRD_HDR)) != sizeof(CRD_HDR)) break;
        hdr.line[CARD_LINE_MAX - 1] = 0;
        cur_pos = _llseek(hf, hdr.lfData, 0);
        if (cur_pos == -1) break;
        bmSize = 0;
        if (_lread(hf, &bmSize, 2) != 2) break;
        if (bmSize > 0) {
            _llseek(hf, (long)bmSize + (lstrcmp(sig, "MGC") == 0 ? 6L : 0L), 1);
        }
        tSize = 0;
        if (_lread(hf, &tSize, 2) != 2) break;
        if (tSize >= CARD_TEXT_MAX) tSize = CARD_TEXT_MAX - 1;
        if (tSize > 0) _lread(hf, body, tSize);
        body[tSize] = 0;
        add_vault_card(hdr.line, body, short_name);
        loaded++;
    }
    _lclose(hf);
    return loaded;
}

/* Genuine Win31 CARDFILE binary MGC writer */
static int save_mgc_crd(const char *fullpath) {
    HFILE hf;
    VAULT_CARD FAR *cards;
    CRD_HDR hdr;
    unsigned int count, i, j, bmZero, tSize;
    unsigned long offset;
    char body[CARD_TEXT_MAX];

    cards = (VAULT_CARD FAR *)GlobalLock(g_hCards);
    if (!cards) return 0;

    count = (unsigned int)g_ncards;
    hf = _lcreat(fullpath, 0);
    if (hf == HFILE_ERROR) {
        GlobalUnlock(g_hCards);
        return 0;
    }

    _lwrite(hf, "MGC", 3);
    _lwrite(hf, &count, 2);
    offset = 5UL + (unsigned long)count * (unsigned long)sizeof(CRD_HDR);

    /* Write headers first */
    for (i = 0; i < count; i++) {
        memset(&hdr, 0, sizeof(CRD_HDR));
        hdr.lfData = offset;
        hdr.flags = 0;
        for (j = 0; j < CARD_LINE_MAX - 1 && cards[i].title[j]; j++) {
            hdr.line[j] = cards[i].title[j];
        }
        hdr.line[j] = 0;
        _lwrite(hf, &hdr, sizeof(CRD_HDR));

        tSize = 0;
        while (cards[i].body[tSize] != 0 && tSize < CARD_TEXT_MAX - 1) tSize++;
        offset += 4UL + (unsigned long)tSize;
    }

    /* Write card bodies */
    bmZero = 0;
    for (i = 0; i < count; i++) {
        tSize = 0;
        while (cards[i].body[tSize] != 0 && tSize < CARD_TEXT_MAX - 1) {
            body[tSize] = cards[i].body[tSize];
            tSize++;
        }
        body[tSize] = 0;
        _lwrite(hf, &bmZero, 2);
        _lwrite(hf, &tSize, 2);
        if (tSize > 0) _lwrite(hf, body, tSize);
    }

    _lclose(hf);
    GlobalUnlock(g_hCards);
    return 1;
}

/* Win31 CALENDAR (.CAL) magic check & printable note extractor */
static int load_cal_file(const char *fullpath, const char *short_name) {
    HFILE hf;
    unsigned char hdr[8];
    unsigned char buf[1024];
    char note[CARD_TEXT_MAX];
    int n, i, ni, run_len, added;

    hf = _lopen(fullpath, OF_READ);
    if (hf == HFILE_ERROR) return 0;
    if (_lread(hf, hdr, 8) != 8) { _lclose(hf); return 0; }
    if (memcmp(hdr, g_cal_magic, 8) != 0) { _lclose(hf); return 0; }

    added = 0;
    ni = 0;
    run_len = 0;
    while ((n = _lread(hf, buf, sizeof(buf))) > 0 && added < 8) {
        for (i = 0; i < n; i++) {
            if (buf[i] >= 0x20 && buf[i] <= 0x7E) {
                if (ni < CARD_TEXT_MAX - 1) note[ni++] = (char)buf[i];
                run_len++;
            } else {
                if (run_len >= 12) {
                    note[ni] = 0;
                    add_vault_card("Calendar Entry", note, short_name);
                    added++;
                }
                ni = 0; run_len = 0;
            }
        }
    }
    _lclose(hf);
    return added;
}

static void scan_vault(void) {
    struct find_t fi;
    char path[80];
    char msg[128];
    int res;

    g_ncards = 0;

    res = _dos_findfirst("C:\\WINDOWS\\*.CRD", _A_NORMAL, &fi);
    while (res == 0) {
        wsprintf(path, "C:\\WINDOWS\\%s", (LPSTR)fi.name);
        load_crd_file(path, fi.name);
        res = _dos_findnext(&fi);
    }

    res = _dos_findfirst("C:\\WINDOWS\\*.CAL", _A_NORMAL, &fi);
    while (res == 0) {
        wsprintf(path, "C:\\WINDOWS\\%s", (LPSTR)fi.name);
        load_cal_file(path, fi.name);
        res = _dos_findnext(&fi);
    }

    refresh_listbox("");
    wsprintf(msg, "Vault scanned: %d cards/events loaded from C:\\WINDOWS\\", g_ncards);
    set_status(msg);
}

static void create_demo_crd(void) {
    g_ncards = 0;
    add_vault_card("WIN31 Build Notes",
        "MSC 6.0 flags: -c -G2sw -W2 -AM -Oas -Zp.\r\nLink with LIBW MLIBCEW TOOLHELP.\r\nRC -31 stamps NE exe.",
        "BRAIN92.CRD");
    add_vault_card("NE2000 Network Setup",
        "DOSBox-X SLiRP: Guest 10.0.2.15, GW 10.0.2.2, DNS 10.0.2.3.\r\nI/O base 0x300, polling mode.",
        "BRAIN92.CRD");
    add_vault_card("TLS 1.3 Cipher Suite",
        "TLS_CHACHA20_POLY1305_SHA256 (0x1303) with X25519 ECDHE and HKDF-SHA256 Finished check.",
        "BRAIN92.CRD");
    add_vault_card("1992 Launch Party",
        "April 6, 1992: Windows 3.1 release! Demo TASKBAR, SHEET92, QUEST92, COACH92, BRAIN92.",
        "BRAIN92.CRD");
    if (save_mgc_crd(VAULT_CRD)) {
        refresh_listbox("");
        set_status("Wrote real binary MGC Cardfile: " VAULT_CRD);
    } else {
        refresh_listbox("");
        set_status("Demo cards loaded in memory (could not write " VAULT_CRD ")");
    }
}

/* TLS helper */
static int b92_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    NET92_TCP *tcp; unsigned int sent; int r;
    tcp = (NET92_TCP *)io; sent = 0;
    while (sent < len) {
        r = net92_tcp_send(tcp, buf + sent, len - sent);
        if (r < 0) return r; if (r == 0) break; sent += (unsigned int)r;
    }
    return (int)sent;
}

static int b92_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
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
    unsigned long o; unsigned char b; char e; o = 0; out[0] = 0;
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
            if (depth > 0) depth--; p++;
        } else if (c == '"') {
            p++; ks = p;
            while (p < jlen) {
                if (j[p] == '\\' && p + 1 < jlen) p += 2;
                else if (j[p] == '"') break; else p++;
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
    unsigned long i; int code; i = 0;
    while (i < hend && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') i++;
    while (i < hend && raw[i] == ' ') i++;
    code = 0; while (i < hend && raw[i] >= '0' && raw[i] <= '9') { code = code * 10 + (raw[i] - '0'); i++; }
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

static void ask_ai_vault(const char *question) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    VAULT_CARD FAR *cards;
    char FAR *lpReq; char FAR *lpRaw; char FAR *lpBody; char FAR *lpDisp;
    unsigned long req_pos, bs, blen, sent, clen, hend, hskip, total, coff, jlen;
    unsigned int to_send;
    int got_hdr, is_chk, has_cl, r, st, ok, i, j;
    char prompt[512];
    char ctx[300];
    int cp;

    lstrcpyn(g_last_question, question, sizeof(g_last_question));
    g_last_question[sizeof(g_last_question) - 1] = 0;

    if (lstrlen(g_api_key) == 0) {
        SetWindowText(g_hBody, "Set your Gemini API key (Key button) for AI Q&A over your .CRD vault!");
        set_status("No API key set");
        return;
    }

    cp = 0; ctx[0] = 0;
    cards = (VAULT_CARD FAR *)GlobalLock(g_hCards);
    if (cards) {
        for (i = 0; i < g_ncards && i < 6 && cp < (int)sizeof(ctx) - 60; i++) {
            for (j = 0; cards[i].title[j] && cp < (int)sizeof(ctx) - 4; j++) ctx[cp++] = cards[i].title[j];
            ctx[cp++] = ':'; ctx[cp++] = ' ';
            for (j = 0; cards[i].body[j] && j < 40 && cp < (int)sizeof(ctx) - 4; j++) {
                ctx[cp++] = (cards[i].body[j] == '\r' || cards[i].body[j] == '\n') ? ' ' : cards[i].body[j];
            }
            ctx[cp++] = ';'; ctx[cp++] = ' ';
        }
        ctx[cp] = 0;
        GlobalUnlock(g_hCards);
    }

    wsprintf(prompt, "Based on my Windows 3.1 Cardfile notes [%s], answer concisely: %s",
        (LPSTR)ctx, (LPSTR)question);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    set_status("TLS 1.3 querying Gemini with vault context ...");
    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) { SetCursor(old_cur); set_status(net92_last_err()); return; }
    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) { SetCursor(old_cur); set_status(net92_last_err()); return; }
    tls = NULL;
    r = tls92_connect(&tls, b92_tls_send_cb, b92_tls_recv_cb, &tcp, GEM_HOST);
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
            for (i = 0; i < CARD_TEXT_MAX - 1 && lpDisp[i] != 0; i++) g_last_answer[i] = lpDisp[i];
            g_last_answer[i] = 0;
            SetWindowText(g_hBody, (LPCSTR)lpDisp);
            set_status("AI Answer ready - click Save Card to write into BRAIN92.CRD!");
        } else {
            wsprintf(prompt, "Vault AI HTTP %d", st);
            set_status(prompt);
        }
    }
    GlobalUnlock(g_hReq); GlobalUnlock(g_hRaw); GlobalUnlock(g_hBody); GlobalUnlock(g_hDisp);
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
        SetFocus(g_hKeyEdit); return 0;
    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hKeyEdit, tmp, sizeof(tmp)); trim_crlf(tmp);
            lstrcpyn(g_api_key, tmp, sizeof(g_api_key)); g_api_key[sizeof(g_api_key) - 1] = 0;
            memset(tmp, 0, sizeof(tmp)); SetWindowText(g_hKeyEdit, "");
            update_key_badge();
            set_status(lstrlen(g_api_key) > 0 ? "API key set in memory" : "API key cleared");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key)); SetWindowText(g_hKeyEdit, "");
            update_key_badge(); set_status("API key cleared"); DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CANCEL) {
            SetWindowText(g_hKeyEdit, ""); DestroyWindow(hDlg);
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
    HBRUSH br;
    HFONT oldf;
    char q[128];
    char body[CARD_TEXT_MAX];
    int sel, j;
    VAULT_CARD FAR *cards;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(ANSI_VAR_FONT);
        g_hQuery = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            8, 8, 256, 22, hWnd, (HMENU)ID_QUERY, g_hInst, NULL);
        CreateWindow("BUTTON", "Search", WS_CHILD | WS_VISIBLE,
            268, 7, 56, 24, hWnd, (HMENU)ID_BTN_FIND, g_hInst, NULL);
        CreateWindow("BUTTON", "Ask AI", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            328, 7, 54, 24, hWnd, (HMENU)ID_BTN_ASK, g_hInst, NULL);
        CreateWindow("BUTTON", "Save Card", WS_CHILD | WS_VISIBLE,
            386, 7, 68, 24, hWnd, (HMENU)ID_BTN_SAVE, g_hInst, NULL);
        CreateWindow("BUTTON", "Scan", WS_CHILD | WS_VISIBLE,
            458, 7, 46, 24, hWnd, (HMENU)ID_BTN_SCAN, g_hInst, NULL);
        CreateWindow("BUTTON", "Demo .CRD", WS_CHILD | WS_VISIBLE,
            508, 7, 70, 24, hWnd, (HMENU)ID_BTN_DEMO, g_hInst, NULL);
        CreateWindow("BUTTON", "Key", WS_CHILD | WS_VISIBLE,
            582, 7, 38, 24, hWnd, (HMENU)ID_BTN_KEY, g_hInst, NULL);

        g_hList = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
            8, 40, 250, 260, hWnd, (HMENU)ID_LIST, g_hInst, NULL);
        g_hBody = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL,
            266, 40, 354, 260, hWnd, (HMENU)ID_BODY, g_hInst, NULL);

        SendMessage(g_hQuery, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hList, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SendMessage(g_hBody, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        scan_vault();
        if (g_ncards == 0) {
            create_demo_crd();
        }
        return 0;

    case WM_COMMAND:
        if (LOWORD(wParam) == ID_LIST && HIWORD(wParam) == LBN_SELCHANGE) {
            sel = (int)SendMessage(g_hList, LB_GETCURSEL, 0, 0L);
            if (sel >= 0 && sel < g_ncards) {
                cards = (VAULT_CARD FAR *)GlobalLock(g_hCards);
                if (cards) {
                    for (j = 0; j < CARD_TEXT_MAX - 1 && cards[sel].body[j]; j++) body[j] = cards[sel].body[j];
                    body[j] = 0;
                    SetWindowText(g_hBody, (LPSTR)body);
                    GlobalUnlock(g_hCards);
                }
            }
        } else if (wParam == ID_BTN_SCAN) {
            scan_vault();
        } else if (wParam == ID_BTN_DEMO) {
            create_demo_crd();
        } else if (wParam == ID_BTN_FIND) {
            GetWindowText(g_hQuery, q, sizeof(q));
            trim_crlf(q);
            refresh_listbox(q);
            set_status(q[0] ? "Filtered vault by search query" : "Showing all vault cards");
        } else if (wParam == ID_BTN_ASK) {
            GetWindowText(g_hQuery, q, sizeof(q));
            if (q[0] == 0) lstrcpy(q, "Summarize my Windows 3.1 notes");
            ask_ai_vault(q);
        } else if (wParam == ID_BTN_SAVE) {
            GetWindowText(g_hBody, body, sizeof(body));
            if (body[0] != 0) {
                char ttl[CARD_LINE_MAX];
                if (g_last_question[0]) lstrcpyn(ttl, g_last_question, CARD_LINE_MAX);
                else lstrcpy(ttl, "AI Note");
                ttl[CARD_LINE_MAX - 1] = 0;
                add_vault_card(ttl, body, "BRAIN92.CRD");
                save_mgc_crd(VAULT_CRD);
                refresh_listbox("");
                set_status("Saved card to genuine binary MGC file: " VAULT_CRD);
            }
        } else if (wParam == ID_BTN_KEY) {
            if (!g_hKeyDlg) {
                GetWindowRect(hWnd, &rc);
                g_hKeyDlg = CreateWindow("Brain92KeyDlg", "Set Gemini API Key",
                    WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                    rc.left + 90, rc.top + 80, 336, 122, hWnd, NULL, g_hInst, NULL);
            } else SetFocus(g_hKeyDlg);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        br = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &rc, br); DeleteObject(br);
        oldf = (HFONT)SelectObject(hdc, g_hFontUI);
        SetBkMode(hdc, TRANSPARENT);
        rc.left = 8; rc.top = rc.bottom - 22; rc.right = rc.right - 8; rc.bottom = rc.bottom - 4;
        br = CreateSolidBrush(RGB(208, 208, 216));
        FillRect(hdc, &rc, br); DeleteObject(br);
        draw_bevel(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, 1);
        rc.left += 4;
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawText(hdc, g_status, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(hdc, lstrlen(g_api_key) > 0 ? RGB(0, 128, 0) : RGB(128, 0, 0));
        rc.right -= 4;
        DrawText(hdc, g_key_badge, -1, &rc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldf);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        memset(g_api_key, 0, sizeof(g_api_key));
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hDisp) GlobalFree(g_hDisp);
        if (g_hReq) GlobalFree(g_hReq);
        if (g_hCards) GlobalFree(g_hCards);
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

    g_hRaw   = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
    g_hBody  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
    g_hDisp  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
    g_hReq   = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);
    g_hCards = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)(sizeof(VAULT_CARD) * MAX_CARDS));
    if (!g_hRaw || !g_hBody || !g_hDisp || !g_hReq || !g_hCards) {
        MessageBox(NULL, "Out of memory", "BRAIN92", MB_OK | MB_ICONSTOP);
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
        wc.lpszClassName = "Brain92Wnd";
        if (!RegisterClass(&wc)) return 1;

        wc.style         = 0;
        wc.lpfnWndProc   = KeyDlgProc;
        wc.lpszClassName = "Brain92KeyDlg";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("Brain92Wnd", "BRAIN92 - AI Cardfile (.CRD) & Calendar Vault",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 636, 362,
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
