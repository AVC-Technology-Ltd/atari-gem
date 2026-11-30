/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * File system helpers for GEM Desktop. Nothing here touches Wayland, so it
 * can be unit tested on its own.
 */
#ifndef GEM_FS_H
#define GEM_FS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

enum fs_kind {
	KIND_FOLDER,
	KIND_FILE,
	KIND_TEXT,
	KIND_IMAGE,
	KIND_AUDIO,
	KIND_VIDEO,
	KIND_ARCHIVE,
	KIND_APP,
	KIND_DRIVE,
	KIND_HOME,
	KIND_REMOVABLE,
	KIND_TRASH,
	KIND_TRASH_FULL,
	KIND_PROGRAMS,
	KIND_FLOPPY,        /* an Atari floppy image: .st, .msa, .dim, .stx */
};

enum sort_key { SORT_NAME, SORT_DATE, SORT_SIZE, SORT_TYPE };

struct fs_entry {
	char *name;
	char *path;
	enum fs_kind kind;
	bool is_dir;
	off_t size;
	time_t mtime;
	/* applications only */
	char *exec;
	bool terminal;
};

struct fs_list {
	struct fs_entry *items;
	int n, cap;
	uint64_t total_size;
};

struct fs_mount {
	char path[1024];
	char label[64];
};

enum fs_kind fs_kind_for_name(const char *name, bool is_dir, bool executable);
const char *fs_kind_name(enum fs_kind kind);
/* True if the file starts like a Linux program: an ELF header or a "#!" line.
 * The execute bit alone isn't enough, because on Windows drives under WSL
 * (and some other mounts) every file has it. */
bool fs_is_native_program(const char *path);
/* True if the start of the file has no NUL bytes, so it reads as text. */
bool fs_looks_like_text(const char *path);

int fs_list_dir(const char *path, struct fs_list *out, bool show_hidden);
void fs_list_sort(struct fs_list *list, enum sort_key key);
void fs_list_free(struct fs_list *list);

void fs_human_size(uint64_t bytes, char *buf, size_t len);
bool fs_unique_name(const char *dir, const char *base, char *out, size_t len);
int fs_make_folder(const char *dir, char *made, size_t len);
const char *fs_basename(const char *path);
bool fs_parent(const char *path, char *out, size_t len);
bool fs_is_inside(const char *path, const char *dir);

/* Moves src into dest_dir. Returns 0, or EXDEV when a copy is needed. */
int fs_move_into(const char *src, const char *dest_dir);

/* Freedesktop trash in the home directory. */
int fs_trash(const char *path, const char *home);
int fs_empty_trash(const char *home);
bool fs_trash_has_items(const char *home);
void fs_trash_dir(const char *home, char *out, size_t len);

/* Applications from .desktop files. */
int fs_load_apps(struct fs_list *out, const char *home);
char *fs_desktop_exec_clean(const char *exec);
bool fs_parse_desktop_file(const char *path, struct fs_entry *app);

/* Removable media mounted under /media, /run/media or /mnt. */
int fs_list_mounts(const char *mounts_file, struct fs_mount *out, int max);

#endif
