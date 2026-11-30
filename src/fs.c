/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include "fs.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static const struct { const char *ext; enum fs_kind kind; } ext_kinds[] = {
	{"txt", KIND_TEXT}, {"md", KIND_TEXT}, {"c", KIND_TEXT},
	{"h", KIND_TEXT}, {"py", KIND_TEXT}, {"sh", KIND_TEXT},
	{"conf", KIND_TEXT}, {"ini", KIND_TEXT}, {"log", KIND_TEXT},
	{"json", KIND_TEXT}, {"xml", KIND_TEXT}, {"html", KIND_TEXT},
	{"csv", KIND_TEXT}, {"cfg", KIND_TEXT}, {"rst", KIND_TEXT},
	{"pdf", KIND_TEXT}, {"doc", KIND_TEXT}, {"docx", KIND_TEXT},
	{"odt", KIND_TEXT},
	/* Atari ST programs, run by gemrun */
	{"prg", KIND_APP}, {"tos", KIND_APP}, {"ttp", KIND_APP},
	{"app", KIND_APP}, {"gtp", KIND_APP},
	/* Control Panel modules, opened in the Control Panel */
	{"cpx", KIND_APP},
	{"st", KIND_FLOPPY}, {"msa", KIND_FLOPPY}, {"dim", KIND_FLOPPY},
	{"stx", KIND_FLOPPY},
	{"png", KIND_IMAGE}, {"jpg", KIND_IMAGE}, {"jpeg", KIND_IMAGE},
	{"gif", KIND_IMAGE}, {"bmp", KIND_IMAGE}, {"svg", KIND_IMAGE},
	{"webp", KIND_IMAGE}, {"tif", KIND_IMAGE}, {"tiff", KIND_IMAGE},
	{"mp3", KIND_AUDIO}, {"wav", KIND_AUDIO}, {"ogg", KIND_AUDIO},
	{"flac", KIND_AUDIO}, {"m4a", KIND_AUDIO}, {"opus", KIND_AUDIO},
	{"mp4", KIND_VIDEO}, {"mkv", KIND_VIDEO}, {"webm", KIND_VIDEO},
	{"avi", KIND_VIDEO}, {"mov", KIND_VIDEO},
	{"zip", KIND_ARCHIVE}, {"tar", KIND_ARCHIVE}, {"gz", KIND_ARCHIVE},
	{"xz", KIND_ARCHIVE}, {"bz2", KIND_ARCHIVE}, {"7z", KIND_ARCHIVE},
	{"deb", KIND_ARCHIVE}, {"zst", KIND_ARCHIVE}, {"img", KIND_ARCHIVE},
	{"iso", KIND_ARCHIVE},
	{"desktop", KIND_APP}, {"appimage", KIND_APP},
};

enum fs_kind fs_kind_for_name(const char *name, bool is_dir, bool executable)
{
	if (is_dir)
		return KIND_FOLDER;
	const char *dot = strrchr(name, '.');
	if (dot && dot != name) {
		for (size_t i = 0; i < sizeof(ext_kinds) / sizeof(ext_kinds[0]); i++) {
			if (strcasecmp(dot + 1, ext_kinds[i].ext) == 0)
				return ext_kinds[i].kind;
		}
	}
	if (executable)
		return KIND_APP;
	return KIND_FILE;
}

static ssize_t read_head(const char *path, unsigned char *buf, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return -1;
	struct stat st;
	ssize_t n = -1;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
		n = read(fd, buf, len);
	close(fd);
	return n;
}

bool fs_is_native_program(const char *path)
{
	unsigned char b[4];
	ssize_t n = read_head(path, b, sizeof(b));
	if (n >= 2 && b[0] == '#' && b[1] == '!')
		return true;
	return n == 4 && b[0] == 0x7f && b[1] == 'E' && b[2] == 'L' && b[3] == 'F';
}

bool fs_looks_like_text(const char *path)
{
	unsigned char b[4096];
	ssize_t n = read_head(path, b, sizeof(b));
	if (n < 0)
		return false;
	return memchr(b, 0, n) == NULL;
}

