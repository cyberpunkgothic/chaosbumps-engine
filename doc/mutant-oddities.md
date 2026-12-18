# Attack of the Mutant: bugs, oversights, and leftovers

Once-over of the shipped files and `goose2.exe`, 18 December 2026 (read only; nothing fixed yet). Hidden things
(the `abracadabra` debug mode, the unreachable debug page, the empty cheat lists, `30.SMK`) are in
[mutant.md](mutant.md) under "Hidden things". The 1997 bug reports are in [known-bugs.md](known-bugs.md).
Scratch output: `.tmp/mucheck/` (`strings.txt`, `ui.txt`, `sndtable.txt`).

## Bugs and oversights in the code

- **Two music tracks can never play.** The music table (0x4E251C, 24 names of 0x104 bytes, ids 0x10C8 + n,
  loaded by 0x4623B0 from `data\<name>`, then `..\..\resource\audio\<name>`, a developer path):
  - Track 0 is `armorlow.wav`, but the disc's file is `ARMRLOW.WAV`. "armorlow" fits 8.3, so this is a rename,
    not CD truncation. The open fails and the track is silent.
  - Track 11 is `guitar.wav`, which isn't on the disc at all. (The `GUITAR` sound effect is a different thing:
    a WAV resource in the exe.)
  - No code asks for a track by a fixed number, and no level trip does (below). The tracks come from data not
    yet traced, so whether these two are ever asked for isn't known. If one is, there's no music, no crash.
- **Music trips do nothing.** A level "trip" word (bits 14-15 kind, 4-13 number, 0-3 palette; 0x47E380) of kind 0
  plays movie N, of kind 2 calls 0x47E5D0. Kind 1 (music) computes the track id, checks its range, and stops:
  there's no call. No level uses kind 1 anyway (all 12 worlds' `TRIP` chunks parsed: kind-0 trips all have
  movie 0 = palette change only; record sizes: type 2 = 5 bytes, 3 = 13, 4 = 6).
- **A sound preload names an empty slot.** The sound-effect table (0x4E3D7C, 0x14-byte names, index = id &
  0xFFF) has empty slots (5, 6, 10, 18-25, 27-30, 33-40, 42, 43, ...). Skipping the intro preloads slot 5, so
  FindResource is called with an empty name (seen in our log since step 7). Nothing plays it: no "sound not
  loaded" line in the runlog. Harmless.
