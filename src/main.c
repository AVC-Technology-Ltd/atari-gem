/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/util/log.h>

#include "compat.h"
#include "server.h"

static void usage(const char *argv0)
{
	printf("Usage: %s [-s command] [-v]\n"
		"  -s command  run command once the desktop is up\n"
		"  -v          verbose logging\n", argv0);
}

/* In a child about to run a program: give it a clean start. Signals we
 * ignore (SIGPIPE) or block would otherwise stay so in the new program,
 * and our input is no business of its. */
static void child_reset(void)
{
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGPIPE, SIG_DFL);
	signal(SIGHUP, SIG_DFL);
	int fd = open("/dev/null", O_RDONLY);
	if (fd > 0) {
		dup2(fd, STDIN_FILENO);
		close(fd);
	}
}

void spawn(const char *cmd)
{
	if (!cmd || !cmd[0])
		return;
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		/* double fork so we never collect zombies */
		if (fork() == 0) {
			child_reset();
			execl("/bin/sh", "/bin/sh", "-c", cmd, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

void spawn_argv(char *const argv[])
{
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		if (fork() == 0) {
			child_reset();
			execvp(argv[0], argv);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

void server_quit(struct server *s)
{
	wl_display_terminate(s->display);
}

static int on_tick(void *data)
{
	struct server *s = data;
	menubar_tick(s);
	desktop_rescan(s);
	folder_poll(s);
	disks_poll(s);
	control_poll(s);
	wl_event_source_timer_update(s->tick, 1000);
	return 0;
}

int main(int argc, char *argv[])
{
	struct server s = {0};
	int opt;
	enum wlr_log_importance log = WLR_ERROR;
	while ((opt = getopt(argc, argv, "s:vh")) != -1) {
		switch (opt) {
		case 's': s.startup_cmd = optarg; break;
		case 'v': log = WLR_DEBUG; break;
		default: usage(argv[0]); return opt == 'h' ? 0 : 1;
		}
	}
	wlr_log_init(log, NULL);
	signal(SIGPIPE, SIG_IGN);

	const char *home = getenv("HOME");
	snprintf(s.home, sizeof(s.home), "%s", home ? home : "/");
	config_load(&s.cfg);
	s.open_menu = -1;
	s.hot_item = -1;
	s.desk_last_click = -1;
	wl_list_init(&s.windows);
	wl_list_init(&s.outputs);
	wl_list_init(&s.keyboards);

	s.display = wl_display_create();
	s.loop = wl_display_get_event_loop(s.display);
	s.backend = GEM_BACKEND_AUTOCREATE(s.display, &s.session);
	if (!s.backend) {
		wlr_log(WLR_ERROR, "failed to create wlroots backend");
		return 1;
	}
	s.renderer = wlr_renderer_autocreate(s.backend);
	if (!s.renderer) {
		wlr_log(WLR_ERROR, "failed to create renderer");
		return 1;
	}
	wlr_renderer_init_wl_display(s.renderer, s.display);
	s.allocator = wlr_allocator_autocreate(s.backend, s.renderer);
	if (!s.allocator) {
		wlr_log(WLR_ERROR, "failed to create allocator");
		return 1;
	}

	wlr_compositor_create(s.display, 5, s.renderer);
	wlr_subcompositor_create(s.display);
	wlr_data_device_manager_create(s.display);
	wlr_primary_selection_v1_device_manager_create(s.display);
	wlr_viewporter_create(s.display);
	wlr_single_pixel_buffer_manager_v1_create(s.display);
	wlr_screencopy_manager_v1_create(s.display);

	s.output_layout = GEM_OUTPUT_LAYOUT_CREATE(s.display);
	wlr_xdg_output_manager_v1_create(s.display, s.output_layout);
	s.scene = wlr_scene_create();
	s.scene_layout = wlr_scene_attach_output_layout(s.scene, s.output_layout);
	s.layer_desk = wlr_scene_tree_create(&s.scene->tree);
	s.layer_windows = wlr_scene_tree_create(&s.scene->tree);
	s.layer_top = wlr_scene_tree_create(&s.scene->tree);

	output_init(&s);
	views_init(&s);
	input_init(&s);
	desktop_init(&s);
	gem_menu_init(&s);
	menubar_init(&s);

	const char *socket = wl_display_add_socket_auto(s.display);
	if (!socket) {
		wlr_log(WLR_ERROR, "failed to open a Wayland socket");
		return 1;
	}
	if (!wlr_backend_start(s.backend)) {
		wlr_log(WLR_ERROR, "failed to start backend");
		return 1;
	}
	setenv("WAYLAND_DISPLAY", socket, true);
	setenv("XDG_CURRENT_DESKTOP", "GEM", true);
	setenv("XDG_SESSION_TYPE", "wayland", true);
	unsetenv("DISPLAY");
	fprintf(stderr, "GEM Desktop running on WAYLAND_DISPLAY=%s\n", socket);

	s.tick = wl_event_loop_add_timer(s.loop, on_tick, &s);
	wl_event_source_timer_update(s.tick, 1000);

	if (s.startup_cmd)
		spawn(s.startup_cmd);

	wl_display_run(s.display);

	config_save(&s.cfg);
	disks_close_all(&s);
	wl_display_destroy_clients(s.display);
	wl_display_destroy(s.display);
	return 0;
}