const char *fs_kind_name(enum fs_kind kind)
{
	switch (kind) {
	case KIND_FOLDER: return "Folder";
	case KIND_TEXT: return "Document";
	case KIND_IMAGE: return "Picture";
	case KIND_AUDIO: return "Sound";
	case KIND_VIDEO: return "Video";
	case KIND_ARCHIVE: return "Archive";
	case KIND_APP: return "Program";
	case KIND_DRIVE: return "Drive";
	case KIND_HOME: return "Home folder";
	case KIND_REMOVABLE: return "Removable drive";
	case KIND_TRASH: case KIND_TRASH_FULL: return "Trash";
	case KIND_PROGRAMS: return "Programs";
	case KIND_FLOPPY: return "Floppy disk";
	case KIND_FILE: default: return "File";
	}
}

static struct fs_entry *list_push(struct fs_list *list)
{
	if (list->n == list->cap) {
		int cap = list->cap ? list->cap * 2 : 64;
		struct fs_entry *items = realloc(list->items, cap * sizeof(*items));
		if (!items)
			return NULL;
		list->items = items;
		list->cap = cap;
	}
	struct fs_entry *e = &list->items[list->n++];
	memset(e, 0, sizeof(*e));
	return e;
}

static char *path_join(const char *dir, const char *name)
{
	char *out = NULL;
	if (strcmp(dir, "/") == 0) {
		if (asprintf(&out, "/%s", name) < 0)
			return NULL;
	} else if (asprintf(&out, "%s/%s", dir, name) < 0) {
		return NULL;
	}
	return out;
}

int fs_list_dir(const char *path, struct fs_list *out, bool show_hidden)
{
	memset(out, 0, sizeof(*out));
	DIR *d = opendir(path);
	if (!d)
		return -errno;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
			continue;
		if (!show_hidden && de->d_name[0] == '.')
			continue;
		char *full = path_join(path, de->d_name);
		if (!full)
			continue;
		struct stat st;
		if (stat(full, &st) != 0 && lstat(full, &st) != 0) {
			free(full);
			continue;
		}
		struct fs_entry *e = list_push(out);
		if (!e) {
			free(full);
			break;
		}
		e->name = strdup(de->d_name);
		e->path = full;
		e->is_dir = S_ISDIR(st.st_mode);
		e->size = e->is_dir ? 0 : st.st_size;
		e->mtime = st.st_mtime;
		e->kind = fs_kind_for_name(e->name, e->is_dir, false);
		/* A file with no known extension is a program only if it has the
		 * execute bit and starts like one; the header is read only then. */
		if (e->kind == KIND_FILE && (st.st_mode & 0111) &&
				fs_is_native_program(full))
			e->kind = KIND_APP;
		out->total_size += e->size;
	}
	closedir(d);
	return 0;
}

static enum sort_key g_sort;

static int cmp_name(const struct fs_entry *a, const struct fs_entry *b)
{
	return strcasecmp(a->name, b->name);
}

static int cmp_entries(const void *pa, const void *pb)
{
	const struct fs_entry *a = pa, *b = pb;
	/* folders first, like GEM's directory windows */
	if (a->is_dir != b->is_dir)
		return a->is_dir ? -1 : 1;
	int r = 0;
	switch (g_sort) {
	case SORT_DATE:
		r = (a->mtime < b->mtime) - (a->mtime > b->mtime); /* newest first */
		break;
	case SORT_SIZE:
		r = (a->size < b->size) - (a->size > b->size);     /* largest first */
		break;
	case SORT_TYPE: {
		const char *ea = strrchr(a->name, '.'), *eb = strrchr(b->name, '.');
		r = strcasecmp(ea ? ea : "", eb ? eb : "");
		break;
	}
	case SORT_NAME:
	default:
		break;
	}
	return r ? r : cmp_name(a, b);
}

void fs_list_sort(struct fs_list *list, enum sort_key key)
{
	g_sort = key;
	if (list->n > 1)
		qsort(list->items, list->n, sizeof(list->items[0]), cmp_entries);
}

