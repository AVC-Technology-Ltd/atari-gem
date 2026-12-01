/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * A TOS program that exercises gemrun's GEMDOS, BIOS and XBIOS. Built with
 * a 68000 cross compiler by build.sh; the result, TOSTEST.TOS, is checked in
 * so the tests run without one.
 */
#include "osbind.h"

extern char *_basepage;
static int failures;

static void puts_(const char *s) { Cconws(s); }

static void put_hex(unsigned long v, int digits)
{
	char buf[9];
	for (int i = digits - 1; i >= 0; i--) {
		int d = v & 15;
		buf[i] = (char)(d < 10 ? '0' + d : 'A' + d - 10);
		v >>= 4;
	}
	buf[digits] = 0;
	puts_(buf);
}

static void put_dec(long v)
{
	static const long pow10[] = {1000000000, 100000000, 10000000, 1000000,
		100000, 10000, 1000, 100, 10, 1};
	char buf[12];
	int n = 0;
	if (v < 0) {
		buf[n++] = '-';
		v = -v;
	}
	int started = 0;
	for (int i = 0; i < 10; i++) {
		char d = '0';
		while (v >= pow10[i]) {
			v -= pow10[i];
			d++;
		}
		if (d != '0' || started || i == 9) {
			buf[n++] = d;
			started = 1;
		}
	}
	buf[n] = 0;
	puts_(buf);
}

static int streq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static void check(int ok, const char *what)
{
	puts_(ok ? "ok   " : "FAIL ");
	puts_(what);
	puts_("\r\n");
	if (!ok)
		failures++;
}

static long os_version(void)
{
	/* Runs in supervisor mode via Supexec: read the OS header. */
	char *sysbase = *(char **)0x4F2;
	return *(unsigned short *)(sysbase + 2);
}

/* Runs in supervisor mode via Supexec: does reading probe_addr give a bus
 * error? The handler at $8 puts the stack back and carries on, the way
 * programs probe for hardware and memory. */
volatile long probe_addr;
long probe_bus(void);
__asm__(
	"	.text\n"
	"	.globl probe_bus\n"
	"probe_bus:\n"
	"	move.l 8.w,%a1\n"
	"	lea 1f(%pc),%a0\n"
	"	move.l %a0,8.w\n"
	"	move.l %sp,%a2\n"
	"	moveq #0,%d1\n"
	"	move.l probe_addr,%a0\n"
	"	tst.b (%a0)\n"
	"	bra.s 2f\n"
	"1:	move.l %a2,%sp\n"
	"	moveq #1,%d1\n"
	"2:	move.l %a1,8.w\n"
	"	move.l %d1,%d0\n"
	"	rts\n");

/* Supervisor mode: read the last long of a 256 KB ROM, then the next. */
long rom_end(void);
__asm__(
	"	.text\n"
	"	.globl rom_end\n"
	"rom_end:\n"
	"	move.l 0xE3FFFC,%d0\n"
	"	move.l #0xE40000,probe_addr\n"
	"	bsr probe_bus\n"
	"	subq.l #1,%d0\n"
	"	rts\n");

/* Supervisor mode: write the sound chip's register 1 and read it back. */
static long psg_direct(void)
{
	*(volatile unsigned char *)0xFF8800 = 1;
	*(volatile unsigned char *)0xFF8802 = 0xFA;   /* only 4 bits stick */
	return *(volatile unsigned char *)0xFF8800;
}

/* The same through short absolute addresses ($FFFF8800). */
long psg_short(void);
__asm__(
	"	.text\n"
	"	.globl psg_short\n"
	"psg_short:\n"
	"	move.b #3,0x8800.w\n"
	"	move.b #0xF5,0x8802.w\n"
	"	moveq #0,%d0\n"
	"	move.b 0x8800.w,%d0\n"
	"	rts\n");

/* Supervisor mode: the STE's DMA sound registers. */
long dma_from, dma_to, dma_modebits = 0x80;
static long dma_play(void)
{
	volatile unsigned char *r = (volatile unsigned char *)0xFF8900;
	r[0x03] = (unsigned char)(dma_from >> 16);
	r[0x05] = (unsigned char)(dma_from >> 8);
	r[0x07] = (unsigned char)dma_from;
	r[0x0F] = (unsigned char)(dma_to >> 16);
	r[0x11] = (unsigned char)(dma_to >> 8);
	r[0x13] = (unsigned char)dma_to;
	r[0x21] = (unsigned char)dma_modebits;   /* mono, 6258 Hz, unless stereo */
	r[0x01] = 1;                    /* play once */
	return r[0x01];
}

static long dma_loop(void)
{
	dma_play();
	*(volatile unsigned char *)0xFF8901 = 3;     /* play, and loop */
	return 0;
}

static long dma_stop(void)
{
	*(volatile unsigned char *)0xFF8901 = 0;
	return 0;
}

/* Bit 0: still playing; bit 16: the address counter has moved on. */
static long dma_status(void)
{
	volatile unsigned char *r = (volatile unsigned char *)0xFF8900;
	long at = (long)r[0x09] << 16 | (long)r[0x0B] << 8 | r[0x0D];
	return (r[0x01] & 1) | (at != dma_from ? 0x10000 : 0);
}

/* Timer C's etv_timer, the VBL queue, and a $70 handler of the program's
 * own that chains to the old one, as music players and games hook them. */
