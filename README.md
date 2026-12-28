# Windows 3.1 RTM (March 1992) — Source Build & Lab Add-Ons

A complete build of the genuine **Microsoft Windows 3.1 RTM (Build 3.10.0.103, March 1992)** source tree compiled using the original 1992 Microsoft 16-bit/32-bit toolchain (`CL.EXE` C 6.0, `MASM` 5.10A/5.10B, `LINK` 5.20, `LINK386`, `RC` 3.10, `XMSMAKE`, `DEVLIB`) inside **DOSBox-X**, with custom 1992-era C 6.0 / MASM add-ons and source modifications.

> **Why DOSBox-X instead of Parallels on Apple Silicon?**
> Even when passing `-d win-311` to `prlctl create`, Parallels Desktop 27.1.0 on ARM64 Macs wraps the VM in `efi-arm64` / `type=arm` (`MonitorArm`). DOSBox-X gives genuine 386 real mode, 286 protected mode (`DOSX.EXE` + `KRNL286.EXE`), 386 Enhanced Mode (`WIN386.EXE` + Ring-0 VxDs), Sound Blaster 16 + OPL3 audio, and S3 / Video7 256-color SuperVGA inside a native macOS SDL2 window.

---

## Quick Start

### 1. Install DOSBox-X (macOS)

```bash
brew install dosbox-x
```

### 2. Boot Windows 3.1

From this directory (`/Users/faisalabid/Development/workspace/win31-1992`):

```bash
# Standard Mode (DOSX.EXE + KRNL286.EXE)
dosbox-x -conf dosbox-run.conf

# 386 Enhanced Mode (WIN386.EXE + KRNL386.EXE + 28 VxDs + LABVXD.386)
dosbox-x -conf dosbox-run-386.conf
```

Use `dosbox-run.conf` for Standard Mode or `dosbox-run-386.conf` for Enhanced Mode.

### 3. Switch Display Drivers (`windows/SYSTEM.INI` `[boot]`)

| Driver | Mode | `SYSTEM.INI` setting | Verification |
|---|---|---|---|
| `SUPERVGA.DRV` *(default)* | **800×600, 16 colors** | `display.drv=supervga.drv` | Verified live (`BOOTLOG` + screenshot) |
| `VGA.DRV` | 640×480, 16 colors | `display.drv=vga.drv` | Verified live (`BOOTLOG`) |
| `V7VGA.DRV` | Video7 256-color SVGA | `display.drv=v7vga.drv` | Compiled & loads (`DOSBox-X svga_s3` lacks Video7 `INT 10h AH=6F05`, so display garbles unless run on Video7 hardware/emulator) |

### Boot Verification Status

- **Standard Mode (`WIN /S /N /B`, default `dosbox-run.conf`)**: Verified end-to-end with `800×600` `SUPERVGA.DRV` — boots straight into `Program Manager` with `1992+ Lab`, `Main`, `Accessories`, and `Games` groups plus live `CLOCK.EXE` (`[15023K free]`), `CUBE3D.EXE`, `PLASMA.EXE`, and `SPYPRO.EXE` (`349` heap items, `15046 KB` free). Run `./VERIFY.SH` to check all binaries and `BOOTLOG.TXT`.
- **386 Enhanced Mode (`WIN /3 /N /B`, `dosbox-run-386.conf`)**: `WIN386.EXE` (532 KB), `VMM.386`, all 28 core VxDs, `WINOA386.MOD`, `VGA.3GR`, `PIFEDIT.EXE`, `CPWIN386.CPL`, and custom `LABVXD.386` all compile cleanly. Under DOSBox-X 2026.12.01, `WIN /3` enters Enhanced Mode and reaches the `PAGEFILE` VxD callout before hitting `#UD` (`INT 6`) on `core=normal` / stalling on `core=dynamic`.

### 4. Audio (`windows/SYSTEM.INI`)

Sound Blaster 16 + OPL3 is configured via `SNDBLST2.DRV` and `MSADLIB.DRV` (`port=220`, `int=7`, `dmachannel=1`). Launch **`PLAY92.EXE`** to play `TADA.WAV`, `CHIMES.WAV`, `CHORD.WAV`, `DING.WAV`, and FM-synthesized `CANYON.MID`.

