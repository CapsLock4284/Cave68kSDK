/**
 *    Name:        cd_audio.h
 *    Description: a CD's audio tracks, read from the player's own copy of the disc: a .cue with its .bin files, a
 *                 .chd, a .zip of the tracks as WAV files, or a folder of them (WAV or FLAC), each track as 44.1 kHz
 *                 16-bit stereo from its INDEX 01 to its end
 *    Version:     0.1.0
 *    Created:     02-12-2026
 *
 *    license:BSD-3-Clause
 *    Cave68kSDK's port kit, for the home versions' music (hq_music.h). A track is found by its number: in a .cue and
 *    a .chd, the disc's own; in a .zip or a folder, a file whose name begins with it ("03 - Silent Outpost Base.wav",
 *    "Track 03.flac", "DonPachi (Japan) (Track 03).bin"). The .chd through libchdr (third_party/libchdr: chdman's
 *    CD images, their audio stored big-endian); FLAC through its dr_flac.
 */
#ifndef CD_AUDIO_H
#define CD_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CD_AUDIO_RATE     44100u
#define CD_AUDIO_TRACKS   99

typedef struct cd_audio cd_audio;

/* The disc at 'path': a .cue, a .chd, a .zip, or a folder holding the tracks' own files (first) or one of those
   (the first found: .chd, .cue, .zip). NULL, and why in 'why', if there is none or it can't be read */
cd_audio *cd_audio_open(const char *path, char *why, size_t why_size);
void cd_audio_close(cd_audio *cd);

/* What it is, for the menu and the log: "CHD", "CUE", "ZIP", "FILES" */
const char *cd_audio_kind(const cd_audio *cd);

/* A track's length in samples (44.1 kHz, each a left and right pair), 0 if the disc has no such audio track: known
   without reading the track (the disc told apart by its tracks' lengths) */
uint32_t cd_audio_track_length(const cd_audio *cd, int track);

/* The whole track read: 'frames' samples, left and right interleaved (free() it), NULL if it can't be. Slow (a
   track is tens of megabytes, a .zip's or a .chd's unpacked): hq_music calls it on a thread of its own. Safe to
   call from one thread at a time */
int16_t *cd_audio_load(cd_audio *cd, int track, uint32_t *frames);

#endif
