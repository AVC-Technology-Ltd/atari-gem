/*
 * Copyright (c) 2026 AVC Technology Ltd
 * SPDX-License-Identifier: MIT
 *
 * Crossing the XControl calling convention from gcc. Atari's compilers
 * push a WORD as 2 bytes where gcc pushes 4, so:
 *
 *  - calls out (panel to module, or module to the panel's XCPB) lay the
 *    arguments out as words in a struct args and go through cpx_invoke;
 *  - functions called in are given a frame thunk: FRAME_THUNK(name, impl)
 *    makes `name`, which hands `impl` a pointer to the caller's arguments
 *    as words, and returns impl's result in both D0 and A0.
 */
#ifndef ATARI_CPXLIB_H
#define ATARI_CPXLIB_H

#include "gem.h"
#include "cpx.h"

LONG cpx_invoke(void *fn, const void *args, LONG nbytes);
extern LONG cpx_ret_a0;

struct args { WORD w[28]; WORD n; };

static inline void push_w(struct args *a, WORD v) { a->w[a->n++] = v; }
static inline void push_l(struct args *a, LONG v)
{
	a->w[a->n++] = (WORD)(v >> 16);
	a->w[a->n++] = (WORD)v;
}
#define push_p(a, p) push_l(a, (LONG)(p))

static inline LONG call_args(void *fn, struct args *a)
{
	if (!fn)
		return 0;
	return cpx_invoke(fn, a->w, (LONG)a->n * 2);
}

/* Reading a caller's frame: word i, the long at word i, a pointer. */
#define FW(f, i) ((WORD)(f)[i])
#define FL(f, i) (*(const LONG *)&(f)[i])
#define FP(f, i) ((void *)FL(f, i))

#define FRAME_THUNK(name, impl) \
	LONG impl(const UWORD *f); \
	__asm__(".text\n\t.even\n\t.globl " #name "\n" #name ":\n" \
		"\tlea 4(%sp),%a0\n\tmove.l %a0,-(%sp)\n\tjsr " #impl "\n" \
		"\taddq.l #4,%sp\n\tmove.l %d0,%a0\n\trts\n"); \
	void name(void)

/* ---- the XCPB as a module calls it ---- */

#ifdef CPX_MODULE
static inline WORD X_Xform_do(XCPB *x, OBJECT *tree, WORD start, WORD *msg)
{
	struct args a = {.n = 0};
	push_p(&a, tree); push_w(&a, start); push_p(&a, msg);
	return (WORD)call_args((void *)x->Xform_do, &a);
}

static inline WORD X_Popup(XCPB *x, char *items[], WORD n, WORD def,
	WORD font, GRECT *button, GRECT *world)
{
	struct args a = {.n = 0};
	push_p(&a, items); push_w(&a, n); push_w(&a, def); push_w(&a, font);
	push_p(&a, button); push_p(&a, world);
	return (WORD)call_args((void *)x->Popup, &a);
}

static inline void X_rsh_fix(XCPB *x, WORD num_objs, WORD num_frstr,
	WORD num_frimg, WORD num_tree, OBJECT *rs_object, TEDINFO *rs_tedinfo,
	char *rs_strings[], ICONBLK *rs_iconblk, BITBLK *rs_bitblk,
	LONG *rs_frstr, LONG *rs_frimg, LONG *rs_trindex,
	struct foobar *rs_imdope)
{
	struct args a = {.n = 0};
	push_w(&a, num_objs); push_w(&a, num_frstr); push_w(&a, num_frimg);
	push_w(&a, num_tree); push_p(&a, rs_object); push_p(&a, rs_tedinfo);
	push_p(&a, rs_strings); push_p(&a, rs_iconblk); push_p(&a, rs_bitblk);
	push_p(&a, rs_frstr); push_p(&a, rs_frimg); push_p(&a, rs_trindex);
	push_p(&a, rs_imdope);
	call_args((void *)x->rsh_fix, &a);
}

static inline GRECT *X_GetFirstRect(XCPB *x, GRECT *r)
{
	struct args a = {.n = 0};
	push_p(&a, r);
	return (GRECT *)call_args((void *)x->GetFirstRect, &a);
}

static inline GRECT *X_GetNextRect(XCPB *x)
{
	struct args a = {.n = 0};
	return (GRECT *)call_args((void *)x->GetNextRect, &a);
}

static inline void X_Set_Evnt_Mask(XCPB *x, WORD mask, MOBLK *m1, MOBLK *m2,
	LONG time)
{
	struct args a = {.n = 0};
	push_w(&a, mask); push_p(&a, m1); push_p(&a, m2); push_l(&a, time);
	call_args((void *)x->Set_Evnt_Mask, &a);
}

static inline WORD X_XGen_Alert(XCPB *x, WORD id)
{
	struct args a = {.n = 0};
	push_w(&a, id);
	return (WORD)call_args((void *)x->XGen_Alert, &a);
}
#endif

#endif
