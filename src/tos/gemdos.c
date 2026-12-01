/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * GEMDOS (TRAP #1) written from the published interface: console, files,
 * folders, memory and processes, on top of Linux.
 */
#define _GNU_SOURCE
#include "tos.h"
#include "machine.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "m68k.h"

uint32_t cur_basepage;

/* ---- memory blocks ---- */

#define MAX_BLOCKS 512
static struct block { uint32_t addr, size, owner; } blocks[MAX_BLOCKS];
static int nblocks;

/* Blocks are kept sorted by address; free space is the gaps. */
static uint32_t gap_after(int i, uint32_t *start)
{
	uint32_t s = i < 0 ? MEMBOT : blocks[i].addr + blocks[i].size;
	uint32_t e = i + 1 < nblocks ? blocks[i + 1].addr : M.memtop;
	*start = s;
	return e > s ? e - s : 0;
}

uint32_t mem_largest(void)
{
	uint32_t best = 0, s;
	for (int i = -1; i < nblocks; i++) {
		uint32_t g = gap_after(i, &s);
		if (g > best)
			best = g;
	}
	return best & ~3u;
}

uint32_t mem_alloc(uint32_t size, uint32_t owner)
{
	if (size == 0 || nblocks == MAX_BLOCKS)
		return 0;
	size = (size + 3) & ~3u;
	uint32_t s;
	for (int i = -1; i < nblocks; i++) {
		if (gap_after(i, &s) >= size) {
			memmove(&blocks[i + 2], &blocks[i + 1],
				(size_t)(nblocks - i - 1) * sizeof(blocks[0]));
			blocks[i + 1] = (struct block){s, size, owner};
			nblocks++;
			return s;
		}
	}
	return 0;
}

static int find_block(uint32_t addr)
{
	for (int i = 0; i < nblocks; i++)
		if (blocks[i].addr == addr)
			return i;
	return -1;
}

int32_t mem_free_block(uint32_t addr)
{
	int i = find_block(addr);
	if (i < 0)
		return EIMBA;
	memmove(&blocks[i], &blocks[i + 1], (size_t)(nblocks - i - 1) * sizeof(blocks[0]));
	nblocks--;
	return 0;
}

int32_t mem_shrink(uint32_t addr, uint32_t size)
{
	int i = find_block(addr);
	if (i < 0)
		return EIMBA;
	size = (size + 3) & ~3u;
	if (size > blocks[i].size)
		return EGSBF;
	if (size == 0)
		return mem_free_block(addr);
	blocks[i].size = size;
	return 0;
}

void mem_free_owner(uint32_t owner)
{
	for (int i = 0; i < nblocks;) {
		if (blocks[i].owner == owner && blocks[i].addr != owner)
			mem_free_block(blocks[i].addr);
		else
			i++;
	}
}

/* ---- file handles ---- */

#define MAX_HANDLES 64
#define FIRST_USER  6
enum hkind { H_FREE, H_CON, H_AUX, H_PRN, H_FILE };
static struct handle {
	enum hkind kind;
	int fd;
	uint32_t owner;
	int refs;   /* how many slots share fd (Fdup/Fforce) */
} handles[MAX_HANDLES];

static void handles_init(void)
{
	handles[0] = (struct handle){H_CON, 0, 0, 1};
	handles[1] = (struct handle){H_CON, 1, 0, 1};
	handles[2] = (struct handle){H_AUX, 2, 0, 1};
	handles[3] = (struct handle){H_PRN, 2, 0, 1};
	handles[4] = (struct handle){H_CON, 1, 0, 1};
	handles[5] = (struct handle){H_CON, 1, 0, 1};
}

static struct handle *get_handle(int16_t h)
{
	/* Negative handles are the BIOS devices: -1 CON, -2 AUX, -3 PRN. */
	static struct handle con = {H_CON, 1, 0, 1}, aux = {H_AUX, 2, 0, 1},
		prn = {H_PRN, 2, 0, 1};
	if (h == -1) return &con;
	if (h == -2) return &aux;
	if (h == -3) return &prn;
	if (h < 0 || h >= MAX_HANDLES || handles[h].kind == H_FREE)
		return NULL;
	return &handles[h];
}

static int new_handle(int fd)
{
	for (int h = FIRST_USER; h < MAX_HANDLES; h++) {
		if (handles[h].kind == H_FREE) {
			handles[h] = (struct handle){H_FILE, fd, cur_basepage, 1};
			return h;
		}
	}
	return ENHNDL;
}

static void close_handle(int h)
{
	struct handle *hd = &handles[h];
	if (hd->kind == H_FILE) {
		bool shared = false;
		for (int i = 0; i < MAX_HANDLES; i++)
			if (i != h && handles[i].kind == H_FILE && handles[i].fd == hd->fd)
				shared = true;
		if (!shared)
			close(hd->fd);
	}
	hd->kind = H_FREE;
	if (h < FIRST_USER)
		handles_init(); /* standard handles fall back to the console */
}

static int32_t err_from_errno(int e, bool path)
{
	switch (e) {
	case ENOENT: return path ? EPTHNF : EFILNF;
	case ENOTDIR: return EPTHNF;
	case EACCES: case EPERM: case EROFS: case EEXIST: case ENOTEMPTY:
	case EISDIR: return EACCDN;
	case EMFILE: case ENFILE: return ENHNDL;
	case ENOMEM: return ENSMEM;
	default: return ERROR;
	}
}

/* ---- console calls ---- */

static void cconout(uint8_t c) { con_out(c); }

static uint32_t cconin(bool echo)
{
	uint32_t k = con_in();
	if (echo && (k & 0xFF))
		con_out((uint8_t)k);
	return k;
}

static int32_t cconrs(uint32_t buf)
{
	int max = mem_r8(buf);
	int n = 0;
	for (;;) {
		uint8_t c = (uint8_t)con_in();
		if (!M.running)
			break;
		if (c == '\r' || c == '\n')
			break;
		if (c == 8 || c == 0x7F) {
			if (n > 0) {
				n--;
				con_write((const uint8_t *)"\b \b", 3);
			}
			continue;
		}
		if (c == 3) { /* Ctrl+C ends the program, as on TOS */
			machine_exit(-32);
			break;
		}
		if (c < 0x20 || n >= max)
			continue;
		mem_w8(buf + 2 + (uint32_t)n++, c);
		con_out(c);
	}
	mem_w8(buf + 1, (uint8_t)n);
	con_out('\r'); /* TOS leaves the cursor at the start of the line */
	return n;
}

static int32_t read_console(uint32_t buf, uint32_t count)
{
	/* A line at a time, like TOS with a console handle. */
	uint32_t n = 0;
	while (n < count) {
		uint8_t c = (uint8_t)con_in();
		if (!M.running)
			break;
		if (c == '\r') {
			con_out('\r');
			con_out('\n');
			mem_w8(buf + n++, '\r');
			if (n < count)
				mem_w8(buf + n++, '\n');
			break;
		}
		if (c == 8) {
			if (n > 0) {
				n--;
				con_write((const uint8_t *)"\b \b", 3);
			}
			continue;
		}
		mem_w8(buf + n++, c);
		con_out(c);
	}
	return (int32_t)n;
}

/* ---- files ---- */

static int32_t get_path_arg(uint32_t addr, char *atari, int size)
{
	if (!addr)
		return EFILNF;
	mem_strcpy_from(atari, (size_t)size, addr);
	return 0;
}

static int32_t fopen_call(uint32_t name, int mode, bool create)
{
	char atari[PATH_MAX], host[PATH_MAX];
	get_path_arg(name, atari, sizeof(atari));
	int r = path_to_host(atari, host, sizeof(host), !create);
	if (r)
		return r == EFILNF && !create ? EFILNF : r;
	int flags;
	if (create)
		flags = O_RDWR | O_CREAT | O_TRUNC;
	else
		flags = (mode & 3) == 0 ? O_RDONLY : (mode & 3) == 1 ? O_WRONLY : O_RDWR;
	int fd = open(host, flags | O_CLOEXEC, 0644);
	if (fd < 0)
		return err_from_errno(errno, false);
	struct stat st;
	if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
		close(fd);
		return EFILNF;
	}
	int h = new_handle(fd);
	if (h < 0)
		close(fd);
	if (M.trace)
		tos_log("  %s -> %s = %d", atari, host, h);
	return h;
}

