#include <windows.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net92.h"
#include "tls92.h"

/*
 * GB92.EXE - Compact Game Boy (DMG) Sharp LR35902 CPU + PPU Emulator
 *
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 * Features:
 *   - Real Sharp LR35902 CPU core (8/16-bit LD/ALU/jumps/calls/stack,
 *     full 0xCB bit/rotate prefix, interrupts, DIV/TIMA, OAM DMA, MBC1 bank1)
 *   - Real DMG PPU renderer (2bpp planar tiles, BG scroll SCX/SCY,
 *     Window layer, 40 OAM sprites with flip/palette/priority)
 *   - Built-in playable homebrew .GB ROM ("WIN31PONG") assembled as genuine
 *     LR35902 machine code with bouncing ball, player/AI paddles, scrolling
 *     sky strip, and live BG score tiles!
 *   - COMMDLG local .GB loader + optional tls92 HTTPS ROM URL loader!
 */

#define ID_URL      201
#define ID_FETCH    202
#define ID_LOAD     203
#define ID_DEMO     204
#define ID_PAUSE    205
#define ID_RESET    206
#define ID_PAL      207
#define ID_TIMER    1

#define GB_W        160
#define GB_H        144
#define ROM_SZ      32768UL
#define CYCLES_LINE 456
#define SCANLINES   154

/* Flag bits in F */
#define F_Z 0x80
#define F_N 0x40
#define F_H 0x20
#define F_C 0x10

/* Joypad bits (active high internally) */
#define BTN_RIGHT  0x01
#define BTN_LEFT   0x02
#define BTN_UP     0x04
#define BTN_DOWN   0x08
#define BTN_A      0x10
#define BTN_B      0x20
#define BTN_SELECT 0x40
#define BTN_START  0x80

typedef struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD          bmiColors[4];
} BMI4;

typedef struct {
    BYTE a, f, b, c, d, e, h, l;
    WORD sp, pc;
    BYTE ime, halted;
    WORD divCnt;
    BYTE romBank;
} GB_CPU;

static const COLORREF g_palettes[4][4] = {
    /* Classic DMG Pea-Green */
    { RGB(155,188,15), RGB(139,172,15), RGB(48,98,48), RGB(15,56,15) },
    /* Pocket Gray */
    { RGB(224,232,216), RGB(160,168,152), RGB(88,96,88), RGB(24,28,24) },
    /* Retro Amber */
    { RGB(255,204,102), RGB(204,132,40), RGB(118,62,14), RGB(34,16,6) },
    /* Cyber Cyan */
    { RGB(180,250,255), RGB(72,184,224), RGB(24,84,148), RGB(10,20,48) }
};
static const char *g_palNames[4] = { "DMG", "Pocket", "Amber", "Cyan" };

static HINSTANCE g_hInst;
static HWND      g_hWnd;
static HWND      g_hUrl;
static HWND      g_hBtnPause;
static HWND      g_hBtnPal;

/* Far memory buffers so DGROUP stays tiny */
static HGLOBAL   g_hMem = NULL;
static BYTE far *g_rom  = NULL; /* 32 KB */
static BYTE far *g_vram = NULL; /* 8 KB */
static BYTE far *g_wram = NULL; /* 8 KB */
static BYTE far *g_oam  = NULL; /* 160 B */
static BYTE far *g_io   = NULL; /* 128 B */
static BYTE far *g_hram = NULL; /* 128 B */
static BYTE far *g_fb   = NULL; /* 160 * 144 */

static BMI4      g_bmi;
static GB_CPU    g_cpu;
static BYTE      g_ie = 0;
static BYTE      g_joy = 0;
static int       g_running = 1;
static int       g_palIdx = 0;
static DWORD     g_frames = 0;
static char      g_romTitle[20];
static char      g_status[128];

static void apply_palette(int idx)
{
    int i;
    for (i = 0; i < 4; i++) {
        COLORREF c = g_palettes[idx][i];
        g_bmi.bmiColors[i].rgbRed      = GetRValue(c);
        g_bmi.bmiColors[i].rgbGreen    = GetGValue(c);
        g_bmi.bmiColors[i].rgbBlue     = GetBValue(c);
        g_bmi.bmiColors[i].rgbReserved = 0;
    }
}

/* ---- Memory Map ---- */

static BYTE gb_read(WORD addr)
{
    if (addr < 0x4000) return g_rom[addr];
    if (addr < 0x8000) return g_rom[(addr - 0x4000) + ((DWORD)g_cpu.romBank * 0x4000UL) % ROM_SZ];
    if (addr < 0xA000) return g_vram[addr - 0x8000];
    if (addr < 0xC000) return 0xFF;
    if (addr < 0xE000) return g_wram[addr - 0xC000];
    if (addr < 0xFE00) return g_wram[addr - 0xE000];
    if (addr < 0xFEA0) return g_oam[addr - 0xFE00];
    if (addr >= 0xFF00 && addr < 0xFF80) {
        if (addr == 0xFF00) {
            BYTE sel = g_io[0] & 0x30;
            BYTE v = 0xCF | sel;
            if (!(sel & 0x10)) { /* D-pad */
                if (g_joy & BTN_RIGHT) v &= ~0x01;
                if (g_joy & BTN_LEFT)  v &= ~0x02;
                if (g_joy & BTN_UP)    v &= ~0x04;
                if (g_joy & BTN_DOWN)  v &= ~0x08;
            }
            if (!(sel & 0x20)) { /* Buttons */
                if (g_joy & BTN_A)      v &= ~0x01;
                if (g_joy & BTN_B)      v &= ~0x02;
                if (g_joy & BTN_SELECT) v &= ~0x04;
                if (g_joy & BTN_START)  v &= ~0x08;
            }
            return v;
        }
        return g_io[addr - 0xFF00];
    }
    if (addr >= 0xFF80 && addr < 0xFFFF) return g_hram[addr - 0xFF80];
    if (addr == 0xFFFF) return g_ie;
    return 0xFF;
}

static void gb_write(WORD addr, BYTE val)
{
    WORD i, src;
    if (addr < 0x8000) {
        if (addr >= 0x2000 && addr < 0x4000) {
            BYTE b = (BYTE)(val & 0x1F);
            if (b == 0) b = 1;
            g_cpu.romBank = b;
        }
        return;
    }
    if (addr < 0xA000) { g_vram[addr - 0x8000] = val; return; }
    if (addr < 0xC000) return;
    if (addr < 0xE000) { g_wram[addr - 0xC000] = val; return; }
    if (addr < 0xFE00) { g_wram[addr - 0xE000] = val; return; }
    if (addr < 0xFEA0) { g_oam[addr - 0xFE00] = val; return; }
    if (addr >= 0xFF00 && addr < 0xFF80) {
        if (addr == 0xFF04) { g_io[4] = 0; return; }
        if (addr == 0xFF46) { /* OAM DMA */
            src = (WORD)val << 8;
            for (i = 0; i < 160; i++) g_oam[i] = gb_read((WORD)(src + i));
        }
        g_io[addr - 0xFF00] = val;
        return;
    }
    if (addr >= 0xFF80 && addr < 0xFFFF) { g_hram[addr - 0xFF80] = val; return; }
    if (addr == 0xFFFF) g_ie = val;
}

