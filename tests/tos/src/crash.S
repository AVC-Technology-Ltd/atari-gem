/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Divides by zero, which TOS ignores, then runs an illegal instruction,
 * which bombs (4 of them).
 */
	.text
	.globl	_start
_start:
	moveq	#1,%d0
	moveq	#0,%d1
	divu	%d1,%d0
	illegal
	clr.w	-(%sp)
	trap	#1
