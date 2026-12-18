/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The ChaosBumps player (SDL3).  Runs the game's scenes with their scripts and videos, over the game's own
 * archives, videos, and sound, with the mouse, clicks, the purse, the game's menus and saves, and the 3D mazes
 * (src/core/cb_maze.c, played at 15 fps as gb.exe did: the pointer's distance from the centre steers, or the
 * arrow keys; Space or the left button presses switches and exit signs; Escape or End leaves).
 *
 *   chaosbumps DATADIR [SCENE.gsf|VIDEO.gvd [SCROLL]]
 *
 * DATADIR holds the game's disk1.cfs / disk2.cfs (the CD's DATA folder); without a scene the game starts at
 * entry.gsf (the intro).  Keys: Space skips a video (where the game allows it), the pointer at a screen edge
 * (or Left / Right) pans, PageUp / PageDown go to the previous / next scene, F9 switches between full colour
 * and the original's 256-colour look for videos, F11 or Alt+Enter toggle full screen, Escape (or End) opens
 * the options menu (save, load, restart, score, about, quit); other keys go to the game as gb.exe's did.
 * Saves are GAME0-5.reg files in SDL's pref path (%APPDATA%\ChaosBumps\HorrorLand\), or --saves DIR.  The
 * scenes run at a fixed 30 fps on the interpreter's clock (doc/formats.md, the frame-rate decision).  Sound
 * is mixed as the original's DirectSound did, 6 dB quieter with a soft limiter (the headroom decision).
 * --icon FILE.ico is the window's icon (the launcher passes the game's).
 * For tests: --click X,Y@MS clicks there at that interpreter time (repeatable); --move X,Y@MS moves the
 * pointer; --key ESC|ENTER|BS|END|SPACE|C@MS presses a key; --256 starts in the
 * 256-colour look; --pan DX,FRAMES@MS pans DX a frame for FRAMES frames from that time; --dump DIR,MS saves
 * the screen as DIR/fTIME.bmp every MS; --raw OUT.s16 copies the sound sent to the device (16-bit mono 22050 Hz, no header). */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#ifndef _WIN32
#include "../../compat/ico.h"
#endif
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cb_fsh2.h"
#include "cb_gsf.h"
#include "cb_view.h"
#include "cb_vm.h"
#include "cb_slots.h"
#include "cb_video.h"
#include "cb_maze.h"
#include "cb_tank.h"

#define TITLE "Goosebumps: Escape from HorrorLand"
#define FPS 30
#define PAN 8
#define W CB_SCREEN_W
#define H CB_SCREEN_H
#define NCACHE 8
#define RATE 22050
#define HEADROOM 6.0

typedef struct vslot {
    cb_gvd *g;
    cb_vdec *d;
    Uint64 used;
} vslot;

typedef struct app {
    cb_fsh2 arc[4];
    int narc;
    const char **scenes;        /* .gsf names, for PageUp / PageDown */
    int nscenes, cur;
    cb_vm *vm;
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    u32 *screen;
    u32 pal[256];
    vslot cache[NCACHE];
    Uint64 uses;
    int colour256;
    int sharp;                  /* --sharp: cut-out videos drawn as the original (pixel repeat, hard edge) */
    u32 lut_pal[256];
    int lut_ok;
    u8 *lut;                    /* 15-bit colour -> palette index */
    Uint64 real0;
    double vm0;
    int quit, halted, want_scene, want_scroll, fullscreen_toggle;
    int row0, row1;             /* screen rows the scene draws in */
    int dy;                     /* and how far down (the purse slide) */
    double halt_t;              /* halted: the sound clock carries on from here */
    int fade;                   /* op 14's colours (cb_vm_view.fade), also put on video pixels */
    cb_vm_input inq[64];        /* mouse buttons and leaving the window, sent between steps */
    int ninq;
    char status[160];
    cb_vm_input clicks[32];
    int nclicks, next_click;
    struct { int dx, frames; double ms; } pans[16];     /* --pan (tests) */
    int npans;
    const char *dump_dir;       /* --dump DIR,MS (tests): the screen every MS of interpreter time */
    double dump_every, dump_next;
    double shell_t;             /* time of the last shell request (the shell isn't done yet) */
    SDL_AudioStream *audio;     /* NULL: no sound device (the mix still runs, so sounds are let go) */
    s64 mixed;                  /* the next output sample to mix */
    float *acc;
    s16 *pcm;
    int bufcap;
    int stall, late, dry;                            /* --stall; the sound has fallen behind (send_audio) */
    FILE *raw;                  /* --raw: a copy of what goes to the device (tests) */
    int maze_pending;           /* the interpreter stopped at a 3D maze */
    const char *maze_keys;      /* --maze-keys (tests): one frame per letter, as cbtool maze */
    const char *maze_at;        /* --maze-at X,Y,A (tests): where the maze starts, as cbtool maze --at */
} app;

/* --- the game's files ------------------------------------------------------------------------------------- */

static int has_ext(const char *n, const char *ext)
{
    size_t a = strlen(n), b = strlen(ext);
    return a >= b && !SDL_strcasecmp(n + a - b, ext);
}

static const cb_fsh2_entry *find_file(app *a, const char *name, int *arc)
{
    for (int k = 0; k < a->narc; k++) {
        const cb_fsh2_entry *e = cb_fsh2_find(&a->arc[k], name);
        if (e) { *arc = k; return e; }
    }
    return NULL;
}

static u8 *open_file(void *ctx, int kind, const char *name, size_t *size, char *real, size_t realsz)
{
    (void)kind;
    app *a = ctx;
    int k;
    const cb_fsh2_entry *e = find_file(a, name, &k);
    if (!e) return NULL;
    snprintf(real, realsz, "%s", e->name);
    return cb_fsh2_read(&a->arc[k], e, size);
}

static int name_cmp(const void *x, const void *y) { return SDL_strcasecmp(*(char *const *)x, *(char *const *)y); }

static int open_data(app *a, const char *dir)
{
    for (int k = 1; k <= 4; k++) {
        char p[1024];
        snprintf(p, sizeof p, "%s/disk%d.cfs", dir, k);
        if (!cb_fsh2_open(&a->arc[a->narc], p)) a->narc++;
    }
    if (!a->narc) return -1;
    int cap = 0;
    for (int k = 0; k < a->narc; k++) cap += (int)a->arc[k].count;
    a->scenes = calloc(cap ? cap : 1, sizeof *a->scenes);
    for (int k = 0; k < a->narc; k++)
        for (u32 i = 0; i < a->arc[k].count; i++) {
            const char *n = a->arc[k].ents[i].name;
            if (!has_ext(n, ".gsf")) continue;
            int dup = 0;
            for (int s = 0; s < a->nscenes && !dup; s++) dup = !SDL_strcasecmp(a->scenes[s], n);
            if (!dup) a->scenes[a->nscenes++] = n;
        }
    qsort(a->scenes, a->nscenes, sizeof *a->scenes, name_cmp);
    return 0;
}

/* --- video pictures ------------------------------------------------------------------------------------------ */

static cb_vdec *decoder(app *a, cb_gvd *g)
{
    vslot *free_slot = NULL, *old = NULL;
    a->uses++;
    for (int i = 0; i < NCACHE; i++) {
        vslot *s = &a->cache[i];
        if (s->g == g) { s->used = a->uses; return s->d; }
        if (!s->g) free_slot = s;
        else if (!old || s->used < old->used) old = s;
    }
    vslot *s = free_slot ? free_slot : old;
    if (s->d) cb_vdec_free(s->d);
    s->g = g; s->d = cb_vdec_new(g); s->used = a->uses;
    return s->d;
}