/* A transfer cut short at the end of RAM, rather than refused. */
static uint32_t clamp_to_ram(uint32_t buf, uint32_t count)
{
	buf &= 0xFFFFFF;
	if (buf >= M.ram_size)
		return count;          /* mem_ptr decides */
	return count > M.ram_size - buf ? M.ram_size - buf : count;
}

static int32_t fread_call(int16_t h, uint32_t count, uint32_t buf)
{
	struct handle *hd = get_handle(h);
	if (!hd)
		return EIHNDL;
	if (hd->kind == H_CON && hd->fd == 0)
		return read_console(buf, count);
	if (hd->kind != H_FILE)
		return 0;
	/* Programs ask for more than there is to read the whole file in one
	 * go (Fread(h, $FFFFFF, buf)): TOS reads what is left. So read no
	 * more than is left, nor past the end of memory. */
	struct stat st;
	off_t at = lseek(hd->fd, 0, SEEK_CUR);
	if (fstat(hd->fd, &st) == 0 && S_ISREG(st.st_mode) && at >= 0)
		count = st.st_size - at < (off_t)count ? (uint32_t)(st.st_size > at ? st.st_size - at : 0) : count;
	count = clamp_to_ram(buf, count);
	if (!count)
		return 0;
	uint8_t *p = mem_ptr(buf, count);
	if (!p)
		return E_RANGE;
	ssize_t n = read(hd->fd, p, count);
	return n < 0 ? err_from_errno(errno, false) : (int32_t)n;
}

