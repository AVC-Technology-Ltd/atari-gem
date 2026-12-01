/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Line-A: the ST's low level graphics, the $Axxx opcodes. $A000 hands out
 * the variable block, the three system fonts and a table of the routines;
 * the others draw straight into screen memory as TOS does: pixels, lines,
 * filled rectangles and polygons, bit blocks, text, sprites, raster copies
 * and seed fill. Games and paint programs use it because it is fast on a
 * real ST, and it needs no window.
 */
#include "machine.h"
#include "tos.h"

#include "m68k.h"

#include <stdlib.h>
#include <string.h>

#ifdef HAVE_GEM
#include "gem/gem.h"
#endif

/* The variables, by offset from LINEA_VARS. */
enum {
	CUR_FONT = -0x38E, M_POS_HX = -0x35A, M_POS_HY = -0x358,
	INQ_TAB = -0x346, DEV_TAB = -0x2B4, GCURX = -0x25A, GCURY = -0x258,
	M_HID_CT = -0x256, MOUSE_BT = -0x254, SIZ_TAB = -0x1F2,
	DEF_FONT = -0x1CC, FONT_RING = -0x1C8, FONT_COUNT = -0x1B8,
	V_CEL_HT = -0x2E, V_CEL_MX = -0x2C, V_CEL_MY = -0x2A, V_CEL_WR = -0x28,
	V_COL_BG = -0x26, V_COL_FG = -0x24, V_FNT_AD = -0x16, V_FNT_ND = -0x12,
	V_FNT_ST = -0x10, V_FNT_WD = -0x0E, V_REZ_HZ = -0x0C, V_OFF_AD = -0x0A,
	V_REZ_VT = -0x04, BYTES_LIN = -0x02,
	V_PLANES = 0, V_LIN_WR = 2, CONTRL = 4, INTIN = 8, PTSIN = 12,
	INTOUT = 16, PTSOUT = 20, COLBIT0 = 24, LSTLIN = 32, LNMASK = 34,
	WMODE = 36, X1 = 38, Y1 = 40, X2 = 42, Y2 = 44, PATPTR = 46,
	PATMSK = 50, MFILL = 52, CLIP = 54, XMINCL = 56, YMINCL = 58,
	XMAXCL = 60, YMAXCL = 62, XDDA = 64, DDAINC = 66, SCALDIR = 68,
	MONO = 70, SOURCEX = 72, SOURCEY = 74, DESTX = 76, DESTY = 78,
	DELX = 80, DELY = 82, FBASE = 84, FWIDTH = 88, STYLE = 90,
	LITEMASK = 92, SKEWMASK = 94, WEIGHT = 96, ROFF = 98, LOFF = 100,
	SCALE = 102, CHUP = 104, TEXTFG = 106, SCRTCHP = 108, SCRPT2 = 112,
	TEXTBG = 114, COPYTRAN = 116, SEEDABORT = 118,
};

/* Where the parameter arrays, the fonts and the routines live. */
#define LA_CONTRL   0x1CC0u
#define LA_INTIN    0x1CE0u
#define LA_PTSIN    0x1D60u
#define LA_INTOUT   0x1E60u
#define LA_PTSOUT   0x1EE0u
#define LA_SCRATCH  0x1F60u
#define LA_ROUTINES (ROM_BASE + 0x600u)    /* 16 x "$A00n; rts" */
#define LA_FONT_HDR (ROM_BASE + 0x1000u)   /* 3 headers, $60 apart */
#define LA_FONT_OFF (ROM_BASE + 0x1200u)   /* 3 offset tables, $200 apart */
#define LA_FONT_DAT (ROM_BASE + 0x2000u)   /* 3 bitmaps, $1000 apart */

static int16_t vw(int off) { return (int16_t)mem_r16(LINEA_VARS + (uint32_t)off); }
static uint32_t vl(int off) { return mem_r32(LINEA_VARS + (uint32_t)off); }
static void set_vw(int off, int v) { mem_w16(LINEA_VARS + (uint32_t)off, (uint16_t)v); }
static void set_vl(int off, uint32_t v) { mem_w32(LINEA_VARS + (uint32_t)off, v); }

/* ROM is read only to the program, so its fonts are written here. */
static void rom16(uint32_t a, uint16_t v)
{
	M.rom[a - ROM_BASE] = (uint8_t)(v >> 8);
	M.rom[a - ROM_BASE + 1] = (uint8_t)v;
}

static void rom32(uint32_t a, uint32_t v)
{
	rom16(a, (uint16_t)(v >> 16));
	rom16(a + 2, (uint16_t)v);
}

/* ---- the system fonts: 6x6, 8x8 and 8x16 ---- */

