/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * FONTS.PRG: a GEM program that shows off the VDI's text: it loads the
 * GDOS fonts with vst_load_fonts, lists them with vqt_name, and draws each
 * in a window at several sizes, with the text effects, rotated, and spread
 * out with v_justified. It also checks the answers the VDI gives about
 * text sizes, and prints them.
 *
 * Command line words:
 *   AUTO    draw, then quit after a moment, printing FONTS OK
 */
#include "osbind.h"
#include "gembind.h"

extern char *_basepage;

static short vh, win, quit, failed;

static short slen(const char *s) { short n = 0; while (s[n]) n++; return n; }

static short has_word(const char *word)
{
	const char *cmd = _basepage + 0x81;
	short len = (unsigned char)_basepage[0x80];
	short wl = slen(word);
	for (short i = 0; i + wl <= len; i++) {
		short k = 0;
		while (k < wl && (cmd[i + k] & ~0x20) == word[k])
			k++;
		if (k == wl)
			return 1;
	}
	return 0;
}

/* ---- the text calls, beyond those in gembind.h ---- */

static short vst_load_fonts(short h) { intin[0] = 0; vdi(119, 0, 1, h); return intout[0]; }
static void vst_unload_fonts(short h) { intin[0] = 0; vdi(120, 0, 1, h); }
static short vqt_name(short h, short index, char *name)
{
	intin[0] = index;
	vdi(130, 0, 1, h);
	for (short i = 0; i < 32; i++)
		name[i] = (char)intout[1 + i];
	name[32] = 0;
	return intout[0];
}
static short vst_font(short h, short id) { intin[0] = id; vdi(21, 0, 1, h); return intout[0]; }
static short vst_point(short h, short pt, short *cw, short *ch, short *cellw, short *cellh)
{
	intin[0] = pt;
	vdi(107, 0, 1, h);
	*cw = ptsout[0]; *ch = ptsout[1]; *cellw = ptsout[2]; *cellh = ptsout[3];
	return intout[0];
}
static short vst_rotation(short h, short angle) { intin[0] = angle; vdi(13, 0, 1, h); return intout[0]; }
static void vst_alignment(short h, short hor, short vert)
{
	intin[0] = hor; intin[1] = vert;
	vdi(39, 0, 2, h);
}
static short put_str(const char *s, short at)
{
	short n = 0;
	while (s[n] && n < 120) {
		intin[at + n] = (unsigned char)s[n];
		n++;
	}
	return n;
}
static void vqt_extent(short h, const char *s, short *pts)
{
	short n = put_str(s, 0);
	vdi(116, 0, n, h);
	for (short i = 0; i < 8; i++)
		pts[i] = ptsout[i];
}
static short vqt_width(short h, char c)
{
	intin[0] = (unsigned char)c;
	vdi(117, 0, 1, h);
	return ptsout[0];
}
static void v_justified(short h, short x, short y, const char *s, short len,
	short word_space, short char_space)
{
	intin[0] = word_space; intin[1] = char_space;
	short n = put_str(s, 2);
	ptsin[0] = x; ptsin[1] = y; ptsin[2] = len; ptsin[3] = 0;
	contrl[5] = 10;
	vdi(11, 2, n + 2, h);
}

/* ---- reporting ---- */

static void put_num(long n)
{
	static const long tens[] = {10000, 1000, 100, 10, 1};
	char b[8];
	short i = 0, started = 0;
	if (n < 0) {
		b[i++] = '-';
		n = -n;
	}
	for (short t = 0; t < 5; t++) {
		char d = '0';
		while (n >= tens[t]) {
			n -= tens[t];
			d++;
		}
		if (d != '0' || started || t == 4) {
			b[i++] = d;
			started = 1;
		}
	}
	b[i] = 0;
	Cconws(b);
}

static void check(short ok, const char *what)
{
	Cconws(ok ? "ok   " : "FAIL ");
	Cconws(what);
	Cconws("\r\n");
	if (!ok)
		failed = 1;
}

/* The font ids and names, as vqt_name gives them after vst_load_fonts. */
static short nfonts, font_id[8];
static char font_name[8][33];

