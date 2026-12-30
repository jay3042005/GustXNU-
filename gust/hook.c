// Calls the probe and leaves a record for Linux in the reserved pstore memory.
#include <stddef.h>
#include <stdint.h>

#ifndef OVL_REGS
#define OVL_REGS 0x1400b000
#endif
#define TOPRGU 0x10007000
#define SECONDS 3

uintptr_t gust_display(const void *dt, size_t size);

// 0x4d0e0000 is Android's pmsg zone, inside the firmware's no-map range 0x4d000000-0x4d0f0000.
struct record {
    uint64_t magic, stage, result, el, sctlr, freq, before, after, esr, elr, far;
    uint32_t ovl[16], wdt[4];
};
#define REC ((volatile struct record *)0x4d0e0000)
#define MAGIC 0x3142525054535547    // "GUSTPRB1"

#define sysreg(r) ({ uint64_t v; __asm__ volatile("isb; mrs %0, " #r : "=r"(v)); v; })

void hook_main(const void *dt)
{
    volatile uint32_t *w = (volatile uint32_t *)REC;
    for (unsigned i = 0; i < sizeof(struct record) / 4; i++) w[i] = 0;
    REC->magic = MAGIC;
    REC->el = sysreg(CurrentEL) >> 2;
    REC->sctlr = REC->el == 2 ? sysreg(sctlr_el2) : sysreg(sctlr_el1);
    REC->freq = sysreg(cntfrq_el0);
    REC->before = sysreg(cntvct_el0);
    REC->stage = 1;

    REC->result = gust_display(dt, 1 << 20);
    REC->stage = 2;

    static const uint16_t at[16] = { 0x20, 0x24, 0x28, 0x2c, 0x30, 0x38, 0x3c, 0x44,
                                     0x90, 0x98, 0x9c, 0xa4, 0xf40, 0xf60, 0xf80, 0xfa0 };
    const volatile uint32_t *ovl = (const volatile uint32_t *)OVL_REGS;
    for (int i = 0; i < 16; i++) REC->ovl[i] = ovl[at[i] / 4];
    REC->stage = 3;
    for (int i = 0; i < 4; i++) REC->wdt[i] = ((const volatile uint32_t *)TOPRGU)[i];
    REC->stage = 4;

    // Long enough to read the text. The count ends it if the timer stands still.
    if (REC->result) {
        uint64_t start = sysreg(cntvct_el0), ticks = SECONDS * (REC->freq ? REC->freq : 13000000);
        for (uint32_t i = 0; i < 200000000 && sysreg(cntvct_el0) - start < ticks; i++) ;
    }
    REC->after = sysreg(cntvct_el0);
    REC->stage = 5;
    __asm__ volatile("dsb sy" ::: "memory");
}

void hook_fault(uint64_t esr, uint64_t elr, uint64_t far)
{
    REC->esr = esr;
    REC->elr = elr;
    REC->far = far;
    __asm__ volatile("dsb sy" ::: "memory");
}
