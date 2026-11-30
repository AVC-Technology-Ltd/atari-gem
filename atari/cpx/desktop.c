/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * GEM Desktop: a CPX module for the desktop's own settings. GEM Desktop
 * starts the Control Panel with its settings file in reach as
 * C:\GEMDESK.INF (a link to ~/.config/gemdesk/gemdesk.conf), and notices
 * when it changes, so each choice made here shows on the desktop at once.
 * Cancel puts the settings back as they were.
 *
 * Its dialog is written the way Atari's resource editor wrote .RSH files,
 * in character units with indices for pointers, and fixed up by the
 * panel's rsh_fix, as most real CPX modules are.
 */
#define CPX_MODULE
#include "../lib/cpxlib.h"
#include "../lib/osbind.h"

#define SETTINGS "C:\\GEMDESK.INF"

/* What CPX_Save would keep; this module keeps its settings elsewhere, but
 * the space is where every CPX has it. */
__attribute__((section(".data.start"))) LONG save_vars = 0;

/* The desk colours, as in GEM Desktop's src/ui.c. */
static const char *const colour_names[] = {
	"Meadow", "Lagoon", "Slate", "Plum", "Ember", "Paper",
};
#define N_COLOURS 6
static char *colour_items[N_COLOURS] = {
	"  Meadow  ", "  Lagoon  ", "  Slate   ", "  Plum    ", "  Ember   ", "  Paper   ",
};
static const char *const sort_names[] = {"name", "date", "size", "type"};
static char *sort_items[4] = {"  Name  ", "  Date  ", "  Size  ", "  Type  "};

/* ---- the resource, as an .RSH file has it ---- */

static char s_title[] = "GEM Desktop";
static char s_empty[] = "";
static char s_colour_l[] = "Desk colour:";
static char s_colour[16] = "Meadow";
static char s_sort_l[] = "Sort by:";
static char s_sort[16] = "Name";
static char s_view_l[] = "Show as:";
static char s_icons[] = "Icons";
static char s_text[] = "Text";
static char s_hover[] = "Menus open on touch";
static char s_ok[] = "OK";
static char s_cancel[] = "Cancel";

static char *rs_strings[] = {
	s_title, s_empty, s_empty,          /* 0-2 */
	s_colour_l,                         /* 3 */
	s_colour, s_empty, s_empty,         /* 4-6 */
	s_sort_l,                           /* 7 */
	s_sort, s_empty, s_empty,           /* 8-10 */
	s_view_l, s_icons, s_text,          /* 11-13 */
	s_hover, s_ok, s_cancel,            /* 14-16 */
};

static TEDINFO rs_tedinfo[] = {
	{(char *)0L, (char *)1L, (char *)2L, 3, 6, 2, 0x10F4, 0, 0, 12, 1},
	{(char *)4L, (char *)5L, (char *)6L, 3, 6, 2, 0x1180, 0, 1, 16, 1},
	{(char *)8L, (char *)9L, (char *)10L, 3, 6, 2, 0x1180, 0, 1, 16, 1},
};

/* y values of the form row | pixels << 8, as the resource editor writes
 * offsets within a character cell. */
#define CY(row, px) ((row) | ((px) << 8))

enum {
	ROOTBOX, TITLE, COLOUR_L, COLOUR, SORT_L, SORT, VIEW_L, VIEWS, ICONS,
	TEXT, HOVER, HOVER_L, OK, CANCEL, N_OBJS
};

