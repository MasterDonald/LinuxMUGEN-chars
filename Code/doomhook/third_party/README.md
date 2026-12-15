# Third-party components

| Directory | What | License |
|---|---|---|
| `doomgeneric/` | the DOOM engine: [doomgeneric](https://github.com/ozkl/doomgeneric), commit `e257a09527062bfb986b6e5e0780839b6cbd5b71`, unmodified (based on id Software's DOOM source and Chocolate Doom) | GNU GPL version 2 (`doomgeneric/LICENSE`) |
| `TimGM6mb/` | the General MIDI SoundFont that `patches.dat` is made from | GNU GPL version 2 (`TimGM6mb/README.md`) |

Only part of doomgeneric is compiled (see `DG_SRC` in the Makefile); its
platform files for SDL, X11, Windows, etc. are not used.
