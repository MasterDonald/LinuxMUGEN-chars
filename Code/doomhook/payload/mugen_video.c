/*
 * mugen_video.c -- DOOM's video interface on MUGEN's screen.
 *
 * This file replaces doomgeneric's i_video.c and implements the same
 * functions (i_video.h) for the DOOM engine.
 *
 * DOOM draws every frame as 320x200 pixels of 8-bit palette indices
 * (I_VideoBuffer). MUGEN draws every frame into a 320x240 back buffer (an
 * Allegro bitmap, 16 bits per pixel with the standard mugen.cfg) and then
 * calls DrawToScreen(), which copies it to the window: centred or
 * stretched to the window size from mugen.cfg, through the DoubleRes
 * filters, with page flipping when configured.
 *
 * I_FinishUpdate() does exactly that with DOOM's frame: it converts the
 * palette indices into pixels of the back buffer's colour depth through a
 * 256-entry lookup table built with the game's makecol_depth(), scales the
 * frame to the back buffer's size (320x200 -> 320x240: each pixel becomes
 * 6/5 as tall, the 4:3 picture DOOM was designed for on 1990s monitors) and
 * calls DrawToScreen().
 *
 * Based on doomgeneric's i_video.c (GPL-2.0-or-later; id Software, Simon
 * Howard and others).
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "doomtype.h"
#include "d_event.h"
#include "i_system.h"
#include "i_video.h"
#include "v_video.h"
#include "tables.h"
#include "z_zone.h"

#include "mugen_api.h"

/* Variables the rest of the engine expects i_video.c to define. */
boolean screenvisible;
boolean screensaver_mode = false;
float mouse_acceleration = 2.0;
int mouse_threshold = 10;
int usegamma = 0;                        /* gamma level (F11), 0..4 */
int usemouse = 0;                        /* no mouse support */
byte *I_VideoBuffer = NULL;              /* DOOM's 320x200 frame */

static byte palette_rgb[256 * 3];        /* current palette, gamma applied */
static uint32_t lut[256];                /* palette index -> pixel value */
static int lut_depth;                    /* colour depth lut was built for */
static int lut_dirty = 1;                /* palette changed since then */

#define MAX_WIDTH 1280                   /* widest back buffer handled */

void I_InitGraphics(void)
{
    I_VideoBuffer = (byte *)Z_Malloc(SCREENWIDTH * SCREENHEIGHT, PU_STATIC, NULL);
    memset(I_VideoBuffer, 0, SCREENWIDTH * SCREENHEIGHT);
    screenvisible = true;

    extern void I_InitInput(void);       /* i_input.c */
    I_InitInput();
}

void I_ShutdownGraphics(void)
{
    /* I_VideoBuffer belongs to DOOM's zone memory; nothing else to undo */
}

void I_StartFrame(void)
{
}

/* Called once per game tic: hands the pending key events to DOOM. */
void I_StartTic(void)
{
    extern void I_GetEvent(void);        /* i_input.c, reads DG_GetKey() */
    I_GetEvent();
}

void I_UpdateNoBlit(void)
{
}

static void build_lut(int depth)
{
    for (int i = 0; i < 256; i++)
        lut[i] = (uint32_t)makecol_depth(depth, palette_rgb[i * 3],
                                         palette_rgb[i * 3 + 1], palette_rgb[i * 3 + 2]);
    lut_depth = depth;
    lut_dirty = 0;
}

/* Shows DOOM's finished frame (see the top of this file). */
void I_FinishUpdate(void)
{
    int *spr = SpriteArrayAccess((int *)g[G_BACKBUFFER], 0);
    if (!spr || !spr[9])
        return;
    BITMAP *bmp = (BITMAP *)spr[9];
    int depth = spr[4], w = bmp->w, h = bmp->h;

    if (lut_dirty || depth != lut_depth)
        build_lut(depth);

    /* nearest-neighbour scaling SCREENWIDTH x SCREENHEIGHT -> w x h */
    static int xmap[MAX_WIDTH];
    if (w > MAX_WIDTH)
        w = MAX_WIDTH;
    for (int x = 0; x < w; x++)
        xmap[x] = x * SCREENWIDTH / w;

    for (int y = 0; y < h; y++) {
        const byte *src = I_VideoBuffer + (y * SCREENHEIGHT / h) * SCREENWIDTH;
        unsigned char *dst = bmp->line[y];
        int x;
        switch (depth) {
        case 8:
            for (x = 0; x < w; x++) dst[x] = (unsigned char)lut[src[xmap[x]]];
            break;
        case 15:
        case 16:
            for (x = 0; x < w; x++) ((uint16_t *)dst)[x] = (uint16_t)lut[src[xmap[x]]];
            break;
        case 24:                         /* 3 bytes per pixel, low byte first */
            for (x = 0; x < w; x++) {
                uint32_t p = lut[src[xmap[x]]];
                dst[x * 3] = p; dst[x * 3 + 1] = p >> 8; dst[x * 3 + 2] = p >> 16;
            }
            break;
        default:                         /* 32 */
            for (x = 0; x < w; x++) ((uint32_t *)dst)[x] = lut[src[xmap[x]]];
            break;
        }
    }

    g[G_SKIPDRAW] = 0;                   /* never skip one of DOOM's frames */
    DrawToScreen();
}

/* Copy of the current frame (the screen "melt" effect between levels). */
void I_ReadScreen(byte *scr)
{
    memcpy(scr, I_VideoBuffer, SCREENWIDTH * SCREENHEIGHT);
}

/* New palette: 256 RGB triplets (damage and pickup flashes, gamma changes). */
void I_SetPalette(byte *palette)
{
    for (int i = 0; i < 256 * 3; i++)
        palette_rgb[i] = gammatable[usegamma][palette[i]];
    lut_dirty = 1;
}

/* The palette index closest to an RGB colour. */
int I_GetPaletteIndex(int r, int g_, int b)
{
    int best = 0, best_diff = 0x7fffffff;
    for (int i = 0; i < 256; i++) {
        int dr = r - palette_rgb[i * 3], dg = g_ - palette_rgb[i * 3 + 1],
            db = b - palette_rgb[i * 3 + 2];
        int diff = dr * dr + dg * dg + db * db;
        if (diff < best_diff) {
            best = i;
            best_diff = diff;
            if (diff == 0)
                break;
        }
    }
    return best;
}

/* Parts of the video interface that have nothing to do here. */
void I_BeginRead(void) {}
void I_EndRead(void) {}
void I_SetWindowTitle(char *title) { (void)title; }
void I_GraphicsCheckCommandLine(void) {}
void I_SetGrabMouseCallback(grabmouse_callback_t func) { (void)func; }
void I_EnableLoadingDisk(void) {}
void I_BindVideoVariables(void) {}
void I_DisplayFPSDots(boolean dots_on) { (void)dots_on; }
void I_CheckIsScreensaver(void) {}
