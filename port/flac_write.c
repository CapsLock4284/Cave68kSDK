/**
 *    Name:        flac_write.c
 *    Description: CD audio written as a FLAC file (flac_write.h)
 *    Version:     0.1.0
 *    Created:     02-12-2026
 *
 *    license:BSD-3-Clause
 */
#include "flac_write.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK       4096u       /* samples a block (FLAC's block size code 12) */
#define MAX_ORDER   4
#define MAX_PARTS   6           /* partition orders tried: 0 to 6 (64 partitions of 64) */
#define MAX_RICE    14u         /* a 4-bit Rice parameter (15 is the escape) */

/* ---- bits ---- */

typedef struct
{
	uint8_t *data;
	size_t size, capacity;
	uint64_t held;
	unsigned bits;
} bits;

static bool grow(bits *b, size_t more)
{
	if (b->size + more <= b->capacity)
		return true;
	{
		size_t capacity = b->capacity ? b->capacity * 2u : 65536u;
		uint8_t *data;

		while (capacity < b->size + more)
			capacity *= 2u;
		if ((data = realloc(b->data, capacity)) == NULL)
			return false;
		b->data = data;
		b->capacity = capacity;
	}
	return true;
}

/* 'count' (0-32) low bits of 'value', the highest first */
static void put(bits *b, uint32_t value, unsigned count)
{
	if (!count)
		return;
	b->held = b->held << count | (value & (count == 32u ? 0xFFFFFFFFu : (1u << count) - 1u));
	b->bits += count;
	while (b->bits >= 8u)
	{
		b->bits -= 8u;
		if (grow(b, 1))
			b->data[b->size++] = (uint8_t)(b->held >> b->bits);
	}
}

static void put_zeros(bits *b, uint32_t count)
{
	while (count >= 32u)
	{
		put(b, 0, 32);
		count -= 32u;
	}
	put(b, 0, count);
}

static void align(bits *b)
{
	if (b->bits)
		put(b, 0, 8u - b->bits);
}

static uint8_t crc8(const uint8_t *data, size_t size)
{
	uint8_t crc = 0;

	for (size_t at = 0; at < size; at++)
	{
		crc ^= data[at];
		for (int bit = 0; bit < 8; bit++)
			crc = (uint8_t)(crc & 0x80u ? ((unsigned)crc << 1) ^ 0x07u : (unsigned)crc << 1);
	}
	return crc;
}

static uint16_t crc16(const uint8_t *data, size_t size)
{
	uint16_t crc = 0;

	for (size_t at = 0; at < size; at++)
	{
		crc ^= (uint16_t)(data[at] << 8);
		for (int bit = 0; bit < 8; bit++)
			crc = (uint16_t)(crc & 0x8000u ? ((unsigned)crc << 1) ^ 0x8005u : (unsigned)crc << 1);
	}
	return crc;
}

/* ---- a channel's subframe: its plan, the smallest found ---- */

enum { SUB_CONSTANT, SUB_VERBATIM, SUB_FIXED };

typedef struct
{
	int kind, order, partition_order;
	uint8_t rice[1u << MAX_PARTS];
	uint64_t cost;              /* in bits */
} plan;

static uint32_t zigzag(int32_t value)
{
	return (uint32_t)(value << 1) ^ (uint32_t)(value >> 31);
}

static void residual(const int32_t *x, uint32_t n, int order, int32_t *out)
{
	for (uint32_t i = (uint32_t)order; i < n; i++)
	{
		int64_t r;

		switch (order)
		{
		case 0: r = x[i]; break;
		case 1: r = (int64_t)x[i] - x[i - 1]; break;
		case 2: r = (int64_t)x[i] - 2 * (int64_t)x[i - 1] + x[i - 2]; break;
		case 3: r = (int64_t)x[i] - 3 * (int64_t)x[i - 1] + 3 * (int64_t)x[i - 2] - x[i - 3]; break;
		default: r = (int64_t)x[i] - 4 * (int64_t)x[i - 1] + 6 * (int64_t)x[i - 2] - 4 * (int64_t)x[i - 3] + x[i - 4]; break;
		}
		out[i] = (int32_t)r;
	}
}

/* a partition's Rice parameter and its bits, from its samples' count and their zigzagged sum (FLAC's estimate:
   each sample's quotient taken as the sum's share, its k low bits, its stop bit) */
static uint64_t rice_cost(uint64_t sum, uint32_t count, uint8_t *k_out)
{
	uint64_t best = UINT64_MAX;
	uint8_t best_k = 0;

	for (uint32_t k = 0; k <= MAX_RICE; k++)
	{
		const uint64_t cost = (uint64_t)count * (k + 1u) + (sum >> k);

		if (cost < best)
		{
			best = cost;
			best_k = (uint8_t)k;
		}
	}
	*k_out = best_k;
	return best;
}

