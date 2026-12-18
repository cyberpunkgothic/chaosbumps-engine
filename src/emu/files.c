/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Files.  The program sees this machine's as drive Z: (Z:\home\me = /home/me).  Names are found whatever their case, and text
 * is UTF-8 both ways (what isn't valid UTF-8 is taken as Latin-1, as the games' own accented names would be). */
#include "emu.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* --- text ------------------------------------------------------------------------------------------------------------- */

static int utf8_one(const u8 *s, int n, u32 *out)       /* bytes used, or 0 if it isn't */
{
    int k = s[0] < 0x80 ? 1 : s[0] >= 0xC2 && s[0] < 0xE0 ? 2 : s[0] >= 0xE0 && s[0] < 0xF0 ? 3 : s[0] >= 0xF0 && s[0] < 0xF5 ? 4 : 0;
    if (!k || k > n) return 0;
    u32 v = k == 1 ? s[0] : s[0] & (0x7Fu >> k);
    for (int i = 1; i < k; i++) { if ((s[i] & 0xC0) != 0x80) return 0; v = v << 6 | (s[i] & 0x3F); }
    *out = v;
    return k;
}

static int is_utf8(const char *s, int n)
{
    u32 v;
    for (int i = 0, k; i < n; i += k) if (!(k = utf8_one((const u8 *)s + i, n - i, &v))) return 0;
    return 1;
}

int utf8_to16(const char *s, int n, u16 *out, int room)
{
    int o = 0, ok = is_utf8(s, n);
    for (int i = 0, k; i < n; i += k) {
        u32 v;
        if (ok) k = utf8_one((const u8 *)s + i, n - i, &v); else { v = (u8)s[i]; k = 1; }
        if (v >= 0x10000) {
            if (out) { if (o + 2 > room) return -1; out[o] = (u16)(0xD800 + ((v - 0x10000) >> 10)); out[o + 1] = (u16)(0xDC00 + (v & 0x3FF)); }
            o += 2;
        } else { if (out) { if (o + 1 > room) return -1; out[o] = (u16)v; } o++; }
    }
    return o;
}

int utf16_to8(const u16 *in, int n, char *out, int room)
{
    const u16_u *s = in;
    int o = 0;
    for (int i = 0; i < n; i++) {
        u32 v = s[i];
        if (v >= 0xD800 && v < 0xDC00 && i + 1 < n) v = 0x10000 + ((v - 0xD800) << 10) + (s[++i] - 0xDC00u);
        char b[4];
        int k = 0;
        if (v < 0x80) b[k++] = (char)v;
        else if (v < 0x800) { b[k++] = (char)(0xC0 | v >> 6); b[k++] = (char)(0x80 | (v & 63)); }
        else if (v < 0x10000) { b[k++] = (char)(0xE0 | v >> 12); b[k++] = (char)(0x80 | (v >> 6 & 63)); b[k++] = (char)(0x80 | (v & 63)); }
        else { b[k++] = (char)(0xF0 | v >> 18); b[k++] = (char)(0x80 | (v >> 12 & 63)); b[k++] = (char)(0x80 | (v >> 6 & 63)); b[k++] = (char)(0x80 | (v & 63)); }
        if (out) { if (o + k > room) return -1; memcpy(out + o, b, (size_t)k); }
        o += k;
    }
    return o;
}

/* --- names -------------------------------------------------------------------------------------------------------------- */

#define PATH_N 4096
static char g_cwd[PATH_N];                              /* as this machine has it, no slash at the end ("" = /) */

static void tidy(char *p)                               /* take out "//", "/./", "/x/.." and a slash at the end */
{
    char *o = p, *s = p;
    while (*s) {
        while (*s == '/') s++;
        char *e = s;
        while (*e && *e != '/') e++;
        size_t n = (size_t)(e - s);
        if (n == 0 || (n == 1 && s[0] == '.')) { s = e; continue; }
        if (n == 2 && s[0] == '.' && s[1] == '.') { while (o > p && *--o != '/') { } s = e; continue; }
        *o++ = '/';
        memmove(o, s, n);
        o += n;
        s = e;
    }
    *o = 0;
}

