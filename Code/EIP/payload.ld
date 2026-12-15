/*
 * payload.ld -- linker script of the payload.
 *
 * Produces one flat image linked at PAYLOAD_BASE (eiphook_cfg.h), the
 * address where the launcher maps it inside the game. The header table
 * (section .header, payload_stubs.S) comes first, so the launcher finds it
 * at offset 0 of the image. `objcopy -O binary` then turns the ELF file
 * into the raw bytes that are embedded in the launcher.
 *
 * .bss is not part of the raw image: it lies past its end, inside the
 * memory the launcher maps (header field `end`, symbol __payload_end),
 * which starts zero-filled.
 */
OUTPUT_FORMAT("elf32-i386")
OUTPUT_ARCH(i386)
ENTRY(payload_header)
SECTIONS
{
    . = 0x5e000000;                     /* PAYLOAD_BASE */
    .text   : { KEEP(*(.header)) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data   : { *(.data .data.*) }
    .bss    : { *(.bss .bss.*) *(COMMON) }
    __payload_end = .;
    /* nothing that needs a dynamic loader or an unwinder */
    /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame*) *(.got*) *(.plt*) }
}
