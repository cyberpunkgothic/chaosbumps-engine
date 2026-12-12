/*
 * ChaosBumps Engine's interface to FFmpeg's Smacker decoders (smacker.c).
 * Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine.
 *
 * This file is free software; you can redistribute it and/or modify it under the terms of the GNU Lesser
 * General Public License as published by the Free Software Foundation; either version 2.1 of the License,
 * or (at your option) any later version (see COPYING.LGPLv2.1), the licence of the code it serves.
 */
#ifndef CB_SMACKER_H
#define CB_SMACKER_H

#include <stdint.h>

/* video: trees = the file's four tree sizes (16 bytes) and the tree data, as FFmpeg's demuxer passes them;
 * tag = the file's 'SMK2' / 'SMK4' */
typedef struct cb_smkv cb_smkv;
cb_smkv *cb_smkv_open(int width, int height, unsigned tag, const uint8_t *trees, int trees_size);
/* pkt = a flags byte (1 = new palette, 2 = key frame), the 768-byte palette (8 bits a component), then the
 * frame's video data; returns < 0 on a bad frame (the picture then keeps what was decoded) */
int cb_smkv_decode(cb_smkv *v, const uint8_t *pkt, int size);
const uint8_t *cb_smkv_pixels(const cb_smkv *v, int *stride);
const uint32_t *cb_smkv_palette(const cb_smkv *v);     /* 256 x 0xAARRGGBB */
void cb_smkv_close(cb_smkv *v);

/* audio (Smacker's packed audio): one track's chunk from a frame; returns the samples per channel decoded
 * (0 for an empty chunk, < 0 on error), *out = interleaved unsigned 8-bit or signed 16-bit samples */
typedef struct cb_smka cb_smka;
cb_smka *cb_smka_open(int channels, int bits);
int cb_smka_decode(cb_smka *a, const uint8_t *pkt, int size, const void **out);
void cb_smka_close(cb_smka *a);

#endif
