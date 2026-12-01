/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The ST's MFP 68901: its interrupt controller (enable, pending, in
 * service and mask registers, 16 channels in priority order) and its
 * timers A, B and D, which music players use for sampled sound, "SID"
 * effects and digi-drums. Timer C stays with machine.c, which calls
 * etv_timer 50 times a second as TOS does; Timer A also counts the STE's
 * DMA sound frames, as its event input is wired to them.
 *
 * Time here is the host's, in microseconds: the 68000 runs as fast as it
 * can, and the timers fire on time.
 */
#include "machine.h"
#include "tos.h"

#include <string.h>

#define MFP_HZ 2457600.0

static uint8_t reg[0x30];        /* by offset from $FFFA00, odd bytes */

/* Registers */
#define GPIP 0x01
#define AER  0x03
#define DDR  0x05
#define IERA 0x07
#define IERB 0x09
#define IPRA 0x0B
#define IPRB 0x0D
#define ISRA 0x0F
#define ISRB 0x11
#define IMRA 0x13
#define IMRB 0x15
#define VR   0x17
#define TACR 0x19
#define TBCR 0x1B
#define TCDCR 0x1D
#define TADR 0x1F
#define TBDR 0x21
#define TCDR 0x23
#define TDDR 0x25

struct timer {
	int ctrl;          /* control register, and the nibble for C/D */
	int shift;
	int data;          /* data register */
	int chan;          /* interrupt channel */
	uint8_t latch;     /* what the data register reloads from */
	uint8_t count;     /* the counter, in event mode */
	int mode;          /* 0 stopped, 1-7 delay with a prescaler, 8 event */
	double period_us;  /* delay mode: one count down to 0 */
	double next_us;    /* when it next reaches 0 */
	double due_us;     /* when the interrupt pending now was due */
};

/* A, B and D; C is machine.c's. */
static struct timer timers[3] = {
	{TACR, 0, TADR, 13, 0, 0, 0, 0, 0},
	{TBCR, 0, TBDR, 8, 0, 0, 0, 0, 0},
	{TCDCR, 0, TDDR, 4, 0, 0, 0, 0, 0},
};
static const int prescale[8] = {0, 4, 10, 16, 50, 64, 100, 200};

static bool acia_level;          /* channel 6: a keyboard byte waits */

static uint64_t now_us(void)
{
	return machine_now_us();
}

static int ier_bit(int ch, int base)
{
	return ch >= 8 ? reg[base] >> (ch - 8) & 1 : reg[base + 2] >> ch & 1;
}

static void set_bit(int base, int ch, bool on)
{
	int r = ch >= 8 ? base : base + 2;
	int b = ch >= 8 ? ch - 8 : ch;
	if (on)
		reg[r] |= (uint8_t)(1 << b);
	else
		reg[r] &= (uint8_t)~(1 << b);
}

static bool chan_pending(int ch)
{
	return ier_bit(ch, IPRA);
}

/* A channel's interrupt happened: pending, if it is enabled. */
static void raise_chan(int ch)
{
	if (ier_bit(ch, IERA))
		set_bit(IPRA, ch, true);
}

static void timer_start(struct timer *t, uint64_t now)
{
	int ps = t->mode >= 1 && t->mode <= 7 ? prescale[t->mode] : 0;
	int n = t->latch ? t->latch : 256;
	t->period_us = ps ? ps * n / MFP_HZ * 1e6 : 0;
	t->next_us = (double)now + t->period_us;
	t->count = t->latch;
}

void mfp_reset(void)
{
	memset(reg, 0, sizeof(reg));
	/* As TOS leaves it: Timer C, the ACIA and the floppy/hard disk on,
	 * vectors at $100 with software end of interrupt. */
	reg[AER] = 0x04;
	reg[IERA] = reg[IMRA] = 0x1E;
	reg[IERB] = reg[IMRB] = 0x64;
	reg[VR] = 0x48;
	reg[TCDCR] = 0x51;
	reg[TCDR] = 192;
	for (int i = 0; i < 3; i++) {
		timers[i].mode = 0;
		timers[i].latch = timers[i].count = 0;
	}
	acia_level = false;
}

void mfp_update(uint64_t now)
{
	for (int i = 0; i < 3; i++) {
		struct timer *t = &timers[i];
		if (t->mode < 1 || t->mode > 7 || t->period_us <= 0)
			continue;
		if ((double)now < t->next_us || chan_pending(t->chan))
			continue;
		/* Each time it reached 0 gets its interrupt, one after the
		 * other, stamped with when it was due; more than 50 ms behind,
		 * those are let go. */
		if ((double)now > t->next_us + 50000)
			t->next_us = (double)now;
		t->due_us = t->next_us;
		raise_chan(t->chan);
		t->next_us += t->period_us;
	}
	if (acia_level)
		raise_chan(6);
}

static int delay_mode(const struct timer *t, uint8_t ctrl)
{
	int m = (ctrl >> t->shift) & (t->ctrl == TCDCR ? 7 : 15);
	return m;
}

