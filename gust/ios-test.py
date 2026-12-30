#!/usr/bin/env python3
"""XNU with a big root disk, in the emulator with this phone's 6 GB: ios-test.py LIVE-DTB XNU-KERNEL DISK SECONDS [DISK2]

The disk is in memory before the loader starts, as it will be on the phone. With DISK2, a small one the
payload carries (md1), on eight cores. Leaves out/ios.pgm and out/ios.log.
"""
import importlib, os, pathlib, struct, sys
import pack, xnu
s = importlib.import_module("system-test")

dtb, kernel, disk = (pathlib.Path(a) for a in sys.argv[1:4])
seconds = int(sys.argv[4])
size = disk.stat().st_size
ram = pathlib.Path.home() / "gustxnu/ram.img"           # sparse; QEMU keeps its changes to itself
with open(disk, "rb") as src, open(ram, "wb") as dst:
    dst.truncate(6 << 30)
    done = 0
    while done < size: done += os.copy_file_range(src.fileno(), dst.fileno(), size - done, done, xnu.BIG_DISK - 0x40000000 + done)

regs = bytearray(4096)
for at, v in ((0x2c, 9), (0x30, 0x010021ff), (0x38, 1600 << 16 | 720), (0x44, 2944), (0xf40, s.FB)): struct.pack_into("<I", regs, at, v)
args = xnu.ARGS.replace("loader_return_after=15", f"loader_return_after={seconds}").replace(" systrace=1", "")
second = pathlib.Path(sys.argv[5]).read_bytes() if len(sys.argv) > 5 else b""
if second: args = xnu.LONG.replace(" toprgu=0x10007000", "") + str(seconds)
image, *_ = pack.hook_image(s.FAKE, (s.OUT / "hook-test.bin").read_bytes(), kernel.read_bytes(), "virt", args=args, disk=second, big_disk=xnu.disk_id(disk))
last = [b""]
def watch(i, fb, say):
    if fb != last[0]: last[0] = fb; s.picture(fb, "ios.pgm")
    return "0x000000000000600d" in say(f"xp /2gx {s.SEEN + 64:#x}")
more = ("-smp", "8" if second else "1", "-m", "6G", "-object", f"memory-backend-file,id=ram,size=6G,mem-path={ram},share=off", "-machine", "memory-backend=ram")
_, (rec, log) = s.run(image, dtb.read_bytes(), bytes(regs), seconds + 60, [(s.REC, 240), (s.REC + 0x1000, 0xe000)], "ios", watch, more)
v = struct.unpack("<7Q", rec[168:224])
(s.OUT / "ios.log").write_bytes(log[:v[5]])
print("disk", [hex(i) for i in struct.unpack("<2Q", rec[224:])], "result", hex(s.record(rec)[0]["result"]), "state", v[0], "log", v[5])
print(log[:v[5]].decode(errors="replace").split("--- kernel message buffer")[0])
ram.unlink()
