/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * Folder windows, drawn by the desktop itself as GEM did. Opening a folder
 * shows it in the same window; the close box goes back up a level and
 * closes the window once you are back where you started.
 */
#define _GNU_SOURCE
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "floppy.h"
#include "runlock.h"
#include <sys/stat.h>
#include <unistd.h>

#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_scene.h>

#include "server.h"

#define SCROLLBAR_W 18
#define ARROW_H 18      /* the scroll bar's arrow boxes */
#define PAD 8

static struct server *srv(struct gwin *w) { return w->server; }

static bool is_text_view(struct gwin *w)
{
	return srv(w)->cfg.view == VIEW_TEXT;
}

static int columns(struct gwin *w)
{
	int c = (w->w - PAD * 2 - SCROLLBAR_W) / CELL_W;
	return c < 1 ? 1 : c;
}

static int content_height(struct gwin *w)
{
	struct folder_state *f = w->folder;
	if (is_text_view(w))
		return ROW_H + f->list.n * ROW_H + PAD;
	int rows = (f->list.n + columns(w) - 1) / columns(w);
	return rows * CELL_H + PAD * 2;
}

static int view_height(struct gwin *w)
{
	return w->h - INFO_H;
}

/* The slider's track: between the two arrow boxes. */
static void scroll_track(struct gwin *w, int *y, int *h)
{
	int bottom = w->maximized ? w->h : w->h - SIZEBOX;
	*y = INFO_H + ARROW_H;
	*h = bottom - ARROW_H - *y;
}

static void clamp_scroll(struct gwin *w)
{
	struct folder_state *f = w->folder;
	int max = content_height(w) - view_height(w);
	if (max < 0)
		max = 0;
	if (f->scroll > max)
		f->scroll = max;
	if (f->scroll < 0)
		f->scroll = 0;
}

static struct wlr_box item_box(struct gwin *w, int i)
{
	struct folder_state *f = w->folder;
	if (is_text_view(w))
		return (struct wlr_box){0, INFO_H + ROW_H + i * ROW_H - f->scroll,
			w->w - SCROLLBAR_W, ROW_H};
	int cols = columns(w);
	int used = cols * CELL_W;
	int x0 = PAD + (w->w - PAD * 2 - SCROLLBAR_W - used) / 2;
	return (struct wlr_box){x0 + (i % cols) * CELL_W,
		INFO_H + PAD + (i / cols) * CELL_H - f->scroll, CELL_W, CELL_H};
}

/* the home folder shows as ~ */
static void pretty_path(struct server *s, const char *path, char *out, size_t len)
{
	/* inside a floppy image: A:\FOLDER as an Atari would say it */
	const char *root = disk_root_for_dir(path);
	if (root) {
		char atari[512];
		snprintf(atari, sizeof(atari), "A:\\%s", path + strlen(root) +
			(path[strlen(root)] == '/'));
		for (char *p = atari; *p; p++)
			if (*p == '/')
				*p = '\\';
		char home_img[1024];
		const char *img = disk_image_for_dir(path);
		if (fs_is_inside(img, s->home))
			snprintf(home_img, sizeof(home_img), "~%s", img + strlen(s->home));
		else
			snprintf(home_img, sizeof(home_img), "%s", img);
		snprintf(out, len, "%s on %s", atari, home_img);
		return;
	}
	size_t n = strlen(s->home);
	if (n > 1 && strncmp(path, s->home, n) == 0 && (path[n] == '/' || !path[n]))
		snprintf(out, len, "~%s", path + n);
	else
		snprintf(out, len, "%s", path);
}

static void format_date(time_t t, char *buf, size_t len)
{
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(buf, len, "%d %b %Y %H:%M", &tm);
}