/* the interpreter is freeing a video: drop its decoder */
static void video_freed(void *ctx, cb_gvd *g)
{
    app *a = ctx;
    for (int i = 0; i < NCACHE; i++)
        if (a->cache[i].g == g) { cb_vdec_free(a->cache[i].d); a->cache[i].d = NULL; a->cache[i].g = NULL; }
}

/* op 14's colours on a full-colour pixel (in the original the videos went through the same palette) */
static u32 fade_rgb(int kind, u32 c)
{
    u8 in[768] = {0}, out[768];
    in[3] = (u8)(c >> 16); in[4] = (u8)(c >> 8); in[5] = (u8)c;
    cb_fade_palette(kind, in, out);
    return (u32)out[3] << 16 | (u32)out[4] << 8 | out[5];
}

/* the 256-colour look: video colours to the nearest colour of the screen palette */
static u32 look(app *a, u32 c)
{
    if (!a->colour256) return a->fade ? fade_rgb(a->fade, c) : c;
    if (!a->lut_ok || memcmp(a->lut_pal, a->pal, sizeof a->pal)) {
        if (!a->lut) a->lut = malloc(32768);
        for (int i = 0; i < 32768; i++) {
            int r = (i >> 10 & 31) * 255 / 31, g = (i >> 5 & 31) * 255 / 31, b = (i & 31) * 255 / 31, best = 0;
            long bd = 1L << 30;
            for (int k = 0; k < 256; k++) {
                u32 p = a->pal[k];
                long dr = (long)(p >> 16 & 255) - r, dg = (long)(p >> 8 & 255) - g, db = (long)(p & 255) - b;
                long dd = dr * dr * 3 + dg * dg * 4 + db * db * 2;
                if (dd < bd) { bd = dd; best = k; }
            }
            a->lut[i] = (u8)best;
        }
        memcpy(a->lut_pal, a->pal, sizeof a->pal);
        a->lut_ok = 1;
    }
    return a->pal[a->lut[(c >> 9 & 0x7C00) | (c >> 6 & 0x3E0) | (c >> 3 & 31)]];
}

/* picture pixel (sx, sy) of a frame shown at `scale` */
static void blit(app *a, const cb_vpic *p, int x0, int y0, int scale, const int *mrect, const u8 *mask, int r0,
                 int r1)
{
    /* the area drawn, in displayed frame coordinates */
    int l = p->left * scale, t = p->top * scale, r = l + p->w * scale, b = t + p->h * scale;
    if (mrect) { l = mrect[0]; t = mrect[1]; r = mrect[2]; b = mrect[3]; }
    for (int y = t; y < b; y++) {
        int sy = y0 + y;
        if (sy < r0 || sy >= r1) continue;
        int py = y / scale - p->top;
        if (py < 0 || py >= p->h) continue;
        for (int x = l; x < r; x++) {
            int sx = x0 + x;
            if (sx < 0 || sx >= W) continue;
            if (mask && !mask[(size_t)(y - t) * (r - l) + (x - l)]) continue;
            int px = x / scale - p->left;
            if (px < 0 || px >= p->w) continue;
            if (p->mask && !p->mask[(size_t)py * p->w + px]) continue;
            a->screen[(size_t)sy * W + sx] = look(a, p->rgb[(size_t)py * p->w + px]);
        }
    }
}

/* Full colour only (our choice, 10 December 2026): a cut-out video drawn smoothly.  The original doubled
 * its small videos by repeating pixels and kept the matte's edge pixels whole, which at today's sizes looks
 * blocky with a pale outline (the edge pixels are part figure, part the grey backdrop she was filmed on).
 * Here: a source pixel is "clean" if its whole block is inside the matte; each shown pixel is a bilinear
 * mix of the clean pixels around it (so the backdrop never bleeds in), and matte pixels on the edge are
 * blended 70 / 30 with the scene behind (half and half made thin limbs see-through). */
static void blit_smooth(app *a, const cb_vpic *p, int x0, int y0, int scale, const int *mrect, const u8 *mask,
                        int r0, int r1)
{
    int l = mrect[0], t = mrect[1], r = mrect[2], b = mrect[3], mw = r - l, mh = b - t;
    int sw = p->w, sh = p->h;
    u8 *clean = calloc((size_t)sw * sh, 1);
    if (!clean) return;
    for (int py = 0; py < sh; py++)
        for (int px = 0; px < sw; px++) {
            int ok = 1;
            for (int dy = 0; dy < scale && ok; dy++)
                for (int dx = 0; dx < scale && ok; dx++) {
                    int x = (px + p->left) * scale + dx - l, y = (py + p->top) * scale + dy - t;
                    ok = x >= 0 && y >= 0 && x < mw && y < mh && mask[(size_t)y * mw + x];
                }
            if (p->mask && !p->mask[(size_t)py * sw + px]) ok = 0;
            clean[(size_t)py * sw + px] = (u8)ok;
        }
    for (int y = t; y < b; y++) {
        int sy = y0 + y;
        if (sy < r0 || sy >= r1) continue;
        for (int x = l; x < r; x++) {
            int sx = x0 + x;
            if (sx < 0 || sx >= W || !mask[(size_t)(y - t) * mw + (x - l)]) continue;
            /* source position of the pixel centre */
            double u = (x + 0.5) / scale - 0.5 - p->left, v = (y + 0.5) / scale - 0.5 - p->top;
            int ix = (int)floor(u), iy = (int)floor(v);
            double fx = u - ix, fy = v - iy, acc[3] = {0, 0, 0}, wsum = 0;
            for (int k = 0; k < 4; k++) {
                int qx = ix + (k & 1), qy = iy + (k >> 1);
                if (qx < 0 || qy < 0 || qx >= sw || qy >= sh || !clean[(size_t)qy * sw + qx]) continue;
                double wgt = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
                u32 c = p->rgb[(size_t)qy * sw + qx];
                acc[0] += wgt * (c >> 16 & 255); acc[1] += wgt * (c >> 8 & 255); acc[2] += wgt * (c & 255);
                wsum += wgt;
            }
            if (wsum <= 0) {                    /* no clean pixel next to it: the nearest clean one within 2 */
                int best = -1, bd = 99;
                int cx = (int)floor(u + 0.5), cy = (int)floor(v + 0.5);
                for (int dy = -2; dy <= 2; dy++)
                    for (int dx = -2; dx <= 2; dx++) {
                        int qx = cx + dx, qy = cy + dy;
                        if (qx < 0 || qy < 0 || qx >= sw || qy >= sh || !clean[(size_t)qy * sw + qx]) continue;
                        if (dx * dx + dy * dy < bd) { bd = dx * dx + dy * dy; best = qy * sw + qx; }
                    }
                if (best < 0) {                 /* a sliver thinner than a source pixel: as it was */
                    int qx = cx < 0 ? 0 : cx >= sw ? sw - 1 : cx, qy = cy < 0 ? 0 : cy >= sh ? sh - 1 : cy;
                    best = qy * sw + qx;
                }
                u32 c = p->rgb[best];
                acc[0] = c >> 16 & 255; acc[1] = c >> 8 & 255; acc[2] = c & 255; wsum = 1;
            }
            double cr = acc[0] / wsum, cg = acc[1] / wsum, cb = acc[2] / wsum;
            if (a->fade) {
                u32 f = fade_rgb(a->fade, (u32)(cr + 0.5) << 16 | (u32)(cg + 0.5) << 8 | (u32)(cb + 0.5));
                cr = f >> 16 & 255; cg = f >> 8 & 255; cb = f & 255;
            }
            int edge = 0;
            for (int k = 0; k < 4 && !edge; k++) {
                int nx = x - l + (k == 0) - (k == 1), ny = y - t + (k == 2) - (k == 3);
                edge = nx < 0 || ny < 0 || nx >= mw || ny >= mh || !mask[(size_t)ny * mw + nx];
            }
            u32 *dst = &a->screen[(size_t)sy * W + sx];
            if (edge) {
                cr = 0.7 * cr + 0.3 * (*dst >> 16 & 255); cg = 0.7 * cg + 0.3 * (*dst >> 8 & 255);
                cb = 0.7 * cb + 0.3 * (*dst & 255);
            }
            *dst = (u32)(cr + 0.5) << 16 | (u32)(cg + 0.5) << 8 | (u32)(cb + 0.5);
        }
    }
    free(clean);
}

