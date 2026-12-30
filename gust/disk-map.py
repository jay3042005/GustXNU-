#!/usr/bin/env python3
"""Where a file lies on the eMMC, for XNU's emmc.c: disk-map.py OUT DISK FILEFRAG PARTITION-START PARTITION-SIZE

FILEFRAG is the output of "filefrag -v -b4096 FILE" on the phone, start and size are in blocks of 512 bytes from
/sys/class/block/mmcblk0pNN. DISK is the same file on the PC. The file must not be changed or moved afterwards (chattr +i).
"""
import re, struct, sys, zlib

CHECK = 256 << 20           # emmc_check=1 reads this much

def pieces(text, start, size, length):
    out, next_ = [], 0
    for line in text.splitlines():
        m = re.match(r"\s*\d+:\s*(\d+)\.\.\s*(\d+):\s*(\d+)\.\.\s*(\d+):\s*(\d+):(.*)", line)
        if not m: continue
        logical, last, physical, _, blocks = map(int, m.groups()[:5])
        flags = set(re.findall(r"[a-z_]+", m[6])) - {"last", "eof"}
        assert not flags, f"not plain data: {flags}"
        assert logical == next_ and last - logical + 1 == blocks, "a hole in the file"
        next_ += blocks
        lba, n = start + physical * 8, blocks * 8
        assert start <= lba and lba + n <= start + size
        if out and sum(out[-1]) == lba: out[-1][1] += n
        else: out.append([lba, n])
    assert next_ * 4096 == length, "the list does not cover the file"
    assert 0 < len(out) <= 64, f"{len(out)} pieces"
    return out

def make(disk, text, start, size):
    with open(disk, "rb") as f:
        head = f.read(CHECK)
        length = f.seek(0, 2)
    found = pieces(text, start, size, length)
    return struct.pack("<2I3Q2I", 0x4b534447, len(found), start, start + size, length // 512, len(head) // 512, zlib.crc32(head)) + b"".join(struct.pack("<2Q", *p) for p in found)

if __name__ == "__main__":
    out, disk, listing, start, size = sys.argv[1:]
    data = make(disk, open(listing).read(), int(start), int(size))
    open(out, "wb").write(data)
    print(f"{len(data)} bytes, {struct.unpack_from('<I', data, 4)[0]} pieces")
