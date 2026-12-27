/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The program's threads.  Each is a real one, but only the holder of the lock runs the program's code; the others get it in
 * the order they asked.  A busy thread gives way at a jump back, a call, or a return once it has had it a while. */
#include "emu.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>

__thread thr *g_me;

i64 now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (i64)t.tv_sec * 1000000000 + t.tv_nsec;
}

u64 emu_tsc(void) { return (u64)now_ns() / 5; }         /* a 200 MHz processor's clock */

/* --- the lock ------------------------------------------------------------------------------------------------------------ */

#define SLICE 300000                                    /* ns a thread may keep it while another waits */
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_turn[64];
static u32 g_next, g_serving;
static i64 g_since;

static void __attribute__((constructor)) init(void) { for (int k = 0; k < 64; k++) pthread_cond_init(&g_turn[k], NULL); }

void gil_lock(void)
{
    pthread_mutex_lock(&g_m);
    u32 my = g_next++;
    if (my != g_serving) g_attention = 1;
    while (my != g_serving) pthread_cond_wait(&g_turn[my & 63], &g_m);
    g_since = now_ns();
    pthread_mutex_unlock(&g_m);
}

void gil_unlock(void)
{
    pthread_mutex_lock(&g_m);
    g_serving++;
    g_attention = g_next - g_serving > 1;
    if (g_next != g_serving) pthread_cond_signal(&g_turn[g_serving & 63]);
    pthread_mutex_unlock(&g_m);
}

void gil_yield(CPU *c)
{
    (void)c;
    if (now_ns() - g_since < SLICE) return;
    gil_unlock();
    gil_lock();
}

/* --- waiting --------------------------------------------------------------------------------------------------------------- */

static pthread_mutex_t g_sm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_sc = PTHREAD_COND_INITIALIZER;
static u32 g_seq;

u32 sync_now(void) { return __atomic_load_n(&g_seq, __ATOMIC_ACQUIRE); }

void sync_bump(void)
{
    pthread_mutex_lock(&g_sm);
    __atomic_add_fetch(&g_seq, 1, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&g_sc);
    pthread_mutex_unlock(&g_sm);
}

void sync_wait(u32 seq, i64 until)
{
    pthread_mutex_lock(&g_sm);
    while (g_seq == seq) {
        if (until < 0) { pthread_cond_wait(&g_sc, &g_sm); continue; }
        i64 left = until - now_ns();
        if (left <= 0) break;
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);              /* (macOS has no other clock for this) */
        left += t.tv_nsec;
        t.tv_sec += left / 1000000000; t.tv_nsec = left % 1000000000;
        if (pthread_cond_timedwait(&g_sc, &g_sm, &t) == ETIMEDOUT) break;
    }
    pthread_mutex_unlock(&g_sm);
}

void guest_sleep(i64 ns)
{
    gil_unlock();
    if (ns <= 0) sched_yield();
    else {
        struct timespec t = {ns / 1000000000, ns % 1000000000};
        while (nanosleep(&t, &t) && errno == EINTR) { }
    }
    gil_lock();
}

API(kernel32, Sleep, 1)
{
    if (a[0] == 0xFFFFFFFF) for (;;) guest_sleep(1000000000);
    guest_sleep((i64)a[0] * 1000000);
    return 0;
}
API(kernel32, SleepEx, 2) { return f_Sleep(c, a); }   /* no alertable I/O in the hosts */
API(kernel32, SwitchToThread, 0) { guest_sleep(0); return 1; }

/* --- handles ---------------------------------------------------------------------------------------------------------------- */

#define NHANDLES 4096
static obj *g_h[NHANDLES];

u32 handle_new(int type, obj **o)
{
    for (u32 k = 1; k < NHANDLES; k++)
        if (!g_h[k]) {
            g_h[k] = calloc(1, sizeof(obj));
            g_h[k]->type = type; g_h[k]->refs = 1; g_h[k]->fd = -1;
            *o = g_h[k];
            return 0x100 + 4 * k;
        }
    emu_fatal(NULL, "out of handles");
}

obj *handle_get(u32 h, int type)
{
    if (h == 0xFFFFFFFE && (type == 0 || type == H_THREAD) && g_me->handle) return handle_get(g_me->handle, type);
    u32 k = (h - 0x100) / 4;
    obj *o = h >= 0x104 && k < NHANDLES && !(h & 3) ? g_h[k] : NULL;
    return o && (!type || o->type == type) ? o : NULL;
}

