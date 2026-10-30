# 01 - Bootloader / flashing research: Lenovo YT3-X50M (Qualcomm MSM8909, ARMv7)

Target (per coordinator correction): Yoga Tab 3 10" YT3-X50M, MSM8909 (Snapdragon 212 class, 4x Cortex-A7, 32-bit ARMv7),
~2GB RAM, 16GB eMMC (mmcblk0, 31 partitions), Android 6.0.1, kernel 3.10.49, Qualcomm LK/aboot + fastboot, sys.oem_unlock_allowed=1.
(An earlier draft of this file assumed Intel Cherry Trail; discarded. Yoga Tab 3 Pro YT3-X90 is the x86 one and is irrelevant.)

Research note: XDA and postmarketOS wiki pages were blocked to fetch (403 / Anubis); XDA content below comes from search snippets.
Anything marked UNVERIFIED must be confirmed on the device.

## 1. Bootloader, unlock, key combos

- Chain: PBL -> SBL1 -> (RPM, TZ) -> aboot (Little Kernel) -> Android boot.img. Not UEFI.
- Same SoC family in this Yoga Tab 3 line: YT3-850F/M/L (8") and YT3-X50F/L/M (10"). LineageOS 14.1 "bamboo" thread covers
  YT3-850F/M/L and YT3-X50F/M/L together, so images/tools are shared across the family.
  https://xdaforums.com/t/rom-unofficial-bamboo-lineageos-14-1-for-lenovo-yoga-tab-3-series-8-10.4756854/
- Unlock route (X50F XDA guide, Android 6.0.1, same platform): Settings > Developer options > enable OEM unlocking + USB debugging;
  `adb reboot bootloader`; `fastboot oem unlock-go` (wipes userdata); `fastboot flash recovery twrp.img`; Volume Up on boot -> recovery.
  https://xdaforums.com/t/guide-yoga-tab-3-10-1-yt3-x50f-twrp-and-root.3695297/ (via search snippet)
- Alternative command seen on a generic aggregator page: `fastboot flashing unlock` then `unlock_critical`, fastboot via Vol Down + Power.
  https://yayvomark.com/unlock-bootloader/lenovo-yoga-tab-3-10-yt3-x50f  (low-quality generic site; treat as UNVERIFIED)
  Try `fastboot oem unlock-go` first; fall back to `fastboot flashing unlock`. Check `fastboot oem device-info` / `fastboot getvar all`.
