/**
 *    Name:        paths.c
 *    Description: where the player's files are kept (paths.h)
 *    Version:     0.1.0 (draft)
 *    Created:     11-11-2026
 *
 *    license:BSD-3-Clause
 */
#include "paths.h"

/* The game's names, set by its build (CMake's target_compile_definitions): its folder under the user's own
   (SDL_GetPrefPath: "DonPachi") and its files' stem ("donpachi") */
#if !defined(CAVE_PORT_FOLDER) || !defined(CAVE_PORT_STEM)
#error "CAVE_PORT_FOLDER and CAVE_PORT_STEM: the game's folder and file names, from its build"
#endif

#include <SDL.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static char folder[1024];
static bool found;

/* The program's folder, with its separator (SDL_free it): an AppImage's, the folder its .AppImage file is in (the
   AppImage's runtime names the file in $APPIMAGE; the program runs from the image, mounted read-only) */
static char *program_folder(void)
{
#ifndef _WIN32
	const char *const image = getenv("APPIMAGE");
	const char *const slash = image ? strrchr(image, '/') : NULL;

	if (slash && slash > image)
	{
		const size_t length = (size_t)(slash - image) + 1u;
		char *const folder = SDL_malloc(length + 1u);

		if (folder)
		{
			memcpy(folder, image, length);
			folder[length] = '\0';
			return folder;
		}
	}
#endif
	return SDL_GetBasePath();
}

/* a file can be made in 'path' (a folder, with its separator) */
static bool can_write(const char *path)
{
	char test[1100];
	FILE *file;

	snprintf(test, sizeof(test), "%s." CAVE_PORT_STEM "_write_test", path);
	if (!(file = fopen(test, "wb")))
		return false;
	fclose(file);
	remove(test);
	return true;
}

/* 'path' (the program's folder) is inside a macOS .app bundle (its Contents/MacOS) */
static bool in_app_bundle(const char *path)
{
#ifdef __APPLE__
	return strstr(path, ".app/Contents/") != NULL;
#else
	(void)path;
	return false;
#endif
}

const char *paths_folder(void)
{
	if (!found)
	{
		char *const base = program_folder();    /* (the program's folder, with its separator) */

		found = true;
		/* (a macOS app's own folder, inside its .app, is never written to, even where it could be: the app is
		   signed, and a file changed in it breaks the signature) */
		if (base && can_write(base) && !in_app_bundle(base))
			snprintf(folder, sizeof(folder), "%s", base);
		else
		{
			char *const own = SDL_GetPrefPath("", CAVE_PORT_FOLDER);    /* (made if it isn't there) */

			snprintf(folder, sizeof(folder), "%s", own ? own : base ? base : "");
			if (own)
				fprintf(stderr, "the program's folder can't be written: the game's files are kept in %s\n", own);
			SDL_free(own);
		}
		SDL_free(base);
	}
	return folder;
}

static bool exists(const char *path)
{
	struct stat info;

	return stat(path, &info) == 0;
}

static bool is_full(const char *path)
{
	return path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':');
}

void paths_find(const char *path, char *out, size_t size)
{
	snprintf(out, size, "%s", path);
	if (!path[0] || is_full(path) || exists(path))
		return;
	{
		char *const base = program_folder();
		char tried[1100];

		snprintf(tried, sizeof(tried), "%s%s", paths_folder(), path);
		if (exists(tried))
			snprintf(out, size, "%s", tried);
		else if (base)
		{
			snprintf(tried, sizeof(tried), "%s%s", base, path);
			if (exists(tried))
				snprintf(out, size, "%s", tried);
		}
		SDL_free(base);
	}
}
