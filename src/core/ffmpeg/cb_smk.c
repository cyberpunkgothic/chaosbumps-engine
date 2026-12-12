/*
 * Smacker (.smk) files for ChaosBumps Engine (cb_smk.h): the container, as FFmpeg's demuxer reads it
 * (libavformat/smacker.c, FFmpeg n9.1: header, frame sizes and flags, palette chunks and their delta
 * coding, audio chunks), decoded with FFmpeg's decoders (smacker.c).
 * Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine.
 *
 * This file is free software; you can redistribute it and/or modify it under the terms of the GNU Lesser
 * General Public License as published by the Free Software Foundation; either version 2.1 of the License,
 * or (at your option) any later version (see COPYING.LGPLv2.1), the licence of the code it follows.
 */
#include "cb_smk.h"
#include "cb_smacker.h"

#include <stdlib.h>
#include <string.h>

#define TAG(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

/* the 6-bit palette steps (libavformat/smacker.c smk_pal) */
static const uint8_t smk_pal[64] = {
    0x00, 0x04, 0x08, 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x3C,
    0x41, 0x45, 0x49, 0x4D, 0x51, 0x55, 0x59, 0x5D, 0x61, 0x65, 0x69, 0x6D, 0x71, 0x75, 0x79, 0x7D,
    0x82, 0x86, 0x8A, 0x8E, 0x92, 0x96, 0x9A, 0x9E, 0xA2, 0xA6, 0xAA, 0xAE, 0xB2, 0xB6, 0xBA, 0xBE,
    0xC3, 0xC7, 0xCB, 0xCF, 0xD3, 0xD7, 0xDB, 0xDF, 0xE3, 0xE7, 0xEB, 0xEF, 0xF3, 0xF7, 0xFB, 0xFF
};

static uint32_t rl32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

cb_smk *cb_smk_open(const uint8_t *d, size_t n)
{
    if (n < 104) return NULL;
    uint32_t tag = rl32(d);
    if (tag != TAG('S', 'M', 'K', '2') && tag != TAG('S', 'M', 'K', '4')) return NULL;
    cb_smk *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->data = d; s->size = n; s->tag = tag;
    s->width = rl32(d + 4); s->height = rl32(d + 8); s->frames = rl32(d + 12);
    s->rate = (int32_t)rl32(d + 16); s->flags = rl32(d + 20);
    if (s->flags & CB_SMK_RING) s->frames++;
    /* the frame time: > 0 ms, < 0 in 10 microsecond units, 0 = 10 frames a second */
    s->ms_per_frame = s->rate > 0 ? s->rate : s->rate < 0 ? -(double)s->rate / 100.0 : 100.0;
    for (int i = 0; i < 7; i++) s->track[i].largest = rl32(d + 24 + 4 * i);
    uint32_t treesize = rl32(d + 52);
    const uint8_t *trees = d + 56;                      /* 16 bytes of tree sizes, then (after more) the trees */
    for (int i = 0; i < 7; i++) {
        const uint8_t *a = d + 72 + 4 * i;
        uint32_t rate = a[0] | (uint32_t)a[1] << 8 | (uint32_t)a[2] << 16;
        uint8_t f = a[3];
        if (!rate) continue;
        s->track[i].rate = rate;
        s->track[i].channels = (f & 0x10) ? 2 : 1;
        s->track[i].bits = (f & 0x20) ? 16 : 8;
        s->track[i].packed = (f & 0x80) && !(f & 0x0C);
    }
    size_t o = 104;
    if (s->frames > 0xFFFFFF || s->width > 32768 || s->height > 32768 || treesize >= 0x40000000u ||
        o + (size_t)s->frames * 5 + treesize > n)
        goto fail;
    s->frm_size = (const uint32_t *)(d + o);
    o += (size_t)s->frames * 4;
    s->frm_flags = d + o;
    o += s->frames;
    /* the decoder wants the 16 size bytes and the trees together */
    uint8_t *ex = malloc((size_t)treesize + 16);
    if (!ex) goto fail;
    memcpy(ex, trees, 16);
    memcpy(ex + 16, d + o, treesize);
    s->v = cb_smkv_open((int)s->width, (int)s->height, tag, ex, (int)treesize + 16);
    free(ex);
    if (!s->v) goto fail;
    o += treesize;
    s->data_start = o;
    for (int i = 0; i < 7; i++)
        if (s->track[i].rate && s->track[i].packed) {
            s->a[i] = cb_smka_open(s->track[i].channels, s->track[i].bits);
            if (!s->a[i]) goto fail;
        }
    cb_smk_rewind(s);
    return s;
fail:
    cb_smk_close(s);
    return NULL;
}

