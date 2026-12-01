/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The VDI, written from the published bindings, drawing with cairo into
 * the windows and dialogs it lands in (see draw_to_targets). The screen
 * claims 16 colours with 4 planes, ST style, so raster copies of planar
 * images work; the system font is any monospaced font on a strict
 * 8-pixel grid, so text lines up where programs expect it.
 */
#define _GNU_SOURCE
#include "gem.h"
#include "../machine.h"
#include "../tos.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "m68k.h"

#define PLANES 4
#define NCOLORS 16

struct gwindow *redraw_hint;
struct gwindow *dialog_win;

/* VDI colour index to pixel value, as on a 16 colour ST. */
static const uint8_t vdi2pix[NCOLORS] = {0, 15, 1, 2, 4, 6, 3, 5, 7, 8, 9, 10, 12, 14, 11, 13};
static uint8_t pix2vdi[NCOLORS];

/* RGB per VDI index, 0..1000 */
static int palette[NCOLORS][3];
static const int default_palette[NCOLORS][3] = {
	{1000, 1000, 1000}, {80, 80, 90}, {870, 200, 180}, {200, 640, 300},
	{220, 380, 800}, {200, 680, 760}, {950, 820, 250}, {700, 300, 700},
	{820, 820, 830}, {500, 500, 520}, {600, 120, 100}, {100, 420, 180},
	{120, 200, 520}, {100, 450, 500}, {700, 580, 120}, {450, 150, 450},
};

void vdi_rgb(int index, double *r, double *g, double *b)
{
	int i = index < 0 ? 1 : index % NCOLORS;
	*r = palette[i][0] / 1000.0;
	*g = palette[i][1] / 1000.0;
	*b = palette[i][2] / 1000.0;
}

static void set_color(cairo_t *cr, int index)
{
	double r, g, b;
	vdi_rgb(index, &r, &g, &b);
	cairo_set_source_rgb(cr, r, g, b);
}

/* ---- workstations ---- */

#define MAX_WS 16
static struct ws {
	bool used;
	int line_type, line_width, line_color, line_beg, line_end;
	uint16_t udsty;
	int mark_type, mark_h, mark_color;
	int text_color, cell_h, effects, rotation, halign, valign, font, points;
	double em;          /* GDOS fonts: the size in pixels */
	bool fonts_loaded;
	int fill_int, fill_style, fill_color, fill_perim;
	uint16_t udpat[16];
	int wrmode;
	bool clip_on;
	struct grect clip;
} ws[MAX_WS];

static struct ws *cur;
static uint32_t contrl, intin, ptsin, intout, ptsout;

static int16_t CI(int i) { return (int16_t)mem_r16(contrl + 2u * (uint32_t)i); }
static int16_t II(int i) { return (int16_t)mem_r16(intin + 2u * (uint32_t)i); }
static int16_t PI(int i) { return (int16_t)mem_r16(ptsin + 2u * (uint32_t)i); }
static void IO(int i, int v) { mem_w16(intout + 2u * (uint32_t)i, (uint16_t)v); }
static void PO(int i, int v) { mem_w16(ptsout + 2u * (uint32_t)i, (uint16_t)v); }
static void nout(int npts, int nint)
{
	mem_w16(contrl + 4, (uint16_t)npts);
	mem_w16(contrl + 8, (uint16_t)nint);
}

void vdi_reset(void)
{
	memset(ws, 0, sizeof(ws));
	memcpy(palette, default_palette, sizeof(palette));
	for (int i = 0; i < NCOLORS; i++)
		pix2vdi[vdi2pix[i]] = (uint8_t)i;
}

static void ws_defaults(struct ws *w)
{
	memset(w, 0, sizeof(*w));
	w->used = true;
	w->line_type = 1;
	w->line_width = 1;
	w->line_color = 1;
	w->udsty = 0xFFFF;
	w->mark_type = 1;
	w->mark_h = 11;
	w->mark_color = 1;
	w->text_color = 1;
	w->cell_h = 16;
	w->font = 1;
	w->points = 10;
	w->em = 10 * 1.6;
	w->fill_int = 0;
	w->fill_style = 1;
	w->fill_color = 1;
	w->fill_perim = 1;
	w->wrmode = 1;
	for (int i = 0; i < 16; i++)
		w->udpat[i] = 0xFFFF;
}

/* ---- targets ---- */

static bool rect_meet(struct grect a, struct grect b, struct grect *out)
{
	int x1 = a.x > b.x ? a.x : b.x;
	int y1 = a.y > b.y ? a.y : b.y;
	int x2 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w;
	int y2 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
	if (x2 <= x1 || y2 <= y1)
		return false;
	if (out)
		*out = (struct grect){x1, y1, x2 - x1, y2 - y1};
	return true;
}

static struct grect target_rect(const struct gwindow *w)
{
	return w->dialog ? w->cur : w->work;
}

/* Which window does drawing in `area` belong to? A dialog on screen wins;
 * then, if several windows overlap there, the one being redrawn, then the
 * top one. */
static int pick_targets(struct grect area, struct gwindow **out)
{
	if (dialog_win && rect_meet(area, dialog_win->cur, NULL)) {
		out[0] = dialog_win;
		return 1;
	}
	int n = 0;
	for (int i = 0; i < MAX_WINDOWS; i++) {
		struct gwindow *w = &gem_windows[i];
		if (w->used && w->open && !w->dialog && w->backing &&
				rect_meet(area, w->work, NULL))
			out[n++] = w;
	}
	if (n <= 1)
		return n;
	for (int i = 0; i < n; i++)
		if (out[i] == redraw_hint) {
			out[0] = redraw_hint;
			return 1;
		}
	struct gwindow *top = top_window();
	for (int i = 0; i < n; i++)
		if (out[i] == top) {
			out[0] = top;
			return 1;
		}
	return 1;
}

void draw_to_targets(struct grect area, const struct grect *clip,
	draw_fn fn, void *data)
{
	struct grect a = area;
	if (clip && !rect_meet(a, *clip, &a))
		return;
	struct gwindow *t[MAX_WINDOWS];
	int n = pick_targets(a, t);
	if (n == 0 && M.trace)
		tos_log("  drawing at %d,%d %dx%d lands in no window", a.x, a.y, a.w, a.h);
	for (int i = 0; i < n; i++) {
		struct grect r = target_rect(t[i]);
		struct grect vis;
		if (!rect_meet(r, clip ? *clip : r, &vis))
			continue;
		cairo_t *cr = cairo_create(t[i]->backing);
		cairo_translate(cr, -r.x, -r.y);
		cairo_rectangle(cr, vis.x, vis.y, vis.w, vis.h);
		cairo_clip(cr);
		cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
		fn(cr, data);
		cairo_destroy(cr);
		t[i]->dirty = true;
	}
}

static const struct grect *cur_clip(void)
{
	return cur->clip_on ? &cur->clip : NULL;
}

static struct grect everywhere(void)
{
	return (struct grect){-32768, -32768, 65535, 65535};
}

/* ---- text ---- */

static cairo_scaled_font_t *fonts[8];
static int font_cells[8];

