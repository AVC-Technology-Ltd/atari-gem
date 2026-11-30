/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * AES objects, forms, alerts, resources and the file selector. Object
 * trees live in the program's memory, exactly as GEM lays them out; they
 * are drawn with cairo in the desktop's look: crisp outlines, inverted
 * selections, the system font on an 8-pixel grid.
 */
#define _GNU_SOURCE
#include "gem.h"
#include "../machine.h"
#include "../tos.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "m68k.h"

#define CELL_W 8
#define CELL_H 16

bool wl_dialog_close_asked(void);

static int16_t ow(uint32_t a) { return (int16_t)mem_r16(a); }

static uint32_t obj_spec(uint32_t t, int o)
{
	uint32_t s = mem_r32(OB_SPEC(t, o));
	if (mem_r16(OB_FLAGS(t, o)) & INDIRECT)
		s = mem_r32(s);
	return s;
}

void objc_offset(uint32_t t, int obj, int *x, int *y)
{
	/* Walk up: an object's parent is found by following next links until
	 * one points back at a node whose tail is the object we came from. */
	int ax = 0, ay = 0;
	int o = obj;
	for (int guard = 0; guard < 1000; guard++) {
		ax += ow(OB_X(t, o));
		ay += ow(OB_Y(t, o));
		if (o == ROOT)
			break;
		int n = o;
		/* Follow next until we reach the parent (whose tail is n). */
		for (int g2 = 0; g2 < 1000; g2++) {
			int nx = ow(OB_NEXT(t, n));
			if (nx < 0)
				goto done;
			if (ow(OB_TAIL(t, nx)) == n) {
				n = nx;
				break;
			}
			n = nx;
		}
		o = n;
	}
done:
	*x = ax;
	*y = ay;
}

/* ---- drawing ---- */

static void rgb(cairo_t *cr, int index)
{
	double r, g, b;
	vdi_rgb(index, &r, &g, &b);
	cairo_set_source_rgb(cr, r, g, b);
}

static void fill_rect(cairo_t *cr, double x, double y, double w, double h, int color, int pattern)
{
	if (w <= 0 || h <= 0)
		return;
	cairo_save(cr);
	cairo_rectangle(cr, x, y, w, h);
	cairo_clip(cr);
	if (pattern == 0) {
		rgb(cr, 0);
		cairo_paint(cr);
	} else if (pattern == 7) {
		rgb(cr, color);
		cairo_paint(cr);
	} else {
		rgb(cr, 0);
		cairo_paint(cr);
		static const int styles[8] = {0, 1, 2, 3, 4, 5, 6, 8};
		cairo_pattern_t *m = vdi_fill_pattern(2, styles[pattern], 0, 0, 0);
		rgb(cr, color);
		if (m) {
			cairo_mask(cr, m);
			cairo_pattern_destroy(m);
		} else {
			cairo_paint(cr);
		}
	}
	cairo_restore(cr);
}

/* A frame of `thick` pixels: positive inside the box, negative outside. */
static void frame(cairo_t *cr, double x, double y, double w, double h, int thick, int color)
{
	if (!thick)
		return;
	int n = thick < 0 ? -thick : thick;
	rgb(cr, color);
	for (int i = 0; i < n; i++) {
		double d = thick > 0 ? i : -(i + 1);
		cairo_rectangle(cr, x + d + 0.5, y + d + 0.5, w - 2 * d - 1, h - 2 * d - 1);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
	}
}

static void text_in(cairo_t *cr, const uint8_t *s, int n, double x, double y,
	double w, double h, int just, int color, bool small, bool disabled)
{
	int ch = small ? 8 : CELL_H;
	int cw = CELL_W;
	double tw = n * cw;
	double tx = just == 2 ? x + (w - tw) / 2 : just == 1 ? x + w - tw : x;
	double ty = y + (h - ch) / 2;
	double r, g, b;
	vdi_rgb(color, &r, &g, &b);
	if (disabled) {
		r = (r + 1.6) / 2.6;
		g = (g + 1.6) / 2.6;
		b = (b + 1.6) / 2.6;
	}
	text_draw(cr, floor(tx), floor(ty), s, n, ch, r, g, b);
}

static size_t read_text(uint32_t a, uint8_t *out, size_t size)
{
	size_t n = 0;
	if (!a)
		return 0;
	while (n + 1 < size) {
		uint8_t c = mem_r8(a + (uint32_t)n);
		if (!c)
			break;
		out[n++] = c;
	}
	out[n] = 0;
	return n;
}

/* An FTEXT field as shown: the template with '_' filled from the text. */
static size_t ftext(uint32_t ted, uint8_t *out, size_t size, int *cursor_pos, int cursor)
{
	uint8_t text[256], tmpl[256];
	size_t tl = read_text(mem_r32(ted + 0), text, sizeof(text));
	size_t ml = read_text(mem_r32(ted + 4), tmpl, sizeof(tmpl));
	size_t n = 0, ti = 0;
	if (cursor_pos)
		*cursor_pos = -1;
	for (size_t i = 0; i < ml && n + 1 < size; i++) {
		if (tmpl[i] == '_') {
			if (cursor_pos && (int)ti == cursor && *cursor_pos < 0)
				*cursor_pos = (int)n;
			out[n++] = ti < tl ? text[ti] : '_';
			ti++;
		} else {
			out[n++] = tmpl[i];
		}
	}
	if (cursor_pos && *cursor_pos < 0)
		*cursor_pos = (int)n;
	out[n] = 0;
	return n;
}

static void draw_bits(cairo_t *cr, uint32_t data, int wb, int hl, double x, double y, int color)
{
	if (!data || wb <= 0 || hl <= 0 || wb > 256 || hl > 1024)
		return;
	rgb(cr, color);
	for (int yy = 0; yy < hl; yy++)
		for (int xx = 0; xx < wb * 8; xx++)
			if (mem_r8(data + (uint32_t)(yy * wb + xx / 8)) & (0x80 >> (xx & 7)))
				cairo_rectangle(cr, x + xx, y + yy, 1, 1);
	cairo_fill(cr);
}

/* The field being edited, so its cursor is drawn. */
static uint32_t edit_tree;
static int edit_obj = -1, edit_idx;

/* USERDEF (G_PROGDEF) objects met while drawing, for objc_draw to have
 * the program draw them. */
#define MAX_USERDEFS 64
struct userdef { uint32_t t; int obj, x, y, w, h; };
struct userdefs { struct userdef o[MAX_USERDEFS]; int n; };
static struct userdefs *user_list;
static int user_prev_state = -1;     /* objc_change's old state */

