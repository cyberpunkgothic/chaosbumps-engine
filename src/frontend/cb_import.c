/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The importer (cb_import.h, doc/frontend.md).
 *
 * A source is a list of files (relative path, size, where it is) from a folder or an ISO 9660 image.  A game is found
 * by one telling file, and the files it needs are those in cb_known.h, with the sizes and checksums of the discs we
 * know.  A file that differs is copied all the same and reported: it may be another release, or a damaged copy. */
#include "cb_import.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

const wchar_t *const CB_GAME_NAME[CB_NGAMES] = {L"Goosebumps: Escape from HorrorLand", L"The Lost World: Chaos Island",
                                                L"Goosebumps: Attack of the Mutant", L"Small Soldiers: Squad Commander"};
const wchar_t *const CB_GAME_DIR[CB_NGAMES] = {L"HorrorLand", L"ChaosIsland", L"Mutant", L"SmallSoldiers"};

static const struct known { int game, disc, required; const char *path; u32 size, crc; } KNOWN[] = {
#include "cb_known.h"
};
#define NKNOWN ((int)(sizeof KNOWN / sizeof KNOWN[0]))
#define MARKER L"imported.txt"      /* written last: the game counts as imported only when it's there */

static void put(wchar_t *out, size_t n, const wchar_t *fmt, ...)
{
    va_list va;
    va_start(va, fmt);
    _vsnwprintf(out, n, fmt, va);
    va_end(va);
    out[n - 1] = 0;
}

/* --- sources ------------------------------------------------------------------------------------------------- */

typedef struct sfile { wchar_t *path; u64 size; u32 lba; } sfile;   /* path with '/' between parts */

struct cb_source {
    wchar_t root[CB_PATH];      /* folder with a trailing '\', or the image file */
    HANDLE img;                 /* INVALID_HANDLE_VALUE = a folder */
    u32 secsize, secskip;       /* 2048/0, or a raw image: 2352 and the header bytes before the data */
    sfile *f;
    int n, cap;
};

volatile LONG cb_scan_stop;

#define MAX_FILES 200000
#define MAX_DEPTH 8

static int add_file(cb_source *s, const wchar_t *path, u64 size, u32 lba)
{
    if (s->n == MAX_FILES) return -1;
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 512;
        sfile *f = realloc(s->f, cap * sizeof *f);
        if (!f) return -1;
        s->f = f; s->cap = cap;
    }
    s->f[s->n].path = _wcsdup(path);
    if (!s->f[s->n].path) return -1;
    s->f[s->n].size = size;
    s->f[s->n++].lba = lba;
    return 0;
}

static void list_folder(cb_source *s, const wchar_t *rel, int depth)
{
    wchar_t p[CB_PATH];
    WIN32_FIND_DATAW d;
    put(p, CB_PATH, L"%ls%ls*", s->root, rel);
    HANDLE h = FindFirstFileW(p, &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
        if (wcslen(rel) + wcslen(d.cFileName) + wcslen(s->root) + 4 > CB_PATH) continue;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth >= MAX_DEPTH || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            put(p, CB_PATH, L"%ls%ls/", rel, d.cFileName);
            list_folder(s, p, depth + 1);
        } else {
            put(p, CB_PATH, L"%ls%ls", rel, d.cFileName);
            if (add_file(s, p, ((u64)d.nFileSizeHigh << 32) | d.nFileSizeLow, 0)) break;
        }
    } while (!cb_scan_stop && FindNextFileW(h, &d));
    FindClose(h);
}

static int read_at(HANDLE h, u64 off, void *buf, u32 n)
{
    for (int tries = 0; tries < 3; tries++) {           /* a scratched disc often reads on the second try */
        LARGE_INTEGER o;
        DWORD got = 0;
        o.QuadPart = (LONGLONG)off;
        if (SetFilePointerEx(h, o, NULL, FILE_BEGIN) && ReadFile(h, buf, n, &got, NULL) && got == n) return 0;
    }
    return -1;
}