volatile long timer_count, queue_count, vbl70_count, timer_ms;
long old70, old_timer, *queue_slot;
static void count_queue(void) { queue_count++; }
extern void count_timer(void), vbl70(void);
/* etv_timer gets a 16 bit word on the stack, which C here cannot take. */
__asm__(".globl count_timer\n"
	"count_timer:\n"
	"	addq.l #1,timer_count\n"
	"	move.w 4(%sp),timer_ms+2\n"
	"	rts\n"
	".globl vbl70\n"
	"vbl70:\n"
	"	addq.l #1,vbl70_count\n"
	"	move.l old70,-(%sp)\n"
	"	rts\n");

/* Supervisor mode. Gives the number of VBL queue slots. */
static long hooks_on(void)
{
	old_timer = *(long *)0x400;
	*(long *)0x400 = (long)count_timer;
	long *q = *(long **)0x456;
	short n = *(short *)0x454;
	for (short i = 0; i < n; i++)
		if (!q[i]) {
			q[i] = (long)count_queue;
			queue_slot = &q[i];
			break;
		}
	old70 = *(long *)0x70;
	*(long *)0x70 = (long)vbl70;
	return n;
}

static long hooks_off(void)
{
	*(long *)0x400 = old_timer;
	*(long *)0x70 = old70;
	if (queue_slot)
		*queue_slot = 0;
	return 0;
}

/* "timer": count ticks while waiting inside Cconin for a key. */
static int timer_wait(void)
{
	Supexec(hooks_on);
	Cconin();
	Supexec(hooks_off);
	puts_("ticks while waiting for a key: ");
	put_dec(timer_count);
	puts_(" timer, ");
	put_dec(queue_count);
	puts_(" VBL\r\n");
	return timer_count >= 5 && queue_count >= 5 ? 0 : 1;
}

/* Supervisor mode: a sum of the vectors and VBL slots a program hooks. */
static long hook_state(void)
{
	long sum = *(long *)0x400 + (*(long *)0x70 << 1);
	long *q = *(long **)0x456;
	for (short i = 0; i < *(short *)0x454; i++)
		sum = (sum << 1) + q[i];
	return sum;
}

/* Supervisor mode: the monitor and screen as the hardware and the OS
 * variables give them: GPIP bit 7 (set for colour) << 8 | sshiftmd. */
static long screen_hw(void)
{
	return (*(volatile unsigned char *)0xFFFA01 & 0x80) << 8 | *(short *)0x44C;
}

/* "rez": say what kind of screen this is. */
static int rez_report(void)
{
	short *la;
	__asm__ volatile(".dc.w 0xA000\n\tmove.l %%a0,%0" : "=g"(la) : : "d0", "d1", "d2", "a0", "a1", "a2");
	long hw = Supexec(screen_hw);
	puts_("Getrez ");
	put_dec(Getrez());
	puts_(", sshiftmd ");
	put_dec(hw & 0xFF);
	puts_(hw & 0x8000 ? ", colour monitor" : ", mono monitor");
	puts_(", ");
	put_dec(la[-6]);
	puts_("x");
	put_dec(la[-2]);
	puts_(" in ");
	put_dec(la[0]);
	puts_(" planes\r\n");
	return 0;
}

/* The keyboard as games read it: bytes from the IKBD through the ACIA. */
volatile unsigned char got[16];
volatile short ngot;
long old_ikbdsys;
static void my_ikbdsys(void)
{
	unsigned char b = *(volatile unsigned char *)0xFFFC02;
	if (ngot < 16)
		got[ngot++] = b;
}

static long ikbdsys_on(void)
{
	long *kv = (long *)Kbdvbase();
	old_ikbdsys = kv[8];
	kv[8] = (long)my_ikbdsys;
	return 0;
}

static long ikbdsys_off(void)
{
	((long *)Kbdvbase())[8] = old_ikbdsys;
	return 0;
}

/* With the ACIA's interrupt off in the MFP, poll the ACIA. */
static long acia_poll(void)
{
	volatile unsigned char *ierb = (volatile unsigned char *)0xFFFA09;
	unsigned char was = *ierb;
	*ierb = was & ~0x40;
	(void)*(volatile unsigned char *)0xFFFC02;     /* say we read it */
	for (long i = 0; i < 3000000 && ngot < 2; i++)
		if (*(volatile unsigned char *)0xFFFC00 & 1)
			got[ngot++] = *(volatile unsigned char *)0xFFFC02;
	*ierb = was;
	return 0;
}

static void put_got(const char *how)
{
	puts_(how);
	for (short i = 0; i < ngot; i++) {
		puts_(" $");
		put_hex(got[i], 2);
	}
	puts_("\r\n");
}

/* "ikbd": read a key through ikbdsys, then one by polling the ACIA. */
static int ikbd_test(void)
{
	Supexec(ikbdsys_on);
	for (int i = 0; i < 300 && ngot < 2; i++)
		Vsync();
	Supexec(ikbdsys_off);
	put_got("ikbdsys got");
	ngot = 0;
	Supexec(acia_poll);
	put_got("polling got");
	return 0;
}

/* "busy": 9 seconds polling the keyboard ACIA, no TOS calls, as games
 * wait for a key. Must not be stopped as stuck. */
