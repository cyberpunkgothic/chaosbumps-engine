/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* gdi32, as far as the games use it: pictures in memory (DIB sections), filling and copying, text, and putting the finished
 * picture in the window.  Text is Chaos Island's, always "Courier New"; Liberation Mono is made to the same widths, and the
 * lines are as high as Windows makes them.  It's drawn without smoothing, as these are 256-colour pictures. */
#include "emu.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#pragma clang diagnostic pop

static const unsigned char MONO[] = {
#embed "LiberationMono-Regular.ttf"
};
static const unsigned char MONO_BOLD[] = {
#embed "LiberationMono-Bold.ttf"
};

enum { O_DC = 1, O_BITMAP, O_BRUSH, O_FONT, O_PALETTE };
static const u32 LOW[10] = {0, 0x80, 0x8000, 0x8080, 0x800000, 0x800080, 0x808000, 0xC0C0C0, 0xC0DCC0, 0xF0CAA6},  /* Windows' own colours */
                 HIGH[10] = {0xF0FBFF, 0xA4A0A0, 0x808080, 0xFF, 0xFF00, 0xFFFF, 0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF};

typedef struct {
    int type;
    int w, h, up, bpp, pitch, rgb565;                           /* bitmap; up: the bottom row is first */
    u32 bits, quad[256];                                /* quad: 0x00RRGGBB */
    u32 color;                                          /* brush: 0x00BBGGRR, as Windows has it */
    int height, weight;                                   /* font */
    u32 window, bitmap, font, brush, palette, text, back, opaque;    /* DC */
} gobj;
static u32 swap(u32 v) { return (v & 0xFF) << 16 | (v & 0xFF00) | (v >> 16 & 0xFF); }
#define NOBJ 4096
static gobj *g_o[NOBJ];
#define OBJ_AT 0x40000u
enum { STOCK_BRUSH = 1, STOCK_BLACK = 5, STOCK_FONT = 16, STOCK_WINDC = 20 };

static u32 obj_new(int type, gobj **o)
{
    for (u32 k = 32; k < NOBJ; k++) if (!g_o[k]) { g_o[k] = *o = calloc(1, sizeof(gobj)); (*o)->type = type; return OBJ_AT + 4 * k; }
    emu_fatal(NULL, "out of drawing objects");
}
static gobj *obj_of(u32 h, int type) { u32 k = (h - OBJ_AT) / 4; gobj *o = h >= OBJ_AT && k < NOBJ ? g_o[k] : NULL; return o && (!type || o->type == type) ? o : NULL; }
static u32 stock(int k, int type, u32 color, gobj **out)
{
    if (!g_o[k]) {
        g_o[k] = calloc(1, sizeof(gobj)); g_o[k]->type = type; g_o[k]->color = color; g_o[k]->height = -13;
        for (int j = 0; j < 10; j++) { g_o[k]->quad[j] = LOW[j]; g_o[k]->quad[j + 10] = HIGH[j]; }      /* (the palette's) */
    }
    *out = g_o[k];
    return OBJ_AT + 4 * (u32)k;
}

API(gdi32, GetStockObject, 1)
{
    static const u32 B[6] = {0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0, 0xFFFFFFFF};
    gobj *o;
    if (a[0] < 6) return stock(1 + (int)a[0], O_BRUSH, B[a[0]], &o);
    if (a[0] >= 10 && a[0] <= 17 && a[0] != 15) return stock(STOCK_FONT, O_FONT, 0, &o);
    return stock(8, O_PALETTE, 0, &o);
}

