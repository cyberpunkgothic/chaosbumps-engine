/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SS_VIDEO_H
#define SS_VIDEO_H

void *WINAPI ss_buffer_open(HWND w, DWORD flags, DWORD width, DWORD height, DWORD sw, DWORD sh);
void WINAPI ss_buffer_close(void *buffer);
void ss_palette565(WORD *dst, const BYTE *rgb);
DWORD WINAPI ss_buffer_palette(void *buffer, const BYTE *rgb, DWORD n);
DWORD WINAPI ss_buffer_blit(void *buffer, HDC dc, int x, int y, int sx, int sy, int w, int h);
void ss_video_copy(HDC dc, const BYTE *pixels, const WORD *palette, DWORD pitch, int x, int y, int w, int h);
#endif
