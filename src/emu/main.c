/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* chaosisland, mutant and smallsoldiers on macOS and Linux: run the corresponding Windows host,
 * on the processor in cpu.c.  Which one: by this program's own name.  Their options are passed on, with file names as this
 * machine has them; ours start with --emu-:
 *   --emu-host FILE   the .exe to run       --emu-trace   log every Windows function called
 *   --emu-log FILE    our messages go there too */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "emu.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <ucontext.h>
#endif

u32 g_base;
char g_guest_exe[1024], g_command[8192];
int g_trace;
static FILE *g_log;
static u32 g_tls_at, g_tls_n, g_tls_zero;               /* the host's compiler thread-local storage */

void say(const char *fmt, ...)
{
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    for (int k = 0; k < 2; k++) {
        FILE *f = k ? g_log : stderr;
        va_list v;
        if (!f) continue;
        pthread_mutex_lock(&m);
        va_start(v, fmt); vfprintf(f, fmt, v); va_end(v);
        fputc('\n', f);
        fflush(f);
        pthread_mutex_unlock(&m);
    }
}

void emu_fatal(CPU *c, const char *fmt, ...)
{
    char b[512], r[256] = "";
    va_list v;
    va_start(v, fmt); vsnprintf(b, sizeof b, fmt, v); va_end(v);
    if (c) {
        snprintf(r, sizeof r, " at %08X (eax %08X ecx %08X edx %08X ebx %08X esp %08X ebp %08X esi %08X edi %08X)", c->eip, c->r[0], c->r[1], c->r[2], c->r[3], c->r[4], c->r[5], c->r[6], c->r[7]);
    }
    say("stopped: %s%s", b, r);
    if (c && mem_ok(c->r[ESP], 64)) { u32 *s = GP(c->r[ESP]); say("stack: %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X", s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7], s[8], s[9], s[10], s[11]); }
    _exit(3);
}

