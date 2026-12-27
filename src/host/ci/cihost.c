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
 * - Ours so far: the registry (an in-memory key with the values the game reads), smackw32.dll (ci_smack.c, on FFmpeg's
 *   Smacker decoder, sound included), DirectDraw (ci_ddraw.c: scaled into the game's window, which RegisterClass / GetCursorPos
 *   wrap for the mouse), DirectSound (ci_dsound.c: a software mixer on waveOut), GetModuleHandle /
 *   GetModuleFileName (the game's own module), GetCommandLine, and MessageBox (logged; shown only with
 *   --msgbox, so test runs never block).  The real DirectX is never used (the developer's decision: the game's own
 *   640 x 480 mode switch is not wanted).
 *
 *   cihost.exe [--msgbox] [--trace] [--stats] [--shot MS:FILE ...] [--click MS:X,Y ...] [--key MS:VK ...]
 *              [--mute] [--wav FILE] [--fps N] [--reg NAME=NUMBER ...] [--record FILE.mp4] [--for MS]
 *              [--settings DIR] [--dclick MS:X,Y ...] [--hold FROM:TO:VK ...] [--unfocus FROM:TO] [--close MS]
 *              [--dump MS:FILE ...] [--poke MS:ADDR=VALUE ...] [DATADIR] [-- GAME ARGS]
 *
 * --fps changes the game's frame cap (15 a second as shipped); --reg presets a registry number (GameSpeed,
 * ScrollSpeed: 0-4; saved with the rest once the game writes a value, so pair it with --settings); --settings DIR keeps registry.reg and settings.ini there instead of in
 * %APPDATA%\ChaosBumps\ChaosIsland (tests); --record writes the screen at 60 Hz through ffmpeg; --for ends the run after MS.
 *
 * --click / --key are test input in game pixels, timed from the start; once one has fired, the game's
 * GetCursorPos sees the scripted pointer instead of the real mouse.  --dclick is a double click;
 * --hold makes the game's GetKeyState / GetAsyncKeyState see VK held (the hidden key combinations read the key state).
 *
 * DATADIR holds setup\CIsland.exe and data\disk1.cfs, disk2.cfs (default: .tmp\work\ci of the project cihost.exe was built in); the log goes to the
 * console and to cihost.log beside cihost.exe. */
#include "ci.h"

#include <mmsystem.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The two strategy games share the Windows host. Never install Chaos Island's
 * code changes, string replacements or mission diagnostics in Small Soldiers. */
#ifdef CB_SOLDIERS
#include "../ss/ss_video.h"
#define GAME_FOLDER "SmallSoldiers"
#define GAME_EXE "ssoldier.exe"
#define GAME_LOG "sshost.log"
const char ci_game_name[] = "Small Soldiers";
const char ci_window_title[] = "Small Soldiers: Squad Commander";
#else
#define GAME_FOLDER "ChaosIsland"
#define GAME_EXE "CIsland.exe"
#define GAME_LOG "cihost.log"
const char ci_game_name[] = "Chaos Island";
const char ci_window_title[] = "The Lost World: Chaos Island";
#endif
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

DWORD ci_ms(void) { return GetTickCount() - g_t0; }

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
    static DWORD from = 0xFFFFFFFF;                 /* CI_TRACE=MS (environment): trace 600 calls from MS on */
    static LONG budget = 20000;
    if (from == 0xFFFFFFFF) { char e[16]; from = GetEnvironmentVariableA("CI_TRACE", e, sizeof e) ? strtoul(e, NULL, 10) : 0xFFFFFFFE; }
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

/* --stats: every 10 s, the imports and DirectDraw calls made in that time (a second, busiest first) */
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
        for (int k = 0; k < 14; k++) {             /* the 14 busiest imports */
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

/* The game runs once at a time: a second copy waits 1 s for this named mutex, brings the first one's window up, and
 * quits.  Test runs (--settings) get a private, unnamed one, so several can run side by side. */
static char g_settings_dir[MAX_PATH];           /* --settings DIR (tests); else %APPDATA%\ChaosBumps\ChaosIsland */
static HANDLE WINAPI my_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL own, LPCSTR name)
{
    return CreateMutexA(sa, own, g_settings_dir[0] ? NULL : name);
}

/* GetTickCount to the millisecond (Windows' own moves in 15.6 ms steps): the game's frame cap measures each
 * frame with it (see PATCHES) */
static DWORD WINAPI my_GetTickCount(void) { return timeGetTime(); }

#ifdef CB_SOLDIERS
/* Keep the window under the control of the host. The game tries to move
 * its full-screen pop-up and give itself a higher priority on startup. */
static BOOL WINAPI ss_position(HWND w, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    UNUSED(w); UNUSED(after); UNUSED(x); UNUSED(y); UNUSED(cx); UNUSED(cy); UNUSED(flags);
    return TRUE;
}
static BOOL WINAPI ss_priority(HANDLE process, DWORD priority)
{
    UNUSED(process); UNUSED(priority);
    return TRUE;
}

/* On key-up the original saves SSnap (F9) or copies a frame to the
 * clipboard (F11 and F12) before the window procedure sees it. Give F9
 * and F11 to the host. Shift+F9 keeps the game's BMP writer, F12 is free. */
static BOOL WINAPI ss_peek(LPMSG m, HWND w, UINT first, UINT last, UINT flags)
{
    static int snapshot;
    BOOL got = PeekMessageA(m, w, first, last, flags);
    if (!got || (m->message != WM_KEYDOWN && m->message != WM_KEYUP)) return got;
    if (m->wParam == VK_F9) {
        if (m->message == WM_KEYDOWN) {
            if (!(m->lParam & 0x40000000)) snapshot = ci_GetKeyState(VK_SHIFT) < 0;
            if (!snapshot) return got;
        } else if (snapshot) return got;
    } else if (m->wParam != VK_F11 || m->message != WM_KEYUP) return got;
    m->message = WM_NULL;
    m->wParam = m->lParam = 0;
    return got;
}

/* Only SSnap uses GetTempPathA. Keep the game's own screenshots alongside
 * its saves. Leave room for SSnap, a number, .bmp and the terminator. */
static DWORD WINAPI ss_shot_path(DWORD size, LPSTR dst)
{
    char path[MAX_PATH + 64];
    ci_settings_file("", path, sizeof path);
    size_t n = strlen(path);
    if (!n || n + 20 > size) return 0;
    memcpy(dst, path, n + 1);
    return (DWORD)n;
}
#else
/* --- fixes to the game's own code ------------------------------------------------------------------------ */

#define CI_WORLD_INIT 0x42BADB                   /* construct the list at world +0x18 */
#define CI_VIEW_KEYS 0x46A108                    /* the map view's key handler (vtable +0xB0) */

/* Each is checked against the original bytes first and skipped (logged) if they differ. */
static struct { DWORD at; BYTE was[8], now[8]; int n; const char *why; } PATCHES[] = {
    /* The main loop (0x44D200) caps a frame at 66 ms (15 a second): it sleeps 66 - elapsed, but only when that is
       1-65, so a frame measured as 0 ms never sleeps.  On the PCs of 1997 a frame always took longer; today it
       takes well under 1 ms and the game world ran at about 5,000 frames a second.  cmp edi, 0x42 -> 0x43. */
    {0x44D262, {0x83, 0xFF, 0x42}, {0x83, 0xFF, 0x43}, 3, "frame cap also sleeps after a frame under 1 ms"},
    /* --fps N (tests so far): the cap's frame time, add edi, 0x42 (66 ms); the cmp above follows it */
    {0x44D25D, {0x83, 0xC7, 0x42}, {0x83, 0xC7, 0x42}, 3, "frame time"},
    /* Game speed (the developer's choice 2026-12-12): the original reaches about 21 frames a second (measured in PCem),
       we keep its 15-a-second cap, and the developer preferred 15 fps at the old fastest pace over 30 fps (the
       pointers animate once a frame and looked too quick at 30).  So the settings move up: the middle (default)
       one is now the old fastest.  The world steps once every N frames, N from a table built on the stack at
       0x420B22 (old 6,5,4,3,2; read at 0x420CCB): now 4,3,2,1,1 (a step can't be shorter than a frame). */
    {0x420B22, {0xC7, 0x44, 0x24, 0x18, 6, 0, 0, 0}, {0xC7, 0x44, 0x24, 0x18, 4, 0, 0, 0}, 8, "game speed 0: 4 frames a step"},
    {0x420B2A, {0xC7, 0x44, 0x24, 0x1C, 5, 0, 0, 0}, {0xC7, 0x44, 0x24, 0x1C, 3, 0, 0, 0}, 8, "game speed 1: 3 frames a step"},
    {0x420B32, {0xC7, 0x44, 0x24, 0x20, 4, 0, 0, 0}, {0xC7, 0x44, 0x24, 0x20, 2, 0, 0, 0}, 8, "game speed 2: 2 frames a step"},
    {0x420B3A, {0xC7, 0x44, 0x24, 0x24, 3, 0, 0, 0}, {0xC7, 0x44, 0x24, 0x24, 1, 0, 0, 0}, 8, "game speed 3: every frame"},
    {0x420B42, {0xC7, 0x44, 0x24, 0x28, 2, 0, 0, 0}, {0xC7, 0x44, 0x24, 0x28, 1, 0, 0, 0}, 8, "game speed 4: every frame"},
    /* Scroll speed, the same way: pixels a frame (switch at 0x420E75; old 2,4,8,16,32), now 4,8,16,32,32.  The
       scroll code carries at most one 32-pixel tile a frame, so 32 is the most it can take. */
    {0x420E87, {0xB8, 2, 0, 0, 0}, {0xB8, 4, 0, 0, 0}, 5, "scroll speed 0: 4 pixels a frame"},
    {0x420E8E, {0xB8, 4, 0, 0, 0}, {0xB8, 8, 0, 0, 0}, 5, "scroll speed 1: 8 pixels a frame"},
    {0x420E95, {0xB8, 8, 0, 0, 0}, {0xB8, 16, 0, 0, 0}, 5, "scroll speed 2: 16 pixels a frame"},
    {0x420E9C, {0xB8, 16, 0, 0, 0}, {0xB8, 32, 0, 0, 0}, 5, "scroll speed 3: 32 pixels a frame"},
    /* the view's tick: call 0x421270 (edge scroll) -> call view_pan_hook; its pointer: mov eax, [esi + 0x490] ->
       call pan_pointer_hook; nop.  See view_pan. */
    {0x420B73, {0xE8, 0xF8, 0x06, 0x00, 0x00}, {0xE8, 0, 0, 0, 0}, 5, "arrow keys and WASD scroll the map"},
    {0x41F476, {0x8B, 0x86, 0x90, 0x04, 0x00, 0x00}, {0xE8, 0, 0, 0, 0, 0x90}, 6, "key scrolling keeps the normal pointer"},
    {CI_WORLD_INIT, {0xE8, 0x40, 0xEE, 0xFD, 0xFF}, {0xE8, 0, 0, 0, 0}, 5, "reset groups on new map"},
    {CI_VIEW_KEYS, {0xF0, 0xD8, 0x41, 0}, {0}, 4, "unit group keys"},
    /* music off stays off: push -1; push 0x46251B -> jmp music_play_hook (target filled in by set_music_hook) */
    {0x40BFD0, {0x6A, 0xFF, 0x68, 0x1B, 0x25, 0x46, 0x00}, {0xE9, 0, 0, 0, 0, 0x90, 0x90}, 7, "music off stays off"},
    /* sub esp, 8; push ebx; push esi; push edi -> jmp sfx_play_hook (sample play: trace, voices) */
    {0x425D60, {0x83, 0xEC, 0x08, 0x53, 0x56, 0x57}, {0xE9, 0, 0, 0, 0, 0x90}, 6, "sample play hook"},
    /* sub esp, 0xC; mov al, [ecx + 0x24] -> jmp sfx_play3d_hook (positional sample play) */
    {0x425E30, {0x83, 0xEC, 0x0C, 0x8A, 0x41, 0x24}, {0xE9, 0, 0, 0, 0, 0x90}, 6, "positional sample play hook"},
    /* Mission 2's start-up reveal (level2 class set-up 0x403DF0): mov eax, [edi+0x24]; mov ebp, 0x16 ->
     * call dock_reveal_hook; jmp 0x403E82 (past the shipped corner-triangle loop).  See dock_reveal. */
    {0x403E45, {0x8B, 0x47, 0x24, 0xBD, 0x16, 0x00, 0x00, 0x00}, {0xE8, 0, 0, 0, 0, 0xEB, 0x36, 0x90}, 8, "mission 2 reveals the dock"},
    /* team member hit (0x423340): push ebx; push esi; mov esi, ecx; push edi -> jmp team_hit_hook.  See team_help. */
    /* team member / allied dinosaur hit: push ebx; push esi; mov esi, ecx; push edi -> jmp hook.  See ally_help. */
    {0x423340, {0x53, 0x56, 0x8B, 0xF1, 0x57}, {0xE9, 0, 0, 0, 0}, 5, "allies help a team member who is hit"},
    {0x418D20, {0x53, 0x56, 0x8B, 0xF1, 0x57}, {0xE9, 0, 0, 0, 0}, 5, "allies help an allied dinosaur that is hit"},
    /* building hit: mov eax, [ecx]; mov byte [ecx + 0x50], 10 -> jmp building_hit_hook; nop.  See building_help. */
    {0x40F790, {0x8B, 0x01, 0xC6, 0x41, 0x50, 0x0A}, {0xE9, 0, 0, 0, 0, 0x90}, 6, "allies defend a building that is hit"},
    /* base camp hit: push ebx; push esi; mov esi, ecx; push edi -> jmp camp_hit_hook.  See camp_hit_hook. */
    {0x40FA50, {0x53, 0x56, 0x8B, 0xF1, 0x57}, {0xE9, 0, 0, 0, 0}, 5, "allies defend the base camp"},
    /* hunter tick: push ecx; push ebx; push ebp; push esi; push edi -> jmp hunter_tick_hook.  See hunter_tick. */
    {0x429540, {0x51, 0x53, 0x55, 0x56, 0x57}, {0xE9, 0, 0, 0, 0}, 5, "allies chase a hunter carrying the baby T-rex"},
    /* data fixes, see LDF_FIXES: the file opener (push ecx; push esi; mov esi, [esp + 0x10]) and the value reader
       (sub esp, 0x10; push ebx; push ebp) -> jmp to our wrappers */
    {0x41AF50, {0x51, 0x56, 0x8B, 0x74, 0x24, 0x10}, {0xE9, 0, 0, 0, 0, 0x90}, 6, "level-file fixes: opener"},
    {0x440540, {0x83, 0xEC, 0x10, 0x53, 0x55}, {0xE9, 0, 0, 0, 0}, 5, "level-file fixes: value reader"},
};

