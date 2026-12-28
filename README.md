# Windows 3.1 Future Edition (`win31future`)

A real build of the **Microsoft Windows 3.1 RTM (Build 3.10.0.103, March 1992)** source tree compiled with the original 1992 Microsoft 16-bit/32-bit toolchain (`CL.EXE` C 6.0, `MASM` 5.10A/5.10B, `LINK` 5.20, `LINK4` 5.01.17, `LINK386`, `RC` 3.10, `XMSMAKE`, `DEVLIB`) inside **DOSBox-X**—reimagined as **Windows 3.1 Future Edition** with:

- A **custom `Windows 3.1 Future Edition` boot splash** (`WIN.COM`, `40,604 B`, `560×400` strict `BI_RLE4`)
- A **true `800×600×256` S3/VESA display driver** (`S3FUT.DRV`, `99,088 B`, 233+ unique RGB colors)
- **Working 386 Enhanced Mode (`WIN /3 /N /B`)** with two custom Ring-0 VxDs (`LABVXD.386` + `PORTMON.386`) and `PORTVIEW.EXE`
- A **clean-room 16-bit NE2000 ISA Ethernet + ARP + IPv4 + ICMP + UDP/DNS + streaming TCP + native RFC 8446 TLS 1.3 (`TLS_CHACHA20_POLY1305_SHA256`, X25519 + ChaCha20-Poly1305 + SHA-256/HKDF)** stack (`net92.c`, `c92hash.c`, `c92ec.c`, `tls92.c` — zero COM ports, zero IRQs, zero TLS proxies, zero third-party TCP/IP or crypto)
- **Direct HTTPS websites in `WEB92.EXE`** (`www.google.com`, `www.microsoft.com/en-us/`, `chatgpt.com`, `example.com`) and **direct Google Gemini REST API calls in `GEMINI92.EXE`** (`https://generativelanguage.googleapis.com:443`) straight from 16-bit Windows 3.1
- **40+ custom Win16 C 6.0 apps**, games, 3D engines, Yamaha OPL3 FM trackers, emulators, dev tools, a Control Panel `.CPL` applet, a Virtual Desktop taskbar, a Dreamware App Store, and Self-Healing Dr. Watson—neatly organized across **6 bottom-row Program Manager groups**

---

## Screenshots

### Live Native TLS 1.3 Web Browser (`WEB92.EXE` → `https://www.google.com/`)
![WEB92 live HTTPS www.google.com over native TLS 1.3](docs/web92_google.png)

### Live Native TLS 1.3 Web Browser (`WEB92.EXE` → `https://www.microsoft.com/en-us/`)
![WEB92 live HTTPS www.microsoft.com over native TLS 1.3](docs/web92_microsoft.png)

### Live Native TLS 1.3 Web Browser (`WEB92.EXE` → `https://chatgpt.com/`)
![WEB92 live HTTPS chatgpt.com over native TLS 1.3](docs/web92_chatgpt.png)

### Direct Native TLS 1.3 Gemini REST API (`GEMINI92.EXE` → `generativelanguage.googleapis.com:443`)
![GEMINI92 direct TLS 1.3 Google Gemini REST API](docs/gemini92_tls13.png)

### Custom Boot Splash (`WIN.COM`)
![Windows 3.1 Future Edition Boot Splash](docs/future_boot_splash.png)

### Clean Default Boot (`S3FUT.DRV` 800×600×256, 6 Bottom-Row Groups)
![Clean Windows 3.1 Future Edition Boot](docs/clean_boot.png)

### True 256-Color Rendering (`S3FUT.DRV` + `256COLOR.BMP`)
![S3FUT.DRV 800x600x256](docs/s3fut_800x600_256.png)

### 3D Engines & Demoscene (`DOOM92`, `VOXEL92`, `SCENE92` + Virtual Desktops)
![3D & Demoscene Showcase](docs/showcase_3d.png)

