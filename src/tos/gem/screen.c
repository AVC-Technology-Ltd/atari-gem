/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The ST's screen as a window, for programs started from the desktop
 * (gemrun -w). Programs that print through TOS (Cconws, Bconout) or draw
 * straight into screen memory have no terminal there: their screen is
 * shown in a window instead, in any of the ST's three resolutions (low
 * 320x200 in 16 colours, medium 640x200 in 4, high 640x400 mono) with the
 * palette they set, always 640x400 on the desktop. Keys typed into it reach
 * Bconin and friends, and the mouse reaches the IKBD mouse vector. The
 * console is VT52, drawn into screen memory as TOS does, so text and
 * graphics mix as they would on an ST.
 *
 * Also here: keeping the windows alive while a program computes, and the
 * alerts gemrun shows when a program crashes or stops responding.
 */
#define _GNU_SOURCE
#include "gem.h"
#include "../machine.h"
#include "../tos.h"

#include <stdio.h>
#include <string.h>

#define SCR_W     640
#define SCR_H     400
#define SCR_BYTES 32000
#define ROWS      25

static struct gwindow *scr_win;
static bool scr_failed;
static uint8_t font16[256][16], font8[256][8];
static bool font_ready;

/* VT52 state */
static int cx, cy, saved_x, saved_y;
static bool reverse, wrap = true, cursor_on = true, console_used;
static int fg = 1, bg = 0;
static int esc;          /* 0, 27, or the command waiting for its bytes */
static int esc_row;
static bool cursor_moved;

/* Geometry of the current resolution */
static int planes(void) { return M.rez == 0 ? 4 : M.rez == 1 ? 2 : 1; }
static int bpl(void) { return M.rez == 2 ? 80 : 160; }     /* bytes a line */
static int cell_h(void) { return M.rez == 2 ? 16 : 8; }
static int cols(void) { return M.rez == 0 ? 40 : 80; }

/* ---- font: the GEM system font, as 8x16 and 8x8 bitmaps ---- */

static void font_make(int h, uint8_t *out)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, 8, h);
	for (int c = 0x20; c < 256; c++) {
		if (c == 0x7F)
			continue;
		cairo_t *cr = cairo_create(s);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		uint8_t ch = (uint8_t)c;
		text_draw(cr, 0, 0, &ch, 1, h, 0, 0, 0);
		cairo_destroy(cr);
		cairo_surface_flush(s);
		const uint8_t *d = cairo_image_surface_get_data(s);
		int stride = cairo_image_surface_get_stride(s);
		for (int y = 0; y < h; y++) {
			uint8_t bits = 0;
			for (int x = 0; x < 8; x++)
				if (d[y * stride + x] >= 0x70)
					bits |= (uint8_t)(0x80 >> x);
			out[c * h + y] = bits;
		}
	}
	cairo_surface_destroy(s);
}

static void font_init(void)
{
	if (font_ready)
		return;
	font_ready = true;
	font_make(16, &font16[0][0]);
	/* 8x8 for low and medium resolution: the 8x16 one, two lines into
	 * one, which keeps the letters full width */
	for (int c = 0; c < 256; c++)
		for (int y = 0; y < 8; y++)
			font8[c][y] = font16[c][2 * y] | font16[c][2 * y + 1];
}

/* ---- the window ---- */

static bool any_window_shown(void)
{
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (gem_windows[i].used && gem_windows[i].surface)
			return true;
	return false;
}

static bool program_has_gem_windows(void)
{
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (gem_windows[i].used && !gem_windows[i].console)
			return true;
	return false;
}

struct gwindow *screen_window(void)
{
	return scr_win;
}

static bool is_screen_grabber(const struct gwindow *w)
{
	return w->used && !w->dialog && !w->console && (w->kind & 0x0FFF) == 0 &&
		w->cur.w >= screen_w * 3 / 4 && w->cur.h >= (screen_h - MENU_H) * 3 / 4;
}

bool screen_absorbs(const struct gwindow *w)
{
	return scr_win && is_screen_grabber(w);
}

