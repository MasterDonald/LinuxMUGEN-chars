/*
 * eiphook_cfg.h -- definitions shared by the launcher and the payload.
 *
 * The launcher (eiphook.c) is an x86-64 program; the payload
 * (payload_stubs.S, payload.c) is i386 code that runs inside the game. Both
 * include this file, so everything here must mean the same thing to both
 * compilers: the structures use only fixed-size char arrays and 32-bit
 * unsigned ints, whose size and alignment are the same with -m32 and -m64.
 *
 * The assembler (payload_stubs.S) includes it too: it sees only the
 * macros, not the structures.
 */
#ifndef EIPHOOK_CFG_H
#define EIPHOOK_CFG_H

/* Address at which the launcher maps the payload inside the game. It is
 * free in the game's address space: the game is a static program whose
 * image ends at 0x082d8904, its heap grows up from there, and the kernel
 * places its other mappings (memory blocks, thread stacks) top-down from
 * just below the stack, near 0xf7000000. The payload is mapped with
 * MAP_FIXED_NOREPLACE, so a clash would be reported, never overwrite
 * anything. Must match the address in payload.ld. */
#define PAYLOAD_BASE    0x5e000000u

/* First four bytes of the payload image. */
#define EIPHOOK_MAGIC   "EIPH"

/* Layout version of struct eiphook_header. The launcher refuses a payload
 * with another version (only possible when the two were built from
 * different sources). */
#define EIPHOOK_VERSION 2

/* Size of each name in struct eiphook_cfg, terminating NUL included. */
#define EIPHOOK_NAMELEN 64

#ifndef __ASSEMBLER__

/* The hook's settings. The payload holds a default copy; the launcher
 * overwrites it with the command-line values before the game runs. */
struct eiphook_cfg {
    char eip_folder[EIPHOOK_NAMELEN]; /* EIP's folder under chars/ ("EIP") */
    char eip_def[EIPHOOK_NAMELEN];    /* EIP's .def file name ("EIP.def") */
    char stub_def[EIPHOOK_NAMELEN];   /* stand-in .def, in EIP's folder ("1.def") */
};

/* Table at the very start of the payload image (payload_stubs.S). Every
 * field after `version` is an absolute address inside the image. */
struct eiphook_header {
    char         magic[4];             /* EIPHOOK_MAGIC, not NUL-terminated */
    unsigned int version;              /* EIPHOOK_VERSION */
    unsigned int hook_cacheload;       /* target of the call at site 1 */
    unsigned int ko_check_stub;        /* target of the jmp at site 2 */
    unsigned int roundupdate_div_stub; /* target of the call at site 3 */
    unsigned int lifebar_lifemax_stub; /* target of the call at site 4 */
    unsigned int cfg;                  /* struct eiphook_cfg */
    unsigned int end;                  /* end of the image, .bss included */
};

_Static_assert(sizeof(struct eiphook_cfg) == 3 * EIPHOOK_NAMELEN,
               "struct eiphook_cfg must have no padding");
_Static_assert(sizeof(struct eiphook_header) == 32,
               "struct eiphook_header must be 32 bytes on both architectures");

#endif /* !__ASSEMBLER__ */

#endif /* EIPHOOK_CFG_H */
