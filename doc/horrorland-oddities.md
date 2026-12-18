# HorrorLand: bugs, oversights, leftovers and easter eggs

A once-over of the shipped files (12 December 2026), from the fan-merged disc in `.tmp/work/hl`, whose
`disk1.cfs`, `disk2.cfs`, `index.mdi` and `gb.exe` match the original two discs byte for byte. The
working files are kept locally in `.tmp/audit/`: `dis_all.txt` (every script disassembled), `refs.py` (archive
entries against the names that scripts and gb.exe use), `dead.py` (unreachable code and one-sided
flags), and Ghidra decompiles `d_*.c`.

## Shipped bugs

- **The museum sunglasses softlock** (found 12 December 2026 from Microsoft's KB Q158339; details in
  [known-bugs.md](known-bugs.md)). In hp340 a second pair of sunglasses dropped on an already-covered statue is
  destroyed, so the scarab can never be taken. Either statue.
  - **Fixed in ours (the developer, same day).** A drop of either pair on a statue that is already covered is skipped
    (`sunglasses_covered`, both VMs): nothing happens and the pair stays in the hand. The log says
    "sunglasses on a covered statue: kept (ours)". Checked: all four drops with each statue flag set
    (`--set 0x80000087=1 --event 0x56D1EE5E@500`; `hlvm.py run` now takes `--set` too) match in both VMs.

- **Riddle 5 has no video.** The riddle wall (wv130, op 1E sub 0 at 0x40C710) plays riddle *n* from a
  19-name table in gb.exe (0x442888). Entries 1 (`wv130r2.gvd`), 5 (`wv130r7.gvd`) and 13
  (`wv130n4.gvd`) are not on the disc. Riddle 1 is never unlocked (flag `$80000003` is never set) and
  entry 13 is never asked for, but **bb200 unlocks riddle 5** (`$80000007 = 1`,
  `$C0000051 = 5`, at bb200 0x08A0). Back at the wall, the load fails quietly: the file lookup
  (0x4065B0) returns 0 for an unknown name, so there's no disk prompt and nothing plays. Because nothing
  plays, `END_ridwall` never arrives, the wall's busy flag `$80000000` stays set, and the wall ignores
  clicks until you leave the scene. Riddle 5 is marked as seen, but when the cycle of seen riddles is
  reset it comes up again. bb200 retires the riddle (`$8000002F`) once you solve its puzzle, so the bug
  only shows between those two events. This hasn't been confirmed in the running original.
  **Fixed in ours** (commit `bb2cbe0`, the developer's choice: skip it): the unlock flags of riddles with no
  video are never set, including when a save is loaded, so the wall plays the next riddle as if riddle 5
  had never been unlocked. If one is asked for anyway, `END_ridwall` is posted at once. Both VMs.
- **ms230 checks a flag nothing sets.** `if $80000120: set $800000DA, 1` runs at scene start, but no
  script writes `$80000120`. So `$800000DA` is never set, and the scene's first branch (hide
  `#311A0B0C`) never runs.

## Cut or disabled content

- **Three riddle videos were cut** (above). wv130 also holds unreachable code (0x03F0 to 0x0531,
  after an `end`) listing the riddle videos in 19 numbered slots, with slots 2, 4 and 7 left empty. It
  looks like the older version of the table that gb.exe now holds.
- **A developer shortcut in Vv300 (Space).** The `KEY_SPACE` handler (`#20CDCC89`) starts with `end`.
  The code after it would set `$8000008F` and `$800000A9` and show `#0F8E9BAC`, the item you normally
  get in vv420 and use in dc400. That is a skip-ahead someone disabled with an `end` and never removed.
- **`profile1.gsf`, "Finding Optimal Drawing Mode".** It's in both archives, but no script or gb.exe
  names it. It's a 3088x348 panorama of a HorrorLand street under a flat blue sky, with that caption
  and two looping sounds. Probably an early speed-test scene: gb.exe instead times the CPU itself on
  first run (0x40A830, saved as `CPU_PROFILE`) and picks `LowMode`. The street art looks like an early
  version. Preview: `build/preview/profile1_unused_test_scene.png`.
