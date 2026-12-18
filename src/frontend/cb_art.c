/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The launcher's pictures (cb_art.h, doc/frontend.md).
 *   Cover: setup95.exe, resource 111, type "DIB" (a whole BMP file) or HorrorLand's "ZDIB" (the same, packed).
 *   Icon: the .ico beside the game, or the exe's own; by size and colour depth, as the files also hold 1-bit ones.
 *   Wallpaper: HorrorLand, the Full Moon Cafe street (scene wv180); Chaos Island, the palms in intro.smk, its lines
 *   closed up, blurred, and darkened; Mutant, the castle at the end of 1.SMK, lightened. */
#include "cb_art.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/cb_fsh2.h"
#include "../core/cb_gsf.h"
#include "../core/ffmpeg/cb_smk.h"

#define CI_FRAME 860
#define MU_FRAME 4000

cb_image *cb_image_new(int w, int h)
{
    cb_image *i = w > 0 && h > 0 && w < 16384 && h < 16384 ? calloc(1, sizeof *i) : NULL;
    if (!i) return NULL;
    i->w = w; i->h = h;
    i->px = calloc((size_t)w * h, 4);
    if (!i->px) { free(i); return NULL; }
    return i;
}

void cb_image_free(cb_image *i) { if (i) { free(i->px); free(i); } }

/* one row or column of N pixels, STEP apart, to M */
static void scale_line(const float *s, int n, float *d, int m, int smooth)
{
    double k = (double)n / m;
    for (int i = 0; i < m; i++) {
        float a[4] = {0};
        double lo = i * k, hi = (i + 1) * k, sum = 0;
        if (smooth && k < 1) {
            double c = (i + .5) * k - .5;
            int j = (int)floor(c);
            double t = c - j;
            for (int e = 0; e < 2; e++) {
                int q = j + e < 0 ? 0 : j + e >= n ? n - 1 : j + e;
                for (int p = 0; p < 4; p++) a[p] += (float)((e ? t : 1 - t) * s[q * 4 + p]);
            }
            sum = 1;
        } else
            for (int j = (int)lo; j < n && j < hi; j++) {
                double c = (hi < j + 1 ? hi : j + 1) - (lo > j ? lo : j);
                if (c <= 0) continue;
                sum += c;
                for (int p = 0; p < 4; p++) a[p] += (float)(c * s[j * 4 + p]);
            }
        for (int p = 0; p < 4; p++) d[i * 4 + p] = (float)(a[p] / sum);
    }
}

cb_image *cb_image_scale(const cb_image *s, int w, int h, int smooth)
{
    cb_image *d = s ? cb_image_new(w, h) : NULL;
    float *mid = d ? malloc((size_t)w * s->h * 16) : NULL, *a = malloc((size_t)((s ? max(s->w, s->h) : 1)) * 16),
          *b = malloc((size_t)max(h, 1) * 16);
    if (!mid || !a || !b) { cb_image_free(d); free(mid); free(a); free(b); return NULL; }
    for (int y = 0; y < s->h; y++) {                    /* colours weighted by alpha, or an icon's edge goes dark */
        for (int x = 0; x < s->w; x++) {
            unsigned p = s->px[y * s->w + x];
            float al = (p >> 24) / 255.f;
            a[x * 4] = (p >> 16 & 255) * al; a[x * 4 + 1] = (p >> 8 & 255) * al; a[x * 4 + 2] = (p & 255) * al; a[x * 4 + 3] = al;
        }
        scale_line(a, s->w, mid + (size_t)y * w * 4, w, smooth);
    }
    for (int x = 0; x < w; x++) {
        for (int y = 0; y < s->h; y++) memcpy(a + y * 4, mid + ((size_t)y * w + x) * 4, 16);
        scale_line(a, s->h, b, h, smooth);
        for (int y = 0; y < h; y++) {
            const float *q = b + y * 4;
            float al = q[3] > 0 ? q[3] : 1;
            unsigned c[3];
            for (int p = 0; p < 3; p++) { float v = q[p] / al + .5f; c[p] = v > 255 ? 255 : (unsigned)v; }
            d->px[y * w + x] = (unsigned)(q[3] * 255 + .5f) << 24 | c[0] << 16 | c[1] << 8 | c[2];
        }
    }
    free(mid); free(a); free(b);
    return d;
}

