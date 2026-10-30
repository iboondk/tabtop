#!/bin/sh
# toggle the on-screen keyboard (svkbd), styled like the iPadOS keyboard via X resources
# (svkbd.* set by ui-start.sh), docked above the home indicator.
if pkill -x svkbd-mobile-intl; then exit 0; fi
export SVKBD_HEIGHTFACTOR=${SVKBD_HEIGHTFACTOR:-14}
svkbd-mobile-intl -d -g 1280x320+0+462 -fn "Inter Variable:weight=medium:pixelsize=22" >/dev/null 2>&1 &
