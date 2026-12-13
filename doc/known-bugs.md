# Known bugs reported for the three games (outside sources)

Collected 12 December 2026 from what was published at the time. Our own finds from the shipped files are in
[horrorland-oddities.md](horrorland-oddities.md) and [chaosisland-oddities.md](chaosisland-oddities.md).

**Sources.** Microsoft handled DreamWorks Interactive's support (manufacturing, sales and support; DWI was a
Microsoft / DreamWorks SKG joint venture), so the official bug lists are:
- DreamWorks' own support FAQs, archived by the Wayback Machine:
  `dreamworksgames.com/Support/faqgoosebumps.html`, `faqchaosisland.html`, `faqmutant.html` (2005 captures).
- The Microsoft Knowledge Base articles those FAQs link, `support.microsoft.com/support/kb/articles/qNNN/N/NN.asp`
  (1999-2000 captures; KB keyword `kbdw`).
- Plus reviews: The Adrenaline Vault's Chaos Island review (David Laprad, 11 November 1997, page 2), and TV Tropes.

Copies (scratch, not in git): `.tmp/kb/` (`faq*.txt`, `art/QNNNNNN.txt`, and `fetchkb.sh`, which fetches them
again). Web search engines were little use (rate limits, unrelated results). MobyGames, GameFAQs and the Goosebumps
Fandom wiki block our page reader, so they're unchecked. KB articles only about installing, DirectX, sound cards,
video cards, Windows NT or AutoRun are left out below: our hosts replace all of that.

## HorrorLand (Escape from HorrorLand)

