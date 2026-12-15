# Doomhook
## Overview
Doomhook is quite the noticeable expansion on the secretary tier. While EIP just did simple modifications, this project makes
use of the engine's underlying logic to make DOOM II runnable (Allegro is awfully useful for these kinds of stuff lol).

## Effects
Given the complexity of the character, I highly recommend you check out the full readme on `Code/`. But in very simple and
overgeneralized terms...find DOOM II WAD in dir, start an audio player (old OSS drivers suck), start MUGEN under ptrace, create a
RWE region, inject the launcher, detach, game reaches main(), DOOM II runs. 


## Plug n play
- Drag `mugendoom` and `patches.dat` within the dir that has the `mugen` ELF file.
- Run `mugendoom`

## Additional parameters

    ./mugendoom [options] [--] [DOOM arguments]

| Option | Default | Meaning |
|---|---|---|
| `-g DIR` | the folder of `mugendoom`, else the current directory (the first that contains `mugen`) | MUGEN game directory |
| `-b FILE` | `mugen` | the MUGEN executable's name in DIR (an already unpacked executable works too) |
| `-i FILE` | `DOOM2.wad` next to `mugendoom`, else in the game directory | the IWAD |
| `-c DIR` | the IWAD's folder | where DOOM keeps its settings and savegames |
| `-m` | | after quitting DOOM, continue into MUGEN (its intro and menus) instead of exiting |
| `-p FILE` | `patches.dat` next to the IWAD, next to `mugendoom`, or in the game directory | the General MIDI patch set for music; must be named `patches.dat` |
| `-A CMD` | `pacat`, else `pw-cat`, else `aplay` | audio player: a shell command that reads raw signed 16-bit little-endian stereo 44100 Hz audio on its standard input |
| `-G N` | 4 | gain (volume boost) of the emulated sound device, 1 to 16 |
| `-S` | | no sound emulation: MUGEN uses `/dev/dsp` if the system has one, else there is no sound |
| `-v` | | report what the launcher and the hook do |
| `-h` | | help |

Everything after `--` is passed to DOOM, for example `-- -warp 7 -skill 4`,
`-- -file mymap.wad`, `-- -nomusic` or `-- -nosound`.

## Controls

The original DOOM controls:

| Key | Action |
|---|---|
| arrows | move and turn |
| Ctrl | fire |
| Space | use (open doors, switches) |
| Alt + arrows | strafe; `,` and `.` strafe too |
| Shift | run |
| 1-7 | weapons |
| Tab | automap |
| Esc | menu |
| F2 / F3 | save / load |
| F6 / F9 | quicksave / quickload |
| F11 | gamma |
| Pause | pause |

They can be changed in `.default.cfg`; the values are the PC keyboard scan
codes of the original game. There is no mouse or joystick support.
