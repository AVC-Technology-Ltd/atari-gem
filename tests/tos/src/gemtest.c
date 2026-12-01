/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * GEMTEST.PRG: a small GEM program for gemrun. It has a menu bar, opens
 * windows and draws in them with the VDI, takes clicks and typing, and
 * shows an alert and a dialog from its resource file.
 *
 * Command line words (for automatic tests and screenshots):
 *   AUTO    draw, then quit after a moment, printing GEM TEST OK
 *   DIALOG  open the dialog straight away
 *   ALERT   show the alert straight away
 *   EMBED   check rsrc_gaddr finds a tree built into the program (through
 *           ap_ptree, as programs without a resource file do), and that a
 *           USERDEF object in it is drawn by its routine, and quit
 *   FSEL    show the file selector straight away, print what was chosen
 *           and quit
 */
#include "osbind.h"
#include "gembind.h"

extern char *_basepage;

#define MAX_WIN 4
#define MAX_DOTS 64

struct win {
	short handle;
	short n;              /* window number, from 1 */
	short dots[MAX_DOTS][3];
	short ndots;
	char name[32];
};

static struct win wins[MAX_WIN];
static short vh;          /* VDI handle */
static OBJECT *menu, *dialog;
static char typed[64] = "";
static short ntyped;
static char info[80] = "Click to draw dots, type to write. Name: (none)";
static short show_grid = 1, big_dots;
static short colour_choice = 2;
static short quit;

static short slen(const char *s) { short n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, const char *s) { while ((*d++ = *s++)) ; }
static void scat(char *d, const char *s) { scopy(d + slen(d), s); }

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

static short intersect(GRECT *a, const GRECT *b)
{
	short x1 = a->x > b->x ? a->x : b->x;
	short y1 = a->y > b->y ? a->y : b->y;
	short x2 = a->x + a->w < b->x + b->w ? a->x + a->w : b->x + b->w;
	short y2 = a->y + a->h < b->y + b->h ? a->y + a->h : b->y + b->h;
	a->x = x1; a->y = y1; a->w = x2 - x1; a->h = y2 - y1;
	return a->w > 0 && a->h > 0;
}

static struct win *find_win(short handle)
{
	for (short i = 0; i < MAX_WIN; i++)
		if (wins[i].handle == handle)
			return &wins[i];
	return 0;
}

