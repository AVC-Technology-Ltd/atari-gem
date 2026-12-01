/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * The menu bar along the top of the screen, with GEM's four menus:
 * Desk, File, View and Options. Menus drop down when the pointer touches
 * a title (as in GEM) or on a click, if hover is turned off.
 */
#define _GNU_SOURCE
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_xdg_shell.h>

#include "server.h"

#define ITEM_H 24
#define SEP_H 9
#define MENU_PAD 6
#define TITLE_X0 12

static const char *titles[N_MENUS] = {"Desk", "File", "View", "Options"};

static void item(struct menu *m, const char *label, const char *shortcut,
		enum menu_cmd cmd, int arg, bool enabled, bool checked)
{
	if (m->n_items >= MAX_MENU_ITEMS)
		return;
	struct menu_item *it = &m->items[m->n_items++];
	memset(it, 0, sizeof(*it));
	snprintf(it->label, sizeof(it->label), "%s", label);
	snprintf(it->shortcut, sizeof(it->shortcut), "%s", shortcut ? shortcut : "");
	it->cmd = cmd;
	it->arg = arg;
	it->enabled = enabled;
	it->checked = checked;
}

static void sep(struct menu *m)
{
	if (m->n_items >= MAX_MENU_ITEMS)
		return;
	struct menu_item *it = &m->items[m->n_items++];
	memset(it, 0, sizeof(*it));
	it->separator = true;
}

static bool has_selection(struct server *s)
{
	struct gwin *w = s->focused;
	if (w && w->type == GWIN_FOLDER && w->folder) {
		for (int i = 0; i < w->folder->list.n; i++)
			if (w->folder->selected[i])
				return true;
		return false;
	}
	if (!w) {
		for (int i = 0; i < s->n_desk; i++)
			if (s->desk[i].selected)
				return true;
	}
	return false;
}

static void build(struct server *s, int index)
{
	struct menu *m = &s->menus[index];
	m->n_items = 0;
	if (s->menu_owner) {
		struct menu *src = &s->menu_owner->shown[index];
		memcpy(m->items, src->items, sizeof(m->items));
		m->n_items = src->n_items;
		return;
	}
	struct gwin *w = s->focused;
	bool folder = w && w->type == GWIN_FOLDER;
	bool real_folder = folder && !w->folder->programs;
	bool sel = has_selection(s);
	switch (index) {
	case 0:
		item(m, "About GEM Desktop…", NULL, CMD_ABOUT, 0, true, false);
		sep(m);
		item(m, "Control Panel…", NULL, CMD_CONTROL_PANEL, 0, true, false);
		sep(m);
		for (int i = 0; i < s->cfg.n_accessories; i++)
			item(m, s->cfg.accessories[i].name, i == 0 ? "Ctrl+Alt+T" : NULL,
				CMD_ACCESSORY, i, true, false);
		break;
	case 1:
		item(m, "Open", "Enter", CMD_OPEN, 0, sel, false);
		item(m, "Show Info…", "Ctrl+I", CMD_INFO, 0, sel, false);
		sep(m);
		item(m, "New Folder", "Ctrl+N", CMD_NEW_FOLDER, 0, real_folder, false);
		item(m, "Close", "Backspace", CMD_CLOSE, 0, folder, false);
		item(m, "Close Window", "Ctrl+W", CMD_CLOSE_WINDOW, 0, w != NULL, false);
		sep(m);
		item(m, "Move to Trash", "Delete", CMD_TRASH, 0, sel && real_folder, false);
		item(m, "Empty Trash…", NULL, CMD_EMPTY_TRASH, 0, s->trash_full, false);
		sep(m);
		item(m, "Log Out…", "Ctrl+Q", CMD_QUIT, 0, true, false);
		break;
	case 2:
		item(m, "Show as Icons", NULL, CMD_VIEW_ICONS, 0, true,
			s->cfg.view == VIEW_ICONS);
		item(m, "Show as Text", NULL, CMD_VIEW_TEXT, 0, true,
			s->cfg.view == VIEW_TEXT);
		sep(m);
		item(m, "Sort by Name", NULL, CMD_SORT, SORT_NAME, true,
			s->cfg.sort == SORT_NAME);
		item(m, "Sort by Date", NULL, CMD_SORT, SORT_DATE, true,
			s->cfg.sort == SORT_DATE);
		item(m, "Sort by Size", NULL, CMD_SORT, SORT_SIZE, true,
			s->cfg.sort == SORT_SIZE);
		item(m, "Sort by Type", NULL, CMD_SORT, SORT_TYPE, true,
			s->cfg.sort == SORT_TYPE);
		break;
	case 3:
		for (int i = 0; i < n_desk_colours; i++) {
			char label[64];
			snprintf(label, sizeof(label), "%s Desk", desk_colours[i].name);
			item(m, label, NULL, CMD_DESK_COLOUR, i, true, s->cfg.desk_colour == i);
		}
		sep(m);
		/* The ST screen Atari programs start in, as TOS's Set Video. */
		item(m, "Atari Screen: Automatic", NULL, CMD_ATARI_REZ, -1, true,
			s->cfg.atari_rez < 0);
		item(m, "ST Low (320×200, 16 colours)", NULL, CMD_ATARI_REZ, 0, true,
			s->cfg.atari_rez == 0);
		item(m, "ST Medium (640×200, 4 colours)", NULL, CMD_ATARI_REZ, 1, true,
			s->cfg.atari_rez == 1);
		item(m, "ST High (640×400, mono)", NULL, CMD_ATARI_REZ, 2, true,
			s->cfg.atari_rez == 2);
		sep(m);
		item(m, "Menus Open on Touch", NULL, CMD_HOVER_MENUS, 0, true,
			s->cfg.hover_menus);
		item(m, "Tidy Desktop", NULL, CMD_TIDY_DESKTOP, 0, true, false);
		break;
	}
}

