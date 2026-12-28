; =============================================================================
; lab1992/boot144.asm - Windows 3.1 Future Edition 1.44 MB FAT12 Boot Sector
; =============================================================================
; Assembles with genuine 1992 MASM 5.10 + LINK + EXE2BIN into an exact
; 512-byte BIOS boot sector (valid 0x55AA signature, standard 1.44 MB BPB).
;
; Behavior:
;   1. Initializes DS=ES=07C0h, SS=0000h, SP=7C00h (position-safe for 0000:7C00
;      or 07C0:0000 BIOS entry).
;   2. Switches to VGA 80x25 text mode and prints a cyan/white banner directly
;      to B800h video RAM.
;   3. Plays a live Yamaha OPL3 (0x388/0x389) Cmaj9 startup chord (C4-E4-G4-B4-D5).
;   4. Reads the real FAT12 root directory (LBA 19, 14 sectors) and FAT1
;      (LBA 1, 9 sectors) via BIOS INT 13h AH=02h.
;   5. Locates STAGE2.BIN, follows its real FAT12 cluster chain, loads it to
;      1000:0000h, and far-jumps cleanly with DL = boot drive.
; =============================================================================

CODE    SEGMENT
        ASSUME  CS:CODE, DS:CODE, ES:CODE
        ORG     0

start_org:
        jmp     short entry
        nop

; --- Standard 1.44 MB FAT12 BIOS Parameter Block (bytes 03h..3Dh) ---
oem_id          db      'W31F1992'
bytes_per_sec   dw      512
sec_per_clus    db      1
reserved_secs   dw      1
num_fats        db      2
root_entries    dw      224
total_secs_16   dw      2880
media_desc      db      0F0h
secs_per_fat    dw      9
secs_per_track  dw      18
num_heads       dw      2
hidden_secs     dd      0
total_secs_32   dd      0
boot_drv        db      0
reserved_ebpb   db      0
ext_boot_sig    db      29h
volume_id       dd      19920406h
volume_label    db      'WIN31FUTURE'
fs_type         db      'FAT12   '

; --- Boot Code Entry (offset 03Eh) ---
entry:
        cli
        mov     ax, 07C0h
        mov     ds, ax
        xor     ax, ax
        mov     ss, ax
        mov     sp, 7C00h
        sti
        mov     [boot_drv], dl

        ; Set VGA 80x25 16-color text mode
        mov     ax, 0003h
        int     10h

        ; Draw crisp cyan/bright-white banner directly to B800:0000
        mov     ax, 0B800h
        mov     es, ax
        xor     di, di
        mov     ax, 1F20h               ; blue background, bright white space
        mov     cx, 80
        rep     stosw

        mov     di, 4
        mov     si, offset msg_title
        mov     ah, 1Fh
        call    put_vga

        mov     di, 160*2 + 4
        mov     si, offset msg_opl
        mov     ah, 0Bh                 ; bright cyan
        call    put_vga

        ; --- Play live Yamaha OPL3 Cmaj9 chord on 0x388/0x389 ---
        mov     si, offset chord_tbl
        xor     cx, cx                  ; channel 0..4
ch_loop:
        lodsb                           ; AL = modulator slot offset
        mov     bl, al                  ; BL = mod slot, BL+3 = car slot

        ; Apply compact 8-entry FM electric-piano patch table
        push    si
        mov     si, offset opl_patch
        mov     di, 8
patch_l:
        lodsw                           ; AL = reg offset, AH = value
        add     al, bl
        call    opl_wr
        dec     di
        jnz     patch_l
        pop     si

        mov     al, cl
        add     al, 0C0h
        mov     ah, 02h                 ; gentle FM feedback
        call    opl_wr

        lodsb                           ; AH = A0h value (fnum low)
        mov     ah, al
        mov     al, cl
        add     al, 0A0h
        call    opl_wr

        lodsb                           ; AH = B0h value (key-on | block | fnum hi)
        mov     ah, al
        mov     al, cl
        add     al, 0B0h
        call    opl_wr

        inc     cx
        cmp     cx, 5
        jb      ch_loop

        ; --- Read FAT12 Root Directory (LBA 19, 14 sectors) -> 0800:0000 ---
        mov     ax, 0800h
        mov     es, ax
        xor     bx, bx
        mov     ax, 19
        mov     dl, 14
        call    read_lba
        jc      boot_err

        ; --- Search 224 entries for 'STAGE2  BIN' ---
        xor     di, di
        mov     cx, 224
find_loop:
        push    cx
        push    di
        mov     si, offset stage2_name
        mov     cx, 11
        repe    cmpsb
        pop     di
        pop     cx
        je      found_stage2
        add     di, 32
        loop    find_loop
        jmp     short boot_err

