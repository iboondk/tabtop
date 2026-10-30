#!/bin/sh
# (device, chroot) restart mshell on $DISPLAY; MSHELL_PROF passes through
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root XCURSOR_PATH=/root/shell/assets/cursors XCURSOR_THEME=MacArrow GDK_GL=disable
p=$(pidof mshell) && kill $p; for a in $(pidof settings files texteditor notes calculator calendar clock photos preview music activity power screenshot st netsurf-gtk3); do kill $a; done 2>/dev/null; sleep 0.6
: > /tmp/mshell.log
setsid /root/shell/bin/mshell "$@" > /tmp/mshell.out 2>&1 < /dev/null &
i=0; while [ $i -lt 100 ] && ! grep -q "mshell up" /tmp/mshell.log; do usleep 100000; i=$((i+1)); done
grep "mshell up" /tmp/mshell.log
