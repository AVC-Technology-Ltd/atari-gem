/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Divides by zero, which bombs (5 of them) on a real ST.
 */
	.text
	.globl	_start
_start:
	moveq	#1,%d0
	moveq	#0,%d1
	divu	%d1,%d0
	clr.w	-(%sp)
	trap	#1
