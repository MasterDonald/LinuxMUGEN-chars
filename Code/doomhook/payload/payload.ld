/*
 * payload.ld -- linker script of the payload: one flat i386 image.
 *
 * The image is linked to run at PAYLOAD_BASE (payload/mugendoom_cfg.h) and
 * is turned into a raw binary (objcopy -O binary) that the launcher embeds
 * and copies into the game. Order: the header (header.S) first, then code,
 * read-only data, data. .bss is not part of the binary; the launcher maps
 * zeroed memory up to __payload_end, which covers it.
 *
 * The payload is not linked against any library. Every symbol it does not
 * define itself (malloc, fopen, Allegro's play_midi, MUGEN's DrawToScreen,
 * ...) resolves to the copy inside the MUGEN executable, through the
 * PROVIDE() list that tools/gen_syms.sh generates from the executable's own
 * symbol table (build/mugen_syms.ld, included here). The build checks that
 * list against payload/game_imports.txt (tools/check_imports.sh).
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
OUTPUT_FORMAT("elf32-i386")
OUTPUT_ARCH(i386)
ENTRY(payload_header)
INCLUDE mugen_syms.ld
SECTIONS
{
    . = 0x5e000000;     /* PAYLOAD_BASE */
    .text   : { KEEP(*(.header)) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data   : { *(.data .data.*) }
    .bss    : { *(.bss .bss.*) *(COMMON) }
    __payload_end = .;
    /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame*) *(.got*) *(.plt*) }
}
