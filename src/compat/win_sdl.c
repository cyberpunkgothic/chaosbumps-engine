/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The Windows functions the launcher uses, on SDL3 and POSIX (windows.h beside this says which and why). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "windows.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#include <SDL3/SDL.h>
#include "ico.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma clang diagnostic pop

extern char **environ;
static __thread DWORD last_error;

static BOOL result(int bad)
{
    if (!bad) return TRUE;
    last_error = errno == ENOENT ? ERROR_FILE_NOT_FOUND : errno == ENOTDIR ? ERROR_PATH_NOT_FOUND :
                 errno == EACCES || errno == EPERM ? ERROR_ACCESS_DENIED : (DWORD)errno + 1000;
    return FALSE;
}

DWORD GetLastError(void) { return last_error; }

/* --- text ---------------------------------------------------------------------------------------------------- */

static size_t put8(char *o, size_t k, size_t n, uint32_t c)
{
    if (k + 5 > n) return k;
    if (c < 0x80) o[k++] = (char)c;
    else if (c < 0x800) { o[k++] = (char)(0xC0 | c >> 6); o[k++] = (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { o[k++] = (char)(0xE0 | c >> 12); o[k++] = (char)(0x80 | (c >> 6 & 63)); o[k++] = (char)(0x80 | (c & 63)); }
    else { o[k++] = (char)(0xF0 | c >> 18); o[k++] = (char)(0x80 | (c >> 12 & 63)); o[k++] = (char)(0x80 | (c >> 6 & 63)); o[k++] = (char)(0x80 | (c & 63)); }
    return k;
}

static void to_utf8(const wchar_t *w, char *o, size_t n)
{
    size_t k = 0;
    for (; *w; w++) k = put8(o, k, n, (uint32_t)*w);
    o[k] = 0;
}

static int from_utf8(const char *s, wchar_t *o, size_t n, int strict)   /* characters written without the end, or -1 */
{
    const unsigned char *p = (const unsigned char *)s;
    size_t k = 0;
    while (*p && k + 1 < n) {
        int m = *p < 0x80 ? 0 : *p >> 5 == 6 ? 1 : *p >> 4 == 14 ? 2 : *p >> 3 == 30 ? 3 : -1;
        uint32_t c = m <= 0 ? *p : *p & (0x3F >> m);
        for (int i = 1; i <= m; i++) { if (p[i] >> 6 != 2) { m = -1; break; } c = c << 6 | (p[i] & 63); }
        if (m < 0) { if (strict) return -1; c = *p; m = 0; }        /* a byte on its own: as Latin-1 */
        o[k++] = (wchar_t)c;
        p += m + 1;
    }
    o[k] = 0;
    return (int)k;
}

void cbw_from_utf8(const char *s, wchar_t *out, size_t n) { from_utf8(s, out, n, 0); }

int MultiByteToWideChar(UINT cp, DWORD flags, const char *s, int n, wchar_t *out, int nout)
{
    (void)n;
    int k = from_utf8(s, out, (size_t)nout, cp == CP_UTF8 && (flags & MB_ERR_INVALID_CHARS));
    return k < 0 ? 0 : k + 1;
}

int cbw_vsnwprintf(wchar_t *out, size_t n, const wchar_t *fmt, va_list va)
{
    wchar_t f[1200];                                    /* Windows' "%hs" is "%s" here */
    size_t k = 0;
    for (const wchar_t *p = fmt; *p && k < 1199; p++) if (!(p > fmt && *p == L'h' && p[-1] == L'%' && p[1] == L's')) f[k++] = *p;
    f[k] = 0;
    out[n - 1] = 0;
    int r = vswprintf(out, n, f, va);
    out[n - 1] = 0;
    return r;
}

int cbw_snwprintf(wchar_t *out, size_t n, const wchar_t *fmt, ...)
{
    va_list va;
    va_start(va, fmt);
    int r = cbw_vsnwprintf(out, n, fmt, va);
    va_end(va);
    return r;
}

/* --- files --------------------------------------------------------------------------------------------------- */

int cbw_path(const wchar_t *path, char *out, size_t n)
{
    to_utf8(path, out, n);
    for (char *c = out; *c; c++) if (*c == '\\') *c = '/';
    struct stat st;
    if (!out[0] || !lstat(out, &st)) return 0;
    for (char *c = out + (out[0] == '/'); ; c++) {      /* a part that isn't there: the same name in another case? */
        if (*c && *c != '/') continue;
        char was = *c;
        *c = 0;
        if (lstat(out, &st)) {
            char *b = strrchr(out, '/');
            DIR *d;
            if (b) { *b = 0; d = opendir(b == out ? "/" : out); *b++ = '/'; } else { d = opendir("."); b = out; }
            struct dirent *e;
            int found = 0;
            while (d && !found && (e = readdir(d)) != NULL) if (!strcasecmp(e->d_name, b) && strlen(e->d_name) == strlen(b)) { strcpy(b, e->d_name); found = 1; }
            if (d) closedir(d);
            if (!found) { *c = was; return -1; }
        }
        *c = was;
        if (!was) return 0;
    }
}

FILE *cbw_wfopen(const wchar_t *path, const wchar_t *mode)
{
    char p[PATH_MAX], m[8];
    cbw_path(path, p, sizeof p);
    to_utf8(mode, m, sizeof m);
    FILE *f = fopen(p, m);
    struct stat st;
    if (f && !fstat(fileno(f), &st) && S_ISDIR(st.st_mode)) { fclose(f); f = NULL; }
    result(!f);
    return f;
}

enum kind { K_FILE, K_FIND, K_EVENT, K_PROCESS, K_FONT, K_BITMAP, K_REGION, K_DROP, K_STOCK, K_RESOURCE };
struct cbw_handle {
    enum kind kind;
    int fd;
    char *gone;                                         /* a file to delete when it's closed */
    DIR *dir;
    char at[PATH_MAX];
    SDL_Mutex *lock;
    SDL_Condition *cond;
    int on, manual;
    pid_t pid;
    DWORD code;
    int ended;
    struct font *font;
    unsigned *bits;
    int w, h;
    RECT r;
    wchar_t *text;
};

static HANDLE handle(enum kind k)
{
    HANDLE h = calloc(1, sizeof *h);
    if (h) { h->kind = k; h->fd = -1; }
    return h;
}

HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, void *sec, DWORD how, DWORD flags, HANDLE tmpl)
{
    char p[PATH_MAX];
    (void)share; (void)sec; (void)tmpl;
    cbw_path(path, p, sizeof p);
    int o = access & GENERIC_WRITE ? O_WRONLY : O_RDONLY;
    if (how == CREATE_NEW) o |= O_CREAT | O_EXCL;
    if (how == CREATE_ALWAYS) o |= O_CREAT | O_TRUNC;
    int fd = open(p, o | O_CLOEXEC, 0644);
    if (!result(fd < 0)) return INVALID_HANDLE_VALUE;
    HANDLE h = handle(K_FILE);
    if (!h) { close(fd); return INVALID_HANDLE_VALUE; }
    h->fd = fd;
    if (flags & FILE_FLAG_DELETE_ON_CLOSE) h->gone = strdup(p);
    return h;
}

BOOL ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, void *ov)
{
    (void)ov;
    DWORD k = 0;
    while (k < n) {
        ssize_t r = read(h->fd, (char *)buf + k, n - k);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return result(1);
        if (!r) break;
        k += (DWORD)r;
    }
    *got = k;
    return TRUE;
}

