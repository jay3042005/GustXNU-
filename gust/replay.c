// Run the freestanding probe under qemu-user. These are anonymous guest pages,
// not device access. Only the two observed scanouts are made writable.
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

__asm__(".pushsection .text\n.balign 4096\nprobe:\n.incbin \"out/display.bin\"\n.popsection");
extern uintptr_t probe(const void *, size_t);

static void *map(uintptr_t at, size_t bytes)
{
    void *p = mmap((void *)at, bytes, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(p == (void *)at);
    return p;
}

int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    static unsigned char dt[1 << 20] __attribute__((aligned(8)));
    FILE *fp = fopen(argv[1], "rb");
    assert(fp);
    size_t len = fread(dt, 1, sizeof dt, fp);
    assert(feof(fp) && len > 40);
    fclose(fp);

    // Mismatched inputs must return before even attempting an OVL read.
    assert(!probe(dt, len - 1));
    unsigned char *panel = memmem(dt, len, "dsi_panel_c3u_43_02_0a_dsc_vdo", 30);
    assert(panel);
    panel[0] ^= 1;
    assert(!probe(dt, len));
    panel[0] ^= 1;
    panel[-4] ^= 1;
    assert(!probe(dt, len));
    panel[-4] ^= 1;
    unsigned char *reg = memmem(dt, len, "\0\0\0\0\x7d\xc5\0\0\0\0\0\0\0\xfb\0\0", 16);
    assert(reg);
    reg[5] ^= 1;
    assert(!probe(dt, len));
    reg[5] ^= 1;
    puts("Rejected short tree, wrong panel, mismatched tag and reservation before OVL");

    uint32_t *regs = map(0x1400b000, 4096);
    regs[0x2c/4] = 9;
    regs[0x30/4] = 0x21ff;
    regs[0x38/4] = (1600 << 16) | 720;
    regs[0x44/4] = 2944;
    regs[0xf40/4] = 0x7dc50000;
    for (unsigned i = 0; i < 7; ++i) {
        const unsigned offset[] = {0x2c, 0x30, 0x38, 0x44, 0xf40, 0xf40, 0xf40};
        const unsigned bad[] = {8, 0x1000, (2340 << 16) | 1080, 2880,
                                0x7e0ce000, 0x787b0000, 0x7ec00000 - 4096};
        uint32_t *r = &regs[offset[i]/4], saved = *r;
        *r = bad[i];
        assert(!probe(dt, len));
        *r = saved;
    }
    assert(!mprotect(regs, 4096, PROT_READ));
    puts("Rejected inactive, wrong format/geometry/stride, overlay, foreign and overflow surfaces");

    const uintptr_t fb[] = {0x7dc50000, 0x7e54c000};
    uint32_t *previous = NULL;
    for (int i = 0; i < 2; ++i) {
        assert(!mprotect(regs, 4096, PROT_READ | PROT_WRITE));
        regs[0xf40/4] = fb[i];
        assert(!mprotect(regs, 4096, PROT_READ));
        uint32_t *pixels = map(fb[i], 2944 * 1600);
        uintptr_t result = probe(dt, len);
        printf("scanout %#lx -> %#lx\n", (unsigned long)fb[i], (unsigned long)result);
        assert(result == fb[i]);
        unsigned white = 0, black = 0;
        for (int y = 0; y < 1600; ++y) {
            for (int x = 0; x < 736; ++x) {
                uint32_t p = pixels[736*y + x];
                if (x >= 720 || y < 128 || y >= 176) assert(!p);
                if (p == 0xffffffff) ++white;
                else if (p == 0xff000000) ++black;
                else assert(!p);
            }
        }
        assert(white && black);
        if (previous) assert(!memcmp(previous, pixels, 2944 * 1600));
        assert(!mprotect(pixels, 2944 * 1600, PROT_READ));
        previous = pixels;
    }
    fp = fopen(argv[2], "wb");
    assert(fp);
    fprintf(fp, "P5\n720 80\n255\n");
    for (int y = 112; y < 192; ++y)
        for (int x = 0; x < 720; ++x) fputc(previous[y*736+x] & 255, fp);
    assert(!fclose(fp));
    puts("Identical visible strips; row padding untouched");
}