static void draw_contents(struct win *w)
{
	short x, y, ww, wh, xy[8];
	wind_get(w->handle, WF_WORKXYWH, &x, &y, &ww, &wh);

	/* paper */
	vsf_interior(vh, 1);
	vsf_color(vh, 0);
	vsf_perimeter(vh, 0);
	xy[0] = x; xy[1] = y; xy[2] = x + ww - 1; xy[3] = y + wh - 1;
	vr_recfl(vh, xy);

	if (show_grid) {
		vsl_color(vh, 8);
		vsl_width(vh, 1);
		for (short gx = 16; gx < ww; gx += 16) {
			xy[0] = x + gx; xy[1] = y; xy[2] = x + gx; xy[3] = y + wh - 1;
			v_pline(vh, 2, xy);
		}
		for (short gy = 16; gy < wh; gy += 16) {
			xy[0] = x; xy[1] = y + gy; xy[2] = x + ww - 1; xy[3] = y + gy;
			v_pline(vh, 2, xy);
		}
	}

	vswr_mode(vh, 2);  /* transparent text over the grid */
	vst_color(vh, 1);
	vst_effects(vh, 1);
	v_gtext(vh, x + 16, y + 28, w->n == 1 ? "Hello from GEM on gemrun!" :
		"Another GEM window");
	vst_effects(vh, 0);
	v_gtext(vh, x + 16, y + 48, "Drawn with the VDI by a 68000 program.");

	/* shapes: filled in the ST colours */
	vsf_perimeter(vh, 1);
	vsl_color(vh, 1);
	vsf_interior(vh, 1);
	vsf_color(vh, w->n == 1 ? colour_choice : 6);
	xy[0] = x + 16; xy[1] = y + 72; xy[2] = x + 136; xy[3] = y + 152;
	v_rfbox(vh, xy);
	vsf_color(vh, 3);
	v_circle(vh, x + 200, y + 112, 40);
	vsf_interior(vh, 2);
	vsf_style(vh, 4);
	vsf_color(vh, 4);
	v_ellipse(vh, x + 310, y + 112, 60, 36);
	vsf_interior(vh, 3);
	vsf_style(vh, 3);
	vsf_color(vh, 5);
	xy[0] = x + 390; xy[1] = y + 72; xy[2] = x + 470; xy[3] = y + 152;
	v_bar(vh, xy);

	vsl_color(vh, 2);
	vsl_width(vh, 3);
	for (short i = 0; i < 4; i++) {
		xy[2 * i] = x + 16 + i * 40;
		xy[2 * i + 1] = y + ((i & 1) ? 168 : 196);
	}
	v_pline(vh, 4, xy);
	vsl_width(vh, 1);

	vst_color(vh, 1);
	char line[96];
	scopy(line, "You typed: ");
	scat(line, typed);
	scat(line, "_");
	v_gtext(vh, x + 16, y + 228, line);

	vsf_interior(vh, 1);
	vsf_perimeter(vh, 0);
	for (short i = 0; i < w->ndots; i++) {
		vsf_color(vh, w->dots[i][2]);
		v_circle(vh, x + w->dots[i][0], y + w->dots[i][1], big_dots ? 8 : 4);
	}
	vswr_mode(vh, 1);
}

static void redraw(struct win *w, const GRECT *area)
{
	GRECT r;
	short clip[4];
	wind_update(1);
	graf_mouse(256);
	wind_get(w->handle, WF_FIRSTXYWH, &r.x, &r.y, &r.w, &r.h);
	while (r.w && r.h) {
		if (intersect(&r, area)) {
			clip[0] = r.x; clip[1] = r.y;
			clip[2] = r.x + r.w - 1; clip[3] = r.y + r.h - 1;
			vs_clip(vh, 1, clip);
			draw_contents(w);
		}
		wind_get(w->handle, WF_NEXTXYWH, &r.x, &r.y, &r.w, &r.h);
	}
	vs_clip(vh, 0, clip);
	graf_mouse(257);
	wind_update(0);
}

static void redraw_all(void)
{
	for (short i = 0; i < MAX_WIN; i++)
		if (wins[i].handle > 0) {
			GRECT r;
			wind_get(wins[i].handle, WF_WORKXYWH, &r.x, &r.y, &r.w, &r.h);
			redraw(&wins[i], &r);
		}
}

#define KIND (0x0001 | 0x0002 | 0x0004 | 0x0008 | 0x0010 | 0x0020 | \
	0x0040 | 0x0080 | 0x0100)

static void new_window(void)
{
	struct win *w = find_win(0);
	short n = 0;
	if (!w) {
		form_alert(1, "[3][No more windows, sorry.][ OK ]");
		return;
	}
	for (short i = 0; i < MAX_WIN; i++)
		if (&wins[i] == w)
			n = i + 1;
	short x, y, ww, wh;
	wind_calc(0, KIND, 40 + n * 40, 60 + n * 30, 520, 250, &x, &y, &ww, &wh);
	w->handle = wind_create(KIND, x, y, ww, wh);
	if (w->handle <= 0) {
		w->handle = 0;
		return;
	}
	w->n = n;
	w->ndots = 0;
	scopy(w->name, n == 1 ? "GEM Test" : "GEM Test 2");
	if (n > 2)
		w->name[9] = (char)('0' + n);
	wind_set_str(w->handle, WF_NAME, w->name);
	wind_set_str(w->handle, WF_INFO, info);
	wind_set(w->handle, WF_VSLSIZE, 400, 0, 0, 0);
	wind_open(w->handle, x, y, ww, wh);
}

