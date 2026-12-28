#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

MODE="standard"
START_WEB=1
for arg in "$@"; do
  case "$arg" in
    --386)     MODE="386" ;;
    --demo)    exec "$ROOT/LAUNCH_DEMO.SH" ;;
    --offline) START_WEB=0 ;;
    -h|--help)
      cat <<'EOF'
Usage: ./START.SH [--386 | --demo | --offline]
  (default)  Clean boot in Standard Mode (S3FUT.DRV 800x600x256 + PS/2 mouse + NE2000 TLS 1.3)
  --386      Boot 386 Enhanced Mode (WIN386.EXE + LABVXD.386 + PORTMON.386)
  --demo     Launch showcase suite on boot (restores clean WIN.INI run= on exit)
  --offline  Skip starting local gemini_web.py HTTP server (for Local C6 Store/AutoFix)
Mouse: click inside window to capture; Ctrl+F10 or middle-click to release.
EOF
      exit 0
      ;;
    *)
      echo "Unknown option: $arg (try --help)" >&2
      exit 1
      ;;
  esac
done

if ! command -v dosbox-x >/dev/null 2>&1; then
  echo "dosbox-x not found. Install it on macOS with:" >&2
  echo "  brew install dosbox-x" >&2
  exit 1
fi

if [[ ! -f "$ROOT/windows/WIN.COM" ]]; then
  echo "Missing $ROOT/windows/WIN.COM" >&2
  echo "windows/ is gitignored because it contains compiled Microsoft Windows 3.1 binaries." >&2
  echo "Provide your local windows/ directory (with SYSTEM/S3FUT.DRV, SYSTEM/MOUSE.DRV, etc.) and re-run ./START.SH." >&2
  exit 1
fi

mkdir -p "$ROOT/logs/caps" "$ROOT/tmp"

WEB_PID=""
KEY_BAT="$ROOT/tmp/GKEY.BAT"
KEY_CONF="$ROOT/tmp/dosbox-run-key.conf"
cleanup() {
  if [[ -n "$WEB_PID" ]]; then
    kill "$WEB_PID" 2>/dev/null || true
  fi
  if [[ -f "$KEY_BAT" ]]; then
    : > "$KEY_BAT" 2>/dev/null || true
    rm -f "$KEY_BAT"
  fi
  rm -f "$KEY_CONF"
}
trap cleanup EXIT

if [[ -z "${GEMINI_API_KEY:-}" && -t 0 ]]; then
  read -rsp "Gemini API key (Enter to skip; memory only): " GEMINI_API_KEY
  echo ""
fi
if [[ -n "${GEMINI_API_KEY:-}" ]]; then
  export GEMINI_API_KEY
fi

if [[ "$START_WEB" -eq 1 ]]; then
  if command -v python3 >/dev/null 2>&1; then
    if ! python3 -c "import socket; s=socket.socket(); s.settimeout(0.2); ok=s.connect_ex(('127.0.0.1', 8080))==0; s.close(); raise SystemExit(0 if ok else 1)" 2>/dev/null; then
      echo "Starting gemini_web.py (127.0.0.1:8080 -> local C6 Store/AutoFix)..."
      python3 "$ROOT/gemini_web.py" > "$ROOT/logs/gemini_web_live.log" 2>&1 &
      WEB_PID=$!
      sleep 0.4
    else
      echo "Local server already listening on 127.0.0.1:8080 (reusing)."
    fi
  fi
fi

if [[ "$MODE" == "386" ]]; then
  BASE_CONF="$ROOT/dosbox-run-386.conf"
  echo "Launching Windows 3.1 Future Edition (386 Enhanced Mode: WIN386 + LABVXD + PORTMON)..."
else
  BASE_CONF="$ROOT/dosbox-run.conf"
  echo "Launching Windows 3.1 Future Edition (800x600x256 S3FUT.DRV + PS/2 mouse + NE2000 TLS 1.3)..."
fi

CONF="$BASE_CONF"
if [[ -n "${GEMINI_API_KEY:-}" ]]; then
  # Inject key into DOS environment via transient 0600 batch file deleted before win starts
  if ! command -v python3 >/dev/null 2>&1; then
    echo "python3 required to prepare transient DOS key injection." >&2
    exit 1
  fi
  (
    umask 077
    python3 - "$BASE_CONF" "$KEY_BAT" "$KEY_CONF" <<'PY'
import os, sys

base_conf, key_bat, key_conf = sys.argv[1], sys.argv[2], sys.argv[3]
key = os.environ.get("GEMINI_API_KEY", "").strip()
bad = set("\r\n\0\"'&|<>^")
if any(ch in bad for ch in key):
    sys.stderr.write("Warning: GEMINI_API_KEY contains unsupported DOS batch characters; skipping injection.\n")
    raise SystemExit(2)

# Escape % for DOS batch processing
esc = key.replace("%", "%%")
fd = os.open(key_bat, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
with os.fdopen(fd, "wb") as f:
    f.write(("@echo off\r\n@set GEMINI_API_KEY=" + esc + "\r\n").encode("ascii", errors="strict"))

with open(base_conf, "rb") as f:
    lines = f.read().decode("ascii", errors="replace").splitlines()

out = []
injected = False
for line in lines:
    if not injected and line.strip().lower().startswith("win "):
        out.append("if exist C:\\TMP\\GKEY.BAT call C:\\TMP\\GKEY.BAT")
        out.append("if exist C:\\TMP\\GKEY.BAT del C:\\TMP\\GKEY.BAT > nul")
        injected = True
    out.append(line)

fd2 = os.open(key_conf, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
with os.fdopen(fd2, "wb") as f:
    f.write(("\r\n".join(out) + "\r\n").encode("ascii"))
PY
  ) && CONF="$KEY_CONF" || rm -f "$KEY_BAT" "$KEY_CONF"
  if [[ "$CONF" == "$KEY_CONF" ]]; then
    echo "GEMINI_API_KEY queued for DOS env injection (transient 0600 GKEY.BAT, deleted before win)."
  fi
fi

echo "Mouse: click inside window to capture; Ctrl+F10 or middle-click to release."

dosbox-x -conf "$CONF" -nopromptfolder