static cairo_scaled_font_t *font_for(int cell_h)
{
	for (int i = 0; i < 8; i++)
		if (fonts[i] && font_cells[i] == cell_h)
			return fonts[i];
	int slot = 0;
	for (int i = 0; i < 8; i++)
		if (!fonts[i]) {
			slot = i;
			break;
		}
	if (fonts[slot])
		cairo_scaled_font_destroy(fonts[slot]);
	cairo_font_face_t *face = cairo_toy_font_face_create("DejaVu Sans Mono",
		CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
	/* An em that makes the advance one cell wide. */
	double size = text_cell_w(cell_h) / 0.602;
	if (cell_h <= 8)
		size = 8.5;
	cairo_matrix_t m, id;
	cairo_matrix_init_scale(&m, size, size);
	cairo_matrix_init_identity(&id);
	cairo_font_options_t *o = cairo_font_options_create();
	cairo_font_options_set_hint_style(o, CAIRO_HINT_STYLE_SLIGHT);
	cairo_font_options_set_antialias(o, CAIRO_ANTIALIAS_GRAY);
	fonts[slot] = cairo_scaled_font_create(face, &m, &id, o);
	font_cells[slot] = cell_h;
	cairo_font_options_destroy(o);
	cairo_font_face_destroy(face);
	return fonts[slot];
}

int text_cell_w(int cell_h)
{
	return cell_h <= 8 ? 8 : cell_h / 2;
}

static int baseline_of(int cell_h)
{
	return cell_h <= 8 ? 6 : cell_h * 13 / 16;
}

void text_draw(cairo_t *cr, double x, double top, const uint8_t *s, int n,
	int cell_h, double r, double g, double b)
{
	cairo_scaled_font_t *sf = font_for(cell_h);
	int cw = text_cell_w(cell_h);
	cairo_save(cr);
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_GRAY);
	cairo_set_scaled_font(cr, sf);
	cairo_set_source_rgb(cr, r, g, b);
	for (int i = 0; i < n; i++) {
		uint8_t c = s[i];
		if (c <= ' ')
			continue;
		char utf[8];
		if (c >= 0x80)
			snprintf(utf, sizeof(utf), "%s", atari_utf8[c - 0x80]);
		else {
			utf[0] = (char)c;
			utf[1] = 0;
		}
		cairo_glyph_t *glyphs = NULL;
		int ng = 0;
		if (cairo_scaled_font_text_to_glyphs(sf, 0, 0, utf, -1, &glyphs, &ng,
				NULL, NULL, NULL) != CAIRO_STATUS_SUCCESS || ng < 1)
			continue;
		cairo_text_extents_t ext;
		cairo_scaled_font_glyph_extents(sf, glyphs, 1, &ext);
		glyphs[0].x = x + i * cw + (cw - ext.x_advance) / 2;
		glyphs[0].y = top + baseline_of(cell_h);
		cairo_show_glyphs(cr, glyphs, 1);
		cairo_glyph_free(glyphs);
	}
	cairo_restore(cr);
}

/* ---- fill patterns ---- */

static uint16_t pat_bits[16];

static void make_pattern(int interior, int style)
{
	static const uint8_t bayer[4][4] = {
		{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
	memset(pat_bits, 0, sizeof(pat_bits));
	if (interior == 4) {
		memcpy(pat_bits, cur->udpat, sizeof(pat_bits));
		return;
	}
	for (int y = 0; y < 16; y++) {
		uint16_t row = 0;
		for (int x = 0; x < 16; x++) {
			bool on = false;
			if (interior == 2) {
				static const int dens[9] = {0, 1, 2, 4, 6, 8, 11, 13, 16};
				if (style >= 1 && style <= 8)
					on = bayer[y & 3][x & 3] < dens[style];
				else switch ((style - 9) % 8) {
				case 0: on = (y % 8 == 0) || ((y / 8) % 2 ? x % 16 == 8 : x % 16 == 0); break; /* bricks */
				case 1: on = (x + y) % 8 == 0 || (y % 8 == 0); break;
				case 2: on = (x % 4 == 0 && y % 4 == 0); break;          /* dots */
				case 3: on = (int)(4 + 3 * sin(x * 0.785)) == y % 8; break; /* waves */
				case 4: on = (x % 8 == 0) || (y % 8 == 0); break;          /* grid */
				case 5: on = ((x / 4) + (y / 4)) % 2 == 0; break;          /* checks */
				case 6: on = (x + y) % 4 == 0; break;
				default: on = bayer[y & 3][x & 3] < 8; break;
				}
			} else if (interior == 3) {
				int sp = style > 6 ? 8 : 4;
				switch ((style - 1) % 6) {
				case 0: on = (x + y) % sp == 0; break;
				case 1: on = (x - y + 16) % sp == 0; break;
				case 2: on = (x + y) % sp == 0 || (x - y + 16) % sp == 0; break;
				case 3: on = x % sp == 0; break;
				case 4: on = y % sp == 0; break;
				default: on = x % sp == 0 || y % sp == 0; break;
				}
			}
			if (on)
				row |= (uint16_t)(0x8000 >> x);
		}
		pat_bits[y] = row;
	}
}

/* A 16x16 alpha mask of the current fill pattern, or NULL for solid. */
static cairo_pattern_t *pattern_mask(int interior, int style, bool inverse)
{
	if (interior == 1 || (interior == 2 && style == 8))
		return NULL;
	make_pattern(interior, style);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, 16, 16);
	unsigned char *d = cairo_image_surface_get_data(s);
	int stride = cairo_image_surface_get_stride(s);
	cairo_surface_flush(s);
	for (int y = 0; y < 16; y++)
		for (int x = 0; x < 16; x++) {
			bool on = pat_bits[y] & (0x8000 >> x);
			d[y * stride + x] = (on != inverse) ? 255 : 0;
		}
	cairo_surface_mark_dirty(s);
	cairo_pattern_t *p = cairo_pattern_create_for_surface(s);
	cairo_surface_destroy(s);
	cairo_pattern_set_extend(p, CAIRO_EXTEND_REPEAT);
	cairo_pattern_set_filter(p, CAIRO_FILTER_NEAREST);
	return p;
}

cairo_pattern_t *vdi_fill_pattern(int interior, int style, double r, double g, double b)
{
	(void)r; (void)g; (void)b;
	return pattern_mask(interior, style, false);
}

/* Fill the current path with the fill attributes and writing mode. */
static void fill_path(cairo_t *cr)
{
	if (cur->fill_int == 0) {
		/* Hollow is a pattern with no bits set: replace mode paints the
		 * background colour (games erase this way), reverse transparent
		 * the fill colour, and the other modes leave the screen alone. */
		if (cur->wrmode != 1 && cur->wrmode != 4) {
			cairo_new_path(cr);
			return;
		}
		cairo_save(cr);
		cairo_clip(cr);
		set_color(cr, cur->wrmode == 1 ? 0 : cur->fill_color);
		cairo_paint(cr);
		cairo_restore(cr);
		return;
	}
	cairo_save(cr);
	cairo_clip(cr);
	cairo_pattern_t *mask = pattern_mask(cur->fill_int, cur->fill_style, false);
	if (cur->wrmode == 3) {
		cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
		cairo_set_source_rgb(cr, 1, 1, 1);
	} else {
		if (cur->wrmode == 1 && mask) {
			set_color(cr, 0);
			cairo_paint(cr);
		}
		set_color(cr, cur->fill_color);
	}
	if (cur->wrmode == 4 && mask) {
		cairo_pattern_destroy(mask);
		mask = pattern_mask(cur->fill_int, cur->fill_style, true);
	}
	if (mask) {
		cairo_mask(cr, mask);
		cairo_pattern_destroy(mask);
	} else {
		cairo_paint(cr);
	}
	cairo_restore(cr);
}

/* ---- lines ---- */

static void line_style(cairo_t *cr, int color, int width, int type)
{
	if (cur->wrmode == 3) {
		cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
		cairo_set_source_rgb(cr, 1, 1, 1);
	} else {
		set_color(cr, color);
	}
	cairo_set_line_width(cr, width < 1 ? 1 : width);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_SQUARE);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
	static const double d2[] = {12, 4}, d3[] = {1, 2}, d4[] = {8, 3, 1, 3},
		d5[] = {4, 4}, d6[] = {6, 2, 1, 2, 1, 2};
	switch (type) {
	case 2: cairo_set_dash(cr, d2, 2, 0); break;
	case 3: cairo_set_dash(cr, d3, 2, 0); cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT); break;
	case 4: cairo_set_dash(cr, d4, 4, 0); break;
	case 5: cairo_set_dash(cr, d5, 2, 0); break;
	case 6: cairo_set_dash(cr, d6, 6, 0); break;
	case 7: {
		double d[32];
		int n = 0, run = 0;
		bool on = cur->udsty & 0x8000;
		for (int i = 0; i < 16; i++) {
			bool b = cur->udsty & (0x8000 >> i);
			if (b != on) {
				d[n++] = run;
				run = 0;
				on = b;
			}
			run++;
		}
		d[n++] = run;
		if (n > 1 && !(cur->udsty & 0x8000)) {
			/* starts with a gap: shift by the first run */
			cairo_set_dash(cr, d, n % 2 ? n - 1 : n, d[0]);
		} else if (n > 1) {
			cairo_set_dash(cr, d, n % 2 ? n - 1 : n, 0);
		}
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
		break;
	}
	default: break;
	}
}

struct poly { int n; int16_t pts[512]; bool close; };

static void path_poly(cairo_t *cr, const struct poly *p, double off)
{
	cairo_new_path(cr);
	for (int i = 0; i < p->n; i++) {
		double x = p->pts[2 * i] + off, y = p->pts[2 * i + 1] + off;
		if (i == 0)
			cairo_move_to(cr, x, y);
		else
			cairo_line_to(cr, x, y);
	}
	if (p->close)
		cairo_close_path(cr);
}

