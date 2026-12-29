; =============================================================================
; lab1992/gpt92k.asm - Genuine 1992 MASM 5.10A 16-bit INT8 MatMul Kernel
; =============================================================================
; Target:   Windows 3.1 Medium memory model (-G2sw -AM), 80286+ (.286)
;           Works cleanly in BOTH Standard Mode (KRNL286) and 386 Enhanced Mode
;           (KRNL386). Zero FPU, zero DGROUP usage, zero external dependencies.
;
; Assemble: masm5 -w2 -Mx -t gpt92k.asm,GPT92K.OBJ;
;
; Exports (MSC 6.0 FAR PASCAL, uppercase, no leading underscore):
;   long FAR PASCAL gpt92_dot_q8(signed char FAR *a,
;                                signed char FAR *b,
;                                unsigned int n);
;   void FAR PASCAL gpt92_matvec_q8(long FAR *out,
;                                   signed char FAR *w,
;                                   signed char FAR *x,
;                                   unsigned int rows,
;                                   unsigned int cols);
;   void FAR PASCAL gpt92_matvec_q8_s(long FAR *out,
;                                     signed char FAR *w,
;                                     signed char FAR *x,
;                                     unsigned int rows,
;                                     unsigned int cols,
;                                     unsigned int shift);
;
; Register contract: preserves DS, ES, SI, DI, BP, SS, SP, and DF=0 on exit.
; Math note: for signed 8-bit operands in [-128..+127], the product lies in
; [-16256..+16384], which fits exactly in signed 16-bit AX. CWD sign-extends
; each product to 32-bit DX:AX before accumulating into signed 32-bit BX:CX.
; Zero overflow is possible for up to 131,071 elements per dot product.
; =============================================================================

	.MODEL	MEDIUM, PASCAL
	.286
	.CODE

	PUBLIC	GPT92_DOT_Q8
	PUBLIC	GPT92_MATVEC_Q8
	PUBLIC	GPT92_MATVEC_Q8_S

; -----------------------------------------------------------------------------
; long FAR PASCAL gpt92_dot_q8(signed char FAR *a,
;                              signed char FAR *b,
;                              unsigned int n)
; Returns signed 32-bit sum in DX:AX (DX = high word, AX = low word).
; -----------------------------------------------------------------------------
GPT92_DOT_Q8 PROC FAR pA:DWORD, pB:DWORD, n:WORD
	LOCAL	loopCnt:WORD
	LOCAL	tailCnt:WORD

	push	ds
	push	es
	push	si
	push	di

	xor	bx, bx			; acc_hi = 0
	xor	cx, cx			; acc_lo = 0

	mov	ax, n
	test	ax, ax
	jnz	dot_nonzero
	jmp	dot_done
dot_nonzero:

	mov	dx, ax
	shr	ax, 3			; ax = n / 8 (unrolled blocks)
	and	dx, 7			; dx = n % 8 (tail elements)
	mov	loopCnt, ax
	mov	tailCnt, dx

	lds	si, pA			; DS:SI -> a
	les	di, pB			; ES:DI -> b

	cmp	loopCnt, 0
	je	dot_tail_check

	; 8x unrolled inner loop (pure 80286, ~106 bytes -> safe short jnz)
dot_loop8:
	mov	al, [si]
	imul	byte ptr es:[di]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+1]
	imul	byte ptr es:[di+1]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+2]
	imul	byte ptr es:[di+2]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+3]
	imul	byte ptr es:[di+3]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+4]
	imul	byte ptr es:[di+4]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+5]
	imul	byte ptr es:[di+5]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+6]
	imul	byte ptr es:[di+6]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+7]
	imul	byte ptr es:[di+7]
	cwd
	add	cx, ax
	adc	bx, dx

	add	si, 8
	add	di, 8
	dec	loopCnt
	jnz	dot_loop8

dot_tail_check:
	cmp	tailCnt, 0
	je	dot_done

dot_tail:
	mov	al, [si]
	imul	byte ptr es:[di]
	cwd
	add	cx, ax
	adc	bx, dx
	inc	si
	inc	di
	dec	tailCnt
	jnz	dot_tail

dot_done:
	mov	ax, cx			; return low word in AX
	mov	dx, bx			; return high word in DX

	pop	di
	pop	si
	pop	es
	pop	ds
	ret
GPT92_DOT_Q8 ENDP

; -----------------------------------------------------------------------------
; void FAR PASCAL gpt92_matvec_q8(long FAR *out,
;                                 signed char FAR *w,
;                                 signed char FAR *x,
;                                 unsigned int rows,
;                                 unsigned int cols)
; Single-segment safe (each buffer <= 65,536 bytes). Advances DS:SI linearly
; across rows of w, reloads ES:DI = pX each row, and writes DX:AX -> out[r].
; -----------------------------------------------------------------------------
GPT92_MATVEC_Q8 PROC FAR pOut:DWORD, pW:DWORD, pX:DWORD, rows:WORD, cols:WORD
	LOCAL	blocks8:WORD
	LOCAL	tail8:WORD
	LOCAL	loopCnt:WORD
	LOCAL	tailCnt:WORD
	LOCAL	rowCnt:WORD
	LOCAL	outOff:WORD
	LOCAL	outSeg:WORD

	push	ds
	push	es
	push	si
	push	di

	mov	ax, rows
	test	ax, ax
	jnz	mv_has_rows
	jmp	mv_exit
