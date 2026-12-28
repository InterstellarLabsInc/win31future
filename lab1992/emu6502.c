#include <windows.h>
#include <stdio.h>
#include <string.h>

/* EMU6502.EXE - Mini MOS 6502 CPU Stepper & 32x32 Memory-Mapped Display */

#define ID_BTN_STEP    101
#define ID_BTN_RUN     102
#define ID_BTN_RESET   103
#define ID_BTN_STEP32  104
#define ID_TIMER_CPU   201

#define MEM_SIZE       4096
#define FB_BASE        0x0200
#define PROG_BASE      0x0600
#define FB_W           32
#define FB_H           32

#define FLAG_C  0x01
#define FLAG_Z  0x02
#define FLAG_I  0x04
#define FLAG_D  0x08
#define FLAG_B  0x10
#define FLAG_U  0x20
#define FLAG_V  0x40
#define FLAG_N  0x80

static HINSTANCE g_hInst = NULL;
static HWND g_hWnd = NULL;
static HWND g_hBtnRun = NULL;

static unsigned char g_mem[MEM_SIZE];
static unsigned char g_dib_bits[FB_W * FB_H];

static struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[16];
} g_bmi;

static unsigned char g_a = 0, g_x = 0, g_y = 0, g_sp = 0xFF, g_p = 0x24;
static WORD g_pc = PROG_BASE;
static DWORD g_cycles = 0;
static DWORD g_ops = 0;
static int g_running = 1;
static int g_halted = 0;

/* Preloaded 6502 diagonal neon wave program at $0600:
 * Writes (col + row + phase) & 0x0F into 32x32 framebuffer at $0200..$05FF. */
static unsigned char g_demo_rom[] = {
    0xA9, 0x00,       /* 0600: LDA #$00      */
    0x85, 0x00,       /* 0602: STA $00       */
    0xA9, 0x02,       /* 0604: LDA #$02      */
    0x85, 0x01,       /* 0606: STA $01       */
    0xA9, 0x00,       /* 0608: LDA #$00      */
    0x85, 0x02,       /* 060A: STA $02       */
    0xA0, 0x00,       /* 060C: LDY #$00      */
    0x98,             /* 060E: TYA           */
    0x18,             /* 060F: CLC           */
    0x65, 0x02,       /* 0610: ADC $02       */
    0x18,             /* 0612: CLC           */
    0x65, 0x04,       /* 0613: ADC $04       */
    0x29, 0x0F,       /* 0615: AND #$0F      */
    0x91, 0x00,       /* 0617: STA ($00),Y   */
    0xC8,             /* 0619: INY           */
    0xC0, 0x20,       /* 061A: CPY #$20      */
    0xD0, 0xF0,       /* 061C: BNE $060E     */
    0xA5, 0x00,       /* 061E: LDA $00       */
    0x18,             /* 0620: CLC           */
    0x69, 0x20,       /* 0621: ADC #$20      */
    0x85, 0x00,       /* 0623: STA $00       */
    0x90, 0x02,       /* 0625: BCC $0629     */
    0xE6, 0x01,       /* 0627: INC $01       */
    0xE6, 0x02,       /* 0629: INC $02       */
    0xA5, 0x02,       /* 062B: LDA $02       */
    0xC9, 0x20,       /* 062D: CMP #$20      */
    0xD0, 0xDB,       /* 062F: BNE $060C     */
    0xE6, 0x04,       /* 0631: INC $04       */
    0x4C, 0x00, 0x06  /* 0633: JMP $0600     */
};

static void init_palette(void)
{
    static unsigned char rgb[16][3] = {
        {   8,   8,  20 }, {   0,  48, 160 }, {   0, 128, 255 }, {   0, 220, 255 },
        {   0, 255, 160 }, {  48, 255,  64 }, { 190, 255,   0 }, { 255, 220,   0 },
        { 255, 128,   0 }, { 255,  32,  64 }, { 255,   0, 180 }, { 190,   0, 255 },
        {  96,  32, 255 }, {  32,  96, 255 }, {   0, 255, 255 }, { 255, 255, 255 }
    };
    int i;

    g_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    g_bmi.bmiHeader.biWidth = FB_W;
    g_bmi.bmiHeader.biHeight = FB_H; /* positive = bottom-up DIB */
    g_bmi.bmiHeader.biPlanes = 1;
    g_bmi.bmiHeader.biBitCount = 8;
    g_bmi.bmiHeader.biCompression = BI_RGB;
    g_bmi.bmiHeader.biSizeImage = FB_W * FB_H;
    g_bmi.bmiHeader.biXPelsPerMeter = 0;
    g_bmi.bmiHeader.biYPelsPerMeter = 0;
    g_bmi.bmiHeader.biClrUsed = 16;
    g_bmi.bmiHeader.biClrImportant = 16;

    for (i = 0; i < 16; i++) {
        g_bmi.bmiColors[i].rgbRed = rgb[i][0];
        g_bmi.bmiColors[i].rgbGreen = rgb[i][1];
        g_bmi.bmiColors[i].rgbBlue = rgb[i][2];
        g_bmi.bmiColors[i].rgbReserved = 0;
    }
}

