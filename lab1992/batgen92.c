#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * BATGEN92.EXE - Natural-Language DOS 5.0 .BAT Generator over Direct TLS 1.3
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Calls generativelanguage.googleapis.com:443 directly over tls92 to generate
 * DOS 5.0 batch scripts, lets the user preview/edit the script, strictly
 * confirms via MessageBox(..., MB_YESNO) before saving/running in C:\TMP\,
 * executes via wrapper C:\TMP\RUNGEN92.BAT, and captures stdout into UI.
 */

#define ID_PROMPT      401
#define ID_GEN         402
#define ID_RUN         403
#define ID_SAVE        404
#define ID_SETKEY      405
#define ID_NAME        406
#define ID_SCRIPT      407
#define ID_OUTPUT      408

#define ID_DLG_EDIT    501
#define ID_DLG_OK      502
#define ID_DLG_CLR     503
#define ID_DLG_CANCEL  504

#define IDT_POLL_OUT   1

#define GEM_HOST       "generativelanguage.googleapis.com"
#define GEM_PORT       443
#define GEM_PATH       "/v1beta/models/gemini-3.8-flash:generateContent"
#define GEM_MAX_KEY    160
#define GEM_MAX_PROMPT 512
#define GEM_RAW_CAP    24576UL
#define GEM_BODY_CAP   16384UL
#define GEM_DISP_CAP   16384UL
#define GEM_REQ_CAP    4096UL

#define BAT_DIR        "C:\\TMP\\"
#define WRAP_BAT_PATH  "C:\\TMP\\RUNGEN92.BAT"
#define OUT_FILE_PATH  "C:\\TMP\\GEN92.OUT"
#define DONE_FILE_PATH "C:\\TMP\\GEN92.DON"

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hPrompt;
static HWND      g_hName;
static HWND      g_hScript;
static HWND      g_hOut;
static HWND      g_hKeyDlg;
static HWND      g_hKeyEdit;
static HFONT     g_hFontUI;
static HFONT     g_hFontFixed;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;

static char      g_api_key[GEM_MAX_KEY];
static char      g_prompt_buf[GEM_MAX_PROMPT];
static char      g_near_chunk[1024];
static char      g_status[144];
static char      g_key_badge[40];
static char      g_bat_name[32];

static int       g_busy = 0;
static int       g_waiting_run = 0;
static int       g_poll_ticks = 0;
static int       g_last_http = 0;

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
    if (val == 0) { far_append_ch(dst, pos, cap, '0'); return; }
    n = 0;
    while (val > 0 && n < 15) { tmp[n++] = (char)('0' + (val % 10)); val /= 10; }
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
    if (!env) { update_key_badge(); return; }
    tlen = lstrlen(target);
    p = env;
    while (*p != 0) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || to_lower_ch(p[i]) != to_lower_ch(target[i])) {
                match = 0; break;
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
        } else far_append_ch(dst, pos, cap, (char)ch);
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static void decode_json_string(const char FAR *json, unsigned long jlen, unsigned long pos,
                               char FAR *out, unsigned long out_cap) {
    unsigned long opos;
    unsigned char b0;
    char esc;
    opos = 0; out[0] = 0;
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
            else if (esc == 'u' && pos + 4 <= jlen) { pos += 4; far_append_ch(out, &opos, out_cap, '?'); }
            else far_append_ch(out, &opos, out_cap, esc);
        } else if (b0 < 0x80) {
            pos++;
            if (b0 == '\n') far_append_cstr(out, &opos, out_cap, "\r\n");
            else if (b0 != '\r') far_append_ch(out, &opos, out_cap, (char)b0);
        } else { pos++; far_append_ch(out, &opos, out_cap, '?'); }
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
    depth = 0; sdepth = -1; in_scope = scope_key ? 0 : 1; p = 0;
    while (p < jlen) {
        c = json[p];
        if (c == '{' || c == '[') { depth++; p++; }
        else if (c == '}' || c == ']') {
            if (scope_key && in_scope && depth <= sdepth) { in_scope = 0; sdepth = -1; }
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++; ks = p;
            while (p < jlen) {
                if (json[p] == '\\' && p + 1 < jlen) p += 2;
                else if (json[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < jlen) p++;
            skip_json_ws(json, jlen, &p);
            if (p < jlen && json[p] == ':') {
                p++; skip_json_ws(json, jlen, &p);
                if (scope_key && !in_scope && kl == (unsigned long)slen &&
                    far_ieq_n(json + ks, scope_key, slen)) {
                    in_scope = 1; sdepth = depth; continue;
                }
                if (in_scope && kl == (unsigned long)tlen &&
                    far_ieq_n(json + ks, target_key, tlen) &&
                    p < jlen && json[p] == '"') {
                    decode_json_string(json, jlen, p + 1, out, out_cap);
                    return 1;
                }
            }
        } else p++;
    }
    return 0;
}

static unsigned long find_hdr_end(const char FAR *raw, unsigned long len, unsigned long *hdr_skip) {
    unsigned long i;
    for (i = 0; i + 3 < len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            *hdr_skip = 4; return i;
        }
    }
    for (i = 0; i + 1 < len; i++) {
        if (raw[i] == '\n' && raw[i + 1] == '\n') { *hdr_skip = 2; return i; }
    }
    *hdr_skip = 0; return len;
}

