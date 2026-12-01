/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * gemrun as a Wayland client: one toplevel per GEM window or dialog, with
 * the frame (title, close box, full box) drawn by GEM Desktop through
 * server-side decorations, and the program's menus handed to the desktop's
 * menu bar through gem-menu-unstable-v1.
 */
#define _GNU_SOURCE
#include "gem.h"
#include "../machine.h"
#include "../tos.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>

#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "gem-menu-unstable-v1-client-protocol.h"

struct gwindow gem_windows[MAX_WINDOWS];
int screen_w = 1024, screen_h = 768;
int mouse_x, mouse_y, mouse_buttons, kbd_state;

static struct wl_display *display;
static struct wl_registry *registry;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm_base;
static struct zxdg_decoration_manager_v1 *deco_mgr;
static struct wl_seat *seat;
static struct wl_pointer *pointer;
static struct wl_keyboard *keyboard;
static struct wl_output *output;
static struct gem_menu_manager_v1 *menu_mgr;
static struct gem_menu_bar_v1 *menu_bar;
static struct wl_cursor_theme *cursor_theme;
static struct wl_surface *cursor_surface;
static struct xkb_context *xkb;
static struct xkb_keymap *keymap;
static struct xkb_state *xkb_state;
static bool connected;

uint32_t now_ms32(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* ---- event queue ---- */

#define QLEN 128
static struct gem_ev queue[QLEN];
static int qhead, qlen;

void gem_post(const struct gem_ev *e)
{
	if (qlen == QLEN)
		return;
	queue[(qhead + qlen++) % QLEN] = *e;
}

void gem_post_msg(int type, int handle, int x, int y, int w, int h)
{
	/* Merge repeated redraws of the same window into one. */
	if (type == WM_REDRAW) {
		for (int i = 0; i < qlen; i++) {
			struct gem_ev *q = &queue[(qhead + i) % QLEN];
			if (q->type == GEV_MSG && q->msg[0] == WM_REDRAW && q->msg[3] == handle) {
				int x1 = q->msg[4] < x ? q->msg[4] : x;
				int y1 = q->msg[5] < y ? q->msg[5] : y;
				int x2 = q->msg[4] + q->msg[6] > x + w ? q->msg[4] + q->msg[6] : x + w;
				int y2 = q->msg[5] + q->msg[7] > y + h ? q->msg[5] + q->msg[7] : y + h;
				q->msg[4] = (int16_t)x1; q->msg[5] = (int16_t)y1;
				q->msg[6] = (int16_t)(x2 - x1); q->msg[7] = (int16_t)(y2 - y1);
				return;
			}
		}
	}
	struct gem_ev e = {.type = GEV_MSG};
	e.msg[0] = (int16_t)type;
	e.msg[1] = 0;
	e.msg[2] = 0;
	e.msg[3] = (int16_t)handle;
	e.msg[4] = (int16_t)x;
	e.msg[5] = (int16_t)y;
	e.msg[6] = (int16_t)w;
	e.msg[7] = (int16_t)h;
	gem_post(&e);
}

/* Set the program's pending input aside while gemrun asks something of
 * its own (the stuck and crash alerts), so that keys meant for the program
 * do not answer it, and give it back afterwards. */
static struct gem_ev stash[QLEN];
static int nstash;

void gem_queue_stash(void)
{
	nstash = 0;
	while (qlen) {
		stash[nstash++] = queue[qhead];
		qhead = (qhead + 1) % QLEN;
		qlen--;
	}
}

void gem_queue_unstash(void)
{
	qhead = qlen = 0;
	for (int i = 0; i < nstash; i++)
		queue[qlen++] = stash[i];
	nstash = 0;
}

bool gem_peek(enum gem_ev_type type, struct gem_ev *out, bool remove)
{
	for (int i = 0; i < qlen; i++) {
		int idx = (qhead + i) % QLEN;
		if (queue[idx].type != type)
			continue;
		if (out)
			*out = queue[idx];
		if (remove) {
			for (int j = i; j > 0; j--)
				queue[(qhead + j) % QLEN] = queue[(qhead + j - 1) % QLEN];
			qhead = (qhead + 1) % QLEN;
			qlen--;
		}
		return true;
	}
	return false;
}

/* ---- shared memory buffers ---- */

struct gem_buffer {
	struct wl_buffer *buffer;
	void *data;
	size_t size;
	int w, h;
	bool busy;
};

static void buffer_release(void *data, struct wl_buffer *b)
{
	(void)b;
	((struct gem_buffer *)data)->busy = false;
}

static const struct wl_buffer_listener buffer_listener = {buffer_release};

static void buffer_free(struct gem_buffer *b)
{
	if (!b)
		return;
	wl_buffer_destroy(b->buffer);
	munmap(b->data, b->size);
	free(b);
}

static struct gem_buffer *buffer_new(int w, int h)
{
	int stride = w * 4;
	size_t size = (size_t)stride * (size_t)h;
	int fd = memfd_create("gemrun", MFD_CLOEXEC);
	if (fd < 0)
		return NULL;
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return NULL;
	}
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
	struct gem_buffer *b = calloc(1, sizeof(*b));
	b->buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	b->data = data;
	b->size = size;
	b->w = w;
	b->h = h;
	wl_buffer_add_listener(b->buffer, &buffer_listener, b);
	return b;
}

static struct gem_buffer *window_buffer(struct gwindow *w, int width, int height)
{
	for (int i = 0; i < 2; i++) {
		struct gem_buffer *b = w->buffers[i];
		if (b && !b->busy && b->w == width && b->h == height)
			return b;
	}
	for (int i = 0; i < 2; i++) {
		struct gem_buffer *b = w->buffers[i];
		if (!b || !b->busy) {
			buffer_free(b);
			w->buffers[i] = buffer_new(width, height);
			return w->buffers[i];
		}
	}
	return NULL; /* both in use: draw on the next round */
}