BOOL WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *put, void *ov)
{
    (void)ov;
    DWORD k = 0;
    while (k < n) {
        ssize_t r = write(h->fd, (const char *)buf + k, n - k);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { *put = k; return result(1); }
        k += (DWORD)r;
    }
    *put = k;
    return TRUE;
}

BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *now, DWORD how)
{
    (void)how; (void)now;
    return result(lseek(h->fd, (off_t)to.QuadPart, SEEK_SET) < 0);
}

BOOL CloseHandle(HANDLE h)
{
    int bad = 0;
    if (!h || h == INVALID_HANDLE_VALUE) return FALSE;
    if (h->fd >= 0) bad = close(h->fd);
    if (h->gone) { unlink(h->gone); free(h->gone); }
    if (h->lock) SDL_DestroyMutex(h->lock);
    if (h->cond) SDL_DestroyCondition(h->cond);
    free(h);
    return result(bad);
}

static DWORD attributes(const char *p, struct stat *st)
{
    struct stat l;
    if (lstat(p, &l)) { result(1); return INVALID_FILE_ATTRIBUTES; }
    if (stat(p, st)) *st = l;
    return (S_ISDIR(st->st_mode) ? FILE_ATTRIBUTE_DIRECTORY : 0x80) | (S_ISLNK(l.st_mode) ? FILE_ATTRIBUTE_REPARSE_POINT : 0);
}

HANDLE FindFirstFileW(LPCWSTR path, WIN32_FIND_DATAW *d)        /* PATH is always FOLDER\* */
{
    HANDLE h = handle(K_FIND);
    if (!h) return INVALID_HANDLE_VALUE;
    cbw_path(path, h->at, sizeof h->at);
    size_t n = strlen(h->at);
    if (n && h->at[n - 1] == '*') h->at[n - 1] = 0;
    wchar_t w[PATH_MAX];                                /* again, without the star, so that its case is put right */
    from_utf8(h->at, w, PATH_MAX, 0);
    cbw_path(w, h->at, sizeof h->at);
    h->dir = opendir(h->at[0] ? h->at : ".");
    if (!result(!h->dir) || !FindNextFileW(h, d)) { if (h->dir) closedir(h->dir); free(h); return INVALID_HANDLE_VALUE; }
    return h;
}

BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW *d)
{
    struct dirent *e;
    while ((e = readdir(h->dir)) != NULL) {
        char p[PATH_MAX];
        struct stat st;
        if (snprintf(p, sizeof p, "%s%s%s", h->at, h->at[0] && h->at[strlen(h->at) - 1] != '/' ? "/" : "", e->d_name) >= (int)sizeof p) continue;
        d->dwFileAttributes = attributes(p, &st);
        if (d->dwFileAttributes == INVALID_FILE_ATTRIBUTES) continue;
        d->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
        d->nFileSizeLow = (DWORD)st.st_size;
        from_utf8(e->d_name, d->cFileName, 260, 0);
        return TRUE;
    }
    return FALSE;
}

BOOL FindClose(HANDLE h) { closedir(h->dir); free(h); return TRUE; }

DWORD GetFileAttributesW(LPCWSTR path)
{
    char p[PATH_MAX];
    struct stat st;
    cbw_path(path, p, sizeof p);
    return attributes(p, &st);
}

BOOL GetFileAttributesExW(LPCWSTR path, int level, void *out)
{
    char p[PATH_MAX];
    struct stat st;
    WIN32_FILE_ATTRIBUTE_DATA *a = out;
    (void)level;
    cbw_path(path, p, sizeof p);
    a->dwFileAttributes = attributes(p, &st);
    if (a->dwFileAttributes == INVALID_FILE_ATTRIBUTES) return FALSE;
    a->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
    a->nFileSizeLow = (DWORD)st.st_size;
    return TRUE;
}

#define ON_PATH(path, call) char p[PATH_MAX]; cbw_path(path, p, sizeof p); return result(call)
BOOL CreateDirectoryW(LPCWSTR path, void *sec) { (void)sec; ON_PATH(path, mkdir(p, 0755)); }
BOOL RemoveDirectoryW(LPCWSTR path) { ON_PATH(path, rmdir(p)); }
BOOL DeleteFileW(LPCWSTR path) { ON_PATH(path, unlink(p)); }

BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags)
{
    char a[PATH_MAX], b[PATH_MAX];
    (void)flags;
    cbw_path(from, a, sizeof a);
    cbw_path(to, b, sizeof b);
    return result(rename(a, b));
}

DWORD GetFullPathNameW(LPCWSTR path, DWORD n, wchar_t *out, wchar_t **base)
{
    char p[PATH_MAX], cwd[PATH_MAX], all[2 * PATH_MAX], real[PATH_MAX];
    (void)base;
    cbw_path(path, p, sizeof p);
    if (p[0] != '/' && getcwd(cwd, sizeof cwd)) snprintf(all, sizeof all, "%s/%s", cwd, p);
    else snprintf(all, sizeof all, "%s", p);
    if (realpath(all, real)) snprintf(all, sizeof all, "%s", real);
    for (char *c = all; *c; c++) if (*c == '/') *c = '\\';
    return (DWORD)from_utf8(all, out, n, 0);
}

BOOL GetDiskFreeSpaceExW(LPCWSTR path, ULARGE_INTEGER *room, ULARGE_INTEGER *total, ULARGE_INTEGER *all)
{
    char p[PATH_MAX];
    struct statvfs v;
    (void)total; (void)all;
    cbw_path(path, p, sizeof p);
    if (statvfs(p, &v)) return result(1);
    room->QuadPart = (ULONGLONG)v.f_bavail * v.f_frsize;
    return TRUE;
}

/* --- resources of a Windows program, read from its file ------------------------------------------------------ */

struct cbw_module { uint8_t *d; size_t n; uint32_t rsrc, va, pe; int nsec; struct cbw_handle found; uint32_t at, len; };

static uint32_t r32(const struct cbw_module *m, size_t o) { return o + 4 <= m->n ? m->d[o] | m->d[o + 1] << 8 | m->d[o + 2] << 16 | (uint32_t)m->d[o + 3] << 24 : 0; }
static uint32_t r16(const struct cbw_module *m, size_t o) { return o + 2 <= m->n ? m->d[o] | (uint32_t)m->d[o + 1] << 8 : 0; }

static uint32_t file_offset(const struct cbw_module *m, uint32_t rva)
{
    size_t s = m->pe + 24 + r16(m, m->pe + 20);
    for (int i = 0; i < m->nsec; i++, s += 40) {
        uint32_t va = r32(m, s + 12), raw = r32(m, s + 16);
        if (rva >= va && rva - va < raw) return rva - va + r32(m, s + 20);
    }
    return 0;
}

HMODULE LoadLibraryExW(LPCWSTR p, HANDLE h, DWORD flags)
{
    (void)h; (void)flags;
    FILE *f = cbw_wfopen(p, L"rb");
    struct cbw_module *m = f ? calloc(1, sizeof *m) : NULL;
    if (m) {
        fseek(f, 0, SEEK_END);
        m->n = (size_t)ftell(f);
        fseek(f, 0, SEEK_SET);
        m->d = malloc(m->n + 1);
        if (!m->d || fread(m->d, 1, m->n, f) != m->n) { free(m->d); free(m); m = NULL; }
    }
    if (f) fclose(f);
    if (!m) return NULL;
    m->pe = r32(m, 60);
    m->nsec = (int)r16(m, m->pe + 6);
    m->rsrc = r32(m, m->pe) == 0x4550 ? file_offset(m, r32(m, m->pe + 24 + 112)) : 0;
    return m;
}

BOOL FreeLibrary(HMODULE m) { if (m) { free(m->d); free(m); } return TRUE; }

/* the entry NAME (a number or text) of the directory at O, or its first with NULL; 0 = none, else what it points at */
static uint32_t entry(const struct cbw_module *m, uint32_t o, const wchar_t *name)
{
    uint32_t named = r16(m, o + 12), n = named + r16(m, o + 14);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t e = o + 16 + 8 * i, id = r32(m, e);
        int same = !name;
        if (name && (uintptr_t)name < 0x10000) same = i >= named && id == (uintptr_t)name;
        else if (name && i < named) {
            uint32_t s = m->rsrc + (id & 0x7FFFFFFF), k = r16(m, s), j = 0;
            while (j < k && name[j] && towupper((wint_t)name[j]) == towupper(r16(m, s + 2 + 2 * j))) j++;
            same = j == k && !name[j];
        }
        if (same) return r32(m, e + 4);
    }
    return 0;
}

HRSRC FindResourceW(HMODULE m, LPCWSTR name, LPCWSTR type)
{
    uint32_t a = m && m->rsrc ? entry(m, m->rsrc, type) : 0;
    if (a & 0x80000000) a = entry(m, m->rsrc + (a & 0x7FFFFFFF), name); else return NULL;
    if (a & 0x80000000) a = entry(m, m->rsrc + (a & 0x7FFFFFFF), NULL); else return NULL;
    if (!a || a & 0x80000000) return NULL;
    m->at = file_offset(m, r32(m, m->rsrc + a));
    m->len = r32(m, m->rsrc + a + 4);
    if (!m->at || m->len > m->n - m->at) return NULL;
    m->found.text = (wchar_t *)(m->d + m->at);
    return &m->found;                                   /* good until the next one is looked for */
}

HGLOBAL LoadResource(HMODULE m, HRSRC r) { (void)m; return r; }
void *LockResource(HGLOBAL g) { return g->text; }
DWORD SizeofResource(HMODULE m, HRSRC r) { return r ? m->len : 0; }

/* --- threads, time, and programs ----------------------------------------------------------------------------- */

struct start { unsigned (*fn)(void *); void *arg; };
static int SDLCALL thread_start(void *p) { struct start s = *(struct start *)p; free(p); return (int)s.fn(s.arg); }

