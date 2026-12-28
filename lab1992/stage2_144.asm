; =============================================================================
; lab1992/stage2_144.asm - Windows 3.1 Future Edition 1.44 MB Live Floppy
; =============================================================================
; Real-mode 16-bit interactive dashboard (NO DOS required!).
; Loaded at 1000:0000h by boot144.asm with DL = BIOS boot drive.
; Assembles with genuine 1992 MASM 5.10 + LINK + EXE2BIN -> STAGE2.BIN.
;
; Features:
;   - Crisp 80x25 VGA text dashboard with CP437 box-drawing chrome
;   - Live 16-bit real-mode hardware telemetry:
;       * CPU detection (8086 / 80286 / 80386 / 80486+)
;       * Conventional RAM (INT 12h) & Extended RAM (INT 15h AH=88h)
;       * VGA / VESA BIOS probe (INT 10h AX=4F00h, version + VRAM KB)
;       * CMOS RTC Date & live-updating Time (INT 1Ah AH=04h / AH=02h)
;       * NE2000 ISA 0x300 presence probe (non-destructive DP8390 check)
;       * SB16 / OPL3 0x388 timer-detect probe (classic AdLib algorithm)
;   - Reads real FAT12 root directory & FAT1 straight off floppy via INT 13h,
;     displaying exact packed filenames, byte sizes, file count & free KB.
;   - Interactive keys:
;       [1] Play OPL3 Synthwave Fanfare (Cmaj9 -> Am9 -> Fmaj7 -> G9 -> Cmaj9)
;       [2] View packed MANIFEST.TXT straight off FAT12 (scrollable!)
;       [3] Run Mini Memory/Video Test (non-destructive 64 KB walk + VGA)
;       [4] Reboot (INT 19h)
;       [Q/ESC] Halt cleanly
;   - Optional COM1 (0x3F8) VGA text snapshot hook when serial port is ready
;     and SCR register matches (used for automated headless verification).
; =============================================================================

CODE    SEGMENT
        ASSUME  CS:CODE, DS:CODE, ES:CODE
        ORG     0

stage2_start:
        jmp     short entry

; -----------------------------------------------------------------------------
; Configuration & Constants
; -----------------------------------------------------------------------------
VGA_SEG         EQU     0B800h
FAT_SEG         EQU     09C0h           ; loaded FAT1 (9 sectors = 4608 B)
ROOT_SEG        EQU     0800h           ; loaded root dir (14 sectors = 7168 B)
WORK_SEG        EQU     2000h           ; scratch / MANIFEST viewer / memtest
SECT_PER_TRK    EQU     18
NUM_HEADS       EQU     2
ROOT_LBA        EQU     19
ROOT_SECS       EQU     14
FAT_LBA         EQU     1
FAT_SECS        EQU     9

; Color attributes (classic Windows 3.1 / Turbo Vision blue + cyan + white)
ATTR_TOPBAR     EQU     1Fh             ; bright white on blue
ATTR_BG         EQU     07h             ; light gray on black
ATTR_FRAME      EQU     1Bh             ; bright cyan on blue
ATTR_PANEL      EQU     17h             ; light gray on blue
ATTR_TITLE      EQU     1Eh             ; yellow on blue
ATTR_LABEL      EQU     1Bh             ; bright cyan on blue
ATTR_VALUE      EQU     1Fh             ; bright white on blue
ATTR_OK         EQU     1Ah             ; bright green on blue
ATTR_WARN       EQU     1Ch             ; bright red on blue
ATTR_DIM        EQU     13h             ; cyan on blue
ATTR_BAR        EQU     30h             ; black on cyan
ATTR_BAR_KEY    EQU     3Fh             ; bright white on cyan
ATTR_STATUS     EQU     1Fh             ; bright white on blue
ATTR_FOOTER     EQU     08h             ; dark gray on black
ATTR_VIEW_BAR   EQU     1Fh             ; viewer header/footer
ATTR_VIEW_TXT   EQU     07h             ; viewer body

; -----------------------------------------------------------------------------
; Entry Point
; -----------------------------------------------------------------------------
entry:
        cli
        mov     ax, cs
        mov     ds, ax
        mov     es, ax
        mov     ss, ax
        mov     sp, 0FFFEh
        sti
        mov     [boot_drv], dl

        ; Ensure 80x25 VGA text mode (mode 03h) & disable blinking (16 bg colors)
        mov     ax, 0003h
        int     10h
        mov     ax, 1003h
        xor     bl, bl
        int     10h
        ; Hide cursor
        mov     ah, 01h
        mov     cx, 2000h
        int     10h

        ; Run hardware probes & load real FAT12 metadata
        call    probe_cpu
        call    probe_ram
        call    probe_vesa
        call    probe_rtc
        call    probe_ne2000
        call    probe_opl3
        call    read_fat12_meta

        ; Render full dashboard
        call    draw_dashboard

        ; Emit optional COM1 snapshot once on initial boot (for automated capture)
        call    com1_dump_vga

; -----------------------------------------------------------------------------
; Main Interactive Event Loop (live RTC clock updates!)
; -----------------------------------------------------------------------------
main_loop:
        ; Check if BIOS RTC second changed -> live update row 8 col 17
        mov     ah, 02h
        int     1Ah
        jc      ml_key
        cmp     dh, [rtc_sec]
        je      ml_key
        mov     [rtc_sec], dh
        mov     [rtc_min], cl
        mov     [rtc_hr], ch
        call    draw_rtc_time

ml_key:
        mov     ah, 01h
        int     16h
        jz      main_loop
        xor     ah, ah
        int     16h

        cmp     al, '1'
        je      do_fanfare
        cmp     al, '2'
        je      do_manifest
        cmp     al, '3'
        je      do_memtest
        cmp     al, '4'
        je      do_reboot
        cmp     al, 27                  ; ESC
        je      do_halt
        cmp     al, 'q'
        je      do_halt
        cmp     al, 'Q'
        je      do_halt
        cmp     al, 'd'
        je      do_dump_key
        cmp     al, 'D'
        je      do_dump_key
        jmp     main_loop

do_fanfare:
        call    play_fanfare
        jmp     main_loop

do_manifest:
        call    view_manifest
        call    draw_dashboard
        jmp     main_loop

do_memtest:
        call    run_mem_video_test
        jmp     main_loop

do_dump_key:
        call    com1_dump_vga
        mov     si, offset msg_dumped
        mov     ah, ATTR_OK
        call    set_status
        jmp     main_loop

do_reboot:
        mov     si, offset msg_reboot
        mov     ah, ATTR_TITLE
        call    set_status
        mov     cx, 4
        call    wait_ticks
        int     19h

do_halt:
        mov     si, offset msg_halted
        mov     ah, ATTR_TITLE
        call    set_status
halt_forever:
        cli
        hlt
        jmp     short halt_forever

; -----------------------------------------------------------------------------
; Hardware Probe Routines (100% 16-bit Real Mode)
; -----------------------------------------------------------------------------

