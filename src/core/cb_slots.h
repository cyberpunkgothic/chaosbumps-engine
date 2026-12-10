/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Save slots as files: one REGEDIT4 file per slot, DIR/GAMEn.reg, holding the two values gb.exe kept under
 * HKLM\Software\DreamWorks Interactive\Horrorland (SAVEGAMEn = the slot's label, GAMEn = the save), so
 * tools/gbsave.py can show them and, on Windows 95/98 or in an emulator, regedit can take them into the
 * original game (doc/formats.md: not on modern 64-bit Windows).  These files are the saves; the registry is
 * never used.  DIR ends with a separator (or is ""). */
#ifndef CB_SLOTS_H
#define CB_SLOTS_H

#include "cb_types.h"

/* 1 = written (to DIR/GAMEn.reg.new, then put in place) */
int cb_slot_write(const char *dir, int slot, const char *label, const u8 *blob, size_t n);
/* The slot's label into label ("" if none); with blob, also its save (malloc'd).  Returns 1 if the slot has
 * a label (blob NULL) or a save (blob given). */
int cb_slot_read(const char *dir, int slot, char *label, size_t labelsz, u8 **blob, size_t *n);

#endif