/* N bytes of the image's data area from logical byte OFF (a multiple of 2048) */
static int iso_read(cb_source *s, u64 off, u8 *buf, u32 n)
{
    if (s->secsize == 2048) return read_at(s->img, off, buf, n);
    static const u32 RUN = 64;
    u8 *raw = malloc(RUN * s->secsize);
    u64 sec = off / 2048;
    int bad = !raw;
    while (n && !bad) {
        u32 want = (n + 2047) / 2048;
        if (want > RUN) want = RUN;
        bad = read_at(s->img, sec * s->secsize, raw, want * s->secsize);
        for (u32 i = 0; i < want && !bad; i++) {
            u32 k = n < 2048 ? n : 2048;
            memcpy(buf, raw + i * s->secsize + s->secskip, k);
            buf += k; n -= k;
        }
        sec += want;
    }
    free(raw);
    return bad;
}

static u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static int list_iso(cb_source *s, u32 lba, u32 size, const wchar_t *rel, int joliet, int depth)
{
    if (depth > MAX_DEPTH || size > 16u << 20) return -1;
    u8 *d = malloc(size ? size : 1);
    int bad = !d || iso_read(s, (u64)lba * 2048, d, size);
    for (u32 o = 0; !bad && o < size;) {
        u32 n = d[o];
        if (!n) { o = (o / 2048 + 1) * 2048; continue; }        /* records don't cross sectors */
        if (n < 34 || o + n > size || 33u + d[o + 32] > n) { bad = 1; break; }
        const u8 *r = d + o, *name = r + 33;
        u32 len = r[32];
        o += n;
        if (len == 1 && name[0] < 2) continue;                  /* . and .. */
        wchar_t nm[256], p[CB_PATH];
        u32 k = 0;
        if (joliet) for (; k < len / 2; k++) nm[k] = (wchar_t)(name[2 * k] << 8 | name[2 * k + 1]);
        else for (; k < len; k++) nm[k] = name[k];
        nm[k] = 0;
        wchar_t *v = wcsrchr(nm, L';');                         /* ";1" */
        if (v) *v = 0;
        k = (u32)wcslen(nm);
        if (k && nm[k - 1] == L'.') nm[--k] = 0;
        if (!k || wcspbrk(nm, L"/\\:") || wcslen(rel) + k + 2 > CB_PATH) continue;
        put(p, CB_PATH, r[25] & 2 ? L"%ls%ls/" : L"%ls%ls", rel, nm);
        if (r[25] & 2) bad = list_iso(s, le32(r + 2), le32(r + 10), p, joliet, depth + 1);
        else bad = add_file(s, p, le32(r + 10), le32(r + 2));
    }
    free(d);
    return bad;
}

static int open_iso(cb_source *s)
{
    static const u32 FORM[][2] = {{2048, 0}, {2352, 16}, {2352, 24}, {2336, 8}};    /* ISO; raw mode 1; raw and bare mode 2 */
    u8 v[2048];
    int ok = 0;
    for (int i = 0; i < 4 && !ok; i++) {
        s->secsize = FORM[i][0]; s->secskip = FORM[i][1];
        ok = !iso_read(s, 16 * 2048, v, 2048) && !memcmp(v + 1, "CD001", 5);
    }
    if (!ok) return -1;
    u32 lba = 0, size = 0, jlba = 0, jsize = 0;
    for (u32 i = 16; i < 48 && !iso_read(s, (u64)i * 2048, v, 2048) && !memcmp(v + 1, "CD001", 5) && v[0] != 255; i++) {
        if (v[0] == 1 && !lba) { lba = le32(v + 158); size = le32(v + 166); }
        if (v[0] == 2 && v[88] == '%' && v[89] == '/' && v[90] && strchr("@CE", v[90])) { jlba = le32(v + 158); jsize = le32(v + 166); }
    }
    if (jlba && !list_iso(s, jlba, jsize, L"", 1, 0)) return 0;
    while (s->n) free(s->f[--s->n].path);                       /* a bad Joliet tree: use the plain one */
    return lba ? list_iso(s, lba, size, L"", 0, 0) : -1;
}