/* a small faceted gem, drawn for this desktop */
static void draw_mark(cairo_t *cr, double x, double y, bool inverted)
{
	struct rgb ink = inverted ? theme.paper : theme.ink;
	cairo_save(cr);
	cairo_translate(cr, x, y);
	cairo_set_line_width(cr, 1.3);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	cairo_move_to(cr, 3, 0);
	cairo_line_to(cr, 11, 0);
	cairo_line_to(cr, 14, 4);
	cairo_line_to(cr, 7, 13);
	cairo_line_to(cr, 0, 4);
	cairo_close_path(cr);
	ui_set(cr, theme.accent);
	cairo_fill_preserve(cr);
	ui_set(cr, ink);
	cairo_stroke(cr);
	cairo_move_to(cr, 0, 4);
	cairo_line_to(cr, 14, 4);
	cairo_move_to(cr, 5, 4);
	cairo_line_to(cr, 7, 13);
	cairo_line_to(cr, 9, 4);
	cairo_stroke(cr);
	cairo_restore(cr);
}

static int title_extra(int index)
{
	return index == 0 ? 20 : 0;  /* room for the mark */
}

void menubar_redraw(struct server *s)
{
	struct wlr_box a = s->screen;
	if (a.width <= 0)
		return;
	struct ui_canvas c;
	if (!ui_canvas_begin(&c, a.width, MENU_H))
		return;
	cairo_t *cr = c.cr;
	ui_set(cr, theme.paper);
	cairo_paint(cr);
	ui_set(cr, theme.ink);
	cairo_rectangle(cr, 0, MENU_H - 1, a.width, 1);
	cairo_fill(cr);

	int x = TITLE_X0;
	for (int i = 0; i < s->n_menus; i++) {
		struct menu *m = &s->menus[i];
		int tw = ui_text_width(cr, m->title, 13, true) + title_extra(i);
		m->title_x = x - 8;
		m->title_w = tw + 16;
		bool open = s->open_menu == i;
		if (open) {
			ui_set(cr, theme.select);
			cairo_rectangle(cr, m->title_x, 0, m->title_w, MENU_H - 1);
			cairo_fill(cr);
		}
		if (i == 0)
			draw_mark(cr, x, 6.5, open);
		ui_text(cr, m->title, x + title_extra(i), 5, 13, true,
			open ? theme.paper : theme.ink);
		x += tw + 18;
	}

	time_t now = time(NULL);
	strftime(s->clock_text, sizeof(s->clock_text), "%a %d %b   %H:%M",
		localtime(&now));
	int cw = ui_text_width(cr, s->clock_text, 13, false);
	ui_text(cr, s->clock_text, a.width - cw - 14, 5, 13, false, theme.ink);

	wlr_scene_node_set_position(&s->menubar->node, a.x, a.y);
	ui_canvas_end(&c, s->menubar);
}