static u32 new_dc(u32 window)
{
    gobj *o, *x;
    u32 h = obj_new(O_DC, &o);
    o->window = window;
    o->font = stock(STOCK_FONT, O_FONT, 0, &x);
    o->palette = stock(8, O_PALETTE, 0, &x);
    o->brush = stock(1, O_BRUSH, 0xFFFFFF, &x);
    o->back = 0xFFFFFF; o->opaque = 1;
    return h;
}
API(gdi32, CreateCompatibleDC, 1) { return new_dc(0); }
API(gdi32, DeleteDC, 1) { gobj *o = obj_of(a[0], O_DC); if (!o) return 0; g_o[(a[0] - OBJ_AT) / 4] = NULL; free(o); return 1; }
API(user32, GetDC, 1) { return new_dc(a[0] ? a[0] : 1); }
API(user32, ReleaseDC, 2) { return f_DeleteDC(c, a + 1); }
API(gdi32, DeleteObject, 1)
{
    gobj *o = obj_of(a[0], 0);
    if (!o || o->type == O_DC || (a[0] - OBJ_AT) / 4 < 32) return 0;
    if (o->type == O_BITMAP) mem_free(o->bits);
    g_o[(a[0] - OBJ_AT) / 4] = NULL;
    free(o);
    return 1;
}
API(gdi32, SelectObject, 2)
{
    gobj *d = obj_of(a[0], O_DC), *o = obj_of(a[1], 0);
    if (!d || !o) return 0;
    u32 *s = o->type == O_BITMAP ? &d->bitmap : o->type == O_FONT ? &d->font : o->type == O_BRUSH ? &d->brush : NULL, old;
    if (!s) return 0;
    old = *s;
    *s = a[1];
    if (!old && o->type == O_BITMAP) old = OBJ_AT + 4 * 30;     /* the one-pixel picture a new DC has on Windows */
    return old;
}

/* --- pictures ------------------------------------------------------------------------------------------------------------- */

/* The Soldiers host requests BI_BITFIELDS with six green bits. BI_RGB at
 * 16 bpp has five bits per channel, including in the older hosts. */
static int is565(const u32 *i)
{
    return i[3] >> 16 == 16 && i[4] == 3 && i[10] == 0xF800 && i[11] == 0x07E0 && i[12] == 0x001F;
}
static u32 unpack16(u32 v, int rgb565)
{
    if (!rgb565) return (v & 0x7C00) << 9 | (v & 0x3E0) << 6 | (v & 31) << 3;
    u32 r = v >> 11, g = v >> 5 & 63, b = v & 31;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

API(gdi32, CreateDIBSection, 6)
{
    const u32 *i = GP(a[1]);
    int w = (int)i[1], h = (int)i[2], bpp = (int)(i[3] >> 16);
    gobj *o, *d = obj_of(a[0], O_DC), *pal = d ? obj_of(d->palette, O_PALETTE) : NULL;
    if (w <= 0 || !h) return 0;
    u32 r = obj_new(O_BITMAP, &o);
    o->w = w; o->up = h > 0; o->h = abs(h); o->bpp = bpp; o->pitch = (w * bpp + 31) / 32 * 4;
    o->rgb565 = is565(i);
    o->bits = mem_map(0, (u32)(o->pitch * o->h), 1);
    if (!o->bits) return 0;
    int n = bpp <= 8 ? i[8] ? (int)i[8] : 1 << bpp : 0;
    for (int k = 0; k < n && k < 256; k++) o->quad[k] = !a[2] ? i[10 + k] & 0xFFFFFF : pal ? swap(pal->quad[((const u16_u *)&i[10])[k] & 255]) : 0;  /* or by the DC's palette */
    put32(a[3], o->bits);
    return r;
}
API(gdi32, SetDIBColorTable, 4)
{
    gobj *d = obj_of(a[0], O_DC), *b = d ? obj_of(d->bitmap, O_BITMAP) : NULL;
    if (!b) return 0;
    for (u32 k = 0; k < a[2] && a[1] + k < 256; k++) b->quad[a[1] + k] = G32(a[3] + 4 * k) & 0xFFFFFF;
    return a[2];
}
API(gdi32, GetObjectA, 3)
{
    gobj *o = obj_of(a[0], O_BITMAP);
    u32 b[21] = {0};
    if (!o) return 0;
    b[1] = (u32)o->w; b[2] = (u32)o->h; b[3] = (u32)o->pitch; b[4] = 1 | (u32)o->bpp << 16; b[5] = o->bits;
    b[6] = 40; b[7] = (u32)o->w; b[8] = (u32)(o->up ? o->h : -o->h); b[9] = 1 | (u32)o->bpp << 16; b[11] = (u32)(o->pitch * o->h);
    if (o->rgb565) { b[10] = 3; b[16] = 0xF800; b[17] = 0x07E0; b[18] = 0x001F; }
    u32 n = a[1] < 84 ? a[1] < 24 ? a[1] : 24 : 84;
    memcpy(GP(a[2]), b, n);
    return n;
}

static u8 *row(const gobj *b, int y) { return GP(b->bits + (u32)(b->pitch * (b->up ? b->h - 1 - y : y))); }

static u32 pixel_for(const gobj *b, u32 color)          /* a COLORREF as this picture stores it */
{
    if (b->bpp > 8) return swap(color);
    if (color >> 24 == 1) return color & 0xFF;          /* PALETTEINDEX */
    u32 best = 0, at = 0xFFFFFFFF;
    for (u32 k = 0; k < 256; k++) {
        int dr = (int)(b->quad[k] >> 16 & 255) - (int)(color & 255), dg = (int)(b->quad[k] >> 8 & 255) - (int)(color >> 8 & 255), db = (int)(b->quad[k] & 255) - (int)(color >> 16 & 255);
        u32 d = (u32)(dr * dr + dg * dg + db * db);
        if (d < at) { at = d; best = k; }
    }
    return best;
}
static void dot(const gobj *b, int x, int y, u32 v)
{
    if (x < 0 || y < 0 || x >= b->w || y >= b->h) return;
    u8 *p = row(b, y) + x * b->bpp / 8;
    if (b->bpp == 8) *p = (u8)v;
    else if (b->rgb565) *(u16_u *)p = (u16)((v >> 8 & 0xF800) | (v >> 5 & 0x7E0) | (v >> 3 & 31));
    else if (b->bpp == 16) *(u16_u *)p = (u16)((v >> 9 & 0x7C00) | (v >> 6 & 0x3E0) | (v >> 3 & 31));
    else { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); }
}
static void fill(const gobj *b, int x0, int y0, int x1, int y1, u32 color)
{
    u32 v = pixel_for(b, color);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > b->w) x1 = b->w;
    for (int y = y0; y < y1 && y < b->h; y++) for (int x = x0; x < x1; x++) dot(b, x, y, v);
}
static gobj *target(u32 dc, gobj **d) { *d = obj_of(dc, O_DC); return *d ? obj_of((*d)->bitmap, O_BITMAP) : NULL; }

