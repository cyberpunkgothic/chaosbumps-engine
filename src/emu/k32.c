/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The rest of kernel32: modules and resources, text conversion, time, and what the compilers' start-up code asks. */
#include "emu.h"

#include <ctype.h>
#include <time.h>
#include <wctype.h>

/* --- the list of functions ------------------------------------------------------------------------------------------------ */

static api *g_first_api, *g_api[1024];
static u32 g_napi;

void api_add(api *p)
{
    p->next = g_first_api; g_first_api = p;
    p->idx = g_napi;
    g_api[g_napi++] = p;
}

static int same(const char *a, const char *b) { while (*a && tolower((u8)*a) == tolower((u8)*b)) a++, b++; return !*a && !*b; }
static int dll_is(const char *asked, const char *dll)   /* "KERNEL32.dll" or "C:\...\kernel32" */
{
    const char *s = strrchr(asked, '\\');
    char b[64];
    snprintf(b, sizeof b, "%s", s ? s + 1 : asked);
    char *dot = strrchr(b, '.');
    if (dot && same(dot, ".dll")) *dot = 0;
    return same(b, dll);
}

static const char *const DLLS[] = {"kernel32", "user32", "gdi32", "winmm", "advapi32", "comctl32", "msvfw32", "avifil32"};
#define DLL_AT 0x6E000000u                              /* their module handles: nothing is there */
int api_dll(const char *name) { for (u32 k = 0; k < sizeof DLLS / sizeof *DLLS; k++) if (dll_is(name, DLLS[k])) return (int)k + 1; return 0; }

u32 api_find(const char *dll, const char *name)
{
    for (api *p = g_first_api; p; p = p->next) if (!strcmp(p->name, name) && dll_is(dll, p->dll)) return API_BASE + 16 * p->idx;
    return 0;
}

u32 api_call(CPU *c, u32 n, u32 *a, int *pop)
{
    if (n >= g_napi) emu_fatal(c, "call to nowhere");
    api *p = g_api[n];
    *pop = p->n < 0 ? 0 : p->n;
    p->calls++;
    if (g_trace) {
        char b[256];
        int k = snprintf(b, sizeof b, "%04X %s(", g_me->tid, p->name);
        for (int i = 0; i < p->n && i < 8; i++) k += snprintf(b + k, sizeof b - (size_t)k, "%s%X", i ? ", " : "", a[i]);
        u32 from = c->eip, r = p->fn(c, a);
        say("%s) = %X from %08X", b, r, from);
        return r;
    }
    return p->fn(c, a);
}

void put32(u32 at, u32 v) { if (at) G32(at) = v; }

/* --- modules ------------------------------------------------------------------------------------------------------------------ */

static u32 module_of(const char *name)
{
    if (!name) return g_base;
    if (!strncasecmp(name, "ddraw", 5) || !strncasecmp(name, "dsound", 6)) return DLL_AT;       /* there, but empty: our hosts have their own */
    int k = api_dll(name);
    return k ? DLL_AT + (u32)k * 0x10000 : 0;
}
static char *str16(u32 at, char *b, size_t n) { if (!at) return NULL; int k = utf16_to8(GP(at), len16(GP(at)), b, (int)n - 1); b[k < 0 ? 0 : k] = 0; return b; }

API(kernel32, GetModuleHandleA, 1) { u32 m = module_of(a[0] ? GP(a[0]) : NULL); if (!m) LAST_ERROR(126); return m; }
API(kernel32, GetModuleHandleW, 1) { char b[300]; u32 m = module_of(str16(a[0], b, sizeof b)); if (!m) LAST_ERROR(126); return m; }
API(kernel32, GetModuleHandleExW, 3) { char b[300]; u32 m = a[0] & 4 ? g_base : module_of(str16(a[1], b, sizeof b)); G32(a[2]) = m; if (!m) LAST_ERROR(126); return m != 0; }
API(kernel32, LoadLibraryA, 1) { u32 m = module_of(GP(a[0])); if (!m) { LAST_ERROR(126); if (g_trace) say("no %s", (char *)GP(a[0])); } return m; }
API(kernel32, LoadLibraryExW, 3) { char b[300]; u32 m = module_of(str16(a[0], b, sizeof b)); if (!m) LAST_ERROR(126); return m; }
NOTHING(kernel32, FreeLibrary, 1, 1)
API(kernel32, GetProcAddress, 2)
{
    u32 k = (a[0] - DLL_AT) / 0x10000, at = 0;
    char b[32];
    const char *name = a[1] >> 16 ? GP(a[1]) : (snprintf(b, sizeof b, "#%u", a[1]), b);
    if (a[0] > DLL_AT && k <= sizeof DLLS / sizeof *DLLS) at = api_find(DLLS[k - 1], name);
    if (!at) { LAST_ERROR(127); if (a[0] > DLL_AT && g_trace) say("no %s", name); }
    return at;
}
API(kernel32, GetModuleFileNameA, 3)
{
    u32 n = (u32)strlen(g_guest_exe);
    if (n >= a[2]) return 0;
    memcpy(GP(a[1]), g_guest_exe, n + 1);
    return n;
}
API(kernel32, GetModuleFileNameW, 3) { int n = utf8_to16(g_guest_exe, (int)strlen(g_guest_exe), GP(a[1]), (int)a[2] - 1); if (n < 0) return 0; G16(a[1] + 2 * (u32)n) = 0; return (u32)n; }

