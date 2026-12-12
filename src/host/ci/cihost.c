/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The Chaos Island host (step 6): runs the original CIsland.exe (The Lost World: Chaos Island, 1997) in this
 * 32-bit process, the way OpenRCT2 started out.  Notes and findings: doc/chaosisland.md.
 *
 * - CIsland.exe has no relocations, so it must sit at 0x400000.  Windows maps code-page tables there during
 *   start-up (LoadLibraryEx put the exe elsewhere), so this host is linked at 0x200000 with an empty section
 *   over 0x400000 and copies the exe in itself (map_game).  The resource calls (LoadIcon, LoadString,
 *   LoadAccelerators with hInstance 0x400000) work on that copy as they are.
 * - Every import is bound by us through a small stub that logs the function's first call (all calls with
 *   --trace) and then jumps to the real function or to ours.
 * - Ours so far: the registry (an in-memory key with the values the game reads), smackw32.dll (stubs: no
 *   videos yet), DirectDraw (ci_ddraw.c: scaled into the game's window, which RegisterClass / GetCursorPos
 *   wrap for the mouse), DirectSoundCreate (fails for now: the game carries on without sound), GetModuleHandle /
 *   GetModuleFileName (the game's own module), GetCommandLine, and MessageBox (logged; shown only with
 *   --msgbox, so test runs never block).  The real DirectX is never used (user's decision: the game's own
 *   640 x 480 mode switch is not wanted).
 *
 *   cihost.exe [--msgbox] [--trace] [--shot MS:FILE ...] [DATADIR] [-- GAME ARGS]
 *
 * DATADIR holds setup\CIsland.exe and data\disk1.cfs, disk2.cfs (default .tmp\work\ci); the log goes to the
 * console and to cihost.log beside cihost.exe. */
#include "ci.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *g_log;
static DWORD g_t0;
static CRITICAL_SECTION g_lock;
static char g_dir[MAX_PATH], g_exe[MAX_PATH], g_cmd[2048];
static HMODULE g_mod;
static int g_msgbox;
int g_trace;

void lg(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof buf - 1, fmt, ap);
    buf[sizeof buf - 1] = 0;
    va_end(ap);
    EnterCriticalSection(&g_lock);
    DWORD t = GetTickCount() - g_t0;
    printf("%7lu ms  %s\n", (unsigned long)t, buf);
    fflush(stdout);
    if (g_log) { fprintf(g_log, "%7lu ms  %s\n", (unsigned long)t, buf); fflush(g_log); }
    LeaveCriticalSection(&g_lock);
}

/* --- import stubs ---------------------------------------------------------------------------------------- */

typedef struct imp { char dll[32], name[64]; void *real; volatile LONG calls; } imp;
static imp g_imp[512];
static int g_nimp;
static unsigned char *g_stubs;

/* called by every stub (pushad; push imp; call): the registers as pushad left them, then the return address
 * and the first arguments of the call */
static void __cdecl on_call(imp *ip, DWORD edi, DWORD esi, DWORD ebp, DWORD esp_, DWORD ebx, DWORD edx, DWORD ecx,
                            DWORD eax, DWORD ret, DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    UNUSED(edi); UNUSED(esi); UNUSED(ebp); UNUSED(esp_); UNUSED(ebx); UNUSED(edx); UNUSED(ecx); UNUSED(eax);
    LONG n = InterlockedIncrement(&ip->calls);
    if (n == 1 || g_trace)
        lg("%s %s!%s from %08lX (%08lX %08lX %08lX %08lX)", n == 1 ? "first" : "call", ip->dll, ip->name,
           (unsigned long)ret, (unsigned long)a1, (unsigned long)a2, (unsigned long)a3, (unsigned long)a4);
}

static void *make_stub(imp *ip)
{
    unsigned char *p = g_stubs + 32 * (ip - g_imp);
    DWORD rel = (DWORD)(UINT_PTR)on_call - (DWORD)(UINT_PTR)(p + 11);
    void **real = &ip->real;
    p[0] = 0x60;                                    /* pushad */
    p[1] = 0x68; memcpy(p + 2, &ip, 4);             /* push imp */
    p[6] = 0xE8; memcpy(p + 7, &rel, 4);            /* call on_call */
    p[11] = 0x83; p[12] = 0xC4; p[13] = 0x04;       /* add esp, 4 */
    p[14] = 0x61;                                   /* popad */
    p[15] = 0xFF; p[16] = 0x25; memcpy(p + 17, &real, 4);   /* jmp [imp->real] */
    return p;
}

