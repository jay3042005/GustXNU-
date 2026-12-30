// XNU's root disk as a file in Linux's file system, read from the eMMC when it is needed. Takes the place of the Merlinx port's
// bsd/dev/redwood_emmc.c, which also writes and looks through the partition table; this one can do neither.
// The device tree's /chosen "gust-disk" says where the file lies (emmc-read.h). Boot-args: emmc_root=1 starts from it,
// emmc_check=1 only reads the start of it and compares the checksum.
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <libkern/crc.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/device_tree.h>
#include <pexpert/pexpert.h>
#include <sys/buf.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/redwood_emmc.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

#define MSDC0 0x11230000u

static vm_offset_t msdc;
static int bmajor = -1, cmajor = -1;
static uint32_t errors;
static uint32_t sector[128] __attribute__((aligned(16)));
static LCK_GRP_DECLARE(emmc_lck_grp, "gust-emmc");
static LCK_MTX_DECLARE(emmc_lock, &emmc_lck_grp);

static inline uint32_t
rd(uint32_t reg)
{
	return *(volatile uint32_t *)(msdc + reg);
}

static inline void
wr(uint32_t reg, uint32_t value)
{
	*(volatile uint32_t *)(msdc + reg) = value;
}

static bool
fail(const char *what, uint32_t status)
{
	if (++errors <= 20) {
		printf("emmc: %s (%#x)\n", what, status);
	}
	return false;
}

#include "emmc-read.h"

static bool
setup(void)
{
	DTEntry chosen;
	const void *value;
	unsigned int size;

	if (msdc != 0) {
		return true;
	}
	if (SecureDTLookupEntry(NULL, "/chosen", &chosen) != kSuccess ||
	    SecureDTGetProperty(chosen, "gust-disk", &value, &size) != kSuccess || size > sizeof(map)) {
		printf("emmc: no gust-disk in the device tree\n");
		return false;
	}
	memcpy(&map, value, size);
	if (!map_is_good(size)) {
		printf("emmc: gust-disk makes no sense, nothing read\n");
		return false;
	}
	msdc = ml_io_map(MSDC0, 0x1000);
	printf("emmc: %llu MB in %u pieces, read only\n", map.blocks >> 11, map.pieces);
	return true;
}

static void
check(void)
{
	uint64_t start = mach_absolute_time(), ns;
	uint32_t *data = kalloc_data(MAX_BLOCKS * BLOCK, Z_WAITOK), crc = 0, at = 0;

	lck_mtx_lock(&emmc_lock);
	while (at < map.check_blocks) {
		uint32_t n = map.check_blocks - at < MAX_BLOCKS ? map.check_blocks - at : MAX_BLOCKS;

		if (!read_file(at, n, data)) {
			break;
		}
		crc = (uint32_t)crc32(crc, data, n * BLOCK);
		at += n;
	}
	lck_mtx_unlock(&emmc_lock);
	kfree_data(data, MAX_BLOCKS * BLOCK);
	absolutetime_to_nanoseconds(mach_absolute_time() - start, &ns);
	printf("emmc: check %s: %u of %u MB in %llu ms, checksum %#x, expected %#x, %u errors\n",
	    at == map.check_blocks && crc == map.check_crc ? "passed" : "FAILED",
	    at >> 11, map.check_blocks >> 11, ns / 1000000, crc, map.check_crc, errors);
}

static int
emmc_open(__unused dev_t dev, int flags, __unused int devtype, __unused proc_t p)
{
	return (flags & FWRITE) ? EROFS : 0;
}

static int
emmc_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	return 0;
}