---

## What Was Built From the Original 1992 Source Tree

### Core OS & Subsystem Binaries (`win31/build/nodebug/`)

- **Boot & Kernels**: `WIN.COM`, `DOSX.EXE`, `KRNL286.EXE`, `KRNL386.EXE`, `GDI.EXE` (with full TrueType `t2_win.lib`), `USER.EXE`, `SYSTEM.DRV`, `DSWAP.EXE`, `WSWAP.EXE`, `WINOLDAP.MOD`, `WINOA386.MOD`, `VGACOLOR.2GR`, `VGA.3GR`
- **386 Enhanced Mode**: `WIN386.EXE` (`VMM.386` + all 28 core VxDs packed via `DEVLIB.EXE`: `INT13`, `WDCTRL`, `VMD`, `VNETBIOS`, `DOSNET`, `EBIOS`, `VDDVGA`, `VKD`, `VPICD`, `VTD`, `REBOOT`, `VDMAD`, `VSD`, `V86MMGR`, `PAGESWAP`, `DOSMGR`, `VMPOLL`, `WSHELL`, `BLOCKDEV`, `PAGEFILE`, `VFD`, `PARITY`, `BIOSXLAT`, `VCD`, `VMCPD`, `COMBUFF`, `CDPSCSI`, `QEMMFIX`), plus `PIFEDIT.EXE` and `CPWIN386.CPL`
- **DLLs & Libraries**: `SHELL.DLL`, `COMMDLG.DLL`, `VER.DLL`, `LZEXPAND.DLL`, `TOOLHELP.DLL`, `OLECLI.DLL`, `OLESVR.DLL`, `RECORDER.DLL`, plus matching import libraries
- **Display & Hardware Drivers**: `VGA.DRV`, `SUPERVGA.DRV` (800×600), `V7VGA.DRV` (256-color SVGA), `KEYBOARD.DRV`, `COMM.DRV`, `MSCMOUSE.DRV` (`MOUSE.DRV`), plus Sound Blaster / AdLib / MCI multimedia drivers (`MMSOUND.DRV`, `MMSYSTEM.DLL`, `SNDBLST2.DRV`, `MSADLIB.DRV`, `MCIWAVE.DRV`, `MCISEQ.DRV`, `TIMER.DRV`, `MIDIMAP.DRV`, `MPU401.DRV`, `SPEAKER.DRV`)
- **Shell & Screen Savers**: `PROGMAN.EXE`, `WINFILE.EXE`, `CONTROL.EXE`, `MAIN.CPL`, `TASKMAN.EXE`, `PRINTMAN.EXE`, `SSSTARS.SCR`, `SSMYST.SCR`, `SSMARQUE.SCR`, `SSFLYWIN.SCR`, `SCRNSAVE.SCR`
- **Fonts & Media**: 8 VGA `.FON` raster fonts, 5 DOS-box `*WOA.FON` + `DOSAPP.FON`, 14 `.TTF` TrueType fonts + `.FOT` files, 30 `.BMP` wallpapers, `.WAV` & `CANYON.MID`
- **Classic Applications**: `CALC.EXE`, `CALENDAR.EXE`, `CARDFILE.EXE`, `CHARMAP.EXE`, `CLIPBRD.EXE`, `CLOCK.EXE`, `DRWATSON.EXE`, `NOTEPAD.EXE`, `PACKAGER.EXE`, `PBRUSH.EXE`, `RECORDER.EXE`, `SOL.EXE`, `SYSEDIT.EXE`, `TERMINAL.EXE`, `WINMINE.EXE`, `WRITE.EXE`

---

## Original 1992 Source Modifications

Direct C/RC edits compiled back into the genuine Windows 3.1 binaries:

