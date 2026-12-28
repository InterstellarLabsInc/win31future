;       S3 Trio64 / VESA 64KB Bank Switching for Windows 3.1 Future Edition
.286
        public  bank_select

        public  set_bank
        public  set_bank_select
        public  far_set_bank_select

sBegin  Data

        public bank_select_byte
bank_select_byte label byte
bank_select         db      0FFh        ;currently selected 64KB bank

sEnd    Data

sBegin  Code
        assumes cs,Code

;       Internal helper: program S3 Trio64 64KB window bank from BL
;       Entry: BL = 64KB bank (0..63), destroys AX, DX
s3_program_bank proc near
        mov     dx,03D4h
        mov     ax,4838h                ;unlock S3 CR30-CR37
        out     dx,ax
        mov     ax,0A539h               ;unlock S3 CR40-CRFF
        out     dx,ax
        mov     al,35h                  ;CR35: bits 3..0 = bank bits 3..0
        mov     ah,bl
        and     ah,0Fh
        out     dx,ax
        mov     al,51h                  ;CR51: bits 3..2 = bank bits 5..4
        out     dx,al
        inc     dx
        in      al,dx
        and     al,0F3h
        mov     ah,bl
        shr     ah,2
        and     ah,0Ch
        or      al,ah
        out     dx,al
        ret
s3_program_bank endp

far_set_bank_select proc far
        push    ds
        push    ax

        mov     ax,DGROUP
        mov     ds,ax
        mov     ds:[bank_select],dl

        push    bx
        push    dx
        EnterCrit
        mov     bl,dl
        call    s3_program_bank
        LeaveCrit a
        pop     dx
        pop     bx

far_sbs_exit:
        pop     ax
        pop     ds
        ret
far_set_bank_select endp

set_bank_select proc near
        push    ds
        push    ax

        mov     ax,DGROUP
        mov     ds,ax
        mov     ds:[bank_select],dl

        push    bx
        push    dx
        EnterCrit
        mov     bl,dl
        call    s3_program_bank
        LeaveCrit a
        pop     dx
        pop     bx

sbs_exit:
        pop     ax
        pop     ds
        ret
set_bank_select endp

set_bank proc near
        push    ds
        push    ax
        push    bx
        push    dx

        mov     ax,DGROUP
        mov     ds,ax
        mov     ds:[bank_select],dl
        EnterCrit
        mov     bl,dl
        call    s3_program_bank
        LeaveCrit a

        pop     dx
        pop     bx
        pop     ax
        pop     ds
        ret
set_bank endp

sEnd Code
