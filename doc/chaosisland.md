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
- `cihost.exe [--msgbox] [--trace] [--shot MS:FILE ...] [DATADIR] [-- GAME ARGS]`; `--shot` saves the game's
  own 640 x 480 picture as an 8-bit BMP that many ms after start (tests: no screen capture needed); DATADIR (default `.tmp\work\ci`) holds
  `setup\CIsland.exe` and `data\`. Log: `build\x86\cihost.log`.

## Progress

- **6a, 12 December 2026: the game starts in the host.** It runs its C runtime start, reads the registry,
  creates its mutex and window, loads its icon, strings and accelerators, opens its data through
  "Data Drive", then asks for DirectSound (ours fails: it shows "Could not initialize Direct Sound ... OK to
  continue without sound", answered OK), then DirectDraw (ours fails): it destroys its window and crashes
  (access violation) - it doesn't expect DirectDraw to fail. All 188 imports bind.
- **The developer's decision, 12 December 2026: never the real DirectX.** The game's own 640 x 480 mode switch is
  not wanted; as with HorrorLand and Shimai the picture is scaled up (`--real-dx` was removed untried).
- **6b, 12 December 2026: our DirectDraw** (`src/host/ci/ci_ddraw.c`). IDirectDraw / IDirectDraw2 (one
  object, two faces), surfaces, palettes, clippers; methods in ddraw.h slot order, the unneeded ones log
  "unimplemented". Every surface is an 8-bit top-down DIB section (so the game's GDI text through GetDC
  works). A presenter thread draws the primary, about 60 times a second when it changed, scaled with its
  shape kept and black bars, into the game's own window; that window is made an ordinary resizable one
  (the largest whole multiple of 640 x 480 that fits the work area: 2x = 1296 x 999 here) instead of the
  full-screen top-most pop-up. The window class's procedure is wrapped (RegisterClassA) and GetCursorPos
  is ours, so mouse positions reach the game in its own pixels.
  What the game does: DirectDrawCreate, QueryInterface(IDirectDraw2), GetDisplayMode, SetCooperativeLevel
  (0x11 = exclusive + full screen), SetDisplayMode(640, 480, 8), a primary with **2** back buffers (we make
  1; triple buffering only changes timing), Blt, Flip, CreatePalette(0x44 = 8-bit + 256 entries),
  SetPalette, Lock, BltFast, GetDC; it hides the cursor (ShowCursor) and captures the mouse (SetCapture).
  **The copyright screen shows correctly** (`.tmp/ci/s015.png`). About 3 s in, it reads registry values
  KBPS and LoVideo, sets SmackSoundUse and calls SmackOpen on a file handle (flags 0xFF040: it opens the
  video inside the archive through the handle); our stand-in returned nothing and the game crashed later
  (it does check SmackOpen's result; the crash came after).
- **6c, 12 December 2026: Smacker** (the developer's choice: FFmpeg's decoder as source, as Indeo 3 for HorrorLand;
  `src/core/ffmpeg/README.md`). `smacker.c` from FFmpeg n9.1 (= master), `cb_smk.c` reads the container as
  FFmpeg's demuxer. `cbtool smk` output = ffmpeg 9.0.2's for all 25 videos (pictures and sound).
  The videos (all in disk1.cfs): `intro`, `ingen`, `pplant`, `ship_beach`, `tvst`, `ending`, `Tutorial`,
  `brief1`-`brief12`, and an `a` version of the cinematics (introa ...: smaller files, same frames; the
  game picks them by the registry's LoVideo, a speed test, or under 1 MB of video memory). SMK2, 15 fps
  (66.66 ms), 11025 Hz mono 8-bit packed audio. The cinematics are **interlaced** (header flag 2: stored
  640 x 240 or 172, shown at twice that with every other line left as it was, normally black); briefings
  and Tutorial are full 640 x 480.
  **How the game plays one** (CIsland.exe 0x44B860, Ghidra `GAME=ci tools/re/ghidra.sh`, scratch
  `.tmp/ci_re/smack.c`): SmackSoundUseDirectSound, SmackOpen(file handle inside the archive, 0xFF040 =
  SMACKTRACKS + SMACKFILEHANDLE + SMACKNEEDVOLUME, extra -1), SmackVolumePan(all tracks, volume from its
  setting), centred at (320 - Width / 2, 240 - Height / 2); then until done: PeekMessage, else if
  !SmackWait and not minimised: 0x44B680 = (if NewPalette: Smack->Palette (8-bit RGB at +0x6C) into its
  palette + SmackColorRemap to it) SmackToBuffer(its locked surface), SmackDoFrame, copy every
  SmackToBufferRect rectangle (LastRect +0x380..+0x38C) on, SmackNextFrame until FrameNum (+0x374) ==
  Frames - 1. 0x44B810: SmackSoundOnOff(0) / SmackGoto / SmackSoundOnOff(1) to resume.
  **Ours** (`src/host/ci/ci_smack.c`): RAD's `Smack` struct layout; a frame is decoded when it becomes
  current (SmackOpen / NextFrame / Goto) so NewPalette is right before SmackDoFrame; interlaced videos
  report double height and fill even lines; one whole-frame rectangle; SmackWait by the clock (with a
  1 ms sleep: the game polls); no video sound yet. **The intro plays** (`.tmp/ci/v28.png`: the InGen logo).
- **6d, 12 December 2026: DirectSound** (`src/host/ci/ci_dsound.c`, commit `429e35c`). IDirectSound and
  its buffers (duplicates share the data), mixed in software at 44100 Hz 16-bit stereo and played with
  waveOut (8 blocks of 10 ms queued). Linear resampling from each buffer's rate; volume and pan in
  hundredths of a dB as DirectSound; the sum clipped as DirectSound's mixer does. A buffer's play cursor
  is how far the mixer has read it; the write cursor 10 ms later. `ci_stream_*`: sample queues for the
  videos' soundtracks (pushed as each frame decodes). `--mute` (mix, play silence) and `--wav FILE` (the
  mix, for checks) for test runs.
  What the game does: DirectSoundCreate, SetCooperativeLevel(3 = exclusive), a primary buffer set to
  **11025 Hz 8-bit mono** (we mix at 44100 Hz 16-bit instead: no loss to 8 bits), secondary buffers,
  Lock, GetCurrentPosition, Play; its music streams from a multimedia timer (timeSetEvent, 250 ms).
  **Result:** the whole intro plays with its sound (1:44) and **the main menu appears** with its music
  (`.tmp/ci/x118.png`; `.tmp/ci/run.wav`: the intro peaks at full scale as recorded, the menu music is
  much quieter). Without sound the game had crashed at that point.
- The default data folder is found from the exe (`build\x86\..\..\.tmp\work\ci`), so it runs from anywhere.
- Next: the developer's play-test (mouse in the menus, sound levels), then whatever it shows; the registry
  values not set yet (SFXVolume, MusicVolume, AudioVolume, ScrollSpeed, GameSpeed, InstallType, DisableCD,
  SanDiego, Tile Version, KBPS, LoVideo) take the game's own defaults; saving them is still to do (in
  memory only).

## First play-test and findings (12 December 2026)

What works: the mouse, the menus, the guided tour, a new game, Ian's Notes, choosing the team, quitting.
What doesn't, and what the exe and the run's log (`build\x86\cihost.log`) say:

- **"Unlicenced Copy" on the credits screen** (0x4447EC). The credits page finds its `PID` control and
  fills it with the registry string `PID` (0x43B9A0 = read a string with a default); "Unlicenced Copy"
  (0x477B6C) is the default. It's the product ID Setup saves, so this is not a licence check. Ours
  should set `PID`.
- **Super speed; boxes half drawn (tips, options, quit); game screen spoiled; credits buttons dead.**
  The game creates the primary with **2 back buffers** (caps 0x4218, triple buffering); we make 1. Its
  display object (constructor 0x412180) keeps surfaces at +0x3C onwards with a count at +0x4C, and
  clears them all with colour-fill Blts (0x412CB0). Our Flip swaps two buffers and returns at once,
  where real DirectDraw's flip waits for the refresh. The game measures its own rate (it saves `FPS`
  when it quits; 0x4336C6). The planned fix: a real flip chain with as many back buffers as asked for,
  rotated on each Flip, with Flip waiting for a 60 Hz refresh. Then re-test the boxes and credits.
- **Ian's Notes repeats its last 2 seconds when the window loses focus.** DirectSound silences the
  buffers of a cooperative window that isn't in front (unless they're made with GLOBALFOCUS or
  STICKYFOCUS). The game stops filling its streaming buffer but doesn't stop it; ours keeps playing
  the ring. The fix: the mixer skips non-global-focus buffers while the game's window is inactive.
- `GameSpeed` and `ScrollSpeed` default to 2 when unset (0x43326A), so they aren't the cause.
- **Videos:** Smacker frames are 256-colour, so (unlike HorrorLand's Indeo) there's no extra colour to
  recover. `Tutorial.smk` and the briefings are soft 640x480 screen recordings, and FFmpeg decodes the
  tour with the same speckles and smears (`build/preview/ci/tutorial_ffmpeg_2x.mp4`, checked by the developer).
  Interlaced (header flag 2, every other line): intro, ending, pplant, ship_beach, tvst, and their
  `...a` copies. The `...a` files (8MB mode) have the same frame counts, at a lower data rate.
- **"8MB mode" (checked 17 December 2026):** the game has two low-spec switches:
  - **Low video** (the `...a` cinematics). The video opener uses the `a` names when any of these is true:
    registry `KBPS` (default 0xFFFFFFFF) is under 0x226 (550); IDirectDraw's free video memory is 1 MB or less;
    or registry `LoVideo` is non-zero. None is set in ours, and our DirectDraw reports 64 MB, so ours always
    plays the full-rate files.
  - **Low memory** (DAT_0047BD50; the Readme's minimum is 8 MB of RAM, so this is the 8 MB machine's mode). Set at start when GlobalMemoryStatus says 12 MB of RAM or less, or registry
    `Tile Version` is non-zero; the game tests it in 12 places (not traced further). Real RAM is far
    above 12 MB and `Tile Version` is unset, so ours always runs the full mode. Start-up also fails if less
    than 5 MB of page file is free.

## Fixes 1-3 (12 December 2026, commit 2285dfd), awaiting play-test

- `cihost.c`: `reg_set_sz("PID", "ChaosBumps Engine")`.
- `ci_ddraw.c`:
  - The primary gets the asked-for back buffers (up to 3), each with FLIP caps, and the first with
    BACKBUFFER as well. `GetAttachedSurface` takes either cap.
  - Flip rotates the bits and DIBs round the chain under `g_cs`.
  - Flips are paced on a 60 Hz QPC clock (`g_shown`): if a flip is still pending, it waits with
    DDFLIP_WAIT, or else returns DDERR_WASSTILLDRAWING.
  - The log records "ddraw: N flips a second" every 10 s.
  - Releasing the primary frees the whole chain.
- `ci_dsound.c`: while the cooperative window (or the window that owns it) isn't in the foreground,
  buffers without GLOBALFOCUS/STICKYFOCUS, and the streams, are mixed into a buffer that is thrown away. So
  they keep their position, as in DirectSound.
- Tested: a muted 2-minute run gets through the intro to the main menu, with no errors and 2 back
  buffers made. The intro and the menu call Flip only once, so the pacing only comes into play in the game
  world, which is still untried.
- Video looks for the interlaced cinematics: `build/preview/ci/chaosisland_video_comparison.mp4`
  (made by `.tmp/ci/cmp/make.sh`).
- **The developer's play-test:** the PID showed correctly. Nothing else changed, and Ian's Notes now went quiet
  but repeated 1-2 s when focus came back.

## Second round (12 December 2026, commit b0e57c8)

What the developer's log and the new test aids showed. The game world never calls Flip: it draws into back
buffer 1 (3 Locks a frame) and BltFasts all of it to the screen. So the flip chain and the pacing were never
the cause. They stay, as they're right for DirectDraw.

- **Speed.** The main loop (0x44D200) caps a frame at 66 ms: `left = 66 - (GetTickCount after -
  before)`, and Sleep(left) only if 1 <= left <= 65. A frame measured as 0 ms never sleeps. Today a frame
  takes well under 1 ms, and GetTickCount moves in 15.6 ms steps, so the world ran at about **5,000 frames
  a second**. Fix: `PATCHES[]` in `cihost.c` changes `cmp edi, 0x42` at 0x44D262 to `0x43`, checked
  against the original bytes first, so a 0 ms frame sleeps 66 ms. The game's GetTickCount is now
  `timeGetTime` (1 ms steps). Result: exactly 15 frames a second, the same rate as the videos and,
  presumably, as designed.
- **GetWindowRect.** The game asks for its own window's rectangle and uses it as the drawing area of:
  - the mission screen (0x447C7D);
  - the credits pages (0x445221, 0x4452A4).

  In full screen it's (0,0)-(640,480). Ours returned the window's place on the desktop, which caused two
  faults:
  - The credits pages drew off screen, so their buttons seemed dead. The click did work: it loaded
    `credits_program.SPR` and so on, and changed the palette.
  - The map wasn't blanked behind the options, quit and tips boxes. Those boxes bring their own palette
    for colours 1-124, so the map showed through as speckles.

  Now answered as full screen (`ci_GetWindowRect`, game window only). The credits pages show their
  names, and the map is black behind the boxes.
- **Dialog palette switch (0x4129A0), for the record:** it blacks out the palette, BltFasts the frame,
  waits on GetBltStatus, then sets the new palette (from 0x412826, which only marks it changed if it
  differs).
- **Focus, second try.** Ian's Notes is a 2 s looping 11 kHz 8-bit buffer, topped up with 2,756 bytes
  every 250 ms at the game's own write position (it never reads the play cursor). While unfocused, the
  game stops topping it up. A buffer that plays on unheard (DirectSound's rule, our first fix) runs ahead
  of the writes, so after focus returns up to 2 s of old sound plays. Now non-global buffers **pause**
  while unfocused. Video soundtracks still run on unheard, because they follow the video clock.
  - Checked with `--unfocus 24000:27000 --wav`: the 3 s gap is silent, and the 0.5 s after it matches
    nothing in the 2.5 s before it (`.tmp/ci/repeat_check.py`, correlation 0.22).
- **Cinematics (the developer's choice):** line doubling is the default, and the original black lines are an
  option. F9 switches between them (swallowed by our window procedure), and the choice is kept in
  `%APPDATA%\ChaosBumps\ChaosIsland\settings.ini` (`interlaced=0/1`). Switching to the original look
  blacks the in-between lines again. There is no smoothing filter.
- **WM_ACTIVATEAPP** goes to the current page's method +0xA8. The briefing page doesn't Stop its
  buffer.

### Test aids (cihost)

| Option | What it does |
|---|---|
| `--stats` | Every 10 s, the busiest imports and the DirectDraw calls, as calls a second |
| `--click MS:X,Y`, `--key MS:VK` | Scripted input in game pixels. From the first one on, the game's GetCursorPos sees the scripted pointer |
| `--unfocus FROM:TO` | Posts WM_ACTIVATE / WM_ACTIVATEAPP and makes the mixer see no focus |
| `--dclick MS:X,Y` | A double click (down, up, WM_LBUTTONDBLCLK, up): the game's list boxes start on a double click |
| `--hold FROM:TO:VK` | The game's GetKeyState / GetAsyncKeyState see VK held (16 Shift, 17 Ctrl, letters by capital) from FROM to TO ms; up to 8. Posted keys don't set the key state, which the hidden combinations read (see [chaosisland-oddities.md](chaosisland-oddities.md)) |
| `--close MS` | The window's X (WM_CLOSE) at MS |
| `CI_TRACE=MS` (environment) | Traces imports from MS on (budget 20,000 calls) |
| `CI_DDTRACE=MS` (environment) | Traces Blt, BltFast, Lock, Flip, palette calls (400 lines) |
| `CI_DSTRACE=MS` (environment) | Traces buffer Play, Stop, Lock, positions (600 lines) |
| `--dump MS:FILE`, `--poke MS:ADDR=VALUE` | Writable memory to FILE (u32 base, u32 size, bytes per region; `.tmp/ciaggro/objs.py` lists the objects); a DWORD into memory (heap addresses move between runs) |
| `CI_TEST_THEFT=MS` (environment) | After MS, the first hunter that can take things and comes within 6 tiles of an ally carries the baby T-rex (Mission 7) |
| `CI_TEST_RAID=MS` (environment) | After MS, the first such hunter within 8 tiles of a guarded player building attacks it |
| Lose watch (always on) | Every 100 ms, the mission script's result, team counter, own counters (+0x48..), base camp flag, supplies, cheapest recruit, the game's team slots, and the real team on the map. When the result turns lost, the last snapshots go to the log and memory to `lose-N.dmp` beside cihost.exe. The `lose` cheat bypasses it (it posts the end directly) |
| Music watch (always on) | Logs a line when the music player (0x48DCF8) changes track (+0x40C) or state (+0x408: 2 playing, 3 paused), its buffer starts or stops, the focus pause changes, or the music setting byte (0x47BD3D) changes. The stream loops by itself (opened with loop on), so a steady track logs nothing |
| Crash dump (always on) | The first access violation also writes `crash.dmp` (the `--dump` format) beside cihost.exe, before the EXCEPTION lines go to the log |
| Data-fix log (always on) | "level file: NAME" for every `*-pre.ldf` read (which difficulty's file a mission used), "data fix: ..." / "data fix skipped ..." for the level-file fixes, "text fix: ..." at start, "string fix: ID" when a fixed message is loaded (doc/chaosisland-oddities.md, "Fixed in ours (17 December 2026)") |
| `CI_TEST_LOSE=MS` (environment) | At MS, sets the mission script's result to lost (tests the lose watch; the game shows Mission Lost as usual) |
| `--shot` | Also writes `PATH.back1.bmp`, `PATH.back2.bmp` |
| `--fps N`, `--reg NAME=N`, `--record FILE.mp4`, `--for MS` | Frame cap, registry preset, 60 Hz screen video via ffmpeg, clean end (see "Trial at 30 fps") |
| `--settings DIR` | `registry.reg` and `settings.ini` in DIR, not in %APPDATA% (always use it in test runs) |

Route to the game world (timings from the host's start; scripted runs sometimes slip, so check the shots):

```
--key 5000:27 --click 8000:510,390 --click 10000:171,120 --key 15000:27 --click 19000:360,367 --click 22000:133,153 --click 23000:345,153 --click 24000:133,285 --click 26000:360,375 --click 29000:290,380
```

The steps are:
1. Escape skips the intro.
2. PLAY.
3. EASY.
4. Escape skips the briefing video.
5. OK on the briefing (Ian's Notes is at 276,367).
6. Pick Ian, Nick and Eddie.
7. Click the helicopter.
8. OK on the tips box.

In the world, OPTIONS is at 556,372 and the power button at 612,446. The credits button is at 110,75,
and PROGRAMMING at 100,60.

## Third round (12 December 2026)

### Shipwreck video specks (commit d5df4ce)

- **Report:** in the developer's play-through, blue specks showed on the beach and in the lightning of
  `ship_beach.smk`.
- **Cause:**
  - FFmpeg's decode is clean, and our pixels are identical to it, so the fault was in the palette.
  - On a palette change, the game builds its own palette from the video's (0x44B5C0). The copy loop runs
    255 times, so entry 255 keeps leftover stack contents (1, 7, 234: blue).
  - The game then calls `SmackColorRemap(smk, entries, 256, 4)`. RAD's library maps each video colour to
    the nearest colour of that palette, so the original never shows entry 255. We ignored the call.
  - The beach's whites use 255 (and also 246-248, 7 and 8, which are copied correctly).
- **Fix:** we now build the remap (an exact match keeps its number; otherwise the nearest RGB) and apply it
  as frames are copied out. One colour moves: 255 to the nearest white.
- **Checked:** with `CI_SMKFILE=...ship_beach.smk` (a new test aid that plays the file in place of the
  intro), the beach frame matches the developer's shot without the specks, and no pixel uses 255.

### Game speed, investigated (nothing changed; the developer's request)

- **What the developer saw:** the default speed feels a little slow, and the maximum feels like the game he
  remembers.
- **GameSpeed (registry, 0-4, default 2; Options slider):** a divider in the game's tick (0x420B10). Each
  drawn frame increments a counter, and the simulation steps when it reaches `{6, 5, 4, 3, 2}[GameSpeed]`
  (0x420CCB).

  | GameSpeed | Frames per step | Steps a second at 15 fps | at 30 fps |
  |---|---|---|---|
  | 0 | 6 | 2.5 | 5 |
  | 2 (default) | 4 | 3.75 | 7.5 |
  | 4 (maximum) | 2 | 7.5 | 15 |

- **ScrollSpeed (0-4):** 2, 4, 8, 16 or 32 px a frame (0x420E73), also per frame.
- So everything scales with the frame rate. Our frame rate is the patched cap's 15 a second (see the
  second round). **Our maximum equals the default at 30 fps exactly**, which fits the developer's impression:
  the original he remembers likely drew about 30 frames a second.
- **Why the original could beat its own cap:** the cap measures each frame with GetTickCount and skips the
  sleep on a "0 ms" frame.
  - If GetTickCount moved in coarse steps on the developer's old system (often quoted as about 55 ms on
    Windows 95/98, not verified here), most frames measured 0 ms and didn't sleep.
  - The rest measured one step and slept only the remainder (66 - 55 = 11 ms).
  - A Pentium-class PC taking about 25-35 ms a frame would then run at roughly 25-35 fps, not 15.
  - On today's PCs the same bug gives thousands of frames a second.
- **How to measure the original:** the game writes `FPS` to its registry key when it quits (0x4336A0).
  That's the frames drawn times 1000, divided by the ms played over the whole session, so the original's
  real average frame rate.
  - Play a mission for a minute or two in the PCem reference pack, quit, and read `FPS` from a copy of the
    pack's registry.
  - Repeat on real Windows 98 hardware if available.
- **Options for a later decision:**
  - (a) Set the frame cap to the measured rate. A cap byte change, e.g. 33 ms for 30 fps. Animation and
    scrolling then run at the original's pace too.
  - (b) Keep 15 fps and change the divider table. Only the simulation speeds up; animation and scrolling
    stay as now.
  - (a) is closer to how the game looked on period PCs.
- **Fizbin:** the developer spotted "Fizbin" in the THANK YOU credits pages (`credits_thank*.SPR`). It's the
  same word as HorrorLand's maze cheat, so it's something shared by the two DreamWorks Interactive teams.
  It may be a pet; it's also the made-up card game from Star Trek ("A Piece of the Action").

## Reference: the original in PCem (12 December 2026)

- **Launcher:** `ChaosIslandReference.bat` in the project folder. Like `MazeReference.bat`, it is local
  and not published.
- **What it runs:** a copy of the Collection Chamber PCem pack, in `.tmp\ciref` (661 MB, kept locally):
  - PCem v14;
  - Windows 95 on `HDD\250-WIN95.img`;
  - the game CD `CD\JPC.iso`, byte for byte `CIsland.iso`;
  - the machine: a Pentium on a 430VX board, S3 ViRGE/375, AWE32, Voodoo, 128 MB.
- **The copy was checked:** the disk, CD, PCem.exe and config SHA-1s match the pack. The original pack in
  the reference folder isn't touched.
- **Windowed:** the pack's own `Run.bat` adds `--fullscreen`.
- **To rebuild:** copy the pack's folder over `.tmp\ciref` again.
- **First use planned:** measure the original's frame rate.
  1. Play for a minute or two.
  2. Quit the game, so it writes `FPS` (see "Game speed").
  3. Shut Windows down.
  4. Read the value from the disk copy's registry, as was done for HorrorLand: DOS-mode
     `regedit /L /R /E` in DOSBox-X on the image.

### Result: the original runs at about 21 fps (12 December 2026)

- **Measured:** the developer played mission 1 in PCem with the default GameSpeed 2 and ScrollSpeed 2.
  The registry then held `FPS = 0x15`, which is **21 fps** averaged over the session.
- **How it was read:** `.tmp/ciref_read/export.conf` is a DOSBox-X config. It mounts a copy of the
  image (`imgmount -size 512,63,16,511`), runs `ver set 7 10`, and runs
  `regedit /L /R /E e:\all.reg`. The exported registry is in `host/ALL.REG`.
- **Compared with ours:** our patched cap holds 15 fps.
  - At the default speed (one sim step every 4 frames) the original makes 5.25 steps a second.
    Ours makes 3.75, so ours runs at 71 % of the original.
  - Our fastest speed (every 2 frames, 7.5 steps a second) is about 1.4 times the original
    default. This agrees with the developer's "max feels like what I'm used to".
- **What the developer saw:** speed in PCem drifted up and down now and again. This fits the original's
  broken cap: whether a frame sleeps depends on timer granularity and how long the frame took.
  The waterfall at the top left of mission 1 also animated more smoothly. That fits the extra
  frames, because animation runs once a frame, not once a sim step.
- **Caveat:** this is one emulated machine. A real Pentium of the day could differ.
- **Options (not changed; awaiting the developer's decision):**
  - (a) Cap at about 21 fps by patching the loop's 66 ms frame time (and the 0x43 bound) to about 48 ms. Speed and smoothness
    would both match.
  - (b) Keep 15 fps and change only the divider table. Speed would match, but animation would
    still be coarser.

### Trial at 30 fps (12 December 2026)

The developer asked for a 30 fps test and a video comparing it with 15 fps sped up.

- **New test options:**
  - `--fps N` patches the cap's frame time (`add edi, 0x42` at 0x44D25D) and the bound after it
    (0x44D262).
  - `--reg NAME=NUMBER` presets a registry number, for example `GameSpeed=4`.
  - `--record FILE.mp4` pipes the screen at 60 Hz into ffmpeg. It uses CreateProcess, because
    `_popen` hangs in a GUI program. Frames sit on a fixed wall-clock grid from the log's zero.
  - `--for MS` ends the run cleanly. ExitProcess is now ours, so the video is always finished
    properly.
- **Build:** `build_ci.bat [OUTDIR]` builds a test copy (for example `build\x86t`) while
  `build\x86\cihost.exe` is running.
- **The runs:** three runs with the same route and orders, in `.tmp/ci/fps`. Each sends two
  team members walking at 35-39 s and again at 50-54 s.

| Run | Options | World frame rate |
|---|---|---|
| A | as now (15 fps, GameSpeed 2) | 15.0 |
| B | `--fps 30` | 29.6 (33 ms frames) |
| C | `--reg GameSpeed=4 --reg ScrollSpeed=3` | 15.0 |

- **B and C** run the simulation at the same 7.5 steps a second and scroll at the same 240 px a
  second.
- **Video:** `build/preview/ci/chaosisland_fps_comparison.mp4`, 57 s:
  - all three side by side for 31-66 s;
  - a 3x close-up of B and C (the waterfall corner) for 44-66 s;
  - sound from B.
- **Nothing is changed by default:** with no options the host still caps at 15 fps.

### The developer's choice: C, built in (12 December 2026)

- **Why C:** it walks and animates as fast as B, but the mouse pointers, which animate once a frame,
  keep a comfortable rate at 15 fps.
- **How it fits the speed settings:** the developer picked option (b), so the settings shift up and the
  middle one (the default) has C's pace. Both changes are in `PATCHES[]` in `cihost.c`.

| Setting | Frames a step, original (0x420B22) | Frames a step, ours | Scroll px a frame, original (0x420E75) | Scroll px a frame, ours |
|---|---|---|---|---|
| 0 | 6 | 4 | 2 | 4 |
| 1 | 5 | 3 | 4 | 8 |
| 2 (default) | 4 | 2 | 8 | 16 |
| 3 | 3 | 1 | 16 | 32 |
| 4 | 2 | 1 | 32 | 32 |

- **The top two settings are the same speed:**
  - A step can't be shorter than one frame.
  - The scroll code carries at most one 32-pixel tile a frame, so 32 is its limit.
- **Other readers of the settings:** xrefs to 0x47BD3A and 0x47BD3B show only these two places, the
  registry load (0x43327A) and the options screen.
- **Checked:** a run with no options (`.tmp/ci/fps/D.mp4`) matches run C. The team members are in the
  same places at 40, 45 and 57 s, and the world runs at 15.0 fps.

## Settings are saved (12 December 2026)

- **File:** the registry values the game writes are kept in `registry.reg`, next to `settings.ini`, in
  `%APPDATA%\ChaosBumps\ChaosIsland`. These include the speeds, the volumes, the next tip, whether
  tips show at start, and the video values.
- **Format:** REGEDIT4, under the original's key
  `HKEY_LOCAL_MACHINE\SOFTWARE\DreamWorks Interactive\ChaosIsland`.
- **When it's written:** after every `RegSetValueEx`, through a `.new` file and then a replace. It is
  loaded at start.
- **Host-owned values:** `Installed Directory`, `Data Drive` and `PID` are never saved or loaded.
- **Tests:** `--settings DIR` puts both files in DIR instead. Use it, especially with `--reg`.
- **Checked:** configure is at 125,280 on the options screen. Game speed notches are at x 242-366
  (y 135), and scroll speed notches at y 165. OK is at 365,370.
  - With game speed 3, scroll speed 1 and OK, the file held `GameSpeed` 3 and `ScrollSpeed` 1.
  - The next run read both back, and the sliders showed them.
- **Caveat:** a `registry.reg` exported from an original install reads in too. But its speed numbers
  now mean our shifted speeds.

## For the bug-fixing stage: reported shipped bugs

- **Team members missing after loading a save (not yet looked into).** The game's Wikipedia page
  quotes the reviewer Laprad on "one very frustrating bug that can absolutely wreck a player's
  progress on a mission". In it, team members who weren't present at a save point are often missing
  from the level when the save is loaded.
  - The developer doesn't remember meeting it, or which situation it means.
  - **The review's own words** (Adrenaline Vault, David Laprad, 11 November 1997, page 2, via the Wayback
    Machine): "If you save your game, quite often, team members that are not on screen at the save point will
    not be in the game when it is reloaded. Once, I had three team members and three units of three dinosaurs
    each at various points throughout the map. I saved the game with only Ian visible, and quit. When I later
    reloaded the game, Ian was the only member of the team on the map. (This bug replicated itself on numerous
    occasions.)" The same review also reports two more bugs: music switched off in Options comes back after
    any non-game menu (such as Save), and double-clicking a character sometimes plays several voice lines at
    once.
  - **Save code read (12 December 2026; decompiles in `.tmp/ciaudit/ci_save.c`, `ci_sv*.c`, `ci_ld.c`):**
    - Saves are `SAVEGAME.NNN` in the game's folder (`Installed Directory`); since 18 December 2026 ours keeps them in
      the settings folder (doc/frontend.md, "The importer"). The writer is 0x43C7E0: "SHDH",
      version 7, the name, two flag bytes, then the world (0x42D970), the game state (0x437830) and the
      screen/view (0x4214E0).
    - The world writes, in order: its fields, 5 slots of 12 bytes at +0x694 (an object ID plus 6 bytes:
      the equipment assignments; `assignequipment.ldf`'s page uses them), the +0xC list (0x24-byte nodes,
      likely unit groups; units refer to them by index), the +0x20 object, then the object lists +0x10, +0x14
      and +0x18 (each object as a class tag plus its own writer), and the +0x3C events. The loader 0x42E120
      reads them back in the same order (no layout mismatch), creating objects through the class registry
      0x43D430.
    - After loading, 0x42EB20 turns saved object IDs back into pointers (0x42EAA0). It searches only lists
      +0x10, +0x14 and the +0x20 object's list. Anything that refers to an object in +0x18 by ID would come
      back NULL. Not yet known which list holds what.
  - **Tests in ours (12 December 2026; `.tmp/cisave/t1`-`t6`):** Mission 1 (three team members, no
    dinosaurs). (1) The view moved away from everyone, then save and load in the same run; (2) the same save
    loaded from the main menu after a fresh start; (3) one member walking when saved, the others off screen,
    then loaded from a fresh start. **All three members came back every time.** Not reproduced. Laprad's case
    had more members spread over a bigger map, and groups of hatched dinosaurs.
  - **Next:** a later mission with hatched dinosaur groups (a play-tester save, or scripted on a developer
    level). Then compare the object lists before saving and after loading (a host-side dump of the world's
    lists).
  - **Test runs write saves into `.tmp/work/ci`** (the game's folder), which the play-tests share.

## Mouse lock (12 December 2026, commit 1880d86)

- **Why:** the developer asked for it. The map scrolls when the pointer is at an edge, and in a window it was easy
  to overshoot onto the desktop. HorrorLand's player has the same lock (`SDL_SetWindowMouseRect`).
- **How it works in Chaos Island** (`ci_wndproc` in `ci_ddraw.c`):
  - While the window is active, the real pointer is clipped (`ClipCursor`) to the picture.
  - The clip starts on the first mouse move inside the window, so a title-bar click can still drag the
    window.
  - It is lifted when the window loses focus, and while it is moved or sized. It follows a move or a
    resize.
- **Switching it:** F10 turns it off and on. F10 arrives as `WM_SYSKEYDOWN`. The choice is kept as
  `mouselock=0/1` in `settings.ini`, and the default is on.
- **The game never clips the pointer itself:** it has no ClipCursor or SetCursorPos imports.
- **Tests:** scripted runs (`--click`, `--key`, `--unfocus`, `--for`, `--record`) never lock.
- **settings.ini:** it now holds several keys, through `ci_setting_get` / `ci_setting_set` in `cihost.c`.
  The F9 setting is stored as `interlaced`. A test that pre-set `mouselock=0` and then pressed F9 kept
  both lines.
- **Not covered by the scripted tests:** the lock itself, because that would take over the real mouse.

## Full screen (12 December 2026)

- **Why:** the developer asked for it. The host only had a window: the game's own request for a 640 x 480
  full-screen mode is kept as a scaled window, and a real mode switch stays ruled out.
- **How:** F11 or Alt+Enter (`ci_wndproc` -> `set_fullscreen` in `ci_ddraw.c`). The window becomes a
  border-less `WS_POPUP` covering its monitor (`MonitorFromWindow`), and the presenter scales the picture
  into it, keeping its 4:3 shape with black bars. Going back restores the window's last place and size
  (`GetWindowPlacement` / `SetWindowPlacement`). Alt+Enter's `WM_SYSCHAR` is swallowed (no beep), and the
  game never sees either key. The mouse lock follows the new size.
- **Remembered:** `fullscreen=0/1` in `settings.ini`, applied when the window is made. The default is a
  window.
- **Checked:** `cihost --settings .tmp/ci/full --key 5000:122 --key 7000:122 --for 9000` with
  `fullscreen=1` preset. The log shows full screen on at start (client 2560 x 1440, picture 1920 x 1440 at
  320,0), off at 5 s (1280 x 960), and on again at 7 s; the setting was saved. The mouse in full screen
  goes through the same `to_game` mapping as in a window.

## The window's X (12 December 2026)

- **Why it was greyed:** the game does it. Right after making its window it calls
  `EnableMenuItem(GetSystemMenu(w), SC_CLOSE, MF_GRAYED)` (0x43315E), and its window procedure returns 0 for
  `WM_CLOSE`. On the real thing the window was a title-less full-screen pop-up, so it had no X to offer.
- **Ours:** `make_window` enables Close again (`enable_close`, also on every activation). The log says
  "Close in the system menu: enabled" (the game greys it at 47 ms, we enable it at 109 ms). `WM_CLOSE` (the X
  or Alt+F4) asks "Quit Chaos Island? Anything since your last save will be lost." (No is the default), then
  ends the run the way `--for` does (`ci_record_stop`, `ExitProcess(0)`).
- **Why not through the game:** its `WM_COMMAND 0x9C47` only calls `PostQuitMessage`, and its page loops ignore
  WM_QUIT (tried: the game kept running). The menu's QUIT ends the page loop instead (0x433850: next page -1).
  0x433620 then tears down: it stores an FPS figure (`RegSetValueEx("FPS")`), `DestroyWindow`, and
  `ExitProcess(1)`. Settings are saved as they change, and a mission isn't saved on quitting, so leaving at
  once loses nothing the menu's QUIT would keep.
- **Test aid:** `--close MS` sends `WM_CLOSE`. Scripted runs don't ask. Checked in the intro (6 s) and on
  the main menu (12 s): exit 0 at once both times.

## Scrolling the map with the keys (18 December 2026)

Ours, at the developer's request: the arrow keys and W, A, S, and D scroll the map, diagonals included. The original only
scrolls with the pointer within 10 pixels of an edge.

- **The original:** the map view's tick (0x420B10) calls 0x420E50 (moves) and then 0x421270 (decides). 0x421270 sets the
  direction at view +0x494 (0 up, then clockwise to 7 up-left) and the scrolling flag at +0x490; the move runs until the
  map is back on a whole tile. It decides nothing while scrolling, with a dialog open (+4 -> +0x2D0), or with +0x478 or
  +0x488 set.
- **Ours:** `view_pan` (`cihost.c`) replaces that one call (0x420B73). With a key held it sets the same two fields under
  the same conditions, so speed, limits, and drawing stay the game's; otherwise it calls the original.
- **The pointer** keeps its normal shape during a key scroll (hook at 0x41F476).
- **Off** with Ctrl or Alt held and while the cheat box is open (it takes typing), or with `keyscroll=0` in
  `settings.ini`.
- **Checked in Mission 1:** right arrow, D, S, S + D, D then A and S then W (back to the start), `keyscroll=0`, the
  cheat box, and the pointer at the edge.

**Test runs can go side by side now.** With `--settings` the game's "already running" lock is private, and scripted runs
are no longer paused when their window isn't in front (`--unfocus` still works). Each run needs its own copy of the host,
because the log is written beside it. The same goes for `muhost`.

## Low end graphics mode (18 December 2026)

`lowend=1` in `settings.ini` (default 0) turns on the game's own 8 MB version; the host sets registry `Tile Version` from it
at every start, so a value saved in `registry.reg` can't keep it on. `setchaos.exe` has two separate boxes: "Always use
8 MB version" (`Tile Version`, this one) and "Always use low resolution videos" (`LoVideo`, not offered).

- **What changes:** the maps are drawn with a second, simpler set of graphics (ground, cliffs, waterfall, bridges, and so
  on). Units, menus, and videos looked the same.
- **Checked:** Mission 1 beside the normal mode; Missions 2 (with our dock reveal), 6, 10, and 12 started and scrolled. A
  Mission 10 save made with full graphics loads in either mode, in the same place. None was played through.

## Enhanced AI (18 December 2026)

`enhancedai=0` in `settings.ini` (default 1) gives back the original's AI: the five hooks behind "Allies help"
(0x423340, 0x418D20, 0x40F790, 0x40FA50, 0x429540; see [chaosisland-oddities.md](chaosisland-oddities.md)) are not put in.
Only the AI: speed, the level-data fixes, the voice and music fixes, and the Mission 2 dock stay as ours.

- **Checked:** the logs' patch lists differ by exactly those five (24 and 19), and Missions 1 and 12 run either way. No
  fight happened in those runs (up to 108 s), so the difference in a fight hasn't been seen side by side.
- The test aids `CI_TEST_RAID` and `CI_TEST_THEFT` live in one of those hooks, so they do nothing with `enhancedai=0`.
