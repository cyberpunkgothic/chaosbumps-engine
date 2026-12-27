# ChaosBumps Engine 1.0.1

This build of ChaosBumps Engine plays four DreamWorks Interactive games.

- **Goosebumps: Escape from HorrorLand** (1996)
- **The Lost World: Chaos Island** (1997)
- **Goosebumps: Attack of the Mutant** (1997)
- **Small Soldiers: Squad Commander** (1998)

You need your own copies of the games; none are included. You also need one of these:

- 64-bit Windows 10 or 11
- macOS 11 or later, on Apple silicon or Intel
- Linux on a 64-bit Intel or AMD PC, from 2018 or later (such as Debian 10, Ubuntu 20.04, or Fedora 29)

## Getting started

1. Unzip the whole folder somewhere you can save files, such as Documents or the desktop.
2. Start it:
    - **Windows:** run **ChaosBumpsEngine.exe**. Windows may warn you about it, because the program isn't signed: choose **More info**, then **Run anyway**.
    - **macOS:** open **ChaosBumps Engine**. The first time, macOS will say that it can't check the app. Close that message, open **System Settings > Privacy & Security**, scroll down, and click **Open Anyway**. On macOS 14 or earlier, you can hold Control and click the app, then choose **Open**. If macOS asks to use a folder or a disc, allow it.
    - **Linux:** run **ChaosBumpsEngine**. If your file manager won't start it, open a terminal in the folder and type `./ChaosBumpsEngine`.
3. Click **Add Game**, and say where the game is. It can be:
    - a disc image (`.iso`, `.cue`, `.bin`, or `.img`)
    - a folder with the game's files in it
    - the original disc, in a CD drive
4. Click **Import**. The files the game needs are copied, so you won't need the disc again.
5. Choose the game in the list, and click **Play**.

You can also drop a disc image or a folder on the window.

HorrorLand came on two discs. Start with either, and you'll be asked for the other. After that, the game never asks you to change discs.

## The launcher

- **Options** sets how the chosen game runs. Each game starts with the recommended settings.
- **Theme** changes the launcher's colours to match the chosen game, or to the Windows 95 standard.
- **Game > Desktop Icon** puts the chosen game on your desktop, or takes it off again. The icon starts the game directly.
- **Remove** deletes the imported copy and its desktop icon. Your saved games are kept.
- **Help > Manual**, or F1, opens this manual.

## Keys for every game

| Key | What it does |
|---|---|
| F11, or Alt + Enter | Full screen on or off |
| F10 | Keeps the pointer inside the game, or lets it out |
| Alt + Tab | Switches to another program, and frees the pointer |

The same settings are in the launcher's options, and are remembered.

On a Mac, Alt is the Option key, and Command + Tab switches programs. If the function keys change the brightness or the volume instead, hold Fn as well.

## Escape from HorrorLand

Point and click with the mouse. Move to the left or right edge to look around, and to the bottom edge to open your bag.

| Key | What it does |
|---|---|
| Space | Skips a video, where the game allows it |
| Escape | The game's menu: save, load, restart, and quit |
| F9 | Full-colour videos, or the original's 256 colours |

**In the mazes:** steer with the mouse, the arrow keys, or W, A, S, and D. Space or a click presses switches and exit signs. Escape leaves the maze.

| Option | What it does |
|---|---|
| Full-colour videos | Shows the videos in all their colours. The original cut them down to 256. |
| Smooth actor videos | Softens the edges and pixels of the actors in front of the scenery |
| Walk with W, A, S, and D | Adds these to the arrow keys in the mazes and the tank game |

**Fixed since 1996:**

- Putting both pairs of sunglasses on one museum statue no longer leaves you stuck.
- The riddle wall no longer stops answering at a riddle whose video was never on the disc.
- The tank game loads all of its buildings. One of them used to fly across the screen instead.
- The mummy always recoils when the ceiling comes down.

## Chaos Island

Play with the mouse. Move to the edge of the screen to scroll the map.

| Key | What it does |
|---|---|
| Arrow keys, or W, A, S, and D | Scroll the map |
| Ctrl + a number (0–9) | Assign the selected team members and tame dinosaurs to that number |
| A number (0–9) | Select that group |
| Shift + a number | Add that group to your selection |
| F9 | Deinterlaced videos, or the original's black lines |

| Option | What it does |
|---|---|
| Deinterlace videos | Fills in the black lines across the videos |
| Unit groups | Use number keys to control groups. Assign them again after starting or loading a mission. |
| Low end graphics mode | The simpler map graphics the game had for slower PCs, if those are the ones you remember |
| Enhanced AI | Your team and your dinosaurs help each other. See below. |

**Enhanced AI:** in the original, only the one being attacked does anything. With this on, allies nearby join in if the group can win, and run if it can't. They also defend your buildings and the baby T-rex. Turn it off to play the game as it was in 1997.

**Fixed since 1997** (whichever way Enhanced AI is set):

