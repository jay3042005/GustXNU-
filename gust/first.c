// The first program on XNU: process 1, alone, no libraries. The file itself is the root disk (the kernel's mockfs).
#include "sys.h"

static long ask(const char *name, void *to, u64 size)
{
    return call(274, (long)name, length(name), (long)to, (long)&size, 0, 0);
}

void begin(u64 stack)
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
    say(", stack off by "); number(stack & 15); say(", user "); number(call(24, 0, 0, 0, 0, 0, 0));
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