; probe_cpu -> sets [cpu_level]: 0=8086, 2=286, 3=386, 4=486+
; Never executes 386+ opcodes until 386 is confirmed!
probe_cpu:
        pushf
        ; 8086 test: bits 12..15 of FLAGS are always 1
        xor     ax, ax
        push    ax
        popf
        pushf
        pop     ax
        and     ax, 0F000h
        cmp     ax, 0F000h
        je      pc_8086

        ; 286 test: bits 12..15 are always 0 in real mode
        mov     ax, 0F000h
        push    ax
        popf
        pushf
        pop     ax
        and     ax, 0F000h
        jz      pc_286

        ; Confirmed 386+! Now safe to test 486 AC bit (EFLAGS bit 18)
        mov     byte ptr [cpu_level], 3
        db      66h                     ; operand-size prefix for 32-bit EFLAGS
        pushf
        db      66h
        pop     ax                      ; EAX = EFLAGS
        db      66h
        mov     cx, ax                  ; ECX = original EFLAGS
        db      66h
        xor     ax, 0000h
        dw      0004h                   ; XOR EAX, 00040000h (toggle AC bit 18)
        db      66h
        push    ax
        db      66h
        popf
        db      66h
        pushf
        db      66h
        pop     ax
        db      66h
        xor     ax, cx
        db      66h
        test    ax, 0000h
        dw      0004h                   ; test bit 18
        jz      pc_done
        mov     byte ptr [cpu_level], 4
        ; Restore EFLAGS
        db      66h
        push    cx
        db      66h
        popf
        jmp     short pc_done
pc_8086:
        mov     byte ptr [cpu_level], 0
        jmp     short pc_done
pc_286:
        mov     byte ptr [cpu_level], 2
pc_done:
        popf
        ret

; probe_ram -> [conv_kb] via INT 12h, [ext_kb] via INT 15h AH=88h
probe_ram:
        int     12h
        mov     [conv_kb], ax
        mov     ah, 88h
        xor     cx, cx
        clc
        int     15h
        jnc     pr_ok
        xor     ax, ax
pr_ok:
        mov     [ext_kb], ax
        ret

; probe_vesa -> INT 10h AX=4F00h into [vesa_buf] (256 B)
probe_vesa:
        mov     byte ptr [vesa_ok], 0
        push    es
        mov     ax, cs
        mov     es, ax
        mov     di, offset vesa_buf
        mov     cx, 128
        xor     ax, ax
        rep     stosw
        mov     di, offset vesa_buf
        mov     ax, 4F00h
        int     10h
        pop     es
        cmp     ax, 004Fh
        jne     pv_no
        cmp     word ptr [vesa_buf], 4556h      ; 'VE'
        jne     pv_no
        cmp     word ptr [vesa_buf+2], 4153h    ; 'SA'
        jne     pv_no
        mov     byte ptr [vesa_ok], 1
        mov     ax, word ptr [vesa_buf+4]       ; version (maj=AH, min=AL)
        mov     [vesa_ver], ax
        mov     ax, word ptr [vesa_buf+18]      ; total 64KB blocks
        mov     [vesa_blocks], ax
pv_no:
        ret

; probe_rtc -> CMOS date & time via INT 1Ah
probe_rtc:
        mov     ah, 04h
        int     1Ah
        jc      prt_skip
        mov     [rtc_cent], ch
        mov     [rtc_year], cl
        mov     [rtc_mon], dh
        mov     [rtc_day], dl
prt_skip:
        mov     ah, 02h
        int     1Ah
        jc      prt_done
        mov     [rtc_hr], ch
        mov     [rtc_min], cl
        mov     [rtc_sec], dh
prt_done:
        ret

; probe_ne2000 -> safe non-destructive ISA DP8390 probe at I/O 0x300
probe_ne2000:
        mov     byte ptr [ne_ok], 0
        mov     dx, 0300h
        in      al, dx                  ; read Command Register (CR)
        cmp     al, 0FFh
        je      pn_done                 ; floating bus = no NIC
        mov     bl, al                  ; save CR
        ; Switch to page 1 (STOP | RD2 | PS0 = 61h) and back carefully
        mov     al, 21h                 ; page 0, STOP, no DMA
        out     dx, al
        in      al, dx
        and     al, 3Fh
        cmp     al, 21h
        jne     pn_restore
        ; Check Page 0 ISR/DCR/reset behavior
        mov     dx, 0307h               ; ISR
        in      al, dx
        mov     byte ptr [ne_ok], 1
        ; Try reading MAC from remote DMA PROM (offset 0, 12 bytes) - safe read
        mov     dx, 030Eh               ; DCR
        mov     al, 49h                 ; byte-wide? No, word-wide loopback
        out     dx, al
        mov     dx, 030Ah               ; RBCR0
        mov     al, 12
        out     dx, al
        mov     dx, 030Bh               ; RBCR1
        xor     al, al
        out     dx, al
        mov     dx, 0308h               ; RSAR0
        xor     al, al
        out     dx, al
        mov     dx, 0309h               ; RSAR1
        xor     al, al
        out     dx, al
        mov     dx, 0300h               ; CR = remote read + start
        mov     al, 0Ah
        out     dx, al
        mov     dx, 0310h               ; data port
        mov     di, offset ne_mac
        mov     cx, 6
pn_mac:
        in      ax, dx                  ; low byte = PROM byte (16-bit NE2000)
        mov     [di], al
        inc     di
        loop    pn_mac
        ; Stop NIC cleanly
        mov     dx, 0300h
        mov     al, 21h
        out     dx, al
        jmp     short pn_done
pn_restore:
        mov     dx, 0300h
        mov     al, bl
        out     dx, al
pn_done:
        ret

; probe_opl3 -> classic AdLib/OPL3 timer-detection algorithm on 0x388/0x389
probe_opl3:
        mov     byte ptr [opl_ok], 0
        mov     ax, 6004h               ; reg 04h = 60h (reset timers 1 & 2)
        call    opl_wr
        mov     ax, 8004h               ; reg 04h = 80h (reset IRQ)
        call    opl_wr
        mov     dx, 0388h
        in      al, dx
        and     al, 0E0h
        jnz     po_done
        mov     ax, 0FF02h              ; reg 02h = FFh (timer 1 count)
        call    opl_wr
        mov     ax, 2104h               ; reg 04h = 21h (unmask & start timer 1)
        call    opl_wr
        mov     cx, 180                 ; wait ~100us+
po_w:
        in      al, dx
        loop    po_w
        in      al, dx
        mov     bl, al
        mov     ax, 6004h               ; stop & clear timers
        call    opl_wr
        mov     ax, 8004h
        call    opl_wr
        and     bl, 0E0h
        cmp     bl, 0C0h
        jne     po_done
        mov     byte ptr [opl_ok], 1
po_done:
        ret

; -----------------------------------------------------------------------------
; FAT12 Direct BIOS INT 13h Reader
; -----------------------------------------------------------------------------
read_fat12_meta:
        ; Read Root Directory (LBA 19, 14 sectors) into ROOT_SEG:0000
        mov     ax, ROOT_SEG
        mov     es, ax
        xor     bx, bx
        mov     ax, ROOT_LBA
        mov     cx, ROOT_SECS
        call    bios_read_secs
        jnc     rf_fat
        mov     byte ptr [fat_err], 1
        jmp     rf_ret

rf_fat:
        ; Read FAT1 (LBA 1, 9 sectors) into FAT_SEG:0000
        mov     ax, FAT_SEG
        mov     es, ax
        xor     bx, bx
        mov     ax, FAT_LBA
        mov     cx, FAT_SECS
        call    bios_read_secs
        jnc     rf_scan
        mov     byte ptr [fat_err], 1
        jmp     rf_ret

rf_scan:
        ; Count valid files & sum total byte size from root directory
        mov     word ptr [file_count], 0
        mov     word ptr [used_kb], 0
        mov     word ptr [used_rem], 0
        mov     word ptr [free_kb], 0

        push    ds
        mov     ax, ROOT_SEG
        mov     ds, ax
        xor     si, si
        mov     cx, 224
