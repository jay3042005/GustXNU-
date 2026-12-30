// Reads one file from the eMMC, with MSDC0 as the bootloader left it. There is no code here that writes to the card.
// The controller puts the data into memory itself, always into dma.data; what fails is read again word by word (PIO).
// The includer supplies rd(), wr(), fail(), physical() and flush(). The controller's use follows redwood_emmc.c of the Merlinx port and
// Linux's mtk-sd.c.

#define MSDC_CFG         0x00
#define MSDC_CFG_PIO     (1u << 3)
#define MSDC_INT         0x0c
#define MSDC_FIFOCS      0x14
#define MSDC_FIFOCS_CLR  (1u << 31)
#define MSDC_RXDATA      0x1c
#define SDC_CMD          0x34
#define SDC_ARG          0x38
#define SDC_STS          0x3c
#define SDC_STS_BUSY     3u
#define SDC_BLK_NUM      0x50
#define DMA_SA_H4BIT     0x8c
#define MSDC_DMA_SA      0x90
#define MSDC_DMA_CTRL    0x98
#define DMA_START        1u
#define DMA_STOP         2u
#define DMA_LISTS        (1u << 8 | 6u << 12)    // descriptors, bursts of 64 bytes
#define MSDC_DMA_CFG     0x9c
#define DMA_ACTIVE       1u
#define DMA_CHECKSUMS    2u
#define MSDC_PATCH_BIT2  0xb8
#define HIGH_ADDRESSES   2u                      // without it only the low 32 bits of an address count

#define INT_CMDRDY       (1u << 8)
#define INT_CMDTMO       (1u << 9)
#define INT_RSPCRCERR    (1u << 10)
#define INT_XFER_COMPL   (1u << 12)
#define INT_DATTMO       (1u << 14)
#define INT_DATCRCERR    (1u << 15)
#define INT_BAD_DMA      (7u << 17)
#define INT_BAD_CMD      (INT_CMDTMO | INT_RSPCRCERR)
#define INT_BAD_DATA     (INT_DATTMO | INT_DATCRCERR | INT_BAD_DMA)

// The only three commands there are: read one block, read several, stop reading.
#define READ_SINGLE      (17u | 1u << 7 | 1u << 11 | 512u << 16)
#define READ_MULTIPLE    (18u | 1u << 7 | 2u << 11 | 512u << 16)
#define STOP_READING     (12u | 6u << 7 | 1u << 14)

#define BLOCK            512u
#define MAX_BLOCKS       256u           // 128 KB a command
#define MAX_PIECES       64u
#define MAP_MAGIC        0x4b534447u    // "GDSK"

// Where the file lies, made on the phone from the file system's own list. Block numbers count from the start of the card.
struct disk_map {
	uint32_t magic, pieces;
	uint64_t first, end;            // the partition: nothing outside is ever read
	uint64_t blocks;                // of the file
	uint32_t check_blocks, check_crc;
	struct { uint64_t lba, blocks; } piece[MAX_PIECES];
};

static struct {
	uint32_t list[2][4], piece[4];                          // what the controller reads: a list, its end, and the one piece
	uint32_t data[MAX_BLOCKS * BLOCK / 4] __attribute__((aligned(4096)));
} dma __attribute__((aligned(4096)));
static uint32_t dma_fails;              // after a few there are no more tries

static struct disk_map map;
static uint32_t int_seen;               // reading MSDC_INT and writing it back clears it; what was not used yet

static bool
map_is_good(uint32_t size)
{
	uint64_t sum = 0;

	if (size < offsetof(struct disk_map, piece) || map.magic != MAP_MAGIC || map.pieces == 0 || map.pieces > MAX_PIECES ||
	    size != offsetof(struct disk_map, piece) + map.pieces * sizeof(map.piece[0]) ||
	    map.first == 0 || map.first >= map.end || map.end > UINT32_MAX) {
		return false;
	}
	for (uint32_t i = 0; i < map.pieces; i++) {
		uint64_t lba = map.piece[i].lba, blocks = map.piece[i].blocks;

		if (blocks == 0 || lba < map.first || lba >= map.end || blocks > map.end - lba) {
			return false;
		}
		sum += blocks;
	}
	return sum == map.blocks && map.check_blocks <= map.blocks;
}

