/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The scene runner: scripts, objects, the purse, overlay and full-screen video timing, the sound objects
 * (doc/formats.md, "Running a scene"; reference: tools/hlvm.py, which this follows line for line so that the
 * two print the same log). */
#ifndef CB_VM_H
#define CB_VM_H

#include "cb_types.h"

typedef struct cb_vm cb_vm;

enum { CB_FILE_GSF, CB_FILE_GVD, CB_FILE_PCM };

/* Open a game file by name, case-insensitively: malloc'd bytes (the VM frees them) and the file's real name,
 * or NULL if there is none. */
typedef u8 *(*cb_vm_open_fn)(void *ctx, int kind, const char *name, size_t *size, char *real, size_t realsz);

enum { CB_VM_OK = 0, CB_VM_STOP = 1, CB_VM_ERROR = 2 };

/* Input for cb_vm_run_for, at a time from the start of the run (ms). */
enum { CB_IN_NAME, CB_IN_CLICK, CB_IN_MOVE, CB_IN_DOWN, CB_IN_UP };
typedef struct cb_vm_input {
    int kind;
    u32 name;                   /* CB_IN_NAME: click this object (BACKGROUND = the background) */
    int x, y;
    double ms;
} cb_vm_input;

cb_vm *cb_vm_new(cb_vm_open_fn open, void *ctx, double fps);
void cb_vm_free(cb_vm *vm);

/* Log lines ("%8.0f ms  ..."), by default to stdout. */
void cb_vm_set_log(cb_vm *vm, void (*fn)(void *ctx, const char *line), void *ctx);
/* Called after every drawn frame (pan steps and purse slides included). */
void cb_vm_set_on_frame(cb_vm *vm, void (*fn)(cb_vm *vm, void *ctx), void *ctx);

/* Load a scene and run its start-up code.  CB_VM_STOP: the scene is over (cb_vm_stop_text says why). */
int cb_vm_load(cb_vm *vm, const char *name, int scroll);
/* Run ms milliseconds of frames with the given input (sorted by time here). */
int cb_vm_run_for(cb_vm *vm, double ms, const cb_vm_input *in, int nin);

const char *cb_vm_stop_text(const cb_vm *vm);  /* e.g. ('goto', 0, 'wv100.gsf', 1256) */
const char *cb_vm_error(const cb_vm *vm);
void cb_vm_say(cb_vm *vm, const char *fmt, ...);
/* The names of the scene's hidden objects (flag 2), space-separated, in list order. */
void cb_vm_hidden(cb_vm *vm, char *out, size_t outsz);

u32 cb_hash(const char *s);                     /* gb.exe 0x41B2D0 */

#endif
