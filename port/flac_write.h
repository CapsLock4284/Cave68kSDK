/**
 *    Name:        flac_write.h
 *    Description: CD audio written as a FLAC file: 44.1 kHz, 16-bit, stereo, losslessly, about half its size
 *    Version:     0.1.0
 *    Created:     02-12-2026
 *
 *    license:BSD-3-Clause
 *    Cave68kSDK's port kit, for music_extract.h: this project's own encoder, after the FLAC format's specification
 *    (xiph.org's; RFC 9639): blocks of 4,096 samples, each stereo block as left and right, left and side, side and
 *    right, or mid and side (the smallest), each channel by FLAC's fixed predictors (orders 0 to 4) with Rice-coded
 *    residuals in up to 64 partitions, or as a constant, or verbatim, whichever is smallest. No MD5 (FLAC's "not
 *    known"). Any FLAC decoder reads it; cd_audio.h's (dr_flac) is checked against it
 */
#ifndef FLAC_WRITE_H
#define FLAC_WRITE_H

#include <stdbool.h>
#include <stdint.h>

/* 'frames' samples (left and right interleaved, 44.1 kHz) written to 'path' as a FLAC file: false if it can't be
   (the file left half written: the caller writes to a temporary name and renames it) */
bool flac_write_file(const char *path, const int16_t *stereo, uint32_t frames);

#endif