static u32 g_cmd_a, g_cmd_w;
API(kernel32, GetCommandLineA, 0) { if (!g_cmd_a) g_cmd_a = heap_dup(g_command, (u32)strlen(g_command) + 1); return g_cmd_a; }
API(kernel32, GetCommandLineW, 0)
{
    if (!g_cmd_w) { int n = (int)strlen(g_command); g_cmd_w = heap_alloc(2 * (u32)n + 2, 1); utf8_to16(g_command, n, GP(g_cmd_w), n); }
    return g_cmd_w;
}
API(kernel32, GetStartupInfoA, 1) { memset(GP(a[0]), 0, 68); G32(a[0]) = 68; return 0; }
API(kernel32, GetStartupInfoW, 1) { memset(GP(a[0]), 0, 68); G32(a[0]) = 68; return 0; }

API(kernel32, FindResourceA, 3)
{
    u32 r = find_resource(a[0] ? a[0] : g_base, a[2], a[1]);
    if (!r) LAST_ERROR(1814);
    return r;
}
API(kernel32, LoadResource, 2) { return a[1] ? (a[0] ? a[0] : g_base) + G32(a[1]) : 0; }
API(kernel32, SizeofResource, 2) { return a[1] ? G32(a[1] + 4) : 0; }
API(kernel32, LockResource, 1) { return a[0]; }
NOTHING(kernel32, FreeResource, 1, 0)

/* --- the environment ------------------------------------------------------------------------------------------------------------- */

extern char **environ;
static const char *env_get(const char *name)
{
    if (!strcmp(name, "APPDATA")) return NULL;          /* (the launcher always gives --settings) */
    return getenv(name);
}
API(kernel32, GetEnvironmentVariableA, 3)
{
    const char *v = env_get(GP(a[0]));
    if (!v) { LAST_ERROR(203); return 0; }
    u32 n = (u32)strlen(v);
    if (n + 1 > a[2]) return n + 1;
    memcpy(GP(a[1]), v, n + 1);
    return n;
}
NOTHING(kernel32, SetEnvironmentVariableA, 2, 1)
NOTHING(kernel32, SetEnvironmentVariableW, 2, 1)
static u32 env_block(int wide)
{
    size_t n = 2;
    for (char **e = environ; *e; e++) n += strlen(*e) + 1;
    u32 p = heap_alloc((u32)n * 2, 1), at = p;
    for (char **e = environ; *e; e++) {
        int k = (int)strlen(*e);
        if (wide) { k = utf8_to16(*e, k, GP(at), k); at += 2 * (u32)k + 2; } else { memcpy(GP(at), *e, (size_t)k); at += (u32)k + 1; }
    }
    return p;
}
API(kernel32, GetEnvironmentStrings, 0) { return env_block(0); }
API(kernel32, GetEnvironmentStringsW, 0) { return env_block(1); }
API(kernel32, FreeEnvironmentStringsA, 1) { heap_free(a[0]); return 1; }
API(kernel32, FreeEnvironmentStringsW, 1) { heap_free(a[0]); return 1; }

/* --- text --------------------------------------------------------------------------------------------------------------------------- */

NOTHING(kernel32, GetACP, 0, 1252)
NOTHING(kernel32, GetOEMCP, 0, 437)
NOTHING(kernel32, IsValidCodePage, 1, 1)
API(kernel32, GetCPInfo, 2) { memset(GP(a[1]), 0, 20); G32(a[1]) = 1; G8(a[1] + 4) = '?'; return 1; }
API(kernel32, MultiByteToWideChar, 6)
{
    int n = (int)a[3] < 0 ? (int)strlen(GP(a[2])) + 1 : (int)a[3];
    int r = utf8_to16(GP(a[2]), n, a[5] ? GP(a[4]) : NULL, (int)a[5]);
    if (r < 0) { LAST_ERROR(122); return 0; }
    return (u32)r;
}
API(kernel32, WideCharToMultiByte, 8)
{
    int n = (int)a[3] < 0 ? len16(GP(a[2])) + 1 : (int)a[3];
    put32(a[7], 0);
    int r = utf16_to8(GP(a[2]), n, a[5] ? GP(a[4]) : NULL, (int)a[5]);
    if (r < 0) { LAST_ERROR(122); return 0; }
    return (u32)r;
}