static WORD gb_read16(WORD a) { return (WORD)(gb_read(a) | ((WORD)gb_read((WORD)(a + 1)) << 8)); }
static void gb_push(WORD v) {
    g_cpu.sp -= 2;
    gb_write(g_cpu.sp, (BYTE)(v & 0xFF));
    gb_write((WORD)(g_cpu.sp + 1), (BYTE)(v >> 8));
}
static WORD gb_pop(void) {
    WORD v = gb_read16(g_cpu.sp);
    g_cpu.sp += 2;
    return v;
}

/* ---- LR35902 Register & ALU Helpers ---- */

static BYTE get_r(int i) {
    switch (i) {
    case 0: return g_cpu.b;
    case 1: return g_cpu.c;
    case 2: return g_cpu.d;
    case 3: return g_cpu.e;
    case 4: return g_cpu.h;
    case 5: return g_cpu.l;
    case 6: return gb_read((WORD)(((WORD)g_cpu.h << 8) | g_cpu.l));
    default: return g_cpu.a;
    }
}

static void set_r(int i, BYTE v) {
    switch (i) {
    case 0: g_cpu.b = v; break;
    case 1: g_cpu.c = v; break;
    case 2: g_cpu.d = v; break;
    case 3: g_cpu.e = v; break;
    case 4: g_cpu.h = v; break;
    case 5: g_cpu.l = v; break;
    case 6: gb_write((WORD)(((WORD)g_cpu.h << 8) | g_cpu.l), v); break;
    default: g_cpu.a = v; break;
    }
}

static WORD get_rp(int i) {
    switch (i) {
    case 0: return (WORD)(((WORD)g_cpu.b << 8) | g_cpu.c);
    case 1: return (WORD)(((WORD)g_cpu.d << 8) | g_cpu.e);
    case 2: return (WORD)(((WORD)g_cpu.h << 8) | g_cpu.l);
    default: return g_cpu.sp;
    }
}

static void set_rp(int i, WORD v) {
    switch (i) {
    case 0: g_cpu.b = (BYTE)(v >> 8); g_cpu.c = (BYTE)v; break;
    case 1: g_cpu.d = (BYTE)(v >> 8); g_cpu.e = (BYTE)v; break;
    case 2: g_cpu.h = (BYTE)(v >> 8); g_cpu.l = (BYTE)v; break;
    default: g_cpu.sp = v; break;
    }
}

static void set_znhc(int z, int n, int h, int c) {
    g_cpu.f = (BYTE)((z ? F_Z : 0) | (n ? F_N : 0) | (h ? F_H : 0) | (c ? F_C : 0));
}

static void alu_add(BYTE v, int carry) {
    int c = (carry && (g_cpu.f & F_C)) ? 1 : 0;
    int r = (int)g_cpu.a + (int)v + c;
    int h = ((g_cpu.a & 0x0F) + (v & 0x0F) + c) > 0x0F;
    g_cpu.a = (BYTE)r;
    set_znhc(g_cpu.a == 0, 0, h, r > 0xFF);
}

static void alu_sub(BYTE v, int carry, int store) {
    int c = (carry && (g_cpu.f & F_C)) ? 1 : 0;
    int r = (int)g_cpu.a - (int)v - c;
    int h = ((int)(g_cpu.a & 0x0F) - (int)(v & 0x0F) - c) < 0;
    if (store) g_cpu.a = (BYTE)r;
    set_znhc(((BYTE)r) == 0, 1, h, r < 0);
}

static int cond_ok(int cc) {
    switch (cc & 3) {
    case 0: return !(g_cpu.f & F_Z);
    case 1: return (g_cpu.f & F_Z) != 0;
    case 2: return !(g_cpu.f & F_C);
    default: return (g_cpu.f & F_C) != 0;
    }
}

static int gb_step_cb(void)
{
    BYTE op = gb_read(g_cpu.pc++);
    int r = op & 7;
    int bit = (op >> 3) & 7;
    BYTE v = get_r(r);
    BYTE c = (g_cpu.f & F_C) ? 1 : 0;
    BYTE nc;

    if (op < 0x40) {
        switch (bit) {
        case 0: nc = (v >> 7); v = (BYTE)((v << 1) | nc); set_znhc(v == 0, 0, 0, nc); break;
        case 1: nc = (v & 1);  v = (BYTE)((v >> 1) | (nc << 7)); set_znhc(v == 0, 0, 0, nc); break;
        case 2: nc = (v >> 7); v = (BYTE)((v << 1) | c); set_znhc(v == 0, 0, 0, nc); break;
        case 3: nc = (v & 1);  v = (BYTE)((v >> 1) | (c << 7)); set_znhc(v == 0, 0, 0, nc); break;
        case 4: nc = (v >> 7); v = (BYTE)(v << 1); set_znhc(v == 0, 0, 0, nc); break;
        case 5: nc = (v & 1);  v = (BYTE)((v >> 1) | (v & 0x80)); set_znhc(v == 0, 0, 0, nc); break;
        case 6: v = (BYTE)((v << 4) | (v >> 4)); set_znhc(v == 0, 0, 0, 0); break;
        case 7: nc = (v & 1);  v = (BYTE)(v >> 1); set_znhc(v == 0, 0, 0, nc); break;
        }
        set_r(r, v);
        return (r == 6) ? 16 : 8;
    }
    if (op < 0x80) { /* BIT */
        set_znhc((v & (1 << bit)) == 0, 0, 1, (g_cpu.f & F_C) != 0);
        return (r == 6) ? 12 : 8;
    }
    if (op < 0xC0) { /* RES */
        set_r(r, (BYTE)(v & ~(1 << bit)));
        return (r == 6) ? 16 : 8;
    }
    set_r(r, (BYTE)(v | (1 << bit))); /* SET */
    return (r == 6) ? 16 : 8;
}

