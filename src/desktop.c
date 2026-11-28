/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * The desk: a coloured background with drive, home, programs and trash
 * icons. Icons can be dragged around and are opened with a double click.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>

#include "server.h"

static enum fs_kind kind_for(struct server *s, const struct desk_item *it)
{
	switch (it->kind) {
	case DESK_DRIVE: return KIND_DRIVE;
	case DESK_HOME: return KIND_HOME;
	case DESK_REMOVABLE: return KIND_REMOVABLE;
	case DESK_PROGRAMS: return KIND_PROGRAMS;
	case DESK_TRASH: return s->trash_full ? KIND_TRASH_FULL : KIND_TRASH;
	}
	return KIND_FILE;
}

static int find_item(struct server *s, const char *id)
{
	for (int i = 0; i < s->n_desk; i++)
		if (strcmp(s->desk[i].id, id) == 0)
			return i;
	return -1;
}

static bool cell_taken(struct server *s, int x, int y, int skip)
{
	for (int i = 0; i < s->n_desk; i++)
		if (i != skip && s->desk[i].x == x && s->desk[i].y == y)
			return true;
	return false;
}

/* Default spot: down the left edge, trash in the bottom-left corner. */
static void default_pos(struct server *s, struct desk_item *it, int index)
{
	struct wlr_box a = usable_area(s);
	if (a.width <= 0) {
		a = (struct wlr_box){0, MENU_H, 1280, 720 - MENU_H};
	}
	int rows = (a.height - 16) / CELL_H;
	if (rows < 1)
		rows = 1;
	if (it->kind == DESK_TRASH) {
		it->x = a.x + 12;
		it->y = a.y + 8 + (rows - 1) * CELL_H;
		return;
	}
	for (int n = 0; n < 200; n++) {
		int col = n / (rows - 1 > 0 ? rows - 1 : 1);
		int row = n % (rows - 1 > 0 ? rows - 1 : 1);
		int x = a.x + 12 + col * CELL_W, y = a.y + 8 + row * CELL_H;
		if (!cell_taken(s, x, y, index)) {
			it->x = x;
			it->y = y;
			return;
		}
	}
	it->x = a.x + 12;
	it->y = a.y + 8;
}

static int add_item(struct server *s, enum desk_item_kind kind, const char *id,
		const char *label, const char *path)
{
	int i = find_item(s, id);
	if (i >= 0) {
		s->desk[i].present = true;
		return i;
	}
	if (s->n_desk >= MAX_DESK_ITEMS)
		return -1;
	i = s->n_desk++;
	struct desk_item *it = &s->desk[i];
	memset(it, 0, sizeof(*it));
	it->kind = kind;
	it->present = true;
	snprintf(it->id, sizeof(it->id), "%s", id);
	snprintf(it->label, sizeof(it->label), "%s", label);
	snprintf(it->path, sizeof(it->path), "%s", path);
	int x, y;
	if (config_icon_pos(&s->cfg, id, &x, &y)) {
		it->x = x;
		it->y = y;
	} else {
		it->x = it->y = -1000;
		default_pos(s, it, i);
	}
	return i;
}

static bool scan(struct server *s)
{
	int before = s->n_desk;
	bool trash_before = s->trash_full;
	for (int i = 0; i < s->n_desk; i++)
		s->desk[i].present = false;

	add_item(s, DESK_DRIVE, "system", "System", "/");
	add_item(s, DESK_HOME, "home", "Home", s->home);
	add_item(s, DESK_PROGRAMS, "programs", "Programs", "");

	struct fs_mount mounts[16];
	int n = fs_list_mounts(NULL, mounts, 16);
	for (int i = 0; i < n; i++) {
		char id[128];
		snprintf(id, sizeof(id), "media:%s", mounts[i].label);
		int idx = add_item(s, DESK_REMOVABLE, id, mounts[i].label, mounts[i].path);
		if (idx >= 0)
			snprintf(s->desk[idx].path, sizeof(s->desk[idx].path), "%s",
				mounts[i].path);
	}
	add_item(s, DESK_TRASH, "trash", "Trash", "");
	s->trash_full = fs_trash_has_items(s->home);

	/* drop drives that went away */
	bool removed = false;
	for (int i = 0; i < s->n_desk;) {
		if (!s->desk[i].present) {
			memmove(&s->desk[i], &s->desk[i + 1],
				(s->n_desk - i - 1) * sizeof(s->desk[0]));
			s->n_desk--;
			removed = true;
		} else {
			i++;
		}
	}
	return removed || before != s->n_desk || trash_before != s->trash_full;
}

void desktop_init(struct server *s)
{
	s->desk_fill = wlr_scene_rect_create(s->layer_desk, 0, 0,
		(float[4]){0.18f, 0.49f, 0.36f, 1.0f});
	s->desk_buf = wlr_scene_buffer_create(s->layer_desk, NULL);
	scan(s);
}

