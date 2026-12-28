#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
WIN="$ROOT/windows"
echo "Checking compiled binaries..."
for f in WIN.COM PROGMAN.EXE WINFILE.EXE CALC.EXE CLOCK.EXE WINMINE.EXE SOL.EXE WRITE.EXE PBRUSH.EXE \
         CALENDAR.EXE CARDFILE.EXE TERMINAL.EXE PACKAGER.EXE PRINTMAN.EXE RECORDER.EXE PIFEDIT.EXE \
         CUBE3D.EXE PLASMA.EXE SPYPRO.EXE TIMETRVL.EXE NEINSPEC.EXE WASM16.EXE \
         ICONED.EXE ASM16.EXE CRTSHADE.EXE PLAY92.EXE GPFTEST.EXE FONTDUAL.EXE \
         GEMINI92.EXE TASKBAR.EXE THEME92.EXE RAY92.EXE FM92.EXE SSMATRIX.SCR SSLIFE.SCR DREAM.EXE; do
  test -f "$WIN/$f" || { echo "MISSING: windows/$f"; exit 1; }
done
for f in DOSX.EXE KRNL286.EXE KRNL386.EXE GDI.EXE USER.EXE SHELL.DLL COMMDLG.DLL \
         OLECLI.DLL OLESVR.DLL TOOLHELP.DLL WIN386.EXE LABVXD.386 VGA.3GR WINOA386.MOD \
         VGA.DRV SUPERVGA.DRV V7VGA.DRV CPWIN386.CPL; do
  test -f "$WIN/SYSTEM/$f" || { echo "MISSING: windows/SYSTEM/$f"; exit 1; }
done
echo "All key binaries present. Running headless Standard Mode boot test..."
rm -f "$WIN/BOOTLOG.TXT"
python3 - <<PY
import subprocess, time, os
p = subprocess.Popen(
    ["dosbox-x", "-conf", "$ROOT/dosbox-run.conf", "-nogui", "-nopromptfolder"],
    stdout=open("$ROOT/logs/verify_boot.log", "w"),
    stderr=subprocess.STDOUT,
    env={**os.environ, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}
)
time.sleep(8)
p.terminate()
try: p.wait(timeout=3)
except: p.kill()
PY
grep -q "LoadSuccess = DISPLAY.drv" "$WIN/BOOTLOG.TXT"
grep -q "LoadSuccess = progman.exe" "$WIN/BOOTLOG.TXT"
grep -q "INITDONE=TSRQuery" "$WIN/BOOTLOG.TXT"
echo "PASS: Windows 3.1 Standard Mode (800x600 SUPERVGA.DRV) booted to Program Manager."