void folder_redraw(struct gwin *w)
{
	struct folder_state *f = w->folder;
	if (!f)
		return;
	clamp_scroll(w);
	struct ui_canvas c;
	if (!ui_canvas_begin(&c, w->w, w->h))
		return;
	cairo_t *cr = c.cr;
	ui_set(cr, theme.paper);
	cairo_paint(cr);

	/* content */
	cairo_save(cr);
	cairo_rectangle(cr, 0, INFO_H, w->w, w->h - INFO_H);
	cairo_clip(cr);
	if (is_text_view(w)) {
		int name_w = w->w - SCROLLBAR_W - 28 - 90 - 150 - 16;
		if (name_w < 80)
			name_w = 80;
		for (int i = 0; i < f->list.n; i++) {
			struct wlr_box b = item_box(w, i);
			if (b.y + b.height < INFO_H || b.y > w->h)
				continue;
			struct fs_entry *e = &f->list.items[i];
			bool sel = f->selected[i];
			if (sel) {
				ui_set(cr, theme.select);
				cairo_rectangle(cr, 2, b.y, b.width - 4, b.height);
				cairo_fill(cr);
			}
			struct rgb fg = sel ? theme.paper : theme.ink;
			struct rgb dim = sel ? theme.paper : theme.muted;
			ui_icon(cr, e->kind, 8, b.y + 3, 16, sel);
			ui_text_ellipsized(cr, e->name, 30, b.y + 3, name_w, 12, false, fg);
			char size[32] = "", date[48] = "";
			if (!f->programs) {
				if (!e->is_dir)
					fs_human_size(e->size, size, sizeof(size));
				format_date(e->mtime, date, sizeof(date));
			}
			int sw = ui_text_width(cr, size, 12, false);
			ui_text(cr, size, 30 + name_w + 90 - sw, b.y + 3, 12, false, dim);
			ui_text(cr, date, 30 + name_w + 106, b.y + 3, 12, false, dim);
		}
		/* column header, pinned */
		ui_set(cr, theme.paper);
		cairo_rectangle(cr, 0, INFO_H, w->w, ROW_H);
		cairo_fill(cr);
		ui_text(cr, "Name", 30, INFO_H + 4, 11, true, theme.muted);
		if (!f->programs) {
			ui_text(cr, "Size", 30 + name_w + 90 - 24, INFO_H + 4, 11, true,
				theme.muted);
			ui_text(cr, "Modified", 30 + name_w + 106, INFO_H + 4, 11, true,
				theme.muted);
		}
		ui_set(cr, theme.muted);
		cairo_rectangle(cr, 0, INFO_H + ROW_H - 1, w->w - SCROLLBAR_W, 1);
		cairo_fill(cr);
	} else {
		for (int i = 0; i < f->list.n; i++) {
			struct wlr_box b = item_box(w, i);
			if (b.y + b.height < INFO_H || b.y > w->h)
				continue;
			struct fs_entry *e = &f->list.items[i];
			bool sel = f->selected[i];
			double ix = b.x + (CELL_W - ICON_PX) / 2.0;
			ui_icon(cr, e->kind, ix, b.y + 2, ICON_PX, sel);
			ui_label(cr, e->name, b.x + CELL_W / 2.0, b.y + ICON_PX + 5,
				CELL_W - 6, sel, false);
		}
		if (f->list.n == 0)
			ui_text_centered(cr, f->programs ? "No programs found" : "This folder is empty",
				(w->w - SCROLLBAR_W) / 2.0, INFO_H + 40, w->w - 40, 13, false,
				theme.muted);
	}
	cairo_restore(cr);

	/* info line, as in GEM: how much is here */
	ui_set(cr, theme.paper);
	cairo_rectangle(cr, 0, 0, w->w, INFO_H);
	cairo_fill(cr);
	char info[1400], size[32], pretty[1024];
	pretty_path(srv(w), f->path, pretty, sizeof(pretty));
	int nsel = 0;
	for (int i = 0; i < f->list.n; i++)
		nsel += f->selected[i];
	if (f->programs) {
		snprintf(info, sizeof(info), "%d programs", f->list.n);
	} else {
		fs_human_size(f->list.total_size, size, sizeof(size));
		if (nsel)
			snprintf(info, sizeof(info), "%d of %d selected   ·   %s", nsel,
				f->list.n, pretty);
		else
			snprintf(info, sizeof(info), "%d item%s, %s   ·   %s", f->list.n,
				f->list.n == 1 ? "" : "s", size, pretty);
	}
	ui_text_ellipsized(cr, info, 8, 4, w->w - 16, 12, false,
		w->active ? theme.ink : theme.muted);
	ui_set(cr, w->active ? theme.ink : theme.muted);
	cairo_rectangle(cr, 0, INFO_H - 1, w->w, 1);
	cairo_fill(cr);

	/* scroll bar, as in GEM: arrow boxes at each end and a slider in a
	 * half-tone track */
	int sx = w->w - SCROLLBAR_W;
	int bottom = w->maximized ? w->h : w->h - SIZEBOX;
	int track_y, track_h;
	scroll_track(w, &track_y, &track_h);
	ui_dither(cr, sx, INFO_H, SCROLLBAR_W, bottom - INFO_H, theme.face, theme.light);
	ui_set(cr, w->active ? theme.ink : theme.muted);
	cairo_rectangle(cr, sx, INFO_H, 1, bottom - INFO_H);
	cairo_fill(cr);
	struct rgb arrow = w->active ? theme.ink : theme.muted;
	if (track_h >= 0) {
		ui_bevel(cr, sx, INFO_H - 1, SCROLLBAR_W, ARROW_H + 1, false);
		ui_arrow(cr, sx + SCROLLBAR_W / 2.0, INFO_H + ARROW_H / 2.0, 0, arrow);
		ui_bevel(cr, sx, bottom - ARROW_H, SCROLLBAR_W, ARROW_H, false);
		ui_arrow(cr, sx + SCROLLBAR_W / 2.0, bottom - ARROW_H / 2.0, 1, arrow);
	}
	int ch = content_height(w), vh = view_height(w);
	if (w->active && track_h > 8) {
		int th = track_h, ty = track_y;
		if (ch > vh) {
			th = track_h * vh / ch;
			if (th < 16)
				th = 16;
			ty = track_y + (track_h - th) * f->scroll / (ch - vh);
		}
		ui_bevel(cr, sx, ty, SCROLLBAR_W, th, false);
	}

	/* size box */
	if (!w->maximized) {
		int bx = w->w - SIZEBOX, by = w->h - SIZEBOX;
		ui_bevel(cr, bx, by, SIZEBOX, SIZEBOX, false);
		if (w->active) {
			ui_set(cr, theme.ink);
			cairo_set_line_width(cr, 1);
			cairo_rectangle(cr, bx + 5.5, by + 5.5, 8, 8);
			cairo_stroke(cr);
			cairo_rectangle(cr, bx + 3.5, by + 3.5, 5, 5);
			ui_set(cr, theme.face);
			cairo_fill_preserve(cr);
			ui_set(cr, theme.ink);
			cairo_stroke(cr);
		}
	}
	ui_canvas_end(&c, w->body);
}

