/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * COLOUR.PRG: a program in the style of an ST game. It switches to low
 * resolution with Setscreen, sets its own palette, draws colour bars
 * straight into screen memory and VT52 text in colour, takes the mouse
 * through Initmous and draws its own pointer, and counts vertical blanks
 * with a handler at $70. Any key puts things back and quits.
 */
#include "osbind.h"

#define Cconis()          TRAP_W(1, 0x0B)
#define Crawcin()         TRAP_W(1, 0x07)
#define Physbase()        TRAP_W(14, 2)
#define Getrez()          TRAP_W(14, 4)
#define Setpalette(p)     TRAP_WL(14, 6, p)
#define Vsync()           TRAP_W(14, 37)

/* Setscreen(log, phys, rez) */
static void setscreen(long log, long phys, short rez)
{
	register long r __asm__("d0");
	__asm__ volatile(
		"move.w %3,-(%%sp)\n\t"
		"move.l %2,-(%%sp)\n\t"
		"move.l %1,-(%%sp)\n\t"
		"move.w #5,-(%%sp)\n\t"
		"trap #14\n\t"
		"lea 12(%%sp),%%sp"
		: "=r"(r) : "r"(log), "r"(phys), "r"(rez) : CLOB);
}

/* Initmous(type, params, vector) */
static void initmous(short type, void *params, void *vec)
{
	register long r __asm__("d0");
	__asm__ volatile(
		"move.l %3,-(%%sp)\n\t"
		"move.l %2,-(%%sp)\n\t"
		"move.w %1,-(%%sp)\n\t"
		"clr.w -(%%sp)\n\t"
		"trap #14\n\t"
		"lea 12(%%sp),%%sp"
		: "=r"(r) : "r"(type), "r"(params), "r"(vec) : CLOB);
}

volatile short mouse_x = 160, mouse_y = 100, mouse_btn;
volatile long vbl_count;

/* Called by the keyboard interrupt with a0 at the packet; and the VBL. */
__asm__(
	"	.text\n"
	"	.globl mouse_handler\n"
	"mouse_handler:\n"
	"	move.b 1(%a0),%d0\n"
	"	ext.w %d0\n"
	"	add.w %d0,mouse_x\n"
	"	move.b 2(%a0),%d0\n"
	"	ext.w %d0\n"
	"	add.w %d0,mouse_y\n"
	"	move.b (%a0),%d0\n"
	"	and.w #3,%d0\n"
	"	move.w %d0,mouse_btn\n"
	"	rts\n"
	"	.globl vbl_handler\n"
	"vbl_handler:\n"
	"	addq.l #1,vbl_count\n"
	"	rte\n");
void mouse_handler(void);
void vbl_handler(void);

static unsigned short *screen;

static void plot(int x, int y, int c)
{
	if (x < 0 || x >= 320 || y < 0 || y >= 200)
		return;
	unsigned short *w = screen + y * 80 + (x >> 4) * 4;
	unsigned short bit = (unsigned short)(0x8000 >> (x & 15));
	for (int p = 0; p < 4; p++) {
		if ((c >> p) & 1)
			w[p] |= bit;
		else
			w[p] &= (unsigned short)~bit;
	}
}

/* which colour bar x is in: x / 20, without a division routine */
static int bar(int x)
{
	int b = 0;
	while (x >= 20) {
		x -= 20;
		b++;
	}
	return b;
}

static void put_num(long n)
{
	static const long tens[] = {100000, 10000, 1000, 100, 10, 1};
	char b[12];
	int i = 0, started = 0;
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

static const short palette[16] = {
	0x777, 0x700, 0x740, 0x770, 0x470, 0x070, 0x074, 0x077,
	0x047, 0x007, 0x407, 0x707, 0x704, 0x555, 0x333, 0x000,
};

int main(void)
{
	short old_rez = (short)Getrez();
	setscreen(-1, -1, 0);
	Setpalette(palette);
	screen = (unsigned short *)Physbase();
	Cconws("\033E\033f");
	Cconws("\033b\017 GEM Desktop colour test\r\n\r\n");
	Cconws("\033b\001Red \033b\005green \033b\011blue \033b\017text\r\n");
	Cconws("\033b\016Move the mouse; any key quits.\r\n");
	for (int y = 80; y < 180; y++)
		for (int x = 0; x < 320; x++)
			plot(x, y, bar(x));

	static char mouse_params[4] = {0, 0, 1, 1};
	initmous(1, mouse_params, mouse_handler);
	long ssp = Super(0);
	void *old_vbl = *(void **)0x70;
	*(void **)0x70 = (void *)vbl_handler;
	Super(ssp);

	int px = -1, py = -1;
	while (!Cconis()) {
		int mx = mouse_x, my = mouse_y;
		if (mx < 0) mouse_x = mx = 0;
		if (mx > 315) mouse_x = mx = 315;
		if (my < 0) mouse_y = my = 0;
		if (my > 195) mouse_y = my = 195;
		if (mx != px || my != py) {
			for (int i = 0; i < 5; i++)
				for (int j = 0; j < 5; j++)
					if (px >= 0)
						plot(px + i, py + j, py + j >= 80 && py + j < 180 ? bar(px + i) : 0);
			for (int i = 0; i < 5; i++)
				for (int j = 0; j < 5; j++)
					plot(mx + i, my + j, mouse_btn ? 1 : 15);
			px = mx;
			py = my;
		}
		Cconws("\033Y\066\040\033b\017VBLs: ");
		put_num(vbl_count);
		Cconws("  mouse ");
		put_num(mx);
		Cconws(",");
		put_num(my);
		Cconws("   ");
		Vsync();
	}
	Crawcin();

	initmous(0, 0, 0);
	ssp = Super(0);
	*(void **)0x70 = old_vbl;
	Super(ssp);
	setscreen(-1, -1, old_rez);
	return 0;
}
