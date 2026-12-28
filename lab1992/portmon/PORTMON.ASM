PAGE 58,132
TITLE PORTMON.ASM -- Ring-0 I/O Port Monitor VxD for Windows 3.1 Enhanced Mode

	.386p

	.XLIST
	INCLUDE VMM.Inc
	INCLUDE Debug.Inc
	.LIST

PORTMON_Device_ID EQU 7A1Ah

PORT_VGA_WIDX	EQU	3C8h
PORT_VGA_DATA	EQU	3C9h
PORT_OPL_ADDR	EQU	388h
PORT_OPL_DATA	EQU	389h
PORT_PIT_CH0	EQU	040h
PORT_KBD_DATA	EQU	060h

HOOK_BIT_3C8	EQU	01h
HOOK_BIT_3C9	EQU	02h
HOOK_BIT_388	EQU	04h
HOOK_BIT_389	EQU	08h
HOOK_BIT_040	EQU	10h
HOOK_BIT_060	EQU	20h

PORTMON_SIG	EQU	504D3130h	; 'PM10'

Declare_Virtual_Device PORTMON, 1, 0, PORTMON_Control, PORTMON_Device_ID, \
		       Undefined_Init_Order, , PORTMON_PM_API

VxD_LOCKED_DATA_SEG
	dwHookMask	dd	0
	dwApiCalls	dd	0
	dwTotalHits	dd	0
	dwCnt3C8	dd	0
	dwCnt3C9	dd	0
	dwCnt388	dd	0
	dwCnt389	dd	0
	dwCnt040	dd	0
	dwCnt060	dd	0
	dwBootTick	dd	0
VxD_LOCKED_DATA_ENDS

VxD_ICODE_SEG
BeginProc PORTMON_Device_Init
	VMMcall Get_System_Time
	mov	[dwBootTick], eax

	mov	edx, PORT_VGA_WIDX
	mov	esi, OFFSET32 PORTMON_Trap_3C8
	VMMcall Install_IO_Handler
	jc	SHORT pmi_no_3c8
	or	[dwHookMask], HOOK_BIT_3C8
pmi_no_3c8:

	mov	edx, PORT_VGA_DATA
	mov	esi, OFFSET32 PORTMON_Trap_3C9
	VMMcall Install_IO_Handler
	jc	SHORT pmi_no_3c9
	or	[dwHookMask], HOOK_BIT_3C9
pmi_no_3c9:

	mov	edx, PORT_OPL_ADDR
	mov	esi, OFFSET32 PORTMON_Trap_388
	VMMcall Install_IO_Handler
	jc	SHORT pmi_no_388
	or	[dwHookMask], HOOK_BIT_388
pmi_no_388:

	mov	edx, PORT_OPL_DATA
	mov	esi, OFFSET32 PORTMON_Trap_389
	VMMcall Install_IO_Handler
	jc	SHORT pmi_no_389
	or	[dwHookMask], HOOK_BIT_389
pmi_no_389:

	mov	edx, PORT_PIT_CH0
	mov	esi, OFFSET32 PORTMON_Trap_040
	VMMcall Install_IO_Handler
	jc	SHORT pmi_no_040
	or	[dwHookMask], HOOK_BIT_040
pmi_no_040:

	mov	edx, PORT_KBD_DATA
	mov	esi, OFFSET32 PORTMON_Trap_060
	VMMcall Install_IO_Handler
	jc	SHORT pmi_no_060
	or	[dwHookMask], HOOK_BIT_060
pmi_no_060:

	clc
	ret
EndProc PORTMON_Device_Init
VxD_ICODE_ENDS

VxD_LOCKED_CODE_SEG
BeginProc PORTMON_Control
	Control_Dispatch Device_Init, PORTMON_Device_Init
	clc
	ret
EndProc PORTMON_Control

; Common I/O passthrough: ECX = IO type, EDX = port, EAX = data on output
BeginProc PORTMON_Forward_IO
	test	ecx, Output
	jnz	SHORT pmf_out
	test	ecx, Dword_IO
	jnz	SHORT pmf_ind
	test	ecx, Word_IO
	jnz	SHORT pmf_inw
	in	al, dx
	ret
