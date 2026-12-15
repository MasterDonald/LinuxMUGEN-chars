/*
 * mugen_music.c -- DOOM's music on MUGEN's Allegro MIDI player.
 *
 * This is the engine's music module (DG_music_module, used by doomgeneric's
 * i_sound.c when FEATURE_SOUND is defined).
 *
 * DOOM's songs are MUS lumps, a compact MIDI-like format. Each one is
 * converted to a Standard MIDI File in memory (doomgeneric's mus2mid.c) and
 * then into the structure Allegro 3.9.37 plays (MIDI: the division and the
 * event data of each track, exactly what load_midi() builds from a file),
 * so no temporary file is needed. The game's play_midi() then plays it on
 * the MIDI driver MUGEN installed at start-up:
 *
 *   DIGMID   Allegro's software synthesizer. It needs a General MIDI patch
 *            set, patches.dat; the launcher tells Allegro where it is.
 *   OSS      /dev/sequencer, on the rare systems that still have it.
 *
 * Without a MIDI driver the module reports failure and DOOM runs without
 * music. Track data is allocated with the game's malloc(), so the game's
 * destroy_midi() can free it.
 *
 * Based on doomgeneric's i_allegromusic.c (GPL-2.0-or-later; id Software,
 * Simon Howard).
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "doomtype.h"
#include "i_sound.h"
#include "memio.h"
#include "mus2mid.h"

#include "mugen_api.h"

static boolean music_initialized;
static MIDI *current;                   /* song being played, or NULL */

static unsigned int be32(const byte *p) { return (p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static unsigned int be16(const byte *p) { return (p[0] << 8) | p[1]; }

/* Standard MIDI File in memory -> Allegro MIDI, or NULL if it is not one
 * Allegro can play (more than 32 tracks, or SMPTE timing). */
static MIDI *smf_to_allegro(const byte *mem, size_t len)
{
    if (len < 14 || memcmp(mem, "MThd", 4) || be32(mem + 4) < 6)
        return NULL;
    unsigned int hdrlen = be32(mem + 4);
    unsigned int ntracks = be16(mem + 10);
    unsigned int division = be16(mem + 12);
    if (hdrlen > len - 8 || ntracks > MIDI_TRACKS || (division & 0x8000))
        return NULL;

    MIDI *m = malloc(sizeof *m);
    if (!m)
        return NULL;
    memset(m, 0, sizeof *m);
    m->divisions = division;

    size_t pos = 8 + hdrlen;
    for (unsigned int t = 0; t < ntracks; t++) {
        if (len - pos < 8 || memcmp(mem + pos, "MTrk", 4))
            goto bad;
        unsigned int tlen = be32(mem + pos + 4);
        pos += 8;
        if (tlen > len - pos)
            goto bad;
        m->track[t].data = malloc(tlen ? tlen : 1);
        if (!m->track[t].data)
            goto bad;
        memcpy(m->track[t].data, mem + pos, tlen);
        m->track[t].len = tlen;
        pos += tlen;
    }
    return m;
bad:
    destroy_midi(m);                    /* frees the tracks copied so far */
    return NULL;
}

static boolean Mugen_InitMusic(void)
{
    if (!midi_driver || midi_driver->id == 0) {
        printf("I_InitMusic: MUGEN has no MIDI driver, music off\n");
        return false;
    }
    music_initialized = true;
    return true;
}

/* Stops the music. The MIDI driver stays installed (it is MUGEN's). */
static void Mugen_ShutdownMusic(void)
{
    if (music_initialized) {
        stop_midi();
        current = NULL;
    }
}

/* DOOM 0..127 -> Allegro's MIDI master volume 0..255. The hook restores
 * MUGEN's volume afterwards. */
static void Mugen_SetMusicVolume(int volume)
{
    if (volume < 0) volume = 0;
    if (volume > 127) volume = 127;
    set_volume(-1, volume * 2);
}

static void Mugen_PlaySong(void *handle, boolean looping)
{
    if (!music_initialized || !handle)
        return;
    current = handle;
    if (play_midi(current, looping) != 0) {
        printf("I_PlaySong: play_midi failed\n");
        current = NULL;
    }
}

static void Mugen_PauseSong(void)
{
    if (music_initialized)
        midi_pause();
}

static void Mugen_ResumeSong(void)
{
    if (music_initialized)
        midi_resume();
}

static void Mugen_StopSong(void)
{
    if (!music_initialized)
        return;
    stop_midi();
    current = NULL;
}

/* Frees a song returned by RegisterSong (stopping it first if it plays). */
static void Mugen_UnRegisterSong(void *handle)
{
    if (!music_initialized || !handle)
        return;
    if (handle == current)
        Mugen_StopSong();
    destroy_midi(handle);
}

/* A music lump (MUS, or already MIDI) -> a song handle (an Allegro MIDI). */
static void *Mugen_RegisterSong(void *data, int len)
{
    if (!music_initialized || len <= 0)
        return NULL;
    if (len > 4 && !memcmp(data, "MThd", 4))
        return smf_to_allegro(data, len);

    MEMFILE *in = mem_fopen_read(data, len);
    MEMFILE *out = mem_fopen_write();
    MIDI *m = NULL;
    if (mus2mid(in, out) == 0) {
        void *buf;
        size_t buflen;
        mem_get_buf(out, &buf, &buflen);
        m = smf_to_allegro(buf, buflen);
    }
    mem_fclose(in);
    mem_fclose(out);
    if (!m)
        printf("I_RegisterSong: cannot convert the music lump\n");
    return m;
}

/* midi_pos is the current beat while a song plays, -1 otherwise. */
static boolean Mugen_MusicIsPlaying(void)
{
    return music_initialized && current != NULL && midi_pos >= 0;
}

static void Mugen_PollMusic(void)
{
    /* nothing: Allegro's player runs from its own timer */
}

/* For the hook (mugen_glue.c), after DOOM has ended in any way. */
void mugen_music_stop_all(void)
{
    Mugen_ShutdownMusic();
}

/* The music devices DOOM's configuration may name; all mean "use this
 * module". */
static snddevice_t music_mugen_devices[] = {
    SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_WAVEBLASTER, SNDDEVICE_SOUNDCANVAS,
    SNDDEVICE_GENMIDI, SNDDEVICE_AWE32, SNDDEVICE_SB,
};

music_module_t DG_music_module = {
    music_mugen_devices,
    arrlen(music_mugen_devices),
    Mugen_InitMusic,
    Mugen_ShutdownMusic,
    Mugen_SetMusicVolume,
    Mugen_PauseSong,
    Mugen_ResumeSong,
    Mugen_RegisterSong,
    Mugen_UnRegisterSong,
    Mugen_PlaySong,
    Mugen_StopSong,
    Mugen_MusicIsPlaying,
    Mugen_PollMusic,
};