static int32_t fwrite_call(int16_t h, uint32_t count, uint32_t buf)
{
	struct handle *hd = get_handle(h);
	if (!hd)
		return EIHNDL;
	count = clamp_to_ram(buf, count);
	if (!count)
		return 0;
	uint8_t *p = mem_ptr(buf, count);
	if (!p)
		return E_RANGE;
	if (hd->kind == H_CON) {
		con_write(p, count);
		return (int32_t)count;
	}
	if (hd->kind != H_FILE) {
		con_flush();
		if (write(STDERR_FILENO, p, count) < 0)
			return ERROR;
		return (int32_t)count;
	}
	ssize_t n = write(hd->fd, p, count);
	return n < 0 ? err_from_errno(errno, false) : (int32_t)n;
}

static int32_t fseek_call(int32_t off, int16_t h, int16_t mode)
{
	struct handle *hd = get_handle(h);
	if (!hd)
		return EIHNDL;
	if (hd->kind != H_FILE)
		return 0;
	int whence = mode == 0 ? SEEK_SET : mode == 1 ? SEEK_CUR : SEEK_END;
	struct stat st;
	off_t target;
	off_t curpos = lseek(hd->fd, 0, SEEK_CUR);
	fstat(hd->fd, &st);
	target = whence == SEEK_SET ? off : whence == SEEK_CUR ? curpos + off :
		st.st_size + off;
	if (target < 0 || target > st.st_size)
		return E_RANGE; /* GEMDOS will not seek past the end */
	return (int32_t)lseek(hd->fd, target, SEEK_SET);
}

static int32_t simple_path_op(uint32_t name, int op)
{
	char atari[PATH_MAX], host[PATH_MAX];
	get_path_arg(name, atari, sizeof(atari));
	int r = path_to_host(atari, host, sizeof(host), op != 'm');
	if (r)
		return r;
	int ok;
	switch (op) {
	case 'd': ok = unlink(host); break;
	case 'm': ok = mkdir(host, 0755); break;
	case 'r': ok = rmdir(host); break;
	default: return EINVFN;
	}
	return ok == 0 ? 0 : err_from_errno(errno, op != 'd');
}

static int32_t frename_call(uint32_t old, uint32_t new)
{
	char a1[PATH_MAX], a2[PATH_MAX], h1[PATH_MAX], h2[PATH_MAX];
	get_path_arg(old, a1, sizeof(a1));
	get_path_arg(new, a2, sizeof(a2));
	int r = path_to_host(a1, h1, sizeof(h1), true);
	if (r)
		return r;
	r = path_to_host(a2, h2, sizeof(h2), false);
	if (r)
		return r;
	if (access(h2, F_OK) == 0)
		return EACCDN;
	return rename(h1, h2) == 0 ? 0 : err_from_errno(errno, false);
}

static int32_t fattrib_call(uint32_t name, int16_t wflag, int16_t attr)
{
	char atari[PATH_MAX], host[PATH_MAX];
	get_path_arg(name, atari, sizeof(atari));
	int r = path_to_host(atari, host, sizeof(host), true);
	if (r)
		return r;
	struct stat st;
	if (stat(host, &st) != 0)
		return err_from_errno(errno, false);
	if (wflag) {
		mode_t m = st.st_mode & 07777;
		m = (attr & 1) ? (m & (mode_t)~0222) : (m | 0200);
		chmod(host, m);
		stat(host, &st);
	}
	int32_t a = 0;
	if (S_ISDIR(st.st_mode))
		a |= 0x10;
	if (access(host, W_OK) != 0)
		a |= 0x01;
	return a;
}

