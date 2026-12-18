/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Shared by the parts of the emulator: the processor is cpu.c, the program's memory mem.c, its threads threads.c, and the
 * Windows functions it calls k32.c (kernel32), files.c, user.c (windows and input), gdi.c, winmm.c (sound, time, joystick).
 * main.c loads the host and runs SDL on the first thread; the program itself runs on others. */
#ifndef EMU_H
#define EMU_H

#include "cpu.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

/* --- Windows functions ----------------------------------------------------------------------------------------------
 * API(dll, name, N) { ... } defines one with N arguments a[0]..; it returns EAX.  N < 0: the caller cleans up (cdecl). */
typedef u32 (*api_fn)(CPU *c, u32 *a);
typedef struct api { const char *dll, *name; api_fn fn; int n; struct api *next; u32 idx, calls; } api;
void api_add(api *p);
#define API(dll, name, n) \
    static u32 f_##name(CPU *c, u32 *a); \
    static api a_##name = {#dll, #name, f_##name, n, NULL, 0, 0}; \
    static void __attribute__((constructor)) r_##name(void) { api_add(&a_##name); } \
    static u32 f_##name(CPU *c __attribute__((unused)), u32 *a __attribute__((unused)))
#define NOTHING(dll, name, n, value) API(dll, name, n) { return value; }
u32 api_find(const char *dll, const char *name);        /* its address for the program, or 0 */
int api_dll(const char *name);                          /* is there a DLL of this name? */

extern int g_trace;                                     /* --emu-trace: log every call */
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   /* to stderr, and --emu-log FILE */

/* --- memory (mem.c) --------------------------------------------------------------------------------------------------- */
enum { PG_FREE, PG_RESERVED, PG_COMMITTED };
void mem_init(void);
u32 mem_map(u32 at, u32 n, int commit);                 /* at 0: anywhere; 0 = no room */
void mem_commit(u32 at, u32 n);
void mem_free(u32 at);
int mem_state(u32 at);
int mem_written(u32 at);                                /* a write to a watched page faulted: let it through; 0 = it wasn't that */
void mem_open(u32 at, u32 n);                           /* before the system writes there itself */
int mem_ok(u32 at, u32 n);                              /* all of it committed? */
u32 heap_alloc(u32 n, int zero);
void heap_free(u32 p);
u32 heap_size(u32 p);
u32 heap_dup(const void *p, u32 n);

/* --- threads (threads.c) ------------------------------------------------------------------------------------------------ */
typedef struct thr {
    CPU cpu;
    u32 tid, teb, start, arg, code, handle;
    int done, idle;
    void (*native)(struct thr *t, void *arg);           /* one of our own that calls into the program */
    void *native_arg;
    jmp_buf out;
} thr;
extern __thread thr *g_me;

void gil_lock(void);
void gil_unlock(void);
u32 sync_now(void);                                     /* wait for something to change: read this, look, then wait on it */
void sync_bump(void);                                   /* something changed (from any thread) */
void sync_wait(u32 seq, i64 until_ns);                  /* without the lock held; until < 0 = for ever */
i64 now_ns(void);
void guest_sleep(i64 ns);

thr *thread_new(u32 start, u32 arg);                    /* not running yet */
void thread_run(thr *t);
thr *thread_native(void (*f)(thr *t, void *arg), void *arg);
void thread_exit(u32 code) __attribute__((noreturn));

enum { H_FILE = 1, H_FIND, H_THREAD, H_EVENT, H_MUTEX };
typedef struct obj {
    int type, refs;
    int fd;                                             /* file */
    int set, manual;                                    /* event */
    u32 owner, count;                                   /* mutex: a thread ID */
    thr *t;
    void *find;
    char *path;                                         /* file: for the log */
} obj;
u32 handle_new(int type, obj **o);
obj *handle_get(u32 h, int type);                       /* type 0: any */

#define LAST_ERROR(v) (G32(g_me->teb + 0x34) = (u32)(v))

/* --- files (files.c) ------------------------------------------------------------------------------------------------------ */
void to_host(const char *guest, char *host, size_t n);  /* Z:\a\b, or relative -> /a/b, whatever its case on disk */
void to_guest(const char *host, char *guest, size_t n);
void files_init(void);
int utf8_to16(const char *s, int n, u16 *out, int room);    /* bytes that aren't UTF-8 count as Latin-1; returns the length */
int utf16_to8(const u16 *s, int n, char *out, int room);
static inline int len16(const u16_u *s) { int n = 0; while (s[n]) n++; return n; }

/* --- the program's image (main.c) ------------------------------------------------------------------------------------------- */
extern u32 g_base;                                      /* where the host is */
extern char g_guest_exe[1024], g_command[8192];
u32 find_resource(u32 module, u32 type, u32 name);      /* the address of its data entry, or 0 */
void emu_quit(u32 code) __attribute__((noreturn));      /* end everything */

/* --- windows and drawing ------------------------------------------------------------------------------------------------------ */
void on_main(void (*f)(void *), void *arg);             /* run on SDL's thread and wait */
void frame_put(u32 hwnd, const u32 *rgb, int w, int h, int x, int y, int dw, int dh);
int user_event(const void *sdl_event);                  /* main thread */
void user_render(void);
extern u32 g_frame_event;                               /* SDL's number for "there's a new picture" */

void put32(u32 at, u32 v);                              /* 0 = don't */

#endif
