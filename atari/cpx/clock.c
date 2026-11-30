/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Clock: a CPX module that shows the time on a clock face. It is an
 * "event" CPX: cpx_call returns TRUE and the panel then sends it timer,
 * button and key events and asks it to redraw, through the CPXINFO
 * functions, instead of the module running a form of its own.
 */
#define CPX_MODULE
#include "../lib/cpxlib.h"
#include "../lib/osbind.h"

__attribute__((section(".data.start"))) LONG save_vars = 0;

static XCPB *xcpb;
static GRECT work;
static WORD vh = -1;              /* VDI workstation */
static WORD shown = -1;           /* the second on the face */

static char time_text[12] = "00:00:00";
static char date_text[20] = "";
static char s_close[] = "Close";

static TEDINFO t_time = {time_text, "", "", 3, 0, 0, 0x1180, 0, 0, 12, 1};
static TEDINFO t_date = {date_text, "", "", 5, 0, 0, 0x1980, 0, 0, 20, 1};

enum { BACK, TIME, DATE, CLOSE };
static OBJECT tree[] = {
	{-1, TIME, CLOSE, G_BOX, NONE, NORMAL, 0x00001170L, 0, 0, CPX_W, CPX_H},
	{DATE, -1, -1, G_TEXT, NONE, NORMAL, (LONG)&t_time, 12, 140, 80, 16},
	{CLOSE, -1, -1, G_TEXT, NONE, NORMAL, (LONG)&t_date, 12, 158, 120, 10},
	{BACK, -1, -1, G_BUTTON, SELECTABLE | EXIT | DEFAULT | LASTOB, NORMAL,
		(LONG)s_close, 176, 146, 68, 20},
};

#define CX 128
#define CY 70
#define RADIUS 62

/* sin of 0, 6, 12 ... 90 degrees, times 1000 */
static const WORD sin6[16] = {
	0, 105, 208, 309, 407, 500, 588, 669, 743, 809, 866, 914, 951, 978, 995, 1000,
};

static WORD sin60(WORD u)          /* u in 60ths of a turn */
{
	u = (WORD)(((u % 60) + 60) % 60);
	if (u <= 15) return sin6[u];
	if (u <= 30) return sin6[30 - u];
	if (u <= 45) return -sin6[u - 30];
	return -sin6[60 - u];
}

static void hand(WORD u, WORD len, WORD width, WORD colour)
{
	WORD xy[4];
	xy[0] = work.g_x + CX;
	xy[1] = work.g_y + CY;
	xy[2] = xy[0] + (WORD)((LONG)sin60(u) * len / 1000);
	xy[3] = xy[1] - (WORD)((LONG)sin60(u + 15) * len / 1000);
	vsl_width(vh, width);
	vsl_color(vh, colour);
	v_pline(vh, 2, xy);
}

static void read_time(WORD *h, WORD *m, WORD *s)
{
	UWORD t = (UWORD)Tgettime(), d = (UWORD)Tgetdate();
	*h = (t >> 11) & 31;
	*m = (t >> 5) & 63;
	*s = (t & 31) * 2;
	/* GEMDOS keeps seconds in twos; tick the odd ones from the timer */
	static WORD last_even = -1, odd;
	if (*s != last_even) {
		last_even = *s;
		odd = 0;
	} else if (odd) {
		*s += 1;
	}
	odd = !odd;
	static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May",
		"Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	char n[8];
	WORD day = d & 31, mon = (d >> 5) & 15, year = 1980 + ((d >> 9) & 127);
	date_text[0] = 0;
	strcat(date_text, ltoa10(day, n));
	strcat(date_text, " ");
	strcat(date_text, mon >= 1 && mon <= 12 ? months[mon - 1] : "?");
	strcat(date_text, " ");
	strcat(date_text, ltoa10(year, n));
	time_text[0] = (char)('0' + *h / 10); time_text[1] = (char)('0' + *h % 10);
	time_text[3] = (char)('0' + *m / 10); time_text[4] = (char)('0' + *m % 10);
	time_text[6] = (char)('0' + *s / 10); time_text[7] = (char)('0' + *s % 10);
}

