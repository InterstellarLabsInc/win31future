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
  (default)  Clean boot in Standard Mode (S3FUT.DRV 800x600x256 + PS/2 mouse + NE2000 HTTP)
  --386      Boot 386 Enhanced Mode (WIN386.EXE + LABVXD.386 + PORTMON.386)
  --demo     Launch showcase suite on boot (restores clean WIN.INI run= on exit)
  --offline  Skip starting local gemini_web.py HTTP server on 127.0.0.1:8080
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
cleanup() {
  if [[ -n "$WEB_PID" ]]; then
    kill "$WEB_PID" 2>/dev/null || true
  fi
}
trap cleanup EXIT

if [[ "$START_WEB" -eq 1 ]]; then
  if command -v python3 >/dev/null 2>&1; then
    if ! python3 -c "import socket; s=socket.socket(); s.settimeout(0.2); ok=s.connect_ex(('127.0.0.1', 8080))==0; s.close(); raise SystemExit(0 if ok else 1)" 2>/dev/null; then
      if [[ -z "${GEMINI_API_KEY:-}" && -t 0 ]]; then
        read -rsp "Gemini API key (Enter to use local agy CLI; memory only, never saved): " GEMINI_API_KEY
        echo ""
        if [[ -n "$GEMINI_API_KEY" ]]; then
          export GEMINI_API_KEY
        fi
      fi
      echo "Starting gemini_web.py (127.0.0.1:8080 -> guest 10.0.2.2:8080)..."
      python3 "$ROOT/gemini_web.py" > "$ROOT/logs/gemini_web_live.log" 2>&1 &
      WEB_PID=$!
      sleep 0.4
    else
      echo "Local server already listening on 127.0.0.1:8080 (reusing)."
    fi
  fi
fi

if [[ "$MODE" == "386" ]]; then
  CONF="$ROOT/dosbox-run-386.conf"
  echo "Launching Windows 3.1 Future Edition (386 Enhanced Mode: WIN386 + LABVXD + PORTMON)..."
else
  CONF="$ROOT/dosbox-run.conf"
  echo "Launching Windows 3.1 Future Edition (800x600x256 S3FUT.DRV + PS/2 mouse + NE2000 SLiRP)..."
fi
echo "Mouse: click inside window to capture; Ctrl+F10 or middle-click to release."

dosbox-x -conf "$CONF" -nopromptfolder
