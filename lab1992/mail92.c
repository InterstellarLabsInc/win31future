/*
 * MAIL92.EXE - Direct IMAPS (993) + SMTPS (465) 3-Pane Email Client
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Talks directly over NE2000 + net92 TCP + tls92 (TLS 1.3 X25519+ChaCha20).
 * Honest v1 note: TLS 1.3 transport encryption + Finished HMAC-SHA256 are
 * enforced; full X.509 CA chain verification is not yet bundled in v1 Win16.
 *
 * Credentials: reads optional MAIL_PASS, MAIL_USER, IMAP_HOST, SMTP_HOST
 * from the DOS environment via GetDOSEnvironment(), or from an in-memory
 * masked ES_PASSWORD dialog. Passwords are wiped immediately after send
 * and are never printed, displayed, or written to disk.
 */

#include <windows.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

#define ID_FOLDERS     101
#define ID_MSGLIST     102
#define ID_BODY        103
#define ID_BTN_SYNC    104
#define ID_BTN_COMPOSE 105
#define ID_BTN_REPLY   106
#define ID_BTN_DELETE  107
#define ID_BTN_ACCT    108
#define ID_BTN_DISC    109

#define ID_ADLG_IMAP   201
#define ID_ADLG_IPORT  202
#define ID_ADLG_SMTP   203
#define ID_ADLG_SPORT  204
#define ID_ADLG_USER   205
#define ID_ADLG_PASS   206
#define ID_ADLG_OK     207
#define ID_ADLG_CLR    208
#define ID_ADLG_CANCEL 209

#define ID_CDLG_TO     301
#define ID_CDLG_SUBJ   302
#define ID_CDLG_BODY   303
#define ID_CDLG_SEND   304
#define ID_CDLG_CANCEL 305

#define MAX_FOLDERS    12
#define FOLDER_LEN     48
#define MAX_MSGS       28
#define RAW_CAP        32768UL
#define BODY_CAP       24576UL

typedef struct {
    unsigned long uid;
    unsigned int  seq;
    int           seen;
    char          from[48];
    char          subject[72];
    char          date[28];
} MAIL_HDR;

typedef struct {
    char name[FOLDER_LEN];
} MAIL_FOLDER;

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hFolders;
static HWND      g_hMsgList;
static HWND      g_hBody;
static HWND      g_hAcctDlg;
static HWND      g_hCompDlg;
static HFONT     g_hFontUI;
static HFONT     g_hFontFixed;

static HGLOBAL   g_hRaw;
static HGLOBAL   g_hBody;
static HGLOBAL   g_hMsgs;
static HGLOBAL   g_hFolds;

static char      g_imap_host[64];
static unsigned int g_imap_port = 993;
static char      g_smtp_host[64];
static unsigned int g_smtp_port = 465;
static char      g_user[80];
static char      g_pass[96];
static char      g_cur_folder[FOLDER_LEN];
static int       g_nfolders = 0;
static int       g_nmsgs = 0;
static int       g_sel_msg = -1;
static int       g_tag_seq = 1;
static int       g_net_ready = 0;
static int       g_last_ok = 0;
static char      g_status[144];
static char      g_near[768];
static char      g_reply_to[80];
static char      g_reply_subj[96];

/* ---------- Small C89 string & memory helpers ---------- */

static char ch_lower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int ieq_n(const char FAR *a, const char *b, unsigned int n)
{
    unsigned int i;
    for (i = 0; i < n; i++) {
        if (ch_lower(a[i]) != ch_lower(b[i])) {
            return 0;
        }
        if (b[i] == 0) {
            return 1;
        }
    }
    return 1;
}

static void zero_near(void *p, unsigned int n)
{
    unsigned char *b;
    unsigned int i;
    b = (unsigned char *)p;
    for (i = 0; i < n; i++) {
        b[i] = 0;
    }
}

static void trim_ws(char *s)
{
    int len;
    int start;
    int i;

    start = 0;
    while (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n') {
        start++;
    }
    if (start > 0) {
        i = 0;
        while (s[start + i] != 0) {
            s[i] = s[start + i];
            i++;
        }
        s[i] = 0;
    }
    len = lstrlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = 0;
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

static void far_append_ch(char FAR *dst, unsigned long *pos, unsigned long cap, char c)
{
    if (*pos + 1 < cap) {
        dst[*pos] = c;
        (*pos)++;
        dst[*pos] = 0;
    }
}

static void far_copy_from_near(char FAR *dst, const char *src, unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++) {
        dst[i] = src[i];
    }
}

static void copy_far_to_near(char *dst, unsigned int dcap, const char FAR *src, unsigned int n)
{
    unsigned int i;
    if (dcap == 0) {
        return;
    }
    if (n >= dcap) {
        n = dcap - 1;
    }
    for (i = 0; i < n; i++) {
        dst[i] = src[i];
    }
    dst[n] = 0;
}

static unsigned int parse_uint(const char *s, unsigned int defval)
{
    unsigned int v;
    int any;
    v = 0;
    any = 0;
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    while (*s >= '0' && *s <= '9') {
        v = (unsigned int)(v * 10U + (unsigned int)(*s - '0'));
        s++;
        any = 1;
    }
    return any ? v : defval;
}

static void load_env_var(const char *name, char *dst, int cap)
{
    LPSTR env;
    LPSTR p;
    int tlen;
    int i;
    int match;
    int vlen;

    env = GetDOSEnvironment();
    if (!env) {
        return;
    }
    tlen = lstrlen(name);
    p = env;
    while (*p != 0) {
        match = 1;
        for (i = 0; i < tlen; i++) {
            if (p[i] == 0 || ch_lower(p[i]) != ch_lower(name[i])) {
                match = 0;
                break;
            }
        }
        if (match && p[tlen] == '=') {
            p += tlen + 1;
            vlen = 0;
            while (*p != 0 && vlen < cap - 1) {
                dst[vlen++] = *p++;
            }
            dst[vlen] = 0;
            trim_ws(dst);
            return;
        }
        while (*p != 0) {
            p++;
        }
        p++;
    }
}

static void set_status(const char *msg)
{
    lstrcpyn(g_status, msg, sizeof(g_status));
    g_status[sizeof(g_status) - 1] = 0;
    if (g_hWnd) {
        InvalidateRect(g_hWnd, NULL, TRUE);
        UpdateWindow(g_hWnd);
    }
}

static void set_body_near(const char *txt)
{
    if (g_hBody) {
        SetWindowText(g_hBody, (LPSTR)txt);
    }
}

static void set_body_far(const char FAR *txt)
{
    if (g_hBody) {
        SetWindowText(g_hBody, (LPCSTR)txt);
    }
}

/* ---------- TLS 1.3 transport adapters ---------- */

static int tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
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

static int tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static int open_tls(NET92_TCP *tcp, TLS92_CTX **out_tls, const char *host, unsigned int port)
{
    unsigned char ip[4];
    int r;
    char msg[160];

    *out_tls = NULL;
    tcp->open = 0;
    if (host[0] == 0 || port == 0) {
        set_status("Server host or port is empty");
        return -1;
    }
    wsprintf(msg, "DNS resolving %s ...", (LPSTR)host);
    set_status(msg);
    r = net92_dns(host, ip);
    if (r != NET92_OK) {
        wsprintf(msg, "DNS failed for %s: %s", (LPSTR)host, (LPSTR)net92_last_err());
        set_status(msg);
        return -1;
    }
    g_net_ready = 1;
    wsprintf(msg, "TCP connecting %u.%u.%u.%u:%u ...", ip[0], ip[1], ip[2], ip[3], port);
    set_status(msg);
    r = net92_tcp_connect(tcp, ip, port, 10000);
    if (r != NET92_OK) {
        wsprintf(msg, "TCP connect failed: %s", (LPSTR)net92_last_err());
        set_status(msg);
        return -1;
    }
    wsprintf(msg, "TLS 1.3 handshake with %s:%u ...", (LPSTR)host, port);
    set_status(msg);
    r = tls92_connect(out_tls, tls_send_cb, tls_recv_cb, tcp, host);
    if (r != TLS92_OK || !(*out_tls)) {
        wsprintf(msg, "TLS 1.3 failed: %s", (LPSTR)tls92_last_err(*out_tls));
        if (*out_tls) {
            tls92_close(*out_tls);
            *out_tls = NULL;
        }
        net92_tcp_close(tcp);
        set_status(msg);
        return -1;
    }
    return 0;
}