### Audio, Oscilloscope & Arcade (`SCOPE92`, `TRACK92`, `TETRIS92`, `CHIP8WIN`)
![Audio & Arcade Showcase](docs/showcase_arc_audio.png)

### Dev Tools & Visual Dialog Builder (`VBDESIGN`, `WINDEV92`, `RESED92`, `EMU6502`)
![Dev Tools Showcase](docs/showcase_dev.png)

### NE2000 Internet Suite (`WEB92`, `PING92`, `STORE92`, `AUTOFIX`)
![NE2000 Internet Suite](docs/showcase_internet.png)

### 386 Enhanced Mode (`WIN386.EXE` + `PORTMON.386` + `LABVXD.386` + `TASKPRO`)
![386 Enhanced Mode Showcase](docs/showcase_386_portmon.png)

---

## Quick Start

### 1. Prerequisites (macOS)

```bash
brew install dosbox-x
# Optional: ./START.SH prompts for GEMINI_API_KEY (masked, memory-only):
#   - passed to Windows 3.1 via a transient 0600 tmp/GKEY.BAT deleted before WIN starts
#     and read in-memory by GEMINI92.EXE via GetDOSEnvironment() (never saved or logged)
#   - also exported in memory to gemini_web.py for optional local C 6.0 STORE92/AUTOFIX builds
```

### 2. One-Command Launch on macOS

```bash
./START.SH            # Clean default boot (800x600x256 S3FUT.DRV + PS/2 mouse + NE2000 TLS 1.3)
./START.SH --386      # 386 Enhanced Mode (WIN /3 /N /B + LABVXD.386 + PORTMON.386)
./START.SH --demo     # Live showcase suite (restores clean WIN.INI run= on exit)
./START.SH --offline  # Clean boot without starting local gemini_web.py C 6.0 build helper
```

- **Mouse:** Click inside the DOSBox-X window to capture (`autolock=true`). Press **`Ctrl+F10`** or **middle-click** to release back to macOS.
- All run configs (`dosbox-run.conf`, `dosbox-run-386.conf`, `dosbox-run-net.conf`) use portable relative paths (`mount c .`, `captures=logs/caps`).
- *Note:* Because this repository is public, `windows/` (compiled Windows 3.1 binaries) and the unedited `win31/` source tree remain `.gitignore`d—drop in your locally built `windows/` directory to boot.

### 3. Direct DOSBox-X Commands

```bash
dosbox-x -conf dosbox-run.conf      # Standard Mode clean boot (direct HTTPS/TLS 1.3 works with no proxy!)
./LAUNCH_DEMO.SH                    # Showcase suite + optional gemini_web.py (127.0.0.1:8080 <-> 10.0.2.2:8080)
dosbox-x -conf dosbox-run-386.conf  # 386 Enhanced Mode
```

---

## Windows 3.1 (1992) vs. Windows 3.1 Future Edition

