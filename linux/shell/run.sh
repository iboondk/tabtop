#!/bin/sh
# run a command inside the chroot on the tablet: run.sh 'cmd'
exec ${ADB:-adb} shell "chroot /data/alpine /bin/sh -c 'export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root DISPLAY=\${DISPLAY:-:1}; $1'"
