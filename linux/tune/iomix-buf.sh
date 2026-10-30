#!/system/bin/sh
# iomix-buf.sh (buffered writer): cold read of the GTK library set + small files WHILE a background writer streams 300 MB to /data
# (worst case: app start during a download/package install). Per scheduler. Restores settings.
R=/data/alpine; Q=/sys/block/mmcblk0/queue; C="chroot $R /usr/bin/env PATH=/usr/sbin:/usr/bin:/sbin:/bin /bin/sh -c"
old_s=$(sed 's/.*\[\(.*\)\].*/\1/' $Q/scheduler)
for s in ${SCHEDS:-cfq deadline row noop}; do
  echo $s > $Q/scheduler; B=""; S=""
  for k in 1 2 3; do
    sync; echo 3 > /proc/sys/vm/drop_caches
    $C "dd if=/dev/zero of=/root/tune/wfile bs=1048576 count=500 conv=fsync 2>/dev/null" & W=$!
    sleep 4
    B="$B $($C '/root/tune/rdall /tmp/io.big 2>/dev/null')"; S="$S $($C '/root/tune/rdall /tmp/io.small 2>/dev/null')"
    wait $W; rm -f $R/root/tune/wfile
  done
  echo "$s  big(ms):$B  small(ms):$S"
done
echo $old_s > $Q/scheduler; echo "restored $(cat $Q/scheduler)"
