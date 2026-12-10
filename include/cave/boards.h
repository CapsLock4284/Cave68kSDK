/**
 *    Name:        boards.h
 *    Description: the games' boards the SDK describes (cave/board.h): one cave_board_desc each
 *    Version:     0.1.0 (draft)
 *    Created:     15-11-2026
 *
 *    license:BSD-3-Clause
 */
#ifndef CAVE_BOARDS_H
#define CAVE_BOARDS_H

#include "cave/board.h"

#ifdef __cplusplus
extern "C" {
#endif

/* DonPachi (Cave, AT-C01DP-2; MAME's donpachi and its clones): src/boards/donpachi.c */
extern const cave_board_desc cave_board_donpachi;

/* DoDonPachi (Cave, ATC03D2; MAME's ddonpach and ddonpachj): src/boards/ddonpach.c. Its bus, ROM set, picture and
   sound (a YMZ280B) */
extern const cave_board_desc cave_board_ddonpach;

/* ESP Ra.De. (Cave, ATC04; MAME's esprade, espradej and espradejo): src/boards/esprade.c. DoDonPachi's bus with three
   whole 8-bit layers, the 013's zooming sprites (8 bits a pixel) and a YMZ280B */
extern const cave_board_desc cave_board_esprade;

/* Guwange (Cave, ATC05; MAME's guwange and guwanges): src/boards/guwange.c. ESP Ra.De.'s board at other places (work
   RAM at 200000, the YMZ280B at 800000, the inputs and the EEPROM at D00010-D00013: cave_io_desc) */
extern const cave_board_desc cave_board_guwange;

#ifdef __cplusplus
}
#endif

#endif