/* --- data fixes (the developer's choice, 17 December 2026; doc/chaosisland-oddities.md "Second pass") -----------------
 * The game reads its .ldf files from disk1/disk2.cfs one value at a time: 0x41AF50(name, 0) opens a stream and
 * 0x440540(stream, token) returns the next value (comments after ';' skipped; token [0] kind, 9 = string,
 * [1] length, [2] the number or the string's text).  We watch the streams of the files below and change values by
 * their place in the file, only if the value read is the one we expect (else a log line).  Game files untouched. */
#define CI_OPEN_FILE 0x41AF50
#define CI_READ_VALUE 0x440540
static const struct ldf_fix { const char *file; int at; const char *was, *now; const char *why; } LDF_FIXES[] = {
    /* Medium Mission 7 went on to the HARD Mission 8 (level8); every other medium level names its B file */
    {"level7B-pre.ldf", 10, "level8", "level8B", "medium Mission 7 leads to medium Mission 8"},
    /* difficulty mix-ups mirrored (the developer: "mirror them") */
    {"level1-pre.ldf", 70, "2", "3", "Mission 1 hard: rogue dinos' human contact 2 -> 3 (medium had 3)"},
    {"level1B-pre.ldf", 70, "3", "2", "Mission 1 medium: rogue dinos' human contact 3 -> 2"},
    {"level4A-pre.ldf", 4, "3", "4", "Mission 4 easy: up to 4 gatherers (medium had 4)"},
    {"level4B-pre.ldf", 4, "4", "3", "Mission 4 medium: up to 3 gatherers"},
    {"level10-pre.ldf", 120, "200", "120", "Mission 10 hard: a jeep every 120 (easy and medium had it)"},
    {"level10A-pre.ldf", 120, "120", "200", "Mission 10 easy: a jeep every 200"},
    {"level10B-pre.ldf", 120, "120", "200", "Mission 10 medium: a jeep every 200"},
    {"level10-pre.ldf", 97, "180", "120", "Mission 10 hard: a rogue Stegosaurus every 120"},
    {"level10A-pre.ldf", 97, "120", "180", "Mission 10 easy: a rogue Stegosaurus every 180"},
    {"level10B-pre.ldf", 97, "120", "180", "Mission 10 medium: a rogue Stegosaurus every 180"},
    /* the cheat list (key F12 page): the code checks "macl" */
    {"cheattext.ldf", 5, "mcleod <1 | 0>", "macleod <1 | 0>", "cheat help: macleod"},
    {"cheattext.ldf", 12, "hppr amt  (heath percent)", "hppr amt  (health percent)", "cheat help: health"},
};
static int *g_fix_stream;
static const char *g_fix_file;
static int g_fix_at;

