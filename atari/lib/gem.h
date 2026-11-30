/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * AES and VDI bindings for the Atari programs built here (the Control
 * Panel and its CPX modules).
 */
#ifndef ATARI_GEM_H
#define ATARI_GEM_H

typedef short WORD;
typedef unsigned short UWORD;
typedef long LONG;

typedef struct { WORD g_x, g_y, g_w, g_h; } GRECT;

typedef struct {
	WORD ob_next, ob_head, ob_tail;
	UWORD ob_type, ob_flags, ob_state;
	LONG ob_spec;
	WORD ob_x, ob_y, ob_width, ob_height;
} OBJECT;

typedef struct {
	char *te_ptext, *te_ptmplt, *te_pvalid;
	WORD te_font, te_junk1, te_just, te_color, te_junk2, te_thickness;
	WORD te_txtlen, te_tmplen;
} TEDINFO;

typedef struct {
	WORD *ib_pmask, *ib_pdata;
	char *ib_ptext;
	WORD ib_char, ib_xchar, ib_ychar;
	WORD ib_xicon, ib_yicon, ib_wicon, ib_hicon;
	WORD ib_xtext, ib_ytext, ib_wtext, ib_htext;
} ICONBLK;

typedef struct {
	WORD *bi_pdata;
	WORD bi_wb, bi_hl, bi_x, bi_y, bi_color;
} BITBLK;

typedef struct { WORD m_out, m_x, m_y, m_w, m_h; } MOBLK;
typedef struct { WORD x, y, buttons, kstate; } MRETS;
typedef struct {
	WORD mf_xhot, mf_yhot, mf_nplanes, mf_fg, mf_bg;
	WORD mf_mask[16], mf_data[16];
} MFORM;

/* Object types, flags and states */
enum {
	G_BOX = 20, G_TEXT, G_BOXTEXT, G_IMAGE, G_USERDEF, G_IBOX, G_BUTTON,
	G_BOXCHAR, G_STRING, G_FTEXT, G_FBOXTEXT, G_ICON, G_TITLE, G_CICON,
};
#define NONE       0x0000
#define SELECTABLE 0x0001
#define DEFAULT    0x0002
#define EXIT       0x0004
#define EDITABLE   0x0008
#define RBUTTON    0x0010
#define LASTOB     0x0020
#define TOUCHEXIT  0x0040
#define HIDETREE   0x0080
#define INDIRECT   0x0100
#define NORMAL     0x0000
#define SELECTED   0x0001
#define CROSSED    0x0002
#define CHECKED    0x0004
#define DISABLED   0x0008
#define OUTLINED   0x0010
#define SHADOWED   0x0020
#define ROOT       0
#define NIL        (-1)
#define MAX_DEPTH  8

/* Events and messages */
#define MU_KEYBD   0x01
#define MU_BUTTON  0x02
#define MU_M1      0x04
#define MU_M2      0x08
#define MU_MESAG   0x10
#define MU_TIMER   0x20
#define WM_REDRAW  20
#define WM_TOPPED  21
#define WM_CLOSED  22
#define WM_FULLED  23
#define WM_ARROWED 24
#define WM_HSLID   25
#define WM_VSLID   26
#define WM_SIZED   27
#define WM_MOVED   28
#define AC_OPEN    40
#define AC_CLOSE   41

/* Windows */
#define NAME    0x0001
#define CLOSER  0x0002
#define FULLER  0x0004
#define MOVER   0x0008
#define WF_NAME      2
#define WF_INFO      3
#define WF_WORKXYWH  4
#define WF_CURRXYWH  5
#define WF_TOP       10
#define WF_FIRSTXYWH 11
#define WF_NEXTXYWH  12
#define WC_BORDER 0
#define WC_WORK   1
#define BEG_UPDATE 1
#define END_UPDATE 0
#define FMD_START  0
#define FMD_FINISH 3
#define ED_INIT 1
#define ED_CHAR 2
#define ED_END  3
#define ARROW 0
#define BUSY_BEE 2

extern WORD gl_apid;

WORD appl_init(void);
WORD appl_exit(void);
WORD appl_write(WORD id, WORD len, void *buf);
WORD evnt_multi(WORD flags, WORD clicks, WORD mask, WORD state,
	const MOBLK *m1, const MOBLK *m2, WORD *msg, LONG ms,
	WORD *mx, WORD *my, WORD *mb, WORD *ks, WORD *key, WORD *nclicks);
WORD evnt_timer(LONG ms);
WORD objc_draw(OBJECT *t, WORD start, WORD depth, WORD x, WORD y, WORD w, WORD h);
WORD objc_find(OBJECT *t, WORD start, WORD depth, WORD x, WORD y);
WORD objc_offset(OBJECT *t, WORD obj, WORD *x, WORD *y);
WORD objc_edit(OBJECT *t, WORD obj, WORD ch, WORD *idx, WORD kind);
WORD objc_change(OBJECT *t, WORD obj, GRECT *clip, WORD state, WORD redraw);
WORD form_button(OBJECT *t, WORD obj, WORD clicks, WORD *next);
WORD form_alert(WORD def, const char *s);
WORD form_dial(WORD op, WORD x, WORD y, WORD w, WORD h);
WORD graf_handle(WORD *cw, WORD *ch, WORD *bw, WORD *bh);
WORD graf_mouse(WORD form, const MFORM *mf);
WORD graf_mkstate(WORD *mx, WORD *my, WORD *mb, WORD *ks);
WORD wind_create(WORD kind, WORD x, WORD y, WORD w, WORD h);
WORD wind_open(WORD h, WORD x, WORD y, WORD w, WORD hh);
WORD wind_close(WORD h);
WORD wind_delete(WORD h);
WORD wind_get(WORD h, WORD field, WORD *a, WORD *b, WORD *c, WORD *d);
WORD wind_set(WORD h, WORD field, WORD a, WORD b, WORD c, WORD d);
WORD wind_set_str(WORD h, WORD field, const char *s);
WORD wind_calc(WORD type, WORD kind, WORD x, WORD y, WORD w, WORD h,
	WORD *ox, WORD *oy, WORD *ow, WORD *oh);
WORD wind_update(WORD mode);
WORD rsrc_obfix(OBJECT *t, WORD obj);

/* VDI */
WORD v_opnvwk(WORD *work_in, WORD *handle, WORD *work_out);
void v_clsvwk(WORD h);
void vs_clip(WORD h, WORD on, const WORD *xy);
void vsf_color(WORD h, WORD c);
void vsf_interior(WORD h, WORD s);
void vsf_style(WORD h, WORD s);
void vsf_perimeter(WORD h, WORD on);
void vsl_color(WORD h, WORD c);
void vsl_width(WORD h, WORD w);
void vst_color(WORD h, WORD c);
void vst_height(WORD h, WORD height, WORD *cw, WORD *ch, WORD *bw, WORD *bh);
void vst_alignment(WORD h, WORD hor, WORD ver, WORD *ho, WORD *vo);
void vst_font(WORD h, WORD font);
WORD vst_load_fonts(WORD h);
void vswr_mode(WORD h, WORD mode);
void v_bar(WORD h, const WORD *xy);
void v_pline(WORD h, WORD n, const WORD *xy);
void v_circle(WORD h, WORD x, WORD y, WORD r);
void v_gtext(WORD h, WORD x, WORD y, const char *s);

/* Little C library: the programs here have no other. */
typedef unsigned long size_t;
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
char *strcpy(char *d, const char *s);
char *strcat(char *d, const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
/* Decimal text for n, into buf (at least 12 bytes); returns buf. */
char *ltoa10(LONG n, char *buf);

#endif
