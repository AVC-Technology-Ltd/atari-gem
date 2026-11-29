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
#ifdef HAVE_GEM
#include "gem/gem.h"
#endif

#include <ctype.h>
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

static void usage(FILE *f)
{
	fputs(
"Usage: gemrun [options] PROGRAM [ARGUMENTS...]\n"
"\n"
"Runs an Atari ST program (.TOS, .TTP, .PRG, .APP) in this terminal.\n"
"Drive C: is the program's folder unless -C or -d says otherwise.\n"
"\n"
"  -C DIR         use DIR as drive C:\n"
"  -d X=DIR       map drive X: to DIR (any letter, repeatable)\n"
"  -m MB          memory in megabytes, 1 to 14 (default 4)\n"
"  -c CPU         68000 (default), 68010, 68020 or 68030\n"
"  -t, --trace    log every TOS call\n"
"  -h, --help     show this help\n"
"  -V, --version  show the version\n", f);
}

static void on_signal(int sig)
{
	console_restore();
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

	while ((opt = getopt_long(argc, argv, "+C:d:m:c:thV", longopts, NULL)) != -1) {
		switch (opt) {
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

	char prog[PATH_MAX];
	if (!realpath(argv[optind], prog)) {
		fprintf(stderr, "gemrun: cannot find %s\n", argv[optind]);
		return 1;
	}
	char folder[PATH_MAX];
	snprintf(folder, sizeof(folder), "%s", prog);
	dirname(folder);
	snprintf(prog_path, sizeof(prog_path), "%s", prog);
	snprintf(prog_dir, sizeof(prog_dir), "%s", folder);

	/* Drives first: the memory map records which ones exist. */
	if (!drive_map(2, drive_c ? drive_c : folder)) {
		fprintf(stderr, "gemrun: cannot use %s as drive C:\n",
			drive_c ? drive_c : folder);
		return 1;
	}
	for (int i = 0; i < nmaps; i++) {
		if (!drive_map(maps[i].d, maps[i].dir)) {
			fprintf(stderr, "gemrun: cannot use %s as drive %c:\n",
				maps[i].dir, 'A' + maps[i].d);
			return 1;
		}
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