static void draw_one(cairo_t *cr, uint32_t t, int o, int x, int y)
{
	int w = ow(OB_W(t, o)), h = ow(OB_H(t, o));
	int type = ow(OB_TYPE(t, o)) & 0xFF;
	uint16_t flags = mem_r16(OB_FLAGS(t, o));
	uint16_t state = mem_r16(OB_STATE(t, o));
	uint32_t spec = obj_spec(t, o);
	bool selected = state & SELECTED, disabled = state & DISABLED;
	bool inverted_done = false;

	/* A dialog's own window frame stands in for its outline and shadow. */
	if (o == ROOT && dialog_win)
		state &= (uint16_t)~(OUTLINED | SHADOWED);
	if (state & OUTLINED) {
		fill_rect(cr, x - 3, y - 3, w + 6, h + 6, 0, 0);
		frame(cr, x - 3, y - 3, w + 6, h + 6, 1, 1);
	}

	switch (type) {
	case G_BOX: case G_IBOX: case G_BOXCHAR: {
		int thick = (int8_t)((spec >> 16) & 0xFF);
		int color = (int)(spec & 0xFFFF);
		int border = (color >> 12) & 15, textc = (color >> 8) & 15;
		int pattern = (color >> 4) & 7, inner = color & 15;
		if (type != G_IBOX)
			fill_rect(cr, x, y, w, h, inner, pattern);
		if (state & SHADOWED) {
			int s = (thick < 0 ? -thick : thick) * 2;
			if (s < 2) s = 2;
			rgb(cr, border);
			cairo_rectangle(cr, x + w, y + s, s, h);
			cairo_rectangle(cr, x + s, y + h, w, s);
			cairo_fill(cr);
		}
		frame(cr, x, y, w, h, thick, border);
		if (type == G_BOXCHAR) {
			uint8_t c = (uint8_t)(spec >> 24);
			text_in(cr, &c, 1, x, y, w, h, 2, textc, false, disabled);
		}
		break;
	}
	case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT: {
		uint32_t ted = spec;
		int font = ow(ted + 12), just = ow(ted + 16), color = ow(ted + 18);
		int thick = ow(ted + 22);
		int border = (color >> 12) & 15, textc = (color >> 8) & 15;
		int pattern = (color >> 4) & 7, inner = color & 15;
		bool opaque = color & 0x80;
		if (type == G_BOXTEXT || type == G_FBOXTEXT || opaque)
			fill_rect(cr, x, y, w, h, inner, type == G_BOXTEXT || type == G_FBOXTEXT ? pattern : 0);
		if (type == G_BOXTEXT || type == G_FBOXTEXT)
			frame(cr, x, y, w, h, thick, border);
		uint8_t s[256];
		size_t n;
		int cur = -1;
		if (type == G_FTEXT || type == G_FBOXTEXT)
			n = ftext(ted, s, sizeof(s), &cur, t == edit_tree && o == edit_obj ? edit_idx : -1);
		else
			n = read_text(mem_r32(ted), s, sizeof(s));
		bool small = font == 5;
		text_in(cr, s, (int)n, x, y, w, h, just, textc, small, disabled);
		if (t == edit_tree && o == edit_obj && cur >= 0) {
			int cw = CELL_W;
			double tw = (double)n * cw;
			double tx = just == 2 ? x + (w - tw) / 2 : just == 1 ? x + w - tw : x;
			rgb(cr, 1);
			cairo_rectangle(cr, floor(tx) + cur * cw, y + (h - CELL_H) / 2 + 1, 1, CELL_H - 2);
			cairo_fill(cr);
		}
		break;
	}
	case G_BUTTON: {
		int thick = 1 + ((flags & EXIT) ? 1 : 0) + ((flags & DEFAULT) ? 1 : 0);
		fill_rect(cr, x, y, w, h, selected ? 1 : 0, selected ? 7 : 0);
		frame(cr, x, y, w, h, -thick, 1);
		uint8_t s[256];
		size_t n = read_text(spec, s, sizeof(s));
		text_in(cr, s, (int)n, x, y, w, h, 2, selected ? 0 : 1, false, disabled);
		inverted_done = true;
		break;
	}
	case G_STRING: case G_TITLE: {
		uint8_t s[256];
		size_t n = read_text(spec, s, sizeof(s));
		text_in(cr, s, (int)n, x, y, w, h, 0, 1, false, disabled);
		break;
	}
	case G_IMAGE: {
		uint32_t bb = spec;
		int color = ow(bb + 12);
		draw_bits(cr, mem_r32(bb), ow(bb + 4), ow(bb + 6), x + ow(bb + 8), y + ow(bb + 10), color);
		break;
	}
	case G_ICON: case G_CICON: {
		uint32_t ib = spec;
		int ichar = ow(ib + 12);
		int fg = (ichar >> 12) & 15, bg = (ichar >> 8) & 15;
		int xi = ow(ib + 18), yi = ow(ib + 20), wi = ow(ib + 22), hi = ow(ib + 24);
		int xt = ow(ib + 26), yt = ow(ib + 28), wt = ow(ib + 30), ht = ow(ib + 32);
		draw_bits(cr, mem_r32(ib + 0), (wi + 7) / 8 + ((wi + 7) / 8 & 1), hi, x + xi, y + yi, selected ? fg : bg);
		draw_bits(cr, mem_r32(ib + 4), (wi + 7) / 8 + ((wi + 7) / 8 & 1), hi, x + xi, y + yi, selected ? bg : fg);
		uint8_t s[64];
		size_t n = read_text(mem_r32(ib + 8), s, sizeof(s));
		if (wt > 0 && ht > 0) {
			fill_rect(cr, x + xt, y + yt, wt, ht, selected ? fg : bg, 7);
			text_draw(cr, x + xt + (wt - (int)n * 6) / 2, y + yt + (ht - 8) / 2, s, (int)n, 8,
				0, 0, 0);
		}
		inverted_done = true;
		break;
	}
	case G_USERDEF:
		/* The program draws it, once the rest is drawn (objc_draw). */
		if (user_list && user_list->n < MAX_USERDEFS) {
			bool seen = false;
			for (int i = 0; i < user_list->n; i++)
				seen |= user_list->o[i].t == t && user_list->o[i].obj == o;
			if (!seen)
				user_list->o[user_list->n++] = (struct userdef){t, o, x, y, w, h};
		}
		inverted_done = true;    /* its routine shows the state itself */
		break;
	default:
		break;
	}

	if (state & CROSSED) {
		rgb(cr, 1);
		cairo_move_to(cr, x + 0.5, y + 0.5);
		cairo_line_to(cr, x + w - 0.5, y + h - 0.5);
		cairo_move_to(cr, x + w - 0.5, y + 0.5);
		cairo_line_to(cr, x + 0.5, y + h - 0.5);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
	}
	if (state & CHECKED) {
		rgb(cr, 1);
		cairo_move_to(cr, x + 2, y + h / 2.0);
		cairo_line_to(cr, x + 5, y + h / 2.0 + 3);
		cairo_line_to(cr, x + 10, y + h / 2.0 - 4);
		cairo_set_line_width(cr, 1.5);
		cairo_stroke(cr);
	}
	if (selected && !inverted_done && type != G_IBOX) {
		cairo_save(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
		cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_rectangle(cr, x, y, w, h);
		cairo_fill(cr);
		cairo_restore(cr);
	}
}

static void draw_tree(cairo_t *cr, uint32_t t, int o, int px, int py, int depth)
{
	if (mem_r16(OB_FLAGS(t, o)) & HIDETREE)
		return;
	int x = px + ow(OB_X(t, o)), y = py + ow(OB_Y(t, o));
	draw_one(cr, t, o, x, y);
	if (depth <= 0)
		return;
	int c = ow(OB_HEAD(t, o));
	for (int guard = 0; c >= 0 && c != o && guard < 2000; guard++) {
		draw_tree(cr, t, c, x, y, depth - 1);
		c = ow(OB_NEXT(t, c));
	}
}

struct drawreq { uint32_t tree; int start, depth, px, py; };

static void draw_req(cairo_t *cr, void *data)
{
	struct drawreq *d = data;
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
	draw_tree(cr, d->tree, d->start, d->px, d->py, d->depth);
}

/* Have the program draw a USERDEF object: its USERBLK holds the routine
 * and a value for it, and the routine gets a PARMBLK on the stack. */
static void draw_userdef(const struct userdef *u, struct grect clip, int prev)
{
	uint32_t blk = obj_spec(u->t, u->obj);
	uint32_t code = blk ? mem_r32(blk) : 0;
	if (!code)
		return;
	int x1 = u->x > clip.x ? u->x : clip.x, y1 = u->y > clip.y ? u->y : clip.y;
	int x2 = u->x + u->w < clip.x + clip.w ? u->x + u->w : clip.x + clip.w;
	int y2 = u->y + u->h < clip.y + clip.h ? u->y + u->h : clip.y + clip.h;
	if (x2 <= x1 || y2 <= y1)
		return;
	int state = mem_r16(OB_STATE(u->t, u->obj));
	uint8_t pb[30];
	int16_t words[11] = {(int16_t)u->obj, (int16_t)(prev >= 0 ? prev : state), (int16_t)state,
		(int16_t)u->x, (int16_t)u->y, (int16_t)u->w, (int16_t)u->h,
		(int16_t)x1, (int16_t)y1, (int16_t)(x2 - x1), (int16_t)(y2 - y1)};
	pb[0] = (uint8_t)(u->t >> 24); pb[1] = (uint8_t)(u->t >> 16);
	pb[2] = (uint8_t)(u->t >> 8); pb[3] = (uint8_t)u->t;
	for (int i = 0; i < 11; i++) {
		pb[4 + 2 * i] = (uint8_t)((uint16_t)words[i] >> 8);
		pb[5 + 2 * i] = (uint8_t)words[i];
	}
	uint32_t parm = mem_r32(blk + 4);
	pb[26] = (uint8_t)(parm >> 24); pb[27] = (uint8_t)(parm >> 16);
	pb[28] = (uint8_t)(parm >> 8); pb[29] = (uint8_t)parm;
	if (M.trace)
		tos_log("USERDEF object %d: calling $%06X", u->obj, code);
	machine_call(code, pb, (int)sizeof(pb));
}

int16_t objc_draw(uint32_t t, int start, int depth, struct grect clip)
{
	int ax, ay;
	objc_offset(t, start, &ax, &ay);
	struct drawreq d = {t, start, depth, ax - ow(OB_X(t, start)), ay - ow(OB_Y(t, start))};
	struct grect area = {ax - 4, ay - 4, ow(OB_W(t, start)) + 12, ow(OB_H(t, start)) + 12};
	struct userdefs found, *outer = user_list;
	found.n = 0;
	user_list = &found;
	draw_to_targets(area, &clip, draw_req, &d);
	user_list = outer;
	int prev = user_prev_state;
	user_prev_state = -1;
	for (int i = 0; i < found.n; i++)
		draw_userdef(&found.o[i], clip, prev);
	return 1;
}

static void redraw_obj(uint32_t t, int o)
{
	int x, y;
	objc_offset(t, o, &x, &y);
	struct grect clip = {x - 4, y - 4, ow(OB_W(t, o)) + 8, ow(OB_H(t, o)) + 8};
	objc_draw(t, o, 8, clip);
}

static int16_t find_in(uint32_t t, int o, int px, int py, int depth, int x, int y)
{
	if (mem_r16(OB_FLAGS(t, o)) & HIDETREE)
		return -1;
	int ox = px + ow(OB_X(t, o)), oy = py + ow(OB_Y(t, o));
	if (x < ox || y < oy || x >= ox + ow(OB_W(t, o)) || y >= oy + ow(OB_H(t, o)))
		return -1;
	int16_t found = (int16_t)o;
	if (depth > 0) {
		int c = ow(OB_HEAD(t, o));
		for (int guard = 0; c >= 0 && c != o && guard < 2000; guard++) {
			int16_t f = find_in(t, c, ox, oy, depth - 1, x, y);
			if (f >= 0)
				found = f;
			c = ow(OB_NEXT(t, c));
		}
	}
	return found;
}

int16_t objc_find(uint32_t t, int start, int depth, int x, int y)
{
	int ax, ay;
	objc_offset(t, start, &ax, &ay);
	return find_in(t, start, ax - ow(OB_X(t, start)), ay - ow(OB_Y(t, start)), depth, x, y);
}

void objc_change(uint32_t t, int obj, struct grect clip, int state, bool redraw)
{
	int prev = mem_r16(OB_STATE(t, obj));
	mem_w16(OB_STATE(t, obj), (uint16_t)state);
	if (redraw) {
		user_prev_state = prev;
		objc_draw(t, obj, 8, clip);
	}
}

static void objc_add(uint32_t t, int parent, int child)
{
	mem_w16(OB_NEXT(t, child), (uint16_t)parent);
	int tail = ow(OB_TAIL(t, parent));
	if (tail < 0) {
		mem_w16(OB_HEAD(t, parent), (uint16_t)child);
	} else {
		mem_w16(OB_NEXT(t, tail), (uint16_t)child);
	}
	mem_w16(OB_TAIL(t, parent), (uint16_t)child);
}

static int parent_of(uint32_t t, int o)
{
	int n = o;
	for (int guard = 0; guard < 2000; guard++) {
		int nx = ow(OB_NEXT(t, n));
		if (nx < 0)
			return -1;
		if (ow(OB_TAIL(t, nx)) == n)
			return nx;
		n = nx;
	}
	return -1;
}

static bool objc_delete(uint32_t t, int o)
{
	int p = parent_of(t, o);
	if (p < 0)
		return false;
	int next = ow(OB_NEXT(t, o));
	if (ow(OB_HEAD(t, p)) == o) {
		if (ow(OB_TAIL(t, p)) == o) {
			mem_w16(OB_HEAD(t, p), NIL);
			mem_w16(OB_TAIL(t, p), NIL);
		} else {
			mem_w16(OB_HEAD(t, p), (uint16_t)next);
		}
		return true;
	}
	int c = ow(OB_HEAD(t, p));
	for (int guard = 0; c >= 0 && c != p && guard < 2000; guard++) {
		if (ow(OB_NEXT(t, c)) == o) {
			mem_w16(OB_NEXT(t, c), (uint16_t)next);
			if (ow(OB_TAIL(t, p)) == o)
				mem_w16(OB_TAIL(t, p), (uint16_t)c);
			return true;
		}
		c = ow(OB_NEXT(t, c));
	}
	return false;
}

static void objc_order(uint32_t t, int o, int pos)
{
	int p = parent_of(t, o);
	if (p < 0 || !objc_delete(t, o))
		return;
	if (pos == -1 || ow(OB_HEAD(t, p)) < 0) {
		objc_add(t, p, o);
		return;
	}
	if (pos == 0) {
		mem_w16(OB_NEXT(t, o), (uint16_t)ow(OB_HEAD(t, p)));
		mem_w16(OB_HEAD(t, p), (uint16_t)o);
		return;
	}
	int c = ow(OB_HEAD(t, p));
	for (int i = 1; i < pos && ow(OB_NEXT(t, c)) != p; i++)
		c = ow(OB_NEXT(t, c));
	mem_w16(OB_NEXT(t, o), (uint16_t)ow(OB_NEXT(t, c)));
	mem_w16(OB_NEXT(t, c), (uint16_t)o);
	if (ow(OB_TAIL(t, p)) == c)
		mem_w16(OB_TAIL(t, p), (uint16_t)o);
}

/* ---- dialogs on screen ---- */

static char app_title[64];

void dialog_open(struct grect r)
{
	if (dialog_win)
		dialog_close();
	if (r.w < 16 || r.h < 16)
		return;
	for (int i = 0; i < MAX_WINDOWS; i++) {
		struct gwindow *w = &gem_windows[i];
		if (w->used)
			continue;
		memset(w, 0, sizeof(*w));
		w->used = true;
		w->open = true;
		w->dialog = true;
		w->cur = r;
		w->work = r;
		if (!app_title[0]) {
			extern const char *gemrun_program_name(void);
			snprintf(app_title, sizeof(app_title), "%s", gemrun_program_name());
			char *dot = strrchr(app_title, '.');
			if (dot && dot != app_title)
				*dot = 0;   /* GEMTEST.PRG shows as GEMTEST */
		}
		snprintf(w->name, sizeof(w->name), "%s", app_title);
		w->backing = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, r.w, r.h);
		cairo_t *cr = cairo_create(w->backing);
		cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_paint(cr);
		cairo_destroy(cr);
		dialog_win = w;
		wl_window_map(w);
		return;
	}
}

