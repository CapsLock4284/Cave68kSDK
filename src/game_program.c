/**
 *    Name:        game_program.c
 *    Description: the decompiled program's runtime: its data read from the program ROM, the tables it loads by
 *                 name, the status register and the interrupt, and its frames, a frame at a time for the port
 *    Version:     0.1.0 (draft)
 *    Created:     09-11-2026
 *
 *    license:BSD-3-Clause
 *    After tmntarcade-decomp's runtime/src/game_program.c (BSD-3-Clause, Sebastian Toyos:
 *    runtime/LICENSE.tmnt-runtime). DonPachi reads its data from the ROM set's program region, as the board does,
 *    not from extracted assets.
 *    Two programs can be in the game: the US one (src/) and the Japanese (src_jpn/, built with its names as jpn_NAME:
 *    DONPACHI_JAPAN_PROGRAM); program_start runs the one of the ROM set loaded (rom_set.version).
 */
#include "game/support.h"

#include "cave/machine.h"
#include "cave/program.h"
#include "cave/board.h"
#include "cave/rom_set.h"
#include "host/tasks.h"

#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_MSC_VER)
#include <malloc.h>
#define stack_alloca _alloca
#define NOINLINE __declspec(noinline)
#else
#include <alloca.h>
#define stack_alloca alloca
#define NOINLINE __attribute__((noinline))
#endif

/* The game task's stack copied out or back (a save state). Built with AddressSanitizer (the test tools': a game's
   tests/soak.sh), byte by byte and not looked at: the stack holds its guards between the frames' locals, which a
   save state copies as they are; otherwise memcpy */
#if defined(__SANITIZE_ADDRESS__)
#define STACK_COPY_UNWATCHED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define STACK_COPY_UNWATCHED 1
#endif
#endif
#ifdef STACK_COPY_UNWATCHED
__attribute__((no_sanitize_address)) static void stack_copy(void *to, const void *from, size_t size)
{
	volatile unsigned char *const out = to;
	const volatile unsigned char *const in = from;

	for (size_t at = 0; at < size; at++)
		out[at] = in[at];
}
#else
#define stack_copy memcpy
#endif

#define SR_MASK      0xA700u    /* the system byte: trace, supervisor, the interrupt mask */
#define FRAME_CYCLES ((uint64_t)CAVE_CPU_CLOCK * CAVE_FRAME_USEC / 1000000u)    /* 278,016: a frame of the 68000 */
#define RESET_CYCLES 34u           /* the 68000's reset (its stack pointer and first PC read) before its first
                                      instruction, as MAME's core counts it */
#define WAIT_ROUND_MOST 64u        /* more than a round of the wait loop takes (DonPachi's: 46 cycles), less than any
                                      frame's work: a frame_wait sooner than this after the VBLANK's interrupt is in
                                      the wait that interrupt ended */
#define SR_S         0x2000u
#define MAX_DEPTH    16
#define MAX_TABLE    0x10000u   /* the bytes of a table's copy, at most */

static uint32_t status = 0x2700u;
static uint32_t saved[MAX_DEPTH];
static size_t depth;
static uint32_t interrupts;
static host_task *port_task, *game_task;
static jmp_buf restart;            /* (run_program's start, on the game task's own stack: program_reset) */
static bool reset_pending;
static bool started;               /* the program has begun (its first frame run): before, a reset is nothing to do */

/* the board's time (game/support.h): the 68000's cycles, when the next VBLANK comes, and when the next of the board's
   events comes (the VBLANK, or a YMZ280B board's sound chip's interrupt: cave_sound_event_at) */
uint64_t m68k_time = RESET_CYCLES, m68k_event_at = FRAME_CYCLES;
uint32_t m68k_passed;    /* (game/support.h) */
uint16_t m68k_saved[M68K_SAVED_MOST];    /* (game/support.h) */
uint32_t m68k_saved_count;
static uint64_t m68k_vblank_at = FRAME_CYCLES;
uint32_t m68k_extra;    /* (the data's or a branch's cycles m68k_cycles added to the instruction m68k_block ends) */
static bool slowdown = true;       /* the port's setting: a VBLANK may come while the program works */
static bool vblank_lead = true;    /* the VBLANK early, by the board's description (program_set_vblank_lead) */

/* the cycles the VBLANK's interrupt comes before the frame's end: the description's vblank_lead_usec (MAME's
   m_time_vblank_irq), or 0. The VBLANKs then fall at FRAME_CYCLES * N less these from the power on (and from a
   reset), the frame's length the same */