static void full(const char *guest, char *out, size_t n)    /* the whole name, not yet looked for */
{
    char g[PATH_N];
    if (is_utf8(guest, (int)strlen(guest))) snprintf(g, sizeof g, "%s", guest);
    else {
        size_t o = 0;
        for (const u8 *s = (const u8 *)guest; *s && o + 3 < sizeof g; s++) { if (*s < 0x80) g[o++] = (char)*s; else { g[o++] = (char)(0xC0 | *s >> 6); g[o++] = (char)(0x80 | (*s & 63)); } }
        g[o] = 0;
    }
    for (char *p = g; *p; p++) if (*p == '\\') *p = '/';
    if (g[0] && g[1] == ':') {
        if ((g[0] | 32) == 'z') snprintf(out, n, g[2] == '/' ? "%s%s" : "%s/%s", g[2] == '/' ? "" : g_cwd, g + 2);
        else snprintf(out, n, "/no such drive/%s", g + 2);
    } else snprintf(out, n, g[0] == '/' ? "%s%s" : "%s/%s", g[0] == '/' ? "" : g_cwd, g);
    tidy(out);
}

void to_host(const char *guest, char *host, size_t n)
{
    struct stat st;
    full(guest, host, n);
    if (!*host) { snprintf(host, n, "/"); return; }
    if (!lstat(host, &st)) return;
    /* not there as it's spelt: find each part whatever its case */
    char done[PATH_N] = "";
    size_t o = 0;
    for (char *s = host; *s == '/';) {
        char *e = strchr(s + 1, '/');
        size_t k = e ? (size_t)(e - s) : strlen(s);
        if (o + k + 1 >= sizeof done) return;
        memcpy(done + o, s, k); done[o + k] = 0;
        if (lstat(done, &st)) {
            done[o] = 0;
            DIR *d = opendir(o ? done : "/");
            struct dirent *f;
            int found = 0;
            while (d && (f = readdir(d)))
                if (strlen(f->d_name) == k - 1 && !strncasecmp(f->d_name, s + 1, k - 1)) { memcpy(done + o + 1, f->d_name, k - 1); done[o] = '/'; found = 1; break; }
            if (d) closedir(d);
            if (!found) { memcpy(done + o, s, strlen(s) + 1 < sizeof done - o ? strlen(s) + 1 : 1); break; }     /* the rest as it is */
        }
        o += k;
        s += k;
    }
    snprintf(host, n, "%s", done);
}

void to_guest(const char *host, char *guest, size_t n)
{
    snprintf(guest, n, "Z:%s", *host ? host : "/");
    for (char *p = guest; *p; p++) if (*p == '/') *p = '\\';
}

void files_init(void)
{
    if (!getcwd(g_cwd, sizeof g_cwd)) g_cwd[0] = 0;
    tidy(g_cwd);
    for (int k = 0; k < 3; k++) { obj *o; (void)handle_new(H_FILE, &o); o->fd = k; }    /* handles 0x104, 0x108, 0x10C */
}

static u32 error_of(int e)
{
    switch (e) {
    case ENOENT: return 2; case ENOTDIR: return 3; case EACCES: case EPERM: case EISDIR: case EROFS: return 5;
    case EEXIST: return 80; case ENOSPC: return 112; case ENOTEMPTY: return 145; default: return 31;
    }
}
#define FAIL_(v) do { LAST_ERROR(error_of(errno)); return v; } while (0)

/* --- files ------------------------------------------------------------------------------------------------------------------ */

static u32 open_file(const char *name, u32 access, u32 how)
{
    char p[PATH_N];
    struct stat st;
    to_host(name, p, sizeof p);
    int there = !stat(p, &st);
    if (there && S_ISDIR(st.st_mode)) { LAST_ERROR(5); return 0xFFFFFFFF; }
    if (how == 1 && there) { LAST_ERROR(80); return 0xFFFFFFFF; }           /* CREATE_NEW */
    if ((how == 3 || how == 5) && !there) { char *s = strrchr(p, '/'); if (s) *s = 0; LAST_ERROR(stat(*p ? p : "/", &st) ? 3 : 2); return 0xFFFFFFFF; }
    int wr = (access & 0x40000000) != 0 || (access & 2) || (access & 0x10000000), rd = !wr || (access & 0x90000000);
    int f = (wr ? rd ? O_RDWR : O_WRONLY : O_RDONLY) | O_CLOEXEC;
    if (how == 1 || how == 2 || how == 4) f |= O_CREAT;
    if (how == 2 || how == 5) f |= O_TRUNC;
    int fd = open(p, f, 0666);
    if (fd < 0) FAIL_(0xFFFFFFFF);
    obj *o;
    u32 h = handle_new(H_FILE, &o);
    o->fd = fd; o->path = strdup(p);
    LAST_ERROR(there && (how == 2 || how == 4) ? 183 : 0);
    if (g_trace) say("open %s", p);
    return h;
}

