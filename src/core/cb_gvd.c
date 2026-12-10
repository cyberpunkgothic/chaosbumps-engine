/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Layout (gb.exe 0x41D830): u32 -1, u32 flags (1 = 16-byte chunk headers, 2 = LZSS-packed chunks, 4 = double
 * size), u32 N, u32 ms a frame, then N + 1 u32: [0] = largest chunk, [1..N] = chunk offsets (bit 31 = key);
 * BITMAPINFOHEADER, 256 RGBQUADs, u32 preload length (+ WAVEFORMAT + preload audio when not 0).
 * Chunk: u32 audio, video, objects [, extra] lengths, then the parts; packed chunks are one LZSS stream. */
#include "cb_gvd.h"
#include "cb_gsf.h"

#include <stdlib.h>
#include <string.h>

#define PAD 64

int cb_gvd_open(cb_gvd *g, const u8 *d, size_t size)
{
    memset(g, 0, sizeof *g);
    g->d = d; g->size = size;
    if (size < 16 || cb_u32(d) != 0xFFFFFFFF)
        return -1;
    g->flags = cb_u32(d + 4); g->n = cb_u32(d + 8); g->ms = cb_u32(d + 12);
    size_t bih = 16 + 4 * ((size_t)g->n + 1);
    if (g->n > 1000000 || bih + 40 + 1024 + 4 > size)
        return -1;
    g->maxchunk = cb_u32(d + 16) & 0x7FFFFFFF;
    const u8 *b = d + bih;
    g->w = (s32)cb_u32(b + 4); g->h = (s32)cb_u32(b + 8);
    g->bits = cb_u16(b + 14);
    memcpy(g->fourcc, b + 16, 4);
    g->isize = cb_u32(b + 20);
    g->palette = b + 40;
    size_t p = bih + 40 + 1024;
    g->preload_len = cb_u32(d + p);
    if (g->preload_len) {
        if (p + 20 > size)
            return -1;
        const u8 *f = d + p + 4;
        g->wfx_tag = cb_u16(f); g->wfx_channels = cb_u16(f + 2); g->wfx_rate = cb_u32(f + 4);
        g->wfx_bps = cb_u32(f + 8); g->wfx_align = cb_u16(f + 12); g->wfx_bits = cb_u16(f + 14);
        g->preload = d + p + 20;
    } else {
        g->preload = d + p + 4;
    }
    int hl = (g->flags & 1) ? 16 : 12;
    g->chunks = calloc(g->n ? g->n : 1, sizeof *g->chunks);
    for (u32 i = 0; i < g->n; i++) {
        u32 raw = cb_u32(d + 16 + 4 * (i + 1));
        cb_gvd_chunk *c = &g->chunks[i];
        c->at = raw & 0x7FFFFFFF; c->key = (u8)(raw >> 31);
        u32 end = i + 1 < g->n ? cb_u32(d + 16 + 4 * (i + 2)) & 0x7FFFFFFF : (u32)size;
        if (c->at + hl > size || end < c->at + hl || end > size)
            return -1;
        c->len = end - c->at;
        c->audio = cb_u32(d + c->at); c->video = cb_u32(d + c->at + 4); c->objects = cb_u32(d + c->at + 8);
        c->extra = hl == 16 ? cb_u32(d + c->at + 12) : 0;
        unsigned long long want = (unsigned long long)c->audio + c->video + c->objects + c->extra;
        if (!(g->flags & 2) && want > c->len - hl)
            return -1;
        if (want > 0x10000000ULL)
            return -1;
    }
    u32 big = g->maxchunk;
    for (u32 i = 0; i < g->n; i++) {
        cb_gvd_chunk *c = &g->chunks[i];
        u32 want = c->audio + c->video + c->objects + c->extra;
        if (want > big) big = want;
        if (c->len > big) big = c->len;
    }
    g->buf = calloc((size_t)big + PAD, 1);
    return g->buf ? 0 : -1;
}

void cb_gvd_close(cb_gvd *g)
{
    free(g->chunks);
    free(g->buf);
    memset(g, 0, sizeof *g);
}

const u8 *cb_gvd_chunk_data(cb_gvd *g, u32 i)
{
    if (i >= g->n)
        return NULL;
    const cb_gvd_chunk *c = &g->chunks[i];
    int hl = (g->flags & 1) ? 16 : 12;
    u32 want = c->audio + c->video + c->objects + c->extra;
    if (g->flags & 2) {
        size_t used, made = cb_lzss(g->d + c->at + hl, c->len - hl, g->buf, want, &used);
        if (made != want)
            return NULL;
    } else {
        memcpy(g->buf, g->d + c->at + hl, want);    /* a copy, so the padding after it is ours */
    }
    memset(g->buf + want, 0, PAD);
    return g->buf;
}