void desktop_redraw(struct server *s)
{
	struct rgb dc = desk_colours[s->cfg.desk_colour].rgb;
	if (!theme.classic)
		theme.accent = s->cfg.desk_colour == n_desk_colours - 1 ?
			(struct rgb){0.30, 0.32, 0.36} : dc;

	/* plain colour under every output */
	struct wlr_box all;
	wlr_output_layout_get_box(s->output_layout, NULL, &all);
	wlr_scene_node_set_position(&s->desk_fill->node, all.x, all.y);
	wlr_scene_rect_set_size(s->desk_fill, all.width, all.height);
	wlr_scene_rect_set_color(s->desk_fill,
		(float[4]){dc.r, dc.g, dc.b, 1.0f});

	struct wlr_box a = s->screen;
	if (a.width <= 0 || a.height <= 0)
		return;
	/* icons that ended up off screen (smaller display) go back home */
	for (int i = 0; i < s->n_desk; i++) {
		struct desk_item *it = &s->desk[i];
		if (it->x < a.x || it->y < a.y + MENU_H ||
				it->x + CELL_W > a.x + a.width ||
				it->y + CELL_H > a.y + a.height)
			default_pos(s, it, i);
	}

	struct ui_canvas c;
	if (!ui_canvas_begin(&c, a.width, a.height))
		return;
	cairo_t *cr = c.cr;
	if (theme.classic) {
		/* flat colour with a fine texture, like a dithered desk */
		struct rgb dark = {dc.r * 0.82, dc.g * 0.82, dc.b * 0.82};
		ui_dither(cr, 0, 0, a.width, a.height, dc, dark);
	} else {
	/* a gentle vertical fade keeps a flat colour from looking dead */
	cairo_pattern_t *pat = cairo_pattern_create_linear(0, 0, 0, a.height);
	cairo_pattern_add_color_stop_rgb(pat, 0, dc.r * 1.06, dc.g * 1.06, dc.b * 1.06);
	cairo_pattern_add_color_stop_rgb(pat, 1, dc.r * 0.86, dc.g * 0.86, dc.b * 0.86);
	cairo_set_source(cr, pat);
	cairo_paint(cr);
	cairo_pattern_destroy(pat);
	}

	for (int i = 0; i < s->n_desk; i++) {
		struct desk_item *it = &s->desk[i];
		bool dragging = s->grab == GRAB_ICON_DRAG && s->drag.from_desktop &&
			s->drag.desk_index == i && s->drag.moved;
		double ix = it->x - a.x + (CELL_W - ICON_PX) / 2.0;
		double iy = it->y - a.y + 4;
		if (dragging)
			cairo_push_group(cr);
		ui_icon(cr, kind_for(s, it), ix, iy, ICON_PX, it->selected);
		ui_label(cr, it->label, it->x - a.x + CELL_W / 2.0, iy + ICON_PX + 6,
			CELL_W - 6, it->selected, true);
		if (dragging) {
			cairo_pop_group_to_source(cr);
			cairo_paint_with_alpha(cr, 0.35);
		}
	}
	wlr_scene_node_set_position(&s->desk_buf->node, a.x, a.y);
	ui_canvas_end(&c, s->desk_buf);
}

void desktop_rescan(struct server *s)
{
	if (scan(s))
		desktop_redraw(s);
}

int desktop_item_at(struct server *s, double x, double y)
{
	for (int i = s->n_desk - 1; i >= 0; i--) {
		struct desk_item *it = &s->desk[i];
		/* the icon itself plus its label */
		double ix = it->x + (CELL_W - ICON_PX) / 2.0 - 8;
		if (x >= ix && x < ix + ICON_PX + 16 && y >= it->y &&
				y < it->y + CELL_H - 4)
			return i;
		if (x >= it->x && x < it->x + CELL_W && y >= it->y + ICON_PX + 8 &&
				y < it->y + CELL_H - 4)
			return i;
	}
	return -1;
}

void desktop_clear_selection(struct server *s)
{
	bool any = false;
	for (int i = 0; i < s->n_desk; i++) {
		any |= s->desk[i].selected;
		s->desk[i].selected = false;
	}
	if (any)
		desktop_redraw(s);
}

void desktop_open(struct server *s, int index)
{
	if (index < 0 || index >= s->n_desk)
		return;
	struct desk_item *it = &s->desk[index];
	switch (it->kind) {
	case DESK_PROGRAMS:
		programs_open(s);
		break;
	case DESK_TRASH: {
		char trash[1024], files[1100];
		fs_trash_dir(s->home, trash, sizeof(trash));
		snprintf(files, sizeof(files), "%s/files", trash);
		mkdir(trash, 0700);
		mkdir(files, 0700);
		folder_open(s, files, "Trash");
		break;
	}
	default:
		folder_open(s, it->path, it->label);
		break;
	}
}

void desktop_button(struct server *s, double x, double y, bool pressed,
		uint32_t time)
{
	if (!pressed)
		return;
	int i = desktop_item_at(s, x, y);
	if (i < 0) {
		s->desk_last_click = -1;
		desktop_clear_selection(s);
		return;
	}
	bool dbl = s->desk_last_click == i && time - s->desk_last_time < 450;
	s->desk_last_click = i;
	s->desk_last_time = time;
	for (int j = 0; j < s->n_desk; j++)
		s->desk[j].selected = j == i;
	desktop_redraw(s);
	if (dbl) {
		s->desk_last_click = -1;
		desktop_open(s, i);
		return;
	}
	drag_begin_desktop(s, i, x, y);
}

/* Options > Tidy Desktop: put every icon back on its default spot. */
void desktop_tidy(struct server *s)
{
	for (int i = 0; i < s->n_desk; i++)
		s->desk[i].x = s->desk[i].y = -1000;
	for (int i = 0; i < s->n_desk; i++)
		default_pos(s, &s->desk[i], i);
	s->cfg.n_icons = 0;
	config_save(&s->cfg);
	desktop_redraw(s);
}
