/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Atari ST floppy images (.ST, .MSA, .DIM, .STX) and their FAT12 file system.
 * See floppy.h.
 */
#define _GNU_SOURCE
#include "floppy.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define SECTOR 512
#define MAX_DEPTH 16

static void fail(char *err, size_t len, const char *fmt, ...)
{
	if (!err || !len)
		return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, len, fmt, ap);
	va_end(ap);
}

static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static unsigned le16(const uint8_t *p) { return (unsigned)p[1] << 8 | p[0]; }
static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
		(uint32_t)p[3] << 24;
}
static void put_be16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put_le16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

bool floppy_is_image_name(const char *name)
{
	const char *dot = strrchr(name, '.');
	return dot && (strcasecmp(dot, ".st") == 0 || strcasecmp(dot, ".msa") == 0 ||
		strcasecmp(dot, ".dim") == 0 || strcasecmp(dot, ".stx") == 0);
}

void floppy_free(struct floppy *f)
{
	free(f->data);
	free(f->raw);
	free(f->sector_at);
	f->data = NULL;
	f->raw = NULL;
	f->sector_at = NULL;
	f->size = f->raw_len = 0;
}

/* ---- FAT12 layout -------------------------------------------------------- */

static bool parse_bpb(struct floppy *f, char *err, size_t errlen)
{
	const uint8_t *b = f->data;
	if (f->size < SECTOR) {
		fail(err, errlen, "the image is too small to hold a disk");
		return false;
	}
	f->bps = (int)le16(b + 11);
	f->spc = b[13];
	f->reserved = (int)le16(b + 14);
	f->nfats = b[16];
	f->root_entries = (int)le16(b + 17);
	f->total = (int)le16(b + 19);
	f->spf = (int)le16(b + 22);
	int sectors = (int)(f->size / SECTOR);
	if (f->total == 0 || f->total > sectors)
		f->total = sectors;
	if (f->bps != SECTOR || f->spc < 1 || f->spc > 64 || f->reserved < 1 ||
			f->nfats < 1 || f->nfats > 2 || f->root_entries < 16 ||
			f->spf < 1 || f->spf > 64 ||
			f->reserved + f->nfats * f->spf + f->root_entries / 16 >= f->total) {
		fail(err, errlen, "the disk has no Atari (FAT12) file system on it");
		return false;
	}
	return true;
}

/* Sides, tracks and sectors per track, from the boot sector or the size. */
static void guess_geometry(struct floppy *f)
{
	int sectors = (int)(f->size / SECTOR);
	int spt = (int)le16(f->data + 24), sides = (int)le16(f->data + 26);
	if (spt >= 8 && spt <= 22 && (sides == 1 || sides == 2) &&
			sectors % (spt * sides) == 0) {
		f->spt = spt;
		f->sides = sides;
	} else {
		/* common sizes: 360/400/720/800/1440 KB */
		static const int try_spt[] = {9, 10, 11, 18, 20, 21};
		f->spt = 9;
		f->sides = sectors > 900 ? 2 : 1;
		for (size_t i = 0; i < sizeof(try_spt) / sizeof(try_spt[0]); i++) {
			for (int s = 2; s >= 1; s--) {
				int t = sectors / (try_spt[i] * s);
				if (sectors % (try_spt[i] * s) == 0 && t >= 78 && t <= 86) {
					f->spt = try_spt[i];
					f->sides = s;
					goto done;
				}
			}
		}
	}
done:
	f->tracks = sectors / (f->spt * f->sides);
}

static int root_start(const struct floppy *f) { return f->reserved + f->nfats * f->spf; }
static int root_sectors(const struct floppy *f) { return (f->root_entries * 32 + SECTOR - 1) / SECTOR; }
static int data_start(const struct floppy *f) { return root_start(f) + root_sectors(f); }
static int cluster_bytes(const struct floppy *f) { return f->spc * SECTOR; }

static int cluster_count(const struct floppy *f)
{
	int n = (f->total - data_start(f)) / f->spc;
	int fat_max = f->spf * SECTOR * 2 / 3 - 2;   /* entries the FAT can hold */
	if (n > fat_max)
		n = fat_max;
	return n > 4084 ? 4084 : n;
}

static uint8_t *cluster_ptr(const struct floppy *f, int c)
{
	size_t off = ((size_t)data_start(f) + (size_t)(c - 2) * (size_t)f->spc) * SECTOR;
	if (c < 2 || c >= cluster_count(f) + 2 || off + (size_t)cluster_bytes(f) > f->size)
		return NULL;
	return f->data + off;
}