void file_close(obj *o)
{
    if (o->type == H_FILE && o->fd > 2) close(o->fd);
    if (o->type == H_FIND) free(o->find);
}

static void name16(u32 at, char *out, size_t n) { int k = utf16_to8(GP(at), len16(GP(at)), out, (int)n - 1); out[k < 0 ? 0 : k] = 0; }

API(kernel32, CreateFileA, 7) { return open_file(GP(a[0]), a[1], a[4]); }
API(kernel32, CreateFileW, 7) { char p[PATH_N]; name16(a[0], p, sizeof p); return open_file(p, a[1], a[4]); }

API(kernel32, ReadFile, 5)
{
    obj *o = handle_get(a[0], H_FILE);
    put32(a[3], 0);
    if (!o) { LAST_ERROR(6); return 0; }
    u32 got = 0;
    while (got < a[2]) {
        mem_open(a[1] + got, a[2] - got);
        ssize_t k = read(o->fd, GP(a[1] + got), a[2] - got);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) FAIL_(0);
        if (!k) break;
        got += (u32)k;
    }
    put32(a[3], got);
    return 1;
}

API(kernel32, WriteFile, 5)
{
    obj *o = handle_get(a[0], H_FILE);
    put32(a[3], 0);
    if (!o) { LAST_ERROR(6); return 0; }
    u32 done = 0;
    while (done < a[2]) {
        ssize_t k = write(o->fd, GP(a[1] + done), a[2] - done);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) FAIL_(0);
        done += (u32)k;
    }
    put32(a[3], done);
    return 1;
}

API(kernel32, SetFilePointer, 4)
{
    obj *o = handle_get(a[0], H_FILE);
    if (!o) { LAST_ERROR(6); return 0xFFFFFFFF; }
    i64 off = a[2] ? (i64)((u64)G32(a[2]) << 32 | a[1]) : (i32)a[1];
    off_t r = lseek(o->fd, (off_t)off, a[3] == 0 ? SEEK_SET : a[3] == 1 ? SEEK_CUR : SEEK_END);
    if (r < 0) { LAST_ERROR(131); return 0xFFFFFFFF; }
    if (a[2]) G32(a[2]) = (u32)((u64)r >> 32);
    LAST_ERROR(0);
    return (u32)r;
}
API(kernel32, SetFilePointerEx, 5)
{
    obj *o = handle_get(a[0], H_FILE);
    if (!o) { LAST_ERROR(6); return 0; }
    off_t r = lseek(o->fd, (off_t)((u64)a[2] << 32 | a[1]), a[4] == 0 ? SEEK_SET : a[4] == 1 ? SEEK_CUR : SEEK_END);
    if (r < 0) { LAST_ERROR(131); return 0; }
    if (a[3]) { G32(a[3]) = (u32)r; G32(a[3] + 4) = (u32)((u64)r >> 32); }
    return 1;
}
API(kernel32, SetEndOfFile, 1) { obj *o = handle_get(a[0], H_FILE); if (!o) return 0; if (ftruncate(o->fd, lseek(o->fd, 0, SEEK_CUR))) FAIL_(0); return 1; }
NOTHING(kernel32, FlushFileBuffers, 1, 1)
API(kernel32, GetFileSize, 2)
{
    obj *o = handle_get(a[0], H_FILE);
    struct stat st;
    if (!o || fstat(o->fd, &st)) { LAST_ERROR(6); return 0xFFFFFFFF; }
    put32(a[1], (u32)((u64)st.st_size >> 32));
    LAST_ERROR(0);
    return (u32)st.st_size;
}
API(kernel32, GetFileSizeEx, 2)
{
    obj *o = handle_get(a[0], H_FILE);
    struct stat st;
    if (!o || fstat(o->fd, &st)) { LAST_ERROR(6); return 0; }
    G32(a[1]) = (u32)st.st_size; G32(a[1] + 4) = (u32)((u64)st.st_size >> 32);
    return 1;
}
API(kernel32, GetFileType, 1)
{
    obj *o = handle_get(a[0], H_FILE);
    struct stat st;
    if (!o || fstat(o->fd, &st)) { LAST_ERROR(6); return 0; }
    LAST_ERROR(0);
    return S_ISREG(st.st_mode) || S_ISDIR(st.st_mode) ? 1 : 3;      /* (a terminal as a pipe: plain text goes to it) */
}
API(kernel32, GetStdHandle, 1) { return a[0] == 0xFFFFFFF6 ? 0x104 : a[0] == 0xFFFFFFF5 ? 0x108 : a[0] == 0xFFFFFFF4 ? 0x10C : 0xFFFFFFFF; }
NOTHING(kernel32, SetStdHandle, 2, 1)
NOTHING(kernel32, SetHandleCount, 1, 64)
NOTHING(kernel32, SetHandleInformation, 3, 1)