/* ---- window layout ---- */

static int info_h(const struct gwindow *w)
{
	return !w->dialog && (w->kind & W_INFO) ? INFO_H : 0;
}

static int vbar_w(const struct gwindow *w)
{
	return !w->dialog && (w->kind & (W_VSLIDE | W_UPARROW | W_DNARROW)) ? SLIDER_W : 0;
}

static int hbar_h(const struct gwindow *w)
{
	return !w->dialog && (w->kind & (W_HSLIDE | W_LFARROW | W_RTARROW)) ? SLIDER_W : 0;
}

static void surface_size(const struct gwindow *w, int *sw, int *sh)
{
	if (w->dialog) {
		*sw = w->cur.w;
		*sh = w->cur.h;
		return;
	}
	*sw = w->work.w + vbar_w(w);
	*sh = info_h(w) + w->work.h + hbar_h(w);
	if (*sw < 32)
		*sw = 32;
	if (*sh < 16)
		*sh = 16;
}

/* Surface-local point to screen coordinates. */
static void to_screen(const struct gwindow *w, double sx, double sy, int *x, int *y)
{
	if (w->dialog) {
		*x = w->cur.x + (int)sx;
		*y = w->cur.y + (int)sy;
	} else {
		*x = w->work.x + (int)sx;
		*y = w->work.y + (int)sy - info_h(w);
	}
}

/* ---- scroll bars and info line ---- */

static void bar_geometry(int len, int size, int pos, int *t0, int *tlen)
{
	int track = len - 2 * SLIDER_W;
	if (track < 4) {
		*t0 = SLIDER_W;
		*tlen = 0;
		return;
	}
	int th = size < 0 ? SLIDER_W : track * size / 1000;
	if (th < SLIDER_W)
		th = SLIDER_W;
	if (th > track)
		th = track;
	int p = pos < 0 ? 0 : pos > 1000 ? 1000 : pos;
	*t0 = SLIDER_W + (track - th) * p / 1000;
	*tlen = th;
}

static void arrow(cairo_t *cr, double x, double y, int dir)
{
	/* dir: 0 up, 1 down, 2 left, 3 right */
	double c = SLIDER_W / 2.0, s = 4;
	cairo_save(cr);
	cairo_translate(cr, x + c, y + c);
	cairo_rotate(cr, dir == 0 ? 0 : dir == 1 ? 3.14159265 : dir == 2 ? -1.5707963 : 1.5707963);
	cairo_move_to(cr, 0, -s);
	cairo_line_to(cr, s, s - 1);
	cairo_line_to(cr, -s, s - 1);
	cairo_close_path(cr);
	cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);
	cairo_fill(cr);
	cairo_restore(cr);
}

static void box(cairo_t *cr, double x, double y, double w, double h, double fill)
{
	cairo_rectangle(cr, x, y, w, h);
	cairo_set_source_rgb(cr, fill, fill, fill);
	cairo_fill(cr);
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
	cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
}

static void track_fill(cairo_t *cr, double x, double y, double w, double h)
{
	cairo_rectangle(cr, x, y, w, h);
	cairo_set_source_rgb(cr, 0.86, 0.87, 0.89);
	cairo_fill(cr);
}

void draw_window_widgets(struct gwindow *w, cairo_t *cr)
{
	int sw, sh;
	surface_size(w, &sw, &sh);
	int ih = info_h(w), vw = vbar_w(w), hh = hbar_h(w);
	if (ih) {
		cairo_rectangle(cr, 0, 0, sw, ih);
		cairo_set_source_rgb(cr, 0.97, 0.97, 0.96);
		cairo_fill(cr);
		cairo_rectangle(cr, 0, ih - 1, sw, 1);
		cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);
		cairo_fill(cr);
		cairo_save(cr);
		cairo_rectangle(cr, 0, 0, sw, ih - 1);
		cairo_clip(cr);
		text_draw(cr, 4, 1, (const uint8_t *)w->info, (int)strlen(w->info), 16,
			0.1, 0.1, 0.1);
		cairo_restore(cr);
	}
	if (vw) {
		int x = sw - vw, y0 = ih, len = sh - ih - hh;
		track_fill(cr, x, y0, vw, len);
		cairo_rectangle(cr, x, y0, 1, len);
		cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);
		cairo_fill(cr);
		box(cr, x, y0, vw, SLIDER_W, 0.97);
		arrow(cr, x, y0, 0);
		box(cr, x, y0 + len - SLIDER_W, vw, SLIDER_W, 0.97);
		arrow(cr, x, y0 + len - SLIDER_W, 1);
		int t0, tl;
		bar_geometry(len, w->vslsize, w->vslide, &t0, &tl);
		if (tl)
			box(cr, x, y0 + t0, vw, tl, 1.0);
	}
	if (hh) {
		int y = sh - hh, len = sw - vw;
		track_fill(cr, 0, y, len, hh);
		cairo_rectangle(cr, 0, y, len, 1);
		cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);
		cairo_fill(cr);
		box(cr, 0, y, SLIDER_W, hh, 0.97);
		arrow(cr, 0, y, 2);
		box(cr, len - SLIDER_W, y, SLIDER_W, hh, 0.97);
		arrow(cr, len - SLIDER_W, y, 3);
		int t0, tl;
		bar_geometry(len, w->hslsize, w->hslide, &t0, &tl);
		if (tl)
			box(cr, t0, y, tl, hh, 1.0);
	}
	if (vw && hh) {
		/* The corner, where GEM puts the size box. */
		box(cr, sw - vw, sh - hh, vw, hh, 0.97);
		cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);
		cairo_rectangle(cr, sw - vw + 4, sh - hh + 4, 8, 8);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
	}
}

