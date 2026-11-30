/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * Dragging icons: desktop icons move around the desk; files dragged out of
 * a folder window go to another folder, a drive, or the trash.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wlr/types/wlr_scene.h>

#include "server.h"

#define DRAG_THRESHOLD 5

static void free_paths(struct drag_state *d)
{
	for (int i = 0; i < d->n_paths; i++)
		free(d->paths[i]);
	free(d->paths);
	d->paths = NULL;
	d->n_paths = 0;
}

static void reset(struct server *s)
{
	struct drag_state *d = &s->drag;
	if (d->ghost)
		wlr_scene_node_destroy(&d->ghost->node);
	bool redraw_desk = d->from_desktop && d->moved;
	free_paths(d);
	memset(d, 0, sizeof(*d));
	if (s->grab == GRAB_ICON_DRAG)
		s->grab = GRAB_NONE;
	if (redraw_desk)
		desktop_redraw(s);
}

void drag_begin_desktop(struct server *s, int index, double x, double y)
{
	reset(s);
	struct drag_state *d = &s->drag;
	d->from_desktop = true;
	d->desk_index = index;
	d->start_x = x;
	d->start_y = y;
	s->grab = GRAB_ICON_DRAG;
}

void drag_begin_files(struct server *s, struct gwin *win, double x, double y)
{
	reset(s);
	struct drag_state *d = &s->drag;
	d->src_win = win;
	d->n_paths = folder_selection(win, &d->paths);
	if (d->n_paths == 0) {
		free_paths(d);
		return;
	}
	d->start_x = x;
	d->start_y = y;
	s->grab = GRAB_ICON_DRAG;
}

static enum fs_kind ghost_kind(struct server *s)
{
	struct drag_state *d = &s->drag;
	if (d->from_desktop) {
		switch (s->desk[d->desk_index].kind) {
		case DESK_HOME: return KIND_HOME;
		case DESK_REMOVABLE: return KIND_REMOVABLE;
		case DESK_PROGRAMS: return KIND_PROGRAMS;
		case DESK_TRASH: return s->trash_full ? KIND_TRASH_FULL : KIND_TRASH;
		default: return KIND_DRIVE;
		}
	}
	struct folder_state *f = d->src_win->folder;
	for (int i = 0; i < f->list.n; i++)
		if (f->selected[i])
			return f->list.items[i].kind;
	return KIND_FILE;
}

static void make_ghost(struct server *s)
{
	struct drag_state *d = &s->drag;
	int W = ICON_PX + 24, H = ICON_PX + 12;
	struct ui_canvas c;
	if (!ui_canvas_begin(&c, W, H))
		return;
	cairo_t *cr = c.cr;
	cairo_push_group(cr);
	ui_icon(cr, ghost_kind(s), 6, 6, ICON_PX, false);
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, 0.7);
	/* GEM dragged a dotted outline; we keep a dotted frame around the icon */
	ui_set(cr, theme.ink);
	cairo_set_line_width(cr, 1);
	double dash[] = {2, 2};
	cairo_set_dash(cr, dash, 2, 0);
	cairo_rectangle(cr, 2.5, 2.5, ICON_PX + 7, ICON_PX + 7);
	cairo_stroke(cr);
	cairo_set_dash(cr, NULL, 0, 0);
	if (d->n_paths > 1) {
		char n[16];
		snprintf(n, sizeof(n), "%d", d->n_paths);
		int tw = ui_text_width(cr, n, 11, true);
		double bw = tw + 10;
		ui_set(cr, theme.ink);
		cairo_arc(cr, W - bw / 2 - 1, 10, 9, 0, 2 * M_PI);
		cairo_fill(cr);
		ui_text(cr, n, W - bw / 2 - 1 - tw / 2.0, 3, 11, true, theme.paper);
	}
	d->ghost = wlr_scene_buffer_create(s->layer_top, NULL);
	d->ghost_ox = ICON_PX / 2 + 6;
	d->ghost_oy = ICON_PX / 2 + 6;
	ui_canvas_end(&c, d->ghost);
}

