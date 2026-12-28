#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * GEMINI92.EXE - Direct TLS 1.3 Google Gemini Client & Local C6 Dreamware Launcher
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Connects directly from Windows 3.1 to:
 *   https://generativelanguage.googleapis.com/v1beta/models/gemini-3.8-flash:generateContent
 * over NE2000 + net92 raw TCP + native TLS 1.3 (X25519 + ChaCha20-Poly1305 + X.509 v3).
 * Reads GEMINI_API_KEY from the Win16 DOS environment block via GetDOSEnvironment()
 * or from an in-memory masked ES_PASSWORD dialog. Never writes or logs the API key.
 */

#define ID_PROMPT      601
#define ID_ASK         602
#define ID_SETKEY      603
#define ID_STORE       604
#define ID_PING        605
#define ID_COPY        606
#define ID_OUTPUT      607

#define ID_DLG_EDIT    701
#define ID_DLG_OK      702
#define ID_DLG_CLR     703
#define ID_DLG_CANCEL  704

#define GEM_HOST       "generativelanguage.googleapis.com"
#define GEM_PORT       443
#define GEM_PATH       "/v1beta/models/gemini-3.8-flash:generateContent"
#define GEM_MAX_KEY    160
#define GEM_MAX_PROMPT 512
#define GEM_RAW_CAP    32768UL
#define GEM_BODY_CAP   24576UL
#define GEM_DISP_CAP   24576UL
#define GEM_REQ_CAP    4096UL
#define GEM_LOG_PATH   "C:\\LOGS\\GEMINI92.LOG"

static const unsigned char g_host_gw[4] = { 10, 0, 2, 2 };
static const unsigned char g_dns_pub[4] = { 1, 1, 1, 1 };

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hPrompt;
static HWND      g_hOut;
static HWND      g_hKeyDlg;
static HWND      g_hKeyEdit;
static HFONT     g_hFontUI;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hDisp;
static HGLOBAL   g_hReq;

static char      g_api_key[GEM_MAX_KEY];
static char      g_prompt_buf[GEM_MAX_PROMPT];
static char      g_near_chunk[1024];
static char      g_status[144];
static char      g_key_badge[48];
static char      g_auto_cmd[256];

static int       g_waiting = 0;
static int       g_online = 0;
static int       g_net_ready = 0;
static int       g_tls_used = 0;
static int       g_x509_ok = 0;
static int       g_roots_loaded = 0;
static int       g_last_http = 0;
static unsigned long g_last_bytes = 0;
static int       g_auto_mode = 0;

/* Case-insensitive ASCII comparison */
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
    while (len > 0 && (raw[len - 1] == '\r' || raw[len - 1] == '\n' || raw[len - 1] == ' ' || raw[len - 1] == '\t')) {
        raw[--len] = 0;
    }
}

static void update_key_badge(void) {
    int klen;
    klen = lstrlen(g_api_key);
    if (klen > 0) {
        wsprintf(g_key_badge, "Key: SET (len=%d)", klen);
    } else {
        lstrcpy(g_key_badge, "Key: MISSING");
    }
}

static void set_out_near(const char *txt) {
    if (g_hOut) {
        SetWindowText(g_hOut, (LPSTR)txt);
    }
}

static void set_out_far(const char FAR *txt) {
    if (g_hOut) {
        SetWindowText(g_hOut, (LPCSTR)txt);
    }
}

static void set_status(const char *msg) {
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, TRUE);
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

static void write_status_log(const char *event_name, const char FAR *detail) {
    HFILE hf;
    char line[256];
    char snip[128];
    unsigned long i;
    unsigned long j;
    int klen;

    hf = _lcreat(GEM_LOG_PATH, 0);
    if (hf == HFILE_ERROR) {
        return;
    }
    klen = lstrlen(g_api_key);
    wsprintf(line, "EVENT=%s\r\nKEY=%s (len=%d)\r\nTLS=%s\r\nX.509=%s\r\nHTTP=%d\r\nBYTES=%lu\r\nSTATUS=%s\r\n",
             (LPSTR)event_name,
             (LPSTR)(klen > 0 ? "SET" : "MISSING"),
             klen,
             (LPSTR)(g_tls_used ? (g_x509_ok ? "TLS 1.3 X25519+ChaCha20 | X.509 OK" : "TLS 1.3 X25519+ChaCha20 (no-CA-verify)") : "NONE"),
             (LPSTR)(g_x509_ok ? "OK" : (g_tls_used ? "FAIL" : "NONE")),
             g_last_http,
             g_last_bytes,
             (LPSTR)g_status);
    _lwrite(hf, line, lstrlen(line));
    if (detail) {
        j = 0;
        for (i = 0; detail[i] != 0 && j < sizeof(snip) - 1; i++) {
            if (detail[i] == '\r' || detail[i] == '\n') {
                snip[j++] = ' ';
            } else {
                snip[j++] = detail[i];
            }
        }
        snip[j] = 0;
        _lwrite(hf, "REPLY=", 6);
        _lwrite(hf, snip, (UINT)j);
        _lwrite(hf, "\r\n", 2);
    }
    _lclose(hf);
}

/* Read GEMINI_API_KEY from Win16 DOS environment block (double-NUL-terminated). */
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
            trim_crlf_near(g_api_key);
            break;
        }
        while (*p != 0) {
            p++;
        }
        p++;
    }
    update_key_badge();
}

