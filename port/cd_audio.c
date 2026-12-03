/**
 *    Name:        cd_audio.c
 *    Description: a CD's audio tracks from the player's copy of the disc (cd_audio.h)
 *    Version:     0.1.0
 *    Created:     02-12-2026
 *
 *    license:BSD-3-Clause
 */
#include "cd_audio.h"

#include "libchdr/chd.h"
#include "libchdr/cdrom.h"
#include "dr_libs/dr_flac.h"    /* (its code is libchdr's: built there) */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif

/* the runtime's DEFLATE (runtime/src/inflate.c: the ROM set's .zip) */
int inflate_raw(const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size);

#define SECTOR      2352u               /* a CD's frame of audio: 588 samples */
#define PATH_MOST   1024

enum { KIND_CHD, KIND_CUE, KIND_ZIP, KIND_FILES };

typedef struct
{
	uint32_t length;                    /* its samples (0: no audio track) */
	char path[PATH_MOST];               /* (a .cue's: its file; the files': the track's own) */
	uint64_t offset;                    /* (a .cue's: its INDEX 01 in the file, in bytes; a .zip's: its local header) */
	bool big_endian;                    /* (a .cue's MOTOROLA file) */
	bool flac;                          /* (the files': a .flac) */
	uint32_t method, packed, unpacked;  /* (a .zip's: 0 stored or 8 deflated, its sizes) */
	uint32_t chd_frame;                 /* (a .chd's: its INDEX 01, in the image's frames) */
} cd_track;

struct cd_audio
{
	int kind;
	char path[PATH_MOST];               /* (the .zip's or the .chd's) */
	chd_file *chd;
	cd_track track[CD_AUDIO_TRACKS + 1];
};

/* ---- small helpers ---- */

static bool ends_with(const char *name, const char *suffix)
{
	const size_t n = strlen(name), s = strlen(suffix);

	if (n < s)
		return false;
	for (size_t at = 0; at < s; at++)
		if (tolower((unsigned char)name[n - s + at]) != tolower((unsigned char)suffix[at]))
			return false;
	return true;
}

static const char *base_name(const char *path)
{
	const char *base = path;

	for (const char *at = path; *at; at++)
		if (*at == '/' || *at == '\\')
			base = at + 1;
	return base;
}

/* the track number a file's name gives: its first number ("03 - Gale Force.wav": 3), or one after "Track" ("DonPachi
   (Japan) (Track 03).bin": 3); 0 if none */
static int track_of_name(const char *path)
{
	const char *name = base_name(path), *at;

	for (at = name; *at; at++)
		if (tolower((unsigned char)at[0]) == 't' && strncmp(at + 1, "rack", 4) == 0)
		{
			const char *digits = at + 5;

			while (*digits == ' ' || *digits == '_' || *digits == '-')
				digits++;
			if (isdigit((unsigned char)*digits))
				return atoi(digits);
		}
	if (isdigit((unsigned char)name[0]))
		return atoi(name);
	return 0;
}

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static void set_why(char *why, size_t size, const char *text, const char *detail)
{
	if (why && size)
		snprintf(why, size, "%s%s%s", text, detail ? ": " : "", detail ? detail : "");
}

static uint64_t file_size(FILE *file)
{
	long long size;

	if (fseek(file, 0, SEEK_END) != 0)
		return 0;
#ifdef _WIN32
	size = _ftelli64(file);
#else
	size = ftell(file);
#endif
	fseek(file, 0, SEEK_SET);
	return size < 0 ? 0 : (uint64_t)size;
}

static bool seek_to(FILE *file, uint64_t at)
{
#ifdef _WIN32
	return _fseeki64(file, (long long)at, SEEK_SET) == 0;
#else
	return fseek(file, (long)at, SEEK_SET) == 0;
#endif
}

/* a WAV's PCM in 'data' (its whole file): where its samples begin and how many bytes of them; false if it isn't 16-bit
   stereo 44.1 kHz PCM */
