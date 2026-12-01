/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The TOS console on a Linux terminal: VT52 escapes become ANSI ones, the
 * Atari character set becomes UTF-8, and keys get ST scancodes.
 */
#define _GNU_SOURCE
#include "tos.h"
#include "machine.h"
#ifdef HAVE_GEM
#include "gem/gem.h"
#endif

#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static bool out_tty, in_tty, raw_on;
static struct termios saved;
bool screen_window_mode;
bool st_screen_size;

#ifndef HAVE_GEM
/* Without GEM there are no windows: everything stays on the terminal. */
bool screen_putc(uint8_t c) { (void)c; return false; }
bool screen_key(uint32_t *key, int timeout_ms) { (void)key; (void)timeout_ms; return false; }
int screen_shift_state(void) { return 0; }
void screen_set_rez(int rez)
{
	if (rez >= 0 && rez <= 2) {
		M.rez = rez;
		linea_screen();
	}
}
void screen_window_closed(void) {}
bool wl_present(void) { return false; }
void gem_idle(void) {}
bool gem_stuck_alert(const char *name, unsigned secs) { (void)name; (void)secs; return false; }
void gem_crash_alert(const char *name, int bombs, const char *what, uint32_t pc)
{
	(void)name; (void)bombs; (void)what; (void)pc;
}
#endif

/* Atari ST characters 0x80-0xFF. */
const char *const atari_utf8[128] = {
	"Ç","ü","é","â","ä","à","å","ç","ê","ë","è","ï","î","ì","Ä","Å",
	"É","æ","Æ","ô","ö","ò","û","ù","ÿ","Ö","Ü","¢","£","¥","ß","ƒ",
	"á","í","ó","ú","ñ","Ñ","ª","º","¿","⌐","¬","½","¼","¡","«","»",
	"ã","õ","Ø","ø","œ","Œ","À","Ã","Õ","¨","´","†","¶","©","®","™",
	"ĳ","Ĳ","א","ב","ג","ד","ה","ו","ז","ח","ט","י","כ","ל","מ","נ",
	"ס","ע","פ","צ","ק","ר","ש","ת","ן","ך","ם","ף","ץ","§","∧","∞",
	"α","β","Γ","π","Σ","σ","µ","τ","Φ","Θ","Ω","δ","∮","ϕ","∈","∩",
	"≡","±","≥","≤","⌠","⌡","÷","≈","°","•","·","√","ⁿ","²","³","¯",
};

void console_init(void)
{
	out_tty = isatty(STDOUT_FILENO);
	in_tty = isatty(STDIN_FILENO);
	if (in_tty && tcgetattr(STDIN_FILENO, &saved) == 0) {
		struct termios t = saved;
		/* Keys arrive one at a time with no echo; Return gives CR as on
		 * the ST. Ctrl+C still stops gemrun. */
		t.c_lflag &= (tcflag_t)~(ICANON | ECHO | IEXTEN);
		t.c_iflag &= (tcflag_t)~(ICRNL | INLCR | IXON);
		t.c_cc[VMIN] = 1;
		t.c_cc[VTIME] = 0;
		if (out_tty)
			t.c_oflag &= (tcflag_t)~OPOST; /* LF is a bare line feed */
		if (tcsetattr(STDIN_FILENO, TCSANOW, &t) == 0)
			raw_on = true;
	}
}

void console_restore(void)
{
	con_flush();
	if (raw_on) {
		tcsetattr(STDIN_FILENO, TCSANOW, &saved);
		raw_on = false;
	}
}

/* From a signal handler: only put the terminal back. */
void console_restore_now(void)
{
	if (raw_on)
		tcsetattr(STDIN_FILENO, TCSANOW, &saved);
}

void con_flush(void)
{
	fflush(stdout);
}

/* ---- output ---- */

static int esc_state;     /* 0, or the byte after ESC, or Y row/col */
static int esc_row;

static void put(const char *s)
{
	if (out_tty)
		fputs(s, stdout);
}

static void vt52(uint8_t c)
{
	switch (c) {
	case 'A': put("\033[A"); break;
	case 'B': put("\033[B"); break;
	case 'C': put("\033[C"); break;
	case 'D': put("\033[D"); break;
	case 'E': put("\033[H\033[2J"); break;
	case 'H': put("\033[H"); break;
	case 'I': put("\033M"); break;
	case 'J': put("\033[J"); break;
	case 'K': put("\033[K"); break;
	case 'L': put("\033[L"); break;
	case 'M': put("\033[M"); break;
	case 'd': put("\033[1J"); break;
	case 'e': put("\033[?25h"); break;
	case 'f': put("\033[?25l"); break;
	case 'j': put("\0337"); break;
	case 'k': put("\0338"); break;
	case 'l': put("\033[2K\r"); break;
	case 'o': put("\033[1K"); break;
	case 'p': put("\033[7m"); break;
	case 'q': put("\033[27m"); break;
	case 'v': put("\033[?7h"); break;
	case 'w': put("\033[?7l"); break;
	case 'Y': esc_state = 'Y'; return;
	case 'b': case 'c': esc_state = c; return; /* colour: ignored */
	default: break;
	}
	esc_state = 0;
}

