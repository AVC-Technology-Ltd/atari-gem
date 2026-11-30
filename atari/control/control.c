/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Control Panel: an XControl for GEM Desktop. It lists the CPX modules in
 * its folders (C:\CPX unless told otherwise), and runs the one you open in
 * its window, giving it the XControl helper functions (the XCPB): form
 * handling, sliders, pop-up menus, saving settings into the CPX file, and
 * the event loop for modules that want events of their own.
 *
 *   CONTROL.PRG                     the panel, modules from C:\CPX
 *   CONTROL.PRG D:\GAMES\           modules from another folder
 *   CONTROL.PRG C:\CPX\ E:\         modules from several; the first copy
 *                                   of a module wins, or a newer version
 *   CONTROL.PRG D:\SOUND.CPX        just that module, then quit
 *
 * It is an ordinary GEM program, run by gemrun like any other, so the
 * modules are real 68000 code calling a real (if reimplemented) AES.
 */
#include "../lib/gem.h"
#include "../lib/cpx.h"
#include "../lib/cpxlib.h"
#include "../lib/osbind.h"

extern char *_basepage;

#define MAX_CPX 48
#define ROWS    5
#define ROW_H   34
#define BAR_W   16
#define WKIND   (NAME | CLOSER | MOVER)

struct module {
	CPXHEAD head;
	char path[96];
	char version[8];
};

static struct module mods[MAX_CPX];
static WORD n_mods;
#define MAX_FOLDERS 4
static char folders[MAX_FOLDERS][64] = {"C:\\CPX\\"};
static WORD n_folders = 1;
#define folder folders[0]              /* the user's own: saved copies go here */
static WORD direct;                    /* a single CPX given: quit after it */

static WORD win = -1, vdi_handle;
static GRECT work;

/* ---- small helpers ---- */

static WORD min_w(WORD a, WORD b) { return a < b ? a : b; }
static WORD max_w(WORD a, WORD b) { return a > b ? a : b; }

static WORD intersect(const GRECT *a, GRECT *b)
{
	WORD x = max_w(a->g_x, b->g_x), y = max_w(a->g_y, b->g_y);
	WORD x2 = min_w(a->g_x + a->g_w, b->g_x + b->g_w);
	WORD y2 = min_w(a->g_y + a->g_h, b->g_y + b->g_h);
	b->g_x = x; b->g_y = y; b->g_w = x2 - x; b->g_h = y2 - y;
	return x2 > x && y2 > y;
}

static void obj_rect(OBJECT *t, WORD o, GRECT *r)
{
	objc_offset(t, o, &r->g_x, &r->g_y);
	r->g_w = t[o].ob_width;
	r->g_h = t[o].ob_height;
}

/* Draw part of a tree wherever the window shows `area`. */
static void draw_area(OBJECT *t, WORD start, const GRECT *area)
{
	GRECT r;
	wind_update(BEG_UPDATE);
	wind_get(win, WF_FIRSTXYWH, &r.g_x, &r.g_y, &r.g_w, &r.g_h);
	while (r.g_w && r.g_h) {
		if (intersect(area, &r))
			objc_draw(t, start, MAX_DEPTH, r.g_x, r.g_y, r.g_w, r.g_h);
		wind_get(win, WF_NEXTXYWH, &r.g_x, &r.g_y, &r.g_w, &r.g_h);
	}
	wind_update(END_UPDATE);
}

static void draw_obj(OBJECT *t, WORD o)
{
	GRECT r;
	obj_rect(t, o, &r);
	/* room for outlines and shadows */
	r.g_x -= 3; r.g_y -= 3; r.g_w += 8; r.g_h += 8;
	draw_area(t, o, &r);
}

/* Ask for our own window to be redrawn, as the AES would after a
 * pop-up has gone. */
static void post_redraw(const GRECT *r)
{
	WORD msg[8];
	msg[0] = WM_REDRAW; msg[1] = gl_apid; msg[2] = 0; msg[3] = win;
	msg[4] = r->g_x; msg[5] = r->g_y; msg[6] = r->g_w; msg[7] = r->g_h;
	appl_write(gl_apid, 16, msg);
}

/* ---- calling into CPX modules ---- */

static LONG call(void *fn, struct args *a)
{
	return call_args(fn, a);
}

static LONG call0(void *fn)
{
	struct args a = {.n = 0};
	return call(fn, &a);
}

static LONG call_p(void *fn, void *p)
{
	struct args a = {.n = 0};
	push_l(&a, (LONG)p);
	return call(fn, &a);
}

/* ---- the module that is running ---- */

static struct module *cur;
static char *cpx_mem;            /* text, data and bss */
static LONG cpx_size, cpx_tlen;
static CPXINFO *info;
static XCPB xcpb;

static WORD ev_mask = MU_MESAG;   /* Set_Evnt_Mask, for event modules */
static MOBLK ev_m1, ev_m2;
static LONG ev_time;

static const char *const alerts[] = {
	"[2][Save the current settings|as the defaults?][Save|Cancel]",
	"[1][There is not enough memory|for this module.][ OK ]",
	"[1][The module's file could not|be read or written.][ OK ]",
	"[1][The file was not found.][ OK ]",
};

static WORD alert(const char *s, WORD def) { return form_alert(def, s); }

/* Load a CPX: a 512-byte header, then a GEMDOS program. */
static WORD cpx_load(struct module *m)
{
	WORD fh = (WORD)Fopen(m->path, 0);
	if (fh < 0) {
		alert(alerts[FILE_NOT_FOUND], 1);
		return 0;
	}
	UWORD ph[14];
	Fseek(512L, fh, 0);
	if (Fread(fh, 28L, ph) != 28 || ph[0] != 0x601A) {
		Fclose(fh);
		alert("[1][This is not a CPX module|that the Control Panel|can load.][ OK ]", 1);
		return 0;
	}
	LONG tlen = (LONG)ph[1] << 16 | ph[2], dlen = (LONG)ph[3] << 16 | ph[4];
	LONG blen = (LONG)ph[5] << 16 | ph[6], slen = (LONG)ph[7] << 16 | ph[8];
	WORD absflag = (WORD)ph[13];
	LONG size = tlen + dlen + blen;
	char *mem = (char *)Malloc(size + 4);
	if ((LONG)mem <= 0) {
		Fclose(fh);
		alert(alerts[MEM_ERR], 1);
		return 0;
	}
	if (Fread(fh, tlen + dlen, mem) != tlen + dlen) {
		Fclose(fh);
		Mfree(mem);
		alert(alerts[FILE_ERR], 1);
		return 0;
	}
	for (LONG i = tlen + dlen; i < size; i++)
		mem[i] = 0;
	/* Relocate, as GEMDOS does for programs. */
	if (!absflag && Fseek(512L + 28 + tlen + dlen + slen, fh, 0) >= 0) {
		LONG off = 0;
		if (Fread(fh, 4L, &off) == 4 && off) {
			unsigned char buf[256];
			LONG at = off, have = 0, pos = 0;
			for (;;) {
				if (at < 0 || at + 4 > tlen + dlen || (at & 1))
					break;
				*(LONG *)(mem + at) += (LONG)mem;
				unsigned char c;
				do {
					if (pos >= have) {
						have = Fread(fh, (LONG)sizeof(buf), buf);
						pos = 0;
						if (have <= 0) {
							c = 0;
							break;
						}
					}
					c = buf[pos++];
					if (c == 1)
						at += 254;
				} while (c == 1);
				if (!c)
					break;
				at += c;
			}
		}
	}
	Fclose(fh);
	cpx_mem = mem;
	cpx_size = size;
	cpx_tlen = tlen;
	return 1;
}

