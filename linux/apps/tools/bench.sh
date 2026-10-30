#!/bin/bash
# bench.sh id [args] : launch app with TK_BENCH, wait, screenshot, print first-frame/RSS, close it
T=$(cd "$(dirname "$0")" && pwd); S=${SCREENS:-$T/../screens}
id=$1; shift
$T/dev.sh sh "pkill -f /opt/apps/; sleep 0.5"
$T/dev.sh run "TK_BENCH=1 /opt/apps/$id/run $*"
sleep ${WAIT:-4}
$T/shot.sh $S/$id${SUFFIX}.png
$T/dev.sh sh "grep -h '\[' /tmp/dev-run.log | tr '\n' ' '; echo"