static void close_window(struct win *w)
{
	wind_close(w->handle);
	wind_delete(w->handle);
	w->handle = 0;
	short open = 0;
	for (short i = 0; i < MAX_WIN; i++)
		if (wins[i].handle > 0)
			open = 1;
	if (!open)
		quit = 1;
}

static void about(void)
{
	form_alert(1, "[1][GEM Test|A GEM program running in gemrun|"
		"on the GEM Desktop. No Atari ROM.][ OK ]");
}

static void do_dialog(void)
{
	short x, y, w, h;
	TEDINFO *ted = (TEDINFO *)dialog[2].ob_spec;
	form_center(dialog, &x, &y, &w, &h);
	form_dial(FMD_START, x, y, w, h);
	objc_draw(dialog, 0, 8, x, y, w, h);
	short ex = form_do(dialog, 2) & 0x7FFF;
	form_dial(FMD_FINISH, x, y, w, h);
	dialog[ex].ob_state &= ~1;
	if (ex == 9) {
		scopy(info, "Click to draw dots, type to write. Name: ");
		scat(info, ted->te_ptext[0] ? ted->te_ptext : "(none)");
		for (short i = 0; i < 3; i++)
			if (dialog[5 + i].ob_state & 1)
				colour_choice = 2 + i;
		for (short i = 0; i < MAX_WIN; i++)
			if (wins[i].handle > 0)
				wind_set_str(wins[i].handle, WF_INFO, info);
		redraw_all();
	}
}

/* Menu items by object number (see mkrsc.py). */
#define M_DESK 3
#define M_FILE 4
#define M_OPTIONS 5
#define M_ABOUT 8
#define M_NEW 17
#define M_DIALOG 18
#define M_ALERT 19
#define M_QUIT 21
#define M_GRID 23
#define M_BIG 24

static void do_menu(short title, short item)
{
	switch (item) {
	case M_ABOUT: about(); break;
	case M_NEW: new_window(); break;
	case M_DIALOG: do_dialog(); break;
	case M_ALERT:
		if (form_alert(2, "[2][Do you like GEM?][ No | Yes ]") == 2)
			form_alert(1, "[1][Good answer.][ OK ]");
		break;
	case M_QUIT: quit = 1; break;
	case M_GRID:
		show_grid = !show_grid;
		menu_icheck(menu, M_GRID, show_grid);
		redraw_all();
		break;
	case M_BIG:
		big_dots = !big_dots;
		menu_icheck(menu, M_BIG, big_dots);
		redraw_all();
		break;
	}
	if (title)
		menu_tnormal(menu, title, 1);
}

static void message(short *msg)
{
	struct win *w = find_win(msg[3]);
	switch (msg[0]) {
	case 10: do_menu(msg[3], msg[4]); return;               /* MN_SELECTED */
	}
	if (!w)
		return;
	switch (msg[0]) {
	case 20: redraw(w, (GRECT *)&msg[4]); break;            /* WM_REDRAW */
	case 21: wind_set(w->handle, 10, 0, 0, 0, 0); break;    /* WM_TOPPED */
	case 22: close_window(w); break;                        /* WM_CLOSED */
	case 23: {                                              /* WM_FULLED */
		short x, y, ww, h, fx, fy, fw, fh;
		wind_get(w->handle, WF_CURRXYWH, &x, &y, &ww, &h);
		wind_get(w->handle, WF_FULLXYWH, &fx, &fy, &fw, &fh);
		if (x == fx && y == fy && ww == fw && h == fh)
			wind_get(w->handle, 6, &fx, &fy, &fw, &fh);  /* WF_PREVXYWH */
		wind_set(w->handle, WF_CURRXYWH, fx, fy, fw, fh);
		break;
	}
	case 24:                                                /* WM_ARROWED */
	case 26:                                                /* WM_VSLID */
		wind_set(w->handle, WF_VSLIDE, msg[0] == 26 ? msg[4] :
			(msg[4] & 1) ? 1000 : 0, 0, 0, 0);
		break;
	case 27: case 28:                                       /* WM_SIZED/MOVED */
		wind_set(w->handle, WF_CURRXYWH, msg[4], msg[5],
			msg[6] < 200 ? 200 : msg[6], msg[7] < 120 ? 120 : msg[7]);
		break;
	}
}

