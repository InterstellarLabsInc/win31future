#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/* WINDEV92.EXE - Self-Hosted Mini C 6.0 IDE with TLS 1.3 AI Fix (F1) */

#define ID_BTN_LOAD   101
#define ID_BTN_SAVE   102
#define ID_BTN_BUILD  103
#define ID_BTN_RUN    104
#define ID_BTN_CLEAR  105
#define ID_BTN_TMPL   106
#define ID_BTN_AIFIX  107
#define ID_BTN_APPLY  108
#define ID_BTN_UNDO   109
#define ID_BTN_KEY    110

#define ID_EDIT_SRC   201
#define ID_EDIT_OUT   202
#define ID_TIMER_BLD  301

#define ID_DLG_EDIT   701
#define ID_DLG_OK     702
#define ID_DLG_CLR    703
#define ID_DLG_CANCEL 704

#define SRC_PATH      "C:\\TMP\\SCRATCH.C"
#define DEF_PATH      "C:\\TMP\\SCRATCH.DEF"
#define BAT_PATH      "C:\\TMP\\BUILD92.BAT"
#define LOG_PATH      "C:\\TMP\\BUILD92.LOG"
#define DON_PATH      "C:\\TMP\\BUILD92.DON"
#define EXE_PATH      "C:\\TMP\\SCRATCH.EXE"

#define GEM_HOST      "generativelanguage.googleapis.com"
#define GEM_PORT      443
#define GEM_PATH      "/v1beta/models/gemini-3.8-flash:generateContent"
#define GEM_MAX_KEY   160

#define MAX_IO_BUF    8192UL
#define GEM_REQ_CAP   4096UL
#define GEM_RAW_CAP   32768UL
#define GEM_BODY_CAP  24576UL
#define GEM_DISP_CAP  20480UL

static HINSTANCE g_hInst = NULL;
static HWND g_hWnd = NULL;
static HWND g_hEditSrc = NULL;
static HWND g_hEditOut = NULL;
static HWND g_hBtnApply = NULL;
static HWND g_hBtnUndo = NULL;
static HWND g_hKeyDlg = NULL;
static HWND g_hKeyEdit = NULL;
static HFONT g_hFixed = NULL;

static HGLOBAL g_hReq = NULL;
static HGLOBAL g_hRaw = NULL;
static HGLOBAL g_hBody = NULL;
static HGLOBAL g_hDisp = NULL;
static HGLOBAL g_hFixCode = NULL;
static HGLOBAL g_hUndoSrc = NULL;

static int g_building = 0;
static int g_poll_ticks = 0;
static int g_roots_loaded = 0;
static int g_has_fix = 0;
static int g_has_undo = 0;
static int g_aifix_pending = 0;
static int g_last_http = 0;
static int g_x509_ok = 0;

static char g_api_key[GEM_MAX_KEY];
static char g_near_chunk[1024];
static char g_status[144] = "Ready  |  F1 = AI Fix over TLS 1.3";

static char g_tmpl_src[] =
    "#include <windows.h>\r\n"
    "\r\n"
    "long FAR PASCAL _export WndProc(HWND hWnd, UINT msg,\r\n"
    "                                WPARAM wParam, LPARAM lParam)\r\n"
    "{\r\n"
    "    HDC hdc;\r\n"
    "    PAINTSTRUCT ps;\r\n"
    "    HBRUSH hBr;\r\n"
    "    RECT rc;\r\n"
    "    (void)wParam;\r\n"
    "    (void)lParam;\r\n"
    "    switch (msg) {\r\n"
    "    case WM_PAINT:\r\n"
    "        hdc = BeginPaint(hWnd, &ps);\r\n"
    "        GetClientRect(hWnd, &rc);\r\n"
    "        hBr = CreateSolidBrush(RGB(0, 64, 128));\r\n"
    "        FillRect(hdc, &rc, hBr);\r\n"
    "        DeleteObject(hBr);\r\n"
    "        SetBkMode(hdc, TRANSPARENT);\r\n"
    "        SetTextColor(hdc, RGB(0, 255, 192));\r\n"
    "        TextOut(hdc, 24, 28, \"Hello from WINDEV92!\", 20);\r\n"
    "        SetTextColor(hdc, RGB(255, 255, 128));\r\n"
    "        TextOut(hdc, 24, 52, \"Built inside Windows 3.1 C 6.0\", 30);\r\n"
    "        EndPaint(hWnd, &ps);\r\n"
    "        return 0;\r\n"
    "    case WM_DESTROY:\r\n"
    "        PostQuitMessage(0);\r\n"
    "        return 0;\r\n"
    "    }\r\n"
    "    return DefWindowProc(hWnd, msg, wParam, lParam);\r\n"
    "}\r\n"
    "\r\n"
    "int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev,\r\n"
    "                   LPSTR lpCmd, int nShow)\r\n"
    "{\r\n"
    "    WNDCLASS wc;\r\n"
    "    HWND hWnd;\r\n"
    "    MSG msg;\r\n"
    "    (void)hPrev;\r\n"
    "    (void)lpCmd;\r\n"
    "    wc.style = CS_HREDRAW | CS_VREDRAW;\r\n"
    "    wc.lpfnWndProc = WndProc;\r\n"
    "    wc.cbClsExtra = 0;\r\n"
    "    wc.cbWndExtra = 0;\r\n"
    "    wc.hInstance = hInst;\r\n"
    "    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);\r\n"
    "    wc.hCursor = LoadCursor(NULL, IDC_ARROW);\r\n"
    "    wc.hbrBackground = GetStockObject(WHITE_BRUSH);\r\n"
    "    wc.lpszMenuName = NULL;\r\n"
    "    wc.lpszClassName = \"Scratch92Class\";\r\n"
    "    RegisterClass(&wc);\r\n"
    "    hWnd = CreateWindow(\"Scratch92Class\", \"Scratch92 App\",\r\n"
    "        WS_OVERLAPPEDWINDOW, 100, 100, 320, 150,\r\n"
    "        NULL, NULL, hInst, NULL);\r\n"
    "    ShowWindow(hWnd, nShow);\r\n"
    "    UpdateWindow(hWnd);\r\n"
    "    while (GetMessage(&msg, NULL, 0, 0)) {\r\n"
    "        TranslateMessage(&msg);\r\n"
    "        DispatchMessage(&msg);\r\n"
    "    }\r\n"
    "    return msg.wParam;\r\n"
    "}\r\n";