static int32_t fdatime_call(uint32_t buf, int16_t h, int16_t wflag)
{
	struct handle *hd = get_handle(h);
	if (!hd || hd->kind != H_FILE)
		return EIHNDL;
	struct stat st;
	if (fstat(hd->fd, &st) != 0)
		return ERROR;
	if (wflag) {
		uint16_t t = mem_r16(buf), d = mem_r16(buf + 2);
		struct tm tm = {0};
		tm.tm_sec = (t & 31) * 2;
		tm.tm_min = (t >> 5) & 63;
		tm.tm_hour = t >> 11;
		tm.tm_mday = d & 31;
		tm.tm_mon = ((d >> 5) & 15) - 1;
		tm.tm_year = (d >> 9) + 80;
		tm.tm_isdst = -1;
		struct timespec ts[2] = {{mktime(&tm), 0}, {mktime(&tm), 0}};
		futimens(hd->fd, ts);
		return 0;
	}
	uint16_t t, d;
	host_dos_time(st.st_mtime, &t, &d);
	mem_w16(buf, t);
	mem_w16(buf + 2, d);
	return 0;
}

static int32_t dfree_call(uint32_t buf, int16_t drive)
{
	char host[PATH_MAX], root[4] = "C:\\";
	int d = drive == 0 ? drive_default() : drive - 1;
	root[0] = (char)('A' + d);
	if (path_to_host(root, host, sizeof(host), true))
		return EDRIVE;
	struct statvfs sv;
	if (statvfs(host, &sv) != 0)
		return ERROR;
	/* Report 32 KB clusters so big disks still fit in 32 bits. */
	uint64_t cluster = 32768;
	uint64_t total = (uint64_t)sv.f_blocks * sv.f_frsize / cluster;
	uint64_t avail = (uint64_t)sv.f_bavail * sv.f_frsize / cluster;
	mem_w32(buf, (uint32_t)(avail > 0x7FFFFFFF ? 0x7FFFFFFF : avail));
	mem_w32(buf + 4, (uint32_t)(total > 0x7FFFFFFF ? 0x7FFFFFFF : total));
	mem_w32(buf + 8, 512);
	mem_w32(buf + 12, 64);
	return 0;
}

/* ---- processes ---- */

/* The CPU state of each parent waiting in Pexec for its child. */
#define MAX_DEPTH 8
static struct parent {
	uint32_t basepage;
	uint32_t dta;
	void *ctx;
} parents[MAX_DEPTH];
static int depth;
static uint32_t cur_dta;

/* A copy of the parent's environment, as TOS gives a child when Pexec
 * gets none, or a minimal one (PATH= and the end). */
static uint32_t make_env(uint32_t parent)
{
	static const char def[] = "PATH=C:\\\0\0";
	uint32_t from = parent ? mem_r32(parent + BP_ENV) : 0;
	uint32_t len = 0;
	if (from && mem_ptr(from, 2)) {
		while (len < 8192 && mem_ptr(from + len, 2) &&
				(mem_r8(from + len) || mem_r8(from + len + 1)))
			len++;
		len += 2;
		if (len > 8192)
			from = 0;
	} else {
		from = 0;
	}
	uint32_t size = from ? len : (uint32_t)sizeof(def);
	uint32_t a = mem_alloc(size, 0);
	if (a)
		for (uint32_t i = 0; i < size; i++)
			mem_w8(a + i, from ? mem_r8(from + i) : (uint8_t)def[i]);
	return a;
}