/* --- bitmaps and icons --------------------------------------------------------------------------------------- */

static unsigned rd16(const u8 *p) { return p[0] | p[1] << 8; }
static unsigned rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

/* an uncompressed 1, 4, 8, or 24-bit DIB (header on); BITS = where its pixels start; icon = an icon's: half the height
 * is the mask, after the picture */
static cb_image *dib(const u8 *d, size_t n, size_t bits, int icon)
{
    if (n < 40 || rd32(d) < 40 || rd32(d) > n || rd32(d + 16)) return NULL;
    int w = (int)rd32(d + 4), h = (int)rd32(d + 8) / (icon ? 2 : 1), bpp = (int)rd16(d + 14);
    unsigned used = rd32(d + 32);
    const u8 *pal = d + rd32(d);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24)) return NULL;
    if (bpp > 8) used = 0;
    else if (!used || used > 1u << bpp) used = 1u << bpp;
    if (!bits) bits = rd32(d) + used * 4;
    size_t row = ((size_t)w * bpp + 31) / 32 * 4, mrow = ((size_t)w + 31) / 32 * 4;
    if (bits > n || rd32(d) + used * 4 > n || row * h + (icon ? mrow * h : 0) > n - bits) return NULL;
    cb_image *i = cb_image_new(w, h);
    for (int y = 0; i && y < h; y++) {
        const u8 *r = d + bits + row * (h - 1 - y), *m = d + bits + row * h + mrow * (h - 1 - y);
        for (int x = 0; x < w; x++) {
            unsigned c = 0, k = bpp == 8 ? r[x] : bpp == 4 ? r[x / 2] >> (x & 1 ? 0 : 4) & 15 : r[x / 8] >> (7 - (x & 7)) & 1;
            if (bpp == 24) c = r[x * 3] | r[x * 3 + 1] << 8 | r[x * 3 + 2] << 16;
            else if (k < used) c = rd32(pal + k * 4) & 0xFFFFFF;
            i->px[y * w + x] = icon && m[x / 8] >> (7 - (x & 7)) & 1 ? 0 : 0xFF000000 | c;
        }
    }
    return i;
}

static u8 *whole_file(const wchar_t *path, size_t *n)
{
    FILE *f = _wfopen(path, L"rb");
    u8 *b = NULL;
    if (!f) return NULL;
    _fseeki64(f, 0, SEEK_END);
    long long k = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    if (k > 0 && k < 1ll << 30 && (b = malloc((size_t)k)) != NULL && fread(b, 1, (size_t)k, f) != (size_t)k) { free(b); b = NULL; }
    fclose(f);
    *n = (size_t)k;
    return b;
}

/* "ZDIB": 28-byte header (unpacked size at +20), then 4096-byte blocks, each u32 packed size + LZSS */
static u8 *unzdib(const u8 *d, size_t n, size_t *size)
{
    size_t want = n > 28 ? rd32(d + 20) : 0, o = 28, at = 0;
    u8 *out = want && want < 1 << 24 ? malloc(want) : NULL;
    while (out && at < want) {
        if (o + 4 > n) break;
        size_t end = o + 4 + rd32(d + o), stop = min(at + 4096, want);
        o += 4;
        while (at < stop && o < n) {
            unsigned c = d[o++];
            for (int b = 0; b < 8 && at < stop; b++)
                if (c >> b & 1) {
                    if (o + 2 > n) { o = n; break; }
                    unsigned w = rd16(d + o), back = (w & 0xFFF) + 1, len = (w >> 12) + 3;
                    o += 2;
                    if (back > at) { o = n; break; }
                    for (; len && at < want; len--, at++) out[at] = out[at - back];
                } else if (o < n) out[at++] = d[o++];
        }
        if (at < stop) break;
        o = end;
    }
    if (out && at < want) { free(out); out = NULL; }
    *size = want;
    return out;
}