/* a page the program never asked for: zeros, and a note of it */
static void on_fault(int sig, siginfo_t *i, void *ctx)
{
    u8 *p = i->si_addr;
    u32 in = 0;
#if defined __linux__ && defined __x86_64__
    static const int R[] = {REG_RSI, REG_RBX, REG_R14, REG_R15, REG_R12, REG_R13, REG_RBP};    /* a handler's second argument */
    for (size_t k = 0; k < sizeof R / sizeof *R && !in; k++) in = cpu_where((void *)((ucontext_t *)ctx)->uc_mcontext.gregs[R[k]]);
#else
    (void)ctx;
#endif
    static int said;
    if (g_mem && p >= g_mem && p < g_mem + (1ull << 32) + (1 << 16)) {
        u32 at = (u32)(p - g_mem);
        if (mem_written(at)) return;                    /* code being changed */
        if (said++ < 20) say("memory never asked for: %08X by %08X (thread %04X, last call from %08X)", at, in, g_me ? g_me->tid : 0, g_me ? g_me->cpu.eip : 0);
        u64 page = (u64)sysconf(_SC_PAGESIZE);
        if (!mprotect(g_mem + (at & ~(page - 1)), page, PROT_READ | PROT_WRITE)) return;
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

/* --- the .exe -------------------------------------------------------------------------------------------------------------------- */

static u32 load(const char *path)                       /* its entry point */
{
    FILE *f = fopen(path, "rb");
    if (!f) { say("can't open %s", path); _exit(2); }
    fseek(f, 0, SEEK_END);
    size_t n = (size_t)ftell(f);
    rewind(f);
    u8 *d = malloc(n + 64);
    if (!d || fread(d, 1, n, f) != n || n < 1024 || d[0] != 'M') { say("%s isn't a program", path); _exit(2); }
    fclose(f);
#define L32(o) (*(u32_u *)(d + (o)))
#define L16(o) (*(u16_u *)(d + (o)))
    u32 pe = L32(60), opt = pe + 24, size = L32(opt + 56), heads = L32(opt + 60), sec = opt + L16(pe + 20);
    if (pe > n - 512 || L32(pe) != 0x4550 || L16(opt) != 0x10B) { say("%s isn't a 32-bit Windows program", path); _exit(2); }
    g_base = L32(opt + 28);
    mem_map(g_base, size, 1);
    memcpy(GP(g_base), d, heads);
    for (u32 k = 0; k < L16(pe + 6); k++) {
        u32 s = sec + 40 * k, raw = L32(s + 16), at = L32(s + 20), vs = L32(s + 8);
        if (raw > vs) raw = vs;
        if (raw && at + raw <= n) memcpy(GP(g_base + L32(s + 12)), d + at, raw);
    }
    u32 imp = L32(opt + 104), tls = L32(opt + 168), entry = g_base + L32(opt + 16);
    for (u32 i = g_base + imp; imp && G32(i + 12); i += 20) {
        const char *dll = GP(g_base + G32(i + 12));
        u32 names = g_base + (G32(i) ? G32(i) : G32(i + 16)), to = g_base + G32(i + 16);
        for (; G32(names); names += 4, to += 4) {
            const char *name = G32(names) >> 31 ? "by number" : GP(g_base + G32(names) + 2);
            u32 at = api_find(dll, name);
            if (!at) { say("%s needs %s from %s, which isn't done", path, name, dll); _exit(2); }
            G32(to) = at;
        }
    }
    if (tls) {                                          /* IMAGE_TLS_DIRECTORY: start, end, index, callbacks, zeros */
        u32 t = g_base + tls;
        g_tls_at = G32(t); g_tls_n = G32(t + 4) - g_tls_at; g_tls_zero = G32(t + 16);
        G32(G32(t + 8)) = 0;
    }
    free(d);
    return entry;
}

void thread_tls(thr *t)
{
    if (!g_tls_n && !g_tls_zero) return;
    u32 p = mem_map(0, g_tls_n + g_tls_zero + 16, 1);
    memcpy(GP(p), GP(g_tls_at), g_tls_n);
    G32(t->teb + 0x1000) = p;
}

static u32 res_in(u32 root, u32 dir, u32 key)           /* a folder's entry: by number, or by name ("#12" is a number too) */
{
    u32 named = G16(dir + 12), n = named + G16(dir + 14), e = dir + 16;
    const char *s = key >> 16 ? GP(key) : NULL;
    if (s && s[0] == '#') { key = (u32)atoi(s + 1); s = NULL; }
    for (u32 k = 0; k < n; k++, e += 8) {
        u32 id = G32(e);
        if (!key) return e;
        if (!s) { if (!(id >> 31) && id == key) return e; continue; }
        if (!(id >> 31)) continue;
        const u16_u *w = GP(root + (id & 0x7FFFFFFF));
        u32 j = 0, len = w[0];
        if (len != strlen(s)) continue;
        while (j < len && SDL_toupper(w[j + 1]) == SDL_toupper((u8)s[j])) j++;
        if (j == len) return e;
    }
    return 0;
}

u32 find_resource(u32 mod, u32 type, u32 name)
{
    u32 pe = mod + G32(mod + 60), rva = G32(pe + 24 + 112), root = mod + rva, e;
    if (G16(mod) != 0x5A4D || !rva) return 0;
    if (!(e = res_in(root, root, type)) || !(e = res_in(root, root + (G32(e + 4) & 0x7FFFFFFF), name)) || !(e = res_in(root, root + (G32(e + 4) & 0x7FFFFFFF), 0))) return 0;
    return root + G32(e + 4);
}

/* --- options -------------------------------------------------------------------------------------------------------------------------- */

static void add_arg(const char *s)                      /* quoted as Windows programs take it apart */
{
    size_t n = strlen(g_command);
    if (n + 2 * strlen(s) + 4 >= sizeof g_command) return;
    if (n) g_command[n++] = ' ';
    g_command[n++] = '"';
    size_t slashes = 0;
    for (; *s; s++) {
        if (*s == '\\') slashes++;
        else { if (*s == '"') { for (; slashes + 1; slashes--) g_command[n++] = '\\'; } slashes = 0; }
        g_command[n++] = *s;
    }
    for (; slashes; slashes--) g_command[n++] = '\\';
    g_command[n++] = '"';
    g_command[n] = 0;
}

static void pass(const char *s)                         /* /a/b or 5000:/a/b: as the program knows it */
{
    char g[4200];
    const char *p = s;
    while (*p >= '0' && *p <= '9') p++;
    p = p > s && p[0] == ':' && p[1] == '/' ? p + 1 : s;
    if (*p != '/') { add_arg(s); return; }
    snprintf(g, sizeof g, "%.*s", (int)(p - s), s);
    to_guest(p, g + (p - s), sizeof g - (size_t)(p - s));
    add_arg(g);
}

static int find_host(const char *name, char *out, size_t n)
{
    static const char *const WHERE[] = {"", "../Resources/", "../lib/", "../share/chaosbumps-engine/"};
    const char *base = SDL_GetBasePath();
    for (size_t k = 0; base && k < sizeof WHERE / sizeof *WHERE; k++) {
        struct stat st;
        snprintf(out, n, "%s%s%s", base, WHERE[k], name);
        if (!stat(out, &st)) return 1;
    }
    return 0;
}

/* --- the first thread: SDL ---------------------------------------------------------------------------------------------------------------- */

static u32 g_quit_event;
static volatile u32 g_code;

typedef struct { void (*f)(void *); void *arg; } job;
static void SDLCALL do_job(void *p) { job *j = p; j->f(j->arg); }
void on_main(void (*f)(void *), void *arg)
{
    job j = {f, arg};
    gil_unlock();
    SDL_RunOnMainThread(do_job, &j, true);
    gil_lock();
}

void emu_quit(u32 code)
{
    g_code = code;
    if (SDL_IsMainThread()) _exit((int)code);
    SDL_Event e = {.type = g_quit_event};
    SDL_PushEvent(&e);
    for (;;) sleep(1000);                               /* with the lock: the program stands still */
}

int main(int argc, char **argv)
{
    char host[4096] = "", log[4096] = "";
    const char *me = strrchr(argv[0], '/');
    const char *program = me ? me + 1 : argv[0];
    const char *name = strstr(program, "mutant") ? "muhost.exe" :
                       strstr(program, "smallsoldiers") ? "sshost.exe" : "cihost.exe";
    mem_init();
    files_init();
    struct sigaction sa = {.sa_sigaction = on_fault, .sa_flags = SA_SIGINFO};
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    for (int k = 1; k < argc; k++) {
        if (!strcmp(argv[k], "--emu-trace")) g_trace = 1;
        else if (!strcmp(argv[k], "--emu-host") && k + 1 < argc) snprintf(host, sizeof host, "%s", argv[++k]);
        else if (!strcmp(argv[k], "--emu-log") && k + 1 < argc) snprintf(log, sizeof log, "%s", argv[++k]);
    }
    if (*log) g_log = fopen(log, "w");
    if (!*host && !find_host(name, host, sizeof host)) { say("%s isn't here", name); return 2; }
    char *full = realpath(host, NULL);
    if (!full) { say("can't find %s", host); return 2; }
    to_guest(full, g_guest_exe, sizeof g_guest_exe);
    add_arg(g_guest_exe);
    for (int k = 1; k < argc; k++) {
        if (!strncmp(argv[k], "--emu-", 6)) { k += strcmp(argv[k], "--emu-trace") != 0; continue; }
        pass(argv[k]);
    }

    SDL_SetHint(SDL_HINT_APP_ID, name[0] == 'm' ? "chaosbumps-mutant" :
                                 name[0] == 's' ? "chaosbumps-smallsoldiers" : "chaosbumps-chaosisland");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) { say("no display: %s", SDL_GetError()); return 2; }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {           /* the games' clocks run on the sound: play it to nobody */
        say("no sound: %s", SDL_GetError());
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
        SDL_InitSubSystem(SDL_INIT_AUDIO);
    }
    SDL_InitSubSystem(SDL_INIT_JOYSTICK);
    g_frame_event = SDL_RegisterEvents(2);
    g_quit_event = g_frame_event + 1;

    u32 entry = load(full);
    thread_run(thread_new(entry, 0));
    for (;;) {
        SDL_Event e;
        if (!SDL_WaitEvent(&e)) continue;
        if (e.type == g_quit_event) _exit((int)g_code);  /* not SDL_Quit: other threads are still using it */
        if (e.type == g_frame_event || e.type == SDL_EVENT_WINDOW_EXPOSED) user_render();
        else { user_event(&e); if (e.type == SDL_EVENT_WINDOW_RESIZED || e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) user_render(); }
    }
}