static void cpx_unload(void)
{
	if (cpx_mem)
		Mfree(cpx_mem);
	cpx_mem = 0;
	info = 0;
}

static WORD in_cpx(LONG p)
{
	return p >= (LONG)cpx_mem && p < (LONG)cpx_mem + cpx_size;
}

/* cpx_init(xcpb): gcc gives the CPXINFO in D0, Pure C in A0. */
static CPXINFO *cpx_init_call(void)
{
	LONG d0 = call_p(cpx_mem, &xcpb);
	LONG a0 = cpx_ret_a0;
	if (in_cpx(d0))
		return (CPXINFO *)d0;
	if (in_cpx(a0))
		return (CPXINFO *)a0;
	return (CPXINFO *)d0;
}

/* ---- the XCPB functions ---- */

#define MAX_TED_FIXED 128

static void rsh_fix(WORD num_objs, WORD num_frstr, WORD num_frimg,
	WORD num_tree, OBJECT *rs_object, TEDINFO *rs_tedinfo,
	char *rs_strings[], ICONBLK *rs_iconblk, BITBLK *rs_bitblk,
	LONG *rs_frstr, LONG *rs_frimg, LONG *rs_trindex,
	struct foobar *rs_imdope)
{
	static TEDINFO *fixed[MAX_TED_FIXED];
	WORD n_fixed = 0;
	for (WORD i = 0; i < num_objs; i++) {
		OBJECT *o = &rs_object[i];
		LONG s = o->ob_spec;
		switch (o->ob_type & 0xFF) {
		case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT: {
			TEDINFO *t = &rs_tedinfo[s];
			WORD done = 0;
			for (WORD k = 0; k < n_fixed; k++)
				if (fixed[k] == t)
					done = 1;
			if (!done) {
				t->te_ptext = rs_strings[(LONG)t->te_ptext];
				t->te_ptmplt = rs_strings[(LONG)t->te_ptmplt];
				t->te_pvalid = rs_strings[(LONG)t->te_pvalid];
				if (n_fixed < MAX_TED_FIXED)
					fixed[n_fixed++] = t;
			}
			o->ob_spec = (LONG)t;
			break;
		}
		case G_STRING: case G_BUTTON: case G_TITLE:
			o->ob_spec = (LONG)rs_strings[s];
			break;
		case G_IMAGE: {
			BITBLK *b = &rs_bitblk[s];
			if ((LONG)b->bi_pdata >= 0 && (LONG)b->bi_pdata < 0x10000L)
				b->bi_pdata = rs_imdope[(LONG)b->bi_pdata].image;
			o->ob_spec = (LONG)b;
			break;
		}
		case G_ICON: {
			ICONBLK *ib = &rs_iconblk[s];
			if ((LONG)ib->ib_pmask >= 0 && (LONG)ib->ib_pmask < 0x10000L) {
				ib->ib_pmask = rs_imdope[(LONG)ib->ib_pmask].image;
				ib->ib_pdata = rs_imdope[(LONG)ib->ib_pdata].image;
				ib->ib_ptext = rs_strings[(LONG)ib->ib_ptext];
			}
			o->ob_spec = (LONG)ib;
			break;
		}
		default:
			break;
		}
		rsrc_obfix(rs_object, i);
	}
	for (WORD i = 0; i < num_frstr; i++)
		rs_frstr[i] = (LONG)rs_strings[rs_frstr[i]];
	for (WORD i = 0; i < num_frimg; i++) {
		BITBLK *b = &rs_bitblk[rs_frimg[i]];
		if ((LONG)b->bi_pdata >= 0 && (LONG)b->bi_pdata < 0x10000L)
			b->bi_pdata = rs_imdope[(LONG)b->bi_pdata].image;
		rs_frimg[i] = (LONG)b;
	}
	for (WORD i = 0; i < num_tree; i++)
		rs_trindex[i] = (LONG)&rs_object[rs_trindex[i]];
}

static void rsh_obfix(OBJECT *tree, WORD curob)
{
	rsrc_obfix(tree, curob);
}

static void slider_moved(void (*foo)(void))
{
	if (foo)
		call0((void *)foo);
}

static void Sl_size(OBJECT *tree, WORD base, WORD slider, WORD num_items,
	WORD visible, WORD direction, WORD min_size)
{
	WORD full = direction == VERTICAL ? tree[base].ob_height : tree[base].ob_width;
	WORD size = full;
	if (num_items > visible && num_items > 0)
		size = (WORD)((LONG)full * visible / num_items);
	size = max_w(size, min_size);
	size = min_w(size, full);
	if (direction == VERTICAL)
		tree[slider].ob_height = size;
	else
		tree[slider].ob_width = size;
}

static WORD slide_pos(WORD value, WORD lo, WORD hi, WORD range)
{
	if (hi == lo || range <= 0)
		return 0;
	LONG p = (LONG)(value - lo) * range / (hi - lo);
	return (WORD)(p < 0 ? 0 : p > range ? range : p);
}

static void Sl_x(OBJECT *tree, WORD base, WORD slider, WORD value,
	WORD num_min, WORD num_max, void (*foo)(void))
{
	WORD range = tree[base].ob_width - tree[slider].ob_width;
	tree[slider].ob_x = slide_pos(value, num_min, num_max, range);
	slider_moved(foo);
}

/* Vertical sliders have the largest value at the top. */
static void Sl_y(OBJECT *tree, WORD base, WORD slider, WORD value,
	WORD num_min, WORD num_max, void (*foo)(void))
{
	WORD range = tree[base].ob_height - tree[slider].ob_height;
	tree[slider].ob_y = range - slide_pos(value, num_min, num_max, range);
	slider_moved(foo);
}

static WORD button_down(void)
{
	WORD mx, my, mb, ks;
	graf_mkstate(&mx, &my, &mb, &ks);
	return mb & 1;
}

