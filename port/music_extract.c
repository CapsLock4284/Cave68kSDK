/**
 *    Name:        music_extract.c
 *    Description: the player's disc's music copied into the music folder as FLAC files (music_extract.h)
 *    Version:     0.1.0
 *    Created:     02-12-2026
 *
 *    license:BSD-3-Clause
 */
#include "music_extract.h"

#include "cd_audio.h"
#include "flac_write.h"

#include <SDL.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(path) _mkdir(path)
#else
#define make_dir(path) mkdir(path, 0755)
#endif

static SDL_Thread *thread;
static SDL_atomic_t state, track_now, track_count, percent;
static cd_audio *disc;
static char folder[1024], result[128];

static int SDLCALL extract(void *unused)
{
	int numbers[CD_AUDIO_TRACKS], count = 0;
	uint64_t total = 0, done = 0, written = 0;

	(void)unused;
	for (int number = 1; number <= CD_AUDIO_TRACKS; number++)
		if (cd_audio_track_length(disc, number))
		{
			numbers[count++] = number;
			total += cd_audio_track_length(disc, number);
		}
	SDL_AtomicSet(&track_count, count);
	for (int index = 0; index < count; index++)
	{
		const int number = numbers[index];
		char path[1100], temporary[1110];
		uint32_t frames = 0;
		int16_t *pcm;

		SDL_AtomicSet(&track_now, index + 1);
		snprintf(path, sizeof(path), "%s%sTrack %02d.flac", folder, folder[0] ? "/" : "", number);
		snprintf(temporary, sizeof(temporary), "%s.part", path);
		if ((pcm = cd_audio_load(disc, number, &frames)) == NULL)
		{
			snprintf(result, sizeof(result), "TRACK %d COULD NOT BE READ", number);
			SDL_AtomicSet(&state, MUSIC_EXTRACT_FAILED);
			return 0;
		}
		if (!flac_write_file(temporary, pcm, frames))
		{
			free(pcm);
			remove(temporary);
			snprintf(result, sizeof(result), "TRACK %d COULD NOT BE WRITTEN", number);
			SDL_AtomicSet(&state, MUSIC_EXTRACT_FAILED);
			return 0;
		}
		free(pcm);
		remove(path);    /* (one there before: written again) */
		if (rename(temporary, path) != 0)
		{
			remove(temporary);
			snprintf(result, sizeof(result), "TRACK %d COULD NOT BE PUT IN PLACE", number);
			SDL_AtomicSet(&state, MUSIC_EXTRACT_FAILED);
			return 0;
		}
		{
			FILE *const file = fopen(path, "rb");

			if (file)
			{
				fseek(file, 0, SEEK_END);
				written += (uint64_t)ftell(file);
				fclose(file);
			}
		}
		done += frames;
		SDL_AtomicSet(&percent, total ? (int)(done * 100u / total) : 100);
	}
	snprintf(result, sizeof(result), "%d TRACKS, %u MB", count, (unsigned)((written + 500000u) / 1000000u));
	SDL_AtomicSet(&state, MUSIC_EXTRACT_DONE);
	return 0;
}

bool music_extract_start(const char *from, const char *to, char *why, unsigned why_size)
{
	if (SDL_AtomicGet(&state) == MUSIC_EXTRACT_RUNNING)
	{
		snprintf(why, why_size, "already copying a disc");
		return false;
	}
	music_extract_reset();
	if ((disc = cd_audio_open(from, why, why_size)) == NULL)
		return false;
	snprintf(folder, sizeof(folder), "%s", to);
	{
		/* (its separator at the end left off: the files' names put one in) */
		const size_t length = strlen(folder);

		if (length > 1 && (folder[length - 1] == '/' || folder[length - 1] == '\\'))
			folder[length - 1] = '\0';
	}
	if (folder[0])
		make_dir(folder);    /* (there already: nothing) */
	SDL_AtomicSet(&track_now, 0);
	SDL_AtomicSet(&track_count, 0);
	SDL_AtomicSet(&percent, 0);
	SDL_AtomicSet(&state, MUSIC_EXTRACT_RUNNING);
	if ((thread = SDL_CreateThread(extract, "music_extract", NULL)) == NULL)
	{
		SDL_AtomicSet(&state, MUSIC_EXTRACT_IDLE);
		cd_audio_close(disc);
		disc = NULL;
		snprintf(why, why_size, "no thread: %s", SDL_GetError());
		return false;
	}
	return true;
}

int music_extract_state(void)
{
	return SDL_AtomicGet(&state);
}

void music_extract_progress(int *track, int *tracks, int *percent_out)
{
	*track = SDL_AtomicGet(&track_now);
	*tracks = SDL_AtomicGet(&track_count);
	*percent_out = SDL_AtomicGet(&percent);
}

const char *music_extract_result(void)
{
	return result;
}

void music_extract_reset(void)
{
	if (SDL_AtomicGet(&state) == MUSIC_EXTRACT_RUNNING)
		return;
	if (thread)
	{
		SDL_WaitThread(thread, NULL);
		thread = NULL;
	}
	cd_audio_close(disc);
	disc = NULL;
	result[0] = '\0';
	SDL_AtomicSet(&state, MUSIC_EXTRACT_IDLE);
}