static uint64_t lead_cycles(void)
{
	return vblank_lead && cave_board_description
		? (uint64_t)cave_board_description->vblank_lead_usec * (CAVE_CPU_CLOCK / 1000000u) : 0u;
}
static bool timed;                 /* the program counts its cycles */
static uint64_t screen_at = UINT64_MAX;    /* the screen's own VBLANK to come (program_at_screen_vblank), or none */
static uint64_t slow_frames;       /* the VBLANKs that came while it worked */
static bool lagged;                /* the last one did */
static uint64_t time_at_wait = RESET_CYCLES;    /* the time as the program last waited (another since: it counts
                                                   its cycles) */
static uint64_t last_frame_cycles; /* the cycles of the program's last frame's work: from its VBLANK to its wait */
static bool waiting;               /* in its wait loop (a timed program with slowdown: it goes round it) */
static uint64_t work_began;        /* when the frame's work began: the VBLANK that ended the wait */
static uint64_t handled_at;        /* when the VBLANK's interrupt was last done */

/* The save states (program_state_save): where the program waits for its frame, on its stack. next_frame keeps the
   registers there (frame_registers) before it hands the frame to the port, and the stack from there up to
   run_program's frame is the rest of what the program is doing: the C's locals, which hold the 68000's registers,
   and the calls it is in */
static jmp_buf frame_registers;
static uintptr_t stack_top;        /* (run_program's frame: the game task's stack is below it) */
static uintptr_t stack_bottom;     /* (next_frame's, at the frame just handed over: a little below its locals) */
static const program_state *state_pending;
static bool pending_freed;          /* program_state_free had the pending state: freed once it is put back (or dropped) */

static void release(program_state *state);

/* the pending state let go of (another loaded, or none: a reset, a program switched): freed if its owner had freed it */
static void drop_pending(void)
{
	if (state_pending && pending_freed)
		release((program_state *)state_pending);
	state_pending = NULL;
	pending_freed = false;
}
#define STACK_MARGIN 512u          /* below next_frame's locals: its own frame, wherever the compiler puts it */

struct program_state
{
	cave_machine board;
	uint32_t status;
	uint32_t saved[MAX_DEPTH];
	size_t depth;
	uint32_t interrupts;
	uint64_t time, vblank_at, slow_frames, work_began, handled_at, time_at_wait, last_frame_cycles, screen_at;
	bool waiting, timed;    /* (timed: the program has counted its cycles yet; it has not in its first frames, as it
	                           starts: a state from then put back after a frame that has must not be taken as timed) */
	jmp_buf registers;
	uintptr_t bottom, top;
	size_t stack_size;
	size_t capacity;               /* the stack its memory has room for (a spare one reused: release) */
	unsigned char stack[];         /* the game task's stack, bottom to top */
};

/* A state freed is kept for the next save rather than given back (the largest one, if two are): the port's
   look-ahead picture saves and frees one every frame (about 300 KB: the board and the game task's stack), and that
   step stalled now and then on Windows, up to a third of a second (the owner's FPS logs, ESP Ra.De. and DoDonPachi,
   04-12-2026): the allocation, and the fresh memory's first touch, are the likely cause. One kept: the memory of
   one state more, never more than that */
static program_state *spare;

static void release(program_state *state)
{
	if (!state)
		return;
	if (spare && spare->capacity >= state->capacity)
	{
		free(state);
		return;
	}
	free(spare);
	spare = state;
}

/* ---- stopping, with where ---- */

static GAME_NORETURN void stopped(const char *what, uint32_t address)
{
	fprintf(stderr, "68000 stopped: %s %06X (frame %llu)\n", what, (unsigned)address & 0xFFFFFFu,
		(unsigned long long)cave_board.frame);
	exit(3);
}

void invalid_jump(uint32_t address)
{
	stopped("a jump no case of its switch has, to", address);
}

void lost_stack(uint32_t address)
{
	stopped("the code keeps a stack the C does not have, at", address);
}

/* A traced build's report (tools/decompile.py --trace: every function and block calls these): each address, a line
   in game_trace_file while a test sets it (DoDonPachi Recomp's tests/slowdown_check_trace: one frame's blocks, to line
   up with the original's on MAME's 68000); and with DUMP_AT=ADDR in the environment, the board's memories as the run
   first comes to ADDR (port_dump.bin). A build without --trace never calls them */
