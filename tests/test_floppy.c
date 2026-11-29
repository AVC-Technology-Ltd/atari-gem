/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Floppy images: make a disk, put files and a folder on it, save it as
 * .ST, .MSA and .DIM, load each back and check the files come out intact.
 */
#define _GNU_SOURCE
#include "floppy.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", \
	__FILE__, __LINE__, #c); failures++; } } while (0)

static void write_file(const char *path, const void *data, size_t n)
{
	FILE *f = fopen(path, "wb");
	fwrite(data, 1, n, f);
	fclose(f);
}

static size_t read_all(const char *path, unsigned char *buf, size_t cap)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return (size_t)-1;
	size_t n = fread(buf, 1, cap, f);
	fclose(f);
	return n;
}

int main(void)
{
	char root[] = "/tmp/test_floppy.XXXXXX";
	if (!mkdtemp(root))
		return 1;
	char src[PATH_MAX], path[PATH_MAX];
	snprintf(src, sizeof(src), "%s/src", root);
	mkdir(src, 0755);

	/* a text file, a long file of patterns (spans many clusters, and has
	 * runs for MSA to pack), a folder with a file, a name too long for 8.3 */
	write_file((snprintf(path, sizeof(path), "%s/README.TXT", src), path),
		"Hello from an Atari disk\r\n", 26);
	static unsigned char big[100000];
	for (size_t i = 0; i < sizeof(big); i++)
		big[i] = (unsigned char)(i < 30000 ? 0 : i < 31000 ? 0xE5 : (i * 7) & 0xFF);
	write_file((snprintf(path, sizeof(path), "%s/GAME.PRG", src), path), big, sizeof(big));
	snprintf(path, sizeof(path), "%s/DATA", src);
	mkdir(path, 0755);
	write_file((snprintf(path, sizeof(path), "%s/DATA/SCORES.DAT", src), path), "42", 2);
	write_file((snprintf(path, sizeof(path), "%s/long name here.text", src), path), "x", 1);

	static const char *exts[] = {"st", "msa", "dim"};
	for (int k = 0; k < 3; k++) {
		char image[PATH_MAX], out[PATH_MAX], err[256] = "";
		snprintf(image, sizeof(image), "%s/disk.%s", root, exts[k]);
		snprintf(out, sizeof(out), "%s/out-%s", root, exts[k]);
		struct floppy f;
		CHECK(floppy_is_image_name(image));
		CHECK(floppy_blank(&f, (enum floppy_format)k));
		CHECK(floppy_store(&f, src, false, err, sizeof(err)));
		CHECK(floppy_save(&f, image, err, sizeof(err)));
		floppy_free(&f);

		struct floppy g;
		CHECK(floppy_load(image, &g, err, sizeof(err)));
		if (err[0])
			fprintf(stderr, "%s: %s\n", image, err);
		CHECK(g.format == (enum floppy_format)k);
		CHECK(g.sides == 2 && g.tracks == 80 && g.spt == 9);
		mkdir(out, 0755);
		CHECK(floppy_extract(&g, out, err, sizeof(err)) == 4);

		static unsigned char buf[200000];
		snprintf(path, sizeof(path), "%s/GAME.PRG", out);
		CHECK(read_all(path, buf, sizeof(buf)) == sizeof(big));
		CHECK(memcmp(buf, big, sizeof(big)) == 0);
		snprintf(path, sizeof(path), "%s/README.TXT", out);
		CHECK(read_all(path, buf, sizeof(buf)) == 26);
		snprintf(path, sizeof(path), "%s/DATA/SCORES.DAT", out);
		CHECK(read_all(path, buf, sizeof(buf)) == 2 && memcmp(buf, "42", 2) == 0);
		snprintf(path, sizeof(path), "%s/LONGNAME.TEX", out);
		CHECK(access(path, F_OK) == 0);

		/* change a file and write the disk again */
		uint64_t before = floppy_dir_signature(out);
		snprintf(path, sizeof(path), "%s/DATA/SCORES.DAT", out);
		write_file(path, "99999", 5);
		CHECK(floppy_dir_signature(out) != before);
		CHECK(floppy_store(&g, out, false, err, sizeof(err)));
		CHECK(floppy_save(&g, image, err, sizeof(err)));
		floppy_free(&g);
		CHECK(floppy_load(image, &g, err, sizeof(err)));
		char again[PATH_MAX];
		snprintf(again, sizeof(again), "%s/again-%s", root, exts[k]);
		mkdir(again, 0755);
		CHECK(floppy_extract(&g, again, err, sizeof(err)) == 4);
		snprintf(path, sizeof(path), "%s/DATA/SCORES.DAT", again);
		CHECK(read_all(path, buf, sizeof(buf)) == 5 && memcmp(buf, "99999", 5) == 0);
		floppy_free(&g);
	}

	/* a disk that is too full is refused and left alone */
	{
		char full[PATH_MAX], err[256] = "";
		snprintf(full, sizeof(full), "%s/full", root);
		mkdir(full, 0755);
		static unsigned char huge[800000];
		write_file((snprintf(path, sizeof(path), "%s/HUGE.BIN", full), path), huge, sizeof(huge));
		struct floppy f;
		CHECK(floppy_blank(&f, FLOPPY_ST));
		CHECK(!floppy_store(&f, full, false, err, sizeof(err)));
		CHECK(strstr(err, "do not fit") != NULL);
		floppy_free(&f);
	}

	/* renaming the host files to their disk names */
	{
		char dir[PATH_MAX], err[256] = "";
		snprintf(dir, sizeof(dir), "%s/ren", root);
		mkdir(dir, 0755);
		write_file((snprintf(path, sizeof(path), "%s/My Letter.text", dir), path), "a", 1);
		snprintf(path, sizeof(path), "%s/new folder", dir);
		mkdir(path, 0755);
		struct floppy f;
		CHECK(floppy_blank(&f, FLOPPY_ST));
		CHECK(floppy_store(&f, dir, true, err, sizeof(err)));
		snprintf(path, sizeof(path), "%s/MYLETTER.TEX", dir);
		CHECK(access(path, F_OK) == 0);
		snprintf(path, sizeof(path), "%s/NEWFOLDE", dir);
		CHECK(access(path, F_OK) == 0);
		floppy_free(&f);
	}

	/* not an image */
	{
		char err[256] = "";
		struct floppy f;
		snprintf(path, sizeof(path), "%s/src/README.TXT", root);
		CHECK(!floppy_load(path, &f, err, sizeof(err)));
	}

	char cmd[PATH_MAX + 16];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	if (system(cmd) != 0)
		failures++;
	if (failures)
		fprintf(stderr, "%d checks failed\n", failures);
	else
		puts("all floppy checks passed");
	return failures != 0;
}
