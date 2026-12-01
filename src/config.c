/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * ~/.config/gemdesk/gemdesk.conf, a plain key=value file:
 *
 *   desk_colour=Meadow
 *   hover_menus=true
 *   atari_rez=auto        (auto | low | medium | high: Atari programs' screen)
 *   view=icons            (icons | text)
 *   sort=name             (name | date | size | type)
 *   terminal=foot
 *   cpx_folder=/usr/local/share/gemdesk/CPX   (shared Control Panel modules)
 *   accessory=Terminal|foot
 *   icon=home:24,40       (saved desktop icon positions)
 *
 * The GEM Desktop CPX module in the Control Panel edits it too
 * (src/control.c), and the desktop takes up its changes as they are made.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "server.h"

#ifndef GEMDESK_DATADIR
#define GEMDESK_DATADIR "/usr/local/share/gemdesk"
#endif

static const char *sort_names[] = {"name", "date", "size", "type"};

static bool have(const char *prog)
{
	const char *path = getenv("PATH");
	if (!path)
		path = "/usr/local/bin:/usr/bin:/bin";
	char *copy = strdup(path), *save = NULL;
	bool found = false;
	for (char *dir = strtok_r(copy, ":", &save); dir && !found;
			dir = strtok_r(NULL, ":", &save)) {
		char full[1024];
		snprintf(full, sizeof(full), "%s/%s", dir, prog);
		found = access(full, X_OK) == 0;
	}
	free(copy);
	return found;
}

static const char *first_of(const char *const *progs)
{
	for (int i = 0; progs[i]; i++)
		if (have(progs[i]))
			return progs[i];
	return NULL;
}

static void add_accessory(struct config *cfg, const char *name, const char *cmd)
{
	if (cfg->n_accessories >= MAX_ACCESSORIES || !cmd)
		return;
	struct accessory *a = &cfg->accessories[cfg->n_accessories++];
	snprintf(a->name, sizeof(a->name), "%s", name);
	snprintf(a->command, sizeof(a->command), "%s", cmd);
}

static const char *atari_rez_names[3] = {"low", "medium", "high"};

static void defaults(struct config *cfg)
{
	cfg->desk_colour = 0;
	cfg->hover_menus = true;
	cfg->atari_rez = -1;
	cfg->view = VIEW_ICONS;
	cfg->sort = SORT_NAME;
	snprintf(cfg->cpx_folder, sizeof(cfg->cpx_folder), "%s/CPX", GEMDESK_DATADIR);
	static const char *terms[] = {"foot", "lxterminal", "kgx", "gnome-terminal",
		"xfce4-terminal", "alacritty", "kitty", "x-terminal-emulator", NULL};
	static const char *browsers[] = {"chromium", "chromium-browser", "firefox",
		"x-www-browser", NULL};
	static const char *editors[] = {"mousepad", "gnome-text-editor", "gedit",
		"geany", NULL};
	static const char *calcs[] = {"galculator", "gnome-calculator", "qalculate-gtk",
		NULL};
	const char *term = first_of(terms);
	snprintf(cfg->terminal, sizeof(cfg->terminal), "%s", term ? term : "foot");
	add_accessory(cfg, "Terminal", cfg->terminal);
	add_accessory(cfg, "Web Browser", first_of(browsers));
	add_accessory(cfg, "Text Editor", first_of(editors));
	add_accessory(cfg, "Calculator", first_of(calcs));
}

static bool parse_bool(const char *v)
{
	return strcasecmp(v, "true") == 0 || strcmp(v, "1") == 0 ||
		strcasecmp(v, "yes") == 0;
}

void config_load(struct config *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg && xdg[0])
		snprintf(cfg->path, sizeof(cfg->path), "%s/gemdesk/gemdesk.conf", xdg);
	else
		snprintf(cfg->path, sizeof(cfg->path), "%s/.config/gemdesk/gemdesk.conf",
			home ? home : "");
	defaults(cfg);

	FILE *f = fopen(cfg->path, "r");
	if (!f)
		return;
	struct stat st;
	if (fstat(fileno(f), &st) == 0)
		cfg->mtime = st.st_mtim;
	bool custom_accessories = false;
	char line[1024];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] == '#' || line[0] == '\0')
			continue;
		char *eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq = '\0';
		const char *k = line, *v = eq + 1;
		if (strcmp(k, "desk_colour") == 0) {
			for (int i = 0; i < n_desk_colours; i++)
				if (strcasecmp(v, desk_colours[i].name) == 0)
					cfg->desk_colour = i;
		} else if (strcmp(k, "hover_menus") == 0) {
			cfg->hover_menus = parse_bool(v);
		} else if (strcmp(k, "atari_rez") == 0) {
			cfg->atari_rez = -1;
			for (int i = 0; i < 3; i++)
				if (strcasecmp(v, atari_rez_names[i]) == 0)
					cfg->atari_rez = i;
		} else if (strcmp(k, "view") == 0) {
			cfg->view = strcasecmp(v, "text") == 0 ? VIEW_TEXT : VIEW_ICONS;
		} else if (strcmp(k, "sort") == 0) {
			for (int i = 0; i < 4; i++)
				if (strcasecmp(v, sort_names[i]) == 0)
					cfg->sort = i;
		} else if (strcmp(k, "terminal") == 0) {
			snprintf(cfg->terminal, sizeof(cfg->terminal), "%s", v);
		} else if (strcmp(k, "cpx_folder") == 0) {
			snprintf(cfg->cpx_folder, sizeof(cfg->cpx_folder), "%s", v);
		} else if (strcmp(k, "accessory") == 0) {
			const char *bar = strchr(v, '|');
			if (!bar)
				continue;
			if (!custom_accessories) {
				cfg->n_accessories = 0;
				custom_accessories = true;
			}
			char name[64];
			snprintf(name, sizeof(name), "%.*s", (int)(bar - v), v);
			add_accessory(cfg, name, bar + 1);
		} else if (strcmp(k, "icon") == 0) {
			char id[128];
			int x, y;
			const char *colon = strrchr(v, ':');
			if (!colon || sscanf(colon + 1, "%d,%d", &x, &y) != 2)
				continue;
			snprintf(id, sizeof(id), "%.*s", (int)(colon - v), v);
			config_set_icon_pos(cfg, id, x, y);
		}
	}
	fclose(f);
}