static const struct {
	int point, w, h, top, ascent, half, descent, bottom;
	const char *name;
} fonts[3] = {
	{8, 6, 6, 4, 4, 3, 1, 1, "6x6 system font"},
	{9, 8, 8, 6, 6, 4, 1, 1, "8x8 system font"},
	{10, 8, 16, 13, 11, 8, 2, 2, "8x16 system font"},
};

static uint32_t font_hdr(int i) { return LA_FONT_HDR + 0x60u * (uint32_t)i; }
static uint32_t font_dat(int i) { return LA_FONT_DAT + 0x1000u * (uint32_t)i; }

static void fonts_build(void)
{
	for (int i = 0; i < 3; i++) {
		uint32_t h = font_hdr(i), off = LA_FONT_OFF + 0x200u * (uint32_t)i;
		int fw = 256 * fonts[i].w / 8;
		rom16(h + 0, 1);                           /* font_id: system */
		rom16(h + 2, (uint16_t)fonts[i].point);
		for (int k = 0; fonts[i].name[k]; k++)
			M.rom[h + 4 + (uint32_t)k - ROM_BASE] = (uint8_t)fonts[i].name[k];
		rom16(h + 36, 0);                          /* first_ade */
		rom16(h + 38, 255);                        /* last_ade */
		rom16(h + 40, (uint16_t)fonts[i].top);
		rom16(h + 42, (uint16_t)fonts[i].ascent);
		rom16(h + 44, (uint16_t)fonts[i].half);
		rom16(h + 46, (uint16_t)fonts[i].descent);
		rom16(h + 48, (uint16_t)fonts[i].bottom);
		rom16(h + 50, (uint16_t)(fonts[i].w - 1)); /* max_char_width */
		rom16(h + 52, (uint16_t)fonts[i].w);       /* max_cell_width */
		rom16(h + 58, 1);                          /* thicken */
		rom16(h + 60, 1);                          /* ul_size */
		rom16(h + 62, 0x5555);                     /* lighten */
		rom16(h + 64, 0x5555);                     /* skew */
		rom16(h + 66, i == 2 ? 0x0D : 0x0C);       /* Motorola order, mono */
		rom32(h + 68, 0);                          /* no horizontal offsets */
		rom32(h + 72, off);
		rom32(h + 76, font_dat(i));
		rom16(h + 80, (uint16_t)fw);
		rom16(h + 82, (uint16_t)fonts[i].h);
		rom32(h + 84, i < 2 ? font_hdr(i + 1) : 0);
		for (int c = 0; c <= 256; c++)
			rom16(off + 2u * (uint32_t)c, (uint16_t)(c * fonts[i].w));
	}
}

/* The glyphs: the desktop's system font where there is one. */
static void fonts_fill(void)
{
	static bool done;
	if (done)
		return;
	done = true;
	static uint8_t f16[256][16], f8[256][8];
#ifdef HAVE_GEM
	screen_font_bitmaps(f16, f8);
#endif
	for (int c = 0; c < 256; c++) {
		for (int y = 0; y < 16; y++)
			M.rom[font_dat(2) - ROM_BASE + (uint32_t)(y * 256 + c)] = f16[c][y];
		for (int y = 0; y < 8; y++)
			M.rom[font_dat(1) - ROM_BASE + (uint32_t)(y * 256 + c)] = f8[c][y];
		/* 6x6: the 8x8 one squeezed, rows 0-7 into 6 and columns too */
		static const int rows[6] = {0, 1, 3, 4, 5, 6}, cols[6] = {0, 1, 2, 4, 5, 6};
		for (int y = 0; y < 6; y++) {
			uint8_t src = f8[c][rows[y]] | (y == 1 ? f8[c][2] : 0);
			for (int x = 0; x < 6; x++) {
				if (!(src & (0x80 >> cols[x]) || (x == 2 && src & 0x10)))
					continue;
				int bit = c * 6 + x;
				M.rom[font_dat(0) - ROM_BASE + (uint32_t)(y * 192 + bit / 8)] |=
					(uint8_t)(0x80 >> (bit & 7));
			}
		}
	}
}

/* ---- the screen as Line-A sees it ---- */

