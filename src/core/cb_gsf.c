/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
#include "cb_gsf.h"
#include "cb_tank.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct rd {
    cb_gsf *g;
    const u8 *d;
    size_t n, p;
    jmp_buf bad;
} rd;

static void fail(rd *r, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->g->err, sizeof r->g->err, fmt, ap);
    va_end(ap);
    longjmp(r->bad, 1);
}

static const u8 *raw(rd *r, size_t n)
{
    if (n > r->n || r->p > r->n - n)
        fail(r, "read of %u bytes at 0x%X runs past the end", (unsigned)n, (unsigned)r->p);
    r->p += n;
    return r->d + r->p - n;
}

static u8 rd8(rd *r) { return *raw(r, 1); }
static u16 rd16(rd *r) { return cb_u16(raw(r, 2)); }
static u32 rd32(rd *r) { return cb_u32(raw(r, 4)); }

size_t cb_lzss(const u8 *src, size_t srclen, u8 *dst, size_t dstlen, size_t *used)
{
    size_t i = 0, o = 0;
    unsigned bit = 0, flags = 0;
    while (i < srclen && o < dstlen) {
        if (!bit) {
            flags = src[i++]; bit = 1;
            if (i >= srclen)
                break;
        }
        if (flags & bit) {
            if (i + 2 > srclen)
                break;
            unsigned w = src[i] | src[i + 1] << 8;
            i += 2;
            size_t off = (w & 0xFFF) + 1, k = (w >> 12) + 3;
            while (k-- && o < dstlen) {
                dst[o] = off <= o ? dst[o - off] : 0;
                o++;
            }
        } else {
            dst[o++] = src[i++];
        }
        bit = (bit << 1) & 0xFF;
    }
    if (used)
        *used = i;
    return o;
}

/* u32 packed size (+ data); LZSS when it differs from raw. */
static cb_blob packed(rd *r, u32 rawn)
{
    u32 csize = rd32(r);
    const u8 *d = raw(r, csize);
    cb_blob b = {d, csize};
    if (csize != rawn) {
        u8 *out = cb_alloc(&r->g->arena, rawn ? rawn : 1);
        size_t used, made = cb_lzss(d, csize, out, rawn, &used);
        if (used != csize || made != rawn)
            fail(r, "lzss used %u of %u bytes, made %u of %u", (unsigned)used, csize, (unsigned)made, rawn);
        b.p = out; b.n = rawn;
    }
    return b;
}

static void base(rd *r, cb_obj *o)
{
    o->name = rd32(r);
    const u8 *q = raw(r, 8);
    o->x = cb_s16(q); o->y = cb_s16(q + 2); o->bw = cb_s16(q + 4); o->bh = cb_s16(q + 6);
    q = raw(r, 8);
    o->rect.l = cb_s16(q); o->rect.t = cb_s16(q + 2); o->rect.r = cb_s16(q + 4); o->rect.b = cb_s16(q + 6);
    o->flags = rd16(r);
    u32 n = rd32(r);
    o->extra.p = raw(r, n); o->extra.n = n;
}

static void image(rd *r, cb_obj *o)
{
    base(r, o);
    o->f48 = rd32(r);
    if (!(o->flags & 4)) {
        u32 rawn = rd32(r);
        o->f34 = rd32(r);
        o->data = packed(r, rawn);
    }
}

static void frames(rd *r, cb_obj *o)
{
    image(r, o);
    u32 n = rd32(r);
    if (!(o->flags & 4)) {
        if (n > 100000)
            fail(r, "frame count %u", n);
        o->frames = cb_alloc(&r->g->arena, (n ? n : 1) * sizeof *o->frames);
        o->nframes = n;
        for (u32 i = 0; i < n; i++) {
            const u8 *q = raw(r, 8);
            cb_frame *f = &o->frames[i];
            f->rect.l = cb_s16(q); f->rect.t = cb_s16(q + 2); f->rect.r = cb_s16(q + 4); f->rect.b = cb_s16(q + 6);
            u32 rawn = rd32(r);
            f->pic = packed(r, rawn);
        }
    }
}

static void wave(rd *r, cb_obj *o)
{
    const u8 *q = raw(r, 16);
    o->wfx_tag = cb_u16(q); o->wfx_channels = cb_u16(q + 2); o->wfx_rate = cb_u32(q + 4);
    o->wfx_bps = cb_u32(q + 8); o->wfx_align = cb_u16(q + 12); o->wfx_bits = cb_u16(q + 14);
}

static cb_obj *object(rd *r, int depth);

