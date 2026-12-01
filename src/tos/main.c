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
#include "runlock.h"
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
	char dir[PATH_MAX];      /* where its files were copied out; "" for -r */
	struct floppy f;
	uint64_t sig;
	bool read_only;
	int drive;               /* 0 = A: */
	uint8_t *written;        /* sectors changed through the BIOS, or NULL */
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
static const char *disk_open(const char *image, int drive)
{
	if (ndisks == MAX_DRIVES)
		return NULL;
	struct disk *k = &disks[ndisks];
	memset(k, 0, sizeof(*k));
	k->drive = drive;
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
	k->read_only = k->f.read_only || access(k->image, W_OK) != 0 ||
		(stat(k->image, &st) == 0 && !(st.st_mode & 0222));
	k->sig = floppy_dir_signature(k->dir);
	ndisks++;
	return k->dir;
}

/* An image whose files GEM Desktop already looks after (-r): only its
 * sectors are used, for programs that read the disk directly. */
static bool disk_open_raw(const char *image, int drive)
{
	if (ndisks == MAX_DRIVES)
		return false;
	struct disk *k = &disks[ndisks];
	memset(k, 0, sizeof(*k));
	k->drive = drive;
	char err[512];
	if (!realpath(image, k->image) || !floppy_load(k->image, &k->f, err, sizeof(err))) {
		fprintf(stderr, "gemrun: %s: %s\n", image, k->image[0] ? err : strerror(errno));
		return false;
	}
	struct stat st;
	k->read_only = k->f.read_only || access(k->image, W_OK) != 0 ||
		(stat(k->image, &st) == 0 && !(st.st_mode & 0222));
	ndisks++;
	return true;
}

static struct disk *disk_for_drive(int drive)
{
	for (int i = 0; i < ndisks; i++)
		if (disks[i].drive == drive)
			return &disks[i];
	return NULL;
}

/* Sector access for the BIOS and XBIOS (Rwabs, Floprd, Flopwr, Flopfmt). */
int32_t disk_rw(int drive, bool write, uint32_t buf, uint32_t sector, uint32_t count)
{
	struct disk *k = disk_for_drive(drive);
	if (!k)
		return EDRVNR;
	size_t nsec = k->f.size / 512;
	if (sector > nsec || count > nsec - sector)
		return -8;                          /* ESECNF */
	if (write && k->read_only)
		return -13;                         /* EWRPRO */
	uint8_t *p = mem_ptr(buf, count * 512);
	if (!p && count)
		return -40;                         /* EIMBA */
	uint8_t *d = k->f.data + (size_t)sector * 512;
	if (!write) {
		memcpy(p, d, (size_t)count * 512);
		return 0;
	}
	if (!k->written && !(k->written = calloc(nsec, 1)))
		return ENSMEM;
	memcpy(d, p, (size_t)count * 512);
	memset(k->written + sector, 1, count);
	return 0;
}

int32_t disk_fill(int drive, uint32_t sector, uint32_t count, uint8_t value)
{
	struct disk *k = disk_for_drive(drive);
	if (!k)
		return EDRVNR;
	size_t nsec = k->f.size / 512;
	if (sector > nsec || count > nsec - sector)
		return -8;
	if (k->read_only)
		return -13;
	if (!k->written && !(k->written = calloc(nsec, 1)))
		return ENSMEM;
	memset(k->f.data + (size_t)sector * 512, value, (size_t)count * 512);
	memset(k->written + sector, 1, count);
	return 0;
}

bool disk_geometry(int drive, int *sides, int *tracks, int *spt)
{
	struct disk *k = disk_for_drive(drive);
	if (!k)
		return false;
	*sides = k->f.sides;
	*tracks = k->f.tracks;
	*spt = k->f.spt;
	return true;
}

/* Getbpb: the drive's BIOS parameter block, in low memory. */
uint32_t disk_bpb(int drive)
{
	struct disk *k = disk_for_drive(drive);
	if (!k || drive >= 8 || k->f.bps != 512 || !k->f.spc)
		return 0;
	uint32_t a = 0x1A00u + 32u * (uint32_t)drive;
	int rdlen = (k->f.root_entries * 32 + 511) / 512;
	int fatrec = k->f.reserved + k->f.spf;
	int datrec = k->f.reserved + k->f.nfats * k->f.spf + rdlen;
	uint16_t v[9] = {512, (uint16_t)k->f.spc, (uint16_t)(k->f.spc * 512),
		(uint16_t)rdlen, (uint16_t)k->f.spf, (uint16_t)fatrec, (uint16_t)datrec,
		(uint16_t)((k->f.total - datrec) / k->f.spc), 0};
	for (int i = 0; i < 9; i++)
		mem_w16(a + 2u * (uint32_t)i, v[i]);
	return a;
}