| Area | Windows 3.1 (1992) | Windows 3.1 Future Edition |
|---|---|---|
| **Boot Splash** | Standard blue Windows 3.1 logo | Custom `Windows 3.1 Future Edition` `560×400` strict `BI_RLE4` splash (`WIN.COM`, `40,604 B`) |
| **Graphics** | `VGA.DRV` (`640×480×16`) / Video-7 256-color | Custom `S3FUT.DRV` (`99,088 B`, true `800×600×256` S3 Trio64/VESA, software cursor, fixed `PLYBITM8.ASM` banking) |
| **Mouse** | Stock PS/2 or serial `MOUSE.DRV` | Microsoft Mouse 8.20 (`801`, `10,672 B`) with auto-detected `MouseType=PS2` + `INT 33h`, plus DOSBox-X `autolock=true` (`Ctrl+F10` / middle-click release) |
| **386 Enhanced Mode** | `WIN386.EXE` + stock VxDs *(stock `VMD/INT33.ASM` hits `INT 6` on duplicate load)* | Fixed `VMD.386` (`INT33.ASM` stray `pop es`), repacked `WIN386.EXE` (`544,789 B`), plus custom Ring-0 **`LABVXD.386`** (`0x7A19`), **`PORTMON.386`** (`0x7A1A`), and `PORTVIEW.EXE` |
| **Networking & HTTPS** | None built in (needed third-party TCP/IP / Trumpet WinSock) | Clean-room 16-bit **NE2000 ISA (`0x300`) + ARP + IPv4 + ICMP + UDP/DNS + streaming TCP + native RFC 8446 TLS 1.3** (`net92.c`, `c92hash.c`, `c92ec.c`, `tls92.c`, zero COM ports, zero proxy) + `WEB92.EXE` direct HTTPS/HTTP 1.1 browser + `PING92.EXE` |
| **AI & App Building** | None | **`GEMINI92.EXE`** calling `https://generativelanguage.googleapis.com:443` directly over native TLS 1.3 (transient `0600` boot-time `GEMINI_API_KEY` or masked in-app `Set Key`), plus **`STORE92.EXE`** (on-demand C 6.0 Dreamware App Store) and **`AUTOFIX.EXE`** (Self-Healing Dr. Watson via `TOOLHELP` + local `gemini_web.py`) |
| **Shell & Desktop** | Program Manager, single desktop, stock Control Panel | Clean Program Manager boot with **6 organized bottom-row groups**, plus optional `TASKBAR.EXE` (**4 virtual desktops** `[1][2][3][4]`), `THEME92.EXE`, `TASKPRO.EXE`, and custom Control Panel applet **`FUTURECP.CPL`** |
| **Classic Apps** | Stock `PROGMAN`, `NOTEPAD`, `CALC`, `WINMINE`, `CLOCK` | Patched from 1992 sources: `PROGMAN` branding, `NOTEPAD` (`Ctrl+G` Go-To-Line + `&Gemini` menu), `CALC` (live `HEX/DEC/OCT/BIN` strip), `WINMINE` (`F9` X-Ray toggle), `CLOCK` (live `[XXXXK free]` titlebar) |
| **3D, Audio & Arcade** | Solitaire, Minesweeper, basic `SNDREC` / MIDI | `DOOM92`, `VOXEL92`, `TRACE92`, `RAY92`, `SAND92`, `SCENE92`, `FRACT92`, `PHYS92`, `LIFELAB`, `CUBE3D`, `PLASMA`, `TRACK92` (4-ch OPL3), `MOD92`, `FM92`, `SCOPE92`, `TETRIS92`, `SNAKE92`, `ASTRO92`, `PONG92`, `CHIP8WIN`, `EMU6502` |
| **Screen Savers** | 5 stock `.SCR` savers | 5 stock + 3 custom: `SSMATRIX.SCR`, `SSLIFE.SCR`, `SSFIRE.SCR` |
| **Dev & Diagnostics** | External SDK required; log-only Dr. Watson | `WINDEV92` (in-OS C 6.0 IDE), `VBDESIGN` (VB1 Mini), `RESED92`, `HEXDIFF`, `SORT92`, `ASM16`, `WASM16`, `ICONED`, `NEINSPEC`, `SPYPRO`, `MSGSPY92`, `LOUPE92`, `TIMETRVL`, `CRTSHADE`, `FONTDUAL`, `GPFTEST`, `PLAY92` |
| **Launcher** | Manual DOS / `WIN.COM` | One-command portable macOS **`./START.SH`** (`--386`, `--demo`, `--offline`) with masked transient `GEMINI_API_KEY` injection and `./VERIFY.SH` boot suite |

---

## What's Inside

