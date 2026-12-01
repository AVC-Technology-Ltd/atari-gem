/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The AES, written from the published bindings: applications, events,
 * windows, menus, graphics helpers and the shell calls. Objects, forms
 * and resources are in objc.c.
 */
#define _GNU_SOURCE
#include "gem.h"
#include "../machine.h"
#include "../tos.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "m68k.h"

uint32_t menu_tree;
static uint32_t global_addr;
static int top_handle;
static bool app_inited;

static uint32_t control, global, int_in, int_out, addr_in, addr_out;

static int16_t II(int i) { return (int16_t)mem_r16(int_in + 2u * (uint32_t)i); }
static uint32_t AI(int i) { return mem_r32(addr_in + 4u * (uint32_t)i); }
static void IO(int i, int v) { mem_w16(int_out + 2u * (uint32_t)i, (uint16_t)v); }
static void AO(int i, uint32_t v) { mem_w32(addr_out + 4u * (uint32_t)i, v); }

void aes_reset(void)
{
	memset(gem_windows, 0, sizeof(gem_windows));
	menu_tree = 0;
	top_handle = 0;
	app_inited = false;
	vdi_reset();
}

/* ---- windows ---- */

bool aes_app_inited(void)
{
	return app_inited;
}

struct gwindow *window_by_handle(int h)
{
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (gem_windows[i].used && !gem_windows[i].dialog && gem_windows[i].handle == h)
			return &gem_windows[i];
	return NULL;
}

struct gwindow *top_window(void)
{
	for (int i = 0; i < MAX_WINDOWS; i++) {
		struct gwindow *w = &gem_windows[i];
		if (w->used && w->open && !w->dialog && w->activated)
			return w;
	}
	struct gwindow *w = window_by_handle(top_handle);
	if (w && w->open)
		return w;
	for (int i = MAX_WINDOWS - 1; i >= 0; i--)
		if (gem_windows[i].used && gem_windows[i].open && !gem_windows[i].dialog)
			return &gem_windows[i];
	return NULL;
}

static int title_h(uint16_t kind)
{
	return (kind & (W_NAME | W_CLOSER | W_FULLER | W_MOVER)) ? TITLE_H : 0;
}

static void calc(int type, uint16_t kind, struct grect in, struct grect *out)
{
	int top = 1 + title_h(kind) + ((kind & W_INFO) ? INFO_H : 0);
	int right = 1 + ((kind & (W_VSLIDE | W_UPARROW | W_DNARROW)) ? SLIDER_W : 0);
	int bottom = 1 + ((kind & (W_HSLIDE | W_LFARROW | W_RTARROW)) ? SLIDER_W : 0);
	if (type == 0) /* WC_BORDER: work -> border */
		*out = (struct grect){in.x - 1, in.y - top, in.w + 1 + right, in.h + top + bottom};
	else           /* WC_WORK: border -> work */
		*out = (struct grect){in.x + 1, in.y + top, in.w - 1 - right, in.h - top - bottom};
	if (out->w < 0) out->w = 0;
	if (out->h < 0) out->h = 0;
}

void window_calc_work(struct gwindow *w)
{
	calc(1, w->kind, w->cur, &w->work);
}

static void backing_resize(struct gwindow *w, int width, int height)
{
	if (width < 1) width = 1;
	if (height < 1) height = 1;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	if (w->backing) {
		cairo_set_source_surface(cr, w->backing, 0, 0);
		cairo_paint(cr);
		cairo_surface_destroy(w->backing);
	}
	cairo_destroy(cr);
	w->backing = s;
	w->dirty = true;
}

static struct grect desk_work(void)
{
	return (struct grect){0, MENU_H, screen_w, screen_h - MENU_H};
}

static int wind_create(uint16_t kind, struct grect full)
{
	for (int h = 1; h < MAX_WINDOWS; h++) {
		if (window_by_handle(h))
			continue;
		for (int i = 0; i < MAX_WINDOWS; i++) {
			struct gwindow *w = &gem_windows[i];
			if (w->used)
				continue;
			memset(w, 0, sizeof(*w));
			w->used = true;
			w->handle = h;
			w->kind = kind;
			w->full = full;
			w->hslide = w->vslide = 1;
			w->hslsize = w->vslsize = -1;
			return h;
		}
		break;
	}
	return -1;
}

