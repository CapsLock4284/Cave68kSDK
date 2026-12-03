# Notices

Cave68kSDK contains code written after, or taken from, the following projects. All are under the
BSD-3-Clause licence, but for the port kit's sources named below.

## MAME

https://github.com/mamedev/mame — BSD-3-Clause, copyright the MAME contributors. The board, video and
sound code follow these files (each source file names the parts it follows and their authors):

- the Cave driver, `cave.cpp` and `cave_v.cpp` (Luca Elia and others): the memory maps, the ROM sets, the
  interrupts, the EEPROM wiring, the screen
- `sprite013.cpp`: the 013 sprites
- `src/devices/video/tmap038.cpp`: the 038 tile layers
- `src/devices/sound/okim6295.cpp` (Mirko Buffoni, Aaron Giles), `okiadpcm.cpp` (Andrew Gardner, Aaron
  Giles): the M6295 and its ADPCM
- `src/devices/machine/nmk112.cpp` (Alex W. Jackson): the NMK112
- `src/devices/sound/ymz280b.cpp` (Aaron Giles): the YMZ280B
- `src/emu/sound.cpp`, `resampler.cpp`, `audio_effects/filter.cpp`: the resampler and the output filter

## The port kit (`port/`)

- `port/scaler.c`: this project's own code, after the published algorithms: Scale2x/Scale3x (EPX, as
  AdvanceMAME describes it), xBR (Hyllian, whose shaders are under the MIT licence) and MMPX (Morgan McGuire and
  Mara Gagiu, 2021, MIT licence).
- `port/gadget_canvas.c`: the glyphs' filling after font-rs (Raph Levien, Apache-2.0/MIT: its accumulation
  rasteriser, written again in C).
- `port/gadget_font.h`: the outlines of [Chakra Petch](https://github.com/cadsondemak/Chakra-Petch), Copyright 2018
  The Chakra Petch Project Authors, under the SIL Open Font License 1.1 (`port/fonts/OFL-ChakraPetch.txt`). A game
  that uses it carries that licence with its program.
- `port/flac_write.c`: this project's own FLAC encoder, after the format's specification (xiph.org; RFC 9639).
- `port/third_party/libchdr/`: [libchdr](https://github.com/rtissera/libchdr) as it is (`VERSION.txt` says which),
  BSD-3-Clause, Copyright Romain Tisserand (its `LICENSE.txt`), with its own LZMA SDK (public domain), miniz
  (Unlicense), Zstandard (BSD, Copyright Meta Platforms, Inc. and affiliates: `deps/zstd-1.6.0/LICENSE`) and
  dr_flac (David Reid, public domain or MIT-0). `port/cd_audio.c` reads the player's .chd and FLAC files with it; a
  game that uses it carries libchdr's and Zstandard's licences with its program.
- The port kit uses [SDL2](https://www.libsdl.org/) (zlib licence), which a game supplies.

## tmntarcade-decomp

The runtime's structure and its .zip reading (`src/rom_set.c`, `src/inflate.c`) come from
tmntarcade-decomp's runtime, BSD-3-Clause, copyright (c) 2026 Sebastian Toyos. Its licence is in
`LICENSE.tmnt-runtime`.
