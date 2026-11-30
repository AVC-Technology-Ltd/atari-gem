/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The ST's sound chip, a Yamaha YM2149: three square wave tones, a noise
 * generator and a volume envelope. Programs reach it through the
 * registers at $FF8800, Giaccess, or Dosound, which plays a list of
 * register writes 50 times a second. Here a thread makes the samples and
 * plays them through PulseAudio (PipeWire on Raspberry Pi OS, WSLg on
 * Windows). The thread starts with the first sound, so a program that
 * makes none opens no audio.
 */
#include "machine.h"
#include "tos.h"

#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef HAVE_PULSE
#include <pulse/error.h>
#include <pulse/simple.h>
#endif

#define RATE 44100
#define CLOCK 2000000.0             /* the ST's YM2149 runs at 2 MHz */
#define TICK (RATE / 50)            /* Dosound steps 50 times a second */
#define SEQ_MAX 8192

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t reg[16];
static int selected;

/* generator state */
static double tone_count[3];
static bool tone_out[3];
static double noise_count;
static uint32_t lfsr = 1;
static bool noise_out;
static double env_count;
static int env_step, env_att;
static bool env_hold;

/* Dosound */
static uint8_t seq[SEQ_MAX];
static int seq_len, seq_pos;
static uint32_t seq_addr;           /* where the program's list is */
static bool seq_on;
static int seq_wait, seq_tmp;
static bool loop_on;
static int loop_reg, loop_inc, loop_end;
static int tick_left = TICK;

/* STE DMA sound: 8 bit signed samples straight from memory, mono or
 * stereo, at one of four rates. */
static uint8_t dma_ctrl, dma_mode;
static uint32_t dma_start_reg, dma_end_reg;
static uint32_t dma_start, dma_end;
static double dma_pos;              /* address being played, fractional */
static uint16_t mw_data, mw_mask;   /* Microwire (volume and tone) */

static float level[32];
static bool started;

/* ---- the chip ---- */

static int tone_period(int ch)
{
	int p = reg[2 * ch] | (reg[2 * ch + 1] & 0x0F) << 8;
	return p ? p : 1;
}

static void set_reg(int r, int v)
{
	r &= 15;
	static const uint8_t mask[16] = {0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F,
		0x1F, 0xFF, 0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF};
	reg[r] = (uint8_t)(v & mask[r]);
	if (r == 13) {
		/* a new envelope shape starts it again */
		env_att = reg[13] & 4 ? 31 : 0;
		env_step = 31;
		env_hold = false;
		env_count = 0;
	}
}

static void env_advance(void)
{
	if (env_hold)
		return;
	if (--env_step >= 0)
		return;
	int shape = reg[13];
	if (!(shape & 8)) {             /* one sweep, then silence */
		env_step = 0;
		env_att = 0;
		env_hold = true;
	} else if (shape & 1) {         /* one sweep, then hold */
		env_step = 0;
		if (shape & 2)
			env_att ^= 31;
		env_hold = true;
	} else {                        /* repeat, flipping if alternate */
		env_step = 31;
		if (shape & 2)
			env_att ^= 31;
	}
}

static void dosound_tick(void)
{
	if (!seq_on)
		return;
	if (loop_on) {
		set_reg(loop_reg, seq_tmp);
		seq_tmp = (seq_tmp + loop_inc) & 0xFF;
		if (((seq_tmp - loop_inc) & 0xFF) == loop_end)
			loop_on = false;
		return;
	}
	if (seq_wait > 0) {
		seq_wait--;
		return;
	}
	while (seq_on && seq_pos < seq_len) {
		int c = seq[seq_pos++];
		if (c < 0x80) {
			if (seq_pos >= seq_len)
				break;
			set_reg(c, seq[seq_pos++]);
		} else if (c == 0x80) {
			if (seq_pos >= seq_len)
				break;
			seq_tmp = seq[seq_pos++];
		} else if (c == 0x81) {
			if (seq_pos + 3 > seq_len)
				break;
			loop_reg = seq[seq_pos++];
			loop_inc = (int8_t)seq[seq_pos++];
			loop_end = seq[seq_pos++];
			loop_on = true;
			return;
		} else {
			int n = seq_pos < seq_len ? seq[seq_pos++] : 0;
			if (n == 0)
				break;              /* the end of the list */
			seq_wait = n - 1;
			return;
		}
	}
	seq_on = false;
}

