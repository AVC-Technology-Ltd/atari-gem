/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Atari floppy images on the desk. Opening a .ST, .MSA or .DIM file copies
 * its files to a private folder and opens that like a disk. Every second
 * the folder is checked; once a change has settled it is written back into
 * the image, in the image's own format. Atari programs started from the
 * folder see it as drive A:.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "floppy.h"
#include "server.h"

#define MAX_DISKS 16

struct disk {
	char image[PATH_MAX];
	char dir[PATH_MAX];
	struct floppy f;
	uint64_t saved_sig;    /* folder as last written to the image */
	uint64_t seen_sig;     /* folder at the last check */
	bool read_only;
	bool warned;
	struct timespec mtime; /* of the image when we last read or wrote it */
};

static struct disk disks[MAX_DISKS];
static int ndisks;

static void remove_tree(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
			continue;
		char path[PATH_MAX];
		struct stat st;
		snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
		if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
			remove_tree(path);
		else
			unlink(path);
	}
	if (d)
		closedir(d);
	rmdir(dir);
}

static void note_mtime(struct disk *k)
{
	struct stat st;
	if (stat(k->image, &st) == 0)
		k->mtime = st.st_mtim;
}

static bool image_changed(struct disk *k)
{
	struct stat st;
	return stat(k->image, &st) == 0 && (st.st_mtim.tv_sec != k->mtime.tv_sec ||
		st.st_mtim.tv_nsec != k->mtime.tv_nsec);
}

/* Empty a folder, keeping the folder itself. */
static void empty_dir(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
			continue;
		char path[PATH_MAX];
		struct stat st;
		snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
		if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
			remove_tree(path);
		else
			unlink(path);
	}
	if (d)
		closedir(d);
}

static struct disk *disk_for_image(const char *image)
{
	for (int i = 0; i < ndisks; i++)
		if (strcmp(disks[i].image, image) == 0)
			return &disks[i];
	return NULL;
}

const char *disk_image_for_dir(const char *path)
{
	for (int i = 0; i < ndisks; i++)
		if (fs_is_inside(path, disks[i].dir) || strcmp(path, disks[i].dir) == 0)
			return disks[i].image;
	return NULL;
}

const char *disk_root_for_dir(const char *path)
{
	for (int i = 0; i < ndisks; i++)
		if (fs_is_inside(path, disks[i].dir) || strcmp(path, disks[i].dir) == 0)
			return disks[i].dir;
	return NULL;
}

bool disk_is_read_only(const char *dir)
{
	for (int i = 0; i < ndisks; i++)
		if (strcmp(dir, disks[i].dir) == 0)
			return disks[i].read_only;
	return false;
}

void disk_open(struct server *s, const char *path)
{
	char image[PATH_MAX], err[512];
	if (!realpath(path, image)) {
		alert_show(s, '!', "Floppy Disk", "That disk image cannot be found.",
			"OK", ALERT_NONE);
		return;
	}
	struct disk *k = disk_for_image(image);
	if (k) {
		folder_open(s, k->dir, NULL);
		return;
	}
	if (ndisks == MAX_DISKS) {
		alert_show(s, '!', "Floppy Disk", "Too many disk images are open.",
			"OK", ALERT_NONE);
		return;
	}
	k = &disks[ndisks];
	memset(k, 0, sizeof(*k));
	snprintf(k->image, sizeof(k->image), "%s", image);
	if (!floppy_load(image, &k->f, err, sizeof(err))) {
		char text[700];
		snprintf(text, sizeof(text), "%s cannot be opened.|%s",
			fs_basename(image), err);
		alert_show(s, '!', "Floppy Disk", text, "OK", ALERT_NONE);
		return;
	}
	/* <runtime>/gemdesk-disks/<n>/<IMAGE NAME>: the window title is the
	 * image's name */
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char base[PATH_MAX];
	snprintf(base, sizeof(base), "%s/gemdesk-disks", rt && *rt ? rt : "/tmp");
	mkdir(base, 0700);
	char slot[PATH_MAX];
	snprintf(slot, sizeof(slot), "%s/XXXXXX", base);
	if (!mkdtemp(slot) ||
			snprintf(k->dir, sizeof(k->dir), "%s/%s", slot, fs_basename(image)) >=
				(int)sizeof(k->dir) ||
			mkdir(k->dir, 0755) != 0 ||
			floppy_extract(&k->f, k->dir, err, sizeof(err)) < 0) {
		char text[700];
		snprintf(text, sizeof(text), "%s cannot be opened.|%s",
			fs_basename(image), err[0] ? err : "No room for its files.");
		alert_show(s, '!', "Floppy Disk", text, "OK", ALERT_NONE);
		remove_tree(slot);
		floppy_free(&k->f);
		return;
	}
	struct stat st;
	k->read_only = k->f.read_only || access(image, W_OK) != 0 ||
		(stat(image, &st) == 0 && !(st.st_mode & 0222));
	k->saved_sig = k->seen_sig = floppy_dir_signature(k->dir);
	note_mtime(k);
	ndisks++;
	folder_open(s, k->dir, NULL);
}