/* Slider dragging */
static struct gwindow *drag_win;
static bool drag_vertical;
static int drag_grab, drag_len, drag_thumb;

static bool widget_press(struct gwindow *w, double sx, double sy)
{
	if (w->dialog)
		return false;
	int sw, sh;
	surface_size(w, &sw, &sh);
	int ih = info_h(w), vw = vbar_w(w), hh = hbar_h(w);
	int x = (int)sx, y = (int)sy;
	if (vw && x >= sw - vw && y >= ih && y < sh - hh) {
		int len = sh - ih - hh, p = y - ih;
		int t0, tl;
		bar_geometry(len, w->vslsize, w->vslide, &t0, &tl);
		int act;
		if (p < SLIDER_W) act = 2;               /* WA_UPLINE */
		else if (p >= len - SLIDER_W) act = 3;   /* WA_DNLINE */
		else if (p < t0) act = 0;                /* WA_UPPAGE */
		else if (p >= t0 + tl) act = 1;          /* WA_DNPAGE */
		else {
			drag_win = w;
			drag_vertical = true;
			drag_grab = p - t0;
			drag_len = len;
			drag_thumb = tl;
			return true;
		}
		gem_post_msg(WM_ARROWED, w->handle, act, 0, 0, 0);
		return true;
	}
	if (hh && y >= sh - hh && x < sw - vw) {
		int len = sw - vw, p = x;
		int t0, tl;
		bar_geometry(len, w->hslsize, w->hslide, &t0, &tl);
		int act;
		if (p < SLIDER_W) act = 6;               /* WA_LFLINE */
		else if (p >= len - SLIDER_W) act = 7;   /* WA_RTLINE */
		else if (p < t0) act = 4;                /* WA_LFPAGE */
		else if (p >= t0 + tl) act = 5;          /* WA_RTPAGE */
		else {
			drag_win = w;
			drag_vertical = false;
			drag_grab = p - t0;
			drag_len = len;
			drag_thumb = tl;
			return true;
		}
		gem_post_msg(WM_ARROWED, w->handle, act, 0, 0, 0);
		return true;
	}
	if (vw && hh && x >= sw - vw && y >= sh - hh)
		return true; /* the corner */
	if (y < ih)
		return true; /* the info line */
	return false;
}

static void drag_update(double sx, double sy, bool done)
{
	struct gwindow *w = drag_win;
	int p = drag_vertical ? (int)sy - info_h(w) : (int)sx;
	int track = drag_len - 2 * SLIDER_W - drag_thumb;
	int pos = track > 0 ? (p - drag_grab - SLIDER_W) * 1000 / track : 0;
	if (pos < 0) pos = 0;
	if (pos > 1000) pos = 1000;
	int cur = drag_vertical ? w->vslide : w->hslide;
	if (pos != cur || done) {
		/* Replace a pending slide message rather than queueing many. */
		struct gem_ev e;
		int type = drag_vertical ? WM_VSLID : WM_HSLID;
		while (qlen && gem_peek(GEV_MSG, &e, false) && e.msg[0] == type &&
				e.msg[3] == w->handle)
			gem_peek(GEV_MSG, NULL, true);
		if (pos != cur)
			gem_post_msg(type, w->handle, pos, 0, 0, 0);
	}
	if (done)
		drag_win = NULL;
}

/* ---- xdg ---- */

