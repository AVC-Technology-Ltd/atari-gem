/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The ST's sound chip, a Yamaha YM2149: three square wave tones, a noise
 * generator and a volume envelope. Programs reach it through the
 * registers at $FF8800, Giaccess, or Dosound, which plays a list of
 * register writes 50 times a second. The STE adds DMA sound (8 bit
 * samples from memory, mono or stereo, at four rates) and an LMC1992 for
 * volume and tone, reached through the Microwire. A thread makes the
 * samples and plays them in stereo through PulseAudio (PipeWire on
 * Raspberry Pi OS, WSLg on Windows).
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
#include <unistd.h>

#ifdef HAVE_PULSE
#include <pulse/error.h>
#include <pulse/simple.h>
#endif

#define RATE 44100
#define CLOCK 2000000.0             /* the ST's YM2149 runs at 2 MHz */
#define SEQ_MAX 8192
#define LATENCY_US 50000            /* the sound lags the 68000 by this */

/*
 * The 68000 and the sound thread run apart. What the program does to the
 * chips goes into a queue of events stamped with the time it happened,
 * and the sound thread plays them LATENCY_US later at exactly those
 * times. So a program playing samples through the YM's volume registers
 * from an MFP timer 10,000 times a second sounds as it would on an ST.
 */
enum { EV_REG, EV_DMA, EV_DMA_STOP, EV_LMC };
struct event {
	uint64_t us;
	uint8_t kind, r, v, mode;
	uint32_t a, b;
};
#define EVQ 65536
static struct event evq[EVQ];
static unsigned ev_head, ev_tail;   /* consumer, producer (atomic) */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;   /* start() only */
static bool started;

/* ---- the 68000's side ---- */

static uint8_t cpu_reg[16];         /* as the program last wrote them */
static int selected;

/* Dosound, stepped 50 times a second */
static uint8_t seq[SEQ_MAX];
static int seq_len, seq_pos;
static uint32_t seq_addr;           /* where the program's list is */
static bool seq_on;
static int seq_wait, seq_tmp;
static bool loop_on;
static int loop_reg, loop_inc, loop_end;
static uint64_t next_dos_us;

/* STE DMA sound as the 68000 sees it: frames start and end on time */
static uint8_t dma_ctrl, dma_mode;
static uint32_t dma_start_reg, dma_end_reg;
static struct {
	bool on;
	uint32_t start, end;    /* the frame playing */
	double t0;              /* when its first byte played, us */
	double bps;             /* bytes a second */
} dm;
static uint16_t mw_data, mw_mask;   /* Microwire (to the LMC1992) */

static const double dma_rates[4] = {6258, 12517, 25033, 50066};

static uint64_t now_us(void)
{
	return machine_event_us();
}

static void push(uint64_t us, int kind, int r, int v, uint32_t a, uint32_t b, int mode)
{
	if (!started)
		return;
	unsigned t = ev_tail, h = __atomic_load_n(&ev_head, __ATOMIC_ACQUIRE);
	if (t - h >= EVQ)
		return;                     /* the sound thread is stuck: drop */
	struct event *e = &evq[t % EVQ];
	e->us = us;
	e->kind = (uint8_t)kind;
	e->r = (uint8_t)r;
	e->v = (uint8_t)v;
	e->mode = (uint8_t)mode;
	e->a = a;
	e->b = b;
	__atomic_store_n(&ev_tail, t + 1, __ATOMIC_RELEASE);
}

static void start(void);

static void cpu_set_reg(uint64_t us, int r, int v)
{
	static const uint8_t mask[16] = {0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F,
		0x1F, 0xFF, 0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF};
	r &= 15;
	cpu_reg[r] = (uint8_t)(v & mask[r]);
	push(us, EV_REG, r, cpu_reg[r], 0, 0, 0);
}