static int menu_width(struct server *s, struct menu *m, cairo_t *cr)
{
	(void)s;
	int w = 160;
	for (int i = 0; i < m->n_items; i++) {
		struct menu_item *it = &m->items[i];
		if (it->separator)
			continue;
		int iw = 28 + ui_text_width(cr, it->label, 13, false) + 24 +
			(it->shortcut[0] ? ui_text_width(cr, it->shortcut, 12, false) : 0) + 14;
		if (iw > w)
			w = iw;
	}
	return w;
}

static int menu_height(struct menu *m)
{
	int h = MENU_PAD * 2;
	for (int i = 0; i < m->n_items; i++)
		h += m->items[i].separator ? SEP_H : ITEM_H;
	return h;
}

static struct wlr_box dropdown_box(struct server *s)
{
	if (s->open_menu < 0 || !s->dropdown->buffer)
		return (struct wlr_box){0, 0, 0, 0};
	struct menu *m = &s->menus[s->open_menu];
	return (struct wlr_box){
		s->screen.x + m->title_x,
		s->screen.y + MENU_H - 1,
		s->dropdown->buffer->width - SHADOW,
		s->dropdown->buffer->height - SHADOW,
	};
}

static void draw_dropdown(struct server *s)
{
	if (s->open_menu < 0) {
		wlr_scene_node_set_enabled(&s->dropdown->node, false);
		return;
	}
	struct menu *m = &s->menus[s->open_menu];
	/* measure with a scratch surface */
	cairo_surface_t *scratch = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *mcr = cairo_create(scratch);
	int w = menu_width(s, m, mcr);
	cairo_destroy(mcr);
	cairo_surface_destroy(scratch);
	int h = menu_height(m);

	struct ui_canvas c;
	if (!ui_canvas_begin(&c, w + SHADOW, h + SHADOW))
		return;
	cairo_t *cr = c.cr;
	cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
	cairo_rectangle(cr, SHADOW, SHADOW, w, h);
	cairo_fill(cr);
	ui_set(cr, theme.paper);
	cairo_rectangle(cr, 0, 0, w, h);
	cairo_fill(cr);
	ui_set(cr, theme.ink);
	cairo_set_line_width(cr, 1);
	cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1);
	cairo_stroke(cr);

	int y = MENU_PAD;
	for (int i = 0; i < m->n_items; i++) {
		struct menu_item *it = &m->items[i];
		if (it->separator) {
			/* GEM drew separators as dimmed dashes; we keep a dotted rule */
			ui_set(cr, theme.muted);
			double dash[] = {1, 2};
			cairo_set_dash(cr, dash, 2, 0);
			cairo_move_to(cr, 8, y + SEP_H / 2 + 0.5);
			cairo_line_to(cr, w - 8, y + SEP_H / 2 + 0.5);
			cairo_stroke(cr);
			cairo_set_dash(cr, NULL, 0, 0);
			y += SEP_H;
			continue;
		}
		bool hot = i == s->hot_item && it->enabled;
		if (hot) {
			ui_set(cr, theme.select);
			cairo_rectangle(cr, 3, y, w - 6, ITEM_H);
			cairo_fill(cr);
		}
		struct rgb fg = !it->enabled ? theme.muted : hot ? theme.paper : theme.ink;
		if (it->checked) {
			ui_set(cr, fg);
			cairo_set_line_width(cr, 1.8);
			cairo_move_to(cr, 9, y + 12);
			cairo_line_to(cr, 13, y + 16);
			cairo_line_to(cr, 19, y + 8);
			cairo_stroke(cr);
			cairo_set_line_width(cr, 1);
		}
		ui_text(cr, it->label, 28, y + 4, 13, false, fg);
		if (it->shortcut[0]) {
			int sw = ui_text_width(cr, it->shortcut, 12, false);
			ui_text(cr, it->shortcut, w - sw - 12, y + 5, 12, false,
				hot ? theme.paper : theme.muted);
		}
		y += ITEM_H;
	}
	struct menu *mm = &s->menus[s->open_menu];
	int x = s->screen.x + mm->title_x;
	if (x + w > s->screen.x + s->screen.width)
		x = s->screen.x + s->screen.width - w - 2;
	wlr_scene_node_set_position(&s->dropdown->node, x, s->screen.y + MENU_H - 1);
	wlr_scene_node_set_enabled(&s->dropdown->node, true);
	wlr_scene_node_raise_to_top(&s->dropdown->node);
	ui_canvas_end(&c, s->dropdown);
}

