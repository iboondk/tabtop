#!/usr/bin/env bash
# install-desktop.sh : copy the TabTop desktop from this repo to /data/alpine on the tablet and build it there.
# The tablet must be booted into TWRP or the TabTop image (adb shell as root, /data mounted), with the
# Alpine root filesystem already in /data/alpine (docs/INSTALL.md step 3). Safe to re-run: it only writes
# inside /data/alpine.
set -e
L=$(cd "$(dirname "$0")" && pwd)
ADB=${ADB:-adb}
R=/data/alpine
sh_() { $ADB shell "$@" | tr -d '\r'; }
ch() { sh_ "chroot $R /bin/sh -c 'export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root; $1'"; }
push() { $ADB push "$1" "$2" >/dev/null; }

case "$($ADB get-state 2>/dev/null)" in device|recovery) ;; *) echo "no device over adb"; exit 1 ;; esac
sh_ "[ -x $R/bin/busybox ] && echo ok" | grep -q ok || { echo "$R has no Alpine rootfs yet (docs/INSTALL.md step 3)"; exit 1; }
ch "command -v gcc" | grep -q gcc || { echo "gcc missing in $R: install linux/alpine/desktop.pkgs first"; exit 1; }
sh_ "mkdir -p $R/root/src $R/root/ui/hooks $R/root/shell/src $R/root/shell/assets $R/root/shell/bin $R/root/shell/config $R/root/bt $R/usr/local/lib $R/usr/local/bin $R/etc/X11 $R/etc/wpa_supplicant $R/dev $R/proc $R/sys $R/tmp"
# the chroot needs /dev and /proc for gcc and for the shell scripts below (desk.sh does the same at boot)
sh_ "mountpoint -q $R/dev || mount -o bind /dev $R/dev; mountpoint -q $R/proc || mount -t proc proc $R/proc"

echo "== display path"
push "$L/display/start-x.sh" $R/start-x.sh
push "$L/display/xorg.conf" $R/etc/X11/xorg.conf
for f in fbpan.c shadowneon.c fbcheck.c snstat.c; do push "$L/display/$f" $R/root/src/$f; done
sh_ "chmod +x $R/start-x.sh && [ -f $R/etc/display-mode ] || echo flip > $R/etc/display-mode"
sh_ '[ -f '"$R"'/etc/passwd ] || printf "root:x:0:0:root:/root:/bin/sh\nnobody:x:65534:65534:nobody:/:/sbin/nologin\n" > '"$R"'/etc/passwd
[ -f '"$R"'/etc/group ] || printf "root:x:0:root\ntty:x:5:\ninput:x:1004:root\nnobody:x:65534:\n" > '"$R"'/etc/group
[ -f '"$R"'/etc/shells ] || printf "/bin/sh\n/bin/ash\n" > '"$R"'/etc/shells
[ -f '"$R"'/etc/profile ] || printf "export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin\nexport HOME=/root\nexport LANG=C.UTF-8\nexport PS1=\"\\\\w # \"\n" > '"$R"'/etc/profile
[ -f '"$R"'/etc/alpine-release ] || echo 3.24 > '"$R"'/etc/alpine-release'
ch 'command -v gdk-pixbuf-query-loaders >/dev/null 2>&1 && gdk-pixbuf-query-loaders --update-cache >/dev/null 2>&1 || true
command -v update-mime-database >/dev/null 2>&1 && [ -d /usr/share/mime ] && update-mime-database /usr/share/mime >/dev/null 2>&1 || true
command -v glib-compile-schemas >/dev/null 2>&1 && [ -d /usr/share/glib-2.0/schemas ] && glib-compile-schemas /usr/share/glib-2.0/schemas >/dev/null 2>&1 || true'
ch 'cd /root/src && gcc -O2 -o /root/fbpan fbpan.c && gcc -O2 -o /usr/local/bin/fbcheck fbcheck.c -lX11 && gcc -O2 -o /usr/local/bin/snstat snstat.c && gcc -O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -shared -fPIC -o /usr/local/lib/libshadowneon.so shadowneon.c $(pkg-config --cflags xorg-server pixman-1) $(pkg-config --libs pixman-1) -lm -ldl -lpthread && echo display-ok'

echo "== shell (mshell) and UI state"
push "$L/ui/." $R/root/ui/
push "$L/hooks/." $R/root/ui/hooks/
push "$L/shell/src/." $R/root/shell/src/
push "$L/shell/assets/." $R/root/shell/assets/
push "$L/shell/root/bin/." $R/root/shell/bin/
push "$L/shell/root/config/." $R/root/shell/config/
push "$L/shell/root/ui-start.sh" $R/root/ui-start.sh
push "$L/shell/root/ui-start-mshell.sh" $R/root/shell/ui-start-mshell.sh
ch 'chmod +x /root/shell/bin/* /root/ui/bin/* /root/ui/hooks/* 2>/dev/null; sh /root/shell/src/build.sh'

echo "== audio route"
push "$L/boot/speaker-on.sh" $R/root/speaker-on.sh

echo "== Bluetooth (needs BTstack: git clone --depth 1 https://github.com/bluekitchen/btstack linux/bluetooth/btstack)"
if [ -d "$L/bluetooth/btstack/src" ]; then
  push "$L/bluetooth/btd/." $R/root/bt/
  for d in src platform/posix platform/embedded 3rd-party/bluedroid 3rd-party/micro-ecc 3rd-party/yxml 3rd-party/md5; do
    sh_ "mkdir -p $R/root/btstack/$d"; push "$L/bluetooth/btstack/$d/." $R/root/btstack/$d/
  done
  ch 'cd /root/bt && BTSTACK_ROOT=/root/btstack sh build.sh && gcc -O2 -o btctl-client btctl-client.c && chmod +x btctl bt-boot.sh'
else echo "   skipped: linux/bluetooth/btstack not cloned"; fi

echo
echo "Done. Wi-Fi: put your network in $R/etc/wpa_supplicant/wpa_supplicant.conf (docs/INSTALL.md step 4)."
echo "Apps: build and deploy them with linux/apps (README there). Then boot: docs/INSTALL.md step 5."
