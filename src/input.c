/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <stdlib.h>
#include <string.h>

#include <linux/input-event-codes.h>
#include <wlr/backend.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>

#include "compat.h"
#include "server.h"

struct gem_keyboard {
	struct wl_list link;
	struct server *server;
	struct wlr_keyboard *wlr;
	struct wl_listener modifiers, key, destroy;
};

void set_cursor(struct server *s, const char *name)
{
	if (s->cursor_name && strcmp(s->cursor_name, name) == 0)
		return;
	s->cursor_name = name;
	wlr_cursor_set_xcursor(s->cursor, s->xcursor, name);
}

static const char *edge_cursor(uint32_t e)
{
	switch (e) {
	case WLR_EDGE_TOP: return "n-resize";
	case WLR_EDGE_BOTTOM: return "s-resize";
	case WLR_EDGE_LEFT: return "w-resize";
	case WLR_EDGE_RIGHT: return "e-resize";
	case WLR_EDGE_TOP | WLR_EDGE_LEFT: return "nw-resize";
	case WLR_EDGE_TOP | WLR_EDGE_RIGHT: return "ne-resize";
	case WLR_EDGE_BOTTOM | WLR_EDGE_LEFT: return "sw-resize";
	case WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT: return "se-resize";
	default: return "default";
	}
}

/* ---- keyboard ----------------------------------------------------------- */

static bool compositor_key(struct server *s, xkb_keysym_t sym, uint32_t mods)
{
	bool alt = mods & WLR_MODIFIER_ALT, ctrl = mods & WLR_MODIFIER_CTRL;
	if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
		if (s->session)
			wlr_session_change_vt(s->session, sym - XKB_KEY_XF86Switch_VT_1 + 1);
		return true;
	}
	if (ctrl && alt && sym == XKB_KEY_BackSpace) {
		server_quit(s);
		return true;
	}
	if (ctrl && alt && (sym == XKB_KEY_t || sym == XKB_KEY_T)) {
		spawn(s->cfg.terminal);
		return true;
	}
	if (alt && sym == XKB_KEY_Tab) {
		focus_next(s);
		return true;
	}
	if (alt && sym == XKB_KEY_F4) {
		if (s->focused)
			gwin_close(s->focused, "Alt+F4");
		return true;
	}
	if (alt && sym == XKB_KEY_F10) {
		if (s->focused)
			gwin_toggle_maximize(s->focused);
		return true;
	}
	if (s->open_menu >= 0 && sym == XKB_KEY_Escape) {
		menubar_close(s);
		return true;
	}
	if (s->grab == GRAB_ICON_DRAG && sym == XKB_KEY_Escape) {
		drag_cancel(s);
		return true;
	}
	return false;
}

static bool internal_key(struct server *s, xkb_keysym_t sym, uint32_t mods)
{
	struct gwin *w = s->focused;
	bool ctrl = mods & WLR_MODIFIER_CTRL;
	if (ctrl && (sym == XKB_KEY_w || sym == XKB_KEY_W) && w) {
		run_command(s, CMD_CLOSE_WINDOW, 0);
		return true;
	}
	if (ctrl && (sym == XKB_KEY_i || sym == XKB_KEY_I)) {
		run_command(s, CMD_INFO, 0);
		return true;
	}
	if (ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N)) {
		run_command(s, CMD_NEW_FOLDER, 0);
		return true;
	}
	if (ctrl && (sym == XKB_KEY_q || sym == XKB_KEY_Q)) {
		run_command(s, CMD_QUIT, 0);
		return true;
	}
	if (w && w->type == GWIN_ALERT)
		return alert_key(w, sym);
	if (w && w->type == GWIN_FOLDER)
		return folder_key(w, sym, mods);
	/* the desktop itself has focus */
	if (sym == XKB_KEY_Return) {
		for (int i = 0; i < s->n_desk; i++)
			if (s->desk[i].selected)
				desktop_open(s, i);
		return true;
	}
	return false;
}

static void kb_key(struct wl_listener *l, void *data)
{
	struct gem_keyboard *kb = wl_container_of(l, kb, key);
	struct server *s = kb->server;
	struct wlr_keyboard_key_event *ev = data;
	uint32_t keycode = ev->keycode + 8;
	const xkb_keysym_t *syms;
	int n = xkb_state_key_get_syms(kb->wlr->xkb_state, keycode, &syms);
	uint32_t mods = wlr_keyboard_get_modifiers(kb->wlr);
	bool handled = false;
	if (ev->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		for (int i = 0; i < n && !handled; i++)
			handled = compositor_key(s, syms[i], mods);
		bool client_focused = s->focused && s->focused->type == GWIN_CLIENT;
		if (!handled && !client_focused) {
			for (int i = 0; i < n && !handled; i++)
				handled = internal_key(s, syms[i], mods);
			handled = true;  /* never leak keys to an unfocused client */
		}
	}
	if (!handled) {
		wlr_seat_set_keyboard(s->seat, kb->wlr);
		wlr_seat_keyboard_notify_key(s->seat, ev->time_msec, ev->keycode,
			ev->state);
	}
}

