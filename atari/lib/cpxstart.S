/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Start of a CPX module: the panel calls the first byte of the text
 * segment as cpx_init(xcpb), and CPX_Save writes the module's settings
 * over the start of the data segment, where save_vars lives (see cpx.ld).
 */
	.section .text.start,"ax"
	.globl	_cpxstart
_cpxstart:
	bra.w	cpx_init