static const u8 *resource(HMODULE m, const wchar_t *type, const wchar_t *name, DWORD *n)
{
    HRSRC r = FindResourceW(m, name, type);
    HGLOBAL g = r ? LoadResource(m, r) : NULL;
    *n = r ? SizeofResource(m, r) : 0;
    return g ? LockResource(g) : NULL;
}

static HMODULE data_file(const wchar_t *gdir, const wchar_t *name)
{
    wchar_t p[CB_PATH];
    _snwprintf(p, CB_PATH, L"%ls\\%ls", gdir, name);
    p[CB_PATH - 1] = 0;
    return LoadLibraryExW(p, NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
}

cb_image *cb_art_cover(int g, const wchar_t *gdir)
{
    HMODULE m = data_file(gdir, L"setup95.exe");
    DWORD n;
    cb_image *i = NULL;
    if (!m) return NULL;
    const u8 *d = resource(m, g == CB_HL ? L"ZDIB" : L"DIB", MAKEINTRESOURCEW(111), &n);
    size_t size = n;
    u8 *un = d && g == CB_HL ? unzdib(d, n, &size) : NULL;
    if (un) d = un;
    else if (g == CB_HL) d = NULL;
    if (d && size > 54 && d[0] == 'B' && d[1] == 'M' && rd32(d + 10) > 14) i = dib(d + 14, size - 14, rd32(d + 10) - 14, 0);
    free(un);
    FreeLibrary(m);
    return i;
}

/* the icon we want of those listed; e points at 16-byte (.ico) or 14-byte (exe) entries; -1 = none */
static int choose(const u8 *e, int n, int step, int size)
{
    int best = -1, score = 0;
    for (int i = 0; i < n; i++, e += step) {
        int colours = e[2] ? e[2] : 256, s = e[0] == size && e[1] == size && colours >= 16 ? colours : 0;
        if (s > score) { score = s; best = i; }
    }
    return best;
}

cb_image *cb_art_icon(int g, const wchar_t *gdir, int big)
{
    /* the 48 x 48 in Chaos Island's files is another game's cartoon animal, so its size is fixed here */
    static const struct { const wchar_t *ico, *exe, *id; int big; } A[CB_NGAMES] = {
        {L"setup\\hland.ico", L"setup95.exe", MAKEINTRESOURCEW(102), 48},
        {L"setup\\lwk.ico", L"setup\\CIsland.exe", MAKEINTRESOURCEW(102), 32},
        {L"SETUP\\GOOSE2.ICO", L"SETUP\\goose2.exe", L"GOOSE2_ICON", 32}};
    wchar_t p[CB_PATH];
    size_t n;
    cb_image *i = NULL;
    int size = big ? A[g].big : 16, k;
    _snwprintf(p, CB_PATH, L"%ls\\%ls", gdir, A[g].ico);
    p[CB_PATH - 1] = 0;
    u8 *d = whole_file(p, &n);
    if (d && n > 6 && n >= 6 + 16u * rd16(d + 4) && (k = choose(d + 6, rd16(d + 4), 16, size)) >= 0) {
        unsigned len = rd32(d + 6 + 16 * k + 8), at = rd32(d + 6 + 16 * k + 12);
        if (at < n && len <= n - at) i = dib(d + at, len, 0, 1);
    }
    free(d);
    HMODULE m = i ? NULL : data_file(gdir, A[g].exe);
    if (m) {
        DWORD gn, in;
        const u8 *grp = resource(m, MAKEINTRESOURCEW(14), A[g].id, &gn);
        if (grp && gn >= 6 + 14u * rd16(grp + 4) && (k = choose(grp + 6, rd16(grp + 4), 14, size)) >= 0) {
            const u8 *c = resource(m, MAKEINTRESOURCEW(3), MAKEINTRESOURCEW(rd16(grp + 6 + 14 * k + 12)), &in);
            if (c) i = dib(c, in, 0, 1);
        }
        FreeLibrary(m);
    }
    if (!i && !big) { cb_image *b = cb_art_icon(g, gdir, 1); i = cb_image_scale(b, 16, 16, 0); cb_image_free(b); }
    return i;
}

/* --- wallpapers ---------------------------------------------------------------------------------------------- */

static int utf8(const wchar_t *w, char *out, int n) { return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL) > 0; }

