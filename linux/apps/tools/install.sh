#!/bin/bash
# install.sh pkg... : resolve via fetch.py, then push each .apk and extract with busybox tar on device
# (fetch.py's combined tar dropped files in testing, so extract the apks individually)
set -e
B=$(cd "$(dirname "$0")/../.." && pwd)
A="${ADB:-adb}"
T=$(mktemp -d)
python3 -I $B/alpine/fetch.py $T/x.tar "$@" | tail -1
mkdir -p $T/apks
while read n; do [ -n "$n" ] && cp $B/alpine/apk-cache/$n-[0-9]*.apk $T/apks/ 2>/dev/null || true; done < $T/x.tar.pkgs
# exact-match versions only (avoid cp glob picking foo-bar-1.0 for foo)
ls $T/apks | wc -l
(cd $T/apks && tar cf ../apks.tar .)
$A push $T/apks.tar /data/apks.tar >/dev/null
$A shell 'mkdir -p /data/apkx && cd /data/apkx && tar xf /data/apks.tar && for f in *.apk; do tar xzf $f -C /data/alpine 2>/dev/null; done; rm -rf /data/apkx /data/apks.tar /data/alpine/.SIGN* /data/alpine/.PKGINFO /data/alpine/.pre-* /data/alpine/.post-* /data/alpine/.trigger 2>/dev/null; echo installed'
rm -rf $T
