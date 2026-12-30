#!/usr/bin/env python3
"""Start the hooked image on an emulated machine without MMU and check what the kernel is handed.

system-test.py LIVE-DTB [LINUX-IMAGE [XNU-KERNEL]]. Called by build.sh. RAM is at 0x40000000 as on the phone; the display
registers are plain memory in the test build of the hook.
"""
import os, pathlib, re, socket, struct, subprocess, sys, tempfile, time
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
LK_TEXT = f"""msr daifset, #15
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
ldr x9, =0x50020000      // the first time round, as if Linux had asked for XNU
ldr x10, [x9]
cbnz x10, 2f
str x9, [x9]
ldr x9, =0x80222000
ldr x10, =0x30554e5854535547
stp x10, x10, [x9]
2: ldr x9, =0x4ff10000
msr vbar_el1, x9
ldr x9, ={KERNEL:#x}
br x9"""
LK = asm(LK_TEXT, START)
ALWAYS = asm(LK_TEXT.replace("cbnz x10, 2f\n", ""), START)       # the request is there at every start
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

def run(image, dtb, regs, wait, dumps, name, watch=None, more=("-m", "6G"), lk=LK):
    with tempfile.TemporaryDirectory() as t:
        t = pathlib.Path(t)
        assert len(image) <= (0x3400000 if lk is LK else 0x4400000)
        load = []
        for i, (at, data) in enumerate([(FILE, image), (DTB, dtb), (START, lk), (OVL, regs)]):
            (t / str(i)).write_bytes(data)
            load += ["-device", f"loader,file={t}/{i},addr={at:#x},force-raw=on"]
        q = subprocess.Popen(["qemu-system-aarch64", "-M", "virt,gic-version=3", "-cpu", "cortex-a55", *more, "-display", "none",
                              "-serial", "none", "-nic", "none", "-monitor", f"unix:{t}/m,server=on,wait=off", *load, "-device", f"loader,addr={START:#x},cpu-num=0"])
        try:
            while not (t / "m").exists() and q.poll() is None: time.sleep(0.2)      # a big memory file takes a while
            time.sleep(1 if watch else wait)
            s = socket.socket(socket.AF_UNIX); s.connect(f"{t}/m"); s.settimeout(10)
            def answer():
                b = b""
                while not b.endswith(b"(qemu) "): b += s.recv(65536)
                return b.decode(errors="replace")
            def say(c):
                s.sendall(c.encode() + b"\n")
                return answer()
            answer()
            for i in range(wait if watch else 0):
                said = say(f'pmemsave {FB:#x} {2944 * 1600} "{t}/fb"')
                if watch(i, (t / "fb").read_bytes(), say): break
                time.sleep(1)
            regs_ = say("info registers")
            for i, (at, n) in enumerate(dumps):
                said = say(f'pmemsave {at:#x} {n} "{t}/d{i}"')
                assert (t / f"d{i}").exists(), said
            return regs_, [(t / f"d{i}").read_bytes() for i in range(len(dumps))]
        finally:
            q.kill(); q.wait()

def record(b):
    v = struct.unpack("<11Q20I", b[:168])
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
    if len(sys.argv) > 3: xnu_cycle(good, dtb, bytes(regs), pathlib.Path(sys.argv[3]).read_bytes())

def picture(fb, name):
    """The screen, half size, grey."""
    rows = [bytes(max(fb[y * 2944 + x * 4 + c] for c in range(3)) for x in range(720)) for y in range(1600)]
    (OUT / name).write_bytes(b"P5\n720 1600\n255\n" + b"".join(rows))

