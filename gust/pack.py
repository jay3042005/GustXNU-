#!/usr/bin/env python3
"""Put the hook in front of the Linux kernel of a boot image that already works.

pack.py IMAGE HOOK OUT        a raw arm64 Image
pack.py --boot BOOT HOOK OUT  a boot image (header v2, gzip kernel); everything but the kernel stays the same
"""
import gzip, struct, sys

LIMIT = 0x7c00000       # what this phone's bootloader unpacks at most

def hook_image(image, hook):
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
    assert hook[mark:mark + 16] == bytes(16) and hook.count(b"GUSTHOOK") == 1
    struct.pack_into("<QQ", hook, mark, at, entry)
    out = bytes(image) + bytes(at - len(image)) + bytes(hook)
    assert len(out) < LIMIT
    return out, word, at, entry

def main():
    args = sys.argv[1:]
    boot = args[0] == "--boot"
    src, hook, dst = args[boot:]
    src, hook = open(src, "rb").read(), open(hook, "rb").read()
    if not boot:
        out, word, at, entry = hook_image(src, hook)
    else:
        page = 2048
        up = lambda n: (n + page - 1) // page * page
        pad = lambda b: b + bytes(-len(b) % page)
        assert src[:8] == b"ANDROID!" and struct.unpack_from("<2I", src, 36) == (page, 2)
        ks, _, rs = struct.unpack_from("<3I", src, 8)
        ds, = struct.unpack_from("<I", src, 1648)
        rest = page + up(ks)
        old = gzip.decompress(src[page:page + ks])
        new, word, at, entry = hook_image(old, hook)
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