API(user32, FillRect, 3)
{
    gobj *d, *b = target(a[0], &d), *q = obj_of(a[2], O_BRUSH);
    i32 *r = GP(a[1]);
    if (b && q && q->color != 0xFFFFFFFF) fill(b, r[0], r[1], r[2], r[3], q->color);
    return 1;                                           /* (in the window: black round the picture, which it is anyway) */
}
API(gdi32, CreateSolidBrush, 1) { gobj *o; u32 h = obj_new(O_BRUSH, &o); o->color = a[0]; return h; }

static u32 color_at(const gobj *b, int x, int y)
{
    const u8 *p = row(b, y) + x * b->bpp / 8;
    if (b->bpp == 8) return b->quad[*p];
    if (b->bpp == 16) return unpack16(*(const u16_u *)p, b->rgb565);
    return (u32)(p[0] | p[1] << 8 | p[2] << 16);
}
API(gdi32, BitBlt, 9)
{
    gobj *d, *s, *to = target(a[0], &d), *from = target(a[5], &s);
    int x = (int)a[1], y = (int)a[2], w = (int)a[3], h = (int)a[4], sx = (int)a[6], sy = (int)a[7];
    if (!to || !from) return 1;
    int same = to->bpp == from->bpp && (to->bpp != 8 || !memcmp(to->quad, from->quad, sizeof to->quad));
    for (int k = 0; k < h; k++) {
        if (y + k < 0 || y + k >= to->h || sy + k < 0 || sy + k >= from->h) continue;
        for (int j = 0; j < w; j++) {
            if (x + j < 0 || x + j >= to->w || sx + j < 0 || sx + j >= from->w) continue;
            if (same && to->bpp == 8) row(to, y + k)[x + j] = row(from, sy + k)[sx + j];
            else dot(to, x + j, y + k, pixel_for(to, swap(color_at(from, sx + j, sy + k))));
        }
    }
    return 1;
}

