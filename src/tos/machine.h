/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * gemrun's virtual Atari: memory, the 68000 (Musashi) and the fake ROM that
 * routes TOS calls to C. No Atari ROM image is needed or used.
 */
#ifndef GEMRUN_MACHINE_H
#define GEMRUN_MACHINE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* Memory map (24 bit, like the ST). */
#define RAM_DEFAULT      (4u << 20)       /* 4 MB, a Mega ST 4 */
#define RAM_MAX          (14u << 20)      /* the most an ST/STE can address */
#define ROM_BASE         0xE00000u        /* where TOS 2.06 lives */
#define ROM_SIZE         0x10000u
#define IO_BASE          0xFF8000u

/* Low memory that the fake OS owns. */
#define LINEA_VARS       0x1400u          /* Line-A variables (negative too) */
#define LINEA_FONTS      0x1800u          /* three font header pointers */
#define LINEA_FUNCS      0x1810u          /* Line-A routine table */
#define COOKIE_JAR       0x1900u
#define COOKIE_SLOTS     16
#define SYS_BASEPAGE     0x2000u          /* parent of the first program */
#define SSP_TOP          0x8000u          /* supervisor stack grows down */
#define MEMBOT           0x8000u

/* Stubs in the fake ROM, 4 bytes each: ILLEGAL, RTE. */
enum stub {
	STUB_GEMDOS,        /* TRAP #1 */
	STUB_AES_VDI,       /* TRAP #2 */
	STUB_BIOS,          /* TRAP #13 */
	STUB_XBIOS,         /* TRAP #14 */
	STUB_LINEA,         /* Line-A opcodes $Axxx */
	STUB_TRAP_OTHER,    /* TRAP #0, #3-#12, #15: ignored */
	STUB_PRG_RETURN,    /* program fell off its end with RTS */
	STUB_CALL_RETURN,   /* end of a 68000 routine called from C */
	STUB_CRASH,         /* bus/address/illegal/... errors, one per vector */
	STUB_COUNT = STUB_CRASH + 10,
};
#define RTS_ADDR         (ROM_BASE + 0x80u)  /* a lone RTS */
#define STUB_AREA        (ROM_BASE + 0x100u)
#define STUB_ADDR(n)     (STUB_AREA + 4u * (uint32_t)(n))

struct machine {
	uint8_t *ram;
	uint32_t ram_size;
	uint8_t rom[ROM_SIZE];
	uint32_t screen;          /* physbase, at the top of RAM */
	uint32_t memtop;          /* end of memory programs can have */
	bool trace;               /* log every TOS call to stderr */
	bool running;
	int exit_code;
	uint64_t start_ms;
};

extern struct machine M;

/* Big-endian access to emulated memory. Unmapped reads return 0. */
uint8_t  mem_r8(uint32_t a);
uint16_t mem_r16(uint32_t a);
uint32_t mem_r32(uint32_t a);
void mem_w8(uint32_t a, uint8_t v);
void mem_w16(uint32_t a, uint16_t v);
void mem_w32(uint32_t a, uint32_t v);
/* Host pointer to RAM, or NULL if [a, a+len) is not all RAM. */
uint8_t *mem_ptr(uint32_t a, uint32_t len);
/* Copy a NUL-terminated string out of RAM (always terminated). */
size_t mem_strcpy_from(char *dst, size_t size, uint32_t a);

bool machine_init(uint32_t ram_size, int cpu_type);
void machine_free(void);
/* Start the program at basepage `bp` and run until it terminates;
 * returns its exit code. */
int machine_run_program(uint32_t bp);
/* Start a child process from inside a TOS call (Pexec). */
void machine_start_child(uint32_t bp);
/* Size of an exception frame: 6 on a 68000, 8 on later CPUs. */
uint32_t frame_size(void);
/* Stop at the end of the current instruction with this exit code. */
void machine_exit(int code);

/* 200 Hz tick count since start, like _hz_200. */
uint32_t machine_hz200(void);

/* Arguments of the TOS call being handled: the word/long at byte offset
 * `off` from the caller's stack pointer (offset 0 is the function number). */
uint16_t arg_w(int off);
uint32_t arg_l(int off);
/* Make the call return from a different place, with a frame for RTE. */
uint32_t caller_sp(void);
bool caller_was_super(void);

void tos_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