static bool screen_open(void)
{
	if (scr_win)
		return true;
	if (scr_failed)
		return false;
	if (!wl_connect()) {
		scr_failed = true;
		return false;
	}
	for (int i = 0; i < MAX_WINDOWS; i++) {
		struct gwindow *w = &gem_windows[i];
		if (w->used)
			continue;
		memset(w, 0, sizeof(*w));
		w->used = true;
		w->open = true;
		w->dialog = true;      /* fixed size, not one of the program's */
		w->console = true;
		w->cur = (struct grect){(screen_w - SCR_W) / 2,
			MENU_H + (screen_h - MENU_H - SCR_H) / 2, SCR_W, SCR_H};
		w->work = w->cur;
		snprintf(w->name, sizeof(w->name), "%s", gemrun_program_name());
		char *dot = strrchr(w->name, '.');
		if (dot && dot != w->name)
			*dot = 0;
		w->backing = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, SCR_W, SCR_H);
		scr_win = w;
		M.screen_dirty = true;
		wl_window_map(w);
		/* a program that opened a blank window over the whole screen
		 * to keep GEM off it, then drew on the screen: show the screen */
		for (int j = 0; j < MAX_WINDOWS; j++)
			if (is_screen_grabber(&gem_windows[j]) && gem_windows[j].surface)
				wl_window_unmap(&gem_windows[j]);
		return true;
	}
	scr_failed = true;
	return false;
}

/* One gun of an ST colour: 3 bits, with the STE's extra low bit on top.
 * Without that bit it is a plain ST colour, so 7 is full brightness. */
static uint32_t gun(uint16_t nibble)
{
	uint32_t v = nibble & 7, ste = (nibble >> 3) & 1;
	return ste ? (v * 2 + 1) * 255 / 15 : v * 255 / 7;
}

/* ST colour $0RGB to ARGB */
static uint32_t st_rgb(uint16_t c)
{
	return 0xFF000000u | gun(c >> 8) << 16 | gun(c >> 4) << 8 | gun(c);
}

static void screen_render(void)
{
	if (!scr_win || (!M.screen_dirty && !cursor_moved))
		return;
	M.screen_dirty = false;
	cursor_moved = false;
	const uint8_t *fb = mem_ptr(M.phys, SCR_BYTES);
	if (!fb)
		return;
	cairo_surface_t *s = scr_win->backing;
	cairo_surface_flush(s);
	uint32_t *px = (uint32_t *)cairo_image_surface_get_data(s);
	int stride = cairo_image_surface_get_stride(s) / 4;
	uint32_t pal[16];
	for (int i = 0; i < 16; i++)
		pal[i] = st_rgb(M.palette[i]);
	if (M.rez == 2) {
		/* mono: colour 0's low bit says which way round black and white are */
		uint32_t ink = 0xFF000000u, paper = 0xFFFFFFFFu;
		if (!(M.palette[0] & 1)) {
			ink = 0xFFFFFFFFu;
			paper = 0xFF000000u;
		}
		for (int y = 0; y < SCR_H; y++) {
			uint32_t *row = px + y * stride;
			const uint8_t *src = fb + y * 80;
			for (int xb = 0; xb < 80; xb++)
				for (int i = 0; i < 8; i++)
					row[xb * 8 + i] = (src[xb] & (0x80 >> i)) ? ink : paper;
		}
	} else {
		/* interleaved planes: 16 pixels are 4 (low) or 2 (medium) words */
		int np = planes(), groups = M.rez == 0 ? 20 : 40, xs = M.rez == 0 ? 2 : 1;
		for (int y = 0; y < 200; y++) {
			uint32_t *r0 = px + 2 * y * stride, *r1 = r0 + stride;
			const uint8_t *src = fb + y * 160;
			for (int g = 0; g < groups; g++) {
				uint16_t w[4] = {0};
				for (int p = 0; p < np; p++)
					w[p] = (uint16_t)(src[g * np * 2 + p * 2] << 8 |
						src[g * np * 2 + p * 2 + 1]);
				for (int i = 0; i < 16; i++) {
					int idx = 0;
					for (int p = 0; p < np; p++)
						idx |= ((w[p] >> (15 - i)) & 1) << p;
					uint32_t c = pal[idx];
					int x = (g * 16 + i) * xs;
					for (int k = 0; k < xs; k++)
						r0[x + k] = r1[x + k] = c;
				}
			}
		}
	}
	/* the text cursor, once the console is in use and while it is on */
	if (console_used && cursor_on && esc == 0 &&
			fb == mem_ptr(mem_r32(0x44E), SCR_BYTES)) {
		int cw = SCR_W / cols(), ccx = cx < cols() ? cx : cols() - 1;
		for (int y = cy * 16; y < cy * 16 + 16 && y < SCR_H; y++)
			for (int x = ccx * cw; x < ccx * cw + cw; x++)
				px[y * stride + x] ^= 0x00FFFFFFu;
	}
	cairo_surface_mark_dirty(s);
	scr_win->dirty = true;
}