static void init_welcome_text(void) {
    char FAR *lpDisp;
    unsigned long pos;

    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    if (!lpDisp) {
        return;
    }
    pos = 0;
    lpDisp[0] = 0;
    far_append_cstr(lpDisp, &pos, GEM_DISP_CAP,
        "GEMINI92 - Direct TLS 1.3 Google Gemini Client\r\n");
    far_append_cstr(lpDisp, &pos, GEM_DISP_CAP,
        "Endpoint: https://" GEM_HOST GEM_PATH "\r\n");
    far_append_cstr(lpDisp, &pos, GEM_DISP_CAP,
        g_roots_loaded > 0 ?
        "Transport: NE2000 -> TCP:443 -> TLS 1.3 X25519+ChaCha20 | X.509 OK\r\n" :
        "Transport: NE2000 -> TCP:443 -> TLS 1.3 X25519+ChaCha20 (no-CA-verify)\r\n");
    if (lstrlen(g_api_key) > 0) {
        far_append_cstr(lpDisp, &pos, GEM_DISP_CAP, "Auth: ");
        far_append_cstr(lpDisp, &pos, GEM_DISP_CAP, g_key_badge);
        far_append_cstr(lpDisp, &pos, GEM_DISP_CAP,
            " (loaded from DOS environment; never logged)\r\n\r\nClick Ask Gemini to call Google directly from Windows 3.1.");
    } else {
        far_append_cstr(lpDisp, &pos, GEM_DISP_CAP,
            "Auth: Key: MISSING (run ./START.SH or click Set Key)\r\n\r\n"
            "Enter a key in memory via Set Key, or run ./START.SH.\r\n"
            "Clicking Ask Gemini without a key still verifies live TLS 1.3\r\n"
            "directly against generativelanguage.googleapis.com:443.");
    }
    set_out_far(lpDisp);
    GlobalUnlock(g_hDisp);
}

/* TLS transport adapters over net92 streaming TCP */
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

/* Escape a NUL-terminated string into a JSON string literal (without outer quotes). */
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