### 1. Graphics & Boot Splash (`S3FUT.DRV` & `WIN.COM`)
- **`win31/drivers/display/8plane/s3fut/` → `windows/SYSTEM/S3FUT.DRV` (`99,088 B`)**: Adapted from `v7vga/` (`v7vga/` untouched) for DOSBox-X `machine=svga_s3`: VESA `INT 10h AX=4F02h` mode init (`800×600×256` default `0103h`), S3 Trio64 `CR38/CR39` unlock, direct `CR35/CR51` 64KB banking across `BANK.INC`, `VGAUTIL.ASM`, `PLYBITM8.ASM` (`SetCurrentBankDL`), and `POLYLINE.ASM`, forced `swcurs_funcs` software cursor, and packed-8bpp `BBLT.ASM` routing. Fixed a Video-7 leftover in `PLYBITM8.ASM` that caused `-64` scanline bevel shifts.
- **`win31/core/winoldap/setup/logo/` → `windows/WIN.COM` (`40,604 B`)**: Custom `560×400` strict `BI_RLE4` `VGALOGO.RLE` boot splash (`make_future_logo.py`) repacked cleanly with `win.cnf` + `vgalogo.lgo`.
- **`win31/drivers/mouse/801/` → `windows/SYSTEM/MOUSE.DRV` (`10,672 B`)**: Genuine Microsoft Mouse Version 8.20 driver with PS/2 (`MouseType=PS2`) and `INT 33h` support, replacing `MSCMOUSE.DRV`. All DOSBox-X run configs enable `autolock=true`, `autolock_feedback=none`, and `middle_unlock=auto`.

### 2. 386 Enhanced Mode Cracked (`WIN386.EXE` + Ring-0 VxDs)
- **Root cause of the `INT 6` (`#UD`) crash loop**:
  1. `win31/win386r/vxd/vmd/INT33.ASM` executed a stray `pop es` at `Int33_RI_Abort_Load` when duplicate `mouse=*vmd` + `device=*vmd` triggered `BX=Duplicate_Device_ID`, corrupting the near return address. Removed the stray `pop es`, rebuilt `VMD.386`, and repacked `WIN386.EXE` (`544,789 B`) via `DEVLIB.EXE`.
  2. `windows/SYSTEM.INI` `[386Enh]` was missing `device=*dosmgr`, `device=*blockdev`, and `device=*biosxlat` (causing `DOSMGR 0015:0005` under `ems=true` / stalling under `ems=false`), and had duplicate `device=*vmd`.
  3. Commented out `timer=timer.drv` in `[drivers]` so Enhanced Mode boots popup-free without requiring `VTDAPI.386`.
- **`PORTMON.386` (`5,369 B`, Device ID `0x7A1A`)**: Ring-0 VxD (`lab1992/portmon/`) using `Install_IO_Handler` to count live IN/OUT hits on VGA `3C8h/3C9h`, OPL3 `388h/389h`, PIT `40h`, and KBD `60h`, exposing `PM_API` (`INT 2Fh AX=1684h BX=7A1Ah`).
- **`LABVXD.386` (`4,688 B`, Device ID `0x7A19`)**: Ring-0 VxD (`lab1992/labvxd/`) tracking `Create_VM`/`Destroy_VM` and exposing `Get_System_Time` via `PM_API`.
- **`PORTVIEW.EXE` (`11,616 B`)**: Live dashboard displaying Enhanced vs Standard Mode status, `PORTMON.386` 6-port counters/bar graph + OPL3 probe, and `LABVXD.386` stats.

