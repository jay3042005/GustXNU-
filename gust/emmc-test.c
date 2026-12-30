// emmc-read.h against a controller made of code. It stops at any command that is not a read, and at any block outside of the file.
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t rd(uint32_t reg);
static void wr(uint32_t reg, uint32_t value);
static unsigned fails;
static bool fail(const char *what, uint32_t status) { (void)what; (void)status; fails++; return false; }

#include "emmc-read.h"

static uint32_t cfg, irq, arg, count, words, lba, at, commands, stops;
static int busy, delay, break_after = -1;       // a data error after so many words, once
static bool open_ended, stall;

static uint32_t content(uint64_t block, uint32_t word) { return (uint32_t)(block * 2654435761u) ^ word * 40503u; }

static uint32_t rd(uint32_t reg)
{
	switch (reg) {
	case MSDC_CFG: return cfg;
	case MSDC_INT: return irq;
	case SDC_STS: return busy ? busy--, 1 : 0;
	case MSDC_FIFOCS:
		if (stall || (delay = (delay + 1) % 3) == 0) return 0;
		if (break_after >= 0 && at >= (uint32_t)break_after) { irq |= INT_DATCRCERR; return 0; }
		return words - at < 32 ? (words - at) * 4 : 128;
	case MSDC_RXDATA: {
		assert(at < words && (cfg & MSDC_CFG_PIO));
		uint32_t v = content(lba + at / 128, at % 128);
		if (++at == words) irq |= INT_XFER_COMPL;
		return v;
	}
	}
	assert(!"read of an unknown register");
	return 0;
}

static void wr(uint32_t reg, uint32_t value)
{
	switch (reg) {
	case MSDC_CFG: cfg = value; return;
	case MSDC_INT: irq &= ~value; return;
	case MSDC_FIFOCS: assert(value & MSDC_FIFOCS_CLR); return;
	case SDC_ARG: arg = value; return;
	case SDC_BLK_NUM: count = value; return;
	case SDC_CMD: {
		uint32_t op = value & 63;
		assert(!(value & 1u << 13));                    // the direction bit: to the card
		commands++;
		irq |= INT_CMDRDY;
		if (op == 12) { open_ended = false; stops++; busy = 3; words = at = 0; return; }
		assert(op == 17 || op == 18);
		assert(!open_ended && value >> 16 == 512 && (op == 17) == (count == 1));
		bool inside = false;
		for (uint32_t i = 0; i < map.pieces; i++)
			inside |= arg >= map.piece[i].lba && arg + count <= map.piece[i].lba + map.piece[i].blocks;
		assert(inside);
		open_ended = op == 18;
		lba = arg, words = count * 128, at = 0;
		return;
	}
	}
	assert(!"write to an unknown register");
}

static uint32_t buffer[2000 * 128];

static void expect(uint64_t block, uint32_t n)
{
	assert(read_file(block, n, buffer));
	for (uint32_t i = 0; i < n; i++) {
		uint64_t b = block + i, k = 0;
		while (b >= map.piece[k].blocks) b -= map.piece[k++].blocks;
		for (uint32_t w = 0; w < 128; w++) assert(buffer[i * 128 + w] == content(map.piece[k].lba + b, w));
	}
	assert(!open_ended);
}

int main(void)
{
	const struct disk_map good = { MAP_MAGIC, 3, 1000, 100000, 1808, 8, 0, { { 5000, 800 }, { 1000, 8 }, { 99000, 1000 } } };
	const uint32_t size = offsetof(struct disk_map, piece) + 3 * 16;

	map = good; assert(map_is_good(size));
	assert(!map_is_good(size - 16) && !map_is_good(size + 16) && !map_is_good(8) && !map_is_good(0));
	map = good; map.magic++; assert(!map_is_good(size));
	map = good; map.pieces = 65; assert(!map_is_good(size));
	map = good; map.pieces = 0; assert(!map_is_good(offsetof(struct disk_map, piece)));
	map = good; map.blocks++; assert(!map_is_good(size));
	map = good; map.end = 1ull << 33; assert(!map_is_good(size));
	map = good; map.piece[0].lba = 999; assert(!map_is_good(size));
	map = good; map.piece[2].blocks++; map.blocks++; assert(!map_is_good(size));
	map = good; map.piece[2].blocks = UINT64_MAX; assert(!map_is_good(size));
	map = good; map.check_blocks = 1809; assert(!map_is_good(size));

	map = good;
	expect(0, 1); expect(0, 1808); expect(799, 1); expect(799, 2); expect(800, 8); expect(790, 100); expect(1807, 1);
	for (uint32_t i = 0; i < 1500; i += 7) expect(i, 1 + i % 300);
	expect(1808, 0);
	assert(fails == 0 && stops > 0);
	assert(!read_file(1808, 1, buffer) && !read_file(1800, 9, buffer) && !read_file(UINT64_MAX, 2, buffer) && fails == 3);
	assert(!read_once(999, 1, buffer) && !read_once(99999, 2, buffer) && !read_once(100000, 1, buffer) && !read_once(5000, 257, buffer) && fails == 7);

	// A data error is tried again; one that stays is an error, and never endless.
	break_after = 500;
	assert(!read_file(0, 100, buffer) && fails == 9 && !open_ended);
	break_after = -1;
	expect(0, 100);
	stall = true;
	assert(!read_file(0, 100, buffer) && !open_ended);
	stall = false;
	expect(0, 1808);
	printf("emmc: %u commands, reads only, all inside of the file\n", commands);
}
