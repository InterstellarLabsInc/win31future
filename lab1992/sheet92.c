#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * SHEET92.EXE - Win16 AI Spreadsheet with 256-color Bar Chart & =AI("...")
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - 10 x 20 grid (A1..J20)
 *   - Formulas: =SUM(r1:r2), =AVG(r1:r2), =MIN(r1:r2), =MAX(r1:r2),
 *               =COUNT(r1:r2), arithmetic (+ - * / parens, cell refs),
 *               and =AI("prompt") over direct TLS 1.3 Gemini API.
 *   - Exact fixed-point long math (scale 100 = 2 decimal places).
 *   - Live 256-color beveled bar chart pane for selected column/range.
 *   - CSV save/load (C:\TMP\SHEET92.CSV).
 *   - Reads GEMINI_API_KEY via GetDOSEnvironment() or masked ES_PASSWORD dialog.
 */

#define COLS          10
#define ROWS          20
#define MAX_CELL_TEXT 64
#define MAX_DISP_TEXT 40

#define ID_FORMULA    101
#define ID_BTN_SET    102
#define ID_BTN_RECALC 103
#define ID_BTN_AI     104
#define ID_BTN_SAVE   105
#define ID_BTN_LOAD   106
#define ID_BTN_DEMO   107
#define ID_BTN_KEY    108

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
#define CSV_PATH      "C:\\TMP\\SHEET92.CSV"

#define CELL_EMPTY    0
#define CELL_NUM      1
#define CELL_TEXT     2
#define CELL_ERR      3

#define HDR_W         32
#define COL_W         56
#define ROW_H         18
#define GRID_X        8
#define GRID_Y        56
#define CHART_W       176

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hFormula;
static HWND      g_hKeyDlg;
static HWND      g_hKeyEdit;
static HFONT     g_hFontUI;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;
static HGLOBAL   g_hGrid;

typedef struct {
    char raw[MAX_CELL_TEXT];
    char disp[MAX_DISP_TEXT];
    long val;     /* scaled by 100 */
    int  kind;    /* CELL_* */
} CELL;

static char      g_api_key[GEM_MAX_KEY];
static char      g_near_chunk[768];
static char      g_status[160];
static char      g_key_badge[32];

static int       g_cur_c = 1;
static int       g_cur_r = 1;
static int       g_scroll_c = 0;
static int       g_scroll_r = 0;
static int       g_chart_col = 3; /* D by default (Total) */
static int       g_eval_depth = 0;

/* Parser state */
static const char FAR *g_px;
static int       g_perr;

static char to_lower_ch(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static char to_upper_ch(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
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

static void trim_crlf(char *s) {
    int n;
    n = lstrlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = 0;
    }
}

static void update_key_badge(void) {
    int klen;
    klen = lstrlen(g_api_key);
    if (klen > 0) {
        wsprintf(g_key_badge, "Key: SET (%d)", klen);
    } else {
        lstrcpy(g_key_badge, "Key: NONE");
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
            while (*p != 0 && vlen < GEM_MAX_KEY - 1) {
                g_api_key[vlen++] = *p++;
            }
            g_api_key[vlen] = 0;
            trim_crlf(g_api_key);
            break;
        }
        while (*p != 0) {
            p++;
        }
        p++;
    }
    update_key_badge();
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, FALSE);
        UpdateWindow(g_hWnd);
    }
}

/* TLS adapter */
static int s92_tls_send_cb(void *io, const unsigned char *buf, unsigned int len) {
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

static int s92_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms) {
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

static void skip_json_ws(const char FAR *j, unsigned long jlen, unsigned long *p) {
    while (*p < jlen && (j[*p] == ' ' || j[*p] == '\t' || j[*p] == '\r' || j[*p] == '\n')) {
        (*p)++;
    }
}

static void decode_json_str(const char FAR *j, unsigned long jlen, unsigned long pos,
                            char FAR *out, unsigned long cap) {
    unsigned long o;
    unsigned char b;
    char e;
    o = 0;
    out[0] = 0;
    while (pos < jlen) {
        b = (unsigned char)j[pos++];
        if (b == '"') break;
        if (b == '\\' && pos < jlen) {
            e = j[pos++];
            if (e == 'n' || e == 'r') far_append_ch(out, &o, cap, ' ');
            else if (e == 't') far_append_ch(out, &o, cap, ' ');
            else if (e == 'u' && pos + 4 <= jlen) {
                pos += 4;
                far_append_ch(out, &o, cap, '?');
            } else far_append_ch(out, &o, cap, e);
        } else if (b >= 0x20 && b <= 0x7E) {
            far_append_ch(out, &o, cap, (char)b);
        } else if (b == '\n' || b == '\r') {
            far_append_ch(out, &o, cap, ' ');
        }
    }
    out[o] = 0;
}

static int json_find_str(const char FAR *j, unsigned long jlen,
                         const char *scope_key, const char *target_key,
                         char FAR *out, unsigned long cap) {
    unsigned long p, ks, kl;
    unsigned int slen, tlen;
    int depth, sdepth, in_scope;
    char c;

    slen = scope_key ? (unsigned int)lstrlen(scope_key) : 0;
    tlen = (unsigned int)lstrlen(target_key);
    depth = 0;
    sdepth = -1;
    in_scope = scope_key ? 0 : 1;
    p = 0;
    while (p < jlen) {
        c = j[p];
        if (c == '{' || c == '[') { depth++; p++; }
        else if (c == '}' || c == ']') {
            if (scope_key && in_scope && depth <= sdepth) { in_scope = 0; sdepth = -1; }
            if (depth > 0) depth--;
            p++;
        } else if (c == '"') {
            p++;
            ks = p;
            while (p < jlen) {
                if (j[p] == '\\' && p + 1 < jlen) p += 2;
                else if (j[p] == '"') break;
                else p++;
            }
            kl = p - ks;
            if (p < jlen) p++;
            skip_json_ws(j, jlen, &p);
            if (p < jlen && j[p] == ':') {
                p++;
                skip_json_ws(j, jlen, &p);
                if (scope_key && !in_scope && kl == (unsigned long)slen && far_ieq_n(j + ks, scope_key, slen)) {
                    in_scope = 1;
                    sdepth = depth;
                    continue;
                }
                if (in_scope && kl == (unsigned long)tlen && far_ieq_n(j + ks, target_key, tlen) &&
                    p < jlen && j[p] == '"') {
                    decode_json_str(j, jlen, p + 1, out, cap);
                    return 1;
                }
            }
        } else {
            p++;
        }
    }
    return 0;
}

static unsigned long find_hdr_end(const char FAR *raw, unsigned long len, unsigned long *skip) {
    unsigned long i;
    for (i = 0; i + 3 < len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            *skip = 4; return i;
        }
    }
    for (i = 0; i + 1 < len; i++) {
        if (raw[i] == '\n' && raw[i + 1] == '\n') {
            *skip = 2; return i;
        }
    }
    *skip = 0;
    return len;
}

