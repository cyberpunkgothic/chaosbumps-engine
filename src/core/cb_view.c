/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
#include "cb_view.h"

#include <stdlib.h>
#include <string.h>

void cb_curve_table(const cb_obj *scene, u8 tab[26])
{
    for (int i = 0; i < 26; i++) {
        if (scene->shade) {
            tab[i] = scene->shade[i];
        } else {
            int v = (26 - i) * (26 - i) / 0x492;    /* 0x40B230 with c = 1 */
            tab[i] = (u8)(v > 255 ? 255 : v);
        }
    }
}

static int strip_curve(const u8 tab[26], int c)
{
    return c < 26 ? tab[c] : c > 53 ? tab[79 - c] : 0;
}

void cb_view(const cb_obj *sc, int scroll, u8 *out, int (*hidden)(void *ctx, u32 name), void *ctx)
{
    const int W = CB_SCREEN_W;
    int w = (int)sc->w, h = (int)sc->h;
    u8 tab[26];
    cb_curve_table(sc, tab);
    memset(out, 0, (size_t)W * h);
    if (sc->pixels && w > 0) {
        /* background: outer 26 strips each side pulled in by tab rows at top and bottom (0x41B3xx) */
        for (int c = 0; c < W / 8; c++) {
            int k = strip_curve(tab, c), d = h - 2 * k;
            for (int j = 0; j < h; j++) {
                /* 0x41B403: a Bresenham step, one source row on when the sum turns non-negative, so with
                 * k > h / 2 (credits_misc's odd table) it never moves on */
                int sy = k + (d >= 0 ? j * d / h : 0);
                if (sy >= h) sy = h - 1;
                const u8 *row = sc->pixels + (size_t)sy * w;
                u8 *o = out + (size_t)j * W + c * 8;
                for (int i = 0; i < 8; i++)
                    o[i] = row[(scroll + c * 8 + i) % w];
            }
        }
    }
    int top = (CB_SCREEN_H - h) / 2;
    u8 *pix = NULL, *mask = NULL;
    size_t cap = 0;
    for (u32 n = 0; n < sc->nchildren; n++) {
        const cb_obj *o = sc->children[n];
        cb_rect rc;
        cb_blob data;
        if (!cb_current_picture(o, &rc, &data) || (o->flags & 2) || (hidden && hidden(ctx, o->name)))
            continue;
        int x = o->x, y = o->y;
        if (!(o->flags & 1)) {
            x -= scroll;
            if (x + rc.r < 0 && x + rc.r + w > 0)
                x += w;                         /* wrap around the panorama */
            else if (x + rc.l >= W && x + rc.l - w < W)
                x -= w;
        }
        int l = x + rc.l, t = y + rc.t, r = x + rc.r, b = y + rc.b;
        if (l <= W && r >= 0) {
            if (o->f48)
                x += ((r - W + l) / 2) / (s32)o->f48;          /* parallax (0x4014F0) */
            if (o->type == CB_T_PLACED && o->nframes) {
                /* 0x40AD80: the frame comes from where the box is on screen */
                int nf = (int)o->nframes;
                int k = ((o->bw >> 1) + x) / (W / nf);
                if (k < 0) k = 0;
                if (k > nf - 1) k = nf - 1;
                rc = o->frames[k].rect;
                data = o->frames[k].pic;
                l = x + rc.l; t = y + rc.t; r = x + rc.r; b = y + rc.b;
            }
            if (o->flags & 0x20) {                  /* follows the curve */
                int col = (r - l) / 2 + l;
                if (col < 0) col = 0;
                col >>= 3;
                if (col > 79) col = 79;
                int k = strip_curve(tab, col);
                int e = b > CB_SCREEN_H / 2 ? b : t;
                y += (e - k) * 3 * 5 * 32 / (2 * (CB_SCREEN_H / 2 - k)) - e;
            }
        }
        int sw = rc.r - rc.l, sh = rc.b - rc.t;
        if (sw <= 0 || sh <= 0)
            continue;
        size_t need = (size_t)sw * sh;
        if (need > cap) {
            free(pix); free(mask);
            pix = malloc(need); mask = malloc(need);
            cap = need;
        }
        if (cb_sprite(data.p, data.n, sw, sh, o->flags & 0x10, pix, mask))
            continue;
        for (int yy = 0; yy < sh; yy++) {
            int sy = y + rc.t + yy - top;
            if (sy < 0 || sy >= h)
                continue;
            for (int xx = 0; xx < sw; xx++) {
                int sx = x + rc.l + xx;
                if (mask[yy * sw + xx] == 1 && sx >= 0 && sx < W)
                    out[(size_t)sy * W + sx] = pix[yy * sw + xx];
            }
        }
    }
    free(pix);
    free(mask);
}