static void wm_ping(void *data, struct xdg_wm_base *b, uint32_t serial)
{
	(void)data;
	xdg_wm_base_pong(b, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {wm_ping};

static struct gwindow *window_for_surface(struct wl_surface *s)
{
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (gem_windows[i].used && gem_windows[i].surface == s)
			return &gem_windows[i];
	return NULL;
}

static void draw_window(struct gwindow *w);

static void xs_configure(void *data, struct xdg_surface *xs, uint32_t serial)
{
	struct gwindow *w = data;
	xdg_surface_ack_configure(xs, serial);
	bool first = !w->configured;
	w->configured = true;
	if (!w->dialog && !first && w->conf_w > 0 && w->conf_h > 0) {
		int sw, sh;
		surface_size(w, &sw, &sh);
		if (w->conf_w != sw || w->conf_h != sh) {
			/* The desktop resized us: tell the program, in GEM terms. */
			int dw = w->conf_w - sw, dh = w->conf_h - sh;
			int nw = w->cur.w + dw, nh = w->cur.h + dh;
			if (nw < 64) nw = 64;
			if (nh < 48) nh = 48;
			gem_post_msg(WM_SIZED, w->handle, w->cur.x, w->cur.y, nw, nh);
		}
	}
	w->dirty = true;
	draw_window(w);
}

static const struct xdg_surface_listener xs_listener = {xs_configure};

static void top_configure(void *data, struct xdg_toplevel *t, int32_t width,
	int32_t height, struct wl_array *states)
{
	(void)t;
	struct gwindow *w = data;
	w->conf_w = width;
	w->conf_h = height;
	bool active = false;
	uint32_t *st;
	wl_array_for_each(st, states)
		if (*st == XDG_TOPLEVEL_STATE_ACTIVATED)
			active = true;
	if (active && !w->activated && !w->dialog && w->configured) {
		struct gwindow *top = top_window();
		if (top != w)
			gem_post_msg(WM_TOPPED, w->handle, 0, 0, 0, 0);
	}
	w->activated = active;
	if (active && menu_bar)
		gem_menu_bar_v1_activate(menu_bar);
}

static bool dialog_close_asked;

/* A window's close box sends the program WM_CLOSED, and what the program
 * does with it is up to the program: some games take it to mean "end
 * this game" and keep the window. A second click within 10 seconds on a
 * window that is still there offers to quit the program instead. */
static struct gwindow *close_win;
static uint32_t close_ms;
static bool quit_offer;

static void top_close(void *data, struct xdg_toplevel *t)
{
	(void)t;
	struct gwindow *w = data;
	if (w->console) {
		screen_window_closed();
	} else if (w->dialog) {
		dialog_close_asked = true;
	} else {
		uint32_t now = now_ms32();
		if (close_win == w && now - close_ms < 10000)
			quit_offer = true;
		close_win = w;
		close_ms = now;
		gem_post_msg(WM_CLOSED, w->handle, 0, 0, 0, 0);
	}
}

void gem_quit_check(void)
{
	if (!quit_offer)
		return;
	quit_offer = false;
	close_win = NULL;
	if (gem_quit_alert())
		machine_exit(0);
}

static void top_configure_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h)
{
	(void)d; (void)t; (void)w; (void)h;
}

static void top_wm_caps(void *d, struct xdg_toplevel *t, struct wl_array *c)
{
	(void)d; (void)t; (void)c;
}

static const struct xdg_toplevel_listener top_listener = {
	.configure = top_configure,
	.close = top_close,
	.configure_bounds = top_configure_bounds,
	.wm_capabilities = top_wm_caps,
};

bool wl_dialog_close_asked(void);
bool wl_dialog_close_asked(void)
{
	bool r = dialog_close_asked;
	dialog_close_asked = false;
	return r;
}

static void draw_window(struct gwindow *w)
{
	if (!w->surface || !w->configured)
		return;
	int sw, sh;
	surface_size(w, &sw, &sh);
	struct gem_buffer *b = window_buffer(w, sw, sh);
	if (!b)
		return;
	cairo_surface_t *cs = cairo_image_surface_create_for_data(b->data,
		CAIRO_FORMAT_ARGB32, sw, sh, sw * 4);
	cairo_t *cr = cairo_create(cs);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	if (w->backing) {
		cairo_set_source_surface(cr, w->backing, 0, info_h(w));
		cairo_paint(cr);
	}
	draw_window_widgets(w, cr);
	cairo_destroy(cr);
	cairo_surface_destroy(cs);
	wl_surface_attach(w->surface, b->buffer, 0, 0);
	wl_surface_damage_buffer(w->surface, 0, 0, sw, sh);
	b->busy = true;
	w->surf_w = sw;
	w->surf_h = sh;
	wl_surface_commit(w->surface);
	w->dirty = false;
}

void wl_flush_windows(void)
{
	if (!connected)
		return;
	for (int i = 0; i < MAX_WINDOWS; i++) {
		struct gwindow *w = &gem_windows[i];
		if (w->used && w->surface && w->dirty)
			draw_window(w);
	}
	wl_display_flush(display);
}

void wl_window_set_title(struct gwindow *w)
{
	if (!w->toplevel)
		return;
	char buf[512];
	size_t n = 0;
	for (const uint8_t *p = (const uint8_t *)w->name; *p && n + 5 < sizeof(buf); p++) {
		if (*p >= 0x80) {
			const char *u = atari_utf8[*p - 0x80];
			size_t l = strlen(u);
			memcpy(buf + n, u, l);
			n += l;
		} else {
			buf[n++] = (char)*p;
		}
	}
	buf[n] = 0;
	/* GEM titles are often padded with spaces. */
	char *s = buf;
	while (*s == ' ')
		s++;
	char *e = s + strlen(s);
	while (e > s && e[-1] == ' ')
		*--e = 0;
	xdg_toplevel_set_title(w->toplevel, *s ? s : "GEM");
}

/* Dialogs, and windows with neither size nor full box, keep their size;
 * the desktop then leaves out its full box. */
static void fix_size(struct gwindow *w)
{
	if (!w->toplevel || (!w->dialog && (w->kind & (W_SIZER | W_FULLER))))
		return;
	int sw, sh;
	surface_size(w, &sw, &sh);
	xdg_toplevel_set_min_size(w->toplevel, sw, sh);
	xdg_toplevel_set_max_size(w->toplevel, sw, sh);
}

void wl_window_map(struct gwindow *w)
{
	if (!connected || w->surface || screen_absorbs(w))
		return;
	w->surface = wl_compositor_create_surface(compositor);
	w->xdg_surface = xdg_wm_base_get_xdg_surface(wm_base, w->surface);
	xdg_surface_add_listener(w->xdg_surface, &xs_listener, w);
	w->toplevel = xdg_surface_get_toplevel(w->xdg_surface);
	xdg_toplevel_add_listener(w->toplevel, &top_listener, w);
	xdg_toplevel_set_app_id(w->toplevel, "gemrun");
	if (w->dialog && !w->console) {
		struct gwindow *parent = NULL;
		for (int i = 0; i < MAX_WINDOWS && !parent; i++)
			if (gem_windows[i].used && gem_windows[i].activated &&
					gem_windows[i].toplevel && &gem_windows[i] != w)
				parent = &gem_windows[i];
		if (!parent)
			parent = top_window();
		if (!parent || !parent->toplevel)
			parent = screen_window();
		if (parent && parent->toplevel)
			xdg_toplevel_set_parent(w->toplevel, parent->toplevel);
	}
	wl_window_set_title(w);
	fix_size(w);
	if (deco_mgr) {
		w->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(deco_mgr,
			w->toplevel);
		zxdg_toplevel_decoration_v1_set_mode(w->deco,
			ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
	w->configured = false;
	wl_surface_commit(w->surface);
	wl_display_roundtrip(display);
}

void wl_window_unmap(struct gwindow *w)
{
	if (!w->surface)
		return;
	if (drag_win == w)
		drag_win = NULL;
	if (w->deco)
		zxdg_toplevel_decoration_v1_destroy(w->deco);
	xdg_toplevel_destroy(w->toplevel);
	xdg_surface_destroy(w->xdg_surface);
	wl_surface_destroy(w->surface);
	for (int i = 0; i < 2; i++) {
		buffer_free(w->buffers[i]);
		w->buffers[i] = NULL;
	}
	w->deco = NULL;
	w->toplevel = NULL;
	w->xdg_surface = NULL;
	w->surface = NULL;
	w->configured = false;
	w->activated = false;
	if (connected)
		wl_display_flush(display);
}

void wl_window_resize(struct gwindow *w)
{
	w->dirty = true;
	fix_size(w);
}

/* ---- pointer ---- */

static struct wl_surface *pointer_surface;
static uint32_t last_press_ms;
static int last_press_x, last_press_y;

static double ptr_sx, ptr_sy;
static uint32_t enter_serial;
static int mouse_hidden;
static bool mouse_blank;

static void set_cursor(uint32_t serial);

void gem_mouse_blank(bool blank)
{
	if (blank != mouse_blank) {
		mouse_blank = blank;
		wl_cursor_update();
	}
}

void gem_mouse_hide(bool hide, bool reset)
{
	int was = mouse_hidden;
	if (hide)
		mouse_hidden++;
	else if (reset || mouse_hidden <= 1)
		mouse_hidden = 0;
	else
		mouse_hidden--;
	if ((was > 0) != (mouse_hidden > 0))
		wl_cursor_update();
}

static void set_cursor(uint32_t serial)
{
	/* A program that draws its own mouse pointer on the ST screen gets
	 * no second one on top. */
	struct gwindow *w = window_for_surface(pointer_surface);
	if (w && ((w->console && screen_hides_cursor()) ||
			((mouse_hidden > 0 || mouse_blank) && !w->dialog))) {
		wl_pointer_set_cursor(pointer, serial, NULL, 0, 0);
		return;
	}
	if (!cursor_theme)
		return;
	struct wl_cursor *c = wl_cursor_theme_get_cursor(cursor_theme, "left_ptr");
	if (!c)
		c = wl_cursor_theme_get_cursor(cursor_theme, "default");
	if (!c || !c->image_count)
		return;
	struct wl_cursor_image *img = c->images[0];
	wl_surface_attach(cursor_surface, wl_cursor_image_get_buffer(img), 0, 0);
	wl_surface_damage(cursor_surface, 0, 0, (int32_t)img->width, (int32_t)img->height);
	wl_surface_commit(cursor_surface);
	wl_pointer_set_cursor(pointer, serial, cursor_surface,
		(int32_t)img->hotspot_x, (int32_t)img->hotspot_y);
}

bool wl_pointer_in(const struct gwindow *w, double *x, double *y)
{
	if (!w || !w->surface || pointer_surface != w->surface)
		return false;
	*x = ptr_sx;
	*y = ptr_sy;
	return true;
}

void wl_cursor_update(void)
{
	if (pointer && pointer_surface)
		set_cursor(enter_serial);
}

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial,
	struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)p;
	pointer_surface = s;
	enter_serial = serial;
	ptr_sx = wl_fixed_to_double(x);
	ptr_sy = wl_fixed_to_double(y);
	struct gwindow *w = window_for_surface(s);
	if (w)
		to_screen(w, ptr_sx, ptr_sy, &mouse_x, &mouse_y);
	set_cursor(serial);
}

static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial,
	struct wl_surface *s)
{
	(void)d; (void)p; (void)serial; (void)s;
	pointer_surface = NULL;
}