static void WINAPI unresolved(void)
{
    lg("FATAL: the game called an import that could not be found (see 'unresolved' above)");
    ExitProcess(3);
}

/* --- ours: the module, the command line, message boxes ----------------------------------------------------- */

static HMODULE WINAPI my_GetModuleHandleA(LPCSTR name)
{
    if (!name) return g_mod;
    return GetModuleHandleA(name);
}

static DWORD WINAPI my_GetModuleFileNameA(HMODULE h, LPSTR buf, DWORD n)
{
    if (h && h != g_mod) return GetModuleFileNameA(h, buf, n);
    if (!n) return 0;
    lstrcpynA(buf, g_exe, (int)n);
    return (DWORD)strlen(buf);
}

static LPSTR WINAPI my_GetCommandLineA(void) { return g_cmd; }

static int WINAPI my_MessageBoxA(HWND w, LPCSTR text, LPCSTR cap, UINT type)
{
    lg("MessageBox \"%s\": \"%s\" (type %#x)", cap ? cap : "", text ? text : "", type);
    return g_msgbox ? MessageBoxA(w, text, cap, type) : IDOK;
}

/* --- ours: DirectX entry points ---------------------------------------------------------------------------- */

static HRESULT WINAPI my_DirectSoundCreate(GUID *guid, void **ds, void *outer)
{
    lg("DirectSoundCreate(%p, %p, %p): not yet ours, failing", (void *)guid, (void *)ds, outer);
    if (ds) *ds = NULL;
    return E_FAIL;
}

static HMODULE WINAPI my_LoadLibraryA(LPCSTR name)
{
    HMODULE h = LoadLibraryA(name);
    lg("LoadLibrary(\"%s\") = %p", name ? name : "", (void *)h);
    return h;
}

static FARPROC WINAPI my_GetProcAddress(HMODULE h, LPCSTR name)
{
    if ((UINT_PTR)name < 0x10000) return GetProcAddress(h, name);
    if (!strcmp(name, "DirectDrawCreate")) return (FARPROC)ci_DirectDrawCreate;
    if (!strcmp(name, "DirectSoundCreate")) return (FARPROC)my_DirectSoundCreate;
    FARPROC f = GetProcAddress(h, name);
    lg("GetProcAddress(%p, \"%s\") = %p", (void *)h, name, (void *)f);
    return f;
}

/* --- ours: the registry (HKLM\Software\DreamWorks Interactive\ChaosIsland), in memory for now --------------- */

typedef struct regval { char name[64]; DWORD type, n; BYTE data[512]; } regval;
static regval g_reg[64];
static int g_nreg;
#define FAKE_KEY ((HKEY)(UINT_PTR)0x7E570001)

static regval *reg_find(const char *name)
{
    for (int i = 0; i < g_nreg; i++)
        if (!_stricmp(g_reg[i].name, name ? name : "")) return &g_reg[i];
    return NULL;
}

static void reg_set(const char *name, DWORD type, const void *data, DWORD n)
{
    regval *v = reg_find(name);
    if (!v) {
        if (g_nreg == 64) return;
        v = &g_reg[g_nreg++];
        lstrcpynA(v->name, name ? name : "", sizeof v->name);
    }
    if (n > sizeof v->data) n = sizeof v->data;
    v->type = type; v->n = n;
    memcpy(v->data, data, n);
}

static void reg_set_sz(const char *name, const char *s) { reg_set(name, REG_SZ, s, (DWORD)strlen(s) + 1); }

static LONG WINAPI my_RegOpenKeyExA(HKEY root, LPCSTR sub, DWORD opt, REGSAM sam, PHKEY out)
{
    UNUSED(opt); UNUSED(sam);
    lg("RegOpenKeyEx(%p, \"%s\")", (void *)root, sub ? sub : "");
    *out = FAKE_KEY;
    return ERROR_SUCCESS;
}

static LONG WINAPI my_RegCreateKeyA(HKEY root, LPCSTR sub, PHKEY out)
{
    lg("RegCreateKey(%p, \"%s\")", (void *)root, sub ? sub : "");
    *out = FAKE_KEY;
    return ERROR_SUCCESS;
}

static LONG WINAPI my_RegCloseKey(HKEY k) { UNUSED(k); return ERROR_SUCCESS; }