#pragma warning(push)
#pragma warning(disable: 4100)                          /* naked: the parameters are used by the game's code */
static __declspec(naked) int *__cdecl open_orig(const char *name, int where)
{
    __asm {
        push ecx                        ; the instructions the jump replaced
        push esi
        mov esi, [esp + 0x10]
        push CI_OPEN_FILE + 6
        ret
    }
}
static __declspec(naked) int __cdecl read_orig(int *stream, DWORD *token)
{
    __asm {
        sub esp, 0x10
        push ebx
        push ebp
        push CI_READ_VALUE + 5
        ret
    }
}
#pragma warning(pop)
/* called through pointers: MSVC reads a static naked function's asm and assumed ECX survives it (it doesn't) */
static int *(__cdecl *volatile p_open_orig)(const char *, int) = open_orig;
static int (__cdecl *volatile p_read_orig)(int *, DWORD *) = read_orig;
static int *__cdecl open_hook(const char *name, int where)
{
    int *s = p_open_orig(name, where);
    const char *b = name ? name : "";
    for (const char *p = b; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
    if (s && s == g_fix_stream) g_fix_stream = NULL;
    if (s && strstr(b, "-pre.ldf")) lg("level file: %s", b);    /* tests: which difficulty's file a mission read */
    for (size_t i = 0; s && i < sizeof LDF_FIXES / sizeof LDF_FIXES[0]; i++)
        if (!_stricmp(b, LDF_FIXES[i].file)) { g_fix_stream = s; g_fix_file = LDF_FIXES[i].file; g_fix_at = 0; break; }
    return s;
}
static int __cdecl read_hook(int *stream, DWORD *token)
{
    int r = p_read_orig(stream, token);
    if (!r || !stream || stream != g_fix_stream) return r;
    int at = g_fix_at++;
    for (size_t i = 0; i < sizeof LDF_FIXES / sizeof LDF_FIXES[0]; i++) {
        const struct ldf_fix *f = &LDF_FIXES[i];
        if (f->at != at || _stricmp(f->file, g_fix_file)) continue;
        char *text = (char *)&token[2];
        if (token[0] == 9) {
            if (strcmp(text, f->was)) { lg("data fix skipped (%s value %d is \"%s\"): %s", f->file, at, text, f->why); continue; }
            strcpy(text, f->now);
            token[1] = (DWORD)strlen(f->now);
        } else {
            if ((int)token[2] != atoi(f->was)) { lg("data fix skipped (%s value %d is %d): %s", f->file, at, (int)token[2], f->why); continue; }
            token[2] = (DWORD)atoi(f->now);
        }
        lg("data fix: %s", f->why);
    }
    return r;
}

/* Text inside the exe, fixed in place.  The two dino-info texts are RCDATA (17004 Kelly, 17009 Dilophosaurus) read
 * one string after another (0x446957), so they may grow into the resource's padding (zeros, checked). */
static const struct { DWORD at; const char *was; int nwas; const char *now; int nnow; const char *why; } TEXT_FIXES[] = {
#define T(s) s, sizeof s
    {0x477B6C, T("Unlicenced Copy"), T("Unlicensed Copy"), "\"Unlicensed Copy\""},
    {0x495DA7, T("has made her a valuable member of the team.\0info_kelly"),
               T("have made her a valuable member of the team.\0info_kelly"), "Kelly's info: \"have made her\""},
    {0x496248, T("scavenger,is actually"), T("scavenger, is actually"), "Dilophosaurus info: \"scavenger, is\""},
#undef T
};
static void fix_texts(void)
{
    for (size_t i = 0; i < sizeof TEXT_FIXES / sizeof TEXT_FIXES[0]; i++) {
        BYTE *p = (BYTE *)(UINT_PTR)TEXT_FIXES[i].at;
        int nw = TEXT_FIXES[i].nwas, nn = TEXT_FIXES[i].nnow, ok = !memcmp(p, TEXT_FIXES[i].was, (size_t)nw - 1);
        if (ok && p[nw - 1] && nn > nw) {
            /* the was text is the start of a longer string (Dilophosaurus): the rest moves down into the zeros */
            BYTE *end = p + nw - 1;
            while (ok && *end) end++;
            for (int k = 1; ok && k <= nn - nw; k++) ok = !end[k];
            if (ok) { memmove(p + nn - 1, p + nw - 1, (size_t)(end - (p + nw - 1)) + 1); memcpy(p, TEXT_FIXES[i].now, (size_t)nn - 1); }
        } else {
            BYTE *end = p + nw;                         /* the was text ends a string (Kelly) or is one (Unlicenced) */
            for (int k = 0; ok && k < nn - nw; k++) ok = !end[k];
            if (ok) memcpy(p, TEXT_FIXES[i].now, (size_t)nn);
        }
        lg(ok ? "text fix: %s" : "text fix skipped (bytes differ): %s", TEXT_FIXES[i].why);
    }
}

/* LoadStringA: slips in the string table (the developer: fix them, but not the Research Assistant / Graduate Student
 * names).  The game loads all its messages through 0x424600 -> LoadStringA. */
static const struct { UINT id; const char *now; } STRING_FIXES[] = {
    {82, "Try to collect any dinosaur eggs that you find.  Eggs that you don't hatch can be used in other levels and "
         "will add to your score!"},
    {99, "Try hatching some Dilophosaurs ('spitters') to reach the jeeps across the river."},
    {141, "You need to rescue Eddie from the hunters' camp."},
    {146, "You have built an Electronics Shed!  You can now build new structure types and upgrades."},
    {153, "You are using a mismatched version.  This program may not play properly.  Please re-install "
          "(%i.%i, %i.%i, %i.%i)"},
    {16006, "To cancel out of placing a building, click the right mouse button."},
    {16018, "The toughest dinosaur of all is the T-Rex, but the hunters' best weapons can still hurt him."},
};
static int WINAPI my_LoadStringA(HINSTANCE inst, UINT id, LPSTR buf, int len)
{
    for (size_t i = 0; buf && len > 0 && i < sizeof STRING_FIXES / sizeof STRING_FIXES[0]; i++)
        if (STRING_FIXES[i].id == id) {
            lstrcpynA(buf, STRING_FIXES[i].now, len);
            lg("string fix: %u", id);
            return (int)strlen(buf);
        }
    return LoadStringA(inst, id, buf, len);
}

/* Mission 2 shows the wrong place (the developer, 17 December 2026; same in the original in PCem and in a 1997 video).
 * The level2 class (normal, easy and medium Mission 2, also the developers' steve levels) marks cells explored
 * (map cell 0x42D590(map, x, y) + 3, bit 2) in a fixed triangle x >= 22, x + y >= 49: a rock out at sea in the
 * far corner.  The hint is meant to be the dock where the ship waits (objective "reach the dock"; level2-end.ldf
 * PROXSENSOR ID 0 at tile 20, 25).  Ours (the developer's call, tightened to the developer's sketch): x 18-22, y 26-27 below
 * the dock (10 cells: the pier's end and the ship).  Rows from the dock's up stay dark: the minimap shows
 * units in explored cells and three hunter scouts camp at 19-20, 22-24; the original hint gave no enemies away. */
#define CI_MAP_CELL 0x42D590
static BYTE *cell(void *map, int x, int y)           /* thiscall map, x, y (callee pops) */
{
    BYTE *r;
    __asm {
        push y
        push x
        mov ecx, map
        mov eax, CI_MAP_CELL
        call eax
        mov r, eax
    }
    return r;
}
static void __cdecl dock_reveal(BYTE *map)
{
    int w = *(int *)(map + 0x24), h = *(int *)(map + 0x28), n = 0;
    for (int y = 26; y <= 27; y++)                    /* below the dock's row: the scouts camp at 19-20, 22-24 */
        for (int x = 18; x <= 22; x++) {
            if (x >= w || y >= h) continue;
            cell(map, x, y)[3] |= 2;
            n++;
        }
    lg("mission 2: revealed %d cells round the dock (20, 25) instead of the corner", n);
}
static __declspec(naked) void dock_reveal_hook(void)
{
    __asm {
        pushad
        push edi                        ; the map
        call dock_reveal
        add esp, 4
        popad
        ret
    }
}

/* Allies help (the developer's requests, 17 December 2026; the original never does, see doc/chaosisland-oddities.md
 * "Team members don't help each other" and "Allies, range, and group strength").  A hit calls only the victim's
 * vtable +0xE4, and neither team members (0x423340) nor allied dinosaurs (0x418D20) have an enemy scan, so idle
 * allies watched a neighbour die.  Ours, after the victim's own (original) reaction:
 *   - the pool: living player units (side +0x2C = 1) whose +0xE4 is one of those two handlers, within
 *     CI_HELP_RANGE tiles of the victim (+0x14, +0x18): a screen is 14 x 14 tiles, so 7 each way;
 *   - only against hunters (side 2) and wild dinosaurs (side 3);
 *   - the group = the victim, allies already on this attacker (state +0xA4 2 or 0x12, target +0xB4), and idle allies
 *     (states 4, 5, 9, 10) with health 4 or more.  Busy ones (orders, work) carry on, so orders still win;
 *   - "can we win": each side's expected damage a swing = hit chance (stats +0x213, tenths) x the average of
 *     max(0, random(least 0x4504D0 .. most 0x4503E0) - armour 0x450200), the game's own hit (0x452B50).  We win if
 *     the attacker's health / our summed damage <= the swings it needs to get through all our health.  Enemies
 *     re-target (hit by someone new, or a closer unit), so joining a losing fight is how a helper dies: when we'd
 *     lose, the idle allies run (+0x11C) too (the developer's call);
 *   - the victim follows the group: from running to fighting when we'd win, from fighting this attacker to running
 *     when we'd lose (not under 4 health: it keeps the original's run).
 * No voice (the victim's own call is enough). */
#define CI_HELP_RANGE 7
#define CI_GAME_PTR 0x47BD20                    /* the game; +0x10 is its object list, linked by +0x0C */
#define CI_MOST_DAMAGE 0x4503E0                 /* fastcall unit, all three (with upgrades for the team) */
#define CI_LEAST_DAMAGE 0x4504D0
#define CI_ARMOUR 0x450200
#define CI_TEAM_HIT 0x423340
#define CI_ALLY_HIT 0x418D20
static int unit_stat(void *o, DWORD fn)
{
    int r;
    __asm {
        mov ecx, o
        mov eax, fn
        call eax
        mov r, eax
    }
    return r;
}
static int is_ally(const BYTE *o)                /* a player unit that fights: team member or allied dinosaur */
{
    if (o[0x2C] != 1) return 0;                  /* (the game reads +0x2C on everything in the list) */
    DWORD hit = ((const DWORD *)*(const DWORD *)o)[0xE4 / 4];
    return hit == CI_TEAM_HIT || hit == CI_ALLY_HIT;
}
static double swing_damage(BYTE *game, void *by, void *on)   /* expected damage of one swing */
{
    int hit = game[0x213 + ((BYTE *)by)[0x88] * 0x18];
    int lo = unit_stat(by, CI_LEAST_DAMAGE), hi = unit_stat(by, CI_MOST_DAMAGE), arm = unit_stat(on, CI_ARMOUR);
    if (hit > 10) hit = 10;
    if (hi < lo) { int t = hi; hi = lo; lo = t; }
    double sum = 0;
    for (int d = lo; d <= hi; d++) if (d > arm) sum += d - arm;
    return sum / (hi - lo + 1) * hit / 10.0;
}
static void vcall1(void *o, DWORD off, void *arg)  /* thiscall o->vtable[off](arg) */
{
    __asm {
        push arg
        mov ecx, o
        mov eax, [ecx]
        add eax, off
        call dword ptr [eax]
    }
}
#define HP(o) (*(int *)((BYTE *)(o) + 0x48))
#define STATE(o) (*(int *)((BYTE *)(o) + 0xA4))
#define TARGET(o) (*(BYTE **)((BYTE *)(o) + 0xB4))
/* The shared rally.  `at` is where it happens (the hit unit, the hit building, or the thief); `victim` is the hit
 * fighter, or NULL for a building or a theft.  Without a fighting victim nobody is in danger yet, so when the group
 * would lose, nobody moves (running would only pull allies away; the developer's run rule is for a fight we're in). */
static void rally(BYTE *at, BYTE *victim, BYTE *attacker, const char *what)
{
    BYTE *game = *(BYTE **)CI_GAME_PTR;
    if (!game || !attacker || HP(attacker) <= 0 || (victim && HP(victim) <= 0)) return;
    if (attacker[0x2C] != 2 && attacker[0x2C] != 3) return;      /* hunters and wild dinosaurs only */
    int vx = *(int *)(at + 0x14), vy = *(int *)(at + 0x18);
    BYTE *join[32];
    int njoin = 0, ngroup = 0;
    double ours = 0, theirs, wipe = 0;                          /* wipe: the attacker's swings to get through us all */
    if (victim) {
        ngroup = 1;
        ours = swing_damage(game, victim, attacker);
        theirs = swing_damage(game, attacker, victim);
        wipe = theirs > 0 ? HP(victim) / theirs : 1e9;
    }
    for (BYTE *o = *(BYTE **)(game + 0x10); o; o = *(BYTE **)(o + 0x0C)) {
        if (o == victim || HP(o) <= 0 || !is_ally(o)) continue;
        if (abs(*(int *)(o + 0x14) - vx) > CI_HELP_RANGE || abs(*(int *)(o + 0x18) - vy) > CI_HELP_RANGE) continue;
        int s = STATE(o), on_it = (s == 2 || s == 0x12) && TARGET(o) == attacker;
        int idle = (s == 4 || s == 5 || s == 9 || s == 10) && HP(o) >= 4;
        if (!on_it && !idle) continue;
        if (idle && njoin < 32) join[njoin++] = o;
        ngroup++;
        ours += swing_damage(game, o, attacker);
        theirs = swing_damage(game, attacker, o);
        wipe += theirs > 0 ? HP(o) / theirs : 1e9;
    }
    double kill = ours > 0 ? HP(attacker) / ours : 1e9;
    int win = ngroup && kill <= wipe;
    int flip = 0;
    if (victim) {
        int vs = STATE(victim);
        if (HP(victim) >= 4 && TARGET(victim) == attacker &&
            ((win && vs == 3) || (!win && (vs == 2 || vs == 0x12)))) flip = 1;
    }
    if (!victim && !win) njoin = 0;                             /* nobody in danger: stay put */
    if (!njoin && !flip) return;                                /* nothing changes: no log (every swing lands here) */
    lg("allies: type %d (side %d, health %d) %s type %d at (%d, %d); group of %d kills it in %.1f swings, it gets "
       "through them in %.1f: %d idle %s%s", attacker[0x88], attacker[0x2C], HP(attacker), what, at[0x88], vx, vy,
       ngroup, kill, wipe, njoin, win ? "join in" : "run", flip ? (win ? ", victim fights" : ", victim runs") : "");
    for (int i = 0; i < njoin; i++) vcall1(join[i], win ? 0x118 : 0x11C, attacker);
    if (flip) vcall1(victim, win ? 0x118 : 0x11C, attacker);
}
static void __cdecl ally_help(BYTE *victim, BYTE *attacker)
{
    rally(victim, victim, attacker, "hit");
}

/* Buildings (the developer's request, 17 December 2026).  All 22 structure classes share hit handler 0x40F790, which only
 * flashes the building (+0x50 = 10, +0xA0); hunters go after player structures on their own (+0x128 0x42A970,
 * state 6).  Ours: a player building (side 1) hit by a hunter or wild dinosaur rallies allies within a screen of it.
 * Hooked on its first two instructions (mov eax, [ecx]; mov byte [ecx + 0x50], 10). */
#define CI_BUILDING_HIT 0x40F790
static void __cdecl building_help(BYTE *building, BYTE *attacker)
{
    if (building[0x2C] == 1) rally(building, NULL, attacker, "attacks building");
}
/* The base camp is its own class (vtable 0x466B20) with its own hit handler 0x40FA50: an alarm sample (0x48D420)
 * every 20th hit while it's off screen, and the flash.  Same rally.  It starts push ebx; push esi; mov esi, ecx;
 * push edi and ends ret 4, like the team's, so the same hook shape (original first). */
#define CI_CAMP_HIT 0x40FA50
static __declspec(naked) void camp_hit_orig(void)
{
    __asm {
        push ebx
        push esi
        mov esi, ecx
        push edi
        push CI_CAMP_HIT + 5
        ret
    }
}
static __declspec(naked) void camp_hit_hook(void)
{
    __asm {
        push ecx
        push dword ptr [esp + 8]
        call camp_hit_orig
        pop ecx
        push dword ptr [esp + 4]
        push ecx
        call building_help
        add esp, 8
        ret 4
    }
}
static __declspec(naked) void building_hit_hook(void)
{
    __asm {
        push ecx
        push dword ptr [esp + 8]        ; the attacker
        push ecx                        ; the building
        call building_help
        add esp, 8
        pop ecx
        mov eax, [ecx]                  ; the instructions the jump replaced
        mov byte ptr [ecx + 0x50], 10
        push CI_BUILDING_HIT + 6        ; call [eax + 0xA0]; ret 4
        ret
    }
}

/* The baby T-rex (the developer's request, 17 December 2026; doc/chaosisland-oddities.md "The baby T-rex and hunters").
 * Scouts, riflemen, and two more hunter classes take it to their base when they can; nothing in the original reacts.
 * Ours: every hunter tick (0x429540, shared by all hunter classes) checks for cargo kind +0x9C = 0x18 (the baby)
 * with an amount at +0xA0, and about once a second rallies allies within a screen of the thief (the group check;
 * a theft endangers nobody, so a losing group stays put).  Killing the thief drops the baby (0x451850).  Repeated
 * because the game's chase state gives up after a few steps. */
#define CI_HUNTER_TICK 0x429540
static void __cdecl hunter_tick(BYTE *h)
{
    static BYTE *last_thief;
    static DWORD next;
    static long test_ms = -2;                   /* CI_TEST_THEFT=MS (tests): after MS, the first hunter that can take */
    if (test_ms == -2) {                        /* things (+0x12C 0x42A710) and comes within 6 tiles of an ally gets */
        const char *e = getenv("CI_TEST_THEFT");/* the baby as cargo, as if it had stolen it */
        test_ms = e ? atol(e) : -1;
    }
    if (test_ms >= 0 && (long)ci_ms() >= test_ms && h[0x2C] == 2 && HP(h) > 0 &&
        ((const DWORD *)*(const DWORD *)h)[0x12C / 4] == 0x42A710) {
        BYTE *game = *(BYTE **)CI_GAME_PTR;
        for (BYTE *o = game ? *(BYTE **)(game + 0x10) : NULL; o; o = *(BYTE **)(o + 0x0C))
            if (is_ally(o) && HP(o) > 0 && abs(*(int *)(o + 0x14) - *(int *)(h + 0x14)) <= 6 &&
                abs(*(int *)(o + 0x18) - *(int *)(h + 0x18)) <= 6) {
                *(int *)(h + 0x9C) = 0x18;
                *(int *)(h + 0xA0) = 1;
                lg("CI_TEST_THEFT: hunter type %d at (%d, %d) now carries the baby", h[0x88],
                   *(int *)(h + 0x14), *(int *)(h + 0x18));
                test_ms = -1;
                break;
            }
    }
    static long raid_ms = -2;                   /* CI_TEST_RAID=MS (tests): after MS, the first foot hunter attacks */
    if (raid_ms == -2) {                        /* the nearest player building */
        const char *e = getenv("CI_TEST_RAID");
        raid_ms = e ? atol(e) : -1;
    }
    if (raid_ms >= 0 && (long)ci_ms() >= raid_ms && h[0x2C] == 2 && HP(h) > 0 &&
        ((const DWORD *)*(const DWORD *)h)[0x12C / 4] == 0x42A710) {
        BYTE *game = *(BYTE **)CI_GAME_PTR, *best = NULL;
        int bd = 1 << 30;
        for (BYTE *o = game ? *(BYTE **)(game + 0x10) : NULL; o; o = *(BYTE **)(o + 0x0C))
            if (o[0x2C] == 1 && HP(o) > 0 && (((const DWORD *)*(const DWORD *)o)[0xE4 / 4] == CI_BUILDING_HIT ||
                                               ((const DWORD *)*(const DWORD *)o)[0xE4 / 4] == CI_CAMP_HIT)) {
                int d = abs(*(int *)(o + 0x14) - *(int *)(h + 0x14)) + abs(*(int *)(o + 0x18) - *(int *)(h + 0x18));
                int guarded = 0;                /* only buildings with an ally within 5 tiles (in rally range) */
                for (BYTE *a = *(BYTE **)(game + 0x10); a && !guarded; a = *(BYTE **)(a + 0x0C))
                    guarded = is_ally(a) && HP(a) > 0 && abs(*(int *)(a + 0x14) - *(int *)(o + 0x14)) <= 5 &&
                              abs(*(int *)(a + 0x18) - *(int *)(o + 0x18)) <= 5;
                if (guarded && d < bd && d <= 8) { bd = d; best = o; }  /* close: the chase gives up on long walks */
            }
        if (best) {
            lg("CI_TEST_RAID: hunter type %d at (%d, %d) sent at building type %d at (%d, %d)", h[0x88],
               *(int *)(h + 0x14), *(int *)(h + 0x18), best[0x88], *(int *)(best + 0x14), *(int *)(best + 0x18));
            vcall1(h, 0x118, best);
            raid_ms = -1;                       /* once; until then, wait for a hunter that close */
        }
    }
    if (h[0x2C] != 2 || *(int *)(h + 0x9C) != 0x18 || *(int *)(h + 0xA0) <= 0 || HP(h) <= 0) return;
    if (h != last_thief) {
        lg("baby T-rex: taken by hunter type %d at (%d, %d)", h[0x88], *(int *)(h + 0x14), *(int *)(h + 0x18));
        last_thief = h;
        next = 0;
    }
    DWORD now = GetTickCount();
    if (now < next) return;
    next = now + 1000;
    rally(h, NULL, h, "carries off the baby T-rex near");
}
static __declspec(naked) void hunter_tick_hook(void)
{
    __asm {
        pushad
        push ecx
        call hunter_tick
        add esp, 4
        popad
        push ecx                        ; the instructions the jump replaced
        push ebx
        push ebp
        push esi
        push edi
        push CI_HUNTER_TICK + 5
        ret
    }
}
/* team member (0x423340) or allied dinosaur (0x418D20) hit: both start push ebx; push esi; mov esi, ecx; push edi.
 * The original handler runs first (the victim's own reaction and voice), then ally_help. */
static __declspec(naked) void team_hit_orig(void)
{
    __asm {
        push ebx
        push esi
        mov esi, ecx
        push edi
        push CI_TEAM_HIT + 5
        ret
    }
}
static __declspec(naked) void ally_hit_orig(void)
{
    __asm {
        push ebx
        push esi
        mov esi, ecx
        push edi
        push CI_ALLY_HIT + 5
        ret
    }
}
static __declspec(naked) void team_hit_hook(void)
{
    __asm {
        push ecx                        ; the victim; [esp + 8] is now the attacker
        push dword ptr [esp + 8]
        call team_hit_orig              ; thiscall, pops its argument
        pop ecx
        push dword ptr [esp + 4]        ; the attacker
        push ecx
        call ally_help
        add esp, 8
        ret 4
    }
}
static __declspec(naked) void ally_hit_hook(void)
{
    __asm {
        push ecx
        push dword ptr [esp + 8]
        call ally_hit_orig
        pop ecx
        push dword ptr [esp + 4]
        push ecx
        call ally_help
        add esp, 8
        ret 4
    }
}

/* Music switched off came back (Laprad's review, 1997; our fix, 13 December 2026).  The one music player is
 * game 0x47BD18 + 0x11FE0; its play (0x40BFD0, fastcall, returns 1) resumes when paused (state +0x408 = 3) or
 * starts a track.  Only the volume routine 0x4260A0 checks the setting (game +0x25, 0x47BD3D: 1 = off, where it
 * stops the music); everything else just plays: the pause/resume pair round the character info dialog
 * (0x41EB59 / 0x41EDDB via 0x426020), 0x426050's five callers, the main menu (0x44417E).  So after any of them
 * the music was back.  Ours: play does nothing while the setting is off. */
#define CI_MUSIC_SETTING 0x47BD3D
#define CI_MUSIC_PLAY 0x40BFD0
static __declspec(naked) void music_play_hook(void)
{
    __asm {
        cmp byte ptr ds:[CI_MUSIC_SETTING], 1
        jne play
        mov eax, 1
        ret
    play:
        push -1                         ; the two instructions the jump replaced
        push 0x46251B
        mov eax, CI_MUSIC_PLAY + 7
        jmp eax
    }
}

/* Every non-positional sample goes through 0x425D60 (thiscall game, sample; sample[0] = its DirectSound
 * buffer).  sfx_seen runs first: CI_SNDTRACE=1 logs who asked for what (voice hunting, 13 December 2026). */
#define CI_SFX_PLAY 0x425D60
static int g_sndtrace = -1;
static void __cdecl sfx_seen(DWORD from, void **sample)
{
    if (g_sndtrace < 0) g_sndtrace = getenv("CI_SNDTRACE") != NULL;
    if (g_sndtrace) lg("sfx from %08lX sample %p buffer %p", (unsigned long)(from - 5), (void *)sample, sample ? sample[0] : NULL);
    if (g_sndtrace > 0 && sample)               /* which global slot holds it (sound tables near 0x48D378) */
        for (DWORD *p = (DWORD *)0x48C000; p < (DWORD *)0x490000; p++)
            if (*p == (DWORD)(UINT_PTR)sample) lg("  sample %p is in slot %08lX", (void *)sample, (unsigned long)(UINT_PTR)p);
}

/* One voice at a time (the developer's request, 17 December 2026; the original lets voices pile up).
 * Click voices: select 0x41E3CF, drag-select 0x41E579, order 0x42D49C (each plays the unit's vfunc +0xB8 / +0xBC
 * sample).  Mission speech: the level trigger object's own line (0x403C65, field +0x50; Sarah's "Hey there! What
 * took you so long?" in Mission 1, the developer's trace) and a unit joining the team (0x403869).  Also priority, for
 * team members only (unit in esi, type byte +0x88 <= 5: EDDIE MALCOLM NICK SARAH KELLY GRADSTUDENT, name table
 * 0x4771D0; dinosaurs and hunters follow): "I'm under attack" (0x423435, slot 0x48D458 + type * 0x2C, off screen
 * only) and the death cry (0x452A0A, positional, slot 0x48D45C + type * 0x2C).  Both found by the developer's traced
 * Mission 2 play, 17 December 2026.
 * A click voice is dropped while any voice still plays; mission speech stops a click voice and is never cut off
 * by one.  Everything else (effects, buttons) plays as before.  Calls are return addresses - 5. */
static void *g_voice_buf;                       /* IDirectSoundBuffer of the last voice played */
static int g_voice_speech;                      /* it was mission speech */
static int buf_playing(void *buf)              /* the buffer may have been released since: ci_ds_playing looks */
{                                               /* it up among the live ones (17 December 2026 fix) */
    return buf ? ci_ds_playing(buf) : 0;
}
static int __cdecl sfx_gate(DWORD from, void **sample, const BYTE *unit)
{
    sfx_seen(from, sample);
    from -= 5;
    int click = from == 0x41E3CF || from == 0x41E579 || from == 0x42D49C;
    int speech = from == 0x403C65 || from == 0x403869 ||
                 ((from == 0x423435 || from == 0x452A0A) && unit && unit[0x88] <= 5);
    if ((!click && !speech) || !sample || !sample[0]) return 1;
    int busy = buf_playing(g_voice_buf);
    if (click) {
        if (busy) {
            if (g_sndtrace) lg("voice from %08lX dropped: a voice is still playing", (unsigned long)from);
            return 0;
        }
    } else if (busy && !g_voice_speech && g_voice_buf != sample[0]) {
        ci_ds_stop(g_voice_buf);                /* stop the click voice */
        if (g_sndtrace) lg("mission speech from %08lX stops the click voice", (unsigned long)from);
    }
    if (speech && busy && g_voice_speech && g_voice_buf != sample[0])
        return 1;                               /* speech over speech: both play (as the original); keep the first tracked */
    g_voice_buf = sample[0];
    g_voice_speech = speech;
    return 1;
}
static __declspec(naked) void sfx_play_hook(void)
{
    __asm {
        pushad                          ; 32 bytes: return address at esp+32, sample at esp+36, saved esi at esp+4
        mov eax, esp
        push dword ptr [eax + 4]        ; esi: the unit, at the unit sites
        push dword ptr [eax + 36]
        push dword ptr [eax + 32]
        call sfx_gate
        add esp, 12
        test eax, eax
        popad                           ; (keeps the flags)
        jnz play
        ret 4                           ; dropped: thiscall, one argument
    play:
        sub esp, 8                      ; the three instructions the jump replaced
        push ebx
        push esi
        push edi
        push CI_SFX_PLAY + 6
        ret
    }
}

#define CI_SFX_PLAY3D 0x425E30
static __declspec(naked) void sfx_play3d_hook(void)
{
    __asm {
        pushad                          ; no click sites here, so never dropped: only tracks/stops voices
        mov eax, esp
        push dword ptr [eax + 4]
        push dword ptr [eax + 36]
        push dword ptr [eax + 32]
        call sfx_gate
        add esp, 12
        popad
        sub esp, 0xC                   ; the two instructions the jump replaced
        mov al, byte ptr [ecx + 0x24]
        push CI_SFX_PLAY3D + 6
        ret
    }
}

/* Number keys for teams. The game's map view owns these keystrokes. Let it
 * handle them as usual in a dialog, during a drag, or while typing a cheat.
 * Keep IDs only. On recall we look up living units in the current level, so
 * a fallen team member or an object that has since been freed isn't touched. */
static int typing_in_view(BYTE *v)
{
    void **box = *(void ***)(v + 0x4B8);
    return box && ((int (__fastcall *)(void *))(*(void ***)box)[0x24 / 4])(box);
}

static int groupable(BYTE *o)
{
    /* Same eligibility as the selection box at 0x41E51C: our team and tame
     * dinosaurs, alive and selectable. Excludes buildings, markers and eggs. */
    return is_ally(o) && HP(o) > 0 && o[0x4E];
}

typedef struct { int count, capacity; DWORD *ids; } unit_group;
static unit_group g_groups[10];

/* Save/Load can keep the map view, and the allocator can reuse addresses.
 * A new world (0x42BA20) always constructs the list at +0x18, both on a
 * fresh mission and on restore (0x43D2D0). Clear the slots at that point. */
static void *__fastcall group_init(void *list)
{
    for (int i = 0; i < 10; i++) g_groups[i].count = 0;
    return ((void *(__fastcall *)(void *))0x40A920)(list);
}

static void group_key(int slot, int store, int add)
{
    BYTE *game = *(BYTE **)CI_GAME_PTR;
    if (!game) return;
    unit_group *g = &g_groups[slot];
    int found = 0;
    if (store) g->count = 0;
    for (BYTE *o = *(BYTE **)(game + 0x10); o; o = *(BYTE **)(o + 0x0C)) {
        if (!groupable(o)) continue;
        DWORD id = *(DWORD *)(o + 0x28);
        if (store) {
            if (!(*(DWORD *)(o + 0x30) & 1)) continue;
            if (g->count == g->capacity) {
                int capacity = g->capacity + 16;
                DWORD *ids = realloc(g->ids, capacity * sizeof *ids);
                if (!ids) { g->count = 0; lg("group %d: out of memory", slot); return; }
                g->capacity = capacity;
                g->ids = ids;
            }
            g->ids[g->count++] = id;
            continue;
        }
        int k = 0;
        while (k < g->count && g->ids[k] != id) k++;
        if (k == g->count) continue;
        /* Use the game's own clear and select calls (0x41E58E, 0x41E5A5),
         * keeping its list and on-screen selection marks in sync. Calling
         * a thiscall function via fastcall leaves the second register unused. */
        if (!found && !add) ((void (__fastcall *)(void *))0x42CF70)(game);
        if (!(*(DWORD *)(o + 0x30) & 1)) ((void (__fastcall *)(void *, void *, void *))0x42CFC0)(game, NULL, o);
        found++;
    }
    lg("group %d: %s %d", slot, store ? "stored" : add ? "added" : "recalled", store ? g->count : found);
}

typedef void (__fastcall *view_keys)(BYTE *, void *, DWORD, DWORD, DWORD, DWORD);
static void __fastcall number_key(BYTE *v, void *unused, DWORD key, DWORD up, DWORD a, DWORD b)
{
    if (key >= '0' && key <= '9' && !up && ci_GetKeyState(VK_MENU) >= 0 &&
        !*(int *)(*(BYTE **)(v + 4) + 0x2D0) && !*(int *)(v + 0x478) && !*(int *)(v + 0x488) &&
        !typing_in_view(v))
        group_key((int)(key - '0'), ci_GetKeyState(VK_CONTROL) < 0, ci_GetKeyState(VK_SHIFT) < 0);
    ((view_keys)0x41D8F0)(v, unused, key, up, a, b);
}

/* --- scrolling the map with the arrow keys and WASD (ours, the developer's request 18 December 2026) -------------------
 * The game only scrolls when the pointer is within 10 pixels of an edge: once a frame 0x421270 (fastcall, the map
 * view) sets the view's direction (+0x494: 0 up, 1 up-right, ... clockwise, 7 up-left) and its "scrolling" flag
 * (+0x490), and 0x420E50 then moves at the player's scroll speed until the map is back on a whole tile.  Ours sets
 * the same two from the keys, under the same conditions (not while scrolling, no dialog at +4 -> +0x2D0, no drag
 * or order under way at +0x478 / +0x488), so speed, limits, and redraw are the game's; no key = the edge as before.
 * In a mission the game has no use for those letters by themselves.  Its cheat box (view +0x4B8, visible = vtable
 * +0x24) takes typing, and X + Shift + Ctrl + S opens it: no key scrolling then, nor with Ctrl or Alt.
 * settings.ini keyscroll=0 turns it off. */
#define CI_EDGE_SCROLL 0x421270
static int g_key_pan;                               /* the scroll under way was started by a key */

static int key_down(int a, int b) { return ci_GetAsyncKeyState(a) < 0 || ci_GetAsyncKeyState(b) < 0; }

static void __fastcall view_pan(BYTE *v)
{
    static const signed char dir_of[3][3] = {{7, 0, 1}, {6, -1, 2}, {5, 4, 3}};   /* [down + 1][right + 1] */
    static int on = -1;
    if (on < 0) on = ci_setting_get("keyscroll", 1) != 0;
    if (*(int *)(v + 0x490)) return;                /* still moving to the next tile: the original does nothing too */
    g_key_pan = 0;
    if (on && !*(int *)(*(BYTE **)(v + 4) + 0x2D0) && !*(int *)(v + 0x478) && !*(int *)(v + 0x488)
        && !key_down(VK_CONTROL, VK_MENU)) {
        int right = key_down(VK_RIGHT, 'D') - key_down(VK_LEFT, 'A');
        int down = key_down(VK_DOWN, 'S') - key_down(VK_UP, 'W');
        int dir = dir_of[down + 1][right + 1];
        if (dir >= 0) {
            if (!typing_in_view(v)) {
                *(int *)(v + 0x494) = dir;
                *(int *)(v + 0x490) = 1;
                g_key_pan = 1;
                return;
            }
        }
    }
    ((void (__fastcall *)(BYTE *))CI_EDGE_SCROLL)(v);
}

/* 0x41F460 shows the edge-scroll arrow instead of the pointer while the view scrolls; not for a key's scroll,
 * where the pointer can be anywhere */
static __declspec(naked) void pan_pointer_hook(void)
{
    __asm {
        mov eax, [esi + 0x490]
        cmp g_key_pan, 0
        je done
        xor eax, eax
    done:
        ret
    }
}

static void set_jump(DWORD at, void *to)
{
    for (size_t i = 0; i < sizeof PATCHES / sizeof PATCHES[0]; i++)
        if (PATCHES[i].at == at) {
            DWORD rel = (DWORD)(UINT_PTR)to - (at + 5);
            memcpy(PATCHES[i].now + 1, &rel, 4);
        }
}

static void set_music_hook(void)
{
    set_jump(CI_MUSIC_PLAY, music_play_hook);
    set_jump(CI_SFX_PLAY, sfx_play_hook);
    set_jump(CI_SFX_PLAY3D, sfx_play3d_hook);
    set_jump(0x403E45, dock_reveal_hook);           /* a call (E8): same displacement rule */
    set_jump(CI_TEAM_HIT, team_hit_hook);
    set_jump(CI_ALLY_HIT, ally_hit_hook);
    set_jump(CI_BUILDING_HIT, building_hit_hook);
    set_jump(CI_CAMP_HIT, camp_hit_hook);
    set_jump(CI_HUNTER_TICK, hunter_tick_hook);
    set_jump(0x420B73, (void *)view_pan);           /* calls (E8): same displacement rule */
    set_jump(0x41F476, pan_pointer_hook);
    set_jump(CI_WORLD_INIT, group_init);
    set_jump(CI_OPEN_FILE, open_hook);
    set_jump(CI_READ_VALUE, read_hook);
}

static void set_frame_ms(int ms)
{
    PATCHES[1].now[2] = (BYTE)ms;
    PATCHES[0].now[2] = (BYTE)(ms + 1);
    lg("frame cap: %d ms (%.1f frames a second)", ms, 1000.0 / ms);
}

static void patch_game(void)
{
    set_music_hook();
    /* settings.ini enhancedai=0: allies behave as in the original, i.e. none of the five hooks behind "Allies help"
     * go in (the developer's request, 18 December 2026).  Everything else here stays. */
    static const DWORD ai[] = {CI_TEAM_HIT, CI_ALLY_HIT, CI_BUILDING_HIT, CI_CAMP_HIT, CI_HUNTER_TICK};
    int enhanced = ci_setting_get("enhancedai", 1) != 0;
    int groups = ci_setting_get("groups", 1) != 0;
    lg("settings: %s", enhanced ? "enhanced AI (allies help each other)" : "original AI");
    for (size_t i = 0; i < sizeof PATCHES / sizeof PATCHES[0]; i++) {
        BYTE *p = (BYTE *)(UINT_PTR)PATCHES[i].at;
        int skip = 0;
        for (size_t k = 0; !enhanced && k < sizeof ai / sizeof ai[0]; k++) skip |= PATCHES[i].at == ai[k];
        if (skip) continue;
        if (!groups && (PATCHES[i].at == CI_WORLD_INIT || PATCHES[i].at == CI_VIEW_KEYS)) continue;
        if (PATCHES[i].at == CI_VIEW_KEYS) {
            view_keys handler = number_key;
            memcpy(PATCHES[i].now, &handler, sizeof handler);
        }
        if (memcmp(p, PATCHES[i].was, (size_t)PATCHES[i].n)) {
            if (PATCHES[i].at == CI_WORLD_INIT) groups = 0;
            lg("patch %08lX skipped: bytes differ", (unsigned long)PATCHES[i].at);
            continue;
        }
        memcpy(p, PATCHES[i].now, (size_t)PATCHES[i].n);
        lg("patch %08lX: %s", (unsigned long)PATCHES[i].at, PATCHES[i].why);
    }
    fix_texts();
}

#endif

/* the game ends with ExitProcess: finish the --record video first */
static void WINAPI my_ExitProcess(UINT code)
{
    lg("ExitProcess(%u)", code);
    ci_record_stop();
    ExitProcess(0);         /* Chaos Island ends with 1 when all is well; the launcher takes others than 0 as a crash */
}

/* --for MS: end the run then (tests; a killed run leaves an unplayable video) */
static DWORD WINAPI quit_thread(void *arg)
{
    Sleep((DWORD)(UINT_PTR)arg);
    lg("--for: time is up");
    ci_record_stop();
    ExitProcess(0);                                 /* never returns */
}

static int WINAPI my_MessageBoxA(HWND w, LPCSTR text, LPCSTR cap, UINT type)
{
    lg("MessageBox \"%s\": \"%s\" (type %#x)", cap ? cap : "", text ? text : "", type);
    return g_msgbox ? MessageBoxA(w, text, cap, type) : IDOK;
}

/* --- ours: DirectX entry points ---------------------------------------------------------------------------- */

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

/* --- the settings folder and the saved registry ----------------------------------------------------------- */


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
    _snprintf(out, n, "%s\\ChaosBumps\\" GAME_FOLDER, app);
    CreateDirectoryA(out, NULL);
    _snprintf(out, n, "%s\\ChaosBumps\\" GAME_FOLDER "\\%s", app, name);
}

