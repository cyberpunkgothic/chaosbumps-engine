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

/* ci_dsound.c: our DirectSound, mixed in software and played with waveOut; streams = queues of samples
 * (the videos' soundtracks) */
HRESULT WINAPI ci_DirectSoundCreate(GUID *guid, void **ds, void *outer);
void ci_audio_options(int mute, const char *wav);   /* --mute, --wav FILE */
typedef struct ci_stream ci_stream;
ci_stream *ci_stream_new(int rate, int ch, int bits);
void ci_stream_push(ci_stream *s, const void *data, int frames);
void ci_stream_volume(ci_stream *s, float vol, int on);
void ci_stream_clear(ci_stream *s);
void ci_stream_free(ci_stream *s);

/* ci_smack.c: our smackw32.dll */
void *WINAPI ci_SmackOpen(const char *name, DWORD flags, DWORD extra);
void WINAPI ci_SmackClose(void *p);
DWORD WINAPI ci_SmackSoundUseDirectSound(void *ds);
void WINAPI ci_SmackVolumePan(void *p, DWORD tracks, DWORD vol, DWORD pan);
DWORD WINAPI ci_SmackWait(void *p);
void WINAPI ci_SmackColorRemap(void *p, const void *pal, DWORD n, DWORD type);
DWORD WINAPI ci_SmackSoundOnOff(void *p, DWORD on);
DWORD WINAPI ci_SmackGoto(void *p, DWORD frame);
void WINAPI ci_SmackToBuffer(void *p, DWORD left, DWORD top, DWORD pitch, DWORD h, void *buf, DWORD flags);
DWORD WINAPI ci_SmackDoFrame(void *p);
DWORD WINAPI ci_SmackToBufferRect(void *p, DWORD flags);
void WINAPI ci_SmackNextFrame(void *p);

#endif
