/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * Windows: application (xdg-shell) windows and GEM Desktop's own folder and
 * alert windows share one frame, stacking order and focus model.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>

#include "compat.h"
#include "server.h"

/* ---- geometry ----------------------------------------------------------- */

static void insets(struct gwin *win, int *l, int *t, int *r, int *b)
{
	if (win->type == GWIN_CLIENT && (!win->ssd || win->fullscreen)) {
		*l = *t = *r = *b = 0;
		return;
	}
	*l = *r = *b = BORDER;
	*t = FRAME_TOP;
}

struct wlr_box gwin_frame_box(struct gwin *win)
{
	int l, t, r, b;
	insets(win, &l, &t, &r, &b);
	return (struct wlr_box){win->x, win->y, win->w + l + r, win->h + t + b};
}

struct wlr_box usable_area(struct server *s)
{
	struct wlr_box a = s->screen;
	a.y += MENU_H;
	a.height -= MENU_H;
	return a;
}

static bool has_frame(struct gwin *win)
{
	return !(win->type == GWIN_CLIENT && (!win->ssd || win->fullscreen));
}

/* ---- frame drawing ------------------------------------------------------ */

static void draw_close_box(cairo_t *cr, double x, double y, bool active)
{
	ui_bevel(cr, x, y, 18, 18, false);
	if (!active)
		return;
	ui_set(cr, theme.ink);
	cairo_set_line_width(cr, 1.6);
	cairo_move_to(cr, x + 5.5, y + 5.5);
	cairo_line_to(cr, x + 12.5, y + 12.5);
	cairo_move_to(cr, x + 12.5, y + 5.5);
	cairo_line_to(cr, x + 5.5, y + 12.5);
	cairo_stroke(cr);
}

/* A window that keeps one size (min = max) has no full box. */
static bool has_full_box(struct gwin *win)
{
	if (win->type == GWIN_ALERT)
		return false;
	if (win->type == GWIN_CLIENT && win->xdg) {
		struct wlr_xdg_toplevel_state *st = &win->xdg->current;
		if (st->min_width > 0 && st->min_width == st->max_width &&
				st->min_height > 0 && st->min_height == st->max_height)
			return false;
	}
	return true;
}

static void draw_full_box(cairo_t *cr, double x, double y, bool active, bool max)
{
	ui_bevel(cr, x, y, 18, 18, false);
	if (!active)
		return;
	ui_set(cr, theme.ink);
	cairo_set_line_width(cr, 1);
	if (max) {
		cairo_rectangle(cr, x + 6.5, y + 6.5, 5, 5);
	} else {
		cairo_rectangle(cr, x + 4.5, y + 4.5, 9, 9);
		cairo_stroke(cr);
		cairo_rectangle(cr, x + 4.5, y + 4.5, 4, 4);
		cairo_fill(cr);
		return;
	}
	cairo_stroke(cr);
}