static void open_menu(struct server *s, int index)
{
	if (s->open_menu == index)
		return;
	s->open_menu = index;
	s->hot_item = -1;
	if (index >= 0)
		build(s, index);
	menubar_redraw(s);
	draw_dropdown(s);
}

void menubar_close(struct server *s)
{
	open_menu(s, -1);
}

void menubar_init(struct server *s)
{
	s->menubar = wlr_scene_buffer_create(s->layer_top, NULL);
	s->dropdown = wlr_scene_buffer_create(s->layer_top, NULL);
	wlr_scene_node_set_enabled(&s->dropdown->node, false);
	s->n_menus = N_MENUS;
	for (int i = 0; i < N_MENUS; i++)
		snprintf(s->menus[i].title, sizeof(s->menus[i].title), "%s", titles[i]);
}

/* Whose menus belong on the bar: the program in front, if it has any. */
static struct client_menus *menu_owner(struct server *s)
{
	struct gwin *w = s->focused;
	if (w) {
		struct client_menus *cm = NULL;
		if (w->type == GWIN_CLIENT && w->xdg && w->xdg->base->resource)
			cm = gem_menu_for_client(s,
				wl_resource_get_client(w->xdg->base->resource));
		if (cm != s->menu_activated)
			s->menu_activated = NULL;  /* another window came to the front */
		if (cm && cm->n_shown > 0)
			return cm;
		if (cm || w->type == GWIN_CLIENT)
			return NULL;
	}
	if (s->menu_activated && s->menu_activated->n_shown > 0)
		return s->menu_activated;
	return NULL;
}

static void sync(struct server *s, bool force)
{
	struct client_menus *owner = menu_owner(s);
	if (owner == s->menu_owner && !force)
		return;
	menubar_close(s);
	s->menu_owner = owner;
	if (owner) {
		s->n_menus = owner->n_shown;
		for (int i = 0; i < owner->n_shown; i++)
			snprintf(s->menus[i].title, sizeof(s->menus[i].title), "%s",
				owner->shown[i].title);
	} else {
		s->n_menus = N_MENUS;
		for (int i = 0; i < N_MENUS; i++)
			snprintf(s->menus[i].title, sizeof(s->menus[i].title), "%s", titles[i]);
	}
	menubar_redraw(s);
}

void menubar_sync(struct server *s)
{
	sync(s, false);
}

void menubar_refresh(struct server *s)
{
	sync(s, true);
}

static int title_at(struct server *s, double x, double y)
{
	if (y < s->screen.y || y >= s->screen.y + MENU_H)
		return -1;
	double lx = x - s->screen.x;
	for (int i = 0; i < s->n_menus; i++) {
		struct menu *m = &s->menus[i];
		if (lx >= m->title_x && lx < m->title_x + m->title_w)
			return i;
	}
	return -1;
}

