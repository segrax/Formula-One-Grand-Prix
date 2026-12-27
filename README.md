# Formula One Grand Prix for Windows

**[Download f1gp.exe for Windows (64-bit)](../../releases/download/windows-latest/f1gp.exe)**

![Driving from the cockpit](screenshots/cockpit.png)

| | |
| --- | --- |
| ![The chase camera at the start](screenshots/chase.png) | ![The startup menu](screenshots/menu.png) |

A native Windows port of Geoff Crammond's *Formula One Grand Prix*
(MicroProse, 1991), written in C17 from the original Amiga release.

This C code is reconstructed from the 68000 executables, routine by routine, and keeps the original's structure, data layouts and behaviour. Hexadecimal offsets such as
`$1f3b4` in comments are file offsets in the original executables, so
every function can be checked against the disassembly.

## What you need

**The game disks.** No game files are included. You need the four disk
images of the English Amiga release, made from your own copy of the game:

| File | Disk |
| --- | --- |
| `Formula.One.Grand.Prix.1of4.adf` | Disk 1: launcher, intro and frontend |
| `Formula.One.Grand.Prix.2of4.adf` | Disk 2: the main program `f1gp` |
| `Formula.One.Grand.Prix.3of4.adf` | Disk 3: menu and presentation artwork |
| `Formula.One.Grand.Prix.4of4.adf` | Disk 4: the 16 circuits |

Each image is a standard 880 KB (901,120-byte) ADF. Any name ending in
`.adf` works. The port expects this exact release: the `f1gp` program on
disk 2 should be 582,992 bytes with SHA-256
`6876346ed0c19d0bb3a1858cd526c472a81112e3c6f274502c86aa28861de833`.

## Set up the game

1. Save `f1gp.exe` in its own folder.
2. Create a `data` folder beside it.
3. Put the game in `data`, in either of these ways:
   - **Disk images:** copy the four ADF files into `data`. The game reads
     straight from them.
   - **Extracted files:** copy the files off all four disks into `data`,
     merging folders with the same name and keeping all subfolders. Any
     ADF tool works.
4. Double-click `f1gp.exe` to play.

```text
f1gp.exe
data/
  Formula.One.Grand.Prix.1of4.adf     the disk images,
  Formula.One.Grand.Prix.2of4.adf
  Formula.One.Grand.Prix.3of4.adf
  Formula.One.Grand.Prix.4of4.adf
  f1gp                                or the extracted files
  frontend
  ...
```

You can mix the two: a file extracted to `data` is used in place of the
copy on the disk image.

## Options

Without options the game plays exactly as the original.

| Option | Effect |
| --- | --- |
| `--season <file>` | Load a season of teams, drivers, cars and settings from an F1GP-Ed datafile (`.f1gp`) |
| `--fix-bugs` | Fix the bugs of the original game listed below |

For example, `f1gp.exe --season 2026.f1gp --fix-bugs`.

Datafiles from F1GP-Ed 2.00 onwards work. The datafile's frame
rate setting is ignored, so the game always runs at its original rate.

## Fixed bugs

These are bugs of the original game, as listed in the "Bugs in the game"
section of the F1GP-Ed guide by Oliver Roberts. `--fix-bugs` fixes these:

- **Pit light in qualifying.** If you drive into the pits after your
  first run and go out again, the pit light comes on at the end of the
  out lap, so you never get a timed lap. Every run now gets one.
- **Race lap record for driver #40.** The game never records a race lap
  record set by driver #40, because of an off-by-one check, though
  qualifying records work. It is recorded now.

The guide's other reports are not changed:

- **Montreal.** Cutting the slowest chicane loses the lap time. This is
  the game's check that a lap passed halfway round, which happens to sit
  in that chicane, so it is kept.
- **Replay after leaving the pits.** This leaves the car in the pit lane
  on the Amiga. It does not happen in this port, which always returns to
  the live race after a replay.
- **Brazil.** Going off line after the two chicanes can move the car on
  the track. This can be reproduced, but its cause is not yet proven.

## Thanks

- **Geoff Crammond** and **MicroProse**, for the game.
- **Oliver Roberts**, for F1GP-Ed (1994-2010), its datafile format and
  its list of the game's bugs.
- **Grant Reeve** (PatchF1GP) and **Toni Wilen** (GPPatch), whose
  patches were studied for the options.
- **Andy Clarke**, for the 2026 season datafile used to test `--season`.

## Build from source

Install CMake and Visual Studio 2022 or later with **Desktop development
with C++**. Put the four ADF files in `data/`, then from the repository
root run

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
.\build\f1gp.exe
```

## Layout

| Folder | Contents |
| --- | --- |
| `data` | Your disk images, and any files extracted from them (not included) |
| `screenshots` | The pictures in this README |
| `src` | The game and the Windows host |
| `build` | Build output |
