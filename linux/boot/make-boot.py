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

CHARGER_STOCK_RC = b"""
on charger
    write /sys/fs/selinux/enforce 0
    start set_permissive
    write /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor powersave
    class_start charger

on property:sys.boot_from_charger_mode=1
    class_stop charger
    trigger late-init

service charger /charger
    class charger
    group system graphics
    seclabel u:r:healthd:s0
"""

CHARGER_FALLBACK_RC = b"""
on charger
    write /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor powersave
    write /sys/class/leds/lcd-backlight/brightness 0
"""


def main(stock, twrp, out):
    s = bootlib.parse_boot(stock)
    t = bootlib.parse_boot(twrp)
    s_ents = bootlib.cpio_read(gzip.decompress(s["ramdisk"]))
    s_names = {e["name"]: e for e in s_ents}
    ents = bootlib.cpio_read(gzip.decompress(t["ramdisk"]))
    names = {e["name"]: e for e in ents}
    if "sbin/busybox" not in names:
        sys.exit("this recovery image has no sbin/busybox; use a TWRP build")
    # Reuse the stock statically-linked healthd charger + battery PNGs if present
    # so powering off on USB shows the charging screen and sleeps the backlight
    # instead of hanging on the bootloader splash logo.
    stk_hd = s_names.get("sbin/healthd")
    chg_imgs = [e for e in s_ents if e["name"] == "res/images/charger" or e["name"].startswith("res/images/charger/")]
    if stk_hd and b"/system/bin/linker" not in stk_hd["data"] and chg_imgs:
        names["init.recovery.service.rc"]["data"] = DESK_SERVICE + CHARGER_STOCK_RC
        chg_bin = dict(name="sbin/stock-charger", mode=0o100750, uid=0, gid=0, mtime=0, rmaj=0, rmin=0, data=stk_hd["data"])
        if "sbin/stock-charger" in names:
            names["sbin/stock-charger"]["data"] = stk_hd["data"]
        else:
            ents.append(chg_bin)
        if "charger" in names:
            names["charger"]["data"] = b"/sbin/stock-charger"
        else:
            ents.append(dict(name="charger", mode=0o120777, uid=0, gid=0, mtime=0, rmaj=0, rmin=0, data=b"/sbin/stock-charger"))
        for img in chg_imgs:
            if img["name"] in names:
                names[img["name"]]["data"] = img["data"]
            else:
                e = dict(img)
                e["mtime"] = 0
                ents.append(e)
                names[e["name"]] = e
        charger_mode = f"stock healthd ({len(chg_imgs) - 1} images)"
    else:
        names["init.recovery.service.rc"]["data"] = DESK_SERVICE + CHARGER_FALLBACK_RC
        charger_mode = "backlight-off fallback"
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
    print("offline charger:", charger_mode)
    print("test it from RAM:  fastboot boot", out)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
