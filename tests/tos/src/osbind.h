/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Just enough TOS bindings for the gemrun tests. TOS wants 16-bit words on
 * the stack where gcc would push 32-bit ints, so each shape of call has
 * its own little piece of assembly.
 */
#ifndef OSBIND_H
#define OSBIND_H

#define CLOB "d1", "d2", "a0", "a1", "a2", "memory", "cc"

#define TRAP_W(t, n) ({ register long _r __asm__("d0"); \
	__asm__ volatile("move.w %1,-(%%sp)\n\ttrap #" #t "\n\taddq.l #2,%%sp" \
		: "=r"(_r) : "i"(n) : CLOB); _r; })
#define TRAP_WW(t, n, a) ({ register long _r __asm__("d0"); \
	short _a = (short)(a); \
	__asm__ volatile("move.w %2,-(%%sp)\n\tmove.w %1,-(%%sp)\n\ttrap #" #t \
		"\n\taddq.l #4,%%sp" : "=r"(_r) : "i"(n), "r"(_a) : CLOB); _r; })
#define TRAP_WWW(t, n, a, b) ({ register long _r __asm__("d0"); \
	short _a = (short)(a), _b = (short)(b); \
	__asm__ volatile("move.w %3,-(%%sp)\n\tmove.w %2,-(%%sp)\n\tmove.w %1,-(%%sp)\n\t" \
		"trap #" #t "\n\taddq.l #6,%%sp" \
		: "=r"(_r) : "i"(n), "r"(_a), "r"(_b) : CLOB); _r; })
#define TRAP_WL(t, n, a) ({ register long _r __asm__("d0"); \
	long _a = (long)(a); \
	__asm__ volatile("move.l %2,-(%%sp)\n\tmove.w %1,-(%%sp)\n\ttrap #" #t \
		"\n\taddq.l #6,%%sp" : "=r"(_r) : "i"(n), "r"(_a) : CLOB); _r; })
#define TRAP_WLW(t, n, a, b) ({ register long _r __asm__("d0"); \
	long _a = (long)(a); short _b = (short)(b); \
	__asm__ volatile("move.w %3,-(%%sp)\n\tmove.l %2,-(%%sp)\n\tmove.w %1,-(%%sp)\n\t" \
		"trap #" #t "\n\taddq.l #8,%%sp" \
		: "=r"(_r) : "i"(n), "r"(_a), "r"(_b) : CLOB); _r; })
#define TRAP_WWLL(t, n, a, b, c) ({ register long _r __asm__("d0"); \
	short _a = (short)(a); long _b = (long)(b), _c = (long)(c); \
	__asm__ volatile("move.l %4,-(%%sp)\n\tmove.l %3,-(%%sp)\n\tmove.w %2,-(%%sp)\n\t" \
		"move.w %1,-(%%sp)\n\ttrap #" #t "\n\tlea 12(%%sp),%%sp" \
		: "=r"(_r) : "i"(n), "r"(_a), "r"(_b), "r"(_c) : CLOB); _r; })
#define TRAP_WLWW(t, n, a, b, c) ({ register long _r __asm__("d0"); \
	long _a = (long)(a); short _b = (short)(b), _c = (short)(c); \
	__asm__ volatile("move.w %4,-(%%sp)\n\tmove.w %3,-(%%sp)\n\tmove.l %2,-(%%sp)\n\t" \
		"move.w %1,-(%%sp)\n\ttrap #" #t "\n\tlea 10(%%sp),%%sp" \
		: "=r"(_r) : "i"(n), "r"(_a), "r"(_b), "r"(_c) : CLOB); _r; })
