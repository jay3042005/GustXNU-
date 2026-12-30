"""Prepare XNU for the loader (xnu.c): segments at their places, device tree, boot arguments, and the few changes
to the kernel's code that this phone needs. Everything that can be worked out on the PC is worked out here.
"""
import struct

# Memory nothing else uses on this phone (6 GB); xnu.c checks it at every start.
MEMORY = {"small": (0xc0000000, 0xfe000000), "big": (0x100000000, 0x1bfe00000)}
BIG_DISK = 0x106000000                               # a root disk that is put there by somebody else
VIRT, PAGE = 0xfffffff004000000, 0x4000
MACHINES = {
    "gust": dict(freq=13000000, io=(0x0c000000, 0x14000000), gic=(0x0c000000, 0x0c040000), psci="smc", cores=[i << 8 for i in range(8)]),
    "virt": dict(freq=62500000, io=(0x08000000, 0x18000000), gic=(0x08000000, 0x080a0000), psci="hvc", cores=list(range(8))),    # QEMU
}
ARGS = "debug=0x8 serial=0 -v cpus=1 rd=md0 loader_return_after=15 systrace=1"

# Eight cores, all alike to the scheduler, and the phone's watchdog fed every 10 s, so without its limit of 30 s.
LONG = "debug=0x8 serial=0 -v cpus=8 small_cores=0 rd=md0 toprgu=0x10007000 loader_return_after="

# The same with iOS drawing on the screen instead of the kernel's text. All cores from the start, the date, touch and buttons.
HOME = "debug=0x8 serial=0 cpus=8 small_cores=0 small_cores_after=0 rd=md0 toprgu=0x10007000 fbscale=2 fbfit=1 fb_threads=4 aks_keys=1 touchscreen=3 buttons=2 speed=1 epoch={} loader_return_after="

def macho(data):
    magic, _, _, _, count, _, _, _ = struct.unpack_from("<8I", data)
    assert magic == 0xfeedfacf
    at, segments, symbols, entry = 32, [], {}, None
    for _ in range(count):
        cmd, size = struct.unpack_from("<2I", data, at)
        if cmd == 0x19:
            name, va, room, off, filled = struct.unpack_from("<16s4Q", data, at + 8)
            if room: segments.append((name.rstrip(b"\0").decode(), va, room, data[off:off + filled]))
        elif cmd == 2:
            off, n, strings, _ = struct.unpack_from("<4I", data, at + 8)
            for i in range(n):
                s, kind, _, _, value = struct.unpack_from("<IBBHQ", data, off + 16 * i)
                if not kind & 0xe0 and value: symbols[data[strings + s:data.index(b"\0", strings + s)].decode()] = value
        elif cmd == 5: entry, = struct.unpack_from("<Q", data, at + 16 + 32 * 8)
        at += size
    return segments, symbols, entry

class Tree:
    """Apple's device tree: node = property count, child count, properties, children."""
    def __init__(self, name, props=(), children=()):
        self.props, self.children = [("name", name)] + list(props), list(children)
    def bytes(self):
        out = struct.pack("<2I", len(self.props), len(self.children))
        for name, v in self.props:
            v = v.encode() + b"\0" if isinstance(v, str) else struct.pack("<I", v) if isinstance(v, int) else v
            out += name.encode().ljust(32, b"\0") + struct.pack("<I", len(v)) + v + bytes(-len(v) % 4)
        return out + b"".join(c.bytes() for c in self.children)

