/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
/*
 * Drawing: cairo-backed wlr_buffers, text, and the desktop pictograms.
 * The pictograms are drawn here from scratch so the desktop has its own
 * look rather than borrowing anyone's artwork.
 */
#include <drm_fourcc.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <pango/pangocairo.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>

#include "server.h"

const struct desk_colour desk_colours[] = {
	{"Green",  {0.133, 0.600, 0.200}},
	{"Meadow", {0.184, 0.490, 0.357}},
	{"Lagoon", {0.122, 0.435, 0.471}},
	{"Slate",  {0.270, 0.314, 0.361}},
	{"Plum",   {0.416, 0.290, 0.431}},
	{"Ember",  {0.659, 0.333, 0.200}},
	{"Paper",  {0.800, 0.792, 0.760}},
};
const int n_desk_colours = sizeof(desk_colours) / sizeof(desk_colours[0]);

struct theme theme = {
	.ink = {0.106, 0.110, 0.122},
	.paper = {0.988, 0.984, 0.976},
	.muted = {0.420, 0.430, 0.450},
	.stripe = {0.106, 0.110, 0.122},
	.select = {0.106, 0.110, 0.122},
	.accent = {0.184, 0.490, 0.357},
	.shadow = {0.0, 0.0, 0.0},
};

static const struct theme modern_theme = {
	.ink = {0.106, 0.110, 0.122},
	.paper = {0.988, 0.984, 0.976},
	.muted = {0.420, 0.430, 0.450},
	.stripe = {0.106, 0.110, 0.122},
	.select = {0.106, 0.110, 0.122},
	.accent = {0.184, 0.490, 0.357},
	.shadow = {0.0, 0.0, 0.0},
	.classic = false,
};

/* Classic: pure black on white, like a monochrome monitor. */
static const struct theme classic_theme = {
	.ink = {0.0, 0.0, 0.0},
	.paper = {1.0, 1.0, 1.0},
	.muted = {0.0, 0.0, 0.0},
	.stripe = {0.0, 0.0, 0.0},
	.select = {0.0, 0.0, 0.0},
	.accent = {0.0, 0.0, 0.0},
	.shadow = {0.0, 0.0, 0.0},
	.classic = true,
};

void theme_apply(const struct config *cfg)
{
	theme = cfg->classic ? classic_theme : modern_theme;
}

int scrollbar_w(void)
{
	return theme.classic ? 18 : 12;
}

struct ui_buffer {
	struct wlr_buffer base;
	cairo_surface_t *surface;
};

static void ui_buffer_destroy(struct wlr_buffer *b)
{
	struct ui_buffer *ub = wl_container_of(b, ub, base);
	cairo_surface_destroy(ub->surface);
	free(ub);
}

static bool ui_buffer_begin(struct wlr_buffer *b, uint32_t flags, void **data,
		uint32_t *format, size_t *stride)
{
	(void)flags;
	struct ui_buffer *ub = wl_container_of(b, ub, base);
	*data = cairo_image_surface_get_data(ub->surface);
	*format = DRM_FORMAT_ARGB8888;
	*stride = cairo_image_surface_get_stride(ub->surface);
	return true;
}

static void ui_buffer_end(struct wlr_buffer *b)
{
	(void)b;
}

static const struct wlr_buffer_impl ui_buffer_impl = {
	.destroy = ui_buffer_destroy,
	.begin_data_ptr_access = ui_buffer_begin,
	.end_data_ptr_access = ui_buffer_end,
};

bool ui_canvas_begin(struct ui_canvas *c, int w, int h)
{
	memset(c, 0, sizeof(*c));
	if (w <= 0 || h <= 0)
		return false;
	struct ui_buffer *ub = calloc(1, sizeof(*ub));
	if (!ub)
		return false;
	ub->surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (cairo_surface_status(ub->surface) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(ub->surface);
		free(ub);
		return false;
	}
	wlr_buffer_init(&ub->base, &ui_buffer_impl, w, h);
	c->buffer = &ub->base;
	c->surface = ub->surface;
	c->cr = cairo_create(ub->surface);
	if (theme.classic)
		cairo_set_antialias(c->cr, CAIRO_ANTIALIAS_NONE);
	c->w = w;
	c->h = h;
	return true;
}

