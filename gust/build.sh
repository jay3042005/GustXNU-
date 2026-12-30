#!/bin/bash
# From WSL: bash ios-poco-c65/gust/build.sh. No phone access or boot image writes.
set -euo pipefail
cd "$(dirname "$0")"
fdt=${LIBFDT:-$HOME/poco/linux/scripts/dtc/libfdt}
mtk=${MERLINX:-../upstream/IOS-for-Merlinx}/mtkloader
dtb=${LIVE_DTB:-../../poco-c65/info/live.dtb}    # /sys/firmware/fdt of a phone, stays private
cc=aarch64-linux-gnu-gcc
mkdir -p out
flags=(-Os -Wall -Wextra -Werror -ffunction-sections -fdata-sections -I"$fdt")
"$cc" "${flags[@]}" -I"$mtk" -ffreestanding -nostdlib -static -fpie -fno-stack-protector \
    -mgeneral-regs-only -mstrict-align -Wl,--gc-sections,--build-id=none,-T,probe.ld \
    display.c strings.c "$fdt"/{fdt,fdt_ro}.c -o out/display.elf
aarch64-linux-gnu-objcopy -O binary out/display.elf out/display.bin
# Invoke the exact flat binary from a page-aligned address, just like an early loader.
"$cc" "${flags[@]}" -static replay.c -o out/replay
qemu-aarch64-static out/replay "$dtb" out/strip.pgm

# The same probe as a hook in front of Linux: for the phone, and two builds for the emulated machine.
hook() {
    "$cc" "${flags[@]}" -I"$mtk" -ffreestanding -nostdlib -static -fpie -fno-stack-protector \
        -mgeneral-regs-only -mstrict-align -Wl,--gc-sections,--build-id=none,-T,hook.ld "${@:2}" \
        hook.S hook.c xnu.c display.c strings.c "$fdt"/{fdt,fdt_ro}.c -o "out/$1.elf"
    aarch64-linux-gnu-objcopy -O binary "out/$1.elf" "out/$1.bin"
}
hook hook
hook hook-test -DOVL_REGS=0x50000000 -DPSCI_HVC
hook hook-fault -DOVL_REGS=0x0f000000
# The first program, as XNU's root disk. Apple's format, so with Theos' tools and SDK.
if [ -n "${XNU_KERNEL:-}" ]; then (
    set +u; source "${XNU_ENV:-$HOME/gustxnu/tree/xnu-env.sh}"
    xnu-clang -arch arm64 -Os -static -nostdlib -ffreestanding -fno-stack-protector -fno-builtin -Wall -Wextra -Werror \
        -Wl,-e,_start -Wl,-pagezero_size,0x100000000 -o out/first first.c
); fi
python3 system-test.py "$dtb" ${LINUX_IMAGE:+"$LINUX_IMAGE"} ${XNU_KERNEL:+"$XNU_KERNEL"}
