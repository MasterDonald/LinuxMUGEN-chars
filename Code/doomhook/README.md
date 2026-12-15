# mugendoom: DOOM II inside M.U.G.E.N 2002 for Linux

`mugendoom` plays **DOOM II** inside **M.U.G.E.N beta 2002.04.14 for
Linux**, Elecbyte's 2D fighting game engine. MUGEN starts as usual: it
reads `mugen.cfg`, opens its window and sets up its keyboard, sound and
MIDI music. Then, where it would play its intro, DOOM runs inside it, on
MUGEN's own screen, keyboard, sound mixer and MIDI synthesizer. Your game
files are never modified: the changes exist only in the memory of the
running game.

## What you need

* **Your own copy of MUGEN beta 2002.04.14 for Linux** (the folder with the
  `mugen` executable, `data/`, `chars/`, …). It is not included.
  mugendoom checks that the executable is exactly this version.
* **Your own DOOM II IWAD, `DOOM2.wad`.** It is not included. The
  shareware `DOOM1.WAD` and other IWADs are not supported.
* Linux on x86-64 that can run 32-bit programs (IA32 emulation, enabled in
  practically every distribution kernel) and an X11 or XWayland desktop.
  No 32-bit libraries are needed: MUGEN is statically linked.
* ptrace allowed for normal users (`kernel.yama.ptrace_scope` 0 or 1, the
  usual default).
* For sound: `pacat` (PipeWire or PulseAudio), `pw-cat` or `aplay`.

## Quick start

Copy `mugendoom` and `patches.dat` into your MUGEN folder, next to `mugen`,
and put `DOOM2.wad` there too:

    LINUX MUGEN 14.04.2002/
        mugen
        mugendoom        <- from this package
        patches.dat      <- from this package (music)
        DOOM2.wad        <- your IWAD
        data/ chars/ ...

Then, from that folder:

    ./mugendoom

The `mugen` file does not need execute permission: if it lacks it (or the
folder is on a `noexec` filesystem), mugendoom runs an in-memory copy.
Quit DOOM from its menu (Esc → Quit Game → Y). The window closes and the
exit status is 0, or 1 if DOOM stopped with an error (its message is
printed).

As on every MUGEN start, MUGEN rewrites its own `data/mugen.cfg`. DOOM keeps
its settings (`.default.cfg`, `.doomgenericdoom.cfg`) and savegames
(`.savegame/`) next to the IWAD.

## Building from source

    make MUGEN=/path/to/your/mugen      # default: ../mugen
    make install GAMEDIR=/path/to/your/MUGEN/folder

`make install` copies `mugendoom` and `patches.dat` there.

Needed: `gcc` able to build 32-bit code (`-m32`; on many distributions the
"multilib" or `gcc-multilib` package), GNU binutils, `xxd` and `upx`.

The build needs your game executable because the payload is linked against
the functions inside it (see "How it works"). `tools/gen_syms.sh` copies it
into `build/`, unpacks the copy with `upx` and checks its SHA-256 before
reading its symbol table. **`build/` then contains a copy of the MUGEN
executable: do not distribute it** (`make clean` removes it). The finished
`mugendoom` contains no MUGEN code, only addresses, and a few bytes it
compares with the game's code to recognise it.

## Options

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

## Sound and music

**The problem.** MUGEN for Linux is statically linked, and the only sound
drivers in it are those of Allegro 3.9.37 for OSS (`/dev/dsp` and
`/dev/sequencer`). Current Linux systems have neither, and the usual
workarounds (`padsp`, `aoss`) preload a library, which a static program
never loads. So MUGEN on its own is silent.

**The solution.** When there is no `/dev/dsp`, mugendoom stands in for it
(`payload/dsp_emu.c`):

* mugendoom starts an audio player (`pacat` …) that reads from a pipe;
* inside the game it redirects the `open`, `ioctl` and `write` calls of
  Allegro's OSS driver (and of no other code) to the payload:
  * `open("/dev/dsp")` returns the pipe;
  * the `ioctl` calls are answered like a sound card that plays 16-bit
    stereo at 44100 Hz, which empties its buffer in real time;
  * each mixed fragment goes into the pipe through a gain stage (`-G`;
    Allegro scales each voice down by the number of voices MUGEN reserves,
    so the raw mix is quiet).

Allegro's mixer and MIDI synthesizer are still MUGEN's own code. MUGEN now
finds a sound card at start-up (it prints `Initializing sound...ok`).
DOOM's sound effects play on its Allegro voices, and in `-m` mode MUGEN's
own sounds play too.