/* ---- VT52 into screen memory ---- */

static uint8_t *logbase(void)
{
	uint8_t *p = mem_ptr(mem_r32(0x44E), SCR_BYTES);
	return p ? p : mem_ptr(M.screen, SCR_BYTES);
}

/* Draw one character cell: `bits` (one byte a line) in colour f on b. */
static void put_cell(int row, int col, const uint8_t *bits, int f, int b)
{
	uint8_t *fb = logbase();
	if (!fb || col < 0 || col >= cols() || row < 0 || row >= ROWS)
		return;
	int np = planes(), h = cell_h();
	int off = M.rez == 2 ? col : (col / 2) * np * 2 + (col & 1);
	for (int y = 0; y < h; y++) {
		uint8_t g = bits ? bits[y] : 0;
		uint8_t *d = fb + (row * h + y) * bpl() + off;
		for (int p = 0; p < np; p++)
			d[p * 2] = (uint8_t)(((f >> p) & 1 ? g : 0) | ((b >> p) & 1 ? (uint8_t)~g : 0));
	}
}

static int ink(void) { return reverse ? bg : fg; }
static int paper(void) { return reverse ? fg : bg; }

static void fill_cells(int row, int from, int to)
{
	for (int c = from; c < to && c < cols(); c++)
		put_cell(row, c, NULL, ink(), paper());
}

static void fill_rows(int from, int to)
{
	for (int r = from; r < to; r++)
		fill_cells(r, 0, cols());
}

static void scroll_up(int top)       /* rows top..24 move up one */
{
	uint8_t *fb = logbase();
	if (!fb)
		return;
	size_t line = (size_t)cell_h() * (size_t)bpl();
	memmove(fb + (size_t)top * line, fb + (size_t)(top + 1) * line,
		(size_t)(ROWS - 1 - top) * line);
	fill_rows(ROWS - 1, ROWS);
}

static void scroll_down(int top)     /* rows top..23 move down one */
{
	uint8_t *fb = logbase();
	if (!fb)
		return;
	size_t line = (size_t)cell_h() * (size_t)bpl();
	memmove(fb + (size_t)(top + 1) * line, fb + (size_t)top * line,
		(size_t)(ROWS - 1 - top) * line);
	fill_rows(top, top + 1);
}

static void line_feed(void)
{
	if (cy < ROWS - 1)
		cy++;
	else
		scroll_up(0);
}

static void glyph(uint8_t c)
{
	put_cell(cy, cx, M.rez == 2 ? font16[c] : font8[c], ink(), paper());
}

/* A new resolution starts the console afresh, as TOS does. */
static void console_reset(void)
{
	cx = cy = 0;
	reverse = false;
	fg = (1 << planes()) - 1;
	bg = 0;
	esc = 0;
}

