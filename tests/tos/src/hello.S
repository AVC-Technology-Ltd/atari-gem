/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The smallest test: print a line and Pterm0.
 */
	.text
	.globl	_start
_start:
	pea	msg
	move.w	#9,-(%sp)		/* Cconws */
	trap	#1
	addq.l	#6,%sp
	clr.w	-(%sp)			/* Pterm0 */
	trap	#1
msg:
	.ascii	"Hello, Atari world!\r\n\0"
	.even
