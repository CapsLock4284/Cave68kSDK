/**
 *    Name:        guwange.c
 *    Description: Guwange's board described (cave/board.h): its bus, ROM set, picture and sound
 *    Version:     0.1.0 (draft)
 *    Created:     09-12-2026
 *
 *    license:BSD-3-Clause
 *    After MAME's src/mame/atlus/cave.cpp (BSD-3-Clause, Luca Elia and others): guwange_map, guwange_eeprom_w,
 *    INPUT_PORTS_START( guwange ), ROM_START( guwange ) and ROM_START( guwanges ), the guwange machine (the esprade
 *    one with its own bus) and init_guwange.
 *      000000-0FFFFF  program ROM (two chips, u0127 the words' high bytes)     200000-20FFFF  work RAM
 *      300000-30007F  video registers (300000-300007 read: the interrupt's cause)     400000-40FFFF  sprite RAM
 *      500000-507FFF  layer 0 (038)     600000-607FFF  layer 1 (038)     700000-707FFF  layer 2 (038)
 *      800000-800003  YMZ280B
 *      900000/A00000/B00000  layers 0, 1, 2: their 3 registers     C00000-C0FFFF  palette
 *      D00010  inputs 1 (read), the EEPROM's lines (D00011 written)
 *      D00012  inputs 2 + the EEPROM's data out (bit 7)
 *    ESP Ra.De.'s devices at other places. The program's chips checked by its reset vector: u0127 as the high bytes
 *    gives the stack at 210000 and the start at 006CCA (the Special version's 0077DA).
 *    The picture and the sound as ESP Ra.De.'s (the guwange machine is the esprade one): all three layers 8 bits a
 *    pixel; the sprites the 013's zooming format, 8 bits a pixel, granularity 256, their ROMs ROM_LOAD32_WORD_SWAP
 *    (u083 and u082 the first 16 MB, u086 and u085 the third 8 MB and again the fourth: ROM_RELOAD). A YMZ280B at
 *    16.9344 MHz. The VBLANK's interrupt 2,000 us before the frame's end (init_guwange: m_time_vblank_irq = 2000).
 *    The EEPROM's lines (guwange_eeprom_w): bit 7 data in, 5 select, 6 clock (0-3 the coin counters and lockouts);
 *    its data out IN1's bit 7.
 *    Not checked yet against the pictures and the sound: all of it (the program does not run yet).
 */
#include "cave/boards.h"
#include "cave/machine.h"

#include <stddef.h>

static const cave_region guwange_map[] = {
	{ 0x000000u, 0x100000u, CAVE_REGION_PROGRAM, 0, 0, 0 },
	{ 0x200000u, 0x210000u, CAVE_REGION_WORK_RAM, 0, 0, 0 },
	{ 0x300000u, 0x300080u, CAVE_REGION_VIDEO_REGS, 0, 0, 0 },
	{ 0x400000u, 0x410000u, CAVE_REGION_SPRITE_RAM, 0, 0, 0 },
	{ 0x500000u, 0x508000u, CAVE_REGION_LAYER_RAM, 0, 0, 0 },
	{ 0x600000u, 0x608000u, CAVE_REGION_LAYER_RAM, 1, 0, 0 },
	{ 0x700000u, 0x708000u, CAVE_REGION_LAYER_RAM, 2, 0, 0 },
	{ 0x800000u, 0x800004u, CAVE_REGION_YMZ280B, 0, 0, 0 },
	{ 0x900000u, 0x900006u, CAVE_REGION_LAYER_REGS, 0, 0, 0 },
	{ 0xA00000u, 0xA00006u, CAVE_REGION_LAYER_REGS, 1, 0, 0 },
	{ 0xB00000u, 0xB00006u, CAVE_REGION_LAYER_REGS, 2, 0, 0 },
	{ 0xC00000u, 0xC10000u, CAVE_REGION_PALETTE, 0, 0, 0 },
	{ 0xD00010u, 0xD00012u, CAVE_REGION_INPUTS, 0, 0, 0 },
	{ 0xD00010u, 0xD00012u, CAVE_REGION_EEPROM, 1, 0, 0 },    /* (the lines D00011's: the low byte) */
	{ 0xD00012u, 0xD00014u, CAVE_REGION_INPUTS, 1, 0, 0 },
};

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* the files, in the same order in both versions: the Special version's own program, the rest the Master's */
enum { U0127, U0129, U083, U082, U086, U085, U101, U10102, U10103, U0462, EEPROM };