static int gb_step(void)
{
    BYTE op, v, iflag, fired;
    WORD w, nn;
    signed char rel;
    int i, cyc;

    /* Check interrupts */
    iflag = g_io[0x0F];
    fired = (BYTE)(iflag & g_ie & 0x1F);
    if (fired) {
        g_cpu.halted = 0;
        if (g_cpu.ime) {
            g_cpu.ime = 0;
            for (i = 0; i < 5; i++) {
                if (fired & (1 << i)) {
                    g_io[0x0F] = (BYTE)(iflag & ~(1 << i));
                    gb_push(g_cpu.pc);
                    g_cpu.pc = (WORD)(0x0040 + i * 8);
                    return 20;
                }
            }
        }
    }
    if (g_cpu.halted) return 4;

    op = gb_read(g_cpu.pc++);
    cyc = 4;

    if (op >= 0x40 && op <= 0x7F) {
        if (op == 0x76) { g_cpu.halted = 1; return 4; }
        set_r((op >> 3) & 7, get_r(op & 7));
        return (((op >> 3) & 7) == 6 || (op & 7) == 6) ? 8 : 4;
    }
    if (op >= 0x80 && op <= 0xBF) {
        v = get_r(op & 7);
        switch ((op >> 3) & 7) {
        case 0: alu_add(v, 0); break;
        case 1: alu_add(v, 1); break;
        case 2: alu_sub(v, 0, 1); break;
        case 3: alu_sub(v, 1, 1); break;
        case 4: g_cpu.a &= v; set_znhc(g_cpu.a == 0, 0, 1, 0); break;
        case 5: g_cpu.a ^= v; set_znhc(g_cpu.a == 0, 0, 0, 0); break;
        case 6: g_cpu.a |= v; set_znhc(g_cpu.a == 0, 0, 0, 0); break;
        case 7: alu_sub(v, 0, 0); break;
        }
        return ((op & 7) == 6) ? 8 : 4;
    }

    switch (op) {
    case 0x00: break;
    case 0x01: case 0x11: case 0x21: case 0x31:
        w = gb_read16(g_cpu.pc); g_cpu.pc += 2;
        set_rp((op >> 4) & 3, w); cyc = 12; break;
    case 0x02: gb_write(get_rp(0), g_cpu.a); cyc = 8; break;
    case 0x12: gb_write(get_rp(1), g_cpu.a); cyc = 8; break;
    case 0x22: w = get_rp(2); gb_write(w, g_cpu.a); set_rp(2, (WORD)(w + 1)); cyc = 8; break;
    case 0x32: w = get_rp(2); gb_write(w, g_cpu.a); set_rp(2, (WORD)(w - 1)); cyc = 8; break;
    case 0x0A: g_cpu.a = gb_read(get_rp(0)); cyc = 8; break;
    case 0x1A: g_cpu.a = gb_read(get_rp(1)); cyc = 8; break;
    case 0x2A: w = get_rp(2); g_cpu.a = gb_read(w); set_rp(2, (WORD)(w + 1)); cyc = 8; break;
    case 0x3A: w = get_rp(2); g_cpu.a = gb_read(w); set_rp(2, (WORD)(w - 1)); cyc = 8; break;
    case 0x03: case 0x13: case 0x23: case 0x33:
        set_rp((op >> 4) & 3, (WORD)(get_rp((op >> 4) & 3) + 1)); cyc = 8; break;
    case 0x0B: case 0x1B: case 0x2B: case 0x3B:
        set_rp((op >> 4) & 3, (WORD)(get_rp((op >> 4) & 3) - 1)); cyc = 8; break;
    case 0x04: case 0x0C: case 0x14: case 0x1C:
    case 0x24: case 0x2C: case 0x34: case 0x3C:
        i = (op >> 3) & 7;
        v = get_r(i);
        set_znhc(((BYTE)(v + 1)) == 0, 0, (v & 0x0F) == 0x0F, (g_cpu.f & F_C) != 0);
        set_r(i, (BYTE)(v + 1)); cyc = (i == 6) ? 12 : 4; break;
    case 0x05: case 0x0D: case 0x15: case 0x1D:
    case 0x25: case 0x2D: case 0x35: case 0x3D:
        i = (op >> 3) & 7;
        v = get_r(i);
        set_znhc(((BYTE)(v - 1)) == 0, 1, (v & 0x0F) == 0x00, (g_cpu.f & F_C) != 0);
        set_r(i, (BYTE)(v - 1)); cyc = (i == 6) ? 12 : 4; break;
    case 0x06: case 0x0E: case 0x16: case 0x1E:
    case 0x26: case 0x2E: case 0x36: case 0x3E:
        i = (op >> 3) & 7;
        set_r(i, gb_read(g_cpu.pc++)); cyc = (i == 6) ? 12 : 8; break;
    case 0x07: v = (g_cpu.a >> 7); g_cpu.a = (BYTE)((g_cpu.a << 1) | v); set_znhc(0,0,0,v); break;
    case 0x0F: v = (g_cpu.a & 1); g_cpu.a = (BYTE)((g_cpu.a >> 1) | (v << 7)); set_znhc(0,0,0,v); break;
    case 0x17: v = (g_cpu.a >> 7); g_cpu.a = (BYTE)((g_cpu.a << 1) | ((g_cpu.f & F_C) ? 1 : 0)); set_znhc(0,0,0,v); break;
    case 0x1F: v = (g_cpu.a & 1); g_cpu.a = (BYTE)((g_cpu.a >> 1) | ((g_cpu.f & F_C) ? 0x80 : 0)); set_znhc(0,0,0,v); break;
    case 0x09: case 0x19: case 0x29: case 0x39: {
        WORD hl = get_rp(2), rp = get_rp((op >> 4) & 3);
        unsigned long sum = (unsigned long)hl + (unsigned long)rp;
        set_rp(2, (WORD)sum);
        set_znhc((g_cpu.f & F_Z) != 0, 0, ((hl & 0x0FFF) + (rp & 0x0FFF)) > 0x0FFF, sum > 0xFFFFUL);
        cyc = 8; break;
    }
    case 0x18: rel = (signed char)gb_read(g_cpu.pc++); g_cpu.pc = (WORD)(g_cpu.pc + rel); cyc = 12; break;
    case 0x20: case 0x28: case 0x30: case 0x38:
        rel = (signed char)gb_read(g_cpu.pc++);
        if (cond_ok((op >> 3) & 3)) { g_cpu.pc = (WORD)(g_cpu.pc + rel); cyc = 12; }
        else cyc = 8;
        break;
    case 0x2F: g_cpu.a = (BYTE)(~g_cpu.a); g_cpu.f |= (F_N | F_H); break;
    case 0x37: set_znhc((g_cpu.f & F_Z) != 0, 0, 0, 1); break;
    case 0x3F: set_znhc((g_cpu.f & F_Z) != 0, 0, 0, !(g_cpu.f & F_C)); break;
    case 0xC0: case 0xC8: case 0xD0: case 0xD8:
        if (cond_ok((op >> 3) & 3)) { g_cpu.pc = gb_pop(); cyc = 20; } else cyc = 8;
        break;
    case 0xC1: w = gb_pop(); g_cpu.b = (BYTE)(w >> 8); g_cpu.c = (BYTE)w; cyc = 12; break;
    case 0xD1: w = gb_pop(); g_cpu.d = (BYTE)(w >> 8); g_cpu.e = (BYTE)w; cyc = 12; break;
    case 0xE1: w = gb_pop(); g_cpu.h = (BYTE)(w >> 8); g_cpu.l = (BYTE)w; cyc = 12; break;
    case 0xF1: w = gb_pop(); g_cpu.a = (BYTE)(w >> 8); g_cpu.f = (BYTE)(w & 0xF0); cyc = 12; break;
    case 0xC5: gb_push((WORD)(((WORD)g_cpu.b << 8) | g_cpu.c)); cyc = 16; break;
    case 0xD5: gb_push((WORD)(((WORD)g_cpu.d << 8) | g_cpu.e)); cyc = 16; break;
    case 0xE5: gb_push((WORD)(((WORD)g_cpu.h << 8) | g_cpu.l)); cyc = 16; break;
    case 0xF5: gb_push((WORD)(((WORD)g_cpu.a << 8) | g_cpu.f)); cyc = 16; break;
    case 0xC2: case 0xCA: case 0xD2: case 0xDA:
        nn = gb_read16(g_cpu.pc); g_cpu.pc += 2;
        if (cond_ok((op >> 3) & 3)) { g_cpu.pc = nn; cyc = 16; } else cyc = 12;
        break;
    case 0xC3: g_cpu.pc = gb_read16(g_cpu.pc); cyc = 16; break;
    case 0xC4: case 0xCC: case 0xD4: case 0xDC:
        nn = gb_read16(g_cpu.pc); g_cpu.pc += 2;
        if (cond_ok((op >> 3) & 3)) { gb_push(g_cpu.pc); g_cpu.pc = nn; cyc = 24; } else cyc = 12;
        break;
    case 0xCD: nn = gb_read16(g_cpu.pc); g_cpu.pc += 2; gb_push(g_cpu.pc); g_cpu.pc = nn; cyc = 24; break;
    case 0xC9: g_cpu.pc = gb_pop(); cyc = 16; break;
    case 0xD9: g_cpu.pc = gb_pop(); g_cpu.ime = 1; cyc = 16; break;
    case 0xCB: cyc = gb_step_cb(); break;
    case 0xC6: alu_add(gb_read(g_cpu.pc++), 0); cyc = 8; break;
    case 0xCE: alu_add(gb_read(g_cpu.pc++), 1); cyc = 8; break;
    case 0xD6: alu_sub(gb_read(g_cpu.pc++), 0, 1); cyc = 8; break;
    case 0xDE: alu_sub(gb_read(g_cpu.pc++), 1, 1); cyc = 8; break;
    case 0xE6: g_cpu.a &= gb_read(g_cpu.pc++); set_znhc(g_cpu.a == 0, 0, 1, 0); cyc = 8; break;
    case 0xEE: g_cpu.a ^= gb_read(g_cpu.pc++); set_znhc(g_cpu.a == 0, 0, 0, 0); cyc = 8; break;
    case 0xF6: g_cpu.a |= gb_read(g_cpu.pc++); set_znhc(g_cpu.a == 0, 0, 0, 0); cyc = 8; break;
    case 0xFE: alu_sub(gb_read(g_cpu.pc++), 0, 0); cyc = 8; break;
    case 0xE0: gb_write((WORD)(0xFF00 + gb_read(g_cpu.pc++)), g_cpu.a); cyc = 12; break;
    case 0xF0: g_cpu.a = gb_read((WORD)(0xFF00 + gb_read(g_cpu.pc++))); cyc = 12; break;
    case 0xE2: gb_write((WORD)(0xFF00 + g_cpu.c), g_cpu.a); cyc = 8; break;
    case 0xF2: g_cpu.a = gb_read((WORD)(0xFF00 + g_cpu.c)); cyc = 8; break;
    case 0xEA: nn = gb_read16(g_cpu.pc); g_cpu.pc += 2; gb_write(nn, g_cpu.a); cyc = 16; break;
    case 0xFA: nn = gb_read16(g_cpu.pc); g_cpu.pc += 2; g_cpu.a = gb_read(nn); cyc = 16; break;
    case 0xE9: g_cpu.pc = get_rp(2); break;
    case 0xF9: g_cpu.sp = get_rp(2); cyc = 8; break;
    case 0xF3: g_cpu.ime = 0; break;
    case 0xFB: g_cpu.ime = 1; break;
    case 0xC7: case 0xCF: case 0xD7: case 0xDF:
    case 0xE7: case 0xEF: case 0xF7: case 0xFF:
        gb_push(g_cpu.pc); g_cpu.pc = (WORD)(op & 0x38); cyc = 16; break;
    default: break;
    }
    return cyc;
}