/* Write back any disk whose files or sectors changed, and tidy up. */
static void disks_close(void)
{
	for (int i = 0; i < ndisks; i++) {
		struct disk *k = &disks[i];
		char err[512];
		bool files = k->dir[0] && floppy_dir_signature(k->dir) != k->sig;
		if ((files || k->written) && k->read_only) {
			fprintf(stderr, "gemrun: %s is read-only, so changes to it "
				"were not saved\n", k->image);
		} else if (!k->dir[0] && k->written) {
			/* GEM Desktop has the files: put just the changed sectors into
			 * the image as it is now, and the desktop picks them up. */
			struct floppy now = {0};
			err[0] = 0;
			if (!floppy_load(k->image, &now, err, sizeof(err)) || now.size != k->f.size) {
				fprintf(stderr, "gemrun: could not save %s: %s\n", k->image,
					err[0] ? err : "it changed size");
			} else {
				for (size_t s = 0; s < k->f.size / 512; s++)
					if (k->written[s])
						memcpy(now.data + s * 512, k->f.data + s * 512, 512);
				if (!floppy_save(&now, k->image, err, sizeof(err)))
					fprintf(stderr, "gemrun: could not save %s: %s\n", k->image, err);
			}
			floppy_free(&now);
		} else if (files || k->written) {
			/* Changed files win over sectors written directly, but a new
			 * boot sector is kept either way. */
			if (files && k->written)
				fprintf(stderr, "gemrun: %s: files and sectors were both "
					"changed; the files were kept\n", k->image);
			if ((files && !floppy_store(&k->f, k->dir, false, err, sizeof(err))) ||
					!floppy_save(&k->f, k->image, err, sizeof(err)))
				fprintf(stderr, "gemrun: could not save %s: %s\n", k->image, err);
		}
		if (k->dir[0])
			remove_tree(k->dir);
		floppy_free(&k->f);
		free(k->written);
		k->written = NULL;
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
		const char *dir = disk_open(what, d);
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
"floppy image (.ST, .MSA, .DIM, .STX): the image becomes drive A: and the program\n"
"on it is run (name it after the image if there are several).\n"
"\n"
"  -a IMAGE       use a floppy image as drive A: (changes are saved back)\n"
"  -C DIR         use DIR as drive C:\n"
"  -d X=DIR       map drive X: to DIR or to a floppy image (repeatable)\n"
"  -r X=IMAGE     programs that read drive X:'s sectors directly get this\n"
"                 image's (for a folder the desktop copied out of it)\n"
"  -m MB          memory in megabytes, 1 to 14 (default 4)\n"
"  -w             show the program's screen in a window, not this terminal\n"
"                 (what GEM Desktop uses)\n"
"  -c CPU         68000 (default), 68010, 68020 or 68030\n"
"  -R REZ         start on a colour monitor in low (320x200, 16 colours) or\n"
"                 medium (640x200, 4) resolution, as most games and demos\n"
"                 want, or on a mono one in high (640x400, the default)\n"
"  -t, --trace    log every TOS call\n"
"  -h, --help     show this help\n"
"  -V, --version  show the version\n", f);
}

/* Ctrl+C, kill or a closed terminal: stop the program and let main save
 * the disks, outside the handler (none of that is safe in one). A program
 * stuck somewhere that does not notice gets 3 seconds, then gemrun quits
 * without saving; so does a second signal. */
static volatile sig_atomic_t stop_signal;

static void stop_now(int sig)
{
	console_restore_now();
	signal(sig, SIG_DFL);
	raise(sig);
}

static void on_alarm(int sig)
{
	(void)sig;
	stop_now(stop_signal);
}

static void on_signal(int sig)
{
	if (stop_signal)
		stop_now(sig);
	stop_signal = sig;
	M.running = false;
	signal(SIGALRM, on_alarm);
	alarm(3);
}