void linea_screen(void)
{
	int planes = M.rez == 0 ? 4 : M.rez == 1 ? 2 : 1;
	int w = M.rez == 0 ? 320 : 640, h = M.rez == 2 ? 400 : 200;
	int bpl = M.rez == 2 ? 80 : 160, cell = M.rez == 2 ? 16 : 8;
	int f = M.rez == 2 ? 2 : 1;
	set_vw(V_CEL_HT, cell);
	set_vw(V_CEL_MX, w / 8 - 1);
	set_vw(V_CEL_MY, h / cell - 1);
	set_vw(V_CEL_WR, cell * bpl);
	set_vw(V_REZ_HZ, w);
	set_vw(V_REZ_VT, h);
	set_vw(BYTES_LIN, bpl);
	set_vw(V_PLANES, planes);
	set_vw(V_LIN_WR, bpl);
	set_vl(V_FNT_AD, font_dat(f));
	set_vw(V_FNT_ND, 255);
	set_vw(V_FNT_ST, 0);
	set_vw(V_FNT_WD, 256);
	set_vl(V_OFF_AD, LA_FONT_OFF + 0x200u * (uint32_t)f);
	set_vl(CUR_FONT, font_hdr(f));
	set_vl(DEF_FONT, font_hdr(f));
	set_vw(XMAXCL, w - 1);
	set_vw(YMAXCL, h - 1);
	mem_w16(0x44C, (uint16_t)M.rez);             /* sshiftmd */
}

void linea_init(void)
{
	fonts_build();
	linea_screen();
	/* The VDI's own tables, as v_opnvwk and vq_extnd would give them for
	 * this screen. Programs read the screen size from DEV_TAB. */
	static const int16_t dev_tab[45] = {
		639, 399, 0, 372, 372, 1, 7, 0, 6, 8, 1, 24, 12, 2, 10,
		1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 3, 0, 3, 3, 3, 0, 3, 0, 3, 2,
		0, 1, 1, 0, 2, 1, 1, 1, 0, 2};
	static const int16_t inq_tab[45] = {
		4, 2, 0x3F, 0, 1, 0, 1000, 1, 1, 4, 2, 1, 0, 0, -1, -1, 2};
	static const int16_t siz_tab[15] = {5, 4, 7, 13, 1, 0, 40, 0, 15, 11, 120, 88};
	for (int i = 0; i < 45; i++) {
		set_vw(DEV_TAB + 2 * i, dev_tab[i]);
		set_vw(INQ_TAB + 2 * i, inq_tab[i]);
	}
	for (int i = 0; i < 15; i++)
		set_vw(SIZ_TAB + 2 * i, siz_tab[i]);
	set_vw(GCURX, 320);           /* the mouse */
	set_vw(GCURY, 200);
	set_vw(M_HID_CT, 1);
	set_vl(FONT_RING, font_hdr(0));
	set_vl(FONT_RING + 4, 0);
	set_vl(FONT_RING + 8, 0);
	set_vl(FONT_RING + 12, 0);
	set_vw(FONT_COUNT, 3);
	set_vw(V_COL_FG, 1);
	set_vw(V_COL_BG, 0);
	/* the parameter arrays, the drawing variables' defaults */
	set_vl(CONTRL, LA_CONTRL);
	set_vl(INTIN, LA_INTIN);
	set_vl(PTSIN, LA_PTSIN);
	set_vl(INTOUT, LA_INTOUT);
	set_vl(PTSOUT, LA_PTSOUT);
	set_vl(SCRTCHP, LA_SCRATCH);
	set_vw(SCRPT2, 0x50);
	set_vw(COLBIT0, 1);
	set_vw(LNMASK, 0xFFFF);
	set_vw(LSTLIN, -1);
	set_vw(TEXTFG, 1);
	set_vw(LITEMASK, 0x5555);
	set_vw(SKEWMASK, 0x5555);
	set_vw(WEIGHT, 1);
	set_vl(SEEDABORT, RTS_ADDR);
	/* $A000 gives the three font headers and the routines */
	for (int i = 0; i < 3; i++)
		mem_w32(LINEA_FONTS + 4u * (uint32_t)i, font_hdr(i));
	for (int i = 0; i < 16; i++) {
		uint32_t r = LA_ROUTINES + 4u * (uint32_t)i;
		rom16(r, (uint16_t)(0xA000 + i));
		rom16(r + 2, 0x4E75);                    /* rts */
		mem_w32(LINEA_FUNCS + 4u * (uint32_t)i, r);
	}
}

/* ---- drawing ---- */

/* A bitmap in memory: interleaved like the screen, or plane by plane. */
struct form {
	uint32_t addr;
	int32_t nxwd, nxln, nxpl;     /* bytes to the next word, line, plane */
	int planes;
};

static struct form screen_form(void)
{
	int planes = vw(V_PLANES);
	if (planes < 1 || planes > 8)
		planes = 1;
	return (struct form){mem_r32(0x44E), planes * 2, vw(V_LIN_WR), 2, planes};
}

static uint32_t word_at(const struct form *f, int p, int x, int y)
{
	return f->addr + (uint32_t)(y * f->nxln + (x >> 4) * f->nxwd + p * f->nxpl);
}

