/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include "machine.h"
#include "tos.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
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

uint8_t mem_r8(uint32_t a)
{
	a &= 0xFFFFFF;
	if (a < M.ram_size)
		return M.ram[a];
	if (a >= ROM_BASE && a < ROM_BASE + ROM_SIZE)
		return M.rom[a - ROM_BASE];
	if (a >= IO_BASE)
		return 0; /* hardware registers read as zero */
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
		return;
	}
	if (a >= IO_BASE || (a >= ROM_BASE && a < ROM_BASE + ROM_SIZE))
		return; /* hardware and ROM ignore writes */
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

/* Musashi's memory callbacks */
unsigned int m68k_read_memory_8(unsigned int a) { return mem_r8(a); }
unsigned int m68k_read_memory_16(unsigned int a) { return mem_r16(a); }
unsigned int m68k_read_memory_32(unsigned int a) { return mem_r32(a); }
void m68k_write_memory_8(unsigned int a, unsigned int v) { mem_w8(a, (uint8_t)v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { mem_w16(a, (uint16_t)v); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { mem_w32(a, v); }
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
	mem_w32(4u * 33, STUB_ADDR(STUB_GEMDOS));
	mem_w32(4u * 34, STUB_ADDR(STUB_AES_VDI));
	mem_w32(4u * 45, STUB_ADDR(STUB_BIOS));
	mem_w32(4u * 46, STUB_ADDR(STUB_XBIOS));

	/* System variables */
	mem_w32(0x420, 0x752019F3);   /* memvalid */
	mem_w32(0x42E, M.ram_size);   /* phystop */
	mem_w32(0x432, MEMBOT);       /* _membot */
	mem_w32(0x436, M.memtop);     /* _memtop */
	mem_w32(0x43A, 0x237698AA);   /* memval2 */
	mem_w16(0x44C, 2);            /* sshiftmd: monochrome */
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
	mem_w32(j, 0x47454D52); mem_w32(j + 4, 0x00000001); j += 8;  /* GEMR: gemrun */
	mem_w32(j, 0); mem_w32(j + 4, COOKIE_SLOTS);                 /* end, size */

	linea_init();
}

bool machine_init(uint32_t ram_size, int cpu)
{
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

static void crash(int vector)
{
	uint32_t sp = ssp();
	uint32_t pc;
	/* Bus and address errors on a 68000 push 8 more bytes first. */
	if (vector <= 3 && cpu_type == M68K_CPU_TYPE_68000)
		pc = mem_r32(sp + 10);
	else
		pc = mem_r32(sp + 2);
	tos_log("the program crashed: %d bombs (%s) at $%06X",
		vector, crash_names[vector - 2], pc);
	machine_exit(-vector);
}

int tos_illegal_hook(int opcode)
{
	uint32_t ppc = m68k_get_reg(NULL, M68K_REG_PPC);
	if (opcode != 0x4AFC || ppc < STUB_AREA || ppc >= STUB_ADDR(STUB_COUNT) ||
			(ppc - STUB_AREA) & 3)
		return 0; /* a real illegal instruction: take the exception */

	int stub = (int)((ppc - STUB_AREA) / 4);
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
	default:
		crash(stub - STUB_CRASH + 2);
		break;
	}
	return 1;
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

int machine_run_program(uint32_t bp)
{
	gemdos_start(bp);
	start_program(bp, SSP_TOP);
	M.running = true;
	while (M.running) {
		uint32_t hz = machine_hz200();
		mem_w32(0x4BA, hz);              /* _hz_200 */
		mem_w32(0x462, hz / 4);          /* _vbclock */
		mem_w32(0x466, hz / 4);          /* _frclock */
		m68k_execute(20000);
	}
	con_flush();
	return M.exit_code;
}
