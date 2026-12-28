#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
WIN="$ROOT/windows"
cd "$ROOT"

if ! command -v dosbox-x >/dev/null 2>&1; then
  echo "dosbox-x not found. Install it on macOS with:" >&2
  echo "  brew install dosbox-x" >&2
  exit 1
fi

if [[ ! -f "$WIN/WIN.COM" ]]; then
  echo "Missing $WIN/WIN.COM" >&2
  echo "windows/ is gitignored because it contains compiled Microsoft Windows 3.1 binaries." >&2
  exit 1
fi

mkdir -p "$ROOT/logs/caps" "$ROOT/tmp"

WEB_PID=""
restore() {
  if [[ -n "$WEB_PID" ]]; then
    kill "$WEB_PID" 2>/dev/null || true
  fi
  python3 - "$WIN/WIN.INI" <<'PY'
import sys
p = sys.argv[1]
lines = open(p, "rb").read().decode("ascii", errors="replace").splitlines()
out = ["run=" if l.lower().startswith("run=") else l for l in lines]
open(p, "wb").write(("\r\n".join(out) + "\r\n").encode("ascii"))
PY
}
trap restore EXIT

if ! python3 -c "import socket; s=socket.socket(); s.settimeout(0.2); ok=s.connect_ex(('127.0.0.1', 8080))==0; s.close(); raise SystemExit(0 if ok else 1)" 2>/dev/null; then
  if [[ -z "${GEMINI_API_KEY:-}" && -t 0 ]]; then
    read -rsp "Gemini API key (Enter to use local agy CLI; memory only, never saved): " GEMINI_API_KEY
    echo ""
    if [[ -n "$GEMINI_API_KEY" ]]; then
      export GEMINI_API_KEY
    fi
  fi
  echo "Starting gemini_web.py (local HTTP/1.0 server on 127.0.0.1:8080 -> guest 10.0.2.2:8080)..."
  python3 "$ROOT/gemini_web.py" > "$ROOT/logs/gemini_web_live.log" 2>&1 &
  WEB_PID=$!
  sleep 0.6
else
  echo "Local server already listening on 127.0.0.1:8080 (reusing)."
fi

# Temporarily launch the showcase suite on boot
python3 - "$WIN/WIN.INI" <<'PY'
import sys
p = sys.argv[1]
lines = open(p, "rb").read().decode("ascii", errors="replace").splitlines()
out = ["run=taskbar.exe doom92.exe voxel92.exe track92.exe web92.exe store92.exe" if l.lower().startswith("run=") else l for l in lines]
open(p, "wb").write(("\r\n".join(out) + "\r\n").encode("ascii"))
PY

echo "Launching Windows 3.1 Future Edition (800x600x256 S3FUT.DRV + OPL3 + NE2000 SLiRP HTTP)..."
echo "Mouse: click inside window to capture; Ctrl+F10 or middle-click to release."
dosbox-x -conf "$ROOT/dosbox-run-net.conf" -nopromptfolder