/* the finished picture, from the hosts' presenter */
API(gdi32, StretchDIBits, 13)
{
    gobj *d = obj_of(a[0], O_DC);
    const u32 *i = GP(a[10]);
    int sw = (int)a[7], sh = (int)a[8], pitch = ((int)i[1] * (int)(i[3] >> 16) + 31) / 32 * 4, full = abs((int)i[2]);
    static u32 *rgb;                                    /* (one thread at a time is in here) */
    static int room;
    int rgb565 = is565(i);
    if (!d || !d->window || (i[3] >> 16 != 8 && !rgb565) || sw <= 0 || sh <= 0 ||
        sw > (int)i[1] || a[5] > i[1] - (u32)sw || sh > full || a[6] > (u32)(full - sh)) return 0;
    if (sw * sh > room) { free(rgb); rgb = malloc((size_t)(room = sw * sh) * 4); }
    for (int y = 0; y < sh; y++) {
        const u8 *p = GP(a[9] + (u32)(pitch * ((i32)i[2] < 0 ? (int)a[6] + y : full - 1 - y - (int)a[6])) + a[5] * (rgb565 ? 2 : 1));
        if (rgb565) {
            for (int x = 0; x < sw; x++) rgb[y * sw + x] = unpack16(((const u16_u *)p)[x], 1);
        } else {
            for (int x = 0; x < sw; x++) rgb[y * sw + x] = i[10 + p[x]] & 0xFFFFFF;
        }
    }
    frame_put(d->window, rgb, sw, sh, (int)a[1], (int)a[2], (int)a[3], (int)a[4]);
    return a[8];
}
NOTHING(gdi32, SetStretchBltMode, 2, 3)
NOTHING(gdi32, GdiFlush, 0, 1)

/* --- palettes: the games set DirectDraw's, which is what counts ------------------------------------------------------------------ */

API(gdi32, CreatePalette, 1) { gobj *o; u32 h = obj_new(O_PALETTE, &o), n = G16(a[0] + 2); for (u32 k = 0; k < n && k < 256; k++) o->quad[k] = G32(a[0] + 4 + 4 * k); return h; }
API(gdi32, GetPaletteEntries, 4)
{
    gobj *o = obj_of(a[0], O_PALETTE);
    if (!o) return 0;
    if (!a[3]) return 256;
    for (u32 k = 0; k < a[2] && a[1] + k < 256; k++) G32(a[3] + 4 * k) = o->quad[a[1] + k];
    return a[2];
}
API(gdi32, AnimatePalette, 4) { gobj *o = obj_of(a[0], O_PALETTE); if (!o) return 0; for (u32 k = 0; k < a[2] && a[1] + k < 256; k++) o->quad[a[1] + k] = G32(a[3] + 4 * k); return 1; }
API(gdi32, GetSystemPaletteEntries, 4)                  /* Windows' own 20 colours at the ends, the rest black */
{
    if (a[3]) for (u32 k = 0; k < a[2]; k++) { u32 j = a[1] + k; G32(a[3] + 4 * k) = j < 10 ? LOW[j] : j >= 246 && j < 256 ? HIGH[j - 246] : 0; }
    return a[3] ? a[2] : 256;
}
NOTHING(gdi32, SetSystemPaletteUse, 2, 1)
API(gdi32, SelectPalette, 3) { gobj *d = obj_of(a[0], O_DC); if (!d || !obj_of(a[1], O_PALETTE)) return 0; u32 old = d->palette; d->palette = a[1]; return old; }
NOTHING(gdi32, RealizePalette, 1, 0)
NOTHING(gdi32, SetMapMode, 2, 1)

/* --- text ---------------------------------------------------------------------------------------------------------------------------- */

