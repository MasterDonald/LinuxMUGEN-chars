/*
 * mugen_api.h -- the parts of MUGEN the payload uses directly.
 *
 * The MUGEN beta 2002.04.14 executable for Linux is statically linked and
 * not stripped: it contains Elecbyte's engine, the Allegro 3.9.37 library
 * and the GNU C library 2.2.4, each function under its own name. The payload
 * calls those functions by name; tools/gen_syms.sh reads their addresses
 * from the executable's symbol table, and the linker resolves the names
 * declared here (and the C library calls of the DOOM engine) to them.
 *
 * Declared here are the engine and Allegro functions and variables the glue
 * code uses, with the structure layouts it needs:
 *   - Allegro 3.9.37 structures, as in that version's allegro.h. Only the
 *     members that are accessed matter, but their offsets must be exact.
 *   - Elecbyte engine functions and fields of the engine's global block,
 *     found by reverse engineering the executable.
 * C library functions come from the normal system headers instead (their
 * ABI is unchanged since glibc 2.2.4; payload/libc_shim.c covers the
 * exceptions).
 *
 * Every symbol taken from the game must also be listed in
 * payload/game_imports.txt, or the build stops.
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#ifndef MUGEN_API_H
#define MUGEN_API_H

/* ======================================================================
 * Allegro 3.9.37 structures
 * ====================================================================== */

/* A bitmap. For a memory bitmap, line[y] points to the pixels of row y
 * (1, 2, 3 or 4 bytes per pixel depending on the colour depth). */
typedef struct BITMAP {
    int w, h;                   /* size in pixels */
    int clip;
    int cl, cr, ct, cb;
    void *vtable;
    void *write_bank;
    void *read_bank;
    void *dat;
    unsigned long id;
    void *extra;
    int x_ofs;
    int y_ofs;
    int seg;
    unsigned char *line[];      /* row pointers */
} BITMAP;

/* A digital sample. 8-bit samples are unsigned, like DOOM's. */
typedef struct SAMPLE {
    int bits;                   /* 8 or 16 */
    int stereo;
    int freq;                   /* sample rate in Hz */
    int priority;
    unsigned long len;          /* length in samples */
    unsigned long loop_start;
    unsigned long loop_end;
    unsigned long param;
    void *data;                 /* the sample data */
} SAMPLE;

/* A MIDI song: the division and the raw event data of each track (what
 * load_midi() builds from a Standard MIDI File). destroy_midi() frees the
 * track data and the structure with free(). */
#define MIDI_TRACKS 32
typedef struct MIDI {
    int divisions;              /* ticks per quarter note */
    struct {
        unsigned char *data;
        int len;
    } track[MIDI_TRACKS];
} MIDI;

/* The first member of DIGI_DRIVER and MIDI_DRIVER: the driver ID. 0 is
 * DIGI_NONE / MIDI_NONE (no driver). */
typedef struct { int id; } ALLEGRO_DRIVER_ID;

/* ======================================================================
 * Allegro 3.9.37 functions and variables
 * ====================================================================== */

/* Called by Allegro's keyboard code for every key press (scancode) and
 * release (scancode | 0x80); scancodes are Allegro's KEY_* values. MUGEN
 * installs its own handler here; the payload swaps it while DOOM runs. */
extern void (*keyboard_lowlevel_callback)(int scancode);
void clear_keybuf(void);

/* The pixel value of an RGB colour (0..255 each) in a given colour depth. */
int  makecol_depth(int depth, int r, int g, int b);

/* Installed drivers (NULL or id 0: none). */
extern ALLEGRO_DRIVER_ID *digi_driver;
extern ALLEGRO_DRIVER_ID *midi_driver;

/* Master volumes, 0..255, or -1 when never set (full volume). */
extern int _digi_volume, _midi_volume;
void set_volume(int digi_volume, int midi_volume);   /* -1: leave unchanged */

/* Samples and voices. A voice plays one sample; reallocate_voice() points
 * an allocated voice at another sample. voice_get_position() is -1 once a
 * non-looping sample has finished. Volume and pan are 0..255. */
SAMPLE *create_sample(int bits, int stereo, int freq, int len);
void destroy_sample(SAMPLE *spl);
int  allocate_voice(const SAMPLE *spl);              /* -1: none free */
void deallocate_voice(int voice);
void reallocate_voice(int voice, const SAMPLE *spl);
void voice_start(int voice);
void voice_stop(int voice);
int  voice_get_position(int voice);
void voice_set_volume(int voice, int volume);
void voice_set_pan(int voice, int pan);
void voice_set_frequency(int voice, int frequency);

/* The MIDI player. midi_pos is the current beat, or -1 when nothing plays. */
int  play_midi(MIDI *midi, int loop);                /* 0: success */
void stop_midi(void);
void midi_pause(void);
void midi_resume(void);
void destroy_midi(MIDI *midi);
extern volatile long midi_pos;

/* ======================================================================
 * The MUGEN engine (Elecbyte)
 * ====================================================================== */

/* The engine's global block: one large allocation, indexed as an int
 * array. Index constants (not byte offsets): */
extern int *g;
#define G_BACKBUFFER   0x4136   /* sprite array of the 320x240 back buffer the
                                   engine draws every frame into */
#define G_SKIPDRAW     0x7307   /* frame-skip flag: DrawToScreen() does
                                   nothing while it is non-zero */

/* SpriteArrayAccess(array, i) returns sprite record i of a sprite array, an
 * int array: [0] width, [1] height, [4] colour depth, [9] the Allegro
 * BITMAP holding the pixels. The back buffer has one record. */
int *SpriteArrayAccess(int *array, int index);

/* Shows the back buffer on the screen the way the engine does every frame:
 * centred or stretched to the window size from mugen.cfg, through the
 * DoubleRes filters, with page flipping when configured. */
void DrawToScreen(void);

/* Clears the current drawing buffer (the back buffer) to a colour. */
void W_Cls(int color);

/* Plays a storyboard. MUGEN's main() calls PlayCutscene(<intro storyboard
 * of the motif>, "scene") once at start-up; that call is where the payload
 * is hooked in (see the launcher). */
int  PlayCutscene(char *file, char *label);

/* Shutdown, in the order MUGEN's main() uses at its end. GameDeInit(mode):
 * mode 0 means the character select data was never loaded, which is the
 * case at the hook point. */
void EB_GUIDeInit(void);
void GameDeInit(int mode);

/* The game's own exit() (tools/gen_syms.sh defines this alias). exit()
 * itself is redefined inside the payload so that DOOM's calls to it come
 * back to the hook (mugen_glue.c). */
void mugen_exit(int status) __attribute__((noreturn));

/* ======================================================================
 * Shared payload helpers (libc_shim.c)
 * ====================================================================== */

/* Microseconds from an arbitrary start on the monotonic clock: unaffected
 * by changes of the system time. Async-signal-safe. */
long long mugendoom_monotonic_us(void);

#endif /* MUGEN_API_H */
