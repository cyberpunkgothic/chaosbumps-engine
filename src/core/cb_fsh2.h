/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* FSH2 (.cfs) archives: the directory and reading entries (doc/formats.md, "FSH2 archive"). */
#ifndef CB_FSH2_H
#define CB_FSH2_H

#include <stdio.h>
#include "cb_types.h"

typedef struct cb_fsh2_entry {
    char name[64];
    u32 type;           /* 2 = file */
    u32 start, end;     /* data, from the entry's own header */
} cb_fsh2_entry;

typedef struct cb_fsh2 {
    FILE *f;
    u32 count;
    cb_fsh2_entry *ents;
} cb_fsh2;

int cb_fsh2_open(cb_fsh2 *a, const char *path);         /* 0 = ok */
void cb_fsh2_close(cb_fsh2 *a);
const cb_fsh2_entry *cb_fsh2_find(const cb_fsh2 *a, const char *name);   /* case-insensitive */
u8 *cb_fsh2_read(cb_fsh2 *a, const cb_fsh2_entry *e, size_t *size);     /* malloc; caller frees */

#endif
