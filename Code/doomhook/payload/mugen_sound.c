/*
 * mugen_sound.c -- DOOM's sound effects on MUGEN's Allegro sound driver.
 *
 * This is the engine's sound module (DG_sound_module, used by
 * doomgeneric's i_sound.c when FEATURE_SOUND is defined).
 *
 * MUGEN's SndInit() has already installed Allegro's digital sound driver at
 * start-up, with the settings of mugen.cfg, and reserved its voices. Nothing
 * is installed here: this module only uses that driver.
 *
 *   - DOOM's sound effects are "DMX" lumps in the WAD: an 8-byte header
 *     (format 3, sample rate, number of samples), then 8-bit unsigned mono
 *     samples. Each one becomes an Allegro SAMPLE the
 *     first time it is played, and stays cached in its sfxinfo_t
 *     (driver_data) while DOOM runs.
 *   - Each of DOOM's channels owns one Allegro voice. To play a sound, the
 *     channel's voice is pointed at the sample (reallocate_voice), given
 *     DOOM's volume (0..127 -> 0..255) and stereo separation (0..254 ->
 *     pan 0..255), and started.
 *
 * Without a digital driver (no sound device and no emulation, see
 * dsp_emu.c) the module reports failure and DOOM runs silently.
 *
 * Based on doomgeneric's i_allegrosound.c (GPL-2.0-or-later; id Software,
 * Simon Howard, David Flater).
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "doomtype.h"
#include "deh_str.h"
#include "i_sound.h"
#include "m_misc.h"
#include "sounds.h"
#include "w_wad.h"
#include "z_zone.h"

#include "mugen_api.h"

#define NUM_CHANNELS 16                  /* DOOM uses 8 (snd_channels) */

static boolean sound_initialized;
static sfxinfo_t *channels_playing[NUM_CHANNELS];
static int voices[NUM_CHANNELS];         /* Allegro voice of each channel */
static int nvoices;                      /* voices actually allocated */
static SAMPLE *dummy_sample;             /* needed to allocate the voices */
static boolean use_sfx_prefix;

/* Variables doomgeneric expects from a sound module when FEATURE_SOUND is
 * defined (sample rate conversion is Allegro's job here). */
int use_libsamplerate = 0;
float libsamplerate_scale = 0.65f;

/* doomgeneric calls this only from its SDL music code; nothing to do. */
void I_InitTimidityConfig(void)
{
}

/* Turns a DMX sound lump into an Allegro SAMPLE in sfxinfo->driver_data. */
static boolean CacheSFX(sfxinfo_t *sfxinfo)
{
    int lumpnum = sfxinfo->lumpnum;
    byte *data = W_CacheLumpNum(lumpnum, PU_STATIC);
    unsigned int lumplen = W_LumpLength(lumpnum);
    boolean ok = false;

    if (lumplen >= 8 && data[0] == 0x03 && data[1] == 0x00) {
        int samplerate = (data[3] << 8) | data[2];
        unsigned int length = (data[7] << 24) | (data[6] << 16) | (data[5] << 8) | data[4];

        /* Like the original DMX library: ignore sounds that claim more data
         * than the lump has, or 48 samples or fewer; play from byte 16 of
         * the lump and leave out the last 16 samples. */
        if (length <= lumplen - 8 && length > 48) {
            SAMPLE *sample = create_sample(8, 0, samplerate, length - 32);
            if (sample) {
                memcpy(sample->data, data + 16, length - 32);
                sfxinfo->driver_data = sample;
                ok = true;
            }
        }
    }
    W_ReleaseLumpNum(lumpnum);           /* the SAMPLE has its own copy */
    return ok;
}

/* Lump name of a sound: "DS" + its name in DOOM, following links. */
static void GetSfxLumpName(sfxinfo_t *sfx, char *buf, size_t buf_len)
{
    if (sfx->link != NULL)
        sfx = sfx->link;
    if (use_sfx_prefix)
        M_snprintf(buf, buf_len, "ds%s", DEH_String(sfx->name));
    else
        M_StringCopy(buf, DEH_String(sfx->name), buf_len);
}

static void Mugen_PrecacheSounds(sfxinfo_t *sounds, int num_sounds)
{
    char namebuf[9];
    for (int i = 0; i < num_sounds; ++i) {
        GetSfxLumpName(&sounds[i], namebuf, sizeof(namebuf));
        sounds[i].lumpnum = W_CheckNumForName(namebuf);
        if (sounds[i].lumpnum != -1 && sounds[i].driver_data == NULL)
            CacheSFX(&sounds[i]);
    }
}

static int Mugen_GetSfxLumpNum(sfxinfo_t *sfx)
{
    char namebuf[9];
    GetSfxLumpName(sfx, namebuf, sizeof(namebuf));
    return W_GetNumForName(namebuf);
}