FILE *game_trace_file;

void game_trace(uint32_t address)
{
	if (game_trace_file)
		fprintf(game_trace_file, "%06X\n", (unsigned)address & 0xFFFFFFu);
}

void game_trace_block(uint32_t address)
{
	static int dumped;

	if (!game_trace_file)
		return;
	if (!dumped && getenv("DUMP_AT") && (address & 0xFFFFFFu) == strtoul(getenv("DUMP_AT"), NULL, 16))
	{
		dumped = 1;
		cave_dump("port_dump.bin");
	}
	fprintf(game_trace_file, "%06X\n", (unsigned)address & 0xFFFFFFu);
}

/* ---- the program's data: the program ROM, or the work RAM where the program set a pointer there ---- */

const uint8_t *data_at(uint32_t address)
{
	address &= 0xFFFFFFu;
	if (address < rom_set_region_size(CAVE_ROM_PROGRAM))
		return &rom_set.program[address];
	if (address >= cave_work_ram_base && address < cave_work_ram_base + CAVE_WORK_RAM_SIZE)
		return cave_work_ram_byte(address);
	stopped("the program read data where it has none, at", address);
}

/* A record of the program's data, its bytes the other way round (game/support.h) */
#define RECORD_COPIES 32
#define RECORD_MAX    64u

const void *data_record(uint32_t address, uint32_t size)
{
	static uint8_t copies[RECORD_COPIES][RECORD_MAX];
	static unsigned next;
	uint8_t *copy;

	address &= 0xFFFFFFu;
	if (address >= cave_work_ram_base && address + size <= cave_work_ram_base + CAVE_WORK_RAM_SIZE)
		return cave_work_ram_at(address, size);
	if (size > RECORD_MAX || address + size > rom_set_region_size(CAVE_ROM_PROGRAM))
		stopped("the program read a record it cannot have at", address);
	copy = copies[next++ % RECORD_COPIES];
	for (uint32_t at = 0; at < size; at++)
		copy[size - 1u - at] = rom_set.program[address + at];
	return copy;
}

/* ---- the program the ROM set's version has (src/ or src_jpn/: the registry, the vectors' code, its entry) ---- */

typedef struct
{
	const game_table *tables;
	const size_t *table_count;
	const game_code_entry *code;
	const size_t *code_count;
	void (*entry)(void);
} program_code;

static const program_code us_program = { game_tables, &game_table_count, game_code, &game_code_count, game_entry };

#ifdef DONPACHI_JAPAN_PROGRAM
/* the Japanese program's, as src_jpn/jpn_names.h names them */
extern const game_table jpn_game_tables[];
extern const size_t jpn_game_table_count;
extern const game_code_entry jpn_game_code[];
extern const size_t jpn_game_code_count;
void jpn_game_entry(void);

static const program_code japan_program = { jpn_game_tables, &jpn_game_table_count, jpn_game_code,
	&jpn_game_code_count, jpn_game_entry };
#endif

static const program_code *active = &us_program;

bool program_has_version(int version)
{
#ifdef DONPACHI_JAPAN_PROGRAM
	if (version == DONPACHI_JAPAN)
		return true;
#endif
	return version == DONPACHI_US;
}

/* Every table of the registry (src/table.c): a copy from its address on, each element in the host's order */
static const char *load_tables(void)
{
	static char problem[160];

	for (size_t index = 0; index < *active->table_count; index++)
	{
		const game_table *table = &active->tables[index];
		uint32_t length = rom_set_region_size(CAVE_ROM_PROGRAM) - (table->address & 0xFFFFFFu);
		uint8_t *copy;

		if ((table->address & 0xFFFFFFu) >= rom_set_region_size(CAVE_ROM_PROGRAM))
		{
			snprintf(problem, sizeof(problem), "the program's table %s is outside its ROM", table->name);
			return problem;
		}
		if (length > MAX_TABLE)
			length = MAX_TABLE;
		copy = calloc(1, length + 4u);
		if (!copy)
			return "no memory for the program's tables";
		memcpy(copy, rom_set.program + (table->address & 0xFFFFFFu), length);
		if (table->element > 1)
			for (uint32_t first = 0; first + table->element <= length; first += table->element)
				for (uint32_t low = first, high = first + table->element - 1u; low < high; low++, high--)
				{
					const uint8_t byte = copy[low];

					copy[low] = copy[high];
					copy[high] = byte;
				}
		*table->data = copy;
	}
	return NULL;
}