static uint32_t create_basepage(const char *cmdline, uint32_t env, uint32_t parent)
{
	/* The environment first: the basepage then takes all the memory left
	 * (and before, it left none for this, so programs got no p_env). */
	bool own_env = !env;
	if (own_env)
		env = make_env(parent);
	uint32_t size = mem_largest();
	if (size < 0x1000) {
		if (own_env && env)
			mem_free_block(env);
		return 0;
	}
	uint32_t bp = mem_alloc(size, 0);
	if (!bp) {
		if (own_env && env)
			mem_free_block(env);
		return 0;
	}
	blocks[find_block(bp)].owner = bp;
	if (own_env && env && find_block(env) >= 0)
		blocks[find_block(env)].owner = bp;
	uint8_t *p = mem_ptr(bp, BP_SIZE);
	memset(p, 0, BP_SIZE);
	mem_w32(bp + BP_LOWTPA, bp);
	mem_w32(bp + BP_HITPA, bp + size);
	mem_w32(bp + BP_TBASE, bp + BP_SIZE);
	mem_w32(bp + BP_DBASE, bp + BP_SIZE);
	mem_w32(bp + BP_BBASE, bp + BP_SIZE);
	mem_w32(bp + BP_DTA, bp + BP_CMDLIN);
	mem_w32(bp + BP_PARENT, parent);
	mem_w32(bp + BP_ENV, env);
	mem_w8(bp + BP_DEFDRV, (uint8_t)drive_default());
	size_t n = cmdline ? strlen(cmdline) : 0;
	if (n > 125) {
		tos_log("command line cut to 125 characters");
		n = 125;
	}
	mem_w8(bp + BP_CMDLIN, (uint8_t)n);
	for (size_t i = 0; i < n; i++)
		mem_w8(bp + BP_CMDLIN + 1 + (uint32_t)i, (uint8_t)cmdline[i]);
	mem_w8(bp + BP_CMDLIN + 1 + (uint32_t)n, 0);
	return bp;
}

int32_t prg_load(const char *host_path, const char *cmdline, uint32_t env,
	uint32_t parent)
{
	FILE *f = fopen(host_path, "rb");
	if (!f)
		return EFILNF;
	uint8_t hdr[28];
	if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
			hdr[0] != 0x60 || hdr[1] != 0x1A) {
		fclose(f);
		return EPLFMT;
	}
#define BE32(p) ((uint32_t)(p)[0] << 24 | (uint32_t)(p)[1] << 16 | \
		(uint32_t)(p)[2] << 8 | (p)[3])
	uint32_t tlen = BE32(hdr + 2), dlen = BE32(hdr + 6), blen = BE32(hdr + 10);
	uint32_t slen = BE32(hdr + 14), flags = BE32(hdr + 22);
	uint16_t absflag = (uint16_t)(hdr[26] << 8 | hdr[27]);

	uint32_t bp = create_basepage(cmdline, env, parent);
	if (!bp) {
		fclose(f);
		return ENSMEM;
	}
	uint32_t hitpa = mem_r32(bp + BP_HITPA);
	uint32_t tbase = bp + BP_SIZE;
	if ((uint64_t)tbase + tlen + dlen + blen > hitpa) {
		mem_free_owner(bp);
		mem_free_block(bp);
		fclose(f);
		return ENSMEM;
	}
	uint8_t *dst = mem_ptr(tbase, tlen + dlen);
	if (fread(dst, 1, tlen + dlen, f) != tlen + dlen) {
		mem_free_owner(bp);
		mem_free_block(bp);
		fclose(f);
		return EPLFMT;
	}
	/* Clear the BSS, or the whole rest of the TPA without the fast-load
	 * flag, as TOS does. */
	uint32_t clear_end = (flags & 1) ? tbase + tlen + dlen + blen : hitpa;
	memset(mem_ptr(tbase + tlen + dlen, 0), 0, clear_end - (tbase + tlen + dlen));

	if (absflag == 0) {
		fseek(f, (long)(28 + tlen + dlen + slen), SEEK_SET);
		uint8_t b4[4];
		if (fread(b4, 1, 4, f) == 4) {
			uint32_t off = BE32(b4);
			if (off) {
				uint32_t at = tbase + off;
				for (;;) {
					if (at + 4 > tbase + tlen + dlen || (at & 1)) {
						tos_log("bad relocation in %s", host_path);
						break;
					}
					mem_w32(at, mem_r32(at) + tbase);
					int c;
					do {
						c = fgetc(f);
						if (c == 1)
							at += 254;
					} while (c == 1);
					if (c <= 0)
						break;
					at += (uint32_t)c;
				}
			}
		}
	}
	fclose(f);
#undef BE32
	mem_w32(bp + BP_TLEN, tlen);
	mem_w32(bp + BP_DBASE, tbase + tlen);
	mem_w32(bp + BP_DLEN, dlen);
	mem_w32(bp + BP_BBASE, tbase + tlen + dlen);
	mem_w32(bp + BP_BLEN, blen);
	return (int32_t)bp;
}

static void close_files_of(uint32_t bp)
{
	for (int h = FIRST_USER; h < MAX_HANDLES; h++)
		if (handles[h].kind == H_FILE && handles[h].owner == bp)
			close_handle(h);
}