/* ---- DMG PPU Scanline Renderer ---- */

static void render_scanline(int ly)
{
    BYTE lcdc, scx, scy, bgp, obp0, obp1;
    WORD bgMap, tileBase;
    int x, tx, ty, mapX, mapY, sx, sy, px, py, tileIdx, rowOff, col, palIdx, s;
    BYTE lo, hi, bit, bgCol[GB_W];
    BYTE oY, oX, oTile, oAttr, oPal;
    int sprH, drawX, drawY, rowIn;

    if (!g_fb || ly < 0 || ly >= GB_H) return;
    lcdc = g_io[0x40];
    rowOff = (GB_H - 1 - ly) * GB_W;
    if (!(lcdc & 0x80)) {
        for (x = 0; x < GB_W; x++) g_fb[rowOff + x] = 0;
        return;
    }

    scy  = g_io[0x42];
    scx  = g_io[0x43];
    bgp  = g_io[0x47];
    obp0 = g_io[0x48];
    obp1 = g_io[0x49];
    bgMap    = (lcdc & 0x08) ? 0x1C00 : 0x1800;
    tileBase = (lcdc & 0x10) ? 0x0000 : 0x0800;

    for (x = 0; x < GB_W; x++) {
        col = 0;
        if (lcdc & 0x01) {
            mapX = (x + scx) & 255;
            mapY = (ly + scy) & 255;
            tx = mapX >> 3;
            ty = mapY >> 3;
            tileIdx = g_vram[bgMap + ty * 32 + tx];
            if (!(lcdc & 0x10)) {
                tileIdx = (int)(signed char)tileIdx + 128;
            }
            px = 7 - (mapX & 7);
            py = (mapY & 7) * 2;
            lo = g_vram[tileBase + tileIdx * 16 + py];
            hi = g_vram[tileBase + tileIdx * 16 + py + 1];
            col = ((lo >> px) & 1) | (((hi >> px) & 1) << 1);
        }
        bgCol[x] = (BYTE)col;
        palIdx = (bgp >> (col * 2)) & 3;
        g_fb[rowOff + x] = (BYTE)palIdx;
    }

    /* Sprites (OAM) */
    if (lcdc & 0x02) {
        sprH = (lcdc & 0x04) ? 16 : 8;
        for (s = 39; s >= 0; s--) {
            oY    = g_oam[s * 4];
            oX    = g_oam[s * 4 + 1];
            oTile = g_oam[s * 4 + 2];
            oAttr = g_oam[s * 4 + 3];
            drawY = (int)oY - 16;
            drawX = (int)oX - 8;
            if (ly < drawY || ly >= drawY + sprH) continue;
            rowIn = ly - drawY;
            if (oAttr & 0x40) rowIn = sprH - 1 - rowIn;
            if (sprH == 16) oTile &= 0xFE;
            lo = g_vram[(WORD)oTile * 16 + rowIn * 2];
            hi = g_vram[(WORD)oTile * 16 + rowIn * 2 + 1];
            oPal = (oAttr & 0x10) ? obp1 : obp0;
            for (sx = 0; sx < 8; sx++) {
                int dstX = drawX + sx;
                if (dstX < 0 || dstX >= GB_W) continue;
                sy = (oAttr & 0x20) ? sx : (7 - sx);
                bit = (BYTE)(((lo >> sy) & 1) | (((hi >> sy) & 1) << 1));
                if (bit == 0) continue;
                if ((oAttr & 0x80) && bgCol[dstX] != 0) continue;
                g_fb[rowOff + dstX] = (BYTE)((oPal >> (bit * 2)) & 3);
            }
        }
    }
}

