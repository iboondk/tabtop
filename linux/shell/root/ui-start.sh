#!/bin/sh
# Sourced from /start-x.sh after Xorg + openbox are up (DISPLAY/PATH/HOME exported).
# TabletOS "Glass" shell: tshell (home screen, status bar, dock, control center,
# app library, lock screen) + TabletGlass openbox/GTK themes + TabletDot cursor.
SMODE=$(cat /etc/shell-mode 2>/dev/null); [ "$SMODE" = tshell ] || SMODE=mshell
if [ "$SMODE" = mshell ] && [ -x /root/shell/bin/mshell ]; then . /root/shell/ui-start-mshell.sh; return 0 2>/dev/null || exit 0; fi
U=/root/ui
mkdir -p /root/.config/openbox /root/.config/gtk-3.0 /root/.themes /root/.icons/default
# openbox + GTK theme (same theme dir holds openbox-3/ and gtk-3.0/)
rm -rf /root/.themes/TabletGlass
cp -r $U/theme/TabletGlass /root/.themes/TabletGlass
cp -r $U/gtk-theme/TabletGlass/gtk-3.0 $U/gtk-theme/TabletGlass/index.theme /root/.themes/TabletGlass/
cp $U/rc.xml /root/.config/openbox/rc.xml
# GTK settings: install ours unless someone already customised the theme name
grep -q '^gtk-theme-name=TabletGlass' /root/.config/gtk-3.0/settings.ini 2>/dev/null || cp $U/config/gtk3-settings.ini /root/.config/gtk-3.0/settings.ini
# cursor
rm -rf /root/.icons/TabletDot; cp -r $U/cursors/TabletDot /root/.icons/TabletDot
printf '[Icon Theme]\nInherits=TabletDot\n' > /root/.icons/default/index.theme
export XCURSOR_THEME=TabletDot XCURSOR_SIZE=24
xrdb -merge $U/config/Xresources 2>/dev/null
xsetroot -cursor_name left_ptr 2>/dev/null
[ -f $U/apps.json ] || cp $U/apps.starter.json $U/apps.json
fc-list | grep -q InterVariable || fc-cache -f >/dev/null 2>&1
openbox --reconfigure
# replace the bootstrap panels/terminal started by start-x.sh
pkill -x tint2; pkill -x st; pkill -f bin/tshell-run; pkill -f bin/tshell
setsid nohup $U/bin/tshell-run > /dev/null 2>&1 < /dev/null &