static int parse_http_status(const char FAR *raw, unsigned long hend) {
    unsigned long i;
    int code;
    i = 0;
    while (i < hend && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') i++;
    while (i < hend && raw[i] == ' ') i++;
    code = 0;
    while (i < hend && raw[i] >= '0' && raw[i] <= '9') {
        code = code * 10 + (raw[i] - '0');
        i++;
    }
    return code;
}

static int header_is_chunked(const char FAR *raw, unsigned long hend) {
    unsigned long ls, v, i;
    ls = 0;
    while (ls < hend) {
        if (ls + 18 <= hend && far_ieq_n(raw + ls, "transfer-encoding:", 18)) {
            v = ls + 18;
            while (v < hend && raw[v] != '\r' && raw[v] != '\n') {
                if (v + 7 <= hend && far_ieq_n(raw + v, "chunked", 7)) return 1;
                v++;
            }
        }
        i = ls;
        while (i < hend && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static unsigned long header_content_length(const char FAR *raw, unsigned long hend, int *found) {
    unsigned long ls, v, i, cl;
    *found = 0;
    ls = 0;
    while (ls < hend) {
        if (ls + 15 <= hend && far_ieq_n(raw + ls, "content-length:", 15)) {
            v = ls + 15;
            while (v < hend && (raw[v] == ' ' || raw[v] == '\t')) v++;
            cl = 0;
            while (v < hend && raw[v] >= '0' && raw[v] <= '9') {
                cl = cl * 10 + (unsigned long)(raw[v] - '0');
                v++;
            }
            *found = 1;
            return cl;
        }
        i = ls;
        while (i < hend && raw[i] != '\n') i++;
        ls = i + 1;
    }
    return 0;
}

static int chunked_done(const char FAR *src, unsigned long len) {
    unsigned long p, csz;
    int d;
    p = 0;
    while (p < len) {
        d = hex_val(src[p]);
        if (d < 0) return 0;
        csz = 0;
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

static unsigned long decode_chunked(const char FAR *src, unsigned long slen, char FAR *dst, unsigned long dcap) {
    unsigned long p, out, csz, i;
    int d;
    p = 0; out = 0;
    while (p < slen) {
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) p++;
        if (p >= slen) break;
        d = hex_val(src[p]);
        if (d < 0) break;
        csz = 0;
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

static int call_gemini_short(const char *prompt, char *out_buf, int out_max) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char FAR *lpReq;
    char FAR *lpRaw;
    char FAR *lpBody;
    char FAR *lpDisp;
    unsigned long req_pos, body_start, body_len, sent, clen, hend, hskip, total, coff, jlen;
    unsigned int to_send;
    int got_hdr, is_chk, has_cl, r, st, ok;
    unsigned int i;

    out_buf[0] = 0;
    if (lstrlen(g_api_key) == 0) {
        lstrcpyn(out_buf, "NO KEY (Click Set Key)", out_max);
        return -1;
    }

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    set_status("TLS 1.3 resolving " GEM_HOST " ...");
    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(out_buf, "DNS err: %s", (LPSTR)net92_last_err());
        return -2;
    }
    set_status("TLS 1.3 connecting :443 ...");
    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(out_buf, "TCP err: %s", (LPSTR)net92_last_err());
        return -3;
    }
    tls = NULL;
    r = tls92_connect(&tls, s92_tls_send_cb, s92_tls_recv_cb, &tcp, GEM_HOST);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        wsprintf(out_buf, "TLS err: %s", (LPSTR)tls92_last_err(tls));
        if (tls) tls92_close(tls);
        return -4;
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
        tls92_close(tls);
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        lstrcpyn(out_buf, "OOM", out_max);
        return -5;
    }

    body_start = 0;
    lpBody[0] = 0;
    far_append_cstr(lpBody, &body_start, GEM_BODY_CAP,
        "{\"contents\":[{\"parts\":[{\"text\":\"Answer very concisely (under 40 chars if possible, no markdown): ");
    json_append_escaped(lpBody, &body_start, GEM_BODY_CAP, prompt);
    far_append_cstr(lpBody, &body_start, GEM_BODY_CAP, "\"}]}]}");
    jlen = body_start;

    req_pos = 0;
    lpReq[0] = 0;
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "POST " GEM_PATH " HTTP/1.1\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Host: " GEM_HOST "\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Content-Type: application/json\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "x-goog-api-key: ");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, g_api_key);
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "\r\nContent-Length: ");
    far_append_ulong(lpReq, &req_pos, GEM_REQ_CAP, jlen);
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n");

    set_status("TLS 1.3 sending =AI() request ...");
    sent = 0; r = 0;
    while (sent < req_pos) {
        to_send = (unsigned int)((req_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (req_pos - sent));
        for (coff = 0; coff < to_send; coff++) g_near_chunk[coff] = lpReq[sent + coff];
        r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
        if (r < 0) break;
        sent += to_send;
    }
    if (r >= 0) {
        sent = 0;
        while (sent < jlen) {
            to_send = (unsigned int)((jlen - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (jlen - sent));
            for (coff = 0; coff < to_send; coff++) g_near_chunk[coff] = lpBody[sent + coff];
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) break;
            sent += to_send;
        }
    }
    /* Wipe key header immediately */
    for (coff = 0; coff < req_pos; coff++) lpReq[coff] = 0;

    total = 0; lpRaw[0] = 0; got_hdr = 0; is_chk = 0; has_cl = 0; clen = 0; hend = 0; hskip = 0;
    if (r >= 0) {
        set_status("TLS 1.3 awaiting Gemini cell value ...");
        while (total + 1 < GEM_RAW_CAP) {
            to_send = (unsigned int)((GEM_RAW_CAP - 1 - total > sizeof(g_near_chunk)) ?
                                     sizeof(g_near_chunk) : (GEM_RAW_CAP - 1 - total));
            r = tls92_recv(tls, (unsigned char *)g_near_chunk, to_send, got_hdr ? 8000 : 18000);
            if (r > 0) {
                far_copy_from_near(lpRaw + total, g_near_chunk, (unsigned long)r);
                total += (unsigned long)r;
                lpRaw[total] = 0;
                if (!got_hdr) {
                    hend = find_hdr_end(lpRaw, total, &hskip);
                    if (hskip > 0) {
                        got_hdr = 1;
                        is_chk = header_is_chunked(lpRaw, hend);
                        clen = header_content_length(lpRaw, hend, &has_cl);
                    }
                }
                if (got_hdr) {
                    body_len = total - (hend + hskip);
                    if (has_cl && body_len >= clen) break;
                    if (is_chk && chunked_done(lpRaw + hend + hskip, body_len)) break;
                }
            } else {
                break;
            }
        }
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);

    ok = 0;
    if (total > 0) {
        hend = find_hdr_end(lpRaw, total, &hskip);
        st = parse_http_status(lpRaw, hend);
        if (hskip > 0) {
            body_start = hend + hskip;
            body_len = total - body_start;
            if (header_is_chunked(lpRaw, hend)) {
                body_len = decode_chunked(lpRaw + body_start, body_len, lpBody, GEM_BODY_CAP);
            } else {
                if (body_len >= GEM_BODY_CAP) body_len = GEM_BODY_CAP - 1;
                for (coff = 0; coff < body_len; coff++) lpBody[coff] = lpRaw[body_start + coff];
                lpBody[body_len] = 0;
            }
        } else {
            body_len = 0;
            lpBody[0] = 0;
        }
        lpDisp[0] = 0;
        if (st == 200) {
            ok = json_find_str(lpBody, body_len, "candidates", "text", lpDisp, GEM_DISP_CAP);
            if (!ok) ok = json_find_str(lpBody, body_len, NULL, "text", lpDisp, GEM_DISP_CAP);
        } else {
            json_find_str(lpBody, body_len, "error", "message", lpDisp, GEM_DISP_CAP);
            if (lpDisp[0] == 0) {
                wsprintf(out_buf, "HTTP %d", st);
            }
        }
        if (lpDisp[0] != 0) {
            for (i = 0; i < (unsigned int)(out_max - 1) && lpDisp[i] != 0; i++) {
                out_buf[i] = lpDisp[i];
            }
            out_buf[i] = 0;
            trim_crlf(out_buf);
        }
    } else {
        lstrcpyn(out_buf, "TLS recv empty", out_max);
    }

    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    GlobalUnlock(g_hBody);
    GlobalUnlock(g_hDisp);
    return ok ? 0 : -6;
}

/* Fixed-point formatting: scale 100 */
static void fmt_fixed(long v, char *out, int out_max) {
    long abs_v;
    long ipart;
    long fpart;
    char tmp[32];
    abs_v = (v < 0) ? -v : v;
    ipart = abs_v / 100L;
    fpart = abs_v % 100L;
    if (fpart == 0) {
        wsprintf(tmp, "%s%ld", (LPSTR)(v < 0 ? "-" : ""), ipart);
    } else if (fpart % 10L == 0) {
        wsprintf(tmp, "%s%ld.%ld", (LPSTR)(v < 0 ? "-" : ""), ipart, fpart / 10L);
    } else {
        wsprintf(tmp, "%s%ld.%02ld", (LPSTR)(v < 0 ? "-" : ""), ipart, fpart);
    }
    lstrcpyn(out, tmp, out_max);
    out[out_max - 1] = 0;
}

static int parse_fixed_str(const char FAR *s, long *out, const char FAR **endp) {
    long sign;
    long ipart;
    long fpart;
    int fdigits;
    int any;

    sign = 1;
    ipart = 0;
    fpart = 0;
    fdigits = 0;
    any = 0;

    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') { s++; }

    while (*s >= '0' && *s <= '9') {
        any = 1;
        ipart = ipart * 10L + (*s - '0');
        s++;
    }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') {
            any = 1;
            if (fdigits == 0) { fpart = (*s - '0') * 10L; fdigits++; }
            else if (fdigits == 1) { fpart += (*s - '0'); fdigits++; }
            s++;
        }
    }
    if (!any) return 0;
    *out = sign * (ipart * 100L + fpart);
    if (endp) *endp = s;
    return 1;
}

static CELL FAR *get_cell(CELL FAR *grid, int c, int r) {
    if (c < 0 || c >= COLS || r < 0 || r >= ROWS) return NULL;
    return &grid[r * COLS + c];
}

static int parse_cell_ref(const char FAR **pp, int *oc, int *orow) {
    const char FAR *p;
    char ch;
    int row;
    p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    ch = to_upper_ch(*p);
    if (ch < 'A' || ch >= 'A' + COLS) return 0;
    *oc = ch - 'A';
    p++;
    if (*p < '0' || *p > '9') return 0;
    row = 0;
    while (*p >= '0' && *p <= '9') {
        row = row * 10 + (*p - '0');
        p++;
    }
    if (row < 1 || row > ROWS) return 0;
    *orow = row - 1;
    *pp = p;
    return 1;
}

static void eval_cell(CELL FAR *grid, int c, int r, int run_ai);
static long parse_expr(CELL FAR *grid);

static long eval_range_func(CELL FAR *grid, const char *fn) {
    int c1, r1, c2, r2, cc, rr, t;
    long sum, mn, mx, cnt;
    CELL FAR *cell;
    int is_sum, is_avg, is_min, is_max, is_cnt;

    while (*g_px == ' ' || *g_px == '\t') g_px++;
    if (*g_px != '(') { g_perr = 1; return 0; }
    g_px++;
    if (!parse_cell_ref(&g_px, &c1, &r1)) { g_perr = 1; return 0; }
    while (*g_px == ' ' || *g_px == '\t') g_px++;
    if (*g_px == ':') {
        g_px++;
        if (!parse_cell_ref(&g_px, &c2, &r2)) { g_perr = 1; return 0; }
    } else {
        c2 = c1; r2 = r1;
    }
    while (*g_px == ' ' || *g_px == '\t') g_px++;
    if (*g_px != ')') { g_perr = 1; return 0; }
    g_px++;

    if (c1 > c2) { t = c1; c1 = c2; c2 = t; }
    if (r1 > r2) { t = r1; r1 = r2; r2 = t; }

    is_sum = (lstrcmpi(fn, "SUM") == 0);
    is_avg = (lstrcmpi(fn, "AVG") == 0);
    is_min = (lstrcmpi(fn, "MIN") == 0);
    is_max = (lstrcmpi(fn, "MAX") == 0);
    is_cnt = (lstrcmpi(fn, "COUNT") == 0);

    sum = 0; cnt = 0; mn = 0; mx = 0;
    for (rr = r1; rr <= r2; rr++) {
        for (cc = c1; cc <= c2; cc++) {
            eval_cell(grid, cc, rr, 0);
            cell = get_cell(grid, cc, rr);
            if (cell && cell->kind == CELL_NUM) {
                if (cnt == 0) { mn = cell->val; mx = cell->val; }
                else {
                    if (cell->val < mn) mn = cell->val;
                    if (cell->val > mx) mx = cell->val;
                }
                sum += cell->val;
                cnt++;
            }
        }
    }
    if (is_cnt) return cnt * 100L;
    if (is_sum) return sum;
    if (is_avg) return (cnt > 0) ? (sum / cnt) : 0;
    if (is_min) return (cnt > 0) ? mn : 0;
    if (is_max) return (cnt > 0) ? mx : 0;
    g_perr = 1;
    return 0;
}

static long parse_primary(CELL FAR *grid) {
    char ident[16];
    int n, c, r;
    long v;
    const char FAR *save;
    const char FAR *endp;
    CELL FAR *cell;

    while (*g_px == ' ' || *g_px == '\t') g_px++;
    if (*g_px == '(') {
        g_px++;
        v = parse_expr(grid);
        while (*g_px == ' ' || *g_px == '\t') g_px++;
        if (*g_px == ')') g_px++;
        else g_perr = 1;
        return v;
    }
    if (*g_px == '-') {
        g_px++;
        return -parse_primary(grid);
    }
    if (*g_px == '+') {
        g_px++;
        return parse_primary(grid);
    }
    if ((*g_px >= '0' && *g_px <= '9') || *g_px == '.') {
        endp = g_px;
        if (parse_fixed_str(g_px, &v, &endp)) {
            g_px = endp;
            return v;
        }
        g_perr = 1;
        return 0;
    }
    if ((*g_px >= 'A' && *g_px <= 'Z') || (*g_px >= 'a' && *g_px <= 'z')) {
        save = g_px;
        n = 0;
        while (((*g_px >= 'A' && *g_px <= 'Z') || (*g_px >= 'a' && *g_px <= 'z')) && n < 15) {
            ident[n++] = to_upper_ch(*g_px++);
        }
        ident[n] = 0;
        while (*g_px == ' ' || *g_px == '\t') g_px++;
        if (*g_px == '(') {
            return eval_range_func(grid, ident);
        }
        g_px = save;
        if (parse_cell_ref(&g_px, &c, &r)) {
            eval_cell(grid, c, r, 0);
            cell = get_cell(grid, c, r);
            if (cell && cell->kind == CELL_NUM) return cell->val;
            return 0;
        }
    }
    g_perr = 1;
    return 0;
}

static long parse_term(CELL FAR *grid) {
    long left, right;
    char op;
    left = parse_primary(grid);
    while (!g_perr) {
        while (*g_px == ' ' || *g_px == '\t') g_px++;
        op = *g_px;
        if (op != '*' && op != '/') break;
        g_px++;
        right = parse_primary(grid);
        if (g_perr) break;
        if (op == '*') {
            left = (left * right) / 100L;
        } else {
            if (right == 0) { g_perr = 2; return 0; }
            left = (left * 100L) / right;
        }
    }
    return left;
}

static long parse_expr(CELL FAR *grid) {
    long left, right;
    char op;
    left = parse_term(grid);
    while (!g_perr) {
        while (*g_px == ' ' || *g_px == '\t') g_px++;
        op = *g_px;
        if (op != '+' && op != '-') break;
        g_px++;
        right = parse_term(grid);
        if (g_perr) break;
        if (op == '+') left += right;
        else left -= right;
    }
    return left;
}

static void eval_cell(CELL FAR *grid, int c, int r, int run_ai) {
    CELL FAR *cell;
    const char FAR *p;
    const char FAR *endp;
    long v;
    char prompt[80];
    char reply[MAX_DISP_TEXT];
    char fbuf[MAX_DISP_TEXT];
    int pi;

    cell = get_cell(grid, c, r);
    if (!cell) return;
    if (cell->raw[0] == 0) {
        cell->kind = CELL_EMPTY;
        cell->val = 0;
        cell->disp[0] = 0;
        return;
    }
    if (cell->raw[0] == '=') {
        /* Check =AI("...") */
        if (far_ieq_n(cell->raw + 1, "AI(", 3)) {
            if (!run_ai) {
                if (cell->disp[0] == 0) lstrcpy(cell->disp, "[AI: click AI]");
                return;
            }
            p = cell->raw + 4;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '"') p++;
            pi = 0;
            while (*p != 0 && *p != '"' && *p != ')' && pi < (int)sizeof(prompt) - 1) {
                prompt[pi++] = *p++;
            }
            prompt[pi] = 0;
            if (call_gemini_short(prompt, reply, sizeof(reply)) == 0) {
                lstrcpyn(cell->disp, reply, MAX_DISP_TEXT);
                cell->disp[MAX_DISP_TEXT - 1] = 0;
                if (parse_fixed_str(cell->disp, &v, &endp) && *endp == 0) {
                    cell->kind = CELL_NUM;
                    cell->val = v;
                } else {
                    cell->kind = CELL_TEXT;
                    cell->val = 0;
                }
                set_status("TLS 1.3 =AI() updated cell from Gemini");
            } else {
                lstrcpyn(cell->disp, reply, MAX_DISP_TEXT);
                cell->disp[MAX_DISP_TEXT - 1] = 0;
                cell->kind = CELL_ERR;
                set_status(reply);
            }
            return;
        }
        if (g_eval_depth > 8) {
            cell->kind = CELL_ERR;
            lstrcpy(cell->disp, "#CIRC!");
            return;
        }
        g_eval_depth++;
        g_px = cell->raw + 1;
        g_perr = 0;
        v = parse_expr(grid);
        g_eval_depth--;
        if (g_perr == 2) {
            cell->kind = CELL_ERR;
            cell->val = 0;
            lstrcpy(cell->disp, "#DIV/0!");
        } else if (g_perr) {
            cell->kind = CELL_ERR;
            cell->val = 0;
            lstrcpy(cell->disp, "#ERR!");
        } else {
            cell->kind = CELL_NUM;
            cell->val = v;
            fmt_fixed(v, fbuf, sizeof(fbuf));
            lstrcpy(cell->disp, fbuf);
        }
        return;
    }
    endp = cell->raw;
    if (parse_fixed_str(cell->raw, &v, &endp)) {
        while (*endp == ' ' || *endp == '\t') endp++;
        if (*endp == 0) {
            cell->kind = CELL_NUM;
            cell->val = v;
            fmt_fixed(v, fbuf, sizeof(fbuf));
            lstrcpy(cell->disp, fbuf);
            return;
        }
    }
    cell->kind = CELL_TEXT;
    cell->val = 0;
    lstrcpyn(cell->disp, cell->raw, MAX_DISP_TEXT);
    cell->disp[MAX_DISP_TEXT - 1] = 0;
}

