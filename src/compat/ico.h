/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* A window's icon from a Windows .ico file, for SDL3 where Windows doesn't do it. */
#ifndef CB_ICO_H
#define CB_ICO_H
#include <SDL3/SDL.h>

/* its largest picture (WANT 0), or the smallest that is at least WANT across */
static SDL_Surface *ico_surface(const void *data, size_t n, int want)
{
    const Uint8 *d = data, *best = NULL, *p;
    int count = n >= 6 ? d[4] | d[5] << 8 : 0, bw = 0, bb = 0;
    size_t at, len;
#define ICO32(q) ((Uint32)((q)[0] | (q)[1] << 8 | (q)[2] << 16) | (Uint32)(q)[3] << 24)
    for (int i = 0; i < count && 6 + 16 * (size_t)(i + 1) <= n; i++) {
        const Uint8 *e = d + 6 + 16 * i;
        int w = e[0] ? e[0] : 256, b = e[6] | e[7] << 8;
        if (!best || (w == bw ? b > bb : bw < want || !want ? w > bw : w >= want && w < bw)) { best = e; bw = w; bb = b; }
    }
    if (!best) return NULL;
    at = ICO32(best + 12); len = ICO32(best + 8);
    if (at > n || len > n - at || len < 40) return NULL;
    p = d + at;
    if (p[0] == 0x89 && p[1] == 'P') return SDL_LoadPNG_IO(SDL_IOFromConstMem(p, len), true);
    int w = (int)ICO32(p + 4), h = (int)ICO32(p + 8) / 2, bpp = p[14] | p[15] << 8, used = (int)ICO32(p + 32);
    if (w < 1 || w > 256 || h < 1 || h > 256 || ICO32(p) < 40 || ICO32(p) > len || ICO32(p + 16)) return NULL;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return NULL;
    if (bpp > 8) used = 0; else if (used < 1 || used > 1 << bpp) used = 1 << bpp;
    const Uint8 *pal = p + ICO32(p), *px = pal + 4 * used;
    size_t row = (size_t)((w * bpp + 31) / 32) * 4, mrow = (size_t)((w + 31) / 32) * 4;
    const Uint8 *mask = px + row * (size_t)h;
    int masked = mask + mrow * (size_t)h <= p + len, alpha = 0;
    if (mask > p + len) return NULL;
    SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return NULL;
    for (int y = 0; y < h; y++) {
        const Uint8 *q = px + row * (size_t)(h - 1 - y), *m = mask + mrow * (size_t)(h - 1 - y);
        Uint32 *o = (Uint32 *)((Uint8 *)s->pixels + y * s->pitch);
        for (int x = 0; x < w; x++) {
            Uint32 c;
            if (bpp == 32) { c = ICO32(q + 4 * x); if (c >> 24) alpha = 1; }
            else if (bpp == 24) c = (Uint32)(q[3 * x] | q[3 * x + 1] << 8 | q[3 * x + 2] << 16);
            else { int i = q[x * bpp / 8] >> (8 - bpp - x * bpp % 8) & ((1 << bpp) - 1); c = i < used ? ICO32(pal + 4 * i) & 0xFFFFFF : 0; }
            if (bpp != 32) c |= masked && m[x / 8] >> (7 - x % 8) & 1 ? 0 : 0xFF000000u;
            o[x] = c;
        }
    }
    if (bpp == 32 && !alpha)                            /* no alpha of its own: the mask says */
        for (int y = 0; y < h; y++) {
            Uint32 *o = (Uint32 *)((Uint8 *)s->pixels + y * s->pitch);
            const Uint8 *m = mask + mrow * (size_t)(h - 1 - y);
            for (int x = 0; x < w; x++) o[x] |= masked && m[x / 8] >> (7 - x % 8) & 1 ? 0 : 0xFF000000u;
        }
    return s;
#undef ICO32
}

static inline void ico_window(SDL_Window *w, const char *file)
{
    size_t n = 0;
    void *d = SDL_LoadFile(file, &n);
    SDL_Surface *s = d ? ico_surface(d, n, 0) : NULL;
    if (s) SDL_SetWindowIcon(w, s);
    SDL_DestroySurface(s);
    SDL_free(d);
}
#endif
