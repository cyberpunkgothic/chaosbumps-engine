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
extern const char ci_window_title[];            /* and its whole name, for the window */
extern char ci_icon_path[MAX_PATH];             /* ci_ddraw.c: --icon FILE, the window's icon (the launcher's icon.ico) */
extern const char ci_game_name[];               /* the host's game, for our own messages ("Chaos Island") */
DWORD ci_ms(void);                              /* cihost.c: ms since the host started (the log's clock) */
extern int g_trace;
/* cihost.c: PATH of a file in the settings folder, %APPDATA%\ChaosBumps\ChaosIsland (made if missing; --settings
   DIR for tests); "" if there is none */
void ci_settings_file(const char *name, char *out, size_t n);
int ci_setting_get(const char *name, int def);  /* settings.ini NAME=NUMBER */
void ci_setting_set(const char *name, int value);
extern int g_scripted;                          /* a test run with scripted input: no mouse lock */

/* test aids: --stats (calls a second, logged every 10 s) and --click MS:X,Y / --key MS:VK (game pixels) */
enum { CNT_BLT, CNT_BLT_PRIMARY, CNT_BLTFAST, CNT_BLTFAST_PRIMARY, CNT_LOCK, CNT_LOCK_PRIMARY, CNT_FLIP, CNT_GETDC,
       CNT_GETDC_PRIMARY, CNT_PALETTE, CNT_N };
extern volatile LONG g_cnt[CNT_N];
void ci_input_at(DWORD ms, int key, int x, int y);   /* key 0 = a left click at x, y; else a key press (VK);
                                                       CI_UNFOCUS / CI_REFOCUS: as if the window lost / got focus */
#define CI_UNFOCUS (-1)
#define CI_REFOCUS (-2)
#define CI_CLOSE (-3)                                       /* --close: the window's X (WM_CLOSE) */
#define CI_DCLICK (-4)                                      /* --dclick: a double click at X, Y */
#define CI_MOVE (-5)                                        /* --move: relative mouse, a raw DX, DY */
#define CI_PRESS 0x10000                                    /* --press: key | CI_PRESS, x = ms held (messages) */
extern volatile LONG g_test_unfocused;          /* --unfocus: the focus the sound mixer sees */

/* ci_ddraw.c: our DirectDraw, drawn scaled into the game's window */
HRESULT WINAPI ci_DirectDrawCreate(GUID *guid, void **dd, void *outer);
void ci_shot_at(DWORD ms, const char *path);    /* --shot MS:FILE (from the host's start) */
void ci_record(const char *path);               /* --record FILE.mp4: the screen at 60 Hz through ffmpeg (tests) */
void ci_record_stop(void);
/* the game's window: its class's window procedure is wrapped so that mouse positions arrive in game pixels */
ATOM WINAPI ci_RegisterClassA(const WNDCLASSA *wc);
BOOL WINAPI ci_GetCursorPos(POINT *p);
BOOL WINAPI ci_SetCursorPos(int x, int y);
extern int ci_mouse_relative;                    /* Mutant: the game moves its own pointer by deltas */
extern int ci_vblank_sleep;                      /* Mutant: GetVerticalBlankStatus sleeps until the blank */
extern void (*ci_msg_hook)(UINT m, WPARAM wp, LPARAM lp);   /* sees every window message before the game */
BOOL WINAPI ci_GetWindowRect(HWND w, RECT *r);  /* the game's window: 0, 0, 640, 480, as in full screen */
void ci_hold_key(DWORD from, DWORD to, int vk);  /* --hold FROM:TO:VK (tests) */
SHORT WINAPI ci_GetKeyState(int vk);
SHORT WINAPI ci_GetAsyncKeyState(int vk);

/* ci_dsound.c: our DirectSound, mixed in software and played with waveOut; streams = queues of samples
 * (the videos' soundtracks) */
HRESULT WINAPI ci_DirectSoundCreate(GUID *guid, void **ds, void *outer);
void ci_audio_options(int mute, const char *wav);   /* --mute, --wav FILE */
/* the voice rule's view of a buffer that may have been released since: looked up among the live ones first.
   ci_ds_playing: 1 playing, 0 not (or gone); ci_ds_stop: stops it if it still exists */
int ci_ds_playing(const void *buf);
int ci_ds_focus(void);   /* 1 while the game window (or one it owns) is in front, as the focus pause sees it */
void ci_ds_stop(const void *buf);
typedef struct ci_stream ci_stream;
ci_stream *ci_stream_new(int rate, int ch, int bits);
void ci_stream_push(ci_stream *s, const void *data, int frames);
void ci_stream_volume(ci_stream *s, float vol, int on);
void ci_stream_clear(ci_stream *s);
int ci_stream_queued_ms(ci_stream *s);          /* sound waiting in the stream, in ms (-1: none) */
void ci_stream_free(ci_stream *s);

/* ci_smack.c: our smackw32.dll.  Interlaced cinematics are line-doubled unless the original look (every other
 * line black) is chosen: F9 switches, kept in settings.ini (%APPDATA%\ChaosBumps\ChaosIsland\) */
void ci_video_settings_load(void);
/* the host's smackw32 struct: 0 = Chaos Island's (LastRect at +0x380), 1 = Attack of the Mutant's September 1996
   DLL (no FrameSize / SndSize: LastRect at +0x378) */
extern int ci_smack_old_layout;
void ci_video_toggle_lines(void);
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