static unsigned char mem_rd(WORD addr)
{
    return g_mem[addr & (MEM_SIZE - 1)];
}

static void mem_wr(WORD addr, unsigned char v)
{
    g_mem[addr & (MEM_SIZE - 1)] = v;
}

static void set_nz(unsigned char v)
{
    if (v == 0) g_p |= FLAG_Z;
    else g_p &= (unsigned char)(~FLAG_Z);
    if (v & 0x80) g_p |= FLAG_N;
    else g_p &= (unsigned char)(~FLAG_N);
}

static void do_adc(unsigned char val)
{
    unsigned int sum;
    unsigned int c;
    c = (g_p & FLAG_C) ? 1 : 0;
    sum = (unsigned int)g_a + (unsigned int)val + c;
    if (sum > 255) g_p |= FLAG_C;
    else g_p &= (unsigned char)(~FLAG_C);
    if ((~(g_a ^ val) & (g_a ^ (unsigned char)sum)) & 0x80) g_p |= FLAG_V;
    else g_p &= (unsigned char)(~FLAG_V);
    g_a = (unsigned char)(sum & 0xFF);
    set_nz(g_a);
}

static void do_sbc(unsigned char val)
{
    do_adc((unsigned char)(val ^ 0xFF));
}

static void do_cmp(unsigned char reg, unsigned char val)
{
    unsigned char diff;
    if (reg >= val) g_p |= FLAG_C;
    else g_p &= (unsigned char)(~FLAG_C);
    diff = (unsigned char)(reg - val);
    set_nz(diff);
}

static void push_b(unsigned char v)
{
    mem_wr((WORD)(0x0100 + g_sp), v);
    g_sp--;
}

static unsigned char pop_b(void)
{
    g_sp++;
    return mem_rd((WORD)(0x0100 + g_sp));
}

static void do_branch(int cond, signed char off)
{
    if (cond) {
        g_pc = (WORD)((int)g_pc + (int)off);
        g_cycles++;
    }
}

