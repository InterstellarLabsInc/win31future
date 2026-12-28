PAGE 58,132
TITLE CLKVXD.ASM -- Ring-0 INT 21h Syscall & Fault Telemetry VxD (ID 7A1Ch)

	.386p

	.XLIST
	INCLUDE VMM.Inc
	INCLUDE Debug.Inc
	.LIST

CLKVXD_Device_ID EQU 7A1Ch
CLKVXD_SIG       EQU 434C4B31h	; 'CLK1'

HOOK_BIT_INT21   EQU 01h
HOOK_BIT_PMGP    EQU 02h

Declare_Virtual_Device CLKVXD, 1, 0, CLKVXD_Control, CLKVXD_Device_ID, \
		       Undefined_Init_Order, , CLKVXD_PM_API

VxD_LOCKED_DATA_SEG
	dwHookFlags	dd	0
	dwApiCalls	dd	0
	dwBootTick	dd	0
	dwBucketTick	dd	0
	dwBucketIdx	dd	0
	dwCurBucketCnt	dd	0
	dwPeakPerTick	dd	0
	dwCntOpen	dd	0
	dwCntRead	dd	0
	dwCntWrite	dd	0
	dwCntExec	dd	0
	dwCntOther	dd	0
	dwCntTotal	dd	0
	dwFaultGP	dd	0
	dwPrevGP	dd	0
	dwBuckets	dd	8 dup (0)
VxD_LOCKED_DATA_ENDS

VxD_ICODE_SEG
BeginProc CLKVXD_Device_Init
	VMMcall Get_System_Time
	mov	[dwBootTick], eax
	mov	[dwBucketTick], eax

	; Hook V86 INT 21h chain (safe read-only counter, always chains STC)
	mov	eax, 21h
	mov	esi, OFFSET32 CLKVXD_Int21_Hook
	VMMcall Hook_V86_Int_Chain
	jc	SHORT cdi_no21
	or	[dwHookFlags], HOOK_BIT_INT21
cdi_no21:

	; Hook Protected-Mode #GP fault (0Dh) strictly to count, always chains
	mov	eax, 0Dh
	mov	esi, OFFSET32 CLKVXD_GP_Hook
	VMMcall Hook_PM_Fault
	jc	SHORT cdi_nogp
	mov	[dwPrevGP], esi
	or	[dwHookFlags], HOOK_BIT_PMGP
cdi_nogp:

	clc
	ret
EndProc CLKVXD_Device_Init
VxD_ICODE_ENDS

VxD_LOCKED_CODE_SEG
BeginProc CLKVXD_Control
	Control_Dispatch Device_Init, CLKVXD_Device_Init
	clc
	ret
EndProc CLKVXD_Control

; Safe V86 INT 21h syscall counter (never modifies client state, always chains)
BeginProc CLKVXD_Int21_Hook, High_Freq
	pushad
	movzx	eax, [ebp.Client_AH]
	cmp	eax, 3Dh		; OPEN
	je	SHORT ci21_open
	cmp	eax, 3Ch		; CREATE
	je	SHORT ci21_open
	cmp	eax, 5Bh		; CREATE NEW
	je	SHORT ci21_open
	cmp	eax, 6Ch		; EXTENDED OPEN
	je	SHORT ci21_open
	cmp	eax, 3Fh		; READ
	je	SHORT ci21_read
	cmp	eax, 40h		; WRITE
	je	SHORT ci21_write
	cmp	eax, 4Bh		; EXEC
	je	SHORT ci21_exec
	inc	[dwCntOther]
	jmp	SHORT ci21_tick
ci21_open:
	inc	[dwCntOpen]
	jmp	SHORT ci21_tick
ci21_read:
	inc	[dwCntRead]
	jmp	SHORT ci21_tick
ci21_write:
	inc	[dwCntWrite]
	jmp	SHORT ci21_tick
ci21_exec:
	inc	[dwCntExec]
ci21_tick:
	inc	[dwCntTotal]
	inc	[dwCurBucketCnt]

	VMMcall Get_System_Time
	mov	edx, eax
	sub	edx, [dwBucketTick]
	cmp	edx, 1000		; 1-second rolling bucket window
	jb	SHORT ci21_done
	mov	[dwBucketTick], eax
	mov	eax, [dwCurBucketCnt]
	mov	ecx, [dwBucketIdx]
	mov	[dwBuckets + ecx*4], eax
	cmp	eax, [dwPeakPerTick]
	jbe	SHORT ci21_nopeak
	mov	[dwPeakPerTick], eax
ci21_nopeak:
	inc	ecx
	and	ecx, 7
	mov	[dwBucketIdx], ecx
	mov	[dwCurBucketCnt], 0
