/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The Chaos Island host's shared bits (doc/chaosisland.md). */
#ifndef CI_HOST_H
#define CI_HOST_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define UNUSED(x) (void)(x)
#define CI_W 640                                /* the game's screen */
#define CI_H 480

void lg(const char *fmt, ...);                  /* cihost.c: timestamped log line */
extern int g_trace;

/* ci_ddraw.c: our DirectDraw, drawn scaled into the game's window */
HRESULT WINAPI ci_DirectDrawCreate(GUID *guid, void **dd, void *outer);
void ci_shot_at(DWORD ms, const char *path);    /* --shot MS:FILE (from the host's start) */
/* the game's window: its class's window procedure is wrapped so that mouse positions arrive in game pixels */
ATOM WINAPI ci_RegisterClassA(const WNDCLASSA *wc);
BOOL WINAPI ci_GetCursorPos(POINT *p);

#endif