static unsigned fat_get(const struct floppy *f, int n)
{
	const uint8_t *fat = f->data + (size_t)f->reserved * SECTOR;
	size_t o = (size_t)n * 3 / 2;
	if (o + 1 >= (size_t)f->spf * SECTOR)
		return 0xFFF;
	if (n & 1)
		return (fat[o] >> 4) | ((unsigned)fat[o + 1] << 4);
	return fat[o] | ((unsigned)(fat[o + 1] & 0x0F) << 8);
}

static void fat_set(struct floppy *f, int n, unsigned v)
{
	for (int copy = 0; copy < f->nfats; copy++) {
		uint8_t *fat = f->data + (size_t)(f->reserved + copy * f->spf) * SECTOR;
		size_t o = (size_t)n * 3 / 2;
		if (o + 1 >= (size_t)f->spf * SECTOR)
			return;
		if (n & 1) {
			fat[o] = (uint8_t)((fat[o] & 0x0F) | ((v & 0x0F) << 4));
			fat[o + 1] = (uint8_t)(v >> 4);
		} else {
			fat[o] = (uint8_t)v;
			fat[o + 1] = (uint8_t)((fat[o + 1] & 0xF0) | ((v >> 8) & 0x0F));
		}
	}
}

/* ---- loading and saving ------------------------------------------------- */

static bool read_file(const char *path, uint8_t **out, size_t *len, char *err, size_t errlen)
{
	FILE *fp = fopen(path, "rb");
	if (!fp) {
		fail(err, errlen, "cannot open %s: %s", path, strerror(errno));
		return false;
	}
	uint8_t *buf = NULL;
	size_t cap = 0, n = 0;
	for (;;) {
		if (n == cap) {
			cap = cap ? cap * 2 : 1 << 20;
			if (cap > 64u << 20) {
				fail(err, errlen, "%s is far too big for a floppy image", path);
				free(buf);
				fclose(fp);
				return false;
			}
			uint8_t *nb = realloc(buf, cap);
			if (!nb) {
				free(buf);
				fclose(fp);
				fail(err, errlen, "out of memory");
				return false;
			}
			buf = nb;
		}
		size_t got = fread(buf + n, 1, cap - n, fp);
		n += got;
		if (got == 0)
			break;
	}
	fclose(fp);
	*out = buf;
	*len = n;
	return true;
}

static bool load_msa(struct floppy *f, const uint8_t *in, size_t len, char *err, size_t errlen)
{
	int spt = (int)be16(in + 2), sides = (int)be16(in + 4) + 1;
	int start = (int)be16(in + 6), end = (int)be16(in + 8);
	if (spt < 1 || spt > 64 || sides < 1 || sides > 2 || start > end || end > 255) {
		fail(err, errlen, "the MSA header is damaged");
		return false;
	}
	size_t track = (size_t)spt * SECTOR;
	f->spt = spt;
	f->sides = sides;
	f->tracks = end + 1;
	f->size = track * (size_t)sides * (size_t)f->tracks;
	f->data = calloc(1, f->size);
	if (!f->data) {
		fail(err, errlen, "out of memory");
		return false;
	}
	size_t i = 10;
	for (int t = start; t <= end; t++) {
		for (int s = 0; s < sides; s++) {
			if (i + 2 > len) {
				fail(err, errlen, "the MSA image ends early (track %d)", t);
				return false;
			}
			size_t n = be16(in + i);
			i += 2;
			if (i + n > len) {
				fail(err, errlen, "the MSA image ends early (track %d)", t);
				return false;
			}
			uint8_t *out = f->data + ((size_t)t * (size_t)sides + (size_t)s) * track;
			if (n == track) {
				memcpy(out, in + i, track);
			} else {
				size_t o = 0, k = i;
				while (k < i + n && o < track) {
					uint8_t b = in[k++];
					if (b == 0xE5 && k + 3 <= i + n) {
						uint8_t v = in[k];
						size_t run = be16(in + k + 1);
						k += 3;
						if (run > track - o)
							run = track - o;
						memset(out + o, v, run);
						o += run;
					} else {
						out[o++] = b;
					}
				}
			}
			i += n;
		}
	}
	return true;
}

/* Pasti (.STX): a 16-byte file header ("RSY\0"), then one record per track.
 * A track record has a 16-byte header; plain tracks follow it with their
 * 512-byte sectors numbered 1 up, others with 16-byte sector descriptors,
 * a fuzzy-bit mask and the track's data, which the descriptors point into.
 * Timing, fuzzy bits and the raw track are only for copy protection, so we
 * take each sector's data and keep the rest of the file as it is. */
#define STX_TRACK_SECTORS 0x01   /* sector descriptors present */
#define STX_SECTOR_BAD    0x3C   /* lost data, CRC error, not found, deleted */
#define STX_SECTOR_FUZZY  0x80

struct stx_sector { int track, side, num; size_t at; bool bad; };

