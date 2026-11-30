/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Just enough AES and VDI bindings for the gemrun GEM test program. Calls
 * fill the classic parameter arrays and go through TRAP #2.
 */
#ifndef GEMBIND_H
#define GEMBIND_H

typedef struct { short x, y, w, h; } GRECT;

typedef struct {
	short ob_next, ob_head, ob_tail;
	unsigned short ob_type, ob_flags, ob_state;
	long ob_spec;
	short ob_x, ob_y, ob_width, ob_height;
} OBJECT;

typedef struct {
	OBJECT *pb_tree;
	short pb_obj, pb_prevstate, pb_currstate;
	short pb_x, pb_y, pb_w, pb_h;
	short pb_xc, pb_yc, pb_wc, pb_hc;
	long pb_parm;
} PARMBLK;

typedef struct {
	short (*ub_code)(PARMBLK *pb);
	long ub_parm;
} USERBLK;

typedef struct {
	char *te_ptext, *te_ptmplt, *te_pvalid;
	short te_font, te_junk1, te_just, te_color, te_junk2, te_thickness;
	short te_txtlen, te_tmplen;
} TEDINFO;

static short control[12], global[15], int_in[16], int_out[8];
static long addr_in[4], addr_out[2];
static long aespb[6] = {(long)control, (long)global, (long)int_in,
	(long)int_out, (long)addr_in, (long)addr_out};

static short contrl[12], intin[128], ptsin[128], intout[128], ptsout[128];
static long vdipb[5] = {(long)contrl, (long)intin, (long)ptsin, (long)intout,
	(long)ptsout};

