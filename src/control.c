/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The Control Panel: Atari's XControl, for GEM Desktop. The panel itself
 * is an Atari program (atari/control, built into data/atari/CONTROL.PRG)
 * that gemrun runs like any other, and it loads CPX modules, Atari's
 * Control Panel eXtensions, real ones included.
 *
 * It lists the modules in three folders, the first copy of a module
 * winning unless a later one is a newer version:
 *
 *   C:  ~/.config/gemdesk/panel: CPX\ holds the user's own modules (ones
 *       dropped on the panel's window are copied here), and the copies the
 *       panel makes of shared ones when they save their settings, since a
 *       CPX saves into its own file; GEMDESK.INF is a link to gemdesk.conf,
 *       for the GEM Desktop module
 *   E:  the shared folder (cpx_folder in gemdesk.conf, by default
 *       /usr/local/share/gemdesk/CPX, which /CPX on the System drive leads
 *       to), where GEM Desktop installs its modules for everyone
 *   F:  the modules in the source tree, when running from a build folder
 *
 * The desktop looks at gemdesk.conf every second and takes up changes
 * made there, so the module's choices show at once.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <unistd.h>

#include <wlr/util/log.h>

#include "runlock.h"
#include "server.h"

#ifndef GEMDESK_DATADIR
#define GEMDESK_DATADIR "/usr/local/share/gemdesk"
#endif
#ifndef GEMDESK_SRCDATA
#define GEMDESK_SRCDATA "data"
#endif

bool control_is_cpx(const char *path)
{
	const char *dot = strrchr(path, '.');
	return dot && !strchr(dot, '/') && strcasecmp(dot, ".cpx") == 0;
}

static bool is_dir(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Where CONTROL.PRG and the bundled modules are: next to an installed
 * gemdesk (bin/../share/gemdesk/atari), in the source tree when running
 * from the build folder, or where meson installs them. */
static bool find_data(char *out, size_t size)
{
	char self[PATH_MAX];
	ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (n > 0) {
		self[n] = 0;
		char *slash = strrchr(self, '/');
		if (slash) {
			*slash = 0;
			snprintf(out, size, "%s/../share/gemdesk/atari", self);
			if (is_dir(out))
				return true;
		}
	}
	snprintf(out, size, "%s/atari", GEMDESK_SRCDATA);
	if (is_dir(out))
		return true;
	snprintf(out, size, "%s/atari", GEMDESK_DATADIR);
	return is_dir(out);
}

static void mkdir_p(const char *dir)
{
	char p[PATH_MAX];
	snprintf(p, sizeof(p), "%s", dir);
	for (char *s = p + 1; *s; s++) {
		if (*s == '/') {
			*s = 0;
			mkdir(p, 0755);
			*s = '/';
		}
	}
	mkdir(p, 0755);
}

static bool copy_file(const char *from, const char *to)
{
	FILE *in = fopen(from, "rb");
	if (!in)
		return false;
	char tmp[PATH_MAX + 8];
	snprintf(tmp, sizeof(tmp), "%s.new", to);
	FILE *out = fopen(tmp, "wb");
	if (!out) {
		fclose(in);
		return false;
	}
	char buf[8192];
	size_t n;
	bool ok = true;
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
		ok = ok && fwrite(buf, 1, n, out) == n;
	fclose(in);
	ok = fclose(out) == 0 && ok;
	if (ok)
		ok = rename(tmp, to) == 0;
	if (!ok)
		unlink(tmp);
	return ok;
}

static bool panel_dir(struct server *s, char *out, size_t size)
{
	if (!fs_parent(s->cfg.path, out, size - 16))
		return false;
	strcat(out, "/panel");
	return true;
}

/* Is this window the Control Panel's? Its program is gemrun running
 * CONTROL.PRG. */
bool control_is_panel(struct gwin *win)
{
	if (win->type != GWIN_CLIENT || !win->xdg || !win->xdg->base->resource)
		return false;
	pid_t pid;
	wl_client_get_credentials(wl_resource_get_client(win->xdg->base->resource),
		&pid, NULL, NULL);
	char path[64], cmd[4096];
	snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)pid);
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	size_t n = fread(cmd, 1, sizeof(cmd) - 1, f);
	fclose(f);
	cmd[n] = 0;
	for (size_t i = 0; i < n; i += strlen(cmd + i) + 1) {
		size_t len = strlen(cmd + i);
		if (len >= 12 && strcmp(cmd + i + len - 12, "/CONTROL.PRG") == 0)
			return true;
	}
	return false;
}

/* Files dropped on the panel: the CPX modules among them are copied into
 * the user's own CPX folder, and the panel lists them within a second. */
void control_install(struct server *s, char **paths, int n)
{
	char panel[PATH_MAX];
	if (!panel_dir(s, panel, sizeof(panel)))
		return;
	int done = 0, other = 0;
	for (int i = 0; i < n; i++) {
		if (!control_is_cpx(paths[i])) {
			other++;
			continue;
		}
		/* 8.3 and upper case, as the panel sees it */
		char name[16];
		snprintf(name, sizeof(name), "%s", fs_basename(paths[i]));
		for (char *c = name; *c; c++)
			*c = (char)toupper((unsigned char)*c);
		char to[PATH_MAX + 32];
		snprintf(to, sizeof(to), "%s/CPX/%s", panel, name);
		if (strcmp(paths[i], to) == 0)
			continue;
		if (copy_file(paths[i], to)) {
			done++;
		} else {
			char text[PATH_MAX + 64];
			snprintf(text, sizeof(text), "Could not add %s\n%s",
				fs_basename(paths[i]), strerror(errno));
			alert_show(s, '!', "Control Panel", text, "OK", ALERT_NONE);
			return;
		}
	}
	if (!done && other)
		alert_show(s, 'i', "Control Panel",
			"Only CPX modules can be added to the Control Panel.", "OK",
			ALERT_NONE);
}

