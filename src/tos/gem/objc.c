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
	case G_USERDEF: {
		static bool told;
		if (!told) {
			told = true;
			tos_log("objects drawn by the program itself (USERDEF) are not "
				"supported yet");
		}
		break;
	}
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

int16_t objc_draw(uint32_t t, int start, int depth, struct grect clip)
{
	int ax, ay;
	objc_offset(t, start, &ax, &ay);
	struct drawreq d = {t, start, depth, ax - ow(OB_X(t, start)), ay - ow(OB_Y(t, start))};
	struct grect area = {ax - 4, ay - 4, ow(OB_W(t, start)) + 12, ow(OB_H(t, start)) + 12};
	draw_to_targets(area, &clip, draw_req, &d);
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
	mem_w16(OB_STATE(t, obj), (uint16_t)state);
	if (redraw)
		objc_draw(t, obj, 8, clip);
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
	} else if (c >= ' ' && len < max && valid_char(t, o, idx, &c)) {
		for (int i = len; i >= idx; i--)
			mem_w8(txt + (uint32_t)i + 1, mem_r8(txt + (uint32_t)i));
		mem_w8(txt + (uint32_t)idx, c);
		idx++;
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

int32_t rsrc_gaddr(int type, int index, uint32_t global)
{
	(void)global;
	if (!rsc_base)
		return 0;
	uint32_t b = rsc_base;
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

#define FS_ROWS 12
struct fsel {
	char dir[PATH_MAX];      /* Atari folder, ending in a backslash */
	char pattern[32];
	char file[64];
	char title[64];
	char names[512][16];
	bool isdir[512];
	int n, top, sel;
	struct grect r, list, ok, cancel, up, field;
	int pressed;
};

static void fs_scan(struct fsel *fs)
{
	fs->n = 0;
	fs->top = 0;
	fs->sel = -1;
	char host[PATH_MAX];
	if (path_to_host(fs->dir, host, sizeof(host), true) != 0)
		return;
	DIR *d = opendir(host);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d)) && fs->n < 512) {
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
		snprintf(fs->names[fs->n], 16, "%s", de->d_name);
		for (char *c = fs->names[fs->n]; *c; c++)
			*c = (char)toupper((unsigned char)*c);
		fs->isdir[fs->n++] = dir;
	}
	closedir(d);
	/* Folders first, then by name. */
	for (int i = 1; i < fs->n; i++)
		for (int j = i; j > 0; j--) {
			bool swap = fs->isdir[j] && !fs->isdir[j - 1];
			if (!swap && fs->isdir[j] == fs->isdir[j - 1] &&
					strcmp(fs->names[j], fs->names[j - 1]) < 0)
				swap = true;
			if (!swap)
				break;
			char tmp[16];
			memcpy(tmp, fs->names[j], 16);
			memcpy(fs->names[j], fs->names[j - 1], 16);
			memcpy(fs->names[j - 1], tmp, 16);
			bool tb = fs->isdir[j];
			fs->isdir[j] = fs->isdir[j - 1];
			fs->isdir[j - 1] = tb;
		}
}

static void fs_text(cairo_t *cr, int x, int y, const char *s, double c)
{
	text_draw(cr, x, y, (const uint8_t *)s, (int)strlen(s), CELL_H, c, c, c * 1.1 > 1 ? 1 : c * 1.1);
}