static char g_tmpl_def[] =
    "NAME         SCRATCH WINDOWAPI\r\n"
    "DESCRIPTION  'WinDev92 Scratch Application'\r\n"
    "EXETYPE      WINDOWS\r\n"
    "STUB         'WINSTUB.EXE'\r\n"
    "CODE         PRELOAD MOVEABLE DISCARDABLE\r\n"
    "DATA         PRELOAD MOVEABLE MULTIPLE\r\n"
    "HEAPSIZE     4096\r\n"
    "STACKSIZE    8192\r\n"
    "EXPORTS\r\n"
    "    WndProc  @1\r\n";

static char to_lower_ch(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int far_ieq_n(const char FAR *a, const char *b, unsigned int n)
{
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

static unsigned long far_strlen(const char FAR *s)
{
    unsigned long n;
    n = 0;
    while (s[n] != 0) {
        n++;
    }
    return n;
}

static void far_copy_from_near(char FAR *dst, const char *src, unsigned long len)
{
    unsigned long i;
    for (i = 0; i < len; i++) {
        dst[i] = src[i];
    }
}

static void far_append_cstr(char FAR *dst, unsigned long *pos, unsigned long cap, const char *s)
{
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

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char ch)
{
    if (*pos + 1 < cap) {
        dst[*pos] = ch;
        (*pos)++;
        dst[*pos] = 0;
    }
}

static void far_append_ulong(char FAR *dst, unsigned long *pos, unsigned long cap, unsigned long val)
{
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

static void copy_str(char *dst, const char *src, int max_len)
{
    int i;
    i = 0;
    while (i < max_len - 1 && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void trim_crlf_near(char *raw)
{
    int len;
    len = lstrlen(raw);
    while (len > 0 && (raw[len - 1] == '\r' || raw[len - 1] == '\n' ||
           raw[len - 1] == ' ' || raw[len - 1] == '\t')) {
        raw[--len] = 0;
    }
}

static void set_status(const char *msg)
{
    copy_str(g_status, msg, (int)sizeof(g_status));
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, FALSE);
        UpdateWindow(g_hWnd);
    }
}

static int file_exists(const char *path)
{
    HFILE hf;
    hf = _lopen(path, OF_READ);
    if (hf == HFILE_ERROR) {
        return 0;
    }
    _lclose(hf);
    return 1;
}

static void write_str_file(const char *path, const char *data, UINT len)
{
    HFILE hf;
    hf = _lcreat(path, 0);
    if (hf != HFILE_ERROR) {
        _lwrite(hf, (LPSTR)data, len);
        _lclose(hf);
    }
}

static void read_file_to_edit(const char *path, HWND hEdit, int *out_bytes)
{
    HFILE hf;
    HGLOBAL hMem;
    LPSTR lpBuf;
    UINT got;
    UINT total;

    if (out_bytes) {
        *out_bytes = 0;
    }
    hf = _lopen(path, OF_READ);
    if (hf == HFILE_ERROR) {
        return;
    }
    hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, MAX_IO_BUF);
    if (!hMem) {
        _lclose(hf);
        return;
    }
    lpBuf = (LPSTR)GlobalLock(hMem);
    total = 0;
    if (lpBuf) {
        while (total < (UINT)(MAX_IO_BUF - 1)) {
            got = _lread(hf, lpBuf + total, (UINT)(MAX_IO_BUF - 1 - total));
            if (got == 0 || got == (UINT)HFILE_ERROR) {
                break;
            }
            total += got;
        }
        lpBuf[total] = '\0';
        SetWindowText(hEdit, lpBuf);
        GlobalUnlock(hMem);
    }
    GlobalFree(hMem);
    _lclose(hf);
    if (out_bytes) {
        *out_bytes = (int)total;
    }
}

static int save_edit_to_file(HWND hEdit, const char *path, int *out_bytes)
{
    HFILE hf;
    HGLOBAL hMem;
    LPSTR lpBuf;
    int len;
    UINT wrote;

    if (out_bytes) {
        *out_bytes = 0;
    }
    len = GetWindowTextLength(hEdit);
    if (len >= (int)MAX_IO_BUF) {
        len = (int)MAX_IO_BUF - 1;
    }
    hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)(len + 2));
    if (!hMem) {
        return 0;
    }
    lpBuf = (LPSTR)GlobalLock(hMem);
    if (!lpBuf) {
        GlobalFree(hMem);
        return 0;
    }
    GetWindowText(hEdit, lpBuf, len + 1);
    hf = _lcreat(path, 0);
    if (hf == HFILE_ERROR) {
        GlobalUnlock(hMem);
        GlobalFree(hMem);
        return 0;
    }
    wrote = _lwrite(hf, lpBuf, (UINT)lstrlen(lpBuf));
    _lclose(hf);
    GlobalUnlock(hMem);
    GlobalFree(hMem);
    if (out_bytes) {
        *out_bytes = (int)wrote;
    }
    return 1;
}