static void wind_open(struct gwindow *w, struct grect r)
{
	w->cur = w->prev = r;
	window_calc_work(w);
	backing_resize(w, w->work.w, w->work.h);
	w->open = true;
	top_handle = w->handle;
	wl_window_map(w);
	gem_post_msg(WM_REDRAW, w->handle, w->work.x, w->work.y, w->work.w, w->work.h);
}

static void wind_close(struct gwindow *w)
{
	wl_window_unmap(w);
	w->open = false;
	if (w->backing) {
		cairo_surface_destroy(w->backing);
		w->backing = NULL;
	}
	if (redraw_hint == w)
		redraw_hint = NULL;
	if (top_handle == w->handle) {
		struct gwindow *t = top_window();
		top_handle = t ? t->handle : 0;
	}
}

static void read_string(uint32_t a, char *out, size_t size)
{
	mem_strcpy_from(out, size, a);
}

static void wind_set(int h, int field, int v1, int v2, int v3, int v4)
{
	struct gwindow *w = window_by_handle(h);
	if (!w)
		return;
	uint32_t addr = (uint32_t)(uint16_t)v1 << 16 | (uint16_t)v2;
	switch (field) {
	case 2: read_string(addr, w->name, sizeof(w->name)); wl_window_set_title(w); break;
	case 3: read_string(addr, w->info, sizeof(w->info)); w->dirty = true; break;
	case 5: {
		struct grect r = {v1, v2, v3, v4};
		w->prev = w->cur;
		w->cur = r;
		window_calc_work(w);
		if (w->open) {
			backing_resize(w, w->work.w, w->work.h);
			wl_window_resize(w);
			gem_post_msg(WM_REDRAW, w->handle, w->work.x, w->work.y, w->work.w, w->work.h);
		}
		break;
	}
	case 8: w->hslide = v1; w->dirty = true; break;
	case 9: w->vslide = v1; w->dirty = true; break;
	case 10: top_handle = h; break;
	case 15: w->hslsize = v1; w->dirty = true; break;
	case 16: w->vslsize = v1; w->dirty = true; break;
	default: break;
	}
}

static uint32_t screen_buffer;

static void wind_get(int h, int field)
{
	struct grect r = {0, 0, 0, 0};
	IO(1, 0); IO(2, 0); IO(3, 0); IO(4, 0);
	if (h == 0) {
		switch (field) {
		case 4: case 11: r = desk_work(); break;
		case 5: case 7: r = (struct grect){0, 0, screen_w, screen_h}; break;
		case 10: IO(1, top_window() ? top_window()->handle : 0); return;
		case 17:
			if (!screen_buffer)
				screen_buffer = mem_alloc(8192, 0);
			IO(1, (int)(screen_buffer >> 16)); IO(2, (int)(screen_buffer & 0xFFFF));
			IO(3, 0); IO(4, 8192);
			return;
		default: return;
		}
		IO(1, r.x); IO(2, r.y); IO(3, r.w); IO(4, r.h);
		return;
	}
	struct gwindow *w = window_by_handle(h);
	if (!w) {
		IO(0, 0);
		return;
	}
	switch (field) {
	case 1: IO(1, w->kind); return;
	case 4: r = w->work; break;
	case 5: r = w->cur; break;
	case 6: r = w->prev; break;
	case 7: r = w->full; break;
	case 8: IO(1, w->hslide); return;
	case 9: IO(1, w->vslide); return;
	case 10: IO(1, top_window() ? top_window()->handle : 0); return;
	case 11:
		/* Every window is wholly visible in its own surface: the
		 * rectangle list is just the work area. */
		if (w->open)
			r = w->work;
		break;
	case 12: break;
	case 15: IO(1, w->hslsize); return;
	case 16: IO(1, w->vslsize); return;
	default: return;
	}
	IO(1, r.x); IO(2, r.y); IO(3, r.w); IO(4, r.h);
}

/* ---- menus ---- */

void window_menu_selected(int title, int item)
{
	int title_obj;
	int obj = 0;
	extern int wl_menu_object(int title, int item, int *title_obj);
	obj = wl_menu_object(title, item, &title_obj);
	if (obj < 0 || !menu_tree)
		return;
	uint16_t st = mem_r16(OB_STATE(menu_tree, title_obj));
	mem_w16(OB_STATE(menu_tree, title_obj), st | SELECTED);
	struct gem_ev e = {.type = GEV_MSG};
	e.msg[0] = MN_SELECTED;
	e.msg[3] = (int16_t)title_obj;
	e.msg[4] = (int16_t)obj;
	e.msg[5] = (int16_t)(menu_tree >> 16);
	e.msg[6] = (int16_t)(menu_tree & 0xFFFF);
	gem_post(&e);
}

