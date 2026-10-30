#!/bin/sh
# profscroll.sh [mode] : PC-sample the Xorg main thread and the GTK client during gtkscroll on a temporary :1
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root XDG_RUNTIME_DIR=/tmp/xdg GDK_GL=disable
cd /root/perf
sed '/Section "InputDevice"/,/EndSection/d; /InputDevice/d' /etc/X11/xorg.conf > /tmp/xorg1.conf
rm -f /tmp/.X1-lock /tmp/.X11-unix/X1
SHADOW_NEON_STATS=/tmp/.shadowneon1 SHADOW_NEON_MODE=${1:-flip} LD_PRELOAD=${LIB:-/root/perf/libshadowneon2.so} nice -n -10 \
  /usr/libexec/Xorg :1 -config /tmp/xorg1.conf -noreset -nolisten tcp -novtswitch -keeptty vt1 -logfile /tmp/Xorg.1.log > /tmp/xorg1.p.out 2>&1 < /dev/null &
XP=$!
i=0; while [ $i -lt 50 ] && ! DISPLAY=:1 xdpyinfo >/dev/null 2>&1; do usleep 200000; i=$((i+1)); done
export DISPLAY=:1
xsetroot -solid '#335577'
openbox --config-file /etc/xdg/openbox/rc.xml > /tmp/ob1.out 2>&1 & OB=$!
sleep 1.5
SCROLL_N=600 ./gtkscroll & G=$!
sleep 3
./pcsample $XP 4 1500 > /tmp/xs.txt 2>/dev/null &
./pcsample $G 4 1500 > /tmp/gs.txt 2>/dev/null
wait $G
kill $OB; kill $XP; wait $XP 2>/dev/null
echo "--- Xorg main thread"; python3 pcresolve.py /tmp/xs.txt | head -28
echo "--- GTK client"; python3 pcresolve.py /tmp/gs.txt | head -22
DISPLAY=:0 ./xdamage > /dev/null 2>&1; /root/fbpan cur 16 > /dev/null 2>&1; DISPLAY=:0 ./xdamage > /dev/null 2>&1