static bool
wait_idle(void)
{
	for (uint32_t i = 0; i < 2000000; i++) {
		if (!(rd(SDC_STS) & SDC_STS_BUSY)) {
			return true;
		}
	}
	return fail("controller busy", rd(SDC_STS));
}

static bool
wait_int(uint32_t want, uint32_t bad, const char *what)
{
	for (uint32_t i = 0; i < 5000000; i++) {
		uint32_t status = rd(MSDC_INT);

		if (status) {
			wr(MSDC_INT, status);
			int_seen |= status;
		}
		if (int_seen & bad) {
			return fail(what, int_seen);
		}
		if (int_seen & want) {
			int_seen &= ~want;
			return true;
		}
	}
	return fail(what, int_seen);
}

static void
clear(void)
{
	wr(MSDC_CFG, rd(MSDC_CFG) | MSDC_CFG_PIO);
	wr(MSDC_INT, rd(MSDC_INT));
	int_seen = 0;
	wr(MSDC_FIFOCS, rd(MSDC_FIFOCS) | MSDC_FIFOCS_CLR);
	for (uint32_t i = 0; i < 100000 && (rd(MSDC_FIFOCS) & MSDC_FIFOCS_CLR); i++) {
	}
}

static bool
stop(void)
{
	wr(SDC_ARG, 0);
	wr(SDC_CMD, STOP_READING);
	return wait_int(INT_CMDRDY, INT_BAD_CMD, "stop") && wait_idle();
}

static uint32_t
checksum(const uint32_t *words)
{
	uint32_t sum = 0;

	for (uint32_t i = 0; i < 16; i++) {
		sum += ((const uint8_t *)words)[i];
	}
	return (0xff - (sum & 0xff)) << 8;
}

static bool
dma_prepare(uint32_t bytes)
{
	uint64_t next = physical(dma.list[1]), piece = physical(dma.piece), data = physical(dma.data);

	wr(MSDC_PATCH_BIT2, rd(MSDC_PATCH_BIT2) | HIGH_ADDRESSES);
	if (!(rd(MSDC_PATCH_BIT2) & HIGH_ADDRESSES)) {
		return fail("no high addresses", rd(MSDC_PATCH_BIT2));
	}
	memset(dma.list, 0, sizeof(dma.list));
	dma.list[0][0] = 3 | (uint32_t)(next >> 32 & 15) << 24 | (uint32_t)(piece >> 32 & 15) << 28;    // the controller's, and it has pieces
	dma.list[0][1] = (uint32_t)next;
	dma.list[0][2] = (uint32_t)piece;
	dma.list[0][0] |= checksum(dma.list[0]);
	dma.piece[0] = 1 | (uint32_t)(data >> 32 & 15) << 28;                                           // the last one
	dma.piece[1] = 0;
	dma.piece[2] = (uint32_t)data;
	dma.piece[3] = bytes;
	dma.piece[0] |= checksum(dma.piece);
	flush(&dma, offsetof(__typeof__(dma), data) + bytes);
	wr(MSDC_CFG, rd(MSDC_CFG) & ~MSDC_CFG_PIO);
	wr(MSDC_DMA_CFG, rd(MSDC_DMA_CFG) | DMA_CHECKSUMS);
	wr(MSDC_DMA_CTRL, (rd(MSDC_DMA_CTRL) & ~(7u << 12 | 1u << 8 | DMA_START | DMA_STOP)) | DMA_LISTS);
	wr(DMA_SA_H4BIT, (rd(DMA_SA_H4BIT) & ~15u) | (uint32_t)(physical(dma.list) >> 32 & 15));
	wr(MSDC_DMA_SA, (uint32_t)physical(dma.list));
	return true;
}