void dialog_close(void)
{
	struct gwindow *w = dialog_win;
	if (!w)
		return;
	dialog_win = NULL;
	wl_window_unmap(w);
	if (w->backing)
		cairo_surface_destroy(w->backing);
	memset(w, 0, sizeof(*w));
	wl_flush_windows();
}

void form_center(uint32_t t, struct grect *r)
{
	int w = ow(OB_W(t, ROOT)), h = ow(OB_H(t, ROOT));
	int x = (screen_w - w) / 2;
	int y = MENU_H + (screen_h - MENU_H - h) / 2;
	x &= ~7;
	mem_w16(OB_X(t, ROOT), (uint16_t)x);
	mem_w16(OB_Y(t, ROOT), (uint16_t)y);
	int m = (mem_r16(OB_STATE(t, ROOT)) & (OUTLINED | SHADOWED)) ? 4 : 0;
	*r = (struct grect){x - m, y - m, w + 2 * m, h + 2 * m};
}

/* ---- editing ---- */

static uint32_t ted_of(uint32_t t, int o)
{
	return obj_spec(t, o);
}

static int field_len(uint32_t t, int o)
{
	uint8_t s[256];
	return (int)read_text(mem_r32(ted_of(t, o)), s, sizeof(s));
}

static int field_max(uint32_t t, int o)
{
	uint8_t tm[256];
	read_text(mem_r32(ted_of(t, o) + 4), tm, sizeof(tm));
	int n = 0;
	for (int i = 0; tm[i]; i++)
		if (tm[i] == '_')
			n++;
	int txtlen = ow(ted_of(t, o) + 24) - 1;
	if (txtlen > 0 && txtlen < n)
		n = txtlen;
	return n;
}

static bool valid_char(uint32_t t, int o, int pos, uint8_t *c)
{
	uint8_t v[256];
	size_t n = read_text(mem_r32(ted_of(t, o) + 8), v, sizeof(v));
	uint8_t rule = n ? v[pos < (int)n ? pos : (int)n - 1] : 'X';
	switch (rule) {
	case '9': return isdigit(*c);
	case 'A': if (isalpha(*c) || *c == ' ') { *c = (uint8_t)toupper(*c); return true; } return false;
	case 'a': return isalpha(*c) || *c == ' ';
	case 'N': if (isalnum(*c) || *c == ' ') { *c = (uint8_t)toupper(*c); return true; } return false;
	case 'n': return isalnum(*c) || *c == ' ';
	case 'F': case 'P': case 'p':
		*c = (uint8_t)toupper(*c);
		return isalnum(*c) || strchr("_-!#$%&'()@^`{}~?*", *c) ||
			(rule != 'F' && strchr("\\:.", *c)) || (rule == 'F' && *c == '.');
	case 'x': *c = (uint8_t)toupper(*c); return *c >= ' ';
	default: return *c >= ' ';
	}
}

/* Edit one key in a field; returns the new cursor index. */
static int edit_key(uint32_t t, int o, int idx, uint16_t key)
{
	uint32_t txt = mem_r32(ted_of(t, o));
	int len = field_len(t, o), max = field_max(t, o);
	uint8_t c = (uint8_t)key, scan = (uint8_t)(key >> 8);
	if (idx > len)
		idx = len;
	if (c == 8) {                                /* backspace */
		if (idx > 0) {
			for (int i = idx - 1; i < len; i++)
				mem_w8(txt + (uint32_t)i, mem_r8(txt + (uint32_t)i + 1));
			idx--;
		}
	} else if (scan == 0x53 || c == 0x7F) {      /* delete */
		if (idx < len)
			for (int i = idx; i < len; i++)
				mem_w8(txt + (uint32_t)i, mem_r8(txt + (uint32_t)i + 1));
	} else if (c == 27) {                        /* Esc clears */
		mem_w8(txt, 0);
		idx = 0;
	} else if (scan == 0x4B) {
		if (idx > 0) idx--;
	} else if (scan == 0x4D) {
		if (idx < len) idx++;
	} else if (c >= ' ' && max > 0) {
		/* A full field takes the key in place of its last character, as
		 * GEM does: a field filled in advance ("DDMMYYYY") can be typed
		 * over after Backspace or Esc, or from its end. */
		bool full = len >= max;
		int at = full && idx >= max ? max - 1 : idx;
		if (valid_char(t, o, at, &c)) {
			if (full) {
				for (int i = max - 1; i > at; i--)
					mem_w8(txt + (uint32_t)i, mem_r8(txt + (uint32_t)i - 1));
				mem_w8(txt + (uint32_t)max, 0);
			} else {
				for (int i = len; i >= at; i--)
					mem_w8(txt + (uint32_t)i + 1, mem_r8(txt + (uint32_t)i));
			}
			mem_w8(txt + (uint32_t)at, c);
			idx = at + 1;
		}
	}
	return idx;
}

static int next_editable(uint32_t t, int from, int dir)
{
	int n = 0;
	while (!(mem_r16(OB_FLAGS(t, n)) & LASTOB) && n < 2000)
		n++;
	n++;
	for (int i = 1; i <= n; i++) {
		int o = ((from + dir * i) % n + n) % n;
		uint16_t f = mem_r16(OB_FLAGS(t, o));
		if ((f & EDITABLE) && !(mem_r16(OB_STATE(t, o)) & DISABLED) && !(f & HIDETREE))
			return o;
	}
	return -1;
}

static int find_flag(uint32_t t, uint16_t flag)
{
	for (int o = 0; o < 2000; o++) {
		uint16_t f = mem_r16(OB_FLAGS(t, o));
		if ((f & flag) && !(f & HIDETREE))
			return o;
		if (f & LASTOB)
			break;
	}
	return -1;
}

static int find_cancel(uint32_t t)
{
	for (int o = 0; o < 2000; o++) {
		uint16_t f = mem_r16(OB_FLAGS(t, o));
		if ((f & EXIT) && (ow(OB_TYPE(t, o)) & 0xFF) == G_BUTTON) {
			char s[64];
			mem_strcpy_from(s, sizeof(s), obj_spec(t, o));
			if (strcasestr(s, "cancel") || strcasestr(s, "abbruch") ||
					strcasestr(s, "annul") || strcasestr(s, "no"))
				return o;
		}
		if (f & LASTOB)
			break;
	}
	return find_flag(t, DEFAULT);
}

static void select_radio(uint32_t t, int o)
{
	int p = parent_of(t, o);
	if (p < 0)
		return;
	int c = ow(OB_HEAD(t, p));
	for (int guard = 0; c >= 0 && c != p && guard < 2000; guard++) {
		if (c != o && (mem_r16(OB_FLAGS(t, c)) & RBUTTON) &&
				(mem_r16(OB_STATE(t, c)) & SELECTED)) {
			mem_w16(OB_STATE(t, c), mem_r16(OB_STATE(t, c)) & ~SELECTED);
			redraw_obj(t, c);
		}
		c = ow(OB_NEXT(t, c));
	}
}

/* What a click on `o` does; returns the object if the form should end. */
static int click(uint32_t t, int o, int clicks, int *edit, int *idx)
{
	uint16_t f = mem_r16(OB_FLAGS(t, o)), st = mem_r16(OB_STATE(t, o));
	if (st & DISABLED)
		return -1;
	if (f & EDITABLE) {
		int old = *edit;
		*edit = o;
		*idx = field_len(t, o);
		edit_tree = t; edit_obj = o; edit_idx = *idx;
		if (old >= 0 && old != o)
			redraw_obj(t, old);
		redraw_obj(t, o);
	}
	if (!(f & (SELECTABLE | EXIT | TOUCHEXIT)))
		return -1;
	if (f & RBUTTON) {
		select_radio(t, o);
		mem_w16(OB_STATE(t, o), st | SELECTED);
	} else if (f & SELECTABLE) {
		mem_w16(OB_STATE(t, o), st ^ SELECTED);
	}
	redraw_obj(t, o);
	wl_flush_windows();
	if (f & TOUCHEXIT)
		return o | (clicks > 1 ? 0x8000 : 0);
	if (f & EXIT) {
		while (mouse_buttons && M.running)
			wl_wait(20);
		while (gem_peek(GEV_BUTTON, NULL, true))
			;
		int x, y;
		objc_offset(t, o, &x, &y);
		bool inside = mouse_x >= x && mouse_y >= y && mouse_x < x + ow(OB_W(t, o)) &&
			mouse_y < y + ow(OB_H(t, o));
		if (inside)
			return o | (clicks > 1 ? 0x8000 : 0);
		mem_w16(OB_STATE(t, o), st);
		redraw_obj(t, o);
	}
	return -1;
}