static void ptr_motion(void *d, struct wl_pointer *p, uint32_t time,
	wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)p; (void)time;
	ptr_sx = wl_fixed_to_double(x);
	ptr_sy = wl_fixed_to_double(y);
	struct gwindow *w = window_for_surface(pointer_surface);
	if (w)
		to_screen(w, ptr_sx, ptr_sy, &mouse_x, &mouse_y);
	if (drag_win && w == drag_win)
		drag_update(ptr_sx, ptr_sy, false);
}

static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial,
	uint32_t time, uint32_t button, uint32_t state)
{
	(void)d; (void)p; (void)serial; (void)time;
	int bit = button == BTN_LEFT ? 1 : button == BTN_RIGHT ? 2 : 0;
	if (!bit)
		return;
	bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (pressed)
		mouse_buttons |= bit;
	else
		mouse_buttons &= ~bit;
	struct gwindow *w = window_for_surface(pointer_surface);
	if (!pressed && drag_win) {
		drag_update(ptr_sx, ptr_sy, true);
		return;
	}
	if (pressed && w && bit == 1 && widget_press(w, ptr_sx, ptr_sy))
		return;
	struct gem_ev e = {.type = GEV_BUTTON};
	e.x = mouse_x;
	e.y = mouse_y;
	e.buttons = mouse_buttons;
	e.kstate = kbd_state;
	e.win = w;
	e.wx = (int)ptr_sx;
	e.wy = (int)ptr_sy;
	e.clicks = 1;
	if (pressed) {
		uint32_t now = now_ms32();
		if (now - last_press_ms < 350 && abs(mouse_x - last_press_x) < 4 &&
				abs(mouse_y - last_press_y) < 4)
			e.clicks = 2;
		last_press_ms = e.clicks == 2 ? 0 : now;
		last_press_x = mouse_x;
		last_press_y = mouse_y;
	}
	gem_post(&e);
}

bool gem_wheel_wanted;

