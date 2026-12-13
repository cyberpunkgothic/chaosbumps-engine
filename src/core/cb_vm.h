/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The scene runner: scripts, objects, the purse, overlay and full-screen video timing, the sound objects
 * (doc/formats.md, "Running a scene"; reference: tools/hlvm.py, which this follows line for line so that the
 * two print the same log). */
#ifndef CB_VM_H
#define CB_VM_H

#include "cb_types.h"

typedef struct cb_vm cb_vm;

enum { CB_FILE_GSF, CB_FILE_GVD, CB_FILE_PCM };

/* Open a game file by name, case-insensitively: malloc'd bytes (the VM frees them) and the file's real name,
 * or NULL if there is none. */
typedef u8 *(*cb_vm_open_fn)(void *ctx, int kind, const char *name, size_t *size, char *real, size_t realsz);

enum { CB_VM_OK = 0, CB_VM_STOP = 1, CB_VM_ERROR = 2 };

/* Input for cb_vm_run_for, at a time from the start of the run (ms). */
enum { CB_IN_NAME, CB_IN_CLICK, CB_IN_MOVE, CB_IN_DOWN, CB_IN_UP, CB_IN_SCROLL /* x = dx (tests: a player's pan) */,
       CB_IN_LEAVE /* the mouse left the window: no edge scrolling until it moves again (ours) */,
       CB_IN_KEY /* a key went down: x = its Windows virtual-key code (0x1B Escape, 0x0D Enter, 8 Backspace,
                    0x23 End, 0x20 Space, '0'-'9', 'A'-'Z') */ };
typedef struct cb_vm_input {
    int kind;
    u32 name;                   /* CB_IN_NAME: click this object (BACKGROUND = the background) */
    int x, y;
    double ms;
} cb_vm_input;

cb_vm *cb_vm_new(cb_vm_open_fn open, void *ctx, double fps);
void cb_vm_free(cb_vm *vm);

/* Log lines ("%8.0f ms  ..."), by default to stdout. */
void cb_vm_set_log(cb_vm *vm, void (*fn)(void *ctx, const char *line), void *ctx);
/* Called after every drawn frame (pan steps and purse slides included). */
void cb_vm_set_on_frame(cb_vm *vm, void (*fn)(cb_vm *vm, void *ctx), void *ctx);

/* Load a scene and run its start-up code.  CB_VM_STOP: the scene is over (cb_vm_stop_text says why). */
int cb_vm_load(cb_vm *vm, const char *name, int scroll);
/* Run ms milliseconds of frames with the given input (sorted by time here). */
int cb_vm_run_for(cb_vm *vm, double ms, const cb_vm_input *in, int nin);

const char *cb_vm_stop_text(const cb_vm *vm);  /* e.g. ('goto', 0, 'wv100.gsf', 1256) */
enum { CB_STOP_NONE, CB_STOP_GOTO, CB_STOP_VIDEO_END, CB_STOP_SHELL, CB_STOP_STOP,
       CB_STOP_MAZE /* follow: the next scene is a 3D maze (.maz): stop.scene = it, stop.scroll = the drop;
                       the host plays it (cb_maze.h) and then calls cb_vm_maze_end */,
       CB_STOP_QUIT /* QUIT in the options menu */ };
typedef struct cb_vm_stop {
    int kind;
    char video[64], scene[64];  /* goto: the transition ("" = none), the scene */
    int scroll;
} cb_vm_stop;
const cb_vm_stop *cb_vm_stop_info(const cb_vm *vm);

/* The maze stopped at: won before (it then has no tokens and its locked exit doors are open)? */
int cb_vm_maze_won_before(const cb_vm *vm);
/* The maze is over (0x422900): exitno = the exit taken, -1 = quit or caught; won = cb_maze_won; tokens = taken.
 * Sets the mazes-won bits and the token count, then loads where the exit leads (-1: back to the scene the
 * drop left).  Returns as cb_vm_start. */
int cb_vm_maze_end(cb_vm *vm, int exitno, int won, int tokens);
/* Tests: stop as if the running scene's script had dropped into maze NAME at DROP (no drop video).  The maze
 * ends back in that scene, or wherever its exit leads.  Returns CB_VM_STOP (a CB_STOP_MAZE). */
int cb_vm_goto_maze(cb_vm *vm, const char *name, int drop);

/* Save slots 0-5 (gb.exe kept them in the registry; the host stores them).  read: the slot's label into label
 * ("" if empty) and, when blob is not NULL, its save (malloc'd); 0 = empty or unreadable.  write: 0 = failed. */
typedef int (*cb_vm_slot_read_fn)(void *ctx, int slot, char *label, size_t labelsz, u8 **blob, size_t *n);
typedef int (*cb_vm_slot_write_fn)(void *ctx, int slot, const char *label, const u8 *blob, size_t n);
void cb_vm_set_slots(cb_vm *vm, cb_vm_slot_read_fn rd, cb_vm_slot_write_fn wr, void *ctx);
/* How many menus are up (0 = playing). */
int cb_vm_menus(const cb_vm *vm);
/* The save gb.exe would write now (0x41F370; tests), malloc'd. */
u8 *cb_vm_save_blob(cb_vm *vm, size_t *n);
const char *cb_vm_error(const cb_vm *vm);
void cb_vm_say(cb_vm *vm, const char *fmt, ...);
/* The names of the scene's hidden objects (flag 2), space-separated, in list order. */
void cb_vm_hidden(cb_vm *vm, char *out, size_t outsz);