uintptr_t cbw_thread(unsigned (*fn)(void *), void *arg)
{
    struct start *s = malloc(sizeof *s);
    if (!s) return 0;
    s->fn = fn; s->arg = arg;
    SDL_Thread *t = SDL_CreateThread(thread_start, "work", s);
    if (!t) { free(s); return 0; }
    SDL_DetachThread(t);
    return (uintptr_t)handle(K_EVENT);                  /* the callers only close it */
}

HANDLE CreateEventW(void *sec, BOOL manual, BOOL on, LPCWSTR name)
{
    (void)sec; (void)name;
    HANDLE h = handle(K_EVENT);
    h->lock = SDL_CreateMutex(); h->cond = SDL_CreateCondition(); h->manual = manual; h->on = on;
    return h;
}

BOOL SetEvent(HANDLE h)
{
    SDL_LockMutex(h->lock);
    h->on = 1;
    SDL_BroadcastCondition(h->cond);
    SDL_UnlockMutex(h->lock);
    return TRUE;
}

DWORD WaitForSingleObject(HANDLE h, DWORD ms)           /* both callers wait as long as it takes */
{
    (void)ms;
    if (h->kind == K_PROCESS) {
        int st = 0;
        while (!h->ended && waitpid(h->pid, &st, 0) < 0 && errno == EINTR) { }
        if (!h->ended) h->code = WIFEXITED(st) ? (DWORD)WEXITSTATUS(st) : WIFSIGNALED(st) ? 128u + (DWORD)WTERMSIG(st) : 1;
        h->ended = 1;
        return 0;
    }
    SDL_LockMutex(h->lock);
    while (!h->on) SDL_WaitCondition(h->cond, h->lock);
    if (!h->manual) h->on = 0;
    SDL_UnlockMutex(h->lock);
    return 0;
}

BOOL GetExitCodeProcess(HANDLE h, DWORD *code) { *code = h->code; return TRUE; }
ULONGLONG GetTickCount64(void) { return SDL_GetTicks(); }

HANDLE cbw_run(const wchar_t *const *argv)
{
    char *a[32] = {0};
    int n = 0;
    for (; argv[n] && n < 31; n++) { char b[PATH_MAX]; to_utf8(argv[n], b, sizeof b); a[n] = strdup(b); }
    pid_t pid;
    int bad = posix_spawn(&pid, a[0], NULL, NULL, a, environ);
    for (int i = 0; i < n; i++) free(a[i]);
    errno = bad;
    if (!result(bad)) return NULL;
    HANDLE h = handle(K_PROCESS);
    if (h) h->pid = pid;
    return h;
}

/* --- drawing ------------------------------------------------------------------------------------------------- */

struct glyph { int c, w, h, x, y, adv; unsigned char *px; };
struct font { stbtt_fontinfo f; float scale; int asc, line; struct glyph *g; int n, cap; };
struct cbw_dc { HANDLE bmp, font; COLORREF text, brush; RECT clip; int clipped; };

static const unsigned char REGULAR[] = {
#embed "LiberationSans-Regular.ttf"
}, BOLD[] = {
#embed "LiberationSans-Bold.ttf"
}, ITALIC[] = {
#embed "LiberationSans-Italic.ttf"
};
static struct cbw_handle brush = {.kind = K_STOCK};

HDC CreateCompatibleDC(HDC dc) { (void)dc; return calloc(1, sizeof(struct cbw_dc)); }

HBITMAP CreateDIBSection(HDC dc, const BITMAPINFO *b, UINT use, void **bits, HANDLE s, DWORD off)
{
    (void)dc; (void)use; (void)s; (void)off;
    HANDLE h = handle(K_BITMAP);
    h->w = b->bmiHeader.biWidth; h->h = abs(b->bmiHeader.biHeight);
    *bits = h->bits = calloc((size_t)h->w * (size_t)h->h, 4);
    if (!h->bits) { free(h); return NULL; }
    return h;
}

HFONT CreateFontW(int hh, int w, int e, int o, int weight, DWORD italic, DWORD u, DWORD st, DWORD cs, DWORD op, DWORD cp, DWORD q, DWORD pf, LPCWSTR face)
{
    (void)w; (void)e; (void)o; (void)u; (void)st; (void)cs; (void)op; (void)cp; (void)q; (void)pf; (void)face;
    HANDLE h = handle(K_FONT);
    struct font *f = h->font = calloc(1, sizeof *f);
    int asc, desc, gap;
    const unsigned char *d = italic ? ITALIC : weight > 500 ? BOLD : REGULAR;
    stbtt_InitFont(&f->f, d, stbtt_GetFontOffsetForIndex(d, 0));
    f->scale = stbtt_ScaleForMappingEmToPixels(&f->f, (float)abs(hh));
    stbtt_GetFontVMetrics(&f->f, &asc, &desc, &gap);
    f->asc = (int)ceilf((float)asc * f->scale);
    f->line = f->asc + (int)ceilf((float)-desc * f->scale);
    return h;
}

static const struct glyph *glyph(struct font *f, int c)
{
    for (int i = 0; i < f->n; i++) if (f->g[i].c == c) return &f->g[i];
    if (f->n == f->cap) f->g = realloc(f->g, (size_t)(f->cap = f->cap ? f->cap * 2 : 64) * sizeof *f->g);
    struct glyph *g = &f->g[f->n++];
    int adv, lsb;
    g->c = c;
    stbtt_GetCodepointHMetrics(&f->f, c, &adv, &lsb);
    g->adv = (int)floorf((float)adv * f->scale + .5f);
    g->px = stbtt_GetCodepointBitmap(&f->f, 0, f->scale, c, &g->w, &g->h, &g->x, &g->y);
    return g;
}