static void picture8(rd *r, cb_obj *o)
{
    u32 n = cb_u32(raw(r, 4));              /* after type, version, 1 */
    if (n == 26)
        o->shade = r->d + r->p;
    raw(r, n);
    o->w = rd32(r); o->h = rd32(r);
    o->bits = rd32(r); o->f58 = rd32(r); o->f54 = rd32(r);
    if (o->ver >= 0x3F2)
        o->pf34 = rd32(r);
    u32 csize = o->w * o->h;
    if (o->ver >= 0x401)
        csize = rd32(r);
    if (o->w > 8192 || o->h > 4096)
        fail(r, "picture %ux%u", o->w, o->h);
    const u8 *data = raw(r, csize);
    size_t wh = (size_t)o->w * o->h;
    const u8 *pix = NULL;
    if (csize == 0) {
        pix = NULL;                         /* no stored picture */
    } else if (csize != wh) {
        u8 *out = cb_alloc(&r->g->arena, wh);
        size_t used, made = cb_lzss(data, csize, out, wh, &used);
        if (used != csize || made != wh)
            fail(r, "picture: lzss used %u of %u bytes, made %u of %u pixels", (unsigned)used, csize,
                 (unsigned)made, (unsigned)wh);
        pix = out;
    } else {
        pix = data;
    }
    if (pix && o->f54) {                    /* panorama: vertical strips 8 pixels wide */
        if (o->w % 8)
            fail(r, "panorama width %u not a multiple of 8", o->w);
        u8 *out = cb_alloc(&r->g->arena, wh);
        size_t i = 0;
        for (u32 xb = 0; xb < o->w; xb += 8)
            for (u32 y = 0; y < o->h; y++, i += 8)
                memcpy(out + (size_t)y * o->w + xb, pix + i, 8);
        pix = out;
    }
    o->pixels = pix;
    const u8 *pal = raw(r, 0x404);
    if (pal[0] != 0 || pal[1] != 3 || pal[2] != 0 || pal[3] != 1)
        fail(r, "picture: palette header %02x%02x%02x%02x", pal[0], pal[1], pal[2], pal[3]);
    for (int k = 0; k < 256; k++)
        memcpy(o->palette + 3 * k, pal + 4 + 4 * k, 3);
    /* children until an end marker */
    cb_obj *tmp[4096];
    u32 nc = 0;
    for (;;) {
        cb_obj *c = object(r, 1);
        if (!c)
            break;
        if (nc == 4096)
            fail(r, "too many children");
        tmp[nc++] = c;
    }
    o->children = cb_alloc(&r->g->arena, (nc ? nc : 1) * sizeof *o->children);
    memcpy(o->children, tmp, nc * sizeof *tmp);
    o->nchildren = nc;
}

static void script(rd *r, cb_obj *o)
{
    u32 at = o->at;
    if (at + 24 > r->n)
        fail(r, "script header past the end");
    u32 cnt = cb_u32(r->d + at + 12);
    /* count includes one for the code length; purse and wolf_hp have 0, which puts the length at +16 */
    long long tail = 8LL * ((long long)cnt - 1);
    if (cnt > 100000 || at + 28 + tail > (long long)r->n)
        fail(r, "script entry count %u", cnt);
    o->nent = cnt ? cnt - 1 : 0;
    o->ents = cb_alloc(&r->g->arena, (cnt ? cnt : 1) * sizeof *o->ents);
    for (u32 i = 0; i + 1 < cnt; i++) {
        o->ents[i][0] = cb_u32(r->d + at + 24 + 8 * i);
        o->ents[i][1] = cb_u32(r->d + at + 28 + 8 * i);
    }
    o->code_len = cb_u32(r->d + at + 24 + tail);
    r->p = (size_t)(at + 28 + tail);
    o->code = raw(r, o->code_len);
    u32 n = rd32(r);
    o->source.p = raw(r, n); o->source.n = n;
}

