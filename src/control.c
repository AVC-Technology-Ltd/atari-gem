/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The Control Panel: Atari's XControl, for GEM Desktop. The panel itself
 * is an Atari program (atari/control, built into data/atari/CONTROL.PRG)
 * that gemrun runs like any other, and it loads CPX modules, Atari's
 * Control Panel eXtensions, real ones included.
 *
 * Its folder is ~/.config/gemdesk/panel, which gemrun gives it as C:
 *
 *   panel/CPX/            the modules it lists (ours are copied in, and
 *                         any others can be added); CPX modules save their
 *                         settings into their own files, so these are the
 *                         user's copies
 *   panel/GEMDESK.INF     a link to gemdesk.conf, for the GEM Desktop
 *                         module, which changes the desktop's settings
 *
 * The desktop looks at gemdesk.conf every second and takes up changes
 * made there, so the module's choices show at once.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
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

/* A CPX file's version, from its header; -1 if it is not one. */
static int cpx_version(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	uint8_t h[10];
	size_t n = fread(h, 1, sizeof(h), f);
	fclose(f);
	if (n != sizeof(h) || h[0] != 0 || h[1] != 100)
		return -1;
	return h[8] << 8 | h[9];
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

/* Copy in the modules that come with GEM Desktop: new ones, and newer
 * versions of ones already there. The same version is left alone, since
 * the user's copy holds its saved settings. */
static void install_modules(const char *data, const char *cpx_dir)
{
	char src_dir[PATH_MAX];
	snprintf(src_dir, sizeof(src_dir), "%s/cpx", data);
	DIR *d = opendir(src_dir);
	if (!d)
		return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!control_is_cpx(e->d_name))
			continue;
		char from[PATH_MAX * 2], to[PATH_MAX * 2];
		snprintf(from, sizeof(from), "%s/%s", src_dir, e->d_name);
		snprintf(to, sizeof(to), "%s/%s", cpx_dir, e->d_name);
		int have = cpx_version(to), ours = cpx_version(from);
		if (ours >= 0 && have < ours)
			copy_file(from, to);
	}
	closedir(d);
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
	if (!fs_parent(s->cfg.path, panel, sizeof(panel) - 8))
		return;
	strcat(panel, "/panel");
	snprintf(cpx_dir, sizeof(cpx_dir), "%s/CPX", panel);
	mkdir_p(cpx_dir);
	install_modules(data, cpx_dir);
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
	char gemrun[PATH_MAX];
	find_gemrun(gemrun, sizeof(gemrun));
	char *argv[10];
	int argc = 0;
	argv[argc++] = gemrun;
	argv[argc++] = "-w";
	argv[argc++] = "-C";
	argv[argc++] = panel;
	if (cpx) {
		argv[argc++] = "-d";
		argv[argc++] = d_map;
	}
	argv[argc++] = real;
	if (cpx)
		argv[argc++] = arg;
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