/* --- for a player ---------------------------------------------------------------------------------------- */

/* With follow on, cb_vm_start and cb_vm_step carry on through gotos: the transition (a bare .gvd, or a video
 * scene) plays, then its destination loads.  They return CB_VM_STOP only for what is left (shell requests,
 * stop, a video scene that ends with nowhere to go). */
void cb_vm_set_follow(cb_vm *vm, int on);
void cb_vm_set_var(cb_vm *vm, u32 var, long long v);   /* a variable, before the start (tests) */
void cb_vm_set_seed(cb_vm *vm, u32 seed);              /* the script's random numbers (tests; default 1) */
int cb_vm_start(cb_vm *vm, const char *name, int scroll);    /* a scene, or a .gvd as a bare video */
int cb_vm_step(cb_vm *vm);                                   /* one turn of the loop (one drawn frame) */
int cb_vm_send(cb_vm *vm, const cb_vm_input *e);           /* input now (as in cb_vm_run_for) */
int cb_vm_skip_video(cb_vm *vm);        /* Space: end the full-screen video (a transition: see game +0x5C) */

typedef struct cb_vm_view {
    const char *name;
    const struct cb_obj *pic;   /* the scene picture (h = 0 in a video scene) */
    struct cb_obj *const *objs; /* draw order */
    int nobjs, scroll, range, wrap;  /* scroll range = picture width - 640; wrap: goes round */
    struct cb_gvd *video;       /* the full-screen video, or NULL */
    s64 video_frame;
    double t;
    /* the purse: while it slides, pic / objs (the scene) are drawn dy rows down (dy <= 0), clipped to the
     * scene picture's own rows, and the purse below them purse_dy rows down, clipped to its rows; the held
     * object stays where it is (it follows the pointer).  Once open, pic / objs are the purse's. */
    int sliding, dy, purse_dy, purse_open;
    const struct cb_obj *purse_pic;
    struct cb_obj *const *purse_objs;
    int npurse;
    const struct cb_obj *held;
    const u8 *palette;          /* the scene's colours, which the purse is kept in (0x405110) */
    int fade;                   /* op 14's colours: 0 none, 1 red, 2 dark red, 4 brighter (cb_fade_palette) */
    int shake;                  /* op 14's shake: the background (only) this many rows down */
} cb_vm_view;
void cb_vm_view_info(const cb_vm *vm, cb_vm_view *v);
/* A playing, shown overlay: its video and frame. */
int cb_vm_overlay(const cb_vm *vm, const struct cb_obj *o, struct cb_gvd **g, s64 *frame);
int cb_vm_screen_x(cb_vm *vm, const struct cb_obj *o);
void cb_vm_scroll_by(cb_vm *vm, int dx);                  /* tests: a scripted pan (CB_IN_SCROLL) */
/* The pointer where the mouse is now, from inside the frame callback (during a pan or the purse slide, where
 * input waits): no events, just the position the loop reads. */
void cb_vm_pointer(cb_vm *vm, int x, int y);
/* A scene change moved the mouse to the middle of the screen (SetCursorPos(320, 240) in gb.exe): returns 1 once,
 * with where, for the player to move the real mouse. */
int cb_vm_take_warp(cb_vm *vm, int *x, int *y);
/* Keys held now, for the tank game's tick (GetAsyncKeyState in gb.exe): CB_TANK_* bits (cb_tank.h). */
void cb_vm_set_keys(cb_vm *vm, u32 keys);

/* The sound of the run, as hlvm --wav mixes it: output samples [i0, i0 + n) at `rate` (sample i = time
 * i * 1000 / rate ms, nothing after `until`) added into acc. */
void cb_vm_mix(cb_vm *vm, s64 i0, int n, int rate, double until, float *acc);
/* The same for the one-shot sounds only (they play on through a maze), and cutting them at t afterwards. */
void cb_vm_mix_once(cb_vm *vm, s64 i0, int n, int rate, double until, float *acc);
void cb_vm_cut_once(cb_vm *vm, double t);
/* How many ms the one-shot sounds still have to play at t (0 = none). */
double cb_vm_once_left(const cb_vm *vm, double t);
/* To 16 bits: `headroom` dB below the original and a soft limiter (our choice, 6 dB), or 0 = the original's
 * hard clipping.  Returns how many samples were over full scale. */
int cb_mix_out(const float *acc, int n, double headroom, s16 *out);
/* The mix has reached t (ms): sound before then can go (a player calls this; without it every sound is kept). */
void cb_vm_mixed(cb_vm *vm, double t);
/* Told before a video is freed (a player drops its decoder). */
void cb_vm_set_video_free(cb_vm *vm, void (*fn)(void *ctx, struct cb_gvd *g), void *ctx);

/* op 14's colours (0x404E10 / 0x404E50 / 0x404ED0): entries 1-253 changed, 0, 254 and 255 kept */
void cb_fade_palette(int kind, const u8 in[768], u8 out[768]);

u32 cb_hash(const char *s);                     /* gb.exe 0x41B2D0 */

#endif
