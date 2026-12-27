@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
rem Small Soldiers uses the RTS host and a separate game profile. Build for Win32 like build_ci.bat.
setlocal
cd /d "%~dp0"
set "OUT=%~1"
if "%OUT%"=="" set "OUT=build\x86"
if not exist "%OUT%\obj_ss" mkdir "%OUT%\obj_ss"
set "FINDER=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if /i "%VSCMD_ARG_TGT_ARCH%"=="x86" goto build
for /f "usebackq delims=" %%i in (`"%FINDER%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "SS_VS=%%i"
if not defined SS_VS exit /b 1
call "%SS_VS%\VC\Auxiliary\Build\vcvarsall.bat" amd64_x86 >nul || exit /b 1
:build
pushd "%OUT%\obj_ss" || exit /b 1
set "SRC=%~dp0src"
cl /nologo /O2 /W3 /wd4244 /wd4018 /wd4057 /c "%SRC%\core\ffmpeg\smacker.c" "%SRC%\core\ffmpeg\cb_smk.c" || goto err
rc /nologo /I"%SRC%\frontend" /fosshost.res "%SRC%\host\ss\sshost.rc" || goto err
cl /nologo /O2 /W4 /wd4996 /wd4054 /wd4055 /wd4152 /DCB_SOLDIERS /Fe..\sshost.exe "%SRC%\host\ci\cihost.c" ^
   "%SRC%\host\ci\ci_ddraw.c" "%SRC%\host\ci\ci_smack.c" "%SRC%\host\ci\ci_dsound.c" "%SRC%\host\ss\ss_video.c" smacker.obj cb_smk.obj sshost.res ^
   /link /BASE:0x200000 /DYNAMICBASE:NO /FIXED /NXCOMPAT:NO /SAFESEH:NO /SECTION:.game,ERW ^
   /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup user32.lib gdi32.lib winmm.lib || goto err
popd
echo Built: %OUT%\sshost.exe
exit /b 0
:err
popd
exit /b 1