static bool wav_data(const uint8_t *data, size_t size, size_t *start, size_t *bytes)
{
	size_t at = 12;
	bool format_ok = false;

	if (size < 12 || memcmp(data, "RIFF", 4) || memcmp(data + 8, "WAVE", 4))
		return false;
	while (at + 8 <= size)
	{
		const uint32_t length = le32(data + at + 4);

		if (!memcmp(data + at, "fmt ", 4) && length >= 16 && at + 8 + 16 <= size)
		{
			const uint8_t *const fmt = data + at + 8;

			format_ok = le16(fmt) == 1 && le16(fmt + 2) == 2 && le32(fmt + 4) == CD_AUDIO_RATE && le16(fmt + 14) == 16;
		}
		else if (!memcmp(data + at, "data", 4))
		{
			*start = at + 8;
			*bytes = length <= size - *start ? length : size - *start;
			return format_ok;
		}
		at += 8 + length + (length & 1u);
	}
	return false;
}

/* the same from an open file, its header only read: where its samples begin and their bytes */
static bool wav_file_data(FILE *file, uint64_t *start, uint64_t *bytes)
{
	uint8_t head[4096];
	const size_t got = fread(head, 1, sizeof(head), file);
	size_t s, b;

	if (!wav_data(head, got, &s, &b))
		return false;
	*start = s;
	*bytes = le32(head + s - 4);    /* (the chunk's own size: the header read is only its start) */
	return true;
}

/* a FLAC's length in samples, from its STREAMINFO (the file's first 42 bytes); 0 if it isn't 44.1 kHz stereo */
static uint32_t flac_length(FILE *file)
{
	uint8_t head[42];

	if (fread(head, 1, sizeof(head), file) != sizeof(head) || memcmp(head, "fLaC", 4) || (head[4] & 0x7Fu) != 0)
		return 0;
	{
		const uint8_t *const info = head + 8;
		const uint32_t rate = (uint32_t)info[10] << 12 | (uint32_t)info[11] << 4 | info[12] >> 4;
		const unsigned channels = ((info[12] >> 1) & 7u) + 1u;
		const uint64_t total = (uint64_t)(info[13] & 15u) << 32 | (uint32_t)info[14] << 24 | (uint32_t)info[15] << 16
			| (uint32_t)info[16] << 8 | info[17];

		return rate == CD_AUDIO_RATE && channels == 2u ? (uint32_t)total : 0u;
	}
}

static uint8_t *read_all(const char *path, size_t *size)
{
	FILE *const file = fopen(path, "rb");
	uint8_t *data;

	if (!file)
		return NULL;
	*size = (size_t)file_size(file);
	data = malloc(*size ? *size : 1u);
	if (data && fread(data, 1, *size, file) != *size)
	{
		free(data);
		data = NULL;
	}
	fclose(file);
	return data;
}

/* ---- a folder's files ---- */

typedef void (*each_file)(cd_audio *cd, const char *path, void *user);

