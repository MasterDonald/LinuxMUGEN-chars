/*
 * mugen_glue.c -- runs DOOM inside MUGEN: the hook entry point and the
 * platform layer of the DOOM engine.
 *
 * The DOOM engine is doomgeneric (third_party/doomgeneric), a portable
 * version of id Software's source code that leaves everything
 * platform-specific to a few functions: DG_Init, DG_GetKey, DG_GetTicksMs,
 * DG_SleepMs, DG_DrawFrame and DG_SetWindowTitle (doomgeneric.h), plus the
 * video, sound and music modules. This payload implements all of them on
 * top of what MUGEN has already set up:
 *
 *   video    mugen_video.c: DOOM's frame goes into MUGEN's back buffer and
 *            is shown with MUGEN's own DrawToScreen()
 *   input    this file: Allegro's low-level keyboard callback
 *   sound    mugen_sound.c: Allegro voices on MUGEN's digital sound driver
 *   music    mugen_music.c: Allegro's MIDI player on MUGEN's MIDI driver
 *   time     this file: the monotonic clock (libc_shim.c)
 *   libc     the game's own C library (payload.ld, libc_shim.c)
 *
 * How DOOM is started and stopped:
 *
 *   MUGEN's main() initialises everything (GameInit: mugen.cfg, the X11
 *   window, the 320x240 back buffer, keyboard, timer, sound, MIDI) and then
 *   plays the intro storyboard with PlayCutscene(). The launcher replaces
 *   that one call with a call to mugendoom_hook() below, which runs DOOM.
 *
 *   DOOM never returns by itself: doomgeneric's I_Quit() runs the exit
 *   functions registered with I_AtExit() and returns to the menu code, and
 *   I_Error() ends with exit(). The hook regains control in both cases with
 *   __builtin_setjmp/__builtin_longjmp: quit_handler() is the first exit
 *   function registered, so it runs last, after DOOM has saved its settings
 *   and shut its sound down; and exit() is redefined here (only the
 *   payload's own calls reach this definition; the game keeps its own).
 *
 *   Back in the hook, MUGEN's keyboard handler and volumes are restored and
 *   MUGEN is shut down the way its main() ends; or, with the launcher's -m
 *   option, the intro is played after all and MUGEN carries on normally.
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mugen_api.h"
#include "mugendoom_cfg.h"

#include "doomgeneric.h"
#include "doomkeys.h"
#include "i_system.h"
#include "m_controls.h"

void mugen_sound_stop_all(void);        /* mugen_sound.c */
void mugen_music_stop_all(void);        /* mugen_music.c */

/* The configuration block. The launcher writes the payload image with this
 * block filled in, so it must be in .data (part of the image), not in .bss
 * (zero-filled memory after it). */
struct mugendoom_cfg mugendoom_cfg __attribute__((section(".data"))) = { .audio_fd = -1 };

static void *quit_jmp[5];               /* __builtin_setjmp buffer */
static int quit_status;                 /* 0: player quit; 1: DOOM error */

/* Message on stderr; with "always" 0, only when the launcher's -v is on. */
static void hooklog(int always, const char *fmt, ...)
{
    va_list ap;
    if (!always && !mugendoom_cfg.verbose)
        return;
    va_start(ap, fmt);
    fputs("[mugendoom] ", stderr);
    vfprintf(stderr, fmt, ap);
    fputs("\n", stderr);
    va_end(ap);
}

/* ======================================================================
 * Leaving DOOM
 * ====================================================================== */

/* Jumps back into run_doom(), whatever DOOM was doing. */
static void __attribute__((noreturn, noinline)) leave_doom(int status)
{
    quit_status = status;
    __builtin_longjmp(quit_jmp, 1);
}

/* exit() for the DOOM engine. I_Error() ends with exit(-1). This definition
 * binds only the payload's own calls; the game's code was linked long ago
 * against the game's exit(), which the hook calls as mugen_exit(). */
void exit(int status)
{
    leave_doom(status ? 1 : 0);
}

/* Registered first with I_AtExit() (in DG_Init), so I_Quit() runs it last:
 * after DOOM has saved default.cfg and shut its sound down. Not run on
 * errors (run_on_error false): I_Error() calls exit() instead. */
static void quit_handler(void)
{
    leave_doom(0);
}

/* ======================================================================
 * Keyboard
 * ====================================================================== */