static cb_obj *object(rd *r, int depth)
{
    if (depth > 8)
        fail(r, "objects nested too deep");
    size_t at = r->p;
    u32 typ = rd32(r);
    if (typ == 0 || typ == 0xFFFFFFFF)
        return NULL;
    u32 ver = rd32(r);
    if (ver != 0x401)
        fail(r, "object type 0x%X at 0x%X has version 0x%X", typ, (unsigned)at, ver);
    cb_obj *o = cb_alloc(&r->g->arena, sizeof *o);
    o->type = typ; o->at = (u32)at; o->ver = ver;
    rd32(r);                                /* 1 */
    switch (typ) {
    case CB_T_SCRIPT:
        script(r, o);
        break;
    case CB_T_SCENE:
        picture8(r, o);
        break;
    case CB_T_BASE_D: case CB_T_BASE_E:
        base(r, o);
        break;
    case CB_T_IMAGE:
        image(r, o);
        break;
    case CB_T_PLACED: case CB_T_FRAMES:
        frames(r, o);
        break;
    case CB_T_ANIM:
        frames(r, o);
        o->f68 = rd32(r); o->f70 = rd32(r); o->f50 = rd32(r);
        o->na = rd32(r); o->nb = rd32(r);
        {
            u32 skip = rd32(r);
            if (o->na > 100000 || o->nb > 100000)
                fail(r, "sequence counts %u %u", o->na, o->nb);
            o->seq_a = cb_alloc(&r->g->arena, (o->na + 1) * sizeof *o->seq_a);
            o->seq_b = cb_alloc(&r->g->arena, (o->nb + 1) * sizeof *o->seq_b);
            for (u32 i = 0; i < o->na; i++)
                for (int k = 0; k < 7; k++) o->seq_a[i][k] = rd16(r);
            for (u32 i = 0; i < o->nb; i++)
                for (int k = 0; k < 3; k++) o->seq_b[i][k] = rd16(r);
            o->extra2.p = raw(r, skip); o->extra2.n = skip;
        }
        break;
    case CB_T_OVERLAY: {
        image(r, o);
        o->f4c = rd8(r) & 4;
        cb_obj *c = object(r, depth + 1);
        if (c && c->type != CB_T_VIDEO) {
            o->dropped = c;
            c = object(r, depth + 1);
        }
        o->video = c;
        break;
    }
    case CB_T_TRIGGER:
        base(r, o);
        o->f2e = rd8(r);
        if (o->f2e & 0x20)
            o->f2c = rd16(r);
        break;
    case CB_T_VIDEO: {
        u32 n = rd32(r);
        const u8 *s = raw(r, n);
        size_t k = 0;
        while (k < n && s[k] && k + 1 < sizeof o->file) { o->file[k] = (char)s[k]; k++; }
        break;
    }
    case CB_T_LINK: {
        u32 n = rd32(r);
        if (n > 100000)
            fail(r, "link count %u", n);
        o->npairs = n;
        o->pairs = cb_alloc(&r->g->arena, (n + 1) * sizeof *o->pairs);
        for (u32 i = 0; i < n; i++) { o->pairs[i][0] = rd32(r); o->pairs[i][1] = rd32(r); }
        break;
    }
    case CB_T_TEXT: {
        image(r, o);
        u32 n = rd32(r);
        const u8 *s = raw(r, n);
        o->text = cb_alloc(&r->g->arena, n + 1);
        memcpy(o->text, s, n);
        o->f154 = rd32(r); o->f15c = rd32(r);
        if (!(o->flags & 4)) {
            const u8 *t = raw(r, 255);
            if (t[0] == 0xFF)
                o->table = t;
            else
                r->p -= 255;
            o->font = object(r, depth + 1);
        }
        break;
    }
    case CB_T_HOTSPOT: {
        base(r, o);
        o->f_a = rd32(r);
        u32 n = rd32(r);
        if (n > 100000)
            fail(r, "hot spot list %u", n);
        o->nlist = n;
        o->list = cb_alloc(&r->g->arena, (n + 1) * sizeof *o->list);
        for (u32 i = 0; i < n; i++) o->list[i] = rd32(r);
        break;
    }
    case CB_T_VARS:
        o->nbits = rd16(r); raw(r, rd32(r));
        o->nnums = rd16(r); raw(r, rd32(r));
        break;
    case CB_T_SOUND:
        base(r, o);
        o->f30 = rd8(r) & 0x7F;
        o->f38 = rd32(r);
        if (!(o->flags & 4)) {
            wave(r, o);
            u32 rawn = rd32(r);
            o->data = packed(r, rawn);
        }
        break;
    case CB_T_STREAM: {
        base(r, o);
        o->f30 = rd8(r) & 0x73;
        wave(r, o);
        o->f38 = rd32(r);
        u32 n = rd32(r);
        o->ref.p = raw(r, n); o->ref.n = n;
        break;
    }
    default:
        fail(r, "object type 0x%X at 0x%X: no loader", typ, (unsigned)at);
    }
    o->cur = (typ == CB_T_ANIM) ? (s32)o->f50 : 0;
    o->x0 = o->x; o->y0 = o->y;
    return o;
}

int cb_gsf_load(cb_gsf *g, u8 *file, size_t size)
{
    memset(g, 0, sizeof *g);
    g->file = file; g->size = size;
    rd r = {g, file, size, 0};
    if (setjmp(r.bad))
        return -1;
    u32 cap = 64, n = 0;
    cb_obj **objs = cb_alloc(&g->arena, cap * sizeof *objs);
    while (r.p < size) {
        cb_obj *o = object(&r, 0);
        if (n == cap) {
            cb_obj **more = cb_alloc(&g->arena, 2 * cap * sizeof *objs);
            memcpy(more, objs, cap * sizeof *objs);
            objs = more; cap *= 2;
        }
        objs[n++] = o;
    }
    g->objs = objs; g->nobjs = n;
    return 0;
}