static int item_at(struct server *s, double x, double y)
{
	struct wlr_box b = dropdown_box(s);
	if (b.width == 0)
		return -1;
	/* the dropdown may have been nudged left to fit the screen */
	b.x = s->dropdown->node.x;
	if (x < b.x || x >= b.x + b.width || y < b.y || y >= b.y + b.height)
		return -1;
	struct menu *m = &s->menus[s->open_menu];
	int yy = b.y + MENU_PAD;
	for (int i = 0; i < m->n_items; i++) {
		int ih = m->items[i].separator ? SEP_H : ITEM_H;
		if (y >= yy && y < yy + ih)
			return m->items[i].separator ? -1 : i;
		yy += ih;
	}
	return -1;
}

bool menubar_wants_pointer(struct server *s, double x, double y)
{
	if (y >= s->screen.y && y < s->screen.y + MENU_H &&
			x >= s->screen.x && x < s->screen.x + s->screen.width)
		return true;
	if (s->open_menu >= 0) {
		struct wlr_box b = dropdown_box(s);
		b.x = s->dropdown->node.x;
		return x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height;
	}
	return false;
}

bool menubar_motion(struct server *s, double x, double y)
{
	int t = title_at(s, x, y);
	if (t >= 0 && (s->open_menu >= 0 || s->cfg.hover_menus)) {
		open_menu(s, t);
		return true;
	}
	if (s->open_menu >= 0) {
		int it = item_at(s, x, y);
		if (it != s->hot_item) {
			s->hot_item = it;
			draw_dropdown(s);
		}
	}
	return t >= 0;
}

bool menubar_button(struct server *s, double x, double y, bool pressed)
{
	int t = title_at(s, x, y);
	if (t >= 0) {
		if (pressed)
			open_menu(s, s->open_menu == t && !s->cfg.hover_menus ? -1 : t);
		return true;
	}
	if (s->open_menu >= 0) {
		int it = item_at(s, x, y);
		if (it >= 0) {
			if (!pressed) {
				struct menu_item mi = s->menus[s->open_menu].items[it];
				menubar_close(s);
				if (mi.enabled)
					run_command(s, mi.cmd, mi.arg);
			}
			return true;
		}
		if (pressed) {
			/* a click anywhere else just closes the menu */
			menubar_close(s);
			return true;
		}
		return false;
	}
	return menubar_wants_pointer(s, x, y);
}

void menubar_tick(struct server *s)
{
	char now_text[64];
	time_t now = time(NULL);
	strftime(now_text, sizeof(now_text), "%a %d %b   %H:%M", localtime(&now));
	if (strcmp(now_text, s->clock_text) != 0)
		menubar_redraw(s);
}

/* ---- commands ----------------------------------------------------------- */

static void about(struct server *s)
{
	alert_show(s, 'i', "About GEM Desktop",
		"GEM Desktop 0.1\n"
		"A Wayland desktop for Raspberry Pi,\n"
		"inspired by Digital Research's GEM.\n"
		"Copyright \u00a9 2026 AVC Technology Ltd.\n"
		"Open source under the MIT licence.\n"
		"\n"
		"Alt+Tab switches windows. Alt+drag moves them.\n"
		"Ctrl+Alt+T opens a terminal.\n"
		"Ctrl+Alt+Backspace leaves the desktop.",
		"OK", ALERT_NONE);
}

static void desktop_info(struct server *s)
{
	for (int i = 0; i < s->n_desk; i++) {
		struct desk_item *it = &s->desk[i];
		if (!it->selected)
			continue;
		char text[1024];
		if (it->path[0]) {
			struct fs_list l;
			int n = fs_list_dir(it->path, &l, false) == 0 ? l.n : 0;
			fs_list_free(&l);
			snprintf(text, sizeof(text), "%s\nKind: %s\nLocation: %s\nContains: %d item%s",
				it->label, fs_kind_name(it->kind == DESK_HOME ? KIND_HOME :
				it->kind == DESK_REMOVABLE ? KIND_REMOVABLE : KIND_DRIVE),
				it->path, n, n == 1 ? "" : "s");
		} else {
			snprintf(text, sizeof(text), "%s\nKind: %s", it->label,
				it->kind == DESK_TRASH ? "Trash" : "Programs");
		}
		alert_show(s, 'i', "Info", text, "OK", ALERT_NONE);
		return;
	}
}

