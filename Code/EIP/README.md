# eiphook

eiphook runs **M.U.G.E.N beta 2002.04.14 for Linux** (Elecbyte) with the
"EIP" hook. Nothing on disk is changed: the patches exist only in the
memory of the running game, and running `mugen` directly still gives the
original game.

What the hook does:

* **EIP replaces the other characters.** When EIP is in a match, on either
  side and in any team mode, every other character of that match is loaded
  from EIP's folder as the stand-in `1.def` instead of its own `.def`. The
  select screen and the VS screen still show the characters that were
  picked; when the round starts, the stand-in is in their place.
* **A character with `life = 0` can play.** EIP's `[Data] life` is 0.
  Without the hook, the engine crashes (SIGFPE, a division by zero) as soon
  as a round with such a character starts. With the hook, life 0 is not a
  KO when the character's maximum life is also 0, and the two places where
  the engine divides by the maximum life no longer crash. Every other
  character is KO'd at life 0 as usual.

## Requirements

* Linux on x86-64, with 32-bit (IA32) program support in the kernel, which
  is the default almost everywhere. The game itself is a 32-bit program.
* Your own copy of M.U.G.E.N beta 2002.04.14 for Linux: the `mugen`
  executable as Elecbyte shipped it, UPX-packed (sha256
  `c6edaee6b4ce6736f20cfbe9ce1e6e1104d30b6aaf124a52a1d60950be1fe4fc`). An
  executable that was unpacked with `upx -d` works too. Other versions are
  recognised and refused.
* The EIP character in `chars/EIP/`, with `EIP.def` and the stand-in
  `1.def` (and the files they use). They are not part of eiphook. Other
  names can be given with `-e`, `-d` and `-s`.
* Permission to use ptrace on your own processes. This is the default:
  `kernel.yama.ptrace_scope` 0 or 1 allows it; 2 and 3 do not.

To build:

* gcc with `-m32` support, which most x86-64 builds of gcc have. The
  payload includes no system headers and links no C library, so no 32-bit
  libraries are needed. If `make` reports that `-m32` is unsupported,
  install your distribution's multilib gcc (`gcc-multilib` on Debian and
  Ubuntu).
* GNU binutils (`ld`, `objcopy`) and `xxd` (usually shipped with vim).

## Quick start

    make
    make install GAMEDIR="/path/to/LINUX MUGEN 14.04.2002"
    cd "/path/to/LINUX MUGEN 14.04.2002"
    ./eiphook                         # the menus
    ./eiphook -- kfm EIP -s kfm       # quick match: kfm against EIP

`make install` only copies `eiphook` into the game folder. You can also
leave it anywhere and name the folder: `eiphook -g "/path/to/LINUX MUGEN 14.04.2002"`.

The game's `mugen` file does not need execute permission (some archives
lose it): eiphook then runs an in-memory copy. The same happens when the
game folder is on a filesystem mounted `noexec`.

## Usage

    eiphook [options] [--] [MUGEN arguments]

Everything after the options (or after `--`) is passed to MUGEN unchanged,
for example `p1 p2 -s stage` for a quick match.

| Option | Default | Meaning |
|---|---|---|
| `-g DIR` | current directory | game directory; MUGEN must run from it |
| `-b FILE` | `mugen` | the executable, relative to the game directory |
| `-e NAME` | `EIP` | EIP's folder under `chars/` |
| `-d FILE` | `EIP.def` | EIP's `.def` file; a character is EIP when both its folder and its `.def` match (ignoring case) |
| `-s FILE` | `1.def` | stand-in `.def`, loaded from EIP's folder |
| `-v` | | report what eiphook does |
| `-h` | | help |

Before starting the game, eiphook warns when `chars/<NAME>/<FILE>` for
`-d` or `-s` does not exist.

The exit status is the game's: 0 after a normal exit, 128 + n when the game
was ended by signal n. eiphook's own errors give 1, wrong options 2, and 126
when ptrace is not allowed.

Stopping: Esc in the menus, as usual. A SIGTERM, SIGHUP, SIGINT or SIGQUIT
sent to eiphook is passed on to the game, which then shuts down. If the game
has not ended 5 seconds later, eiphook kills it (see the Notes on why it can
get stuck).

## How it works

eiphook is a launcher with a small payload built into it.

1. It starts `mugen` under ptrace. The UPX 1.20 stub in the shipped file
   unpacks the game to a temporary file and execs it, so the game image
   appears at the second exec (the first one for an unpacked executable).
   At that exec, eiphook checks the code at all four patch sites. If any of
   them differs, the program is not this version of MUGEN: it is stopped
   and nothing is patched.
2. Before the game runs a single instruction, eiphook makes the game
   process call `mmap2` (it writes `int $0x80` at the entry point and
   single-steps it), which gives a read/write/execute page at `0x5e000000`.
   It copies the payload there, with the `-e`/`-d`/`-s` names filled in,
   restores the entry point, and patches the four sites through
   `/proc/<pid>/mem`.
3. It detaches. The game runs untraced, at full speed.
4. It waits for the game and passes its exit status on. eiphook is a "child
   subreaper": the game uses LinuxThreads, whose threads are separate
   processes; if the game dies abnormally, they are handed to eiphook,
   which ends them.

