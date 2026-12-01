/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * GEM for gemrun: the AES and VDI, drawn with cairo into Wayland windows
 * that GEM Desktop frames like its own.
 *
 * GEM programs think in one screen of coordinates. Here every GEM window
 * is its own Wayland surface, so there is no shared screen: a window's
 * work area keeps the screen position the program gave it, and VDI drawing
 * is sent to the window (or dialog) it lands in.
 */
#ifndef GEMRUN_GEM_H
#define GEMRUN_GEM_H

#include <stdbool.h>
#include <stdint.h>
#include <cairo.h>

struct grect { int x, y, w, h; };

/* Window parts, from wind_create's kind. */
#define W_NAME     0x0001
#define W_CLOSER   0x0002
#define W_FULLER   0x0004
#define W_MOVER    0x0008
#define W_INFO     0x0010
#define W_SIZER    0x0020
#define W_UPARROW  0x0040
#define W_DNARROW  0x0080
#define W_VSLIDE   0x0100
#define W_LFARROW  0x0200
#define W_RTARROW  0x0400
#define W_HSLIDE   0x0800

/* Virtual sizes of the parts the desktop draws (title) and gemrun draws
 * (info line, scroll bars), for wind_calc. */
#define TITLE_H   20
#define INFO_H    18
#define SLIDER_W  16
#define MENU_H    20     /* the desktop's menu bar, as programs see it */

#define MAX_WINDOWS 32

struct gem_buffer;

struct gwindow {
	bool used, open;
	int handle;               /* AES handle; 0 for a dialog */
	bool dialog;
	bool console;             /* the ST screen window (screen.c) */
	uint16_t kind;
	struct grect cur;         /* border rectangle, screen coordinates */
	struct grect prev, full;
	struct grect work;        /* derived from cur */
	char name[128], info[128];
	int hslide, vslide, hslsize, vslsize;   /* 1..1000, -1 = default */

	cairo_surface_t *backing; /* the work area (or the whole dialog) */
	bool dirty;

	/* Wayland */
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct zxdg_toplevel_decoration_v1 *deco;
	struct gem_buffer *buffers[2];
	bool configured;
	bool activated;
	int conf_w, conf_h;       /* size asked for by the desktop */
	int surf_w, surf_h;       /* size of the surface we drew */
};

extern struct gwindow gem_windows[MAX_WINDOWS];

/* Screen as programs see it. */
extern int screen_w, screen_h;

/* ---- wl.c: Wayland ---- */
bool wl_connect(void);           /* false if there is no display */
bool wl_connected(void);
void wl_window_map(struct gwindow *w);
void wl_window_unmap(struct gwindow *w);
void wl_window_resize(struct gwindow *w);   /* after cur changed */
void wl_window_set_title(struct gwindow *w);
void wl_flush_windows(void);
/* Wait for input or until `timeout_ms` (-1 forever); dispatches events. */
void wl_wait(int timeout_ms);
void wl_menu_set(void);          /* send the current menu tree */
void wl_menu_activate(void);
uint32_t now_ms32(void);
/* Where the pointer is over window w, in its surface's coordinates. */
bool wl_pointer_in(const struct gwindow *w, double *x, double *y);
void wl_cursor_update(void);     /* after screen_hides_cursor() changes */
/* The program's hide count (graf_mouse M_OFF/M_ON, v_hide_c/v_show_c,
 * Line-A): above 0, no pointer over its windows, except dialogs. */
void gem_mouse_hide(bool hide, bool reset);
void screen_font_bitmaps(uint8_t f16[256][16], uint8_t f8[256][8]);   /* for Line-A */
void gem_mouse_blank(bool blank);
/* After a second close click that the program ignored: ask, and quit. */
void gem_quit_check(void);
bool gem_quit_alert(void);          /* screen.c: true to quit */   /* graf_mouse USER_DEF of nothing */
bool screen_hides_cursor(void);  /* screen.c */
struct gwindow *screen_window(void);          /* the ST screen, or NULL */
/* A borderless window over the whole screen, opened by a program that
 * then draws on the screen itself, is not shown: the ST screen is. */
bool screen_absorbs(const struct gwindow *w);

/* Pointer and keyboard state, in screen coordinates. */
extern int mouse_x, mouse_y, mouse_buttons, kbd_state;

/* ---- input events queued for the AES ---- */
enum gem_ev_type { GEV_MSG, GEV_KEY, GEV_BUTTON, GEV_WHEEL };
extern bool gem_wheel_wanted;   /* a dialog takes the wheel (clicks: -1 up, 1 down) */
struct gem_ev {
	enum gem_ev_type type;
	int16_t msg[8];
	uint16_t key;            /* scancode << 8 | ascii */
	int x, y, buttons, clicks, kstate;
	struct gwindow *win;     /* where a click landed */
	int wx, wy;              /* surface-local position of a click */
};
void gem_post(const struct gem_ev *e);
void gem_post_msg(int type, int handle, int x, int y, int w, int h);
bool gem_peek(enum gem_ev_type type, struct gem_ev *out, bool remove);
void gem_queue_stash(void);      /* set pending input aside ... */
void gem_queue_unstash(void);    /* ... and put it back */