static void dosound_step(uint64_t us)
{
	if (!seq_on)
		return;
	if (loop_on) {
		cpu_set_reg(us, loop_reg, seq_tmp);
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
			cpu_set_reg(us, c, seq[seq_pos++]);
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

static double dma_bps(void)
{
	return dma_rates[dma_mode & 3] * (dma_mode & 0x80 ? 1 : 2);
}

/* Start the frame in the start and end registers at time t. */
static bool dma_frame(double t)
{
	dm.start = dma_start_reg;
	dm.end = dma_end_reg;
	dm.t0 = t;
	dm.bps = dma_bps();
	if (dm.end <= dm.start) {
		dm.on = false;
		dma_ctrl &= ~1;
		push((uint64_t)t, EV_DMA_STOP, 0, 0, 0, 0, 0);
		return false;
	}
	dm.on = true;
	push((uint64_t)t, EV_DMA, 0, 0, dm.start, dm.end, dma_mode);
	return true;
}

/* Frames that have ended by now: count them for the MFP, then play the
 * next (the registers as they are now) or stop. */
static void dma_update(uint64_t now)
{
	while (dm.on) {
		double tend = dm.t0 + (dm.end - dm.start) / dm.bps * 1e6;
		if ((double)now < tend)
			return;
		if ((double)now > tend + 1e6)
			tend = (double)now;     /* long stalled: carry on from now */
		mfp_dma_frame_end();
		if (!(dma_ctrl & 2)) {
			dm.on = false;
			dma_ctrl &= ~1;         /* played once: stop */
			push((uint64_t)tend, EV_DMA_STOP, 0, 0, 0, 0, 0);
			return;
		}
		if (!dma_frame(tend))
			return;
	}
}

static uint32_t dma_counter(uint64_t now)
{
	if (!dm.on)
		return dma_start_reg;
	double p = dm.start + ((double)now - dm.t0) * 1e-6 * dm.bps;
	uint32_t a = (uint32_t)p & ~1u;
	return a < dm.end ? a : dm.end;
}

/* The LMC1992 takes 11 bits: 10, then a command and its value. The
 * Microwire sends the data bits where the mask has a 1, from the top. */
static void microwire_send(uint64_t now)
{
	unsigned v = 0, n = 0;
	for (int b = 15; b >= 0; b--)
		if (mw_mask >> b & 1) {
			v = v << 1 | (mw_data >> b & 1);
			n++;
		}
	if (n < 11 || ((v >> 9) & 3) != 2)
		return;
	push(now, EV_LMC, (v >> 6) & 7, v & 0x3F, 0, 0, 0);
}

/* Called between slices of 68000 time and while TOS calls wait. */
void psg_tick(uint64_t now)
{
	if (seq_on) {
		if (now > next_dos_us + 200000)
			next_dos_us = now;
		while (seq_on && now >= next_dos_us) {
			dosound_step(next_dos_us);
			next_dos_us += 20000;
		}
	}
	dma_update(now);
}

bool psg_dma_active(void)
{
	dma_update(now_us());
	return dm.on;
}

/* ---- the sound thread's side ---- */

static uint8_t reg[16];
static double tone_count[3];
static bool tone_out[3];
static double noise_count;
static uint32_t lfsr = 1;
static bool noise_out;
static double env_count;
static int env_step, env_att;
static bool env_hold;
static float level[32];

static struct {
	bool on;
	double pos;
	uint32_t end;
	uint8_t mode;
} ds;                                /* the DMA frame being played */

/* LMC1992: volumes and tone, in gains */
static double g_master = 1, g_left = 1, g_right = 1, g_ym = 1;
static double g_bass = 1, g_treble = 1;

static int tone_period(int ch)
{
	int p = reg[2 * ch] | (reg[2 * ch + 1] & 0x0F) << 8;
	return p ? p : 1;
}

static void set_reg(int r, int v)
{
	reg[r & 15] = (uint8_t)v;
	if ((r & 15) == 13) {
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

static double db(int d)
{
	return pow(10.0, d / 20.0);
}

static void lmc(int cmd, int val)
{
	switch (cmd) {
	case 0: g_ym = val == 0 ? db(-12) : val == 2 ? 0 : 1; break;   /* mixer */
	case 1: g_bass = db(2 * ((val > 12 ? 12 : val) - 6)); break;
	case 2: g_treble = db(2 * ((val > 12 ? 12 : val) - 6)); break;
	case 3: g_master = db(-80 + 2 * (val > 40 ? 40 : val)); break;
	case 4: g_right = db(-40 + 2 * (val > 20 ? 20 : val)); break;
	case 5: g_left = db(-40 + 2 * (val > 20 ? 20 : val)); break;
	default: break;
	}
}

static void apply(const struct event *e)
{
	switch (e->kind) {
	case EV_REG: set_reg(e->r, e->v); break;
	case EV_DMA:
		ds.on = true;
		ds.pos = e->a;
		ds.end = e->b;
		ds.mode = e->mode;
		break;
	case EV_DMA_STOP: ds.on = false; break;
	case EV_LMC: lmc(e->r, e->v); break;
	default: break;
	}
}

/* The DMA sound's next sample pair, -1 to 1. */
static void dma_sample(double *l, double *r)
{
	*l = *r = 0;
	if (!ds.on)
		return;
	bool mono = ds.mode & 0x80;
	uint32_t a = (uint32_t)ds.pos & ~(mono ? 0u : 1u);
	if (a >= ds.end || a + 1 >= M.ram_size)
		return;                     /* the next frame comes as an event */
	if (mono) {
		*l = *r = (int8_t)M.ram[a] / 128.0;
	} else {
		*l = (int8_t)M.ram[a] / 128.0;
		*r = (int8_t)M.ram[a + 1] / 128.0;
	}
	ds.pos += dma_rates[ds.mode & 3] / RATE * (mono ? 1 : 2);
}

/* Make n stereo samples for the time from t0 (us). */
static void generate(int16_t *out, int n, double t0)
{
	static double dc, lowl, lowr, highl, highr, prevl, prevr;
	const double tone_step = CLOCK / 16 / RATE;
	/* A whole envelope takes 256 clocks times its period; the YM2149
	 * takes it in 32 steps. */
	const double env_rate = CLOCK / 8 / RATE;
	const double a_low = 1 - exp(-2 * M_PI * 120.0 / RATE);    /* bass */
	const double a_high = exp(-2 * M_PI * 8000.0 / RATE);       /* treble */
	for (int i = 0; i < n; i++) {
		double t = t0 + i * 1e6 / RATE;
		for (;;) {
			unsigned h = ev_head;
			if (h == __atomic_load_n(&ev_tail, __ATOMIC_ACQUIRE) ||
					(double)evq[h % EVQ].us > t)
				break;
			apply(&evq[h % EVQ]);
			__atomic_store_n(&ev_head, h + 1, __ATOMIC_RELEASE);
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
		double ym = (sum - dc) * g_ym * (40000.0 / 32768);
		double dl, dr;
		dma_sample(&dl, &dr);
		double l = ym + dl * (20000.0 / 32768), r = ym + dr * (20000.0 / 32768);
		/* bass and treble, as shelves */
		if (g_bass != 1 || g_treble != 1) {
			lowl += (l - lowl) * a_low;
			lowr += (r - lowr) * a_low;
			highl = a_high * (highl + l - prevl);
			highr = a_high * (highr + r - prevr);
			prevl = l;
			prevr = r;
			l += (g_bass - 1) * lowl + (g_treble - 1) * highl;
			r += (g_bass - 1) * lowr + (g_treble - 1) * highr;
		}
		l *= g_master * g_left * 32768;
		r *= g_master * g_right * 32768;
		out[2 * i] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
		out[2 * i + 1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
	}
}

/* ---- playing ---- */

/* Without a sound server the sound still runs, silently and in time.
 * GEMRUN_SOUND_FILE=path also writes the samples there (raw, signed 16
 * bit, stereo, 44100 Hz), for checking what a program played. */
static volatile bool stop_req, stopped;

static void *player(void *arg)
{
	(void)arg;
	enum { N = RATE / 100 };            /* 10 ms at a time */
	int16_t buf[2 * N];
	const char *path = getenv("GEMRUN_SOUND_FILE");
	FILE *rec = path && *path ? fopen(path, "wb") : NULL;
#ifdef HAVE_PULSE
	pa_simple *pa = NULL;
	if (!rec) {
		pa_sample_spec ss = {PA_SAMPLE_S16LE, RATE, 2};
		pa_buffer_attr ba = {
			.maxlength = (uint32_t)-1,
			.tlength = RATE / 20 * 4,   /* 50 ms */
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
	double play = (double)now_us() - LATENCY_US;
	while (!stop_req) {
		/* Keep LATENCY_US behind the 68000: the sound card's clock and
		 * the host's drift apart, a little. */
		double target = (double)now_us() - LATENCY_US;
		if (play < target - 200000 || play > target + 100000)
			play = target;
		else
			play += (target - play) / 64;
		generate(buf, N, play);
		play += N * 1e6 / RATE;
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
	if (rec)
		fclose(rec);
#ifdef HAVE_PULSE
	if (pa)
		pa_simple_free(pa);
#endif
	stopped = true;
	return NULL;
}

/* Stop the sound thread before the 68000's memory goes; false if it
 * did not stop in time. */
bool psg_stop(void)
{
	if (!started)
		return true;
	stop_req = true;
	for (int i = 0; i < 100 && !stopped; i++)
		usleep(2000);
	return stopped;
}

/* The first sound starts the thread; a program that makes none opens no
 * audio. */
static void start(void)
{
	pthread_mutex_lock(&lock);
	if (started) {
		pthread_mutex_unlock(&lock);
		return;
	}
	/* 32 envelope levels, 1.5 dB apart; the fixed volumes are every
	 * other one. */
	for (int i = 1; i < 32; i++)
		level[i] = (float)(pow(10.0, (i - 31) * 1.5 / 20.0) / 3);
	level[0] = 0;
	for (int r = 0; r < 16; r++)
		reg[r] = cpu_reg[r];
	started = true;
	pthread_t t;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&t, &a, player, NULL) != 0)
		tos_log("no sound: could not start the sound thread");
	pthread_attr_destroy(&a);
	pthread_mutex_unlock(&lock);
}

void psg_select(int r)
{
	selected = r & 0xFF;
}

void psg_write(int v)
{
	if (selected >= 16)
		return;
	/* Port A and B (14, 15) drive the floppy and the printer, which make
	 * no sound: do not open audio for them. */
	if (selected < 14)
		start();
	cpu_set_reg(now_us(), selected, v);
}

int psg_read(void)
{
	return selected < 16 ? cpu_reg[selected] : 0xFF;
}

/* XBIOS 32. Returns the list still being played, as TOS does when asked
 * with a negative address, or the address passed. */
uint32_t psg_dosound(uint32_t addr)
{
	psg_tick(now_us());
	uint32_t now = seq_on ? seq_addr + (uint32_t)seq_pos : 0;
	if ((int32_t)addr >= 0) {
		/* Copy the list: the program may change it while it plays, and
		 * TOS reads it as it goes, but most lists are fixed. */
		int n = 0;
		while (n < SEQ_MAX) {
			int c = mem_r8(addr + (uint32_t)n);
			int len = c < 0x80 || c == 0x80 ? 2 : c == 0x81 ? 4 : 2;
			for (int i = 0; i < len && n < SEQ_MAX; i++, n++)
				seq[n] = mem_r8(addr + (uint32_t)n);
			if (c >= 0x82 && seq[n - 1] == 0)
				break;
		}
		start();
		seq_len = n;
		seq_pos = 0;
		seq_addr = addr;
		seq_wait = 0;
		loop_on = false;
		seq_on = true;
		next_dos_us = now_us();
		psg_tick(next_dos_us);      /* the first step at once */
		now = addr;
	}
	return now;
}

/* The DMA sound registers, $FF8900-$FF8925 (byte access). */
void dma_snd_write(uint32_t a, uint8_t v)
{
	uint64_t now = now_us();
	dma_update(now);
	switch (a & 0xFF) {
	case 0x01:
		if ((v & 1) && !dm.on) {
			start();
			dma_ctrl = v & 3;
			dma_frame((double)now);
		} else if (!(v & 1) && dm.on) {
			dm.on = false;
			push(now, EV_DMA_STOP, 0, 0, 0, 0, 0);
		}
		dma_ctrl = (uint8_t)((v & 3) & (dm.on ? 3 : 2));
		break;
	case 0x03: dma_start_reg = (dma_start_reg & 0x00FFFF) | (uint32_t)v << 16; break;
	case 0x05: dma_start_reg = (dma_start_reg & 0xFF00FF) | (uint32_t)v << 8; break;
	case 0x07: dma_start_reg = (dma_start_reg & 0xFFFF00) | (v & 0xFE); break;
	case 0x0F: dma_end_reg = (dma_end_reg & 0x00FFFF) | (uint32_t)v << 16; break;
	case 0x11: dma_end_reg = (dma_end_reg & 0xFF00FF) | (uint32_t)v << 8; break;
	case 0x13: dma_end_reg = (dma_end_reg & 0xFFFF00) | (v & 0xFE); break;
	case 0x21:
		if ((v & 0x83) != dma_mode && dm.on) {
			/* a new rate or channels from here on in this frame */
			uint32_t at = dma_counter(now);
			dma_mode = v & 0x83;
			dm.bps = dma_bps();
			dm.start = at;
			dm.t0 = (double)now;
			push(now, EV_DMA, 0, 0, at, dm.end, dma_mode);
		}
		dma_mode = v & 0x83;
		break;
	case 0x22: mw_data = (uint16_t)((mw_data & 0xFF) | v << 8); break;
	case 0x23:
		mw_data = (uint16_t)((mw_data & 0xFF00) | v);
		start();
		microwire_send(now);
		break;
	case 0x24: mw_mask = (uint16_t)((mw_mask & 0xFF) | v << 8); break;
	case 0x25: mw_mask = (uint16_t)((mw_mask & 0xFF00) | v); break;
	default: break;
	}
}

uint8_t dma_snd_read(uint32_t a)
{
	uint64_t now = now_us();
	dma_update(now);
	uint32_t pos = dma_counter(now);
	switch (a & 0xFF) {
	case 0x01: return dma_ctrl;
	case 0x03: return (uint8_t)(dma_start_reg >> 16);
	case 0x05: return (uint8_t)(dma_start_reg >> 8);
	case 0x07: return (uint8_t)dma_start_reg;
	case 0x09: return (uint8_t)(pos >> 16);
	case 0x0B: return (uint8_t)(pos >> 8);
	case 0x0D: return (uint8_t)pos;
	case 0x0F: return (uint8_t)(dma_end_reg >> 16);
	case 0x11: return (uint8_t)(dma_end_reg >> 8);
	case 0x13: return (uint8_t)dma_end_reg;
	case 0x21: return dma_mode;
	/* The Microwire sends at once here: the mask reads back as written,
	 * which is what programs wait for. */
	case 0x22: return (uint8_t)(mw_data >> 8);
	case 0x23: return (uint8_t)mw_data;
	case 0x24: return (uint8_t)(mw_mask >> 8);
	case 0x25: return (uint8_t)mw_mask;
	default: return 0;
	}
}

/* XBIOS 28: reg bit 7 set writes data, else reads. */
int psg_giaccess(int data, int r)
{
	psg_select(r & 0x0F);
	if (r & 0x80)
		psg_write(data);
	return psg_read();
}