static void draw_fsel(cairo_t *cr, void *data)
{
	struct fsel *fs = data;
	struct grect r = fs->r;
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	fs_text(cr, r.x + 16, r.y + 10, fs->title, 0.08);
	char shown[80];
	snprintf(shown, sizeof(shown), "%.40s%s", fs->dir, fs->pattern);
	fs_text(cr, r.x + 16, r.y + 34, shown, 0.3);
	/* list */
	struct grect l = fs->list;
	frame(cr, l.x, l.y, l.w, l.h, 1, 1);
	frame(cr, fs->up.x, fs->up.y, fs->up.w, fs->up.h, 1, 1);
	fs_text(cr, fs->up.x + 4, fs->up.y + 4, "..", 0.08);
	for (int i = 0; i < FS_ROWS && fs->top + i < fs->n; i++) {
		int k = fs->top + i;
		int y = l.y + 2 + i * CELL_H;
		if (k == fs->sel) {
			cairo_rectangle(cr, l.x + 1, y, l.w - 2, CELL_H);
			cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
			cairo_fill(cr);
		}
		char row[24];
		snprintf(row, sizeof(row), "%s %s", fs->isdir[k] ? "\x07" : " ", fs->names[k]);
		double c = k == fs->sel ? 1 : 0.08;
		fs_text(cr, l.x + 6, y, row, c);
	}
	/* scroll hint */
	if (fs->n > FS_ROWS) {
		int track = l.h - 4;
		int th = track * FS_ROWS / fs->n;
		int ty = l.y + 2 + (track - th) * fs->top / (fs->n - FS_ROWS);
		cairo_rectangle(cr, l.x + l.w - 6, ty, 4, th);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.55);
		cairo_fill(cr);
	}
	/* selection field */
	fs_text(cr, fs->field.x - 64, fs->field.y + 4, "File:", 0.08);
	frame(cr, fs->field.x, fs->field.y, fs->field.w, fs->field.h, 1, 1);
	fs_text(cr, fs->field.x + 4, fs->field.y + 4, fs->file, 0.08);
	cairo_rectangle(cr, fs->field.x + 4 + (int)strlen(fs->file) * CELL_W, fs->field.y + 5, 1, CELL_H - 2);
	cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
	cairo_fill(cr);
	/* buttons */
	struct grect *b[2] = {&fs->ok, &fs->cancel};
	const char *bl[2] = {"OK", "Cancel"};
	for (int i = 0; i < 2; i++) {
		bool sel = fs->pressed == i;
		cairo_rectangle(cr, b[i]->x, b[i]->y, b[i]->w, b[i]->h);
		if (sel)
			cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
		else
			cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_fill(cr);
		frame(cr, b[i]->x, b[i]->y, b[i]->w, b[i]->h, i == 0 ? -3 : -1, 1);
		int n = (int)strlen(bl[i]);
		fs_text(cr, b[i]->x + (b[i]->w - n * CELL_W) / 2, b[i]->y + 4, bl[i], sel ? 1 : 0.08);
	}
}

