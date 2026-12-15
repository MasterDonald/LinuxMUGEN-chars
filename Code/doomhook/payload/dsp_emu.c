/*
 * dsp_emu.c -- a stand-in for the OSS sound device (/dev/dsp) for MUGEN.
 *
 * Why: MUGEN for Linux is statically linked, and its only digital sound
 * driver is Allegro 3.9.37's OSS driver (src/unix/uoss.c in Allegro's
 * source), which needs /dev/dsp. Current Linux systems have no /dev/dsp,
 * and the usual workarounds (padsp, aoss) work by preloading a shared
 * library, which a static program never loads. So MUGEN is silent; with it,
 * DOOM's sound effects (mugen_sound.c) and DIGMID music (mugen_music.c),
 * which go through the same driver, would be silent too.
 *
 * How the OSS driver uses the device:
 *   open_oss_device()  open("/dev/dsp", O_WRONLY | O_NONBLOCK), then ioctls:
 *                      GETFMTS (formats?), SETFRAGMENT (buffer layout),
 *                      SETFMT, STEREO, SPEED (sample format)
 *   oss_init()         GETOSPACE once, to learn the fragment size
 *   oss_update()       from Allegro's timer, about 100 times a second:
 *                      GETOSPACE (how many fragments are free?), then for
 *                      each free fragment: write() it and mix the next one
 *   oss_exit()         close()
 *
 * What the launcher does when there is no /dev/dsp: it starts an audio
 * player (pacat, pw-cat or aplay) reading raw PCM from a pipe, gives the
 * game the pipe's write end (mugendoom_cfg.audio_fd), and redirects the
 * open(), ioctl() and write() calls of those four driver functions -- and
 * no other code in the game -- to the functions below:
 *
 *   dsp_open    open("/dev/dsp") returns a duplicate of the pipe; any other
 *               path goes to the game's own open().
 *   dsp_ioctl   on that descriptor, answers like a sound card that only
 *               does signed 16-bit little-endian stereo at 44100 Hz (OSS
 *               lets a card impose its format; Allegro adapts). GETOSPACE
 *               reports free fragments as a real card would: the buffer
 *               empties at 44100 frames per second of real time.
 *   dsp_write   copies the fragment into the pipe through a gain stage
 *               (mugendoom_cfg.audio_gain, like a card's volume control:
 *               Allegro scales every voice down by the number of mixer
 *               voices MUGEN reserves, so the raw mix is quiet), clipping
 *               to 16 bits.
 *
 * The pipe is non-blocking: if the player falls behind, a fragment is
 * dropped instead of stalling the game. If the player exits, write() fails
 * with EPIPE (the launcher starts the game with SIGPIPE ignored); then the
 * sound is dropped from that point on and the game carries on.
 *
 * Allegro's mixer and MIDI synthesizer are the game's own code; this file
 * only stands in for the missing device. Everything here may run inside
 * Allegro's timer signal handler, so it uses only async-signal-safe calls
 * (system calls, no stdio, no malloc).
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#include <errno.h>
#include <string.h>
#include <linux/soundcard.h>

#include "mugendoom_cfg.h"
#include "mugen_api.h"

extern struct mugendoom_cfg mugendoom_cfg;    /* mugen_glue.c */

/* The game's own C library functions, under names that do not clash with
 * the redirected entry points. */
int game_open(const char *path, int flags, ...) __asm__("open");
int game_ioctl(int fd, unsigned long req, void *arg) __asm__("ioctl");
int game_dup(int fd) __asm__("dup");
int game_write(int fd, const void *buf, unsigned int n) __asm__("write");
int *game_errno_location(void) __asm__("__errno_location");

#define EMU_RATE      44100
#define EMU_CHANNELS  2
#define EMU_BYTERATE  (EMU_RATE * EMU_CHANNELS * 2)   /* bytes per second */

static int emu_fd = -1;                 /* the game's descriptor for the device */
static int frag_bits = 11;              /* fragment size: 1 << frag_bits bytes */
static int frag_total = 8;              /* fragments in the device's buffer */
static int sizing_query;                /* next GETOSPACE is oss_init()'s */
static long long queued_us;             /* audio in the "card", microseconds */
static long long last_us;               /* when queued_us was last updated */
static volatile int player_gone;        /* the player has exited */

/* Duration of one fragment in microseconds. */
static long long frag_us(void)
{
    return ((long long)(1 << frag_bits) * 1000000) / EMU_BYTERATE;
}