static void set_title_from_path(struct gwin *w)
{
	struct folder_state *f = w->folder;
	struct server *s = srv(w);
	const char *title;
	if (f->programs)
		title = "Programs";
	else if (strcmp(f->path, s->home) == 0)
		title = "Home";
	else if (strcmp(f->path, "/") == 0)
		title = "System";
	else if (strstr(f->path, "/Trash/files") &&
			strcmp(fs_basename(f->path), "files") == 0)
		title = "Trash";
	else
		title = fs_basename(f->path);
	if (disk_is_read_only(f->path)) {
		char ro[300];
		snprintf(ro, sizeof(ro), "%s (read-only)", title);
		gwin_set_title(w, ro);
		return;
	}
	gwin_set_title(w, title);
}

static void load(struct gwin *w, bool keep_selection)
{
	struct folder_state *f = w->folder;
	struct server *s = srv(w);
	char **keep = NULL;
	int n_keep = 0;
	if (keep_selection && f->selected) {
		keep = calloc(f->list.n + 1, sizeof(char *));
		for (int i = 0; keep && i < f->list.n; i++)
			if (f->selected[i])
				keep[n_keep++] = strdup(f->list.items[i].name);
	}
	fs_list_free(&f->list);
	free(f->selected);
	f->selected = NULL;
	if (f->programs) {
		fs_load_apps(&f->list, s->home);
	} else {
		fs_list_dir(f->path, &f->list, false);
		fs_list_sort(&f->list, s->cfg.sort);
		struct stat st;
		f->mtime = stat(f->path, &st) == 0 ? st.st_mtime : 0;
	}
	f->selected = calloc(f->list.n + 1, sizeof(bool));
	for (int k = 0; k < n_keep; k++) {
		for (int i = 0; i < f->list.n; i++)
			if (strcmp(f->list.items[i].name, keep[k]) == 0)
				f->selected[i] = true;
		free(keep[k]);
	}
	free(keep);
}