/* Append Unicode code point mapped cleanly to CP1252 / ASCII for Win16 EDIT. */
static void append_unicode_cp(char FAR *out, unsigned long *opos, unsigned long cap, unsigned long cp) {
    if (cp == '\n') {
        far_append_cstr(out, opos, cap, "\r\n");
    } else if (cp == '\r') {
        /* ignore bare CR; LF adds CRLF */
    } else if (cp == '\t') {
        far_append_ch(out, opos, cap, '\t');
    } else if (cp == 0x00A0UL) {
        far_append_ch(out, opos, cap, ' ');
    } else if (cp >= 0x20UL && cp <= 0x7EUL) {
        far_append_ch(out, opos, cap, (char)cp);
    } else if (cp >= 0x00A1UL && cp <= 0x00FFUL) {
        far_append_ch(out, opos, cap, (char)cp);
    } else if (cp == 0x2013UL || cp == 0x2014UL || cp == 0x2012UL) {
        far_append_ch(out, opos, cap, '-');
    } else if (cp == 0x2018UL || cp == 0x2019UL) {
        far_append_ch(out, opos, cap, '\'');
    } else if (cp == 0x201CUL || cp == 0x201DUL) {
        far_append_ch(out, opos, cap, '"');
    } else if (cp == 0x2022UL) {
        far_append_ch(out, opos, cap, '*');
    } else if (cp == 0x2026UL) {
        far_append_cstr(out, opos, cap, "...");
    } else {
        far_append_ch(out, opos, cap, '?');
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

static unsigned long parse_hex4(const char FAR *p) {
    unsigned long v;
    int d;
    int i;
    v = 0;
    for (i = 0; i < 4; i++) {
        d = hex_val(p[i]);
        if (d < 0) {
            return 0xFFFFFFFFUL;
        }
        v = (v << 4) | (unsigned long)d;
    }
    return v;
}

/* Decode JSON string starting just after opening '"', writing CRLF-safe Win16 text. */
static void decode_json_string(const char FAR *json, unsigned long jlen, unsigned long pos,
                               char FAR *out, unsigned long out_cap) {
    unsigned long opos;
    unsigned long cp;
    unsigned long cp2;
    unsigned char b0;
    unsigned char b1;
    unsigned char b2;
    unsigned char b3;
    char esc;

    opos = 0;
    out[0] = 0;
    while (pos < jlen) {
        b0 = (unsigned char)json[pos];
        if (b0 == '"') {
            break;
        }
        if (b0 == '\\' && pos + 1 < jlen) {
            pos++;
            esc = json[pos++];
            if (esc == '"') {
                far_append_ch(out, &opos, out_cap, '"');
            } else if (esc == '\\') {
                far_append_ch(out, &opos, out_cap, '\\');
            } else if (esc == '/') {
                far_append_ch(out, &opos, out_cap, '/');
            } else if (esc == 'b') {
                /* skip backspace */
            } else if (esc == 'f') {
                far_append_ch(out, &opos, out_cap, ' ');
            } else if (esc == 'n') {
                far_append_cstr(out, &opos, out_cap, "\r\n");
            } else if (esc == 'r') {
                /* skip CR */
            } else if (esc == 't') {
                far_append_ch(out, &opos, out_cap, ' ');
            } else if (esc == 'u' && pos + 4 <= jlen) {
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
            if (b0 == '\n') {
                far_append_cstr(out, &opos, out_cap, "\r\n");
            } else if (b0 != '\r') {
                far_append_ch(out, &opos, out_cap, (char)b0);
            }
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
            b3 = (unsigned char)json[pos + 3];
            (void)b3;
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
    while (*p < jlen) {
        char c = json[*p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            (*p)++;
        } else {
            break;
        }
    }
}

/* Locate a JSON key whose value is a string (optionally inside scope_key). */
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
            if (depth > 0) {
                depth--;
            }
            p++;
        } else if (c == '"') {
            p++;
            key_start = p;
            while (p < jlen) {
                if (json[p] == '\\' && p + 1 < jlen) {
                    p += 2;
                } else if (json[p] == '"') {
                    break;
                } else {
                    p++;
                }
            }
            key_len = p - key_start;
            if (p < jlen) {
                p++;
            }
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
    while (i < hdr_end && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') {
        i++;
    }
    while (i < hdr_end && raw[i] == ' ') {
        i++;
    }
    code = 0;
    while (i < hdr_end && raw[i] >= '0' && raw[i] <= '9') {
        code = code * 10 + (raw[i] - '0');
        i++;
    }
    return code;
}

static int header_is_chunked(const char FAR *raw, unsigned long hdr_end) {
    unsigned long i;
    unsigned long line_start;
    unsigned long v;

    line_start = 0;
    while (line_start < hdr_end) {
        if (line_start + 18 <= hdr_end && far_ieq_n(raw + line_start, "transfer-encoding:", 18)) {
            v = line_start + 18;
            while (v < hdr_end && raw[v] != '\r' && raw[v] != '\n') {
                if (v + 7 <= hdr_end && far_ieq_n(raw + v, "chunked", 7)) {
                    return 1;
                }
                v++;
            }
        }
        i = line_start;
        while (i < hdr_end && raw[i] != '\n') {
            i++;
        }
        line_start = i + 1;
    }
    return 0;
}

static unsigned long header_content_length(const char FAR *raw, unsigned long hdr_end, int *found) {
    unsigned long i;
    unsigned long line_start;
    unsigned long v;
    unsigned long cl;

    *found = 0;
    line_start = 0;
    while (line_start < hdr_end) {
        if (line_start + 15 <= hdr_end && far_ieq_n(raw + line_start, "content-length:", 15)) {
            v = line_start + 15;
            while (v < hdr_end && (raw[v] == ' ' || raw[v] == '\t')) {
                v++;
            }
            cl = 0;
            while (v < hdr_end && raw[v] >= '0' && raw[v] <= '9') {
                cl = cl * 10 + (unsigned long)(raw[v] - '0');
                v++;
            }
            *found = 1;
            return cl;
        }
        i = line_start;
        while (i < hdr_end && raw[i] != '\n') {
            i++;
        }
        line_start = i + 1;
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
        if (d < 0) {
            return 0;
        }
        while (p < len) {
            d = hex_val(src[p]);
            if (d < 0) {
                break;
            }
            csz = (csz << 4) | (unsigned long)d;
            p++;
        }
        while (p < len && src[p] != '\n') {
            p++;
        }
        if (p >= len) {
            return 0;
        }
        p++;
        if (csz == 0) {
            return 1;
        }
        if (p + csz + 2 > len) {
            return 0;
        }
        p += csz;
        if (p < len && src[p] == '\r') {
            p++;
        }
        if (p < len && src[p] == '\n') {
            p++;
        }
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
        while (p < slen && (src[p] == '\r' || src[p] == '\n' || src[p] == ' ' || src[p] == '\t')) {
            p++;
        }
        if (p >= slen) {
            break;
        }
        csz = 0;
        d = hex_val(src[p]);
        if (d < 0) {
            break;
        }
        while (p < slen) {
            d = hex_val(src[p]);
            if (d < 0) {
                break;
            }
            csz = (csz << 4) | (unsigned long)d;
            p++;
        }
        while (p < slen && src[p] != '\n') {
            p++;
        }
        if (p < slen && src[p] == '\n') {
            p++;
        }
        if (csz == 0) {
            break;
        }
        for (i = 0; i < csz && p < slen; i++, p++) {
            if (out + 1 < dcap) {
                dst[out++] = src[p];
            }
        }
        if (p < slen && src[p] == '\r') {
            p++;
        }
        if (p < slen && src[p] == '\n') {
            p++;
        }
    }
    dst[out] = 0;
    return out;
}

static void raw_to_win16_text(const char FAR *src, unsigned long slen,
                              char FAR *dst, unsigned long dcap) {
    unsigned long i;
    unsigned long opos;
    opos = 0;
    dst[0] = 0;
    for (i = 0; i < slen && opos + 2 < dcap; i++) {
        if (src[i] == '\n') {
            if (i == 0 || src[i - 1] != '\r') {
                far_append_cstr(dst, &opos, dcap, "\r\n");
            } else {
                far_append_ch(dst, &opos, dcap, '\n');
            }
        } else {
            far_append_ch(dst, &opos, dcap, src[i]);
        }
    }
    dst[opos] = 0;
}

/* Direct native TLS 1.3 call to Google Gemini REST API */
static void do_gemini_direct(const char *prompt_text) {
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char FAR *lpReq;
    char FAR *lpRaw;
    char FAR *lpBody;
    char FAR *lpDisp;
    char FAR *lpTmpErr;
    unsigned long req_pos;
    unsigned long body_start;
    unsigned long body_len;
    unsigned long sent;
    unsigned long clen;
    unsigned long hdr_end;
    unsigned long hdr_skip;
    unsigned long total;
    unsigned long chunk_off;
    unsigned int to_send;
    unsigned long json_len;
    int got_hdr;
    int is_chunked;
    int has_cl;
    int r;
    int st;
    int ok_text;
    char ip_str[20];
    char err_status[48];
    char msg_buf[180];
    unsigned long dpos;

    g_waiting = 1;
    g_online = 0;
    g_tls_used = 0;
    g_x509_ok = 0;
    g_last_http = 0;
    g_last_bytes = 0;
    tls = NULL;
    tcp.open = 0;

    set_out_near("Resolving " GEM_HOST " via DNS (10.0.2.3)...");
    set_status("DNS resolving generativelanguage.googleapis.com ...");
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));

    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        g_waiting = 0;
        wsprintf(msg_buf, "DNS failed: %s", (LPSTR)net92_last_err());
        set_status(msg_buf);
        set_out_near(msg_buf);
        if (g_auto_mode) {
            write_status_log("ASK_FAIL_DNS", (const char FAR *)msg_buf);
        }
        return;
    }
    g_net_ready = 1;
    wsprintf(ip_str, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    wsprintf(msg_buf, "TCP connecting %s:443 ...", (LPSTR)ip_str);
    set_status(msg_buf);

    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        g_waiting = 0;
        wsprintf(msg_buf, "TCP connect %s:443 failed: %s", (LPSTR)ip_str, (LPSTR)net92_last_err());
        set_status(msg_buf);
        set_out_near(msg_buf);
        if (g_auto_mode) {
            write_status_log("ASK_FAIL_TCP", (const char FAR *)msg_buf);
        }
        return;
    }

    wsprintf(msg_buf, "TLS 1.3 handshake with %s ...", (LPSTR)GEM_HOST);
    set_status(msg_buf);
    r = tls92_connect(&tls, gem_tls_send_cb, gem_tls_recv_cb, &tcp, GEM_HOST);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        g_waiting = 0;
        wsprintf(msg_buf, "TLS 1.3 handshake failed: %s", (LPSTR)tls92_last_err(tls));
        if (tls) {
            tls92_close(tls);
        }
        set_status(msg_buf);
        set_out_near(msg_buf);
        if (g_auto_mode) {
            write_status_log("ASK_FAIL_TLS", (const char FAR *)msg_buf);
        }
        return;
    }
    g_tls_used = 1;
    g_x509_ok = tls92_cert_verified(tls);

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
        g_waiting = 0;
        set_status("Out of global memory");
        return;
    }

    /* Build JSON body inside lpBody temporarily to measure exact Content-Length */
    body_start = 0;
    lpBody[0] = 0;
    far_append_cstr(lpBody, &body_start, GEM_BODY_CAP, "{\"contents\":[{\"parts\":[{\"text\":\"");
    json_append_escaped(lpBody, &body_start, GEM_BODY_CAP, prompt_text);
    far_append_cstr(lpBody, &body_start, GEM_BODY_CAP, "\"}]}]}");
    json_len = body_start;

    /* Build HTTP/1.1 POST request in far buffer (key sent strictly inside TLS) */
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
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "User-Agent: Gemini92/1.0 (Windows 3.1 Future Edition)\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Connection: close\r\n\r\n");

    set_status("TLS 1.3 connected; sending POST to Gemini API ...");

    /* Send headers via near chunk */
    sent = 0;
    r = 0;
    while (sent < req_pos) {
        to_send = (unsigned int)((req_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (req_pos - sent));
        for (chunk_off = 0; chunk_off < to_send; chunk_off++) {
            g_near_chunk[chunk_off] = lpReq[sent + chunk_off];
        }
        r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
        if (r < 0) {
            break;
        }
        sent += to_send;
    }

    /* Send JSON body via near chunk */
    if (r >= 0) {
        sent = 0;
        while (sent < json_len) {
            to_send = (unsigned int)((json_len - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (json_len - sent));
            for (chunk_off = 0; chunk_off < to_send; chunk_off++) {
                g_near_chunk[chunk_off] = lpBody[sent + chunk_off];
            }
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) {
                break;
            }
            sent += to_send;
        }
    }

    /* Wipe request header buffer holding x-goog-api-key immediately after send */
    for (chunk_off = 0; chunk_off < req_pos; chunk_off++) {
        lpReq[chunk_off] = 0;
    }

    if (r < 0) {
        wsprintf(msg_buf, "TLS send failed: %s", (LPSTR)tls92_last_err(tls));
        tls92_close(tls);
        net92_tcp_close(&tcp);
        GlobalUnlock(g_hReq);
        GlobalUnlock(g_hRaw);
        GlobalUnlock(g_hBody);
        GlobalUnlock(g_hDisp);
        SetCursor(old_cur);
        g_waiting = 0;
        set_status(msg_buf);
        set_out_near(msg_buf);
        if (g_auto_mode) {
            write_status_log("ASK_FAIL_SEND", (const char FAR *)msg_buf);
        }
        return;
    }

    /* Receive encrypted HTTP response via near chunk into 32KB far buffer */
    set_status("TLS 1.3 awaiting Gemini response ...");
    total = 0;
    lpRaw[0] = 0;
    got_hdr = 0;
    is_chunked = 0;
    has_cl = 0;
    clen = 0;
    hdr_end = 0;
    hdr_skip = 0;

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
                if (has_cl && body_len >= clen) {
                    break;
                }
                if (is_chunked && chunked_is_complete(lpRaw + hdr_end + hdr_skip, body_len)) {
                    break;
                }
            }
        } else {
            break;
        }
    }

    tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(old_cur);
    g_waiting = 0;

    if (total == 0) {
        wsprintf(msg_buf, "TLS recv empty (err=%d)", r);
        GlobalUnlock(g_hReq);
        GlobalUnlock(g_hRaw);
        GlobalUnlock(g_hBody);
        GlobalUnlock(g_hDisp);
        set_status(msg_buf);
        set_out_near(msg_buf);
        if (g_auto_mode) {
            write_status_log("ASK_EMPTY", (const char FAR *)msg_buf);
        }
        return;
    }

    hdr_end = find_hdr_end(lpRaw, total, &hdr_skip);
    st = parse_http_status(lpRaw, hdr_end);
    g_last_http = st;
    g_last_bytes = total;
    g_online = (st >= 200 && st < 500) ? 1 : 0;

    if (hdr_skip > 0) {
        body_start = hdr_end + hdr_skip;
        body_len = total - body_start;
        if (header_is_chunked(lpRaw, hdr_end)) {
            body_len = decode_chunked(lpRaw + body_start, body_len, lpBody, GEM_BODY_CAP);
        } else {
            if (body_len >= GEM_BODY_CAP) {
                body_len = GEM_BODY_CAP - 1;
            }
            for (chunk_off = 0; chunk_off < body_len; chunk_off++) {
                lpBody[chunk_off] = lpRaw[body_start + chunk_off];
            }
            lpBody[body_len] = 0;
        }
    } else {
        body_len = (total < GEM_BODY_CAP) ? total : (GEM_BODY_CAP - 1);
        for (chunk_off = 0; chunk_off < body_len; chunk_off++) {
            lpBody[chunk_off] = lpRaw[chunk_off];
        }
        lpBody[body_len] = 0;
    }

    lpDisp[0] = 0;
    if (st == 200) {
        ok_text = json_find_str(lpBody, body_len, "candidates", "text", lpDisp, GEM_DISP_CAP);
        if (!ok_text) {
            ok_text = json_find_str(lpBody, body_len, NULL, "text", lpDisp, GEM_DISP_CAP);
        }
        if (!ok_text) {
            raw_to_win16_text(lpBody, body_len, lpDisp, GEM_DISP_CAP);
        }
    } else {
        lpTmpErr = lpRaw;
        lpTmpErr[0] = 0;
        err_status[0] = 0;
        if (json_find_str(lpBody, body_len, "error", "status", lpTmpErr, 64)) {
            for (chunk_off = 0; chunk_off < 47 && lpTmpErr[chunk_off] != 0; chunk_off++) {
                err_status[chunk_off] = lpTmpErr[chunk_off];
            }
            err_status[chunk_off] = 0;
        }
        lpTmpErr[0] = 0;
        ok_text = json_find_str(lpBody, body_len, "error", "message", lpTmpErr, GEM_RAW_CAP / 2);
        if (!ok_text) {
            ok_text = json_find_str(lpBody, body_len, NULL, "message", lpTmpErr, GEM_RAW_CAP / 2);
        }
        dpos = 0;
        if (ok_text) {
            far_append_cstr(lpDisp, &dpos, GEM_DISP_CAP, "Google API Error (HTTP ");
            far_append_ulong(lpDisp, &dpos, GEM_DISP_CAP, (unsigned long)st);
            if (err_status[0]) {
                far_append_cstr(lpDisp, &dpos, GEM_DISP_CAP, " / ");
                far_append_cstr(lpDisp, &dpos, GEM_DISP_CAP, err_status);
            }
            far_append_cstr(lpDisp, &dpos, GEM_DISP_CAP, "):\r\n");
            for (chunk_off = 0; lpTmpErr[chunk_off] != 0 && dpos + 1 < GEM_DISP_CAP; chunk_off++) {
                lpDisp[dpos++] = lpTmpErr[chunk_off];
            }
            lpDisp[dpos] = 0;
        } else {
            raw_to_win16_text(lpBody, body_len, lpDisp, GEM_DISP_CAP);
        }
    }

    scrub_key_in_far(lpDisp, GEM_DISP_CAP);
    if (g_x509_ok) {
        wsprintf(msg_buf, "TLS 1.3 X25519+ChaCha20 | X.509 OK | HTTP %d | direct " GEM_HOST, st);
    } else {
        wsprintf(msg_buf, "TLS 1.3 X25519+ChaCha20 (no-CA-verify) | HTTP %d | direct " GEM_HOST, st);
    }
    set_status(msg_buf);
    set_out_far(lpDisp);
    if (g_auto_mode) {
        write_status_log("ASK_OK", lpDisp);
    }

    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    GlobalUnlock(g_hBody);
    GlobalUnlock(g_hDisp);
}

