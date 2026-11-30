/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Atari drives and paths on top of host folders. C:\FOO\BAR.TXT becomes
 * <folder mapped to C>/foo/bar.txt, matching each name without regard to
 * case, so programs that shout in capitals find files saved in lower case.
 */
#define _GNU_SOURCE
#include "tos.h"
#include "machine.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static char *drive_root[MAX_DRIVES];
static char drive_cwd[MAX_DRIVES][PATH_MAX]; /* "" or "\FOO\BAR" */
static int cur_drive = 2;

bool drive_map(int d, const char *host_dir)
{
	char real[PATH_MAX];
	if (d < 0 || d >= MAX_DRIVES || !realpath(host_dir, real))
		return false;
	struct stat st;
	if (stat(real, &st) != 0 || !S_ISDIR(st.st_mode))
		return false;
	free(drive_root[d]);
	drive_root[d] = strdup(real);
	drive_cwd[d][0] = 0;
	return true;
}

void drive_set_default(int d)
{
	if (d >= 0 && d < MAX_DRIVES && drive_root[d])
		cur_drive = d;
}

int drive_default(void)
{
	return cur_drive;
}

const char *drive_host(int d)
{
	return d >= 0 && d < MAX_DRIVES ? drive_root[d] : NULL;
}

uint32_t drive_bits(void)
{
	uint32_t b = 0;
	for (int d = 0; d < MAX_DRIVES; d++)
		if (drive_root[d])
			b |= 1u << d;
	return b;
}

/* Find `name` in host directory `dir`, exact first, then ignoring case. */
static bool find_ci(const char *dir, const char *name, char *out, size_t size)
{
	char try[PATH_MAX];
	struct stat st;
	snprintf(try, sizeof(try), "%s/%s", dir, name);
	if (lstat(try, &st) == 0) {
		snprintf(out, size, "%s", name);
		return true;
	}
	DIR *dp = opendir(dir);
	if (!dp)
		return false;
	struct dirent *de;
	bool found = false;
	while ((de = readdir(dp))) {
		if (strcasecmp(de->d_name, name) == 0) {
			snprintf(out, size, "%s", de->d_name);
			found = true;
			break;
		}
	}
	closedir(dp);
	return found;
}

/* Split an Atari path into a drive and a normalised absolute path
 * ("\A\B", or "" for the root) without touching the host. */
static int normalise(const char *atari, int *drive, char *abs, int size)
{
	int d = cur_drive;
	const char *p = atari;
	if (p[0] && p[1] == ':') {
		d = toupper((unsigned char)p[0]) - 'A';
		p += 2;
	}
	if (d < 0 || d >= MAX_DRIVES || !drive_root[d])
		return EDRIVE;

	char buf[PATH_MAX];
	if (*p == '\\' || *p == '/')
		buf[0] = 0;
	else
		snprintf(buf, sizeof(buf), "%s", drive_cwd[d]);

	/* Walk the components, applying . and .. */
	while (*p) {
		while (*p == '\\' || *p == '/')
			p++;
		if (!*p)
			break;
		const char *e = p;
		while (*e && *e != '\\' && *e != '/')
			e++;
		int len = (int)(e - p);
		if (len == 1 && p[0] == '.') {
			/* stay */
		} else if (len == 2 && p[0] == '.' && p[1] == '.') {
			char *slash = strrchr(buf, '\\');
			if (slash)
				*slash = 0;
		} else {
			size_t bl = strlen(buf);
			if (bl + 1 + (size_t)len + 1 >= sizeof(buf))
				return E_RANGE;
			buf[bl] = '\\';
			memcpy(buf + bl + 1, p, (size_t)len);
			buf[bl + 1 + len] = 0;
		}
		p = e;
	}
	*drive = d;
	if ((int)strlen(buf) >= size)
		return E_RANGE;
	strcpy(abs, buf);
	return 0;
}

int path_to_host(const char *atari, char *host, int size, bool must_exist)
{
	int d;
	char abs[PATH_MAX];
	int r = normalise(atari, &d, abs, sizeof(abs));
	if (r)
		return r;

	char cur[PATH_MAX];
	snprintf(cur, sizeof(cur), "%s", drive_root[d]);
	char *p = abs;
	while (*p) {
		p++; /* skip '\' */
		char *e = strchr(p, '\\');
		bool last = !e;
		char comp[NAME_MAX + 1];
		size_t len = last ? strlen(p) : (size_t)(e - p);
		if (len > NAME_MAX)
			return last ? EFILNF : EPTHNF;
		memcpy(comp, p, len);
		comp[len] = 0;

		char found[NAME_MAX + 1];
		if (find_ci(cur, comp, found, sizeof(found))) {
			size_t cl = strlen(cur);
			if (cl + 1 + strlen(found) >= sizeof(cur))
				return E_RANGE;
			snprintf(cur + cl, sizeof(cur) - cl, "/%s", found);
		} else if (last && !must_exist) {
			size_t cl = strlen(cur);
			if (cl + 1 + len >= sizeof(cur))
				return E_RANGE;
			snprintf(cur + cl, sizeof(cur) - cl, "/%s", comp);
		} else {
			return last ? EFILNF : EPTHNF;
		}
		if (!last) {
			struct stat st;
			if (stat(cur, &st) != 0 || !S_ISDIR(st.st_mode))
				return EPTHNF;
		}
		p += len;
	}
	if ((int)strlen(cur) >= size)
		return E_RANGE;
	strcpy(host, cur);
	return 0;
}

