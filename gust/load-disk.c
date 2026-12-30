// On the phone, as root: load-disk DISK [XNU]. XNU: a file from pack.py --next, used instead of the one in the boot image; it may
// bring its own small disk, then DISK is "-". Has Linux put the disk where the XNU loader expects it, after everything else in Linux has
// ended (kexec), then restart the phone; and asks for XNU. It happens at the next "systemctl kexec", or not at all: "load-disk -u".
#include <fcntl.h>
#include <linux/kexec.h>
#include <linux/reboot.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define BIG_DISK 0x106000000ul
#define NEXT 0x1a0000000ul
#define CODE 0x19fe00000ul
#define ASK_PAGE 0x4d0ef000
#define ASK 0x30554e5854535547ull

static const uint32_t restart[] = {     // all that runs after Linux: PSCI SYSTEM_RESET
    0x52800120, 0x72b08000,             // mov w0, #9; movk w0, #0x8400, lsl #16
#ifdef PSCI_HVC
    0xd4000002,
#else
    0xd4000003,                         // smc #0
#endif
    0x14000000,
};

static int fail(const char *what) { perror(what); return 1; }

static void *map(const char *path, long *size)
{
    struct stat st;
    int f = open(path, O_RDONLY);
    void *m = f < 0 || fstat(f, &st) ? MAP_FAILED : mmap(0, st.st_size, PROT_READ, MAP_SHARED, f, 0);
    if (m == MAP_FAILED) { perror(path); _exit(1); }
    *size = st.st_size;
    return m;
}

static int ask(uint64_t value)
{
    int f = open("/dev/mem", O_RDWR | O_SYNC);
    volatile uint64_t *m = f < 0 ? MAP_FAILED : mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, f, ASK_PAGE);
    if (m == MAP_FAILED) return fail("/dev/mem");
    m[0] = m[1] = value;
    return m[0] == value && m[1] == value ? 0 : 1;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "/disk";
    if (getpid() == 1) mkdir("/dev", 0755), mount("dev", "/dev", "devtmpfs", 0, 0);       // the emulator's test
    if (!strcmp(path, "-u")) return syscall(SYS_kexec_load, 0, 0, 0, KEXEC_ARCH_AARCH64) ? fail("kexec") : ask(0);
    const char *next = argc > 2 ? argv[2] : getpid() == 1 && !access("/next", R_OK) ? "/next" : 0;
    long bytes = 0, more = 0;
    int n = 0;
    struct kexec_segment s[3];
    if (strcmp(path, "-")) {
        void *disk = map(path, &bytes);
        s[n++] = (struct kexec_segment){ disk, bytes, (void *)BIG_DISK, (bytes + 4095) & ~4095ul };
    }
    if (next) {
        void *xnu = map(next, &more);
        s[n++] = (struct kexec_segment){ xnu, more, (void *)NEXT, (more + 4095) & ~4095ul };
    }
    if (!n) return fprintf(stderr, "nothing to load\n"), 1;
    s[n++] = (struct kexec_segment){ restart, sizeof(restart), (void *)CODE, 4096 };
    if (syscall(SYS_kexec_load, CODE, n, s, KEXEC_ARCH_AARCH64)) return fail("kexec_load");
    if (ask(ASK)) return 1;
    printf("ready: disk of %ld bytes, XNU of %ld\n", bytes, more);
    if (getpid() == 1) reboot(LINUX_REBOOT_CMD_KEXEC);
    return 0;
}