### 3. Clean-Room NE2000 + Native 16-bit TLS 1.3 Internet Suite
**Zero COM ports. Zero TLS proxies. Zero committed API keys. Zero external TSRs or third-party TCP/IP or crypto code.**
- **`lab1992/net92.h` + `net92.c` (`NET92.OBJ`, `18,882 B`)**: Clean-room 16-bit C 6.0 `-AM` polling NE2000 (`0x300`, MAC `AC:DE:48:31:19:92`, word-mode DMA, RX ring `0x4C..0x7F`, zero IRQs) + ARP + IPv4 + ICMP Echo + UDP/DNS + **streaming TCP** (`net92_tcp_connect`/`send`/`recv`/`recv_exact`/`close`, `g_tcp_rx[1536]` stash, `TCP_RCV_WIN=4096`, `TCP_MSS=1200`, `ISR_OVW` recovery, out-of-order re-ACK) + legacy HTTP client.
- **`lab1992/crypto92.h` + `c92hash.c` (`7,102 B`) + `c92ec.c` (`8,052 B`)**: Pure ANSI C89 cryptographic primitives with **no 64-bit integer types** and **no FPU**, compiling identically on macOS `clang -std=c89` and 16-bit C 6.0 `-AM`:
  - `c92hash.c`: SHA-256 (FIPS 180-4 constants derived via 32-bit-limb integer math, zero hardcoded hex tables), HMAC-SHA256, HKDF-Extract, multi-block TLS 1.3 `HKDF-Expand-Label`, `Derive-Secret`, and `c92_rng_bytes` (Win16 SHA-256 counter DRBG; host `/dev/urandom`). Verified 20/20 vs Python `hashlib`/`hmac`.
  - `c92ec.c`: X25519 (GF(2²⁵⁵−19) radix-256 schoolbook in signed 32-bit `long t[64]`, Fermat inverse, constant-time `fe_cswap`/borrow), ChaCha20 (RFC 8439 §2.3), and Poly1305 AEAD (17-byte radix-256 schoolbook in `c92_u32`, constant-time tag verify). Verified vs OpenSSL & Python `cryptography` under ASan/UBSan + 32-bit signed-int UBSan.
- **`lab1992/tls92.h` + `tls92.c` (`TLS92.OBJ`, `14,654 B`)**: Genuine RFC 8446 TLS 1.3 client negotiating **`TLS_CHACHA20_POLY1305_SHA256` (`0x1303`)** with X25519 `key_share`, SNI, middlebox `session_id` + CCS, streaming fragmented handshake parser, constant-time Server `Finished` HMAC-SHA256 verification, Client `Finished`, RFC 8446 §7.1 app traffic keys, outbound >16 KB record splitting, `NewSessionTicket` skip, `KeyUpdate`, and `close_notify`/EOF handling. Shared 16,704 B record buffer lives in `_BSS` (zero EXE bloat, single active TLS connection).
- **`WEB92.EXE` (`107,456 B`)**: Native direct **HTTPS (TLS 1.3) + HTTP/1.1** Win16 browser with 192 KB paged far buffer (`6 × 32 KB` `GlobalAlloc`), chunked transfer decoder, up to 3 redirects (`301`/`302`/`303`/`307`/`308`), Back history, honest `Web92/1.0 (Windows 3.1 Future Edition)` User-Agent, UTF-8/entity → CP1252 decoding, and a custom GDI white document pane (TrueType Arial headings/bold/italic/blue underlined clickable links, Courier code, raised Win31 buttons using `aria-label`/`title`, sunken input boxes, solid 20-color static palette, padlock status bar showing exact `no-CA-verify` status).
  - Live verified in DOSBox-X Windows 3.1:
    - `https://www.google.com/` → `TLS 1.3 (0x1303)`, `HTTP 200`, `90,490 B`, title `"Google"`, 12 links
    - `https://www.microsoft.com/en-us/` → `TLS 1.3 (0x1303)`, `HTTP 200`, `196,608 B+trunc`, title `"Microsoft - AI, Cloud, Productivity, Computing, Gaming & Apps"`, 67 links
    - `https://chatgpt.com/` → `TLS 1.3 (0x1303)`, `HTTP 200`, `196,608 B+trunc`, title `"ChatGPT: Chat, Work, Create & Code with AI"`, 7 links
    - `https://example.com/` & `http://example.com/` → `HTTP 200`, `577 B`, title `"Example Domain"`