static struct gwin *new_folder_window(struct server *s, const char *path,
		bool programs)
{
	struct gwin *w = gwin_create(s, GWIN_FOLDER, 520, 340, "");
	if (!w)
		return NULL;
	w->folder = calloc(1, sizeof(*w->folder));
	struct folder_state *f = w->folder;
	snprintf(f->path, sizeof(f->path), "%s", path);
	snprintf(f->root, sizeof(f->root), "%s", path);
	f->programs = programs;
	f->last_click_item = -1;
	load(w, false);
	set_title_from_path(w);
	if (programs)
		gwin_set_size(w, 560, 400);
	gwin_place(s, w);
	gwin_focus(w);
	folder_redraw(w);
	return w;
}

struct gwin *folder_open(struct server *s, const char *path, const char *title)
{
	(void)title;
	/* GEM brings an existing window forward rather than opening twice */
	struct gwin *w;
	wl_list_for_each(w, &s->windows, link) {
		if (w->type == GWIN_FOLDER && !w->folder->programs &&
				strcmp(w->folder->path, path) == 0) {
			gwin_focus(w);
			return w;
		}
	}
	return new_folder_window(s, path, false);
}

struct gwin *programs_open(struct server *s)
{
	struct gwin *w;
	wl_list_for_each(w, &s->windows, link) {
		if (w->type == GWIN_FOLDER && w->folder->programs) {
			gwin_focus(w);
			return w;
		}
	}
	return new_folder_window(s, "", true);
}

void folder_free(struct gwin *w)
{
	fs_list_free(&w->folder->list);
	free(w->folder->selected);
	free(w->folder);
	w->folder = NULL;
}

static void navigate(struct gwin *w, const char *path)
{
	struct folder_state *f = w->folder;
	snprintf(f->path, sizeof(f->path), "%s", path);
	f->scroll = 0;
	f->last_click_item = -1;
	load(w, false);
	set_title_from_path(w);
	folder_redraw(w);
}

void folder_go_up(struct gwin *w)
{
	struct folder_state *f = w->folder;
	char parent[1024];
	if (f->programs || strcmp(f->path, f->root) == 0 ||
			!fs_parent(f->path, parent, sizeof(parent))) {
		gwin_destroy(w);
		return;
	}
	navigate(w, parent);
}

void folder_refresh(struct gwin *w, bool force)
{
	struct folder_state *f = w->folder;
	if (!f || f->programs)
		return;
	struct stat st;
	if (stat(f->path, &st) != 0) {
		/* the folder went away (drive removed?): back up until it exists */
		char parent[1024];
		while (stat(f->path, &st) != 0 && fs_parent(f->path, parent, sizeof(parent)))
			snprintf(f->path, sizeof(f->path), "%s", parent);
		force = true;
	}
	if (!force && st.st_mtime == f->mtime)
		return;
	load(w, true);
	set_title_from_path(w);
	folder_redraw(w);
}

void folder_poll(struct server *s)
{
	struct gwin *w, *tmp;
	wl_list_for_each_safe(w, tmp, &s->windows, link)
		if (w->type == GWIN_FOLDER)
			folder_refresh(w, false);
}

void folders_refresh_all(struct server *s)
{
	struct gwin *w;
	wl_list_for_each(w, &s->windows, link) {
		if (w->type != GWIN_FOLDER)
			continue;
		if (w->folder->programs) {
			folder_redraw(w);
			continue;
		}
		load(w, true);
		folder_redraw(w);
		gwin_redraw_frame(w);
	}
}