static void free_runtime(cb_obj *o)        /* run-time state hung on objects (the tank game) */
{
    if (!o) return;
    if (o->tank) { cb_tank_free(o->tank); o->tank = NULL; }
    for (u32 i = 0; i < o->nchildren; i++) free_runtime(o->children[i]);
}

void cb_gsf_free(cb_gsf *g)
{
    for (u32 i = 0; i < g->nobjs && g->objs; i++) free_runtime(g->objs[i]);
    cb_arena_free(&g->arena);
    free(g->file);
    memset(g, 0, sizeof *g);
}

cb_obj *cb_gsf_scene(const cb_gsf *g)
{
    for (u32 i = 0; i < g->nobjs; i++)
        if (g->objs[i] && g->objs[i]->type == CB_T_SCENE)
            return g->objs[i];
    return NULL;
}

cb_obj *cb_scene_find(const cb_obj *scene, u32 name)
{
    for (u32 i = scene->nchildren; i-- > 0;)
        if (scene->children[i]->name == name)
            return scene->children[i];
    return NULL;
}

void cb_gsf_link(cb_gsf *g, cb_obj *scene)
{
    for (u32 i = 0; i < g->nobjs; i++) {
        cb_obj *lk = g->objs[i];
        if (!lk || lk->type != CB_T_LINK)
            continue;
        for (u32 k = 0; k < lk->npairs; k++) {
            cb_obj *A = cb_scene_find(scene, lk->pairs[k][0]), *B = cb_scene_find(scene, lk->pairs[k][1]);
            if (!A || !B || A->type != B->type)
                continue;
            switch (A->type) {
            case CB_T_IMAGE: case CB_T_OVERLAY: case CB_T_TEXT:
                A->data = B->data; A->rect = B->rect; A->f34 = B->f34;
                if (A->type == CB_T_TEXT) { A->font = B->font; A->table = B->table; }
                break;
            case CB_T_ANIM: case CB_T_PLACED: case CB_T_FRAMES:
                A->frames = B->frames; A->nframes = B->nframes;
                A->cur = (B->cur >= 0 && (u32)B->cur >= A->nframes) ? 0 : B->cur;
                if (A->cur >= 0 && (u32)A->cur < A->nframes)
                    A->rect = A->frames[A->cur].rect;
                break;
            case CB_T_SOUND:
                if (!B->data.p)
                    continue;
                A->data = B->data;
                A->wfx_tag = B->wfx_tag; A->wfx_channels = B->wfx_channels; A->wfx_rate = B->wfx_rate;
                A->wfx_bps = B->wfx_bps; A->wfx_align = B->wfx_align; A->wfx_bits = B->wfx_bits;
                break;
            }
            A->flags |= 4;
        }
    }
}

int cb_sprite(const u8 *data, u32 n, int w, int h, int shadow, u8 *pix, u8 *mask)
{
    u32 p = 0;
    memset(mask, 0, (size_t)w * h);
    for (int y = 0; y < h; y++) {
        int x = 0;
        while (x < w) {
            if (p + 2 > n)
                return -1;
            int c = data[p], k = data[p + 1];
            p += 2;
            if (!shadow) {
                x += c;
                if (x + k > w)
                    return -1;
                if (p + k > n)
                    return -1;
                memcpy(pix + y * w + x, data + p, k);
                memset(mask + y * w + x, 1, k);
                p += k; x += k;
            } else {
                if (x + k > w)
                    return -1;
                if (c == 1) {
                    memset(mask + y * w + x, 2, k);
                } else if (c >= 5) {
                    if (p + k > n)
                        return -1;
                    memcpy(pix + y * w + x, data + p, k);
                    memset(mask + y * w + x, 1, k);
                    p += k;
                } else if (c != 0) {
                    return -1;
                }
                x += k;
            }
        }
        if (x != w)
            return -1;
    }
    return 0;
}

int cb_current_picture(const cb_obj *o, cb_rect *rect, cb_blob *pic)
{
    if ((o->type == CB_T_ANIM || o->type == CB_T_PLACED || o->type == CB_T_FRAMES) && o->nframes) {
        if (o->cur >= 0 && (u32)o->cur < o->nframes) {
            *rect = o->frames[o->cur].rect;
            *pic = o->frames[o->cur].pic;
            return 1;
        }
        return 0;
    }
    if ((o->type == CB_T_IMAGE || o->type == CB_T_OVERLAY || o->type == CB_T_TEXT) && o->data.p && o->data.n) {
        *rect = o->rect;
        *pic = o->data;
        return 1;
    }
    return 0;
}
