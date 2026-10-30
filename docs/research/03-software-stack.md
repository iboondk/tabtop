# 03 - Software stack for a 2GB ARMv7 tablet (Snapdragon 212 / MSM8909)

Date: 2026-10-11. Web-only research. This file REPLACES the earlier x86_64 Atom version (target hardware corrected by coordinator).

Target: Qualcomm MSM8909 / Snapdragon 212, 4x Cortex-A7 (ARMv7, 32-bit, up to ~1.3 GHz), Adreno 304 (freedreno a3xx family, GLES 2.0-class), ~2GB RAM, ~1920x1200 touchscreen. Goal: ~350MB idle, desktop-like (dock, launcher, gestures, OSK, quick settings), very responsive.

## 0. Data-quality warning

Public, measured idle-RAM numbers for armv7 Linux desktops essentially do not exist. I found none for MSM8909/MSM8916 devices. Labels used below:
- [SRC] = taken from a fetched page or search snippet (URL given).
- [BLOG] = uncontrolled forum/blog number.
- [EST] = my estimate from architecture (language, toolkit, libs). Unmeasured. Validate with `smem -tk` / `/proc/meminfo` on the device.
- [KNOW] = general upstream knowledge not re-verified in this session.

The "350MB" budget in section 8 is a design budget, not a proven result. Do a one-day measuring spike on the real tablet first.

## 1. Hardware reality check (decides almost everything)

1. **Mainline support is partial.** postmarketOS has a generic `qcom-msm8909` port ("close to mainline", experimental, WIP). Its SoC page lists: SMP, UART, storage, USB, I2C working; **display, GPU and WiFi partial; audio, Bluetooth, modem and camera broken**; video/thermal untested. All msm8909 devices (and armv7-only msm8916 devices) are meant to be covered by the generic port. Sources: https://wiki.postmarketos.org/wiki/Qualcomm_MSM8909_(qcom-msm8909) , https://wiki.postmarketos.org/wiki/Qualcomm_Snapdragon_210_(MSM8909) (snippets via search; the wiki now 301-redirects to wiki.nura.eco which returned an Anubis block, so I could not read the full tables). Example devices listed: FarEasTone Smart 506, Haier G151/Andromax A, Huawei Honor 4A. The Snapdragon 212 is the ~1.3GHz-clocked variant of the same die (same page).
2. **Adreno 304 + freedreno is unconfirmed.** I found no source explicitly confirming A304 in Mesa/freedreno's device table or in kernel `drm/msm/adreno`. Closest evidence: A306 (msm8916) "works pretty much out of the box" in freedreno (https://gitlab.freedesktop.org/cap/mesa/-/commit/fcc7d6323bbea489219225f467d59192d538e95f) and postmarketOS ships stable `mesa-dri-freedreno` for Adreno 3xx devices (https://gitlab.postmarketos.org/postmarketOS/pmaports/-/merge_requests/895). a3xx as a family is supported by freedreno and the kernel msm DRM driver (https://lwn.net/Articles/638908/). Treat GPU acceleration as **plausible but must be verified** (`dmesg | grep -i adreno`, `es2_info`/`eglinfo`). Needs a300 PM4/PFP firmware files from the device vendor image.
3. **Plan for software rendering first.** Design the stack so it is correct and fast on a CPU-only (pixman) path and gets *better* if GPU acceleration works. 1920x1200x4B = 9.2MB per frame; full-screen blits on a 4x A7 are what you pay for. Damage tracking and avoiding full-screen effects are the levers.
4. **Audio and Bluetooth are the biggest feature risks** (marked broken in the generic port). Wi-Fi is the WCNSS/wcn36xx family and partial. Budget real time for these; they may dominate project effort more than RAM.
5. **32-bit userspace is good for RAM.** Pointers are 4 bytes, so userspace RSS is typically ~15-25% lower than on arm64 for the same software [EST]. 32-bit does limit a single process to 3GB (irrelevant at 2GB) and rules out some software (see browsers).

## 2. Base distro (armv7)