static LONG WINAPI my_RegQueryValueExA(HKEY k, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD cb)
{
    UNUSED(k); UNUSED(res);
    regval *v = reg_find(name);
    if (!v) { lg("RegQueryValueEx(\"%s\"): not set", name ? name : ""); return ERROR_FILE_NOT_FOUND; }
    if (type) *type = v->type;
    if (v->type == REG_DWORD && v->n == 4)
        lg("RegQueryValueEx(\"%s\") = %lu", v->name, (unsigned long)*(DWORD *)v->data);
    else
        lg("RegQueryValueEx(\"%s\") = type %lu, %lu bytes%s%.*s", v->name, (unsigned long)v->type,
           (unsigned long)v->n, v->type == REG_SZ ? ": " : "", v->type == REG_SZ ? (int)v->n : 0, (char *)v->data);
    if (!cb) return data ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    if (!data) { *cb = v->n; return ERROR_SUCCESS; }
    if (*cb < v->n) { *cb = v->n; return ERROR_MORE_DATA; }
    memcpy(data, v->data, v->n);
    *cb = v->n;
    return ERROR_SUCCESS;
}

static LONG WINAPI my_RegSetValueExA(HKEY k, LPCSTR name, DWORD res, DWORD type, const BYTE *data, DWORD cb)
{
    UNUSED(k); UNUSED(res);
    lg("RegSetValueEx(\"%s\", type %lu, %lu bytes)", name ? name : "", (unsigned long)type, (unsigned long)cb);
    reg_set(name, type, data, cb);
    return ERROR_SUCCESS;
}

/* --- ours: smackw32.dll (stubs; Smacker playback comes later) --------------------------------------------- */

static void *WINAPI my_SmackOpen(const char *name, DWORD flags, DWORD extra)
{
    lg("SmackOpen(\"%s\", %#lx, %#lx): no Smacker yet", name ? name : "(handle)", (unsigned long)flags,
       (unsigned long)extra);
    return NULL;
}
static void WINAPI my_SmackClose(void *s) { UNUSED(s); }
static DWORD WINAPI my_SmackSoundUseDirectSound(void *ds) { UNUSED(ds); return 1; }
static void WINAPI my_SmackVolumePan(void *s, DWORD a, DWORD b, DWORD c) { UNUSED(s); UNUSED(a); UNUSED(b); UNUSED(c); }
static DWORD WINAPI my_SmackWait(void *s) { UNUSED(s); return 0; }
static void WINAPI my_SmackColorRemap(void *s, const void *p, DWORD n, DWORD t) { UNUSED(s); UNUSED(p); UNUSED(n); UNUSED(t); }
static DWORD WINAPI my_SmackSoundOnOff(void *s, DWORD on) { UNUSED(s); UNUSED(on); return 0; }
static DWORD WINAPI my_SmackGoto(void *s, DWORD f) { UNUSED(s); UNUSED(f); return 0; }
static void WINAPI my_SmackToBuffer(void *s, DWORD l, DWORD t, DWORD p, DWORD h, const void *b, DWORD f)
{
    UNUSED(s); UNUSED(l); UNUSED(t); UNUSED(p); UNUSED(h); UNUSED(b); UNUSED(f);
}
static DWORD WINAPI my_SmackDoFrame(void *s) { UNUSED(s); return 0; }
static DWORD WINAPI my_SmackToBufferRect(void *s, DWORD f) { UNUSED(s); UNUSED(f); return 0; }
static void WINAPI my_SmackNextFrame(void *s) { UNUSED(s); }

/* --- binding ------------------------------------------------------------------------------------------------- */

