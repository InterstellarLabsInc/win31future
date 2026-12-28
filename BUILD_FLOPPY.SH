#!/usr/bin/env bash
# =============================================================================
# BUILD_FLOPPY.SH - Build Bootable 1.44 MB "Future Edition Live" FAT12 Floppy
# =============================================================================
# Pure portable macOS builder (no sudo, no hdiutil):
#   1. Assembles lab1992/boot144.asm and lab1992/stage2_144.asm with genuine
#      1992 MASM5.EXE + LINK.EXE + EXE2BIN.EXE inside headless DOSBox-X
#      (private TMP=C:\TMP\FLP & TEMP=C:\TMP\FLP).
#   2. Formats a genuine 1,474,560-byte standard FAT12 floppy image at
#      tmp/win31future_144.img using pure Python 3 stdlib.
#   3. Packs ONLY clean-room authored Future Edition files from lab1992/
#      (zero Microsoft OS binaries!) plus STAGE2.BIN and MANIFEST.TXT
#      (with real sizes + SHA-256 digests).
#   4. Runs full FAT12 round-trip verification (BPB, FAT1==FAT2, cluster chains,
#      SHA-256 byte-for-byte check, plus mdir if mtools is installed).
# =============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
TMP_DIR="$ROOT/tmp"
FLP_TMP="$TMP_DIR/flp"
OUT_IMG="$TMP_DIR/win31future_144.img"

mkdir -p "$FLP_TMP"
cp "$ROOT/lab1992/stage2_144.asm" "$FLP_TMP/STAGE2.ASM"

echo "=== [1/4] Assembling boot144.asm & stage2_144.asm via MASM 5.10 ==="

cat > "$FLP_TMP/B_FLP.BAT" << 'EOF'
@echo off
c:
cd \lab1992
if exist boot144.obj del boot144.obj
if exist boot144.exe del boot144.exe
if exist boot144.bin del boot144.bin
if exist stage2.obj del stage2.obj
if exist stage2.exe del stage2.exe
if exist stage2.bin del stage2.bin

echo --- MASM5 boot144.asm --- > c:\tmp\flp\build.log
masm5 -w2 -Mx -t boot144.asm,c:\tmp\flp\boot144.obj; < nul >> c:\tmp\flp\build.log
if errorlevel 1 goto fail
link c:\tmp\flp\boot144.obj,c:\tmp\flp\boot144.exe,c:\tmp\flp\boot144.map,,; < nul >> c:\tmp\flp\build.log
if errorlevel 1 goto fail
exe2bin c:\tmp\flp\boot144.exe c:\tmp\flp\boot144.bin < nul >> c:\tmp\flp\build.log
if errorlevel 1 goto fail

echo --- MASM5 stage2_144.asm --- >> c:\tmp\flp\build.log
masm5 -w2 -Mx -t c:\tmp\flp\stage2.asm,c:\tmp\flp\stage2.obj; < nul >> c:\tmp\flp\build.log
if errorlevel 1 goto fail
link c:\tmp\flp\stage2.obj,c:\tmp\flp\stage2.exe,c:\tmp\flp\stage2.map,,; < nul >> c:\tmp\flp\build.log
if errorlevel 1 goto fail
exe2bin c:\tmp\flp\stage2.exe c:\tmp\flp\stage2.bin < nul >> c:\tmp\flp\build.log
if errorlevel 1 goto fail

echo BUILD_OK >> c:\tmp\flp\build.log
goto end
:fail
echo BUILD_FAILED >> c:\tmp\flp\build.log
:end
EOF

cat > "$FLP_TMP/bflp.conf" << EOF
[sdl]
output=surface
autolock=false

[dosbox]
machine=svga_s3
memsize=16

[cpu]
core=normal
cputype=386
cycles=max

[dos]
xms=true
ems=false
umb=false
ver=5.0
lfn=false
files=120

