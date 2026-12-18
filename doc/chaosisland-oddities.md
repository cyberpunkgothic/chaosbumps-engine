# Chaos Island: bugs, oversights, leftovers and easter eggs

A once-over of the shipped files (12 December 2026), from the fan-prepacked copy in `.tmp/work/ci`
(`data\disk1.cfs`, `data\disk2.cfs`, `setup\CIsland.exe`, `Readme.txt`, `AUTORUN.INF`), done the same way as
[horrorland-oddities.md](horrorland-oddities.md). The working files are kept locally in `.tmp/ciaudit/`: archive
listings `disk1.lst` / `disk2.lst`, `exe_strings.txt`, every ldf/ast/udf/txt/pal file in `all/`, `unref.txt`
(archive entries no ldf or exe string names), `ldfrefs.txt` (every ldf name and the code that loads it), and
Ghidra decompiles `ci_*.c`. The hidden screens were checked live in our host with the test aids `--hold` and
`--dclick` (added for this; see [chaosisland.md](chaosisland.md), "Test aids").

## Easter eggs and hidden things

- **The team photo: hold Shift and click Credits** on the main menu. Instead of the credits (page 3) the game
  opens page 5, the "core" page (`core.ldf`: one full-screen RETURN button over `core.SPR`): the Chaos Island
  logo over a photo of five team members in Chaos Island shirts at what looks like a trade-show stand (E3, June
  1997?). Click anywhere to go back. The main menu's click handler is 0x4443F0; the Shift test is
  `GetKeyState(VK_SHIFT)` before `page(5)`. Checked: `--hold 7000:9000:16 --click 8000:90,70`.
