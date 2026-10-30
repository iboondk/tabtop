# 02 - Hardware support: Lenovo Yoga Tab 3 10" YT3-X50M (Qualcomm MSM8909 / APQ8009, ARMv7)

Research method: web only (WebSearch/WebFetch). Items marked UNVERIFIED were not confirmed from a primary source. The postmarketOS wiki pages (wiki.postmarketos.org, redirected to wiki.nura.eco) and pmaports GitLab were blocked by bot protection, so device-page feature tables could NOT be read directly.

## 0. Correction of the original premise

- The device is NOT Intel Cherry Trail. All Yoga Tab 3 10" (YT3-X50F/M/L) models are Qualcomm: APQ8009 (Wi-Fi) or MSM8909 (3G/LTE), 4x Cortex-A7 1.3 GHz (ARMv7, 32-bit), Adreno 304, 10.1" IPS **800x1280 native** (not 1920x1200), Wi-Fi 802.11 b/g/n, BT 4.0. Source: https://www.gsmarena.com/lenovo_yoga_tab_3_10-9744.php
- The Cherry Trail Atom x5-Z8500 sibling is the Yoga Tab 3 **Pro** (YT3-X90F/L, 2560x1600): https://www.notebookcheck.net/Lenovo-Yoga-Tab-3-Pro-10-Tablet-Review.161428.0.html . Everything about x86 `x86-android-tablets`, `soc-acpi-cht`, WM5102, `intel_idle.max_cstate` etc. applies only to the Pro and is irrelevant here.
- Mainline DT confirms 800x1280: `qcom-msm8909-lenovo-lxf-p5x00.dtsi` sets a simple-framebuffer at 0x83200000, 800x1280, r8g8b8, and touch size 800x1280.
- Codename mapping from mainline DT (msm8916-mainline fork): `lenovo,lxf-p5000` = "Yoga Tab 3 8 LTE", `lenovo,lxf-p5100` = "Yoga Tab 3 10 LTE" (pmOS wiki title: "Lenovo Yoga Tab 3 10 LTE/WiFi (lenovo-lxf-p5100)"). Both share `qcom-msm8909-lenovo-lxf-p5x00.dtsi`. Exactly which of X50F/X50M/X50L maps to p5100 is UNVERIFIED; the pmOS page says the 10" LTE/WiFi are covered by one port, so X50M very likely uses it. Verify on the real tablet via `/proc/cpuinfo` / `getprop ro.hardware` / bootloader `androidboot.hardware` and the DT `qcom,msm-id`/`qcom,board-id`.

Sources:
- https://github.com/msm8916-mainline/linux (branch wip/msm8916/7.0)
- https://raw.githubusercontent.com/msm8916-mainline/linux/wip/msm8916/7.0/arch/arm/boot/dts/qcom/qcom-msm8909-lenovo-lxf-p5x00.dtsi
- https://raw.githubusercontent.com/msm8916-mainline/linux/wip/msm8916/7.0/arch/arm/boot/dts/qcom/qcom-msm8909-lenovo-lxf-p5100.dts
- https://raw.githubusercontent.com/msm8916-mainline/linux/wip/msm8916/7.0/arch/arm/boot/dts/qcom/qcom-msm8909-lenovo-lxf-p5000.dts
- https://wiki.postmarketos.org/wiki/Lenovo_Yoga_Tab_3_10_LTE/WiFi_(lenovo-lxf-p5100) (search snippet: device is "archived", supported via generic MSM8909 port, kernel package must be built manually)

## 1. State of mainline / msm8909

