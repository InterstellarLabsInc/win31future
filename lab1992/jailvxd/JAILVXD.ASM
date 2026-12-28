PAGE 58,132
TITLE JAILVXD.ASM -- Ring-0 C:\TMP\ Write-Jail Policy VxD (ID 7A1Dh)

	.386p

	.XLIST
	INCLUDE VMM.Inc
	INCLUDE Debug.Inc
	.LIST

JAILVXD_Device_ID EQU 7A1Dh
JAILVXD_SIG       EQU 4A41494Ch	; 'JAIL'

Declare_Virtual_Device JAILVXD, 1, 0, JAILVXD_Control, JAILVXD_Device_ID, \
		       Undefined_Init_Order, , JAILVXD_PM_API

VxD_LOCKED_DATA_SEG
	dwEnabled	dd	1	; Monitor/log mode ON by default
	dwEnforce	dd	0	; Strict block OFF by default (safe!)
	dwHookOk	dd	0
	dwApiCalls	dd	0
	dwBootTick	dd	0
	dwJailChecked	dd	0
	dwJailAllowed	dd	0
	dwJailOutside	dd	0
	dwWritesTotal	dd	0
	dwBlockedCount	dd	0
	bLastPath	db	12 dup (0)
VxD_LOCKED_DATA_ENDS

VxD_ICODE_SEG
BeginProc JAILVXD_Device_Init
	VMMcall Get_System_Time
	mov	[dwBootTick], eax

	mov	eax, 21h
	mov	esi, OFFSET32 JAILVXD_Int21_Hook
	VMMcall Hook_V86_Int_Chain
	jc	SHORT jdi_nohook
	mov	[dwHookOk], 1
jdi_nohook:
	clc
	ret
EndProc JAILVXD_Device_Init
VxD_ICODE_ENDS

VxD_LOCKED_CODE_SEG
BeginProc JAILVXD_Control
	Control_Dispatch Device_Init, JAILVXD_Device_Init
	clc
	ret
EndProc JAILVXD_Control

; Helper: check if ASCIIZ string at linear ESI contains "\TMP\" or starts "TMP\"
; Case-insensitive. Returns CF=0 if inside TMP jail, CF=1 if outside.
BeginProc JAILVXD_Check_Path
	pushad
	xor	ecx, ecx		; scan index up to 31
jcp_loop:
	cmp	ecx, 31
	jae	SHORT jcp_outside
	mov	al, [esi + ecx]
	or	al, al
	jz	SHORT jcp_outside
	; Check for leading "TMP\" at ecx == 0
	or	ecx, ecx
	jnz	SHORT jcp_chk_slash
	mov	bl, al
	or	bl, 20h
	cmp	bl, 't'
	jne	SHORT jcp_chk_slash
	mov	bl, [esi + 1]
	or	bl, 20h
	cmp	bl, 'm'
	jne	SHORT jcp_next
	mov	bl, [esi + 2]
	or	bl, 20h
	cmp	bl, 'p'
	jne	SHORT jcp_next
	mov	bl, [esi + 3]
	cmp	bl, '\'
	je	SHORT jcp_inside
	or	bl, bl
	jz	SHORT jcp_inside
jcp_chk_slash:
	cmp	al, '\'
	jne	SHORT jcp_next
	mov	bl, [esi + ecx + 1]
	or	bl, 20h
	cmp	bl, 't'
	jne	SHORT jcp_next
	mov	bl, [esi + ecx + 2]
	or	bl, 20h
	cmp	bl, 'm'
	jne	SHORT jcp_next
	mov	bl, [esi + ecx + 3]
	or	bl, 20h
	cmp	bl, 'p'
	jne	SHORT jcp_next
	mov	bl, [esi + ecx + 4]
	cmp	bl, '\'
	je	SHORT jcp_inside
	or	bl, bl
	jz	SHORT jcp_inside
jcp_next:
	inc	ecx
	jmp	SHORT jcp_loop
jcp_inside:
	popad
	clc
	ret
jcp_outside:
	popad
	stc
	ret
EndProc JAILVXD_Check_Path

; Copy up to 12 bytes from linear ESI to bLastPath
BeginProc JAILVXD_Save_Last
	pushad
	xor	ecx, ecx
jsl_lp:
	cmp	ecx, 12
	jae	SHORT jsl_done
	mov	al, [esi + ecx]
	or	al, al
	jz	SHORT jsl_pad
	mov	[bLastPath + ecx], al
	inc	ecx
	jmp	SHORT jsl_lp
jsl_pad:
	cmp	ecx, 12
	jae	SHORT jsl_done
	mov	byte ptr [bLastPath + ecx], 0
	inc	ecx
	jmp	SHORT jsl_pad
jsl_done:
	popad
	ret
EndProc JAILVXD_Save_Last

; Safe V86 INT 21h write-jail monitor (strict blocking OFF by default)
BeginProc JAILVXD_Int21_Hook, High_Freq
	pushad
	cmp	[dwEnabled], 0
	je	ji21_chain

	movzx	eax, [ebp.Client_AH]
	cmp	eax, 40h		; WRITE handle
	jne	SHORT ji21_chk_path
	inc	[dwWritesTotal]
	jmp	ji21_chain

