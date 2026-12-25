# Lenovo Yoga Tab 3 10 Wi-Fi (YT3-X50F)

1 GB Wi-Fi-only variant of the reference [YT3-X50M](../lenovo-yt3-x50m/). Verified on real hardware with both RAM boot (`fastboot boot`) and standalone flash (`fastboot flash boot`).

| | |
|---|---|
| SoC | Qualcomm MSM8909 (Snapdragon 212), 4× Cortex-A7 at 1.27 GHz, ARMv7 |
| GPU / display | Adreno 304 (unused) · MDP3 · 10.1" 800×1280 portrait panel (`qcom,mdss_dsi_auootm1287a_800p_video`, AUO OTM1287A), 16 bpp RGB565, `800×2560` virtual, 60 Hz |
| RAM / storage | **1 GB** (`894 MiB` `MemTotal`) · 16 GB eMMC (`F822MB`, 11.2 GiB `/data`) |
| Touch | `hideep-ts` on `/dev/input/event0` |
| Wireless | WCN3620 (`pronto_wlan.ko`): Wi-Fi b/g/n, Bluetooth 4.1 over SMD |
| Audio | `msm8909-skue-snd-card` |
| Camera | Rotating 8 MP (`ov8865_q8v18a`, `3264×2448`) |
| Stock | Android 6.0.1, kernel `3.10.49-g-00152-ge0912db-dirty` |
| Bootloader | unlocks with `fastboot oem unlock-go` · fastboot: Volume Up + Power |

## Status (TabTop Linux desktop)

| Part | Status | Notes |
|---|---|---|
| Display, landscape | ✅ | Xorg fbdev, `Rotate CW`, NEON `flip` mode (~4.0 ns/px, 0 fallbacks) |
| Touch | ✅ | `hideep-ts` via `libinput`, matrix `0 1 0 -1 0 1 0 0 1` |
| Brightness | ✅ | `/sys/class/leds/lcd-backlight/brightness` (boots at 89/255) |
| Wi-Fi | ✅ | `wext` driver (`wpa_supplicant` + `udhcpc` + NTP) |
| Speaker | ✅ | `speaker-on.sh` (`RX3 Digital Volume` = 84) |
| Headphones, mic | ❔ | not tested |
| Bluetooth | ✅ | `btd` running (`power on`), live scanning verified (see `btnvtool` note below) |
| Battery readout | ✅ | via sysfs (Settings → Battery) |
| Camera (stills) | ✅ | 8 MP (`3264×2448`) JPEG capture via [`camera-snap`](camera-snap) using Android `mm-qcamera-daemon`/`mm-qcamera-app` on demand via `/proc/1/root` + `ffmpeg` (0 MB idle RAM). Live V4L2 webcam / USB UVC not supported on kernel 3.10 |
| Suspend / deep idle | ❌ | `lpm_levels.sleep_disabled=1` on the stock command line |
| Boots standalone | ✅ | `tabtop-boot.img` flashed to `boot` only; verified across unattended cold `adb reboot` into `flip` mode (0 fallbacks) |

## Measured

- **Idle RAM (`free -m` inside `/data/alpine`):** **69 MB** used (`825 MB` available of `894 MB`) with Xorg, `mshell`, Wi-Fi, sound and `btd` running; **75 MB** used (`819 MB` available) on cold standalone boot.
- **Display rotation (`snstat` in `flip` mode):** 750 frames, 83,073,536 px rotated in 330.1 ms (**3.97 ns/px**, 0 fallbacks).

## Differences & notes vs. YT3-X50M

1. **Panel variant:** Ships with AUO OTM1287A (`qcom,mdss_dsi_auootm1287a_800p_video`) instead of `boeNT35523B`. Works out of the box with the same `fbpan 0 16` + `shadowneon.c` pipeline.
2. **TWRP image:** `twrp-3.7.0_9-0-mimbre.img` has the exact same SHA-256 (`bf5d7917e5ce3ee9f7f7656bc9d018c16901dad73b32bdf64867e1780e157591`) as `twrp-3.7.0_9-0-x50.img` and works identically with [`linux/boot/make-boot.py`](../../linux/boot/make-boot.py).
3. **Bluetooth board address:** `/system/bin/btnvtool -p` prints the dot-separated board address to **stderr**, so extract it with `2>&1` and convert `.` → `:`:
   ```bash
   adb shell 'env -i PATH=/system/bin LD_LIBRARY_PATH=/system/lib:/system/vendor/lib \
     /system/bin/btnvtool -p 2>&1 | sed -n "s/.*board-address:[[:space:]]*//p" \
     | tr -d " \r\n" | tr "." ":" | tr "a-f" "A-F" > /data/alpine/root/bt/bdaddr'
   ```
4. **Standalone boot & USB charger quirk:** Only the `boot` partition was flashed (after verifying the exact image with `fastboot boot`). Returning to stock Android is `fastboot flash boot backup/boot.img`.
   - **Offline charging note:** Shutting down while USB power is connected causes the Qualcomm PMIC to immediately reboot into `androidboot.mode=charger`. Because TWRP's `/init` triggers `on charger` instead of `on late-init` and has no `on charger` handler, the screen stays on the Lenovo splash logo (`/data` is not mounted). Unplug USB before shutting down (or unplug and hold Power ~8–10 s to exit charger mode).
5. **Camera (`camera-snap`):** Copy [`camera-snap`](camera-snap) to `/data/alpine/usr/local/bin/camera-snap` (requires `python3` and `ffmpeg` in `/data/alpine`). Running `camera-snap` powers up `ov8865_q8v18a` on demand, saves an 8 MP JPEG to `~/Pictures/`, and shuts down `mm-qcamera-daemon` + removes the temporary 12 MB YUV frame before exiting.

## Files

- Boot image recipe: [`linux/boot/make-boot.py`](../../linux/boot/make-boot.py) with stock `YT3-X50F` `backup/boot.img` + `twrp-3.7.0_9-0-mimbre.img` (sha256 `bf5d7917e5ce3ee9f7f7656bc9d018c16901dad73b32bdf64867e1780e157591`).
- On-demand 8 MP camera CLI helper: [`camera-snap`](camera-snap).
