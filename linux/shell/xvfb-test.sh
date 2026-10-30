#!/bin/sh
# on device (chroot): start Xvfb :1 + mshell for development
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root DISPLAY=:1 GDK_GL=disable XCURSOR_PATH=/root/shell/assets/cursors XCURSOR_THEME=MacArrow
pidof Xvfb >/dev/null || { setsid Xvfb :1 -screen 0 1280x800x16 -nolisten tcp > /tmp/xvfb.log 2>&1 < /dev/null & sleep 1.5; }
pkill -f "bin/mshell" ; sleep 0.3
: > /tmp/mshell.log
setsid /root/shell/bin/mshell > /tmp/mshell.out 2>&1 < /dev/null &
sleep 2; cat /tmp/mshell.out /tmp/mshell.log
