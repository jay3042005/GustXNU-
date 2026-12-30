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

static uint64_t physical(const void *p);
static void flush(const void *p, uint32_t size);

#include "emmc-read.h"

static uint32_t cfg, irq, arg, count, words, lba, at, commands, stops;
static int busy, delay, break_after = -1;       // a data error after so many words, once
static bool open_ended, stall;
static uint32_t dma_cfg = 0x2000, dma_ctrl = 5u << 12, dma_low, dma_high = 0xf0, patch2 = 0x24891808, transfers;
static bool dma_breaks, card_waits;
static uint8_t ram[sizeof(dma)];                // what the controller sees of dma: the processor's writes only after flush()
static bool from_ram;

// Beyond 4 GB, as on the phone.
#define DMA_BASE 0x13ffff000ull
static uint64_t physical(const void *p) { return DMA_BASE + (uint64_t)((const uint8_t *)p - (const uint8_t *)&dma); }

static void flush(const void *p, uint32_t size)
{
	uint64_t offset = physical(p) - DMA_BASE;
	assert(offset + size <= sizeof(dma));
	if (from_ram) memcpy((uint8_t *)&dma + offset, ram + offset, size);
	else memcpy(ram + offset, (const uint8_t *)&dma + offset, size);
	from_ram = false;
}

static uint32_t content(uint64_t block, uint32_t word) { return (uint32_t)(block * 2654435761u) ^ word * 40503u; }

static const uint32_t *seen(uint64_t address)
{
	assert(address >= DMA_BASE && address + 16 <= DMA_BASE + offsetof(__typeof__(dma), data) && address % 16 == 0);
	const uint32_t *w = (const void *)(ram + (address - DMA_BASE));
	uint8_t sum = 0;
	for (int i = 0; i < 16; i++) sum += ((const uint8_t *)w)[i];
	assert(sum == 0xff);
	return w;
}

// The whole transfer at once, when it is started.
static void transfer(void)
{
	assert(patch2 == 0x2489180a);
	assert(!(cfg & MSDC_CFG_PIO) && card_waits && (dma_ctrl & 0x7100) == DMA_LISTS && dma_cfg == (0x2000 | DMA_CHECKSUMS));
	transfers++;
	if (dma_breaks) { irq |= INT_DATCRCERR; dma_cfg |= DMA_ACTIVE; return; }
	const uint32_t *list = seen((uint64_t)(dma_high & 15) << 32 | dma_low);
	assert((list[0] & 3) == 3);
	const uint32_t *piece = seen((uint64_t)(list[0] >> 28) << 32 | list[2]);
	uint64_t to = (uint64_t)(piece[0] >> 28) << 32 | piece[2];
	assert((piece[0] & 1) && piece[3] == words * 4 && to == physical(dma.data));
	for (uint32_t i = 0; i < words; i++) {
		uint32_t v = content(lba + i / 128, i % 128);
		memcpy(ram + (to - DMA_BASE) + i * 4, &v, 4);
	}
	from_ram = true;
	at = words;
	irq |= INT_XFER_COMPL;
}

static uint32_t rd(uint32_t reg)
{
	switch (reg) {
	case MSDC_PATCH_BIT2: return patch2;
	case MSDC_DMA_CFG: return dma_cfg;
	case MSDC_DMA_CTRL: return dma_ctrl;
	case DMA_SA_H4BIT: return dma_high;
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
	case MSDC_DMA_CFG: assert(value & 0x2000); dma_cfg = value; return;
	case MSDC_PATCH_BIT2: patch2 = value; return;
	case MSDC_DMA_SA: dma_low = value; return;
	case DMA_SA_H4BIT: assert((value & ~15u) == 0xf0); dma_high = value; return;
	case MSDC_DMA_CTRL:
		dma_ctrl = value & ~3u;
		if (value & DMA_START) transfer();
		if (value & DMA_STOP) dma_cfg &= ~DMA_ACTIVE;
		return;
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
		assert(!(dma_cfg & DMA_ACTIVE));
		if (op == 12) { open_ended = card_waits = false; stops++; busy = 3; words = at = 0; return; }
		assert(op == 17 || op == 18);
		assert(!open_ended && value >> 16 == 512 && (op == 17) == (count == 1));
		bool inside = false;
		for (uint32_t i = 0; i < map.pieces; i++)
			inside |= arg >= map.piece[i].lba && arg + count <= map.piece[i].lba + map.piece[i].blocks;
		assert(inside);
		open_ended = op == 18;
		lba = arg, words = count * 128, at = 0, card_waits = true;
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
	assert(!read_once(999, 1, buffer, true) && !read_once(99999, 2, buffer, true) && !read_once(100000, 1, buffer, false) && !read_once(5000, 257, buffer, true) && fails == 7);

	assert(transfers == commands - stops && dma_fails == 0);

	// A transfer that breaks is read by PIO instead, and after a few there are no more.
	dma_breaks = true;
	unsigned before = transfers;
	fails = 0;
	expect(0, 1808); expect(0, 1808);
	assert(transfers == before + 4 && dma_fails == 4 && fails == 4);
	dma_breaks = false;
	fails = 7;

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
