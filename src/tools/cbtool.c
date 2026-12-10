/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* cbtool: the C core from the command line, for checking it against the Python tools.
 *
 *   cbtool list ARCHIVE.cfs                     the archive's files
 *   cbtool extract ARCHIVE.cfs OUTDIR [NAME...] write files out
 *   cbtool walk FILE.gsf ...                    parse every object; report problems only
 *   cbtool view FILE.gsf SCROLL OUT.bmp         the 640-wide screen view (links applied, nothing hidden)
 *   cbtool views GSFDIR OUTDIR SCROLL...        view every scene at each scroll (OUTDIR/NAME_SCROLL.bmp)
 *   cbtool iv3 FILE.gvd OUT.yuv                 decode an Indeo 3 video: every picture as raw yuv410p
 *                                               (as ffmpeg -f rawvideo -pix_fmt yuv410p -fps_mode passthrough)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cb_fsh2.h"
#include "cb_gsf.h"
#include "cb_view.h"
#include "cb_gvd.h"
#include "ffmpeg/cb_indeo3.h"

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define mkdir_(p) _mkdir(p)
#else
#include <dirent.h>
#include <sys/stat.h>
#define mkdir_(p) mkdir(p, 0777)
#endif

static void put32(u8 *p, u32 v)
{
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}

static int write_bmp(const char *path, int w, int h, const u8 *pix, const u8 *pal)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    int stride = (w + 3) & ~3;
    u32 off = 14 + 40 + 1024, size = off + (u32)stride * h;
    u8 hd[54] = {'B', 'M'};
    put32(hd + 2, size); put32(hd + 10, off); put32(hd + 14, 40); put32(hd + 18, (u32)w); put32(hd + 22, (u32)h);
    hd[26] = 1; hd[28] = 8; put32(hd + 34, (u32)stride * h); put32(hd + 46, 256);
    fwrite(hd, 1, 54, f);
    for (int k = 0; k < 256; k++) {
        u8 q[4] = {pal[3 * k + 2], pal[3 * k + 1], pal[3 * k], 0};
        fwrite(q, 1, 4, f);
    }
    u8 pad[4] = {0};
    for (int y = h - 1; y >= 0; y--) {
        fwrite(pix + (size_t)y * w, 1, w, f);
        fwrite(pad, 1, stride - w, f);
    }
    fclose(f);
    return 0;
}

static int load(const char *path, cb_gsf *g)
{
    size_t n;
    u8 *d = cb_read_file(path, &n);
    if (!d) {
        fprintf(stderr, "%s: cannot read\n", path);
        return -1;
    }
    if (cb_gsf_load(g, d, n)) {
        printf("%s ERROR %s\n", path, g->err);
        cb_gsf_free(g);
        return -1;
    }
    return 0;
}

static int view_one(const char *path, int scroll, const char *out)
{
    cb_gsf g;
    if (load(path, &g))
        return -1;
    cb_obj *sc = cb_gsf_scene(&g);
    if (!sc) {
        cb_gsf_free(&g);
        return 1;
    }
    cb_gsf_link(&g, sc);
    u8 *pix = malloc((size_t)CB_SCREEN_W * (sc->h ? sc->h : 1));
    cb_view(sc, scroll, pix, NULL, NULL);
    int rc = write_bmp(out, CB_SCREEN_W, (int)sc->h, pix, sc->palette);
    free(pix);
    cb_gsf_free(&g);
    return rc;
}

static const char *base_name(const char *p)
{
    const char *b = p;
    for (; *p; p++)
        if (*p == '/' || *p == '\\')
            b = p + 1;
    return b;
}