void gwin_redraw_frame(struct gwin *win)
{
	if (!has_frame(win)) {
		wlr_scene_node_set_enabled(&win->frame->node, false);
		return;
	}
	wlr_scene_node_set_enabled(&win->frame->node, true);
	struct wlr_box fb = gwin_frame_box(win);
	int W = fb.width + SHADOW, H = fb.height + SHADOW;
	struct ui_canvas c;
	if (!ui_canvas_begin(&c, W, H))
		return;
	cairo_t *cr = c.cr;

	/* hard drop shadow */
	cairo_set_source_rgba(cr, 0, 0, 0, win->active ? 0.35 : 0.2);
	cairo_rectangle(cr, SHADOW, SHADOW, fb.width, fb.height);
	cairo_fill(cr);

	/* paper and outline */
	ui_set(cr, theme.paper);
	cairo_rectangle(cr, 0, 0, fb.width, fb.height);
	cairo_fill(cr);
	ui_set(cr, win->active ? theme.ink : theme.muted);
	cairo_set_line_width(cr, 1);
	cairo_rectangle(cr, 0.5, 0.5, fb.width - 1, fb.height - 1);
	cairo_stroke(cr);

	/* title bar: a raised grey bar, as on a colour TOS desktop, with the
	 * close box at the left and the full box at the right */
	ui_bevel(cr, 0, 0, fb.width, FRAME_TOP, false);
	if (!win->active) {
		/* an inactive title bar lies flat and pale */
		ui_set(cr, theme.face);
		cairo_rectangle(cr, 1, 1, fb.width - 2, FRAME_TOP - 2);
		cairo_fill(cr);
		ui_set(cr, theme.muted);
		cairo_rectangle(cr, 0.5, 0.5, fb.width - 1, FRAME_TOP - 1);
		cairo_stroke(cr);
	}
	double by = (FRAME_TOP - 18) / 2.0;
	draw_close_box(cr, 4, by, win->active);
	if (has_full_box(win))
		draw_full_box(cr, fb.width - 4 - 18, by, win->active,
			win->maximized);

	int left = 4 + 18 + 6, right = fb.width - 4 - 18 - 6;
	int avail = right - left;
	const char *title = win->title[0] ? win->title : "Untitled";
	int tw = ui_text_width(cr, title, 13, true);
	if (tw > avail - 24)
		tw = avail - 24;
	if (tw < 0)
		tw = 0;
	double tx = left + (avail - tw) / 2.0;
	if (win->active) {
		ui_stripes(cr, left, BORDER + 6, tx - 10 - left, TITLE_H - 12);
		ui_stripes(cr, tx + tw + 10, BORDER + 6, right - (tx + tw + 10),
			TITLE_H - 12);
	}
	/* the outline goes on top, so the window keeps a crisp black edge */
	ui_set(cr, win->active ? theme.ink : theme.muted);
	cairo_rectangle(cr, 0.5, 0.5, fb.width - 1, fb.height - 1);
	cairo_stroke(cr);
	ui_text_ellipsized(cr, title, tx, BORDER + (TITLE_H - 17) / 2.0, tw + 1, 13,
		true, win->active ? theme.ink : theme.muted);

	ui_canvas_end(&c, win->frame);
	win->frame_dirty = false;
}

/* ---- creation / stacking ------------------------------------------------ */

struct gwin *gwin_create(struct server *s, enum gwin_type type, int w, int h,
		const char *title)
{
	struct gwin *win = calloc(1, sizeof(*win));
	if (!win)
		return NULL;
	win->server = s;
	win->type = type;
	win->w = w;
	win->h = h;
	win->tree = wlr_scene_tree_create(s->layer_windows);
	win->tree->node.data = win;
	win->frame = wlr_scene_buffer_create(win->tree, NULL);
	if (type != GWIN_CLIENT) {
		win->body = wlr_scene_buffer_create(win->tree, NULL);
		wlr_scene_node_set_position(&win->body->node, BORDER, FRAME_TOP);
	}
	snprintf(win->title, sizeof(win->title), "%s", title ? title : "");
	wl_list_insert(&s->windows, &win->link);
	return win;
}

void gwin_set_title(struct gwin *win, const char *title)
{
	snprintf(win->title, sizeof(win->title), "%s", title ? title : "");
	gwin_redraw_frame(win);
}

/* Client windows that belong to another (dialogs, with xdg set_parent). */
static struct gwin *client_parent(struct gwin *win)
{
	if (win->type != GWIN_CLIENT || !win->xdg || !win->xdg->parent)
		return NULL;
	struct gwin *w;
	wl_list_for_each(w, &win->server->windows, link)
		if (w->type == GWIN_CLIENT && w->xdg == win->xdg->parent)
			return w;
	return NULL;
}

static struct gwin *client_child(struct gwin *win)
{
	struct gwin *w;
	wl_list_for_each(w, &win->server->windows, link)
		if (w != win && w->mapped && client_parent(w) == win)
			return w;
	return NULL;
}

void gwin_raise(struct gwin *win)
{
	wl_list_remove(&win->link);
	wl_list_insert(&win->server->windows, &win->link);
	wlr_scene_node_raise_to_top(&win->tree->node);
}

