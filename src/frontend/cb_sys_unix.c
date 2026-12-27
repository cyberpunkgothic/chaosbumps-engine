/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The launcher's own parts for macOS and Linux (cb_sys.h), over src/compat. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <windows.h>

#include <limits.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <sys/mount.h>
#include <sys/param.h>
#else
#include <mntent.h>
#endif

#include <SDL3/SDL.h>

#include "cb_sys.h"
#include "../compat/ico.h"

static const unsigned char ICO[] = {
#embed "launcher.ico"
};

static void put(wchar_t *out, size_t n, const wchar_t *fmt, ...)
{
    va_list va;
    va_start(va, fmt);
    _vsnwprintf(out, n, fmt, va);
    va_end(va);
    out[n - 1] = 0;
}

static void inward(const char *path, wchar_t *out)      /* a path of this system's to the program's kind */
{
    cbw_from_utf8(path, out, CB_PATH);
    for (wchar_t *c = out; *c; c++) if (*c == L'/') *c = L'\\';
}

static int there(const wchar_t *p) { return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }

/* --- places ------------------------------------------------------------------------------------------------- */

static char program[PATH_MAX], app[PATH_MAX];           /* this program; the app it's in, or "" */

void cb_sys_folders(wchar_t *exe, wchar_t *beside)
{
    char p[PATH_MAX], real[PATH_MAX];
#ifdef __APPLE__
    uint32_t n = sizeof p;
    if (_NSGetExecutablePath(p, &n) || !realpath(p, real)) strcpy(real, "./launcher");
#else
    ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
    p[n > 0 ? n : 0] = 0;
    if (n <= 0 || !realpath(p, real)) strcpy(real, "./launcher");
#endif
    strcpy(program, real);
    strrchr(real, '/')[1] = 0;
    inward(real, exe);
    char *in = strstr(real, ".app/Contents/MacOS/");
    if (in) {
        in[4] = 0;
        strcpy(app, real);
        strrchr(real, '/')[1] = 0;
    }
    inward(real, beside);
}

int cb_sys_user_data(wchar_t *settings, wchar_t *games)
{
    char p[PATH_MAX];
    const char *home = getenv("HOME"), *data = getenv("XDG_DATA_HOME");
    if (!home || home[0] != '/') return 0;
#ifdef __APPLE__
    (void)data;
    snprintf(p, sizeof p, "%s/Library/Application Support", home);
#else
    if (data && data[0] == '/') snprintf(p, sizeof p, "%s", data);
    else snprintf(p, sizeof p, "%s/.local/share", home);
#endif
    for (char *c = p + 1; ; c++) if (!*c || *c == '/') { char was = *c; *c = 0; mkdir(p, 0755); *c = was; if (!was) break; }
    if (strlen(p) > CB_PATH - 40) return 0;
    inward(p, settings);
    wcscat(settings, L"\\ChaosBumps");
    mkdir(strcat(p, "/ChaosBumps"), 0755);
    put(games, CB_PATH, L"%ls\\Games", settings);
    return 1;
}

int cb_sys_manual(const wchar_t *beside, wchar_t *out)
{
    put(out, CB_PATH, L"%lsManual.html", beside);
    if (there(out)) return 1;
    inward(app, out);                                   /* the app's own copy, for when it was moved by itself */
    wcsncat(out, L"\\Contents\\Resources\\Manual.html", CB_PATH - wcslen(out) - 1);
    return app[0] && there(out);
}

int cb_sys_player(int k, const wchar_t *exe, wchar_t *out)
{
    static const wchar_t *const NAME[] = {L"horrorland", L"chaosisland", L"mutant", L"smallsoldiers"}, *const WHERE[] = {L"bin\\", L""};
    for (int i = 0; i < 2; i++) {
        put(out, CB_PATH, L"%ls%ls%ls", exe, WHERE[i], NAME[k]);
        if (there(out)) return 1;
    }
    return 0;
}

/* --- the window --------------------------------------------------------------------------------------------- */

HWND cb_sys_window(WNDPROC proc, const wchar_t *title, int hidden) { return cbw_window(proc, title, hidden, ICO, sizeof ICO); }
int cb_sys_hand_over(int game, UINT m) { (void)game; (void)m; return 0; }       /* a second one just opens */
void cb_sys_room(HWND w, int *width, int *height) { cbw_work_area(w, width, height); }
void cb_sys_place(HWND w, int cw, int ch) { cbw_place(w, cw, ch); }
int cb_sys_disc_changed(WPARAM wp) { return wp == 1; }