static int iv3(const char *in, const char *outp)
{
    size_t n;
    u8 *d = cb_read_file(in, &n);
    cb_gvd g;
    if (!d || cb_gvd_open(&g, d, n)) {
        fprintf(stderr, "%s: not a gvd file\n", in);
        free(d);
        return 1;
    }
    if (memcmp(g.fourcc, "IV3", 3) && memcmp(g.fourcc, "iv3", 3)) {
        fprintf(stderr, "%s: %s, not Indeo 3\n", in, g.fourcc);
        cb_gvd_close(&g);
        free(d);
        return 1;
    }
    int w = g.w, h = g.h < 0 ? -g.h : g.h;
    cb_iv3 *dec = cb_iv3_open(w, h);
    FILE *f = fopen(outp, "wb");
    if (!dec || !f) {
        fprintf(stderr, "cannot start\n");
        return 1;
    }
    int cw = (w + 3) >> 2, ch = (h + 3) >> 2, cp = (cw + 15) & ~15;
    u8 *Y = malloc((size_t)w * h), *U = malloc((size_t)cp * ch), *V = malloc((size_t)cp * ch);
    u8 *pkt = NULL;
    size_t pcap = 0;
    int pics = 0, syncs = 0, errs = 0, empty = 0;
    for (u32 i = 0; i < g.n; i++) {
        const u8 *c = cb_gvd_chunk_data(&g, i);
        if (!c) {
            printf("frame %u: chunk unreadable\n", i);
            errs++;
            continue;
        }
        u32 vl = g.chunks[i].video;
        if (!vl) {                              /* no picture data (hpwvl's last six): nothing new */
            empty++;
            continue;
        }
        if (vl + 64 > pcap) {
            free(pkt);
            pcap = vl + 64;
            pkt = malloc(pcap);
        }
        memcpy(pkt, c + g.chunks[i].audio, vl);
        memset(pkt + vl, 0, 64);                /* FFmpeg's zeroed packet padding */
        int r = cb_iv3_decode(dec, pkt, (int)vl);
        if (r < 0) {
            printf("frame %u: decode error %d\n", i, r);
            errs++;
            continue;
        }
        if (r == 0) {
            syncs++;
            continue;
        }
        cb_iv3_output(dec, Y, w, U, cp, V, cp);
        fwrite(Y, 1, (size_t)w * h, f);
        for (int y = 0; y < ch; y++)
            fwrite(U + (size_t)y * cp, 1, cw, f);
        for (int y = 0; y < ch; y++)
            fwrite(V + (size_t)y * cp, 1, cw, f);
        pics++;
    }
    fclose(f);
    printf("%s: %dx%d, %u frames: %d pictures, %d sync, %d empty, %d errors\n", in, w, h, g.n, pics, syncs, empty,
           errs);
    cb_iv3_close(dec);
    free(Y);
    free(U);
    free(V);
    free(pkt);
    cb_gvd_close(&g);
    free(d);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "iv3"))
        return iv3(argv[2], argv[3]);
    if (argc >= 3 && !strcmp(argv[1], "list")) {
        cb_fsh2 a;
        if (cb_fsh2_open(&a, argv[2])) {
            fprintf(stderr, "%s: not an FSH2 archive\n", argv[2]);
            return 1;
        }
        for (u32 i = 0; i < a.count; i++)
            printf("%-28s %10u\n", a.ents[i].name, a.ents[i].end - a.ents[i].start);
        cb_fsh2_close(&a);
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "extract")) {
        cb_fsh2 a;
        if (cb_fsh2_open(&a, argv[2])) {
            fprintf(stderr, "%s: not an FSH2 archive\n", argv[2]);
            return 1;
        }
        mkdir_(argv[3]);
        int bad = 0;
        for (u32 i = 0; i < a.count; i++) {
            const cb_fsh2_entry *e = &a.ents[i];
            int want = argc == 4;
            for (int k = 4; k < argc && !want; k++)
                want = cb_fsh2_find(&a, argv[k]) == e;
            if (!want)
                continue;
            size_t n;
            u8 *d = cb_fsh2_read(&a, e, &n);
            char path[1024];
            snprintf(path, sizeof path, "%s/%s", argv[3], e->name);
            FILE *f = d ? fopen(path, "wb") : NULL;
            if (!f || fwrite(d, 1, n, f) != n) {
                fprintf(stderr, "%s: failed\n", e->name);
                bad++;
            }
            if (f)
                fclose(f);
            free(d);
        }
        cb_fsh2_close(&a);
        return bad != 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "walk")) {
        int ok = 0, bad = 0;
        for (int i = 2; i < argc; i++) {
            cb_gsf g;
            if (load(argv[i], &g)) {
                bad++;
                continue;
            }
            ok++;
            cb_gsf_free(&g);
        }
        printf("%d files walked to the end, %d problems\n", ok, bad);
        return bad != 0;
    }
    if (argc == 5 && !strcmp(argv[1], "view"))
        return view_one(argv[2], atoi(argv[3]), argv[4]) < 0;
    if (argc >= 5 && !strcmp(argv[1], "views")) {
        mkdir_(argv[3]);
        int n = 0, bad = 0;
#ifdef _WIN32
        char pat[1024];
        snprintf(pat, sizeof pat, "%s/*.gsf", argv[2]);
        struct _finddata_t fd;
        intptr_t hnd = _findfirst(pat, &fd);
        if (hnd == -1)
            return 1;
        do {
            const char *fname = fd.name;
#else
        DIR *dir = opendir(argv[2]);
        struct dirent *de;
        if (!dir)
            return 1;
        while ((de = readdir(dir))) {
            const char *fname = de->d_name;
            size_t L = strlen(fname);
            if (L < 4 || strcmp(fname + L - 4, ".gsf"))
                continue;
#endif
            char in[1024], out[1024];
            snprintf(in, sizeof in, "%s/%s", argv[2], fname);
            for (int k = 4; k < argc; k++) {
                snprintf(out, sizeof out, "%s/%s_%s.bmp", argv[3], base_name(fname), argv[k]);
                int rc = view_one(in, atoi(argv[k]), out);
                if (rc < 0) bad++;
                else if (rc == 0) n++;
            }
#ifdef _WIN32
        } while (_findnext(hnd, &fd) == 0);
        _findclose(hnd);
#else
        }
        closedir(dir);
#endif
        printf("%d views written, %d problems\n", n, bad);
        return bad != 0;
    }
    fprintf(stderr, "usage: see the top of src/tools/cbtool.c\n");
    return 2;
}
