/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * Alert boxes: an icon, a few lines of text and up to three buttons, the
 * default one drawn with a heavier outline as GEM's form_alert did.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wlr/types/wlr_scene.h>

#include "server.h"

#define BTN_H 28
#define BTN_MIN_W 84

static void layout_buttons(struct gwin *w, cairo_t *cr)
{
	struct alert_state *a = w->alert;
	int x = w->w - 16;
	for (int i = a->n_buttons - 1; i >= 0; i--) {
		int bw = ui_text_width(cr, a->buttons[i], 13, true) + 28;
		if (bw < BTN_MIN_W)
			bw = BTN_MIN_W;
		x -= bw;
		a->button_box[i] = (struct wlr_box){x, w->h - BTN_H - 14, bw, BTN_H};
		x -= 10;
	}
}

static void draw_glyph(cairo_t *cr, char icon, double x, double y)
{
	cairo_save(cr);
	cairo_translate(cr, x, y);
	cairo_set_line_width(cr, 2);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	if (icon == '!') {
		cairo_move_to(cr, 20, 2);
		cairo_line_to(cr, 38, 36);
		cairo_line_to(cr, 2, 36);
		cairo_close_path(cr);
		ui_set(cr, theme.accent);
		cairo_fill_preserve(cr);
		ui_set(cr, theme.ink);
		cairo_stroke(cr);
		ui_set(cr, theme.paper);
		cairo_rectangle(cr, 18.5, 13, 3, 12);
		cairo_rectangle(cr, 18.5, 28, 3, 3);
		cairo_fill(cr);
	} else {
		cairo_arc(cr, 20, 20, 17, 0, 2 * M_PI);
		ui_set(cr, theme.accent);
		cairo_fill_preserve(cr);
		ui_set(cr, theme.ink);
		cairo_stroke(cr);
		ui_text(cr, icon == '?' ? "?" : "i", icon == '?' ? 14 : 17, 6, 22, true,
			theme.paper);
	}
	cairo_restore(cr);
}

void alert_redraw(struct gwin *w)
{
	struct alert_state *a = w->alert;
	if (!a)
		return;
	struct ui_canvas c;
	if (!ui_canvas_begin(&c, w->w, w->h))
		return;
	cairo_t *cr = c.cr;
	ui_set(cr, theme.paper);
	cairo_paint(cr);
	draw_glyph(cr, a->icon, 18, 18);
	for (int i = 0; i < a->n_lines; i++)
		ui_text(cr, a->lines[i], 76, 18 + i * 19, 13, i == 0 && a->n_lines > 2,
			theme.ink);
	layout_buttons(w, cr);
	for (int i = 0; i < a->n_buttons; i++) {
		struct wlr_box b = a->button_box[i];
		bool pressed = a->pressed == i;
		double r = theme.classic ? 0.01 : 5;
		cairo_new_sub_path(cr);
		cairo_arc(cr, b.x + b.width - r, b.y + r, r, -M_PI / 2, 0);
		cairo_arc(cr, b.x + b.width - r, b.y + b.height - r, r, 0, M_PI / 2);
		cairo_arc(cr, b.x + r, b.y + b.height - r, r, M_PI / 2, M_PI);
		cairo_arc(cr, b.x + r, b.y + r, r, M_PI, 3 * M_PI / 2);
		cairo_close_path(cr);
		ui_set(cr, pressed ? theme.ink : theme.paper);
		cairo_fill_preserve(cr);
		ui_set(cr, theme.ink);
		cairo_set_line_width(cr, i == a->default_button ?
			(theme.classic ? 3 : 2.5) : 1);
		cairo_stroke(cr);
		int tw = ui_text_width(cr, a->buttons[i], 13, true);
		ui_text(cr, a->buttons[i], b.x + (b.width - tw) / 2.0, b.y + 6, 13, true,
			pressed ? theme.paper : theme.ink);
	}
	ui_canvas_end(&c, w->body);
}