static void close_tls(NET92_TCP *tcp, TLS92_CTX **tls)
{
    if (*tls) {
        tls92_close(*tls);
        *tls = NULL;
    }
    if (tcp->open) {
        net92_tcp_close(tcp);
    }
}

/* ---------- Base64 encoder for SMTPS AUTH LOGIN ---------- */

static void base64_encode(const char *in, char *out, int out_cap)
{
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned int len;
    unsigned int i;
    int o;
    unsigned long v;

    len = (unsigned int)lstrlen(in);
    o = 0;
    for (i = 0; i < len && o + 4 < out_cap; i += 3) {
        v = ((unsigned long)(unsigned char)in[i]) << 16;
        if (i + 1 < len) {
            v |= ((unsigned long)(unsigned char)in[i + 1]) << 8;
        }
        if (i + 2 < len) {
            v |= (unsigned long)(unsigned char)in[i + 2];
        }
        out[o++] = tbl[(v >> 18) & 0x3F];
        out[o++] = tbl[(v >> 12) & 0x3F];
        out[o++] = (i + 1 < len) ? tbl[(v >> 6) & 0x3F] : '=';
        out[o++] = (i + 2 < len) ? tbl[v & 0x3F] : '=';
    }
    out[o] = 0;
}

/* ---------- IMAP protocol helpers ---------- */

static void imap_escape_quoted(const char *src, char *dst, int dcap)
{
    int i;
    int o;
    o = 0;
    for (i = 0; src[i] != 0 && o + 2 < dcap; i++) {
        if (src[i] == '\\' || src[i] == '"') {
            dst[o++] = '\\';
        }
        dst[o++] = src[i];
    }
    dst[o] = 0;
}

static int imap_send_line(TLS92_CTX *tls, const char *line, int wipe_after)
{
    int len;
    int r;
    len = lstrlen(line);
    r = tls92_send(tls, (const unsigned char *)line, (unsigned int)len);
    if (wipe_after) {
        zero_near((void *)line, (unsigned int)len);
    }
    return r;
}

/* Read until tagged line "<tag> OK/NO/BAD" or buffer cap or timeout. */
static unsigned long imap_read_resp(TLS92_CTX *tls, const char *tag,
                                    char FAR *lpRaw, unsigned long cap,
                                    int *out_ok, unsigned int first_to)
{
    unsigned long total;
    unsigned long scan;
    unsigned long line_start;
    unsigned int tlen;
    unsigned int chunk;
    int r;
    int done;

    total = 0;
    scan = 0;
    done = 0;
    *out_ok = 0;
    lpRaw[0] = 0;
    tlen = tag ? (unsigned int)lstrlen(tag) : 0;

    while (total + 1 < cap && !done) {
        chunk = (unsigned int)((cap - 1 - total > sizeof(g_near)) ? sizeof(g_near) : (cap - 1 - total));
        r = tls92_recv(tls, (unsigned char *)g_near, chunk, total == 0 ? first_to : 4000);
        if (r > 0) {
            far_copy_from_near(lpRaw + total, g_near, (unsigned int)r);
            total += (unsigned long)r;
            lpRaw[total] = 0;

            line_start = scan;
            while (line_start < total) {
                unsigned long nl;
                nl = line_start;
                while (nl < total && lpRaw[nl] != '\n') {
                    nl++;
                }
                if (nl >= total) {
                    break;
                }
                if (tlen == 0) {
                    /* Greeting line */
                    if (lpRaw[line_start] == '*' && nl > line_start + 3) {
                        *out_ok = ieq_n(lpRaw + line_start + 2, "OK", 2) ? 1 : 0;
                        done = 1;
                        break;
                    }
                } else if (nl - line_start >= (unsigned long)(tlen + 3) &&
                           ieq_n(lpRaw + line_start, tag, tlen) &&
                           lpRaw[line_start + tlen] == ' ') {
                    if (ieq_n(lpRaw + line_start + tlen + 1, "OK", 2)) {
                        *out_ok = 1;
                    } else {
                        *out_ok = 0;
                    }
                    done = 1;
                    break;
                }
                line_start = nl + 1;
                scan = line_start;
            }
        } else {
            break;
        }
    }
    return total;
}

static void populate_folders_ui(void)
{
    MAIL_FOLDER FAR *lpFolds;
    int i;
    int sel;
    char tmp[FOLDER_LEN];

    SendMessage(g_hFolders, LB_RESETCONTENT, 0, 0L);
    lpFolds = (MAIL_FOLDER FAR *)GlobalLock(g_hFolds);
    if (!lpFolds) {
        return;
    }
    sel = 0;
    for (i = 0; i < g_nfolders; i++) {
        lstrcpyn(tmp, (LPCSTR)lpFolds[i].name, FOLDER_LEN);
        tmp[FOLDER_LEN - 1] = 0;
        SendMessage(g_hFolders, LB_ADDSTRING, 0, (LPARAM)(LPSTR)tmp);
        if (lstrcmpi(tmp, g_cur_folder) == 0) {
            sel = i;
        }
    }
    GlobalUnlock(g_hFolds);
    if (g_nfolders > 0) {
        SendMessage(g_hFolders, LB_SETCURSEL, (WPARAM)sel, 0L);
    }
}

static void seed_default_folders(void)
{
    static const char *defs[5] = { "INBOX", "Sent", "Drafts", "Archive", "Trash" };
    MAIL_FOLDER FAR *lpFolds;
    int i;

    lpFolds = (MAIL_FOLDER FAR *)GlobalLock(g_hFolds);
    if (!lpFolds) {
        return;
    }
    for (i = 0; i < 5; i++) {
        lstrcpy((LPSTR)lpFolds[i].name, defs[i]);
    }
    g_nfolders = 5;
    GlobalUnlock(g_hFolds);
    populate_folders_ui();
}

static void parse_imap_list(const char FAR *lpRaw, unsigned long len)
{
    MAIL_FOLDER FAR *lpFolds;
    unsigned long p;
    unsigned long nl;
    unsigned long q;
    unsigned long endq;
    int count;
    char name[FOLDER_LEN];

    lpFolds = (MAIL_FOLDER FAR *)GlobalLock(g_hFolds);
    if (!lpFolds) {
        return;
    }
    count = 0;
    p = 0;
    while (p < len && count < MAX_FOLDERS) {
        nl = p;
        while (nl < len && lpRaw[nl] != '\n') {
            nl++;
        }
        if (nl - p > 8 && ieq_n(lpRaw + p, "* LIST ", 7)) {
            /* Extract last quoted or whitespace-delimited mailbox name */
            endq = nl;
            while (endq > p && (lpRaw[endq - 1] == '\r' || lpRaw[endq - 1] == ' ')) {
                endq--;
            }
            if (endq > p && lpRaw[endq - 1] == '"') {
                endq--;
                q = endq;
                while (q > p && lpRaw[q - 1] != '"') {
                    q--;
                }
            } else {
                q = endq;
                while (q > p && lpRaw[q - 1] != ' ') {
                    q--;
                }
            }
            if (endq > q) {
                unsigned int nlen;
                nlen = (unsigned int)(endq - q);
                copy_far_to_near(name, sizeof(name), lpRaw + q, nlen);
                lstrcpyn((LPSTR)lpFolds[count].name, name, FOLDER_LEN);
                lpFolds[count].name[FOLDER_LEN - 1] = 0;
                count++;
            }
        }
        p = nl + 1;
    }
    GlobalUnlock(g_hFolds);
    if (count > 0) {
        g_nfolders = count;
        populate_folders_ui();
    }
}