#define COMMON_FILES \
	{ "u083.bin", 0xadc4b9c4u, 0x800000u }, \
	{ "u082.bin", 0x3d75876cu, 0x800000u }, \
	{ "u086.bin", 0x188e4f81u, 0x400000u }, \
	{ "u085.bin", 0xa7d5659eu, 0x400000u }, \
	{ "u101.bin", 0x0369491fu, 0x800000u }, \
	{ "u10102.bin", 0xe28d6855u, 0x400000u }, \
	{ "u10103.bin", 0x0fe91b8eu, 0x400000u }, \
	{ "u0462.bin", 0xb3d75691u, 0x400000u }, \
	{ "eeprom-guwange.bin", 0xc3174959u, 0x000080u }

static const cave_rom_file master_files[] = {
	{ "gu-u0127.bin", 0xf86b5293u, 0x080000u },
	{ "gu-u0129.bin", 0x6c0e3b93u, 0x080000u },
	COMMON_FILES,
};

static const cave_rom_file special_files[] = {
	{ "gu-u0127b.bin", 0x64667d2eu, 0x080000u },
	{ "gu-u0129b.bin", 0xa99c6b6cu, 0x080000u },
	COMMON_FILES,
};

static const cave_rom_version guwange_versions[] = {
	{ "guwange", "MASTER", -1, master_files },        /* Japan, 1999 6/24 Master Ver 16:55 */
	{ "guwanges", "SPECIAL", 0, special_files },      /* Japan, 2000 7/ 7 Special Ver 13:22 */
};

static const cave_rom_load guwange_loads[] = {
	{ U0127, CAVE_ROM_PROGRAM, CAVE_LOAD_EVEN, 0 },
	{ U0129, CAVE_ROM_PROGRAM, CAVE_LOAD_ODD, 0 },
	{ U083, CAVE_ROM_SPRITES, CAVE_LOAD_LONG_SWAPPED, 0x0000000u },
	{ U082, CAVE_ROM_SPRITES, CAVE_LOAD_LONG_SWAPPED, 0x0000002u },
	{ U086, CAVE_ROM_SPRITES, CAVE_LOAD_LONG_SWAPPED, 0x1000000u },
	{ U085, CAVE_ROM_SPRITES, CAVE_LOAD_LONG_SWAPPED, 0x1000002u },
	{ U086, CAVE_ROM_SPRITES, CAVE_LOAD_LONG_SWAPPED, 0x1800000u },    /* (ROM_RELOAD) */
	{ U085, CAVE_ROM_SPRITES, CAVE_LOAD_LONG_SWAPPED, 0x1800002u },
	{ U101, CAVE_ROM_LAYER0, CAVE_LOAD_PLAIN, 0 },
	{ U10102, CAVE_ROM_LAYER1, CAVE_LOAD_PLAIN, 0 },
	{ U10103, CAVE_ROM_LAYER2, CAVE_LOAD_PLAIN, 0 },
	{ U0462, CAVE_ROM_SOUND0, CAVE_LOAD_PLAIN, 0 },
	{ EEPROM, CAVE_ROM_EEPROM, CAVE_LOAD_PLAIN, 0 },
};

static const cave_rom_desc guwange_roms = {
	"GUWANGE-DATA",
	{ 0x100000u, 0x2000000u, 0x800000u, 0x400000u, 0x400000u, 0, 0x400000u, 0, 0x80u },
	COUNT(master_files),
	guwange_versions, COUNT(guwange_versions),
	guwange_loads, COUNT(guwange_loads),
};

