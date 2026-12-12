/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
 *
 * The 3D maze game (HorrorLand's sewers and the mummy's tomb): gb.exe's "Merlin" engine, rewritten.
 * The rules (movement, collision, tokens, switches, exits, the beast) follow gb.exe's code (doc/maze.md);
 * the renderer is our own, matched to the original's 640 x 348 view, 60 degree field of view and
 * 64-step distance shading. */
#ifndef CB_MAZE_INCLUDED
#define CB_MAZE_INCLUDED

#include "cb_types.h"

#define CB_MAZE_W 640
#define CB_MAZE_H 480
#define CB_MAZE_TOP 66                      /* the 3D view's rows: 66 .. 413 */
#define CB_MAZE_ROWS 348

typedef struct cb_maze cb_maze;

enum { CB_MAZE_PLAYING, CB_MAZE_QUIT, CB_MAZE_EXIT, CB_MAZE_CAUGHT };

enum {                                      /* cb_maze_input.keys */
    CB_MK_LEFT = 1, CB_MK_RIGHT = 2, CB_MK_UP = 4, CB_MK_DOWN = 8,
    CB_MK_ACTION = 16,                      /* Space or the primary mouse button */
    CB_MK_QUIT = 32,                        /* Esc or End */
    CB_MK_MOUSE = 64                        /* mx, my are valid (the pointer is in the window) */
};

typedef struct {
    int mx, my;                             /* the pointer, 640 x 480 */
    unsigned keys;
    char typed[16];                         /* letters and digits pressed this frame, lower case, NUL-ended:
                                               the "fizbin" cheat (0x422150) */
} cb_maze_input;

typedef struct {
    int sound;                              /* a sound to start: CB_MS_* */
    int volume;                             /* its DirectSound volume (0 = full, -1000 quieter) */
} cb_maze_sfx;

enum { CB_MS_NONE, CB_MS_BEEP, CB_MS_DOOR, CB_MS_HOWL1, CB_MS_HOWL2, CB_MS_HOWL3, CB_MS_HOWL4,
       CB_MS_SWITCH, CB_MS_WIN, CB_MS_COUNT,
       CB_MS_MUSIC_STOP = 100 /* not a sound: stop the music */ };
extern const char *const cb_maze_sound_names[CB_MS_COUNT];

/* tex / maz: the files' bytes (kept by the caller while the maze lives).  drop: the start point
 * (PLAYER_<drop>).  mummy: maze10's rules.  won: won before (no tokens; the locked exit doors open).
 * Returns NULL and fills err on failure. */
cb_maze *cb_maze_new(const u8 *tex, size_t texn, const u8 *maz, size_t mazn, int drop, int mummy, int won,
                     char *err, size_t errn);
void cb_maze_free(cb_maze *m);

/* One 15 fps frame.  Returns CB_MAZE_*; sounds started this frame go to sfx (up to 8, n returned in *nsfx). */
int cb_maze_step(cb_maze *m, const cb_maze_input *in, cb_maze_sfx *sfx, int *nsfx);

/* Draws the view into pix (640 x 480, 8-bit; rows outside the view are left alone) and gives the palette. */
void cb_maze_render(cb_maze *m, u8 *pix, u8 pal[768]);

int cb_maze_tokens(const cb_maze *m);       /* tokens picked up so far */
int cb_maze_exit(const cb_maze *m);         /* the exit's number once CB_MAZE_EXIT */
int cb_maze_won(const cb_maze *m);          /* at the end: every token taken (maze10: left by an exit) */
int cb_maze_recentre(const cb_maze *m);     /* the last step asked for the pointer to go back to (320, 240) */
int cb_maze_cheat(const cb_maze *m);        /* "fizbin" has been typed in this maze */

/* testing: put the player somewhere */
void cb_maze_place(cb_maze *m, int x, int y, int angle);
void cb_maze_where(const cb_maze *m, int *x, int *y, int *angle);
void cb_maze_debug(const cb_maze *m, char *out, size_t n);
void cb_maze_seed(cb_maze *m, u32 seed);  /* the beasts' dice (rand()); 1 unless set */

#endif