static void body_redraw(struct gwin *win)
{
	if (win->type == GWIN_FOLDER)
		folder_redraw(win);
	else if (win->type == GWIN_ALERT)
		alert_redraw(win);
}

static void set_active(struct gwin *win, bool active)
{
	if (win->active == active)
		return;
	win->active = active;
	if (win->type == GWIN_CLIENT && win->xdg)
		wlr_xdg_toplevel_set_activated(win->xdg, active);
	gwin_redraw_frame(win);
	body_redraw(win);
}

void gwin_focus(struct gwin *win)
{
	struct server *s = win ? win->server : NULL;
	if (!win)
		return;
	/* A window with a dialog open hands the focus to the dialog, which
	 * stays in front of it, as GEM's modal dialogs did. */
	for (struct gwin *c; win->mapped && (c = client_child(win)); win = c)
		gwin_raise(win);
	if (s->focused && s->focused != win)
		set_active(s->focused, false);
	s->focused = win;
	gwin_raise(win);
	set_active(win, true);
	menubar_sync(s);
	if (win->type == GWIN_CLIENT && win->xdg) {
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
		if (kb)
			wlr_seat_keyboard_notify_enter(s->seat, win->xdg->base->surface,
				kb->keycodes, kb->num_keycodes, &kb->modifiers);
		else
			wlr_seat_keyboard_notify_enter(s->seat, win->xdg->base->surface,
				NULL, 0, NULL);
	} else {
		wlr_seat_keyboard_clear_focus(s->seat);
	}
}

void gwin_unfocus(struct server *s)
{
	if (s->focused)
		set_active(s->focused, false);
	s->focused = NULL;
	wlr_seat_keyboard_clear_focus(s->seat);
	s->menu_activated = NULL;   /* the desktop was clicked: its menus */
	menubar_sync(s);
}

void focus_next(struct server *s)
{
	/* cycle: focus the bottom-most window, which raises it */
	struct gwin *last = NULL, *w;
	wl_list_for_each(w, &s->windows, link) {
		if (w->type != GWIN_CLIENT || w->mapped)
			last = w;
	}
	if (last && last != s->focused)
		gwin_focus(last);
}

static void focus_top(struct server *s, struct gwin *except)
{
	struct gwin *w;
	wl_list_for_each(w, &s->windows, link) {
		if (w != except && (w->type != GWIN_CLIENT || w->mapped)) {
			gwin_focus(w);
			return;
		}
	}
	s->focused = NULL;
	wlr_seat_keyboard_clear_focus(s->seat);
	menubar_sync(s);
}

void gwin_destroy(struct gwin *win)
{
	struct server *s = win->server;
	if (s->grab_win == win) {
		s->grab = GRAB_NONE;
		s->grab_win = NULL;
	}
	if (s->drag.src_win == win)
		drag_cancel(s);
	wl_list_remove(&win->link);
	if (s->focused == win) {
		s->focused = NULL;
		focus_top(s, win);
	}
	if (win->folder)
		folder_free(win);
	if (win->alert)
		alert_free(win);
	wlr_scene_node_destroy(&win->tree->node);
	free(win);
}

void gwin_set_pos(struct gwin *win, int x, int y)
{
	win->x = x;
	win->y = y;
	wlr_scene_node_set_position(&win->tree->node, x, y);
}

static void position_client(struct gwin *win)
{
	if (!win->client_tree)
		return;
	int l, t, r, b;
	insets(win, &l, &t, &r, &b);
	wlr_scene_node_set_position(&win->client_tree->node, l - win->geo_x,
		t - win->geo_y);
}

void gwin_set_size(struct gwin *win, int w, int h)
{
	if (w < 120)
		w = 120;
	if (h < 60)
		h = 60;
	if (win->type == GWIN_CLIENT) {
		if (win->xdg)
			wlr_xdg_toplevel_set_size(win->xdg, w, h);
		return; /* frame follows on commit */
	}
	win->w = w;
	win->h = h;
	gwin_redraw_frame(win);
	body_redraw(win);
}

