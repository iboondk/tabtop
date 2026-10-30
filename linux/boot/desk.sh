#!/sbin/busybox sh
# Linux desktop launcher (runs as an init service inside the recovery-style ramdisk)
export PATH=/sbin:/system/bin
exec > /tmp/desk.log 2>&1
set -x
R=/data/alpine
B=/dev/block/bootdevice/by-name
mkdir -p /data /system /persist /firmware
mount -t ext4 -o rw,nosuid,nodev,noatime $B/userdata /data
mount -t ext4 -o ro,noatime $B/system /system
mount -t ext4 -o ro,nosuid,nodev $B/persist /persist
mount -t vfat -o ro,nosuid,nodev,shortname=lower $B/modem /firmware
echo 89 > /sys/class/leds/lcd-backlight/brightness
mkdir -p $R/dev $R/proc $R/sys $R/tmp
mount -o bind /dev $R/dev
mount -t proc proc $R/proc
mkdir -p $R/dev/pts; mount -t devpts devpts $R/dev/pts
mkdir -p $R/lib/modules-stock
mount -o bind /system/lib/modules $R/lib/modules-stock
[ -x $R/start-x.sh ] || exit 0
/sbin/busybox sh /sbin/hw.sh &
chroot $R /bin/sh /start-x.sh
