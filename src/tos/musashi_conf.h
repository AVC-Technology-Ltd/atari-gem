/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Musashi build settings for gemrun. Musashi reads this file instead of its
 * own m68kconf.h (see MUSASHI_CNF in meson.build); anything not set here
 * falls back to the defaults in third_party/musashi/m68kconf.h.
 */
#ifndef GEMRUN_MUSASHI_CONF_H
#define GEMRUN_MUSASHI_CONF_H

/*
 * The operating system is written in C on the host, not in 68000 code.
 * Every TOS entry point (TRAP #1, #2, #13, #14, Line-A, the crash vectors)
 * points at a two-word stub in the fake ROM: ILLEGAL then RTE. Musashi hands
 * every ILLEGAL to tos_illegal_hook(), which runs the call natively when the
 * instruction sits in the stub area and lets the RTE return to the program.
 */
int tos_illegal_hook(int opcode);
#define M68K_ILLG_HAS_CALLBACK      2 /* M68K_OPT_SPECIFY_HANDLER */
#define M68K_ILLG_CALLBACK(opcode)  tos_illegal_hook(opcode)

/* A word or long access at an odd address bombs on a real 68000. */
#define M68K_EMULATE_ADDRESS_ERROR  1

/* GEMRUN_HISTORY keeps the last instructions run, for debugging. */
void tos_instr_hook(unsigned int pc);
#define M68K_INSTRUCTION_HOOK       2 /* M68K_OPT_SPECIFY_HANDLER */
#define M68K_INSTRUCTION_CALLBACK(pc) tos_instr_hook(pc)

#include "m68kconf.h"

#endif
