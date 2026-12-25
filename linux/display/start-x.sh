#!/bin/sh
# Desktop session (run by desk.sh inside the chroot). Latency notes (see docs/PERFORMANCE.md, docs/DISPLAY.md
# and the benchmarks in linux/tune/):
#  - Display path: Xorg fbdev + ShadowFB + Rotate CW with libshadowneon.so preloaded. Mode from /etc/display-mode
#    (DISPLAY_MODE in the environment overrides it):
#      flip   (default) NEON rotation (3.3 ns/px) on a render thread, tear-free double buffering in the two fb
#             pages, vsync-deadline frame scheduling. The X thread never waits for rotation or the panel.
#      thread NEON on a render thread, single buffer: ~10 ms lower latency than flip, but tears.
#      sync   v1: NEON rotation on the X thread, single buffer.
#      stock  plain Xorg (libshadow's per-pixel rotation, 7-8x slower); also the automatic fallback.
#  - Xorg runs at nice -10 (frames no longer stall 16-26 ms behind busy apps), openbox/tshell at -5.
#  - GDK_GL=disable: GTK apps skip the Mesa/LLVM probe (first frame ~800 -> ~520 ms, 25.9 -> 11.5 MB per app).
#  - no fixed sleeps: wait for the X server to answer instead.
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/root XDG_RUNTIME_DIR=/tmp/xdg FRAMEBUFFER=/dev/graphics/fb0
export LANG=C.UTF-8 LC_ALL=C.UTF-8
export GDK_GL=disable
mkdir -p /tmp/xdg /var/log /tmp/.X11-unix /dev/pts /dev/shm /sys
chmod 700 /tmp/xdg
chmod 1777 /dev/shm
mountpoint -q /dev/pts || mount -t devpts devpts /dev/pts
mountpoint -q /dev/shm || mount -t tmpfs -o mode=1777,size=128m tmpfs /dev/shm
mountpoint -q /sys || mount -t sysfs sysfs /sys
# Xorg 1.21.1.26 libfbdevhw requires /sys/class/graphics/fb0/device/subsystem (missing on virtual MDP3 fb0)
if [ ! -L /sys/class/graphics/fb0/device/subsystem ]; then
  mkdir -p /tmp/fb-sys/fb0/device
  ln -sf ../../../../bus/platform /tmp/fb-sys/fb0/device/subsystem
  for f in pan blank name modes bits_per_pixel virtual_size; do
    ln -sf /proc/1/root/sys/devices/virtual/graphics/fb0/$f /tmp/fb-sys/fb0/$f
  done
  mountpoint -q /sys/class/graphics || mount -o bind /tmp/fb-sys /sys/class/graphics
fi
[ -f /etc/hosts ] || echo "127.0.0.1 localhost" > /etc/hosts
mkdir -p /run/udev/data
[ -f /run/udev/data/c13:64 ] || udevadm test /sys/class/input/event0 >/dev/null 2>&1 || true
# (busybox pidof+kill: procps pkill was seen failing to signal the server)
for n in Xorg openbox tint2 st; do p=$(pidof $n) && kill $p; done
i=0; while [ $i -lt 30 ] && pidof Xorg >/dev/null; do usleep 100000; i=$((i+1)); done
p=$(pidof Xorg) && { kill -9 $p; usleep 200000; }
/root/fbpan 0 16 > /tmp/fbmode.out 2>&1
DMODE=${DISPLAY_MODE:-$(cat /etc/display-mode 2>/dev/null)}
case "$DMODE" in flip|thread|sync|stock) ;; *) DMODE=flip ;; esac
NEON=/usr/local/lib/libshadowneon.so
[ -f $NEON ] || DMODE=stock
export DISPLAY=:0
start_xorg() { # $1 = display mode; returns 0 once the server answers
  rm -f /tmp/.X0-lock /tmp/.X11-unix/X0
  PRE=; [ "$1" != stock ] && PRE="LD_PRELOAD=$NEON SHADOW_NEON_MODE=$1"
  setsid nohup nice -n -10 env $PRE /usr/libexec/Xorg :0 -config /etc/X11/xorg.conf -noreset -nolisten tcp -novtswitch -keeptty vt1 -logfile /var/log/Xorg.0.log > /tmp/xorg.out 2>&1 < /dev/null &
  i=0; while [ $i -lt 100 ] && ! xdpyinfo >/dev/null 2>&1; do usleep 100000; i=$((i+1)); done
  xdpyinfo >/dev/null 2>&1
}
if ! start_xorg $DMODE; then
  echo "$(date) Xorg did not answer in display mode $DMODE; falling back to stock" >> /var/log/display-fallback.log
  p=$(pidof Xorg) && { kill -9 $p; usleep 300000; }
  DMODE=stock; start_xorg stock
fi
echo $DMODE > /tmp/display-mode.active
xsetroot -solid '#1d3557'
xinput set-prop touch 'Coordinate Transformation Matrix' 0 1 0 -1 0 1 0 0 1
setxkbmap -rules evdev -model pc105 -layout us >/dev/null 2>&1 || true
# Desktop shell: /etc/shell-mode = mshell (default: macOS-style window manager + compositor + shell in one
# process, started by ui-start.sh) or tshell (previous iPad-style shell on openbox).
SMODE=$(cat /etc/shell-mode 2>/dev/null); [ "$SMODE" = tshell ] || SMODE=mshell
if [ "$SMODE" = tshell ] || [ ! -x /root/shell/bin/mshell ]; then
  setsid nohup nice -n -5 openbox > /tmp/openbox.out 2>&1 < /dev/null &
  # wait until openbox owns the screen (ui-start.sh runs 'openbox --reconfigure')
  i=0; while [ $i -lt 50 ] && ! xprop -root _NET_SUPPORTING_WM_CHECK 2>/dev/null | grep -q 'window id'; do usleep 100000; i=$((i+1)); done
fi
if [ -f /root/ui-start.sh ]; then
  . /root/ui-start.sh
  for p in $(pgrep -f bin/tshell); do renice -n -5 -p $p >/dev/null 2>&1; done
else
  setsid nohup tint2 > /tmp/tint2.out 2>&1 < /dev/null &
  setsid nohup st -f "DejaVu Sans Mono:size=14" -e sh > /tmp/st.out 2>&1 < /dev/null &
fi
# The DSI panel only shows the framebuffer after an explicit commit. In flip mode every frame is a commit (pan);
# "fbpan cur" re-commits whichever page is shown, so it never fights the double buffering.
# Then verify that the page the panel scans out matches X (fbcheck); if it does not, twice, restart the session
# once in the v1 'sync' mode (logged to /var/log/display-fallback.log).
(
  sleep 1; /root/fbpan cur 16 > /tmp/fbpan.out 2>&1; sleep 2; /root/fbpan cur 16 >> /tmp/fbpan.out 2>&1
  if [ "$DMODE" != stock ] && [ -z "$DISPLAY_MODE_FALLBACK" ] && [ -x /usr/local/bin/fbcheck ]; then
    sleep 2
    if ! /usr/local/bin/fbcheck > /tmp/fbcheck.out 2>&1 && sleep 1 && ! /usr/local/bin/fbcheck >> /tmp/fbcheck.out 2>&1; then
      echo "$(date) display check failed in mode $DMODE: $(tail -1 /tmp/fbcheck.out); restarting in sync mode" >> /var/log/display-fallback.log
      DISPLAY_MODE=sync DISPLAY_MODE_FALLBACK=1 setsid /bin/sh /start-x.sh > /tmp/start-x.fallback.out 2>&1 < /dev/null &
    fi
  fi
) > /dev/null 2>&1 &