static long busy_poll(void)
{
	volatile unsigned long *hz = (volatile unsigned long *)0x4BA;
	unsigned long end = *hz + 9 * 200;
	while (*hz < end)
		(void)*(volatile unsigned char *)0xFFFC00;
	return 0;
}

/* "iorec": wait for a key by watching the keyboard's IOREC, as games do,
 * with no Bconin or Bconstat. */
struct iorec { char *buf; short size, head, tail, low, high; };
static int iorec_wait(void)
{
	volatile struct iorec *io = (struct iorec *)Iorec(1);
	for (int i = 0; i < 300 && io->head == io->tail; i++)
		Vsync();
	if (io->head == io->tail) {
		puts_("no key in the IOREC\r\n");
		return 1;
	}
	short h = (short)(io->head + 4);
	if (h >= io->size)
		h = 0;
	long k = *(long *)(io->buf + h);
	io->head = h;
	puts_("IOREC key $");
	put_hex((unsigned long)k, 8);
	puts_("\r\n");
	return 0;
}

/* Sound the ST's way: an MFP Timer A interrupt flips channel A's volume
 * between 0 and 15, as sample players do, 2000 times a second, which
 * makes a 1000 Hz square wave. */
volatile long ta_count;
volatile unsigned char digi_vol;
extern void digi_isr(void), count_isr(void);
__asm__(
	"	.text\n"
	"	.globl digi_isr\n"
	"digi_isr:\n"
	"	eori.b #15,digi_vol\n"
	"	move.b #8,0x8800.w\n"
	"	move.b digi_vol,0x8802.w\n"
	"	addq.l #1,ta_count\n"
	"	bclr #5,0xfa0f.w\n"
	"	rte\n"
	"	.globl count_isr\n"
	"count_isr:\n"
	"	addq.l #1,ta_count\n"
	"	bclr #5,0xfa0f.w\n"
	"	rte\n");

long old_134;
long timer_isr;
static long timer_a_on(void)
{
	volatile unsigned char *mfp = (volatile unsigned char *)0xFFFA00;
	old_134 = *(long *)0x134;
	*(long *)0x134 = timer_isr;
	mfp[0x19] = 0;                  /* TACR: stop */
	mfp[0x1F] = 123;                /* TADR */
	mfp[0x07] |= 0x20;              /* IERA: Timer A */
	mfp[0x13] |= 0x20;              /* IMRA */
	mfp[0x19] = 2;                  /* /10: 2457600 / 10 / 123 = 1998 Hz */
	return 0;
}

/* Timer A counting DMA sound frames (its event input) instead. */
static long timer_a_events(void)
{
	volatile unsigned char *mfp = (volatile unsigned char *)0xFFFA00;
	old_134 = *(long *)0x134;
	*(long *)0x134 = (long)count_isr;
	mfp[0x19] = 0;
	mfp[0x1F] = 1;                  /* every frame */
	mfp[0x07] |= 0x20;
	mfp[0x13] |= 0x20;
	mfp[0x19] = 8;                  /* event count mode */
	return 0;
}

static long timer_a_off(void)
{
	volatile unsigned char *mfp = (volatile unsigned char *)0xFFFA00;
	mfp[0x19] = 0;
	mfp[0x07] &= ~0x20;
	*(long *)0x134 = old_134;
	return 0;
}

static long timer_a_data(void)
{
	return *(volatile unsigned char *)0xFFFA1F;
}

/* The STE's LMC1992, through the Microwire: send one command. */
long mw_cmd;
static long microwire(void)
{
	volatile unsigned short *mw = (volatile unsigned short *)0xFF8922;
	mw[1] = 0x07FF;                 /* mask: 11 bits */
	mw[0] = (unsigned short)mw_cmd;
	while (mw[1] != 0x07FF)
		;
	return 0;
}

/* "digi": a second of the 1000 Hz square, through the YM. "quiet": the
 * same with the LMC1992's master volume at its lowest. "stereo": STE DMA
 * sound, +60 on the left and -60 on the right. */
static int sound_test(const char *what)
{
	Giaccess(0x3F, 7 | 0x80);       /* mixer: tone and noise off */
	if (streq(what, "quiet")) {
		mw_cmd = 0x4C0;             /* 10 011 000000: master volume 0 */
		Supexec(microwire);
	}
	if (streq(what, "stereo")) {
		static char frame[2000];
		for (int i = 0; i < 2000; i += 2) {
			frame[i] = 60;
			frame[i + 1] = -60;
		}
		dma_from = (long)frame;
		dma_to = (long)frame + 2000;
		dma_modebits = 0x00;        /* stereo, 6258 Hz: 0.16 s */
		Supexec(dma_loop);
		for (int i = 0; i < 50; i++)
			Vsync();
		return 0;
	}
	timer_isr = (long)digi_isr;
	Supexec(timer_a_on);
	for (int i = 0; i < 50; i++)
		Vsync();
	Supexec(timer_a_off);
	puts_("Timer A interrupts: ");
	put_dec(ta_count);
	puts_("\r\n");
	return 0;
}

/* The mouse vector, as TOS calls it: a0 points at the packet. */
extern void my_mousevec(void);
__asm__(
	"	.text\n"
	"	.globl my_mousevec\n"
	"my_mousevec:\n"
	"	move.l %a1,-(%sp)\n"
	"	lea got,%a1\n"
	"	add.w ngot,%a1\n"
	"	cmp.w #13,ngot\n"
	"	bgt.s 1f\n"
	"	move.b (%a0),(%a1)+\n"
	"	move.b 1(%a0),(%a1)+\n"
	"	move.b 2(%a0),(%a1)+\n"
	"	addq.w #3,ngot\n"
	"1:	move.l (%sp)+,%a1\n"
	"	rts\n");

