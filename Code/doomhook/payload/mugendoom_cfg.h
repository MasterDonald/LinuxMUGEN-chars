/*
 * mugendoom_cfg.h -- the contract between the launcher and the payload.
 *
 * mugendoom is two programs built from one source tree:
 *
 *   launcher/mugendoom.c  an ordinary x86-64 Linux program. It starts the
 *                         MUGEN executable, injects the payload into it and
 *                         redirects a few calls (see that file).
 *   payload/              a flat i386 image (the DOOM engine plus glue code)
 *                         that runs inside the MUGEN process at PAYLOAD_BASE.
 *
 * They share only what is in this header:
 *
 *   struct mugendoom_header  at the very start of the payload image. It
 *                            tells the launcher where the payload's entry
 *                            points and its configuration block are.
 *   struct mugendoom_cfg     the configuration block. The launcher fills it
 *                            in (paths, options, the audio pipe) before it
 *                            writes the image into the game.
 *
 * The same header is compiled for x86-64 (launcher), i386 (payload C code)
 * and the assembler (payload/header.S), so:
 *   - the structures contain only fixed-size members (char arrays, int,
 *     unsigned int), which have the same size and layout on both ABIs; the
 *     static assertions below check this on every build;
 *   - everything except the #defines is hidden from the assembler.
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#ifndef MUGENDOOM_CFG_H
#define MUGENDOOM_CFG_H

/* Address at which the launcher maps the payload inside the game. It must
 * match the link address in payload/payload.ld. MUGEN never uses this
 * area: its heap grows up from about 0x08300000 and its mmap() area grows
 * down from about 0xf7000000. */
#define PAYLOAD_BASE      0x5e000000u

#define MUGENDOOM_MAGIC   "DMHK"   /* first 4 bytes of the payload image */
#define MUGENDOOM_VERSION 3        /* bump when either structure changes */

#define MUGENDOOM_PATHLEN 1024     /* room for one absolute path */
#define MUGENDOOM_ARGSLEN 2048     /* room for all extra DOOM arguments */
#define MUGENDOOM_MAXARGS 56       /* most extra DOOM arguments accepted */

#ifndef __ASSEMBLER__

/* Filled in by the launcher, read by the payload. */
struct mugendoom_cfg {
    char iwad[MUGENDOOM_PATHLEN];     /* absolute path of the IWAD (DOOM2.wad) */
    char datadir[MUGENDOOM_PATHLEN];  /* absolute directory for DOOM's settings
                                         and savegames (DOOM chdir()s there) */
    char args[MUGENDOOM_ARGSLEN];     /* extra DOOM command-line arguments,
                                         stored one after the other, each
                                         terminated by a NUL byte */
    int  nargs;                       /* number of strings in args */
    int  return_to_mugen;             /* 1: after DOOM, continue into MUGEN */
    int  verbose;                     /* 1: the payload logs what it does */
    int  audio_fd;                    /* -1: no sound emulation; otherwise the
                                         game's file descriptor for the write
                                         end of the audio pipe (dsp_emu.c) */
    int  audio_gain;                  /* 1..16: gain of the emulated sound
                                         device's output (dsp_emu.c) */
};

/* At offset 0 of the payload image (payload/header.S). All addresses are
 * absolute addresses inside the game process. */
struct mugendoom_header {
    char         magic[4];            /* MUGENDOOM_MAGIC */
    unsigned int version;             /* MUGENDOOM_VERSION */
    unsigned int hook_entry;          /* mugendoom_hook(): replaces the call to
                                         PlayCutscene in MUGEN's main() */
    unsigned int cfg;                 /* the struct mugendoom_cfg in the image */
    unsigned int dsp_open;            /* replaces open() in Allegro's OSS driver */
    unsigned int dsp_ioctl;           /* replaces ioctl() in Allegro's OSS driver */
    unsigned int dsp_write;           /* replaces write() in Allegro's OSS driver */
    unsigned int end;                 /* end of the image including .bss: the
                                         launcher maps this much memory */
};

/* Same layout for the launcher (x86-64) and the payload (i386). */
_Static_assert(sizeof(struct mugendoom_cfg) ==
               2 * MUGENDOOM_PATHLEN + MUGENDOOM_ARGSLEN + 5 * 4,
               "struct mugendoom_cfg must not contain padding");
_Static_assert(sizeof(struct mugendoom_header) == 8 * 4,
               "struct mugendoom_header must not contain padding");

#endif /* !__ASSEMBLER__ */
#endif /* MUGENDOOM_CFG_H */
