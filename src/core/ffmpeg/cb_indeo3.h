/*
 * ChaosBumps Engine's interface to FFmpeg's Indeo Video 3 decoder (indeo3.c in this folder).
 * Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine.
 *
 * This file is free software; you can redistribute it and/or modify it under the terms of the GNU Lesser
 * General Public License as published by the Free Software Foundation; either version 2.1 of the License,
 * or (at your option) any later version (see COPYING.LGPLv2.1).
 */
#ifndef CB_INDEO3_H
#define CB_INDEO3_H

#include <stddef.h>
#include <stdint.h>

typedef struct cb_iv3 cb_iv3;

cb_iv3 *cb_iv3_open(int width, int height);
void cb_iv3_close(cb_iv3 *d);

/* Decode one frame.  The buffer must have 64 readable bytes after buf_size (FFmpeg's packet padding).
 * Returns 1 = a new picture, 0 = a sync (empty) frame, nothing new, < 0 = error (the picture is
 * unreliable; FFmpeg would drop it and the caller keeps showing the last good one). */
int cb_iv3_decode(cb_iv3 *d, const uint8_t *buf, int buf_size);

void cb_iv3_size(const cb_iv3 *d, int *width, int *height);

/* The picture as YUV 4:1:0 planes (FFmpeg's yuv410p): Y width x height, U and V (width / 4) x
 * ((height + 3) / 4). */
void cb_iv3_output(const cb_iv3 *d, uint8_t *y, ptrdiff_t y_pitch, uint8_t *u, ptrdiff_t u_pitch,
                   uint8_t *v, ptrdiff_t v_pitch);

#endif
