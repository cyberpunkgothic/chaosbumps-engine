/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The program's memory: 4 GB of addresses reserved in one piece, pages opened as it asks for them, and its heap.
 * A page it never asked for and touches all the same opens by itself as zeros, and is logged (main.c's signal handler):
 * on Windows that would be a crash. */
#include "emu.h"

#include <sys/mman.h>
#include <unistd.h>

#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif

static u8 g_state[1 << 20], g_prot[1 << 20];
static u32 g_first[1 << 20];                            /* the first page of the piece it belongs to */
static u32 g_host_page;

void mem_open(u32 at, u32 n);
void mem_init(void)
{
    g_host_page = (u32)sysconf(_SC_PAGESIZE);
    void *p = mmap(NULL, (1ull << 32) + (1 << 16), PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) emu_fatal(NULL, "no 4 GB of addresses to be had");
    g_mem = p;
#ifdef MADV_DONTDUMP
    madvise(p, (1ull << 32) + (1 << 16), MADV_DONTDUMP);        /* (a crash's dump would take many seconds) */
#endif
}

void mem_commit(u32 at, u32 n)
{
    if (!n) return;
    u32 a = at >> 12, b = (u32)(((u64)at + n + 4095) >> 12);
    u64 lo = (u64)a << 12 & ~(u64)(g_host_page - 1), hi = (((u64)b << 12) + g_host_page - 1) & ~(u64)(g_host_page - 1);
    mem_open((u32)lo, (u32)(hi - lo));
    if (mprotect(g_mem + lo, (size_t)(hi - lo), PROT_READ | PROT_WRITE)) emu_fatal(NULL, "out of memory");
    for (u32 p = a; p < b; p++)
        if (g_state[p] != PG_COMMITTED) { memset(g_mem + ((u64)p << 12), 0, 4096); g_state[p] = PG_COMMITTED; g_prot[p] = 4; }
}

u32 mem_map(u32 at, u32 n, int commit)
{
    if (!n) return 0;
    u32 pages = (u32)(((u64)(at & 4095) + n + 4095) >> 12);
    if (!at) {
        u32 run = 0, p;
        for (p = 0x10000; p < 0x6F000; p += 16) {       /* (pieces start at 64 KB steps, as on Windows) */
            int free = 1;
            for (u32 k = 0; k < 16; k++) if (g_state[p + k]) { free = 0; break; }
            run = free ? run + 16 : 0;
            if (run >= pages) break;
        }
        if (run < pages) return 0;
        at = (p + 16 - run) << 12;
    } else at &= ~4095u;
    for (u32 p = at >> 12; p < (at >> 12) + pages; p++) { g_first[p] = at >> 12; g_state[p] = PG_RESERVED; }
    if (commit) mem_commit(at, pages << 12);
    return at;
}

void mem_free(u32 at)
{
    u32 f = at >> 12;
    if (!g_state[f] || g_first[f] != f) return;
    u32 p = f;
    for (; p < 1 << 20 && g_state[p] && g_first[p] == f; p++) g_state[p] = PG_FREE;
    cpu_flush(at, (p - f) << 12);
    u64 lo = ((u64)f << 12) + g_host_page - 1 & ~(u64)(g_host_page - 1), hi = (u64)p << 12 & ~(u64)(g_host_page - 1);
    if (hi > lo) { mem_open((u32)lo, (u32)(hi - lo)); madvise(g_mem + lo, (size_t)(hi - lo), MADV_DONTNEED); mprotect(g_mem + lo, (size_t)(hi - lo), PROT_NONE); }
}

/* --- pages whose code has been decoded: read-only, so that we hear of it when it's changed */
static u8 g_watch[1 << 20];
void mem_watch(u32 page)
{
    u32 n = g_host_page >> 12, p = page & ~(n - 1);
    if (g_watch[page]) return;
    for (u32 k = 0; k < n; k++) g_watch[p + k] = 1;
    mprotect(g_mem + ((u64)p << 12), g_host_page, PROT_READ);
}
int mem_written(u32 at)
{
    u32 n = g_host_page >> 12, p = at >> 12 & ~(n - 1);
    if (!g_watch[p]) return 0;
    mprotect(g_mem + ((u64)p << 12), g_host_page, PROT_READ | PROT_WRITE);
    for (u32 k = 0; k < n; k++) { g_watch[p + k] = 0; cpu_written(p + k); }
    return 1;
}
void mem_open(u32 at, u32 n) { if (n) for (u32 p = at >> 12; p <= (at + n - 1) >> 12; p++) mem_written(p << 12); }

int mem_state(u32 at) { return g_state[at >> 12]; }

int mem_ok(u32 at, u32 n)
{
    if (!n) return 1;
    for (u64 p = at >> 12; p <= ((u64)at + n - 1) >> 12; p++) if (p >= 1 << 20 || g_state[p] != PG_COMMITTED) return 0;
    return 1;
}

API(kernel32, VirtualAlloc, 4)
{
    u32 at = a[0], n = a[1], how = a[2];
    if (how & 0x2000 || !at || mem_state(at) == PG_FREE) {      /* MEM_RESERVE */
        if (at && mem_state(at) != PG_FREE) { LAST_ERROR(487); return 0; }
        at = mem_map(at & ~0xFFFFu, n + (at & 0xFFFF), (how & 0x1000) != 0);
        if (!at) LAST_ERROR(8);
        return at;
    }
    mem_commit(at, n);
    return at & ~4095u;
}

API(kernel32, VirtualFree, 3)
{
    if (a[2] & 0x8000) mem_free(a[0]);
    else for (u32 p = a[0] >> 12; p < (a[0] + a[1] + 4095) >> 12; p++) if (g_state[p] == PG_COMMITTED) g_state[p] = PG_RESERVED;
    return 1;
}

API(kernel32, VirtualProtect, 4)
{
    if (!mem_ok(a[0], a[1])) { LAST_ERROR(487); return 0; }
    put32(a[3], g_prot[a[0] >> 12]);
    for (u32 p = a[0] >> 12; p <= (a[0] + a[1] - 1) >> 12; p++) g_prot[p] = (u8)a[2];
    cpu_flush(a[0], a[1]);                              /* it may have been written to while it was open */
    return 1;
}

API(kernel32, VirtualQuery, 3)
{
    u32 p = a[0] >> 12, q = p;
    if (p >= 0x7FFE0 || a[2] < 28) return 0;
    while (q < 0x7FFE0 && g_state[q] == g_state[p] && (!g_state[p] || (g_first[q] == g_first[p] && g_prot[q] == g_prot[p]))) q++;
    u32 *m = GP(a[1]);
    static const u32 STATE[3] = {0x10000, 0x2000, 0x1000};
    m[0] = p << 12; m[1] = g_state[p] ? g_first[p] << 12 : 0; m[2] = g_state[p] ? 4 : 0; m[3] = (q - p) << 12;
    m[4] = STATE[g_state[p]]; m[5] = g_state[p] == PG_COMMITTED ? g_prot[p] : 0; m[6] = g_state[p] ? 0x20000 : 0;
    return 28;
}

API(kernel32, FlushInstructionCache, 3) { if (a[1]) cpu_flush(a[1], a[2]); return 1; }
API(kernel32, IsBadReadPtr, 2) { return !mem_ok(a[0], a[1]); }
API(kernel32, IsBadWritePtr, 2) { return !mem_ok(a[0], a[1]); }
API(kernel32, IsBadCodePtr, 1) { return !mem_ok(a[0], 1); }

/* --- the heap: sizes in steps of about a quarter, each with its list of free pieces; big ones are pages of their own.
 * 16 bytes before each piece say what it is. ------------------------------------------------------------------------- */

#define USED 0x50414548u
#define GONE 0x45455246u
#define BIG 255
static u32 g_free[64], g_slab, g_slab_end;

static int class_of(u32 n, u32 *room)
{
    u32 r = 16;
    int k = 0;
    while (r < n) { u32 step = r < 64 ? 16 : 1u << (31 - __builtin_clz(r)) >> 2; r += step; k++; }
    *room = r;
    return k;
}

u32 heap_alloc(u32 n, int zero)
{
    u32 room, p;
    if (n > 0x40000000) return 0;
    if (n > 60000) {
        p = mem_map(0, n + 16, 1);
        if (!p) return 0;
        p += 16;
        G32(p - 8) = BIG;
    } else {
        int k = class_of(n, &room);
        p = g_free[k];
        if (p) g_free[k] = G32(p);
        else {
            if (g_slab_end - g_slab < room + 16) {
                g_slab = mem_map(0, 1 << 20, 1);
                if (!g_slab) { g_slab_end = 0; return 0; }
                g_slab_end = g_slab + (1 << 20);
            }
            p = g_slab + 16;
            g_slab += room + 16;
        }
        G32(p - 8) = (u32)k;
        if (zero) memset(GP(p), 0, n);
    }
    G32(p - 16) = USED; G32(p - 12) = n;
    return p;
}

void heap_free(u32 p)
{
    if (!p) return;
    if (G32(p - 16) != USED) { say("heap: %08X freed but not in use", p); return; }
    u32 k = G32(p - 8);
    G32(p - 16) = GONE;
    if (k == BIG) { mem_free(p - 16); return; }
    G32(p) = g_free[k];
    g_free[k] = p;
}

u32 heap_size(u32 p) { return p && G32(p - 16) == USED ? G32(p - 12) : 0xFFFFFFFF; }

static u32 heap_grow(u32 p, u32 n, int zero)
{
    u32 was = heap_size(p), room;
    if (was == 0xFFFFFFFF) return 0;
    if (G32(p - 8) != BIG && n <= 60000 && class_of(n, &room) == (int)G32(p - 8)) {
        if (zero && n > was) memset(GP(p + was), 0, n - was);
        G32(p - 12) = n;
        return p;
    }
    u32 q = heap_alloc(n, zero);
    if (!q) return 0;
    memcpy(GP(q), GP(p), was < n ? was : n);
    heap_free(p);
    return q;
}

u32 heap_dup(const void *s, u32 n) { u32 p = heap_alloc(n, 0); if (p) memcpy(GP(p), s, n); return p; }

NOTHING(kernel32, GetProcessHeap, 0, 0x00150000)
NOTHING(kernel32, HeapCreate, 3, 0x00160000)
NOTHING(kernel32, HeapDestroy, 1, 1)
API(kernel32, HeapAlloc, 3) { u32 p = heap_alloc(a[2], a[1] & 8); if (!p) LAST_ERROR(8); return p; }
API(kernel32, HeapFree, 3) { heap_free(a[2]); return 1; }
API(kernel32, HeapReAlloc, 4)
{
    u32 room;
    if (a[1] & 0x10 && !(a[2] && G32(a[2] - 8) != BIG && a[3] <= 60000 && class_of(a[3], &room) == (int)G32(a[2] - 8))) return 0;
    return heap_grow(a[2], a[3], a[1] & 8);
}
API(kernel32, HeapSize, 3) { return heap_size(a[2]); }

/* a movable block's handle is simply its address: nothing is ever moved */
API(kernel32, GlobalAlloc, 2) { return heap_alloc(a[1], a[0] & 0x40); }
API(kernel32, GlobalReAlloc, 3) { return heap_grow(a[0], a[1], a[2] & 0x40); }
API(kernel32, GlobalFree, 1) { heap_free(a[0]); return 0; }
API(kernel32, GlobalLock, 1) { return a[0]; }
API(kernel32, GlobalUnlock, 1) { return 0; }
API(kernel32, GlobalHandle, 1) { return a[0]; }
API(kernel32, GlobalMemoryStatus, 1)
{
    static const u32 M[8] = {32, 30, 0x08000000, 0x05000000, 0x10000000, 0x0C000000, 0x7FFE0000, 0x70000000};   /* a 128 MB PC */
    memcpy(GP(a[0]), M, 32);
    return 0;
}
