/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* cbtool: the C core from the command line, for checking it against the Python tools.
 *
 *   cbtool list ARCHIVE.cfs                     the archive's files
 *   cbtool extract ARCHIVE.cfs OUTDIR [NAME...] write files out
 *   cbtool walk FILE.gsf ...                    parse every object; report problems only
 *   cbtool view FILE.gsf SCROLL OUT.bmp         the 640-wide screen view (links applied, nothing hidden)
 *   cbtool views GSFDIR OUTDIR SCROLL...        view every scene at each scroll (OUTDIR/NAME_SCROLL.bmp)
 *   cbtool smk FILE.smk OUT.rgb [OUT.pcm]       decode a Smacker video: every frame as raw rgb24 (and track
 *                                               0's audio), as ffmpeg decodes it (Chaos Island, Mutant)
 *   cbtool iv3 FILE.gvd OUT.yuv                 decode an Indeo 3 video: every picture as raw yuv410p
 *                                               (as ffmpeg -f rawvideo -pix_fmt yuv410p -fps_mode passthrough)
 *   cbtool run GSFDIR SCENE.gsf [--scroll X] [--ms N] [--fps N] [--gvd DIR] [--pcm DIR]
 *              [--event NAME|0xHASH@MS] [--click X,Y@MS] [--move X,Y@MS] [--down X,Y@MS] [--up X,Y@MS]
 *              [--key ESC|ENTER|BS|END|SPACE|C@MS] [--saves DIR/] [--save-blob OUT.bin]
 *                                               run a scene with the script VM; prints the same log as
 *                                               tools/hlvm.py run
 *              [--wav OUT.wav [--headroom DB]] ... the run's sound, as hlvm mixes it (6 dB headroom default)
 *              [--pan DX,FRAMES@MS]            ... scroll DX a frame for FRAMES frames (as a player's pan)
 *              [--follow]                      ... or as the player: through gotos and their transitions
 *              [--set VAR=VALUE]               ... a variable before the start (CB_ANIM_DEBUG=1 logs animations)
 *   cbtool smoke GSFDIR [FILE...] [--list]      start every scene and run 10 s (as hlvm.py smoke)
 *   cbtool vrgb FILE.gvd OUT.rgb [FIRST [LAST]] every frame's picture as raw rgb24 in the video's frame size
 *                                               (RRAG frames drawn on black), seeking to each in turn
 *   cbtool maze FILE.tex FILE.maz DROP OUT.bmp [--at X,Y,ANGLE] [--keys KEYS]
 *                                               the 3D maze from PLAYER_DROP: one frame per key (u d l r =
 *                                               arrows, a = action, q = quit, . = none; capitals and
 *                                               digits are typed, e.g. FIZBINT = the cheat, all tokens),
 *                                               then the view
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "cb_fsh2.h"
#include "cb_gsf.h"
#include "cb_view.h"
#include "cb_gvd.h"
#include "ffmpeg/cb_indeo3.h"
#include "ffmpeg/cb_smk.h"
#include "cb_vm.h"
#include "cb_maze.h"
#include "cb_slots.h"
#include "cb_video.h"

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define mkdir_(p) _mkdir(p)
#else
#include <dirent.h>
#include <strings.h>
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

/* every frame as rgb24 (as ffmpeg -i F.smk -map 0:v -f rawvideo -pix_fmt rgb24 -fps_mode passthrough), and
 * optionally every audio track 0 chunk's samples as they decode (as ffmpeg -map 0:a:0 -f u8 / s16le) */
static int smk(const char *in, const char *outp, const char *aoutp)
{
    size_t n;
    u8 *d = cb_read_file(in, &n);
    cb_smk *s = d ? cb_smk_open(d, n) : NULL;
    if (!s) {
        fprintf(stderr, "%s: not a Smacker file we can play\n", in);
        free(d);
        return 1;
    }
    FILE *f = fopen(outp, "wb"), *af = aoutp ? fopen(aoutp, "wb") : NULL;
    if (!f || (aoutp && !af)) {
        fprintf(stderr, "cannot write\n");
        return 1;
    }
    u8 *rgb = malloc((size_t)s->width * s->height * 3);
    int errs = 0;
    long long samples = 0;
    for (u32 i = 0; i < s->frames; i++) {
        if (cb_smk_next(s) < 0) {
            printf("frame %u: decode error\n", i);
            errs++;
        }
        int stride;
        const u8 *px = cb_smk_pixels(s, &stride);
        const u32 *pal = cb_smk_palette(s);
        for (u32 y = 0; y < s->height; y++)
            for (u32 x = 0; x < s->width; x++) {
                u32 c = pal[px[(size_t)y * stride + x]];
                u8 *o = rgb + ((size_t)y * s->width + x) * 3;
                o[0] = (u8)(c >> 16); o[1] = (u8)(c >> 8); o[2] = (u8)c;
            }
        fwrite(rgb, 1, (size_t)s->width * s->height * 3, f);
        if (af && s->audio[0]) {
            fwrite(s->audio[0], (size_t)s->track[0].channels * (s->track[0].bits / 8), (size_t)s->audio_samples[0], af);
            samples += s->audio_samples[0];
        }
    }
    printf("%s: %s %ux%u, %u frames, %.2f ms a frame, flags %#x, %d errors", in, s->tag == 0x324B4D53 ? "SMK2" : "SMK4",
           s->width, s->height, s->frames, s->ms_per_frame, s->flags, errs);
    for (int t = 0; t < 7; t++)
        if (s->track[t].rate)
            printf("; track %d: %u Hz, %d ch, %d bit%s", t, s->track[t].rate, s->track[t].channels, s->track[t].bits,
                   s->track[t].packed ? ", packed" : "");
    if (af) printf("; %lld samples", samples);
    printf("\n");
    fclose(f);
    if (af) fclose(af);
    free(rgb);
    cb_smk_close(s);
    free(d);
    return errs != 0;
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

/* --- the script VM ------------------------------------------------------------------------------------------- */

typedef struct dirs {
    char gsf[1024], gvd[1024], pcm[1024];
} dirs;

static int name_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* the folder's .gsf files, sorted (malloc'd names); how many */
static int list_gsf(const char *dir, char **files, int cap)
{
    int nf = 0;
#ifdef _WIN32
    char pat[1100];
    snprintf(pat, sizeof pat, "%s/*.gsf", dir);
    struct _finddata_t fd;
    intptr_t h = _findfirst(pat, &fd);
    if (h == -1) return 0;
    do { if (nf < cap) files[nf++] = _strdup(fd.name); } while (_findnext(h, &fd) == 0);
    _findclose(h);
#else
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return 0;
    while ((e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n > 4 && !strcasecmp(e->d_name + n - 4, ".gsf") && nf < cap) files[nf++] = strdup(e->d_name);
    }
    closedir(d);
#endif
    qsort(files, nf, sizeof *files, name_cmp);
    return nf;
}

static int is_dir(const char *p)
{
#ifdef _WIN32
    struct _finddata_t fd;
    intptr_t h = _findfirst(p, &fd);
    if (h == -1) return 0;
    _findclose(h);
    return (fd.attrib & _A_SUBDIR) != 0;
#else
    struct stat st;
    return !stat(p, &st) && S_ISDIR(st.st_mode);
#endif
}

/* GSFDIR/../NAME if that is a folder, else GSFDIR (as hlvm) */
static void sibling(const char *gsfdir, const char *name, char *out, size_t n)
{
    char full[1024];
#ifdef _WIN32
    if (!_fullpath(full, gsfdir, sizeof full)) snprintf(full, sizeof full, "%s", gsfdir);
#else
    if (!realpath(gsfdir, full)) snprintf(full, sizeof full, "%s", gsfdir);
#endif
    size_t L = strlen(full);
    while (L && (full[L - 1] == '/' || full[L - 1] == '\\')) full[--L] = 0;
    char *s1 = strrchr(full, '/'), *s2 = strrchr(full, '\\'), *s = s1 > s2 ? s1 : s2;
    if (s) *s = 0;
    snprintf(out, n, "%s/%s", full, name);
    if (!is_dir(out)) snprintf(out, n, "%s", gsfdir);
}

static u8 *open_game_file(void *ctx, int kind, const char *name, size_t *size, char *real, size_t realsz)
{
    dirs *d = ctx;
    const char *dir = kind == CB_FILE_GSF ? d->gsf : kind == CB_FILE_GVD ? d->gvd : d->pcm;
    char path[1200];
    if (!name[0] || strpbrk(name, "*?/\\")) return NULL;
    snprintf(path, sizeof path, "%s/%s", dir, name);
#ifdef _WIN32
    struct _finddata_t fd;
    intptr_t h = _findfirst(path, &fd);
    if (h == -1) return NULL;
    _findclose(h);
    if (fd.attrib & _A_SUBDIR) return NULL;
    snprintf(real, realsz, "%s", fd.name);
    snprintf(path, sizeof path, "%s/%s", dir, fd.name);
#else
    DIR *dd = opendir(dir);                             /* the name in any case, as Windows finds it */
    struct dirent *e;
    real[0] = 0;
    while (dd && !real[0] && (e = readdir(dd))) if (!strcasecmp(e->d_name, name)) snprintf(real, realsz, "%s", e->d_name);
    if (dd) closedir(dd);
    if (!real[0]) return NULL;
    snprintf(path, sizeof path, "%s/%s", dir, real);
#endif
    return cb_read_file(path, size);
}

static int parse_xy(const char *s, int *x, int *y, double *ms)
{
    const char *at = strchr(s, '@');
    *ms = at ? atof(at + 1) : 0;
    return sscanf(s, "%d,%d", x, y) == 2;
}

/* the run's sound as hlvm --wav writes it: 16-bit mono at 22050 Hz, 0 .. the end time */
static int write_mix(cb_vm *vm, const char *path, double headroom)
{
    cb_vm_view v;
    cb_vm_view_info(vm, &v);
    const int rate = 22050;
    int n = (int)(v.t * rate / 1000) + 1;
    float *acc = calloc(n, sizeof *acc);
    s16 *pcm = malloc(n * sizeof *pcm);
    cb_vm_mix(vm, 0, n, rate, v.t, acc);
    int over = cb_mix_out(acc, n, headroom, pcm);
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "can't write %s\n", path); free(acc); free(pcm); return 1; }
    u32 data = (u32)n * 2, h[11];
    memcpy(&h[0], "RIFF", 4); h[1] = 36 + data; memcpy(&h[2], "WAVE", 4); memcpy(&h[3], "fmt ", 4);
    h[4] = 16; h[5] = 1 | 1 << 16; h[6] = rate; h[7] = rate * 2; h[8] = 2 | 16 << 16;
    memcpy(&h[9], "data", 4); h[10] = data;
    fwrite(h, 4, 11, f); fwrite(pcm, 2, n, f); fclose(f);
    printf("sound mix %.2f s, %g dB headroom, %d samples %s -> %s\n", v.t / 1000, headroom, over,
           headroom ? "soft-limited" : "clipped", path);
    free(acc); free(pcm);
    return 0;
}