static void draw_pline(cairo_t *cr, void *data)
{
	struct poly *p = data;
	line_style(cr, cur->line_color, cur->line_width, cur->line_type);
	if (p->n == 1 || (p->n == 2 && p->pts[0] == p->pts[2] && p->pts[1] == p->pts[3])) {
		cairo_rectangle(cr, p->pts[0], p->pts[1], 1, 1);
		cairo_fill(cr);
		return;
	}
	path_poly(cr, p, 0.5);
	cairo_stroke(cr);
}

static struct grect poly_bounds(const struct poly *p, int pad)
{
	int x1 = 32767, y1 = 32767, x2 = -32768, y2 = -32768;
	for (int i = 0; i < p->n; i++) {
		int x = p->pts[2 * i], y = p->pts[2 * i + 1];
		if (x < x1) x1 = x;
		if (y < y1) y1 = y;
		if (x > x2) x2 = x;
		if (y > y2) y2 = y;
	}
	return (struct grect){x1 - pad, y1 - pad, x2 - x1 + 1 + 2 * pad, y2 - y1 + 1 + 2 * pad};
}

static void read_poly(struct poly *p, int n, bool close)
{
	if (n > 256)
		n = 256;
	p->n = n;
	p->close = close;
	for (int i = 0; i < 2 * n; i++)
		p->pts[i] = PI(i);
}

static void draw_fillarea(cairo_t *cr, void *data)
{
	struct poly *p = data;
	path_poly(cr, p, 0.5);
	cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
	cairo_path_t *path = cairo_copy_path(cr);
	fill_path(cr);
	if (cur->fill_perim) {
		cairo_new_path(cr);
		cairo_append_path(cr, path);
		line_style(cr, cur->fill_color, 1, 1);
		cairo_stroke(cr);
	}
	cairo_path_destroy(path);
}

/* ---- rectangles, circles, arcs ---- */

struct shape {
	int kind;            /* 0 rect, 1 ellipse, 2 arc, 3 pie, 4 rbox */
	bool filled, perim;
	double x, y, rx, ry; /* rect: x,y,w,h; ellipse: centre, radii */
	double a1, a2;       /* degrees */
};

static void shape_path(cairo_t *cr, const struct shape *s, bool for_fill)
{
	cairo_new_path(cr);
	double o = for_fill ? 0 : 0.5;
	switch (s->kind) {
	case 0:
		if (for_fill)
			cairo_rectangle(cr, s->x, s->y, s->rx, s->ry);
		else
			cairo_rectangle(cr, s->x + 0.5, s->y + 0.5, s->rx - 1, s->ry - 1);
		break;
	case 4: {
		double x = s->x + o, y = s->y + o, w = s->rx - 2 * o, h = s->ry - 2 * o;
		double r = 8;
		if (r > w / 2) r = w / 2;
		if (r > h / 2) r = h / 2;
		cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
		cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
		cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
		cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
		cairo_close_path(cr);
		break;
	}
	default: {
		cairo_save(cr);
		cairo_translate(cr, s->x + 0.5, s->y + 0.5);
		cairo_scale(cr, s->rx > 0 ? s->rx : 0.5, s->ry > 0 ? s->ry : 0.5);
		if (s->kind == 1) {
			cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI);
			cairo_close_path(cr);
		} else {
			/* GEM angles run anticlockwise from 3 o'clock; y goes down. */
			double a1 = -s->a1 * M_PI / 180, a2 = -s->a2 * M_PI / 180;
			if (s->kind == 3)
				cairo_move_to(cr, 0, 0);
			cairo_arc_negative(cr, 0, 0, 1, a1, a2);
			if (s->kind == 3)
				cairo_close_path(cr);
		}
		cairo_restore(cr);
		break;
	}
	}
}

static void draw_shape(cairo_t *cr, void *data)
{
	struct shape *s = data;
	if (s->filled) {
		shape_path(cr, s, true);
		fill_path(cr);
	}
	if (s->perim) {
		shape_path(cr, s, false);
		line_style(cr, s->filled ? cur->fill_color : cur->line_color,
			s->filled ? 1 : cur->line_width, s->filled ? 1 : cur->line_type);
		cairo_stroke(cr);
	}
}

static void do_shape(struct shape *s)
{
	struct grect b;
	if (s->kind == 0 || s->kind == 4)
		b = (struct grect){(int)s->x, (int)s->y, (int)s->rx, (int)s->ry};
	else
		b = (struct grect){(int)(s->x - s->rx) - 2, (int)(s->y - s->ry) - 2,
			(int)(2 * s->rx) + 5, (int)(2 * s->ry) + 5};
	b.x -= cur->line_width;
	b.y -= cur->line_width;
	b.w += 2 * cur->line_width;
	b.h += 2 * cur->line_width;
	draw_to_targets(b, cur_clip(), draw_shape, s);
}

static void box_from_pts(struct shape *s, int x1, int y1, int x2, int y2)
{
	if (x2 < x1) { int t = x1; x1 = x2; x2 = t; }
	if (y2 < y1) { int t = y1; y1 = y2; y2 = t; }
	s->x = x1;
	s->y = y1;
	s->rx = x2 - x1 + 1;
	s->ry = y2 - y1 + 1;
}

/* ---- text ---- */

/*
 * Fonts. Font 1 is the system font: monospaced, on the cell grid the AES
 * uses. vst_load_fonts adds the GDOS faces below, which are proportional
 * and come in any size: they are drawn with whatever fontconfig gives
 * for the family, with real bold and italic faces.
 */
static const struct gdos_font {
	int id;
	const char *name;    /* as vqt_name gives it */
	const char *family;  /* for fontconfig */
} gdos_fonts[] = {
	{1, "System", NULL},
	{2, "Swiss", "sans-serif"},
	{14, "Dutch", "serif"},
	{15, "Typewriter", "monospace"},
};
#define NFONTS ((int)(sizeof(gdos_fonts) / sizeof(gdos_fonts[0])))
#define PX_PER_PT 1.6   /* 10 point is the 16 pixel system font */

static const struct gdos_font *font_by_id(int id)
{
	for (int i = 0; i < NFONTS; i++)
		if (gdos_fonts[i].id == id)
			return &gdos_fonts[i];
	return &gdos_fonts[0];
}

static struct { cairo_scaled_font_t *sf; int id, em64, style; } gcache[16];
static int gcache_next;

