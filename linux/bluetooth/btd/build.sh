#!/bin/sh
# build btd without make (sources list mirrors Makefile). Run from btd/ inside chroot.
set -e
B=${BTSTACK_ROOT:-../btstack}
SRC=$(sed -n 's/^SRC_[A-Z]* = //p;s/^  \([a-z].*\)/\1/p' Makefile | tr -d '\\' | tr ' ' '\n' | grep '\.c$')
CFLAGS="-O2 -g -Wall -I. -I$B/src -I$B/src/classic -I$B/platform/posix -I$B/platform/embedded -I$B/3rd-party/bluedroid/encoder/include -I$B/3rd-party/bluedroid/decoder/include -I$B/3rd-party/micro-ecc -I$B/3rd-party/yxml -I$B/3rd-party/md5"
mkdir -p obj
OBJS=""
for f in btd.c hci_transport_smd.c $SRC; do
  p=""
  for d in . $B/src $B/src/classic $B/platform/posix $B/3rd-party/bluedroid/encoder/srce $B/3rd-party/bluedroid/decoder/srce; do
    [ -f "$d/$f" ] && { p="$d/$f"; break; }
  done
  [ -n "$p" ] || { echo "missing $f"; exit 1; }
  o=obj/${f%.c}.o
  OBJS="$OBJS $o"
  if [ ! -f "$o" ] || [ "$p" -nt "$o" ] || [ btstack_config.h -nt "$o" ]; then
    echo "CC $f"; gcc $CFLAGS -c "$p" -o "$o"
  fi
done
gcc -o btd $OBJS -lm
echo "built btd"
