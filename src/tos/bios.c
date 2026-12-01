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
#define KEYTBL_DATA  0x1B40u   /* 3 x 128 bytes, clear of Line-A's variables */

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
	/* IOREC: buffer pointer, size, head, tail, low and high water. */
	for (int i = 0; i < 2; i++) {
		uint32_t r = IOREC_AREA + 14u * (uint32_t)i;
		mem_w32(r, 0x0D00);
		mem_w16(r + 4, 256);
	}
}

/* The keyboard's IOREC: keys Bconin will give, as programs that look at
 * the buffer themselves expect them (head and tail are byte offsets; a
 * key is a long, scancode << 16 | ASCII). */
static bool iorec_used;

bool bios_iorec_used(void)
{
	return iorec_used;
}

void kbd_iorec_put(uint32_t key)
{
	uint32_t r = IOREC_AREA + 14, buf = mem_r32(r);
	uint16_t size = mem_r16(r + 4), head = mem_r16(r + 6), tail = mem_r16(r + 8);
	if (!buf || size < 8)
		return;
	uint16_t next = (uint16_t)((tail + 4) % size);
	if (next == head)
		return;                   /* full */
	mem_w32(buf + next, key);
	mem_w16(r + 8, next);
}

void kbd_iorec_take(void)
{
	uint32_t r = IOREC_AREA + 14;
	uint16_t size = mem_r16(r + 4), head = mem_r16(r + 6), tail = mem_r16(r + 8);
	if (size >= 8 && head != tail)
		mem_w16(r + 6, (uint16_t)((head + 4) % size));
}