static OBJECT rs_object[] = {
	/* next, head, tail, type, flags, state, spec, x, y, w, h */
	{-1, TITLE, CANCEL, G_BOX, NONE, NORMAL, 0x00001170L, 0, 0, 32, 11},
	{COLOUR_L, -1, -1, G_BOXTEXT, NONE, NORMAL, 0L, 0, 0, 32, 1},
	{COLOUR, -1, -1, G_STRING, NONE, NORMAL, 3L, 2, CY(2, 4), 13, 1},
	{SORT_L, -1, -1, G_BOXTEXT, TOUCHEXIT, SHADOWED, 1L, 16, CY(2, 4), 13, 1},
	{SORT, -1, -1, G_STRING, NONE, NORMAL, 7L, 2, CY(4, 0), 13, 1},
	{VIEW_L, -1, -1, G_BOXTEXT, TOUCHEXIT, SHADOWED, 2L, 16, CY(4, 0), 13, 1},
	{VIEWS, -1, -1, G_STRING, NONE, NORMAL, 11L, 2, CY(5, 12), 13, 1},
	{HOVER, ICONS, TEXT, G_IBOX, NONE, NORMAL, 0L, 16, CY(5, 12), 13, 1},
	{TEXT, -1, -1, G_BUTTON, SELECTABLE | RBUTTON | TOUCHEXIT, NORMAL, 12L, 0, 0, 6, 1},
	{VIEWS, -1, -1, G_BUTTON, SELECTABLE | RBUTTON | TOUCHEXIT, NORMAL, 13L, 7, 0, 6, 1},
	{HOVER_L, -1, -1, G_BOX, TOUCHEXIT, NORMAL, 0x00FF1100L, 2, CY(7, 8), 2, 1},
	{OK, -1, -1, G_STRING, TOUCHEXIT, NORMAL, 14L, 5, CY(7, 8), 22, 1},
	{CANCEL, -1, -1, G_BUTTON, SELECTABLE | EXIT | DEFAULT, NORMAL, 15L, 9, CY(9, 8), 9, 1},
	{ROOTBOX, -1, -1, G_BUTTON, SELECTABLE | EXIT | LASTOB, NORMAL, 16L, 20, CY(9, 8), 9, 1},
};

static LONG rs_trindex[] = {0L};
static struct foobar rs_imdope[] = {{0, 0}};

/* ---- the settings file ---- */

#define BUF_SIZE 6144
static char file[BUF_SIZE];
static LONG file_len;

struct settings {
	WORD colour, sort, text_view, hover;
};
static struct settings now, was;

static WORD find_name(const char *v, WORD n, const char *const names[])
{
	for (WORD i = 0; i < n; i++) {
		const char *a = names[i], *b = v;
		while (*a && *b && (*a | 0x20) == (*b | 0x20))
			a++, b++;
		if (!*a && (!*b || *b == '\r'))
			return i;
	}
	return -1;
}

static WORD load(void)
{
	WORD fh = (WORD)Fopen(SETTINGS, 0);
	if (fh < 0)
		return 0;
	file_len = Fread(fh, (LONG)BUF_SIZE - 1, file);
	Fclose(fh);
	if (file_len < 0)
		return 0;
	file[file_len] = 0;
	/* GEM Desktop's defaults */
	now.colour = 0; now.sort = 0; now.text_view = 0; now.hover = 1;
	for (char *line = file; *line;) {
		char *end = strchr(line, '\n');
		char *v = strchr(line, '=');
		if (v && (!end || v < end)) {
			v++;
			WORD k;
			if (!strncmp(line, "desk_colour=", 12)) {
				if ((k = find_name(v, N_COLOURS, colour_names)) >= 0)
					now.colour = k;
			} else if (!strncmp(line, "sort=", 5)) {
				if ((k = find_name(v, 4, sort_names)) >= 0)
					now.sort = k;
			} else if (!strncmp(line, "view=", 5)) {
				now.text_view = (*v | 0x20) == 't';
			} else if (!strncmp(line, "hover_menus=", 12)) {
				now.hover = (*v | 0x20) == 't' || *v == '1' || (*v | 0x20) == 'y';
			}
		}
		if (!end)
			break;
		line = end + 1;
	}
	return 1;
}

static char out[BUF_SIZE + 256];

static void add(char **p, const char *s)
{
	while (*s)
		*(*p)++ = *s++;
}

static void add_setting(char **p, WORD which, const struct settings *s)
{
	switch (which) {
	case 0: add(p, "desk_colour="); add(p, colour_names[s->colour]); break;
	case 1: add(p, "sort="); add(p, sort_names[s->sort]); break;
	case 2: add(p, "view="); add(p, s->text_view ? "text" : "icons"); break;
	case 3: add(p, "hover_menus="); add(p, s->hover ? "true" : "false"); break;
	}
	add(p, "\n");
}

/* Write the file back with our four settings changed and every other
 * line (accessories, icon places) as it was. */
static void save(const struct settings *s)
{
	static const char *const keys[] = {"desk_colour=", "sort=", "view=", "hover_menus="};
	WORD done[4] = {0, 0, 0, 0};
	char *p = out;
	for (char *line = file; *line;) {
		char *end = strchr(line, '\n');
		WORD len = end ? (WORD)(end - line) : (WORD)strlen(line);
		WORD k = -1;
		for (WORD i = 0; i < 4; i++)
			if (!strncmp(line, keys[i], strlen(keys[i])))
				k = i;
		if (k >= 0) {
			if (!done[k])
				add_setting(&p, k, s);
			done[k] = 1;
		} else if (len) {
			memcpy(p, line, len);
			p += len;
			*p++ = '\n';
		}
		if (!end)
			break;
		line = end + 1;
	}
	for (WORD i = 0; i < 4; i++)
		if (!done[i])
			add_setting(&p, i, s);
	WORD fh = (WORD)Fcreate(SETTINGS, 0);
	if (fh < 0)
		return;
	Fwrite(fh, (LONG)(p - out), out);
	Fclose(fh);
	/* What we wrote is now the file. */
	file_len = p - out;
	memcpy(file, out, (size_t)file_len);
	file[file_len] = 0;
}

