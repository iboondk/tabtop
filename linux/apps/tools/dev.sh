#!/bin/bash
# dev.sh run "<cmd>"   : start a GUI command detached inside the chroot (DISPLAY=:0), log in /tmp/dev-run.log
# dev.sh sh  "<cmd>"   : run shell commands inside the chroot (pushed as a script: no quoting issues)
A="${ADB:-adb}"
F=$(mktemp)
echo 'export PATH=/usr/sbin:/usr/bin:/sbin:/bin DISPLAY=:0 HOME=/root' > $F
case "$1" in
  run) printf 'nohup setsid sh -c %q </dev/null >/tmp/dev-run.log 2>&1 &\nsleep 1\n' "$2" >> $F ;;
  sh)  printf '%s\n' "$2" >> $F ;;
esac
$A push $F /data/alpine/tmp/devcmd.sh >/dev/null 2>&1
rm -f $F
$A shell 'chroot /data/alpine /bin/sh /tmp/devcmd.sh'