static cb_image *from_surface(SDL_Surface *s, int n)    /* S is freed; N pixels across */
{
    cb_image *i = s ? cb_image_new(s->w, s->h) : NULL, *r = NULL;
    for (int y = 0; i && y < s->h; y++) memcpy(i->px + (size_t)y * (size_t)s->w, (char *)s->pixels + y * s->pitch, (size_t)s->w * 4);
    SDL_DestroySurface(s);
    if (i && i->w == n && i->h == n) return i;
    if (i) r = cb_image_scale(i, n, n, 0);
    cb_image_free(i);
    return r;
}

cb_image *cb_sys_icon(int n)
{
    SDL_Surface *s = ico_surface(ICO, sizeof ICO, n);
    if (s && s->format != SDL_PIXELFORMAT_ARGB8888) { SDL_Surface *c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888); SDL_DestroySurface(s); s = c; }
    return from_surface(s, n);
}

/* --- finding the games --------------------------------------------------------------------------------------- */

int cb_sys_discs(wchar_t (*path)[CB_PATH], int n)       /* what's mounted that is a disc, or the image of one */
{
    int k = 0;
#ifdef __APPLE__
    struct statfs *m;
    int c = getmntinfo(&m, MNT_NOWAIT);
    for (int i = 0; i < c && k < n; i++)
        if (!strcmp(m[i].f_fstypename, "cd9660") || !strcmp(m[i].f_fstypename, "udf")) inward(m[i].f_mntonname, path[k++]);
#else
    FILE *f = setmntent("/proc/self/mounts", "r");
    struct mntent *m;
    while (f && k < n && (m = getmntent(f)) != NULL)
        if (!strcmp(m->mnt_type, "iso9660") || !strcmp(m->mnt_type, "udf")) inward(m->mnt_dir, path[k++]);
    if (f) endmntent(f);
#endif
    return k;
}

int cb_sys_browse(HWND w, int folder, wchar_t *out)
{
    wchar_t p[CB_PATH];
    int r = cbw_ask_path(w, folder, folder ? L"Choose the game's folder" : L"Choose a disc image", p, CB_PATH);
    if (r > 0) put(out, CB_PATH, L"%ls", p);
    return r;
}

void cb_sys_open(HWND w, const wchar_t *path) { (void)w; cbw_open(path); }

void cb_sys_plain(wchar_t *path) { (void)path; }
HANDLE cb_sys_run(const wchar_t *const *argv)
{
    static char made[16][PATH_MAX];                     /* '/' paths: the arguments that are ours to turn round */
    static wchar_t w[16][PATH_MAX];
    const wchar_t *a[17] = {0};
    for (int i = 0; argv[i] && i < 16; i++) {
        if (argv[i][0] == L'-') { a[i] = argv[i]; continue; }
        cbw_path(argv[i], made[i], PATH_MAX);
        cbw_from_utf8(made[i], w[i], PATH_MAX);
        a[i] = w[i];
    }
    return cbw_run(a);
}

/* --- icons on the desktop ------------------------------------------------------------------------------------ */

/* GDIR's icon as a square of N pixels */
static cb_image *game_icon(const wchar_t *gdir, int n)
{
    wchar_t p[CB_PATH];
    char u[PATH_MAX];
    size_t len = 0;
    put(p, CB_PATH, L"%ls\\" CB_ICON_FILE, gdir);
    cbw_path(p, u, sizeof u);
    void *d = SDL_LoadFile(u, &len);
    SDL_Surface *s = d ? ico_surface(d, len, n) : NULL;
    if (s && s->format != SDL_PIXELFORMAT_ARGB8888) { SDL_Surface *c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888); SDL_DestroySurface(s); s = c; }
    cb_image *i = from_surface(s, n);
    SDL_free(d);
    return i;
}

static void *png_of(cb_image *i, size_t *n)             /* SDL_free it; I is freed */
{
    void *r = NULL;
    SDL_Surface *s = i ? SDL_CreateSurfaceFrom(i->w, i->h, SDL_PIXELFORMAT_ARGB8888, i->px, i->w * 4) : NULL;
    SDL_IOStream *io = s ? SDL_IOFromDynamicMem() : NULL;
    if (io && SDL_SavePNG_IO(s, io, false)) {
        Sint64 size = SDL_GetIOSize(io);
        if (size > 0 && (r = SDL_malloc((size_t)size)) != NULL) {
            SDL_SeekIO(io, 0, SDL_IO_SEEK_SET);
            *n = SDL_ReadIO(io, r, (size_t)size);
        }
    }
    if (io) SDL_CloseIO(io);
    SDL_DestroySurface(s);
    cb_image_free(i);
    return r;
}