static void Sl_arrow(OBJECT *tree, WORD base, WORD slider, WORD obj,
	WORD inc, WORD min, WORD max, WORD *numvar, WORD direction,
	void (*foo)(void))
{
	WORD lo = min_w(min, max), hi = max_w(min, max);
	WORD first = 1;
	tree[obj].ob_state |= SELECTED;
	draw_obj(tree, obj);
	do {
		WORD v = *numvar + inc;
		v = v < lo ? lo : v > hi ? hi : v;
		if (v != *numvar) {
			*numvar = v;
			if (direction == VERTICAL)
				Sl_y(tree, base, slider, v, min, max, foo);
			else
				Sl_x(tree, base, slider, v, min, max, foo);
			draw_obj(tree, base);
		}
		evnt_timer(first ? 300 : 60);
		first = 0;
	} while (button_down());
	tree[obj].ob_state &= ~SELECTED;
	draw_obj(tree, obj);
}

static void drag(OBJECT *tree, WORD base, WORD slider, WORD min, WORD max,
	WORD *numvar, void (*foo)(void), WORD vertical)
{
	WORD mx, my, mb, ks;
	graf_mkstate(&mx, &my, &mb, &ks);
	if (!(mb & 1))
		return;
	WORD start = vertical ? my : mx;
	WORD spos = vertical ? tree[slider].ob_y : tree[slider].ob_x;
	WORD range = vertical ? tree[base].ob_height - tree[slider].ob_height
		: tree[base].ob_width - tree[slider].ob_width;
	tree[slider].ob_state |= SELECTED;
	draw_obj(tree, base);
	while (mb & 1) {
		WORD pos = spos + (vertical ? my : mx) - start;
		pos = pos < 0 ? 0 : pos > range ? range : pos;
		if (vertical)
			pos = range - pos;
		WORD v = min;
		if (range > 0)
			v = (WORD)(min + ((LONG)pos * (max - min) + (range >> 1)) / range);
		if (v != *numvar) {
			*numvar = v;
			if (vertical)
				Sl_y(tree, base, slider, v, min, max, foo);
			else
				Sl_x(tree, base, slider, v, min, max, foo);
			draw_obj(tree, base);
		}
		evnt_timer(20);
		graf_mkstate(&mx, &my, &mb, &ks);
	}
	tree[slider].ob_state &= ~SELECTED;
	draw_obj(tree, base);
}

static void Sl_dragx(OBJECT *tree, WORD base, WORD slider, WORD min,
	WORD max, WORD *numvar, void (*foo)(void))
{
	drag(tree, base, slider, min, max, numvar, foo, 0);
}

static void Sl_dragy(OBJECT *tree, WORD base, WORD slider, WORD min,
	WORD max, WORD *numvar, void (*foo)(void))
{
	drag(tree, base, slider, min, max, numvar, foo, 1);
}

/* ---- pop-up menus ---- */

#define POP_MAX 12

static WORD Popup(char *items[], WORD num_items, WORD default_item,
	WORD font_size, GRECT *button, GRECT *world)
{
	static OBJECT t[POP_MAX + 1];
	static char up[] = "    \001", down[] = "    \002";
	if (num_items <= 0)
		return -1;
	WORD len = (WORD)strlen(items[0]);
	for (WORD i = 1; i < num_items; i++)
		len = max_w(len, (WORD)strlen(items[i]));
	WORD w = max_w(len * 8, button->g_w), ih = 16;
	WORD vis = min_w(num_items, POP_MAX);
	if (world && world->g_h > 2 * ih)
		vis = min_w(vis, (world->g_h - 4) / ih);
	vis = max_w(vis, 1);
	WORD scroll = num_items > vis;
	WORD top = 0;
	if (default_item >= 0 && scroll)
		top = min_w(max_w(default_item - vis / 2, 0), num_items - vis);

	/* Over the button, with the current item on top of it. */
	WORD x = button->g_x, y = button->g_y;
	if (default_item >= top && default_item < top + vis)
		y -= (default_item - top) * ih;
	WORD h = vis * ih;
	if (world) {
		x = min_w(x, world->g_x + world->g_w - w - 2);
		y = min_w(y, world->g_y + world->g_h - h - 2);
		x = max_w(x, world->g_x + 1);
		y = max_w(y, world->g_y + 1);
	}

	/* Pressed on the button and still held: let go over an item to pick
	 * it. Clicked: the menu stays open for a second click. */
	WORD hover = -1, pressed = button_down(), done = 0, result = -1;
	WORD first_up = pressed;
	WORD start_hover = default_item >= top && default_item < top + vis ?
		default_item - top : -1;
	for (WORD redraw = 1; !done;) {
		if (redraw) {
			t[0] = (OBJECT){-1, 1, vis, G_BOX, NONE, SHADOWED, 0x00FF1100L, x, y, w, h};
			for (WORD i = 0; i < vis; i++) {
				WORD item = top + i;
				char *s = items[item];
				if (scroll && i == 0 && top > 0)
					s = up;
				else if (scroll && i == vis - 1 && top + vis < num_items)
					s = down;
				t[i + 1] = (OBJECT){i + 2, -1, -1, G_STRING, NONE,
					item == default_item && s == items[item] ? CHECKED : NORMAL,
					(LONG)s, 0, i * ih, w, ih};
				if (i + 1 == hover + 1)
					t[i + 1].ob_state |= SELECTED;
			}
			t[vis].ob_next = 0;
			t[vis].ob_flags |= LASTOB;
			objc_draw(t, 0, 1, x - 3, y - 3, w + 8, h + 8);
			redraw = 0;
		}
		/* Button events rather than polling, so that a quick click is
		 * not missed; the timer keeps the highlight following. */
		WORD msg[8], mx, my, mb, ks, key, clicks;
		WORD ev = evnt_multi(MU_BUTTON | MU_TIMER, 1, 1, pressed ? 0 : 1,
			0, 0, msg, 20L, &mx, &my, &mb, &ks, &key, &clicks);
		WORD now = -1;
		if (mx >= x && mx < x + w && my >= y && my < y + h)
			now = (my - y) / ih;
		if (now != hover) {
			hover = now;
			redraw = 1;
		}
		if (!(ev & MU_BUTTON))
			continue;
		if (!pressed) {
			pressed = 1;
			continue;
		}
		pressed = 0;
		/* Let go where the menu opened: keep it open to choose from. */
		if (first_up && (hover == start_hover || hover < 0)) {
			first_up = 0;
			continue;
		}
		first_up = 0;
		if (hover < 0) {
			done = 1;
			break;
		}
		WORD item = top + hover;
		if (scroll && hover == 0 && top > 0) {
			top--;
			redraw = 1;
		} else if (scroll && hover == vis - 1 && top + vis < num_items) {
			top++;
			redraw = 1;
		} else {
			result = item;
			done = 1;
		}
	}
	GRECT r = {x - 3, y - 3, w + 8, h + 8};
	post_redraw(&r);
	return result;
}

/* ---- forms ---- */

static WORD find_flag(OBJECT *t, UWORD flag)
{
	for (WORD i = 0;; i++) {
		if ((t[i].ob_flags & flag) && !(t[i].ob_flags & HIDETREE) &&
				!(t[i].ob_state & DISABLED))
			return i;
		if (t[i].ob_flags & LASTOB)
			return -1;
	}
}

