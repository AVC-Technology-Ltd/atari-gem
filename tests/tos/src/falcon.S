/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Behaves like a Falcon-only demo: asks for the sound system with
 * Locksnd (XBIOS 128), ignores the answer, and then does something
 * only supervisor mode may, which bombs (8 of them) in user mode.
 */
	.text
	.globl	_start
_start:
	move.w	#128,-(%sp)
	trap	#14
	addq.l	#2,%sp
	move.w	#0x2700,%sr
	clr.w	-(%sp)
	trap	#1
