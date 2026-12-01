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
#define ROM_SIZE         0x40000u         /* 256 KB, as TOS 2.06 */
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
#define BPB_AREA         0x1A00u          /* Getbpb answers, 32 bytes a drive */
#define IKBD_PACKET      0x1B00u          /* mouse packet for the mouse vector */
#define IKBD_BUSY        0x1B04u          /* set while the vector runs */
#define IKBD_ROUTINE     (ROM_BASE + 0x400u)
#define VBL_QUEUE        0x1B10u          /* the 8 slots _vblqueue points at */
#define TIMERC_ROUTINE   (ROM_BASE + 0x440u) /* $114: calls etv_timer */
#define VBL_ROUTINE      (ROM_BASE + 0x480u) /* $70: runs the VBL queue */
#define CRITIC_ROUTINE   (ROM_BASE + 0x4C0u) /* etv_critic: returns the error */
#define ACIA_ROUTINE     (ROM_BASE + 0x500u) /* $118: the keyboard ACIA */
#define IKBDSYS_ROUTINE  (ROM_BASE + 0x540u) /* Kbdvbase's ikbdsys */
#define KBDVECS          0x0E70u          /* Kbdvbase: 9 vectors */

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
	STUB_SUB_RETURN,    /* end of a routine machine_call ran */
	STUB_CRASH,         /* bus/address/illegal/... errors, one per vector */
	STUB_COUNT = STUB_CRASH + 10,
};
#define RTS_ADDR         (ROM_BASE + 0x80u)  /* a lone RTS */
#define RTE_ADDR         (ROM_BASE + 0x84u)  /* a lone RTE */
#define STUB_AREA        (ROM_BASE + 0x100u)
#define STUB_ADDR(n)     (STUB_AREA + 4u * (uint32_t)(n))

struct machine {
	uint8_t *ram;
	uint32_t ram_size;
	uint8_t rom[ROM_SIZE];
	uint32_t screen;          /* physbase, at the top of RAM */
	uint32_t memtop;          /* end of memory programs can have */
	bool trace;               /* log every TOS call to stderr */
	const char *needs;        /* hardware a call showed the program wants */
	bool running;
	int exit_code;
	uint64_t start_ms;
	uint32_t phys;            /* screen memory being shown (Setscreen) */
	int rez;                  /* 0 low 320x200x16, 1 medium 640x200x4, 2 high */
	bool colour;              /* a colour monitor (low/medium), not mono */
	uint16_t palette[16];     /* ST/STE colours, $0RGB */
	bool rez_changed;
	bool screen_dirty;        /* the program wrote to screen memory */
	bool in_os;
	bool sub_done;             /* machine_call's routine has returned */               /* inside a TOS call */
	uint64_t last_os_ms;      /* when the last TOS call ended */
	uint32_t last_io;         /* last hardware register read, for reports */
	uint32_t bus_error_addr;  /* where the last bus error was */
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

/* rez: the monitor and resolution to start in, 0 low or 1 medium on a
 * colour monitor, 2 high on a mono one. */
bool machine_init(uint32_t ram_size, int cpu_type, int rez);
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
/* GEMRUN_HISTORY=kind:op[:n[:len]] (kind gemdos, bios, xbios, aes, vdi
 * or pc; op in hex, but decimal for aes and vdi) logs the last len (128,
 * at most 2048) instructions that led to the nth such call or to the nth
 * time the program reaches that PC, and to a crash. */
void history_at(const char *kind, int op);
void history_setup(void);
/* End the current slice of 68000 time after this instruction (so that
 * interrupts and windows get their turn). */
void machine_yield(void);

/* 200 Hz tick count since start, like _hz_200. */
uint32_t machine_hz200(void);
uint64_t machine_now_ms(void);
uint64_t machine_now_us(void);
uint64_t machine_cycles(void);         /* the 68000's clock, in cycles */
void machine_add_cycles(uint64_t n);
void machine_wait_vbl(void);
uint64_t machine_event_us(void);   /* the time a sound write is made at */

/* Arguments of the TOS call being handled: the word/long at byte offset
 * `off` from the caller's stack pointer (offset 0 is the function number). */
uint16_t arg_w(int off);
uint32_t arg_l(int off);
/* Make the call return from a different place, with a frame for RTE. */
uint32_t caller_sp(void);
bool caller_was_super(void);

/* Called between slices of 68000 time and while TOS waits. */
void machine_idle(void);
/* Interrupts, as the ST's hardware would raise them. False if the CPU
 * has them masked or one is still being handled. */
/* Run a routine of the program's now, from inside a TOS call (an AES
 * USERDEF object's drawing, say), in supervisor mode, with `len` bytes of
 * `block` copied onto the stack and their address as its one argument.
 * Gives back D0. */
int32_t machine_call(uint32_t func, const void *block, int len);
bool machine_mouse_packet(uint8_t header, int dx, int dy);
/* Every 20 ms, if the program has hooked them: Timer C (etv_timer) and the
 * vertical blank (its $70 handler and the VBL queue). Inside a TOS call
 * that waits, the handlers run there and then. */
void machine_tick(void);
/* A program in [lo, hi) has ended: put back vectors, etv_ routines and
 * VBL queue slots that still point into its memory, so nothing calls into
 * what is now free memory (TOS leaves them; MiNT does not). */
void machine_unhook(uint32_t lo, uint32_t hi);
/* A key went down or up (an ST scancode). Programs that read the keyboard
 * themselves, through $FFFC02, the $118 interrupt or Kbdvbase's ikbdsys,
 * get it as the IKBD would send it; Bconin gets keys as before. */
void machine_ikbd_key(uint8_t scan, bool down);
bool machine_ikbd_wanted(void);
/* How long a TOS wait of `timeout_ms` (-1: forever) may block before it
 * must call machine_tick. */
int machine_wait_slice(int timeout_ms);
/* Sleep inside a TOS call, running the program's interrupts meanwhile. */
void machine_sleep_us(uint64_t us);

void tos_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