static u16 ctype1(u32 v)
{
    if (v < 0x80) {
        int k = (int)v;
        return (u16)((isupper(k) ? 1 : 0) | (islower(k) ? 2 : 0) | (isdigit(k) ? 4 : 0) | (isspace(k) ? 8 : 0) | (ispunct(k) ? 0x10 : 0) |
                     (iscntrl(k) ? 0x20 : 0) | (k == ' ' || k == 9 ? 0x40 : 0) | (isxdigit(k) ? 0x80 : 0) | (isalpha(k) ? 0x100 : 0) | 0x200);
    }
    if (v >= 0xC0 && v < 0x100 && v != 0xD7 && v != 0xF7) return v < 0xDF ? 0x301 : 0x302;
    return v < 0xA0 ? 0x220 : v == 0xA0 ? 0x248 : v < 0x100 ? 0x210 : 0x200;
}
API(kernel32, GetStringTypeW, 4)
{
    int n = (int)a[2] < 0 ? len16(GP(a[1])) + 1 : (int)a[2];
    for (int k = 0; k < n; k++) G16(a[3] + 2 * (u32)k) = a[0] == 1 ? ctype1(G16(a[1] + 2 * (u32)k)) : 0;
    return 1;
}
API(kernel32, GetStringTypeA, 5)
{
    int n = (int)a[3] < 0 ? (int)strlen(GP(a[2])) + 1 : (int)a[3];
    for (int k = 0; k < n; k++) G16(a[4] + 2 * (u32)k) = a[1] == 1 ? ctype1(G8(a[2] + (u32)k)) : 0;
    return 1;
}
static u32 fold(u32 v, u32 how)                         /* LCMAP_LOWERCASE 0x100, UPPERCASE 0x200 */
{
    if (how & 0x100 && ((v >= 'A' && v <= 'Z') || (v >= 0xC0 && v < 0xDF && v != 0xD7))) return v + 32;
    if (how & 0x200 && ((v >= 'a' && v <= 'z') || (v >= 0xE0 && v < 0xFF && v != 0xF7))) return v - 32;
    return v;
}
API(kernel32, LCMapStringW, 6)
{
    int n = (int)a[3] < 0 ? len16(GP(a[2])) + 1 : (int)a[3];
    if (!a[5]) return (u32)n;
    if ((int)a[5] < n) { LAST_ERROR(122); return 0; }
    for (int k = 0; k < n; k++) G16(a[4] + 2 * (u32)k) = (u16)fold(G16(a[2] + 2 * (u32)k), a[1]);
    return (u32)n;
}
API(kernel32, LCMapStringA, 6)
{
    int n = (int)a[3] < 0 ? (int)strlen(GP(a[2])) + 1 : (int)a[3];
    if (!a[5]) return (u32)n;
    if ((int)a[5] < n) { LAST_ERROR(122); return 0; }
    for (int k = 0; k < n; k++) G8(a[4] + (u32)k) = (u8)fold(G8(a[2] + (u32)k), a[1]);
    return (u32)n;
}
static u32 compare(const void *x, int nx, const void *y, int ny, int wide, u32 how)
{
    for (int k = 0;; k++) {
        if (k >= nx || k >= ny) return nx == ny ? 2 : nx < ny ? 1 : 3;
        u32 p = wide ? ((const u16_u *)x)[k] : ((const u8 *)x)[k], q = wide ? ((const u16_u *)y)[k] : ((const u8 *)y)[k];
        if (how & 1) { p = fold(p, 0x100); q = fold(q, 0x100); }
        if (p != q) return p < q ? 1 : 3;
    }
}
API(kernel32, CompareStringW, 6) { return compare(GP(a[2]), (int)a[3] < 0 ? len16(GP(a[2])) : (int)a[3], GP(a[4]), (int)a[5] < 0 ? len16(GP(a[4])) : (int)a[5], 1, a[1]); }
API(kernel32, CompareStringA, 6) { return compare(GP(a[2]), (int)a[3] < 0 ? (int)strlen(GP(a[2])) : (int)a[3], GP(a[4]), (int)a[5] < 0 ? (int)strlen(GP(a[4])) : (int)a[5], 0, a[1]); }
API(kernel32, lstrcmpiA, 2) { return (u32)strcasecmp(GP(a[0]), GP(a[1])); }
API(kernel32, lstrcpyA, 2) { memmove(GP(a[0]), GP(a[1]), strlen(GP(a[1])) + 1); return a[0]; }
API(kernel32, lstrcpynA, 3) { if ((int)a[2] <= 0) return a[0]; snprintf(GP(a[0]), a[2], "%s", (char *)GP(a[1])); return a[0]; }
API(kernel32, lstrlenA, 1) { return a[0] ? (u32)strlen(GP(a[0])) : 0; }
API(user32, CharNextA, 1) { return G8(a[0]) ? a[0] + 1 : a[0]; }