HGDIOBJ SelectObject(HDC dc, HGDIOBJ o)
{
    if (!o) return NULL;
    if (o->kind == K_BITMAP) dc->bmp = o;
    if (o->kind == K_FONT) dc->font = o;
    return o;
}

BOOL DeleteObject(HGDIOBJ o)
{
    if (!o || o->kind == K_STOCK) return TRUE;
    if (o->font) { for (int i = 0; i < o->font->n; i++) stbtt_FreeBitmap(o->font->g[i].px, NULL); free(o->font->g); free(o->font); }
    free(o->bits);
    free(o);
    return TRUE;
}

HGDIOBJ GetStockObject(int i) { (void)i; return &brush; }
COLORREF SetDCBrushColor(HDC dc, COLORREF c) { dc->brush = c; return 0; }
COLORREF SetTextColor(HDC dc, COLORREF c) { dc->text = c; return 0; }
int SetBkMode(HDC dc, int m) { (void)dc; (void)m; return 0; }
BOOL GdiFlush(void) { return TRUE; }
BOOL InflateRect(RECT *r, int x, int y) { r->left -= x; r->top -= y; r->right += x; r->bottom += y; return TRUE; }
BOOL OffsetRect(RECT *r, int x, int y) { r->left += x; r->top += y; r->right += x; r->bottom += y; return TRUE; }
BOOL PtInRect(const RECT *r, POINT p) { return p.x >= r->left && p.x < r->right && p.y >= r->top && p.y < r->bottom; }

HRGN CreateRectRgnIndirect(const RECT *r) { HANDLE h = handle(K_REGION); h->r = *r; return h; }
int SelectClipRgn(HDC dc, HRGN r) { dc->clipped = r != NULL; if (r) dc->clip = r->r; return 1; }

static RECT bounds(HDC dc)
{
    RECT b = {0, 0, dc->bmp->w, dc->bmp->h};
    if (dc->clipped) b = (RECT){max(b.left, dc->clip.left), max(b.top, dc->clip.top), min(b.right, dc->clip.right), min(b.bottom, dc->clip.bottom)};
    return b;
}

static unsigned swap_rb(COLORREF c) { return (c & 255) << 16 | (c & 0xFF00) | (c >> 16 & 255); }

int FillRect(HDC dc, const RECT *r, HBRUSH b)
{
    (void)b;
    RECT c = bounds(dc);
    unsigned v = swap_rb(dc->brush);
    for (int y = max(r->top, c.top); y < min(r->bottom, c.bottom); y++)
        for (int x = max(r->left, c.left); x < min(r->right, c.right); x++) dc->bmp->bits[(size_t)y * (size_t)dc->bmp->w + (size_t)x] = v;
    return 1;
}

/* N characters at X, Y, or just their width; '&' underlines the next one unless PLAIN */
static int line_out(HDC dc, const wchar_t *s, int n, int x, int y, int plain, int draw)
{
    struct font *f = dc->font->font;
    RECT c = bounds(dc);
    unsigned ink = swap_rb(dc->text);
    int x0 = x, under = 0;
    for (int i = 0; i < n; i++) {
        if (!plain && s[i] == L'&' && i + 1 < n && !under) { under = 1; continue; }
        const struct glyph *g = glyph(f, (int)s[i]);
        for (int v = 0; draw && v < g->h; v++)
            for (int u = 0; u < g->w; u++) {
                int px = x + g->x + u, py = y + f->asc + g->y + v, a = g->px[v * g->w + u];
                if (!a || px < c.left || px >= c.right || py < c.top || py >= c.bottom) continue;
                unsigned *d = &dc->bmp->bits[(size_t)py * (size_t)dc->bmp->w + (size_t)px], q = *d, o = 0;
                for (int b = 0; b < 24; b += 8) o |= (((ink >> b & 255) * (unsigned)a + (q >> b & 255) * (unsigned)(255 - a) + 127) / 255) << b;
                *d = o;
            }
        if (under && draw) {
            COLORREF was = dc->brush;
            int t = max(1, f->line / 14), at = y + f->asc + max(1, f->line / 14);
            dc->brush = dc->text;
            FillRect(dc, &(RECT){x, at, x + g->adv, at + t}, NULL);
            dc->brush = was;
        }
        under = 0;
        x += g->adv;
    }
    return x - x0;
}

int DrawTextW(HDC dc, LPCWSTR s, int n, RECT *r, UINT how)
{
    struct font *f = dc->font->font;
    int plain = how & DT_NOPREFIX, calc = how & DT_CALCRECT, width = r->right - r->left, y = r->top, most = 0;
    wchar_t cut[1100];
    if (n < 0) n = (int)wcslen(s);
    if (how & DT_PATH_ELLIPSIS && line_out(dc, s, n, 0, 0, plain, 0) > width && n < 1090) {     /* C:\...\name */
        const wchar_t *b = s + n;
        while (b > s && b[-1] != L'\\' && b[-1] != L'/') b--;
        if (b > s) b--;
        for (int keep = (int)(b - s); keep >= 0; keep--) {
            swprintf(cut, 1100, L"%.*ls...%ls", keep, s, b);
            if (line_out(dc, cut, (int)wcslen(cut), 0, 0, plain, 0) <= width) break;
        }
        s = cut; n = (int)wcslen(cut);
    }
    if (how & DT_SINGLELINE) {
        int w = line_out(dc, s, n, 0, 0, plain, 0);
        if (calc) { r->right = r->left + w; r->bottom = r->top + f->line; return f->line; }
        int x = how & DT_CENTER ? r->left + (width - w) / 2 : how & DT_RIGHT ? r->right - w : r->left;
        if (how & DT_VCENTER) y = r->top + (r->bottom - r->top - f->line) / 2;
        int own = dc->clipped;                          /* text is cut to its box */
        RECT was = dc->clip, b = bounds(dc);
        dc->clip = (RECT){max(b.left, r->left), max(b.top, r->top), min(b.right, r->right), min(b.bottom, r->bottom)};
        dc->clipped = 1;
        line_out(dc, s, n, x, y, plain, 1);
        dc->clip = was;
        dc->clipped = own;
        return f->line;
    }
    for (int i = 0; i <= n;) {
        int end = i, best = -1;                         /* the longest run of words that fits */
        while (end < n && s[end] != L'\n') {
            if (s[end] == L' ') { if (line_out(dc, s + i, end - i, 0, 0, plain, 0) <= width) best = end; else break; }
            end++;
        }
        if (line_out(dc, s + i, end - i, 0, 0, plain, 0) > width && best > i) end = best;
        most = max(most, line_out(dc, s + i, end - i, r->left, y, plain, !calc));
        y += f->line;
        if (end >= n) break;
        i = end + 1;
    }
    if (calc) { r->bottom = y; r->right = r->left + most; }
    return y - r->top;
}