void ui_canvas_end(struct ui_canvas *c, struct wlr_scene_buffer *node)
{
	if (!c->buffer)
		return;
	cairo_destroy(c->cr);
	cairo_surface_flush(c->surface);
	wlr_scene_buffer_set_buffer(node, c->buffer);
	wlr_buffer_drop(c->buffer);
	c->buffer = NULL;
}

void ui_set(cairo_t *cr, struct rgb c)
{
	cairo_set_source_rgb(cr, c.r, c.g, c.b);
}

static PangoLayout *layout_for(cairo_t *cr, const char *text, int size, bool bold)
{
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_new();
	if (theme.classic) {
		/* A fixed-width face drawn without smoothing, for the chunky
		 * feel of a bitmap system font. */
		cairo_font_options_t *fo = cairo_font_options_create();
		cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_NONE);
		cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_FULL);
		cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_ON);
		pango_cairo_context_set_font_options(pango_layout_get_context(layout), fo);
		pango_layout_context_changed(layout);
		cairo_font_options_destroy(fo);
		pango_font_description_set_family(fd,
			"DejaVu Sans Mono, Noto Sans Mono, Liberation Mono, monospace");
		pango_font_description_set_absolute_size(fd, (size + 1) * PANGO_SCALE);
		pango_font_description_set_weight(fd, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
	} else {
		pango_font_description_set_family(fd, "Inter, Noto Sans, DejaVu Sans, sans-serif");
		pango_font_description_set_absolute_size(fd, size * PANGO_SCALE);
		pango_font_description_set_weight(fd, bold ? PANGO_WEIGHT_SEMIBOLD : PANGO_WEIGHT_NORMAL);
	}
	pango_layout_set_font_description(layout, fd);
	pango_font_description_free(fd);
	pango_layout_set_text(layout, text, -1);
	return layout;
}

int ui_text_width(cairo_t *cr, const char *text, int size, bool bold)
{
	PangoLayout *layout = layout_for(cr, text, size, bold);
	int w, h;
	pango_layout_get_pixel_size(layout, &w, &h);
	g_object_unref(layout);
	return w;
}

static void draw_layout(cairo_t *cr, PangoLayout *layout, double x, double y,
		struct rgb colour)
{
	ui_set(cr, colour);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
}

void ui_text(cairo_t *cr, const char *text, double x, double y, int size,
		bool bold, struct rgb colour)
{
	PangoLayout *layout = layout_for(cr, text, size, bold);
	draw_layout(cr, layout, x, y, colour);
	g_object_unref(layout);
}

void ui_text_ellipsized(cairo_t *cr, const char *text, double x, double y,
		int max_w, int size, bool bold, struct rgb colour)
{
	PangoLayout *layout = layout_for(cr, text, size, bold);
	pango_layout_set_width(layout, max_w * PANGO_SCALE);
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	draw_layout(cr, layout, x, y, colour);
	g_object_unref(layout);
}

void ui_text_centered(cairo_t *cr, const char *text, double cx, double y,
		int max_w, int size, bool bold, struct rgb colour)
{
	PangoLayout *layout = layout_for(cr, text, size, bold);
	pango_layout_set_width(layout, max_w * PANGO_SCALE);
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_MIDDLE);
	pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
	draw_layout(cr, layout, cx - max_w / 2.0, y, colour);
	g_object_unref(layout);
}

/* A one-pixel checkerboard of two colours: the classic 50% grey of a
 * monochrome screen. Drawn per pixel so it stays crisp. */
void ui_dither(cairo_t *cr, double x, double y, double w, double h, struct rgb a,
		struct rgb b)
{
	if (w <= 0 || h <= 0)
		return;
	cairo_surface_t *tile = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 2, 2);
	cairo_t *t = cairo_create(tile);
	ui_set(t, a);
	cairo_paint(t);
	ui_set(t, b);
	cairo_rectangle(t, 1, 0, 1, 1);
	cairo_rectangle(t, 0, 1, 1, 1);
	cairo_fill(t);
	cairo_destroy(t);
	cairo_pattern_t *pat = cairo_pattern_create_for_surface(tile);
	cairo_pattern_set_extend(pat, CAIRO_EXTEND_REPEAT);
	cairo_pattern_set_filter(pat, CAIRO_FILTER_NEAREST);
	cairo_save(cr);
	cairo_set_source(cr, pat);
	cairo_rectangle(cr, x, y, w, h);
	cairo_fill(cr);
	cairo_restore(cr);
	cairo_pattern_destroy(pat);
	cairo_surface_destroy(tile);
}

