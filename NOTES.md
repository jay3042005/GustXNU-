# iOS kernel (XNU) on the POCO C65

Checked 2026-12-30. **XNU has started on the phone and run a program of ours. iOS has not.**
Support claims for other phones are the projects' own.

## Gust display diagnostic (PC only)

Run `bash gust/build.sh` in WSL. It uses the existing AArch64 GCC/binutils,
static cross libc, qemu-aarch64-static, the Merlinx font and the Linux tree's `scripts/dtc/libfdt` (`LIBFDT` overrides
its directory). `gust/out/display.bin` is a callable AArch64 function, **not a boot image**. With a stack and a
page-aligned code base, pass the LK DT pointer and readable byte count in x0/x1. It returns the drawn address or 0.
`gust/out/replay` runs the flat bytes against `../poco-c65/info/live.dtb` and anonymous pages modeling OVL0 and
video RAM. `out/strip.pgm` shows the result. This cannot prove live MMIO access, the format bits or visibility under layer 3.

- Trust the packed little-endian `/chosen/atag,videolfb` only when it agrees with the big-endian framebuffer
  reservation (`../poco-c65/info/live.dts:52,539`). The separate `videolfb-*` properties name a different panel.
- Layer 0: 720x1600 at 2944 bytes/row, buffer 0x7dc50000 or 0x7e54c000. Layer 3 at 0x7e0ce000 is not a target.
  `../poco-c65/info/hyperos-hang/expdb-off.txt:8168,8959-8961`. No OVL writes, clock changes or watchdog resets.
- Do not copy the reference chain stub to 0x4a000000. It overlaps the captured recovery initrd
  [0x47c80000,0x4a54f768). LK entered at 0x40080000 with DT at 0x4bc80000 (`info/test1/expdb.txt:20093`).
  Recheck live reservations each boot before allocating kernel or scratch space.

## The probe in front of Linux

`gust/pack.py --boot` puts `out/hook.bin` behind the kernel of a boot image that already works and points the kernel's
first branch at it. Ramdisk, stock dtb and every other kernel byte stay the same. At start: draw, wait 3 seconds, start
Linux with the bootloader's registers. No copying, no reset, no watchdog write. An exception is noted and Linux starts anyway.
A read that hangs the bus cannot be caught: then hold Volume Down + Power and flash the old image.

The record is at 0x4d0e0000 (`struct record` in `gust/hook.c`), inside the firmware's no-map range, so Linux leaves it alone.
`gust/system-test.py` starts it under QEMU: good case, wrong pitch, no device tree, bus fault, and the real kernel behind it.
QEMU cannot show the real display registers, GenieZone or the bootloader's watchdog.

**On the phone, 2026-12-30, one start:** the text was visible, then Debian started; its USB devices appeared about 19 s after
the restart command. So code at the bootloader's entry can read the device tree and OVL0 and write the framebuffer, layer 3 does not
hide the text, and a pause of up to 3 s does not trip a watchdog.

The record of that start, read from Linux through `/dev/mem`:

| Value | Read | Meaning |
|---|---|---|
| Exception level | 1 | EL1; no exception happened |
| SCTLR_EL1 | 0x30d00800 | MMU, data and instruction caches off |
| CNTFRQ / CNTVCT at entry | 13 MHz / 0x7e32e93 | the counter was at 10.2 s; probe and pause took 3.16 s |
| OVL0 +0x2c | 0x9 | layers 0 and 3 on |
| Layer 0 | con 0x21ff, 720x1600, pitch 2944, 0x7e54c000 | the buffer the probe drew in |
| Layer 3 | con 0x21ff, 720x1600, pitch 2880, 0x7e0ce000 | does not hide the text |
| TOPRGU mode / length | 0x7d / 0xf000 | **watchdog already on, 30 s** [LIKELY, by the Linux driver's units] |

So an XNU that hangs should be reset by the watchdog, and one that lives longer has to service it. A reset starts `boot_a` again.
The bus did not block EL1 from reading OVL0 or TOPRGU.

## XNU in front of Linux

Built 2026-12-30 in WSL from the Merlinx tree `efd7f1bb`, clang 18, in one minute; its kernel is the one of all these ports.
`pack.py --boot BOOT out/hook.bin OUT KERNEL` puts it behind the hook: 65 MB unpacked, ends at 0x44217428, below the ramdisk.

- **Debian starts as always unless it asked for XNU**: "GUSTXNU0" twice at 0x80222000, put there by `load-disk`'s kexec. The request is erased before
  anything else, and XNU never starts right after XNU (0xbad8).
- `xnu.c` checks clock, exception level and that 0xc0000000-0xfe000000 is free in this start's device tree, else Linux starts.
- XNU panics or 15 s pass: it comes back, the screen stays 6 s, PSCI reset. It hangs: the firmware's watchdog, about 30 s.
  The next start is Debian, with result, times and log at 0x4d0e0000 (`struct record`, `REC_LOG`).
- The log waits at 0x80200000 during the reset, because the other port saw the bootloader overwrite 0x4d010000-0x4d0effff
  after a crash. Here the log came through a PSCI reset whole. Through a watchdog reset: unknown.
- Kernel changes made by `xnu.py`: serial port functions off, EOImode cleared, console text opaque, return address.
- Reviewed for the boot arguments in `xnu.py` without a root disk: no access to PMIC, regulators, clocks, charger, eMMC, watchdog
  or display power. **With a root disk or RAM disk the `redwood_*` drivers start**, USB by default: review those first.
- **On the phone, 2026-12-30, one start:** the text was seen on the screen; 0.648 s from the jump to the return, ended by the
  expected panic, no exception. GIC v3 at 0x0c000000, MMU, caches, scheduler, IOKit and BSD start came up on one core. The phone was
  back in Debian about 40 s after the restart command. Log: `xnu-phone.log`. The 15 s limit and the watchdog were not needed.
- Not shown yet: more than one core, any driver of this phone's hardware.
- QEMU cannot show: the real interrupt controller under GenieZone, cache effects, how slow the text console is here.

### The first program

`first.c` is a static program of 32 KB. The file itself is the RAM disk (`RAMDisk` in the device tree, md0): the kernel's mockfs
shows any device that is not APFS as `/sbin/launchd`. `pack.py ... OUT KERNEL out/first` puts it in.

- With a root disk the kernel calls `redwood_input_init` and `redwood_audio_init`. The first starts a USB driver by default that writes to
  0x11200000 and 0x11cc0000. `xnu.py` cuts both out. Everything else there needs its own boot argument (source and
  disassembly read, not run).
- In QEMU: runs as process 1, 14 sleeps of one second, clock 0.9 % late in total, then the 15 s limit brings the loader back.
- Its text is in the saved log: what a program writes to /dev/console goes there too.
- **On the phone, 2026-12-30, one run:** the same. Process 1, 14 sleeps, 14122 ms on the clock, no panic; the 15 s limit returned after
  15.08 s and Debian was back 51 s after the restart command. Log: `first-phone.log`. So root mount, starting a program,
  EL0, system calls, timer interrupts and the limit work on one core.

### Programs of iOS 16.5

2026-12-30, QEMU only. `ios165/fetch.sh` of the Merlinx tree fetches parts of Apple's iPhone X IPSW (20F66, arm64) from Apple and unpacks them:
13 GB with the disk images kept. `ios-image.py` makes a root disk of it: dyld, the whole shared cache, /bin, /usr/bin, /usr/sbin: 967 MB.

- `run.c` as process 1 starts `version.c`, df, mount, vm_stat, ps and ioreg. All six end with 0; the version is "iPhone OS 16.5 20F66".
- **Memory: 0x100000000-0x1bfe00000 is one free block of 3 GB** in this phone's device tree. The kernel goes to its start, the disk to
  0x106000000 (`big_disk=` in `xnu.py`), and the loader leaves the disk's memory alone.
- iOS has no sw_vers and no uname. Apple's assembler takes a semicolon for a comment, also inside inline assembly.
- `systrace=1` fills the screen with failed calls: only for searching.
- **Open for the phone:** the disk does not fit a boot image (the bootloader unpacks 124 MB at most). Something has to put it at 0x106000000:
  Linux before the restart (see below), or the loader, from the eMMC.

### Memory above 4 GB survives a restart

On the phone, 2026-12-30, one normal restart from Debian. 332800 pages (1.3 GB) held their own address as a pattern. After the restart Linux found
328258 of them (98.6 %) exact and 3 partly overwritten. 0x144000000-0x178000000, 832 MB in one piece, had no wrong byte.

- [LIKELY] The rest was reused by Linux itself, before or after the restart. The loader runs before Linux, so it should find more.
- 0x100000000-0x140000000 held few of the pages: hardly tested.
- So a checksum in the loader is a must: one wrong page is a broken disk.
- What came of it: **`load-disk DISK` in Debian, then `systemctl kexec`.** Linux itself copies the disk to 0x106000000 after everything in it has
  ended, and jumps to four instructions that restart the phone. Nothing has to be reserved and nothing runs after the copy.
- The size and CRC-32 of the disk are in the boot image (`pack.py ... KERNEL --big DISK`). The loader refuses another disk (0xbad6) and Linux starts.
  It reads the disk with the MMU and cache on for that loop: with them off each read goes to the memory alone.
- `disk-test.py` runs all of it in QEMU with Debian's kernel, a disk of 70 MB, and one with a wrong checksum. That kernel has the phone's device
  tree built in and ignores any other; the test replaces it in its copy.
- On the phone, 2026-12-30: kexec with eight cores works, the check of 967 MB takes 0.35 s, and nothing was damaged in two of two runs.
- `load-disk DISK XNU` also brings a newer XNU (`pack.py --next FLASHED.img OUT KERNEL DISK`), used once instead of the one in the boot image. So a new
  kernel or disk needs no flashing, only a new loader does. Works on the phone.

### Programs of iOS 16.5 on the phone

2026-12-30, `ios-phone.log`: a version program with CoreFoundation ("iPhone OS 16.5 20F66"), `df`, `mount`, `vm_stat`, `ps`, `ioreg`. All ended with 0, in
1.1 s together, then Linux came back by itself.

- The first try ended in SIGBUS in process 1. XNU puts the stack of a new program on 8 bytes; the CPU wants 16 when it is used. Apple's programs align
  it at their start, ours did not. **QEMU does not check this.** `first` had been lucky (off by 0), `run` was off by 8; it changes from run to run.
  Fixed in `sys.h`.

### Eight cores and the watchdog

2026-12-30, `cores-phone.log`, brought with `load-disk - XNU` and not flashed:

- The kernel starts cores 1 to 7 with PSCI CPU_ON over SMC, ids 0x100 to 0x700. All joined within 20 ms. The same work: 1 program 1705 ms, 4 at once
  1706 ms, 8 at once 1845 ms.
- `small_cores=0`: the scheduler takes all cores as alike. Six are Cortex-A55, two Cortex-A75; the kernel can pair them (`small-core`), but expects to
  start on a fast one, and here it starts on core 0.
- `toprgu=0x10007000` (`xnu.patch`) feeds the watchdog every 10 s: 75 s without a reset. The same run without it was reset after about 30 s, so the
  watchdog is real and still guards against a hang.
- **A reset by the watchdog loses XNU's log**: the bootloader starts twice and the stash is gone. Only a normal return brings the log back.

### Apple's launchd

2026-12-30, `launchd-phone.log`: 45 s on eight cores, then Linux came back by itself. Process 1 is `launchd` of iOS 16.5, unchanged. It started `logd`,
`notifyd`, `cfprefsd` and `distnoted` of iOS and three helpers of the Merlinx port. That port's `init` ran before it: 23 checks, 0 failed. `svc_test` passes in
QEMU; on the phone its result is in the part of the log that is cut out.

- Two disks: md0 with 968 MB (`ios-image.py PORT OUT launchd`), and md1, 4 MB, carried with the kernel: the port's `userland/root.apfs`, built with
  `RC_JOBS=gust/rc.jobs` and a short `JOBS`. 1.9 GB of memory stay free.
- The port's whole system image, 2.5 GB, starts in QEMU. On the phone kexec needs 13 minutes to take it and it never got as far as XNU.
- **pstore is no place for the request.** After a reset by the watchdog the bootloader saves pstore to `expdb` ("kedump") and copies that old dump back over
  0x4d010000-0x4d0effff at every later start. Before that a request at 0x4d0ef000 survived. The record of the hook is written after it, so it is fine.
- **A boot loop, our fault.** launchd writes more than the 56 KB kept, and the end of the log was copied from an odd address. Without the MMU that is an
  alignment fault (ESR 0x96000021); QEMU does not show it. The fault handler reset the phone, the next start tried the same copy, and so on. Now the copy
  is aligned, a fault there is noted once (reason 0xfa) and Linux starts. Way out of such a loop: Volume Down + Power, flash `boot_a`.

### The root disk on the eMMC

2026-12-30, `storage-phone.log`: the Merlinx port's whole system image, 2.5 GB, started from the eMMC. `init`: 36 checks, 0 failed, `svc_test`: 0 failed, 120 s,
2.9 GB of memory free. Then Linux came back by itself.

- The disk is an ordinary file on Debian's ext4, `/var/lib/gustxnu/system.apfs`, made unchangeable (`chattr +i`). No partition was changed. `disk-map.py` turns
  `filefrag` into a list of its pieces; XNU gets it in its device tree (`gust-disk`). **A new file needs a new list.** Debian read the same blocks from
  the raw device first: the SHA-256 is the file's.
- `emmc.c` replaces the port's driver, which can write and searches the partition table. Ours has three commands: read one, read several, stop. Outside of the
  file it reads nothing. `emmc-test.c` checks this against a controller made of code.
- MSDC0 at 0x11230000, as the bootloader leaves it, PIO: 256 MB in 17.9 s (14 MB/s), checksum right, no errors. DMA would be faster.
- `pack.py --next FLASHED.img OUT KERNEL DISK SECONDS --map MAP check|root`, then `load-disk - OUT` and `systemctl kexec`. No flashing.
- Not tested in the emulator: it has no such controller. Only the refusal of a wrong list was.

### Fastboot without buttons

The phone's device tree has the switch (`toprgu`, `syscon-reboot-mode`): the low 4 bits of 0x10007024, 3 = fastboot. Set through `/dev/mem`, then a normal
restart. Used on the phone: fastboot after 24 s. The bootloader clears it.
- Read with a small kernel module, because this kernel has no /proc/kcore and /dev/mem refuses normal memory.

`gust/system-test.py` covers the normal way, a disk that is no program, a kernel that never returns, a wrong clock and occupied memory. Without a disk the panic
"specified root memory device, md0, has not been configured" is the expected end.

## The home screen, 2026-12-30

Seen on the phone by its owner, with the system image on the eMMC, read only. `pack.py ... --map MAP root --home` makes it,
`ios-test.py ... --home` runs the same in the emulator. The run was 300 s and Linux came back by itself; the image's
SHA-256 was the same afterwards, no storage errors, 37 °C.

- First full picture 136 s after the start, 10 to 15 frames/s by the driver's count, 5.5 ms for each in the driver.
  The processor draws; `fb_flip` stays off.
- 2.3 GB of memory still available at the end.
- **What it hung on:** SpringBoard waited for `lsd`, and `lsd` for libMobileGestalt. That looks for an `IONetworkController`
  with `local-mac-address` and gives up after a timeout, again for every question. With the iPhone X's identity in the
  device tree (`iphone()` in `gust/xnu.py`: model, product, addresses) `lsd` went from 5 % to 56 % of a core.
  All of it was added at once, so which property ended the wait was not singled out. Serial number and addresses are made up.
- The emulator never got past the Apple logo in 240 s, there it is only slow. The phone is the better test for this.
- Slow start: the eMMC is read by the processor at 14 MB/s and about 1.4 GB of files end up in memory.

### Touch and buttons

Work on the phone since 2026-12-30, confirmed by its owner. `gust/touch.c` takes the place of the port's `redwood_nvt.c`; the pins are
the same as on the Redmi Note 9 (GPIO 32 to 35, 92, 1), the chip (NT36528) and its firmware are not.

- The firmware (`novatek_ts_hdl_fw.bin` from the phone's vendor partition, not in the repository) comes with the payload, `/chosen/gust-touch`
  says where it is. The upload takes 1.9 s with the pins moved by hand, then the chip reports state 0xa0.
- A packet is 65 bytes, sum 0, about 180 a second while a finger is down. GPIO 1 is high for 1.2 ms. Read then, 333 of 333 were good. In iOS 6566 of 6566
  in 10 minutes. Read at another time it is what is left over, shifted by some bytes. That is why the first version, which asked for the screen's size, gave up.
- With its interrupt masked by Linux the interrupt controller did not keep the edge (0 of 333). The driver looks at the pin every ms as well.
- `gust/touch-read.h` also ran as a program in Debian through `/dev/mem`, with the Linux driver unbound (`spi0.0`): much faster than a restart each time.
- Power button: the port's `redwood_mtkkeys.c` (`buttons=2`) only reads the keypad and one PMIC register. Its other half changes clocks and voltages
  (`mtk_cpufreq`, `mali_mhz`) and is not asked for.
- `redwood_input_init` now starts these two and nothing else; the port's other drivers in it are for parts of other phones.
- Five fingers held for 1.5 s end the run.

## Answer

Possible in principle: Apple's kernel is open source and several projects run it on the same chip, MT6768, with iOS 16.5
or 16.7 on top. No port for the C65 (`gust`/`gale`) was found on GitHub. The nearest one is the Realme 6i.

It would be an experiment, not a daily phone: no calls, no Apple ID, no App Store, unfinished sound.

**iOS 16 is the limit.** From iOS 17 Apple ships only arm64e programs, which need pointer authentication. The
Cortex-A75/A55 lacks it. (UniXNU lists iPadOS 17 for older chips; its MT6768 port ran 17.7.11, then moved to 16.7.16.)

## Ports on this chip

| Project | Phone | Reported |
|---|---|---|
| [bn2002/hakios-rmx2042](https://github.com/bn2002/hakios-rmx2042) | Realme 6i | iOS 16.5: home screen, touch, GPU, Wi-Fi, battery. Storage read-only, no iOS sound, no Bluetooth |
| [Yousef13710/IOS-for-Merlinx](https://github.com/Yousef13710/IOS-for-Merlinx) | Redmi Note 9 | iOS 16.5: also saved data, some Bluetooth and camera. **Builds on Linux.** Does not charge |
| [RichkovGit/hakios-lancelot](https://github.com/RichkovGit/hakios-lancelot) | Redmi 9 | iOS 16.5: also rotation, flashlight. About 30 frames/s |
| [Dracen-W/UniXNU-merlinx](https://github.com/Dracen-W/UniXNU-merlinx) | Redmi Note 9 | iOS 16.7.16: 8 cores, GPU, sound, saved data. No Wi-Fi. Paused |
| [efremmanac-prog/xnu-kernel-mtk-helio-coful](https://github.com/efremmanac-prog/xnu-kernel-mtk-helio-coful) | Moto G31 | iOS 16.5: Wi-Fi, Safari, GPU at 950 MHz |

`upstream/` holds the first two for reading: `1e2721dc` and `efd7f1bb`. None of their scripts were run.

## This phone against the Realme 6i

| Part | Realme 6i | POCO C65 | Work |
|---|---|---|---|
| Chip, GPU, power chip | MT6768, Mali-G52, MT6358 | same | small |
| Screen | 720x1600, set up by the bootloader | 720x1600, NT36528 | small, [LIKELY] the same method |
| Touch | NT36525B on SPI2, reset GPIO 23 | NT36528 on spi0, reset GPIO 92, irq GPIO 1 | medium; our Linux driver knows the protocol |
| Wi-Fi | `soc1_0` firmware | same file names | small to medium |
| Boot | one `boot`, 32 MB | `boot_a`, 64 MB, stock dtb must stay inside | medium |
| RAM | 4 GB | 6 GB | memory map; the Infinix reference has 6 GB |
| Charging | MT6370 | SC89890H on i2c 6 | **must be solved first** |
| Speaker | SIA8101 | FS15xx / AW87359 | large, last |

## Rules for this phone

- **Never run the upstream installers here.** The Realme one rewrites the partition table; the Merlinx one deletes `super`,
  `cache` and `userdata` from it and creates other partitions.
- No partition table change is needed: the partition name is `SYSTEM_PART` in `mtkloader.c` and `EMMC_PART` in
  `redwood_emmc.c`. The 2.3 GB system image does not fit in `cust` (2 GB). `userdata` fits and costs Android or Debian.
- `fastboot boot` crashes this bootloader, so every test is a write to `boot_a`. Keep a known-good image ready.
- iOS there has no charging control. The charger chip acts on its own: test on battery, short runs, watch the temperature.
- The Merlinx loader changes a CPU PLL; the kernel's optional GPU boost asks for 1000 mV, above the 950 mV
  limit in `../GustLinux/kernel/board/mt6768-xiaomi-gust.dts:219`. Leave clocks, PMIC and charger untouched.
- The display function returns to its caller. Reset alone is not a one-shot exit: LK can load the same `boot_a`
  again. Do not flash a standalone reset loop. Before a device test, verify a bounded handoff to a known-good
  system, a watchdog fallback and battery-temperature protection. The Debian userspace guard is absent before boot.
- Apple's files are not in these repositories. The scripts download iOS from Apple, whose licence allows iOS only on Apple
  devices. Never publish an image that contains it.

## Order, if we do it

1. Build the kernel and loader from the Merlinx tree in WSL (it needs Linux x86-64 and 18-20 GB).
2. Add a `gust` device: memory map, `boot_a`, stock dtb, partition name. Checks on the PC only.
3. First start: text on the screen, then a return to fastboot by itself. No iOS.
4. Touch, then storage, then the iOS home screen, then Wi-Fi.

## Start time

- Storage: MSDC0 now copies into memory by itself (descriptor DMA, one fixed buffer, still read commands only). On the phone, 256 MB with
  the checksum: 17.9 s by PIO, 5.2 s now. iOS: 694 MB in 15.3 s, 0 errors.
- The bootloader leaves `SUPPORT_64G` (bit 1 of `MSDC_PATCH_BIT2`) off. Without it the controller drops the top of the address, finds no
  descriptor and only reports an empty queue (`MSDC_INT` 0x40). XNU's memory lies above 4 GB, so the driver sets it and checks it.
- A transfer that fails is read again by PIO; after four there are no more tries.
- What is left: between 40 and 100 s almost nothing is read. `lsd` builds the list of apps from nothing at every start, because `/var` is
  empty: 45.6 s of processor time in one thread (home run of 2026-12-30), and SpringBoard waits for it.

## Processor speed

- The bootloader leaves the A55 cores at 1175 MHz, the A75 cores at 1087 MHz, both at 0.8 V. `gust/speed.c` (`speed=1`) goes to Debian's 1800 MHz
  at 1.00625 V and 2000 MHz at 1.0875 V. The framebuffer's own measurement on the phone: 1799 and 1999 MHz.
- As in Linux: voltage first, the cores on the backup clock (MAINPLL, 1092 MHz) through the switches at `mcucfg` 0xa2a0 and 0xa2a4 while their PLL changes.
- The MT6358 moves the memory cells' voltage by itself (registers 0x1b64 and 0x1b6c read 6): core + 0.1 V, at least 0.85 V, at most 1.11875 V. Setting it
  by hand does nothing.
- Heat: the eight sensors as in Linux's `auxadc_thermal.c`; read in Debian through `/dev/mem`, the highest was the same as Linux's to the last digit. From
  70 degrees one level down, from 80 to the bootloader's speed, below 62 up again. No reading, no speed. In 5 minutes of iOS 72 at most, 8 changes.
- First full picture after about 94 s instead of 136.
