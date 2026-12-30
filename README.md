# GustXNU

Work towards starting Apple's open source kernel, XNU, on the Xiaomi POCO C65 (`gust`, MediaTek MT6768).

**iOS 16.5 starts to its home screen on this phone, on Apple's open source kernel, and touch works. It is slow, nothing is saved, and there is nothing to install.** First runs, all on 2026-12-30: [XNU alone](xnu-phone.log), [a program of ours](first-phone.log), [programs of iOS](ios-phone.log), [eight cores for 75 s](cores-phone.log), [launchd](launchd-phone.log), [the whole system image from the storage](storage-phone.log).

| Step | State |
|---|---|
| Memory map and display handover, read from the phone's own boot logs | done |
| Display probe: finds the live framebuffer and draws a line of text | seen on the phone, 2026-12-30 |
| Hook that runs the probe and then starts Linux as usual | works on the phone, 2026-12-30 |
| Reading the record the hook leaves in memory | done, values in the notes |
| XNU `8796.121.2` (iOS 16.5) built, with a loader for this phone | starts in QEMU, stops at the missing root disk |
| XNU's boot text on the phone | works, 2026-12-30: 0.65 s to the missing root disk, then back to Linux by itself |
| A first program on top of it | works on the phone, 2026-12-30: 15 s, then back to Linux by itself |
| Command-line programs of iOS 16.5 | **work on the phone**, 2026-12-30: 6 of 6, with Apple's shared library, from a 967 MB disk in memory |
| All eight cores, and longer than the watchdog's 30 s | works on the phone, 2026-12-30: 75 s, then back to Linux by itself |
| Apple's `launchd` with `logd`, `notifyd`, `cfprefsd`, `distnoted` | **works on the phone**, 2026-12-30: 45 s, then back to Linux by itself |
| The 2.5 GB system image, read from the phone's storage | **works on the phone**, 2026-12-30: 120 s. Read only, a file beside Linux, no new partition |
| The home screen of iOS 16.5, drawn by the processor | **seen on the phone**, 2026-12-30: 5 minutes, then back to Linux by itself. First full picture after about 94 s |
| Touch and the power button | **work on the phone**, 2026-12-30 |
| Graphics chip, saving data, Wi-Fi, sound | not yet |

<img src="first-qemu.png" width="300" alt="XNU's boot text, here in the emulator, then the first program counting seconds">

## Files

| File | Purpose |
|---|---|
| [`NOTES.md`](NOTES.md) | What is known about the phone, the other ports on this chip, and the rules for testing |
| [`gust/display.c`](gust/display.c) | The probe. Draws only if panel, memory reservation and display registers all match |
| [`gust/hook.S`](gust/hook.S), [`gust/hook.c`](gust/hook.c) | Runs the probe before Linux and leaves a record in memory |
| [`gust/xnu.py`](gust/xnu.py), [`gust/xnu.c`](gust/xnu.c) | Prepares XNU on the PC; puts it into memory, starts it and saves its log on the phone |
| [`gust/first.c`](gust/first.c) | The first program: process 1, prints a greeting and counts seconds |
| [`gust/cores.c`](gust/cores.c), [`gust/cores-test.py`](gust/cores-test.py) | Load on one to eight cores, and a long run |
| [`gust/run.c`](gust/run.c), [`gust/version.c`](gust/version.c) | Run programs of iOS 16.5 one after the other; ask Apple's libraries for the version |
| [`gust/ios-image.py`](gust/ios-image.py), [`gust/ios-test.py`](gust/ios-test.py) | Make their root disk from your own download; start it in the emulator |
| [`gust/load-disk.c`](gust/load-disk.c), [`gust/disk-test.py`](gust/disk-test.py) | On the phone: put that disk into memory for the loader; test of the whole way |
| [`gust/emmc.c`](gust/emmc.c), [`gust/emmc-read.h`](gust/emmc-read.h), [`gust/emmc-test.c`](gust/emmc-test.c) | The root disk from the eMMC, without any way to write; its test |
| [`gust/disk-map.py`](gust/disk-map.py) | Tells XNU where that file lies |
| [`gust/touch.c`](gust/touch.c), [`gust/touch-read.h`](gust/touch-read.h), [`gust/touch-test.c`](gust/touch-test.c) | The touch screen; its test against a chip made of code |
| [`gust/speed.c`](gust/speed.c), [`gust/speed-set.h`](gust/speed-set.h), [`gust/speed-test.c`](gust/speed-test.c) | The processors at full speed, less when hot; its test |
| [`gust/rc.jobs.home`](gust/rc.jobs.home) | What the home screen's test runs: shows which program waits for which |
| [`gust/pack.py`](gust/pack.py) | Puts the hook, and XNU, into a boot image that already works |
| [`gust/replay.c`](gust/replay.c), [`gust/system-test.py`](gust/system-test.py) | Tests, without a phone |

## Build

On Linux or WSL with `gcc-aarch64-linux-gnu`, `qemu-user-static` and `qemu-system-arm`:

```sh
git clone https://github.com/Yousef13710/IOS-for-Merlinx upstream/IOS-for-Merlinx    # for its font
LIBFDT=/path/to/linux/scripts/dtc/libfdt LIVE_DTB=/path/to/fdt bash gust/build.sh
```

The kernel, with `clang lld llvm m4 autoconf automake flex bison libncurses-dev uuid-dev`, [Theos' toolchain](https://github.com/L1ghtmann/llvm-project/releases) in `~/theos/toolchain` and [`iPhoneOS16.5.sdk`](https://github.com/theos/sdks) in `~/theos/sdks`. Do not run that project's installer, it is for another phone:

```sh
cd upstream/IOS-for-Merlinx && xnu/apply.sh && patch -d xnu-src/xnu-8796.121.2 -p1 < ../../gust/xnu.patch && cp ../../gust/emmc.c xnu-src/xnu-8796.121.2/bsd/dev/redwood_emmc.c && cp ../../gust/{emmc,touch}-read.h xnu-src/xnu-8796.121.2/bsd/dev/ && cp ../../gust/touch.c xnu-src/xnu-8796.121.2/bsd/dev/redwood_nvt.c && cp ../../gust/speed.c xnu-src/xnu-8796.121.2/bsd/dev/redwood_speed.c && cp ../../gust/speed-set.h xnu-src/xnu-8796.121.2/bsd/dev/ && xnu-deps/setup.sh && ./xnu-build.sh -j$(nproc) -k
```

`XNU_KERNEL=…/mach.development.bcm2837` in front of `gust/build.sh` then tests the whole way: asked for, XNU, reset, Linux.

`LIVE_DTB` is `/sys/firmware/fdt` of a running `gust`. It is not included, because it belongs to one phone. The notes also mention local logs and the kernel tree of [GustLinux](https://github.com/jay3042005/GustLinux); the logs are not public either.

## Not here

No Apple software, no iOS files, no vendor firmware and no boot images. Not affiliated with Apple, Xiaomi or MediaTek.