/* Lets the "card" play what it holds, up to now. */
static void drain(void)
{
    long long now = mugendoom_monotonic_us();
    queued_us -= now - last_us;
    last_us = now;
    if (queued_us < 0)
        queued_us = 0;                  /* underrun: the player gets no data */
}

/* open() in the OSS driver. */
int dsp_open(const char *path, int flags, int mode)
{
    if (mugendoom_cfg.audio_fd >= 0 && path && !strcmp(path, "/dev/dsp")) {
        int fd = game_dup(mugendoom_cfg.audio_fd);
        if (fd >= 0) {
            emu_fd = fd;
            frag_bits = 11;
            frag_total = 8;
            sizing_query = 1;
            queued_us = 0;
            last_us = mugendoom_monotonic_us();
        }
        return fd;
    }
    return game_open(path, flags, mode);
}

/* ioctl() in the OSS driver. */
int dsp_ioctl(int fd, unsigned long req, void *argp)
{
    int *arg = argp;

    if (fd != emu_fd || emu_fd < 0)
        return game_ioctl(fd, req, argp);

    switch (req) {
    case SNDCTL_DSP_RESET:
    case SNDCTL_DSP_SYNC:
    case SNDCTL_DSP_POST:
    case SNDCTL_DSP_NONBLOCK:
        return 0;
    case SNDCTL_DSP_GETFMTS:            /* supported formats */
    case SNDCTL_DSP_SETFMT:             /* choose one: only this one */
        *arg = AFMT_S16_LE;
        return 0;
    case SNDCTL_DSP_STEREO:
        *arg = 1;
        return 0;
    case SNDCTL_DSP_CHANNELS:
        *arg = EMU_CHANNELS;
        return 0;
    case SNDCTL_DSP_SPEED:
        *arg = EMU_RATE;
        return 0;
    case SNDCTL_DSP_SETFRAGMENT: {
        /* Request: (number of fragments << 16) | log2(fragment size).
         * Keep fragments between 512 and 8192 bytes and use at least 8 of
         * them (at least about 46 ms of buffer), so that a late timer tick
         * does not starve the player. The driver uses what we report. */
        int bits = *arg & 0xffff, n = (*arg >> 16) & 0x7fff;
        if (bits < 9) bits = 9;
        if (bits > 13) bits = 13;
        if (n < 8) n = 8;
        if (n > 32) n = 32;
        frag_bits = bits;
        frag_total = n;
        *arg = (n << 16) | bits;
        return 0;
    }
    case SNDCTL_DSP_GETBLKSIZE:
        *arg = 1 << frag_bits;
        return 0;
    case SNDCTL_DSP_GETOSPACE: {
        /* oss_update() writes exactly as many fragments as are reported
         * free, so they count as queued from now on. oss_init()'s first
         * call only reads the fragment size and writes nothing. */
        audio_buf_info *bi = argp;
        drain();
        long long fu = frag_us();
        int free_frags = (int)((frag_total * fu - queued_us) / fu);
        if (free_frags < 0) free_frags = 0;
        if (free_frags > frag_total) free_frags = frag_total;
        if (sizing_query)
            sizing_query = 0;
        else
            queued_us += free_frags * fu;
        bi->fragments = free_frags;
        bi->fragstotal = frag_total;
        bi->fragsize = 1 << frag_bits;
        bi->bytes = free_frags << frag_bits;
        return 0;
    }
    case SNDCTL_DSP_GETCAPS:
        *arg = 0;
        return 0;
    default:
        *game_errno_location() = EINVAL;
        return -1;
    }
}

/* write() in the OSS driver: one fragment of mixed audio. */
int dsp_write(int fd, const void *buf, unsigned int n)
{
    static short out[8192];             /* >= one fragment (8 KiB max) */
    static const char msg[] = "[mugendoom] audio player has exited: continuing without sound\n";
    int gain = mugendoom_cfg.audio_gain;

    if (fd != emu_fd || emu_fd < 0)
        return game_write(fd, buf, n);
    if (player_gone)
        return (int)n;
    if (gain > 1 && n <= sizeof out) {
        const short *in = buf;
        for (unsigned int i = 0; i < n / 2; i++) {
            int v = in[i] * gain;
            out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (short)v;
        }
        buf = out;
    }
    int r = game_write(fd, buf, n);
    if (r < 0 && *game_errno_location() == EPIPE) {
        player_gone = 1;
        game_write(2, msg, sizeof msg - 1);
        return (int)n;
    }
    return r;                           /* EAGAIN: player behind, fragment dropped */
}
