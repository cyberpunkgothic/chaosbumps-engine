/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The Attack of the Mutant host (step 7): runs the original goose2.exe (Goosebumps: Attack of the Mutant, 1997)
 * in this 32-bit process, as cihost.c does for Chaos Island.  Notes and findings: doc/mutant.md.
 *
 * - goose2.exe (Watcom C, 16 September 1997) wants 0x400000-0x99E000.  It has relocations, but keeping it at its
 *   own base keeps addresses equal to the disassembly, so it goes into an empty section of this exe, as in
 *   cihost.c.  Watcom leaves every section's VirtualSize at 0, and its .bss has a raw size but no file data: it
 *   is left zero.
 * - Every import is bound through a logging stub (first call; all with --trace); DirectDraw, DirectSound and
 *   smackw32.dll are the Chaos Island host's own (src/host/ci/ci_ddraw.c, ci_dsound.c, ci_smack.c).
 *
 *   muhost.exe [--msgbox] [--trace] [--stats] [--shot MS:FILE ...] [--click MS:X,Y ...] [--key MS:VK ...]
 *              [--dclick MS:X,Y ...] [--hold FROM:TO:VK ...] [--unfocus FROM:TO] [--close MS] [--mute] [--wav FILE]
 *              [--record FILE.mp4] [--for MS] [--settings DIR] [--dump MS:FILE ...] [--poke MS:ADDR=VALUE ...]
 *              [DATADIR] [-- GAME ARGS]
 *
 * DATADIR holds SETUP\goose2.exe, SETUP\GOOSE2.INI and DATA\ (the disc's files; default: .tmp\work\mu of the
 * project muhost.exe was built in); the log goes to the console and to muhost.log beside muhost.exe. */
#include "../ci/ci.h"

#include <mmsystem.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <wctype.h>

const char ci_game_name[] = "Attack of the Mutant";
const char ci_window_title[] = "Goosebumps: Attack of the Mutant";
static FILE *g_log;
static DWORD g_t0;
static CRITICAL_SECTION g_lock;
static char g_dir[MAX_PATH], g_exe[MAX_PATH], g_cmd[2048], g_dump_dir[MAX_PATH];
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

DWORD ci_ms(void) { return GetTickCount() - g_t0; }

/* --- import stubs (as cihost.c) ----------------------------------------------------------------------------- */

static volatile DWORD g_last_call;                 /* MU_STALL: when the game last called an import */
static HANDLE g_main_thread;

/* MU_STALL=MS (tests): from MS on, when the game's thread goes 80 ms without calling an import, log where it is
 * (EIP and the top of its stack), sampled every 10 ms, at most 200 lines */
static DWORD WINAPI stall_thread(void *arg)
{
    DWORD from = (DWORD)(UINT_PTR)arg;
    int lines = 0;
    while (lines < 200) {
        Sleep(10);
        DWORD gap = timeGetTime() - g_last_call;
        if (gap < 80 || !g_last_call || ci_ms() < from) continue;
        CONTEXT c;
        c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        SuspendThread(g_main_thread);
        BOOL ok = GetThreadContext(g_main_thread, &c);
        DWORD st[6] = {0};
        if (ok) for (int k = 0; k < 6; k++) st[k] = IsBadReadPtr((void *)(UINT_PTR)(c.Esp + 4 * k), 4) ? 0 : *(DWORD *)(UINT_PTR)(c.Esp + 4 * k);
        ResumeThread(g_main_thread);
        if (ok) { lg("stall %lu ms: eip %08lX ebp %08lX stack %08lX %08lX %08lX %08lX %08lX %08lX", gap, c.Eip, c.Ebp,
                    st[0], st[1], st[2], st[3], st[4], st[5]); lines++; }
    }
    return 0;
}

typedef struct imp { char dll[32], name[64]; void *real; volatile LONG calls; } imp;
static imp g_imp[512];
static int g_nimp;
static unsigned char *g_stubs;

