# Porting TabTop to another tablet

The Yoga Tab 3 port took a few days of work with a coding assistant. The same method should carry to most
Qualcomm tablets from the Android 5–7 era. It will not be a one-click job: expect to debug.

## Is your tablet a good candidate?

| Good sign | Why |
|---|---|
| Bootloader can be unlocked (`fastboot oem unlock` or `fastboot flashing unlock`) | Required. |
| A TWRP build exists for it | Its ramdisk becomes the boot image's base; `fastboot boot twrp.img` proves you can boot custom images. |
| Qualcomm Snapdragon 2xx/4xx/6xx, 32- or 64-bit | Same firmware layout (`wcnss`, `adsp`, SMD), same tricks. |
| 2 GB of RAM or more | 1 GB works for a desktop, but not for a browser. |

MediaTek, Exynos and Rockchip tablets can work in principle, but every hardware step below is different.

## The method

1. **Unlock and back up** everything, exactly as [INSTALL.md](INSTALL.md) steps 1–2 (adjust partition names from
   `ls /dev/block/bootdevice/by-name`, or `/dev/block/platform/*/by-name`).
2. **Boot TWRP from RAM** and install the Alpine rootfs (step 3). For a 64-bit kernel you can still use armv7
   userland, or set `ARCH` in `linux/alpine/fetch.py` to `aarch64`.
3. **Build a boot image** with `make-boot.py` from your stock `boot.img` and your TWRP. If your device uses a
   separate `dt` image or header v1+, extend `bootlib.py`.
4. **Get a picture.** Find the framebuffer (`/dev/graphics/fb0` or `/dev/fb0`), its size and bpp (`fbset`, or
   `FBIOGET_VSCREENINFO`), and whether the panel needs an explicit commit (`fbpan`). Then Xorg fbdev. If the panel
   is portrait, use `Rotate CW` and the NEON shim.
5. **Touch.** libinput usually finds it; fix the rotation with the coordinate matrix.
6. **Wi-Fi, audio, Bluetooth.** Read the stock `init.*.rc` and `init.qcom.*.sh` on `/system` and `/vendor`: they
   list the helper daemons, firmware paths and module loads. Copy them into your `hw.sh`. For audio, the vendor
   `mixer_paths*.xml` has the exact `amixer` controls for the speaker.
7. **Measure** idle RAM and window drag speed with the tools in `linux/bench/`, and add a `devices/<model>/` folder.

## With a coding assistant

Paste [PROMPT.md](../PROMPT.md), pick Track 2, and say your tablet isn't in the supported list. Give it this file.
Let it work in small, verifiable steps, and keep the safety rules from [AGENTS.md](../AGENTS.md).