static void disk_write(struct server *s, struct disk *k, uint64_t sig)
{
	char err[512];
	if (k->read_only) {
		if (!k->warned) {
			char text[700];
			snprintf(text, sizeof(text), "%s is %s, so changes to its "
				"files will not be saved.", fs_basename(k->image),
				k->f.read_only ? "copy-protected" : "read-only");
			alert_show(s, '!', "Floppy Disk", text, "OK", ALERT_NONE);
			k->warned = true;
		}
		k->saved_sig = sig;
		return;
	}
	if (!floppy_store(&k->f, k->dir, true, err, sizeof(err)) ||
			!floppy_save(&k->f, k->image, err, sizeof(err))) {
		if (!k->warned) {
			char text[700];
			snprintf(text, sizeof(text), "Changes to %s could not be saved.|%s",
				fs_basename(k->image), err);
			alert_show(s, '!', "Floppy Disk", text, "OK", ALERT_NONE);
			k->warned = true;
		}
		k->saved_sig = sig;   /* do not nag every second; retry on next change */
		return;
	}
	k->warned = false;
	note_mtime(k);
	/* names may have been changed to fit 8.3: take the folder as it is now */
	k->saved_sig = k->seen_sig = floppy_dir_signature(k->dir);
	(void)sig;
}

/* The image was changed by someone else, such as an Atari program that
 * wrote sectors directly: read it again. If our folder has changes not yet
 * saved, they are put onto the new image (files win, its boot sector
 * stays); otherwise the folder is refreshed from it. */
static void disk_reload(struct server *s, struct disk *k)
{
	char err[512];
	struct floppy f = {0};
	note_mtime(k);
	if (!floppy_load(k->image, &f, err, sizeof(err)))
		return;      /* half written, perhaps: try again on the next change */
	floppy_free(&k->f);
	k->f = f;
	uint64_t sig = floppy_dir_signature(k->dir);
	if (sig != k->saved_sig) {
		disk_write(s, k, sig);
		return;
	}
	empty_dir(k->dir);
	floppy_extract(&k->f, k->dir, err, sizeof(err));
	k->saved_sig = k->seen_sig = floppy_dir_signature(k->dir);
}

void disk_sync(struct server *s, const char *root)
{
	for (int i = 0; i < ndisks; i++) {
		struct disk *k = &disks[i];
		if (strcmp(k->dir, root) != 0)
			continue;
		uint64_t sig = floppy_dir_signature(k->dir);
		if (sig != k->saved_sig)
			disk_write(s, k, sig);
	}
}

void disks_poll(struct server *s)
{
	for (int i = 0; i < ndisks; i++) {
		struct disk *k = &disks[i];
		if (image_changed(k)) {
			disk_reload(s, k);
			continue;
		}
		uint64_t sig = floppy_dir_signature(k->dir);
		/* write once the folder has stopped changing for a second */
		if (sig != k->saved_sig && sig == k->seen_sig)
			disk_write(s, k, sig);
		else
			k->seen_sig = sig;
	}
}

void disks_close_all(struct server *s)
{
	for (int i = 0; i < ndisks; i++) {
		struct disk *k = &disks[i];
		uint64_t sig = floppy_dir_signature(k->dir);
		if (sig != k->saved_sig && !k->read_only) {
			char err[512];
			if (floppy_store(&k->f, k->dir, true, err, sizeof(err)))
				floppy_save(&k->f, k->image, err, sizeof(err));
		}
		char slot[PATH_MAX];
		snprintf(slot, sizeof(slot), "%s", k->dir);
		char *cut = strrchr(slot, '/');
		if (cut)
			*cut = 0;
		remove_tree(slot);
		floppy_free(&k->f);
	}
	ndisks = 0;
	(void)s;
}