/* %s %c %d %i %u %x %X %ld %lu %lx %08x %-5d %.2s: what Windows' own printf knows */
static int print(char *out, const char *f, u32 args)
{
    int o = 0;
    for (; *f && o < 1023; f++) {
        if (*f != '%') { out[o++] = *f; continue; }
        char spec[24], *s = spec;
        *s++ = *f++;
        while (*f && strchr("-#0 +.123456789", *f) && s < spec + 16) *s++ = *f++;
        while (*f == 'l' || *f == 'h') f++;
        if (*f == '%') { out[o++] = '%'; continue; }
        if (!*f) break;
        *s++ = *f; *s = 0;
        u32 v = G32(args);
        args += 4;
        if (*f == 's') o += snprintf(out + o, (size_t)(1024 - o), spec, v ? (char *)GP(v) : "(null)");
        else o += snprintf(out + o, (size_t)(1024 - o), spec, v);
        if (o > 1023) o = 1023;
    }
    out[o] = 0;
    return o;
}
API(user32, wsprintfA, -1) { char b[1024]; int n = print(b, GP(a[1]), (u32)((u8 *)(a + 2) - g_mem)); memcpy(GP(a[0]), b, (size_t)n + 1); return (u32)n; }
API(user32, wvsprintfA, 3) { char b[1024]; int n = print(b, GP(a[1]), a[2]); memcpy(GP(a[0]), b, (size_t)n + 1); return (u32)n; }

/* --- time ---------------------------------------------------------------------------------------------------------------------------------- */

static u32 ms_now(void) { static i64 t0; i64 t = now_ns(); if (!t0) t0 = t - 3600ll * 1000000000; return (u32)((t - t0) / 1000000); }
API(kernel32, GetTickCount, 0) { return ms_now(); }
API(winmm, timeGetTime, 0) { return ms_now(); }
NOTHING(winmm, timeBeginPeriod, 1, 0)
NOTHING(winmm, timeEndPeriod, 1, 0)
API(winmm, timeGetDevCaps, 2) { G32(a[0]) = 1; G32(a[0] + 4) = 1000000; return 0; }
API(kernel32, QueryPerformanceCounter, 1) { u64 t = (u64)now_ns() / 100; G32(a[0]) = (u32)t; G32(a[0] + 4) = (u32)(t >> 32); return 1; }
API(kernel32, QueryPerformanceFrequency, 1) { G32(a[0]) = 10000000; G32(a[0] + 4) = 0; return 1; }

/* --- errors and the rest --------------------------------------------------------------------------------------------------------------------- */