API(kernel32, DeleteFileA, 1) { char p[PATH_N]; to_host(GP(a[0]), p, sizeof p); if (unlink(p)) FAIL_(0); return 1; }
API(kernel32, CreateDirectoryA, 2) { char p[PATH_N]; to_host(GP(a[0]), p, sizeof p); if (mkdir(p, 0777)) { LAST_ERROR(errno == EEXIST ? 183 : errno == ENOENT ? 3 : error_of(errno)); return 0; } return 1; }
API(kernel32, MoveFileExA, 3)
{
    char p[PATH_N], q[PATH_N];
    to_host(GP(a[0]), p, sizeof p); to_host(GP(a[1]), q, sizeof q);
    if (!(a[2] & 1) && !access(q, F_OK)) { LAST_ERROR(183); return 0; }
    if (rename(p, q)) FAIL_(0);
    return 1;
}
API(kernel32, CopyFileA, 3)
{
    char p[PATH_N], q[PATH_N], buf[65536];
    to_host(GP(a[0]), p, sizeof p); to_host(GP(a[1]), q, sizeof q);
    if (a[2] && !access(q, F_OK)) { LAST_ERROR(80); return 0; }
    int i = open(p, O_RDONLY | O_CLOEXEC), o = i < 0 ? -1 : open(q, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666), ok = o >= 0;
    if (!ok) LAST_ERROR(error_of(errno));
    ssize_t k;
    while (ok && (k = read(i, buf, sizeof buf)) > 0) if (write(o, buf, (size_t)k) != k) { LAST_ERROR(error_of(errno)); ok = 0; }
    if (i >= 0) close(i);
    if (o >= 0) close(o);
    return (u32)ok;
}

static u32 attributes(const struct stat *st) { return S_ISDIR(st->st_mode) ? 0x10 : 0x20; }
API(kernel32, GetFileAttributesA, 1) { char p[PATH_N]; struct stat st; to_host(GP(a[0]), p, sizeof p); if (stat(p, &st)) FAIL_(0xFFFFFFFF); return attributes(&st); }
API(kernel32, GetDriveTypeA, 1) { const char *s = a[0] ? GP(a[0]) : "Z:"; return s[0] && s[1] == ':' && (s[0] | 32) != 'z' ? 1 : 3; }
API(kernel32, GetDiskFreeSpaceA, 5) { put32(a[1], 8); put32(a[2], 512); put32(a[3], 250000); put32(a[4], 500000); return 1; }

API(kernel32, GetFullPathNameA, 4)
{
    char p[PATH_N], g[PATH_N + 2];
    const char *in = GP(a[0]);
    size_t k = strlen(in);
    full(in, p, sizeof p);
    if (k && (in[k - 1] == '\\' || in[k - 1] == '/') && *p) strcat(p, "/");
    to_guest(p, g, sizeof g);
    u32 n = (u32)strlen(g);
    if (n + 1 > a[1]) return n + 1;
    memcpy(GP(a[2]), g, n + 1);
    if (a[3]) { char *s = strrchr(g, '\\'); G32(a[3]) = s && s[1] ? a[2] + (u32)(s + 1 - g) : 0; }
    return n;
}
API(kernel32, SetCurrentDirectoryA, 1)
{
    char p[PATH_N];
    struct stat st;
    to_host(GP(a[0]), p, sizeof p);
    if (stat(p, &st) || !S_ISDIR(st.st_mode)) { LAST_ERROR(3); return 0; }
    tidy(p);
    strcpy(g_cwd, p);
    return 1;
}
API(kernel32, GetCurrentDirectoryA, 2)
{
    char g[PATH_N + 2];
    to_guest(g_cwd, g, sizeof g);
    u32 n = (u32)strlen(g);
    if (n + 1 > a[0]) return n + 1;
    memcpy(GP(a[1]), g, n + 1);
    return n;
}

/* --- looking through a folder --------------------------------------------------------------------------------------------------- */

typedef struct { char dir[PATH_N]; int n, at; char name[][256]; } found;