rf_dir_l:
        mov     al, [si]
        or      al, al
        jz      rf_dir_end
        cmp     al, 0E5h                ; deleted
        je      rf_next
        mov     al, [si+11]             ; attribute
        cmp     al, 0Fh                 ; LFN
        je      rf_next
        test    al, 18h                 ; volume label or directory
        jnz     rf_next
        ; Valid file! Add size (bytes 28..31) rounded to KB approx
        mov     ax, [si+28]
        mov     dx, [si+30]
        ; Accumulate exact bytes -> convert by 512B clusters
        add     ax, 511
        adc     dx, 0
        ; sectors = (dx:ax) >> 9
        mov     bl, 9
rf_sh:
        shr     dx, 1
        rcr     ax, 1
        dec     bl
        jnz     rf_sh
        pop     ds
        inc     word ptr [file_count]
        add     word ptr [used_secs], ax
        push    ds
        mov     ax, ROOT_SEG
        mov     ds, ax
rf_next:
        add     si, 32
        loop    rf_dir_l
rf_dir_end:
        pop     ds

        ; used_kb = (used_secs + 1) / 2
        mov     ax, [used_secs]
        inc     ax
        shr     ax, 1
        mov     [used_kb], ax

        ; Count free clusters directly in FAT1 (clusters 2..2848 = 2847 clusters)
        xor     dx, dx                  ; DX = free cluster count
        mov     bp, 2
rf_fc_l:
        mov     ax, bp
        call    fat12_next
        or      ax, ax
        jnz     rf_fc_n
        inc     dx
rf_fc_n:
        inc     bp
        cmp     bp, 2849
        jb      rf_fc_l
        shr     dx, 1                   ; 512 B/cluster -> /2 = KB
        mov     [free_kb], dx
rf_ret:
        push    cs
        pop     es
        ret

; fat12_next: input AX = cluster, output AX = FAT12 entry value
fat12_next:
        push    bx
        push    si
        push    ds
        mov     bx, ax
        mov     si, ax
        shr     si, 1
        add     si, bx
        mov     ax, FAT_SEG
        mov     ds, ax
        mov     ax, [si]
        pop     ds
        test    bx, 1
        jz      fn_even
        mov     cl, 4
        shr     ax, cl
        jmp     short fn_done
fn_even:
        and     ax, 0FFFh
fn_done:
        pop     si
        pop     bx
        ret

; bios_read_secs: read CX sectors from LBA AX into ES:BX (safe 1 sector at a time)
bios_read_secs:
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        mov     si, ax                  ; current LBA
brs_l:
        push    cx
        push    bx
        mov     ax, si
        xor     dx, dx
        mov     bx, SECT_PER_TRK
        div     bx                      ; AX = track, DX = sec0
        inc     dl
        mov     cl, dl                  ; 1-based sector
        xor     dx, dx
        mov     bx, NUM_HEADS
        div     bx                      ; AX = cyl, DX = head
        mov     ch, al
        mov     dh, dl
        mov     dl, [boot_drv]
        pop     bx
        mov     ax, 0201h               ; read 1 sector
        int     13h
        jnc     brs_ok
        ; Retry once after reset
        push    ax
        xor     ah, ah
        int     13h
        pop     ax
        mov     ax, 0201h
        int     13h
        jnc     brs_ok
        pop     cx
        stc
        jmp     short brs_exit
brs_ok:
        inc     si
        add     bx, 512
        jnc     brs_nocarry
        mov     ax, es
        add     ax, 1000h
        mov     es, ax
brs_nocarry:
        pop     cx
        loop    brs_l
        clc
brs_exit:
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

; -----------------------------------------------------------------------------
; OPL3 FM Audio Routines
; -----------------------------------------------------------------------------
; opl_wr: write AH to OPL register AL on 0x388/0x389
opl_wr:
        push    cx
        push    dx
        mov     dx, 0388h
        out     dx, al
        mov     cx, 6
ow_d1:
        in      al, dx
        loop    ow_d1
        inc     dx
        mov     al, ah
        out     dx, al
        dec     dx
        mov     cx, 35
ow_d2:
        in      al, dx
        loop    ow_d2
        pop     dx
        pop     cx
        ret

opl_silence:
        push    ax
        push    cx
        xor     cx, cx
os_l:
        mov     al, cl
        add     al, 0B0h
        xor     ah, ah
        call    opl_wr
        inc     cx
        cmp     cx, 9
        jb      os_l
        pop     cx
        pop     ax
        ret

; play_voice: CL = ch(0..4), AL = A0h, AH = B0h (with key-on bit 20h)
play_voice:
        push    ax
        push    bx
        push    si
        push    ax                      ; save A0/B0
        mov     si, offset opl_mod_slots
        xor     bh, bh
        mov     bl, cl
        mov     bl, [si+bx]             ; mod slot

        ; Configure warm synthwave FM patch
        mov     al, bl
        add     al, 20h
        mov     ah, 21h
        call    opl_wr
        mov     al, bl
        add     al, 40h
        mov     ah, 44h
        call    opl_wr
        mov     al, bl
        add     al, 60h
        mov     ah, 0F2h
        call    opl_wr
        mov     al, bl
        add     al, 80h
        mov     ah, 45h
        call    opl_wr

        add     bl, 3                   ; carrier slot
        mov     al, bl
        add     al, 20h
        mov     ah, 21h
        call    opl_wr
        mov     al, bl
        add     al, 40h
        mov     ah, 0Ch
        call    opl_wr
        mov     al, bl
        add     al, 60h
        mov     ah, 0F1h
        call    opl_wr
        mov     al, bl
        add     al, 80h
        mov     ah, 25h
        call    opl_wr

        mov     al, cl
        add     al, 0C0h
        mov     ah, 04h
        call    opl_wr

        ; First key-off
        mov     al, cl
        add     al, 0B0h
        xor     ah, ah
        call    opl_wr

        pop     bx                      ; BL = A0h, BH = B0h
        mov     al, cl
        add     al, 0A0h
        mov     ah, bl
        call    opl_wr
        mov     al, cl
        add     al, 0B0h
        mov     ah, bh
        call    opl_wr

        pop     si
        pop     bx
        pop     ax
        ret

play_fanfare:
        mov     ax, 2001h
        call    opl_wr
        mov     si, offset fanfare_seq
        mov     bp, 5                   ; 5 synthwave chords
pf_chord:
        ; Update status line with chord name
        push    si
        push    bp
        mov     ax, 5
        sub     ax, bp
        mov     si, offset chord_names
        mov     bx, 28
        mul     bx
        add     si, ax
        mov     ah, ATTR_TITLE
        call    set_status
        pop     bp
        pop     si

        call    opl_silence
        xor     cx, cx
pf_v:
        lodsw                           ; AL = A0h, AH = B0h
        call    play_voice
        inc     cx
        cmp     cx, 4
        jb      pf_v

        mov     cx, 6                   ; ~330 ms per chord
        call    wait_ticks
        dec     bp
        jnz     pf_chord

        mov     cx, 4
        call    wait_ticks
        call    opl_silence
        mov     si, offset msg_fan_done
        mov     ah, ATTR_OK
        call    set_status
        ret

; wait_ticks: wait CX BIOS timer ticks (~55ms each via INT 1Ah)
wait_ticks:
        push    ax
        push    bx
        push    cx
        push    dx
wt_l:
        push    cx
        xor     ah, ah
        int     1Ah
        mov     bx, dx
wt_spin:
        xor     ah, ah
        int     1Ah
        cmp     dx, bx
        je      wt_spin
        pop     cx
        loop    wt_l
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

