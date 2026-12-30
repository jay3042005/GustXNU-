// Process 1 of the iOS test: runs version.c and programs of iOS 16.5, unchanged, one after the other, and says how each ended.
#include "sys.h"

static long start_program(char **args)
{
    static char *none[] = {"PATH=/usr/bin:/bin:/usr/sbin:/sbin", "HOME=/", 0};
    register long x16 __asm__("x16") = 2, x0 __asm__("x0") = 0, x1 __asm__("x1") = 0;
    __asm__ volatile("svc #0x80\n b.cc 1f\n neg x0, x0\n 1:" : "+r"(x0), "+r"(x1) : "r"(x16) : "memory", "cc");      // fork
    if (x0 < 0 || !x1) return x0;
    long r = call(59, (long)args[0], (long)args, (long)none, 0, 0, 0);
    say("cannot start: error "); number(-r); say("\n");
    call(1, 127, 0, 0, 0, 0, 0);
    for (;;) ;
}

#define RUN(...) (char *[]){__VA_ARGS__, 0}

void begin(u64 stack)
{
    out = (int)call(5, (long)"/dev/console", 2, 0, 0, 0, 0);
    for (int fd = 0; fd < 3; fd++) if (fd != out) call(90, out, fd, 0, 0, 0, 0);
    say("\n=== programs of iOS 16.5 === (stack off by "); number(stack & 15); say(")\n");
    char **list[] = {
        RUN("/bin/version"), RUN("/bin/df"), RUN("/sbin/mount"), RUN("/usr/bin/vm_stat"), RUN("/bin/ps", "-A"),
        RUN("/usr/sbin/ioreg", "-r", "-d", "1", "-c", "IOPlatformExpertDevice"),
    };
    int count = sizeof(list) / sizeof(*list), good = 0;
    for (int i = 0; i < count; i++) {
        int status = 0;
        say("\n$"); for (char **a = list[i]; *a; a++) { say(" "); say(*a); }
        say("\n");
        long from = now(), child = start_program(list[i]);
        long r = child < 0 ? child : call(7, child, (long)&status, 0, 0, 0, 0);
        if (r < 0) { say("[error "); number(-r); }
        else if (status & 127) { say("[killed by signal "); number(status & 127); }
        else { say("[exit "); number(status >> 8 & 255); good += !status; }
        say(", "); number(now() - from); say(" ms]\n");
    }
    say("\n=== "); number(good); say(" of "); number(count); say(" ended well ===\n");
    for (;;) { struct time second = {1, 0}; call(93, 0, 0, 0, 0, (long)&second, 0); }
}
