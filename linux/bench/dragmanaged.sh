#!/bin/sh
# dragmanaged.sh [w h] : realistic window drag through openbox. Opens two GTK windows (gtkhold), moves the top
# one 120 times at a 60 Hz cadence from one persistent X client (dragm; openbox handles the ConfigureRequest
# like a real drag), then reports CPU consumed per process. Run inside the chroot with DISPLAY=:0.
W=${1:-1000}; H=${2:-700}
cd /root/perf
export GDK_GL=disable HOLD=30
./gtkhold >/dev/null 2>&1 & B=$!
sleep 1.5
./gtkhold >/dev/null 2>&1 & T=$!
sleep 1.5
win=$(xdotool search --pid $T --name gtkhello | tail -1)
# the current openbox rc.xml maximizes normal windows (iPad style): undo that so the window can move
xdotool windowstate --remove MAXIMIZED_VERT --remove MAXIMIZED_HORZ $win 2>/dev/null; sleep 0.3
xdotool windowsize $win $W $H; sleep 0.5
echo "  geometry: $(xdotool getwindowgeometry $win | tr -s '\n ' ' ')"
jif() { set -- $(cut -d' ' -f14,15 /proc/$1/stat); echo $(( $1 + $2 )); }
X=${XPID:-$(pidof Xorg)}; O=${OBPID:-$(pidof openbox)}
x0=$(jif $X); o0=$(jif $O); b0=$(jif $B); t0=$(jif $T)
./dragm $win 120
echo "  CPU during drag: Xorg $(( ($(jif $X) - x0) * 10 )) ms, openbox $(( ($(jif $O) - o0) * 10 )) ms, exposed GTK $(( ($(jif $B) - b0) * 10 )) ms, moved GTK $(( ($(jif $T) - t0) * 10 )) ms"
kill $B $T 2>/dev/null
