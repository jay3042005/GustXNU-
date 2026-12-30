// All cores at once, and longer than the phone's watchdog allows: process 1, alone, no libraries.
#include "sys.h"

static long ask(const char *name)
{
    int v = 0;
    u64 size = sizeof(v);
    long r = call(274, (long)name, length(name), (long)&v, (long)&size, 0, 0);
    return r < 0 ? r : v;
}

static long child(void)
{
    register long x16 __asm__("x16") = 2, x0 __asm__("x0") = 0, x1 __asm__("x1") = 0;
    __asm__ volatile("svc #0x80\n b.cc 1f\n neg x0, x0\n 1:" : "+r"(x0), "+r"(x1) : "r"(x16) : "memory", "cc");      // fork
    if (x0 < 0) return x0;
    if (x1) {
        u64 n = 1000000000;
        __asm__ volatile("1: subs %0, %0, #1\n b.ne 1b" : "+r"(n) :: "cc");
        call(1, 0, 0, 0, 0, 0, 0);
        for (;;) ;
    }
    return x0;
}

static void work(int programs)
{
    long from = now(), good = 0;
    int status;
    for (int i = 0; i < programs; i++) if (child() > 0) good++;
    for (int i = 0; i < programs; i++) { status = 1; if (call(7, -1, (long)&status, 0, 0, 0, 0) < 0 || status) good--; }
    say("   "); number(good); say(" of "); number(programs); say(programs > 1 ? " programs at once: " : " program: "); number(now() - from); say(" ms\n");
}

void begin(u64 stack)
{
    (void)stack;
    out = (int)call(5, (long)"/dev/console", 2, 0, 0, 0, 0);
    say("\n\n   XNU on a POCO C65\n   cores: "); number(ask("hw.ncpu"));
    say(", in use: "); number(ask("hw.activecpu")); say("\n\n");
    work(1);
    work(2);
    work(4);
    work(8);
    say("\n");
    long from = now();
    for (long n = 5;; n += 5) {
        struct time five = {5, 0};
        call(93, 0, 0, 0, 0, (long)&five, 0);
        say("   still running after "); number((now() - from) / 1000); say(" s\n");
        if (n == 30) work(8);
    }
}
