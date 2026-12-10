/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
#include "cb_video.h"
#include "cb_gsf.h"
#include "ffmpeg/cb_indeo3.h"

#include <stdlib.h>
#include <string.h>

struct cb_vdec {
    cb_gvd *g;
    int kind, w, h;             /* frame size (h positive) */
    s64 last;                   /* the frame the state is at, -1 = none */
    int have, dirty;
    /* Indeo */
    cb_iv3 *iv3;
    u8 *Y, *U, *V, *pkt;
    int cw, ch, cp;
    size_t pcap;
    /* RLE8: palette indices, bottom row first as in the DIB */
    u8 *idx;
    /* RRAG */
    u8 *spix, *smask;
    int sl, st, sw, sh;
    /* the picture */
    u32 *rgb;
    u8 *mask;
    int pw, ph, pl, pt;
    u32 pal[256];
};

static u8 clip8(int v) { return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }

cb_vdec *cb_vdec_new(cb_gvd *g)
{
    cb_vdec *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->g = g; d->last = -1;
    d->w = g->w; d->h = g->h < 0 ? -g->h : g->h;
    for (int k = 0; k < 256; k++) {
        const u8 *q = g->palette + 4 * k;
        d->pal[k] = (u32)q[2] << 16 | (u32)q[1] << 8 | q[0];
    }
    u32 comp = cb_u32((const u8 *)g->fourcc);
    if (!memcmp(g->fourcc, "IV3", 3) || !memcmp(g->fourcc, "iv3", 3)) d->kind = CB_VID_INDEO;
    else if (!memcmp(g->fourcc, "RRAG", 4)) d->kind = CB_VID_RRAG;
    else if (comp == 1 && g->bits == 8) d->kind = CB_VID_RLE8;
    else d->kind = CB_VID_OTHER;
    if (d->w <= 0 || d->h <= 0 || d->w > 4096 || d->h > 4096) d->kind = CB_VID_OTHER;
    size_t wh = (size_t)d->w * d->h;
    if (d->kind == CB_VID_INDEO) {
        d->iv3 = cb_iv3_open(d->w, d->h);
        d->cw = (d->w + 3) >> 2; d->ch = (d->h + 3) >> 2; d->cp = (d->cw + 15) & ~15;
        d->Y = malloc(wh); d->U = malloc((size_t)d->cp * d->ch); d->V = malloc((size_t)d->cp * d->ch);
        if (!d->iv3 || !d->Y || !d->U || !d->V) { cb_vdec_free(d); return NULL; }
    } else if (d->kind == CB_VID_RLE8) {
        d->idx = calloc(wh, 1);
        if (!d->idx) { cb_vdec_free(d); return NULL; }
    }
    if (d->kind != CB_VID_OTHER) {
        d->rgb = malloc(wh * 4); d->mask = malloc(wh);
        if (!d->rgb || !d->mask) { cb_vdec_free(d); return NULL; }
    }
    return d;
}

void cb_vdec_free(cb_vdec *d)
{
    if (!d) return;
    if (d->iv3) cb_iv3_close(d->iv3);
    free(d->Y); free(d->U); free(d->V); free(d->pkt); free(d->idx); free(d->spix); free(d->smask);
    free(d->rgb); free(d->mask); free(d);
}

int cb_vdec_kind(const cb_vdec *d) { return d->kind; }

/* BI_RLE8 over the last picture: (n, colour) runs; 0 0 end of line, 0 1 end of picture, 0 2 dx dy move,
 * 0 n = n literal bytes padded to a word.  Rows count from the bottom. */
static int rle8(cb_vdec *d, const u8 *s, u32 n)
{
    int x = 0, y = 0, w = d->w, h = d->h;
    u32 p = 0;
    while (p + 2 <= n) {
        int a = s[p], b = s[p + 1];
        p += 2;
        if (a) {
            for (int k = 0; k < a; k++, x++)
                if (x < w && y < h) d->idx[(size_t)y * w + x] = (u8)b;
        } else if (b == 0) {
            x = 0; y++;
        } else if (b == 1) {
            return 0;
        } else if (b == 2) {
            if (p + 2 > n) return -1;
            x += s[p]; y += s[p + 1];
            p += 2;
        } else {
            if (p + b > n) return -1;
            for (int k = 0; k < b; k++, x++)
                if (x < w && y < h) d->idx[(size_t)y * w + x] = s[p + k];
            p += b + (b & 1);
        }
    }
    return 0;
}

