/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The launcher's own parts for Windows (cb_sys.h). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <dbt.h>
#include <shellapi.h>
#include <shlobj.h>

#include <stdarg.h>
#include <stdio.h>

#include "cb_sys.h"

#define CLASS L"ChaosBumpsLauncher"

static void put(wchar_t *out, size_t n, const wchar_t *fmt, ...)
{
    va_list va;
    va_start(va, fmt);
    _vsnwprintf(out, n, fmt, va);
    va_end(va);
    out[n - 1] = 0;
}

/* --- places ------------------------------------------------------------------------------------------------- */

void cb_sys_folders(wchar_t *exe, wchar_t *beside)
{
    GetModuleFileNameW(NULL, exe, CB_PATH);
    wchar_t *e = wcsrchr(exe, L'\\');
    if (e) e[1] = 0;
    wcscpy(beside, exe);
}

int cb_sys_user_data(wchar_t *settings, wchar_t *games)
{
    wchar_t p[CB_PATH];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", p, CB_PATH);
    if (!n || n >= CB_PATH - 40) return 0;
    put(settings, CB_PATH, L"%ls\\ChaosBumps", p);
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", p, CB_PATH);
    if (n && n < CB_PATH - 40) put(games, CB_PATH, L"%ls\\ChaosBumps\\Games", p);
    return 1;
}

int cb_sys_manual(const wchar_t *beside, wchar_t *out)
{
    put(out, CB_PATH, L"%lsManual.html", beside);
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

/* in bin beside the launcher, or where the builds put it */
int cb_sys_player(int k, const wchar_t *exe, wchar_t *out)
{
    static const wchar_t *const EXE[] = {L"chaosbumps.exe", L"cihost.exe", L"muhost.exe", L"sshost.exe"}, *const WHERE[] = {L"bin\\", L"", L"x86\\"};
    for (int i = 0; i < 3; i++) {
        put(out, CB_PATH, L"%ls%ls%ls", exe, WHERE[i], EXE[k]);
        if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES) return 1;
    }
    return 0;
}

/* --- the window --------------------------------------------------------------------------------------------- */

HWND cb_sys_window(WNDPROC proc, const wchar_t *title, int hidden)
{
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW c = {sizeof c};
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    c.style = CS_DBLCLKS;
    c.lpfnWndProc = proc;
    c.hInstance = inst;
    c.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    c.hIcon = LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    c.hIconSm = LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    c.lpszClassName = hidden ? CLASS L"Test" : CLASS;           /* a test is never taken for the open launcher */
    RegisterClassExW(&c);
    return CreateWindowExW(WS_EX_APPWINDOW | WS_EX_ACCEPTFILES, c.lpszClassName, title, WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX, 0, 0, 640, 536,
                           NULL, NULL, inst, NULL);
}

int cb_sys_hand_over(int game, UINT play_message)
{
    HWND other = FindWindowW(CLASS, NULL);
    DWORD pid;
    if (!other) return 0;
    GetWindowThreadProcessId(other, &pid);
    AllowSetForegroundWindow(pid);                      /* it passes this on to the game */
    if (game >= 0) PostMessageW(other, play_message, game, 0);
    else { if (IsIconic(other)) ShowWindow(other, SW_RESTORE); SetForegroundWindow(other); }
    return 1;
}

static RECT work(HWND w)
{
    MONITORINFO m = {sizeof m};
    GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY), &m);
    return m.rcWork;
}

void cb_sys_room(HWND w, int *width, int *height) { RECT r = work(w); *width = r.right - r.left; *height = r.bottom - r.top; }

void cb_sys_place(HWND w, int cw, int ch)
{
    RECT r = work(w);
    SetWindowPos(w, NULL, r.left + (r.right - r.left - cw) / 2, r.top + (r.bottom - r.top - ch) / 2, cw, ch, SWP_NOZORDER | SWP_NOACTIVATE);
}

int cb_sys_disc_changed(WPARAM wp) { return wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE; }

/* the launcher's own icon (make_icon.py), N device pixels across */
cb_image *cb_sys_icon(int n)
{
    HICON h = LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, n, n, 0);
    ICONINFO f;
    cb_image *i = NULL;
    if (h && GetIconInfo(h, &f)) {
        BITMAPINFO b = {{sizeof(BITMAPINFOHEADER), n, -n, 1, 32, BI_RGB}};
        HDC dc = GetDC(NULL);
        i = cb_image_new(n, n);
        if (i) GetDIBits(dc, f.hbmColor, 0, n, i->px, &b, DIB_RGB_COLORS);
        ReleaseDC(NULL, dc);
        DeleteObject(f.hbmColor);
        DeleteObject(f.hbmMask);
    }
    if (h) DestroyIcon(h);
    return i;
}

/* --- finding the games --------------------------------------------------------------------------------------- */

int cb_sys_discs(wchar_t (*path)[CB_PATH], int n)
{
    DWORD d = GetLogicalDrives();
    int k = 0;
    for (int i = 0; i < 26 && k < n; i++) {
        wchar_t root[4] = {(wchar_t)(L'A' + i), L':', L'\\', 0};
        if (d >> i & 1 && GetDriveTypeW(root) == DRIVE_CDROM) wcscpy(path[k++], root);
    }
    return k;
}