static WORD next_edit(OBJECT *t, WORD from, WORD dir)
{
	WORD last = 0;
	while (!(t[last].ob_flags & LASTOB))
		last++;
	for (WORD i = from + dir; i >= 0 && i <= last; i += dir)
		if ((t[i].ob_flags & EDITABLE) && !(t[i].ob_flags & HIDETREE))
			return i;
	return from;
}

static void redraw_tree(OBJECT *t, const GRECT *area)
{
	draw_area(t, ROOT, area);
}

static WORD Xform_do(OBJECT *tree, WORD start, WORD *puntmsg)
{
	WORD edit = start > 0 ? start : find_flag(tree, EDITABLE);
	if (edit > 0 && !(tree[edit].ob_flags & EDITABLE))
		edit = -1;
	WORD idx = 0;
	if (edit > 0)
		objc_edit(tree, edit, 0, &idx, ED_INIT);
	for (;;) {
		WORD msg[8], mx, my, mb, ks, key, clicks;
		WORD ev = evnt_multi(MU_KEYBD | MU_BUTTON | MU_MESAG, 2, 1, 1,
			0, 0, msg, 0, &mx, &my, &mb, &ks, &key, &clicks);
		if (ev & MU_MESAG) {
			switch (msg[0]) {
			case WM_REDRAW: {
				GRECT r = {msg[4], msg[5], msg[6], msg[7]};
				redraw_tree(tree, &r);
				memcpy(puntmsg, msg, 16);
				if (edit > 0)
					objc_edit(tree, edit, 0, &idx, ED_END);
				return -1;
			}
			case WM_TOPPED:
				wind_set(win, WF_TOP, win, 0, 0, 0);
				break;
			case WM_MOVED: {
				WORD ox = work.g_x, oy = work.g_y;
				wind_set(win, WF_CURRXYWH, msg[4], msg[5], msg[6], msg[7]);
				wind_get(win, WF_WORKXYWH, &work.g_x, &work.g_y, &work.g_w, &work.g_h);
				tree[ROOT].ob_x += work.g_x - ox;
				tree[ROOT].ob_y += work.g_y - oy;
				break;
			}
			case WM_CLOSED: case AC_CLOSE:
				memcpy(puntmsg, msg, 16);
				if (edit > 0)
					objc_edit(tree, edit, 0, &idx, ED_END);
				return -1;
			default:
				break;
			}
		}
		if (ev & MU_KEYBD) {
			WORD ascii = key & 0xFF, scan = (key >> 8) & 0xFF;
			if (ascii == '\r') {
				WORD d = find_flag(tree, DEFAULT);
				if (d >= 0) {
					if (edit > 0)
						objc_edit(tree, edit, 0, &idx, ED_END);
					tree[d].ob_state |= SELECTED;
					draw_obj(tree, d);
					return d;
				}
			}
			if (edit > 0 && (ascii == '\t' || scan == 0x50 || scan == 0x48)) {
				WORD n = next_edit(tree, edit, scan == 0x48 ? -1 : 1);
				if (n != edit) {
					objc_edit(tree, edit, 0, &idx, ED_END);
					edit = n;
					objc_edit(tree, edit, 0, &idx, ED_INIT);
				}
				continue;
			}
			if (edit > 0 && (ascii >= ' ' || ascii == 8 || ascii == 27 ||
					scan == 0x53 || scan == 0x4B || scan == 0x4D)) {
				objc_edit(tree, edit, key, &idx, ED_CHAR);
				continue;
			}
			puntmsg[0] = CT_KEY;
			puntmsg[1] = gl_apid;
			puntmsg[2] = 0;
			puntmsg[3] = key;
			if (edit > 0)
				objc_edit(tree, edit, 0, &idx, ED_END);
			return -1;
		}
		if (ev & MU_BUTTON) {
			WORD o = objc_find(tree, ROOT, MAX_DEPTH, mx, my);
			if (o < 0)
				continue;
			WORD next = 0;
			WORD more = form_button(tree, o, clicks, &next);
			if (tree[o].ob_flags & EDITABLE) {
				if (edit > 0 && edit != o)
					objc_edit(tree, edit, 0, &idx, ED_END);
				edit = o;
				objc_edit(tree, edit, 0, &idx, ED_INIT);
			}
			if (!more) {
				if (edit > 0)
					objc_edit(tree, edit, 0, &idx, ED_END);
				return next;
			}
		}
	}
}

/* ---- rectangle lists ---- */

static GRECT rl_clip, rl_rect;

static GRECT *GetNextRect(void)
{
	for (;;) {
		wind_get(win, WF_NEXTXYWH, &rl_rect.g_x, &rl_rect.g_y, &rl_rect.g_w, &rl_rect.g_h);
		if (!rl_rect.g_w || !rl_rect.g_h)
			return 0;
		if (intersect(&rl_clip, &rl_rect))
			return &rl_rect;
	}
}

static GRECT *GetFirstRect(GRECT *prect)
{
	rl_clip = *prect;
	wind_get(win, WF_FIRSTXYWH, &rl_rect.g_x, &rl_rect.g_y, &rl_rect.g_w, &rl_rect.g_h);
	if (!rl_rect.g_w || !rl_rect.g_h)
		return 0;
	if (intersect(&rl_clip, &rl_rect))
		return &rl_rect;
	return GetNextRect();
}

static void Set_Evnt_Mask(WORD mask, MOBLK *m1, MOBLK *m2, LONG time)
{
	ev_mask = mask;
	if (m1)
		ev_m1 = *m1;
	if (m2)
		ev_m2 = *m2;
	ev_time = time;
}

static WORD XGen_Alert(WORD id)
{
	if (id < 0 || id > 3)
		return 0;
	return alert(alerts[id], 1) == 1;
}

/* A module that is not in the user's own folder (one shared on the System
 * drive, which the user cannot change) is copied there before it saves,
 * and the copy is the one used from then on. */
static WORD own_copy(struct module *m)
{
	WORD n = strlen(folder);
	if (strncmp(m->path, folder, n) == 0)
		return 1;
	const char *name = m->path;
	for (const char *p = m->path; *p; p++)
		if (*p == '\\' || *p == ':')
			name = p + 1;
	char to[110];
	strcpy(to, folder);
	strcat(to, name);
	WORD in = (WORD)Fopen(m->path, 0);
	if (in < 0)
		return 0;
	WORD out = (WORD)Fcreate(to, 0);
	if (out < 0) {
		Fclose(in);
		return 0;
	}
	static char buf[4096];
	LONG got;
	WORD ok = 1;
	while (ok && (got = Fread(in, (LONG)sizeof(buf), buf)) > 0)
		ok = Fwrite(out, got, buf) == got;
	Fclose(in);
	Fclose(out);
	if (!ok) {
		Fdelete(to);
		return 0;
	}
	strcpy(m->path, to);
	return 1;
}