void run_command(struct server *s, enum menu_cmd cmd, int arg)
{
	struct gwin *w = s->focused;
	bool folder = w && w->type == GWIN_FOLDER;
	switch (cmd) {
	case CMD_NONE:
		break;
	case CMD_CLIENT:
		if (s->menu_owner)
			gem_menu_selected(s->menu_owner, arg >> 8, arg & 0xFF);
		break;
	case CMD_ABOUT:
		about(s);
		break;
	case CMD_CONTROL_PANEL:
		control_panel_open(s, NULL);
		break;
	case CMD_ACCESSORY:
		if (arg >= 0 && arg < s->cfg.n_accessories)
			spawn(s->cfg.accessories[arg].command);
		break;
	case CMD_OPEN:
		if (folder)
			folder_open_selected(w);
		else
			for (int i = 0; i < s->n_desk; i++)
				if (s->desk[i].selected)
					desktop_open(s, i);
		break;
	case CMD_INFO:
		if (folder)
			folder_info(w);
		else if (!w)
			desktop_info(s);
		break;
	case CMD_NEW_FOLDER:
		if (folder)
			folder_new_folder(w);
		break;
	case CMD_CLOSE:
		if (folder)
			folder_go_up(w);
		break;
	case CMD_CLOSE_WINDOW:
		if (w)
			gwin_close(w, "Close Window in the menu");
		break;
	case CMD_TRASH:
		if (folder) {
			char **paths;
			int n = folder_selection(w, &paths);
			struct gwin *a = NULL;
			if (n > 0) {
				char text[256];
				snprintf(text, sizeof(text), "Move %d item%s to the Trash?", n,
					n == 1 ? "" : "s");
				a = alert_show(s, '?', "Move to Trash", text, "Trash|Cancel",
					ALERT_TRASH_SELECTION);
			}
			if (a) {
				a->alert->paths = paths;
				a->alert->n_paths = n;
			} else {
				for (int i = 0; i < n; i++)
					free(paths[i]);
				free(paths);
			}
		}
		break;
	case CMD_EMPTY_TRASH:
		alert_show(s, '!', "Empty Trash",
			"Delete everything in the Trash?\nThis cannot be undone.",
			"Empty|Cancel", ALERT_EMPTY_TRASH);
		break;
	case CMD_QUIT:
		alert_show(s, '?', "Log Out",
			"Leave GEM Desktop?\nApplications that are still open will close.",
			"Log Out|Cancel", ALERT_QUIT);
		break;
	case CMD_VIEW_ICONS:
	case CMD_VIEW_TEXT:
		s->cfg.view = cmd == CMD_VIEW_TEXT ? VIEW_TEXT : VIEW_ICONS;
		config_save(&s->cfg);
		folders_refresh_all(s);
		break;
	case CMD_SORT:
		s->cfg.sort = arg;
		config_save(&s->cfg);
		folders_refresh_all(s);
		break;
	case CMD_DESK_COLOUR:
		s->cfg.desk_colour = arg;
		config_save(&s->cfg);
		desktop_redraw(s);
		menubar_redraw(s);
		folders_refresh_all(s);
		break;
	case CMD_HOVER_MENUS:
		s->cfg.hover_menus = !s->cfg.hover_menus;
		config_save(&s->cfg);
		break;
	case CMD_ATARI_REZ:
		s->cfg.atari_rez = arg;
		config_save(&s->cfg);
		break;
	case CMD_TIDY_DESKTOP:
		desktop_tidy(s);
		break;
	}
}