def nvram():
    """An empty CHRP image; IOKit wants one."""
    import zlib
    def header(sig, size, name):
        h = bytearray(struct.pack("<BBH12s", sig, 0, size // 16, name))
        s = sum(h)
        while s > 255: s = (s & 255) + (s >> 8)
        h[1] = s
        return bytes(h)
    image = bytearray(header(0x5a, 0x20, b"nvram") + bytes(16) + header(0x70, 0x1fe0, b"common")).ljust(0x2000, b"\0")
    struct.pack_into("<I", image, 20, 1)
    struct.pack_into("<I", image, 16, zlib.adler32(image[20:]))
    return bytes(image)

def identity(name):
    """What iOS asks about the iPhone it runs on: a table of the Merlinx port's identity.h, made from the firmware."""
    import pathlib, re
    text = (pathlib.Path(__file__).parent / "../upstream/IOS-for-Merlinx/xnuloader/identity.h").read_text()
    data = bytes(int(b, 16) for b in re.findall(r"0x(\w\w)", re.search(rf"identity_{name}_data\[\] = {{(.*?)}};", text, re.S)[1]))
    props = re.findall(r'{ "([^"]+)", (\d+), (\d+) }', re.search(rf"identity_{name}\[\] = {{(.*?)\n}};", text, re.S)[1])
    changed = {"artwork-display-gamut": b"sRGB\0", "artwork-device-subtype": struct.pack("<I", 2436)}
    return [(n, changed.get(n, data[int(o):int(o) + int(size)])) for n, o, size in props]

def iphone(root):
    """The device tree of an iPhone X as far as the home screen asks for it. Serial number and addresses are made up."""
    find = lambda name: next(c for c in root.children if c.props[0][1] == name)
    def put(node, props):
        new = dict(props)
        node.props = [p for p in node.props if p[0] not in new] + list(new.items())
    text = lambda s: s.encode().ljust(32, b"\0")
    put(root, identity("root") + [("platform-name", "t8015"), ("serial-number", text("GUST000000000000")), ("mlb-serial-number", text("GUST000000000000MLB")),
                                  ("model-number", text("MQAC2")), ("region-info", text("LL/A")), ("regulatory-model-number", text("A1865"))])
    put(find("chosen"), [("display-scale", 2), ("display-rotation", 0), ("unique-chip-id", q(0x475553540001)), ("chip-id", 0x8015), ("board-id", 6),
                         ("mac-address-wifi0", b"\x02GUST\1"), ("mac-address-bluetooth0", b"\x02GUST\2"), ("boot-manifest-hash", b"gust".ljust(48, b"\0")),
                         ("software-behavior", bytes(16)), ("firmware-version", "iBoot-8422.100.650"), ("certificate-production-status", 1),
                         ("certificate-security-mode", 1), ("effective-production-status-ap", 1), ("effective-security-mode-ap", 1), ("secure-boot", 1),
                         ("production-cert", 1), ("development-cert", 0)])
    put(find("product"), identity("product"))
    return root

q = lambda *v: struct.pack(f"<{len(v)}Q", *v)

def tree(m, low, high, panic_log, disks, file_map, home, touch):
    f, (io, io_size), (dist, redist) = m["freq"], m["io"], m["gic"]
    root = Tree("device-tree", [("compatible", "gust"), ("model", "gust"), ("device_type", "bootrom"), ("target-type", "gust"),
                                ("platform-name", "gust"), ("serial-number", b"GUST".ljust(32, b"\0")), ("#address-cells", 2), ("#size-cells", 2)], [
        Tree("chosen", [("darwin-board", "gust"), ("random-seed", b"SEEDSEED" * 8), ("dram-base", q(low)), ("dram-size", q(high - low)),
                        ("debug-enabled", 1), ("psci-method", m["psci"]), ("firmware-version", "gust"), ("unique-chip-id", q(1)), ("chip-id", 0),
                        ("board-id", 0), ("embedded-panic-log-size", 0x80000), ("nvram-bank-size", 0x2000), ("nvram-bank-count", 1),
                        ("nvram-current-bank", 0), ("nvram-proxy-data", nvram())] + ([("gust-disk", file_map)] if file_map else [])
                       + ([("gust-touch", q(*touch))] if touch else []),
                       [Tree("memory-map", [(name, q(*disk)) for name, disk in disks.items()])]),
        Tree("defaults", [("kern.vm_compressor", 2)]),
        Tree("product"),
        Tree("options"),
        Tree("pram", [("reg", q(panic_log, 0x80000))]),
        Tree("cpus", [], [Tree(f"cpu{i}", [("device_type", "cpu"), ("state", "waiting" if i else "running"), ("reg", core), ("cpu-id", i), ("timebase-frequency", q(f)),
                                        ("fixed-frequency", q(f)), ("clock-frequency", q(1800000000)), ("bus-frequency", q(100000000)),
                                        ("memory-frequency", q(100000000)), ("peripheral-frequency", q(24000000)), ("small-core", 1)]) for i, core in enumerate(m["cores"])]),
        Tree("arm-io", [("device_type", "gust"), ("ranges", q(0, io, io_size)), ("#address-cells", 2), ("#size-cells", 2)], [
            Tree("gic", [("device_type", "interrupt-controller"), ("compatible", "arm,gic-v3"),
                         ("reg", q(dist - io, 0x10000, redist - io, 0x100000))]),
            Tree("uart0", [("device_type", "uart"), ("compatible", "mediatek,mt6577-uart"), ("reg", q(0x11002000 - io, 0x1000)), ("boot-console", 1)])]),
    ])
    return (iphone(root) if home else root).bytes()

def patch(segments, sym, returns_to, slide):
    code = [[name, va, room, bytearray(data)] for name, va, room, data in segments]
    def at(symbol):
        va = sym[symbol]
        s = next(s for s in code if s[1] <= va < s[1] + len(s[3]))
        return s[3], va - s[1]
    def put(symbol, *words):
        data, o = at(symbol)
        struct.pack_into(f"<{len(words)}I", data, o, *words)
    RET = 0xd65f03c0
    # No serial port is wired up. Its driver would wait for a flag that never comes, at every character.
    for name in ("_mt6577_uart_putc", "_mt6577_uart_puts", "_vmapple_uart_init"): put(name, RET)
    # Drivers of other phones.
    put("_redwood_audio_init", RET)
    put("_vmapple_uart_transmit_ready", 0x52800020, RET)
    put("_vmapple_uart_receive_ready", 0x52800000, RET)
    put("_vmapple_uart_transmit_data", RET)
    # The firmware leaves ICC_CTLR_EL1.EOImode set, XNU never deactivates an interrupt, so each would be the last.
    # "msr ICC_BPR1_EL1, xzr" becomes "msr ICC_CTLR_EL1, xzr".
    data, o = at("_gic_v3_irq_cpu_init")
    o = next(i for i in range(o, o + 1024, 4) if data[i:i + 4] == struct.pack("<I", 0xd518cc7f))
    struct.pack_into("<I", data, o, 0xd518cc9f)
    # The text console writes alpha 0, which the display controller shows as nothing.
    data, o = at("_vc_colors")
    for i in range(8): data[o + 16 * i + 11] = 0xff
    data, o = at("_loader_stub_slot")
    assert data[o:o + 8] == b"XNULDRST"
    struct.pack_into("<3Q", data, o + 8, returns_to, 0, slide % 2**64)
    return [(name, va, room, bytes(data)) for name, va, room, data in code]

def payload(kernel, machine, returns_to, args=ARGS, disk=b"", big_disk=None, file_map=b"", more=0, touch=b""):
    """disk: carried along. big_disk: size and CRC-32 of one that is already at BIG_DISK; it is the root then, and disk is md1.
    file_map: where a disk lies on the eMMC (disk-map.py). It is the root with emmc_root=1 in args, and disk is md1.
    touch: the touch screen's firmware.
    more: memory beyond the phone's, for the emulator, where the big disk takes some."""
    m = MACHINES[machine]
    low, high = MEMORY["big" if big_disk or file_map else "small"]
    high += more
    slide = low - VIRT
    segments, sym, entry = macho(kernel)
    up = lambda n: (n + PAGE - 1) & -PAGE
    parts = [(va + slide, room, data) for _, va, room, data in patch(segments, sym, returns_to, slide)]
    panic_log = up(max(to + room for to, room, _ in parts))
    disk_at = panic_log + 0x80000
    disk += bytes(-len(disk) % PAGE)
    touch_at = disk_at + len(disk)
    dt_at = touch_at + up(len(touch))
    disks = {"RAMDisk1" if big_disk or "emmc_root=1" in args else "RAMDisk": (disk_at, len(disk))} if disk else {}
    if big_disk:
        assert dt_at <= BIG_DISK
        dt_at = BIG_DISK + up(big_disk[0])
        disks["RAMDisk"] = (BIG_DISK, up(big_disk[0]))
    dt = tree(m, low, high, panic_log, disks, file_map, "-v" not in args.split(), (touch_at, len(touch)) if touch else None)
    ba_at = dt_at + up(len(dt))
    top = ba_at + PAGE
    ba = struct.pack("<HH4x4Q", 2, 2, VIRT, low, high - low, top) + struct.pack("<6Q", 0, "-v" not in args.split(), 2944, 720, 1600, 32)
    ba += struct.pack("<I4xQI", 0, dt_at - slide, len(dt)) + args.encode().ljust(608, b"\0")
    ba = ba.ljust(720, b"\0") + struct.pack("<2Q", 0, high - low)
    assert len(args) < 608 and dt.count(b"SEEDSEED" * 8) == 1
    parts += [(panic_log, 0x80000, b""), (dt_at, up(len(dt)), dt), (ba_at, PAGE, ba)]
    if disk: parts.append((disk_at, len(disk), disk))
    if touch: parts.append((touch_at, up(len(touch)), touch))
    parts.sort()
    assert all(a[0] + a[1] <= b[0] for a, b in zip(parts, parts[1:])) and parts[0][0] >= low and top <= high
    head = struct.pack("<8s13Q", b"XNUPAYL1", entry + slide, ba_at, ba_at + 40, dt_at + dt.index(b"SEEDSEED" * 8), m["freq"], low, high,
                       sym["_loader_log"] + slide, sym["_loader_log_len"] + slide, BIG_DISK if big_disk else 0, *(big_disk or (0, 0)), len(parts))
    at, table, body = len(head) + 32 * len(parts), b"", b""
    for to, room, data in parts:
        table += q(to, at + len(body), len(data), room)
        body += data + bytes(-len(data) % 16)
    return head + table + body

def disk_id(path):
    import zlib
    size = crc = 0
    with open(path, "rb") as f:
        while b := f.read(1 << 22): size, crc = size + len(b), zlib.crc32(b, crc)
    return size, crc