int cb_sys_browse(HWND w, int folder, wchar_t *out)
{
    int ok = 0;
    if (!folder) {
        wchar_t p[CB_PATH] = L"";
        OPENFILENAMEW o = {sizeof o};
        o.hwndOwner = w;
        o.lpstrFilter = L"Disc images (*.iso;*.cue;*.bin;*.img)\0*.iso;*.cue;*.bin;*.img\0All files (*.*)\0*.*\0";
        o.lpstrFile = p;
        o.nMaxFile = CB_PATH;
        o.lpstrTitle = L"Choose a disc image";
        o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&o)) { put(out, CB_PATH, L"%ls", p); ok = 1; }
        return ok;
    }
    IFileOpenDialog *d;
    IShellItem *it;
    wchar_t *p;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&d))) return -1;
    d->lpVtbl->SetOptions(d, FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    d->lpVtbl->SetTitle(d, L"Choose the game's folder");
    if (SUCCEEDED(d->lpVtbl->Show(d, w)) && SUCCEEDED(d->lpVtbl->GetResult(d, &it))) {
        if (SUCCEEDED(it->lpVtbl->GetDisplayName(it, SIGDN_FILESYSPATH, &p))) { put(out, CB_PATH, L"%ls", p); CoTaskMemFree(p); ok = 1; }
        it->lpVtbl->Release(it);
    }
    d->lpVtbl->Release(d);
    return ok;
}

void cb_sys_open(HWND w, const wchar_t *path) { ShellExecuteW(w, NULL, path, NULL, NULL, SW_SHOWNORMAL); }

/* --- programs ------------------------------------------------------------------------------------------------ */

/* the old games' hosts take paths in the system code page: a folder it can't spell goes by its short name */
void cb_sys_plain(wchar_t *p)
{
    BOOL lost = FALSE;
    wchar_t s[CB_PATH];
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, p, -1, NULL, 0, NULL, &lost);
    if (lost && GetShortPathNameW(p, s, CB_PATH)) wcscpy(p, s);
}

HANDLE cb_sys_run(const wchar_t *const *argv)
{
    static wchar_t cmd[8 * CB_PATH];
    size_t k = 0;
    for (int i = 0; argv[i]; i++) {                     /* each in quotes; none has a quote in it or ends in '\' */
        put(cmd + k, 8 * CB_PATH - k, L"%ls\"%ls\"", i ? L" " : L"", argv[i]);
        k += wcslen(cmd + k);
    }
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(argv[0], cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return NULL;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

/* --- icons on the desktop ------------------------------------------------------------------------------------ */

static int link_new(IShellLinkW **s, IPersistFile **f)
{
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)s))) return 0;
    if (SUCCEEDED((*s)->lpVtbl->QueryInterface(*s, &IID_IPersistFile, (void **)f))) return 1;
    (*s)->lpVtbl->Release(*s);
    return 0;
}

/* a shortcut, found by its arguments, so another program's of the same name (the original game's, say) is never taken
 * for ours */
int cb_sys_desk_icon(int k, int op, const wchar_t *name, const wchar_t *gdir, const wchar_t *settings, const wchar_t *test)
{
    static const wchar_t *const FORM[] = {L"%ls\\%ls.lnk", L"%ls\\%ls (ChaosBumps).lnk"};
    wchar_t desk[CB_PATH], p[2][CB_PATH], args[CB_PATH], had[CB_PATH], t[CB_PATH];
    int ours = -1, spare = -1, ok = 0;
    (void)settings;
    if (test) { put(desk, CB_PATH, L"%ls", test); CreateDirectoryW(desk, NULL); }
    else {
        wchar_t *d = NULL;
        if (FAILED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &d))) return 0;
        put(desk, CB_PATH, L"%ls", d);
        CoTaskMemFree(d);
    }
    put(args, CB_PATH, L"--play %ls", CB_GAME_DIR[k]);
    IShellLinkW *s;
    IPersistFile *f;
    for (int i = 1; i >= 0; i--) {
        put(p[i], CB_PATH, FORM[i], desk, name);
        if (GetFileAttributesW(p[i]) == INVALID_FILE_ATTRIBUTES) { spare = i; continue; }
        if (!link_new(&s, &f)) return 0;
        if (SUCCEEDED(f->lpVtbl->Load(f, p[i], STGM_READ)) && SUCCEEDED(s->lpVtbl->GetArguments(s, had, CB_PATH)) && !_wcsicmp(had, args)) ours = i;
        f->lpVtbl->Release(f);
        s->lpVtbl->Release(s);
    }
    if (op == 'f') ok = ours >= 0;
    else if (op == 'd') ok = ours >= 0 && DeleteFileW(p[ours]);
    else if ((ours >= 0 || spare >= 0) && link_new(&s, &f)) {       /* one of ours is written anew: the program may have moved */
        GetModuleFileNameW(NULL, t, CB_PATH);
        s->lpVtbl->SetPath(s, t);
        s->lpVtbl->SetArguments(s, args);
        wchar_t *e = wcsrchr(t, L'\\');
        if (e) *e = 0;
        s->lpVtbl->SetWorkingDirectory(s, t);
        s->lpVtbl->SetDescription(s, CB_GAME_NAME[k]);
        put(t, CB_PATH, L"%ls\\" CB_ICON_FILE, gdir);
        s->lpVtbl->SetIconLocation(s, t, 0);
        ok = SUCCEEDED(f->lpVtbl->Save(f, p[ours >= 0 ? ours : spare], TRUE));
        f->lpVtbl->Release(f);
        s->lpVtbl->Release(s);
    }
    return ok;
}
