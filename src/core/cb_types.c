/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
#include "cb_types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cb_arena_block {
    cb_arena_block *next;
    size_t used, size;
    /* data follows, 16-byte aligned */
};

#define CB_BLOCK_HDR ((sizeof(cb_arena_block) + 15) & ~(size_t)15)
#define CB_BLOCK_MIN (1u << 20)

void *cb_alloc(cb_arena *a, size_t n)
{
    cb_arena_block *b = a->head;
    n = (n + 15) & ~(size_t)15;
    if (!b || b->size - b->used < n) {
        size_t sz = n > CB_BLOCK_MIN ? n : CB_BLOCK_MIN;
        b = malloc(CB_BLOCK_HDR + sz);
        if (!b) {
            fprintf(stderr, "out of memory\n");
            abort();
        }
        b->next = a->head; b->used = 0; b->size = sz;
        a->head = b;
    }
    void *p = (u8 *)b + CB_BLOCK_HDR + b->used;
    b->used += n;
    memset(p, 0, n);
    return p;
}

void cb_arena_free(cb_arena *a)
{
    while (a->head) {
        cb_arena_block *n = a->head->next;
        free(a->head);
        a->head = n;
    }
}

u8 *cb_read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    u8 *d = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    if (d && size)
        *size = (size_t)n;
    return d;
}