/* ---- the code the board runs by address (the vectors) ---- */

static void (*code_at(uint32_t address))(void)
{
	size_t low = 0, high = *active->code_count;

	address &= 0xFFFFFFu;
	while (low < high)
	{
		const size_t middle = (low + high) / 2;

		if (active->code[middle].address < address)
			low = middle + 1;
		else
			high = middle;
	}
	if (low < *active->code_count && active->code[low].address == address)
		return active->code[low].function;
	stopped("no code of the program starts at", address);
}

/* ---- the status register and the interrupt ---- */

uint16_t status_system(void)
{
	return (uint16_t)status;
}

void write_status(uint32_t value)
{
	status = value & SR_MASK;
}

void return_from_exception(void)
{
	if (depth)
		status = saved[depth - 1];
}

void (*program_after_vblank)(void);
void (*program_at_screen_vblank)(void);

/* the next of the board's events: the VBLANK, or the sound chip's */
static void schedule(void)
{
	const uint64_t sound = cave_sound_event_at();

	m68k_event_at = sound < m68k_vblank_at ? sound : m68k_vblank_at;
	if (screen_at < m68k_event_at)
		m68k_event_at = screen_at;
}

/* the screen's VBLANK after the vblank interrupt that came at 'vblank': the lead after it (none without one: the
   picture's call then comes as the interrupt returns, take_interrupts) */
static void screen_after(uint64_t vblank)
{
	const uint64_t lead = lead_cycles();

	screen_at = lead && program_at_screen_vblank ? vblank + lead : UINT64_MAX;
}

/* the screen's VBLANK came: the picture's call (its own: nothing of the program's changes) */
static void screen_came(void)
{
	screen_at = UINT64_MAX;
	if (program_at_screen_vblank)
		program_at_screen_vblank();
}

/* the sound chip's interrupt or what comes next changed by the program's access: looked at again as the access's
   instruction ends (its m68k_block) */
static void sound_events_changed(void)
{
	m68k_event_at = 0;
}

void take_interrupts(void)
{
	for (;;)
	{
		const int level = cave_irq_level();
		bool vblank;
		void (*handler)(void);

		if (level == 0 || (uint32_t)level <= (status >> 8 & 7u))
			return;
		vblank = cave_board.vblank_irq;    /* (the VBLANK's, not only the sound chip's) */
		if (depth == MAX_DEPTH)
			stopped("too many interrupts nest, at frame end", 0);
		handler = code_at(data32(4u * (24u + (uint32_t)level)));
		saved[depth++] = status;
		status = (status & ~0x8700u) | SR_S | (uint32_t)level << 8;
		interrupts++;
		if (timed)
			m68k_time += 44u;    /* (the 68000's own work as it takes an interrupt: 44 cycles) */
		handler();
		depth--;
		status = saved[depth];
		if (level == 1 && depth == 0 && vblank)
			handled_at = m68k_time;    /* (a wait the program comes to straight after is the one it ended) */
		if (level == 1 && depth == 0 && vblank && program_after_vblank)
			program_after_vblank();
		if (level == 1 && depth == 0 && vblank && !lead_cycles() && program_at_screen_vblank)
			program_at_screen_vblank();    /* (no lead: the screen's VBLANK is the interrupt's) */
	}
}

/* ---- the frames ---- */

/* The program waits for its next frame: VBLANK starts, and the port has the frame. A reset asked for meanwhile
   (program_reset) starts the program again from its reset vector: back up the game task's own stack to
   run_program, past every call the program is in */
static NOINLINE void restore_state(void);
static void put_state_back(void);

static void next_frame(void);
static uint64_t vblank_time;    /* (the VBLANK's own cycle, for next_frame) */

/* The VBLANK came by an instruction's interrupt point (game/support.h's m68k_block): it comes now, at the
   instruction's end, as on the board. The port has the frame; in the middle of the program's work, the picture as it
   was (the program has not marked a new one ready), and the interrupt is taken then unless the status register
   masks it (then as the program lets it through, in take_interrupts): on the board its handler then runs
   the sound and counts the frame and the random index on, and the program, its work done, waits for the VBLANK
   after. With slowdown off, the VBLANK waits for the program instead, as the frame timing has it */
/* the next VBLANK's cycle, for the interrupt's cause read before the runtime has it (cave/machine.h's
   cave_vblank_due): with the slowdown, a timed program's; none otherwise (the VBLANK then waits for the program) */
