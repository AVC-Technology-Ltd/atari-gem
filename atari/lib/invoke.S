/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Calls between the Control Panel and CPX modules, which may be built by
 * other compilers: arguments are 16-bit words and longs, as Atari's
 * compilers pass them; Pure C treats D2 as scratch where gcc keeps it,
 * and returns pointers in A0 where gcc uses D0.
 */
	.text

/* long cpx_invoke(void *fn, const void *args, long nbytes)
 * Pushes the argument block (already laid out as the stack frame), calls
 * fn with every register gcc relies on kept safe, and returns D0. A0 at
 * the return is kept in cpx_ret_a0. */
	.globl	cpx_invoke
cpx_invoke:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)		/* 44 bytes */
	move.l	48(%sp),%a1			/* fn */
	move.l	52(%sp),%a0			/* args */
	move.l	56(%sp),%d7			/* nbytes */
	add.l	%d7,%a0
	move.w	%d7,%d0
	lsr.w	#1,%d0
	bra.s	2f
1:	move.w	-(%a0),-(%sp)
2:	dbra	%d0,1b
	move.l	%sp,%d6				/* where the frame starts */
	jsr	(%a1)
	move.l	%d6,%sp				/* even if the callee popped */
	add.l	%d7,%sp
	move.l	%a0,cpx_ret_a0
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

	.bss
	.globl	cpx_ret_a0
	.even
cpx_ret_a0:
	.space	4
