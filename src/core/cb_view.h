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

/* The same into the whole 640 x 480 screen (0x00RRGGBB through pal), for a running scene: objs in draw order
 * (the interpreter's list), overlay(ctx, o) called in turn for each type 4 object.  The background goes in
 * the picture's rows; the rest of the screen is left as it is (a video scene's video drawn first shows). */
void cb_view_rgb(const cb_obj *scene, cb_obj *const *objs, u32 nobjs, int scroll, u32 *screen, const u32 pal[256],
                 void (*overlay)(void *ctx, const cb_obj *o), void *ctx);
/* As cb_view_rgb, everything dy rows down but still clipped to the picture's own rows (the purse slide,
 * 0x404F80); bg = 0 draws the objects only. */
void cb_view_rgb_at(const cb_obj *scene, cb_obj *const *objs, u32 nobjs, int scroll, int dy, int bg, u32 *screen,
                    const u32 pal[256], void (*overlay)(void *ctx, const cb_obj *o), void *ctx);

#endif