static bool load_stx(struct floppy *f, uint8_t *in, size_t len, char *err, size_t errlen)
{
	if (len < 16) {
		fail(err, errlen, "the STX header is damaged");
		return false;
	}
	int ntracks = in[10];
	size_t cap = 0, n = 0;
	struct stx_sector *secs = NULL;
	int max_track = -1, max_side = 0, spt0 = 0;
	size_t pos = 16;
	bool ok = true;
	for (int t = 0; ok && t < ntracks; t++) {
		if (pos + 16 > len) {
			fail(err, errlen, "the STX image ends early (track record %d)", t);
			ok = false;
			break;
		}
		const uint8_t *h = in + pos;
		uint32_t size = le32(h);
		uint32_t fuzzy = le32(h + 4);
		int count = (int)le16(h + 8), flags = (int)le16(h + 10);
		int track = h[14] & 0x7F, side = h[14] >> 7;
		if (size < 16 || size > len - pos) {
			fail(err, errlen, "the STX image is damaged (track record %d)", t);
			ok = false;
			break;
		}
		if (track > 85) {          /* past any real drive: ignore it */
			pos += size;
			continue;
		}
		if (track > max_track)
			max_track = track;
		if (side > max_side)
			max_side = side;
		for (int i = 0; i < count; i++) {
			struct stx_sector s = {track, side, 0, 0, false};
			int bytes;
			if (!(flags & STX_TRACK_SECTORS)) {
				s.num = i + 1;
				s.at = pos + 16 + (size_t)i * SECTOR;
				bytes = SECTOR;
			} else {
				size_t d = pos + 16 + (size_t)i * 16;
				size_t data = pos + 16 + (size_t)count * 16 + fuzzy;
				if (d + 16 > pos + size)
					break;
				const uint8_t *sd = in + d;
				s.num = sd[10];
				bytes = 128 << (sd[11] & 3);
				s.at = data + le32(sd);
				s.bad = (sd[14] & (STX_SECTOR_BAD | STX_SECTOR_FUZZY)) != 0;
				if (sd[14] & 0x10)    /* record not found: no data at all */
					continue;
			}
			if (bytes != SECTOR || s.num < 1 || s.num > 22 ||
					s.at > pos + size || pos + size - s.at < SECTOR)
				continue;
			if (track == 0 && side == 0 && s.num > spt0)
				spt0 = s.num;
			if (n == cap) {
				cap = cap ? cap * 2 : 2048;
				struct stx_sector *ns = realloc(secs, cap * sizeof(*secs));
				if (!ns) {
					fail(err, errlen, "out of memory");
					ok = false;
					break;
				}
				secs = ns;
			}
			secs[n++] = s;
		}
		pos += size;
	}
	if (ok && (max_track < 0 || spt0 == 0)) {
		fail(err, errlen, "the STX image has no readable sectors");
		ok = false;
	}
	if (!ok) {
		free(secs);
		return false;
	}

	/* the boot sector says how the disk is laid out; trust it when sane */
	const uint8_t *boot = NULL;
	for (size_t i = 0; i < n; i++)
		if (secs[i].track == 0 && secs[i].side == 0 && secs[i].num == 1) {
			boot = in + secs[i].at;
			break;
		}
	int spt = boot ? (int)le16(boot + 24) : 0, sides = boot ? (int)le16(boot + 26) : 0;
	f->spt = spt >= 8 && spt <= 22 ? spt : spt0;
	f->sides = sides == 1 || sides == 2 ? sides : max_side + 1;
	f->tracks = max_track + 1;
	size_t nsec = (size_t)f->tracks * (size_t)f->sides * (size_t)f->spt;
	f->size = nsec * SECTOR;
	f->data = calloc(1, f->size);
	f->sector_at = calloc(nsec, sizeof(*f->sector_at));
	bool *bad = calloc(nsec, sizeof(bool));
	if (!f->data || !f->sector_at || !bad) {
		free(secs);
		free(bad);
		fail(err, errlen, "out of memory");
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		const struct stx_sector *s = &secs[i];
		if (s->side >= f->sides || s->num > f->spt)
			continue;
		size_t idx = ((size_t)s->track * (size_t)f->sides + (size_t)s->side) *
			(size_t)f->spt + (size_t)s->num - 1;
		if (f->sector_at[idx]) {
			bad[idx] = true;    /* the same sector twice: protection */
			continue;
		}
		memcpy(f->data + idx * SECTOR, in + s->at, SECTOR);
		f->sector_at[idx] = (uint32_t)s->at;   /* < 64 MB, see read_file */
		bad[idx] = s->bad;
	}
	free(secs);
	/* only a disk whose every sector is plain can be written back; the rest
	 * still open, read-only */
	for (size_t i = 0; i < nsec; i++)
		if (!f->sector_at[i] || bad[i])
			f->read_only = true;
	free(bad);
	f->raw = in;
	f->raw_len = len;
	return true;
}