/* settings.ini: NAME=NUMBER lines, ours (interlaced, mouselock); a set rewrites the file keeping the others */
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

/* The values the game writes (options, volumes, the next tip, ...) are kept in registry.reg in the settings
 * folder, in REGEDIT4 form under the key the original used, so an export from an original install reads too.
 * Saved after every write; the host's own values (paths, PID) are never saved or loaded. */
#define REG_FILE "registry.reg"
#define REG_KEY "[HKEY_LOCAL_MACHINE\\SOFTWARE\\DreamWorks Interactive\\" GAME_FOLDER "]"

static int host_owned(const char *name)
{
    return !_stricmp(name, "Installed Directory") || !_stricmp(name, "Data Drive") || !_stricmp(name, "PID");
}

static void reg_save(void)
{
    char p[MAX_PATH + 64], tmp[MAX_PATH + 72];
    ci_settings_file(REG_FILE, p, sizeof p);
    if (!p[0]) return;
    _snprintf(tmp, sizeof tmp, "%s.new", p);
    FILE *f = fopen(tmp, "w");
    if (!f) { lg("registry: can't write %s", tmp); return; }
    fprintf(f, "REGEDIT4\n\n%s\n", REG_KEY);
    for (int i = 0; i < g_nreg; i++) {
        regval *v = &g_reg[i];
        if (host_owned(v->name)) continue;
        fprintf(f, "\"%s\"=", v->name);
        if (v->type == REG_DWORD && v->n == 4)
            fprintf(f, "dword:%08lx\n", (unsigned long)*(DWORD *)v->data);
        else if (v->type == REG_SZ) {
            fputc('"', f);
            for (DWORD k = 0; k < v->n && v->data[k]; k++) {
                if (v->data[k] == '"' || v->data[k] == '\\') fputc('\\', f);
                fputc(v->data[k], f);
            }
            fputs("\"\n", f);
        } else {
            fprintf(f, v->type == REG_BINARY ? "hex:" : "hex(%lx):", (unsigned long)v->type);
            for (DWORD k = 0; k < v->n; k++) fprintf(f, k ? ",%02x" : "%02x", v->data[k]);
            fputc('\n', f);
        }
    }
    fputc('\n', f);
    int bad = ferror(f);
    fclose(f);
    if (bad || !MoveFileExA(tmp, p, MOVEFILE_REPLACE_EXISTING)) lg("registry: can't save %s", p);
}