void fs_list_free(struct fs_list *list)
{
	for (int i = 0; i < list->n; i++) {
		free(list->items[i].name);
		free(list->items[i].path);
		free(list->items[i].exec);
	}
	free(list->items);
	memset(list, 0, sizeof(*list));
}

void fs_human_size(uint64_t bytes, char *buf, size_t len)
{
	static const char *units[] = {"bytes", "KB", "MB", "GB", "TB"};
	if (bytes < 1024) {
		snprintf(buf, len, "%llu %s", (unsigned long long)bytes,
			bytes == 1 ? "byte" : "bytes");
		return;
	}
	double v = bytes;
	int u = 0;
	while (v >= 1024 && u < 4) {
		v /= 1024;
		u++;
	}
	snprintf(buf, len, v < 10 ? "%.1f %s" : "%.0f %s", v, units[u]);
}

bool fs_unique_name(const char *dir, const char *base, char *out, size_t len)
{
	for (int i = 1; i < 1000; i++) {
		char name[512];
		if (i == 1)
			snprintf(name, sizeof(name), "%s", base);
		else
			snprintf(name, sizeof(name), "%s %d", base, i);
		char *full = path_join(dir, name);
		if (!full)
			return false;
		struct stat st;
		bool exists = lstat(full, &st) == 0;
		free(full);
		if (!exists) {
			snprintf(out, len, "%s", name);
			return true;
		}
	}
	return false;
}

int fs_make_folder(const char *dir, char *made, size_t len)
{
	char name[512];
	if (!fs_unique_name(dir, "New Folder", name, sizeof(name)))
		return -EEXIST;
	char *full = path_join(dir, name);
	if (!full)
		return -ENOMEM;
	int r = mkdir(full, 0755) == 0 ? 0 : -errno;
	free(full);
	if (r == 0 && made)
		snprintf(made, len, "%s", name);
	return r;
}

const char *fs_basename(const char *path)
{
	size_t n = strlen(path);
	while (n > 1 && path[n - 1] == '/')
		n--;
	const char *p = path + n;
	while (p > path && p[-1] != '/')
		p--;
	return *p ? p : path;
}

bool fs_parent(const char *path, char *out, size_t len)
{
	if (strcmp(path, "/") == 0 || path[0] == '\0')
		return false;
	snprintf(out, len, "%s", path);
	size_t n = strlen(out);
	while (n > 1 && out[n - 1] == '/')
		out[--n] = '\0';
	char *slash = strrchr(out, '/');
	if (!slash)
		return false;
	if (slash == out)
		out[1] = '\0';
	else
		*slash = '\0';
	return true;
}

bool fs_is_inside(const char *path, const char *dir)
{
	size_t n = strlen(dir);
	if (strcmp(dir, "/") == 0)
		return true;
	return strncmp(path, dir, n) == 0 && (path[n] == '/' || path[n] == '\0');
}

int fs_move_into(const char *src, const char *dest_dir)
{
	const char *base = fs_basename(src);
	char name[512];
	char *target = path_join(dest_dir, base);
	if (!target)
		return -ENOMEM;
	struct stat st;
	if (lstat(target, &st) == 0) {
		free(target);
		if (!fs_unique_name(dest_dir, base, name, sizeof(name)))
			return -EEXIST;
		target = path_join(dest_dir, name);
		if (!target)
			return -ENOMEM;
	}
	int r = rename(src, target) == 0 ? 0 : errno;
	free(target);
	return r == 0 ? 0 : (r == EXDEV ? EXDEV : -r);
}

void fs_trash_dir(const char *home, char *out, size_t len)
{
	const char *xdg = getenv("XDG_DATA_HOME");
	if (xdg && xdg[0])
		snprintf(out, len, "%s/Trash", xdg);
	else
		snprintf(out, len, "%s/.local/share/Trash", home);
}

static void mkdir_p(const char *path)
{
	char tmp[1024];
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(tmp, 0700);
			*p = '/';
		}
	}
	mkdir(tmp, 0700);
}