- **Template leftovers.** About 40 scenes carry the hover handler that sets the "back" pointer with no
  entry point, so it can never run (the scene has no left hot spot). spray.gsf ships its own source
  (below), which shows the template: `OVER_hotspotR` = right, `OVER_hotspotL` = back.

## Easter eggs and hidden things

- **`fizbin`, the maze cheat** (0x422150). In a 3D maze, type f-i-z-b-i-n one key at a time. After
  that, single keys do the following:
  - **T** collects every token (counted as picked up and removed from the maze).
  - **I** stops the beast ending the maze when it catches you. A 10x10 white square at the top left
    shows it's on. The mummy's catch still costs tokens.
  - **C** makes the beasts and the mummy solid (normally you walk through them).
  - **D** turns distance shading off and on.
  - **1, 2, 4** set the pixel size (2 is the original's default).

  The name is the made-up card game from Star Trek's "A Piece of the Action". **Ported** (12 December
  2026). In ours the shading key is **L**, because D is our turn-right key (WASD). Details in
  [[maze]].
- **The tank game** (code 1313 at the vv321 cash machine), already ported: [[tank]]. tank.3d is dated
  18 August 1996, two months older than everything else, and contains the shipped "S" bug.
- **gb.exe version info:** Comments "I like cheese"; InternalName "GWG Story Engine".
- **A developer path in gb.exe:** `D:\Dev\bits\zeckdec.cpp` (an assert message for the picture
  decompressor).
- **spray.gsf contains its own script source**, as plain text in the file: comments, the template
  note "; replace wv100.gsf with correct destination / and 1000 with the scroll position to go to", a
  sound called `Spray.wav`, and the pointer animation source (`label coin`, `knocking`, `back`...).

## Oversights in the files

- **34 videos only exist in the small (320-wide) version**, for example `wolfrun`, `wv100v1`,
  `vv420r1`, `ms200*rail`, `xx_vv`, `dc2_1`. So High Performance mode still shows them at half size,
  doubled. 104 videos come in only the full version; the rest come in both.
- **AUTORUN.INF** runs `SETUP95.EXE` and names `setup\hland.ico` and `setup\dxinstall.exe`, none of
  which is on the fan-merged disc (not checked on the original two discs).
- **readme.txt:**
  - "meeet" and "constrast".
  - "If you are using Notepad to read file" is missing a word.
  - The contents list section 4.4 as "OTHER PROBLEMS", but the heading says "OTHER ISSUES
    TROUBLESHOOTING".
  - "set to less than high color (16-, 24- and 32-bit color)" reads backwards.
  - A double space in "make it  easier".
- **gboption.exe help text:**
  - "If your video performance is poor. Make sure that this option is not checked." is two halves of
    one sentence.
  - "a 4X CD-ROM drive, and fast Pentium processor" is missing an "a".
  - The readme calls the option "High Performance video mode"; the dialog says "High Performance Mode".
- **Mixed-case file names** in the archives (`Vv300.gsf`, `WV810.GSF`, `Vv1_2.gvd`). These are harmless
  because lookups ignore case.

## The mummy's flailing at the collapse (the developer's report, 12 December 2026; explained)

- **The report:** in the original, the mummy flails while the room shakes as the ceiling comes down.
  In ours it stays in its standing pose.
- **How vk700 runs the end of the fight** (sequence tables from `gsf.walk`):
  - The mummy's driven-back sequences post `#119CF4C8` at their end. These are `#5DD6E1E6`
    (a21-a36, dx -3) and `#56E1E70F` (a37-a52, at the pillar).
  - That handler is the hit count: x 1600-1700 counts as a hit.
  - On the third hit the pillar `#1AD74746` plays `#6DC5DEDA` (its a3). Its a4 posts `#059BA3C2`,
    two ticks later.
  - `#059BA3C2` does, in order: fade 5 (shake, 14 ticks), the rumble sound, a pan to 936, the rubble,
    and *hide the mummy*.
  - Its a6 posts `#5ECCDEDE`.