static int get_bit(const struct form *f, int p, int x, int y)
{
	return mem_r16(word_at(f, p, x, y)) >> (15 - (x & 15)) & 1;
}

static void put_bit(const struct form *f, int p, int x, int y, int b)
{
	uint32_t a = word_at(f, p, x, y);
	uint16_t w = mem_r16(a), m = (uint16_t)(0x8000 >> (x & 15));
	uint16_t n = b ? (uint16_t)(w | m) : (uint16_t)(w & ~m);
	if (n != w)
		mem_w16(a, n);
}

static int get_pixel(const struct form *f, int x, int y)
{
	int c = 0;
	for (int p = 0; p < f->planes; p++)
		c |= get_bit(f, p, x, y) << p;
	return c;
}

static void set_pixel(const struct form *f, int x, int y, int c)
{
	for (int p = 0; p < f->planes; p++)
		put_bit(f, p, x, y, c >> p & 1);
}

static int xres(void) { return vw(V_REZ_HZ); }
static int yres(void) { return vw(V_REZ_VT); }

static int colour(void)
{
	int c = 0;
	for (int p = 0; p < 4; p++)
		c |= (vw(COLBIT0 + 2 * p) & 1) << p;
	return c;
}

/* One pixel in a writing mode: replace, transparent, XOR or reverse
 * transparent; `on` is the pattern's (or line style's) bit. */
static void plot(const struct form *f, int x, int y, int c, int on, int mode)
{
	if (x < 0 || y < 0 || x >= xres() || y >= yres())
		return;
	switch (mode & 3) {
	case 0: set_pixel(f, x, y, on ? c : 0); break;
	case 1: if (on) set_pixel(f, x, y, c); break;
	case 2: if (on) set_pixel(f, x, y, get_pixel(f, x, y) ^ ((1 << f->planes) - 1)); break;
	case 3: if (!on) set_pixel(f, x, y, c); break;
	}
}

/* The clip rectangle, or the screen. */
static void clip_rect(int *x0, int *y0, int *x1, int *y1)
{
	*x0 = 0; *y0 = 0; *x1 = xres() - 1; *y1 = yres() - 1;
	if (vw(CLIP)) {
		if (vw(XMINCL) > *x0) *x0 = vw(XMINCL);
		if (vw(YMINCL) > *y0) *y0 = vw(YMINCL);
		if (vw(XMAXCL) < *x1) *x1 = vw(XMAXCL);
		if (vw(YMAXCL) < *y1) *y1 = vw(YMAXCL);
	}
}

/* A horizontal span in the fill pattern (solid if there is none). With
 * MFILL the pattern has a word for each plane and gives the colour. */
static void span(const struct form *f, int xa, int xb, int y, bool clip)
{
	if (xa > xb) { int t = xa; xa = xb; xb = t; }
	int cx0 = 0, cy0 = 0, cx1 = xres() - 1, cy1 = yres() - 1;
	if (clip)
		clip_rect(&cx0, &cy0, &cx1, &cy1);
	if (y < cy0 || y > cy1)
		return;
	if (xa < cx0) xa = cx0;
	if (xb > cx1) xb = cx1;
	uint32_t pat = vl(PATPTR);
	int pm = vw(PATMSK), mode = vw(WMODE), c = colour();
	bool multi = vw(MFILL) && f->planes > 1 && pat;
	uint16_t pw[8] = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
	if (pat) {
		for (int p = 0; p < (multi ? f->planes : 1); p++)
			pw[p] = mem_r16(pat + 2u * (uint32_t)((y & pm) + (multi ? p * (pm + 1) : 0)));
	}
	for (int x = xa; x <= xb; x++) {
		int bit = 15 - (x & 15);
		if (multi && (mode & 3) == 0) {
			int pc = 0;
			for (int p = 0; p < f->planes; p++)
				pc |= (pw[p] >> bit & 1) << p;
			set_pixel(f, x, y, pc);
			continue;
		}
		int on = pw[0] >> bit & 1;
		if (multi)
			for (int p = 1; p < f->planes; p++)
				on |= pw[p] >> bit & 1;
		plot(f, x, y, c, on, mode);
	}
}

/* $A003: a line from X1,Y1 to X2,Y2 in the line style LNMASK. */
static void line(void)
{
	struct form f = screen_form();
	int x0 = vw(X1), y0 = vw(Y1), x1 = vw(X2), y1 = vw(Y2);
	int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
	int err = dx + dy, c = colour(), mode = vw(WMODE);
	uint16_t mask = (uint16_t)vw(LNMASK);
	/* in XOR mode a polyline's joins would cancel out: LSTLIN 0 leaves
	 * each line's last pixel for the next one */
	bool last = !(vw(LSTLIN) == 0 && (mode & 3) == 2);
	for (;;) {
		bool end = x0 == x1 && y0 == y1;
		if (!end || last)
			plot(&f, x0, y0, c, mask >> 15, mode);
		mask = (uint16_t)(mask << 1 | mask >> 15);
		if (end)
			break;
		int e2 = 2 * err;
		if (e2 >= dy) { err += dy; x0 += sx; }
		if (e2 <= dx) { err += dx; y0 += sy; }
	}
	set_vw(LNMASK, mask);
}

