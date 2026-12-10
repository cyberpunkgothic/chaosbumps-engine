/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* HorrorLand .gvd videos: header, chunks, unpacking (doc/formats.md, "HorrorLand .gvd video";
 * reference: tools/gvd.py parse / buf). */
#ifndef CB_GVD_H
#define CB_GVD_H

#include "cb_types.h"

typedef struct cb_gvd_chunk {
    u32 at;                     /* file offset of the chunk header */
    u32 len;                    /* to the next chunk (or the file end) */
    u8 key;
    u32 audio, video, objects, extra;   /* lengths; the parts follow each other in this order */
} cb_gvd_chunk;

typedef struct cb_gvd {
    const u8 *d;                /* the file (not owned) */
    size_t size;
    u32 flags, n, ms, maxchunk;
    s32 w, h;
    u16 bits;
    char fourcc[5];
    u32 isize;
    const u8 *palette;          /* 256 x RGBQUAD */
    const u8 *preload;
    u32 preload_len;
    u16 wfx_tag, wfx_channels, wfx_align, wfx_bits;
    u32 wfx_rate, wfx_bps;
    cb_gvd_chunk *chunks;       /* n */
    u8 *buf;                    /* unpack buffer for packed files (maxchunk + padding) */
} cb_gvd;

int cb_gvd_open(cb_gvd *g, const u8 *d, size_t size);      /* 0 = ok */
void cb_gvd_close(cb_gvd *g);

/* Chunk i's bytes (audio, video, objects, extra in a row), unpacked if need be; valid until the next call.
 * At least 64 readable bytes follow.  NULL on error. */
const u8 *cb_gvd_chunk_data(cb_gvd *g, u32 i);

#endif
