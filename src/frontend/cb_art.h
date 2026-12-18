/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The launcher's pictures, all read from an imported game's own files (doc/frontend.md, "Launcher artwork").
 * GDIR is the game's folder.  Pictures are 0xAARRGGBB, top row first; free with cb_image_free. */
#ifndef CB_ART_H
#define CB_ART_H

#include "cb_import.h"

typedef struct cb_image { int w, h; unsigned *px; } cb_image;

cb_image *cb_image_new(int w, int h);
void cb_image_free(cb_image *i);
/* SMOOTH: bilinear, for photographs; else each pixel stays a block, its edges blended when the scale isn't whole */
cb_image *cb_image_scale(const cb_image *s, int w, int h, int smooth);

cb_image *cb_art_cover(int g, const wchar_t *gdir);             /* setup95.exe's picture */
cb_image *cb_art_icon(int g, const wchar_t *gdir, int big);     /* the largest icon, or the 16 x 16 one */
int cb_art_icon_file(int g, const wchar_t *gdir);               /* writes GDIR\icon.ico, 16 to 256, unless it's there; 0 = ok */

#endif