API(gdi32, CreateFontA, 14) { gobj *o; u32 h = obj_new(O_FONT, &o); o->height = (int)a[0]; o->weight = (int)a[4]; return h; }
API(gdi32, SetTextColor, 2) { gobj *d = obj_of(a[0], O_DC); if (!d) return 0xFFFFFFFF; u32 old = d->text; d->text = a[1]; return old; }
API(gdi32, SetBkColor, 2) { gobj *d = obj_of(a[0], O_DC); if (!d) return 0xFFFFFFFF; u32 old = d->back; d->back = a[1]; return old; }
API(gdi32, SetBkMode, 2) { gobj *d = obj_of(a[0], O_DC); if (!d) return 0; u32 old = d->opaque ? 2 : 1; d->opaque = a[1] == 2; return old; }

typedef struct { stbtt_fontinfo *f; float scale; int up, down, wide, twice; } face;     /* twice: in between bold and not, drawn again a pixel on */
static face face_of(const gobj *d)
{
    static stbtt_fontinfo F[2];
    static int ready;
    if (!ready) { stbtt_InitFont(&F[0], MONO, 0); stbtt_InitFont(&F[1], MONO_BOLD, 0); ready = 1; }
    const gobj *o = obj_of(d->font, O_FONT);
    face r;
    int up, down, gap, adv, side, h = o ? o->height : -13;
    r.twice = o && o->weight > 550 && o->weight < 700;
    int bold = o && o->weight >= 700;
    r.f = &F[bold];
    stbtt_GetFontVMetrics(r.f, &up, &down, &gap);
    r.scale = h < 0 ? stbtt_ScaleForMappingEmToPixels(r.f, (float)-h) : (float)(h ? h : 16) / (float)(up - down);
    stbtt_GetCodepointHMetrics(r.f, 'x', &adv, &side);
    r.up = (int)(up * r.scale + 0.5f); r.down = (int)(-down * r.scale + 0.5f); r.wide = (int)(adv * r.scale + 0.5f);
    static const u8 UP[2][35] = {       /* Courier New's lines on Windows, from 6 pixels to 40 */
        {5, 6, 6, 9, 9, 11, 12, 12, 13, 13, 14, 15, 15, 16, 17, 17, 18, 19, 20, 22, 22, 23, 23, 24, 25, 25, 27, 27, 28, 29, 29, 29, 30, 31, 31},
        {5, 6, 8, 9, 10, 11, 12, 12, 12, 12, 13, 15, 16, 16, 17, 17, 18, 20, 20, 21, 22, 23, 23, 24, 25, 25, 26, 27, 27, 29, 30, 30, 32, 34, 34}},
        DOWN[2][35] = {{2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 7, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 10, 10, 10, 10, 11, 11},
        {2, 2, 3, 3, 3, 3, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 10, 10, 10, 11, 11, 11, 11, 12, 12}};
    if (h <= -6 && h >= -40) { r.up = UP[bold][-h - 6]; r.down = DOWN[bold][-h - 6]; }
    r.wide += r.twice;
    return r;
}

static void letters(gobj *d, gobj *b, const u8 *s, int n, int x, int y)     /* y: the top of the line */
{
    face f = face_of(d);
    u32 ink = pixel_for(b, d->text);
    if (d->opaque) fill(b, x, y, x + n * f.wide, y + f.up + f.down, d->back);
    for (int k = 0; k < n; k++, x += f.wide) {
        int x0, y0, x1, y1;
        stbtt_GetCodepointBitmapBox(f.f, s[k], f.scale, f.scale, &x0, &y0, &x1, &y1);
        int w = x1 - x0, h = y1 - y0;
        if (w <= 0 || h <= 0 || w > 200 || h > 200) continue;
        static u8 g[200 * 200];
        stbtt_MakeCodepointBitmap(f.f, g, w, h, w, f.scale, f.scale, s[k]);
        for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (g[j * w + i] >= 110) { dot(b, x + x0 + i, y + f.up + y0 + j, ink); if (f.twice) dot(b, x + x0 + i + 1, y + f.up + y0 + j, ink); }
    }
}

API(gdi32, GetTextMetricsA, 2)
{
    gobj *d = obj_of(a[0], O_DC);
    if (!d) return 0;
    face f = face_of(d);
    u32 *t = GP(a[1]);
    memset(t, 0, 56);
    t[0] = (u32)(f.up + f.down); t[1] = (u32)f.up; t[2] = (u32)f.down; t[5] = t[6] = (u32)f.wide; t[7] = 400; t[9] = t[10] = 96;
    return 1;
}
API(gdi32, ExtTextOutA, 8)
{
    gobj *d, *b = target(a[0], &d);
    if (b) letters(d, b, GP(a[5]), (int)a[6], (int)a[1], (int)a[2]);
    return 1;
}