static void click(short mx, short my)
{
	short top, d;
	wind_get(0, 10, &top, &d, &d, &d);   /* WF_TOP */
	struct win *w = find_win(top);
	if (!w)
		return;
	GRECT r;
	wind_get(w->handle, WF_WORKXYWH, &r.x, &r.y, &r.w, &r.h);
	if (mx < r.x || my < r.y || mx >= r.x + r.w || my >= r.y + r.h)
		return;
	if (w->ndots < MAX_DOTS) {
		w->dots[w->ndots][0] = mx - r.x;
		w->dots[w->ndots][1] = my - r.y;
		w->dots[w->ndots][2] = 1 + (w->ndots & 7);
		w->ndots++;
	}
	GRECT dot = {mx - 10, my - 10, 20, 20};
	redraw(w, &dot);
}

static void key(short k)
{
	char c = (char)(k & 0xFF);
	switch (c) {
	case 0x11: quit = 1; return;               /* ^Q */
	case 0x0E: new_window(); return;           /* ^N */
	case 0x04: do_dialog(); return;            /* ^D */
	case 0x01: do_menu(0, M_ALERT); return;    /* ^A */
	case 0x08:                                 /* Backspace */
		if (ntyped)
			typed[--ntyped] = 0;
		break;
	default:
		if (c < 32 || ntyped >= 40)
			return;
		typed[ntyped++] = c;
		typed[ntyped] = 0;
	}
	redraw_all();
}

/* The drawing routine of a USERDEF object: the AES calls it with a
 * PARMBLK, and it draws with the VDI, clipped as the PARMBLK says. */
static short user_calls, user_seen_obj, user_seen_x, user_seen_w;
static long user_seen_parm;
static short user_draw(PARMBLK *pb)
{
	user_calls++;
	user_seen_obj = pb->pb_obj;
	user_seen_x = pb->pb_x;
	user_seen_w = pb->pb_w;
	user_seen_parm = pb->pb_parm;
	short clip[4] = {pb->pb_xc, pb->pb_yc, pb->pb_xc + pb->pb_wc - 1, pb->pb_yc + pb->pb_hc - 1};
	vs_clip(vh, 1, clip);
	short xy[4] = {pb->pb_x, pb->pb_y, pb->pb_x + pb->pb_w - 1, pb->pb_y + pb->pb_h - 1};
	vsf_interior(vh, 1);
	vsf_color(vh, 2);
	vr_recfl(vh, xy);
	vst_color(vh, 0);
	vswr_mode(vh, 2);
	v_gtext(vh, pb->pb_x + 8, pb->pb_y + 26, "Drawn by the program");
	vswr_mode(vh, 1);
	vs_clip(vh, 0, clip);
	return 0;
}

/* The pixel value at x,y on screen, read back with vro_cpyfm. */
static short pixel_at(short vh, short x, short y)
{
	static short buf[4];
	static MFDB scr, mem;
	mem.addr = (long)buf; mem.w = 16; mem.h = 1; mem.wdwidth = 1; mem.planes = 4;
	short xy[8];
	xy[0] = xy[2] = x; xy[1] = xy[3] = y;
	xy[4] = xy[5] = xy[6] = xy[7] = 0;
	for (int i = 0; i < 4; i++)
		buf[i] = 0;
	vro_cpyfm(vh, 3, xy, &scr, &mem);
	short v = 0;
	for (int i = 0; i < 4; i++)
		if (buf[i] & 0x8000)
			v |= (short)(1 << i);
	return v;
}

