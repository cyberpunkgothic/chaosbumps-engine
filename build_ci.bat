@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
rem Chaos Island host (MSVC, Visual Studio 2022 Build Tools, 32-bit x86): build\x86\cihost.exe
rem 32-bit because it runs the original CIsland.exe in its own process.  CIsland.exe has no relocations and must
rem sit at 0x400000, which Windows fills with code-page tables at start-up, so the host is linked at 0x200000 with
rem an empty executable section (.game) over 0x400000 that the game is copied into (src\host\ci\cihost.c).
rem No SafeSEH table (the game's own exception handlers live in that section), no DEP, no ASLR.
setlocal
cd /d "%~dp0"
if not exist build\x86\obj mkdir build\x86\obj
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
rem FFmpeg's Smacker decoder (LGPL-2.1+, src\core\ffmpeg) with its own milder warning level, as in build.bat
cl /nologo /O2 /W3 /wd4244 /wd4018 /wd4057 /c /Fobuild\x86\obj\ src\core\ffmpeg\smacker.c src\core\ffmpeg\cb_smk.c || exit /b 1
cl /nologo /O2 /W4 /wd4996 /wd4054 /wd4055 /wd4152 /Fobuild\x86\obj\ /Febuild\x86\cihost.exe src\host\ci\cihost.c ^
   src\host\ci\ci_ddraw.c src\host\ci\ci_smack.c src\host\ci\ci_dsound.c build\x86\obj\smacker.obj build\x86\obj\cb_smk.obj ^
   /link /BASE:0x200000 /DYNAMICBASE:NO /FIXED /NXCOMPAT:NO /SAFESEH:NO /SECTION:.game,ERW ^
   /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup user32.lib gdi32.lib winmm.lib || exit /b 1
echo Built: build\x86\cihost.exe