/* A fresh .STX of plain tracks: each record is its header then the sectors. */
static bool save_stx_plain(const struct floppy *f, FILE *fp)
{
	uint8_t hdr[16] = {'R', 'S', 'Y', 0};
	put_le16(hdr + 4, 3);            /* version */
	put_le16(hdr + 6, 1);            /* tool */
	hdr[10] = (uint8_t)(f->tracks * f->sides);
	hdr[11] = 2;                     /* revision */
	if (fwrite(hdr, 1, 16, fp) != 16)
		return false;
	size_t track = (size_t)f->spt * SECTOR;
	for (int t = 0; t < f->tracks; t++) {
		for (int s = 0; s < f->sides; s++) {
			uint8_t th[16] = {0};
			put_le32(th, (uint32_t)(16 + track));
			put_le16(th + 8, (unsigned)f->spt);
			put_le16(th + 12, 6250);     /* bytes on a DD track */
			th[14] = (uint8_t)(t | s << 7);
			const uint8_t *src = f->data + ((size_t)t * (size_t)f->sides + (size_t)s) * track;
			if (fwrite(th, 1, 16, fp) != 16 || fwrite(src, 1, track, fp) != track)
				return false;
		}
	}
	return true;
}

bool floppy_load(const char *path, struct floppy *f, char *err, size_t errlen)
{
	memset(f, 0, sizeof(*f));
	uint8_t *in;
	size_t len;
	if (!read_file(path, &in, &len, err, errlen))
		return false;
	bool ok = false;
	if (len >= 4 && memcmp(in, "RSY", 4) == 0) {
		f->format = FLOPPY_STX;
		ok = load_stx(f, in, len, err, errlen);
		if (ok)
			in = NULL;      /* kept as f->raw */
	} else if (len >= 10 && be16(in) == 0x0E0F) {
		f->format = FLOPPY_MSA;
		ok = load_msa(f, in, len, err, errlen);
	} else if (len > 32 + SECTOR && be16(in) == 0x4242) {
		f->format = FLOPPY_DIM;
		memcpy(f->dim_header, in, 32);
		f->size = (len - 32) / SECTOR * SECTOR;
		f->data = malloc(f->size);
		if (f->data) {
			memcpy(f->data, in + 32, f->size);
			ok = true;
		} else {
			fail(err, errlen, "out of memory");
		}
	} else if (len >= 160 * 1024 && len % SECTOR == 0) {
		f->format = FLOPPY_ST;
		f->data = in;
		f->size = len;
		in = NULL;
		ok = true;
	} else {
		fail(err, errlen, "%s is not an Atari floppy image", path);
	}
	free(in);
	if (ok) {
		if (f->format != FLOPPY_MSA && f->format != FLOPPY_STX)
			guess_geometry(f);
		ok = parse_bpb(f, err, errlen);
	}
	if (!ok)
		floppy_free(f);
	return ok;
}

/* MSA's run-length coding: E5 byte count(16) for runs and for E5 itself. */
static size_t msa_pack(const uint8_t *in, size_t n, uint8_t *out)
{
	size_t o = 0;
	for (size_t i = 0; i < n;) {
		size_t run = 1;
		while (i + run < n && in[i + run] == in[i] && run < 0xFFFF)
			run++;
		if (run >= 4 || in[i] == 0xE5) {
			out[o++] = 0xE5;
			out[o++] = in[i];
			put_be16(out + o, (unsigned)run);
			o += 2;
			i += run;
		} else {
			out[o++] = in[i++];
		}
		if (o >= n)
			return n;   /* no gain: store the track as it is */
	}
	return o;
}