/* an overlay's video, in its turn in the draw order (0x409480 -> 0x41CF20) */
static void draw_overlay(void *ctx, const cb_obj *o)
{
    app *a = ctx;
    cb_gvd *g;
    s64 f;
    if (!cb_vm_overlay(a->vm, o, &g, &f)) return;
    cb_vdec *d = decoder(a, g);
    cb_vpic p;
    if (!d || !cb_vdec_seek(d, f) || !cb_vdec_picture(d, &p)) return;
    int x0 = cb_vm_screen_x(a->vm, o) + o->rect.l, y0 = o->y + a->dy + o->rect.t;
    if (cb_vdec_kind(d) == CB_VID_RRAG) {          /* its own transparency, never doubled (0x41CB3C) */
        blit(a, &p, x0, y0, 1, NULL, NULL, a->row0, a->row1);
        return;
    }
    /* 0x41DA7B: an overlay is doubled when the header says so, but an RLE-8 video never is */
    int scale = (g->flags & 4) && cb_vdec_kind(d) != CB_VID_RLE8 ? 2 : 1;
    int rect[4];
    u8 *mask;
    int m = cb_gvd_matte(g, (u32)f, rect, &mask);
    if (m > 0 && !a->colour256 && !a->sharp) blit_smooth(a, &p, x0, y0, scale, rect, mask, a->row0, a->row1);
    else if (m > 0) blit(a, &p, x0, y0, scale, rect, mask, a->row0, a->row1);
    else if (m == 0 && !(g->flags & 1)) blit(a, &p, x0, y0, scale, NULL, NULL, a->row0, a->row1);  /* no matte */
    free(mask);
}

static void bands(app *a, const cb_obj *pic)
{
    int h = (int)pic->h;
    a->row0 = h > 0 ? (H - h) / 2 : 0;
    a->row1 = h > 0 ? a->row0 + h : H;
}

/* The purse slide (0x40FB40 / 0x40FCF0): the purse, then the scene, each moved and clipped to its own rows,
 * then the held object where the pointer is */
static void render_slide(app *a, const cb_vm_view *v)
{
    bands(a, v->purse_pic);
    a->dy = v->purse_dy;
    cb_view_rgb_at(v->purse_pic, v->purse_objs, (u32)v->npurse, 0, v->purse_dy, 1, a->screen, a->pal, draw_overlay, a);
    cb_obj *rest[1024];
    u32 n = 0;
    for (int i = 0; i < v->nobjs && n < 1024; i++)
        if (v->objs[i] != v->held) rest[n++] = v->objs[i];
    bands(a, v->pic);
    a->dy = v->dy;
    cb_view_rgb_at(v->pic, rest, n, v->scroll, v->dy, 1, a->screen, a->pal, draw_overlay, a);
    a->dy = 0;
    if (v->held) {
        cb_obj *one[1] = {(cb_obj *)v->held};
        cb_view_rgb_at(v->pic, one, 1, v->scroll, 0, 0, a->screen, a->pal, draw_overlay, a);
    }
}

static void render(app *a)
{
    cb_vm_view v;
    cb_vm_view_info(a->vm, &v);
    memset(a->screen, 0, (size_t)W * H * 4);
    if (!v.pic) return;
    int h = (int)v.pic->h;
    bands(a, v.pic);
    a->dy = 0;
    u8 faded[768];
    const u8 *cp = v.palette ? v.palette : v.pic->palette;
    a->fade = v.fade;
    if (v.fade) { cb_fade_palette(v.fade, cp, faded); cp = faded; }
    for (int k = 0; k < 256; k++)
        a->pal[k] = (u32)cp[3 * k] << 16 | (u32)cp[3 * k + 1] << 8 | cp[3 * k + 2];
    if (v.video) {
        /* the full-screen video (0x41CB00), centred; doubled up to 320 wide unless RLE-8; the scene on top */
        cb_vdec *d = decoder(a, v.video);
        cb_vpic p;
        if (d && cb_vdec_seek(d, v.video_frame) && cb_vdec_picture(d, &p)) {
            int k = cb_vdec_kind(d), gw = v.video->w, gh = v.video->h < 0 ? -v.video->h : v.video->h;
            int scale = k != CB_VID_RLE8 && k != CB_VID_RRAG && ((v.video->flags & 4) || gw <= 320) ? 2 : 1;
            if (!v.nobjs && !h) {                   /* a bare video: its own palette for the 256-colour look */
                for (int i = 0; i < 256; i++) {
                    const u8 *q = v.video->palette + 4 * i;
                    a->pal[i] = (u32)q[2] << 16 | (u32)q[1] << 8 | q[0];
                }
            }
            blit(a, &p, (W - gw * scale) / 2, (H - gh * scale) / 2, scale, NULL, NULL, 0, H);
        }
    }
    if (v.sliding) render_slide(a, &v);
    else if (v.shake) {                 /* op 14's shake moves the background only (list +0x4C, 0x404920) */
        cb_view_rgb_at(v.pic, v.objs, 0, v.scroll, v.shake, 1, a->screen, a->pal, draw_overlay, a);
        cb_view_rgb_at(v.pic, v.objs, (u32)v.nobjs, v.scroll, 0, 0, a->screen, a->pal, draw_overlay, a);
    } else cb_view_rgb(v.pic, v.objs, (u32)v.nobjs, v.scroll, a->screen, a->pal, draw_overlay, a);
    char t[200];
    snprintf(t, sizeof t, TITLE "%s", a->status);           /* with what went wrong, if the game has stopped */
    if (strcmp(t, SDL_GetWindowTitle(a->win))) SDL_SetWindowTitle(a->win, t);
}

/* --- settings: settings.ini beside the saves (the user's folder, or --saves): fullscreen, mouselock,
 * fullcolour (0 = the original's 256-colour look, F9), smoothactors (0 = cut-out videos as the original drew them)
 * and wasd (W, A, S, D as the arrow keys in the mazes and the tank game), each 0 or 1 */

static char save_dir[1024];
static int set_fullscreen, set_mouselock = 1, set_fullcolour = 1, set_smoothactors = 1, set_wasd = 1;   /* the defaults */

static void settings_load(void)
{
    char path[1100], line[128];
    snprintf(path, sizeof path, "%ssettings.ini", save_dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        if (!SDL_strncasecmp(line, "fullscreen=", 11)) set_fullscreen = atoi(line + 11) != 0;
        if (!SDL_strncasecmp(line, "mouselock=", 10)) set_mouselock = atoi(line + 10) != 0;
        if (!SDL_strncasecmp(line, "fullcolour=", 11)) set_fullcolour = atoi(line + 11) != 0;
        if (!SDL_strncasecmp(line, "smoothactors=", 13)) set_smoothactors = atoi(line + 13) != 0;
        if (!SDL_strncasecmp(line, "wasd=", 5)) set_wasd = atoi(line + 5) != 0;
    }
    fclose(f);
}