int folder_item_at(struct gwin *w, double lx, double ly)
{
	struct folder_state *f = w->folder;
	if (ly < INFO_H || lx >= w->w - SCROLLBAR_W)
		return -1;
	if (is_text_view(w) && ly < INFO_H + ROW_H)
		return -1;
	for (int i = 0; i < f->list.n; i++) {
		struct wlr_box b = item_box(w, i);
		if (!is_text_view(w)) {
			/* icon plus label, not the whole cell */
			b.x += 6;
			b.width -= 12;
			b.height -= 8;
		}
		if (lx >= b.x && lx < b.x + b.width && ly >= b.y && ly < b.y + b.height)
			return i;
	}
	return -1;
}

int folder_selection(struct gwin *w, char ***paths)
{
	struct folder_state *f = w->folder;
	int n = 0;
	*paths = calloc(f->list.n + 1, sizeof(char *));
	for (int i = 0; i < f->list.n; i++)
		if (f->selected[i])
			(*paths)[n++] = strdup(f->list.items[i].path);
	return n;
}

/* Append `in` to `out` in single quotes for /bin/sh. */
static bool sh_quote(char *out, size_t size, const char *in)
{
	size_t n = strlen(out);
	if (n + 1 >= size)
		return false;
	out[n++] = '\'';
	for (; *in; in++) {
		const char *piece = *in == '\'' ? "'\\''" : NULL;
		size_t len = piece ? strlen(piece) : 1;
		if (n + len + 2 >= size)
			return false;
		if (piece)
			memcpy(out + n, piece, len);
		else
			out[n] = *in;
		n += len;
	}
	out[n++] = '\'';
	out[n] = 0;
	return true;
}

static bool is_atari_program(const char *path)
{
	const char *dot = strrchr(path, '.');
	static const char *exts[] = {"prg", "tos", "ttp", "app", "gtp", NULL};
	if (!dot || strchr(dot, '/'))
		return false;
	for (int i = 0; exts[i]; i++)
		if (strcasecmp(dot + 1, exts[i]) == 0)
			return true;
	return false;
}

/* Atari programs run under gemrun in a terminal, which stays open at the
 * end so their last words can be read. GEM programs get their own windows
 * in a later version. */
/* gemrun sits next to gemdesk, both in the build folder and once installed;
 * fall back to the PATH. */
void find_gemrun(char *out, size_t size)
{
	char self[PATH_MAX];
	ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (n > 0) {
		self[n] = 0;
		char *slash = strrchr(self, '/');
		if (slash) {
			*slash = 0;
			snprintf(out, size, "%s/gemrun", self);
			if (access(out, X_OK) == 0)
				return;
		}
	}
	snprintf(out, size, "gemrun");
}

/* Is the program in a folder called AUTO? */
static bool in_auto_folder(const char *path)
{
	const char *end = strrchr(path, '/');
	if (!end)
		return false;
	const char *start = end;
	while (start > path && start[-1] != '/')
		start--;
	return end - start == 4 && !strncasecmp(start, "AUTO", 4);
}

