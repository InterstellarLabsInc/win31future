#include <windows.h>
#include <dos.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * AGENT92.EXE - Direct Gemini REST Tool-Calling Agent over TLS 1.3
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Declares Gemini function_declarations for:
 *   list_dir, read_ini, edit_notepad, launch_exe, read_portmon
 * EVERY write/exec action (edit_notepad, launch_exe) is strictly gated by a
 * native Win16 MessageBox(..., MB_YESNO) confirmation before execution!
 * Connects directly to generativelanguage.googleapis.com:443 via tls92.
 */

#define ID_PROMPT      401
#define ID_RUN         402
#define ID_SETKEY      403
#define ID_CLEAR       404
#define ID_P_DIR       405
#define ID_P_INI       406
#define ID_P_PM        407
#define ID_P_NOTE      408
#define ID_OUTPUT      409

#define ID_DLG_EDIT    501
#define ID_DLG_OK      502
#define ID_DLG_CLR     503
#define ID_DLG_CANCEL  504

#define GEM_HOST       "generativelanguage.googleapis.com"
#define GEM_PORT       443
#define GEM_PATH       "/v1beta/models/gemini-3.8-flash:generateContent"
#define GEM_MAX_KEY    160
#define GEM_MAX_PROMPT 512
#define GEM_RAW_CAP    28672UL
#define GEM_BODY_CAP   24576UL
#define GEM_CONV_CAP   20480UL
#define GEM_DISP_CAP   24576UL
#define GEM_REQ_CAP    4096UL
#define MAX_TURNS      4

#define PORTMON_ID     0x7A1A
#define PORTMON_SIG    0x504D3130UL

extern int FAR PASCAL CallPmApi(DWORD FAR *pEntry, WORD wFunc, DWORD FAR *pOut4);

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
static HGLOBAL   g_hConv;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;

static char      g_api_key[GEM_MAX_KEY];
static char      g_prompt_buf[GEM_MAX_PROMPT];
static char      g_near_chunk[1024];
static char      g_status[144];
static char      g_key_badge[40];
static char      g_tool_name[48];
static char      g_arg1[128];
static char      g_arg2[128];
static char      g_arg3[512];
static char      g_tool_res[1024];

static int       g_busy = 0;
static int       g_last_http = 0;
static int       g_turns_done = 0;
static int       g_tools_run = 0;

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

static unsigned long far_strlen(const char FAR *s) {
    unsigned long n;
    n = 0;
    while (s[n] != 0) n++;
    return n;
}

static void far_copy_from_near(char FAR *dst, const char *src, unsigned long len) {
    unsigned long i;
    for (i = 0; i < len; i++) dst[i] = src[i];
}

static void far_append_cstr(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s) {
    unsigned long i;
    i = 0;
    while (s[i] != 0 && *pos + 1 < cap) {
        dst[*pos] = s[i];
        (*pos)++;
        i++;
    }
    if (*pos < cap) dst[*pos] = 0;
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
    for (i = n - 1; i >= 0; i--) far_append_ch(dst, pos, cap, tmp[i]);
}

static void trim_crlf_near(char *raw) {
    int len;
    len = lstrlen(raw);
    while (len > 0 && (raw[len - 1] == '\r' || raw[len - 1] == '\n' ||
           raw[len - 1] == ' ' || raw[len - 1] == '\t')) {
        raw[--len] = 0;
    }
}

static void update_key_badge(void) {
    int klen;
    klen = lstrlen(g_api_key);
    if (klen > 0) wsprintf(g_key_badge, "Key: SET (len=%d)", klen);
    else lstrcpy(g_key_badge, "Key: MISSING");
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
    if (klen < 4) return;
    slen = far_strlen(buf);
    if (slen > cap) slen = cap;
    if (slen < (unsigned long)klen) return;
    for (i = 0; i + klen <= slen; i++) {
        match = 1;
        for (j = 0; j < klen; j++) {
            if (buf[i + j] != g_api_key[j]) { match = 0; break; }
        }
        if (match) {
            for (j = 0; j < klen; j++) buf[i + j] = '*';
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
        update_key_badge();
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
            while (*p != 0 && vlen < GEM_MAX_KEY - 1) g_api_key[vlen++] = *p++;
            g_api_key[vlen] = 0;
            trim_crlf_near(g_api_key);
            break;
        }
        while (*p != 0) p++;
        p++;
    }
    update_key_badge();
}

static void log_append(const char *tag, const char *text) {
    char FAR *lpDisp;
    unsigned long pos;
    char hdr[64];
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpDisp) return;
    pos = far_strlen(lpDisp);
    if (pos > GEM_DISP_CAP - 1536UL) {
        lpDisp[0] = 0;
        pos = 0;
    }
    wsprintf(hdr, "[%s]\r\n", (LPSTR)tag);
    far_append_cstr(lpDisp, &pos, GEM_DISP_CAP, hdr);
    if (text) far_append_cstr(lpDisp, &pos, GEM_DISP_CAP, text);
    far_append_cstr(lpDisp, &pos, GEM_DISP_CAP, "\r\n\r\n");
    scrub_key_in_far(lpDisp, GEM_DISP_CAP);
    if (g_hOut) {
        SetWindowText(g_hOut, (LPCSTR)lpDisp);
        SendMessage(g_hOut, EM_LINESCROLL, 0, 1000);
    }
    GlobalUnlock(g_hDisp);
}

