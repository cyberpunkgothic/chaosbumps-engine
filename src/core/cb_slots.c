/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Save slots as REGEDIT4 files (see cb_slots.h; the same text tools/gbsave.py writes). */
#include "cb_slots.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void slot_path(const char *dir, int slot, char *out, size_t n) { snprintf(out, n, "%sGAME%d.reg", dir, slot); }

int cb_slot_write(const char *dir, int slot, const char *label, const u8 *blob, size_t n)
{
    char path[1100], tmp[1110];
    slot_path(dir, slot, path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    fprintf(f, "REGEDIT4\r\n\r\n[HKEY_LOCAL_MACHINE\\Software\\DreamWorks Interactive\\Horrorland]\r\n\"SAVEGAME%d\"=\"", slot);
    for (const char *c = label; *c; c++) {
        if (*c == '"' || *c == '\\') fputc('\\', f);
        fputc(*c, f);
    }
    fprintf(f, "\"\r\n");
    char cur[96];
    int len = snprintf(cur, sizeof cur, "\"GAME%d\"=hex:", slot), first = 1;
    for (size_t i = 0; i < n; i++) {            /* regedit's wrapping: lines under 78 characters, "\" goes on */
        if (len + 3 > 77) {
            fprintf(f, "%s,\\\r\n", cur);
            len = snprintf(cur, sizeof cur, "  ");
            first = 1;
        }
        len += snprintf(cur + len, sizeof cur - len, first ? "%02x" : ",%02x", blob[i]);
        first = 0;
    }
    fprintf(f, "%s\r\n\r\n", cur);
    int ok = !ferror(f);
    if (fclose(f) || !ok) { remove(tmp); return 0; }
    remove(path);
    if (rename(tmp, path)) { remove(tmp); return 0; }
    return 1;
}

static char *load_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *t = size >= 0 ? malloc((size_t)size + 1) : NULL;
    if (t && fread(t, 1, (size_t)size, f) != (size_t)size) { free(t); t = NULL; }
    if (t) t[size] = 0;
    fclose(f);
    return t;
}

static char *find_ci(char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (char *p = hay; *p; p++) {
        size_t k = 0;
        while (k < n && p[k] && tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) k++;
        if (k == n) return p;
    }
    return NULL;
}

int cb_slot_read(const char *dir, int slot, char *label, size_t labelsz, u8 **blob, size_t *n)
{
    label[0] = 0;
    char path[1100];
    slot_path(dir, slot, path, sizeof path);
    char *text = load_text(path);
    if (!text) return 0;
    char key[32];
    snprintf(key, sizeof key, "\"SAVEGAME%d\"=\"", slot);
    char *p = find_ci(text, key);
    if (p) {
        p += strlen(key);
        size_t k = 0;
        while (*p && *p != '"' && *p != '\r' && *p != '\n') {
            if (*p == '\\' && p[1]) p++;
            if (k + 1 < labelsz) label[k++] = *p;
            p++;
        }
        label[k] = 0;
    }
    int ok = 0;
    if (!blob) {
        ok = label[0] != 0;
    } else {
        snprintf(key, sizeof key, "\"GAME%d\"=hex:", slot);
        p = find_ci(text, key);
        if (p) {
            p += strlen(key);
            u8 *b = malloc(strlen(p) / 2 + 1);
            size_t m = 0;
            while (b && *p) {
                if (*p == '\\') {                   /* continued on the next line */
                    p++;
                    while (*p == '\r' || *p == '\n' || *p == ' ') p++;
                    continue;
                }
                if (*p == '\r' || *p == '\n') break;
                if (*p == ',' || *p == ' ') { p++; continue; }
                unsigned v;
                if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1]) || sscanf(p, "%2x", &v) != 1) break;
                b[m++] = (u8)v;
                p += 2;
            }
            if (b && m) { *blob = b; *n = m; ok = 1; }
            else free(b);
        }
    }
    free(text);
    return ok;
}
