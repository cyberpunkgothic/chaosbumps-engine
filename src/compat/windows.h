/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The part of the Windows API that the launcher and the importer use, for macOS and Linux (win_sdl.c, on SDL3 and
 * POSIX), so that they are the same source everywhere.  Only what they need: each function does just what they ask of
 * it, not all that Windows' does.  Paths keep Windows' '\' inside the program and are turned round when a file is
 * opened; names are found whatever their case.  The include folder holding this is never on a Windows build's path. */
#ifndef CB_COMPAT_WINDOWS_H
#define CB_COMPAT_WINDOWS_H

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include <wctype.h>

/* --- types --- */
typedef int32_t LONG, BOOL, HRESULT;
typedef uint32_t DWORD, UINT, ULONG, COLORREF;
typedef uint16_t WORD;
typedef uint8_t BYTE;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG;
typedef intptr_t LPARAM, LRESULT, INT_PTR;
typedef uintptr_t WPARAM, UINT_PTR, ULONG_PTR;
typedef size_t SIZE_T;
typedef wchar_t *PWSTR;
typedef const wchar_t *LPCWSTR;
typedef struct cbw_handle *HANDLE;
typedef HANDLE HRSRC, HGLOBAL, HDROP, HMONITOR, HFONT, HBITMAP, HGDIOBJ, HRGN, HBRUSH, HICON, HCURSOR;
typedef struct cbw_module *HMODULE;
typedef HMODULE HINSTANCE;
typedef struct cbw_window *HWND;
typedef struct cbw_dc *HDC;
typedef struct { LONG x, y; } POINT;
typedef struct { LONG left, top, right, bottom; } RECT;
typedef union { struct { DWORD LowPart; LONG HighPart; } u; LONGLONG QuadPart; } LARGE_INTEGER;
typedef union { struct { DWORD LowPart, HighPart; } u; ULONGLONG QuadPart; } ULARGE_INTEGER;
#define TRUE 1
#define FALSE 0
#define CALLBACK
#define WINAPI
#define __stdcall
#define CP_ACP 0
#define CP_UTF8 65001
#define MB_ERR_INVALID_CHARS 8
#define WC_NO_BEST_FIT_CHARS 0x400
#ifndef max
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))
#endif
#define MAKELPARAM(a, b) ((LPARAM)(((DWORD)(WORD)(a)) | ((DWORD)(WORD)(b)) << 16))
#define GET_X_LPARAM(l) ((int)(int16_t)((l) & 0xFFFF))
#define GET_Y_LPARAM(l) ((int)(int16_t)((l) >> 16 & 0xFFFF))
#define GET_WHEEL_DELTA_WPARAM(w) ((int16_t)((w) >> 16 & 0xFFFF))
#define WHEEL_DELTA 120
#define RGB(r, g, b) ((COLORREF)((BYTE)(r) | (WORD)(BYTE)(g) << 8 | (DWORD)(BYTE)(b) << 16))
#define FAILED(h) ((HRESULT)(h) < 0)
#define SUCCEEDED(h) ((HRESULT)(h) >= 0)
#define MAKEINTRESOURCEW(i) ((wchar_t *)(uintptr_t)(WORD)(i))

/* --- the C library's names --- */
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _wcsicmp wcscasecmp
#define _wcsnicmp wcsncasecmp
#define _wcsdup wcsdup
#define _snwprintf cbw_snwprintf
#define _vsnwprintf cbw_vsnwprintf
#define _wfopen cbw_wfopen
#define _fseeki64 fseeko
#define _ftelli64 ftello
#define _beginthreadex(sec, stack, fn, arg, flags, id) cbw_thread(fn, arg)
int cbw_snwprintf(wchar_t *out, size_t n, const wchar_t *fmt, ...);
int cbw_vsnwprintf(wchar_t *out, size_t n, const wchar_t *fmt, va_list va);     /* "%hs" and "%ls" mean the same there */
FILE *cbw_wfopen(const wchar_t *path, const wchar_t *mode);
uintptr_t cbw_thread(unsigned (*fn)(void *), void *arg);
int cbw_path(const wchar_t *path, char *out, size_t n);     /* to this system's: UTF-8, '/', the name's real case; 0 = ok */
void cbw_from_utf8(const char *s, wchar_t *out, size_t n);