/* NAME out of disk1.cfs or disk2.cfs (fopen takes UTF-8: the launcher sets that locale) */
static u8 *from_archives(const wchar_t *gdir, const char *name, size_t *n)
{
    for (int k = 1; k <= 2; k++) {
        wchar_t p[CB_PATH];
        char q[CB_PATH * 3];
        cb_fsh2 a;
        _snwprintf(p, CB_PATH, L"%ls\\data\\disk%d.cfs", gdir, k);
        p[CB_PATH - 1] = 0;
        if (!utf8(p, q, sizeof q) || cb_fsh2_open(&a, q)) continue;
        const cb_fsh2_entry *e = cb_fsh2_find(&a, name);
        u8 *d = e ? cb_fsh2_read(&a, e, n) : NULL;
        cb_fsh2_close(&a);
        if (d) return d;
    }
    return NULL;
}

/* fill W x H with S, cutting what's over; CX = how far across the cut is taken from (0 left, 1 right) */
static cb_image *cover(const cb_image *s, int w, int h, double cx)
{
    double k = s ? max((double)w / s->w, (double)h / s->h) : 1;
    cb_image *b = s ? cb_image_scale(s, max(w, (int)(s->w * k + .5)), max(h, (int)(s->h * k + .5)), 1) : NULL, *d = b ? cb_image_new(w, h) : NULL;
    for (int y = 0, x0 = d ? (int)((b->w - w) * cx) : 0, y0 = d ? (b->h - h) / 2 : 0; d && y < h; y++)
        memcpy(d->px + (size_t)y * w, b->px + (size_t)(y + y0) * b->w + x0, (size_t)w * 4);
    cb_image_free(b);
    return d;
}

static void blur(cb_image *i, int r)                    /* box, twice each way: near enough a Gaussian */
{
    int big = max(i->w, i->h);
    unsigned *t = malloc((size_t)big * 4);
    for (int pass = 0; t && pass < 4; pass++) {
        int across = pass & 1, n = across ? i->w : i->h, m = across ? i->h : i->w, st = across ? 1 : i->w;
        for (int l = 0; l < m; l++) {
            unsigned *p = i->px + (size_t)l * (across ? i->w : 1);
            for (int k = 0; k < n; k++) {
                unsigned c[3] = {0}, cnt = 0;
                for (int q = max(0, k - r); q <= min(n - 1, k + r); q++, cnt++) {
                    unsigned v = p[(size_t)q * st];
                    c[0] += v >> 16 & 255; c[1] += v >> 8 & 255; c[2] += v & 255;
                }
                t[k] = 0xFF000000 | c[0] / cnt << 16 | c[1] / cnt << 8 | c[2] / cnt;
            }
            for (int k = 0; k < n; k++) p[(size_t)k * st] = t[k];
        }
    }
    free(t);
}

static cb_image *smk_frame(u8 *d, size_t n, int frame)
{
    cb_smk *v = d ? cb_smk_open(d, n) : NULL;
    cb_image *i = NULL;
    int ok = v != NULL, stride;
    for (int k = 0; ok && k <= frame && k < (int)v->frames; k++) ok = cb_smk_next(v) >= 0;
    if (ok && (i = cb_image_new((int)v->width, (int)v->height)) != NULL) {
        const uint8_t *px = cb_smk_pixels(v, &stride);
        const uint32_t *pal = cb_smk_palette(v);
        for (int y = 0; y < i->h; y++) for (int x = 0; x < i->w; x++) i->px[y * i->w + x] = 0xFF000000 | pal[px[y * stride + x]];
    }
    if (v) cb_smk_close(v);
    return i;
}