static int matches(const char *p, const char *s)        /* * and ?, whatever the case */
{
    for (; *p; p++, s++) {
        if (*p == '*') { while (p[1] == '*') p++; for (;; s++) { if (matches(p + 1, s)) return 1; if (!*s) return 0; } }
        if (!*s) return !strcmp(p, ".*") || !strcmp(p, ".");        /* "name." and "name.*" find "name" */
        if (*p != '?' && tolower((u8)*p) != tolower((u8)*s)) return 0;
    }
    return !*s;
}
static int by_name(const void *x, const void *y) { return strcasecmp(x, y); }

static void put_time(u32 at, time_t t) { u64 v = ((u64)t + 11644473600ull) * 10000000ull; G32(at) = (u32)v; G32(at + 4) = (u32)(v >> 32); }

static int next_found(found *f, u32 out, int wide)
{
    while (f->at < f->n) {
        char p[PATH_N + 300];
        struct stat st;
        const char *name = f->name[f->at++];
        snprintf(p, sizeof p, "%s/%s", f->dir, name);
        if (stat(p, &st)) continue;
        memset(GP(out), 0, wide ? 592 : 320);
        G32(out) = attributes(&st);
        put_time(out + 4, st.st_ctime); put_time(out + 12, st.st_atime); put_time(out + 20, st.st_mtime);
        if (!S_ISDIR(st.st_mode)) { G32(out + 28) = (u32)((u64)st.st_size >> 32); G32(out + 32) = (u32)st.st_size; }
        if (wide) utf8_to16(name, (int)strlen(name), GP(out + 44), 259);
        else snprintf(GP(out + 44), 260, "%s", name);
        return 1;
    }
    LAST_ERROR(18);
    return 0;
}

static u32 find_first(const char *what, u32 out, int wide)
{
    char p[PATH_N], *pat, dir[PATH_N];
    full(what, p, sizeof p);
    if (!(pat = strrchr(p, '/'))) { LAST_ERROR(2); return 0xFFFFFFFF; }
    *pat++ = 0;
    if (!strcmp(pat, "*.*")) pat = "*";
    char g[PATH_N + 2];
    to_guest(p, g, sizeof g);
    to_host(g, dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d) { LAST_ERROR(3); return 0xFFFFFFFF; }
    int room = 64;
    found *f = malloc(sizeof *f + (size_t)room * 256);
    struct dirent *e;
    if (!f) emu_fatal(NULL, "out of memory");
    f->n = f->at = 0;
    snprintf(f->dir, sizeof f->dir, "%s", strcmp(dir, "/") ? dir : "");
    while ((e = readdir(d))) {
        if (strlen(e->d_name) > 255 || !matches(pat, e->d_name)) continue;
        if (f->n == room) { f = realloc(f, sizeof *f + (size_t)(room *= 2) * 256); if (!f) emu_fatal(NULL, "out of memory"); }
        strcpy(f->name[f->n++], e->d_name);
    }
    closedir(d);
    qsort(f->name, (size_t)f->n, 256, by_name);
    if (!next_found(f, out, wide)) { free(f); LAST_ERROR(2); return 0xFFFFFFFF; }
    obj *o;
    u32 h = handle_new(H_FIND, &o);
    o->find = f;
    return h;
}
API(kernel32, FindFirstFileA, 2) { return find_first(GP(a[0]), a[1], 0); }
API(kernel32, FindFirstFileExW, 6) { char p[PATH_N]; name16(a[0], p, sizeof p); return find_first(p, a[2], 1); }
API(kernel32, FindNextFileA, 2) { obj *o = handle_get(a[0], H_FIND); return o ? (u32)next_found(o->find, a[1], 0) : 0; }
API(kernel32, FindNextFileW, 2) { obj *o = handle_get(a[0], H_FIND); return o ? (u32)next_found(o->find, a[1], 1) : 0; }
u32 handle_close(u32 h);                                /* threads.c */
API(kernel32, FindClose, 1) { return handle_close(a[0]); }

/* --- times ------------------------------------------------------------------------------------------------------------------------ */