mv_has_rows:
	mov	rowCnt, ax

	; Snapshot out pointer into local words
	les	di, pOut
	mov	outOff, di
	mov	ax, es
	mov	outSeg, ax

	; Fast path when cols == 0: write 0L to each row
	mov	ax, cols
	test	ax, ax
	jnz	mv_nonzero_cols

	mov	es, outSeg
	mov	di, outOff
	xor	ax, ax
mv_zero_loop:
	mov	es:[di], ax
	mov	es:[di+2], ax
	add	di, 4
	dec	rowCnt
	jnz	mv_zero_loop
	jmp	mv_exit

mv_nonzero_cols:
	mov	dx, ax
	shr	ax, 3			; blocks8 = cols / 8
	and	dx, 7			; tail8   = cols % 8
	mov	blocks8, ax
	mov	tail8, dx

	lds	si, pW			; DS:SI walks sequentially through w

mv_row_loop:
	xor	bx, bx			; acc_hi = 0
	xor	cx, cx			; acc_lo = 0

	les	di, pX			; ES:DI -> x (reload per row)

	mov	ax, blocks8
	test	ax, ax
	jz	mv_tail_check
	mov	loopCnt, ax

mv_loop8:
	mov	al, [si]
	imul	byte ptr es:[di]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+1]
	imul	byte ptr es:[di+1]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+2]
	imul	byte ptr es:[di+2]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+3]
	imul	byte ptr es:[di+3]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+4]
	imul	byte ptr es:[di+4]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+5]
	imul	byte ptr es:[di+5]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+6]
	imul	byte ptr es:[di+6]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+7]
	imul	byte ptr es:[di+7]
	cwd
	add	cx, ax
	adc	bx, dx

	add	si, 8
	add	di, 8
	dec	loopCnt
	jnz	mv_loop8

mv_tail_check:
	mov	ax, tail8
	test	ax, ax
	jz	mv_store
	mov	tailCnt, ax

mv_tail:
	mov	al, [si]
	imul	byte ptr es:[di]
	cwd
	add	cx, ax
	adc	bx, dx
	inc	si
	inc	di
	dec	tailCnt
	jnz	mv_tail

mv_store:
	mov	es, outSeg
	mov	di, outOff
	mov	es:[di], cx		; store low word
	mov	es:[di+2], bx		; store high word
	add	di, 4
	mov	outOff, di

	dec	rowCnt
	jnz	mv_row_tramp
	jmp	short mv_exit
mv_row_tramp:
	jmp	mv_row_loop

mv_exit:
	pop	di
	pop	si
	pop	es
	pop	ds
	ret
GPT92_MATVEC_Q8 ENDP

; -----------------------------------------------------------------------------
; void FAR PASCAL gpt92_matvec_q8_s(long FAR *out,
;                                   signed char FAR *w,
;                                   signed char FAR *x,
;                                   unsigned int rows,
;                                   unsigned int cols,
;                                   unsigned int shift)
; Same as gpt92_matvec_q8, applying rounded arithmetic right shift (>> shift):
;   shift == 0      : raw signed int32 sum (skips bias and shift)
;   1 <= shift <= 31: (acc + (1L << (shift - 1))) >> shift
;   shift >= 32     : 0 if acc >= 0, else -1
; -----------------------------------------------------------------------------
GPT92_MATVEC_Q8_S PROC FAR pOut:DWORD, pW:DWORD, pX:DWORD, rows:WORD, cols:WORD, shift:WORD
	LOCAL	blocks8:WORD
	LOCAL	tail8:WORD
	LOCAL	loopCnt:WORD
	LOCAL	tailCnt:WORD
	LOCAL	rowCnt:WORD
	LOCAL	outOff:WORD
	LOCAL	outSeg:WORD
	LOCAL	biasLo:WORD
	LOCAL	biasHi:WORD
	LOCAL	shAmt:WORD

	push	ds
	push	es
	push	si
	push	di

	mov	ax, rows
	test	ax, ax
	jnz	mvs_has_rows
	jmp	mvs_exit
mvs_has_rows:
	mov	rowCnt, ax

	; Snapshot out pointer into local words
	les	di, pOut
	mov	outOff, di
	mov	ax, es
	mov	outSeg, ax

	; Fast path when cols == 0: 0L (or shifted 0L, still 0L)
	mov	ax, cols
	test	ax, ax
	jnz	mvs_nonzero_cols

	mov	es, outSeg
	mov	di, outOff
	xor	ax, ax