static bool in_r(int x, int y, struct grect r)
{
	return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

int16_t fsel_input(uint32_t path_addr, uint32_t file_addr, const char *title)
{
	struct fsel *fs = calloc(1, sizeof(*fs));
	if (!fs)
		return 0;
	char path[PATH_MAX];
	mem_strcpy_from(path, sizeof(path), path_addr);
	mem_strcpy_from(fs->file, sizeof(fs->file), file_addr);
	snprintf(fs->title, sizeof(fs->title), "%s", title && *title ? title : "Select a file");
	char *bs = strrchr(path, '\\');
	if (bs) {
		snprintf(fs->pattern, sizeof(fs->pattern), "%s", bs[1] ? bs + 1 : "*.*");
		bs[1] = 0;
		snprintf(fs->dir, sizeof(fs->dir), "%s", path);
	} else {
		char cwd[PATH_MAX];
		dgetpath(cwd, sizeof(cwd), 0);
		snprintf(fs->dir, sizeof(fs->dir), "%c:%s\\", 'A' + drive_default(), cwd);
		snprintf(fs->pattern, sizeof(fs->pattern), "%s", path[0] ? path : "*.*");
	}
	if (fs->dir[1] != ':') {
		char tmp[PATH_MAX];
		snprintf(tmp, sizeof(tmp), "%c:%s", 'A' + drive_default(), fs->dir);
		snprintf(fs->dir, sizeof(fs->dir), "%s", tmp);
	}
	fs_scan(fs);

	int w = 360, h = 2 * 16 + 30 + FS_ROWS * CELL_H + 4 + 16 + 24 + 16 + 24 + 20;
	fs->r = (struct grect){(screen_w - w) / 2, MENU_H + (screen_h - MENU_H - h) / 3, w, h};
	fs->up = (struct grect){fs->r.x + 16, fs->r.y + 56, 32, 24};
	fs->list = (struct grect){fs->r.x + 56, fs->r.y + 56, w - 72, FS_ROWS * CELL_H + 4};
	fs->field = (struct grect){fs->r.x + 88, fs->list.y + fs->list.h + 14, w - 104, 24};
	fs->ok = (struct grect){fs->r.x + w - 16 - 96 - 16 - 96, fs->r.y + h - 16 - 24, 96, 24};
	fs->cancel = (struct grect){fs->r.x + w - 16 - 96, fs->r.y + h - 16 - 24, 96, 24};
	fs->pressed = -1;

	struct gwindow *saved = dialog_win;
	dialog_win = NULL;
	dialog_open(fs->r);
	if (!dialog_win) {
		dialog_win = saved;
		free(fs);
		return 0;
	}
	draw_to_targets(fs->r, NULL, draw_fsel, fs);
	int result = -1;
	while (result < 0 && M.running) {
		wl_flush_windows();
		struct gem_ev e;
		bool redraw = false;
		if (wl_dialog_close_asked()) {
			result = 0;
			break;
		}
		if (gem_peek(GEV_BUTTON, &e, true)) {
			if (!(e.buttons & 1))
				continue;
			if (in_r(e.x, e.y, fs->ok)) {
				result = 1;
			} else if (in_r(e.x, e.y, fs->cancel)) {
				result = 0;
			} else if (in_r(e.x, e.y, fs->up)) {
				size_t l = strlen(fs->dir);
				if (l > 3) {
					fs->dir[l - 1] = 0;
					char *s = strrchr(fs->dir, '\\');
					if (s)
						s[1] = 0;
					fs_scan(fs);
					redraw = true;
				}
			} else if (in_r(e.x, e.y, fs->list)) {
				int k = fs->top + (e.y - fs->list.y - 2) / CELL_H;
				if (k >= 0 && k < fs->n) {
					if (fs->isdir[k] && e.clicks > 1) {
						strncat(fs->dir, fs->names[k], sizeof(fs->dir) - strlen(fs->dir) - 2);
						strcat(fs->dir, "\\");
						fs_scan(fs);
					} else if (!fs->isdir[k]) {
						fs->sel = k;
						snprintf(fs->file, sizeof(fs->file), "%s", fs->names[k]);
						if (e.clicks > 1)
							result = 1;
					} else {
						fs->sel = k;
					}
					redraw = true;
				}
			}
		} else if (gem_peek(GEV_KEY, &e, true)) {
			uint8_t c = (uint8_t)e.key, scan = (uint8_t)(e.key >> 8);
			size_t l = strlen(fs->file);
			if (c == '\r' || scan == 0x72)
				result = 1;
			else if (c == 27 || scan == 0x61)
				result = 0;
			else if (c == 8) {
				if (l) fs->file[l - 1] = 0;
			} else if (scan == 0x48 && fs->top > 0) {
				fs->top--;
			} else if (scan == 0x50 && fs->top + FS_ROWS < fs->n) {
				fs->top++;
			} else if (c > ' ' && l < 12) {
				fs->file[l] = (char)toupper(c);
				fs->file[l + 1] = 0;
			}
			redraw = true;
		} else {
			wl_wait(-1);
		}
		if (redraw && result < 0)
			draw_to_targets(fs->r, NULL, draw_fsel, fs);
	}
	dialog_close();
	dialog_win = saved;
	/* Write back the folder (with the pattern) and the file name. */
	char out[PATH_MAX];
	snprintf(out, sizeof(out), "%s%s", fs->dir, fs->pattern);
	for (size_t i = 0; i <= strlen(out) && i < 128; i++)
		mem_w8(path_addr + (uint32_t)i, (uint8_t)out[i]);
	for (size_t i = 0; i <= strlen(fs->file) && i < 13; i++)
		mem_w8(file_addr + (uint32_t)i, (uint8_t)fs->file[i]);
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
	case 55:                                          /* form_keybd */
		IO(0, 1); IO(1, II(1)); IO(2, II(2));
		break;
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
		if (rsc_base && II(0) == 0)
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
