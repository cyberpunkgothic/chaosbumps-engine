/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The hidden tank game (type 0x0D, gb.exe 0x412790-0x419CA0; doc/tank.md).  The same steps as tools/hltank.py,
 * so that both interpreters print the same log. */
#ifndef CB_TANK_H
#define CB_TANK_H

#include "cb_types.h"

typedef struct cb_tank cb_tank;

/* Held keys for the tick (GetAsyncKeyState in gb.exe). */
enum { CB_TANK_LEFT = 1, CB_TANK_RIGHT = 2, CB_TANK_UP = 4, CB_TANK_DOWN = 8, CB_TANK_SHIFT = 16 };

typedef void (*cb_tank_post_fn)(void *ctx, u32 name);

/* Create (0x412790) from tank.3d's bytes (NULL = no file: an empty world). */
cb_tank *cb_tank_new(const u8 *data, size_t n);
void cb_tank_free(cb_tank *t);
/* The 66 ms tick (vfunc +0x28, 0x416480); box = the object's box size; spot = the respawn counter (a global in
 * gb.exe, 0x442C04: the caller keeps it for the whole run). */
void cb_tank_tick(cb_tank *t, int bw, int bh, u32 keys, int *spot, cb_tank_post_fn post, void *ctx);
/* obj_v34 (0x414820): a1 = 0 or KEY_SPACE fires, or restarts after game over (reloading the file). */
void cb_tank_key(cb_tank *t, u32 a1, const u8 *data, size_t n, cb_tank_post_fn post, void *ctx);
/* The hit test's side effect (0x4159D0): the point inside the box, relative to its corner. */
void cb_tank_mouse(cb_tank *t, int rx, int ry);
int cb_tank_over(const cb_tank *t);
/* Draw (0x415AA0) into a 640-wide 32-bit screen: the box at (x, y) size bw x bh, clipped to the screen;
 * pal = the scene's 256 colours (pens snap to the nearest, as on the 8-bit surface). */
void cb_tank_draw(const cb_tank *t, u32 *out, const u32 *pal, int x, int y, int bw, int bh);

#endif
