#!/usr/bin/env python3
"""The whole way of a big disk: disk-test.py LIVE-DTB LINUX XNU-KERNEL. Debian's kernel starts with load-disk as its only program, places the
disk and restarts; the loader checks it and starts XNU from it. Then the same disk with one bit wrong: refused.
"""
import importlib, os, pathlib, re, struct, subprocess, sys, tempfile, zlib
import pack, xnu
s = importlib.import_module("system-test")
dtb, linux, kernel = (pathlib.Path(a).read_bytes() for a in sys.argv[1:4])
port = pathlib.Path(os.environ.get("PORT", pathlib.Path.home() / "gustxnu/tree"))
sh = lambda *a, **k: subprocess.run(a, check=True, **k)
INITRD, VDTB, MARK = 0x70000000, 0x4bd80000, 0x4d0f8000

with tempfile.TemporaryDirectory() as t:
    t = pathlib.Path(t)
    # a disk of 70 MB with run on it, and nothing else that is a program
    root = t / "root"
    for d in ("sbin", "dev"): (root / d).mkdir(parents=True)
    (root / "sbin/launchd").write_bytes((s.OUT / "run").read_bytes()); (root / "sbin/launchd").chmod(0o755)
    (root / "noise").write_bytes(os.urandom(70 << 20))
    sh(sys.executable, port / "tools/apfs/mkapfs.py", "-o", t / "disk", f"System={root}", stdout=subprocess.DEVNULL)
    disk = (t / "disk").read_bytes()
    # an initramfs by hand: init and the disk
    def entry(name, mode, data):
        h = b"070701" + b"".join(b"%08x" % v for v in (1, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(name) + 1, 0)) + name + b"\0"
        return h + bytes(-len(h) % 4) + data + bytes(-len(data) % 4)
    linux_plain = linux
    right = (len(disk), zlib.crc32(disk))
    wrong = (right[0], right[1] ^ 1)
    hook = (s.OUT / "hook-test.bin").read_bytes()
    newer = lambda: pack.next_xnu(pack.hook_image(linux_plain, hook, kernel, "virt", big_disk=wrong)[0], kernel, "virt", big_disk=right)
    def initrd_of(more):
        files = [(b"init", 0o100755, (s.OUT / "load-disk-test").read_bytes()), (b"disk", 0o100644, disk)] + ([(b"next", 0o100644, more)] if more else [])
        b = b"".join(entry(*f) for f in files) + entry(b"TRAILER!!!", 0, b"")
        return b + bytes((96 << 20) - len(b))
    initrd = bytes(96 << 20)
    # the emulated machine's own device tree for Linux, with the firmware's range as on the phone
    sh("qemu-system-aarch64", "-M", f"virt,gic-version=3,dumpdtb={t}/v.dtb", "-cpu", "cortex-a55", "-m", "6G", "-nic", "none", "-display", "none", stderr=subprocess.DEVNULL)
    dts = sh("dtc", "-q", "-I", "dtb", "-O", "dts", t / "v.dtb", capture_output=True, text=True).stdout
    dts = re.sub(r"chosen \{", f"""reserved-memory {{ #address-cells = <2>; #size-cells = <2>; ranges; fw@4d000000 {{ reg = <0 0x4d000000 0 0x100000>; no-map; }}; }};
    chosen {{ linux,initrd-start = <0 {INITRD:#x}>; linux,initrd-end = <0 {INITRD + len(initrd):#x}>; bootargs = "panic=1";""", dts, count=1)
    vdtb = sh("dtc", "-q", "-I", "dts", "-O", "dtb", input=dts.encode(), capture_output=True).stdout
    # Debian's kernel for this phone has the phone's device tree built in and uses only that.
    linux, at = bytearray(linux), 0
    while (at := linux.find(b"\xd0\x0d\xfe\xed", at)) >= 0:
        room = struct.unpack_from(">I", linux, at + 4)[0]
        if linux.find(b"POCO C65", at, at + room) > 0: break
        at += 4
    assert at > 0 and len(vdtb) <= room, "no built-in device tree"
    linux[at:at + len(vdtb)] = vdtb

    # The bootloader: the machine's device tree the first time, the phone's from then on.
    lk = s.asm(f"""msr daifset, #15
ldr x9, ={s.FILE:#x}
ldr x10, ={s.KERNEL:#x}
ldr x11, =0x4400000
1: ldp x12, x13, [x9], #16
stp x12, x13, [x10], #16
subs x11, x11, #16
b.ne 1b
ldr x0, ={VDTB:#x}
ldr x9, ={MARK:#x}
ldr x10, [x9]
ldr x11, =0x1234
str x11, [x9]
cmp x10, x11
b.ne 2f
ldr x0, ={s.DTB:#x}
2: mov x1, xzr
mov x2, xzr
mov x3, xzr
ldr x9, =0x4ff00000
mov sp, x9
ldr x9, ={s.KERNEL:#x}
br x9""", s.START)
    regs = bytearray(4096)
    for at, v in ((0x2c, 9), (0x30, 0x010021ff), (0x38, 1600 << 16 | 720), (0x44, 2944), (0xf40, s.FB)): struct.pack_into("<I", regs, at, v)
    (t / "vdtb").write_bytes(vdtb)
    more = ("-m", "6G", "-device", f"loader,file={t}/initrd,addr={INITRD:#x},force-raw=on", "-device", f"loader,file={t}/vdtb,addr={VDTB:#x},force-raw=on")
    broken = bytearray(new := newer())
    broken[5 << 20] ^= 1
    for name, big, more_xnu, want in (("disk through a restart", right, None, 0), ("one bit wrong", wrong, None, 0xbad6),
                                      ("newer XNU from memory", wrong, new, 0), ("newer XNU, one bit wrong", right, bytes(broken), 0xbad7)):
        (t / "initrd").write_bytes(initrd_of(more_xnu))
        image, *_ = pack.hook_image(linux, hook, kernel, "virt", big_disk=big)
        def watch(i, fb, say):
            r = [int(v, 16) for v in re.findall(r"0x[0-9a-f]{16}", say(f"xp /34gx {s.REC:#x}"))]
            return r[21] == 2 or r[2] >> 8 == 0xba
        _, (rec, log) = s.run(image, dtb, bytes(regs), 120, [(s.REC, 240), (s.REC + 0x1000, 0xe000)], name, watch, more, lk)
        r, v = s.record(rec)[0], struct.unpack("<9Q", rec[168:240])
        print(f"{name}: result {r['result']:#x}, state {v[0]}, checksum {v[7]:#x} (sent {right[1]:#x})", *re.findall(rb"stack off by \d+", log))
        assert r["result"] == want and v[0] == (0 if want else 2)
        if not want: assert v[7] == right[1] and b"0 of 6 ended well" in log