static void settings_save(void)
{
    char path[1100];
    snprintf(path, sizeof path, "%ssettings.ini", save_dir);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "fullscreen=%d\nmouselock=%d\nfullcolour=%d\nsmoothactors=%d\nwasd=%d\n", set_fullscreen, set_mouselock,
            set_fullcolour, set_smoothactors, set_wasd);
    fclose(f);
}

/* Mouse lock (ours, the developer's request 2026-12-12): while the window has focus the pointer is kept inside the
 * picture, so it can sit right on the edge, where the pan is fastest, instead of leaving the window and
 * stopping the pan.  Windows lifts it when the window loses focus (Alt+Tab); F10 switches it, remembered. */
static void mouse_lock_update(app *a)
{
    if (!set_mouselock || !(SDL_GetWindowFlags(a->win) & SDL_WINDOW_INPUT_FOCUS)) {
        SDL_SetWindowMouseRect(a->win, NULL);
        return;
    }
    float x0, y0, x1, y1;
    SDL_RenderCoordinatesToWindow(a->ren, 0, 0, &x0, &y0);
    SDL_RenderCoordinatesToWindow(a->ren, W, H, &x1, &y1);
    SDL_Rect r = {(int)SDL_ceilf(x0), (int)SDL_ceilf(y0), 0, 0};
    r.w = (int)x1 - r.x; r.h = (int)y1 - r.y;
    if (r.w > 0 && r.h > 0) SDL_SetWindowMouseRect(a->win, &r);
}

/* the window events and keys both loops share: F11 / Alt+Enter full screen, F10 mouse lock */
static int window_event(app *a, const SDL_Event *ev)
{
    if (ev->type == SDL_EVENT_KEY_DOWN && !ev->key.repeat) {
        SDL_Keycode k = ev->key.key;
        if (k == SDLK_F11 || (k == SDLK_RETURN && (ev->key.mod & SDL_KMOD_ALT))) {
            set_fullscreen = !(SDL_GetWindowFlags(a->win) & SDL_WINDOW_FULLSCREEN);
            SDL_SetWindowFullscreen(a->win, set_fullscreen);
            settings_save();
            return 1;
        }
        if (k == SDLK_F10) {
            set_mouselock = !set_mouselock;
            settings_save();
            mouse_lock_update(a);
            return 1;
        }
        return 0;
    }
    if (ev->type >= SDL_EVENT_WINDOW_FIRST && ev->type <= SDL_EVENT_WINDOW_LAST) mouse_lock_update(a);
    return 0;
}

static void present(app *a)
{
    SDL_UpdateTexture(a->tex, NULL, a->screen, W * 4);
    SDL_RenderClear(a->ren);
    SDL_RenderTexture(a->ren, a->tex, NULL, NULL);
    SDL_RenderPresent(a->ren);
}

/* --- input ------------------------------------------------------------------------------------------------- */

/* window -> 640 x 480; outside the picture (the window's black borders) it sticks to the edge, as the
 * original's full-screen pointer did */
static void to_screen(app *a, float wx, float wy, int *x, int *y)
{
    float lx, ly;
    SDL_RenderCoordinatesFromWindow(a->ren, wx, wy, &lx, &ly);
    *x = lx < 0 ? 0 : lx > W - 1 ? W - 1 : (int)lx;
    *y = ly < 0 ? 0 : ly > H - 1 ? H - 1 : (int)ly;
}

static void queue_input(app *a, int kind, int x, int y)
{
    if (a->ninq == 64) return;
    cb_vm_input *e = &a->inq[a->ninq++];
    memset(e, 0, sizeof *e);
    e->kind = kind; e->x = x; e->y = y;
}

/* SDL key -> the Windows virtual-key code the game expects (0 = not one of its keys) */
static int to_vk(SDL_Keycode k)
{
    if (k >= SDLK_A && k <= SDLK_Z) return 'A' + (int)(k - SDLK_A);
    if (k >= SDLK_0 && k <= SDLK_9) return '0' + (int)(k - SDLK_0);
    switch (k) {
    case SDLK_ESCAPE: return 0x1B;
    case SDLK_RETURN: case SDLK_KP_ENTER: return 0x0D;
    case SDLK_BACKSPACE: return 8;
    case SDLK_END: return 0x23;
    case SDLK_SPACE: return 0x20;
    case SDLK_LEFT: return 0x25;
    case SDLK_UP: return 0x26;
    case SDLK_RIGHT: return 0x27;
    case SDLK_DOWN: return 0x28;
    default: return 0;
    }
}

/* Runs inside the interpreter's frames too: the pointer goes straight in (cb_vm_pointer only records it),
 * buttons wait for the next turn of the loop, as the original's did while it panned or slid */
static void events(app *a)
{
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        int x, y;
        if (ev.type == SDL_EVENT_QUIT) a->quit = 1;
        else if (ev.type == SDL_EVENT_MOUSE_MOTION && !a->npans && !a->nclicks) {   /* tests: no mouse */
            to_screen(a, ev.motion.x, ev.motion.y, &x, &y);
            cb_vm_pointer(a->vm, x, y);
        } else if ((ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                   ev.button.button == SDL_BUTTON_LEFT) {
            to_screen(a, ev.button.x, ev.button.y, &x, &y);
            queue_input(a, ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? CB_IN_DOWN : CB_IN_UP, x, y);
        } else if (ev.type == SDL_EVENT_WINDOW_MOUSE_LEAVE) queue_input(a, CB_IN_LEAVE, 0, 0);
        else if (window_event(a, &ev)) continue;
        else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
            SDL_Keycode k = ev.key.key;
            int vk = to_vk(k);
            if (k == SDLK_F9) { a->colour256 = !a->colour256; set_fullcolour = !a->colour256; settings_save(); }
            else if (k == SDLK_PAGEDOWN || k == SDLK_PAGEUP) {
                a->cur = (a->cur + (k == SDLK_PAGEDOWN ? 1 : a->nscenes - 1)) % a->nscenes;
                a->want_scene = a->cur; a->want_scroll = 0;
            } else if (vk) queue_input(a, CB_IN_KEY, vk, 0);        /* the game's keys (0x410EE0) */
        }
    }
}

/* Left / Right: pan 8 px a frame (ours; the pointer at an edge scrolls in the interpreter, 0x4111F0) */
static int key_pan(app *a)
{
    (void)a;
    const bool *keys = SDL_GetKeyboardState(NULL);
    return (keys[SDL_SCANCODE_LEFT] ? -PAN : 0) + (keys[SDL_SCANCODE_RIGHT] ? PAN : 0);
}

/* --- the loop ---------------------------------------------------------------------------------------------- */

#define AHEAD (1000.0 / FPS)

static void pace(app *a, double vm_t)
{
    if (a->quit) return;
    Uint64 target = a->real0 + (Uint64)((vm_t - a->vm0) * 1e6), now = SDL_GetTicksNS();
    if (vm_t < a->vm0 || now > target + 250 * SDL_NS_PER_MS) {     /* fell behind (loading): carry on from now */
        a->real0 = now; a->vm0 = vm_t;
        return;
    }
    if (target > now) SDL_DelayNS(target - now);
}

/* --- sound: everything up to the interpreter's time goes to the device -------------------------------------- */