/* --- the window ---------------------------------------------------------------------------------------------- */

struct cbw_window { SDL_Window *w; SDL_Renderer *r; SDL_Texture *t; int tw, th; WNDPROC proc; int dirty, captured, hidden, gone; };
static struct cbw_window win;
static SDL_Mutex *qlock;
static MSG *queue;
static int nqueue, cqueue;
static Uint32 wake;
static int quitting, quit_code;
static UINT timer_ms;
static Uint64 timer_next;

static SDL_HitTestResult SDLCALL hit_test(SDL_Window *w, const SDL_Point *p, void *u)
{
    int sw, sh;
    (void)u;
    SDL_GetWindowSize(w, &sw, &sh);
    int x = p->x * win.tw / max(1, sw), y = p->y * win.th / max(1, sh);
    return win.proc(&win, WM_NCHITTEST, 0, MAKELPARAM(x, y)) == HTCAPTION ? SDL_HITTEST_DRAGGABLE : SDL_HITTEST_NORMAL;
}

HWND cbw_window(WNDPROC proc, const wchar_t *title, int hidden, const void *ico, size_t nico)
{
    char t[200];
    to_utf8(title, t, sizeof t);
    if (hidden) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    SDL_SetAppMetadata(t, "1.0.1", "io.github.cyberpunkgothic.chaosbumps");
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return NULL; }
    win.proc = proc;
    win.hidden = hidden;
    win.w = SDL_CreateWindow(t, 640, 536, SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!win.w) { fprintf(stderr, "window: %s\n", SDL_GetError()); return NULL; }
    if (!hidden) win.r = SDL_CreateRenderer(win.w, NULL);
    SDL_SetWindowHitTest(win.w, hit_test, NULL);
    SDL_Surface *s = ico_surface(ico, nico, 0);
    if (s) { SDL_SetWindowIcon(win.w, s); SDL_DestroySurface(s); }
    qlock = SDL_CreateMutex();
    wake = SDL_RegisterEvents(1);
    return &win;
}

void cbw_work_area(HWND w, int *ww, int *wh)
{
    SDL_Rect r = {0, 0, 1280, 800};
    SDL_DisplayID d = SDL_GetDisplayForWindow(w->w);
    if (!d) d = SDL_GetPrimaryDisplay();
    SDL_GetDisplayUsableBounds(d, &r);
    const SDL_DisplayMode *m = SDL_GetDesktopDisplayMode(d);
    float k = m && m->pixel_density > 0 ? m->pixel_density : 1;
    *ww = (int)((float)r.w * k);
    *wh = (int)((float)r.h * k);
}

void cbw_place(HWND w, int cw, int ch)
{
    SDL_DisplayID d = SDL_GetDisplayForWindow(w->w);
    const SDL_DisplayMode *m = SDL_GetDesktopDisplayMode(d ? d : SDL_GetPrimaryDisplay());
    float k = m && m->pixel_density > 0 ? m->pixel_density : 1;
    w->tw = cw; w->th = ch;
    SDL_SetWindowSize(w->w, (int)((float)cw / k + .5f), (int)((float)ch / k + .5f));
    SDL_SetWindowPosition(w->w, SDL_WINDOWPOS_CENTERED_DISPLAY(d), SDL_WINDOWPOS_CENTERED_DISPLAY(d));
}

BOOL ShowWindow(HWND w, int how)
{
    if (w->hidden) return TRUE;
    if (how == SW_HIDE) SDL_HideWindow(w->w);
    else if (how == SW_MINIMIZE) SDL_MinimizeWindow(w->w);
    else if (how == SW_RESTORE) SDL_RestoreWindow(w->w);
    else SDL_ShowWindow(w->w);
    w->dirty = 1;
    return TRUE;
}

BOOL SetForegroundWindow(HWND w) { return SDL_RaiseWindow(w->w); }
BOOL IsIconic(HWND w) { return (SDL_GetWindowFlags(w->w) & SDL_WINDOW_MINIMIZED) != 0; }
BOOL DestroyWindow(HWND w) { w->gone = 1; w->proc(w, WM_DESTROY, 0, 0); return TRUE; }
HDC BeginPaint(HWND w, PAINTSTRUCT *p) { w->dirty = 0; p->hdc = NULL; return NULL; }
BOOL EndPaint(HWND w, const PAINTSTRUCT *p) { (void)w; (void)p; return TRUE; }

static void poke(void) { SDL_Event e = {0}; e.type = wake; SDL_PushEvent(&e); }
BOOL InvalidateRect(HWND w, const RECT *r, BOOL erase) { (void)r; (void)erase; if (!w->dirty) { w->dirty = 1; poke(); } return TRUE; }