static const cave_video_desc guwange_video = {
	3, 0,                       /* three whole layers */
	0x13, -0x12,                /* (MAME's video_start: no kludge for this game) */
	0x4000, 0x4000 + 63 * 256,  /* the layers' colours from 4000; the background pen the layers' last bank, as MAME's
	                               m_background_pen */
	CAVE_SPRITES_013_ZOOM, 0x2000u,
	0x8000u,                    /* the palette: C00000-C0FFFF */
	7u,                         /* all three layers 8 bits a pixel */
	256u,                       /* the sprites' colour code a bank of 256 (granularity 256) */
	0,
	8u,                         /* the sprites 8 bits a pixel */
};

static const cave_sound_desc guwange_sound = {
	CAVE_SOUND_YMZ280B,
	{ 16934400u, 0 }, 384u,     /* (the YMZ280B: 16.9344 MHz) */
	{ 1.0, 0.0 },
	0, 0,
	{ 0u, 0u },                 /* all effects until the music and voices are told apart */
	NULL, 0,
};

/* guwange_eeprom_w: bit 7 the data in, 5 the select, 6 the clock; the data out IN1's bit 7 (INPUT_PORTS_START(
   guwange): PORT_BIT( 0x0080, IP_ACTIVE_HIGH, IPT_CUSTOM ) ... do_read) */
/* The players' inputs (cave/machine.h's bits, a word a player, active low) as Guwange's ports have them (MAME's
   INPUT_PORTS_START( guwange ), active low): IN0 a byte a player, Start 0x01, up 0x02, down 0x04, left 0x08, right
   0x10, buttons 0x20, 0x40, 0x80, player 2's the high byte; IN1 coin 1 0x01, coin 2 0x02, the test switch 0x04
   (player 1's CAVE_SERVICE), the service coin 0x08 (player 2's), the other bits high (the EEPROM's, bit 7, put in
   after) */
static unsigned guwange_player(uint16_t in)
{
	const unsigned held = (uint16_t)~in;

	return (held & CAVE_START ? 0x01u : 0u) | (held & CAVE_UP ? 0x02u : 0u) | (held & CAVE_DOWN ? 0x04u : 0u)
		| (held & CAVE_LEFT ? 0x08u : 0u) | (held & CAVE_RIGHT ? 0x10u : 0u) | (held & CAVE_BUTTON1 ? 0x20u : 0u)
		| (held & CAVE_BUTTON2 ? 0x40u : 0u) | (held & CAVE_BUTTON3 ? 0x80u : 0u);
}

static uint16_t guwange_ports(int unit, uint16_t in0, uint16_t in1)
{
	if (unit == 0)
		return (uint16_t)~(guwange_player(in0) | guwange_player(in1) << 8);
	return (uint16_t)~(((uint16_t)~in0 & CAVE_COIN ? 0x01u : 0u) | ((uint16_t)~in1 & CAVE_COIN ? 0x02u : 0u)
		| ((uint16_t)~in0 & CAVE_SERVICE ? 0x04u : 0u) | ((uint16_t)~in1 & CAVE_SERVICE ? 0x08u : 0u));
}

static const cave_io_desc guwange_io = { 0x80u, 0x20u, 0x40u, 0x0080u, guwange_ports };

/* The VBLANK's interrupt 2,000 us before the frame's end (MAME's init_guwange: m_time_vblank_irq = 2000). The
   credits for free play: the word at $201010 (a coin adds one, the start (004F9A) takes one, or two when bit 0 of the
   settings' byte at $201447 is set: the EEPROM's, copied there as the board starts). The Master version's; the
   Special version's program is not translated yet */
static const cave_credits_desc guwange_credits = { 0x201010u, 0x201447u, 0 };

const cave_board_desc cave_board_guwange = {
	"guwange", guwange_map, COUNT(guwange_map), &guwange_roms, &guwange_video, &guwange_sound,
	&guwange_credits, 2000u, &guwange_io
};