static int parse_http_status(const char FAR *raw, unsigned long hdr_end) {
    unsigned long i;
    int code;
    i = 0;
    while (i < hdr_end && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') i++;
    while (i < hdr_end && raw[i] == ' ') i++;
    code = 0;
    while (i < hdr_end && raw[i] >= '0' && raw[i] <= '9') { code = code * 10 + (raw[i] - '0'); i++; }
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
    *found = 0; ls = 0;
    while (ls < hdr_end) {
        if (ls + 15 <= hdr_end && far_ieq_n(raw + ls, "content-length:", 15)) {
            v = ls + 15;
            while (v < hdr_end && (raw[v] == ' ' || raw[v] == '\t')) v++;
            cl = 0;
            while (v < hdr_end && raw[v] >= '0' && raw[v] <= '9') {
                cl = cl * 10 + (unsigned long)(raw[v] - '0'); v++;
            }
            *found = 1; return cl;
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
        csz = 0; d = hex_val(src[p]); if (d < 0) return 0;
        while (p < len) { d = hex_val(src[p]); if (d < 0) break; csz = (csz << 4) | (unsigned long)d; p++; }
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
    p = 0; out = 0;
    while (p < slen) {
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) p++;
        if (p >= slen) break;
        csz = 0; d = hex_val(src[p]); if (d < 0) break;
        while (p < slen) { d = hex_val(src[p]); if (d < 0) break; csz = (csz << 4) | (unsigned long)d; p++; }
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

/* Strip leading/trailing markdown ``` code fences if present */
static void strip_fences_far(char FAR *buf) {
    unsigned long len;
    unsigned long start;
    unsigned long end;
    unsigned long i;

    start = 0;
    while (buf[start] == ' ' || buf[start] == '\t' || buf[start] == '\r' || buf[start] == '\n') {
        start++;
    }
    if (buf[start] == '`' && buf[start + 1] == '`' && buf[start + 2] == '`') {
        start += 3;
        while (buf[start] != 0 && buf[start] != '\n') start++;
        if (buf[start] == '\n') start++;
    }
    len = far_strlen(buf);
    end = len;
    while (end > start && (buf[end - 1] == ' ' || buf[end - 1] == '\t' ||
           buf[end - 1] == '\r' || buf[end - 1] == '\n')) {
        end--;
    }
    if (end >= start + 3 && buf[end - 1] == '`' && buf[end - 2] == '`' && buf[end - 3] == '`') {
        end -= 3;
        while (end > start && (buf[end - 1] == '\r' || buf[end - 1] == '\n')) end--;
    }
    for (i = 0; start + i < end; i++) {
        buf[i] = buf[start + i];
    }
    buf[i] = 0;
}

static void sanitize_bat_name(const char *in, char *out, int cap) {
    int i;
    int j;
    char c;
    j = 0;
    for (i = 0; in[i] != 0 && j < 8 && j < cap - 5; i++) {
        c = in[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') {
            out[j++] = (char)((c >= 'a' && c <= 'z') ? (c - 32) : c);
        } else if (c == '.') {
            break;
        }
    }
    if (j == 0) {
        lstrcpy(out, "GEN92.BAT");
        return;
    }
    out[j] = 0;
    lstrcat(out, ".BAT");
}

static void generate_bat(const char *prompt_text) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char FAR *lpReq;
    char FAR *lpRaw;
    char FAR *lpBody;
    char FAR *lpDisp;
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

    if (g_busy || !prompt_text || prompt_text[0] == 0) return;
    g_busy = 1;
    tls = NULL;
    tcp.open = 0;
    set_status("Generating DOS 5.0 .BAT via Gemini TLS 1.3...");
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));

    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur); g_busy = 0;
        wsprintf(msg_buf, "DNS failed: %s", (LPSTR)net92_last_err());
        set_status(msg_buf); SetWindowText(g_hOut, msg_buf);
        return;
    }
    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) {
        SetCursor(old_cur); g_busy = 0;
        wsprintf(msg_buf, "TCP failed: %s", (LPSTR)net92_last_err());
        set_status(msg_buf); SetWindowText(g_hOut, msg_buf);
        return;
    }
    r = tls92_connect(&tls, gem_tls_send_cb, gem_tls_recv_cb, &tcp, GEM_HOST);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        SetCursor(old_cur); g_busy = 0;
        wsprintf(msg_buf, "TLS failed: %s", (LPSTR)tls92_last_err(tls));
        if (tls) tls92_close(tls);
        set_status(msg_buf); SetWindowText(g_hOut, msg_buf);
        return;
    }

    lpReq = (char FAR *)GlobalLock(g_hReq);
    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    lpBody = (char FAR *)GlobalLock(g_hBody);
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpReq || !lpRaw || !lpBody || !lpDisp) {
        if (lpReq) GlobalUnlock(g_hReq);
        if (lpRaw) GlobalUnlock(g_hRaw);
        if (lpBody) GlobalUnlock(g_hBody);
        if (lpDisp) GlobalUnlock(g_hDisp);
        tls92_close(tls); net92_tcp_close(&tcp);
        SetCursor(old_cur); g_busy = 0;
        return;
    }

    body_pos = 0;
    lpBody[0] = 0;
    far_append_cstr(lpBody, &body_pos, GEM_BODY_CAP,
        "{\"contents\":[{\"parts\":[{\"text\":\"Write a short, safe MS-DOS 5.0 .BAT script. "
        "Rules: output ONLY raw batch commands starting with @echo off. NO markdown, NO explanations, "
        "NO destructive commands (no format/deltree/fdisk). Use only DOS 5.0 commands (echo, dir, ver, mem, type, set, if, for). "
        "Task: ");
    json_append_escaped(lpBody, &body_pos, GEM_BODY_CAP, prompt_text);
    far_append_cstr(lpBody, &body_pos, GEM_BODY_CAP, "\"}]}]}");

    req_pos = 0; lpReq[0] = 0;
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
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "User-Agent: BatGen92/1.0 (Win31)\r\nConnection: close\r\n\r\n");

    sent = 0; r = 0;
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
    for (i = 0; i < req_pos; i++) lpReq[i] = 0;

    total = 0; lpRaw[0] = 0; got_hdr = 0; is_chunked = 0; has_cl = 0; clen = 0; hdr_end = 0; hdr_skip = 0;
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
            } else break;
        }
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    g_busy = 0;

    if (total == 0) {
        GlobalUnlock(g_hReq); GlobalUnlock(g_hRaw); GlobalUnlock(g_hBody); GlobalUnlock(g_hDisp);
        set_status("TLS recv empty"); return;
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

    lpDisp[0] = 0;
    if (st == 200) {
        ok_text = json_find_str(lpBody, body_len, "candidates", "text", lpDisp, GEM_DISP_CAP);
        if (!ok_text) ok_text = json_find_str(lpBody, body_len, NULL, "text", lpDisp, GEM_DISP_CAP);
        strip_fences_far(lpDisp);
        scrub_key_in_far(lpDisp, GEM_DISP_CAP);
        SetWindowText(g_hScript, (LPCSTR)lpDisp);
        wsprintf(msg_buf, "Generated .BAT (HTTP 200, %luB) — Review before Save/Run!", far_strlen(lpDisp));
    } else {
        ok_text = json_find_str(lpBody, body_len, "error", "message", lpDisp, GEM_DISP_CAP);
        if (ok_text) SetWindowText(g_hOut, (LPCSTR)lpDisp);
        wsprintf(msg_buf, "Gemini HTTP %d error", st);
    }
    set_status(msg_buf);

    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    GlobalUnlock(g_hBody);
    GlobalUnlock(g_hDisp);
}

