#include <stddef.h>
#include <stdint.h>

#define TOPRGU 0x10007000
#define sysreg(r) ({ uint64_t v; __asm__ volatile("isb; mrs %0, " #r : "=r"(v)); v; })

// 0x4d0e0000 is Android's pmsg zone, inside the firmware's no-map range 0x4d000000-0x4d0f0000: Linux leaves it alone.
struct record {
    uint64_t magic, stage, result, el, sctlr, freq, before, after, esr, elr, far;
    uint32_t ovl[16], wdt[4];
    uint64_t xnu_state, xnu_reason, xnu_code, xnu_elr, xnu_far, xnu_log, xnu_ticks;    // of the last XNU run
    uint64_t disk_crc, disk_ticks;      // as found, and how long that took
};
#define REC ((volatile struct record *)0x4d0e0000)
#define REC_LOG 0x4d0e1000          // that run's log: its start and its end
#define REC_LOG_SIZE 0xe000
#define MAGIC 0x3142525054535547    // "GUSTPRB1"
#define ASK   0x30554e5854535547    // "GUSTXNU0", twice: start XNU once
// Put there by load-disk's kexec. Not in pstore: after a watchdog reset the bootloader copies an old dump over that at every start.
#define REQUEST ((volatile uint64_t *)0x80222000)

struct payload;
uintptr_t gust_display(const void *dt, size_t size);
void xnu_collect(void);
uint64_t xnu_boot(const void *dt, const struct payload *p, uintptr_t screen);
const struct payload *xnu_next(const struct payload *own);
int xnu_running(void);
void xnu_faulted(uint64_t esr, uint64_t elr, uint64_t far) __attribute__((noreturn));
void reset(void) __attribute__((noreturn));
uint32_t cached_crc(uint64_t at, uint64_t end, uint64_t tables) __attribute__((visibility("hidden")));
void start_xnu(uint64_t entry, uint64_t boot_args) __attribute__((noreturn));
