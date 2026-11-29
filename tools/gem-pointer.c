/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * gem-pointer: drives the pointer through the virtual-pointer protocol so
 * GEM Desktop can be tested without a mouse (headless, CI, screenshots).
 *
 *   gem-pointer [-s WxH] abs X Y | down | up | click | dclick | wheel N | sleep MS
 *               | type TEXT | key [ctrl+]NAME ...
 *
 * type takes letters, digits, space and simple punctuation; key takes a
 * letter or enter, backspace, escape, tab, up, down, left or right.
 */
#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include <sys/mman.h>
#include <xkbcommon/xkbcommon.h>
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"

static struct wl_seat *seat;
static struct zwlr_virtual_pointer_manager_v1 *manager;
static struct zwp_virtual_keyboard_manager_v1 *kbd_manager;
static struct zwp_virtual_keyboard_v1 *kbd;

static void global(void *data, struct wl_registry *reg, uint32_t name,
		const char *iface, uint32_t version)
{
	if (strcmp(iface, wl_seat_interface.name) == 0)
		seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
	else if (strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name) == 0)
		manager = wl_registry_bind(reg, name,
			&zwlr_virtual_pointer_manager_v1_interface, 1);
	else if (strcmp(iface, zwp_virtual_keyboard_manager_v1_interface.name) == 0)
		kbd_manager = wl_registry_bind(reg, name,
			&zwp_virtual_keyboard_manager_v1_interface, 1);
}

static void global_remove(void *data, struct wl_registry *reg, uint32_t name) {}

static const struct wl_registry_listener reg_listener = {global, global_remove};

static uint32_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- keyboard ---- */

static bool keyboard_init(void)
{
	if (kbd)
		return true;
	if (!kbd_manager) {
		fprintf(stderr, "compositor lacks virtual keyboard support\n");
		return false;
	}
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_rule_names names = {.layout = "us"};
	struct xkb_keymap *km = ctx ? xkb_keymap_new_from_names(ctx, &names, 0) : NULL;
	char *text = km ? xkb_keymap_get_as_string(km, XKB_KEYMAP_FORMAT_TEXT_V1) : NULL;
	if (!text)
		return false;
	size_t size = strlen(text) + 1;
	int fd = memfd_create("keymap", 0);
	if (fd < 0 || write(fd, text, size) != (ssize_t)size)
		return false;
	kbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(kbd_manager, seat);
	zwp_virtual_keyboard_v1_keymap(kbd, XKB_KEYMAP_FORMAT_TEXT_V1, fd, (uint32_t)size);
	free(text);
	xkb_keymap_unref(km);
	xkb_context_unref(ctx);
	return true;
}

static void press(struct wl_display *d, int code, bool shift, bool ctrl)
{
	uint32_t mods = (shift ? 1u : 0u) | (ctrl ? 4u : 0u);
	if (mods)
		zwp_virtual_keyboard_v1_modifiers(kbd, mods, 0, 0, 0);
	zwp_virtual_keyboard_v1_key(kbd, now_ms(), (uint32_t)code, 1);
	wl_display_flush(d);
	usleep(20000);
	zwp_virtual_keyboard_v1_key(kbd, now_ms(), (uint32_t)code, 0);
	if (mods)
		zwp_virtual_keyboard_v1_modifiers(kbd, 0, 0, 0, 0);
	wl_display_flush(d);
	usleep(20000);
}

static int letter_code(char c)
{
	static const int letters[26] = {KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F,
		KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P,
		KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z};
	static const int digits[10] = {KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5,
		KEY_6, KEY_7, KEY_8, KEY_9};
	if (c >= 'a' && c <= 'z')
		return letters[c - 'a'];
	if (c >= 'A' && c <= 'Z')
		return letters[c - 'A'];
	if (c >= '0' && c <= '9')
		return digits[c - '0'];
	switch (c) {
	case ' ': return KEY_SPACE;
	case '.': return KEY_DOT;
	case ',': return KEY_COMMA;
	case '-': return KEY_MINUS;
	case '/': return KEY_SLASH;
	case '!': return KEY_1;
	}
	return -1;
}

