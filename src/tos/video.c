/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The ST and STE shifter: video base, the video address counter, sync,
 * palette and resolution, the STE's line offset and pixel scroll, and the
 * beam that times them.
 *
 * The 68000 here runs much faster than an 8 MHz one, so the beam is timed
 * by its cycles rather than the host's clock: a frame starts at each VBL,
 * and a display line is 512 cycles (50 Hz), 508 (60 Hz) or 224 (mono).
 * While a TOS call waits, the beam moves on with the host's clock. Timer B
 * counts the display lines, and colours, resolution and scroll changed
 * from an interrupt (or with interrupts off) part way down the screen are
 * kept for the lines below, so raster bars and split screens show.
 */
#include "machine.h"
#include "tos.h"

#include "m68k.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOG_MAX 4096
#define MAX_LINES 400

struct timing {
	int cpl;        /* cycles a line */
	int lines;      /* lines a frame */
	int top;        /* the first display line */
	int de_start;   /* where in a line the display starts and ends */
	int de_end;
	int nlines;     /* display lines */
};

static const struct timing t50 = {512, 313, 63, 56, 376, 200};
static const struct timing t60 = {508, 263, 34, 52, 372, 200};
static const struct timing t71 = {224, 501, 34, 4, 164, 400};

/* The shifter's registers that change how a line is shown. */
struct vregs {
	uint16_t pal[16];
	uint8_t rez, offset, scroll, sync;
	bool prefetch;            /* the scroll was set at $FF8265: one more
	                           * 16 pixels fetched each line */
	uint32_t base;
};

enum { EV_PAL, EV_REZ, EV_OFFSET, EV_SCROLL, EV_COUNTER };
struct ev {
	uint16_t line;            /* the first display line it shows on */
	uint8_t kind, idx;
	uint16_t val;
};

static struct vregs start, done_start;     /* at the start of this frame
                                           * and of the last whole one */
static struct ev ev_log[LOG_MAX], done_log[LOG_MAX];
static int nlog, ndone;
static bool done_raster, rez_raster;
static uint8_t hw_rez, offset, scroll, sync_reg = 2;
static bool prefetch;
static uint64_t frame_cycles;   /* machine_cycles() when this frame began */
static uint64_t frame_us;       /* and the host's clock */
static uint64_t next_frame_us;
static uint32_t frames;
static int tb_line;             /* next display line Timer B has to count */

static const struct timing *timing(void)
{
	if (start.rez == 2)
		return &t71;
	return start.sync & 2 ? &t50 : &t60;
}

uint32_t video_frame_us(void)
{
	const struct timing *t = timing();
	return (uint32_t)(t->cpl * t->lines / 8);
}

static uint64_t beam(void)
{
	return machine_cycles() - frame_cycles;
}

static void regs_now(struct vregs *r)
{
	memcpy(r->pal, M.palette, sizeof(r->pal));
	r->rez = hw_rez;
	r->offset = offset;
	r->scroll = scroll;
	r->prefetch = prefetch;
	r->sync = sync_reg;
	r->base = M.phys;
}

void video_reset(void)
{
	hw_rez = (uint8_t)M.rez;
	offset = scroll = 0;
	prefetch = false;
	sync_reg = 2;
	nlog = ndone = 0;
	done_raster = rez_raster = false;
	regs_now(&start);
	done_start = start;
	frame_cycles = machine_cycles();
	frame_us = next_frame_us = 0;
	tb_line = 0;
}

static int line_bytes(const struct vregs *r)
{
	int b = r->rez == 2 ? 80 : 160;
	if (r->scroll && r->prefetch)
		b += r->rez == 0 ? 8 : r->rez == 1 ? 4 : 2;
	return b + 2 * (int8_t)r->offset;
}

static void apply(struct vregs *r, uint32_t *addr, const struct ev *e)
{
	switch (e->kind) {
	case EV_PAL: r->pal[e->idx & 15] = e->val; break;
	case EV_REZ: r->rez = (uint8_t)e->val; break;
	case EV_OFFSET: r->offset = (uint8_t)e->val; break;
	case EV_SCROLL:
		r->scroll = e->val & 15;
		r->prefetch = e->idx;
		break;
	case EV_COUNTER: {
		int sh = 16 - 8 * e->idx;
		*addr = (*addr & ~(0xFFu << sh)) | (uint32_t)(e->val & 0xFF) << sh;
		break;
	}
	}
}

/* Each display line's registers, from those at the start of the frame and
 * what changed below. */