/* Fine horizontal lines, our nod to GEM's patterned active title bar.
 * The classic look fills the space with a dither instead. */
void ui_stripes(cairo_t *cr, double x, double y, double w, double h)
{
	if (w <= 0)
		return;
	if (theme.classic) {
		ui_dither(cr, x, y, w, h, theme.paper, theme.stripe);
		return;
	}
	ui_set(cr, theme.stripe);
	cairo_set_line_width(cr, 1);
	for (double yy = y + 1.5; yy < y + h; yy += 3) {
		cairo_move_to(cr, x, yy);
		cairo_line_to(cr, x + w, yy);
	}
	cairo_stroke(cr);
}

void ui_label(cairo_t *cr, const char *text, double cx, double y, int max_w,
		bool selected, bool on_desk)
{
	int tw = ui_text_width(cr, text, 12, false);
	if (tw > max_w)
		tw = max_w;
	double pad = 4;
	if (theme.classic && (selected || on_desk)) {
		/* a plain box, inverted when selected */
		ui_set(cr, selected ? theme.select : theme.paper);
		cairo_rectangle(cr, round(cx - tw / 2.0 - pad), y, tw + pad * 2, 17);
		cairo_fill(cr);
	} else if (selected || on_desk) {
		/* a pill behind the label: inverted when selected */
		double bx = cx - tw / 2.0 - pad, bw = tw + pad * 2;
		double r = 3;
		cairo_new_sub_path(cr);
		cairo_arc(cr, bx + bw - r, y + r, r, -M_PI / 2, 0);
		cairo_arc(cr, bx + bw - r, y + 17 - r, r, 0, M_PI / 2);
		cairo_arc(cr, bx + r, y + 17 - r, r, M_PI / 2, M_PI);
		cairo_arc(cr, bx + r, y + r, r, M_PI, 3 * M_PI / 2);
		cairo_close_path(cr);
		if (selected)
			ui_set(cr, theme.select);
		else
			cairo_set_source_rgba(cr, theme.paper.r, theme.paper.g, theme.paper.b, 0.92);
		cairo_fill(cr);
	}
	ui_text_centered(cr, text, cx, y + 1, max_w, 12, false,
		selected ? theme.paper : theme.ink);
}

/* ---- pictograms ---------------------------------------------------------
 * All icons are drawn on a 48 unit grid, then scaled. Ink outlines, paper
 * fill and one accent detail; selected icons swap paper for ink.
 */

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
	if (theme.classic) {
		cairo_rectangle(cr, x, y, w, h);
		return;
	}
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static void fill_stroke(cairo_t *cr, struct rgb fill, struct rgb ink)
{
	ui_set(cr, fill);
	cairo_fill_preserve(cr);
	ui_set(cr, ink);
	cairo_stroke(cr);
}

static void icon_folder(cairo_t *cr, struct rgb f, struct rgb ink, struct rgb acc)
{
	cairo_move_to(cr, 5, 13);
	cairo_line_to(cr, 5, 10);
	cairo_line_to(cr, 8, 7);
	cairo_line_to(cr, 18, 7);
	cairo_line_to(cr, 21, 11);
	cairo_line_to(cr, 43, 11);
	cairo_line_to(cr, 43, 40);
	cairo_line_to(cr, 5, 40);
	cairo_close_path(cr);
	fill_stroke(cr, f, ink);
	cairo_rectangle(cr, 5, 16, 38, 24);
	fill_stroke(cr, f, ink);
	ui_set(cr, acc);
	cairo_rectangle(cr, 9, 20, 10, 3);
	cairo_fill(cr);
}

static void icon_page(cairo_t *cr, struct rgb f, struct rgb ink)
{
	cairo_move_to(cr, 11, 4);
	cairo_line_to(cr, 30, 4);
	cairo_line_to(cr, 38, 12);
	cairo_line_to(cr, 38, 44);
	cairo_line_to(cr, 11, 44);
	cairo_close_path(cr);
	fill_stroke(cr, f, ink);
	cairo_move_to(cr, 30, 4);
	cairo_line_to(cr, 30, 12);
	cairo_line_to(cr, 38, 12);
	cairo_stroke(cr);
}