static void ptr_axis(void *d, struct wl_pointer *p, uint32_t time,
	uint32_t axis, wl_fixed_t value)
{
	(void)d; (void)p; (void)time;
	struct gwindow *w = window_for_surface(pointer_surface);
	double v = wl_fixed_to_double(value);
	if (w && w->dialog && gem_wheel_wanted && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
		struct gem_ev e = {.type = GEV_WHEEL, .clicks = v < 0 ? -1 : 1};
		gem_post(&e);
		return;
	}
	if (!w || w->dialog)
		return;
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && (w->kind & (W_VSLIDE | W_UPARROW | W_DNARROW)))
		gem_post_msg(WM_ARROWED, w->handle, v < 0 ? 2 : 3, 0, 0, 0);
	else if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL && (w->kind & (W_HSLIDE | W_LFARROW | W_RTARROW)))
		gem_post_msg(WM_ARROWED, w->handle, v < 0 ? 6 : 7, 0, 0, 0);
}

static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }

static const struct wl_pointer_listener pointer_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion,
	.button = ptr_button, .axis = ptr_axis, .frame = ptr_frame,
	.axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop,
	.axis_discrete = ptr_axis_discrete,
};

/* ---- keyboard ---- */

static uint32_t repeat_key;
static uint32_t repeat_next;
static int32_t repeat_rate = 25, repeat_delay = 400;

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t format, int32_t fd,
	uint32_t size)
{
	(void)d; (void)k;
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		close(fd);
		return;
	}
	char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return;
	struct xkb_keymap *km = xkb_keymap_new_from_string(xkb, map,
		XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(map, size);
	if (!km)
		return;
	if (xkb_state)
		xkb_state_unref(xkb_state);
	if (keymap)
		xkb_keymap_unref(keymap);
	keymap = km;
	xkb_state = xkb_state_new(km);
}

static void kb_enter(void *d, struct wl_keyboard *k, uint32_t serial,
	struct wl_surface *s, struct wl_array *keys)
{
	(void)d; (void)k; (void)serial; (void)s; (void)keys;
}

static void kb_leave(void *d, struct wl_keyboard *k, uint32_t serial,
	struct wl_surface *s)
{
	(void)d; (void)k; (void)serial; (void)s;
	repeat_key = 0;
}

/* Linux key codes match ST scancodes for the main block; the rest are
 * mapped here. */
static uint8_t st_scancode(uint32_t key)
{
	switch (key) {
	case KEY_UP: return 0x48;
	case KEY_DOWN: return 0x50;
	case KEY_LEFT: return 0x4B;
	case KEY_RIGHT: return 0x4D;
	case KEY_HOME: return 0x47;
	case KEY_INSERT: return 0x52;
	case KEY_DELETE: return 0x53;
	case KEY_PAGEUP: return 0x62;    /* Help */
	case KEY_PAGEDOWN: return 0x61;  /* Undo */
	case KEY_KPENTER: return 0x72;
	case KEY_KPSLASH: return 0x65;
	default: return key < 0x60 ? (uint8_t)key : 0;
	}
}

static uint8_t unicode_to_atari(uint32_t u)
{
	if (u < 0x80)
		return (uint8_t)u;
	char buf[8];
	int n = 0;
	if (u < 0x800) {
		buf[n++] = (char)(0xC0 | (u >> 6));
		buf[n++] = (char)(0x80 | (u & 0x3F));
	} else if (u < 0x10000) {
		buf[n++] = (char)(0xE0 | (u >> 12));
		buf[n++] = (char)(0x80 | ((u >> 6) & 0x3F));
		buf[n++] = (char)(0x80 | (u & 0x3F));
	} else {
		return 0;
	}
	buf[n] = 0;
	for (int i = 0; i < 128; i++)
		if (strcmp(atari_utf8[i], buf) == 0)
			return (uint8_t)(0x80 + i);
	return 0;
}

static void post_key(uint32_t key)
{
	uint8_t ascii = 0;
	if (xkb_state) {
		uint32_t u = xkb_state_key_get_utf32(xkb_state, key + 8);
		ascii = unicode_to_atari(u);
	}
	uint8_t scan = st_scancode(key);
	if (!scan && !ascii)
		return;
	struct gem_ev e = {.type = GEV_KEY};
	e.key = (uint16_t)(scan << 8 | ascii);
	e.kstate = kbd_state;
	e.x = mouse_x;
	e.y = mouse_y;
	gem_post(&e);
}

static bool is_modifier(uint32_t key)
{
	return key == KEY_LEFTSHIFT || key == KEY_RIGHTSHIFT || key == KEY_LEFTCTRL ||
		key == KEY_RIGHTCTRL || key == KEY_LEFTALT || key == KEY_RIGHTALT ||
		key == KEY_CAPSLOCK || key == KEY_LEFTMETA || key == KEY_RIGHTMETA;
}

static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time,
	uint32_t key, uint32_t state)
{
	(void)d; (void)k; (void)serial; (void)time;
	machine_ikbd_key(st_scancode(key), state == WL_KEYBOARD_KEY_STATE_PRESSED);
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
		if (key == repeat_key)
			repeat_key = 0;
		return;
	}
	if (is_modifier(key))
		return;
	post_key(key);
	if (repeat_rate > 0 && (!keymap || xkb_keymap_key_repeats(keymap, key + 8))) {
		repeat_key = key;
		repeat_next = now_ms32() + (uint32_t)repeat_delay;
	}
}

static void kb_modifiers(void *d, struct wl_keyboard *k, uint32_t serial,
	uint32_t dep, uint32_t lat, uint32_t lock, uint32_t group)
{
	(void)d; (void)k; (void)serial;
	if (!xkb_state)
		return;
	xkb_state_update_mask(xkb_state, dep, lat, lock, 0, 0, group);
	int s = 0;
	if (xkb_state_mod_name_is_active(xkb_state, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0)
		s |= 2;
	if (xkb_state_mod_name_is_active(xkb_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0)
		s |= 4;
	if (xkb_state_mod_name_is_active(xkb_state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0)
		s |= 8;
	kbd_state = s;
}

static void kb_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay)
{
	(void)d; (void)k;
	repeat_rate = rate;
	repeat_delay = delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave,
	.key = kb_key, .modifiers = kb_modifiers, .repeat_info = kb_repeat,
};

/* ---- seat, output, menu ---- */

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps)
{
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
		pointer = wl_seat_get_pointer(s);
		wl_pointer_add_listener(pointer, &pointer_listener, NULL);
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
		keyboard = wl_seat_get_keyboard(s);
		wl_keyboard_add_listener(keyboard, &keyboard_listener, NULL);
	}
}

