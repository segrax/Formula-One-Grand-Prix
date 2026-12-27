# Formula One Grand Prix for Windows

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

**To build:** CMake, and Visual Studio 2022 or later with **Desktop
development with C++**. A ready-built `f1gp.exe` is also on the
[releases](../../releases/tag/windows-latest) page.

## Setup

1. Put the four ADF files in `data/`.
2. Build and run:
   ```powershell
   cmake -S . -B build -A x64
   cmake --build build --config Release --parallel
   .\build\f1gp.exe
   ```

The game plays straight from the disk images in `data/`. If a file has
been extracted to `data/`, it uses that instead.

To extract the files instead, which needs Python 3, run
`python tools/extract.py`. This writes them all to `data/`.

## Options

Without options the game plays exactly as the original.

| Option | Effect |
| --- | --- |
| `--season <file>` | Load a season of teams, drivers, cars and settings from an F1GP-Ed datafile (`.f1gp`) |
| `--fix-bugs` | Fix the bugs of the original game listed below |

For example, `.\build\f1gp.exe --season 2026.f1gp --fix-bugs`.

`extract.py` also writes `data/1991.f1gp`, the original season in this
format. Datafiles from F1GP-Ed 2.00 onwards work. The datafile's frame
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

## Layout

| Folder | Contents |
| --- | --- |
| `data` | Your disk images, and any files extracted from them (not included) |
| `src` | The game and the Windows host |
| `tools` | Disk extraction, disassembly, Ghidra and IDA scripts |
| `docs` | Notes on the port |
| `build` | Build output |

## More

- [Playing and tools](docs/guide.md): controls and the Ghidra and IDA workflows.
- [Intro and menus](docs/frontend.md)
- [Race sessions and car physics](docs/race.md)