static bool
dma_stop(void)
{
	wr(MSDC_DMA_CTRL, rd(MSDC_DMA_CTRL) | DMA_STOP);
	for (uint32_t i = 0; i < 1000000; i++) {
		if (!(rd(MSDC_DMA_CTRL) & DMA_STOP) && !(rd(MSDC_DMA_CFG) & DMA_ACTIVE)) {
			return true;
		}
	}
	return fail("transfer does not stop", rd(MSDC_DMA_CFG));
}

static bool
dma_data(uint32_t bytes, uint32_t *dst)
{
	bool good;

	wr(MSDC_DMA_CTRL, rd(MSDC_DMA_CTRL) | DMA_START);
	good = wait_int(INT_XFER_COMPL, INT_BAD_DATA, "transfer");
	if (!dma_stop() || !good) {
		return false;
	}
	flush(dma.data, bytes);
	memcpy(dst, dma.data, bytes);
	return true;
}

static bool
pio_data(uint32_t bytes, uint32_t *dst)
{
	for (uint32_t left = bytes / 4, spin = 0; left;) {
		uint32_t words = (rd(MSDC_FIFOCS) & 0xff) / 4;

		if (words == 0) {
			uint32_t status = rd(MSDC_INT);

			if (status & INT_BAD_DATA) {
				return fail("data", status);
			}
			if (++spin > 5000000) {
				return fail("data stalled", rd(MSDC_FIFOCS));
			}
			continue;
		}
		spin = 0;
		words = words < left ? words : left;
		left -= words;
		while (words--) {
			*dst++ = rd(MSDC_RXDATA);
		}
	}
	return wait_int(INT_XFER_COMPL, INT_BAD_DATA, "end of data");
}

// One command. dst is 4-aligned.
static bool
read_once(uint64_t lba, uint32_t blocks, uint32_t *dst, bool by_dma)
{
	if (blocks == 0 || blocks > MAX_BLOCKS || lba < map.first || lba >= map.end || blocks > map.end - lba) {
		return fail("outside of the partition", (uint32_t)lba);
	}
	if (!wait_idle()) {
		return false;
	}
	clear();
	if (by_dma && !dma_prepare(blocks * BLOCK)) {
		return false;
	}
	wr(SDC_BLK_NUM, blocks);
	wr(SDC_ARG, (uint32_t)lba);
	wr(SDC_CMD, blocks == 1 ? READ_SINGLE : READ_MULTIPLE);
	if (!wait_int(INT_CMDRDY, INT_BAD_CMD, "command")) {
		return false;
	}
	return (by_dma ? dma_data(blocks * BLOCK, dst) : pio_data(blocks * BLOCK, dst)) && (blocks == 1 || stop());
}

// Blocks of the file, wherever its pieces lie. A failed command is tried again once, by PIO; the card is told to stop each time.
static bool
read_file(uint64_t block, uint32_t count, uint32_t *dst)
{
	if (block > map.blocks || count > map.blocks - block) {
		return fail("past the end of the file", (uint32_t)block);
	}
	while (count) {
		uint64_t at = block;
		uint32_t i = 0, n;

		while (at >= map.piece[i].blocks) {
			at -= map.piece[i++].blocks;
		}
		n = count < MAX_BLOCKS ? count : MAX_BLOCKS;
		if (n > map.piece[i].blocks - at) {
			n = (uint32_t)(map.piece[i].blocks - at);
		}
		for (uint32_t tries = 0; !read_once(map.piece[i].lba + at, n, dst, tries == 0 && dma_fails < 4); tries++) {
			dma_fails += tries == 0;
			clear();
			(void)stop();
			if (tries == 1) {
				return false;
			}
		}
		block += n;
		count -= n;
		dst += n * (BLOCK / 4);
	}
	return true;
}