/* Settings go over the start of the module's data segment, in its file. */
static WORD CPX_Save(void *ptr, LONG num)
{
	if (!cur)
		return 0;
	if (!own_copy(cur)) {
		alert(alerts[FILE_ERR], 1);
		return 0;
	}
	WORD fh = (WORD)Fopen(cur->path, 2);
	if (fh < 0) {
		alert(alerts[FILE_ERR], 1);
		return 0;
	}
	WORD ok = Fseek(512L + 28 + cpx_tlen, fh, 0) >= 0 && Fwrite(fh, num, ptr) == num;
	Fclose(fh);
	if (!ok)
		alert(alerts[FILE_ERR], 1);
	return ok;
}

static void *Get_Buffer(void)
{
	return cur ? cur->head.buffer : 0;
}

static LONG jar;

static LONG read_jar(void)
{
	return *(LONG *)0x5A0;
}

static WORD getcookie(LONG cookie, LONG *p_value)
{
	LONG *c = (LONG *)jar;
	for (WORD i = 0; c && c[0] && i < 256; i++, c += 2) {
		if (c[0] == cookie) {
			if (p_value)
				*p_value = c[1];
			return 1;
		}
	}
	return 0;
}

static void MFsave(WORD saveit, MFORM *mf)
{
	if (saveit == MFRESTORE)
		graf_mouse(ARROW, 0);
	(void)mf;
}

/* The XCPB's entry points: each takes its arguments as 16-bit words. */
LONG f_rsh_fix(const UWORD *f)
{
	rsh_fix(FW(f, 0), FW(f, 1), FW(f, 2), FW(f, 3), FP(f, 4), FP(f, 6),
		FP(f, 8), FP(f, 10), FP(f, 12), FP(f, 14), FP(f, 16), FP(f, 18),
		FP(f, 20));
	return 0;
}
LONG f_rsh_obfix(const UWORD *f) { rsh_obfix(FP(f, 0), FW(f, 2)); return 0; }
LONG f_Popup(const UWORD *f)
{
	return Popup(FP(f, 0), FW(f, 2), FW(f, 3), FW(f, 4), FP(f, 5), FP(f, 7));
}
LONG f_Sl_size(const UWORD *f)
{
	Sl_size(FP(f, 0), FW(f, 2), FW(f, 3), FW(f, 4), FW(f, 5), FW(f, 6), FW(f, 7));
	return 0;
}
LONG f_Sl_x(const UWORD *f)
{
	Sl_x(FP(f, 0), FW(f, 2), FW(f, 3), FW(f, 4), FW(f, 5), FW(f, 6), FP(f, 7));
	return 0;
}
LONG f_Sl_y(const UWORD *f)
{
	Sl_y(FP(f, 0), FW(f, 2), FW(f, 3), FW(f, 4), FW(f, 5), FW(f, 6), FP(f, 7));
	return 0;
}
LONG f_Sl_arrow(const UWORD *f)
{
	Sl_arrow(FP(f, 0), FW(f, 2), FW(f, 3), FW(f, 4), FW(f, 5), FW(f, 6),
		FW(f, 7), FP(f, 8), FW(f, 10), FP(f, 11));
	return 0;
}
LONG f_Sl_dragx(const UWORD *f)
{
	Sl_dragx(FP(f, 0), FW(f, 2), FW(f, 3), FW(f, 4), FW(f, 5), FP(f, 6), FP(f, 8));
	return 0;
}
LONG f_Sl_dragy(const UWORD *f)
{
	Sl_dragy(FP(f, 0), FW(f, 2), FW(f, 3), FW(f, 4), FW(f, 5), FP(f, 6), FP(f, 8));
	return 0;
}
LONG f_Xform_do(const UWORD *f) { return Xform_do(FP(f, 0), FW(f, 2), FP(f, 3)); }
LONG f_GetFirstRect(const UWORD *f) { return (LONG)GetFirstRect(FP(f, 0)); }
LONG f_GetNextRect(const UWORD *f) { return (LONG)GetNextRect(); }
LONG f_Set_Evnt_Mask(const UWORD *f)
{
	Set_Evnt_Mask(FW(f, 0), FP(f, 1), FP(f, 3), FL(f, 5));
	return 0;
}
LONG f_XGen_Alert(const UWORD *f) { return XGen_Alert(FW(f, 0)); }
LONG f_CPX_Save(const UWORD *f) { return CPX_Save(FP(f, 0), FL(f, 2)); }
LONG f_Get_Buffer(const UWORD *f) { return (LONG)Get_Buffer(); }
LONG f_getcookie(const UWORD *f) { return getcookie(FL(f, 0), FP(f, 2)); }
LONG f_MFsave(const UWORD *f) { MFsave(FW(f, 0), FP(f, 1)); return 0; }

FRAME_THUNK(x_rsh_fix, f_rsh_fix);
FRAME_THUNK(x_rsh_obfix, f_rsh_obfix);
FRAME_THUNK(x_Popup, f_Popup);
FRAME_THUNK(x_Sl_size, f_Sl_size);
FRAME_THUNK(x_Sl_x, f_Sl_x);
FRAME_THUNK(x_Sl_y, f_Sl_y);
FRAME_THUNK(x_Sl_arrow, f_Sl_arrow);
FRAME_THUNK(x_Sl_dragx, f_Sl_dragx);
FRAME_THUNK(x_Sl_dragy, f_Sl_dragy);
FRAME_THUNK(x_Xform_do, f_Xform_do);
FRAME_THUNK(x_GetFirstRect, f_GetFirstRect);
FRAME_THUNK(x_GetNextRect, f_GetNextRect);
FRAME_THUNK(x_Set_Evnt_Mask, f_Set_Evnt_Mask);
FRAME_THUNK(x_XGen_Alert, f_XGen_Alert);
FRAME_THUNK(x_CPX_Save, f_CPX_Save);
FRAME_THUNK(x_Get_Buffer, f_Get_Buffer);
FRAME_THUNK(x_getcookie, f_getcookie);
FRAME_THUNK(x_MFsave, f_MFsave);

