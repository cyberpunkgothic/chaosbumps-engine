# Chaos Island host (The Lost World: Chaos Island, 1997) - working notes

Started 12 December 2026 (plan step 6). The plan, as agreed on 7 December 2026: run the original
`CIsland.exe` in our own 32-bit host on Windows, with our own DirectDraw / DirectSound / Smacker in place of
the real ones, and replace the game's routines piece by piece later (as OpenRCT2 did). An x86 emulator for
macOS / Linux comes later. Archives are FSH2, as HorrorLand's (`doc/formats.md`).

## What CIsland.exe needs (`tools/re/peinfo.py`, 12 December 2026)

- 32-bit PE, MSVC (linker 5.2), built 10 September 1997 (timestamp 0x34160189; the file date is 16 September), image base 0x400000, size
  0x9D000, entry 0x457130. **No relocations**, so it can only run at 0x400000.
- 188 imports: KERNEL32 90, USER32 55, GDI32 19, smackw32 12, WINMM 5, ADVAPI32 5 (registry), MSVFW32 1
  (`MCIWndRegisterClass`), COMCTL32 1 (ordinal 17, InitCommonControls).
- **DirectX is loaded at run time**: `LoadLibrary("ddraw.dll")` + `DirectDrawCreate`, `LoadLibrary("dsound.dll")`
  + `DirectSoundCreate`. The only DirectX interface GUID in the exe is `IID_IDirectDraw2`: no Direct3D, no
  3D sound, no clippers by GUID. So the DirectX we must imitate is DirectDraw (IDirectDraw2, surfaces,
  palette) and DirectSound (buffers).
- `smackw32.dll` (not on the extracted disc copy; the installer put it in place): SmackOpen, SmackClose,
  SmackDoFrame, SmackNextFrame, SmackWait, SmackGoto, SmackToBuffer, SmackToBufferRect, SmackColorRemap,
  SmackSoundUseDirectSound, SmackSoundOnOff, SmackVolumePan. Ours will decode Smacker itself (25 `.smk` in
  the archives).
- Registry key `HKLM\Software\DreamWorks Interactive\ChaosIsland`; values read at start-up: SFXVolume,
  MusicVolume, AudioVolume, Tile Version, InstallType, Data Drive, GameSpeed, ScrollSpeed, DisableCD (also
  in the strings: Installed Directory, StartupTips, SAVEGAME). Mutex "DWI Chaos Island MUTEX", window
  message "DWI Chaos Island FINDER", window class "DWI - Tile Game".
- Data files named in the exe: `disk1.CFS`, `disk2.CFS` (under `DATA\`), `*.ldf` screen layouts,
  `*.pal`, `*.spr`, `*.ast` / `*.aud` sound, level names Level1-Level12 plus `sandiego`, `e3Chaos`, `e3Level3`.

## The host: `src/host/ci/cihost.c` (build: `build_ci.bat` -> `build\x86\cihost.exe`)

- **Where the game sits.** Windows maps a code-page table (`C_850.NLS`) at 0x400000 during process start-up,
  before any of our code runs (seen with the host linked at 0x10000000; `LoadLibraryEx` then put the exe at
  0x020A0000). Only the exe image itself is placed earlier, so the host is linked at 0x200000 and has an empty
  executable section `.game` (0x219000-0x599000, no bytes in the file) that covers 0x400000-0x49D000; the
  host copies CIsland.exe's headers and sections in by hand. Linked without SafeSEH table (the game's own
  `_except_handler3` frames point into `.game`), DEP or ASLR. Windowed subsystem (no console).
- **Imports**: every one goes through a 21-byte stub (`pushad; push imp; call on_call; popad; jmp [real]`)
  that logs its first call with the caller and four arguments (`--trace`: every call). Real Windows
  functions for most; ours for GetModuleHandle(NULL) / GetModuleFileName (the game's module), GetCommandLine,
  LoadLibrary / GetProcAddress (to hand out our DirectDrawCreate / DirectSoundCreate), MessageBox (logged,
  answered OK; shown only with `--msgbox`), the registry (in memory) and smackw32 (stubs).
- Resources need nothing: LoadIcon, LoadString and LoadAccelerators with hInstance 0x400000 work on the copy.
- `cihost.exe [--real-dx] [--msgbox] [--trace] [DATADIR] [-- GAME ARGS]`; DATADIR (default `.tmp\work\ci`) holds
  `setup\CIsland.exe` and `data\`. Log: `build\x86\cihost.log`.

## Progress

- **6a, 12 December 2026: the game starts in the host.** It runs its C runtime start, reads the registry,
  creates its mutex and window, loads its icon, strings and accelerators, opens its data through
  "Data Drive", then asks for DirectSound (ours fails: it shows "Could not initialize Direct Sound ... OK to
  continue without sound", answered OK), then DirectDraw (ours fails): it destroys its window and crashes
  (access violation) - it doesn't expect DirectDraw to fail. All 188 imports bind.
- Next, 6b: our DirectDraw (IDirectDraw2, surfaces, palette) drawing into an SDL3 window, then DirectSound,
  then Smacker. `--real-dx` (hand the real DirectX to the game) is untried: it would switch the desktop
  to 640 x 480 in 256 colours.