int16_t form_do(uint32_t t, int start)
{
	bool auto_dialog = false;
	if (!dialog_win) {
		struct grect r;
		int x, y;
		objc_offset(t, ROOT, &x, &y);
		r = (struct grect){x - 4, y - 4, ow(OB_W(t, ROOT)) + 8, ow(OB_H(t, ROOT)) + 8};
		dialog_open(r);
		objc_draw(t, ROOT, 8, r);
		auto_dialog = true;
	}
	int edit = start > 0 ? start : -1;
	if (edit < 0 && start == 0)
		edit = -1;
	if (edit >= 0 && !(mem_r16(OB_FLAGS(t, edit)) & EDITABLE))
		edit = next_editable(t, edit, 1);
	int idx = edit >= 0 ? field_len(t, edit) : 0;
	edit_tree = t; edit_obj = edit; edit_idx = idx;
	if (edit >= 0)
		redraw_obj(t, edit);
	int result = -1;
	while (result < 0 && M.running) {
		wl_flush_windows();
		struct gem_ev e;
		if (wl_dialog_close_asked()) {
			result = find_cancel(t);
			if (result < 0)
				result = 0;
			break;
		}
		if (gem_peek(GEV_BUTTON, &e, true)) {
			if (!(e.buttons & 1))
				continue;
			int o = objc_find(t, ROOT, 8, e.x, e.y);
			if (o >= 0)
				result = click(t, o, e.clicks, &edit, &idx);
			continue;
		}
		if (gem_peek(GEV_KEY, &e, true)) {
			uint8_t c = (uint8_t)e.key, scan = (uint8_t)(e.key >> 8);
			if (c == '\r' || scan == 0x72) {
				int d = find_flag(t, DEFAULT);
				if (d >= 0) {
					mem_w16(OB_STATE(t, d), mem_r16(OB_STATE(t, d)) | SELECTED);
					redraw_obj(t, d);
					result = d;
				}
				continue;
			}
			if (c == '\t' || scan == 0x50 || scan == 0x48) {
				int dir = (scan == 0x48 || (c == '\t' && (e.kstate & 3))) ? -1 : 1;
				int n = next_editable(t, edit >= 0 ? edit : 0, dir);
				if (n >= 0) {
					int old = edit;
					edit = n;
					idx = field_len(t, n);
					edit_obj = edit; edit_idx = idx;
					if (old >= 0)
						redraw_obj(t, old);
					redraw_obj(t, n);
				}
				continue;
			}
			if (scan == 0x61) {                    /* Undo: cancel */
				int cn = find_cancel(t);
				if (cn >= 0) {
					result = cn;
					continue;
				}
			}
			if (edit >= 0) {
				idx = edit_key(t, edit, idx, e.key);
				edit_idx = idx;
				redraw_obj(t, edit);
			}
			continue;
		}
		wl_wait(-1);
	}
	edit_obj = -1;
	if (edit >= 0)
		redraw_obj(t, edit);
	if (auto_dialog)
		dialog_close();
	return (int16_t)result;
}

/* ---- alerts ---- */

static void draw_alert_icon(cairo_t *cr, int icon, double x, double y)
{
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_DEFAULT);
	cairo_set_line_width(cr, 2);
	cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
	if (icon == 1) {          /* note: triangle with ! */
		cairo_move_to(cr, x + 16, y + 2);
		cairo_line_to(cr, x + 31, y + 29);
		cairo_line_to(cr, x + 1, y + 29);
		cairo_close_path(cr);
		cairo_stroke(cr);
		cairo_rectangle(cr, x + 15, y + 11, 2, 10);
		cairo_rectangle(cr, x + 15, y + 23, 2, 2);
		cairo_fill(cr);
	} else if (icon == 2) {   /* wait: circle with ? */
		cairo_arc(cr, x + 16, y + 16, 14, 0, 2 * M_PI);
		cairo_stroke(cr);
		cairo_arc(cr, x + 16, y + 12, 5, M_PI, M_PI * 2.3);
		cairo_line_to(cr, x + 16, y + 20);
		cairo_stroke(cr);
		cairo_rectangle(cr, x + 15, y + 23, 2, 2);
		cairo_fill(cr);
	} else if (icon == 3) {   /* stop: octagon */
		for (int i = 0; i < 8; i++) {
			double a = M_PI / 8 + i * M_PI / 4;
			double px = x + 16 + 15 * cos(a), py = y + 16 + 15 * sin(a);
			if (i == 0) cairo_move_to(cr, px, py); else cairo_line_to(cr, px, py);
		}
		cairo_close_path(cr);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_rectangle(cr, x + 6, y + 14, 20, 4);
		cairo_fill(cr);
	}
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
}

/*
 * A bomb as an ST drew them when a program crashed: a round black bomb,
 * its cap and a lit fuse. size is the bomb's width.
 */
static void draw_bomb(cairo_t *cr, double x, double y, double size)
{
	double k = size / 28.0, cx = x + 12 * k, cy = y + 17 * k, rad = 10 * k;
	cairo_save(cr);
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_DEFAULT);
	cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
	cairo_arc(cr, cx, cy, rad, 0, 2 * M_PI);
	cairo_fill(cr);
	/* the cap, turned up and to the right */
	cairo_save(cr);
	cairo_translate(cr, cx + 7.5 * k, cy - 7.5 * k);
	cairo_rotate(cr, M_PI / 4);
	cairo_rectangle(cr, -3.5 * k, -3 * k, 7 * k, 5 * k);
	cairo_fill(cr);
	cairo_restore(cr);
	/* a shine */
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_set_line_width(cr, 1.6 * k);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_arc(cr, cx, cy, rad * 0.62, M_PI * 1.08, M_PI * 1.42);
	cairo_stroke(cr);
	/* the fuse */
	cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
	cairo_set_line_width(cr, 1.4 * k);
	cairo_move_to(cr, cx + 10 * k, cy - 10 * k);
	cairo_curve_to(cr, cx + 12 * k, cy - 14 * k, cx + 15 * k, cy - 13 * k, cx + 15.5 * k, cy - 15.5 * k);
	cairo_stroke(cr);
	/* the spark */
	double sx = cx + 15.5 * k, sy = cy - 15.5 * k;
	cairo_set_source_rgb(cr, 0.93, 0.45, 0.1);
	cairo_set_line_width(cr, 1.2 * k);
	for (int i = 0; i < 8; i++) {
		double a = i * M_PI / 4, r0 = 1.2 * k, r1 = (i & 1 ? 2.6 : 3.8) * k;
		cairo_move_to(cr, sx + r0 * cos(a), sy + r0 * sin(a));
		cairo_line_to(cr, sx + r1 * cos(a), sy + r1 * sin(a));
	}
	cairo_stroke(cr);
	cairo_restore(cr);
}

/* Set before form_alert to show that many bombs under its text (a crash). */
int alert_bombs;

#define BOMB_W 28
#define BOMB_GAP 6

struct alert {
	int icon, def, nlines, nbuttons, bombs;
	char lines[5][64];
	char buttons[3][32];
	struct grect btn[3];
	int pressed;
	int w, h;
};

static void parse_part(const char **p, char out[][64], int max, int len, int *n)
{
	*n = 0;
	if (**p != '[')
		return;
	(*p)++;
	char cur[256];
	int ci = 0;
	while (**p && **p != ']') {
		if (**p == '|') {
			cur[ci] = 0;
			if (*n < max)
				snprintf(out[(*n)++], (size_t)len, "%s", cur);
			ci = 0;
		} else if (ci < 255) {
			cur[ci++] = **p;
		}
		(*p)++;
	}
	cur[ci] = 0;
	if (*n < max)
		snprintf(out[(*n)++], (size_t)len, "%s", cur);
	if (**p == ']')
		(*p)++;
}

static void draw_alert(cairo_t *cr, void *data)
{
	struct alert *a = data;
	struct grect r = dialog_win->cur;
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	if (a->icon)
		draw_alert_icon(cr, a->icon, r.x + 16, r.y + 16);
	int tx = r.x + (a->icon ? 64 : 16);
	for (int i = 0; i < a->nlines; i++)
		text_draw(cr, tx, r.y + 16 + i * CELL_H, (const uint8_t *)a->lines[i],
			(int)strlen(a->lines[i]), CELL_H, 0.08, 0.08, 0.1);
	for (int i = 0; i < a->bombs; i++)
		draw_bomb(cr, tx + i * (BOMB_W + BOMB_GAP),
			r.y + 16 + (a->nlines < 2 && a->icon ? 2 : a->nlines) * CELL_H + 8, BOMB_W);
	for (int i = 0; i < a->nbuttons; i++) {
		struct grect b = a->btn[i];
		bool sel = a->pressed == i;
		cairo_rectangle(cr, b.x, b.y, b.w, b.h);
		if (sel)
			cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
		else
			cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_fill(cr);
		int thick = i + 1 == a->def ? 3 : 1;
		frame(cr, b.x, b.y, b.w, b.h, -thick, 1);
		int n = (int)strlen(a->buttons[i]);
		double c = sel ? 1 : 0.08;
		text_draw(cr, b.x + (b.w - n * CELL_W) / 2, b.y + (b.h - CELL_H) / 2,
			(const uint8_t *)a->buttons[i], n, CELL_H, c, c, c);
	}
}

static void trim_spaces(char *s)
{
	char *p = s;
	while (*p == ' ')
		p++;
	memmove(s, p, strlen(p) + 1);
	size_t n = strlen(s);
	while (n && s[n - 1] == ' ')
		s[--n] = 0;
}

int16_t form_alert(int def, const char *spec)
{
	struct alert a;
	memset(&a, 0, sizeof(a));
	a.def = def;
	a.pressed = -1;
	a.bombs = alert_bombs < 0 ? 0 : alert_bombs > 12 ? 12 : alert_bombs;
	alert_bombs = 0;
	const char *p = spec;
	if (p[0] == '[' && isdigit((unsigned char)p[1])) {
		a.icon = p[1] - '0';
		p = strchr(p, ']');
		p = p ? p + 1 : spec;
	}
	parse_part(&p, a.lines, 5, 64, &a.nlines);
	char btn[3][64];
	parse_part(&p, btn, 3, 64, &a.nbuttons);
	for (int i = 0; i < a.nbuttons; i++) {
		trim_spaces(btn[i]);
		snprintf(a.buttons[i], sizeof(a.buttons[i]), "%s", btn[i]);
	}
	if (a.nbuttons == 0) {
		snprintf(a.buttons[0], sizeof(a.buttons[0]), "OK");
		a.nbuttons = 1;
	}
	int textw = 0;
	for (int i = 0; i < a.nlines; i++)
		if ((int)strlen(a.lines[i]) * CELL_W > textw)
			textw = (int)strlen(a.lines[i]) * CELL_W;
	int bw = 0;
	for (int i = 0; i < a.nbuttons; i++)
		if ((int)strlen(a.buttons[i]) * CELL_W + 24 > bw)
			bw = (int)strlen(a.buttons[i]) * CELL_W + 24;
	int buttons_w = a.nbuttons * bw + (a.nbuttons - 1) * 16;
	int bombs_w = a.bombs * (BOMB_W + BOMB_GAP) - BOMB_GAP;
	if (bombs_w > textw)
		textw = bombs_w;
	int w = (a.icon ? 64 : 16) + textw + 24;
	if (buttons_w + 32 > w)
		w = buttons_w + 32;
	if (w < 280)
		w = 280;   /* room for the title bar */
	int lines_h = a.nlines * CELL_H;
	if (a.icon && lines_h < 32)
		lines_h = 32;
	if (a.bombs)
		lines_h = (a.nlines < 2 && a.icon ? 2 : a.nlines) * CELL_H + 8 + BOMB_W + 4;
	int h = 16 + lines_h + 20 + 24 + 16;
	struct grect r = {(screen_w - w) / 2, MENU_H + (screen_h - MENU_H - h) / 3, w, h};
	for (int i = 0; i < a.nbuttons; i++)
		a.btn[i] = (struct grect){r.x + w - 16 - buttons_w + i * (bw + 16),
			r.y + h - 16 - 24, bw, 24};

	struct gwindow *saved = dialog_win;
	dialog_win = NULL;
	dialog_open(r);
	if (!dialog_win) {
		dialog_win = saved;
		return (int16_t)(def > 0 ? def : 1);
	}
	draw_to_targets(r, NULL, draw_alert, &a);
	int result = 0;
	(void)wl_dialog_close_asked();    /* forget a close meant for another */
	while (!result && M.running) {
		wl_flush_windows();
		struct gem_ev e;
		if (wl_dialog_close_asked()) {
			result = a.nbuttons;
			break;
		}
		if (gem_peek(GEV_BUTTON, &e, true)) {
			if (!(e.buttons & 1))
				continue;
			for (int i = 0; i < a.nbuttons; i++) {
				struct grect b = a.btn[i];
				if (e.x >= b.x && e.y >= b.y && e.x < b.x + b.w && e.y < b.y + b.h) {
					a.pressed = i;
					draw_to_targets(r, NULL, draw_alert, &a);
					wl_flush_windows();
					while (mouse_buttons && M.running)
						wl_wait(20);
					while (gem_peek(GEV_BUTTON, NULL, true))
						;
					if (mouse_x >= b.x && mouse_y >= b.y && mouse_x < b.x + b.w &&
							mouse_y < b.y + b.h)
						result = i + 1;
					a.pressed = -1;
					draw_to_targets(r, NULL, draw_alert, &a);
				}
			}
			continue;
		}
		if (gem_peek(GEV_KEY, &e, true)) {
			uint8_t c = (uint8_t)e.key;
			if ((c == '\r' || (e.key >> 8) == 0x72) && def > 0)
				result = def;
			else if (c == 27 || (e.key >> 8) == 0x61)
				result = a.nbuttons;
			else
				for (int i = 0; i < a.nbuttons; i++)
					if (toupper(c) == toupper((unsigned char)a.buttons[i][0]))
						result = i + 1;
			continue;
		}
		wl_wait(-1);
	}
	dialog_close();
	dialog_win = saved;
	return (int16_t)result;
}