- **Joystick centre.** 0x491180 (set-up; polled by 0x491728): centre = (max - min) / 2, which is only right when min is 0
  (should be (min + max) / 2). The dead zone is half of that (25 % of the travel). Only used with
  `UseJoystick = yes` (the CD's INI has `no`). This, or an uncalibrated stick, is the FAQ's "runs forward or keeps
  turning left with no input" (KB Q177055).
- **Not the cause of that bug:** saved games hold the scene, 23 story flags, a few counters and the name; nothing
  that steers. Arrow keys are flags set by WM_KEYDOWN / WM_SYSKEYDOWN and cleared by WM_KEYUP / WM_SYSKEYUP (both
  handled, so Alt+arrow strafing can't leave one stuck); the flags are also cleared when the game is switched
  back to (0x498A88 from 0x49871C).
- **Old saves still load.** The loader accepts five save sizes (0x51, 0x59, 0x5F, 0x67, 0x77 bytes), so saves
  from earlier builds were kept working. Only the "G2SV" mark is checked.

## Leftovers

- **Unused sound effects:** `JOG_METAL_3`, `JOG_METAL_4`, `METAL_DOOR_CLOSE`, `METAL_DOOR_OPEN` are WAV resources
  that no slot of the sound table names. (`VENDHUM` has two slots.)
- **Unused music:** `CREEP8.WAV` (346 KB) and `UPSLO8.WAV` (693 KB) are on the disc but not in the music table.
  `TEST.WAV` is named nowhere either. The table names `search7.wav` twice and `spiral.wav` three times.
- **Developer voice test:** a second table (0x4E4C88; ids 500-503) names `dtest.wav`, `brooke1.wav`,
  `brooke2.wav`, `brooke3.wav`. None is on the disc. Brooke's voice lines come from elsewhere.
- **Developer paths:** `..\..\resource\audio\%s` (the fallback for every music file) and the INI's
  `CDEmulationDir = e:\cd\` (read and written back, never used).
- **INI keys with no setting in the game:** `VolumeSpeech = 50` (read, clamped to 100, saved; the Settings page
  only has Music and Sound), `Thread`, `PreCue`, `ReverseStereo`, and the jump tuning
  (`JumpAccel = 1536   (default is 1536)`, the comment is part of the line).
- **Missing AVIs:** see mutant.md (only `pinkey01.avi`, via the `flo.cpp` enemy, can be asked for; a missing one
  is skipped).
- **Debug help** says "F4 ... Cycle letterbox"; F4 cycles the screen size.

## Text

- **Credits:** "Tim Steve Shatzberg" (Tina, Tom) and "David J. Wrigt": **fixed in ours** (0117bd5).
  "c/o Sandy Schvarr, Schvarr Agency" (four times) is probably Sandie **Schnarr** (Sandie Schnarr Talent, a Los
  Angeles voice agency); not changed, unconfirmed.
- **Fan-club page:** "'The Scream', The Official Goosebumps' Newsletter" (stray apostrophe); "R.L. Stine" here,
  "R. L. Stine" in the credits; "Ontario L4C3G5" (no space in the postcode).
- **Hints:** "Get a grip McGooster!" (no comma); otherwise clean. The costume and ending texts are clean.
- **Error text:** "Goosebumps: Mutant was not installed correctly" (the only place it's called "Goosebumps:
  Mutant"). Debug-only text ("it's width", "it's height") isn't shown to players.

## readme.txt

- "Be sure that you do not have Music and Sound Volume switched to off in the **controls** screen": they're on the
  Settings page.
- The 3-D card note talks about "Use Hardware Accelerator on the Graphics tab in the Settings dialog box"; the game
  has no such option (copied from another game's readme).
- "Integraph Intense 3D 100" (Intergraph); "Matrox Mga Ultima 2+"; "ATI Stereo FX" (a sound card) and "Jazz 3D
  Magic" are in both the sound and the video card lists.
- "Settings: Allows to change game settings"; "FAQ's"; "your parent's permission".
- Keys listed match the CD's INI (Look down is Insert, scan 82; Look up Page Up, 73; both are also numpad 0 / 9,
  since the game ignores the extended-key bit). Joystick buttons 1-4 match `JoyShoot/JoyJump/JoyOpen/JoySlide`
  (16/32/64/128).

## The 1997 reports (known-bugs.md), checked

| Report | Finding |
|---|---|
| Runs forward / keeps turning with no input | The joystick (above). Saves can't steer; key flags can't stick. In ours the joystick is real winmm, off unless `UseJoystick = yes`. |
| Countdown can't be heard with sound off | Confirmed design gap: the countdown is voice clips (`LS30S`, `LS10M`, ... resources) and the exe has no countdown text. |
| Wsock32.dll error | The exe doesn't import Wsock32 (kernel32, user32, gdi32, advapi32, winmm, smackw32, ddraw, dsound, msvfw32, avifil32): it came from elsewhere (Setup or the system). Not applicable. |

## Fixed in ours (18 December 2026)

The developer's choice: the music name, the joystick, and the text. All in `muhost.c`, as the game loads; the game's
files are untouched, and each fix checks for the 1997 exe's text first (else a "skipped" log line). The log says
"text fixes: 14 made".

- **Music track 0** (`TEXT_IN_PLACE`): the table entry `armorlow.wav` becomes `armrlow.wav`. 0x4623B0 builds
  `data\<name>` from it for both its CreateFile check and mmioOpen, so this covers both. `ARMRLOW.WAV` is 8-bit
  mono PCM at 15000 Hz, 1.1 s. Tested by pointing the castle's track (1, `lobby.wav`; current id 0xD0C9 at
  0x4E4A78) at each name with `--poke`: `armorlow.wav` gives "Failed to open wave file: armorlow.wav" in the
  runlog and silence; `armrlow.wav` plays (a looping tone in the `--wav` recording).
- **Joystick** (`my_joyGetDevCapsA`, `my_joyGetPos`): ours reports the X and Y range from 0 (max - min) and the
  position less the minimum, so the game's (max - min) / 2 is the true centre. The dead zone is left as it was.
  Not tested with a real stick (none here); without one the game starts and plays as before.
- **Text:**
  - Credits: the four "c/o Sandy Schvarr," lines now read "c/o Sandie Schnarr," (repointed: one character
    longer) and "Schvarr Agency" reads "Schnarr Agency" (in place). With the earlier fixes ("Steve Shatzberg"
    for Tina and Tom, "David J. Wright"), all seen on the credits page (About > Credits; contact sheets in
    `.tmp/mucheck/credits_sheet*.png`). The longer line fits the panel.
  - Fan club: "The Official Goosebumps Newsletter" (apostrophe dropped, in place). Checked in memory; the page
    needs clicks to reach that line.
  - Hint: "Get a grip, McGooster!" (repointed; checked in memory; the hint comes up in play).
- **Not done:** an on-screen countdown (a bigger job).

## Found while checking the fixes

- **The credits cut off "Pasadena":** "39 E. Walnut Street, Pasad" (Live Action, Miles Productions). The line is
  wider than the credits panel. As shipped; not changed.