ji21_chk_path:
	; Check path-bearing mutating DOS calls
	cmp	eax, 3Ch		; CREATE
	je	ji21_dx
	cmp	eax, 5Bh		; CREATE NEW
	je	ji21_dx
	cmp	eax, 41h		; DELETE
	je	ji21_dx
	cmp	eax, 56h		; RENAME
	je	ji21_dx
	cmp	eax, 3Dh		; OPEN (check write bits)
	jne	SHORT ji21_chk43
	mov	al, [ebp.Client_AL]
	and	al, 03h
	jz	ji21_chain		; Read-only open allowed
	jmp	SHORT ji21_dx
ji21_chk43:
	cmp	eax, 43h		; CHMOD (AL=1 set)
	jne	SHORT ji21_chk6c
	cmp	[ebp.Client_AL], 1
	jne	ji21_chain
	jmp	SHORT ji21_dx
ji21_chk6c:
	cmp	eax, 6Ch		; EXTENDED OPEN (DS:SI)
	jne	SHORT ji21_chain
	mov	al, [ebp.Client_BL]
	and	al, 03h
	jz	SHORT ji21_chain
	movzx	esi, [ebp.Client_SI]
	jmp	SHORT ji21_linear

ji21_dx:
	movzx	esi, [ebp.Client_DX]

ji21_linear:
	movzx	eax, [ebp.Client_DS]
	shl	eax, 4
	add	esi, eax
	cmp	esi, 0FFFD0h		; Bounds guard inside V86 1MB space
	jae	SHORT ji21_chain

	inc	[dwJailChecked]
	call	JAILVXD_Check_Path
	jnc	SHORT ji21_allow

	inc	[dwJailOutside]
	call	JAILVXD_Save_Last

	cmp	[dwEnforce], 0
	je	SHORT ji21_chain

	; Strict block mode (only when explicitly enabled via PM_API fn7)
	inc	[dwBlockedCount]
	mov	[ebp.Client_AX], 5	; DOS Error 5: Access Denied
	or	[ebp.Client_Flags], 1	; Set CF=1
	popad
	clc				; Swallow call
	ret

ji21_allow:
	inc	[dwJailAllowed]
ji21_chain:
	popad
	stc				; Pass INT 21h down the chain
	ret
EndProc JAILVXD_Int21_Hook

; Protected-Mode API (INT 2Fh AX=1684h BX=7A1Dh)
;   fn 0: EAX=sig, EBX=state,       ECX=jailAllowed, EDX=jailOutside
;         state: bit0=enabled, bit1=enforce, bit8=hookOk
;   fn 1: EAX=sig, EBX=jailChecked, ECX=writesTotal, EDX=blockedCount
;   fn 2: EAX=sig, EBX=apiCalls,    ECX=bootTick,    EDX=curTick
;   fn 3: EAX=sig, EBX/ECX/EDX=12-byte last outside path
;   fn 4: enable monitor mode (enabled=1, enforce=0) -> returns fn0
;   fn 5: disable (enabled=0, enforce=0) -> returns fn0
;   fn 6: reset counters -> returns fn0
;   fn 7: enable strict enforce mode (enabled=1, enforce=1) -> returns fn0
BeginProc JAILVXD_PM_API
	inc	[dwApiCalls]
	movzx	eax, [ebp.Client_AX]
	cmp	eax, 1
	je	jpa_fn1
	cmp	eax, 2
	je	jpa_fn2
	cmp	eax, 3
	je	jpa_fn3
	cmp	eax, 4
	je	jpa_fn4
	cmp	eax, 5
	je	jpa_fn5
	cmp	eax, 6
	je	jpa_fn6
	cmp	eax, 7
	je	jpa_fn7

jpa_fn0:
	mov	eax, [dwEnabled]
	and	eax, 1
	mov	edx, [dwEnforce]
	and	edx, 1
	shl	edx, 1
	or	eax, edx
	mov	edx, [dwHookOk]
	shl	edx, 8
	or	eax, edx
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwJailAllowed]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwJailOutside]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], JAILVXD_SIG
	ret

jpa_fn1:
	mov	eax, [dwJailChecked]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwWritesTotal]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwBlockedCount]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], JAILVXD_SIG
	ret

jpa_fn2:
	mov	eax, [dwApiCalls]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwBootTick]
	mov	[ebp.Client_ECX], eax
	VMMcall Get_System_Time
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], JAILVXD_SIG
	ret

jpa_fn3:
	mov	eax, dword ptr [bLastPath]
	mov	[ebp.Client_EBX], eax
	mov	eax, dword ptr [bLastPath + 4]
	mov	[ebp.Client_ECX], eax
	mov	eax, dword ptr [bLastPath + 8]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], JAILVXD_SIG
	ret

jpa_fn4:
	mov	[dwEnabled], 1
	mov	[dwEnforce], 0
	jmp	jpa_fn0

jpa_fn5:
	mov	[dwEnabled], 0
	mov	[dwEnforce], 0
	jmp	jpa_fn0

jpa_fn6:
	xor	eax, eax
	mov	[dwJailChecked], eax
	mov	[dwJailAllowed], eax
	mov	[dwJailOutside], eax
	mov	[dwWritesTotal], eax
	mov	[dwBlockedCount], eax
	mov	dword ptr [bLastPath], eax
	mov	dword ptr [bLastPath + 4], eax
	mov	dword ptr [bLastPath + 8], eax
	jmp	jpa_fn0

jpa_fn7:
	mov	[dwEnabled], 1
	mov	[dwEnforce], 1
	jmp	jpa_fn0
EndProc JAILVXD_PM_API

VxD_LOCKED_CODE_ENDS

	END