/* the first file a .cue names, in OUT (next to the .cue unless it's a full path) */
static int cue_file(const wchar_t *cue, wchar_t *out)
{
    FILE *f = _wfopen(cue, L"rb");
    char line[1024];
    int ok = 0;
    while (f && !ok && fgets(line, sizeof line, f)) {
        char *p = line + strspn(line, " \t\xEF\xBB\xBF");
        if (_strnicmp(p, "FILE", 4) || !isspace((u8)p[4])) continue;
        p += 4 + strspn(p + 4, " \t");
        char *e = *p == '"' ? strchr(++p, '"') : strpbrk(p, " \t\r\n");
        if (!e) break;
        *e = 0;
        wchar_t nm[CB_PATH];
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, -1, nm, CB_PATH) &&
            !MultiByteToWideChar(CP_ACP, 0, p, -1, nm, CB_PATH)) break;
        const wchar_t *b = wcsrchr(cue, L'\\');
        int full = nm[0] == L'\\' || (nm[0] && nm[1] == L':');
        put(out, CB_PATH, L"%.*ls%ls", full || !b ? 0 : (int)(b + 1 - cue), cue, nm);
        ok = 1;
    }
    if (f) fclose(f);
    return ok ? 0 : -1;
}

cb_source *cb_source_open(const wchar_t *path, wchar_t *err, size_t nerr)
{
    cb_source *s = calloc(1, sizeof *s);
    if (!s) { put(err, nerr, L"Not enough memory."); return NULL; }
    err[0] = 0;
    s->img = INVALID_HANDLE_VALUE;
    DWORD k = GetFullPathNameW(path, CB_PATH - 2, s->root, NULL);
    DWORD a = k && k < CB_PATH - 2 ? GetFileAttributesW(s->root) : INVALID_FILE_ATTRIBUTES;
    if (a == INVALID_FILE_ATTRIBUTES) {
        put(err, nerr, GetLastError() == ERROR_NOT_READY ? L"There is no disc in that drive." : L"That can't be found or opened.");
        goto bad;
    }
    if (a & FILE_ATTRIBUTE_DIRECTORY) {
        size_t n = wcslen(s->root);
        if (s->root[n - 1] != L'\\') wcscpy(s->root + n, L"\\");
        list_folder(s, L"", 0);
        if (!s->n) { put(err, nerr, L"There are no files there."); goto bad; }
        return s;
    }
    const wchar_t *x = wcsrchr(s->root, L'.');
    if (x && !_wcsicmp(x, L".cue")) {
        wchar_t bin[CB_PATH];
        if (cue_file(s->root, bin)) { put(err, nerr, L"That .cue file doesn't name a disc image."); goto bad; }
        wcscpy(s->root, bin);
    }
    s->img = CreateFileW(s->root, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (s->img == INVALID_HANDLE_VALUE) { put(err, nerr, L"Can't open %ls.", s->root); goto bad; }
    if (open_iso(s) || !s->n) { put(err, nerr, L"That disc image can't be read. It may be incomplete, or not an ISO file."); goto bad; }
    return s;
bad:
    cb_source_close(s);
    return NULL;
}

void cb_source_close(cb_source *s)
{
    if (!s) return;
    if (s->img != INVALID_HANDLE_VALUE) CloseHandle(s->img);
    for (int i = 0; i < s->n; i++) free(s->f[i].path);
    free(s->f);
    free(s);
}

/* a file of a source, read from the start in order */
typedef struct reader { cb_source *s; const sfile *f; HANDLE h; u64 pos; } reader;

static int rd_open(reader *r, cb_source *s, const sfile *f)
{
    r->s = s; r->f = f; r->pos = 0; r->h = INVALID_HANDLE_VALUE;
    if (s->img != INVALID_HANDLE_VALUE) return 0;
    wchar_t p[CB_PATH];
    put(p, CB_PATH, L"%ls%ls", s->root, f->path);
    for (wchar_t *c = p; *c; c++) if (*c == L'/') *c = L'\\';
    r->h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    return r->h == INVALID_HANDLE_VALUE ? -1 : 0;
}

static int rd_read(reader *r, u8 *buf, u32 n)           /* N a multiple of 2048 except at the end */
{
    int bad = r->h != INVALID_HANDLE_VALUE ? read_at(r->h, r->pos, buf, n)
                                           : iso_read(r->s, (u64)r->f->lba * 2048 + r->pos, buf, n);
    r->pos += n;
    return bad;
}

static void rd_close(reader *r) { if (r->h != INVALID_HANDLE_VALUE) CloseHandle(r->h); }

/* --- finding the games --------------------------------------------------------------------------------------- */

static int same(const wchar_t *a, const char *b)        /* case-insensitive; B is plain ASCII */
{
    for (;; a++, b++) {
        wchar_t x = *a >= L'A' && *a <= L'Z' ? *a + 32 : *a;
        char y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != (wchar_t)(u8)y) return 0;
        if (!x) return 1;
    }
}