/* --- files --- */
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_ATTRIBUTE_REPARSE_POINT 0x400
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 1
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define FILE_FLAG_SEQUENTIAL_SCAN 0
#define FILE_FLAG_DELETE_ON_CLOSE 0x04000000
#define FILE_BEGIN 0
#define MOVEFILE_REPLACE_EXISTING 1
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_ACCESS_DENIED 5
#define ERROR_NOT_READY 21
#define GetFileExInfoStandard 0
typedef struct { DWORD dwFileAttributes, nFileSizeHigh, nFileSizeLow; wchar_t cFileName[260]; } WIN32_FIND_DATAW;
typedef struct { DWORD dwFileAttributes, nFileSizeHigh, nFileSizeLow; } WIN32_FILE_ATTRIBUTE_DATA;
HANDLE CreateFileW(LPCWSTR p, DWORD access, DWORD share, void *sec, DWORD how, DWORD flags, HANDLE tmpl);
BOOL ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, void *ov);
BOOL WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *put, void *ov);
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *now, DWORD how);
BOOL CloseHandle(HANDLE h);
HANDLE FindFirstFileW(LPCWSTR p, WIN32_FIND_DATAW *d);
BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW *d);
BOOL FindClose(HANDLE h);
DWORD GetFileAttributesW(LPCWSTR p);
BOOL GetFileAttributesExW(LPCWSTR p, int level, void *out);
BOOL CreateDirectoryW(LPCWSTR p, void *sec);
BOOL RemoveDirectoryW(LPCWSTR p);
BOOL DeleteFileW(LPCWSTR p);
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags);
DWORD GetFullPathNameW(LPCWSTR p, DWORD n, wchar_t *out, wchar_t **base);
BOOL GetDiskFreeSpaceExW(LPCWSTR p, ULARGE_INTEGER *room, ULARGE_INTEGER *total, ULARGE_INTEGER *all);
DWORD GetLastError(void);
int MultiByteToWideChar(UINT cp, DWORD flags, const char *s, int n, wchar_t *out, int nout);

/* --- resources of the games' own programs (read from the file; nothing is run) --- */
#define LOAD_LIBRARY_AS_DATAFILE 0
#define LOAD_LIBRARY_AS_IMAGE_RESOURCE 0
HMODULE LoadLibraryExW(LPCWSTR p, HANDLE h, DWORD flags);
BOOL FreeLibrary(HMODULE m);
HRSRC FindResourceW(HMODULE m, LPCWSTR name, LPCWSTR type);
HGLOBAL LoadResource(HMODULE m, HRSRC r);
void *LockResource(HGLOBAL g);
DWORD SizeofResource(HMODULE m, HRSRC r);

/* --- threads, time, programs --- */
#define INFINITE 0xFFFFFFFFu
HANDLE CreateEventW(void *sec, BOOL manual, BOOL on, LPCWSTR name);
BOOL SetEvent(HANDLE h);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
ULONGLONG GetTickCount64(void);
HANDLE cbw_run(const wchar_t *const *argv);                 /* a program started, or NULL; wait for it as for a process */
BOOL GetExitCodeProcess(HANDLE h, DWORD *code);

/* --- drawing: one bitmap, one set of state --- */
#define BI_RGB 0
#define DIB_RGB_COLORS 0
#define TRANSPARENT 1
#define DC_BRUSH 18
#define SRCCOPY 0
#define DEFAULT_CHARSET 1
#define NONANTIALIASED_QUALITY 3
#define ANTIALIASED_QUALITY 4
#define DT_CENTER 1
#define DT_RIGHT 2
#define DT_VCENTER 4
#define DT_WORDBREAK 0x10
#define DT_SINGLELINE 0x20
#define DT_CALCRECT 0x400
#define DT_NOPREFIX 0x800
#define DT_PATH_ELLIPSIS 0x4000
typedef struct { DWORD biSize; LONG biWidth, biHeight; WORD biPlanes, biBitCount; DWORD biCompression, biSizeImage; LONG biXPels, biYPels; DWORD biClrUsed, biClrImportant; } BITMAPINFOHEADER;
typedef struct { BITMAPINFOHEADER bmiHeader; DWORD bmiColors[1]; } BITMAPINFO;
#pragma pack(push, 2)
typedef struct { WORD bfType; DWORD bfSize; WORD bfReserved1, bfReserved2; DWORD bfOffBits; } BITMAPFILEHEADER;
#pragma pack(pop)
HDC CreateCompatibleDC(HDC dc);
HBITMAP CreateDIBSection(HDC dc, const BITMAPINFO *b, UINT use, void **bits, HANDLE s, DWORD off);
HFONT CreateFontW(int h, int w, int e, int o, int weight, DWORD italic, DWORD u, DWORD st, DWORD cs, DWORD op, DWORD cp, DWORD q, DWORD pf, LPCWSTR face);
HGDIOBJ SelectObject(HDC dc, HGDIOBJ o);
BOOL DeleteObject(HGDIOBJ o);
HGDIOBJ GetStockObject(int i);
COLORREF SetDCBrushColor(HDC dc, COLORREF c);
COLORREF SetTextColor(HDC dc, COLORREF c);
int SetBkMode(HDC dc, int m);
int FillRect(HDC dc, const RECT *r, HBRUSH b);
int DrawTextW(HDC dc, LPCWSTR s, int n, RECT *r, UINT how);
HRGN CreateRectRgnIndirect(const RECT *r);
int SelectClipRgn(HDC dc, HRGN r);
BOOL GdiFlush(void);
BOOL InflateRect(RECT *r, int x, int y);
BOOL OffsetRect(RECT *r, int x, int y);
BOOL PtInRect(const RECT *r, POINT p);

