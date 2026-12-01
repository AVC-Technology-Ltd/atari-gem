/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 */
/*
 * GEM Desktop: a small Wayland compositor with a desktop in the spirit of
 * GEM (menu bar, drive icons, folder windows), with its own modern look.
 */
#ifndef GEM_SERVER_H
#define GEM_SERVER_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <wayland-server-core.h>
#include <xkbcommon/xkbcommon.h>
#include <cairo.h>
#include <wlr/util/box.h>

#include "fs.h"

struct wlr_scene_tree;
struct wlr_scene_buffer;
struct wlr_scene_rect;

/* ---- metrics ---------------------------------------------------------- */

#define MENU_H 26          /* menu bar height */
#define TITLE_H 26         /* window title bar height */
#define BORDER 1           /* window outline */
#define FRAME_TOP (BORDER + TITLE_H + 1)
#define SHADOW 4           /* hard drop shadow, right and bottom */
#define GRAB_EDGE 6        /* invisible resize zone outside the frame */
#define INFO_H 22          /* folder window info line */
#define SIZEBOX 18         /* size box in folder windows */
#define ICON_PX 48         /* desktop / folder icon size */
#define CELL_W 96
#define CELL_H 84
#define ROW_H 22           /* text view row */

/* ---- theme ------------------------------------------------------------- */

struct rgb { double r, g, b; };

struct desk_colour {
	const char *name;
	struct rgb rgb;
};

extern const struct desk_colour desk_colours[];
extern const int n_desk_colours;

struct theme {
	struct rgb ink;       /* outlines, text */
	struct rgb paper;     /* window and menu background */
	struct rgb muted;     /* secondary text */
	struct rgb stripe;    /* title bar stripes */
	struct rgb select;    /* selection (GEM inverts; we use ink) */
	struct rgb accent;    /* icon detail colour */
	struct rgb shadow;
	struct rgb face;      /* raised 3D parts: title bars, boxes, sliders */
	struct rgb light;     /* their lit top and left edges */
	struct rgb dark;      /* their shaded bottom and right edges */
};

extern struct theme theme;

/* ---- config ------------------------------------------------------------ */

#define MAX_ACCESSORIES 8
#define MAX_ICON_POS 64

struct accessory {
	char name[64];
	char command[256];
};

struct icon_pos {
	char id[128];
	int x, y;
};

enum view_mode { VIEW_ICONS, VIEW_TEXT };

struct config {
	int desk_colour;
	bool hover_menus;
	int atari_rez;              /* -1 automatic, else 0 low, 1 medium, 2 high */
	enum view_mode view;
	enum sort_key sort;
	struct accessory accessories[MAX_ACCESSORIES];
	int n_accessories;
	char terminal[256];
	char cpx_folder[256];      /* the Control Panel's shared modules */
	struct icon_pos icons[MAX_ICON_POS];
	int n_icons;
	char path[512];
	struct timespec mtime;     /* of the file, when last read or written */
};

void config_load(struct config *cfg);
void config_save(struct config *cfg);
bool config_icon_pos(const struct config *cfg, const char *id, int *x, int *y);
void config_set_icon_pos(struct config *cfg, const char *id, int x, int y);

/* ---- windows ----------------------------------------------------------- */

enum gwin_type { GWIN_CLIENT, GWIN_FOLDER, GWIN_ALERT };

enum frame_part {
	PART_NONE,
	PART_TITLE,
	PART_CLOSE,
	PART_FULL,
	PART_CONTENT,
	PART_SIZEBOX,
	PART_EDGE,   /* resize; edges in hit->edges */
};

struct server;

struct folder_state {
	char path[1024];
	char root[1024];      /* closing at the root closes the window */
	bool programs;        /* lists applications rather than a directory */
	struct fs_list list;
	bool *selected;
	int scroll;           /* pixels */
	time_t mtime;
	int last_click_item;
	uint32_t last_click_time;
};

#define ALERT_MAX_LINES 12
#define ALERT_MAX_BUTTONS 3

enum alert_action {
	ALERT_NONE,
	ALERT_EMPTY_TRASH,
	ALERT_QUIT,
	ALERT_TRASH_SELECTION,
};

struct alert_state {
	char lines[ALERT_MAX_LINES][160];
	int n_lines;
	char buttons[ALERT_MAX_BUTTONS][24];
	int n_buttons;
	int default_button;
	enum alert_action action;  /* run when button 0 is chosen */
	int pressed;               /* button being held, -1 none */
	char icon;                 /* 'i' info, '!' warning, '?' question */
	char **paths;              /* files the action applies to */
	int n_paths;
	struct wlr_box button_box[ALERT_MAX_BUTTONS];
};