[autoexec]
mount c "$ROOT"
c:
set PATH=C:\\WIN31\\DEV\\TOOLS;C:\\
set TMP=C:\\TMP\\FLP
set TEMP=C:\\TMP\\FLP
call C:\\TMP\\FLP\\B_FLP.BAT
exit
EOF

rm -f "$FLP_TMP/boot144.bin" "$FLP_TMP/stage2.bin" "$FLP_TMP/build.log"
SDL_VIDEODRIVER=dummy dosbox-x -conf "$FLP_TMP/bflp.conf" -silent >/dev/null 2>&1 || true

if [ -f "$FLP_TMP/build.log" ]; then
    cat "$FLP_TMP/build.log"
fi

if [ ! -f "$FLP_TMP/boot144.bin" ] || [ ! -f "$FLP_TMP/stage2.bin" ]; then
    echo "ERROR: MASM 5.10 build failed (missing boot144.bin or stage2.bin)." >&2
    exit 1
fi

echo "=== [2/4] Validating boot sector & Stage 2 binaries ==="
BOOT_SZ=$(wc -c < "$FLP_TMP/boot144.bin" | tr -d ' ')
STAGE2_SZ=$(wc -c < "$FLP_TMP/stage2.bin" | tr -d ' ')
echo "  boot144.bin : $BOOT_SZ bytes"
echo "  stage2.bin  : $STAGE2_SZ bytes"
if [ "$BOOT_SZ" -ne 512 ]; then
    echo "ERROR: boot144.bin must be exactly 512 bytes, got $BOOT_SZ!" >&2
    exit 1
fi

echo "=== [3/4] Formatting 1.44 MB FAT12 image & packing authored suite ==="
python3 - "$ROOT" "$FLP_TMP/boot144.bin" "$FLP_TMP/stage2.bin" "$OUT_IMG" << 'PYEOF'
import hashlib
import os
import struct
import sys

root, boot_path, stage2_path, out_path = sys.argv[1:5]
lab_dir = os.path.join(root, "lab1992")

# Standard 1.44 MB FAT12 geometry
BPS = 512
SPC = 1
RESERVED = 1
NUM_FATS = 2
ROOT_ENTRIES = 224
TOTAL_SECS = 2880
MEDIA = 0xF0
SPF = 9
SPT = 18
HEADS = 2

ROOT_SECS = (ROOT_ENTRIES * 32) // BPS       # 14
DATA_START_SEC = RESERVED + NUM_FATS * SPF + ROOT_SECS  # 33
TOTAL_CLUSTERS = (TOTAL_SECS - DATA_START_SEC) // SPC   # 2847 (clusters 2..2848)
IMAGE_SIZE = TOTAL_SECS * BPS                # 1,474,560

assert IMAGE_SIZE == 1_474_560

def read_file(path):
    with open(path, "rb") as f:
        return f.read()

boot_bin = read_file(boot_path)
assert len(boot_bin) == 512, f"boot sector length {len(boot_bin)} != 512"
assert boot_bin[510:512] == b"\x55\xAA", "boot sector missing 0x55AA signature"

stage2_bin = read_file(stage2_path)
assert 0 < len(stage2_bin) < 60000, f"unexpected stage2 size {len(stage2_bin)}"

# Curated clean-room Future Edition suite (ZERO Microsoft OS binaries!)
# Listed first so the 16 displayed slots on Stage 2 show flagship titles!
priority_files = [
    "JS92.EXE",
    "DOOM256.EXE",
    "DEMO92.EXE",
    "SYNTH92.EXE",
    "CRYPT92.EXE",
    "QR92.EXE",
    "BOOTANIM.EXE",
    "WINFIL92.EXE",
    "GL92.DLL",
    "S3BENCH.EXE",
    "STAGE92.EXE",
    "WIN95UI.EXE",
    "PAN92.EXE",
    "RING0DBG.EXE",
    "VMVIEW92.EXE",
    "SSNEWS.SCR",
    "TEST_CSS.HTM",
    "TEST_JS.HTM",
]