static cairo_scaled_font_t *gdos_scaled(int id, double em, int effects)
{
	int em64 = (int)lround(em * 64), style = effects & 5; /* bold, italic */
	for (int i = 0; i < 16; i++)
		if (gcache[i].sf && gcache[i].id == id && gcache[i].em64 == em64 &&
				gcache[i].style == style)
			return gcache[i].sf;
	int slot = gcache_next++ & 15;
	if (gcache[slot].sf)
		cairo_scaled_font_destroy(gcache[slot].sf);
	cairo_font_face_t *face = cairo_toy_font_face_create(font_by_id(id)->family,
		effects & 4 ? CAIRO_FONT_SLANT_ITALIC : CAIRO_FONT_SLANT_NORMAL,
		effects & 1 ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
	cairo_matrix_t m, idm;
	cairo_matrix_init_scale(&m, em64 / 64.0, em64 / 64.0);
	cairo_matrix_init_identity(&idm);
	cairo_font_options_t *o = cairo_font_options_create();
	cairo_font_options_set_hint_style(o, CAIRO_HINT_STYLE_SLIGHT);
	cairo_font_options_set_hint_metrics(o, CAIRO_HINT_METRICS_ON);
	cairo_font_options_set_antialias(o, CAIRO_ANTIALIAS_GRAY);
	gcache[slot].sf = cairo_scaled_font_create(face, &m, &idm, o);
	gcache[slot].id = id;
	gcache[slot].em64 = em64;
	gcache[slot].style = style;
	cairo_font_options_destroy(o);
	cairo_font_face_destroy(face);
	return gcache[slot].sf;
}

/* The lines a font is measured by, in pixels down from the top of a cell. */
struct tmetrics {
	int cell_h, base, half, maxw;
	bool mono;
	int cw;              /* the system font's cell width */
	cairo_scaled_font_t *sf;
};

static void metrics_of(const struct ws *w, struct tmetrics *m)
{
	memset(m, 0, sizeof(*m));
	if (w->font == 1) {
		m->mono = true;
		m->cell_h = w->cell_h;
		m->base = baseline_of(w->cell_h);
		m->cw = m->maxw = text_cell_w(w->cell_h);
		m->half = m->base / 2;
		m->sf = font_for(w->cell_h);
		return;
	}
	m->sf = gdos_scaled(w->font, w->em, w->effects);
	cairo_font_extents_t fe;
	cairo_scaled_font_extents(m->sf, &fe);
	m->base = (int)ceil(fe.ascent);
	m->cell_h = m->base + (int)ceil(fe.descent);
	m->maxw = (int)ceil(fe.max_x_advance);
	cairo_text_extents_t te;
	cairo_scaled_font_text_extents(m->sf, "x", &te);
	m->half = m->base + (int)lround(te.y_bearing / 2);
}

static void char_utf8(uint8_t c, char *utf, size_t n)
{
	if (c >= 0x80)
		snprintf(utf, n, "%s", atari_utf8[c - 0x80]);
	else {
		utf[0] = (char)c;
		utf[1] = 0;
	}
}

/* Glyph and advance of one Atari character in a proportional font. */
static bool gdos_glyph(cairo_scaled_font_t *sf, uint8_t c, unsigned long *index,
	double *adv)
{
	char utf[8];
	char_utf8(c, utf, sizeof(utf));
	cairo_glyph_t *g = NULL;
	int ng = 0;
	*adv = 0;
	if (cairo_scaled_font_text_to_glyphs(sf, 0, 0, utf, -1, &g, &ng,
			NULL, NULL, NULL) != CAIRO_STATUS_SUCCESS || ng < 1)
		return false;
	cairo_text_extents_t e;
	cairo_scaled_font_glyph_extents(sf, g, 1, &e);
	*index = g[0].index;
	*adv = e.x_advance;
	cairo_glyph_free(g);
	return true;
}

struct textop {
	int px, py;          /* the reference point */
	double ox, oy;       /* top-left of the text from it, before rotation */
	double w;
	uint8_t s[256];
	double xs[256];      /* where each character starts */
	int n;
};

/*
 * Lay out a string: each character's place, the width, and with v_justified
 * the room spread over the gaps between words or characters.
 */
static void layout(struct textop *t, const struct tmetrics *m, int just_w,
	int word_space, int char_space)
{
	double x = 0;
	for (int i = 0; i < t->n; i++) {
		t->xs[i] = x;
		double adv = m->cw;
		unsigned long gi;
		if (!m->mono)
			gdos_glyph(m->sf, t->s[i], &gi, &adv);
		x += adv;
	}
	t->w = x;
	if (just_w <= 0 || t->n < 2 || just_w == (int)x)
		return;
	int gaps = 0;
	bool words = false;
	if (word_space) {
		for (int i = 0; i < t->n - 1; i++)
			gaps += t->s[i] == ' ';
		words = gaps > 0;
	}
	if (!words) {
		if (!char_space && word_space)
			return;
		gaps = t->n - 1;
	}
	double extra = (just_w - x) / gaps, shift = 0;
	for (int i = 0; i < t->n; i++) {
		t->xs[i] += shift;
		if (i < t->n - 1 && (!words || t->s[i] == ' '))
			shift += extra;
	}
	t->w = just_w;
}

/* The point a vertical alignment line is at, from the top of a cell. */
static int valign_dy(const struct tmetrics *m, int valign)
{
	switch (valign) {
	case 1: return m->half;            /* half line */
	case 2: return m->mono ? 1 : 0;    /* ascent line */
	case 3: return m->cell_h - 1;      /* bottom */
	case 4: return m->cell_h - (m->mono ? 2 : 1); /* descent */
	case 5: return 0;                  /* top */
	default: return m->base;           /* baseline */
	}
}

static double rot_rad(int rotation)
{
	/* tenths of a degree, anticlockwise; y goes down on the screen */
	return -(rotation % 3600) * M_PI / 1800.0;
}

static void show_glyphs_at(cairo_t *cr, const struct textop *t,
	const struct tmetrics *m, double dx, double dy, bool path)
{
	cairo_glyph_t g[256];
	int ng = 0;
	for (int i = 0; i < t->n; i++) {
		uint8_t c = t->s[i];
		if (c <= ' ')
			continue;
		char utf[8];
		char_utf8(c, utf, sizeof(utf));
		cairo_glyph_t *gl = NULL;
		int n = 0;
		if (cairo_scaled_font_text_to_glyphs(m->sf, 0, 0, utf, -1, &gl, &n,
				NULL, NULL, NULL) != CAIRO_STATUS_SUCCESS || n < 1)
			continue;
		double x = t->ox + t->xs[i] + dx;
		if (m->mono) {
			cairo_text_extents_t e;
			cairo_scaled_font_glyph_extents(m->sf, gl, 1, &e);
			x += (m->cw - e.x_advance) / 2;
		}
		g[ng].index = gl[0].index;
		g[ng].x = x;
		g[ng].y = t->oy + m->base + dy;
		ng++;
		cairo_glyph_free(gl);
	}
	cairo_set_scaled_font(cr, m->sf);
	if (path)
		cairo_glyph_path(cr, g, ng);
	else
		cairo_show_glyphs(cr, g, ng);
}

static void text_pass(cairo_t *cr, const struct textop *t,
	const struct tmetrics *m, double dx, double dy, double r, double g, double b)
{
	int fx = cur->effects;
	bool fake_bold = m->mono && (fx & 1);
	cairo_set_source_rgb(cr, r, g, b);
	if (fx & 16) { /* outlined: hollow letters */
		show_glyphs_at(cr, t, m, dx, dy, true);
		if (fake_bold)
			show_glyphs_at(cr, t, m, dx + 1, dy, true);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		return;
	}
	show_glyphs_at(cr, t, m, dx, dy, false);
	if (fake_bold)
		show_glyphs_at(cr, t, m, dx + 1, dy, false);
}

static void draw_text(cairo_t *cr, void *data)
{
	struct textop *t = data;
	struct tmetrics m;
	metrics_of(cur, &m);
	double r, g, b;
	vdi_rgb(cur->text_color, &r, &g, &b);
	cairo_save(cr);
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_GRAY);
	cairo_translate(cr, t->px, t->py);
	cairo_rotate(cr, rot_rad(cur->rotation));
	if (cur->wrmode == 1) {
		cairo_rectangle(cr, t->ox, t->oy, t->w, m.cell_h);
		set_color(cr, 0);
		cairo_fill(cr);
	}
	if (cur->effects & 2) { /* light */
		r = (r + 1) / 2;
		g = (g + 1) / 2;
		b = (b + 1) / 2;
	}
	if (cur->wrmode == 3) {
		cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
		r = g = b = 1;
	}
	if (m.mono && (cur->effects & 4)) { /* italic: slant the system font */
		cairo_matrix_t sh = {1, 0, -0.2, 1, 0.2 * (t->oy + m.base), 0};
		cairo_transform(cr, &sh);
	}
	if (cur->effects & 32) { /* shadowed: a copy down and to the right */
		double s = m.cell_h >= 24 ? 2 : 1;
		double sr = r, sg = g, sb = b;
		if (cur->wrmode != 3)
			sr = (r + 1) / 2, sg = (g + 1) / 2, sb = (b + 1) / 2;
		text_pass(cr, t, &m, s, s, sr, sg, sb);
	}
	text_pass(cr, t, &m, 0, 0, r, g, b);
	if (cur->effects & 8) { /* underline */
		double th = m.cell_h >= 24 ? floor(m.cell_h / 16.0) : 1;
		cairo_set_source_rgb(cr, r, g, b);
		cairo_rectangle(cr, t->ox, t->oy + m.base + 1, t->w, th);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

/* The box a rotated rectangle covers, from the reference point. */
static struct grect rotated_box(int px, int py, double x, double y, double w,
	double h, int rotation, int margin)
{
	double a = rot_rad(rotation), c = cos(a), s = sin(a);
	double cx[4] = {x, x + w, x + w, x}, cy[4] = {y, y, y + h, y + h};
	double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
	for (int i = 0; i < 4; i++) {
		double rx = cx[i] * c - cy[i] * s, ry = cx[i] * s + cy[i] * c;
		x0 = fmin(x0, rx);
		y0 = fmin(y0, ry);
		x1 = fmax(x1, rx);
		y1 = fmax(y1, ry);
	}
	return (struct grect){px + (int)floor(x0) - margin, py + (int)floor(y0) - margin,
		(int)ceil(x1 - x0) + 2 * margin + 1, (int)ceil(y1 - y0) + 2 * margin + 1};
}

static void text_at(int x, int y, const uint8_t *s, int n, int just_w,
	int word_space, int char_space)
{
	struct textop t;
	if (n > 255)
		n = 255;
	if (n < 0)
		n = 0;
	memcpy(t.s, s, (size_t)n);
	t.n = n;
	struct tmetrics m;
	metrics_of(cur, &m);
	layout(&t, &m, just_w, word_space, char_space);
	t.px = x;
	t.py = y;
	t.ox = cur->halign == 1 ? -floor(t.w / 2) : cur->halign == 2 ? -t.w : 0;
	t.oy = -valign_dy(&m, cur->valign);
	int margin = 2 + m.cell_h / 6;
	draw_to_targets(rotated_box(x, y, t.ox, t.oy, t.w, m.cell_h, cur->rotation, margin),
		cur_clip(), draw_text, &t);
}

/* Text size, by vst_height (pixels, baseline to top) or vst_point. */
static void report_size(void)
{
	struct tmetrics m;
	metrics_of(cur, &m);
	int cw = m.mono ? m.cw : m.maxw;
	PO(0, cw);
	PO(1, m.base);
	PO(2, cw);
	PO(3, m.cell_h);
	nout(2, 0);
}

static void set_text_height(int h)
{
	if (h < 4)
		h = 4;
	if (h > 400)
		h = 400;
	int cell = h * 16 / 13;
	cur->cell_h = cell < 8 ? 8 : cell > 128 ? 128 : cell;
	if (cur->font != 1) {
		/* the em that puts the top of the cell h pixels over the baseline */
		cairo_font_extents_t fe;
		cairo_scaled_font_extents(gdos_scaled(cur->font, 100, cur->effects), &fe);
		cur->em = h * 100 / (fe.ascent > 1 ? fe.ascent : 100);
	} else
		cur->em = cur->cell_h * PX_PER_PT * 10 / 16;
	cur->points = (int)lround(cur->em / PX_PER_PT);
	report_size();
}

static void set_text_points(int pt)
{
	if (pt < 1)
		pt = 1;
	if (pt > 250)
		pt = 250;
	cur->points = pt;
	cur->em = pt * PX_PER_PT;
	cur->cell_h = pt >= 10 ? 16 * pt / 10 : 8;
	if (cur->cell_h > 128)
		cur->cell_h = 128;
	report_size();
	if (cur->font == 1)
		IO(0, pt >= 10 ? pt : 9);
	else
		IO(0, pt);
	mem_w16(contrl + 8, 1);
}

static int text_advance(uint8_t c)
{
	struct tmetrics m;
	metrics_of(cur, &m);
	if (m.mono)
		return m.cw;
	unsigned long gi;
	double adv;
	if (!gdos_glyph(m.sf, c, &gi, &adv))
		return -1;
	return (int)lround(adv);
}

/* ---- raster ---- */

struct mfdb { uint32_t addr; int w, h, wdwidth, stand, planes; };

static void read_mfdb(uint32_t a, struct mfdb *m)
{
	m->addr = mem_r32(a);
	m->w = (int16_t)mem_r16(a + 4);
	m->h = (int16_t)mem_r16(a + 6);
	m->wdwidth = (int16_t)mem_r16(a + 8);
	m->stand = (int16_t)mem_r16(a + 10);
	m->planes = (int16_t)mem_r16(a + 12);
	if (m->planes < 1 || m->planes > 8)
		m->planes = 1;
}

/* Pixel value in a memory form, device (interleaved) or standard layout. */
static int mem_pixel(const struct mfdb *m, int x, int y)
{
	int v = 0;
	uint32_t word = (uint32_t)x / 16;
	uint16_t bit = (uint16_t)(0x8000 >> (x & 15));
	for (int p = 0; p < m->planes; p++) {
		uint32_t off;
		if (m->stand || m->planes == 1)
			off = (uint32_t)p * (uint32_t)(m->wdwidth * 2 * m->h) +
				(uint32_t)(y * m->wdwidth * 2) + word * 2;
		else
			off = (uint32_t)(y * m->wdwidth * 2 * m->planes) +
				word * 2u * (uint32_t)m->planes + 2u * (uint32_t)p;
		if (mem_r16(m->addr + off) & bit)
			v |= 1 << p;
	}
	return v;
}

static void mem_set_pixel(const struct mfdb *m, int x, int y, int v)
{
	uint32_t word = (uint32_t)x / 16;
	uint16_t bit = (uint16_t)(0x8000 >> (x & 15));
	for (int p = 0; p < m->planes; p++) {
		uint32_t off;
		if (m->stand || m->planes == 1)
			off = (uint32_t)p * (uint32_t)(m->wdwidth * 2 * m->h) +
				(uint32_t)(y * m->wdwidth * 2) + word * 2;
		else
			off = (uint32_t)(y * m->wdwidth * 2 * m->planes) +
				word * 2u * (uint32_t)m->planes + 2u * (uint32_t)p;
		uint16_t w = mem_r16(m->addr + off);
		w = (v & (1 << p)) ? (w | bit) : (w & (uint16_t)~bit);
		mem_w16(m->addr + off, w);
	}
}

static uint32_t pix_argb(int pix)
{
	double r, g, b;
	vdi_rgb(pix2vdi[pix & 15], &r, &g, &b);
	return 0xFF000000u | (uint32_t)(r * 255 + 0.5) << 16 |
		(uint32_t)(g * 255 + 0.5) << 8 | (uint32_t)(b * 255 + 0.5);
}

static int argb_pix(uint32_t c)
{
	int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
	int best = 0, bestd = 1 << 30;
	for (int p = 0; p < NCOLORS; p++) {
		uint32_t q = pix_argb(p);
		int dr = r - (int)((q >> 16) & 255), dg = g - (int)((q >> 8) & 255),
			db = b - (int)(q & 255);
		int d = dr * dr + dg * dg + db * db;
		if (d < bestd) {
			bestd = d;
			best = p;
			if (!d)
				break;
		}
	}
	return best;
}

/* One window's pixels, in screen coordinates. */
struct surf_px {
	struct gwindow *w;
	struct grect r;
	uint32_t *data;
	int stride;
};

static bool surf_open(struct gwindow *w, struct surf_px *s)
{
	if (!w || !w->backing)
		return false;
	cairo_surface_flush(w->backing);
	s->w = w;
	s->r = target_rect(w);
	s->data = (uint32_t *)cairo_image_surface_get_data(w->backing);
	s->stride = cairo_image_surface_get_stride(w->backing) / 4;
	return true;
}

static bool surf_in(const struct surf_px *s, int x, int y)
{
	return x >= s->r.x && y >= s->r.y && x < s->r.x + s->r.w && y < s->r.y + s->r.h;
}

static uint32_t *surf_at(const struct surf_px *s, int x, int y)
{
	return &s->data[(y - s->r.y) * s->stride + (x - s->r.x)];
}

static int logic_op(int mode, int s, int d)
{
	switch (mode & 15) {
	case 0: return 0;
	case 1: return s & d;
	case 2: return s & ~d;
	case 3: return s;
	case 4: return ~s & d;
	case 5: return d;
	case 6: return s ^ d;
	case 7: return s | d;
	case 8: return ~(s | d);
	case 9: return ~(s ^ d);
	case 10: return ~d;
	case 11: return s | ~d;
	case 12: return ~s;
	case 13: return ~s | d;
	case 14: return ~(s & d);
	default: return 0xFF;
	}
}

static struct gwindow *screen_target(struct grect r)
{
	struct gwindow *t[MAX_WINDOWS];
	return pick_targets(r, t) ? t[0] : NULL;
}

/* vro_cpyfm and vrt_cpyfm share this. `trans` is vrt_cpyfm's mode (0 for
 * vro), with colours fg/bg for the 1 and 0 bits of a mono source. */
static void raster_copy(int mode, int trans, int fg, int bg)
{
	struct mfdb src, dst;
	read_mfdb(mem_r32(contrl + 14), &src);
	read_mfdb(mem_r32(contrl + 18), &dst);
	int sx1 = PI(0), sy1 = PI(1), sx2 = PI(2), sy2 = PI(3);
	int dx1 = PI(4), dy1 = PI(5);
	if (sx2 < sx1) { int t = sx1; sx1 = sx2; sx2 = t; }
	if (sy2 < sy1) { int t = sy1; sy1 = sy2; sy2 = t; }
	int w = sx2 - sx1 + 1, h = sy2 - sy1 + 1;
	if (w <= 0 || h <= 0 || w > 4096 || h > 4096)
		return;

	struct surf_px ss = {0}, ds = {0};
	bool src_screen = src.addr == 0, dst_screen = dst.addr == 0;
	if (src_screen && !surf_open(screen_target((struct grect){sx1, sy1, w, h}), &ss))
		return;
	if (dst_screen) {
		struct grect dr = {dx1, dy1, w, h};
		if (!surf_open(screen_target(dr), &ds))
			return;
	}

	/* Read the whole source first, so overlapping copies work. */
	uint8_t *buf = malloc((size_t)w * (size_t)h);
	if (!buf)
		return;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int v = 0;
			if (src_screen) {
				if (surf_in(&ss, sx1 + x, sy1 + y))
					v = argb_pix(*surf_at(&ss, sx1 + x, sy1 + y));
			} else if (sx1 + x < src.wdwidth * 16 && sy1 + y < src.h) {
				v = mem_pixel(&src, sx1 + x, sy1 + y);
				if (src.planes == 1 && !trans && (!dst_screen ? dst.planes > 1 : true))
					v = v ? 15 : 0; /* mono image: 1 means black */
			}
			buf[y * w + x] = (uint8_t)v;
		}

	const struct grect *clip = cur_clip();
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int px = dx1 + x, py = dy1 + y;
			if (dst_screen && clip && (px < clip->x || py < clip->y ||
					px >= clip->x + clip->w || py >= clip->y + clip->h))
				continue;
			int s = buf[y * w + x];
			int d;
			if (dst_screen) {
				if (!surf_in(&ds, px, py))
					continue;
				d = argb_pix(*surf_at(&ds, px, py));
			} else {
				if (px < 0 || py < 0 || px >= dst.wdwidth * 16 || py >= dst.h)
					continue;
				d = mem_pixel(&dst, px, py);
			}
			int r;
			if (trans) {
				int fgp = vdi2pix[fg & 15], bgp = vdi2pix[bg & 15];
				bool bit = s != 0;
				switch (trans) {
				case 1: r = bit ? fgp : bgp; break;               /* replace */
				case 2: r = bit ? fgp : d; break;                 /* transparent */
				case 3: r = bit ? d ^ 15 : d; break;              /* xor */
				default: r = bit ? d : fgp; break;                /* reverse transparent */
				}
			} else {
				r = logic_op(mode, s, d) & 15;
			}
			if (dst_screen)
				*surf_at(&ds, px, py) = pix_argb(r);
			else
				mem_set_pixel(&dst, px, py, r);
		}
	free(buf);
	if (dst_screen) {
		cairo_surface_mark_dirty(ds.w->backing);
		ds.w->dirty = true;
	}
}