bool floppy_save(const struct floppy *f, const char *path, char *err, size_t errlen)
{
	if (f->read_only) {
		fail(err, errlen, "this disk is copy-protected, so it can only be read");
		return false;
	}
	char tmp[PATH_MAX];
	if (snprintf(tmp, sizeof(tmp), "%s.saving", path) >= (int)sizeof(tmp)) {
		fail(err, errlen, "the path is too long");
		return false;
	}
	FILE *fp = fopen(tmp, "wb");
	if (!fp) {
		fail(err, errlen, "cannot write %s: %s", tmp, strerror(errno));
		return false;
	}
	bool ok = true;
	switch (f->format) {
	case FLOPPY_ST:
		ok = fwrite(f->data, 1, f->size, fp) == f->size;
		break;
	case FLOPPY_DIM:
		ok = fwrite(f->dim_header, 1, 32, fp) == 32 &&
			fwrite(f->data, 1, f->size, fp) == f->size;
		break;
	case FLOPPY_MSA: {
		uint8_t hdr[10];
		put_be16(hdr, 0x0E0F);
		put_be16(hdr + 2, (unsigned)f->spt);
		put_be16(hdr + 4, (unsigned)f->sides - 1);
		put_be16(hdr + 6, 0);
		put_be16(hdr + 8, (unsigned)f->tracks - 1);
		ok = fwrite(hdr, 1, 10, fp) == 10;
		size_t track = (size_t)f->spt * SECTOR;
		uint8_t *buf = malloc(track + 8);
		if (!buf)
			ok = false;
		for (int t = 0; ok && t < f->tracks * f->sides; t++) {
			const uint8_t *src = f->data + (size_t)t * track;
			size_t n = msa_pack(src, track, buf);
			uint8_t len[2];
			put_be16(len, (unsigned)n);
			ok = fwrite(len, 1, 2, fp) == 2 &&
				fwrite(n == track ? src : buf, 1, n, fp) == n;
		}
		free(buf);
		break;
	}
	case FLOPPY_STX:
		if (!f->raw) {
			ok = save_stx_plain(f, fp);
			break;
		}
		/* the file as it came, with each sector's new data in its place */
		for (size_t i = 0; i < f->size / SECTOR; i++)
			if (f->sector_at[i])
				memcpy(f->raw + f->sector_at[i], f->data + i * SECTOR, SECTOR);
		ok = fwrite(f->raw, 1, f->raw_len, fp) == f->raw_len;
		break;
	}
	if (fclose(fp) != 0)
		ok = false;
	if (!ok || rename(tmp, path) != 0) {
		fail(err, errlen, "cannot write %s: %s", path, strerror(errno));
		unlink(tmp);
		return false;
	}
	return true;
}

bool floppy_blank(struct floppy *f, enum floppy_format format)
{
	memset(f, 0, sizeof(*f));
	f->format = format;
	f->sides = 2;
	f->tracks = 80;
	f->spt = 9;
	f->size = (size_t)f->sides * (size_t)f->tracks * (size_t)f->spt * SECTOR;
	f->data = calloc(1, f->size);
	if (!f->data)
		return false;
	uint8_t *b = f->data;
	b[0] = 0x60;            /* BRA, as Atari formatters write */
	b[1] = 0x38;
	memcpy(b + 2, "GEMDSK", 6);
	uint32_t serial = (uint32_t)time(NULL);
	b[8] = (uint8_t)serial; b[9] = (uint8_t)(serial >> 8); b[10] = (uint8_t)(serial >> 16);
	put_le16(b + 11, SECTOR);
	b[13] = 2;              /* sectors per cluster */
	put_le16(b + 14, 1);    /* reserved */
	b[16] = 2;              /* FATs */
	put_le16(b + 17, 112);  /* root entries */
	put_le16(b + 19, 1440);
	b[21] = 0xF9;
	put_le16(b + 22, 5);    /* sectors per FAT */
	put_le16(b + 24, 9);
	put_le16(b + 26, 2);
	if (format == FLOPPY_DIM) {
		put_be16(f->dim_header, 0x4242);
		f->dim_header[6] = 1;      /* sides - 1 */
		f->dim_header[8] = 9;      /* sectors per track */
		f->dim_header[12] = 79;    /* last track */
	}
	char err[8];
	parse_bpb(f, err, sizeof(err));
	fat_set(f, 0, 0xFF9);
	fat_set(f, 1, 0xFFF);
	return true;
}

/* ---- reading the file system -------------------------------------------- */

static void entry_name(const uint8_t *e, char *out)
{
	int n = 0;
	for (int i = 0; i < 8 && e[i] != ' '; i++)
		out[n++] = (char)(i == 0 && e[0] == 0x05 ? 0xE5 : e[i]);
	if (e[8] != ' ') {
		out[n++] = '.';
		for (int i = 8; i < 11 && e[i] != ' '; i++)
			out[n++] = (char)e[i];
	}
	out[n] = 0;
	for (int i = 0; i < n; i++) {
		unsigned char c = (unsigned char)out[i];
		if (c == '/' || c < 32 || c >= 127)
			out[i] = '_';   /* keep host names plain */
	}
}

static void set_times(const char *path, const uint8_t *e)
{
	unsigned t = le16(e + 22), d = le16(e + 24);
	if (!d)
		return;
	struct tm tm = {
		.tm_year = (int)(d >> 9) + 80,
		.tm_mon = (int)((d >> 5) & 15) - 1,
		.tm_mday = (int)(d & 31),
		.tm_hour = (int)(t >> 11),
		.tm_min = (int)((t >> 5) & 63),
		.tm_sec = (int)(t & 31) * 2,
		.tm_isdst = -1,
	};
	time_t when = mktime(&tm);
	if (when == (time_t)-1)
		return;
	struct timeval tv[2] = {{when, 0}, {when, 0}};
	utimes(path, tv);
}