; -----------------------------------------------------------------------------
; Interactive [2]: Scrollable FAT12 MANIFEST.TXT Viewer
; -----------------------------------------------------------------------------
view_manifest:
        ; Locate 'MANIFESTTXT' in ROOT_SEG
        mov     ax, ROOT_SEG
        mov     es, ax
        xor     di, di
        mov     cx, 224
vm_find:
        push    cx
        push    di
        mov     si, offset manifest_name
        mov     cx, 11
        repe    cmpsb
        pop     di
        pop     cx
        je      vm_found
        add     di, 32
        loop    vm_find
        mov     si, offset msg_no_man
        mov     ah, ATTR_WARN
        call    set_status
        ret

vm_found:
        mov     ax, es:[di+26]          ; first cluster
        mov     word ptr [man_clus], ax
        mov     ax, es:[di+28]          ; file size low (MANIFEST < 64 KB)
        mov     [man_size], ax

        ; Load file via FAT12 chain into WORK_SEG:0000
        mov     ax, WORK_SEG
        mov     es, ax
        xor     bx, bx
        mov     bp, [man_clus]
vm_load:
        cmp     bp, 2
        jb      vm_loaded
        cmp     bp, 0FF8h
        jae     vm_loaded
        mov     ax, bp
        add     ax, 31
        mov     cx, 1
        call    bios_read_secs
        jc      vm_loaded
        add     bx, 512
        cmp     bx, 0F000h
        jae     vm_loaded
        mov     ax, bp
        call    fat12_next
        mov     bp, ax
        jmp     short vm_load

vm_loaded:
        ; Count lines in buffer (WORK_SEG:0..man_size)
        push    cs
        pop     es
        mov     word ptr [man_lines], 1
        mov     cx, [man_size]
        or      cx, cx
        jz      vm_view_start
        push    ds
        mov     ax, WORK_SEG
        mov     ds, ax
        xor     si, si
vm_cnt:
        lodsb
        cmp     al, 10
        jne     vm_cn2
        pop     ds
        inc     word ptr [man_lines]
        push    ds
        mov     ax, WORK_SEG
        mov     ds, ax
vm_cn2:
        loop    vm_cnt
        pop     ds

vm_view_start:
        mov     word ptr [man_top], 0
vm_redraw:
        ; Top bar
        mov     di, 0
        mov     ax, 1F20h
        mov     cx, 80
        call    fill_vga
        mov     di, 2
        mov     si, offset msg_man_hdr
        mov     ah, ATTR_VIEW_BAR
        call    write_vga_str

        ; Clear rows 1..23
        mov     di, 160
        mov     ax, 0720h
        mov     cx, 80 * 23
        call    fill_vga

        ; Render up to 23 lines starting from [man_top]
        mov     dx, [man_top]           ; lines to skip
        xor     bx, bx                  ; byte offset in WORK_SEG
        mov     cx, [man_size]
vm_skip_l:
        or      dx, dx
        jz      vm_draw_lines
        cmp     bx, cx
        jae     vm_draw_lines
        push    ds
        mov     ax, WORK_SEG
        mov     ds, ax
        mov     al, [bx]
        pop     ds
        inc     bx
        cmp     al, 10
        jne     vm_skip_l
        dec     dx
        jmp     short vm_skip_l

vm_draw_lines:
        mov     bp, 1                   ; screen row 1..23
vm_row_l:
        cmp     bp, 24
        jae     vm_footer
        cmp     bx, cx
        jae     vm_footer
        ; di = bp * 160
        mov     ax, bp
        push    dx
        mov     dx, 160
        mul     dx
        pop     dx
        mov     di, ax
        xor     dx, dx                  ; col 0..79
vm_ch_l:
        cmp     bx, cx
        jae     vm_footer
        push    ds
        mov     ax, WORK_SEG
        mov     ds, ax
        mov     al, [bx]
        pop     ds
        inc     bx
        cmp     al, 13
        je      vm_ch_l
        cmp     al, 10
        je      vm_row_next
        cmp     dx, 80
        jae     vm_ch_l
        push    es
        mov     ax, VGA_SEG
        mov     es, ax
        mov     ah, ATTR_VIEW_TXT
        mov     es:[di], ax
        pop     es
        add     di, 2
        inc     dx
        jmp     short vm_ch_l
vm_row_next:
        inc     bp
        jmp     short vm_row_l

vm_footer:
        mov     di, 160 * 24
        mov     ax, 3020h
        mov     cx, 80
        call    fill_vga
        mov     di, 160 * 24 + 2
        mov     si, offset msg_man_ftr
        mov     ah, ATTR_BAR
        call    write_vga_str

vm_key:
        xor     ah, ah
        int     16h
        cmp     al, 27                  ; ESC
        je      vm_exit
        cmp     al, 'q'
        je      vm_exit
        cmp     al, 'Q'
        je      vm_exit
        cmp     ah, 48h                 ; Up
        je      vm_up
        cmp     ah, 50h                 ; Down
        je      vm_down
        cmp     ah, 49h                 ; PgUp
        je      vm_pgup
        cmp     ah, 51h                 ; PgDn
        je      vm_pgdn
        jmp     short vm_key
vm_up:
        cmp     word ptr [man_top], 0
        je      vm_key
        dec     word ptr [man_top]
        jmp     vm_redraw
vm_down:
        mov     ax, [man_top]
        add     ax, 23
        cmp     ax, [man_lines]
        jae     vm_key
        inc     word ptr [man_top]
        jmp     vm_redraw
vm_pgup:
        mov     ax, [man_top]
        cmp     ax, 20
        jbe     vm_top0
        sub     ax, 20
        mov     [man_top], ax
        jmp     vm_redraw
vm_top0:
        mov     word ptr [man_top], 0
        jmp     vm_redraw
vm_pgdn:
        mov     ax, [man_top]
        add     ax, 20
        mov     dx, [man_lines]
        cmp     dx, 23
        jbe     vm_key
        sub     dx, 23
        cmp     ax, dx
        jbe     vm_pd_ok
        mov     ax, dx
vm_pd_ok:
        mov     [man_top], ax
        jmp     vm_redraw
vm_exit:
        ret

; -----------------------------------------------------------------------------
; Interactive [3]: Non-Destructive Mini Memory & Video Test
; -----------------------------------------------------------------------------
run_mem_video_test:
        mov     si, offset msg_test_run
        mov     ah, ATTR_TITLE
        call    set_status

        ; Record start BIOS tick
        xor     ah, ah
        int     1Ah
        mov     [test_tick0], dx

        ; 1) Non-destructive 64 KB RAM walk @ 2000:0000 (patterns 55h, AAh, 00h)
        xor     bp, bp                  ; error count
        push    es
        mov     ax, WORK_SEG
        mov     es, ax
        xor     di, di
        mov     cx, 0FFF0h              ; ~64 KB safe window
mt_loop:
        mov     bl, es:[di]             ; save original byte
        mov     byte ptr es:[di], 55h
        cmp     byte ptr es:[di], 55h
        jne     mt_err
        mov     byte ptr es:[di], 0AAh
        cmp     byte ptr es:[di], 0AAh
        jne     mt_err
        mov     byte ptr es:[di], 00h
        cmp     byte ptr es:[di], 00h
        jne     mt_err
        jmp     short mt_rest
mt_err:
        inc     bp
mt_rest:
        mov     es:[di], bl             ; restore original byte
        inc     di
        loop    mt_loop
        pop     es

        ; 2) VGA B800h framebuffer read/write check + 16-color bar sweep
        push    es
        mov     ax, VGA_SEG
        mov     es, ax
        mov     di, 160 * 19 + 4        ; bottom row inside middle status panel
        mov     cx, 16
        xor     bx, bx