static int tool_slot_read(void *ctx, int slot, char *label, size_t labelsz, u8 **blob, size_t *n)
{
    return cb_slot_read((const char *)ctx, slot, label, labelsz, blob, n);
}
static int tool_slot_write(void *ctx, int slot, const char *label, const u8 *blob, size_t n)
{
    return cb_slot_write((const char *)ctx, slot, label, blob, n);
}

static int vm_run(int argc, char **argv)
{
    dirs d;
    snprintf(d.gsf, sizeof d.gsf, "%s", argv[2]);
    sibling(argv[2], "gvd", d.gvd, sizeof d.gvd);
    sibling(argv[2], "pcm", d.pcm, sizeof d.pcm);
    int scroll = 0, follow = 0, nset = 0;
    unsigned long seed = 1;
    unsigned long long sets[32][2];
    double ms = 0, fps = 30, headroom = 6;
    const char *wav = NULL, *blob_out = NULL;
    static char saves[1024];
    cb_vm_input *in = calloc(argc, sizeof *in);
    int nin = 0;
    for (int i = 4; i + 1 < argc + 1; i++) {
        const char *o = argv[i];
        if (!strcmp(o, "--follow")) { follow = 1; continue; }
        if (!strcmp(o, "--set") && i + 1 < argc) {      /* VAR=VALUE (hex names, e.g. 0xC000001E=2), before the start */
            char *e = strchr(argv[++i], '=');
            if (!e || nset == 32) { fprintf(stderr, "--set VAR=VALUE\n"); return 2; }
            sets[nset][0] = strtoull(argv[i], NULL, 0); sets[nset][1] = strtoull(e + 1, NULL, 0); nset++;
            continue;
        }
        if (i + 1 >= argc) { fprintf(stderr, "%s: needs a value\n", o); return 2; }
        const char *v = argv[++i];
        if (!strcmp(o, "--scroll")) scroll = atoi(v);
        else if (!strcmp(o, "--ms")) ms = atof(v);
        else if (!strcmp(o, "--fps")) fps = atof(v);
        else if (!strcmp(o, "--seed")) seed = strtoul(v, NULL, 0);   /* the script's random numbers (default 1) */
        else if (!strcmp(o, "--wav")) wav = v;
        else if (!strcmp(o, "--headroom")) headroom = atof(v);
        else if (!strcmp(o, "--gvd")) snprintf(d.gvd, sizeof d.gvd, "%s", v);
        else if (!strcmp(o, "--pcm")) snprintf(d.pcm, sizeof d.pcm, "%s", v);
        else if (!strcmp(o, "--event") || !strcmp(o, "--click")) {
            cb_vm_input *e = &in[nin++];
            if (strchr(v, ',')) { e->kind = CB_IN_CLICK; parse_xy(v, &e->x, &e->y, &e->ms); }
            else {
                char name[256];
                const char *at = strchr(v, '@');
                size_t L = at ? (size_t)(at - v) : strlen(v);
                snprintf(name, sizeof name, "%.*s", (int)L, v);
                e->kind = CB_IN_NAME;
                e->ms = at ? atof(at + 1) : 0;
                e->name = (name[0] == '0' && (name[1] == 'x' || name[1] == 'X')) ? (u32)strtoul(name + 2, NULL, 16)
                                                                                 : cb_hash(name);
            }
        } else if (!strcmp(o, "--pan")) {          /* DX,FRAMES@MS: scroll DX a frame for FRAMES frames */
            int dx, frames; double at;
            parse_xy(v, &dx, &frames, &at);
            in = realloc(in, (argc + nin + frames) * sizeof *in);
            for (int k = 0; k < frames; k++) {
                cb_vm_input *e = &in[nin++];
                memset(e, 0, sizeof *e);
                e->kind = CB_IN_SCROLL; e->x = dx; e->ms = at + k * 1000.0 / fps;
            }
        } else if (!strcmp(o, "--key")) {          /* a key going down (the game's virtual-key codes) */
            cb_vm_input *e = &in[nin++];
            char name[32];
            const char *at = strchr(v, '@');
            snprintf(name, sizeof name, "%.*s", at ? (int)(at - v) : (int)strlen(v), v);
            e->kind = CB_IN_KEY;
            e->ms = at ? atof(at + 1) : 0;
            e->x = !strcmp(name, "ESC") ? 0x1B : !strcmp(name, "ENTER") ? 0x0D : !strcmp(name, "BS") ? 8
                 : !strcmp(name, "END") ? 0x23 : !strcmp(name, "SPACE") ? 0x20 : strlen(name) == 1 ? toupper((unsigned char)name[0]) : 0;
        } else if (!strcmp(o, "--saves")) {
            snprintf(saves, sizeof saves, "%s", v);
        } else if (!strcmp(o, "--save-blob")) {
            blob_out = v;
        } else if (!strcmp(o, "--move") || !strcmp(o, "--down") || !strcmp(o, "--up")) {
            cb_vm_input *e = &in[nin++];
            e->kind = o[2] == 'm' ? CB_IN_MOVE : o[2] == 'd' ? CB_IN_DOWN : CB_IN_UP;
            parse_xy(v, &e->x, &e->y, &e->ms);
        } else { fprintf(stderr, "unknown option %s\n", o); return 2; }
    }
    cb_vm *vm = cb_vm_new(open_game_file, &d, fps);
    if (saves[0]) cb_vm_set_slots(vm, tool_slot_read, tool_slot_write, saves);
    for (int k = 0; k < nset; k++) cb_vm_set_var(vm, (u32)sets[k][0], (long long)sets[k][1]);
    cb_vm_set_seed(vm, (u32)seed);
    int r;
    if (follow) {
        /* as the player: gotos go through their transitions to the next scene; the input is sent at its time
           (from the start), between frames, as the player does */
        cb_vm_set_follow(vm, 1);
        r = cb_vm_start(vm, argv[3], scroll);
        cb_vm_view v;
        cb_vm_view_info(vm, &v);
        double t0 = v.t, end = v.t + ms, shell_t = -1;
        int ni = 0;
        while (r == CB_VM_OK || (r == CB_VM_STOP && cb_vm_stop_info(vm)->kind == CB_STOP_SHELL)) {
            cb_vm_view_info(vm, &v);
            if (v.t >= end) break;
            if (r == CB_VM_OK && ni < nin && v.t >= t0 + in[ni].ms) { r = cb_vm_send(vm, &in[ni++]); continue; }
            if (r == CB_VM_STOP) {                  /* a shell request asked again at once (ms210's game): stop */
                if (v.t == shell_t) break;
                shell_t = v.t;
            }
            r = cb_vm_step(vm);
        }
    } else {
        r = cb_vm_load(vm, argv[3], scroll);
        if (r == CB_VM_OK) r = cb_vm_run_for(vm, ms, in, nin);
    }
    if (r == CB_VM_STOP) cb_vm_say(vm, "scene ended: %s", cb_vm_stop_text(vm));
    if (r == CB_VM_ERROR) { printf("ERROR %s\n", cb_vm_error(vm)); }
    else {
        static char hidden[65536];
        if (wav) write_mix(vm, wav, headroom);
        cb_vm_hidden(vm, hidden, sizeof hidden);
        printf("hidden at end: %s\n", hidden);
        cb_vm_view ve;
        cb_vm_view_info(vm, &ve);
        printf("scroll at end: %d\n", ve.scroll);
        if (blob_out) {                         /* the save gb.exe would write now */
            size_t bn;
            u8 *b = cb_vm_save_blob(vm, &bn);
            FILE *f = fopen(blob_out, "wb");
            if (f) { fwrite(b, 1, bn, f); fclose(f); }
            free(b);
        }
    }
    cb_vm_free(vm);
    free(in);
    return r == CB_VM_ERROR;
}