bool path_from_host(const char *host, char *atari, int size)
{
	char real[PATH_MAX];
	if (!realpath(host, real))
		return false;
	int best = -1;
	size_t best_len = 0;
	/* The deepest drive root wins; on a tie, C: first, as on a hard disk. */
	for (int i = 0; i < MAX_DRIVES; i++) {
		int d = (i + 2) % MAX_DRIVES;
		if (!drive_root[d])
			continue;
		size_t l = strlen(drive_root[d]);
		if (strncmp(real, drive_root[d], l) == 0 &&
				(real[l] == '/' || real[l] == 0 || l == 1) &&
				(best < 0 || l > best_len)) {
			best = d;
			best_len = l;
		}
	}
	if (best < 0)
		return false;
	const char *rest = real + (best_len == 1 ? 0 : best_len);
	int n = snprintf(atari, (size_t)size, "%c:%s", 'A' + best,
		*rest ? rest : "\\");
	if (n >= size)
		return false;
	for (char *c = atari; *c; c++)
		if (*c == '/')
			*c = '\\';
	return true;
}

int32_t dgetpath(char *out, int size, int drive)
{
	int d = drive == 0 ? cur_drive : drive - 1;
	if (d < 0 || d >= MAX_DRIVES || !drive_root[d])
		return EDRIVE;
	snprintf(out, (size_t)size, "%s", drive_cwd[d]);
	return 0;
}

int32_t dsetpath(const char *atari)
{
	int d;
	char abs[PATH_MAX], host[PATH_MAX];
	int r = normalise(atari, &d, abs, sizeof(abs));
	if (r)
		return r;
	char full[PATH_MAX + 4];
	snprintf(full, sizeof(full), "%c:%s", 'A' + d, abs[0] ? abs : "\\");
	r = path_to_host(full, host, sizeof(host), true);
	if (r)
		return EPTHNF;
	struct stat st;
	if (stat(host, &st) != 0 || !S_ISDIR(st.st_mode))
		return EPTHNF;
	snprintf(drive_cwd[d], sizeof(drive_cwd[d]), "%s", abs);
	return 0;
}

/* ---- Fsfirst / Fsnext ---- */

#define DTA_MAGIC  0x47520000u /* "GR" + search slot */
#define SEARCHES   32

struct found {
	char name[14];
	uint8_t attr;
	uint16_t time, date;
	uint32_t size;
};

static struct search {
	struct found *items;
	int count, next;
} searches[SEARCHES];
static int search_rr;

bool tos_fits_83(const char *n)
{
	const char *dot = strchr(n, '.');
	size_t base = dot ? (size_t)(dot - n) : strlen(n);
	if (base == 0 || base > 8)
		return false;
	if (dot && (strchr(dot + 1, '.') || strlen(dot + 1) > 3))
		return false;
	for (const char *c = n; *c; c++)
		if ((unsigned char)*c < 0x21 || (unsigned char)*c > 0x7E ||
				strchr("*?\\/:", *c))
			return false;
	return true;
}

/* TOS wildcards: '*' eats the rest of the name or extension, '?' one
 * character; "*.*" matches names with or without an extension. */
static bool match_part(const char *pat, size_t pl, const char *s, size_t sl)
{
	size_t i = 0, j = 0;
	for (; i < pl; i++) {
		if (pat[i] == '*')
			return true;
		if (pat[i] == '?') {
			if (j < sl)
				j++;
			continue;
		}
		if (j >= sl || toupper((unsigned char)pat[i]) != toupper((unsigned char)s[j]))
			return false;
		j++;
	}
	return j == sl;
}

bool tos_wild_match(const char *pat, const char *name)
{
	const char *pd = strchr(pat, '.');
	const char *nd = strchr(name, '.');
	size_t pbl = pd ? (size_t)(pd - pat) : strlen(pat);
	size_t nbl = nd ? (size_t)(nd - name) : strlen(name);
	if (!match_part(pat, pbl, name, nbl))
		return false;
	const char *pe = pd ? pd + 1 : "";
	const char *ne = nd ? nd + 1 : "";
	if (!pd)
		return *ne == 0 || (pbl && pat[pbl - 1] == '*');
	return match_part(pe, strlen(pe), ne, strlen(ne));
}

static void dos_time(time_t t, uint16_t *time_out, uint16_t *date_out)
{
	struct tm tm;
	localtime_r(&t, &tm);
	int y = tm.tm_year + 1900 - 1980;
	if (y < 0)
		y = 0;
	*time_out = (uint16_t)(tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2);
	*date_out = (uint16_t)(y << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday);
}