static void load_key_from_dos_env(void)
{
    LPSTR env;
    LPSTR p;
    const char *target;
    int tlen;
    int i;
    int match;
    int vlen;

    target = "GEMINI_API_KEY";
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
}

static void scrub_key_in_far(char FAR *buf, unsigned long cap)
{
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

static int wd_tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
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

static int wd_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void json_append_escaped_far(char FAR *dst, unsigned long *pos, unsigned long cap,
                                    const char FAR *src, unsigned long max_src)
{
    static const char hex[] = "0123456789abcdef";
    unsigned char ch;
    unsigned long i;

    for (i = 0; i < max_src && src[i] != 0; i++) {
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
            /* skip CR, LF becomes \n */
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

static void json_append_escaped_near(char FAR *dst, unsigned long *pos, unsigned long cap, const char *src)
{
    json_append_escaped_far(dst, pos, cap, (const char FAR *)src, (unsigned long)lstrlen(src));
}

static int hex_val(char c)
{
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

static unsigned long parse_hex4(const char FAR *p)
{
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

static void append_unicode_cp(char FAR *out, unsigned long *opos, unsigned long cap, unsigned long cp)
{
    if (cp == '\n') {
        far_append_cstr(out, opos, cap, "\r\n");
    } else if (cp == '\r') {
        /* ignore */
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
    } else if (cp == 0x2026UL) {
        far_append_cstr(out, opos, cap, "...");
    } else {
        far_append_ch(out, opos, cap, '?');
    }
}

static void decode_json_string(const char FAR *json, unsigned long jlen, unsigned long pos,
                               char FAR *out, unsigned long out_cap)
{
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
            } else if (esc == 'n') {
                far_append_cstr(out, &opos, out_cap, "\r\n");
            } else if (esc == 'r' || esc == 'b') {
                /* skip */
            } else if (esc == 't') {
                far_append_cstr(out, &opos, out_cap, "    ");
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
            pos += 4;
            far_append_ch(out, &opos, out_cap, '?');
        } else {
            pos++;
            far_append_ch(out, &opos, out_cap, '?');
        }
    }
    out[opos] = 0;
}

static void skip_json_ws(const char FAR *json, unsigned long jlen, unsigned long *p)
{
    char c;
    while (*p < jlen) {
        c = json[*p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            (*p)++;
        } else {
            break;
        }
    }
}

static int json_find_str(const char FAR *json, unsigned long jlen,
                         const char *scope_key, const char *target_key,
                         char FAR *out, unsigned long out_cap)
{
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

static unsigned long find_hdr_end(const char FAR *raw, unsigned long len, unsigned long *hdr_skip)
{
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

static int parse_http_status(const char FAR *raw, unsigned long hdr_end)
{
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

static int header_is_chunked(const char FAR *raw, unsigned long hdr_end)
{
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

static unsigned long header_content_length(const char FAR *raw, unsigned long hdr_end, int *found)
{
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

static int chunked_is_complete(const char FAR *src, unsigned long len)
{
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
                                    char FAR *dst, unsigned long dcap)
{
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

/* Extract fenced ```c ... ``` code block from Gemini response into lpFix. */
static unsigned long extract_code_block(const char FAR *src, char FAR *dst, unsigned long dcap)
{
    unsigned long i;
    unsigned long len;
    unsigned long start;
    unsigned long end;
    unsigned long out;
    int found;

    len = far_strlen(src);
    found = 0;
    start = 0;
    end = 0;

    for (i = 0; i + 2 < len; i++) {
        if (src[i] == '`' && src[i + 1] == '`' && src[i + 2] == '`') {
            i += 3;
            while (i < len && src[i] != '\n' && src[i] != '\r') {
                i++;
            }
            if (i < len && src[i] == '\r') {
                i++;
            }
            if (i < len && src[i] == '\n') {
                i++;
            }
            start = i;
            found = 1;
            break;
        }
    }

    if (found) {
        for (i = start; i + 2 < len; i++) {
            if (src[i] == '`' && src[i + 1] == '`' && src[i + 2] == '`') {
                end = i;
                break;
            }
        }
        if (end == 0) {
            end = len;
        }
    } else {
        /* Fallback: if reply begins with #include or /*, treat full reply as code */
        i = 0;
        while (i < len && (src[i] == ' ' || src[i] == '\t' || src[i] == '\r' || src[i] == '\n')) {
            i++;
        }
        if (i + 8 < len && (far_ieq_n(src + i, "#include", 8) || (src[i] == '/' && src[i + 1] == '*'))) {
            start = i;
            end = len;
            found = 1;
        }
    }

    if (!found || end <= start) {
        dst[0] = 0;
        return 0;
    }

    out = 0;
    for (i = start; i < end && out + 2 < dcap; i++) {
        dst[out++] = src[i];
    }
    while (out > 0 && (dst[out - 1] == ' ' || dst[out - 1] == '\t' ||
           dst[out - 1] == '\r' || dst[out - 1] == '\n')) {
        out--;
    }
    if (out + 2 < dcap) {
        dst[out++] = '\r';
        dst[out++] = '\n';
    }
    dst[out] = 0;
    return out;
}

static void update_fix_buttons(void)
{
    if (g_hBtnApply) {
        EnableWindow(g_hBtnApply, g_has_fix ? TRUE : FALSE);
    }
    if (g_hBtnUndo) {
        EnableWindow(g_hBtnUndo, g_has_undo ? TRUE : FALSE);
    }
}

static void open_key_dialog(void)
{
    if (g_hKeyDlg && IsWindow(g_hKeyDlg)) {
        SetActiveWindow(g_hKeyDlg);
        return;
    }
    g_hKeyDlg = CreateWindow("WinDev92KeyDlg", "Gemini API Key (Memory Only)",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        120, 120, 348, 126, g_hWnd, NULL, g_hInst, NULL);
}

static void do_ai_fix(void)
{
    unsigned char ip[4];
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char FAR *lpReq;
    char FAR *lpRaw;
    char FAR *lpBody;
    char FAR *lpDisp;
    char FAR *lpFix;
    char FAR *lpSrc;
    char FAR *lpLog;
    HGLOBAL hSrc;
    HGLOBAL hLog;
    unsigned long req_pos;
    unsigned long body_pos;
    unsigned long body_len;
    unsigned long sent;
    unsigned long clen;
    unsigned long hdr_end;
    unsigned long hdr_skip;
    unsigned long total;
    unsigned long chunk_off;
    unsigned long fix_len;
    unsigned long src_len;
    unsigned long log_len;
    unsigned int to_send;
    int got_hdr;
    int is_chunked;
    int has_cl;
    int r;
    int st;
    int ok_text;
    char ip_str[20];
    char msg_buf[180];

    if (g_building) {
        set_status("Wait for build to finish before running AI Fix");
        return;
    }
    if (lstrlen(g_api_key) == 0) {
        g_aifix_pending = 1;
        set_status("Enter GEMINI_API_KEY in memory (or set DOS env var)");
        open_key_dialog();
        return;
    }
    g_aifix_pending = 0;

    hSrc = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, MAX_IO_BUF);
    hLog = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 4096UL);
    if (!hSrc || !hLog) {
        if (hSrc) GlobalFree(hSrc);
        if (hLog) GlobalFree(hLog);
        set_status("Out of memory preparing AI Fix request");
        return;
    }
    lpSrc = (char FAR *)GlobalLock(hSrc);
    lpLog = (char FAR *)GlobalLock(hLog);
    src_len = (unsigned long)GetWindowTextLength(g_hEditSrc);
    if (src_len >= MAX_IO_BUF) {
        src_len = MAX_IO_BUF - 1;
    }
    GetWindowText(g_hEditSrc, (LPSTR)lpSrc, (int)(src_len + 1));
    log_len = (unsigned long)GetWindowTextLength(g_hEditOut);
    if (log_len >= 4095UL) {
        log_len = 4095UL;
    }
    GetWindowText(g_hEditOut, (LPSTR)lpLog, (int)(log_len + 1));

    lpReq = (char FAR *)GlobalLock(g_hReq);
    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    lpBody = (char FAR *)GlobalLock(g_hBody);
    lpDisp = (char FAR *)GlobalLock(g_hDisp);
    lpFix = (char FAR *)GlobalLock(g_hFixCode);

    if (!lpSrc || !lpLog || !lpReq || !lpRaw || !lpBody || !lpDisp || !lpFix) {
        if (lpSrc) GlobalUnlock(hSrc);
        if (lpLog) GlobalUnlock(hLog);
        GlobalFree(hSrc);
        GlobalFree(hLog);
        if (lpReq) GlobalUnlock(g_hReq);
        if (lpRaw) GlobalUnlock(g_hRaw);
        if (lpBody) GlobalUnlock(g_hBody);
        if (lpDisp) GlobalUnlock(g_hDisp);
        if (lpFix) GlobalUnlock(g_hFixCode);
        set_status("Out of global memory");
        return;
    }

    body_pos = 0;
    lpBody[0] = 0;
    far_append_cstr(lpBody, &body_pos, GEM_BODY_CAP, "{\"contents\":[{\"parts\":[{\"text\":\"");
    json_append_escaped_near(lpBody, &body_pos, GEM_BODY_CAP,
        "You are fixing a 16-bit Windows 3.1 Microsoft C 6.0 (pure ANSI C89, -AM -G2sw) program. "
        "Rules: NO // comments, declare ALL locals at top of block, NO 64-bit ints, keep WinMain & WndProc _export. "
        "Return the complete corrected C source inside a ```c fenced code block, followed by a 1-2 line explanation.\n\n"
        "=== COMPILER LOG ===\n");
    json_append_escaped_far(lpBody, &body_pos, GEM_BODY_CAP, lpLog, 2000UL);
    json_append_escaped_near(lpBody, &body_pos, GEM_BODY_CAP, "\n\n=== SOURCE (SCRATCH.C) ===\n");
    json_append_escaped_far(lpBody, &body_pos, GEM_BODY_CAP, lpSrc, 6000UL);
    far_append_cstr(lpBody, &body_pos, GEM_BODY_CAP, "\"}]}]}");

    GlobalUnlock(hSrc);
    GlobalUnlock(hLog);
    GlobalFree(hSrc);
    GlobalFree(hLog);

    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    SetWindowText(g_hEditOut, "AI Fix: resolving " GEM_HOST " over TLS 1.3...");
    set_status("DNS resolving " GEM_HOST " ...");

    tls = NULL;
    tcp.open = 0;
    g_last_http = 0;
    g_x509_ok = 0;

    r = net92_dns(GEM_HOST, ip);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg_buf, "AI Fix DNS failed: %s", (LPSTR)net92_last_err());
        SetWindowText(g_hEditOut, msg_buf);
        set_status(msg_buf);
        goto cleanup;
    }

    wsprintf(ip_str, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    wsprintf(msg_buf, "AI Fix: TCP connecting %s:443 ...", (LPSTR)ip_str);
    set_status(msg_buf);

    r = net92_tcp_connect(&tcp, ip, GEM_PORT, 10000);
    if (r != NET92_OK) {
        SetCursor(old_cur);
        wsprintf(msg_buf, "AI Fix TCP failed: %s", (LPSTR)net92_last_err());
        SetWindowText(g_hEditOut, msg_buf);
        set_status(msg_buf);
        goto cleanup;
    }

    set_status("AI Fix: TLS 1.3 handshake (X25519 + ChaCha20 + X.509) ...");
    r = tls92_connect(&tls, wd_tls_send_cb, wd_tls_recv_cb, &tcp, GEM_HOST);
    if (r != TLS92_OK || !tls) {
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        wsprintf(msg_buf, "AI Fix TLS failed: %s", (LPSTR)tls92_last_err(tls));
        if (tls) {
            tls92_close(tls);
        }
        SetWindowText(g_hEditOut, msg_buf);
        set_status(msg_buf);
        goto cleanup;
    }
    g_x509_ok = tls92_cert_verified(tls);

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
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "User-Agent: WinDev92/2.0 (Windows 3.1)\r\n");
    far_append_cstr(lpReq, &req_pos, GEM_REQ_CAP, "Connection: close\r\n\r\n");

    set_status("AI Fix: sending C 6.0 source + log over TLS 1.3 ...");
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
        sent += (unsigned long)r;
    }

    if (r >= 0) {
        sent = 0;
        while (sent < body_pos) {
            to_send = (unsigned int)((body_pos - sent > sizeof(g_near_chunk)) ? sizeof(g_near_chunk) : (body_pos - sent));
            for (chunk_off = 0; chunk_off < to_send; chunk_off++) {
                g_near_chunk[chunk_off] = lpBody[sent + chunk_off];
            }
            r = tls92_send(tls, (const unsigned char *)g_near_chunk, to_send);
            if (r < 0) {
                break;
            }
            sent += (unsigned long)r;
        }
    }

    /* Wipe API key header buffer immediately after transmission */
    for (chunk_off = 0; chunk_off < req_pos; chunk_off++) {
        lpReq[chunk_off] = 0;
    }

    if (r < 0) {
        wsprintf(msg_buf, "AI Fix TLS send failed: %s", (LPSTR)tls92_last_err(tls));
        tls92_close(tls);
        net92_tcp_close(&tcp);
        SetCursor(old_cur);
        SetWindowText(g_hEditOut, msg_buf);
        set_status(msg_buf);
        goto cleanup;
    }

    set_status("AI Fix: awaiting Gemini response ...");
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

    if (total == 0) {
        set_status("AI Fix: empty TLS response");
        SetWindowText(g_hEditOut, "Empty response from Gemini API.");
        goto cleanup;
    }

    hdr_end = find_hdr_end(lpRaw, total, &hdr_skip);
    st = parse_http_status(lpRaw, hdr_end);
    g_last_http = st;

    if (hdr_skip > 0) {
        body_len = total - (hdr_end + hdr_skip);
        if (header_is_chunked(lpRaw, hdr_end)) {
            body_len = decode_chunked(lpRaw + hdr_end + hdr_skip, body_len, lpBody, GEM_BODY_CAP);
        } else {
            if (body_len >= GEM_BODY_CAP) {
                body_len = GEM_BODY_CAP - 1;
            }
            for (chunk_off = 0; chunk_off < body_len; chunk_off++) {
                lpBody[chunk_off] = lpRaw[hdr_end + hdr_skip + chunk_off];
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
        scrub_key_in_far(lpDisp, GEM_DISP_CAP);
        if (ok_text) {
            fix_len = extract_code_block(lpDisp, lpFix, MAX_IO_BUF);
            g_has_fix = (fix_len > 0) ? 1 : 0;
            update_fix_buttons();
            SetWindowText(g_hEditOut, (LPCSTR)lpDisp);
            if (g_has_fix) {
                wsprintf(msg_buf, "AI Fix ready (%lu B) - click Apply Fix | HTTP 200 | %s",
                         fix_len, (LPSTR)(g_x509_ok ? "X.509 OK" : "TLS 1.3"));
            } else {
                wsprintf(msg_buf, "AI response received (no fenced code block) | HTTP 200 | %s",
                         (LPSTR)(g_x509_ok ? "X.509 OK" : "TLS 1.3"));
            }
            set_status(msg_buf);
        } else {
            SetWindowText(g_hEditOut, (LPCSTR)lpBody);
            set_status("AI Fix HTTP 200 (unparsed JSON)");
        }
    } else {
        ok_text = json_find_str(lpBody, body_len, "error", "message", lpDisp, GEM_DISP_CAP);
        scrub_key_in_far(lpDisp, GEM_DISP_CAP);
        wsprintf(msg_buf, "AI Fix HTTP %d | %s", st,
                 (LPSTR)(g_x509_ok ? "X.509 OK" : "TLS 1.3"));
        if (ok_text) {
            SetWindowText(g_hEditOut, (LPCSTR)lpDisp);
        } else {
            SetWindowText(g_hEditOut, (LPCSTR)lpBody);
        }
        set_status(msg_buf);
    }

cleanup:
    GlobalUnlock(g_hReq);
    GlobalUnlock(g_hRaw);
    GlobalUnlock(g_hBody);
    GlobalUnlock(g_hDisp);
    GlobalUnlock(g_hFixCode);
}

static void do_apply_fix(void)
{
    char FAR *lpFix;
    char FAR *lpUndo;
    int old_len;
    char msg[96];

    if (!g_has_fix) {
        set_status("No AI Fix ready yet - press F1 or click AI Fix");
        return;
    }
    lpUndo = (char FAR *)GlobalLock(g_hUndoSrc);
    lpFix = (char FAR *)GlobalLock(g_hFixCode);
    if (!lpUndo || !lpFix) {
        if (lpUndo) GlobalUnlock(g_hUndoSrc);
        if (lpFix) GlobalUnlock(g_hFixCode);
        return;
    }
    old_len = GetWindowTextLength(g_hEditSrc);
    if (old_len >= (int)MAX_IO_BUF) {
        old_len = (int)MAX_IO_BUF - 1;
    }
    GetWindowText(g_hEditSrc, (LPSTR)lpUndo, old_len + 1);
    g_has_undo = 1;

    SetWindowText(g_hEditSrc, (LPCSTR)lpFix);
    wsprintf(msg, "Applied AI Fix (%lu bytes) - click Build! (Undo available)",
             far_strlen(lpFix));
    GlobalUnlock(g_hFixCode);
    GlobalUnlock(g_hUndoSrc);
    update_fix_buttons();
    set_status(msg);
}

static void do_undo_fix(void)
{
    char FAR *lpUndo;
    if (!g_has_undo) {
        return;
    }
    lpUndo = (char FAR *)GlobalLock(g_hUndoSrc);
    if (lpUndo) {
        SetWindowText(g_hEditSrc, (LPCSTR)lpUndo);
        GlobalUnlock(g_hUndoSrc);
        g_has_undo = 0;
        update_fix_buttons();
        set_status("Reverted source to pre-AI-Fix buffer");
    }
}

static void do_load(void)
{
    int bytes;
    char msg[96];

    if (!file_exists(SRC_PATH)) {
        SetWindowText(g_hEditOut, "Cannot open C:\\TMP\\SCRATCH.C\r\nClick Tmpl or Save to create it.");
        set_status("Load failed: file not found");
        return;
    }
    read_file_to_edit(SRC_PATH, g_hEditSrc, &bytes);
    wsprintf(msg, "Loaded %s (%d bytes)", (LPSTR)SRC_PATH, bytes);
    set_status(msg);
}

static void do_save(void)
{
    int bytes;
    char msg[96];

    if (save_edit_to_file(g_hEditSrc, SRC_PATH, &bytes)) {
        wsprintf(msg, "Saved %s (%d bytes)", (LPSTR)SRC_PATH, bytes);
        set_status(msg);
    } else {
        set_status("Save failed! Check C:\\TMP exists");
    }
}

static void do_build(void)
{
    int bytes;
    UINT exec_ret;
    OFSTRUCT of;
    char emsg[96];
    static char bat[] =
        "@echo off\r\n"
        "set PATH=C:\\WIN31\\DEV\\TOOLS;C:\\\r\n"
        "set INCLUDE=C:\\WIN31\\CORE\\INC;C:\\WIN31\\DEV\\INC\r\n"
        "set LIB=C:\\WIN31\\CORE\\LIBW;C:\\WIN31\\DEV\\LIB\r\n"
        "set TMP=C:\\TMP\r\n"
        "set TEMP=C:\\TMP\r\n"
        "cd \\TMP\r\n"
        "if exist SCRATCH.EXE del SCRATCH.EXE\r\n"
        "if exist SCRATCH.OBJ del SCRATCH.OBJ\r\n"
        "if exist BUILD92.DON del BUILD92.DON\r\n"
        "echo === CL C 6.0 BUILD === > C:\\TMP\\BUILD92.LOG\r\n"
        "cl -c -G2sw -W2 -AM -Oas -Zp SCRATCH.C < nul >> C:\\TMP\\BUILD92.LOG\r\n"
        "if not exist SCRATCH.OBJ goto end\r\n"
        "echo === LINK === >> C:\\TMP\\BUILD92.LOG\r\n"
        "link /NOD /AL:16 SCRATCH.OBJ, SCRATCH.EXE, SCRATCH.MAP, libw mlibcew toolhelp, SCRATCH.DEF; < nul >> C:\\TMP\\BUILD92.LOG\r\n"
        "if not exist SCRATCH.EXE goto end\r\n"
        "echo === RC -31 === >> C:\\TMP\\BUILD92.LOG\r\n"
        "rc -31 SCRATCH.EXE < nul >> C:\\TMP\\BUILD92.LOG\r\n"
        ":end\r\n"
        "echo DONE > C:\\TMP\\BUILD92.DON\r\n";

    if (g_building) {
        set_status("Build already in progress...");
        return;
    }
    if (!save_edit_to_file(g_hEditSrc, SRC_PATH, &bytes)) {
        set_status("Build aborted: could not save SCRATCH.C");
        return;
    }
    if (!file_exists(DEF_PATH)) {
        write_str_file(DEF_PATH, g_tmpl_def, (UINT)lstrlen(g_tmpl_def));
    }
    write_str_file(BAT_PATH, bat, (UINT)lstrlen(bat));
    write_str_file(LOG_PATH, "Invoking CL / LINK / RC via COMMAND.COM...\r\n", 44);
    OpenFile(DON_PATH, &of, OF_DELETE);
    SetWindowText(g_hEditOut, "Building C:\\TMP\\SCRATCH.C via C 6.0 toolchain...\r\nWaiting for C:\\TMP\\BUILD92.DON...");

    exec_ret = WinExec("COMMAND.COM /C C:\\TMP\\BUILD92.BAT", SW_SHOWMINNOACTIVE);
    if (exec_ret <= 31) {
        wsprintf(emsg, "WinExec failed (err=%u). Check C:\\TMP\\BUILD92.BAT", exec_ret);
        SetWindowText(g_hEditOut, emsg);
        set_status("Build launch failed");
        return;
    }
    g_building = 1;
    g_poll_ticks = 0;
    SetTimer(g_hWnd, ID_TIMER_BLD, 400, NULL);
    set_status("Building SCRATCH.C...");
}

static void do_run(void)
{
    UINT ret;
    char msg[96];

    if (!file_exists(EXE_PATH)) {
        SetWindowText(g_hEditOut, "C:\\TMP\\SCRATCH.EXE not found.\r\nClick Build first.");
        set_status("Run failed: SCRATCH.EXE missing");
        return;
    }
    ret = WinExec(EXE_PATH, SW_SHOWNORMAL);
    if (ret <= 31) {
        wsprintf(msg, "Run failed (WinExec err=%u)", ret);
        set_status(msg);
    } else {
        set_status("Launched C:\\TMP\\SCRATCH.EXE");
    }
}

static void layout_controls(HWND hWnd)
{
    RECT rc;
    int w;
    int h;
    int src_h;
    int out_y;
    int out_h;

    GetClientRect(hWnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 300) {
        w = 300;
    }
    if (h < 220) {
        h = 220;
    }
    src_h = ((h - 90) * 60) / 100;
    if (src_h < 70) {
        src_h = 70;
    }
    out_y = 48 + src_h + 18;
    out_h = h - out_y - 22;
    if (out_h < 50) {
        out_h = 50;
    }
    if (g_hEditSrc) {
        MoveWindow(g_hEditSrc, 8, 48, w - 16, src_h, TRUE);
    }
    if (g_hEditOut) {
        MoveWindow(g_hEditOut, 8, out_y, w - 16, out_h, TRUE);
    }
}

long FAR PASCAL _export KeyDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char tmp[GEM_MAX_KEY];
    int retry;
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
            retry = g_aifix_pending;
            g_aifix_pending = 0;
            DestroyWindow(hDlg);
            g_hKeyDlg = NULL;
            if (lstrlen(g_api_key) > 0) {
                set_status("GEMINI_API_KEY set in memory (never saved)");
                if (retry) {
                    PostMessage(g_hWnd, WM_COMMAND, ID_BTN_AIFIX, 0);
                }
            } else {
                set_status("GEMINI_API_KEY cleared from memory");
            }
        } else if (wParam == ID_DLG_CLR) {
            memset(g_api_key, 0, sizeof(g_api_key));
            SetWindowText(g_hKeyEdit, "");
            g_aifix_pending = 0;
            DestroyWindow(hDlg);
            g_hKeyDlg = NULL;
            set_status("GEMINI_API_KEY cleared from memory");
        } else if (wParam == ID_DLG_CANCEL) {
            SetWindowText(g_hKeyEdit, "");
            g_aifix_pending = 0;
            DestroyWindow(hDlg);
            g_hKeyDlg = NULL;
            set_status("AI Fix needs GEMINI_API_KEY (click Key or set DOS env)");
        }
        return 0;

    case WM_CLOSE:
        SetWindowText(g_hKeyEdit, "");
        g_aifix_pending = 0;
        DestroyWindow(hDlg);
        g_hKeyDlg = NULL;
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    RECT bar;
    HBRUSH hBr;
    int bytes;
    int out_y;
    int src_h;
    int h;
    char msgbuf[128];

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        CreateWindow("BUTTON", "Load",       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            8,   6, 46, 22, hWnd, (HMENU)ID_BTN_LOAD,  g_hInst, NULL);
        CreateWindow("BUTTON", "Save",       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            56,  6, 46, 22, hWnd, (HMENU)ID_BTN_SAVE,  g_hInst, NULL);
        CreateWindow("BUTTON", "Build",      WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            104, 6, 48, 22, hWnd, (HMENU)ID_BTN_BUILD, g_hInst, NULL);
        CreateWindow("BUTTON", "Run",        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            154, 6, 40, 22, hWnd, (HMENU)ID_BTN_RUN,   g_hInst, NULL);
        CreateWindow("BUTTON", "Clr",        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            196, 6, 36, 22, hWnd, (HMENU)ID_BTN_CLEAR, g_hInst, NULL);
        CreateWindow("BUTTON", "Tmpl",       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            234, 6, 46, 22, hWnd, (HMENU)ID_BTN_TMPL,  g_hInst, NULL);
        CreateWindow("BUTTON", "AI Fix [F1]", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            286, 6, 86, 22, hWnd, (HMENU)ID_BTN_AIFIX, g_hInst, NULL);
        g_hBtnApply = CreateWindow("BUTTON", "Apply Fix", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            374, 6, 72, 22, hWnd, (HMENU)ID_BTN_APPLY, g_hInst, NULL);
        g_hBtnUndo = CreateWindow("BUTTON", "Undo",       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            448, 6, 44, 22, hWnd, (HMENU)ID_BTN_UNDO,  g_hInst, NULL);
        CreateWindow("BUTTON", "Key",        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            496, 6, 42, 22, hWnd, (HMENU)ID_BTN_KEY,   g_hInst, NULL);

        g_hEditSrc = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN,
            8, 48, 600, 200, hWnd, (HMENU)ID_EDIT_SRC, g_hInst, NULL);

        g_hEditOut = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
            8, 268, 600, 120, hWnd, (HMENU)ID_EDIT_OUT, g_hInst, NULL);

        g_hFixed = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
        SendMessage(g_hEditSrc, WM_SETFONT, (WPARAM)g_hFixed, MAKELPARAM(TRUE, 0));
        SendMessage(g_hEditOut, WM_SETFONT, (WPARAM)g_hFixed, MAKELPARAM(TRUE, 0));

        update_fix_buttons();
        if (file_exists(SRC_PATH)) {
            do_load();
        } else {
            SetWindowText(g_hEditSrc, g_tmpl_src);
        }
        wsprintf(msgbuf,
            "WinDev92 C 6.0 IDE + Direct TLS 1.3 AI Fix\r\n"
            "Target: C:\\TMP\\SCRATCH.C -> C:\\TMP\\SCRATCH.EXE\r\n"
            "TLS 1.3 Roots: %d loaded | API Key: %s\r\n"
            "Press F1 or click AI Fix after a build error, then Apply Fix.",
            g_roots_loaded,
            (LPSTR)(lstrlen(g_api_key) > 0 ? "SET (env)" : "MISSING (click Key)"));
        SetWindowText(g_hEditOut, msgbuf);
        wsprintf(msgbuf, "Ready | F1=AI Fix | Roots=%d | Key=%s",
                 g_roots_loaded, (LPSTR)(lstrlen(g_api_key) > 0 ? "SET" : "MISSING"));
        set_status(msgbuf);
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_BTN_LOAD:
            do_load();
            break;
        case ID_BTN_SAVE:
            do_save();
            break;
        case ID_BTN_BUILD:
            do_build();
            break;
        case ID_BTN_RUN:
            do_run();
            break;
        case ID_BTN_CLEAR:
            SetWindowText(g_hEditSrc, "");
            set_status("Editor cleared");
            break;
        case ID_BTN_TMPL:
            SetWindowText(g_hEditSrc, g_tmpl_src);
            set_status("Template restored  |  Click Save or Build");
            break;
        case ID_BTN_AIFIX:
            do_ai_fix();
            break;
        case ID_BTN_APPLY:
            do_apply_fix();
            break;
        case ID_BTN_UNDO:
            do_undo_fix();
            break;
        case ID_BTN_KEY:
            g_aifix_pending = 0;
            open_key_dialog();
            break;
        }
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER_BLD && g_building) {
            g_poll_ticks++;
            if (file_exists(DON_PATH)) {
                KillTimer(hWnd, ID_TIMER_BLD);
                g_building = 0;
                read_file_to_edit(LOG_PATH, g_hEditOut, &bytes);
                if (file_exists(EXE_PATH)) {
                    set_status("Build OK! C:\\TMP\\SCRATCH.EXE ready  (click Run)");
                } else {
                    set_status("Build errors! Press F1 / AI Fix for Gemini diagnosis");
                }
            } else if (g_poll_ticks > 100) {
                KillTimer(hWnd, ID_TIMER_BLD);
                g_building = 0;
                read_file_to_edit(LOG_PATH, g_hEditOut, &bytes);
                wsprintf(msgbuf, "Build timed out (%d polls) - check log", g_poll_ticks);
                set_status(msgbuf);
            }
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        h = rc.bottom - rc.top;
        src_h = ((h - 90) * 60) / 100;
        if (src_h < 70) {
            src_h = 70;
        }
        out_y = 48 + src_h + 2;

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 128));
        TextOut(hdc, 10, 32, "Source: C:\\TMP\\SCRATCH.C", 24);
        TextOut(hdc, 10, out_y, "Build Output / AI Fix Diagnosis (F1):", 37);

        bar.left = 0;
        bar.right = rc.right;
        bar.top = rc.bottom - 20;
        bar.bottom = rc.bottom;
        hBr = CreateSolidBrush(RGB(192, 192, 192));
        FillRect(hdc, &bar, hBr);
        DeleteObject(hBr);

        MoveTo(hdc, 0, bar.top);
        LineTo(hdc, rc.right, bar.top);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOut(hdc, 8, bar.top + 3, g_status, lstrlen(g_status));
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        if (g_building) {
            KillTimer(hWnd, ID_TIMER_BLD);
        }
        memset(g_api_key, 0, sizeof(g_api_key));
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)hPrev;
    (void)lpCmd;

    g_hInst = hInst;
    g_hReq = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_REQ_CAP);
    g_hRaw = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_RAW_CAP);
    g_hBody = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_BODY_CAP);
    g_hDisp = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, GEM_DISP_CAP);
    g_hFixCode = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, MAX_IO_BUF);
    g_hUndoSrc = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, MAX_IO_BUF);

    load_key_from_dos_env();
    g_roots_loaded = tls92_load_win16_roots(hInst);

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "WinDev92Class";
    RegisterClass(&wc);

    wc.lpfnWndProc = KeyDlgProc;
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszClassName = "WinDev92KeyDlg";
    RegisterClass(&wc);

    hWnd = CreateWindow("WinDev92Class", "WinDev92 - Mini C 6.0 IDE + AI Fix [F1]",
        WS_OVERLAPPEDWINDOW, 24, 18, 620, 440,
        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_F1) {
            if (msg.hwnd == hWnd || IsChild(hWnd, msg.hwnd)) {
                PostMessage(hWnd, WM_COMMAND, ID_BTN_AIFIX, 0);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    if (g_hReq) GlobalFree(g_hReq);
    if (g_hRaw) GlobalFree(g_hRaw);
    if (g_hBody) GlobalFree(g_hBody);
    if (g_hDisp) GlobalFree(g_hDisp);
    if (g_hFixCode) GlobalFree(g_hFixCode);
    if (g_hUndoSrc) GlobalFree(g_hUndoSrc);
    return msg.wParam;
}
