/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * Small shims so GEM Desktop builds against wlroots 0.17 (Ubuntu 24.04,
 * used for development) and 0.18 (Debian / Raspberry Pi OS Trixie, the
 * real target).
 */
#ifndef GEM_COMPAT_H
#define GEM_COMPAT_H

#include <wlr/version.h>

#define GEM_WLR_AT_LEAST(minor) \
	(WLR_VERSION_MAJOR > 0 || WLR_VERSION_MINOR >= (minor))

#if GEM_WLR_AT_LEAST(18)
#define GEM_BUTTON_PRESSED WL_POINTER_BUTTON_STATE_PRESSED
#define GEM_AXIS_VERTICAL WL_POINTER_AXIS_VERTICAL_SCROLL
#define GEM_AXIS_EXTRA(ev) , (ev)->relative_direction
#define GEM_OUTPUT_LAYOUT_CREATE(display) wlr_output_layout_create(display)
#define GEM_BACKEND_AUTOCREATE(display, session) \
	wlr_backend_autocreate(wl_display_get_event_loop(display), (session))
#else
#define GEM_BUTTON_PRESSED WLR_BUTTON_PRESSED
#define GEM_AXIS_VERTICAL WLR_AXIS_ORIENTATION_VERTICAL
#define GEM_AXIS_EXTRA(ev)
#define GEM_OUTPUT_LAYOUT_CREATE(display) wlr_output_layout_create()
#define GEM_BACKEND_AUTOCREATE(display, session) \
	wlr_backend_autocreate((display), (session))
#endif

#endif