/* ---- vdi.c ---- */
void vdi_call(uint32_t pb);
void vdi_reset(void);
/* Drawing targets: run `fn` once per window or dialog the area falls in,
 * with a cairo context in screen coordinates. */
typedef void (*draw_fn)(cairo_t *cr, void *data);
void draw_to_targets(struct grect area, const struct grect *clip,
	draw_fn fn, void *data);
void draw_window_widgets(struct gwindow *w, cairo_t *cr);
/* Text in the GEM system font: cell 8 wide, `cell_h` high. */
void text_draw(cairo_t *cr, double x, double top, const uint8_t *s, int n,
	int cell_h, double r, double g, double b);
int text_cell_w(int cell_h);
/* VDI colour index to RGB. */
void vdi_rgb(int index, double *r, double *g, double *b);
/* Pattern for fill interior/style, or NULL for solid. */
cairo_pattern_t *vdi_fill_pattern(int interior, int style, double r,
	double g, double b);

/* ---- aes.c ---- */
void aes_call(uint32_t pb);
void aes_reset(void);
bool aes_app_inited(void);      /* has the program called appl_init? */
struct gwindow *window_by_handle(int h);
struct gwindow *top_window(void);
extern struct gwindow *redraw_hint;   /* window last sent WM_REDRAW */
extern struct gwindow *dialog_win;    /* the dialog on screen, if any */
void window_calc_work(struct gwindow *w);
void window_menu_selected(int title, int item);

/* ---- objc.c ---- */
#define ROOT 0
#define NIL  0xFFFF
int16_t objc_draw(uint32_t tree, int start, int depth, struct grect clip);
int16_t objc_find(uint32_t tree, int start, int depth, int x, int y);
void objc_offset(uint32_t tree, int obj, int *x, int *y);
void objc_change(uint32_t tree, int obj, struct grect clip, int state, bool redraw);
int16_t form_do(uint32_t tree, int edit);
int16_t form_alert(int def, const char *spec);
extern int alert_bombs;    /* bombs to show in the next alert */
void form_center(uint32_t tree, struct grect *r);
int16_t rsrc_load(const char *name, uint32_t global);
int32_t rsrc_gaddr(int type, int index, uint32_t global);
void rsrc_obfix(uint32_t tree, int obj);
void dialog_open(struct grect r);
void dialog_close(void);
int16_t fsel_input(uint32_t path, uint32_t file, const char *title);

/* Object fields */
#define OB_NEXT(t, o)   ((t) + 24u * (uint32_t)(o) + 0)
#define OB_HEAD(t, o)   ((t) + 24u * (uint32_t)(o) + 2)
#define OB_TAIL(t, o)   ((t) + 24u * (uint32_t)(o) + 4)
#define OB_TYPE(t, o)   ((t) + 24u * (uint32_t)(o) + 6)
#define OB_FLAGS(t, o)  ((t) + 24u * (uint32_t)(o) + 8)
#define OB_STATE(t, o)  ((t) + 24u * (uint32_t)(o) + 10)
#define OB_SPEC(t, o)   ((t) + 24u * (uint32_t)(o) + 12)
#define OB_X(t, o)      ((t) + 24u * (uint32_t)(o) + 16)
#define OB_Y(t, o)      ((t) + 24u * (uint32_t)(o) + 18)
#define OB_W(t, o)      ((t) + 24u * (uint32_t)(o) + 20)
#define OB_H(t, o)      ((t) + 24u * (uint32_t)(o) + 22)

enum {
	G_BOX = 20, G_TEXT, G_BOXTEXT, G_IMAGE, G_USERDEF, G_IBOX, G_BUTTON,
	G_BOXCHAR, G_STRING, G_FTEXT, G_FBOXTEXT, G_ICON, G_TITLE, G_CICON,
};
#define SELECTABLE 0x0001
#define DEFAULT    0x0002
#define EXIT       0x0004
#define EDITABLE   0x0008
#define RBUTTON    0x0010
#define LASTOB     0x0020
#define TOUCHEXIT  0x0040
#define HIDETREE   0x0080
#define INDIRECT   0x0100
#define SELECTED   0x0001
#define CROSSED    0x0002
#define CHECKED    0x0004
#define DISABLED   0x0008
#define OUTLINED   0x0010
#define SHADOWED   0x0020

/* Messages */
#define MN_SELECTED 10
#define WM_REDRAW   20
#define WM_TOPPED   21
#define WM_CLOSED   22
#define WM_FULLED   23
#define WM_ARROWED  24
#define WM_HSLID    25
#define WM_VSLID    26
#define WM_SIZED    27
#define WM_MOVED    28
#define WM_NEWTOP   29
#define WM_UNTOPPED 30

/* The menu tree given to menu_bar, 0 if none. */
extern uint32_t menu_tree;

#endif
