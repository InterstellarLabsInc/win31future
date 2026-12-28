	.MODEL MEDIUM, PASCAL
	.386
	.CODE

PUBLIC CALLVXDSTATS
; int FAR PASCAL CallVxDStats(DWORD FAR *entry, DWORD FAR *out4)
CALLVXDSTATS PROC FAR pEntry:DWORD, pOut:DWORD
	push	es
	push	di
	push	ebx
	push	ecx
	push	edx
	xor	eax, eax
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
CALLVXDSTATS ENDP
	END
