#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
WIN="$ROOT/windows"
cd "$ROOT"
mkdir -p "$ROOT/logs/caps" "$ROOT/tmp"
echo "Checking compiled binaries..."
for f in WIN.COM PROGMAN.EXE WINFILE.EXE CALC.EXE CLOCK.EXE WINMINE.EXE SOL.EXE WRITE.EXE PBRUSH.EXE \
         NOTEPAD.EXE CALENDAR.EXE CARDFILE.EXE TERMINAL.EXE PACKAGER.EXE PRINTMAN.EXE RECORDER.EXE PIFEDIT.EXE \
         CONTROL.EXE CHARMAP.EXE CLIPBRD.EXE DRWATSON.EXE SYSEDIT.EXE TASKMAN.EXE \
         CUBE3D.EXE PLASMA.EXE SPYPRO.EXE TIMETRVL.EXE NEINSPEC.EXE WASM16.EXE \
         ICONED.EXE ASM16.EXE CRTSHADE.EXE PLAY92.EXE GPFTEST.EXE FONTDUAL.EXE \
         GEMINI92.EXE TASKBAR.EXE THEME92.EXE RAY92.EXE FM92.EXE SSMATRIX.SCR SSLIFE.SCR SSFIRE.SCR SSNEWS.SCR \
         DOOM92.EXE VOXEL92.EXE TRACE92.EXE SAND92.EXE SCENE92.EXE \
         TRACK92.EXE SCOPE92.EXE TETRIS92.EXE SNAKE92.EXE CHIP8WIN.EXE FRACT92.EXE \
         TASKPRO.EXE MOD92.EXE PHYS92.EXE ASTRO92.EXE PONG92.EXE LIFELAB.EXE \
         WINDEV92.EXE VBDESIGN.EXE EMU6502.EXE RESED92.EXE HEXDIFF.EXE SORT92.EXE JS92.EXE \
         MSGSPY92.EXE LOUPE92.EXE STORE92.EXE AUTOFIX.EXE BUGGY.EXE DREAM.EXE \
         WEB92.EXE PING92.EXE PORTVIEW.EXE NETDIAG.EXE \
         WSPONG92.EXE PKTSPY92.EXE NTP92.EXE AUDIO92.EXE JUKE92.EXE SYNTH92.EXE \
         GITHUB92.EXE WINUPD92.EXE CLOUD92.EXE FARM92.EXE VNC92.EXE HTTPD92.EXE DOCS92.EXE DROP92.EXE NOTARY92.EXE \
         GEMDDE.EXE AGENT92.EXE XLT92.EXE BATGEN92.EXE CRYPT92.EXE \
         MAIL92.EXE SSH92.EXE IRCS92.EXE IOT92.EXE \
         DESK92.EXE WIKI92.EXE FEED92.EXE NEWS92.EXE CHAIN92.EXE SQL92.EXE SCAN92.EXE \
         VMVIEW92.EXE RING0DBG.EXE DOOM256.EXE KART92.EXE \
         SPOT92.EXE TILE92.EXE EXPOSE92.EXE FLOW92.EXE TTF92.EXE MD92.EXE OLENET92.EXE CLIP92.EXE STAGE92.EXE \
         VID92.EXE SHADE92.EXE FLUID92.EXE DEMO92.EXE ANSI92.EXE GB92.EXE \
         IMG92.EXE MAP92.EXE QR92.EXE \
         SHEET92.EXE QUEST92.EXE COACH92.EXE BRAIN92.EXE TUTOR92.EXE \
         VAULT92.EXE SOC92.EXE WASMNET.EXE FUZZ92.EXE \
         BOOTANIM.EXE PAN92.EXE S3BENCH.EXE WIN95UI.EXE WINFIL92.EXE PORTAL92.EXE GPT92.EXE GPT92.MOD GPT92.TOK; do
  test -f "$WIN/$f" || { echo "MISSING: windows/$f"; exit 1; }
done
for f in DOSX.EXE KRNL286.EXE KRNL386.EXE GDI.EXE USER.EXE SHELL.DLL COMMDLG.DLL \
         OLECLI.DLL OLESVR.DLL TOOLHELP.DLL GL92.DLL WIN386.EXE \
         LABVXD.386 PORTMON.386 SNAPVXD.386 CLKVXD.386 JAILVXD.386 \
         VGA.3GR WINOA386.MOD \
         VGA.DRV SUPERVGA.DRV V7VGA.DRV S3FUT.DRV MOUSE.DRV CPWIN386.CPL FUTURECP.CPL; do
  test -f "$WIN/SYSTEM/$f" || { echo "MISSING: windows/SYSTEM/$f"; exit 1; }