pmf_inw:
	in	ax, dx
	ret
pmf_ind:
	in	eax, dx
	ret
pmf_out:
	test	ecx, Dword_IO
	jnz	SHORT pmf_outd
	test	ecx, Word_IO
	jnz	SHORT pmf_outw
	out	dx, al
	ret
pmf_outw:
	out	dx, ax
	ret
pmf_outd:
	out	dx, eax
	ret
EndProc PORTMON_Forward_IO

BeginProc PORTMON_Trap_3C8, High_Freq
	inc	[dwCnt3C8]
	inc	[dwTotalHits]
	jmp	PORTMON_Forward_IO
EndProc PORTMON_Trap_3C8

BeginProc PORTMON_Trap_3C9, High_Freq
	inc	[dwCnt3C9]
	inc	[dwTotalHits]
	jmp	PORTMON_Forward_IO
EndProc PORTMON_Trap_3C9

BeginProc PORTMON_Trap_388, High_Freq
	inc	[dwCnt388]
	inc	[dwTotalHits]
	jmp	PORTMON_Forward_IO
EndProc PORTMON_Trap_388

BeginProc PORTMON_Trap_389, High_Freq
	inc	[dwCnt389]
	inc	[dwTotalHits]
	jmp	PORTMON_Forward_IO
EndProc PORTMON_Trap_389

BeginProc PORTMON_Trap_040, High_Freq
	inc	[dwCnt040]
	inc	[dwTotalHits]
	jmp	PORTMON_Forward_IO
EndProc PORTMON_Trap_040

BeginProc PORTMON_Trap_060, High_Freq
	inc	[dwCnt060]
	inc	[dwTotalHits]
	jmp	PORTMON_Forward_IO
EndProc PORTMON_Trap_060

; Protected-Mode API (INT 2Fh AX=1684h BX=7A1Ah)
;   Client_AX = 0: EAX=sig, EBX=hookMask, ECX=cnt3C8, EDX=cnt3C9
;   Client_AX = 1: EAX=sig, EBX=cnt388,   ECX=cnt389, EDX=cnt040
;   Client_AX = 2: EAX=sig, EBX=cnt060,   ECX=total,  EDX=apiCalls
;   Client_AX = 3: reset counters; EAX=sig, EBX=hookMask, ECX=0, EDX=0
;   Client_AX = 4: EAX=sig, EBX=bootTick, ECX=curTick, EDX=hookMask
BeginProc PORTMON_PM_API
	inc	[dwApiCalls]
	movzx	eax, [ebp.Client_AX]
	cmp	eax, 1
	je	pma_fn1
	cmp	eax, 2
	je	pma_fn2
	cmp	eax, 3
	je	pma_fn3
	cmp	eax, 4
	je	pma_fn4

	; Function 0 (default): VGA palette ports + hook mask
	mov	eax, [dwHookMask]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwCnt3C8]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwCnt3C9]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], PORTMON_SIG
	ret

pma_fn1:
	mov	eax, [dwCnt388]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwCnt389]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwCnt040]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], PORTMON_SIG
	ret

pma_fn2:
	mov	eax, [dwCnt060]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwTotalHits]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwApiCalls]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], PORTMON_SIG
	ret

pma_fn3:
	xor	eax, eax
	mov	[dwCnt3C8], eax
	mov	[dwCnt3C9], eax
	mov	[dwCnt388], eax
	mov	[dwCnt389], eax
	mov	[dwCnt040], eax
	mov	[dwCnt060], eax
	mov	[dwTotalHits], eax
	mov	eax, [dwHookMask]
	mov	[ebp.Client_EBX], eax
	mov	[ebp.Client_ECX], 0
	mov	[ebp.Client_EDX], 0
	mov	[ebp.Client_EAX], PORTMON_SIG
	ret

pma_fn4:
	mov	eax, [dwBootTick]
	mov	[ebp.Client_EBX], eax
	VMMcall Get_System_Time
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwHookMask]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], PORTMON_SIG
	ret
EndProc PORTMON_PM_API

VxD_LOCKED_CODE_ENDS

	END