void gwin_place(struct server *s, struct gwin *win)
{
	struct wlr_box a = usable_area(s);
	struct wlr_box fb = gwin_frame_box(win);
	int step = 28;
	int x = a.x + 120 + (s->cascade % 8) * step;
	int y = a.y + 40 + (s->cascade % 8) * step;
	s->cascade++;
	if (x + fb.width > a.x + a.width)
		x = a.x + (a.width - fb.width) / 2;
	if (y + fb.height > a.y + a.height)
		y = a.y + (a.height - fb.height) / 2;
	if (x < a.x)
		x = a.x;
	if (y < a.y)
		y = a.y;
	gwin_set_pos(win, x, y);
}

void gwin_toggle_maximize(struct gwin *win)
{
	struct server *s = win->server;
	int l, t, r, b;
	if (!win->maximized) {
		win->restore = (struct wlr_box){win->x, win->y, win->w, win->h};
		win->maximized = true;
		insets(win, &l, &t, &r, &b);
		struct wlr_box a = usable_area(s);
		gwin_set_pos(win, a.x, a.y);
		if (win->xdg)
			wlr_xdg_toplevel_set_maximized(win->xdg, true);
		gwin_set_size(win, a.width - l - r, a.height - t - b);
	} else {
		win->maximized = false;
		if (win->xdg)
			wlr_xdg_toplevel_set_maximized(win->xdg, false);
		gwin_set_pos(win, win->restore.x, win->restore.y);
		gwin_set_size(win, win->restore.width, win->restore.height);
	}
	gwin_redraw_frame(win);
}

static void set_fullscreen(struct gwin *win, bool on)
{
	struct server *s = win->server;
	if (win->fullscreen == on || !win->xdg)
		return;
	win->fullscreen = on;
	wlr_xdg_toplevel_set_fullscreen(win->xdg, on);
	if (on) {
		win->restore = (struct wlr_box){win->x, win->y, win->w, win->h};
		wlr_scene_node_reparent(&win->tree->node, s->layer_top);
		gwin_set_pos(win, s->screen.x, s->screen.y);
		wlr_xdg_toplevel_set_size(win->xdg, s->screen.width, s->screen.height);
	} else {
		wlr_scene_node_reparent(&win->tree->node, s->layer_windows);
		gwin_set_pos(win, win->restore.x, win->restore.y);
		wlr_xdg_toplevel_set_size(win->xdg, win->restore.width,
			win->restore.height);
	}
	position_client(win);
	gwin_redraw_frame(win);
}

void gwin_close(struct gwin *win, const char *why)
{
	/* Logged, so a window closing unasked for can be traced. */
	fprintf(stderr, "gemdesk: closing \"%s\" (%s)\n", win->title, why);
	if (win->type == GWIN_CLIENT) {
		if (win->xdg)
			wlr_xdg_toplevel_send_close(win->xdg);
	} else {
		gwin_destroy(win);
	}
}

/* ---- hit testing -------------------------------------------------------- */

static struct gwin *owner_of(struct server *s, struct wlr_scene_node *node)
{
	struct wlr_scene_tree *tree = node->type == WLR_SCENE_NODE_TREE ?
		wlr_scene_tree_from_node(node) : node->parent;
	while (tree) {
		struct wlr_scene_tree *parent = tree->node.parent;
		if (tree->node.data &&
				(parent == s->layer_windows || parent == s->layer_top))
			return tree->node.data;
		tree = parent;
	}
	return NULL;
}

static uint32_t edges_for(struct wlr_box fb, double x, double y)
{
	uint32_t e = WLR_EDGE_NONE;
	if (x < fb.x + GRAB_EDGE / 2.0)
		e |= WLR_EDGE_LEFT;
	else if (x >= fb.x + fb.width - GRAB_EDGE / 2.0)
		e |= WLR_EDGE_RIGHT;
	if (y < fb.y + GRAB_EDGE / 2.0)
		e |= WLR_EDGE_TOP;
	else if (y >= fb.y + fb.height - GRAB_EDGE / 2.0)
		e |= WLR_EDGE_BOTTOM;
	return e;
}

