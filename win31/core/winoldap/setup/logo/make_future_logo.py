#!/usr/bin/env python3
"""Generate a custom 16-color BI_RLE4 VGALOGO.RLE for Windows 3.1 Future Edition.

Matches the exact BITMAPFILEHEADER + BITMAPINFOHEADER + 16 RGBQUAD + BI_RLE4
format consumed by win31/core/winoldap/setup/logo/NEWLOGO.ASM.
"""

import math
import os
import struct
from PIL import Image, ImageDraw, ImageFont

W, H = 560, 400  # Multiple of 8, centered cleanly on 640x480 by NEWLOGO.ASM

# 16-color VGA-friendly palette (index 0 is also screen border/background fill)
PALETTE = [
    (0x04, 0x08, 0x16),  #  0: Deep midnight navy (background)
    (0x0A, 0x16, 0x36),  #  1: Horizon indigo panel
    (0x14, 0x2B, 0x62),  #  2: Cobalt bevel / grid
    (0x00, 0x5E, 0x82),  #  3: Deep cyan-teal
    (0x00, 0xB4, 0xD8),  #  4: Electric cyan primary
    (0x52, 0xD1, 0xEE),  #  5: Bright cyan highlight
    (0xA6, 0xEC, 0xFA),  #  6: Ice cyan rim
    (0xC0, 0xC4, 0xCC),  #  7: Classic Win31 chrome silver
    (0x6E, 0x76, 0x88),  #  8: Classic Win31 shadow gray
    (0xFF, 0xFF, 0xFF),  #  9: Pure white
    (0xE0, 0x30, 0x30),  # 10: Windows flag RED
    (0x28, 0xB4, 0x50),  # 11: Windows flag GREEN
    (0x2E, 0x72, 0xEE),  # 12: Windows flag BLUE
    (0xF6, 0xCC, 0x22),  # 13: Windows flag YELLOW
    (0xD8, 0x24, 0xA8),  # 14: Synthwave magenta accent
    (0x6C, 0x28, 0xC8),  # 15: Deep violet accent
]