void file_close(obj *o);                                /* files.c */
u32 handle_close(u32 h)
{
    obj *o = handle_get(h, 0);
    if (!o || h == 0xFFFFFFFE) { LAST_ERROR(6); return 0; }
    g_h[(h - 0x100) / 4] = NULL;
    if (!--o->refs) { file_close(o); free(o->path); free(o); }
    return 1;
}
API(kernel32, CloseHandle, 1) { return handle_close(a[0]); }
API(kernel32, DuplicateHandle, 7)
{
    obj *o = handle_get(a[1], 0);
    if (!o) return 0;
    for (u32 k = 1; k < NHANDLES; k++) if (!g_h[k]) { g_h[k] = o; o->refs++; put32(a[3], 0x100 + 4 * k); return 1; }
    return 0;
}

/* --- threads ------------------------------------------------------------------------------------------------------------------ */

static u32 g_tid = 0x1000;
#define STACK_N 0x100000u

thr *thread_new(u32 start, u32 arg)
{
    thr *t = calloc(1, sizeof *t);
    if (!t) emu_fatal(NULL, "out of memory");
    t->tid = g_tid; g_tid += 4;
    t->start = start; t->arg = arg;
    cpu_init(&t->cpu);
    t->cpu.thread = t;
    t->cpu.cw = 0x27F;                                  /* Windows starts threads with 53-bit precision */
    t->teb = mem_map(0, 0x2000, 1);
    u32 stack = mem_map(0, STACK_N, 1);
    if (!t->teb || !stack) emu_fatal(NULL, "no memory for a thread");
    t->cpu.r[ESP] = stack + STACK_N - 256;
    t->cpu.r[R_FS] = t->teb;
    G32(t->teb) = 0xFFFFFFFF;                           /* no exception handlers */
    G32(t->teb + 4) = stack + STACK_N; G32(t->teb + 8) = stack; G32(t->teb + 0x18) = t->teb;
    G32(t->teb + 0x20) = 0x2000; G32(t->teb + 0x24) = t->tid;
    G32(t->teb + 0x2C) = t->teb + 0x1000;               /* compiler thread-local storage: set up by main.c */
    G32(t->teb + 0x30) = t->teb + 0x1800;               /* something to read for a PEB */
    return t;
}

void thread_tls(thr *t);                                /* main.c */

static void *run(void *arg)
{
    thr *t = arg;
    g_me = t;
    if (!setjmp(t->out)) {
        if (t->native) t->native(t, t->native_arg);
        else { gil_lock(); t->code = guest_call(&t->cpu, t->start, 1, &t->arg); }
    }
    if (t->native) gil_lock();                          /* (they end without it) */
    t->done = 1;
    gil_unlock();
    sync_bump();
    return NULL;
}

void thread_run(thr *t)
{
    pthread_t p;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 8 << 20);
    thread_tls(t);
    if (pthread_create(&p, &at, run, t)) emu_fatal(NULL, "can't start a thread");
    pthread_attr_destroy(&at);
}

thr *thread_native(void (*f)(thr *t, void *arg), void *arg)
{
    thr *t = thread_new(0, 0);
    t->native = f; t->native_arg = arg;
    thread_run(t);
    return t;
}

void thread_exit(u32 code) { g_me->code = code; longjmp(g_me->out, 1); }

API(kernel32, CreateThread, 6)
{
    obj *o;
    u32 h = handle_new(H_THREAD, &o);
    o->t = thread_new(a[2], a[3]);
    o->t->handle = h;
    put32(a[5], o->t->tid);
    if (!(a[4] & 4)) thread_run(o->t);
    else o->set = 1;                                    /* suspended: not started */
    return h;
}
API(kernel32, ResumeThread, 1) { obj *o = handle_get(a[0], H_THREAD); if (o && o->set) { o->set = 0; thread_run(o->t); return 1; } return 0; }
API(kernel32, SuspendThread, 1) { return 0xFFFFFFFF; }
API(kernel32, GetThreadContext, 2) { return 0; }
API(kernel32, ExitThread, 1) { thread_exit(a[0]); }
NOTHING(kernel32, SetThreadPriority, 2, 1)
NOTHING(kernel32, SetPriorityClass, 2, 1)
NOTHING(kernel32, GetCurrentThread, 0, 0xFFFFFFFE)
NOTHING(kernel32, GetCurrentProcess, 0, 0xFFFFFFFF)
NOTHING(kernel32, GetCurrentProcessId, 0, 0x2000)
API(kernel32, GetCurrentThreadId, 0) { return g_me->tid; }

/* --- events, mutexes, and waiting for them -------------------------------------------------------------------------------------- */

API(kernel32, CreateEventA, 4) { obj *o; u32 h = handle_new(H_EVENT, &o); o->manual = a[1] != 0; o->set = a[2] != 0; LAST_ERROR(0); return h; }
API(kernel32, SetEvent, 1) { obj *o = handle_get(a[0], H_EVENT); if (!o) return 0; o->set = 1; sync_bump(); return 1; }
API(kernel32, ResetEvent, 1) { obj *o = handle_get(a[0], H_EVENT); if (!o) return 0; o->set = 0; return 1; }
API(kernel32, CreateMutexA, 3) { obj *o; u32 h = handle_new(H_MUTEX, &o); if (a[1]) { o->owner = g_me->tid; o->count = 1; } LAST_ERROR(0); return h; }
API(kernel32, OpenMutexA, 3) { LAST_ERROR(2); return 0; }
API(kernel32, ReleaseMutex, 1)
{
    obj *o = handle_get(a[0], H_MUTEX);
    if (!o || o->owner != g_me->tid) return 0;
    if (!--o->count) { o->owner = 0; sync_bump(); }
    return 1;
}