static void kb_modifiers(struct wl_listener *l, void *data)
{
	(void)data;
	struct gem_keyboard *kb = wl_container_of(l, kb, modifiers);
	wlr_seat_set_keyboard(kb->server->seat, kb->wlr);
	wlr_seat_keyboard_notify_modifiers(kb->server->seat, &kb->wlr->modifiers);
}

static void kb_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct gem_keyboard *kb = wl_container_of(l, kb, destroy);
	wl_list_remove(&kb->modifiers.link);
	wl_list_remove(&kb->key.link);
	wl_list_remove(&kb->destroy.link);
	wl_list_remove(&kb->link);
	free(kb);
}

static void add_keyboard(struct server *s, struct wlr_keyboard *wlr)
{
	struct gem_keyboard *kb = calloc(1, sizeof(*kb));
	if (!kb)
		return;
	kb->server = s;
	kb->wlr = wlr;
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	/* honours XKB_DEFAULT_LAYOUT etc. from the environment */
	struct xkb_keymap *keymap = xkb_keymap_new_from_names(ctx, NULL,
		XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (keymap)
		wlr_keyboard_set_keymap(wlr, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(ctx);
	wlr_keyboard_set_repeat_info(wlr, 25, 600);

	kb->modifiers.notify = kb_modifiers;
	wl_signal_add(&wlr->events.modifiers, &kb->modifiers);
	kb->key.notify = kb_key;
	wl_signal_add(&wlr->events.key, &kb->key);
	kb->destroy.notify = kb_destroy;
	wl_signal_add(&wlr->base.events.destroy, &kb->destroy);
	wlr_seat_set_keyboard(s->seat, wlr);
	wl_list_insert(&s->keyboards, &kb->link);
}

static void update_caps(struct server *s)
{
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&s->keyboards))
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	wlr_seat_set_capabilities(s->seat, caps);
}

static void new_input(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_input);
	struct wlr_input_device *dev = data;
	switch (dev->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		add_keyboard(s, wlr_keyboard_from_input_device(dev));
		break;
	case WLR_INPUT_DEVICE_POINTER:
		wlr_cursor_attach_input_device(s->cursor, dev);
		break;
	default:
		break;
	}
	update_caps(s);
}

static void new_vkbd(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_vkbd);
	struct wlr_virtual_keyboard_v1 *vk = data;
	add_keyboard(s, &vk->keyboard);
	update_caps(s);
}

static void new_vptr(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_vptr);
	struct wlr_virtual_pointer_v1_new_pointer_event *ev = data;
	wlr_cursor_attach_input_device(s->cursor, &ev->new_pointer->pointer.base);
}

/* ---- pointer ------------------------------------------------------------ */

static void do_grab_motion(struct server *s)
{
	struct gwin *win = s->grab_win;
	double dx = s->cursor->x - s->grab_x, dy = s->cursor->y - s->grab_y;
	if (s->grab == GRAB_MOVE) {
		int y = s->grab_box.y + dy;
		if (y < s->screen.y + MENU_H)
			y = s->screen.y + MENU_H;   /* keep title bars reachable */
		gwin_set_pos(win, s->grab_box.x + dx, y);
		return;
	}
	if (s->grab == GRAB_RESIZE) {
		struct wlr_box b = s->grab_box;
		int x = b.x, y = b.y, w = b.width, h = b.height;
		if (s->grab_edges & WLR_EDGE_RIGHT)
			w = b.width + dx;
		if (s->grab_edges & WLR_EDGE_BOTTOM)
			h = b.height + dy;
		if (s->grab_edges & WLR_EDGE_LEFT) {
			w = b.width - dx;
			if (w < 120)
				w = 120;
			x = b.x + b.width - w;
		}
		if (s->grab_edges & WLR_EDGE_TOP) {
			h = b.height - dy;
			if (h < 60)
				h = 60;
			y = b.y + b.height - h;
		}
		if (w < 120)
			w = 120;
		if (h < 60)
			h = 60;
		gwin_set_pos(win, x, y);
		gwin_set_size(win, w, h);
	}
}

