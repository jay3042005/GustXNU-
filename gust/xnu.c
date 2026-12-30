// Puts the kernel prepared by xnu.py into memory, starts it, and brings its log back through a reset.
#include "hook.h"
#include <libfdt.h>

struct payload {
    uint64_t magic, entry, boot_args, video, seed, freq, low, high, log, log_len, disk, disk_size, disk_crc, count;
    struct { uint64_t to, from, size, room; } part[];
};
#define PAYLOAD 0x314c594150554e58    // "XNUPAYL1"

// What has to outlive the reset. The bootloader uses the pstore range itself, so the log waits here and
// xnu_collect() moves it before Linux takes this memory.
struct stash { uint64_t magic, state, reason, code, elr, far, size, started, ended, log, log_len, disk_crc, disk_ticks; char text[]; };
#define ST ((volatile struct stash *)0x80200000)
#define ST_END 0x80220000
#define NEXT 0x1a0000000                // magic, size, CRC-32; the payload 64 bytes on
#define NEXT_MAGIC 0x5458454e54535547    // "GUSTNEXT"
#define TABLES 0x80220000              // two pages, for check_disk()
#define TABLES_END 0x80222000
#define STASH 0x4853415453554e58      // "XNUSTASH"
enum { NONE, STARTED, RETURNED };
#define FAULTED 0xfa       // a reason of our own: not XNU, this code

#define HOLD 6      // seconds the last screen stays

static void wait(uint32_t seconds)
{
    uint64_t t = sysreg(cntvct_el0), n = seconds * sysreg(cntfrq_el0);
    while (sysreg(cntvct_el0) - t < n) ;
}

// The firmware's watchdog runs on, about 30 seconds from here. It is never switched off or changed.
static void kick(void) { *(volatile uint32_t *)(TOPRGU + 8) = 0x1971; }

void reset(void)
{
    register uint64_t x0 __asm__("x0") = 0x84000009;      // PSCI SYSTEM_RESET
#ifdef PSCI_HVC
    __asm__ volatile("dsb sy; hvc #0" : "+r"(x0) :: "x1", "x2", "x3", "memory");
#else
    __asm__ volatile("dsb sy; smc #0" : "+r"(x0) :: "x1", "x2", "x3", "memory");
#endif
    for (;;) ;      // the watchdog does it then
}

int xnu_running(void) { return ST->magic == STASH && ST->state != NONE; }

static void invalidate(uint64_t from, uint64_t to)
{
    for (from &= ~63ull; from < to; from += 64) __asm__ volatile("dc ivac, %0" :: "r"(from));
    __asm__ volatile("dsb sy");
}

static void copy(uint64_t to, uint64_t from, uint64_t size)
{
    uint64_t end = to + (size & ~15ull);
    __asm__ volatile("1: cmp %0, %2; b.hs 2f; ldp x9, x10, [%1], #16; stp x9, x10, [%0], #16; b 1b; 2:"
                     : "+r"(to), "+r"(from) : "r"(end) : "x9", "x10", "cc", "memory");
    for (size &= 15; size--; ) *(volatile uint8_t *)to++ = *(volatile uint8_t *)from++;
}

static void zero(uint64_t to, uint64_t end)
{
    for (; to < end && to & 15; to++) *(volatile uint8_t *)to = 0;
    for (; to + 16 <= end; to += 16) __asm__ volatile("stp xzr, xzr, [%0]" :: "r"(to) : "memory");
    for (; to < end; to++) *(volatile uint8_t *)to = 0;
}

static int cross(uint64_t a, uint64_t a_end, uint64_t b, uint64_t b_end) { return a < b_end && b < a_end; }

// Is [low, high) memory, and nobody's? The answer can change from start to start.
static int is_free(const void *dt, uint64_t low, uint64_t high)
{
    int node, len, found = 0;
    for (int i = 0; i < fdt_num_mem_rsv(dt); i++) {
        uint64_t at, size;
        if (fdt_get_mem_rsv(dt, i, &at, &size) || cross(low, high, at, at + size)) return 0;
    }
    int top = fdt_path_offset(dt, "/reserved-memory");
    if (top < 0) return 0;
    fdt_for_each_subnode(node, dt, top) {
        const fdt64_t *r = fdt_getprop(dt, node, "reg", &len);
        for (int i = 0; r && i + 16 <= len; i += 16, r += 2) {
            uint64_t at = fdt64_ld(r), size = fdt64_ld(r + 1);
            if (size && cross(low, high, at, at + size)) return 0;
        }
    }
    fdt_for_each_subnode(node, dt, 0) {
        const char *type = fdt_getprop(dt, node, "device_type", &len);
        if (!type || len != 7 || fdt32_ld((const fdt32_t *)type) != 0x6d656d6f) continue;     // "memory"
        const fdt64_t *r = fdt_getprop(dt, node, "reg", &len);
        for (int i = 0; r && i + 16 <= len; i += 16, r += 2)
            if (fdt64_ld(r) <= low && high <= fdt64_ld(r) + fdt64_ld(r + 1)) found = 1;
    }
    return found;
}

// CRC-32 of memory above 4 GB that went through a restart. 0 as well if it cannot be read.
static uint32_t checksum(uint64_t at, uint64_t size)
{
    volatile uint64_t *top = (volatile uint64_t *)TABLES, *low = top + 512;
    uint64_t end = at + size, here = (uint64_t)cached_crc;
    if (!size || at & 63 || size & 63 || at < 0x100000000 || end < at || end > 0x1bfe00000) return 0;
    if ((here - 0x40000000) >> 30 || !(sysreg(id_aa64isar0_el1) >> 16 & 15)) return 0;
    for (int i = 0; i < 1024; i++) top[i] = 0;
    low[(here - 0x40000000) >> 21] = (here & -0x200000ull) | 0x785;                                       // this code, not cached
    top[1] = (uint64_t)low | 3;
    for (uint64_t g = at >> 30; g <= (end - 1) >> 30; g++) top[g] = g << 30 | 0x60000000000781;     // read only
    invalidate(TABLES, TABLES_END);
    return cached_crc(at, end, TABLES);
}