/* The DMA sound's next sample, -1 to 1; the lock is held. */
static double dma_sample(void)
{
	if (!(dma_ctrl & 1))
		return 0;
	static const double rates[4] = {6258, 12517, 25033, 50066};
	bool mono = dma_mode & 0x80;
	uint32_t a = (uint32_t)dma_pos & ~(mono ? 0u : 1u);
	if (a >= dma_end) {
		if (!(dma_ctrl & 2)) {
			dma_ctrl &= ~1;         /* played once: stop */
			return 0;
		}
		dma_start = dma_start_reg;  /* loop, with the latest frame */
		dma_end = dma_end_reg;
		dma_pos = dma_start;
		a = dma_start;
		if (dma_end <= dma_start)
			return 0;
	}
	double v;
	if (a + 1 >= M.ram_size)
		v = 0;
	else if (mono)
		v = (int8_t)M.ram[a] / 128.0;
	else
		v = ((int8_t)M.ram[a] + (int8_t)M.ram[a + 1]) / 256.0;
	dma_pos += rates[dma_mode & 3] / RATE * (mono ? 1 : 2);
	return v;
}

/* Make n samples; the lock is held. */
static void generate(int16_t *out, int n)
{
	static double dc;
	const double tone_step = CLOCK / 16 / RATE;
	/* A whole envelope takes 256 clocks times its period; the YM2149
	 * takes it in 32 steps. */
	const double env_rate = CLOCK / 8 / RATE;
	for (int i = 0; i < n; i++) {
		if (--tick_left <= 0) {
			tick_left = TICK;
			dosound_tick();
		}
		for (int ch = 0; ch < 3; ch++) {
			tone_count[ch] += tone_step;
			int p = tone_period(ch);
			while (tone_count[ch] >= p) {
				tone_count[ch] -= p;
				tone_out[ch] = !tone_out[ch];
			}
		}
		int np = reg[6] & 0x1F;
		noise_count += tone_step / 2;
		while (noise_count >= (np ? np : 1)) {
			noise_count -= np ? np : 1;
			/* 17 bit shift register, taps 0 and 3 */
			uint32_t bit = (lfsr ^ (lfsr >> 3)) & 1;
			lfsr = (lfsr >> 1) | (bit << 16);
			noise_out = lfsr & 1;
		}
		int ep = reg[11] | reg[12] << 8;
		env_count += env_rate;
		while (env_count >= (ep ? ep : 1)) {
			env_count -= ep ? ep : 1;
			env_advance();
		}
		double sum = 0;
		for (int ch = 0; ch < 3; ch++) {
			bool tone_off = reg[7] & (1 << ch), noise_off = reg[7] & (8 << ch);
			if (!((tone_out[ch] || tone_off) && (noise_out || noise_off)))
				continue;
			int v = reg[8 + ch];
			sum += v & 0x10 ? level[env_step ^ env_att] : level[(v & 15) * 2 + 1];
		}
		/* The chip only pushes one way; take away the average. */
		dc += (sum - dc) * 0.0005;
		double s = (sum - dc) * 40000 + dma_sample() * 20000;
		out[i] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
	}
}

/* ---- playing ---- */

/* Without a sound server the sound still runs, silently and in time, so
 * a program waiting for Dosound to finish is not kept waiting.
 * GEMRUN_SOUND_FILE=path also writes the samples there (raw, signed 16
 * bit, mono, 44100 Hz), for checking what a program played. */
