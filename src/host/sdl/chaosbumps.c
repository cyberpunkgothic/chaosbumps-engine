/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The ChaosBumps player (SDL3).  First stage: a scene viewer over the game's own archives.
 *
 *   chaosbumps DATADIR [SCENE.gsf [SCROLL]]
 *
 * DATADIR holds the game's disk1.cfs / disk2.cfs (the CD's DATA folder).  Keys: Left / Right (or the
 * pointer at a screen edge) pan 8 px a frame, PageUp / PageDown go to the previous / next scene, F11 or
 * Alt+Enter toggle full screen, Escape quits.  The loop runs at a fixed 30 fps (doc/formats.md, the frame-rate
 * decision). */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cb_fsh2.h"
#include "cb_gsf.h"
#include "cb_view.h"

#define FPS 30
#define PAN 8

typedef struct game {
    cb_fsh2 arc[4];
    int narc;
    /* scene names, from every archive */
    const cb_fsh2_entry **scenes;
    int *scene_arc;
    int nscenes, cur;
    cb_gsf gsf;
    cb_obj *sc;
    int scroll, loaded;
    u8 *view;
    u32 *rgba;
} game;

static int has_ext(const char *n, const char *ext)
{
    size_t a = strlen(n), b = strlen(ext);
    return a >= b && !SDL_strcasecmp(n + a - b, ext);
}

static int open_data(game *g, const char *dir)
{
    for (int k = 1; k <= 4; k++) {
        char p[1024];
        snprintf(p, sizeof p, "%s/disk%d.cfs", dir, k);
        if (!cb_fsh2_open(&g->arc[g->narc], p))
            g->narc++;
    }
    if (!g->narc)
        return -1;
    int cap = 0;
    for (int a = 0; a < g->narc; a++)
        cap += (int)g->arc[a].count;
    g->scenes = calloc(cap, sizeof *g->scenes);
    g->scene_arc = calloc(cap, sizeof *g->scene_arc);
    for (int a = 0; a < g->narc; a++)
        for (u32 i = 0; i < g->arc[a].count; i++) {
            const cb_fsh2_entry *e = &g->arc[a].ents[i];
            if (!has_ext(e->name, ".gsf"))
                continue;
            int dup = 0;
            for (int s = 0; s < g->nscenes && !dup; s++)
                dup = !SDL_strcasecmp(g->scenes[s]->name, e->name);
            if (dup)
                continue;
            g->scenes[g->nscenes] = e;
            g->scene_arc[g->nscenes++] = a;
        }
    return 0;
}

static int find_scene(game *g, const char *name)
{
    for (int s = 0; s < g->nscenes; s++)
        if (!SDL_strcasecmp(g->scenes[s]->name, name))
            return s;
    return -1;
}

static void load_scene(game *g, int s, int scroll)
{
    if (g->loaded)
        cb_gsf_free(&g->gsf);
    g->loaded = 0; g->sc = NULL;
    g->cur = s;
    size_t n;
    u8 *d = cb_fsh2_read(&g->arc[g->scene_arc[s]], g->scenes[s], &n);
    if (!d || cb_gsf_load(&g->gsf, d, n)) {
        SDL_Log("%s: %s", g->scenes[s]->name, d ? g->gsf.err : "cannot read");
        if (d && !g->gsf.file)
            free(d);
        return;
    }
    g->loaded = 1;
    g->sc = cb_gsf_scene(&g->gsf);
    if (g->sc)
        cb_gsf_link(&g->gsf, g->sc);
    g->scroll = scroll;
}

static int pan_width(const game *g)
{
    return g->sc && g->sc->pixels && g->sc->w > CB_SCREEN_W ? (int)g->sc->w : 0;
}

