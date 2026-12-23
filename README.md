# SGVCD300 Recompiled

**The "Super Game VCD 300" disc, running on a Windows PC without the DVD player.**

![The disc's own game menu in the Modern program](docs/screenshots/modern-menu.png)

If you grew up around DVD players that came with a bonus game disc, you may already know this menu. I played these games as a kid: you put the disc in, a loud and colourful menu came up, and there were 300 games to choose from, some of them with very creative spelling.

Those DVD players are mostly gone now, but about ten years ago I made a copy of my disc. This project started with a simple question: *could I make that disc run again, menu and all, on the PC I use today?*

It's my **first game recompilation project**. It turned out that every "game" on the disc is a tiny NES emulator with a NES game tucked inside it. So this program takes the games out of your own copy of the disc, translates each one into native code for your PC, and puts them back behind the same menu I remember.

> **No games are included.** You need your own copy of the disc as a disc image. This repository holds no games and no disc files. The screenshots here only show the program running my own disc.

## Contents

- [Features](#features)
- [Download](#download)
- [First start](#first-start)
- [Controls](#controls)
- [How it works (for developers)](#how-it-works-for-developers)
- [Build it yourself](#build-it-yourself)
- [Known limits](#known-limits)
- [Licence and credits](#licence-and-credits)
- [AI disclosure](#ai-disclosure)

## Features

### The original menu, all 30 pages

The menu pictures come straight from your disc, with the bouncing arrow to pick a game. You can use a controller, the keyboard or the mouse. The disc lists 300 games, but 151 to 300 turned out to be the first 150 again in a different order. All 300 entries are kept, because that's how the disc was.

### All 150 different games start and run

![1942, Adventure Island, Twin Bee and Contra](docs/screenshots/games.png)

*1942, Adventure Island, Twin Bee and Contra, running recompiled.*

### Two looks: Modern and Classic

| Modern (Windows 11 style) | Classic (small and plain) |
|---|---|
| ![Contra in the Modern program](docs/screenshots/modern-game.png) | ![Bomb Jack in the Classic program](docs/screenshots/classic-game.png) |

Same games, same features. Pick the one you like, or the one your PC can run.

### Recompiled on your PC, and it learns as you play

When you add your disc, every game is translated and compiled for your computer. That takes a few seconds for all of them. If a game reaches code the program hadn't found yet, it notes that and recompiles the game when you leave it.

### Eight shaders, including a curved CRT

| Sharp pixels | Scale4x |
|---|---|
| ![Sharp](docs/screenshots/shader-sharp.png) | ![Scale4x](docs/screenshots/shader-scale4x.png) |
| **CRT (scanlines)** | **CRT curved** |
| ![CRT](docs/screenshots/shader-crt.png) | ![CRT curved](docs/screenshots/shader-crt-curved.png) |

The others are Sharp smooth, Smooth, Scale2x and Scale3x. The curved CRT has a slight bulge, like the tube TVs these discs were played on.

You can switch while a game is running:

![The shader menu open over a game](docs/screenshots/modern-shaders.png)

### Controllers, with rumble

![The Controllers window](docs/screenshots/modern-controllers.png)

Xbox, PlayStation, Switch Pro, Stadia and other controllers that SDL2 recognises work. NES games never had rumble, so the program makes its own by listening for the deep, loud noises in each game, such as explosions and engines.

### It checks your disc

<img src="docs/screenshots/modern-import.png" alt="A finished import with the detailed log open" width="500">

Each of the 300 games and 30 menu pictures is compared with a known-good copy, and the program tells you if something differs. An import log shows what was done, in a simple or a detailed view.

### BIN/CUE or ISO

![The menu the program draws for .iso files](docs/screenshots/menu-iso.png)

A BIN/CUE rip is best. An `.iso` has all the games too, but that format can't hold this disc's menu pictures. If you use one, the program draws its own menu, shown above.

### And the rest

- Resizable window, and fullscreen with F11.
- Single `.exe` files with nothing to install.
- One hidden easter egg in Modern. I won't say where.

## Download

| Program | Look | Runs on | Size |
|---|---|---|---|
| [SGVCD300-Recompiled-Modern.exe](https://github.com/steb-git/SGVCD300-Recomp/releases/latest/download/SGVCD300-Recompiled-Modern.exe) | Windows 11 style (WinUI 3) | Windows 10 (2004 or later) and 11 | about 34 MB |
| [SGVCD300-Recompiled-Classic.exe](https://github.com/steb-git/SGVCD300-Recomp/releases/latest/download/SGVCD300-Recompiled-Classic.exe) | Plain window with a menu bar (SDL2) | Windows 8, 10 and 11 | about 1 MB |

Both are 32-bit programs, so they run on x86 and x64 PCs, and should run on ARM64 PCs through Windows' built-in emulation (I haven't tested ARM64). They share the imported disc, so you only import once. The programs aren't code-signed, so Windows SmartScreen may warn you the first time. You can also [build them yourself](#build-it-yourself).

**What Modern (WinUI 3) needs**

- Windows 10 version 2004 (build 19041) or later, or Windows 11. For older Windows, use Classic.
- Nothing to install first: .NET 10, the Windows App SDK and Win2D are inside the `.exe`.
- About 150 MB of free space: 70 MB that it unpacks to your temporary folder on the first start (so that start is slower), and 75 MB for your imported disc and the recompiled games.
- Its original file name. Please don't rename the `.exe`, because it stops working if you do.

I've only run both programs on Windows 11 so far.

## First start

![The Add your disc screen](docs/screenshots/modern-add-disc.png)

1. Run the program. It asks for your disc.
2. Choose the `.cue` file of your disc image (a `.bin` or `.iso` also works), or drop it on the window.
3. Wait while it copies, checks and recompiles the games. On my PC this takes about 20 seconds.
4. Choose **Start playing**.

Your disc copy is kept in `%LOCALAPPDATA%\SGVCD300\BYOD\`. **Game > Disc...** shows its details and lets you import another image or remove it.

## Controls

| NES | Keyboard | Controller |
|---|---|---|
| D-pad | Arrow keys | D-pad or left stick |
| A / B | Z / X | A / B |
| Start | Enter | Start |
| Select | Right Shift | Back |
| **Reset the game** | Enter + Right Shift | Start + Back |
| **Back to the menu** | Right Shift + X | Back + B |

In the menu, left and right change the page. F11 switches fullscreen. Most games wait for **Start** on their title screen. The full list is in [CONTROLS.txt](CONTROLS.txt).

## How it works (for developers)

### What's on the disc

The disc is a Video CD with some extra folders:

- **`SEGMENT\ITEM0001.DAT` to `ITEM0030.DAT`** are the menu pages, stored as MPEG-1 still pictures. They sit in Mode 2 Form 2 sectors, which carry 2,324 bytes each. An `.iso` keeps only 2,048 bytes per sector, which is why it can't hold them.
- **`NEWROM\G001.BIN` to `G300.BIN`** are the games. Each is a big-endian MIPS program for the DVD player's chip.

The first plan was to run those MIPS programs, but they depend on code inside the player that isn't on the disc. The breakthrough was recognising the main loop in them as a **6502 interpreter**. Each file is a small NES emulator, followed by a NES game with no header, followed by a colour palette. So the MIPS part could be skipped.

### From disc image to playable game

```mermaid
flowchart TD
    A["Your disc image<br/>(.cue/.bin or .iso)"] --> B["Read the sectors and files"]
    B --> C["Check each file's SHA-256"]
    C --> D["Menu pages:<br/>decode MPEG-1 stills"]
    C --> E["Games: find the NES program,<br/>graphics, palette and mirroring"]
    E --> F["Translate 6502 code to C"]
    F --> G["Compile with TinyCC<br/>on your PC"]
    G --> H["Run as native x86 code"]
    H -->|"code not translated yet"| I["Decode cache /<br/>interpreter"]
    I -->|"remember it, recompile<br/>when the game closes"| F
```

1. **Import** (`src/byod/disc_import.c`). Reads the image, checks every file against a list of checksums (`ref_disc.h`), decodes the menu pictures and saves one compressed library file.
2. **Find the game** (`src/core/disc_game.c`). Locates the NES data in each file and works out its memory layout. The disc uses three cartridge types: NROM, CNROM and UxROM.
3. **Translate** (`src/core/recomp.c`). Starts at the game's reset and interrupt addresses, follows every branch and jump it can, and writes C code for each instruction. The C is split into blocks of 256 instructions so the compiler can handle it.
4. **Compile and link** (`src/core/recomp_rt.c`). TinyCC turns the C into a native object file on the player's PC, which is loaded straight into memory. No translated game code is ever shipped.
5. **Fall back and learn** (`src/core/nes.c`). Some jumps can only be known while the game runs. That code runs on a *decode cache* (an interpreter that remembers decoded instructions). Its addresses are saved, and the next build of that game includes them.
6. **Emulate the hardware** (`src/core/nes.c`). Only the games' CPU code is recompiled. The NES picture chip (PPU), sound chip (APU) and cartridge hardware are emulated by a core written for this project.
7. **Keep time** (`src/core/pacing.h`). On a 60 Hz screen, one NES frame is shown per refresh. The sound rate is adjusted by a tiny amount to stay about 40 ms behind the picture.

### Things the disc did differently

- **Patched instructions.** Whoever built the disc replaced the "wait here" loops in the games with unused 6502 opcodes (such as `$FB` for BNE and `$FC` for BEQ), so their emulator could skip the waiting. Without handling them, many of the games break. The meaning of each one was found in the disc's own opcode table.
- **Sprite 0 timing.** At least two games wait for a sprite collision that never happens on a real NES. The disc's emulator seems to go by the scanline instead, so this one does too.
- **A different bank switch.** Eight games change graphics by writing to `$6802`, which isn't where that cartridge type normally does it.

### How it was checked

Every one of the 150 games was run for 1,500 frames with scripted random input, once recompiled and once on the plain interpreter. The picture of every frame was compared: **0 frames differed**. After one learning run, 149 games ran entirely as recompiled code. The last one (The Little Mermaid) reached 94%, because it copies part of its code into RAM.

### Where things are

| Folder | What's in it |
|---|---|
| `src/core/` | NES core, recompiler, shaders, timing, and the Classic program (`menu_viewer.c`) |
| `src/byod/` | Reading and checking the disc image, and the Classic "Your disc" window |
| `src/engine/` | The same C core as a DLL for the Modern program |
| `src/winui/` | The Modern program (C#, WinUI 3) |
| `tools/` | Packing tool and the TinyCC build script |
| `third_party/` | SDL2, pl_mpeg and TinyCC |
| `bin/` | The built programs |

The Classic program can run without a window, which is handy for testing. This runs game 3 for 900 frames with the curved CRT shader and saves the picture:

```
SGVCD300-Recompiled-Classic.exe --filter 7 --shot 3 900 picture.bmp
```

## Build it yourself

You need:

- **Visual Studio 2022 or later**, or the free Build Tools, with **Desktop development with C++**.
- For the Modern program, also the [.NET 10 SDK](https://dotnet.microsoft.com/download). The first build downloads the Windows App SDK and Win2D.

Then open a Command Prompt in the repository folder and run (in PowerShell, write `.\build.cmd`):

```
build.cmd            builds both programs into bin\
build.cmd classic    only the Classic program (no .NET needed)
build.cmd modern     only the Modern program
```

To build TinyCC from its own source as well, run `tools\build-tinycc.cmd` first.

## Known limits

- All 150 games start and run, but I haven't played every one from beginning to end. If one misbehaves, please [open an issue](https://github.com/steb-git/SGVCD300-Recomp/issues) with its number and name.
- The picture is drawn line by line, so effects that change in the middle of a line may look wrong.
- Recorded sound samples (the NES's DMC channel) aren't played.
- Holding B and pressing Select goes back to the menu, even if a game uses that combination.
- It only knows this one disc. Other "300 in 1" discs may be built differently.

## Licence and credits

The source code is under the [MIT License](LICENSE). It uses:

- [SDL2](https://www.libsdl.org/) (zlib licence)
- [pl_mpeg](https://github.com/phoboslab/pl_mpeg) by Dominic Szablewski (MIT)
- [TinyCC](https://repo.or.cz/tinycc.git) (LGPL 2.1, unmodified and replaceable)
- [Windows App SDK](https://github.com/microsoft/WindowsAppSDK), [Win2D](https://github.com/microsoft/Win2D) and [.NET](https://github.com/dotnet/runtime) (MIT)

Details are in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) and [licenses](licenses). The NES core was written using the public documentation on the [NESdev wiki](https://www.nesdev.org/wiki/).

This is a fan preservation project. It isn't affiliated with the makers of the disc, Nintendo or any game publisher. The games, their names and the disc's pictures belong to their owners.

## AI disclosure

I made this project with a lot of help from AI, and I'd rather say so plainly than have you wonder.

**The tool:** Claude, by Anthropic, used through Claude Code.

**What the AI did**

- Wrote most, if not all, of the code: the NES core, the recompiler, the disc importer, both programs and the build scripts.
- Did much of the reverse engineering with me: reading the disc's MIPS code, finding the NES games inside, and working out the patched instructions.
- Wrote and ran the automated tests, including the frame-by-frame comparison above.
- Made the game, shader and .iso menu pictures by running the program without a window, and drafted this README and the other documents.

**What I did**

- Brought the disc, the disc image, the hardware notes and the idea.
- Decided what to build and how it should behave: the menu, the controls, the rumble, the shaders, the two looks, and leaving the games out.
- Tried it on my own PC with my own controller, and sent things back when they were wrong.
- Took the screenshots of the program's windows.

**What that means for you**

- No AI runs inside the program. It doesn't send anything anywhere, and the games are translated by an ordinary compiler on your PC.
- The games and menu art are the disc's originals. None of it is AI-generated or AI-upscaled.
- AI-written code can have mistakes that look convincing. The tests cover a lot but not everything, so bug reports and corrections are very welcome.
