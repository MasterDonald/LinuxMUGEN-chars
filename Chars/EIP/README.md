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