static void run_atari_program(struct server *s, const char *path)
{
	char cmd[4096], gemrun[PATH_MAX];
	find_gemrun(gemrun, sizeof(gemrun));
	const char *ext = strrchr(path, '.');
	/* .TOS programs get a window too: on an ST they use the whole
	 * screen, and many (games especially) draw on it. Only .TTP ones,
	 * which take a command line, stay in a terminal. */
	bool windowed = ext && (strcasecmp(ext, ".prg") == 0 ||
		strcasecmp(ext, ".app") == 0 || strcasecmp(ext, ".gtp") == 0 ||
		strcasecmp(ext, ".tos") == 0);

	/* Double-clicking a program that is already open does not start a
	 * second copy. */
	char real[PATH_MAX];
	if (windowed && realpath(path, real) && runlock_held(real)) {
		char text[400];
		snprintf(text, sizeof(text), "%s is already running.", fs_basename(path));
		alert_show(s, 'i', "Atari Program", text, "OK", ALERT_NONE);
		return;
	}

	/* A program on an opened floppy image sees the disk as A: (its files,
	 * and its sectors for programs that read the disk directly), and the
	 * folder holding the image as C:. */
	char a_map[PATH_MAX + 4] = "", r_map[PATH_MAX + 4] = "", c_dir[PATH_MAX] = "";
	const char *root = disk_root_for_dir(path);
	if (root) {
		disk_sync(s, root);    /* so the sectors match the files */
		snprintf(a_map, sizeof(a_map), "A=%s", root);
		snprintf(r_map, sizeof(r_map), "A=%s", disk_image_for_dir(path));
		fs_parent(disk_image_for_dir(path), c_dir, sizeof(c_dir));
	}
	char *argv[14];
	int argc = 0;
	argv[argc++] = gemrun;
	if (windowed)
		argv[argc++] = "-w";
	/* Options > ST Low/Medium/High picks the screen for every program.
	 * Left on Automatic, programs on a floppy image, and those in an AUTO
	 * folder (which run before GEM, on an ST booting from the disk), start
	 * in low res: they are mostly games, demos and art programs made for a
	 * colour monitor. Programs on the hard disk keep high res. */
	static const char *rez_names[3] = {"low", "medium", "high"};
	int rez = s->cfg.atari_rez;
	if (rez < 0 && (root || in_auto_folder(path)))
		rez = 0;
	if (rez >= 0 && rez < 3) {
		argv[argc++] = "-R";
		argv[argc++] = (char *)rez_names[rez];
	}
	if (root) {
		argv[argc++] = "-d";
		argv[argc++] = a_map;
		argv[argc++] = "-r";
		argv[argc++] = r_map;
		argv[argc++] = "-C";
		argv[argc++] = c_dir;
	}
	argv[argc++] = (char *)path;
	argv[argc] = NULL;

	/* GEM programs (.PRG, .APP, .GTP) open their own windows on the
	 * desktop, and so does the screen of any that turn out not to use
	 * GEM, and .TOS ones; .TTP ones talk to a terminal. */
	if (windowed) {
		spawn_argv(argv);
		return;
	}
	snprintf(cmd, sizeof(cmd), "%s -e sh -c ", s->cfg.terminal);
	if (!sh_quote(cmd, sizeof(cmd), "\"$0\" \"$@\"; echo; "
			"printf 'Press Return to close.'; read x"))
		return;
	for (int i = 0; i < argc; i++) {
		if (strlen(cmd) + 2 >= sizeof(cmd))
			return;
		strcat(cmd, " ");
		if (!sh_quote(cmd, sizeof(cmd), argv[i]))
			return;
	}
	spawn(cmd);
}

static void open_as_text(struct server *s, const char *path)
{
	for (int i = 0; i < s->cfg.n_accessories; i++) {
		if (strcmp(s->cfg.accessories[i].name, "Text Editor") == 0) {
			char *argv[] = {s->cfg.accessories[i].command, (char *)path, NULL};
			spawn_argv(argv);
			return;
		}
	}
	char *argv[] = {s->cfg.terminal, "-e", "less", (char *)path, NULL};
	spawn_argv(argv);
}

void open_path(struct server *s, const char *path, enum fs_kind kind)
{
	size_t n = strlen(path);
	if (control_is_cpx(path)) {
		control_panel_open(s, path);
		return;
	}
	if (is_atari_program(path)) {
		run_atari_program(s, path);
		return;
	}
	if (kind == KIND_FLOPPY || floppy_is_image_name(path)) {
		disk_open(s, path);
		return;
	}
	if (n > 8 && strcmp(path + n - 8, ".desktop") == 0) {
		struct fs_entry app;
		if (fs_parse_desktop_file(path, &app)) {
			char cmd[2048];
			if (app.terminal)
				snprintf(cmd, sizeof(cmd), "%s -e %s", s->cfg.terminal, app.exec);
			else
				snprintf(cmd, sizeof(cmd), "%s", app.exec);
			spawn(cmd);
			free(app.name);
			free(app.path);
			free(app.exec);
			return;
		}
	}
	if (kind == KIND_APP && access(path, X_OK) == 0 &&
			fs_is_native_program(path)) {
		char *argv[] = {(char *)path, NULL};
		spawn_argv(argv);
		return;
	}
	/* Anything else is never run, even with the execute bit set (every
	 * file on a Windows drive under WSL has it). Unknown files that read
	 * as text open in the text editor, or in a terminal viewer. */
	if ((kind == KIND_FILE || kind == KIND_APP) && fs_looks_like_text(path)) {
		open_as_text(s, path);
		return;
	}
	char *argv[] = {"xdg-open", (char *)path, NULL};
	spawn_argv(argv);
}

