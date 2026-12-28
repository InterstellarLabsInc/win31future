#include <windows.h>
#include <dde.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * GEMDDE.EXE - Native Win 3.1 DDEML & WM_DDE Server + Hotkey Helper
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Serves Service=GEMINI, Topic=ASK and Topic=STATUS.
 * Dynamically binds DDEML.DLL if present in SYSTEM\ (handling XTYP_CONNECT,
 * XTYP_REQUEST, XTYP_EXECUTE, XTYP_POKE), and simultaneously serves classic
 * Win 3.1 WM_DDE_* messages directly so any DDE client works with zero extra DLLs.
 * Calls generativelanguage.googleapis.com:443 directly over TLS 1.3 (tls92).
 * Global Ctrl+Alt+G hotkey grabs CF_TEXT clipboard and asks Gemini.
 */

#define ID_PROMPT      401
#define ID_ASK         402
#define ID_ASKCLIP     403
#define ID_SETKEY      404
#define ID_COPY        405
#define ID_CLEAR       406
#define ID_OUTPUT      407

#define ID_DLG_EDIT    501
#define ID_DLG_OK      502
#define ID_DLG_CLR     503
#define ID_DLG_CANCEL  504

#define IDT_HOTKEY     1

#define GEM_HOST       "generativelanguage.googleapis.com"
#define GEM_PORT       443
#define GEM_PATH       "/v1beta/models/gemini-3.8-flash:generateContent"
#define GEM_MAX_KEY    160
#define GEM_MAX_PROMPT 512
#define GEM_RAW_CAP    28672UL
#define GEM_BODY_CAP   20480UL
#define GEM_DISP_CAP   20480UL
#define GEM_REQ_CAP    4096UL
#define GEM_LOG_MAX    8192UL

/* DDEML dynamic-binding types matching win31/dev/inc/ddeml.h */
typedef DWORD DDE_HCONV;
typedef DWORD DDE_HSZ;
typedef DWORD DDE_HDDEDATA;
typedef DDE_HDDEDATA (FAR PASCAL *DDE_CBPROC)(UINT, UINT, DDE_HCONV, DDE_HSZ, DDE_HSZ, DDE_HDDEDATA, DWORD, DWORD);

typedef UINT (FAR PASCAL *PFN_DdeInitialize)(LPDWORD, DDE_CBPROC, DWORD, DWORD);
typedef BOOL (FAR PASCAL *PFN_DdeUninitialize)(DWORD);
typedef DDE_HSZ (FAR PASCAL *PFN_DdeCreateStringHandle)(DWORD, LPCSTR, int);
typedef BOOL (FAR PASCAL *PFN_DdeFreeStringHandle)(DWORD, DDE_HSZ);
typedef DDE_HDDEDATA (FAR PASCAL *PFN_DdeNameService)(DWORD, DDE_HSZ, DDE_HSZ, UINT);
typedef int (FAR PASCAL *PFN_DdeCmpStringHandles)(DDE_HSZ, DDE_HSZ);
typedef DWORD (FAR PASCAL *PFN_DdeQueryString)(DWORD, DDE_HSZ, LPSTR, DWORD, int);
typedef DDE_HDDEDATA (FAR PASCAL *PFN_DdeCreateDataHandle)(DWORD, LPBYTE, DWORD, DWORD, DDE_HSZ, UINT, UINT);
typedef DWORD (FAR PASCAL *PFN_DdeGetData)(DDE_HDDEDATA, LPBYTE, DWORD, DWORD);

#define DDEML_CP_WINANSI          1004
#define DDEML_APPCLASS_STANDARD   0x00000000L
#define DDEML_DNS_REGISTER        0x0001
#define DDEML_DNS_UNREGISTER      0x0002
#define DDEML_DDE_FACK            0x8000
#define DDEML_DDE_FNOTPROCESSED   0x0000
#define DDEML_XTYP_EXECUTE        (0x0050 | 0x4000)
#define DDEML_XTYP_CONNECT        (0x0060 | 0x1000 | 0x0002)
#define DDEML_XTYP_CONNECT_CONF   (0x0070 | 0x8000 | 0x0002)
#define DDEML_XTYP_POKE           (0x0090 | 0x4000)
#define DDEML_XTYP_REQUEST        (0x00B0 | 0x2000)
#define DDEML_XTYP_DISCONNECT     (0x00C0 | 0x8000 | 0x0002)
#define DDEML_FILTER_SKIPSELF     0x00000002L

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hPrompt;
static HWND      g_hOut;
static HWND      g_hKeyDlg;
static HWND      g_hKeyEdit;
static HFONT     g_hFontUI;
static HFONT     g_hFontFixed;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;
static HGLOBAL   g_hReply;

/* Dynamic DDEML state */
static HMODULE   g_hDdeml;
static DWORD     g_idInst;
static DDE_HSZ   g_hszSvc;
static DDE_HSZ   g_hszTopicAsk;
static DDE_HSZ   g_hszTopicStatus;
static DDE_HSZ   g_hszItemResult;
static DDE_CBPROC g_lpfnDdeCb;
static int       g_ddeml_active;

static PFN_DdeInitialize        g_pDdeInitialize;
static PFN_DdeUninitialize      g_pDdeUninitialize;
static PFN_DdeCreateStringHandle g_pDdeCreateStringHandle;
static PFN_DdeFreeStringHandle  g_pDdeFreeStringHandle;
static PFN_DdeNameService       g_pDdeNameService;
static PFN_DdeCmpStringHandles  g_pDdeCmpStringHandles;
static PFN_DdeQueryString       g_pDdeQueryString;
static PFN_DdeCreateDataHandle  g_pDdeCreateDataHandle;
static PFN_DdeGetData           g_pDdeGetData;

/* Raw WM_DDE_* atoms */
static ATOM      g_atomSvc;
static ATOM      g_atomAsk;
static ATOM      g_atomStatus;
static ATOM      g_atomResult;
static HWND      g_hDdeClient;
static ATOM      g_clientTopic;

/* App state */
static char      g_api_key[GEM_MAX_KEY];
static char      g_prompt_buf[GEM_MAX_PROMPT];
static char      g_near_chunk[1024];
static char      g_status[144];
static char      g_key_badge[40];
static char      g_dde_badge[32];
static char      g_last_item[128];

static int       g_busy = 0;
static int       g_tls_used = 0;
static int       g_last_http = 0;
static int       g_hotkey_down = 0;
static unsigned long g_cnt_conn = 0;
static unsigned long g_cnt_req = 0;
static unsigned long g_cnt_exec = 0;
static unsigned long g_cnt_poke = 0;
static unsigned long g_cnt_clip = 0;

static char to_lower_ch(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int far_ieq_n(const char FAR *a, const char *b, unsigned int n) {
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

static unsigned long far_strlen(const char FAR *s) {
    unsigned long n;
    n = 0;
    while (s[n] != 0) {
        n++;
    }
    return n;
}

static void far_copy_from_near(char FAR *dst, const char *src, unsigned long len) {
    unsigned long i;
    for (i = 0; i < len; i++) {
        dst[i] = src[i];
    }
}

static void far_append_cstr(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s) {
    unsigned long i;
    i = 0;
    while (s[i] != 0 && *pos + 1 < cap) {
        dst[*pos] = s[i];
        (*pos)++;
        i++;
    }
    if (*pos < cap) {
        dst[*pos] = 0;
    }
}

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char ch) {
    if (*pos + 1 < cap) {
        dst[*pos] = ch;
        (*pos)++;
        dst[*pos] = 0;
    }
}

static void far_append_ulong(char FAR *dst, unsigned long *pos, unsigned long cap, unsigned long val) {
    char tmp[16];
    int n;
    int i;
    if (val == 0) {
        far_append_ch(dst, pos, cap, '0');
        return;
    }
    n = 0;
    while (val > 0 && n < 15) {
        tmp[n++] = (char)('0' + (val % 10));
        val /= 10;
    }
    for (i = n - 1; i >= 0; i--) {
        far_append_ch(dst, pos, cap, tmp[i]);
    }
}

static void trim_crlf_near(char *raw) {
    int len;
    len = lstrlen(raw);
    while (len > 0 && (raw[len - 1] == '\r' || raw[len - 1] == '\n' ||
           raw[len - 1] == ' ' || raw[len - 1] == '\t')) {
        raw[--len] = 0;
    }
}

static void update_badges(void) {
    int klen;
    klen = lstrlen(g_api_key);
    if (klen > 0) {
        wsprintf(g_key_badge, "Key: SET (len=%d)", klen);
    } else {
        lstrcpy(g_key_badge, "Key: MISSING");
    }
    if (g_ddeml_active) {
        lstrcpy(g_dde_badge, "DDE: DDEML+WM_DDE");
    } else {
        lstrcpy(g_dde_badge, "DDE: WM_DDE Native");
    }
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, FALSE);
        UpdateWindow(g_hWnd);
    }
}

