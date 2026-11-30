/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Atari ST floppy disk images: .ST (raw sectors), .MSA (Magic Shadow
 * Archiver), .DIM (FastCopy) and .STX (Pasti). Images are read into memory as plain
 * sectors, their FAT12 file system is copied out to a host folder, and a
 * folder can be written back into the image, which is then saved in its
 * own format. Nothing here touches Wayland or the 68000, so the desktop,
 * gemrun and the tests share it.
 */
#ifndef GEM_FLOPPY_H
#define GEM_FLOPPY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum floppy_format {
	FLOPPY_ST,
	FLOPPY_MSA,
	FLOPPY_DIM,
	FLOPPY_STX,
};

struct floppy {
	enum floppy_format format;
	uint8_t *data;          /* every sector, in order */
	size_t size;
	int sides, tracks, spt; /* geometry */
	uint8_t dim_header[32]; /* kept so a .DIM saves as it came */
	/* .STX: the file as it came, and where each sector's data sits in it,
	 * so a save puts the new sectors back in place (0: not on the disk) */
	uint8_t *raw;
	size_t raw_len;
	uint32_t *sector_at;
	/* the disk cannot be saved: an .STX whose sectors are not all plain
	 * (copy protection), so writing would lose what makes it work */
	bool read_only;
	/* the FAT12 layout, from the boot sector */
	int bps, spc, reserved, nfats, root_entries, spf, total;
};

/* Is this name one of the image types we read? (.st, .msa, .dim, .stx) */
bool floppy_is_image_name(const char *name);

/* Load an image. On failure returns false and puts a reason in err. */
bool floppy_load(const char *path, struct floppy *f, char *err, size_t errlen);

/* Save an image in its own format (MSA is compressed again; STX has its
 * sectors replaced in place). Fails for a read_only image. */
bool floppy_save(const struct floppy *f, const char *path, char *err, size_t errlen);

void floppy_free(struct floppy *f);

/* A blank, formatted double-sided 80-track 9-sector disk (720 KB). */
bool floppy_blank(struct floppy *f, enum floppy_format format);

/* Copy every file and folder on the disk into dir (which must exist).
 * Returns the number of files copied, or -1 with a reason in err. */
int floppy_extract(const struct floppy *f, const char *dir, char *err, size_t errlen);

/* Replace the disk's files with those in dir. Names are made to fit 8.3
 * in capitals; the boot sector is kept. With rename_host, files in dir are
 * renamed to match, so the folder shows what the disk holds. Returns false
 * with a reason in err (for example when the files do not fit). */
bool floppy_store(struct floppy *f, const char *dir, bool rename_host,
	char *err, size_t errlen);

/* A cheap fingerprint of a folder tree (names, sizes, times), to notice
 * when files in an opened image have changed. */
uint64_t floppy_dir_signature(const char *dir);

#endif