#define TRAP_WWLLL(t, n, a, b, c, d) ({ register long _r __asm__("d0"); \
	short _a = (short)(a); long _b = (long)(b), _c = (long)(c), _d = (long)(d); \
	__asm__ volatile("move.l %5,-(%%sp)\n\tmove.l %4,-(%%sp)\n\tmove.l %3,-(%%sp)\n\t" \
		"move.w %2,-(%%sp)\n\tmove.w %1,-(%%sp)\n\ttrap #" #t "\n\tlea 16(%%sp),%%sp" \
		: "=r"(_r) : "i"(n), "r"(_a), "r"(_b), "r"(_c), "r"(_d) : CLOB); _r; })

#define Cconin()            TRAP_W(1, 0x01)
#define Cconout(c)          TRAP_WW(1, 0x02, c)
#define Cconws(s)           TRAP_WL(1, 0x09, s)
#define Cconrs(b)           TRAP_WL(1, 0x0A, b)
#define Dgetdrv()           TRAP_W(1, 0x19)
#define Fsetdta(d)          TRAP_WL(1, 0x1A, d)
#define Super(s)            TRAP_WL(1, 0x20, s)
#define Tgetdate()          TRAP_W(1, 0x2A)
#define Sversion()          TRAP_W(1, 0x30)
#define Dcreate(p)          TRAP_WL(1, 0x39, p)
#define Ddelete(p)          TRAP_WL(1, 0x3A, p)
#define Dsetpath(p)         TRAP_WL(1, 0x3B, p)
#define Fcreate(p, a)       TRAP_WLW(1, 0x3C, p, a)
#define Fopen(p, m)         TRAP_WLW(1, 0x3D, p, m)
#define Fclose(h)           TRAP_WW(1, 0x3E, h)
#define Fread(h, n, b)      TRAP_WWLL(1, 0x3F, h, n, b)
#define Fwrite(h, n, b)     TRAP_WWLL(1, 0x40, h, n, b)
#define Fdelete(p)          TRAP_WL(1, 0x41, p)
#define Fseek(o, h, m)      TRAP_WLWW(1, 0x42, o, h, m)
#define Dgetpath(b, d)      TRAP_WLW(1, 0x47, b, d)
#define Malloc(n)           TRAP_WL(1, 0x48, n)
#define Mfree(p)            TRAP_WL(1, 0x49, p)
#define Pexec(m, p, t, e)   TRAP_WWLLL(1, 0x4B, m, p, t, e)
#define Pterm(c)            TRAP_WW(1, 0x4C, c)
#define Fsfirst(p, a)       TRAP_WLW(1, 0x4E, p, a)
#define Fsnext()            TRAP_W(1, 0x4F)
#define Frename(o, n)       TRAP_WWLL(1, 0x56, 0, o, n)
#define Bconstat(d)         TRAP_WW(13, 1, d)
#define Getrez()            TRAP_W(14, 4)
#define Kbdvbase()          TRAP_W(14, 34)
#define Iorec(d)            TRAP_WW(14, 14, d)
#define Supexec(f)          TRAP_WL(14, 38, f)
#define Giaccess(d, r)      TRAP_WWW(14, 28, d, r)
#define Dosound(p)          TRAP_WL(14, 32, p)
#define Logbase()           TRAP_W(14, 3)
#define TRAP_WWWWL(t, n, a, b, c, d) ({ register long _r __asm__("d0"); \
	short _a = (short)(a), _b = (short)(b), _c = (short)(c); long _d = (long)(d); \
	__asm__ volatile("move.l %5,-(%%sp)\n\tmove.w %4,-(%%sp)\n\tmove.w %3,-(%%sp)\n\t" \
		"move.w %2,-(%%sp)\n\tmove.w %1,-(%%sp)\n\ttrap #" #t "\n\tlea 12(%%sp),%%sp" \
		: "=r"(_r) : "i"(n), "r"(_a), "r"(_b), "r"(_c), "r"(_d) : CLOB); _r; })
#define Xbtimer(t, c, d, v) TRAP_WWWWL(14, 31, t, c, d, v)
#define Jdisint(n)          TRAP_WW(14, 26, n)
#define Vsync()             TRAP_W(14, 37)

#endif
