/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * AES and VDI bindings: each call fills the classic parameter arrays and
 * goes through TRAP #2. Plus the bits of a C library the programs need.
 */
#include "gem.h"

static WORD control[12], global[15], int_in[16], int_out[8];
static LONG addr_in[4], addr_out[2];
static LONG aespb[6] = {(LONG)control, (LONG)global, (LONG)int_in,
	(LONG)int_out, (LONG)addr_in, (LONG)addr_out};

static WORD contrl[12], intin[128], ptsin[128], intout[128], ptsout[128];
static LONG vdipb[5] = {(LONG)contrl, (LONG)intin, (LONG)ptsin, (LONG)intout,
	(LONG)ptsout};

WORD gl_apid;

static WORD aes(WORD op, WORD ni, WORD no, WORD nai, WORD nao)
{
	control[0] = op; control[1] = ni; control[2] = no;
	control[3] = nai; control[4] = nao;
	__asm__ volatile("move.l %0,%%d1\n\tmove.w #200,%%d0\n\ttrap #2"
		: : "g"((LONG)aespb) : "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
	return int_out[0];
}

static void vdi(WORD op, WORD npts, WORD nint, WORD handle)
{
	contrl[0] = op; contrl[1] = npts; contrl[3] = nint; contrl[5] = 0;
	contrl[6] = handle;
	__asm__ volatile("move.l %0,%%d1\n\tmove.w #115,%%d0\n\ttrap #2"
		: : "g"((LONG)vdipb) : "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
}

WORD appl_init(void)
{
	gl_apid = aes(10, 0, 1, 0, 0);
	return gl_apid;
}

WORD appl_exit(void) { return aes(19, 0, 1, 0, 0); }

WORD appl_write(WORD id, WORD len, void *buf)
{
	int_in[0] = id; int_in[1] = len; addr_in[0] = (LONG)buf;
	return aes(12, 2, 1, 1, 0);
}

WORD evnt_multi(WORD flags, WORD clicks, WORD mask, WORD state,
	const MOBLK *m1, const MOBLK *m2, WORD *msg, LONG ms,
	WORD *mx, WORD *my, WORD *mb, WORD *ks, WORD *key, WORD *nclicks)
{
	static const MOBLK none;
	if (!m1) m1 = &none;
	if (!m2) m2 = &none;
	int_in[0] = flags; int_in[1] = clicks; int_in[2] = mask; int_in[3] = state;
	int_in[4] = m1->m_out; int_in[5] = m1->m_x; int_in[6] = m1->m_y;
	int_in[7] = m1->m_w; int_in[8] = m1->m_h;
	int_in[9] = m2->m_out; int_in[10] = m2->m_x; int_in[11] = m2->m_y;
	int_in[12] = m2->m_w; int_in[13] = m2->m_h;
	int_in[14] = (WORD)ms; int_in[15] = (WORD)(ms >> 16);
	addr_in[0] = (LONG)msg;
	aes(25, 16, 7, 1, 0);
	*mx = int_out[1]; *my = int_out[2]; *mb = int_out[3];
	*ks = int_out[4]; *key = int_out[5]; *nclicks = int_out[6];
	return int_out[0];
}

WORD evnt_timer(LONG ms)
{
	int_in[0] = (WORD)ms; int_in[1] = (WORD)(ms >> 16);
	return aes(24, 2, 1, 0, 0);
}

WORD objc_draw(OBJECT *t, WORD start, WORD depth, WORD x, WORD y, WORD w, WORD h)
{
	int_in[0] = start; int_in[1] = depth; int_in[2] = x; int_in[3] = y;
	int_in[4] = w; int_in[5] = h; addr_in[0] = (LONG)t;
	return aes(42, 6, 1, 1, 0);
}

WORD objc_find(OBJECT *t, WORD start, WORD depth, WORD x, WORD y)
{
	int_in[0] = start; int_in[1] = depth; int_in[2] = x; int_in[3] = y;
	addr_in[0] = (LONG)t;
	return aes(43, 4, 1, 1, 0);
}

WORD objc_offset(OBJECT *t, WORD obj, WORD *x, WORD *y)
{
	int_in[0] = obj; addr_in[0] = (LONG)t;
	aes(44, 1, 3, 1, 0);
	*x = int_out[1]; *y = int_out[2];
	return int_out[0];
}

WORD objc_edit(OBJECT *t, WORD obj, WORD ch, WORD *idx, WORD kind)
{
	int_in[0] = obj; int_in[1] = ch; int_in[2] = *idx; int_in[3] = kind;
	addr_in[0] = (LONG)t;
	aes(46, 4, 2, 1, 0);
	*idx = int_out[1];
	return int_out[0];
}

WORD objc_change(OBJECT *t, WORD obj, GRECT *c, WORD state, WORD redraw)
{
	int_in[0] = obj; int_in[1] = 0;
	int_in[2] = c->g_x; int_in[3] = c->g_y; int_in[4] = c->g_w; int_in[5] = c->g_h;
	int_in[6] = state; int_in[7] = redraw; addr_in[0] = (LONG)t;
	return aes(47, 8, 1, 1, 0);
}

WORD form_button(OBJECT *t, WORD obj, WORD clicks, WORD *next)
{
	int_in[0] = obj; int_in[1] = clicks; addr_in[0] = (LONG)t;
	aes(56, 2, 2, 1, 0);
	*next = int_out[1];
	return int_out[0];
}

WORD form_alert(WORD def, const char *s)
{
	int_in[0] = def; addr_in[0] = (LONG)s;
	return aes(52, 1, 1, 1, 0);
}

WORD form_dial(WORD op, WORD x, WORD y, WORD w, WORD h)
{
	int_in[0] = op; int_in[1] = int_in[2] = int_in[3] = int_in[4] = 0;
	int_in[5] = x; int_in[6] = y; int_in[7] = w; int_in[8] = h;
	return aes(51, 9, 1, 0, 0);
}

WORD graf_handle(WORD *cw, WORD *ch, WORD *bw, WORD *bh)
{
	aes(77, 0, 5, 0, 0);
	*cw = int_out[1]; *ch = int_out[2]; *bw = int_out[3]; *bh = int_out[4];
	return int_out[0];
}

WORD graf_mouse(WORD form, const MFORM *mf)
{
	int_in[0] = form; addr_in[0] = (LONG)mf;
	return aes(78, 1, 1, 1, 0);
}

WORD graf_mkstate(WORD *mx, WORD *my, WORD *mb, WORD *ks)
{
	aes(79, 0, 5, 0, 0);
	*mx = int_out[1]; *my = int_out[2]; *mb = int_out[3]; *ks = int_out[4];
	return int_out[0];
}

WORD wind_create(WORD kind, WORD x, WORD y, WORD w, WORD h)
{
	int_in[0] = kind; int_in[1] = x; int_in[2] = y; int_in[3] = w; int_in[4] = h;
	return aes(100, 5, 1, 0, 0);
}

WORD wind_open(WORD h, WORD x, WORD y, WORD w, WORD hh)
{
	int_in[0] = h; int_in[1] = x; int_in[2] = y; int_in[3] = w; int_in[4] = hh;
	return aes(101, 5, 5, 0, 0);
}

WORD wind_close(WORD h) { int_in[0] = h; return aes(102, 1, 1, 0, 0); }
WORD wind_delete(WORD h) { int_in[0] = h; return aes(103, 1, 1, 0, 0); }

WORD wind_get(WORD h, WORD field, WORD *a, WORD *b, WORD *c, WORD *d)
{
	int_in[0] = h; int_in[1] = field;
	aes(104, 2, 5, 0, 0);
	*a = int_out[1]; *b = int_out[2]; *c = int_out[3]; *d = int_out[4];
	return int_out[0];
}

WORD wind_set(WORD h, WORD field, WORD a, WORD b, WORD c, WORD d)
{
	int_in[0] = h; int_in[1] = field; int_in[2] = a; int_in[3] = b;
	int_in[4] = c; int_in[5] = d;
	return aes(105, 6, 1, 0, 0);
}

WORD wind_set_str(WORD h, WORD field, const char *s)
{
	LONG p = (LONG)s;
	return wind_set(h, field, (WORD)(p >> 16), (WORD)p, 0, 0);
}

WORD wind_calc(WORD type, WORD kind, WORD x, WORD y, WORD w, WORD h,
	WORD *ox, WORD *oy, WORD *ow, WORD *oh)
{
	int_in[0] = type; int_in[1] = kind; int_in[2] = x; int_in[3] = y;
	int_in[4] = w; int_in[5] = h;
	aes(108, 6, 5, 0, 0);
	*ox = int_out[1]; *oy = int_out[2]; *ow = int_out[3]; *oh = int_out[4];
	return int_out[0];
}

WORD wind_update(WORD mode) { int_in[0] = mode; return aes(107, 1, 1, 0, 0); }

WORD rsrc_obfix(OBJECT *t, WORD obj)
{
	int_in[0] = obj; addr_in[0] = (LONG)t;
	return aes(114, 1, 1, 1, 0);
}

/* ---- VDI ---- */

WORD v_opnvwk(WORD *work_in, WORD *handle, WORD *work_out)
{
	for (int i = 0; i < 11; i++)
		intin[i] = work_in[i];
	vdi(100, 0, 11, *handle);
	*handle = contrl[6];
	for (int i = 0; i < 45; i++)
		work_out[i] = intout[i];
	return *handle;
}

void v_clsvwk(WORD h) { vdi(101, 0, 0, h); }

void vs_clip(WORD h, WORD on, const WORD *xy)
{
	intin[0] = on;
	for (int i = 0; i < 4; i++)
		ptsin[i] = xy ? xy[i] : 0;
	vdi(129, 2, 1, h);
}

void vsf_color(WORD h, WORD c) { intin[0] = c; vdi(25, 0, 1, h); }
void vsf_interior(WORD h, WORD s) { intin[0] = s; vdi(23, 0, 1, h); }
void vsf_style(WORD h, WORD s) { intin[0] = s; vdi(24, 0, 1, h); }
void vsf_perimeter(WORD h, WORD on) { intin[0] = on; vdi(104, 0, 1, h); }
void vsl_color(WORD h, WORD c) { intin[0] = c; vdi(17, 0, 1, h); }
void vsl_width(WORD h, WORD w) { ptsin[0] = w; ptsin[1] = 0; vdi(16, 1, 0, h); }
void vst_color(WORD h, WORD c) { intin[0] = c; vdi(22, 0, 1, h); }
void vst_font(WORD h, WORD font) { intin[0] = font; vdi(21, 0, 1, h); }
WORD vst_load_fonts(WORD h) { intin[0] = 0; vdi(119, 0, 1, h); return intout[0]; }
void vswr_mode(WORD h, WORD mode) { intin[0] = mode; vdi(32, 0, 1, h); }

void vst_height(WORD h, WORD height, WORD *cw, WORD *ch, WORD *bw, WORD *bh)
{
	ptsin[0] = 0; ptsin[1] = height;
	vdi(12, 1, 0, h);
	*cw = ptsout[0]; *ch = ptsout[1]; *bw = ptsout[2]; *bh = ptsout[3];
}

void vst_alignment(WORD h, WORD hor, WORD ver, WORD *ho, WORD *vo)
{
	intin[0] = hor; intin[1] = ver;
	vdi(39, 0, 2, h);
	*ho = intout[0]; *vo = intout[1];
}

void v_bar(WORD h, const WORD *xy)
{
	for (int i = 0; i < 4; i++)
		ptsin[i] = xy[i];
	contrl[5] = 1;
	contrl[0] = 11; contrl[1] = 2; contrl[3] = 0; contrl[6] = h;
	__asm__ volatile("move.l %0,%%d1\n\tmove.w #115,%%d0\n\ttrap #2"
		: : "g"((LONG)vdipb) : "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
}

void v_pline(WORD h, WORD n, const WORD *xy)
{
	for (int i = 0; i < 2 * n; i++)
		ptsin[i] = xy[i];
	vdi(6, n, 0, h);
}

void v_circle(WORD h, WORD x, WORD y, WORD r)
{
	ptsin[0] = x; ptsin[1] = y; ptsin[2] = 0; ptsin[3] = 0;
	ptsin[4] = r; ptsin[5] = 0;
	contrl[0] = 11; contrl[1] = 3; contrl[3] = 0; contrl[5] = 4; contrl[6] = h;
	__asm__ volatile("move.l %0,%%d1\n\tmove.w #115,%%d0\n\ttrap #2"
		: : "g"((LONG)vdipb) : "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
}

void v_gtext(WORD h, WORD x, WORD y, const char *s)
{
	int n = 0;
	while (s[n] && n < 127) {
		intin[n] = (unsigned char)s[n];
		n++;
	}
	ptsin[0] = x; ptsin[1] = y;
	vdi(8, 1, n, h);
}

/* ---- C library ---- */

void *memcpy(void *d, const void *s, size_t n)
{
	char *dp = d;
	const char *sp = s;
	while (n--)
		*dp++ = *sp++;
	return d;
}

void *memmove(void *d, const void *s, size_t n)
{
	char *dp = d;
	const char *sp = s;
	if (dp < sp)
		while (n--)
			*dp++ = *sp++;
	else
		while (n--)
			dp[n] = sp[n];
	return d;
}

void *memset(void *d, int c, size_t n)
{
	char *dp = d;
	while (n--)
		*dp++ = (char)c;
	return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
	const unsigned char *x = a, *y = b;
	for (; n; n--, x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}

size_t strlen(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}

char *strcpy(char *d, const char *s)
{
	char *r = d;
	while ((*d++ = *s++))
		;
	return r;
}

char *strcat(char *d, const char *s)
{
	strcpy(d + strlen(d), s);
	return d;
}

int strcmp(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
	for (; n; n--, a++, b++) {
		if (*a != *b)
			return (unsigned char)*a - (unsigned char)*b;
		if (!*a)
			break;
	}
	return 0;
}

char *strchr(const char *s, int c)
{
	for (;; s++) {
		if (*s == (char)c)
			return (char *)s;
		if (!*s)
			return 0;
	}
}

char *strrchr(const char *s, int c)
{
	const char *r = 0;
	for (;; s++) {
		if (*s == (char)c)
			r = s;
		if (!*s)
			return (char *)r;
	}
}

char *ltoa10(LONG n, char *buf)
{
	char tmp[12];
	int i = 0, j = 0;
	unsigned long u = n < 0 ? -(unsigned long)n : (unsigned long)n;
	do {
		tmp[i++] = (char)('0' + u % 10);
		u /= 10;
	} while (u);
	if (n < 0)
		buf[j++] = '-';
	while (i)
		buf[j++] = tmp[--i];
	buf[j] = 0;
	return buf;
}

/* 32-bit multiply and divide: the 68000 only does 16 bits, and there is no
 * libgcc for it here. */
unsigned long __mulsi3(unsigned long a, unsigned long b)
{
	unsigned short al = (unsigned short)a, ah = (unsigned short)(a >> 16);
	unsigned short bl = (unsigned short)b, bh = (unsigned short)(b >> 16);
	unsigned long r;
	__asm__("mulu.w %1,%0" : "=d"(r) : "d"(bl), "0"((unsigned long)al));
	unsigned long m1, m2;
	__asm__("mulu.w %1,%0" : "=d"(m1) : "d"(bl), "0"((unsigned long)ah));
	__asm__("mulu.w %1,%0" : "=d"(m2) : "d"(bh), "0"((unsigned long)al));
	return r + ((m1 + m2) << 16);
}

unsigned long __udivmodsi4(unsigned long n, unsigned long d, unsigned long *rem)
{
	unsigned long q = 0, bit = 1;
	if (!d)
		return 0;
	while (d < n && !(d & 0x80000000UL)) {
		d <<= 1;
		bit <<= 1;
	}
	while (bit) {
		if (n >= d) {
			n -= d;
			q |= bit;
		}
		d >>= 1;
		bit >>= 1;
	}
	if (rem)
		*rem = n;
	return q;
}

unsigned long __udivsi3(unsigned long n, unsigned long d)
{
	return __udivmodsi4(n, d, 0);
}

unsigned long __umodsi3(unsigned long n, unsigned long d)
{
	unsigned long r;
	__udivmodsi4(n, d, &r);
	return r;
}

long __divsi3(long n, long d)
{
	int neg = (n < 0) != (d < 0);
	unsigned long q = __udivsi3(n < 0 ? -(unsigned long)n : (unsigned long)n,
		d < 0 ? -(unsigned long)d : (unsigned long)d);
	return neg ? -(long)q : (long)q;
}

long __modsi3(long n, long d)
{
	unsigned long r = __umodsi3(n < 0 ? -(unsigned long)n : (unsigned long)n,
		d < 0 ? -(unsigned long)d : (unsigned long)d);
	return n < 0 ? -(long)r : (long)r;
}