- **`GEMINI92.EXE` (`89,632 B`)**: Direct **Google Gemini REST API** Win16 client connecting straight to `https://generativelanguage.googleapis.com:443/v1beta/models/gemini-3.8-flash:generateContent` over native TLS 1.3 (`x-goog-api-key` header, zero proxy). Reads `GEMINI_API_KEY` from the Win16 DOS environment via `GetDOSEnvironment()` (injected via transient `0600` `tmp/GKEY.BAT` deleted before `win` starts) or a masked in-app `Set Key` dialog (`ES_PASSWORD`). Never logs or displays the raw key (shows `Key: SET (len=XX)` only), wipes the request header buffer after send, and parses `candidates[].text` or `error.status`+`error.message` JSON. Also keeps `Local C6 Store` (`10.0.2.2:8080/store`), `Ping`, `Copy`, and Notepad `ASK|`/`DREAM|`/`NOTE|` support.
- **`PING92.EXE`**: ICMP ping utility with `10.0.2.2`, `10.0.2.3`, `1.1.1.1` presets and hostname DNS resolution.
- **`STORE92.EXE` + `AUTOFIX.EXE` + `BUGGY.EXE` + `gemini_web.py`**: `gemini_web.py` remains strictly as the optional local host C 6.0 compile helper on `127.0.0.1:8080` (guest `10.0.2.2:8080`) for `STORE92.EXE` (`POST /store` compiling `windows/<NAME>.EXE`) and `AUTOFIX.EXE` (`TOOLHELP` `NF_RIP` + `POST /fix` patching and rebuilding).

### 4. Program Manager Groups (6 Neat Bottom-Row Groups)

| Group | Apps |
|---|---|
| **Main** *(open by default)* | File Mgr, Control (`FUTURECP.CPL` inside!), Print Mgr, Clipbrd, PIF Edit, Dr Watson, SysEdit, DOS Box |
| **Accessories** | Write, Paint, Notepad (`Ctrl+G` + `&Gemini`), Calc (live `HEX/DEC/OCT/BIN`), Clock, Calendar, Cardfile, CharMap, Terminal, Recorder, Packager |
| **Games** | Minesweeper (`F9` X-Ray toggle), Solitaire |
| **1992+ Lab** | `CUBE3D`, `PLASMA`, `SPYPRO`, `TIMETRVL`, `NEINSPEC`, `WASM16`, `ICONED`, `ASM16`, `CRTSHADE`, `PLAY92`, `GPFTEST`, `FONTDUAL` |
| **Gemini 1992+** | `GEMINI92`, `WEB92`, `PING92`, `STORE92`, `AUTOFIX`, `BUGGY`, NotepadAI, `TASKBAR` (Virtual Desktops `[1][2][3][4]`), `THEME92`, `TASKPRO`, `MSGSPY92`, `LOUPE92`, `PORTVIEW` |
| **Future 3D** | `DOOM92`, `VOXEL92`, `TRACE92`, `RAY92`, `SAND92`, `SCENE92`, `FRACT92`, `PHYS92`, `LIFELAB`, `SSFIRE.SCR`, `SSMATRIX.SCR`, `SSLIFE.SCR` |
| **Arcade & Dev** | `TETRIS92`, `SNAKE92`, `ASTRO92`, `PONG92`, `TRACK92` (4-ch OPL3 tracker), `MOD92` (`waveOut` synth), `SCOPE92` (20Hz phosphor scope), `FM92`, `CHIP8WIN`, `EMU6502`, `WINDEV92` (self-hosted C 6.0 IDE), `VBDESIGN` (VB1 Mini), `RESED92`, `HEXDIFF`, `SORT92` |

