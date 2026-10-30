#!/usr/bin/env bash
# scan.sh [OUT] : write every enabled package with a guess at what it is, for you (or your coding assistant)
# to turn into a debloat list. Nothing on the tablet is changed.
#   KEEP  core Android: never disable          ASK  could be something you use
#   BLOAT matches a known bloat pattern
. "$(dirname "$0")/common.sh"; need_device
OUT=${1:-scan-$(device_id).txt}
keep='^(android|com\.android\.(systemui|phone|settings|providers\..*|shell|packageinstaller|inputmethod\..*|launcher3?|server\..*|externalstorage|defcontainer|keychain|location\.fused|bluetooth|nfc|wallpaper.*|documentsui|mtp|proxyhandler|certinstaller|vpndialogs|sharedstoragebackup|statementservice|pacprocessor|webview)|com\.google\.android\.(gms|gsf|webview|packageinstaller|ext\..*|inputmethod\..*)|com\.qualcomm\.(location|timeservice|qcrilmsgtunnel)|com\.qti\..*)$'
bloat='(facebook|instagram|netflix|amazon|booking|spotify|tiktok|linkedin|skype|office|microsoft|candy|king\.|gameloft|ebay|wps|uc(web|browser)|opera|kingsoft|cleanmaster|cheetah|duapps|analytics|feedback|tips|demo|retaildemo|userexperience|ota\.?(client|update)?$|bugreport|crashreport|appstore|news|weather|magazine|videos|music|books|games|plus$|talk$|tachyon|youtube|photos|docs$|drive|maps|chrome$|duo|hangouts|apps\.(plus|books|magazines|docs|photos|tachyon|youtube.*)|play\.games|lenovo\.(leos|ue|feedback|tips|ota|club|anyshare|safecenter|powersetting)|shareit|syncit|anyshare)'
sh_ pm list packages -e | sed 's/^package://' | sort | while read -r p; do
  if echo "$p" | grep -Eq "$keep"; then tag=KEEP
  elif echo "$p" | grep -Eiq "$bloat"; then tag=BLOAT
  else tag=ASK; fi
  printf '%-6s %s\n' "$tag" "$p"
done > "$OUT"
echo "wrote $OUT: $(grep -c '^BLOAT' "$OUT") likely bloat, $(grep -c '^ASK' "$OUT") to ask about, $(grep -c '^KEEP' "$OUT") core."
echo "Make a list:  grep ^BLOAT $OUT | awk '{print \$2}' > my-tablet.txt   (then read it, and remove anything you use)"