extra_files = [
    "WEB92.EXE",
    "MAP92.EXE",
    "RAY92.EXE",
    "VOXEL92.EXE",
    "CUBE3D.EXE",
    "DOOM92.EXE",
    "SSH92.EXE",
    "HTTPD92.EXE",
    "PING92.EXE",
    "NTP92.EXE",
    "CHIP8WIN.EXE",
    "EMU6502.EXE",
    "ASTRO92.EXE",
    "ASM16.EXE",
    "WASM16.EXE",
    "TASKBAR.EXE",
    "FUTURECP.CPL",
    "THEME92.EXE",
    "MOD92.EXE",
    "TRACK92.EXE",
    "PLASMA.EXE",
    "FRACT92.EXE",
    "SHADE92.EXE",
    "CRTSHADE.EXE",
    "TETRIS92.EXE",
    "SNAKE92.EXE",
    "PONG92.EXE",
    "LIFELAB.EXE",
    "FLUID92.EXE",
    "SAND92.EXE",
    "PHYS92.EXE",
    "SCOPE92.EXE",
    "HEXDIFF.EXE",
    "PORTVIEW.EXE",
    "TIMETRVL.EXE",
    "SSMATRIX.EXE",
    "SSLIFE.EXE",
    "SSFIRE.EXE",
    "SPYPRO.EXE",
    "RESED92.EXE",
    "ICONED.EXE",
    "LOUPE92.EXE",
    "DREAM.EXE",
    "PLAY92.EXE",
    "AUTOFIX.EXE",
    "STORE92.EXE",
    "TRACE92.EXE",
    "SCENE92.EXE",
    "SPOT92.EXE",
    "TILE92.EXE",
]

