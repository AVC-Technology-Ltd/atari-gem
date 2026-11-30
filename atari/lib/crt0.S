/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Start-up code for the Control Panel: shrink the TPA to what the
 * program needs, give it a 32 KB stack (CPX modules share it), call
 * main, and Pterm with its result.
 */
	.section .text.start,"ax"
	.globl	_start
_start:
	move.l	4(%sp),%a0		/* basepage */
	move.l	%a0,_basepage
	move.l	#_end+32768,%d0		/* end of BSS plus a 32 KB stack */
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