static void switch_to(uint32_t bp)
{
	cur_basepage = bp;
	cur_dta = mem_r32(bp + BP_DTA);
	mem_w32(0x0E04, bp); /* p_run */
}

/* Returns what the parent's Pexec gives back: the exit code. */
static int32_t terminate(int32_t code, bool keep)
{
	uint32_t bp = cur_basepage;
	if (M.trace)
		tos_log("process $%06X ends with %d", bp, code);
	close_files_of(bp);
	if (!keep) {
		machine_unhook(bp, mem_r32(bp + BP_HITPA));
		mem_free_owner(bp);
		mem_free_block(bp);
	}
	if (depth == 0) {
		machine_exit((int16_t)code);
		return code;
	}
	/* Back to the parent, inside its Pexec call. */
	struct parent *p = &parents[--depth];
	m68k_set_context(p->ctx);
	free(p->ctx);
	switch_to(p->basepage);
	cur_dta = p->dta;
	return (int16_t)code;
}

static int32_t pexec(int16_t mode, uint32_t name, uint32_t tail, uint32_t env)
{
	char cmd[130] = "";
	if (mode == 0 || mode == 3 || mode == 5 || mode == 7) {
		if (tail) {
			int len = mem_r8(tail);
			if (len > 127 || len == 127)
				len = 0; /* ARGV marker or junk */
			for (int i = 0; i < len; i++)
				cmd[i] = (char)mem_r8(tail + 1 + (uint32_t)i);
			cmd[len] = 0;
		}
	}
	uint32_t bp;
	switch (mode) {
	case 0: case 3: {
		char atari[PATH_MAX], host[PATH_MAX];
		get_path_arg(name, atari, sizeof(atari));
		int r = path_to_host(atari, host, sizeof(host), true);
		if (r)
			return r;
		int32_t b = prg_load(host, cmd, env, cur_basepage);
		if (b < 0)
			return b;
		bp = (uint32_t)b;
		if (mode == 3)
			return (int32_t)bp;
		break;
	}
	case 5: case 7:
		bp = create_basepage(cmd, env, cur_basepage);
		return bp ? (int32_t)bp : ENSMEM;
	case 4: case 6:
		bp = tail;
		break;
	default:
		return EINVFN;
	}
	if (depth == MAX_DEPTH)
		return ENSMEM;
	/* Remember where the parent is, then start the child. */
	struct parent *p = &parents[depth++];
	p->basepage = cur_basepage;
	p->dta = cur_dta;
	p->ctx = malloc(m68k_context_size());
	m68k_get_context(p->ctx);
	m68k_set_reg(M68K_REG_D0, 0);
	switch_to(bp);
	machine_start_child(bp);
	return 0; /* D0 of the child's first instruction; ignored */
}

static int32_t super_call(uint32_t stack)
{
	uint32_t ssp = m68k_get_reg(NULL, M68K_REG_A7);
	uint32_t fsize = frame_size();
	uint16_t sr = mem_r16(ssp);
	uint32_t pc = mem_r32(ssp + 2);
	bool super = sr & 0x2000;
	if (stack == 1)
		return super ? -1 : 0;
	if (!super) {
		/* Into supervisor mode, on the caller's own stack. */
		uint32_t usp = m68k_get_reg(NULL, M68K_REG_USP);
		uint32_t old = ssp + fsize;
		uint32_t nsp = (stack ? stack : usp) - fsize;
		mem_w16(nsp, sr | 0x2000);
		mem_w32(nsp + 2, pc);
		if (fsize == 8)
			mem_w16(nsp + 6, 0);
		m68k_set_reg(M68K_REG_A7, nsp);
		return (int32_t)old;
	}
	/* Back to user mode: the caller's stack becomes the user stack. */
	uint32_t caller = ssp + fsize;
	uint32_t nsp = stack - fsize;
	mem_w16(nsp, sr & ~0x2000);
	mem_w32(nsp + 2, pc);
	if (fsize == 8)
		mem_w16(nsp + 6, 0);
	m68k_set_reg(M68K_REG_USP, caller);
	m68k_set_reg(M68K_REG_A7, nsp);
	return 0;
}

static int32_t tgetdate(void)
{
	time_t t = time(NULL);
	uint16_t tm, d;
	host_dos_time(t, &tm, &d);
	return d;
}

static int32_t tgettime(void)
{
	time_t t = time(NULL);
	uint16_t tm, d;
	host_dos_time(t, &tm, &d);
	return tm;
}

