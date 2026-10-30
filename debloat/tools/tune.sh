#!/usr/bin/env bash
# tune.sh [--undo] : settings that make a slow tablet feel faster. No root.
#  - animations at 0.5x (snappier, nothing breaks)
# Old values go to debloat/backups/<device>-tune.txt so --undo can put them back.
. "$(dirname "$0")/common.sh"; need_device
f="$(cd "$(dirname "$0")/.." && pwd)/backups/$(device_id)-tune.txt"; mkdir -p "$(dirname "$f")"
keys="window_animation_scale transition_animation_scale animator_duration_scale"
if [ "$1" = --undo ]; then
  [ -f "$f" ] || die "nothing to undo ($f missing)"
  while read -r k v; do
    if [ "$v" = null ]; then sh_ settings delete global "$k" >/dev/null; else sh_ settings put global "$k" "$v"; fi
  done < "$f"
  echo "restored."; exit 0
fi
[ -f "$f" ] || for k in $keys; do echo "$k $(sh_ settings get global $k)"; done > "$f"
for k in $keys; do sh_ settings put global "$k" 0.5; done
echo "animations now 0.5x."
echo "Optional, by hand: Settings > Developer options > Background process limit > At most 2 processes."
echo "(Frees RAM; apps you leave reload when you come back. Android resets it on reboot.)"