def xnu_cycle(hook, dtb, regs, kernel):
    """Asked for once: XNU starts, comes back, the machine resets, the next start is Linux with XNU's log."""
    disk = (OUT / "first").read_bytes()
    image, *_, entry = pack.hook_image(FAKE, hook, kernel, "virt", disk=disk)
    last = [b"", 0]
    def watch(i, fb, say):
        if fb != last[0]: last[:] = fb, last[1] + 1; picture(fb, "xnu.pgm")
        r = say(f"xp /2gx {SEEN + 64:#x}")
        return "0x000000000000600d" in r
    _, (seen, rec, log) = run(image, dtb, regs, 90, [(SEEN, 72), (REC, 224), (REC + 0x1000, 0xe000)], "xnu", watch)
    v = struct.unpack("<7Q", rec[168:224])
    print("xnu: screen changes", last[1], dict(zip("state reason code elr far log ticks".split(), map(hex, v))), "result", hex(record(rec)[0]["result"]))
    (OUT / "xnu.log").write_bytes(log[:v[5]])
    x = struct.unpack("<9Q", seen)
    assert x[8] == 0x600d and x[:4] == (DTB, 0x11, 0x22, 0x33) and x[7] == KERNEL + entry, "Linux did not follow"
    assert v[0] == 2 and v[5] and b"Darwin Kernel Version" in log, "no log from XNU"
    ticks = [tuple(map(int, m)) for m in re.findall(rb"slept (\d+) times, the clock says (\d+) ms\r?\n", log)]
    print("first program:", ticks, *re.findall(rb"stack off by \d+", log))
    assert re.search(rb"process 1, stack off by \d+, user 0", log) and len(ticks) >= 10 and all(0 <= ms - 1000 * n < 1000 for n, ms in ticks), "the program did not run"
    assert b"panic(" not in log and b"loader_return_after expired" in log

    (OUT / "xnu.pgm").replace(OUT / "first.pgm")
    (OUT / "xnu.log").replace(OUT / "first.log")

    # A request that does not go away must not start XNU for ever.
    _, (seen, rec) = run(image, dtb, regs, 90, [(SEEN, 72), (REC, 224)], "loop", watch, lk=ALWAYS)
    got = record(rec)[0]
    assert struct.unpack("<9Q", seen)[8] == 0x600d and got["result"] == 0xbad8 and struct.unpack("<7Q", rec[168:224])[0] == 2, got
    print("a request that stays: one run, then Linux")

    # Something that is no program: XNU gives up, Linux follows.
    image, *_ = pack.hook_image(FAKE, hook, kernel, "virt", disk=b"nothing" * 3000)
    _, (seen, rec, log) = run(image, dtb, regs, 90, [(SEEN, 72), (REC, 224), (REC + 0x1000, 0xe000)], "bad disk", watch)
    assert struct.unpack("<9Q", seen)[8] == 0x600d and b"Process 1 exec of" in log and struct.unpack("<7Q", rec[168:224])[0] == 2
    print("bad disk: XNU gave up, Linux followed")

    # It never comes back: the watchdog's reset (here the monitor's) has to end in Linux too.
    image, *_ = pack.hook_image(FAKE, hook, kernel, "virt", returns=False)
    def hang(i, fb, say):
        if i == 8: say("system_reset")
        return i > 8 and "0x000000000000600d" in say(f"xp /2gx {SEEN + 64:#x}")
    _, (seen, rec, log) = run(image, dtb, regs, 40, [(SEEN, 72), (REC, 224), (REC + 0x1000, 0xe000)], "hang", hang)
    v = struct.unpack("<7Q", rec[168:224])
    assert struct.unpack("<9Q", seen)[8] == 0x600d and v[0] == 1 and v[5] and b"panic" in log, v
    print("xnu hangs: Linux follows the reset, state", v[0], "log", v[5])

    # A machine it was not made for (the clock differs), and memory that is somebody's: Linux right away.
    other, *_ = pack.hook_image(FAKE, hook, kernel, "gust")
    taken = bytearray(dtb)
    end = struct.unpack_from(">I", dtb, 4)[0]
    taken[end:] = b""
    image, *_ = pack.hook_image(FAKE, hook, kernel, "virt")
    more = struct.pack(">4Q", 0xd0000000, 0x1000, 0, 0)                 # a second entry in the memory reservation block
    rsv = struct.unpack_from(">I", dtb, 16)[0]
    taken[rsv:rsv] = more[:16]
    for field in (4, 8, 12): struct.pack_into(">I", taken, field, struct.unpack_from(">I", dtb, field)[0] + 16)
    for name, i, t, code in (("wrong clock", other, dtb, 0xbad3), ("memory in use", image, bytes(taken), 0xbad4)):
        _, (seen, rec) = run(i, t, regs, 6, [(SEEN, 72), (REC, 224)], name)
        got = record(rec)[0]
        assert struct.unpack("<9Q", seen)[8] == 0x600d and got["result"] == code and not any(rec[168:224]), (name, got)
        print(f"{name}: XNU refused ({code:#x}), Linux started")

if __name__ == "__main__": main()