static const struct { const char *dll, *name; void *fn; } OURS[] = {
    {"kernel32.dll", "GetModuleHandleA", (void *)my_GetModuleHandleA},
    {"kernel32.dll", "GetModuleFileNameA", (void *)my_GetModuleFileNameA},
    {"kernel32.dll", "GetCommandLineA", (void *)my_GetCommandLineA},
    {"kernel32.dll", "LoadLibraryA", (void *)my_LoadLibraryA},
    {"kernel32.dll", "GetProcAddress", (void *)my_GetProcAddress},
    {"user32.dll", "MessageBoxA", (void *)my_MessageBoxA},
    {"user32.dll", "RegisterClassA", (void *)ci_RegisterClassA},
    {"user32.dll", "GetCursorPos", (void *)ci_GetCursorPos},
    {"advapi32.dll", "RegOpenKeyExA", (void *)my_RegOpenKeyExA},
    {"advapi32.dll", "RegCreateKeyA", (void *)my_RegCreateKeyA},
    {"advapi32.dll", "RegCloseKey", (void *)my_RegCloseKey},
    {"advapi32.dll", "RegQueryValueExA", (void *)my_RegQueryValueExA},
    {"advapi32.dll", "RegSetValueExA", (void *)my_RegSetValueExA},
    {"smackw32.dll", "_SmackOpen@12", (void *)my_SmackOpen},
    {"smackw32.dll", "_SmackClose@4", (void *)my_SmackClose},
    {"smackw32.dll", "_SmackSoundUseDirectSound@4", (void *)my_SmackSoundUseDirectSound},
    {"smackw32.dll", "_SmackVolumePan@16", (void *)my_SmackVolumePan},
    {"smackw32.dll", "_SmackWait@4", (void *)my_SmackWait},
    {"smackw32.dll", "_SmackColorRemap@16", (void *)my_SmackColorRemap},
    {"smackw32.dll", "_SmackSoundOnOff@8", (void *)my_SmackSoundOnOff},
    {"smackw32.dll", "_SmackGoto@8", (void *)my_SmackGoto},
    {"smackw32.dll", "_SmackToBuffer@28", (void *)my_SmackToBuffer},
    {"smackw32.dll", "_SmackDoFrame@4", (void *)my_SmackDoFrame},
    {"smackw32.dll", "_SmackToBufferRect@8", (void *)my_SmackToBufferRect},
    {"smackw32.dll", "_SmackNextFrame@4", (void *)my_SmackNextFrame},
};

static void *ours(const char *dll, const char *name)
{
    for (size_t i = 0; i < sizeof OURS / sizeof OURS[0]; i++)
        if (!_stricmp(OURS[i].dll, dll) && !strcmp(OURS[i].name, name)) return OURS[i].fn;
    return NULL;
}

static int bind_imports(void)
{
    BYTE *base = (BYTE *)g_mod;
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    int missing = 0;
    g_stubs = VirtualAlloc(NULL, 32 * 512, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_stubs) return -1;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dd.VirtualAddress); d->Name; d++) {
        const char *dll = (const char *)(base + d->Name);
        int smack = !_stricmp(dll, "smackw32.dll");
        HMODULE h = smack ? NULL : LoadLibraryA(dll);
        DWORD *names = (DWORD *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        DWORD *iat = (DWORD *)(base + d->FirstThunk);
        for (int i = 0; names[i]; i++) {
            if (g_nimp == 512) { lg("too many imports"); return -1; }
            imp *ip = &g_imp[g_nimp++];
            lstrcpynA(ip->dll, dll, sizeof ip->dll);
            if (IMAGE_SNAP_BY_ORDINAL32(names[i])) {
                WORD ord = (WORD)IMAGE_ORDINAL32(names[i]);
                _snprintf(ip->name, sizeof ip->name, "#%u", ord);
                ip->real = h ? (void *)GetProcAddress(h, (LPCSTR)(UINT_PTR)ord) : NULL;
            } else {
                const char *nm = (const char *)((IMAGE_IMPORT_BY_NAME *)(base + names[i]))->Name;
                lstrcpynA(ip->name, nm, sizeof ip->name);
                ip->real = ours(dll, nm);
                if (!ip->real && h) ip->real = (void *)GetProcAddress(h, nm);
            }
            if (!ip->real) { lg("unresolved %s!%s", dll, ip->name); ip->real = (void *)unresolved; missing++; }
            DWORD old;
            void *stub = make_stub(ip);
            VirtualProtect(&iat[i], 4, PAGE_READWRITE, &old);
            iat[i] = (DWORD)(UINT_PTR)stub;
            VirtualProtect(&iat[i], 4, old, &old);
        }
    }
    FlushInstructionCache(GetCurrentProcess(), g_stubs, 32 * 512);
    lg("bound %d imports (%d ours, %d unresolved)", g_nimp, (int)(sizeof OURS / sizeof OURS[0]), missing);
    return 0;
}

/* The game's address range, kept free inside this exe's own image: Windows maps code-page tables (C_850.NLS)
 * at 0x400000 during start-up, before any code of ours runs, and only the exe image is placed before them.
 * The host is linked at 0x200000 and this uninitialised, executable section (no bytes in the file) is big
 * enough to cover 0x400000-0x49D000 wherever the linker puts it; map_game checks that. */