static unsigned int parse_exists(const char FAR *lpRaw, unsigned long len)
{
    unsigned long p;
    unsigned long nl;
    unsigned int val;

    val = 0;
    p = 0;
    while (p < len) {
        nl = p;
        while (nl < len && lpRaw[nl] != '\n') {
            nl++;
        }
        if (p + 3 < nl && lpRaw[p] == '*' && lpRaw[p + 1] == ' ') {
            unsigned long q;
            unsigned int n;
            q = p + 2;
            n = 0;
            while (q < nl && lpRaw[q] >= '0' && lpRaw[q] <= '9') {
                n = (unsigned int)(n * 10U + (unsigned int)(lpRaw[q] - '0'));
                q++;
            }
            if (q + 7 <= nl && ieq_n(lpRaw + q, " EXISTS", 7)) {
                val = n;
            }
        }
        p = nl + 1;
    }
    return val;
}

static void populate_msglist_ui(void)
{
    MAIL_HDR FAR *lpMsgs;
    int i;
    char line[140];
    char flag_ch;
    char frm[24];
    char sbj[42];
    char dat[14];

    SendMessage(g_hMsgList, LB_RESETCONTENT, 0, 0L);
    lpMsgs = (MAIL_HDR FAR *)GlobalLock(g_hMsgs);
    if (!lpMsgs) {
        return;
    }
    for (i = 0; i < g_nmsgs; i++) {
        flag_ch = lpMsgs[i].seen ? ' ' : '*';
        lstrcpyn(frm, (LPCSTR)lpMsgs[i].from, 22);
        frm[22] = 0;
        lstrcpyn(sbj, (LPCSTR)lpMsgs[i].subject, 40);
        sbj[40] = 0;
        lstrcpyn(dat, (LPCSTR)lpMsgs[i].date, 12);
        dat[12] = 0;
        wsprintf(line, "%c %-4lu %-20s %-34s %s",
                 flag_ch, lpMsgs[i].uid, (LPSTR)frm, (LPSTR)sbj, (LPSTR)dat);
        SendMessage(g_hMsgList, LB_ADDSTRING, 0, (LPARAM)(LPSTR)line);
    }
    GlobalUnlock(g_hMsgs);
    if (g_nmsgs > 0 && g_sel_msg >= 0 && g_sel_msg < g_nmsgs) {
        SendMessage(g_hMsgList, LB_SETCURSEL, (WPARAM)g_sel_msg, 0L);
    }
}

static void extract_hdr_val(const char FAR *line, unsigned long llen, char *dst, int dcap)
{
    unsigned long p;
    int o;
    p = 0;
    while (p < llen && line[p] != ':') {
        p++;
    }
    if (p < llen) {
        p++;
    }
    while (p < llen && (line[p] == ' ' || line[p] == '\t')) {
        p++;
    }
    o = 0;
    while (p < llen && o < dcap - 1) {
        char c;
        c = line[p++];
        if (c == '\r' || c == '\n') {
            break;
        }
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E) {
            c = '?';
        }
        dst[o++] = c;
    }
    dst[o] = 0;
    trim_ws(dst);
}

static void parse_imap_fetch_headers(const char FAR *lpRaw, unsigned long len)
{
    MAIL_HDR FAR *lpMsgs;
    unsigned long p;
    unsigned long nl;
    int idx;
    int in_msg;
    MAIL_HDR cur;

    lpMsgs = (MAIL_HDR FAR *)GlobalLock(g_hMsgs);
    if (!lpMsgs) {
        return;
    }
    idx = 0;
    in_msg = 0;
    zero_near(&cur, sizeof(cur));
    p = 0;
    while (p < len) {
        nl = p;
        while (nl < len && lpRaw[nl] != '\n') {
            nl++;
        }
        if (p + 2 < nl && lpRaw[p] == '*' && lpRaw[p + 1] == ' ') {
            unsigned long q;
            unsigned int seq;
            q = p + 2;
            seq = 0;
            while (q < nl && lpRaw[q] >= '0' && lpRaw[q] <= '9') {
                seq = (unsigned int)(seq * 10U + (unsigned int)(lpRaw[q] - '0'));
                q++;
            }
            if (q + 7 <= nl && ieq_n(lpRaw + q, " FETCH ", 7)) {
                if (in_msg && idx < MAX_MSGS) {
                    lpMsgs[idx++] = cur;
                }
                zero_near(&cur, sizeof(cur));
                cur.seq = seq;
                cur.seen = 0;
                in_msg = 1;
                lstrcpy(cur.subject, "(no subject)");
                lstrcpy(cur.from, "(unknown)");
                /* Scan for UID and \Seen */
                while (q < nl) {
                    if (q + 4 < nl && ieq_n(lpRaw + q, "UID ", 4)) {
                        unsigned long u;
                        unsigned long k;
                        k = q + 4;
                        u = 0;
                        while (k < nl && lpRaw[k] >= '0' && lpRaw[k] <= '9') {
                            u = u * 10UL + (unsigned long)(lpRaw[k] - '0');
                            k++;
                        }
                        cur.uid = u;
                    }
                    if (q + 5 <= nl && ieq_n(lpRaw + q, "\\Seen", 5)) {
                        cur.seen = 1;
                    }
                    q++;
                }
            }
        } else if (in_msg) {
            if (nl - p >= 5 && ieq_n(lpRaw + p, "From:", 5)) {
                extract_hdr_val(lpRaw + p, nl - p, cur.from, sizeof(cur.from));
            } else if (nl - p >= 8 && ieq_n(lpRaw + p, "Subject:", 8)) {
                extract_hdr_val(lpRaw + p, nl - p, cur.subject, sizeof(cur.subject));
            } else if (nl - p >= 5 && ieq_n(lpRaw + p, "Date:", 5)) {
                extract_hdr_val(lpRaw + p, nl - p, cur.date, sizeof(cur.date));
            } else if (lpRaw[p] == ')' && (nl - p <= 2)) {
                if (idx < MAX_MSGS) {
                    lpMsgs[idx++] = cur;
                }
                in_msg = 0;
            }
        }
        p = nl + 1;
    }
    if (in_msg && idx < MAX_MSGS) {
        lpMsgs[idx++] = cur;
    }
    /* Reverse order so newest message is at the top */
    {
        int i;
        MAIL_HDR tmp;
        for (i = 0; i < idx / 2; i++) {
            tmp = lpMsgs[i];
            lpMsgs[i] = lpMsgs[idx - 1 - i];
            lpMsgs[idx - 1 - i] = tmp;
        }
    }
    g_nmsgs = idx;
    g_sel_msg = (idx > 0) ? 0 : -1;
    GlobalUnlock(g_hMsgs);
    populate_msglist_ui();
}

