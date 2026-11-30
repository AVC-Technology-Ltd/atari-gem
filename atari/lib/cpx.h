/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * The XControl interface between the Control Panel and its CPX modules,
 * as Atari defined it: the CPX header, the XCPB the panel hands to a
 * module, and the CPXINFO a module hands back. All the functions use the
 * C calling convention of Atari's compilers, where int is 16 bits: the
 * prototypes here say WORD, but gcc would pass 32 bits, so calls go
 * through lib/cpxlib.h.
 */
#ifndef ATARI_CPX_H
#define ATARI_CPX_H

#include "gem.h"

#define CPX_MAGIC 100

typedef struct {
	UWORD magic;                 /* CPX_MAGIC */
	UWORD flags;                 /* CPX_RESIDENT, CPX_BOOTINIT, CPX_SETONLY */
	LONG cpx_id;
	UWORD cpx_version;
	char i_text[14];             /* text under the icon */
	UWORD sm_icon[48];           /* 32 x 24 icon */
	UWORD i_color;
	char title_text[18];
	UWORD t_color;
	char buffer[64];             /* kept while the panel runs */
	char reserved[306];
} CPXHEAD;                       /* 512 bytes */

#define CPX_SETONLY  0x0001
#define CPX_BOOTINIT 0x0002
#define CPX_RESIDENT 0x0004

struct foobar { WORD dummy; WORD *image; };

typedef struct {
	WORD handle;
	WORD booting;
	WORD reserved;
	WORD SkipRshFix;
	void *reserve1;
	void *reserve2;
	void (*rsh_fix)(WORD num_objs, WORD num_frstr, WORD num_frimg,
		WORD num_tree, OBJECT *rs_object, TEDINFO *rs_tedinfo,
		char *rs_strings[], ICONBLK *rs_iconblk, BITBLK *rs_bitblk,
		LONG *rs_frstr, LONG *rs_frimg, LONG *rs_trindex,
		struct foobar *rs_imdope);
	void (*rsh_obfix)(OBJECT *tree, WORD curob);
	WORD (*Popup)(char *items[], WORD num_items, WORD default_item,
		WORD font_size, GRECT *button, GRECT *world);
	void (*Sl_size)(OBJECT *tree, WORD base, WORD slider, WORD num_items,
		WORD visible, WORD direction, WORD min_size);
	void (*Sl_x)(OBJECT *tree, WORD base, WORD slider, WORD value,
		WORD num_min, WORD num_max, void (*foo)(void));
	void (*Sl_y)(OBJECT *tree, WORD base, WORD slider, WORD value,
		WORD num_min, WORD num_max, void (*foo)(void));
	void (*Sl_arrow)(OBJECT *tree, WORD base, WORD slider, WORD obj,
		WORD inc, WORD min, WORD max, WORD *numvar, WORD direction,
		void (*foo)(void));
	void (*Sl_dragx)(OBJECT *tree, WORD base, WORD slider, WORD min,
		WORD max, WORD *numvar, void (*foo)(void));
	void (*Sl_dragy)(OBJECT *tree, WORD base, WORD slider, WORD min,
		WORD max, WORD *numvar, void (*foo)(void));
	WORD (*Xform_do)(OBJECT *tree, WORD start_field, WORD puntmsg[]);
	GRECT *(*GetFirstRect)(GRECT *prect);
	GRECT *(*GetNextRect)(void);
	void (*Set_Evnt_Mask)(WORD mask, MOBLK *m1, MOBLK *m2, LONG time);
	WORD (*XGen_Alert)(WORD id);
	WORD (*CPX_Save)(void *ptr, LONG num);
	void *(*Get_Buffer)(void);
	WORD (*getcookie)(LONG cookie, LONG *p_value);
	WORD Country_Code;
	void (*MFsave)(WORD saveit, MFORM *mf);
} XCPB;

typedef struct {
	WORD (*cpx_call)(GRECT *work);
	void (*cpx_draw)(GRECT *clip);
	void (*cpx_wmove)(GRECT *work);
	void (*cpx_timer)(WORD *event);
	void (*cpx_key)(WORD kstate, WORD key, WORD *event);
	void (*cpx_button)(MRETS *mrets, WORD nclicks, WORD *event);
	void (*cpx_m1)(MRETS *mrets, WORD *event);
	void (*cpx_m2)(MRETS *mrets, WORD *event);
	WORD (*cpx_hook)(WORD event, WORD *msg, MRETS *mrets, WORD *key,
		WORD *nclicks);
	void (*cpx_close)(WORD flag);
} CPXINFO;

#define VERTICAL   0
#define HORIZONTAL 1
#define CT_KEY     53
#define SAVE_DEFAULTS  0
#define MEM_ERR        1
#define FILE_ERR       2
#define FILE_NOT_FOUND 3
#define MFSAVE    1
#define MFRESTORE 0

/* The work area every CPX is drawn in. */
#define CPX_W 256
#define CPX_H 176

#endif