/* --- the window and its messages --- */
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; } MSG;
typedef struct { HDC hdc; } PAINTSTRUCT;
enum {
    WM_DESTROY = 2, WM_PAINT = 0x0F, WM_CLOSE = 0x10, WM_ERASEBKGND = 0x14, WM_DISPLAYCHANGE = 0x7E, WM_NCHITTEST = 0x84,
    WM_NCLBUTTONDBLCLK = 0xA3, WM_KEYDOWN = 0x100, WM_KEYUP, WM_SYSKEYDOWN = 0x104, WM_SYSKEYUP, WM_SYSCHAR, WM_TIMER = 0x113,
    WM_MOUSEMOVE = 0x200, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, WM_MOUSEWHEEL = 0x20A, WM_CAPTURECHANGED = 0x215,
    WM_DEVICECHANGE = 0x219, WM_DROPFILES = 0x233, WM_DPICHANGED = 0x2E0, WM_APP = 0x8000
};
#define HTCAPTION 2
#define HTCLIENT 1
#define MK_LBUTTON 1
#define SW_HIDE 0
#define SW_SHOW 5
#define SW_MINIMIZE 6
#define SW_RESTORE 9
#define SW_SHOWNORMAL 1
enum {
    VK_TAB = 9, VK_RETURN = 13, VK_SHIFT = 16, VK_MENU = 18, VK_ESCAPE = 27, VK_SPACE = 32, VK_PRIOR, VK_NEXT, VK_END, VK_HOME,
    VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN, VK_DELETE = 46, VK_F1 = 0x70, VK_F4 = 0x73, VK_F10 = 0x79, VK_F11
};
HWND cbw_window(WNDPROC proc, const wchar_t *title, int hidden, const void *ico, size_t nico);  /* one, not yet shown */
void cbw_place(HWND w, int cw, int ch);                     /* its size in real pixels, in the middle of its screen */
void cbw_work_area(HWND w, int *ww, int *wh);               /* the screen's room, in real pixels */
BOOL ShowWindow(HWND w, int how);
BOOL SetForegroundWindow(HWND w);
BOOL IsIconic(HWND w);
BOOL DestroyWindow(HWND w);
BOOL InvalidateRect(HWND w, const RECT *r, BOOL erase);
HDC BeginPaint(HWND w, PAINTSTRUCT *p);
BOOL EndPaint(HWND w, const PAINTSTRUCT *p);
BOOL BitBlt(HDC to, int x, int y, int w, int h, HDC from, int sx, int sy, DWORD op);
HWND SetCapture(HWND w);
BOOL ReleaseCapture(void);
BOOL ScreenToClient(HWND w, POINT *p);
int16_t GetKeyState(int vk);
UINT_PTR SetTimer(HWND w, UINT_PTR id, UINT ms, void *fn);
LRESULT SendMessageW(HWND w, UINT m, WPARAM wp, LPARAM lp);
BOOL PostMessageW(HWND w, UINT m, WPARAM wp, LPARAM lp);    /* from any thread */
void PostQuitMessage(int code);
BOOL GetMessageW(MSG *m, HWND w, UINT lo, UINT hi);
LRESULT DispatchMessageW(const MSG *m);
LRESULT DefWindowProcW(HWND w, UINT m, WPARAM wp, LPARAM lp);
UINT DragQueryFileW(HDROP d, UINT i, wchar_t *out, UINT n);
void DragFinish(HDROP d);
int cbw_ask_path(HWND w, int folder, const wchar_t *title, wchar_t *out, size_t n);     /* the system's file box; 1 = chosen */
void cbw_test_click(int x, int y);                          /* tests: as if SDL had seen them, in this program only */
void cbw_test_key(int vk, int alt);
void cbw_open(const wchar_t *path);                         /* a document, in whatever shows it */

#endif