static bool in_box(struct wlr_box b, double x, double y)
{
	return x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height;
}

static void classify(struct gwin *win, double x, double y, struct hit *hit)
{
	struct wlr_box fb = gwin_frame_box(win);
	int l, t, r, b;
	insets(win, &l, &t, &r, &b);
	hit->win = win;
	hit->lx = x - win->x - l;
	hit->ly = y - win->y - t;
	if (!in_box(fb, x, y)) {
		hit->part = has_frame(win) && !win->maximized ? PART_EDGE : PART_NONE;
		hit->edges = edges_for((struct wlr_box){fb.x - GRAB_EDGE, fb.y - GRAB_EDGE,
			fb.width + 2 * GRAB_EDGE, fb.height + 2 * GRAB_EDGE}, x, y);
		if (!hit->edges)
			hit->edges = edges_for(fb, x, y);
		if (hit->part == PART_EDGE && !hit->edges)
			hit->part = PART_NONE;
		return;
	}
	if (!has_frame(win)) {
		hit->part = PART_CONTENT;
		return;
	}
	double fx = x - win->x, fy = y - win->y;
	if (fy < FRAME_TOP) {
		double by = BORDER + (TITLE_H - 18) / 2.0;
		if (fy >= by && fy < by + 18 && fx >= BORDER + 5 && fx < BORDER + 23)
			hit->part = PART_CLOSE;
		else if (has_full_box(win) && fy >= by && fy < by + 18 &&
				fx >= fb.width - BORDER - 23 && fx < fb.width - BORDER - 5)
			hit->part = PART_FULL;
		else
			hit->part = PART_TITLE;
		return;
	}
	if (win->type == GWIN_FOLDER && !win->maximized &&
			fx >= fb.width - BORDER - SIZEBOX && fy >= fb.height - BORDER - SIZEBOX) {
		hit->part = PART_SIZEBOX;
		hit->edges = WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM;
		return;
	}
	hit->part = PART_CONTENT;
}

bool hit_test(struct server *s, double x, double y, struct hit *hit)
{
	memset(hit, 0, sizeof(*hit));
	double nx, ny;
	struct wlr_scene_node *node = NULL;
	/* full-screen windows live in the top layer */
	struct gwin *w;
	wl_list_for_each(w, &s->windows, link) {
		if (w->fullscreen && in_box(gwin_frame_box(w), x, y)) {
			node = wlr_scene_node_at(&w->tree->node, x, y, &nx, &ny);
			break;
		}
	}
	if (!node)
		node = wlr_scene_node_at(&s->layer_windows->node, x, y, &nx, &ny);
	if (node) {
		struct gwin *win = owner_of(s, node);
		if (win) {
			classify(win, x, y, hit);
			if (node->type == WLR_SCENE_NODE_BUFFER) {
				struct wlr_scene_buffer *sb = wlr_scene_buffer_from_node(node);
				struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(sb);
				if (ss) {
					hit->part = PART_CONTENT;
					hit->surface = ss->surface;
					hit->sx = nx;
					hit->sy = ny;
				}
			}
			return true;
		}
	}
	/* invisible resize zone just outside each frame */
	wl_list_for_each(w, &s->windows, link) {
		if (w->type == GWIN_CLIENT && !w->mapped)
			continue;
		struct wlr_box fb = gwin_frame_box(w);
		struct wlr_box grow = {fb.x - GRAB_EDGE, fb.y - GRAB_EDGE,
			fb.width + 2 * GRAB_EDGE, fb.height + 2 * GRAB_EDGE};
		if (in_box(grow, x, y)) {
			classify(w, x, y, hit);
			if (hit->part == PART_EDGE)
				return true;
		}
	}
	memset(hit, 0, sizeof(*hit));
	return false;
}

/* ---- xdg-shell clients -------------------------------------------------- */

static void client_update_geometry(struct gwin *win)
{
	struct wlr_box geo;
	wlr_xdg_surface_get_geometry(win->xdg->base, &geo);
	bool changed = geo.width != win->w || geo.height != win->h ||
		geo.x != win->geo_x || geo.y != win->geo_y;
	win->geo_x = geo.x;
	win->geo_y = geo.y;
	win->w = geo.width;
	win->h = geo.height;
	if (changed || win->frame_dirty) {
		position_client(win);
		gwin_redraw_frame(win);
	}
}

