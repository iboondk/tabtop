#!/usr/bin/env bash
# disable.sh LIST : disable every package in LIST for the user (pm disable-user). No root, nothing uninstalled.
# First records which packages were already disabled, so restore.sh undoes exactly what this run changed.
. "$(dirname "$0")/common.sh"; need_device
[ -f "$1" ] || die "usage: disable.sh LIST   (see debloat/lists/)"
base="$(cd "$(dirname "$0")/.." && pwd)/backups"
dir="$base/$(device_id)-$(date +%Y%m%d-%H%M%S)-$$"; mkdir -p "$dir"   # one folder per run, so each run can be undone
sh_ pm list packages -d | sed 's/^package://' | sort > "$dir/already-disabled.txt"
sh_ pm list packages    | sed 's/^package://' | sort > "$dir/installed.txt"
: > "$dir/disabled-by-tabtop.txt"
ok=0; skip=0
for p in $(read_list "$1"); do
  if ! grep -qx "$p" "$dir/installed.txt"; then skip=$((skip+1)); continue; fi
  if grep -qx "$p" "$dir/already-disabled.txt"; then continue; fi
  if sh_ pm disable-user --user 0 "$p" | grep -q 'new state: disabled'; then
    echo "$p" >> "$dir/disabled-by-tabtop.txt"; ok=$((ok+1)); echo "disabled  $p"
  else echo "FAILED    $p (some system apps refuse; that's fine)"; fi
done
echo; echo "$ok disabled, $skip not installed on this tablet. Undo with:  debloat/tools/restore.sh "$dir""