struct gwin *alert_show(struct server *s, char icon, const char *title,
		const char *text, const char *buttons, enum alert_action action)
{
	struct alert_state *a = calloc(1, sizeof(*a));
	if (!a)
		return NULL;
	a->icon = icon;
	a->action = action;
	a->pressed = -1;
	/* split text into lines */
	const char *p = text;
	while (*p && a->n_lines < ALERT_MAX_LINES) {
		const char *nl = strchr(p, '\n');
		size_t n = nl ? (size_t)(nl - p) : strlen(p);
		snprintf(a->lines[a->n_lines++], sizeof(a->lines[0]), "%.*s", (int)n, p);
		p += n;
		if (*p == '\n')
			p++;
	}
	p = buttons;
	while (*p && a->n_buttons < ALERT_MAX_BUTTONS) {
		const char *bar = strchr(p, '|');
		size_t n = bar ? (size_t)(bar - p) : strlen(p);
		snprintf(a->buttons[a->n_buttons++], sizeof(a->buttons[0]), "%.*s",
			(int)n, p);
		p += n;
		if (*p == '|')
			p++;
	}
	a->default_button = action == ALERT_EMPTY_TRASH ? 1 : 0;

	/* measure */
	cairo_surface_t *scratch = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(scratch);
	int tw = 0;
	for (int i = 0; i < a->n_lines; i++) {
		int lw = ui_text_width(cr, a->lines[i], 13, i == 0);
		if (lw > tw)
			tw = lw;
	}
	cairo_destroy(cr);
	cairo_surface_destroy(scratch);
	int w = tw + 76 + 24;
	if (w < 340)
		w = 340;
	if (w > 720)
		w = 720;
	int h = 18 + a->n_lines * 19 + 18 + BTN_H + 14;
	if (h < 120)
		h = 120;

	struct gwin *win = gwin_create(s, GWIN_ALERT, w, h, title);
	if (!win) {
		free(a);
		return NULL;
	}
	win->alert = a;
	struct wlr_box area = usable_area(s);
	struct wlr_box fb = gwin_frame_box(win);
	gwin_set_pos(win, area.x + (area.width - fb.width) / 2,
		area.y + (area.height - fb.height) / 3);
	gwin_focus(win);
	alert_redraw(win);
	return win;
}

void alert_free(struct gwin *w)
{
	struct alert_state *a = w->alert;
	for (int i = 0; i < a->n_paths; i++)
		free(a->paths[i]);
	free(a->paths);
	free(a);
	w->alert = NULL;
}

static void choose(struct gwin *w, int button)
{
	struct server *s = w->server;
	struct alert_state *a = w->alert;
	enum alert_action action = button == 0 ? a->action : ALERT_NONE;
	char **paths = a->paths;
	int n = a->n_paths;
	a->paths = NULL;
	a->n_paths = 0;
	gwin_destroy(w);

	switch (action) {
	case ALERT_EMPTY_TRASH:
		fs_empty_trash(s->home);
		desktop_rescan(s);
		folders_refresh_all(s);
		break;
	case ALERT_QUIT:
		server_quit(s);
		break;
	case ALERT_TRASH_SELECTION:
		for (int i = 0; i < n; i++) {
			if (fs_trash(paths[i], s->home) == EXDEV) {
				char *argv[] = {"gio", "trash", paths[i], NULL};
				spawn_argv(argv);
			}
		}
		desktop_rescan(s);
		folders_refresh_all(s);
		break;
	case ALERT_NONE:
		break;
	}
	for (int i = 0; i < n; i++)
		free(paths[i]);
	free(paths);
}

static int button_at(struct gwin *w, double lx, double ly)
{
	struct alert_state *a = w->alert;
	for (int i = 0; i < a->n_buttons; i++) {
		struct wlr_box b = a->button_box[i];
		if (lx >= b.x && lx < b.x + b.width && ly >= b.y && ly < b.y + b.height)
			return i;
	}
	return -1;
}

void alert_button(struct gwin *w, double lx, double ly, bool pressed)
{
	struct alert_state *a = w->alert;
	if (!a)
		return;
	int b = button_at(w, lx, ly);
	if (pressed) {
		a->pressed = b;
		alert_redraw(w);
		return;
	}
	int was = a->pressed;
	a->pressed = -1;
	if (was >= 0 && was == b) {
		choose(w, b);
		return;
	}
	alert_redraw(w);
}

bool alert_key(struct gwin *w, xkb_keysym_t sym)
{
	struct alert_state *a = w->alert;
	switch (sym) {
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		choose(w, a->default_button);
		return true;
	case XKB_KEY_Escape:
		choose(w, a->n_buttons - 1);
		return true;
	case XKB_KEY_Tab:
	case XKB_KEY_Right:
		a->default_button = (a->default_button + 1) % a->n_buttons;
		alert_redraw(w);
		return true;
	case XKB_KEY_Left:
		a->default_button = (a->default_button + a->n_buttons - 1) % a->n_buttons;
		alert_redraw(w);
		return true;
	default:
		return false;
	}
}
