/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The parts of TOS that gemrun reimplements in C.
 */
#ifndef GEMRUN_TOS_H
#define GEMRUN_TOS_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* GEMDOS error codes */
#define E_OK      0
#define ERROR    -1
#define EDRVNR   -2
#define EUNCMD   -3
#define EINVFN  -32
#define EFILNF  -33
#define EPTHNF  -34
#define ENHNDL  -35
#define EACCDN  -36
#define EIHNDL  -37
#define ENSMEM  -39
#define EIMBA   -40
#define EDRIVE  -46
#define ENMFIL  -49
#define E_RANGE -64  /* ERANGE in TOS; renamed to stay clear of errno.h */
#define EPLFMT  -66
#define EGSBF   -67

/* Basepage offsets */
#define BP_LOWTPA   0x00
#define BP_HITPA    0x04
#define BP_TBASE    0x08
#define BP_TLEN     0x0C
#define BP_DBASE    0x10
#define BP_DLEN     0x14
#define BP_BBASE    0x18
#define BP_BLEN     0x1C
#define BP_DTA      0x20
#define BP_PARENT   0x24
#define BP_ENV      0x2C
#define BP_DEVX     0x30
#define BP_DEFDRV   0x37
#define BP_CMDLIN   0x80
#define BP_SIZE     0x100

/* gemdos.c */
int32_t gemdos_call(void);
void gemdos_init(void);
/* Make `bp` the running process (sets p_run and the DTA). */
void gemdos_start(uint32_t bp);
/* Memory blocks (Malloc/Mfree/Mshrink); owner is a basepage address. */
uint32_t mem_alloc(uint32_t size, uint32_t owner);
uint32_t mem_largest(void);
int32_t mem_free_block(uint32_t addr);
int32_t mem_shrink(uint32_t addr, uint32_t size);
void mem_free_owner(uint32_t owner);
/* Load a program and return its basepage, or a negative GEMDOS error. */
int32_t prg_load(const char *host_path, const char *cmdline, uint32_t env,
	uint32_t parent);
/* The basepage of the program that is running now (also at p_run). */
extern uint32_t cur_basepage;

/* files.c: drives and paths */
#define MAX_DRIVES 26
bool drive_map(int drive, const char *host_dir);
void drive_set_default(int drive);
int drive_default(void);
uint32_t drive_bits(void);
const char *drive_host(int drive);     /* the host folder behind a drive */
/* Turn an Atari path into a host path. If `must_exist` the last component
 * is matched case-insensitively against the directory; otherwise only the
 * directories must exist. Returns 0 or a GEMDOS error. */
int path_to_host(const char *atari, char *host, int size, bool must_exist);
/* Make an Atari path (C:\FOO\BAR.PRG) for a host file, if it is on a drive. */
bool path_from_host(const char *host, char *atari, int size);
int32_t dgetpath(char *out, int size, int drive);
int32_t dsetpath(const char *atari);
/* Fsfirst / Fsnext fill the DTA at `dta`. */
int32_t fsfirst(uint32_t dta, const char *spec, uint16_t attr);
int32_t fsnext(uint32_t dta);
/* 8.3 names and TOS wildcards, as Fsfirst sees them */
bool tos_fits_83(const char *name);
bool tos_wild_match(const char *pattern, const char *name);
void host_dos_time(time_t t, uint16_t *time_out, uint16_t *date_out);

/* console.c */
/* UTF-8 for Atari characters 0x80-0xFF. */
extern const char *const atari_utf8[128];
void console_init(void);
void console_restore(void);
void console_restore_now(void);
void con_poll_keys(void);
bool bios_iorec_used(void);             /* the program asked for Iorec(1) */
void kbd_iorec_put(uint32_t key);       /* a key into the keyboard's IOREC */
void kbd_iorec_take(void);              /* Bconin took one */   /* async-signal-safe: the terminal only */
void con_out(uint8_t c);           /* through the VT52 emulation */
void con_write(const uint8_t *p, uint32_t n);
bool con_in_ready(void);
/* Blocking read of one key; returns the TOS scancode<<16 | ascii. */
uint32_t con_in(void);
void con_flush(void);

/* Programs started from the desktop (gemrun -w) have no terminal: their
 * console and screen memory are shown in a window (gem/screen.c). */
extern bool screen_window_mode;
/* -R gave an ST screen: GEM reports its size, not the desktop's */
extern bool st_screen_size;
bool screen_putc(uint8_t c);              /* false: no window to put it in */
bool screen_key(uint32_t *key, int timeout_ms);   /* scancode<<16 | ascii */
int screen_shift_state(void);             /* Kbshift bits */
void screen_set_rez(int rez);             /* Setscreen's resolution */
void screen_window_closed(void);
/* Wayland upkeep between slices of 68000 time, and alerts. */
bool wl_present(void);
void gem_idle(void);
bool gem_stuck_alert(const char *name, unsigned secs);   /* true: Wait */
void gem_crash_alert(const char *name, int bombs, const char *what, uint32_t pc);
const char *gemrun_program_name(void);

/* psg.c: the YM2149 sound chip, played through PulseAudio. */
void psg_select(int reg);
void psg_write(int value);
int psg_read(void);
uint32_t psg_dosound(uint32_t addr);
int psg_giaccess(int data, int reg);
void dma_snd_write(uint32_t addr, uint8_t value);   /* STE DMA sound */
uint8_t dma_snd_read(uint32_t addr);
void psg_tick(uint64_t now_us);          /* Dosound steps, DMA frame ends */
bool psg_dma_active(void);
bool psg_stop(void);

/* mfp.c: the 68901's interrupts and timers A, B and D */
void mfp_reset(void);
void mfp_update(uint64_t now_us);
uint8_t mfp_read(uint32_t addr, bool colour, bool dma_active);
void mfp_write(uint32_t addr, uint8_t value);
void mfp_set_acia(bool waiting);
void mfp_dma_frame_end(void);
int mfp_next(void);                      /* channel to take now, or -1 */
uint32_t mfp_vector(int channel);
uint64_t mfp_due_us(int channel);
void mfp_ack(int channel, bool in_service);
bool mfp_fast(void);
bool mfp_active(void);
void mfp_timer_b_line(void);
void mfp_enable(int channel, bool on);
bool mfp_timer_b_counting(void);

/* video.c: the shifter and the beam */
void video_reset(void);
uint8_t video_read(uint32_t addr);
void video_write(uint32_t addr, uint8_t value);
void video_advance(void);
int video_slice(int want);
bool video_wait_step(uint64_t us);
bool video_vbl_due(uint64_t us);
uint32_t video_frames(void);
uint32_t video_frame_us(void);
void video_render(uint32_t *px, int stride);
void video_dump(void);

/* main.c: floppy images behind drives, for direct sector access. Errors
 * are BIOS ones (EDRVNR, -8 sector not found, -13 write protected). */
int32_t disk_rw(int drive, bool write, uint32_t buf, uint32_t sector, uint32_t count);
int32_t disk_fill(int drive, uint32_t sector, uint32_t count, uint8_t value);
bool disk_geometry(int drive, int *sides, int *tracks, int *spt);
uint32_t disk_bpb(int drive);

/* bios.c */
int32_t bios_call(void);
int32_t xbios_call(void);

/* aes.c: TRAP #2 and Line-A. Not implemented yet beyond safe answers. */
void aes_vdi_call(void);
void linea_call(uint16_t opcode);
void linea_init(void);
void linea_screen(void);   /* Line-A screen size and sshiftmd for M.rez */

#endif