BOOL BitBlt(HDC to, int x, int y, int w, int h, HDC from, int sx, int sy, DWORD op)     /* the whole picture, to the window */
{
    (void)to; (void)x; (void)y; (void)sx; (void)sy; (void)op;
    if (!win.r) return TRUE;
    if (!win.t || (float)w != (float)win.t->w || (float)h != (float)win.t->h) {
        SDL_DestroyTexture(win.t);
        win.t = SDL_CreateTexture(win.r, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        int ow, oh;
        SDL_GetRenderOutputSize(win.r, &ow, &oh);
        SDL_SetTextureScaleMode(win.t, ow == w && oh == h ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
    }
    SDL_UpdateTexture(win.t, NULL, from->bmp->bits, w * 4);
    SDL_RenderTexture(win.r, win.t, NULL, NULL);
    SDL_RenderPresent(win.r);
    return TRUE;
}

HWND SetCapture(HWND w) { w->captured = 1; if (!w->hidden) SDL_CaptureMouse(true); return NULL; }
BOOL ReleaseCapture(void)
{
    if (!win.captured) return TRUE;
    win.captured = 0;
    if (!win.hidden) SDL_CaptureMouse(false);
    win.proc(&win, WM_CAPTURECHANGED, 0, 0);            /* as Windows does: the launcher must cope with it here too */
    return TRUE;
}
BOOL ScreenToClient(HWND w, POINT *p) { (void)w; (void)p; return TRUE; }        /* ours come in the window's own already */
int16_t GetKeyState(int vk) { return vk == VK_SHIFT && SDL_GetModState() & SDL_KMOD_SHIFT ? -128 : 0; }
UINT_PTR SetTimer(HWND w, UINT_PTR id, UINT ms, void *fn) { (void)w; (void)fn; timer_ms = ms; timer_next = SDL_GetTicks() + ms; return id; }
LRESULT SendMessageW(HWND w, UINT m, WPARAM wp, LPARAM lp) { return w->proc(w, m, wp, lp); }

static void push(UINT m, WPARAM wp, LPARAM lp)
{
    SDL_LockMutex(qlock);
    if (nqueue == cqueue) queue = realloc(queue, (size_t)(cqueue = cqueue ? cqueue * 2 : 64) * sizeof *queue);
    queue[nqueue++] = (MSG){&win, m, wp, lp};
    SDL_UnlockMutex(qlock);
}

BOOL PostMessageW(HWND w, UINT m, WPARAM wp, LPARAM lp) { (void)w; push(m, wp, lp); poke(); return TRUE; }
void PostQuitMessage(int code) { quitting = 1; quit_code = code; }

static int vk_of(SDL_Keycode k)
{
    if (k >= SDLK_A && k <= SDLK_Z) return (int)(k - SDLK_A) + 'A';
    if (k >= SDLK_0 && k <= SDLK_9) return (int)(k - SDLK_0) + '0';
    if (k >= SDLK_F1 && k <= SDLK_F12) return (int)(k - SDLK_F1) + VK_F1;
    switch (k) {
    case SDLK_TAB: return VK_TAB;
    case SDLK_RETURN: case SDLK_KP_ENTER: return VK_RETURN;
    case SDLK_ESCAPE: return VK_ESCAPE;
    case SDLK_SPACE: return VK_SPACE;
    case SDLK_PAGEUP: return VK_PRIOR;
    case SDLK_PAGEDOWN: return VK_NEXT;
    case SDLK_LEFT: return VK_LEFT;
    case SDLK_UP: return VK_UP;
    case SDLK_RIGHT: return VK_RIGHT;
    case SDLK_DOWN: return VK_DOWN;
    case SDLK_DELETE: case SDLK_BACKSPACE: return VK_DELETE;    /* a Mac's "delete" is backspace */
    case SDLK_LALT: case SDLK_RALT: return VK_MENU;
    default: return 0;
    }
}

static LPARAM at(float x, float y)                      /* the window's points to the picture's pixels */
{
    int sw, sh;
    SDL_GetWindowSize(win.w, &sw, &sh);
    return MAKELPARAM((int)floorf(x * (float)win.tw / (float)max(1, sw)), (int)floorf(y * (float)win.th / (float)max(1, sh)));
}

static void take(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: push(WM_CLOSE, 0, 0); break;
    case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_SHOWN: case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_RENDER_TARGETS_RESET: win.dirty = 1; break;
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED: case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED: push(WM_DISPLAYCHANGE, 0, 0); break;
    case SDL_EVENT_MOUSE_MOTION: push(WM_MOUSEMOVE, 0, at(e->motion.x, e->motion.y)); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (e->button.button == SDL_BUTTON_LEFT) push(e->button.clicks == 2 ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN, MK_LBUTTON, at(e->button.x, e->button.y));
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP: if (e->button.button == SDL_BUTTON_LEFT) push(WM_LBUTTONUP, 0, at(e->button.x, e->button.y)); break;
    case SDL_EVENT_MOUSE_WHEEL: push(WM_MOUSEWHEEL, (WPARAM)(uint32_t)((int)(e->wheel.y * WHEEL_DELTA) << 16), 0); break;
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
        int vk = vk_of(e->key.key), up = e->type == SDL_EVENT_KEY_UP, alt = (e->key.mod & SDL_KMOD_ALT) != 0;
        if (e->key.mod & SDL_KMOD_GUI) break;           /* the system's own, such as a Mac's Command + Q */
        if (!vk) break;
        if (alt || vk == VK_F10 || vk == VK_MENU) push(up ? WM_SYSKEYUP : WM_SYSKEYDOWN, (WPARAM)vk, alt ? 1 << 29 : 0);
        else push(up ? WM_KEYUP : WM_KEYDOWN, (WPARAM)vk, 0);
        break;
    }
    case SDL_EVENT_DROP_FILE: {
        HANDLE h = handle(K_DROP);
        size_t n = strlen(e->drop.data) + 1;
        h->text = malloc(n * sizeof(wchar_t));
        from_utf8(e->drop.data, h->text, n, 0);
        for (wchar_t *c = h->text; *c; c++) if (*c == L'/') *c = L'\\';
        push(WM_DROPFILES, (WPARAM)h, 0);
        break;
    }
    default: break;
    }
}