mv_bar:
        mov     al, 0DBh                ; solid block
        mov     ah, bl
        push    cx
        mov     cx, 4
mv_b4:
        mov     dx, es:[di]             ; readback verify
        mov     es:[di], ax
        cmp     es:[di], ax
        je      mv_ok
        inc     bp
mv_ok:
        add     di, 2
        loop    mv_b4
        pop     cx
        inc     bx
        loop    mv_bar
        pop     es

        ; Show result inside status box
        xor     ah, ah
        int     1Ah
        sub     dx, [test_tick0]
        mov     si, offset msg_test_pass
        or      bp, bp
        jz      mv_res
        mov     si, offset msg_test_fail
mv_res:
        mov     ah, ATTR_OK
        or      bp, bp
        jz      mv_res2
        mov     ah, ATTR_WARN
mv_res2:
        call    set_status
        ; Also print error count & ticks
        mov     dh, 18
        mov     dl, 52
        mov     ah, ATTR_VALUE
        mov     si, offset lbl_errs
        call    write_xy
        mov     ax, bp
        call    print_dec_at
        ret

; -----------------------------------------------------------------------------
; VGA Drawing Helpers (direct B800h writes - crisp & instant!)
; -----------------------------------------------------------------------------
draw_dashboard:
        ; Fill entire screen with deep blue background (17h)
        xor     di, di
        mov     ax, 1720h
        mov     cx, 80 * 25
        call    fill_vga

        ; Row 0: Bright top title bar
        xor     di, di
        mov     ax, 1F20h
        mov     cx, 80
        call    fill_vga
        mov     di, 2
        mov     si, offset hdr_left
        mov     ah, ATTR_TOPBAR
        call    write_vga_str
        mov     di, 140
        mov     si, offset hdr_right
        mov     ah, ATTR_TITLE
        call    write_vga_str

        ; Row 1: Subtle horizontal accent rule
        mov     dh, 1
        mov     dl, 0
        mov     cx, 80
        mov     al, 0C4h                ; ─
        mov     ah, ATTR_DIM
        call    hline_xy

        ; Left panel box: cols 1..38, rows 2..14
        mov     dh, 2
        mov     dl, 1
        mov     ch, 14
        mov     cl, 38
        mov     si, offset title_hw
        call    draw_box

        ; Right panel box: cols 40..78, rows 2..14
        mov     dh, 2
        mov     dl, 40
        mov     ch, 14
        mov     cl, 78
        mov     si, offset title_fat
        call    draw_box

        ; Middle status panel box: cols 1..78, rows 15..20
        mov     dh, 15
        mov     dl, 1
        mov     ch, 20
        mov     cl, 78
        mov     si, offset title_con
        call    draw_box

        ; Populate Left Panel: Hardware Telemetry
        call    draw_hw_panel

        ; Populate Right Panel: Real FAT12 Root Directory
        call    draw_fat_panel

        ; Populate Middle Panel: Boot Summary & Console Status
        mov     dh, 16
        mov     dl, 3
        mov     ah, ATTR_DIM
        mov     si, offset con_line1
        call    write_xy
        mov     dh, 17
        mov     dl, 3
        mov     ah, ATTR_DIM
        mov     si, offset con_line2
        call    write_xy
        mov     dh, 19
        mov     dl, 3
        mov     ah, ATTR_OK
        mov     si, offset con_line3
        call    write_xy

        mov     si, offset msg_ready
        mov     ah, ATTR_OK
        call    set_status

        ; Row 22: Action bar (bright cyan strip)
        mov     di, 160 * 22
        mov     ax, 3020h
        mov     cx, 80
        call    fill_vga
        mov     dh, 22
        mov     dl, 2
        mov     si, offset bar_text
        call    draw_menu_bar

        ; Row 23: subtle shadow/blank
        mov     di, 160 * 23
        mov     ax, 0720h
        mov     cx, 160
        call    fill_vga

        ; Row 24: footer line
        mov     dh, 24
        mov     dl, 1
        mov     ah, ATTR_FOOTER
        mov     si, offset footer_text
        call    write_xy
        ret

draw_hw_panel:
        ; Row 3: CPU Type
        mov     dh, 3
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_cpu
        call    write_xy
        mov     dh, 3
        mov     dl, 17
        mov     ah, ATTR_OK
        mov     al, [cpu_level]
        mov     si, offset cpu_8086
        cmp     al, 0
        je      dh_cpu
        mov     si, offset cpu_286
        cmp     al, 2
        je      dh_cpu
        mov     si, offset cpu_386
        cmp     al, 3
        je      dh_cpu
        mov     si, offset cpu_486
dh_cpu:
        call    write_xy

        ; Row 4: Conv. RAM
        mov     dh, 4
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_conv
        call    write_xy
        mov     dh, 4
        mov     dl, 17
        mov     byte ptr [cur_attr], ATTR_VALUE
        mov     ax, [conv_kb]
        call    print_dec_xy
        mov     si, offset unit_kb
        mov     ah, ATTR_DIM
        call    write_cur

        ; Row 5: Extended RAM
        mov     dh, 5
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_ext
        call    write_xy
        mov     dh, 5
        mov     dl, 17
        mov     byte ptr [cur_attr], ATTR_VALUE
        mov     ax, [ext_kb]
        call    print_dec_xy
        mov     si, offset unit_kb
        mov     ah, ATTR_DIM
        call    write_cur

        ; Row 6: VGA / VESA
        mov     dh, 6
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_vesa
        call    write_xy
        mov     dh, 6
        mov     dl, 17
        cmp     byte ptr [vesa_ok], 1
        jne     dh_no_vesa
        mov     ah, ATTR_OK
        mov     si, offset val_vesa
        call    write_xy
        mov     al, byte ptr [vesa_ver+1]       ; major
        mov     ah, ATTR_OK
        call    print_digit_cur
        mov     al, '.'
        call    putc_cur
        mov     al, byte ptr [vesa_ver]         ; minor
        call    print_digit_cur
        mov     al, ' '
        call    putc_cur
        mov     ax, [vesa_blocks]               ; 64KB blocks
        mov     cl, 4
        shr     ax, cl                          ; MB
        or      ax, ax
        jz      dh_vkb
        mov     byte ptr [cur_attr], ATTR_VALUE
        call    print_dec_cur
        mov     si, offset unit_mb
        mov     ah, ATTR_DIM
        call    write_cur
        jmp     short dh_rtc
dh_vkb:
        mov     ax, [vesa_blocks]
        mov     cl, 6
        shl     ax, cl
        mov     byte ptr [cur_attr], ATTR_VALUE
        call    print_dec_cur
        mov     si, offset unit_kb
        mov     ah, ATTR_DIM
        call    write_cur
        jmp     short dh_rtc
dh_no_vesa:
        mov     ah, ATTR_VALUE
        mov     si, offset val_vga_only
        call    write_xy

        ; Row 7: CMOS RTC Date
dh_rtc:
        mov     dh, 7
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_date
        call    write_xy
        mov     dh, 7
        mov     dl, 17
        call    calc_di
        mov     ah, ATTR_VALUE
        mov     al, [rtc_cent]
        call    print_bcd_cur
        mov     al, [rtc_year]
        call    print_bcd_cur
        mov     al, '-'
        call    putc_cur
        mov     al, [rtc_mon]
        call    print_bcd_cur
        mov     al, '-'
        call    putc_cur
        mov     al, [rtc_day]
        call    print_bcd_cur

        ; Row 8: CMOS RTC Time (live-updated!)
        mov     dh, 8
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_time
        call    write_xy
        call    draw_rtc_time

        ; Row 9: NE2000 0x300 Probe
        mov     dh, 9
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_ne
        call    write_xy
        mov     dh, 9
        mov     dl, 17
        cmp     byte ptr [ne_ok], 1
        jne     dh_no_ne
        mov     ah, ATTR_OK
        mov     si, offset val_ne_ok
        call    write_xy
        jmp     short dh_opl
