#!/usr/bin/env python3
"""cores.c in the emulator with eight cores: cores-test.py LIVE-DTB XNU-KERNEL SECONDS. Leaves out/cores.log."""
import importlib, pathlib, struct, sys
import pack, xnu
s = importlib.import_module("system-test")
dtb, kernel = (pathlib.Path(a).read_bytes() for a in sys.argv[1:3])
regs = bytearray(4096)
for at, v in ((0x2c, 9), (0x30, 0x010021ff), (0x38, 1600 << 16 | 720), (0x44, 2944), (0xf40, s.FB)): struct.pack_into("<I", regs, at, v)
image, *_ = pack.hook_image(s.FAKE, (s.OUT / "hook-test.bin").read_bytes(), kernel, "virt", args=xnu.LONG + sys.argv[3], disk=(s.OUT / "cores").read_bytes())
watch = lambda i, fb, say: "0x000000000000600d" in say(f"xp /2gx {s.SEEN + 64:#x}")
_, (rec, log) = s.run(image, dtb, bytes(regs), int(sys.argv[3]) + 60, [(s.REC, 240), (s.REC + 0x1000, 0xe000)], "cores", watch, ("-m", "6G", "-smp", "8"))
v = struct.unpack("<7Q", rec[168:224])
(s.OUT / "cores.log").write_bytes(log[:v[5]])
print("state", v[0], "reason", v[1], "log", v[5])
print(log[:v[5]].decode(errors="replace").split("--- kernel message buffer")[0])
assert v[0] == 2 and b"cores: 8, in use: 8" in log and b"8 of 8 programs" in log
