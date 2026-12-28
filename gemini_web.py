#!/usr/bin/env python3
"""Local HTTP/1.0 web server for Windows 3.1 Future Edition (127.0.0.1:8080).

Reachable from Windows 3.1 inside DOSBox-X via NE2000 + libslirp at 10.0.2.2:8080.
Uses GEMINI_API_KEY in-memory (via Gemini REST API) when set, or falls back to
the local host `agy -p` CLI. Nothing is ever saved to disk or committed.
"""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import urllib.error
import urllib.request
from urllib.parse import parse_qs, urlparse

ROOT = os.path.dirname(os.path.abspath(__file__))
LAB_DIR = os.path.join(ROOT, "lab1992")
WIN_DIR = os.path.join(ROOT, "windows")
LOGS_DIR = os.path.join(ROOT, "logs")
TMP_DIR = os.path.join(ROOT, "tmp")

HOST = "127.0.0.1"
PORT = 8080
GEMINI_MODEL = os.environ.get("GEMINI_MODEL", "gemini-3.8-flash").strip() or "gemini-3.8-flash"

BUILD_LOCK = threading.Lock()

DREAM_DEF_TMPL = """NAME         {name}
DESCRIPTION  '{desc}'
EXETYPE      WINDOWS
STUB         'WINSTUB.EXE'
CODE         PRELOAD MOVEABLE DISCARDABLE
DATA         PRELOAD MOVEABLE MULTIPLE
HEAPSIZE     4096
STACKSIZE    8192
EXPORTS
    WndProc  @1
"""


def sanitize_exe_name(raw_name: str, default: str = "DREAM") -> str:
    name = os.path.basename((raw_name or "").strip())
    if "." in name:
        name = name.split(".", 1)[0]
    cleaned = re.sub(r"[^A-Za-z0-9_]", "", name).upper()[:8]
    return cleaned if cleaned else default


def make_def_text(exe_name: str, desc: str) -> str:
    safe_desc = re.sub(r"[^A-Za-z0-9 ()_.,:/-]", "", desc)[:60] or "Dreamware Win16 App"
    return DREAM_DEF_TMPL.format(name=exe_name.upper(), desc=safe_desc).replace("\n", "\r\n")


def sanitize_ascii(text: str, max_len: int = 1600) -> str:
    text = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", text)
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    out = []
    for ch in text:
        if ch == "\n" or 32 <= ord(ch) <= 126:
            out.append(ch)
        else:
            out.append(" ")
    cleaned = "".join(out).strip()
    if len(cleaned) > max_len:
        cleaned = cleaned[: max_len - 3] + "..."
    return cleaned.replace("\n", "\r\n")


def call_gemini_api(prompt: str, api_key: str, timeout_s: int = 45) -> str:
    url = f"https://generativelanguage.googleapis.com/v1beta/models/{GEMINI_MODEL}:generateContent"
    payload = json.dumps({"contents": [{"parts": [{"text": prompt}]}]}).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=payload,
        headers={
            "Content-Type": "application/json",
            "x-goog-api-key": api_key,
        },
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout_s) as resp:
            data = json.loads(resp.read().decode("utf-8", errors="replace"))
    except urllib.error.HTTPError as exc:
        err_msg = ""
        try:
            err_json = json.loads(exc.read().decode("utf-8", errors="replace"))
            err_msg = str(err_json.get("error", {}).get("message", ""))[:180]
        except Exception:
            pass
        return f"ERROR: Gemini API HTTP {exc.code}: {err_msg or exc.reason}"
    except urllib.error.URLError as exc:
        return f"ERROR: Gemini API network error: {exc.reason}"
    except TimeoutError:
        return "ERROR: Gemini API request timed out."
    except Exception as exc:
        return f"ERROR: Gemini API failed: {type(exc).__name__}"

    candidates = data.get("candidates") or []
    if not candidates:
        return "ERROR: Gemini API returned no candidates."
    parts = candidates[0].get("content", {}).get("parts") or []
    texts = [p.get("text", "") for p in parts if isinstance(p, dict) and p.get("text")]
    out = "".join(texts).strip()
    return out if out else "ERROR: Gemini API returned empty text."


