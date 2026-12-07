/**
 *    Name:        hq_music.c
 *    Description: the home versions' music in place of the arcade's (hq_music.h)
 *    Version:     0.2.1
 *    Created:     02-12-2026
 *    Modified:    07-12-2026
 *
 *    license:BSD-3-Clause
 */
#include "hq_music.h"

#include <SDL.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define OUTPUT_RATE   48000.0
#define STEP          (CD_AUDIO_RATE / OUTPUT_RATE)    /* the track's samples to one of the output's */
#define CROSSFADE     (0.08 * CD_AUDIO_RATE)           /* the loop's: its end faded into its start again */
#define FADE_OUT      (0.15 * OUTPUT_RATE)             /* a song stopped or changed */
#define KEPT          4                                /* the tracks kept read */

typedef struct
{
	int track;                  /* (0: none) */
	int16_t *pcm;
	uint32_t frames;
	int users;                  /* (the voices playing it: not let go while they are) */
	uint64_t used;
} kept_track;

typedef struct
{
	const hq_song *song;
	kept_track *kept;           /* (NULL: its track not read yet) */
	double position;            /* in the track's samples */
	double waited;              /* the output's frames since the song began, its track not read yet */
	double fade;                /* fading out: the frames left (0: not fading) */
} voice;

static cd_audio *disc;
static SDL_mutex *lock;
static kept_track kept[KEPT];
static uint64_t uses;
static voice now, fading;

/* the loader: one track at a time on its own thread */
static SDL_Thread *loader;
static int loading;             /* the track being read (0: none); guarded by 'lock' */
static int wanted;              /* the next to read once it's done: a song's, waited for */
static int ahead;               /* and after it, one read before it is wanted (hq_music_prefetch) */
static bool failed[100];        /* the tracks that could not be read (the arcade's music heard for them); 'lock' */
static SDL_atomic_t loaded;     /* set when a track has been read: the main thread looks */

static kept_track *find_kept(int track)
{
	for (int index = 0; index < KEPT; index++)
		if (kept[index].track == track && kept[index].pcm)
			return &kept[index];
	return NULL;
}

static int SDLCALL load_thread(void *data)
{
	int track = (int)(intptr_t)data;

	while (track)
	{
		uint32_t frames = 0;
		int16_t *const pcm = cd_audio_load(disc, track, &frames);

		SDL_LockMutex(lock);
		if (pcm)
		{
			/* in the oldest place no voice uses */
			int oldest = -1;

			for (int index = 0; index < KEPT; index++)
				if (kept[index].users == 0 && (oldest < 0 || kept[index].used < kept[oldest].used))
					oldest = index;
			if (oldest >= 0)
			{
				free(kept[oldest].pcm);
				kept[oldest].track = track;
				kept[oldest].pcm = pcm;
				kept[oldest].frames = frames;
				kept[oldest].used = ++uses;
			}
			else
				free(pcm);
		}
		else if (track > 0 && track < 100)
			failed[track] = true;
		/* (the next: a song's waited for first, then one read ahead; none already kept) */
		{
			const bool song_next = wanted && wanted != track && !find_kept(wanted);
			const int next = song_next ? wanted : ahead && ahead != track && !find_kept(ahead) ? ahead : 0;

			wanted = 0;
			if (!song_next)
				ahead = 0;    /* (read now, or not to be: kept already, or the one just read) */
			track = next;
		}
		loading = track;
		SDL_UnlockMutex(lock);
		SDL_AtomicSet(&loaded, 1);
	}
	return 0;
}

/* 'track' read (its song waits: before one read ahead), unless it is kept or being read */
static void request(int track, bool waited)
{
	SDL_LockMutex(lock);
	if (!find_kept(track) && loading != track)
	{
		if (loading)
		{
			if (waited)
				wanted = track;
			else
				ahead = track;
		}
		else
		{
			loading = track;
			if (loader)
				SDL_WaitThread(loader, NULL);    /* (the last one has ended: its loop left 'loading' 0) */
			loader = SDL_CreateThread(load_thread, "hq_music", (void *)(intptr_t)track);
			if (!loader)
				loading = 0;
		}
	}
	SDL_UnlockMutex(lock);
}

static void let_go(voice *v)
{
	if (v->kept)
	{
		SDL_LockMutex(lock);
		v->kept->users--;
		SDL_UnlockMutex(lock);
	}
	memset(v, 0, sizeof(*v));
}

/* a voice whose track has been read since: it begins where its song has got to */
static void take_up(voice *v)
{
	kept_track *found;

	if (!v->song || v->kept)
		return;
	SDL_LockMutex(lock);
	if ((found = find_kept(v->song->track)) != NULL)
	{
		found->users++;
		found->used = ++uses;
		v->kept = found;
		v->position = v->song->start * CD_AUDIO_RATE + v->waited * STEP;
		if (v->song->loop_end > v->song->loop_start && v->song->loop_end > 0.0f)
		{
			const double start = v->song->loop_start * CD_AUDIO_RATE, end = v->song->loop_end * CD_AUDIO_RATE;

			while (v->position >= end)
				v->position -= end - start;
		}
	}
	SDL_UnlockMutex(lock);
}

bool hq_music_open(const char *path, char *why, size_t why_size)
{
	hq_music_close();
	if (!lock)
		lock = SDL_CreateMutex();
	disc = cd_audio_open(path, why, why_size);
	return disc != NULL;
}

