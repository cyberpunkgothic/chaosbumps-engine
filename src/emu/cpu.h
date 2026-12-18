/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The 32-bit x86 processor that runs our Windows hosts (cihost.exe, muhost.exe), and the games inside them, on macOS
 * and Linux, whatever processor those have.  cpu.c: code is decoded once, a block at a time, into handlers that call
 * each other in turn.  Memory is the program's own 4 GB, reserved in one piece, so an address is just an offset.
 * One thread of the program runs at a time (the lock in threads.c), which also makes its atomic operations so. */
#ifndef EMU_CPU_H
#define EMU_CPU_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t i8; typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;

enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI, R_ZERO, R_FS };

typedef struct CPU {
    u32 r[10];                  /* [8] is always 0 (no base or index), [9] is where FS points */
    u32 eip;                    /* only kept at calls out and when something goes wrong */
    u32 cv;                     /* carry out of the top bit in bit 31, carry into it in bit 30 */
    i64 fr;                     /* the last result, sign-extended: ZF = low half 0, SF = bit 63, PF see flag_p */
    u32 df, af, other;          /* direction (0 / 1); AF (byte operations only); the rest of EFLAGS */
    /* x87, in double precision; a 64-bit integer that was loaded keeps all its bits until it's worked on */
    double st[8];
    i64 si[8];
    u8 whole[8], empty[8];
    u32 top, cw, sw;
    u32 mxcsr;
    u8 x[8][16];                /* XMM */
    int depth;                  /* calls from our side into the program */
    void *thread;               /* threads.c's */
} CPU;

extern u8 *g_mem;                   /* the program's address 0 */
extern volatile int g_attention;    /* another thread wants to run */

typedef u16 __attribute__((aligned(1), may_alias)) u16_u;
typedef u32 __attribute__((aligned(1), may_alias)) u32_u;
typedef u64 __attribute__((aligned(1), may_alias)) u64_u;
#define G8(a) (*(u8 *)(g_mem + (u32)(a)))
#define G16(a) (*(u16_u *)(g_mem + (u32)(a)))
#define G32(a) (*(u32_u *)(g_mem + (u32)(a)))
#define GP(a) ((void *)(g_mem + (u32)(a)))

#define API_BASE 0x70000000u    /* API function N is at API_BASE + 16 N */
#define EXIT_AT 0x6FFFF000u     /* returning here ends guest_call */

void cpu_init(CPU *c);
void cpu_flush(u32 at, u32 n);  /* the program changed its code there */
void cpu_written(u32 page);      /* a page given to mem_watch has been written to */
u32 guest_call(CPU *c, u32 fn, int nargs, const u32 *args);
u32 cpu_flags(const CPU *c);
void cpu_set_flags(CPU *c, u32 f);
u64 cpu_count(void);            /* instructions decoded so far */
u32 cpu_where(const void *p);   /* P may be a decoded instruction: its address, or 0 (for a fault's report) */

/* elsewhere */
void mem_watch(u32 page);                           /* mem.c: make it read-only until something writes to it */
u32 api_call(CPU *c, u32 n, u32 *args, int *pop);   /* api.c */
void gil_yield(CPU *c);                             /* threads.c */
u64 emu_tsc(void);
void emu_fatal(CPU *c, const char *fmt, ...) __attribute__((noreturn, format(printf, 2, 3)));

#endif