static int write_all(const char *path, const void *d, size_t n, int mode)
{
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(d, 1, n, f) == n;
    return !fclose(f) && ok && !chmod(path, (mode_t)mode);
}

static int file_has(const char *path, const char *what)
{
    size_t n = 0;
    char *d = SDL_LoadFile(path, &n);                   /* it ends with a 0 of SDL's */
    int r = d && strstr(d, what) != NULL;
    SDL_free(d);
    return r;
}

#ifdef __APPLE__
#define ENDING ".app"
#define CORE "/Contents/MacOS/play"

/* a small app that opens ours with --play */
static int make_icon(const char *at, const char *name, const char *key, const wchar_t *gdir)
{
    static const struct { char type[5]; int n; } KIND[] = {{"icp4", 16}, {"icp5", 32}, {"ic07", 128}, {"ic08", 256}, {"ic09", 512}};
    char p[PATH_MAX + 64], s[3 * PATH_MAX + 1200], q[2 * PATH_MAX];
    unsigned char *icns = calloc(1, 4 << 20);
    size_t k = 8, j = 0;
    int ok = 1;
    if (!icns || strstr(program, "/AppTranslocation/")) { free(icns); return 0; }       /* not its real place: macOS is running a copy */
    for (const char *c = app[0] ? app : program; *c && j + 5 < sizeof q; c++) {         /* for sh, in '...' */
        if (*c == '\'') { memcpy(q + j, "'\\''", 4); j += 4; } else q[j++] = *c;
    }
    q[j] = 0;
    static const char *const DIRS[] = {"", "/Contents", "/Contents/MacOS", "/Contents/Resources"};
    for (int i = 0; i < 4; i++) { snprintf(p, sizeof p, "%s%s", at, DIRS[i]); mkdir(p, 0755); }
    for (size_t i = 0; i < sizeof KIND / sizeof KIND[0]; i++) {
        size_t n = 0;
        void *png = png_of(game_icon(gdir, KIND[i].n), &n);
        if (png && k + n + 8 < 4 << 20) {
            size_t t = n + 8;
            memcpy(icns + k, KIND[i].type, 4);
            for (int b = 0; b < 4; b++) icns[k + 4 + (size_t)b] = (unsigned char)(t >> (24 - 8 * b));
            memcpy(icns + k + 8, png, n);
            k += t;
        }
        SDL_free(png);
    }
    memcpy(icns, "icns", 4);
    for (int b = 0; b < 4; b++) icns[4 + b] = (unsigned char)(k >> (24 - 8 * b));
    snprintf(p, sizeof p, "%s/Contents/Resources/icon.icns", at);
    ok &= write_all(p, icns, k, 0644);
    free(icns);
    snprintf(s, sizeof s, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
             "<plist version=\"1.0\"><dict>\n<key>CFBundleExecutable</key><string>play</string>\n<key>CFBundleIconFile</key><string>icon</string>\n"
             "<key>CFBundleIdentifier</key><string>io.github.cyberpunkgothic.chaosbumps.play.%s</string>\n<key>CFBundleName</key><string>%s</string>\n"
             "<key>CFBundlePackageType</key><string>APPL</string>\n<key>CFBundleVersion</key><string>1.0</string>\n<key>LSUIElement</key><true/>\n</dict></plist>\n", key, name);
    snprintf(p, sizeof p, "%s/Contents/Info.plist", at);
    ok &= write_all(p, s, strlen(s), 0644);
    snprintf(s, sizeof s, app[0] ? "#!/bin/sh\n# ChaosBumps Engine --play %s\nexec open -n '%s' --args --play %s\n" : "#!/bin/sh\n# ChaosBumps Engine --play %s\nexec '%s' --play %s\n", key, q, key);
    snprintf(p, sizeof p, "%s" CORE, at);
    return write_all(p, s, strlen(s), 0755) && ok;
}

static int unmake_icon(const char *at)                  /* just what's made above */
{
    static const char *const F[] = {CORE, "/Contents/Resources/icon.icns", "/Contents/Info.plist"}, *const D[] = {"/Contents/MacOS", "/Contents/Resources", "/Contents", ""};
    char p[PATH_MAX + 64];
    for (int i = 0; i < 3; i++) { snprintf(p, sizeof p, "%s%s", at, F[i]); unlink(p); }
    for (int i = 0; i < 4; i++) { snprintf(p, sizeof p, "%s%s", at, D[i]); rmdir(p); }
    struct stat st;
    return lstat(at, &st) != 0;
}
#else
#define ENDING ".desktop"
#define CORE ""

