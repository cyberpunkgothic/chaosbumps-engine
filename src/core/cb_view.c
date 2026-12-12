/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
#include "cb_view.h"
#include "cb_tank.h"

#include <math.h>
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

/* out8: picture rows (640 x h indices); out32: the whole 640 x 480 screen, colours through pal */
typedef struct blitter {
    u8 *out8; u32 *out32; const u32 *pal;
    int dy, shift, row0, row1;
    u8 *pix, *mask;
    size_t cap;
} blitter;

/* One sprite picture with its box's left/top at screen (x + rc.l, y + rc.t); flags: the drawing object's (0x10
 * shadowed; 0x1001 = screen-fixed or held: cut only by the screen, else by the picture's rows). */
static void blit(blitter *B, cb_rect rc, cb_blob data, int x, int y, u32 flags)
{
    const int W = CB_SCREEN_W;
    int sw = rc.r - rc.l, sh = rc.b - rc.t;
    if (sw <= 0 || sh <= 0)
        return;
    size_t need = (size_t)sw * sh;
    if (need > B->cap) {
        free(B->pix); free(B->mask);
        B->pix = malloc(need); B->mask = malloc(need);
        B->cap = need;
    }
    if (cb_sprite(data.p, data.n, sw, sh, flags & 0x10, B->pix, B->mask))
        return;
    for (int yy = 0; yy < sh; yy++) {
        int sy = y + B->dy + rc.t + yy - B->shift;
        /* sprites stay inside the picture's rows; the pointer and whatever is held (flag 0x1000) show over
         * the black bands too (seen in the original, 10 December 2026); so do other screen-fixed (flag 1) ones */
        if (B->out32 && (flags & 0x1001) ? sy < 0 || sy >= CB_SCREEN_H : sy < B->row0 || sy >= B->row1)
            continue;
        for (int xx = 0; xx < sw; xx++) {
            int sx = x + rc.l + xx;
            if (B->mask[yy * sw + xx] == 1 && sx >= 0 && sx < W) {
                if (B->out8) B->out8[(size_t)sy * W + sx] = B->pix[yy * sw + xx];
                else B->out32[(size_t)sy * W + sx] = B->pal[B->pix[yy * sw + xx]];
            }
        }
    }
}

/* Type 0C text (0x41ECC0): from the text's box's left/top, each character draws the font's frame table[c] with
 * that frame's box's left/top at the pen, and the pen moves to the frame's right; a space moves it 20; a
 * character with no frame (0xFF) is skipped; a frame past the font's last is frame 0.  The font takes the
 * text's flags 1 and 0x1000. */
static void text(blitter *B, const cb_obj *o, int x, int y)
{
    const cb_obj *f = o->font;
    if (!o->text || !f || !f->nframes)
        return;
    int pen = x;
    for (const u8 *c = (const u8 *)o->text; *c; c++) {
        if (*c == ' ') { pen += 20; continue; }
        u32 k = o->table && *c < 255 ? o->table[*c] : 0xFF;
        if (!o->table) {                                /* 0x41EB75: the default table */
            if (*c >= 'A' && *c <= 'Z') k = *c - 'A';
            else if (*c >= 'a' && *c <= 'z') k = *c - 'a';
            else if (*c >= '0' && *c <= '9') k = 26 + *c - '0';
        }
        if (k == 0xFF) continue;
        if (k >= f->nframes) k = 0;
        cb_rect rc = f->frames[k].rect;
        blit(B, rc, f->frames[k].pic, pen - rc.l, y - rc.t, (f->flags & ~0x1001u) | (o->flags & 0x1001));
        pen += rc.r - rc.l;
    }
}

/* --- the rope (type 0E's draw, 0x40CB00): GDI on the screen surface, clipped to the rope's box (CreateRectRgn),
 * origin at its left/top; a solid pen 2 wide, RGB(200, 200, 200), which on the 8-bit surface is the nearest
 * palette colour.  PolyBezier from the hand: (hx, hy), (hx, m), (ax, m), (ax, 0) with m = hy + (cur - hy -
 * |hx - ax|) / 2, then MoveTo (ax, 0), LineTo the end.  The 2-wide pen is drawn as 2 x 2 dots on each step
 * (close to GDI's; not compared pixel for pixel). */