static void *player(void *arg)
{
	(void)arg;
	int16_t buf[RATE / 100];
	const char *path = getenv("GEMRUN_SOUND_FILE");
	FILE *rec = path && *path ? fopen(path, "wb") : NULL;
#ifdef HAVE_PULSE
	pa_simple *pa = NULL;
	if (!rec) {
		pa_sample_spec ss = {PA_SAMPLE_S16LE, RATE, 1};
		pa_buffer_attr ba = {
			.maxlength = (uint32_t)-1,
			.tlength = RATE / 20 * 2,   /* 50 ms */
			.prebuf = (uint32_t)-1,
			.minreq = (uint32_t)-1,
			.fragsize = (uint32_t)-1,
		};
		int err = 0;
		pa = pa_simple_new(NULL, "gemrun", PA_STREAM_PLAYBACK, NULL,
			gemrun_program_name(), &ss, NULL, &ba, &err);
		if (!pa)
			tos_log("no sound: %s", pa_strerror(err));
	}
#else
	if (!rec)
		tos_log("no sound: gemrun was built without PulseAudio");
#endif
	struct timespec next;
	clock_gettime(CLOCK_MONOTONIC, &next);
	for (;;) {
		pthread_mutex_lock(&lock);
		generate(buf, RATE / 100);
		pthread_mutex_unlock(&lock);
		if (rec)
			fwrite(buf, sizeof(buf), 1, rec), fflush(rec);
#ifdef HAVE_PULSE
		int err;
		if (pa && pa_simple_write(pa, buf, sizeof(buf), &err) >= 0)
			continue;   /* the write waits for the sound card */
		if (pa) {
			tos_log("sound stopped: %s", pa_strerror(err));
			pa_simple_free(pa);
			pa = NULL;
		}
#endif
		next.tv_nsec += 10000000;
		if (next.tv_nsec >= 1000000000) {
			next.tv_nsec -= 1000000000;
			next.tv_sec++;
		}
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
	}
	return NULL;
}

/* The lock is held. */
static void start(void)
{
	if (started)
		return;
	started = true;
	/* 32 envelope levels, 1.5 dB apart; the fixed volumes are every
	 * other one. */
	for (int i = 1; i < 32; i++)
		level[i] = (float)(pow(10.0, (i - 31) * 1.5 / 20.0) / 3);
	level[0] = 0;
	pthread_t t;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&t, &a, player, NULL) != 0)
		tos_log("no sound: could not start the sound thread");
	pthread_attr_destroy(&a);
}

void psg_select(int r)
{
	pthread_mutex_lock(&lock);
	selected = r & 0xFF;
	pthread_mutex_unlock(&lock);
}

void psg_write(int v)
{
	pthread_mutex_lock(&lock);
	if (selected < 16) {
		/* Port A and B (14, 15) drive the floppy and the printer, which
		 * make no sound: do not open audio for them. */
		if (selected < 14)
			start();
		set_reg(selected, v);
	}
	pthread_mutex_unlock(&lock);
}

int psg_read(void)
{
	pthread_mutex_lock(&lock);
	int v = selected < 16 ? reg[selected] : 0xFF;
	pthread_mutex_unlock(&lock);
	return v;
}

/* XBIOS 32. Returns the list still being played, as TOS does when asked
 * with a negative address, or the address passed. */
uint32_t psg_dosound(uint32_t addr)
{
	pthread_mutex_lock(&lock);
	uint32_t now = seq_on ? seq_addr + (uint32_t)seq_pos : 0;
	if ((int32_t)addr >= 0) {
		/* Copy the list, so the sound thread need not read emulated
		 * memory while the program runs. */
		int n = 0;
		while (n < SEQ_MAX) {
			int c = mem_r8(addr + (uint32_t)n);
			int len = c < 0x80 || c == 0x80 ? 2 : c == 0x81 ? 4 : 2;
			for (int i = 0; i < len && n < SEQ_MAX; i++, n++)
				seq[n] = mem_r8(addr + (uint32_t)n);
			if (c >= 0x82 && seq[n - 1] == 0)
				break;
		}
		seq_len = n;
		seq_pos = 0;
		seq_addr = addr;
		seq_wait = 0;
		loop_on = false;
		seq_on = true;
		tick_left = 1;              /* start on the next sample */
		start();
		now = addr;
	}
	pthread_mutex_unlock(&lock);
	return now;
}