static void reg_load(void)
{
    char p[MAX_PATH + 64], line[1600];
    ci_settings_file(REG_FILE, p, sizeof p);
    FILE *f = p[0] ? fopen(p, "r") : NULL;
    if (!f) { lg("registry: none saved yet (%s)", p); return; }
    int inkey = 0, n = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[') { inkey = !_stricmp(line, REG_KEY); continue; }
        if (!inkey || line[0] != '"') continue;
        char name[64], *q = strchr(line + 1, '"');
        if (!q || q[1] != '=' || q - line - 1 >= (int)sizeof name) continue;
        memcpy(name, line + 1, (size_t)(q - line - 1));
        name[q - line - 1] = 0;
        const char *val = q + 2;
        if (host_owned(name)) continue;
        if (!_strnicmp(val, "dword:", 6)) {
            DWORD d = strtoul(val + 6, NULL, 16);
            reg_set(name, REG_DWORD, &d, 4);
        } else if (val[0] == '"') {
            char s[512]; size_t k = 0;
            for (const char *c = val + 1; *c && *c != '"' && k < sizeof s - 1; c++) {
                if (*c == '\\' && c[1]) c++;
                s[k++] = *c;
            }
            s[k] = 0;
            reg_set(name, REG_SZ, s, (DWORD)k + 1);
        } else if (!_strnicmp(val, "hex", 3)) {
            DWORD type = REG_BINARY;
            const char *c = val + 3;
            if (*c == '(') { type = strtoul(c + 1, NULL, 16); c = strchr(c, ')'); if (!c) continue; c++; }
            if (*c++ != ':') continue;
            BYTE b[512]; DWORD k = 0;
            while (*c && k < sizeof b) { b[k++] = (BYTE)strtoul(c, (char **)&c, 16); if (*c == ',') c++; }
            reg_set(name, type, b, k);
        } else continue;
        n++;
    }
    fclose(f);
    lg("registry: %d values from %s", n, p);
}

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
    reg_save();
    return ERROR_SUCCESS;
}