ci21_done:
	popad
	stc				; Always pass INT 21h down the chain
	ret
EndProc CLKVXD_Int21_Hook

; Safe PM #GP fault counter (preserves all regs and flags, always chains)
BeginProc CLKVXD_GP_Hook, High_Freq
	pushfd
	inc	[dwFaultGP]
	cmp	[dwPrevGP], 0
	jz	SHORT cgp_ret
	popfd
	jmp	[dwPrevGP]
cgp_ret:
	popfd
	ret
EndProc CLKVXD_GP_Hook

; Pack two 32-bit buckets (esi, esi+1) into eax as low16 | (high16 << 16)
BeginProc CLKVXD_Pack2
	mov	eax, [dwBuckets + esi*4]
	cmp	eax, 0FFFFh
	jbe	SHORT cp2_lo
	mov	eax, 0FFFFh
cp2_lo:
	mov	edx, [dwBuckets + esi*4 + 4]
	cmp	edx, 0FFFFh
	jbe	SHORT cp2_hi
	mov	edx, 0FFFFh
cp2_hi:
	shl	edx, 16
	or	eax, edx
	ret
EndProc CLKVXD_Pack2

; Protected-Mode API (INT 2Fh AX=1684h BX=7A1Ch)
;   fn 0: EAX=sig, EBX=cntOpen,    ECX=cntRead,     EDX=cntWrite
;   fn 1: EAX=sig, EBX=cntExec,    ECX=cntOther,    EDX=cntTotal
;   fn 2: EAX=sig, EBX=hookFlags,  ECX=apiCalls,    EDX=curTick
;   fn 3: EAX=sig, EBX=curBktCnt,  ECX=peakPerTick, EDX=bucketIdx
;   fn 4: EAX=sig, EBX=bkt0|1,     ECX=bkt2|3,      EDX=bkt4|5
;   fn 5: EAX=sig, EBX=bkt6|7,     ECX=faultGP,     EDX=bootTick
;   fn 6: reset counters; EAX=sig, EBX=hookFlags,   ECX=0, EDX=0
BeginProc CLKVXD_PM_API
	inc	[dwApiCalls]
	movzx	eax, [ebp.Client_AX]
	cmp	eax, 1
	je	SHORT cpa_fn1
	cmp	eax, 2
	je	SHORT cpa_fn2
	cmp	eax, 3
	je	SHORT cpa_fn3
	cmp	eax, 4
	je	cpa_fn4
	cmp	eax, 5
	je	cpa_fn5
	cmp	eax, 6
	je	cpa_fn6

	mov	eax, [dwCntOpen]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwCntRead]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwCntWrite]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], CLKVXD_SIG
	ret

cpa_fn1:
	mov	eax, [dwCntExec]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwCntOther]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwCntTotal]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], CLKVXD_SIG
	ret

cpa_fn2:
	mov	eax, [dwHookFlags]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwApiCalls]
	mov	[ebp.Client_ECX], eax
	VMMcall Get_System_Time
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], CLKVXD_SIG
	ret

cpa_fn3:
	mov	eax, [dwCurBucketCnt]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwPeakPerTick]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwBucketIdx]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], CLKVXD_SIG
	ret

cpa_fn4:
	mov	esi, 0
	call	CLKVXD_Pack2
	mov	[ebp.Client_EBX], eax
	mov	esi, 2
	call	CLKVXD_Pack2
	mov	[ebp.Client_ECX], eax
	mov	esi, 4
	call	CLKVXD_Pack2
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], CLKVXD_SIG
	ret

cpa_fn5:
	mov	esi, 6
	call	CLKVXD_Pack2
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwFaultGP]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwBootTick]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], CLKVXD_SIG
	ret

cpa_fn6:
	xor	eax, eax
	mov	[dwCntOpen], eax
	mov	[dwCntRead], eax
	mov	[dwCntWrite], eax
	mov	[dwCntExec], eax
	mov	[dwCntOther], eax
	mov	[dwCntTotal], eax
	mov	[dwCurBucketCnt], eax
	mov	[dwPeakPerTick], eax
	mov	[dwBucketIdx], eax
	mov	[dwFaultGP], eax
	mov	edi, OFFSET32 dwBuckets
	mov	ecx, 8
	cld
	rep	stosd
	mov	eax, [dwHookFlags]
	mov	[ebp.Client_EBX], eax
	mov	[ebp.Client_ECX], 0
	mov	[ebp.Client_EDX], 0
	mov	[ebp.Client_EAX], CLKVXD_SIG
	ret
EndProc CLKVXD_PM_API

VxD_LOCKED_CODE_ENDS

	END