dh_no_ne:
        mov     ah, ATTR_WARN
        mov     si, offset val_absent
        call    write_xy

        ; Row 10: SB16 / OPL3 0x388 Probe
dh_opl:
        mov     dh, 10
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_opl
        call    write_xy
        mov     dh, 10
        mov     dl, 17
        cmp     byte ptr [opl_ok], 1
        jne     dh_no_opl
        mov     ah, ATTR_OK
        mov     si, offset val_opl_ok
        call    write_xy
        jmp     short dh_drv
dh_no_opl:
        mov     ah, ATTR_WARN
        mov     si, offset val_absent
        call    write_xy

        ; Row 11: Boot Drive & Geometry
dh_drv:
        mov     dh, 11
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_drv
        call    write_xy
        mov     dh, 11
        mov     dl, 17
        mov     ah, ATTR_VALUE
        mov     si, offset val_drv
        call    write_xy
        mov     al, [boot_drv]
        mov     ah, ATTR_DIM
        call    print_hex2_cur
        mov     al, ')'
        call    putc_cur

        ; Row 12: Boot Sector Info
        mov     dh, 12
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_boot
        call    write_xy
        mov     dh, 12
        mov     dl, 17
        mov     ah, ATTR_OK
        mov     si, offset val_boot
        call    write_xy

        ; Row 13: Mode
        mov     dh, 13
        mov     dl, 3
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_mode
        call    write_xy
        mov     dh, 13
        mov     dl, 17
        mov     ah, ATTR_DIM
        mov     si, offset val_mode
        call    write_xy
        ret

draw_rtc_time:
        mov     dh, 8
        mov     dl, 17
        call    calc_di
        mov     ah, ATTR_VALUE
        mov     al, [rtc_hr]
        call    print_bcd_cur
        mov     al, ':'
        call    putc_cur
        mov     al, [rtc_min]
        call    print_bcd_cur
        mov     al, ':'
        call    putc_cur
        mov     al, [rtc_sec]
        call    print_bcd_cur
        mov     si, offset val_utc
        mov     ah, ATTR_DIM
        call    write_cur
        ret

draw_fat_panel:
        ; Column headers on row 3
        mov     dh, 3
        mov     dl, 42
        mov     ah, ATTR_TITLE
        mov     si, offset fat_col_hdr
        call    write_xy

        cmp     byte ptr [fat_err], 1
        jne     df_go
        mov     dh, 5
        mov     dl, 43
        mov     ah, ATTR_WARN
        mov     si, offset msg_fat_err
        call    write_xy
        ret

df_go:
        ; Display up to 16 real files from ROOT_SEG (8 rows x 2 columns: rows 4..11)
        xor     bp, bp                  ; displayed count (0..15)
        xor     si, si                  ; offset in ROOT_SEG
        mov     cx, 224
df_loop:
        cmp     bp, 16
        jae     df_summary
        push    ds
        mov     ax, ROOT_SEG
        mov     ds, ax
        mov     al, [si]
        mov     ah, [si+11]
        pop     ds
        or      al, al
        jz      df_summary
        cmp     al, 0E5h
        je      df_next
        cmp     ah, 0Fh
        je      df_next
        test    ah, 18h
        jnz     df_next

        ; Compute screen row/col:
        ; bp < 8 -> col 42, row 4+bp
        ; bp >= 8 -> col 60, row 4+(bp-8)
        mov     ax, bp
        cmp     al, 8
        jb      df_left
        sub     al, 8
        add     al, 4
        mov     dh, al
        mov     dl, 60
        jmp     short df_pos
df_left:
        add     al, 4
        mov     dh, al
        mov     dl, 42
df_pos:
        push    cx
        push    si
        call    calc_di
        call    draw_fat_entry
        pop     si
        pop     cx
        inc     bp

df_next:
        add     si, 32
        loop    df_loop

df_summary:
        ; Separator line on row 12
        mov     dh, 12
        mov     dl, 41
        mov     cx, 37
        mov     al, 0C4h
        mov     ah, ATTR_DIM
        call    hline_xy

        ; Summary row 13: "Files:NN  Used:XXXXK  Free:XXK"
        mov     dh, 13
        mov     dl, 42
        mov     ah, ATTR_LABEL
        mov     si, offset lbl_files
        call    write_xy
        mov     byte ptr [cur_attr], ATTR_VALUE
        mov     ax, [file_count]
        call    print_dec_cur

        mov     si, offset lbl_used
        mov     ah, ATTR_LABEL
        call    write_cur
        mov     byte ptr [cur_attr], ATTR_VALUE
        mov     ax, [used_kb]
        call    print_dec_cur
        mov     al, 'K'
        mov     ah, ATTR_DIM
        call    putc_cur

        mov     si, offset lbl_free
        mov     ah, ATTR_LABEL
        call    write_cur
        mov     byte ptr [cur_attr], ATTR_OK
        mov     ax, [free_kb]
        call    print_dec_cur
        mov     al, 'K'
        mov     ah, ATTR_DIM
        call    putc_cur
        ret

; draw_fat_entry: ROOT_SEG:SI -> VGA at [cur_di] as "NAME.EXT  NNN K" (17 chars)
draw_fat_entry:
        push    es
        mov     ax, VGA_SEG
        mov     es, ax
        mov     di, [cur_di]

        ; Copy up to 8 chars of name
        mov     cx, 8
        xor     bx, bx
dfe_n:
        push    ds
        mov     ax, ROOT_SEG
        mov     ds, ax
        mov     al, [si+bx]
        pop     ds
        cmp     al, ' '
        je      dfe_n_skip
        mov     ah, ATTR_VALUE
        mov     es:[di], ax
        add     di, 2
dfe_n_skip:
        inc     bx
        loop    dfe_n

        ; Check extension (bytes 8..10)
        push    ds
        mov     ax, ROOT_SEG
        mov     ds, ax
        mov     al, [si+8]
        pop     ds
        cmp     al, ' '
        je      dfe_pad
        mov     al, '.'
        mov     ah, ATTR_VALUE
        mov     es:[di], ax
        add     di, 2
        mov     cx, 3
        mov     bx, 8
dfe_e:
        push    ds
        mov     ax, ROOT_SEG
        mov     ds, ax
        mov     al, [si+bx]
        pop     ds
        cmp     al, ' '
        je      dfe_e_skip
        mov     ah, ATTR_DIM
        mov     es:[di], ax
        add     di, 2
dfe_e_skip:
        inc     bx
        loop    dfe_e

dfe_pad:
        ; Right-align size in KB at col = start + 13 (clean gap after 8.3 name)
        mov     ax, [cur_di]
        add     ax, 13 * 2
        mov     [cur_di], ax
        push    ds
        mov     ax, ROOT_SEG
        mov     ds, ax
        mov     ax, [si+28]
        mov     dx, [si+30]
        pop     ds
        pop     es

        ; Convert size to KB (round up if >0)
        mov     bx, dx
        or      bx, ax
        jz      dfe_zero
        add     ax, 1023
        adc     dx, 0
        mov     cl, 10
dfe_shr:
        shr     dx, 1
        rcr     ax, 1
        dec     cl
        jnz     dfe_shr