static void draw_face(const GRECT *clip, WORD h, WORD m, WORD s)
{
	WORD c[4] = {clip->g_x, clip->g_y, clip->g_x + clip->g_w - 1,
		clip->g_y + clip->g_h - 1};
	vs_clip(vh, 1, c);
	vsf_interior(vh, 1);
	vsf_color(vh, 8);
	vsf_perimeter(vh, 0);
	v_circle(vh, work.g_x + CX, work.g_y + CY, RADIUS);
	vsf_color(vh, 0);
	v_circle(vh, work.g_x + CX, work.g_y + CY, RADIUS - 4);
	for (WORD i = 0; i < 60; i += 5) {
		WORD xy[4];
		WORD r1 = i % 15 ? RADIUS - 10 : RADIUS - 14;
		xy[0] = work.g_x + CX + (WORD)((LONG)sin60(i) * r1 / 1000);
		xy[1] = work.g_y + CY - (WORD)((LONG)sin60(i + 15) * r1 / 1000);
		xy[2] = work.g_x + CX + (WORD)((LONG)sin60(i) * (RADIUS - 6) / 1000);
		xy[3] = work.g_y + CY - (WORD)((LONG)sin60(i + 15) * (RADIUS - 6) / 1000);
		vsl_width(vh, i % 15 ? 1 : 3);
		vsl_color(vh, 1);
		v_pline(vh, 2, xy);
	}
	hand((WORD)((h % 12) * 5 + m / 12), RADIUS - 28, 5, 1);
	hand(m, RADIUS - 14, 3, 1);
	hand(s, RADIUS - 10, 1, 2);
	vsf_color(vh, 2);
	v_circle(vh, work.g_x + CX, work.g_y + CY, 3);
	vs_clip(vh, 0, 0);
}

static void redraw(GRECT *area)
{
	WORD h, m, s;
	read_time(&h, &m, &s);
	shown = s;
	tree[BACK].ob_x = work.g_x;
	tree[BACK].ob_y = work.g_y;
	for (GRECT *r = X_GetFirstRect(xcpb, area); r; r = X_GetNextRect(xcpb)) {
		objc_draw(tree, BACK, MAX_DEPTH, r->g_x, r->g_y, r->g_w, r->g_h);
		draw_face(r, h, m, s);
	}
}

static void close_vdi(void)
{
	if (vh > 0)
		v_clsvwk(vh);
	vh = -1;
}

static void cpx_draw(GRECT *clip)
{
	redraw(clip);
}

static void cpx_wmove(GRECT *w)
{
	work = *w;
}

static void cpx_timer(WORD *event)
{
	WORD h, m, s;
	read_time(&h, &m, &s);
	if (s != shown)
		redraw(&work);
	(void)event;
}

/* The panel passes WORDs as 16 bits: these take their arguments through
 * frame thunks (lib/cpxlib.h). */
LONG f_cpx_key(const UWORD *f)
{
	WORD key = FW(f, 1), *event = FP(f, 2);
	if ((key & 0xFF) == '\r' || (key & 0xFF) == 27) {
		close_vdi();
		*event = 1;
	}
	return 0;
}
FRAME_THUNK(cpx_key, f_cpx_key);

LONG f_cpx_button(const UWORD *f)
{
	MRETS *mr = FP(f, 0);
	WORD clicks = FW(f, 2), *event = FP(f, 3);
	if (objc_find(tree, BACK, MAX_DEPTH, mr->x, mr->y) != CLOSE)
		return 0;
	WORD next;
	if (!form_button(tree, CLOSE, clicks, &next)) {
		tree[CLOSE].ob_state &= ~SELECTED;
		close_vdi();
		*event = 1;
	}
	return 0;
}
FRAME_THUNK(cpx_button, f_cpx_button);

LONG f_cpx_close(const UWORD *f)
{
	close_vdi();
	return 0;
}
FRAME_THUNK(cpx_close, f_cpx_close);

static WORD cpx_call(GRECT *w)
{
	work = *w;
	WORD in[11] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2}, out[57];
	vh = xcpb->handle;
	v_opnvwk(in, &vh, out);
	redraw(&work);
	X_Set_Evnt_Mask(xcpb, MU_TIMER | MU_BUTTON | MU_KEYBD, 0, 0, 250L);
	return 1;
}

static CPXINFO info = {cpx_call, cpx_draw, cpx_wmove, cpx_timer,
	(void *)cpx_key, (void *)cpx_button, 0, 0, 0, (void *)cpx_close};

CPXINFO *cpx_init(XCPB *x)
{
	xcpb = x;
	return &info;
}
