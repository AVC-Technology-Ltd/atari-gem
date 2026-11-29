/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * gem_menu_unstable_v1: GEM programs (run by gemrun) hand their menus to
 * the desktop, which shows them on the menu bar while the program is in
 * front, just as GEM did.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wayland-server-core.h>

#include "server.h"
#include "gem-menu-unstable-v1-protocol.h"

static struct client_menus *from_resource(struct wl_resource *r);

static void bar_destroy(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

static void bar_clear(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct client_menus *cm = from_resource(r);
	cm->n_building = 0;
}

static void bar_add_title(struct wl_client *c, struct wl_resource *r,
		const char *title)
{
	(void)c;
	struct client_menus *cm = from_resource(r);
	if (cm->n_building >= MAX_MENUS)
		return;
	struct menu *m = &cm->building[cm->n_building++];
	memset(m, 0, sizeof(*m));
	/* GEM titles carry padding spaces; ours has its own spacing */
	while (*title == ' ')
		title++;
	snprintf(m->title, sizeof(m->title), "%s", title);
	size_t n = strlen(m->title);
	while (n && m->title[n - 1] == ' ')
		m->title[--n] = 0;
}

static void bar_add_item(struct wl_client *c, struct wl_resource *r,
		const char *label, const char *shortcut, uint32_t flags)
{
	(void)c;
	struct client_menus *cm = from_resource(r);
	if (cm->n_building == 0)
		return;
	struct menu *m = &cm->building[cm->n_building - 1];
	if (m->n_items >= MAX_MENU_ITEMS)
		return;
	int index = m->n_items;
	struct menu_item *it = &m->items[m->n_items++];
	memset(it, 0, sizeof(*it));
	snprintf(it->label, sizeof(it->label), "%s", label);
	snprintf(it->shortcut, sizeof(it->shortcut), "%s", shortcut);
	it->separator = flags & GEM_MENU_BAR_V1_ITEM_FLAGS_SEPARATOR;
	it->enabled = !(flags & GEM_MENU_BAR_V1_ITEM_FLAGS_DISABLED);
	it->checked = flags & GEM_MENU_BAR_V1_ITEM_FLAGS_CHECKED;
	it->cmd = CMD_CLIENT;
	it->arg = (cm->n_building - 1) << 8 | index;
}

static void bar_commit(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct client_menus *cm = from_resource(r);
	struct server *s = cm->server;
	memcpy(cm->shown, cm->building, sizeof(cm->shown));
	cm->n_shown = cm->n_building;
	if (s->menu_owner == cm)
		menubar_refresh(s);   /* new titles or items for what is up now */
	else
		menubar_sync(s);
}

static void bar_activate(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct client_menus *cm = from_resource(r);
	cm->server->menu_activated = cm;
	menubar_sync(cm->server);
}

static const struct gem_menu_bar_v1_interface bar_impl = {
	.destroy = bar_destroy,
	.clear = bar_clear,
	.add_title = bar_add_title,
	.add_item = bar_add_item,
	.commit = bar_commit,
	.activate = bar_activate,
};

static struct client_menus *from_resource(struct wl_resource *r)
{
	return wl_resource_get_user_data(r);
}

static void bar_resource_destroy(struct wl_resource *r)
{
	struct client_menus *cm = from_resource(r);
	struct server *s = cm->server;
	wl_list_remove(&cm->link);
	if (s->menu_activated == cm)
		s->menu_activated = NULL;
	if (s->menu_owner == cm) {
		s->menu_owner = NULL;
		menubar_refresh(s);
	}
	free(cm);
}

static void manager_destroy(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

static void manager_get_menu_bar(struct wl_client *c, struct wl_resource *r,
		uint32_t id)
{
	struct server *s = wl_resource_get_user_data(r);
	if (gem_menu_for_client(s, c)) {
		wl_resource_post_error(r, GEM_MENU_MANAGER_V1_ERROR_ALREADY_HAS_MENU_BAR,
			"this client already has a menu bar");
		return;
	}
	struct client_menus *cm = calloc(1, sizeof(*cm));
	if (!cm) {
		wl_client_post_no_memory(c);
		return;
	}
	cm->resource = wl_resource_create(c, &gem_menu_bar_v1_interface,
		wl_resource_get_version(r), id);
	if (!cm->resource) {
		free(cm);
		wl_client_post_no_memory(c);
		return;
	}
	cm->server = s;
	cm->client = c;
	wl_list_insert(&s->client_menus, &cm->link);
	wl_resource_set_implementation(cm->resource, &bar_impl, cm,
		bar_resource_destroy);
}

static const struct gem_menu_manager_v1_interface manager_impl = {
	.destroy = manager_destroy,
	.get_menu_bar = manager_get_menu_bar,
};

static void manager_bind(struct wl_client *c, void *data, uint32_t version,
		uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &gem_menu_manager_v1_interface,
		(int)version, id);
	if (!r) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &manager_impl, data, NULL);
}

void gem_menu_init(struct server *s)
{
	wl_list_init(&s->client_menus);
	wl_global_create(s->display, &gem_menu_manager_v1_interface, 1, s,
		manager_bind);
}

struct client_menus *gem_menu_for_client(struct server *s, struct wl_client *c)
{
	struct client_menus *cm;
	wl_list_for_each(cm, &s->client_menus, link) {
		if (cm->client == c)
			return cm;
	}
	return NULL;
}

void gem_menu_selected(struct client_menus *cm, int title, int item)
{
	gem_menu_bar_v1_send_selected(cm->resource, (uint32_t)title, (uint32_t)item);
}