long old_mousevec;
static long mousevec_on(void)
{
	long *kv = (long *)Kbdvbase();
	old_mousevec = kv[4];
	kv[4] = (long)my_mousevec;
	return 0;
}

static long mousevec_off(void)
{
	((long *)Kbdvbase())[4] = old_mousevec;
	return 0;
}

/* "mouse": a click and a move (GEMRUN_MOUSE plays them) through the
 * program's own ikbdsys, as raw IKBD bytes. "mousevec": the same through
 * the mouse vector. */
static int mouse_test(int raw)
{
	Supexec(raw ? ikbdsys_on : mousevec_on);
	for (int i = 0; i < 100 && ngot < 9; i++)
		Vsync();
	Supexec(raw ? ikbdsys_off : mousevec_off);
	put_got(raw ? "ikbdsys got" : "mousevec got");
	return 0;
}

static int child(void)
{
	Supexec(hooks_on);      /* and ends without taking them off */
	puts_("child: running, returning 42\r\n");
	return 42;
}

/* ---- video ---- */

/* "raster": a new colour 0 on every line, from Timer B counting display
 * lines, restarted by the VBL. */
unsigned short coltab[200];
unsigned short *rptr;
long old_120;
extern void tb_isr(void), raster_vbl(void);
__asm__(
	"	.text\n"
	"	.globl tb_isr\n"
	"tb_isr:\n"
	"	move.l %a0,-(%sp)\n"
	"	move.l rptr,%a0\n"
	"	move.w (%a0)+,0xffff8240.l\n"
	"	move.l %a0,rptr\n"
	"	move.l (%sp)+,%a0\n"
	"	bclr #0,0xfffffa0f.l\n"
	"	rte\n"
	"	.globl raster_vbl\n"
	"raster_vbl:\n"
	"	move.w coltab,0xffff8240.l\n"
	"	move.l #coltab+2,rptr\n"
	"	clr.b 0xfffffa1b.l\n"
	"	move.b #1,0xfffffa21.l\n"
	"	move.b #8,0xfffffa1b.l\n"
	"	addq.l #1,vbl70_count\n"
	"	move.l old70,-(%sp)\n"
	"	rts\n");

static long raster_on(void)
{
	volatile unsigned char *mfp = (volatile unsigned char *)0xFFFA00;
	for (short i = 0; i < 200; i++)
		coltab[i] = (unsigned short)((i & 7) << 8 | ((i >> 3) & 7) << 4 | ((i >> 6) & 7));
	long *scr = *(long **)0x44E;
	for (short i = 0; i < 8000; i++)
		scr[i] = 0;
	old_120 = *(long *)0x120;
	*(long *)0x120 = (long)tb_isr;
	old70 = *(long *)0x70;
	*(long *)0x70 = (long)raster_vbl;
	mfp[0x07] |= 0x01;              /* IERA: Timer B */
	mfp[0x13] |= 0x01;              /* IMRA */
	return 0;
}

/* Supervisor mode: VBLs in one second by the 200 Hz clock, and the video
 * address counter's lowest and highest offsets from the screen meanwhile. */
long counter_min, counter_max;
static long vbl_rate(void)
{
	volatile unsigned long *hz = (volatile unsigned long *)0x4BA;
	volatile unsigned char *v = (volatile unsigned char *)0xFF8200;
	unsigned long base = (unsigned long)v[1] << 16 | (unsigned long)v[3] << 8 | v[0xD];
	counter_min = 0x7FFFFFFF;
	counter_max = -1;
	unsigned long t = *hz;
	while (*hz == t)
		;
	long n0 = vbl70_count;
	t = *hz + 200;
	while (*hz < t) {
		long c = (long)((unsigned long)v[5] << 16 | (unsigned long)v[7] << 8 | v[9]) - (long)base;
		if (c < counter_min) counter_min = c;
		if (c > counter_max) counter_max = c;
	}
	return vbl70_count - n0;
}

static void say_rate(long n)
{
	puts_("VBL ");
	puts_(n >= 45 && n <= 55 ? "50" : n >= 56 && n <= 65 ? "60" :
		n >= 66 && n <= 76 ? "71" : "?");
	puts_(" Hz (");
	put_dec(n);
	puts_(" a second)\r\n");
}

static long sync60(void)
{
	*(volatile unsigned char *)0xFF820A = 0;
	return 0;
}

/* "vbl" / "vbl60": how often the VBL comes. */
static int vbl_test(int hz60)
{
	if (hz60)
		Supexec(sync60);
	Supexec(hooks_on);
	say_rate(Supexec(vbl_rate));
	Supexec(hooks_off);
	return 0;
}

static int raster_test(void)
{
	Supexec(raster_on);
	long n = Supexec(vbl_rate);
	say_rate(n);
	puts_(counter_min >= 0 && counter_max <= 32000 && counter_max >= 30000 ?
		"the video counter runs over the screen\r\n" : "the video counter is wrong\r\n");
	for (int i = 0; i < 5; i++)
		Vsync();
	/* left running: the screen is saved when the program ends */
	return 0;
}

