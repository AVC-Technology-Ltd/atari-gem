/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
#include <stdlib.h>
#include <time.h>

#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/log.h>

#include "server.h"

struct gem_output {
	struct wl_list link;
	struct server *server;
	struct wlr_output *wlr;
	struct wl_listener frame, request_state, destroy;
};

static void output_frame(struct wl_listener *l, void *data)
{
	(void)data;
	struct gem_output *o = wl_container_of(l, o, frame);
	struct wlr_scene_output *so =
		wlr_scene_get_scene_output(o->server->scene, o->wlr);
	if (!so)
		return;
	wlr_scene_output_commit(so, NULL);
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(so, &now);
}

static void output_request_state(struct wl_listener *l, void *data)
{
	struct gem_output *o = wl_container_of(l, o, request_state);
	const struct wlr_output_event_request_state *ev = data;
	wlr_output_commit_state(o->wlr, ev->state);
	screen_changed(o->server);
}

static void output_destroy(struct wl_listener *l, void *data)
{
	(void)data;
	struct gem_output *o = wl_container_of(l, o, destroy);
	struct server *s = o->server;
	wl_list_remove(&o->frame.link);
	wl_list_remove(&o->request_state.link);
	wl_list_remove(&o->destroy.link);
	wl_list_remove(&o->link);
	free(o);
	screen_changed(s);
}

static void new_output(struct wl_listener *l, void *data)
{
	struct server *s = wl_container_of(l, s, new_output);
	struct wlr_output *wlr = data;
	wlr_output_init_render(wlr, s->allocator, s->renderer);

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr);
	if (mode)
		wlr_output_state_set_mode(&state, mode);
	wlr_output_commit_state(wlr, &state);
	wlr_output_state_finish(&state);

	struct gem_output *o = calloc(1, sizeof(*o));
	o->server = s;
	o->wlr = wlr;
	o->frame.notify = output_frame;
	wl_signal_add(&wlr->events.frame, &o->frame);
	o->request_state.notify = output_request_state;
	wl_signal_add(&wlr->events.request_state, &o->request_state);
	o->destroy.notify = output_destroy;
	wl_signal_add(&wlr->events.destroy, &o->destroy);
	wl_list_insert(s->outputs.prev, &o->link);

	struct wlr_output_layout_output *lo =
		wlr_output_layout_add_auto(s->output_layout, wlr);
	struct wlr_scene_output *so = wlr_scene_output_create(s->scene, wlr);
	wlr_scene_output_layout_add_output(s->scene_layout, lo, so);
	screen_changed(s);
}

void output_init(struct server *s)
{
	s->new_output.notify = new_output;
	wl_signal_add(&s->backend->events.new_output, &s->new_output);
}

/* The first output carries the menu bar and the desktop icons. */
void screen_changed(struct server *s)
{
	struct wlr_box box = {0, 0, 0, 0};
	if (!wl_list_empty(&s->outputs)) {
		struct gem_output *o = wl_container_of(s->outputs.next, o, link);
		wlr_output_layout_get_box(s->output_layout, o->wlr, &box);
	}
	if (box.width == s->screen.width && box.height == s->screen.height &&
			box.x == s->screen.x && box.y == s->screen.y)
		return;
	s->screen = box;
	if (s->desk_buf) {
		desktop_redraw(s);
		menubar_redraw(s);
	}
}
