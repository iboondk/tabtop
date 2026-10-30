#!/bin/sh
# glxtest.sh : Xorg :1 startup time + RSS with and without the GLX extension (libglx -> libgallium/LLVM).
# Temporary second server on the same fbdev; repaints :0 afterwards. Run inside the chroot.
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root
cd /root/perf
sed '/Section "InputDevice"/,/EndSection/d; /InputDevice/d' /etc/X11/xorg.conf > /tmp/xorg1.conf
cp /tmp/xorg1.conf /tmp/xorg1noglx.conf
printf 'Section "Extensions"\n    Option "GLX" "Disable"\nEndSection\nSection "Module"\n    Disable "glx"\nEndSection\n' >> /tmp/xorg1noglx.conf
for c in xorg1 xorg1noglx; do
  sync; echo 3 > /proc/sys/vm/drop_caches 2>/dev/null
  rm -f /tmp/.X1-lock /tmp/.X11-unix/X1
  t0=$(cut -d' ' -f1 /proc/uptime)
  /usr/libexec/Xorg :1 -config /tmp/$c.conf -noreset -nolisten tcp -novtswitch -keeptty vt1 -logfile /tmp/Xorg.1.log > /dev/null 2>&1 < /dev/null &
  XP=$!
  i=0; while [ $i -lt 200 ] && ! DISPLAY=:1 xdpyinfo >/dev/null 2>&1; do usleep 50000; i=$((i+1)); done
  t1=$(cut -d' ' -f1 /proc/uptime)
  sleep 1
  echo "$c: cold-cache start to first client $(echo "$t1 - $t0" | bc) s, Xorg RSS $(awk '/VmRSS/{print $2}' /proc/$XP/status) kB, GLX ext: $(DISPLAY=:1 xdpyinfo | grep -c GLX)"
  kill $XP; wait $XP 2>/dev/null
done
DISPLAY=:0 ./xdamage > /dev/null 2>&1
/root/fbpan 0 16 > /dev/null 2>&1