static void recalc_all(int run_ai) {
    CELL FAR *grid;
    int r, c;
    grid = (CELL FAR *)GlobalLock(g_hGrid);
    if (!grid) return;
    for (r = 0; r < ROWS; r++) {
        for (c = 0; c < COLS; c++) {
            eval_cell(grid, c, r, run_ai);
        }
    }
    GlobalUnlock(g_hGrid);
}

static void set_cell_raw(int c, int r, const char *txt) {
    CELL FAR *grid;
    CELL FAR *cell;
    grid = (CELL FAR *)GlobalLock(g_hGrid);
    if (!grid) return;
    cell = get_cell(grid, c, r);
    if (cell) {
        lstrcpyn(cell->raw, txt, MAX_CELL_TEXT);
        cell->raw[MAX_CELL_TEXT - 1] = 0;
        cell->disp[0] = 0;
    }
    GlobalUnlock(g_hGrid);
}

static void load_demo_sheet(void) {
    CELL FAR *grid;
    int i;
    grid = (CELL FAR *)GlobalLock(g_hGrid);
    if (!grid) return;
    for (i = 0; i < ROWS * COLS; i++) {
        grid[i].raw[0] = 0;
        grid[i].disp[0] = 0;
        grid[i].val = 0;
        grid[i].kind = CELL_EMPTY;
    }
    GlobalUnlock(g_hGrid);

    set_cell_raw(0, 0, "Item");
    set_cell_raw(1, 0, "Q1");
    set_cell_raw(2, 0, "Q2");
    set_cell_raw(3, 0, "Total");
    set_cell_raw(4, 0, "Avg");

    set_cell_raw(0, 1, "386SX");
    set_cell_raw(1, 1, "120");
    set_cell_raw(2, 1, "145");
    set_cell_raw(3, 1, "=SUM(B2:C2)");
    set_cell_raw(4, 1, "=AVG(B2:C2)");

    set_cell_raw(0, 2, "486DX");
    set_cell_raw(1, 2, "85");
    set_cell_raw(2, 2, "160");
    set_cell_raw(3, 2, "=SUM(B3:C3)");
    set_cell_raw(4, 2, "=AVG(B3:C3)");

    set_cell_raw(0, 3, "VGA");
    set_cell_raw(1, 3, "210");
    set_cell_raw(2, 3, "240");
    set_cell_raw(3, 3, "=SUM(B4:C4)");
    set_cell_raw(4, 3, "=AVG(B4:C4)");

    set_cell_raw(0, 4, "SB16");
    set_cell_raw(1, 4, "95");
    set_cell_raw(2, 4, "130");
    set_cell_raw(3, 4, "=SUM(B5:C5)");
    set_cell_raw(4, 4, "=AVG(B5:C5)");

    set_cell_raw(0, 5, "SIMM");
    set_cell_raw(1, 5, "180");
    set_cell_raw(2, 5, "205");
    set_cell_raw(3, 5, "=SUM(B6:C6)");
    set_cell_raw(4, 5, "=AVG(B6:C6)");

    set_cell_raw(0, 7, "SUM");
    set_cell_raw(1, 7, "=SUM(B2:B6)");
    set_cell_raw(2, 7, "=SUM(C2:C6)");
    set_cell_raw(3, 7, "=SUM(D2:D6)");
    set_cell_raw(4, 7, "=MAX(D2:D6)");

    set_cell_raw(0, 8, "MIN");
    set_cell_raw(1, 8, "=MIN(B2:B6)");
    set_cell_raw(2, 8, "=MIN(C2:C6)");
    set_cell_raw(3, 8, "=MIN(D2:D6)");

    set_cell_raw(0, 10, "AI:");
    set_cell_raw(1, 10, "=AI(\"1992 PC trend in 4 words\")");

    g_cur_c = 1;
    g_cur_r = 1;
    g_chart_col = 3;
    recalc_all(0);
    set_status("Demo loaded (try =SUM, =AVG, =A2*2, or =AI(\"...\"))");
}

