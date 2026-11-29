/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * BIOS (TRAP #13) and XBIOS (TRAP #14). There is no ST hardware behind
 * these: the console is the terminal, there are no floppies, and the
 * screen is a plain monochrome buffer at the top of RAM.
 */
#define _GNU_SOURCE
#include "tos.h"
#include "machine.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "m68k.h"

/* Fixed tables in low RAM. */
#define IOREC_AREA   0x0E40u   /* 2 x 14-byte IOREC */
#define KEYTBL       0x0E60u   /* 3 pointers */
#define KEYTBL_DATA  0x0F00u   /* 3 x 128 bytes */
#define KBDVECS      0x0E70u   /* 9 vectors + ikbd state */

static const char unshift[128] =
	"\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0\0\0 ";
static const char shift[128] =
	"\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0\0\0 ";

static void tables_init(void)
{
	static bool done;
	if (done && mem_r32(KEYTBL))
		return;
	done = true;
	for (int i = 0; i < 128; i++) {
		mem_w8(KEYTBL_DATA + (uint32_t)i, (uint8_t)unshift[i]);
		mem_w8(KEYTBL_DATA + 128 + (uint32_t)i, (uint8_t)shift[i]);
		char c = unshift[i];
		if (c >= 'a' && c <= 'z')
			c = (char)(c - 32);
		mem_w8(KEYTBL_DATA + 256 + (uint32_t)i, (uint8_t)c);
	}
	mem_w32(KEYTBL, KEYTBL_DATA);
	mem_w32(KEYTBL + 4, KEYTBL_DATA + 128);
	mem_w32(KEYTBL + 8, KEYTBL_DATA + 256);
	/* Keyboard/MIDI vectors all point at an RTS in the fake ROM. */
	for (int i = 0; i < 9; i++)
		mem_w32(KBDVECS + 4u * (uint32_t)i, RTS_ADDR);
	/* IOREC: buffer pointer, size, head, tail, low and high water. */
	for (int i = 0; i < 2; i++) {
		uint32_t r = IOREC_AREA + 14u * (uint32_t)i;
		mem_w32(r, 0x0D00);
		mem_w16(r + 4, 256);
	}
}

int32_t bios_call(void)
{
	int fn = arg_w(0);
	if (M.trace)
		tos_log("BIOS %d", fn);
	switch (fn) {
	case 0: {                                  /* Getmpb */
		uint32_t p = arg_l(2);
		for (int i = 0; i < 12; i++)
			mem_w8(p + (uint32_t)i, 0);
		return 0;
	}
	case 1:                                    /* Bconstat */
		return arg_w(2) == 2 ? (con_in_ready() ? -1 : 0) : 0;
	case 2:                                    /* Bconin */
		return arg_w(2) == 2 ? (int32_t)con_in() : 0;
	case 3: {                                  /* Bconout */
		uint16_t dev = arg_w(2);
		uint8_t c = (uint8_t)arg_w(4);
		if (dev == 2)
			con_out(c);
		else if (dev == 5 && c >= 0x20)
			con_out(c);
		return -1;
	}
	case 4: return EDRVNR;                     /* Rwabs: no raw disks */
	case 5: {                                  /* Setexc */
		uint16_t v = arg_w(2);
		uint32_t addr = arg_l(4);
		uint32_t old = mem_r32(4u * v);
		if (addr != 0xFFFFFFFFu)
			mem_w32(4u * v, addr);
		return (int32_t)old;
	}
	case 6: return 20;                         /* Tickcal: 50 Hz */
	case 7: return 0;                          /* Getbpb */
	case 8: return -1;                         /* Bcostat */
	case 9: return 0;                          /* Mediach */
	case 10: return (int32_t)drive_bits();     /* Drvmap */
	case 11: return 0;                         /* Kbshift */
	default:
		tos_log("BIOS function %d is not supported yet", fn);
		return EINVFN;
	}
}

static int32_t xbios_gettime(void)
{
	time_t t = time(NULL);
	uint16_t tm, d;
	host_dos_time(t, &tm, &d);
	return (int32_t)((uint32_t)d << 16 | tm);
}

int32_t xbios_call(void)
{
	int fn = arg_w(0);
	if (M.trace)
		tos_log("XBIOS %d", fn);
	tables_init();
	switch (fn) {
	case 2: case 3: return (int32_t)M.screen;  /* Physbase, Logbase */
	case 4: return 2;                          /* Getrez: ST high */
	case 5: return 0;                          /* Setscreen */
	case 6: return 0;                          /* Setpalette */
	case 7: return 0x777;                      /* Setcolor */
	case 8: case 9: case 10: case 19: return EDRVNR; /* floppies */
	case 11: case 13: case 26: return 0;       /* MFP interrupts */
	case 12: return 0;                         /* Midiws */
	case 14: return (int32_t)(IOREC_AREA + (arg_w(2) == 1 ? 14 : 0)); /* Iorec */
	case 15: return 0;                         /* Rsconf */
	case 16: return (int32_t)KEYTBL;           /* Keytbl */
	case 17: return (int32_t)((uint32_t)random() & 0xFFFFFF); /* Random */
	case 18: return 0;                         /* Protobt */
	case 21: return 0;                         /* Cursconf */
	case 22: return 0;                         /* Settime */
	case 23: return xbios_gettime();           /* Gettime */
	case 24: return 0;                         /* Bioskeys */
	case 25: return 0;                         /* Ikbdws */
	case 28: return 0;                         /* Giaccess */
	case 29: case 30: return 0;                /* Offgibit, Ongibit */
	case 32: return 0;                         /* Dosound */
	case 33: return 0;                         /* Setprt */
	case 34: return (int32_t)KBDVECS;          /* Kbdvbase */
	case 35: return 0;                         /* Kbrate */
	case 37:                                   /* Vsync: wait a frame */
		con_flush();
		usleep(14000);
		return 0;
	case 38: {                                 /* Supexec */
		/* Call the routine in supervisor mode; its RTS lands on a stub
		 * whose RTE finishes this TRAP. */
		uint32_t func = arg_l(2);
		uint32_t sp = m68k_get_reg(NULL, M68K_REG_A7) - 4;
		mem_w32(sp, STUB_ADDR(STUB_CALL_RETURN));
		m68k_set_reg(M68K_REG_A7, sp);
		m68k_set_reg(M68K_REG_PC, func);
		return 0;
	}
	case 39: return 0;                         /* Puntaes */
	case 64: return 0;                         /* Blitmode: no blitter */
	default:
		if (M.trace)
			tos_log("XBIOS function %d is not supported yet", fn);
		return fn; /* what TOS does for calls it does not know */
	}
}
