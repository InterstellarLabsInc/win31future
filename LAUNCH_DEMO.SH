#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
WIN="$ROOT/windows"
echo "Starting geminid.py (COM2 TCP bridge on 127.0.0.1:1992)..."
python3 "$ROOT/geminid.py" > "$ROOT/logs/geminid_live.log" 2>&1 &
GEM_PID=$!
trap 'kill $GEM_PID 2>/dev/null || true' EXIT
sleep 0.6
# Temporarily launch the showcase suite on boot
python3 - "$WIN/WIN.INI" <<'PY'
import sys
p = sys.argv[1]
lines = open(p, "rb").read().decode("ascii", errors="replace").splitlines()
out = ["run=taskbar.exe ray92.exe fm92.exe theme92.exe gemini92.exe" if l.lower().startswith("run=") else l for l in lines]
open(p, "wb").write(("\r\n".join(out) + "\r\n").encode("ascii"))
PY
echo "Launching Windows 3.1 (800x600 SUPERVGA.DRV + OPL3 + COM2 Gemini)..."
dosbox-x -conf "$ROOT/dosbox-run-gemini.conf" -nopromptfolder
# Restore clean boot default
python3 - "$WIN/WIN.INI" <<'PY'
import sys
p = sys.argv[1]
lines = open(p, "rb").read().decode("ascii", errors="replace").splitlines()
out = ["run=" if l.lower().startswith("run=") else l for l in lines]
open(p, "wb").write(("\r\n".join(out) + "\r\n").encode("ascii"))
PY