static uint64_t vblank_due(void)
{
	return slowdown && timed ? m68k_vblank_at : UINT64_MAX;
}

static void vblank_came(void)
{
	bool was_waiting;

	if (!slowdown)
	{
		m68k_vblank_at = m68k_time + FRAME_CYCLES;
		return;
	}
	vblank_time = m68k_vblank_at;
	m68k_vblank_at += FRAME_CYCLES;
	screen_after(vblank_time);
	was_waiting = waiting;
	lagged = !was_waiting;
	if (was_waiting)
		work_began = m68k_time;    /* (the VBLANK it waited for: its next frame's work begins) */
	else
		slow_frames++;             /* (it came in the middle of the work: a frame of slowdown) */
	waiting = false;
	next_frame();
}

/* The board's events that came by the point 'at' (the VBLANK, and the sound chip's interrupts: a voice's end, at its
   sample), in the order they came; then the interrupts they raised are taken, as the instruction ends */
void m68k_event_came(uint64_t at)
{
	if (screen_at <= at && m68k_vblank_at > at && cave_sound_event_at() > at)
	{
		/* (the screen's VBLANK alone: the picture's, nothing of the board's; the program's timing as without it) */
		screen_came();
		schedule();
		return;
	}
	timed = true;
	for (;;)
	{
		const uint64_t sound = cave_sound_event_at();

		if (screen_at <= at && screen_at <= sound && screen_at < m68k_vblank_at)
			screen_came();
		else if (sound <= at && sound < m68k_vblank_at)
			cave_sound_run_to(sound);
		else if (m68k_vblank_at <= at)
			vblank_came();
		else
			break;
	}
	schedule();
	take_interrupts();
}

static void next_frame(void)
{
	volatile unsigned char here = 0;

	cave_vblank_start();
	cave_board.vblank_began = vblank_time;    /* (its own cycle: the instruction it came in may end after it) */
	stack_bottom = ((uintptr_t)&here - STACK_MARGIN) & ~(uintptr_t)15;
	if (setjmp(frame_registers) == 0)
	{
		host_task_switch(port_task);
		if (state_pending)
			put_state_back();    /* (does not return: it goes on where the state was saved, in its next_frame) */
	}
	if (reset_pending)
	{
		reset_pending = false;
		longjmp(restart, 1);
	}
}

void (*program_at_wait)(void);

void frame_wait(void)
{
	if (m68k_time != time_at_wait)
		timed = true;    /* (cycles counted since the last wait: a timed program) */
	if (slowdown && timed)
	{
		/* the board's way: the program goes round its wait loop, the loop's own blocks counting its time, until
		   the VBLANK comes in it (m68k_block); every round does what the loop does (DonPachi's counts the random
		   index on: how many rounds a frame has to spare is part of its random numbers) */
		if (program_at_wait)
			program_at_wait();    /* (every round: what the program has made ready tells its frames apart) */
		if (m68k_time - handled_at < WAIT_ROUND_MOST)
			return;    /* (a round straight after the VBLANK's interrupt: the rest of the round it came in, the
			              round after it when it came after the round tested its flag, or the first round of a
			              wait it came just before, masked until the wait let it through; the frame's flag is
			              set, and the loop ends as the round tests it) */
		if (!waiting)
			last_frame_cycles = m68k_time - work_began;
		waiting = true;
		time_at_wait = m68k_time;
		return;
	}
	/* (frame timing: the time goes on to the VBLANK, unless the VBLANK came in the program's last cycles) */
	lagged = false;
	last_frame_cycles = m68k_time - time_at_wait;
	if (program_at_wait)
		program_at_wait();
	m68k_time = vblank_time = m68k_vblank_at;
	m68k_vblank_at += FRAME_CYCLES;
	screen_after(vblank_time);
	schedule();
	time_at_wait = m68k_time;
	next_frame();
}

void stop(uint32_t value)
{
	write_status(value);
	while (cave_irq_level() == 0 || (uint32_t)cave_irq_level() <= (status >> 8 & 7u))
	{
		vblank_time = m68k_time;
		next_frame();
	}
	take_interrupts();
}

void reset_devices(void)
{
	/* (the board connects nothing to the 68000's RESET line) */
}

/* The board as its reset leaves it (cave_reset: the RAMs, the video, the sound chips cleared, the EEPROM kept), the
   68000's status, and the frames counted on */
