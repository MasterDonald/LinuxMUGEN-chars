/*
 * header.S -- the header at the start of the payload image.
 *
 * The linker script (payload/payload.ld) places this section first, at
 * PAYLOAD_BASE. The launcher reads it from its embedded copy of the image to
 * find the payload's entry points and the configuration block it must fill
 * in. Its layout is struct mugendoom_header (payload/mugendoom_cfg.h); the
 * fields must stay in the same order.
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#include "mugendoom_cfg.h"

        .section .header,"ax"
        .globl  payload_header
payload_header:
        .ascii  MUGENDOOM_MAGIC         /* magic */
        .long   MUGENDOOM_VERSION       /* version */
        .long   mugendoom_hook          /* hook_entry (mugen_glue.c) */
        .long   mugendoom_cfg           /* cfg        (mugen_glue.c) */
        .long   dsp_open                /* dsp_open   (dsp_emu.c) */
        .long   dsp_ioctl               /* dsp_ioctl  (dsp_emu.c) */
        .long   dsp_write               /* dsp_write  (dsp_emu.c) */
        .long   __payload_end           /* end        (payload.ld) */

        .section .note.GNU-stack,"",@progbits