/* Allegro calls key_callback() from its own input thread (a separate
 * process under the LinuxThreads library the game uses), and DOOM reads the
 * keys from the main thread with DG_GetKey(). A ring buffer with one
 * producer and one consumer needs no lock: each side writes only its own
 * index, and the compiler barriers keep the data write before the index
 * update (x86 keeps stores in order). */
#define KQ_SIZE 256                     /* power of two */
static volatile unsigned char kq[KQ_SIZE];
static volatile unsigned int kq_write;  /* written by key_callback only */
static volatile unsigned int kq_read;   /* written by DG_GetKey only */

static void key_callback(int scancode)
{
    unsigned int w = kq_write;
    if (((w + 1) & (KQ_SIZE - 1)) == kq_read)
        return;                         /* full: drop the key */
    kq[w] = (unsigned char)scancode;
    __asm__ __volatile__("" ::: "memory");
    kq_write = (w + 1) & (KQ_SIZE - 1);
}

/* Allegro 3.9.37 key code (KEY_A = 1 ... KEY_CAPSLOCK = 114) -> DOOM key
 * code (doomkeys.h; letters, digits and punctuation are their ASCII
 * characters). Both Shift, Ctrl and Alt keys map to DOOM's single Shift,
 * Ctrl and Alt. 0: key not used by DOOM. */
static unsigned char allegro_to_doom(int k)
{
    static const unsigned char tbl[115] = {
        [1] = 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm',
        'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z',
        [27] = '0', '1', '2', '3', '4', '5', '6', '7', '8', '9',
        [37] = KEYP_0, KEYP_1, KEYP_2, KEYP_3, KEYP_4, KEYP_5, KEYP_6,
        KEYP_7, KEYP_8, KEYP_9,
        [47] = KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7,
        KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
        /* ESC TILDE MINUS EQUALS BACKSPACE TAB OPENBRACE CLOSEBRACE ENTER
         * COLON QUOTE BACKSLASH BACKSLASH2 COMMA STOP SLASH SPACE */
        [59] = KEY_ESCAPE, '`', KEY_MINUS, KEY_EQUALS, KEY_BACKSPACE, KEY_TAB,
        '[', ']', KEY_ENTER, ';', '\'', '\\', '\\', ',', '.', '/', ' ',
        [76] = KEY_INS, KEY_DEL, KEY_HOME, KEY_END, KEY_PGUP, KEY_PGDN,
        KEY_LEFTARROW, KEY_RIGHTARROW, KEY_UPARROW, KEY_DOWNARROW,
        /* SLASH_PAD ASTERISK MINUS_PAD PLUS_PAD DEL_PAD ENTER_PAD PRTSCR PAUSE */
        [86] = KEYP_DIVIDE, KEYP_MULTIPLY, KEYP_MINUS, KEYP_PLUS, KEYP_PERIOD,
        KEYP_ENTER, KEY_PRTSCR, KEY_PAUSE,
        /* LSHIFT RSHIFT LCONTROL RCONTROL ALT ALTGR LWIN RWIN MENU SCRLOCK
         * NUMLOCK CAPSLOCK */
        [103] = KEY_RSHIFT, KEY_RSHIFT, KEY_RCTRL, KEY_RCTRL, KEY_RALT,
        KEY_RALT, 0, 0, 0, KEY_SCRLCK, KEY_NUMLOCK, KEY_CAPSLOCK,
    };
    return (k > 0 && k < (int)sizeof tbl) ? tbl[k] : 0;
}

/* doomgeneric: returns 1 and the next key event, or 0 when there is none. */
int DG_GetKey(int *pressed, unsigned char *doomkey)
{
    while (kq_read != kq_write) {
        __asm__ __volatile__("" ::: "memory");
        unsigned char sc = kq[kq_read];
        kq_read = (kq_read + 1) & (KQ_SIZE - 1);
        unsigned char k = allegro_to_doom(sc & 0x7f);
        if (!k)
            continue;
        *pressed = !(sc & 0x80);
        *doomkey = k;
        return 1;
    }
    return 0;
}

/* ======================================================================
 * Time
 * ====================================================================== */

static long long t0_us;

/* doomgeneric: milliseconds since DG_Init(). DOOM runs 35 tics per second
 * from this clock, so it must never go backwards: the monotonic clock is
 * not affected by changes of the system time. */
uint32_t DG_GetTicksMs(void)
{
    return (uint32_t)((mugendoom_monotonic_us() - t0_us) / 1000);
}