/* The DMA sound registers, $FF8900-$FF8925 (byte access). */
void dma_snd_write(uint32_t a, uint8_t v)
{
	pthread_mutex_lock(&lock);
	switch (a & 0xFF) {
	case 0x01:
		if ((v & 1) && !(dma_ctrl & 1)) {
			dma_start = dma_start_reg;
			dma_end = dma_end_reg;
			dma_pos = dma_start;
			start();
		}
		dma_ctrl = v & 3;
		break;
	case 0x03: dma_start_reg = (dma_start_reg & 0x00FFFF) | (uint32_t)v << 16; break;
	case 0x05: dma_start_reg = (dma_start_reg & 0xFF00FF) | (uint32_t)v << 8; break;
	case 0x07: dma_start_reg = (dma_start_reg & 0xFFFF00) | (v & 0xFE); break;
	case 0x0F: dma_end_reg = (dma_end_reg & 0x00FFFF) | (uint32_t)v << 16; break;
	case 0x11: dma_end_reg = (dma_end_reg & 0xFF00FF) | (uint32_t)v << 8; break;
	case 0x13: dma_end_reg = (dma_end_reg & 0xFFFF00) | (v & 0xFE); break;
	case 0x21: dma_mode = v & 0x83; break;
	case 0x22: mw_data = (uint16_t)((mw_data & 0xFF) | v << 8); break;
	case 0x23: mw_data = (uint16_t)((mw_data & 0xFF00) | v); break;
	case 0x24: mw_mask = (uint16_t)((mw_mask & 0xFF) | v << 8); break;
	case 0x25: mw_mask = (uint16_t)((mw_mask & 0xFF00) | v); break;
	default: break;
	}
	pthread_mutex_unlock(&lock);
}

uint8_t dma_snd_read(uint32_t a)
{
	pthread_mutex_lock(&lock);
	uint32_t pos = (dma_ctrl & 1) ? (uint32_t)dma_pos : dma_start_reg;
	uint8_t v;
	switch (a & 0xFF) {
	case 0x01: v = dma_ctrl; break;
	case 0x03: v = (uint8_t)(dma_start_reg >> 16); break;
	case 0x05: v = (uint8_t)(dma_start_reg >> 8); break;
	case 0x07: v = (uint8_t)dma_start_reg; break;
	case 0x09: v = (uint8_t)(pos >> 16); break;
	case 0x0B: v = (uint8_t)(pos >> 8); break;
	case 0x0D: v = (uint8_t)pos; break;
	case 0x0F: v = (uint8_t)(dma_end_reg >> 16); break;
	case 0x11: v = (uint8_t)(dma_end_reg >> 8); break;
	case 0x13: v = (uint8_t)dma_end_reg; break;
	case 0x21: v = dma_mode; break;
	/* The Microwire sends at once here: the mask reads back as written,
	 * which is what programs wait for. */
	case 0x22: v = (uint8_t)(mw_data >> 8); break;
	case 0x23: v = (uint8_t)mw_data; break;
	case 0x24: v = (uint8_t)(mw_mask >> 8); break;
	case 0x25: v = (uint8_t)mw_mask; break;
	default: v = 0; break;
	}
	pthread_mutex_unlock(&lock);
	return v;
}

/* XBIOS 28: reg bit 7 set writes data, else reads. */
int psg_giaccess(int data, int r)
{
	psg_select(r & 0x0F);
	if (r & 0x80)
		psg_write(data);
	return psg_read();
}
