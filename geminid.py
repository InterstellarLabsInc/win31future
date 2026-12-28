#!/usr/bin/env python3
"""Host-side COM1 TCP bridge (127.0.0.1:1992) connecting genuine 1992 Windows 3.1
to the live agy CLI (real model responses + Dreamware Win16 C 6.0 compilation)."""

import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.abspath(__file__))
LAB_DIR = os.path.join(ROOT, "lab1992")
WIN_DIR = os.path.join(ROOT, "windows")
BLD_DIR = os.path.join(ROOT, "win31", "build", "nodebug")
LOGS_DIR = os.path.join(ROOT, "logs")
TMP_DIR = os.path.join(ROOT, "tmp")

HOST = "127.0.0.1"
PORT = 1992

DREAM_DEF = """NAME         DREAM
DESCRIPTION  'Gemini Dreamware Win16 App (C 6.0)'
EXETYPE      WINDOWS
STUB         'WINSTUB.EXE'
CODE         PRELOAD MOVEABLE DISCARDABLE
DATA         PRELOAD MOVEABLE MULTIPLE
HEAPSIZE     4096
STACKSIZE    8192
EXPORTS
    WndProc  @1
"""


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


def call_gemini(prompt: str, timeout_s: int = 45) -> str:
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
    except Exception as exc:
        return f"ERROR: {exc}"


def extract_c_code(reply: str) -> str:
    m = re.search(r"```(?:c|C)?\s*\n(.*?)```", reply, re.DOTALL)
    code = m.group(1) if m else reply
    # Ensure ANSI C89 / Microsoft C 6.0 safety basics (strip // comments if any slipped in)
    lines = []
    for line in code.splitlines():
        # Strip whole-line // comments only to avoid breaking strings
        if re.match(r"^\s*//", line):
            continue
        lines.append(line)
    return "\r\n".join(lines) + "\r\n"


def compile_dream(c_source: str):
    os.makedirs(LOGS_DIR, exist_ok=True)
    os.makedirs(TMP_DIR, exist_ok=True)
    dream_c = os.path.join(LAB_DIR, "dream.c")
    dream_def = os.path.join(LAB_DIR, "dream.def")
    dream_exe_lab = os.path.join(LAB_DIR, "DREAM.EXE")
    dream_exe_win = os.path.join(WIN_DIR, "DREAM.EXE")
    dream_log = os.path.join(LOGS_DIR, "DREAM.LOG")
    dream_bat = os.path.join(TMP_DIR, "DREAMRUN.BAT")
    dream_conf = os.path.join(TMP_DIR, "dream_build.conf")

    for p in (dream_exe_lab, dream_log):
        if os.path.exists(p):
            os.remove(p)

    with open(dream_c, "w", encoding="ascii", errors="replace") as f:
        f.write(c_source)
    with open(dream_def, "w", encoding="ascii") as f:
        f.write(DREAM_DEF.replace("\n", "\r\n"))

    bat = (
        "@echo off\r\n"
        "d:\r\n"
        "cd \\lab1992\r\n"
        "echo === DREAM BUILD === > c:\\logs\\dream.log\r\n"
        "cl -c -G2sw -W2 -AM -Oas -Zp dream.c < nul >> c:\\logs\\dream.log\r\n"
        "if errorlevel 1 goto done\r\n"
        "link /NOD /AL:16 dream.obj, dream.exe, dream.map, libw mlibcew toolhelp, dream.def; < nul >> c:\\logs\\dream.log\r\n"
        "if errorlevel 1 goto done\r\n"
        "rc -31 dream.exe < nul >> c:\\logs\\dream.log\r\n"
        "if exist dream.exe copy dream.exe d:\\win31\\build\\nodebug\\ >> c:\\logs\\dream.log\r\n"
        ":done\r\n"
    )
    with open(dream_bat, "w", encoding="ascii") as f:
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
    with open(dream_conf, "w", encoding="ascii") as f:
        f.write(conf)

    env = {**os.environ, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}
    subprocess.run(
        ["dosbox-x", "-conf", dream_conf, "-nogui", "-nopromptfolder"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        env=env,
        timeout=60,
    )
    log_txt = ""
    if os.path.exists(dream_log):
        log_txt = open(dream_log, errors="replace").read()
    if os.path.exists(dream_exe_lab) and os.path.getsize(dream_exe_lab) > 1000:
        shutil.copy2(dream_exe_lab, dream_exe_win)
        return True, log_txt, os.path.getsize(dream_exe_lab)
    return False, log_txt, 0


def build_dreamware(spec: str) -> str:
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
        f"Requested app: {spec}\n"
    )
    print(f"[geminid] DREAM generating code for: {spec}", flush=True)
    raw = call_gemini(sys_prompt, timeout_s=50)
    code = extract_c_code(raw)
    ok, log_txt, sz = compile_dream(code)
    if not ok:
        print("[geminid] DREAM retry 1 after CL.EXE errors...", flush=True)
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
        ok, log_txt, sz = compile_dream(code2)
    if ok:
        print(f"[geminid] DREAM BUILT {sz} bytes -> C:\\WINDOWS\\DREAM.EXE", flush=True)
        return f"BUILT|C:\\WINDOWS\\DREAM.EXE|{sz}"
    print(f"[geminid] DREAM FAILED:\n{log_txt[-600:]}", flush=True)
    return "ERR|Compile failed:\r\n" + sanitize_ascii(log_txt[-400:])