static void do_local_store(const char *prompt_text) {
    char body[560];
    char rx[1024];
    char path[96];
    char *p1;
    char *p2;
    int plen;
    int n;
    int st;
    HCURSOR old_cur;
    char msg_buf[128];

    wsprintf(body, "DREAM|%s", (LPSTR)prompt_text);
    g_waiting = 1;
    g_tls_used = 0;
    set_status("Local C6 Store: POST http://10.0.2.2:8080/store ...");
    set_out_near("Sending Dreamware spec to local host C 6.0 compiler (10.0.2.2:8080/store)...");

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    n = net92_http_req("POST", g_host_gw, NET92_DEFAULT_PORT, "10.0.2.2:8080",
                       "/store", body, rx, sizeof(rx), &st);
    SetCursor(old_cur);
    g_waiting = 0;

    if (n >= 0) {
        g_net_ready = 1;
        g_last_http = st;
        g_last_bytes = (unsigned long)n;
        trim_crlf_near(rx);
        if (strncmp(rx, "BUILT|", 6) == 0) {
            p1 = rx + 6;
            p2 = strchr(p1, '|');
            plen = p2 ? (int)(p2 - p1) : lstrlen(p1);
            if (plen > (int)sizeof(path) - 1) {
                plen = (int)sizeof(path) - 1;
            }
            strncpy(path, p1, plen);
            path[plen] = 0;
            g_online = 1;
            wsprintf(msg_buf, "Local C6 built %s (HTTP %d)", (LPSTR)path, st);
            set_status(msg_buf);
            set_out_near("Dreamware compiled with 1992 C 6.0 and launching live...");
            WinExec(path, SW_SHOW);
        } else {
            wsprintf(msg_buf, "Local C6 Store | HTTP %d | 10.0.2.2:8080", st);
            set_status(msg_buf);
            set_out_near(rx);
        }
    } else {
        g_online = 0;
        wsprintf(msg_buf, "Local C6 Store error: %s", (LPSTR)net92_last_err());
        set_status(msg_buf);
        set_out_near("Local C 6.0 build server (10.0.2.2:8080) unreachable.\r\n"
                     "Start ./START.SH without --offline to use Local C6 Store.");
    }
}