/* --- saved games: kept in the settings folder -----------------------------------------------------------------
 * The game keeps SAVEGAME.NNN in "Installed Directory" (writer 0x43C7E0, lister 0x43BEBE: FindFirstFile on
 * SAVEGAME.*, then CreateFile on each).  Ours go to the settings folder, as Mutant's do, so removing an imported
 * game keeps them.  savegame.ldf is a page in the archives, not a save. */

static int is_save(const char *base)
{
    if (_strnicmp(base, "SAVEGAME.", 9)) return 0;
    const char *ext = base + 9;
    if (!strcmp(ext, "*")) return 1;                  /* the game's directory search */
    size_t digits = strspn(ext, "0123456789");         /* writer uses %03i */
    return digits >= 3 && !ext[digits];
}

static const char *redirect(const char *name, char *p, size_t n)
{
    const char *base = name ? name + strlen(name) : NULL;
    while (base && base > name && base[-1] != '\\' && base[-1] != '/' && base[-1] != ':') base--;
    if (!base || !is_save(base)) return name;
    ci_settings_file(base, p, n);
    if (!p[0]) return name;
    if (g_trace) lg("%s -> %s", name, p);
    return p;
}

static HANDLE WINAPI my_CreateFileA(LPCSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp,
                                    DWORD flags, HANDLE tmpl)
{
    char p[MAX_PATH + 64];
    return CreateFileA(redirect(name, p, sizeof p), acc, share, sa, disp, flags, tmpl);
}

static BOOL WINAPI my_DeleteFileA(LPCSTR name) { char p[MAX_PATH + 64]; return DeleteFileA(redirect(name, p, sizeof p)); }

static DWORD WINAPI my_GetFileAttributesA(LPCSTR name)
{
    char p[MAX_PATH + 64];
    return GetFileAttributesA(redirect(name, p, sizeof p));
}

/* Only the load/save list uses SAVEGAME.*. Don't offer a backup or a folder
 * as a slot, even if a backup still has a valid save header. */
static int save_entry(const WIN32_FIND_DATAA *d)
{
    return !(d->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && is_save(d->cFileName);
}

static HANDLE g_save_search = INVALID_HANDLE_VALUE;
static BOOL WINAPI my_FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA d)
{
    while (FindNextFileA(h, d))
        if (h != g_save_search || save_entry(d)) return TRUE;
    return FALSE;
}

static BOOL WINAPI my_FindClose(HANDLE h)
{
    if (h == g_save_search) g_save_search = INVALID_HANDLE_VALUE;
    return FindClose(h);
}