static void __cdecl on_call(imp *ip, DWORD edi, DWORD esi, DWORD ebp, DWORD esp_, DWORD ebx, DWORD edx, DWORD ecx,
                            DWORD eax, DWORD ret, DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    UNUSED(edi); UNUSED(esi); UNUSED(ebp); UNUSED(esp_); UNUSED(ebx); UNUSED(edx); UNUSED(ecx); UNUSED(eax);
    LONG n = InterlockedIncrement(&ip->calls);
    g_last_call = timeGetTime();
    static DWORD from = 0xFFFFFFFF;                 /* MU_TRACE=MS (environment): trace 600 calls from MS on */
    static LONG budget = 600;
    if (from == 0xFFFFFFFF) { char e[16]; from = GetEnvironmentVariableA("MU_TRACE", e, sizeof e) ? strtoul(e, NULL, 10) : 0xFFFFFFFE; }
    if (n == 1 || g_trace || (ci_ms() >= from && InterlockedDecrement(&budget) >= 0))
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

volatile LONG g_cnt[CNT_N];
static const char *CNT_NAME[CNT_N] = {"Blt", "Blt to screen", "BltFast", "BltFast to screen", "Lock", "Lock screen",
                                      "Flip", "GetDC", "GetDC screen", "Palette::SetEntries"};

static DWORD WINAPI stats_thread(void *arg)
{
    UNUSED(arg);
    static LONG last[512], lastc[CNT_N];
    for (;;) {
        Sleep(10000);
        char line[1024];
        int len = _snprintf(line, sizeof line, "stats (calls a second):");
        int used[512] = {0};
        for (int k = 0; k < 14; k++) {
            int best = -1; LONG bd = 0;
            for (int i = 0; i < g_nimp; i++) {
                LONG d = g_imp[i].calls - last[i];
                if (!used[i] && d > bd) { bd = d; best = i; }
            }
            if (best < 0) break;
            used[best] = 1;
            len += _snprintf(line + len, sizeof line - len, " %s %.1f;", g_imp[best].name, bd / 10.0);
            if (len >= (int)sizeof line - 80) break;
        }
        for (int i = 0; i < g_nimp; i++) last[i] = g_imp[i].calls;
        lg("%s", line);
        len = _snprintf(line, sizeof line, "stats ddraw:");
        for (int i = 0; i < CNT_N; i++) {
            LONG c = g_cnt[i];
            len += _snprintf(line + len, sizeof line - len, " %s %.1f;", CNT_NAME[i], (c - lastc[i]) / 10.0);
            lastc[i] = c;
        }
        lg("%s", line);
    }
}

static void WINAPI unresolved(void)
{
    lg("FATAL: the game called an import that could not be found (see 'unresolved' above)");
    ExitProcess(3);
}

/* --- ours: the module, the command line, message boxes, the end ------------------------------------------- */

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

static void WINAPI my_ExitProcess(UINT code)
{
    lg("ExitProcess(%u)", code);
    ci_record_stop();
    ExitProcess(0);         /* Chaos Island ends with 1 when all is well; the launcher takes others than 0 as a crash */
}

static DWORD WINAPI quit_thread(void *arg)
{
    Sleep((DWORD)(UINT_PTR)arg);
    lg("--for: time is up");
    ci_record_stop();
    ExitProcess(0);
}

static int WINAPI my_MessageBoxA(HWND w, LPCSTR text, LPCSTR cap, UINT type)
{
    lg("MessageBox \"%s\": \"%s\" (type %#x)", cap ? cap : "", text ? text : "", type);
    return g_msgbox ? MessageBoxA(w, text, cap, type) : IDOK;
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
    if (!strcmp(name, "DirectSoundCreate")) return (FARPROC)ci_DirectSoundCreate;
    FARPROC f = GetProcAddress(h, name);
    lg("GetProcAddress(%p, \"%s\") = %p", (void *)h, name, (void *)f);
    return f;
}

/* GetDriveType: logged, so we see which drive the game takes for its CD */
static UINT WINAPI my_GetDriveTypeA(LPCSTR root)
{
    UINT t = GetDriveTypeA(root);
    lg("GetDriveType(\"%s\") = %u", root ? root : "(null)", t);
    return t;
}

/* SmackSummary (not in Chaos Island's set): no statistics, all zero.  The game prints them to its debug log
 * after a video (0x466C43); its SmackSum is 20 dwords on the stack (ebp-0x60..-0x10) with the video's pointer
 * just above, so exactly 0x50 bytes (0x60 wiped that pointer: crash at 0x466EA8 after the intro, 17 December 2026) */
static void WINAPI my_SmackSummary(void *smk, void *sum)
{
    UNUSED(smk);
    if (sum) memset(sum, 0, 0x50);
    lg("SmackSummary: zeros");
}

/* --- the settings folder (%APPDATA%\ChaosBumps\Mutant; --settings DIR for tests) ----------------------------- */

static char g_settings_dir[MAX_PATH];

/* The game quits at once if its named mutex exists.  Test runs (--settings) get a private, unnamed one, so several
 * can run side by side (as in cihost.c). */
static HANDLE WINAPI my_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL own, LPCSTR name)
{
    return CreateMutexA(sa, own, g_settings_dir[0] ? NULL : name);
}

void ci_settings_file(const char *name, char *out, size_t n)
{
    char app[MAX_PATH];
    out[0] = 0;
    if (g_settings_dir[0]) {
        CreateDirectoryA(g_settings_dir, NULL);
        _snprintf(out, n, "%s\\%s", g_settings_dir, name);
        return;
    }
    DWORD k = GetEnvironmentVariableA("APPDATA", app, sizeof app);
    if (!k || k >= sizeof app) return;
    _snprintf(out, n, "%s\\ChaosBumps", app);
    CreateDirectoryA(out, NULL);
    _snprintf(out, n, "%s\\ChaosBumps\\Mutant", app);
    CreateDirectoryA(out, NULL);
    _snprintf(out, n, "%s\\ChaosBumps\\Mutant\\%s", app, name);
}

int ci_setting_get(const char *name, int def)
{
    char p[MAX_PATH + 64], line[256];
    size_t n = strlen(name);
    ci_settings_file("settings.ini", p, sizeof p);
    FILE *f = p[0] ? fopen(p, "r") : NULL;
    if (!f) return def;
    while (fgets(line, sizeof line, f))
        if (!_strnicmp(line, name, n) && line[n] == '=') def = atoi(line + n + 1);
    fclose(f);
    return def;
}

void ci_setting_set(const char *name, int value)
{
    char p[MAX_PATH + 64], line[256], keep[4096] = "";
    size_t n = strlen(name), k = 0;
    ci_settings_file("settings.ini", p, sizeof p);
    if (!p[0]) return;
    FILE *f = fopen(p, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            size_t l = strlen(line);
            if ((!_strnicmp(line, name, n) && line[n] == '=') || k + l >= sizeof keep) continue;
            memcpy(keep + k, line, l + 1); k += l;
        }
        fclose(f);
    }
    f = fopen(p, "w");
    if (!f) { lg("settings: can't write %s", p); return; }
    fprintf(f, "%s%s=%d\n", keep, name, value);
    fclose(f);
}

/* --- WASD (ours, the developer's request 17 December 2026) ----------------------------------------------------------
 * The game's arrow keys aren't read with GetAsyncKeyState: its window procedure sets flags from WM_KEYDOWN /
 * WM_KEYUP by scan code (0x497B0F, 0x497BBF): H (up) DAT_005169A3, K (left) A1, M (right) A2, P (down) A4, which
 * the key reader (0x496B50) returns for scan codes 72/75/77/80, the INI's defaults.  W, A, S, and D set the same
 * flags; the letters still reach the game as themselves (its text entry for saved games reads them).  Flags
 * set by WASD are dropped when the window loses focus, so a held key doesn't keep walking.  settings.ini wasd=0
 * turns it off. */

static void wasd_hook(UINT m, WPARAM wp, LPARAM lp)
{
    static BYTE *const flag_of[4] = {(BYTE *)0x5169A3, (BYTE *)0x5169A1, (BYTE *)0x5169A4, (BYTE *)0x5169A2};
    static BYTE held;                               /* bit per W, A, S, D */
    UNUSED(lp);
    if (m == WM_ACTIVATEAPP && !wp) {
        for (int i = 0; i < 4; i++) if (held & (1 << i)) *flag_of[i] = 0;
        held = 0;
        return;
    }
    if (m != WM_KEYDOWN && m != WM_KEYUP) return;
    const char *k = strchr("WASD", (int)wp);
    if (!k || !wp) return;
    int i = (int)(k - "WASD");
    if (m == WM_KEYDOWN) { *flag_of[i] = 1; held |= (BYTE)(1 << i); }
    else { *flag_of[i] = 0; held &= (BYTE)~(1 << i); }
}

