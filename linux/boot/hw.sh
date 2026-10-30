#!/sbin/busybox sh
# Hardware bring-up (runs in background after the desktop starts)
export PATH=/sbin:/system/bin
exec > /tmp/hw.log 2>&1
set -x
R=/data/alpine
E="env -i PATH=/system/bin LD_LIBRARY_PATH=/system/lib:/system/vendor/lib"
# ===== BEGIN metal tuning (tuning agent; benchmarks in linux/tune/) =====
# Runs first (a few sysfs writes, ~ms) so it is in place before X starts; the rest of the sequence is unchanged.
(
  T=/tmp/tune.log; echo "tune start $(cat /proc/uptime)" > $T
  # CPU: all 4 Cortex-A7 cores online, performance governor (1.267 GHz). This was already the live state
  # but nothing set it explicitly. msm_thermal (incl. core_control) stays ENABLED as the safety net.
  for c in 0 1 2 3; do
    D=/sys/devices/system/cpu/cpu$c
    [ -f $D/online ] && [ "$(cat $D/online)" = 0 ] && echo 1 > $D/online
    echo performance > $D/cpufreq/scaling_governor 2>/dev/null
  done
  # DDR bandwidth vote: floor at max (cpubw follows cpufreq and already sits at 4066).
  for d in /sys/class/devfreq/qcom,cpubw.*; do [ -f $d/max_freq ] && cat $d/max_freq > $d/min_freq; done
  # eMMC: ROW (read-over-write) scheduler. Measured cold reads of the GTK library set while 400 MB is written:
  # cfq 1.4-2.4 s, deadline/noop 2.3-2.8 s, row 0.17 s (no writer: all ~0.17 s). read_ahead 128 kept (512 was slower).
  Q=/sys/block/mmcblk0/queue
  grep -q row $Q/scheduler && echo row > $Q/scheduler
  echo 128 > $Q/read_ahead_kb
  echo "cpus $(cat /sys/devices/system/cpu/online) gov $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor)" >> $T
  echo "io $(cat $Q/scheduler) ra $(cat $Q/read_ahead_kb)" >> $T
  for z in 4 5 6 7 8; do echo "tsens$z $(cat /sys/class/thermal/thermal_zone$z/temp)" >> $T; done
) 
# ===== END metal tuning =====
echo -n /system/etc/firmware > /sys/module/firmware_class/parameters/path
# modem / wcnss helper daemons from the stock system partition
for d in wcnss_service rmt_storage qseecomd; do
    setsid $E /system/bin/$d > /tmp/$d.log 2>&1 < /dev/null &
done
echo 1 > /sys/kernel/boot_adsp/boot
# wait for wcnss firmware calibration before loading the Wi-Fi driver
i=0; while [ $i -lt 40 ]; do dmesg | grep -q WCNSS_CBC_COMPLETE_IND && break; i=$((i+1)); sleep 1; done
i=0; while [ $i -lt 6 ] && [ ! -d /sys/class/net/wlan0 ]; do
    insmod /system/lib/modules/pronto/pronto_wlan.ko; i=$((i+1)); sleep 3
done
# audio routing defaults (speaker)
i=0; while [ $i -lt 40 ] && ! grep -q msm8909 /proc/asound/cards 2>/dev/null; do i=$((i+1)); sleep 1; done
chroot $R /bin/sh /root/speaker-on.sh
# Wi-Fi: wpa_supplicant (wext) + dhcp, restart-on-drop loop
if [ -d /sys/class/net/wlan0 ]; then
    chroot $R /bin/sh -c 'export PATH=/usr/sbin:/usr/bin:/sbin:/bin; mkdir -p /var/run/wpa_supplicant; ifconfig wlan0 up; \
        setsid wpa_supplicant -B -i wlan0 -D wext -c /etc/wpa_supplicant/wpa_supplicant.conf; \
        sleep 8; udhcpc -i wlan0 -b -s /usr/share/udhcpc/default.script'
fi
# set the clock (the RTC is not kept) once the network is up
( i=0; while [ $i -lt 20 ]; do
    chroot $R /bin/sh -c 'export PATH=/usr/sbin:/usr/bin:/sbin:/bin; busybox ntpd -n -q -p pool.ntp.org -p time.google.com' && break
    i=$((i+1)); sleep 5; done ) &
# Bluetooth daemon (userspace BTstack over smd channels)
sh /data/alpine/root/bt/bt-boot.sh &