| Bug | Source | In ours |
|---|---|---|
| **Museum sunglasses softlock.** Put both pairs of sunglasses on the same statue and you can't continue: you can't take them back, and the scarab can't be taken. The workaround was to load an older save. | FAQ; KB Q158339 | **Same bug, confirmed in the script.** `hp340.gsf`: dropping a pair (#56D1EE5E/5F on the left eyes, #56D1EE60/61 on the right) first runs `remove` on that pair, then the shared gosub (#14878A79 / #14878A7A) ends at once if that statue's flag (0x80000087 / 0x80000088) is already set. The second pair is destroyed, the other statue's flag can never be set, and the scarab handler (#41529485) refuses forever. The KB names only the right-hand statue; the script does it on either. **Fixed in ours (12 December 2026):** both VMs skip a drop on a covered statue (`sunglasses_covered`), so nothing happens and you keep the pair. |
| "I had a problem when I tried to load a game at the chalkboard in the Half Moon Cafe". Answer: "Try loading the game from any other location." No details. | FAQ | **Not the riddle wall** (wv130; my first guess was wrong): the user says it's an actual chalkboard inside the cafe in Werewolf Village (13 December 2026). The sign in `wv180` reads **Full** Moon Cafe; inside is `wv600`, and the menu chalkboard close-up is `wv60b` (`wv603` shows it from further back). `wv60b` is a drawing toy: `#21203502` shows and grabs the chalk stick `#4DC54237` (a scene prop, in neither `keep.gsf` nor `purse.gsf`), and ONFRAME draws lines into `chalk` (`#68616CCE`) while the button is down over the board (`$80000077`, `$80000061`), with a scrape sound `#3DB023FD`. Bugs crawl in from the edges (clicking one = `invsel #38AFB99A`). Handler `#56959388` takes the chalk *out of the purse* and puts it back in the scene, so the designers knew it could end up there. **User-tested in the original (13 December 2026), no bug found:** loading with the chalk in hand is normal; a save made with the chalk in hand loads with it still in hand (my reading that Save stows it into the purse was wrong: by then the options menu holds its own pointer, so the stow does nothing; ours matches); a save made with the chalk in the purse loads without it (the loader skips objects it can't find; ours matches); leaving the board always takes the chalk away, from hand or purse. **That last one differs in ours:** gb.exe raises `LEAVING` on the old scene at the start of every goto (0x411C8B; the hash of the string at 0x442ABC), and wv60b's LEAVING handler (`#56959388`) takes the chalk out of the purse and drops it back in the scene, which is then freed. Neither of our VMs raises LEAVING, so in ours the chalk stays in the purse (checked with `cbtool run --follow --save-blob`). 14 scenes have a LEAVING handler (see "Our own finds" below). The FAQ problem itself was not reproduced: probably an earlier release, or steps we haven't guessed. Next: reproduce in the original, then decide. Reference save made 13 December 2026: `MazeReference.bat` disk, menu slot 2 "CHALKBOARD" (registry `GAME1`, replacing TANK GAME; rebuild that with `.tmp/tanksave/make.py`), built by `.tmp/chalksave/make.py` from MAZE TEST, imported with `.tmp/mazeref/import_chalk.conf`; disk backup `maze_before_chalk.img`. The user never used the board in his own play-throughs, so he is experimenting. |
| Esc during Dracula's dance (Dracula's Castle) restarts the video. | KB Q158241 | **Not in the code we have** (13 December 2026). The dance is the ball, the video scene `dc850r1` (`dc850` has no overlays and starts it at once on the first visit). gb.exe's key handler (0x410EE0) ignores Esc while a full-screen video runs (+0x80), playing or paused, and only three places in the exe test for Esc (0x410EEA keys, 0x41F238 and 0x41FE8D the save menu's typing). Ours ignores it too (`cbtool run dc850r1.gsf --key ESC@3000 --key ESC@26000`). To try in the original: MazeReference disk, menu slot 2 "DANCE TEST" (`.tmp/dancesave/make.py`, replaced CHALKBOARD). |
| Esc in the Trash Tunnels (a maze) puts you back at the tunnels' start. | KB Q158241 | **A feature, same in ours** (13 December 2026): Esc or End quits a maze (0x421F70; [maze.md](maze.md)), back to the scene you dropped in from; tokens taken don't count unless all were taken. Ours: `CB_MK_QUIT` from Esc/End, same ending. |
| Saving during a video: the load starts where the video would have ended ("normal"). | FAQ; KB Q158537 | Same by design (saves are between scenes). |
| The arrow keys and Enter don't work in the Options menu (Enter only confirms a save name). | KB Q158962 | Same in ours (by design: arrows only raise KEY_ events, which the menu scripts don't use; Enter does nothing, 0x410EE0). Keyboard menus would be an enhancement: the user's call. |
| Tunnel transitions (Trash Tunnels in, Doom Slide out, Mummy Tunnels in, the run to the Coffin Ride) take over 5 seconds and look like a hang; Space-skipping a video makes the next transition longer. | KB Q158531 | Ours: not slow (no CD). |
| Only one object in the cursor hand: holding the wrong thing, clicks on doors do nothing ("by design"). | KB Q159739 | Same (original behaviour). |
| Ctrl+Alt+Del is swallowed; a second press reboots (Windows 95). | KB Q158340 | Not applicable. |
| The box's system requirements were wrong (2x CD, ISA video); Setup's drive test refuses drives under 4x ("Our test indicates your drive is not fast enough"). | FAQ; KB Q160985 | Not applicable. |
| Disc 2 asked for again and again (old CD drivers, dirty disc); Disc 2 never asked for until after the Bat Barn. | FAQ; KB Q164232, Q160467 | Not applicable: ours reads both discs, no swap. |
| Reddit, 2024: the game stopped working at the Disc 2 prompt (modern Windows). | r/GooseBumps | Not applicable, same reason. |

## Chaos Island