static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }

static const struct wl_seat_listener seat_listener = {seat_caps, seat_name};

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y,
	int32_t pw, int32_t ph, int32_t sp, const char *make, const char *model, int32_t t)
{
	(void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sp;
	(void)make; (void)model; (void)t;
}

static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w,
	int32_t h, int32_t refresh)
{
	(void)d; (void)o; (void)refresh;
	if ((flags & WL_OUTPUT_MODE_CURRENT) && w >= 640 && h >= 400) {
		screen_w = w;
		screen_h = h;
	}
}

static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void out_scale(void *d, struct wl_output *o, int32_t f) { (void)d; (void)o; (void)f; }
static void out_name(void *d, struct wl_output *o, const char *n) { (void)d; (void)o; (void)n; }
static void out_desc(void *d, struct wl_output *o, const char *n) { (void)d; (void)o; (void)n; }

static const struct wl_output_listener output_listener = {
	.geometry = out_geometry, .mode = out_mode, .done = out_done,
	.scale = out_scale, .name = out_name, .description = out_desc,
};

static void menu_selected(void *d, struct gem_menu_bar_v1 *m, uint32_t title,
	uint32_t item)
{
	(void)d; (void)m;
	window_menu_selected((int)title, (int)item);
}

static const struct gem_menu_bar_v1_listener menu_listener = {menu_selected};

static void reg_global(void *d, struct wl_registry *r, uint32_t name,
	const char *iface, uint32_t version)
{
	(void)d;
	if (strcmp(iface, wl_compositor_interface.name) == 0)
		compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (strcmp(iface, wl_shm_interface.name) == 0)
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
		wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface,
			version < 4 ? version : 4);
		xdg_wm_base_add_listener(wm_base, &wm_base_listener, NULL);
	} else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0)
		deco_mgr = wl_registry_bind(r, name, &zxdg_decoration_manager_v1_interface, 1);
	else if (strcmp(iface, wl_seat_interface.name) == 0 && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, version < 5 ? version : 5);
		wl_seat_add_listener(seat, &seat_listener, NULL);
	} else if (strcmp(iface, wl_output_interface.name) == 0 && !output) {
		output = wl_registry_bind(r, name, &wl_output_interface, version < 4 ? version : 4);
		wl_output_add_listener(output, &output_listener, NULL);
	} else if (strcmp(iface, gem_menu_manager_v1_interface.name) == 0)
		menu_mgr = wl_registry_bind(r, name, &gem_menu_manager_v1_interface, 1);
}

static void reg_remove(void *d, struct wl_registry *r, uint32_t name)
{
	(void)d; (void)r; (void)name;
}

static const struct wl_registry_listener registry_listener = {reg_global, reg_remove};

bool wl_connected(void)
{
	return connected;
}

bool wl_connect(void)
{
	if (connected)
		return true;
	if (!getenv("WAYLAND_DISPLAY") && !getenv("WAYLAND_SOCKET"))
		return false;
	display = wl_display_connect(NULL);
	if (!display)
		return false;
	registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !wm_base) {
		tos_log("the Wayland display lacks xdg-shell; no GEM windows");
		wl_display_disconnect(display);
		display = NULL;
		return false;
	}
	xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	wl_display_roundtrip(display);
	if (pointer) {
		cursor_theme = wl_cursor_theme_load(NULL, 24, shm);
		cursor_surface = wl_compositor_create_surface(compositor);
	}
	if (menu_mgr) {
		menu_bar = gem_menu_manager_v1_get_menu_bar(menu_mgr);
		gem_menu_bar_v1_add_listener(menu_bar, &menu_listener, NULL);
	} else if (M.trace) {
		tos_log("this desktop has no gem-menu protocol; menus are not shown");
	}
	connected = true;
	return true;
}

/* ---- menus ---- */

void wl_menu_activate(void)
{
	if (menu_bar)
		gem_menu_bar_v1_activate(menu_bar);
}

/* Map from (title, item) as sent to the desktop back to object numbers. */
static int menu_title_obj[32];
static int menu_item_obj[32][64];
static int menu_titles;

int wl_menu_object(int title, int item, int *title_obj);
int wl_menu_object(int title, int item, int *title_obj)
{
	if (title < 0 || title >= menu_titles || item < 0 || item >= 64)
		return -1;
	*title_obj = menu_title_obj[title];
	return menu_item_obj[title][item];
}

static void obj_text(uint32_t tree, int obj, char *out, size_t size)
{
	uint32_t spec = mem_r32(OB_SPEC(tree, obj));
	if (mem_r16(OB_FLAGS(tree, obj)) & INDIRECT)
		spec = mem_r32(spec);
	char raw[256];
	mem_strcpy_from(raw, sizeof(raw), spec);
	size_t n = 0;
	for (const uint8_t *p = (const uint8_t *)raw; *p && n + 5 < size; p++) {
		if (*p >= 0x80) {
			const char *u = atari_utf8[*p - 0x80];
			size_t l = strlen(u);
			memcpy(out + n, u, l);
			n += l;
		} else {
			out[n++] = (char)*p;
		}
	}
	out[n] = 0;
}