static void xcpb_init(void)
{
	WORD cw, ch, bw, bh;
	vdi_handle = graf_handle(&cw, &ch, &bw, &bh);
	xcpb.handle = vdi_handle;
	xcpb.rsh_fix = (void *)x_rsh_fix;
	xcpb.rsh_obfix = (void *)x_rsh_obfix;
	xcpb.Popup = (void *)x_Popup;
	xcpb.Sl_size = (void *)x_Sl_size;
	xcpb.Sl_x = (void *)x_Sl_x;
	xcpb.Sl_y = (void *)x_Sl_y;
	xcpb.Sl_arrow = (void *)x_Sl_arrow;
	xcpb.Sl_dragx = (void *)x_Sl_dragx;
	xcpb.Sl_dragy = (void *)x_Sl_dragy;
	xcpb.Xform_do = (void *)x_Xform_do;
	xcpb.GetFirstRect = (void *)x_GetFirstRect;
	xcpb.GetNextRect = (void *)x_GetNextRect;
	xcpb.Set_Evnt_Mask = (void *)x_Set_Evnt_Mask;
	xcpb.XGen_Alert = (void *)x_XGen_Alert;
	xcpb.CPX_Save = (void *)x_CPX_Save;
	xcpb.Get_Buffer = (void *)x_Get_Buffer;
	xcpb.getcookie = (void *)x_getcookie;
	xcpb.MFsave = (void *)x_MFsave;
	jar = Supexec(read_jar);
	LONG akp;
	xcpb.Country_Code = getcookie(0x5F414B50L, &akp) ? (WORD)((akp >> 8) & 0xFF) : 0;
}

/* ---- the module list ---- */

/* Objects: the root, ROWS rows of (box, icon, title, version), then the
 * scroll bar. */
#define ROW(i)   (1 + 4 * (i))
#define O_UP     (ROW(ROWS))
#define O_TRACK  (O_UP + 1)
#define O_SLIDER (O_TRACK + 1)
#define O_DOWN   (O_SLIDER + 1)
#define N_OBJ    (O_DOWN + 1)

static OBJECT list[N_OBJ];
static TEDINFO titles[ROWS], versions[ROWS];
static BITBLK icons[ROWS];
static char empty_line[] = "";
static WORD top_row, selected = -1, slider_val;

#define BOX_WHITE   0x00001170L    /* solid white, no border */
#define BOX_SELECT  0x00001174L    /* solid accent blue */

static void list_build(void)
{
	WORD bar = n_mods > ROWS;
	WORD rw = bar ? CPX_W - BAR_W - 1 : CPX_W;
	list[0] = (OBJECT){-1, ROW(0), O_DOWN, G_BOX, NONE, NORMAL, BOX_WHITE,
		0, 0, CPX_W, CPX_H};
	for (WORD i = 0; i < ROWS; i++) {
		WORD r = ROW(i);
		list[r] = (OBJECT){r + 4, r + 1, r + 3, G_BOX, NONE, NORMAL, BOX_WHITE,
			0, 3 + i * ROW_H, rw, ROW_H};
		icons[i] = (BITBLK){0, 4, 24, 0, 0, 1};
		list[r + 1] = (OBJECT){r + 2, -1, -1, G_IMAGE, NONE, NORMAL,
			(LONG)&icons[i], 8, 5, 32, 24};
		titles[i] = (TEDINFO){empty_line, empty_line, empty_line, 3, 0, 0,
			0x1100, 0, 0, 1, 1};
		list[r + 2] = (OBJECT){r + 3, -1, -1, G_TEXT, NONE, NORMAL,
			(LONG)&titles[i], 50, 3, rw - 54, 16};
		versions[i] = (TEDINFO){empty_line, empty_line, empty_line, 5, 0, 0,
			0x1900, 0, 0, 1, 1};
		list[r + 3] = (OBJECT){r, -1, -1, G_TEXT, NONE, NORMAL,
			(LONG)&versions[i], 50, 20, rw - 54, 8};
	}
	list[ROW(ROWS - 1)].ob_next = O_UP;
	WORD bx = CPX_W - BAR_W;
	list[O_UP] = (OBJECT){O_TRACK, -1, -1, G_BOXCHAR, TOUCHEXIT, NORMAL,
		0x01FF1100L, bx, 0, BAR_W, BAR_W};
	list[O_TRACK] = (OBJECT){O_DOWN, O_SLIDER, O_SLIDER, G_BOX, TOUCHEXIT, NORMAL,
		0x00001178L, bx, BAR_W, BAR_W, CPX_H - 2 * BAR_W};
	list[O_SLIDER] = (OBJECT){O_TRACK, -1, -1, G_BOX, TOUCHEXIT, NORMAL,
		0x00FF1179L, 0, 0, BAR_W, CPX_H - 2 * BAR_W};
	list[O_DOWN] = (OBJECT){0, -1, -1, G_BOXCHAR, TOUCHEXIT | LASTOB, NORMAL,
		0x02FF1100L, bx, CPX_H - BAR_W, BAR_W, BAR_W};
	if (!bar)
		for (WORD o = O_UP; o <= O_DOWN; o++)
			list[o].ob_flags |= HIDETREE;
	else
		Sl_size(list, O_TRACK, O_SLIDER, n_mods, ROWS, VERTICAL, 16);
}

/* Fill the rows from top_row. */
static void list_fill(void)
{
	for (WORD i = 0; i < ROWS; i++) {
		WORD r = ROW(i), m = top_row + i;
		WORD on = m == selected;
		if (m < n_mods) {
			struct module *md = &mods[m];
			list[r].ob_flags &= ~HIDETREE;
			icons[i].bi_pdata = (WORD *)md->head.sm_icon;
			WORD ic = (md->head.i_color >> 12) & 15;
			icons[i].bi_color = on ? 0 : ic ? ic : 1;
			titles[i].te_ptext = md->head.title_text;
			titles[i].te_txtlen = 18;
			versions[i].te_ptext = md->version;
			list[r].ob_spec = on ? BOX_SELECT : BOX_WHITE;
			titles[i].te_color = on ? 0x1000 : 0x1100;
			versions[i].te_color = on ? 0x1800 : 0x1900;
		} else if (m == 0) {
			/* nothing to show */
			list[r].ob_flags &= ~HIDETREE;
			icons[i].bi_pdata = 0;
			static char none[] = "No CPX modules found.";
			titles[i].te_ptext = none;
			versions[i].te_ptext = folder;
			list[r].ob_spec = BOX_WHITE;
		} else {
			list[r].ob_flags |= HIDETREE;
		}
	}
	if (n_mods > ROWS) {
		slider_val = top_row;
		Sl_y(list, O_TRACK, O_SLIDER, n_mods - ROWS - top_row, 0,
			n_mods - ROWS, 0);
	}
}

static void list_show(void)
{
	list[0].ob_x = work.g_x;
	list[0].ob_y = work.g_y;
	list_fill();
	draw_area(list, ROOT, &work);
}

static void scroll_to(WORD row)
{
	row = max_w(0, min_w(row, n_mods - ROWS));
	if (row == top_row)
		return;
	top_row = row;
	list_show();
}

static void select_row(WORD m)
{
	if (m < 0 || m >= n_mods)
		return;
	selected = m;
	if (m < top_row)
		top_row = m;
	else if (m >= top_row + ROWS)
		top_row = m - ROWS + 1;
	list_show();
}

/* ---- finding modules ---- */

