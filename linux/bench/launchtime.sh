#!/bin/sh
# launchtime.sh "<title>" cmd... : ms from exec to the window with that WM_NAME being mapped (polls xdotool every 10ms)
title="$1"; shift
t0=$(date +%s%N 2>/dev/null); [ ${#t0} -lt 12 ] && t0=$(awk '{print int($1*1e9)}' /proc/uptime)
"$@" >/dev/null 2>&1 &
pid=$!
i=0
while [ $i -lt 1500 ]; do
  if xdotool search --onlyvisible --name "$title" >/dev/null 2>&1; then break; fi
  i=$((i+1)); usleep 10000 2>/dev/null || sleep 0.01
done
t1=$(date +%s%N 2>/dev/null); [ ${#t1} -lt 12 ] && t1=$(awk '{print int($1*1e9)}' /proc/uptime)
echo "$title: $(( (t1 - t0) / 1000000 )) ms to mapped (pid $pid, rss $(awk '/VmRSS/{print $2}' /proc/$pid/status) kB)"
kill $pid 2>/dev/null