static void client_map(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, map);
	win->mapped = true;
	wlr_scene_node_set_enabled(&win->tree->node, true);
	client_update_geometry(win);
	struct gwin *parent = client_parent(win);
	if (parent && parent->mapped) {
		/* dialogs open centred over their window */
		struct wlr_box pb = gwin_frame_box(parent), fb = gwin_frame_box(win);
		struct wlr_box a = usable_area(win->server);
		int x = pb.x + (pb.width - fb.width) / 2;
		int y = pb.y + (pb.height - fb.height) / 2;
		if (x + fb.width > a.x + a.width)
			x = a.x + a.width - fb.width;
		if (y + fb.height > a.y + a.height)
			y = a.y + a.height - fb.height;
		gwin_set_pos(win, x < a.x ? a.x : x, y < a.y ? a.y : y);
	} else {
		gwin_place(win->server, win);
	}
	gwin_focus(win);
	fprintf(stderr, "gemdesk: window \"%s\" is shown\n", win->title);
}

static void client_unmap(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, unmap);
	struct server *s = win->server;
	win->mapped = false;
	wlr_scene_node_set_enabled(&win->tree->node, false);
	if (s->grab_win == win) {
		s->grab = GRAB_NONE;
		s->grab_win = NULL;
	}
	if (s->focused == win) {
		s->focused = NULL;
		focus_top(s, win);
	}
}

static void client_commit(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, commit);
#if GEM_WLR_AT_LEAST(18)
	if (win->xdg->base->initial_commit) {
		wlr_xdg_toplevel_set_size(win->xdg, 0, 0);
		if (win->xdg_decoration)
			wlr_xdg_toplevel_decoration_v1_set_mode(win->xdg_decoration,
				WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
		return;
	}
#endif
	if (win->mapped)
		client_update_geometry(win);
}

static void client_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, destroy);
	fprintf(stderr, "gemdesk: window \"%s\" has gone\n", win->title);
	wl_list_remove(&win->map.link);
	wl_list_remove(&win->unmap.link);
	wl_list_remove(&win->commit.link);
	wl_list_remove(&win->destroy.link);
	wl_list_remove(&win->request_move.link);
	wl_list_remove(&win->request_resize.link);
	wl_list_remove(&win->request_maximize.link);
	wl_list_remove(&win->request_fullscreen.link);
	wl_list_remove(&win->set_title.link);
	if (win->xdg_decoration) {
		wl_list_remove(&win->deco_request_mode.link);
		wl_list_remove(&win->deco_destroy.link);
	}
	win->xdg = NULL;
	gwin_destroy(win);
}

void gwin_begin_grab(struct gwin *win, enum grab_mode mode, uint32_t edges)
{
	struct server *s = win->server;
	if (win->maximized || win->fullscreen)
		return;
	s->grab = mode;
	s->grab_win = win;
	s->grab_x = s->cursor->x;
	s->grab_y = s->cursor->y;
	s->grab_box = (struct wlr_box){win->x, win->y, win->w, win->h};
	s->grab_edges = edges;
}

static void client_request_move(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, request_move);
	gwin_begin_grab(win, GRAB_MOVE, 0);
}

static void client_request_resize(struct wl_listener *l, void *data)
{
	struct gwin *win = wl_container_of(l, win, request_resize);
	struct wlr_xdg_toplevel_resize_event *ev = data;
	gwin_begin_grab(win, GRAB_RESIZE, ev->edges);
}

static void client_request_maximize(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, request_maximize);
	if (!win->xdg->base->initialized)
		return;
	if (win->xdg->requested.maximized != win->maximized)
		gwin_toggle_maximize(win);
	else
		wlr_xdg_surface_schedule_configure(win->xdg->base);
}

static void client_request_fullscreen(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, request_fullscreen);
	if (!win->xdg->base->initialized)
		return;
	set_fullscreen(win, win->xdg->requested.fullscreen);
}