static int16_t form_error(int code)
{
	const char *msg;
	switch (code) {
	case 2: case 3: case 18:
		msg = "[1][This program cannot find|the folder or file you|asked for.][ Cancel ]";
		break;
	case 4: msg = "[1][There are too many files|open.][ Cancel ]"; break;
	case 5: msg = "[1][This file is read-only, or|the folder is in use.][ Cancel ]"; break;
	case 8: case 10: case 11:
		msg = "[1][There is not enough memory|for this.][ Cancel ]";
		break;
	case 15: msg = "[1][That drive does not exist.][ Cancel ]"; break;
	default: msg = "[1][TOS error.][ Cancel ]"; break;
	}
	return form_alert(1, msg);
}

/* ---- resources ---- */

static uint32_t rsc_base, rsc_size;

static uint32_t rsc_word(int off) { return mem_r16(rsc_base + (uint32_t)off); }
static int32_t rsrc_gaddr_in(int type, int index, uint32_t b);

void rsrc_obfix(uint32_t t, int o)
{
	uint32_t f[4] = {OB_X(t, o), OB_Y(t, o), OB_W(t, o), OB_H(t, o)};
	for (int i = 0; i < 4; i++) {
		uint16_t v = mem_r16(f[i]);
		int lo = v & 0xFF, hi = (int8_t)(v >> 8);
		int cell = (i & 1) ? CELL_H : CELL_W;
		int r = lo * cell + hi;
		if (i == 2 && lo == 80)
			r = screen_w;
		mem_w16(f[i], (uint16_t)r);
	}
}

static void relocate(uint32_t a)
{
	uint32_t v = mem_r32(a);
	mem_w32(a, v + rsc_base);
}

int16_t rsrc_load(const char *name, uint32_t global)
{
	char host[PATH_MAX];
	if (path_to_host(name, host, sizeof(host), true) != 0) {
		/* Also look beside the program, as the desktop starts it there. */
		extern const char *gemrun_program_dir(void);
		const char *base = strrchr(name, '\\');
		base = base ? base + 1 : name;
		char try[PATH_MAX];
		snprintf(try, sizeof(try), "%s/%s", gemrun_program_dir(), base);
		struct stat st;
		if (stat(try, &st) != 0) {
			DIR *d = opendir(gemrun_program_dir());
			bool found = false;
			struct dirent *de;
			while (d && (de = readdir(d)))
				if (strcasecmp(de->d_name, base) == 0) {
					snprintf(try, sizeof(try), "%s/%s", gemrun_program_dir(), de->d_name);
					found = true;
					break;
				}
			if (d)
				closedir(d);
			if (!found) {
				tos_log("cannot find the resource file %s", name);
				return 0;
			}
		}
		snprintf(host, sizeof(host), "%s", try);
	}
	FILE *f = fopen(host, "rb");
	if (!f)
		return 0;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (size < 36 || size > 1024 * 1024) {
		fclose(f);
		return 0;
	}
	uint32_t base = mem_alloc((uint32_t)size, cur_basepage);
	uint8_t *dst = mem_ptr(base, (uint32_t)size);
	if (!base || !dst || fread(dst, 1, (size_t)size, f) != (size_t)size) {
		fclose(f);
		if (base)
			mem_free_block(base);
		return 0;
	}
	fclose(f);
	rsc_base = base;
	rsc_size = (uint32_t)size;

	uint32_t obj = rsc_word(2), ted = rsc_word(4), ib = rsc_word(6), bb = rsc_word(8);
	uint32_t frstr = rsc_word(10), frimg = rsc_word(16), trindex = rsc_word(18);
	int nobs = (int)rsc_word(20), ntree = (int)rsc_word(22), nted = (int)rsc_word(24);
	int nib = (int)rsc_word(26), nbb = (int)rsc_word(28), nstring = (int)rsc_word(30);
	int nimages = (int)rsc_word(32);

	for (int i = 0; i < nted; i++)
		for (int k = 0; k < 3; k++)
			relocate(base + ted + 28u * (uint32_t)i + 4u * (uint32_t)k);
	/* Resource editors mark an empty text field with a leading '@'. */
	for (int i = 0; i < nted; i++) {
		uint32_t p = mem_r32(base + ted + 28u * (uint32_t)i);
		if (p && mem_r8(p) == '@')
			mem_w8(p, 0);
	}
	for (int i = 0; i < nib; i++)
		for (int k = 0; k < 3; k++)
			relocate(base + ib + 34u * (uint32_t)i + 4u * (uint32_t)k);
	for (int i = 0; i < nbb; i++)
		relocate(base + bb + 14u * (uint32_t)i);
	for (int i = 0; i < nstring; i++)
		relocate(base + frstr + 4u * (uint32_t)i);
	for (int i = 0; i < nimages; i++)
		relocate(base + frimg + 4u * (uint32_t)i);
	for (int i = 0; i < ntree; i++)
		relocate(base + trindex + 4u * (uint32_t)i);
	uint32_t objs = base + obj;
	for (int i = 0; i < nobs; i++) {
		int type = ow(OB_TYPE(objs, i)) & 0xFF;
		switch (type) {
		case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT: case G_IMAGE:
		case G_ICON: case G_BUTTON: case G_STRING: case G_TITLE:
			relocate(OB_SPEC(objs, i));
			break;
		default:
			break;
		}
		rsrc_obfix(objs, i);
	}
	if (global) {
		mem_w32(global + 10, base + trindex);  /* ap_ptree */
		mem_w32(global + 14, base);            /* ap_pmem */
		mem_w16(global + 18, (uint16_t)size);  /* ap_lmem */
	}
	if (M.trace)
		tos_log("loaded %s: %d trees, %d objects", host, ntree, nobs);
	return 1;
}

/*
 * As in GEM's own AES, trees come from the table that ap_ptree (global[5])
 * points to, and the rest from the resource that ap_pmem (global[7])
 * points to. Programs with their resource built in (Ultimate Virus Killer
 * among them) never call rsrc_load: they fill those in themselves.
 */
int32_t rsrc_gaddr(int type, int index, uint32_t global)
{
	if (type == 0 && global) {                                                 /* R_TREE */
		uint32_t trees = mem_r32(global + 10);
		if (trees)
			return (int32_t)mem_r32(trees + 4u * (uint32_t)index);
	}
	uint32_t b = rsc_base;
	if (!b && global)
		b = mem_r32(global + 14);
	if (!b || !mem_ptr(b, 36))
		return 0;
	uint32_t saved = rsc_base;
	rsc_base = b;              /* for rsc_word */
	int32_t r = rsrc_gaddr_in(type, index, b);
	rsc_base = saved;
	return r;
}

static int32_t rsrc_gaddr_in(int type, int index, uint32_t b)
{
	switch (type) {
	case 0: return (int32_t)mem_r32(b + rsc_word(18) + 4u * (uint32_t)index);   /* R_TREE */
	case 1: return (int32_t)(b + rsc_word(2) + 24u * (uint32_t)index);          /* R_OBJECT */
	case 2: return (int32_t)(b + rsc_word(4) + 28u * (uint32_t)index);          /* R_TEDINFO */
	case 3: return (int32_t)(b + rsc_word(6) + 34u * (uint32_t)index);          /* R_ICONBLK */
	case 4: return (int32_t)(b + rsc_word(8) + 14u * (uint32_t)index);          /* R_BITBLK */
	case 5: return (int32_t)mem_r32(b + rsc_word(10) + 4u * (uint32_t)index);   /* R_STRING */
	case 6: return (int32_t)mem_r32(b + rsc_word(16) + 4u * (uint32_t)index);   /* R_IMAGEDATA */
	case 7: return (int32_t)mem_r32(b + rsc_word(2) + 24u * (uint32_t)index + 12); /* R_OBSPEC */
	case 8: case 9: case 10:                                                    /* TE_P* */
		return (int32_t)mem_r32(b + rsc_word(4) + 28u * (uint32_t)index + 4u * (uint32_t)(type - 8));
	case 11: case 12: case 13:                                                  /* IB_P* */
		return (int32_t)mem_r32(b + rsc_word(6) + 34u * (uint32_t)index + 4u * (uint32_t)(type - 11));
	case 14: return (int32_t)mem_r32(b + rsc_word(8) + 14u * (uint32_t)index);  /* BI_PDATA */
	case 15: return (int32_t)(b + rsc_word(10) + 4u * (uint32_t)index);         /* R_FRSTR */
	case 16: return (int32_t)(b + rsc_word(16) + 4u * (uint32_t)index);         /* R_FRIMG */
	default: return 0;
	}
}

/* ---- file selector ---- */

/*
 * fsel_input and fsel_exinput. A larger selector than TOS's, in the
 * desktop's style: the drives down the left (each with the name of the
 * folder or disk behind it), the folder's files with sizes and dates, a
 * scroll bar that drags and follows the wheel, the folder and its pattern
 * as a field to edit, and the keyboard for everything.
 */
#define FS_ROWS 15
#define FS_MAX 1024
#define FS_ROW_H 20

struct fs_item {
	char name[16];
	bool dir, prog;
	uint32_t size;
	time_t mtime;
};

enum { FS_FIELD_FILE, FS_FIELD_PATH };