static int cmp_name(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* The AUTO folder's programs after `prog`, in order, as TOS runs them;
 * gives the last one's exit code. */
static int run_rest_of_auto(const char *folder, const char *prog, int code)
{
	char self[NAME_MAX + 1];
	const char *slash = strrchr(prog, '/');
	snprintf(self, sizeof(self), "%s", slash ? slash + 1 : prog);
	for (char *c = self; *c; c++)
		*c = (char)toupper((unsigned char)*c);
	DIR *d = opendir(folder);
	if (!d)
		return code;
	char *names[64];
	int n = 0;
	struct dirent *de;
	while ((de = readdir(d)) && n < 64) {
		size_t l = strlen(de->d_name);
		if (l < 5 || strcasecmp(de->d_name + l - 4, ".PRG") || !tos_fits_83(de->d_name))
			continue;
		char *u = strdup(de->d_name);
		if (!u)
			break;
		for (char *c = u; *c; c++)
			*c = (char)toupper((unsigned char)*c);
		if (strcmp(u, self) > 0)
			names[n++] = u;
		else
			free(u);
	}
	closedir(d);
	qsort(names, (size_t)n, sizeof(names[0]), cmp_name);
	for (int i = 0; i < n; i++) {
		if (!stop_signal) {
			char next[PATH_MAX], host[PATH_MAX];
			snprintf(next, sizeof(next), "%s/%s", folder, names[i]);
			/* the file's own spelling on the host */
			DIR *dd = opendir(folder);
			while (dd && (de = readdir(dd)))
				if (!strcasecmp(de->d_name, names[i]))
					snprintf(next, sizeof(next), "%s/%s", folder, de->d_name);
			if (dd)
				closedir(dd);
			snprintf(host, sizeof(host), "%s", next);
			int32_t bp = prg_load(host, "", 0, SYS_BASEPAGE);
			if (bp >= 0) {
				if (M.trace)
					tos_log("AUTO: running %s", names[i]);
				code = machine_run_program((uint32_t)bp);
			}
		}
		free(names[i]);
	}
	return code;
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
	struct { int d; const char *dir; } maps[MAX_DRIVES], raws[MAX_DRIVES];
	int nmaps = 0, nraws = 0;
	unsigned mb = 4;
	int cpu = 0;
	int rez = 2;
	bool trace = false;
	int opt;

	while ((opt = getopt_long(argc, argv, "+a:C:d:r:m:c:R:wthV", longopts, NULL)) != -1) {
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
		case 'r':
			if (!isalpha((unsigned char)optarg[0]) || optarg[1] != '=' ||
					nraws == MAX_DRIVES) {
				fprintf(stderr, "gemrun: -r wants X=IMAGE, not %s\n", optarg);
				return 2;
			}
			raws[nraws].d = toupper((unsigned char)optarg[0]) - 'A';
			raws[nraws++].dir = optarg + 2;
			break;
		case 'm': mb = (unsigned)atoi(optarg); break;
		case 'c': cpu = atoi(optarg) % 100; break;
		case 'R':
			st_screen_size = true;
			if (!strcasecmp(optarg, "low") || !strcmp(optarg, "0"))
				rez = 0;
			else if (!strcasecmp(optarg, "medium") || !strcasecmp(optarg, "med") ||
					!strcmp(optarg, "1"))
				rez = 1;
			else if (!strcasecmp(optarg, "high") || !strcmp(optarg, "2"))
				rez = 2;
			else {
				fprintf(stderr, "gemrun: -R wants low, medium or high, not %s\n", optarg);
				return 2;
			}
			break;
		case 't': trace = true; break;
		case 'w': screen_window_mode = true; break;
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

	for (int i = 0; i < nraws; i++)
		if (!disk_open_raw(raws[i].dir, raws[i].d))
			return 1;

	const char *arg = argv[optind];
	char prog[PATH_MAX], c_dir[PATH_MAX] = "";
	if (is_regular_file(arg) && floppy_is_image_name(arg)) {
		/* A floppy image: it becomes A:, and its program is run. */
		const char *dir = disk_open(arg, 0);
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
	/* From the desktop, one copy of a program at a time. */
	if (screen_window_mode && runlock_take(prog) == -1) {
		fprintf(stderr, "gemrun: %s is already running\n", fs_name(prog));
		return 3;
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

	/* Start in the program's folder, as the desktop does. A program in a
	 * drive's AUTO folder starts at the drive's root, as it does when an
	 * ST boots: games there load their files with paths from A:\. */
	char atari[PATH_MAX];
	bool in_auto = false;
	if (path_from_host(folder, atari, sizeof(atari))) {
		in_auto = strlen(atari) == 7 && !strcasecmp(atari + 2, "\\AUTO");
		if (in_auto)
			atari[3] = 0;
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

	if (!machine_init(mb << 20, cpu, rez)) {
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
	/* At boot TOS runs every program in AUTO in turn: loaders there end
	 * and leave the next one to start the game. */
	if (in_auto)
		code = run_rest_of_auto(folder, prog, code);
	console_restore();
	machine_free();
	if (stop_signal) {
		alarm(0);
		disks_close();
		signal(stop_signal, SIG_DFL);
		raise(stop_signal);
	}
	return code & 0xFF;
}