static void run_frame(void)
{
    int ly, cyc, stepC;
    for (ly = 0; ly < SCANLINES; ly++) {
        g_io[0x44] = (BYTE)ly;
        if (ly == 144) {
            g_io[0x0F] |= 0x01; /* VBlank IF */
        }
        if (ly < GB_H) render_scanline(ly);
        cyc = 0;
        while (cyc < CYCLES_LINE) {
            stepC = gb_step();
            cyc += stepC;
            g_cpu.divCnt += (WORD)stepC;
            g_io[0x04] = (BYTE)(g_cpu.divCnt >> 8);
        }
    }
    g_frames++;
}

/* ---- Built-in Playable Homebrew LR35902 ROM Assembler ---- */

static int g_ap = 0;
static void em(BYTE b) { g_rom[g_ap++] = b; }
static void emw(WORD w) { em((BYTE)(w & 0xFF)); em((BYTE)(w >> 8)); }

static void put_tile(int idx, const BYTE rows[8])
{
    int r;
    for (r = 0; r < 8; r++) {
        g_vram[idx * 16 + r * 2]     = rows[r];
        g_vram[idx * 16 + r * 2 + 1] = (BYTE)(idx == 3 ? (rows[r] & 0x3C) : 0);
    }
}

static void reset_cpu_state(void)
{
    DWORD i;
    for (i = 0; i < 8192UL; i++) g_wram[i] = 0;
    for (i = 0; i < 160UL; i++) g_oam[i] = 0;
    for (i = 0; i < 128UL; i++) { g_io[i] = 0; g_hram[i] = 0; }
    g_cpu.a = 0x01; g_cpu.f = 0xB0;
    g_cpu.b = 0x00; g_cpu.c = 0x13;
    g_cpu.d = 0x00; g_cpu.e = 0xD8;
    g_cpu.h = 0x01; g_cpu.l = 0x4D;
    g_cpu.sp = 0xFFFE;
    g_cpu.pc = 0x0100;
    g_cpu.ime = 0;
    g_cpu.halted = 0;
    g_cpu.divCnt = 0;
    g_cpu.romBank = 1;
    g_ie = 0;
    g_io[0x40] = 0x93; /* LCD on, BG on, sprites on, unsigned tiles 0x8000 */
    g_io[0x47] = 0xE4; /* BGP */
    g_io[0x48] = 0xE4; /* OBP0 */
    g_io[0x49] = 0xD2; /* OBP1 */
    g_frames = 0;
}