void cursor_refresh(struct server *s, uint32_t time)
{
	double x = s->cursor->x, y = s->cursor->y;
	switch (s->grab) {
	case GRAB_MOVE:
	case GRAB_RESIZE:
		do_grab_motion(s);
		return;
	case GRAB_ICON_DRAG:
		drag_motion(s, x, y);
		return;
	case GRAB_ALERT_BUTTON:
	case GRAB_CLOSE_BOX:
	case GRAB_FULL_BOX:
		return;
	case GRAB_NONE:
		break;
	}

	if (menubar_wants_pointer(s, x, y)) {
		menubar_motion(s, x, y);
		set_cursor(s, "default");
		wlr_seat_pointer_clear_focus(s->seat);
		return;
	}
	if (s->open_menu >= 0)
		menubar_motion(s, x, y);

	struct hit hit;
	if (hit_test(s, x, y, &hit) && hit.surface) {
		wlr_seat_pointer_notify_enter(s->seat, hit.surface, hit.sx, hit.sy);
		wlr_seat_pointer_notify_motion(s->seat, time, hit.sx, hit.sy);
		s->cursor_name = NULL;  /* the client sets its own */
		return;
	}
	wlr_seat_pointer_clear_focus(s->seat);
	if (hit.win && (hit.part == PART_EDGE || hit.part == PART_SIZEBOX))
		set_cursor(s, edge_cursor(hit.edges));
	else
		set_cursor(s, "default");
}

static void cursor_motion(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, cursor_motion);
	struct wlr_pointer_motion_event *ev = data;
	wlr_cursor_move(s->cursor, &ev->pointer->base, ev->delta_x, ev->delta_y);
	cursor_refresh(s, ev->time_msec);
}

static void cursor_motion_abs(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, cursor_motion_abs);
	struct wlr_pointer_motion_absolute_event *ev = data;
	wlr_cursor_warp_absolute(s->cursor, &ev->pointer->base, ev->x, ev->y);
	cursor_refresh(s, ev->time_msec);
}

static uint32_t current_mods(struct server *s)
{
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
	return kb ? wlr_keyboard_get_modifiers(kb) : 0;
}

static void end_grab(struct server *s, double x, double y)
{
	struct hit hit;
	enum grab_mode g = s->grab;
	struct gwin *win = s->grab_win;
	s->grab = GRAB_NONE;
	s->grab_win = NULL;
	switch (g) {
	case GRAB_ICON_DRAG:
		drag_end(s, x, y);
		break;
	case GRAB_ALERT_BUTTON:
		if (win)
			alert_button(win, x - win->x - BORDER, y - win->y - FRAME_TOP, false);
		break;
	case GRAB_CLOSE_BOX:
	case GRAB_FULL_BOX:
		if (win && hit_test(s, x, y, &hit) && hit.win == win &&
				hit.part == (g == GRAB_CLOSE_BOX ? PART_CLOSE : PART_FULL)) {
			if (g == GRAB_FULL_BOX)
				gwin_toggle_maximize(win);
			else if (win->type == GWIN_FOLDER)
				folder_go_up(win);
			else
				gwin_close(win, "its close box");
		}
		break;
	default:
		break;
	}
}

static void cursor_button(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, cursor_button);
	struct wlr_pointer_button_event *ev = data;
	double x = s->cursor->x, y = s->cursor->y;
	bool pressed = ev->state == GEM_BUTTON_PRESSED;

	if (!pressed && s->grab != GRAB_NONE) {
		end_grab(s, x, y);
		cursor_refresh(s, ev->time_msec);
		return;
	}
	if (s->grab != GRAB_NONE)
		return;

	/* the menu bar and any open menu come first */
	if (menubar_wants_pointer(s, x, y) || s->open_menu >= 0) {
		if (menubar_button(s, x, y, pressed))
			return;
	}

	struct hit hit;
	bool on_win = hit_test(s, x, y, &hit);
	if (!on_win) {
		if (pressed)
			gwin_unfocus(s);
		if (ev->button == BTN_LEFT)
			desktop_button(s, x, y, pressed, ev->time_msec);
		return;
	}

	struct gwin *win = hit.win;
	uint32_t mods = current_mods(s);
	if (pressed)
		desktop_clear_selection(s);
	if (pressed && win != s->focused)
		gwin_focus(win);
	else if (pressed)
		gwin_raise(win);

	/* Super or Alt + drag moves any window */
	if (pressed && (mods & (WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO))) {
		if (ev->button == BTN_LEFT) {
			gwin_begin_grab(win, GRAB_MOVE, 0);
			return;
		}
		if (ev->button == BTN_RIGHT) {
			gwin_begin_grab(win, GRAB_RESIZE, WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM);
			return;
		}
	}

	if (hit.part == PART_CONTENT && win->type == GWIN_CLIENT) {
		wlr_seat_pointer_notify_button(s->seat, ev->time_msec, ev->button,
			ev->state);
		return;
	}
	if (!pressed || ev->button != BTN_LEFT)
		return;

	static uint32_t last_title_click;
	switch (hit.part) {
	case PART_CLOSE:
		s->grab = GRAB_CLOSE_BOX;
		s->grab_win = win;
		break;
	case PART_FULL:
		s->grab = GRAB_FULL_BOX;
		s->grab_win = win;
		break;
	case PART_TITLE:
		if (ev->time_msec - last_title_click < 400) {
			gwin_toggle_maximize(win);
			last_title_click = 0;
			break;
		}
		last_title_click = ev->time_msec;
		gwin_begin_grab(win, GRAB_MOVE, 0);
		break;
	case PART_EDGE:
	case PART_SIZEBOX:
		gwin_begin_grab(win, GRAB_RESIZE, hit.edges);
		break;
	case PART_CONTENT:
		if (win->type == GWIN_FOLDER) {
			folder_button(win, hit.lx, hit.ly, true, ev->time_msec, mods);
		} else if (win->type == GWIN_ALERT) {
			alert_button(win, hit.lx, hit.ly, true);
			if (win->alert && win->alert->pressed >= 0) {
				s->grab = GRAB_ALERT_BUTTON;
				s->grab_win = win;
			}
		}
		break;
	default:
		break;
	}
}

