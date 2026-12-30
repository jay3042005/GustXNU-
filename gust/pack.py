#!/usr/bin/env python3
"""Put the hook in front of the Linux kernel of a boot image that already works.

pack.py IMAGE HOOK OUT        a raw arm64 Image
pack.py --boot BOOT HOOK OUT  a boot image (header v2, gzip kernel); everything but the kernel stays the same
A Mach-O kernel after OUT goes behind the hook: XNU, which then starts once when Linux asks for it.
A file after that is XNU's root disk, carried along. "--big DISK" instead: only its checksum; load-disk brings it into memory.
"--next FLASHED.img OUT KERNEL DISK": a new XNU for load-disk, without flashing. With SECONDS after DISK: a small one
that the file carries itself, eight cores, and the watchdog is fed. With BIG after SECONDS: BIG is the root disk that
load-disk brings, DISK the second one (md1). With "--map MAP check" or "--map MAP root" at the end: a disk on the eMMC
(disk-map.py), only read and compared, or the root disk, with DISK as md1. With "--home FIRMWARE"
after all that: iOS draws on the screen, and FIRMWARE is that of the touch screen (novatek_ts_hdl_fw.bin of the vendor partition).
"""
import gzip, struct, sys, time, zlib
import xnu

LOAD = 0x40080000
LIMIT = 0x7c00000       # what this phone's bootloader unpacks at most

def hook_image(image, hook, kernel=None, machine="gust", returns=True, **more):
    """The Image unchanged except for the target of its first branch, then the hook."""
    image = bytearray(image)
    assert image[56:60] == b"ARM\x64", "not an arm64 Image"
    size, = struct.unpack_from("<Q", image, 16)
    word = next(i for i in (0, 4) if image[i + 3] & 0xfc == 0x14)     # b primary_entry
    code, = struct.unpack_from("<I", image, word)
    entry = word + (code & 0x3ffffff) * 4
    assert code & 0x2000000 == 0 and entry < len(image)
    at = (max(size, len(image)) + 0xffff) & ~0xffff      # behind the kernel's own zeroed memory
    struct.pack_into("<I", image, word, 0x14000000 | (at - word) >> 2)
    hook = bytearray(hook)
    mark = hook.index(b"GUSTHOOK") + 8
    assert hook[mark:mark + 24] == bytes(24) and hook.count(b"GUSTHOOK") == 1
    struct.pack_into("<QQ", hook, mark, at, entry)
    if kernel:
        here = LOAD + at
        assert here >> 21 == (here + len(hook)) >> 21       # XNU maps one 2 MB block to come back
        returns_to, = struct.unpack_from("<Q", hook, mark + 24)
        hook += bytes(-len(hook) % 4096)
        struct.pack_into("<Q", hook, mark + 16, len(hook))
        hook += xnu.payload(kernel, machine, here + returns_to if returns else 0, **more)
    out = bytes(image) + bytes(at - len(image)) + bytes(hook)
    assert len(out) < LIMIT and LOAD + len(out) < 0x47c80000        # the ramdisk
    return out, word, at, entry

def next_xnu(image, kernel, machine="gust", **more):
    """A file for load-disk: another XNU for the loader in this Image (hook_image's), which stays as it is."""
    mark = image.rindex(b"GUSTHOOK") + 8
    at, _, _, returns_to = struct.unpack_from("<4Q", image, mark)
    p = xnu.payload(kernel, machine, LOAD + at + returns_to, **more)
    p += bytes(-len(p) % 64)
    return struct.pack("<8s2Q40x", b"GUSTNEXT", len(p), zlib.crc32(p)) + p

QUIET = {"args": xnu.ARGS.replace(" systrace=1", "")}

def main():
    args = sys.argv[1:]
    if args[0] == "--next":
        file_map, use, long, touch = b"", "", xnu.LONG, b""
        if args[-2] == "--home": long, touch, args = xnu.HOME.format(int(time.time())), open(args[-1], "rb").read(), args[:-2]
        if "--map" in args: file_map, use, args = open(args[-2], "rb").read(), args[-1], args[:-3]
        assert use in ("", "check", "root")
        _, flashed, dst, kernel, disk, *seconds = args
        b = open(flashed, "rb").read()
        image = gzip.decompress(b[2048:2048 + struct.unpack_from("<I", b, 8)[0]])
        how = {"disk": open(disk, "rb").read(), "args": long + seconds[0]} if seconds else {"big_disk": xnu.disk_id(disk), **QUIET}
        if use: how.update(file_map=file_map, args=how["args"] + f" emmc_{use}=1")
        if touch: how["touch"] = touch
        if len(seconds) > 1: how["big_disk"] = xnu.disk_id(seconds[1])
        return open(dst, "wb").write(next_xnu(image, open(kernel, "rb").read(), **how))
    boot = args[0] == "--boot"
    src, hook, dst, *more = args[boot:]
    big = None
    if "--big" in more: big, more = xnu.disk_id(more[-1]), more[:-2]
    kernel, disk = ([open(f, "rb").read() for f in more] + [None, b""][len(more):])
    src, hook = open(src, "rb").read(), open(hook, "rb").read()
    if not boot:
        out, word, at, entry = hook_image(src, hook, kernel, disk=disk, big_disk=big, **(QUIET if big else {}))
    else:
        page = 2048
        up = lambda n: (n + page - 1) // page * page
        pad = lambda b: b + bytes(-len(b) % page)
        assert src[:8] == b"ANDROID!" and struct.unpack_from("<2I", src, 36) == (page, 2)
        ks, _, rs = struct.unpack_from("<3I", src, 8)
        ds, = struct.unpack_from("<I", src, 1648)
        rest = page + up(ks)
        old = gzip.decompress(src[page:page + ks])
        new, word, at, entry = hook_image(old, hook, kernel, disk=disk, big_disk=big, **(QUIET if big else {}))
        assert new[:word] + old[word:word + 4] + new[word + 4:len(old)] == old
        kernel = gzip.compress(new, 9, mtime=0)
        header = bytearray(src[:page])
        struct.pack_into("<I", header, 8, len(kernel))
        tail = src[rest:rest + up(rs) + up(ds)]
        out = bytes(header) + pad(kernel) + tail
        assert len(out) <= 64 << 20
    open(dst, "wb").write(out)
    print(f"branch at {word:#x} -> hook at {at:#x} -> kernel at {entry:#x}, {len(out)} bytes")

if __name__ == "__main__":
    main()