static void sync_formula_bar(void) {
    CELL FAR *grid;
    CELL FAR *cell;
    char tmp[MAX_CELL_TEXT];
    grid = (CELL FAR *)GlobalLock(g_hGrid);
    if (!grid) return;
    cell = get_cell(grid, g_cur_c, g_cur_r);
    if (cell) {
        lstrcpyn(tmp, cell->raw, MAX_CELL_TEXT);
        tmp[MAX_CELL_TEXT - 1] = 0;
        SetWindowText(g_hFormula, (LPSTR)tmp);
    }
    GlobalUnlock(g_hGrid);
}

static void save_csv(void) {
    HFILE hf;
    CELL FAR *grid;
    CELL FAR *cell;
    char line[MAX_CELL_TEXT + 4];
    int r, c, last_c, n;

    hf = _lcreat(CSV_PATH, 0);
    if (hf == HFILE_ERROR) {
        set_status("Failed to write " CSV_PATH);
        return;
    }
    grid = (CELL FAR *)GlobalLock(g_hGrid);
    if (!grid) {
        _lclose(hf);
        return;
    }
    for (r = 0; r < ROWS; r++) {
        last_c = -1;
        for (c = 0; c < COLS; c++) {
            cell = get_cell(grid, c, r);
            if (cell && cell->raw[0] != 0) last_c = c;
        }
        if (last_c < 0) continue;
        for (c = 0; c <= last_c; c++) {
            cell = get_cell(grid, c, r);
            if (cell && cell->raw[0] != 0) {
                n = 0;
                while (cell->raw[n] != 0 && n < MAX_CELL_TEXT - 1) {
                    line[n] = cell->raw[n];
                    n++;
                }
                _lwrite(hf, line, (UINT)n);
            }
            if (c < last_c) _lwrite(hf, ",", 1);
        }
        _lwrite(hf, "\r\n", 2);
    }
    GlobalUnlock(g_hGrid);
    _lclose(hf);
    set_status("Saved CSV to " CSV_PATH);
}