static void checks(void)
{
	short a, b, c, d, pts[8];
	short extra = vst_load_fonts(vh);
	nfonts = 1 + extra;
	if (nfonts > 8)
		nfonts = 8;
	check(extra == 3, "vst_load_fonts adds three fonts");
	for (short i = 0; i < nfonts; i++)
		font_id[i] = vqt_name(vh, i + 1, font_name[i]);
	check(font_id[0] == 1 && font_name[0][0] == 'S', "font 1 is the system font");
	check(font_id[1] == 2 && font_name[1][1] == 'w', "font 2 is Swiss");
	check(vst_font(vh, 14) == 14, "vst_font picks Dutch");
	check(vst_font(vh, 99) == 1, "vst_font gives the system font for one it lacks");

	vst_font(vh, 2);
	vst_point(vh, 12, &a, &b, &c, &d);
	short small = d;
	short wi = vqt_width(vh, 'i'), ww = vqt_width(vh, 'W');
	check(wi > 0 && ww > wi + wi, "Swiss is proportional ('W' wider than two 'i's)");
	vqt_extent(vh, "Hello", pts);
	short wide = pts[2];
	check(wide > 0 && pts[5] == small, "vqt_extent measures a word");
	vst_point(vh, 24, &a, &b, &c, &d);
	check(d > small + small - 4 && d < small + small + 4, "24 point is twice as tall as 12");
	vst_point(vh, 12, &a, &b, &c, &d);
	vst_rotation(vh, 900);
	vqt_extent(vh, "Hello", pts);
	check(pts[2] == small && pts[3] == wide && pts[6] == 0 && pts[7] == 0,
		"vqt_extent turns with the text");
	vst_rotation(vh, 0);

	vst_font(vh, 1);
	vst_point(vh, 10, &a, &b, &c, &d);
	check(c == 8 && d == 16, "10 point system font has 8x16 cells");
	check(vqt_width(vh, 'i') == 8, "the system font is monospaced");

	Cconws("fonts:");
	for (short i = 0; i < nfonts; i++) {
		Cconws(" ");
		put_num(font_id[i]);
		Cconws("=");
		Cconws(font_name[i]);
	}
	Cconws("\r\n");
}

/* ---- drawing ---- */

static void text(short x, short y, const char *s) { v_gtext(vh, x, y, s); }

static void size(short pt)
{
	short a, b, c, d;
	vst_point(vh, pt, &a, &b, &c, &d);
}

static void draw_contents(const GRECT *r)
{
	short xy[4] = {r->x, r->y, r->x + r->w - 1, r->y + r->h - 1};
	vsf_interior(vh, 1);
	vsf_color(vh, 0);
	vr_recfl(vh, xy);
	vswr_mode(vh, 2);
	vst_color(vh, 1);
	vst_effects(vh, 0);
	vst_rotation(vh, 0);
	vst_alignment(vh, 0, 0);
	short x = r->x + 12, y = r->y + 30;

	/* each font, with its name */
	for (short i = 0; i < nfonts; i++) {
		vst_font(vh, font_id[i]);
		size(14);
		vst_color(vh, 1);
		text(x, y, font_name[i]);
		vst_color(vh, 4);
		text(x + 150, y, "The quick brown fox jumps over the lazy dog. 0123456789");
		y += 28;
	}

	/* sizes */
	vst_font(vh, 14);
	vst_color(vh, 1);
	static const short sizes[] = {8, 10, 12, 14, 18, 24, 36};
	short sx = x;
	for (short i = 0; i < 7; i++) {
		short a, b, c, d, pts[8];
		vst_point(vh, sizes[i], &a, &b, &c, &d);
		text(sx, y + 44, "Aa");
		vqt_extent(vh, "Aa", pts);
		sx += pts[2] + 14;
	}
	y += 92;

	/* effects */
	vst_font(vh, 2);
	size(18);
	static const char *const names[] = {"Bold", "Light", "Italic", "Underlined",
		"Outlined", "Shadowed"};
	sx = x;
	for (short i = 0; i < 6; i++) {
		short pts[8];
		vst_effects(vh, 1 << i);
		text(sx, y, names[i]);
		vqt_extent(vh, names[i], pts);
		sx += pts[2] + 18;
	}
	vst_effects(vh, 0);
	y += 40;

	/* v_justified, between two marks */
	short len = r->w - 340 > 200 ? r->w - 340 : 200;
	short marks[4] = {x, y - 20, x, y + 6};
	vsl_color(vh, 2);
	v_pline(vh, 2, marks);
	marks[0] = marks[2] = x + len;
	v_pline(vh, 2, marks);
	vst_font(vh, 14);
	size(14);
	vst_color(vh, 1);
	v_justified(vh, x, y, "Justified: these words are spread to fill the line.", len, 1, 0);
	v_justified(vh, x, y + 26, "LETTERS", len, 0, 1);
	y += 50;

	/* rotation about one point */
	short cx = r->x + r->w - 150, cy = r->y + r->h - 130;
	vsf_color(vh, 3);
	short dot[4] = {cx - 2, cy - 2, cx + 2, cy + 2};
	vr_recfl(vh, dot);
	vst_font(vh, 15);
	size(12);
	vst_color(vh, 2);
	for (short a = 0; a < 3600; a += 900) {
		vst_rotation(vh, a);
		text(cx, cy, " Typewriter");
	}
	vst_rotation(vh, 0);

	/* the system font, for comparison */
	vst_font(vh, 1);
	size(10);
	vst_color(vh, 1);
	text(x, y, "System font, 10 point: the 8x16 cells the AES uses.");
	vswr_mode(vh, 1);
}