/* --- resources: the sound effects (144 "WAV" resources) and the icon live in goose2.exe's .rsrc ---------------
 * Windows doesn't know our hand-mapped image, so FindResourceA on it failed and every effect was "sound not
 * loaded (pdsb==0, ...)" in the game's runlog.txt (no sound effects in the first play-test).  Ours walks the
 * mapped image's resource directory; other modules go to Windows. */

static int in_image(const void *p)
{
    BYTE *b = (BYTE *)g_mod;
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    return (const BYTE *)p >= b && (const BYTE *)p < b + nt->OptionalHeader.SizeOfImage;
}

/* one level of the directory: an id (MAKEINTRESOURCE / "#n") or a name (case-blind) */
static IMAGE_RESOURCE_DIRECTORY_ENTRY *res_find(BYTE *root, IMAGE_RESOURCE_DIRECTORY *dir, LPCSTR key)
{
    IMAGE_RESOURCE_DIRECTORY_ENTRY *e = (IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
    int n = dir->NumberOfNamedEntries + dir->NumberOfIdEntries;
    UINT_PTR id = IS_INTRESOURCE(key) ? (UINT_PTR)key : key[0] == '#' ? (UINT_PTR)atoi(key + 1) : 0;
    for (int i = 0; i < n; i++, e++) {
        if (id) { if (!e->NameIsString && e->Id == id) return e; continue; }
        if (!e->NameIsString) continue;
        IMAGE_RESOURCE_DIR_STRING_U *s = (IMAGE_RESOURCE_DIR_STRING_U *)(root + e->NameOffset);
        size_t k = strlen(key);
        if (s->Length != k) continue;
        size_t j = 0;
        while (j < k && towupper(s->NameString[j]) == (WCHAR)toupper((unsigned char)key[j])) j++;
        if (j == k) return e;
    }
    return NULL;
}

static IMAGE_RESOURCE_DATA_ENTRY *res_lookup(LPCSTR type, LPCSTR name)
{
    BYTE *b = (BYTE *)g_mod;
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE];
    if (!dd.VirtualAddress) return NULL;
    BYTE *root = b + dd.VirtualAddress;
    IMAGE_RESOURCE_DIRECTORY_ENTRY *e = res_find(root, (IMAGE_RESOURCE_DIRECTORY *)root, type);
    if (!e || !e->DataIsDirectory) return NULL;
    e = res_find(root, (IMAGE_RESOURCE_DIRECTORY *)(root + e->OffsetToDirectory), name);
    if (!e || !e->DataIsDirectory) return NULL;
    IMAGE_RESOURCE_DIRECTORY *lang = (IMAGE_RESOURCE_DIRECTORY *)(root + e->OffsetToDirectory);
    if (lang->NumberOfNamedEntries + lang->NumberOfIdEntries == 0) return NULL;
    e = (IMAGE_RESOURCE_DIRECTORY_ENTRY *)(lang + 1);  /* the first language */
    return e->DataIsDirectory ? NULL : (IMAGE_RESOURCE_DATA_ENTRY *)(root + e->OffsetToData);
}

static int ours_module(HMODULE m) { return !m || m == g_mod; }

static HRSRC WINAPI my_FindResourceA(HMODULE m, LPCSTR name, LPCSTR type)
{
    if (!ours_module(m)) return FindResourceA(m, name, type);
    IMAGE_RESOURCE_DATA_ENTRY *d = res_lookup(type, name);
    if (!d || g_trace) lg("FindResource(%s%s, type %s%s)%s", IS_INTRESOURCE(name) ? "#" : "",
                          IS_INTRESOURCE(name) ? "" : name, IS_INTRESOURCE(type) ? "#" : "", IS_INTRESOURCE(type) ? "" : type,
                          d ? "" : ": not found");
    if (!d) SetLastError(ERROR_RESOURCE_NAME_NOT_FOUND);
    return (HRSRC)d;
}

static HGLOBAL WINAPI my_LoadResource(HMODULE m, HRSRC r)
{
    if (r && in_image(r)) return (HGLOBAL)((BYTE *)g_mod + ((IMAGE_RESOURCE_DATA_ENTRY *)r)->OffsetToData);
    return LoadResource(m, r);
}

static LPVOID WINAPI my_LockResource(HGLOBAL h) { return h && in_image(h) ? (LPVOID)h : LockResource(h); }
static BOOL WINAPI my_FreeResource(HGLOBAL h) { return h && in_image(h) ? FALSE : FreeResource(h); }

/* the window's icon (GOOSE2_ICON) from the same resources */
static HICON WINAPI my_LoadIconA(HINSTANCE m, LPCSTR name)
{
    if (!ours_module(m) || (IS_INTRESOURCE(name) && !m)) return LoadIconA(m, name);
    IMAGE_RESOURCE_DATA_ENTRY *g = res_lookup(RT_GROUP_ICON, name);
    if (!g) { lg("LoadIcon: no icon group"); return LoadIconA(NULL, IDI_APPLICATION); }
    int id = LookupIconIdFromDirectoryEx((BYTE *)g_mod + g->OffsetToData, TRUE, 0, 0, LR_DEFAULTCOLOR);
    IMAGE_RESOURCE_DATA_ENTRY *i = id ? res_lookup(RT_ICON, MAKEINTRESOURCEA(id)) : NULL;
    HICON h = i ? CreateIconFromResourceEx((BYTE *)g_mod + i->OffsetToData, i->Size, TRUE, 0x00030000, 0, 0,
                                           LR_DEFAULTCOLOR) : NULL;
    return h ? h : LoadIconA(NULL, IDI_APPLICATION);
}

/* --- goose2.ini: kept in the settings folder ------------------------------------------------------------------
 * The game reads goose2.ini at start (0x437540) and writes it back whenever an option changes (0x436660), both
 * from its own folder (it sets the current folder to SETUP).  Ours opens the settings folder's copy instead, so the
 * game folder stays as it came off the CD and tests (--settings) never touch the player's.  A missing copy is made
 * from the CD's with every option at its best: GOOSE_BEST.
 *   Detail 0-3 (game +0x5F, read clamps to 3): the 3D view is drawn at 7/16, 1/2, 3/4, or full size of the
 *     view and then stretched (0x46C7C4); the CD's INI has 2, the code's own default is 1.
 *   ScreenSize 0-3 (+0x60; DAT_004E4FFC): the view is 320x240, 400x300, 520x390, or 640x480 (0x46CB2C).
 *   SmallMovie no: full-size videos. */

static const struct { const char *key, *value; } GOOSE_BEST[] = {
    {"Detail", "3"},
    {"ScreenSize", "3"},
    {"SmallMovie", "no"},
};