If the player stops (no sound server, a bad `-A` command), mugendoom prints
`audio player has exited: continuing without sound` and the game carries
on silently. If the player falls behind, audio is dropped rather than
slowing the game down.

**Music** is played by Allegro's DIGMID software synthesizer, which needs a
General MIDI patch set, `patches.dat`. DOOM's MUS songs are converted to
MIDI in memory and played with MUGEN's MIDI player. Without `patches.dat`
DOOM has sound effects but no music. The included `patches.dat` is made
from the TimGM6mb SoundFont (GPL-2.0, `third_party/TimGM6mb/`). To use
another General MIDI SoundFont, see `tools/make_patches.sh` (it needs a
32-bit build of Allegro 3.9.37).

## How it works

1. **Start.** `mugendoom` starts `mugen` under ptrace. The shipped
   executable is packed with UPX: its stub unpacks the game into a
   temporary file and executes it. At each exec the launcher compares a
   few bytes of the new image with those of MUGEN 2002.04.14. The game
   must match, or it is stopped.
2. **Inject.** Before the game has run a single instruction, the launcher
   makes it allocate memory at `0x5e000000` (an `mmap2` system call run
   inside the stopped process) and copies the payload there. The payload is
   the DOOM engine plus the glue code, embedded in `mugendoom`. Then it
   retargets these calls:

| Address | In | Original call | Becomes |
|---|---|---|---|
| `0x0809c5ff` | MUGEN's `main()` | `PlayCutscene(intro, "scene")` | `mugendoom_hook` (runs DOOM) |
| `0x08134a13` | Allegro `open_oss_device` | `open` | `dsp_open` (*) |
| `0x08134883`, `0x08134b37`, `0x08134b83`, `0x08134cb6`, `0x08134d76`, `0x08134d93`, `0x08134db0`, `0x08134fc2` | Allegro `oss_update`, `open_oss_device`, `oss_init` | `ioctl` | `dsp_ioctl` (*) |
| `0x081348ab` | Allegro `oss_update` | `write` | `dsp_write` (*) |

   (*) only when the sound device is emulated. Each site is checked to hold
   exactly the expected call before it is changed.

3. **Run.** The launcher detaches. MUGEN starts normally until its `main()`
   reaches the hooked call; `mugendoom_hook` then runs DOOM:
   * **video:** DOOM's 320x200 frame is converted into MUGEN's 320x240
     back buffer (stretched to the 4:3 picture DOOM was made for), then
     shown with MUGEN's `DrawToScreen`. So the window size, the `DoubleRes`
     filters and page flipping from `mugen.cfg` apply.
   * **keyboard:** Allegro's low-level keyboard callback (MUGEN's own is set
     aside while DOOM runs).
   * **sound and music:** Allegro voices and the MIDI player.
   * **C library:** the game's own built-in copy.
4. **Quit.** DOOM's Quit, and its fatal errors, return to the hook. The hook
   restores MUGEN's keyboard handler and volumes, then shuts MUGEN down the
   way its `main()` ends. With `-m`, it plays the intro instead and MUGEN
   carries on.

**Linking against the game.** The executable is not stripped. So the
payload has no library of its own: every function it does not define
(`malloc`, `fopen`, `play_midi`, `DrawToScreen`, …) resolves to the copy
inside the game. `tools/gen_syms.sh` takes their addresses from the
executable's own symbol table. The build stops if the payload uses any
game symbol that is not in the reviewed list `payload/game_imports.txt`.
`payload/libc_shim.c` supplies the few C library functions that the
game's 2002 C library lacks.

**Shutdown.** On quit, DOOM stops its sounds and music. The hook puts back
MUGEN's keyboard handler and volumes, and MUGEN's own shutdown closes the
sound device and stops Allegro's timer. Verified with `strace`: every
audio write completes, nothing touches the device after it is closed, all
threads exit normally, and the audio player reads to the end of the pipe
and exits by itself. MUGEN's threads are separate processes (LinuxThreads).
If the game ever dies abnormally, they are handed to the launcher (a
"child subreaper"), which ends them, so nothing is left running.

## Troubleshooting