struct gwin {
	struct wl_list link;       /* server->windows, top-most first */
	struct server *server;
	enum gwin_type type;
	struct wlr_scene_tree *tree;      /* frame origin */
	struct wlr_scene_buffer *frame;
	struct wlr_scene_buffer *body;    /* internal windows' content */
	struct wlr_scene_tree *client_tree;
	int x, y;          /* frame origin, layout coordinates */
	int w, h;          /* content size */
	bool active;
	bool maximized;
	struct wlr_box restore;
	char title[256];
	bool frame_dirty;

	/* client windows */
	struct wlr_xdg_toplevel *xdg;
	bool ssd;          /* we draw the frame */
	bool mapped;
	struct wl_listener map, unmap, commit, destroy;
	struct wl_listener request_move, request_resize, request_maximize,
		request_fullscreen, set_title;
	int geo_x, geo_y;  /* client window geometry offset */
	bool fullscreen;
	struct wlr_xdg_toplevel_decoration_v1 *xdg_decoration;
	struct wl_listener deco_request_mode, deco_destroy;

	struct folder_state *folder;
	struct alert_state *alert;
};

struct hit {
	struct gwin *win;
	enum frame_part part;
	uint32_t edges;
	double lx, ly;       /* content-local coordinates */
	struct wlr_surface *surface;  /* client surface under the point */
	double sx, sy;
};

/* ---- desktop ----------------------------------------------------------- */

enum desk_item_kind { DESK_DRIVE, DESK_HOME, DESK_REMOVABLE, DESK_TRASH, DESK_PROGRAMS };

#define MAX_DESK_ITEMS 32

struct desk_item {
	enum desk_item_kind kind;
	char id[128];
	char label[64];
	char path[1024];
	int x, y;          /* top-left of the cell */
	bool selected;
	bool present;      /* used while rescanning drives */
};

/* ---- menus ------------------------------------------------------------- */

enum menu_cmd {
	CMD_NONE,
	CMD_ABOUT,
	CMD_CONTROL_PANEL,
	CMD_ACCESSORY,        /* + index in arg */
	CMD_OPEN,
	CMD_INFO,
	CMD_NEW_FOLDER,
	CMD_CLOSE,
	CMD_CLOSE_WINDOW,
	CMD_TRASH,
	CMD_EMPTY_TRASH,
	CMD_QUIT,
	CMD_VIEW_ICONS,
	CMD_VIEW_TEXT,
	CMD_SORT,             /* + sort key in arg */
	CMD_DESK_COLOUR,      /* + index in arg */
	CMD_HOVER_MENUS,
	CMD_ATARI_REZ,        /* + -1 automatic or 0..2 in arg */
	CMD_TIDY_DESKTOP,
	CMD_CLIENT,           /* a GEM program's item: title << 8 | item */
};

struct menu_item {
	char label[64];
	char shortcut[16];
	enum menu_cmd cmd;
	int arg;
	bool separator;
	bool enabled;
	bool checked;
};

#define MAX_MENU_ITEMS 40

struct menu {
	char title[32];
	int title_x, title_w;
	struct menu_item items[MAX_MENU_ITEMS];
	int n_items;
};

#define N_MENUS 4          /* the desktop's own */
#define MAX_MENUS 12        /* titles a program may have */

/* A GEM program's menus, handed over with gem_menu_unstable_v1. */
struct client_menus {
	struct wl_list link;           /* server->client_menus */
	struct server *server;
	struct wl_resource *resource;
	struct wl_client *client;
	struct menu building[MAX_MENUS];
	int n_building;
	struct menu shown[MAX_MENUS];
	int n_shown;
};

/* ---- grabs ------------------------------------------------------------- */

enum grab_mode {
	GRAB_NONE,
	GRAB_MOVE,
	GRAB_RESIZE,
	GRAB_ICON_DRAG,     /* desktop icon or files from a folder window */
	GRAB_ALERT_BUTTON,
	GRAB_CLOSE_BOX,
	GRAB_FULL_BOX,
};

struct drag_state {
	bool from_desktop;
	int desk_index;            /* desktop icon being moved */
	struct gwin *src_win;      /* folder window files come from */
	char **paths;
	int n_paths;
	double start_x, start_y;
	bool moved;
	struct wlr_scene_buffer *ghost;
	int ghost_ox, ghost_oy;
};

/* ---- server ------------------------------------------------------------ */