struct fsel {
	char dir[PATH_MAX];      /* Atari folder, ending in a backslash */
	char pattern[32];
	char file[64];
	char path_edit[PATH_MAX];
	int focus;               /* which field takes typing */
	char title[64];
	struct fs_item *items;
	int n, top, sel;
	int drives[MAX_DRIVES], ndrives;
	char drive_name[MAX_DRIVES][24];
	struct grect r, list, bar, ok, cancel, up, field, pathf, drv;
	int pressed;             /* 0 OK, 1 Cancel, 2 parent */
};

static char fs_last_dir[PATH_MAX];  /* where the last selector was */

static bool fs_is_prog(const char *name)
{
	const char *dot = strrchr(name, '.');
	return dot && (strcasecmp(dot, ".PRG") == 0 || strcasecmp(dot, ".APP") == 0 ||
		strcasecmp(dot, ".TOS") == 0 || strcasecmp(dot, ".TTP") == 0 ||
		strcasecmp(dot, ".GTP") == 0 || strcasecmp(dot, ".ACC") == 0);
}

static int fs_cmp(const void *a, const void *b)
{
	const struct fs_item *x = a, *y = b;
	if (x->dir != y->dir)
		return x->dir ? -1 : 1;
	return strcmp(x->name, y->name);
}

static void fs_scan(struct fsel *fs)
{
	fs->n = 0;
	fs->top = 0;
	fs->sel = -1;
	snprintf(fs->path_edit, sizeof(fs->path_edit), "%s%s", fs->dir, fs->pattern);
	char host[PATH_MAX];
	if (path_to_host(fs->dir, host, sizeof(host), true) != 0)
		return;
	DIR *d = opendir(host);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d)) && fs->n < FS_MAX) {
		if (de->d_name[0] == '.' || !tos_fits_83(de->d_name))
			continue;
		char p[PATH_MAX + 260];
		snprintf(p, sizeof(p), "%s/%s", host, de->d_name);
		struct stat st;
		if (stat(p, &st) != 0)
			continue;
		bool dir = S_ISDIR(st.st_mode);
		if (!dir && !tos_wild_match(fs->pattern, de->d_name))
			continue;
		struct fs_item *it = &fs->items[fs->n++];
		snprintf(it->name, sizeof(it->name), "%s", de->d_name);
		for (char *c = it->name; *c; c++)
			*c = (char)toupper((unsigned char)*c);
		it->dir = dir;
		it->prog = !dir && fs_is_prog(it->name);
		it->size = st.st_size > 0xFFFFFFFF ? 0xFFFFFFFF : (uint32_t)st.st_size;
		it->mtime = st.st_mtime;
	}
	closedir(d);
	qsort(fs->items, (size_t)fs->n, sizeof(fs->items[0]), fs_cmp);
	/* the file named in the field, if it is here */
	for (int i = 0; i < fs->n; i++)
		if (!fs->items[i].dir && strcmp(fs->items[i].name, fs->file) == 0)
			fs->sel = i;
	if (fs->sel >= FS_ROWS)
		fs->top = fs->sel - FS_ROWS / 2;
}

static void fs_drives(struct fsel *fs)
{
	uint32_t bits = drive_bits();
	fs->ndrives = 0;
	for (int d = 0; d < MAX_DRIVES; d++) {
		if (!(bits & (1u << d)))
			continue;
		const char *host = drive_host(d);
		const char *base = host ? strrchr(host, '/') : NULL;
		base = base && base[1] ? base + 1 : host ? host : "";
		snprintf(fs->drive_name[fs->ndrives], sizeof(fs->drive_name[0]), "%.12s", base);
		fs->drives[fs->ndrives++] = d;
	}
}

static void fs_text(cairo_t *cr, int x, int y, const char *s, double c)
{
	text_draw(cr, x, y, (const uint8_t *)s, (int)strlen(s), CELL_H, c, c, c * 1.1 > 1 ? 1 : c * 1.1);
}

/* Small pictures, like the desktop's own, for a folder, a program and a file. */
static void fs_icon(cairo_t *cr, double x, double y, int kind, bool inverse)
{
	double ink = inverse ? 1 : 0.1, paper = inverse ? 0.1 : 1;
	cairo_save(cr);
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_DEFAULT);
	cairo_set_line_width(cr, 1.2);
	if (kind == 0) {             /* folder */
		cairo_move_to(cr, x + 1.5, y + 4.5);
		cairo_line_to(cr, x + 6, y + 4.5);
		cairo_line_to(cr, x + 7.5, y + 6);
		cairo_line_to(cr, x + 14.5, y + 6);
		cairo_line_to(cr, x + 14.5, y + 13.5);
		cairo_line_to(cr, x + 1.5, y + 13.5);
		cairo_close_path(cr);
		cairo_set_source_rgb(cr, paper, paper, paper);
		cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, ink, ink, ink);
		cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.18, 0.55, 0.38);
		cairo_rectangle(cr, x + 3, y + 7.5, 3, 1.4);
		cairo_fill(cr);
	} else if (kind == 1) {      /* program: a window with a bar */
		cairo_rectangle(cr, x + 1.5, y + 2.5, 13, 11);
		cairo_set_source_rgb(cr, paper, paper, paper);
		cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, ink, ink, ink);
		cairo_stroke(cr);
		cairo_rectangle(cr, x + 1.5, y + 2.5, 13, 2.5);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.18, 0.55, 0.38);
		cairo_rectangle(cr, x + 3.5, y + 7, 4, 4);
		cairo_fill(cr);
	} else {                     /* file: a page with a folded corner */
		cairo_move_to(cr, x + 3.5, y + 1.5);
		cairo_line_to(cr, x + 9.5, y + 1.5);
		cairo_line_to(cr, x + 12.5, y + 4.5);
		cairo_line_to(cr, x + 12.5, y + 14.5);
		cairo_line_to(cr, x + 3.5, y + 14.5);
		cairo_close_path(cr);
		cairo_set_source_rgb(cr, paper, paper, paper);
		cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, ink, ink, ink);
		cairo_stroke(cr);
		cairo_move_to(cr, x + 9.5, y + 1.5);
		cairo_line_to(cr, x + 9.5, y + 4.5);
		cairo_line_to(cr, x + 12.5, y + 4.5);
		cairo_stroke(cr);
	}
	cairo_restore(cr);
}

static void fs_size(char *out, size_t n, uint32_t size)
{
	if (size < 1024)
		snprintf(out, n, "%u B", size);
	else if (size < 10 * 1024 * 1024)
		snprintf(out, n, "%u KB", (size + 1023) / 1024);
	else
		snprintf(out, n, "%u MB", (size + 512 * 1024) / (1024 * 1024));
}

/* the scroll bar's thumb: top and height */
static void fs_thumb(const struct fsel *fs, int *ty, int *th)
{
	struct grect b = fs->bar;
	int track = b.h - 4;
	if (fs->n <= FS_ROWS) {
		*ty = b.y + 2;
		*th = track;
		return;
	}
	*th = track * FS_ROWS / fs->n;
	if (*th < 20)
		*th = 20;
	*ty = b.y + 2 + (track - *th) * fs->top / (fs->n - FS_ROWS);
}

static void fs_field(cairo_t *cr, struct grect f, const char *s, bool focus)
{
	cairo_rectangle(cr, f.x, f.y, f.w, f.h);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_fill(cr);
	frame(cr, f.x, f.y, f.w, f.h, focus ? 2 : 1, 1);
	int room = (f.w - 10) / CELL_W;
	int n = (int)strlen(s);
	const char *shown = n > room ? s + n - room : s;   /* keep the end in view */
	fs_text(cr, f.x + 5, f.y + (f.h - CELL_H) / 2, shown, 0.08);
	if (focus) {
		int len = (int)strlen(shown);
		cairo_rectangle(cr, f.x + 5 + len * CELL_W, f.y + 4, 2, f.h - 8);
		cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
		cairo_fill(cr);
	}
}

static void fs_button(cairo_t *cr, struct grect b, const char *label, bool def, bool down)
{
	cairo_rectangle(cr, b.x, b.y, b.w, b.h);
	if (down)
		cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
	else
		cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_fill(cr);
	frame(cr, b.x, b.y, b.w, b.h, def ? -3 : -1, 1);
	double c = down ? 1 : 0.1;
	if (label[0] == 1) {         /* an arrow up, for the folder above */
		double cx = b.x + b.w / 2.0, cy = b.y + b.h / 2.0;
		cairo_save(cr);
		cairo_set_antialias(cr, CAIRO_ANTIALIAS_DEFAULT);
		cairo_set_source_rgb(cr, c, c, c);
		cairo_move_to(cr, cx, cy - 7);
		cairo_line_to(cr, cx + 7, cy);
		cairo_line_to(cr, cx + 2.5, cy);
		cairo_line_to(cr, cx + 2.5, cy + 7);
		cairo_line_to(cr, cx - 2.5, cy + 7);
		cairo_line_to(cr, cx - 2.5, cy);
		cairo_line_to(cr, cx - 7, cy);
		cairo_close_path(cr);
		cairo_fill(cr);
		cairo_restore(cr);
		return;
	}
	int n = (int)strlen(label);
	fs_text(cr, b.x + (b.w - n * CELL_W) / 2, b.y + (b.h - CELL_H) / 2, label, down ? 1 : 0.08);
}

