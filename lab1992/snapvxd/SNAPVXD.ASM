PAGE 58,132
TITLE SNAPVXD.ASM -- Ring-0 VM Uptime & Page-Table Snapshot VxD (ID 7A1Bh)

	.386p

	.XLIST
	INCLUDE VMM.Inc
	INCLUDE Debug.Inc
	.LIST

SNAPVXD_Device_ID EQU 7A1Bh
SNAPVXD_SIG       EQU 534E3130h	; 'SN10'

; Standard 80386 PTE attribute bits
SPTE_PRESENT	EQU	00000001h
SPTE_WRITABLE	EQU	00000002h
SPTE_ACCESSED	EQU	00000020h
SPTE_DIRTY	EQU	00000040h

SNAP_SCAN_PAGES	EQU	256

Declare_Virtual_Device SNAPVXD, 1, 0, SNAPVXD_Control, SNAPVXD_Device_ID, \
		       Undefined_Init_Order, , SNAPVXD_PM_API

VxD_LOCKED_DATA_SEG
	dwBootTick	dd	0
	dwLastTick	dd	0
	dwCurTick	dd	0
	dwVmExecMs	dd	0
	dwApiCalls	dd	0
	dwSnapshots	dd	0
	dwCr3		dd	0
	dwPresent	dd	0
	dwDirty		dd	0
	dwAccessed	dd	0
	dwWritable	dd	0
	dwFreePgs	dd	0
	dwSysPgs	dd	0
	dwVmPgs		dd	0
	dwBuckets	dd	16 dup (0)
	dwPteMap	dd	16 dup (0)
	dwPteBuf	dd	SNAP_SCAN_PAGES dup (0)
VxD_LOCKED_DATA_ENDS

VxD_ICODE_SEG
BeginProc SNAPVXD_Device_Init
	VMMcall Get_System_Time
	mov	[dwBootTick], eax
	mov	[dwLastTick], eax
	mov	[dwCurTick], eax
	mov	eax, cr3
	and	eax, 0FFFFF000h
	mov	[dwCr3], eax
	clc
	ret
EndProc SNAPVXD_Device_Init
VxD_ICODE_ENDS

VxD_LOCKED_CODE_SEG
BeginProc SNAPVXD_Control
	Control_Dispatch Device_Init, SNAPVXD_Device_Init
	clc
	ret
EndProc SNAPVXD_Control

; Perform a safe Ring-0 snapshot using Win3.1 _CopyPageTable + page counts.
; (Win3.1 VMM provides _CopyPageTable instead of Win95 _GetPageStatus.)
BeginProc SNAPVXD_Do_Scan
	pushad

	VMMcall Get_System_Time
	mov	[dwCurTick], eax
	mov	edx, eax
	sub	edx, [dwLastTick]
	mov	[dwLastTick], eax

	; Update tick-interval bucket histogram (128ms per bucket, 0..15)
	shr	edx, 7
	cmp	edx, 15
	jbe	SHORT sds_bkt_ok
	mov	edx, 15
sds_bkt_ok:
	inc	[dwBuckets + edx*4]

	; Query VM exec time and page counts
	VMMcall Get_Cur_VM_Handle
	push	ebx
	VMMcall Get_VM_Exec_Time
	mov	[dwVmExecMs], eax

	VMMcall _GetFreePageCount, <0>
	mov	[dwFreePgs], eax

	; Avoid VMM _GetSysPageCount (0001005Bh): hangs post-init in retail
	; Win3.1 WIN386.EXE MEM_INFO.ASM under WIN /3 /N /B (Paging=off).
	xor	eax, eax
	mov	[dwSysPgs], eax

	pop	ebx
	VMMcall _GetVMPgCount, <ebx, 0>
	mov	[dwVmPgs], eax

	; Read CR3 base safely in Ring 0
	mov	eax, cr3
	and	eax, 0FFFFF000h
	mov	[dwCr3], eax

	; Zero counters and 2-bpp PTE heatmap (256 pages * 2 bits = 64 bytes)
	xor	eax, eax
	mov	[dwPresent], eax
	mov	[dwDirty], eax
	mov	[dwAccessed], eax
	mov	[dwWritable], eax
	mov	edi, OFFSET32 dwPteMap
	mov	ecx, 16
	cld
	rep	stosd

	; Copy first 256 linear PTEs (0..1 MB) safely via VMM _CopyPageTable
	VMMcall _CopyPageTable, <0, SNAP_SCAN_PAGES, <OFFSET32 dwPteBuf>, 0>
	or	eax, eax
	jz	SHORT sds_done

	xor	ebx, ebx		; ebx = page index 0..255
	mov	esi, OFFSET32 dwPteBuf
