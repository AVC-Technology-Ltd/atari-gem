/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include "machine.h"
#include "tos.h"

#include <stdarg.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
#include <string.h>
#include <time.h>

#include "m68k.h"

struct machine M;
static int cpu_type = M68K_CPU_TYPE_68000;

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

uint64_t machine_now_ms(void)
{
	return now_ms();
}

/* The time a sound register write counts as made at: while a timer's
 * interrupt runs, the time it was due, so samples played from it keep
 * their spacing however late the host got to them. */
static uint64_t event_us;

uint64_t machine_event_us(void)
{
	return event_us ? event_us : machine_now_us();
}

uint64_t machine_now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

/* The 68000's clock: cycles it has run, and time a TOS call waited. */
static uint64_t cycles_total;
static bool executing;

static void fold_cycles(void)
{
	int r = m68k_cycles_run();
	cycles_total += (uint64_t)(r > 0 ? r : 0);
	m68k_modify_timeslice(-r);
}

uint64_t machine_cycles(void)
{
	return cycles_total + (executing ? (uint64_t)m68k_cycles_run() : 0);
}

void machine_add_cycles(uint64_t n)
{
	cycles_total += n;
}

/* Run the 68000 for about n cycles (or up to the next line Timer B counts),
 * keeping its clock. It may be called from inside a TOS call. */
static void execute(int n)
{
	bool outer = executing;
	if (outer)
		fold_cycles();
	executing = true;
	m68k_execute(video_slice(n));
	fold_cycles();
	executing = outer;
	video_advance();
}

uint32_t machine_hz200(void)
{
	return (uint32_t)((now_ms() - M.start_ms) / 5);
}

