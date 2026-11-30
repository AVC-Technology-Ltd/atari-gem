/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/* Unit tests for the file system helpers. Run with: meson test -C build */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fs.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define CHECK_STR(a, b) do { \
	if (strcmp((a), (b)) != 0) { \
		fprintf(stderr, "%s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); \
		failures++; \
	} \
} while (0)

static void touch(const char *dir, const char *name, size_t bytes)
{
	char p[1024];
	snprintf(p, sizeof(p), "%s/%s", dir, name);
	FILE *f = fopen(p, "w");
	for (size_t i = 0; f && i < bytes; i++)
		fputc('x', f);
	if (f)
		fclose(f);
}

static void test_kinds(void)
{
	CHECK(fs_kind_for_name("notes.TXT", false, false) == KIND_TEXT);
	CHECK(fs_kind_for_name("photo.jpeg", false, false) == KIND_IMAGE);
	CHECK(fs_kind_for_name("song.flac", false, false) == KIND_AUDIO);
	CHECK(fs_kind_for_name("backup.tar", false, false) == KIND_ARCHIVE);
	CHECK(fs_kind_for_name("thing", true, false) == KIND_FOLDER);
	CHECK(fs_kind_for_name("run-me", false, true) == KIND_APP);
	CHECK(fs_kind_for_name("script.sh", false, true) == KIND_TEXT);
	CHECK(fs_kind_for_name(".hidden", false, false) == KIND_FILE);
	CHECK(fs_kind_for_name("noext", false, false) == KIND_FILE);
}

static void write_file(const char *dir, const char *name, const void *data,
		size_t len, mode_t mode)
{
	char p[1024];
	snprintf(p, sizeof(p), "%s/%s", dir, name);
	FILE *f = fopen(p, "wb");
	if (f) {
		fwrite(data, 1, len, f);
		fclose(f);
	}
	chmod(p, mode);
}

static void test_programs(void)
{
	char dir[] = "/tmp/gemdesk-prog-XXXXXX";
	if (!mkdtemp(dir)) {
		failures++;
		return;
	}
	write_file(dir, "script", "#!/bin/sh\necho hi\n", 18, 0755);
	write_file(dir, "elf", "\x7f" "ELF\x02\x01", 6, 0755);
	/* a readme with the execute bit, as every file on /mnt/c has */
	write_file(dir, "beam.me", "  (o)  readme\n", 14, 0777);
	write_file(dir, "blob", "\x01\x00\x02", 3, 0777);
	char p[1024];
	snprintf(p, sizeof(p), "%s/script", dir);
	CHECK(fs_is_native_program(p));
	snprintf(p, sizeof(p), "%s/elf", dir);
	CHECK(fs_is_native_program(p));
	snprintf(p, sizeof(p), "%s/beam.me", dir);
	CHECK(!fs_is_native_program(p));
	CHECK(fs_looks_like_text(p));
	snprintf(p, sizeof(p), "%s/blob", dir);
	CHECK(!fs_is_native_program(p));
	CHECK(!fs_looks_like_text(p));
	CHECK(!fs_is_native_program(dir));

	struct fs_list list = {0};
	CHECK(fs_list_dir(dir, &list, false) == 0);
	for (int i = 0; i < list.n; i++) {
		const char *n = list.items[i].name;
		enum fs_kind k = list.items[i].kind;
		if (!strcmp(n, "script") || !strcmp(n, "elf"))
			CHECK(k == KIND_APP);
		else
			CHECK(k == KIND_FILE);
	}
	fs_list_free(&list);
	const char *names[] = {"script", "elf", "beam.me", "blob"};
	for (int i = 0; i < 4; i++) {
		snprintf(p, sizeof(p), "%s/%s", dir, names[i]);
		unlink(p);
	}
	rmdir(dir);
}

static void test_sizes(void)
{
	char b[32];
	fs_human_size(0, b, sizeof(b)); CHECK_STR(b, "0 bytes");
	fs_human_size(1, b, sizeof(b)); CHECK_STR(b, "1 byte");
	fs_human_size(1023, b, sizeof(b)); CHECK_STR(b, "1023 bytes");
	fs_human_size(1536, b, sizeof(b)); CHECK_STR(b, "1.5 KB");
	fs_human_size(5ULL * 1024 * 1024 * 1024, b, sizeof(b)); CHECK_STR(b, "5.0 GB");
	fs_human_size(300ULL * 1024 * 1024, b, sizeof(b)); CHECK_STR(b, "300 MB");
}

static void test_paths(void)
{
	char p[256];
	CHECK_STR(fs_basename("/home/pi/Documents"), "Documents");
	CHECK_STR(fs_basename("/home/pi/Documents/"), "Documents/");
	CHECK_STR(fs_basename("/"), "/");
	CHECK(fs_parent("/home/pi", p, sizeof(p))); CHECK_STR(p, "/home");
	CHECK(fs_parent("/home", p, sizeof(p))); CHECK_STR(p, "/");
	CHECK(!fs_parent("/", p, sizeof(p)));
	CHECK(fs_is_inside("/home/pi/a", "/home/pi"));
	CHECK(fs_is_inside("/home/pi", "/home/pi"));
	CHECK(!fs_is_inside("/home/pinky", "/home/pi"));
	CHECK(fs_is_inside("/etc", "/"));
}

static void test_exec_clean(void)
{
	char *e = fs_desktop_exec_clean("chromium %U");
	CHECK_STR(e, "chromium");
	free(e);
	e = fs_desktop_exec_clean("foo --name=%c --file %f --pct 100%%");
	CHECK_STR(e, "foo --name= --file  --pct 100%");
	free(e);
}

static void test_dir_ops(void)
{
	char tmpl[] = "/tmp/gemfs-XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL);
	if (!dir)
		return;
	touch(dir, "b.txt", 10);
	touch(dir, "a.png", 3000);
	touch(dir, ".hidden", 1);
	char made[256];
	CHECK(fs_make_folder(dir, made, sizeof(made)) == 0);
	CHECK_STR(made, "New Folder");
	CHECK(fs_make_folder(dir, made, sizeof(made)) == 0);
	CHECK_STR(made, "New Folder 2");

	struct fs_list l;
	CHECK(fs_list_dir(dir, &l, false) == 0);
	CHECK(l.n == 4);
	CHECK(l.total_size == 3010);
	fs_list_sort(&l, SORT_NAME);
	CHECK(l.items[0].is_dir && l.items[1].is_dir);  /* folders first */
	CHECK_STR(l.items[2].name, "a.png");
	CHECK_STR(l.items[3].name, "b.txt");
	fs_list_sort(&l, SORT_SIZE);
	CHECK_STR(l.items[2].name, "a.png");
	fs_list_free(&l);

	/* move, with a name clash */
	char src[512], dest[512];
	snprintf(dest, sizeof(dest), "%s/New Folder", dir);
	snprintf(src, sizeof(src), "%s/b.txt", dir);
	CHECK(fs_move_into(src, dest) == 0);
	touch(dir, "b.txt", 5);
	CHECK(fs_move_into(src, dest) == 0);
	CHECK(fs_list_dir(dest, &l, false) == 0);
	CHECK(l.n == 2);
	fs_list_free(&l);

	/* trash in a fake home */
	char home[512];
	snprintf(home, sizeof(home), "%s/home", dir);
	mkdir(home, 0700);
	unsetenv("XDG_DATA_HOME");
	CHECK(!fs_trash_has_items(home));
	snprintf(src, sizeof(src), "%s/a.png", dir);
	CHECK(fs_trash(src, home) == 0);
	CHECK(access(src, F_OK) != 0);
	CHECK(fs_trash_has_items(home));
	char info[700];
	snprintf(info, sizeof(info), "%s/.local/share/Trash/info/a.png.trashinfo", home);
	CHECK(access(info, F_OK) == 0);
	fs_empty_trash(home);
	CHECK(!fs_trash_has_items(home));

	/* .desktop parsing */
	snprintf(src, sizeof(src), "%s/app.desktop", dir);
	FILE *f = fopen(src, "w");
	fprintf(f, "[Desktop Entry]\nType=Application\nName=Sample\nExec=sample %%F\n"
		"Terminal=true\n[Desktop Action new]\nName=Other\nExec=other\n");
	fclose(f);
	struct fs_entry app;
	CHECK(fs_parse_desktop_file(src, &app));
	CHECK_STR(app.name, "Sample");
	CHECK_STR(app.exec, "sample");
	CHECK(app.terminal);
	free(app.name); free(app.path); free(app.exec);
	f = fopen(src, "w");
	fprintf(f, "[Desktop Entry]\nType=Application\nName=Hidden\nExec=x\nNoDisplay=true\n");
	fclose(f);
	CHECK(!fs_parse_desktop_file(src, &app));

	char cmd[600];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	CHECK(system(cmd) == 0);
}

static void test_mounts(void)
{
	char path[] = "/tmp/gemmounts-XXXXXX";
	int fd = mkstemp(path);
	CHECK(fd >= 0);
	FILE *f = fdopen(fd, "w");
	fprintf(f,
		"/dev/mmcblk0p2 / ext4 rw 0 0\n"
		"/dev/sda1 /media/pi/MY\\040STICK vfat rw 0 0\n"
		"/dev/sdb1 /mnt/backup ext4 rw 0 0\n"
		"tmpfs /run/user/1000 tmpfs rw 0 0\n");
	fclose(f);
	struct fs_mount m[8];
	int n = fs_list_mounts(path, m, 8);
	CHECK(n == 2);
	if (n == 2) {
		CHECK_STR(m[0].path, "/media/pi/MY STICK");
		CHECK_STR(m[0].label, "MY STICK");
		CHECK_STR(m[1].label, "backup");
	}
	unlink(path);
}

int main(void)
{
	test_kinds();
	test_programs();
	test_sizes();
	test_paths();
	test_exec_clean();
	test_dir_ops();
	test_mounts();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	printf("all fs tests passed\n");
	return 0;
}
