# Installing the Linux desktop (Track 2)

For the **Lenovo Yoga Tab 3 10 (YT3-X50M)**, the tablet everything here was built and measured on. The X50F/L and
the 8-inch YT3-850 share the chip and should be close; if you try one, open an issue with what happened.

> [!WARNING]
> Step 1 **erases the tablet**. Read [SAFETY.md](../SAFETY.md) first. Steps 2–5 write nothing outside `/data`
> until you decide to flash, and the bootloader, modem and calibration partitions are never written.

**On your computer:** Python 3, [Android platform-tools](https://developer.android.com/tools/releases/platform-tools)
(`adb`, `fastboot`), about 2 GB free, and a USB cable. macOS and Linux both work.
**Downloads:** a TWRP image for the tablet (the one used here: `twrp-3.7.0_9-0-x50.img`, from the
[TWRP thread for the Yoga Tab 3 series](https://xdaforums.com/t/recovery-unofficial-twrp-for-lenovo-yoga-tab-3-series-8-10.4685577/)).

Getting into **fastboot**: tablet off, hold **Volume Up + Power** (some units use Volume Down), or `adb reboot bootloader`.

## 1. Unlock the bootloader

1. On the tablet: Settings → About → tap **Build number** seven times → Developer options → turn on **OEM unlocking**
   and **USB debugging**.
2. ```bash
   adb reboot bootloader
   fastboot oem unlock-go          # if refused: fastboot flashing unlock
   ```
   The tablet wipes itself and reboots into Android. Go through setup quickly and turn USB debugging back on.

## 2. Back up every partition

Boot TWRP **from RAM**: nothing is written.

```bash
adb reboot bootloader
fastboot boot twrp-3.7.0_9-0-x50.img
mkdir -p backup && cd backup
for p in sbl1 sbl1bak rpm rpmbak tz tzbak aboot abootbak devinfo DDR fsc ssd misc modemst1 modemst2 fsg \
         persist modem config keystore oem splash boot recovery sec pad mlsp frp; do
  adb exec-out "dd if=/dev/block/bootdevice/by-name/$p 2>/dev/null" > $p.img   # exec-out: binary-safe
done
shasum -a 256 *.img > SHA256SUMS
```

Keep this folder forever. `boot.img` is also the input for step 5, and `persist.img` holds your Wi-Fi and Bluetooth
calibration.

## 3. Install Alpine Linux

Still in TWRP (adb runs as root, `/data` is mounted). The fetcher downloads Alpine armv7 packages straight from
the Alpine mirror and resolves their dependencies, so it works on macOS with no `apk` tool:

```bash
adb shell mkdir -p /data/alpine
cd linux
apps/tools/install.sh $(grep -hv '^#' alpine/rootfs.pkgs alpine/extra1.pkgs alpine/tz.pkgs)
apps/tools/install.sh $(grep -hv '^#' alpine/desktop.pkgs)
```

`rootfs.pkgs`, `extra1.pkgs` and `tz.pkgs` are the exact package sets that are on the working tablet; `desktop.pkgs`
adds the browser, fonts and the compilers (everything builds on the tablet itself). Expect ~1.5 GB in `/data/alpine`.

## 4. Install the desktop

```bash
git clone --depth 1 https://github.com/bluekitchen/btstack linux/bluetooth/btstack   # for Bluetooth (optional)
linux/install-desktop.sh
```

It copies the display path, mshell, the UI state, hardware hooks and Bluetooth daemon into `/data/alpine`, and
compiles them there with the tablet's gcc.

**Wi-Fi:** create `/data/alpine/etc/wpa_supplicant/wpa_supplicant.conf` on the tablet:

```
ctrl_interface=/var/run/wpa_supplicant
update_config=1
network={
    ssid="YourNetwork"
    psk="your-password"
}
```

**Apps:** build the 15 apps and deploy them, as described in [linux/apps/README.md](../linux/apps/README.md)
(`cargo build --release` on your computer; the link step runs on the tablet over adb).

**Bluetooth address (optional):** each tablet has its own. From Android or TWRP,
`/system/bin/btnvtool -p` prints the board address to stderr (dot-separated); convert `.` to `:` and write it as `AA:BB:CC:DD:EE:FF` into
`/data/alpine/root/bt/bdaddr`.

## 5. Build and boot the image

```bash
python3 -I linux/boot/make-boot.py backup/boot.img twrp-3.7.0_9-0-x50.img tabtop-boot.img
adb reboot bootloader
fastboot boot tabtop-boot.img
```

`make-boot.py` keeps your stock kernel and command line, takes TWRP's ramdisk and swaps its recovery service for
the desktop launcher (`desk.sh`) and the hardware bring-up (`hw.sh`). For the record: built from the YT3-X50M
stock boot image and that TWRP build, the output is byte-identical to the image all the measurements in this
repo were taken on (sha256 `0ab9191103a1b9df21e948eafb27fae534b9271415737665374456d646a80c13`).

The desktop appears once X is up. Wi-Fi, sound and Bluetooth come up in the background over the next
half-minute. A reboot returns to Android.

## 6. Flash it (not done yet)

Booting from RAM is how every result here was produced. Flashing it to the boot partition, so the tablet starts the
desktop with no computer attached, is the next milestone on the [roadmap](../README.md#roadmap). When it lands it
will be one command, with `backup/boot.img` as the way back:

```bash
fastboot flash boot tabtop-boot.img     # undo: fastboot flash boot backup/boot.img
```

## When something goes wrong

| Symptom | Look at |
|---|---|
| Black screen, backlight on | The panel needs a commit: `adb shell chroot /data/alpine /root/fbpan cur 16`. |
| Desktop fell back to slow mode | `/data/alpine/var/log/display-fallback.log`. Force a mode with `echo flip > /data/alpine/etc/display-mode` (`flip`, `thread`, `sync`, `stock`). |
| No Wi-Fi | `/tmp/hw.log` and `/tmp/wcnss_service.log` on the tablet (outside the chroot). The driver loads only after the Wi-Fi firmware reports calibration done. |
| No sound | `cat /proc/asound/cards` must list `msm8909`; then rerun `/root/speaker-on.sh` inside the chroot. |
| Touch is rotated | `xinput set-prop touch 'Coordinate Transformation Matrix' 0 1 0 -1 0 1 0 0 1` |
| Disk full | Never leave screenshots or frame dumps in `/data/alpine/tmp`: it shares space with everything. |