static void uri_escape(const char *in, char *out, size_t len)
{
	size_t o = 0;
	for (const unsigned char *p = (const unsigned char *)in; *p && o + 4 < len; p++) {
		if (isalnum(*p) || strchr("/-_.~", *p))
			out[o++] = *p;
		else
			o += snprintf(out + o, len - o, "%%%02X", *p);
	}
	out[o] = '\0';
}

int fs_trash(const char *path, const char *home)
{
	char trash[1024], files[1100], info[1100];
	fs_trash_dir(home, trash, sizeof(trash));
	snprintf(files, sizeof(files), "%s/files", trash);
	snprintf(info, sizeof(info), "%s/info", trash);
	mkdir_p(files);
	mkdir_p(info);

	char name[512];
	if (!fs_unique_name(files, fs_basename(path), name, sizeof(name)))
		return -EEXIST;
	char info_path[1700], target[1700];
	snprintf(info_path, sizeof(info_path), "%s/%s.trashinfo", info, name);
	snprintf(target, sizeof(target), "%s/%s", files, name);

	char abs[4096];
	if (!realpath(path, abs))
		snprintf(abs, sizeof(abs), "%s", path);
	char esc[8192];
	uri_escape(abs, esc, sizeof(esc));

	FILE *f = fopen(info_path, "w");
	if (!f)
		return -errno;
	char date[32];
	time_t now = time(NULL);
	strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", localtime(&now));
	fprintf(f, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", esc, date);
	fclose(f);

	if (rename(path, target) != 0) {
		int e = errno;
		unlink(info_path);
		return e == EXDEV ? EXDEV : -e;
	}
	return 0;
}

static int rm_cb(const char *p, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st; (void)flag; (void)ftw;
	remove(p);
	return 0;
}

static void empty_dir(const char *dir)
{
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
			continue;
		char *full = path_join(dir, de->d_name);
		if (full) {
			nftw(full, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
			free(full);
		}
	}
	closedir(d);
}

int fs_empty_trash(const char *home)
{
	char trash[1024], sub[1100];
	fs_trash_dir(home, trash, sizeof(trash));
	snprintf(sub, sizeof(sub), "%s/files", trash);
	empty_dir(sub);
	snprintf(sub, sizeof(sub), "%s/info", trash);
	empty_dir(sub);
	return 0;
}

bool fs_trash_has_items(const char *home)
{
	char trash[1024], files[1100];
	fs_trash_dir(home, trash, sizeof(trash));
	snprintf(files, sizeof(files), "%s/files", trash);
	DIR *d = opendir(files);
	if (!d)
		return false;
	bool any = false;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..")) {
			any = true;
			break;
		}
	}
	closedir(d);
	return any;
}

char *fs_desktop_exec_clean(const char *exec)
{
	size_t n = strlen(exec);
	char *out = malloc(n + 1);
	if (!out)
		return NULL;
	size_t o = 0;
	for (size_t i = 0; i < n; i++) {
		if (exec[i] == '%' && i + 1 < n) {
			if (exec[i + 1] == '%')
				out[o++] = '%';
			i++;  /* drop field codes such as %f %U %i %c %k */
			continue;
		}
		out[o++] = exec[i];
	}
	while (o > 0 && isspace((unsigned char)out[o - 1]))
		o--;
	out[o] = '\0';
	return out;
}

bool fs_parse_desktop_file(const char *path, struct fs_entry *app)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return false;
	char line[2048];
	bool in_entry = false, is_app = false, hidden = false;
	char name[256] = "", exec[1024] = "";
	bool terminal = false;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] == '[') {
			in_entry = strcmp(line, "[Desktop Entry]") == 0;
			continue;
		}
		if (!in_entry)
			continue;
		char *eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq = '\0';
		const char *key = line, *val = eq + 1;
		if (strcmp(key, "Name") == 0)
			snprintf(name, sizeof(name), "%s", val);
		else if (strcmp(key, "Exec") == 0)
			snprintf(exec, sizeof(exec), "%s", val);
		else if (strcmp(key, "Type") == 0)
			is_app = strcmp(val, "Application") == 0;
		else if (strcmp(key, "NoDisplay") == 0 || strcmp(key, "Hidden") == 0)
			hidden |= strcasecmp(val, "true") == 0;
		else if (strcmp(key, "Terminal") == 0)
			terminal = strcasecmp(val, "true") == 0;
	}
	fclose(f);
	if (!is_app || hidden || !name[0] || !exec[0])
		return false;
	memset(app, 0, sizeof(*app));
	app->name = strdup(name);
	app->path = strdup(path);
	app->exec = fs_desktop_exec_clean(exec);
	app->terminal = terminal;
	app->kind = KIND_APP;
	return app->name && app->path && app->exec;
}