uint8_t mfp_read(uint32_t a, bool colour, bool dma_active)
{
	int r = (int)(a - 0xFFFA00);
	switch (r) {
	case GPIP:
		/* bit 7: mono monitor detect, XOR the STE's DMA sound running;
		 * bit 4: no keyboard or MIDI byte (active low) */
		return (uint8_t)(((colour ^ dma_active) ? 0x80 : 0) | (acia_level ? 0 : 0x10));
	case TADR: case TBDR: case TDDR: {
		struct timer *t = &timers[r == TADR ? 0 : r == TBDR ? 1 : 2];
		if (t->mode == 8)
			return t->count;
		if (t->mode >= 1 && t->mode <= 7 && t->period_us > 0) {
			double left = (t->next_us - (double)now_us()) / t->period_us;
			int n = t->latch ? t->latch : 256;
			int v = (int)(left * n) + 1;
			if (v < 1) v = 1;
			if (v > n) v = n;
			return (uint8_t)v;
		}
		return t->latch;
	}
	case TCDR: {
		/* Timer C, 200 times a second as TOS sets it, for programs
		 * that time short delays by it */
		uint64_t us = now_us();
		return (uint8_t)(192 - (us % 5000) * 192 / 5000);
	}
	default:
		if (r > 0 && r < 0x30 && (r & 1))
			return reg[r];
		return 0xFF;
	}
}

void mfp_write(uint32_t a, uint8_t v)
{
	int r = (int)(a - 0xFFFA00);
	if (r <= 0 || r >= 0x30 || !(r & 1))
		return;
	uint64_t now = now_us();
	switch (r) {
	case IERA: case IERB:
		reg[r] = v;
		reg[r + 4] &= v;          /* disabling a channel clears it pending */
		return;
	case IPRA: case IPRB: case ISRA: case ISRB:
		reg[r] &= v;              /* only clearing bits does anything */
		return;
	case TACR: case TBCR: case TCDCR: {
		reg[r] = v;
		for (int i = 0; i < 3; i++) {
			struct timer *t = &timers[i];
			if (t->ctrl != r)
				continue;
			int m = delay_mode(t, v);
			if (m > 8)
				m = 0;            /* pulse width modes: not used for sound */
			if (m != t->mode) {
				t->mode = m;
				timer_start(t, now);
			}
		}
		return;
	}
	case TADR: case TBDR: case TDDR: {
		struct timer *t = &timers[r == TADR ? 0 : r == TBDR ? 1 : 2];
		t->latch = v;
		if (t->mode == 0) {
			t->count = v;
		} else if (t->mode <= 7) {
			/* takes effect from the next time it reaches 0 */
			int ps = prescale[t->mode];
			t->period_us = ps * (v ? v : 256) / MFP_HZ * 1e6;
		}
		reg[r] = v;
		return;
	}
	default:
		reg[r] = v;
		return;
	}
}

void mfp_set_acia(bool waiting)
{
	acia_level = waiting;
}

/* The STE's DMA sound reached the end of a frame: Timer A counts it in
 * event mode, and GPIP 7 changes. */
void mfp_dma_frame_end(void)
{
	struct timer *t = &timers[0];
	if (t->mode == 8 && --t->count == 0) {
		t->count = t->latch;
		raise_chan(t->chan);
	}
	raise_chan(15);
}

/* The shifter finished a display line: Timer B counts them in event
 * mode, for raster effects. */
void mfp_timer_b_line(void)
{
	struct timer *t = &timers[1];
	if (t->mode == 8 && --t->count == 0) {
		t->count = t->latch;
		raise_chan(t->chan);
	}
}

/* Timer B is counting lines, and its interrupt is on. */
bool mfp_timer_b_counting(void)
{
	return timers[1].mode == 8 && ier_bit(timers[1].chan, IERA);
}

/* Jenabint and Jdisint: a channel's interrupt on (enable and mask) or
 * off (and nothing pending or in service). */
void mfp_enable(int ch, bool on)
{
	set_bit(IERA, ch, on);
	set_bit(IMRA, ch, on);
	if (!on) {
		set_bit(IPRA, ch, false);
		set_bit(ISRA, ch, false);
	}
}

/* The highest channel that may interrupt now, or -1. */
int mfp_next(void)
{
	int pend = reg[IPRA] << 8 | reg[IPRB];
	int mask = reg[IMRA] << 8 | reg[IMRB];
	int isr = reg[ISRA] << 8 | reg[ISRB];
	for (int ch = 15; ch >= 0; ch--) {
		if (isr >> ch & 1)
			return -1;            /* that one, or one above it, is in service */
		if ((pend & mask) >> ch & 1)
			return ch;
	}
	return -1;
}

/* When a timer's pending interrupt was due, in us; 0 for other channels. */
uint64_t mfp_due_us(int ch)
{
	for (int i = 0; i < 3; i++)
		if (timers[i].chan == ch && timers[i].mode >= 1 && timers[i].mode <= 7)
			return (uint64_t)timers[i].due_us;
	return 0;
}

/* Where channel ch's interrupt vector is. */
uint32_t mfp_vector(int ch)
{
	return ((uint32_t)(reg[VR] & 0xF0) + (uint32_t)ch) * 4u;
}

/* The 68000 took channel ch's interrupt (in_service), or there was
 * nothing to take it. */
void mfp_ack(int ch, bool in_service)
{
	set_bit(IPRA, ch, false);
	if (in_service && (reg[VR] & 0x08))
		set_bit(ISRA, ch, true);
}

/* A timer is running fast enough that the 68000 must stop for it often. */
bool mfp_fast(void)
{
	for (int i = 0; i < 3; i++)
		if (timers[i].mode >= 1 && timers[i].mode <= 7 &&
				ier_bit(timers[i].chan, IERA) && ier_bit(timers[i].chan, IMRA))
			return true;
	return false;
}

/* Any interrupt the program may be waiting for. */
bool mfp_active(void)
{
	return mfp_fast() || (timers[0].mode == 8 && ier_bit(13, IERA)) ||
		mfp_timer_b_counting() ||
		ier_bit(15, IERA);
}
