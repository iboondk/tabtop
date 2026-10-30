#!/bin/sh
# livetest.sh : display-path measurements on the LIVE :0 desktop (run inside the chroot, desktop unlocked).
# 1) frametime: request -> scanout latency for fills of 4 sizes
# 2) managed 1000x700 GTK window dragged 120x at 60 Hz through openbox (dragm)
# 3) 1000x700 GTK text view scrolled 180 frames (gtkscroll)
# For 2) and 3): frames presented, average rotate and damage->scanout from the shim stats page, CPU per Xorg thread.
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root DISPLAY=:0 GDK_GL=disable HOLD=40
cd /root/perf
X=$(pidof Xorg)
tasks() { for t in /proc/$X/task/*; do set -- $(cut -d' ' -f14,15 $t/stat); echo "$(basename $t) $(( $1 + $2 ))"; done; }
report() { # $1 label, uses /tmp/s.a /tmp/s.b /tmp/t.a /tmp/t.b
  awk -v l="$1" 'NR==1{f=$2;px=$4;r=$5;la=$6} NR==2{n=$2-f; if(n>0) printf "  %s: %d frames, rotate %.2f ms/frame (%.0f px), damage->scanout %.2f ms avg\n", l, n, ($5-r)/n, ($4-px)/n, ($6-la)/n}' /tmp/s.a /tmp/s.b
  awk 'NR==FNR{a[$1]=$2;next}{d=($2-a[$1])*10; if(d>0) printf "  Xorg task %s (%s): %d ms CPU\n",$1,($1==x?"main":"input/render"),d}' x=$X /tmp/t.a /tmp/t.b
}
echo "== frametime"; ./frametime 16
./gtkhold >/dev/null 2>&1 & B=$!; sleep 1.5
./gtkhold >/dev/null 2>&1 & T=$!; sleep 1.5
win=$(xdotool search --pid $T --name gtkhello | tail -1)
xdotool windowstate --remove MAXIMIZED_VERT --remove MAXIMIZED_HORZ $win 2>/dev/null; sleep 0.3
xdotool windowsize $win 1000 700; sleep 0.5
echo "== drag 1000x700 window, 120 moves"
tasks > /tmp/t.a; ./snstat > /tmp/s.a
./dragm $win 120
tasks > /tmp/t.b; ./snstat > /tmp/s.b
report drag
kill $B $T 2>/dev/null; sleep 0.5
echo "== scroll 1000x700 text view, 180 frames"
SCROLL_N=180 ./gtkscroll 2>/dev/null > /tmp/scroll.out & G=$!
sleep 2.4; tasks > /tmp/t.a; ./snstat > /tmp/s.a
wait $G; tasks > /tmp/t.b; ./snstat > /tmp/s.b
cat /tmp/scroll.out
report "scroll (+window close)"
/usr/local/bin/fbcheck