static void client_set_title(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, set_title);
	gwin_set_title(win, win->xdg->title);
}

static void new_toplevel(struct server *s, struct wlr_xdg_toplevel *xdg)
{
	struct gwin *win = gwin_create(s, GWIN_CLIENT, 0, 0, xdg->title);
	if (!win)
		return;
	win->xdg = xdg;
	win->client_tree = wlr_scene_xdg_surface_create(win->tree, xdg->base);
	xdg->base->data = win->client_tree;
	win->client_tree->node.data = NULL;
	wlr_scene_node_set_enabled(&win->tree->node, false);

	struct wlr_surface *surface = xdg->base->surface;
	win->map.notify = client_map;
	wl_signal_add(&surface->events.map, &win->map);
	win->unmap.notify = client_unmap;
	wl_signal_add(&surface->events.unmap, &win->unmap);
	win->commit.notify = client_commit;
	wl_signal_add(&surface->events.commit, &win->commit);
	win->destroy.notify = client_destroy;
	wl_signal_add(&xdg->base->events.destroy, &win->destroy);
	win->request_move.notify = client_request_move;
	wl_signal_add(&xdg->events.request_move, &win->request_move);
	win->request_resize.notify = client_request_resize;
	wl_signal_add(&xdg->events.request_resize, &win->request_resize);
	win->request_maximize.notify = client_request_maximize;
	wl_signal_add(&xdg->events.request_maximize, &win->request_maximize);
	win->request_fullscreen.notify = client_request_fullscreen;
	wl_signal_add(&xdg->events.request_fullscreen, &win->request_fullscreen);
	win->set_title.notify = client_set_title;
	wl_signal_add(&xdg->events.set_title, &win->set_title);
}

static void new_popup(struct wlr_xdg_popup *popup)
{
	struct wlr_xdg_surface *parent =
		wlr_xdg_surface_try_from_wlr_surface(popup->parent);
	if (!parent || !parent->data)
		return;
	struct wlr_scene_tree *parent_tree = parent->data;
	popup->base->data = wlr_scene_xdg_surface_create(parent_tree, popup->base);
}

#if GEM_WLR_AT_LEAST(18)
struct gem_popup {
	struct wlr_xdg_popup *popup;
	struct wl_listener commit, destroy;
};

static void popup_commit(struct wl_listener *l, void *data)
{
	(void)data;
	struct gem_popup *p = wl_container_of(l, p, commit);
	if (p->popup->base->initial_commit)
		wlr_xdg_surface_schedule_configure(p->popup->base);
}

static void popup_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct gem_popup *p = wl_container_of(l, p, destroy);
	wl_list_remove(&p->commit.link);
	wl_list_remove(&p->destroy.link);
	free(p);
}

static void handle_new_xdg_toplevel(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_xdg_toplevel);
	new_toplevel(s, data);
}

static void handle_new_xdg_popup(struct wl_listener *l, void *data)
{
	(void)l;
	struct wlr_xdg_popup *popup = data;
	new_popup(popup);
	struct gem_popup *p = calloc(1, sizeof(*p));
	if (!p)
		return;
	p->popup = popup;
	p->commit.notify = popup_commit;
	wl_signal_add(&popup->base->surface->events.commit, &p->commit);
	p->destroy.notify = popup_destroy;
	wl_signal_add(&popup->events.destroy, &p->destroy);
}
#else
static void handle_new_xdg_surface(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_xdg_toplevel);
	struct wlr_xdg_surface *xs = data;
	if (xs->role == WLR_XDG_SURFACE_ROLE_POPUP)
		new_popup(xs->popup);
	else if (xs->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL)
		new_toplevel(s, xs->toplevel);
}
#endif

/* ---- decorations -------------------------------------------------------- */

static struct gwin *win_for_toplevel(struct server *s, struct wlr_xdg_toplevel *t)
{
	struct gwin *w;
	wl_list_for_each(w, &s->windows, link)
		if (w->xdg == t)
			return w;
	return NULL;
}