struct vline {
	uint16_t pal[16];
	uint8_t rez, scroll;
	uint32_t addr;
};

static int build(const struct vregs *s, const struct ev *log, int n,
		struct vline *out)
{
	struct vregs r = *s;
	uint32_t addr = s->base;
	int nlines = s->rez == 2 ? 400 : 200, e = 0;
	for (int l = 0; l < nlines; l++) {
		while (e < n && log[e].line <= l)
			apply(&r, &addr, &log[e++]);
		memcpy(out[l].pal, r.pal, sizeof(r.pal));
		out[l].rez = r.rez;
		out[l].scroll = r.scroll;
		out[l].addr = addr;
		addr += (uint32_t)line_bytes(&r);
	}
	return nlines;
}

/* A register changed. From an interrupt or with interrupts off, part way
 * down the screen, it shows from the next line; otherwise it is for the
 * whole frame. Returns whether it was part way down. */
static bool note(int kind, int idx, uint16_t val)
{
	const struct timing *t = timing();
	uint64_t p = beam(), t0 = (uint64_t)t->top * (uint64_t)t->cpl + (uint64_t)t->de_start;
	int ipl = (int)((m68k_get_reg(NULL, M68K_REG_SR) >> 8) & 7);
	uint64_t line = p < t0 ? 0 : (p - t0) / (uint64_t)t->cpl + 1;
	if (ipl >= 4 && line >= (uint64_t)t->nlines)
		return true;              /* below the screen: for the next frame */
	struct ev e = {(uint16_t)line, (uint8_t)kind, (uint8_t)idx, val};
	if (ipl < 4 || line == 0) {
		if (kind != EV_COUNTER) {
			uint32_t a = 0;
			apply(&start, &a, &e);
			return false;
		}
		e.line = 0;
	}
	if (nlog < LOG_MAX)
		ev_log[nlog++] = e;
	return true;
}

/* The video address counter: where the shifter is reading now. */
static uint32_t counter(void)
{
	const struct timing *t = timing();
	uint64_t p = beam(), t0 = (uint64_t)t->top * (uint64_t)t->cpl + (uint64_t)t->de_start;
	if (p < t0)
		return start.base;
	uint64_t rel = p - t0;
	int l = (int)(rel / (uint64_t)t->cpl), in = (int)(rel % (uint64_t)t->cpl);
	/* only the address matters: replay what changes it */
	struct vregs r = start;
	uint32_t addr = start.base;
	int e = 0, n = l < t->nlines ? l : t->nlines;
	for (int i = 0; i < n; i++) {
		while (e < nlog && ev_log[e].line <= i)
			apply(&r, &addr, &ev_log[e++]);
		addr += (uint32_t)line_bytes(&r);
	}
	if (l >= t->nlines)
		return addr;
	while (e < nlog && ev_log[e].line <= l)
		apply(&r, &addr, &ev_log[e++]);
	int len = t->de_end - t->de_start;
	if (in >= len)
		return addr + (uint32_t)line_bytes(&r);
	int fetch = line_bytes(&r) - 2 * (int8_t)r.offset;
	return addr + ((uint32_t)(in * fetch / len) & ~1u);
}

uint8_t video_read(uint32_t a)
{
	switch (a) {
	case 0xFF8201: return (uint8_t)(M.phys >> 16);
	case 0xFF8203: return (uint8_t)(M.phys >> 8);
	case 0xFF820D: return (uint8_t)M.phys;
	case 0xFF8205: case 0xFF8207: case 0xFF8209: {
		uint32_t v = counter();
		return (uint8_t)(v >> (16 - 8 * ((a - 0xFF8205) / 2)));
	}
	case 0xFF820A: return sync_reg & 3;
	case 0xFF820F: return offset;
	case 0xFF8260: return hw_rez;
	case 0xFF8264: return 0;
	case 0xFF8265: return scroll;
	default:
		if (a >= 0xFF8240 && a < 0xFF8260) {
			uint16_t c = M.palette[(a - 0xFF8240) / 2];
			return (uint8_t)(a & 1 ? c : c >> 8);
		}
		return 0;
	}
}