static void log_append_far(const char *tag, const char FAR *text) {
    char FAR *lpDisp;
    unsigned long pos;
    unsigned long i;
    char hdr[64];
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpDisp) return;
    pos = far_strlen(lpDisp);
    if (pos > GEM_DISP_CAP - 2048UL) {
        lpDisp[0] = 0;
        pos = 0;
    }
    wsprintf(hdr, "[%s]\r\n", (LPSTR)tag);
    far_append_cstr(lpDisp, &pos, GEM_DISP_CAP, hdr);
    if (text) {
        for (i = 0; text[i] != 0 && pos + 3 < GEM_DISP_CAP; i++) lpDisp[pos++] = text[i];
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

static int gem_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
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

static int gem_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void json_append_escaped(char FAR *dst, unsigned long *pos, unsigned long cap, const char *src) {
    static const char hex[] = "0123456789abcdef";
    unsigned char ch;
    int i;
    for (i = 0; src[i] != 0; i++) {
        ch = (unsigned char)src[i];
        if (ch == '"') far_append_cstr(dst, pos, cap, "\\\"");
        else if (ch == '\\') far_append_cstr(dst, pos, cap, "\\\\");
        else if (ch == '\b') far_append_cstr(dst, pos, cap, "\\b");
        else if (ch == '\f') far_append_cstr(dst, pos, cap, "\\f");
        else if (ch == '\n') far_append_cstr(dst, pos, cap, "\\n");
        else if (ch == '\r') far_append_cstr(dst, pos, cap, "\\r");
        else if (ch == '\t') far_append_cstr(dst, pos, cap, "\\t");
        else if (ch < 0x20) {
            far_append_cstr(dst, pos, cap, "\\u00");
            far_append_ch(dst, pos, cap, hex[(ch >> 4) & 0x0F]);
            far_append_ch(dst, pos, cap, hex[ch & 0x0F]);
        } else {
            far_append_ch(dst, pos, cap, (char)ch);
        }
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static void decode_json_string_far(const char FAR *json, unsigned long jlen, unsigned long pos,
                                   char FAR *out, unsigned long out_cap) {
    unsigned long opos;
    unsigned char b0;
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
                pos += 4;
                far_append_ch(out, &opos, out_cap, '?');
            } else {
                far_append_ch(out, &opos, out_cap, esc);
            }
        } else if (b0 < 0x80) {
            pos++;
            if (b0 == '\n') far_append_cstr(out, &opos, out_cap, "\r\n");
            else if (b0 != '\r') far_append_ch(out, &opos, out_cap, (char)b0);
        } else {
            pos++;
            far_append_ch(out, &opos, out_cap, '?');
        }
    }
    out[opos] = 0;
}

