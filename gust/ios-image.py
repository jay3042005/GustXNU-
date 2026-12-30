#!/usr/bin/env python3
"""A small root disk with programs of iOS 16.5: ios-image.py PORT OUT [launchd]. PORT is the Merlinx tree after its
ios165/fetch.sh. With "launchd" Apple's launchd and the first services: process 1 is then the port's stage0, which goes on
with the second disk (md1, the port's userland/root.apfs).

Apple's files: the image stays private.
"""
import os, pathlib, shutil, subprocess, sys
port, out = map(pathlib.Path, sys.argv[1:3])
launchd = sys.argv[3:] == ["launchd"]
here, src = pathlib.Path(__file__).parent / "out", port / "ios165"
root = out.with_suffix(".dir")
shutil.rmtree(root, ignore_errors=True)

def take(a, b):
    if not a.exists() and not a.is_symlink(): return print("not there:", a)
    b.parent.mkdir(parents=True, exist_ok=True)
    if a.is_symlink(): b.symlink_to(os.readlink(a))
    elif a.is_dir(): shutil.copytree(a, b, symlinks=True, copy_function=os.link)
    else: os.link(a, b)

for d in ("dev", "private/var/tmp", "private/tmp", "private/etc", "System/Library/CoreServices"): (root / d).mkdir(parents=True)
for link in ("var", "tmp", "etc"): (root / link).symlink_to("private/" + link)
for d in ("bin", "usr/bin", "usr/sbin", "usr/lib/system"):
    if (src / "rootfs" / d).is_dir(): take(src / "rootfs" / d, root / d)
for f in ("sbin/mount", "usr/lib/dyld", "System/Library/CoreServices/SystemVersion.plist"): take(src / "rootfs" / f, root / f)
os_ = root / "System/Cryptexes/OS"
for f in ("usr/lib", "System/Library/CoreServices"):
    if (src / "cryptex" / f).exists(): take(src / "cryptex" / f, os_ / f)
for f in sorted((src / "20F66__iPhone10,3_6").iterdir()):
    if f.suffix != ".symbols": take(f, os_ / "System/Library/Caches/com.apple.dyld" / f.name)
if launchd:
    take(src / "rootfs/sbin/launchd", root / "sbin/launchd.ios")
    for f in ("xpcproxy", "logd", "logd_helper", "diagnosticd"): take(src / "rootfs/usr/libexec" / f, root / "usr/libexec" / f)
    for f in (src / "rootfs/System/Library/xpc").iterdir():
        if not f.name.startswith("launchd.plist"): take(f, root / "System/Library/xpc" / f.name)     # all of iOS's jobs
    (root / "private/etc").rmdir()
    take(src / "rootfs/private/etc", root / "private/etc")
    (root / "System/Library/LaunchDaemons").symlink_to("/redwood/LaunchDaemons")
    for d in ("redwood", "System/Volumes/iOS"): (root / d).mkdir(parents=True)
shutil.copy(port / "userland/obj/stage0" if launchd else here / "run", root / "sbin/launchd")
(root / "sbin/launchd").chmod(0o755)
shutil.copy(here / "version", root / "bin/version")
(root / "bin/version").chmod(0o755)
subprocess.run([sys.executable, port / "tools/apfs/mkapfs.py", "-z", "-o", out, f"System={root}"], check=True)
shutil.rmtree(root)
print(out, out.stat().st_size >> 20, "MB")