sds_loop:
	mov	eax, [esi]
	add	esi, 4
	xor	edx, edx		; 2-bit state: 0=absent, 1=present, 2=acc, 3=dirty
	test	eax, SPTE_PRESENT
	jz	SHORT sds_store
	inc	[dwPresent]
	mov	edx, 1
	test	eax, SPTE_WRITABLE
	jz	SHORT sds_chk_acc
	inc	[dwWritable]
sds_chk_acc:
	test	eax, SPTE_ACCESSED
	jz	SHORT sds_chk_drt
	inc	[dwAccessed]
	mov	edx, 2
sds_chk_drt:
	test	eax, SPTE_DIRTY
	jz	SHORT sds_store
	inc	[dwDirty]
	mov	edx, 3
sds_store:
	; Pack 2-bit state into dwPteMap[ebx >> 4] at bit offset (ebx & 15) * 2
	mov	ecx, ebx
	and	ecx, 0Fh
	shl	ecx, 1
	shl	edx, cl
	mov	ecx, ebx
	shr	ecx, 4
	or	[dwPteMap + ecx*4], edx

	inc	ebx
	cmp	ebx, SNAP_SCAN_PAGES
	jb	SHORT sds_loop

sds_done:
	inc	[dwSnapshots]
	popad
	ret
EndProc SNAPVXD_Do_Scan

; Pack two 32-bit buckets (esi, esi+4) into eax as low16 | (high16 << 16)
BeginProc SNAPVXD_Pack2
	mov	eax, [dwBuckets + esi*4]
	cmp	eax, 0FFFFh
	jbe	SHORT sp2_lo
	mov	eax, 0FFFFh
sp2_lo:
	mov	edx, [dwBuckets + esi*4 + 4]
	cmp	edx, 0FFFFh
	jbe	SHORT sp2_hi
	mov	edx, 0FFFFh
sp2_hi:
	shl	edx, 16
	or	eax, edx
	ret
EndProc SNAPVXD_Pack2

; Protected-Mode API (INT 2Fh AX=1684h BX=7A1Bh)
;   fn 0: EAX=sig, EBX=bootTick,  ECX=curTick,    EDX=vmExecMs
;   fn 1: scan PTEs; EAX=sig, EBX=present, ECX=dirty, EDX=accessed
;   fn 2: EAX=sig, EBX=freePgs,   ECX=sysPgs,     EDX=vmPgs
;   fn 3: EAX=sig, EBX=CR3,       ECX=snapshots,  EDX=writable
;   fn 4: EAX=sig, EBX=bkt0|1,    ECX=bkt2|3,     EDX=bkt4|5
;   fn 5: EAX=sig, EBX=bkt6|7,    ECX=bkt8|9,     EDX=bkt10|11
;   fn 6: EAX=sig, EBX=bkt12|13,  ECX=bkt14|15,   EDX=apiCalls
;   fn 7: reset counters & buckets; EAX=sig, EBX=CR3, ECX=0, EDX=0
;   fn 10..15: PTE 2bpp heatmap dwords (3 DWORDs = 48 pages per call)
BeginProc SNAPVXD_PM_API
	inc	[dwApiCalls]
	movzx	eax, [ebp.Client_AX]
	cmp	eax, 1
	je	spa_fn1
	cmp	eax, 2
	je	spa_fn2
	cmp	eax, 3
	je	spa_fn3
	cmp	eax, 4
	je	spa_fn4
	cmp	eax, 5
	je	spa_fn5
	cmp	eax, 6
	je	spa_fn6
	cmp	eax, 7
	je	spa_fn7
	cmp	eax, 10
	jb	SHORT spa_fn0
	cmp	eax, 15
	jbe	spa_fn_map