/* "scroll": the STE's video base low byte, line offset and pixel scroll.
 * Each line has one pixel at x 20; scrolled by 4 it shows at x 16. */
long scroll_regs;
static long scroll_on(void)
{
	volatile unsigned char *v = (volatile unsigned char *)0xFF8200;
	unsigned char *mem = (unsigned char *)scroll_regs;
	unsigned long base = (((unsigned long)mem + 255) & ~255UL) + 8;
	unsigned short *line = (unsigned short *)base;
	for (short y = 0; y < 200; y++) {
		for (short i = 0; i < 88; i++)
			line[i] = 0;
		line[4] = 0x0800;           /* plane 0 of pixels 16-31: pixel 20 */
		line += 88;                 /* 160 + 8 fetched for the scroll + 8 */
	}
	v[0x40] = 0; v[0x41] = 0;       /* colour 0 black */
	v[0x42] = 0x07; v[0x43] = 0x77; /* colour 1 white */
	v[1] = (unsigned char)(base >> 16);
	v[3] = (unsigned char)(base >> 8);
	v[0xD] = (unsigned char)base;
	v[0xF] = 4;                     /* line offset: 4 words */
	v[0x65] = 4;                    /* pixel scroll */
	return (long)v[0xD] << 16 | (long)v[0xF] << 8 | v[0x65];
}

static int scroll_test(void)
{
	scroll_regs = Malloc(40000);
	long r = Supexec(scroll_on);
	puts_("STE video registers read back $");
	put_hex((unsigned long)r, 6);
	puts_("\r\n");
	for (int i = 0; i < 3; i++)
		Vsync();
	return 0;
}

/* "xbtimer": Timer B set up through XBIOS, counting display lines. */
volatile long tb_count;
extern void tb_count_isr(void);
__asm__(
	"	.text\n"
	"	.globl tb_count_isr\n"
	"tb_count_isr:\n"
	"	addq.l #1,tb_count\n"
	"	bclr #0,0xfffffa0f.l\n"
	"	rte\n");

static int xbtimer_test(void)
{
	Xbtimer(1, 8, 4, tb_count_isr);   /* every 4th line */
	for (int i = 0; i < 20; i++)
		Vsync();
	long n = tb_count;
	Jdisint(8);
	for (int i = 0; i < 5; i++)
		Vsync();
	long after = tb_count - n;
	puts_("Timer B from Xbtimer: ");
	put_dec(n);
	puts_(" interrupts in 20 frames, ");
	put_dec(after);
	puts_(" after Jdisint\r\n");
	return n >= 15 * 50 && n <= 25 * 50 && after == 0 ? 0 : 1;
}

/* ---- Line-A ---- */

char *la;
long *la_fonts, *la_funcs;
#define LW(o) (*(volatile short *)(la + (o)))
#define LL(o) (*(volatile long *)(la + (o)))
#define LA_CALL(n) __asm__ volatile(".dc.w 0xA00" #n : : : "d0", "d1", "d2", "a0", "a1", "a2", "memory")

static void la_colour(short c)
{
	for (short p = 0; p < 4; p++)
		LW(24 + 2 * p) = (c >> p) & 1;
}

static short la_get(short x, short y)
{
	short *pts = (short *)LL(12);
	pts[0] = x;
	pts[1] = y;
	short c;
	__asm__ volatile(".dc.w 0xA002\n\tmove.w %%d0,%0" : "=g"(c) : : "d0", "d1", "d2", "a0", "a1", "a2", "memory");
	return c;
}

static void la_line(short x1, short y1, short x2, short y2)
{
	LW(38) = x1; LW(40) = y1; LW(42) = x2; LW(44) = y2;
	LA_CALL(3);
}

static void la_rect(short x1, short y1, short x2, short y2)
{
	LW(38) = x1; LW(40) = y1; LW(42) = x2; LW(44) = y2;
	LA_CALL(5);
}

short bitblt_block[38];
static void la_bitblt(void)
{
	__asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %0,%%a6\n\t.dc.w 0xA007\n\t"
		"move.l (%%sp)+,%%a6" : : "d"(bitblt_block)
		: "d1", "d2", "a0", "a1", "a2", "memory");
}

unsigned short sprite_def[37], sprite_save[5 + 64 * 4];
static void la_sprite(short x, short y)
{
	__asm__ volatile("move.w %0,%%d0\n\tmove.w %1,%%d1\n\tmove.l %2,%%a0\n\t"
		"move.l %3,%%a2\n\t.dc.w 0xA00D" : : "g"(x), "g"(y), "g"(sprite_def), "g"(sprite_save)
		: "d0", "d1", "d2", "a0", "a1", "a2", "memory");
}

static void la_unsprite(void)
{
	__asm__ volatile("move.l %0,%%a2\n\t.dc.w 0xA00C" : : "g"(sprite_save)
		: "d0", "d1", "d2", "a0", "a1", "a2", "memory");
}

short mfdb_screen[10];