void con_out(uint8_t c)
{
	if (screen_window_mode && screen_putc(c))
		return;
	if (esc_state == 27) {
		esc_state = 0;
		vt52(c);
		return;
	}
	if (esc_state == 'Y') {
		esc_row = c - 32;
		esc_state = 'y';
		return;
	}
	if (esc_state == 'y') {
		char buf[24];
		snprintf(buf, sizeof(buf), "\033[%d;%dH", esc_row + 1, c - 32 + 1);
		put(buf);
		esc_state = 0;
		return;
	}
	if (esc_state == 'b' || esc_state == 'c') {
		esc_state = 0;
		return;
	}
	if (c == 27) {
		esc_state = 27;
		return;
	}
	if (c >= 0x80) {
		fputs(atari_utf8[c - 0x80], stdout);
		return;
	}
	if (c == '\r') {
		/* Piped output gets Unix line ends: drop the CR of CR LF. */
		if (out_tty)
			fputc('\r', stdout);
		return;
	}
	if (c >= 0x20 || c == '\n' || c == '\t' || c == '\b' || c == 7)
		fputc(c, stdout);
}

void con_write(const uint8_t *p, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++)
		con_out(p[i]);
}

/* ---- input ---- */

static uint32_t pending[16];
static int npending;
static int eof_count;

static const uint8_t ascii_scan[128] = {
	['1'] = 0x02, ['!'] = 0x02, ['2'] = 0x03, ['@'] = 0x03, ['3'] = 0x04,
	['#'] = 0x04, ['4'] = 0x05, ['$'] = 0x05, ['5'] = 0x06, ['%'] = 0x06,
	['6'] = 0x07, ['^'] = 0x07, ['7'] = 0x08, ['&'] = 0x08, ['8'] = 0x09,
	['*'] = 0x09, ['9'] = 0x0A, ['('] = 0x0A, ['0'] = 0x0B, [')'] = 0x0B,
	['-'] = 0x0C, ['_'] = 0x0C, ['='] = 0x0D, ['+'] = 0x0D, ['`'] = 0x29,
	['~'] = 0x29, ['q'] = 0x10, ['w'] = 0x11, ['e'] = 0x12, ['r'] = 0x13,
	['t'] = 0x14, ['y'] = 0x15, ['u'] = 0x16, ['i'] = 0x17, ['o'] = 0x18,
	['p'] = 0x19, ['['] = 0x1A, ['{'] = 0x1A, [']'] = 0x1B, ['}'] = 0x1B,
	['a'] = 0x1E, ['s'] = 0x1F, ['d'] = 0x20, ['f'] = 0x21, ['g'] = 0x22,
	['h'] = 0x23, ['j'] = 0x24, ['k'] = 0x25, ['l'] = 0x26, [';'] = 0x27,
	[':'] = 0x27, ['\''] = 0x28, ['"'] = 0x28, ['\\'] = 0x2B, ['|'] = 0x2B,
	['z'] = 0x2C, ['x'] = 0x2D, ['c'] = 0x2E, ['v'] = 0x2F, ['b'] = 0x30,
	['n'] = 0x31, ['m'] = 0x32, [','] = 0x33, ['<'] = 0x33, ['.'] = 0x34,
	['>'] = 0x34, ['/'] = 0x35, ['?'] = 0x35, [' '] = 0x39, ['\r'] = 0x1C,
	['\t'] = 0x0F, [27] = 0x01, [8] = 0x0E,
};

static uint32_t key(uint8_t ascii)
{
	uint8_t a = ascii;
	uint8_t scan = 0;
	if (a >= 'A' && a <= 'Z')
		scan = ascii_scan[a - 'A' + 'a'];
	else if (a >= 1 && a <= 26 && a != 8 && a != 9 && a != 13)
		scan = ascii_scan['a' + a - 1]; /* Ctrl+letter */
	else if (a < 128)
		scan = ascii_scan[a];
	return (uint32_t)scan << 16 | a;
}

static int read_byte(int timeout_ms)
{
	/* A program with timer or VBL routines gets them run every 20 ms
	 * while it waits for a key. */
	uint64_t end = machine_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 0);
	for (;;) {
		int left = timeout_ms;
		if (timeout_ms > 0) {
			uint64_t now = machine_now_ms();
			left = now < end ? (int)(end - now) : 0;
		}
		int slice = machine_wait_slice(left);
		if (slice < 0)
			break;
		struct pollfd p = {.fd = STDIN_FILENO, .events = POLLIN};
		int r = poll(&p, 1, slice);
		if (r > 0)
			break;
		if (r < 0 || slice == left || !M.running)
			return -1;
		machine_tick();
	}
	uint8_t c;
	ssize_t n = read(STDIN_FILENO, &c, 1);
	if (n == 1)
		return c;
	return -2; /* end of input */
}

