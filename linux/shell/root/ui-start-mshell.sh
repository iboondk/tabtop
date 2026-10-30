# Sourced by /root/ui-start.sh (from /start-x.sh) when /etc/shell-mode is "mshell" (the default).
# macOS-style desktop: mshell is the window manager, compositor and shell in one process.
M=/root/shell
mkdir -p /root/.config/gtk-3.0 /root/.icons/default /root/.themes
# copy themes/cursors only when they changed (no work on a normal boot)
if [ -d $M/gtk-theme/MacGlass ] && [ $M/gtk-theme/MacGlass/gtk-3.0/gtk.css -nt /root/.themes/MacGlass/gtk-3.0/gtk.css ]; then
  rm -rf /root/.themes/MacGlass; cp -r $M/gtk-theme/MacGlass /root/.themes/MacGlass
fi
[ $M/config/gtk3-settings.ini -nt /root/.config/gtk-3.0/settings.ini ] && cp $M/config/gtk3-settings.ini /root/.config/gtk-3.0/settings.ini
if [ $M/assets/cursors/MacArrow/index.theme -nt /root/.icons/MacArrow/index.theme ]; then
  rm -rf /root/.icons/MacArrow; cp -r $M/assets/cursors/MacArrow /root/.icons/MacArrow
fi
printf '[Icon Theme]\nInherits=MacArrow\n' > /root/.icons/default/index.theme
export XCURSOR_THEME=MacArrow XCURSOR_SIZE=24
xrdb -merge $M/config/Xresources 2>/dev/null
[ -f /root/ui/apps.json ] || cp /root/ui/apps.starter.json /root/ui/apps.json
fc-list | grep -q InterVariable || fc-cache -f >/dev/null 2>&1
# no other window manager / shell may run
for n in openbox tint2 st svkbd-mobile-intl; do p=$(pidof $n) && kill $p; done
for p in $(pgrep -f bin/tshell); do kill $p; done 2>/dev/null
setsid nohup nice -n -8 $M/bin/mshell-run > /dev/null 2>&1 < /dev/null &