static int save_script_to_tmp(int do_run) {
    char raw_name[32];
    char full_path[64];
    char msg[192];
    char wrap[192];
    char cmd[128];
    char FAR *lpBuf;
    unsigned long slen;
    unsigned long off;
    unsigned int chunk;
    unsigned long i;
    HFILE hf;
    UINT rc;
    int ans;

    GetWindowText(g_hName, raw_name, sizeof(raw_name));
    sanitize_bat_name(raw_name, g_bat_name, sizeof(g_bat_name));
    SetWindowText(g_hName, g_bat_name);
    wsprintf(full_path, BAT_DIR "%s", (LPSTR)g_bat_name);

    if (do_run) {
        wsprintf(msg, "Save AND EXECUTE this DOS 5.0 batch script?\r\n\r\n%s\r\n\r\nOutput will be captured to " OUT_FILE_PATH,
                 (LPSTR)full_path);
    } else {
        wsprintf(msg, "Save script to %s ?", (LPSTR)full_path);
    }
    ans = MessageBox(g_hWnd, msg, "BATGEN92 - Confirm", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
    if (ans != IDYES) {
        set_status("Cancelled by user");
        return 0;
    }

    lpBuf = (char FAR *)GlobalLock(g_hDisp);
    if (!lpBuf) return 0;
    slen = (unsigned long)GetWindowText(g_hScript, (LPSTR)lpBuf, (int)(GEM_DISP_CAP - 1));
    lpBuf[slen] = 0;

    hf = _lcreat(full_path, 0);
    if (hf == HFILE_ERROR) {
        GlobalUnlock(g_hDisp);
        wsprintf(msg, "Failed to save %s", (LPSTR)full_path);
        set_status(msg);
        return 0;
    }
    off = 0;
    while (off < slen) {
        chunk = (unsigned int)((slen - off > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (slen - off));
        for (i = 0; i < chunk; i++) g_near_chunk[i] = lpBuf[off + i];
        _lwrite(hf, g_near_chunk, chunk);
        off += chunk;
    }
    _lwrite(hf, "\r\n", 2);
    _lclose(hf);
    GlobalUnlock(g_hDisp);

    if (!do_run) {
        wsprintf(msg, "Saved %luB -> %s", slen, (LPSTR)full_path);
        set_status(msg);
        return 1;
    }

    /* Clear previous output/sentinel and write wrapper .BAT for reliable redirection */
    remove(OUT_FILE_PATH);
    remove(DONE_FILE_PATH);
    hf = _lcreat(WRAP_BAT_PATH, 0);
    if (hf == HFILE_ERROR) {
        set_status("Failed to create wrapper " WRAP_BAT_PATH);
        return 0;
    }
    wsprintf(wrap, "@echo off\r\ncall %s > %s\r\necho DONE > %s\r\n",
             (LPSTR)full_path, (LPSTR)OUT_FILE_PATH, (LPSTR)DONE_FILE_PATH);
    _lwrite(hf, wrap, (UINT)lstrlen(wrap));
    _lclose(hf);

    wsprintf(cmd, "COMMAND.COM /C %s", (LPSTR)WRAP_BAT_PATH);
    rc = WinExec(cmd, SW_SHOWMINNOACTIVE);
    if (rc < 32) {
        wsprintf(msg, "WinExec failed (rc=%u)", rc);
        set_status(msg);
        return 0;
    }
    g_waiting_run = 1;
    g_poll_ticks = 0;
    SetWindowText(g_hOut, "Running batch script in C:\\TMP\\ ... capturing output...");
    wsprintf(msg, "Running %s (capturing stdout)...", (LPSTR)full_path);
    set_status(msg);
    SetTimer(g_hWnd, IDT_POLL_OUT, 400, NULL);
    return 1;
}

static void read_captured_output(void) {
    HFILE hf;
    char FAR *lpDisp;
    unsigned long total;
    unsigned long i;
    int nr;
    char msg[128];

    hf = _lopen(OUT_FILE_PATH, OF_READ);
    if (hf == HFILE_ERROR) {
        SetWindowText(g_hOut, "(Batch finished; no output file produced.)");
        set_status("Batch finished (no output)");
        return;
    }
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpDisp) { _lclose(hf); return; }
    total = 0;
    while (total + 1 < GEM_DISP_CAP) {
        nr = _lread(hf, g_near_chunk, (UINT)((GEM_DISP_CAP - 1 - total > sizeof(g_near_chunk)) ?
                                             sizeof(g_near_chunk) : (GEM_DISP_CAP - 1 - total)));
        if (nr <= 0) break;
        for (i = 0; i < (unsigned long)nr; i++) lpDisp[total + i] = g_near_chunk[i];
        total += (unsigned long)nr;
    }
    lpDisp[total] = 0;
    _lclose(hf);
    SetWindowText(g_hOut, (LPCSTR)lpDisp);
    GlobalUnlock(g_hDisp);
    wsprintf(msg, "Captured %luB from " OUT_FILE_PATH, total);
    set_status(msg);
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
            set_status(lstrlen(g_api_key) > 0 ? "API key set in memory" : "API key cleared");
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            update_key_badge();
            set_status("API key cleared");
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
        g_hKeyDlg = NULL; g_hKeyEdit = NULL;
        EnableWindow(g_hWnd, TRUE); SetActiveWindow(g_hWnd);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_key_dialog(void) {
    RECT rc;
    int dx;
    int dy;
    if (g_hKeyDlg) { SetActiveWindow(g_hKeyDlg); return; }
    GetWindowRect(g_hWnd, &rc);
    dx = rc.left + 70; dy = rc.top + 70;
    if (dx < 0) dx = 20;
    if (dy < 0) dy = 20;
    g_hKeyDlg = CreateWindow("BatGenKeyDlg", "Set Gemini API Key",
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
    int pane;
    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 360) cw = 360;
    if (ch < 260) ch = 260;
    if (g_hPrompt) MoveWindow(g_hPrompt, 54, 38, cw - 64, 22, TRUE);
    pane = (ch - 144) / 2;
    if (pane < 50) pane = 50;
    if (g_hScript) MoveWindow(g_hScript, 10, 104, cw - 20, pane, TRUE);
    if (g_hOut) MoveWindow(g_hOut, 10, 118 + pane, cw - 20, pane, TRUE);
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
    HFILE hf;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = GetStockObject(SYSTEM_FONT);
        g_hFontFixed = GetStockObject(SYSTEM_FIXED_FONT);
        g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
        g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
        g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
        g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);

        g_hPrompt = CreateWindow("EDIT", "Show DOS version, memory summary, and files in C:\\TMP\\",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            54, 38, 470, 22, hWnd, (HMENU)ID_PROMPT, g_hInst, NULL);
        CreateWindow("BUTTON", "Generate", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            10, 66, 76, 23, hWnd, (HMENU)ID_GEN, g_hInst, NULL);
        CreateWindow("BUTTON", "Save", WS_CHILD | WS_VISIBLE,
            90, 66, 54, 23, hWnd, (HMENU)ID_SAVE, g_hInst, NULL);
        CreateWindow("BUTTON", "Save & Run", WS_CHILD | WS_VISIBLE,
            148, 66, 86, 23, hWnd, (HMENU)ID_RUN, g_hInst, NULL);
        CreateWindow("BUTTON", "Set Key", WS_CHILD | WS_VISIBLE,
            238, 66, 66, 23, hWnd, (HMENU)ID_SETKEY, g_hInst, NULL);
        g_hName = CreateWindow("EDIT", "GEN92.BAT",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_UPPERCASE,
            356, 66, 98, 22, hWnd, (HMENU)ID_NAME, g_hInst, NULL);

        g_hScript = CreateWindow("EDIT", "@echo off\r\nver\r\ndir C:\\TMP\r\n",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL,
            10, 104, 514, 90, hWnd, (HMENU)ID_SCRIPT, g_hInst, NULL);
        g_hOut = CreateWindow("EDIT", "Preview the .BAT above, then click Save & Run (confirmed via MB_YESNO).",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            10, 208, 514, 90, hWnd, (HMENU)ID_OUTPUT, g_hInst, NULL);

        if (g_hFontUI) {
            SendMessage(g_hPrompt, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hName, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }
        if (g_hFontFixed) {
            SendMessage(g_hScript, WM_SETFONT, (WPARAM)g_hFontFixed, FALSE);
            SendMessage(g_hOut, WM_SETFONT, (WPARAM)g_hFontFixed, FALSE);
        }
        load_key_from_dos_env();
        set_status("Ready | Confirms via MB_YESNO before save/run in C:\\TMP\\");
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_TIMER:
        if (wParam == IDT_POLL_OUT && g_waiting_run) {
            g_poll_ticks++;
            hf = _lopen(DONE_FILE_PATH, OF_READ);
            if (hf != HFILE_ERROR) {
                _lclose(hf);
                KillTimer(hWnd, IDT_POLL_OUT);
                g_waiting_run = 0;
                read_captured_output();
            } else if (g_poll_ticks > 30) {
                KillTimer(hWnd, IDT_POLL_OUT);
                g_waiting_run = 0;
                read_captured_output();
            }
        }
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_GEN:
            GetWindowText(g_hPrompt, g_prompt_buf, sizeof(g_prompt_buf));
            trim_crlf_near(g_prompt_buf);
            generate_bat(g_prompt_buf);
            break;
        case ID_SAVE:
            save_script_to_tmp(0);
            break;
        case ID_RUN:
            save_script_to_tmp(1);
            break;
        case ID_SETKEY:
            open_key_dialog();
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
        br = CreateSolidBrush(RGB(128, 64, 0));
        FillRect(hdc, &r, br);
        DeleteObject(br);
        SetBkMode(hdc, TRANSPARENT);
        old_f = (HFONT)SelectObject(hdc, g_hFontUI);
        SetTextColor(hdc, RGB(255, 255, 255));
        TextOut(hdc, 10, 7, "BATGEN92 - DOS 5.0 Batch Generator (TLS 1.3)", 44);
        SetTextColor(hdc, RGB(255, 230, 140));
        TextOut(hdc, cw - 126, 7, g_key_badge, lstrlen(g_key_badge));

        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 10, 41, "Task:", 5);
        TextOut(hdc, 314, 69, "File:", 5);
        TextOut(hdc, 10, 89, "Script preview (editable, saved in C:\\TMP\\):", 44);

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
        KillTimer(hWnd, IDT_POLL_OUT);
        memset(g_api_key, 0, sizeof(g_api_key));
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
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
        wc.lpszClassName = "BatGenMainWnd";
        if (!RegisterClass(&wc)) return 0;

        wc.lpfnWndProc = KeyDlgProc;
        wc.hIcon = NULL;
        wc.lpszClassName = "BatGenKeyDlg";
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow("BatGenMainWnd", "BATGEN92 - DOS 5.0 Batch Generator",
        WS_OVERLAPPEDWINDOW,
        50, 40, 548, 356,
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