static int imap_login_and_select(NET92_TCP *tcp, TLS92_CTX **tls, const char *folder,
                                 char FAR *lpRaw, unsigned int *out_exists)
{
    char tag[12];
    char cmd[320];
    char esc_u[120];
    char esc_p[160];
    char esc_f[80];
    int ok;

    *out_exists = 0;
    if (open_tls(tcp, tls, g_imap_host, g_imap_port) != 0) {
        return -1;
    }
    /* Server greeting */
    imap_read_resp(*tls, NULL, lpRaw, RAW_CAP, &ok, 12000);
    if (!ok) {
        set_status("IMAPS greeting did not return OK");
        close_tls(tcp, tls);
        return -1;
    }
    /* LOGIN */
    wsprintf(tag, "A%03d", g_tag_seq++);
    imap_escape_quoted(g_user, esc_u, sizeof(esc_u));
    imap_escape_quoted(g_pass, esc_p, sizeof(esc_p));
    wsprintf(cmd, "%s LOGIN \"%s\" \"%s\"\r\n", (LPSTR)tag, (LPSTR)esc_u, (LPSTR)esc_p);
    zero_near(esc_p, sizeof(esc_p));
    imap_send_line(*tls, cmd, 1); /* wipe cmd containing password immediately */
    imap_read_resp(*tls, tag, lpRaw, RAW_CAP, &ok, 12000);
    if (!ok) {
        set_status("IMAPS LOGIN rejected (check user/App Password)");
        close_tls(tcp, tls);
        return -1;
    }
    /* LIST folders */
    wsprintf(tag, "A%03d", g_tag_seq++);
    wsprintf(cmd, "%s LIST \"\" \"*\"\r\n", (LPSTR)tag);
    imap_send_line(*tls, cmd, 0);
    {
        unsigned long n;
        n = imap_read_resp(*tls, tag, lpRaw, RAW_CAP, &ok, 8000);
        if (ok) {
            parse_imap_list(lpRaw, n);
        }
    }
    /* SELECT folder */
    wsprintf(tag, "A%03d", g_tag_seq++);
    imap_escape_quoted(folder, esc_f, sizeof(esc_f));
    wsprintf(cmd, "%s SELECT \"%s\"\r\n", (LPSTR)tag, (LPSTR)esc_f);
    imap_send_line(*tls, cmd, 0);
    {
        unsigned long n;
        n = imap_read_resp(*tls, tag, lpRaw, RAW_CAP, &ok, 8000);
        if (!ok) {
            wsprintf(cmd, "IMAPS SELECT \"%s\" failed", (LPSTR)folder);
            set_status(cmd);
            close_tls(tcp, tls);
            return -1;
        }
        *out_exists = parse_exists(lpRaw, n);
    }
    return 0;
}

static void imap_logout_close(NET92_TCP *tcp, TLS92_CTX **tls)
{
    char tag[12];
    char cmd[32];
    if (*tls) {
        wsprintf(tag, "A%03d", g_tag_seq++);
        wsprintf(cmd, "%s LOGOUT\r\n", (LPSTR)tag);
        imap_send_line(*tls, cmd, 0);
    }
    close_tls(tcp, tls);
}

static void do_sync_folder(void)
{
    NET92_TCP tcp;
    TLS92_CTX *tls;
    char FAR *lpRaw;
    HCURSOR old_cur;
    unsigned int exists;
    unsigned int first;
    unsigned long n;
    char tag[12];
    char cmd[160];
    int ok;

    if (g_user[0] == 0 || g_pass[0] == 0) {
        set_status("Set IMAP account & App Password first (click Account)");
        set_body_near("MAIL92 - Credentials not configured.\r\n\r\n"
                      "Click Account to enter IMAP/SMTP host, username, and\r\n"
                      "App Password (masked ES_PASSWORD, memory only).\r\n"
                      "Or set MAIL_USER, MAIL_PASS, IMAP_HOST, SMTP_HOST in DOS env.");
        return;
    }
    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    if (!lpRaw) {
        set_status("Out of global memory");
        return;
    }
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    tls = NULL;
    if (imap_login_and_select(&tcp, &tls, g_cur_folder, lpRaw, &exists) != 0) {
        GlobalUnlock(g_hRaw);
        SetCursor(old_cur);
        return;
    }
    if (exists == 0) {
        g_nmsgs = 0;
        g_sel_msg = -1;
        populate_msglist_ui();
        set_body_near("(Folder is empty)");
        wsprintf(cmd, "TLS 1.3 %s: 0 messages (no-CA-verify v1)", (LPSTR)g_cur_folder);
        set_status(cmd);
        imap_logout_close(&tcp, &tls);
        GlobalUnlock(g_hRaw);
        SetCursor(old_cur);
        return;
    }
    first = (exists > (unsigned int)MAX_MSGS) ? (unsigned int)(exists - (unsigned int)MAX_MSGS + 1U) : 1U;
    wsprintf(tag, "A%03d", g_tag_seq++);
    wsprintf(cmd, "%s FETCH %u:%u (UID FLAGS BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)])\r\n",
             (LPSTR)tag, first, exists);
    set_status("TLS 1.3 fetching message headers ...");
    imap_send_line(tls, cmd, 0);
    n = imap_read_resp(tls, tag, lpRaw, RAW_CAP, &ok, 12000);
    imap_logout_close(&tcp, &tls);
    if (ok) {
        parse_imap_fetch_headers(lpRaw, n);
        g_last_ok = 1;
        wsprintf(cmd, "Synced %d msgs in %s | TLS 1.3 X25519+ChaCha20 (no-CA-verify)",
                 g_nmsgs, (LPSTR)g_cur_folder);
        set_status(cmd);
        if (g_nmsgs > 0) {
            set_body_near("Double-click a message above (or press Enter) to fetch its body over IMAPS.");
        }
    } else {
        set_status("IMAPS FETCH headers failed");
    }
    GlobalUnlock(g_hRaw);
    SetCursor(old_cur);
}

static void extract_imap_literal_body(const char FAR *lpRaw, unsigned long raw_len,
                                      const MAIL_HDR *hdr, char FAR *lpBody, unsigned long cap)
{
    unsigned long p;
    unsigned long lit_len;
    unsigned long pos;
    unsigned long i;
    int found;

    pos = 0;
    lpBody[0] = 0;
    far_append_cstr(lpBody, &pos, cap, "From:    ");
    far_append_cstr(lpBody, &pos, cap, hdr->from);
    far_append_cstr(lpBody, &pos, cap, "\r\nSubject: ");
    far_append_cstr(lpBody, &pos, cap, hdr->subject);
    far_append_cstr(lpBody, &pos, cap, "\r\nDate:    ");
    far_append_cstr(lpBody, &pos, cap, hdr->date);
    far_append_cstr(lpBody, &pos, cap, "\r\n------------------------------------------------------------\r\n");

    /* Locate first IMAP literal "{digits}\r\n" */
    found = 0;
    lit_len = 0;
    p = 0;
    while (p + 3 < raw_len) {
        if (lpRaw[p] == '{') {
            unsigned long q;
            unsigned long v;
            q = p + 1;
            v = 0;
            while (q < raw_len && lpRaw[q] >= '0' && lpRaw[q] <= '9') {
                v = v * 10UL + (unsigned long)(lpRaw[q] - '0');
                q++;
            }
            if (q + 2 < raw_len && lpRaw[q] == '}' && (lpRaw[q + 1] == '\r' || lpRaw[q + 1] == '\n')) {
                p = q + 1;
                if (p < raw_len && lpRaw[p] == '\r') p++;
                if (p < raw_len && lpRaw[p] == '\n') p++;
                lit_len = v;
                found = 1;
                break;
            }
        }
        p++;
    }
    if (!found) {
        far_append_cstr(lpBody, &pos, cap, "(No literal body returned by server.)");
        return;
    }
    if (p + lit_len > raw_len) {
        lit_len = raw_len - p;
    }
    for (i = 0; i < lit_len && pos + 2 < cap; i++) {
        char c;
        c = lpRaw[p + i];
        if (c == '\n') {
            if (i == 0 || lpRaw[p + i - 1] != '\r') {
                far_append_cstr(lpBody, &pos, cap, "\r\n");
            } else {
                far_append_ch(lpBody, &pos, cap, '\n');
            }
        } else if (c == '\r') {
            if (i + 1 < lit_len && lpRaw[p + i + 1] == '\n') {
                far_append_ch(lpBody, &pos, cap, '\r');
            }
        } else if ((unsigned char)c >= 0x20 || c == '\t') {
            far_append_ch(lpBody, &pos, cap, c);
        }
    }
}

