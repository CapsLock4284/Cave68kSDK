/**
 *    Name:        music_extract.h
 *    Description: the player's disc's music copied into the music folder as FLAC files ("Track 03.flac" ...):
 *                 lossless, about 60% of the disc's audio, for hq_music.h to read from then on without the disc
 *    Version:     0.1.0
 *    Created:     02-12-2026
 *
 *    license:BSD-3-Clause
 *    Cave68kSDK's port kit. The disc as cd_audio.h reads it (a .chd, a .cue and its .bin files, a .zip of WAV
 *    tracks, a folder of WAV or FLAC files): each of its audio tracks read and written by flac_write.h, on a thread
 *    of its own (the game goes on meanwhile), each to a temporary name first and renamed once written whole. A
 *    track already there as FLAC is written again
 */
#ifndef MUSIC_EXTRACT_H
#define MUSIC_EXTRACT_H

#include <stdbool.h>

enum
{
	MUSIC_EXTRACT_IDLE,
	MUSIC_EXTRACT_RUNNING,
	MUSIC_EXTRACT_DONE,
	MUSIC_EXTRACT_FAILED
};

/* The disc at 'disc' copied into the folder 'folder' (made if it isn't there): false, and why, if it can't begin
   (no disc there, one already being copied); then music_extract_state says how it goes */
bool music_extract_start(const char *disc, const char *folder, char *why, unsigned why_size);

int music_extract_state(void);

/* How far: the track being written (1 on) of how many, and the whole as a percentage */
void music_extract_progress(int *track, int *tracks, int *percent);

/* Why it failed (MUSIC_EXTRACT_FAILED), or what it wrote (DONE: "14 TRACKS, 212 MB") */
const char *music_extract_result(void);

/* Back to IDLE once its end has been shown (the thread joined) */
void music_extract_reset(void);

#endif