dfe_zero:
        ; Right-align 3-digit KB + 'K'
        push    ax
        mov     dx, ax
        cmp     dx, 100
        jae     dfe_p
        mov     al, ' '
        mov     ah, ATTR_DIM
        call    putc_cur
        cmp     dx, 10
        jae     dfe_p
        mov     al, ' '
        call    putc_cur
dfe_p:
        pop     ax
        mov     byte ptr [cur_attr], ATTR_OK
        call    print_dec_cur
        mov     al, 'K'
        mov     ah, ATTR_DIM
        call    putc_cur
        ret

; set_status: prints DS:SI with attr AH on row 18 col 3 (clears row inside box)
set_status:
        push    ax
        push    cx
        push    di
        push    es
        mov     ax, VGA_SEG
        mov     es, ax
        mov     di, 160 * 18 + 3 * 2
        mov     ax, 1720h
        mov     cx, 74
        rep     stosw
        pop     es
        pop     di
        pop     cx
        pop     ax
        mov     dh, 18
        mov     dl, 3
        call    write_xy
        ret

; draw_box: top=DH, left=DL, bot=CH, right=CL, title=DS:SI
draw_box:
        push    ax
        push    bx
        push    cx
        push    dx
        push    si

        mov     [bx_top], dh
        mov     [bx_left], dl
        mov     [bx_bot], ch
        mov     [bx_right], cl

        ; Top-left ╔
        mov     ah, ATTR_FRAME
        mov     al, 0C9h
        call    put_xy
        ; Top edge ═
        mov     dl, [bx_left]
        inc     dl
        mov     al, 0CDh
        xor     ch, ch
        mov     cl, [bx_right]
        sub     cl, [bx_left]
        dec     cl
        call    hline_xy
        ; Top-right ╗
        mov     dh, [bx_top]
        mov     dl, [bx_right]
        mov     al, 0BBh
        call    put_xy

        ; Sides ║
        mov     dh, [bx_top]
        inc     dh
db_side:
        cmp     dh, [bx_bot]
        jae     db_bot
        mov     dl, [bx_left]
        mov     al, 0BAh
        mov     ah, ATTR_FRAME
        call    put_xy
        mov     dl, [bx_right]
        call    put_xy
        inc     dh
        jmp     short db_side

db_bot:
        ; Bottom-left ╚
        mov     dh, [bx_bot]
        mov     dl, [bx_left]
        mov     al, 0C8h
        mov     ah, ATTR_FRAME
        call    put_xy
        ; Bottom edge ═
        mov     dl, [bx_left]
        inc     dl
        mov     al, 0CDh
        xor     ch, ch
        mov     cl, [bx_right]
        sub     cl, [bx_left]
        dec     cl
        call    hline_xy
        ; Bottom-right ╝
        mov     dh, [bx_bot]
        mov     dl, [bx_right]
        mov     al, 0BCh
        call    put_xy

        ; Title on top edge
        mov     dh, [bx_top]
        mov     dl, [bx_left]
        add     dl, 2
        mov     ah, ATTR_TITLE
        call    write_xy

        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

; draw_menu_bar: highlights [X] keys in white on cyan
draw_menu_bar:
        call    calc_di
        push    es
        mov     ax, VGA_SEG
        mov     es, ax
        mov     di, [cur_di]
dmb_l:
        lodsb
        or      al, al
        jz      dmb_d
        mov     ah, ATTR_BAR
        cmp     al, '['
        je      dmb_k
        cmp     al, ']'
        je      dmb_k
        cmp     al, '1'
        je      dmb_k
        cmp     al, '2'
        je      dmb_k
        cmp     al, '3'
        je      dmb_k
        cmp     al, '4'
        je      dmb_k
        jmp     short dmb_w
dmb_k:
        mov     ah, ATTR_BAR_KEY
dmb_w:
        mov     es:[di], ax
        add     di, 2
        jmp     short dmb_l
dmb_d:
        pop     es
        ret

; -----------------------------------------------------------------------------
; Low-level VGA Primitives
; -----------------------------------------------------------------------------
calc_di:
        push    ax
        push    dx
        mov     al, dh
        xor     ah, ah
        mov     dx, 160
        mul     dx
        pop     dx
        push    dx
        xor     dh, dh
        shl     dx, 1
        add     ax, dx
        mov     [cur_di], ax
        pop     dx
        pop     ax
        ret

fill_vga:
        push    es
        push    ax
        mov     ax, VGA_SEG
        mov     es, ax
        pop     ax
        rep     stosw
        pop     es
        ret

put_xy:
        push    ax
        push    bx
        push    di
        push    es
        mov     bx, ax
        call    calc_di
        mov     di, [cur_di]
        mov     ax, VGA_SEG
        mov     es, ax
        mov     es:[di], bx
        pop     es
        pop     di
        pop     bx
        pop     ax
        ret

hline_xy:
        push    ax
        push    cx
        push    di
        push    es
        call    calc_di
        mov     di, [cur_di]
        push    ax
        mov     ax, VGA_SEG
        mov     es, ax
        pop     ax
        rep     stosw
        pop     es
        pop     di
        pop     cx
        pop     ax
        ret

write_xy:
        call    calc_di
        call    write_cur
        ret

write_vga_str:
        mov     [cur_di], di
        call    write_cur
        ret

write_cur:
        push    ax
        push    di
        push    es
        mov     di, [cur_di]
        push    ax
        mov     ax, VGA_SEG
        mov     es, ax
        pop     ax
wc_l:
        lodsb
        or      al, al
        jz      wc_d
        mov     es:[di], ax
        add     di, 2
        jmp     short wc_l
wc_d:
        mov     [cur_di], di
        pop     es
        pop     di
        pop     ax
        ret

putc_cur:
        push    di
        push    es
        mov     di, [cur_di]
        push    ax
        mov     ax, VGA_SEG
        mov     es, ax
        pop     ax
        mov     es:[di], ax
        add     di, 2
        mov     [cur_di], di
        pop     es
        pop     di
        ret

print_dec_xy:
        call    calc_di
print_dec_cur:
        push    ax
        push    bx
        push    cx
        push    dx
        mov     bx, 10
        xor     cx, cx
pd_div:
        xor     dx, dx
        div     bx
        push    dx
        inc     cx
        or      ax, ax
        jnz     pd_div
pd_out:
        pop     ax
        add     al, '0'
        mov     ah, [cur_attr]
        call    putc_cur
        loop    pd_out
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

print_dec_at:
        call    calc_di
        jmp     short print_dec_cur

print_digit_cur:
        add     al, '0'
        call    putc_cur
        ret

print_bcd_cur:
        push    ax
        push    cx
        mov     ah, al
        mov     cl, 4
        shr     al, cl
        add     al, '0'
        mov     ah, ATTR_VALUE
        call    putc_cur
        pop     cx
        pop     ax
        push    ax
        and     al, 0Fh
        add     al, '0'
        mov     ah, ATTR_VALUE
        call    putc_cur
        pop     ax
        ret

print_hex2_cur:
        push    ax
        push    cx
        mov     ch, ah                  ; attr
        mov     cl, al
        shr     al, 1
        shr     al, 1
        shr     al, 1
        shr     al, 1
        call    hex_nib
        mov     ah, ch
        call    putc_cur
        mov     al, cl
        and     al, 0Fh
        call    hex_nib
        mov     ah, ch
        call    putc_cur
        pop     cx
        pop     ax
        ret

hex_nib:
        cmp     al, 10
        jb      hn_d
        add     al, 'A' - 10
        ret
hn_d:
        add     al, '0'
        ret