void DG_SleepMs(uint32_t ms)
{
    usleep(ms * 1000);
}

/* ======================================================================
 * The rest of doomgeneric's platform interface
 * ====================================================================== */

/* Called once by doomgeneric_Create(), before the engine starts. */
void DG_Init(void)
{
    t0_us = mugendoom_monotonic_us();
    I_AtExit(quit_handler, false);      /* first entry: runs last in I_Quit */

    /* Original DOOM's key bindings. doomgeneric's defaults use private key
     * codes for fire, use and strafe; these are the ones the original game
     * and its default.cfg use. A saved default.cfg overrides them. */
    key_fire = KEY_RCTRL;
    key_use = ' ';
    key_strafe = KEY_RALT;
    key_speed = KEY_RSHIFT;
    key_strafeleft = ',';
    key_straferight = '.';
}

void DG_DrawFrame(void)
{
    /* nothing: mugen_video.c presents each frame in I_FinishUpdate() */
}

void DG_SetWindowTitle(const char *title)
{
    (void)title;                        /* Allegro 3.9.37 cannot set it */
}

/* ======================================================================
 * The hook
 * ====================================================================== */

/* Volume to restore: Allegro reports -1 for "never set" (full volume), but
 * set_volume(-1) means "leave unchanged". */
static int restore_volume(int v)
{
    return v < 0 ? 255 : v;
}

/* Runs DOOM until the player quits or DOOM stops with an error, then puts
 * back what DOOM changed in MUGEN's state. */
static void run_doom(void)
{
    static char *argv[MUGENDOOM_MAXARGS + 8];
    static char cwd[1024];
    int argc = 0;

    /* DOOM's command line: the IWAD, no GUI error boxes, then the extra
     * arguments given to the launcher. */
    argv[argc++] = "doom";
    argv[argc++] = "-iwad";
    argv[argc++] = mugendoom_cfg.iwad;
    argv[argc++] = "-nogui";
    const char *a = mugendoom_cfg.args;
    for (int i = 0; i < mugendoom_cfg.nargs && argc < MUGENDOOM_MAXARGS + 4; i++) {
        argv[argc++] = (char *)a;
        a += strlen(a) + 1;
    }
    argv[argc] = NULL;

    /* DOOM keeps default.cfg and its savegames in the current directory. */
    if (!getcwd(cwd, sizeof cwd))
        cwd[0] = '\0';
    if (mugendoom_cfg.datadir[0] && chdir(mugendoom_cfg.datadir) != 0)
        hooklog(1, "cannot enter %s: DOOM keeps its settings in the game directory",
                mugendoom_cfg.datadir);

    /* State to restore afterwards. Static, so that it survives the longjmp
     * whatever the compiler kept in registers. */
    static int saved_digi, saved_midi;
    static void (*saved_kbcb)(int);
    saved_digi = _digi_volume;
    saved_midi = _midi_volume;
    saved_kbcb = keyboard_lowlevel_callback;
    keyboard_lowlevel_callback = key_callback;
    hooklog(0, "starting DOOM with %s", mugendoom_cfg.iwad);

    if (__builtin_setjmp(quit_jmp) == 0) {
        doomgeneric_Create(argc, argv);         /* starts the engine */
        for (;;)
            doomgeneric_Tick();                 /* never returns */
    }

    /* Here after leave_doom(). DOOM has normally stopped its sounds and
     * music already (S_Shutdown); these make sure of it after an error. */
    hooklog(0, "DOOM ended (%s)", quit_status ? "error" : "quit");
    mugen_sound_stop_all();
    mugen_music_stop_all();
    keyboard_lowlevel_callback = saved_kbcb;
    clear_keybuf();
    set_volume(restore_volume(saved_digi), restore_volume(saved_midi));
    if (cwd[0])
        chdir(cwd);
}

/* Called by MUGEN's main() instead of PlayCutscene(intro, "scene"); same
 * arguments and return type. */
int mugendoom_hook(char *file, char *label)
{
    run_doom();
    if (mugendoom_cfg.return_to_mugen) {
        hooklog(0, "continuing into MUGEN");
        W_Cls(0);                       /* clear DOOM's last frame */
        return PlayCutscene(file, label);
    }
    /* End MUGEN the way its main() ends, then exit with DOOM's status. */
    EB_GUIDeInit();
    GameDeInit(0);
    mugen_exit(quit_status);
}