- Entering fastboot: safest is `adb reboot bootloader`. Hardware: tablet off, hold Vol Up + Power (LineageOS wiki for sibling
  YT-X703F: https://wiki.lineageos.org/devices/YTX703F/install/); some sources say Vol Down + Power. Try both. Recovery: Vol Up during reboot (X50F guide).
- Test without flashing: `fastboot boot twrp.img` (an XDA user says an X50M recovery also works on X50F; anecdotal).
  TWRP threads: https://xdaforums.com/t/recovery-unofficial-twrp-for-lenovo-yoga-tab-3-series-8-10.4685577/
- Known quirk: stock Android may restore stock recovery on first boot if recovery is flashed but not booted into first
  (YTX703F report: https://community.e.foundation/t/cant-get-into-fastboot-mode-of-lenovo-yoga-tab-3-wifi-ytx703f/56444).
- Wrong-variant boot.img danger: a LineageOS thread notes a boot.img for 850F gave wrong kernel/display on X50L. Always use stock boot.img from YOUR device as a template.

## 2. Booting mainline Linux

- lk2nd (msm8916-mainline) lists "Lenovo Yoga Tab 3 8 LTE/WIFI" and "Lenovo Yoga Tab 3 10 LTE/WIFI" under its lk2nd-msm8909 target.
  https://github.com/msm8916-mainline/lk2nd/blob/main/Documentation/devices.md
  lk2nd is a secondary bootloader packed into boot.img and flashed to the boot partition (`fastboot flash boot lk2nd.img`, or EDL
  `edl w boot lk2nd.img`); the real OS boot.img is then flashed to boot with a 512 KiB offset so lk2nd is not overwritten.
  https://github.com/msm8916-mainline/lk2nd
  Benefit: gets a sane fastboot, mainline-style DTB loading, and avoids stock aboot quirks. Keep stock boot.img backup (restore = reflash).
- postmarketOS: device lenovo-lxf-p5100 (yt3-x50f WiFi, yt3-x50l/m LTE), Qualcomm MSM8909. Wiki status: "testing"/archived;
  generic qcom-msm8909 port is experimental, mainline listed as supported; WiFi reported working, display/GPU NOT working on
  mainline (Adreno 304 unsupported by freedreno) -> expect simple-framebuffer / no 3D at best. Mainline needs
  USB gadget / serial or SSH over USB networking for first bring-up.
  https://wiki.postmarketos.org/wiki/Lenovo_Yoga_Tab_3_10_LTE_(lenovo-lxf-p5100-b01)
  https://wiki.postmarketos.org/wiki/Qualcomm_MSM8909_(qcom-msm8909)
  (mirror, bot-blocked: https://wiki.nura.eco/wiki/Qualcomm_MSM8909_(qcom-msm8909))
- boot.img format: Android boot image header v0 (Qualcomm 3.10 era), page-aligned kernel/ramdisk/second; DT is delivered either
  as appended DTB to zImage or as a QCDT "dt.img" in the second-stage/dt slot (magic "QCDT", entries keyed by platform/variant/SoC rev).
  Exact base/offsets/pagesize/cmdline are device specific and NOT found online for X50M: run `unpackbootimg -i stock_boot.img`
  (or `abootimg -i`) and reuse values. Typical MSM8909 values (UNVERIFIED): base 0x80000000, kernel_offset 0x8000,
  ramdisk_offset 0x1000000, tags_offset 0x100, pagesize 2048. Reference: https://android.googlesource.com/platform/system/core/+/eaae97e/mkbootimg/bootimg.h
- USB OTG / microSD boot: aboot cannot boot from them; kernel+initramfs must live in eMMC boot partition, rootfs can be on SD/USB or userdata partition.
- 32-bit ARM: build `zImage` (ARM multi_v7 / qcom_defconfig) + `qcom-msm8909-*.dtb`; no x86_64 userland possible, use armv7/armhf distro (Alpine/pmOS/Debian armhf).

## 3. Partitions to back up (no X50M by-name table published; dump your own)

Full dump first (TWRP/root, SD card or PC):
`dd if=/dev/block/mmcblk0 of=/sdcard1/mmcblk0.img bs=2M` plus `sgdisk -p /dev/block/mmcblk0` / `ls -l /dev/block/platform/*/by-name`.
Precedent: Yoga Tab 3 Plus LTE hard-unbrick guide dumps mmcblk0 and slices modemst1, modemst2, fsg, aboot, sbl1, rpm, tz (+ *bak copies).
https://xdaforums.com/t/guide-lenovo-yoga-tab-3-plus-lte-hard-unbrick-guide.3738133/
Individually back up (do NOT overwrite): sbl1(+bak), rpm(+bak), tz(+bak), aboot(+bak), modemst1, modemst2, fsg, persist (WiFi/BT MAC,
sensor/display calibration), modem (NON-HLOS firmware: WCNSS NV lives in the modem/persist area, e.g. wlan_mac.bin / WCNSS_qcom_wlan_nv.bin
- UNVERIFIED location, check /persist and /system/etc/firmware/wlan), sec/ssd, devinfo, misc, config, keystore, DDR, cust/oem/lenovo-specific.
Safe to overwrite: boot, recovery, (system, cache, userdata). Generic partition roles: FSG = golden backup of modemst1/2
(https://wiki.z3x-team.com/index.php?title=ANDROID_DEVICE_PARTITIONS_and_FILESYSTEMS).
Also keep: stock boot.img, recovery.img, `/proc/cmdline`, `/proc/partitions`, `getprop` dump, `fastboot getvar all`.

## 4. Unbrick / recovery

- Qualcomm EDL 9008 ("Qualcomm HS-USB QDLoader 9008") via QFIL/QPST with firehose programmer. Sibling-device guides:
  YT3-850F hard-brick: https://xdaforums.com/t/unbrick-guide-for-lenovo-yt3-850f-hardbrick-solution.3893672/ (EDL by holding Vol Up + Vol Down while plugging USB, per snippet; programmer prog_emmc_firehose_8909_ddr.mbn)
  YT3-850L: https://xdaforums.com/t/stock-rom-5-1-1-lenovo-yoga-tab-3-yt3-850l-how-i-bricked-and-restored.3553994/
  YT3-X50F: https://xdaforums.com/t/unbrick-stock-lenovo-yoga-tab-3-yt3-x50f-failed-ota-update-unbricking.3792765/
  YT3-X50M stock QPST package (Lenovo downloader/QPST format, Q1241 ROW): https://firmwarefile.com/lenovo-yoga-tablet-3-yt3-x50m
- Firehose availability: generic MSM8909 loaders exist (https://github.com/zenlty/Qualcomm-Firehose/blob/master/MSM8909.mbn,
  collection https://groups.google.com/g/bananahackers/c/T2RmKKGvGNI/m/VhOSdej8AwAJ), but loaders may be HWID/OEM-bound
  (secure boot). Prefer the programmer inside the official X50M QPST package. Whether a generic one is accepted on this unit: UNVERIFIED.
- Lenovo Rescue and Smart Assistant (LMSA) restores stock firmware over USB (reported working on X50F).
- Risk assessment: flashing boot/recovery only = low risk (fastboot always available). Touching sbl1/aboot/tz/rpm/modemst/persist = high risk;
  avoid. Keep `fastboot boot` as the test path before any flash.

## 5. Recommended approach

1. Dump full eMMC + per-partition backups + persist/modemst/fsg (TWRP via `fastboot boot twrp.img`; root not required).
2. `unpackbootimg` stock boot.img; record base/offsets/cmdline/DT type (appended vs QCDT).
3. Unlock: `fastboot oem unlock-go` (fallback `fastboot flashing unlock`); userdata wipe expected.
4. Build armv7 mainline kernel + msm8909 DTB (pmOS qcom-msm8909 as base), initramfs with USB gadget networking / simple-framebuffer.
5. `fastboot boot test.img` repeatedly (nothing written); then flash boot only (or lk2nd + OS image) once stable.
6. Keep EDL path ready: stock QPST package + firehose from it, Windows QFIL.