/* $A006: one line (Y1) of the polygon in PTSIN, CONTRL[1] points. */
static void polygon_line(void)
{
	struct form f = screen_form();
	uint32_t pts = vl(PTSIN), ctl = vl(CONTRL);
	int n = (int16_t)mem_r16(ctl + 2), y = vw(Y1);
	if (n < 2 || n > 1024)
		return;
	int xs[1024], nx = 0;
	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;
		int xa = (int16_t)mem_r16(pts + 4u * (uint32_t)i), ya = (int16_t)mem_r16(pts + 4u * (uint32_t)i + 2);
		int xb = (int16_t)mem_r16(pts + 4u * (uint32_t)j), yb = (int16_t)mem_r16(pts + 4u * (uint32_t)j + 2);
		if (ya == yb)
			continue;
		if (ya > yb) { int t = ya; ya = yb; yb = t; t = xa; xa = xb; xb = t; }
		if (y < ya || y >= yb)
			continue;
		xs[nx++] = xa + (int)((long)(y - ya) * (xb - xa) / (yb - ya));
	}
	for (int i = 1; i < nx; i++)
		for (int k = i; k > 0 && xs[k - 1] > xs[k]; k--) {
			int t = xs[k]; xs[k] = xs[k - 1]; xs[k - 1] = t;
		}
	for (int i = 0; i + 1 < nx; i += 2)
		span(&f, xs[i], xs[i + 1], y, vw(CLIP) != 0);
}

/* The 16 logic operations of a blit: D' = op(S, D). */
static int logic(int op, int s, int d)
{
	return op >> (3 - (s << 1 | d)) & 1;
}

/* A rectangle of bits from one form to another, plane by plane; the
 * caller gives each plane's operation and source plane. */
struct blit {
	struct form s, d;
	int sx, sy, dx, dy, w, h;
	int planes;
	int op[8];
	int splane[8];               /* -1: a source of all 1s */
	uint32_t pat;                /* pattern ANDed with the source, or 0 */
	int32_t p_nxln, p_nxpl;
	int p_mask;
};

static void blit(const struct blit *b)
{
	if (b->w <= 0 || b->h <= 0 || b->w > 4096 || b->h > 4096)
		return;
	/* copy backwards where an overlapping copy would read what it wrote */
	bool up = b->s.addr == b->d.addr && b->dy > b->sy;
	bool left = b->s.addr == b->d.addr && b->dy == b->sy && b->dx > b->sx;
	for (int p = 0; p < b->planes; p++) {
		for (int j = 0; j < b->h; j++) {
			int y = up ? b->h - 1 - j : j;
			uint16_t pw = 0xFFFF;
			if (b->pat)
				pw = mem_r16(b->pat + (uint32_t)(((b->dy + y) & b->p_mask) * b->p_nxln +
					p * b->p_nxpl));
			for (int i = 0; i < b->w; i++) {
				int x = left ? b->w - 1 - i : i;
				int s = b->splane[p] < 0 ? 1 :
					get_bit(&b->s, b->splane[p], b->sx + x, b->sy + y);
				if (b->pat)
					s &= pw >> (15 - ((b->dx + x) & 15)) & 1;
				int d = get_bit(&b->d, p, b->dx + x, b->dy + y);
				int n = logic(b->op[p], s, d);
				if (n != d)
					put_bit(&b->d, p, b->dx + x, b->dy + y, n);
			}
		}
	}
}