static void load_csv(void) {
    HFILE hf;
    char buf[2048];
    int n, i, c, r, bi;
    char celltxt[MAX_CELL_TEXT];
    CELL FAR *grid;

    hf = _lopen(CSV_PATH, OF_READ);
    if (hf == HFILE_ERROR) {
        set_status("CSV not found: " CSV_PATH);
        return;
    }
    grid = (CELL FAR *)GlobalLock(g_hGrid);
    if (!grid) { _lclose(hf); return; }
    for (i = 0; i < ROWS * COLS; i++) {
        grid[i].raw[0] = 0;
        grid[i].disp[0] = 0;
        grid[i].val = 0;
        grid[i].kind = CELL_EMPTY;
    }
    GlobalUnlock(g_hGrid);

    n = _lread(hf, buf, sizeof(buf) - 1);
    _lclose(hf);
    if (n <= 0) {
        set_status("CSV empty");
        return;
    }
    buf[n] = 0;
    c = 0; r = 0; bi = 0;
    for (i = 0; i <= n; i++) {
        if (buf[i] == ',' || buf[i] == '\n' || buf[i] == 0) {
            celltxt[bi] = 0;
            trim_crlf(celltxt);
            if (r < ROWS && c < COLS && celltxt[0] != 0) {
                set_cell_raw(c, r, celltxt);
            }
            bi = 0;
            if (buf[i] == ',') c++;
            else if (buf[i] == '\n') { r++; c = 0; }
        } else if (buf[i] != '\r' && bi < MAX_CELL_TEXT - 1) {
            celltxt[bi++] = buf[i];
        }
    }
    recalc_all(0);
    sync_formula_bar();
    set_status("Loaded CSV from " CSV_PATH);
}