/* Read one host key, turning ANSI escape sequences into ST keys. */
/* A key from the terminal: for Bconin, and as a press and a release for
 * programs that read the keyboard themselves. */
static void add_key(uint32_t k)
{
	pending[npending++] = k;
	kbd_iorec_put(k);
}

static void push(uint32_t k)
{
	add_key(k);
	uint8_t scan = (uint8_t)(k >> 16);
	machine_ikbd_key(scan, true);
	machine_ikbd_key(scan, false);
}

static bool fetch_key(int timeout_ms)
{
	int c = read_byte(timeout_ms);
	if (c == -1)
		return false;
	if (c == -2 && screen_window_mode && wl_present()) {
		/* in a window the keyboard is the window's: stdin running out
		 * (a desktop started with < /dev/null) means nothing */
		eof_count = 1;
		return false;
	}
	if (c == -2) {
		/* Input ran out (piped). Give Return a few times so "press a key"
		 * prompts end, then stop the program instead of spinning. */
		if (++eof_count > 64) {
			tos_log("input ended; stopping the program");
			machine_exit(0);
		}
		add_key(key('\r'));   /* not typed: no IKBD bytes */
		return true;
	}
	if (c == '\n')
		c = '\r';
	if (c == 0x7F)
		c = 8;
	if (c == 27 && in_tty) {
		int c1 = read_byte(30);
		if (c1 < 0) {
			push(key(27));
			return true;
		}
		int c2 = read_byte(30);
		uint32_t k = 0;
		if (c1 == '[' || c1 == 'O') {
			switch (c2) {
			case 'A': k = 0x48 << 16; break;   /* up */
			case 'B': k = 0x50 << 16; break;   /* down */
			case 'C': k = 0x4D << 16; break;   /* right */
			case 'D': k = 0x4B << 16; break;   /* left */
			case 'H': k = 0x47 << 16; break;   /* Clr/Home */
			case 'P': case 'Q': case 'R': case 'S':
				k = (uint32_t)(0x3B + c2 - 'P') << 16; /* F1-F4 */
				break;
			case '2': case '3': case '5': case '6': {
				int c3 = read_byte(30);
				if (c2 == '2' && c3 == '~') k = 0x52 << 16;       /* Insert */
				else if (c2 == '3' && c3 == '~') k = 0x53 << 16 | 0x7F; /* Delete */
				else if (c2 == '5' && c3 == '~') k = 0x62 << 16;  /* PgUp: Help */
				else if (c2 == '6' && c3 == '~') k = 0x61 << 16;  /* PgDn: Undo */
				break;
			}
			default: break;
			}
		}
		if (k) {
			push(k);
			return true;
		}
		push(key(27));
		if (c1 >= 0 && npending < 16)
			push(key((uint8_t)c1));
		if (c2 >= 0 && npending < 16)
			push(key((uint8_t)c2));
		return true;
	}
	push(key((uint8_t)c));
	return true;
}

/* Between slices: a program reading the keyboard itself never calls
 * Bconin, so take what the terminal typed for it. */
void con_poll_keys(void)
{
	if (npending >= 12 || !(machine_ikbd_wanted() || bios_iorec_used()))
		return;
	if (screen_window_mode && !in_tty) {
#ifdef HAVE_GEM
		uint32_t k;
		/* a GEM program's keys are for evnt_keybd and evnt_multi */
		if (!aes_app_inited() && wl_present() && screen_key(&k, 0))
			add_key(k);
#endif
	} else if (!eof_count) {
		fetch_key(0);
	}
}

bool con_in_ready(void)
{
	con_flush();
	if (npending)
		return true;
	if (screen_window_mode && !in_tty) {
		uint32_t k;
		if (screen_key(&k, 0)) {
			add_key(k);
			return true;
		}
		if (wl_present())
			return false;
	}
	return fetch_key(0);
}

uint32_t con_in(void)
{
	con_flush();
	if (screen_window_mode && !in_tty && !npending) {
		uint32_t k;
		while (M.running && !npending) {
			if (screen_key(&k, -1))
				add_key(k);
			else if (!wl_present())
				break;
		}
		if (!M.running)
			return 0;
	}
	while (!npending) {
		if (!M.running)
			return 0;
		fetch_key(-1);
	}
	uint32_t k = pending[0];
	memmove(pending, pending + 1, (size_t)--npending * sizeof(pending[0]));
	kbd_iorec_take();
	return k;
}