static short intersect(GRECT *a, const GRECT *b)
{
	short x1 = a->x > b->x ? a->x : b->x, y1 = a->y > b->y ? a->y : b->y;
	short x2 = a->x + a->w < b->x + b->w ? a->x + a->w : b->x + b->w;
	short y2 = a->y + a->h < b->y + b->h ? a->y + a->h : b->y + b->h;
	a->x = x1; a->y = y1; a->w = x2 - x1; a->h = y2 - y1;
	return a->w > 0 && a->h > 0;
}

static void redraw(const GRECT *area)
{
	GRECT r, work;
	short clip[4];
	wind_update(1);
	graf_mouse(256);
	wind_get(win, WF_WORKXYWH, &work.x, &work.y, &work.w, &work.h);
	wind_get(win, WF_FIRSTXYWH, &r.x, &r.y, &r.w, &r.h);
	while (r.w && r.h) {
		if (intersect(&r, area)) {
			clip[0] = r.x; clip[1] = r.y;
			clip[2] = r.x + r.w - 1; clip[3] = r.y + r.h - 1;
			vs_clip(vh, 1, clip);
			draw_contents(&work);
		}
		wind_get(win, WF_NEXTXYWH, &r.x, &r.y, &r.w, &r.h);
	}
	vs_clip(vh, 0, clip);
	graf_mouse(257);
	wind_update(0);
}

int main(void)
{
	if (appl_init() < 0) {
		Cconws("FONTS needs GEM: run it on the GEM Desktop.\r\n");
		return 1;
	}
	short cw, ch, bw, bh, work_in[11], work_out[57];
	vh = graf_handle(&cw, &ch, &bw, &bh);
	for (short i = 0; i < 10; i++)
		work_in[i] = 1;
	work_in[10] = 2;
	v_opnvwk(work_in, &vh, work_out);
	checks();
	graf_mouse(0);

	short dx, dy, dw, dh;
	wind_get(0, WF_WORKXYWH, &dx, &dy, &dw, &dh);
	short kind = 0x0001 | 0x0002 | 0x0004 | 0x0008 | 0x0020;
	short w = dw - 40 < 960 ? dw - 40 : 960, h = dh - 40 < 600 ? dh - 40 : 600;
	win = wind_create(kind, dx, dy, dw, dh);
	wind_set_str(win, WF_NAME, " GEM fonts ");
	wind_open(win, dx + 20, dy + 20, w, h);

	short autotest = has_word("AUTO");
	short msg[8], mx, my, mb, ks, k, nc, rounds = 0;
	while (!quit) {
		short ev = evnt_multi(MU_MESAG | MU_KEYBD | (autotest ? MU_TIMER : 0),
			1, 1, 1, 500, msg, &mx, &my, &mb, &ks, &k, &nc);
		if (ev & MU_MESAG) {
			switch (msg[0]) {
			case 20: redraw((GRECT *)&msg[4]); break;       /* WM_REDRAW */
			case 21: wind_set(win, 10, 0, 0, 0, 0); break;  /* WM_TOPPED */
			case 22: quit = 1; break;                       /* WM_CLOSED */
			case 28:                                        /* WM_MOVED */
				wind_set(win, WF_CURRXYWH, msg[4], msg[5], msg[6], msg[7]);
				break;
			}
		}
		if (ev & MU_KEYBD)
			quit = 1;
		if ((ev & MU_TIMER) && ++rounds >= 3)
			quit = 1;
	}
	wind_close(win);
	wind_delete(win);
	vst_unload_fonts(vh);
	v_clsvwk(vh);
	appl_exit();
	if (autotest)
		Cconws(failed ? "FONTS FAILED\r\n" : "FONTS OK\r\n");
	return failed;
}
