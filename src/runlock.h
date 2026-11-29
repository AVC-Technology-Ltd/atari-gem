/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * One copy of each Atari program at a time. gemrun -w holds a lock named
 * after the program's path while it runs; GEM Desktop checks it before
 * starting the program again, so a double-click on a program that is
 * already open (or stuck) does not start a second copy.
 */
#ifndef GEM_RUNLOCK_H
#define GEM_RUNLOCK_H

#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <unistd.h>

static inline void runlock_path(const char *program, char *out, size_t size)
{
	uint64_t h = 1469598103934665603ull;     /* FNV-1a */
	for (const unsigned char *p = (const unsigned char *)program; *p; p++)
		h = (h ^ *p) * 1099511628211ull;
	const char *dir = getenv("XDG_RUNTIME_DIR");
	if (!dir || !*dir || access(dir, W_OK) != 0)
		dir = "/tmp";
	snprintf(out, size, "%s/gemrun-%016llx.lock", dir, (unsigned long long)h);
}

/* Take the lock for a program (its real path). Returns the open file that
 * holds it, or -1 if another copy has it. Keep the file open to keep it. */
static inline int runlock_take(const char *program)
{
	char path[4200];
	runlock_path(program, path, sizeof(path));
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0)
		return -2;      /* cannot tell: let it run */
	if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* Is a copy of this program running? */
static inline bool runlock_held(const char *program)
{
	int fd = runlock_take(program);
	if (fd >= 0)
		close(fd);
	return fd == -1;
}

#endif