### 5. Classic 1992 Source Modifications
| Component | Change |
|---|---|
| `win31/core/shell/progman/PMCOMMAN.C` | Future Edition `ShellAbout` branding |
| `win31/apps/notepad/` (`NOTEPAD.C`, `NOTEPAD.H`, `NOTEPAD.RC`) | `&Gemini` menu + `Ctrl+G` Go-To-Line modal dialog (`EM_LINEINDEX`) |
| `win31/apps/calc/` (`SCIDRAW.C`, `SCIMAIN.C`, `SCIDISP.C`, `SCIMENU.C`) | Live recessed `HEX/DEC/OCT/BIN` readout strip + About credit |
| `win31/apps/games/winmine/` (`MAIN.C`, `STRINGS.INC`) | `F9` X-Ray mine toggle (`[X-RAY]` title tag) + credit line |
| `win31/apps/clock/CLOCK.C` | Live `[XXXXK free]` title readout |
| `lab1992/futurecp.c` → `windows/SYSTEM/FUTURECP.CPL` | Native Control Panel `.CPL` DLL applet (`CPlApplet`) showing mode, res, mem, tasks, `NE2000 / HTTP` status, and quick-launch buttons |

---

## Known Limits (Honest Notes)
- **No X.509 CA chain verification in v1**: `tls92.c` validates X25519 key exchange, ChaCha20-Poly1305 AEAD tags, and RFC 8446 Server `Finished` HMAC-SHA256, but full X.509 root CA certificate chain validation and `CertificateVerify` signature verification are **not yet bundled** in 16-bit v1. Both `WEB92.EXE` and `GEMINI92.EXE` explicitly display `no-CA-verify` in their status bars.
- **Win16 PRNG seeding**: On 16-bit Windows 3.1, `c92_rng_bytes()` mixes `GetTickCount()`, `inp(0x40)`, `GetCursorPos()`, far stack address, and `GetFreeSpace(0)` through a SHA-256 counter DRBG (adequate for a retro demo, not equivalent to hardware/OS CSPRNG entropy like `/dev/urandom`).
- **192 KB HTML cap & live server HTML in `WEB92.EXE`**: Responses larger than 192 KB are truncated cleanly (`+trunc` in the status bar). `WEB92.EXE` does not execute JavaScript or render images: live `https://www.microsoft.com/en-us/` returns `HTTP 200` (with a literal `"Trace Id is missing"` line at the top of its non-JS HTML), and live `https://chatgpt.com/` returns `HTTP 200` from Cloudflare (`"ChatGPT: Chat, Work, Create & Code with AI"` server-rendered shell).
- **`GEMINI92.EXE` dummy-key verification**: End-to-end headless tests verified live TLS 1.3 + `GetDOSEnvironment()` injection using a dummy 45-char key (receiving and parsing real `HTTP 400 / INVALID_ARGUMENT` JSON from `generativelanguage.googleapis.com:443`). Pass your own key at launch via `./START.SH` or the in-app `Set Key` dialog for live model completions.
- **`VTDAPI.386`**: Not shipped in the source tree, so `timer=timer.drv` is commented out in `windows/SYSTEM.INI` for popup-free `WIN /3` boot (`SNDBLST2.DRV` waveOut and direct OPL3 `0x388/0x389` audio remain active).
- **`S3FUT.DRV`**: Verified extensively at `800×600×256` in both Standard and Enhanced Mode; `640×480` / `1024×768` modes were not separately screenshot-tested. Uses software-blt `SRCCOPY`/pattern fills (fast inside DOSBox-X).
- **Apple Silicon Parallels**: Parallels forces `arm64`—use DOSBox-X for genuine x86 Win16/Win386 execution.

---

## Verification

```bash
./VERIFY.SH
```

Checks all compiled OS/app/lab/Wave-2 `.EXE`, `.SCR`, `.CPL`, `.DRV`, `.386`, and `.GRP` files, validates `gemini_web.py` syntax, asserts zero `[serial]`/`serial1`/`serial2` in run configs, and runs headless **Standard Mode (`S3FUT.DRV`)** and **386 Enhanced Mode (`WIN386.EXE` + `LABVXD.386` + `PORTMON.386`)** boot tests.

*This repository commits our authored build shims, modified 1992 source files, `lab1992/` suite, `gemini_web.py`, docs, and screenshots—keeping vendor/unedited binaries out of git history.*