void tos_log(const char *fmt, ...)
{
	va_list ap;
	con_flush();
	fputs("gemrun: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/* ---- memory ---- */

static void unmapped(uint32_t a, bool write)
{
	static int warned;
	if (warned < 8 || M.trace) {
		tos_log("%s unmapped address $%06X (PC $%06X)",
			write ? "write to" : "read from", a,
			m68k_get_reg(NULL, M68K_REG_PPC));
		warned++;
	}
}

uint8_t *mem_ptr(uint32_t a, uint32_t len)
{
	a &= 0xFFFFFF;
	if (a < M.ram_size && len <= M.ram_size - a)
		return M.ram + a;
	return NULL;
}

/* The keyboard ACIA: bytes from the IKBD wait here until read at
 * $FFFC02. Only filled while the program reads the keyboard itself. */
static uint8_t acia_q[64];
static int acia_head, acia_n;
static uint8_t acia_last;
static bool acia_polled;     /* the program has read $FFFC02 */

static bool raw_ikbd(void);

bool machine_ikbd_wanted(void)
{
	return raw_ikbd();
}

void machine_ikbd_key(uint8_t scan, bool down)
{
	if (!scan || scan >= 0x80 || !M.running || !machine_ikbd_wanted() ||
			acia_n == (int)sizeof(acia_q))
		return;
	acia_q[(acia_head + acia_n++) % (int)sizeof(acia_q)] = down ? scan : (uint8_t)(scan | 0x80);
	mfp_set_acia(true);
}

static uint8_t acia_read(void)
{
	acia_polled = true;
	if (acia_n) {
		acia_last = acia_q[acia_head];
		acia_head = (acia_head + 1) % (int)sizeof(acia_q);
		acia_n--;
		mfp_set_acia(acia_n > 0);
	}
	return acia_last;
}

/* Hardware registers. Most read as zero, but a few that programs poll in
 * a loop must move, or the program would wait for ever. */
static uint64_t last_io_ms;    /* when the program last read hardware */

static uint8_t io_r8(uint32_t a)
{
	M.last_io = a;
	uint64_t now = now_ms();
	last_io_ms = now;
	switch (a) {
	case 0xFFFC00:
		/* keyboard ACIA: ready to send; a byte waiting sets RDRF and IRQ */
		return acia_n ? 0x83 : 0x02;
	case 0xFFFC02:
		return acia_read();
	case 0xFFFC04:
		return 0x02;   /* MIDI ACIA: ready to send, no data */

	case 0xFF8800: case 0xFF8804: case 0xFF8808: case 0xFF880C:
		return (uint8_t)psg_read();
	default:
		if (a >= 0xFFFA00 && a < 0xFFFA30)
			return mfp_read(a, M.colour, psg_dma_active());
		if (a >= 0xFF8900 && a < 0xFF8940)
			return dma_snd_read(a);
		if (a >= 0xFF8200 && a < 0xFF8300)
			return video_read(a);
		return 0;
	}
}

uint8_t mem_r8(uint32_t a)
{
	a &= 0xFFFFFF;
	if (a < M.ram_size)
		return M.ram[a];
	if (a >= ROM_BASE && a < ROM_BASE + ROM_SIZE)
		return M.rom[a - ROM_BASE];
	if (a >= IO_BASE)
		return io_r8(a);
	if (a >= 0xFA0000)
		return 0; /* cartridge and the old TOS 1 ROM: nothing there */
	unmapped(a, false);
	return 0;
}

uint16_t mem_r16(uint32_t a)
{
	return (uint16_t)(mem_r8(a) << 8 | mem_r8(a + 1));
}

uint32_t mem_r32(uint32_t a)
{
	return (uint32_t)mem_r16(a) << 16 | mem_r16(a + 2);
}

void mem_w8(uint32_t a, uint8_t v)
{
	a &= 0xFFFFFF;
	if (a < M.ram_size) {
		M.ram[a] = v;
		if (a - M.phys < 0x10000)   /* room for STE line offsets */
			M.screen_dirty = true;
		return;
	}
	if (a >= 0xFF8900 && a < 0xFF8940) {
		dma_snd_write(a, v);        /* STE DMA sound */
		return;
	}
	if (a >= 0xFF8800 && a < 0xFF8900) {
		/* the sound chip: select a register, then write it */
		if ((a & 3) == 0)
			psg_select(v);
		else if ((a & 3) == 2)
			psg_write(v);
		return;
	}
	if (a >= 0xFFFA00 && a < 0xFFFA30) {
		mfp_write(a, v);
		return;
	}
	if (a >= 0xFF8200 && a < 0xFF8300) {
		video_write(a, v);           /* the shifter */
		return;
	}
	/* Hardware ignores most writes, and ROM all of them. That includes
	 * $FA0000-$FEFFFF, the cartridge and where TOS 1 lived: programs that
	 * patch "the ROM" there would get a bus error on a real ST, and here
	 * simply carry on. */
	if (a >= 0xFA0000)
		return;
	unmapped(a, true);
}

void mem_w16(uint32_t a, uint16_t v)
{
	mem_w8(a, (uint8_t)(v >> 8));
	mem_w8(a + 1, (uint8_t)v);
}

void mem_w32(uint32_t a, uint32_t v)
{
	mem_w16(a, (uint16_t)(v >> 16));
	mem_w16(a + 2, (uint16_t)v);
}

size_t mem_strcpy_from(char *dst, size_t size, uint32_t a)
{
	size_t i = 0;
	if (size == 0)
		return 0;
	while (i + 1 < size) {
		char c = (char)mem_r8(a + (uint32_t)i);
		if (!c)
			break;
		dst[i++] = c;
	}
	dst[i] = 0;
	return i;
}

/* Would this access give a bus error on an ST (with TOS 2.06 in ROM at
 * $E00000)? Programs probe hardware and memory this way, with their own
 * bus error handler, and a program that jumps into nowhere stops at once
 * instead of running through empty memory. */
static bool bus_error(uint32_t a, bool write)
{
	a &= 0xFFFFFF;
	if (a < M.ram_size)
		/* The first 2 KB are the supervisor's only. Only writes are
		 * stopped here: the ROM is not the real TOS, so programs that
		 * look things up in its tables (virus checkers do) can end up
		 * reading low memory, where an ST would have pointed into ROM. */
		return write && a < 0x800 &&
			!(m68k_get_reg(NULL, M68K_REG_SR) & 0x2000);
	if (a >= 0xFFFA40 && a < 0xFFFA60)
		return true;                  /* no SFP004 maths card: C libraries
		                                 probe for one, then use software */
	if (a >= IO_BASE)
		return false;                 /* hardware: lenient */
	if (a >= ROM_BASE && a < ROM_BASE + ROM_SIZE)
		return write;                 /* TOS ROM: reads only */
	if (a >= 0xFA0000 && a < 0xFC0000)
		return write;                 /* cartridge: reads only */
	return true;                      /* nothing there */
}

/* The 68000's own accesses (not TOS's, which is C here) can take a bus
 * error; the exception does not return here. */
static void check_bus(uint32_t a, uint32_t len, bool write)
{
	if (M.in_os || !M.running)
		return;
	if (bus_error(a, write) || (len > 1 && bus_error(a + len - 1, write))) {
		M.bus_error_addr = a & 0xFFFFFF;
		m68k_pulse_bus_error_at(a, write);
	}
}

/* With -t, the first program read of each system variable, Line-A
 * variable and cookie jar address is logged: what a program learns about
 * the machine without asking the OS. */
static void trace_low_read(uint32_t a, int len, uint32_t v)
{
	static uint8_t seen[(0x1A00 - 0x400) / 8];
	a &= 0xFFFFFF;
	if (!M.trace || M.in_os || !M.running || a < 0x400 || a >= 0x1A00)
		return;
	uint32_t i = a - 0x400;
	if (seen[i / 8] & (1u << (i % 8)))
		return;
	seen[i / 8] |= (uint8_t)(1u << (i % 8));
	tos_log("program read %d bytes at $%04X: $%0*X (PC $%06X)", len, a, len * 2, v,
		m68k_get_reg(NULL, M68K_REG_PPC));
}

/* Musashi's memory callbacks */
unsigned int m68k_read_memory_8(unsigned int a) { check_bus(a, 1, false); unsigned v = mem_r8(a); trace_low_read(a, 1, v); return v; }
unsigned int m68k_read_memory_16(unsigned int a) { check_bus(a, 2, false); unsigned v = mem_r16(a); trace_low_read(a, 2, v); return v; }
unsigned int m68k_read_memory_32(unsigned int a) { check_bus(a, 4, false); unsigned v = mem_r32(a); trace_low_read(a, 4, v); return v; }
/* GEMRUN_WATCH=addr[,len] (hex) logs every program write that touches
 * those bytes, with the PC, and the instructions before it when
 * GEMRUN_HISTORY is set too. */
static uint32_t watch_lo = 1, watch_hi = 0;

static void watch_setup(void)
{
	const char *w = getenv("GEMRUN_WATCH");
	unsigned a, n = 4;
	if (w && sscanf(w, "%x,%x", &a, &n) >= 1) {
		watch_lo = a & 0xFFFFFF;
		watch_hi = watch_lo + (n ? n : 1);
	}
}

static void watch_write(uint32_t a, int len, uint32_t v)
{
	a &= 0xFFFFFF;
	if (a + (uint32_t)len <= watch_lo || a >= watch_hi || M.in_os)
		return;
	tos_log("write of $%0*X to $%06X (PC $%06X)", len * 2, v, a,
		m68k_get_reg(NULL, M68K_REG_PPC));
}

void m68k_write_memory_8(unsigned int a, unsigned int v) { check_bus(a, 1, true); watch_write(a, 1, v); mem_w8(a, (uint8_t)v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { check_bus(a, 2, true); watch_write(a, 2, v); mem_w16(a, (uint16_t)v); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { check_bus(a, 4, true); watch_write(a, 4, v); mem_w32(a, v); }
unsigned int m68k_read_disassembler_8(unsigned int a) { return mem_r8(a); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return mem_r16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return mem_r32(a); }

/* ---- the fake ROM ---- */

static void rom_w16(uint32_t a, uint16_t v)
{
	M.rom[a - ROM_BASE] = (uint8_t)(v >> 8);
	M.rom[a - ROM_BASE + 1] = (uint8_t)v;
}

static void rom_w32(uint32_t a, uint32_t v)
{
	rom_w16(a, (uint16_t)(v >> 16));
	rom_w16(a + 2, (uint16_t)v);
}

/* Variables the OS header points at live in low RAM. */
#define SV_KBSHIFT   0x0E00u
#define SV_RUN       0x0E04u   /* the p_run variable: current basepage */

static void build_rom(void)
{
	memset(M.rom, 0, sizeof(M.rom));
	for (int i = 0; i < STUB_COUNT; i++) {
		rom_w16(STUB_ADDR(i), 0x4AFC);     /* ILLEGAL */
		rom_w16(STUB_ADDR(i) + 2, 0x4E73); /* RTE */
	}
	rom_w16(RTS_ADDR, 0x4E75);
	rom_w16(RTE_ADDR, 0x4E73);

	/* The keyboard interrupt, for mouse packets: call the mouse vector
	 * with a0 pointing at the packet, as the IKBD handler does. */
	static const uint16_t ikbd[] = {
		0x48E7, 0xFFFE,                      /* movem.l d0-a6,-(sp) */
		0x41F8, IKBD_PACKET,                 /* lea IKBD_PACKET.w,a0 */
		0x2278, 0x0E80,                      /* movea.l mousevec.w,a1 */
		0x4E91,                              /* jsr (a1) */
		0x4CDF, 0x7FFF,                      /* movem.l (sp)+,d0-a6 */
		0x4238, IKBD_BUSY,                   /* clr.b IKBD_BUSY.w */
		0x4E73,                              /* rte */
	};
	for (size_t i = 0; i < sizeof(ikbd) / sizeof(ikbd[0]); i++)
		rom_w16(IKBD_ROUTINE + 2u * (uint32_t)i, ikbd[i]);

	/* Timer C at $114, 50 times a second here: call etv_timer with the
	 * milliseconds since the last call, as TOS does. */
	static const uint16_t timerc[] = {
		0x48E7, 0xFFFE,                      /* movem.l d0-a6,-(sp) */
		0x3F3C, 20,                          /* move.w #20,-(sp) */
		0x2078, 0x0400,                      /* movea.l etv_timer.w,a0 */
		0x4E90,                              /* jsr (a0) */
		0x548F,                              /* addq.l #2,sp */
		0x4CDF, 0x7FFF,                      /* movem.l (sp)+,d0-a6 */
		0x4E73,                              /* rte */
	};
	for (size_t i = 0; i < sizeof(timerc) / sizeof(timerc[0]); i++)
		rom_w16(TIMERC_ROUTINE + 2u * (uint32_t)i, timerc[i]);

	/* The vertical blank at $70: unless vblsem says not to, call each
	 * routine in the VBL queue (nvbls slots at _vblqueue; 0 is empty). */
	static const uint16_t vbl[] = {
		0x5378, 0x0452,                      /*  0 subq.w #1,vblsem.w */
		0x6B28,                              /*  4 bmi.s out */
		0x48E7, 0xFFFE,                      /*  6 movem.l d0-a6,-(sp) */
		0x3E38, 0x0454,                      /* 10 move.w nvbls.w,d7 */
		0x671A,                              /* 14 beq.s done */
		0x5347,                              /* 16 subq.w #1,d7 */
		0x2A78, 0x0456,                      /* 18 movea.l _vblqueue.w,a5 */
		0x205D,                              /* 22 loop: movea.l (a5)+,a0 */
		0x2008,                              /* 24 move.l a0,d0 */
		0x670A,                              /* 26 beq.s next */
		0x48E7, 0x0104,                      /* 28 movem.l d7/a5,-(sp) */
		0x4E90,                              /* 32 jsr (a0) */
		0x4CDF, 0x2080,                      /* 34 movem.l (sp)+,d7/a5 */
		0x51CF, 0xFFEE,                      /* 38 next: dbf d7,loop */
		0x4CDF, 0x7FFF,                      /* 42 done: movem.l (sp)+,d0-a6 */
		0x5278, 0x0452,                      /* 46 out: addq.w #1,vblsem.w */
		0x4E73,                              /* 50 rte */
	};
	for (size_t i = 0; i < sizeof(vbl) / sizeof(vbl[0]); i++)
		rom_w16(VBL_ROUTINE + 2u * (uint32_t)i, vbl[i]);

	/* The keyboard ACIA's interrupt at $118: while a byte waits, hand it
	 * to ikbdsys; then end the interrupt in the MFP. */
	static const uint16_t acia[] = {
		0x48E7, 0xFFFE,                      /*  0 movem.l d0-a6,-(sp) */
		0x0838, 0x0000, 0xFC00,              /*  4 loop: btst #0,$fffc00.w */
		0x6708,                              /* 10 beq.s done */
		0x2078, KBDVECS + 32,                /* 12 movea.l ikbdsys.w,a0 */
		0x4E90,                              /* 16 jsr (a0) */
		0x60F0,                              /* 18 bra.s loop */
		0x08B8, 0x0006, 0xFA11,              /* 20 done: bclr #6,$fffa11.w */
		0x4CDF, 0x7FFF,                      /* 26 movem.l (sp)+,d0-a6 */
		0x4E73,                              /* 30 rte */
	};
	for (size_t i = 0; i < sizeof(acia) / sizeof(acia[0]); i++)
		rom_w16(ACIA_ROUTINE + 2u * (uint32_t)i, acia[i]);
	/* ikbdsys: take the byte. Bconin gets keys its own way. */
	rom_w16(IKBDSYS_ROUTINE, 0x1038);        /* move.b $fffc02.w,d0 */
	rom_w16(IKBDSYS_ROUTINE + 2, 0xFC02);
	rom_w16(IKBDSYS_ROUTINE + 4, 0x4E75);    /* rts */

	/* etv_critic: give the error code back, so the call fails. */
	static const uint16_t critic[] = {
		0x302F, 0x0004,                      /* move.w 4(sp),d0 */
		0x48C0,                              /* ext.l d0 */
		0x4E75,                              /* rts */
	};
	for (size_t i = 0; i < sizeof(critic) / sizeof(critic[0]); i++)
		rom_w16(CRITIC_ROUTINE + 2u * (uint32_t)i, critic[i]);

	/* OS header, as found at _sysbase. Claims TOS 2.06, which is what
	 * most late ST software expects; the date is gemrun's own. */
	uint32_t h = ROM_BASE;
	rom_w16(h + 0x00, 0x6000);            /* os_entry: BRA.W */
	rom_w16(h + 0x02, 0x0206);            /* os_version */
	rom_w32(h + 0x04, STUB_ADDR(STUB_CRASH)); /* reseth */
	rom_w32(h + 0x08, ROM_BASE);          /* os_beg */
	rom_w32(h + 0x0C, MEMBOT);            /* os_end */
	rom_w32(h + 0x10, 0);                 /* os_rsv1 */
	rom_w32(h + 0x14, 0);                 /* os_magic: no GEM in ROM */
	rom_w32(h + 0x18, 0x11292026);        /* os_date: MMDDYYYY */
	rom_w16(h + 0x1C, 0x0007);            /* os_conf: UK, PAL */
	rom_w16(h + 0x1E, (2026 - 1980) << 9 | 11 << 5 | 29); /* os_dosdate */
	rom_w32(h + 0x20, 0);                 /* p_root */
	rom_w32(h + 0x24, SV_KBSHIFT);        /* pkbshift */
	rom_w32(h + 0x28, SV_RUN);            /* p_run */
	rom_w32(h + 0x2C, 0);                 /* p_rsv2 */
}

static void build_low_memory(void)
{
	memset(M.ram, 0, M.ram_size);

	/* Reset vectors, then everything to the crash stubs. */
	mem_w32(0, SSP_TOP);
	mem_w32(4, STUB_ADDR(STUB_CRASH));
	for (int v = 2; v < 64; v++)
		mem_w32(4u * v, STUB_ADDR(STUB_TRAP_OTHER));
	for (int v = 2; v <= 11; v++)
		mem_w32(4u * v, STUB_ADDR(STUB_CRASH + v - 2));
	for (int v = 32; v < 48; v++)
		mem_w32(4u * v, STUB_ADDR(STUB_TRAP_OTHER));
	mem_w32(4u * 10, STUB_ADDR(STUB_LINEA));
	/* TOS ignores a division by zero: its vector is a lone RTE, and
	 * games (Space Harrier) divide by zero and carry on. */
	mem_w32(4u * 5, RTE_ADDR);
	mem_w32(4u * 33, STUB_ADDR(STUB_GEMDOS));
	mem_w32(4u * 34, STUB_ADDR(STUB_AES_VDI));
	mem_w32(4u * 45, STUB_ADDR(STUB_BIOS));
	mem_w32(4u * 46, STUB_ADDR(STUB_XBIOS));
	mem_w32(0x70, VBL_ROUTINE);
	mem_w32(0x114, TIMERC_ROUTINE);
	mem_w32(0x118, ACIA_ROUTINE);
	/* Kbdvbase: the keyboard/MIDI vectors point at an RTS in the fake ROM,
	 * but for ikbdsys, which takes a byte from the keyboard ACIA. */
	for (int i = 0; i < 8; i++)
		mem_w32(KBDVECS + 4u * (uint32_t)i, RTS_ADDR);
	mem_w32(KBDVECS + 32, IKBDSYS_ROUTINE);
	mfp_reset();
	acia_n = acia_head = 0;
	acia_polled = false;

	/* System variables */
	mem_w32(0x400, RTS_ADDR);       /* etv_timer */
	mem_w32(0x404, CRITIC_ROUTINE); /* etv_critic */
	mem_w32(0x408, RTS_ADDR);       /* etv_term */
	mem_w16(0x452, 1);              /* vblsem: the queue runs */
	mem_w16(0x454, 8);              /* nvbls */
	mem_w32(0x456, VBL_QUEUE);      /* _vblqueue, all 8 slots empty */
	mem_w32(0x420, 0x752019F3);   /* memvalid */
	mem_w32(0x42E, M.ram_size);   /* phystop */
	mem_w32(0x432, MEMBOT);       /* _membot */
	mem_w32(0x436, M.memtop);     /* _memtop */
	mem_w32(0x43A, 0x237698AA);   /* memval2 */
	mem_w32(0x44E, M.screen);     /* _v_bas_ad */
	mem_w16(0x484, 0x0007);       /* conterm */
	mem_w32(0x4BA, 0);            /* _hz_200 */
	mem_w32(0x4C2, drive_bits()); /* _drvbits */
	mem_w16(0x4A6, 0);            /* _nflops */
	mem_w32(0x4F2, ROM_BASE);     /* _sysbase */
	mem_w32(0x4FA, MEMBOT);       /* end_os */
	mem_w32(0x4FE, 0);            /* exec_os */
	mem_w32(0x5A0, COOKIE_JAR);   /* _p_cookies */

	/* Cookie jar: a plain ST with a 68000, no FPU, TOS 2.06 era. */
	uint32_t j = COOKIE_JAR;
	mem_w32(j, 0x5F435055); mem_w32(j + 4, cpu_type == M68K_CPU_TYPE_68000 ? 0 : 30); j += 8; /* _CPU */
	mem_w32(j, 0x5F4D4348); mem_w32(j + 4, 0); j += 8;           /* _MCH: ST */
	mem_w32(j, 0x5F465055); mem_w32(j + 4, 0); j += 8;           /* _FPU: none */
	mem_w32(j, 0x5F56444F); mem_w32(j + 4, 0); j += 8;           /* _VDO: ST */
	mem_w32(j, 0x5F534E44); mem_w32(j + 4, 3); j += 8;           /* _SND: YM2149, STE DMA */
	mem_w32(j, 0x47454D52); mem_w32(j + 4, 0x00000001); j += 8;  /* GEMR: gemrun */
	mem_w32(j, 0); mem_w32(j + 4, COOKIE_SLOTS);                 /* end, size */

	linea_init();
}

bool machine_init(uint32_t ram_size, int cpu, int rez)
{
	history_setup();
	watch_setup();
	memset(&M, 0, sizeof(M));
	if (ram_size < (1u << 20))
		ram_size = 1u << 20;
	if (ram_size > RAM_MAX)
		ram_size = RAM_MAX;
	ram_size &= ~0xFFFFu;
	M.ram = calloc(1, ram_size);
	if (!M.ram)
		return false;
	M.ram_size = ram_size;
	M.screen = ram_size - 0x8000;   /* 32000 bytes, 256 aligned */
	M.phys = M.screen;
	M.rez = rez >= 0 && rez <= 2 ? rez : 2;
	M.colour = M.rez != 2;
	static const uint16_t tos_palette[16] = {
		0x777, 0x700, 0x070, 0x770, 0x007, 0x707, 0x077, 0x555,
		0x333, 0x733, 0x373, 0x773, 0x337, 0x737, 0x377, 0x000,
	};
	memcpy(M.palette, tos_palette, sizeof(tos_palette));
	video_reset();
	M.memtop = M.screen;
	M.start_ms = now_ms();
	cpu_type = cpu == 30 ? M68K_CPU_TYPE_68030 :
		cpu == 20 ? M68K_CPU_TYPE_68020 :
		cpu == 10 ? M68K_CPU_TYPE_68010 : M68K_CPU_TYPE_68000;

	build_rom();
	build_low_memory();

	m68k_init();
	m68k_set_cpu_type(cpu_type);
	m68k_pulse_reset();         /* SSP and PC from addresses 0 and 4 */
	return true;
}

void machine_free(void)
{
	if (!psg_stop())
		return;            /* the sound thread may still read it */
	free(M.ram);
	M.ram = NULL;
}

/* ---- calls from the program into TOS ---- */

uint32_t frame_size(void)
{
	return cpu_type == M68K_CPU_TYPE_68000 ? 6 : 8;
}

static uint32_t ssp(void)
{
	return m68k_get_reg(NULL, M68K_REG_A7);
}

bool caller_was_super(void)
{
	return mem_r16(ssp()) & 0x2000;
}

uint32_t caller_sp(void)
{
	if (caller_was_super())
		return ssp() + frame_size();
	return m68k_get_reg(NULL, M68K_REG_USP);
}

uint16_t arg_w(int off)
{
	return mem_r16(caller_sp() + (uint32_t)off);
}

uint32_t arg_l(int off)
{
	return mem_r32(caller_sp() + (uint32_t)off);
}

void machine_yield(void)
{
	m68k_end_timeslice();
}

void machine_exit(int code)
{
	M.exit_code = code;
	M.running = false;
	m68k_end_timeslice();
}

static const char *crash_names[] = {
	"bus error", "address error", "illegal instruction", "division by zero",
	"CHK out of bounds", "TRAPV overflow", "privilege violation", "trace",
	"Line-A", "Line-F (no FPU on an ST)",
};

/* ---- instruction history (GEMRUN_HISTORY) ---- */

#define HIST 2048
static struct { uint32_t pc, r[16]; } hist[HIST];
static unsigned hist_pos;
static bool hist_on;
static char hist_kind[16];
static int hist_op = -1, hist_left = 1;
static unsigned hist_len = 128;
static bool hist_pc;

void tos_instr_hook(unsigned int pc)
{
	if (!hist_on || M.in_os)
		return;
	unsigned i = hist_pos++ % HIST;
	hist[i].pc = pc;
	for (int r = 0; r < 16; r++)
		hist[i].r[r] = m68k_get_reg(NULL, (m68k_register_t)(M68K_REG_D0 + r));
	if (hist_pc && (pc & 0xFFFFFF) == (uint32_t)hist_op)
		history_at("pc", hist_op);
}

void history_setup(void)
{
	const char *h = getenv("GEMRUN_HISTORY");
	if (!h || !*h)
		return;
	hist_on = true;
	char kind[16];
	int n = 1;
	unsigned op, len = 128;
	if (sscanf(h, "%15[a-z]:%x:%d:%u", kind, &op, &n, &len) >= 2) {
		hist_len = len < 1 ? 1 : len > HIST ? HIST : len;
		hist_pc = !strcmp(kind, "pc");
		snprintf(hist_kind, sizeof(hist_kind), "%s", kind);
		/* AES and VDI opcodes are usually written in decimal. */
		if (!strcmp(kind, "aes") || !strcmp(kind, "vdi"))
			sscanf(h, "%*[a-z]:%u", &op);
		hist_op = (int)op;
		hist_left = n > 0 ? n : 1;
	}
}

static void history_dump(const char *why)
{
	if (!hist_on)
		return;
	tos_log("the last instructions before %s (registers that changed):", why);
	unsigned n = hist_pos < hist_len ? hist_pos : hist_len;
	uint32_t prev[16];
	bool have_prev = false;
	for (unsigned k = 0; k < n; k++) {
		unsigned i = (hist_pos - n + k) % HIST;
		char dis[100], line[400];
		m68k_disassemble(dis, hist[i].pc, (unsigned)cpu_type);
		int len = snprintf(line, sizeof(line), "  $%06X  %-28s", hist[i].pc, dis);
		for (int r = 0; r < 16 && len < 380; r++)
			if (!have_prev || hist[i].r[r] != prev[r])
				len += snprintf(line + len, sizeof(line) - (size_t)len, " %c%d=%X",
					r < 8 ? 'D' : 'A', r & 7, hist[i].r[r]);
		tos_log("%s", line);
		memcpy(prev, hist[i].r, sizeof(prev));
		have_prev = true;
	}
}

void history_at(const char *kind, int op)
{
	if (!hist_on || op != hist_op || strcmp(kind, hist_kind) || hist_left <= 0)
		return;
	if (--hist_left == 0) {
		char why[40];
		bool dec = !strcmp(kind, "aes") || !strcmp(kind, "vdi");
		if (hist_pc)
			snprintf(why, sizeof(why), "reaching $%06X", op);
		else
			snprintf(why, sizeof(why), dec ? "%s call %d" : "%s call $%X", kind, op);
		history_dump(why);
	}
}

static void crash(int vector)
{
	uint32_t sp = ssp();
	uint32_t pc;
	/* Bus and address errors on a 68000 push 8 more bytes first. */
	if (vector <= 3 && cpu_type == M68K_CPU_TYPE_68000)
		pc = mem_r32(sp + 10);
	else
		pc = mem_r32(sp + 2);
	pc &= 0xFFFFFF;    /* the 68000 has 24 address lines */
	uint16_t sr = mem_r16(vector <= 3 && cpu_type == M68K_CPU_TYPE_68000 ? sp + 8 : sp);
	if (vector == 2)
		tos_log("the program crashed: 2 bombs (bus error) at $%06X, "
			"accessing $%06X", pc, M.bus_error_addr);
	else
		tos_log("the program crashed: %d bombs (%s) at $%06X",
			vector, crash_names[vector - 2], pc);
	/* What it was doing, for working out why: the code it stopped at
	 * (which may be past the instruction, for a bus error), and whether
	 * it was in supervisor mode. */
	char code[160] = "";
	for (int i = 0; i < 20; i++)
		snprintf(code + strlen(code), sizeof(code) - strlen(code), " %04X",
			mem_r16((pc & ~1u) - 24 + 2u * (uint32_t)i));
	tos_log("  %s mode, SR $%04X; code from $%06X:%s", sr & 0x2000 ?
		"supervisor" : "user", sr, (pc & ~1u) - 24, code);
	char regs[200] = "";
	for (int r = M68K_REG_D0; r <= M68K_REG_A6; r++)
		snprintf(regs + strlen(regs), sizeof(regs) - strlen(regs), "%s%c%d=%08X",
			r == M68K_REG_A0 ? " /" : " ", r < M68K_REG_A0 ? 'D' : 'A', r & 7,
			m68k_get_reg(NULL, (m68k_register_t)r));
	tos_log("  registers:%s USP=%08X", regs, m68k_get_reg(NULL, M68K_REG_USP));
	if (M.needs)
		tos_log("  it seems to need %s, which gemrun does not emulate", M.needs);
	history_dump("the crash");
	gem_crash_alert(gemrun_program_name(), vector, crash_names[vector - 2], pc);
	machine_exit(-vector);
}

int tos_illegal_hook(int opcode)
{
	uint32_t ppc = m68k_get_reg(NULL, M68K_REG_PPC);
	if (opcode != 0x4AFC || ppc < STUB_AREA || ppc >= STUB_ADDR(STUB_COUNT) ||
			(ppc - STUB_AREA) & 3)
		return 0; /* a real illegal instruction: take the exception */

	int stub = (int)((ppc - STUB_AREA) / 4);
	bool was_in_os = M.in_os;
	M.in_os = true;
	switch (stub) {
	case STUB_GEMDOS:
		m68k_set_reg(M68K_REG_D0, (uint32_t)gemdos_call());
		break;
	case STUB_BIOS:
		m68k_set_reg(M68K_REG_D0, (uint32_t)bios_call());
		break;
	case STUB_XBIOS:
		m68k_set_reg(M68K_REG_D0, (uint32_t)xbios_call());
		break;
	case STUB_AES_VDI:
		aes_vdi_call();
		break;
	case STUB_LINEA: {
		/* The frame holds the address of the $Axxx opcode; skip it. */
		uint32_t pc = mem_r32(ssp() + 2);
		linea_call(mem_r16(pc));
		mem_w32(ssp() + 2, pc + 2);
		break;
	}
	case STUB_TRAP_OTHER:
		if (M.trace)
			tos_log("unused exception or trap at $%06X ignored",
				mem_r32(ssp() + 2));
		break;
	case STUB_PRG_RETURN:
		/* RTS from the program's start: same as Pterm0. */
		machine_exit(0);
		break;
	case STUB_CALL_RETURN:
		break;
	case STUB_SUB_RETURN:
		M.sub_done = true;
		m68k_end_timeslice();
		break;
	default:
		crash(stub - STUB_CRASH + 2);
		break;
	}
	M.in_os = was_in_os;
	M.last_os_ms = now_ms();
	return 1;
}

/* Musashi's traps for bus and address errors, set by the m68k_execute
 * a TOS call came from: a nested run sets them again, so put them back. */
extern jmp_buf m68ki_aerr_trap, m68ki_bus_error_jmp_buf;

/* Running a routine of the program's from C, in the middle of a TOS call:
 * keep the CPU as it was, run until the routine returns to the
 * STUB_SUB_RETURN stub, then put everything back. */
struct nested {
	unsigned int regs[M68K_REG_ISP + 1];
	jmp_buf aerr, berr;
	bool in_os, done;
};
static const int nested_regs[] = {M68K_REG_D0, M68K_REG_D1, M68K_REG_D2, M68K_REG_D3,
	M68K_REG_D4, M68K_REG_D5, M68K_REG_D6, M68K_REG_D7, M68K_REG_A0, M68K_REG_A1,
	M68K_REG_A2, M68K_REG_A3, M68K_REG_A4, M68K_REG_A5, M68K_REG_A6, M68K_REG_A7,
	M68K_REG_PC, M68K_REG_SR, M68K_REG_USP, M68K_REG_ISP};
#define NESTED_NREGS ((int)(sizeof(nested_regs) / sizeof(nested_regs[0])))
static int nested_depth;

static void nested_save(struct nested *n)
{
	for (int i = 0; i < NESTED_NREGS; i++)
		n->regs[i] = m68k_get_reg(NULL, nested_regs[i]);
	memcpy(n->aerr, m68ki_aerr_trap, sizeof(n->aerr));
	memcpy(n->berr, m68ki_bus_error_jmp_buf, sizeof(n->berr));
	n->in_os = M.in_os;
	n->done = M.sub_done;
}

/* Run from `func` until it returns through the stub; false if it did not
 * within 3 seconds. */
static bool nested_run(uint32_t func, const char *what)
{
	m68k_set_reg(M68K_REG_PC, func);
	nested_depth++;
	M.in_os = false;
	M.sub_done = false;
	uint64_t start = now_ms();
	while (!M.sub_done && M.running && now_ms() - start < 3000)
		execute(20000);
	nested_depth--;
	if (!M.sub_done && M.running) {
		tos_log("%s at $%06X did not return; gave up on it", what, func);
		return false;
	}
	return true;
}

static void nested_restore(const struct nested *n)
{
	M.in_os = n->in_os;
	M.sub_done = n->done;
	memcpy(m68ki_aerr_trap, n->aerr, sizeof(n->aerr));
	memcpy(m68ki_bus_error_jmp_buf, n->berr, sizeof(n->berr));
	/* SR first: setting it may swap A7 between the stack pointers. */
	for (int i = NESTED_NREGS - 1; i >= 0; i--)
		if (nested_regs[i] == M68K_REG_SR)
			m68k_set_reg(M68K_REG_SR, n->regs[i]);
	for (int i = 0; i < NESTED_NREGS; i++)
		if (nested_regs[i] != M68K_REG_SR)
			m68k_set_reg(nested_regs[i], n->regs[i]);
}

int32_t machine_call(uint32_t func, const void *block, int len)
{
	if (nested_depth >= 4 || !func || (func & 1))
		return 0;
	struct nested n;
	nested_save(&n);

	/* We are in supervisor mode, in a trap: build below its frame. */
	uint32_t sp = (m68k_get_reg(NULL, M68K_REG_A7) - 64) & ~1u;
	sp -= (uint32_t)((len + 1) & ~1);
	uint32_t data = sp;
	for (int i = 0; i < len; i++)
		mem_w8(data + (uint32_t)i, ((const uint8_t *)block)[i]);
	sp -= 4; mem_w32(sp, data);
	sp -= 4; mem_w32(sp, STUB_ADDR(STUB_SUB_RETURN));
	m68k_set_reg(M68K_REG_A7, sp);

	nested_run(func, "a routine of the program's");
	int32_t d0 = (int32_t)m68k_get_reg(NULL, M68K_REG_D0);
	nested_restore(&n);
	return d0;
}

/* An interrupt taken while a TOS call waits: run its handler to the end
 * now, its RTE landing on the stub. */
static void nested_interrupt(uint32_t handler, int level, int vector)
{
	uint32_t sr = m68k_get_reg(NULL, M68K_REG_SR);
	if (nested_depth >= 4 || !handler || (handler & 1) || !(sr & 0x2000) ||
			(int)((sr >> 8) & 7) >= level)
		return;
	struct nested n;
	nested_save(&n);
	uint32_t sp = (m68k_get_reg(NULL, M68K_REG_A7) - 64) & ~1u;
	if (frame_size() == 8) {
		sp -= 2;
		mem_w16(sp, (uint16_t)(vector * 4));
	}
	sp -= 4; mem_w32(sp, STUB_ADDR(STUB_SUB_RETURN));
	sp -= 2; mem_w16(sp, (uint16_t)sr);
	m68k_set_reg(M68K_REG_SR, (sr & ~0x8700u) | (uint32_t)level << 8);
	m68k_set_reg(M68K_REG_A7, sp);
	nested_run(handler, vector == 28 ? "the vertical blank handler" : vector == 70 ? "the keyboard handler" : "the timer handler");
	nested_restore(&n);
}

static void start_program(uint32_t bp, uint32_t ssp_top)
{
	uint32_t usp = mem_r32(bp + BP_HITPA);
	usp -= 4; mem_w32(usp, bp);                          /* 4(sp) */
	usp -= 4; mem_w32(usp, STUB_ADDR(STUB_PRG_RETURN));  /* 0(sp) */

	/* Enter user mode at the text segment through an RTE. */
	uint32_t sp = (ssp_top & ~1u) - frame_size();
	mem_w16(sp, 0x0000);                     /* SR: user mode, IPL 0 */
	mem_w32(sp + 2, mem_r32(bp + BP_TBASE)); /* PC */
	if (frame_size() == 8)
		mem_w16(sp + 6, 0x0000);             /* format 0 */
	m68k_set_reg(M68K_REG_A7, sp);
	m68k_set_reg(M68K_REG_USP, usp);
	for (int r = M68K_REG_D0; r <= M68K_REG_A6; r++)
		m68k_set_reg(r, 0);
	m68k_set_reg(M68K_REG_PC, STUB_ADDR(STUB_CALL_RETURN) + 2); /* RTE */
}

/* Pexec: start a child below the parent's frame on the supervisor stack. */
void machine_start_child(uint32_t bp)
{
	start_program(bp, ssp() - 16);
}

/* Take an interrupt at `level` now: stack a frame as the 68000 would and
 * start the handler, which returns with RTE to where the program was. */
static bool interrupt(uint32_t handler, int level, int vector)
{
	uint32_t sr = m68k_get_reg(NULL, M68K_REG_SR);
	if ((int)((sr >> 8) & 7) >= level)
		return false;
	uint32_t pc = m68k_get_reg(NULL, M68K_REG_PC);
	/* Setting SR from outside does not swap stacks in Musashi: do it here,
	 * so that the RTE at the end swaps back properly. */
	uint32_t usp = m68k_get_reg(NULL, M68K_REG_USP);
	uint32_t isp = m68k_get_reg(NULL, M68K_REG_ISP);
	m68k_set_reg(M68K_REG_SR, ((sr | 0x2000) & ~0x8700u) | (uint32_t)level << 8);
	uint32_t sp = isp;
	if (!(sr & 0x2000))
		m68k_set_reg(M68K_REG_USP, usp);   /* S is set now: stores it away */
	else
		sp = m68k_get_reg(NULL, M68K_REG_A7);
	if (frame_size() == 8) {
		sp -= 2;
		mem_w16(sp, (uint16_t)(vector * 4));
	}
	sp -= 4;
	mem_w32(sp, pc);
	sp -= 2;
	mem_w16(sp, (uint16_t)sr);
	m68k_set_reg(M68K_REG_A7, sp);
	m68k_set_reg(M68K_REG_PC, handler);
	return true;
}

/* Does the program take IKBD bytes itself (its own $118 handler or
 * ikbdsys, or reading $FFFC02), rather than through TOS's vectors? */
static bool raw_ikbd(void)
{
	return acia_polled || mem_r32(0x118) != ACIA_ROUTINE ||
		mem_r32(KBDVECS + 32) != IKBDSYS_ROUTINE;
}

bool machine_mouse_packet(uint8_t header, int dx, int dy)
{
	if (dx < -128) dx = -128;
	if (dx > 127) dx = 127;
	if (dy < -128) dy = -128;
	if (dy > 127) dy = 127;
	uint32_t vec = mem_r32(0x0E80);
	bool to_vec = vec != RTS_ADDR && vec != 0;
	bool raw = raw_ikbd();
	if (raw) {
		/* the packet as the IKBD sends it, through the ACIA */
		if (acia_n + 3 > (int)sizeof(acia_q))
			return false;
		for (int i = 0; i < 3; i++) {
			uint8_t b = i == 0 ? header : (uint8_t)(int8_t)(i == 1 ? dx : dy);
			acia_q[(acia_head + acia_n++) % (int)sizeof(acia_q)] = b;
		}
		mfp_set_acia(true);
		/* a program that only chains $118 on to TOS still has its
		 * mouse vector called */
		if (!to_vec || M.ram[IKBD_BUSY] || mem_r32(KBDVECS + 32) != IKBDSYS_ROUTINE)
			return true;
	} else if (!to_vec || M.ram[IKBD_BUSY]) {
		return false;
	}
	M.ram[IKBD_PACKET] = header;
	M.ram[IKBD_PACKET + 1] = (uint8_t)(int8_t)dx;
	M.ram[IKBD_PACKET + 2] = (uint8_t)(int8_t)dy;
	if (!interrupt(IKBD_ROUTINE, 6, 70))
		return raw;               /* the ACIA has it anyway */
	M.ram[IKBD_BUSY] = 1;
	return true;
}

static void update_clocks(void)
{
	uint32_t hz = machine_hz200();
	mem_w32(0x4BA, hz);              /* _hz_200 */
	mem_w32(0x462, hz / 4);          /* _vbclock */
	mem_w32(0x466, hz / 4);          /* _frclock */
}

/* Has the program hooked Timer C or the vertical blank? Until it does,
 * nothing needs to run 50 times a second. */
static bool wants_ticks(void)
{
	if (mem_r32(0x400) != RTS_ADDR || mem_r32(0x70) != VBL_ROUTINE ||
			mem_r32(0x114) != TIMERC_ROUTINE || mfp_active())
		return true;
	int n = (int16_t)mem_r16(0x454);
	uint32_t q = mem_r32(0x456);
	if (n > 64)
		n = 64;
	for (int i = 0; i < n; i++)
		if (q + 4u * (uint32_t)i + 3 < M.ram_size && mem_r32(q + 4u * (uint32_t)i))
			return true;
	return false;
}

static bool live_vector(uint32_t v)
{
	return v && !(v & 1) && v != STUB_ADDR(STUB_TRAP_OTHER);
}

static uint64_t next_tick;
static bool pend_timer, pend_vbl;

/* An MFP channel's handler, or 0 if the program left it unset. */
static uint32_t mfp_handler(int ch)
{
	uint32_t v = mem_r32(mfp_vector(ch));
	if (!live_vector(v)) {
		mfp_ack(ch, false);           /* nothing to run: drop it */
		return 0;
	}
	return v;
}

/* Inside a TOS call that waits: run the MFP's handlers here, in priority
 * order, unless Timer C is due first (it is channel 5). */
static void nested_mfp(uint64_t us)
{
	for (int i = 0; i < 16; i++) {
		int ch = mfp_next();
		if (ch < 0 || (pend_timer && ch < 5) ||
				(int)((m68k_get_reg(NULL, M68K_REG_SR) >> 8) & 7) >= 6)
			break;
		uint32_t h = mfp_handler(ch);
		if (!h)
			continue;
		mfp_ack(ch, true);
		event_us = mfp_due_us(ch);
		nested_interrupt(h, 6, (int)(mfp_vector(ch) / 4));
		event_us = 0;
		mfp_update(us);           /* the next one, if it is due too */
	}
}

void machine_tick(void)
{
	update_clocks();
	event_us = 0;
	uint64_t us = machine_now_us();
	psg_tick(us);
	mfp_update(us);
	uint64_t now = us / 1000;
	if (now >= next_tick) {
		next_tick = now - next_tick > 100 ? now + 20 : next_tick + 20;
		if (wants_ticks())
			pend_timer = true;
	}
	/* Inside a TOS call that waits, the beam moves on with the host's
	 * clock, a line at a time while Timer B counts them; the display is
	 * finished before the frame ends. */
	if (M.in_os && M.running) {
		nested_mfp(us);
		for (int i = 0; i < 512 && video_wait_step(us); i++)
			nested_mfp(us);
	}
	/* the VBL comes at the shifter's rate: 50 or 60 Hz, or 71 in mono */
	if (video_vbl_due(us) && wants_ticks())
		pend_vbl = true;
	if (!M.running)
		return;
	uint32_t timer = mem_r32(0x114), vbl = mem_r32(0x70);
	if (!live_vector(timer))
		pend_timer = false;
	if (!live_vector(vbl))
		pend_vbl = false;
	if (M.in_os) {
		/* Then Timer C, then the VBL. */
		if (pend_timer) {
			pend_timer = false;
			nested_interrupt(timer, 6, 69);
		}
		if (pend_vbl) {
			pend_vbl = false;
			nested_interrupt(vbl, 4, 28);
		}
		return;
	}
	/* Between slices: stack an interrupt frame, as the 68000 would. The
	 * others follow once this one is done. */
	int ch = mfp_next();
	if (ch >= 0 && !(pend_timer && ch < 5)) {
		uint32_t h = mfp_handler(ch);
		if (h && interrupt(h, 6, (int)(mfp_vector(ch) / 4))) {
			mfp_ack(ch, true);
			event_us = mfp_due_us(ch);
		}
	} else if (pend_timer) {
		if (interrupt(timer, 6, 69))
			pend_timer = false;
	} else if (pend_vbl && interrupt(vbl, 4, 28)) {
		pend_vbl = false;
	}
}

/* Wait for the next VBL (Vsync). */
void machine_wait_vbl(void)
{
	uint32_t f = video_frames();
	uint64_t end = machine_now_us() + 50000;
	while (video_frames() == f && M.running && machine_now_us() < end)
		machine_sleep_us(1000);
}

void machine_sleep_us(uint64_t us)
{
	uint64_t end = machine_now_us() + us;
	for (;;) {
		uint64_t now = machine_now_us();
		if (now >= end || !M.running)
			return;
		uint64_t step = end - now;
		if (wants_ticks() || machine_ikbd_wanted()) {
			/* a fast timer gets its interrupts 10,000 times a second */
			uint64_t most = mfp_fast() ? 100 : 5000;
			if (step > most)
				step = most;
		}
		usleep((useconds_t)step);
		machine_tick();
	}
}

int machine_wait_slice(int timeout_ms)
{
	if (!M.running || (!wants_ticks() && !machine_ikbd_wanted()))
		return timeout_ms;
	uint64_t now = now_ms();
	int until = next_tick > now ? (int)(next_tick - now) : 0;
	if (until > 20)
		until = 20;
	if (mfp_fast() && until > 1)
		until = 1;                  /* a timer for sampled sound */
	return timeout_ms < 0 || until < timeout_ms ? until : timeout_ms;
}

/* GEMRUN_MOUSE="ms:what,..." plays mouse events with no window, for
 * testing: at that many ms after the start, "down", "up", "click" (down,
 * then up 100 ms later) or "move:dx:dy". */
static void scripted_mouse(void)
{
	static const char *next;
	static bool parsed;
	static int btn;
	static uint64_t up_at;
	if (!parsed) {
		parsed = true;
		next = getenv("GEMRUN_MOUSE");
	}
	uint64_t t = now_ms() - M.start_ms;
	if (up_at && t >= up_at) {
		if (machine_mouse_packet(0xF8, 0, 0)) {
			btn = 0;
			up_at = 0;
		}
		return;
	}
	if (!next || !*next)
		return;
	unsigned long at = strtoul(next, NULL, 10);
	if (t < at)
		return;
	const char *what = strchr(next, ':');
	const char *end = strchr(next, ',');
	if (!what || (end && what > end)) {
		next = end ? end + 1 : NULL;
		return;
	}
	what++;
	int dx = 0, dy = 0, nb = btn;
	if (!strncmp(what, "down", 4) || !strncmp(what, "click", 5))
		nb = 2;                   /* the left button */
	else if (!strncmp(what, "up", 2))
		nb = 0;
	else if (!strncmp(what, "move:", 5))
		sscanf(what + 5, "%d:%d", &dx, &dy);
	if (!machine_mouse_packet((uint8_t)(0xF8 | nb), dx, dy))
		return;                   /* try again next time */
	if (M.trace)
		tos_log("scripted mouse: %.*s", (int)(end ? end - what : (long)strlen(what)), what);
	btn = nb;
	if (!strncmp(what, "click", 5))
		up_at = t + 100;
	next = end ? end + 1 : NULL;
}

/* Between slices of 68000 time: keep the windows alive, and notice a
 * program that has stopped calling TOS for a long while. */
static uint64_t stuck_after = 8000;

void machine_idle(void)
{
	static uint64_t last;
	if (!M.in_os) {
		con_poll_keys();
		scripted_mouse();
		machine_tick();
	}
	uint64_t now = now_ms();
	if (now - last < 20)
		return;
	last = now;
	gem_idle();
	if (M.in_os || now - M.last_os_ms < stuck_after || !M.running)
		return;
	/* Games and demos make no TOS calls for minutes on end: one that reads
	 * the hardware, or has its own timer, VBL or keyboard routines, is
	 * running, not stuck. */
	if (now - last_io_ms < 1000 || wants_ticks() || machine_ikbd_wanted()) {
		M.last_os_ms = now;
		return;
	}
	char name[64];
	snprintf(name, sizeof(name), "%s", gemrun_program_name());
	char *dot = strrchr(name, '.');
	if (dot && dot != name)
		*dot = 0;
	unsigned secs = (unsigned)((now - M.last_os_ms) / 1000);
	if (gem_stuck_alert(name, secs)) {
		M.last_os_ms = now_ms();   /* Wait: ask again if it stays stuck */
		stuck_after = 30000;
		return;
	}
	if (!M.running)
		return;
	if (!wl_present()) {
		/* no display: say so once, on the terminal */
		tos_log("%s has made no TOS calls for %u seconds; it may be stuck "
			"(PC $%06X, last hardware read $%06X). Ctrl+C stops it.", name,
			secs, m68k_get_reg(NULL, M68K_REG_PC), M.last_io);
		stuck_after = UINT64_MAX;
		return;
	}
	tos_log("stopped %s: no TOS calls for %u seconds (PC $%06X, last hardware "
		"read $%06X)", name, secs, m68k_get_reg(NULL, M68K_REG_PC), M.last_io);
	machine_exit(1);
}

/* Low memory as the OS set it up, before any program ran. */
static uint8_t boot_low[0x1000];

static bool within(uint32_t v, uint32_t lo, uint32_t hi)
{
	return v >= lo && v < hi;
}

void machine_unhook(uint32_t lo, uint32_t hi)
{
	/* Exception vectors, etv_timer/critic/term, and the keyboard vectors. */
	static const uint32_t ranges[][2] = {{0x008, 0x400}, {0x400, 0x40C}, {0xE70, 0xE94}};
	for (size_t r = 0; r < sizeof(ranges) / sizeof(ranges[0]); r++)
		for (uint32_t a = ranges[r][0]; a < ranges[r][1]; a += 4) {
			uint32_t v = mem_r32(a);
			if (within(v, lo, hi)) {
				uint32_t was = (uint32_t)boot_low[a] << 24 | (uint32_t)boot_low[a + 1] << 16 |
					(uint32_t)boot_low[a + 2] << 8 | boot_low[a + 3];
				if (M.trace)
					tos_log("vector at $%03X pointed into the ended program; put back", a);
				mem_w32(a, was);
			}
		}
	/* The VBL queue, and a queue the program moved into its own memory. */
	if (within(mem_r32(0x456), lo, hi)) {
		mem_w16(0x454, 8);
		mem_w32(0x456, VBL_QUEUE);
	}
	int n = (int16_t)mem_r16(0x454);
	uint32_t q = mem_r32(0x456);
	if (n > 64)
		n = 64;
	for (int i = 0; i < n; i++) {
		uint32_t a = q + 4u * (uint32_t)i;
		if (a + 3 < M.ram_size && within(mem_r32(a), lo, hi)) {
			if (M.trace)
				tos_log("VBL queue slot %d pointed into the ended program; cleared", i);
			mem_w32(a, 0);
		}
	}
}

int machine_run_program(uint32_t bp)
{
	memcpy(boot_low, M.ram, sizeof(boot_low));
	gemdos_start(bp);
	start_program(bp, SSP_TOP);
	M.running = true;
	M.last_os_ms = now_ms();
	while (M.running) {
		update_clocks();
		/* A fast MFP timer needs the 68000 to stop for it often. */
		execute(mfp_fast() ? 1000 : 20000);
		machine_idle();
	}
	con_flush();
	video_dump();
	return M.exit_code;
}