static void vr_trnfm(void)
{
	struct mfdb src, dst;
	read_mfdb(mem_r32(contrl + 14), &src);
	read_mfdb(mem_r32(contrl + 18), &dst);
	struct mfdb a = src, b = dst;
	b.stand = !src.stand;
	b.planes = src.planes;
	b.w = src.w; b.h = src.h; b.wdwidth = src.wdwidth;
	size_t n = (size_t)src.wdwidth * 16 * (size_t)src.h;
	uint8_t *buf = malloc(n);
	if (!buf)
		return;
	for (int y = 0; y < src.h; y++)
		for (int x = 0; x < src.wdwidth * 16; x++)
			buf[(size_t)y * (size_t)src.wdwidth * 16 + (size_t)x] = (uint8_t)mem_pixel(&a, x, y);
	for (int y = 0; y < src.h; y++)
		for (int x = 0; x < src.wdwidth * 16; x++)
			mem_set_pixel(&b, x, y, buf[(size_t)y * (size_t)src.wdwidth * 16 + (size_t)x]);
	free(buf);
	mem_w16(mem_r32(contrl + 18) + 10, (uint16_t)b.stand);
}

/* ---- markers ---- */

static void draw_markers(cairo_t *cr, void *data)
{
	struct poly *p = data;
	line_style(cr, cur->mark_color, 1, 1);
	int s = cur->mark_h / 2;
	for (int i = 0; i < p->n; i++) {
		double x = p->pts[2 * i] + 0.5, y = p->pts[2 * i + 1] + 0.5;
		switch (cur->mark_type) {
		case 1: cairo_rectangle(cr, x - 0.5, y - 0.5, 1, 1); cairo_fill(cr); continue;
		case 2: cairo_move_to(cr, x - s, y); cairo_line_to(cr, x + s, y);
			cairo_move_to(cr, x, y - s); cairo_line_to(cr, x, y + s); break;
		case 3: cairo_move_to(cr, x - s, y); cairo_line_to(cr, x + s, y);
			cairo_move_to(cr, x, y - s); cairo_line_to(cr, x, y + s);
			cairo_move_to(cr, x - s, y - s); cairo_line_to(cr, x + s, y + s);
			cairo_move_to(cr, x + s, y - s); cairo_line_to(cr, x - s, y + s); break;
		case 4: cairo_rectangle(cr, x - s, y - s, 2 * s, 2 * s); break;
		case 5: cairo_move_to(cr, x - s, y - s); cairo_line_to(cr, x + s, y + s);
			cairo_move_to(cr, x + s, y - s); cairo_line_to(cr, x - s, y + s); break;
		default: cairo_move_to(cr, x, y - s); cairo_line_to(cr, x + s, y);
			cairo_line_to(cr, x, y + s); cairo_line_to(cr, x - s, y);
			cairo_close_path(cr); break;
		}
		cairo_stroke(cr);
	}
}