void video_write(uint32_t a, uint8_t v)
{
	if (a >= 0xFF8240 && a < 0xFF8260) {
		int i = (int)(a - 0xFF8240) / 2;
		uint16_t *c = &M.palette[i];
		*c = (uint16_t)((a & 1 ? (*c & 0xFF00) | v : (*c & 0xFF) | v << 8) & 0xFFF);
		note(EV_PAL, i, *c);
		M.screen_dirty = true;
		return;
	}
	switch (a) {
	case 0xFF8201: case 0xFF8203: {
		/* video base: the next frame is shown from there. On the STE
		 * this clears the low byte. */
		int sh = a == 0xFF8201 ? 16 : 8;
		M.phys = ((M.phys & ~(0xFFu << sh)) | (uint32_t)v << sh) & 0xFFFF00u;
		M.screen_dirty = true;
		return;
	}
	case 0xFF820D:
		M.phys = (M.phys & 0xFFFF00u) | (v & 0xFEu);
		M.screen_dirty = true;
		return;
	case 0xFF8205: case 0xFF8207: case 0xFF8209:
		/* the STE lets the counter be written: lines below come from there */
		note(EV_COUNTER, (int)(a - 0xFF8205) / 2, a == 0xFF8209 ? v & 0xFE : v);
		M.screen_dirty = true;
		return;
	case 0xFF820A:
		sync_reg = v & 3;
		return;
	case 0xFF820F:
		offset = v;
		note(EV_OFFSET, 0, v);
		M.screen_dirty = true;
		return;
	case 0xFF8264: case 0xFF8265:
		/* pixel scroll; set at $FF8265 the STE fetches 16 more pixels
		 * a line for it, at $FF8264 it does not */
		scroll = v & 15;
		prefetch = a == 0xFF8265;
		note(EV_SCROLL, prefetch, scroll);
		M.screen_dirty = true;
		return;
	case 0xFF8260: {
		int rez = v & 3;
		if (rez == 3)
			return;
		hw_rez = (uint8_t)rez;
		if (note(EV_REZ, 0, (uint16_t)rez)) {
			rez_raster = true;
			M.screen_dirty = true;
			return;
		}
		if (rez != M.rez) {
			M.rez = rez;
			linea_screen();
			M.rez_changed = true;
			M.screen_dirty = true;
		}
		return;
	}
	default:
		return;
	}
}

/* ---- the beam ---- */

static uint64_t edge(int l)
{
	const struct timing *t = timing();
	return (uint64_t)(t->top + l) * (uint64_t)t->cpl + (uint64_t)t->de_end;
}

/* Count the display lines the beam has passed for Timer B. */
void video_advance(void)
{
	const struct timing *t = timing();
	uint64_t p = beam();
	while (tb_line < t->nlines && edge(tb_line) <= p) {
		mfp_timer_b_line();
		tb_line++;
	}
}

/* How many cycles the 68000 may run before Timer B next counts a line. */
int video_slice(int want)
{
	if (!mfp_timer_b_counting() || tb_line >= timing()->nlines)
		return want;
	uint64_t p = beam(), e = edge(tb_line);
	if (e <= p)
		return 1;
	return e - p < (uint64_t)want ? (int)(e - p) : want;
}

/* While a TOS call waits, the beam moves on with the host's clock up to
 * `us`, stopping at each line Timer B counts. True if it stopped at one. */
bool video_wait_step(uint64_t us)
{
	if (us <= frame_us)
		return false;
	uint64_t target = (us - frame_us) * 8, p = beam();
	if (p >= target)
		return false;
	uint64_t to = target;
	bool stop = false;
	if (mfp_timer_b_counting() && tb_line < timing()->nlines && edge(tb_line) <= target) {
		to = edge(tb_line) > p ? edge(tb_line) : p;
		stop = true;
	}
	machine_add_cycles(to - p);
	video_advance();
	return stop;
}

static bool same_frame(void)
{
	return ndone == nlog && !memcmp(&done_start, &start, sizeof(start)) &&
		!memcmp(done_log, ev_log, (size_t)nlog * sizeof(ev_log[0]));
}

/* The VBL: true when a new frame begins, at the shifter's rate. */
bool video_vbl_due(uint64_t us)
{
	if (us < next_frame_us)
		return false;
	/* A host that fell behind gets the display finished first (for up
	 * to a frame), or the lines below would keep the colours above. */
	const struct timing *t = timing();
	if (!M.in_os && us < next_frame_us + video_frame_us() &&
			beam() < (uint64_t)(t->top + t->nlines) * (uint64_t)t->cpl)
		return false;
	bool raster = nlog > 0;
	if (raster || done_raster) {
		if (!same_frame() || raster != done_raster)
			M.screen_dirty = true;
	}
	done_start = start;
	memcpy(done_log, ev_log, (size_t)nlog * sizeof(ev_log[0]));
	ndone = nlog;
	done_raster = raster;
	/* a resolution set by TOS rather than the register goes for the
	 * shifter too, unless the program is splitting the screen */
	if (!rez_raster)
		hw_rez = (uint8_t)M.rez;
	rez_raster = false;
	nlog = 0;
	regs_now(&start);
	frame_cycles = machine_cycles();
	frame_us = us;
	tb_line = 0;
	frames++;
	uint32_t period = video_frame_us();
	next_frame_us = us - next_frame_us > 100000 ? us + period : next_frame_us + period;
	return true;
}