/* The N samples in a->pcm.  After a stall the game catches up in a burst, and its sound would then wait behind what's
 * already queued and stay late for good.  So once it's over 0.09 s late, pieces are left out until it has caught up. */
static void send_audio(app *a, int n)
{
    if (!a->audio) return;
    int late = SDL_GetAudioStreamQueued(a->audio) * 500 / RATE;     /* ms not yet played */
    if (late > 90) a->late = 1;
    else if (late <= 45) a->late = 0;
    if (a->late) return;
    if (late == 0) {                                    /* ran dry (or the start): a little slack first */
        static const s16 quiet[RATE * 3 / 100] = {0};
        a->dry++;
        SDL_PutAudioStreamData(a->audio, quiet, sizeof quiet);
    }
    SDL_PutAudioStreamData(a->audio, a->pcm, n * (int)sizeof *a->pcm);
}

static void mix_to(app *a, double vm_t)
{
    s64 target = (s64)(vm_t * RATE / 1000);
    if (target < a->mixed) a->mixed = target;              /* the clock started again (a new scene chain) */
    if (target - a->mixed > RATE) a->mixed = target - RATE; /* a long stall: no more than a second of catch-up */
    int n = (int)(target - a->mixed);
    if (n > 0) {
        if (n > a->bufcap) {
            a->bufcap = n;
            a->acc = realloc(a->acc, n * sizeof *a->acc);
            a->pcm = realloc(a->pcm, n * sizeof *a->pcm);
            if (!a->acc || !a->pcm) abort();
        }
        memset(a->acc, 0, n * sizeof *a->acc);
        cb_vm_mix(a->vm, a->mixed, n, RATE, vm_t, a->acc);
        cb_mix_out(a->acc, n, HEADROOM, a->pcm);
        send_audio(a, n);
        if (a->raw) { fwrite(a->pcm, 2, n, a->raw); fflush(a->raw); }
        a->mixed = target;
    }
    cb_vm_mixed(a->vm, (double)a->mixed * 1000 / RATE);
}

/* gb.exe moved the mouse (SetCursorPos: between scenes, during pans): so do we, if it's over our window */
static void warp(app *a)
{
    int wx, wy;
    if (cb_vm_take_warp(a->vm, &wx, &wy) && !a->npans && !a->nclicks &&
        (SDL_GetWindowFlags(a->win) & SDL_WINDOW_MOUSE_FOCUS)) {
        float fx, fy;
        SDL_RenderCoordinatesToWindow(a->ren, (float)wx, (float)wy, &fx, &fy);
        SDL_WarpMouseInWindow(a->win, fx, fy);
    }
}

/* --stall MS (tests): every two seconds the game stands still that long; the log says how much sound waits to be heard */
static void stall(app *a, double vm_t)
{
    static double next = 2000, say = 500;
    if (!a->stall) return;
    if (vm_t >= say) {
        SDL_Log("%8.0f ms  %d ms of sound waiting, ran dry %d times", vm_t, a->audio ? SDL_GetAudioStreamQueued(a->audio) * 500 / RATE : 0, a->dry);
        say = vm_t + 500;
    }
    if (vm_t >= next) { SDL_Delay((Uint32)a->stall); next = vm_t + 2000; }
}

/* after every frame the interpreter draws (pans and purse slides included) */
static void on_frame(cb_vm *vm, void *ctx)
{
    app *a = ctx;
    warp(a);
    events(a);
    render(a);
    present(a);
    cb_vm_view v;
    cb_vm_view_info(vm, &v);
    mix_to(a, v.t + AHEAD);                             /* what's heard while this picture is up: sounds start on frames */
    if (a->dump_dir && v.t >= a->dump_next) {
        char path[1024];
        snprintf(path, sizeof path, "%s/f%06d.bmp", a->dump_dir, (int)v.t);
        SDL_Surface *s = SDL_CreateSurfaceFrom(W, H, SDL_PIXELFORMAT_XRGB8888, a->screen, W * 4);
        if (s) { SDL_SaveBMP(s, path); SDL_DestroySurface(s); }
        a->dump_next += a->dump_every;
    }
    pace(a, v.t);
    stall(a, v.t);
}

static void log_line(void *ctx, const char *line) { (void)ctx; SDL_Log("%s", line); }

static void result(app *a, int r)
{
    a->status[0] = 0;
    if (r == CB_VM_ERROR) {
        snprintf(a->status, sizeof a->status, " - stopped: %s", cb_vm_error(a->vm));
        a->halted = 1;
    } else if (r == CB_VM_STOP && cb_vm_stop_info(a->vm)->kind == CB_STOP_QUIT) {
        a->quit = 1;
    } else if (r == CB_VM_STOP && cb_vm_stop_info(a->vm)->kind == CB_STOP_MAZE) {
        a->maze_pending = 1;                        /* the main loop plays it (run_maze) */
    } else if (r == CB_VM_STOP) {
        const cb_vm_stop *s = cb_vm_stop_info(a->vm);
        snprintf(a->status, sizeof a->status, " - %s (not handled yet)", cb_vm_stop_text(a->vm));
        a->halted = s->kind == CB_STOP_VIDEO_END || s->kind == CB_STOP_STOP;
        if (s->kind == CB_STOP_SHELL) {             /* asked again with no time passing (ms210's game): wait */
            cb_vm_view v;
            cb_vm_view_info(a->vm, &v);
            if (v.t == a->shell_t) a->halted = 1;
            a->shell_t = v.t;
        }
    }
}

/* --- the 3D mazes (src/core/cb_maze.c) ---------------------------------------------------------------------- */

typedef struct { u8 *d; size_t n, pos; float gain; int loop; } voice;

static float ds_gain(int vol) { return (float)pow(10.0, vol / 2000.0); }  /* DirectSound volume, 1/100 dB */

/* scene_i: the scenes' sample clock, run on through the maze for their one-shot sounds (cb_vm_mix_once) */
static void maze_audio(app *a, voice *v, int *nv, int n, s64 *scene_i)
{
    if (n > a->bufcap) {
        a->bufcap = n;
        a->acc = realloc(a->acc, n * sizeof *a->acc);
        a->pcm = realloc(a->pcm, n * sizeof *a->pcm);
        if (!a->acc || !a->pcm) abort();
    }
    memset(a->acc, 0, n * sizeof *a->acc);
    cb_vm_mix_once(a->vm, *scene_i, n, RATE, (double)(*scene_i + n) * 1000 / RATE, a->acc);
    *scene_i += n;
    for (int k = 0; k < *nv;) {
        voice *s = &v[k];
        for (int i = 0; i < n && s->n; i++) {
            if (s->pos >= s->n) { if (!s->loop) break; s->pos = 0; }
            a->acc[i] += (float)((int)s->d[s->pos++] - 128) * s->gain;
        }
        if (!s->loop && s->pos >= s->n) v[k] = v[--*nv];
        else k++;
    }
    cb_mix_out(a->acc, n, HEADROOM, a->pcm);
    send_audio(a, n);
    if (a->raw) { fwrite(a->pcm, 2, n, a->raw); fflush(a->raw); }
}

static void warp_to(app *a, int x, int y)
{
    if (a->maze_keys || !(SDL_GetWindowFlags(a->win) & SDL_WINDOW_MOUSE_FOCUS)) return;
    float fx, fy;
    SDL_RenderCoordinatesToWindow(a->ren, (float)x, (float)y, &fx, &fy);
    SDL_WarpMouseInWindow(a->win, fx, fy);
}