static int take(obj *o)
{
    switch (o->type) {
    case H_THREAD: return o->t->done;
    case H_EVENT: if (!o->set) return 0; if (!o->manual) o->set = 0; return 1;
    case H_MUTEX: if (o->owner && o->owner != g_me->tid) return 0; o->owner = g_me->tid; o->count++; return 1;
    default: return 1;
    }
}

static u32 wait_for(u32 h, u32 ms)
{
    obj *o = handle_get(h, 0);
    if (!o) { LAST_ERROR(6); return 0xFFFFFFFF; }
    i64 until = ms == 0xFFFFFFFF ? -1 : now_ns() + (i64)ms * 1000000;
    o->refs++;
    u32 r = 0;
    for (;;) {
        u32 seq = sync_now();
        if (take(o)) break;
        if (until >= 0 && now_ns() >= until) { r = 258; break; }
        gil_unlock();
        sync_wait(seq, until);
        gil_lock();
    }
    if (!--o->refs) { free(o->path); free(o); }
    return r;
}
API(kernel32, WaitForSingleObject, 2) { return wait_for(a[0], a[1]); }
API(kernel32, WaitForSingleObjectEx, 3) { return wait_for(a[0], a[1]); }
API(kernel32, GetExitCodeThread, 2) { obj *o = handle_get(a[0], H_THREAD); if (!o) return 0; put32(a[1], o->t->done ? o->t->code : 259); return 1; }

/* a critical section, in its own memory: +4 waiting, +8 depth, +12 owner */
API(kernel32, InitializeCriticalSection, 1) { memset(GP(a[0]), 0, 24); return 1; }
API(kernel32, InitializeCriticalSectionAndSpinCount, 2) { memset(GP(a[0]), 0, 24); return 1; }
API(kernel32, InitializeCriticalSectionEx, 3) { memset(GP(a[0]), 0, 24); return 1; }
NOTHING(kernel32, DeleteCriticalSection, 1, 0)
API(kernel32, TryEnterCriticalSection, 1)
{
    u32 *s = GP(a[0]);
    if (s[3] && s[3] != g_me->tid) return 0;
    s[3] = g_me->tid; s[2]++;
    return 1;
}
API(kernel32, EnterCriticalSection, 1)
{
    u32 *s = GP(a[0]);
    while (s[3] && s[3] != g_me->tid) {
        u32 seq = sync_now();
        s[1]++;
        gil_unlock();
        sync_wait(seq, now_ns() + 100000000);
        gil_lock();
        s[1]--;
    }
    s[3] = g_me->tid; s[2]++;
    return 0;
}
API(kernel32, LeaveCriticalSection, 1)
{
    u32 *s = GP(a[0]);
    if (s[2] && !--s[2]) { s[3] = 0; if (s[1]) sync_bump(); }
    return 0;
}

/* --- thread-local storage ---------------------------------------------------------------------------------------------------------- */

static u64 g_tls_used, g_fls_used;
static u32 slot_new(u64 *used) { for (u32 k = 0; k < 64; k++) if (!(*used >> k & 1)) { *used |= 1ull << k; return k; } return 0xFFFFFFFF; }
API(kernel32, TlsAlloc, 0) { return slot_new(&g_tls_used); }
API(kernel32, TlsFree, 1) { if (a[0] < 64) g_tls_used &= ~(1ull << a[0]); return 1; }
API(kernel32, TlsGetValue, 1) { LAST_ERROR(0); return a[0] < 64 ? G32(g_me->teb + 0xE10 + 4 * a[0]) : 0; }
API(kernel32, TlsSetValue, 2) { if (a[0] >= 64) return 0; G32(g_me->teb + 0xE10 + 4 * a[0]) = a[1]; return 1; }
API(kernel32, FlsAlloc, 1) { return slot_new(&g_fls_used); }
API(kernel32, FlsFree, 1) { if (a[0] < 64) g_fls_used &= ~(1ull << a[0]); return 1; }
API(kernel32, FlsGetValue, 1) { LAST_ERROR(0); return a[0] < 64 ? G32(g_me->teb + 0x1C00 + 4 * a[0]) : 0; }
API(kernel32, FlsSetValue, 2) { if (a[0] >= 64) return 0; G32(g_me->teb + 0x1C00 + 4 * a[0]) = a[1]; return 1; }