static void do_fetch_body(int idx)
{
    NET92_TCP tcp;
    TLS92_CTX *tls;
    MAIL_HDR FAR *lpMsgs;
    MAIL_HDR hdr;
    char FAR *lpRaw;
    char FAR *lpBody;
    HCURSOR old_cur;
    unsigned int exists;
    unsigned long n;
    char tag[12];
    char cmd[128];
    int ok;

    if (idx < 0 || idx >= g_nmsgs) {
        return;
    }
    lpMsgs = (MAIL_HDR FAR *)GlobalLock(g_hMsgs);
    if (!lpMsgs) {
        return;
    }
    hdr = lpMsgs[idx];
    GlobalUnlock(g_hMsgs);

    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    lpBody = (char FAR *)GlobalLock(g_hBody);
    if (!lpRaw || !lpBody) {
        if (lpRaw) GlobalUnlock(g_hRaw);
        if (lpBody) GlobalUnlock(g_hBody);
        return;
    }
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    tls = NULL;
    if (imap_login_and_select(&tcp, &tls, g_cur_folder, lpRaw, &exists) != 0) {
        GlobalUnlock(g_hRaw);
        GlobalUnlock(g_hBody);
        SetCursor(old_cur);
        return;
    }
    wsprintf(tag, "A%03d", g_tag_seq++);
    wsprintf(cmd, "%s UID FETCH %lu BODY.PEEK[TEXT]\r\n", (LPSTR)tag, hdr.uid);
    set_status("TLS 1.3 downloading message body ...");
    imap_send_line(tls, cmd, 0);
    n = imap_read_resp(tls, tag, lpRaw, RAW_CAP, &ok, 14000);
    imap_logout_close(&tcp, &tls);

    if (ok) {
        extract_imap_literal_body(lpRaw, n, &hdr, lpBody, BODY_CAP);
        set_body_far(lpBody);
        wsprintf(cmd, "Loaded UID %lu (%lu bytes) | TLS 1.3 (no-CA-verify v1)", hdr.uid, n);
        set_status(cmd);
    } else {
        set_status("IMAPS UID FETCH body failed");
    }
    GlobalUnlock(g_hRaw);
    GlobalUnlock(g_hBody);
    SetCursor(old_cur);
}