int main(void)
{
	if (appl_init() < 0) {
		Cconws("GEMTEST needs GEM: run it on the GEM Desktop.\r\n");
		return 1;
	}
	short cw, ch, bw, bh, work_in[11], work_out[57];
	vh = graf_handle(&cw, &ch, &bw, &bh);
	for (short i = 0; i < 10; i++)
		work_in[i] = 1;
	work_in[10] = 2;
	v_opnvwk(work_in, &vh, work_out);
	if (has_word("SCREEN")) {
		/* started with -R low: GEM says the screen is an ST's low res */
		short ok = work_out[0] == 319 && work_out[1] == 199 && work_out[13] == 16 && ch == 8;
		Cconws(ok ? "SCREEN LOW OK\r\n" : "SCREEN NOT LOW\r\n");
		v_clsvwk(vh);
		appl_exit();
		return ok ? 0 : 1;
	}
	if (has_word("EMBED")) {
		/* a box holding an object the program draws itself (G_USERDEF) */
		static USERBLK ub = {user_draw, 0x1234L};
		static OBJECT tree[2] = {
			{-1, 1, 1, 0x14, 0x00, 0, 0x1100L, 0, 0, 200, 80},
			{0, -1, -1, 0x18, 0x20, 0, (long)&ub, 20, 20, 160, 40},
		};
		static OBJECT *table[1] = {tree};
		long got = 0;          /* a long: rsrc_gaddr stores through a long * */
		global[5] = (short)((long)table >> 16);   /* ap_ptree */
		global[6] = (short)(long)table;
		rsrc_gaddr(R_TREE, 0, &got);
		short ok = got == (long)tree;
		Cconws(ok ? "EMBED OK\r\n" : "EMBED FAILED\r\n");

		short wx, wy, ww, wh, x, y, w, h;
		wind_get(0, WF_WORKXYWH, &wx, &wy, &ww, &wh);
		short win = wind_create(0x0B, wx, wy, ww, wh);
		wind_open(win, wx + 40, wy + 40, 320, 160);
		wind_get(win, WF_WORKXYWH, &x, &y, &w, &h);
		tree[0].ob_x = x;
		tree[0].ob_y = y;
		objc_draw(tree, 0, 8, x, y, w, h);
		short user_ok = user_calls > 0 && user_seen_obj == 1 && user_seen_parm == 0x1234L &&
			user_seen_x == x + 20 && user_seen_w == 160;
		Cconws(user_ok ? "USERDEF OK\r\n" : "USERDEF FAILED\r\n");

		/* Erasing, as games do it: a hollow bar in replace mode paints the
		 * background, and XOR twice puts back what was there. */
		short bx = x + 220, by = y + 90, bxy[4] = {bx, by, bx + 15, by + 15};
		vswr_mode(vh, 1);
		vsf_interior(vh, 1);
		vsf_color(vh, 2);
		v_bar(vh, bxy);
		short lit = pixel_at(vh, bx + 4, by + 4);
		vswr_mode(vh, 3);
		v_bar(vh, bxy);
		short xored = pixel_at(vh, bx + 4, by + 4);
		v_bar(vh, bxy);
		short back = pixel_at(vh, bx + 4, by + 4);
		vswr_mode(vh, 1);
		vsf_interior(vh, 0);
		v_bar(vh, bxy);
		short erased = pixel_at(vh, bx + 4, by + 4);
		short erase_ok = lit != 0 && xored != lit && back == lit && erased == 0;
		Cconws(erase_ok ? "ERASE OK\r\n" : "ERASE FAILED\r\n");
		ok &= erase_ok;

		/* form_keybd: a letter is left for objc_edit, Tab moves on, and
		 * Return picks the default button */
		static char t1[8] = "", t2[8] = "";
		static TEDINFO ted[2] = {
			{t1, "____", "9999", 3, 0, 0, 0x1180, 0, 0, 5, 5},
			{t2, "____", "9999", 3, 0, 0, 0x1180, 0, 0, 5, 5},
		};
		static OBJECT form[4] = {
			{-1, 1, 3, 0x14, 0x00, 0, 0x1100L, 0, 0, 200, 80},
			{2, -1, -1, 0x1D, 0x08, 0, (long)&ted[0], 8, 8, 64, 16},
			{3, -1, -1, 0x1D, 0x08, 0, (long)&ted[1], 8, 32, 64, 16},
			{0, -1, -1, 0x1A, 0x27, 0, (long)"OK", 100, 50, 64, 20},
		};
		short nx, k, go;
		short kb_ok = 1;
		go = form_keybd(form, 1, 1, 0x0231, &nx, &k);      /* '1' */
		kb_ok &= go == 1 && nx == 1 && k == 0x0231;
		go = form_keybd(form, 1, 1, 0x0F09, &nx, &k);      /* Tab */
		kb_ok &= go == 1 && nx == 2 && k == 0;
		go = form_keybd(form, 2, 2, 0x1C0D, &nx, &k);      /* Return */
		kb_ok &= go == 0 && nx == 3 && k == 0;
		Cconws(kb_ok ? "KEYBD OK\r\n" : "KEYBD FAILED\r\n");
		ok &= kb_ok;
		wind_close(win);
		wind_delete(win);
		v_clsvwk(vh);
		appl_exit();
		return ok && user_ok ? 0 : 1;
	}
	if (!rsrc_load("GEMTEST.RSC")) {
		form_alert(1, "[3][Cannot find GEMTEST.RSC.][ Quit ]");
		appl_exit();
		return 1;
	}
	rsrc_gaddr(R_TREE, 0, &menu);
	rsrc_gaddr(R_TREE, 1, &dialog);
	menu_bar(menu, 1);
	graf_mouse(0);
	new_window();

	short autotest = has_word("AUTO");
	if (has_word("HIDE") || has_word("SHOW")) {
		/* A game's main loop: hide the pointer, then poll for a while. */
		/* Until a click or key (a minute at most), so it can be
		 * checked by eye. */
		short mx, my, mb, ks;
		for (short i = 0; i < 3000; i++) {
			if (i == 100 && has_word("HIDE"))
				graf_mouse(256);
			Vsync();
			graf_mkstate(&mx, &my, &mb, &ks);
			if (i > 100 && (mb || Bconstat(2)))
				break;
		}
		Cconws("HIDE DONE\r\n");
		appl_exit();
		return 0;
	}
	if (has_word("FSEL")) {
		static char path[128] = "*.PRG", file[16] = "";
		short button = 0;
		fsel_exinput(path, file, &button, "Pick a program");
		Cconws("FSEL ");
		Cconws(path);
		Cconws(" ");
		Cconws(file);
		Cconws(button ? " OK\r\n" : " CANCEL\r\n");
		quit = 1;
	}
	if (has_word("DIALOG"))
		do_dialog();
	if (has_word("ALERT"))
		do_menu(0, M_ALERT);

	short msg[8], mx, my, mb, ks, k, nc, rounds = 0;
	while (!quit) {
		short ev = evnt_multi(MU_MESAG | MU_BUTTON | MU_KEYBD |
			(autotest ? MU_TIMER : 0), 1, 1, 1, 500, msg, &mx, &my, &mb,
			&ks, &k, &nc);
		if (ev & MU_MESAG)
			message(msg);
		if (ev & MU_BUTTON)
			click(mx, my);
		if (ev & MU_KEYBD)
			key(k);
		if ((ev & MU_TIMER) && ++rounds >= 2)
			quit = 1;
	}

	for (short i = 0; i < MAX_WIN; i++)
		if (wins[i].handle > 0) {
			wind_close(wins[i].handle);
			wind_delete(wins[i].handle);
		}
	menu_bar(menu, 0);
	rsrc_free();
	v_clsvwk(vh);
	appl_exit();
	if (autotest)
		Cconws("GEM TEST OK\r\n");
	return 0;
}