static u64 get64(u32 at) { return (u64)G32(at + 4) << 32 | G32(at); }
static void put_system(u32 at, const struct tm *t, u32 ms)
{
    u16_u *s = GP(at);
    s[0] = (u16)(t->tm_year + 1900); s[1] = (u16)(t->tm_mon + 1); s[2] = (u16)t->tm_wday; s[3] = (u16)t->tm_mday;
    s[4] = (u16)t->tm_hour; s[5] = (u16)t->tm_min; s[6] = (u16)t->tm_sec; s[7] = (u16)ms;
}
static time_t unix_of(u64 f) { return (time_t)(f / 10000000ull - 11644473600ull); }
static void now_to(u32 at, int local)
{
    struct timespec t;
    struct tm m;
    clock_gettime(CLOCK_REALTIME, &t);
    if (local) localtime_r(&t.tv_sec, &m); else gmtime_r(&t.tv_sec, &m);
    put_system(at, &m, (u32)(t.tv_nsec / 1000000));
}
API(kernel32, GetLocalTime, 1) { now_to(a[0], 1); return 0; }
API(kernel32, GetSystemTime, 1) { now_to(a[0], 0); return 0; }
API(kernel32, GetSystemTimeAsFileTime, 1)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    u64 v = ((u64)t.tv_sec + 11644473600ull) * 10000000ull + (u64)t.tv_nsec / 100;
    G32(a[0]) = (u32)v; G32(a[0] + 4) = (u32)(v >> 32);
    return 0;
}
API(kernel32, GetFileTime, 4)
{
    obj *o = handle_get(a[0], H_FILE);
    struct stat st;
    if (!o || fstat(o->fd, &st)) { LAST_ERROR(6); return 0; }
    if (a[1]) put_time(a[1], st.st_ctime);
    if (a[2]) put_time(a[2], st.st_atime);
    if (a[3]) put_time(a[3], st.st_mtime);
    return 1;
}
API(kernel32, GetFileInformationByHandle, 2)
{
    obj *o = handle_get(a[0], H_FILE);
    struct stat st;
    if (!o || fstat(o->fd, &st)) { LAST_ERROR(6); return 0; }
    u32 *p = GP(a[1]);
    memset(p, 0, 52);
    p[0] = attributes(&st);
    put_time(a[1] + 4, st.st_ctime); put_time(a[1] + 12, st.st_atime); put_time(a[1] + 20, st.st_mtime);
    p[7] = (u32)st.st_dev; p[8] = (u32)((u64)st.st_size >> 32); p[9] = (u32)st.st_size; p[10] = (u32)st.st_nlink;
    p[11] = (u32)((u64)st.st_ino >> 32); p[12] = (u32)st.st_ino;
    return 1;
}
API(kernel32, CompareFileTime, 2) { u64 x = get64(a[0]), y = get64(a[1]); return x < y ? 0xFFFFFFFF : x > y; }
static i64 zone(time_t t) { struct tm m; localtime_r(&t, &m); return (i64)m.tm_gmtoff * 10000000; }
API(kernel32, FileTimeToLocalFileTime, 2) { u64 v = get64(a[0]); v += (u64)zone(unix_of(v)); G32(a[1]) = (u32)v; G32(a[1] + 4) = (u32)(v >> 32); return 1; }
API(kernel32, LocalFileTimeToFileTime, 2) { u64 v = get64(a[0]); v -= (u64)zone(unix_of(v)); G32(a[1]) = (u32)v; G32(a[1] + 4) = (u32)(v >> 32); return 1; }
API(kernel32, FileTimeToSystemTime, 2) { u64 v = get64(a[0]); time_t t = unix_of(v); struct tm m; gmtime_r(&t, &m); put_system(a[1], &m, (u32)(v / 10000 % 1000)); return 1; }
API(kernel32, FileTimeToDosDateTime, 3)
{
    time_t t = unix_of(get64(a[0]));
    struct tm m;
    gmtime_r(&t, &m);
    G16(a[1]) = (u16)((m.tm_year - 80) << 9 | (m.tm_mon + 1) << 5 | m.tm_mday);
    G16(a[2]) = (u16)(m.tm_hour << 11 | m.tm_min << 5 | m.tm_sec / 2);
    return 1;
}
API(kernel32, DosDateTimeToFileTime, 3)
{
    u32 d = a[0] & 0xFFFF, t = a[1] & 0xFFFF;
    struct tm m = {.tm_year = (int)(d >> 9) + 80, .tm_mon = (int)(d >> 5 & 15) - 1, .tm_mday = d & 31, .tm_hour = (int)(t >> 11), .tm_min = t >> 5 & 63, .tm_sec = (int)(t & 31) * 2};
    put_time(a[2], timegm(&m));
    return 1;
}
API(kernel32, GetTimeZoneInformation, 1)
{
    time_t t = time(NULL);
    memset(GP(a[0]), 0, 172);
    G32(a[0]) = (u32)(i32)(-zone(t) / 10000000 / 60);
    return 0;
}
