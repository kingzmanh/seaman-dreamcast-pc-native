# Seaman (Dreamcast) — PC native

Vivarium's Seaman (Sega Dreamcast, USA, 2000) running as a native Windows program, microphone included.
The game's own SH-4 program is translated to C ahead of time and compiled into `Seaman.exe`; the Dreamcast's system software, graphics, sound, disc drive, controller, memory card and microphone are replaced by PC code. It doesn't use an emulator.
No game data is included: you supply your own copy of the disc.

| | |
|---|---|
| ![Title](docs/title.png) | ![Face to face](docs/face.png) |
| ![The tank](docs/tank.png) | ![Swimming by the rocks](docs/fish.png) |

Features: talk to Seaman through any PC microphone (the game's own speech recognition), several habitats side by side, any controller SDL3 knows or the keyboard, 3D drawn at twice the original resolution, fast-forward, fullscreen.

## Install

Run `Seaman-PC-Native-Setup.exe` and pick your own copy of the game: the **Seaman (USA)** Dreamcast disc image, the `.gdi` or the `.cue`, with its track files next to it.

Setup copies the disc into the game folder (about 1 GB), so the image is never needed again. The saves are in the `save` folder there; uninstalling leaves them.

The installer is built with Inno Setup: `./build.sh`, then `ISCC installer\seaman.iss`.

## Play

| Dreamcast | Does | Keyboard | Controller (by position) |
|---|---|---|---|
| A | Hold to talk into the microphone, let go when you are done; choose | Z | bottom (Cross / A) |
| B | Hold and push the stick up or down to zoom | X or Backspace | right (Circle / B) |
| X | Hold to get the hand ready, then R trigger to grab; tickle in a close-up | A | left (Square / X) |
| Y | Close-up of the creature | S | top (Triangle / Y) |
| R trigger | Tap the glass | W | right trigger |
| L trigger | Your items, and back to the tank | Q | left trigger |
| D-pad left / right | Pick air, light or heater | Left / Right | D-pad |
| D-pad up / down | Change the value | Up / Down | D-pad |
| Stick | Move the hand | | left stick |
| Start | Start, pause | Enter | Start / Options |

| Key | Does |
|---|---|
| Space, or right stick click | Hold to fast-forward (the game's clock runs faster too) |
| Alt+Enter | Fullscreen |

A new habitat plays the narrator's introduction first; Start works when the sign says "Press Start Button".
The game follows the PC's clock and calendar: your creatures live on, and get hungry, while it is closed.

## Microphone

The **Microphone** menu at the top of the window lists every recording device; pick the one you speak into. The choice is remembered.
If Seaman doesn't react, pick another entry: headsets often show up twice, and one of the two can be silent.

## Save files

The **Save files** menu keeps several habitats, each with its own memory card: **Load** switches to another one or starts a new one (the game restarts into it), **Delete** moves one to the Recycle Bin.

## Build

Needs gcc (MinGW-w64) with bash, Python 3, SDL3 from MSYS2 (`pacman -S mingw-w64-x86_64-sdl3`, expected in `C:/msys64/mingw64`), and your copy of the game.

```
python tools/gdiextract.py "Seaman (USA).gdi" disc     # the disc's files
./build.sh                                             # SH-4 -> C (gen/), then build/Seaman.exe
ISCC installer\seaman.iss                              # -> installer/Output/Seaman-PC-Native-Setup.exe
```

The generated C in `gen/` is made from the game's program, so it is not in this repository.

## How it is put together

| Part | What it is |
|---|---|
| `sh4/recompsh4.py`, `sh4dis.py` | SH-4 machine code to C: one C function per game function, switch tables, delay slots |
| `sh4/sh4rt.c`, `sh4rt.h` | The CPU state, memory, calls and interrupts the generated code uses |
| `names/`, `replace.txt`, `patches.py` | Function names and entry points; which functions go to PC code; small cuts in the game's own graphics library |
| `src/main.c`, `import.c` | Start-up, the game folder, building it from a disc image |
| `src/bios.c`, `gd.c` | The console's system calls and the disc |
| `src/render.c`, `vram.c`, `hle_km.c` | The PowerVR2 graphics chip drawn with OpenGL: display lists, textures, fog, see-through layers sorted per pixel like the original chip |
| `src/sound.c`, `hle_snd.c` | The sound driver: streams, voices and effects, mixed for SDL3 |
| `src/hle_mic.c` | The microphone, fed to the game's own speech recognition |
| `src/hle_bu.c`, `habitats.c` | The memory card as a folder; the Save files and Microphone menus |
| `src/hle_pad.c`, `hle_sys.c`, `hle_irq.c`, `gametime.c` | Controllers, clock and timers, the 60 Hz interrupt, fast-forward |
| `src/video.c` | The window, fullscreen, showing the picture |
| `installer/seaman.iss` | The Windows installer |

- The per-pixel sorting uses OpenGL 4.3; on a graphics card with only 3.3 see-through surfaces are sorted per triangle.
- `seaman.log` next to the exe records what the program did.

## Testing

Everything here runs with no window on screen, no sound and no microphone.

```
SEAMAN_HIDDEN=1 SEAMAN_FRAMES=2000 Seaman.exe          # hidden run of 2000 pictures
SEAMAN_INPUT="300:S,312:-,600:Y,900:-"                 # scripted buttons (picture:buttons)
SEAMAN_SHOT_RANGE=100,2000,50                          # every 50th picture to shots/ (make the folder first)
SEAMAN_SAVE=folder                                     # another memory card folder
SEAMAN_MIC_WAV=hello.wav SEAMAN_HEARLOG=1              # speak from a sound file, log what the game understood
Seaman.exe --import FILE [FOLDER]                      # the installer's step
```

## Credits

Seaman © 1999, 2000 Vivarium Inc., published by Sega. This repository contains none of the game's code or data.
The picture was checked against the Flycast emulator.