void cb_smk_rewind(cb_smk *s)
{
    s->cur = 0;
    s->pos = s->data_start;
    s->new_palette = 0;
    memset(s->pal, 0, sizeof s->pal);
}

int cb_smk_next(cb_smk *s)
{
    for (int i = 0; i < 7; i++) { s->audio[i] = NULL; s->audio_samples[i] = 0; }
    if (s->cur >= s->frames) return -1;
    uint32_t fsize = rl32((const uint8_t *)(s->frm_size + s->cur)) & ~3u;
    uint8_t flags = s->frm_flags[s->cur];
    size_t pos = s->pos, next = pos + fsize;
    int ret = 0;
    if (next > s->size) { s->cur++; return -1; }
    if (flags & 1) {                                    /* palette chunk */
        uint8_t oldpal[768], *pal = s->pal;
        uint32_t size = (uint32_t)s->data[pos] * 4;
        if (size > fsize) { ret = -1; goto done; }
        fsize -= size;
        size_t end = pos + size, p = pos + 1;
        int sz = 0;
        memcpy(oldpal, s->pal, 768);
        while (sz < 256 && p < end) {
            uint8_t t = s->data[p++];
            if (t & 0x80) {                             /* skip entries */
                sz += (t & 0x7F) + 1;
                pal += ((t & 0x7F) + 1) * 3;
            } else if (t & 0x40) {                      /* copy from the old palette */
                int off = s->data[p++], j = (t & 0x3F) + 1;
                if (off + j > 0x100) { ret = -1; goto done; }
                off *= 3;
                while (j-- && sz < 256) {
                    *pal++ = oldpal[off + 0]; *pal++ = oldpal[off + 1]; *pal++ = oldpal[off + 2];
                    sz++; off += 3;
                }
            } else {                                    /* a new entry */
                *pal++ = smk_pal[t];
                *pal++ = smk_pal[s->data[p++] & 0x3F];
                *pal++ = smk_pal[s->data[p++] & 0x3F];
                sz++;
            }
        }
        pos = end;
        s->new_palette = 1;
    }
    for (int i = 0; i < 7; i++) {
        if (!((flags >> 1) & (1 << i))) continue;
        uint32_t size = rl32(s->data + pos);
        uint32_t dur = s->track[i].packed ? 4 : 0;
        if ((int)size < 4 + (int)dur || size > fsize) { ret = -1; goto done; }
        fsize -= size;
        const uint8_t *chunk = s->data + pos + 4;
        if (s->a[i]) {
            int k = cb_smka_decode(s->a[i], chunk, (int)size - 4, &s->audio[i]);
            if (k > 0) s->audio_samples[i] = k;
        } else if (s->track[i].rate) {                  /* plain PCM */
            s->audio[i] = chunk;
            s->audio_samples[i] = (int)((size - 4) / (uint32_t)(s->track[i].channels * s->track[i].bits / 8));
        }
        pos += size;
    }
    {
        uint8_t *pkt = malloc((size_t)fsize + 769);
        if (!pkt) { ret = -1; goto done; }
        pkt[0] = (uint8_t)(s->new_palette | (((rl32((const uint8_t *)(s->frm_size + s->cur)) & 1) || s->cur == 0) ? 2 : 0));
        memcpy(pkt + 1, s->pal, 768);
        memcpy(pkt + 769, s->data + pos, fsize);
        if (cb_smkv_decode(s->v, pkt, (int)fsize + 769) < 0) ret = -1;
        free(pkt);
        s->new_palette = 0;
    }
done:
    s->pos = next;
    s->cur++;
    return ret;
}

const uint8_t *cb_smk_pixels(const cb_smk *s, int *stride) { return cb_smkv_pixels(s->v, stride); }

const uint32_t *cb_smk_palette(const cb_smk *s) { return cb_smkv_palette(s->v); }

void cb_smk_close(cb_smk *s)
{
    if (!s) return;
    cb_smkv_close(s->v);
    for (int i = 0; i < 7; i++) cb_smka_close(s->a[i]);
    free(s);
}