- **The "Direct Load" level picker: hold Shift + Ctrl + Q and press W** on the main menu (key handler
  0x4441A0, `GetKeyState` of Q, Shift and Ctrl). A list of all 39 entries in `levelloadinfo.ldf`
  ("Level 1"-"Level 12", "Easy Level 1-10", "Medium Level 1-10", "San Diego" and the developers' levels below);
  **double-click** a name to start it. Its one button reads CANCEL and does cancel (its control is called "OK"
  but uses the `dload_cancel_*` art; the class's handler only closes the page). Checked with
  `--hold 7000:10000:16 --hold 7000:10000:17 --hold 7000:10000:81 --key 8000:87 --dclick ...`.
- **An older way in to the same picker: the "SCOOTER" hot spot.** `mainscreen.ldf` has an invisible button
  "SCOOTER" (318,110 to 330,130, on the "A" of CHAOS) whose click handler (0x4445A7) opens the same Direct Load
  page (vtable 0x46F228). It is never made visible (nothing else names it), and invisible buttons don't take
  clicks (a click there does nothing), so it can't be reached. `scooter.SPR` (4 September 1997) is in disk2,
  unused.
- **The bonus level (San Diego) is unlocked by finishing the game.** The main menu shows the hidden SANDIEGO
  button (a skull, "BONUS LEVEL") only when the registry value `SanDiego` is set. The level scripts' "next level"
  command `flag` sets it (0x41D30E); it is at the end of `level12-pre.ldf` (normal) and `level10A-pre.ldf` /
  `level10B-pre.ldf` (easy / medium): `vid ending flag`. The level: "Welcome to San Diego! As the mother T-Rex,
  you must reach your baby in the ship's hold." Not secret (it's the reward), but nothing in the game says it
  exists until it appears. Checked with `--reg SanDiego=1`.
- **Shift + Ctrl + R on the main menu** throws away the unit sprite set and reloads `UnitTileSet.udf`
  (0x424FD0 + 0x4254F0): a developer "reload the art" key. Nothing to see.
- **I on the main menu replays the intro** (DreamWorks logo and the opening video). Possibly meant.
- **The cheat console.** In a mission, hold X + Shift + Ctrl and press S: a hidden "CHEAT" edit box
  (`gamescreen.ldf`) opens; type a command and press Enter (parser 0x442FE0). Commands are matched on their first
  4 letters, any case. `cheattext.ldf` is its help:
  - `egg [-]dino`, `money #` (adds), `upgrade <S|D|A|V|C> #` (up to 2), `audio #` (forces a music track;
    otherwise random 0-16), `extra` (resupply threshold 90 -> 50), `win`, `lose`, `kill`, `heal`, `hppr amt`,
    `grid` (debug grid), `clear` (reveals the map), `idcheck` (the "ID check" error dialog), `draw`,
    `raggsdale` (opens a page), `macleod` (skips a random 1-in-10 roll at 0x452B6F; probably the units
    can't die: a Highlander joke).
  - **Not in the help:** `memo` (calls GlobalMemoryStatus and throws the result away), `evet` (= macleod +
    extra + audio 4), `remd` (puts a "remdul" object in the middle of the map; `remdulcomp.spr` exists),
    `core` (opens the team photo page above), `prince` (the same page with `prince.SPR`: white text on black,
    "There is nothing more difficult to plan, more doubtful of success, nor more dangerous to manage than the
    creation of a new system. ... Machiavelli, The Prince 1518"; *The Prince* was written in 1513 and printed in
    1532, so the year is wrong), `dead` (sets 0x47BD70 = 50).
  - Checked live: route to Mission 1, `--hold 35000:37000:88 --hold 35000:37000:16 --hold 35000:37000:17
    --key 36000:83`, then P R I N C E Enter as `--key`s.
- **Shift + F3 / Shift + F4 / Shift + F5 in a mission: freeze / single-step / unfreeze.** Shift+F3 sets
  +0x49C and the game tick (0x420CD9) then runs only when Shift+F4 has set +0x49D, which it clears: one step per
  press. Shift+F5 clears +0x49C. A developer's frame stepper, left in.
- **Four names with dates, never used.** After the lose-sound table in the exe (0x4778A0) are "Steve",
  "Denise", "Nick" and "Barb", each after two bytes that read as month and day (16 September, 1 October,
  5 October, 29 October). Nothing points at them and the game never reads the date (GetLocalTime is only called
  by the C library's start-up), and `bday.AUD` is in disk1 but named nowhere: probably a cut "happy birthday"
  for team members. The names fit the team leads Wikipedia lists: producer Denise Fulton, programmer Steven
  Herndon, artist Nicholas deSomov (Barb isn't listed there).
- **Developer levels** reachable only from Direct Load (`levelloadinfo.ldf`), all dated June-August 1997, all
  starting with 5 eggs of every species (4 in E3 Level 3), every character for hire, and far more money than
  the real missions (1000 supplies against 23 in Mission 1):
  - "Dino Chaos Level" (`dchaos`): Mission 1's map and briefing card, no AI, no next level.
  - "Steve's Test Level" (`steve`) and "Steve 2" (`steve2`): tile-only test maps (`Use Tileset` 1, no
    background picture), Mission 1's / Mission 10's card. `steve2` uses `steve-set.ldf`, so its own
    `steve2-set.ldf` is unused.
  - "Shelly's Chaos Level" (`shelly`): Mission 10's map with the E3 Chaos AI.
  - "E3 Level 3" and "E3 Chaos Level" (`e3level3`, `e3chaos`, 17 June 1997): the E3 1997 show demo levels.
  - **All six load and start in our host without an error** (`.tmp/ciaudit/testlv.sh`, `testlv2.sh`: Direct
    Load, briefing, OK). Dino Chaos, Shelly's and E3 Chaos go to team recruiting as usual. Both Steve levels skip
    recruiting and go straight into the game with 1000 supplies and 40 eggs (the game-tips box shows first).
    E3 Level 3 plays Mission 3's cut-scene and briefing first. Nobody played them through.
- **Developer levels not even in Direct Load:** `battle` (Mission 7's map), `sgtest` (Mission 1),
  `level3box` / `level6box` (1000 recruit points), `level5tut` (Mission 5 with 999 supplies, no briefing or AI;
  the menu's Tutorial choice doesn't use it: only Easy / Medium / Hard start a level, `level1a` / `level1b` /
  `level1`). Their files are in disk2; nothing names them.

## Oversights in the files

- **The help says `mcleod`, the code checks `macl`.** `cheattext.ldf` lists `mcleod`; typing it does nothing,
  `macleod` (or anything starting "macl") works.
- **Typos:**
  - `cheattext.ldf`: "hppr amt (heath percent)" (health).
  - `dinfo.txt` (disk2, 10 June 1997): "Tyranosarus Rex". The file is an early dino-info list named nowhere;
    the exe's own copy spells "Tyrannosaurus Rex".
  - Dino info text in the exe: "a docile scavenger,is actually" (no space); Kelly's: "her speed and agility has
    made her" (have).
  - The exe's "Unlicenced Copy" (US spelling elsewhere: "Unlicensed").
  - ldf comments (never shown): "Tile Level Desciption Filename", "availibility for recruitment".
- **`Readme.txt`:**
  - "you many experience problems" (twice: sound and video lists); "4.1 Specific Sounds Cards"; "Esoniq
    Soundscape" (Ensoniq); "Be sure to close all any open applications".
  - Section numbers: the Compaq QVision note says "See the section 4. VIDEO TROUBLESHOOTING"; video is
    section 5.
  - The Genoa Phantom 321 note says to set acceleration to "Most" or "Greater", then its steps say "one notch
    above None" (copied from the Direct3D note above it).
  - The *video* card list includes sound cards: "Diamond Multimedia 16 bit Wavetable with 3D Sound",
    "Intergraph Logitech Soundman Wave" (two makers run together), "Newcom Hi Fidelity 16i".
  - It sends players to `setup\setchaos.exe`, `setup\directx\dxsetup.exe` and `setup\Drivers\ds3d2000`; the
    fan prepack has none of these (only `setup\CIsland.exe` and `set.bin`).
- **The exe's level list names "placement"**, which has no files (alongside sandiego, e3Chaos, e3Level3,
  Level1-12).
- **Fan prepack, not the developers:** `AUTORUN.INF` names `SETUP95.EXE`, `setup\lwk.ico` and
  `setup\dxinst.exe`, none of which are in the copy. disk2's archive root record has stray bytes ("am\l") where
  disk1 has zeros; harmless (`fsh2.py check` reports no problems in either).

### Second pass (17 December 2026)

Done after the developer finished Mission 10 and asked for another sweep. The string table was read with its IDs
(`.tmp/cicheck/strings.txt`, 220 strings), the level chains and settings compared across Easy (`levelNa`),
Medium (`levelNb`) and Hard (`levelN`) (Easy / Medium / Hard start `level1a` / `level1b` / `level1`, and the
Direct Load list labels them the same way).

- **Medium falls into Hard after Mission 7.** `level7B-pre.ldf` says next level `"level8"`, not `"level8B"`. So a
  Medium game plays Missions 8 to 12 from the Hard files: fewer recruit points in Mission 8 (70 against 80), more
  aggressive hunters and more T-rexes and tanks in Mission 9, and, since only the Hard chain goes on after
  Mission 10, Missions 11 and 12 too. `level8B-pre.ldf`, `level9B` and `level10B` are only reachable from Direct
  Load. Easy's chain is whole. (Easy and Medium are meant to end after Mission 10: `level10A` / `level10B` go to
  `vid pplant vid ending flag`.)
- **Easy harder than Hard in places:**
  - Mission 10: replacement hunter jeeps every 120 on Easy and Medium, 200 on Hard (`Hunter Interval -Jeep`),
    and wild Stegosaurs every 120 against 180 (with fewer alive at once on Easy: 1 against 3).
  - Mission 4: at most 3 team members on Easy, 4 on Medium, 3 on Hard.
  - Mission 1: rogue dinosaur "attack / flee humans" 2 on Easy and Hard, 3 on Medium.
- **Message text (exe string table):**
  - 82: "Eggs that you don't hatch can be used  in other levels" (two spaces).
  - 99: "...to reach the jeeps across the river" and tip 16006 "...click the right mouse button": no full stops.
  - 141: "the hunter's camp"; tip 16018: "the hunter's best weapons" (hunters').
  - 153: "You are using a miss-matched Version" (mismatched, lower-case v).
  - 129 and 146 are the same Electronics Shed message, one with two spaces after the "!" and one with one
    (Missions 8 and 10).
  - The research assistant is "Research Assistant" in the game's text (52, tip 16034), "Graduate Student" and
    `gradstudent` in the level and recruit files.
- **Checked and fine:** every mission's success message is used by its script; the per-mission tips are the
  right number for each mission (3, 2, 3, 3, 3, 3, 2, 2, 2, 2, 2, 1; 0x4459C0); the 36 general tips all come
  round (`NextTip` wraps at 36, 0x445C3E).
- **The 1997 review's save bug** (team members off screen when saving missing after a load) didn't happen for
  the developer either: Mission 10 save, Sarah sent to the far side of the map, saved, loaded, and she was there.
  Probably fixed before release.

#### Fixed in ours (17 December 2026)

The developer's call: fix the chain, mirror the difficulty mix-ups, fix the typos but leave the Research Assistant /
Graduate Student names. All in `cihost.c` as the game runs; the game's files are untouched.

- **Level files** (`LDF_FIXES`): the game reads a `.ldf` one value at a time (opener 0x41AF50, value reader
  0x440540; both wrapped). A fix names the file, the value's place in it (comments skipped; `56 56` is two
  values) and the value it expects, and only applies if the file holds that value (else a "data fix skipped" log
  line).
  - `level7B-pre.ldf`: next level `level8B`. Tested: Medium 7 from Direct Load, `win` cheat, the next file read
    was `level8B-pre.ldf`.
  - Mirrored ("swap so each difficulty gets the setting meant for it"):

    | Mission | Setting | Easy | Medium | Hard |
    |---|---|---|---|---|
    | 10 | Jeep interval | 120 -> **200** | 120 -> **200** | 200 -> **120** |
    | 10 | Stegosaurus interval | 120 -> **180** | 120 -> **180** | 180 -> **120** |
    | 4 | Most team members | 3 -> **4** | 4 -> **3** | 3 |
    | 1 | Rogue dinos vs humans | 2 | 3 -> **2** | 2 -> **3** |

    The Stegosaurus counts alive at once (1 / 1 / 3) stay: with the intervals swapped, Hard is now harder on
    both and Easy easier on both.
  - `cheattext.ldf` (the `raggsdale` cheat's page): "macleod <1 | 0>" and "(health percent)". Tested on the page.
- **Messages** (`my_LoadStringA`, the game's only way to its string table): 82 (one space), 99 and tip 16006
  (full stops), 141 and tip 16018 (hunters'), 153 ("mismatched version"), 146 (two spaces after the "!", as 129).
  Tested: NEXT through all 36 tips logged "string fix" for 16006 and 16018.
- **Text in the exe** (`TEXT_FIXES`, in memory at start): "Unlicensed Copy"; Kelly's info "have made her" and
  the Dilophosaurus's "scavenger, is". The two info texts are RCDATA resources (17004, 17009) read string after
  string (0x446957), so each grows one byte into the zeros after its resource (checked before writing).
- **Not changed:** `Readme.txt`, ldf comments, and `dinfo.txt` (none shown in the game).

## Unused files (in the archives, named by nothing)

Found by `unref.txt`: every archive entry checked against the strings in all ldf files and the exe. Names the
code builds from patterns (`levelN-pre.ldf`, `credits_*N`, `*a.smk` low-res videos, `DAMAGE1` / `SPEED1` /
`VISION1`) are left out.

- **Sounds:** `bday.AUD` (above), `Ian_drunk.AUD`, `Elt001e.AUD`, `Lose_s002.AUD`, `win_I003.AUD`, `menu.AUD`
  (May 1997), and eight spoken dinosaur names `pron_compy/dilo/pachy/para/raptor/steg/trex/trike.AUD`. The dino
  info page has a PRONUNCIATION text box instead (`dinoinfo.ldf`), so the spoken names were dropped for text.
- **Unit sprites:** `gruntcomp.spr`, `mibcomp.spr` (Men in Black?), `shrubbrycomp.spr` (sic; a Monty Python
  "shrubbery"?), `trolleycomp.spr`, `person.SPR`, `hunter_0.SPR`.
- **Pictures:** `credits_core.SPR` (both discs), `objective3.SPR`, `Level_8.PAL`, `scooter.SPR`.
- **Pages:** `hatch_noeggs.ldf`, `baseinfo.ldf`.
- **An older set of buttons and dialogs:** `yes_*`, `no_*`, `dlg_Yes/No/Ok_*`, `quit_up/down/over`,
  `savegame_*`, `delete_*`, `check_*`, `default_*`, `main_ok_*`, `Tips_Box_0`, `recruitmoresupplies_bkgnd`,
  `gathererinfo_bkgnd`, `toolshed_basecamp2_3`, `creditsbtn_gleft/gright_3`, `hatch_*_2`, `hatch_ok_3a`.
- **Developer levels:** see above (`battle`, `sgtest`, `level3box`, `level6box`, `level5tut`, `steve2-set`).

## Version

`version.ldf` says compound-file version 37.1 (9 September 1997, both discs).

## Mission 2's map hint points at a rock (fixed in ours, 17 December 2026)

Mission 2 starts with part of the map revealed as a hint. It's meant to be the dock where the ship waits
(objective "reach the dock"; `level2-end.ldf` proximity sensor ID 0 at tile 20, 25), but the shipped game
reveals a rock out at sea in the far bottom-right corner instead. The developer found this, and it happens in the
original too: in PCem, and in a video of the 1997 game. The reveal is hard-coded in the level2 class set-up
(0x403DF0, shared by the normal, easy and medium Mission 2 and the developers' `steve` levels). It marks cells
explored (map cell 0x42D590(map, x, y), byte +3, bit 2; the `clear` cheat sets the same bit everywhere) in a
fixed triangle, x >= 22 and x + y >= 49. **Ours (the developer's call):** cihost patches 0x403E45 to skip that loop
and reveal, instead, x 18-22 and y 26-27 just below the dock (10 cells: the end of the pier and the
ship; tightened to the developer's sketch). The dock's row and those above stay dark: the minimap shows units in explored cells, three hunter scouts
camp at 19-20, 22-24. The original hint gave no enemies away. Saves made in Mission 2 keep the reveal they
were made with. Found with the new `--dump MS:FILE` test aid (writable memory) and the minimap.

## The research assistant's game-over line is cut off (as shipped; left alone)

`lose_st002.aud` ("... I was napping") stops at 2.310 s while he is still speaking, followed by 0.2 s of
digital silence, so it is heard as "I was nappin-". That's the file on the disc. Ours plays it sample for
sample (17 December 2026: forced with `--poke 18000:47BD58=9`, where 0x47BD58 picks the line from the 10-name
table at 0x477808 and is random while out of 0-9, plus the cheat console's `lose`). The long pause before the
music is the game's streamer (0x43D610 / tick 0x43D8F0 / fill 0x43D7B0): a 2 s looping buffer in quarter-second
chunks; at end of file it fills silence and calls Play(0), so the buffer plays to its end. The music waits for
that, and with a 2.51 s line that's about 1.6 s of padding. Shorter lines end near the buffer's end. The developer
decided to leave both as they are (the other game-over lines are fine).

## Team members don't help each other (as designed; read 17 December 2026)

The developer saw idle team members standing next to a teammate who was being killed. The original's code does exactly
this; there is no "help a teammate" logic anywhere:

- A hit (unit step 0x44EA30, attack state 2) only calls the victim's vtable +0xE4 "I've been hit" method. Nobody
  else is told.
- The team's "I've been hit" (0x423340, in the team base vtable 0x46A508 and all six character vtables) only acts
  if the victim is idle (state 9), fighting (2), closing in (0x12), running (3), or in state 0x1D. It then runs away
  (+0x11C, state 3) when the attacker's health is more than 3x its own strength (0x4503E0) or its health is
  below 4; otherwise it fights back (+0x118, state 0x12 then 2). It plays the "under attack" voice when off screen.
  A member walking to an order or working (collecting, building) carries on and doesn't react.
- Dinosaurs and hunters have "spotted a unit, roll to attack" methods (vtable +0x140 0x4267D0, +0x128 0x438FC0
  for 0x46DCC0's class). The team vtable is only 0x130 long and has neither. The team's step function (0x4222C0)
  has no case for idle (9), so an idle member never looks for enemies.

So a member only fights when you order it to, or when it's hit itself. Unchanged in ours unless the developer
decides otherwise.

Ours, first version (165a74b, superseded): idle teammates within 3 tiles used the victim's own rule, and the
"baby T-rex" vtable it left out was really the hunter scout (see below). The version now in place is at the end of
this section.

### Allies, range, and group strength (investigated 17 December 2026; not implemented yet)

From a Mission 7 memory dump (`--dump`; object list `*(0x47BD20) + 0x10`, linked by +0x0C), checked against
level7-end.ldf:

- **Sides (byte +0x2C):** 1 = the player (team, allied dinosaurs, buildings), 2 = hunters (scout type 6 vtable
  0x46BB88, rifleman 7 0x46BCD0, jeep 8 0x46BE18, type 9 0x46BF60 with 60 health, fences 40, structures 39 and
  41-43), 3 = wild dinosaurs (T-rex 11, Tric 12, Raptor 17, Compy 18), 4 = neutral (the baby T-rex is type 37,
  vtable 0x469D70; nests 33; supplies 34). The type byte +0x88 indexes the stats table (game + 0x210 + type x 0x18),
  not the name table at 0x4771D0 past the team's 0-5.
- **Mistake in 165a74b:** `CI_BTREX_VTABLE` 0x46BB88 is the hunter scout, not the baby T-rex. The "baby nipping the
  team" in that test was scouts, so the exclusion wrongly stops help against scouts. To be corrected.
- **Allied dinosaurs** (e.g. Mission 7's two Pachys, type 16, vtable 0x469680; 10 such vtables share hit handler
  0x418D20) work like the team: no enemy scan, no idle case in their step (0x418320), and their hit handler
  (0x418D20) only reacts for themselves (it also reacts while walking). They can join the helper pool with the
  same hook (side 1 and +0xE4 = 0x423340 or 0x418D20), and their own hits can call for help too.
- **A screen** is 14 x 14 tiles (view +0x54 / +0x58; 32-pixel tiles in a 450-pixel play area), so "a screen's worth"
  round the victim is 7 tiles each way.
- **Combat numbers** (stats row bytes, checked against the code): +1 armour (0x450200), +3 hit chance in tenths,
  +4 most damage (0x4503E0, "strength"), +5 least damage (0x4504D0); a hit does random(least..most) - armour, nothing
  if that's 0 or less (0x452B50). Team members: most 4-7, least 1, armour 0. Pachy 15/2, armour 2. Raptor 15,
  armour 1. Jeep 10/2, armour 2. Type 9 15/1, armour 3. T-rex 60/7, armour 3.
- **The original's run rule** (attacker's health over 3x the defender's most damage) is per unit. A group version can
  use the table: expected damage a swing = hit chance x average of max(0, damage - armour). Swings for the
  defenders to kill the attacker = its health / their summed expected damage, compared with swings for the
  attacker to get through their summed health. Worked examples: Eddie alone v a jeep loses; Eddie + Nick + Sarah
  win. Four team members v type 9 lose; add the two Pachys and they win. Nothing in the team beats a T-rex (armour
  3 cancels most of their damage).
- **Enemies do re-target** (read 17 December 2026). (1) Hit by someone new: hunters (shared hit handler 0x452AF0)
  switch to the hitter unless already in melee (state 2); wild dinosaurs (T-rex 0x43A180) roll their aggression and
  either run or switch to the hitter, even out of melee with someone else. Raptors (0x43B0E0) also bring up to two
  pack-mates within 5 tiles with them (+0x144), the original's own "call for help", on the enemy side. (2) Sight:
  while they stand still (e.g. fighting), wild dinosaurs and hunters re-check what they see (tick 0x438750 /
  0x429540 over the list at +0xC0). An item's score (0x434520) grows as it gets closer, and if it beats the current
  action's priority (+0xA8: chase 60, attack 80) they switch. So a helper who joins a fight it can't win becomes
  the next target. The developer's call (17 December 2026): when the group would lose, the helpers run as well.

### Ours: allies help as a group (17 December 2026)

`ally_help` in cihost.c, hooked on both hit handlers (team 0x423340, allied dinosaurs 0x418D20). It runs after the
original handler. The pool is side-1 units with one of those handlers, alive, within 7 tiles (a screen) of the
victim. The attacker must be a hunter or a wild dinosaur. The group is the victim, allies already on this attacker,
and idle allies (states 4, 5, 9, 10) with 4 or more health. The estimate: the attacker's health / the group's summed
expected damage a swing, against the attacker's swings to get through the group's summed health. Win: idle allies
fight (+0x118), and a victim that was running fights. Lose: idle allies run (+0x11C), and a victim fighting this
attacker runs. Under 4 health, the victim keeps the original's run. One log line per change ("allies: ...").

Fights don't last: the team's fight (state 2) and chase (0x12) count their priority down by 10 each decision and
go idle at under 10. So helpers drop back to idle after a few swings, and the next hit on anyone in the group
re-checks the odds and sends them in (or away) again. That is also how the original treats the victim. The player's
attack order is a different state (0x19, no countdown, ignores hits), deliberately not used.

Test (Mission 7 from Direct Load, base camp, team idle by it; 17 December 2026): scouts (10 health) were met by the
whole group of five. The hunters' truck (type 9, vtable 0x46BF60, 60 health, 15 damage, armour 3) attacked at about
320 s. Group of five (Kelly, Sarah, Nick, two Pachys): kill in 7 swings v 20, so they fought, and running victims
turned to fight. The truck died (60 to 2, mostly the Pachys' 15-damage hits), Sarah died near the end. In the
original's per-unit rule every one of them runs from it. When the group shrank to two later, it switched to running.

## The baby T-rex and hunters (read 17 December 2026)

- **The baby** (Mission 7; level `UNIT BTREX`; type 37, class id 0x18, vtable 0x469D70, side 4, 10 health) does
  nothing by itself: its tick (0x41A040) only handles dying, it idles through animations (0x41A3B0), and its "I've
  been hit" handler (0x415A80) is a bare `ret 4`. It advertises itself to everyone's awareness lists as an item
  (0x41A620: weight 10, relation 2), like eggs and supplies.
- **The team carries it:** sent to it, a member goes to take it (team +0x114 0x421DE0, state 0x15) and the shared
  pick-up (0x451420) removes the baby (its +0xF4 0x41A6B0) and loads it as cargo kind 0x18. Mission 6's script
  (0x407B90; Mission 6 has a baby too) wins the objective when a team member carrying it, or a free baby, is near
  the nest sensor. (Corrected 17 December 2026: this was first written down as Mission 7's. Mission 7's script is
  the class at vtable 0x466218.)
- **Hunters can steal it.** Scouts, riflemen, and the two hunter classes at vtables 0x46BA28 and 0x46C1F0 have a
  "take it" check (+0x12C 0x42A710): when they notice an item (relation 2), there's a hunters' base (game +0x1DC,
  the type 41 building; Mission 7 has one at 1, 48), the item outscores what they're doing, and a 40% roll passes,
  they go and take it (state 0x15), using the same pick-up, baby included. Jeeps and trucks (0x454560) can't. A
  thief walks back to the base (state 0x14) and hangs around there (state 5) still carrying it; nothing delivers it
  or fails the mission.
- **Getting it back:** a carrier that dies drops its cargo (0x451850), and for kind 0x18 that makes a new baby on
  its tile. So killing the thief returns the baby.
- **Nobody protects it:** no code reacts to a hunter taking or carrying the baby. Team and allied dinosaurs have no
  enemy scan, the theft hits nobody (so `ally_help` doesn't fire either), and wild dinosaurs don't care about it.

### Ours: thefts and buildings rally allies too (17 December 2026)

Both use the same group check as `ally_help` (`rally` in cihost.c), round the thief or the building. Nobody is in
danger yet, so when the group would lose, nobody moves.

- **Buildings:** the shared structure handler 0x40F790 (22 classes; it only flashes the building) and the base
  camp's own handler 0x40FA50 (vtable 0x466B20; it sounds an alarm, 0x48D420, every 20th hit while off screen, and
  flashes) are both hooked. A hit by a hunter or wild dinosaur on a side-1 building rallies allies within 7 tiles of
  it. In the original nobody reacts, though hunters go after player structures on their own (+0x128 0x42A970,
  state 6: walk there, then attack it or go home). Test (`CI_TEST_RAID`): a scout hit the base camp, all five idle
  allies joined in, and it died within three seconds.
- **The baby:** the hunters' shared tick 0x429540 is hooked. While a hunter carries cargo kind 0x18 (the baby), about
  once a second it rallies allies within 7 tiles of the thief (repeated because the chase gives up). Test
  (`CI_TEST_THEFT`): five allies converged and killed the thief, and the baby dropped on its tile (a new type-37
  object, 10 health). A theft more than 7 tiles from every ally goes unanswered, and the thief walks home.

## Hidden timers (read 17 December 2026)

The developer remembered a hidden timer on the power plant mission. There isn't one, in that mission or any other.

- **Where a timer would be:** each mission's script is a level class (factory 0x42BD20; Mission N uses `levelN`).
  The level files hold no time key, only spawn delays. Every place a script sets "lost" (its +0xC = 2) was read:
  all of them are deaths or "nobody left". None of them counts time.

  | Mission | Lost when |
  |---|---|
  | 4, 7, 10, 11 | No team left and not enough supplies to recruit more (0x404410, 0x408450, 0x409780, 0x409BA0) |
  | 6 | No team left before the goals are done (0x407B30); a penned wild dinosaur (Tric, Steg, Pachy, or Raptor) dies before it's freed (0x407F10) |
  | 7 | The penned T-rex (type 11, held in state 8) dies (0x408710) |
  | 9 | One of the seven penned dinosaurs it tracks dies (0x409140) |
  | 10 | Eddie (type 0) dies (0x409880) |
  | 12 | A building other than type 5 is destroyed (0x40A090) |

- **Mission 10 (power plant):** Eddie starts caged by hunter fences at (7, 29), held by the script (level +0x4C)
  rather than in the unit list. The win is Eddie within range of the power plant sensor (`PROXSENSOR` at 50, 29;
  0x409810; message 148), plus a built Science Lab (type 30 on the player's side, finished; message 147, "You
  have built a Science Lab!"). Freeing him is message 145 (the first fence group destroyed), and an Electronics
  Shed (type 29) gives message 146. (Corrected 17 December 2026: first written as "a type-30 hunter object
  destroyed".) Losing Eddie loses the mission.
- **Test:** Mission 10 left idle for 25.7 minutes: no game over (one team member was killed by a Compy).
- **What runs on a clock:** spawners only. The game's tick counter (game +0x6E8 per generator) runs at about 7.5
  ticks a second at the default speed (449 in 60 s), and every delay is compared with value × 7, so level-file
  numbers are close to seconds. A generator waits its initial delay, then its interval, but only spawns while fewer
  than its resupply threshold are alive and it hasn't reached its creation max. The counter stops at the limit, so
  once the delay has passed, a replacement comes as soon as the last one dies.

  | Mission 10 generator | Initial delay | Interval | Alive at once | Max made |
  |---|---|---|---|---|
  | Hunter jeep (from 1, 42) | 200 (~3 min) | 200 (~3 min) | 1 | 4 |
  | Hunter tank (from 6, 21; 3 placed at the start) | 300 (~4.7 min) | 120 (~1.9 min) | 1 | 3 |
  | Wild Pachy (from 63, 51) | 240 (~3.7 min) | 90 (~1.4 min) | 1 | 3 |
  | Wild Steg (from 14, 63) | 360 (~5.6 min) | 180 (~2.8 min) | 3 | 3 |
  | Supply drop (`AIRDROP` at 18, 9; set by the script, 0x409A00) | 600 (~9.3 min) | 240 (~3.7 min) | | 4 |

  Mission 11's supply drop is 900 / 180, 2 drops (0x409C50).
- **First guess (wrong):** a jeep or tank killing Eddie (15 health) on the way. The developer ruled it out: it happens at
  the end of the mission, with the whole map seen, every hunter building gone, and the whole team, Eddie included,
  alive and on screen on the way to the plant. So it's still unexplained.
- **How a mission ends:** only through the script's result (+0xC). Each frame 0x420D0C sees it non-zero, posts a
  game event (0x42EC60: kind 1, code 0, a 0x18-tick delay, the result), and 0x42ECF0 turns code 0 into
  WM_COMMAND 0x22B, wParam 2 won or 3 lost. The game's timer 0xC (0x421390) then waits in 2-second steps until at
  most one sound is playing before the results box. The `lose` cheat posts the same event directly. No other code
  posts it, and nothing else posts WM_COMMAND 0x22B with 2 or 3.
- **So in Mission 10** the loss has to be one of two checks: the team counter (+0x10) and allied-dinosaur counter
  (+0x68) both at 0 or less, with no base camp or too few supplies to recruit (0x409780); or a side-1 object of
  type 0 (only Eddie has it) taken off the map (0x409880). The counters matched the real units in every dump taken
  (Missions 7 and 10), and nothing takes a unit off the map except death (0x42CE20 is called only from corpse
  removal at 0x452852 and 0x4529DC).
- **Lose watch (17 December 2026):** cihost now logs the script's counters and the game's team slots every 100 ms.
  On a loss it writes the last snapshots and a memory dump (`lose-N.dmp`), so the developer's next Mission 10 loss will
  show which check fired (see the test-aid table in [chaosisland.md](chaosisland.md)).
- **First try ended in a crash (17 December 2026, 54 minutes in, Mission 10):** a desktop notification took focus,
  and the game crashed on the click back. EXCEPTION C0000005 at 0x00030000 (a jump into junk), return address
  0x44EF64: the world update (0x42D290) runs a unit's +0x24 (0x438740 -> 0x44EA30, the action update), which calls
  the unit's own +0xE0 (0x452B50, a swing at its target +0xB4) at 0x44EF5E. At the crash, EDX held 0x4664A8, a
  marker-class vtable, not a unit one. So that unit's memory had been freed and reused while it was still being
  updated, or its target had been. No dump was taken; cihost now writes `crash.dmp` on the first crash. Log kept
  in `.tmp/cicrash/m10-crash-2026-12-17.log`. Not yet known whether the original does it too or the ally help
  makes it likelier.
- **Second try, completed (17 December 2026):** the developer cleared Mission 10 completely (every egg, crate, and
  airdrop, every hunter, dinosaur, and hunter building, the whole map), then sent everyone to the plant one by one
  and won. The mission ran 65 minutes 48 seconds (from the tips box at 17 s to the plant video at 3,965 s; one
  save at 611 s). The lose watch saw no loss and nothing crashed. Log kept in
  `.tmp/cicrash/m10-complete-2026-12-17.log`. So there's no timer of an hour or less, and the developer's earlier game
  overs (in the original, years ago) are still unexplained.
- **Music stopped** while the developer was away near the end. Mission 10 makes only one track available (level file
  "Audio Track 5"), the player opens it with looping on, and the game also restarts it whenever the buffer stops
  (0x40C1F0, from the screen tick 0x41BC80). In a test, the track played on unbroken for 5 minutes, paused with
  focus loss (state 3), and came back on focus. Not reproduced. cihost now logs music changes (music watch).
