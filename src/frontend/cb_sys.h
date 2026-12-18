/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* What the launcher does differently on each system: cb_sys_win.c, and cb_sys_unix.c for macOS and Linux. */
#ifndef CB_SYS_H
#define CB_SYS_H

#include "cb_art.h"

/* where the programs are, and where Games and the manual go beside them: the same folder, but a Mac's programs are
 * inside the app and the rest is beside it.  Both end in '\'. */
void cb_sys_folders(wchar_t *exe, wchar_t *beside);
int cb_sys_user_data(wchar_t *settings, wchar_t *games);    /* this user's own places for them; 0 = none */
int cb_sys_manual(const wchar_t *beside, wchar_t *out);     /* 0 = it isn't there */
int cb_sys_player(int game, const wchar_t *exe, wchar_t *out);  /* the game's program; 0 = it isn't there */

/* the window; WM_DEVICECHANGE comes with WP = CB_DISC_CHANGE when a disc may have been put in or taken out */
HWND cb_sys_window(WNDPROC proc, const wchar_t *title, int hidden);
int cb_sys_hand_over(int game, UINT play_message);          /* the launcher is open already: passed on to it, 1 */
void cb_sys_room(HWND w, int *width, int *height);          /* its screen's, in pixels */
void cb_sys_place(HWND w, int cw, int ch);                  /* that size, in the middle of it */
int cb_sys_disc_changed(WPARAM wp);
cb_image *cb_sys_icon(int n);                               /* the launcher's own, N pixels across */

int cb_sys_discs(wchar_t (*path)[CB_PATH], int n);          /* the drives, or the discs that are in */
int cb_sys_browse(HWND w, int folder, wchar_t *out);        /* the system's box for choosing one; 1 = chosen */
void cb_sys_open(HWND w, const wchar_t *path);

void cb_sys_plain(wchar_t *path);                           /* as the old games' programs can take it */
HANDLE cb_sys_run(const wchar_t *const *argv);              /* start a program; NULL = GetLastError says why not */

/* The icon of game K on the desktop, which runs us with --play.  OP: 'f' is there one, 'm' make it, 'd' delete it; 1 =
 * there is / it worked.  Only ours are ever touched, not others of the same name.  TEST: the folder to use instead. */
int cb_sys_desk_icon(int k, int op, const wchar_t *name, const wchar_t *gdir, const wchar_t *settings, const wchar_t *test);

#endif
