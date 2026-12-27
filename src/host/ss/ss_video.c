/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Small Soldiers uses Smacker's extra buffer API. The decoder still produces
 * indices. Convert to the same RGB565 pixels the game draws for the map. */
#include "../ci/ci.h"
#include "ss_video.h"
#include <stdlib.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    DWORD flags, scale, reserved[2];
    DWORD width, height, pitch, unused[4];
    DWORD colours, spare[3];
    /* The game passes this address back to SmackColorRemap as type 0,
     * i.e. RGB triples. A four-byte RGBQUAD here scrambles every frame. */
    BYTE palette[256 * 3], reserved_palette[256];
    DWORD remap, padding[2];
    BYTE *pixels;
    WORD rgb[256];
} movie_buffer;
C_ASSERT(offsetof(movie_buffer, palette) == 0x3C);
C_ASSERT(offsetof(movie_buffer, pixels) == 0x448);

void *WINAPI ss_buffer_open(HWND window, DWORD flags, DWORD w, DWORD h, DWORD sw, DWORD sh)
{
    UNUSED(window);
    lg("SmackBufferOpen %#lx %lu x %lu screen %lu x %lu", flags, w, h, sw, sh);
    if (sw > w && sw <= CI_W) w = sw;
    if (sh > h && sh <= CI_H) h = sh;
    if (!w || !h || w > CI_W || h > CI_H) return NULL;
    DWORD pitch = (w + 3) & ~3u;
    movie_buffer *b = calloc(1, sizeof *b + pitch * h);
    if (!b) return NULL;
    b->flags = flags;
    b->scale = 1;
    b->width = w; b->height = h; b->pitch = pitch;
    b->colours = 256;
    b->pixels = (BYTE *)(b + 1);
    return b;
}

void WINAPI ss_buffer_close(void *p) { free(p); }

void ss_palette565(WORD *dst, const BYTE *rgb)
{
    for (int i = 0; i < 256; i++, rgb += 3)
        dst[i] = (WORD)((rgb[0] >> 3) << 11 | (rgb[1] >> 2) << 5 | (rgb[2] >> 3));
}

DWORD WINAPI ss_buffer_palette(void *p, const BYTE *rgb, DWORD n)
{
    movie_buffer *b = p;
    if (!b || !rgb) return 0;
    UNUSED(n);
    b->colours = 256;
    memcpy(b->palette, rgb, sizeof b->palette);
    ss_palette565(b->rgb, rgb);
    return b->colours;
}

DWORD WINAPI ss_buffer_blit(void *p, HDC dc, int x, int y, int sx, int sy, int w, int h)
{
    movie_buffer *b = p;
    if (!b || sx < 0 || sy < 0 || sx >= (int)b->width || sy >= (int)b->height) return 0;
    w = min(w, (int)b->width - sx);
    h = min(h, (int)b->height - sy);
    if (w <= 0 || h <= 0) return 0;
    ss_video_copy(dc, b->pixels + b->pitch * sy + sx, b->rgb, b->pitch, x, y, w, h);
    return 1;
}
