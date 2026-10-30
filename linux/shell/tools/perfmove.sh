#!/bin/sh
# perfmove.sh : place the front window at a known spot (1000x700 incl. title bar) and drag it by its title bar
# with real touch events, 100 steps x 16 ms; prints CPU and frame accounting.
export PATH=/usr/sbin:/usr/bin:/sbin:/bin DISPLAY=:0
/root/shell/bin/mshell ctl geom 140 82 1000 668; sleep 1
sh /root/shell/tools/perfdrag.sh 640 66 ${1:-440} ${2:-166} 100 16
/root/shell/bin/mshell ctl geom 140 82 1000 668