| Bug | Source | In ours |
|---|---|---|
| **Team members missing after reloading a save.** Members not on screen when you saved often aren't there after loading ("can absolutely wreck a player's progress"). | Laprad; Wikipedia | Under investigation: [chaosisland.md](chaosisland.md), "For the bug-fixing stage". Not reproduced in Mission 1. |
| Music switched off in Options comes back after any non-game menu (such as Save). | Laprad | **Same bug in the exe; fixed in ours (13 December 2026).** One music player (game 0x47BD18 + 0x11FE0; state +0x408: 1 stopped, 2 playing, 3 paused). Only the volume routine 0x4260A0 honours the setting (game +0x25 = 0x47BD3D, 1 = off: stop; else volume (v/10*2000 - 2000) and play). Every other path calls play (0x40BFD0) as it is: the pause/resume round the character info dialog (0x41EB59 / 0x41EDDB via 0x426020), 0x426050's five callers, the main menu (0x44417E). A pause even turns a stopped player into 'paused', so the resume plays it. Checked: old build, `--reg MusicVolume=1`, main-menu music plays at -18 dB. **Ours:** cihost hooks play (PATCHES 0x40BFD0 -> `music_play_hook`): nothing while the setting is off; the same run is silent after the intro (`.tmp/cimusic`, rms.py). Turning music back on goes through 0x4260A0 and plays. |
| Double-clicking a character for its info sometimes plays several voice lines at once. | Laprad | Not checked. |
| Sound effects out of sync with the animations (shots heard after the hunter falls). | Laprad | Not checked (our DirectSound mixes with 80 ms queued; compare with PCem). |
| Mission 7: with more than one explorer sent to collect a nest's eggs (the nest just past a tree), they walk round the tree back and forth, blocking each other, forever. | TV Tropes ("Artificial Stupidity") | Not checked: the game's own path-finding, which runs unchanged in ours. |
| No hot keys for unit groups. | Laprad | A missing feature, not a bug. |
| The desktop stays at 640 x 480 after quitting; black or grey start screen; hang at the DreamWorks logo on slow PCs; "Could not initialize DirectSound". | FAQ; KB Q177712, Q177496, Q177711, Q175944, Q181665 | Not applicable: our host never switches the display mode or uses real DirectX, and mixes its own sound. |

## Attack of the Mutant (for later: the game isn't hosted yet)

| Bug | Source | Note for when we get there |
|---|---|---|
| **The character runs forward or keeps turning left with no input.** Causes given: an uncalibrated joystick, or **a damaged saved game** (`Save.00`-`Save.09` in `Program Files\DreamWorks Interactive\Mutant`). Fix: calibrate, untick Joystick/Gamepad in Settings > Controls, or delete the bad save. | FAQ; KB Q177055 | Check how a save can be damaged and what in it steers the player; centre the joystick ourselves; maybe validate saves on load. |
| The "Countdown to Total World Conversion" can't be heard with Sound Volume off. Critical timers and hints are sound only ("can be played to completion without sound"). | FAQ; KB Q173478 | A design gap: consider an on-screen timer or captions. |
| "The Wsock32.dll file cannot start" with Wsock32.dll 4.10.01.27. KB Q153614 lists all three of our games (and The Neverhood, Dilbert, Close Combat, Return of Arcade): something common links Winsock. | FAQ; KB Q153614 | HorrorLand and Chaos Island already run in ours, so the real Wsock32 is fine; check what Mutant imports from it. |
| "cannot locate ddraw.dll" / "cannot locate goose2.exe" without DirectX; Alliance video cards in 16-bit colour can't do 640 x 480 x 256. | FAQ; KB Q177507 | Not applicable once hosted (our DirectDraw). The exe is apparently `goose2.exe`. |
| Black screen or flicker, then no start (sound driver or DirectX). | FAQ; KB Q181665 | Not applicable once hosted. |
| Windows NT 4.0 needs Service Pack 3 (DirectX). | KB Q175945 | Not applicable. |
| Players who couldn't get it to run at all (Reddit). | r/GooseBumps | Note only. |

## Our own finds while checking these

| Find | Notes |
|---|---|
| **LEAVING is never raised in ours** (13 December 2026). | gb.exe's goto (0x411C50) raises `LEAVING` (0x411C8B) on the old scene before unloading it, and the scene loop's end raises it too (0x411AFB). Handlers in 14 scenes: coffin and wv400 (empty); dc400r3, dc850r1, wolfrun (`release 0`: drop a held scene prop); spray (`invsel #6CB3B3AF, 1` + `release 0`) and wv60b (the chalk) take a scene prop back out of the purse and drop it; ms210 (`show`, `grab`, `release 1` on `#64DEE8E9`: the fishing item goes into the purse); vk500 (stop sound `#3FD0DDD4`, `release 0` if `$C0000097 >= 0`); dc600, vk700, wv160 (stop sounds); ms230 (`if $80000101: set $8000012C = 0`, a game flag); wv100 (`if $80000048: event #5414F98A`). **Added to both VMs 13 December 2026:** op 21 raises LEAVING after its pan, before the goto (log line `LEAVING`); the chalk now leaves the purse; parity 258/258. The loop-end raise (on quitting, or when a video scene's loop ends) isn't modelled. |