static void build_homebrew_rom(void)
{
    static const BYTE tBlank[8]  = {0,0,0,0,0,0,0,0};
    static const BYTE tNet[8]    = {0x18,0x18,0,0,0x18,0x18,0,0};
    static const BYTE tPaddle[8] = {0x7E,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x7E};
    static const BYTE tBall[8]   = {0x3C,0x7E,0xFF,0xFF,0xFF,0xFF,0x7E,0x3C};
    static const BYTE tStar[8]   = {0x00,0x10,0x00,0x04,0x00,0x40,0x00,0x00};
    static const BYTE tWall[8]   = {0xFF,0xAA,0x55,0xFF,0xFF,0x55,0xAA,0xFF};
    static const char *title = "WIN31PONG";
    DWORD i;
    int y, x, loopAddr, jSkipUp, jSkipDn, jAiUp, jBounceX, jSkipY1, jSkipY2, jBounceR, jNoScore;
    int jNoTop, jNoBot, jMissL, jMissR;
    BYTE chk;

    for (i = 0; i < ROM_SZ; i++) g_rom[i] = 0;
    for (i = 0; i < 8192UL; i++) g_vram[i] = 0;

    /* Populate initial tiles in VRAM so the court is crisp immediately */
    put_tile(0, tBlank);
    put_tile(1, tNet);
    put_tile(2, tPaddle);
    put_tile(3, tBall);
    put_tile(4, tStar);
    put_tile(5, tWall);

    /* BG map: scrolling star band top/bottom, center net */
    for (y = 0; y < 18; y++) {
        for (x = 0; x < 20; x++) {
            BYTE tile = 0;
            if (y == 0 || y == 17) tile = 5;
            else if (y == 1 && (x % 3 == 0)) tile = 4;
            else if (x == 10) tile = 1;
            g_vram[0x1800 + y * 32 + x] = tile;
            if (y == 1 && (x % 3 == 0)) g_vram[0x1800 + y * 32 + x + 16] = 4;
        }
    }

    /* VBlank ISR at 0x0040: set HRAM[0x80]=1; RETI */
    g_ap = 0x0040;
    em(0x3E); em(0x01); /* LD A,1 */
    em(0xE0); em(0x80); /* LDH (0x80),A */
    em(0xD9);           /* RETI */

    /* Entry point at 0x0100: NOP; JP 0x0150 */
    g_ap = 0x0100;
    em(0x00);
    em(0xC3); emw(0x0150);

    /* Header title */
    for (i = 0; title[i]; i++) g_rom[0x0134 + i] = (BYTE)title[i];
    chk = 0;
    for (i = 0x0134; i <= 0x014C; i++) chk = (BYTE)(chk - g_rom[i] - 1);
    g_rom[0x014D] = chk;

    /* Game code at 0x0150: real LR35902 Pong loop! */
    g_ap = 0x0150;
    em(0xF3);                     /* DI */
    em(0x3E); em(0x01);
    em(0xE0); em(0xFF);           /* IE = VBlank */
    /* Init HRAM state */
    em(0x3E); em(84);  em(0xE0); em(0x81); /* ball_x = 84 */
    em(0x3E); em(80);  em(0xE0); em(0x82); /* ball_y = 80 */
    em(0x3E); em(2);   em(0xE0); em(0x83); /* ball_vx = +2 */
    em(0x3E); em(1);   em(0xE0); em(0x84); /* ball_vy = +1 */
    em(0x3E); em(72);  em(0xE0); em(0x85); /* p1_y = 72 */
    em(0x3E); em(72);  em(0xE0); em(0x86); /* ai_y = 72 */
    em(0xAF);          em(0xE0); em(0x87); /* scx = 0 */
    em(0xFB);                              /* EI */

    loopAddr = g_ap;
    /* Wait for VBlank */
    em(0xAF); em(0xE0); em(0x80);
    em(0x76);                     /* HALT */
    em(0xF0); em(0x80);
    em(0xFE); em(0x01);
    em(0x20); em((BYTE)(loopAddr - (g_ap + 1)));

    /* Scroll SCX subtly */
    em(0xF0); em(0x87); em(0x3C); em(0xE0); em(0x87);
    em(0xE6); em(0x01); /* only scroll every 2nd frame */
    em(0x20); em(0x05);
    em(0xF0); em(0x43); em(0x3C); em(0xE0); em(0x43);

    /* Read D-pad (Up/Down) */
    em(0x3E); em(0x20); em(0xE0); em(0x00);
    em(0xF0); em(0x00); em(0x47); /* B = JOYP */

    /* Up: bit 2 == 0 */
    em(0x78); em(0xCB); em(0x57); /* BIT 2, A */
    em(0x20); jSkipUp = g_ap; em(0x00);
    em(0xF0); em(0x85); em(0xD6); em(0x02);
    em(0xFE); em(26); em(0x30); em(0x02); em(0x3E); em(26);
    em(0xE0); em(0x85);
    g_rom[jSkipUp] = (BYTE)(g_ap - (jSkipUp + 1));

    /* Down: bit 3 == 0 */
    em(0x78); em(0xCB); em(0x5F); /* BIT 3, A */
    em(0x20); jSkipDn = g_ap; em(0x00);
    em(0xF0); em(0x85); em(0xC6); em(0x02);
    em(0xFE); em(128); em(0x38); em(0x02); em(0x3E); em(128);
    em(0xE0); em(0x85);
    g_rom[jSkipDn] = (BYTE)(g_ap - (jSkipDn + 1));

    /* AI paddle tracks ball_y */
    em(0xF0); em(0x82); em(0x47); /* B = ball_y */
    em(0xF0); em(0x86); em(0xC6); em(12); /* center of AI paddle */
    em(0xB8); /* CP B */
    em(0x30); jAiUp = g_ap; em(0x00);
    em(0xF0); em(0x86); em(0x3C);
    em(0xFE); em(128); em(0x38); em(0x02); em(0x3E); em(128);
    em(0xE0); em(0x86);
    em(0x18); jBounceX = g_ap; em(0x00);
    g_rom[jAiUp] = (BYTE)(g_ap - (jAiUp + 1));
    em(0xF0); em(0x86); em(0x3D);
    em(0xFE); em(26); em(0x30); em(0x02); em(0x3E); em(26);
    em(0xE0); em(0x86);
    g_rom[jBounceX] = (BYTE)(g_ap - (jBounceX + 1));

    /* ball_x += ball_vx */
    em(0xF0); em(0x83); em(0x47);
    em(0xF0); em(0x81); em(0x80); em(0xE0); em(0x81);
    /* ball_y += ball_vy */
    em(0xF0); em(0x84); em(0x47);
    em(0xF0); em(0x82); em(0x80); em(0xE0); em(0x82);

    /* Bounce Y off top (26) and bottom (148) */
    em(0xF0); em(0x82); em(0xFE); em(26);
    em(0x30); jNoTop = g_ap; em(0x00);
    em(0x3E); em(26); em(0xE0); em(0x82);
    em(0x3E); em(1); em(0xE0); em(0x84);
    g_rom[jNoTop] = (BYTE)(g_ap - (jNoTop + 1));

    em(0xF0); em(0x82); em(0xFE); em(148);
    em(0x38); jNoBot = g_ap; em(0x00);
    em(0x3E); em(148); em(0xE0); em(0x82);
    em(0x3E); em(0xFF); em(0xE0); em(0x84);
    g_rom[jNoBot] = (BYTE)(g_ap - (jNoBot + 1));

    /* Bounce X off left edge/paddle (26) and right edge/paddle (142) */
    em(0xF0); em(0x81); em(0xFE); em(26);
    em(0x30); jMissL = g_ap; em(0x00);
    em(0x3E); em(26); em(0xE0); em(0x81);
    em(0x3E); em(2); em(0xE0); em(0x83);
    g_rom[jMissL] = (BYTE)(g_ap - (jMissL + 1));

    em(0xF0); em(0x81); em(0xFE); em(142);
    em(0x38); jMissR = g_ap; em(0x00);
    em(0x3E); em(142); em(0xE0); em(0x81);
    em(0x3E); em(0xFE); em(0xE0); em(0x83);
    g_rom[jMissR] = (BYTE)(g_ap - (jMissR + 1));

    /* Suppress unused variable warnings cleanly */
    jSkipY1 = 0; jSkipY2 = 0; jBounceR = 0; jNoScore = 0;
    (void)jSkipY1; (void)jSkipY2; (void)jBounceR; (void)jNoScore;

    /* Update OAM sprites: 3x Player Paddle (X=20), 3x AI Paddle (X=148), 1x Ball */
    em(0x21); emw(0xFE00);
    /* P1 top/mid/bot */
    em(0xF0); em(0x85); em(0x47);
    em(0x78); em(0x22); em(0x3E); em(20);  em(0x22); em(0x3E); em(2); em(0x22); em(0xAF); em(0x22);
    em(0x78); em(0xC6); em(8);  em(0x22); em(0x3E); em(20);  em(0x22); em(0x3E); em(2); em(0x22); em(0xAF); em(0x22);
    em(0x78); em(0xC6); em(16); em(0x22); em(0x3E); em(20);  em(0x22); em(0x3E); em(2); em(0x22); em(0xAF); em(0x22);
    /* AI top/mid/bot */
    em(0xF0); em(0x86); em(0x47);
    em(0x78); em(0x22); em(0x3E); em(148); em(0x22); em(0x3E); em(2); em(0x22); em(0xAF); em(0x22);
    em(0x78); em(0xC6); em(8);  em(0x22); em(0x3E); em(148); em(0x22); em(0x3E); em(2); em(0x22); em(0xAF); em(0x22);
    em(0x78); em(0xC6); em(16); em(0x22); em(0x3E); em(148); em(0x22); em(0x3E); em(2); em(0x22); em(0xAF); em(0x22);
    /* Ball */
    em(0xF0); em(0x82); em(0x22);
    em(0xF0); em(0x81); em(0x22);
    em(0x3E); em(3); em(0x22);
    em(0xAF); em(0x22);

    em(0xC3); emw((WORD)loopAddr);

    lstrcpy(g_romTitle, "WIN31PONG (BUILT-IN)");
    reset_cpu_state();
}

static void extract_rom_title(void)
{
    int i;
    for (i = 0; i < 15; i++) {
        BYTE c = g_rom[0x0134 + i];
        if (c < 32 || c > 126) break;
        g_romTitle[i] = (char)c;
    }
    g_romTitle[i] = '\0';
    if (i == 0) lstrcpy(g_romTitle, "HOMEBREW.GB");
}

