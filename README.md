# ChaosBumps Engine

This source tree supports four DreamWorks Interactive games from your own discs. It comes with a
launcher in the style of a Windows 95 game compilation, which adds the games from their discs, disc images, or folders.

| Game | Year | How it runs |
|---|---|---|
| Goosebumps: Escape from HorrorLand | 1996 | A new engine, written from scratch, that plays the game's own files |
| The Lost World: Chaos Island | 1997 | The original program, with new graphics, sound, and input around it |
| Goosebumps: Attack of the Mutant | 1997 | The original program, with new graphics, sound, and input around it |
| Small Soldiers: Squad Commander | 1998 | The original Windows strategy game, sharing Chaos Island's host with 16-bit graphics |

Small Soldiers support is new in this source tree. See the [build and playtest notes](doc/smallsoldiers.md)
for the versions and platforms tested. Version 1.0.1 predates this game.

No game data is part of this project. ChaosBumps Engine is an independent project, not affiliated with or endorsed by
DreamWorks Interactive, Scholastic, or Universal.

**Download:** [the latest release](https://github.com/cyberpunkgothic/chaosbumps-engine/releases/latest). Unzip it, run
`ChaosBumpsEngine`, and add your games.

**How to play: see [the manual](MANUAL.md),** which covers adding games, the options, the keys, saves, and what has
been fixed in each game. It also comes with the release, under Help > Manual.

## What it does

- Runs the games on Windows 10 and 11, macOS 11 or later (Apple silicon and Intel), and Linux (64-bit Intel and AMD),
  with nothing else to install. On macOS and Linux, a built-in emulator runs the three original Windows
  programs, so there is no need for Wine.
- Copies each game once, then never asks for a disc. HorrorLand's two discs become one.
- Plays in a window or full screen, scaled to your display.
- Shows HorrorLand's videos in full colour. The original cut them down to 256 colours.
- Fills in the black lines in Chaos Island and Small Soldiers videos.
- Lets Chaos Island's allies help each other in a fight, and defend the base camp.
- Adds W, A, S, and D beside the arrow keys in HorrorLand, Chaos Island and Mutant.
- Fixes bugs in each game, such as the sunglasses in HorrorLand's museum that could leave you stuck.

The launcher's options can put the videos and the allies back as they were in the originals.

## Layout

```
src/core/      HorrorLand's engine in C: archives, scenes, scripts, videos, mazes, and the tank game
               (ffmpeg/: FFmpeg's Indeo 3 and Smacker decoders)
src/host/      the programs that run the games: sdl/ (HorrorLand, on SDL3), ci/ (Chaos Island),
               mu/ (Attack of the Mutant) and ss/ (Small Soldiers)
src/frontend/  the launcher and the importer
src/emu/       the emulator for macOS and Linux: a 32-bit processor, and the parts of Windows the three hosts use
src/compat/    the parts of Windows the launcher uses, for macOS and Linux
src/tools/     command-line tools: cbtool (the core) and cbimport (the importer)
tools/         Python tools: readers for the games' files, a second HorrorLand interpreter to check
               the C one against, and the scripts that test and package the launcher
tools/release/ builds the macOS and Linux versions
tools/re/      helpers for reading the original programs
doc/           file formats, how each game works, and the bugs found and what was done about them
```

## Building

On Windows, with the Visual Studio 2022 Build Tools:

```
tools\get_sdl3.bat         fetches SDL 3.4.22 (once)
build.bat                  the launcher, HorrorLand's player, and the tools
build_ci.bat               Chaos Island's host
build_mu.bat               Attack of the Mutant's host
build_ss.bat               Small Soldiers' host
python tools\package.py    the finished folder and zip
```

The macOS and Linux versions are both built on Linux (Ubuntu 24.04, or WSL), with no Mac needed. The three hosts from
Windows go in unchanged. Run `build_ci.bat`, `build_mu.bat` and `build_ss.bat` first, then use these scripts.

```
tools/release/fetch.sh     fetches the compiler (Zig), SDL 3.4.22, the fonts, and the rest (once)
tools/release/linux.sh     the Linux folder and .tar.gz, in build/release/
tools/release/macos.sh     the macOS app and .zip, in build/release/
```

## Documentation

| File | What |
|---|---|
| [player.md](doc/player.md) | HorrorLand's player: settings, saves, and test options |
| [formats.md](doc/formats.md) | HorrorLand's file formats and engine |
| [maze.md](doc/maze.md), [tank.md](doc/tank.md) | HorrorLand's mazes and tank game |
| [chaosisland.md](doc/chaosisland.md) | Chaos Island and its host |
| [mutant.md](doc/mutant.md) | Attack of the Mutant and its host |
| [smallsoldiers.md](doc/smallsoldiers.md) | Squad Commander, its host and tests |
| [frontend.md](doc/frontend.md) | The launcher, the importer, and the package |
| [portable.md](doc/portable.md) | macOS and Linux: the emulator, the releases, and what was checked |
| [known-bugs.md](doc/known-bugs.md) | Bugs reported for the games in their day |
| [horrorland-oddities.md](doc/horrorland-oddities.md), [chaosisland-oddities.md](doc/chaosisland-oddities.md), [mutant-oddities.md](doc/mutant-oddities.md) | Bugs, leftovers, and hidden things found in each game |

## How this was made

This project is a collaboration between its author and an AI: Claude (by Anthropic), working through Claude Code. The AI
wrote most of the code, tools, and documentation under the author's direction, including the reading of the original
programs and file formats, and drew the icon. The author set the goals and made the design decisions: which games to
include, what the launcher should be, which of the originals' bugs are put right and which are kept, how Chaos Island's
allies should help each other, and where the original look stays on offer. He also judged the results against the original
games and play-tested the builds, finding many of the problems himself. Commits made with the AI's help carry a
`Co-Authored-By: Claude` line.

## Licence

GNU GPL, version 2 or (at your option) any later version; see [LICENSE](LICENSE). `src/core/ffmpeg/` is from FFmpeg, under
the LGPL, version 2.1 or later. SDL3 is under the zlib licence.