/* decode frame i into the state; 1 = new picture */
static int decode(cb_vdec *d, u32 i)
{
    cb_gvd *g = d->g;
    u32 vl = g->chunks[i].video;
    if (!vl) return 0;
    const u8 *c = cb_gvd_chunk_data(g, i);
    if (!c) return 0;
    const u8 *v = c + g->chunks[i].audio;
    if (d->kind == CB_VID_INDEO) {
        if (vl + 64 > d->pcap) {
            free(d->pkt);
            d->pcap = vl + 64;
            d->pkt = malloc(d->pcap);
            if (!d->pkt) { d->pcap = 0; return 0; }
        }
        memcpy(d->pkt, v, vl);
        memset(d->pkt + vl, 0, 64);
        if (cb_iv3_decode(d->iv3, d->pkt, (int)vl) != 1) return 0;
        cb_iv3_output(d->iv3, d->Y, d->w, d->U, d->cp, d->V, d->cp);
        return 1;
    }
    if (d->kind == CB_VID_RLE8) {
        rle8(d, v, vl);
        return 1;
    }
    if (d->kind == CB_VID_RRAG) {
        if (vl < 8) return 0;
        int l = cb_s16(v), t = cb_s16(v + 2), r = cb_s16(v + 4), b = cb_s16(v + 6), w = r - l, h = b - t;
        if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return 0;
        u8 *pix = malloc((size_t)w * h), *msk = malloc((size_t)w * h);
        if (!pix || !msk || cb_sprite(v + 8, vl - 8, w, h, 0, pix, msk)) { free(pix); free(msk); return 0; }
        free(d->spix); free(d->smask);
        d->spix = pix; d->smask = msk; d->sl = l; d->st = t; d->sw = w; d->sh = h;
        return 1;
    }
    return 0;
}

/* BT.601, limited range (as FFmpeg converts yuv410p by default), chroma interpolated between the 4 x 4
 * block centres */
static void yuv_to_rgb(cb_vdec *d)
{
    int w = d->w, h = d->h, cw = d->cw, ch = d->ch;
    for (int y = 0; y < h; y++) {
        int fy = 64 * y - 96, iy = fy >> 8, ay = fy & 255;
        int y0 = iy < 0 ? 0 : iy > ch - 1 ? ch - 1 : iy, y1 = iy + 1 < 0 ? 0 : iy + 1 > ch - 1 ? ch - 1 : iy + 1;
        const u8 *Yr = d->Y + (size_t)y * w;
        const u8 *u0 = d->U + (size_t)y0 * d->cp, *u1 = d->U + (size_t)y1 * d->cp;
        const u8 *v0 = d->V + (size_t)y0 * d->cp, *v1 = d->V + (size_t)y1 * d->cp;
        u32 *o = d->rgb + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            int fx = 64 * x - 96, ix = fx >> 8, ax = fx & 255;
            int x0 = ix < 0 ? 0 : ix > cw - 1 ? cw - 1 : ix, x1 = ix + 1 < 0 ? 0 : ix + 1 > cw - 1 ? cw - 1 : ix + 1;
            int U = ((u0[x0] * (256 - ax) + u0[x1] * ax) * (256 - ay) + (u1[x0] * (256 - ax) + u1[x1] * ax) * ay
                     + 32768) >> 16;
            int V = ((v0[x0] * (256 - ax) + v0[x1] * ax) * (256 - ay) + (v1[x0] * (256 - ax) + v1[x1] * ax) * ay
                     + 32768) >> 16;
            int C = 298 * (Yr[x] - 16), D = U - 128, E = V - 128;
            o[x] = (u32)clip8((C + 409 * E + 128) >> 8) << 16 | (u32)clip8((C - 100 * D - 208 * E + 128) >> 8) << 8
                 | clip8((C + 516 * D + 128) >> 8);
        }
    }
    d->pw = w; d->ph = h; d->pl = 0; d->pt = 0;
    memset(d->mask, 1, (size_t)w * h);
}