/* "linea": draw with each call and read the pixels back (low res). */
static int linea_test(void)
{
	__asm__ volatile(".dc.w 0xA000\n\tmove.l %%a0,%0\n\tmove.l %%a1,%1\n\tmove.l %%a2,%2"
		: "=g"(la), "=g"(la_fonts), "=g"(la_funcs) : : "d0", "d1", "d2", "a0", "a1", "a2", "memory");
	check(LL(4) && LL(8) && LL(12) && LL(16) && LL(20),
		"$A000: CONTRL, INTIN, PTSIN, INTOUT and PTSOUT are set");
	char *f16 = (char *)la_fonts[2];
	check(*(short *)(f16 + 82) == 16 && *(long *)(f16 + 76) != 0 &&
		*(long *)((char *)la_fonts[0] + 84) == la_fonts[1],
		"$A000: three system font headers, chained, the 8x16 one 16 high");
	check(la_funcs[3] != 0, "$A000: the routine table");
	LW(36) = 0;                       /* replace mode */
	LL(46) = 0;                       /* solid */
	LW(54) = 0;                       /* no clipping */
	la_colour(0);
	la_rect(0, 0, 319, 199);          /* clear the screen */

	short *in = (short *)LL(8), *pts = (short *)LL(12), *ctl = (short *)LL(4);
	in[0] = 5; pts[0] = 10; pts[1] = 10;
	LA_CALL(1);
	check(la_get(10, 10) == 5 && la_get(11, 10) == 0, "$A001/$A002: put and get a pixel");

	la_colour(3);
	LW(34) = (short)0xFFFF;
	la_line(0, 20, 99, 20);
	la_line(0, 30, 20, 50);
	check(la_get(50, 20) == 3 && la_get(10, 40) == 3 && la_get(10, 41) == 0,
		"$A003: lines");
	LW(34) = (short)0xF0F0;
	la_line(0, 25, 31, 25);
	check(la_get(2, 25) == 3 && la_get(6, 25) == 0, "$A003: a line style");
	LW(34) = (short)0xFFFF;

	la_colour(6);
	LW(38) = 5; LW(42) = 50; LW(40) = 60;
	LA_CALL(4);
	check(la_get(30, 60) == 6 && la_get(51, 60) == 0, "$A004: a horizontal line");

	la_colour(7);
	la_rect(100, 100, 120, 110);
	check(la_get(110, 105) == 7 && la_get(121, 105) == 0, "$A005: a filled rectangle");
	LW(54) = 1;
	LW(56) = 0; LW(58) = 0; LW(60) = 104; LW(62) = 199;
	la_colour(2);
	la_rect(100, 112, 120, 114);
	check(la_get(104, 113) == 2 && la_get(105, 113) == 0, "$A005: clipped");
	LW(54) = 0;

	la_colour(9);
	ctl[1] = 3;
	pts[0] = 200; pts[1] = 10; pts[2] = 240; pts[3] = 10; pts[4] = 220; pts[5] = 40;
	for (short y = 10; y < 40; y++) {
		LW(40) = y;
		LA_CALL(6);
	}
	check(la_get(220, 20) == 9 && la_get(201, 35) == 0, "$A006: a filled polygon");

	short *b = bitblt_block;
	for (short i = 0; i < 38; i++)
		b[i] = 0;
	long scr = Logbase();
	b[0] = 21; b[1] = 11; b[2] = 4;
	b[5] = 0x0303; b[6] = 0x0303;     /* op 3, copy the source, for all */
	b[7] = 100; b[8] = 100; *(long *)&b[9] = scr; b[11] = 8; b[12] = 160; b[13] = 2;
	b[14] = 150; b[15] = 150; *(long *)&b[16] = scr; b[18] = 8; b[19] = 160; b[20] = 2;
	la_bitblt();
	check(la_get(160, 155) == 7 && la_get(172, 155) == 0, "$A007: a bit block");

	mfdb_screen[0] = mfdb_screen[1] = 0;
	*(long *)&ctl[7] = (long)mfdb_screen;
	*(long *)&ctl[9] = (long)mfdb_screen;
	LW(116) = 0;
	in[0] = 3;
	pts[0] = 100; pts[1] = 100; pts[2] = 120; pts[3] = 110;
	pts[4] = 10; pts[5] = 150; pts[6] = 30; pts[7] = 160;
	LA_CALL(E);
	check(la_get(20, 155) == 7 && la_get(31, 155) == 0, "$A00E: copy a raster form");

	la_colour(1);
	la_line(250, 100, 290, 100);
	la_line(290, 100, 290, 130);
	la_line(290, 130, 250, 130);
	la_line(250, 130, 250, 100);
	la_colour(4);
	in[0] = 1; pts[0] = 270; pts[1] = 115;
	LA_CALL(F);
	check(la_get(270, 115) == 4 && la_get(251, 101) == 4 && la_get(250, 110) == 1 &&
		la_get(295, 115) == 0, "$A00F: seed fill inside a border");

	sprite_def[0] = sprite_def[1] = 0;
	sprite_def[2] = 1; sprite_def[3] = 0; sprite_def[4] = 15;
	for (short i = 0; i < 16; i++) {
		sprite_def[5 + 2 * i] = 0xFFFF;
		sprite_def[6 + 2 * i] = 0xFF00;
	}
	la_sprite(60, 170);
	short on = la_get(61, 171), off = la_get(70, 171);
	la_unsprite();
	check(on == 15 && off == 0 && la_get(61, 171) == 0, "$A00D/$A00C: draw and undraw a sprite");

	LL(84) = *(long *)((char *)la_fonts[1] + 76);    /* the 8x8 font's bits */
	LW(88) = 256;
	LW(72) = 'A' * 8; LW(74) = 0; LW(80) = 8; LW(82) = 8;
	LW(76) = 0; LW(78) = 190; LW(90) = 0; LW(106) = 1; LW(114) = 0;
	LA_CALL(8);
	puts_("$A008 text drew an A\r\n");

	puts_(failures ? "SOME LINE-A CHECKS FAILED\r\n" : "LINE-A CHECKS PASSED\r\n");
	return failures ? 1 : 0;
}