def call_gemini(prompt: str, timeout_s: int = 45) -> str:
    api_key = os.environ.get("GEMINI_API_KEY", "").strip()
    if api_key:
        return call_gemini_api(prompt, api_key, timeout_s=timeout_s)

    cmd = [
        "agy",
        "-p",
        prompt,
        "--output-format",
        "text",
        "--print-timeout",
        f"{timeout_s}s",
    ]
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s + 10)
        if res.returncode != 0 and not res.stdout.strip():
            return f"ERROR: agy exited {res.returncode}: {(res.stderr or '').strip()[:200]}"
        return res.stdout.strip() or (res.stderr or "").strip()
    except subprocess.TimeoutExpired:
        return "ERROR: Gemini request timed out."
    except FileNotFoundError:
        return "ERROR: Set GEMINI_API_KEY or install local agy CLI on host PATH."
    except Exception as exc:
        return f"ERROR: {exc}"


def extract_c_code(reply: str) -> str:
    m = re.search(r"```(?:c|C)?\s*\n(.*?)```", reply, re.DOTALL)
    code = m.group(1) if m else reply
    lines = []
    for line in code.splitlines():
        if re.match(r"^\s*//", line):
            continue
        lines.append(line)
    return "\r\n".join(lines) + "\r\n"


def compile_dream(
    c_source: str,
    exe_name: str = "DREAM",
    desc: str = "Gemini Dreamware Win16 App (C 6.0)",
    preserve_def: bool = False,
):
    with BUILD_LOCK:
        os.makedirs(LOGS_DIR, exist_ok=True)
        os.makedirs(TMP_DIR, exist_ok=True)
        upper = sanitize_exe_name(exe_name, default="DREAM")
        base = upper.lower()

        src_path = os.path.join(LAB_DIR, f"{base}.c")
        def_path = os.path.join(LAB_DIR, f"{base}.def")
        exe_lab = os.path.join(LAB_DIR, f"{upper}.EXE")
        exe_win = os.path.join(WIN_DIR, f"{upper}.EXE")
        build_log = os.path.join(LOGS_DIR, f"{upper}.LOG")
        build_bat = os.path.join(TMP_DIR, "DREAMRUN.BAT")
        build_conf = os.path.join(TMP_DIR, "dream_build.conf")

        for p in (exe_lab, build_log):
            if os.path.exists(p):
                os.remove(p)

        with open(src_path, "w", encoding="ascii", errors="replace") as f:
            f.write(c_source)
        if not (preserve_def and os.path.exists(def_path)):
            with open(def_path, "w", encoding="ascii", errors="replace") as f:
                f.write(make_def_text(upper, desc))

        bat = (
            "@echo off\r\n"
            "d:\r\n"
            "cd \\lab1992\r\n"
            f"echo === {upper} BUILD === > c:\\logs\\{base}.log\r\n"
            f"cl -c -G2sw -W2 -AM -Oas -Zp {base}.c < nul >> c:\\logs\\{base}.log\r\n"
            "if errorlevel 1 goto done\r\n"
            f"link /NOD /AL:16 {base}.obj, {base}.exe, {base}.map, libw mlibcew toolhelp, {base}.def; < nul >> c:\\logs\\{base}.log\r\n"
            "if errorlevel 1 goto done\r\n"
            f"rc -31 {base}.exe < nul >> c:\\logs\\{base}.log\r\n"
            f"if exist {base}.exe copy {base}.exe d:\\win31\\build\\nodebug\\ >> c:\\logs\\{base}.log\r\n"
            ":done\r\n"
        )
        with open(build_bat, "w", encoding="ascii") as f:
            f.write(bat)

        conf = f"""[sdl]
output=surface
autolock=false

[dosbox]
machine=svga_s3
memsize=64
captures={LOGS_DIR}

[cpu]
core=dynamic
cputype=pentium_mmx
cycles=max

[dos]
xms=true
ems=true
umb=true
ver=5.0
lfn=false
files=120

[autoexec]
mount c {ROOT}
mount d {ROOT}
c:
set PATH=D:\\WIN31\\DEV\\TOOLS;D:\\WIN31\\WIN386R\\TOOLS;C:\\
set LIB=D:\\WIN31\\CORE\\LIBW;D:\\WIN31\\DEV\\LIB
set INCLUDE=D:\\WIN31\\CORE\\INC;D:\\WIN31\\DEV\\INC
set TMP=C:\\TMP
set TEMP=C:\\TMP
call C:\\TMP\\DREAMRUN.BAT
exit
"""
        with open(build_conf, "w", encoding="ascii") as f:
            f.write(conf)

        env = {**os.environ, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}
        subprocess.run(
            ["dosbox-x", "-conf", build_conf, "-nogui", "-nopromptfolder"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            env=env,
            timeout=60,
        )
        log_txt = ""
        if os.path.exists(build_log):
            with open(build_log, errors="replace") as lf:
                log_txt = lf.read()
        if os.path.exists(exe_lab) and os.path.getsize(exe_lab) > 1000:
            shutil.copy2(exe_lab, exe_win)
            return True, log_txt, os.path.getsize(exe_lab)
        return False, log_txt, 0


def build_dreamware(spec: str, exe_name: str = "DREAM", tag: str = "STORE") -> tuple[bool, str]:
    upper = sanitize_exe_name(exe_name, default="DREAM")
    sys_prompt = (
        "Write ONE complete, self-contained Microsoft C 6.0 Win16 program for Windows 3.1 "
        "(1992). Strict rules:\n"
        "- Return ONLY a single ```c code block, no prose.\n"
        "- Pure K&R or ANSI C89: NO // comments, declare ALL local variables at the top of every block.\n"
        "- Include ONLY <windows.h> (and optionally <stdio.h> or <stdlib.h> or <string.h>).\n"
        "- Export EXACTLY: long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)\n"
        "- WinMain signature: int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)\n"
        "- Windows 3.1 GDI rules: NO top-down DIBs (biHeight must be positive), NO GDI+ or Win32 APIs, "
        "use RGB(), CreateSolidBrush(), CreatePen(), FillRect(), Ellipse(), Rectangle(), MoveTo()/LineTo(), TextOut().\n"
        "- Make it visually colorful, interactive (click or timer), sized around 380x260, and fun!\n"
        f"Requested app ({upper}.EXE): {spec}\n"
    )
    print(f"[gemini_web] {tag} generating {upper}.EXE for: {spec}", flush=True)
    raw = call_gemini(sys_prompt, timeout_s=50)
    code = extract_c_code(raw)
    desc = f"Dreamware {upper} (C 6.0)"
    ok, log_txt, sz = compile_dream(code, exe_name=upper, desc=desc)
    if not ok:
        print(f"[gemini_web] {tag} retry 1 after CL.EXE errors...", flush=True)
        fix_prompt = (
            sys_prompt
            + "\nThe previous attempt failed to compile under Microsoft C 6.0 with:\n"
            + log_txt[-1200:]
            + "\nPrevious code:\n```c\n"
            + code[:3000]
            + "\n```\nReturn ONLY the fixed complete ```c code block."
        )
        raw2 = call_gemini(fix_prompt, timeout_s=50)
        code2 = extract_c_code(raw2)
        ok, log_txt, sz = compile_dream(code2, exe_name=upper, desc=desc)
    if ok:
        print(f"[gemini_web] {tag} BUILT {sz} bytes -> C:\\WINDOWS\\{upper}.EXE", flush=True)
        return True, f"BUILT|C:\\WINDOWS\\{upper}.EXE|{sz}"
    print(f"[gemini_web] {tag} FAILED:\n{log_txt[-600:]}", flush=True)
    return False, "ERR|Compile failed:\r\n" + sanitize_ascii(log_txt[-400:])


def build_fix(raw_filename: str, fault_info: str) -> tuple[bool, str]:
    fname = os.path.basename((raw_filename or "").strip())
    if not re.match(r"^[A-Za-z0-9_]{1,8}\.[cC]$", fname):
        return False, "ERR|Invalid source filename: " + sanitize_ascii(raw_filename[:40])
    stem = os.path.splitext(fname)[0].upper()
    lab_abs = os.path.abspath(LAB_DIR) + os.sep
    src_path = os.path.abspath(os.path.join(LAB_DIR, fname.lower()))
    if not src_path.startswith(lab_abs) or not os.path.exists(src_path):
        alt_path = os.path.abspath(os.path.join(LAB_DIR, fname))
        if alt_path.startswith(lab_abs) and os.path.exists(alt_path):
            src_path = alt_path
        else:
            return False, f"ERR|Source not found: lab1992/{fname}"

    with open(src_path, "r", encoding="ascii", errors="replace") as f:
        orig_src = f.read()

    sys_prompt = (
        "You are Self-Healing Dr. Watson inside genuine March 1992 Windows 3.1. "
        "Fix the crash/bug in the Microsoft C 6.0 Win16 source file below.\n"
        "Strict rules:\n"
        "- Return ONLY a single ```c code block, no prose.\n"
        "- Pure ANSI C89 / Microsoft C 6.0: NO // comments, declare ALL local variables at the top of every block.\n"
        "- Keep the same window class, title, controls, and exported WndProc signature.\n"
        "- Fix the reported fault cleanly and safely (for divide-by-zero, check divisor == 0 BEFORE dividing, "
        "avoid crashing, and display a clear colorful HEALED / safe error message on screen).\n"
        "- Do NOT use Win32 APIs, GDI+, or top-down DIBs.\n"
        f"\nFile: {fname}\n"
        f"Reported fault: {fault_info}\n"
        f"\nCurrent source:\n```c\n{orig_src[:6000]}\n```\n"
    )
    print(f"[gemini_web] FIX patching {fname} ({fault_info})", flush=True)
    raw = call_gemini(sys_prompt, timeout_s=50)
    fixed_code = extract_c_code(raw)
    ok, log_txt, sz = compile_dream(
        fixed_code,
        exe_name=stem,
        desc=f"Healed {stem} (AUTOFIX C 6.0)",
        preserve_def=True,
    )
    if not ok:
        print(f"[gemini_web] FIX retry 1 after CL.EXE errors for {fname}...", flush=True)
        retry_prompt = (
            sys_prompt
            + "\nThe previous fix failed to compile under Microsoft C 6.0 with:\n"
            + log_txt[-1200:]
            + "\nPrevious candidate:\n```c\n"
            + fixed_code[:4000]
            + "\n```\nReturn ONLY the fixed complete ```c code block."
        )
        raw2 = call_gemini(retry_prompt, timeout_s=50)
        fixed_code2 = extract_c_code(raw2)
        ok, log_txt, sz = compile_dream(
            fixed_code2,
            exe_name=stem,
            desc=f"Healed {stem} (AUTOFIX C 6.0)",
            preserve_def=True,
        )
    if ok:
        print(f"[gemini_web] FIX FIXED {sz} bytes -> C:\\WINDOWS\\{stem}.EXE", flush=True)
        return True, f"FIXED|C:\\WINDOWS\\{stem}.EXE|{sz}"

    with open(src_path, "w", encoding="ascii", errors="replace") as f:
        f.write(orig_src)
    print(f"[gemini_web] FIX FAILED for {fname}:\n{log_txt[-600:]}", flush=True)
    return False, "ERR|Fix compile failed:\r\n" + sanitize_ascii(log_txt[-400:])


def parse_pair_payload(raw_body: str, key_a: str, key_b: str) -> tuple[str, str]:
    text = (raw_body or "").strip()
    if not text:
        return "", ""
    if "=" in text and ("&" in text or text.startswith(key_a + "=") or text.startswith(key_b + "=")):
        qs = parse_qs(text, keep_blank_values=True)
        return (qs.get(key_a, [""])[0].strip(), qs.get(key_b, [""])[0].strip())
    if "|" in text:
        parts = text.split("|", 1)
        return parts[0].strip(), parts[1].strip()
    return text, ""


HOME_HTML = """<!DOCTYPE HTML PUBLIC "-//IETF//DTD HTML 2.0//EN">
<html>
<head><title>Windows 3.1 Future Edition</title></head>
<body>
<h1>Windows 3.1 Future Edition</h1>
<p>Welcome to the local HTTP/1.0 Gemini Web Gateway (NE2000 + SLiRP).</p>
<p>Guest IP: 10.0.2.15 | Host Gateway: 10.0.2.2:8080 | Zero COM Ports</p>
<hr>
<h2>Available Services</h2>
<ul>
<li><a href="/status">Server Status</a> - Check HTTP gateway and host agy CLI</li>
<li><a href="/ping">Ping Endpoint</a> - Plain-text health check</li>
<li><a href="/store">Dreamware App Store</a> - On-demand C 6.0 Win16 app builder (POST /store)</li>
<li><a href="/autofix">Self-Healing Dr. Watson</a> - Automated Win16 bug patcher (POST /fix)</li>
<li><a href="/ask?q=Hello+from+Windows+3.1+in+1992">Ask Gemini</a> - Live AI query over HTTP/1.0</li>
</ul>
<hr>
<p>Served by gemini_web.py on 127.0.0.1:8080 (keys kept in memory only, never saved).</p>
</body>
</html>
"""

STORE_HTML = """<!DOCTYPE HTML PUBLIC "-//IETF//DTD HTML 2.0//EN">
<html>
<head><title>Dreamware App Store</title></head>
<body>
<h1>Dreamware App Store</h1>
<p>Send HTTP/1.0 POST /store with body: APPNAME|short app description</p>
<p>Host compiles genuine 16-bit Microsoft C 6.0 Win16 EXE into C:\\WINDOWS\\.</p>
<p><a href="/">Back to Home</a> | <a href="/status">Status</a></p>
</body>
</html>
"""

AUTOFIX_HTML = """<!DOCTYPE HTML PUBLIC "-//IETF//DTD HTML 2.0//EN">
<html>
<head><title>Self-Healing Dr. Watson</title></head>
<body>
<h1>Self-Healing Dr. Watson</h1>
<p>Send HTTP/1.0 POST /fix with body: file.c|fault description</p>
<p>Reads lab1992/file.c, patches via local agy CLI, recompiles with C 6.0,</p>
<p>preserves .DEF exports, and restores original source on failure.</p>
<p><a href="/">Back to Home</a> | <a href="/status">Status</a></p>
</body>
</html>
"""


class GeminiWebHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt, *args):
        print(f"[gemini_web] {self.client_address[0]} - {fmt % args}", flush=True)

    def _send_bytes(self, status: int, content_type: str, data: bytes):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def _send_text(self, status: int, text: str):
        safe = sanitize_ascii(text, max_len=4000)
        self._send_bytes(status, "text/plain; charset=us-ascii", safe.encode("ascii", errors="replace"))

    def _send_html(self, status: int, html: str):
        self._send_bytes(status, "text/html; charset=us-ascii", html.encode("ascii", errors="replace"))

    def _read_body(self) -> str:
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            length = 0
        if length <= 0:
            return ""
        if length > 65536:
            length = 65536
        raw = self.rfile.read(length)
        return raw.decode("ascii", errors="replace")

    def do_GET(self):
        parsed = urlparse(self.path)
        path = parsed.path
        qs = parse_qs(parsed.query)

        if path == "/" or path == "/index.html":
            self._send_html(200, HOME_HTML)
            return
        if path == "/ping":
            self._send_text(200, "PONG|Windows 3.1 Future Edition Web Server (HTTP/1.0)")
            return
        if path == "/status":
            agy_path = shutil.which("agy")
            agy_state = "AVAILABLE" if agy_path else "MISSING"
            dosbox_state = "AVAILABLE" if shutil.which("dosbox-x") else "MISSING"
            has_key = bool(os.environ.get("GEMINI_API_KEY", "").strip())
            auth_mode = f"GEMINI_API_KEY ({GEMINI_MODEL}, in-memory)" if has_key else "LOCAL_AGY_CLI"
            body = (
                "STATUS|ONLINE\r\n"
                f"SERVER|Windows 3.1 Future Edition HTTP/1.0 ({HOST}:{PORT})\r\n"
                f"AUTH|{auth_mode}\r\n"
                f"AGY_CLI|{agy_state}\r\n"
                f"DOSBOX_X|{dosbox_state}\r\n"
                "BRIDGE|NE2000 0x300 / libslirp (10.0.2.2:8080)\r\n"
            )
            self._send_text(200, body)
            return
        if path == "/store":
            self._send_html(200, STORE_HTML)
            return
        if path == "/autofix":
            self._send_html(200, AUTOFIX_HTML)
            return
        if path == "/ask":
            q = qs.get("q", [""])[0].strip()
            if not q:
                self._send_text(400, "ERR|Missing query parameter ?q=...")
                return
            ans = call_gemini(
                "You are Gemini serving Windows 3.1 Future Edition over HTTP/1.0. "
                "Answer concisely (max 6 short lines, plain ASCII, no markdown). Question: " + q,
                timeout_s=35,
            )
            self._send_text(200, ans)
            return
        if path == "/favicon.ico":
            self._send_text(404, "Not found")
            return
        self._send_text(404, f"ERR|Not found: {path}")

    def do_POST(self):
        parsed = urlparse(self.path)
        path = parsed.path
        raw_body = self._read_body()

        if path == "/store":
            name, spec = parse_pair_payload(raw_body, "name", "spec")
            if not name:
                name = "DREAM"
            if not spec:
                spec = "a colorful bouncing ball demo"
            ok, reply = build_dreamware(spec, exe_name=name, tag="STORE")
            self._send_text(200 if ok else 500, reply)
            return
        if path == "/fix":
            fname, fault = parse_pair_payload(raw_body, "file", "fault")
            if not fname:
                self._send_text(400, "ERR|Usage: POST /fix with file|fault")
                return
            if not fault:
                fault = "Divide by zero at CS:IP"
            ok, reply = build_fix(fname, fault)
            self._send_text(200 if ok else 500, reply)
            return
        if path == "/ask":
            q = raw_body.strip()
            if "=" in q and q.startswith("q="):
                q = parse_qs(q).get("q", [""])[0].strip()
            if not q:
                self._send_text(400, "ERR|Empty prompt")
                return
            ans = call_gemini(
                "You are Gemini serving Windows 3.1 Future Edition over HTTP/1.0. "
                "Answer concisely (max 6 short lines, plain ASCII, no markdown). Question: " + q,
                timeout_s=35,
            )
            self._send_text(200, ans)
            return
        self._send_text(404, f"ERR|Unknown POST endpoint: {path}")


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else PORT
    srv = ThreadingHTTPServer((HOST, port), GeminiWebHandler)
    print(f"[gemini_web] Listening on http://{HOST}:{port}/ (guest: http://10.0.2.2:{port}/)", flush=True)
    has_key = bool(os.environ.get("GEMINI_API_KEY", "").strip())
    mode_desc = f"Gemini REST API ({GEMINI_MODEL}, key in memory)" if has_key else "Local agy CLI"
    print(f"[gemini_web] Mode: HTTP/1.0 | {mode_desc} | Nothing written to disk", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\n[gemini_web] Shutting down.", flush=True)
        srv.server_close()


if __name__ == "__main__":
    main()
