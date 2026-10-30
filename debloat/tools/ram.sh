#!/usr/bin/env bash
# ram.sh : how much RAM the tablet uses right now, and the 15 biggest processes.
# Run it after the tablet has sat idle on the home screen for a minute. Compare before/after debloating.
. "$(dirname "$0")/common.sh"; need_device
sh_ cat /proc/meminfo | awk '
  /^MemTotal:/ {t=$2} /^MemFree:/ {f=$2} /^MemAvailable:/ {a=$2} /^Buffers:/ {b=$2} /^Cached:/ {c=$2}
  END { if (!a) a = f + b + c; u = t - a
        printf "model   %s\n", "'"$(sh_ getprop ro.product.model)"'"
        printf "total   %6d MB\nused    %6d MB  (%d%%)\navail   %6d MB\n", t/1024, u/1024, 100*u/t, a/1024 }'
echo; echo "biggest processes (PSS):"
sh_ dumpsys meminfo 2>/dev/null | sed -n '/Total PSS by process/,/^$/p' | sed -n '2,16p'