typedef struct rope_pen { u32 *out; u32 c; int l, t, r, b; } rope_pen;

static void rope_dot(rope_pen *P, int x, int y)
{
    for (int j = -1; j <= 0; j++)
        for (int i = -1; i <= 0; i++) {
            int sx = x + i, sy = y + j;
            if (sx >= P->l && sx < P->r && sy >= P->t && sy < P->b) P->out[(size_t)sy * CB_SCREEN_W + sx] = P->c;
        }
}

static void rope_line(rope_pen *P, int x0, int y0, int x1, int y1)
{
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        rope_dot(P, x0, y0);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

static void rope(u32 *out, const u32 *pal, const cb_obj *o, int x, int y)
{
    u32 c = 0;
    int best = -1;
    for (int k = 0; k < 256; k++) {
        int r = (int)(pal[k] >> 16 & 255) - 200, g = (int)(pal[k] >> 8 & 255) - 200, b = (int)(pal[k] & 255) - 200;
        int d = r * r + g * g + b * b;
        if (best < 0 || d < best) { best = d; c = pal[k]; }
    }
    rope_pen P = {out, c, x < 0 ? 0 : x, y < 0 ? 0 : y, x + o->bw, y + o->bh};
    if (P.r > CB_SCREEN_W) P.r = CB_SCREEN_W;
    if (P.b > CB_SCREEN_H) P.b = CB_SCREEN_H;
    int hx = o->rope_hx, hy = o->rope_hy, ax = o->rope_ax;
    int m = hy + (o->rope_cur - hy - abs(hx - ax)) / 2;
    double px[4] = {hx, hx, ax, ax}, py[4] = {hy, m, m, 0};
    int steps = 64, lx = hx, ly = hy;
    for (int i = 1; i <= steps; i++) {
        double t = (double)i / steps, u = 1 - t;
        double bx = u * u * u * px[0] + 3 * u * u * t * px[1] + 3 * u * t * t * px[2] + t * t * t * px[3];
        double by = u * u * u * py[0] + 3 * u * u * t * py[1] + 3 * u * t * t * py[2] + t * t * t * py[3];
        int nx = (int)floor(bx + 0.5), ny = (int)floor(by + 0.5);
        rope_line(&P, x + lx, y + ly, x + nx, y + ny);
        lx = nx; ly = ny;
    }
    rope_line(&P, x + ax, y, x + o->rope_tx, y + o->rope_ty);
}

static void view(const cb_obj *sc,cb_obj *const *objs, u32 nobjs, int scroll, int dy, int bg, u8 *out8,
                 u32 *out32, const u32 *pal, int (*hidden)(void *ctx, u32 name),
                 void (*custom)(void *ctx, const cb_obj *o), void *ctx)
{
    const int W = CB_SCREEN_W;
    int w = (int)sc->w, h = (int)sc->h;
    int top = (CB_SCREEN_H - h) / 2;
    /* rows drawn, in picture rows (out8) or screen rows (out32; a video scene has no picture: all of it) */
    int row0 = out32 ? (h > 0 ? top : 0) : 0, row1 = out32 ? (h > 0 ? top + h : CB_SCREEN_H) : h;
    int shift = out32 ? 0 : top;            /* screen y -> output row */
    u8 tab[26];
    cb_curve_table(sc, tab);
    if (out8)
        memset(out8, 0, (size_t)W * h);
    if (bg && sc->pixels && w > 0) {
        /* background: outer 26 strips each side pulled in by tab rows at top and bottom (0x41B3xx); a flat
         * picture (panorama flag +0x54 = 0, e.g. entry's copyright card) is copied straight (0x41B6F0) */
        for (int c = 0; c < W / 8; c++) {
            int k = sc->f54 ? strip_curve(tab, c) : 0, d = h - 2 * k;
            for (int j = 0; j < h; j++) {
                /* 0x41B403: a Bresenham step, one source row on when the sum turns non-negative, so with
                 * k > h / 2 (credits_misc's odd table) it never moves on */
                int sy = k + (d >= 0 ? j * d / h : 0);
                if (sy >= h) sy = h - 1;
                const u8 *row = sc->pixels + (size_t)sy * w;
                if (out8) {
                    u8 *o = out8 + (size_t)j * W + c * 8;
                    for (int i = 0; i < 8; i++)
                        o[i] = row[(scroll + c * 8 + i) % w];
                } else {
                    if (top + j + dy < row0 || top + j + dy >= row1) continue;
                    u32 *o = out32 + (size_t)(top + j + dy) * W + c * 8;
                    for (int i = 0; i < 8; i++)
                        o[i] = pal[row[(scroll + c * 8 + i) % w]];
                }
            }
        }
    }
    blitter B = {out8, out32, pal, dy, shift, row0, row1, NULL, NULL, 0};
    for (u32 n = 0; n < nobjs; n++) {
        const cb_obj *o = objs[n];
        if (custom && o->type == CB_T_OVERLAY) {
            custom(ctx, o);                     /* overlays draw their video (0x409480), not a picture */
            continue;
        }
        cb_rect rc;
        cb_blob data;
        if ((o->flags & 2) || (hidden && hidden(ctx, o->name)))
            continue;
        if (o->type == CB_T_TEXT) {
            int x = o->x + o->rect.l, y = o->y + o->rect.t;
            if (!(o->flags & 1)) x -= scroll;
            text(&B, o, x, y);
            continue;
        }
        if (o->type == CB_T_BASE_E) {
            /* run time only: the static views (out8) have no rope state; the box less the scroll (0x41A410) */
            if (out32) rope(out32, pal, o, (o->flags & 1) ? o->x : o->x - scroll, o->y + dy);
            continue;
        }
        if (o->type == CB_T_BASE_D) {
            /* the tank game (0x415AA0): run time only, like the rope */
            if (out32 && o->tank)
                cb_tank_draw(o->tank, out32, pal, (o->flags & 1) ? o->x : o->x - scroll, o->y + dy, o->bw, o->bh);
            continue;
        }
        if (!cb_current_picture(o, &rc, &data))
            continue;
        int x = o->x, y = o->y;
        if (!(o->flags & 1)) {
            /* 0x41A410: off the left edge, on by the wrap width (width - 640 if the picture wraps, +0x2A) */
            int ww = sc->f58 && w > W ? w - W : 0;
            x -= scroll;
            if (ww && x + rc.r < 0 && x + rc.l + ww < W)
                x += ww;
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
        blit(&B, rc, data, x, y, o->flags);
    }
    free(B.pix);
    free(B.mask);
}

void cb_view(const cb_obj *sc, int scroll, u8 *out, int (*hidden)(void *ctx, u32 name), void *ctx)
{
    view(sc, sc->children, sc->nchildren, scroll, 0, 1, out, NULL, NULL, hidden, NULL, ctx);
}

void cb_view_rgb(const cb_obj *sc, cb_obj *const *objs, u32 nobjs, int scroll, u32 *screen, const u32 pal[256],
                 void (*overlay)(void *ctx, const cb_obj *o), void *ctx)
{
    view(sc, objs, nobjs, scroll, 0, 1, NULL, screen, pal, NULL, overlay, ctx);
}

void cb_view_rgb_at(const cb_obj *sc, cb_obj *const *objs, u32 nobjs, int scroll, int dy, int bg, u32 *screen,
                    const u32 pal[256], void (*overlay)(void *ctx, const cb_obj *o), void *ctx)
{
    view(sc, objs, nobjs, scroll, dy, bg, NULL, screen, pal, NULL, overlay, ctx);
}