def clus_needed(n):
    return max(1, (n + BPS - 1) // BPS) if n > 0 else 0

# Collect files starting with STAGE2.BIN
packed = [("STAGE2.BIN", stage2_bin)]
used_clusters = clus_needed(len(stage2_bin))

# Reserve up to 16 clusters (8 KB) for MANIFEST.TXT (computed precisely after selection)
MANIFEST_RESERVE = 16
for name in priority_files + extra_files:
    path = os.path.join(lab_dir, name)
    if not os.path.isfile(path):
        continue
    data = read_file(path)
    need = clus_needed(len(data))
    if used_clusters + need <= TOTAL_CLUSTERS - MANIFEST_RESERVE:
        packed.append((name, data))
        used_clusters += need

# Check all 18 priority files are included
packed_names = {n for n, _ in packed}
missing_prio = [n for n in priority_files if n not in packed_names]
if missing_prio:
    raise RuntimeError(f"Priority files did not fit: {missing_prio}")

# Build MANIFEST.TXT with exact sizes & SHA-256 digests
# Place MANIFEST.TXT right after STAGE2.BIN (entry index 2 after volume label & STAGE2)
lines = [
    "WINDOWS 3.1 FUTURE EDITION - 1.44 MB LIVE FLOPPY MANIFEST",
    "==========================================================",
    "Image     : 1,474,560 bytes (2880 sectors x 512 B, FAT12)",
    "Volume    : WIN31FUTURE  (Serial 1992-0406)",
    "License   : Clean-room authored suite ONLY (zero MS OS binaries)",
    "Boot      : MASM 5.10 real-mode MBR + OPL3 Cmaj9 chord + Stage 2",
    "",
    "FILE           BYTES  SHA-256 (first 32 hex)",
    "----------------------------------------------------------",
]
# Preliminary self-entry so manifest covers all payload files accurately
for name, data in packed:
    sha = hashlib.sha256(data).hexdigest()
    lines.append(f"{name:<12s} {len(data):>7d}  {sha[:32]}")

total_payload_bytes = sum(len(d) for _, d in packed)
lines += [
    "----------------------------------------------------------",
    f"Payload files : {len(packed)} (+ MANIFEST.TXT)",
    f"Payload bytes : {total_payload_bytes:,} B",
    f"Data capacity : {TOTAL_CLUSTERS * BPS:,} B ({TOTAL_CLUSTERS} clusters)",
    "",
    "Full SHA-256 digests (top priority suite):",
]
for name, data in packed:
    if name in ("STAGE2.BIN",) or name in priority_files:
        lines.append(f"  {name:<12s} {hashlib.sha256(data).hexdigest()}")

manifest_bytes = ("\r\n".join(lines) + "\r\n").encode("ascii")
man_clus = clus_needed(len(manifest_bytes))
assert used_clusters + man_clus <= TOTAL_CLUSTERS, (
    f"MANIFEST.TXT ({man_clus} clus) exceeds remaining space ({TOTAL_CLUSTERS - used_clusters} clus)"
)

# Final order: STAGE2.BIN first, then priority files, then extras, then MANIFEST.TXT
all_files = packed + [("MANIFEST.TXT", manifest_bytes)]
assert len(all_files) + 1 <= ROOT_ENTRIES, "Root directory overflow"

# Helper: 8.3 uppercase FAT name
def to_fat83(name):
    if "." in name:
        base, ext = name.rsplit(".", 1)
    else:
        base, ext = name, ""
    base = base.upper()[:8]
    ext = ext.upper()[:3]
    return base.ljust(8, " ").encode("ascii") + ext.ljust(3, " ").encode("ascii")

# Fixed DOS timestamp: 1992-04-06 03:10:00 (Windows 3.1 launch tribute)
DOS_TIME = (3 << 11) | (10 << 5) | 0
DOS_DATE = ((1992 - 1980) << 9) | (4 << 5) | 6

# Allocate FAT12 image buffer
img = bytearray(IMAGE_SIZE)
img[0:512] = boot_bin

# FAT12 table array (index = cluster number)
fat = [0] * (TOTAL_CLUSTERS + 2)
fat[0] = 0xFF0 | MEDIA
fat[1] = 0xFFF

def set_fat12(fat_buf, clus, val):
    off = clus + (clus >> 1)
    val &= 0xFFF
    if clus & 1:
        fat_buf[off] = (fat_buf[off] & 0x0F) | ((val << 4) & 0xF0)
        fat_buf[off + 1] = (val >> 4) & 0xFF
    else:
        fat_buf[off] = val & 0xFF
        fat_buf[off + 1] = (fat_buf[off + 1] & 0xF0) | ((val >> 8) & 0x0F)

def get_fat12(fat_buf, clus):
    off = clus + (clus >> 1)
    word = fat_buf[off] | (fat_buf[off + 1] << 8)
    return (word >> 4) if (clus & 1) else (word & 0xFFF)

# Write root directory entries & data clusters
root_off = (RESERVED + NUM_FATS * SPF) * BPS
entry_idx = 0

# Entry 0: Volume label WIN31FUTURE
vol_entry = struct.pack(
    "<11sB10sHHHI",
    b"WIN31FUTURE",
    0x08,  # Volume ID
    b"\x00" * 10,
    DOS_TIME,
    DOS_DATE,
    0,
    0,
)
img[root_off + entry_idx * 32 : root_off + (entry_idx + 1) * 32] = vol_entry
entry_idx += 1

next_clus = 2
for name, data in all_files:
    nclus = clus_needed(len(data))
    first_clus = next_clus if nclus > 0 else 0
    for i in range(nclus):
        c = next_clus + i
        chunk = data[i * BPS : (i + 1) * BPS]
        sec = DATA_START_SEC + (c - 2) * SPC
        off = sec * BPS
        img[off : off + len(chunk)] = chunk
        fat[c] = (c + 1) if (i + 1 < nclus) else 0xFFF
    next_clus += nclus

    dirent = struct.pack(
        "<11sB10sHHHI",
        to_fat83(name),
        0x20,  # Archive
        b"\x00" * 10,
        DOS_TIME,
        DOS_DATE,
        first_clus,
        len(data),
    )
    img[root_off + entry_idx * 32 : root_off + (entry_idx + 1) * 32] = dirent
    entry_idx += 1

# Encode FAT12 table into FAT1 and FAT2
fat_buf = bytearray(SPF * BPS)
for c in range(len(fat)):
    if fat[c] != 0:
        set_fat12(fat_buf, c, fat[c])

fat1_off = RESERVED * BPS
fat2_off = (RESERVED + SPF) * BPS
img[fat1_off : fat1_off + len(fat_buf)] = fat_buf
img[fat2_off : fat2_off + len(fat_buf)] = fat_buf

with open(out_path, "wb") as f:
    f.write(img)

# -----------------------------------------------------------------------------
# Round-trip FAT12 verification
# -----------------------------------------------------------------------------
raw = read_file(out_path)
assert len(raw) == IMAGE_SIZE, f"size {len(raw)} != {IMAGE_SIZE}"
assert raw[510:512] == b"\x55\xAA"
bps, spc, rsv, nfats, rde, tot16, media, spf, spt, heads = struct.unpack("<HBHBHHBHHH", raw[11:28])
assert (bps, spc, rsv, nfats, rde, tot16, media, spf, spt, heads) == (512, 1, 1, 2, 224, 2880, 0xF0, 9, 18, 2)
assert raw[fat1_off:fat1_off+spf*bps] == raw[fat2_off:fat2_off+spf*bps], "FAT1 != FAT2"

v_fat = raw[fat1_off:fat1_off+spf*bps]
verified = {}
for i in range(rde):
    ent = raw[root_off + i * 32 : root_off + (i + 1) * 32]
    if ent[0] == 0:
        break
    if ent[0] == 0xE5 or (ent[11] & 0x18):
        continue
    base = ent[0:8].decode("ascii").rstrip(" ")
    ext = ent[8:11].decode("ascii").rstrip(" ")
    fname = f"{base}.{ext}" if ext else base
    fclus, fsize = struct.unpack("<HI", ent[26:32])
    chunks = bytearray()
    c = fclus
    hops = 0
    while 2 <= c < 0xFF8:
        sec = DATA_START_SEC + (c - 2) * spc
        chunks.extend(raw[sec * bps : (sec + 1) * bps])
        c = get_fat12(v_fat, c)
        hops += 1
        assert hops <= TOTAL_CLUSTERS, f"FAT cycle in {fname}"
    verified[fname] = bytes(chunks[:fsize])

expected_map = dict(all_files)
assert set(verified.keys()) == set(expected_map.keys()), (
    f"Mismatch: {set(verified.keys()) ^ set(expected_map.keys())}"
)
for k, exp in expected_map.items():
    assert hashlib.sha256(verified[k]).digest() == hashlib.sha256(exp).digest(), f"SHA mismatch on {k}"

free_clusters = TOTAL_CLUSTERS - (next_clus - 2)
print(f"  Image path    : {out_path}")
print(f"  Image size    : {len(raw):,} bytes (exact 1.44 MB FAT12)")
print(f"  Files packed  : {len(all_files)} (incl. STAGE2.BIN + MANIFEST.TXT)")
print(f"  Clusters used : {next_clus - 2} / {TOTAL_CLUSTERS} ({(next_clus - 2)*512:,} B)")
print(f"  Free space    : {free_clusters} clusters ({free_clusters*512:,} B)")
print(f"  Round-trip OK : 100% SHA-256 verified across {len(verified)} files")
PYEOF

echo "=== [4/4] Cross-checking with mtools (mdir) ==="
if command -v mdir >/dev/null 2>&1; then
    mdir -i "$OUT_IMG" ::/ | head -n 28
    echo "  ... (total entries shown by mdir tail:)"
    mdir -i "$OUT_IMG" ::/ | tail -n 3
else
    echo "  (mtools not installed; Python verifier already passed)"
fi

echo "=== DONE: $OUT_IMG ==="
