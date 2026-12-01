/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * gemdisk: look inside Atari floppy images (.ST, .MSA, .DIM, .STX), copy their
 * files out, put files in, or make a blank disk.
 */
#define _GNU_SOURCE
#include "floppy.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static void usage(FILE *f)
{
	fputs(
"Usage: gemdisk COMMAND IMAGE [FOLDER]\n"
"\n"
"  list IMAGE            show the files on the disk\n"
"  extract IMAGE FOLDER  copy the disk's files into FOLDER\n"
"  store IMAGE FOLDER    replace the disk's files with FOLDER's\n"
"  new IMAGE             make a blank 720 KB disk (.st, .msa, .dim or .stx)\n"
"\n"
"Images can be .ST (raw), .MSA (Magic Shadow Archiver), .DIM (FastCopy)\n"
"or .STX (Pasti; copy-protected ones are read-only).\n", f);
}

static void list_tree(const char *dir, const char *prefix, int *files, long long *bytes)
{
	struct dirent **names;
	int n = scandir(dir, &names, NULL, alphasort);
	for (int i = 0; i < n; i++) {
		const char *nm = names[i]->d_name;
		if (nm[0] != '.') {
			char path[PATH_MAX];
			struct stat st;
			snprintf(path, sizeof(path), "%s/%s", dir, nm);
			if (stat(path, &st) == 0) {
				if (S_ISDIR(st.st_mode)) {
					printf("%s%s\\\n", prefix, nm);
					char sub[PATH_MAX];
					snprintf(sub, sizeof(sub), "%s%s\\", prefix, nm);
					list_tree(path, sub, files, bytes);
				} else {
					printf("%s%-12s %8lld\n", prefix, nm, (long long)st.st_size);
					(*files)++;
					*bytes += st.st_size;
				}
			}
		}
		free(names[i]);
	}
	if (n >= 0)
		free(names);
}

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

int main(int argc, char **argv)
{
	if (argc >= 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
		usage(stdout);
		return 0;
	}
	if (argc < 3) {
		usage(stderr);
		return 2;
	}
	const char *cmd = argv[1], *image = argv[2];
	char err[512] = "";
	struct floppy f;

	if (strcmp(cmd, "new") == 0) {
		const char *dot = strrchr(image, '.');
		enum floppy_format fmt = FLOPPY_ST;
		if (dot && strcasecmp(dot, ".msa") == 0)
			fmt = FLOPPY_MSA;
		else if (dot && strcasecmp(dot, ".dim") == 0)
			fmt = FLOPPY_DIM;
		else if (dot && strcasecmp(dot, ".stx") == 0)
			fmt = FLOPPY_STX;
		if (access(image, F_OK) == 0) {
			fprintf(stderr, "gemdisk: %s already exists\n", image);
			return 1;
		}
		if (!floppy_blank(&f, fmt) || !floppy_save(&f, image, err, sizeof(err))) {
			fprintf(stderr, "gemdisk: %s\n", err[0] ? err : "out of memory");
			return 1;
		}
		floppy_free(&f);
		return 0;
	}

	if (!floppy_load(image, &f, err, sizeof(err))) {
		fprintf(stderr, "gemdisk: %s\n", err);
		return 1;
	}
	int rc = 0;
	if (strcmp(cmd, "list") == 0) {
		char tmp[] = "/tmp/gemdisk.XXXXXX";
		if (!mkdtemp(tmp)) {
			perror("gemdisk");
			return 1;
		}
		if (floppy_extract(&f, tmp, err, sizeof(err)) < 0) {
			fprintf(stderr, "gemdisk: %s\n", err);
			rc = 1;
		} else {
			static const char *fmt_name[] = {"ST", "MSA", "DIM", "STX"};
			printf("%s: %s image, %d sides, %d tracks, %d sectors per track\n",
				image, fmt_name[f.format], f.sides, f.tracks, f.spt);
			int files = 0;
			long long bytes = 0;
			list_tree(tmp, "", &files, &bytes);
			printf("%d files, %lld bytes\n", files, bytes);
			if (f.read_only)
				puts("copy-protected: the files can be read but not changed");
		}
		remove_tree(tmp);
	} else if (strcmp(cmd, "extract") == 0 && argc >= 4) {
		mkdir(argv[3], 0755);
		int n = floppy_extract(&f, argv[3], err, sizeof(err));
		if (n < 0) {
			fprintf(stderr, "gemdisk: %s\n", err);
			rc = 1;
		} else {
			printf("%d files copied to %s\n", n, argv[3]);
		}
	} else if (strcmp(cmd, "store") == 0 && argc >= 4) {
		if (!floppy_store(&f, argv[3], false, err, sizeof(err)) ||
				!floppy_save(&f, image, err, sizeof(err))) {
			fprintf(stderr, "gemdisk: %s\n", err);
			rc = 1;
		}
	} else {
		usage(stderr);
		rc = 2;
	}
	floppy_free(&f);
	return rc;
}