void hq_music_close(void)
{
	if (loader)
	{
		SDL_LockMutex(lock);
		wanted = ahead = 0;
		SDL_UnlockMutex(lock);
		SDL_WaitThread(loader, NULL);
		loader = NULL;
		loading = 0;
	}
	let_go(&now);
	let_go(&fading);
	for (int index = 0; index < KEPT; index++)
	{
		free(kept[index].pcm);
		memset(&kept[index], 0, sizeof(kept[index]));
	}
	memset(failed, 0, sizeof(failed));
	cd_audio_close(disc);
	disc = NULL;
}

const cd_audio *hq_music_disc(void)
{
	return disc;
}

void hq_music_play(const hq_song *song)
{
	if (song && (!disc || song->track <= 0 || !cd_audio_track_length(disc, song->track)))
		song = NULL;    /* (a song the disc hasn't: the arcade's) */
	if (song == now.song)
		return;
	/* the one playing fades out (one fading already is let go) */
	let_go(&fading);
	if (now.kept)
	{
		fading = now;
		fading.fade = FADE_OUT;
		memset(&now, 0, sizeof(now));
	}
	else
		let_go(&now);
	if (!song)
		return;
	now.song = song;
	request(song->track, true);
	take_up(&now);
}

bool hq_music_covers(void)
{
	if (SDL_AtomicGet(&loaded))
	{
		SDL_AtomicSet(&loaded, 0);
		take_up(&now);
	}
	return now.kept != NULL;
}

bool hq_music_reading(void)
{
	bool unreadable;

	if (!now.song || hq_music_covers())
		return false;
	SDL_LockMutex(lock);
	unreadable = now.song->track > 0 && now.song->track < 100 && failed[now.song->track];
	SDL_UnlockMutex(lock);
	return !unreadable;
}

bool hq_music_ended(void)
{
	if (!hq_music_covers())
		return false;
	return !(now.song->loop_end > now.song->loop_start && now.song->loop_end > 0.0f)
		&& now.position + 1.0 >= now.kept->frames;
}

void hq_music_prefetch(int track)
{
	if (disc && track > 0 && cd_audio_track_length(disc, track))
		request(track, false);
}

/* the track's sample at 'position' (between two: in a straight line), left and right */
static void sample_at(const kept_track *k, double position, float *left, float *right)
{
	uint32_t at;
	float part;

	if (!(position >= 0.0) || position + 1.0 >= k->frames)    /* (before the track: none, not a wrapped index) */
	{
		*left = *right = 0.0f;
		return;
	}
	at = (uint32_t)position;
	part = (float)(position - at);
	*left = k->pcm[at * 2u] + part * (k->pcm[at * 2u + 2u] - k->pcm[at * 2u]);
	*right = k->pcm[at * 2u + 1u] + part * (k->pcm[at * 2u + 3u] - k->pcm[at * 2u + 1u]);
}

/* a voice's next output frame (its loop's crossfade in it), and it moved on */
static void next_frame(voice *v, float *left, float *right)
{
	const hq_song *const song = v->song;
	const bool loops = song->loop_end > song->loop_start && song->loop_end > 0.0f;
	const double end = song->loop_end * CD_AUDIO_RATE, length = (song->loop_end - song->loop_start) * CD_AUDIO_RATE;
	/* (no longer than the music before the loop's start: a loop from the track's beginning is joined as it is) */
	const double crossfade = fmin(CROSSFADE, song->loop_start * CD_AUDIO_RATE);

	sample_at(v->kept, v->position, left, right);
	if (loops && crossfade >= 1.0 && v->position >= end - crossfade)
	{
		/* the loop's end fades into its start again (the same music, played again on the CD) */
		const float into = (float)((v->position - (end - crossfade)) / crossfade);
		float l2, r2;

		sample_at(v->kept, v->position - length, &l2, &r2);
		*left = *left * (1.0f - into) + l2 * into;
		*right = *right * (1.0f - into) + r2 * into;
	}
	v->position += STEP;
	if (loops && v->position >= end)
		v->position -= length;
}

void hq_music_mix(int16_t *stereo, unsigned frames, float level)
{
	hq_music_covers();
	for (unsigned frame = 0; frame < frames; frame++)
	{
		float left = 0.0f, right = 0.0f, l, r;

		if (now.kept)
		{
			next_frame(&now, &l, &r);
			left += l;
			right += r;
		}
		else if (now.song)
			now.waited++;
		if (fading.kept)
		{
			const float gain = (float)(fading.fade / FADE_OUT);

			next_frame(&fading, &l, &r);
			left += l * gain;
			right += r * gain;
			if (--fading.fade <= 0.0)
				let_go(&fading);
		}
		{
			const int out_left = stereo[frame * 2u] + (int)lrintf(left * level);
			const int out_right = stereo[frame * 2u + 1u] + (int)lrintf(right * level);

			stereo[frame * 2u] = (int16_t)(out_left > 32767 ? 32767 : out_left < -32768 ? -32768 : out_left);
			stereo[frame * 2u + 1u] = (int16_t)(out_right > 32767 ? 32767 : out_right < -32768 ? -32768 : out_right);
		}
	}
}

void hq_music_skip(unsigned frames)
{
	hq_music_covers();
	for (unsigned frame = 0; frame < frames; frame++)
	{
		float l, r;

		if (now.kept)
			next_frame(&now, &l, &r);
		else if (now.song)
			now.waited++;
	}
	if (fading.kept)
		let_go(&fading);
}
