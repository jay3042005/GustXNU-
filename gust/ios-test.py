#!/usr/bin/env python3
"""XNU with a big root disk, in the emulator with this phone's 6 GB: ios-test.py LIVE-DTB XNU-KERNEL DISK SECONDS [DISK2 [--home [--keep]]]

The disk is in memory before the loader starts, as it will be on the phone. With DISK2, a small one the
payload carries (md1), on eight cores. With --home iOS draws on the screen. Leaves out/ios.pgm, out/ios.log and, with DISK2,
out/ios-full.log, which the phone's loader has no room for. The machine then has as much more memory as the disk takes.
--keep: what varstate.c left in the last 256 MB of DISK goes to out/var-0 and out/var-1.
"""
import importlib, os, pathlib, struct, subprocess, sys, tempfile, time
import pack, xnu
s = importlib.import_module("system-test")

dtb, kernel, disk = (pathlib.Path(a) for a in sys.argv[1:4])
seconds = int(sys.argv[4])
size = disk.stat().st_size
ram = pathlib.Path.home() / "gustxnu/ram.img"           # sparse; QEMU keeps its changes to itself
with open(disk, "rb") as src, open(ram, "wb") as dst:
    dst.truncate(9 << 30)
    done = 0
    while done < size: done += os.copy_file_range(src.fileno(), dst.fileno(), size - done, done, xnu.BIG_DISK - 0x40000000 + done)

regs = bytearray(4096)
for at, v in ((0x2c, 9), (0x30, 0x010021ff), (0x38, 1600 << 16 | 720), (0x44, 2944), (0xf40, s.FB)): struct.pack_into("<I", regs, at, v)
args = xnu.ARGS.replace("loader_return_after=15", f"loader_return_after={seconds}").replace(" systrace=1", "")
second = pathlib.Path(sys.argv[5]).read_bytes() if len(sys.argv) > 5 else b""
if second: args = (xnu.HOME.format(int(time.time())) if "--home" in sys.argv else xnu.LONG).replace(" toprgu=0x10007000", "").replace(" touchscreen=3 buttons=2", "") + str(seconds)
more_memory = 0xa0000000 if second else 0
image, *_ = pack.hook_image(s.FAKE, (s.OUT / "hook-test.bin").read_bytes(), kernel.read_bytes(), "virt", args=args, disk=second, big_disk=xnu.disk_id(disk), more=more_memory)
sym = xnu.macho(kernel.read_bytes())[1]["_loader_log"] + xnu.MEMORY["big"][0] - xnu.VIRT
last = [b""]
def watch(i, fb, say):
    if i % 20 == 19: say(f'pmemsave {sym:#x} {0x140000} "{s.OUT}/ios-full.log"')
    if fb != last[0]: last[0] = fb; s.picture(fb, "ios.pgm")
    return "0x000000000000600d" in say(f"xp /2gx {s.SEEN + 64:#x}")
more = ("-smp", "8" if second else "1", "-m", "9G", "-object", f"memory-backend-file,id=ram,size=9G,mem-path={ram},share=off", "-machine", "memory-backend=ram")
tree = pathlib.Path(tempfile.mkdtemp()) / "dtb"
tree.write_bytes(dtb.read_bytes())
subprocess.run(["fdtput", "-t", "x", tree, "/memory", "reg", "0", "40000000", "2", "40000000"], check=True)
for node in subprocess.run(["fdtget", "-l", tree, "/reserved-memory"], capture_output=True, text=True).stdout.split():
    reg = subprocess.run(["fdtget", "-t", "x", tree, f"/reserved-memory/{node}", "reg"], capture_output=True, text=True).stdout.split()
    if reg and (int(reg[0], 16) << 32 | int(reg[1], 16)) >= xnu.MEMORY["big"][1]: subprocess.run(["fdtput", "-r", tree, f"/reserved-memory/{node}"], check=True)
keep = [(xnu.BIG_DISK + size - (2 - i << 27), 1 << 27) for i in range(2)] if "--keep" in sys.argv else []
_, (rec, log, full, *kept) = s.run(image, tree.read_bytes(), bytes(regs), seconds + 60, [(s.REC, 240), (s.REC + 0x1000, 0xe000), (sym, 0x140000), *keep], "ios", watch, more)
v = struct.unpack("<7Q", rec[168:224])
for i, b in enumerate(kept): (s.OUT / f"var-{i}").write_bytes(b)
(s.OUT / "ios.log").write_bytes(log[:v[5]])
(s.OUT / "ios-full.log").write_bytes(full.rstrip(b"\0"))
print("disk", [hex(i) for i in struct.unpack("<2Q", rec[224:])], "result", hex(s.record(rec)[0]["result"]), "state", v[0], "log", v[5])
print(log[:v[5]].decode(errors="replace").split("--- kernel message buffer")[0])
ram.unlink()