uint32_t video_frames(void)
{
	return frames;
}

/* ---- drawing ---- */

/* One gun: 3 bits on the ST. The STE adds a fourth, its lowest, at bit 3;
 * once a palette uses it, colours are in sixteenths. */
static uint32_t gun(unsigned n, bool ste)
{
	unsigned v = n & 7;
	return ste ? ((v << 1) | ((n >> 3) & 1)) * 17 : v * 255 / 7;
}

static void palette_rgb(const uint16_t *pal, uint32_t *out)
{
	bool ste = false;
	for (int i = 0; i < 16; i++)
		if (pal[i] & 0x888)
			ste = true;
	for (int i = 0; i < 16; i++) {
		uint16_t c = pal[i];
		out[i] = 0xFF000000u | gun(c >> 8, ste) << 16 | gun(c >> 4, ste) << 8 |
			gun(c, ste);
	}
}

static uint8_t rd(uint32_t a)
{
	return a < M.ram_size ? M.ram[a] : 0;
}

/* Draw the screen as the last frame showed it (or as the registers say
 * now, if no line differed from the next) into 640x400 ARGB pixels. */
void video_render(uint32_t *px, int stride)
{
	static struct vline lines[MAX_LINES];
	int n;
	if (done_raster) {
		n = build(&done_start, done_log, ndone, lines);
	} else {
		struct vregs r;
		regs_now(&r);
		n = build(&r, NULL, 0, lines);
	}
	uint32_t pal[16];
	const uint16_t *last = NULL;
	for (int y = 0; y < n; y++) {
		const struct vline *l = &lines[y];
		if (!last || memcmp(last, l->pal, sizeof(l->pal))) {
			palette_rgb(l->pal, pal);
			last = l->pal;
		}
		uint32_t a = l->addr & 0xFFFFFE;
		if (n == 400) {
			/* mono: colour 0's low bit says which way round black and white are */
			uint32_t ink = 0xFF000000u, paper = 0xFFFFFFFFu;
			if (!(l->pal[0] & 1)) {
				ink = 0xFFFFFFFFu;
				paper = 0xFF000000u;
			}
			uint32_t *row = px + y * stride;
			for (int x = 0; x < 640; x++) {
				int sx = x + l->scroll;
				row[x] = rd(a + (uint32_t)(sx >> 3)) & (0x80 >> (sx & 7)) ? ink : paper;
			}
			continue;
		}
		/* interleaved planes: 16 pixels are 4 (low) or 2 (medium) words */
		int np = l->rez == 0 ? 4 : l->rez == 1 ? 2 : 1;
		int w = l->rez == 0 ? 320 : 640, xs = 640 / w;
		uint32_t *r0 = px + 2 * y * stride, *r1 = r0 + stride;
		for (int x = 0; x < w; x++) {
			int sx = x + l->scroll, g = sx >> 4, bit = 15 - (sx & 15), idx = 0;
			uint32_t ga = a + (uint32_t)(g * np * 2);
			for (int p = 0; p < np; p++) {
				uint16_t word = (uint16_t)(rd(ga + 2u * (uint32_t)p) << 8 |
					rd(ga + 2u * (uint32_t)p + 1));
				idx |= ((word >> bit) & 1) << p;
			}
			uint32_t c = np == 1 ? (idx ? 0xFF000000u : 0xFFFFFFFFu) : pal[idx];
			for (int k = 0; k < xs; k++)
				r0[x * xs + k] = r1[x * xs + k] = c;
		}
	}
}

/* GEMRUN_SCREEN_FILE: the screen as a 640x400 PPM, when the program ends. */
void video_dump(void)
{
	const char *path = getenv("GEMRUN_SCREEN_FILE");
	if (!path || !*path)
		return;
	static uint32_t px[640 * 400];
	video_render(px, 640);
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n640 400\n255\n");
	for (int i = 0; i < 640 * 400; i++) {
		uint8_t rgb[3] = {(uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i]};
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}
