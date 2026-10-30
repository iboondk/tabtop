#!/usr/bin/env python3
"""Build the TabTop boot image from two images you already have.

    python3 -I make-boot.py STOCK_BOOT.img TWRP_RECOVERY.img OUT.img

- kernel, command line and load addresses come from your tablet's own stock boot.img (its kernel matches the
  Wi-Fi, audio and GPU modules on /system, which the desktop reuses);
- the ramdisk is TWRP's (it already mounts everything, runs adbd and has busybox), with two files added and
  its recovery service swapped for the desktop launcher:
    sbin/desk.sh  mounts /data, /system, /persist, /firmware and starts X inside /data/alpine
    sbin/hw.sh    brings up CPU/IO tuning, modem helpers, Wi-Fi, audio, NTP and Bluetooth in the background

Test it from RAM first (nothing is written to the tablet):  fastboot boot OUT.img
"""
import gzip, hashlib, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bootlib

DESK_SERVICE = b"""on boot

service desk /sbin/busybox sh /sbin/desk.sh
    seclabel u:r:recovery:s0
    oneshot
"""


def main(stock, twrp, out):
    s = bootlib.parse_boot(stock)
    t = bootlib.parse_boot(twrp)
    ents = bootlib.cpio_read(gzip.decompress(t["ramdisk"]))
    names = {e["name"]: e for e in ents}
    if "sbin/busybox" not in names:
        sys.exit("this recovery image has no sbin/busybox; use a TWRP build")
    names["init.recovery.service.rc"]["data"] = DESK_SERVICE
    for f in ("desk.sh", "hw.sh"):
        data = open(os.path.join(HERE, f), "rb").read()
        if "sbin/" + f in names:
            names["sbin/" + f]["data"] = data
        else:
            ents.append(dict(name="sbin/" + f, mode=0o100750, uid=0, gid=0, mtime=0, rmaj=0, rmin=0, data=data))
    b = dict(s)
    b["ramdisk"] = gzip.compress(bootlib.cpio_write(ents), 9, mtime=0)
    bootlib.make_boot(b, out)
    c = bootlib.parse_boot(out)
    assert c["kernel"] == s["kernel"] and c["cmdline"] == s["cmdline"]
    print(out, os.path.getsize(out), "bytes, sha256", hashlib.sha256(open(out, "rb").read()).hexdigest())
    print("test it from RAM:  fastboot boot", out)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
