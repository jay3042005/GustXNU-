# GustXNU

Work towards starting Apple's open source kernel, XNU, on the Xiaomi POCO C65 (`gust`, MediaTek MT6768).

**XNU does not start on this phone yet, and there is nothing to install.** So far there is one diagnostic. It has run on the phone once.

| Step | State |
|---|---|
| Memory map and display handover, read from the phone's own boot logs | done |
| Display probe: finds the live framebuffer and draws a line of text | seen on the phone, 2026-12-30 |
| Hook that runs the probe and then starts Linux as usual | works on the phone, 2026-12-30 |
| Reading the record the hook leaves in memory | done, values in the notes |
| XNU built for this phone | not yet |

## Files

| File | Purpose |
|---|---|
| [`NOTES.md`](NOTES.md) | What is known about the phone, the other ports on this chip, and the rules for testing |
| [`gust/display.c`](gust/display.c) | The probe. Draws only if panel, memory reservation and display registers all match |
| [`gust/hook.S`](gust/hook.S), [`gust/hook.c`](gust/hook.c) | Runs the probe before Linux and leaves a record in memory |
| [`gust/pack.py`](gust/pack.py) | Puts the hook into a boot image that already works |
| [`gust/replay.c`](gust/replay.c), [`gust/system-test.py`](gust/system-test.py) | Tests, without a phone |

## Build

On Linux or WSL with `gcc-aarch64-linux-gnu`, `qemu-user-static` and `qemu-system-arm`:

```sh
git clone https://github.com/Yousef13710/IOS-for-Merlinx upstream/IOS-for-Merlinx    # for its font
LIBFDT=/path/to/linux/scripts/dtc/libfdt LIVE_DTB=/path/to/fdt bash gust/build.sh
```

`LIVE_DTB` is `/sys/firmware/fdt` of a running `gust`. It is not included, because it belongs to one phone. The notes also mention local logs and the kernel tree of [GustLinux](https://github.com/jay3042005/GustLinux); the logs are not public either.

## Not here

No Apple software, no iOS files, no vendor firmware and no boot images. Not affiliated with Apple, Xiaomi or MediaTek.