API(kernel32, GetLastError, 0) { return G32(g_me->teb + 0x34); }
API(kernel32, SetLastError, 1) { LAST_ERROR(a[0]); return 0; }
NOTHING(kernel32, SetErrorMode, 1, 0)
API(kernel32, ExitProcess, 1) { emu_quit(a[0]); }
API(kernel32, TerminateProcess, 2) { emu_quit(a[1]); }
NOTHING(kernel32, SetUnhandledExceptionFilter, 1, 0)
API(kernel32, UnhandledExceptionFilter, 1) { emu_fatal(c, "unhandled exception %08X", G32(G32(a[0]))); }
NOTHING(kernel32, AddVectoredExceptionHandler, 2, 1)
API(kernel32, RaiseException, 4) { if (a[0] == 0x406D1388) return 0; emu_fatal(c, "exception %08X raised", a[0]); }
API(kernel32, RtlUnwind, 4) { if (a[0]) G32(g_me->teb) = a[0]; return a[3]; }   /* for longjmp: the handlers between are let go */
NOTHING(kernel32, IsDebuggerPresent, 0, 0)
API(kernel32, IsProcessorFeaturePresent, 1) { return a[0] == 6 || a[0] == 8 || a[0] == 10; }    /* SSE, RDTSC, SSE2 */
API(kernel32, OutputDebugStringA, 1) { if (g_trace) say("debug: %s", (char *)GP(a[0])); return 0; }
NOTHING(kernel32, GetVersion, 0, 0x0A280105)            /* XP: 5.1, build 2600 */
API(kernel32, GetVersionExA, 1) { u32 *p = GP(a[0]); p[1] = 5; p[2] = 1; p[3] = 2600; p[4] = 2; G8(a[0] + 20) = 0; return 1; }
API(kernel32, GetSystemInfo, 1)
{
    static const u32 I[9] = {0, 4096, 0x10000, 0x7FFEFFFF, 1, 1, 586, 0x10000, 0x0304};
    memcpy(GP(a[0]), I, 36);
    return 0;
}
API(kernel32, EncodePointer, 1) { return a[0]; }
API(kernel32, DecodePointer, 1) { return a[0]; }
API(kernel32, InitializeSListHead, 1) { G32(a[0]) = 0; G32(a[0] + 4) = 0; return 0; }
API(kernel32, InterlockedFlushSList, 1) { u32 v = G32(a[0]); G32(a[0]) = 0; return v; }
API(kernel32, InterlockedExchange, 2) { u32 v = G32(a[0]); G32(a[0]) = a[1]; return v; }
API(kernel32, InterlockedIncrement, 1) { return ++G32(a[0]); }
API(kernel32, InterlockedDecrement, 1) { return --G32(a[0]); }
API(kernel32, CreatePipe, 4) { say("recording isn't done here"); return 0; }
NOTHING(kernel32, CreateProcessA, 10, 0)

/* there is no console */
NOTHING(kernel32, GetConsoleMode, 2, 0)
NOTHING(kernel32, SetConsoleMode, 2, 0)
NOTHING(kernel32, GetConsoleOutputCP, 0, 0)
NOTHING(kernel32, SetConsoleCtrlHandler, 2, 1)
NOTHING(kernel32, ReadConsoleW, 5, 0)
NOTHING(kernel32, WriteConsoleW, 5, 0)
NOTHING(kernel32, WriteConsoleA, 5, 0)
NOTHING(kernel32, PeekConsoleInputA, 4, 0)
NOTHING(kernel32, ReadConsoleInputA, 4, 0)

/* the games' registry is cihost.c's and muhost.c's own; Windows' is empty */
NOTHING(advapi32, RegOpenKeyExA, 5, 2)
NOTHING(advapi32, RegCreateKeyA, 3, 5)
NOTHING(advapi32, RegQueryValueExA, 6, 2)
NOTHING(advapi32, RegSetValueExA, 5, 5)
NOTHING(advapi32, RegCloseKey, 1, 0)

/* Video for Windows: Mutant can play .AVI files but comes with none, and falls back by itself */
NOTHING(comctl32, InitCommonControls, 0, 0)
static api a_cc17 = {"comctl32", "#17", NULL, 0, NULL, 0, 0};
static u32 cc17(CPU *c, u32 *a) { (void)c; (void)a; return 0; }
static void __attribute__((constructor)) r_cc17(void) { a_cc17.fn = cc17; api_add(&a_cc17); }
NOTHING(msvfw32, MCIWndRegisterClass, -1, 1)
NOTHING(msvfw32, ICOpen, 3, 0)
NOTHING(msvfw32, ICClose, 1, 0)
NOTHING(msvfw32, ICDecompress, -1, 0xFFFFFFFF)
NOTHING(msvfw32, ICSendMessage, 4, 0)
NOTHING(avifil32, AVIFileInit, 0, 0)
NOTHING(avifil32, AVIFileExit, 0, 0)
NOTHING(avifil32, AVIFileOpenA, 4, 0x80044065)
NOTHING(avifil32, AVIFileRelease, 1, 0)
NOTHING(avifil32, AVIFileGetStream, 4, 0x80044065)
NOTHING(avifil32, AVIStreamFindSample, 3, 0xFFFFFFFF)
NOTHING(avifil32, AVIStreamInfoA, 3, 0x80044065)
NOTHING(avifil32, AVIStreamRead, 7, 0x80044065)
NOTHING(avifil32, AVIStreamReadFormat, 4, 0x80044065)
NOTHING(avifil32, AVIStreamRelease, 1, 0)
NOTHING(avifil32, AVIStreamSampleToTime, 2, 0xFFFFFFFF)
NOTHING(avifil32, AVIStreamTimeToSample, 2, 0xFFFFFFFF)
