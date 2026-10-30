#!/usr/bin/env python3
"""Merge our apps into /root/ui/apps.json on the tablet and install missing icons.
Entries owned by the shell (e.g. keyboard) are kept; our ids are replaced. Existing icons are not overwritten."""
import json, subprocess, sys, os
ADB = [os.environ.get("ADB","adb")] + (["-s", os.environ["ANDROID_SERIAL"]] if os.environ.get("ANDROID_SERIAL") else [])
ICONS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "icons")
OURS = [
    ("files", "Finder", "System"), ("settings", "System Settings", "System"), ("terminal", "Terminal", "System"),
    ("browser", "Browser", "Internet"), ("texteditor", "TextEdit", "Productivity"), ("notes", "Notes", "Productivity"),
    ("calendar", "Calendar", "Productivity"), ("calculator", "Calculator", "Utilities"), ("clock", "Clock", "Utilities"),
    ("photos", "Photos", "Media"), ("preview", "Preview", "Media"), ("music", "Music", "Media"),
    ("activity", "Activity Monitor", "Utilities"), ("screenshot", "Screenshot", "Utilities"), ("power", "Power", "System"),
]
icon_src = {"preview": "docviewer"}  # icon file names from make_icons.py
present = set(sys.argv[1:])  # ids actually deployed (default: all)
cur = json.loads(subprocess.run(ADB + ["shell", "cat /data/alpine/root/ui/apps.json"], capture_output=True, text=True).stdout or "[]")
have_icons = subprocess.run(ADB + ["shell", "ls /data/alpine/root/ui/icons"], capture_output=True, text=True).stdout.split()
ours = {i for i, _, _ in OURS if not present or i in present}
out = [e for e in cur if e.get("id") not in ours]
for i, name, cat in OURS:
    if i not in ours:
        continue
    out.append({"id": i, "name": name, "icon": f"/root/ui/icons/{i}.png", "exec": f"/opt/apps/{i}/run", "category": cat})
    src = os.path.join(ICONS, icon_src.get(i, i) + ".png")
    if f"{i}.png" not in have_icons and os.path.exists(src):
        subprocess.run(ADB + ["push", src, f"/data/alpine/root/ui/icons/{i}.png"], stdout=subprocess.DEVNULL)
tmp = "/tmp/apps.json"
open(tmp, "w").write("[\n" + ",\n".join("  " + json.dumps(e, ensure_ascii=False) for e in out) + "\n]\n")
subprocess.run(ADB + ["push", tmp, "/data/alpine/root/ui/apps.json"], stdout=subprocess.DEVNULL)
print("apps.json:", [e["id"] for e in out])