/* maze_run (0x422900): the game at 15 fps until it's left, then back to the scenes */
static int run_maze(app *a)
{
    const cb_vm_stop *st = cb_vm_stop_info(a->vm);
    char name[64], real[260], err[256] = "a file is missing";
    snprintf(name, sizeof name, "%s", st->scene);
    int drop = st->scroll, mummy = !SDL_strcasecmp(name, "maze10.maz"), won = cb_vm_maze_won_before(a->vm);
    size_t tn = 0, mn = 0;
    u8 *tex = open_file(a, CB_FILE_PCM, mummy ? "mummy.tex" : "nomip.tex", &tn, real, sizeof real);
    u8 *maz = open_file(a, CB_FILE_PCM, name, &mn, real, sizeof real);
    cb_maze *m = tex && maz ? cb_maze_new(tex, tn, maz, mn, drop, mummy, won, err, sizeof err) : NULL;
    if (!m) {
        SDL_Log("maze %s: %s", name, err);
        free(tex); free(maz);
        return cb_vm_maze_end(a->vm, -1, 0, 0);
    }
    cb_maze_seed(m, a->maze_keys ? 1 : (u32)SDL_GetTicks());   /* scripted tests repeat */
    if (a->maze_at) {
        int x, y, an;
        if (sscanf(a->maze_at, "%d,%d,%d", &x, &y, &an) == 3) cb_maze_place(m, x, y, an);
    }
    SDL_Log("maze %s, drop %d%s", name, drop, won ? " (won before)" : "");
    u8 *snd[CB_MS_COUNT] = {0};
    size_t sndn[CB_MS_COUNT] = {0};
    for (int i = 1; i < CB_MS_COUNT; i++)
        snd[i] = open_file(a, CB_FILE_PCM, cb_maze_sound_names[i], &sndn[i], real, sizeof real);
    size_t musn = 0;
    u8 *mus = open_file(a, CB_FILE_PCM, mummy ? "mazemummy.pcm" : "maze.pcm", &musn, real, sizeof real);
    voice v[16];
    int nv = 0;
    if (mus) v[nv++] = (voice){mus, musn, 0, ds_gain(-500), 1};     /* 0x408780 fades it in to -5 dB */
    static u8 pix[W * H];
    u8 pal[768];
    warp_to(a, 320, 240);                                   /* SetCursorPos(320, 240) */
    const char *keys = a->maze_keys;
    cb_vm_view hv0;
    cb_vm_view_info(a->vm, &hv0);
    s64 scene_i = a->mixed;                                 /* the scenes' sound clock, on through the maze */
    Uint64 next = SDL_GetTicksNS();
    {   /* the drop's last frame (the grate open) stays up until its clank is over: the original's pause while
           the maze loads, given a length (ours) */
        double hold = cb_vm_once_left(a->vm, hv0.t);
        int frames = hold > 2000 ? 30 : (int)(hold * 15 / 1000 + 0.999);
        voice none[1];
        int nnone = 0;
        for (int f = 0; f < frames && !a->quit; f++) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) { if (ev.type == SDL_EVENT_QUIT) a->quit = 1; else window_event(a, &ev); }
            present(a);
            maze_audio(a, none, &nnone, RATE / 15, &scene_i);
            next += SDL_NS_PER_SECOND / 15;
            Uint64 now = SDL_GetTicksNS();
            if (next > now) SDL_DelayNS(next - now);
            else next = now;
        }
        warp_to(a, 320, 240);
    }
    int state = CB_MAZE_PLAYING, frame = 0;
    while (state == CB_MAZE_PLAYING && !a->quit) {
        SDL_Event ev;
        cb_maze_input in = {320, 240, 0, {0}};
        size_t nt = 0;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) a->quit = 1;
            else if (window_event(a, &ev)) continue;
            else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat && nt + 1 < sizeof in.typed &&
                     ((ev.key.key >= SDLK_A && ev.key.key <= SDLK_Z) || (ev.key.key >= SDLK_0 && ev.key.key <= SDLK_9)))
                in.typed[nt++] = (char)ev.key.key;          /* the "fizbin" cheat (SDL letter keycodes are lower case) */
        }
        if (keys) {         /* tests: u d l r a q = a frame of that key; capitals and digits = typed (cheat) */
            char c = *keys ? *keys++ : 'q';
            in.keys = c == 'u' ? CB_MK_UP : c == 'd' ? CB_MK_DOWN : c == 'l' ? CB_MK_LEFT : c == 'r' ? CB_MK_RIGHT
                    : c == 'a' ? CB_MK_ACTION : c == 'q' ? CB_MK_QUIT : 0;
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) { in.typed[0] = (char)(c | (c >= 'A' ? 0x20 : 0)); in.typed[1] = 0; }
        } else {
            float fx, fy;
            SDL_MouseButtonFlags b = SDL_GetMouseState(&fx, &fy);
            const bool *k = SDL_GetKeyboardState(NULL);
            if (SDL_GetWindowFlags(a->win) & SDL_WINDOW_MOUSE_FOCUS) {
                to_screen(a, fx, fy, &in.mx, &in.my);
                in.keys |= CB_MK_MOUSE;
            }
            if (k[SDL_SCANCODE_LEFT] || (set_wasd && k[SDL_SCANCODE_A])) in.keys |= CB_MK_LEFT;    /* WASD: ours */
            if (k[SDL_SCANCODE_RIGHT] || (set_wasd && k[SDL_SCANCODE_D])) in.keys |= CB_MK_RIGHT;
            if (k[SDL_SCANCODE_UP] || (set_wasd && k[SDL_SCANCODE_W])) in.keys |= CB_MK_UP;
            if (k[SDL_SCANCODE_DOWN] || (set_wasd && k[SDL_SCANCODE_S])) in.keys |= CB_MK_DOWN;
            if (k[SDL_SCANCODE_SPACE] || (b & SDL_BUTTON_LMASK)) in.keys |= CB_MK_ACTION;
            if (k[SDL_SCANCODE_ESCAPE] || k[SDL_SCANCODE_END]) in.keys |= CB_MK_QUIT;
        }
        cb_maze_sfx fx[8];
        int nfx = 0;
        state = cb_maze_step(m, &in, fx, &nfx);
        for (int i = 0; i < nfx; i++) {
            int s = fx[i].sound;
            if (s == CB_MS_MUSIC_STOP) {
                for (int k = 0; k < nv;) if (v[k].loop) v[k] = v[--nv]; else k++;
            } else if (s > 0 && s < CB_MS_COUNT && snd[s] && nv < 16)
                v[nv++] = (voice){snd[s], sndn[s], 0, ds_gain(fx[i].volume), 0};
        }
        if (cb_maze_recentre(m)) warp_to(a, 320, 240);
        memset(pix, 0, sizeof pix);
        cb_maze_render(m, pix, pal);
        for (int i = 0; i < W * H; i++) {
            const u8 *c = pal + 3 * pix[i];
            a->screen[i] = (u32)c[0] << 16 | (u32)c[1] << 8 | c[2];
        }
        present(a);
        if (a->dump_dir && frame % 5 == 0) {
            char path[1024];
            snprintf(path, sizeof path, "%s/maze%05d.bmp", a->dump_dir, frame);
            SDL_Surface *s = SDL_CreateSurfaceFrom(W, H, SDL_PIXELFORMAT_XRGB8888, a->screen, W * 4);
            if (s) { SDL_SaveBMP(s, path); SDL_DestroySurface(s); }
        }
        frame++;
        maze_audio(a, v, &nv, RATE / 15, &scene_i);
        next += SDL_NS_PER_SECOND / 15;                      /* 0x422730 sleeps out 67 ms a frame */
        Uint64 now = SDL_GetTicksNS();
        if (next > now) SDL_DelayNS(next - now);
        else next = now;
    }
    if (state == CB_MAZE_CAUGHT && !a->quit) {
        /* 0x4226FF: after the shake gb.exe holds the red view, 34 ms at a time, until the scream (mazehowl2,
           0x4428E4 = 0x444A2C) has finished.  Then ours: half a second's fade to black, not the original's cut. */
        size_t left = 0;
        for (int k = 0; k < nv; k++)
            if (!v[k].loop && v[k].n - v[k].pos > left) left = v[k].n - v[k].pos;
        int fade = 8, frames = (int)((left + RATE / 15 - 1) / (RATE / 15));
        if (frames > 75) frames = 75;
        frames += fade;
        for (int f = 0; f < frames && !a->quit; f++) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) { if (ev.type == SDL_EVENT_QUIT) a->quit = 1; else window_event(a, &ev); }
            int left_f = frames - f;
            float g = left_f >= fade ? 1.0f : (float)(left_f - 1) / fade;
            for (int i = 0; i < W * H; i++) {
                const u8 *c = pal + 3 * pix[i];
                a->screen[i] = (u32)(c[0] * g) << 16 | (u32)(c[1] * g) << 8 | (u32)(c[2] * g);
            }
            present(a);
            maze_audio(a, v, &nv, RATE / 15, &scene_i);
            next += SDL_NS_PER_SECOND / 15;
            Uint64 now = SDL_GetTicksNS();
            if (next > now) SDL_DelayNS(next - now);
            else next = now;
        }
    }
    cb_vm_cut_once(a->vm, hv0.t);                           /* what played on in the maze doesn't play again */
    int exitno = state == CB_MAZE_EXIT ? cb_maze_exit(m) : -1, w = cb_maze_won(m), tokens = cb_maze_tokens(m);
    SDL_Log("maze over: %s, exit %d, tokens %d, %s", state == CB_MAZE_EXIT ? "left" : state == CB_MAZE_CAUGHT ?
            "caught" : "quit", exitno, tokens, w ? "won" : "not won");
    cb_maze_free(m);
    free(tex); free(maz); free(mus);
    for (int i = 1; i < CB_MS_COUNT; i++) free(snd[i]);
    a->real0 = SDL_GetTicksNS();                            /* the scenes' clock carries on from here */
    { cb_vm_view hv; cb_vm_view_info(a->vm, &hv); a->vm0 = hv.t; }
    return cb_vm_maze_end(a->vm, exitno, w, tokens);
}

