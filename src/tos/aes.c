/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * TRAP #2 (AES and VDI) and Line-A. With a Wayland display, GEM calls go
 * to the AES and VDI in gem/ (built when HAVE_GEM is set). Without one,
 * GEM programs are told politely that there is no AES, which well-behaved
 * ones handle by quitting. Line-A calls made at start-up get sensible
 * answers either way.
 */
#define _GNU_SOURCE
#include "tos.h"
#include "machine.h"

#include "m68k.h"

#ifdef HAVE_GEM
#include "gem/gem.h"
#endif

/* The screen as Line-A and sshiftmd describe it, for the resolution
 * now in use. */
void linea_screen(void)
{
	uint32_t v = LINEA_VARS;
	int planes = M.rez == 0 ? 4 : M.rez == 1 ? 2 : 1;
	int w = M.rez == 0 ? 320 : 640, h = M.rez == 2 ? 400 : 200;
	int bpl = M.rez == 2 ? 80 : 160, cell = M.rez == 2 ? 16 : 8;
	mem_w16(v - 0x2E, (uint16_t)cell);           /* V_CEL_HT */
	mem_w16(v - 0x2C, (uint16_t)(w / 8 - 1));    /* V_CEL_MX */
	mem_w16(v - 0x2A, (uint16_t)(h / cell - 1)); /* V_CEL_MY */
	mem_w16(v - 0x28, (uint16_t)(cell * bpl));   /* V_CEL_WR */
	mem_w16(v - 0x0C, (uint16_t)w);              /* V_REZ_HZ */
	mem_w16(v - 0x04, (uint16_t)h);              /* V_REZ_VT */
	mem_w16(v - 0x02, (uint16_t)bpl);            /* BYTES_LIN */
	mem_w16(v + 0x00, (uint16_t)planes);         /* v_planes */
	mem_w16(v + 0x02, (uint16_t)bpl);            /* v_lin_wr */
	mem_w16(0x44C, (uint16_t)M.rez);             /* sshiftmd */
}

void linea_init(void)
{
	uint32_t v = LINEA_VARS;
	linea_screen();
	/* The VDI's own tables, as v_opnvwk and vq_extnd would give them for
	 * this screen. Programs read the screen size from DEV_TAB. */
	static const int16_t dev_tab[45] = {
		639, 399, 0, 372, 372, 1, 7, 0, 6, 8, 1, 24, 12, 2, 10,
		1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 3, 0, 3, 3, 3, 0, 3, 0, 3, 2,
		0, 1, 1, 0, 2, 1, 1, 1, 0, 2};
	static const int16_t inq_tab[45] = {
		4, 2, 0x3F, 0, 1, 0, 1000, 1, 1, 4, 2, 1, 0, 0, -1, -1, 2};
	static const int16_t siz_tab[15] = {5, 4, 7, 13, 1, 0, 40, 0, 15, 11, 120, 88};
	for (int i = 0; i < 45; i++) {
		mem_w16(v - 0x2B4 + 2u * (uint32_t)i, (uint16_t)dev_tab[i]);   /* DEV_TAB */
		mem_w16(v - 0x346 + 2u * (uint32_t)i, (uint16_t)inq_tab[i]);   /* INQ_TAB */
	}
	for (int i = 0; i < 15; i++)
		mem_w16(v - 0x1F2 + 2u * (uint32_t)i, (uint16_t)siz_tab[i]);   /* SIZ_TAB */
	mem_w16(v - 0x25A, 320);      /* GCURX: the mouse */
	mem_w16(v - 0x258, 200);      /* GCURY */
	mem_w16(v - 0x256, 1);        /* M_HID_CT */
	/* Font header pointers and the routine table point at zeros. */
	for (int i = 0; i < 3; i++)
		mem_w32(LINEA_FONTS + 4u * (uint32_t)i, LINEA_FONTS + 0x40);
	for (int i = 0; i < 16; i++)
		mem_w32(LINEA_FUNCS + 4u * (uint32_t)i, RTS_ADDR);
}

void linea_call(uint16_t op)
{
	if (M.trace)
		tos_log("Line-A $%04X", op);
	switch (op & 0x0F) {
	case 0x0: /* Initialise: hand out the tables */
		m68k_set_reg(M68K_REG_D0, LINEA_VARS);
		m68k_set_reg(M68K_REG_A0, LINEA_VARS);
		m68k_set_reg(M68K_REG_A1, LINEA_FONTS);
		m68k_set_reg(M68K_REG_A2, LINEA_FUNCS);
		break;
	case 0x9: case 0xA: /* show / hide mouse */
#ifdef HAVE_GEM
		gem_mouse_hide((op & 0x0F) == 0xA, false);
#endif
		break;
	default: {
		static uint16_t warned;
		if (!(warned & (1u << (op & 0x0F)))) {
			warned |= (uint16_t)(1u << (op & 0x0F));
			tos_log("Line-A graphics call $%04X is not supported yet", op);
		}
		break;
	}
	}
}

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