static void icon_file(cairo_t *cr, enum fs_kind kind, struct rgb f, struct rgb ink,
		struct rgb acc)
{
	icon_page(cr, f, ink);
	switch (kind) {
	case KIND_TEXT:
		cairo_set_line_width(cr, 1.5);
		ui_set(cr, ink);
		for (int i = 0; i < 5; i++) {
			cairo_move_to(cr, 16, 19 + i * 5);
			cairo_line_to(cr, i == 4 ? 26 : 33, 19 + i * 5);
		}
		cairo_stroke(cr);
		break;
	case KIND_IMAGE:
		ui_set(cr, acc);
		cairo_move_to(cr, 15, 38);
		cairo_line_to(cr, 22, 27);
		cairo_line_to(cr, 27, 33);
		cairo_line_to(cr, 30, 29);
		cairo_line_to(cr, 35, 38);
		cairo_close_path(cr);
		cairo_fill(cr);
		cairo_arc(cr, 31, 20, 3, 0, 2 * M_PI);
		cairo_fill(cr);
		break;
	case KIND_AUDIO:
		ui_set(cr, acc);
		cairo_arc(cr, 20, 34, 3.5, 0, 2 * M_PI);
		cairo_fill(cr);
		cairo_arc(cr, 30, 31, 3.5, 0, 2 * M_PI);
		cairo_fill(cr);
		cairo_set_line_width(cr, 2);
		cairo_move_to(cr, 23.5, 34);
		cairo_line_to(cr, 23.5, 19);
		cairo_line_to(cr, 33.5, 16);
		cairo_line_to(cr, 33.5, 31);
		cairo_stroke(cr);
		break;
	case KIND_VIDEO:
		ui_set(cr, acc);
		cairo_move_to(cr, 19, 20);
		cairo_line_to(cr, 32, 28);
		cairo_line_to(cr, 19, 36);
		cairo_close_path(cr);
		cairo_fill(cr);
		break;
	case KIND_ARCHIVE:
		ui_set(cr, acc);
		for (int i = 0; i < 6; i++)
			cairo_rectangle(cr, i % 2 ? 22 : 25, 8 + i * 4, 3, 4);
		cairo_fill(cr);
		cairo_rectangle(cr, 21.5, 33, 7, 6);
		ui_set(cr, ink);
		cairo_stroke(cr);
		break;
	default:
		break;
	}
}

static void icon_app(cairo_t *cr, struct rgb f, struct rgb ink, struct rgb acc)
{
	rrect(cr, 5, 8, 38, 32, 3);
	fill_stroke(cr, f, ink);
	cairo_rectangle(cr, 5, 8, 38, 7);
	ui_set(cr, ink);
	cairo_fill(cr);
	ui_set(cr, acc);
	cairo_rectangle(cr, 11, 21, 11, 13);
	cairo_fill(cr);
	ui_set(cr, ink);
	cairo_set_line_width(cr, 1.5);
	cairo_move_to(cr, 26, 23); cairo_line_to(cr, 37, 23);
	cairo_move_to(cr, 26, 28); cairo_line_to(cr, 37, 28);
	cairo_move_to(cr, 26, 33); cairo_line_to(cr, 33, 33);
	cairo_stroke(cr);
}