static void plan_channel(const int32_t *x, uint32_t n, unsigned bps, int32_t *work, plan *best)
{
	bool constant = true;

	for (uint32_t i = 1; i < n && constant; i++)
		constant = x[i] == x[0];
	if (constant)
	{
		best->kind = SUB_CONSTANT;
		best->cost = 8u + bps;
		return;
	}
	best->kind = SUB_VERBATIM;
	best->cost = 8u + (uint64_t)n * bps;
	for (int order = 0; order <= MAX_ORDER && (uint32_t)order < n; order++)
	{
		uint64_t sums[1u << MAX_PARTS];
		int top = 0;

		residual(x, n, order, work);
		/* the finest partitions that fit: n split into 2^top, each longer than the order */
		while (top < MAX_PARTS && (n % (2u << top)) == 0u && (n >> (top + 1)) > (uint32_t)order)
			top++;
		{
			const uint32_t parts = 1u << top, length = n >> top;

			for (uint32_t part = 0; part < parts; part++)
			{
				uint64_t sum = 0;
				const uint32_t from = part == 0 ? (uint32_t)order : part * length, to = (part + 1u) * length;

				for (uint32_t i = from; i < to; i++)
					sum += zigzag(work[i]);
				sums[part] = sum;
			}
		}
		/* each partition order, coarser by halves */
		for (int p = top; p >= 0; p--)
		{
			const uint32_t parts = 1u << p, length = n >> p;
			uint64_t cost = 8u + (uint64_t)order * bps + 2u + 4u;
			uint8_t rice[1u << MAX_PARTS];

			for (uint32_t part = 0; part < parts; part++)
				cost += 4u + rice_cost(sums[part], part == 0 ? length - (uint32_t)order : length, &rice[part]);
			if (cost < best->cost)
			{
				best->kind = SUB_FIXED;
				best->order = order;
				best->partition_order = p;
				memcpy(best->rice, rice, parts);
				best->cost = cost;
			}
			if (p > 0)
				for (uint32_t part = 0; part < parts / 2u; part++)
					sums[part] = sums[part * 2u] + sums[part * 2u + 1u];
		}
	}
}

static void write_channel(bits *b, const int32_t *x, uint32_t n, unsigned bps, const plan *how, int32_t *work)
{
	const uint32_t mask = bps >= 32u ? 0xFFFFFFFFu : (1u << bps) - 1u;

	put(b, 0, 1);
	if (how->kind == SUB_CONSTANT)
	{
		put(b, 0x00, 6);
		put(b, 0, 1);
		put(b, (uint32_t)x[0] & mask, bps);
		return;
	}
	if (how->kind == SUB_VERBATIM)
	{
		put(b, 0x01, 6);
		put(b, 0, 1);
		for (uint32_t i = 0; i < n; i++)
			put(b, (uint32_t)x[i] & mask, bps);
		return;
	}
	put(b, 0x08u | (uint32_t)how->order, 6);
	put(b, 0, 1);
	for (int i = 0; i < how->order; i++)
		put(b, (uint32_t)x[i] & mask, bps);
	residual(x, n, how->order, work);
	put(b, 0, 2);    /* (4-bit Rice parameters) */
	put(b, (uint32_t)how->partition_order, 4);
	{
		const uint32_t parts = 1u << how->partition_order, length = n >> how->partition_order;

		for (uint32_t part = 0; part < parts; part++)
		{
			const unsigned k = how->rice[part];
			const uint32_t from = part == 0 ? (uint32_t)how->order : part * length, to = (part + 1u) * length;

			put(b, k, 4);
			for (uint32_t i = from; i < to; i++)
			{
				const uint32_t u = zigzag(work[i]);

				put_zeros(b, u >> k);
				put(b, 1, 1);
				put(b, u & ((1u << k) - 1u), k);
			}
		}
	}
}

/* ---- the file ---- */

static void put_utf8(bits *b, uint32_t value)
{
	if (value < 0x80u)
		put(b, value, 8);
	else if (value < 0x800u)
	{
		put(b, 0xC0u | value >> 6, 8);
		put(b, 0x80u | (value & 0x3Fu), 8);
	}
	else if (value < 0x10000u)
	{
		put(b, 0xE0u | value >> 12, 8);
		put(b, 0x80u | (value >> 6 & 0x3Fu), 8);
		put(b, 0x80u | (value & 0x3Fu), 8);
	}
	else
	{
		put(b, 0xF0u | value >> 18, 8);
		put(b, 0x80u | (value >> 12 & 0x3Fu), 8);
		put(b, 0x80u | (value >> 6 & 0x3Fu), 8);
		put(b, 0x80u | (value & 0x3Fu), 8);
	}
}