static int named_key(const char *n)
{
	static const struct { const char *name; int code; } keys[] = {
		{"enter", KEY_ENTER}, {"backspace", KEY_BACKSPACE}, {"escape", KEY_ESC},
		{"tab", KEY_TAB}, {"up", KEY_UP}, {"down", KEY_DOWN},
		{"left", KEY_LEFT}, {"right", KEY_RIGHT},
	};
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (strcmp(n, keys[i].name) == 0)
			return keys[i].code;
	return n[0] && !n[1] ? letter_code(n[0]) : -1;
}

int main(int argc, char *argv[])
{
	uint32_t w = 1280, h = 720;
	int i = 1;
	if (argc > 2 && strcmp(argv[1], "-s") == 0) {
		sscanf(argv[2], "%ux%u", &w, &h);
		i = 3;
	}
	struct wl_display *d = wl_display_connect(NULL);
	if (!d) {
		fprintf(stderr, "cannot connect to Wayland\n");
		return 1;
	}
	struct wl_registry *reg = wl_display_get_registry(d);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(d);
	if (!manager) {
		fprintf(stderr, "compositor lacks virtual pointer support\n");
		return 1;
	}
	struct zwlr_virtual_pointer_v1 *p =
		zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager, seat);
	for (; i < argc; i++) {
		const char *c = argv[i];
		if (strcmp(c, "abs") == 0 && i + 2 < argc) {
			zwlr_virtual_pointer_v1_motion_absolute(p, now_ms(),
				atoi(argv[i + 1]), atoi(argv[i + 2]), w, h);
			i += 2;
		} else if (strcmp(c, "down") == 0 || strcmp(c, "up") == 0) {
			zwlr_virtual_pointer_v1_button(p, now_ms(), BTN_LEFT,
				strcmp(c, "down") == 0 ? WL_POINTER_BUTTON_STATE_PRESSED :
				WL_POINTER_BUTTON_STATE_RELEASED);
		} else if (strcmp(c, "click") == 0 || strcmp(c, "dclick") == 0) {
			int n = strcmp(c, "click") == 0 ? 1 : 2;
			for (int k = 0; k < n; k++) {
				zwlr_virtual_pointer_v1_button(p, now_ms(), BTN_LEFT,
					WL_POINTER_BUTTON_STATE_PRESSED);
				zwlr_virtual_pointer_v1_frame(p);
				zwlr_virtual_pointer_v1_button(p, now_ms(), BTN_LEFT,
					WL_POINTER_BUTTON_STATE_RELEASED);
				zwlr_virtual_pointer_v1_frame(p);
				wl_display_flush(d);
				usleep(60000);
			}
		} else if (strcmp(c, "wheel") == 0 && i + 1 < argc) {
			zwlr_virtual_pointer_v1_axis(p, now_ms(), WL_POINTER_AXIS_VERTICAL_SCROLL,
				wl_fixed_from_int(atoi(argv[++i])));
		} else if (strcmp(c, "type") == 0 && i + 1 < argc) {
			if (!keyboard_init())
				return 1;
			for (const char *t = argv[++i]; *t; t++) {
				int code = letter_code(*t);
				if (code >= 0)
					press(d, code, (*t >= 'A' && *t <= 'Z') || *t == '!', false);
			}
			continue;
		} else if (strcmp(c, "key") == 0 && i + 1 < argc) {
			if (!keyboard_init())
				return 1;
			const char *n = argv[++i];
			bool ctrl = strncmp(n, "ctrl+", 5) == 0;
			int code = named_key(ctrl ? n + 5 : n);
			if (code < 0) {
				fprintf(stderr, "unknown key %s\n", n);
				return 1;
			}
			press(d, code, false, ctrl);
			continue;
		} else if (strcmp(c, "sleep") == 0 && i + 1 < argc) {
			wl_display_flush(d);
			usleep(atoi(argv[++i]) * 1000);
			continue;
		} else {
			fprintf(stderr, "unknown command %s\n", c);
			return 1;
		}
		zwlr_virtual_pointer_v1_frame(p);
		wl_display_flush(d);
		usleep(30000);
	}
	wl_display_roundtrip(d);
	zwlr_virtual_pointer_v1_destroy(p);
	if (kbd)
		zwp_virtual_keyboard_v1_destroy(kbd);
	wl_display_roundtrip(d);
	wl_display_disconnect(d);
	return 0;
}
