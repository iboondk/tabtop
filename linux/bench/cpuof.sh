#!/bin/sh
# cpuof.sh <seconds|-> cmd... : CPU jiffies (utime+stime, 100Hz) consumed by key processes while cmd runs (or for N seconds)
procs="Xorg tshell openbox settings st"
snap() { for n in $procs; do for p in $(pidof $n); do set -- $(cut -d' ' -f14,15 /proc/$p/stat); echo "$n $p $(( $1 + $2 ))"; done; done; }
snap > /tmp/cpu.a; t0=$(cut -d' ' -f1 /proc/uptime)
if [ "$1" = "-" ]; then shift; "$@"; else sleep "$1"; fi
snap > /tmp/cpu.b; t1=$(cut -d' ' -f1 /proc/uptime)
echo "window: $(echo "$t1 - $t0" | bc) s"
awk 'NR==FNR{a[$2]=$3;next}{printf "  %-8s pid %-6s %6d ms CPU\n",$1,$2,($3-a[$2])*10}' /tmp/cpu.a /tmp/cpu.b
