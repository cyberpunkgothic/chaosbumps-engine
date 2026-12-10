/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Drawing a scene: the curved panorama background and its sprites (doc/formats.md, "Drawing a scene";
 * reference: gsf.view). */
#ifndef CB_VIEW_H
#define CB_VIEW_H

#include "cb_gsf.h"

#define CB_SCREEN_W 640
#define CB_SCREEN_H 480

/* The curve table (scene +0x88): 26 values. */
void cb_curve_table(const cb_obj *scene, u8 tab[26]);

/* Draw the scene at `scroll` into out (640 x scene->h palette indices).  hidden(name) may hide more objects
 * (NULL = none).  Objects with flag 2 are not drawn. */
void cb_view(const cb_obj *scene, int scroll, u8 *out, int (*hidden)(void *ctx, u32 name), void *ctx);

#endif