static void draw_bevel(HDC hdc, int x, int y, int w, int h, int sunken) {
    HPEN hi, lo, oldp;
    hi = CreatePen(PS_SOLID, 1, sunken ? RGB(128, 128, 128) : RGB(255, 255, 255));
    lo = CreatePen(PS_SOLID, 1, sunken ? RGB(255, 255, 255) : RGB(128, 128, 128));
    oldp = (HPEN)SelectObject(hdc, hi);
    MoveTo(hdc, x, y + h - 1);
    LineTo(hdc, x, y);
    LineTo(hdc, x + w - 1, y);
    SelectObject(hdc, lo);
    LineTo(hdc, x + w - 1, y + h - 1);
    LineTo(hdc, x, y + h - 1);
    SelectObject(hdc, oldp);
    DeleteObject(hi);
    DeleteObject(lo);
}

static void paint_sheet(HDC hdc, RECT *rcClient) {
    static const COLORREF bar_cols[6] = {
        RGB(0, 128, 255), RGB(0, 192, 96), RGB(255, 160, 0),
        RGB(224, 64, 96), RGB(128, 64, 224), RGB(0, 192, 192)
    };
    CELL FAR *grid;
    CELL FAR *cell;
    CELL FAR *lbl;
    HBRUSH br_face, br_hdr, br_wht, br_sel, br_bar, br_bg;
    HPEN pen_grid, oldp;
    HFONT oldf;
    int gw, gh, vis_c, vis_r, c, r, x, y, i;
    int chart_x, chart_y, chart_h, bx, bw, bh, nbars;
    long max_v, vals[6];
    char lbls[6][10];
    char hdr[16];
    char buf[48];
    RECT rc;

    gw = rcClient->right - CHART_W - 20;
    if (gw < 220) gw = 220;
    gh = rcClient->bottom - GRID_Y - 28;
    if (gh < 120) gh = 120;

    vis_c = (gw - HDR_W) / COL_W;
    vis_r = (gh - ROW_H) / ROW_H;
    if (vis_c < 1) vis_c = 1;
    if (vis_r < 1) vis_r = 1;
    if (vis_c > COLS) vis_c = COLS;
    if (vis_r > ROWS) vis_r = ROWS;

    br_face = CreateSolidBrush(RGB(192, 192, 192));
    br_hdr  = CreateSolidBrush(RGB(208, 208, 216));
    br_wht  = CreateSolidBrush(RGB(255, 255, 255));
    br_sel  = CreateSolidBrush(RGB(220, 240, 255));
    br_bg   = CreateSolidBrush(RGB(16, 24, 48));
    pen_grid = CreatePen(PS_SOLID, 1, RGB(180, 180, 192));

    FillRect(hdc, rcClient, br_face);
    oldf = (HFONT)SelectObject(hdc, g_hFontUI);
    SetBkMode(hdc, TRANSPARENT);

    /* Cell ref label at top-left */
    wsprintf(hdr, "%c%d", (char)('A' + g_cur_c), g_cur_r + 1);
    rc.left = 8; rc.top = 7; rc.right = 44; rc.bottom = 27;
    FillRect(hdc, &rc, br_wht);
    draw_bevel(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, 1);
    SetTextColor(hdc, RGB(0, 0, 128));
    DrawText(hdc, hdr, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* Key badge */
    rc.left = rcClient->right - 92; rc.top = 7; rc.right = rcClient->right - 8; rc.bottom = 27;
    SetTextColor(hdc, lstrlen(g_api_key) > 0 ? RGB(0, 128, 0) : RGB(128, 0, 0));
    DrawText(hdc, g_key_badge, -1, &rc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    grid = (CELL FAR *)GlobalLock(g_hGrid);

    /* Draw grid frame */
    draw_bevel(hdc, GRID_X - 1, GRID_Y - 1, HDR_W + vis_c * COL_W + 2, ROW_H + vis_r * ROW_H + 2, 1);

    /* Corner */
    rc.left = GRID_X; rc.top = GRID_Y; rc.right = GRID_X + HDR_W; rc.bottom = GRID_Y + ROW_H;
    FillRect(hdc, &rc, br_hdr);
    draw_bevel(hdc, rc.left, rc.top, HDR_W, ROW_H, 0);

    /* Column headers */
    for (c = 0; c < vis_c && (g_scroll_c + c) < COLS; c++) {
        x = GRID_X + HDR_W + c * COL_W;
        rc.left = x; rc.top = GRID_Y; rc.right = x + COL_W; rc.bottom = GRID_Y + ROW_H;
        FillRect(hdc, &rc, br_hdr);
        draw_bevel(hdc, x, GRID_Y, COL_W, ROW_H, 0);
        wsprintf(hdr, "%c", (char)('A' + g_scroll_c + c));
        SetTextColor(hdc, (g_scroll_c + c == g_chart_col) ? RGB(0, 0, 160) : RGB(0, 0, 0));
        DrawText(hdc, hdr, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    oldp = (HPEN)SelectObject(hdc, pen_grid);
    for (r = 0; r < vis_r && (g_scroll_r + r) < ROWS; r++) {
        y = GRID_Y + ROW_H + r * ROW_H;
        /* Row header */
        rc.left = GRID_X; rc.top = y; rc.right = GRID_X + HDR_W; rc.bottom = y + ROW_H;
        FillRect(hdc, &rc, br_hdr);
        draw_bevel(hdc, GRID_X, y, HDR_W, ROW_H, 0);
        wsprintf(hdr, "%d", g_scroll_r + r + 1);
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawText(hdc, hdr, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        for (c = 0; c < vis_c && (g_scroll_c + c) < COLS; c++) {
            int ac = g_scroll_c + c;
            int ar = g_scroll_r + r;
            x = GRID_X + HDR_W + c * COL_W;
            rc.left = x; rc.top = y; rc.right = x + COL_W; rc.bottom = y + ROW_H;
            FillRect(hdc, &rc, (ac == g_cur_c && ar == g_cur_r) ? br_sel : br_wht);
            MoveTo(hdc, x + COL_W - 1, y);
            LineTo(hdc, x + COL_W - 1, y + ROW_H - 1);
            LineTo(hdc, x, y + ROW_H - 1);
            if (grid) {
                cell = get_cell(grid, ac, ar);
                if (cell && cell->disp[0] != 0) {
                    lstrcpyn(buf, cell->disp, sizeof(buf));
                    buf[sizeof(buf) - 1] = 0;
                    if (cell->kind == CELL_ERR) SetTextColor(hdc, RGB(192, 0, 0));
                    else if (cell->kind == CELL_NUM) SetTextColor(hdc, RGB(0, 0, 128));
                    else SetTextColor(hdc, RGB(0, 0, 0));
                    rc.left += 2; rc.right -= 2;
                    DrawText(hdc, buf, -1, &rc,
                        ((cell->kind == CELL_NUM) ? DT_RIGHT : DT_LEFT) | DT_VCENTER | DT_SINGLELINE);
                }
            }
            if (ac == g_cur_c && ar == g_cur_r) {
                HPEN hp = CreatePen(PS_SOLID, 2, RGB(0, 0, 160));
                HPEN op = (HPEN)SelectObject(hdc, hp);
                MoveTo(hdc, x + 1, y + 1);
                LineTo(hdc, x + COL_W - 2, y + 1);
                LineTo(hdc, x + COL_W - 2, y + ROW_H - 2);
                LineTo(hdc, x + 1, y + ROW_H - 2);
                LineTo(hdc, x + 1, y + 1);
                SelectObject(hdc, op);
                DeleteObject(hp);
            }
        }
    }
    SelectObject(hdc, oldp);

    /* Right pane: Live 256-color Bar Chart */
    chart_x = GRID_X + HDR_W + vis_c * COL_W + 10;
    chart_y = GRID_Y;
    chart_h = ROW_H + vis_r * ROW_H;
    if (chart_x + 120 < rcClient->right) {
        int cw = rcClient->right - chart_x - 8;
        rc.left = chart_x; rc.top = chart_y; rc.right = chart_x + cw; rc.bottom = chart_y + chart_h;
        FillRect(hdc, &rc, br_bg);
        draw_bevel(hdc, chart_x - 1, chart_y - 1, cw + 2, chart_h + 2, 1);

        SetTextColor(hdc, RGB(160, 224, 255));
        wsprintf(buf, "Col %c Chart", (char)('A' + g_chart_col));
        rc.left = chart_x + 4; rc.top = chart_y + 4; rc.right = chart_x + cw - 4; rc.bottom = chart_y + 22;
        DrawText(hdc, buf, -1, &rc, DT_CENTER | DT_SINGLELINE);

        nbars = 0; max_v = 100;
        if (grid) {
            for (r = 1; r <= 6 && nbars < 6; r++) {
                cell = get_cell(grid, g_chart_col, r);
                if (cell && cell->kind == CELL_NUM && cell->val > 0) {
                    vals[nbars] = cell->val;
                    if (cell->val > max_v) max_v = cell->val;
                    lbl = get_cell(grid, 0, r);
                    if (lbl && lbl->disp[0]) {
                        lstrcpyn(lbls[nbars], lbl->disp, 7);
                        lbls[nbars][6] = 0;
                    } else {
                        wsprintf(lbls[nbars], "R%d", r + 1);
                    }
                    nbars++;
                }
            }
        }
        if (nbars > 0) {
            int plot_y = chart_y + 28;
            int plot_h = chart_h - 54;
            int slot_w = (cw - 16) / nbars;
            HPEN pg = CreatePen(PS_DOT, 1, RGB(48, 80, 120));
            HPEN op = (HPEN)SelectObject(hdc, pg);
            for (i = 0; i <= 4; i++) {
                int gy = plot_y + (plot_h * i) / 4;
                MoveTo(hdc, chart_x + 6, gy);
                LineTo(hdc, chart_x + cw - 6, gy);
            }
            SelectObject(hdc, op);
            DeleteObject(pg);

            bw = slot_w - 6;
            if (bw < 6) bw = 6;
            for (i = 0; i < nbars; i++) {
                bh = (int)((vals[i] * (long)plot_h) / max_v);
                if (bh < 2) bh = 2;
                bx = chart_x + 8 + i * slot_w + (slot_w - bw) / 2;
                rc.left = bx; rc.top = plot_y + plot_h - bh; rc.right = bx + bw; rc.bottom = plot_y + plot_h;
                br_bar = CreateSolidBrush(bar_cols[i % 6]);
                FillRect(hdc, &rc, br_bar);
                DeleteObject(br_bar);
                draw_bevel(hdc, bx, rc.top, bw, bh, 0);

                SetTextColor(hdc, RGB(220, 230, 255));
                rc.left = bx - 3; rc.right = bx + bw + 3; rc.top = plot_y + plot_h + 3; rc.bottom = chart_y + chart_h - 2;
                DrawText(hdc, lbls[i], -1, &rc, DT_CENTER | DT_SINGLELINE);
            }
        }
    }

    if (grid) GlobalUnlock(g_hGrid);

    /* Status bar */
    rc.left = 8; rc.top = rcClient->bottom - 22; rc.right = rcClient->right - 8; rc.bottom = rcClient->bottom - 4;
    FillRect(hdc, &rc, br_hdr);
    draw_bevel(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, 1);
    SetTextColor(hdc, RGB(0, 0, 0));
    rc.left += 4;
    DrawText(hdc, g_status, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, oldf);
    DeleteObject(br_face);
    DeleteObject(br_hdr);
    DeleteObject(br_wht);
    DeleteObject(br_sel);
    DeleteObject(br_bg);
    DeleteObject(pen_grid);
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
        SetFocus(g_hKeyEdit);
        return 0;
    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hKeyEdit, tmp, sizeof(tmp));
            trim_crlf(tmp);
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
        DestroyWindow(hDlg);
        return 0;
    case WM_DESTROY:
        g_hKeyDlg = NULL;
        g_hKeyEdit = NULL;
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_key_dialog(void) {
    RECT rc;
    int x, y;
    if (g_hKeyDlg) {
        SetFocus(g_hKeyDlg);
        return;
    }
    GetWindowRect(g_hWnd, &rc);
    x = rc.left + 80;
    y = rc.top + 80;
    g_hKeyDlg = CreateWindow("Sheet92KeyDlg", "Set Gemini API Key",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, 336, 122, g_hWnd, NULL, g_hInst, NULL);
}

static void commit_formula_bar(int run_ai) {
    char buf[MAX_CELL_TEXT];
    GetWindowText(g_hFormula, buf, sizeof(buf));
    set_cell_raw(g_cur_c, g_cur_r, buf);
    recalc_all(run_ai);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PAINTSTRUCT ps;
    HDC hdc;
    RECT rc;
    int mx, my, c, r;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = (HFONT)GetStockObject(ANSI_VAR_FONT);
        g_hFormula = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            48, 7, 390, 20, hWnd, (HMENU)ID_FORMULA, g_hInst, NULL);
        SendMessage(g_hFormula, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        CreateWindow("BUTTON", "Set", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            8, 30, 56, 22, hWnd, (HMENU)ID_BTN_SET, g_hInst, NULL);
        CreateWindow("BUTTON", "Recalc", WS_CHILD | WS_VISIBLE,
            68, 30, 62, 22, hWnd, (HMENU)ID_BTN_RECALC, g_hInst, NULL);
        CreateWindow("BUTTON", "Run =AI()", WS_CHILD | WS_VISIBLE,
            134, 30, 74, 22, hWnd, (HMENU)ID_BTN_AI, g_hInst, NULL);
        CreateWindow("BUTTON", "Save CSV", WS_CHILD | WS_VISIBLE,
            212, 30, 70, 22, hWnd, (HMENU)ID_BTN_SAVE, g_hInst, NULL);
        CreateWindow("BUTTON", "Load CSV", WS_CHILD | WS_VISIBLE,
            286, 30, 70, 22, hWnd, (HMENU)ID_BTN_LOAD, g_hInst, NULL);
        CreateWindow("BUTTON", "Demo", WS_CHILD | WS_VISIBLE,
            360, 30, 56, 22, hWnd, (HMENU)ID_BTN_DEMO, g_hInst, NULL);
        CreateWindow("BUTTON", "Set Key", WS_CHILD | WS_VISIBLE,
            420, 30, 66, 22, hWnd, (HMENU)ID_BTN_KEY, g_hInst, NULL);
        load_demo_sheet();
        sync_formula_bar();
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_SET:    commit_formula_bar(0); break;
        case ID_BTN_RECALC: recalc_all(0); set_status("Recalculated all formulas"); InvalidateRect(hWnd, NULL, FALSE); break;
        case ID_BTN_AI:     recalc_all(1); InvalidateRect(hWnd, NULL, FALSE); break;
        case ID_BTN_SAVE:   save_csv(); break;
        case ID_BTN_LOAD:   load_csv(); InvalidateRect(hWnd, NULL, FALSE); break;
        case ID_BTN_DEMO:   load_demo_sheet(); sync_formula_bar(); InvalidateRect(hWnd, NULL, FALSE); break;
        case ID_BTN_KEY:    open_key_dialog(); break;
        }
        return 0;

    case WM_LBUTTONDOWN:
        mx = LOWORD(lParam);
        my = HIWORD(lParam);
        if (mx >= GRID_X + HDR_W && my >= GRID_Y && my < GRID_Y + ROW_H) {
            c = g_scroll_c + (mx - GRID_X - HDR_W) / COL_W;
            if (c >= 0 && c < COLS) {
                g_chart_col = c;
                InvalidateRect(hWnd, NULL, FALSE);
            }
        } else if (mx >= GRID_X + HDR_W && my >= GRID_Y + ROW_H) {
            c = g_scroll_c + (mx - GRID_X - HDR_W) / COL_W;
            r = g_scroll_r + (my - GRID_Y - ROW_H) / ROW_H;
            if (c >= 0 && c < COLS && r >= 0 && r < ROWS) {
                g_cur_c = c;
                g_cur_r = r;
                if (c >= 1 && c <= 4) g_chart_col = c;
                sync_formula_bar();
                InvalidateRect(hWnd, NULL, FALSE);
            }
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_LEFT && g_cur_c > 0) g_cur_c--;
        else if (wParam == VK_RIGHT && g_cur_c < COLS - 1) g_cur_c++;
        else if (wParam == VK_UP && g_cur_r > 0) g_cur_r--;
        else if (wParam == VK_DOWN && g_cur_r < ROWS - 1) g_cur_r++;
        else if (wParam == VK_RETURN) { commit_formula_bar(0); return 0; }
        else return DefWindowProc(hWnd, msg, wParam, lParam);
        sync_formula_bar();
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_sheet(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        memset(g_api_key, 0, sizeof(g_api_key));
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hDisp) GlobalFree(g_hDisp);
        if (g_hReq) GlobalFree(g_hReq);
        if (g_hGrid) GlobalFree(g_hGrid);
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

    g_hRaw  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
    g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
    g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
    g_hReq  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);
    g_hGrid = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)(sizeof(CELL) * ROWS * COLS));
    if (!g_hRaw || !g_hBody || !g_hDisp || !g_hReq || !g_hGrid) {
        MessageBox(NULL, "Out of memory", "SHEET92", MB_OK | MB_ICONSTOP);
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
        wc.lpszClassName = "Sheet92Wnd";
        if (!RegisterClass(&wc)) return 1;

        wc.style         = 0;
        wc.lpfnWndProc   = KeyDlgProc;
        wc.lpszClassName = "Sheet92KeyDlg";
        RegisterClass(&wc);
    }

    hWnd = CreateWindow("Sheet92Wnd", "SHEET92 - AI Spreadsheet (=AI via TLS 1.3)",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 624, 412,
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
