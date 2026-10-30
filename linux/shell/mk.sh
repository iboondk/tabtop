#!/bin/sh
# push sources to the tablet and build there
A="${ADB:-adb}"
$A push "$(dirname "$0")/src/." /data/alpine/root/shell/src/ >/dev/null || exit 1
$A shell 'chroot /data/alpine /bin/sh -c "export PATH=/usr/sbin:/usr/bin:/sbin:/bin; sh /root/shell/src/build.sh"' 2>&1 | grep -E "error|warning|BUILD" | head -${1:-60}