int32_t bios_call(void)
{
	int fn = arg_w(0);
	history_at("bios", fn);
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
	case 4: {                                  /* Rwabs */
		uint16_t flag = arg_w(2);
		uint32_t rec = arg_w(10);
		if (rec == 0xFFFF)
			rec = arg_l(14);           /* lrecno, for big partitions */
		return disk_rw(arg_w(12), flag & 1, arg_l(4), rec, arg_w(8));
	}
	case 5: {                                  /* Setexc */
		uint16_t v = arg_w(2);
		uint32_t addr = arg_l(4);
		uint32_t old = mem_r32(4u * v);
		if (addr != 0xFFFFFFFFu)
			mem_w32(4u * v, addr);
		return (int32_t)old;
	}
	case 6: return 20;                         /* Tickcal: 50 Hz */
	case 7: return (int32_t)disk_bpb(arg_w(2)); /* Getbpb */
	case 8: return -1;                         /* Bcostat */
	case 9: return 0;                          /* Mediach */
	case 10: return (int32_t)drive_bits();     /* Drvmap */
	case 11: return screen_shift_state();      /* Kbshift */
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
	history_at("xbios", fn);
	if (M.trace)
		tos_log("XBIOS %d", fn);
	tables_init();
	switch (fn) {
	case 2: return (int32_t)M.phys;            /* Physbase */
	case 3: return (int32_t)mem_r32(0x44E);    /* Logbase */
	case 4: return M.rez;                      /* Getrez */
	case 5: {                                  /* Setscreen */
		uint32_t log = arg_l(2), phys = arg_l(6);
		if (log != 0xFFFFFFFFu && (int32_t)log > 0)
			mem_w32(0x44E, log & 0xFFFFFF);
		if (phys != 0xFFFFFFFFu && (int32_t)phys > 0) {
			M.phys = phys & 0xFFFFFE;
			M.screen_dirty = true;
		}
		int16_t rez = (int16_t)arg_w(10);
		if (rez >= 0)
			screen_set_rez(rez);
		return 0;
	}
	case 6: {                                  /* Setpalette */
		uint32_t p = arg_l(2);
		for (int i = 0; i < 16; i++)
			M.palette[i] = mem_r16(p + 2u * (uint32_t)i) & 0xFFF;
		M.screen_dirty = true;
		return 0;
	}
	case 7: {                                  /* Setcolor */
		int n = arg_w(2) & 15;
		int16_t c = (int16_t)arg_w(4);
		uint16_t old = M.palette[n];
		if (c >= 0) {
			M.palette[n] = (uint16_t)c & 0xFFF;
			M.screen_dirty = true;
		}
		return old;
	}
	case 8: case 9: case 19: {                 /* Floprd, Flopwr, Flopver */
		/* (buf, filler, dev, sector, track, side, count) */
		int sides, tracks, spt;
		int dev = arg_w(10), sec = arg_w(12), trk = arg_w(14), side = arg_w(16);
		int count = arg_w(18);
		if (dev > 1 || !disk_geometry(dev, &sides, &tracks, &spt))
			return EDRVNR;
		if (sec < 1 || sec + count - 1 > spt || trk >= tracks || side >= sides)
			return -8;
		uint32_t lsec = (uint32_t)((trk * sides + side) * spt + sec - 1);
		if (fn == 19) {                    /* Flopver: all good */
			uint8_t *p = mem_ptr(arg_l(2), 2);
			if (p)
				p[0] = p[1] = 0;
			return 0;
		}
		return disk_rw(dev, fn == 9, arg_l(2), lsec, (uint32_t)count);
	}
	case 10: {                                 /* Flopfmt */
		/* (buf, filler, dev, spt, track, side, interleave, magic, virgin) */
		int sides, tracks, spt;
		int dev = arg_w(10), want = arg_w(12), trk = arg_w(14), side = arg_w(16);
		if (dev > 1 || !disk_geometry(dev, &sides, &tracks, &spt))
			return EDRVNR;
		if (arg_l(20) != 0x87654321u || want != spt || trk >= tracks || side >= sides)
			return -8;
		uint16_t virgin = arg_w(24);
		return disk_fill(dev, (uint32_t)((trk * sides + side) * spt), (uint32_t)spt,
			(uint8_t)(virgin >> 8));
	}
	case 0: {                                  /* Initmous */
		/* (type, params, vector): the IKBD mouse, relative or absolute
		 * (both are sent as relative moves); 0 turns it off */
		uint32_t vec = arg_l(8);
		if (arg_w(2) == 0)
			mem_w32(0x0E80, RTS_ADDR);
		else if (vec)
			mem_w32(0x0E80, vec);
		return 0;
	}
	case 11: return 0;                         /* unused */
	case 13: {                                 /* Mfpint: set a channel's vector */
		int ch = arg_w(2) & 15;
		mfp_enable(ch, false);
		mem_w32(mfp_vector(ch), arg_l(4));
		return 0;
	}
	case 26: mfp_enable(arg_w(2) & 15, false); return 0;   /* Jdisint */
	case 27: mfp_enable(arg_w(2) & 15, true); return 0;    /* Jenabint */
	case 31: {                                 /* Xbtimer */
		/* (timer 0-3 for A-D, control, data, vector): set the timer up,
		 * its vector and its interrupt, as games do for raster lines
		 * and music */
		static const int chan[4] = {13, 8, 5, 4};
		int t = arg_w(2) & 3, ctrl = arg_w(4) & 0xFF, data = arg_w(6) & 0xFF;
		uint32_t vec = arg_l(8);
		mfp_enable(chan[t], false);
		uint32_t cr = t == 0 ? 0xFFFA19 : t == 1 ? 0xFFFA1B : 0xFFFA1D;
		uint32_t dr = 0xFFFA1F + 2u * (uint32_t)t;
		uint8_t old = mfp_read(cr, M.colour, false);
		uint8_t stop = t == 2 ? (uint8_t)(old & 0x0F) : t == 3 ? (uint8_t)(old & 0xF0) : 0;
		mfp_write(cr, stop);
		mfp_write(dr, (uint8_t)data);
		if (t == 2)
			mfp_write(cr, (uint8_t)(stop | (ctrl & 7) << 4));
		else if (t == 3)
			mfp_write(cr, (uint8_t)(stop | (ctrl & 7)));
		else
			mfp_write(cr, (uint8_t)ctrl);
		if (vec && vec != 0xFFFFFFFFu)
			mem_w32(mfp_vector(chan[t]), vec);
		mfp_enable(chan[t], true);
		return 0;
	}
	case 12: return 0;                         /* Midiws */
	case 14:                                   /* Iorec */
		if (arg_w(2) == 1)
			iorec_used = true;
		return (int32_t)(IOREC_AREA + (arg_w(2) == 1 ? 14 : 0));
	case 15: return 0;                         /* Rsconf */
	case 16: return (int32_t)KEYTBL;           /* Keytbl */
	case 17: return (int32_t)((uint32_t)random() & 0xFFFFFF); /* Random */
	case 18: return 0;                         /* Protobt */
	case 21: return 0;                         /* Cursconf */
	case 22: return 0;                         /* Settime */
	case 23: return xbios_gettime();           /* Gettime */
	case 24: return 0;                         /* Bioskeys */
	case 25: return 0;                         /* Ikbdws */
	case 28: return psg_giaccess(arg_w(2), arg_w(4)); /* Giaccess */
	case 29: case 30: return 0;                /* Offgibit, Ongibit */
	case 32: return (int32_t)psg_dosound(arg_l(2)); /* Dosound */
	case 33: return 0;                         /* Setprt */
	case 34: return (int32_t)KBDVECS;          /* Kbdvbase */
	case 35: return 0;                         /* Kbrate */
	case 37:                                   /* Vsync: wait a frame */
		con_flush();
		gem_idle();
		machine_wait_vbl();
		machine_yield();   /* the VBL interrupt comes next */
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
	case 41: return 3;                         /* Floprate: 3 ms steps */
	case 64: return 0;                         /* Blitmode: no blitter */
	default:
		/* Videl, DSP and sound DMA calls: a Falcon program. Many check
		 * the answer and carry on, so only remember it, for the crash
		 * alert if the program then falls over. */
		if (fn >= 88 && fn <= 141) {
			if (!M.needs)
				tos_log("XBIOS %d is an Atari Falcon call; gemrun is an ST", fn);
			M.needs = "an Atari Falcon";
		} else if (M.trace) {
			tos_log("XBIOS function %d is not supported yet", fn);
		}
		return fn; /* what TOS does for calls it does not know */
	}
}
