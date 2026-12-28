	.MODEL MEDIUM, PASCAL
	.386
	.CODE

PUBLIC CALLPMAPI
; int FAR PASCAL CallPmApi(DWORD FAR *pEntry, WORD wFunc, DWORD FAR *pOut4)
CALLPMAPI PROC FAR pEntry:DWORD, wFunc:WORD, pOut:DWORD
	push	es
	push	di
	push	ebx
	push	ecx
	push	edx
	movzx	eax, [wFunc]
	xor	ebx, ebx
	xor	ecx, ecx
	xor	edx, edx
	call	dword ptr [pEntry]
	les	di, [pOut]
	mov	es:[di], eax
	mov	es:[di+4], ebx
	mov	es:[di+8], ecx
	mov	es:[di+12], edx
	pop	edx
	pop	ecx
	pop	ebx
	pop	di
	pop	es
	mov	ax, 1
	ret
CALLPMAPI ENDP

	END
