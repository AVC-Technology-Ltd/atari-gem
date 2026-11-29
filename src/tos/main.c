/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * gemrun: run an Atari ST program (.TOS, .TTP, .PRG) on Linux. Musashi runs
 * the 68000 code; TOS itself is reimplemented in C, so no Atari ROM is used.
 */
#define _GNU_SOURCE
#include "machine.h"
#include "tos.h"
#include "floppy.h"
#ifdef HAVE_GEM
#include "gem/gem.h"
#endif

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>
#include <getopt.h>
#include <libgen.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char prog_path[PATH_MAX], prog_dir[PATH_MAX], prog_atari[PATH_MAX];

/* For the AES: the running program as the host and as TOS see it. */
const char *gemrun_program_dir(void) { return prog_dir; }
const char *gemrun_program_atari_path(void) { return prog_atari; }
const char *gemrun_program_name(void)
{
	const char *b = strrchr(prog_path, '/');
	return b ? b + 1 : prog_path;
}

/* ---- floppy images as drives ---- */

struct disk {
	char image[PATH_MAX];
	char dir[PATH_MAX];      /* where its files were copied out */
	struct floppy f;
	uint64_t sig;
	bool read_only;
};
static struct disk disks[MAX_DRIVES];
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

/* Copy an image's files to a private folder; returns that folder. */
static const char *disk_open(const char *image)
{
	if (ndisks == MAX_DRIVES)
		return NULL;
	struct disk *k = &disks[ndisks];
	char err[512];
	if (!realpath(image, k->image) || !floppy_load(k->image, &k->f, err, sizeof(err))) {
		fprintf(stderr, "gemrun: %s: %s\n", image,
			k->image[0] ? err : strerror(errno));
		return NULL;
	}
	const char *base = getenv("XDG_RUNTIME_DIR");
	if (!base || access(base, W_OK) != 0)
		base = "/tmp";
	snprintf(k->dir, sizeof(k->dir), "%s/gemrun-disk-XXXXXX", base);
	if (!mkdtemp(k->dir)) {
		perror("gemrun");
		floppy_free(&k->f);
		return NULL;
	}
	if (floppy_extract(&k->f, k->dir, err, sizeof(err)) < 0) {
		fprintf(stderr, "gemrun: %s: %s\n", image, err);
		remove_tree(k->dir);
		floppy_free(&k->f);
		return NULL;
	}
	/* by the file's own mode too, so it holds even when run as root */
	struct stat st;
	k->read_only = access(k->image, W_OK) != 0 ||
		(stat(k->image, &st) == 0 && !(st.st_mode & 0222));
	k->sig = floppy_dir_signature(k->dir);
	ndisks++;
	return k->dir;
}

/* Write back any disk whose files changed, and tidy up. */
static void disks_close(void)
{
	for (int i = 0; i < ndisks; i++) {
		struct disk *k = &disks[i];
		char err[512];
		if (floppy_dir_signature(k->dir) != k->sig) {
			if (k->read_only)
				fprintf(stderr, "gemrun: %s is read-only, so changes to it "
					"were not saved\n", k->image);
			else if (!floppy_store(&k->f, k->dir, false, err, sizeof(err)) ||
					!floppy_save(&k->f, k->image, err, sizeof(err)))
				fprintf(stderr, "gemrun: could not save %s: %s\n", k->image, err);
		}
		remove_tree(k->dir);
		floppy_free(&k->f);
	}
	ndisks = 0;
}

static const char *fs_name(const char *path)
{
	const char *b = strrchr(path, '/');
	return b ? b + 1 : path;
}

