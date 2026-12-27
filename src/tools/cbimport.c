/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The importer from the command line (src/frontend/cb_import.c), for tests and scripts.
 *   cbimport find SOURCE [SOURCE2]                        which games are there
 *   cbimport import GAMES SETTINGS GAME SOURCE [SOURCE2]  GAME = hl, ci, mu, or ss; SOURCE2 is handed over when asked for
 *   cbimport list GAMES | remove GAMES GAME
 * SOURCE is a disc image, a folder, or a drive.  --cancel-at MB (first) cancels a copy there (tests). */
#include "cb_import.h"

#include <stdio.h>
#include <stdlib.h>

static unsigned long long cancel_at = ~0ull;

static int progress(void *ctx, unsigned long long done, unsigned long long total, const char *file)
{
    (void)ctx; (void)total; (void)file;
    return done >= cancel_at;
}

/* SOURCE2 only when the importer asks, as with two discs in one drive */
static cb_source *need_disc(void *ctx, int disc, int again)
{
    wchar_t **v = ctx, err[512];
    printf("asked for disc %d%s\n", disc, again ? " again" : "");
    return again || !*v ? NULL : cb_source_open(*v, err, 512);
}

static int game(const wchar_t *s)
{
    static const wchar_t *const K[CB_NGAMES] = {L"hl", L"ci", L"mu", L"ss"};
    for (int i = 0; i < CB_NGAMES; i++) if (!_wcsicmp(s, K[i])) return i;
    fprintf(stderr, "game: hl, ci, mu, or ss\n");
    exit(2);
}

static int sources(wchar_t **v, int n, cb_source **s)
{
    wchar_t err[512];
    for (int i = 0; i < n; i++)
        if ((s[i] = cb_source_open(v[i], err, 512)) == NULL) { printf("%ls: %ls\n", v[i], err); exit(1); }
    return n;
}

int wmain(int c, wchar_t **v)
{
    cb_source *s[2] = {0};
    static cb_report r;
    int n = 0, rc = 0;
    if (c > 2 && !wcscmp(v[1], L"--cancel-at")) { cancel_at = wcstoull(v[2], NULL, 10) << 20; v += 2; c -= 2; }
    if ((c == 3 || c == 4) && !wcscmp(v[1], L"find")) {
        int any = 0;
        n = sources(v + 2, c - 2, s);
        for (int g = 0; g < CB_NGAMES; g++) {
            int d = cb_import_find(g, s, n);
            any |= d;
            if (d) printf("%ls:%s%s%s\n", CB_GAME_NAME[g], d & 1 ? " disc 1" : "", d & 2 ? " disc 2" : "",
                          d == cb_import_discs(g) ? ", complete" : ", another disc needed");
        }
        if (!any) printf("none of the games\n");
    } else if ((c == 6 || c == 7) && !wcscmp(v[1], L"import")) {
        int g = game(v[4]);
        wchar_t *second = c == 7 ? v[6] : NULL;
        n = sources(v + 5, 1, s);
        rc = cb_import_run(g, s, n, v[2], progress, need_disc, &second, &r);
        if (rc) printf("not imported: %ls\n", r.error);
        else {
            if (cb_import_defaults(g, v[3])) printf("settings not written\n");
            printf("imported %d files, %llu bytes, %d differ\n%ls", r.nfiles, r.bytes, r.ndiffer, r.note);
        }
    } else if (c == 3 && !wcscmp(v[1], L"list")) {
        for (int g = 0; g < CB_NGAMES; g++) if (cb_import_have(g, v[2])) printf("%ls\n", CB_GAME_NAME[g]);
    } else if (c == 4 && !wcscmp(v[1], L"remove")) {
        rc = cb_import_remove(game(v[3]), v[2], &r);
        printf("%ls\n%ls", rc ? r.error : L"removed", r.note);
    } else {
        fprintf(stderr, "cbimport find SOURCE [SOURCE2]\n         import GAMES SETTINGS GAME SOURCE [SOURCE2]\n"
                        "         list GAMES\n         remove GAMES GAME\n");
        return 2;
    }
    for (int i = 0; i < n; i++) cb_source_close(s[i]);
    return rc != 0;
}