/* $A007: the BITBLT parameter block at A6. */
static void bitblt(void)
{
	uint32_t a = m68k_get_reg(NULL, M68K_REG_A6);
	struct blit b = {0};
	b.w = (int16_t)mem_r16(a + 0);
	b.h = (int16_t)mem_r16(a + 2);
	b.planes = (int16_t)mem_r16(a + 4);
	int fg = mem_r16(a + 6), bg = mem_r16(a + 8);
	b.sx = (int16_t)mem_r16(a + 14);
	b.sy = (int16_t)mem_r16(a + 16);
	b.s = (struct form){mem_r32(a + 18), (int16_t)mem_r16(a + 22), (int16_t)mem_r16(a + 24),
		(int16_t)mem_r16(a + 26), 8};
	b.dx = (int16_t)mem_r16(a + 28);
	b.dy = (int16_t)mem_r16(a + 30);
	b.d = (struct form){mem_r32(a + 32), (int16_t)mem_r16(a + 36), (int16_t)mem_r16(a + 38),
		(int16_t)mem_r16(a + 40), 8};
	b.pat = mem_r32(a + 42);
	b.p_nxln = (int16_t)mem_r16(a + 46);
	b.p_nxpl = (int16_t)mem_r16(a + 48);
	b.p_mask = (int16_t)mem_r16(a + 50);
	if (b.planes < 1 || b.planes > 8)
		return;
	for (int p = 0; p < b.planes; p++) {
		/* fg and bg bits pick one of four operations for each plane */
		b.op[p] = mem_r8(a + 10 + (uint32_t)((fg >> p & 1) << 1 | (bg >> p & 1))) & 15;
		b.splane[p] = b.s.nxpl ? p : 0;   /* no plane step: one source plane */
	}
	blit(&b);
}

/* A form as an MFDB describes it; address 0 is the screen. */
static struct form mfdb_form(uint32_t m)
{
	if (!m || !mem_r32(m))
		return screen_form();
	int wd = mem_r16(m + 8), h = mem_r16(m + 6), std = mem_r16(m + 10), np = mem_r16(m + 12);
	if (np < 1 || np > 8)
		np = 1;
	if (std)                     /* standard format: whole planes in turn */
		return (struct form){mem_r32(m), 2, wd * 2, wd * 2 * h, np};
	return (struct form){mem_r32(m), np * 2, wd * 2 * np, 2, np};
}

/* $A00E: copy a raster form, as vro_cpyfm (or vrt_cpyfm when COPYTRAN). */
static void copy_raster(void)
{
	uint32_t ctl = vl(CONTRL), in = vl(INTIN), pts = vl(PTSIN);
	struct blit b = {0};
	b.s = mfdb_form(mem_r32(ctl + 14));
	b.d = mfdb_form(mem_r32(ctl + 18));
	int sx0 = (int16_t)mem_r16(pts), sy0 = (int16_t)mem_r16(pts + 2);
	int sx1 = (int16_t)mem_r16(pts + 4), sy1 = (int16_t)mem_r16(pts + 6);
	b.sx = sx0 < sx1 ? sx0 : sx1;
	b.sy = sy0 < sy1 ? sy0 : sy1;
	b.w = abs(sx1 - sx0) + 1;
	b.h = abs(sy1 - sy0) + 1;
	b.dx = (int16_t)mem_r16(pts + 8);
	b.dy = (int16_t)mem_r16(pts + 10);
	b.planes = b.d.planes;
	int mode = (int16_t)mem_r16(in);
	if (!vw(COPYTRAN)) {
		for (int p = 0; p < b.planes; p++) {
			b.op[p] = mode & 15;
			b.splane[p] = p < b.s.planes ? p : 0;
		}
	} else {
		/* a mono source in two colours, in a writing mode 1-4 */
		int fg = mem_r16(in + 2), bg = mem_r16(in + 4);
		for (int p = 0; p < b.planes; p++) {
			int f = fg >> p & 1, g = bg >> p & 1;
			b.splane[p] = 0;
			switch (mode) {
			case 1: b.op[p] = f ? (g ? 15 : 3) : (g ? 12 : 0); break; /* replace */
			case 2: b.op[p] = f ? 7 : 4; break;                       /* transparent */
			case 3: b.op[p] = 6; break;                               /* XOR */
			default: b.op[p] = f ? 13 : 1; break;                     /* reverse */
			}
		}
	}
	blit(&b);
}

/* $A008: text, DELX by DELY bits of the font form at FBASE. */
static void text_blit(void)
{
	struct form f = screen_form();
	struct form src = {vl(FBASE), 2, vw(FWIDTH), 0, 1};
	int sx = vw(SOURCEX), sy = vw(SOURCEY), dx = vw(DESTX), dy = vw(DESTY);
	int w = vw(DELX), h = vw(DELY), style = vw(STYLE), mode = vw(WMODE);
	int fg = vw(TEXTFG), bg = vw(TEXTBG), weight = style & 1 ? vw(WEIGHT) : 0;
	uint16_t lite = (uint16_t)vw(LITEMASK);
	int cx0, cy0, cx1, cy1;
	clip_rect(&cx0, &cy0, &cx1, &cy1);
	if (w <= 0 || h <= 0 || w > 1024 || h > 256)
		return;
	if (weight < 0 || weight > 8)
		weight = 0;
	for (int y = 0; y < h; y++) {
		int py = dy + y;
		for (int x = 0; x < w + weight; x++) {
			int px = dx + x;
			if (px < cx0 || px > cx1 || py < cy0 || py > cy1)
				continue;
			int on = 0;
			for (int k = 0; k <= weight; k++)   /* thickened: smeared right */
				if (x - k >= 0 && x - k < w)
					on |= get_bit(&src, 0, sx + x - k, sy + y);
			if (style & 2)                      /* lightened */
				on &= lite >> (15 - (px & 15)) & 1;
			switch (mode & 3) {
			case 0: set_pixel(&f, px, py, on ? fg : bg); break;
			case 1: if (on) set_pixel(&f, px, py, fg); break;
			case 2: if (on) set_pixel(&f, px, py, get_pixel(&f, px, py) ^ ((1 << f.planes) - 1)); break;
			case 3: if (!on) set_pixel(&f, px, py, fg); break;
			}
		}
		if (style & 2)
			lite = (uint16_t)(lite << 1 | lite >> 15);
	}
}