void host_dos_time(time_t t, uint16_t *time_out, uint16_t *date_out)
{
	dos_time(t, time_out, date_out);
}

static int cmp_found(const void *a, const void *b)
{
	return strcmp(((const struct found *)a)->name, ((const struct found *)b)->name);
}

static void fill_dta(uint32_t dta, const struct found *f)
{
	mem_w8(dta + 21, f->attr);
	mem_w16(dta + 22, f->time);
	mem_w16(dta + 24, f->date);
	mem_w32(dta + 26, f->size);
	for (int i = 0; i < 14; i++)
		mem_w8(dta + 30 + (uint32_t)i, (uint8_t)f->name[i]);
}

int32_t fsfirst(uint32_t dta, const char *spec, uint16_t attr)
{
	/* Split into folder and pattern. */
	char dir[PATH_MAX], host[PATH_MAX];
	const char *pat;
	const char *bs = strrchr(spec, '\\');
	const char *colon = strchr(spec, ':');
	if (bs) {
		size_t l = (size_t)(bs - spec);
		if (l == 0 || (colon && bs == colon + 1))
			l++; /* keep the root's backslash */
		if (l >= sizeof(dir))
			return E_RANGE;
		memcpy(dir, spec, l);
		dir[l] = 0;
		pat = bs + 1;
	} else if (colon) {
		snprintf(dir, sizeof(dir), "%.2s", spec);
		pat = colon + 1;
	} else {
		strcpy(dir, ".");
		pat = spec;
	}
	if (!*pat)
		pat = "*.*";

	int r = path_to_host(dir, host, sizeof(host), true);
	if (r)
		return EPTHNF;

	struct search *s = &searches[search_rr];
	int slot = search_rr;
	search_rr = (search_rr + 1) % SEARCHES;
	free(s->items);
	s->items = NULL;
	s->count = s->next = 0;

	if (attr == 0x08) {
		/* Volume label only. */
		s->items = calloc(1, sizeof(struct found));
		int d;
		char abs[PATH_MAX];
		if (normalise(dir, &d, abs, sizeof(abs)) == 0)
			snprintf(s->items[0].name, 14, "DRIVE_%c", 'A' + d);
		s->items[0].attr = 0x08;
		s->count = 1;
	} else {
		DIR *dp = opendir(host);
		if (!dp)
			return EPTHNF;
		int cap = 0;
		struct dirent *de;
		char abs[PATH_MAX];
		int d;
		bool is_root = normalise(dir, &d, abs, sizeof(abs)) == 0 && !abs[0];
		while ((de = readdir(dp))) {
			const char *n = de->d_name;
			bool dots = strcmp(n, ".") == 0 || strcmp(n, "..") == 0;
			if (dots && (is_root || !(attr & 0x10)))
				continue;
			if (!dots && !tos_fits_83(n))
				continue;
			if (!dots && !tos_wild_match(pat, n))
				continue;
			if (dots && !tos_wild_match(pat, n) && strcmp(pat, "*.*") != 0)
				continue;
			char p[PATH_MAX + NAME_MAX + 2];
			snprintf(p, sizeof(p), "%s/%s", host, n);
			struct stat st;
			if (stat(p, &st) != 0)
				continue;
			uint8_t a = 0;
			if (S_ISDIR(st.st_mode))
				a |= 0x10;
			if (access(p, W_OK) != 0)
				a |= 0x01;
			if (n[0] == '.' && !dots)
				a |= 0x02;
			/* Folders and hidden files only when asked for. */
			if ((a & 0x10) && !(attr & 0x10))
				continue;
			if ((a & 0x02) && !(attr & 0x02))
				continue;
			if (s->count == cap) {
				cap = cap ? cap * 2 : 32;
				s->items = realloc(s->items, (size_t)cap * sizeof(struct found));
			}
			struct found *f = &s->items[s->count++];
			memset(f, 0, sizeof(*f));
			snprintf(f->name, sizeof(f->name), "%s", n);
			for (char *c = f->name; *c; c++)
				*c = (char)toupper((unsigned char)*c);
			f->attr = a;
			f->size = S_ISDIR(st.st_mode) ? 0 : (uint32_t)st.st_size;
			dos_time(st.st_mtime, &f->time, &f->date);
		}
		closedir(dp);
		if (s->count > 1)
			qsort(s->items, (size_t)s->count, sizeof(struct found), cmp_found);
	}

	mem_w32(dta, DTA_MAGIC | (uint32_t)slot);
	return fsnext(dta);
}

int32_t fsnext(uint32_t dta)
{
	uint32_t tag = mem_r32(dta);
	if ((tag & 0xFFFF0000u) != DTA_MAGIC || (tag & 0xFFFF) >= SEARCHES)
		return ENMFIL;
	struct search *s = &searches[tag & 0xFFFF];
	if (s->next >= s->count)
		return s->count == 0 ? EFILNF : ENMFIL;
	fill_dta(dta, &s->items[s->next++]);
	return 0;
}