static void draw(game *g, SDL_Texture *tex)
{
    memset(g->rgba, 0, CB_SCREEN_W * CB_SCREEN_H * 4);
    if (g->sc && g->sc->h && g->sc->h <= CB_SCREEN_H) {
        int h = (int)g->sc->h, top = (CB_SCREEN_H - h) / 2;
        cb_view(g->sc, g->scroll, g->view, NULL, NULL);
        const u8 *pal = g->sc->palette;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < CB_SCREEN_W; x++) {
                const u8 *c = pal + 3 * g->view[y * CB_SCREEN_W + x];
                g->rgba[(top + y) * CB_SCREEN_W + x] = 0xFF000000u | (u32)c[0] << 16 | (u32)c[1] << 8 | c[2];
            }
    }
    SDL_UpdateTexture(tex, NULL, g->rgba, CB_SCREEN_W * 4);
}

static void set_title(SDL_Window *w, const game *g)
{
    char t[160];
    snprintf(t, sizeof t, "ChaosBumps Engine - %s (scroll %d)", g->scenes[g->cur]->name, g->scroll);
    SDL_SetWindowTitle(w, t);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "ChaosBumps Engine",
                                 "Usage: chaosbumps DATADIR [SCENE.gsf [SCROLL]]\n"
                                 "DATADIR holds the game's disk1.cfs and disk2.cfs.", NULL);
        return 1;
    }
    static game g;
    if (open_data(&g, argv[1]) || !g.nscenes) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ChaosBumps Engine", "No game archives found there.", NULL);
        return 1;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win;
    SDL_Renderer *ren;
    if (!SDL_CreateWindowAndRenderer("ChaosBumps Engine", CB_SCREEN_W * 2, CB_SCREEN_H * 2, SDL_WINDOW_RESIZABLE,
                                     &win, &ren)) {
        fprintf(stderr, "window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderLogicalPresentation(ren, CB_SCREEN_W, CB_SCREEN_H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(ren, 1);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING,
                                         CB_SCREEN_W, CB_SCREEN_H);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    g.view = malloc(CB_SCREEN_W * CB_SCREEN_H);
    g.rgba = malloc(CB_SCREEN_W * CB_SCREEN_H * 4);

    int s = argc > 2 ? find_scene(&g, argv[2]) : find_scene(&g, "wv100.gsf");
    if (s < 0)
        s = 0;
    load_scene(&g, s, argc > 3 ? atoi(argv[3]) : 0);

    Uint64 next = SDL_GetTicksNS();
    const Uint64 step = SDL_NS_PER_SECOND / FPS;
    int run = 1, dirty = 1;
    while (run) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT)
                run = 0;
            else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode k = ev.key.key;
                if (k == SDLK_ESCAPE)
                    run = 0;
                else if (k == SDLK_PAGEDOWN || k == SDLK_PAGEUP) {
                    int n = (g.cur + (k == SDLK_PAGEDOWN ? 1 : g.nscenes - 1)) % g.nscenes;
                    load_scene(&g, n, 0);
                    dirty = 1;
                } else if (k == SDLK_F11 || (k == SDLK_RETURN && (ev.key.mod & SDL_KMOD_ALT))) {
                    SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN));
                }
            }
        }
        /* one 30 fps frame */
        int pw = pan_width(&g), dir = 0;
        const bool *keys = SDL_GetKeyboardState(NULL);
        if (keys[SDL_SCANCODE_LEFT]) dir = -1;
        if (keys[SDL_SCANCODE_RIGHT]) dir = 1;
        if (!dir && (SDL_GetWindowFlags(win) & SDL_WINDOW_MOUSE_FOCUS)) {
            float mx, my;
            SDL_GetMouseState(&mx, &my);
            float lx, ly;
            SDL_RenderCoordinatesFromWindow(ren, mx, my, &lx, &ly);
            if (lx >= 0 && lx < 20) dir = -1;
            else if (lx >= CB_SCREEN_W - 20 && lx < CB_SCREEN_W) dir = 1;
        }
        if (pw && dir) {
            g.scroll = (g.scroll + dir * PAN + pw) % pw;
            dirty = 1;
        }
        if (dirty) {
            draw(&g, tex);
            set_title(win, &g);
            dirty = 0;
        }
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        next += step;
        Uint64 now = SDL_GetTicksNS();
        if (next > now)
            SDL_DelayNS(next - now);
        else if (now - next > step * 4)
            next = now;                     /* fell far behind: don't race to catch up */
    }
    if (g.loaded)
        cb_gsf_free(&g.gsf);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
