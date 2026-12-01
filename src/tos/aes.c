/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * TRAP #2 (AES and VDI). With a Wayland display, GEM calls go
 * to the AES and VDI in gem/ (built when HAVE_GEM is set). Without one,
 * GEM programs are told politely that there is no AES, which well-behaved
 * ones handle by quitting. Line-A is in linea.c.
 */
#define _GNU_SOURCE
#include "tos.h"
#include "machine.h"

#include "m68k.h"

#ifdef HAVE_GEM
#include "gem/gem.h"
#endif

void aes_vdi_call(void)
{
	uint16_t d0 = (uint16_t)m68k_get_reg(NULL, M68K_REG_D0);
	uint32_t pb = m68k_get_reg(NULL, M68K_REG_D1);
	static bool told;

#ifdef HAVE_GEM
	if (d0 == 0xFFFE) {
		m68k_set_reg(M68K_REG_D0, 0);  /* GEM is here */
		return;
	}
	if (d0 == 200) {
		aes_call(pb);
		return;
	}
	if (d0 == 115) {
		vdi_call(pb);
		return;
	}
	(void)told;
#endif
	if (d0 == 0xFFFE)
		return; /* "is GEM there?": leaving D0 alone says no */

	if (d0 == 200) {
		/* AES: AESPB = control, global, int_in, int_out, addr_in, addr_out */
		uint32_t control = mem_r32(pb), global = mem_r32(pb + 4);
		uint32_t int_out = mem_r32(pb + 12);
		uint16_t op = mem_r16(control);
		if (M.trace)
			tos_log("AES %d", op);
		if (op == 10 && !told) {         /* appl_init */
			told = true;
			tos_log("this is a GEM program; GEM windows are not supported "
				"yet, so it will most likely quit");
		}
		if (op == 10 && global)
			mem_w16(global, 0x0000);     /* ap_version: no AES */
		mem_w16(int_out, op == 10 ? 0xFFFF : 0); /* appl_init fails */
		return;
	}
	if (d0 == 115) {
		/* VDI: VDIPB = contrl, intin, ptsin, intout, ptsout */
		uint32_t contrl = mem_r32(pb);
		uint16_t op = mem_r16(contrl);
		if (M.trace)
			tos_log("VDI %d", op);
		mem_w16(contrl + 4, 0);          /* no points back */
		mem_w16(contrl + 8, 0);          /* no ints back */
		if (op == 100 || op == 1)
			mem_w16(contrl + 12, 0);     /* open workstation: handle 0 = failed */
		return;
	}
	if (M.trace)
		tos_log("TRAP #2 with D0=%d ignored", d0);
}