static void draw_fsel(cairo_t *cr, void *data)
{
	struct fsel *fs = data;
	struct grect r = fs->r;
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	fs_text(cr, r.x + 16, r.y + 12, fs->title, 0.08);

	/* the folder and pattern, and the way up */
	fs_button(cr, fs->up, "\x01", false, fs->pressed == 2);
	fs_field(cr, fs->pathf, fs->path_edit, fs->focus == FS_FIELD_PATH);

	/* drives */
	struct grect dv = fs->drv;
	cairo_rectangle(cr, dv.x, dv.y, dv.w, dv.h);
	cairo_set_source_rgb(cr, 0.95, 0.95, 0.94);
	cairo_fill(cr);
	frame(cr, dv.x, dv.y, dv.w, dv.h, 1, 1);
	for (int i = 0; i < fs->ndrives; i++) {
		int d = fs->drives[i], y = dv.y + 2 + i * FS_ROW_H;
		if (y + FS_ROW_H > dv.y + dv.h)
			break;
		bool cur = fs->dir[0] == 'A' + d;
		if (cur) {
			cairo_rectangle(cr, dv.x + 1, y, dv.w - 2, FS_ROW_H);
			cairo_set_source_rgb(cr, 0.18, 0.55, 0.38);
			cairo_fill(cr);
		}
		char label[40];
		snprintf(label, sizeof(label), "%c: %s", 'A' + d, fs->drive_name[i]);
		label[(dv.w - 12) / CELL_W] = 0;
		fs_text(cr, dv.x + 6, y + (FS_ROW_H - CELL_H) / 2, label, cur ? 1 : 0.08);
	}

	/* the files */
	struct grect l = fs->list;
	cairo_rectangle(cr, l.x, l.y, l.w, l.h);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_fill(cr);
	frame(cr, l.x, l.y, l.w, l.h, 1, 1);
	if (fs->n == 0)
		fs_text(cr, l.x + 12, l.y + 10, "No files here match.", 0.45);
	for (int i = 0; i < FS_ROWS && fs->top + i < fs->n; i++) {
		int k = fs->top + i;
		const struct fs_item *it = &fs->items[k];
		int y = l.y + 2 + i * FS_ROW_H;
		bool sel = k == fs->sel;
		if (sel) {
			cairo_rectangle(cr, l.x + 1, y, l.w - 2, FS_ROW_H);
			cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
			cairo_fill(cr);
		}
		double c = sel ? 1 : 0.08;
		fs_icon(cr, l.x + 6, y + 2, it->dir ? 0 : it->prog ? 1 : 2, sel);
		int ty = y + (FS_ROW_H - CELL_H) / 2;
		fs_text(cr, l.x + 28, ty, it->name, c);
		char col[32];
		if (!it->dir) {
			fs_size(col, sizeof(col), it->size);
			fs_text(cr, l.x + 28 + 21 * CELL_W - (int)strlen(col) * CELL_W, ty, col, sel ? 1 : 0.4);
		}
		struct tm tm;
		localtime_r(&it->mtime, &tm);
		strftime(col, sizeof(col), "%d %b %Y", &tm);
		fs_text(cr, l.x + l.w - 12 - 11 * CELL_W, ty, col, sel ? 1 : 0.4);
	}

	/* scroll bar */
	struct grect b = fs->bar;
	cairo_rectangle(cr, b.x, b.y, b.w, b.h);
	cairo_set_source_rgb(cr, 0.93, 0.93, 0.92);
	cairo_fill(cr);
	frame(cr, b.x, b.y, b.w, b.h, 1, 1);
	if (fs->n > FS_ROWS) {
		int ty, th;
		fs_thumb(fs, &ty, &th);
		cairo_rectangle(cr, b.x + 3, ty, b.w - 6, th);
		cairo_set_source_rgb(cr, 0.45, 0.45, 0.5);
		cairo_fill(cr);
	}

	/* the file name, and the buttons */
	fs_text(cr, fs->field.x - 6 * CELL_W, fs->field.y + (fs->field.h - CELL_H) / 2, "File:", 0.08);
	fs_field(cr, fs->field, fs->file, fs->focus == FS_FIELD_FILE);
	fs_button(cr, fs->ok, "OK", true, fs->pressed == 0);
	fs_button(cr, fs->cancel, "Cancel", false, fs->pressed == 1);
}

