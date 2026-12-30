// The only entry point is a callable AArch64 function, not an Android boot image.
// Caller supplies the LK device tree and its mapped extent; a stack is required.
#include <libfdt.h>
#include "font8x16.h"

// Only the c3u panel and reservation captured in poco-c65/info/live.dtb.
enum { width = 720, height = 1600, pitch = 2944, base = 0x7dc50000,
       bytes = 0xfb0000, ovl = 0x1400b000 };
#ifndef OVL_REGS
#define OVL_REGS ovl    // the system test puts them in plain memory
#endif

static bool region(const void *dt, int node, uint32_t addr, uint32_t size)
{
    int n;
    const fdt32_t *r = fdt_getprop(dt, node, "reg", &n);
    return r && n == 16 && !r[0] && fdt32_to_cpu(r[1]) == addr &&
           !r[2] && fdt32_to_cpu(r[3]) == size;
}

static bool supported(const void *dt, size_t size)
{
    if (!dt || size < sizeof(struct fdt_header) || fdt_check_header(dt) ||
        fdt_totalsize(dt) > size || fdt_node_check_compatible(dt, 0, "mediatek,MT6768"))
        return false;

    // The separate videolfb-* fields describe a different panel. LK's packed
    // videolfb is little endian, unlike the big-endian reservation above.
    int n, chosen = fdt_path_offset(dt, "/chosen");
    const uint8_t *tag = fdt_getprop(dt, chosen, "atag,videolfb", &n);
    static const char panel[] = "dsi_panel_c3u_43_02_0a_dsc_vdo";
    if (!tag || n < (int)(20 + sizeof panel) || memcmp(tag + 20, panel, sizeof panel))
        return false;
    uint64_t addr;
    uint32_t found, length;
    __builtin_memcpy(&addr, tag, 8);
    __builtin_memcpy(&found, tag + 8, 4);
    __builtin_memcpy(&length, tag + 16, 4);
    if (addr != base || length != bytes || found != 1)
        return false;

    int fb = fdt_node_offset_by_compatible(dt, -1, "mediatek,framebuffer");
    int ctrl = fdt_path_offset(dt, "/disp_ovl0@1400b000");
    return fb >= 0 && fdt_parent_offset(dt, fb) == fdt_path_offset(dt, "/reserved-memory") &&
           fdt_getprop(dt, fb, "no-map", &n) && n == 0 && region(dt, fb, base, bytes) &&
           ctrl >= 0 && !fdt_node_check_compatible(dt, ctrl, "mediatek,disp_ovl0") &&
           region(dt, ctrl, ovl, 4096);
}

// LK uses layer 3 for a second, tightly packed surface. Never draw to that
// surface or fall back to the start of the reservation if layer 0 is unknown.
__attribute__((section(".entry")))
uintptr_t gust_display(const void *dt, size_t size)
{
    if (!supported(dt, size))
        return 0;
    const volatile uint32_t *regs = (const volatile uint32_t *)OVL_REGS;
    if (!(regs[0x2c/4] & 1) || (regs[0x24/4] & 0x10) ||
        regs[0x38/4] != ((height << 16) | width) || regs[0x3c/4] != 0 ||
        (regs[0x44/4] & 0xffff) != pitch)
        return 0;
    unsigned format = (regs[0x30/4] >> 12) & 15;
    if (format != 2 && format != 3)
        return 0;
    uintptr_t addr = regs[0xf40/4];
    if (addr < base || addr - base > bytes - height * pitch ||
        (addr != base && addr != 0x7e54c000))
        return 0;

    // Black and white only; never change alpha mode, layer enables or clocks.
    static const char label[] = "GUST / XNU  -  DISPLAY PROBE";
    enum { scale = 3, left = (width - (sizeof label - 1) * 8 * scale) / 2 };
    for (unsigned y = 0; y < 16 * scale; y++) {
        volatile uint32_t *row = (volatile uint32_t *)(addr + (128 + y) * pitch);
        for (unsigned x = 0; x < (sizeof label - 1) * 8 * scale; x++) {
            unsigned col = x / scale;
            unsigned bits = font8x16[label[col / 8] - ' '][y / scale];
            row[left + x] = bits & (128u >> (col % 8)) ? 0xffffffffu : 0xff000000u;
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return addr;
}