static void quiet(void *ctx, const char *line) { (void)ctx; (void)line; }

static int vm_smoke(int argc, char **argv)
{
    dirs d;
    snprintf(d.gsf, sizeof d.gsf, "%s", argv[2]);
    sibling(argv[2], "gvd", d.gvd, sizeof d.gvd);
    sibling(argv[2], "pcm", d.pcm, sizeof d.pcm);
    int listing = 0, nf = 0;
    char **files = calloc(4096, sizeof *files);
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--list")) listing = 1;
        else if (nf < 4096) files[nf++] = argv[i];
    }
    if (!nf) nf = list_gsf(argv[2], files, 4096);
    int ok = 0, bad = 0, ended = 0;
    for (int i = 0; i < nf; i++) {
        const char *base = base_name(files[i]);
        const char *s1 = strrchr(files[i], '/'), *s2 = strrchr(files[i], '\\'), *s = s1 > s2 ? s1 : s2;
        const char *fn = s ? s + 1 : files[i];
        (void)base;
        cb_vm *vm = cb_vm_new(open_game_file, &d, 30);
        cb_vm_set_log(vm, quiet, NULL);
        int r = cb_vm_load(vm, fn, 0);
        if (r == CB_VM_OK) r = cb_vm_run_for(vm, 10000, NULL, 0);
        if (r == CB_VM_OK) ok++;
        else if (r == CB_VM_STOP) { ended++; if (listing) printf("%s left: %s\n", fn, cb_vm_stop_text(vm)); }
        else { bad++; printf("%s ERROR %s\n", fn, cb_vm_error(vm)); }
        cb_vm_free(vm);
    }
    printf("%d ran 10 s, %d left the scene, %d failed\n", ok, ended, bad);
    return bad != 0;
}

