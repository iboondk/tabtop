#!/system/bin/sh
# bt-boot.sh - start Bluetooth (btd/BTstack over WCNSS SMD) from the recovery-side init (/sbin/hw.sh).
# Prereq: WCNSS is up (wcnss_service running + pronto_wlan.ko loaded), i.e. run after the Wi-Fi block.
# Usage: sh /data/alpine/root/bt/bt-boot.sh &
i=0; while [ $i -lt 30 ] && ! [ -c /dev/smd3 -a -c /dev/smd2 ]; do i=$((i+1)); sleep 1; done
[ -c /data/alpine/dev/smd3 ] || { echo "bt-boot: /dev not visible in chroot" >&2; exit 1; }
chroot /data/alpine /root/bt/btctl start