spa_fn0:
	VMMcall Get_System_Time
	mov	[dwCurTick], eax
	VMMcall Get_Cur_VM_Handle
	VMMcall Get_VM_Exec_Time
	mov	[dwVmExecMs], eax
	mov	eax, [dwBootTick]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwCurTick]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwVmExecMs]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], SNAPVXD_SIG
	ret

spa_fn1:
	call	SNAPVXD_Do_Scan
	mov	eax, [dwPresent]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwDirty]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwAccessed]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], SNAPVXD_SIG
	ret

spa_fn2:
	mov	eax, [dwFreePgs]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwSysPgs]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwVmPgs]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], SNAPVXD_SIG
	ret

spa_fn3:
	mov	eax, [dwCr3]
	mov	[ebp.Client_EBX], eax
	mov	eax, [dwSnapshots]
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwWritable]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], SNAPVXD_SIG
	ret

spa_fn4:
	mov	esi, 0
	call	SNAPVXD_Pack2
	mov	[ebp.Client_EBX], eax
	mov	esi, 2
	call	SNAPVXD_Pack2
	mov	[ebp.Client_ECX], eax
	mov	esi, 4
	call	SNAPVXD_Pack2
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], SNAPVXD_SIG
	ret

spa_fn5:
	mov	esi, 6
	call	SNAPVXD_Pack2
	mov	[ebp.Client_EBX], eax
	mov	esi, 8
	call	SNAPVXD_Pack2
	mov	[ebp.Client_ECX], eax
	mov	esi, 10
	call	SNAPVXD_Pack2
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], SNAPVXD_SIG
	ret

spa_fn6:
	mov	esi, 12
	call	SNAPVXD_Pack2
	mov	[ebp.Client_EBX], eax
	mov	esi, 14
	call	SNAPVXD_Pack2
	mov	[ebp.Client_ECX], eax
	mov	eax, [dwApiCalls]
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], SNAPVXD_SIG
	ret

spa_fn7:
	xor	eax, eax
	mov	[dwSnapshots], eax
	mov	[dwPresent], eax
	mov	[dwDirty], eax
	mov	[dwAccessed], eax
	mov	[dwWritable], eax
	mov	edi, OFFSET32 dwBuckets
	mov	ecx, 16
	cld
	rep	stosd
	mov	edi, OFFSET32 dwPteMap
	mov	ecx, 16
	rep	stosd
	mov	eax, [dwCr3]
	mov	[ebp.Client_EBX], eax
	mov	[ebp.Client_ECX], 0
	mov	[ebp.Client_EDX], 0
	mov	[ebp.Client_EAX], SNAPVXD_SIG
	ret

spa_fn_map:
	sub	eax, 10			; 0..5
	imul	eax, 3			; dword offset 0, 3, 6, 9, 12, 15
	mov	esi, eax
	xor	eax, eax
	cmp	esi, 16
	jae	SHORT sfm_b
	mov	eax, [dwPteMap + esi*4]
sfm_b:
	mov	[ebp.Client_EBX], eax
	inc	esi
	xor	eax, eax
	cmp	esi, 16
	jae	SHORT sfm_c
	mov	eax, [dwPteMap + esi*4]
sfm_c:
	mov	[ebp.Client_ECX], eax
	inc	esi
	xor	eax, eax
	cmp	esi, 16
	jae	SHORT sfm_d
	mov	eax, [dwPteMap + esi*4]
sfm_d:
	mov	[ebp.Client_EDX], eax
	mov	[ebp.Client_EAX], SNAPVXD_SIG
	ret
EndProc SNAPVXD_PM_API

VxD_LOCKED_CODE_ENDS

	END
