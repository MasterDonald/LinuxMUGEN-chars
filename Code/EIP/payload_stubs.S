/*
 * payload_stubs.S -- header table and assembly stubs of the eiphook payload.
 *
 * The payload is i386 code that the launcher (eiphook.c) copies into the
 * running game at PAYLOAD_BASE. This file holds:
 *
 *   - the header table the launcher reads to find everything in the image
 *     (layout: struct eiphook_header in eiphook_cfg.h);
 *   - three stubs that replace single instructions of the game. They are
 *     written in assembly because each must leave every register exactly as
 *     the game expects it after the instruction it replaces.
 *
 * The C part of the payload, the character-load hook, is in payload.c.
 *
 * All addresses are those of the game image of M.U.G.E.N beta 2002.04.14
 * for Linux, after UPX has unpacked it (sha256 of the unpacked image:
 * d9444262b577c9ff52aa72c3f42bef771fe1fa1342716c44f38858d0b0c409d1). The
 * game is not stripped; function names are its own symbol names. Offsets
 * into the player structure:
 *
 *     0x160   life       (int, kept within 0..lifemax by the engine)
 *     0x164   lifemax    (int, the character's [Data] life)
 *
 * How the stubs are entered: the launcher writes a 5-byte `call stub` (or
 * `jmp stub`) over the replaced instruction(s) and fills the rest of the
 * replaced bytes with nops. A called stub runs on the game's stack with
 * its return address pushed, and returns to the byte after the call, which
 * is a nop or the next original instruction. None of the replaced
 * instructions use %esp, and the instructions that follow do not read the
 * flags, so the stubs are free to change them. No other code jumps into
 * the replaced bytes (checked against the whole disassembly).
 */
#include "eiphook_cfg.h"

/* PlayerUpdate (0x080b1bf0): the two continuations of the KO check */
        .set KO_SITE_ALIVE, 0x080b26ba  /* not KO'd: tests the alive flag, goes on */
        .set KO_SITE_DEAD,  0x080b258e  /* KO'd: alive flag, KO sound, state 5030 */

/* ---------------------------------------------------------------------
 * Header table: must be the first bytes of the image (payload.ld puts
 * section .header first).
 * --------------------------------------------------------------------- */
        .section .header,"ax"
        .globl  payload_header
payload_header:
        .ascii  EIPHOOK_MAGIC           /* magic (4 bytes, no NUL) */
        .long   EIPHOOK_VERSION         /* header layout version */
        .long   hook_cacheload          /* payload.c; called from 0x080b06a4 */
        .long   ko_check_stub           /* jumped to from 0x080b2580 (14 bytes) */
        .long   roundupdate_div_stub    /* called from 0x08092303 (6 bytes) */
        .long   lifebar_lifemax_stub    /* called from 0x080964a2 (6 bytes) */
        .long   cfg                     /* struct eiphook_cfg, filled by the launcher */
        .long   __payload_end           /* end of the image, .bss included */

        .text

/* ---------------------------------------------------------------------
 * KO check, PlayerUpdate. Original code at 0x080b2580 (14 bytes, %ebx =
 * the player):
 *
 *     mov  0x160(%ebx),%ecx     ; ecx = life
 *     test %ecx,%ecx
 *     jg   0x080b26ba           ; life > 0: alive
 *                               ; 0x080b258e: life <= 0: KO
 *
 * The launcher replaces it with `jmp ko_check_stub` and 9 nops. New rule:
 * life 0 is not a KO when lifemax is also 0, i.e. for a character whose
 * [Data] life is 0, such as EIP. The engine keeps life within 0..lifemax,
 * so every other character still dies at 0: accepting life 0 for everyone
 * would make every character immortal, the stand-in included.
 *
 * Both continuations get %ecx = life, as in the original.
 * --------------------------------------------------------------------- */
        .globl  ko_check_stub
ko_check_stub:
        mov     0x160(%ebx),%ecx        /* ecx = life */
        test    %ecx,%ecx
        jg      KO_SITE_ALIVE           /* life > 0: alive */
        jl      KO_SITE_DEAD            /* life < 0: KO (cannot normally happen) */
        cmpl    $0,0x164(%ebx)          /* life == 0: KO unless lifemax == 0 */
        je      KO_SITE_ALIVE
        jmp     KO_SITE_DEAD

/* ---------------------------------------------------------------------
 * GameRoundUpdate, 0x08092303 (6 bytes, %esi = the player):
 *
 *     idivl 0x164(%esi)         ; edx:eax / lifemax: life * 1000 / lifemax
 *
 * Computed every frame for each member of both teams: the team's average
 * life in thousandths of lifemax, used to judge the round. With lifemax 0
 * the division raises SIGFPE: this is the crash that ends the game as soon
 * as a round with EIP starts when the hook is not installed. The launcher
 * replaces it with `call roundupdate_div_stub` and a nop. With lifemax 0
 * the result (quotient in %eax, remainder in %edx) is 0: the character's
 * life is 0 too, so its ratio is 0.
 * --------------------------------------------------------------------- */
        .globl  roundupdate_div_stub
roundupdate_div_stub:
        cmpl    $0,0x164(%esi)
        je      1f
        idivl   0x164(%esi)             /* the original instruction */
        ret
1:      xorl    %eax,%eax
        xorl    %edx,%edx
        ret

/* ---------------------------------------------------------------------
 * GameLifeBarDraw, 0x080964a2 (6 bytes, %eax = the player):
 *
 *     mov 0x164(%eax),%eax      ; eax = lifemax
 *
 * The value is stored and then only used as the divisor of the two
 * `idivl` that compute the length of the life bar (displayed life * bar
 * width / lifemax). The launcher replaces it with `call
 * lifebar_lifemax_stub` and a nop. A lifemax of 0 is turned into 1: the
 * displayed life of such a character is 0, so its bar is drawn empty.
 * --------------------------------------------------------------------- */
        .globl  lifebar_lifemax_stub
lifebar_lifemax_stub:
        movl    0x164(%eax),%eax        /* the original instruction */
        testl   %eax,%eax
        jnz     1f
        movl    $1,%eax
1:      ret

        .section .note.GNU-stack,"",@progbits