static int vrgb(int argc, char **argv)
{
    size_t n;
    u8 *d = cb_read_file(argv[2], &n);
    cb_gvd g;
    if (!d || cb_gvd_open(&g, d, n)) { fprintf(stderr, "%s: not a gvd file\n", argv[2]); return 1; }
    cb_vdec *v = cb_vdec_new(&g);
    if (!v) { fprintf(stderr, "no decoder\n"); return 1; }
    int w = g.w, h = g.h < 0 ? -g.h : g.h;
    long first = argc > 4 ? atol(argv[4]) : 0, last = argc > 5 ? atol(argv[5]) : (long)g.n - 1;
    FILE *f = fopen(argv[3], "wb");
    u8 *row = malloc((size_t)w * h * 3);
    int pics = 0;
    for (long i = first; i <= last; i++) {
        cb_vpic p;
        memset(row, 0, (size_t)w * h * 3);
        if (cb_vdec_seek(v, i) && cb_vdec_picture(v, &p)) {
            for (int y = 0; y < p.h; y++)
                for (int x = 0; x < p.w; x++) {
                    int X = x + p.left, Y = y + p.top;
                    if (X < 0 || X >= w || Y < 0 || Y >= h) continue;
                    if (p.mask && !p.mask[(size_t)y * p.w + x]) continue;
                    u32 c = p.rgb[(size_t)y * p.w + x];
                    u8 *o = row + ((size_t)Y * w + X) * 3;
                    o[0] = (u8)(c >> 16); o[1] = (u8)(c >> 8); o[2] = (u8)c;
                }
            pics++;
        }
        fwrite(row, 1, (size_t)w * h * 3, f);
    }
    fclose(f);
    printf("%s: %dx%d kind %d, %d of %ld frames with a picture\n", argv[2], w, h, cb_vdec_kind(v), pics,
           last - first + 1);
    free(row);
    cb_vdec_free(v);
    cb_gvd_close(&g);
    free(d);
    return 0;
}