static bool in_r(int x, int y, struct grect r)
{
	return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static void fs_go(struct fsel *fs, const char *dir)
{
	snprintf(fs->dir, sizeof(fs->dir), "%s", dir);
	fs_scan(fs);
}

static void fs_parent(struct fsel *fs)
{
	size_t l = strlen(fs->dir);
	if (l <= 3)
		return;
	char d[PATH_MAX];
	snprintf(d, sizeof(d), "%s", fs->dir);
	d[l - 1] = 0;
	char *s = strrchr(d, '\\');
	if (s)
		s[1] = 0;
	fs_go(fs, d);
}

static void fs_enter(struct fsel *fs, int k)
{
	char d[PATH_MAX];
	snprintf(d, sizeof(d), "%s%s\\", fs->dir, fs->items[k].name);
	fs_go(fs, d);
}

/* The folder field, typed in: a folder and a pattern, or just a folder. */
static void fs_apply_path(struct fsel *fs)
{
	char p[PATH_MAX];
	snprintf(p, sizeof(p), "%s", fs->path_edit);
	for (char *c = p; *c; c++)
		*c = (char)toupper((unsigned char)*c);
	if (p[0] && p[1] != ':') {
		char t[PATH_MAX];
		snprintf(t, sizeof(t), "%c:%s%s", fs->dir[0], p[0] == '\\' ? "" : "\\", p);
		snprintf(p, sizeof(p), "%s", t);
	}
	char host[PATH_MAX];
	size_t l = strlen(p);
	if (l && p[l - 1] != '\\' && path_to_host(p, host, sizeof(host), true) == 0) {
		struct stat st;
		if (stat(host, &st) == 0 && S_ISDIR(st.st_mode))
			strncat(p, "\\", sizeof(p) - l - 1);   /* a folder, without a pattern */
	}
	char *bs = strrchr(p, '\\');
	if (!bs) {
		fs_scan(fs);                 /* puts the field back */
		return;
	}
	if (bs[1])
		snprintf(fs->pattern, sizeof(fs->pattern), "%.31s", bs + 1);
	bs[1] = 0;
	if (path_to_host(p, host, sizeof(host), true) == 0)
		snprintf(fs->dir, sizeof(fs->dir), "%s", p);
	fs_scan(fs);
}

static void fs_show(struct fsel *fs, int k)
{
	if (k < fs->top)
		fs->top = k;
	else if (k >= fs->top + FS_ROWS)
		fs->top = k - FS_ROWS + 1;
}

static void fs_scroll(struct fsel *fs, int by)
{
	int max = fs->n > FS_ROWS ? fs->n - FS_ROWS : 0;
	fs->top += by;
	if (fs->top > max)
		fs->top = max;
	if (fs->top < 0)
		fs->top = 0;
}

static void fs_pick(struct fsel *fs, int k)
{
	fs->sel = k;
	if (k >= 0 && !fs->items[k].dir)
		snprintf(fs->file, sizeof(fs->file), "%s", fs->items[k].name);
	fs_show(fs, k);
}

/* Press a button: true if the pointer was still on it when let go. */
static bool fs_press(struct fsel *fs, int which, struct grect b)
{
	fs->pressed = which;
	draw_to_targets(fs->r, NULL, draw_fsel, fs);
	wl_flush_windows();
	while (mouse_buttons && M.running)
		wl_wait(20);
	while (gem_peek(GEV_BUTTON, NULL, true))
		;
	fs->pressed = -1;
	return in_r(mouse_x, mouse_y, b);
}

static void fs_drag_thumb(struct fsel *fs, int grab_dy)
{
	int track = fs->bar.h - 4, ty, th;
	fs_thumb(fs, &ty, &th);
	while (mouse_buttons && M.running) {
		int y = mouse_y - grab_dy - (fs->bar.y + 2);
		int room = track - th;
		int top = room > 0 ? (y * (fs->n - FS_ROWS) + room / 2) / room : 0;
		int was = fs->top;
		fs->top = 0;
		fs_scroll(fs, top);
		if (fs->top != was) {
			draw_to_targets(fs->r, NULL, draw_fsel, fs);
			wl_flush_windows();
		}
		wl_wait(20);
	}
	while (gem_peek(GEV_BUTTON, NULL, true))
		;
}

static int fs_click(struct fsel *fs, const struct gem_ev *e)
{
	if (in_r(e->x, e->y, fs->ok))
		return fs_press(fs, 0, fs->ok) ? 1 : -1;
	if (in_r(e->x, e->y, fs->cancel))
		return fs_press(fs, 1, fs->cancel) ? 0 : -1;
	if (in_r(e->x, e->y, fs->up)) {
		if (fs_press(fs, 2, fs->up))
			fs_parent(fs);
		return -1;
	}
	if (in_r(e->x, e->y, fs->pathf)) {
		fs->focus = FS_FIELD_PATH;
		return -1;
	}
	if (in_r(e->x, e->y, fs->field)) {
		fs->focus = FS_FIELD_FILE;
		return -1;
	}
	if (in_r(e->x, e->y, fs->drv)) {
		int i = (e->y - fs->drv.y - 2) / FS_ROW_H;
		if (i >= 0 && i < fs->ndrives) {
			char d[PATH_MAX];
			int drive = fs->drives[i];
			char cwd[PATH_MAX];
			dgetpath(cwd, sizeof(cwd), drive + 1);
			snprintf(d, sizeof(d), "%c:%s\\", 'A' + drive, cwd);
			fs_go(fs, d);
		}
		return -1;
	}
	if (in_r(e->x, e->y, fs->bar) && fs->n > FS_ROWS) {
		int ty, th;
		fs_thumb(fs, &ty, &th);
		if (e->y >= ty && e->y < ty + th)
			fs_drag_thumb(fs, e->y - ty);
		else
			fs_scroll(fs, e->y < ty ? -FS_ROWS : FS_ROWS);    /* a page */
		return -1;
	}
	if (in_r(e->x, e->y, fs->list)) {
		int k = fs->top + (e->y - fs->list.y - 2) / FS_ROW_H;
		if (k < 0 || k >= fs->n)
			return -1;
		fs->focus = FS_FIELD_FILE;
		if (e->clicks > 1 && fs->items[k].dir)
			fs_enter(fs, k);
		else {
			fs_pick(fs, k);
			if (e->clicks > 1)
				return 1;
		}
	}
	return -1;
}

static int fs_key(struct fsel *fs, const struct gem_ev *e)
{
	uint8_t c = (uint8_t)e->key, scan = (uint8_t)(e->key >> 8);
	char *f = fs->focus == FS_FIELD_PATH ? fs->path_edit : fs->file;
	size_t size = fs->focus == FS_FIELD_PATH ? sizeof(fs->path_edit) : 13;
	size_t l = strlen(f);
	if (c == '\r' || scan == 0x72) {
		if (fs->focus == FS_FIELD_PATH) {
			fs_apply_path(fs);
			fs->focus = FS_FIELD_FILE;
			return -1;
		}
		if (fs->sel >= 0 && fs->items[fs->sel].dir) {
			fs_enter(fs, fs->sel);
			return -1;
		}
		return 1;
	}
	if (c == 27 || scan == 0x61)          /* Escape or Undo */
		return 0;
	if (c == '\t') {
		if (fs->focus == FS_FIELD_PATH)
			fs_apply_path(fs);
		fs->focus = fs->focus == FS_FIELD_PATH ? FS_FIELD_FILE : FS_FIELD_PATH;
		return -1;
	}
	switch (scan) {
	case 0x48:                            /* up */
		fs_pick(fs, fs->sel > 0 ? fs->sel - 1 : 0);
		return -1;
	case 0x50:                            /* down */
		if (fs->n)
			fs_pick(fs, fs->sel + 1 < fs->n ? fs->sel + 1 : fs->n - 1);
		return -1;
	case 0x47:                            /* Clr Home: top */
		if (fs->n)
			fs_pick(fs, 0);
		return -1;
	case 0x4B:                            /* left: up a folder, by the list */
		if (fs->focus == FS_FIELD_FILE && !l)
			fs_parent(fs);
		return -1;
	}
	if (c == 8) {
		if (l)
			f[l - 1] = 0;
		else if (fs->focus == FS_FIELD_FILE)
			fs_parent(fs);            /* Backspace in an empty field: up */
		return -1;
	}
	if (c > ' ' && c < 127 && l + 1 < size) {
		f[l] = (char)toupper(c);
		f[l + 1] = 0;
		if (fs->focus == FS_FIELD_FILE) {
			/* jump to the first name that starts so */
			for (int i = 0; i < fs->n; i++)
				if (strncmp(fs->items[i].name, f, l + 1) == 0) {
					fs->sel = i;
					fs_show(fs, i);
					break;
				}
		}
	}
	return -1;
}

int16_t fsel_input(uint32_t path_addr, uint32_t file_addr, const char *title)
{
	struct fsel *fs = calloc(1, sizeof(*fs));
	if (!fs || !(fs->items = calloc(FS_MAX, sizeof(fs->items[0])))) {
		free(fs);
		return 0;
	}
	char path[PATH_MAX];
	mem_strcpy_from(path, sizeof(path), path_addr);
	mem_strcpy_from(fs->file, sizeof(fs->file), file_addr);
	fs->file[12] = 0;
	for (char *c = fs->file; *c; c++)
		*c = (char)toupper((unsigned char)*c);
	snprintf(fs->title, sizeof(fs->title), "%s", title && *title ? title : "Select a file");
	char *bs = strrchr(path, '\\');
	if (bs) {
		snprintf(fs->pattern, sizeof(fs->pattern), "%.31s", bs[1] ? bs + 1 : "*.*");
		bs[1] = 0;
		snprintf(fs->dir, sizeof(fs->dir), "%s", path);
	} else {
		snprintf(fs->pattern, sizeof(fs->pattern), "%.31s", path[0] ? path : "*.*");
		if (fs_last_dir[0])
			snprintf(fs->dir, sizeof(fs->dir), "%s", fs_last_dir);
		else {
			char cwd[PATH_MAX];
			dgetpath(cwd, sizeof(cwd), 0);
			snprintf(fs->dir, sizeof(fs->dir), "%c:%s\\", 'A' + drive_default(), cwd);
		}
	}
	if (fs->dir[1] != ':') {
		char tmp[PATH_MAX];
		snprintf(tmp, sizeof(tmp), "%c:%s", 'A' + drive_default(), fs->dir);
		snprintf(fs->dir, sizeof(fs->dir), "%s", tmp);
	}
	fs->dir[0] = (char)toupper((unsigned char)fs->dir[0]);
	fs_drives(fs);
	fs_scan(fs);

	int w = 640, drv_w = 152;
	int list_h = FS_ROWS * FS_ROW_H + 4;
	int h = 44 + 28 + 10 + list_h + 14 + 28 + 18 + 28 + 16;
	fs->r = (struct grect){(screen_w - w) / 2, MENU_H + (screen_h - MENU_H - h) / 3, w, h};
	int x0 = fs->r.x + 16, y0 = fs->r.y + 44;
	fs->up = (struct grect){x0, y0, 32, 28};
	fs->pathf = (struct grect){x0 + 40, y0, w - 32 - 40, 28};
	fs->drv = (struct grect){x0, y0 + 38, drv_w, list_h};
	fs->list = (struct grect){x0 + drv_w + 10, y0 + 38, w - 32 - drv_w - 10 - 18, list_h};
	fs->bar = (struct grect){fs->list.x + fs->list.w + 2, fs->list.y, 16, list_h};
	fs->field = (struct grect){fs->list.x + 6 * CELL_W, fs->list.y + list_h + 14,
		14 * CELL_W, 28};
	fs->ok = (struct grect){fs->r.x + w - 16 - 100 - 12 - 100, fs->r.y + h - 16 - 28, 100, 28};
	fs->cancel = (struct grect){fs->r.x + w - 16 - 100, fs->r.y + h - 16 - 28, 100, 28};
	fs->pressed = -1;
	fs->focus = FS_FIELD_FILE;

	struct gwindow *saved = dialog_win;
	dialog_win = NULL;
	dialog_open(fs->r);
	if (!dialog_win) {
		dialog_win = saved;
		free(fs->items);
		free(fs);
		return 0;
	}
	gem_wheel_wanted = true;
	draw_to_targets(fs->r, NULL, draw_fsel, fs);
	int result = -1;
	(void)wl_dialog_close_asked();
	while (result < 0 && M.running) {
		wl_flush_windows();
		struct gem_ev e;
		if (wl_dialog_close_asked()) {
			result = 0;
			break;
		}
		if (gem_peek(GEV_BUTTON, &e, true)) {
			if (!(e.buttons & 1))
				continue;
			result = fs_click(fs, &e);
		} else if (gem_peek(GEV_KEY, &e, true)) {
			result = fs_key(fs, &e);
		} else if (gem_peek(GEV_WHEEL, &e, true)) {
			fs_scroll(fs, e.clicks * 3);
		} else {
			wl_wait(-1);
			continue;
		}
		if (result < 0)
			draw_to_targets(fs->r, NULL, draw_fsel, fs);
	}
	gem_wheel_wanted = false;
	while (gem_peek(GEV_WHEEL, NULL, true))
		;
	dialog_close();
	dialog_win = saved;
	snprintf(fs_last_dir, sizeof(fs_last_dir), "%s", fs->dir);
	/* Write back the folder (with the pattern) and the file name. */
	char out[PATH_MAX];
	snprintf(out, sizeof(out), "%s%s", fs->dir, fs->pattern);
	for (size_t i = 0; i <= strlen(out) && i < 128; i++)
		mem_w8(path_addr + (uint32_t)i, (uint8_t)out[i]);
	for (size_t i = 0; i <= strlen(fs->file) && i < 13; i++)
		mem_w8(file_addr + (uint32_t)i, (uint8_t)fs->file[i]);
	free(fs->items);
	free(fs);
	return (int16_t)(result > 0);
}

/* ---- dispatcher for the AES calls that live here ---- */

void objc_dispatch(int op, uint32_t control, uint32_t global, uint32_t int_in,
	uint32_t int_out, uint32_t addr_in, uint32_t addr_out);
void objc_dispatch(int op, uint32_t control, uint32_t global, uint32_t int_in,
	uint32_t int_out, uint32_t addr_in, uint32_t addr_out)
{
	(void)control;
#define II(i) ((int16_t)mem_r16(int_in + 2u * (uint32_t)(i)))
#define AI(i) (mem_r32(addr_in + 4u * (uint32_t)(i)))
#define IO(i, v) mem_w16(int_out + 2u * (uint32_t)(i), (uint16_t)(v))
	uint32_t t = AI(0);
	switch (op) {
	case 40: objc_add(t, II(0), II(1)); break;
	case 41: IO(0, objc_delete(t, II(0))); break;
	case 42: objc_draw(t, II(0), II(1), (struct grect){II(2), II(3), II(4), II(5)}); break;
	case 43: IO(0, objc_find(t, II(0), II(1), II(2), II(3))); break;
	case 44: {
		int x, y;
		objc_offset(t, II(0), &x, &y);
		IO(1, x);
		IO(2, y);
		break;
	}
	case 45: objc_order(t, II(0), II(1)); break;
	case 46: {                                        /* objc_edit */
		int o = II(0), idx = II(2), kind = II(3);
		if (kind == 1) {                              /* ED_INIT */
			idx = field_len(t, o);
			edit_tree = t; edit_obj = o; edit_idx = idx;
		} else if (kind == 2) {                       /* ED_CHAR */
			idx = edit_key(t, o, idx, (uint16_t)II(1));
			edit_idx = idx;
		} else if (kind == 3) {                       /* ED_END */
			edit_obj = -1;
		}
		redraw_obj(t, o);
		IO(1, idx);
		break;
	}
	case 47:
		objc_change(t, II(0), (struct grect){II(2), II(3), II(4), II(5)}, II(6), II(7) != 0);
		break;
	case 50: IO(0, form_do(t, II(0))); break;
	case 52: {
		char s[512];
		mem_strcpy_from(s, sizeof(s), AI(0));
		IO(0, form_alert(II(0), s));
		break;
	}
	case 53: IO(0, form_error(II(0))); break;
	case 54: {
		struct grect r;
		form_center(t, &r);
		IO(1, r.x); IO(2, r.y); IO(3, r.w); IO(4, r.h);
		break;
	}
	case 55: {                                        /* form_keybd */
		/* in: object, key, next object; out: go on, next object, key
		 * left for objc_edit (0 when it was used here) */
		int obj = II(0), next = II(2);
		uint16_t key = (uint16_t)II(1);
		uint8_t c = (uint8_t)key, scan = (uint8_t)(key >> 8);
		int go_on = 1;
		if (c == '\r' || scan == 0x72) {           /* Return: the default button */
			int d = find_flag(t, DEFAULT);
			if (d >= 0) {
				mem_w16(OB_STATE(t, d), mem_r16(OB_STATE(t, d)) | SELECTED);
				redraw_obj(t, d);
				next = d;
				go_on = 0;
			}
			key = 0;
		} else if (c == '\t' || scan == 0x50 || scan == 0x48) {
			int dir = scan == 0x48 || (c == '\t' && (kbd_state & 3)) ? -1 : 1;
			int n = next_editable(t, obj > 0 ? obj : 0, dir);
			next = n >= 0 ? n : obj;
			key = 0;
		}
		IO(0, go_on); IO(1, next); IO(2, key);
		break;
	}
	case 56: {                                        /* form_button */
		int edit = -1, idx = 0;
		int r = click(t, II(0), II(1), &edit, &idx);
		IO(0, r < 0);
		IO(1, r < 0 ? (edit >= 0 ? edit : 0) : r);
		break;
	}
	case 90: case 91: {
		char title[64] = "";
		if (op == 91)
			mem_strcpy_from(title, sizeof(title), AI(2));
		int16_t b = fsel_input(AI(0), AI(1), title);
		IO(0, 1);
		IO(1, b);
		break;
	}
	case 110: {
		char name[PATH_MAX];
		mem_strcpy_from(name, sizeof(name), AI(0));
		IO(0, rsrc_load(name, global));
		break;
	}
	case 111:
		if (rsc_base && global && mem_r32(global + 14) == rsc_base) {
			mem_w32(global + 10, 0);    /* ap_ptree and ap_pmem pointed into it */
			mem_w32(global + 14, 0);
		}
		if (rsc_base)
			mem_free_block(rsc_base);
		rsc_base = 0;
		break;
	case 112: {
		int32_t a = rsrc_gaddr(II(0), II(1), global);
		mem_w32(addr_out, (uint32_t)a);
		IO(0, a != 0);
		break;
	}
	case 113:                                         /* rsrc_saddr */
		if (II(0) == 0 && global && mem_r32(global + 10))
			mem_w32(mem_r32(global + 10) + 4u * (uint32_t)II(1), AI(0));
		else if (rsc_base && II(0) == 0)
			mem_w32(rsc_base + rsc_word(18) + 4u * (uint32_t)II(1), AI(0));
		else if (rsc_base && II(0) == 15)
			mem_w32(rsc_base + rsc_word(10) + 4u * (uint32_t)II(1), AI(0));
		break;
	case 114: rsrc_obfix(t, II(0)); break;
	default: break;
	}
#undef II
#undef AI
#undef IO
	(void)rsc_size;
}