static void load_apps_from(struct fs_list *out, const char *dir)
{
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d))) {
		size_t n = strlen(de->d_name);
		if (n < 9 || strcmp(de->d_name + n - 8, ".desktop") != 0)
			continue;
		char *full = path_join(dir, de->d_name);
		if (!full)
			continue;
		struct fs_entry app;
		if (fs_parse_desktop_file(full, &app)) {
			bool dup = false;
			for (int i = 0; i < out->n; i++) {
				if (strcmp(out->items[i].name, app.name) == 0) {
					dup = true;
					break;
				}
			}
			struct fs_entry *e = dup ? NULL : list_push(out);
			if (e) {
				*e = app;
			} else {
				free(app.name);
				free(app.path);
				free(app.exec);
			}
		}
		free(full);
	}
	closedir(d);
}

int fs_load_apps(struct fs_list *out, const char *home)
{
	memset(out, 0, sizeof(*out));
	char local[1024];
	snprintf(local, sizeof(local), "%s/.local/share/applications", home);
	load_apps_from(out, local);   /* user entries win */
	const char *dirs = getenv("XDG_DATA_DIRS");
	if (!dirs || !dirs[0])
		dirs = "/usr/local/share:/usr/share";
	char *copy = strdup(dirs);
	if (copy) {
		char *save = NULL;
		for (char *tok = strtok_r(copy, ":", &save); tok;
				tok = strtok_r(NULL, ":", &save)) {
			char apps[1024];
			snprintf(apps, sizeof(apps), "%s/applications", tok);
			load_apps_from(out, apps);
		}
		free(copy);
	}
	fs_list_sort(out, SORT_NAME);
	return out->n;
}

static void unescape_mount(const char *in, char *out, size_t len)
{
	size_t o = 0;
	for (size_t i = 0; in[i] && o + 1 < len; i++) {
		if (in[i] == '\\' && isdigit((unsigned char)in[i + 1]) &&
				isdigit((unsigned char)in[i + 2]) &&
				isdigit((unsigned char)in[i + 3])) {
			out[o++] = (char)((in[i + 1] - '0') * 64 +
				(in[i + 2] - '0') * 8 + (in[i + 3] - '0'));
			i += 3;
		} else {
			out[o++] = in[i];
		}
	}
	out[o] = '\0';
}

int fs_list_mounts(const char *mounts_file, struct fs_mount *out, int max)
{
	FILE *f = fopen(mounts_file ? mounts_file : "/proc/self/mounts", "r");
	if (!f)
		return 0;
	char line[2048];
	int n = 0;
	while (n < max && fgets(line, sizeof(line), f)) {
		char dev[512], mnt[1024];
		if (sscanf(line, "%511s %1023s", dev, mnt) != 2)
			continue;
		char path[1024];
		unescape_mount(mnt, path, sizeof(path));
		if (!(strncmp(path, "/media/", 7) == 0 ||
				strncmp(path, "/run/media/", 11) == 0 ||
				strncmp(path, "/mnt/", 5) == 0))
			continue;
		/* skip /media/<user> itself, keep what is mounted below it */
		bool dup = false;
		for (int i = 0; i < n; i++)
			dup |= strcmp(out[i].path, path) == 0;
		if (dup)
			continue;
		snprintf(out[n].path, sizeof(out[n].path), "%s", path);
		snprintf(out[n].label, sizeof(out[n].label), "%s", fs_basename(path));
		n++;
	}
	fclose(f);
	return n;
}