static void seed_goose_ini(const char *to)
{
    char from[MAX_PATH + 32], line[256];
    _snprintf(from, sizeof from, "%sSETUP\\GOOSE2.INI", g_dir);
    FILE *in = fopen(from, "r"), *out = fopen(to, "w");
    if (!out) { if (in) fclose(in); lg("goose2.ini: can't write %s", to); return; }
    if (!in) fputs("[Goose2]\n", out);
    while (in && fgets(line, sizeof line, in)) {
        size_t i;
        for (i = 0; i < sizeof GOOSE_BEST / sizeof GOOSE_BEST[0]; i++) {
            size_t n = strlen(GOOSE_BEST[i].key);
            if (!_strnicmp(line, GOOSE_BEST[i].key, n) && (line[n] == ' ' || line[n] == '=')) break;
        }
        if (i < sizeof GOOSE_BEST / sizeof GOOSE_BEST[0]) fprintf(out, "%s = %s\n", GOOSE_BEST[i].key, GOOSE_BEST[i].value);
        else fputs(line, out);
    }
    if (in) fclose(in);
    fclose(out);
    lg("goose2.ini: made %s from %s (best options)", to, in ? from : "nothing");
}

/* Saved games: "save.00"-"save.09" (0x439700 lists them; "G2SV" header), also in the game's folder, so they
 * move to the settings folder too.  The game only opens them (fopen) and maybe deletes them. */
static int is_save_name(const char *base)
{
    return !_strnicmp(base, "save.", 5) && isdigit((unsigned char)base[5]) && isdigit((unsigned char)base[6]) && !base[7];
}

/* p = where NAME really lives (the settings folder for goose2.ini and saves); returns NAME itself otherwise */
static const char *redirect(const char *name, char *p, size_t n)
{
    const char *base = name ? name + strlen(name) : NULL;
    while (base && base > name && base[-1] != '\\' && base[-1] != '/' && base[-1] != ':') base--;
    if (!base || (_stricmp(base, "goose2.ini") && !is_save_name(base))) return name;
    ci_settings_file(base, p, n);
    if (!p[0]) return name;
    if (!_stricmp(base, "goose2.ini")) {
        if (GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES) seed_goose_ini(p);
        static int said;
        if (!said++ || g_trace) lg("goose2.ini -> %s", p);
    } else if (g_trace) lg("%s -> %s", base, p);
    return p;
}

static HANDLE WINAPI my_CreateFileA(LPCSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp,
                                    DWORD flags, HANDLE tmpl)
{
    char p[MAX_PATH + 64];
    return CreateFileA(redirect(name, p, sizeof p), acc, share, sa, disp, flags, tmpl);
}

static BOOL WINAPI my_DeleteFileA(LPCSTR name)
{
    char p[MAX_PATH + 64];
    return DeleteFileA(redirect(name, p, sizeof p));
}

static DWORD WINAPI my_GetFileAttributesA(LPCSTR name)
{
    char p[MAX_PATH + 64];
    return GetFileAttributesA(redirect(name, p, sizeof p));
}

/* --- the registry: only read (RegOpenKeyEx, RegQueryValueEx) -----------------------------------------------
 * HKLM\SOFTWARE\DreamWorks Interactive\Mutant "Data Drive" (REG_SZ): the game opens <Data Drive>data\goose2.id
 * (0x491F3E) and, failing that, looks for a CD-ROM drive holding it and asks for the CD.  Ours: the data folder. */

#define FAKE_KEY ((HKEY)(UINT_PTR)0x7E570002)

static LONG WINAPI my_RegOpenKeyExA(HKEY root, LPCSTR sub, DWORD opt, REGSAM sam, PHKEY out)
{
    UNUSED(opt); UNUSED(sam);
    static int said;                                /* the copyright screen opens it every frame */
    if (!said++ || g_trace) lg("RegOpenKeyEx(%p, \"%s\")", (void *)root, sub ? sub : "");
    *out = FAKE_KEY;
    return ERROR_SUCCESS;
}

static LONG WINAPI my_RegQueryValueExA(HKEY k, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD cb)
{
    UNUSED(k); UNUSED(res);
    /* "PID": the product ID Setup saved; the copyright screen shows it, or "Attack of the Mutant is not / properly
       installed" when there's none (0x48B360; only text, not a licence check: same as Chaos Island's) */
    const char *v = !name ? NULL : !_stricmp(name, "Data Drive") ? g_dir : !_stricmp(name, "PID") ? "ChaosBumps Engine" : NULL;
    if (!v) {
        static int said;
        if (!said++ || g_trace) lg("RegQueryValueEx(\"%s\"): not set", name ? name : "");
        return ERROR_FILE_NOT_FOUND;
    }
    DWORD n = (DWORD)strlen(v) + 1;
    if (g_trace) lg("RegQueryValueEx(\"%s\") = \"%s\"", name, v);
    if (type) *type = REG_SZ;
    if (!cb) return data ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    if (!data) { *cb = n; return ERROR_SUCCESS; }
    if (*cb < n) { *cb = n; return ERROR_MORE_DATA; }
    memcpy(data, v, n);
    *cb = n;
    return ERROR_SUCCESS;
}

/* --- binding ------------------------------------------------------------------------------------------------- */

static MMRESULT WINAPI my_joyGetDevCapsA(UINT_PTR id, LPJOYCAPSA caps, UINT cb);
static MMRESULT WINAPI my_joyGetPos(UINT id, LPJOYINFO ji);