static void do_ping_check(void) {
    unsigned int ms_gw;
    unsigned int ms_pub;
    int r_gw;
    int r_pub;
    char out[256];
    char stbuf[128];
    HCURSOR old_cur;

    g_waiting = 1;
    g_tls_used = 0;
    set_status("ICMP ping 10.0.2.2 and 1.1.1.1 ...");
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    ms_gw = 0;
    ms_pub = 0;
    r_gw = net92_ping(g_host_gw, 1500, &ms_gw);
    r_pub = net92_ping(g_dns_pub, 2000, &ms_pub);
    SetCursor(old_cur);
    g_waiting = 0;

    if (r_gw == NET92_OK || r_pub == NET92_OK) {
        g_net_ready = 1;
        g_online = 1;
    }
    wsprintf(out, "ICMP Ping Results (NE2000 SLiRP):\r\n"
                  "  10.0.2.2 (host gw): %s (%u ms)\r\n"
                  "  1.1.1.1  (internet): %s (%u ms)\r\n",
             (LPSTR)(r_gw == NET92_OK ? "OK" : "FAIL"), ms_gw,
             (LPSTR)(r_pub == NET92_OK ? "OK" : "FAIL"), ms_pub);
    wsprintf(stbuf, "Ping 10.0.2.2: %s (%ums) | 1.1.1.1: %s (%ums)",
             (LPSTR)(r_gw == NET92_OK ? "OK" : "ERR"), ms_gw,
             (LPSTR)(r_pub == NET92_OK ? "OK" : "ERR"), ms_pub);
    set_status(stbuf);
    set_out_near(out);
}

