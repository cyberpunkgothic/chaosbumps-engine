/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* FSH2 layout:
 *   0x00 "FSH2", u32 0x1D, u32 entry count, 12 zero bytes, u32 1, "Root\0", u32;
 *   then per entry: u32 record length (8 + name with NUL), u32 type (2 = file), u32 header offset, name\0.
 *   Entry header: u32 header length, u32 data start, u32 data end, u64 FILETIME, u32 0, u32 type, name\0. */
#include "cb_fsh2.h"

#include <stdlib.h>
#include <string.h>

static int cb_stricmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x)
            return x - y;
    }
}

int cb_fsh2_open(cb_fsh2 *a, const char *path)
{
    memset(a, 0, sizeof *a);
    a->f = fopen(path, "rb");
    if (!a->f)
        return -1;
    u8 h[0x30];
    if (fread(h, 1, sizeof h, a->f) != sizeof h || memcmp(h, "FSH2", 4))
        goto bad;
    a->count = cb_u32(h + 8);
    if (a->count > 100000)
        goto bad;
    /* the directory: read generously, it sits at the start */
    size_t cap = 64 + (size_t)a->count * 300;
    u8 *d = malloc(cap);
    if (!d)
        goto bad;
    fseek(a->f, 0, SEEK_SET);
    size_t got = fread(d, 1, cap, a->f);
    size_t o = 0x1C;
    while (o < got && d[o]) o++;
    o += 5;                                 /* NUL + u32 */
    a->ents = calloc(a->count ? a->count : 1, sizeof *a->ents);
    for (u32 i = 0; i < a->count; i++) {
        if (o + 13 > got) { free(d); goto bad; }
        u32 reclen = cb_u32(d + o);
        cb_fsh2_entry *e = &a->ents[i];
        e->type = cb_u32(d + o + 4);
        u32 hdr = cb_u32(d + o + 8);
        size_t n = reclen - 8;
        if (reclen < 9 || o + 12 + n > got || n > sizeof e->name) { free(d); goto bad; }
        memcpy(e->name, d + o + 12, n);
        e->name[sizeof e->name - 1] = 0;
        o += 12 + n;
        u8 eh[12];
        long here = ftell(a->f);
        fseek(a->f, (long)hdr, SEEK_SET);
        if (fread(eh, 1, sizeof eh, a->f) != sizeof eh) { free(d); goto bad; }
        fseek(a->f, here, SEEK_SET);
        e->start = cb_u32(eh + 4);
        e->end = cb_u32(eh + 8);
        if (e->end < e->start) { free(d); goto bad; }
    }
    free(d);
    return 0;
bad:
    cb_fsh2_close(a);
    return -1;
}

void cb_fsh2_close(cb_fsh2 *a)
{
    if (a->f)
        fclose(a->f);
    free(a->ents);
    memset(a, 0, sizeof *a);
}

const cb_fsh2_entry *cb_fsh2_find(const cb_fsh2 *a, const char *name)
{
    for (u32 i = 0; i < a->count; i++)
        if (!cb_stricmp(a->ents[i].name, name))
            return &a->ents[i];
    return NULL;
}

u8 *cb_fsh2_read(cb_fsh2 *a, const cb_fsh2_entry *e, size_t *size)
{
    size_t n = e->end - e->start;
    u8 *d = malloc(n + 1);
    if (!d)
        return NULL;
    fseek(a->f, (long)e->start, SEEK_SET);
    if (fread(d, 1, n, a->f) != n) {
        free(d);
        return NULL;
    }
    if (size)
        *size = n;
    return d;
}
