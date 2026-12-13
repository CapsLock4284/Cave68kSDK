# Changelog

What has changed in Cave68kSDK, newest first, by date. The SDK has no releases of its own: each game takes a commit
of it as its `runtime/` submodule.

## 2026-12-13

### Added
- `video.c`: `video_compose` four pixels at a time with NEON on 64-bit ARM (Apple Silicon among them), from
  RetroShopPT's macOS port of DonPachi Recomp (#11; about 4.8 times faster on an M1 Pro, the same picture byte
  for byte). `CAVE_DISABLE_NEON` leaves it out. Checked here against the scalar loop with the NEON instructions
  modelled lane by lane (20,000 random compositions of 1-4 layers, any length: no pixel different), and compiled
  for aarch64.
- `port/paths.c`: a macOS app's files go to the user's own folder (`~/Library/Application Support/<game>/`),
  never inside its `.app`, which is signed (from the same pull request). Outside an app bundle, as before.

## 2026-12-10

### Fixed
- Guwange's EEPROM: the program writes its lines as a word to D00010, and they are the low byte (MAME's handler is at
  D00011); the bus took the high byte, so the EEPROM never answered and the game ran with no settings (its screen
  upside down, its high scores blank). An EEPROM region's `unit` 1 now means the odd address's byte. The other boards
  (`unit` 0) are the same as before. Guwange's program on MAME's 68000 (Guwange Recomp's `tools/cref`) takes the
  board from here too, so the two had agreed on the wrong thing: they agree again with it fixed (6,000 frames).

### Added
- `boards/guwange.c`: Guwange's credits (the word at $201010, two a game when bit 0 of $201447 is set), so
  `free_play.c` works for it.
- `video.c`: the layers' and the sprites' flips (tmap038's and sprite013's, MAME's offsets with them), for Guwange's
  flip-screen setting. DonPachi, DoDonPachi and ESP Ra.De. never set them: their pictures are the same as before.
- `cave_io_desc.ports` (`cave/board.h`): the board's input ports made from the players' inputs, where they are wired
  otherwise than DonPachi's (Guwange's: a byte a player in IN0, the coins and the test switch in IN1). NULL: as
  before.

## 2026-12-09

### Added
- **Guwange's board** (`src/boards/guwange.c`, `cave_board_guwange`): ESP Ra.De.'s board at other places (work RAM
  at 200000, the video registers at 300000, the YMZ280B at 800000, the inputs at D00010 and D00012); its two
  versions' ROM sets (the Master and the Special), the sprite ROMs 32 MB. Its translated program boots and plays to
  stage 1 (Guwange Recomp's tests/boot.c); not checked against MAME yet.
- `cave_io_desc` (`cave/board.h`, the description's `io`): the EEPROM's line bits and its data out's bit, where a
  board has them elsewhere than DonPachi's (Guwange: bits 7, 5 and 6; the data out IN1's bit 7). NULL: as before.
- `cave_work_ram_base` (`cave/machine.h`): where the description puts the work RAM (`data_at` and `data_record` take
  it, not DonPachi's 100000).

### Changed
- The bus: a read skips the EEPROM's lines and a write skips the inputs, so one address can be both (Guwange's
  D00010: IN0 read, the EEPROM's lines written). The other boards have none such: the same as before for them.

## 2026-12-04

### Fixed
- `game_program.c`: a save state freed is kept for the next one's memory (one at most) instead of given back and
  asked for again: the port's look-ahead picture saves and frees one every frame, and that step stalled now and then
  on Windows, up to a third of a second (the owner's FPS logs, ESP Ra.De. and DoDonPachi). The game is the same at
  every frame with it (ESP Ra.De., 20,000 frames with the look-ahead and save states, AddressSanitizer clean).

### Added
- `boards/esprade.c`: ESP Ra.De.'s credits (the word at $101226, two a game when bit 0 of $101299 is set), so
  `free_play.c` works for it: Start with no credit drops a coin in, then presses Start.
- `boards/esprade.c`: ESP Ra.De.'s sounds in their groups (the music #0-#11, the voices #56-#85 of the program's
  table of 86 at $65FDC, the rest effects), for the music, effects and voices volumes.

## 2026-12-03

### Fixed
- `video.c`: a sprite reaching past the screen's left edge took its row's address from left of the row (the pixels
  written were all on the screen, but the address itself is undefined in C: UBSan found it, DoDonPachi Recomp's
  tests/soak.sh). Each pixel's place now counted from the row's start.

### Added
- `tasks.c`: built with AddressSanitizer, each switch of the tasks' stacks (ucontext's) is told to it
  (`__sanitizer_start_switch_fiber`), so it knows which stack is in use; without it, it reported overflows that
  weren't. Nothing changes in a build without it.
- `game_program.c`: built with AddressSanitizer, a save state copies the game task's stack byte by byte unwatched
  (the sanitizer's guards between its frames are copied as they are); memcpy as before otherwise.

## 2026-12-02

### Added
- The home versions' music (DonPachi Recomp issue #8): `port/cd_audio.c`, a CD's audio tracks from the player's own
  disc (a .chd, a .cue with its .bin files, a .zip of WAV tracks, or WAV/FLAC files), and `port/hq_music.c`, a song's
  track played in place of the arcade's music from where its song begins, looped with a short crossfade, read on a
  thread, mixed in stereo at 48 kHz. libchdr (BSD-3-Clause) in `port/third_party/libchdr` for the .chd and FLAC.
- `port/flac_write.c`, a FLAC encoder of the project's own (CD audio, lossless, about 60%), and
  `port/music_extract.c`, a disc's audio tracks copied into a folder as FLAC files on a thread; `cd_audio.c` takes a
  folder's own tracks before a disc in it.
- `hq_music_ended` and `hq_music_prefetch` (port/hq_music.h): a song that doesn't loop told when it has ended, and a
  track read before it is wanted, so a game can play one track after another (DoDonPachi's ending, then the
  Saturn's credits) with no moment of the arcade's music between them.

### Fixed
- `hq_music.c`: a song looped from the very start of its track (DoDonPachi's stages 2 and 3, on both discs) crashed
  the program at its first loop: the crossfade read the music before the track's start, a negative index wrapped.
  The crossfade is now no longer than the music before the loop's start, and a sample before the track is silence.

## 2026-11-28

### Changed
- The CRT look by percentage (port/crt.h): crt_draw's level and crt_set_curve take 0 to 100 (CRT_OFF 0,
  CRT_LIGHT 60 and CRT_FULL 100, the same looks as before); the looks in between drawn from nothing to LIGHT and LIGHT to FULL.

### Added
- `video_set_dim` (cave/video.h): the background layers dimmed by a percentage, the sprites and a game's text
  layer as they are, for the picture only (DoDonPachi Recomp issue #4: the bullets easier to see on a bright stage).
- `crt_set_curve` (port/crt.h): the CRT look's curve apart from its level (DonPachi Recomp issue #6: a level's
  lines, stripes and glow on a flat screen): CRT_CURVE_AS_LEVEL (the default, as before), CRT_OFF, CRT_LIGHT,
  CRT_FULL.

## 2026-11-27

### Added
- **ESP Ra.De.'s board** (`src/boards/esprade.c`, `cave_board_esprade`): DoDonPachi's bus with three whole 8-bit
  layers, the YMZ280B, the VBLANK's interrupt 2,000 µs early; its three versions' ROM sets.
- **The 013's zooming sprites** (`CAVE_SPRITES_013_ZOOM`): sprite013.cpp's zooming format and drawing (each pixel
  at most once, as MAME), and sprites at 8 bits a pixel (`sprite_bits`, MAME's layout_sprites_8bpp).
- `CAVE_LOAD_LONG_SWAPPED`: ROM_LOAD32_WORD_SWAP.
- `m68k_passed` (game/support.h): a value a routine pushes for the routines it then calls, which read it from its
  stack (ESP Ra.De.'s 03AF1C), handed over by the translated C.
- `m68k_saved` (game/support.h): words a routine pushes in a loop and pops back after a call, kept by the runtime for
  the translated C (ESP Ra.De.'s 03B7D8).
- `cave_write_seen` (cave/machine.h): a probe hook for the tools, each write to the board's devices (not the work
  RAM) with its address, data and mask.

### Changed
- `video.c`: the no-zoom sprite drawing as a function of its own (DonPachi's pictures the same).

### Fixed
- The interrupt's cause read at the very cycle the VBLANK comes: the VBLANK counts as begun for that read
  (`cave_vblank_due`, set by game_program.c in a timed program), as MAME's 68000 sees it. ESP Ra.De. polled it there
  in its 5th game frame and counted its random index one round off.

## 2026-11-26

### Added
- **The port kit** (`port/`): the SDL2 parts every game's port shares, as DonPachi Recomp and DoDonPachi Recomp had
  them, now in one place: where the player's files are kept (`paths.c`, the game's names from its build:
  `CAVE_PORT_FOLDER`, `CAVE_PORT_STEM`), background saving, the updater, the pixel-art scalers, the per-layer
  filter, the CRT look, and the gadget panels' drawing with its font (Chakra Petch, SIL OFL 1.1) and
  `tools/make_gadget_font.py`. Built into each game as the same machine code as before.
- `cave_irq_cause_read`: a hook for the test tools on each read of the interrupt's cause and the OKI M6295s' status,
  with the value read (the games' checks against the real MAME).

## 2026-11-25

### Changed
- **The VBLANK's interrupt 90 µs before the frame's end**, as MAME's `cave.cpp` has it (`vblank_lead_usec` in the
  board description; `program_set_vblank_lead`, off for older replays).
- `program_at_screen_vblank`: a call at the screen's own VBLANK, the lead after the interrupt, where MAME draws the
  picture.

## 2026-11-20

### Added
- The picture in planes (`video_draw_planes`, `video_compose`): each layer and the sprites apart, for a port to scale
  them one by one.

## 2026-11-19

### Added
- Sound groups: music, effects and voices with their own levels (`cave_sound_set_level`), for OKI boards and the
  YMZ280B; DonPachi's and DoDonPachi's.

## 2026-11-17

### Added
- Free play for every game: each board description says where its credits are.
- The look-ahead picture's support: `cave_sound_quiet`; save states that keep the program's timing and the
  EEPROM's transfer.

### Changed
- The picture 3.7 times faster (the layers in one pass, the sprites clipped once), the same pictures.

## 2026-11-15 to 2026-11-16

### Added
- **DoDonPachi**: its board description (bus, ROM sets World and Japan, byte-interleaved loads, a 64 KB palette in
  banks of 256), its 8-bit text layer, word-swapped sprites, the interrupt cause's bit 2, the layers' row-scroll and
  row-select, and the YMZ280B (its voices, mix and interrupt at the sample a voice ends).
- Traced builds can log their blocks (`game_trace_file`), for frame-by-frame checks against the original.
- **Board descriptions**: the memory map, ROM set, picture and sound as data (`include/cave/board.h`), DonPachi
  first; the README, CMake build, licence and notices.

## Before 2026-11-15

The runtime as part of DonPachi Recomp (its history is kept here): the board, its video and sound (two OKI M6295s
and an NMK112), the EEPROM, the ROM set reader, the arcade's slowdown counted instruction by instruction, save
states, cheats and the Japanese version.