static void copy_out_clip(void) {
    char FAR *lpClip;
    HGLOBAL hg;
    int len;

    len = GetWindowTextLength(g_hOut);
    if (len <= 0) {
        return;
    }
    if (len > (int)GEM_DISP_CAP - 1) {
        len = (int)GEM_DISP_CAP - 1;
    }
    hg = GlobalAlloc(GMEM_MOVEABLE, (DWORD)(len + 1));
    if (!hg) {
        return;
    }
    lpClip = (char FAR *)GlobalLock(hg);
    GetWindowText(g_hOut, (LPSTR)lpClip, len + 1);
    GlobalUnlock(hg);
    if (OpenClipboard(g_hWnd)) {
        EmptyClipboard();
        SetClipboardData(CF_TEXT, hg);
        CloseClipboard();
        set_status("Copied output to Clipboard");
    } else {
        GlobalFree(hg);
    }
}

/* Modal masked API key popup window (ES_PASSWORD, memory only) */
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
        CreateWindow("BUTTON", "OK",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            66, 66, 72, 24, hDlg, (HMENU)ID_DLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear",
            WS_CHILD | WS_VISIBLE,
            148, 66, 72, 24, hDlg, (HMENU)ID_DLG_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel",
            WS_CHILD | WS_VISIBLE,
            230, 66, 72, 24, hDlg, (HMENU)ID_DLG_CANCEL, g_hInst, NULL);
        if (g_hFontUI) {
            SendMessage(g_hKeyEdit, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }
        SetFocus(g_hKeyEdit);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_DLG_OK) {
            GetWindowText(g_hKeyEdit, tmp, sizeof(tmp));
            trim_crlf_near(tmp);
            lstrcpyn(g_api_key, tmp, sizeof(g_api_key));
            g_api_key[sizeof(g_api_key) - 1] = 0;
            /* Clear temporary buffers and edit control text immediately */
            memset(tmp, 0, sizeof(tmp));
            SetWindowText(g_hKeyEdit, "");
            update_key_badge();
            set_status(lstrlen(g_api_key) > 0 ?
                "API key updated in memory (never logged or saved)" :
                "API key cleared from memory");
            init_welcome_text();
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            update_key_badge();
            set_status("API key cleared from memory");
            init_welcome_text();
            DestroyWindow(hDlg);
        } else if (wParam == ID_DLG_CANCEL) {
            SetWindowText(g_hKeyEdit, "");
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        if (g_hKeyEdit) {
            SetWindowText(g_hKeyEdit, "");
        }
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
    dx = rc.left + 90;
    dy = rc.top + 80;
    if (dx < 0) dx = 20;
    if (dy < 0) dy = 20;
    g_hKeyDlg = CreateWindow("GeminiKeyDlgClass", "Set Gemini API Key",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        dx, dy, 346, 126, g_hWnd, NULL, g_hInst, NULL);
    if (g_hKeyDlg) {
        EnableWindow(g_hWnd, FALSE);
        ShowWindow(g_hKeyDlg, SW_SHOW);
        UpdateWindow(g_hKeyDlg);
    }
}