static void vt52(uint8_t c)
{
	esc = 0;
	switch (c) {
	case 'A': if (cy > 0) cy--; break;
	case 'B': if (cy < ROWS - 1) cy++; break;
	case 'C': if (cx < cols() - 1) cx++; break;
	case 'D': if (cx > 0) cx--; break;
	case 'E': fill_rows(0, ROWS); cx = cy = 0; break;
	case 'H': cx = cy = 0; break;
	case 'I': if (cy > 0) cy--; else scroll_down(0); break;
	case 'J':
		fill_cells(cy, cx, cols());
		fill_rows(cy + 1, ROWS);
		break;
	case 'K': fill_cells(cy, cx, cols()); break;
	case 'L': scroll_down(cy); cx = 0; break;
	case 'M': scroll_up(cy); cx = 0; break;
	case 'd':
		fill_rows(0, cy);
		fill_cells(cy, 0, cx + 1);
		break;
	case 'e': cursor_on = true; break;
	case 'f': cursor_on = false; break;
	case 'j': saved_x = cx; saved_y = cy; break;
	case 'k': cx = saved_x; cy = saved_y; break;
	case 'l': fill_cells(cy, 0, cols()); cx = 0; break;
	case 'o': fill_cells(cy, 0, cx + 1); break;
	case 'p': reverse = true; break;
	case 'q': reverse = false; break;
	case 'v': wrap = true; break;
	case 'w': wrap = false; break;
	case 'Y': case 'b': case 'c': esc = c; break;
	default: break;
	}
}

bool screen_putc(uint8_t c)
{
	if (!screen_open())
		return false;
	font_init();
	if (M.rez_changed) {
		M.rez_changed = false;
		console_reset();
	}
	console_used = true;
	M.screen_dirty = true;
	cursor_moved = true;
	if (esc == 27) {
		vt52(c);
		return true;
	}
	if (esc == 'Y') {
		esc_row = c - 32;
		esc = 'y';
		return true;
	}
	if (esc == 'y') {
		esc = 0;
		if (esc_row >= 0 && esc_row < ROWS)
			cy = esc_row;
		if (c - 32 >= 0 && c - 32 < cols())
			cx = c - 32;
		return true;
	}
	if (esc == 'b' || esc == 'c') {
		int mask = (1 << planes()) - 1;
		if (esc == 'b')
			fg = c & mask;
		else
			bg = c & mask;
		esc = 0;
		return true;
	}
	switch (c) {
	case 27: esc = 27; return true;
	case '\r': cx = 0; return true;
	case '\n': case 11: case 12: line_feed(); return true;
	case '\b': if (cx > 0) cx--; return true;
	case '\t': cx = (cx + 8) & ~7; if (cx >= cols()) cx = cols() - 1; return true;
	case 7: return true;
	default: break;
	}
	if (c < 0x20)
		return true;
	if (cx >= cols()) {
		/* only reached with wrap on: the last glyph left us past the edge */
		cx = 0;
		line_feed();
	}
	glyph(c);
	if (cx < cols() - 1)
		cx++;
	else if (wrap)
		cx = cols();   /* wrap before the next glyph, as TOS does */
	return true;
}

/* XBIOS Setscreen with a resolution */
void screen_set_rez(int rez)
{
	if (rez < 0 || rez > 2 || rez == M.rez)
		return;
	M.rez = rez;
	linea_screen();
	M.rez_changed = true;
	M.screen_dirty = true;
}

/* ---- keys typed into the window ---- */

bool screen_key(uint32_t *key, int timeout_ms)
{
	/* A program waiting for a key with nothing on screen still gets a
	 * window, so there is somewhere to type (or to close it from). */
	if (!any_window_shown() && !screen_open())
		return false;
	if (!wl_connected())
		return false;
	uint64_t end = machine_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 0);
	for (;;) {
		screen_render();
		struct gem_ev e;
		while (gem_peek(GEV_BUTTON, NULL, true))
			;      /* clicks mean nothing here; keep the queue for keys */
		if (gem_peek(GEV_KEY, &e, true)) {
			*key = (uint32_t)(e.key >> 8) << 16 | (e.key & 0xFF);
			return true;
		}
		if (!M.running)
			return false;
		int wait = 50;
		if (timeout_ms >= 0) {
			uint64_t now = machine_now_ms();
			if (now >= end) {
				if (timeout_ms == 0) {
					wl_wait(0);
					if (gem_peek(GEV_KEY, &e, true)) {
						*key = (uint32_t)(e.key >> 8) << 16 | (e.key & 0xFF);
						return true;
					}
				}
				return false;
			}
			if ((int)(end - now) < wait)
				wait = (int)(end - now);
		}
		wl_wait(wait);
	}
}

int screen_shift_state(void)
{
	return wl_connected() ? kbd_state : 0;
}