static void trim(char *s)
{
	char *p = s;
	while (*p == ' ')
		p++;
	memmove(s, p, strlen(p) + 1);
	size_t n = strlen(s);
	while (n && s[n - 1] == ' ')
		s[--n] = 0;
}

void wl_menu_set(void)
{
	if (!menu_bar)
		return;
	gem_menu_bar_v1_clear(menu_bar);
	menu_titles = 0;
	uint32_t t = menu_tree;
	if (!t) {
		gem_menu_bar_v1_commit(menu_bar);
		wl_display_flush(display);
		return;
	}
	/* ROOT -> THE_BAR -> THE_ACTIVE -> titles; ROOT's second child holds
	 * one box of items per title. */
	int bar = (int16_t)mem_r16(OB_HEAD(t, ROOT));
	int active = (int16_t)mem_r16(OB_HEAD(t, bar));
	int screen = (int16_t)mem_r16(OB_NEXT(t, bar));
	int title = (int16_t)mem_r16(OB_HEAD(t, active));
	int menubox = (int16_t)mem_r16(OB_HEAD(t, screen));
	int ti = 0;
	while (title > 0 && title != active && menubox > 0 && menubox != screen && ti < 32) {
		char text[256];
		obj_text(t, title, text, sizeof(text));
		trim(text);
		gem_menu_bar_v1_add_title(menu_bar, text);
		menu_title_obj[ti] = title;
		int item = (int16_t)mem_r16(OB_HEAD(t, menubox));
		int ii = 0;
		bool after_sep = false;
		while (item > 0 && item != menubox && ii < 64) {
			obj_text(t, item, text, sizeof(text));
			uint16_t st = mem_r16(OB_STATE(t, item));
			bool sep = text[0] == '-' || (text[0] == ' ' && text[1] == '-');
			if (ti == 0 && sep)
				after_sep = true;
			/* The first menu's desk accessory slots mean nothing here. */
			if (!(ti == 0 && after_sep)) {
				char label[256], shortcut[64] = "";
				snprintf(label, sizeof(label), "%s", text);
				/* "  Open...     ^O": the last word after a wide gap is the
				 * keyboard shortcut. */
				char *gap = NULL;
				for (char *p = label; *p; p++)
					if (p[0] == ' ' && p[1] == ' ' && p[2] && p[2] != ' ')
						gap = p;
				trim(label);
				if (gap && !sep) {
					char *sc = gap;
					while (*sc == ' ')
						sc++;
					if (strlen(sc) <= 8 && sc > label + 1) {
						/* GEM wrote Control as ^ */
						if (sc[0] == '^' && sc[1])
							snprintf(shortcut, sizeof(shortcut), "Ctrl+%s", sc + 1);
						else
							snprintf(shortcut, sizeof(shortcut), "%s", sc);
						*gap = 0;
						trim(label);
					}
				}
				uint32_t flags = 0;
				if (sep)
					flags |= GEM_MENU_BAR_V1_ITEM_FLAGS_SEPARATOR;
				if (st & DISABLED)
					flags |= GEM_MENU_BAR_V1_ITEM_FLAGS_DISABLED;
				if (st & CHECKED)
					flags |= GEM_MENU_BAR_V1_ITEM_FLAGS_CHECKED;
				gem_menu_bar_v1_add_item(menu_bar, sep ? "" : label, shortcut, flags);
				menu_item_obj[ti][ii++] = item;
			}
			item = (int16_t)mem_r16(OB_NEXT(t, item));
		}
		ti++;
		title = (int16_t)mem_r16(OB_NEXT(t, title));
		menubox = (int16_t)mem_r16(OB_NEXT(t, menubox));
	}
	menu_titles = ti;
	gem_menu_bar_v1_commit(menu_bar);
	gem_menu_bar_v1_activate(menu_bar);
	wl_display_flush(display);
}

/* ---- waiting ---- */

/* One wait for events; true if something came in. */
static bool wait_once(int timeout_ms)
{
	if (!connected) {
		if (timeout_ms > 0)
			usleep((useconds_t)timeout_ms * 1000);
		return false;
	}
	wl_flush_windows();
	if (repeat_key) {
		uint32_t now = now_ms32();
		if ((int32_t)(now - repeat_next) >= 0) {
			post_key(repeat_key);
			repeat_next = now + (uint32_t)(1000 / (repeat_rate ? repeat_rate : 25));
			return true;
		}
		int until = (int)(repeat_next - now);
		if (timeout_ms < 0 || until < timeout_ms)
			timeout_ms = until;
	}
	while (wl_display_prepare_read(display) != 0)
		wl_display_dispatch_pending(display);
	wl_display_flush(display);
	struct pollfd p = {.fd = wl_display_get_fd(display), .events = POLLIN};
	int r = poll(&p, 1, timeout_ms);
	if (r > 0) {
		wl_display_read_events(display);
	} else {
		wl_display_cancel_read(display);
		if (r < 0 && errno != EINTR) {
			tos_log("lost the Wayland display");
			machine_exit(1);
		}
	}
	if (wl_display_dispatch_pending(display) < 0) {
		tos_log("lost the Wayland display");
		machine_exit(1);
	}
	return r != 0;
}

/* Wait up to `timeout_ms` (-1: until something happens) for events. A
 * program with timer or VBL routines gets them run every 20 ms meanwhile. */
void wl_wait(int timeout_ms)
{
	if (!connected && timeout_ms < 0)
		return;
	uint64_t end = machine_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 0);
	for (;;) {
		int left = timeout_ms;
		if (timeout_ms > 0) {
			uint64_t now = machine_now_ms();
			left = now < end ? (int)(end - now) : 0;
		}
		int slice = machine_wait_slice(left);
		if (wait_once(slice) || slice == left || !M.running)
			return;
		machine_tick();
	}
}
