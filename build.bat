@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
rem ChaosBumps Engine build (MSVC, Visual Studio 2022 Build Tools, x64): build\cbtool.exe, build\chaosbumps.exe
rem (the player needs SDL3: tools\get_sdl3.bat)
setlocal
cd /d "%~dp0"
if not exist build mkdir build
if not exist build\obj mkdir build\obj
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set CFLAGS=/nologo /O2 /W4 /wd4996 /Isrc\core
rem FFmpeg's Indeo 3 and Smacker decoders (LGPL-2.1+, src\core\ffmpeg) are built with their own milder warning level
cl /nologo /O2 /W3 /wd4244 /wd4018 /wd4057 /c /Fobuild\obj\ src\core\ffmpeg\indeo3.c src\core\ffmpeg\smacker.c src\core\ffmpeg\cb_smk.c || exit /b 1
set CORE=src\core\cb_types.c src\core\cb_fsh2.c src\core\cb_gsf.c src\core\cb_view.c src\core\cb_gvd.c src\core\cb_vm.c src\core\cb_slots.c src\core\cb_video.c src\core\cb_maze.c src\core\cb_tank.c build\obj\indeo3.obj build\obj\smacker.obj build\obj\cb_smk.obj
cl %CFLAGS% /Fobuild\obj\ /Febuild\cbtool.exe src\tools\cbtool.c %CORE% || exit /b 1
echo Built: build\cbtool.exe
cl /nologo /O2 /W4 /wd4996 /Isrc\frontend /Fobuild\obj\ /Febuild\cbimport.exe src\tools\cbimport.c src\frontend\cb_import.c || exit /b 1
echo Built: build\cbimport.exe
rc /nologo /Isrc\frontend /fobuild\obj\launcher.res src\frontend\launcher.rc || exit /b 1
cl %CFLAGS% /Isrc\frontend /Fobuild\obj\ /Febuild\ChaosBumpsEngine.exe src\frontend\cb_launcher.c src\frontend\cb_sys_win.c src\frontend\cb_import.c src\frontend\cb_art.c ^
   build\obj\launcher.res /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib ole32.lib uuid.lib comdlg32.lib || exit /b 1
echo Built: build\ChaosBumpsEngine.exe
if not exist third_party\SDL3\include\SDL3\SDL.h (echo SDL3 missing: run tools\get_sdl3.bat & exit /b 1)
rc /nologo /Isrc\frontend /fobuild\obj\chaosbumps.res src\host\sdl\chaosbumps.rc || exit /b 1
cl %CFLAGS% /Ithird_party\SDL3\include /Fobuild\obj\ /Febuild\chaosbumps.exe src\host\sdl\chaosbumps.c %CORE% build\obj\chaosbumps.res ^
   /link /LIBPATH:third_party\SDL3\lib\x64 SDL3.lib shell32.lib user32.lib /SUBSYSTEM:WINDOWS || exit /b 1
copy /y third_party\SDL3\lib\x64\SDL3.dll build\ >nul
echo Built: build\chaosbumps.exe