static short aes(short op, short ni, short no, short nai, short nao)
{
	control[0] = op; control[1] = ni; control[2] = no;
	control[3] = nai; control[4] = nao;
	__asm__ volatile("move.l %0,%%d1\n\tmove.w #200,%%d0\n\ttrap #2"
		: : "g"((long)aespb) : "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
	return int_out[0];
}

static void vdi(short op, short npts, short nint, short handle)
{
	contrl[0] = op; contrl[1] = npts; contrl[3] = nint; contrl[6] = handle;
	__asm__ volatile("move.l %0,%%d1\n\tmove.w #115,%%d0\n\ttrap #2"
		: : "g"((long)vdipb) : "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
}

/* ---- AES ---- */
#define appl_init()          aes(10, 0, 1, 0, 0)
#define appl_exit()          aes(19, 0, 1, 0, 0)
static short evnt_multi(short flags, short clicks, short mask, short state,
		long ms, short *buf, short *mx, short *my, short *mb, short *ks,
		short *key, short *nclicks)
{
	int_in[0] = flags; int_in[1] = clicks; int_in[2] = mask; int_in[3] = state;
	for (int i = 4; i < 14; i++)
		int_in[i] = 0;
	int_in[14] = (short)ms; int_in[15] = (short)(ms >> 16);
	addr_in[0] = (long)buf;
	aes(25, 16, 7, 1, 0);
	*mx = int_out[1]; *my = int_out[2]; *mb = int_out[3];
	*ks = int_out[4]; *key = int_out[5]; *nclicks = int_out[6];
	return int_out[0];
}
#define MU_KEYBD  0x01
#define MU_BUTTON 0x02
#define MU_MESAG  0x10
#define MU_TIMER  0x20
static short menu_bar(OBJECT *t, short show)
{ int_in[0] = show; addr_in[0] = (long)t; return aes(30, 1, 1, 1, 0); }
static short menu_icheck(OBJECT *t, short item, short on)
{ int_in[0] = item; int_in[1] = on; addr_in[0] = (long)t; return aes(31, 2, 1, 1, 0); }
static short menu_tnormal(OBJECT *t, short title, short normal)
{ int_in[0] = title; int_in[1] = normal; addr_in[0] = (long)t; return aes(33, 2, 1, 1, 0); }
static short objc_draw(OBJECT *t, short start, short depth, short x, short y,
		short w, short h)
{
	int_in[0] = start; int_in[1] = depth; int_in[2] = x; int_in[3] = y;
	int_in[4] = w; int_in[5] = h; addr_in[0] = (long)t;
	return aes(42, 6, 1, 1, 0);
}
static short form_do(OBJECT *t, short edit)
{ int_in[0] = edit; addr_in[0] = (long)t; return aes(50, 1, 1, 1, 0); }
static short form_dial(short op, short x, short y, short w, short h)
{
	int_in[0] = op; int_in[1] = int_in[2] = int_in[3] = int_in[4] = 0;
	int_in[5] = x; int_in[6] = y; int_in[7] = w; int_in[8] = h;
	return aes(51, 9, 1, 0, 0);
}
static short form_alert(short def, const char *s)
{ int_in[0] = def; addr_in[0] = (long)s; return aes(52, 1, 1, 1, 0); }
static short form_keybd(OBJECT *t, short obj, short next, short key,
	short *onext, short *okey)
{
	addr_in[0] = (long)t;
	int_in[0] = obj; int_in[1] = key; int_in[2] = next;
	aes(55, 3, 3, 1, 0);
	*onext = int_out[1]; *okey = int_out[2];
	return int_out[0];
}
static short form_center(OBJECT *t, short *x, short *y, short *w, short *h)
{
	addr_in[0] = (long)t;
	aes(54, 0, 5, 1, 0);
	*x = int_out[1]; *y = int_out[2]; *w = int_out[3]; *h = int_out[4];
	return int_out[0];
}
static short graf_handle(short *cw, short *ch, short *bw, short *bh)
{
	aes(77, 0, 5, 0, 0);
	*cw = int_out[1]; *ch = int_out[2]; *bw = int_out[3]; *bh = int_out[4];
	return int_out[0];
}
static void graf_mkstate(short *mx, short *my, short *mb, short *ks)
{
	aes(79, 0, 5, 0, 0);
	*mx = int_out[1]; *my = int_out[2]; *mb = int_out[3]; *ks = int_out[4];
}
static short graf_mouse(short form)
{ int_in[0] = form; addr_in[0] = 0; return aes(78, 1, 1, 1, 0); }
static short wind_create(short kind, short x, short y, short w, short h)
{
	int_in[0] = kind; int_in[1] = x; int_in[2] = y; int_in[3] = w; int_in[4] = h;
	return aes(100, 5, 1, 0, 0);
}
static short wind_open(short h, short x, short y, short w, short hh)
{
	int_in[0] = h; int_in[1] = x; int_in[2] = y; int_in[3] = w; int_in[4] = hh;
	return aes(101, 5, 5, 0, 0);
}
static short wind_close(short h) { int_in[0] = h; return aes(102, 1, 1, 0, 0); }
static short wind_delete(short h) { int_in[0] = h; return aes(103, 1, 1, 0, 0); }
static short wind_get(short h, short field, short *a, short *b, short *c, short *d)
{
	int_in[0] = h; int_in[1] = field;
	aes(104, 2, 5, 0, 0);
	*a = int_out[1]; *b = int_out[2]; *c = int_out[3]; *d = int_out[4];
	return int_out[0];
}
static short wind_set(short h, short field, short a, short b, short c, short d)
{
	int_in[0] = h; int_in[1] = field; int_in[2] = a; int_in[3] = b;
	int_in[4] = c; int_in[5] = d;
	return aes(105, 6, 1, 0, 0);
}
static short wind_set_str(short h, short field, const char *s)
{
	long p = (long)s;
	return wind_set(h, field, (short)(p >> 16), (short)p, 0, 0);
}
static short wind_calc(short type, short kind, short x, short y, short w,
		short h, short *ox, short *oy, short *ow, short *oh)
{
	int_in[0] = type; int_in[1] = kind; int_in[2] = x; int_in[3] = y;
	int_in[4] = w; int_in[5] = h;
	aes(108, 6, 5, 0, 0);
	*ox = int_out[1]; *oy = int_out[2]; *ow = int_out[3]; *oh = int_out[4];
	return int_out[0];
}
static short wind_update(short mode) { int_in[0] = mode; return aes(107, 1, 1, 0, 0); }
static short fsel_exinput(char *path, char *file, short *button, const char *title)
{
	addr_in[0] = (long)path; addr_in[1] = (long)file; addr_in[2] = (long)title;
	aes(91, 0, 2, 3, 0);
	*button = int_out[1];
	return int_out[0];
}
static short rsrc_load(const char *name)
{ addr_in[0] = (long)name; return aes(110, 0, 1, 1, 0); }
static short rsrc_free(void) { return aes(111, 0, 1, 0, 0); }
static short rsrc_gaddr(short type, short index, void *addr)
{
	int_in[0] = type; int_in[1] = index;
	aes(112, 2, 1, 0, 1);
	*(long *)addr = addr_out[0];
	return int_out[0];
}

#define WF_NAME 2
#define WF_INFO 3
#define WF_WORKXYWH 4
#define WF_CURRXYWH 5
#define WF_FULLXYWH 7
#define WF_VSLIDE 9
#define WF_FIRSTXYWH 11
#define WF_NEXTXYWH 12
#define WF_VSLSIZE 16
#define FMD_START 0
#define FMD_FINISH 3
#define R_TREE 0
#define R_STRING 5

/* ---- VDI ---- */
static short v_opnvwk(short *work_in, short *handle, short *work_out)
{
	for (int i = 0; i < 11; i++)
		intin[i] = work_in[i];
	contrl[5] = 0;
	vdi(100, 0, 11, *handle);
	*handle = contrl[6];
	for (int i = 0; i < 45; i++)
		work_out[i] = intout[i];
	return *handle;
}
static void v_clsvwk(short h) { vdi(101, 0, 0, h); }
static void vs_clip(short h, short on, short *xy)
{
	intin[0] = on;
	for (int i = 0; i < 4; i++)
		ptsin[i] = xy[i];
	vdi(129, 2, 1, h);
}
static void vsf_color(short h, short c) { intin[0] = c; vdi(25, 0, 1, h); }
static void vsf_interior(short h, short s) { intin[0] = s; vdi(23, 0, 1, h); }
static void vsf_style(short h, short s) { intin[0] = s; vdi(24, 0, 1, h); }
static void vsf_perimeter(short h, short on) { intin[0] = on; vdi(104, 0, 1, h); }
static void vsl_color(short h, short c) { intin[0] = c; vdi(17, 0, 1, h); }
static void vsl_width(short h, short w) { ptsin[0] = w; ptsin[1] = 0; vdi(16, 1, 0, h); }
static void vst_color(short h, short c) { intin[0] = c; vdi(22, 0, 1, h); }
static void vst_effects(short h, short e) { intin[0] = e; vdi(106, 0, 1, h); }
static void vswr_mode(short h, short m) { intin[0] = m; vdi(32, 0, 1, h); }
static void v_bar(short h, short *xy)
{
	for (int i = 0; i < 4; i++)
		ptsin[i] = xy[i];
	contrl[5] = 1;
	vdi(11, 2, 0, h);
}
typedef struct { long addr; short w, h, wdwidth, stand, planes, r1, r2, r3; } MFDB;
static void vro_cpyfm(short h, short mode, short *xy, MFDB *src, MFDB *dst)
{
	intin[0] = mode;
	for (int i = 0; i < 8; i++)
		ptsin[i] = xy[i];
	long *p = (long *)&contrl[7];
	p[0] = (long)src;
	p[1] = (long)dst;
	vdi(109, 4, 1, h);
}
static void vr_recfl(short h, short *xy)
{
	for (int i = 0; i < 4; i++)
		ptsin[i] = xy[i];
	vdi(114, 2, 0, h);
}
static void v_pline(short h, short n, short *xy)
{
	for (int i = 0; i < 2 * n; i++)
		ptsin[i] = xy[i];
	vdi(6, n, 0, h);
}
static void v_circle(short h, short x, short y, short r)
{
	ptsin[0] = x; ptsin[1] = y; ptsin[2] = ptsin[3] = 0; ptsin[4] = r; ptsin[5] = 0;
	contrl[5] = 4;
	vdi(11, 3, 0, h);
}
static void v_ellipse(short h, short x, short y, short rx, short ry)
{
	ptsin[0] = x; ptsin[1] = y; ptsin[2] = rx; ptsin[3] = ry;
	contrl[5] = 5;
	vdi(11, 2, 0, h);
}
static void v_rfbox(short h, short *xy)
{
	for (int i = 0; i < 4; i++)
		ptsin[i] = xy[i];
	contrl[5] = 9;
	vdi(11, 2, 0, h);
}
static void v_gtext(short h, short x, short y, const char *s)
{
	short n = 0;
	while (s[n] && n < 127) {
		intin[n] = (unsigned char)s[n];
		n++;
	}
	ptsin[0] = x; ptsin[1] = y;
	vdi(8, 1, n, h);
}

#endif