static void run_auto_command(const char *cmd) {
    char note_prompt[GEM_MAX_PROMPT];
    if (lstrcmpi(cmd, "PING") == 0) {
        do_ping_check();
    } else if (lstrcmpi(cmd, "KEYCHECK") == 0) {
        update_key_badge();
        init_welcome_text();
        set_status(lstrlen(g_api_key) > 0 ? g_key_badge : "Key: MISSING (run ./START.SH)");
        write_status_log("KEYCHECK", (const char FAR *)g_key_badge);
    } else if (strncmp(cmd, "ASK|", 4) == 0) {
        SetWindowText(g_hPrompt, (LPSTR)(cmd + 4));
        do_gemini_direct(cmd + 4);
    } else if (strncmp(cmd, "NOTE|", 5) == 0) {
        wsprintf(note_prompt, "Respond concisely to this Windows 3.1 Notepad text:\n%s", (LPSTR)(cmd + 5));
        SetWindowText(g_hPrompt, (LPSTR)(cmd + 5));
        do_gemini_direct(note_prompt);
    } else if (strncmp(cmd, "DREAM|", 6) == 0) {
        SetWindowText(g_hPrompt, (LPSTR)(cmd + 6));
        do_local_store(cmd + 6);
    } else {
        SetWindowText(g_hPrompt, (LPSTR)cmd);
        do_gemini_direct(cmd);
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
    if (cw < 200) cw = 200;
    if (ch < 160) ch = 160;
    if (g_hPrompt) {
        MoveWindow(g_hPrompt, 62, 10, cw - 72, 23, TRUE);
    }
    if (g_hOut) {
        out_h = ch - 102;
        if (out_h < 60) out_h = 60;
        MoveWindow(g_hOut, 10, 72, cw - 20, out_h, TRUE);
    }
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    HBRUSH br;
    HFONT old_font;
    HPEN pen_dk;
    HPEN pen_wh;
    HPEN old_pen;
    RECT rc;
    RECT r;
    int cw;
    int ch;
    HWND hBtn;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");

        g_hPrompt = CreateWindow("EDIT", "Explain Windows 3.1 protected mode in 2 crisp sentences.",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            62, 10, 496, 23, hWnd, (HMENU)ID_PROMPT, g_hInst, NULL);
        hBtn = CreateWindow("BUTTON", "Ask Gemini", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            10, 40, 88, 24, hWnd, (HMENU)ID_ASK, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Set Key", WS_CHILD | WS_VISIBLE,
            104, 40, 64, 24, hWnd, (HMENU)ID_SETKEY, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Local C6 Store", WS_CHILD | WS_VISIBLE,
            174, 40, 106, 24, hWnd, (HMENU)ID_STORE, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Ping", WS_CHILD | WS_VISIBLE,
            286, 40, 52, 24, hWnd, (HMENU)ID_PING, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hBtn = CreateWindow("BUTTON", "Copy", WS_CHILD | WS_VISIBLE,
            344, 40, 52, 24, hWnd, (HMENU)ID_COPY, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hBtn, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        g_hOut = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            10, 72, 548, 224, hWnd, (HMENU)ID_OUTPUT, g_hInst, NULL);
        if (g_hFontUI) {
            SendMessage(g_hPrompt, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
            SendMessage(g_hOut, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        }

        load_key_from_dos_env();
        if (net92_init() == NET92_OK) {
            g_net_ready = 1;
            if (lstrlen(g_api_key) > 0) {
                wsprintf(g_status, "NE2000 ready | %s | direct TLS 1.3 to " GEM_HOST, (LPSTR)g_key_badge);
            } else {
                lstrcpy(g_status, "NE2000 ready | Key: MISSING (run ./START.SH or click Set Key)");
            }
        } else {
            lstrcpy(g_status, "NE2000 unavailable (check dosbox-run.conf [ne2000])");
        }
        init_welcome_text();
        layout_controls(hWnd);

        if (g_auto_cmd[0]) {
            g_auto_mode = 1;
            SetTimer(hWnd, 2, 900, NULL);
        }
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        InvalidateRect(hWnd, NULL, TRUE);
        return 0;

    case WM_TIMER:
        if (wParam == 2) {
            KillTimer(hWnd, 2);
            run_auto_command(g_auto_cmd);
        }
        return 0;

    case WM_COMMAND:
        if (wParam == ID_ASK) {
            GetWindowText(g_hPrompt, g_prompt_buf, sizeof(g_prompt_buf));
            trim_crlf_near(g_prompt_buf);
            if (g_prompt_buf[0] == 0) {
                lstrcpy(g_prompt_buf, "Hello from Windows 3.1!");
            }
            do_gemini_direct(g_prompt_buf);
        } else if (wParam == ID_SETKEY) {
            open_key_dialog();
        } else if (wParam == ID_STORE) {
            GetWindowText(g_hPrompt, g_prompt_buf, sizeof(g_prompt_buf));
            trim_crlf_near(g_prompt_buf);
            do_local_store(g_prompt_buf);
        } else if (wParam == ID_PING) {
            do_ping_check();
        } else if (wParam == ID_COPY) {
            copy_out_clip();
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cw = rc.right - rc.left;
        ch = rc.bottom - rc.top;
        old_font = g_hFontUI ? (HFONT)SelectObject(hdc, g_hFontUI) : NULL;
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 10, 14, "Prompt:", 7);

        /* Key status indicator badge on button row (clear background first) */
        r.left = 404;
        r.top = 40;
        r.right = cw - 6;
        r.bottom = 66;
        FillRect(hdc, &r, (HBRUSH)GetStockObject(LTGRAY_BRUSH));
        br = CreateSolidBrush(lstrlen(g_api_key) > 0 ? RGB(0, 128, 0) : RGB(128, 0, 0));
        r.left = 408;
        r.top = 46;
        r.right = 420;
        r.bottom = 58;
        FillRect(hdc, &r, br);
        DeleteObject(br);
        TextOut(hdc, 425, 45, g_key_badge, lstrlen(g_key_badge));

        /* Bottom sunken status bar (erase interior before repainting text) */
        r.left = 11;
        r.top = ch - 24;
        r.right = cw - 10;
        r.bottom = ch - 6;
        FillRect(hdc, &r, (HBRUSH)GetStockObject(LTGRAY_BRUSH));
        pen_dk = CreatePen(PS_SOLID, 1, RGB(128, 128, 128));
        pen_wh = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        old_pen = (HPEN)SelectObject(hdc, pen_dk);
        MoveTo(hdc, 10, ch - 25);
        LineTo(hdc, cw - 10, ch - 25);
        MoveTo(hdc, 10, ch - 25);
        LineTo(hdc, 10, ch - 6);
        SelectObject(hdc, pen_wh);
        MoveTo(hdc, 10, ch - 6);
        LineTo(hdc, cw - 10, ch - 6);
        LineTo(hdc, cw - 10, ch - 25);
        SelectObject(hdc, old_pen);
        DeleteObject(pen_dk);
        DeleteObject(pen_wh);

        br = CreateSolidBrush(g_online ? RGB(0, 128, 0) :
            (g_waiting ? RGB(128, 128, 0) :
            (g_net_ready ? RGB(128, 128, 0) : RGB(128, 0, 0))));
        r.left = 16;
        r.top = ch - 20;
        r.right = 26;
        r.bottom = ch - 10;
        FillRect(hdc, &r, br);
        DeleteObject(br);
        r.left = 30;
        r.top = ch - 23;
        r.right = cw - 12;
        r.bottom = ch - 7;
        ExtTextOut(hdc, 32, ch - 21, ETO_CLIPPED, &r, g_status, lstrlen(g_status), NULL);

        if (old_font) {
            SelectObject(hdc, old_font);
        }
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 2);
        memset(g_api_key, 0, sizeof(g_api_key));
        if (g_hFontUI) {
            DeleteObject(g_hFontUI);
            g_hFontUI = NULL;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

static void check_auto_file(void) {
    HFILE hf;
    int n;
    hf = _lopen("C:\\WINDOWS\\GEMCMD.TXT", OF_READ);
    if (hf != HFILE_ERROR) {
        n = _lread(hf, g_auto_cmd, sizeof(g_auto_cmd) - 1);
        _lclose(hf);
        if (n > 0) {
            g_auto_cmd[n] = 0;
            trim_crlf_near(g_auto_cmd);
        }
    }
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    int rc_exit;
    (void)hPrev;

    g_hInst = hInst;
    g_roots_loaded = tls92_load_win16_roots(hInst);
    if (g_roots_loaded < 0) {
        g_roots_loaded = 0;
    }
    g_auto_cmd[0] = 0;
    if (lpCmd && lpCmd[0]) {
        lstrcpyn(g_auto_cmd, lpCmd, sizeof(g_auto_cmd));
        g_auto_cmd[sizeof(g_auto_cmd) - 1] = 0;
        trim_crlf_near(g_auto_cmd);
        if (strncmp(g_auto_cmd, "ASK:", 4) == 0) {
            g_auto_cmd[3] = '|';
        } else if (strncmp(g_auto_cmd, "DREAM:", 6) == 0) {
            g_auto_cmd[5] = '|';
        }
    } else {
        check_auto_file();
    }

    g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
    g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
    g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
    g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);
    if (!g_hRaw || !g_hBody || !g_hDisp || !g_hReq) {
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hDisp) GlobalFree(g_hDisp);
        if (g_hReq) GlobalFree(g_hReq);
        MessageBox(NULL, "Insufficient memory for TLS 1.3 buffers.", "GEMINI92", MB_ICONSTOP | MB_OK);
        return 1;
    }

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Gemini92Class";
    RegisterClass(&wc);

    wc.lpfnWndProc = KeyDlgProc;
    wc.lpszClassName = "GeminiKeyDlgClass";
    RegisterClass(&wc);

    hWnd = CreateWindow("Gemini92Class",
        "GEMINI92 - Direct TLS 1.3 Gemini API (Windows 3.1 Future Edition)",
        WS_OVERLAPPEDWINDOW, 48, 36, 618, 348, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    rc_exit = msg.wParam;

    memset(g_api_key, 0, sizeof(g_api_key));
    GlobalFree(g_hRaw);
    GlobalFree(g_hBody);
    GlobalFree(g_hDisp);
    GlobalFree(g_hReq);
    return rc_exit;
}