static cb_image *make_wall(int g, const wchar_t *gdir)
{
    size_t n;
    cb_image *s = NULL, *d = NULL;
    if (g == CB_HL) {
        u8 *f = from_archives(gdir, "wv180.gsf", &n);
        cb_gsf gs;
        if (!f) return NULL;
        memset(&gs, 0, sizeof gs);
        if (!cb_gsf_load(&gs, f, n)) {
            const cb_obj *sc = cb_gsf_scene(&gs);
            if (sc && sc->pixels && (s = cb_image_new((int)sc->w, (int)sc->h)) != NULL)
                for (u32 k = 0; k < sc->w * sc->h; k++) {
                    const u8 *c = sc->palette + sc->pixels[k] * 3;
                    s->px[k] = 0xFF000000 | c[0] << 16 | c[1] << 8 | c[2];
                }
        }
        cb_gsf_free(&gs);
        d = cover(s, 800, 600, .78);
    } else if (g == CB_CI) {
        u8 *f = from_archives(gdir, "intro.smk", &n);
        cb_image *a = smk_frame(f, n, CI_FRAME);
        free(f);
        if (a) {                                        /* each line was shown twice; the picture is rows 33-206 of 240 */
            int top = a->h * 33 / 240, rows = a->h * 174 / 240;
            cb_image *c = cb_image_new(a->w, rows);
            if (c) memcpy(c->px, a->px + (size_t)top * a->w, (size_t)rows * a->w * 4);
            s = cb_image_scale(c, a->w, rows * 2, 1);
            cb_image_free(c);
        }
        cb_image_free(a);
        d = cover(s, 800, 600, .5);
        if (d) {
            blur(d, 2);
            for (int k = 0; k < 800 * 600; k++) {
                unsigned p = d->px[k];
                d->px[k] = 0xFF000000 | (p >> 16 & 255) * 11 / 20 << 16 | (p >> 8 & 255) * 11 / 20 << 8 | (p & 255) * 11 / 20;
            }
        }
    } else {
        wchar_t p[CB_PATH];
        _snwprintf(p, CB_PATH, L"%ls\\DATA\\1.SMK", gdir);
        p[CB_PATH - 1] = 0;
        u8 *f = whole_file(p, &n);
        s = smk_frame(f, n, MU_FRAME);
        free(f);
        d = cover(s, 800, 600, .5);
        for (int k = 0; d && k < 800 * 600; k++) {      /* a night scene, and mostly behind the window: lighter */
            unsigned c = d->px[k], o = 0xFF000000;
            for (int b = 0; b < 24; b += 8) { unsigned v = (c >> b & 255) * 8 / 5; o |= min(v, 255) << b; }
            d->px[k] = o;
        }
    }
    cb_image_free(s);
    return d;
}

cb_image *cb_art_wall(int g, const wchar_t *gdir)
{
    wchar_t p[CB_PATH];
    size_t n;
    _snwprintf(p, CB_PATH, L"%ls\\wallpaper.bmp", gdir);
    p[CB_PATH - 1] = 0;
    u8 *d = whole_file(p, &n);
    cb_image *i = d && n > 54 && d[0] == 'B' ? dib(d + 14, n - 14, 40, 0) : NULL;
    free(d);
    if (i || (i = make_wall(g, gdir)) == NULL) return i;
    FILE *f = _wfopen(p, L"wb");
    if (f) {
        size_t row = ((size_t)i->w * 3 + 3) / 4 * 4;
        struct { BITMAPFILEHEADER f; BITMAPINFOHEADER b; } h;       /* packed to 2 by windows.h: 14 + 40 */
        u8 *r = calloc(row, 1);
        memset(&h, 0, sizeof h);
        h.f.bfType = 0x4D42; h.f.bfOffBits = 54; h.f.bfSize = (DWORD)(54 + row * i->h);
        h.b.biSize = 40; h.b.biWidth = i->w; h.b.biHeight = i->h; h.b.biPlanes = 1; h.b.biBitCount = 24;
        fwrite(&h.f, 14, 1, f);
        fwrite(&h.b, 40, 1, f);
        for (int y = i->h - 1; r && y >= 0; y--) {
            for (int x = 0; x < i->w; x++) { unsigned c = i->px[y * i->w + x]; r[x * 3] = (u8)c; r[x * 3 + 1] = (u8)(c >> 8); r[x * 3 + 2] = (u8)(c >> 16); }
            fwrite(r, row, 1, f);
        }
        int bad = !r || ferror(f);
        free(r);
        if (fclose(f) || bad) DeleteFileW(p);
    }
    return i;
}
