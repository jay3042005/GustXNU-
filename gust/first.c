// The first program on XNU: process 1, alone, no libraries. The file itself is the root disk (the kernel's mockfs).
typedef unsigned long u64;
struct time { long sec; int usec; };

static long call(long number, long a, long b, long c, long d, long e, long f)
{
    register long x16 __asm__("x16") = number, x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
    __asm__ volatile("svc #0x80; b.cc 1f; neg x0, x0; 1:" : "+r"(x0), "+r"(x1) : "r"(x16), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
    return x0;      // an error is negative
}

static int out;
static u64 length(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static void say(const char *s) { call(4, out, (long)s, length(s), 0, 0, 0); }
static void number(long v)
{
    char b[24]; int i = 23;
    b[i] = 0;
    if (v < 0) { say("-"); v = -v; }
    do b[--i] = '0' + v % 10; while (v /= 10);
    say(b + i);
}
static long ask(const char *name, void *to, u64 size)
{
    return call(274, (long)name, length(name), (long)to, (long)&size, 0, 0);
}
static long now(void)       // milliseconds
{
    struct time t = {0, 0};
    call(116, (long)&t, 0, 0, 0, 0, 0);
    return t.sec * 1000 + t.usec / 1000;
}

void start(void)
{
    char text[64];
    u64 memory = 0;
    out = (int)call(5, (long)"/dev/console", 2, 0, 0, 0, 0);
    say("\n\n"
        "   #   #  #####  #      #       ###          ####    ###    ####   ####\n"
        "   #   #  #      #      #      #   #         #   #  #   #  #      #\n"
        "   #####  ####   #      #      #   #         ####   #   #   ###    ###\n"
        "   #   #  #      #      #      #   #         #   #  #   #      #      #\n"
        "   #   #  #####  #####  #####   ###          ####    ###   ####   ####\n\n"
        "   This is a program, not the kernel.\n   It runs on Apple's XNU, on a POCO C65.\n\n");
    say("   process "); number(call(20, 0, 0, 0, 0, 0, 0));
    say(", user "); number(call(24, 0, 0, 0, 0, 0, 0));
    if (ask("kern.osrelease", text, sizeof(text) - 1) >= 0) { text[63] = 0; say("\n   Darwin "); say(text); }
    if (ask("hw.memsize", &memory, sizeof(memory)) >= 0) { say(", "); number(memory >> 20); say(" MB"); }
    say("\n\n");
    long from = now();
    for (int i = 1;; i++) {
        struct time second = {1, 0};
        long r = call(93, 0, 0, 0, 0, (long)&second, 0);     // select() with nothing to wait for: sleep
        say("   slept "); number(i); say(" times, the clock says "); number(now() - from); say(" ms");
        if (r) { say(", error "); number(r); }
        say("\n");
    }
}
