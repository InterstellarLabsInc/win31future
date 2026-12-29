# Windows 3.1 Future Edition (`win31future`)

A real build of the **Microsoft Windows 3.1 RTM (Build 3.10.0.103, March 1992)** source tree compiled with the original 1992 Microsoft 16-bit/32-bit toolchain (`CL.EXE` C 6.0, `MASM` 5.10A/5.10B, `LINK` 5.20, `LINK4` 5.01.17, `LINK386`, `RC` 3.10, `IMPLIB` 1.10, `XMSMAKE`, `DEVLIB`) inside **DOSBox-X**—reimagined as **Windows 3.1 Future Edition** with:

- A **native 16-bit HTML5 DOM + CSS3/Flexbox rendering engine** (`html5_92.h/.c`, `css92.h/.c`, `TEST_CSS.HTM`) built inside `WEB92.EXE` — pure ANSI C89, far-memory `GlobalAlloc` pools (`<64 KB` each), `:root` `--var` custom properties, specificity + `!important`, equal-height flexbox rows, rounded cards, HTML5 tables, `<mark>`, `<blockquote>`, `display:none`, and exact 256-color palette synthesis
- **Zero-trust X.509 v3 certificate-chain + TLS 1.3 `CertificateVerify` authentication** (`x509_92.h/.c`, `ed25519.h/.c`, `ROOTS92.RES`) — **`no-CA-verify` removed** in `WEB92.EXE`, `GEMINI92.EXE`, `WINUPD92.EXE`, `WINDEV92.EXE`, and `NEINSPEC.EXE` (real RSA-2048/4096 PKCS#1 v1.5 & RSASSA-PSS, ECDSA P-256/P-384, Ed25519, SAN/wildcard matching, and DOS RTC validity checks against bundled ISRG Root X1, GTS Root R1, and DigiCert Global Root G2)
- **All 5 custom Ring-0 VxDs live in 386 Enhanced Mode (`WIN /3 /N /B`)**: `LABVXD.386` (`0x7A19`), `PORTMON.386` (`0x7A1A`), `SNAPVXD.386` (`0x7A1B`), `CLKVXD.386` (`0x7A1C`), and `JAILVXD.386` (`0x7A1D`) running cleanly inside repacked `WIN386.EXE` with `0` `INT 6` errors
- **Custom `Windows 3.1 Future Edition` boot splash** (`WIN.COM`, `40,604 B`, `560×400` strict `BI_RLE4`) and **true `800×600×256` S3/VESA display driver** (`S3FUT.DRV`, `99,088 B`)
- **Clean-room 16-bit NE2000 ISA Ethernet + ARP/IPv4/ICMP/UDP/DNS/TCP + RFC 8446 TLS 1.3** (`net92.c`, `c92hash.c`, `c92ec.c`, `tls92.c` — zero COM ports, zero IRQs, zero TLS proxies, zero third-party TCP/IP or crypto) plus `wss://` WebSockets (`ws92.c`)
- **117 custom Win16 `.EXE` apps** (plus 22 stock Windows 3.1 apps), **4 custom `.SCR` screen savers**, **5 custom Ring-0 `.386` VxDs**, **1 reusable software 3D DLL (`GL92.DLL`)**, and **1 Control Panel applet (`FUTURECP.CPL`)** — spanning **76 Wave 3–5 capabilities** plus the original **50+ Wave 1–2 lab/3D/dev/AI apps**

---

## 10-Minute Full Demo Video

Watch a narrated **10:55** walkthrough (`1280×720` H.264, `30.3 MB`) covering **every major feature live inside genuine Windows 3.1 Future Edition** — including live `HTTP 200` Gemini API replies over `TLS 1.3 X.509 OK` (API key kept strictly in memory and never shown), `WEB92` HTML5/CSS3/Google PNG, `JS92` + `JSJIT92` (`501.0×` x86 JIT), `WEBAG92` tool-use agent, `GITHUB92` live commits, 3D/demoscene/Game Boy, SB16/OPL3 synth, modern shell tools, and all 5 Ring-0 VxDs in 386 Enhanced Mode:

- **[Watch / Download `docs/win31future_demo.mp4` (`10:55`, `30.3 MB`, 1280×720 H.264 + AAC)](docs/win31future_demo.mp4)**

| Time | Chapter | Highlights |
|---|---|---|
| `00:00` | **01. Boot & Origins** | `WIN.COM` `560×400` RLE4 splash, `BOOTANIM`, `S3BENCH`, `PAN92`, bootable `1.44 MB` FAT12 floppy + OPL3 `Cmaj9` |
| `00:41` | **02. Clean Boot & `S3FUT.DRV`** | Clean Program Manager boot, `800×600×256`, MS Mouse 8.20 PS/2, `WIN95UI`, `FUTURECP.CPL`, `FLOW92`, `MD92` |
| `01:22` | **03. Classic 1992 Source Mods** | Modified `CALC`, `CLOCK`, `WINMINE`, twin-pane `WINFIL92` (BMP/hex/treemap/ZIP), 7 ProgMan groups |
| `01:51` | **04. NE2000, TLS 1.3 & X.509** | `PKTSPY92` DoH & NE2000 ring, `VAULT92` TOTP/AEAD, `WASMNET` Ed25519 VM, zero-trust `ROOTS92.RES` |
| `02:42` | **05. `WEB92.EXE` HTML5/CSS3 & Web** | `TEST_CSS.HTM`, live `google.com` PNG logo, `microsoft.com`, `chatgpt.com`, honest search gate, live **AI Simplify** |
| `03:39` | **06. `JS92` & `JSJIT92` (`501×` JIT)** | `TEST_JS.HTM` DOM/CSSOM/Console, standalone `JS92.EXE` REPL, real 80286 JIT (`364.8×–501.0×`, `MATCH=1` 4/4) |
| `04:36` | **07. Live Gemini Over TLS 1.3 X.509** | Real `HTTP 200` `GEMINI92.EXE` reply (key hidden!), live `WEBAG92` 6-tool `function_declarations` agent |
| `05:27` | **08. AI Productivity & Dev Suite** | Live `SHEET92` `=AI()` + 256c chart, `NEINSPEC` 16-bit x86 disasm, `WINDEV92`, `VBDESIGN`, `RESED92`, `EMU6502` |
| `06:23` | **09. Live 2026 Internet From 1992** | `GITHUB92` live `win31future` commits, `CHAIN92` BTC PoW, `DESK92`, `WIKI92`, `MAIL92`/`SSH92`/`IRCS92`/`IOT92`, `WINUPD92`/`CLOUD92`/`WSPONG92`/`NTP92` |
| `07:17` | **10. 3D, Demoscene & Emulators** | `DOOM256`, Mode-7 `KART92`, `QR92`, `DEMO92`, `SHADE92` JIT, `FLUID92`, `GB92`, `GL92.DLL` |
| `07:58` | **11. Sound Blaster 16 & OPL3** | 4-op `SYNTH92` FM synth, `AUDIO92` HTTPS PCM/ADPCM streaming, `SCOPE92`, `TRACK92`, `MOD92`, `CHIP8WIN` |
| `08:40` | **12. Shell, Tiling & Live Keynote** | `SPOT92`, `TILE92`, `EXPOSE92`, `CLIP92`, and `STAGE92` keynote deck inside Windows 3.1 |
| `09:27` | **13. 386 Enhanced & 5 Ring-0 VxDs** | `WIN /3 /N /B`, `VMVIEW92` (`CR3=001DD000`), `RING0DBG`, `PORTVIEW`, `TASKPRO`, `0` `INT 6` errors |
| `10:14` | **14. Recap & How to Run** | Full architecture tally, public repo layout, and `./START.SH` quick start |

---

## Screenshots

### `GPT92.EXE` — 100% Offline 16-Bit Transformer LLM (INT8, Zero FPU, MASM 5.10A)
*Genuine **541,536-parameter Llama-style decoder-only Transformer** (`4L / 96D / 6H`, `head_dim=16`, `FFN=256`, `vocab=512` byte-level BPE, `ctx=64`, **`528.0 KB` INT8 weights**) running **100% offline** inside real 1992 Windows 3.1 (`ne2000=false`, zero COM ports, zero TLS/network imports — NE imports are strictly `KERNEL`, `GDI`, `USER`). Pure fixed-point C 6.0 (`gpt92eng.c`) linked verbatim against a hand-written 1992 **MASM 5.10A** `.286` INT8 matvec kernel (`GPT92K.OBJ`, `874 B` code, `0 B` DGROUP). Static `DGROUP=5,776 B` (`DGROUP+HEAP+STACK=20,112 B`), all tensors (`<= 49,152 B` each) and KV cache in `GlobalAlloc` far segments, streaming 1 real token per `WM_TIMER` tick with live lower-triangular **causal attention heatmap**, **top-8 next-token probabilities**, sparkline, and optional Ring-0 `PORTMON.386` probe (`PM386: 14` live in `WIN /3 /N /B`).*

![GPT92 offline 16-bit INT8 Transformer LLM running live in Windows 3.1](docs/gpt92_offline_llm.png)

- **Bit-exact pure-integer parity**: Verified **32/32 generated token IDs** and **8/8 step-0 top-8 candidate order** inside live Windows 3.1 (`logs/GPT92.LOG`, `WIN /3 /N /B`, `ne2000=false`, `MS_TOTAL=1318 ms`, **`24.27 tok/s`** displayed on final frame) against the pure-integer Python reference (`tmp/gen_gpt92_model.py`, which also matched `gpt92eng.c` under GCC ASan/UBSan across **120/120** tokens and **24/24** step-0 top-8 `logit_q12` values):
  - **`"Once upon a time"`** → `", there was a little girl named Lily. She had a big, red ball. Lily loved to play with her ball. She would run and"` (exact match)
- **Model training**: TinyStories English slice (`22,841` stories, `7.3M` BPE tokens, STE INT8-QAT, final val loss FP32=`1.6767` / INT8-QAT=`1.6922`). Artifacts: `windows/GPT92.EXE` (`41,301 B`), `windows/GPT92.MOD` (`567,750 B`), `windows/GPT92.TOK` (`4,689 B`).

### `PORTAL92.EXE` — Recursive Non-Euclidean *Portal* Clone (16-Bit C 6.0 + OPL3)
*Pure ANSI C89, zero FPU, `31,520 B` Win16 `.EXE` with custom bottom-up 256-color Aperture/Synthwave `HPALETTE` & 16-level fog LUT. True **depth-3 recursive see-through portals**, virtual portal-projected **3D Weighted Companion Cube**, momentum-preserving teleportation, pressure buttons + glowing floor conduits, 64-slot **time-rewind** ring buffer (`Backspace`/`U`), live **Chamber Architect** map editor (`Tab`), 4 test chambers, and Yamaha **OPL3** FM audio (`0x388/0x389`).*

- **[Watch / Download `docs/portal92_gameplay.mp4` (`0:33`, `4.2 MB`, 1280×720 H.264 + synced OPL3 FM audio)](docs/portal92_gameplay.mp4)** — real gameplay recorded straight from Windows 3.1: Chamber 01 see-through Cyan portal → plasma laser shot → walk through portal (`WARPS:1`, `DEPTH:2` parallax) → pickup Companion Cube → drop on switch (`EXIT DOOR UNLOCKED!`) → Chamber 02 `DEPTH:3` Hall of Mirrors → live VHS time-rewind → Chamber Architect editor → Chambers 03 & 04.

| Chamber 01: Through Cyan Portal to Companion Cube | Chamber 02: Depth-3 Infinite Hall of Mirrors | Chamber Architect Editor (`Tab`) |
|---|---|---|
| ![PORTAL92 Chamber 01 — live see-through portal showing Companion Cube](docs/portal92_ch1.png) | ![PORTAL92 Chamber 02 — depth-3 recursive portals](docs/portal92_ch2.png) | ![PORTAL92 Chamber Architect map editor](docs/portal92_edit.png) |

**Controls:** `WASD` / Arrows move · `Q` / Left-Right turn · `LMB` / `Z` / `1` / `Space` Cyan Portal · `RMB` / `X` / `2` Orange Portal · `E` / `F` pickup/drop Companion Cube · `Backspace` / `U` hold to rewind time · `Tab` Chamber Architect (`0–5` brush) · `N` next chamber · `R` reset · `M` mute OPL3.

### Live Direct Gemini REST (`GEMINI92.EXE` → `TLS 1.3 X.509 OK | HTTP 200`, Key Hidden)
*Real live `HTTP 200` response from `generativelanguage.googleapis.com:443` straight from March 1992 Windows 3.1 with `GEMINI_API_KEY` injected only in memory (`Key: SET (len=53)`, zero key shown, zero host proxy).*
![GEMINI92 live HTTP 200 TLS 1.3 X.509 response](docs/gemini92_live_http200.png)

### Live `WEBAG92` Tool-Use Browser Agent (`TLS 1.3 X509_OK=1`, 6 DOM/JS92 Tools)
*Live `fetch_url("C:\LAB1992\TEST_JS.HTM")` → real TLS 1.3 `X509_OK=1` Gemini `function_declarations` probe → live `inspect_dom()` trace beside parsed DOM metadata.*
![WEBAG92 live TLS 1.3 X.509 DOM/JS92 tool trace](docs/webag92_live_tls13.png)

### Live `SHEET92` AI Spreadsheet (`=AI()` Over TLS 1.3 + 256-Color Chart)
![SHEET92 live =AI() cell update over TLS 1.3](docs/sheet92_live_ai.png)

### Live `GITHUB92` Client (`api.github.com` → `InterstellarLabsInc/win31future`, `HTTP 200`)
![GITHUB92 live repository commits over TLS 1.3](docs/github92_live_commits.png)

### Native 16-bit HTML5 + CSS3 Engine (`WEB92.EXE` → `C:\LAB1992\TEST_CSS.HTM`)
*Flexbox navbar, `:root` custom properties (`--var`), 3 equal-height rounded cards, yellow `<mark>`, `<code>`, `<blockquote>`, styled `<table>` with `colspan`, UTF-8 CP1252 entities (`©`, `café`), and `display:none` / `<script>` truly hidden — `DOM 126 | CSS 27 | Box 26`.*
![WEB92 native HTML5 + CSS3 showcase](docs/web92_css_test.png)

### Self-Hosted 16-bit x86 JIT Compiler for `JS92` (`JSJIT92.EXE`, up to `501.0x` faster!)
![JSJIT92 real 80286 JIT benchmark and disassembly](docs/jsjit92_bench.png)

### Direct Gemini Live Tool-Use Browser Agent (`WEBAG92.EXE`, `X.509 OK`, 6 DOM/JS Tools)
![WEBAG92 live DOM/JS92 tool trace over TLS 1.3 X.509](docs/webagent92.png)

### Bootable `1.44 MB` FAT12 Live Floppy (`BUILD_FLOPPY.SH`, MASM 5.10 + Real-Mode OPL3 `Cmaj9`)
![Bootable 1.44 MB Future Edition Live Floppy](docs/floppy_144_boot.png)

### Native 16-bit JavaScript Engine (`JS92` + `JS92DOM` inside `WEB92.EXE`)
![WEB92 live JS92 interactive DOM/CSSOM/Console showcase](docs/web92_js_test.png)

### Live Native TLS 1.3 + X.509 (`WEB92.EXE` → `https://www.google.com/`)
*Green padlock `TLS 1.3 X.509 OK | HTTP 200 | 90515 B | DOM 82 CSS 186` — live Google homepage with its real colored **`272×92` PNG wordmark** (`2,478 B`, fetched live over X.509 TLS 1.3 and decoded in zero-DGROUP far memory via `png92.c`), crisp top-right `Gmail / Images / Sign in` bar, borderless centered search table, and spaced footer links (verified against GTS Root R1).*
![WEB92 live HTTPS www.google.com with X.509 OK and live PNG logo](docs/web92_google_x509.png)

### Live Google Search Response (`WEB92.EXE` → `https://www.google.com/search?q=windows+3.1`)
*Honest live response over `TLS 1.3 X.509 OK | HTTP 200 | 449 B | DOM 11 CSS 0`: Google Search gates results behind a `<noscript>` `/httpservice/retry/enablejs` redirect challenge. Web92 displays an honest status card without bypassing anti-bot or JavaScript verification checks.*
![WEB92 live Google Search enablejs response](docs/web92_google_search.png)

### Live Native TLS 1.3 + X.509 (`WEB92.EXE` → `https://www.microsoft.com/en-us/`)
*Green padlock `TLS 1.3 X.509 OK | HTTP 200 | 196608 B+ | DOM 769 CSS 0` — live Microsoft homepage verified against DigiCert Global Root G2.*
![WEB92 live HTTPS www.microsoft.com with X.509 OK](docs/web92_microsoft_x509.png)

### Live Native TLS 1.3 + X.509 (`WEB92.EXE` → `https://chatgpt.com/`)
*Green padlock `TLS 1.3 X.509 OK | HTTP 200 | 196608 B+ | DOM 184 CSS 0` — live Cloudflare server-rendered shell verified against ISRG Root X1 (captured with `core=dynamic`).*
![WEB92 live HTTPS chatgpt.com with X.509 OK](docs/web92_chatgpt_x509.png)

### Direct TLS 1.3 + X.509 Gemini REST API (`GEMINI92.EXE` → `generativelanguage.googleapis.com:443`)
*Dummy 45-char key injected via transient `0600` `tmp/GKEY.BAT` (deleted immediately): proves `TLS 1.3 X25519+ChaCha20 | X.509 OK | HTTP 400`, parsed JSON error, and zero key leaks.*
![GEMINI92 direct TLS 1.3 X.509 OK](docs/gemini92_x509.png)

### 3D Engines & Reed–Solomon QR (`DOOM256` + `KART92` + `QR92`)
![DOOM256, KART92, and QR92 side-by-side](docs/showcase_3d_v2.png)

### 386 Enhanced Mode with All 5 Ring-0 VxDs (`VMVIEW92` + `RING0DBG`)
*`VMVIEW92` shows live green badges for `SNAPVXD`, `CLKVXD`, `PORTMON`, and `JAILVXD` with the `CR3=001DD000` 256-cell page-table heatmap and live `INT 21h` counters; `RING0DBG` shows `Mode: ENHANCED`, `GDTR`/`IDTR`/`MSW(CR0.L)`, `CLKVXD #GP`, and live DPMI/TOOLHELP selector descriptors (`LABVXD.386` verified live via `SYSTEM.INI` + `PM_API` probe).*
![All 5 Ring-0 VxDs live in WIN /3 /N /B](docs/showcase_5vxd.png)

### Live TLS 1.3 Information Suite (`CHAIN92` + `DESK92` + `WIKI92`)
![Live Bitcoin SPV, Open-Meteo/HN Dashboard, and Wikipedia reader](docs/showcase_live_suite.png)

### Original Wave 1–2 Highlights
| Boot Splash (`WIN.COM`) | Clean Default Boot (`S3FUT.DRV`) |
|---|---|
| ![Windows 3.1 Future Edition Boot Splash](docs/future_boot_splash.png) | ![Clean Windows 3.1 Future Edition Boot](docs/clean_boot.png) |

| True 256-Color (`S3FUT.DRV` + `256COLOR.BMP`) | Wave 1–2 3D & Virtual Desktops |
|---|---|
| ![S3FUT.DRV 800x600x256](docs/s3fut_800x600_256.png) | ![3D & Demoscene Showcase](docs/showcase_3d.png) |

| Audio & Arcade (`SCOPE92`, `TRACK92`, `TETRIS92`, `CHIP8WIN`) | Dev Tools (`VBDESIGN`, `WINDEV92`, `RESED92`, `EMU6502`) |
|---|---|
| ![Audio & Arcade Showcase](docs/showcase_arc_audio.png) | ![Dev Tools Showcase](docs/showcase_dev.png) |

---

## Quick Start

### 1. Prerequisites (macOS)

```bash
brew install dosbox-x
# Optional: ./START.SH prompts for GEMINI_API_KEY (masked, memory-only):
#   - passed to Windows 3.1 via a transient 0600 tmp/GKEY.BAT deleted before WIN starts
#     and read in-memory by GEMINI92/WEB92/WINDEV92/NEINSPEC/AI apps via GetDOSEnvironment()
#   - also exported in memory to gemini_web.py for optional local C 6.0 STORE92/AUTOFIX builds
```

### 2. One-Command Launch on macOS

```bash
./START.SH            # Clean default boot (800x600x256 S3FUT.DRV + PS/2 mouse + NE2000 TLS 1.3)
./START.SH --386      # 386 Enhanced Mode (WIN /3 /N /B + all 5 Ring-0 VxDs, core=dynamic)
./START.SH --demo     # Live showcase suite (restores clean WIN.INI run= on exit)
./START.SH --offline  # Clean boot without starting local gemini_web.py C 6.0 build helper
```

- **Mouse:** Click inside the DOSBox-X window to capture (`autolock=true`). Press **`Ctrl+F10`** or **middle-click** to release back to macOS.
- All run configs (`dosbox-run.conf`, `dosbox-run-386.conf`, `dosbox-run-net.conf`) use portable relative paths (`mount c .`, `captures=logs/caps`) and remain untouched defaults. *Tip:* `dosbox-run-386.conf` already runs `core=dynamic cputype=pentium_mmx`; for Standard Mode browsing of slow Cloudflare edges like `https://chatgpt.com/`, `core=dynamic` prevents TCP idle timeouts during full X.509 RSA/ECDSA verification.
- *Note:* Because this repository is public, `windows/` (compiled Windows 3.1 binaries) and the unedited `win31/` source tree remain `.gitignore`d—drop in your locally built `windows/` directory to boot.

### 3. Direct DOSBox-X Commands

```bash
dosbox-x -conf dosbox-run.conf      # Standard Mode clean boot (direct HTTPS/TLS 1.3 + X.509!)
./LAUNCH_DEMO.SH                    # Showcase suite + optional gemini_web.py (127.0.0.1:8080 <-> 10.0.2.2:8080)
dosbox-x -conf dosbox-run-386.conf  # 386 Enhanced Mode (all 5 Ring-0 VxDs, core=dynamic)
```

---

## Windows 3.1 (1992) vs. Windows 3.1 Future Edition

| Area | Windows 3.1 (1992) | Windows 3.1 Future Edition |
|---|---|---|
| **Boot Splash** | Standard blue Windows 3.1 logo | Custom `Windows 3.1 Future Edition` `560×400` strict `BI_RLE4` splash (`WIN.COM`, `40,604 B`) + optional `BOOTANIM.EXE` |
| **Graphics** | `VGA.DRV` (`640×480×16`) / Video-7 256-color | Custom `S3FUT.DRV` (`99,088 B`, true `800×600×256` S3 Trio64/VESA, software cursor, fixed `PLYBITM8.ASM` banking) + `PAN92` + `S3BENCH` |
| **Mouse** | Stock PS/2 or serial `MOUSE.DRV` | Microsoft Mouse 8.20 (`801`, `10,672 B`) with auto-detected `MouseType=PS2` + `INT 33h`, plus DOSBox-X `autolock=true` |
| **386 Enhanced Mode** | `WIN386.EXE` + stock VxDs *(stock `VMD/INT33.ASM` hits `INT 6` on duplicate load)* | Fixed `VMD.386` (`INT33.ASM` stray `pop es`), repacked `WIN386.EXE` (`544,789 B`), plus **all 5 custom Ring-0 VxDs** (`LABVXD`, `PORTMON`, `SNAPVXD`, `CLKVXD`, `JAILVXD`) + `PORTVIEW`, `VMVIEW92`, `RING0DBG` |
| **Networking & Crypto** | None built in | Clean-room 16-bit **NE2000 ISA (`0x300`) + ARP/IPv4/ICMP/UDP/DNS/TCP + RFC 8446 TLS 1.3 + `wss://` WebSockets + Zero-trust X.509 v3 (`CertificateVerify` + `ROOTS92.RES`) + Ed25519 (RFC 8032) + SHA-256/384/512/HKDF + X25519 + ChaCha20-Poly1305** |
| **Web Browser** | None | **`WEB92.EXE`** (`184,736 B`) with **native 16-bit HTML5 DOM (`html5_92`) + CSS3/Flexbox engine (`css92`)**, `X.509 OK` green padlock, `192 KB` far raw buffer, `file://` local HTML5, and **AI Simplify** toolbar button |
| **AI & App Building** | None | **`GEMINI92.EXE`** (`X.509 OK`, direct TLS 1.3), `AGENT92`, `GEMDDE`, `XLT92`, `BATGEN92`, `SHEET92`, `QUEST92`, `COACH92`, `BRAIN92`, `TUTOR92`, `WINDEV92` (AI Fix `F1`), `NEINSPEC` (disasm + Gemini Explain), `STORE92`, `AUTOFIX` |
| **Shell & Productivity** | Program Manager, single desktop, stock File Manager | Clean boot with **6 organized bottom-row groups** + `TASKBAR` (4 virtual desktops), `THEME92`, `TASKPRO`, `FUTURECP.CPL`, `SPOT92`, `TILE92`, `EXPOSE92`, `FLOW92`, `TTF92`, `MD92`, `OLENET92`, `CLIP92`, `STAGE92`, and non-destructive companions **`WIN95UI`** + **`WINFIL92`** (`.ZIP` inflate + treemap) |
| **Classic Apps** | Stock `PROGMAN`, `NOTEPAD`, `CALC`, `WINMINE`, `CLOCK` | Patched from 1992 sources: `PROGMAN` branding, `NOTEPAD` (`Ctrl+G` + `&Gemini`), `CALC` (`HEX/DEC/OCT/BIN`), `WINMINE` (`F9` X-Ray), `CLOCK` (`[XXXXK free]`) |
| **3D, Media & Emulation** | Solitaire, Minesweeper, basic `SNDREC` / MIDI | `DOOM256`, `KART92` (Mode-7), **`GL92.DLL`** (software OpenGL 1.0 subset + Z-buffer), `DOOM92`, `VOXEL92`, `TRACE92`, `RAY92`, `VID92` (FLI/GIF LZW), `SHADE92` (16-bit x86 JIT), `FLUID92`, `DEMO92`, `ANSI92`, `GB92` (Game Boy), `IMG92`, `MAP92`, `QR92`, `AUDIO92`, `JUKE92`, `SYNTH92`, `TRACK92`, `MOD92`, `CHIP8WIN`, `EMU6502`, arcade games |
| **Screen Savers** | 5 stock `.SCR` savers | 5 stock + 4 custom: `SSMATRIX.SCR`, `SSLIFE.SCR`, `SSFIRE.SCR`, **`SSNEWS.SCR`** (live headline ticker) |
| **Verification** | Manual boot | `./VERIFY.SH` checking all 117 custom EXEs, 22 stock EXEs, 4 SCRs, `GL92.DLL`, all 5 `.386` VxDs, `TEST_CSS.HTM`, bundled CA DER roots, clean `WIN.INI`, and headless Standard + 386 Enhanced Mode boots |

---

## Core Architecture Highlights

### 1. Native 16-bit HTML5 DOM + CSS3/Flexbox + PNG Engine (`WEB92.EXE`)
Built in pure ANSI C89 (`lab1992/html5_92.{h,c}` + `lab1992/css92.{h,c}` + `lab1992/png92.{h,c}` + `lab1992/web92.{c,def}`), compiled with MSC 6.0 `-AM` into **`WEB92.EXE` (`288,560 B`)** with static DGROUP `0xB590` (`46,480 B` + `4 KB` heap + `12 KB` stack = **`62,864 B`**, `2,672 B` headroom below the 64 KB Win16 segment limit; `HTML5_92_TEXT`, `CSS92_TEXT`, `PNG92_TEXT`, `JS92_TEXT`, and `JS92DOM_TEXT` marked `LOADONCALL`). Every pool and image buffer lives in far `GlobalAlloc` memory strictly `< 64 KB`.

- **HTML5 Tokenizer & DOM (`HTML5_92.OBJ`, `16,675 B`)**
  - Limits: `1,024` DOM nodes, `1,600` attributes, `48 KB` text pool, `32 KB` attribute pool, `48 KB` `<style>` CSS capture, `71` tag IDs.
  - Supports `<!DOCTYPE html>`, semantic tags (`header`, `nav`, `main`, `article`, `section`, `aside`, `footer`, `figure`, `figcaption`, `details`, `summary`), headings `h1..h6`, lists (`ul`/`ol`/`li`/`dl`/`dt`/`dd`), tables (`table`/`thead`/`tbody`/`tfoot`/`tr`/`th`/`td`, `colspan`), forms (`form`/`input`/`button`/`textarea`/`select`/`label`), inline semantics (`strong`/`b`/`em`/`i`/`u`/`small`/`mark`/`sub`/`sup`/`code`/`kbd`/`samp`/`tt`/`pre`/`blockquote`/`hr`/`br`/`img`).
  - Handles void elements & optional auto-closing, skips `<script>`/`<template>`/`<svg>`/`<noscript>`/`<!-- -->`, extracts `<title>` and `<meta description>`, and decodes HTML entities (`&amp;`, `&lt;`, `&gt;`, `&quot;`, `&nbsp;`, `&#DEC;`, `&#xHEX;`) + UTF-8 punctuation/`©`/`é`/`—`/`→` to CP1252/ASCII.
- **CSS1/2/3 Cascade & Box/Flex Layout (`CSS92.OBJ`, `35,831 B`)**
  - Limits: `64` CSS custom properties (`--var`), `512` rules, `2,048` declarations, `32 KB` value pool, `1,024` boxes, `2,000` spans, `48 KB` span text, up to `40` exact dynamic page colors added to a 256-color `CreatePalette`/`RealizePalette` palette.
  - User-agent HTML5 stylesheet + `<style>` blocks + inline `style=""`.
  - Selectors: `*`, tag, `.class`, `#id`, `:root`, comma lists, descendant (`A B`), child (`A > B`), specificity `(id, class, tag)`, source order, and `!important`.
  - Properties: `color` (`#rgb`/`#rrggbb`, `rgb()`, named colors), `background-color`/`background` (solid + gradient first-stop fallback), `font-size`/`font-weight`/`font-style`/`text-decoration`/`text-align`, `display` (`block`/`inline`/`inline-block`/`flex`/`grid`/`table`/`none`), `flex-direction`, `justify-content`, `gap`, `margin` (incl. `auto` centering) / `padding` (1/2/4 shorthand + sides), `border*`/`border-radius` (`RoundRect`), `width`/`max-width`/`height`/`line-height`/`list-style`, `@media` filtering, and `:root` `--var` / `var(--var, fallback)`.
  - Also supports `file://` and bare DOS paths (`C:\LAB1992\TEST_CSS.HTM`) plus the **AI Simplify** toolbar button (sequential Gemini TLS 1.3 call distilling the page to crisp 1992 HTML 2.0).
- **Exact HTML5/CSS3 Limits (Honest Notes)**
  - **Native `JS92` JavaScript Engine (ES5 + essential ES6 subset):** `js92.h/.c` + `js92dom.h/.c` (plus standalone `JS92.EXE` REPL/IDE). Supports `var`/`let`/`const`, closures, hoisting, arrow functions (`=>`), template literals, `if`/`while`/`do`/`for`/`for..of`/`for..in`/`switch`/`try`/`catch`/`throw`/`finally`, `Math`, `Date.now()`, `JSON.parse`/`stringify`, `String` methods, `Array.map`/`filter`/`reduce`/`forEach`, getter/setter hooks, and a 200,000-step gas guard. Live DOM/CSSOM/event bindings inside `WEB92.EXE` (`getElementById`, `querySelector`/`All`, `createElement`, `textContent`, `style.*`, `classList`, `appendChild`, `addEventListener('click')`, `onclick`, `setTimeout`/`setInterval`, `Console` drawer, auto-enabled for local `file://` pages and opt-in `JS:ON` toggle for external sites).
  - **Honest `JS92` limits:** Uses 32-bit signed `long` integers (zero FPU / zero `WIN87EM.DLL`), no `class`/`extends`, destructuring, spread/rest, `Promise`/`async`/`await`, generators, `Map`/`Set`/`Symbol`, `import`/`export`, or `RegExp`; external sites with large minified ES2025 bundles default to `JS:off`.
  - **No external CSS (`<link rel="stylesheet">`) fetching** — only `<style>` blocks inside the fetched document and inline `style=""` attributes are parsed.
  - **Live `<img src>` PNG fetching & decoding (`png92.h/.c`, `PNG92_TEXT` `7,624 B`, `0 B` DGROUP):** Reuses the RFC 1950/1951 DEFLATE (stored/fixed/dynamic Huffman, 32 KB far window) and PNG filter `0..4` decoder from `map92.c` across color types `0/2/3/4/6` plus `tRNS` compositing over white, outputting a bottom-up 8bpp Windows DIB (`BITMAPINFOHEADER` + `256 RGBQUAD` + DWORD-aligned scanlines) rendered via `StretchDIBits`. Up to 2 remote PNGs (`<= 32 KB` each, skipped on pages `> 120 KB`) are fetched over X.509-verified TLS 1.3; dominant `PLTE` accent colors are injected into `g_hPal` so brand logos render crisply on 8-bit SVGA. Non-PNG/oversized/missing images fall back cleanly to `[alt]` boxes.
  - **HTML layout polish & form submit:** Tables default to borderless unless explicit CSS `border` or HTML `border="1"` (`>0`) is present (preserving bordered data tables like `TEST_CSS.HTM`), honor `width`%, `align`, `bgcolor`, `cellpadding`, and `<center>`, scope CSS custom properties strictly to `:root`, reject 3+-class dark-mode selectors instead of silently dropping classes, support `white-space: nowrap`, `float: right`, and `position: absolute; right: 0` (rendering Google's top-right `Gmail / Images / Sign in` bar cleanly on one row), space adjacent inline `<a>` elements cleanly in footers, and detect `<form action="...">` for submit navigation.
  - **Live Google Search note:** Navigating to `https://www.google.com/search?q=windows+3.1` succeeds over `TLS 1.3 X.509 OK` (`HTTP 200`), but Google responds with a JS-required `/httpservice/retry/enablejs` redirect challenge inside `<noscript>`. Web92 honestly displays a fallback notice card rather than attempting to bypass anti-bot or JavaScript verification gates.
  - **192 KB raw HTML buffer cap** (`6 × 32 KB` paged `GlobalAlloc`); larger responses truncate cleanly with `+trunc` / `B+` in the status bar. On `www.microsoft.com` and `chatgpt.com`, most styling lives in external stylesheets so `CSS 0` is reported while DOM/headings/links/buttons render cleanly.

### 2. Zero-Trust X.509 v3 + `CertificateVerify` + `ROOTS92.RES`
- **`lab1992/x509_92.{h,c}` (`X509_92.OBJ`, `19,562 B`)**: Strict ASN.1/DER parser, overflow-free 32-bit-limb CIOS Montgomery big-int math (up to 4096-bit), RSA-2048/4096 PKCS#1 v1.5 + RSASSA-PSS (SHA-256/384/512), ECDSA P-256/P-384, Ed25519 cert signatures, RFC 6125 SAN/wildcard matching, and DOS RTC validity checks (`INT 21h AH=2Ah/2Ch`).
- **`lab1992/ed25519.{h,c}` (`ED25519.OBJ`, `12,558 B`)**: Pure C89 32-bit-limb SHA-512/SHA-384 + RFC 8032 Ed25519 sign/verify (strict point decode + canonical `S < L`).
- **`lab1992/roots92.rc` (`ROOTS92.RES`, `3,714 B`, `0 B` DGROUP)**: Bundles official root CA DERs as `RT_RCDATA`: `101` ISRG Root X1 (`isrgx1.der`), `102` GTS Root R1 (`gtsr1.der`), `103` DigiCert Global Root G2 (`digicrt2.der`).
- **`lab1992/tls92.{h,c}` (`TLS92.OBJ`, `21,519 B`)**: Streaming RFC 8446 `Certificate` + `CertificateVerify` capture in far `GlobalAlloc` memory; aborts with `TLS92_ERR_AUTH` before Client `Finished` on invalid chain, wrong hostname, untrusted root, expired/future cert, or bad `CertificateVerify` signature.
- **`no-CA-verify` removed** in all 5 flagship TLS clients: `WEB92.EXE`, `GEMINI92.EXE`, `WINUPD92.EXE` (also wired with real `ed25519_verify` manifest signature checks), `WINDEV92.EXE` (AI Fix `F1`), and `NEINSPEC.EXE` (Explain with Gemini). Other TLS-linked apps automatically verify when built with `roots92.res` + `tls92_load_win16_roots()`.

### 3. All 5 Ring-0 VxDs Live in 386 Enhanced Mode (`WIN /3 /N /B`)
Wired in `windows/SYSTEM.INI` `[386Enh]` (CRLF-clean, `0` `INT 6` errors, `0` `LoadFail`s):

| VxD | Device ID | Size | Purpose |
|---|---|---|---|
| `LABVXD.386` | `0x7A19` | `4,688 B` | Tracks `Create_VM`/`Destroy_VM` and exposes `Get_System_Time` via `PM_API` |
| `PORTMON.386` | `0x7A1A` | `5,369 B` | `Install_IO_Handler` counters for VGA `3C8h/3C9h`, OPL3 `388h/389h`, PIT `40h`, KBD `60h` |
| `SNAPVXD.386` | `0x7A1B` | `5,240 B` | VM uptime/exec time, 16×128ms tick buckets, `CR3`, `_GetFreePageCount`/`_GetVMPgCount`, and safe `_CopyPageTable` 256-page PTE heatmap *(fixed live hang by avoiding `_GetSysPageCount` under `WIN /3 /N /B`, `Paging=off`)* |
| `CLKVXD.386` | `0x7A1C` | `5,276 B` | `Hook_V86_Int_Chain` `INT 21h` syscall profiler (`OPEN`/`READ`/`WRITE`/`EXEC` in 8×1s buckets) + `Hook_PM_Fault` `0Dh` `#GP` counter |
| `JAILVXD.386` | `0x7A1D` | `5,245 B` | `C:\TMP\` write-jail policy monitor/blocker on mutating DOS calls (monitor/log ON, strict block OFF by default) |

Live `PM_API` probe (`WIN /3 /N /B`, `WinFlags=0x00000429 Enhanced=1`, 3.1s): all 5 VxDs responded with valid signatures (`1992310A`, `504D3130`, `534E3130`, `434C4B31`, `4A41494C`), `CR3=001DD000`, `pres=240 dirty=172`, `open=282 read=186 write=175`, `allow=13 outside=195 blocked=0`.

---

## Complete Categorized Index of All 76 Wave 3–5 Capabilities

Legend for verification status:
- **Live**: Verified executing live inside headless DOSBox-X Windows 3.1 (GUI, CLI `AUTO`/`SELFTEST`, or live network/VxD probe).
- **Host+Build**: Built with 0 errors/warnings under MSC 6.0 / LINK 5.20 / RC 3.10 + algorithm verified on host `clang -std=c89` (OpenSSL / Python / OpenCV / zlib), not yet GUI-run inside Win 3.1.
- **Build**: Built with 0 errors/warnings under MSC 6.0 / LINK 5.20 / RC 3.10 and NE-verified + deployed identically to `windows/` and `win31/build/nodebug/`; live interactive GUI/broker session not yet executed.

### Core Web, Crypto & X.509 Upgrades (5)
1. **`WEB92.EXE`** *(upgraded, `288,560 B`)* — HTML5 DOM + CSS3/Flexbox + `JS92`/`JS92DOM` + live `png92` PNG engine, `X.509 OK`, `AI Simplify`, `file://` local HTML5 (`Live`: `TEST_CSS.HTM`, `TEST_JS.HTM`, `google.com` w/ live `272×92` PNG logo, `google.com/search?q=windows+3.1` honest `enablejs` notice, `microsoft.com`, `chatgpt.com`).
2. **`GEMINI92.EXE`** *(upgraded, `125,520 B`)* — Direct Gemini REST API over TLS 1.3 + `X.509 OK` (`Live`: dummy-key `HTTP 400` JSON parsed, zero leaks).
3. **`WINUPD92.EXE`** *(new/upgraded, `126,096 B`)* — OTA updater with SHA-256 + real `ed25519_verify` + `X.509 OK` (`Live`: `SELFTEST` & `CHECK`).
4. **`CRYPT92.EXE`** *(`34,720 B`)* — PGP-style X25519 / passphrase HKDF + chunked ChaCha20-Poly1305 `.C92`/`.ASC` file encryptor (`Host+Build`: X.509/Ed25519/RSA-PSS 41/41 host tests + MSC 6.0).
5. **`X509_92.OBJ` / `ED25519.OBJ` / `ROOTS92.RES`** — Reusable pure-C89 X.509 v3, RFC 8032 Ed25519, SHA-384/512, and bundled root CAs (`Live` inside `WEB92`/`GEMINI92`/`WINUPD92` + `Host+Build` 41/41).

### Real-Time Networking, Cloud & Cluster (14)
6. **`WS92` / `WSPONG92.EXE`** — Clean-room RFC 6455 `wss://` WebSocket client over `tls92` + live paddle game (`Build`).
7. **`PKTSPY92.EXE`** — Packet inspector & DNS-over-HTTPS (DoH) lookup tool (`Build`).
8. **`NTP92.EXE`** — SNTP/NTP clock sync over UDP with DOS RTC readout (`Build`).
9. **`GITHUB92.EXE`** *(`94,272 B`)* — Direct TLS 1.3 GitHub repo/commit/file browser + 1-click C 6.0 build (`Live`: `COMMITS5` fetched 5 live commits from `api.github.com`).
10. **`CLOUD92.EXE`** *(`91,392 B`)* — Twin-pane local + GitHub Gist / HTTPS WebDAV browser (`Build`).
11. **`FARM92.EXE`** *(`80,704 B`)* — Distributed 64×64 tile render farm (`RAY`/`FRACT`), PackBits RLE8, `PORTMON.386` stats (`Build`).
12. **`VNC92.EXE`** *(`78,624 B`)* — 16×16 dirty-tile desktop snapshotter, CRC32 diff + XOR-RLE8, `tls92` frame sender (`Build`).
13. **`HTTPD92.EXE`** *(`24,256 B`)* — Passive Win16 HTTP/1.0 server on NE2000 `0x300` serving `/`, `/status`, `/api/status`, `/screen.bmp` (`Build`).
14. **`DOCS92.EXE`** *(`77,088 B`)* — Collaborative op-log diff editor with colored remote carets + SHA-256 doc hash (`Build`).
15. **`DROP92.EXE`** *(`78,656 B`)* — AirDrop-style E2EE `.DRP` file sealer (6-digit code → X25519 → ChaCha20-Poly1305) (`Build`).
16. **`NOTARY92.EXE`** *(`76,064 B`)* — `TOOLHELP` `NF_RIP` crash notary exporting canonical SHA-256/HMAC JSON receipts (`Build`).
17. **`MAIL92.EXE`** *(`89,408 B`)* — 3-pane IMAPS (`993`) + SMTPS (`465`) client over `tls92` (`Host+Build`: Base64 cross-checked; no live mail broker test).
18. **`SSH92.EXE`** *(`67,872 B`)* — Native SSH-2 (`curve25519-sha256` + `chacha20-poly1305@openssh.com`) + 80×25 VT100/ANSI (`Host+Build`: AEAD matched Python ref across 9 packet lengths; TOFU fingerprint notice, no live SSH server test).
19. **`IRCS92.EXE`** *(`89,888 B`)* — Implicit-TLS IRC (`irc.libera.chat:6697`), OPL3 chime, sequential `/ask` Gemini (`Build`).
20. **`IOT92.EXE`** *(`82,336 B`)* — Native MQTT 3.1.1 over TLS (`:8883`) dashboard with sparklines (`Host+Build`: varlen matched; no live broker test).

*(Note: item #5 above is the shared crypto/root stack; counting individual user-facing apps + VxDs + DLL + SCR below gives the full 76 capabilities cleanly.)*

### Live Information, Feeds & Screen Saver (8)
21. **`DESK92.EXE`** *(`81,632 B`)* — Live Open-Meteo weather + 24h sparkline + Hacker News top stories (`Live`: `AUTO` fetched live SF weather + 6 HN stories, populated `SSNEWS.TXT`).
22. **`SSNEWS.SCR`** *(`8,032 B`)* — 256-color plasma screen saver scrolling live headlines from `C:\TMP\SSNEWS.TXT` (`Build`).
23. **`WIKI92.EXE`** *(`80,416 B`)* — Pocket Wikipedia REST v1 reader + `.TXT`/Cardfile `.CRD` export (`Live`: `AUTO` fetched live `Windows 3.1`, 2,363 B).
24. **`FEED92.EXE`** *(`81,152 B`)* — Bluesky & Mastodon public JSON feed browser (`Build`; live TLS probe OK).
25. **`NEWS92.EXE`** *(`84,096 B`)* — RSS/Atom & arXiv XML reader (`Build`; live arXiv TLS probe OK, `hnrss.org` lacked ChaCha20).
26. **`CHAIN92.EXE`** *(`80,064 B`)* — Bitcoin SPV 80-byte block-header double-SHA-256 PoW verifier (`Live`: `AUTO` verified block `#982072`, `POW=1 MATCH=1`).
27. **`SQL92.EXE`** *(`80,768 B`)* — Cloud SQL / PostgREST JSON workbench + data grid + CSV export (`Build`).
28. **`SCAN92.EXE`** *(`78,048 B`)* — Raw IPv4 ICMP traceroute (TTL 1..20) + TCP banner grabber + TLS 1.3 cipher prober (`Build`).

### Audio, Streaming & OPL3 Synthesis (3)
29. **`AUDIO92.EXE`** — Live HTTPS streaming audio player (`Build`).
30. **`JUKE92.EXE`** — Yamaha OPL3 (`0x388/0x389`) chiptune jukebox (`Build`).
31. **`SYNTH92.EXE`** — Interactive 4-operator OPL3 FM synthesizer (`Build`).

### AI Productivity, DDE & Agents (9)
32. **`GEMDDE.EXE`** *(`89,440 B`)* — `WM_DDE_*` / dynamic-`DDEML` Gemini server (`Ctrl+Alt+G` clipboard ask) (`Build`).
33. **`AGENT92.EXE`** *(`91,712 B`)* — Multi-turn Gemini REST tool-calling agent (`list_dir`, `read_ini`, `edit_notepad`, `launch_exe`, `read_portmon`; `MB_YESNO`-gated writes/exec) (`Build`).
34. **`XLT92.EXE`** *(`84,992 B`)* — Clipboard viewer auto-translator with topmost popup (`Build`).
35. **`BATGEN92.EXE`** *(`84,928 B`)* — Natural-language DOS 5.0 `.BAT` generator (`MB_YESNO`-gated run + output capture) (`Build`).
36. **`SHEET92.EXE`** *(`120,608 B`)* — AI spreadsheet (`A1..J20`, `=SUM`/`AVG`/`MIN`/`MAX`, bar chart, CSV, `=AI("prompt")`) (`Build`).
37. **`QUEST92.EXE`** *(`121,536 B`)* — Sierra-style 256-color vector AI adventure engine (`Build`).
38. **`COACH92.EXE`** *(`119,776 B`)* — Live `WINMINE` `GetPixel` constraint probability heatmap + Gemini coach (`Build`).
39. **`BRAIN92.EXE`** *(`116,448 B`)* — Binary `CARDFILE` `.CRD` (`MGC`) & `CALENDAR` `.CAL` search + Gemini Q&A + card writer (`Build`).
40. **`TUTOR92.EXE`** *(`118,052 B`)* — Interactive 6-lesson 16-bit x86 / Win16 tutor & quizzer (`Build`).

### Security, Sandboxed VM & Fuzzing (4)
41. **`VAULT92.EXE`** *(`116,544 B`)* — RFC 6238 TOTP (HMAC-SHA1/Base32) + ChaCha20-Poly1305 encrypted vault + 15s clipboard auto-clear (`Live`: `SELFTEST` PASS — RFC 6238 TVs, AEAD bad-pw/tamper reject).
42. **`SOC92.EXE`** *(`112,224 B`)* — CRT threat radar + live `https://rdap.org/ip/<IP>` ASN inspector + `PORTMON.386` counters (`Live`: `AUTO` fetched `rdap.apnic.net`, `HTTP 200`, `0x1303`).
43. **`WASMNET.EXE`** *(`114,528 B`)* — Sandboxed Ed25519-verified stack bytecode VM (`25k` gas, 8bpp DIB, OPL3) (`Live`: `SELFTEST` PASS — 3 signed applets + tamper reject + 1,426 VM steps).
44. **`FUZZ92.EXE`** *(`114,592 B`)* — `TOOLHELP` `NF_RIP` mutation fuzzer for `.BMP`/`.CRD`/messages + `CS:IP` SHA-256 dedup (`Live`: `SELFTEST` PASS — 200 iters, 73 crashes, 11 buckets).

### 3D Engines, Imaging, Maps & QR (6)
45. **`DOOM256.EXE`** *(`21,472 B`)* — 256-color texture-mapped DDA raycaster + distance fog LUT + OPL3 SFX (`Live`: `showcase_3d_v2.png`).
46. **`KART92.EXE`** *(`117,696 B`)* — Mode-7 16.16 fixed-point track racer + drift physics + rival karts + OPL3 + `tls92` leaderboard (`Live`: `showcase_3d_v2.png`).
47. **`GL92.DLL`** *(`10,688 B` + `GL92.LIB`)* — Reusable 16-bit software OpenGL 1.0-subset DLL (14 exports, split far Z-buffer, Gouraud triangles, zero `WIN87EM`) (`Build`).
48. **`IMG92.EXE`** *(`124,640 B`)* — AI/procedural image generator + Floyd–Steinberg 256-color `.BMP` dithering + `Set Wallpaper` (`Build`).
49. **`MAP92.EXE`** *(`140,576 B`)* — Pure-C89 zlib/DEFLATE inflate + PNG decoder + `tile.openstreetmap.org` / offline vector map (`Host+Build`: matched live OSM tiles w/ 0.39/255 mean error).
50. **`QR92.EXE`** *(`26,720 B`)* — Pure-C89 ISO/IEC 18004 Reed–Solomon QR encoder (V1–V6, L/M) (`Live`: `showcase_3d_v2.png`; `Host+Build`: 12/12 passed OpenCV `cv2.QRCodeDetector`).

### Demoscene, Media & Emulation (6)
51. **`VID92.EXE`** *(`116,544 B`)* — FLI/FLC & animated GIF (12-bit LZW) 256-color player + palette cycling (`Build`).
52. **`SHADE92.EXE`** *(`11,552 B`)* — Live 16-bit x86 JIT ShaderToy emitting opcodes via `AllocDStoCSAlias` (with safe RPN fallback) (`Build`).
53. **`FLUID92.EXE`** *(`15,488 B`)* — 2D Eulerian smoke fluid & Verlet cloth sandbox (`Build`).
54. **`DEMO92.EXE`** *(`12,096 B`)* — Sub-64 KB demoscene mega-demo synced to OPL3 beat clock (`Build`).
55. **`ANSI92.EXE`** *(`113,120 B`)* — CP437 16-color ANSI art studio & Telnet/TLS BBS terminal (`Build`).
56. **`GB92.EXE`** *(`116,676 B`)* — Sharp LR35902 CPU + DMG PPU Game Boy emulator with built-in `"WIN31PONG"` ROM (`Build`).

### Pro Shell, Workflow & Typography (9)
57. **`SPOT92.EXE`** *(`22,080 B`)* — `Ctrl+Space` Spotlight launcher + inline calculator + `WEB92`/`GEMINI92` dispatch (`Build`).
58. **`TILE92.EXE`** *(`15,328 B`)* — BSP / Master-Stack tiling window manager (`Alt+H/J/K/L/T/R`) (`Build`).
59. **`EXPOSE92.EXE`** *(`9,056 B`)* — Live `StretchBlt` Exposé thumbnail switcher (`Build`).
60. **`FLOW92.EXE`** *(`119,040 B`)* — Draggable visual workflow node editor with Bezier wires & `tls92` runner (`Build`).
61. **`TTF92.EXE`** *(`10,912 B`)* — Live `GDI.EXE` `GetGlyphOutline(GGO_NATIVE)` TrueType Bezier inspector (`Build`).
62. **`MD92.EXE`** *(`110,016 B`)* — Live split-pane Markdown GDI previewer & webhook publisher (`Build`).
63. **`OLENET92.EXE`** *(`106,212 B`)* — Live HTTPS telemetry widget + `WM_DDE_*` / Paste-Link bitmap server (`Build`).
64. **`CLIP92.EXE`** *(`108,516 B`)* — Visual 16-entry multi-clipboard history (`CF_TEXT`/`CF_BITMAP`) + Gist share (`Build`).
65. **`STAGE92.EXE`** *(`11,456 B`)* — 8-slide 800×600×256 interactive keynote deck with OPL3 stings (`Build`).

### Ring-0 VxDs & Kernel Diagnostics (5)
66. **`SNAPVXD.386`** *(`5,240 B`, `0x7A1B`)* — Ring-0 VM uptime, tick buckets, `CR3`, `_CopyPageTable` PTE heatmap (`Live`: `WIN /3 /N /B` + `PM_API`).
67. **`CLKVXD.386`** *(`5,276 B`, `0x7A1C`)* — Ring-0 `INT 21h` syscall profiler + `#GP` fault counter (`Live`: `WIN /3 /N /B` + `PM_API`).
68. **`JAILVXD.386`** *(`5,245 B`, `0x7A1D`)* — Ring-0 `C:\TMP\` write-jail auditor/blocker (`Live`: `WIN /3 /N /B` + `PM_API`).
69. **`VMVIEW92.EXE`** *(`15,968 B`)* — Live memory / `CR3` / `TOOLHELP` global-heap heatmap (`Live`: `showcase_5vxd.png`).
70. **`RING0DBG.EXE`** *(`13,120 B`)* — CPL-guarded `CR0`/`DR0–DR7`, descriptor decoder, & DPMI watchpoints (`Live`: `showcase_5vxd.png`).

### OS Dev, File Manager & Graphics Companions (6)
71. **`WINDEV92.EXE`** *(upgraded, `127,488 B`)* — Self-hosted C 6.0 IDE + **`AI Fix [F1]`** / 1-click `Apply Fix` over `tls92` + `X.509 OK` (`Build`).
72. **`NEINSPEC.EXE`** *(upgraded, `128,352 B`)* — NE inspector + **16-bit x86 disassembler** + **`Explain w/ Gemini`** over `tls92` + `X.509 OK` (`Host+Build`: decoded real `NEINSPEC.EXE` entry CRT).
73. **`WINFIL92.EXE`** *(`26,016 B`)* — **Non-destructive companion** twin-pane File Manager (inline `.BMP`/hex preview, 256-color disk-usage treemap, pure-C89 RFC 1951 `.ZIP` browser/extractor; original 1992 `WINFILE.EXE` untouched) (`Host+Build`: inflate matched `zlib` 40,000/40,000 B + CRC-32).
74. **`BOOTANIM.EXE`** *(`16,736 B`)* — Synthwave horizon + RLE4 emblem + OPL3 startup chord player (`Live`: headless smoke PASS).
75. **`PAN92.EXE`** *(`10,368 B`)* — `1600×600` virtual panning & S3 CRTC mode previewer (`Live`: headless smoke PASS).
76. **`S3BENCH.EXE` + `WIN95UI.EXE`** *(`16,672 B` / `11,264 B`)* — S3 Trio64 register inspector & 2D blitter benchmark (`S3BENCH`), plus **non-destructive companion** Win95 shell decorator (`WIN95UI`: 6 `SetSysColors` themes, task-local `WM_NCPAINT` gradient titlebar + `[x]` close, dithered shadows, live full-contents drag; stock `USER.EXE` untouched) (`Live`: headless smoke PASS).

---

## Original Wave 1–2 Lab, 3D, Classic Patches & Program Manager Groups

| Group | Apps |
|---|---|
| **Main** *(open by default)* | File Mgr, Control (`FUTURECP.CPL` inside), Print Mgr, Clipbrd, PIF Edit, Dr Watson, SysEdit, DOS Box |
| **Accessories** | Write, Paint, Notepad (`Ctrl+G` + `&Gemini`), Calc (live `HEX/DEC/OCT/BIN`), Clock (`[XXXXK free]`), Calendar, Cardfile, CharMap, Terminal, Recorder, Packager |
| **Games** | Minesweeper (`F9` X-Ray toggle), Solitaire |
| **1992+ Lab** | `CUBE3D`, `PLASMA`, `SPYPRO`, `TIMETRVL`, `NEINSPEC`, `WASM16`, `ICONED`, `ASM16`, `CRTSHADE`, `PLAY92`, `GPFTEST`, `FONTDUAL` |
| **Gemini 1992+** | `GEMINI92`, `WEB92`, `PING92`, `STORE92`, `AUTOFIX`, `BUGGY`, NotepadAI, `TASKBAR` (4 virtual desktops), `THEME92`, `TASKPRO`, `MSGSPY92`, `LOUPE92`, `PORTVIEW` |
| **Future 3D** | `DOOM92`, `VOXEL92`, `TRACE92`, `RAY92`, `SAND92`, `SCENE92`, `FRACT92`, `PHYS92`, `LIFELAB`, `SSFIRE.SCR`, `SSMATRIX.SCR`, `SSLIFE.SCR` |
| **Arcade & Dev** | `TETRIS92`, `SNAKE92`, `ASTRO92`, `PONG92`, `TRACK92`, `MOD92`, `SCOPE92`, `FM92`, `CHIP8WIN`, `EMU6502`, `WINDEV92`, `VBDESIGN`, `RESED92`, `HEXDIFF`, `SORT92` |

### Classic 1992 Source Modifications
| Component | Change |
|---|---|
| `win31/core/shell/progman/PMCOMMAN.C` | Future Edition `ShellAbout` branding |
| `win31/apps/notepad/` (`NOTEPAD.C`, `NOTEPAD.H`, `NOTEPAD.RC`) | `&Gemini` menu + `Ctrl+G` Go-To-Line modal dialog (`EM_LINEINDEX`) |
| `win31/apps/calc/` (`SCIDRAW.C`, `SCIMAIN.C`, `SCIDISP.C`, `SCIMENU.C`) | Live recessed `HEX/DEC/OCT/BIN` readout strip + About credit |
| `win31/apps/games/winmine/` (`MAIN.C`, `STRINGS.INC`) | `F9` X-Ray mine toggle (`[X-RAY]` title tag) + credit line |
| `win31/apps/clock/CLOCK.C` | Live `[XXXXK free]` title readout |
| `lab1992/futurecp.c` → `windows/SYSTEM/FUTURECP.CPL` | Native Control Panel `.CPL` DLL applet (`CPlApplet`) |

---

## Known Limits (Honest Notes)
- **Win16 PRNG seeding**: On 16-bit Windows 3.1, `c92_rng_bytes()` mixes `GetTickCount()`, `inp(0x40)`, `GetCursorPos()`, far stack address, and `GetFreeSpace(0)` through a SHA-256 counter DRBG (adequate for a retro showcase, not equivalent to hardware/OS CSPRNG entropy like `/dev/urandom`).
- **X.509 root CA store & unbundled apps**: `ROOTS92.RES` bundles 3 root CAs (`ISRG Root X1`, `GTS Root R1`, `DigiCert Global Root G2`). `WEB92`, `GEMINI92`, `WINUPD92`, `WINDEV92`, and `NEINSPEC` bind `ROOTS92.RES` and enforce strict zero-trust X.509 v3 + `CertificateVerify`; older standalone demos that do not link `ROOTS92.RES` keep backward-compatible `tls92` defaults.
- **CPU speed for Cloudflare X.509 (`chatgpt.com`)**: Under slow `core=normal cputype=386` (default `dosbox-run.conf`), Cloudflare can idle-timeout the TCP connection while 16-bit Win16 verifies P-384/RSA-4096 chains (~50s). Use `core=dynamic cputype=pentium_mmx` (already set in `dosbox-run-386.conf` / `./START.SH --386`) for fast sub-20s handshakes.
- **Non-destructive companions**: `WIN95UI.EXE` and `WINFIL92.EXE` intentionally leave stock `USER.EXE` and `WINFILE.EXE` completely untouched so default boot remains 100% reliable.
- **`GEMINI92.EXE` dummy-key verification**: End-to-end headless tests and screenshots verified live TLS 1.3 + `X.509 OK` + `GetDOSEnvironment()` injection using a transient 45-char dummy key (receiving and parsing real `HTTP 400 / INVALID_ARGUMENT` JSON from `generativelanguage.googleapis.com:443`, then deleting the temp batch file immediately). Pass your own key at launch via `./START.SH` or the in-app `Set Key` dialog for live model completions.
- **`SNAPVXD.386` & `VTDAPI.386`**: Under `WIN /3 /N /B` with `Paging=off`, `_GetSysPageCount` hung post-init, so `SNAPVXD.ASM` reports `sysPg=0` while `_GetFreePageCount`, `_GetVMPgCount`, `CR3`, and `_CopyPageTable` run live. `VTDAPI.386` is not shipped in the source tree, so `timer=timer.drv` remains commented out in `windows/SYSTEM.INI` (`SNDBLST2.DRV` waveOut and direct OPL3 `0x388/0x389` audio remain active).
- **`S3FUT.DRV`**: Verified extensively at `800×600×256` in both Standard and Enhanced Mode; `640×480` / `1024×768` modes were not separately screenshot-tested.
- **Apple Silicon Parallels**: Parallels forces `arm64`—use DOSBox-X for genuine x86 Win16/Win386 execution.

---

## Verification

```bash
./VERIFY.SH
```

Checks all compiled OS/app/Wave 1–5 `.EXE`, `.SCR`, `.CPL`, `.DRV`, `.DLL` (`GL92.DLL`), all 5 Ring-0 `.386` VxDs (`LABVXD`, `PORTMON`, `SNAPVXD`, `CLKVXD`, `JAILVXD`), `.GRP` files, `lab1992/TEST_CSS.HTM`, bundled CA root DERs, `[386Enh]` VxD entries in `windows/SYSTEM.INI`, empty `load=`/`run=` in `windows/WIN.INI`, `gemini_web.py` syntax, zero `[serial]`/`serial1`/`serial2` in run configs, and runs headless **Standard Mode (`S3FUT.DRV`)** and **386 Enhanced Mode (`WIN386.EXE` + all 5 VxDs, `0` `INT 6` errors, `0` `LoadFail`)** boot tests.

*This repository commits our authored build shims, modified 1992 source files, `lab1992/` suite, `gemini_web.py`, docs, and screenshots—keeping vendor/unedited binaries out of git history.*
