#!/bin/sh
# build mshell inside the Alpine chroot (gcc). Usage: sh /root/shell/src/build.sh
cd /root/shell/src && gcc -fdiagnostics-color=never -O2 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -ffast-math -Wall -Wno-unused-function -Wno-misleading-indentation \
  -Wno-unused-variable -Wno-unused-but-set-variable -Wno-format-truncation -I/usr/include/freetype2 -o /root/shell/bin/mshell.new mshell.c \
  -lX11 -lXext -lXft -lXrender -lXcomposite -lXdamage -lXfixes -lXtst -lXcursor -lImlib2 -lm 2>&1 && \
  mv -f /root/shell/bin/mshell.new /root/shell/bin/mshell && echo BUILD-OK