static void version_text(UWORD v, char *out)
{
	static const char hex[] = "0123456789ABCDEF";
	WORD n = 0;
	strcpy(out, "v");
	n = 1;
	if (v >> 12)
		out[n++] = hex[(v >> 12) & 15];
	out[n++] = hex[(v >> 8) & 15];
	out[n++] = '.';
	out[n++] = hex[(v >> 4) & 15];
	out[n++] = hex[v & 15];
	out[n] = 0;
}

static WORD read_head(const char *path, CPXHEAD *h)
{
	WORD fh = (WORD)Fopen(path, 0);
	if (fh < 0)
		return 0;
	LONG n = Fread(fh, (LONG)sizeof(*h), h);
	Fclose(fh);
	return n == (LONG)sizeof(*h) && h->magic == CPX_MAGIC;
}

static void add_module(const char *path)
{
	if (n_mods >= MAX_CPX)
		return;
	struct module *m = &mods[n_mods];
	if (!read_head(path, &m->head))
		return;
	m->head.title_text[sizeof(m->head.title_text) - 1] = 0;
	m->head.i_text[sizeof(m->head.i_text) - 1] = 0;
	/* Only the newest copy of each module. */
	for (WORD i = 0; i < n_mods; i++) {
		if (mods[i].head.cpx_id == m->head.cpx_id && m->head.cpx_id) {
			if (m->head.cpx_version > mods[i].head.cpx_version) {
				mods[i] = *m;
				strcpy(mods[i].path, path);
				version_text(mods[i].head.cpx_version, mods[i].version);
			}
			return;
		}
	}
	strcpy(m->path, path);
	version_text(m->head.cpx_version, m->version);
	/* Keep them in order of title. */
	struct module tmp = *m;
	WORD i = n_mods;
	while (i > 0 && strcmp(mods[i - 1].head.title_text, tmp.head.title_text) > 0) {
		mods[i] = mods[i - 1];
		i--;
	}
	mods[i] = tmp;
	n_mods++;
}

static void scan_folders(void)
{
	static char dta[44];
	Fsetdta(dta);
	for (WORD f = 0; f < n_folders; f++) {
		char spec[110];
		strcpy(spec, folders[f]);
		strcat(spec, "*.CPX");
		for (LONG r = Fsfirst(spec, 0); r == 0; r = Fsnext()) {
			char path[110];
			strcpy(path, folders[f]);
			strcat(path, dta + 30);
			add_module(path);
		}
	}
}

/* What is in the folders, cheaply: names, sizes and times. */
static unsigned long folders_sum(void)
{
	static WORD dta_w[22];             /* word aligned, for reading words */
	char *dta = (char *)dta_w;
	Fsetdta(dta);
	unsigned long sum = 0;
	for (WORD f = 0; f < n_folders; f++) {
		char spec[110];
		strcpy(spec, folders[f]);
		strcat(spec, "*.CPX");
		for (LONG r = Fsfirst(spec, 0); r == 0; r = Fsnext()) {
			sum = sum * 31 + (unsigned long)f + 1;
			for (WORD i = 11; i < 15; i++)   /* time, date, size */
				sum = sum * 31 + (UWORD)dta_w[i];
			for (const char *c = dta + 30; *c; c++)
				sum = sum * 31 + (unsigned char)*c;
		}
	}
	return sum;
}

/* Modules added (such as dropped on the window) or taken away: list them
 * again, keeping the one selected. */
static unsigned long last_sum;

static void rescan(void)
{
	unsigned long sum = folders_sum();
	if (sum == last_sum)
		return;
	last_sum = sum;
	char was[96] = "";
	if (selected >= 0 && selected < n_mods)
		strcpy(was, mods[selected].path);
	n_mods = 0;
	scan_folders();
	selected = n_mods ? 0 : -1;
	for (WORD i = 0; i < n_mods; i++)
		if (strcmp(mods[i].path, was) == 0)
			selected = i;
	top_row = max_w(0, min_w(top_row, n_mods - ROWS));
	if (selected >= 0 && selected < top_row)
		top_row = selected;
	if (selected >= top_row + ROWS)
		top_row = selected - ROWS + 1;
	list_show();
}

/* ---- running a module ---- */

static void set_title(const char *s)
{
	static char title[40];
	strcpy(title, s);
	wind_set_str(win, WF_NAME, title);
}

/* The event loop for modules whose cpx_call returns TRUE. */
static void event_loop(void)
{
	for (WORD quit = 0; !quit;) {
		WORD msg[8], key, clicks;
		MRETS mr;
		WORD mask = ev_mask | MU_MESAG;
		WORD ev = evnt_multi(mask, 2, 1, 1, &ev_m1, &ev_m2, msg, ev_time,
			&mr.x, &mr.y, &mr.buttons, &mr.kstate, &key, &clicks);
		if (info->cpx_hook) {
			struct args a = {.n = 0};
			push_w(&a, ev);
			push_l(&a, (LONG)msg);
			push_l(&a, (LONG)&mr);
			push_l(&a, (LONG)&key);
			push_l(&a, (LONG)&clicks);
			if ((WORD)call((void *)info->cpx_hook, &a))
				continue;
		}
		if (ev & MU_MESAG) {
			switch (msg[0]) {
			case WM_REDRAW: {
				GRECT r = {msg[4], msg[5], msg[6], msg[7]};
				call_p((void *)info->cpx_draw, &r);
				break;
			}
			case WM_TOPPED:
				wind_set(win, WF_TOP, win, 0, 0, 0);
				break;
			case WM_MOVED:
				wind_set(win, WF_CURRXYWH, msg[4], msg[5], msg[6], msg[7]);
				wind_get(win, WF_WORKXYWH, &work.g_x, &work.g_y, &work.g_w, &work.g_h);
				call_p((void *)info->cpx_wmove, &work);
				break;
			case WM_CLOSED: case AC_CLOSE: {
				struct args a = {.n = 0};
				push_w(&a, msg[0] == WM_CLOSED);
				call((void *)info->cpx_close, &a);
				return;
			}
			default:
				break;
			}
		}
		if ((ev & MU_TIMER) && (ev_mask & MU_TIMER))
			call_p((void *)info->cpx_timer, &quit);
		if (!quit && (ev & MU_KEYBD) && (ev_mask & MU_KEYBD)) {
			struct args a = {.n = 0};
			push_w(&a, mr.kstate);
			push_w(&a, key);
			push_l(&a, (LONG)&quit);
			call((void *)info->cpx_key, &a);
		}
		if (!quit && (ev & MU_BUTTON) && (ev_mask & MU_BUTTON)) {
			struct args a = {.n = 0};
			push_l(&a, (LONG)&mr);
			push_w(&a, clicks);
			push_l(&a, (LONG)&quit);
			call((void *)info->cpx_button, &a);
		}
		if (!quit && (ev & MU_M1) && (ev_mask & MU_M1)) {
			struct args a = {.n = 0};
			push_l(&a, (LONG)&mr);
			push_l(&a, (LONG)&quit);
			call((void *)info->cpx_m1, &a);
		}
		if (!quit && (ev & MU_M2) && (ev_mask & MU_M2)) {
			struct args a = {.n = 0};
			push_l(&a, (LONG)&mr);
			push_l(&a, (LONG)&quit);
			call((void *)info->cpx_m2, &a);
		}
	}
}