| Message | Cause and fix |
|---|---|
| `cannot find the game (mugen) …` | Run `mugendoom` from the MUGEN folder, or use `-g DIR`. |
| `cannot find DOOM2.wad …` | Put `DOOM2.wad` in the MUGEN folder, or use `-i FILE`. |
| `… is not M.U.G.E.N beta 2002.04.14 for Linux` | Only that exact version is supported (other versions have their code at other addresses). |
| `ptrace is not permitted here …` | `sysctl kernel.yama.ptrace_scope` is 2 or 3 (needs 0 or 1), or mugendoom is being run under a debugger. |
| `cannot run ./mugen … IA32 emulation` | The kernel cannot run 32-bit programs. |
| `no audio player found …` / no sound | Install PipeWire's or PulseAudio's `pacat`, or `pw-cat` or `aplay`; or name a player with `-A`. |
| sound effects but no music | No `patches.dat` was found: put it next to the IWAD or `mugendoom`, or use `-p`. |
| sound too quiet / too loud | `-G N` (1 to 16), and DOOM's own volume menu. |
| `Wad file … doesn't have IWAD or PWAD id` | The `-i` file is not a WAD. |

`-v` shows every step.

## Source layout

| Path | What |
|---|---|
| `launcher/mugendoom.c` | the launcher: finds files, starts the game under ptrace, injects the payload, patches the calls, starts the audio player, cleans up |
| `payload/mugendoom_cfg.h` | the configuration block and header shared by launcher and payload |
| `payload/header.S` | the header at the start of the payload image |
| `payload/payload.ld` | linker script: the payload as one flat image at `0x5e000000` |
| `payload/mugen_glue.c` | the hook entry point; DOOM's keyboard, timing and quit handling |
| `payload/mugen_video.c` | DOOM's video interface on MUGEN's back buffer |
| `payload/mugen_sound.c` | DOOM's sound effects on Allegro voices |
| `payload/mugen_music.c` | DOOM's music on Allegro's MIDI player |
| `payload/dsp_emu.c` | the emulated `/dev/dsp` for Allegro's OSS driver |
| `payload/libc_shim.c` | C library functions the game's C library lacks |
| `payload/mugen_api.h` | the MUGEN and Allegro functions, variables and structures used |
| `payload/game_imports.txt` | the reviewed list of game symbols the payload uses |
| `compat/SDL_mixer.h` | empty header so that doomgeneric's `i_sound.c` compiles without SDL |
| `tools/gen_syms.sh` | the game's symbol table as a linker script |
| `tools/check_imports.sh` | the import check of the build |
| `tools/make_patches.sh` | SoundFont → `patches.dat` |
| `third_party/doomgeneric/` | the DOOM engine (GPL-2.0), unmodified |
| `third_party/TimGM6mb/` | the SoundFont `patches.dat` is made from (GPL-2.0) |
| `patches.dat` | the General MIDI patch set (GPL-2.0, from TimGM6mb) |

doomgeneric leaves out reading and writing DOOM's settings file. The build
compiles a copy of its `m_config.c` with those two functions switched back
on (`build/src/m_config.c`), so settings persist; the doomgeneric tree
itself stays untouched.

## Licenses

mugendoom is free software under the **GNU General Public License,
version 2 or any later version** (`COPYING`), as required
by the DOOM engine it contains.

* doomgeneric: GPL-2.0 (`third_party/doomgeneric/LICENSE`), based on id
  Software's DOOM source release and Chocolate Doom.
* `patches.dat` and its source `third_party/TimGM6mb/TimGM6mb.sf2`:
  GPL-2.0, © 2004 Tim Brechbill, © 2010 David Bolton.

Not included, and not covered by this license: M.U.G.E.N (© Elecbyte) and
DOOM II's game data (© id Software). Use your own copies, and respect their
licenses.

## Tested

On x86-64 Linux, with the game in a virtual X display (Xvfb), keys
injected with XTEST and the audio player replaced by a file:

* the installed layout (`make install`), with the game file mode 644
  (in-memory copy): DOOM found automatically; firing, moving, saving
  (F2) and loading, automap; settings written on quit and read on the
  next start; sound effects and music; exit 0;
* `-m`: MUGEN's info screen, title menu and menu navigation after DOOM;
  exit 0;
* `mugen.cfg` at 640x480 with `DoubleRes = 1`: DOOM through MUGEN's
  filter;
* errors and robustness:
  * a file that is not a WAD: DOOM's message, exit 1;
  * an executable that is not MUGEN 2002.04.14: refused;
  * ptrace refused: message, exit 126, no hang;
  * audio player gone: the game continues;
  * game killed mid-play: leftover processes ended;
  * no processes are left behind in any case.

Not supported: mouse, joystick, network play; the window title stays
MUGEN's (Allegro 3.9.37 cannot change it).