static const char *base_of(const char *p) { const char *b = strrchr(p, '/'); return b ? b + 1 : p; }
static const wchar_t *wbase_of(const wchar_t *p) { const wchar_t *b = wcsrchr(p, L'/'); return b ? b + 1 : p; }

/* HorrorLand's and Chaos Island's archives have the same names; only HorrorLand's hold .gvd videos */
static int cfs_game(cb_source *s, const sfile *f)
{
    u8 b[4096];
    reader r;
    if (f->size < sizeof b || rd_open(&r, s, f)) return -1;
    int bad = rd_read(&r, b, sizeof b);
    rd_close(&r);
    if (bad || memcmp(b, "FSH2", 4)) return -1;
    for (int i = 0; i + 4 < (int)sizeof b; i++) if (!_strnicmp((char *)b + i, ".gvd", 4)) return CB_HL;
    return CB_CI;
}

/* Where K is in S, or NULL.  First at its usual place under a folder that holds the game's telling file; failing
 * that (a folder of loose files), any file of its name, for those whose name or contents can't be mistaken. */
static const sfile *locate(cb_source *s, const struct known *k)
{
    static const char *const TELL[CB_NGAMES][2] = {{"data/disk1.cfs", "data/disk2.cfs"}, {"setup/CIsland.exe", NULL},
                                                   {"SETUP/goose2.exe", NULL}, {"setup/ssoldier.exe", NULL}};
    const char *kb = base_of(k->path);
    int cfs = !strncmp(kb, "disk", 4) && strstr(kb, ".cfs");
    for (int i = 0; i < s->n; i++)
        for (int t = 0; t < 2 && TELL[k->game][t]; t++) {
            const wchar_t *p = s->f[i].path;
            size_t n = wcslen(p), m = strlen(TELL[k->game][t]);
            if (n < m || (n > m && p[n - m - 1] != L'/') || !same(p + n - m, TELL[k->game][t])) continue;
            if (k->game == CB_HL && cfs_game(s, &s->f[i]) != CB_HL) continue;
            for (int j = 0; j < s->n; j++)
                if (!wcsncmp(s->f[j].path, p, n - m) && same(s->f[j].path + (n - m), k->path) &&
                    (!cfs || cfs_game(s, &s->f[j]) == k->game)) return &s->f[j];
        }
    const sfile *best = NULL;
    if (cfs || (k->required && k->game != CB_MU))
        for (int i = 0; i < s->n; i++)
            if (same(wbase_of(s->f[i].path), kb) && (!best || wcslen(s->f[i].path) < wcslen(best->path)) &&
                (!cfs || cfs_game(s, &s->f[i]) == k->game)) best = &s->f[i];
    return best;
}

static const sfile *locate_any(cb_source *const *src, int nsrc, const struct known *k, cb_source **in)
{
    for (int i = 0; i < nsrc; i++) {
        const sfile *f = locate(src[i], k);
        if (f) { *in = src[i]; return f; }
    }
    return NULL;
}

int cb_import_discs(int g) { return g == CB_HL ? 3 : 1; }

int cb_import_find(int g, cb_source *const *src, int nsrc)
{
    static const char *const TELL[CB_NGAMES] = {NULL, "setup/CIsland.exe", "SETUP/goose2.exe", "setup/ssoldier.exe"};
    int got = 0;
    for (int i = 0; i < NKNOWN; i++) {
        cb_source *in;
        const struct known *k = &KNOWN[i];
        if (k->game != g || !k->required || (TELL[g] && strcmp(k->path, TELL[g]))) continue;
        if (locate_any(src, nsrc, k, &in)) got |= 1 << (k->disc - 1);
    }
    return got;
}

/* --- copying ------------------------------------------------------------------------------------------------- */

static u32 crc32_add(u32 crc, const u8 *p, size_t n)
{
    static u32 T[256];
    if (!T[1])
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            T[i] = c;
        }
    crc = ~crc;
    while (n--) crc = T[(crc ^ *p++) & 255] ^ (crc >> 8);
    return ~crc;
}