- **What gb.exe does:**
  - Its pan (0x411B50) does no animation or fade ticks. Each step runs only the edge scroll, the scroll,
    0x4048E0 (vfunc +0x24 = 0x4014F0, the wrap fix), the bands, the draw and the flip. The ticks are in
    0x404920.
  - So in gb.exe the mummy is frozen during the pan and hidden before the shake runs.
  - The mummy's other sequence, `ring` (a53-a68, frames 16-31), is started only by `#119CF4C8`'s tail,
    1 time in 7.
- **The open question:** these readings don't explain the flailing yet. It needs a look at the original
  (MazeReference.bat, slot 4 "MUMMY FIGHT") to see when it flails, and which frames.
- **Test aids for it:**
  - `cbtool run ... --set VAR=VALUE`, and `CB_ANIM_DEBUG=1` to log animation changes.
  - The torch is lit by `#52439C80`-`87`, which sets `$80000000` and `$8000011D`. The start-up resets
    both.
- **More findings, same day:**
  - The mummy's frames: 0-15 are the arms-up recoil from the torch (the flailing), 16-31 are on fire
    (`ring`), 32-41 are walking and attacking, and frame 32 is the standing pose.
  - You drive it back by clicking with the lit torch. That is BACKGROUND `#12A0D7D7`: the torch box
    against the mummy, then `#554D4DA6`. It starts `#5DD6E1E6` (dx -3), or `#56E1E70F` at the pillar.
    Those end by posting the hit check.
  - Our type-2 tick matches gb.exe 0x41AFF0 / 0x41AEF0 step for step: the post is on the entry's last
    tick, and the next sequence follows on the next tick.
  - Test recipe so far:
    `CB_ANIM_DEBUG=1 cbtool run GSF vk700.gsf --scroll 2536 --follow --set 0x80000119=1 --event 0x52439C80@1000 --click 300,300@2000 ...`
    drives it back from x -435, 48 px per drive.
- **Solved, same day.** The developer watched the original again: the mummy flails during the leftward collapse
  pan while it is still in shot. The cause is that gb.exe's edge scroll (0x4111F0), which the pan calls on
  every step, also runs the 66 ms ticks on the pass's clock (0x41124F -> 0x404920). So animations and the
  shake go on through a pan, and the purse slide as well. Ours didn't. Both VMs now run `anim_catchup` at
  the end of `edge_scroll`; the parity sweep is still 258/258.
  - Check: drive the mummy back, then post `#059BA3C2`. With `CB_ANIM_DEBUG=2` its sequence steps
    through frames 4-15 during the pan.