static void scrub_key_in_far(char FAR *buf, unsigned long cap) {
    unsigned int klen;
    unsigned long i;
    unsigned long j;
    unsigned long slen;
    int match;

    klen = (unsigned int)lstrlen(g_api_key);
    if (klen < 4) {
        return;
    }
    slen = far_strlen(buf);
    if (slen > cap) {
        slen = cap;
    }
    if (slen < (unsigned long)klen) {
        return;
    }
    for (i = 0; i + klen <= slen; i++) {
        match = 1;
        for (j = 0; j < klen; j++) {
            if (buf[i + j] != g_api_key[j]) {
                match = 0;
                break;
            }
        }
        if (match) {
            for (j = 0; j < klen; j++) {
                buf[i + j] = '*';
            }
            i += (unsigned long)klen - 1;
        }
    }
}

static void load_key_from_dos_env(void) {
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
        update_badges();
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
            while (*p != 0 && vlen < GEM_MAX_KEY - 1) {
                g_api_key[vlen++] = *p++;
            }
            g_api_key[vlen] = 0;
            trim_crlf_near(g_api_key);
            break;
        }
        while (*p != 0) {
            p++;
        }
        p++;
    }
    update_badges();
}

static int gem_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
    NET92_TCP *tcp;
    unsigned int sent;
    int r;

    tcp = (NET92_TCP *)io;
    sent = 0;
    while (sent < len) {
        r = net92_tcp_send(tcp, buf + sent, len - sent);
        if (r < 0) {
            return r;
        }
        if (r == 0) {
            break;
        }
        sent += (unsigned int)r;
    }
    return (int)sent;
}

static int gem_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void json_append_escaped(char FAR *dst, unsigned long *pos, unsigned long cap, const char *src) {
    static const char hex[] = "0123456789abcdef";
    unsigned char ch;
    int i;

    for (i = 0; src[i] != 0; i++) {
        ch = (unsigned char)src[i];
        if (ch == '"') {
            far_append_cstr(dst, pos, cap, "\\\"");
        } else if (ch == '\\') {
            far_append_cstr(dst, pos, cap, "\\\\");
        } else if (ch == '\b') {
            far_append_cstr(dst, pos, cap, "\\b");
        } else if (ch == '\f') {
            far_append_cstr(dst, pos, cap, "\\f");
        } else if (ch == '\n') {
            far_append_cstr(dst, pos, cap, "\\n");
        } else if (ch == '\r') {
            far_append_cstr(dst, pos, cap, "\\r");
        } else if (ch == '\t') {
            far_append_cstr(dst, pos, cap, "\\t");
        } else if (ch < 0x20) {
            far_append_cstr(dst, pos, cap, "\\u00");
            far_append_ch(dst, pos, cap, hex[(ch >> 4) & 0x0F]);
            far_append_ch(dst, pos, cap, hex[ch & 0x0F]);
        } else {
            far_append_ch(dst, pos, cap, (char)ch);
        }
    }
}