int main(void)
{
	char *cmd = _basepage + 0x80;
	if (cmd[0] >= 5 && streq(cmd + 1, "child"))
		return child();
	if (cmd[0] >= 4 && streq(cmd + 1, "ikbd"))
		return ikbd_test();
	if (cmd[0] >= 4 && (streq(cmd + 1, "digi") || streq(cmd + 1, "quiet")))
		return sound_test(cmd + 1);
	if (cmd[0] >= 6 && streq(cmd + 1, "stereo"))
		return sound_test(cmd + 1);
	if (cmd[0] >= 5 && streq(cmd + 1, "mouse"))
		return mouse_test(1);
	if (cmd[0] >= 8 && streq(cmd + 1, "mousevec"))
		return mouse_test(0);
	if (cmd[0] >= 5 && streq(cmd + 1, "iorec"))
		return iorec_wait();
	if (cmd[0] >= 4 && streq(cmd + 1, "busy")) {
		Supexec(busy_poll);
		puts_("still running after 9 seconds\r\n");
		return 0;
	}
	if (cmd[0] >= 7 && streq(cmd + 1, "xbtimer"))
		return xbtimer_test();
	if (cmd[0] >= 5 && streq(cmd + 1, "linea"))
		return linea_test();
	if (cmd[0] >= 6 && streq(cmd + 1, "raster"))
		return raster_test();
	if (cmd[0] >= 6 && streq(cmd + 1, "scroll"))
		return scroll_test();
	if (cmd[0] >= 3 && streq(cmd + 1, "vbl"))
		return vbl_test(0);
	if (cmd[0] >= 5 && streq(cmd + 1, "vbl60"))
		return vbl_test(1);
	if (cmd[0] >= 3 && streq(cmd + 1, "rez"))
		return rez_report();
	if (cmd[0] >= 5 && streq(cmd + 1, "timer"))
		return timer_wait();

	puts_("Hello from the 68000!\r\n");
	puts_("command line: \"");
	puts_(cmd + 1);
	puts_("\"\r\n");

	check(Sversion() == 0x2000, "Sversion reports GEMDOS 0.20");
	check(Getrez() == 2, "Getrez reports ST high");
	check(Dgetdrv() == 2, "current drive is C:");
	char *env = *(char **)(_basepage + 0x2C);
	check(env != 0 && env[0] != 0, "the basepage has an environment");

	/* Memory */
	long largest = Malloc(-1L);
	check(largest > 100000, "Malloc(-1) reports free memory");
	char *p = (char *)Malloc(1000L);
	check(p != 0, "Malloc(1000)");
	for (int i = 0; i < 1000; i++)
		p[i] = (char)i;
	int same = 1;
	for (int i = 0; i < 1000; i++)
		if (p[i] != (char)i)
			same = 0;
	check(same, "memory holds what was written");
	check(Mfree(p) == 0, "Mfree");
	check(Mfree(p) < 0, "Mfree twice fails");

	/* Files */
	long h = Fcreate("TEST.TXT", 0);
	check(h >= 6, "Fcreate");
	check(Fwrite((short)h, 6L, "gemrun") == 6, "Fwrite");
	check(Fclose((short)h) == 0, "Fclose");
	h = Fopen("test.txt", 0);
	check(h >= 6, "Fopen in a different case");
	char buf[32];
	check(Fread((short)h, 32L, buf) == 6, "Fread gets 6 bytes");
	buf[6] = 0;
	check(streq(buf, "gemrun"), "file holds what was written");
	check(Fseek(0L, (short)h, 2) == 6, "Fseek to the end");
	check(Fseek(10L, (short)h, 0) < 0, "Fseek past the end fails");
	Fseek(0L, (short)h, 0);
	check(Fread((short)h, 0xFFFFFFL, buf) == 6, "Fread of $FFFFFF bytes reads the whole file");
	Fclose((short)h);
	check(Fopen("NOSUCH.TXT", 0) == -33, "Fopen of a missing file gives EFILNF");

	char dta[44];
	Fsetdta(dta);
	long r = Fsfirst("*.TXT", 0);
	int found = 0;
	while (r == 0) {
		if (streq(dta + 30, "TEST.TXT") && *(long *)(dta + 26) == 6)
			found = 1;
		r = Fsnext();
	}
	check(found, "Fsfirst/Fsnext find TEST.TXT, 6 bytes");
	check(Frename("TEST.TXT", "RENAMED.TXT") == 0, "Frename");
	check(Fdelete("RENAMED.TXT") == 0, "Fdelete");
	check(Fsfirst("RENAMED.TXT", 0) < 0, "deleted file is gone");

	/* Folders */
	check(Dcreate("SUBDIR") == 0, "Dcreate");
	check(Dsetpath("SUBDIR") == 0, "Dsetpath");
	char path[128];
	Dgetpath(path, 0);
	check(streq(path, "\\SUBDIR"), "Dgetpath gives \\SUBDIR");
	check(Dsetpath("..") == 0, "Dsetpath ..");
	check(Ddelete("SUBDIR") == 0, "Ddelete");

	/* Supervisor mode */
	check(Super(1L) == 0, "Super(1) says user mode");
	long old = Super(0L);
	check(Super(1L) == -1, "Super(0) enters supervisor mode");
	unsigned long t0 = *(volatile unsigned long *)0x4BA;
	check(*(unsigned long *)0x4F2 != 0, "_sysbase is set");
	Super(old);
	check(Super(1L) == 0, "back in user mode");
	(void)t0;
	check(Supexec(os_version) == 0x0206, "Supexec reads TOS 2.06 from the OS header");
	check(Supexec(rom_end) == 0, "the ROM is 256 KB, as TOS 2.06");
	check(*(volatile long *)8 != 0, "user mode can read the vectors");
	probe_addr = 0x500000;
	check(Supexec(probe_bus) == 1, "reading past the end of memory is a bus error");
	probe_addr = 0xFFFA40;
	check(Supexec(probe_bus) == 1, "there is no SFP004 maths card");
	probe_addr = 0xFFFA01;
	check(Supexec(probe_bus) == 0, "the MFP is there");
	probe_addr = 0x10000;
	check(Supexec(probe_bus) == 0, "reading memory is not");
	probe_addr = 0xE00000;
	check(Supexec(probe_bus) == 0, "reading the ROM is not");

	/* Sound */
	check((Giaccess(0x55, 0x80) & 0xFF) == 0x55, "Giaccess writes and reads the sound chip");
	check(Supexec(psg_direct) == 0x0A, "the sound chip answers at $FF8800");
	check(Supexec(psg_short) == 0x05, "and at $8800.w, as most games write it");
	static const unsigned char tune[] = {0x00, 0x10, 0x08, 0x00, 0x82, 0x05, 0xFF, 0x00};
	Dosound(tune);
	check(Dosound(-1L) != 0, "Dosound plays its list");
	for (int i = 0; i < 40 && Dosound(-1L) != 0; i++)
		Vsync();
	check(Dosound(-1L) == 0, "Dosound finishes its list");

	/* STE DMA sound: play a short frame once, and see it end. */
	static char frame[1250];        /* a fifth of a second at 6258 Hz */
	for (int i = 0; i < 1250; i++)
		frame[i] = (char)((i & 8) ? 60 : -60);
	dma_from = (long)frame;
	dma_to = (long)frame + 1250;
	check(Supexec(dma_play) == 1, "STE DMA sound starts");
	long st = 0;
	for (int i = 0; i < 100 && !(st & 0x10000) && (Supexec(dma_status) & 1); i++) {
		Vsync();
		st = Supexec(dma_status);
	}
	check((st & 0x10001) == 0x10001, "and plays through its frame");
	for (int i = 0; i < 100 && (Supexec(dma_status) & 1); i++)
		Vsync();
	check((Supexec(dma_status) & 1) == 0, "and stops at its end");

	/* MFP Timer A, about 2000 times a second, for a quarter second. */
	timer_isr = (long)count_isr;
	ta_count = 0;
	Supexec(timer_a_on);
	long d1 = Supexec(timer_a_data);
	for (int i = 0; i < 12; i++)
		Vsync();
	Supexec(timer_a_off);
	check(ta_count > 300 && ta_count < 700, "MFP Timer A interrupts at its rate");
	check(d1 >= 1 && d1 <= 123, "and its data register counts down");

	/* Timer A counting DMA frames: a fifth of a second each, looped. */
	ta_count = 0;
	Supexec(timer_a_events);
	dma_from = (long)frame;
	dma_to = (long)frame + 1250;
	Supexec(dma_loop);
	for (int i = 0; i < 40 && ta_count < 2; i++)
		Vsync();
	Supexec(dma_stop);
	Supexec(timer_a_off);
	check(ta_count >= 2, "Timer A counts STE DMA sound frames");

	/* Interrupt routines, 50 times a second. */
	check(Supexec(hooks_on) == 8, "the VBL queue has 8 slots");
	for (int i = 0; i < 100 && (timer_count < 3 || queue_count < 3 || vbl70_count < 3); i++)
		Vsync();
	Supexec(hooks_off);
	check(timer_count >= 3, "etv_timer is called");
	check(timer_ms == 20, "with 20 ms each time");
	check(vbl70_count >= 3, "a $70 handler of the program's runs");
	check(queue_count >= 3, "and the VBL queue runs when it chains to the old one");

	/* Processes */
	char tail[8] __attribute__((aligned(4))) = {5, 'c', 'h', 'i', 'l', 'd', 0};
	long hooks = Supexec(hook_state);
	check(Pexec(0, "TOSTEST.TOS", tail, 0L) == 42, "Pexec runs a child that returns 42");
	check(Supexec(hook_state) == hooks, "the child's timer and VBL hooks are gone once it ends");
	check(Super(1L) == 0, "still in user mode after the child");

	puts_("date word: ");
	put_hex((unsigned long)Tgetdate(), 4);
	puts_("\r\n");
	if (failures) {
		put_dec(failures);
		puts_(" checks failed\r\n");
		return 1;
	}
	puts_("ALL CHECKS PASSED\r\n");
	return 0;
}