void drag_motion(struct server *s, double x, double y)
{
	struct drag_state *d = &s->drag;
	if (!d->moved) {
		if (fabs(x - d->start_x) < DRAG_THRESHOLD &&
				fabs(y - d->start_y) < DRAG_THRESHOLD)
			return;
		d->moved = true;
		make_ghost(s);
		if (d->from_desktop)
			desktop_redraw(s);   /* dims the icon being moved */
	}
	if (d->ghost)
		wlr_scene_node_set_position(&d->ghost->node, x - d->ghost_ox,
			y - d->ghost_oy);
}

void drag_cancel(struct server *s)
{
	reset(s);
}

static void transfer(struct server *s, char **paths, int n, const char *dest)
{
	for (int i = 0; i < n; i++) {
		char parent[1024];
		/* no folder into itself, and nothing onto the folder it is in */
		if (fs_is_inside(dest, paths[i]))
			continue;
		if (fs_parent(paths[i], parent, sizeof(parent)) && strcmp(parent, dest) == 0)
			continue;
		int r = fs_move_into(paths[i], dest);
		if (r == EXDEV) {
			/* another drive: copy, as GEM always did */
			char *argv[] = {"cp", "-a", "--backup=numbered", paths[i],
				(char *)dest, NULL};
			spawn_argv(argv);
		} else if (r != 0) {
			char text[1400];
			snprintf(text, sizeof(text), "Could not move %s\n%s",
				fs_basename(paths[i]), strerror(r < 0 ? -r : r));
			alert_show(s, '!', "Move", text, "OK", ALERT_NONE);
			break;
		}
	}
}

static void trash_paths(struct server *s, char **paths, int n)
{
	for (int i = 0; i < n; i++) {
		if (fs_trash(paths[i], s->home) == EXDEV) {
			char *argv[] = {"gio", "trash", paths[i], NULL};
			spawn_argv(argv);
		}
	}
}

void drag_end(struct server *s, double x, double y)
{
	struct drag_state *d = &s->drag;
	if (!d->moved) {
		reset(s);
		return;
	}
	struct hit hit;
	bool on_win = hit_test(s, x, y, &hit);
	int target = on_win ? -1 : desktop_item_at(s, x, y);

	if (d->from_desktop) {
		int i = d->desk_index;
		if (!on_win && (target < 0 || target == i)) {
			struct desk_item *it = &s->desk[i];
			struct wlr_box a = usable_area(s);
			int nx = it->x + (int)(x - d->start_x);
			int ny = it->y + (int)(y - d->start_y);
			if (nx < a.x) nx = a.x;
			if (ny < a.y) ny = a.y;
			if (nx > a.x + a.width - CELL_W) nx = a.x + a.width - CELL_W;
			if (ny > a.y + a.height - CELL_H) ny = a.y + a.height - CELL_H;
			it->x = nx;
			it->y = ny;
			config_set_icon_pos(&s->cfg, it->id, nx, ny);
			config_save(&s->cfg);
		}
		reset(s);
		desktop_redraw(s);
		return;
	}

	/* files from a folder window */
	char **paths = d->paths;
	int n = d->n_paths;
	if (target >= 0) {
		struct desk_item *it = &s->desk[target];
		if (it->kind == DESK_TRASH) {
			trash_paths(s, paths, n);
		} else if (it->path[0]) {
			transfer(s, paths, n, it->path);
		}
	} else if (on_win && control_is_panel(hit.win)) {
		control_install(s, paths, n);
	} else if (on_win && hit.win->type == GWIN_FOLDER && !hit.win->folder->programs &&
			hit.part == PART_CONTENT) {
		struct folder_state *f = hit.win->folder;
		int i = folder_item_at(hit.win, hit.lx, hit.ly);
		if (i >= 0 && f->list.items[i].is_dir && !f->selected[i])
			transfer(s, paths, n, f->list.items[i].path);
		else if (hit.win != d->src_win)
			transfer(s, paths, n, f->path);
	}
	reset(s);
	desktop_rescan(s);
	folders_refresh_all(s);
}