static void append_unicode_cp(char FAR *out, unsigned long *opos, unsigned long cap, unsigned long cp) {
    if (cp == '\n') {
        far_append_cstr(out, opos, cap, "\r\n");
    } else if (cp == '\r') {
        /* ignore bare CR */
    } else if (cp == '\t') {
        far_append_ch(out, opos, cap, '\t');
    } else if (cp == 0x00A0UL) {
        far_append_ch(out, opos, cap, ' ');
    } else if ((cp >= 0x20UL && cp <= 0x7EUL) || (cp >= 0x00A1UL && cp <= 0x00FFUL)) {
        far_append_ch(out, opos, cap, (char)cp);
    } else if (cp == 0x2013UL || cp == 0x2014UL) {
        far_append_ch(out, opos, cap, '-');
    } else if (cp == 0x2018UL || cp == 0x2019UL) {
        far_append_ch(out, opos, cap, '\'');
    } else if (cp == 0x201CUL || cp == 0x201DUL) {
        far_append_ch(out, opos, cap, '"');
    } else if (cp == 0x2026UL) {
        far_append_cstr(out, opos, cap, "...");
    } else {
        far_append_ch(out, opos, cap, '?');
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static unsigned long parse_hex4(const char FAR *p) {
    unsigned long v;
    int d;
    int i;
    v = 0;
    for (i = 0; i < 4; i++) {
        d = hex_val(p[i]);
        if (d < 0) return 0xFFFFFFFFUL;
        v = (v << 4) | (unsigned long)d;
    }
    return v;
}

static void decode_json_string(const char FAR *json, unsigned long jlen, unsigned long pos,
                               char FAR *out, unsigned long out_cap) {
    unsigned long opos;
    unsigned long cp;
    unsigned long cp2;
    unsigned char b0;
    unsigned char b1;
    unsigned char b2;
    char esc;

    opos = 0;
    out[0] = 0;
    while (pos < jlen) {
        b0 = (unsigned char)json[pos];
        if (b0 == '"') break;
        if (b0 == '\\' && pos + 1 < jlen) {
            pos++;
            esc = json[pos++];
            if (esc == '"') far_append_ch(out, &opos, out_cap, '"');
            else if (esc == '\\') far_append_ch(out, &opos, out_cap, '\\');
            else if (esc == '/') far_append_ch(out, &opos, out_cap, '/');
            else if (esc == 'n') far_append_cstr(out, &opos, out_cap, "\r\n");
            else if (esc == 'r' || esc == 'b') { }
            else if (esc == 't') far_append_ch(out, &opos, out_cap, ' ');
            else if (esc == 'u' && pos + 4 <= jlen) {
                cp = parse_hex4(json + pos);
                if (cp != 0xFFFFFFFFUL) {
                    pos += 4;
                    if (cp >= 0xD800UL && cp <= 0xDBFFUL && pos + 6 <= jlen &&
                        json[pos] == '\\' && json[pos + 1] == 'u') {
                        cp2 = parse_hex4(json + pos + 2);
                        if (cp2 >= 0xDC00UL && cp2 <= 0xDFFFUL) {
                            pos += 6;
                            cp = 0x003FUL;
                        }
                    }
                    append_unicode_cp(out, &opos, out_cap, cp);
                } else {
                    far_append_ch(out, &opos, out_cap, '?');
                }
            } else {
                far_append_ch(out, &opos, out_cap, esc);
            }
        } else if (b0 < 0x80) {
            pos++;
            if (b0 == '\n') far_append_cstr(out, &opos, out_cap, "\r\n");
            else if (b0 != '\r') far_append_ch(out, &opos, out_cap, (char)b0);
        } else if ((b0 & 0xE0) == 0xC0 && pos + 1 < jlen) {
            b1 = (unsigned char)json[pos + 1];
            cp = ((unsigned long)(b0 & 0x1F) << 6) | (unsigned long)(b1 & 0x3F);
            pos += 2;
            append_unicode_cp(out, &opos, out_cap, cp);
        } else if ((b0 & 0xF0) == 0xE0 && pos + 2 < jlen) {
            b1 = (unsigned char)json[pos + 1];
            b2 = (unsigned char)json[pos + 2];
            cp = ((unsigned long)(b0 & 0x0F) << 12) |
                 ((unsigned long)(b1 & 0x3F) << 6) |
                 (unsigned long)(b2 & 0x3F);
            pos += 3;
            append_unicode_cp(out, &opos, out_cap, cp);
        } else if ((b0 & 0xF8) == 0xF0 && pos + 3 < jlen) {
            pos += 4;
            far_append_ch(out, &opos, out_cap, '?');
        } else {
            pos++;
            far_append_ch(out, &opos, out_cap, '?');
        }
    }
    out[opos] = 0;
}

static void skip_json_ws(const char FAR *json, unsigned long jlen, unsigned long *p) {
    char c;
    while (*p < jlen) {
        c = json[*p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') (*p)++;
        else break;
    }
}

static int json_find_str(const char FAR *json, unsigned long jlen,
                         const char *scope_key, const char *target_key,
                         char FAR *out, unsigned long out_cap) {
    unsigned long p;
    unsigned long key_start;
    unsigned long key_len;
    unsigned int slen;
    unsigned int tlen;
    int depth;
    int scope_depth;
    int in_scope;
    char c;

    slen = scope_key ? (unsigned int)lstrlen(scope_key) : 0;
    tlen = (unsigned int)lstrlen(target_key);
    depth = 0;
    scope_depth = -1;
    in_scope = scope_key ? 0 : 1;
    p = 0;

    while (p < jlen) {
        c = json[p];
        if (c == '{' || c == '[') {
            depth++;
            p++;
        } else if (c == '}' || c == ']') {
            if (scope_key && in_scope && depth <= scope_depth) {
                in_scope = 0;
                scope_depth = -1;
            }
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++;
            key_start = p;
            while (p < jlen) {
                if (json[p] == '\\' && p + 1 < jlen) p += 2;
                else if (json[p] == '"') break;
                else p++;
            }
            key_len = p - key_start;
            if (p < jlen) p++;
            skip_json_ws(json, jlen, &p);
            if (p < jlen && json[p] == ':') {
                p++;
                skip_json_ws(json, jlen, &p);
                if (scope_key && !in_scope && key_len == (unsigned long)slen &&
                    far_ieq_n(json + key_start, scope_key, slen)) {
                    in_scope = 1;
                    scope_depth = depth;
                    continue;
                }
                if (in_scope && key_len == (unsigned long)tlen &&
                    far_ieq_n(json + key_start, target_key, tlen) &&
                    p < jlen && json[p] == '"') {
                    decode_json_string(json, jlen, p + 1, out, out_cap);
                    return 1;
                }
            }
        } else {
            p++;
        }
    }
    return 0;
}

static unsigned long find_hdr_end(const char FAR *raw, unsigned long len, unsigned long *hdr_skip) {
    unsigned long i;
    for (i = 0; i + 3 < len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            *hdr_skip = 4;
            return i;
        }
    }
    for (i = 0; i + 1 < len; i++) {
        if (raw[i] == '\n' && raw[i + 1] == '\n') {
            *hdr_skip = 2;
            return i;
        }
    }
    *hdr_skip = 0;
    return len;
}

static int parse_http_status(const char FAR *raw, unsigned long hdr_end) {
    unsigned long i;
    int code;
    i = 0;
    while (i < hdr_end && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') i++;
    while (i < hdr_end && raw[i] == ' ') i++;
    code = 0;
    while (i < hdr_end && raw[i] >= '0' && raw[i] <= '9') {
        code = code * 10 + (raw[i] - '0');
        i++;
    }
    return code;
}

static int header_is_chunked(const char FAR *raw, unsigned long hdr_end) {
    unsigned long i;
    unsigned long ls;
    unsigned long v;
    ls = 0;
    while (ls < hdr_end) {
        if (ls + 18 <= hdr_end && far_ieq_n(raw + ls, "transfer-encoding:", 18)) {
            v = ls + 18;
            while (v < hdr_end && raw[v] != '\r' && raw[v] != '\n') {
                if (v + 7 <= hdr_end && far_ieq_n(raw + v, "chunked", 7)) return 1;
                v++;
            }
        }
        i = ls;
        while (i < hdr_end && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static unsigned long header_content_length(const char FAR *raw, unsigned long hdr_end, int *found) {
    unsigned long i;
    unsigned long ls;
    unsigned long v;
    unsigned long cl;
    *found = 0;
    ls = 0;
    while (ls < hdr_end) {
        if (ls + 15 <= hdr_end && far_ieq_n(raw + ls, "content-length:", 15)) {
            v = ls + 15;
            while (v < hdr_end && (raw[v] == ' ' || raw[v] == '\t')) v++;
            cl = 0;
            while (v < hdr_end && raw[v] >= '0' && raw[v] <= '9') {
                cl = cl * 10 + (unsigned long)(raw[v] - '0');
                v++;
            }
            *found = 1;
            return cl;
        }
        i = ls;
        while (i < hdr_end && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static int chunked_is_complete(const char FAR *src, unsigned long len) {
    unsigned long p;
    unsigned long csz;
    int d;
    p = 0;
    while (p < len) {
        csz = 0;
        d = hex_val(src[p]);
        if (d < 0) return 0;
        while (p < len) {
            d = hex_val(src[p]);
            if (d < 0) break;
            csz = (csz << 4) | (unsigned long)d;
            p++;
        }
        while (p < len && src[p] != '\n') p++;
        if (p >= len) return 0;
        p++;
        if (csz == 0) return 1;
        if (p + csz + 2 > len) return 0;
        p += csz;
        if (p < len && src[p] == '\r') p++;
        if (p < len && src[p] == '\n') p++;
    }
    return 0;
}

static unsigned long decode_chunked(const char FAR *src, unsigned long slen,
                                    char FAR *dst, unsigned long dcap) {
    unsigned long p;
    unsigned long out;
    unsigned long csz;
    unsigned long i;
    int d;
    p = 0;
    out = 0;
    while (p < slen) {
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) p++;
        if (p >= slen) break;
        csz = 0;
        d = hex_val(src[p]);
        if (d < 0) break;
        while (p < slen) {
            d = hex_val(src[p]);
            if (d < 0) break;
            csz = (csz << 4) | (unsigned long)d;
            p++;
        }
        while (p < slen && src[p] != '\n') p++;
        if (p < slen && src[p] == '\n') p++;
        if (csz == 0) break;
        for (i = 0; i < csz && p < slen; i++, p++) {
            if (out + 1 < dcap) dst[out++] = src[p];
        }
        if (p < slen && src[p] == '\r') p++;
        if (p < slen && src[p] == '\n') p++;
    }
    dst[out] = 0;
    return out;
}

static void store_reply_far(const char FAR *src) {
    char FAR *lpRep;
    unsigned long i;
    lpRep = (char FAR *)GlobalLock(g_hReply);
    if (!lpRep) return;
    i = 0;
    while (src[i] != 0 && i + 1 < GEM_DISP_CAP) {
        lpRep[i] = src[i];
        i++;
    }
    lpRep[i] = 0;
    scrub_key_in_far(lpRep, GEM_DISP_CAP);
    GlobalUnlock(g_hReply);
}

static void build_status_string(char *out, int cap) {
    wsprintf(out, "READY|SVC=GEMINI|TOPICS=ASK,STATUS|MODE=%s|KEY=%s|TLS=%s|HTTP=%d|REQS=%lu|EXEC=%lu|POKE=%lu",
             (LPSTR)(g_ddeml_active ? "DDEML" : "WM_DDE"),
             (LPSTR)(lstrlen(g_api_key) > 0 ? "SET" : "MISSING"),
             (LPSTR)(g_tls_used ? "1.3" : "IDLE"),
             g_last_http,
             g_cnt_req,
             g_cnt_exec,
             g_cnt_poke);
    out[cap - 1] = 0;
}

/* Strip DDE execute framing such as [ASK("hello")] -> hello */
static void parse_execute_prompt(const char *raw, char *out, int cap) {
    const char *p;
    int len;
    int n;

    p = raw;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p == '[') p++;
    if (lstrlen(p) > 4 &&
        to_lower_ch(p[0]) == 'a' && to_lower_ch(p[1]) == 's' &&
        to_lower_ch(p[2]) == 'k' && p[3] == '(') {
        p += 4;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '"') p++;
    }
    n = 0;
    while (*p != 0 && n < cap - 1) {
        out[n++] = *p++;
    }
    out[n] = 0;
    trim_crlf_near(out);
    len = lstrlen(out);
    if (len > 0 && out[len - 1] == ']') {
        out[--len] = 0;
        trim_crlf_near(out);
    }
    if (len > 0 && out[len - 1] == ')') {
        out[--len] = 0;
        trim_crlf_near(out);
    }
    if (len > 0 && out[len - 1] == '"') {
        out[--len] = 0;
    }
}

static void append_log_far(const char *tag, const char FAR *text) {
    char FAR *lpDisp;
    unsigned long pos;
    unsigned long i;
    char hdr[64];

    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpDisp) return;
    pos = far_strlen(lpDisp);
    if (pos > GEM_DISP_CAP - 1024UL) {
        lpDisp[0] = 0;
        pos = 0;
    }
    wsprintf(hdr, "[%s]\r\n", (LPSTR)tag);
    far_append_cstr(lpDisp, &pos, GEM_DISP_CAP, hdr);
    if (text) {
        for (i = 0; text[i] != 0 && pos + 3 < GEM_DISP_CAP; i++) {
            lpDisp[pos++] = text[i];
        }
        lpDisp[pos] = 0;
    }
    far_append_cstr(lpDisp, &pos, GEM_DISP_CAP, "\r\n\r\n");
    scrub_key_in_far(lpDisp, GEM_DISP_CAP);
    if (g_hOut) {
        SetWindowText(g_hOut, (LPCSTR)lpDisp);
        SendMessage(g_hOut, EM_LINESCROLL, 0, 1000);
    }
    GlobalUnlock(g_hDisp);
}

static void do_gemini_ask(const char *source_tag, const char *prompt_text) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char FAR *lpReq;
    char FAR *lpRaw;
    char FAR *lpBody;
    char FAR *lpOut;
    unsigned long req_pos;
    unsigned long body_pos;
    unsigned long body_len;
    unsigned long hdr_end;
    unsigned long hdr_skip;
    unsigned long total;
    unsigned long sent;
    unsigned long clen;
    unsigned long i;
    unsigned int to_send;
    int got_hdr;
    int is_chunked;
    int has_cl;
    int r;
    int st;
    int ok_text;
    char msg_buf[160];

    if (g_busy) {
        set_status("Busy: TLS request already in flight");
        return;
    }
    if (!prompt_text || lstrlen(prompt_text) == 0) {
        set_status("Empty prompt ignored");
        return;
    }

    g_busy = 1;
    g_tls_used = 0;
    g_last_http = 0;
    tls = NULL;
    tcp.open = 0;

    wsprintf(msg_buf, "%s -> DNS resolving " GEM_HOST "...", (LPSTR)source_tag);
    set_status(msg_buf);
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));

    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        g_busy = 0;
        wsprintf(msg_buf, "DNS failed: %s", (LPSTR)net92_last_err());
        set_status(msg_buf);
        store_reply_far((const char FAR *)msg_buf);
        append_log_far(source_tag, (const char FAR *)msg_buf);
        return;
    }

    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        g_busy = 0;
        wsprintf(msg_buf, "TCP connect failed: %s", (LPSTR)net92_last_err());
        set_status(msg_buf);
        store_reply_far((const char FAR *)msg_buf);
        append_log_far(source_tag, (const char FAR *)msg_buf);
        return;
    }

    set_status("TLS 1.3 handshake with generativelanguage.googleapis.com ...");
    r = tls92_connect(&tls, gem_tls_send_cb, gem_tls_recv_cb, &tcp, GEM_HOST);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        g_busy = 0;
        wsprintf(msg_buf, "TLS 1.3 failed: %s", (LPSTR)tls92_last_err(tls));
        if (tls) tls92_close(tls);
        set_status(msg_buf);
        store_reply_far((const char FAR *)msg_buf);
        append_log_far(source_tag, (const char FAR *)msg_buf);
        return;
    }
    g_tls_used = 1;

    lpReq = (char FAR *)GlobalLock(g_hReq);
    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    lpBody = (char FAR *)GlobalLock(g_hBody);
    lpOut = (char FAR *)GlobalLock(g_hReply);
    if (!lpReq || !lpRaw || !lpBody || !lpOut) {
        if (lpReq) GlobalUnlock(g_hReq);
        if (lpRaw) GlobalUnlock(g_hRaw);
        if (lpBody) GlobalUnlock(g_hBody);
        if (lpOut) GlobalUnlock(g_hReply);
        tls92_close(tls);
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        g_busy = 0;
        set_status("Out of global memory");
        return;
    }

    body_pos = 0;
    lpBody[0] = 0;
    far_append_cstr(lpBody, &body_pos, GEM_BODY_CAP, "{\"contents\":[{\"parts\":[{\"text\":\"");
    json_append_escaped(lpBody, &body_pos, GEM_BODY_CAP, prompt_text);
    far_append_cstr(lpBody, &body_pos, GEM_BODY_CAP, "\"}]}]}");

    req_pos = 0;
    lpReq[0] = 0;
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "POST " GEM_PATH " HTTP/1.1\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Host: " GEM_HOST "\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Content-Type: application/json\r\n");
    if (lstrlen(g_api_key) > 0) {
        far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "x-goog-api-key: ");
        far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, g_api_key);
        far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "\r\n");
    }
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Content-Length: ");
    far_append_ulong(lpReq, &req_pos, GEM_REQ_CAP, body_pos);
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "\r\nAccept-Encoding: identity\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "User-Agent: GemDDE/1.0 (Win31)\r\nConnection: close\r\n\r\n");

    sent = 0;
    r = 0;
    while (sent < req_pos) {
        to_send = (unsigned int)((req_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (req_pos - sent));
        for (i = 0; i < to_send; i++) g_near_chunk[i] = lpReq[sent + i];
        r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
        if (r < 0) break;
        sent += to_send;
    }
    if (r >= 0) {
        sent = 0;
        while (sent < body_pos) {
            to_send = (unsigned int)((body_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (body_pos - sent));
            for (i = 0; i < to_send; i++) g_near_chunk[i] = lpBody[sent + i];
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) break;
            sent += to_send;
        }
    }
    /* Wipe request header holding key immediately */
    for (i = 0; i < req_pos; i++) lpReq[i] = 0;

    total = 0;
    lpRaw[0] = 0;
    got_hdr = 0;
    is_chunked = 0;
    has_cl = 0;
    clen = 0;
    hdr_end = 0;
    hdr_skip = 0;
    if (r >= 0) {
        while (total + 1 < GEM_RAW_CAP) {
            to_send = (unsigned int)((GEM_RAW_CAP - 1 - total > sizeof(g_near_chunk)) ?
                                     sizeof(g_near_chunk) : (GEM_RAW_CAP - 1 - total));
            r = tls92_recv(tls, (unsigned char *)g_near_chunk, to_send, got_hdr ? 8000 : 18000);
            if (r > 0) {
                far_copy_from_near(lpRaw + total, g_near_chunk, (unsigned long)r);
                total += (unsigned long)r;
                lpRaw[total] = 0;
                if (!got_hdr) {
                    hdr_end = find_hdr_end(lpRaw, total, &hdr_skip);
                    if (hdr_skip > 0) {
                        got_hdr = 1;
                        is_chunked = header_is_chunked(lpRaw, hdr_end);
                        clen = header_content_length(lpRaw, hdr_end, &has_cl);
                    }
                }
                if (got_hdr) {
                    body_len = total - (hdr_end + hdr_skip);
                    if (has_cl && body_len >= clen) break;
                    if (is_chunked && chunked_is_complete(lpRaw + hdr_end + hdr_skip, body_len)) break;
                }
            } else {
                break;
            }
        }
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    g_busy = 0;

    if (total == 0) {
        wsprintf(msg_buf, "TLS recv empty (err=%d)", r);
        far_copy_from_near(lpOut, msg_buf, (unsigned long)lstrlen(msg_buf) + 1);
        GlobalUnlock(g_hReq);
        GlobalUnlock(g_hRaw);
        GlobalUnlock(g_hBody);
        GlobalUnlock(g_hReply);
        set_status(msg_buf);
        append_log_far(source_tag, (const char FAR *)msg_buf);
        return;
    }

    hdr_end = find_hdr_end(lpRaw, total, &hdr_skip);
    st = parse_http_status(lpRaw, hdr_end);
    g_last_http = st;
    if (hdr_skip > 0) {
        body_len = total - (hdr_end + hdr_skip);
        if (header_is_chunked(lpRaw, hdr_end)) {
            body_len = decode_chunked(lpRaw + hdr_end + hdr_skip, body_len, lpBody, GEM_BODY_CAP);
        } else {
            if (body_len >= GEM_BODY_CAP) body_len = GEM_BODY_CAP - 1;
            for (i = 0; i < body_len; i++) lpBody[i] = lpRaw[hdr_end + hdr_skip + i];
            lpBody[body_len] = 0;
        }
    } else {
        body_len = (total < GEM_BODY_CAP) ? total : (GEM_BODY_CAP - 1);
        for (i = 0; i < body_len; i++) lpBody[i] = lpRaw[i];
        lpBody[body_len] = 0;
    }

    lpOut[0] = 0;
    if (st == 200) {
        ok_text = json_find_str(lpBody, body_len, "candidates", "text", lpOut, GEM_DISP_CAP);
        if (!ok_text) ok_text = json_find_str(lpBody, body_len, NULL, "text", lpOut, GEM_DISP_CAP);
        if (!ok_text) {
            for (i = 0; i < body_len && i + 1 < GEM_DISP_CAP; i++) lpOut[i] = lpBody[i];
            lpOut[i] = 0;
        }
    } else {
        ok_text = json_find_str(lpBody, body_len, "error", "message", lpOut, GEM_DISP_CAP);
        if (!ok_text) {
            wsprintf(msg_buf, "Gemini HTTP %d error", st);
            far_copy_from_near(lpOut, msg_buf, (unsigned long)lstrlen(msg_buf) + 1);
        }
    }

    scrub_key_in_far(lpOut, GEM_DISP_CAP);
    append_log_far(source_tag, lpOut);
    wsprintf(msg_buf, "%s OK | HTTP %d | TLS 1.3 direct | %luB", (LPSTR)source_tag, st, total);
    set_status(msg_buf);

    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    GlobalUnlock(g_hBody);
    GlobalUnlock(g_hReply);
}

static void ask_from_clipboard(const char *tag) {
    HGLOBAL hg;
    LPSTR lp;
    int len;

    g_cnt_clip++;
    g_prompt_buf[0] = 0;
    if (OpenClipboard(g_hWnd)) {
        hg = GetClipboardData(CF_TEXT);
        if (hg) {
            lp = (LPSTR)GlobalLock(hg);
            if (lp) {
                len = lstrlen(lp);
                if (len >= GEM_MAX_PROMPT) len = GEM_MAX_PROMPT - 1;
                lstrcpyn(g_prompt_buf, lp, len + 1);
                g_prompt_buf[len] = 0;
                GlobalUnlock(hg);
            }
        }
        CloseClipboard();
    }
    trim_crlf_near(g_prompt_buf);
    if (g_prompt_buf[0] == 0) {
        set_status("Clipboard empty (CF_TEXT)");
        return;
    }
    if (g_hPrompt) {
        SetWindowText(g_hPrompt, g_prompt_buf);
    }
    do_gemini_ask(tag, g_prompt_buf);
}

/* DDEML callback: handles XTYP_CONNECT, XTYP_REQUEST, XTYP_EXECUTE, XTYP_POKE */
DDE_HDDEDATA FAR PASCAL _export DdeCallback(
    UINT uType, UINT uFmt, DDE_HCONV hConv, DDE_HSZ hsz1, DDE_HSZ hsz2,
    DDE_HDDEDATA hData, DWORD dwData1, DWORD dwData2)
{
    char topic[64];
    char item[192];
    char stbuf[256];
    char execbuf[GEM_MAX_PROMPT];
    char FAR *lpRep;
    DWORD dlen;
    DDE_HDDEDATA hRet;
    (void)hConv;
    (void)dwData1;
    (void)dwData2;

    if (!g_ddeml_active) {
        return (DDE_HDDEDATA)0;
    }

    switch (uType) {
    case DDEML_XTYP_CONNECT:
        if (g_pDdeCmpStringHandles(hsz2, g_hszSvc) == 0 &&
            (g_pDdeCmpStringHandles(hsz1, g_hszTopicAsk) == 0 ||
             g_pDdeCmpStringHandles(hsz1, g_hszTopicStatus) == 0)) {
            g_cnt_conn++;
            return (DDE_HDDEDATA)1;
        }
        return (DDE_HDDEDATA)0;

    case DDEML_XTYP_CONNECT_CONF:
        set_status("DDEML client connected to GEMINI");
        return (DDE_HDDEDATA)0;

    case DDEML_XTYP_DISCONNECT:
        set_status("DDEML client disconnected");
        return (DDE_HDDEDATA)0;

    case DDEML_XTYP_REQUEST:
        if (uFmt != CF_TEXT) {
            return (DDE_HDDEDATA)0;
        }
        g_cnt_req++;
        topic[0] = 0;
        item[0] = 0;
        g_pDdeQueryString(g_idInst, hsz1, topic, sizeof(topic), DDEML_CP_WINANSI);
        g_pDdeQueryString(g_idInst, hsz2, item, sizeof(item), DDEML_CP_WINANSI);
        lstrcpyn(g_last_item, item, sizeof(g_last_item));
        if (lstrcmpi(topic, "STATUS") == 0) {
            build_status_string(stbuf, sizeof(stbuf));
            return g_pDdeCreateDataHandle(g_idInst, (LPBYTE)stbuf,
                (DWORD)(lstrlen(stbuf) + 1), 0L, hsz2, CF_TEXT, 0);
        }
        if (lstrcmpi(topic, "ASK") == 0) {
            if (item[0] != 0 && lstrcmpi(item, "RESULT") != 0 && lstrcmpi(item, "LAST") != 0) {
                do_gemini_ask("DDEML REQ", item);
            }
            lpRep = (char FAR *)GlobalLock(g_hReply);
            if (!lpRep) return (DDE_HDDEDATA)0;
            dlen = far_strlen(lpRep) + 1UL;
            hRet = g_pDdeCreateDataHandle(g_idInst, (LPBYTE)lpRep, dlen, 0L, hsz2, CF_TEXT, 0);
            GlobalUnlock(g_hReply);
            return hRet;
        }
        return (DDE_HDDEDATA)0;

    case DDEML_XTYP_EXECUTE:
        g_cnt_exec++;
        stbuf[0] = 0;
        dlen = g_pDdeGetData(hData, (LPBYTE)execbuf, sizeof(execbuf) - 1, 0L);
        if (dlen >= sizeof(execbuf)) dlen = sizeof(execbuf) - 1;
        execbuf[(unsigned int)dlen] = 0;
        parse_execute_prompt(execbuf, g_prompt_buf, sizeof(g_prompt_buf));
        if (g_hPrompt) SetWindowText(g_hPrompt, g_prompt_buf);
        do_gemini_ask("DDEML EXEC", g_prompt_buf);
        return (DDE_HDDEDATA)DDEML_DDE_FACK;

    case DDEML_XTYP_POKE:
        if (uFmt != CF_TEXT) {
            return (DDE_HDDEDATA)DDEML_DDE_FNOTPROCESSED;
        }
        g_cnt_poke++;
        dlen = g_pDdeGetData(hData, (LPBYTE)execbuf, sizeof(execbuf) - 1, 0L);
        if (dlen >= sizeof(execbuf)) dlen = sizeof(execbuf) - 1;
        execbuf[(unsigned int)dlen] = 0;
        trim_crlf_near(execbuf);
        lstrcpyn(g_prompt_buf, execbuf, sizeof(g_prompt_buf));
        if (g_hPrompt) SetWindowText(g_hPrompt, g_prompt_buf);
        append_log_far("DDEML POKE", (const char FAR *)g_prompt_buf);
        set_status("DDEML POKE received; querying Gemini...");
        do_gemini_ask("DDEML POKE", g_prompt_buf);
        return (DDE_HDDEDATA)DDEML_DDE_FACK;
    }
    return (DDE_HDDEDATA)0;
}

static void init_ddeml_server(void) {
    UINT rc;
    g_hDdeml = LoadLibrary("DDEML.DLL");
    if ((UINT)g_hDdeml < 32) {
        g_hDdeml = NULL;
        g_ddeml_active = 0;
        update_badges();
        return;
    }
    g_pDdeInitialize = (PFN_DdeInitialize)GetProcAddress(g_hDdeml, "DDEINITIALIZE");
    g_pDdeUninitialize = (PFN_DdeUninitialize)GetProcAddress(g_hDdeml, "DDEUNINITIALIZE");
    g_pDdeCreateStringHandle = (PFN_DdeCreateStringHandle)GetProcAddress(g_hDdeml, "DDECREATESTRINGHANDLE");
    g_pDdeFreeStringHandle = (PFN_DdeFreeStringHandle)GetProcAddress(g_hDdeml, "DDEFREESTRINGHANDLE");
    g_pDdeNameService = (PFN_DdeNameService)GetProcAddress(g_hDdeml, "DDENAMESERVICE");
    g_pDdeCmpStringHandles = (PFN_DdeCmpStringHandles)GetProcAddress(g_hDdeml, "DDECMPSTRINGHANDLES");
    g_pDdeQueryString = (PFN_DdeQueryString)GetProcAddress(g_hDdeml, "DDEQUERYSTRING");
    g_pDdeCreateDataHandle = (PFN_DdeCreateDataHandle)GetProcAddress(g_hDdeml, "DDECREATEDATAHANDLE");
    g_pDdeGetData = (PFN_DdeGetData)GetProcAddress(g_hDdeml, "DDEGETDATA");

    if (!g_pDdeInitialize || !g_pDdeUninitialize || !g_pDdeCreateStringHandle ||
        !g_pDdeFreeStringHandle || !g_pDdeNameService || !g_pDdeCmpStringHandles ||
        !g_pDdeQueryString || !g_pDdeCreateDataHandle || !g_pDdeGetData) {
        FreeLibrary(g_hDdeml);
        g_hDdeml = NULL;
        g_ddeml_active = 0;
        update_badges();
        return;
    }

    g_lpfnDdeCb = (DDE_CBPROC)MakeProcInstance((FARPROC)DdeCallback, g_hInst);
    g_idInst = 0;
    rc = g_pDdeInitialize(&g_idInst, g_lpfnDdeCb,
                          DDEML_APPCLASS_STANDARD | DDEML_FILTER_SKIPSELF, 0L);
    if (rc != 0) {
        FreeProcInstance((FARPROC)g_lpfnDdeCb);
        g_lpfnDdeCb = NULL;
        FreeLibrary(g_hDdeml);
        g_hDdeml = NULL;
        g_ddeml_active = 0;
        update_badges();
        return;
    }
    g_hszSvc = g_pDdeCreateStringHandle(g_idInst, "GEMINI", DDEML_CP_WINANSI);
    g_hszTopicAsk = g_pDdeCreateStringHandle(g_idInst, "ASK", DDEML_CP_WINANSI);
    g_hszTopicStatus = g_pDdeCreateStringHandle(g_idInst, "STATUS", DDEML_CP_WINANSI);
    g_hszItemResult = g_pDdeCreateStringHandle(g_idInst, "RESULT", DDEML_CP_WINANSI);
    g_pDdeNameService(g_idInst, g_hszSvc, 0L, DDEML_DNS_REGISTER);
    g_ddeml_active = 1;
    update_badges();
}

static void shutdown_ddeml_server(void) {
    if (g_ddeml_active) {
        g_pDdeNameService(g_idInst, g_hszSvc, 0L, DDEML_DNS_UNREGISTER);
        g_pDdeFreeStringHandle(g_idInst, g_hszSvc);
        g_pDdeFreeStringHandle(g_idInst, g_hszTopicAsk);
        g_pDdeFreeStringHandle(g_idInst, g_hszTopicStatus);
        g_pDdeFreeStringHandle(g_idInst, g_hszItemResult);
        g_pDdeUninitialize(g_idInst);
        g_ddeml_active = 0;
    }
    if (g_lpfnDdeCb) {
        FreeProcInstance((FARPROC)g_lpfnDdeCb);
        g_lpfnDdeCb = NULL;
    }
    if (g_hDdeml) {
        FreeLibrary(g_hDdeml);
        g_hDdeml = NULL;
    }
}

/* Raw Win 3.1 WM_DDE_DATA helper for native DDE server mode */
static BOOL send_raw_dde_text(HWND hClient, ATOM aItem, const char FAR *lpText) {
    DWORD slen;
    HGLOBAL hg;
    DDEDATA FAR *lpDde;
    DWORD i;

    slen = far_strlen(lpText) + 1UL;
    hg = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, sizeof(DDEDATA) + slen);
    if (!hg) return FALSE;
    lpDde = (DDEDATA FAR *)GlobalLock(hg);
    if (!lpDde) {
        GlobalFree(hg);
        return FALSE;
    }
    lpDde->unused = 0;
    lpDde->fResponse = 1;
    lpDde->fRelease = 1;
    lpDde->reserved = 0;
    lpDde->fAckReq = 0;
    lpDde->cfFormat = CF_TEXT;
    for (i = 0; i < slen; i++) {
        lpDde->Value[i] = (BYTE)lpText[i];
    }
    GlobalUnlock(hg);
    if (!PostMessage(hClient, WM_DDE_DATA, (WPARAM)g_hWnd, MAKELPARAM(hg, aItem))) {
        GlobalFree(hg);
        return FALSE;
    }
    return TRUE;
}

