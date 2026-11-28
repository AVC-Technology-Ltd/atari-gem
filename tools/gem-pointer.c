/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * gem-pointer: drives the pointer through the virtual-pointer protocol so
 * GEM Desktop can be tested without a mouse (headless, CI, screenshots).
 *
 *   gem-pointer [-s WxH] abs X Y | down | up | click | dclick | wheel N | sleep MS ...
 */
#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

static struct wl_seat *seat;
static struct zwlr_virtual_pointer_manager_v1 *manager;

static void global(void *data, struct wl_registry *reg, uint32_t name,
		const char *iface, uint32_t version)
{
	if (strcmp(iface, wl_seat_interface.name) == 0)
		seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
	else if (strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name) == 0)
		manager = wl_registry_bind(reg, name,
			&zwlr_virtual_pointer_manager_v1_interface, 1);
}

static void global_remove(void *data, struct wl_registry *reg, uint32_t name) {}

static const struct wl_registry_listener reg_listener = {global, global_remove};

static uint32_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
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
	wl_display_roundtrip(d);
	wl_display_disconnect(d);
	return 0;
}