done
for f in lab1992/TEST_CSS.HTM lab1992/TEST_JS.HTM lab1992/roots/isrgx1.der lab1992/roots/gtsr1.der lab1992/roots/digicrt2.der; do
  test -f "$ROOT/$f" || { echo "MISSING: $f"; exit 1; }
done
echo "Checking SYSTEM.INI [386Enh] 5 Ring-0 VxDs and clean WIN.INI..."
for vxd in labvxd.386 portmon.386 snapvxd.386 clkvxd.386 jailvxd.386; do
  grep -qi "^device=$vxd" "$WIN/SYSTEM.INI" || { echo "MISSING VxD entry in SYSTEM.INI: $vxd"; exit 1; }
done
grep -qiE '^load=[[:space:]]*$' "$WIN/WIN.INI" || { echo "WIN.INI load= is not empty"; exit 1; }
grep -qiE '^run=[[:space:]]*$' "$WIN/WIN.INI" || { echo "WIN.INI run= is not empty"; exit 1; }
strings "$WIN/SYSTEM/MOUSE.DRV" | grep -q "Microsoft Mouse - Version 8.20" || { echo "WRONG MOUSE.DRV: expected Microsoft Mouse 8.20 (PS/2 + INT 33h)"; exit 1; }
for f in MAIN.GRP ACCESSOR.GRP GAMES.GRP LAB1992.GRP GEMINI.GRP FUTURE3D.GRP ARCDEV.GRP; do
  test -f "$WIN/$f" || { echo "MISSING: windows/$f"; exit 1; }
done
echo "Checking gemini_web.py syntax and zero serial COM in run configs..."
python3 -m py_compile "$ROOT/gemini_web.py"
! grep -iE '^\[serial\]|^serial[12]=' "$ROOT/dosbox-run.conf" "$ROOT/dosbox-run-net.conf" "$ROOT/dosbox-run-386.conf"
echo "All key binaries present. Running headless Standard Mode boot test (S3FUT.DRV 800x600x256)..."
rm -f "$WIN/BOOTLOG.TXT"
python3 - <<PY
import subprocess, time, os
p = subprocess.Popen(
    ["dosbox-x", "-conf", "$ROOT/dosbox-run.conf", "-nogui", "-nopromptfolder"],
    stdout=open("$ROOT/logs/verify_boot.log", "w"),
    stderr=subprocess.STDOUT,
    env={**os.environ, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}
)
time.sleep(10)
p.terminate()
try: p.wait(timeout=3)
except: p.kill()
PY
grep -q "LoadSuccess = s3fut.drv" "$WIN/BOOTLOG.TXT"
grep -q "LoadSuccess = DISPLAY.drv" "$WIN/BOOTLOG.TXT"
grep -q "LoadSuccess = progman.exe" "$WIN/BOOTLOG.TXT"
grep -q "INITDONE=TSRQuery" "$WIN/BOOTLOG.TXT"
echo "PASS: Standard Mode (S3FUT.DRV 800x600x256) booted to Program Manager."
echo "Running headless 386 Enhanced Mode boot test (WIN /3 /N /B + all 5 Ring-0 VxDs)..."
rm -f "$WIN/BOOTLOG.TXT"
python3 - <<PY
import subprocess, time, os
p = subprocess.Popen(
    ["dosbox-x", "-conf", "$ROOT/dosbox-run-386.conf", "-nogui", "-nopromptfolder"],
    stdout=open("$ROOT/logs/verify_boot_386.log", "w"),
    stderr=subprocess.STDOUT,
    env={**os.environ, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}
)
time.sleep(16)
p.terminate()
try: p.wait(timeout=3)
except: p.kill()
PY
grep -q "LoadSuccess = s3fut.drv" "$WIN/BOOTLOG.TXT"
grep -q "LoadSuccess = progman.exe" "$WIN/BOOTLOG.TXT"
grep -q "INITDONE=Final USER" "$WIN/BOOTLOG.TXT"
! grep -q "LoadFail" "$WIN/BOOTLOG.TXT"
! grep -q "Illegal Unhandled Interrupt Called 6$" "$ROOT/logs/verify_boot_386.log"
echo "PASS: 386 Enhanced Mode (WIN386.EXE + S3FUT.DRV + LABVXD/PORTMON/SNAPVXD/CLKVXD/JAILVXD) booted cleanly with 0 INT 6 errors!"
