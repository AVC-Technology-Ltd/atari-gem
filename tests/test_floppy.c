/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Floppy images: make a disk, put files and a folder on it, save it as
 * .ST, .MSA, .DIM and .STX, load each back and check the files come out intact.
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

static void put16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, unsigned v) { put16(p, v & 0xFFFF); put16(p + 2, v >> 16); }

/* Write a disk as a Pasti .STX the way imaging tools do: every track with
 * sector descriptors, a track image in front of the sectors, and sectors
 * stored in reverse order, so only the descriptors say where each one is.
 * flag_sector (if >= 0) is marked as read with a CRC error. */
static void write_stx(const char *path, const struct floppy *f, int flag_sector)
{
	FILE *fp = fopen(path, "wb");
	unsigned char h[16] = {'R', 'S', 'Y', 0, 3, 0, 0xCC, 0};
	h[10] = (unsigned char)(f->tracks * f->sides);
	h[11] = 2;
	fwrite(h, 1, 16, fp);
	enum { IMG = 100 };
	for (int t = 0; t < f->tracks; t++) {
		for (int side = 0; side < f->sides; side++) {
			int n = f->spt;
			unsigned rec = 16 + 16 * (unsigned)n + 4 + IMG + 512 * (unsigned)n;
			unsigned char th[16] = {0};
			put32(th, rec);
			put16(th + 8, (unsigned)n);
			put16(th + 10, 0x01 | 0x40 | 0x80);   /* sectors, image, sync */
			put16(th + 12, 6256);
			th[14] = (unsigned char)(t | side << 7);
			fwrite(th, 1, 16, fp);
			for (int i = 0; i < n; i++) {
				unsigned char sd[16] = {0};
				put32(sd, 4 + IMG + 512 * (unsigned)(n - 1 - i));
				sd[8] = (unsigned char)t;
				sd[9] = (unsigned char)side;
				sd[10] = (unsigned char)(i + 1);
				sd[11] = 2;
				int idx = (t * f->sides + side) * n + i;
				sd[14] = idx == flag_sector ? 0x08 : 0;
				fwrite(sd, 1, 16, fp);
			}
			unsigned char img[4 + IMG];
			memset(img, 0x4E, sizeof(img));
			put16(img, 0);
			put16(img + 2, IMG);
			fwrite(img, 1, sizeof(img), fp);
			for (int i = n - 1; i >= 0; i--)
				fwrite(f->data + ((size_t)(t * f->sides + side) * (size_t)n + (size_t)i) * 512,
					1, 512, fp);
		}
	}
	fclose(fp);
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

	static const char *exts[] = {"st", "msa", "dim", "stx"};
	for (int k = 0; k < 4; k++) {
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

	/* .STX as made from real disks: sector descriptors and track images */
	for (int prot = 0; prot < 2; prot++) {
		char image[PATH_MAX], out[PATH_MAX], err[256] = "";
		snprintf(image, sizeof(image), "%s/pasti%d.stx", root, prot);
		snprintf(out, sizeof(out), "%s/out-pasti%d", root, prot);
		struct floppy f;
		CHECK(floppy_blank(&f, FLOPPY_ST));
		CHECK(floppy_store(&f, src, false, err, sizeof(err)));
		/* protected: a CRC error on the last sector, as protection checks */
		write_stx(image, &f, prot ? (int)(f.size / 512) - 1 : -1);
		floppy_free(&f);

		struct floppy g;
		CHECK(floppy_load(image, &g, err, sizeof(err)));
		if (err[0])
			fprintf(stderr, "%s: %s\n", image, err);
		CHECK(g.format == FLOPPY_STX);
		CHECK(g.sides == 2 && g.tracks == 80 && g.spt == 9);
		CHECK(g.read_only == (prot != 0));
		mkdir(out, 0755);
		CHECK(floppy_extract(&g, out, err, sizeof(err)) == 4);
		static unsigned char buf[200000];
		snprintf(path, sizeof(path), "%s/GAME.PRG", out);
		CHECK(read_all(path, buf, sizeof(buf)) == sizeof(big));
		CHECK(memcmp(buf, big, sizeof(big)) == 0);

		snprintf(path, sizeof(path), "%s/DATA/SCORES.DAT", out);
		write_file(path, "1234", 4);
		CHECK(floppy_store(&g, out, false, err, sizeof(err)));
		CHECK(floppy_save(&g, image, err, sizeof(err)) == (prot == 0));
		floppy_free(&g);
		if (prot)
			continue;
		/* the file keeps its layout: only sector data changed */
		struct stat st;
		CHECK(stat(image, &st) == 0 &&
			st.st_size == 16 + 160 * (16 + 9 * 16 + 104 + 9 * 512));
		CHECK(floppy_load(image, &g, err, sizeof(err)));
		char again[PATH_MAX];
		snprintf(again, sizeof(again), "%s/again-pasti", root);
		mkdir(again, 0755);
		CHECK(floppy_extract(&g, again, err, sizeof(err)) == 4);
		snprintf(path, sizeof(path), "%s/DATA/SCORES.DAT", again);
		CHECK(read_all(path, buf, sizeof(buf)) == 4 && memcmp(buf, "1234", 4) == 0);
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
