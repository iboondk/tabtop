# Lenovo Yoga Tab 3 10 (YT3-X50M)

The reference device: everything in this repo was built and measured on it.

| | |
|---|---|
| SoC | Qualcomm MSM8909 (Snapdragon 212), 4× Cortex-A7 at 1.27 GHz, ARMv7 |
| GPU / display | Adreno 304 (unused) · MDP3 · 10.1" 800×1280 portrait panel (boeNT35523B), DSI video mode, 60 Hz |
| RAM / storage | 2 GB · 16 GB eMMC (QE63MB), 138 MB/s reads |
| Wireless | WCN3620 (pronto): Wi-Fi b/g/n, Bluetooth 4.1 |
| Stock | Android 6.0.1, kernel 3.10.49 |
| Bootloader | unlocks with `fastboot oem unlock-go` · fastboot: Volume Up + Power |

## Status (TabTop Linux desktop)

| Part | Status | Notes |
|---|---|---|
| Display, landscape | ✅ | Xorg fbdev, `Rotate CW`, NEON shim, tear-free at 60 Hz |
| Touch | ✅ | matrix `0 1 0 -1 0 1 0 0 1` |
| Brightness | ✅ | `/sys/class/leds/lcd-backlight/brightness` (boots at 89/255) |
| Wi-Fi | ✅ | `wext` driver only; `nl80211` fails to associate |
| Speaker | ✅ | `speaker-on.sh`; route from `mixer_paths_skue.xml` |
| Headphones, mic | ❔ | not tested |
| Bluetooth | 🟡 | controller up, scanning works; pairing/HID/audio untested |
| Battery readout | ✅ | via sysfs (Settings → Battery) |
| Suspend / deep idle | ❌ | `lpm_levels.sleep_disabled=1` on the stock command line |
| Camera, sensors, GPS | ❌ | not attempted |
| Boots standalone | ⏳ | runs via `fastboot boot`; flashing is the next milestone |

## Measured

Idle RAM **164 MB** (Activity Monitor) vs. about 1 GB on stock Android. Full profile: [docs/PERFORMANCE.md](../../docs/PERFORMANCE.md).

## Files

- Boot image recipe: [linux/boot/make-boot.py](../../linux/boot/make-boot.py) with
  `twrp-3.7.0_9-0-x50.img` (sha256 `bf5d7917e5ce3ee9f7f7656bc9d018c16901dad73b32bdf64867e1780e157591`).