/* $A00D: draw a 16x16 sprite at D0,D1 from the definition at A0, saving
 * what was under it at A2; $A00C puts that back. The save buffer: lines,
 * the screen address of the first word, a flag, then two words a plane a
 * line. */
static void sprite_draw(void)
{
	struct form f = screen_form();
	int x = (int16_t)m68k_get_reg(NULL, M68K_REG_D0);
	int y = (int16_t)m68k_get_reg(NULL, M68K_REG_D1);
	uint32_t def = m68k_get_reg(NULL, M68K_REG_A0), save = m68k_get_reg(NULL, M68K_REG_A2);
	x -= (int16_t)mem_r16(def);
	y -= (int16_t)mem_r16(def + 2);
	int format = (int16_t)mem_r16(def + 4);
	int bg = mem_r16(def + 6), fg = mem_r16(def + 8);
	int words = f.nxln / f.nxwd;              /* 16-pixel groups a line */
	int wx = x >> 4;
	if (wx < 0) wx = 0;
	if (wx > words - 2) wx = words - 2;
	int top = y < 0 ? 0 : y, bottom = y + 16 > yres() ? yres() : y + 16;
	int lines = bottom > top ? bottom - top : 0;
	mem_w16(save, (uint16_t)lines);
	mem_w32(save + 2, word_at(&f, 0, wx * 16, top));
	mem_w16(save + 6, 1);
	uint32_t o = save + 10;
	for (int l = 0; l < lines; l++)
		for (int p = 0; p < f.planes; p++, o += 4)
			mem_w32(o, (uint32_t)mem_r16(word_at(&f, p, wx * 16, top + l)) << 16 |
				mem_r16(word_at(&f, p, wx * 16 + 16, top + l)));
	for (int l = top; l < bottom; l++) {
		uint16_t mask = mem_r16(def + 10 + 4u * (uint32_t)(l - y));
		uint16_t data = mem_r16(def + 12 + 4u * (uint32_t)(l - y));
		for (int i = 0; i < 16; i++) {
			int px = x + i;
			if (px < 0 || px >= xres())
				continue;
			int m = mask >> (15 - i) & 1, d = data >> (15 - i) & 1;
			if (format == -1) {                   /* XOR sprite */
				if (m)
					set_pixel(&f, px, l, bg);
				if (d)
					set_pixel(&f, px, l, get_pixel(&f, px, l) ^ fg);
			} else if (d) {
				set_pixel(&f, px, l, fg);
			} else if (m) {
				set_pixel(&f, px, l, bg);
			}
		}
	}
}

static void sprite_undraw(void)
{
	struct form f = screen_form();
	uint32_t save = m68k_get_reg(NULL, M68K_REG_A2);
	int lines = (int16_t)mem_r16(save);
	uint32_t a = mem_r32(save + 2), o = save + 10;
	if (lines < 0 || lines > 16)
		return;
	for (int l = 0; l < lines; l++)
		for (int p = 0; p < f.planes; p++, o += 4) {
			uint32_t w = mem_r32(o), at = a + (uint32_t)(l * f.nxln + p * f.nxpl);
			mem_w16(at, (uint16_t)(w >> 16));
			mem_w16(at + (uint32_t)f.nxwd, (uint16_t)w);
		}
}

/* $A00F: seed fill from PTSIN[0],[1]: the area bounded by colour
 * INTIN[0], or (when that is negative) the area of the seed's colour. */
