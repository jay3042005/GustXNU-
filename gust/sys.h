// System calls for programs without any library.
typedef unsigned long u64;
struct time { long sec; int usec; };

// (Apple's assembler takes a semicolon for a comment.)
static long call(long number, long a, long b, long c, long d, long e, long f)
{
    register long x16 __asm__("x16") = number, x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
    __asm__ volatile("svc #0x80\n b.cc 1f\n neg x0, x0\n 1:" : "+r"(x0), "+r"(x1) : "r"(x16), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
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

static long now(void)       // milliseconds
{
    struct time t = {0, 0};
    call(116, (long)&t, 0, 0, 0, 0, 0);
    return t.sec * 1000 + t.usec / 1000;
}

// The kernel leaves the stack on any 8 bytes; the CPU wants 16 and kills the program otherwise (the emulator does not check).
void begin(u64 stack) __attribute__((used));
__asm__(".globl _start\n.p2align 2\n_start:\n mov x0, sp\n and sp, x0, #0xfffffffffffffff0\n b _begin\n");