def draw_waving_flag(draw):
    """Draw an iconic fluttering 4-pane Windows 3.1 flag with pixel motion trails."""
    cx, cy = 280, 126
    flag_w, flag_h = 152, 114
    x0 = cx - flag_w // 2 + 12
    y0 = cy - flag_h // 2

    def wave_y(t):
        return int(round(10.0 * math.sin(t * math.pi * 1.45 - 0.35)))

    # Motion trail pixels streaming off the left edge (classic Win3.1 signature!)
    trail_colors = [10, 10, 10, 12, 12, 12]
    for row_idx in range(12):
        ty = y0 + 8 + row_idx * 9 + wave_y(0.0)
        is_bottom = row_idx >= 6
        base_col = 12 if is_bottom else 10
        alt_col = 4 if is_bottom else 14
        # Deterministic retro pixel blocks trailing leftward
        for bx in range(1, 9):
            if (row_idx * 7 + bx * 5) % 3 == 0 or bx <= 2:
                sz = 5 if bx <= 3 else 4
                px = x0 - 12 - bx * 11 - (row_idx % 2) * 3
                if px > 60:
                    col = base_col if bx % 2 == 0 else (alt_col if bx > 5 else base_col)
                    draw.rectangle([px, ty, px + sz, ty + sz], fill=col)

    # Subtle outer frame shadow
    for px_i in range(0, flag_w, 2):
        t = px_i / float(flag_w)
        wy = wave_y(t)
        draw.rectangle([x0 + px_i - 2, y0 + wy + 3, x0 + px_i + 1, y0 + wy + flag_h + 3], fill=1)

    # Draw the 4 panes with a clean dark bezel & inner wave distortion
    panes = [
        (0.00, 0.47, 0.00, 0.46, 10, 14),  # Top-left: Red
        (0.53, 1.00, 0.00, 0.46, 11, 5),   # Top-right: Green
        (0.00, 0.47, 0.54, 1.00, 12, 4),   # Bottom-left: Blue
        (0.53, 1.00, 0.54, 1.00, 13, 9),   # Bottom-right: Yellow
    ]
    # Black border backdrop following the wave
    for px_i in range(-4, flag_w + 5):
        t = max(0.0, min(1.0, px_i / float(flag_w)))
        wy = wave_y(t)
        draw.line([(x0 + px_i, y0 + wy - 4), (x0 + px_i, y0 + wy + flag_h + 4)], fill=0)

    # Crisp chrome outer rim along top and bottom edges of the waving banner
    for px_i in range(-4, flag_w + 5):
        t = max(0.0, min(1.0, px_i / float(flag_w)))
        wy = wave_y(t)
        draw.point((x0 + px_i, y0 + wy - 4), fill=5)
        draw.point((x0 + px_i, y0 + wy + flag_h + 4), fill=4)

    for u0, u1, v0, v1, col, hi_col in panes:
        ix0 = int(u0 * flag_w)
        ix1 = int(u1 * flag_w)
        iy0 = int(v0 * flag_h)
        iy1 = int(v1 * flag_h)
        for px_i in range(ix0, ix1 + 1):
            t = px_i / float(flag_w)
            wy = wave_y(t)
            draw.line([(x0 + px_i, y0 + wy + iy0), (x0 + px_i, y0 + wy + iy1)], fill=col)
            # Glossy top highlight stripe for crispness
            draw.line([(x0 + px_i, y0 + wy + iy0), (x0 + px_i, y0 + wy + iy0 + 2)], fill=hi_col)
            # Dark bevel along bottom edge of each pane
            draw.line([(x0 + px_i, y0 + wy + iy1 - 2), (x0 + px_i, y0 + wy + iy1)], fill=0)

    # Side crisp edge highlights
    for edge_u in (0.00, 0.53):
        ex = int(edge_u * flag_w)
        wy = wave_y(edge_u)
        draw.line([(x0 + ex, y0 + wy + 2), (x0 + ex, y0 + wy + int(0.46 * flag_h) - 2)], fill=9)


def draw_perspective_grid(draw):
    """Draw a clean retro-future horizon grid along the bottom third."""
    hy = 304  # Horizon line
    # Dark indigo floor fill below horizon
    draw.rectangle([2, hy, W - 3, H - 3], fill=1)
    # Glowing horizon rule
    draw.line([(2, hy), (W - 3, hy)], fill=4)
    draw.line([(2, hy + 1), (W - 3, hy + 1)], fill=15)

    # Horizontal perspective lines (exponential spacing)
    for k in range(1, 7):
        y = hy + int((k * k) * 2.55)
        if y < H - 34:
            c = 3 if k < 3 else (4 if k == 4 else 2)
            draw.line([(2, y), (W - 3, y)], fill=c)

    # Converging radial lines from vanishing point (W/2, hy - 28)
    vp_x = W // 2
    for i in range(-9, 10):
        bx = vp_x + i * 56
        draw.line([(vp_x + i * 8, hy + 2), (bx, H - 34)], fill=2 if abs(i) % 2 else 3)


