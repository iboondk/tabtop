#!/usr/bin/env bash
# restore.sh BACKUP_DIR : re-enable every package that disable.sh turned off in that run.
# restore.sh --all      : re-enable every disabled package on the tablet.
. "$(dirname "$0")/common.sh"; need_device
if [ "$1" = --all ]; then pkgs=$(sh_ pm list packages -d | sed 's/^package://')
else [ -f "$1/disabled-by-tabtop.txt" ] || die "usage: restore.sh debloat/backups/<run>  |  restore.sh --all"
     pkgs=$(cat "$1/disabled-by-tabtop.txt"); fi
for p in $pkgs; do sh_ pm enable "$p" >/dev/null && echo "enabled  $p"; done
echo "done. A reboot puts every service back exactly as before."