- **Follow-up, same day: flail or attack depends on a click.** The developer's next run in ours showed the
  attack (frames 32-41) during the pan, while the original showed the recoil (frames 0-15). This is the
  script, in both:
  - The third hit sets `$800000F3` = 1. `#119CF4C8`'s tail then sets it back to 0, unless the 1-in-7 roll
    plays `ring` (`ring` is the mummy using the ring to put the torch out, as the developer corrected).
  - The push that posted the hit (a52) goes on to a11, the attack in place.
  - The pillar posts the collapse two ticks after the hit (about 130 ms). The collapse runs the pan at once,
    and gb.exe's pan takes no input (no message pump; a click goes straight through 0x4108F0 -> 0x4108A0,
    as ours).
  - So the recoil plays through the pan only if a click with the torch lands in those ~130 ms and restarts
    the push. The developer was most likely clicking fast in the original.
  - Shown in ours with a scripted fight (`cbtool --seed 907` dodges the ring roll for 32 rolls; drive with
    `--click 300,300` every 1300 ms plus `--pan -8,6` 1100 ms after each until the first hit; third hit at
    34300 ms). With no click the mummy steps a11 -> a20 through the pan. With `--click 300,300@34340` it
    plays a38-a52, frames 1-15, through the pan. Logs: `.tmp/mummy/d6.log`, `d7.log`.
  - `cbtool --seed N` (new) sets the script's random numbers (default 1). Inputs must be given in time order.
  - **Our fix (the developer's decision, same day): the mummy always recoils at the collapse.** When `#059BA3C2`
    runs in a scene with the mummy `#554D4DA6`, the mummy starts `#56E1E70F` (in-place push, frames 0-15),
    unless it is already in a push (a21-a52). While that handler runs (its 2-6 s pan), a push's end goes
    round to a37 instead of on to the attack (a11) or the walk (a0), so it recoils for the whole pan.
    Then the handler hides it. C: `collapse_recoil` + `recoil_hold` (cleared after the handler and on
    leaving the scene). Python: `VM.collapse_recoil` + `recoil_hold`. The log says "(our fix)".
  - **Slowed to the pan (the developer, same day).** Looping the recoil made a "little dance" on long pans (from the
    far right, 175 steps, 5.8 s). The developer thinks the original's collapse lagged the game enough to stretch
    the recoil over the pan. Now, while the collapse runs, the mummy's ticks stop and the pan sets its frame
    by the share of the way done (`recoil_step`, both VMs): frames 0-15 (or from the frame it was on, if it
    was already being pushed) play once and reach 15 as the pan ends. That is 0.4 s a frame on the longest
    pan and 0.13 s on a 62-step one. `CB_ANIM_DEBUG=2` logs these as "step ... (pan)".
    - The first version looped a52 -> a37 instead; the earlier check below was of that version.
    - Checked: the scripted fight with no click recoils a37-a52 twice through the pan (`.tmp/mummy/d9.log`).
      A forced collapse (`--set 0x80000119=1 --event 0x059BA3C2@500`) recoils in both VMs. The parity
      sweep is 258/258.

## How many tokens there are (counted 12 December 2026, for the developer)

- **No reward** for tokens or cards. No script tests a high token count. The score page shows "N OF" and
  the ten cards (`$80000042`, `43`, `94`-`9B`); the first look at each card costs 1 token, and they're
  free once `end.gsf` has set `$8000011C`. The ending video depends on msg400's 4-minute countdown
  (`$C00000C0`), not on tokens.
- **Mazes: 504** `TOKEN` actors (`mmaz.py list`): maze1 25, maze2 35, maze3 32, maze4 34, maze5 42
  (two are both named TOKEN00, in different places), maze6 73, maze7 53, maze8 56, maze9 59, maze10 95.
  They count only if the maze is won, a catch takes 3 from that maze's haul, and a won maze gives no more.
- **Scenes: 84 one-time pickups worth 112** (`+1` mostly; vv340, wv140, wv411, wv607, wv60c, wv710 +4;
  vv430 +11). Each sets a saved `$8000xxxx` flag that its scene checks. A plain `hide` isn't enough,
  because every load re-reads the scene from its file.
- **Three with no flag:**
  - **dc900's falling tokens: 134.** Up to three fall at a time; a click catches one. A miss is lost.
    `$C0000136` counts every one dropped, stops at 134, and no script resets it.
  - **dc600: 17 tokens, 3 visits = 51.** None has a flag, so each reload brings all 17 back (checked
    in ours). dc500 resets `$C000001E` and enters; `#2FB4CBC8` reloads it via dc5_6.gvd, then
    dc5_6ring.gvd, and the third time goes on to dc710. From there the way runs one-way through dc700
    and the coffin to the ms district and the finale, so it's one pass a game.
  - **The coffin (whack-a-mole): 51.** One zombie is up at the start, then up to 50 more rise
    (`$C0000020`). Hitting one while it rises gives 1; one that reaches you takes 1 (`#0AADD5E6`).
    It's played once, on the way to ms100.
- **Total: 504 + 112 + 134 + 51 + 51 = 852**, so 666 can be reached with 186 to spare, before paying for
  things (the riddle slot, card looks, and so on) and losing tokens to hits (the vk700 mummy 3 a hit, maze
  catches 3). Every token scene and maze is reachable from `entry.gsf` in the static scene graph (gotos
  plus the maze exit table). Route conditions and which payments are compulsory weren't checked.
- Tools: `.tmp/mummy/tok.py` (run from `.tmp/dis`) lists every token handler.
