# macOS and Linux

The same three games, launcher, options, and saves as on Windows, with nothing to install and no Wine.

| Part | On Windows | On macOS and Linux |
|---|---|---|
| Launcher | `ChaosBumpsEngine.exe` | The same source, over `src/compat/` (the Windows calls it makes, on SDL3) |
| HorrorLand | `chaosbumps.exe` | `horrorland`: the same source, which was portable already |
| Chaos Island | `cihost.exe` | `chaosisland`: the emulator, running the same `cihost.exe` |
| Attack of the Mutant | `muhost.exe` | `mutant`: the same program as `chaosisland`, which goes by its own name |

## The emulator (`src/emu/`)

Chaos Island and Mutant are still the original 32-bit Windows programs. No current Mac can run 32-bit code, and Apple
silicon isn't an Intel processor at all, so both games run in an emulator of our own. It runs **our hosts for Windows,
unchanged**. Everything the hosts do for the games (graphics, sound, fixes, options) is therefore the same on all systems.

| File | What |
|---|---|
| `cpu.c`, `sse.h` | The processor: 32-bit integer code, x87 at 80 bits, SSE, and SSE2. Code is decoded once into blocks of operations, which are kept |
| `cputest.c` | Runs random instructions on a real Intel or AMD processor and in the emulator, and compares everything |
| `mem.c` | 4 GB of addresses, pages, and the heap |
| `threads.c` | Threads, events, locks, and thread-local storage. One thread of the game runs at a time |
| `files.c`, `k32.c` | Files (Windows paths, and names in any case), and the rest of kernel32 and the registry |
| `user.c`, `gdi.c` | The window, input, messages, and pictures. Text is drawn with Liberation Mono at Courier New's sizes |
| `winmm.c` | Sound and timers |
| `main.c` | Finds the host, loads it, and gives faults to the game as Windows exceptions |

- **Code that changes itself:** Mutant's drawing writes new numbers into its own instructions. Pages with decoded code are
  kept read-only, so the first write is noticed. From then on, the blocks there check their bytes each time they run.
- **Big pages:** Apple silicon protects memory in pieces of 16 KB, not 4 KB. The emulator asks the system for the size.
- **Options of its own**, beside the host's: `--emu-host FILE` (which host to run), `--emu-log FILE`, and `--emu-trace`.

## The releases (`tools/release/`)

`fetch.sh` gets the tools, `build.sh` builds the programs for one system, and `linux.sh` and `macos.sh` make the releases.

- **Linux:** one folder, for glibc 2.28 (2018) or later, with its own SDL3 in `lib/`. SDL3 looks for X11 or Wayland, and
  for PipeWire, PulseAudio, or ALSA, when it starts.
- **macOS:** one universal app (Apple silicon and Intel), for macOS 11 or later. The two hosts are in
  `Contents/Resources`. It is signed ad hoc, which Apple silicon insists on, but not notarised, so macOS asks before it opens
  the app for the first time.
- A downloaded app that hasn't been moved may be run by macOS from a hidden, read-only copy. The games then go to
  `~/Library/Application Support/ChaosBumps/Games` instead of beside the app, and a desktop icon can't be made until the app
  has been moved.

## What was checked (18 December 2026)

| Check | Result |
|---|---|
| Processor | Over 100 million groups of integer and x87 instructions, and 4.8 million with SSE and SSE2, match a real processor. The one difference is which of two invalid numbers (NaNs) is passed on |
| Chaos Island on Linux beside Windows | Intro, menus, and Mission 1 match, apart from the shapes of the letters and blinking lights |
| Mutant on Linux beside Windows | Logos, castle, and comic match to the pixel |
| Sound | Both games match Windows sample for sample |
| Saves | Both games' saves work from Windows to Linux, and from Linux to Windows |
| Launcher | Every control works on Linux, and the packaged copy starts all three games |
| Speed | About a tenth of one processor core for either game |
| ARM (Linux, emulated) | Both games draw the right pictures. 16 KB pages, tried on an Intel PC, give the same pictures as 4 KB |
| Displays on Linux | Both games open and close properly on X11 and Wayland |

**First run on a Mac (an M1, 18 December 2026):** all three games run, and Chaos Island and Mutant play well so far. Two
faults showed in HorrorLand, both in the shared player, so Windows had them too:

- **Sound late in the videos:** after a stall, the game caught up, but its sound stayed queued, up to 0.3 s late. It now
  leaves pieces out until it has caught up (`send_audio`). `--stall MS` tests this: it makes the game stand still every two
  seconds, and logs how much sound is waiting.
  A steady lag was left, about 100 ms of it ours. The player now mixes one frame ahead and keeps a smaller cushion (30 ms,
  not 50). Sound effects that start at once begin a frame later, so that none is cut short; videos' soundtracks stay in step.
- **Uneven dots in the skies:** at sizes that aren't a whole multiple of 640 x 480 (1080 lines is 2.25 times), some pixels
  came out wider than others, which spoils dithering. The picture now uses SDL's `SDL_SCALEMODE_PIXELART`, which is the same
  as before at whole multiples.

**The sky on the developer's TV** still looked wrong: single dots shone brighter than solid areas of the same colour, with dark
edges around them. Screenshots from the same Mac are right, so it is the TV's sharpening, which hits dithering hardest.
The developer confirmed this, and that the rest of the sound's lag came from the TV's audio processing.

**Not checked on a Mac:** playing any game through.
On Linux, real speakers, full screen, the mouse lock, real discs, and playing a game through are still to be tried.