def handle_command(line: str) -> str:
    line = line.strip()
    if not line:
        return "ERR|Empty command"
    print(f"[geminid] <- {line[:120]}", flush=True)
    if line == "PING":
        return "PONG|Gemini COM1 Bridge Online (1992 <-> Live AI)"
    if line.startswith("ASK|"):
        q = line[4:].strip()
        ans = call_gemini(
            "You are Gemini running inside genuine March 1992 Windows 3.1 over a COM1 serial bridge. "
            "Answer concisely (max 6 short lines, plain ASCII, no markdown symbols). Question: " + q,
            timeout_s=35,
        )
        return "ANS|" + sanitize_ascii(ans, 900)
    if line.startswith("NOTE|"):
        txt = line[5:].strip()
        ans = call_gemini(
            "You are embedded inside Microsoft Windows 3.1 Notepad over COM1. "
            "Respond concisely in plain ASCII (no markdown, max 8 short lines) to this note:\n" + txt,
            timeout_s=35,
        )
        return "ANS|" + sanitize_ascii(ans, 1200)
    if line.startswith("DREAM|"):
        spec = line[6:].strip() or "a colorful bouncing ball screensaver demo"
        return build_dreamware(spec)
    if line.startswith("THEME|"):
        vibe = line[6:].strip()
        ans = call_gemini(
            f"Return ONLY 5 comma-separated 6-digit hex RGB colors (no #, no text) for a Windows 3.1 theme inspired by: {vibe}. "
            "Order: desktop,window_bg,window_text,active_titlebar,titlebar_text.",
            timeout_s=25,
        )
        hexes = re.findall(r"[0-9A-Fa-f]{6}", ans)
        if len(hexes) >= 5:
            return "THEME|" + ",".join(h.upper() for h in hexes[:5])
        return "THEME|004040,FFFFFF,000000,000080,FFFFFF"
    return "ERR|Unknown command: " + sanitize_ascii(line[:60])


def serve_client(conn: socket.socket, addr):
    print(f"[geminid] COM1 connected from {addr}", flush=True)
    buf = b""
    try:
        while True:
            chunk = conn.recv(4096)
            if not chunk:
                break
            buf += chunk
            while b"\n" in buf:
                raw_line, buf = buf.split(b"\n", 1)
                cmd = raw_line.decode("ascii", errors="replace").strip("\r\n ")
                if not cmd:
                    continue
                reply = handle_command(cmd)
                payload = (reply + "\r\nEND_REPLY\r\n").encode("ascii", errors="replace")
                conn.sendall(payload)
                print(f"[geminid] -> {len(payload)} bytes", flush=True)
    except Exception as exc:
        print(f"[geminid] client error: {exc}", flush=True)
    finally:
        conn.close()
        print(f"[geminid] COM1 disconnected {addr}", flush=True)


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else PORT
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((HOST, port))
    srv.listen(4)
    print(f"[geminid] Listening on {HOST}:{port} for DOSBox-X COM2/COM1 nullmodem...", flush=True)
    while True:
        conn, addr = srv.accept()
        t = threading.Thread(target=serve_client, args=(conn, addr), daemon=True)
        t.start()


if __name__ == "__main__":
    main()