mvs_zero_loop:
	mov	es:[di], ax
	mov	es:[di+2], ax
	add	di, 4
	dec	rowCnt
	jnz	mvs_zero_loop
	jmp	mvs_exit

mvs_nonzero_cols:
	mov	dx, ax
	shr	ax, 3
	and	dx, 7
	mov	blocks8, ax
	mov	tail8, dx

	; Precompute rounding bias (1L << (shift - 1)) once outside row loop
	mov	ax, shift
	mov	shAmt, ax
	xor	bx, bx
	mov	biasLo, bx
	mov	biasHi, bx
	test	ax, ax
	jz	mvs_bias_ready
	cmp	ax, 31
	ja	mvs_bias_ready		; shift >= 32 handled as sign fill
	cmp	ax, 16
	ja	mvs_bias_hi
	; 1 <= shift <= 16: biasLo = 1 << (shift - 1)
	mov	cl, al
	dec	cl
	mov	ax, 1
	shl	ax, cl
	mov	biasLo, ax
	jmp	short mvs_bias_ready
mvs_bias_hi:
	; 17 <= shift <= 31: biasHi = 1 << (shift - 17)
	mov	cl, al
	sub	cl, 17
	mov	ax, 1
	shl	ax, cl
	mov	biasHi, ax

mvs_bias_ready:
	lds	si, pW

mvs_row_loop:
	xor	bx, bx			; acc_hi = 0
	xor	cx, cx			; acc_lo = 0

	les	di, pX

	mov	ax, blocks8
	test	ax, ax
	jz	mvs_tail_check
	mov	loopCnt, ax

mvs_loop8:
	mov	al, [si]
	imul	byte ptr es:[di]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+1]
	imul	byte ptr es:[di+1]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+2]
	imul	byte ptr es:[di+2]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+3]
	imul	byte ptr es:[di+3]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+4]
	imul	byte ptr es:[di+4]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+5]
	imul	byte ptr es:[di+5]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+6]
	imul	byte ptr es:[di+6]
	cwd
	add	cx, ax
	adc	bx, dx

	mov	al, [si+7]
	imul	byte ptr es:[di+7]
	cwd
	add	cx, ax
	adc	bx, dx

	add	si, 8
	add	di, 8
	dec	loopCnt
	jnz	mvs_loop8

mvs_tail_check:
	mov	ax, tail8
	test	ax, ax
	jz	mvs_shift
	mov	tailCnt, ax

mvs_tail:
	mov	al, [si]
	imul	byte ptr es:[di]
	cwd
	add	cx, ax
	adc	bx, dx
	inc	si
	inc	di
	dec	tailCnt
	jnz	mvs_tail

mvs_shift:
	mov	ax, shAmt
	test	ax, ax
	jz	mvs_store

	cmp	ax, 32
	jb	mvs_lt32
	; shift >= 32: sign fill (0 if BX >= 0, -1 if BX < 0)
	mov	ax, bx
	cwd
	mov	cx, dx
	mov	bx, dx
	jmp	short mvs_store

mvs_lt32:
	cmp	ax, 31
	je	mvs_sh31

	; Add rounding bias for shift in 1..30
	add	cx, biasLo
	adc	bx, biasHi

	cmp	ax, 16
	je	mvs_sh16
	ja	mvs_sh17_30

	; 1 <= shift <= 15: shift BX:CX right arithmetically
	mov	dx, ax			; dx = shift count
mvs_sh1_loop:
	sar	bx, 1
	rcr	cx, 1
	dec	dx
	jnz	mvs_sh1_loop
	jmp	short mvs_store

mvs_sh16:
	mov	cx, bx
	mov	ax, bx
	cwd
	mov	bx, dx
	jmp	short mvs_store

mvs_sh17_30:
	mov	cl, al
	sub	cl, 16
	mov	ax, bx
	sar	ax, cl
	mov	cx, ax
	cwd
	mov	bx, dx
	jmp	short mvs_store

mvs_sh31:
	; Exact rounded >> 31 without signed overflow on acc >= 0x40000000:
	; biasLo = 0, biasHi = 0x4000.
	add	bx, 4000h
	jno	mvs_sh31_no_ovf
	; Overflow on +0x40000000 means acc >= +0x40000000 -> result is +1
	xor	bx, bx
	mov	cx, 1
	jmp	short mvs_store
mvs_sh31_no_ovf:
	mov	ax, bx
	cwd
	mov	cx, dx
	mov	bx, dx

mvs_store:
	mov	es, outSeg
	mov	di, outOff
	mov	es:[di], cx
	mov	es:[di+2], bx
	add	di, 4
	mov	outOff, di

	dec	rowCnt
	jnz	mvs_row_tramp
	jmp	short mvs_exit
mvs_row_tramp:
	jmp	mvs_row_loop

mvs_exit:
	pop	di
	pop	si
	pop	es
	pop	ds
	ret
GPT92_MATVEC_Q8_S ENDP

	END