static void make_picture(cb_vdec *d)
{
    if (d->kind == CB_VID_INDEO) {
        yuv_to_rgb(d);
    } else if (d->kind == CB_VID_RLE8) {
        int w = d->w, h = d->h;
        for (int y = 0; y < h; y++) {
            const u8 *s = d->idx + (size_t)(h - 1 - y) * w;
            u32 *o = d->rgb + (size_t)y * w;
            for (int x = 0; x < w; x++) o[x] = d->pal[s[x]];
        }
        memset(d->mask, 1, (size_t)w * h);
        d->pw = w; d->ph = h; d->pl = 0; d->pt = 0;
    } else if (d->kind == CB_VID_RRAG) {
        size_t n = (size_t)d->sw * d->sh;
        if (n > (size_t)d->w * d->h) {
            u32 *r = realloc(d->rgb, n * 4);
            u8 *m = realloc(d->mask, n);
            if (!r || !m) return;
            d->rgb = r; d->mask = m;
        }
        for (size_t k = 0; k < n; k++) { d->rgb[k] = d->pal[d->spix[k]]; d->mask[k] = d->smask[k] == 1; }
        d->pw = d->sw; d->ph = d->sh; d->pl = d->sl; d->pt = d->st;
    }
}

int cb_vdec_seek(cb_vdec *d, s64 i)
{
    cb_gvd *g = d->g;
    if (d->kind == CB_VID_OTHER || !g->n) return 0;
    if (i < 0) i = 0;
    if (i > (s64)g->n - 1) i = (s64)g->n - 1;
    if (i == d->last) return d->have;
    s64 start;
    if (d->kind == CB_VID_RRAG) {
        start = i;
    } else {
        s64 key = 0;
        for (s64 k = i; k >= 0; k--)
            if (g->chunks[k].key) { key = k; break; }
        start = (d->last >= key && d->last < i) ? d->last + 1 : key;
    }
    for (s64 k = start; k <= i; k++)
        if (decode(d, (u32)k)) d->dirty = 1;
    d->last = i;
    if (d->dirty) { make_picture(d); d->dirty = 0; d->have = 1; }
    return d->have;
}

int cb_vdec_picture(const cb_vdec *d, cb_vpic *p)
{
    if (!d->have) return 0;
    p->rgb = d->rgb; p->mask = d->kind == CB_VID_RRAG ? d->mask : NULL;
    p->w = d->pw; p->h = d->ph; p->left = d->pl; p->top = d->pt;
    return 1;
}

int cb_gvd_matte(cb_gvd *g, u32 i, int rect[4], u8 **mask)
{
    *mask = NULL;
    if (i >= g->n || !g->chunks[i].extra) return 0;
    const cb_gvd_chunk *c = &g->chunks[i];
    const u8 *d = cb_gvd_chunk_data(g, i);
    if (!d || c->extra < 16) return -1;
    const u8 *b = d + c->audio + c->video + c->objects;
    u32 n = c->extra;
    int l = (s32)cb_u32(b), t = (s32)cb_u32(b + 4), r = (s32)cb_u32(b + 8), bt = (s32)cb_u32(b + 12);
    int w = r - l, h = bt - t;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return -1;
    u8 *m = calloc((size_t)w * h, 1);
    if (!m) return -1;
    u32 p = 16;
    for (int y = h - 1; y >= 0; y--) {
        int x = 0;
        while (x < w) {
            if (p + 2 > n) { free(m); return -1; }
            int skip = b[p], k = b[p + 1];
            p += 2;
            x += skip;
            if (x + k > w) { free(m); return -1; }
            memset(m + (size_t)y * w + x, 1, k);
            x += k;
        }
    }
    rect[0] = l; rect[1] = t; rect[2] = r; rect[3] = bt;
    *mask = m;
    return 1;
}
