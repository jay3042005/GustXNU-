// Runs before Linux. Without a kernel behind it: the display probe. With one: XNU, if Linux asked for it, once.
#include "hook.h"

#ifndef OVL_REGS
#define OVL_REGS 0x1400b000
#endif
#define SECONDS 3

void hook_main(const void *dt, const struct payload *xnu)
{
    volatile uint32_t *w = (volatile uint32_t *)REC;
    for (unsigned i = 0; i < sizeof(struct record) / 4; i++) w[i] = 0;
    REC->magic = MAGIC;
    REC->el = sysreg(CurrentEL) >> 2;
    REC->sctlr = REC->el == 2 ? sysreg(sctlr_el2) : sysreg(sctlr_el1);
    REC->freq = sysreg(cntfrq_el0);
    REC->before = sysreg(cntvct_el0);
    int ran = xnu_running();
    xnu_collect();
    int asked = REQUEST[0] == ASK && REQUEST[1] == ASK;
    if (asked) REQUEST[0] = REQUEST[1] = 0;
    __asm__ volatile("dsb sy" ::: "memory");
    REC->stage = 1;
    if (xnu && !asked) return;      // Debian as always, without a delay
    if (ran) { REC->result = 0xbad8; return; }      // never XNU after XNU, whatever memory says: that would be a loop

    REC->result = gust_display(dt, 1 << 20);
    REC->stage = 2;

    static const uint16_t at[16] = { 0x20, 0x24, 0x28, 0x2c, 0x30, 0x38, 0x3c, 0x44,
                                     0x90, 0x98, 0x9c, 0xa4, 0xf40, 0xf60, 0xf80, 0xfa0 };
    const volatile uint32_t *ovl = (const volatile uint32_t *)OVL_REGS;
    for (int i = 0; i < 16; i++) REC->ovl[i] = ovl[at[i] / 4];
    REC->stage = 3;
    for (int i = 0; i < 4; i++) REC->wdt[i] = ((const volatile uint32_t *)TOPRGU)[i];
    REC->stage = 4;

    if (xnu) {
        // Both return only if they refuse.
        if (REC->result && !(xnu = xnu_next(xnu))) REC->result = 0xbad7;
        else if (REC->result) REC->result = xnu_boot(dt, xnu, REC->result);
        return;
    }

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
    if (xnu_running()) xnu_faulted(esr, elr, far);      // Linux cannot start any more
}