- Backup copies such as `SAVEGAME.bak` stay out of the save and load lists.
- Finishing Mission 7 on Medium no longer moves you on to Hard.
- A few settings in Missions 1, 4, and 10 were on the wrong difficulty level. They are now the right way round.
- Mission 2's map hint shows the dock, not a rock out at sea.
- Music stays off when you turn it off.
- Voices no longer talk over each other.
- The game runs more evenly, and its speed settings have been adjusted to suit.
- Several spelling mistakes are corrected.

## Attack of the Mutant

Press Escape for the comic, which is the game's menu: save, load, settings, and quit. These are the original controls, and you can change them in its settings.

| Control | What it does |
|---|---|
| Arrow keys, or W, A, S, and D | Walk and turn |
| Mouse | Turn |
| Left click | Walk forward |
| Right click, or Ctrl | Shoot, or use something |
| Space | Open |
| Enter | Jump |
| Alt + arrow keys | Step sideways |
| Page Up and Insert | Look up and look down |
| ` (the key beside 1) | Go through your inventory |

It always runs at its highest detail.

**Fixed since 1997:**

- A joystick's centre is read properly, which should stop the character walking off alone.
- A piece of music that never played, because its name was misspelt, now does.
- Misspelt names in the credits are corrected.

## Small Soldiers

Select **Add Game** and point it to the 1998 Windows **Small Soldiers: Squad Commander** disc, its image,
or the folder containing both `setup` and `data`. The launcher lists the game as **Small Soldiers**.
This is the strategy game with the Gorgonites and the Commando Elite. The PlayStation game and
*GloboTech Design Lab* use different files.

Choose a side, select a mission and use the mouse to pick a squad member. Click on the map to give an order.
Use the game's Options screen to save and load. The saves and the game's other settings are kept in
`SmallSoldiers` under the ChaosBumps folder.

| Key | What it does |
|---|---|
| F9 | Switch between doubled lines and the original black lines in the larger video clips |
| Shift + F9 | Save a picture of the game as `SSnap000.bmp`, `SSnap001.bmp` and so on beside your saves |

The launcher's **Deinterlace videos** option controls the same setting as F9. A new installation uses
the large clips from the disc. The smaller clips still work if your game is set to use them.

## Where things are kept

| What | Where |
|---|---|
| Imported games | The `Games` folder beside the program. If that can't be written to, see the table below |
| Saved games and options | The `ChaosBumps` folder below, with a folder in it for each game |

| System | The `ChaosBumps` folder | Games, if not beside the program |
|---|---|---|
| Windows | `%APPDATA%\ChaosBumps` | `%LOCALAPPDATA%\ChaosBumps\Games` |
| macOS | `~/Library/Application Support/ChaosBumps` | `Games` in the same folder |
| Linux | `~/.local/share/ChaosBumps` | `Games` in the same folder |

To open one of these on Windows, copy it into the address bar of any folder window. On a Mac, choose **Go > Go to Folder** in the Finder.

To move to another computer, copy the program's folder and the `ChaosBumps` folder. Games and saves work on all three systems, so you only need a different copy of the program. If you move the program on the same computer, make its desktop icons again with **Game > Desktop Icon**.

To uninstall, take off the desktop icons, then delete both folders.

## If something goes wrong

- **The game isn't found:** choose the folder that holds the game's own `DATA` and `SETUP` folders, or use a disc image.
- **"Some files differ":** your copy may be another release, or damaged. The game may still work. If it doesn't, try another copy.
- **The pointer won't leave the game:** press F10, or Alt + Tab.
- **Chaos Island or Attack of the Mutant stops by itself:** look in that game's folder, in the `ChaosBumps` folder above, for a file ending in `.log`, and for `crash.dmp` (Windows only). They help to find the cause. Copy them before you play again, as the log starts afresh each time.

## Secrets

These were all in the original games. Look away if you'd rather find them yourself.

- **HorrorLand:** type 1313 on the keypad of the Monster Blood Bank's cash machine to play a tank game.
- **Chaos Island:** hold Shift, and click Credits on the main menu, to see a photo of some of the people who made it.
- **Chaos Island:** hold Shift, Ctrl, and Q on the main menu, then press W, to choose any mission. Double-click one to start it.
- **Chaos Island:** finish the game to unlock a bonus level.
- **Attack of the Mutant:** find every piece of the costume for a better ending.

## Licence

ChaosBumps Engine is copyright © 2026 cyberpunkgothic. It is free software under the GNU General Public License, version 2 or later, and comes with no warranty. It uses video decoders from FFmpeg (GNU Lesser General Public License, version 2.1 or later) and SDL 3 (zlib licence). On macOS and Linux, it also uses the Liberation fonts (SIL Open Font License) and stb_truetype (MIT licence). The full texts are in the `Licences` folder, and the source code is at https://github.com/cyberpunkgothic/chaosbumps-engine.

This is an unofficial fan project. It isn't affiliated with or endorsed by DreamWorks, Scholastic, Parachute Press, or Universal. The games and their names belong to their owners.

Made for my mum, who wanted to play these games again.
