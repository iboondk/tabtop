#!/bin/bash
# deploy.sh id... : package rust app binaries into /data/alpine/opt/apps/<id>/ on the tablet
# Each folder: <id> (binary), run (launcher), README, src/ (sources for reference)
set -e
B=$(cd "$(dirname "$0")/.." && pwd)
T=$B/rs/target/armv7-unknown-linux-musleabihf/release
A="${ADB:-adb}"
S=$(mktemp -d)
for id in "$@"; do
  mkdir -p $S/$id/src
  if [ -f "$T/$id" ]; then cp $T/$id $S/$id/$id; chmod 755 $S/$id/$id; fi
  if [ -f $B/rs/apps/$id/run ]; then cp $B/rs/apps/$id/run $S/$id/run; else
    printf '#!/bin/sh\n# launcher used by the dock / launcher (apps.json exec)\nexec /opt/apps/%s/%s "$@"\n' $id $id > $S/$id/run; fi
  chmod 755 $S/$id/run
  [ -f $B/rs/apps/$id/menus.json ] && cp $B/rs/apps/$id/menus.json $S/$id/menus.json
  [ -f $B/rs/apps/$id/README ] && cp $B/rs/apps/$id/README $S/$id/README
  cp $B/rs/apps/$id/*.html $S/$id/ 2>/dev/null || true
  cp -R $B/rs/apps/$id/src $B/rs/apps/$id/ui $S/$id/src/ 2>/dev/null || true
done
chmod 755 $S; (cd $S && COPYFILE_DISABLE=1 tar --uid 0 --gid 0 -cf ../deploy.tar .)
$A push $S/../deploy.tar /data/deploy.tar >/dev/null
$A shell 'mkdir -p /data/alpine/opt/apps && cd /data/alpine/opt/apps && tar xf /data/deploy.tar && rm /data/deploy.tar'
rm -rf $S $S/../deploy.tar
echo "deployed: $*"
