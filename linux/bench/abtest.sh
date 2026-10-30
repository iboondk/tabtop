#!/bin/sh
# abtest.sh : A/B-test libshadowneon.so WITHOUT touching the live :0 session.
# Starts a temporary second Xorg (:1) on the same fbdev (no input devices) + a stock-config openbox, runs the
# managed GTK window drag (dragmanaged.sh) with SHADOW_NEON=0 (original libshadow) and =1 (NEON), then kills :1,
# repaints :0 completely (xdamage maps/unmaps a full-screen window) and re-commits the panel with /root/fbpan.
# The panel shows :1 for ~40 s while this runs. Run inside the chroot.
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root XDG_RUNTIME_DIR=/tmp/xdg
cd /root/perf
sed '/Section "InputDevice"/,/EndSection/d; /InputDevice/d' /etc/X11/xorg.conf > /tmp/xorg1.conf
run() { # $1 = SHADOW_NEON value
  rm -f /tmp/.X1-lock /tmp/.X11-unix/X1
  SHADOW_NEON=$1 SHADOW_NEON_LOG=40 LD_PRELOAD=/root/perf/libshadowneon.so \
    /usr/libexec/Xorg :1 -config /tmp/xorg1.conf -noreset -nolisten tcp -novtswitch -keeptty vt1 \
    -logfile /tmp/Xorg.1.log > /tmp/xorg1.$1.out 2>&1 < /dev/null &
  XP=$!
  i=0; while [ $i -lt 50 ] && ! DISPLAY=:1 xdpyinfo >/dev/null 2>&1; do usleep 200000; i=$((i+1)); done
  DISPLAY=:1 xsetroot -solid '#335577'
  DISPLAY=:1 openbox --config-file /etc/xdg/openbox/rc.xml > /tmp/ob1.out 2>&1 & OB=$!
  sleep 1.5
  echo "=== SHADOW_NEON=$1"
  export XPID=$XP OBPID=$OB
  DISPLAY=:1 sh dragmanaged.sh 1000 700 2>&1 | grep -v '^X Error'
  DISPLAY=:1 sh dragmanaged.sh 640 400 2>&1 | grep -v '^X Error'
  kill $OB; kill $XP; wait $XP 2>/dev/null
  grep shadowneon /tmp/xorg1.$1.out | tail -4
}
run 0
run 1
DISPLAY=:0 ./xdamage > /dev/null 2>&1
/root/fbpan 0 16 > /dev/null 2>&1
echo "restored :0 (full repaint + panel commit)"
