/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * SCRTEST.PRG: a program in the style of the old disk utilities. It is not
 * a GEM program: it draws a VT52 text screen, pokes a pattern straight into
 * screen memory, reads drive A:'s boot sector with Floprd and its BPB with
 * Getbpb, then waits for a key. S makes it hang (a tight loop with no TOS
 * calls), for testing the "not responding" alert; any other key quits.
 * With W on its command line it first writes the boot sector back with
 * Flopwr, its OEM name changed to GEMDESK, for the tests to look for. With
 * G it first does what some old utilities do: appl_init, and a blank
 * borderless window over the whole desk to keep GEM off the screen. With J
 * it ends by jumping to an address where there is no memory, which on an
 * ST is a bus error (2 bombs).
 */
#include "osbind.h"
#include "gembind.h"

#define Crawcin()  TRAP_W(1, 0x07)
#define Logbase()  TRAP_W(14, 3)
#define Getbpb(d)  TRAP_WW(13, 7, d)

extern char *_basepage;

/* Floprd and Flopwr(buf, filler, dev, sector, track, side, count) */
static long flop(short fn, void *buf, short dev, short sector, short track,
	short side, short count)
{
	register long r __asm__("d0");
	__asm__ volatile(
		"move.w %6,-(%%sp)\n\t"
		"move.w %5,-(%%sp)\n\t"
		"move.w %4,-(%%sp)\n\t"
		"move.w %3,-(%%sp)\n\t"
		"move.w %2,-(%%sp)\n\t"
		"clr.l -(%%sp)\n\t"
		"move.l %1,-(%%sp)\n\t"
		"move.w %7,-(%%sp)\n\t"
		"trap #14\n\t"
		"lea 20(%%sp),%%sp"
		: "=r"(r)
		: "r"(buf), "r"(dev), "r"(sector), "r"(track), "r"(side), "r"(count),
		  "r"(fn)
		: CLOB);
	return r;
}

static void put_num(long n)
{
	/* no division on a 68000 without libgcc: count down powers of ten */
	static const long tens[] = {100000, 10000, 1000, 100, 10, 1};
	char b[12];
	int i = 0;
	if (n < 0) {
		b[i++] = '-';
		n = -n;
	}
	int started = 0;
	for (int t = 0; t < 6; t++) {
		char d = '0';
		while (n >= tens[t]) {
			n -= tens[t];
			d++;
		}
		if (d != '0' || started || t == 5) {
			b[i++] = d;
			started = 1;
		}
	}
	b[i] = 0;
	Cconws(b);
}

static unsigned char boot[512];

/* little-endian word from the boot sector; volatile so the compiler does
 * not turn it into a word read at an odd address (an address error) */
static long le16(int off)
{
	volatile unsigned char *p = boot + off;
	return p[0] | p[1] << 8;
}

static int has_arg(char c)
{
	for (int i = 1; i <= _basepage[0x80] && _basepage[0x80 + i]; i++)
		if (_basepage[0x80 + i] == c)
			return 1;
	return 0;
}

int main(void)
{
	if (has_arg('G')) {
		short x, y, w, h;
		appl_init();
		wind_get(0, 4, &x, &y, &w, &h);
		short win = wind_create(0, x, y, w, h);
		wind_open(win, x, y, w, h);
	}
	Cconws("\033E\033f\033p GEM Desktop screen test \033q\r\n\r\n");
	Cconws("This text comes through the TOS console (VT52).\r\n");
	Cconws("The pattern below is written straight into screen memory.\r\n");

	unsigned char *scr = (unsigned char *)Logbase();
	for (int y = 96; y < 160; y++)
		for (int x = 8; x < 72; x++)
			scr[y * 80 + x] = ((y / 16 + x / 2) & 1) ? 0xFF : (y & 1 ? 0xAA : 0x55);

	Cconws("\033Y\052\040");   /* row 10, column 0 */
	long r = flop(8, boot, 0, 1, 0, 0, 1);
	if (r == 0 && has_arg('W')) {
		static const char oem[] = "GEMDESK";
		for (int i = 0; i < 6; i++)
			boot[2 + i] = oem[i];
		long w = flop(9, boot, 0, 1, 0, 0, 1);
		Cconws(w == 0 ? "Wrote the boot sector.\r\n" : "Could not write the boot sector.\r\n");
	}
	if (r == 0) {
		Cconws("Boot sector of A: read with Floprd: ");
		put_num(le16(11));
		Cconws(" bytes a sector, ");
		put_num(le16(19));
		Cconws(" sectors, OEM name ");
		char oem[7];
		for (int i = 0; i < 6; i++)
			oem[i] = boot[2 + i] >= ' ' && boot[2 + i] < 127 ? (char)boot[2 + i] : '.';
		oem[6] = 0;
		Cconws(oem);
		Cconws(".\r\n");
	} else {
		Cconws("No disk in A: (Floprd gave ");
		put_num(r);
		Cconws(").\r\n");
	}
	short *bpb = (short *)Getbpb(0);
	if (bpb) {
		Cconws("Getbpb: ");
		put_num(bpb[7]);
		Cconws(" clusters of ");
		put_num(bpb[2]);
		Cconws(" bytes.\r\n");
	}
	Cconws("\r\n\033pS\033q hangs this program; any other key quits.\033e");
	int c = (int)(Crawcin() & 0xFF);
	if (c == 'S' || c == 's') {
		Cconws("\r\nHanging now...");
		for (;;)
			__asm__ volatile("nop");
	}
	if (has_arg('J'))
		((void (*)(void))0x19000F4)();
	Cconws("\r\nBye.\r\n");
	return 0;
}