- Upstream Linux has msm8909 SoC base support (pinctrl `CONFIG_PINCTRL_MSM8909`, GCC, RPM/RPMPD, tsens, cpufreq/CPR-less OPP, SDHCI, UART/I2C/SPI QUP, USB HS PHY, WCNSS/pronto remoteproc, MSS remoteproc). First msm8909 postmarketOS support landed with the Linux 6.1 upgrade (Dec 2022): https://gitlab.postmarketos.org/postmarketOS/pmaports/-/commits/e07103fb745821390a7640460f091f842d9e08ae
- The Lenovo Yoga Tab 3 8/10 DTS files (`qcom-msm8909-lenovo-lxf-p5000/p5100/p5x00`) are present in the **msm8916-mainline fork** (https://github.com/msm8916-mainline/linux). They did NOT appear in the torvalds/linux arm64 qcom DTS listing I could see, and the file path is 32-bit `arch/arm/boot/dts/qcom/` in the fork. Treat the Yoga Tab 3 DTS as "not in upstream mainline, in msm8916-mainline/postmarketOS kernel fork" (UNVERIFIED whether any have since been upstreamed).
- Mainline msm8909.dtsi in the fork (read from `wip/msm8916/7.0`) has NO nodes for: GPU, MDSS/DSI, LPASS/Q6, Venus, sound. Present but default-disabled: wcnss (pronto-v3-pil, with wcnss-bt and wcnss-wlan children), sdhc_1/sdhc_2, usb (ci-hdrc + usb-hs-phy-msm8909), mpss, I2C/SPI/UART QUP. Enabled by default: tsens, cpus (arm,cortex-a7, qcom,msm8909-smp), a7pll, apcs, rpmpd.
- postmarketOS builds all msm8909 devices from one kernel package, `linux-postmarketos-qcom-msm8916` (mainline 6.12.1 on master per pkgs listing): https://pkgs.postmarketos.org/package/master/postmarketos/armv7/linux-postmarketos-qcom-msm8916 ; generic device package `device-qcom-msm8909` (armv7).

## 2. Feature matrix (mainline fork vs 3.10 vendor)

| Block | Hardware | msm8916-mainline fork | Vendor 3.10 |
|---|---|---|---|
| CPU/SMP/cpufreq | 4x A7 | yes (qcom,msm8909-smp, a7pll, OPPs) | yes |
| eMMC/SD | sdhc_1, sdhc_2 (qcom,sdhci-msm-v4) | yes, enabled in p5x00 dtsi | yes |
| Serial console | blsp_uart1 = serial0 | yes | yes |
| Display | MDP5/DSI panel (800x1280) | **No panel driver/MDSS**: only `simple-framebuffer` at 0x83200000 handed over by the bootloader (needs bootloader-initialised display) | yes (mdss, DSI panel) |
| GPU | Adreno 304 | not in msm8909.dtsi; experimental out-of-tree: exkc/linux branch `msm8909gfx-6.17-it-work` with a `mesapatch` adding a freedreno A3XX chip-id entry (name "QwQ_GPU", chip_id 0x03000400, author exkc, 2024). pmOS wiki (via search snippet) lists GPU "Partial/experimental". a3xx msm DRM driver exists upstream for A305/A306/A320/A330 etc.; A304 is not whitelisted upstream. | KGSL (a3xx, 3.10) |
| Touchscreen | HiDeep `hideep,hideep-ts` @0x6c on blsp_i2c5; irq GPIO13 falling, reset GPIO12, vdd = fixed 1.8V GPIO92 regulator, vid = pm8909_l6 | **Yes** (in p5x00 dtsi). Mainline driver `drivers/input/touchscreen/hideep.c` (CONFIG_TOUCHSCREEN_HIDEEP). Note: qcom_defconfig in the fork did NOT list it, enable it. | vendor driver |
| Wi-Fi | WCN3620 (iris RF) + pronto/WCNSS | wcnss enabled with `wcnss_iris` overridden to `qcom,wcn3620`; driver `wcn36xx` (CONFIG_WCN36XX=m) + `QCOM_WCNSS_PIL=y`. Needs userspace `rmtfs`-less `wcnss` firmware + NV file. | prima/WCNSS vendor |
| Bluetooth | WCN3620 BT over WCNSS SMD | `qcom,wcnss-bt` node exists (disabled via parent wcnss); driver is `btqcomsmd` (CONFIG_BT_QCOMSMD, not in qcom_defconfig, enable it). Not hci_qca/serdev: BT goes over the SMD channel inside the pronto subsystem; no hciattach. BD address comes from the NV/`wcnss` mac; set via `btattach`-less `bdaddr` handling in userspace (UNVERIFIED). | vendor |
| Audio | MSM8909 internal codec (msm8909-wcd-analog in PM8909, digital in LPASS) | **No**: no LPASS/sound nodes in msm8909.dtsi and none in p5x00 dtsi. The 8916 stack (`snd-soc-msm8916-digital`/`msm8916-wcd-analog`/`qcom,apq8016-sbc-sndcard`) would be the starting point, but msm8909 needs new DT + possible driver glue. In the fork's qcom_defconfig `SND_SOC_MSM8916` was not found (UNVERIFIED name). | yes (ASoC msm8x16 wcd) |
| PMIC | PM8909 (+ pm8909 pwm, vibrator, resin, usbin, rtc, regulators) | yes: `qcom-msm8909-pm8909.dtsi`; backlight via `pwm-backlight` on pm8909_pwm ch0; vibrator on; Vol-down on pm8909_resin | yes |
| Fuel gauge | TI `ti,bq27500` @0x55 blsp_i2c6 | yes (simple-battery 3.4-4.35V, 2000000 uAh, OCV table); needs CONFIG_BATTERY_BQ27XXX_I2C | yes |
| Charger | SMB358 (Summit) per DT FIXME | **No**: "FIXME: Set up smb358 properly for the usb" (mainline has `smb347-charger` driver family covering SMB358? UNVERIFIED) | yes |
| USB | HS PHY, ci-hdrc peripheral, extcon on pm8909_usbin | yes, peripheral mode only | yes |
| Magnetometer | AK09911 @0x0c blsp_i2c1 | yes (asahi-kasei,ak09911 / ak8975 driver) | yes |
| Accelerometer | Bosch BMA223 | **TODO in DT**, not wired. Mainline `bmc150-accel` driver supports BMA222E/BMA250E; BMA223 support UNVERIFIED. | yes |
| Ambient light | ELAN EPL2102 | **TODO in DT**; no mainline driver known | yes |
| LED | SN3191 @0x68 | yes (si-en,sn3191 node; driver availability UNVERIFIED) | yes |
| Hall (lid) sensor | GPIO36 -> SW_LID | yes | yes |
| Buttons | Vol-up GPIO90, Vol-down resin | yes | yes |
| Modem (LTE) | MSM8909 MSS | `mpss` remoteproc node present, disabled; X50F WiFi (APQ8009) has no modem | yes |
| Video | Venus | no node | yes |
| Camera/projector | n/a (no projector on non-Pro) | no | yes |

## 3. Firmware blobs (from stock Android: /system/etc/firmware, /firmware, modem partition)

No source I fetched listed exact filenames for this device (pmOS device package not reachable). Based on standard msm8916/msm8909 conventions (names UNVERIFIED for this specific device - check the actual stock partitions):

- Wi-Fi/BT (WCNSS): `wcnss.mdt` + `wcnss.b00..b0x` (usually in /firmware or the modem partition image `NON-HLOS.bin`), plus `WCNSS_qcom_wlan_nv.bin` (NV calibration; wcn36xx looks for `wlanfw/...` / `wcnss/WCNSS_qcom_wlan_nv.bin`). Mainline `wcn36xx` firmware path: `qcom/<soc>/<device>/wcnss.mbn` and `wlan/prima/WCNSS_qcom_wlan_nv.bin`.
- Adreno 3xx microcode: `a300_pm4.fw`, `a300_pfp.fw` (also used for A304/A305/A306 in freedreno; in linux-firmware as `qcom/a300_pm4.fw` and `qcom/a300_pfp.fw`).
- Modem (only for MSM8909 LTE models): `modem.mdt` + `modem.b*` + `mba.mbn`/`mba.b00` from `/firmware` (NON-HLOS.bin); needs `rmtfs` + `qrtr`/`pd-mapper`.
- Venus (video): `venus.mdt` + `venus.b*` (not needed for a bare-bones bring-up).
- Display panel: no firmware; panel timings must be derived from the vendor 3.10 DTS (`dsi_*` panel node) once a panel driver is written.
- Audio: UCM profiles from `alsa-ucm-conf` (msm8916 family) plus `qcom/...` topology if any; none verified for msm8909.
- Bootloader: LK (little kernel), Android boot.img v0 (cmdline + dtb appended or in dt.img). pmOS-style "lk2nd" is the usual route for msm8909/msm8916 tablets so mainline DTBs can be loaded without Lenovo's dt.img QCDT format (https://github.com/msm8916-mainline/lk2nd - not fetched; UNVERIFIED).

## 4. Vendor kernel source

- Lenovo's 3.10.49 source for the Yoga Tab 3 10" Wi-Fi is rehosted at https://github.com/BareGamer/android_kernel_lenovo_yt3_x50f ("Rehost of Lenovo Yoga Tab 3 10" WiFi's kernel code taken from the official Lenovo website"; single commit, README is stock Linux 3.x). The page did not expose defconfig names or touchscreen directory. It is for **X50F (APQ8009)**; the X50M may differ in modem/RF bits but is expected to share the platform code. Lenovo's own source drop was not located (search found no official lenovo opensource GitHub repo; official site is Lenovo support "open source" page, UNVERIFIED).
- LineageOS 14.1 (Android 7.1) unofficial port for the Yoga Tab 3 series, codename "bamboo" (XDA thread: https://xdaforums.com/t/rom-unofficial-bamboo-lineageos-14-1-for-lenovo-yoga-tab-3-series-8-10.4756854/ ). Useful as a reference for device tree, firmware list, and proprietary-blob list.

## 5. Realistic options

1. **Mainline-ish (recommended for a "real Linux"): msm8916-mainline/postmarketOS kernel** (6.x) with the existing `lxf-p5100` DTS.
   - Works today (per DTS): boot, eMMC/SD, USB peripheral, serial, HiDeep touch, fuel gauge, magnetometer, buttons, LED, backlight (once display is up), Wi-Fi/BT via WCNSS likely.
   - Missing: native display (needs a DSI panel driver + MDSS/DSI node; msm8909 MDP5 display and the panel are not in mainline), GPU (experimental only), audio, charger (SMB358), accelerometer (BMA223), ALS (EPL2102), modem, suspend validation.
   - Display workaround: simple-framebuffer left by LK -> fbcon works, no vsync/rotation by DRM, no GPU acceleration. Panel is native portrait, so fbcon needs `fbcon=rotate:1` (or `video=...,rotate=`) - a framebuffer rotation, not a DRM orientation quirk.
   - Consider CONFIG items (in addition to the fork's qcom_defconfig): `ARCH_QCOM`, `PINCTRL_MSM8909`, `COMMON_CLK_QCOM`, `MSM_GCC_8909` (name UNVERIFIED), `QCOM_RPMPD`, `QCOM_SMD_RPM`, `REGULATOR_QCOM_SMD_RPM`, `QCOM_WCNSS_PIL`, `QCOM_WCNSS_CTRL`, `WCN36XX`, `BT_QCOMSMD`, `MMC_SDHCI_MSM`, `TOUCHSCREEN_HIDEEP`, `BATTERY_BQ27XXX`/`BATTERY_BQ27XXX_I2C`, `SIMPLE_FRAMEBUFFER`/`DRM_SIMPLEDRM`, `BACKLIGHT_PWM`, `LEDS_SN3191` (UNVERIFIED), `QCOM_PM8XXX`/`MFD_QCOM_RPM`, `USB_CHIPIDEA_*`, `PHY_QCOM_USB_HS`, `QCOM_SMD`/`QCOM_SMEM`/`QCOM_SMP2P`, `REMOTEPROC`/`QCOM_Q6V5_MSS`, `DRM_MSM` (module, for the GPU experiment).
2. **Vendor 3.10.49 kernel** (BareGamer repo): everything works as on Android (display, GPU via KGSL, audio, modem) but: GPL userspace is limited (no Mesa open driver on KGSL - needs libhybris/Android HAL), kernel is ancient (cannot run modern systemd/glibc without CONFIG backports; Android-style bionic/hybris route is what Halium/UBports uses), and security is poor. Practical only if you need audio/GPU/modem immediately (e.g. Halium/Ubuntu Touch-style or Lineage 14.1 as a base).
3. **Hybrid**: ship mainline, accept no GPU/audio initially; continue with exkc's msm8909gfx work and the upstream a3xx driver for the GPU, and write a DSI panel driver from the 3.10 DT.

## 6. Not upstream / gaps to track

- Yoga Tab 3 DTS (lxf-p5000/p5100): only in msm8916-mainline fork (UNVERIFIED upstream status).
- msm8909 MDSS/DSI + panel, Adreno 304, LPASS/audio, Venus: not upstream in msm8909.dtsi.
- SMB358 charger wiring, BMA223, EPL2102: DT TODOs.
- q6voice/voice call patches are carried by all forks and "can't be upstreamed" per https://postmarketos.org/blog/2026/05/08/q6voice-project/ (relevant only for LTE models).

## 7. Open questions to resolve with the physical device

1. Read `/proc/device-tree/model`, `/proc/cpuinfo` and `getprop ro.product.model` to confirm X50M vs F/L (MSM8909 vs APQ8009; SoC id decides modem presence).
2. Dump `/system/etc/firmware`, `/firmware`, `/persist`, `/system/etc/wifi/WCNSS_qcom_cfg.ini`, and the boot.img + dt.img (QCDT) for panel timings.
3. Decide: lk2nd + mainline fork (recommended) vs vendor 3.10.