static void cpu_step(void)
{
    unsigned char op, zp, lo, hi, val;
    WORD addr;
    signed char rel;

    if (g_halted) {
        return;
    }
    op = mem_rd(g_pc++);
    g_ops++;

    switch (op) {
    case 0x00: /* BRK */
        g_halted = 1;
        g_p |= FLAG_B;
        g_cycles += 7;
        break;
    case 0xEA: /* NOP */
        g_cycles += 2;
        break;
    case 0xA9: /* LDA imm */
        g_a = mem_rd(g_pc++); set_nz(g_a); g_cycles += 2; break;
    case 0xA5: /* LDA zp */
        zp = mem_rd(g_pc++); g_a = mem_rd(zp); set_nz(g_a); g_cycles += 3; break;
    case 0xB5: /* LDA zp,X */
        zp = (unsigned char)(mem_rd(g_pc++) + g_x);
        g_a = mem_rd(zp); set_nz(g_a); g_cycles += 4; break;
    case 0xAD: /* LDA abs */
        lo = mem_rd(g_pc++); hi = mem_rd(g_pc++);
        addr = (WORD)lo | ((WORD)hi << 8);
        g_a = mem_rd(addr); set_nz(g_a); g_cycles += 4; break;
    case 0xB1: /* LDA (zp),Y */
        zp = mem_rd(g_pc++);
        addr = (WORD)mem_rd(zp) | ((WORD)mem_rd((WORD)((zp + 1) & 0xFF)) << 8);
        g_a = mem_rd((WORD)(addr + g_y)); set_nz(g_a); g_cycles += 5; break;
    case 0xA2: /* LDX imm */
        g_x = mem_rd(g_pc++); set_nz(g_x); g_cycles += 2; break;
    case 0xA6: /* LDX zp */
        zp = mem_rd(g_pc++); g_x = mem_rd(zp); set_nz(g_x); g_cycles += 3; break;
    case 0xA0: /* LDY imm */
        g_y = mem_rd(g_pc++); set_nz(g_y); g_cycles += 2; break;
    case 0xA4: /* LDY zp */
        zp = mem_rd(g_pc++); g_y = mem_rd(zp); set_nz(g_y); g_cycles += 3; break;
    case 0x85: /* STA zp */
        zp = mem_rd(g_pc++); mem_wr(zp, g_a); g_cycles += 3; break;
    case 0x95: /* STA zp,X */
        zp = (unsigned char)(mem_rd(g_pc++) + g_x);
        mem_wr(zp, g_a); g_cycles += 4; break;
    case 0x8D: /* STA abs */
        lo = mem_rd(g_pc++); hi = mem_rd(g_pc++);
        addr = (WORD)lo | ((WORD)hi << 8);
        mem_wr(addr, g_a); g_cycles += 4; break;
    case 0x91: /* STA (zp),Y */
        zp = mem_rd(g_pc++);
        addr = (WORD)mem_rd(zp) | ((WORD)mem_rd((WORD)((zp + 1) & 0xFF)) << 8);
        mem_wr((WORD)(addr + g_y), g_a); g_cycles += 6; break;
    case 0x86: /* STX zp */
        zp = mem_rd(g_pc++); mem_wr(zp, g_x); g_cycles += 3; break;
    case 0x84: /* STY zp */
        zp = mem_rd(g_pc++); mem_wr(zp, g_y); g_cycles += 3; break;
    case 0xAA: g_x = g_a; set_nz(g_x); g_cycles += 2; break; /* TAX */
    case 0xA8: g_y = g_a; set_nz(g_y); g_cycles += 2; break; /* TAY */
    case 0x8A: g_a = g_x; set_nz(g_a); g_cycles += 2; break; /* TXA */
    case 0x98: g_a = g_y; set_nz(g_a); g_cycles += 2; break; /* TYA */
    case 0xBA: g_x = g_sp; set_nz(g_x); g_cycles += 2; break; /* TSX */
    case 0x9A: g_sp = g_x; g_cycles += 2; break;              /* TXS */
    case 0xE8: g_x++; set_nz(g_x); g_cycles += 2; break;      /* INX */
    case 0xC8: g_y++; set_nz(g_y); g_cycles += 2; break;      /* INY */
    case 0xCA: g_x--; set_nz(g_x); g_cycles += 2; break;      /* DEX */
    case 0x88: g_y--; set_nz(g_y); g_cycles += 2; break;      /* DEY */
    case 0xE6: /* INC zp */
        zp = mem_rd(g_pc++); val = (unsigned char)(mem_rd(zp) + 1);
        mem_wr(zp, val); set_nz(val); g_cycles += 5; break;
    case 0xC6: /* DEC zp */
        zp = mem_rd(g_pc++); val = (unsigned char)(mem_rd(zp) - 1);
        mem_wr(zp, val); set_nz(val); g_cycles += 5; break;
    case 0x69: do_adc(mem_rd(g_pc++)); g_cycles += 2; break;  /* ADC imm */
    case 0x65: zp = mem_rd(g_pc++); do_adc(mem_rd(zp)); g_cycles += 3; break;
    case 0xE9: do_sbc(mem_rd(g_pc++)); g_cycles += 2; break;  /* SBC imm */
    case 0xE5: zp = mem_rd(g_pc++); do_sbc(mem_rd(zp)); g_cycles += 3; break;
    case 0x29: g_a &= mem_rd(g_pc++); set_nz(g_a); g_cycles += 2; break; /* AND imm */
    case 0x25: zp = mem_rd(g_pc++); g_a &= mem_rd(zp); set_nz(g_a); g_cycles += 3; break;
    case 0x09: g_a |= mem_rd(g_pc++); set_nz(g_a); g_cycles += 2; break; /* ORA imm */
    case 0x49: g_a ^= mem_rd(g_pc++); set_nz(g_a); g_cycles += 2; break; /* EOR imm */
    case 0x0A: /* ASL A */
        if (g_a & 0x80) g_p |= FLAG_C; else g_p &= (unsigned char)(~FLAG_C);
        g_a <<= 1; set_nz(g_a); g_cycles += 2; break;
    case 0x4A: /* LSR A */
        if (g_a & 0x01) g_p |= FLAG_C; else g_p &= (unsigned char)(~FLAG_C);
        g_a >>= 1; set_nz(g_a); g_cycles += 2; break;
    case 0xC9: do_cmp(g_a, mem_rd(g_pc++)); g_cycles += 2; break; /* CMP imm */
    case 0xC5: zp = mem_rd(g_pc++); do_cmp(g_a, mem_rd(zp)); g_cycles += 3; break;
    case 0xE0: do_cmp(g_x, mem_rd(g_pc++)); g_cycles += 2; break; /* CPX imm */
    case 0xC0: do_cmp(g_y, mem_rd(g_pc++)); g_cycles += 2; break; /* CPY imm */
    case 0x10: rel = (signed char)mem_rd(g_pc++); do_branch(!(g_p & FLAG_N), rel); g_cycles += 2; break;
    case 0x30: rel = (signed char)mem_rd(g_pc++); do_branch((g_p & FLAG_N) != 0, rel); g_cycles += 2; break;
    case 0x90: rel = (signed char)mem_rd(g_pc++); do_branch(!(g_p & FLAG_C), rel); g_cycles += 2; break;
    case 0xB0: rel = (signed char)mem_rd(g_pc++); do_branch((g_p & FLAG_C) != 0, rel); g_cycles += 2; break;
    case 0xD0: rel = (signed char)mem_rd(g_pc++); do_branch(!(g_p & FLAG_Z), rel); g_cycles += 2; break;
    case 0xF0: rel = (signed char)mem_rd(g_pc++); do_branch((g_p & FLAG_Z) != 0, rel); g_cycles += 2; break;
    case 0x4C: /* JMP abs */
        lo = mem_rd(g_pc++); hi = mem_rd(g_pc++);
        g_pc = (WORD)lo | ((WORD)hi << 8); g_cycles += 3; break;
    case 0x20: /* JSR abs */
        lo = mem_rd(g_pc++); hi = mem_rd(g_pc++);
        addr = (WORD)(g_pc - 1);
        push_b((unsigned char)(addr >> 8));
        push_b((unsigned char)(addr & 0xFF));
        g_pc = (WORD)lo | ((WORD)hi << 8); g_cycles += 6; break;
    case 0x60: /* RTS */
        lo = pop_b(); hi = pop_b();
        g_pc = (WORD)(((WORD)lo | ((WORD)hi << 8)) + 1); g_cycles += 6; break;
    case 0x48: push_b(g_a); g_cycles += 3; break; /* PHA */
    case 0x68: g_a = pop_b(); set_nz(g_a); g_cycles += 4; break; /* PLA */
    case 0x18: g_p &= (unsigned char)(~FLAG_C); g_cycles += 2; break; /* CLC */
    case 0x38: g_p |= FLAG_C; g_cycles += 2; break;                   /* SEC */
    case 0xD8: g_p &= (unsigned char)(~FLAG_D); g_cycles += 2; break; /* CLD */
    case 0x58: g_p &= (unsigned char)(~FLAG_I); g_cycles += 2; break; /* CLI */
    case 0x78: g_p |= FLAG_I; g_cycles += 2; break;                   /* SEI */
    default:
        g_cycles += 2;
        break;
    }
}