static HANDLE WINAPI my_FindFirstFileA(LPCSTR name, LPWIN32_FIND_DATAA d)
{
    char p[MAX_PATH + 64];
    const char *path = redirect(name, p, sizeof p);
    HANDLE h = FindFirstFileA(path, d);
    if (h == INVALID_HANDLE_VALUE || path != p) return h;
    g_save_search = h;
    if (save_entry(d) || my_FindNextFileA(h, d)) return h;
    my_FindClose(h);
    SetLastError(ERROR_FILE_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
}

/* Saves made before 18 December 2026 are in the game's folder: copy them over, once (or ones deleted since would
 * come back).  Never over a save that's already there; the old files stay. */
static void adopt_saves(void)
{
    char pat[MAX_PATH + 32], from[2 * MAX_PATH], to[MAX_PATH + 64];
    WIN32_FIND_DATAA d;
    if (ci_setting_get("savesmoved", 0)) return;
    _snprintf(pat, sizeof pat, "%sSAVEGAME.*", g_dir);
    HANDLE h = FindFirstFileA(pat, &d);
    if (h != INVALID_HANDLE_VALUE) {
        int bad = 0, any = 0;
        do {
            if (!save_entry(&d)) continue;
            any = 1;
            _snprintf(from, sizeof from, "%s%s", g_dir, d.cFileName);
            ci_settings_file(d.cFileName, to, sizeof to);
            BOOL ok = to[0] && CopyFileA(from, to, TRUE);
            if (!ok && GetLastError() != ERROR_FILE_EXISTS) bad = 1;
            lg("saves: %s %s", d.cFileName, ok ? "copied to the settings folder" : "not copied");
        } while (FindNextFileA(h, &d));
        FindClose(h);
        if (any && !bad) ci_setting_set("savesmoved", 1);   /* else try again next time */
    }
}

/* --- binding ------------------------------------------------------------------------------------------------- */

static const struct { const char *dll, *name; void *fn; } OURS[] = {
    {"kernel32.dll", "GetModuleHandleA", (void *)my_GetModuleHandleA},
    {"kernel32.dll", "GetModuleFileNameA", (void *)my_GetModuleFileNameA},
    {"kernel32.dll", "GetCommandLineA", (void *)my_GetCommandLineA},
    {"kernel32.dll", "GetTickCount", (void *)my_GetTickCount},
    {"kernel32.dll", "ExitProcess", (void *)my_ExitProcess},
    {"kernel32.dll", "LoadLibraryA", (void *)my_LoadLibraryA},
    {"kernel32.dll", "GetProcAddress", (void *)my_GetProcAddress},
    {"user32.dll", "MessageBoxA", (void *)my_MessageBoxA},
#ifdef CB_SOLDIERS
    {"user32.dll", "SetWindowPos", (void *)ss_position},
    {"user32.dll", "PeekMessageA", (void *)ss_peek},
    {"kernel32.dll", "GetTempPathA", (void *)ss_shot_path},
    {"kernel32.dll", "SetPriorityClass", (void *)ss_priority},
    {"smackw32.dll", "_SmackBufferOpen@24", (void *)ss_buffer_open},
    {"smackw32.dll", "_SmackBufferClose@4", (void *)ss_buffer_close},
    {"smackw32.dll", "_SmackBufferNewPalette@12", (void *)ss_buffer_palette},
    {"smackw32.dll", "_SmackBufferBlit@32", (void *)ss_buffer_blit},
#else
    {"user32.dll", "LoadStringA", (void *)my_LoadStringA},
#endif
    {"user32.dll", "RegisterClassA", (void *)ci_RegisterClassA},
    {"user32.dll", "GetCursorPos", (void *)ci_GetCursorPos},
    {"user32.dll", "GetWindowRect", (void *)ci_GetWindowRect},
    {"kernel32.dll", "CreateMutexA", (void *)my_CreateMutexA},
    {"kernel32.dll", "CreateFileA", (void *)my_CreateFileA},
    {"kernel32.dll", "DeleteFileA", (void *)my_DeleteFileA},
    {"kernel32.dll", "GetFileAttributesA", (void *)my_GetFileAttributesA},
    {"kernel32.dll", "FindFirstFileA", (void *)my_FindFirstFileA},
    {"kernel32.dll", "FindNextFileA", (void *)my_FindNextFileA},
    {"kernel32.dll", "FindClose", (void *)my_FindClose},
    {"user32.dll", "GetKeyState", (void *)ci_GetKeyState},
    {"user32.dll", "GetAsyncKeyState", (void *)ci_GetAsyncKeyState},
    {"advapi32.dll", "RegOpenKeyExA", (void *)my_RegOpenKeyExA},
    {"advapi32.dll", "RegCreateKeyA", (void *)my_RegCreateKeyA},
    {"advapi32.dll", "RegCloseKey", (void *)my_RegCloseKey},
    {"advapi32.dll", "RegQueryValueExA", (void *)my_RegQueryValueExA},
    {"advapi32.dll", "RegSetValueExA", (void *)my_RegSetValueExA},
    {"smackw32.dll", "_SmackOpen@12", (void *)ci_SmackOpen},
    {"smackw32.dll", "_SmackClose@4", (void *)ci_SmackClose},
    {"smackw32.dll", "_SmackSoundUseDirectSound@4", (void *)ci_SmackSoundUseDirectSound},
    {"smackw32.dll", "_SmackVolumePan@16", (void *)ci_SmackVolumePan},
    {"smackw32.dll", "_SmackWait@4", (void *)ci_SmackWait},
    {"smackw32.dll", "_SmackColorRemap@16", (void *)ci_SmackColorRemap},
    {"smackw32.dll", "_SmackSoundOnOff@8", (void *)ci_SmackSoundOnOff},
    {"smackw32.dll", "_SmackGoto@8", (void *)ci_SmackGoto},
    {"smackw32.dll", "_SmackToBuffer@28", (void *)ci_SmackToBuffer},
    {"smackw32.dll", "_SmackDoFrame@4", (void *)ci_SmackDoFrame},
    {"smackw32.dll", "_SmackToBufferRect@8", (void *)ci_SmackToBufferRect},
    {"smackw32.dll", "_SmackNextFrame@4", (void *)ci_SmackNextFrame},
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

/* Crash log (17 December 2026: the developer's quit after a game over ended in an access violation inside the game's
 * teardown, caught by the CRT filter 0x45C320).  First-chance, so it also sees faults the game handles itself;
 * logs the first 8 access violations / illegal instructions with registers and the top of the stack. */
static DWORD g_lose_tid;   /* the lose watch reads game memory under __try; its faults aren't crashes */
static char g_lose_dir[MAX_PATH];
static int g_playing;       /* --logs given: run by the launcher */
static void write_dump(const char *path);
static LONG CALLBACK crash_log(EXCEPTION_POINTERS *ep)
{
    static LONG n;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (g_lose_tid && GetCurrentThreadId() == g_lose_tid) return EXCEPTION_CONTINUE_SEARCH;
    if ((code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_PRIV_INSTRUCTION)
        && n == 0) {
        /* 17 December 2026: a play-test crash in unit attack code left only registers; the first crash now
         * also writes crash.dmp (same format as --dump) beside cihost.exe */
        char path[MAX_PATH];
        snprintf(path, sizeof path, "%scrash.dmp", g_lose_dir);
        write_dump(path);
    }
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
    return EXCEPTION_CONTINUE_SEARCH;
}

/* --poke MS:ADDR=VALUE (tests): write a 32-bit VALUE (hex ADDR, decimal VALUE) once the run is MS old, e.g.
 * 0x47BD58 = 9 makes the next game over say lose_st002 (the line is random only while it is out of 0-9). */
static struct { DWORD ms, addr, value; } g_pokes[8];
static int g_npokes;
static DWORD WINAPI poke_thread(void *arg)
{
    (void)arg;
    for (int i = 0; i < g_npokes; i++) {
        while (ci_ms() < g_pokes[i].ms) Sleep(5);
        *(volatile DWORD *)(UINT_PTR)g_pokes[i].addr = g_pokes[i].value;
        lg("poke %08lX = %lu", (unsigned long)g_pokes[i].addr, (unsigned long)g_pokes[i].value);
    }
    return 0;
}

/* --dump MS:FILE (tests, 17 December 2026: finding game state such as the explored map): every committed
 * writable region of the process once the run is MS old, as records of u32 base, u32 size, then the bytes. */
static struct { DWORD ms; char path[MAX_PATH]; } g_dumps[8];
static int g_ndumps;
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
static DWORD WINAPI dump_thread(void *arg)
{
    (void)arg;
    for (int i = 0; i < g_ndumps; i++) {
        while (ci_ms() < g_dumps[i].ms) Sleep(10);
        write_dump(g_dumps[i].path);
    }
    return 0;
}

#ifndef CB_SOLDIERS
/* Lose watch (17 December 2026; the developer loses Mission 10 at the end with the whole team alive, and no
 * reading of the scripts explains it). Every 100 ms: the mission script (game +0x20), its result byte (+0xC),
 * its team counter (+0x10), its own counters (+0x48..+0x6C), the game's team slots (game +0x694, 12 bytes
 * apart: Eddie, Malcolm, Nick, Sarah, Kelly), the real team on the map, base camp flag (+0x1D5), supplies
 * (+0x1E0), and the cheapest recruit (+0x286). When the result turns 2 (lost), the last two snapshots go to
 * the log and memory goes to lose-N.dmp beside cihost.exe. Always on; it only reads. */
struct lose_snap {
    DWORD ms, level, vt; BYTE result; int team_ctr, team_real, dinos_real, own[10], basecamp, supplies, cost;
    DWORD slot[5];
};
static void lose_take(struct lose_snap *s)
{
    BYTE *g = *(BYTE **)CI_GAME_PTR;
    memset(s, 0, sizeof *s);
    s->ms = ci_ms();
    if (!g) return;
    BYTE *L = *(BYTE **)(g + 0x20);
    if (!L) return;
    s->level = (DWORD)(UINT_PTR)L; s->vt = *(DWORD *)L; s->result = L[0xC]; s->team_ctr = *(int *)(L + 0x10);
    for (int k = 0; k < 10; k++) s->own[k] = *(int *)(L + 0x48 + 4 * k);
    s->basecamp = g[0x1D5]; s->supplies = *(int *)(g + 0x1E0); s->cost = *(WORD *)(g + 0x286);
    for (int k = 0; k < 5; k++) s->slot[k] = *(DWORD *)(g + 0x694 + 12 * k);
    int n = 0;
    for (BYTE *o = *(BYTE **)(g + 0x10); o && n < 5000; o = *(BYTE **)(o + 0x0C), n++) {
        if (o[0x88] <= 5) s->team_real++;
        else if (o[0x2C] == 1 && o[0x88] >= 11 && o[0x88] <= 18) s->dinos_real++;
    }
}
static void lose_log(const char *what, const struct lose_snap *s)
{
    lg("lose watch %s (%lu ms): script %08lX vt %08lX result %d, team counter %d, on map %d team + %d allied dinos;"
       " script +48.. %X %X %X %X %X %X %X %X %X %X (hex); base camp %d, supplies %d, cheapest recruit %d;"
       " team slots %08lX %08lX %08lX %08lX %08lX", what, (unsigned long)s->ms, (unsigned long)s->level,
       (unsigned long)s->vt, s->result, s->team_ctr, s->team_real, s->dinos_real, s->own[0], s->own[1], s->own[2],
       s->own[3], s->own[4], s->own[5], s->own[6], s->own[7], s->own[8], s->own[9], s->basecamp, s->supplies,
       s->cost, (unsigned long)s->slot[0], (unsigned long)s->slot[1], (unsigned long)s->slot[2],
       (unsigned long)s->slot[3], (unsigned long)s->slot[4]);
}
static DWORD WINAPI lose_watch(void *arg)
{
    (void)arg;
    struct lose_snap prev[2] = {{0}}, now;
    int count = 0;
    const char *e = getenv("CI_TEST_LOSE");     /* CI_TEST_LOSE=MS (tests): the script's result set to lost at MS */
    long test_ms = e ? atol(e) : -1;
    for (;;) {   /* runs until the process ends */
        Sleep(100);
        __try {
            if (test_ms >= 0 && (long)ci_ms() >= test_ms) {
                BYTE *g = *(BYTE **)CI_GAME_PTR, *L = g ? *(BYTE **)(g + 0x20) : NULL;
                if (L && L[0xC] == 0) { L[0xC] = 2; lg("CI_TEST_LOSE: result set to lost"); test_ms = -1; }
            }
            lose_take(&now);
            /* music watch (17 December 2026; the developer's music stopped while he was away from the game): the
             * player at 0x48DCF8 (game 0x47BD18 + 0x11FE0): +0x40C track, +0x408 state (2 playing, 3 paused),
             * +0x404 stream, whose +4 is its sound buffer; plus the focus pause and the music-off setting */
            BYTE *mp = (BYTE *)0x48DCF8, *st = *(BYTE **)(mp + 0x404);
            int m[5] = {*(int *)(mp + 0x40C), mp[0x408], st ? ci_ds_playing(*(void **)(st + 4)) : -1,
                        ci_ds_focus(), *(BYTE *)CI_MUSIC_SETTING};
            static int last[5] = {-9, -9, -9, -9, -9};
            if (memcmp(m, last, sizeof m)) {
                lg("music watch: track %d, state %d, buffer playing %d, focus %d, music setting byte %d", m[0], m[1], m[2], m[3], m[4]);
                memcpy(last, m, sizeof m);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (now.level && now.result == 2 && !(prev[1].level == now.level && prev[1].result == 2)) {
            lose_log("before", &prev[0]);
            lose_log("last", &prev[1]);
            lose_log("lost", &now);
            ++count;
            if (!g_playing) {                       /* a memory dump for us, not for players */
                char path[MAX_PATH];
                snprintf(path, sizeof path, "%slose-%d.dmp", g_lose_dir, count);
                write_dump(path);
            }
        }
        prev[0] = prev[1]; prev[1] = now;
        if (count > 8) break;
    }
    return 0;
}

#endif

int main(int argc, char **argv)
{
    AddVectoredExceptionHandler(1, crash_log);
    InitializeCriticalSection(&g_lock);
    g_t0 = GetTickCount();
    char self[MAX_PATH], logp[MAX_PATH];
    GetModuleFileNameA(NULL, self, sizeof self);
    strcpy(logp, self);
    char *sl = strrchr(logp, '\\');
    strcpy(sl ? sl + 1 : logp, GAME_LOG);
    for (int k = 1; k + 1 < argc; k++)              /* --logs DIR: the log and crash.dmp go there (the launcher's runs) */
        if (!strcmp(argv[k], "--logs")) { _snprintf(logp, sizeof logp, "%s\\" GAME_LOG, argv[k + 1]); logp[sizeof logp - 1] = 0; g_playing = 1; }
    g_log = fopen(logp, "w");
    strcpy(g_lose_dir, logp);
    if (strrchr(g_lose_dir, '\\')) strrchr(g_lose_dir, '\\')[1] = 0; else g_lose_dir[0] = 0;
#ifndef CB_SOLDIERS
    CloseHandle(CreateThread(NULL, 0, lose_watch, NULL, 0, &g_lose_tid));
#endif

    const char *dir = NULL, *wav = NULL;
    int mute = 0, stats = 0;
#ifndef CB_SOLDIERS
    int frame_ms = 0;
#endif
    DWORD run_for = 0;
    const char *record = NULL, *playtest = NULL;
    static struct { char name[64]; DWORD v; } preset[16];
    int npreset = 0;
    int i = 1;
    for (; i < argc; i++) {
        if (!strcmp(argv[i], "--msgbox")) g_msgbox = 1;
        else if (!strcmp(argv[i], "--trace")) g_trace = 1;
        else if (!strcmp(argv[i], "--mute")) mute = 1;
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav = argv[++i];
        else if (!strcmp(argv[i], "--playtest") && i + 1 < argc) playtest = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
            char *c = strchr(argv[++i], ':');
            if (!c) { fprintf(stderr, "--shot MS:FILE\n"); return 2; }
            ci_shot_at((DWORD)strtoul(argv[i], NULL, 10), c + 1);
        }
        else if (!strcmp(argv[i], "--stats")) stats = 1;
#ifndef CB_SOLDIERS
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc) {
            double f = atof(argv[++i]);
            if (f < 4 || f > 200) { fprintf(stderr, "--fps 4..200\n"); return 2; }
            frame_ms = (int)(1000.0 / f + 0.5);
        }
#endif
        else if (!strcmp(argv[i], "--reg") && i + 1 < argc) {
            char *e = strchr(argv[++i], '=');
            if (!e || npreset == 16) { fprintf(stderr, "--reg NAME=NUMBER\n"); return 2; }
            lstrcpynA(preset[npreset].name, argv[i], (int)min(sizeof preset[0].name, (size_t)(e - argv[i]) + 1));
            preset[npreset++].v = strtoul(e + 1, NULL, 0);
        }
        else if (!strcmp(argv[i], "--record") && i + 1 < argc) record = argv[++i];
        else if (!strcmp(argv[i], "--for") && i + 1 < argc) run_for = strtoul(argv[++i], NULL, 10);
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
        else if (!strcmp(argv[i], "--logs") && i + 1 < argc) i++;       /* read above */
        else if (!strcmp(argv[i], "--icon") && i + 1 < argc) GetFullPathNameA(argv[++i], MAX_PATH, ci_icon_path, NULL);   /* the window's */
        else if (!strcmp(argv[i], "--settings") && i + 1 < argc) GetFullPathNameA(argv[++i], sizeof g_settings_dir, g_settings_dir, NULL);
        else if (!strcmp(argv[i], "--click") && i + 1 < argc) {
            unsigned ms, x, y;
            if (sscanf(argv[++i], "%u:%u,%u", &ms, &x, &y) != 3) { fprintf(stderr, "--click MS:X,Y\n"); return 2; }
            ci_input_at(ms, 0, (int)x, (int)y);
        }
        else if (!strcmp(argv[i], "--key") && i + 1 < argc) {
            unsigned ms, vk;
            if (sscanf(argv[++i], "%u:%u", &ms, &vk) != 2) { fprintf(stderr, "--key MS:VK\n"); return 2; }
            ci_input_at(ms, (int)vk, 0, 0);
        }
        else if (!strcmp(argv[i], "--close") && i + 1 < argc) {      /* the window's X at MS (tests) */
            ci_input_at((DWORD)strtoul(argv[++i], NULL, 10), CI_CLOSE, 0, 0);
        }
        else if (!strcmp(argv[i], "--unfocus") && i + 1 < argc) {
            unsigned a, b;
            if (sscanf(argv[++i], "%u:%u", &a, &b) != 2 || b < a) { fprintf(stderr, "--unfocus FROM_MS:TO_MS\n"); return 2; }
            ci_input_at(a, CI_UNFOCUS, 0, 0);
            ci_input_at(b, CI_REFOCUS, 0, 0);
        }
        else if (!strcmp(argv[i], "--dclick") && i + 1 < argc) {
            unsigned ms, x, y;
            if (sscanf(argv[++i], "%u:%u,%u", &ms, &x, &y) != 3) { fprintf(stderr, "--dclick MS:X,Y\n"); return 2; }
            ci_input_at(ms, CI_DCLICK, (int)x, (int)y);
        }
        else if (!strcmp(argv[i], "--hold") && i + 1 < argc) {       /* the game sees VK held (tests) */
            unsigned a, b, vk;
            if (sscanf(argv[++i], "%u:%u:%u", &a, &b, &vk) != 3 || b < a) { fprintf(stderr, "--hold FROM_MS:TO_MS:VK\n"); return 2; }
            ci_hold_key(a, b, (int)vk);
        }
        else if (!strcmp(argv[i], "--")) { i++; break; }
        else if (argv[i][0] == '-') { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
        else dir = argv[i];
    }
    if (playtest && !ci_playtest(playtest)) {
        fprintf(stderr, "Use --playtest FRAME.bmp without timed input.\n");
        return 2;
    }
    ci_audio_options(mute, wav);
#ifdef CB_SOLDIERS
    if (!dir) { fprintf(stderr, "sshost needs the Small Soldiers game folder\n"); return 2; }
#else
    if (!dir) {                     /* default: the project's .tmp\work\ci, found from build\x86\ (any current folder) */
        static char def[MAX_PATH];
        strcpy(def, self);
        char *e = strrchr(def, '\\');
        strcpy(e ? e + 1 : def, "..\\..\\.tmp\\work\\ci");
        dir = def;
    }
#endif
    DWORD length = GetFullPathNameA(dir, sizeof g_dir, g_dir, NULL);
    if (!length || length + sizeof "\\setup\\" GAME_EXE > sizeof g_dir) return 2;
    size_t n = strlen(g_dir);
    if (n && g_dir[n - 1] != '\\' && n + 1 < sizeof g_dir) strcat(g_dir, "\\");
    _snprintf(g_exe, sizeof g_exe, "%ssetup\\" GAME_EXE, g_dir);
    _snprintf(g_cmd, sizeof g_cmd, "\"%s\"", g_exe);
    for (; i < argc; i++) { strncat(g_cmd, " ", sizeof g_cmd - strlen(g_cmd) - 1); strncat(g_cmd, argv[i], sizeof g_cmd - strlen(g_cmd) - 1); }

    reg_load();                                     /* what the game saved last time */
    /* what the installer would have written; the values the game reads but we don't know yet show as "not set" */
    reg_set_sz("Installed Directory", g_dir);
    reg_set_sz("Data Drive", g_dir);
    /* the product ID Setup saves; the credits screen shows it, or "Unlicenced Copy" when there's none
       (0x4447EC; not a licence check) */
    reg_set_sz("PID", "ChaosBumps Engine");
#ifdef CB_SOLDIERS
    /* The game warns if the legacy DirectSound driver isn't certified.
     * The host does all the mixing itself, including in a headless run. */
    DWORD ignore = 1;
    reg_set("DSoundIgnore", REG_DWORD, &ignore, 4);
    reg_set("DDrawIgnore", REG_DWORD, &ignore, 4);
    DWORD install_type = 0;
    reg_set("InstallType", REG_DWORD, &install_type, 4);
    /* The old disc speed test can pick the 320-wide clips on a local install.
     * Use the 640-wide set unless a previous choice was saved. */
    DWORD checked = 1, low = 0, rate = 2048;
    if (!reg_find("CheckedVideo")) reg_set("CheckedVideo", REG_DWORD, &checked, 4);
    if (!reg_find("LoVideo")) reg_set("LoVideo", REG_DWORD, &low, 4);
    if (!reg_find("KBPS")) reg_set("KBPS", REG_DWORD, &rate, 4);
#else
    /* settings.ini lowend=1: the game's own 8 MB mode (setchaos.exe's "Always use 8 MB version"), a second, simpler
     * set of map graphics.  Set both ways, so registry.reg can't keep it on (the developer's request, 18 December 2026). */
    DWORD lowend = ci_setting_get("lowend", 0) != 0;
    reg_set("Tile Version", REG_DWORD, &lowend, 4);
    lg("settings: %s", lowend ? "low end graphics mode (8 MB version)" : "full graphics");
#endif
    for (int k = 0; k < npreset; k++) {             /* --reg: e.g. GameSpeed=4 (tests) */
        reg_set(preset[k].name, REG_DWORD, &preset[k].v, 4);
        lg("--reg %s = %lu", preset[k].name, (unsigned long)preset[k].v);
    }

    if (map_game()) return 1;
#ifndef CB_SOLDIERS
    if (frame_ms) set_frame_ms(frame_ms);
    patch_game();
#endif
    if (record || run_for) g_scripted = 1;      /* test runs: no mouse lock */
    if (record) ci_record(record);
    if (run_for) CloseHandle(CreateThread(NULL, 0, quit_thread, (void *)(UINT_PTR)run_for, 0, NULL));
    ci_video_settings_load();
    lg(GAME_EXE " mapped at %p; data folder %s", (void *)g_mod, g_dir);
    if (bind_imports()) return 1;
    if (stats) CloseHandle(CreateThread(NULL, 0, stats_thread, NULL, 0, NULL));
    adopt_saves();
    SetCurrentDirectoryA(g_dir);
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)((BYTE *)g_mod + ((IMAGE_DOS_HEADER *)g_mod)->e_lfanew);
    void (*entry)(void) = (void (*)(void))((BYTE *)g_mod + nt->OptionalHeader.AddressOfEntryPoint);
    lg("starting the game at %p", (void *)entry);
    entry();                                        /* the game's CRT start; it ends with ExitProcess */
    return 0;
}