static bool is_regular_file(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* Map a drive to a folder, or to a floppy image's files. */
static bool map_drive(int d, const char *what)
{
	if (is_regular_file(what)) {
		const char *dir = disk_open(what);
		return dir && drive_map(d, dir);
	}
	return drive_map(d, what);
}

static bool is_program_name(const char *n)
{
	const char *dot = strrchr(n, '.');
	return dot && (strcasecmp(dot, ".prg") == 0 || strcasecmp(dot, ".tos") == 0 ||
		strcasecmp(dot, ".ttp") == 0 || strcasecmp(dot, ".app") == 0 ||
		strcasecmp(dot, ".gtp") == 0);
}

static void usage(FILE *f)
{
	fputs(
"Usage: gemrun [options] PROGRAM [ARGUMENTS...]\n"
"\n"
"Runs an Atari ST program (.TOS, .TTP, .PRG, .APP). TOS programs use this\n"
"terminal; GEM programs open windows on the desktop.\n"
"Drive C: is the program's folder unless -C or -d says otherwise.\n"
"\n"
"PROGRAM can be an Atari path such as A:\\GAME.PRG on a mapped drive, or a\n"
"floppy image (.ST, .MSA, .DIM): the image becomes drive A: and the program\n"
"on it is run (name it after the image if there are several).\n"
"\n"
"  -a IMAGE       use a floppy image as drive A: (changes are saved back)\n"
"  -C DIR         use DIR as drive C:\n"
"  -d X=DIR       map drive X: to DIR or to a floppy image (repeatable)\n"
"  -m MB          memory in megabytes, 1 to 14 (default 4)\n"
"  -c CPU         68000 (default), 68010, 68020 or 68030\n"
"  -t, --trace    log every TOS call\n"
"  -h, --help     show this help\n"
"  -V, --version  show the version\n", f);
}

static void on_signal(int sig)
{
	console_restore();
	disks_close();
	signal(sig, SIG_DFL);
	raise(sig);
}

int main(int argc, char **argv)
{
	static const struct option longopts[] = {
		{"trace", no_argument, NULL, 't'},
		{"help", no_argument, NULL, 'h'},
		{"version", no_argument, NULL, 'V'},
		{0},
	};
	const char *drive_c = NULL;
	struct { int d; const char *dir; } maps[MAX_DRIVES];
	int nmaps = 0;
	unsigned mb = 4;
	int cpu = 0;
	bool trace = false;
	int opt;

	while ((opt = getopt_long(argc, argv, "+a:C:d:m:c:thV", longopts, NULL)) != -1) {
		switch (opt) {
		case 'a':
			if (nmaps == MAX_DRIVES)
				break;
			maps[nmaps].d = 0;
			maps[nmaps++].dir = optarg;
			break;
		case 'C': drive_c = optarg; break;
		case 'd':
			if (!isalpha((unsigned char)optarg[0]) || optarg[1] != '=' ||
					nmaps == MAX_DRIVES) {
				fprintf(stderr, "gemrun: -d wants X=DIR, not %s\n", optarg);
				return 2;
			}
			maps[nmaps].d = toupper((unsigned char)optarg[0]) - 'A';
			maps[nmaps++].dir = optarg + 2;
			break;
		case 'm': mb = (unsigned)atoi(optarg); break;
		case 'c': cpu = atoi(optarg) % 100; break;
		case 't': trace = true; break;
		case 'h': usage(stdout); return 0;
		case 'V': puts("gemrun 0.1.0"); return 0;
		default: usage(stderr); return 2;
		}
	}
	if (optind >= argc) {
		usage(stderr);
		return 2;
	}
	if (mb < 1 || mb > 14) {
		fprintf(stderr, "gemrun: memory must be 1 to 14 MB\n");
		return 2;
	}

	atexit(disks_close);

	/* Drives first: the memory map records which ones exist. */
	for (int i = 0; i < nmaps; i++) {
		if (!map_drive(maps[i].d, maps[i].dir)) {
			fprintf(stderr, "gemrun: cannot use %s as drive %c:\n",
				maps[i].dir, 'A' + maps[i].d);
			return 1;
		}
	}

	const char *arg = argv[optind];
	char prog[PATH_MAX], c_dir[PATH_MAX] = "";
	if (is_regular_file(arg) && floppy_is_image_name(arg)) {
		/* A floppy image: it becomes A:, and its program is run. */
		const char *dir = disk_open(arg);
		if (!dir || !drive_map(0, dir))
			return 1;
		snprintf(c_dir, sizeof(c_dir), "%s", disks[ndisks - 1].image);
		dirname(c_dir);
		const char *dot = strrchr(fs_name(arg), '.');
		int base_len = (int)(dot - fs_name(arg));
		struct dirent **names;
		int n = scandir(dir, &names, NULL, alphasort), found = 0;
		char pick[PATH_MAX] = "", list[1024] = "";
		for (int i = 0; i < n; i++) {
			const char *nm = names[i]->d_name;
			if (is_program_name(nm)) {
				found++;
				if (!pick[0] || (strncasecmp(nm, fs_name(arg), (size_t)base_len) == 0 &&
						nm[base_len] == '.'))
					snprintf(pick, sizeof(pick), "%s", nm);
				size_t used = strlen(list);
				snprintf(list + used, sizeof(list) - used, "  A:\\%s\n", nm);
			}
			free(names[i]);
		}
		if (n >= 0)
			free(names);
		if (!found) {
			fprintf(stderr, "gemrun: there is no program on %s\n", arg);
			return 1;
		}
		if (found > 1 && !(strncasecmp(pick, fs_name(arg), (size_t)base_len) == 0 &&
				pick[base_len] == '.')) {
			fprintf(stderr, "gemrun: %s has several programs; name one, for "
				"example:\n  gemrun -a %s A:\\%s\n%s", arg, arg, pick, list);
			return 2;
		}
		snprintf(prog, sizeof(prog), "%s/%s", dir, pick);
	} else if (isalpha((unsigned char)arg[0]) && arg[1] == ':') {
		/* An Atari path on a mapped drive */
		if (path_to_host(arg, prog, sizeof(prog), true) != 0) {
			fprintf(stderr, "gemrun: cannot find %s\n", arg);
			return 1;
		}
	} else if (!realpath(arg, prog)) {
		fprintf(stderr, "gemrun: cannot find %s\n", arg);
		return 1;
	}
	char folder[PATH_MAX];
	snprintf(folder, sizeof(folder), "%s", prog);
	dirname(folder);
	snprintf(prog_path, sizeof(prog_path), "%s", prog);
	snprintf(prog_dir, sizeof(prog_dir), "%s", folder);

	/* C: is the program's folder; for a program on a floppy image, the
	 * folder the image is in. */
	if (!drive_c && c_dir[0])
		drive_c = c_dir;
	if (!(drive_bits() & 4) && !drive_map(2, drive_c ? drive_c : folder)) {
		fprintf(stderr, "gemrun: cannot use %s as drive C:\n",
			drive_c ? drive_c : folder);
		return 1;
	}

	/* Start in the program's folder, as the desktop does. */
	char atari[PATH_MAX];
	if (path_from_host(folder, atari, sizeof(atari))) {
		drive_set_default(toupper((unsigned char)atari[0]) - 'A');
		dsetpath(atari);
	}

	if (!path_from_host(prog, prog_atari, sizeof(prog_atari)))
		snprintf(prog_atari, sizeof(prog_atari), "C:\\%s", gemrun_program_name());

	/* The rest of the arguments form the command line. */
	char cmd[1024] = "";
	size_t used = 0;
	for (int i = optind + 1; i < argc; i++) {
		int n = snprintf(cmd + used, sizeof(cmd) - used, "%s%s",
			i > optind + 1 ? " " : "", argv[i]);
		if (n < 0 || (size_t)n >= sizeof(cmd) - used)
			break;
		used += (size_t)n;
	}

	if (!machine_init(mb << 20, cpu)) {
		fprintf(stderr, "gemrun: out of memory\n");
		return 1;
	}
	M.trace = trace;
	gemdos_init();
#ifdef HAVE_GEM
	aes_reset();
	vdi_reset();
#endif

	int32_t bp = prg_load(prog, cmd, 0, SYS_BASEPAGE);
	if (bp < 0) {
		fprintf(stderr, "gemrun: %s is not an Atari program (error %d)\n",
			argv[optind], bp);
		return 1;
	}

	console_init();
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGHUP, on_signal);
	int code = machine_run_program((uint32_t)bp);
	console_restore();
	machine_free();
	return code & 0xFF;
}
