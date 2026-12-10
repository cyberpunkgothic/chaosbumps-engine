/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Basic types, little-endian reads, files and a simple arena allocator. */
#ifndef CB_TYPES_H
#define CB_TYPES_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef uint64_t u64;

static inline u16 cb_u16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static inline u32 cb_u32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static inline s16 cb_s16(const u8 *p) { return (s16)cb_u16(p); }

/* C division truncates toward zero, as the original's idiv does. */

/* An arena: many allocations, freed together. */
typedef struct cb_arena_block cb_arena_block;
typedef struct cb_arena {
    cb_arena_block *head;
} cb_arena;

void *cb_alloc(cb_arena *a, size_t n);          /* zeroed; aborts on out of memory */
void cb_arena_free(cb_arena *a);

/* Whole file into memory (malloc; caller frees).  NULL on failure. */
u8 *cb_read_file(const char *path, size_t *size);

#endif
