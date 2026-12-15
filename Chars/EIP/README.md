# Rias Gremory Secretary - "EIP"
## Overview
This is my very first secretary tier character, since LINUXMUGEN's code regions are a bit annoying this
char will serve as a little starting point on how external manipulation via hooking can be used for some basic
stuff. This character has been inspired by ydccdy's Akane Inuwaka Secretary.

## Effects
EIP patches the engine for the following two effects:

- Allow for life=0: In order to "force" the user to use the hook, giving a SIGFPE crash (0 divided by 0) if EIP is run normally.
- Enemy replacer: SuperNull simulation, modifies the cache processing in order to load a dummy (1.def) instead of the enemy.

As a little quirk the latter only runs when EIP is selected so it doesn't give that "permanent" change.

## Plug n play
- Drag `eiphook` within the dir that has the `mugen` ELF file.
- Add EIP as any other normal character
- Run `eiphook`

## Additional parameters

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