/* cbtool maze: run the 3D maze with scripted keys and write the last view */
static int maze_cmd(int argc, char **argv)
{
    size_t tn, mn;
    u8 *tex = cb_read_file(argv[2], &tn), *maz = cb_read_file(argv[3], &mn);
    if (!tex || !maz) { fprintf(stderr, "can't read %s or %s\n", argv[2], argv[3]); return 1; }
    char err[256];
    int won = 0;
    for (int i = 6; i < argc; i++) if (!strcmp(argv[i], "--won")) won = 1;
    cb_maze *m = cb_maze_new(tex, tn, maz, mn, atoi(argv[4]), strstr(argv[3], "maze10") != NULL, won, err,
                             sizeof err);
    if (!m) { fprintf(stderr, "maze: %s\n", err); return 1; }
    const char *keys = "";
    for (int i = 6; i < argc; i++) {
        if (!strcmp(argv[i], "--keys") && i + 1 < argc) keys = argv[++i];
        else if (!strcmp(argv[i], "--at") && i + 1 < argc) {
            int x, y, a;
            if (sscanf(argv[++i], "%d,%d,%d", &x, &y, &a) == 3) cb_maze_place(m, x, y, a);
        }
    }
    int st = CB_MAZE_PLAYING, f = 0;
    const char *dbg_env = getenv("CB_MAZE_DEBUG");        /* the beasts every N frames (1 = every 30) */
    int dbg_every = dbg_env ? atoi(dbg_env) : 0;
    if (dbg_env && dbg_every <= 1) dbg_every = 30;
    for (const char *k = keys; *k && st == CB_MAZE_PLAYING; k++, f++) {
        cb_maze_input in = { 320, 240, 0, {0} };
        if ((*k >= 'A' && *k <= 'Z') || (*k >= '0' && *k <= '9'))      /* typed (the "fizbin" cheat) */
            in.typed[0] = (char)(*k | (*k >= 'A' ? 0x20 : 0));
        switch (*k) {
        case 'u': in.keys = CB_MK_UP; break;
        case 'd': in.keys = CB_MK_DOWN; break;
        case 'l': in.keys = CB_MK_LEFT; break;
        case 'r': in.keys = CB_MK_RIGHT; break;
        case 'a': in.keys = CB_MK_ACTION; break;
        case 'q': in.keys = CB_MK_QUIT; break;
        default: break;
        }
        cb_maze_sfx s[8];
        int ns = 0;
        st = cb_maze_step(m, &in, s, &ns);
        if (dbg_every && (f % dbg_every == 0 || !k[1])) { char dbg[1024]; cb_maze_debug(m, dbg, sizeof dbg); printf("frame %d: %s\n", f, dbg); }
        for (int i = 0; i < ns; i++)
            printf("frame %d: %s %d\n", f, s[i].sound < CB_MS_COUNT ? cb_maze_sound_names[s[i].sound] : "music stop", s[i].volume);
    }
    int x, y, a;
    cb_maze_where(m, &x, &y, &a);
    printf("after %d frames: at %d,%d angle %d, tokens %d, won %d, state %d, exit %d\n", f, x, y, a, cb_maze_tokens(m), cb_maze_won(m),
           st, cb_maze_exit(m));
    static u8 pix[CB_MAZE_W * CB_MAZE_H];
    u8 pal[768];
    memset(pix, 0, sizeof pix);
    cb_maze_render(m, pix, pal);
    int rc = write_bmp(argv[5], CB_MAZE_W, CB_MAZE_H, pix, pal);
    cb_maze_free(m); free(tex); free(maz);
    return rc;
}