/* ---- dispatch ---- */

static void open_workstation(bool virtual_ws)
{
	int h = 0;
	for (int i = 1; i < MAX_WS; i++)
		if (!ws[i].used) {
			h = i;
			break;
		}
	if (!h || !wl_connect()) {
		if (!virtual_ws || !h)
			tos_log("no Wayland display, so no VDI workstation");
		mem_w16(contrl + 12, 0);
		nout(0, 0);
		return;
	}
	ws_defaults(&ws[h]);
	mem_w16(contrl + 12, (uint16_t)h);
	/* As TOS gives them, for a 16 colour screen of our size. */
	static const int16_t work_out[45] = {
		0, 0, 0, 279, 279,      /* size, scaling, pixel size in microns */
		3, 7, 0, 6, 8, 1,       /* text heights, line types and widths,
		                           marker types and sizes, fonts */
		24, 12, NCOLORS, 10,    /* patterns, hatches, colours, GDPs */
		1, 2, 3, 4, 5, 6, 7, 8, 9, 10,  /* the GDPs */
		3, 0, 3, 3, 3, 0, 3, 0, 3, 2,   /* the attributes each one uses */
		1, 1, 1, 0, 512,        /* colour, text rotation, fill, cell array,
		                           palette */
		2, 1, 1, 1, 2};         /* locators, valuators, choice, string, type */
	for (int i = 0; i < 45; i++)
		IO(i, work_out[i]);
	IO(0, screen_w - 1);
	IO(1, screen_h - 1);
	if (st_screen_size) {
		/* the ST screen the program was started on: games such as Little
		 * Computer People check it is low res */
		IO(0, M.rez == 0 ? 319 : 639);
		IO(1, M.rez == 2 ? 399 : 199);
		IO(13, M.rez == 0 ? 16 : M.rez == 1 ? 4 : 2);
	}
	/* Character, line and marker sizes, smallest then largest. */
	static const int16_t pts[12] = {5, 4, 7, 13, 1, 0, 40, 0, 15, 11, 120, 88};
	for (int i = 0; i < 12; i++)
		PO(i, pts[i]);
	nout(6, 45);
}

static void vdi_do(int op, int sub, int handle, int nptsin, int nintin);