| File | Modification |
|---|---|
| `win31/core/shell/progman/PMCOMMAN.C` | Custom `ShellAbout` banner: `"Windows 3.1 RTM Source Lab (1992+ Build)"` |
| `win31/apps/clock/CLOCK.C` | Live free memory readout `[XXXXK free]` in the Clock title bar (`GetFreeSpace(0) >> 10`) |
| `win31/apps/calc/SCIMENU.C` | Updated About dialog text: `"Enhanced 1992 Source Lab Build"` |
| `win31/apps/games/winmine/STRINGS.INC` | Updated Minesweeper credit line with `(1992 Source Lab)` |

---

## Custom Add-Ons (`lab1992/`)

### Ring-0 Virtual Device Driver (`lab1992/labvxd/`)

- **`LABVXD.386`** — Custom 32-bit Ring-0 VxD (Device ID `0x7A19`) built with `MASM5` + `LINK386` + `ADDHDR`.
  - Dispatches `Device_Init`, `Create_VM`, `Destroy_VM`, and calls `VMMcall Get_System_Time` (`DYNALINK` `INT 20h` service).
  - Exposes a real Protected-Mode API (`INT 2Fh`, `AX=1684h`, `BX=7A19h`) queried by `SPYPRO.EXE` to display live VMM uptime (ms), active/created VM counts, and API hit count.

### 12 Custom Win16 C 6.0 Applications (`lab1992/*.c`)

| Executable | Description |
|---|---|
| `CUBE3D.EXE` | Software integer Z-buffered rotating 3D cube (`StretchDIBits`) |
| `PLASMA.EXE` | 256-color VGA palette-cycling plasma demo |
| `SPYPRO.EXE` | Live `TOOLHELP.DLL` task/heap profiler + Ring-0 `LABVXD.386` telemetry (via `callvxd.asm`) |
| `TIMETRVL.EXE` | Real `WH_JOURNALRECORD` / `WH_JOURNALPLAYBACK` recorder, replay timeline bar, and `TIMETRVL.TRP` save/load |
| `NEINSPEC.EXE` | Live Win16 `NE` header & hex inspector on `C:\WINDOWS\*.EXE` |
| `WASM16.EXE` | Minimal WebAssembly MVP stack-machine interpreter loading `C:\WINDOWS\DEMO.WASM` |
| `ICONED.EXE` | 16×16 pixel editor writing valid Windows 3.x `CUSTOM.BMP` and `CUSTOM.ICO` |
| `ASM16.EXE` | Mini 16-bit x86 assembler, live stepper, and runnable DOS `.COM` emitter (`C:\TMP\HELLO92.COM`) |
| `CRTSHADE.EXE` | P31 green phosphor, VT220 amber, Trinitron RGB scanlines, and Floyd-Steinberg 16-color dither |
| `PLAY92.EXE` | Multimedia player (`mmsystem.h`) for `TADA/CHIMES/CHORD/DING.WAV` and OPL3 `CANYON.MID` |
| `GPFTEST.EXE` | `TOOLHELP` `NotifyRegister` monitor & controlled Div/0 / GPF tester for `DRWATSON.EXE` |
| `FONTDUAL.EXE` | Side-by-side TrueType (`.TTF`) vs. 1992 raster bitmap (`.FON`) renderer |

---

## Build Harness Shims

- `win31/dev/tools/BLDOUT.BAT` — SLM-free replacement (`if exist %1 del %1`)
- `win31/core/gdi/truetype/src/CTT.BAT` & `T2.RSP` — avoids DOS's 128-character command-line limit when archiving `t2_win.lib`
- `dosbox-build.conf` — headless DOSBox-X build environment (`core=dynamic`, `memsize=64`, `XMSMAKE`)
- `dosbox-run.conf` — Standard Mode boot config (`WIN /S /N /B`)

---

## Rebuilding Custom Add-Ons

```bash
# Recompile all lab1992 Win16 apps inside DOSBox-X using dosbox-build.conf
cd lab1992
# Run BUILDLAB.BAT from C:\LAB1992 inside DOSBox-X (copies .EXE outputs into \WIN31\BUILD\NODEBUG\)
```

*Note: This workspace clones the original archive into `win31-1992/win31/` and never modifies `win31/extracted/`.*