#pragma bss_seg(".game")
static unsigned char g_space[0x380000];
#pragma bss_seg()
#define GAME_BASE 0x400000u

/* copy CIsland.exe in as the Windows loader would (headers, sections; it has no relocations or TLS) */
static int map_game(void)
{
    BYTE *lo = g_space, *hi = g_space + sizeof g_space, *base = (BYTE *)(UINT_PTR)GAME_BASE;
    HANDLE f = CreateFileA(g_exe, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { lg("FATAL: can't open %s", g_exe); return -1; }
    DWORD n = GetFileSize(f, NULL), got = 0;
    BYTE *file = malloc(n);
    if (!file || !ReadFile(f, file, n, &got, NULL) || got != n) { lg("FATAL: can't read %s", g_exe); return -1; }
    CloseHandle(f);
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)(file + ((IMAGE_DOS_HEADER *)file)->e_lfanew);
    DWORD size = nt->OptionalHeader.SizeOfImage;
    if (nt->OptionalHeader.ImageBase != GAME_BASE || base < lo || base + size > hi) {
        lg("FATAL: the game wants %08lX-%08lX; the space kept for it is %p-%p",
           (unsigned long)nt->OptionalHeader.ImageBase, (unsigned long)(nt->OptionalHeader.ImageBase + size),
           (void *)lo, (void *)hi);
        return -1;
    }
    memcpy(base, file, nt->OptionalHeader.SizeOfHeaders);
    IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (s[i].SizeOfRawData)
            memcpy(base + s[i].VirtualAddress, file + s[i].PointerToRawData,
                   min(s[i].SizeOfRawData, s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData));
    free(file);
    g_mod = (HMODULE)base;
    return 0;
}

int main(int argc, char **argv)
{
    InitializeCriticalSection(&g_lock);
    g_t0 = GetTickCount();
    char self[MAX_PATH], logp[MAX_PATH];
    GetModuleFileNameA(NULL, self, sizeof self);
    strcpy(logp, self);
    char *sl = strrchr(logp, '\\');
    strcpy(sl ? sl + 1 : logp, "cihost.log");
    g_log = fopen(logp, "w");

    const char *dir = ".tmp\\work\\ci";
    int i = 1;
    for (; i < argc; i++) {
        if (!strcmp(argv[i], "--msgbox")) g_msgbox = 1;
        else if (!strcmp(argv[i], "--trace")) g_trace = 1;
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
            char *c = strchr(argv[++i], ':');
            if (!c) { fprintf(stderr, "--shot MS:FILE\n"); return 2; }
            ci_shot_at((DWORD)strtoul(argv[i], NULL, 10), c + 1);
        }
        else if (!strcmp(argv[i], "--")) { i++; break; }
        else if (argv[i][0] == '-') { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
        else dir = argv[i];
    }
    GetFullPathNameA(dir, sizeof g_dir, g_dir, NULL);
    size_t n = strlen(g_dir);
    if (n && g_dir[n - 1] != '\\' && n + 1 < sizeof g_dir) strcat(g_dir, "\\");
    _snprintf(g_exe, sizeof g_exe, "%ssetup\\CIsland.exe", g_dir);
    _snprintf(g_cmd, sizeof g_cmd, "\"%s\"", g_exe);
    for (; i < argc; i++) { strncat(g_cmd, " ", sizeof g_cmd - strlen(g_cmd) - 1); strncat(g_cmd, argv[i], sizeof g_cmd - strlen(g_cmd) - 1); }

    /* what the installer would have written; the values the game reads but we don't know yet show as "not set" */
    reg_set_sz("Installed Directory", g_dir);
    reg_set_sz("Data Drive", g_dir);

    if (map_game()) return 1;
    lg("CIsland.exe mapped at %p; data folder %s%s", (void *)g_mod, g_dir, "");
    if (bind_imports()) return 1;
    SetCurrentDirectoryA(g_dir);
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)((BYTE *)g_mod + ((IMAGE_DOS_HEADER *)g_mod)->e_lfanew);
    void (*entry)(void) = (void (*)(void))((BYTE *)g_mod + nt->OptionalHeader.AddressOfEntryPoint);
    lg("starting the game at %p", (void *)entry);
    entry();                                        /* the game's CRT start; it ends with ExitProcess */
    return 0;
}