// XNU has no way to notice a broken page of its disk.
static int check_disk(const struct payload *p)
{
    uint64_t from = sysreg(cntvct_el0);
    if (p->disk + p->disk_size > p->high) return 0;
    REC->disk_crc = checksum(p->disk, p->disk_size);
    REC->disk_ticks = sysreg(cntvct_el0) - from;
    return REC->disk_crc == p->disk_crc;
}

// Linux may leave a newer XNU at NEXT (load-disk): used once, instead of the one in the boot image.
const struct payload *xnu_next(const struct payload *own)
{
    volatile uint64_t *n = (volatile uint64_t *)NEXT;
    if (n[0] != NEXT_MAGIC) return own;
    n[0] = 0;
    kick();
    return n[1] < 0x4000000 && checksum(NEXT + 64, n[1]) == n[2] ? (const struct payload *)(NEXT + 64) : 0;
}

uint64_t xnu_boot(const void *dt, const struct payload *p, uintptr_t screen)
{
    if (p->magic != PAYLOAD) return 0xbad1;
    if (sysreg(CurrentEL) >> 2 != 1 || sysreg(sctlr_el1) & 5) return 0xbad2;
    if (sysreg(cntfrq_el0) != p->freq) return 0xbad3;
    if (!is_free(dt, p->low, p->high) || !is_free(dt, (uint64_t)ST, TABLES_END)) return 0xbad4;
    for (uint64_t i = 0; i < p->count; i++)
        if (p->part[i].to < p->low || p->part[i].room > p->high - p->part[i].to || p->part[i].size > p->part[i].room) return 0xbad5;

    kick();
    if (p->disk_size && !check_disk(p)) return 0xbad6;
    kick();
    __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(sysreg(sctlr_el1) | 0x1000));     // instruction cache: the copy is slow
    for (uint64_t i = 0; i < p->count; i++) {
        uint64_t to = p->part[i].to, size = p->part[i].size, end = to + p->part[i].room;
        invalidate(to, end);
        copy(to, (uint64_t)p + p->part[i].from, size);
        zero(to + size, end);
        invalidate(to, end);
    }
    *(volatile uint64_t *)p->video = screen;
    for (int i = 0; i < 64; i++) *(volatile uint8_t *)(p->seed + i) = (sysreg(cntvct_el0) >> (i & 7)) ^ i * 37;    // not random

    invalidate((uint64_t)ST, ST_END);
    ST->state = STARTED;
    ST->reason = ST->code = ST->elr = ST->far = ST->size = ST->ended = 0;
    ST->disk_crc = REC->disk_crc;
    ST->disk_ticks = REC->disk_ticks;
    ST->log = p->log;
    ST->log_len = p->log_len;
    ST->started = sysreg(cntvct_el0);
    ST->magic = STASH;
    __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(sysreg(sctlr_el1) & ~0x1000ull));
    kick();
    start_xnu(p->entry, p->boot_args);
}

static void keep(uint64_t log, uint64_t size)
{
    uint64_t room = REC_LOG_SIZE, head = room / 4;
    if (size > 2 << 20) size = 0;
    if (size > room) {
        // Without the MMU an address that is no multiple of 8 is a fault, which the emulator does not show.
        uint64_t skip = (size - (room - head) + 15) & ~15ull;
        copy((uint64_t)ST->text, log, head);
        copy((uint64_t)ST->text + head, log + skip, size - skip);
        size = head + size - skip;
    } else copy((uint64_t)ST->text, log, size);
    ST->size = size;
}

void xnu_returned(uint64_t log, uint64_t size, uint64_t reason, uint64_t code, uint64_t elr, uint64_t far)
{
    kick();
    ST->ended = sysreg(cntvct_el0);
    ST->reason = reason;
    ST->code = code;
    ST->elr = elr;
    ST->far = far;
    keep(log, size);
    ST->state = RETURNED;
    __asm__ volatile("dsb sy" ::: "memory");
    wait(HOLD);
    reset();
}

void xnu_faulted(uint64_t esr, uint64_t elr, uint64_t far)
{
    ST->reason = FAULTED;
    ST->code = esr;
    ST->elr = elr;
    ST->far = far;
    ST->size = 0;
    ST->state = RETURNED;
    __asm__ volatile("dsb sy" ::: "memory");
    reset();
}

// After the reset: the log of the last run goes where Linux can read it.
void xnu_collect(void)
{
    if (!xnu_running()) return;
    ST->magic = 0;      // first: a fault in here must not come back at the next start
    __asm__ volatile("dsb sy" ::: "memory");
    REC->xnu_state = ST->state;
    if (ST->state == STARTED) keep(ST->log, *(volatile uint32_t *)ST->log_len);     // hung: what had reached the memory
    REC->xnu_reason = ST->reason;
    REC->xnu_code = ST->code;
    REC->xnu_elr = ST->elr;
    REC->xnu_far = ST->far;
    REC->disk_crc = ST->disk_crc;
    REC->disk_ticks = ST->disk_ticks;
    REC->xnu_ticks = ST->ended ? ST->ended - ST->started : 0;
    uint64_t size = ST->size <= REC_LOG_SIZE ? ST->size : 0;
    copy(REC_LOG, (uint64_t)ST->text, size);
    REC->xnu_log = size;
    ST->state = 0;
}