void vdi_call(uint32_t pb)
{
	contrl = mem_r32(pb);
	intin = mem_r32(pb + 4);
	ptsin = mem_r32(pb + 8);
	intout = mem_r32(pb + 12);
	ptsout = mem_r32(pb + 16);
	int op = CI(0), nptsin = CI(1), nintin = CI(3), sub = CI(5);
	int handle = CI(6);
	history_at("vdi", op);
	if (M.trace) {
		char line[160];
		int n = snprintf(line, sizeof(line), "VDI %d.%d (handle %d) pts", op, sub, handle);
		for (int i = 0; i < nptsin * 2 && i < 8 && n < 140; i++)
			n += snprintf(line + n, sizeof(line) - (size_t)n, " %d", PI(i));
		n += snprintf(line + n, sizeof(line) - (size_t)n, " int");
		for (int i = 0; i < nintin && i < 6 && n < 150; i++)
			n += snprintf(line + n, sizeof(line) - (size_t)n, " %d", II(i));
		tos_log("%s", line);
		for (int k = 0; (op == 109 || op == 110 || op == 121) && k < 2; k++) {
			uint32_t f = mem_r32(contrl + 14 + 4u * (uint32_t)k);
			tos_log("  %s MFDB $%06X: addr $%06X %dx%d wdwidth %d stand %d planes %d",
				k ? "dst" : "src", f, mem_r32(f), (int16_t)mem_r16(f + 4),
				(int16_t)mem_r16(f + 6), (int16_t)mem_r16(f + 8),
				(int16_t)mem_r16(f + 10), (int16_t)mem_r16(f + 12));
		}
	}
	vdi_do(op, sub, handle, nptsin, nintin);
	if (M.trace) {
		char line[400];
		int nint = (int16_t)mem_r16(contrl + 8), npts = (int16_t)mem_r16(contrl + 4);
		int maxint = op == 1 || op == 100 || op == 102 ? 45 : 8;
		int n = snprintf(line, sizeof(line), "  -> int");
		for (int i = 0; i < nint && i < maxint && n < 380; i++)
			n += snprintf(line + n, sizeof(line) - (size_t)n, " %d", (int16_t)mem_r16(intout + 2u * (uint32_t)i));
		n += snprintf(line + n, sizeof(line) - (size_t)n, " pts");
		for (int i = 0; i < npts * 2 && i < 12 && n < 390; i++)
			n += snprintf(line + n, sizeof(line) - (size_t)n, " %d", (int16_t)mem_r16(ptsout + 2u * (uint32_t)i));
		tos_log("%s", line);
	}
}