static int extract_dir(const struct floppy *f, const uint8_t *entries, int count,
		int self_cluster, const char *dir, int depth, char *err, size_t errlen);

static int extract_entry(const struct floppy *f, const uint8_t *e, const char *dir,
		int depth, char *err, size_t errlen)
{
	char name[16], path[PATH_MAX];
	entry_name(e, name);
	if (!name[0] || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
		return 0;
	if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path))
		return 0;
	int first = (int)le16(e + 26);
	int limit = cluster_count(f) + 2;
	if (e[11] & 0x10) {
		if (depth >= MAX_DEPTH)
			return 0;
		if (mkdir(path, 0755) != 0 && errno != EEXIST) {
			fail(err, errlen, "cannot make %s: %s", path, strerror(errno));
			return -1;
		}
		/* gather the folder's clusters into one run of entries */
		int nclus = 0;
		for (int c = first; c >= 2 && c < limit && nclus < limit; c = (int)fat_get(f, c))
			nclus++;
		uint8_t *buf = calloc((size_t)nclus + 1, (size_t)cluster_bytes(f));
		if (!buf)
			return -1;
		int k = 0;
		for (int c = first; c >= 2 && c < limit && k < nclus; c = (int)fat_get(f, c)) {
			uint8_t *p = cluster_ptr(f, c);
			if (!p)
				break;
			memcpy(buf + (size_t)k++ * (size_t)cluster_bytes(f), p, (size_t)cluster_bytes(f));
		}
		int r = extract_dir(f, buf, k * cluster_bytes(f) / 32, first, path,
			depth + 1, err, errlen);
		free(buf);
		set_times(path, e);
		return r;
	}
	FILE *fp = fopen(path, "wb");
	if (!fp) {
		fail(err, errlen, "cannot write %s: %s", path, strerror(errno));
		return -1;
	}
	uint32_t left = le32(e + 28);
	int steps = 0;
	for (int c = first; left && c >= 2 && c < limit && steps < limit; c = (int)fat_get(f, c), steps++) {
		uint8_t *p = cluster_ptr(f, c);
		if (!p)
			break;
		uint32_t n = left < (uint32_t)cluster_bytes(f) ? left : (uint32_t)cluster_bytes(f);
		if (fwrite(p, 1, n, fp) != n)
			break;
		left -= n;
	}
	fclose(fp);
	set_times(path, e);
	if (e[11] & 0x01)
		chmod(path, 0444);
	return 1;
}

static int extract_dir(const struct floppy *f, const uint8_t *entries, int count,
		int self_cluster, const char *dir, int depth, char *err, size_t errlen)
{
	(void)self_cluster;
	int files = 0;
	for (int i = 0; i < count; i++) {
		const uint8_t *e = entries + 32 * i;
		if (e[0] == 0)
			break;
		if (e[0] == 0xE5 || (e[11] & 0x08) || e[11] == 0x0F)
			continue;   /* deleted, volume label, long name */
		int r = extract_entry(f, e, dir, depth, err, errlen);
		if (r < 0)
			return -1;
		files += r;
	}
	return files;
}

int floppy_extract(const struct floppy *f, const char *dir, char *err, size_t errlen)
{
	const uint8_t *root = f->data + (size_t)root_start(f) * SECTOR;
	return extract_dir(f, root, f->root_entries, 0, dir, 0, err, errlen);
}

/* ---- writing the file system -------------------------------------------- */

struct writer {
	struct floppy *f;
	int next;          /* next free cluster */
	int limit;         /* one past the last cluster */
	char *err;
	size_t errlen;
	bool rename_host;
};

/* Allocate n clusters in a row, chained; returns the first or 0 for none. */
static int alloc_run(struct writer *w, int n)
{
	if (n == 0)
		return 0;
	if (w->next + n > w->limit) {
		fail(w->err, w->errlen, "the files do not fit on the disk");
		return -1;
	}
	int first = w->next;
	for (int i = 0; i < n; i++)
		fat_set(w->f, first + i, i == n - 1 ? 0xFFF : (unsigned)(first + i + 1));
	w->next += n;
	memset(cluster_ptr(w->f, first), 0, (size_t)n * (size_t)cluster_bytes(w->f));
	return first;
}

static bool fat_char(unsigned char c)
{
	return isalnum(c) || strchr("!#$%&'()-@^_`{}~", c);
}

/* An 8.3 name in directory form (11 bytes, space padded), unique among the
 * names already used in this folder. */