def draw_bitmap_font_5x7(draw, x, y, text, scale, color, spacing=1, shadow_color=None):
    """Crisp pixel-exact built-in 5x7 uppercase/digit font so text never looks blurry."""
    FONT = {
        "A": ["01110", "10001", "10001", "11111", "10001", "10001", "10001"],
        "B": ["11110", "10001", "10001", "11110", "10001", "10001", "11110"],
        "C": ["01111", "10000", "10000", "10000", "10000", "10000", "01111"],
        "D": ["11110", "10001", "10001", "10001", "10001", "10001", "11110"],
        "E": ["11111", "10000", "10000", "11110", "10000", "10000", "11111"],
        "F": ["11111", "10000", "10000", "11110", "10000", "10000", "10000"],
        "G": ["01111", "10000", "10000", "10111", "10001", "10001", "01110"],
        "H": ["10001", "10001", "10001", "11111", "10001", "10001", "10001"],
        "I": ["11111", "00100", "00100", "00100", "00100", "00100", "11111"],
        "L": ["10000", "10000", "10000", "10000", "10000", "10000", "11111"],
        "M": ["10001", "11011", "10101", "10101", "10001", "10001", "10001"],
        "N": ["10001", "11001", "10101", "10011", "10001", "10001", "10001"],
        "O": ["01110", "10001", "10001", "10001", "10001", "10001", "01110"],
        "P": ["11110", "10001", "10001", "11110", "10000", "10000", "10000"],
        "R": ["11110", "10001", "10001", "11110", "10100", "10010", "10001"],
        "S": ["01111", "10000", "10000", "01110", "00001", "00001", "11110"],
        "T": ["11111", "00100", "00100", "00100", "00100", "00100", "00100"],
        "U": ["10001", "10001", "10001", "10001", "10001", "10001", "01110"],
        "V": ["10001", "10001", "10001", "10001", "01010", "01010", "00100"],
        "W": ["10001", "10001", "10001", "10101", "10101", "11011", "10001"],
        "X": ["10001", "10001", "01010", "00100", "01010", "10001", "10001"],
        "0": ["01110", "10001", "10011", "10101", "11001", "10001", "01110"],
        "1": ["00100", "01100", "00100", "00100", "00100", "00100", "01110"],
        "2": ["01110", "10001", "00001", "00110", "01000", "10000", "11111"],
        "3": ["11110", "00001", "00001", "01110", "00001", "00001", "11110"],
        "4": ["00010", "00110", "01010", "10010", "11111", "00010", "00010"],
        "5": ["11111", "10000", "10000", "11110", "00001", "00001", "11110"],
        "6": ["01110", "10000", "10000", "11110", "10001", "10001", "01110"],
        "7": ["11111", "00001", "00010", "00100", "01000", "01000", "01000"],
        "8": ["01110", "10001", "10001", "01110", "10001", "10001", "01110"],
        "9": ["01110", "10001", "10001", "01111", "00001", "00001", "01110"],
        ".": ["00000", "00000", "00000", "00000", "00000", "01100", "01100"],
        "-": ["00000", "00000", "00000", "11111", "00000", "00000", "00000"],
        "/": ["00001", "00010", "00010", "00100", "01000", "01000", "10000"],
        " ": ["00000", "00000", "00000", "00000", "00000", "00000", "00000"],
        "*": ["00000", "00100", "01110", "11111", "01110", "00100", "00000"],
    }
    cx = x
    for ch in text:
        glyph = FONT.get(ch.upper(), FONT[" "])
        for ry, row in enumerate(glyph):
            for rx, bit in enumerate(row):
                if bit == "1":
                    px = cx + rx * scale
                    py = y + ry * scale
                    if shadow_color is not None:
                        draw.rectangle([px + scale // 2 + 1, py + scale // 2 + 1,
                                        px + scale - 1 + scale // 2 + 1, py + scale - 1 + scale // 2 + 1],
                                       fill=shadow_color)
                    draw.rectangle([px, py, px + scale - 1, py + scale - 1], fill=color)
        cx += (5 + spacing) * scale


def text_width_5x7(text, scale, spacing=1):
    return (len(text) * (5 + spacing) - spacing) * scale


def build_image():
    img = Image.new("P", (W, H), 0)
    flat_pal = []
    for r, g, b in PALETTE:
        flat_pal.extend([r, g, b])
    flat_pal.extend([0] * (768 - len(flat_pal)))
    img.putpalette(flat_pal)

    draw = ImageDraw.Draw(img)

    # Subtle deep-space starfield in upper band
    for i in range(42):
        sx = (i * 137 + 29) % (W - 24) + 12
        sy = (i * 73 + 19) % 190 + 18
        col = 5 if i % 9 == 0 else (4 if i % 4 == 0 else 2)
        draw.point((sx, sy), fill=col)

    # Perspective synthwave horizon grid
    draw_perspective_grid(draw)

    # Classic 1992 beveled window border with cyber accent strip at top
    draw.rectangle([0, 0, W - 1, H - 1], outline=7)
    draw.rectangle([1, 1, W - 2, H - 2], outline=2)
    draw.rectangle([2, 2, W - 3, 22], fill=2)
    draw.line([(2, 22), (W - 3, 22)], fill=4)
    # Mini chrome accent squares in titlebar corners
    draw.rectangle([6, 6, 18, 18], fill=7, outline=9)
    draw.line([(9, 12), (15, 12)], fill=0)
    hdr = "MICROSOFT WINDOWS 3.1  *  FUTURE EDITION"
    hx = (W - text_width_5x7(hdr, 1, 2)) // 2
    draw_bitmap_font_5x7(draw, hx, 9, hdr, 1, 9, spacing=2)

    # Cyber-gradient horizontal top accent strip under titlebar
    for x in range(2, W - 2):
        if x < 190:
            c = 4
        elif x < 370:
            c = 5
        else:
            c = 14
        draw.point((x, 23), fill=c)

    # Iconic waving 4-pane Windows flag
    draw_waving_flag(draw)

    # Large hero title: WINDOWS 3.1
    t_win = "WINDOWS"
    t_ver = "3.1"
    sc = 7
    w_win = text_width_5x7(t_win, sc, 1)
    gap = 20
    w_ver = text_width_5x7(t_ver, sc, 1)
    sx = (W - (w_win + gap + w_ver)) // 2
    ty = 206
    draw_bitmap_font_5x7(draw, sx, ty, t_win, sc, 9, spacing=1, shadow_color=2)
    draw_bitmap_font_5x7(draw, sx + w_win + gap, ty, t_ver, sc, 5, spacing=1, shadow_color=3)

    # Wide-tracked subtitle pill: FUTURE EDITION
    sub_y = 270
    sub_txt = "FUTURE EDITION"
    sub_sc = 2
    sub_w = text_width_5x7(sub_txt, sub_sc, 3)
    pill_pad = 22
    px0 = (W - sub_w) // 2 - pill_pad
    px1 = (W + sub_w) // 2 + pill_pad
    draw.rectangle([px0, sub_y - 5, px1, sub_y + 18], fill=1, outline=4)
    draw.line([(px0 + 1, sub_y - 4), (px1 - 1, sub_y - 4)], fill=5)
    draw_bitmap_font_5x7(draw, (W - sub_w) // 2, sub_y, sub_txt, sub_sc, 6, spacing=3)

    # Glowing progress bar motif & status badge on the grid floor
    bar_w, bar_h = 260, 12
    bx0 = (W - bar_w) // 2
    by0 = 330
    draw.rectangle([bx0, by0, bx0 + bar_w, by0 + bar_h], fill=0, outline=7)
    for seg in range(10):
        sx0 = bx0 + 4 + seg * 25
        c = 5 if seg < 6 else (4 if seg < 8 else 14)
        draw.rectangle([sx0, by0 + 3, sx0 + 20, by0 + bar_h - 3], fill=c)

    # Classic bottom status bar
    draw.rectangle([2, H - 30, W - 3, H - 3], fill=1)
    draw.line([(2, H - 30), (W - 3, H - 30)], fill=4)
    foot = "S3/VESA 256-COLOR  *  OPL3 FM  *  1992 BUILD"
    fx = (W - text_width_5x7(foot, 1, 1)) // 2
    draw_bitmap_font_5x7(draw, fx, H - 20, foot, 1, 7, spacing=1)

    return img


def encode_rle4(img):
    """Encode a 16-color PIL 'P' image as strict bottom-up BI_RLE4 bytes."""
    w, h = img.size
    assert w % 2 == 0
    px = img.load()
    out = bytearray()

    for y in range(h - 1, -1, -1):  # Bottom-up!
        x = 0
        while x < w:
            c0 = px[x, y] & 0x0F
            if x + 1 < w:
                c1 = px[x + 1, y] & 0x0F
            else:
                c1 = c0
            # Alternating 2-pixel run encoding (BI_RLE4 encoded mode)
            pair = (c0 << 4) | c1
            run = 2
            while x + run + 1 < w and run < 252:
                nc0 = px[x + run, y] & 0x0F
                nc1 = px[x + run + 1, y] & 0x0F
                if ((nc0 << 4) | nc1) == pair:
                    run += 2
                else:
                    break
            out.append(run)
            out.append(pair)
            x += run
        # End of line (0, 0)
        out.append(0)
        out.append(0)

    # End of bitmap (0, 1)
    out.append(0)
    out.append(1)
    return bytes(out)


def decode_rle4_verify(data):
    """Round-trip verify BI_RLE4 file header + pixel stream."""
    bfType, bfSize, r1, r2, bfOff = struct.unpack("<2sIHHI", data[:14])
    assert bfType == b"BM"
    assert bfSize == len(data)
    biSize, bw, bh, planes, bpp, comp, sizeImg, xppm, yppm, clrUsed, clrImp = struct.unpack(
        "<IIIHHIIIIII", data[14:54]
    )
    assert biSize == 40 and planes == 1 and bpp == 4 and comp == 2
    assert bfOff == 14 + 40 + 16 * 4

    pal = []
    for i in range(16):
        b, g, r, _ = data[54 + i * 4 : 54 + (i + 1) * 4]
        pal.extend([r, g, b])
    pal.extend([0] * (768 - len(pal)))

    img = Image.new("P", (bw, bh), 0)
    img.putpalette(pal)
    px = img.load()

    i = bfOff
    x, y = 0, bh - 1
    while i < len(data):
        cnt = data[i]
        val = data[i + 1]
        i += 2
        if cnt == 0:
            if val == 0:
                x = 0
                y -= 1
            elif val == 1:
                break
            elif val == 2:
                x += data[i]
                y -= data[i + 1]
                i += 2
            else:
                raise AssertionError(f"unexpected escape count={val}")
        else:
            hi = (val >> 4) & 0x0F
            lo = val & 0x0F
            for k in range(cnt):
                if 0 <= x < bw and 0 <= y < bh:
                    px[x, y] = hi if (k % 2 == 0) else lo
                x += 1
    return img


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    img = build_image()
    rle_stream = encode_rle4(img)

    # Build RGBQUAD table (B, G, R, 0)
    pal_bytes = bytearray()
    for r, g, b in PALETTE:
        pal_bytes.extend([b, g, r, 0])

    bfOffBits = 14 + 40 + len(pal_bytes)  # 118
    bfSize = bfOffBits + len(rle_stream)

    hdr = struct.pack(
        "<2sIHHI", b"BM", bfSize, 0, 0, bfOffBits
    ) + struct.pack(
        "<IIIHHIIIIII",
        40, W, H, 1, 4, 2, len(rle_stream), 0, 0, 16, 16
    )

    blob = hdr + bytes(pal_bytes) + rle_stream
    print(f"Encoded VGALOGO.RLE: {W}x{H} BI_RLE4, {len(blob)} bytes (limit ~44KB for WIN.COM)")
    assert len(blob) < 42000, f"VGALOGO.RLE too big for 64KB WIN.COM: {len(blob)}"

    # Verify round-trip!
    decoded = decode_rle4_verify(blob)
    assert list(decoded.getdata()) == list(img.getdata()), "RLE4 round-trip mismatch!"
    print("Round-trip BI_RLE4 decode verified pixel-identical!")

    # Write logo/VGALOGO.RLE and setup/VGALOGO.RLE
    out1 = os.path.join(here, "VGALOGO.RLE")
    out2 = os.path.join(os.path.dirname(here), "VGALOGO.RLE")
    open(out1, "wb").write(blob)
    open(out2, "wb").write(blob)
    print(f"Wrote {out1} and {out2}")

    # Save crisp PNG preview for verification
    preview = "/Users/faisalabid/.gemini/antigravity/brain/e37534c9-5c4a-4e27-8202-3d568dc5cede/scratch/vgalogo_preview.png"
    decoded.convert("RGB").save(preview)
    print(f"Saved preview PNG: {preview}")


if __name__ == "__main__":
    main()