static int make_icon(const char *at, const char *name, const char *key, const wchar_t *gdir)
{
    char png[PATH_MAX], q[4 * PATH_MAX], s[6 * PATH_MAX], dir[PATH_MAX];
    size_t n = 0, j = 0;
    wchar_t w[CB_PATH];
    put(w, CB_PATH, L"%ls\\icon.png", gdir);            /* what a .desktop file may name; an .ico it may not */
    cbw_path(w, png, sizeof png);
    void *d = png_of(game_icon(gdir, 256), &n);
    int ok = d && write_all(png, d, n, 0644);
    SDL_free(d);
    for (const char *c = program; *c && j + 5 < sizeof q; c++) {    /* Exec's two layers of quoting */
        if (strchr("\"`$", *c)) { q[j++] = '\\'; q[j++] = '\\'; }
        else if (*c == '\\') { q[j++] = '\\'; q[j++] = '\\'; q[j++] = '\\'; }
        else if (*c == '%') q[j++] = '%';
        q[j++] = *c;
    }
    q[j] = 0;
    snprintf(dir, sizeof dir, "%s", program);
    *strrchr(dir, '/') = 0;
    snprintf(s, sizeof s, "[Desktop Entry]\nType=Application\nVersion=1.0\nName=%s\nComment=Played by ChaosBumps Engine\nExec=\"%s\" --play %s\nPath=%s\nIcon=%s\n"
             "Terminal=false\nCategories=Game;\n", name, q, key, dir, ok ? png : "applications-games");
    if (!write_all(at, s, strlen(s), 0755)) return 0;
    /* GNOME's desktop asks the user to allow it unless it's marked as trusted; others go by it being executable */
    const wchar_t *gio[] = {L"/usr/bin/gio", L"set", NULL, L"metadata::trusted", L"true", NULL};
    wchar_t wat[PATH_MAX];
    cbw_from_utf8(at, wat, PATH_MAX);
    gio[2] = wat;
    HANDLE h = access("/usr/bin/gio", X_OK) ? NULL : cbw_run(gio);
    if (h) { WaitForSingleObject(h, INFINITE); CloseHandle(h); }
    return 1;
}

static int unmake_icon(const char *at) { return !unlink(at); }
#endif

int cb_sys_desk_icon(int k, int op, const wchar_t *name, const wchar_t *gdir, const wchar_t *settings, const wchar_t *test)
{
    char desk[PATH_MAX], at[2][PATH_MAX + 80], core[PATH_MAX + 120], n8[200], key[64], want[100], mark[PATH_MAX];
    wchar_t w[CB_PATH];
    struct stat st;
    int ours = -1, spare = -1, ok;
    /* a note of ours that there is one: until there is, the desktop isn't looked at (macOS asks the user first) */
    put(w, CB_PATH, L"%ls\\%ls", settings, CB_GAME_DIR[k]);
    CreateDirectoryW(w, NULL);
    wcsncat(w, L"\\desktop.txt", CB_PATH - wcslen(w) - 1);
    cbw_path(w, mark, sizeof mark);
    if (op != 'm' && lstat(mark, &st)) return 0;
    if (test) { CreateDirectoryW(test, NULL); cbw_path(test, desk, sizeof desk); }
    else {
        const char *d = SDL_GetUserFolder(SDL_FOLDER_DESKTOP);
        if (!d || !d[0]) return 0;
        snprintf(desk, sizeof desk, "%s", d);
        if (desk[1] && desk[strlen(desk) - 1] == '/') desk[strlen(desk) - 1] = 0;
    }
    put(w, CB_PATH, L"%ls", name);
    cbw_path(w, n8, sizeof n8);
    cbw_path(CB_GAME_DIR[k], key, sizeof key);
    snprintf(want, sizeof want, "--play %s\n", key);
    for (int i = 1; i >= 0; i--) {
        snprintf(at[i], sizeof at[i], "%s/%s%s" ENDING, desk, n8, i ? " (ChaosBumps)" : "");
        snprintf(core, sizeof core, "%s" CORE, at[i]);
        if (lstat(at[i], &st)) spare = i;
        else if (file_has(core, want)) ours = i;
    }
    if (op == 'f') return ours >= 0;
    if (op == 'd') {
        ok = ours >= 0 && unmake_icon(at[ours]);
        if (ok) unlink(mark);
        return ok;
    }
    if (ours < 0 && spare < 0) return 0;
    ok = make_icon(at[ours >= 0 ? ours : spare], n8, key, gdir);
    if (ok) write_all(mark, "There is an icon for this game on the desktop.\n", 47, 0644);
    return ok;
}
