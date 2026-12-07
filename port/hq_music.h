/**
 *    Name:        hq_music.h
 *    Description: the home versions' music in place of the arcade's (the player's own disc, cd_audio.h): a song's
 *                 CD track played from where the arcade's song begins, looped where it loops (a short crossfade:
 *                 the CD plays each loop again, not the same samples twice), at the port's 48 kHz, in stereo
 *    Version:     0.1.0
 *    Created:     02-12-2026
 *
 *    license:BSD-3-Clause
 *    Cave68kSDK's port kit. Each game's port says which of its songs is which track (its own table, for each disc it
 *    knows: told apart by the tracks' lengths), and when the game starts one (it watches its sound chips): the
 *    game itself is untouched, its music chip still gets every command and is only not heard while a track plays
 *    for it (hq_music_covers). A track is read whole on a thread of its own as its song first starts (up to a
 *    few seconds from a .zip on a slow computer: the port keeps the arcade's music quiet meanwhile, hq_music_reading,
 *    and the track is joined where the song has got to; DonPachi Recomp issue #8), or before, hq_music_prefetch; the
 *    last few are kept. Everything else is called from the port's main thread, as its sound is made
 */
#ifndef HQ_MUSIC_H
#define HQ_MUSIC_H

#include "cd_audio.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct
{
	int track;                  /* the disc's track (0: the arcade's own music for this song) */
	float start;                /* where the song begins in it, in seconds from its INDEX 01 */
	float loop_start, loop_end; /* where it loops (0, 0: played once, then silence until the game's song ends) */
} hq_song;

/* The disc at 'path' (cd_audio_open's): false, and why, if there is none; the one before closed either way */
bool hq_music_open(const char *path, char *why, size_t why_size);
void hq_music_close(void);
const cd_audio *hq_music_disc(void);

/* The song the game has started ('song': kept by the caller, as its table is), or NULL when its music stopped: the
   one playing fades out quickly */
void hq_music_play(const hq_song *song);

/* A song is playing from its track: the arcade's music not to be heard (cave_sound_set_level) */
bool hq_music_covers(void);

/* A song has been started whose track is still being read: the arcade's music kept quiet meanwhile (and the test
   tools wait for it). False once its track couldn't be read: the arcade's heard for it */
bool hq_music_reading(void);

/* The song playing doesn't loop and has got to its track's end (a game's next track can follow it) */
bool hq_music_ended(void);

/* A track read now, before it is wanted (one to follow the song playing: no moment of the arcade's music while it
   is read); nothing if the disc hasn't it */
void hq_music_prefetch(int track);

/* 'frames' of the port's output (48 kHz, left and right interleaved) with the track added at 'level' (0-1) */
void hq_music_mix(int16_t *stereo, unsigned frames, float level);

/* 'frames' of the output gone unheard (fast forward): the track goes on as far */
void hq_music_skip(unsigned frames);

#endif