The four sites (addresses in the unpacked game image, whose sha256 is
`d9444262b577c9ff52aa72c3f42bef771fe1fa1342716c44f38858d0b0c409d1`; the
names are the game's own symbol names):

| Site | Function | Original | With the hook |
|---|---|---|---|
| `0x080b06a4` | `GameLoadAndCreateChars` | `call PlayerCacheLoad` | `call hook_cacheload` |
| `0x080b2580` | `PlayerUpdate` (KO check) | KO when `life < 1` | KO when `life < 0`, or `life == 0` and `lifemax != 0` |
| `0x08092303` | `GameRoundUpdate` | `life * 1000 / lifemax` | 0 when `lifemax` is 0 |
| `0x080964a2` | `GameLifeBarDraw` | divides by `lifemax` | divides by 1 when `lifemax` is 0 (empty bar) |

`hook_cacheload(charno)` (`payload.c`) is called whenever the game loads a
team member. It looks at both teams of the match. If EIP is in one of them
and `charno` is not EIP, it returns the stand-in, loaded with the game's own
`PlayerDefLoad("chars/EIP/", "1.def")`. Otherwise it calls the original
`PlayerCacheLoad`. The stand-in is loaded once and kept for later matches,
as the game's character cache keeps ordinary characters. It is kept outside
that cache, so the game never frees it. Every replaced character shares it.

The KO rule cannot simply accept life 0 for everyone: the engine keeps life
between 0 and the maximum, so then nobody could be KO'd, the stand-in
included (its `LifeSet -100` stops at 0). Only a character whose maximum
life is 0 is exempt.

## Troubleshooting

* **"ptrace is not permitted here"**: eiphook is running under a debugger
  or strace, or `kernel.yama.ptrace_scope` is 2 or 3. Check it with
  `sysctl kernel.yama.ptrace_scope`.
* **"… is not M.U.G.E.N beta 2002.04.14 for Linux"**: a different version or
  a modified executable. The hook only knows this one version.
* **"cannot run ./mugen: Exec format error"**: the kernel lacks 32-bit
  program support (IA32 emulation).
* **"Can't open 1.def / Error loading p1"** at the start of a match with
  EIP: the stand-in `.def` is missing from EIP's folder (see `-s`).
* **EIP is not recognised** (other characters are not replaced): check the
  folder and `.def` names with `-e` and `-d`, or run with `-v` and read the
  warnings.

## Source layout

| File | Contents |
|---|---|
| `eiphook.c` | the launcher (x86-64): options, ptrace, injection, waiting |
| `eiphook_cfg.h` | definitions shared by the launcher and the payload |
| `payload_stubs.S` | payload: header table and the three life-0 stubs (i386) |
| `payload.c` | payload: the character-load hook (i386, freestanding) |
| `payload.ld` | linker script: flat image at `0x5e000000`, header first |
| `Makefile` | builds the payload, embeds it (`xxd -i`) and builds the launcher |

## Notes

* The debug window may show warnings during matches with EIP, such as
  "changed to invalid state 5030 / 7777 / 180". They come from the stand-in
  `1.def`, which has no `stcommon` file, so the common states do not exist.
  They are not caused by the hook.
* EIP's teammates are replaced too: they are characters that are not EIP.
* EIP against EIP: nothing is replaced, neither side can be KO'd, and the
  round ends on time.
* Turns mode: between rounds the engine computes each team's
  `life / lifemax` in floating point. For a team with EIP that is 0/0, an
  invalid value but no crash (floating-point errors do not trap here). It
  only feeds the other team's life refill, which the engine keeps between 0
  and the maximum. This is not patched; turns-mode matches run normally.
* The game handles stop signals with Allegro's handler, which shuts the
  game down. When the signal reaches the whole process group, as Ctrl-C in
  a terminal does, it also reaches the game's thread processes. The
  original game then usually crashes inside that shutdown ("Shutting down
  Allegro due to signal #11"), with or without eiphook. Occasionally it
  hangs instead; eiphook kills it after 5 seconds. The game still ends
  either way. Esc from the menus avoids all this.
* The hook does not touch saved data, configuration or any file.

## Tested

On Linux 7.3 (x86-64), under Xvfb with the game's 320×240 window:

* Quick matches `kfm EIP`, `EIP kfm`, `D-Donald EIP`: the stand-in takes
  the opponent's place and is KO'd at once, EIP wins, several matches in a
  row.
* Arcade from the menus with EIP: the VS screen shows the picked opponent,
  the fight is against the stand-in, and the next match reuses it.
* Team Arcade, Simul (kfm and EIP against two CPU characters): all three
  other members are the stand-in.
* Team Arcade, Turns (EIP and kfm against a two-member team): every round
  is won, the match ends normally and the next match (EIP against EIP)
  starts.
* No EIP in the match (`kfm Gautama`, `abomb D-Donald`): the real
  characters are loaded, and life 0 is a normal KO.
* `-s nothere.def`: the engine's own error, "Can't open nothere.def / Error
  loading p1".
* The unpacked executable (`-b`): hooked at its first exec.
* `mugen` without execute permission: runs from an in-memory copy.
* Another program as `-b`: refused. Under strace: refused with the ptrace
  message, status 126.
* SIGTERM, SIGHUP, SIGINT to eiphook; SIGTERM and SIGINT to the whole
  process group; SIGSEGV to the game; Ctrl-Z during the injection: in every
  case the game ended or was handled as described above, and no process
  was left behind.