struct server {
	struct wl_display *display;
	struct wl_event_loop *loop;
	struct wlr_backend *backend;
	struct wlr_session *session;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_output_layout *output_layout;
	struct wl_list outputs;
	struct wl_listener new_output;

	struct wlr_scene_tree *layer_desk, *layer_windows, *layer_top;

	struct wlr_xdg_shell *xdg_shell;
	struct wl_listener new_xdg_toplevel;
	struct wl_listener new_xdg_popup;
	struct wlr_xdg_decoration_manager_v1 *xdg_deco;
	struct wl_listener new_xdg_decoration;
	struct wlr_server_decoration_manager *kde_deco;
	struct wl_listener new_kde_decoration;

	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *xcursor;
	struct wl_listener cursor_motion, cursor_motion_abs, cursor_button,
		cursor_axis, cursor_frame;
	struct wlr_seat *seat;
	struct wl_listener new_input, request_cursor, request_set_selection;
	struct wl_list keyboards;
	struct wlr_virtual_pointer_manager_v1 *vptr;
	struct wlr_virtual_keyboard_manager_v1 *vkbd;
	struct wl_listener new_vptr, new_vkbd;
	const char *cursor_name;

	struct wl_list windows;        /* struct gwin, top-most first */
	struct gwin *focused;

	/* grab */
	enum grab_mode grab;
	struct gwin *grab_win;
	double grab_x, grab_y;
	struct wlr_box grab_box;
	uint32_t grab_edges;
	struct drag_state drag;
	int grab_button;               /* alert button */

	/* desktop */
	struct wlr_box screen;         /* primary output box */
	struct wlr_scene_rect *desk_fill;
	struct wlr_scene_buffer *desk_buf;
	struct desk_item desk[MAX_DESK_ITEMS];
	int n_desk;
	int desk_last_click;
	uint32_t desk_last_time;
	bool trash_full;

	/* menu bar */
	struct wlr_scene_buffer *menubar;
	struct wlr_scene_buffer *dropdown;
	struct menu menus[MAX_MENUS];
	int n_menus;
	struct wl_list client_menus;   /* struct client_menus */
	struct client_menus *menu_owner;   /* whose menus are up; NULL desktop */
	struct client_menus *menu_activated;
	int open_menu;                 /* -1 none */
	int hot_item;                  /* -1 none */
	char clock_text[64];

	struct wl_event_source *tick;
	struct config cfg;
	struct timespec cfg_seen;   /* settings file change waiting a tick */
	struct fs_list apps;
	bool apps_loaded;
	int cascade;
	char *startup_cmd;
	char home[512];
};

/* main.c */
void spawn(const char *cmd);
void spawn_argv(char *const argv[]);
void server_quit(struct server *s);

/* output.c */
void output_init(struct server *s);
void screen_changed(struct server *s);

/* input.c */
void input_init(struct server *s);
void cursor_refresh(struct server *s, uint32_t time);
void set_cursor(struct server *s, const char *name);

/* view.c */
void views_init(struct server *s);
struct gwin *gwin_create(struct server *s, enum gwin_type type, int w, int h,
	const char *title);
void gwin_destroy(struct gwin *win);
void gwin_focus(struct gwin *win);
void gwin_raise(struct gwin *win);
void gwin_set_pos(struct gwin *win, int x, int y);
void gwin_set_size(struct gwin *win, int w, int h);
void gwin_toggle_maximize(struct gwin *win);
void gwin_close(struct gwin *win, const char *why);
void gwin_begin_grab(struct gwin *win, enum grab_mode mode, uint32_t edges);
void gwin_redraw_frame(struct gwin *win);
void gwin_set_title(struct gwin *win, const char *title);
void gwin_place(struct server *s, struct gwin *win);
struct wlr_box gwin_frame_box(struct gwin *win);
bool hit_test(struct server *s, double x, double y, struct hit *hit);
void focus_next(struct server *s);
void gwin_unfocus(struct server *s);
struct wlr_box usable_area(struct server *s);

/* ui.c */
struct ui_canvas {
	struct wlr_buffer *buffer;
	cairo_surface_t *surface;
	cairo_t *cr;
	int w, h;
};
bool ui_canvas_begin(struct ui_canvas *c, int w, int h);
void ui_canvas_end(struct ui_canvas *c, struct wlr_scene_buffer *node);
void ui_set(cairo_t *cr, struct rgb c);
void ui_text(cairo_t *cr, const char *text, double x, double y, int size,
	bool bold, struct rgb colour);