static const struct { const char *dll, *name; void *fn; } OURS[] = {
    {"kernel32.dll", "GetModuleHandleA", (void *)my_GetModuleHandleA},
    {"kernel32.dll", "GetModuleFileNameA", (void *)my_GetModuleFileNameA},
    {"kernel32.dll", "GetCommandLineA", (void *)my_GetCommandLineA},
    {"kernel32.dll", "ExitProcess", (void *)my_ExitProcess},
    {"kernel32.dll", "LoadLibraryA", (void *)my_LoadLibraryA},
    {"kernel32.dll", "GetProcAddress", (void *)my_GetProcAddress},
    {"kernel32.dll", "GetDriveTypeA", (void *)my_GetDriveTypeA},
    {"kernel32.dll", "CreateFileA", (void *)my_CreateFileA},
    {"kernel32.dll", "DeleteFileA", (void *)my_DeleteFileA},
    {"kernel32.dll", "GetFileAttributesA", (void *)my_GetFileAttributesA},
    {"kernel32.dll", "FindResourceA", (void *)my_FindResourceA},
    {"kernel32.dll", "LoadResource", (void *)my_LoadResource},
    {"kernel32.dll", "LockResource", (void *)my_LockResource},
    {"kernel32.dll", "FreeResource", (void *)my_FreeResource},
    {"winmm.dll", "joyGetDevCapsA", (void *)my_joyGetDevCapsA},
    {"winmm.dll", "joyGetPos", (void *)my_joyGetPos},
    {"user32.dll", "LoadIconA", (void *)my_LoadIconA},
    {"user32.dll", "MessageBoxA", (void *)my_MessageBoxA},
    {"user32.dll", "RegisterClassA", (void *)ci_RegisterClassA},
    {"user32.dll", "GetCursorPos", (void *)ci_GetCursorPos},
    {"user32.dll", "SetCursorPos", (void *)ci_SetCursorPos},
    {"kernel32.dll", "CreateMutexA", (void *)my_CreateMutexA},
    {"user32.dll", "GetKeyState", (void *)ci_GetKeyState},
    {"user32.dll", "GetAsyncKeyState", (void *)ci_GetAsyncKeyState},
    {"advapi32.dll", "RegOpenKeyExA", (void *)my_RegOpenKeyExA},
    {"advapi32.dll", "RegQueryValueExA", (void *)my_RegQueryValueExA},
    {"ddraw.dll", "DirectDrawCreate", (void *)ci_DirectDrawCreate},
    {"dsound.dll", "DirectSoundCreate", (void *)ci_DirectSoundCreate},
    {"smackw32.dll", "_SmackOpen@12", (void *)ci_SmackOpen},
    {"smackw32.dll", "_SmackClose@4", (void *)ci_SmackClose},
    {"smackw32.dll", "_SmackColorRemap@16", (void *)ci_SmackColorRemap},
    {"smackw32.dll", "_SmackSoundOnOff@8", (void *)ci_SmackSoundOnOff},
    {"smackw32.dll", "_SmackWait@4", (void *)ci_SmackWait},
    {"smackw32.dll", "_SmackToBuffer@28", (void *)ci_SmackToBuffer},
    {"smackw32.dll", "_SmackDoFrame@4", (void *)ci_SmackDoFrame},
    {"smackw32.dll", "_SmackToBufferRect@8", (void *)ci_SmackToBufferRect},
    {"smackw32.dll", "_SmackNextFrame@4", (void *)ci_SmackNextFrame},
    {"smackw32.dll", "_SmackSummary@8", (void *)my_SmackSummary},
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
        /* ours entirely: never load the real smackw32 / DirectX */
        int fake = !_stricmp(dll, "smackw32.dll") || !_stricmp(dll, "ddraw.dll") || !_stricmp(dll, "dsound.dll");
        HMODULE h = fake ? NULL : LoadLibraryA(dll);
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
            iat[i] = (DWORD)(UINT_PTR)make_stub(ip);
        }
    }
    FlushInstructionCache(GetCurrentProcess(), g_stubs, 32 * 512);
    lg("bound %d imports (%d ours, %d unresolved)", g_nimp, (int)(sizeof OURS / sizeof OURS[0]), missing);
    return 0;
}

/* The game's address range, kept free inside this exe's own image (see cihost.c): 0x400000-0x99E000 */
#pragma bss_seg(".game")
static unsigned char g_space[0x800000];
#pragma bss_seg()
#define GAME_BASE 0x400000u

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
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        DWORD raw = s[i].SizeOfRawData, vs = s[i].Misc.VirtualSize;
        if (!raw || !s[i].PointerToRawData) continue;           /* .bss: no file data, stays zero */
        if (s[i].PointerToRawData + raw > n) raw = n - s[i].PointerToRawData;
        memcpy(base + s[i].VirtualAddress, file + s[i].PointerToRawData, vs ? min(raw, vs) : raw);
    }
    free(file);
    g_mod = (HMODULE)base;
    return 0;
}

/* Text and name fixes in the game's data (the developer's choices; doc/mutant.md "Hidden things", doc/mutant-oddities.md).
 * Each is checked against the 1997 goose2.exe first and skipped (logged) if the text isn't there.
 * - TEXT_SLOTS: a pointer-table entry (credits 0x4E5784, fan club, hints 0x4E6400-ish) repointed at other text,
 *   for fixes longer than the original string:
 *   - credits: Tina's and Tom's voice read "Tim Steve Shatzberg" (a stray "Tim" from Toadie Tim's line above):
 *     now Toadie Tim's own "Steve Shatzberg" (0x4D3E91). "David J. Wrigt" -> "David J. Wright".
 *   - credits: the agent is Sandie Schnarr (Sandie Schnarr Talent), not "Sandy Schvarr" (four voices).
 *   - a hint: "Get a grip McGooster!" -> "Get a grip, McGooster!".
 * - TEXT_IN_PLACE: same length or shorter, written over the original:
 *   - "Schvarr Agency" -> "Schnarr Agency" (four times).
 *   - fan-club page: "The Official Goosebumps' Newsletter" -> "Goosebumps Newsletter".
 *   - music table track 0: `armorlow.wav` isn't on the disc; its file is ARMRLOW.WAV (0x4623B0 builds
 *     "data\<name>" for both its CreateFile check and mmioOpen, so renaming the table entry covers both). */
static const char SANDIE[] = "c/o Sandie Schnarr,";
static const char GRIP[] = "Get a grip, McGooster!\nPinky can't bury you\nso easily. A hero\nalways needs the help\n"
                           "of even the most\nunlikely of friends.";
static const struct { DWORD slot, was; const char *want, *now; } TEXT_SLOTS[] = {
    {0x4E59C8, 0x4D3ECA, "Tim Steve Shatzberg", (const char *)0x4D3E91},
    {0x4E59DC, 0x4D3F07, "Tim Steve Shatzberg", (const char *)0x4D3E91},
    {0x4E5B64, 0x4D4308, "David J. Wrigt", "David J. Wright"},
    {0x4E59BC, 0x4D3EA1, "c/o Sandy Schvarr,", SANDIE},
    {0x4E59CC, 0x4D3EDE, "c/o Sandy Schvarr,", SANDIE},
    {0x4E59E0, 0x4D3F1B, "c/o Sandy Schvarr,", SANDIE},
    {0x4E59FC, 0x4D3F58, "c/o Sandy Schvarr,", SANDIE},
    {0x4E642C, 0x4D4C79, "Get a grip McGooster!\nPinky can't bury you\nso easily. A hero\nalways needs the help\n"
                         "of even the most\nunlikely of friends.", GRIP},
};
static const struct { DWORD at; const char *was, *now; } TEXT_IN_PLACE[] = {
    {0x4D3EB4, "Schvarr Agency", "Schnarr Agency"},
    {0x4D3EF1, "Schvarr Agency", "Schnarr Agency"},
    {0x4D3F2E, "Schvarr Agency", "Schnarr Agency"},
    {0x4D3F6B, "Schvarr Agency", "Schnarr Agency"},
    {0x4D4491, "Official Goosebumps'", "Official Goosebumps"},
    {0x4E251C, "armorlow.wav", "armrlow.wav"},
};

