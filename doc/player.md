# The HorrorLand player and the test tools

## `build\chaosbumps.exe`

```
build\chaosbumps.exe DATADIR [SCENE.gsf [SCROLL]]
```

Runs HorrorLand straight from its archives. `DATADIR` is the CD's `DATA` folder, with `disk1.cfs` and `disk2.cfs`. It
starts from `entry.gsf` (the intro) unless a scene is given, and plays the scenes' scripts, animations, overlay videos,
full-screen videos, transitions, and sound.

- **The hand** follows the mouse, with clicks, hover, the edge scroll, and the purse at the bottom edge as in the original.
  While the window has focus, the pointer is kept inside the picture, so the edge scroll can't be overshot.
- **The mazes** (through the trash cans and the other drops) have tokens, switches, doors, exit signs, and the beast. The
  view is the engine's own renderer ([maze.md](maze.md)). The tank game is in [tank.md](tank.md).
- **The options menu** has save and load (six slots, typed names), continue, restart, score, about with its credits, and
  quit (through the score page, as in the original).

| Key | What it does |
|---|---|
| Space | Skips a video |
| Escape, End | The options menu |
| Left, Right | Pan |
| Page Up, Page Down | Change scene |
| F9 | Full-colour videos, or the original's 256 colours |
| F10 | Pointer lock on or off |
| F11, Alt + Enter | Full screen |

### Settings and saves

Both are in `%APPDATA%\ChaosBumps\HorrorLand\`, or the folder given with `--saves DIR`.

| `settings.ini` | What it does |
|---|---|
| `fullscreen` | Full screen; `--windowed` and `--fullscreen` override it for one run |
| `mouselock` | The pointer lock (F10) |
| `fullcolour` | Full-colour videos (F9) |
| `smoothactors` | `0` draws the actor videos as the original did |
| `wasd` | `0` leaves only the arrow keys in the mazes and the tank game |

Saves are `GAME0.reg` to `GAME5.reg`: the original's own save bytes in a REGEDIT4 file. The player uses only these files,
never the registry. On Windows 95 or 98, or in an emulator, regedit can import one for the original game ([formats.md](formats.md)).

### Test options

| Option | What it does |
|---|---|
| `--click X,Y@MS`, `--move X,Y@MS` | Clicks or moves the pointer; either turns the real mouse off |
| `--pan DX,FRAMES@MS` | A scripted pan, with the mouse off |
| `--dump DIR,MS` | Writes the screen every `MS` of scene time |
| `--raw OUT.s16` | Writes the sound sent to the device |
| `--256` | The original's 256-colour videos |
| `--sharp` | Actor videos as the original drew them |

## `build\cbtool.exe`

The core from the command line, used to check it against the Python tools: `list`, `extract`, `walk`, `view`, `views`,
`iv3`, `vrgb`, `run`, and `smoke`.

`run --ms N` (like `hlvm.py run --ms N`) does not count the frames of script pans, so the scene time at the end can be
later than N (`wv100`: N + 4267 ms).

The options of the Chaos Island and Mutant hosts are in [chaosisland.md](chaosisland.md) and [mutant.md](mutant.md).
