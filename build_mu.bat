@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
rem Attack of the Mutant host (MSVC, Visual Studio 2022 Build Tools, 32-bit x86): build\x86\muhost.exe
rem build_mu.bat [OUTDIR]: OUTDIR (default build\x86) lets a test build sit beside a copy that is running.
rem Built like the Chaos Island host (build_ci.bat): linked at 0x200000 with an empty executable section (.game)
rem over 0x400000-0x99E000 that goose2.exe is copied into (src\host\mu\muhost.c), sharing that host's DirectDraw,
rem DirectSound and smackw32 (src\host\ci).
setlocal
cd /d "%~dp0"
set OUT=%~1
if "%OUT%"=="" set OUT=build\x86
if not exist %OUT%\obj_mu mkdir %OUT%\obj_mu
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cl /nologo /O2 /W3 /wd4244 /wd4018 /wd4057 /c /Fo%OUT%\obj_mu\ src\core\ffmpeg\smacker.c src\core\ffmpeg\cb_smk.c || exit /b 1
rc /nologo /Isrc\frontend /fo%OUT%\obj_mu\muhost.res src\host\mu\muhost.rc || exit /b 1
cl /nologo /O2 /W4 /wd4996 /wd4054 /wd4055 /wd4152 /Fo%OUT%\obj_mu\ /Fe%OUT%\muhost.exe src\host\mu\muhost.c ^
   src\host\ci\ci_ddraw.c src\host\ci\ci_smack.c src\host\ci\ci_dsound.c %OUT%\obj_mu\smacker.obj %OUT%\obj_mu\cb_smk.obj %OUT%\obj_mu\muhost.res ^
   /link /BASE:0x200000 /DYNAMICBASE:NO /FIXED /NXCOMPAT:NO /SAFESEH:NO /SECTION:.game,ERW ^
   /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup user32.lib gdi32.lib winmm.lib || exit /b 1
echo Built: %OUT%\muhost.exe