static uint64_t reset_frame;    /* the frame the board was last reset at (program_frames_since_reset) */

static void reset_board(void)
{
	const uint64_t frame = cave_board.frame;

	cave_reset();
	cave_board.frame = reset_frame = frame;
	status = 0x2700u;
	depth = 0;
	m68k_time = time_at_wait = work_began = handled_at = RESET_CYCLES;
	m68k_extra = 0;
	m68k_vblank_at = FRAME_CYCLES - lead_cycles();
	screen_at = UINT64_MAX;
	schedule();
	waiting = lagged = false;
}

/* A save state put back (program_state_load), on the game task: its stack below what the state's stack takes, so
   that the copy does not write over the frames doing it, then the state's registers, as its next_frame kept them */
static void put_state_back(void)
{
	volatile unsigned char here = 0;
	const uintptr_t at = (uintptr_t)&here;
	const size_t room = (at > state_pending->bottom ? at - state_pending->bottom : 0) + 4096u;
	volatile unsigned char *below = stack_alloca(room);

	below[0] = 0;
	restore_state();
}

static NOINLINE void restore_state(void)
{
	const program_state *const state = state_pending;

	state_pending = NULL;
	stack_copy((void *)state->bottom, state->stack, state->stack_size);
	memcpy(frame_registers, state->registers, sizeof(jmp_buf));
	if (pending_freed)
	{
		/* (its owner freed it before it was put back: now it has been, all of it copied out) */
		pending_freed = false;
		release((program_state *)state);
	}
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
	/* (straight back to the registers, as the frames there are the state's, not those the C unwinds from here) */
	((_JUMP_BUFFER *)&frame_registers)->Frame = 0;
#endif
	longjmp(frame_registers, 1);
}

static void run_program(void)
{
	volatile unsigned char here = 0;

	stack_top = (uintptr_t)&here & ~(uintptr_t)15;
	started = true;
	if (setjmp(restart))
		reset_board();
	active->entry();
	stopped("the program came to its end, after", 0);
}

/* the 68000's time for the sound: where the program's commands to the chips fall in the frame (cave/sound.h), and the
   start of the instruction doing an access (its data's cycles not yet in: the YMZ280B's reads and writes) */
static uint64_t cycles_now(void)
{
	return m68k_time;
}

static uint64_t instruction_start(void)
{
	return m68k_time - m68k_extra;
}

const char *program_start(void)
{
	const char *problem;

	if (!program_has_version(rom_set.version))
		return "this build has no Japanese program: python tools/decompile.py --set japan, then build it again";
#ifdef DONPACHI_JAPAN_PROGRAM
	active = rom_set.version == DONPACHI_JAPAN ? &japan_program : &us_program;
#endif
	if ((problem = load_tables()) != NULL)
		return problem;
	cave_board.program = rom_set.program;
	memcpy(cave_board.eeprom.words, rom_set.eeprom, sizeof(cave_board.eeprom.words));
	cave_reset();
	cave_sound_clock(cycles_now, FRAME_CYCLES);
	cave_sound_events_changed = sound_events_changed;
	cave_access_clock = instruction_start;
	cave_vblank_due = vblank_due;
	status = 0x2700u;
	depth = 0;
	interrupts = 0;
	m68k_time = time_at_wait = work_began = handled_at = RESET_CYCLES;
	m68k_extra = 0;
	m68k_vblank_at = FRAME_CYCLES - lead_cycles();
	screen_at = UINT64_MAX;
	schedule();
	slow_frames = 0;
	waiting = false;
	port_task = host_task_main();
	game_task = host_task_create(run_program);
	return NULL;
}

void program_reset(void)
{
	/* (before its first frame the program starts from its reset vector anyway: a reset then would cost the frame
	   it waits in first, and the frames after it would fall one later than after a reset of a running program, so
	   training's way to a place and a replay's start would not be the same from the power on) */
	if (started)
		reset_pending = true;
}

void program_run_frame(void)
{
	host_task_switch(game_task);
}

