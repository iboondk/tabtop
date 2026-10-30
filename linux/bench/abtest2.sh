#!/bin/sh
# abtest2.sh [lib] [modes...] : A/B the shadowneon modes (sync = v1, thread, flip) on a temporary second Xorg (:1)
# on the same fbdev, without touching the live :0 session. Per mode: frametime (request -> scanout latency),
# a managed GTK window drag through openbox (dragm) with Xorg main-thread vs render-thread CPU, and the shim log.
# Afterwards :0 is fully repainted and the panel re-committed. Run inside the chroot.
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root XDG_RUNTIME_DIR=/tmp/xdg GDK_GL=disable HOLD=40
cd /root/perf
LIB=${1:-/root/perf/libshadowneon2.so}; shift
MODES=${*:-sync thread flip}
sed '/Section "InputDevice"/,/EndSection/d; /InputDevice/d' /etc/X11/xorg.conf > /tmp/xorg1.conf
export SHADOW_NEON_STATS=/tmp/.shadowneon1
tasks() { for t in /proc/$1/task/*; do set -- $(cut -d' ' -f14,15 $t/stat); echo "$(basename $t) $(( $1 + $2 ))"; done; }
for M in $MODES; do
  rm -f /tmp/.X1-lock /tmp/.X11-unix/X1
  MM=$M; DL=1; SN=1; [ $M = flipnd ] && MM=flip DL=0; [ $M = stock ] && SN=0
  SHADOW_NEON=$SN SHADOW_NEON_DEADLINE=$DL SHADOW_NEON_MODE=$MM SHADOW_NEON_LOG=60 LD_PRELOAD="$LIB $XPRE" nice -n -10 \
    /usr/libexec/Xorg :1 -config /tmp/xorg1.conf -noreset -nolisten tcp -novtswitch -keeptty vt1 \
    -logfile /tmp/Xorg.1.log > /tmp/xorg1.$M.out 2>&1 < /dev/null &
  XP=$!
  i=0; while [ $i -lt 50 ] && ! DISPLAY=:1 xdpyinfo >/dev/null 2>&1; do usleep 200000; i=$((i+1)); done
  export DISPLAY=:1
  xsetroot -solid '#335577'; usleep 300000
  echo "=== mode $M"
  ./frametime 16
  openbox --config-file /etc/xdg/openbox/rc.xml > /tmp/ob1.out 2>&1 & OB=$!
  sleep 1.5
  ./gtkhold >/dev/null 2>&1 & B=$!; sleep 1.5
  ./gtkhold >/dev/null 2>&1 & T=$!; sleep 1.5
  win=$(xdotool search --pid $T --name gtkhello | tail -1)
  xdotool windowstate --remove MAXIMIZED_VERT --remove MAXIMIZED_HORZ $win 2>/dev/null; sleep 0.3
  xdotool windowsize $win 1000 700; sleep 0.5
  tasks $XP > /tmp/t.a; f0=$(od -An -tu8 -j16 -N8 /tmp/.shadowneon1 | tr -d ' ')
  ./dragm $win 120
  tasks $XP > /tmp/t.b; f1=$(od -An -tu8 -j16 -N8 /tmp/.shadowneon1 | tr -d ' ')
  echo "  frames presented during the 120 moves: $((f1 - f0))"
  awk 'NR==FNR{a[$1]=$2;next}{d=($2-a[$1])*10; if(d>0) printf "  Xorg task %s: %d ms CPU\n",$1,d}' /tmp/t.a /tmp/t.b
  kill $B $T 2>/dev/null; sleep 0.5
  tasks $XP > /tmp/t.a; f0=$(od -An -tu8 -j16 -N8 /tmp/.shadowneon1 | tr -d ' ')
  ./gtkscroll 2>/dev/null
  tasks $XP > /tmp/t.b; f1=$(od -An -tu8 -j16 -N8 /tmp/.shadowneon1 | tr -d ' ')
  echo "  frames presented during the scroll (incl. window map): $((f1 - f0))"
  awk 'NR==FNR{a[$1]=$2;next}{d=($2-a[$1])*10; if(d>0) printf "  Xorg task %s: %d ms CPU\n",$1,d}' /tmp/t.a /tmp/t.b
  echo "  Xorg $(grep VmRSS /proc/$XP/status)"
  kill $OB; sleep 0.3; kill $XP; wait $XP 2>/dev/null
  grep shadowneon /tmp/xorg1.$M.out | grep -v '^$' | tail -6 | sed 's/^/  log: /'
done
DISPLAY=:0 ./xdamage > /dev/null 2>&1
/root/fbpan cur 16 > /dev/null 2>&1
DISPLAY=:0 ./xdamage > /dev/null 2>&1
echo "restored :0 (full repaint + panel commit)"