static void decode_json_string_near(const char FAR *json, unsigned long jlen, unsigned long pos,
                                    char *out, int out_cap) {
    unsigned long i;
    int opos;
    unsigned char b0;
    char esc;
    (void)i;
    opos = 0;
    while (pos < jlen && opos < out_cap - 2) {
        b0 = (unsigned char)json[pos];
        if (b0 == '"') break;
        if (b0 == '\\' && pos + 1 < jlen) {
            pos++;
            esc = json[pos++];
            if (esc == '"') out[opos++] = '"';
            else if (esc == '\\') out[opos++] = '\\';
            else if (esc == '/') out[opos++] = '/';
            else if (esc == 'n') out[opos++] = '\n';
            else if (esc == 'r' || esc == 'b') { }
            else if (esc == 't') out[opos++] = '\t';
            else if (esc == 'u' && pos + 4 <= jlen) { pos += 4; out[opos++] = '?'; }
            else out[opos++] = esc;
        } else {
            pos++;
            out[opos++] = (char)b0;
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

static int json_find_str_far(const char FAR *json, unsigned long jlen,
                             const char *scope_key, const char *target_key,
                             char FAR *out, unsigned long out_cap) {
    unsigned long p;
    unsigned long ks;
    unsigned long kl;
    unsigned int slen;
    unsigned int tlen;
    int depth;
    int sdepth;
    int in_scope;
    char c;

    slen = scope_key ? (unsigned int)lstrlen(scope_key) : 0;
    tlen = (unsigned int)lstrlen(target_key);
    depth = 0;
    sdepth = -1;
    in_scope = scope_key ? 0 : 1;
    p = 0;
    while (p < jlen) {
        c = json[p];
        if (c == '{' || c == '[') { depth++; p++; }
        else if (c == '}' || c == ']') {
            if (scope_key && in_scope && depth <= sdepth) { in_scope = 0; sdepth = -1; }
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++;
            ks = p;
            while (p < jlen) {
                if (json[p] == '\\' && p + 1 < jlen) p += 2;
                else if (json[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < jlen) p++;
            skip_json_ws(json, jlen, &p);
            if (p < jlen && json[p] == ':') {
                p++;
                skip_json_ws(json, jlen, &p);
                if (scope_key && !in_scope && kl == (unsigned long)slen &&
                    far_ieq_n(json + ks, scope_key, slen)) {
                    in_scope = 1;
                    sdepth = depth;
                    continue;
                }
                if (in_scope && kl == (unsigned long)tlen &&
                    far_ieq_n(json + ks, target_key, tlen) &&
                    p < jlen && json[p] == '"') {
                    decode_json_string_far(json, jlen, p + 1, out, out_cap);
                    return 1;
                }
            }
        } else {
            p++;
        }
    }
    return 0;
}

static int json_find_str_near(const char FAR *json, unsigned long jlen,
                              const char *scope_key, const char *target_key,
                              char *out, int out_cap) {
    unsigned long p;
    unsigned long ks;
    unsigned long kl;
    unsigned int slen;
    unsigned int tlen;
    int depth;
    int sdepth;
    int in_scope;
    char c;

    out[0] = 0;
    slen = scope_key ? (unsigned int)lstrlen(scope_key) : 0;
    tlen = (unsigned int)lstrlen(target_key);
    depth = 0;
    sdepth = -1;
    in_scope = scope_key ? 0 : 1;
    p = 0;
    while (p < jlen) {
        c = json[p];
        if (c == '{' || c == '[') { depth++; p++; }
        else if (c == '}' || c == ']') {
            if (scope_key && in_scope && depth <= sdepth) { in_scope = 0; sdepth = -1; }
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++;
            ks = p;
            while (p < jlen) {
                if (json[p] == '\\' && p + 1 < jlen) p += 2;
                else if (json[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < jlen) p++;
            skip_json_ws(json, jlen, &p);
            if (p < jlen && json[p] == ':') {
                p++;
                skip_json_ws(json, jlen, &p);
                if (scope_key && !in_scope && kl == (unsigned long)slen &&
                    far_ieq_n(json + ks, scope_key, slen)) {
                    in_scope = 1;
                    sdepth = depth;
                    continue;
                }
                if (in_scope && kl == (unsigned long)tlen &&
                    far_ieq_n(json + ks, target_key, tlen) &&
                    p < jlen && json[p] == '"') {
                    decode_json_string_near(json, jlen, p + 1, out, out_cap);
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

/* Tool 1: list_dir (read-only) */
static void tool_list_dir(const char *path) {
    struct find_t fi;
    char pat[140];
    int len;
    int r;
    int cnt;
    int pos;
    char line[64];

    if (!path || path[0] == 0) lstrcpy(pat, "C:\\WINDOWS\\*.*");
    else lstrcpyn(pat, path, sizeof(pat) - 5);
    len = lstrlen(pat);
    if (len > 0 && pat[len - 1] == '\\') lstrcat(pat, "*.*");
    else if (strchr(pat, '*') == NULL && strchr(pat, '?') == NULL) {
        /* Append \*.* if it looks like a folder */
        lstrcat(pat, "\\*.*");
    }

    pos = 0;
    g_tool_res[0] = 0;
    cnt = 0;
    r = _dos_findfirst(pat, _A_NORMAL | _A_SUBDIR, &fi);
    while (r == 0 && cnt < 28 && pos < (int)sizeof(g_tool_res) - 70) {
        wsprintf(line, "%s%s (%luB)\r\n",
                 (LPSTR)fi.name,
                 (LPSTR)((fi.attrib & _A_SUBDIR) ? "\\" : ""),
                 (unsigned long)fi.size);
        lstrcpy(g_tool_res + pos, line);
        pos += lstrlen(line);
        cnt++;
        r = _dos_findnext(&fi);
    }
    if (cnt == 0) {
        wsprintf(g_tool_res, "No matches for %s (err=%d)", (LPSTR)pat, r);
    }
}

/* Tool 2: read_ini (read-only) */
static void tool_read_ini(const char *file, const char *section, const char *key) {
    const char *f;
    const char *s;
    char buf[512];
    int n;
    int i;
    int opos;

    f = (file && file[0]) ? file : "WIN.INI";
    s = (section && section[0]) ? section : "windows";
    if (key && key[0]) {
        n = GetPrivateProfileString(s, key, "<missing>", buf, sizeof(buf), f);
        wsprintf(g_tool_res, "[%s] %s=%s (file=%s, len=%d)",
                 (LPSTR)s, (LPSTR)key, (LPSTR)buf, (LPSTR)f, n);
    } else {
        n = GetPrivateProfileString(s, NULL, "", buf, sizeof(buf), f);
        opos = 0;
        wsprintf(g_tool_res, "[%s] keys in %s: ", (LPSTR)s, (LPSTR)f);
        opos = lstrlen(g_tool_res);
        i = 0;
        while (i < n && buf[i] != 0 && opos < (int)sizeof(g_tool_res) - 40) {
            while (i < n && buf[i] != 0 && opos < (int)sizeof(g_tool_res) - 4) {
                g_tool_res[opos++] = buf[i++];
            }
            if (opos < (int)sizeof(g_tool_res) - 4) {
                g_tool_res[opos++] = ',';
                g_tool_res[opos++] = ' ';
            }
            i++;
        }
        g_tool_res[opos] = 0;
    }
}

/* Tool 3: edit_notepad (WRITE — strictly gated by MB_YESNO!) */
static void tool_edit_notepad(const char *file, const char *content) {
    char target[140];
    char prompt[320];
    char cmd[180];
    HFILE hf;
    int ans;

    if (!file || file[0] == 0) lstrcpy(target, "C:\\TMP\\AGENT92.TXT");
    else lstrcpyn(target, file, sizeof(target) - 1);
    target[sizeof(target) - 1] = 0;

    wsprintf(prompt, "AGENT92 wants to WRITE file and open Notepad:\r\n\r\nFile: %s\r\nBytes: %d\r\n\r\nAllow this write?",
             (LPSTR)target, lstrlen(content ? content : ""));
    ans = MessageBox(g_hWnd, prompt, "AGENT92 - Confirm Write", MB_YESNO | MB_ICONEXCLAMATION | MB_DEFBUTTON2);
    if (ans != IDYES) {
        wsprintf(g_tool_res, "DENIED_BY_USER: edit_notepad(%s)", (LPSTR)target);
        return;
    }
    hf = _lcreat(target, 0);
    if (hf == HFILE_ERROR) {
        wsprintf(g_tool_res, "ERROR: Failed to create %s", (LPSTR)target);
        return;
    }
    if (content && content[0]) {
        _lwrite(hf, (LPSTR)content, (UINT)lstrlen(content));
    }
    _lclose(hf);
    wsprintf(cmd, "NOTEPAD.EXE %s", (LPSTR)target);
    WinExec(cmd, SW_SHOW);
    wsprintf(g_tool_res, "OK: Wrote %d bytes to %s and opened Notepad.",
             lstrlen(content ? content : ""), (LPSTR)target);
}

/* Tool 4: launch_exe (EXEC — strictly gated by MB_YESNO!) */
static void tool_launch_exe(const char *command) {
    char cmd[180];
    char prompt[260];
    UINT rc;
    int ans;

    if (!command || command[0] == 0) {
        lstrcpy(g_tool_res, "ERROR: Empty command");
        return;
    }
    lstrcpyn(cmd, command, sizeof(cmd) - 1);
    cmd[sizeof(cmd) - 1] = 0;
    wsprintf(prompt, "AGENT92 wants to LAUNCH an executable:\r\n\r\nCommand: %s\r\n\r\nAllow execution?",
             (LPSTR)cmd);
    ans = MessageBox(g_hWnd, prompt, "AGENT92 - Confirm Execute", MB_YESNO | MB_ICONEXCLAMATION | MB_DEFBUTTON2);
    if (ans != IDYES) {
        wsprintf(g_tool_res, "DENIED_BY_USER: launch_exe(%s)", (LPSTR)cmd);
        return;
    }
    rc = WinExec(cmd, SW_SHOW);
    if (rc >= 32) {
        wsprintf(g_tool_res, "OK: Launched '%s' (rc=%u).", (LPSTR)cmd, rc);
    } else {
        wsprintf(g_tool_res, "ERROR: WinExec('%s') failed (rc=%u).", (LPSTR)cmd, rc);
    }
}

/* Tool 5: read_portmon (read-only Ring-0 VxD telemetry) */
static DWORD get_portmon_pm_api(void) {
    WORD lo;
    WORD hi;
    lo = 0;
    hi = 0;
    _asm {
        mov ax, 1684h
        mov bx, PORTMON_ID
        xor di, di
        mov es, di
        int 2Fh
        mov lo, di
        mov hi, es
    }
    return MAKELONG(lo, hi);
}

static void tool_read_portmon(void) {
    DWORD wf;
    DWORD entry;
    DWORD out0[4];
    DWORD out1[4];
    DWORD out2[4];
    wf = GetWinFlags();
    if (!(wf & WF_ENHANCED)) {
        wsprintf(g_tool_res, "Standard Mode (WinFlags=0x%08lX): Ring-0 PORTMON.386 offline (requires WIN /3).", wf);
        return;
    }
    entry = get_portmon_pm_api();
    if (!entry) {
        lstrcpy(g_tool_res, "386 Enhanced Mode: PORTMON.386 (7A1Ah) not loaded in SYSTEM.INI.");
        return;
    }
    out0[0] = out0[1] = out0[2] = out0[3] = 0;
    CallPmApi((DWORD FAR *)entry, 0, (DWORD FAR *)out0);
    if (out0[0] != PORTMON_SIG) {
        lstrcpy(g_tool_res, "PORTMON.386 signature mismatch.");
        return;
    }
    out1[0] = out1[1] = out1[2] = out1[3] = 0;
    out2[0] = out2[1] = out2[2] = out2[3] = 0;
    CallPmApi((DWORD FAR *)entry, 1, (DWORD FAR *)out1);
    CallPmApi((DWORD FAR *)entry, 2, (DWORD FAR *)out2);
    wsprintf(g_tool_res,
        "PORTMON ONLINE | Mask=0x%02lX | 3C8h=%lu 3C9h=%lu 388h=%lu 389h=%lu 40h=%lu 60h=%lu | Total=%lu API=%lu",
        out0[1], out0[2], out0[3], out1[1], out1[2], out1[3], out2[1], out2[2], out2[3]);
}

static void append_tools_decl_json(char FAR *dst, unsigned long *pos, unsigned long cap) {
    far_append_cstr(dst, pos, cap,
        ",\"tools\":[{\"function_declarations\":["
        "{\"name\":\"list_dir\",\"description\":\"List files in a DOS directory (read-only)\","
        "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{\"path\":{\"type\":\"STRING\"}}}},"
        "{\"name\":\"read_ini\",\"description\":\"Read a value or section keys from a Windows 3.1 INI file (read-only)\","
        "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{\"file\":{\"type\":\"STRING\"},\"section\":{\"type\":\"STRING\"},\"key\":{\"type\":\"STRING\"}}}},"
        "{\"name\":\"edit_notepad\",\"description\":\"Write text to a file and open it in Notepad (user confirmation required)\","
        "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{\"file\":{\"type\":\"STRING\"},\"content\":{\"type\":\"STRING\"}}}},"
        "{\"name\":\"launch_exe\",\"description\":\"Launch a Windows 3.1 executable (user confirmation required)\","
        "\"parameters\":{\"type\":\"OBJECT\",\"properties\":{\"command\":{\"type\":\"STRING\"}}}},"
        "{\"name\":\"read_portmon\",\"description\":\"Read live Ring-0 PORTMON.386 I/O trap stats (read-only)\"}"
        "]}]");
}

static int call_gemini_json(char FAR *lpJsonReq, unsigned long json_len, char FAR *lpBodyOut, unsigned long *out_len) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *lpReq;
    char FAR *lpRaw;
    unsigned long req_pos;
    unsigned long sent;
    unsigned long total;
    unsigned long hdr_end;
    unsigned long hdr_skip;
    unsigned long body_len;
    unsigned long clen;
    unsigned long i;
    unsigned int to_send;
    int got_hdr;
    int is_chunked;
    int has_cl;
    int r;
    int st;
    char msg_buf[140];

    tls = NULL;
    tcp.open = 0;
    *out_len = 0;
    lpBodyOut[0] = 0;

    set_status("DNS resolving generativelanguage.googleapis.com ...");
    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) {
        wsprintf(msg_buf, "DNS failed: %s", (LPSTR)net92_last_err());
        set_status(msg_buf);
        log_append("ERROR", msg_buf);
        return -1;
    }
    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) {
        wsprintf(msg_buf, "TCP connect failed: %s", (LPSTR)net92_last_err());
        set_status(msg_buf);
        log_append("ERROR", msg_buf);
        return -1;
    }
    set_status("TLS 1.3 handshake ...");
    r = tls92_connect(&tls, gem_tls_send_cb, gem_tls_recv_cb, &tcp, GEM_HOST);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        wsprintf(msg_buf, "TLS failed: %s", (LPSTR)tls92_last_err(tls));
        if (tls) tls92_close(tls);
        set_status(msg_buf);
        log_append("ERROR", msg_buf);
        return -1;
    }

    lpReq = (char FAR *)GlobalLock(g_hReq);
    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    if (!lpReq || !lpRaw) {
        if (lpReq) GlobalUnlock(g_hReq);
        if (lpRaw) GlobalUnlock(g_hRaw);
        tls92_close(tls);
        net92_tcp_close(&tcp);
        return -1;
    }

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
    far_append_ulong(lpReq, &req_pos, GEM_REQ_CAP, json_len);
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "\r\nAccept-Encoding: identity\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "User-Agent: Agent92/1.0 (Win31)\r\nConnection: close\r\n\r\n");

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
        while (sent < json_len) {
            to_send = (unsigned int)((json_len - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (json_len - sent));
            for (i = 0; i < to_send; i++) g_near_chunk[i] = lpJsonReq[sent + i];
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) break;
            sent += to_send;
        }
    }
    for (i = 0; i < req_pos; i++) lpReq[i] = 0;

    set_status("Awaiting Gemini agent response ...");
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
    if (total == 0) {
        GlobalUnlock(g_hReq);
        GlobalUnlock(g_hRaw);
        return -1;
    }

    hdr_end = find_hdr_end(lpRaw, total, &hdr_skip);
    st = parse_http_status(lpRaw, hdr_end);
    g_last_http = st;
    if (hdr_skip > 0) {
        body_len = total - (hdr_end + hdr_skip);
        if (header_is_chunked(lpRaw, hdr_end)) {
            body_len = decode_chunked(lpRaw + hdr_end + hdr_skip, body_len, lpBodyOut, GEM_BODY_CAP);
        } else {
            if (body_len >= GEM_BODY_CAP) body_len = GEM_BODY_CAP - 1;
            for (i = 0; i < body_len; i++) lpBodyOut[i] = lpRaw[hdr_end + hdr_skip + i];
            lpBodyOut[body_len] = 0;
        }
    } else {
        body_len = (total < GEM_BODY_CAP) ? total : (GEM_BODY_CAP - 1);
        for (i = 0; i < body_len; i++) lpBodyOut[i] = lpRaw[i];
        lpBodyOut[body_len] = 0;
    }
    *out_len = body_len;
    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    return st;
}

static void run_agent(const char *goal) {
    char FAR *lpConv;
    char FAR *lpBody;
    unsigned long cpos;
    unsigned long rpos;
    unsigned long blen;
    unsigned long i;
    int turn;
    int st;
    int got_call;
    HCURSOR old_cur;
    char step_tag[64];

    if (g_busy || !goal || goal[0] == 0) return;
    g_busy = 1;
    g_turns_done = 0;
    g_tools_run = 0;

    lpConv = (char FAR *)GlobalLock(g_hConv);
    lpBody = (char FAR *)GlobalLock(g_hBody);
    if (!lpConv || !lpBody) {
        if (lpConv) GlobalUnlock(g_hConv);
        if (lpBody) GlobalUnlock(g_hBody);
        g_busy = 0;
        return;
    }

    log_append("USER GOAL", goal);
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));

    /* Build initial conversation contents array inside lpConv */
    cpos = 0;
    lpConv[0] = 0;
    far_append_cstr(lpConv, &cpos, GEM_CONV_CAP, "{\"role\":\"user\",\"parts\":[{\"text\":\"");
    json_append_escaped(lpConv, &cpos, GEM_CONV_CAP, goal);
    far_append_cstr(lpConv, &cpos, GEM_CONV_CAP, "\"}]}");

    for (turn = 1; turn <= MAX_TURNS; turn++) {
        g_turns_done = turn;
        /* Build full JSON request inside lpBody */
        rpos = 0;
        lpBody[0] = 0;
        far_append_cstr(lpBody, &rpos, GEM_BODY_CAP, "{\"system_instruction\":{\"parts\":[{\"text\":\"You are AGENT92 inside Windows 3.1. Use the provided tools concisely. Never claim an action succeeded if denied.\"}]},\"contents\":[");
        for (i = 0; i < cpos && rpos + 1 < GEM_BODY_CAP; i++) lpBody[rpos++] = lpConv[i];
        lpBody[rpos] = 0;
        far_append_cstr(lpBody, &rpos, GEM_BODY_CAP, "]");
        append_tools_decl_json(lpBody, &rpos, GEM_BODY_CAP);
        far_append_cstr(lpBody, &rpos, GEM_BODY_CAP, "}");

        st = call_gemini_json(lpBody, rpos, lpBody, &blen);
        if (st < 0) {
            break;
        }
        if (st != 200) {
            wsprintf(step_tag, "HTTP %d ERROR", st);
            if (json_find_str_near(lpBody, blen, "error", "message", g_tool_res, sizeof(g_tool_res))) {
                log_append(step_tag, g_tool_res);
            } else {
                log_append_far(step_tag, lpBody);
            }
            set_status(step_tag);
            break;
        }

        /* Check for functionCall or function_call */
        got_call = json_find_str_near(lpBody, blen, "functionCall", "name", g_tool_name, sizeof(g_tool_name));
        if (!got_call) {
            got_call = json_find_str_near(lpBody, blen, "function_call", "name", g_tool_name, sizeof(g_tool_name));
        }
        if (!got_call) {
            /* Final natural-language answer */
            if (json_find_str_far(lpBody, blen, "candidates", "text", lpBody, GEM_BODY_CAP)) {
                log_append_far("AGENT REPLY", lpBody);
            } else {
                log_append_far("AGENT RAW", lpBody);
            }
            wsprintf(step_tag, "Done | HTTP 200 | %d turn(s), %d tool(s)", g_turns_done, g_tools_run);
            set_status(step_tag);
            break;
        }

        /* Extract tool arguments and execute tool */
        g_arg1[0] = g_arg2[0] = g_arg3[0] = 0;
        g_tool_res[0] = 0;
        g_tools_run++;
        if (lstrcmpi(g_tool_name, "list_dir") == 0) {
            json_find_str_near(lpBody, blen, "args", "path", g_arg1, sizeof(g_arg1));
            wsprintf(step_tag, "TOOL %d: list_dir(%s)", g_tools_run, (LPSTR)(g_arg1[0] ? g_arg1 : "C:\\WINDOWS\\"));
            tool_list_dir(g_arg1);
        } else if (lstrcmpi(g_tool_name, "read_ini") == 0) {
            json_find_str_near(lpBody, blen, "args", "file", g_arg1, sizeof(g_arg1));
            json_find_str_near(lpBody, blen, "args", "section", g_arg2, sizeof(g_arg2));
            json_find_str_near(lpBody, blen, "args", "key", g_arg3, sizeof(g_arg3));
            wsprintf(step_tag, "TOOL %d: read_ini(%s, [%s], %s)", g_tools_run,
                     (LPSTR)g_arg1, (LPSTR)g_arg2, (LPSTR)g_arg3);
            tool_read_ini(g_arg1, g_arg2, g_arg3);
        } else if (lstrcmpi(g_tool_name, "edit_notepad") == 0) {
            json_find_str_near(lpBody, blen, "args", "file", g_arg1, sizeof(g_arg1));
            json_find_str_near(lpBody, blen, "args", "content", g_arg3, sizeof(g_arg3));
            wsprintf(step_tag, "TOOL %d: edit_notepad(%s) [GATED]", g_tools_run, (LPSTR)g_arg1);
            SetCursor(old_cur);
            tool_edit_notepad(g_arg1, g_arg3);
            old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
        } else if (lstrcmpi(g_tool_name, "launch_exe") == 0) {
            json_find_str_near(lpBody, blen, "args", "command", g_arg1, sizeof(g_arg1));
            wsprintf(step_tag, "TOOL %d: launch_exe(%s) [GATED]", g_tools_run, (LPSTR)g_arg1);
            SetCursor(old_cur);
            tool_launch_exe(g_arg1);
            old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
        } else if (lstrcmpi(g_tool_name, "read_portmon") == 0) {
            wsprintf(step_tag, "TOOL %d: read_portmon()", g_tools_run);
            tool_read_portmon();
        } else {
            wsprintf(step_tag, "TOOL %d: UNKNOWN(%s)", g_tools_run, (LPSTR)g_tool_name);
            lstrcpy(g_tool_res, "ERROR: Unknown tool name");
        }
        log_append(step_tag, g_tool_res);

        /* Append model functionCall + user functionResponse to conversation */
        far_append_cstr(lpConv, &cpos, GEM_CONV_CAP, ",{\"role\":\"model\",\"parts\":[{\"functionCall\":{\"name\":\"");
        json_append_escaped(lpConv, &cpos, GEM_CONV_CAP, g_tool_name);
        far_append_cstr(lpConv, &cpos, GEM_CONV_CAP, "\",\"args\":{}}}]},{\"role\":\"user\",\"parts\":[{\"functionResponse\":{\"name\":\"");
        json_append_escaped(lpConv, &cpos, GEM_CONV_CAP, g_tool_name);
        far_append_cstr(lpConv, &cpos, GEM_CONV_CAP, "\",\"response\":{\"result\":\"");
        json_append_escaped(lpConv, &cpos, GEM_CONV_CAP, g_tool_res);
        far_append_cstr(lpConv, &cpos, GEM_CONV_CAP, "\"}}}]}");
    }

    SetCursor(old_cur);
    GlobalUnlock(g_hConv);
    GlobalUnlock(g_hBody);
    g_busy = 0;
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
            update_key_badge();
            set_status(lstrlen(g_api_key) > 0 ?
                "API key set in memory (never saved/logged)" : "API key cleared");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            update_key_badge();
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
    g_hKeyDlg = CreateWindow("Agent92KeyDlg", "Set Gemini API Key",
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
    if (cw < 360) cw = 360;
    if (ch < 220) ch = 220;
    if (g_hPrompt) MoveWindow(g_hPrompt, 54, 40, cw - 64, 22, TRUE);
    if (g_hOut) {
        out_h = ch - 122;
        if (out_h < 60) out_h = 60;
        MoveWindow(g_hOut, 10, 96, cw - 20, out_h, TRUE);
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
    char FAR *lpClr;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(SYSTEM_FONT);
        g_hFontFixed = GetStockObject(SYSTEM_FIXED_FONT);
        g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
        g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
        g_hConv = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_CONV_CAP);
        g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
        g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);

        g_hPrompt = CreateWindow("EDIT", "List files in C:\\TMP\\ and check PortMon status.",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            54, 40, 480, 22, hWnd, (HMENU)ID_PROMPT, g_hInst, NULL);
        CreateWindow("BUTTON", "Run Agent", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            10, 68, 84, 23, hWnd, (HMENU)ID_RUN, g_hInst, NULL);
        CreateWindow("BUTTON", "Dir C:\\TMP", WS_CHILD | WS_VISIBLE,
            98, 68, 82, 23, hWnd, (HMENU)ID_P_DIR, g_hInst, NULL);
        CreateWindow("BUTTON", "Read WIN.INI", WS_CHILD | WS_VISIBLE,
            184, 68, 92, 23, hWnd, (HMENU)ID_P_INI, g_hInst, NULL);
        CreateWindow("BUTTON", "PortMon", WS_CHILD | WS_VISIBLE,
            280, 68, 70, 23, hWnd, (HMENU)ID_P_PM, g_hInst, NULL);
        CreateWindow("BUTTON", "Note+Open", WS_CHILD | WS_VISIBLE,
            354, 68, 80, 23, hWnd, (HMENU)ID_P_NOTE, g_hInst, NULL);
        CreateWindow("BUTTON", "Set Key", WS_CHILD | WS_VISIBLE,
            438, 68, 62, 23, hWnd, (HMENU)ID_SETKEY, g_hInst, NULL);
        CreateWindow("BUTTON", "Clr", WS_CHILD | WS_VISIBLE,
            504, 68, 36, 23, hWnd, (HMENU)ID_CLEAR, g_hInst, NULL);
        g_hOut = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            10, 96, 530, 210, hWnd, (HMENU)ID_OUTPUT, g_hInst, NULL);

        if (g_hFontUI) SendMessage(g_hPrompt, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        if (g_hFontFixed) SendMessage(g_hOut, WM_SETFONT, (WPARAM)g_hFontFixed, FALSE);

        load_key_from_dos_env();
        log_append("AGENT92 READY",
            "Tools: list_dir, read_ini, edit_notepad [MB_YESNO], launch_exe [MB_YESNO], read_portmon.\r\n"
            "Direct TLS 1.3 -> generativelanguage.googleapis.com:443.");
        set_status("Ready | Write/exec tools strictly gated by MB_YESNO");
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_RUN:
            GetWindowText(g_hPrompt, g_prompt_buf, sizeof(g_prompt_buf));
            trim_crlf_near(g_prompt_buf);
            run_agent(g_prompt_buf);
            break;
        case ID_P_DIR:
            SetWindowText(g_hPrompt, "Use list_dir on C:\\WINDOWS\\ and summarize the top files.");
            run_agent("Use list_dir on C:\\WINDOWS\\ and summarize the top files.");
            break;
        case ID_P_INI:
            SetWindowText(g_hPrompt, "Use read_ini on WIN.INI section windows key load.");
            run_agent("Use read_ini on WIN.INI section windows key load.");
            break;
        case ID_P_PM:
            SetWindowText(g_hPrompt, "Use read_portmon to report Ring-0 PORTMON.386 status.");
            run_agent("Use read_portmon to report Ring-0 PORTMON.386 status.");
            break;
        case ID_P_NOTE:
            SetWindowText(g_hPrompt, "Use edit_notepad to write a greeting to C:\\TMP\\AGENT92.TXT and open it.");
            run_agent("Use edit_notepad to write a greeting to C:\\TMP\\AGENT92.TXT and open it.");
            break;
        case ID_SETKEY:
            open_key_dialog();
            break;
        case ID_CLEAR:
            lpClr = (char FAR *)GlobalLock(g_hDisp);
            if (lpClr) { lpClr[0] = 0; GlobalUnlock(g_hDisp); }
            SetWindowText(g_hOut, "");
            set_status("Transcript cleared");
            break;
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cw = rc.right - rc.left;
        ch = rc.bottom - rc.top;
        br = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &rc, br);
        DeleteObject(br);

        r.left = 0; r.top = 0; r.right = cw; r.bottom = 30;
        br = CreateSolidBrush(RGB(64, 0, 128));
        FillRect(hdc, &r, br);
        DeleteObject(br);
        SetBkMode(hdc, TRANSPARENT);
        old_f = (HFONT)SelectObject(hdc, g_hFontUI);
        SetTextColor(hdc, RGB(255, 255, 255));
        TextOut(hdc, 10, 7, "AGENT92 - Direct Gemini Tool Agent (TLS 1.3)", 44);
        SetTextColor(hdc, RGB(255, 230, 140));
        TextOut(hdc, cw - 126, 7, g_key_badge, lstrlen(g_key_badge));

        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 10, 43, "Goal:", 5);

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
        memset(g_api_key, 0, sizeof(g_api_key));
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hConv) GlobalFree(g_hConv);
        if (g_hDisp) GlobalFree(g_hDisp);
        if (g_hReq) GlobalFree(g_hReq);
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
        wc.lpszClassName = "Agent92MainWnd";
        if (!RegisterClass(&wc)) return 0;

        wc.lpfnWndProc = KeyDlgProc;
        wc.hIcon = NULL;
        wc.lpszClassName = "Agent92KeyDlg";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("Agent92MainWnd", "AGENT92 - Gemini Tool Agent (Win3.1)",
        WS_OVERLAPPEDWINDOW,
        32, 24, 560, 368,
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