static void
emmc_strategy(buf_t bp)
{
	uint64_t block = (uint64_t)buf_blkno(bp);
	uint32_t count = buf_count(bp), done = 0;
	uint8_t *data = (uint8_t *)buf_dataptr(bp);
	int error = 0;

	if (!(buf_flags(bp) & B_READ)) {
		error = EROFS;
	} else if (block > map.blocks) {
		error = EINVAL;
	} else {
		if (count > (map.blocks - block) * BLOCK) {
			count = (uint32_t)((map.blocks - block) * BLOCK);
		}
		lck_mtx_lock(&emmc_lock);
		while (done < count) {
			uint32_t left = count - done, blocks = left / BLOCK, n;
			bool direct = blocks != 0 && ((uintptr_t)(data + done) & 3) == 0;

			// A part of a block, or an odd address: through a buffer.
			n = direct ? blocks * BLOCK : (left < BLOCK ? left : BLOCK);
			if (!read_file(block + done / BLOCK, direct ? blocks : 1, direct ? (uint32_t *)(void *)(data + done) : sector)) {
				error = EIO;
				break;
			}
			if (!direct) {
				memcpy(data + done, sector, n);
			}
			done += n;
		}
		lck_mtx_unlock(&emmc_lock);
	}
	buf_setresid(bp, buf_count(bp) - done);
	if (error) {
		buf_seterror(bp, error);
	}
	buf_biodone(bp);
}

static int
emmc_ioctl(__unused dev_t dev, u_long cmd, caddr_t data, __unused int fflag, __unused proc_t p)
{
	switch (cmd) {
	case DKIOCGETBLOCKSIZE:
		*(uint32_t *)data = BLOCK;
		return 0;
	case DKIOCSETBLOCKSIZE:
		return *(uint32_t *)data == BLOCK ? 0 : EINVAL;
	case DKIOCGETBLOCKCOUNT:
		*(uint64_t *)data = map.blocks;
		return 0;
	case DKIOCISWRITABLE:
		*(uint32_t *)data = 0;
		return 0;
	case DKIOCGETMAXBLOCKCOUNTREAD:
		*(uint64_t *)data = MAX_BLOCKS;
		return 0;
	default:
		return ENOTTY;
	}
}

static int
emmc_size(__unused dev_t dev)
{
	return BLOCK;
}

static int
emmc_read(dev_t dev, struct uio *uio, __unused int ioflag)
{
	return physio(emmc_strategy, NULL, dev, B_READ, (u_int (*)(buf_t))emmc_size, uio, BLOCK);
}

static int
emmc_write(__unused dev_t dev, __unused struct uio *uio, __unused int ioflag)
{
	return EROFS;
}

static const struct bdevsw emmc_bdevsw = {
	.d_open     = emmc_open,
	.d_close    = emmc_close,
	.d_strategy = emmc_strategy,
	.d_ioctl    = emmc_ioctl,
	.d_dump     = eno_dump,
	.d_psize    = emmc_size,
	.d_type     = D_DISK,
};

static const struct cdevsw emmc_cdevsw = {
	.d_open       = emmc_open,
	.d_close      = emmc_close,
	.d_read       = emmc_read,
	.d_write      = emmc_write,
	.d_ioctl      = emmc_ioctl,
	.d_stop       = eno_stop,
	.d_reset      = eno_reset,
	.d_ttys       = NULL,
	.d_select     = eno_select,
	.d_mmap       = eno_mmap,
	.d_strategy   = eno_strat,
	.d_reserved_1 = eno_getc,
	.d_reserved_2 = eno_putc,
	.d_type       = D_DISK,
};

int
redwood_emmc_root(dev_t *root)
{
	if (bmajor < 0) {
		if (!setup()) {
			return ENXIO;
		}
		bmajor = bdevsw_add(-1, &emmc_bdevsw);
		if (bmajor < 0 || (cmajor = cdevsw_add_with_bdev(-1, &emmc_cdevsw, bmajor)) < 0) {
			return ENXIO;
		}
	}
	*root = makedev(bmajor, 0);
	return 0;
}

void
redwood_emmc_devfs(void)
{
	uint32_t wanted = 0;

	if (PE_parse_boot_argn("emmc_check", &wanted, sizeof(wanted)) && wanted && setup()) {
		check();
	}
	if (cmajor >= 0) {
		devfs_make_node(makedev(bmajor, 0), DEVFS_BLOCK, UID_ROOT, GID_OPERATOR, 0440, "emmc0");
		devfs_make_node(makedev(cmajor, 0), DEVFS_CHAR, UID_ROOT, GID_OPERATOR, 0440, "remmc0");
	}
}
