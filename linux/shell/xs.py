#!/usr/bin/env python3
"""xwd screenshot of an X display on the tablet. usage: xs.py out.png [display]"""
import os
import sys, subprocess, struct, numpy as np
from PIL import Image
d = sys.argv[2] if len(sys.argv) > 2 else ":1"
adb = [os.environ.get("ADB","adb")] + (["-s", os.environ["ANDROID_SERIAL"]] if os.environ.get("ANDROID_SERIAL") else [])
raw = subprocess.run(adb + ["exec-out", "chroot /data/alpine /bin/sh -c 'PATH=/usr/bin:/bin DISPLAY=%s xwd -root -silent'" % d], capture_output=True).stdout
hs = struct.unpack(">I", raw[:4])[0]
h = struct.unpack(">25I", raw[:100])
w, ht, bpl, ncolors, bo = h[4], h[5], h[12], h[19], h[7]
off = hs + ncolors * 12
a = np.frombuffer(raw[off:off + bpl * ht], dtype="<u2" if bo == 0 else ">u2").reshape(ht, bpl // 2)[:, :w]
r = ((a >> 11) & 31) * 255 // 31; g = ((a >> 5) & 63) * 255 // 63; b = (a & 31) * 255 // 31
Image.fromarray(np.stack([r, g, b], -1).astype(np.uint8)).save(sys.argv[1])
