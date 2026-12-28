PAGE 58,132
TITLE LABVXD.ASM -- Live Ring-0 Telemetry VxD for Windows 3.1 Enhanced Mode

	.386p

	.XLIST
	INCLUDE VMM.Inc
	INCLUDE Debug.Inc
	.LIST

LABVXD_Device_ID EQU 7A19h

Declare_Virtual_Device LABVXD, 1, 0, LABVXD_Control, LABVXD_Device_ID, \
		       Undefined_Init_Order, , LABVXD_PM_API

VxD_LOCKED_DATA_SEG
	dwApiCalls	dd	0
	dwVmsCreated	dd	1
	dwVmsActive	dd	1
	dwBootTick	dd	0
VxD_LOCKED_DATA_ENDS

VxD_ICODE_SEG
BeginProc LABVXD_Device_Init
	VMMcall Get_System_Time
	mov	[dwBootTick], eax
	clc
	ret
EndProc LABVXD_Device_Init
VxD_ICODE_ENDS

VxD_LOCKED_CODE_SEG
BeginProc LABVXD_Control
	Control_Dispatch Device_Init, LABVXD_Device_Init
	Control_Dispatch Create_VM, LABVXD_Create_VM
	Control_Dispatch Destroy_VM, LABVXD_Destroy_VM
	clc
	ret
EndProc LABVXD_Control

BeginProc LABVXD_Create_VM
	inc	[dwVmsCreated]
	inc	[dwVmsActive]
	clc
	ret
EndProc LABVXD_Create_VM

BeginProc LABVXD_Destroy_VM
	cmp	[dwVmsActive], 1
	jbe	SHORT lvd_ok
	dec	[dwVmsActive]
lvd_ok:
	clc
	ret
EndProc LABVXD_Destroy_VM

BeginProc LABVXD_PM_API
	inc	[dwApiCalls]
	movzx	eax, [ebp.Client_AX]
	cmp	eax, 1
	jne	SHORT lv_query
	mov	[dwApiCalls], 0
lv_query:
	VMMcall Get_System_Time
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwApiCalls]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwVmsCreated]
	shl	eax, 16
	or	eax, [dwVmsActive]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], 1992310Ah
	ret
EndProc LABVXD_PM_API
VxD_LOCKED_CODE_ENDS

	END