static void seed_fill(void)
{
	struct form f = screen_form();
	uint32_t pts = vl(PTSIN), in = vl(INTIN);
	int sx = (int16_t)mem_r16(pts), sy = (int16_t)mem_r16(pts + 2);
	int border = (int16_t)mem_r16(in);
	int x0, y0, x1, y1;
	clip_rect(&x0, &y0, &x1, &y1);
	if (sx < x0 || sx > x1 || sy < y0 || sy > y1)
		return;
	int w = x1 - x0 + 1, h = y1 - y0 + 1;
	bool same = border < 0;
	int target = same ? get_pixel(&f, sx, sy) : border & ((1 << f.planes) - 1);
	uint8_t *in_area = calloc((size_t)w * (size_t)h, 1);
	int *stack = malloc(sizeof(int) * 2 * (size_t)(w * h + 1));
	if (!in_area || !stack) {
		free(in_area);
		free(stack);
		return;
	}
#define INSIDE(x, y) (same ? get_pixel(&f, x, y) == target : get_pixel(&f, x, y) != target)
	if (!INSIDE(sx, sy)) {
		free(in_area);
		free(stack);
		return;
	}
	int n = 0;
	stack[n++] = sx;
	stack[n++] = sy;
	while (n) {
		int y = stack[--n], x = stack[--n];
		if (in_area[(y - y0) * w + (x - x0)])
			continue;
		int l = x, r = x;
		while (l > x0 && !in_area[(y - y0) * w + (l - 1 - x0)] && INSIDE(l - 1, y))
			l--;
		while (r < x1 && !in_area[(y - y0) * w + (r + 1 - x0)] && INSIDE(r + 1, y))
			r++;
		for (int i = l; i <= r; i++)
			in_area[(y - y0) * w + (i - x0)] = 1;
		for (int dy = -1; dy <= 1; dy += 2) {
			int ny = y + dy;
			if (ny < y0 || ny > y1)
				continue;
			for (int i = l; i <= r; i++)
				if (!in_area[(ny - y0) * w + (i - x0)] && INSIDE(i, ny) && n < 2 * w * h) {
					stack[n++] = i;
					stack[n++] = ny;
				}
		}
	}
#undef INSIDE
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++) {
			if (!in_area[(y - y0) * w + (x - x0)])
				continue;
			int e = x;
			while (e < x1 && in_area[(y - y0) * w + (e + 1 - x0)])
				e++;
			span(&f, x, e, y, false);
			x = e;
		}
	free(in_area);
	free(stack);
}

void linea_call(uint16_t op)
{
	if (M.trace)
		tos_log("Line-A $%04X", op);
	struct form f;
	switch (op & 0x0F) {
	case 0x0: /* Initialise: hand out the tables */
		fonts_fill();
		m68k_set_reg(M68K_REG_D0, LINEA_VARS);
		m68k_set_reg(M68K_REG_A0, LINEA_VARS);
		m68k_set_reg(M68K_REG_A1, LINEA_FONTS);
		m68k_set_reg(M68K_REG_A2, LINEA_FUNCS);
		break;
	case 0x1: { /* put pixel: INTIN[0] at PTSIN[0],[1] */
		uint32_t in = vl(INTIN), pts = vl(PTSIN);
		int x = (int16_t)mem_r16(pts), y = (int16_t)mem_r16(pts + 2);
		f = screen_form();
		if (x >= 0 && y >= 0 && x < xres() && y < yres())
			set_pixel(&f, x, y, mem_r16(in));
		break;
	}
	case 0x2: { /* get pixel */
		uint32_t pts = vl(PTSIN);
		int x = (int16_t)mem_r16(pts), y = (int16_t)mem_r16(pts + 2);
		f = screen_form();
		m68k_set_reg(M68K_REG_D0, x >= 0 && y >= 0 && x < xres() && y < yres() ?
			(uint32_t)get_pixel(&f, x, y) : 0);
		break;
	}
	case 0x3:
		line();
		break;
	case 0x4: /* horizontal line X1-X2 at Y1, in the fill pattern */
		f = screen_form();
		span(&f, vw(X1), vw(X2), vw(Y1), false);
		break;
	case 0x5: { /* filled rectangle */
		f = screen_form();
		int ya = vw(Y1), yb = vw(Y2);
		if (ya > yb) { int t = ya; ya = yb; yb = t; }
		for (int y = ya; y <= yb; y++)
			span(&f, vw(X1), vw(X2), y, vw(CLIP) != 0);
		break;
	}
	case 0x6:
		polygon_line();
		break;
	case 0x7:
		bitblt();
		break;
	case 0x8:
		fonts_fill();
		text_blit();
		break;
	case 0x9: case 0xA: /* show / hide mouse */
#ifdef HAVE_GEM
		gem_mouse_hide((op & 0x0F) == 0xA, false);
#endif
		break;
	case 0xB: /* transform mouse: the desktop keeps its own pointer */
		break;
	case 0xC:
		sprite_undraw();
		break;
	case 0xD:
		sprite_draw();
		break;
	case 0xE:
		copy_raster();
		break;
	case 0xF:
		seed_fill();
		break;
	}
}
