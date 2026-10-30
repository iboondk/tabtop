#!/bin/bash
# shot.sh OUT.png : grab /dev/graphics/fb0 (RGB565, 800x1280 portrait; X rotates CW) -> landscape PNG
python3 - "$1" <<'PY'
import os, sys, subprocess, numpy as np
from PIL import Image
adb = [os.environ.get("ADB","adb")] + (["-s", os.environ["ANDROID_SERIAL"]] if os.environ.get("ANDROID_SERIAL") else [])
# double-buffered display (shadowneon flip mode): read the page being scanned out (sysfs pan = "x,y")
pan = subprocess.run(adb + ["shell", "cat /sys/class/graphics/fb0/pan"], capture_output=True, text=True).stdout.strip()
try: off = int(pan.split(",")[1]) * 1600
except Exception: off = 0
raw = subprocess.run(adb + ["exec-out", "dd if=/dev/graphics/fb0 bs=4096 count=1000 2>/dev/null"], capture_output=True).stdout
a = np.frombuffer(raw[off:off + 800 * 1280 * 2], dtype="<u2").reshape(1280, 800)
r = ((a >> 11) & 31) * 255 // 31; g = ((a >> 5) & 63) * 255 // 63; b = (a & 31) * 255 // 31
Image.fromarray(np.stack([r, g, b], -1).astype(np.uint8)).rotate(90, expand=True).save(sys.argv[1])
PY