static void disasm_at(WORD pc, char *out)
{
    unsigned char op, b1, b2;
    op = mem_rd(pc);
    b1 = mem_rd((WORD)(pc + 1));
    b2 = mem_rd((WORD)(pc + 2));

    switch (op) {
    case 0xA9: sprintf(out, "%04X: %02X %02X    LDA #$%02X", pc, op, b1, b1); break;
    case 0xA5: sprintf(out, "%04X: %02X %02X    LDA $%02X",  pc, op, b1, b1); break;
    case 0xA0: sprintf(out, "%04X: %02X %02X    LDY #$%02X", pc, op, b1, b1); break;
    case 0x85: sprintf(out, "%04X: %02X %02X    STA $%02X",  pc, op, b1, b1); break;
    case 0x91: sprintf(out, "%04X: %02X %02X    STA ($%02X),Y", pc, op, b1, b1); break;
    case 0x65: sprintf(out, "%04X: %02X %02X    ADC $%02X",  pc, op, b1, b1); break;
    case 0x69: sprintf(out, "%04X: %02X %02X    ADC #$%02X", pc, op, b1, b1); break;
    case 0x29: sprintf(out, "%04X: %02X %02X    AND #$%02X", pc, op, b1, b1); break;
    case 0xC0: sprintf(out, "%04X: %02X %02X    CPY #$%02X", pc, op, b1, b1); break;
    case 0xC9: sprintf(out, "%04X: %02X %02X    CMP #$%02X", pc, op, b1, b1); break;
    case 0xE6: sprintf(out, "%04X: %02X %02X    INC $%02X",  pc, op, b1, b1); break;
    case 0xD0: sprintf(out, "%04X: %02X %02X    BNE $%04X",  pc, op, b1, (WORD)((int)pc + 2 + (signed char)b1)); break;
    case 0x90: sprintf(out, "%04X: %02X %02X    BCC $%04X",  pc, op, b1, (WORD)((int)pc + 2 + (signed char)b1)); break;
    case 0x4C: sprintf(out, "%04X: %02X %02X %02X JMP $%02X%02X", pc, op, b1, b2, b2, b1); break;
    case 0x98: sprintf(out, "%04X: %02X       TYA", pc, op); break;
    case 0x18: sprintf(out, "%04X: %02X       CLC", pc, op); break;
    case 0xC8: sprintf(out, "%04X: %02X       INY", pc, op); break;
    case 0xEA: sprintf(out, "%04X: %02X       NOP", pc, op); break;
    default:   sprintf(out, "%04X: %02X       OP $%02X", pc, op, op); break;
    }
}