void screen_window_closed(void)
{
	machine_exit(0);
}

/* ---- between slices of 68000 time ---- */

bool wl_present(void)
{
	return wl_connected();
}

bool screen_hides_cursor(void)
{
	uint32_t vec = mem_r32(0x0E80);
	return scr_win && ((vec != RTS_ADDR && vec != 0) || machine_ikbd_wanted());
}

/* The pointer over the screen window, as IKBD mouse packets: relative
 * moves in ST pixels, and the buttons. */
static void mouse_poll(void)
{
	static bool have_last, hid;
	static double last_x, last_y;
	static int last_btn = -1;
	bool hide = screen_hides_cursor();
	if (hide != hid) {
		hid = hide;
		wl_cursor_update();
	}
	double x, y;
	if (!hide || !wl_pointer_in(scr_win, &x, &y)) {
		have_last = false;
		return;
	}
	double sx = M.rez == 0 ? x / 2 : x, sy = M.rez == 2 ? y : y / 2;
	if (!have_last) {
		last_x = sx;
		last_y = sy;
		have_last = true;
	}
	int dx = (int)(sx - last_x), dy = (int)(sy - last_y);
	int btn = (mouse_buttons & 1 ? 2 : 0) | (mouse_buttons & 2 ? 1 : 0);
	if (!dx && !dy && btn == last_btn)
		return;
	if (dx < -127) dx = -127;
	if (dx > 127) dx = 127;
	if (dy < -127) dy = -127;
	if (dy > 127) dy = 127;
	if (machine_mouse_packet((uint8_t)(0xF8 | btn), dx, dy)) {
		last_x += dx;
		last_y += dy;
		last_btn = btn;
	}
}

void gem_idle(void)
{
	/* a program started from the desktop that draws straight to the
	 * screen gets its screen shown (GEM programs have windows instead) */
	if (screen_window_mode && M.screen_dirty && !scr_win && !scr_failed &&
			!aes_app_inited())
		screen_open();
	if (M.rez_changed && console_used) {
		M.rez_changed = false;
		console_reset();
	}
	if (scr_win) {
		mouse_poll();
		/* clicks are for the mouse vector here, not an AES queue that
		 * nobody reads (which would fill up and lose keys) */
		if (!program_has_gem_windows())
			while (gem_peek(GEV_BUTTON, NULL, true))
				;
	}
	screen_render();
	if (wl_connected())
		wl_wait(0);
	gem_quit_check();
}

bool gem_quit_alert(void)
{
	char name[64];
	snprintf(name, sizeof(name), "%s", gemrun_program_name());
	char *dot = strrchr(name, '.');
	if (dot && dot != name)
		*dot = 0;
	char spec[300];
	snprintf(spec, sizeof(spec), "[2][%.40s kept its window|open when asked to "
		"close it.|Quit %.40s?][Quit|Cancel]", name, name);
	gem_queue_stash();
	int r = form_alert(2, spec);
	gem_queue_unstash();
	return r == 1;
}

bool gem_stuck_alert(const char *name, unsigned secs)
{
	if (!wl_connected())
		return false;
	char spec[300];
	snprintf(spec, sizeof(spec), "[3][%.40s is not responding.|It has made no "
		"TOS calls for %u|seconds. Wait for it, or quit it?][Wait|Quit]",
		name, secs);
	gem_queue_stash();
	int r = form_alert(1, spec);
	gem_queue_unstash();
	return r == 1;
}

void gem_crash_alert(const char *name, int bombs, const char *what, uint32_t pc)
{
	if (!wl_connected() || !M.running)
		return;
	char spec[300];
	if (M.needs)
		snprintf(spec, sizeof(spec), "[3][%.40s has crashed:|%s at $%06X.|"
			"It seems to need %s,|which gemrun does not emulate.][OK]",
			name, what, pc, M.needs);
	else
		snprintf(spec, sizeof(spec), "[3][%.40s has crashed:|%s at $%06X.][OK]",
			name, what, pc);
	alert_bombs = bombs;    /* drawn as bombs, as the ST showed them */
	gem_queue_stash();
	form_alert(1, spec);
	gem_queue_unstash();
}