static void mkdirs_for(const char *file)
{
	char dir[512];
	snprintf(dir, sizeof(dir), "%s", file);
	char *slash = strrchr(dir, '/');
	if (!slash)
		return;
	*slash = '\0';
	for (char *p = dir + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(dir, 0755);
			*p = '/';
		}
	}
	mkdir(dir, 0755);
}

void config_save(struct config *cfg)
{
	if (!cfg->path[0])
		return;
	mkdirs_for(cfg->path);
	char tmp[600];
	snprintf(tmp, sizeof(tmp), "%s.tmp", cfg->path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	fprintf(f, "# GEM Desktop settings. Edit while logged out, or from a terminal.\n");
	fprintf(f, "desk_colour=%s\n", desk_colours[cfg->desk_colour].name);
	fprintf(f, "hover_menus=%s\n", cfg->hover_menus ? "true" : "false");
	fprintf(f, "atari_rez=%s\n",
		cfg->atari_rez >= 0 && cfg->atari_rez < 3 ? atari_rez_names[cfg->atari_rez] : "auto");
	fprintf(f, "view=%s\n", cfg->view == VIEW_TEXT ? "text" : "icons");
	fprintf(f, "sort=%s\n", sort_names[cfg->sort]);
	fprintf(f, "terminal=%s\n", cfg->terminal);
	fprintf(f, "cpx_folder=%s\n", cfg->cpx_folder);
	for (int i = 0; i < cfg->n_accessories; i++)
		fprintf(f, "accessory=%s|%s\n", cfg->accessories[i].name,
			cfg->accessories[i].command);
	for (int i = 0; i < cfg->n_icons; i++)
		fprintf(f, "icon=%s:%d,%d\n", cfg->icons[i].id, cfg->icons[i].x,
			cfg->icons[i].y);
	fclose(f);
	rename(tmp, cfg->path);
	struct stat st;
	if (stat(cfg->path, &st) == 0)
		cfg->mtime = st.st_mtim;
}

bool config_icon_pos(const struct config *cfg, const char *id, int *x, int *y)
{
	for (int i = 0; i < cfg->n_icons; i++) {
		if (strcmp(cfg->icons[i].id, id) == 0) {
			*x = cfg->icons[i].x;
			*y = cfg->icons[i].y;
			return true;
		}
	}
	return false;
}

void config_set_icon_pos(struct config *cfg, const char *id, int x, int y)
{
	for (int i = 0; i < cfg->n_icons; i++) {
		if (strcmp(cfg->icons[i].id, id) == 0) {
			cfg->icons[i].x = x;
			cfg->icons[i].y = y;
			return;
		}
	}
	if (cfg->n_icons >= MAX_ICON_POS)
		return;
	struct icon_pos *p = &cfg->icons[cfg->n_icons++];
	snprintf(p->id, sizeof(p->id), "%s", id);
	p->x = x;
	p->y = y;
}