| Option | libc / init | Why / why not | Idle (bare, console + net) [EST] |
|---|---|---|---|
| **postmarketOS (Alpine edge/stable, armv7)** | musl / OpenRC | Only option with an existing device port for msm8909 (`device-qcom-msm8909`, `soc-qcom-msm8909`, armv7 packages: https://pkgs.postmarketos.org/package/main/postmarketos/armv7/device-qcom-msm8909). Ships Sxmo, Phosh, Sway, Plasma Mobile etc. as installable UIs (https://en.wikipedia.org/wiki/PostmarketOS). Includes kernel, firmware packaging, boot image tooling (pmbootstrap). | 35-55MB |
| Alpine armv7 (plain) | musl / OpenRC | Same userland but you supply and maintain your own kernel/boot image/firmware. Pointless vs pmOS unless you want to stay off pmOS's device package model. | 30-50MB |
| Debian armhf | glibc / systemd | Debian armhf targets ARMv7 hard-float, so it runs; mainstream glibc binaries incl. Firefox/Chromium are built for armhf (a Debian dev notes both are still built for 32-bit armhf: https://lwn.net/Articles/1036991). But no MSM8909 device kernel; systemd+journald adds ~30-60MB [EST]; installer wants more RAM. | 80-120MB |
| Arch Linux ARM (armv7h) | glibc / systemd | Rolling, mainstream glibc packages, but no device tree/kernel packaging for msm8909; you port everything. | 80-110MB |
| Void armv7l (glibc or musl) | runit | Tiny and fast; again no device kernel support, and armv7 package set is thinner. | 45-70MB |

[BLOG] anecdote that Alpine is smaller than Debian on a minimal desktop (28MB vs 64MB, old, self-reported): https://lists.alpinelinux.org/alpine-devel/5125.html . musl's malloc is slower than glibc's (mailing-list report of ~66% slower Python compile in Alpine containers: https://lists.alpinelinux.org/~alpine/users/%3C4dcedd5d-e2ce-e8e-e231-874997bbe9f6%40dereferenced.org%3E/raw ) - relevant on a weak A7 for allocation-heavy apps like browsers; can be mitigated with a different allocator in specific packages (Alpine already packages Firefox with mimalloc/jemalloc builds in some cases [KNOW]).

**Verdict: postmarketOS (Alpine, musl, OpenRC).** The device port is the scarce resource here; a distro that is 30-60MB lighter at idle is irrelevant if you must hand-port the kernel. Use Debian armhf only if you need a binary (e.g., a specific Firefox/Chromium build) that musl can't run, and then via a chroot/container rather than as the base.

## 3. Wayland compositor (GLES2 or pixman fallback + touch)

Key facts:
- wlroots (labwc, sway, river, cage, Wayfire's base) selects renderer via `WLR_RENDERER`: gles2, vulkan, or pixman. Pixman was added as a fallback for when no usable DRM/GL path exists (https://git.nixnet.services/blankie/wlroots/src/commit/af78ecb86ba7cc59a2c1acd90664a5d4ba56ebdc/render, history entries "renderer: create pixman renderer if getting drm fd failed"). On a system where gles2 is forced and unavailable it now fails rather than silently falling back, so set `WLR_RENDERER=pixman` explicitly for software mode.
- Weston: by default tries EGL/GLES2 and falls back to pixman; pixman was added to the DRM backend specifically for "DRM display drivers but without any hardware GPU acceleration ... especially in the ARM/embedded world" (https://www.phoronix.com/news/MTI4MTE , https://man.archlinux.org/man/weston.1). Weston ships two shells: desktop-shell and kiosk-shell. Collabora's pixman optimisations cut Weston CPU use 11-13% (https://www.phoronix.com/news/Weston-Pixman-Optimizations).
- Touchscreen gestures are **not** interpreted by libinput or labwc; touch points go to clients. labwc offers only touch->output mapping, calibrationMatrix, and mouseEmulation (https://labwc.github.io/labwc-config.5.html). Wayfire is the one lightweight compositor with built-in multitouch gestures (`pinch`, `swipe N`, `edge-swipe dir N`, `vswipe`, `switcher.gesture_toggle`: https://github.com/WayfireWM/wayfire/wiki/Configuration), but it needs a working GLES2 renderer [KNOW] and its value is the effects, which is exactly what a weak A304/A7 cannot afford.

| Compositor | Software path | RAM (compositor, + framebuffers) [EST] | Touch | Verdict on MSM8909 |
|---|---|---|---|---|
| **labwc** | `WLR_RENDERER=pixman` works; gles2 if freedreno works | 15-25MB + ~20-30MB buffers | mapping only; gestures via lisgd | **Best fit**: no animations, no effects, small C codebase, Openbox-like window management that reads as "desktop". |
| sway | pixman ok | 20-35MB | touch to clients only (bindgesture is touchpad) | Tiling paradigm; fine as Sxmo substrate. |
| Weston (desktop-shell) | pixman ok, GLES2 ok | 12-20MB + desktop-shell 8-12MB | touch built in; weston-keyboard OSK built in [KNOW] | Lightest complete desktop (panel with launchers, OSK). No dock, no gestures, dated look. Strong fallback. |
| Wayfire | needs GLES2 | 60-110MB | rich built-in gestures | Only if freedreno a304 is solid. GTK4 wf-shell costs too much on A7 (see section 4). |
| cage | pixman ok | 10-20MB | single-app kiosk | Not a desktop. |
| river | pixman ok | 15-25MB | none | Tiling. |
| Hyprland | needs GLES2/GL, wants a strong GPU | 80-120MB [BLOG] | touch via plugin | No. |
| Phosh (phoc) | GLES2 (phoc uses wlroots gles2) | phoc+phosh 150-250MB [EST] | gestures built in | Phone UI, heavy for 350MB; pmOS lists it but relative reports say Sxmo is lighter than Phosh/Plasma Mobile (https://linmob.net/playing-with-swmo/). |
| Plasma Mobile / COSMIC | GL | 400MB+ | good | Out of budget. |

**Recommendation: labwc**, runtime-selectable renderer: `WLR_RENDERER=gles2` if freedreno works and is stable, else `pixman`.

## 4. Shell: dock, launcher, panel, quick settings

GTK4 is the wrong default on this target: GSK's default GL renderer needs a good GL path; on a software/weak GPU you must set `GSK_RENDERER=cairo` [KNOW], which is CPU-heavy on A7. Prefer GTK3/Wayland-native tiny tools. Also avoid mixing GTK3 + GTK4 + Qt (separate shared libs; page-cache cost).

| Piece | Choice | Notes | RAM [EST] |
|---|---|---|---|
| Top panel / status | **waybar** (GTK3/gtkmm-3, C++): clock, battery, Wi-Fi, volume, tray | works on any wlroots compositor via layer-shell. https://github.com/Alexays/Waybar | 25-40MB |
| Dock | **waybar bottom bar with `wlr/taskbar` + custom launcher buttons** (iPad-like dock approximation), or a second tiny GTK3/layer-shell dock | `nwg-dock` is sway-only (uses sway IPC), `wf-dock` is Wayfire-only, so neither works on labwc: https://github.com/nwg-piotr/nwg-dock , https://github.com/WayfireWM/wf-shell | 25-35MB for second waybar instance |
| Launcher grid | **nwg-drawer** (Go + GTK3 + gtk-layer-shell), resident mode `-r` for fast show; README targets sway/Hyprland and "should" work on other wlroots compositors, does not mention labwc; author warns of crashes: https://github.com/nwg-piotr/nwg-drawer . Lighter alternative: fuzzel (C, launches on demand, 0 resident). | 30-45MB resident | |
| Quick settings | **eww** (Rust + GTK3) sheet toggled by gesture, calling `iwctl`, `bluetoothctl`, `amixer`/`wpctl`, `brightnessctl`. Started on demand, killed after close. | 20-30MB while open | |
| Notifications | mako (C, tiny) | 3-6MB | |
| Wallpaper | swaybg or labwc's own | 3-5MB | |
| Sxmo | sway + bemenu + lisgd + scripts; phone-style gesture menus | [BLOG] 170MB under htop idle, 500MB with Firefox page, on PinePhone (arm64, 3GB): https://forum.pine64.org/printthread.php?tid=16711 ; "Sxmo/swmo lighter than Phosh/Plasma Mobile": https://linmob.net/playing-with-swmo/ | |

For a 1920x1200 tablet, Sxmo's phone-sized menus are wrong; steal its building blocks (lisgd + bemenu/fuzzel + scripts), not the whole UI.

## 5. On-screen keyboard and gestures

- **wvkbd**: C, cairo/pango/wayland-client/xkbcommon only; layouts `mobintl` and `deskintl` ("aimed at larger touchscreens"); `--auto` uses `zwp_input_method_v2` to show/hide on text-field focus; SIGUSR1 hide / SIGUSR2 show / SIGRTMIN toggle; README notes hiding saves startup time and fits low-resource setups. https://github.com/jjsullivan5196/wvkbd . RAM [EST] 6-12MB. **Use this.** Caveat: apps must implement text-input-v3/input-method for auto-show; otherwise bind show/hide to a gesture or a panel button. Compositor support for input-method-v2 in labwc is [KNOW]-level; verify.
- **squeekboard**: Rust/GTK, GNOME-flavoured deps, 25-45MB [EST], not necessary here.
- **weston-keyboard**: built into Weston desktop-shell [KNOW] - the zero-extra-package OSK if you pick Weston.
- **onboard**: X11-centric, Python; skip.
- **lisgd** (C, libinput touch events, N-finger and edge-start swipes, `-o` rotation, angular tolerance): https://github.com/WHO53/lisgd (mirror), upstream https://git.sr.ht/~mil/lisgd (fetch returned 502), packaged in Debian 0.3.7 (https://packages.debian.org/sid/lisgd) and pmOS/Alpine. RAM [EST] <2MB. **Use this for labwc/sway/Weston.** Needs read access to the touch input device (`input` group). Gestures also reach the focused app, so use edge-start gestures (bottom-edge up = launcher, top-edge down = quick settings, left-edge in = back).
- **touchegg**: "No, Touchegg only works on X11" -> unusable: https://github.com/JoseExposito/touchegg .

## 6. Network, Bluetooth, audio

- **Wi-Fi**: pmOS msm8909 lists WiFi "partial" (WCNSS / wcn36xx mac80211 driver family [KNOW]). Use **iwd** (no external lib deps; one Ubuntu test measured RSS 4,628kB vs wpa_supplicant 9,680kB, single sample: https://discourse.ubuntu.com/t/call-for-testing-improved-wifi-via-iwd/17795 ) if wcn36xx behaves; fall back to wpa_supplicant + busybox udhcpc if iwd's nl80211 requirements are not met by that driver [EST]. NetworkManager (15-30MB [EST]) is not needed; connman (~5-8MB) is a middle option.
- **Bluetooth**: bluez `bluetoothd` 3-6MB [EST], `bluetoothctl` for the quick-settings tile. pmOS lists Bluetooth **broken** for msm8909, so this feature may simply be unavailable at first; do not budget UI around it until `hciconfig`/`btmgmt` sees a controller.
- **Audio**: pmOS lists audio **broken**. Plan on ALSA with the msm8916-family codec UCM profile once the kernel side works [KNOW]. When it works, plain **ALSA** (0MB daemon) is the cheapest; PipeWire+WirePlumber costs ~25-40MB [EST] (a systemd status shows pipewire ~6.9M and pipewire-pulse ~3M, WirePlumber cut off: https://bbs.archlinux.org/viewtopic.php?id=312941 ) and is only worth it for Bluetooth A2DP or multi-stream mixing.

## 7. Memory and kernel tuning for 32-bit ARM

**zram** (kernel docs: https://www.kernel.org/doc/html/latest/admin-guide/blockdev/zram.html): algorithm choosable before init, idle overhead ~0.1% of disksize, a device larger than 2x RAM "has little point" at ~2:1 compression, `mem_limit` caps compressed storage. Recommended for this CPU [EST]:
- `disksize` ~1-1.5GB (50-75% of RAM), algorithm **lz4** (Cortex-A7 is slow; zstd gets better ratio but costs significantly more CPU per page on a 1.2GHz in-order-ish core; benchmark both), 1 stream/CPU (4).
- `vm.swappiness=100-150`, `vm.page-cluster=0`, `vm.vfs_cache_pressure=100-150`, `vm.watermark_boost_factor=0`, `vm.dirty_ratio`/`dirty_background_ratio` low (5/2) to avoid eMMC stall bursts.
- `earlyoom` (~1MB) so a runaway browser tab doesn't freeze the UI. No disk swap: eMMC wear and latency.
- `/tmp` as tmpfs, cap 64-128MB; logs to a RAM ring (busybox syslogd/`-C`).
(Arch wiki zram/zswap pages were blocked by Anubis, so exact tuning values above are community practice [EST], not [SRC].)

**Kernel**:
- Start from the pmOS `linux-postmarketos-qcom-msm8909` / mainline-ish kernel rather than the downstream 3.10 vendor kernel (3.10 downstream has working audio/modem blobs on some devices but its own memory overhead and no Wayland-friendly DRM/KMS). Decision needs a per-device check of what actually boots.
- Trim: drop unused FS, Ethernet, other Qualcomm SoC drivers, DRM drivers except msm, sound except the msm8916/8909 codec stack, media/camera if unused, debugfs/tracing/kprobes, `CONFIG_NFS`, ftrace. Built-in: eMMC (sdhci-msm), DRM/MSM, touch, ext4/f2fs. Keep: `CONFIG_ZRAM`, `ZSTD`/`LZ4`, `HID_MULTITOUCH`/the touch driver, IIO accelerometer, WCNSS/wcn36xx as modules.
- A trimmed kernel typically costs 8-15MB resident vs 25-40MB for a distro kernel [EST]. Note `MemTotal` will already be ~1.7-1.9GB on a "2GB" MSM8909 because of modem/SMEM/CMA carveouts [KNOW/EST]; check `reserved-memory` in the DT and shrink CMA (`cma=16M`) once display works.
- Cmdline: `quiet loglevel=3 cma=16M transparent_hugepage=never nowatchdog` ; `fbcon=rotate:1` or panel orientation property for landscape. Keep `maxcpus` default (4 cores).
- Display memory: 1920x1200 XRGB8888 is 9.2MB/buffer; double/triple buffering costs 18-28MB in CMA/dumb buffers. RGB565 would halve it but support in wlroots/mdp5 [KNOW-level uncertain]; don't rely on it.

## 8. Browser

No measured per-tab numbers for armv7 exist in my sources. Facts:
- Debian still builds Firefox and Chromium for armhf (building them is memory-limited, ~200MB per job on a 900MB-free Pi 2: https://lwn.net/Articles/1036991 ). Alpine dropped 32-bit **x86** Firefox because of Rust (Alpine 3.9 note via search), not armv7; armv7 Firefox in pmOS is [KNOW] and should be verified on your chosen release.
- Weston/wlroots pixman mode and WebKit/Firefox on a CPU-only path are noticeably slow (forum reports: Weston "very sluggish" until pixman forced, then OK, and a Pi 3 reporting "stable but very slow" with no GPU: https://e2e.ti.com/support/processors-group/processors/f/processors-forum/1319549/processor-sdk-am62a-slow-wayland-gui ).
Ranking for this tablet [EST]:
1. **Firefox ESR (armv7)** with Wayland (`MOZ_ENABLE_WAYLAND=1`), content process limit 1-2, small caches, uBlock Origin; 250-450MB for 2-3 tabs. Best touch/pinch support. Hardware compositing off unless freedreno proven.
2. **Epiphany (WebKitGTK)**: lighter per tab, touch OK, lower compat; WebKitGTK on armv7 without GPU is CPU-bound.
3. Qt WebEngine/Falkon/Chromium: heaviest; skip.
4. NetSurf/Dillo: tiny, usable for simple pages only.
Leave ~1GB of headroom for the browser; keep the OS at the 350MB target.

## 9. Recommended stack (A): postmarketOS + labwc + waybar + lisgd + wvkbd

| Layer | Choice | Est. idle RSS |
|---|---|---|
| Kernel + slab (trimmed, msm8909 mainline-ish) | linux-postmarketos-qcom-msm8909, trimmed | 25MB |
| Userspace base: OpenRC, busybox, eudev, dbus, seatd | Alpine/pmOS | 15MB |
| labwc (wlroots, pixman or gles2) | | 18MB |
| Scanout/dumb buffers (2-3 x 9.2MB) | CMA/kernel | 20-28MB |
| waybar top (status) | | 30MB |
| waybar bottom (dock: wlr/taskbar + launcher buttons) | | 28MB |
| nwg-drawer resident (or fuzzel: 0) | | 35MB (0) |
| wvkbd (hidden) | | 8MB |
| lisgd | | 1MB |
| iwd | | 4MB |
| bluez (only if controller works) | | 4MB |
| mako | | 4MB |
| ALSA only (no daemon) | | 0MB |
| eww quick-settings (on demand; not resident) | | 0 idle / 25MB open |
| Shared-lib page cache (GTK3, glib, pango, cairo, wlroots) | | 25-35MB |
| **Total** | | **~220-255MB** (up to ~300MB with margin for mismeasurement) |

This is under the 350MB budget with ~90MB slack, which pays for PipeWire (+30MB) or Firefox startup. Honest uncertainty: +/-30% [EST].

Gesture map (lisgd): bottom-edge up = nwg-drawer toggle (SIGUSR1); bottom-edge short up-hold = window overview via `labwc` menu/`wlr/taskbar`; top-edge down = eww quick settings; right-edge left = notification history (mako); 3-finger left/right = workspace switch via `labwc` keybind through `wtype`/labwc IPC; keyboard auto-show via wvkbd `--auto` where apps support it, otherwise top-bar button.

## 10. Alternative (B): Weston desktop-shell on pixman (lowest risk, lowest RAM)

| Layer | Choice | Est. idle RSS |
|---|---|---|
| Kernel + slab | trimmed | 25MB |
| Base | Alpine OpenRC | 15MB |
| weston + desktop-shell (panel with launcher icons, background) | `weston.ini` `[launcher]` entries | 25-35MB |
| weston-keyboard | built-in OSK | 6-10MB |
| iwd, bluez | | 8MB |
| Buffers + lib cache | | 40-50MB |
| **Total** | | **~120-150MB** |

Pros: smallest, simplest, touch input and OSK are native to Weston, pixman is a first-class path (https://www.phoronix.com/news/MTI4MTE). Cons: no real dock, no gestures (Weston has no lisgd-style external gesture path that triggers its shell [EST]), limited look and quick-settings, fewer community tricks. Good as the boot-up bring-up compositor to prove display/touch/Wi-Fi, then move to labwc.

Alternative (C), if you want phone-like gesture UX with existing scripts: Sxmo (sway + lisgd + bemenu) on pmOS, but its UI is phone-sized.

## 11. What I would do first (ordered)

1. Pick the exact tablet model and check if it has a pmOS device port or if `qcom-msm8909` generic boots; confirm bootloader unlock and eMMC layout.
2. Boot pmOS with `weston` + pixman (alternative B) to prove display, touch (evdev, calibration matrix) and Wi-Fi.
3. Check GPU: `dmesg | grep -iE 'adreno|msm'`, `eglinfo`/`es2_info`; if Adreno 304 initialises (needs a300 firmware), try labwc with `WLR_RENDERER=gles2`; compare frame times against pixman.
4. Install labwc + waybar x2 + wvkbd + lisgd + nwg-drawer; measure `free -m`, `smem -tk` after 5 min idle.
5. Audio/Bluetooth: verify kernel side first; only then add PipeWire/bluez UI.
6. Tune zram (lz4 vs zstd), set earlyoom, trim kernel, remeasure.

## Sources (fetched or surfaced via search)

- https://wiki.postmarketos.org/wiki/Qualcomm_MSM8909_(qcom-msm8909) and https://wiki.postmarketos.org/wiki/Qualcomm_Snapdragon_210_(MSM8909) (search snippets; full pages redirected to an unreachable host)
- https://pkgs.postmarketos.org/package/main/postmarketos/armv7/device-qcom-msm8909
- https://gitlab.postmarketos.org/postmarketOS/pmaports/-/merge_requests/895
- https://gitlab.freedesktop.org/cap/mesa/-/commit/fcc7d6323bbea489219225f467d59192d538e95f
- https://lwn.net/Articles/638908/ , https://lwn.net/Articles/1036991
- https://www.phoronix.com/news/MTI4MTE , https://www.phoronix.com/news/Weston-Pixman-Optimizations , https://man.archlinux.org/man/weston.1
- https://git.nixnet.services/blankie/wlroots/src/commit/af78ecb86ba7cc59a2c1acd90664a5d4ba56ebdc/render
- https://labwc.github.io/labwc-config.5.html , https://github.com/WayfireWM/wayfire/wiki/Configuration
- https://github.com/jjsullivan5196/wvkbd , https://github.com/WHO53/lisgd , https://git.sr.ht/~mil/lisgd , https://github.com/JoseExposito/touchegg
- https://github.com/nwg-piotr/nwg-dock , https://github.com/nwg-piotr/nwg-drawer , https://github.com/WayfireWM/wf-shell , https://github.com/Alexays/Waybar
- https://www.kernel.org/doc/html/latest/admin-guide/blockdev/zram.html
- https://discourse.ubuntu.com/t/call-for-testing-improved-wifi-via-iwd/17795 , https://bbs.archlinux.org/viewtopic.php?id=312941
- https://forum.pine64.org/printthread.php?tid=16711 , https://linmob.net/playing-with-swmo/
- https://lists.alpinelinux.org/alpine-devel/5125.html
- Blocked/unreachable: wiki.alpinelinux.org (403), wiki.archlinux.org (Anubis), wiki.nura.eco (Anubis; redirect target of the postmarketOS wiki), sr.ht (502).