static void make_83(const char *host, uint8_t *out, const uint8_t *used, int nused)
{
	char base[9] = "", ext[4] = "";
	const char *dot = strrchr(host, '.');
	if (dot == host)
		dot = NULL;
	int n = 0;
	for (const char *p = host; *p && p != dot && n < 8; p++)
		if (fat_char((unsigned char)*p))
			base[n++] = (char)toupper((unsigned char)*p);
	base[n] = 0;
	n = 0;
	for (const char *p = dot ? dot + 1 : ""; *p && n < 3; p++)
		if (fat_char((unsigned char)*p))
			ext[n++] = (char)toupper((unsigned char)*p);
	ext[n] = 0;
	if (!base[0])
		strcpy(base, "FILE");
	for (int k = 0; k < 10000; k++) {
		char b[9];
		if (k == 0) {
			snprintf(b, sizeof(b), "%s", base);
		} else {
			char tail[8];
			int tl = snprintf(tail, sizeof(tail), "~%d", k);
			int keep = 8 - tl;
			snprintf(b, sizeof(b), "%.*s%s", keep, base, tail);
		}
		memset(out, ' ', 11);
		memcpy(out, b, strlen(b));
		memcpy(out + 8, ext, strlen(ext));
		bool clash = false;
		for (int i = 0; i < nused && !clash; i++)
			clash = memcmp(used + 32 * i, out, 11) == 0;
		if (!clash)
			return;
	}
}

static void put_times(uint8_t *e, time_t when)
{
	struct tm tm;
	localtime_r(&when, &tm);
	if (tm.tm_year < 80) {
		tm.tm_year = 80;
		tm.tm_mon = 0;
		tm.tm_mday = 1;
	}
	put_le16(e + 22, (unsigned)(tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2));
	put_le16(e + 24, (unsigned)((tm.tm_year - 80) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday));
}

struct host_entry {
	char name[256];
	bool is_dir;
	off_t size;
	time_t mtime;
};

static int cmp_host(const void *a, const void *b)
{
	return strcasecmp(((const struct host_entry *)a)->name,
		((const struct host_entry *)b)->name);
}

static int list_host(const char *dir, struct host_entry **out)
{
	DIR *d = opendir(dir);
	if (!d)
		return -1;
	int n = 0, cap = 0;
	struct host_entry *v = NULL;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.')
			continue;
		char path[PATH_MAX];
		struct stat st;
		if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= (int)sizeof(path) ||
				stat(path, &st) != 0 || !(S_ISDIR(st.st_mode) || S_ISREG(st.st_mode)))
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 16;
			struct host_entry *nv = realloc(v, (size_t)cap * sizeof(*v));
			if (!nv)
				break;
			v = nv;
		}
		snprintf(v[n].name, sizeof(v[n].name), "%s", de->d_name);
		v[n].is_dir = S_ISDIR(st.st_mode);
		v[n].size = st.st_size;
		v[n].mtime = st.st_mtime;
		n++;
	}
	closedir(d);
	if (n)
		qsort(v, (size_t)n, sizeof(*v), cmp_host);
	*out = v;
	return n;
}

/* Write a host folder's contents into a directory area of `slots` entries
 * (entries already used at the front: `used`). */