bool flac_write_file(const char *path, const int16_t *stereo, uint32_t frames)
{
	FILE *const file = fopen(path, "wb");
	int32_t *const work = malloc(sizeof(int32_t) * BLOCK * 5u);
	bits b = { 0 };
	bool ok = file && work;

	if (ok)
	{
		/* "fLaC", then STREAMINFO, the last metadata block */
		const uint32_t block = frames < BLOCK && frames ? frames : BLOCK;
		const uint8_t marker[4] = { 'f', 'L', 'a', 'C' };

		for (int at = 0; at < 4; at++)
			put(&b, marker[at], 8);
		put(&b, 1, 1);
		put(&b, 0, 7);
		put(&b, 34, 24);
		put(&b, block, 16);
		put(&b, block, 16);
		put(&b, 0, 24);
		put(&b, 0, 24);
		put(&b, 44100, 20);
		put(&b, 1, 3);           /* (2 channels) */
		put(&b, 15, 5);          /* (16 bits) */
		put(&b, 0, 4);           /* (the samples' count: 36 bits) */
		put(&b, frames, 32);
		for (int at = 0; at < 4; at++)
			put(&b, 0, 32);      /* (no MD5) */
		ok = fwrite(b.data, 1, b.size, file) == b.size;
		b.size = 0;
	}
	for (uint32_t start = 0, number = 0; ok && start < frames; start += BLOCK, number++)
	{
		const uint32_t n = frames - start < BLOCK ? frames - start : BLOCK;
		int32_t *const left = work, *const right = work + BLOCK, *const mid = work + 2u * BLOCK, *const side = work + 3u * BLOCK;
		int32_t *const scratch = work + 4u * BLOCK;
		plan l, r, m, s;
		int assignment;
		const int32_t *first, *second;
		const plan *first_plan, *second_plan;
		unsigned first_bps, second_bps;

		for (uint32_t i = 0; i < n; i++)
		{
			left[i] = stereo[(start + i) * 2u];
			right[i] = stereo[(start + i) * 2u + 1u];
			mid[i] = (left[i] + right[i]) >> 1;
			side[i] = left[i] - right[i];
		}
		plan_channel(left, n, 16, scratch, &l);
		plan_channel(right, n, 16, scratch, &r);
		plan_channel(mid, n, 16, scratch, &m);
		plan_channel(side, n, 17, scratch, &s);
		{
			/* the smallest pair: left and right (1), left and side (8), side and right (9), mid and side (10) */
			const uint64_t costs[4] = { l.cost + r.cost, l.cost + s.cost, s.cost + r.cost, m.cost + s.cost };
			int pick = 0;

			for (int at = 1; at < 4; at++)
				if (costs[at] < costs[pick])
					pick = at;
			assignment = pick == 0 ? 1 : 7 + pick;
			first = pick == 0 || pick == 1 ? left : pick == 2 ? side : mid;
			second = pick == 0 || pick == 2 ? right : side;
			first_plan = pick == 0 || pick == 1 ? &l : pick == 2 ? &s : &m;
			second_plan = pick == 0 || pick == 2 ? &r : &s;
			first_bps = pick == 2 ? 17u : 16u;
			second_bps = pick == 1 || pick == 3 ? 17u : 16u;
		}
		/* the frame's header, its CRC-8 */
		put(&b, 0x3FFE, 14);
		put(&b, 0, 1);
		put(&b, 0, 1);           /* (fixed block size: numbered by block) */
		put(&b, n == BLOCK ? 12u : 7u, 4);
		put(&b, 9, 4);           /* (44.1 kHz) */
		put(&b, (uint32_t)assignment, 4);
		put(&b, 4, 3);           /* (16 bits) */
		put(&b, 0, 1);
		put_utf8(&b, number);
		if (n != BLOCK)
			put(&b, n - 1u, 16);
		put(&b, crc8(b.data, b.size), 8);
		write_channel(&b, first, n, first_bps, first_plan, scratch);
		write_channel(&b, second, n, second_bps, second_plan, scratch);
		align(&b);
		{
			const uint16_t crc = crc16(b.data, b.size);

			put(&b, crc, 16);
		}
		ok = b.size == 0 || fwrite(b.data, 1, b.size, file) == b.size;
		b.size = 0;
		/* (a buffer that could not grow: a byte lost, the file wrong) */
		ok = ok && b.capacity > 0;
	}
	free(b.data);
	free(work);
	if (file && fclose(file) != 0)
		ok = false;
	return ok;
}