static void list_folder(const char *folder, cd_audio *cd, each_file fn, void *user)
{
	char path[PATH_MOST];
#ifdef _WIN32
	WIN32_FIND_DATAA found;
	HANDLE find;

	snprintf(path, sizeof(path), "%s\\*", folder);
	if ((find = FindFirstFileA(path, &found)) == INVALID_HANDLE_VALUE)
		return;
	do
	{
		if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		snprintf(path, sizeof(path), "%s\\%s", folder, found.cFileName);
		fn(cd, path, user);
	} while (FindNextFileA(find, &found));
	FindClose(find);
#else
	DIR *const dir = opendir(folder);
	struct dirent *entry;

	if (!dir)
		return;
	while ((entry = readdir(dir)) != NULL)
	{
		if (entry->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
		fn(cd, path, user);
	}
	closedir(dir);
#endif
}

/* the first .chd, .cue or .zip in the folder (in that order of choice), its path in 'user' */
typedef struct
{
	char path[3][PATH_MOST];
} disc_files;

static void find_disc(cd_audio *cd, const char *path, void *user)
{
	disc_files *const found = user;
	static const char *const kinds[3] = { ".chd", ".cue", ".zip" };

	(void)cd;
	for (int kind = 0; kind < 3; kind++)
		if (ends_with(path, kinds[kind]) && !found->path[kind][0])
			snprintf(found->path[kind], PATH_MOST, "%s", path);
}

static void add_track_file(cd_audio *cd, const char *path, void *user)
{
	const int number = track_of_name(path);
	FILE *file;
	cd_track *track;

	(void)user;
	if (number < 1 || number > CD_AUDIO_TRACKS || cd->track[number].length
			|| !(ends_with(path, ".wav") || ends_with(path, ".flac")))
		return;
	if ((file = fopen(path, "rb")) == NULL)
		return;
	track = &cd->track[number];
	track->flac = ends_with(path, ".flac");
	if (track->flac)
		track->length = flac_length(file);
	else
	{
		uint64_t start, bytes;

		if (wav_file_data(file, &start, &bytes))
		{
			track->offset = start;
			track->length = (uint32_t)(bytes / 4u);
		}
	}
	fclose(file);
	if (track->length)
		snprintf(track->path, sizeof(track->path), "%s", path);
}

/* ---- a .cue and its files ---- */

static bool open_cue(cd_audio *cd, const char *path, char *why, size_t why_size)
{
	FILE *const file = fopen(path, "rb");
	char line[1024], folder[PATH_MOST], file_path[PATH_MOST] = "";
	int current = 0;
	bool motorola = false, wave = false;
	uint64_t file_bytes = 0, data_start = 0;
	/* each track's INDEX 00 (or 01) in its file, for the track before it to end there */
	uint64_t index0[CD_AUDIO_TRACKS + 1] = { 0 };
	bool audio[CD_AUDIO_TRACKS + 1] = { false };
	char file_of[CD_AUDIO_TRACKS + 1] = { 0 };    /* (which FILE line, counted, each track is in) */
	int files = 0;
	uint64_t file_ends[CD_AUDIO_TRACKS + 2] = { 0 }, file_starts[CD_AUDIO_TRACKS + 2] = { 0 };    /* (a file's samples: their
	                                       bytes, and where they begin: a WAVE's after its header) */

	if (!file)
	{
		set_why(why, why_size, "the .cue could not be opened", path);
		return false;
	}
	snprintf(folder, sizeof(folder), "%.*s", (int)(base_name(path) - path), path);
	while (fgets(line, sizeof(line), file))
	{
		char *at = line;

		while (*at == ' ' || *at == '\t')
			at++;
		if (!strncmp(at, "FILE", 4))
		{
			char *const open_quote = strchr(at, '"'), *const close_quote = open_quote ? strchr(open_quote + 1, '"') : NULL;
			FILE *data;

			if (!open_quote || !close_quote)
				continue;
			*close_quote = '\0';
			snprintf(file_path, sizeof(file_path), "%s%s", folder, open_quote + 1);
			motorola = strstr(close_quote + 1, "MOTOROLA") != NULL;
			wave = strstr(close_quote + 1, "WAVE") != NULL;
			files++;
			file_bytes = data_start = 0;
			if ((data = fopen(file_path, "rb")) != NULL)
			{
				if (wave)
				{
					uint64_t bytes;

					if (wav_file_data(data, &data_start, &bytes))
						file_bytes = bytes;
				}
				else
					file_bytes = file_size(data);
				fclose(data);
			}
			if (files <= CD_AUDIO_TRACKS)
			{
				file_ends[files] = file_bytes;
				file_starts[files] = data_start;
			}
		}
		else if (!strncmp(at, "TRACK", 5))
		{
			current = atoi(at + 5);
			if (current < 1 || current > CD_AUDIO_TRACKS)
			{
				current = 0;
				continue;
			}
			audio[current] = strstr(at, "AUDIO") != NULL;
			file_of[current] = (char)files;
			snprintf(cd->track[current].path, sizeof(cd->track[current].path), "%s", file_path);
			cd->track[current].big_endian = motorola;
			cd->track[current].offset = data_start;    /* (INDEX 01 is added to it) */

		}
		else if (!strncmp(at, "INDEX", 5) && current)
		{
			int number, minutes, seconds, frames;

			if (sscanf(at + 5, "%d %d:%d:%d", &number, &minutes, &seconds, &frames) != 4)
				continue;
			{
				const uint64_t bytes = ((uint64_t)minutes * 60u * 75u + (uint64_t)seconds * 75u + (uint64_t)frames)
					* SECTOR;

				if (number == 0 || (number == 1 && !index0[current]))
					index0[current] = bytes + 1u;    /* (+1: set; the track before ends here) */
				if (number == 1)
					cd->track[current].offset += bytes;
			}
		}
	}
	fclose(file);
	/* each audio track's length: to the next track's INDEX 00 in the same file, or the end of the file's samples */
	for (int number = 1; number <= CD_AUDIO_TRACKS; number++)
	{
		cd_track *const track = &cd->track[number];
		const int in_file = file_of[number];
		uint64_t end = file_starts[in_file] + file_ends[in_file];

		if (!audio[number] || !in_file)
		{
			track->length = 0;
			continue;
		}
		for (int next = number + 1; next <= CD_AUDIO_TRACKS; next++)
			if (file_of[next] == in_file && index0[next])
			{
				end = file_starts[in_file] + index0[next] - 1u;
				break;
			}
		track->length = end > track->offset ? (uint32_t)((end - track->offset) / 4u) : 0u;
	}
	for (int number = 1; number <= CD_AUDIO_TRACKS; number++)
		if (cd->track[number].length)
			return true;
	set_why(why, why_size, "the .cue has no audio track that could be read", path);
	return false;
}

/* ---- a .chd (chdman's CD image) ---- */

static bool open_chd(cd_audio *cd, const char *path, char *why, size_t why_size)
{
	chd_error error = chd_open(path, CHD_OPEN_READ, NULL, &cd->chd);
	uint32_t chd_frame = 0;

	if (error != CHDERR_NONE)
	{
		set_why(why, why_size, chd_error_string(error), path);
		cd->chd = NULL;
		return false;
	}
	for (uint32_t index = 0; index < CD_AUDIO_TRACKS; index++)
	{
		char meta[256] = "", type[32] = "", subtype[32] = "", pgtype[32] = "", pgsub[32] = "";
		uint32_t got = 0;
		int number = 0, frames = 0, pregap = 0, postgap = 0;

		if (chd_get_metadata(cd->chd, CDROM_TRACK_METADATA2_TAG, index, meta, sizeof(meta) - 1, &got, NULL, NULL)
				== CHDERR_NONE)
			sscanf(meta, CDROM_TRACK_METADATA2_FORMAT, &number, type, subtype, &frames, &pregap, pgtype, pgsub,
				&postgap);
		else if (chd_get_metadata(cd->chd, CDROM_TRACK_METADATA_TAG, index, meta, sizeof(meta) - 1, &got, NULL, NULL)
				== CHDERR_NONE)
			sscanf(meta, CDROM_TRACK_METADATA_FORMAT, &number, type, subtype, &frames);
		else
			break;
		if (number >= 1 && number <= CD_AUDIO_TRACKS && !strcmp(type, "AUDIO"))
		{
			/* (a pregap kept in the image, its PGTYPE 'V...': it comes first, counted in the track's frames) */
			const int kept = pgtype[0] == 'V' ? pregap : 0;

			cd->track[number].chd_frame = chd_frame + (uint32_t)kept;
			cd->track[number].length = frames > kept ? (uint32_t)(frames - kept) * (SECTOR / 4u) : 0u;
		}
		/* (each track's frames padded to a multiple of 4 in the image) */
		chd_frame += (uint32_t)((frames + CD_TRACK_PADDING - 1) / CD_TRACK_PADDING * CD_TRACK_PADDING);
	}
	for (int number = 1; number <= CD_AUDIO_TRACKS; number++)
		if (cd->track[number].length)
			return true;
	set_why(why, why_size, "the .chd has no audio track (not a CD image?)", path);
	return false;
}

static int16_t *load_chd(cd_audio *cd, const cd_track *track)
{
	const chd_header *const header = chd_get_header(cd->chd);
	const uint32_t per_hunk = header->hunkbytes / CD_FRAME_SIZE;
	uint8_t *const hunk = malloc(header->hunkbytes);
	int16_t *const out = malloc((size_t)track->length * 4u);
	const uint32_t frames = track->length / (SECTOR / 4u);
	uint32_t held = UINT32_MAX;

	if (!hunk || !out || per_hunk == 0)
	{
		free(hunk);
		free(out);
		return NULL;
	}
	for (uint32_t frame = 0; frame < frames; frame++)
	{
		const uint32_t at = track->chd_frame + frame, number = at / per_hunk;
		const uint8_t *from;
		uint8_t *const to = (uint8_t *)out + (size_t)frame * SECTOR;

		if (number != held)
		{
			if (chd_read(cd->chd, number, hunk) != CHDERR_NONE)
			{
				free(hunk);
				free(out);
				return NULL;
			}
			held = number;
		}
		from = hunk + (at % per_hunk) * CD_FRAME_SIZE;
		/* (the image's audio is big-endian: each sample's bytes swapped) */
		for (uint32_t byte = 0; byte < SECTOR; byte += 2)
		{
			to[byte] = from[byte + 1];
			to[byte + 1] = from[byte];
		}
	}
	free(hunk);
	return out;
}

/* ---- a .zip of the tracks (as the Final Burn one: "02 - Sortie Instruction.wav" ...) ---- */

static bool open_zip(cd_audio *cd, const char *path, char *why, size_t why_size)
{
	FILE *const file = fopen(path, "rb");
	uint64_t size;
	uint8_t tail[65536 + 22], *directory = NULL;
	size_t tail_size, found = SIZE_MAX;
	uint32_t entries, directory_size, directory_at;

	if (!file)
	{
		set_why(why, why_size, "the .zip could not be opened", path);
		return false;
	}
	size = file_size(file);
	tail_size = size < sizeof(tail) ? (size_t)size : sizeof(tail);
	seek_to(file, size - tail_size);
	if (fread(tail, 1, tail_size, file) != tail_size)
		tail_size = 0;
	for (size_t at = tail_size >= 22 ? tail_size - 22 : 0; tail_size >= 22; at--)
	{
		if (le32(tail + at) == 0x06054B50u)
		{
			found = at;
			break;
		}
		if (at == 0)
			break;
	}
	if (found == SIZE_MAX)
	{
		fclose(file);
		set_why(why, why_size, "not a .zip", path);
		return false;
	}
	entries = le16(tail + found + 10);
	directory_size = le32(tail + found + 12);
	directory_at = le32(tail + found + 16);
	if ((directory = malloc(directory_size ? directory_size : 1u)) == NULL || !seek_to(file, directory_at)
			|| fread(directory, 1, directory_size, file) != directory_size)
	{
		free(directory);
		fclose(file);
		set_why(why, why_size, "its list of files could not be read", path);
		return false;
	}
	fclose(file);
	for (uint32_t entry = 0, at = 0; entry < entries && at + 46 <= directory_size; entry++)
	{
		const uint8_t *const record = directory + at;
		const uint32_t name_length = le16(record + 28), extra = le16(record + 30), comment = le16(record + 32);
		char name[512];
		int number;

		if (le32(record) != 0x02014B50u)
			break;
		snprintf(name, sizeof(name), "%.*s", (int)(name_length < sizeof(name) - 1 ? name_length : sizeof(name) - 1),
			(const char *)record + 46);
		number = track_of_name(name);
		if (number >= 1 && number <= CD_AUDIO_TRACKS && ends_with(name, ".wav") && !cd->track[number].length)
		{
			cd_track *const track = &cd->track[number];

			track->method = le16(record + 10);
			track->packed = le32(record + 20);
			track->unpacked = le32(record + 24);
			track->offset = le32(record + 42);
			/* (its samples' count from its size: the header is taken off when it is read) */
			track->length = track->unpacked > 44u && (track->method == 0 || track->method == 8)
				? (track->unpacked - 44u) / 4u : 0u;
		}
		at += 46 + name_length + extra + comment;
	}
	free(directory);
	snprintf(cd->path, sizeof(cd->path), "%s", path);
	for (int number = 1; number <= CD_AUDIO_TRACKS; number++)
		if (cd->track[number].length)
			return true;
	set_why(why, why_size, "the .zip has no WAV files named by their track (\"03 - ...wav\")", path);
	return false;
}

static int16_t *pcm_from_wav(uint8_t *data, size_t size, uint32_t *frames)
{
	size_t start, bytes;
	int16_t *out;

	if (!wav_data(data, size, &start, &bytes) || bytes < 4)
		return NULL;
	*frames = (uint32_t)(bytes / 4u);
	if ((out = malloc((size_t)*frames * 4u)) != NULL)
		memcpy(out, data + start, (size_t)*frames * 4u);
	return out;
}

static int16_t *load_zip(cd_audio *cd, const cd_track *track, uint32_t *frames)
{
	FILE *const file = fopen(cd->path, "rb");
	uint8_t local[30], *packed = NULL, *unpacked = NULL;
	int16_t *out = NULL;

	if (!file)
		return NULL;
	if (seek_to(file, track->offset) && fread(local, 1, 30, file) == 30 && le32(local) == 0x04034B50u
			&& seek_to(file, track->offset + 30u + le16(local + 26) + le16(local + 28))
			&& (packed = malloc(track->packed ? track->packed : 1u)) != NULL
			&& fread(packed, 1, track->packed, file) == track->packed)
	{
		if (track->method == 0)
			out = pcm_from_wav(packed, track->packed, frames);
		else if ((unpacked = malloc(track->unpacked)) != NULL
				&& inflate_raw(packed, track->packed, unpacked, track->unpacked))
			out = pcm_from_wav(unpacked, track->unpacked, frames);
	}
	free(packed);
	free(unpacked);
	fclose(file);
	return out;
}

/* ---- opening, and a track read ---- */

static bool open_path(cd_audio *cd, const char *path, char *why, size_t why_size)
{
	if (ends_with(path, ".chd"))
	{
		cd->kind = KIND_CHD;
		return open_chd(cd, path, why, why_size);
	}
	if (ends_with(path, ".cue"))
	{
		cd->kind = KIND_CUE;
		return open_cue(cd, path, why, why_size);
	}
	if (ends_with(path, ".zip"))
	{
		cd->kind = KIND_ZIP;
		return open_zip(cd, path, why, why_size);
	}
	set_why(why, why_size, "not a .chd, .cue, .zip or folder", path);
	return false;
}

cd_audio *cd_audio_open(const char *path, char *why, size_t why_size)
{
	cd_audio *const cd = calloc(1, sizeof(*cd));
	FILE *file;
	bool ok = false;

	if (!cd)
		return NULL;
	set_why(why, why_size, "nothing there", path);
	if ((file = fopen(path, "rb")) != NULL)
	{
		/* (a file: the disc itself; on Windows a folder doesn't open as one) */
		fclose(file);
		ok = open_path(cd, path, why, why_size);
	}
	if (!ok)
	{
		/* a folder: its tracks' own files first (as music_extract writes them: the disc copied, its files may be
		   kept too), or else its disc (.chd, then .cue, then .zip) */
		disc_files found;

		memset(&found, 0, sizeof(found));
		memset(cd->track, 0, sizeof(cd->track));
		cd->kind = KIND_FILES;
		list_folder(path, cd, add_track_file, NULL);
		for (int number = 1; number <= CD_AUDIO_TRACKS && !ok; number++)
			ok = cd->track[number].length != 0;
		if (!ok)
		{
			list_folder(path, cd, find_disc, &found);
			for (int kind = 0; kind < 3 && !ok; kind++)
				if (found.path[kind][0])
				{
					memset(cd->track, 0, sizeof(cd->track));
					ok = open_path(cd, found.path[kind], why, why_size);
				}
			if (!ok && !found.path[0][0] && !found.path[1][0] && !found.path[2][0])
				set_why(why, why_size, "no .chd, .cue or .zip, nor WAV or FLAC files named by their track", path);
		}
	}
	if (!ok)
	{
		cd_audio_close(cd);
		return NULL;
	}
	return cd;
}

void cd_audio_close(cd_audio *cd)
{
	if (!cd)
		return;
	if (cd->chd)
		chd_close(cd->chd);
	free(cd);
}

const char *cd_audio_kind(const cd_audio *cd)
{
	static const char *const kinds[] = { "CHD", "CUE", "ZIP", "FILES" };

	return cd ? kinds[cd->kind] : "";
}

uint32_t cd_audio_track_length(const cd_audio *cd, int track)
{
	return cd && track >= 1 && track <= CD_AUDIO_TRACKS ? cd->track[track].length : 0u;
}

int16_t *cd_audio_load(cd_audio *cd, int number, uint32_t *frames)
{
	const cd_track *track;

	*frames = 0;
	if (!cd_audio_track_length(cd, number))
		return NULL;
	track = &cd->track[number];
	if (cd->kind == KIND_CHD)
	{
		int16_t *const out = load_chd(cd, track);

		if (out)
			*frames = track->length / (SECTOR / 4u) * (SECTOR / 4u);
		return out;
	}
	if (cd->kind == KIND_ZIP)
		return load_zip(cd, track, frames);
	if (track->flac)
	{
		size_t size;
		uint8_t *const data = read_all(track->path, &size);
		unsigned int channels = 0, rate = 0;
		drflac_uint64 count = 0;
		int16_t *pcm, *out = NULL;

		if (!data)
			return NULL;
		pcm = drflac_open_memory_and_read_pcm_frames_s16(data, size, &channels, &rate, &count, NULL);
		free(data);
		if (pcm && channels == 2 && rate == CD_AUDIO_RATE && (out = malloc((size_t)count * 4u)) != NULL)
		{
			memcpy(out, pcm, (size_t)count * 4u);
			*frames = (uint32_t)count;
		}
		drflac_free(pcm, NULL);
		return out;
	}
	{
		/* a .cue's track, or a WAV file: its bytes from INDEX 01 (or the samples' start) */
		FILE *const file = fopen(track->path, "rb");
		int16_t *out;

		if (!file)
			return NULL;
		out = malloc((size_t)track->length * 4u);
		if (!out || !seek_to(file, track->offset) || fread(out, 4, track->length, file) != track->length)
		{
			free(out);
			fclose(file);
			return NULL;
		}
		fclose(file);
		if (track->big_endian)
			for (uint32_t at = 0; at < track->length * 2u; at++)
				out[at] = (int16_t)(((uint16_t)out[at] >> 8) | ((uint16_t)out[at] << 8));
		*frames = track->length;
		return out;
	}
}