static void cursor_axis(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, cursor_axis);
	struct wlr_pointer_axis_event *ev = data;
	struct hit hit;
	if (hit_test(s, s->cursor->x, s->cursor->y, &hit) &&
			hit.win->type == GWIN_FOLDER && hit.part == PART_CONTENT &&
			ev->orientation == GEM_AXIS_VERTICAL) {
		folder_scroll(hit.win, ev->delta * 3);
		return;
	}
	wlr_seat_pointer_notify_axis(s->seat, ev->time_msec, ev->orientation,
		ev->delta, ev->delta_discrete, ev->source GEM_AXIS_EXTRA(ev));
}

static void cursor_frame(struct wl_listener *l, void *data)
{
	(void)data;
	struct server *s = wl_container_of(l, s, cursor_frame);
	wlr_seat_pointer_notify_frame(s->seat);
}

static void request_cursor(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, request_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *ev = data;
	if (s->seat->pointer_state.focused_client == ev->seat_client) {
		wlr_cursor_set_surface(s->cursor, ev->surface, ev->hotspot_x,
			ev->hotspot_y);
		s->cursor_name = NULL;
	}
}

static void request_set_selection(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, request_set_selection);
	struct wlr_seat_request_set_selection_event *ev = data;
	wlr_seat_set_selection(s->seat, ev->source, ev->serial);
}

void input_init(struct server *s)
{
	s->cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(s->cursor, s->output_layout);
	s->xcursor = wlr_xcursor_manager_create(getenv("XCURSOR_THEME"), 24);

	s->cursor_motion.notify = cursor_motion;
	wl_signal_add(&s->cursor->events.motion, &s->cursor_motion);
	s->cursor_motion_abs.notify = cursor_motion_abs;
	wl_signal_add(&s->cursor->events.motion_absolute, &s->cursor_motion_abs);
	s->cursor_button.notify = cursor_button;
	wl_signal_add(&s->cursor->events.button, &s->cursor_button);
	s->cursor_axis.notify = cursor_axis;
	wl_signal_add(&s->cursor->events.axis, &s->cursor_axis);
	s->cursor_frame.notify = cursor_frame;
	wl_signal_add(&s->cursor->events.frame, &s->cursor_frame);

	s->seat = wlr_seat_create(s->display, "seat0");
	s->new_input.notify = new_input;
	wl_signal_add(&s->backend->events.new_input, &s->new_input);
	s->request_cursor.notify = request_cursor;
	wl_signal_add(&s->seat->events.request_set_cursor, &s->request_cursor);
	s->request_set_selection.notify = request_set_selection;
	wl_signal_add(&s->seat->events.request_set_selection,
		&s->request_set_selection);

	s->vptr = wlr_virtual_pointer_manager_v1_create(s->display);
	s->new_vptr.notify = new_vptr;
	wl_signal_add(&s->vptr->events.new_virtual_pointer, &s->new_vptr);
	s->vkbd = wlr_virtual_keyboard_manager_v1_create(s->display);
	s->new_vkbd.notify = new_vkbd;
	wl_signal_add(&s->vkbd->events.new_virtual_keyboard, &s->new_vkbd);
	update_caps(s);
}
