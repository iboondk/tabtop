#!/system/bin/sh
# iotest.sh (runs on the Android/ramdisk side as root; /sys is not mounted inside the chroot):
# cold-page-cache read time of (a) the GTK app library set and (b) ~300 small theme/icon/python files,
# under each I/O scheduler and read_ahead setting. Restores the original settings at the end.
R=/data/alpine; Q=/sys/block/mmcblk0/queue
C="chroot $R /usr/bin/env PATH=/usr/sbin:/usr/bin:/sbin:/bin /bin/sh -c"
$C 'export PATH=/usr/bin:/bin; ldd /root/perf/gtkhello 2>/dev/null | awk "/=>/{print \$3}" > /tmp/io.big
find /usr/share/icons /usr/lib/python3*/encodings /usr/share/themes -type f 2>/dev/null | head -1500 > /tmp/io.small'
t() { sync; echo 3 > /proc/sys/vm/drop_caches; $C "/root/tune/rdall $1 2>/dev/null"; }
old_s=$(sed 's/.*\[\(.*\)\].*/\1/' $Q/scheduler); old_r=$(cat $Q/read_ahead_kb)
for s in ${SCHEDS:-cfq deadline noop row}; do for r in ${RAS:-128 512}; do
  echo $s > $Q/scheduler; echo $r > $Q/read_ahead_kb
  B=""; S=""; for k in 1 2 3 4 5; do B="$B $(t /tmp/io.big)"; S="$S $(t /tmp/io.small)"; done
  echo "$(cat $Q/scheduler) ra=$(cat $Q/read_ahead_kb) big(ms):$B  small(ms):$S"
done; done
echo $old_s > $Q/scheduler; echo $old_r > $Q/read_ahead_kb
echo "restored: $(cat $Q/scheduler) ra=$(cat $Q/read_ahead_kb)"