void cb_import_path(int g, const wchar_t *games, wchar_t *out, size_t n)
{
    size_t k = wcslen(games);
    put(out, n, L"%ls%ls%ls", games, k && games[k - 1] == L'\\' ? L"" : L"\\", CB_GAME_DIR[g]);
}

static void dest_path(const wchar_t *dir, const char *rel, wchar_t *out)
{
    put(out, CB_PATH, L"%ls\\%hs", dir, rel);
    for (wchar_t *c = out + wcslen(dir); *c; c++) if (*c == L'/') *c = L'\\';
}

/* the folders above PATH, from FROM characters in */
static void make_dirs(wchar_t *path, size_t from)
{
    for (wchar_t *c = path + from; *c; c++)
        if (*c == L'\\') { *c = 0; CreateDirectoryW(path, NULL); *c = L'\\'; }
}

/* the empty folders PATH was in, up to (not with) the one LEN characters long */
static void drop_dirs(const wchar_t *path, size_t len)
{
    wchar_t p[CB_PATH], *c;
    put(p, CB_PATH, L"%ls", path);
    while ((c = wcsrchr(p, L'\\')) != NULL && (size_t)(c - p) > len) { *c = 0; if (!RemoveDirectoryW(p)) break; }
}

#define CHUNK (1u << 20)