program_state *program_state_save(void)
{
	/* (a state loaded, not yet put back: the program goes on from its stack, not from the one the game task last left,
	   so that is the one kept: a save straight after a load, or the port's look-ahead picture, which puts its state
	   back after each frame it runs on) */
	const program_state *const pending = state_pending;
	const size_t size = pending ? pending->stack_size : stack_top > stack_bottom ? (size_t)(stack_top - stack_bottom) : 0;
	program_state *state;

	if (!size)
		return NULL;
	if (spare && spare->capacity >= size)
	{
		state = spare;    /* (a freed one's memory: no allocation) */
		spare = NULL;
	}
	else if ((state = malloc(sizeof(*state) + size)) != NULL)
		state->capacity = size;
	else
		return NULL;
	state->board = cave_board;
	state->status = status;
	memcpy(state->saved, saved, sizeof(saved));
	state->depth = depth;
	state->interrupts = interrupts;
	state->time = m68k_time;
	state->vblank_at = m68k_vblank_at;
	state->screen_at = screen_at;
	state->slow_frames = slow_frames;
	state->work_began = work_began;
	state->handled_at = handled_at;
	state->time_at_wait = time_at_wait;
	state->last_frame_cycles = last_frame_cycles;
	state->waiting = waiting;
	state->timed = timed;
	if (pending)
	{
		memcpy(state->registers, pending->registers, sizeof(jmp_buf));
		state->bottom = pending->bottom;
		state->top = pending->top;
		state->stack_size = size;
		memcpy(state->stack, pending->stack, size);
		return state;
	}
	memcpy(state->registers, frame_registers, sizeof(jmp_buf));
	state->bottom = stack_bottom;
	state->top = stack_top;
	state->stack_size = size;
	stack_copy(state->stack, (const void *)stack_bottom, size);
	return state;
}

void program_state_load(const program_state *state)
{
	if (!state)
		return;
	/* the board and the status now; the stack and the registers on the game task, as it next goes on */
	cave_board = state->board;
	status = state->status;
	memcpy(saved, state->saved, sizeof(saved));
	depth = state->depth;
	interrupts = state->interrupts;
	m68k_time = state->time;
	time_at_wait = state->time_at_wait;
	last_frame_cycles = state->last_frame_cycles;
	timed = state->timed;
	m68k_vblank_at = state->vblank_at;
	screen_at = state->screen_at;
	schedule();
	slow_frames = state->slow_frames;
	work_began = state->work_began;
	handled_at = state->handled_at;
	waiting = state->waiting;
	lagged = false;
	reset_pending = false;
	if (state != state_pending)
		drop_pending();
	state_pending = state;
}

void program_state_free(program_state *state)
{
	/* (a state loaded but not yet put back, at the next frame: freed then; freeing it now would leave the next frame
	   copying freed memory: a crash on Windows, where the heap gives it back sooner) */
	if (state && state == state_pending)
	{
		pending_freed = true;
		return;
	}
	release(state);
}

bool program_change_pending(void)
{
	return reset_pending || state_pending != NULL;
}

uint64_t program_frames_since_reset(void)
{
	return cave_board.frame - reset_frame;
}

/* the tables' copies of the program running now freed (another program's to be loaded) */
static void free_tables(void)
{
	for (size_t index = 0; index < *active->table_count; index++)
	{
		free((void *)*active->tables[index].data);
		*active->tables[index].data = NULL;
	}
}

const char *program_switch(void)
{
	const char *problem;

	if (!program_has_version(rom_set.version))
		return "this build has no Japanese program: python tools/decompile.py --set japan, then build it again";
	free_tables();
#ifdef DONPACHI_JAPAN_PROGRAM
	active = rom_set.version == DONPACHI_JAPAN ? &japan_program : &us_program;
#endif
	if ((problem = load_tables()) != NULL)
		return problem;
	cave_board.program = rom_set.program;
	memcpy(cave_board.eeprom.words, rom_set.eeprom, sizeof(cave_board.eeprom.words));
	drop_pending();
	program_reset();    /* (the game task starts again from the reset, at the new program's entry) */
	return NULL;
}

uint64_t program_frames(void)
{
	return cave_board.frame;
}

uint32_t program_interrupts(void)
{
	return interrupts;
}

void program_set_slowdown(bool on)
{
	slowdown = on;
}

void program_set_vblank_lead(bool on)
{
	vblank_lead = on;
}

bool program_vblank_lead(void)
{
	return vblank_lead;
}

bool program_slowdown(void)
{
	return slowdown;
}

bool program_timed(void)
{
	return timed;
}

uint64_t program_slow_frames(void)
{
	return slow_frames;
}

bool program_frame_lagged(void)
{
	return lagged;
}

uint64_t program_frame_cycles(void)
{
	return last_frame_cycles;
}