static void cpu_reset(int prefill)
{
    int i;
    for (i = 0; i < MEM_SIZE; i++) {
        g_mem[i] = 0;
    }
    for (i = 0; i < (int)sizeof(g_demo_rom); i++) {
        g_mem[PROG_BASE + i] = g_demo_rom[i];
    }
    g_a = 0; g_x = 0; g_y = 0; g_sp = 0xFF; g_p = FLAG_U | FLAG_I;
    g_pc = PROG_BASE;
    g_cycles = 0;
    g_ops = 0;
    g_halted = 0;
    if (prefill) {
        /* Draw initial full diagonal neon frame so display starts alive */
        for (i = 0; i < 12000; i++) {
            cpu_step();
            if (g_pc == 0x0631) {
                break;
            }
        }
    }
}

static void update_dib(void)
{
    int r, c;
    for (r = 0; r < FB_H; r++) {
        /* Bottom-up DIB: store memory row 0 at top (row FB_H - 1) */
        int dr = FB_H - 1 - r;
        for (c = 0; c < FB_W; c++) {
            g_dib_bits[dr * FB_W + c] = (unsigned char)(g_mem[FB_BASE + r * FB_W + c] & 0x0F);
        }
    }
}

static void paint_ui(HDC hdc)
{
    RECT rcFb, rcReg;
    HBRUSH hBr;
    HFONT hFix, hOld;
    char line[64];
    int ry;

    rcFb.left = 10; rcFb.top = 38; rcFb.right = 204; rcFb.bottom = 232;
    FrameRect(hdc, &rcFb, (HBRUSH)GetStockObject(BLACK_BRUSH));
    update_dib();
    StretchDIBits(hdc, 11, 39, 192, 192, 0, 0, FB_W, FB_H,
        g_dib_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);

    rcReg.left = 216; rcReg.top = 38; rcReg.right = 436; rcReg.bottom = 232;
    hBr = CreateSolidBrush(RGB(12, 24, 48));
    FillRect(hdc, &rcReg, hBr);
    DeleteObject(hBr);
    FrameRect(hdc, &rcReg, (HBRUSH)GetStockObject(BLACK_BRUSH));

    hFix = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
    hOld = (HFONT)SelectObject(hdc, hFix);
    SetBkMode(hdc, TRANSPARENT);

    ry = 46;
    SetTextColor(hdc, RGB(0, 255, 255));
    TextOut(hdc, 224, ry, "MOS 6502 REGISTERS", 18); ry += 18;

    SetTextColor(hdc, RGB(255, 255, 128));
    sprintf(line, "A : $%02X (%3u)", g_a, (unsigned)g_a);
    TextOut(hdc, 224, ry, line, lstrlen(line)); ry += 15;
    sprintf(line, "X : $%02X (%3u)", g_x, (unsigned)g_x);
    TextOut(hdc, 224, ry, line, lstrlen(line)); ry += 15;
    sprintf(line, "Y : $%02X (%3u)", g_y, (unsigned)g_y);
    TextOut(hdc, 224, ry, line, lstrlen(line)); ry += 15;
    sprintf(line, "SP: $%02X  PC:$%04X", g_sp, g_pc);
    TextOut(hdc, 224, ry, line, lstrlen(line)); ry += 15;

    SetTextColor(hdc, RGB(0, 255, 128));
    sprintf(line, "P : %c%c-%c%c%c%c%c ($%02X)",
        (g_p & FLAG_N) ? 'N' : 'n',
        (g_p & FLAG_V) ? 'V' : 'v',
        (g_p & FLAG_B) ? 'B' : 'b',
        (g_p & FLAG_D) ? 'D' : 'd',
        (g_p & FLAG_I) ? 'I' : 'i',
        (g_p & FLAG_Z) ? 'Z' : 'z',
        (g_p & FLAG_C) ? 'C' : 'c',
        g_p);
    TextOut(hdc, 224, ry, line, lstrlen(line)); ry += 18;

    SetTextColor(hdc, RGB(255, 255, 255));
    sprintf(line, "CYC: %lu  OPS: %lu", g_cycles, g_ops);
    TextOut(hdc, 224, ry, line, lstrlen(line)); ry += 18;

    SetTextColor(hdc, RGB(255, 180, 64));
    TextOut(hdc, 224, ry, "NEXT INSTRUCTION:", 17); ry += 15;
    SetTextColor(hdc, RGB(255, 255, 255));
    disasm_at(g_pc, line);
    TextOut(hdc, 224, ry, line, lstrlen(line)); ry += 18;

    SetTextColor(hdc, RGB(128, 220, 255));
    sprintf(line, "ZP: %02X %02X %02X %02X %02X",
        g_mem[0], g_mem[1], g_mem[2], g_mem[3], g_mem[4]);
    TextOut(hdc, 224, ry, line, lstrlen(line));

    SetTextColor(hdc, RGB(0, 0, 128));
    SelectObject(hdc, hOld);
    TextOut(hdc, 12, 238, "MMIO Display: $0200-$05FF (32x32 Neon)  |  Code: $0600", 54);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HDC hdc;
    PAINTSTRUCT ps;
    int i;
    (void)lParam;

    switch (msg) {
    case WM_CREATE:
        g_hWnd = hWnd;
        init_palette();
        cpu_reset(1);
        CreateWindow("BUTTON", "Step",     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            10,  6, 62, 24, hWnd, (HMENU)ID_BTN_STEP,   g_hInst, NULL);
        CreateWindow("BUTTON", "Step+32",  WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            78,  6, 70, 24, hWnd, (HMENU)ID_BTN_STEP32, g_hInst, NULL);
        g_hBtnRun = CreateWindow("BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            154, 6, 70, 24, hWnd, (HMENU)ID_BTN_RUN,    g_hInst, NULL);
        CreateWindow("BUTTON", "Reset",    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            230, 6, 66, 24, hWnd, (HMENU)ID_BTN_RESET,  g_hInst, NULL);
        SetTimer(hWnd, ID_TIMER_CPU, 50, NULL);
        return 0;

    case WM_COMMAND:
        if (wParam == ID_BTN_STEP) {
            g_running = 0;
            if (g_hBtnRun) SetWindowText(g_hBtnRun, "Run");
            cpu_step();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_BTN_STEP32) {
            g_running = 0;
            if (g_hBtnRun) SetWindowText(g_hBtnRun, "Run");
            for (i = 0; i < 32; i++) cpu_step();
            InvalidateRect(hWnd, NULL, FALSE);
        } else if (wParam == ID_BTN_RUN) {
            g_running = !g_running;
            if (g_hBtnRun) SetWindowText(g_hBtnRun, g_running ? "Pause" : "Run");
        } else if (wParam == ID_BTN_RESET) {
            cpu_reset(0);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER_CPU && g_running) {
            for (i = 0; i < 640; i++) {
                cpu_step();
            }
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        paint_ui(hdc);
        EndPaint(hWnd, &ps);
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, ID_TIMER_CPU);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow)
{
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)hPrev;
    (void)lpCmd;

    g_hInst = hInst;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(LTGRAY_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Emu6502Class";
    RegisterClass(&wc);

    hWnd = CreateWindow("Emu6502Class", "EMU6502 - CPU Stepper & 32x32 Display",
        WS_OVERLAPPEDWINDOW, 60, 50, 456, 290,
        NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