static bool store_dir(struct writer *w, const char *dir, uint8_t *area, int slots,
		int used, int self, int parent, int depth)
{
	struct floppy *f = w->f;
	if (self) {
		memset(area, ' ', 11);
		area[0] = '.';
		area[11] = 0x10;
		put_le16(area + 26, (unsigned)self);
		memset(area + 32, ' ', 11);
		area[32] = area[33] = '.';
		area[43] = 0x10;
		put_le16(area + 58, (unsigned)parent);
		put_times(area, time(NULL));
		put_times(area + 32, time(NULL));
		used = 2;
	}
	struct host_entry *v = NULL;
	int n = list_host(dir, &v);
	if (n < 0) {
		fail(w->err, w->errlen, "cannot read %s", dir);
		return false;
	}
	bool ok = true;
	for (int i = 0; i < n && ok; i++) {
		if (used >= slots) {
			fail(w->err, w->errlen, "too many files in %s for the disk",
				depth ? dir : "the top folder");
			ok = false;
			break;
		}
		uint8_t *e = area + 32 * used;
		memset(e, 0, 32);
		make_83(v[i].name, e, area, used);
		used++;
		put_times(e, v[i].mtime);
		char path[PATH_MAX];
		snprintf(path, sizeof(path), "%s/%s", dir, v[i].name);
		if (w->rename_host) {
			char dos[16], to[PATH_MAX];
			entry_name(e, dos);
			struct stat st;
			if (strcmp(dos, v[i].name) != 0 &&
					snprintf(to, sizeof(to), "%s/%s", dir, dos) < (int)sizeof(to) &&
					lstat(to, &st) != 0 && rename(path, to) == 0)
				snprintf(path, sizeof(path), "%s", to);
		}
		if (v[i].is_dir) {
			if (depth >= MAX_DEPTH)
				continue;
			e[11] = 0x10;
			/* size the folder: its entries plus . and .. */
			struct host_entry *sub = NULL;
			int ns = list_host(path, &sub);
			free(sub);
			int per = cluster_bytes(f) / 32;
			int nclus = ((ns < 0 ? 0 : ns) + 2 + per - 1) / per;
			int first = alloc_run(w, nclus);
			if (first < 0) {
				ok = false;
				break;
			}
			put_le16(e + 26, (unsigned)first);
			ok = store_dir(w, path, cluster_ptr(f, first), nclus * per, 0,
				first, self, depth + 1);
			continue;
		}
		e[11] = (access(path, W_OK) == 0) ? 0x00 : 0x01;
		if (v[i].size > 0xFFFFFF) {
			fail(w->err, w->errlen, "%s is too big for a floppy", v[i].name);
			ok = false;
			break;
		}
		int cb = cluster_bytes(f);
		int nclus = (int)((v[i].size + cb - 1) / cb);
		int first = alloc_run(w, nclus);
		if (first < 0) {
			ok = false;
			break;
		}
		put_le16(e + 26, (unsigned)first);
		put_le32(e + 28, (uint32_t)v[i].size);
		if (nclus) {
			FILE *fp = fopen(path, "rb");
			size_t got = fp ? fread(cluster_ptr(f, first), 1, (size_t)v[i].size, fp) : 0;
			if (fp)
				fclose(fp);
			if (got != (size_t)v[i].size) {
				fail(w->err, w->errlen, "cannot read %s", path);
				ok = false;
			}
		}
	}
	free(v);
	return ok;
}

bool floppy_store(struct floppy *f, const char *dir, bool rename_host,
	char *err, size_t errlen)
{
	/* Work on a copy, so a disk that runs out of room is left as it was. */
	struct floppy w = *f;
	w.data = malloc(f->size);
	if (!w.data) {
		fail(err, errlen, "out of memory");
		return false;
	}
	memcpy(w.data, f->data, f->size);
	uint8_t media = w.data[21] ? w.data[21] : 0xF9;
	memset(w.data + (size_t)w.reserved * SECTOR, 0, (size_t)(w.nfats * w.spf) * SECTOR);
	fat_set(&w, 0, 0xF00 | media);
	fat_set(&w, 1, 0xFFF);

	/* keep the volume label, if the disk has one */
	uint8_t *root = w.data + (size_t)root_start(&w) * SECTOR;
	uint8_t label[32];
	bool has_label = false;
	for (int i = 0; i < w.root_entries; i++) {
		uint8_t *e = root + 32 * i;
		if (e[0] == 0)
			break;
		if (e[0] != 0xE5 && (e[11] & 0x08) && e[11] != 0x0F) {
			memcpy(label, e, 32);
			has_label = true;
			break;
		}
	}
	memset(root, 0, (size_t)root_sectors(&w) * SECTOR);
	int used = 0;
	if (has_label)
		memcpy(root + 32 * used++, label, 32);

	struct writer wr = {&w, 2, cluster_count(&w) + 2, err, errlen, rename_host};
	bool ok = store_dir(&wr, dir, root, w.root_entries, used, 0, 0, 0);
	if (ok) {
		free(f->data);
		*f = w;
	} else {
		free(w.data);
	}
	return ok;
}

/* ---- folder fingerprints ------------------------------------------------- */

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
	const uint8_t *b = p;
	for (size_t i = 0; i < n; i++) {
		h ^= b[i];
		h *= 0x100000001B3ull;
	}
	return h;
}

static uint64_t sig_dir(const char *dir, int depth)
{
	uint64_t total = 0;
	DIR *d = opendir(dir);
	if (!d)
		return 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
			continue;
		char path[PATH_MAX];
		struct stat st;
		if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= (int)sizeof(path) ||
				lstat(path, &st) != 0)
			continue;
		uint64_t h = fnv(0xCBF29CE484222325ull, path, strlen(path));
		h = fnv(h, &st.st_size, sizeof(st.st_size));
		h = fnv(h, &st.st_mtim, sizeof(st.st_mtim));
		h = fnv(h, &st.st_mode, sizeof(st.st_mode));
		total += h;   /* order does not matter */
		if (S_ISDIR(st.st_mode) && depth < MAX_DEPTH)
			total += sig_dir(path, depth + 1) * 31;
	}
	closedir(d);
	return total;
}

uint64_t floppy_dir_signature(const char *dir)
{
	return sig_dir(dir, 0) + 1;
}