/* panel/GEMDESK.INF -> ../gemdesk.conf */
static void link_settings(struct server *s, const char *panel)
{
	if (access(s->cfg.path, F_OK) != 0)
		config_save(&s->cfg);
	char link[PATH_MAX + 16], target[PATH_MAX], now[PATH_MAX];
	snprintf(link, sizeof(link), "%s/GEMDESK.INF", panel);
	snprintf(target, sizeof(target), "../%s", fs_basename(s->cfg.path));
	ssize_t n = readlink(link, now, sizeof(now) - 1);
	if (n > 0) {
		now[n] = 0;
		if (strcmp(now, target) == 0)
			return;
	}
	unlink(link);
	if (symlink(target, link) != 0)
		wlr_log(WLR_ERROR, "control panel: cannot link %s: %s", link, strerror(errno));
}

void control_panel_open(struct server *s, const char *cpx)
{
	char data[PATH_MAX];
	if (!find_data(data, sizeof(data))) {
		alert_show(s, '!', "Control Panel",
			"The Control Panel is not installed.", "OK", ALERT_NONE);
		return;
	}
	char program[PATH_MAX + 16], real[PATH_MAX];
	snprintf(program, sizeof(program), "%s/CONTROL.PRG", data);
	if (!realpath(program, real)) {
		alert_show(s, '!', "Control Panel",
			"The Control Panel is not installed.", "OK", ALERT_NONE);
		return;
	}
	if (runlock_held(real)) {
		alert_show(s, 'i', "Control Panel", cpx ?
			"The Control Panel is already open.\nClose it first to open this module." :
			"The Control Panel is already open.", "OK", ALERT_NONE);
		return;
	}

	char panel[PATH_MAX], cpx_dir[PATH_MAX + 8];
	if (!panel_dir(s, panel, sizeof(panel)))
		return;
	snprintf(cpx_dir, sizeof(cpx_dir), "%s/CPX", panel);
	mkdir_p(cpx_dir);
	link_settings(s, panel);

	/* A module opened from a folder: its folder is D:, and the panel
	 * shows just that module. */
	char d_map[PATH_MAX + 4] = "", arg[300] = "";
	if (cpx) {
		char dir[PATH_MAX];
		if (!fs_parent(cpx, dir, sizeof(dir)))
			return;
		snprintf(d_map, sizeof(d_map), "D=%s", dir);
		snprintf(arg, sizeof(arg), "D:\\%s", fs_basename(cpx));
	}
	/* The shared folders, if they are there. */
	char e_map[sizeof(s->cfg.cpx_folder) + 4] = "", f_map[PATH_MAX + 8] = "";
	char bundled[PATH_MAX + 8], folders[40] = "C:\\CPX\\";
	if (s->cfg.cpx_folder[0] && is_dir(s->cfg.cpx_folder)) {
		snprintf(e_map, sizeof(e_map), "E=%s", s->cfg.cpx_folder);
		strcat(folders, " E:\\");
	}
	snprintf(bundled, sizeof(bundled), "%s/../CPX", data);
	if (is_dir(bundled)) {
		snprintf(f_map, sizeof(f_map), "F=%s", bundled);
		strcat(folders, " F:\\");
	}
	char gemrun[PATH_MAX];
	find_gemrun(gemrun, sizeof(gemrun));
	char *argv[16];
	int argc = 0;
	argv[argc++] = gemrun;
	argv[argc++] = "-w";
	argv[argc++] = "-C";
	argv[argc++] = panel;
	if (cpx) {
		argv[argc++] = "-d";
		argv[argc++] = d_map;
	}
	if (e_map[0]) {
		argv[argc++] = "-d";
		argv[argc++] = e_map;
	}
	if (f_map[0]) {
		argv[argc++] = "-d";
		argv[argc++] = f_map;
	}
	argv[argc++] = real;
	argv[argc++] = cpx ? arg : folders;
	argv[argc] = NULL;
	spawn_argv(argv);
}

/* Take up changes to gemdesk.conf made outside the desktop, such as by
 * the GEM Desktop module. */
void control_poll(struct server *s)
{
	struct stat st;
	if (!s->cfg.path[0] || stat(s->cfg.path, &st) != 0 || st.st_size == 0)
		return;
	if (st.st_mtim.tv_sec == s->cfg.mtime.tv_sec &&
			st.st_mtim.tv_nsec == s->cfg.mtime.tv_nsec)
		return;
	/* Let a write that is still going on finish first. */
	if (s->cfg_seen.tv_sec != st.st_mtim.tv_sec ||
			s->cfg_seen.tv_nsec != st.st_mtim.tv_nsec) {
		s->cfg_seen = st.st_mtim;
		return;
	}
	struct config old = s->cfg;
	config_load(&s->cfg);
	if (old.desk_colour != s->cfg.desk_colour) {
		desktop_redraw(s);
		menubar_redraw(s);
	}
	if (old.desk_colour != s->cfg.desk_colour || old.view != s->cfg.view ||
			old.sort != s->cfg.sort)
		folders_refresh_all(s);
}
