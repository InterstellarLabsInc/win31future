#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
WIN="$ROOT/windows"
echo "Starting gemini_web.py (local HTTP/1.0 server on 127.0.0.1:8080 -> guest 10.0.2.2:8080)..."
python3 "$ROOT/gemini_web.py" > "$ROOT/logs/gemini_web_live.log" 2>&1 &
WEB_PID=$!
restore() {
  kill "$WEB_PID" 2>/dev/null || true
  python3 - "$WIN/WIN.INI" <<'PY'
import sys
p = sys.argv[1]
lines = open(p, "rb").read().decode("ascii", errors="replace").splitlines()
out = ["run=" if l.lower().startswith("run=") else l for l in lines]
open(p, "wb").write(("\r\n".join(out) + "\r\n").encode("ascii"))
PY
}
trap restore EXIT
sleep 0.6
# Temporarily launch the showcase suite on boot
python3 - "$WIN/WIN.INI" <<'PY'
import sys
p = sys.argv[1]
lines = open(p, "rb").read().decode("ascii", errors="replace").splitlines()
out = ["run=taskbar.exe doom92.exe voxel92.exe track92.exe web92.exe store92.exe" if l.lower().startswith("run=") else l for l in lines]
open(p, "wb").write(("\r\n".join(out) + "\r\n").encode("ascii"))
PY
echo "Launching Windows 3.1 Future Edition (800x600x256 S3FUT.DRV + OPL3 + NE2000 SLiRP HTTP)..."
dosbox-x -conf "$ROOT/dosbox-run-net.conf" -nopromptfolder
