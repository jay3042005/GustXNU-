// Reads one file from the eMMC, as the bootloader left it: MSDC0 in PIO mode. There is no code here that writes to the card.
// The includer supplies rd(), wr() and fail(). The controller's use follows redwood_emmc.c of the Merlinx port.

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

#define INT_CMDRDY       (1u << 8)
#define INT_CMDTMO       (1u << 9)
#define INT_RSPCRCERR    (1u << 10)
#define INT_XFER_COMPL   (1u << 12)
#define INT_DATTMO       (1u << 14)
#define INT_DATCRCERR    (1u << 15)
#define INT_BAD_CMD      (INT_CMDTMO | INT_RSPCRCERR)
#define INT_BAD_DATA     (INT_DATTMO | INT_DATCRCERR)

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

// One command. dst is 4-aligned.
static bool
read_once(uint64_t lba, uint32_t blocks, uint32_t *dst)
{
	if (blocks == 0 || blocks > MAX_BLOCKS || lba < map.first || lba >= map.end || blocks > map.end - lba) {
		return fail("outside of the partition", (uint32_t)lba);
	}
	if (!wait_idle()) {
		return false;
	}
	clear();
	wr(SDC_BLK_NUM, blocks);
	wr(SDC_ARG, (uint32_t)lba);
	wr(SDC_CMD, blocks == 1 ? READ_SINGLE : READ_MULTIPLE);
	if (!wait_int(INT_CMDRDY, INT_BAD_CMD, "command")) {
		return false;
	}
	for (uint32_t left = blocks * BLOCK / 4, spin = 0; left;) {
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
	return wait_int(INT_XFER_COMPL, INT_BAD_DATA, "end of data") && (blocks == 1 || stop());
}

// Blocks of the file, wherever its pieces lie. A failed command is tried again once; the card is told to stop each time.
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
		for (uint32_t tries = 0; !read_once(map.piece[i].lba + at, n, dst); tries++) {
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