/* --- save slots (src/core/cb_slots.c) */

static int slot_write(void *ctx, int slot, const char *label, const u8 *blob, size_t n)
{
    (void)ctx;
    return cb_slot_write(save_dir, slot, label, blob, n);
}
static int slot_read(void *ctx, int slot, char *label, size_t labelsz, u8 **blob, size_t *n)
{
    (void)ctx;
    return cb_slot_read(save_dir, slot, label, labelsz, blob, n);
}

/* the window's icons, a size for each place (title bar, taskbar and Alt+Tab), from the launcher's icon.ico (--icon) */
static void set_icon(SDL_Window *win, const char *path)
{
#ifdef _WIN32
    HWND w = SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    wchar_t p[1024];
    if (!w || !MultiByteToWideChar(CP_UTF8, 0, path, -1, p, 1024)) return;
    for (int big = 0; big < 2; big++) {
        int n = GetSystemMetrics(big ? SM_CXICON : SM_CXSMICON);
        HANDLE i = LoadImageW(NULL, p, IMAGE_ICON, n, n, LR_LOADFROMFILE);
        if (i) SendMessageW(w, WM_SETICON, big ? ICON_BIG : ICON_SMALL, (LPARAM)i);
        else SDL_Log("icon %s (%d): error %lu", path, n, GetLastError());
    }
#else
    ico_window(win, path);
#endif
}

