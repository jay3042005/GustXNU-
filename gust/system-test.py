#!/usr/bin/env python3
"""Start the hooked image on an emulated machine without MMU and check what the kernel is handed.

system-test.py LIVE-DTB [LINUX-IMAGE]. Called by build.sh. RAM is at 0x40000000 as on the phone; the display
registers are plain memory in the test build of the hook.
"""
import os, pathlib, socket, struct, subprocess, sys, tempfile, time
import pack
OUT = pathlib.Path(__file__).parent / "out"
DTB, KERNEL, START, OVL, SEEN, REC, FILE = 0x4bc80000, 0x40080000, 0x48000000, 0x50000000, 0x50010000, 0x4d0e0000, 0x60000000
FB = 0x7e54c000

def asm(text, base):
    with tempfile.TemporaryDirectory() as t:
        t = pathlib.Path(t)
        (t / "a.S").write_text(text)
        subprocess.run(["aarch64-linux-gnu-gcc", "-nostdlib", "-static", f"-Wl,-Ttext={base:#x},-e{base:#x},--build-id=none", "-o", t / "a", t / "a.S"], check=True)
        subprocess.run(["aarch64-linux-gnu-objcopy", "-O", "binary", "-j", ".text", t / "a", t / "b"], check=True)
        return (t / "b").read_bytes()

# What the bootloader does: the kernel in place, arguments in x0-x3, interrupts off. (QEMU keeps the first
# megabyte of RAM for itself while it loads files.)
LK = asm(f"""msr daifset, #15
ldr x9, ={FILE:#x}
ldr x10, ={KERNEL:#x}
ldr x11, =0x3400000
1: ldp x12, x13, [x9], #16
stp x12, x13, [x10], #16
subs x11, x11, #16
b.ne 1b
ldr x0, ={DTB:#x}
mov x1, #0x11
mov x2, #0x22
mov x3, #0x33
ldr x9, =0x4ff00000
mov sp, x9
ldr x9, =0x4ff10000
msr vbar_el1, x9
ldr x9, ={KERNEL:#x}
br x9""", START)
# Stands in for Linux: notes what it was given.
FAKE = asm(f"""nop
b entry
.quad 0, 0x200000, 10, 0, 0, 0
.ascii "ARM\\x64"
.word 0
.fill 4096
entry: ldr x9, ={SEEN:#x}
stp x0, x1, [x9]
stp x2, x3, [x9, #16]
mov x10, sp
mrs x11, vbar_el1
stp x10, x11, [x9, #32]
mrs x10, daif
adr x11, entry
stp x10, x11, [x9, #48]
ldr x10, =0x600d
str x10, [x9, #64]
1: wfe
b 1b""", 0)

def run(image, dtb, regs, wait, dumps, name):
    with tempfile.TemporaryDirectory() as t:
        t = pathlib.Path(t)
        assert len(image) <= 0x3400000
        load = []
        for i, (at, data) in enumerate([(FILE, image), (DTB, dtb), (START, LK), (OVL, regs)]):
            (t / str(i)).write_bytes(data)
            load += ["-device", f"loader,file={t}/{i},addr={at:#x},force-raw=on"]
        q = subprocess.Popen(["qemu-system-aarch64", "-M", "virt", "-cpu", "cortex-a55", "-m", "2G", "-display", "none",
                              "-serial", "none", "-nic", "none", "-monitor", f"unix:{t}/m,server=on,wait=off", *load, "-device", f"loader,addr={START:#x},cpu-num=0"])
        try:
            time.sleep(wait)
            s = socket.socket(socket.AF_UNIX); s.connect(f"{t}/m"); s.settimeout(10)
            def answer():
                b = b""
                while not b.endswith(b"(qemu) "): b += s.recv(65536)
                return b.decode(errors="replace")
            def say(c):
                s.sendall(c.encode() + b"\n")
                return answer()
            answer()
            regs_ = say("info registers")
            for i, (at, n) in enumerate(dumps):
                said = say(f'pmemsave {at:#x} {n} "{t}/d{i}"')
                assert (t / f"d{i}").exists(), said
            return regs_, [(t / f"d{i}").read_bytes() for i in range(len(dumps))]
        finally:
            q.kill(); q.wait()

def record(b):
    v = struct.unpack("<11Q20I", b)
    return dict(zip("magic stage result el sctlr freq before after esr elr far".split(), v)), v[11:27]

def main():
    dtb = pathlib.Path(sys.argv[1]).read_bytes()
    regs = bytearray(4096)
    for at, v in ((0x2c, 9), (0x30, 0x010021ff), (0x38, 1600 << 16 | 720), (0x44, 2944), (0xf40, FB)): struct.pack_into("<I", regs, at, v)
    off = bytearray(regs); struct.pack_into("<I", off, 0x44, 2880)
    good, bad = (OUT / "hook-test.bin").read_bytes(), (OUT / "hook-fault.bin").read_bytes()
    want = None
    for name, hook, tree, r in (("draws", good, dtb, regs), ("wrong pitch", good, dtb, off), ("no device tree", good, bytes(4096), regs), ("bus fault", bad, dtb, regs)):
        image, *_ , at, entry = pack.hook_image(FAKE, hook)
        _, (seen, rec, fb) = run(image, tree, bytes(r), 6, [(SEEN, 72), (REC, 168), (FB, 2944 * 1600)], name)
        x = struct.unpack("<9Q", seen); rec, _ = record(rec)
        assert x[8] == 0x600d, f"{name}: the kernel was not reached"
        assert x[:6] == (DTB, 0x11, 0x22, 0x33, 0x4ff00000, 0x4ff10000) and x[6] == 0x3c0 and x[7] == KERNEL + entry, (name, [hex(i) for i in x])
        assert rec["magic"] == 0x3142525054535547
        drawn = any(fb)
        if name == "draws":
            assert rec["stage"] == 5 and rec["result"] == FB and drawn and not rec["esr"]
            secs = (rec["after"] - rec["before"]) / rec["freq"]
            assert 2.9 < secs < 5, secs
            strip = b"".join(fb[y * 2944:y * 2944 + 2880][::4] for y in range(112, 192))
            assert strip == (OUT / "strip.pgm").read_bytes()[-len(strip):], "not the picture of the function test"
        elif name == "bus fault":
            assert rec["esr"] >> 26 == 0x25 and rec["stage"] < 5 and not drawn, rec
        else:
            assert rec["stage"] == 5 and rec["result"] == 0 and not drawn and not rec["esr"]
        print(f"{name}: stage {rec['stage']}, drawn {drawn}, kernel entered with the bootloader's registers")
    if len(sys.argv) > 2:
        linux = pathlib.Path(sys.argv[2]).read_bytes()
        image, *_ = pack.hook_image(linux, good)
        regs_, (rec,) = run(image, dtb, bytes(regs), 14, [(REC, 168)], "linux")
        pc = int(regs_.split("PC=")[1].split()[0], 16); rec, _ = record(rec)
        print(f"real Linux behind the hook: stage {rec['stage']}, PC {pc:#x}")
        assert rec["stage"] == 5 and pc >> 48 == 0xffff, "Linux did not turn its MMU on"

main()