/* DOOM: vol 0..127, sep 0 (left) .. 254 (right). Allegro: 0..255 both. */
static void set_params(int ch, int vol, int sep)
{
    if (vol < 0) vol = 0;
    if (vol > 127) vol = 127;
    if (sep < 0) sep = 0;
    if (sep > 255) sep = 255;
    voice_set_volume(voices[ch], vol * 2);
    voice_set_pan(voices[ch], sep);
}

static void Mugen_UpdateSoundParams(int ch, int vol, int sep)
{
    if (!sound_initialized || ch < 0 || ch >= nvoices || !channels_playing[ch])
        return;
    set_params(ch, vol, sep);
}

/* Returns the channel, or -1 when the sound cannot be played. */
static int Mugen_StartSound(sfxinfo_t *sfxinfo, int ch, int vol, int sep)
{
    if (!sound_initialized || ch < 0 || ch >= nvoices)
        return -1;

    if (channels_playing[ch]) {          /* a new sound cuts the old one */
        voice_stop(voices[ch]);
        channels_playing[ch] = NULL;
    }
    if (sfxinfo->driver_data == NULL && !CacheSFX(sfxinfo))
        return -1;

    SAMPLE *spl = sfxinfo->driver_data;
    reallocate_voice(voices[ch], spl);
    voice_set_frequency(voices[ch], spl->freq);
    set_params(ch, vol, sep);
    voice_start(voices[ch]);
    channels_playing[ch] = sfxinfo;
    return ch;
}

static void Mugen_StopSound(int ch)
{
    if (!sound_initialized || ch < 0 || ch >= nvoices || !channels_playing[ch])
        return;
    voice_stop(voices[ch]);
    channels_playing[ch] = NULL;
}

static boolean Mugen_SoundIsPlaying(int ch)
{
    if (!sound_initialized || ch < 0 || ch >= nvoices || !channels_playing[ch])
        return false;
    return voice_get_position(voices[ch]) >= 0;
}

/* Called every tic: forget channels whose sound has finished. */
static void Mugen_UpdateSound(void)
{
    for (int i = 0; i < nvoices; i++)
        if (channels_playing[i] && voice_get_position(voices[i]) < 0)
            channels_playing[i] = NULL;
}

/* Stops and frees the voices, then the cached samples. MUGEN's driver
 * stays installed (MUGEN may carry on, and removes it itself at exit).
 * Safe to call more than once. */
static void Mugen_ShutdownSound(void)
{
    if (!sound_initialized)
        return;
    for (int i = 0; i < nvoices; i++) {
        voice_stop(voices[i]);
        channels_playing[i] = NULL;
        deallocate_voice(voices[i]);
        voices[i] = -1;
    }
    nvoices = 0;
    for (int i = 0; i < NUMSFX; i++) {
        if (S_sfx[i].driver_data) {
            destroy_sample(S_sfx[i].driver_data);
            S_sfx[i].driver_data = NULL;
        }
    }
    if (dummy_sample)
        destroy_sample(dummy_sample);
    dummy_sample = NULL;
    sound_initialized = false;
}

/* For the hook (mugen_glue.c), after DOOM has ended in any way. */
void mugen_sound_stop_all(void)
{
    Mugen_ShutdownSound();
}

static boolean Mugen_InitSound(boolean _use_sfx_prefix)
{
    use_sfx_prefix = _use_sfx_prefix;
    for (int i = 0; i < NUM_CHANNELS; ++i)
        channels_playing[i] = NULL;

    if (!digi_driver || digi_driver->id == 0) {
        printf("I_InitSound: MUGEN has no digital sound driver, sound effects off\n");
        return false;
    }
    dummy_sample = create_sample(8, 0, 11025, 8);
    if (!dummy_sample)
        return false;
    for (nvoices = 0; nvoices < NUM_CHANNELS; nvoices++) {
        voices[nvoices] = allocate_voice(dummy_sample);
        if (voices[nvoices] < 0)
            break;
    }
    if (nvoices == 0) {
        destroy_sample(dummy_sample);
        dummy_sample = NULL;
        printf("I_InitSound: no free Allegro voices, sound effects off\n");
        return false;
    }
    printf("I_InitSound: %d Allegro voices on MUGEN's digital driver\n", nvoices);
    sound_initialized = true;
    return true;
}

/* The sound devices DOOM's configuration may name; all mean "use this
 * module". */
static snddevice_t sound_mugen_devices[] = {
    SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_WAVEBLASTER,
    SNDDEVICE_SOUNDCANVAS, SNDDEVICE_AWE32,
};

sound_module_t DG_sound_module = {
    sound_mugen_devices,
    arrlen(sound_mugen_devices),
    Mugen_InitSound,
    Mugen_ShutdownSound,
    Mugen_GetSfxLumpNum,
    Mugen_UpdateSound,
    Mugen_UpdateSoundParams,
    Mugen_StartSound,
    Mugen_StopSound,
    Mugen_SoundIsPlaying,
    Mugen_PrecacheSounds,
};
