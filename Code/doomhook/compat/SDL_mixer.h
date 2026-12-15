/*
 * SDL_mixer.h -- empty stand-in.
 *
 * doomgeneric's i_sound.c includes <SDL_mixer.h> whenever FEATURE_SOUND is
 * defined, but uses nothing from it in this build (the sound and music
 * modules are payload/mugen_sound.c and payload/mugen_music.c). This file
 * lets i_sound.c compile without SDL installed.
 */