static struct gwin *win_for_surface(struct server *s, struct wlr_surface *surface)
{
	struct gwin *w;
	wl_list_for_each(w, &s->windows, link)
		if (w->xdg && w->xdg->base->surface == surface)
			return w;
	return NULL;
}

static void deco_request_mode(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, deco_request_mode);
	/* We always draw the frame: that is the point of this desktop. */
	win->ssd = true;
	if (win->xdg->base->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(win->xdg_decoration,
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	win->frame_dirty = true;
}

static void deco_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct gwin *win = wl_container_of(l, win, deco_destroy);
	wl_list_remove(&win->deco_request_mode.link);
	wl_list_remove(&win->deco_destroy.link);
	win->xdg_decoration = NULL;
}

static void handle_new_xdg_decoration(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_xdg_decoration);
	struct wlr_xdg_toplevel_decoration_v1 *deco = data;
	struct gwin *win = win_for_toplevel(s, deco->toplevel);
	if (!win)
		return;
	win->xdg_decoration = deco;
	win->ssd = true;
	win->deco_request_mode.notify = deco_request_mode;
	wl_signal_add(&deco->events.request_mode, &win->deco_request_mode);
	win->deco_destroy.notify = deco_destroy;
	wl_signal_add(&deco->events.destroy, &win->deco_destroy);
	if (deco->toplevel->base->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(deco,
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

/* KDE's older protocol, which GTK 3 uses. */
struct kde_deco {
	struct server *server;
	struct wlr_server_decoration *deco;
	struct wl_listener mode, destroy;
};

static void kde_apply(struct kde_deco *k)
{
	struct gwin *win = win_for_surface(k->server, k->deco->surface);
	if (!win)
		return;
	win->ssd = k->deco->mode == WLR_SERVER_DECORATION_MANAGER_MODE_SERVER;
	position_client(win);
	gwin_redraw_frame(win);
}

static void kde_mode(struct wl_listener *l, void *data)
{
	(void)data;
	struct kde_deco *k = wl_container_of(l, k, mode);
	kde_apply(k);
}

static void kde_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct kde_deco *k = wl_container_of(l, k, destroy);
	wl_list_remove(&k->mode.link);
	wl_list_remove(&k->destroy.link);
	free(k);
}

static void handle_new_kde_decoration(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_kde_decoration);
	struct kde_deco *k = calloc(1, sizeof(*k));
	if (!k)
		return;
	k->server = s;
	k->deco = data;
	k->mode.notify = kde_mode;
	wl_signal_add(&k->deco->events.mode, &k->mode);
	k->destroy.notify = kde_destroy;
	wl_signal_add(&k->deco->events.destroy, &k->destroy);
	kde_apply(k);
}

void views_init(struct server *s)
{
	s->xdg_shell = wlr_xdg_shell_create(s->display, 3);
#if GEM_WLR_AT_LEAST(18)
	s->new_xdg_toplevel.notify = handle_new_xdg_toplevel;
	wl_signal_add(&s->xdg_shell->events.new_toplevel, &s->new_xdg_toplevel);
	s->new_xdg_popup.notify = handle_new_xdg_popup;
	wl_signal_add(&s->xdg_shell->events.new_popup, &s->new_xdg_popup);
#else
	s->new_xdg_toplevel.notify = handle_new_xdg_surface;
	wl_signal_add(&s->xdg_shell->events.new_surface, &s->new_xdg_toplevel);
#endif
	s->xdg_deco = wlr_xdg_decoration_manager_v1_create(s->display);
	s->new_xdg_decoration.notify = handle_new_xdg_decoration;
	wl_signal_add(&s->xdg_deco->events.new_toplevel_decoration,
		&s->new_xdg_decoration);
	s->kde_deco = wlr_server_decoration_manager_create(s->display);
	wlr_server_decoration_manager_set_default_mode(s->kde_deco,
		WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);
	s->new_kde_decoration.notify = handle_new_kde_decoration;
	wl_signal_add(&s->kde_deco->events.new_decoration, &s->new_kde_decoration);
}