static void fix_text(void)
{
    if (strcmp((const char *)0x4D3E91, "Steve Shatzberg")) { lg("text fixes skipped: not the 1997 goose2.exe"); return; }
    int n = 0;
    for (int i = 0; i < (int)(sizeof TEXT_SLOTS / sizeof TEXT_SLOTS[0]); i++) {
        DWORD *slot = (DWORD *)(UINT_PTR)TEXT_SLOTS[i].slot;
        if (*slot != TEXT_SLOTS[i].was || strcmp((const char *)(UINT_PTR)TEXT_SLOTS[i].was, TEXT_SLOTS[i].want)) {
            lg("text fix (slot %08lX) skipped: not the 1997 goose2.exe", (unsigned long)TEXT_SLOTS[i].slot);
            continue;
        }
        *slot = (DWORD)(UINT_PTR)TEXT_SLOTS[i].now;
        n++;
    }
    for (int i = 0; i < (int)(sizeof TEXT_IN_PLACE / sizeof TEXT_IN_PLACE[0]); i++) {
        char *p = (char *)(UINT_PTR)TEXT_IN_PLACE[i].at;
        if (strcmp(p, TEXT_IN_PLACE[i].was) || strlen(TEXT_IN_PLACE[i].now) > strlen(TEXT_IN_PLACE[i].was)) {
            lg("text fix (%08lX) skipped: not the 1997 goose2.exe", (unsigned long)TEXT_IN_PLACE[i].at);
            continue;
        }
        strcpy(p, TEXT_IN_PLACE[i].now);
        n++;
    }
    lg("text fixes: %d made", n);
}

/* --- the frame limiter: sleep instead of spinning (the developer's request, 18 December 2026) -----------------------------
 * The 3D game caps itself at 25 fps: once a frame, 0x493A17 spins on timeGetTime until the time kept at +0x18 of
 * its display object, counting the spins in [ebp-8] (0 = it was already late), then stores now + 40.  The spin
 * made about 30 million calls a second and kept a CPU core busy.  Ours replaces the 23-byte loop with a call to
 * frame_wait, which sleeps until the same moment and gives the same "had to wait" answer:
 *   8B 45 FC  mov eax,[ebp-4] / 50 push eax / E8 call frame_wait / 83 C4 04 add esp,4 / 89 45 F8 mov [ebp-8],eax /
 *   EB 06 jmp 0x493A2E / 6 x nop.   (The movies' GetVerticalBlankStatus spin: ci_vblank_sleep, ci_ddraw.c.) */
static int __cdecl frame_wait(const BYTE *disp)
{
    DWORD due = *(const DWORD *)(disp + 0x18);
    int waited = 0;
    for (;;) {
        DWORD now = timeGetTime();
        if (now >= due) return waited;                  /* the game's test: unsigned, jae */
        waited = 1;
        DWORD left = due - now;
        if (left > 2) Sleep(left - 2); else SwitchToThread();   /* Sleep can wake ~1 ms late: yield the rest */
    }
}

static void patch_frame_wait(void)
{
    static const BYTE was[23] = {0x2E, 0xFF, 0x15, 0xEC, 0x02, 0x55, 0x00, 0x8B, 0x55, 0xFC, 0x3B, 0x42,
                                 0x18, 0x73, 0x08, 0x8B, 0x45, 0xF8, 0xFF, 0x45, 0xF8, 0xEB, 0xE9};
    BYTE *p = (BYTE *)0x493A17, now[23] = {0x8B, 0x45, 0xFC, 0x50, 0xE8, 0, 0, 0, 0, 0x83, 0xC4, 0x04,
                                           0x89, 0x45, 0xF8, 0xEB, 0x06, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    if (memcmp(p, was, sizeof was)) { lg("frame limiter patch skipped: not the 1997 goose2.exe"); return; }
    LONG rel = (LONG)((BYTE *)frame_wait - (p + 9));
    memcpy(now + 5, &rel, 4);
    memcpy(p, now, sizeof now);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof now);
    lg("frame limiter: sleeps instead of spinning (0x493A17)");
}

/* --- joystick: the game centres the stick wrongly --------------------------------------------------------------
 * 0x491180 takes the centre as (wXmax - wXmin) / 2 (and the same for Y), which is only right when the minimum is
 * 0; with any other minimum the stick reads off-centre and the player walks or turns on his own (the FAQ's
 * runaway player, KB Q177055).  Ours reports the range from 0 (max - min) and positions less the minimum, so the
 * game's own sum comes out right.  Its dead zone (a quarter of the travel each side) is left as it is.  Only used
 * with UseJoystick = yes. */
static UINT g_joy_xmin[16], g_joy_ymin[16];

static MMRESULT WINAPI my_joyGetDevCapsA(UINT_PTR id, LPJOYCAPSA caps, UINT cb)
{
    MMRESULT r = joyGetDevCapsA(id, caps, cb);
    if (r == JOYERR_NOERROR && caps && cb >= sizeof *caps && id < 16) {
        g_joy_xmin[id] = caps->wXmin;
        g_joy_ymin[id] = caps->wYmin;
        caps->wXmax -= caps->wXmin; caps->wXmin = 0;
        caps->wYmax -= caps->wYmin; caps->wYmin = 0;
    }
    return r;
}

static MMRESULT WINAPI my_joyGetPos(UINT id, LPJOYINFO ji)
{
    MMRESULT r = joyGetPos(id, ji);
    if (r == JOYERR_NOERROR && ji && id < 16) {
        ji->wXpos = ji->wXpos > g_joy_xmin[id] ? ji->wXpos - g_joy_xmin[id] : 0;
        ji->wYpos = ji->wYpos > g_joy_ymin[id] ? ji->wYpos - g_joy_ymin[id] : 0;
    }
    return r;
}