static void open_item(struct gwin *w, int i)
{
	struct folder_state *f = w->folder;
	struct server *s = srv(w);
	if (i < 0 || i >= f->list.n)
		return;
	struct fs_entry *e = &f->list.items[i];
	if (f->programs) {
		char cmd[2048];
		if (e->terminal)
			snprintf(cmd, sizeof(cmd), "%s -e %s", s->cfg.terminal, e->exec);
		else
			snprintf(cmd, sizeof(cmd), "%s", e->exec);
		spawn(cmd);
		return;
	}
	if (e->is_dir) {
		char path[1024];
		snprintf(path, sizeof(path), "%s", e->path);
		navigate(w, path);
		return;
	}
	open_path(s, e->path, e->kind);
}

void folder_open_selected(struct gwin *w)
{
	struct folder_state *f = w->folder;
	for (int i = 0; i < f->list.n; i++) {
		if (f->selected[i]) {
			bool dir = f->list.items[i].is_dir;
			open_item(w, i);
			if (dir)
				return;  /* the list has been replaced */
		}
	}
}

void folder_button(struct gwin *w, double lx, double ly, bool pressed,
		uint32_t time, uint32_t modifiers)
{
	struct folder_state *f = w->folder;
	struct server *s = srv(w);
	if (!pressed)
		return;
	/* the scroll bar: the arrow boxes step a row, a click in the track
	 * pages up or down */
	int bottom = w->maximized ? w->h : w->h - SIZEBOX;
	if (lx >= w->w - SCROLLBAR_W && ly >= INFO_H && ly < bottom) {
		int vh = view_height(w);
		int ch = content_height(w);
		int track_y, track_h;
		scroll_track(w, &track_y, &track_h);
		int step = is_text_view(w) ? ROW_H : CELL_H / 2;
		if (ch > vh) {
			if (ly < track_y) {
				f->scroll -= step;
			} else if (ly >= track_y + track_h) {
				f->scroll += step;
			} else {
				int th = track_h * vh / ch;
				if (th < 16)
					th = 16;
				int thumb_y = track_y + (track_h - th) * f->scroll / (ch - vh);
				f->scroll += ly < thumb_y ? -vh + 20 : vh - 20;
			}
			folder_redraw(w);
		}
		return;
	}
	int i = folder_item_at(w, lx, ly);
	bool additive = modifiers & (WLR_MODIFIER_CTRL | WLR_MODIFIER_SHIFT);
	if (i < 0) {
		if (!additive)
			memset(f->selected, 0, f->list.n * sizeof(bool));
		f->last_click_item = -1;
		folder_redraw(w);
		return;
	}
	bool dbl = f->last_click_item == i && time - f->last_click_time < 450;
	f->last_click_item = i;
	f->last_click_time = time;
	if (dbl) {
		f->last_click_item = -1;
		open_item(w, i);
		return;
	}
	if (additive) {
		f->selected[i] = !f->selected[i];
	} else if (!f->selected[i]) {
		memset(f->selected, 0, f->list.n * sizeof(bool));
		f->selected[i] = true;
	}
	folder_redraw(w);
	if (f->selected[i] && !f->programs)
		drag_begin_files(s, w, s->cursor->x, s->cursor->y);
}

void folder_scroll(struct gwin *w, double delta)
{
	w->folder->scroll += (int)(delta * 4);
	folder_redraw(w);
}

