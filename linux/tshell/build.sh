#!/bin/sh
# build tshell inside the Alpine chroot (gcc; tcc miscompiles float code on this armv7 setup)
cd /root/ui/src && gcc -O2 -mfpu=neon-vfpv4 -mfloat-abi=hard -ffast-math -w -I/usr/include/freetype2 \
  -o /root/ui/bin/tshell.new tshell.c -lX11 -lXext -lXft -lXrender -lImlib2 -lm && mv -f /root/ui/bin/tshell.new /root/ui/bin/tshell && echo BUILD-OK
