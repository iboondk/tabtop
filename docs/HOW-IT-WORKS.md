# How TabTop works

The short version is in the [README](../README.md#how-it-works). This is the longer one, following a boot.

## 1. Boot image

`fastboot boot tabtop-boot.img` loads an Android boot image (header v0) built by
[`linux/boot/make-boot.py`](../linux/boot/make-boot.py):

- **Kernel and command line: the tablet's own**, copied from the stock `boot.img` byte for byte. The stock 3.10
  kernel is the only one that drives this tablet's MDP3 display, the WCN3620 Wi-Fi/Bluetooth chip and the
  WCD audio codec, and its modules on `/system/lib/modules` must match it.
- **Ramdisk: TWRP's.** It already brings up USB, adbd, busybox and the partition table, which made it a good base.
  Its `recovery` service is replaced by `desk`, which runs [`desk.sh`](../linux/boot/desk.sh).

## 2. desk.sh: mount and chroot

`desk.sh` mounts `/data` (read-write), `/system`, `/persist` and the modem firmware partition (read-only), sets the
backlight, bind-mounts `/dev`, `/proc` and `/dev/pts` into `/data/alpine`, starts [`hw.sh`](../linux/boot/hw.sh) in
the background, and runs `/start-x.sh` inside the Alpine chroot. The desktop doesn't wait for any hardware.

## 3. hw.sh: hardware, in the background

1. **Tuning** (milliseconds): all four cores online on the `performance` governor, DDR bandwidth floor at max, and the
   `row` I/O scheduler, which cut cold reads under write load from 1.4–2.4 s (cfq) to 0.17 s. Thermal protection
   stays on.
2. **Modem helpers** from the stock `/system`: `wcnss_service`, `rmt_storage`, `qseecomd`. Starts the audio DSP
   (`/sys/kernel/boot_adsp/boot`).
3. **Wi-Fi**: wait for the firmware's `WCNSS_CBC_COMPLETE_IND` calibration message, load `pronto_wlan.ko`, then
   `wpa_supplicant -D wext` (the nl80211 path fails to associate on this driver) and DHCP.
4. **Audio**: wait for the `msm8909` ALSA card and apply the speaker route ([`speaker-on.sh`](../linux/boot/speaker-on.sh)).
   The critical control is `HS SPK Switch = SPK`, found in the vendor's `mixer_paths_skue.xml`.
5. **Clock**: there's no battery-backed RTC, so NTP sets it once the network is up.
6. **Bluetooth**: [`btd`](../linux/bluetooth/) (see below).

## 4. Display: making a portrait panel a fast landscape screen

The panel is 800×1280 portrait in video mode, scanned out by MDP3 at 60.0 Hz from a 16-bit framebuffer with room for
exactly two pages. Xorg runs `fbdev` with ShadowFB and `Rotate CW`, so X sees a 1280×800 landscape screen.

Stock X rotates with a generic per-pixel loop: 38–40 ns/pixel, 85% of the X server's CPU during any motion, and window
drags at 25 fps. [`shadowneon.c`](../linux/display/shadowneon.c) is preloaded into Xorg and replaces that function:

- **NEON 8×8 transposes in 256×32 cache blocks** with prefetching: 3.3–3.9 ns/pixel.
- **Off the X thread.** X records the damaged rectangles and returns to input and clients; a `shadowneon` thread on
  another core rotates them.
- **Tear-free.** The thread rotates into the hidden page and flips with `FBIOPAN_DISPLAY`, which returns exactly at
  the next vsync on this panel. Frames start at *next vsync − budget* so late damage joins the same frame.
- **Self-checking.** It verifies itself against the original on its first frames; any mismatch, unexpected bpp or
  size keeps the stock code. `start-x.sh` also compares the scanned-out page with X's image after startup and
  restarts in a simpler mode if they differ. `/etc/display-mode` picks `flip`, `thread`, `sync` or `stock`.

Details and every measurement: [DISPLAY.md](DISPLAY.md).

## 5. mshell: the desktop in one process

[`linux/shell/src`](../linux/shell/src) is a window manager, compositor, menu bar, dock, launcher, search,
window overview, app switcher, Control Center and notifications in ~4,000 lines of C on Xlib/Xrender. One process
instead of four saves memory and context switches, and it sleeps when nothing moves. It reads each app's
`menus.json` to show that app's menus in the menu bar. Hardware toggles call the scripts in `/root/ui/hooks`.

`mshell-run` restarts it if it crashes, and after three quick failures falls back to openbox and the earlier
tablet-style shell ([`linux/tshell`](../linux/tshell)) so the tablet stays usable.

## 6. Apps: 5 MB each

GTK3 apps used 25 MB (C) to 40 MB (Python) each and took 0.7–1.7 s to open. The apps are Rust + Slint instead, with
a custom 1,000-line platform layer ([`linux/apps/rs/tkit`](../linux/apps/rs/tkit)): Slint renders in software into
an RGB565 buffer, only the changed rectangle goes to X, and the event loop sleeps in `poll()`. **4.9 MB and 0.09 s.**
Light/dark mode, text size and the 24-hour clock are shared with the shell through files in `/root/ui/state/`.
The reasoning and measurements: [linux/apps/DECISION.md](../linux/apps/DECISION.md).

## 7. Bluetooth without kernel support

The 3.10 kernel has the Bluetooth core but no transport for this chip: no `hci_smd`, no `/dev/vhci`. But the chip's
HCI channels are exposed as `/dev/smd3` (commands/events) and `/dev/smd2` (ACL data). `btd` runs
[BTstack](https://github.com/bluekitchen/btstack) in userspace on those, sets the board address with Qualcomm's
NVM vendor command, and feeds keyboards and mice to the kernel through `/dev/uhid`. Scanning and remote name
requests work; pairing, HID and A2DP audio are written but not yet tested with real devices. Notes:
[linux/bluetooth/NOTES.md](../linux/bluetooth/NOTES.md).

## Why not mainline Linux / postmarketOS?

That's the better long-term base, and the research is in [research/](research/). On MSM8909, mainline currently has
no working display or GPU, so it would have meant no screen. The vendor-kernel approach got a fast, complete desktop
today; moving to mainline (likely through [lk2nd](https://github.com/msm8916-mainline/lk2nd)) is a future step.