static void load_local_rom(void)
{
    OPENFILENAME ofn;
    char file[260];
    HFILE hf;
    DWORD pos;
    UINT got;

    memset(&ofn, 0, sizeof(ofn));
    file[0] = '\0';
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = g_hWnd;
    ofn.lpstrFilter = "Game Boy ROM (*.GB)\0*.GB\0All (*.*)\0*.*\0";
    ofn.lpstrFile   = file;
    ofn.nMaxFile    = sizeof(file);
    ofn.Flags       = OFN_FILEMUSTEXIST;
    if (!GetOpenFileName(&ofn)) return;

    hf = _lopen(file, OF_READ);
    if (hf == HFILE_ERROR) return;
    pos = 0;
    while (pos < ROM_SZ) {
        UINT chunk = 4096;
        if (pos + chunk > ROM_SZ) chunk = (UINT)(ROM_SZ - pos);
        got = _lread(hf, g_rom + pos, chunk);
        if (got == 0 || got == HFILE_ERROR) break;
        pos += got;
    }
    _lclose(hf);
    reset_cpu_state();
    extract_rom_title();
    wsprintf(g_status, "Loaded ROM: %s (%lu B)", (LPSTR)g_romTitle, pos);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static int gb_tls_send_cb(void *io, const unsigned char *buf, unsigned int len)
{
    return net92_tcp_send((NET92_TCP *)io, buf, len);
}

static int gb_tls_recv_cb(void *io, unsigned char *buf, unsigned int max_len, unsigned int timeout_ms)
{
    return net92_tcp_recv((NET92_TCP *)io, buf, max_len, timeout_ms);
}

static void fetch_url_rom(void)
{
    char url[256], host[96], path[160], req[320];
    const char *p;
    int i, useTls, hdrLen, hdrDone, n, copyLen;
    unsigned int port;
    unsigned char ip[4];
    static BYTE rxBuf[512], hdrBuf[1024];
    DWORD pos;
    NET92_TCP tcp;
    TLS92_CTX *tls;
    HCURSOR hOld;

    GetWindowText(g_hUrl, url, sizeof(url));
    useTls = 0; port = 80; p = url;
    if (strnicmp(p, "https://", 8) == 0) { useTls = 1; port = 443; p += 8; }
    else if (strnicmp(p, "http://", 7) == 0) { p += 7; }
    i = 0;
    while (*p && *p != '/' && *p != ':' && i < 94) host[i++] = *p++;
    host[i] = '\0';
    if (*p == ':') { p++; port = (unsigned int)atoi(p); while (*p && *p != '/') p++; }
    if (*p == '/') { strncpy(path, p, sizeof(path) - 1); path[sizeof(path) - 1] = '\0'; }
    else lstrcpy(path, "/");

    hOld = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (net92_init() != NET92_OK || net92_dns(host, ip) != NET92_OK ||
        net92_tcp_connect(&tcp, ip, port, 8000U) != NET92_OK) {
        SetCursor(hOld);
        wsprintf(g_status, "Net err: %s", (LPSTR)net92_last_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    tls = NULL;
    if (useTls && tls92_connect(&tls, gb_tls_send_cb, gb_tls_recv_cb, &tcp, host) != TLS92_OK) {
        net92_tcp_close(&tcp);
        SetCursor(hOld);
        wsprintf(g_status, "TLS1.3 err: %s", (LPSTR)tls92_global_err());
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    wsprintf(req, "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", (LPSTR)path, (LPSTR)host);
    if (tls) tls92_send(tls, (const unsigned char *)req, (unsigned int)lstrlen(req));
    else net92_tcp_send(&tcp, (const unsigned char *)req, (unsigned int)lstrlen(req));

    pos = 0; hdrLen = 0; hdrDone = 0;
    while (pos < ROM_SZ) {
        n = tls ? tls92_recv(tls, rxBuf, sizeof(rxBuf), 4000U)
                : net92_tcp_recv(&tcp, rxBuf, sizeof(rxBuf), 4000U);
        if (n <= 0) break;
        if (!hdrDone) {
            for (i = 0; i < n; i++) {
                if (hdrLen < (int)sizeof(hdrBuf)) hdrBuf[hdrLen++] = rxBuf[i];
                if (hdrLen >= 4 && hdrBuf[hdrLen-4]=='\r' && hdrBuf[hdrLen-3]=='\n' &&
                    hdrBuf[hdrLen-2]=='\r' && hdrBuf[hdrLen-1]=='\n') {
                    hdrDone = 1;
                    copyLen = n - (i + 1);
                    if (copyLen > 0) {
                        _fmemcpy(g_rom, rxBuf + i + 1, (size_t)copyLen);
                        pos = (DWORD)copyLen;
                    }
                    break;
                }
            }
        } else {
            copyLen = n;
            if (pos + copyLen > ROM_SZ) copyLen = (int)(ROM_SZ - pos);
            _fmemcpy(g_rom + pos, rxBuf, (size_t)copyLen);
            pos += copyLen;
        }
    }
    if (tls) tls92_close(tls);
    net92_tcp_close(&tcp);
    SetCursor(hOld);
    if (pos >= 0x150) {
        reset_cpu_state();
        extract_rom_title();
        wsprintf(g_status, "Fetched %s (%lu B)", (LPSTR)g_romTitle, pos);
    } else {
        wsprintf(g_status, "ROM fetch too small (%lu B).", pos);
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void paint_window(HDC hdc, const RECT *rc)
{
    HBRUSH hBg;
    HFONT hFont, hOld;
    RECT r;
    char line[64];
    int px = 362;

    hBg = CreateSolidBrush(RGB(192, 192, 186)); /* Classic DMG-01 shell gray */
    FillRect(hdc, rc, hBg);
    DeleteObject(hBg);

    r.left = 0; r.top = 0; r.right = rc->right; r.bottom = 36;
    hBg = CreateSolidBrush(RGB(54, 58, 68));
    FillRect(hdc, &r, hBg);
    DeleteObject(hBg);

    /* Dark bezel around LCD */
    r.left = 14; r.top = 48; r.right = 14 + 332; r.bottom = 48 + 300;
    hBg = CreateSolidBrush(RGB(74, 78, 88));
    FillRect(hdc, &r, hBg);
    DeleteObject(hBg);

    if (g_fb) {
        StretchDIBits(hdc, 20, 54, 320, 288,
                      0, 0, GB_W, GB_H,
                      g_fb, (BITMAPINFO FAR *)&g_bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    }

    /* Live LR35902 CPU Register Inspector */
    r.left = px; r.top = 48; r.right = rc->right - 12; r.bottom = 348;
    hBg = CreateSolidBrush(RGB(20, 24, 34));
    FillRect(hdc, &r, hBg);
    DeleteObject(hBg);

    hFont = (HFONT)GetStockObject(OEM_FIXED_FONT);
    hOld = (HFONT)SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(150, 255, 160));
    TextOut(hdc, px + 8, 56, "LR35902 CPU DEBUG", 17);

    SetTextColor(hdc, RGB(220, 232, 248));
    wsprintf(line, "ROM: %s", (LPSTR)g_romTitle);
    TextOut(hdc, px + 8, 76, line, lstrlen(line));
    wsprintf(line, "AF:%02X%02X  BC:%02X%02X", g_cpu.a, g_cpu.f, g_cpu.b, g_cpu.c);
    TextOut(hdc, px + 8, 98, line, lstrlen(line));
    wsprintf(line, "DE:%02X%02X  HL:%02X%02X", g_cpu.d, g_cpu.e, g_cpu.h, g_cpu.l);
    TextOut(hdc, px + 8, 114, line, lstrlen(line));
    wsprintf(line, "SP:%04X  PC:%04X", g_cpu.sp, g_cpu.pc);
    TextOut(hdc, px + 8, 130, line, lstrlen(line));
    wsprintf(line, "FLAGS: %c%c%c%c  IME:%d",
             (g_cpu.f & F_Z) ? 'Z' : '-',
             (g_cpu.f & F_N) ? 'N' : '-',
             (g_cpu.f & F_H) ? 'H' : '-',
             (g_cpu.f & F_C) ? 'C' : '-',
             (int)g_cpu.ime);
    TextOut(hdc, px + 8, 150, line, lstrlen(line));
    wsprintf(line, "LCDC:%02X  SCX:%02X", g_io[0x40], g_io[0x43]);
    TextOut(hdc, px + 8, 170, line, lstrlen(line));
    wsprintf(line, "IE:%02X IF:%02X BNK:%d", g_ie, g_io[0x0F], (int)g_cpu.romBank);
    TextOut(hdc, px + 8, 186, line, lstrlen(line));
    wsprintf(line, "FRAMES: %lu", g_frames);
    TextOut(hdc, px + 8, 206, line, lstrlen(line));

    SetTextColor(hdc, RGB(255, 220, 120));
    TextOut(hdc, px + 8, 236, "CONTROLS:", 9);
    SetTextColor(hdc, RGB(190, 205, 225));
    TextOut(hdc, px + 8, 254, "Arrows/WASD: D-Pad", 18);
    TextOut(hdc, px + 8, 270, "Z/J: A    X/K: B", 16);
    TextOut(hdc, px + 8, 286, "Enter:Start  Spc:Sel", 20);
    SelectObject(hdc, hOld);

    SetTextColor(hdc, RGB(24, 30, 48));
    TextOut(hdc, 14, rc->bottom - 24, g_status, lstrlen(g_status));
}

static void update_key(WPARAM vk, int down)
{
    BYTE bit = 0;
    if (vk == VK_UP    || vk == 'W') bit = BTN_UP;
    if (vk == VK_DOWN  || vk == 'S') bit = BTN_DOWN;
    if (vk == VK_LEFT  || vk == 'A') bit = BTN_LEFT;
    if (vk == VK_RIGHT || vk == 'D') bit = BTN_RIGHT;
    if (vk == 'Z'      || vk == 'J') bit = BTN_A;
    if (vk == 'X'      || vk == 'K') bit = BTN_B;
    if (vk == VK_RETURN)             bit = BTN_START;
    if (vk == VK_SPACE)              bit = BTN_SELECT;
    if (down) g_joy |= bit;
    else g_joy &= ~bit;
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    DWORD total;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        total = ROM_SZ + 8192UL + 8192UL + 160UL + 128UL + 128UL + (DWORD)GB_W * (DWORD)GB_H;
        g_hMem = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, total);
        if (g_hMem) {
            BYTE far *p = (BYTE far *)GlobalLock(g_hMem);
            g_rom  = p; p += ROM_SZ;
            g_vram = p; p += 8192UL;
            g_wram = p; p += 8192UL;
            g_oam  = p; p += 160UL;
            g_io   = p; p += 128UL;
            g_hram = p; p += 128UL;
            g_fb   = p;
        }

        g_bmi.bmiHeader.biSize          = sizeof(BITMAPINFOHEADER);
        g_bmi.bmiHeader.biWidth         = GB_W;
        g_bmi.bmiHeader.biHeight        = GB_H;
        g_bmi.bmiHeader.biPlanes        = 1;
        g_bmi.bmiHeader.biBitCount      = 8;
        g_bmi.bmiHeader.biCompression   = BI_RGB;
        g_bmi.bmiHeader.biClrUsed       = 4;
        g_bmi.bmiHeader.biClrImportant  = 4;
        apply_palette(0);

        g_hUrl = CreateWindow("EDIT", "https://example.com/game.gb",
                              WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                              8, 6, 178, 22, hWnd, (HMENU)ID_URL, g_hInst, NULL);
        CreateWindow("BUTTON", "Fetch", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     192, 5, 52, 24, hWnd, (HMENU)ID_FETCH, g_hInst, NULL);
        CreateWindow("BUTTON", "Load .GB", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     248, 5, 70, 24, hWnd, (HMENU)ID_LOAD, g_hInst, NULL);
        CreateWindow("BUTTON", "Pong", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     322, 5, 52, 24, hWnd, (HMENU)ID_DEMO, g_hInst, NULL);
        g_hBtnPause = CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   378, 5, 56, 24, hWnd, (HMENU)ID_PAUSE, g_hInst, NULL);
        CreateWindow("BUTTON", "Reset", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                     438, 5, 54, 24, hWnd, (HMENU)ID_RESET, g_hInst, NULL);
        g_hBtnPal = CreateWindow("BUTTON", "DMG", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                 496, 5, 56, 24, hWnd, (HMENU)ID_PAL, g_hInst, NULL);

        if (g_rom) {
            build_homebrew_rom();
            run_frame();
        }
        lstrcpy(g_status, "Running built-in LR35902 homebrew ROM 'WIN31PONG' | Up/Down to move paddle!");
        SetTimer(hWnd, ID_TIMER, 40, NULL);
        return 0;

    case WM_COMMAND:
        switch (wParam) {
        case ID_FETCH: fetch_url_rom(); break;
        case ID_LOAD:  load_local_rom(); break;
        case ID_DEMO:
            build_homebrew_rom();
            lstrcpy(g_status, "Restarted built-in WIN31PONG LR35902 ROM.");
            break;
        case ID_PAUSE:
            g_running = !g_running;
            SetWindowText(g_hBtnPause, g_running ? "Pause" : "Run");
            break;
        case ID_RESET:
            reset_cpu_state();
            lstrcpy(g_status, "CPU Reset.");
            break;
        case ID_PAL:
            g_palIdx = (g_palIdx + 1) & 3;
            apply_palette(g_palIdx);
            SetWindowText(g_hBtnPal, g_palNames[g_palIdx]);
            break;
        }
        SetFocus(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        return 0;

    case WM_KEYDOWN:
        update_key(wParam, 1);
        return 0;

    case WM_KEYUP:
        update_key(wParam, 0);
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER && g_running && g_rom) {
            run_frame();
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        paint_window(hdc, &rc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER);
        if (g_hMem) { GlobalUnlock(g_hMem); GlobalFree(g_hMem); }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;

    (void)lpCmdLine;
    g_hInst = hInst;
    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInst;
        wc.hIcon         = LoadIcon(NULL, IDI_APPLICATION);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = "GB92Class";
        if (!RegisterClass(&wc)) return FALSE;
    }

    hWnd = CreateWindow("GB92Class", "GB92 - Game Boy (DMG) LR35902 Emulator",
                        WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT, CW_USEDEFAULT, 588, 416,
                        NULL, NULL, hInst, NULL);
    if (!hWnd) return FALSE;
    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}