void gemdos_init(void)
{
	nblocks = 0;
	depth = 0;
	handles_init();
	for (int h = FIRST_USER; h < MAX_HANDLES; h++)
		handles[h].kind = H_FREE;
}

void gemdos_start(uint32_t bp)
{
	switch_to(bp);
}

static const char *gemdos_name(int fn)
{
	static const struct { int n; const char *s; } names[] = {
		{0x00, "Pterm0"}, {0x01, "Cconin"}, {0x02, "Cconout"},
		{0x03, "Cauxin"}, {0x04, "Cauxout"}, {0x05, "Cprnout"},
		{0x06, "Crawio"}, {0x07, "Crawcin"}, {0x08, "Cnecin"},
		{0x09, "Cconws"}, {0x0A, "Cconrs"}, {0x0B, "Cconis"},
		{0x0E, "Dsetdrv"}, {0x10, "Cconos"}, {0x11, "Cprnos"},
		{0x12, "Cauxis"}, {0x13, "Cauxos"}, {0x19, "Dgetdrv"},
		{0x1A, "Fsetdta"}, {0x20, "Super"}, {0x2A, "Tgetdate"},
		{0x2B, "Tsetdate"}, {0x2C, "Tgettime"}, {0x2D, "Tsettime"},
		{0x2F, "Fgetdta"}, {0x30, "Sversion"}, {0x31, "Ptermres"},
		{0x36, "Dfree"}, {0x39, "Dcreate"}, {0x3A, "Ddelete"},
		{0x3B, "Dsetpath"}, {0x3C, "Fcreate"}, {0x3D, "Fopen"},
		{0x3E, "Fclose"}, {0x3F, "Fread"}, {0x40, "Fwrite"},
		{0x41, "Fdelete"}, {0x42, "Fseek"}, {0x43, "Fattrib"},
		{0x44, "Mxalloc"}, {0x45, "Fdup"}, {0x46, "Fforce"},
		{0x47, "Dgetpath"}, {0x48, "Malloc"}, {0x49, "Mfree"},
		{0x4A, "Mshrink"}, {0x4B, "Pexec"}, {0x4C, "Pterm"},
		{0x4E, "Fsfirst"}, {0x4F, "Fsnext"}, {0x56, "Frename"},
		{0x57, "Fdatime"},
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (names[i].n == fn)
			return names[i].s;
	return "?";
}

static int32_t gemdos_do(void);

/* With -t, each call with its argument words and what it gave back, so a
 * program's own reckoning (buffer sizes and so on) can be followed. */
int32_t gemdos_call(void)
{
	int fn = arg_w(0);
	history_at("gemdos", fn);
	if (!M.trace)
		return gemdos_do();
	char args[64] = "";
	for (int i = 1; i <= 6; i++)
		snprintf(args + strlen(args), sizeof(args) - strlen(args), " %04X", arg_w(2 * i));
	tos_log("GEMDOS $%02X %s:%s", fn, gemdos_name(fn), args);
	int32_t r = gemdos_do();
	tos_log("  -> $%08X (%d)", (uint32_t)r, r);
	return r;
}

static int32_t gemdos_do(void)
{
	int fn = arg_w(0);
	char buf[PATH_MAX];

	switch (fn) {
	case 0x00: return terminate(0, false);
	case 0x01: return (int32_t)cconin(true);
	case 0x02: cconout((uint8_t)arg_w(2)); return 0;
	case 0x03: return 0;                       /* Cauxin: nothing there */
	case 0x04: case 0x05: return -1;           /* Cauxout, Cprnout */
	case 0x06: {                               /* Crawio */
		uint16_t w = arg_w(2);
		if (w == 0xFF)
			return con_in_ready() ? (int32_t)con_in() : 0;
		con_out((uint8_t)w);
		return 0;
	}
	case 0x07: case 0x08: return (int32_t)cconin(false);
	case 0x09: {                               /* Cconws */
		uint32_t s = arg_l(2);
		uint8_t c;
		int32_t n = 0;
		while ((c = mem_r8(s++)) != 0) {
			con_out(c);
			n++;
		}
		return n;
	}
	case 0x0A: return cconrs(arg_l(2));
	case 0x0B: return con_in_ready() ? -1 : 0;
	case 0x0E:                                 /* Dsetdrv */
		drive_set_default(arg_w(2));
		return (int32_t)drive_bits();
	case 0x10: return -1;                      /* Cconos */
	case 0x11: case 0x12: case 0x13: return 0;
	case 0x19: return drive_default();
	case 0x1A: cur_dta = arg_l(2); return 0;   /* Fsetdta */
	case 0x20: return super_call(arg_l(2));
	case 0x2A: return tgetdate();
	case 0x2B: case 0x2D: return 0;            /* setting the clock: no */
	case 0x2C: return tgettime();
	case 0x2F: return (int32_t)cur_dta;
	case 0x30: return 0x2000;                  /* GEMDOS 0.20, as TOS 2.06 */
	case 0x31: {                               /* Ptermres */
		uint32_t keep = arg_l(2);
		mem_shrink(cur_basepage, keep);
		return terminate((int16_t)arg_w(6), true);
	}
	case 0x36: return dfree_call(arg_l(2), (int16_t)arg_w(6));
	case 0x39: return simple_path_op(arg_l(2), 'm');
	case 0x3A: return simple_path_op(arg_l(2), 'r');
	case 0x3B:
		mem_strcpy_from(buf, sizeof(buf), arg_l(2));
		return dsetpath(buf);
	case 0x3C: return fopen_call(arg_l(2), 2, true);
	case 0x3D: return fopen_call(arg_l(2), arg_w(6), false);
	case 0x3E: {
		int16_t h = (int16_t)arg_w(2);
		if (!get_handle(h) || h < 0)
			return EIHNDL;
		close_handle(h);
		return 0;
	}
	case 0x3F: return fread_call((int16_t)arg_w(2), arg_l(4), arg_l(8));
	case 0x40: return fwrite_call((int16_t)arg_w(2), arg_l(4), arg_l(8));
	case 0x41: return simple_path_op(arg_l(2), 'd');
	case 0x42: return fseek_call((int32_t)arg_l(2), (int16_t)arg_w(6),
		(int16_t)arg_w(8));
	case 0x43: return fattrib_call(arg_l(2), (int16_t)arg_w(6), (int16_t)arg_w(8));
	case 0x44:                                 /* Mxalloc: ST RAM is all */
	case 0x48: {                               /* Malloc */
		int32_t n = (int32_t)arg_l(2);
		if (n == -1)
			return (int32_t)mem_largest();
		return (int32_t)mem_alloc((uint32_t)n, cur_basepage);
	}
	case 0x45: {                               /* Fdup */
		int16_t s = (int16_t)arg_w(2);
		if (s < 0 || s >= FIRST_USER)
			return EIHNDL;
		for (int h = FIRST_USER; h < MAX_HANDLES; h++) {
			if (handles[h].kind == H_FREE) {
				handles[h] = handles[s];
				handles[h].owner = cur_basepage;
				if (handles[h].kind == H_FILE)
					handles[h].fd = dup(handles[s].fd);
				return h;
			}
		}
		return ENHNDL;
	}
	case 0x46: {                               /* Fforce */
		int16_t s = (int16_t)arg_w(2), h = (int16_t)arg_w(4);
		struct handle *nh = get_handle(h);
		if (s < 0 || s >= FIRST_USER || !nh)
			return EIHNDL;
		handles[s] = *nh;
		return 0;
	}
	case 0x47: {                               /* Dgetpath */
		int32_t r = dgetpath(buf, sizeof(buf), (int16_t)arg_w(6));
		if (r)
			return r;
		uint32_t out = arg_l(2);
		for (size_t i = 0; i <= strlen(buf); i++)
			mem_w8(out + (uint32_t)i, (uint8_t)buf[i]);
		return 0;
	}
	case 0x49: return mem_free_block(arg_l(2));
	case 0x4A: return mem_shrink(arg_l(4), arg_l(8));
	case 0x4B: return pexec((int16_t)arg_w(2), arg_l(4), arg_l(8), arg_l(12));
	case 0x4C: return terminate((int16_t)arg_w(2), false);
	case 0x4E:
		mem_strcpy_from(buf, sizeof(buf), arg_l(2));
		return fsfirst(cur_dta, buf, arg_w(6));
	case 0x4F: return fsnext(cur_dta);
	case 0x56: return frename_call(arg_l(4), arg_l(8));
	case 0x57: return fdatime_call(arg_l(2), (int16_t)arg_w(6), (int16_t)arg_w(8));
	case 0x33: /* not in TOS; programs probe for MiNT and MagiC calls */
	case 0x7F:
		return EINVFN;
	default:
		tos_log("GEMDOS function $%02X is not supported yet", fn);
		return EINVFN;
	}
}