static void copy_reply_clip(void) {
    char FAR *lpRep;
    char FAR *lpDst;
    HGLOBAL hg;
    DWORD len;
    DWORD i;

    lpRep = (char FAR *)GlobalLock(g_hReply);
    if (!lpRep) return;
    len = far_strlen(lpRep);
    if (len == 0) {
        GlobalUnlock(g_hReply);
        set_status("Nothing to copy yet");
        return;
    }
    hg = GlobalAlloc(GMEM_MOVEABLE, len + 1UL);
    if (!hg) {
        GlobalUnlock(g_hReply);
        return;
    }
    lpDst = (char FAR *)GlobalLock(hg);
    for (i = 0; i <= len; i++) lpDst[i] = lpRep[i];
    GlobalUnlock(hg);
    GlobalUnlock(g_hReply);
    if (OpenClipboard(g_hWnd)) {
        EmptyClipboard();
        SetClipboardData(CF_TEXT, hg);
        CloseClipboard();
        set_status("Last reply copied to Clipboard");
    } else {
        GlobalFree(hg);
    }
}

long FAR PASCAL _export KeyDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    char tmp[GEM_MAX_KEY];
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "Gemini API key (memory only, never saved):",
            WS_CHILD | WS_VISIBLE, 12, 10, 316, 18, hDlg, NULL, g_hInst, NULL);
        g_hKeyEdit = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 32, 316, 24, hDlg, (HMENU)ID_DLG_EDIT, g_hInst, NULL);
        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            66, 66, 72, 24, hDlg, (HMENU)ID_DLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE,
            148, 66, 72, 24, hDlg, (HMENU)ID_DLG_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            230, 66, 72, 24, hDlg, (HMENU)ID_DLG_CANCEL, g_hInst, NULL);
        if (g_hFontUI) SendMessage(g_hKeyEdit, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        SetFocus(g_hKeyEdit);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hKeyEdit, tmp, sizeof(tmp));
            trim_crlf_near(tmp);
            lstrcpyn(g_api_key, tmp, sizeof(g_api_key));
            g_api_key[sizeof(g_api_key) - 1] = 0;
            memset(tmp, 0, sizeof(tmp));
            SetWindowText(g_hKeyEdit, "");
            update_badges();
            set_status(lstrlen(g_api_key) > 0 ?
                "API key set in memory (never saved/logged)" : "API key cleared");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            update_badges();
            set_status("API key cleared from memory");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CANCEL) {
            SetWindowText(g_hKeyEdit, "");
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        if (g_hKeyEdit) SetWindowText(g_hKeyEdit, "");
        DestroyWindow(hDlg);
        return 0;

    case WM_DESTROY:
        g_hKeyDlg = NULL;
        g_hKeyEdit = NULL;
        EnableWindow(g_hWnd, TRUE);
        SetActiveWindow(g_hWnd);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_key_dialog(void) {
    RECT rc;
    int dx;
    int dy;
    if (g_hKeyDlg) {
        SetActiveWindow(g_hKeyDlg);
        return;
    }
    GetWindowRect(g_hWnd, &rc);
    dx = rc.left + 80;
    dy = rc.top + 80;
    if (dx < 0) dx = 20;
    if (dy < 0) dy = 20;
    g_hKeyDlg = CreateWindow("GemDdeKeyDlg", "Set Gemini API Key",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        dx, dy, 346, 126, g_hWnd, NULL, g_hInst, NULL);
    if (g_hKeyDlg) {
        EnableWindow(g_hWnd, FALSE);
        ShowWindow(g_hKeyDlg, SW_SHOW);
        UpdateWindow(g_hKeyDlg);
    }
}

static void layout_controls(HWND hWnd) {
    RECT rc;
    int cw;
    int ch;
    int out_h;
    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 320) cw = 320;
    if (ch < 220) ch = 220;
    if (g_hPrompt) MoveWindow(g_hPrompt, 62, 54, cw - 72, 22, TRUE);
    if (g_hOut) {
        out_h = ch - 134;
        if (out_h < 60) out_h = 60;
        MoveWindow(g_hOut, 10, 108, cw - 20, out_h, TRUE);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    RECT r;
    HBRUSH br;
    HFONT old_f;
    int cw;
    int ch;
    int hk;
    char hdr[128];
    ATOM aApp;
    ATOM aTop;
    ATOM aItem;
    int cfFmt;
    HGLOBAL hMem;
    LPSTR lpCmd;
    DDEPOKE FAR *lpPoke;
    int fRel;
    char item_name[128];
    char stbuf[256];
    char raw_exec[GEM_MAX_PROMPT];
    char FAR *lpRep;
    unsigned long i;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(SYSTEM_FONT);
        g_hFontFixed = GetStockObject(SYSTEM_FIXED_FONT);
        g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
        g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
        g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
        g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);
        g_hReply = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);

        g_atomSvc = GlobalAddAtom("GEMINI");
        g_atomAsk = GlobalAddAtom("ASK");
        g_atomStatus = GlobalAddAtom("STATUS");
        g_atomResult = GlobalAddAtom("RESULT");

        g_hPrompt = CreateWindow("EDIT", "Summarize Windows 3.1 DDE in one line.",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            62, 54, 440, 22, hWnd, (HMENU)ID_PROMPT, g_hInst, NULL);
        CreateWindow("BUTTON", "Ask Gemini", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            10, 80, 88, 23, hWnd, (HMENU)ID_ASK, g_hInst, NULL);
        CreateWindow("BUTTON", "Ask Clip", WS_CHILD | WS_VISIBLE,
            102, 80, 76, 23, hWnd, (HMENU)ID_ASKCLIP, g_hInst, NULL);
        CreateWindow("BUTTON", "Set Key", WS_CHILD | WS_VISIBLE,
            182, 80, 70, 23, hWnd, (HMENU)ID_SETKEY, g_hInst, NULL);
        CreateWindow("BUTTON", "Copy Reply", WS_CHILD | WS_VISIBLE,
            256, 80, 86, 23, hWnd, (HMENU)ID_COPY, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear", WS_CHILD | WS_VISIBLE,
            346, 80, 58, 23, hWnd, (HMENU)ID_CLEAR, g_hInst, NULL);
        g_hOut = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            10, 108, 492, 190, hWnd, (HMENU)ID_OUTPUT, g_hInst, NULL);

        if (g_hFontUI) SendMessage(g_hPrompt, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        if (g_hFontFixed) SendMessage(g_hOut, WM_SETFONT, (WPARAM)g_hFontFixed, FALSE);

        load_key_from_dos_env();
        init_ddeml_server();
        store_reply_far((const char FAR *)"READY: Send DDE REQUEST/EXECUTE/POKE or press Ctrl+Alt+G");
        append_log_far("SERVER READY",
            (const char FAR *)(g_ddeml_active ?
                "DDEML + WM_DDE server active on GEMINI | Topics: ASK, STATUS\r\nHotkey: Ctrl+Alt+G asks Gemini with clipboard CF_TEXT." :
                "Native WM_DDE server active on GEMINI | Topics: ASK, STATUS\r\n(DDEML.DLL not present in SYSTEM\\; dynamic hook armed.)\r\nHotkey: Ctrl+Alt+G asks Gemini with clipboard CF_TEXT."));
        set_status("Listening: Service=GEMINI, Topics=ASK/STATUS | Hotkey=Ctrl+Alt+G");
        SetTimer(hWnd, IDT_HOTKEY, 120, NULL);
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_TIMER:
        if (wParam == IDT_HOTKEY && !g_busy) {
            hk = ((GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
                  (GetAsyncKeyState(VK_MENU) & 0x8000) &&
                  (GetAsyncKeyState('G') & 0x8000)) ? 1 : 0;
            if (hk && !g_hotkey_down) {
                g_hotkey_down = 1;
                if (IsIconic(hWnd)) ShowWindow(hWnd, SW_RESTORE);
                SetActiveWindow(hWnd);
                ask_from_clipboard("HOTKEY Ctrl+Alt+G");
            } else if (!hk) {
                g_hotkey_down = 0;
            }
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_ASK:
            GetWindowText(g_hPrompt, g_prompt_buf, sizeof(g_prompt_buf));
            trim_crlf_near(g_prompt_buf);
            do_gemini_ask("UI ASK", g_prompt_buf);
            break;
        case ID_ASKCLIP:
            ask_from_clipboard("CLIPBOARD");
            break;
        case ID_SETKEY:
            open_key_dialog();
            break;
        case ID_COPY:
            copy_reply_clip();
            break;
        case ID_CLEAR:
            lpRep = (char FAR *)GlobalLock(g_hDisp);
            if (lpRep) {
                lpRep[0] = 0;
                GlobalUnlock(g_hDisp);
            }
            SetWindowText(g_hOut, "");
            set_status("Log cleared");
            break;
        }
        return 0;

    /* Native Win 3.1 WM_DDE_* server protocol */
    case WM_DDE_INITIATE:
        aApp = LOWORD(lParam);
        aTop = HIWORD(lParam);
        if ((aApp == 0 || aApp == g_atomSvc) &&
            (aTop == 0 || aTop == g_atomAsk || aTop == g_atomStatus)) {
            if (aTop == 0) aTop = g_atomAsk;
            g_hDdeClient = (HWND)wParam;
            g_clientTopic = aTop;
            g_cnt_conn++;
            GlobalAddAtom("GEMINI");
            if (aTop == g_atomStatus) GlobalAddAtom("STATUS");
            else GlobalAddAtom("ASK");
            SendMessage((HWND)wParam, WM_DDE_ACK, (WPARAM)hWnd,
                        MAKELPARAM(g_atomSvc, aTop));
            set_status("WM_DDE client initiated on GEMINI");
        }
        return 0;

    case WM_DDE_REQUEST:
        cfFmt = LOWORD(lParam);
        aItem = HIWORD(lParam);
        g_cnt_req++;
        if (cfFmt != CF_TEXT) {
            PostMessage((HWND)wParam, WM_DDE_ACK, (WPARAM)hWnd, MAKELPARAM(0x0000, aItem));
            return 0;
        }
        item_name[0] = 0;
        if (aItem) GlobalGetAtomName(aItem, item_name, sizeof(item_name));
        if (g_clientTopic == g_atomStatus || lstrcmpi(item_name, "STATUS") == 0) {
            build_status_string(stbuf, sizeof(stbuf));
            send_raw_dde_text((HWND)wParam, aItem, (const char FAR *)stbuf);
            return 0;
        }
        if (item_name[0] != 0 && lstrcmpi(item_name, "RESULT") != 0 && lstrcmpi(item_name, "LAST") != 0) {
            do_gemini_ask("WM_DDE REQ", item_name);
        }
        lpRep = (char FAR *)GlobalLock(g_hReply);
        if (lpRep) {
            send_raw_dde_text((HWND)wParam, aItem, lpRep);
            GlobalUnlock(g_hReply);
        } else {
            PostMessage((HWND)wParam, WM_DDE_ACK, (WPARAM)hWnd, MAKELPARAM(0x0000, aItem));
        }
        return 0;

    case WM_DDE_EXECUTE:
        hMem = (HGLOBAL)HIWORD(lParam);
        g_cnt_exec++;
        raw_exec[0] = 0;
        if (hMem) {
            lpCmd = (LPSTR)GlobalLock(hMem);
            if (lpCmd) {
                for (i = 0; lpCmd[i] != 0 && i < sizeof(raw_exec) - 1; i++) {
                    raw_exec[i] = lpCmd[i];
                }
                raw_exec[i] = 0;
                GlobalUnlock(hMem);
            }
        }
        parse_execute_prompt(raw_exec, g_prompt_buf, sizeof(g_prompt_buf));
        if (g_hPrompt) SetWindowText(g_hPrompt, g_prompt_buf);
        do_gemini_ask("WM_DDE EXEC", g_prompt_buf);
        PostMessage((HWND)wParam, WM_DDE_ACK, (WPARAM)hWnd, MAKELPARAM(0x8000, hMem));
        return 0;

    case WM_DDE_POKE:
        hMem = (HGLOBAL)LOWORD(lParam);
        aItem = HIWORD(lParam);
        g_cnt_poke++;
        raw_exec[0] = 0;
        if (hMem) {
            lpPoke = (DDEPOKE FAR *)GlobalLock(hMem);
            if (lpPoke && lpPoke->cfFormat == CF_TEXT) {
                for (i = 0; lpPoke->Value[i] != 0 && i < sizeof(raw_exec) - 1; i++) {
                    raw_exec[i] = (char)lpPoke->Value[i];
                }
                raw_exec[i] = 0;
                fRel = lpPoke->fRelease ? 1 : 0;
                GlobalUnlock(hMem);
                if (fRel) GlobalFree(hMem);
            } else {
                if (lpPoke) GlobalUnlock(hMem);
                PostMessage((HWND)wParam, WM_DDE_ACK, (WPARAM)hWnd, MAKELPARAM(0x0000, aItem));
                return 0;
            }
        }
        trim_crlf_near(raw_exec);
        lstrcpyn(g_prompt_buf, raw_exec, sizeof(g_prompt_buf));
        if (g_hPrompt) SetWindowText(g_hPrompt, g_prompt_buf);
        PostMessage((HWND)wParam, WM_DDE_ACK, (WPARAM)hWnd, MAKELPARAM(0x8000, aItem));
        do_gemini_ask("WM_DDE POKE", g_prompt_buf);
        return 0;

    case WM_DDE_TERMINATE:
        PostMessage((HWND)wParam, WM_DDE_TERMINATE, (WPARAM)hWnd, 0L);
        if ((HWND)wParam == g_hDdeClient) {
            g_hDdeClient = NULL;
        }
        set_status("WM_DDE client terminated");
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cw = rc.right - rc.left;
        ch = rc.bottom - rc.top;
        br = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        /* Navy banner */
        r.left = 0; r.top = 0; r.right = cw; r.bottom = 30;
        br = CreateSolidBrush(RGB(0, 0, 128));
        FillRect(hdc, &r, br);
        DeleteObject(br);
        SetBkMode(hdc, TRANSPARENT);
        old_f = (HFONT)SelectObject(hdc, g_hFontUI);
        SetTextColor(hdc, RGB(255, 255, 255));
        TextOut(hdc, 10, 7, "GEMDDE - Service=GEMINI | Topics=ASK, STATUS", 44);
        SetTextColor(hdc, RGB(180, 255, 200));
        TextOut(hdc, cw - 126, 7, g_key_badge, lstrlen(g_key_badge));

        /* Info line */
        SetTextColor(hdc, RGB(0, 0, 0));
        wsprintf(hdr, "%s | Conn:%lu Req:%lu Exec:%lu Poke:%lu Clip:%lu | Ctrl+Alt+G",
                 (LPSTR)g_dde_badge, g_cnt_conn, g_cnt_req, g_cnt_exec, g_cnt_poke, g_cnt_clip);
        TextOut(hdc, 10, 34, hdr, lstrlen(hdr));
        TextOut(hdc, 10, 57, "Prompt:", 7);

        /* Status bar */
        r.left = 0; r.top = ch - 22; r.right = cw; r.bottom = ch;
        br = CreateSolidBrush(RGB(220, 220, 220));
        FillRect(hdc, &r, br);
        DeleteObject(br);
        MoveTo(hdc, 0, ch - 22);
        LineTo(hdc, cw, ch - 22);
        TextOut(hdc, 8, ch - 19, g_status, lstrlen(g_status));

        SelectObject(hdc, old_f);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, IDT_HOTKEY);
        shutdown_ddeml_server();
        if (g_atomSvc) GlobalDeleteAtom(g_atomSvc);
        if (g_atomAsk) GlobalDeleteAtom(g_atomAsk);
        if (g_atomStatus) GlobalDeleteAtom(g_atomStatus);
        if (g_atomResult) GlobalDeleteAtom(g_atomResult);
        memset(g_api_key, 0, sizeof(g_api_key));
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hDisp) GlobalFree(g_hDisp);
        if (g_hReq) GlobalFree(g_hReq);
        if (g_hReply) GlobalFree(g_hReply);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    WNDCLASS wc;
    MSG msg;
    HWND hWnd;
    (void)lpCmdLine;

    g_hInst = hInstance;
    if (!hPrevInstance) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.cbClsExtra = 0;
        wc.cbWndExtra = 0;
        wc.hInstance = hInstance;
        wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszMenuName = NULL;
        wc.lpszClassName = "GemDdeMainWnd";
        if (!RegisterClass(&wc)) return 0;

        wc.lpfnWndProc = KeyDlgProc;
        wc.hIcon = NULL;
        wc.lpszClassName = "GemDdeKeyDlg";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("GemDdeMainWnd", "GEMDDE - Gemini DDE/DDEML Server (TLS 1.3)",
        WS_OVERLAPPEDWINDOW,
        40, 30, 528, 360,
        NULL, NULL, hInstance, NULL);
    if (!hWnd) return 0;
    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