int main(int argc, char **argv)
{
    setlocale(LC_CTYPE, ".UTF-8");                      /* SDL gives UTF-8 paths: fopen must take them as such */
    if (argc < 2) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "ChaosBumps Engine",
                                 "Usage: chaosbumps DATADIR [SCENE.gsf [SCROLL]]\n"
                                 "DATADIR holds the game's disk1.cfs and disk2.cfs.", NULL);
        return 1;
    }
    static app a;
    if (open_data(&a, argv[1]) || !a.nscenes) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ChaosBumps Engine", "No game archives found there.", NULL);
        return 1;
    }
    SDL_SetAppMetadata(TITLE, NULL, NULL);                  /* the name the volume mixer shows */
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
#ifdef __APPLE__
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");    /* half the usual wait */
#endif
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, RATE};
        a.audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (a.audio) SDL_ResumeAudioStreamDevice(a.audio);
    }
    if (!a.audio) SDL_Log("no sound: %s", SDL_GetError());
    if (!SDL_CreateWindowAndRenderer(TITLE, W * 2, H * 2, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &a.win, &a.ren)) {
        fprintf(stderr, "window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderLogicalPresentation(a.ren, W, H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    a.tex = SDL_CreateTexture(a.ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
    SDL_SetTextureScaleMode(a.tex, SDL_SCALEMODE_PIXELART);        /* even pixels at sizes that aren't a whole multiple */
    a.screen = calloc((size_t)W * H, 4);
    SDL_HideCursor();                           /* the game draws its own hand */

    a.vm = cb_vm_new(open_file, &a, FPS);
    cb_vm_set_log(a.vm, log_line, NULL);
    cb_vm_set_on_frame(a.vm, on_frame, &a);
    cb_vm_set_video_free(a.vm, video_freed, &a);
    cb_vm_set_follow(a.vm, 1);
    int pos = 0;
    const char *first = "entry.gsf";
    int scroll = 0, want_full = -1;
    const char *maze_now = NULL;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--256")) a.colour256 = 1;
        else if (!strcmp(argv[i], "--windowed")) want_full = 0;     /* this run only, not remembered */
        else if (!strcmp(argv[i], "--fullscreen")) want_full = 1;
        else if (!strcmp(argv[i], "--sharp")) a.sharp = 1;
        else if (!strcmp(argv[i], "--stall") && i + 1 < argc) a.stall = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--raw") && i + 1 < argc) a.raw = fopen(argv[++i], "wb");
        else if (!strcmp(argv[i], "--pan") && i + 1 < argc && a.npans < 16) {
            const char *at = strchr(argv[++i], '@');
            if (sscanf(argv[i], "%d,%d", &a.pans[a.npans].dx, &a.pans[a.npans].frames) == 2 && at) {
                a.pans[a.npans].ms = atof(at + 1);
                a.npans++;
            }
        } else if (!strcmp(argv[i], "--maze-keys") && i + 1 < argc) a.maze_keys = argv[++i];
        else if (!strcmp(argv[i], "--maze-at") && i + 1 < argc) a.maze_at = argv[++i];
        else if (!strcmp(argv[i], "--maze") && i + 1 < argc) maze_now = argv[++i];  /* FILE.maz,DROP (tests) */
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) {
            static char dir[1024];
            snprintf(dir, sizeof dir, "%s", argv[++i]);
            char *c = strrchr(dir, ',');
            if (c) { *c = 0; a.dump_every = atof(c + 1); }
            if (a.dump_every <= 0) a.dump_every = 1000;
            a.dump_dir = dir;
        }
        else if (!strcmp(argv[i], "--icon") && i + 1 < argc) set_icon(a.win, argv[++i]);
        else if (!strcmp(argv[i], "--saves") && i + 1 < argc) {
            snprintf(save_dir, sizeof save_dir, "%s", argv[++i]);
            size_t l = strlen(save_dir);
            if (l && save_dir[l - 1] != '/' && save_dir[l - 1] != '\\' && l + 1 < sizeof save_dir) strcat(save_dir, "/");
        } else if (!strcmp(argv[i], "--key") && i + 1 < argc && a.nclicks < 32) {     /* NAME@MS: a key (tests) */
            cb_vm_input *e = &a.clicks[a.nclicks++];
            e->kind = CB_IN_KEY;
            char nm[32];
            const char *at = strchr(argv[++i], '@');
            snprintf(nm, sizeof nm, "%.*s", at ? (int)(at - argv[i]) : (int)strlen(argv[i]), argv[i]);
            e->ms = at ? atof(at + 1) : 0;
            e->x = !SDL_strcasecmp(nm, "ESC") ? 0x1B : !SDL_strcasecmp(nm, "ENTER") ? 0x0D : !SDL_strcasecmp(nm, "BS") ? 8
                 : !SDL_strcasecmp(nm, "END") ? 0x23 : !SDL_strcasecmp(nm, "SPACE") ? 0x20
                 : strlen(nm) == 1 ? SDL_toupper((unsigned char)nm[0]) : 0;
            if (!e->x) a.nclicks--;
        }
        else if ((!strcmp(argv[i], "--click") || !strcmp(argv[i], "--move")) && i + 1 < argc && a.nclicks < 32) {
            cb_vm_input *e = &a.clicks[a.nclicks++];
            e->kind = argv[i][2] == 'c' ? CB_IN_CLICK : CB_IN_MOVE;
            const char *at = strchr(argv[++i], '@');
            e->ms = at ? atof(at + 1) : 0;
            if (sscanf(argv[i], "%d,%d", &e->x, &e->y) != 2) a.nclicks--;
        } else if (pos == 0) { first = argv[i]; pos++; }
        else if (pos == 1) { scroll = atoi(argv[i]); pos++; }
    }
    if (!save_dir[0]) {                         /* the user's own folder, e.g. %APPDATA%\ChaosBumps\HorrorLand\ */
        char *pref = SDL_GetPrefPath("ChaosBumps", "HorrorLand");
        if (pref) { snprintf(save_dir, sizeof save_dir, "%s", pref); SDL_free(pref); }
    }
    settings_load();
    if (!set_fullcolour) a.colour256 = 1;             /* --256 and --sharp are for one run, not remembered */
    if (!set_smoothactors) a.sharp = 1;
    if (want_full < 0) want_full = set_fullscreen;    /* as it was left last time */
    if (want_full) SDL_SetWindowFullscreen(a.win, true);
    if (a.npans || a.nclicks || a.maze_keys || a.dump_dir || a.raw)
        set_mouselock = 0;                          /* scripted test runs never hold the developer's mouse (not saved) */
    mouse_lock_update(&a);
    cb_vm_set_slots(a.vm, slot_read, slot_write, NULL);
    for (int s = 0; s < a.nscenes; s++)
        if (!SDL_strcasecmp(a.scenes[s], first)) a.cur = s;
    a.want_scene = -1;
    a.shell_t = -1;
    a.real0 = SDL_GetTicksNS();
    result(&a, cb_vm_start(a.vm, first, scroll));
    if (maze_now) {                             /* --maze FILE.maz,DROP: straight into a maze from SCENE */
        char mz[64];
        int drop = 0;
        const char *c = strchr(maze_now, ',');
        snprintf(mz, sizeof mz, "%.*s", c ? (int)(c - maze_now) : (int)strlen(maze_now), maze_now);
        if (c) drop = atoi(c + 1);
        result(&a, cb_vm_goto_maze(a.vm, mz, drop));
    }

    while (!a.quit) {
        if (a.maze_pending) {
            a.maze_pending = 0;
            result(&a, run_maze(&a));
            continue;
        }
        if (a.want_scene >= 0) {
            int s = a.want_scene;
            a.want_scene = -1; a.halted = 0;
            result(&a, cb_vm_start(a.vm, a.scenes[s], a.want_scroll));
            continue;
        }
        if (a.halted) {                         /* nothing more runs: keep showing the last picture */
            events(&a);
            render(&a);
            present(&a);
            SDL_DelayNS(SDL_NS_PER_SECOND / FPS);
            a.halt_t += 1000.0 / FPS;           /* sounds already playing still play out */
            mix_to(&a, a.halt_t);
            continue;
        }
        { cb_vm_view hv; cb_vm_view_info(a.vm, &hv); a.halt_t = hv.t; }
        if (a.next_click < a.nclicks) {
            cb_vm_view v;
            cb_vm_view_info(a.vm, &v);
            if (v.t >= a.clicks[a.next_click].ms) {
                result(&a, cb_vm_send(a.vm, &a.clicks[a.next_click++]));
                continue;
            }
        }
        if (a.ninq) {                           /* one button (or leave) a turn: each may start a script */
            cb_vm_input e = a.inq[0];
            memmove(a.inq, a.inq + 1, --a.ninq * sizeof *a.inq);
            result(&a, cb_vm_send(a.vm, &e));
            continue;
        }
        warp(&a);
        int d = key_pan(&a);
        if (a.npans) {
            cb_vm_view v;
            cb_vm_view_info(a.vm, &v);
            for (int k = 0; k < a.npans; k++)
                if (v.t >= a.pans[k].ms && a.pans[k].frames > 0) { d += a.pans[k].dx; a.pans[k].frames--; }
        }
        if (d) cb_vm_scroll_by(a.vm, d);
        {   /* the tank game reads the arrows and Shift as they are held (GetAsyncKeyState); WASD as well is ours
             * (the developer's request, 12 December 2026).  Space fires through the scene's KEY_SPACE, as in the original. */
            const bool *ks = SDL_GetKeyboardState(NULL);
            cb_vm_set_keys(a.vm, (ks[SDL_SCANCODE_LEFT] || (set_wasd && ks[SDL_SCANCODE_A]) ? CB_TANK_LEFT : 0)
                                 | (ks[SDL_SCANCODE_RIGHT] || (set_wasd && ks[SDL_SCANCODE_D]) ? CB_TANK_RIGHT : 0)
                                 | (ks[SDL_SCANCODE_UP] || (set_wasd && ks[SDL_SCANCODE_W]) ? CB_TANK_UP : 0)
                                 | (ks[SDL_SCANCODE_DOWN] || (set_wasd && ks[SDL_SCANCODE_S]) ? CB_TANK_DOWN : 0)
                                 | (ks[SDL_SCANCODE_LSHIFT] || ks[SDL_SCANCODE_RSHIFT] ? CB_TANK_SHIFT : 0));
        }
        result(&a, cb_vm_step(a.vm));
    }
    if (a.audio) SDL_DestroyAudioStream(a.audio);
    cb_vm_free(a.vm);
    for (int i = 0; i < NCACHE; i++) cb_vdec_free(a.cache[i].d);
    free(a.acc);
    free(a.pcm);
    if (a.raw) fclose(a.raw);
    free(a.lut);
    free(a.screen);
    for (int k = 0; k < a.narc; k++) cb_fsh2_close(&a.arc[k]);
    SDL_DestroyTexture(a.tex);
    SDL_DestroyRenderer(a.ren);
    SDL_DestroyWindow(a.win);
    SDL_Quit();
    return 0;
}
