#!/bin/sh
# perfdrag.sh X1 Y1 X2 Y2 STEPS STEP_MS : real-touch drag + CPU/frame accounting (device, chroot)
export PATH=/usr/sbin:/usr/bin:/sbin:/bin DISPLAY=:0
cpu() { awk '{print $14+$15}' /proc/$1/stat; }
X=$(pidof Xorg); M=$(pidof mshell)
x0=$(cpu $X); m0=$(cpu $M); s0=$(/usr/local/bin/snstat)
/root/shell/bin/mshell ctl stats; sleep 0.2; p0=$(head -1 /tmp/mshell.stats)
t0=$(awk "{print \$1}" /proc/uptime)
/root/shell/tools/tinject drag $1 $2 $3 $4 $5 $6
t1=$(awk "{print \$1}" /proc/uptime)
sleep 0.3
x1=$(cpu $X); m1=$(cpu $M); s1=$(/usr/local/bin/snstat)
/root/shell/bin/mshell ctl stats; sleep 0.2; p1=$(head -1 /tmp/mshell.stats)
echo "wall $(awk "BEGIN{print ($t1-$t0)*1000}") ms; Xorg cpu $(( (x1 - x0) * 10 )) ms; mshell cpu $(( (m1 - m0) * 10 )) ms"
echo "snstat before: $s0"; echo "snstat after:  $s1"
echo "mshell before: $p0"; echo "mshell after:  $p1"