found_stage2:
        mov     bp, es:[di+26]          ; BP = first cluster of STAGE2.BIN

        ; --- Read FAT1 (LBA 1, 9 sectors) -> 09C0:0000 ---
        mov     ax, 09C0h
        mov     es, ax
        xor     bx, bx
        mov     ax, 1
        mov     dl, 9
        call    read_lba
        jc      boot_err

        ; --- Follow FAT12 cluster chain -> 1000:0000 ---
        mov     ax, 1000h
        mov     es, ax
        xor     bx, bx
load_clus:
        mov     ax, bp
        add     ax, 31                  ; LBA = cluster + 31 (cluster 2 = LBA 33)
        mov     dl, 1
        call    read_lba
        jc      boot_err
        add     bx, 512

        ; Next FAT12 cluster lookup in 09C0:0000
        push    ds
        mov     ax, 09C0h
        mov     ds, ax
        mov     si, bp
        shr     si, 1
        add     si, bp                  ; SI = clus + clus/2
        mov     ax, [si]
        pop     ds
        test    bp, 1
        jz      even_clus
        mov     cl, 4
        shr     ax, cl
        jmp     short next_check
even_clus:
        and     ax, 0FFFh
next_check:
        mov     bp, ax
        cmp     bp, 0FF8h
        jb      load_clus

        ; --- Jump cleanly to Stage 2 at 1000:0000 with DL = boot drive ---
        mov     dl, [boot_drv]
        mov     ax, 1000h
        push    ax
        xor     ax, ax
        push    ax
        retf

boot_err:
        mov     si, offset msg_err
        mov     ax, 0B800h
        mov     es, ax
        mov     di, 160*5 + 4
        mov     ah, 4Fh
        call    put_vga
        xor     ah, ah
        int     16h
        int     19h

; put_vga: write ASCIIZ string at DS:SI to ES:DI with attribute AH
put_vga:
pv_l:
        lodsb
        or      al, al
        jz      pv_d
        stosw
        jmp     short pv_l
pv_d:
        ret

; opl_wr: write AH to OPL register AL on 0x388/0x389 with hardware waits
opl_wr:
        push    cx
        push    dx
        mov     dx, 0388h
        out     dx, al
        mov     cx, 6
ow_1:
        in      al, dx
        loop    ow_1
        inc     dx
        mov     al, ah
        out     dx, al
        dec     dx
        mov     cx, 35
ow_2:
        in      al, dx
        loop    ow_2
        pop     dx
        pop     cx
        ret

; read_lba: read DL sectors from LBA AX into ES:BX (same-track only)
read_lba:
        push    cx
        push    dx
        push    bx                      ; save caller buffer offset
        xor     dh, dh
        push    dx                      ; save sector count
        xor     dx, dx
        mov     bx, 18                  ; sectors per track
        div     bx                      ; AX = total tracks, DX = sec0
        inc     dl
        mov     cl, dl                  ; CL = 1-based sector
        xor     dx, dx
        mov     bx, 2                   ; heads
        div     bx                      ; AX = cyl, DX = head
        mov     ch, al                  ; CH = cylinder
        mov     dh, dl                  ; DH = head
        pop     ax                      ; AL = sector count
        pop     bx                      ; restore caller buffer offset
        mov     dl, [boot_drv]
        mov     ah, 02h
        int     13h
        pop     dx
        pop     cx
        ret

; --- Data ---
stage2_name     db      'STAGE2  BIN'
; OPL3 Cmaj9 chord: (mod_slot, A0_low, B0_keyon_blk_hi)
; C4(261.6Hz=0159h), E4(329.6Hz=01B3h), G4(392.0Hz=0205h),
; B4(493.9Hz=028Bh), D5(587.3Hz=0306h) all in block 4
chord_tbl       db      00h, 59h, 31h
                db      01h, 0B3h, 31h
                db      02h, 05h, 32h
                db      08h, 8Bh, 32h
                db      09h, 06h, 33h

; OPL2/3 FM patch: (reg_offset, value) for mod (+0) and car (+3)
opl_patch       db      20h, 21h, 40h, 48h, 60h, 0F1h, 80h, 54h
                db      23h, 21h, 43h, 0Eh, 63h, 0E1h, 83h, 34h

msg_title       db      'Win3.1 Future 1.44MB',0
msg_opl         db      'OPL3 Cmaj9 + FAT12',0
msg_err         db      'ERR',0

        ; Compile-time overflow check + exact 512-byte boot signature
        db      (510 - ($ - start_org)) dup (0)
        dw      0AA55h

CODE    ENDS
        END     start_org