/* ---- the dialog ---- */

static XCPB *xcpb;
static OBJECT *tree;

static void draw(WORD obj)
{
	GRECT r;
	objc_offset(tree, obj, &r.g_x, &r.g_y);
	r.g_x -= 3; r.g_y -= 3;
	r.g_w = tree[obj].ob_width + 8;
	r.g_h = tree[obj].ob_height + 8;
	objc_draw(tree, ROOTBOX, MAX_DEPTH, r.g_x, r.g_y, r.g_w, r.g_h);
}

static void word_of(char *dst, const char *item)
{
	while (*item == ' ')
		item++;
	while (*item && *item != ' ')
		*dst++ = *item++;
	*dst = 0;
}

static void show(void)
{
	word_of(s_colour, colour_items[now.colour]);
	word_of(s_sort, sort_items[now.sort]);
	tree[ICONS].ob_state = now.text_view ? NORMAL : SELECTED;
	tree[TEXT].ob_state = now.text_view ? SELECTED : NORMAL;
	tree[HOVER].ob_state = now.hover ? CHECKED : NORMAL;
}

static WORD pick(WORD obj, char *items[], WORD n, WORD current, GRECT *work)
{
	GRECT b;
	objc_offset(tree, obj, &b.g_x, &b.g_y);
	b.g_w = tree[obj].ob_width;
	b.g_h = tree[obj].ob_height;
	return X_Popup(xcpb, items, n, current, 3, &b, work);
}

static WORD cpx_call(GRECT *work)
{
	tree = (OBJECT *)rs_trindex[0];
	tree[ROOTBOX].ob_x = work->g_x;
	tree[ROOTBOX].ob_y = work->g_y;
	if (!load()) {
		form_alert(1, "[1][GEM Desktop's settings were|not found. Open this module|"
			"from the Desk menu's|Control Panel.][ OK ]");
		return 0;
	}
	was = now;
	show();
	objc_draw(tree, ROOTBOX, MAX_DEPTH, work->g_x, work->g_y, work->g_w, work->g_h);
	for (;;) {
		WORD msg[8];
		WORD obj = X_Xform_do(xcpb, tree, 0, msg);
		if (obj < 0) {
			if (msg[0] == WM_CLOSED)
				return 0;                 /* closing counts as OK */
			if (msg[0] == AC_CLOSE) {
				save(&was);
				return 0;
			}
			continue;
		}
		obj &= 0x7FFF;
		struct settings before = now;
		switch (obj) {
		case COLOUR: {
			WORD i = pick(COLOUR, colour_items, N_COLOURS, now.colour, work);
			if (i >= 0)
				now.colour = i;
			break;
		}
		case SORT: {
			WORD i = pick(SORT, sort_items, 4, now.sort, work);
			if (i >= 0)
				now.sort = i;
			break;
		}
		case HOVER: case HOVER_L:
			now.hover = !now.hover;
			break;
		case OK:
			tree[OK].ob_state &= ~SELECTED;
			return 0;
		case CANCEL:
			tree[CANCEL].ob_state &= ~SELECTED;
			if (now.colour != was.colour || now.sort != was.sort ||
					now.text_view != was.text_view || now.hover != was.hover)
				save(&was);
			return 0;
		default:
			break;
		}
		now.text_view = (tree[TEXT].ob_state & SELECTED) != 0;
		show();
		if (memcmp(&before, &now, sizeof(now))) {
			save(&now);
			draw(COLOUR);
			draw(SORT);
			draw(HOVER);
		}
	}
}

static CPXINFO info = {cpx_call, 0, 0, 0, 0, 0, 0, 0, 0, 0};

CPXINFO *cpx_init(XCPB *x)
{
	xcpb = x;
	if (!xcpb->SkipRshFix)
		X_rsh_fix(xcpb, N_OBJS, 0, 0, 1, rs_object, rs_tedinfo, rs_strings,
			0, 0, 0, 0, rs_trindex, rs_imdope);
	return &info;
}
