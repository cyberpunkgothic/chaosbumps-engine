/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The importer: finds the games in a disc image, a folder, or a disc in a drive (a drive is just a folder,
 * "E:\"), and copies the files they need into the Games folder.  The original is only ever read.  doc/frontend.md. */
#ifndef CB_IMPORT_H
#define CB_IMPORT_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

enum { CB_HL, CB_CI, CB_MU, CB_SS, CB_NGAMES };
#define CB_ICON_FILE L"icon.ico"         /* in a game's folder; made by the launcher (cb_art.c) */
#define CB_PATH 1024

typedef struct cb_source cb_source;

typedef struct cb_report {
    wchar_t error[512];         /* why it failed; empty if it didn't */
    wchar_t note[1024];         /* files that differ from the release we know, one per line */
    int ndiffer, nfiles;
    unsigned long long bytes;
} cb_report;

/* called as files are copied; non-zero return = cancel */
typedef int (*cb_progress)(void *ctx, unsigned long long done, unsigned long long total, const char *file);

/* asks for a disc that isn't in the sources, once the rest is copied (both discs may go in the same drive).  Returns
 * a source, which the import closes, or NULL = cancel.  again = the last one given wasn't the right disc. */
typedef cb_source *(*cb_need_disc)(void *ctx, int disc, int again);

extern const wchar_t *const CB_GAME_NAME[CB_NGAMES];       /* full title */
extern const wchar_t *const CB_GAME_DIR[CB_NGAMES];        /* folder name, in Games and in %APPDATA%\ChaosBumps */

/* an ISO (or raw .bin/.img, or a .cue naming one), or a folder or drive; NULL and ERR if it can't be read */
cb_source *cb_source_open(const wchar_t *path, wchar_t *err, size_t nerr);
void cb_source_close(cb_source *s);
extern volatile LONG cb_scan_stop;      /* set to 1 to cut short a long folder search (another thread's) */

/* the discs of game G in these sources: bit 0 = disc 1, bit 1 = disc 2.  Complete = cb_import_discs(g). */
int cb_import_find(int g, cb_source *const *src, int nsrc);
int cb_import_discs(int g);

/* copy G into GAMES\<name>; 0 = done, 1 = cancelled, -1 = failed.  Unless it's done, what this run copied is taken
 * away again.  A game that's already imported has to be removed first.  nd may be NULL: then all discs must be there. */
int cb_import_run(int g, cb_source *const *src, int nsrc, const wchar_t *games, cb_progress pf, cb_need_disc nd,
                  void *ctx, cb_report *r);

int cb_import_have(int g, const wchar_t *games);            /* imported, and its files are there? */
int cb_import_remove(int g, const wchar_t *games, cb_report *r);    /* deletes only what the import copied */
int cb_import_defaults(int g, const wchar_t *settings);     /* fullscreen=1 unless settings.ini already says */
void cb_import_path(int g, const wchar_t *games, wchar_t *out, size_t n);

#endif