static void run_module(WORD m)
{
	cur = &mods[m];
	if (!cpx_load(cur)) {
		cur = 0;
		return;
	}
	graf_mouse(ARROW, 0);
	xcpb.booting = 0;
	xcpb.SkipRshFix = 0;
	info = cpx_init_call();
	if (!info) {
		alert("[1][This module only sets things|up when the computer starts,|"
			"so it has nothing to show.][ OK ]", 1);
		cpx_unload();
		cur = 0;
		return;
	}
	set_title(cur->head.title_text);
	/* Clear the work area for the module to draw on. */
	list[0].ob_x = work.g_x;
	list[0].ob_y = work.g_y;
	draw_area(list, ROOT, &work);
	GRECT w = work;
	ev_mask = MU_MESAG;
	ev_time = 0;
	if ((WORD)call_p((void *)info->cpx_call, &w))
		event_loop();
	cpx_unload();
	cur = 0;
	set_title("Control Panel");
}

/* ---- main ---- */

static void parse_args(char *arg)
{
	WORD n = strlen(arg);
	while (n > 0 && arg[n - 1] == ' ')
		arg[--n] = 0;
	while (*arg == ' ')
		arg++, n--;
	if (n <= 0)
		return;
	if (n > 4 && (strcmp(arg + n - 4, ".CPX") == 0 || strcmp(arg + n - 4, ".cpx") == 0)) {
		direct = 1;
		add_module(arg);
		if (!n_mods) {
			alert("[1][This is not a CPX module|that the Control Panel|can open.][ OK ]", 1);
			direct = -1;
		}
		return;
	}
	/* One or more folders, the first being the user's own. */
	n_folders = 0;
	while (*arg && n_folders < MAX_FOLDERS) {
		char *end = arg;
		while (*end && *end != ' ')
			end++;
		WORD len = end - arg;
		if (len > 0 && len < (WORD)sizeof(folders[0]) - 2) {
			char *d = folders[n_folders++];
			memcpy(d, arg, len);
			d[len] = 0;
			if (d[len - 1] != '\\')
				strcat(d, "\\");
		}
		while (*end == ' ')
			end++;
		arg = end;
	}
	if (!n_folders)
		n_folders = 1;
}

static void open_window(void)
{
	WORD dx, dy, dw, dh, bx, by, bw, bh;
	wind_get(0, WF_WORKXYWH, &dx, &dy, &dw, &dh);
	wind_calc(WC_BORDER, WKIND, 0, 0, CPX_W, CPX_H, &bx, &by, &bw, &bh);
	WORD x = dx + (dw - bw) / 2, y = dy + (dh - bh) / 3;
	win = wind_create(WKIND, x, y, bw, bh);
	wind_set_str(win, WF_NAME, "Control Panel");
	wind_open(win, x, y, bw, bh);
	wind_get(win, WF_WORKXYWH, &work.g_x, &work.g_y, &work.g_w, &work.g_h);
}

int main(void)
{
	appl_init();
	xcpb_init();
	char args[128];
	WORD len = (unsigned char)_basepage[0x80];
	if (len > 126)
		len = 126;
	memcpy(args, _basepage + 0x81, len);
	args[len] = 0;
	parse_args(args);
	if (direct < 0) {
		appl_exit();
		return 1;
	}
	if (!direct) {
		last_sum = folders_sum();
		scan_folders();
	}
	open_window();
	list_build();
	graf_mouse(ARROW, 0);

	if (direct) {
		run_module(0);
	} else {
		if (n_mods)
			selected = 0;
		list_show();
		for (WORD done = 0; !done;) {
			WORD msg[8], mx, my, mb, ks, key, clicks;
			WORD ev = evnt_multi(MU_MESAG | MU_BUTTON | MU_KEYBD | MU_TIMER, 2, 1, 1,
				0, 0, msg, 1000L, &mx, &my, &mb, &ks, &key, &clicks);
			if (ev & MU_TIMER)
				rescan();
			WORD open = -1;
			if (ev & MU_MESAG) {
				switch (msg[0]) {
				case WM_REDRAW: {
					GRECT r = {msg[4], msg[5], msg[6], msg[7]};
					list[0].ob_x = work.g_x;
					list[0].ob_y = work.g_y;
					draw_area(list, ROOT, &r);
					break;
				}
				case WM_TOPPED:
					wind_set(win, WF_TOP, win, 0, 0, 0);
					break;
				case WM_MOVED:
					wind_set(win, WF_CURRXYWH, msg[4], msg[5], msg[6], msg[7]);
					wind_get(win, WF_WORKXYWH, &work.g_x, &work.g_y, &work.g_w, &work.g_h);
					break;
				case WM_CLOSED: case AC_CLOSE:
					done = 1;
					break;
				}
			}
			if (ev & MU_KEYBD) {
				WORD scan = (key >> 8) & 0xFF, ascii = key & 0xFF;
				if (scan == 0x48)
					select_row(selected - 1);
				else if (scan == 0x50)
					select_row(selected + 1);
				else if (ascii == '\r' && selected >= 0)
					open = selected;
				else if ((ks & 4) && (scan == 0x10 || scan == 0x11))
					done = 1;             /* Ctrl+Q, Ctrl+W */
			}
			if (ev & MU_BUTTON) {
				list[0].ob_x = work.g_x;
				list[0].ob_y = work.g_y;
				WORD o = objc_find(list, ROOT, MAX_DEPTH, mx, my);
				if (o == O_UP || o == O_DOWN) {
					Sl_arrow(list, O_TRACK, O_SLIDER, o, o == O_UP ? 1 : -1, 0,
						n_mods - ROWS, &slider_val, VERTICAL, 0);
					scroll_to(n_mods - ROWS - slider_val);
				} else if (o == O_SLIDER) {
					slider_val = n_mods - ROWS - top_row;
					Sl_dragy(list, O_TRACK, O_SLIDER, 0, n_mods - ROWS, &slider_val, 0);
					scroll_to(n_mods - ROWS - slider_val);
				} else if (o == O_TRACK) {
					WORD sx, sy;
					objc_offset(list, O_SLIDER, &sx, &sy);
					scroll_to(top_row + (my < sy ? -ROWS : ROWS));
				} else if (o > 0 && o < O_UP) {
					WORD m = top_row + (o - 1) / 4;
					if (m < n_mods) {
						if (m != selected)
							select_row(m);
						if (clicks >= 2)
							open = m;
					}
				}
			}
			if (open >= 0) {
				run_module(open);
				if (n_mods)
					list_show();
			}
		}
	}
	wind_close(win);
	wind_delete(win);
	appl_exit();
	return 0;
}