/* --- crash log, --poke, --dump (as cihost.c) ----------------------------------------------------------------- */

static void write_dump(const char *path)
{
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { lg("dump: can't write %s", path); return; }
    DWORD total = 0, n;
    MEMORY_BASIC_INFORMATION mi;
    for (BYTE *p = (BYTE *)0x10000; p < (BYTE *)0x7FFE0000 && VirtualQuery(p, &mi, sizeof mi); p = (BYTE *)mi.BaseAddress + mi.RegionSize) {
        DWORD prot = mi.Protect & 0xFF;
        if (mi.State != MEM_COMMIT || (mi.Protect & PAGE_GUARD) ||
            !(prot == PAGE_READWRITE || prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY))
            continue;
        DWORD hdr[2] = {(DWORD)(UINT_PTR)mi.BaseAddress, (DWORD)mi.RegionSize};
        WriteFile(f, hdr, sizeof hdr, &n, NULL);
        WriteFile(f, mi.BaseAddress, (DWORD)mi.RegionSize, &n, NULL);
        total += (DWORD)mi.RegionSize;
    }
    CloseHandle(f);
    lg("dump: %s (%lu KB)", path, (unsigned long)(total / 1024));
}

static LONG CALLBACK crash_log(EXCEPTION_POINTERS *ep)
{
    static LONG n;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_PRIV_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&n) > 8) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT *c = ep->ContextRecord;
    const ULONG_PTR *info = ep->ExceptionRecord->ExceptionInformation;
    lg("EXCEPTION %08lX at %08lX (%s %08lX) thread %lu", code, (unsigned long)c->Eip,
       ep->ExceptionRecord->NumberParameters >= 2 ? (info[0] == 1 ? "writing" : info[0] == 8 ? "running" : "reading") : "?",
       ep->ExceptionRecord->NumberParameters >= 2 ? (unsigned long)info[1] : 0UL, GetCurrentThreadId());
    lg("  eax %08lX ebx %08lX ecx %08lX edx %08lX esi %08lX edi %08lX ebp %08lX esp %08lX",
       c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    const DWORD *sp = (const DWORD *)(UINT_PTR)c->Esp;
    if (!IsBadReadPtr(sp, 64))
        lg("  stack %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX",
           sp[0], sp[1], sp[2], sp[3], sp[4], sp[5], sp[6], sp[7], sp[8], sp[9], sp[10], sp[11], sp[12], sp[13], sp[14], sp[15]);
    if (n == 1) {
        char path[MAX_PATH];
        _snprintf(path, sizeof path, "%scrash.dmp", g_dump_dir);
        path[sizeof path - 1] = 0;
        write_dump(path);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static struct { DWORD ms, addr, value; } g_pokes[8];
static int g_npokes;
static DWORD WINAPI poke_thread(void *arg)
{
    UNUSED(arg);
    for (int i = 0; i < g_npokes; i++) {
        while (ci_ms() < g_pokes[i].ms) Sleep(5);
        *(volatile DWORD *)(UINT_PTR)g_pokes[i].addr = g_pokes[i].value;
        lg("poke %08lX = %lu", (unsigned long)g_pokes[i].addr, (unsigned long)g_pokes[i].value);
    }
    return 0;
}

static struct { DWORD ms; char path[MAX_PATH]; } g_dumps[8];
static int g_ndumps;
static DWORD WINAPI dump_thread(void *arg)
{
    UNUSED(arg);
    for (int i = 0; i < g_ndumps; i++) {
        while (ci_ms() < g_dumps[i].ms) Sleep(10);
        write_dump(g_dumps[i].path);
    }
    return 0;
}

int main(int argc, char **argv)
{
    AddVectoredExceptionHandler(1, crash_log);
    InitializeCriticalSection(&g_lock);
    g_t0 = GetTickCount();
    char self[MAX_PATH], logp[MAX_PATH];
    GetModuleFileNameA(NULL, self, sizeof self);
    strcpy(logp, self);
    char *sl = strrchr(logp, '\\');
    strcpy(sl ? sl + 1 : logp, "muhost.log");
    for (int k = 1; k + 1 < argc; k++)              /* --logs DIR: the log and crash.dmp go there (the launcher's runs) */
        if (!strcmp(argv[k], "--logs")) { _snprintf(logp, sizeof logp, "%s\\muhost.log", argv[k + 1]); logp[sizeof logp - 1] = 0; }
    g_log = fopen(logp, "w");
    strcpy(g_dump_dir, logp);
    if (strrchr(g_dump_dir, '\\')) strrchr(g_dump_dir, '\\')[1] = 0; else g_dump_dir[0] = 0;

    const char *dir = NULL, *wav = NULL, *record = NULL;
    int mute = 0, stats = 0;
    DWORD run_for = 0;
    int i = 1;
    for (; i < argc; i++) {
        if (!strcmp(argv[i], "--msgbox")) g_msgbox = 1;
        else if (!strcmp(argv[i], "--trace")) g_trace = 1;
        else if (!strcmp(argv[i], "--mute")) mute = 1;
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav = argv[++i];
        else if (!strcmp(argv[i], "--stats")) stats = 1;
        else if (!strcmp(argv[i], "--record") && i + 1 < argc) record = argv[++i];
        else if (!strcmp(argv[i], "--for") && i + 1 < argc) run_for = strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--logs") && i + 1 < argc) i++;       /* read above */
        else if (!strcmp(argv[i], "--icon") && i + 1 < argc) GetFullPathNameA(argv[++i], MAX_PATH, ci_icon_path, NULL);   /* the window's */
        else if (!strcmp(argv[i], "--settings") && i + 1 < argc) GetFullPathNameA(argv[++i], sizeof g_settings_dir, g_settings_dir, NULL);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
            char *c = strchr(argv[++i], ':');
            if (!c) { fprintf(stderr, "--shot MS:FILE\n"); return 2; }
            ci_shot_at((DWORD)strtoul(argv[i], NULL, 10), c + 1);
        }
        else if (!strcmp(argv[i], "--poke") && i + 1 < argc) {
            unsigned long ms, addr, value;
            if (sscanf(argv[++i], "%lu:%lx=%lu", &ms, &addr, &value) != 3 || g_npokes == 8) { fprintf(stderr, "--poke MS:ADDR=VALUE\n"); return 2; }
            g_pokes[g_npokes].ms = ms; g_pokes[g_npokes].addr = addr; g_pokes[g_npokes].value = value;
            if (g_npokes++ == 0) CloseHandle(CreateThread(NULL, 0, poke_thread, NULL, 0, NULL));
        }
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) {
            char *c = strchr(argv[++i], ':');
            if (!c || g_ndumps == 8) { fprintf(stderr, "--dump MS:FILE\n"); return 2; }
            g_dumps[g_ndumps].ms = strtoul(argv[i], NULL, 10);
            GetFullPathNameA(c + 1, MAX_PATH, g_dumps[g_ndumps].path, NULL);
            if (g_ndumps++ == 0) CloseHandle(CreateThread(NULL, 0, dump_thread, NULL, 0, NULL));
        }
        else if (!strcmp(argv[i], "--click") && i + 1 < argc) {
            unsigned ms, x, y;
            if (sscanf(argv[++i], "%u:%u,%u", &ms, &x, &y) != 3) { fprintf(stderr, "--click MS:X,Y\n"); return 2; }
            ci_input_at(ms, 0, (int)x, (int)y);
        }
        else if (!strcmp(argv[i], "--dclick") && i + 1 < argc) {
            unsigned ms, x, y;
            if (sscanf(argv[++i], "%u:%u,%u", &ms, &x, &y) != 3) { fprintf(stderr, "--dclick MS:X,Y\n"); return 2; }
            ci_input_at(ms, CI_DCLICK, (int)x, (int)y);
        }
        else if (!strcmp(argv[i], "--press") && i + 1 < argc) {   /* key messages (arrows); --hold = key state */
            unsigned a, b, vk;
            if (sscanf(argv[++i], "%u:%u:%u", &a, &b, &vk) != 3 || b < a) { fprintf(stderr, "--press FROM_MS:TO_MS:VK\n"); return 2; }
            ci_input_at(a, (int)vk | CI_PRESS, (int)(b - a), 0);
        }
        else if (!strcmp(argv[i], "--move") && i + 1 < argc) {
            unsigned ms; int x, y;
            if (sscanf(argv[++i], "%u:%d,%d", &ms, &x, &y) != 3) { fprintf(stderr, "--move MS:DX,DY\n"); return 2; }
            ci_input_at(ms, CI_MOVE, x, y);
        }
        else if (!strcmp(argv[i], "--key") && i + 1 < argc) {
            unsigned ms, vk;
            if (sscanf(argv[++i], "%u:%u", &ms, &vk) != 2) { fprintf(stderr, "--key MS:VK\n"); return 2; }
            ci_input_at(ms, (int)vk, 0, 0);
        }
        else if (!strcmp(argv[i], "--hold") && i + 1 < argc) {
            unsigned a, b, vk;
            if (sscanf(argv[++i], "%u:%u:%u", &a, &b, &vk) != 3 || b < a) { fprintf(stderr, "--hold FROM_MS:TO_MS:VK\n"); return 2; }
            ci_hold_key(a, b, (int)vk);
        }
        else if (!strcmp(argv[i], "--unfocus") && i + 1 < argc) {
            unsigned a, b;
            if (sscanf(argv[++i], "%u:%u", &a, &b) != 2 || b < a) { fprintf(stderr, "--unfocus FROM_MS:TO_MS\n"); return 2; }
            ci_input_at(a, CI_UNFOCUS, 0, 0);
            ci_input_at(b, CI_REFOCUS, 0, 0);
        }
        else if (!strcmp(argv[i], "--close") && i + 1 < argc) ci_input_at((DWORD)strtoul(argv[++i], NULL, 10), CI_CLOSE, 0, 0);
        else if (!strcmp(argv[i], "--")) { i++; break; }
        else if (argv[i][0] == '-') { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
        else dir = argv[i];
    }
    ci_audio_options(mute, wav);
    if (!dir) {                     /* default: the project's .tmp\work\mu, found from build\x86\ */
        static char def[MAX_PATH];
        strcpy(def, self);
        char *e = strrchr(def, '\\');
        strcpy(e ? e + 1 : def, "..\\..\\.tmp\\work\\mu");
        dir = def;
    }
    GetFullPathNameA(dir, sizeof g_dir, g_dir, NULL);
    size_t n = strlen(g_dir);
    if (n && g_dir[n - 1] != '\\' && n + 1 < sizeof g_dir) strcat(g_dir, "\\");
    _snprintf(g_exe, sizeof g_exe, "%sSETUP\\goose2.exe", g_dir);
    _snprintf(g_cmd, sizeof g_cmd, "\"%s\"", g_exe);
    for (; i < argc; i++) { strncat(g_cmd, " ", sizeof g_cmd - strlen(g_cmd) - 1); strncat(g_cmd, argv[i], sizeof g_cmd - strlen(g_cmd) - 1); }

    if (map_game()) return 1;
    fix_text();
    patch_frame_wait();
    ci_vblank_sleep = 1;                            /* movies: sleep to the blank instead of spinning */
    timeBeginPeriod(1);                             /* 1 ms Sleep steps for both */
    ci_smack_old_layout = 1;                        /* goose2.exe reads LastRect at Smack +0x378 (1996 smackw32) */
    ci_mouse_relative = 1;                          /* its own pointer, moved by deltas (ci_ddraw.c) */
    if (ci_setting_get("wasd", 1)) ci_msg_hook = wasd_hook;
    if (record || run_for) g_scripted = 1;
    if (record) ci_record(record);
    if (run_for) CloseHandle(CreateThread(NULL, 0, quit_thread, (void *)(UINT_PTR)run_for, 0, NULL));
    ci_video_settings_load();
    lg("goose2.exe mapped at %p; data folder %s", (void *)g_mod, g_dir);
    if (bind_imports()) return 1;
    if (stats) CloseHandle(CreateThread(NULL, 0, stats_thread, NULL, 0, NULL));
    if (getenv("MU_STALL")) {
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
        CloseHandle(CreateThread(NULL, 0, stall_thread, (void *)(UINT_PTR)strtoul(getenv("MU_STALL"), NULL, 10), 0, NULL));
    }
    SetCurrentDirectoryA(g_dir);
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)((BYTE *)g_mod + ((IMAGE_DOS_HEADER *)g_mod)->e_lfanew);
    void (*entry)(void) = (void (*)(void))((BYTE *)g_mod + nt->OptionalHeader.AddressOfEntryPoint);
    lg("starting the game at %p", (void *)entry);
    entry();
    return 0;
}