int cb_import_run(int g, cb_source *const *src, int nsrc, const wchar_t *games, cb_progress pf, cb_need_disc nd,
                  void *ctx, cb_report *r)
{
    struct job { const struct known *k; cb_source *s; const sfile *f; u32 crc; int skip; } *job = calloc(NKNOWN, sizeof *job);
    cb_source *extra = NULL;
    int extra_disc = 0, found;
    wchar_t full[CB_PATH], dir[CB_PATH], to[CB_PATH], tmp[CB_PATH], mark[CB_PATH];
    u8 *buf = malloc(CHUNK);
    int n = 0, rc = -1, done = 0;
    u64 total = 0, at = 0;
    memset(r, 0, sizeof *r);
    if (!job || !buf) { put(r->error, 512, L"Not enough memory."); goto out; }
    if (cb_import_have(g, games)) { put(r->error, 512, L"%ls is already imported.", CB_GAME_NAME[g]); goto out; }

    found = cb_import_find(g, src, nsrc);
    if (!found) { put(r->error, 512, L"The game isn't there."); goto out; }
    for (int later = 0; later < 2; later++)             /* what's here first, then what is on a disc to ask for */
    for (int i = 0; i < NKNOWN; i++) {
        int missing = !(found >> (KNOWN[i].disc - 1) & 1);
        if (KNOWN[i].game != g || missing != later) continue;
        job[n].k = &KNOWN[i];
        job[n].f = NULL;
        if (missing && nd) { total += KNOWN[i].size; n++; continue; }
        job[n].f = locate_any(src, nsrc, &KNOWN[i], &job[n].s);
        if (!job[n].f) {
            if (!KNOWN[i].required) continue;
            put(r->error, 512, L"This copy of the game is incomplete: %hs is missing.", KNOWN[i].path);
            goto out;
        }
        total += job[n++].f->size;
    }

    if (!GetFullPathNameW(games, CB_PATH, full, NULL) || wcslen(full) > 180) {
        put(r->error, 512, L"The Games folder's path is too long.");
        goto out;
    }
    cb_import_path(g, full, dir, CB_PATH);
    size_t ld = wcslen(dir);
    for (int i = 0; i < nsrc; i++)                      /* never copy a file over itself */
        if (src[i]->img == INVALID_HANDLE_VALUE && !_wcsnicmp(dir, src[i]->root, wcslen(src[i]->root))) {
            for (int j = 0; j < n; j++) {
                if (!job[j].f || job[j].s != src[i]) continue;
                put(tmp, CB_PATH, L"%ls%ls", src[i]->root, job[j].f->path);
                for (wchar_t *c = tmp; *c; c++) if (*c == L'/') *c = L'\\';
                dest_path(dir, job[j].k->path, to);
                if (!_wcsicmp(tmp, to)) { put(r->error, 512, L"That is the Games folder itself. Choose your own copy of the game."); goto out; }
            }
        }
    put(tmp, CB_PATH, L"%ls\\", dir);
    make_dirs(tmp, 3);
    if (GetFileAttributesW(dir) == INVALID_FILE_ATTRIBUTES) { put(r->error, 512, L"Can't make the folder %ls.", dir); goto out; }
    ULARGE_INTEGER room;
    if (GetDiskFreeSpaceExW(dir, &room, NULL, NULL) && room.QuadPart < total + (16u << 20)) {
        put(r->error, 512, L"There isn't enough room on the drive: the game needs %llu MB, and %llu MB are free.",
            (total >> 20) + 16, room.QuadPart >> 20);
        goto undo;
    }
    put(mark, CB_PATH, L"%ls\\" MARKER, dir);
    DeleteFileW(mark);                                  /* left from a broken import */

    for (; done < n; done++) {
        const struct known *k = job[done].k;
        reader rd;
        u64 left;
        for (int again = 0; !job[done].f;) {            /* on another disc */
            if (extra_disc == k->disc) {
                job[done].f = locate(extra, k);
                job[done].s = extra;
                if (job[done].f || !k->required) break;
                put(r->error, 512, L"This copy of the game is incomplete: %hs is missing.", k->path);
                goto undo;
            }
            cb_source_close(extra);
            extra = nd(ctx, k->disc, again++);
            if (!extra) { put(r->error, 512, L"Cancelled."); rc = 1; goto undo; }
            if (cb_import_find(g, &extra, 1) >> (k->disc - 1) & 1) extra_disc = k->disc;
        }
        if (!job[done].f) { job[done].skip = 1; at += k->size; continue; }
        left = job[done].f->size;
        dest_path(dir, k->path, to);
        make_dirs(to, ld + 1);
        put(tmp, CB_PATH, L"%ls.part", to);
        if (rd_open(&rd, job[done].s, job[done].f)) {
            put(r->error, 512, L"Can't open %ls.", job[done].f->path);
            drop_dirs(to, ld);
            goto undo;
        }
        HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (h == INVALID_HANDLE_VALUE) put(r->error, 512, L"Can't write %ls.", tmp);
        while (left && !r->error[0]) {
            u32 m = left < CHUNK ? (u32)left : CHUNK;
            DWORD w = 0;
            if (pf && pf(ctx, at, total, k->path)) { put(r->error, 512, L"Cancelled."); rc = 1; }
            else if (rd_read(&rd, buf, m)) put(r->error, 512, L"%ls can't be read. The disc or the file may be damaged.", job[done].f->path);
            else if (!WriteFile(h, buf, m, &w, NULL) || w != m) put(r->error, 512, L"Can't write %ls. The drive may be full.", to);
            else { job[done].crc = crc32_add(job[done].crc, buf, m); left -= m; at += m; }
        }
        rd_close(&rd);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        if (!r->error[0] && !MoveFileExW(tmp, to, MOVEFILE_REPLACE_EXISTING)) put(r->error, 512, L"Can't write %ls.", to);
        if (r->error[0]) { DeleteFileW(tmp); drop_dirs(to, ld); goto undo; }
        if (job[done].crc != k->crc || job[done].f->size != k->size) {
            r->ndiffer++;
            size_t l = wcslen(r->note);
            put(r->note + l, 1024 - l, L"%hs\n", k->path);
        }
    }
    if (pf) pf(ctx, total, total, "");

    FILE *m = _wfopen(mark, L"wb");                     /* what was copied; remove deletes just this */
    if (!m) { put(r->error, 512, L"Can't write %ls.", mark); goto undo; }
    fprintf(m, "ChaosBumps Engine: files imported for this game (size, CRC-32, name)\r\n");
    for (int i = 0; i < n; i++)
        if (!job[i].skip) r->nfiles++, r->bytes += job[i].f->size, fprintf(m, "%llu %08X %s%s\r\n", job[i].f->size, job[i].crc, job[i].k->path,
                job[i].crc != job[i].k->crc || job[i].f->size != job[i].k->size ? " *differs" : "");
    int werr = ferror(m);
    if (fclose(m) || werr) { DeleteFileW(mark); put(r->error, 512, L"Can't write %ls. The drive may be full.", mark); goto undo; }
    rc = 0;
    goto out;
undo:
    for (int i = 0; i < done; i++) {
        if (job[i].skip) continue;
        dest_path(dir, job[i].k->path, to);
        DeleteFileW(to);
        drop_dirs(to, ld);
    }
    RemoveDirectoryW(dir);                              /* only if it's empty */
out:
    cb_source_close(extra);
    free(job);
    free(buf);
    return rc;
}