int ui_text_width(cairo_t *cr, const char *text, int size, bool bold);
void ui_text_ellipsized(cairo_t *cr, const char *text, double x, double y,
	int max_w, int size, bool bold, struct rgb colour);
void ui_text_centered(cairo_t *cr, const char *text, double cx, double y,
	int max_w, int size, bool bold, struct rgb colour);
void ui_icon(cairo_t *cr, enum fs_kind kind, double x, double y, double size,
	bool selected);
void ui_label(cairo_t *cr, const char *text, double cx, double y, int max_w,
	bool selected, bool on_desk);
void ui_stripes(cairo_t *cr, double x, double y, double w, double h);
void ui_bevel(cairo_t *cr, double x, double y, double w, double h, bool pressed);
void ui_arrow(cairo_t *cr, double cx, double cy, int dir, struct rgb colour);
void ui_dither(cairo_t *cr, double x, double y, double w, double h,
	struct rgb a, struct rgb b);

/* desktop.c */
void desktop_init(struct server *s);
void desktop_redraw(struct server *s);
void desktop_rescan(struct server *s);
int desktop_item_at(struct server *s, double x, double y);
void desktop_button(struct server *s, double x, double y, bool pressed,
	uint32_t time);
void desktop_open(struct server *s, int index);
void desktop_clear_selection(struct server *s);
void desktop_tidy(struct server *s);

/* menubar.c */
void menubar_init(struct server *s);
void menubar_redraw(struct server *s);
bool menubar_motion(struct server *s, double x, double y);
bool menubar_button(struct server *s, double x, double y, bool pressed);
void menubar_close(struct server *s);
bool menubar_wants_pointer(struct server *s, double x, double y);
void menubar_tick(struct server *s);
void run_command(struct server *s, enum menu_cmd cmd, int arg);
void menubar_sync(struct server *s);   /* after focus or client menus change */
void menubar_refresh(struct server *s);  /* the same, even if the owner is not new */

/* gemmenu.c */
void gem_menu_init(struct server *s);
struct client_menus *gem_menu_for_client(struct server *s, struct wl_client *c);
void gem_menu_selected(struct client_menus *cm, int title, int item);

/* folder.c */
struct gwin *folder_open(struct server *s, const char *path, const char *title);
struct gwin *programs_open(struct server *s);
void folder_redraw(struct gwin *win);
void folder_button(struct gwin *win, double lx, double ly, bool pressed,
	uint32_t time, uint32_t modifiers);
void folder_scroll(struct gwin *win, double delta);
bool folder_key(struct gwin *win, xkb_keysym_t sym, uint32_t modifiers);
void folder_go_up(struct gwin *win);
void folder_open_selected(struct gwin *win);
void folder_refresh(struct gwin *win, bool force);
void folder_poll(struct server *s);
void folder_free(struct gwin *win);
int folder_item_at(struct gwin *win, double lx, double ly);
int folder_selection(struct gwin *win, char ***paths);
void folder_new_folder(struct gwin *win);
void folders_refresh_all(struct server *s);
void folder_info(struct gwin *win);
void open_path(struct server *s, const char *path, enum fs_kind kind);
/* gemrun next to gemdesk, or on the PATH */
void find_gemrun(char *out, size_t size);

/* control.c: the Control Panel (XControl) and its CPX modules */
bool control_is_cpx(const char *path);
bool control_is_panel(struct gwin *win);
void control_install(struct server *s, char **paths, int n);
void control_panel_open(struct server *s, const char *cpx);  /* cpx may be NULL */
void control_poll(struct server *s);

/* alert.c */
struct gwin *alert_show(struct server *s, char icon, const char *title,
	const char *text, const char *buttons, enum alert_action action);
void alert_redraw(struct gwin *win);
void alert_button(struct gwin *win, double lx, double ly, bool pressed);
bool alert_key(struct gwin *win, xkb_keysym_t sym);
void alert_free(struct gwin *win);

/* disks.c: Atari floppy images opened like disks */
void disk_open(struct server *s, const char *image);
void disks_poll(struct server *s);
void disks_close_all(struct server *s);
const char *disk_image_for_dir(const char *path);   /* NULL if not on one */
const char *disk_root_for_dir(const char *path);
bool disk_is_read_only(const char *dir);
void disk_sync(struct server *s, const char *root);  /* save changes now */

/* drag.c */
void drag_begin_desktop(struct server *s, int index, double x, double y);
void drag_begin_files(struct server *s, struct gwin *win, double x, double y);
void drag_motion(struct server *s, double x, double y);
void drag_end(struct server *s, double x, double y);
void drag_cancel(struct server *s);

#endif