static void select_only(struct gwin *w, int i)
{
	struct folder_state *f = w->folder;
	if (f->list.n == 0)
		return;
	if (i < 0)
		i = 0;
	if (i >= f->list.n)
		i = f->list.n - 1;
	memset(f->selected, 0, f->list.n * sizeof(bool));
	f->selected[i] = true;
	/* keep it in view */
	struct wlr_box b = item_box(w, i);
	int top = INFO_H + (is_text_view(w) ? ROW_H : 0);
	if (b.y < top)
		f->scroll -= top - b.y;
	else if (b.y + b.height > w->h)
		f->scroll += b.y + b.height - w->h;
	folder_redraw(w);
}

bool folder_key(struct gwin *w, xkb_keysym_t sym, uint32_t modifiers)
{
	struct folder_state *f = w->folder;
	int cur = -1;
	for (int i = 0; i < f->list.n; i++) {
		if (f->selected[i]) {
			cur = i;
			break;
		}
	}
	int step = is_text_view(w) ? 1 : columns(w);
	switch (sym) {
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		folder_open_selected(w);
		return true;
	case XKB_KEY_BackSpace:
		folder_go_up(w);
		return true;
	case XKB_KEY_Delete:
		run_command(srv(w), CMD_TRASH, 0);
		return true;
	case XKB_KEY_Right:
		select_only(w, cur + 1);
		return true;
	case XKB_KEY_Left:
		select_only(w, cur < 0 ? 0 : cur - 1);
		return true;
	case XKB_KEY_Down:
		select_only(w, cur < 0 ? 0 : cur + step);
		return true;
	case XKB_KEY_Up:
		select_only(w, cur < 0 ? 0 : cur - step);
		return true;
	case XKB_KEY_Home:
		select_only(w, 0);
		return true;
	case XKB_KEY_End:
		select_only(w, f->list.n - 1);
		return true;
	case XKB_KEY_a:
	case XKB_KEY_A:
		if (modifiers & WLR_MODIFIER_CTRL) {
			for (int i = 0; i < f->list.n; i++)
				f->selected[i] = true;
			folder_redraw(w);
			return true;
		}
		return false;
	default:
		return false;
	}
}

void folder_new_folder(struct gwin *w)
{
	struct folder_state *f = w->folder;
	char made[512];
	int r = fs_make_folder(f->path, made, sizeof(made));
	if (r != 0) {
		alert_show(srv(w), '!', "New Folder",
			"The folder could not be made here.\nYou may not have permission.",
			"OK", ALERT_NONE);
		return;
	}
	load(w, false);
	for (int i = 0; i < f->list.n; i++) {
		if (strcmp(f->list.items[i].name, made) == 0) {
			select_only(w, i);
			break;
		}
	}
	folder_redraw(w);
}

void folder_info(struct gwin *w)
{
	struct folder_state *f = w->folder;
	for (int i = 0; i < f->list.n; i++) {
		if (!f->selected[i])
			continue;
		struct fs_entry *e = &f->list.items[i];
		char text[2048], size[32], date[48], pretty[1024];
		pretty_path(srv(w), f->path, pretty, sizeof(pretty));
		if (f->programs) {
			snprintf(text, sizeof(text), "%s\nKind: Program\nCommand: %s\nFile: %s",
				e->name, e->exec, e->path);
		} else {
			fs_human_size(e->size, size, sizeof(size));
			format_date(e->mtime, date, sizeof(date));
			if (e->is_dir) {
				struct fs_list l;
				int n = fs_list_dir(e->path, &l, false) == 0 ? l.n : 0;
				fs_list_free(&l);
				snprintf(text, sizeof(text),
					"%s\nKind: Folder\nContains: %d item%s\nModified: %s\nLocation: %s",
					e->name, n, n == 1 ? "" : "s", date, pretty);
			} else {
				snprintf(text, sizeof(text),
					"%s\nKind: %s\nSize: %s\nModified: %s\nLocation: %s",
					e->name, fs_kind_name(e->kind), size, date, pretty);
			}
		}
		alert_show(srv(w), 'i', "Info", text, "OK", ALERT_NONE);
		return;
	}
}