/* ---- events ---- */

#define MU_KEYBD  0x01
#define MU_BUTTON 0x02
#define MU_M1     0x04
#define MU_M2     0x08
#define MU_MESAG  0x10
#define MU_TIMER  0x20

struct evspec {
	int flags;
	int clicks, mask, state;
	int m1flag; struct grect m1;
	int m2flag; struct grect m2;
	uint32_t msgbuf;
	uint32_t timer;
};

struct evresult {
	int which, mx, my, buttons, kstate, key, clicks;
};

static bool in_rect(int x, int y, struct grect r)
{
	return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static void evnt(const struct evspec *s, struct evresult *r)
{
	uint32_t start = now_ms32();
	redraw_hint = NULL;
	memset(r, 0, sizeof(*r));
	if (!wl_connected() && !(s->flags & MU_TIMER)) {
		tos_log("the program waits for GEM events, but there is no display");
		machine_exit(1);
		return;
	}
	for (;;) {
		struct gem_ev e;
		if ((s->flags & MU_MESAG) && gem_peek(GEV_MSG, &e, true)) {
			for (int i = 0; i < 8; i++)
				mem_w16(s->msgbuf + 2u * (uint32_t)i, (uint16_t)e.msg[i]);
			if (e.msg[0] == WM_REDRAW)
				redraw_hint = window_by_handle(e.msg[3]);
			r->which |= MU_MESAG;
		}
		if (!(r->which) && (s->flags & MU_KEYBD) && gem_peek(GEV_KEY, &e, true)) {
			r->which |= MU_KEYBD;
			r->key = e.key;
			r->kstate = e.kstate;
		}
		if (!(r->which) && (s->flags & MU_BUTTON)) {
			/* bit 8 of the clicks asks for any state but the one given */
			bool negate = s->clicks & 0x100;
			int clicks = s->clicks & 0xFF;
			while (gem_peek(GEV_BUTTON, &e, true)) {
				bool match = (e.buttons & s->mask) == (s->state & s->mask);
				if (match != negate) {
					r->which |= MU_BUTTON;
					r->clicks = clicks > 1 ? e.clicks : 1;
					r->mx = e.x;
					r->my = e.y;
					break;
				}
			}
			bool now = (mouse_buttons & s->mask) == (s->state & s->mask);
			if (!r->which && (negate ? !now : (now && (s->state & s->mask) == 0)) &&
					!gem_peek(GEV_BUTTON, NULL, false)) {
				r->which |= MU_BUTTON; /* the buttons are already so */
				r->clicks = 1;
			}
		}
		if ((s->flags & MU_M1) && (in_rect(mouse_x, mouse_y, s->m1) != (s->m1flag != 0)))
			r->which |= MU_M1;
		if ((s->flags & MU_M2) && (in_rect(mouse_x, mouse_y, s->m2) != (s->m2flag != 0)))
			r->which |= MU_M2;
		uint32_t elapsed = now_ms32() - start;
		if ((s->flags & MU_TIMER) && elapsed >= s->timer)
			r->which |= MU_TIMER;
		if (r->which || !M.running)
			break;
		int timeout = -1;
		if (s->flags & MU_TIMER)
			timeout = (int)(s->timer - elapsed);
		if (s->flags & (MU_M1 | MU_M2))
			timeout = timeout < 0 || timeout > 50 ? 50 : timeout;
		wl_wait(timeout);
		gem_quit_check();
	}
	if (!r->mx && !r->my) {
		r->mx = mouse_x;
		r->my = mouse_y;
	}
	r->buttons = mouse_buttons;
	if (!r->kstate)
		r->kstate = kbd_state;
	if (!(r->which & MU_MESAG))
		wl_flush_windows();
}

/* ---- graf ---- */

static void wait_release(void)
{
	while (mouse_buttons && M.running)
		wl_wait(20);
	/* The release has been seen here; do not report it again. */
	while (gem_peek(GEV_BUTTON, NULL, true))
		;
}

/* ---- shell ---- */

static char shell_buf[1024];

static int16_t shel_find(uint32_t buf)
{
	char name[PATH_MAX], host[PATH_MAX];
	mem_strcpy_from(name, sizeof(name), buf);
	if (path_to_host(name, host, sizeof(host), true) == 0) {
		char atari[PATH_MAX];
		if (path_from_host(host, atari, sizeof(atari))) {
			for (size_t i = 0; i <= strlen(atari) && i < 128; i++)
				mem_w8(buf + (uint32_t)i, (uint8_t)atari[i]);
		}
		return 1;
	}
	return 0;
}

static void shel_envrn(uint32_t out, uint32_t name_addr)
{
	char name[64];
	mem_strcpy_from(name, sizeof(name), name_addr);
	size_t nl = strlen(name);
	uint32_t env = mem_r32(cur_basepage + BP_ENV);
	mem_w32(out, 0);
	if (!env || !nl)
		return;
	for (int guard = 0; guard < 64; guard++) {
		char var[256];
		size_t l = mem_strcpy_from(var, sizeof(var), env);
		if (!l)
			break;
		if (strncmp(var, name, nl) == 0) {
			mem_w32(out, env + (uint32_t)nl);
			return;
		}
		env += (uint32_t)l + 1;
	}
}

/* ---- dispatcher ---- */

static const char *aes_name(int op)
{
	switch (op) {
	case 10: return "appl_init"; case 19: return "appl_exit";
	case 25: return "evnt_multi"; case 30: return "menu_bar";
	case 42: return "objc_draw"; case 50: return "form_do";
	case 51: return "form_dial"; case 52: return "form_alert";
	case 100: return "wind_create"; case 101: return "wind_open";
	case 104: return "wind_get"; case 105: return "wind_set";
	case 110: return "rsrc_load"; case 112: return "rsrc_gaddr";
	default: return "";
	}
}

static void aes_do(uint32_t pb);

/* With -t, each call with its int_in words and what it put in int_out. */
void aes_call(uint32_t pb)
{
	history_at("aes", (int16_t)mem_r16(mem_r32(pb)));
	if (!M.trace) {
		aes_do(pb);
		return;
	}
	uint32_t ctl = mem_r32(pb), in = mem_r32(pb + 8), out = mem_r32(pb + 12);
	int op = (int16_t)mem_r16(ctl), nin = (int16_t)mem_r16(ctl + 2);
	char args[128] = "";
	for (int i = 0; i < nin && i < 16; i++)
		snprintf(args + strlen(args), sizeof(args) - strlen(args), " %04X",
			mem_r16(in + 2u * (uint32_t)i));
	tos_log("AES %d %s:%s", op, aes_name(op), args);
	aes_do(pb);
	int nout = (int16_t)mem_r16(ctl + 4);
	char res[128] = "";
	for (int i = 0; i < nout && i < 8; i++)
		snprintf(res + strlen(res), sizeof(res) - strlen(res), " %04X",
			mem_r16(out + 2u * (uint32_t)i));
	tos_log("  -> %s", res);
}

static void aes_do(uint32_t pb)
{
	control = mem_r32(pb);
	global = mem_r32(pb + 4);
	int_in = mem_r32(pb + 8);
	int_out = mem_r32(pb + 12);
	addr_in = mem_r32(pb + 16);
	addr_out = mem_r32(pb + 20);
	int op = (int16_t)mem_r16(control);
	IO(0, 1);

	switch (op) {
	case 10: {                                        /* appl_init */
		if (!wl_connect()) {
			tos_log("this is a GEM program, but there is no Wayland display "
				"to show its windows on; it will most likely quit");
			IO(0, -1);
			if (global)
				mem_w16(global, 0);
			return;
		}
		app_inited = true;
		global_addr = global;
		if (global) {
			mem_w16(global + 0, 0x0140);  /* ap_version */
			mem_w16(global + 2, 1);       /* ap_count */
			mem_w16(global + 4, 0);       /* ap_id */
			mem_w16(global + 20, 4);      /* ap_nplanes */
		}
		IO(0, 0);
		return;
	}
	case 11: {                                        /* appl_read */
		int len = II(1);
		uint32_t buf = AI(0);
		struct evspec s = {.flags = MU_MESAG, .msgbuf = buf};
		struct evresult r;
		if (len >= 16)
			evnt(&s, &r);
		return;
	}
	case 12: {                                        /* appl_write */
		if (II(0) == 0 && II(1) >= 16) {
			struct gem_ev e = {.type = GEV_MSG};
			for (int i = 0; i < 8; i++)
				e.msg[i] = (int16_t)mem_r16(AI(0) + 2u * (uint32_t)i);
			gem_post(&e);
		}
		return;
	}
	case 13: IO(0, -1); return;                       /* appl_find */
	case 14: case 15: IO(0, 1); return;               /* appl_tplay, trecord */
	case 19:                                          /* appl_exit */
		for (int i = 0; i < MAX_WINDOWS; i++)
			if (gem_windows[i].used && gem_windows[i].open)
				wind_close(&gem_windows[i]);
		menu_tree = 0;
		wl_menu_set();
		app_inited = false;
		return;
	case 20: {                                        /* evnt_keybd */
		struct evspec s = {.flags = MU_KEYBD};
		struct evresult r;
		evnt(&s, &r);
		IO(0, r.key);
		return;
	}
	case 21: {                                        /* evnt_button */
		struct evspec s = {.flags = MU_BUTTON, .clicks = II(0), .mask = II(1), .state = II(2)};
		struct evresult r;
		evnt(&s, &r);
		IO(0, r.clicks); IO(1, r.mx); IO(2, r.my); IO(3, r.buttons); IO(4, r.kstate);
		return;
	}
	case 22: {                                        /* evnt_mouse */
		struct evspec s = {.flags = MU_M1, .m1flag = II(0),
			.m1 = {II(1), II(2), II(3), II(4)}};
		struct evresult r;
		evnt(&s, &r);
		IO(0, 1); IO(1, r.mx); IO(2, r.my); IO(3, r.buttons); IO(4, r.kstate);
		return;
	}
	case 23: {                                        /* evnt_mesag */
		struct evspec s = {.flags = MU_MESAG, .msgbuf = AI(0)};
		struct evresult r;
		evnt(&s, &r);
		return;
	}
	case 24: {                                        /* evnt_timer */
		struct evspec s = {.flags = MU_TIMER,
			.timer = (uint32_t)(uint16_t)II(0) | (uint32_t)(uint16_t)II(1) << 16};
		struct evresult r;
		evnt(&s, &r);
		return;
	}
	case 25: {                                        /* evnt_multi */
		struct evspec s = {
			.flags = II(0), .clicks = II(1), .mask = II(2), .state = II(3),
			.m1flag = II(4), .m1 = {II(5), II(6), II(7), II(8)},
			.m2flag = II(9), .m2 = {II(10), II(11), II(12), II(13)},
			.msgbuf = AI(0),
			.timer = (uint32_t)(uint16_t)II(14) | (uint32_t)(uint16_t)II(15) << 16,
		};
		struct evresult r;
		evnt(&s, &r);
		IO(0, r.which); IO(1, r.mx); IO(2, r.my); IO(3, r.buttons);
		IO(4, r.kstate); IO(5, r.key); IO(6, r.clicks);
		return;
	}
	case 26: IO(0, 2); return;                        /* evnt_dclick */
	case 30:                                          /* menu_bar */
		menu_tree = II(0) ? AI(0) : 0;
		wl_menu_set();
		if (menu_tree)
			wl_menu_activate();   /* the program is in front now */
		return;
	case 31: {                                        /* menu_icheck */
		uint32_t t = AI(0);
		uint16_t st = mem_r16(OB_STATE(t, II(0)));
		mem_w16(OB_STATE(t, II(0)), II(1) ? (st | CHECKED) : (st & ~CHECKED));
		if (t == menu_tree)
			wl_menu_set();
		return;
	}
	case 32: {                                        /* menu_ienable */
		uint32_t t = AI(0);
		int item = II(0) & 0x7FFF;
		uint16_t st = mem_r16(OB_STATE(t, item));
		mem_w16(OB_STATE(t, item), II(1) ? (st & ~DISABLED) : (st | DISABLED));
		if (t == menu_tree)
			wl_menu_set();
		return;
	}
	case 33: {                                        /* menu_tnormal */
		uint32_t t = AI(0);
		uint16_t st = mem_r16(OB_STATE(t, II(0)));
		mem_w16(OB_STATE(t, II(0)), II(1) ? (st & ~SELECTED) : (st | SELECTED));
		return;
	}
	case 34: {                                        /* menu_text */
		uint32_t t = AI(0);
		uint32_t dst = mem_r32(OB_SPEC(t, II(0)));
		char s[256];
		mem_strcpy_from(s, sizeof(s), AI(1));
		for (size_t i = 0; i <= strlen(s); i++)
			mem_w8(dst + (uint32_t)i, (uint8_t)s[i]);
		if (t == menu_tree)
			wl_menu_set();
		return;
	}
	case 35: IO(0, -1); return;                       /* menu_register */
	case 40: case 41: case 45: case 46: case 47:      /* objc_* edits */
	case 42: case 43: case 44: case 50: case 52: case 53: case 54:
	case 55: case 56: case 90: case 91: case 110: case 111: case 112:
	case 113: case 114: {
		extern void objc_dispatch(int op, uint32_t control, uint32_t global,
			uint32_t int_in, uint32_t int_out, uint32_t addr_in, uint32_t addr_out);
		objc_dispatch(op, control, global, int_in, int_out, addr_in, addr_out);
		return;
	}
	case 51: {                                        /* form_dial */
		struct grect big = {II(5), II(6), II(7), II(8)};
		if (II(0) == 0)
			dialog_open(big);
		else if (II(0) == 3)
			dialog_close();
		return;
	}
	case 70: {                                        /* graf_rubberbox */
		int x = II(0), y = II(1);
		wait_release();
		int w = mouse_x - x, h = mouse_y - y;
		IO(1, w < II(2) ? II(2) : w);
		IO(2, h < II(3) ? II(3) : h);
		return;
	}
	case 71: {                                        /* graf_dragbox */
		int sx = mouse_x, sy = mouse_y;
		wait_release();
		int nx = II(2) + mouse_x - sx, ny = II(3) + mouse_y - sy;
		struct grect b = {II(4), II(5), II(6), II(7)};
		if (nx < b.x) nx = b.x;
		if (ny < b.y) ny = b.y;
		if (nx + II(0) > b.x + b.w) nx = b.x + b.w - II(0);
		if (ny + II(1) > b.y + b.h) ny = b.y + b.h - II(1);
		IO(1, nx);
		IO(2, ny);
		return;
	}
	case 72: case 73: case 74: return;                /* move/grow/shrink box */
	case 75: {                                        /* graf_watchbox */
		uint32_t t = AI(0);
		int obj = II(1);
		wait_release();
		int x, y;
		objc_offset(t, obj, &x, &y);
		struct grect r = {x, y, (int16_t)mem_r16(OB_W(t, obj)), (int16_t)mem_r16(OB_H(t, obj))};
		IO(0, in_rect(mouse_x, mouse_y, r));
		return;
	}
	case 76: {                                        /* graf_slidebox */
		uint32_t t = AI(0);
		int parent = II(0), obj = II(1), vertical = II(2);
		int px, py, ox, oy;
		objc_offset(t, parent, &px, &py);
		objc_offset(t, obj, &ox, &oy);
		int start = vertical ? mouse_y : mouse_x;
		int opos = vertical ? oy - py : ox - px;
		wait_release();
		int len = vertical ? (int16_t)mem_r16(OB_H(t, parent)) - (int16_t)mem_r16(OB_H(t, obj))
			: (int16_t)mem_r16(OB_W(t, parent)) - (int16_t)mem_r16(OB_W(t, obj));
		int pos = opos + (vertical ? mouse_y : mouse_x) - start;
		IO(0, len > 0 ? (pos < 0 ? 0 : pos > len ? 1000 : pos * 1000 / len) : 0);
		return;
	}
	case 77:                                          /* graf_handle */
		/* the character cell: 8x8 on an ST's colour screen */
		IO(0, 1); IO(1, 8); IO(2, st_screen_size && M.rez != 2 ? 8 : 16);
		IO(3, 16); IO(4, 16);
		return;
	case 78:                                          /* graf_mouse */
		if (II(0) == 256 || II(0) == 257) {           /* M_OFF, M_ON */
			gem_mouse_hide(II(0) == 256, false);
		} else if (II(0) == 255 && AI(0)) {           /* USER_DEF */
			/* A form with nothing in its mask or picture hides it. */
			bool blank = true;
			for (uint32_t i = 0; i < 32; i++)
				if (mem_r16(AI(0) + 10 + 2 * i))
					blank = false;
			gem_mouse_blank(blank);
		} else if (II(0) >= 0 && II(0) <= 7) {
			gem_mouse_blank(false);
		}
		IO(0, 1);
		return;
	case 79:                                          /* graf_mkstate */
		wl_wait(1);
		IO(0, 1); IO(1, mouse_x); IO(2, mouse_y); IO(3, mouse_buttons); IO(4, kbd_state);
		return;
	case 80:                                          /* scrp_read */
		for (size_t i = 0; i <= strlen("C:\\CLIPBRD"); i++)
			mem_w8(AI(0) + (uint32_t)i, (uint8_t)"C:\\CLIPBRD"[i]);
		return;
	case 81: return;                                  /* scrp_write */
	case 100: {                                       /* wind_create */
		IO(0, wind_create((uint16_t)II(0), (struct grect){II(1), II(2), II(3), II(4)}));
		return;
	}
	case 101: {                                       /* wind_open */
		struct gwindow *w = window_by_handle(II(0));
		if (!w || w->open) {
			IO(0, 0);
			return;
		}
		wind_open(w, (struct grect){II(1), II(2), II(3), II(4)});
		return;
	}
	case 102: {                                       /* wind_close */
		struct gwindow *w = window_by_handle(II(0));
		if (w && w->open)
			wind_close(w);
		else
			IO(0, 0);
		return;
	}
	case 103: {                                       /* wind_delete */
		struct gwindow *w = window_by_handle(II(0));
		if (!w) {
			IO(0, 0);
			return;
		}
		if (w->open)
			wind_close(w);
		w->used = false;
		return;
	}
	case 104: wind_get(II(0), II(1)); return;
	case 105: wind_set(II(0), II(1), II(2), II(3), II(4), II(5)); return;
	case 106: {                                       /* wind_find */
		int found = 0;
		struct gwindow *t = top_window();
		if (t && in_rect(II(0), II(1), t->cur))
			found = t->handle;
		for (int i = 0; !found && i < MAX_WINDOWS; i++) {
			struct gwindow *w = &gem_windows[i];
			if (w->used && w->open && !w->dialog && in_rect(II(0), II(1), w->cur))
				found = w->handle;
		}
		IO(0, found);
		return;
	}
	case 107: return;                                 /* wind_update */
	case 108: {                                       /* wind_calc */
		struct grect r;
		calc(II(0), (uint16_t)II(1), (struct grect){II(2), II(3), II(4), II(5)}, &r);
		IO(1, r.x); IO(2, r.y); IO(3, r.w); IO(4, r.h);
		return;
	}
	case 109:                                         /* wind_new */
		for (int i = 0; i < MAX_WINDOWS; i++)
			if (gem_windows[i].used && !gem_windows[i].dialog) {
				if (gem_windows[i].open)
					wind_close(&gem_windows[i]);
				gem_windows[i].used = false;
			}
		return;
	case 120: {                                       /* shel_read */
		char atari[PATH_MAX] = "";
		extern const char *gemrun_program_atari_path(void);
		snprintf(atari, sizeof(atari), "%s", gemrun_program_atari_path());
		for (size_t i = 0; i <= strlen(atari) && i < 128; i++)
			mem_w8(AI(0) + (uint32_t)i, (uint8_t)atari[i]);
		for (uint32_t i = 0; i < 128; i++)
			mem_w8(AI(1) + i, mem_r8(cur_basepage + BP_CMDLIN + i));
		return;
	}
	case 121: IO(0, 1); return;                       /* shel_write */
	case 122: {                                       /* shel_get */
		int n = II(0) < (int)sizeof(shell_buf) ? II(0) : (int)sizeof(shell_buf);
		for (int i = 0; i < n; i++)
			mem_w8(AI(0) + (uint32_t)i, (uint8_t)shell_buf[i]);
		return;
	}
	case 123: {                                       /* shel_put */
		int n = II(0) < (int)sizeof(shell_buf) ? II(0) : (int)sizeof(shell_buf);
		for (int i = 0; i < n; i++)
			shell_buf[i] = (char)mem_r8(AI(0) + (uint32_t)i);
		return;
	}
	case 124: IO(0, shel_find(AI(0))); return;
	case 125: shel_envrn(AI(0), AI(1)); return;
	default:
		tos_log("AES function %d is not supported yet", op);
		IO(0, 0);
		return;
	}
	(void)AO;
	(void)global_addr;
}