void cbw_test_click(int x, int y)
{
    int sw, sh;
    SDL_Event e = {0};
    SDL_GetWindowSize(win.w, &sw, &sh);
    float px = ((float)x + .5f) * (float)sw / (float)max(1, win.tw), py = ((float)y + .5f) * (float)sh / (float)max(1, win.th);
    e.type = SDL_EVENT_MOUSE_MOTION; e.motion.x = px; e.motion.y = py;
    SDL_PushEvent(&e);
    for (int up = 0; up < 2; up++) {
        e = (SDL_Event){0};
        e.type = up ? SDL_EVENT_MOUSE_BUTTON_UP : SDL_EVENT_MOUSE_BUTTON_DOWN;
        e.button.button = SDL_BUTTON_LEFT; e.button.clicks = 1; e.button.x = px; e.button.y = py;
        SDL_PushEvent(&e);
    }
}

void cbw_test_key(int vk, int alt)
{
    for (SDL_Keycode k = 1; ; k = k == 127 ? SDLK_F1 : k == SDLK_F12 ? SDLK_RIGHT : k + 1) {
        if (vk_of(k) != vk) { if (k == SDLK_UP) return; continue; }
        for (int up = 0; up < 2; up++) {
            SDL_Event e = {0};
            e.type = up ? SDL_EVENT_KEY_UP : SDL_EVENT_KEY_DOWN;
            e.key.key = k; e.key.mod = alt ? SDL_KMOD_LALT : 0;
            SDL_PushEvent(&e);
        }
        return;
    }
}

BOOL GetMessageW(MSG *m, HWND w, UINT lo, UINT hi)
{
    SDL_Event e;
    (void)w; (void)lo; (void)hi;
    for (;;) {
        if (quitting) { SDL_Quit(); return 0; }
        while (SDL_PollEvent(&e)) take(&e);
        SDL_LockMutex(qlock);
        int any = nqueue > 0;
        if (any) { *m = queue[0]; memmove(queue, queue + 1, (size_t)--nqueue * sizeof *queue); }
        SDL_UnlockMutex(qlock);
        if (any) return 1;
        if (win.dirty) { *m = (MSG){&win, WM_PAINT, 0, 0}; return 1; }
        Uint64 now = SDL_GetTicks();
        if (timer_ms && now >= timer_next) { timer_next = now + timer_ms; *m = (MSG){&win, WM_TIMER, 1, 0}; return 1; }
        if (SDL_WaitEventTimeout(&e, timer_ms ? (int)(timer_next - now) : 1000)) take(&e);
        else if (!timer_ms) { *m = (MSG){&win, WM_DEVICECHANGE, 1, 0}; return 1; }     /* nothing for a second: the wizard looks for discs */
    }
}

LRESULT DispatchMessageW(const MSG *m) { return win.proc(&win, m->message, m->wParam, m->lParam); }

LRESULT DefWindowProcW(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    (void)w; (void)wp; (void)lp;
    return m == WM_NCHITTEST ? HTCLIENT : 0;
}

UINT DragQueryFileW(HDROP d, UINT i, wchar_t *out, UINT n)
{
    (void)i;
    if (wcslen(d->text) >= n) return 0;
    wcscpy(out, d->text);
    return (UINT)wcslen(out);
}
void DragFinish(HDROP d) { free(d->text); free(d); }

struct ask { SDL_AtomicInt done; char path[PATH_MAX]; };
static void SDLCALL asked(void *u, const char *const *files, int filter)
{
    struct ask *a = u;
    (void)filter;
    if (!files) fprintf(stderr, "file box: %s\n", SDL_GetError());
    if (files && files[0]) snprintf(a->path, sizeof a->path, "%s", files[0]);
    SDL_SetAtomicInt(&a->done, files ? 1 : 2);
    poke();
}

int cbw_ask_path(HWND w, int folder, const wchar_t *title, wchar_t *out, size_t n)
{
    static struct ask a;                                /* static: the box may answer late */
    static const SDL_DialogFileFilter F[] = {{"Disc images", "iso;cue;bin;img;ISO;CUE;BIN;IMG"}, {"All files", "*"}};
    char t[200];
    to_utf8(title, t, sizeof t);
    a.path[0] = 0;
    SDL_SetAtomicInt(&a.done, 0);
    SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, w->w);
    SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_TITLE_STRING, t);
    if (!folder) {
        SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, (void *)F);
        SDL_SetNumberProperty(p, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 2);
    }
    SDL_ShowFileDialogWithProperties(folder ? SDL_FILEDIALOG_OPENFOLDER : SDL_FILEDIALOG_OPENFILE, asked, &a, p);
    SDL_DestroyProperties(p);
    while (!SDL_GetAtomicInt(&a.done)) {                /* nothing of ours answers meanwhile, but it's still drawn */
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 100) && e.type == SDL_EVENT_WINDOW_EXPOSED) win.proc(&win, WM_PAINT, 0, 0);
    }
    if (!a.path[0]) return SDL_GetAtomicInt(&a.done) == 2 ? -1 : 0;
    from_utf8(a.path, out, n, 0);
    for (wchar_t *c = out; *c; c++) if (*c == L'/') *c = L'\\';
    return 1;
}

void cbw_open(const wchar_t *path)
{
    char p[PATH_MAX], u[3 * PATH_MAX + 8] = "file://";
    size_t k = 7;
    cbw_path(path, p, sizeof p);
    for (const char *c = p; *c; c++)
        if (isalnum((unsigned char)*c) || strchr("/-_.~", *c)) u[k++] = *c;
        else k += (size_t)sprintf(u + k, "%%%02X", (unsigned char)*c);
    u[k] = 0;
    SDL_OpenURL(u);
}