enum { DT_CENTER = 1, DT_RIGHT = 2, DT_VCENTER = 4, DT_BOTTOM = 8, DT_WORDBREAK = 0x10, DT_SINGLE = 0x20, DT_CALC = 0x400 };
API(user32, DrawTextExA, 6)
{
    gobj *d, *b = target(a[0], &d);
    if (!d) return 0;
    face f = face_of(d);
    const u8 *s = GP(a[1]);
    int n = (int)a[2] < 0 ? (int)strlen(GP(a[1])) : (int)a[2], how = (int)a[4], line = f.up + f.down;
    i32 *r = GP(a[3]);
    int cols = (r[2] - r[0]) / (f.wide ? f.wide : 1), y = r[1], widest = 0, lines = 0, from[256], len[256];
    for (int i = 0; i <= n && lines < 256;) {           /* where each line starts and ends */
        int e = i, next;
        if (how & DT_SINGLE) e = next = n;
        else {
            while (e < n && s[e] != '\n' && s[e] != '\r') e++;
            next = e + (e < n && s[e] == '\r' && e + 1 < n && s[e + 1] == '\n' ? 2 : 1);
            if (how & DT_WORDBREAK && e - i > cols) {
                int k = i + (cols < 1 ? 1 : cols);
                while (k > i && s[k] != ' ') k--;
                if (k == i) { k = i; while (k < e && s[k] != ' ') k++; }        /* a word wider than the box stays whole */
                e = k;
                next = k < n && s[k] == ' ' ? k + 1 : k;
                while (next < n && s[next] == ' ') next++;
                if (next >= n) next = n + 1;
            }
        }
        from[lines] = i; len[lines] = e - i;
        if (e - i > widest) widest = e - i;
        lines++;
        if (next >= n && !(next == n && n && s[n - 1] == '\n')) break;
        i = next;
    }
    if (how & DT_CALC) { r[2] = r[0] + widest * f.wide; r[3] = r[1] + lines * line; return (u32)(lines * line); }
    if (how & DT_SINGLE) { if (how & DT_VCENTER) y += (r[3] - r[1] - line) / 2; else if (how & DT_BOTTOM) y = r[3] - line; }
    for (int k = 0; k < lines && b; k++, y += line) {
        int w = len[k] * f.wide, x = how & DT_CENTER ? r[0] + (r[2] - r[0] - w) / 2 : how & DT_RIGHT ? r[2] - w : r[0];
        letters(d, b, s + from[k], len[k], x, y);
    }
    return (u32)(lines * line);
}

API(user32, DrawEdge, 4)                                /* all four sides, as the games ask; 1, 2: the outer line, 4, 8: the inner */
{
    static const u32 LIGHT = 0xFFFFFF, SOFT = 0xE3E3E3, DARK = 0xA0A0A0, BLACK = 0x696969;
    gobj *d, *b = target(a[0], &d);
    i32 *r = GP(a[1]), x0 = r[0], y0 = r[1], x1 = r[2], y1 = r[3];
    for (int in = 0; in < 2; in++) {
        u32 e = in ? a[2] >> 2 & 3 : a[2] & 3;
        if (!e) continue;
        u32 tl = e == 1 ? in ? LIGHT : SOFT : in ? BLACK : DARK, br = e == 1 ? in ? DARK : BLACK : in ? SOFT : LIGHT;
        if (b) {
            fill(b, x0, y0, x1 - 1, y0 + 1, tl); fill(b, x0, y0, x0 + 1, y1 - 1, tl);
            fill(b, x0, y1 - 1, x1, y1, br); fill(b, x1 - 1, y0, x1, y1, br);
        }
        x0++; y0++; x1--; y1--;
    }
    if (a[3] & 0x2000) { r[0] = x0; r[1] = y0; r[2] = x1; r[3] = y1; }
    return 1;
}
