/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Start-up code for the gemrun test programs: shrink the TPA to what the
 * program needs, give it an 8 KB stack, call main, and Pterm with its result.
 */
	.section .text.start,"ax"
	.globl	_start
_start:
	move.l	4(%sp),%a0		/* basepage */
	move.l	%a0,_basepage
	move.l	#_end+8192,%d0		/* end of BSS plus the stack */
	move.l	%d0,%sp
	sub.l	%a0,%d0			/* bytes to keep */
	move.l	%d0,-(%sp)
	move.l	%a0,-(%sp)
	clr.w	-(%sp)
	move.w	#0x4A,-(%sp)		/* Mshrink(0, basepage, size) */
	trap	#1
	lea	12(%sp),%sp
	jsr	main
	move.w	%d0,-(%sp)
	move.w	#0x4C,-(%sp)		/* Pterm(result) */
	trap	#1

	.bss
	.globl	_basepage
	.even
_basepage:
	.space	4