static void icon_drive(cairo_t *cr, enum fs_kind kind, struct rgb f, struct rgb ink,
		struct rgb acc)
{
	if (kind == KIND_REMOVABLE) {
		/* a memory card / stick */
		cairo_move_to(cr, 12, 6);
		cairo_line_to(cr, 30, 6);
		cairo_line_to(cr, 37, 13);
		cairo_line_to(cr, 37, 42);
		cairo_line_to(cr, 12, 42);
		cairo_close_path(cr);
		fill_stroke(cr, f, ink);
		ui_set(cr, acc);
		for (int i = 0; i < 4; i++)
			cairo_rectangle(cr, 16 + i * 4.5, 9, 2.5, 7);
		cairo_fill(cr);
		cairo_rectangle(cr, 16, 26, 17, 10);
		ui_set(cr, ink);
		cairo_stroke(cr);
		return;
	}
	/* a drive box with a slot and a light */
	rrect(cr, 4, 14, 40, 22, 4);
	fill_stroke(cr, f, ink);
	cairo_move_to(cr, 4, 29);
	cairo_line_to(cr, 44, 29);
	cairo_stroke(cr);
	ui_set(cr, acc);
	cairo_rectangle(cr, 34, 31.5, 6, 2.5);
	cairo_fill(cr);
	if (kind == KIND_HOME) {
		/* a little house on the front */
		ui_set(cr, ink);
		cairo_move_to(cr, 10, 24);
		cairo_line_to(cr, 15, 19);
		cairo_line_to(cr, 20, 24);
		cairo_stroke(cr);
		cairo_rectangle(cr, 12, 23, 6, 4);
		cairo_stroke(cr);
	} else {
		ui_set(cr, ink);
		cairo_set_line_width(cr, 1.5);
		cairo_move_to(cr, 10, 21); cairo_line_to(cr, 26, 21);
		cairo_stroke(cr);
	}
}

static void icon_trash(cairo_t *cr, bool full, struct rgb f, struct rgb ink,
		struct rgb acc)
{
	if (full) {
		/* sheets of paper poking out of the top */
		cairo_save(cr);
		cairo_translate(cr, 19, 9);
		cairo_rotate(cr, -0.35);
		cairo_rectangle(cr, -6, -6, 12, 12);
		fill_stroke(cr, f, ink);
		cairo_restore(cr);
		cairo_save(cr);
		cairo_translate(cr, 29, 8);
		cairo_rotate(cr, 0.3);
		cairo_rectangle(cr, -6, -7, 12, 13);
		fill_stroke(cr, acc, ink);
		cairo_restore(cr);
	}
	cairo_move_to(cr, 11, 15);
	cairo_line_to(cr, 37, 15);
	cairo_line_to(cr, 34, 44);
	cairo_line_to(cr, 14, 44);
	cairo_close_path(cr);
	fill_stroke(cr, f, ink);
	rrect(cr, 8, 11, 32, 4, 1.5);
	fill_stroke(cr, f, ink);
	cairo_set_line_width(cr, 1.5);
	for (int i = 0; i < 3; i++) {
		cairo_move_to(cr, 18 + i * 6, 20);
		cairo_line_to(cr, 18.5 + i * 5.5, 39);
	}
	cairo_stroke(cr);
}

static void icon_programs(cairo_t *cr, struct rgb f, struct rgb ink, struct rgb acc)
{
	for (int i = 0; i < 4; i++) {
		double x = 6 + (i % 2) * 19, y = 6 + (i / 2) * 19;
		rrect(cr, x, y, 16, 16, 3);
		fill_stroke(cr, i == 0 ? acc : f, ink);
	}
}

void ui_icon(cairo_t *cr, enum fs_kind kind, double x, double y, double size,
		bool selected)
{
	struct rgb ink = theme.ink;
	struct rgb fill = selected ? theme.ink : theme.paper;
	struct rgb acc = selected ? theme.paper : theme.accent;
	struct rgb line = selected ? theme.paper : theme.ink;
	cairo_save(cr);
	cairo_translate(cr, x, y);
	cairo_scale(cr, size / 48.0, size / 48.0);
	cairo_set_line_width(cr, 2);
	cairo_set_line_join(cr, theme.classic ? CAIRO_LINE_JOIN_MITER : CAIRO_LINE_JOIN_ROUND);
	cairo_set_line_cap(cr, theme.classic ? CAIRO_LINE_CAP_SQUARE : CAIRO_LINE_CAP_ROUND);
	(void)ink;
	switch (kind) {
	case KIND_FOLDER: icon_folder(cr, fill, line, acc); break;
	case KIND_APP: icon_app(cr, fill, line, acc); break;
	case KIND_DRIVE: case KIND_HOME: case KIND_REMOVABLE:
		icon_drive(cr, kind, fill, line, acc); break;
	case KIND_TRASH: icon_trash(cr, false, fill, line, acc); break;
	case KIND_TRASH_FULL: icon_trash(cr, true, fill, line, acc); break;
	case KIND_PROGRAMS: icon_programs(cr, fill, line, acc); break;
	default: icon_file(cr, kind, fill, line, acc); break;
	}
	cairo_restore(cr);
}