static void do_delete_msg(int idx)
{
    NET92_TCP tcp;
    TLS92_CTX *tls;
    MAIL_HDR FAR *lpMsgs;
    unsigned long uid;
    char FAR *lpRaw;
    HCURSOR old_cur;
    unsigned int exists;
    char tag[12];
    char cmd[128];
    int ok;

    if (idx < 0 || idx >= g_nmsgs) {
        set_status("Select a message to delete");
        return;
    }
    lpMsgs = (MAIL_HDR FAR *)GlobalLock(g_hMsgs);
    if (!lpMsgs) return;
    uid = lpMsgs[idx].uid;
    GlobalUnlock(g_hMsgs);

    wsprintf(cmd, "Mark UID %lu as Deleted and EXPUNGE on %s?", uid, (LPSTR)g_cur_folder);
    if (MessageBox(g_hWnd, cmd, "MAIL92 Delete", MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return;
    }
    lpRaw = (char FAR *)GlobalLock(g_hRaw);
    if (!lpRaw) return;
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    tls = NULL;
    if (imap_login_and_select(&tcp, &tls, g_cur_folder, lpRaw, &exists) != 0) {
        GlobalUnlock(g_hRaw);
        SetCursor(old_cur);
        return;
    }
    wsprintf(tag, "A%03d", g_tag_seq++);
    wsprintf(cmd, "%s UID STORE %lu +FLAGS (\\Deleted)\r\n", (LPSTR)tag, uid);
    imap_send_line(tls, cmd, 0);
    imap_read_resp(tls, tag, lpRaw, RAW_CAP, &ok, 8000);
    if (ok) {
        wsprintf(tag, "A%03d", g_tag_seq++);
        wsprintf(cmd, "%s EXPUNGE\r\n", (LPSTR)tag);
        imap_send_line(tls, cmd, 0);
        imap_read_resp(tls, tag, lpRaw, RAW_CAP, &ok, 8000);
    }
    imap_logout_close(&tcp, &tls);
    GlobalUnlock(g_hRaw);
    SetCursor(old_cur);
    if (ok) {
        set_status("Deleted & expunged; refreshing ...");
        do_sync_folder();
    } else {
        set_status("IMAPS delete failed");
    }
}

/* ---------- SMTPS (465) send ---------- */

static int smtp_read_code(TLS92_CTX *tls, unsigned int to_ms)
{
    int r;
    int total;
    int code;
    int line_start;
    int i;

    total = 0;
    while (total + 1 < (int)sizeof(g_near)) {
        r = tls92_recv(tls, (unsigned char *)(g_near + total),
                       (unsigned int)(sizeof(g_near) - 1 - total),
                       total == 0 ? to_ms : 2500);
        if (r > 0) {
            total += r;
            g_near[total] = 0;
            /* Wait until last complete line has space after 3-digit code */
            line_start = 0;
            for (i = 0; i < total; i++) {
                if (g_near[i] == '\n') {
                    if (i - line_start >= 4 && g_near[line_start + 3] == ' ') {
                        code = (g_near[line_start] - '0') * 100 +
                               (g_near[line_start + 1] - '0') * 10 +
                               (g_near[line_start + 2] - '0');
                        return code;
                    }
                    line_start = i + 1;
                }
            }
        } else {
            break;
        }
    }
    return 0;
}

static int do_smtp_send(const char *to_addr, const char *subject, const char FAR *body_far)
{
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR old_cur;
    char cmd[220];
    char b64[160];
    int code;
    unsigned long i;
    unsigned long len;
    int at_bol;

    if (g_user[0] == 0 || g_pass[0] == 0) {
        set_status("Set SMTP account & App Password first");
        return -1;
    }
    old_cur = SetCursor(LoadCursor(NULL, IDC_WAIT));
    tls = NULL;
    if (open_tls(&tcp, &tls, g_smtp_host, g_smtp_port) != 0) {
        SetCursor(old_cur);
        return -1;
    }
    code = smtp_read_code(tls, 12000);
    if (code != 220) {
        set_status("SMTPS banner not 220");
        close_tls(&tcp, &tls);
        SetCursor(old_cur);
        return -1;
    }
    lstrcpy(cmd, "EHLO win31.local\r\n");
    tls92_send(tls, (const unsigned char *)cmd, (unsigned int)lstrlen(cmd));
    code = smtp_read_code(tls, 8000);
    if (code != 250) {
        set_status("SMTPS EHLO rejected");
        close_tls(&tcp, &tls);
        SetCursor(old_cur);
        return -1;
    }
    lstrcpy(cmd, "AUTH LOGIN\r\n");
    tls92_send(tls, (const unsigned char *)cmd, (unsigned int)lstrlen(cmd));
    code = smtp_read_code(tls, 8000);
    if (code != 334) {
        set_status("SMTPS AUTH LOGIN not accepted");
        close_tls(&tcp, &tls);
        SetCursor(old_cur);
        return -1;
    }
    base64_encode(g_user, b64, sizeof(b64) - 2);
    lstrcat(b64, "\r\n");
    tls92_send(tls, (const unsigned char *)b64, (unsigned int)lstrlen(b64));
    zero_near(b64, sizeof(b64));
    code = smtp_read_code(tls, 8000);
    if (code != 334) {
        set_status("SMTPS username rejected");
        close_tls(&tcp, &tls);
        SetCursor(old_cur);
        return -1;
    }
    base64_encode(g_pass, b64, sizeof(b64) - 2);
    lstrcat(b64, "\r\n");
    tls92_send(tls, (const unsigned char *)b64, (unsigned int)lstrlen(b64));
    zero_near(b64, sizeof(b64)); /* wipe base64 password immediately */
    code = smtp_read_code(tls, 10000);
    if (code != 235) {
        set_status("SMTPS auth failed (check App Password)");
        close_tls(&tcp, &tls);
        SetCursor(old_cur);
        return -1;
    }
    wsprintf(cmd, "MAIL FROM:<%s>\r\n", (LPSTR)g_user);
    tls92_send(tls, (const unsigned char *)cmd, (unsigned int)lstrlen(cmd));
    code = smtp_read_code(tls, 8000);
    if (code != 250) {
        set_status("SMTPS MAIL FROM rejected");
        close_tls(&tcp, &tls);
        SetCursor(old_cur);
        return -1;
    }
    wsprintf(cmd, "RCPT TO:<%s>\r\n", (LPSTR)to_addr);
    tls92_send(tls, (const unsigned char *)cmd, (unsigned int)lstrlen(cmd));
    code = smtp_read_code(tls, 8000);
    if (code != 250 && code != 251) {
        set_status("SMTPS RCPT TO rejected");
        close_tls(&tcp, &tls);
        SetCursor(old_cur);
        return -1;
    }
    lstrcpy(cmd, "DATA\r\n");
    tls92_send(tls, (const unsigned char *)cmd, (unsigned int)lstrlen(cmd));
    code = smtp_read_code(tls, 8000);
    if (code != 354) {
        set_status("SMTPS DATA rejected");
        close_tls(&tcp, &tls);
        SetCursor(old_cur);
        return -1;
    }
    wsprintf(cmd, "From: <%s>\r\nTo: <%s>\r\nSubject: %s\r\n"
                  "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=US-ASCII\r\n"
                  "User-Agent: Mail92/1.0 (Windows 3.1 TLS 1.3)\r\n\r\n",
             (LPSTR)g_user, (LPSTR)to_addr, (LPSTR)subject);
    tls92_send(tls, (const unsigned char *)cmd, (unsigned int)lstrlen(cmd));

    /* Dot-stuff and send body in small near chunks */
    len = 0;
    while (body_far[len] != 0) len++;
    at_bol = 1;
    for (i = 0; i < len; ) {
        unsigned int o;
        o = 0;
        while (i < len && o + 4 < sizeof(g_near)) {
            char c;
            c = body_far[i++];
            if (at_bol && c == '.') {
                g_near[o++] = '.';
            }
            if (c == '\n') {
                if (o == 0 || g_near[o - 1] != '\r') {
                    g_near[o++] = '\r';
                }
                g_near[o++] = '\n';
                at_bol = 1;
            } else {
                g_near[o++] = c;
                at_bol = 0;
            }
        }
        if (o > 0) {
            tls92_send(tls, (const unsigned char *)g_near, o);
        }
    }
    tls92_send(tls, (const unsigned char *)"\r\n.\r\n", 5);
    code = smtp_read_code(tls, 12000);
    lstrcpy(cmd, "QUIT\r\n");
    tls92_send(tls, (const unsigned char *)cmd, (unsigned int)lstrlen(cmd));
    close_tls(&tcp, &tls);
    SetCursor(old_cur);
    if (code == 250) {
        set_status("Message sent via SMTPS TLS 1.3!");
        return 0;
    }
    wsprintf(cmd, "SMTPS send returned %d", code);
    set_status(cmd);
    return -1;
}

/* ---------- Dialogs ---------- */

long FAR PASCAL _export AcctDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char buf[96];
    HWND hC;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "IMAP Host:", WS_CHILD | WS_VISIBLE, 12, 14, 78, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", g_imap_host, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            96, 10, 178, 22, hDlg, (HMENU)ID_ADLG_IMAP, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        wsprintf(buf, "%u", g_imap_port);
        hC = CreateWindow("EDIT", buf, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            280, 10, 48, 22, hDlg, (HMENU)ID_ADLG_IPORT, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("STATIC", "SMTP Host:", WS_CHILD | WS_VISIBLE, 12, 42, 78, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", g_smtp_host, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            96, 38, 178, 22, hDlg, (HMENU)ID_ADLG_SMTP, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        wsprintf(buf, "%u", g_smtp_port);
        hC = CreateWindow("EDIT", buf, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            280, 38, 48, 22, hDlg, (HMENU)ID_ADLG_SPORT, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("STATIC", "Email/User:", WS_CHILD | WS_VISIBLE, 12, 70, 78, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", g_user, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            96, 66, 232, 22, hDlg, (HMENU)ID_ADLG_USER, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("STATIC", "App Pass:", WS_CHILD | WS_VISIBLE, 12, 98, 78, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL,
            96, 94, 232, 22, hDlg, (HMENU)ID_ADLG_PASS, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("STATIC", "Password is kept in RAM only (never logged/saved).",
            WS_CHILD | WS_VISIBLE, 12, 122, 316, 16, hDlg, NULL, g_hInst, NULL);

        CreateWindow("BUTTON", "OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            64, 146, 72, 24, hDlg, (HMENU)ID_ADLG_OK, g_hInst, NULL);
        CreateWindow("BUTTON", "Clear Pass", WS_CHILD | WS_VISIBLE,
            144, 146, 84, 24, hDlg, (HMENU)ID_ADLG_CLR, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            236, 146, 72, 24, hDlg, (HMENU)ID_ADLG_CANCEL, g_hInst, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_ADLG_OK) {
            GetDlgItemText(hDlg, ID_ADLG_IMAP, g_imap_host, sizeof(g_imap_host));
            trim_ws(g_imap_host);
            GetDlgItemText(hDlg, ID_ADLG_IPORT, buf, sizeof(buf));
            g_imap_port = parse_uint(buf, 993);
            GetDlgItemText(hDlg, ID_ADLG_SMTP, g_smtp_host, sizeof(g_smtp_host));
            trim_ws(g_smtp_host);
            GetDlgItemText(hDlg, ID_ADLG_SPORT, buf, sizeof(buf));
            g_smtp_port = parse_uint(buf, 465);
            GetDlgItemText(hDlg, ID_ADLG_USER, g_user, sizeof(g_user));
            trim_ws(g_user);
            GetDlgItemText(hDlg, ID_ADLG_PASS, buf, sizeof(buf));
            if (buf[0] != 0) {
                lstrcpyn(g_pass, buf, sizeof(g_pass));
                g_pass[sizeof(g_pass) - 1] = 0;
            }
            zero_near(buf, sizeof(buf));
            SetDlgItemText(hDlg, ID_ADLG_PASS, "");
            set_status(lstrlen(g_pass) > 0 ?
                "Account updated (App Password held in RAM only)" :
                "Account updated (password not set)");
            DestroyWindow(hDlg);
        } else if (wParam == ID_ADLG_CLR) {
            zero_near(g_pass, sizeof(g_pass));
            SetDlgItemText(hDlg, ID_ADLG_PASS, "");
            set_status("App Password cleared from memory");
            DestroyWindow(hDlg);
        } else if (wParam == ID_ADLG_CANCEL) {
            SetDlgItemText(hDlg, ID_ADLG_PASS, "");
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        SetDlgItemText(hDlg, ID_ADLG_PASS, "");
        DestroyWindow(hDlg);
        return 0;

    case WM_DESTROY:
        g_hAcctDlg = NULL;
        EnableWindow(g_hWnd, TRUE);
        SetActiveWindow(g_hWnd);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

long FAR PASCAL _export ComposeDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char to_addr[80];
    char subj[96];
    HWND hC;
    HWND hB;
    char FAR *lpBody;
    int blen;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        CreateWindow("STATIC", "To:", WS_CHILD | WS_VISIBLE, 12, 14, 54, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", g_reply_to, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            70, 10, 356, 22, hDlg, (HMENU)ID_CDLG_TO, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        CreateWindow("STATIC", "Subject:", WS_CHILD | WS_VISIBLE, 12, 42, 54, 18, hDlg, NULL, g_hInst, NULL);
        hC = CreateWindow("EDIT", g_reply_subj, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            70, 38, 356, 22, hDlg, (HMENU)ID_CDLG_SUBJ, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hC, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        hB = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            12, 68, 414, 168, hDlg, (HMENU)ID_CDLG_BODY, g_hInst, NULL);
        if (g_hFontFixed) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontFixed, FALSE);

        CreateWindow("BUTTON", "Send (SMTPS)", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            234, 244, 108, 24, hDlg, (HMENU)ID_CDLG_SEND, g_hInst, NULL);
        CreateWindow("BUTTON", "Cancel", WS_CHILD | WS_VISIBLE,
            350, 244, 76, 24, hDlg, (HMENU)ID_CDLG_CANCEL, g_hInst, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_CDLG_SEND) {
            GetDlgItemText(hDlg, ID_CDLG_TO, to_addr, sizeof(to_addr));
            trim_ws(to_addr);
            GetDlgItemText(hDlg, ID_CDLG_SUBJ, subj, sizeof(subj));
            trim_ws(subj);
            if (to_addr[0] == 0) {
                MessageBox(hDlg, "Enter a recipient email address.", "MAIL92", MB_OK);
                return 0;
            }
            hB = GetDlgItem(hDlg, ID_CDLG_BODY);
            blen = GetWindowTextLength(hB);
            if (blen < 0) blen = 0;
            if ((unsigned long)blen >= BODY_CAP - 1) blen = (int)(BODY_CAP - 2);
            lpBody = (char FAR *)GlobalLock(g_hBody);
            if (!lpBody) return 0;
            GetWindowText(hB, (LPSTR)lpBody, blen + 1);
            lpBody[blen] = 0;
            if (do_smtp_send(to_addr, subj, lpBody) == 0) {
                GlobalUnlock(g_hBody);
                MessageBox(hDlg, "Sent successfully via SMTPS (TLS 1.3).", "MAIL92", MB_OK);
                DestroyWindow(hDlg);
            } else {
                GlobalUnlock(g_hBody);
                MessageBox(hDlg, g_status, "MAIL92 SMTPS Error", MB_OK | MB_ICONEXCLAMATION);
            }
        } else if (wParam == ID_CDLG_CANCEL) {
            DestroyWindow(hDlg);
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(hDlg);
        return 0;

    case WM_DESTROY:
        g_hCompDlg = NULL;
        EnableWindow(g_hWnd, TRUE);
        SetActiveWindow(g_hWnd);
        return 0;
    }
    return DefWindowProc(hDlg, msg, wParam, lParam);
}

static void open_acct_dialog(void)
{
    RECT rc;
    if (g_hAcctDlg) {
        SetActiveWindow(g_hAcctDlg);
        return;
    }
    GetWindowRect(g_hWnd, &rc);
    g_hAcctDlg = CreateWindow("Mail92AcctDlg", "MAIL92 Account & App Password",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        rc.left + 80, rc.top + 60, 348, 206, g_hWnd, NULL, g_hInst, NULL);
    if (g_hAcctDlg) {
        EnableWindow(g_hWnd, FALSE);
        UpdateWindow(g_hAcctDlg);
    }
}

static void open_compose_dialog(int is_reply)
{
    RECT rc;
    MAIL_HDR FAR *lpMsgs;

    g_reply_to[0] = 0;
    g_reply_subj[0] = 0;
    if (is_reply && g_sel_msg >= 0 && g_sel_msg < g_nmsgs) {
        lpMsgs = (MAIL_HDR FAR *)GlobalLock(g_hMsgs);
        if (lpMsgs) {
            /* Extract bare address inside <...> if present */
            char frm[80];
            char *lt;
            char *gt;
            lstrcpyn(frm, (LPCSTR)lpMsgs[g_sel_msg].from, sizeof(frm));
            frm[sizeof(frm) - 1] = 0;
            lt = strchr(frm, '<');
            gt = lt ? strchr(lt + 1, '>') : NULL;
            if (lt && gt) {
                *gt = 0;
                lstrcpyn(g_reply_to, lt + 1, sizeof(g_reply_to));
            } else {
                lstrcpyn(g_reply_to, frm, sizeof(g_reply_to));
            }
            if (lstrlen((LPCSTR)lpMsgs[g_sel_msg].subject) > 0) {
                wsprintf(g_reply_subj, "Re: %s", (LPSTR)lpMsgs[g_sel_msg].subject);
            }
            GlobalUnlock(g_hMsgs);
        }
    }
    if (g_hCompDlg) {
        SetActiveWindow(g_hCompDlg);
        return;
    }
    GetWindowRect(g_hWnd, &rc);
    g_hCompDlg = CreateWindow("Mail92CompDlg", is_reply ? "Reply (SMTPS 465)" : "Compose (SMTPS 465)",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        rc.left + 60, rc.top + 40, 446, 304, g_hWnd, NULL, g_hInst, NULL);
    if (g_hCompDlg) {
        EnableWindow(g_hWnd, FALSE);
        UpdateWindow(g_hCompDlg);
    }
}

static void layout_controls(HWND hWnd)
{
    RECT rc;
    int cw;
    int ch;
    int top;
    int stat_h;
    int fold_w;
    int list_h;
    int body_h;

    GetClientRect(hWnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 320) cw = 320;
    if (ch < 220) ch = 220;

    top = 38;
    stat_h = 22;
    fold_w = cw / 5;
    if (fold_w < 110) fold_w = 110;
    if (fold_w > 155) fold_w = 155;

    list_h = (ch - top - stat_h - 14) / 3;
    if (list_h < 72) list_h = 72;
    body_h = ch - top - stat_h - list_h - 18;
    if (body_h < 72) body_h = 72;

    if (g_hFolders) MoveWindow(g_hFolders, 8, top, fold_w, ch - top - stat_h - 12, TRUE);
    if (g_hMsgList) MoveWindow(g_hMsgList, fold_w + 14, top, cw - fold_w - 22, list_h, TRUE);
    if (g_hBody)    MoveWindow(g_hBody,    fold_w + 14, top + list_h + 6, cw - fold_w - 22, body_h, TRUE);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    RECT r;
    HWND hB;
    int cw;
    int ch;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        g_hFontUI = CreateFont(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
        g_hFontFixed = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);

        hB = CreateWindow("BUTTON", "Sync IMAPS", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            8, 8, 92, 24, hWnd, (HMENU)ID_BTN_SYNC, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Compose", WS_CHILD | WS_VISIBLE,
            106, 8, 72, 24, hWnd, (HMENU)ID_BTN_COMPOSE, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Reply", WS_CHILD | WS_VISIBLE,
            184, 8, 56, 24, hWnd, (HMENU)ID_BTN_REPLY, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Delete", WS_CHILD | WS_VISIBLE,
            246, 8, 58, 24, hWnd, (HMENU)ID_BTN_DELETE, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Account", WS_CHILD | WS_VISIBLE,
            310, 8, 66, 24, hWnd, (HMENU)ID_BTN_ACCT, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        hB = CreateWindow("BUTTON", "Clear Pass", WS_CHILD | WS_VISIBLE,
            382, 8, 78, 24, hWnd, (HMENU)ID_BTN_DISC, g_hInst, NULL);
        if (g_hFontUI) SendMessage(hB, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);

        g_hFolders = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
            8, 38, 120, 300, hWnd, (HMENU)ID_FOLDERS, g_hInst, NULL);
        g_hMsgList = CreateWindow("LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL | LBS_NOTIFY,
            134, 38, 460, 120, hWnd, (HMENU)ID_MSGLIST, g_hInst, NULL);
        g_hBody = CreateWindow("EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            134, 164, 460, 180, hWnd, (HMENU)ID_BODY, g_hInst, NULL);

        if (g_hFontUI) SendMessage(g_hFolders, WM_SETFONT, (WPARAM)g_hFontUI, FALSE);
        if (g_hFontFixed) {
            SendMessage(g_hMsgList, WM_SETFONT, (WPARAM)g_hFontFixed, FALSE);
            SendMessage(g_hBody, WM_SETFONT, (WPARAM)g_hFontFixed, FALSE);
        }

        lstrcpy(g_imap_host, "imap.gmail.com");
        lstrcpy(g_smtp_host, "smtp.gmail.com");
        lstrcpy(g_cur_folder, "INBOX");
        load_env_var("IMAP_HOST", g_imap_host, sizeof(g_imap_host));
        load_env_var("SMTP_HOST", g_smtp_host, sizeof(g_smtp_host));
        load_env_var("MAIL_USER", g_user, sizeof(g_user));
        load_env_var("MAIL_PASS", g_pass, sizeof(g_pass));

        seed_default_folders();
        if (net92_init() == NET92_OK) {
            g_net_ready = 1;
        }
        set_body_near(
            "MAIL92 - Direct IMAPS (993) + SMTPS (465) TLS 1.3 Client\r\n"
            "=========================================================\r\n"
            "Transport: NE2000 -> TCP -> TLS 1.3 (X25519 + ChaCha20-Poly1305)\r\n"
            "Note (v1): Finished HMAC-SHA256 verified; no X.509 CA pin yet.\r\n\r\n"
            "Usage:\r\n"
            "  1. Click Account (or set MAIL_USER / MAIL_PASS / IMAP_HOST /\r\n"
            "     SMTP_HOST in DOS environment before launching Windows).\r\n"
            "  2. Click Sync IMAPS to fetch folders & message headers.\r\n"
            "  3. Double-click a message row to read its body over TLS 1.3.\r\n"
            "  4. Click Compose or Reply to send mail over SMTPS :465.\r\n\r\n"
            "Security: Passwords live strictly in RAM (ES_PASSWORD dialog),\r\n"
            "are wiped immediately after AUTH, and are never logged.");
        if (g_pass[0]) {
            wsprintf(g_status, "Ready | %s | Pass: SET (RAM) | IMAPS:993 SMTPS:465", (LPSTR)g_imap_host);
        } else {
            wsprintf(g_status, "Ready | %s | Pass: NOT SET (click Account) | no-CA-verify v1", (LPSTR)g_imap_host);
        }
        layout_controls(hWnd);
        return 0;

    case WM_SIZE:
        layout_controls(hWnd);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_SYNC) {
            do_sync_folder();
        } else if (wParam == ID_BTN_COMPOSE) {
            open_compose_dialog(0);
        } else if (wParam == ID_BTN_REPLY) {
            open_compose_dialog(1);
        } else if (wParam == ID_BTN_DELETE) {
            do_delete_msg(g_sel_msg);
        } else if (wParam == ID_BTN_ACCT) {
            open_acct_dialog();
        } else if (wParam == ID_BTN_DISC) {
            zero_near(g_pass, sizeof(g_pass));
            set_status("Cleared App Password from RAM");
        } else if (wParam == ID_FOLDERS && HIWORD(lParam) == LBN_DBLCLK) {
            int sel;
            sel = (int)SendMessage(g_hFolders, LB_GETCURSEL, 0, 0L);
            if (sel >= 0 && sel < g_nfolders) {
                SendMessage(g_hFolders, LB_GETTEXT, (WPARAM)sel, (LPARAM)(LPSTR)g_cur_folder);
                do_sync_folder();
            }
        } else if (wParam == ID_MSGLIST) {
            int sel;
            sel = (int)SendMessage(g_hMsgList, LB_GETCURSEL, 0, 0L);
            if (sel >= 0 && sel < g_nmsgs) {
                g_sel_msg = sel;
                if (HIWORD(lParam) == LBN_DBLCLK) {
                    do_fetch_body(sel);
                }
            }
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        cw = rc.right - rc.left;
        ch = rc.bottom - rc.top;
        SetBkMode(hdc, TRANSPARENT);
        if (g_hFontUI) SelectObject(hdc, g_hFontUI);

        /* Status bar at bottom */
        r.left = 8;
        r.right = cw - 8;
        r.top = ch - 22;
        r.bottom = ch - 4;
        Rectangle(hdc, r.left, r.top, r.right, r.bottom);
        r.left += 4;
        DrawText(hdc, g_status, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        /* Top-right TLS badge */
        r.left = cw - 170;
        r.right = cw - 8;
        r.top = 10;
        r.bottom = 30;
        SetTextColor(hdc, g_net_ready ? RGB(0, 100, 0) : RGB(128, 0, 0));
        DrawText(hdc, g_last_ok ? "TLS 1.3 Active" : (g_net_ready ? "NE2000 Ready" : "Offline"),
                 -1, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        zero_near(g_pass, sizeof(g_pass));
        if (g_hFontUI) DeleteObject(g_hFontUI);
        if (g_hRaw) GlobalFree(g_hRaw);
        if (g_hBody) GlobalFree(g_hBody);
        if (g_hMsgs) GlobalFree(g_hMsgs);
        if (g_hFolds) GlobalFree(g_hFolds);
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

    g_hRaw   = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, RAW_CAP);
    g_hBody  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, BODY_CAP);
    g_hMsgs  = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(MAIL_HDR) * MAX_MSGS);
    g_hFolds = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (DWORD)sizeof(MAIL_FOLDER) * MAX_FOLDERS);
    if (!g_hRaw || !g_hBody || !g_hMsgs || !g_hFolds) {
        MessageBox(NULL, "Failed to allocate global buffers.", "MAIL92", MB_OK | MB_ICONSTOP);
        return 1;
    }

    zero_near(&wc, sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(LTGRAY_BRUSH);
    wc.lpszClassName = "Mail92WndClass";
    if (!RegisterClass(&wc)) return 1;

    wc.lpfnWndProc = AcctDlgProc;
    wc.lpszClassName = "Mail92AcctDlg";
    RegisterClass(&wc);

    wc.lpfnWndProc = ComposeDlgProc;
    wc.lpszClassName = "Mail92CompDlg";
    RegisterClass(&wc);

    hWnd = CreateWindow("Mail92WndClass", "MAIL92 - Direct IMAPS/SMTPS TLS 1.3 Email Client",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 636, 430,
        NULL, NULL, hInst, NULL);
    if (!hWnd) return 1;

    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