static void vdi_do(int op, int sub, int handle, int nptsin, int nintin)
{
	(void)nptsin; (void)nintin;
	nout(0, 0);
	if (op == 1 || op == 100) {
		open_workstation(op == 100);
		return;
	}
	if (handle < 1 || handle >= MAX_WS || !ws[handle].used) {
		/* Calls on a closed workstation do nothing, as on TOS. */
		if (handle != 0 && M.trace)
			tos_log("VDI %d on unknown handle %d", op, handle);
		return;
	}
	cur = &ws[handle];

	switch (op) {
	case 2: case 101: ws[handle].used = false; break;  /* close */
	case 3: case 4: break;                             /* clear, update */
	case 5:                                            /* escapes */
		if (sub == 1 && st_screen_size) {                  /* vq_chcells */
			IO(0, 25); IO(1, M.rez == 0 ? 40 : 80); nout(0, 2);
		} else if (sub == 1) {
			IO(0, screen_h / 16); IO(1, screen_w / 8); nout(0, 2);
		}
		break;
	case 6: {                                          /* v_pline */
		struct poly p;
		read_poly(&p, nptsin, false);
		draw_to_targets(poly_bounds(&p, cur->line_width), cur_clip(), draw_pline, &p);
		break;
	}
	case 7: {                                          /* v_pmarker */
		struct poly p;
		read_poly(&p, nptsin, false);
		draw_to_targets(poly_bounds(&p, cur->mark_h), cur_clip(), draw_markers, &p);
		break;
	}
	case 8: {                                          /* v_gtext */
		uint8_t s[256];
		int n = nintin > 255 ? 255 : nintin;
		for (int i = 0; i < n; i++)
			s[i] = (uint8_t)II(i);
		text_at(PI(0), PI(1), s, n, 0, 0, 0);
		break;
	}
	case 9: {                                          /* v_fillarea */
		struct poly p;
		read_poly(&p, nptsin, true);
		draw_to_targets(poly_bounds(&p, 1), cur_clip(), draw_fillarea, &p);
		break;
	}
	case 11: {                                         /* GDPs */
		struct shape s = {0};
		switch (sub) {
		case 1:                                    /* v_bar */
			box_from_pts(&s, PI(0), PI(1), PI(2), PI(3));
			s.kind = 0; s.filled = true; s.perim = cur->fill_perim;
			do_shape(&s);
			break;
		case 2: case 3:                            /* v_arc, v_pieslice */
			s.kind = sub == 2 ? 2 : 3;
			s.x = PI(0); s.y = PI(1); s.rx = s.ry = PI(6);
			s.a1 = II(0) / 10.0; s.a2 = II(1) / 10.0;
			s.filled = sub == 3; s.perim = sub == 2 || cur->fill_perim;
			do_shape(&s);
			break;
		case 4:                                    /* v_circle */
			s.kind = 1; s.x = PI(0); s.y = PI(1); s.rx = s.ry = PI(4);
			s.filled = true; s.perim = cur->fill_perim;
			do_shape(&s);
			break;
		case 5:                                    /* v_ellipse */
			s.kind = 1; s.x = PI(0); s.y = PI(1); s.rx = PI(2); s.ry = PI(3);
			s.filled = true; s.perim = cur->fill_perim;
			do_shape(&s);
			break;
		case 6: case 7:                            /* v_ellarc, v_ellpie */
			s.kind = sub == 6 ? 2 : 3;
			s.x = PI(0); s.y = PI(1); s.rx = PI(2); s.ry = PI(3);
			s.a1 = II(0) / 10.0; s.a2 = II(1) / 10.0;
			s.filled = sub == 7; s.perim = sub == 6 || cur->fill_perim;
			do_shape(&s);
			break;
		case 8: case 9:                            /* v_rbox, v_rfbox */
			box_from_pts(&s, PI(0), PI(1), PI(2), PI(3));
			s.kind = 4; s.filled = sub == 9; s.perim = sub == 8 || cur->fill_perim;
			do_shape(&s);
			break;
		case 10: {                                 /* v_justified */
			uint8_t t[256];
			int n = nintin - 2 > 255 ? 255 : nintin - 2;
			for (int i = 0; i < n; i++)
				t[i] = (uint8_t)II(i + 2);
			text_at(PI(0), PI(1), t, n < 0 ? 0 : n, PI(2), II(0), II(1));
			break;
		}
		default: break;
		}
		break;
	}
	case 12: set_text_height(PI(1)); break;            /* vst_height */
	case 13:                                           /* vst_rotation */
		cur->rotation = ((II(0) + 450) / 900 % 4 + 4) % 4 * 900;
		IO(0, cur->rotation);
		nout(0, 1);
		break;
	case 14:                                           /* vs_color */
		if (II(0) >= 0 && II(0) < NCOLORS)
			for (int c = 0; c < 3; c++)
				palette[II(0)][c] = II(1 + c) < 0 ? 0 : II(1 + c) > 1000 ? 1000 : II(1 + c);
		break;
	case 15: cur->line_type = II(0) < 1 || II(0) > 7 ? 1 : II(0); IO(0, cur->line_type); nout(0, 1); break;
	case 16: cur->line_width = PI(0) < 1 ? 1 : PI(0) | 1; PO(0, cur->line_width); PO(1, 0); nout(1, 0); break;
	case 17: cur->line_color = II(0); IO(0, II(0)); nout(0, 1); break;
	case 18: cur->mark_type = II(0) < 1 || II(0) > 6 ? 3 : II(0); IO(0, cur->mark_type); nout(0, 1); break;
	case 19: cur->mark_h = PI(1) < 1 ? 1 : PI(1); PO(0, 0); PO(1, cur->mark_h); nout(1, 0); break;
	case 20: cur->mark_color = II(0); IO(0, II(0)); nout(0, 1); break;
	case 21: {                                         /* vst_font */
		int id = font_by_id(II(0))->id;
		if (!cur->fonts_loaded)
			id = 1;
		if (id != cur->font) {
			cur->font = id;
			set_text_points(cur->points);
		}
		IO(0, id);
		nout(0, 1);
		break;
	}
	case 22: cur->text_color = II(0); IO(0, II(0)); nout(0, 1); break;
	case 23: cur->fill_int = II(0) < 0 || II(0) > 4 ? 0 : II(0); IO(0, cur->fill_int); nout(0, 1); break;
	case 24: cur->fill_style = II(0) < 1 ? 1 : II(0); IO(0, cur->fill_style); nout(0, 1); break;
	case 25: cur->fill_color = II(0); IO(0, II(0)); nout(0, 1); break;
	case 26: {                                         /* vq_color */
		int i = II(0) & 15;
		IO(0, II(0)); IO(1, palette[i][0]); IO(2, palette[i][1]); IO(3, palette[i][2]);
		nout(0, 4);
		break;
	}
	case 32: cur->wrmode = II(0) < 1 || II(0) > 4 ? 1 : II(0); IO(0, cur->wrmode); nout(0, 1); break;
	case 33: case 34: case 36: case 37: break;          /* input modes */
	case 35:                                           /* vql_attributes */
		IO(0, cur->line_type); IO(1, cur->line_color); IO(2, cur->wrmode);
		IO(3, cur->line_beg); IO(4, cur->line_end);
		PO(0, cur->line_width); PO(1, 0);
		nout(1, 5);
		break;
	case 38:                                           /* vqt_attributes */
		report_size();
		IO(0, cur->font); IO(1, cur->text_color); IO(2, cur->rotation); IO(3, cur->halign);
		IO(4, cur->valign); IO(5, cur->wrmode);
		nout(2, 6);
		break;
	case 39:                                           /* vst_alignment */
		cur->halign = II(0) < 0 || II(0) > 2 ? 0 : II(0);
		cur->valign = II(1) < 0 || II(1) > 5 ? 0 : II(1);
		IO(0, cur->halign); IO(1, cur->valign);
		nout(0, 2);
		break;
	case 102:                                          /* vq_extnd */
		if (II(0) == 0) {
			open_workstation(true);
			/* open_workstation took a new handle; give it back. */
			int nh = (int16_t)mem_r16(contrl + 12);
			if (nh > 0)
				ws[nh].used = false;
			mem_w16(contrl + 12, (uint16_t)handle);
			cur = &ws[handle];
		} else {
			for (int i = 0; i < 45; i++)
				IO(i, 0);
			IO(0, 4);       /* screen type */
			IO(1, NCOLORS); /* background colours */
			IO(2, 0x3F);    /* text effects */
			IO(4, st_screen_size ? (M.rez == 0 ? 4 : M.rez == 1 ? 2 : 1) : PLANES);
			IO(5, 1);       /* lookup table */
			IO(6, 1000);    /* raster speed */
			IO(7, 1);       /* contour fill */
			IO(8, 1);       /* text rotation: right angles */
			IO(9, 4);       /* writing modes */
			IO(10, 2);      /* input: sample */
			IO(11, 1);      /* text alignment */
			IO(14, -1);     /* polygon points: no limit */
			IO(15, -1);     /* intin: no limit */
			IO(16, 2);      /* mouse buttons */
			IO(19, cur->clip_on);
			/* The clip rectangle, then nothing. */
			struct grect c = cur->clip_on ? cur->clip :
				(struct grect){0, 0, screen_w, screen_h};
			for (int i = 0; i < 12; i++)
				PO(i, 0);
			PO(0, c.x); PO(1, c.y);
			PO(2, c.x + c.w - 1); PO(3, c.y + c.h - 1);
			nout(6, 45);
		}
		break;
	case 104: cur->fill_perim = II(0) != 0; IO(0, cur->fill_perim); nout(0, 1); break;
	case 106: cur->effects = II(0) & 0x3F; IO(0, cur->effects); nout(0, 1); break;
	case 107: set_text_points(II(0)); break;           /* vst_point */
	case 108: cur->line_beg = II(0); cur->line_end = II(1); break;
	case 109: raster_copy(II(0), 0, 1, 0); break;       /* vro_cpyfm */
	case 110: vr_trnfm(); break;
	case 111: break;                                   /* vsc_form */
	case 112:                                          /* vsf_udpat */
		for (int i = 0; i < 16 && i < nintin; i++)
			cur->udpat[i] = (uint16_t)II(i);
		break;
	case 113: cur->udsty = (uint16_t)II(0); break;
	case 114: {                                        /* vr_recfl */
		struct shape s = {0};
		box_from_pts(&s, PI(0), PI(1), PI(2), PI(3));
		s.kind = 0; s.filled = true;
		do_shape(&s);
		break;
	}
	case 115: IO(0, 2); nout(0, 1); break;              /* vqin_mode: sample */
	case 116: {                                        /* vqt_extent */
		struct textop t;
		struct tmetrics m;
		t.n = nintin > 255 ? 255 : nintin < 0 ? 0 : nintin;
		for (int i = 0; i < t.n; i++)
			t.s[i] = (uint8_t)II(i);
		metrics_of(cur, &m);
		layout(&t, &m, 0, 0, 0);
		int w = (int)ceil(t.w), hh = m.cell_h;
		if (cur->effects & 1 && m.mono)
			w++;
		/* the text's corners, anticlockwise from its bottom left, turned
		 * with it (y up) and moved to sit in the box from 0,0 */
		int cx[4] = {0, w, w, 0}, cy[4] = {0, 0, hh, hh};
		for (int i = 0; i < 4; i++) {
			int x = cx[i], y = cy[i];
			switch (cur->rotation) {
			case 900: x = hh - cy[i]; y = cx[i]; break;
			case 1800: x = w - cx[i]; y = hh - cy[i]; break;
			case 2700: x = cy[i]; y = w - cx[i]; break;
			}
			PO(2 * i, x);
			PO(2 * i + 1, y);
		}
		nout(4, 0);
		break;
	}
	case 117: {                                        /* vqt_width */
		struct tmetrics m;
		metrics_of(cur, &m);
		int adv = text_advance((uint8_t)II(0));
		IO(0, adv < 0 ? -1 : II(0));
		PO(0, adv < 0 ? 0 : adv); PO(1, 0); PO(2, 0); PO(3, 0); PO(4, 0); PO(5, 0);
		nout(3, 1);
		break;
	}
	case 119:                                          /* vst_load_fonts */
		cur->fonts_loaded = true;
		IO(0, NFONTS - 1);
		nout(0, 1);
		break;
	case 120:                                          /* vst_unload_fonts */
		cur->fonts_loaded = false;
		if (cur->font != 1) {
			cur->font = 1;
			set_text_points(cur->points);
		}
		nout(0, 0);
		break;
	case 121: raster_copy(0, II(0), II(1), II(2)); break; /* vrt_cpyfm */
	case 122: gem_mouse_hide(false, nintin > 0 && II(0) == 0); break; /* v_show_c */
	case 123: gem_mouse_hide(true, false); break;      /* v_hide_c */
	case 124:                                          /* vq_mouse */
		IO(0, mouse_buttons); PO(0, mouse_x); PO(1, mouse_y);
		nout(1, 1);
		break;
	case 118: case 125: case 126: case 127:            /* vex_*: no vectors */
		mem_w32(contrl + 18, RTS_ADDR);
		if (op == 118) { IO(0, 20); nout(0, 1); }
		break;
	case 128: IO(0, kbd_state); nout(0, 1); break;      /* vq_key_s */
	case 129:                                          /* vs_clip */
		cur->clip_on = II(0) != 0;
		if (cur->clip_on) {
			int x1 = PI(0), y1 = PI(1), x2 = PI(2), y2 = PI(3);
			if (x2 < x1) { int t = x1; x1 = x2; x2 = t; }
			if (y2 < y1) { int t = y1; y1 = y2; y2 = t; }
			cur->clip = (struct grect){x1, y1, x2 - x1 + 1, y2 - y1 + 1};
		}
		break;
	case 130: {                                        /* vqt_name */
		int k = II(0);
		if (k < 1 || k > (cur->fonts_loaded ? NFONTS : 1))
			k = 1;
		const struct gdos_font *f = &gdos_fonts[k - 1];
		IO(0, f->id);
		size_t len = strlen(f->name);
		for (int i = 0; i < 32; i++)
			IO(1 + i, i < (int)len ? f->name[i] : 0);
		nout(0, 33);
		break;
	}
	case 131: {                                        /* vqt_fontinfo */
		struct tmetrics m;
		metrics_of(cur, &m);
		int below = m.cell_h - m.base - (m.mono ? 1 : 0);
		int fx = cur->effects;
		int extra = (fx & 1 && m.mono) ? 1 : 0;
		if (fx & 16)
			extra += 2;
		if (fx & 32)
			extra += m.cell_h >= 24 ? 2 : 1;
		int slant = fx & 4 ? m.base / 4 : 0;
		IO(0, 32); IO(1, 255);
		PO(0, m.maxw); PO(1, below);
		PO(2, extra); PO(3, below); PO(4, slant);
		PO(5, m.base - m.half); PO(6, slant); PO(7, m.base - valign_dy(&m, 2));
		PO(8, 0); PO(9, m.base);
		nout(5, 2);
		break;
	}
	default:
		if (M.trace)
			tos_log("VDI function %d is not supported yet", op);
		break;
	}
	(void)everywhere;
}