int main(int argc, char **argv)
{
    if (argc >= 4 && !strcmp(argv[1], "vrgb"))
        return vrgb(argc, argv);
    if (argc >= 6 && !strcmp(argv[1], "maze"))
        return maze_cmd(argc, argv);
    if (argc >= 4 && !strcmp(argv[1], "run"))
        return vm_run(argc, argv);
    if (argc >= 3 && !strcmp(argv[1], "smoke"))
        return vm_smoke(argc, argv);
    if ((argc == 4 || argc == 5) && !strcmp(argv[1], "smk"))
        return smk(argv[2], argv[3], argc == 5 ? argv[4] : NULL);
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
        static char *names[4096];
        int nf = list_gsf(argv[2], names, 4096);
        for (int i = 0; i < nf; i++) {
            const char *fname = names[i];
            char in[1024], out[1024];
            snprintf(in, sizeof in, "%s/%s", argv[2], fname);
            for (int k = 4; k < argc; k++) {
                snprintf(out, sizeof out, "%s/%s_%s.bmp", argv[3], base_name(fname), argv[k]);
                int rc = view_one(in, atoi(argv[k]), out);
                if (rc < 0) bad++;
                else if (rc == 0) n++;
            }
        }
        printf("%d views written, %d problems\n", n, bad);
        return bad != 0;
    }
    fprintf(stderr, "usage: see the top of src/tools/cbtool.c\n");
    return 2;
}