/* --- the Games folder ---------------------------------------------------------------------------------------- */

/* each known file the marker lists: returns how many FN said yes to, or -1 without a marker */
static int each_imported(int g, const wchar_t *dir, int (*fn)(const wchar_t *path, u64 size, size_t ld))
{
    wchar_t p[CB_PATH];
    char line[512], name[400];
    put(p, CB_PATH, L"%ls\\" MARKER, dir);
    FILE *f = _wfopen(p, L"rb");
    if (!f) return -1;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        u64 size;
        u32 crc;
        if (sscanf(line, "%llu %x %399s", &size, &crc, name) != 3) continue;
        for (int i = 0; i < NKNOWN; i++)                /* only names of ours: the file can't point elsewhere */
            if (KNOWN[i].game == g && !strcmp(KNOWN[i].path, name)) {
                dest_path(dir, name, p);
                if (fn(p, size, wcslen(dir))) n++;
                break;
            }
    }
    fclose(f);
    return n;
}

static int is_listed(const wchar_t *p, u64 size, size_t ld) { (void)p; (void)size; (void)ld; return 1; }

static int is_whole(const wchar_t *p, u64 size, size_t ld)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    (void)ld;
    return GetFileAttributesExW(p, GetFileExInfoStandard, &a) && (((u64)a.nFileSizeHigh << 32) | a.nFileSizeLow) == size;
}

static int cant_delete(const wchar_t *p, u64 size, size_t ld)
{
    (void)size;
    if (!DeleteFileW(p) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND) return 1;
    drop_dirs(p, ld);
    return 0;
}

int cb_import_have(int g, const wchar_t *games)
{
    wchar_t dir[CB_PATH];
    cb_import_path(g, games, dir, CB_PATH);
    int n = each_imported(g, dir, is_listed);
    return n > 0 && each_imported(g, dir, is_whole) == n;
}

int cb_import_remove(int g, const wchar_t *games, cb_report *r)
{
    wchar_t dir[CB_PATH], p[CB_PATH];
    memset(r, 0, sizeof *r);
    cb_import_path(g, games, dir, CB_PATH);
    int n = each_imported(g, dir, cant_delete);
    if (n < 0) { put(r->error, 512, L"That game isn't imported."); return -1; }
    if (n) { put(r->error, 512, L"%d of its files can't be deleted. Is the game still running?", n); return -1; }
    put(p, CB_PATH, L"%ls\\" MARKER, dir);
    DeleteFileW(p);
    put(p, CB_PATH, L"%ls\\SETUP\\runlog.txt", dir);    /* Mutant's own log */
    if (g == CB_MU && DeleteFileW(p)) drop_dirs(p, wcslen(dir));
    put(p, CB_PATH, L"%ls\\" CB_ICON_FILE, dir);
    DeleteFileW(p);
    put(p, CB_PATH, L"%ls\\icon.png", dir);             /* a Linux desktop's */
    DeleteFileW(p);
    if (!RemoveDirectoryW(dir)) put(r->note, 1024, L"%ls was kept: it has files the import didn't put there.\n", dir);
    return 0;
}

int cb_import_defaults(int g, const wchar_t *settings)
{
    wchar_t p[CB_PATH];
    char line[256];
    size_t k = wcslen(settings);
    put(p, CB_PATH, L"%ls%ls%ls\\settings.ini", settings, k && settings[k - 1] == L'\\' ? L"" : L"\\", CB_GAME_DIR[g]);
    make_dirs(p, 3);
    int nl = 1;
    FILE *f = _wfopen(p, L"r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (!_strnicmp(line, "fullscreen=", 11)) { fclose(f); return 0; }
            nl = line[strlen(line) - 1] == '\n';
        }
        fclose(f);
    }
    f = _wfopen(p, L"a");
    if (!f) return -1;
    fprintf(f, "%sfullscreen=1\n", nl ? "" : "\n");
    return fclose(f);
}