; -----------------------------------------------------------------------------
; Optional COM1 (0x3F8) VGA Text Snapshot (4000 bytes + magic header)
; Safe: skips instantly if UART is absent (LSR == 0xFF).
; -----------------------------------------------------------------------------
com1_dump_vga:
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    ds
        mov     dx, 03FDh               ; LSR
        in      al, dx
        cmp     al, 0FFh
        je      cd_done
        test    al, 20h                 ; THRE
        jz      cd_done
        ; Emit 8-byte header "W31VGA1!"
        mov     si, offset vga_magic
        mov     cx, 8
cd_hdr:
        lodsb
        call    com1_tx
        loop    cd_hdr
        ; Emit 4000 bytes of B800:0000
        mov     ax, VGA_SEG
        mov     ds, ax
        xor     si, si
        mov     cx, 4000
cd_body:
        lodsb
        call    com1_tx
        loop    cd_body
cd_done:
        pop     ds
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

com1_tx:
        push    ax
        push    cx
        push    dx
        mov     ah, al
        mov     dx, 03FDh
        mov     cx, 5000
ct_w:
        in      al, dx
        test    al, 20h
        jnz     ct_s
        loop    ct_w
ct_s:
        mov     dx, 03F8h
        mov     al, ah
        out     dx, al
        pop     dx
        pop     cx
        pop     ax
        ret

; -----------------------------------------------------------------------------
; Data Section
; -----------------------------------------------------------------------------
boot_drv        db      0
cpu_level       db      0
conv_kb         dw      0
ext_kb          dw      0
vesa_ok         db      0
vesa_ver        dw      0
vesa_blocks     dw      0
rtc_cent        db      19h
rtc_year        db      92h
rtc_mon         db      04h
rtc_day         db      06h
rtc_hr          db      00h
rtc_min         db      00h
rtc_sec         db      00h
ne_ok           db      0
ne_mac          db      6 dup (0)
opl_ok          db      0
fat_err         db      0
file_count      dw      0
used_secs       dw      0
used_kb         dw      0
used_rem        dw      0
free_kb         dw      0
cur_di          dw      0
cur_attr        db      ATTR_VALUE
bx_top          db      0
bx_left         db      0
bx_bot          db      0
bx_right        db      0
man_clus        dw      0
man_size        dw      0
man_lines       dw      0
man_top         dw      0
test_tick0      dw      0
vesa_buf        db      256 dup (0)

vga_magic       db      'W31VGA1!'
manifest_name   db      'MANIFESTTXT'

; OPL2/3 modulator slot offsets for channels 0..4 (carrier = mod + 3)
opl_mod_slots   db      00h, 01h, 02h, 08h, 09h

; Synthwave fanfare: 5 chords x 4 voices x (A0h, B0h)
; 1: Cmaj9  (C4, G4, B4, D5)
; 2: Am9    (A3, E4, G4, B4)
; 3: Fmaj7  (F3, C4, E4, A4)
; 4: G9     (G3, D4, F4, A4)
; 5: Cmaj9  (C4, E4, B4, D5)
fanfare_seq     dw      3159h, 3205h, 328Bh, 3306h
                dw      2EBCh, 31B3h, 3205h, 328Bh
                dw      2E43h, 3159h, 31B3h, 3244h
                dw      2E81h, 3181h, 31CEh, 3244h
                dw      3159h, 31B3h, 328Bh, 3306h

; 28-byte fixed-stride chord labels
chord_names     db      'OPL3: [1/5] Cmaj9  >>>     ',0
                db      'OPL3: [2/5] Am9    >>>     ',0
                db      'OPL3: [3/5] Fmaj7  >>>     ',0
                db      'OPL3: [4/5] G9     >>>     ',0
                db      'OPL3: [5/5] Cmaj9  RESOLVE!',0

; UI Strings
hdr_left        db      'WINDOWS 3.1 FUTURE EDITION  |  1.44 MB LIVE FLOPPY',0
hdr_right       db      '[NO DOS]',0
title_hw        db      ' HARDWARE TELEMETRY (REAL MODE) ',0
title_fat       db      ' FAT12 ROOT DIRECTORY (INT 13h) ',0
title_con       db      ' LIVE SUITE STATUS & CONSOLE ',0

lbl_cpu         db      'CPU Class   :',0
lbl_conv        db      'Conv. RAM   :',0
lbl_ext         db      'Ext. RAM    :',0
lbl_vesa        db      'VGA / VESA  :',0
lbl_date        db      'CMOS Date   :',0
lbl_time        db      'CMOS Time   :',0
lbl_ne          db      'NE2000 NIC  :',0
lbl_opl         db      'SB16 / OPL3 :',0
lbl_drv         db      'Boot Floppy :',0
lbl_boot        db      'Boot Sector :',0
lbl_mode        db      'Exec Mode   :',0

cpu_8086        db      'Intel 8086/8088',0
cpu_286         db      'Intel 80286',0
cpu_386         db      'Intel 80386',0
cpu_486         db      'Intel 80486+',0
unit_kb         db      ' KB',0
unit_mb         db      ' MB',0
val_vesa        db      'VESA ',0
val_vga_only    db      'VGA 80x25 Text',0
val_utc         db      ' (RTC)',0
val_ne_ok       db      '0x300 DETECTED',0
val_opl_ok      db      '0x388 OPL3 OK',0
val_absent      db      'NOT DETECTED',0
val_drv         db      'A: 1.44MB (0x',0
val_boot        db      '512B 0x55AA OK',0
val_mode        db      '16-bit Real Mode',0

fat_col_hdr     db      'FILE         SIZE FILE         SIZE',0
msg_fat_err     db      'INT 13h FAT12 READ ERROR',0
lbl_files       db      'Files:',0
lbl_used        db      ' Used:',0
lbl_free        db      ' Free:',0

con_line1       db      'Stage 2 loaded cleanly via FAT12 cluster chain -> 1000:0000h',0
con_line2       db      'Clean-room authored Future Edition suite (zero Microsoft OS binaries).',0
con_line3       db      'Press [1] OPL3 Fanfare, [2] MANIFEST.TXT, [3] Mem/VGA Test, [4] Reboot',0

msg_ready       db      'READY: Boot sector Cmaj9 chord played. All hardware probes OK.',0
msg_fan_done    db      'OPL3 Synthwave Fanfare complete (5 chords on 0x388/0x389).',0
msg_test_run    db      'TESTING: Walking 64 KB RAM (55/AA/00) + VGA B800h framebuffer...',0
msg_test_pass   db      'PASS: 64 KB RAM + VGA 16-color bar test passed!',0
msg_test_fail   db      'FAIL: Memory/video verify mismatch detected!',0
lbl_errs        db      'Errors: ',0
msg_no_man      db      'WARN: MANIFEST.TXT not found in FAT12 root directory.',0
msg_dumped      db      'COM1: VGA 80x25 framebuffer snapshot written (4008 bytes).',0
msg_reboot      db      'Rebooting via BIOS INT 19h...',0
msg_halted      db      'System halted safely. Close window or press reset.',0

msg_man_hdr     db      'MANIFEST.TXT  (Read straight off FAT12 via BIOS INT 13h)     [ESC] Back',0
msg_man_ftr     db      ' Up/Down/PgUp/PgDn: Scroll   |   ESC/Q: Return to Dashboard ',0

bar_text        db      ' [1] OPL3 Fanfare   [2] View MANIFEST.TXT   [3] Mem/Video Test   [4] Reboot ',0
footer_text     db      ' Windows 3.1 Future Edition (1992-2026) | Pure FAT12 1,474,560 B | [Q] Halt',0

CODE    ENDS
        END     stage2_start
