@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
rem Fetch the SDL3 development files for MSVC into third_party\SDL3 (not kept in git).
setlocal
set VER=3.4.22
cd /d "%~dp0.."
if exist third_party\SDL3\include\SDL3\SDL.h (echo SDL3 is already in third_party\SDL3 & exit /b 0)
if not exist third_party mkdir third_party
set ZIP=%TEMP%\SDL3-devel-%VER%-VC.zip
curl -L -f -o "%ZIP%" https://github.com/libsdl-org/SDL/releases/download/release-%VER%/SDL3-devel-%VER%-VC.zip || exit /b 1
"%SystemRoot%\System32\tar.exe" -xf "%ZIP%" -C third_party || exit /b 1
move third_party\SDL3-%VER% third_party\SDL3 >nul || exit /b 1
del "%ZIP%"
echo SDL3 %VER% is in third_party\SDL3
