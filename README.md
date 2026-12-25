<p align="center">
  <img src="docs/images/banner.png" alt="TabTop. Your old Android tablet is a laptop now. Strip Android and boot a real Linux desktop with a menu bar, dock, windows and 15 apps. Idle RAM went from about 1 GB to 164 MB on a 2 GB Lenovo Yoga Tab 3." width="860">
</p>

<p align="center">
  <b>Give an old Android tablet a second life as a real desktop computer.</b><br>
  Debloat it in fifteen minutes, or replace Android with a light Linux desktop that idles at <b>164 MB</b> instead of 1 GB.
</p>

<p align="center">
  <a href="https://github.com/iboondk/tabtop/stargazers"><img src="https://img.shields.io/github/stars/iboondk/tabtop?style=flat&color=7dd3a8&labelColor=0c0e16" alt="Stars"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-7dd3a8?style=flat&labelColor=0c0e16" alt="MIT license"></a>
  <img src="https://img.shields.io/badge/idle%20RAM-164%20MB-7dd3a8?style=flat&labelColor=0c0e16" alt="Idle RAM 164 MB">
  <img src="https://img.shields.io/badge/apps-5%20MB%20each-7dd3a8?style=flat&labelColor=0c0e16" alt="Apps use about 5 MB each">
  <img src="https://img.shields.io/badge/window%20drag-60%20fps-7dd3a8?style=flat&labelColor=0c0e16" alt="Window drag at 60 fps">
  <a href="CONTRIBUTING.md"><img src="https://img.shields.io/badge/PRs-welcome-ff7a7a?style=flat&labelColor=0c0e16" alt="PRs welcome"></a>
</p>

## Start here

| You have | Go to |
|---|---|
| **Any old Android tablet** and you want it faster today | [Track 1: Debloat](#track-1-debloat-any-tablet): no unlock, no root, one-line undo. About 15 minutes. |
| **A Lenovo Yoga Tab 3 10 (YT3-X50F/L/M)** | [Track 2: Linux desktop](#track-2-a-real-linux-desktop): the full desktop in this README runs on it. |
| **Another Qualcomm tablet** you're willing to experiment on | [Porting](docs/PORTING.md): hand [`PROMPT.md`](PROMPT.md) to a coding assistant and port it the way this one was built. |
| **You just want to look** | [What you get](#what-you-get): screenshots taken on the tablet. |

[Why](#why) · [Results](#results) · [What you get](#what-you-get) · [Track 1](#track-1-debloat-any-tablet) ·
[Track 2](#track-2-a-real-linux-desktop) · [How it works](#how-it-works) · [Devices](#supported-devices) ·
[Roadmap](#roadmap) · [Safety](#safety-and-going-back) · [FAQ](#questions-people-ask) · [Contributing](#contributing)

## Why

Millions of tablets sit in drawers because they got slow. The hardware is usually fine. A 2016 tablet has
four cores, 2 GB of RAM, Wi-Fi, a speaker, a battery and a good screen. What kills it is the software: on the
tablet this project started with, **stock Android used about 1 GB of its 2 GB of RAM doing nothing.**

Not everyone can afford a laptop. A lot of people already own one of these tablets. TabTop is about turning
the second thing into the first: a desktop with a menu bar, a dock, real windows, a file manager, a text editor,
a terminal and a browser, on hardware people already have.

## Results

<p align="center"><img src="docs/images/ram.png" alt="Idle RAM on the same 2 GB tablet. Stock Android: about 1 GB, half the RAM gone before you open anything. TabTop Linux desktop: 164 MB with the X server, the shell and Wi-Fi running." width="860"></p>

Every number below was **measured on the tablet** (Lenovo YT3-X50M, Snapdragon 212, 4× Cortex-A7 at 1.27 GHz,
2 GB, no usable GPU). The method and raw data are in [docs/PERFORMANCE.md](docs/PERFORMANCE.md) and
[docs/DISPLAY.md](docs/DISPLAY.md).

| | Before | After |
|---|---|---|
| **RAM used at idle** | ~1 GB (stock Android) | **164 MB** (X server, shell and Wi-Fi up; Activity Monitor on the tablet) |
| **Dragging a window** | 24.7 fps, X server pinned at 100% of a core | **60 fps**, locked to the panel, no tearing |
| **Cost to rotate the screen** (the panel is portrait, the desktop landscape) | 38–40 ns per pixel | **3.3–3.9 ns per pixel**, on its own thread |
| **X server CPU during a drag** | 4530 ms | **880 ms** (−80%) |
| **One app's memory** | 25 MB (C + GTK), 40 MB (Python + GTK) | **4.9 MB** (Rust + Slint) |
| **App start to first frame** | 0.71 s (GTK), 1.7 s (Python) | **0.09 s** |
| **Cold file reads while something writes** | 1.4–2.4 s (cfq scheduler) | **0.17 s** (row scheduler) |

## What you get

A desktop that behaves like a laptop's, not a phone's: a menu bar with the app's own menus, a dock, windows you
move and resize, keyboard shortcuts (Ctrl stands in for Cmd), and a set of apps built to use a few megabytes each.

| | |
|---|---|
| ![The desktop: menu bar, wallpaper and dock](docs/images/desktop.png) | ![Finder over System Settings](docs/images/finder.png) |
| *The desktop: menu bar, status icons, dock* | *File manager with sidebar, grid view and storage meter* |
| ![Launcher grid with every app](docs/images/launchpad.png) | ![Search: typing cal finds Calendar and Calculator, plus a web search](docs/images/spotlight.png) |
| *Launcher: every app, with search* | *Search apps and the web, with the on-screen keyboard* |
| ![Control Center: Wi-Fi, Bluetooth, airplane mode, dark mode, keyboard, brightness, volume](docs/images/control-center.png) | ![Window overview with every open window side by side](docs/images/mission-control.png) |
| *Control Center wired to the real hardware* | *Window overview* |
| ![App switcher](docs/images/app-switcher.png) | ![Global menu bar with the File menu open](docs/images/menus.png) |
| *App switcher* | *Each app's menus live in the menu bar* |

**15 apps**, written in Rust with the [Slint](https://slint.dev) toolkit, about 5 MB of RAM each:

<p align="center"><img src="docs/images/apps.png" alt="Calculator with scientific mode, Calendar month view, Clock with world clocks, Music, Preview showing a PDF, and System Settings in dark mode" width="860"></p>

| App | What it does |
|---|---|
| **System Settings** | Wi-Fi (scan, join, forget), Bluetooth, display (brightness, light/dark, text size), sound, battery, about, storage, date and time with NTP |
| **Activity Monitor** | per-core CPU, memory pressure, every process, quit and force quit |
| **Finder** | places sidebar, grid and list, open with, new folder, rename, copy/move/paste, trash |
| **TextEdit · Notes** | open/save, monospace and wrap, autosaving notes with search |
| **Calendar · Clock · Calculator** | month grid with events · world clock, alarms, stopwatch, timer · basic and scientific |
| **Photos · Preview · Music** | picture grid and viewer · PDFs page by page · mp3, ogg, flac, wav |
| **Browser · Terminal · Screenshot · Power** | NetSurf with a start page · terminal · PNG screenshots · lock, restart, shut down |

## Track 1: Debloat any tablet

Works on any Android tablet with USB debugging. Nothing is uninstalled and nothing needs root: packages are
disabled for the user with `pm disable-user`, and the script records what it changed so one command undoes it.

**You need** a computer with [Android platform-tools](https://developer.android.com/tools/releases/platform-tools)
(`adb`), and the tablet with **Settings → About → tap Build number seven times → Developer options → USB debugging**.

```bash
git clone https://github.com/iboondk/tabtop && cd tabtop
debloat/tools/ram.sh                                   # before: how much RAM is in use, and by what
debloat/tools/scan.sh                                  # tags every package KEEP / ASK / BLOAT into scan-<model>.txt
debloat/tools/disable.sh debloat/lists/google-apps.txt # edit the list first: delete anything you use
debloat/tools/disable.sh debloat/lists/social-preloads.txt
debloat/tools/tune.sh                                  # animations to 0.5x (undo: tune.sh --undo)
debloat/tools/ram.sh                                   # after
debloat/tools/restore.sh debloat/backups/<run>         # changed your mind? this undoes that run
```

With a coding assistant (Claude Code, Codex, Gemini CLI), open the cloned folder and paste [`PROMPT.md`](PROMPT.md).
It runs the scan, asks you about every package you might use, and measures RAM before and after.

> Track 1 makes Android lighter. It cannot get you to 164 MB: Android's own system services need several hundred
> megabytes. That number comes from Track 2.

## Track 2: A real Linux desktop

This replaces Android with Alpine Linux and the TabTop desktop. It is what the screenshots show.

> [!WARNING]
> Unlocking the bootloader **erases the tablet**. Back up your photos first. Everything else is reversible: the
> desktop is tested by booting it from RAM, and your stock partitions are backed up before anything is written.

**Status on the Yoga Tab 3 10:** display, touch, landscape, brightness, Wi-Fi, speaker, Bluetooth scanning, clock,
the desktop and all 15 apps work. Today the desktop is started with `fastboot boot` from a computer. Flashing it
so the tablet boots into it on its own is [the next milestone](#roadmap).

| Step | What happens | Guide |
|---|---|---|
| **1. Unlock** | Developer options → OEM unlocking, then `fastboot oem unlock-go`. Wipes the tablet. | [INSTALL](docs/INSTALL.md#1-unlock-the-bootloader) |
| **2. Back up** | Boot TWRP from RAM and copy all 28 small partitions (modem, persist, bootloaders) to your computer. | [INSTALL](docs/INSTALL.md#2-back-up-every-partition) |
| **3. Root filesystem** | Download Alpine Linux armv7 packages and unpack them to `/data/alpine`. | [INSTALL](docs/INSTALL.md#3-install-alpine-linux) |
| **4. Desktop** | Copy the display path, shell, apps and hardware hooks; they build on the tablet itself. | [INSTALL](docs/INSTALL.md#4-install-the-desktop) |
| **5. Boot it** | `linux/boot/make-boot.py` joins your stock kernel with a TWRP ramdisk, then `fastboot boot`. | [INSTALL](docs/INSTALL.md#5-build-and-boot-the-image) |

The easiest way through is a coding assistant with [`PROMPT.md`](PROMPT.md): this project was built that way, and
the prompt walks the same path with checks after every step.

## How it works

The tablet has no Linux-capable GPU driver, a portrait panel that must look landscape, a 2016 vendor kernel, and
4 slow cores. Every piece of the stack is chosen or written around those four facts.

```
 ┌──────────────────────────────────────────────────────────────────────────┐
 │  15 apps: Rust + Slint software renderer, ~5 MB each, no GTK/Qt          │
 │  mshell: window manager + compositor + menu bar + dock, one C process     │
 ├──────────────────────────────────────────────────────────────────────────┤
 │  Xorg fbdev  +  libshadowneon.so  (NEON rotation on its own thread,      │
 │                                    tear-free page flips at 60 Hz)         │
 ├──────────────────────────────────────────────────────────────────────────┤
 │  Alpine Linux 3.24 armv7 (musl) in /data/alpine                           │
 │  BTstack Bluetooth in userspace · wpa_supplicant (wext) · ALSA · NTP      │
 ├──────────────────────────────────────────────────────────────────────────┤
 │  boot.img = the tablet's own kernel 3.10 + TWRP ramdisk + desk.sh/hw.sh   │
 │  (modem, Wi-Fi, audio firmware reused from the stock /system partition)   │
 └──────────────────────────────────────────────────────────────────────────┘
```

| Problem | What TabTop does |
|---|---|
| **Mainline Linux has no display driver for this chip** (Adreno 304 / MDP3) | Keep the vendor kernel, which drives the panel, Wi-Fi and audio, and run a normal Linux userland on top of it from `/data`. The boot image reuses the stock kernel byte for byte. |
| **The panel is 800×1280 portrait; a laptop is landscape** | X renders landscape and the stock rotation code took 40 ns per pixel, 85% of the X server's CPU. [`shadowneon.c`](linux/display/shadowneon.c) replaces it with NEON 8×8 transposes in cache-sized blocks on a separate thread, then flips between the two framebuffer pages at vsync: **10× faster and no tearing.** |
| **Every GTK app loaded a 145 MB LLVM library** to probe for OpenGL | `GDK_GL=disable`, GLX off in Xorg, and the built-in apps written in Rust + Slint, which draws in software into a 16-bit buffer and sends only the changed rectangle. |
| **A window manager, compositor, panel and dock are four processes** | [`mshell`](linux/shell/src) is all of them in one 4,000-line C program that uses no CPU when nothing moves. |
| **The 3.10 kernel has no Bluetooth socket layer** | [`btd`](linux/bluetooth/btd) runs BTstack in userspace, talking to the WCN3620 over the Qualcomm SMD channels. |
| **Wi-Fi's nl80211 path fails to associate** | wpa_supplicant uses the older `wext` driver, which works. |

Deeper write-ups: [How it works](docs/HOW-IT-WORKS.md) · [Performance profile](docs/PERFORMANCE.md) ·
[Display pipeline](docs/DISPLAY.md) · [App toolkit decision](linux/apps/DECISION.md) · [Research](docs/research/)

## Supported devices

| Device | Track 1 debloat | Track 2 Linux desktop |
|---|---|---|
| **Lenovo Yoga Tab 3 10 (YT3-X50M)**, Snapdragon 212 | 🧪 | ✅ runs from RAM via `fastboot boot` · [device notes](devices/lenovo-yt3-x50m/) |
| **Lenovo Yoga Tab 3 10 Wi-Fi (YT3-X50F)**, Snapdragon 212 (1 GB) | 🧪 | ✅ works (standalone `boot` flash verified, ~75 MB idle RAM) · [device notes](devices/lenovo-yt3-x50f/) |
| Lenovo Yoga Tab 3 10 (YT3-X50L), Yoga Tab 3 8 (YT3-850F/L/M), same chip family | 🧪 | 🧪 should be close: same SoC, untested |
| **Any Android tablet with USB debugging** | 🧪 | ❌ needs a port: [PORTING.md](docs/PORTING.md) |

✅ works on a real device · 🧪 expected to work, not yet confirmed: the Track 1 scripts are new, so the first
reports will set these. [Tell us how it went](https://github.com/iboondk/tabtop/issues/new/choose).

Got it running on something else? Add a folder under [`devices/`](devices/) and it goes in this table.

## Roadmap

What's done is above. What's next, roughly in order:

- [ ] **Boot standalone.** Flash the boot image so the tablet starts the desktop on its own, with Android's recovery kept for rescue. No computer needed after install.
- [ ] **One-command installer** for Track 2, with the checks from `PROMPT.md` built in.
- [ ] **Bluetooth keyboards, mice and headphones.** Scanning works; pairing, HID and audio are next.
- [ ] **Sleep and battery.** Suspend on lid/power key, deeper CPU idle states (currently disabled by the stock command line).
- [ ] **A lighter, faster browser path**, and keeping common apps resident so they open in under 50 ms.
- [ ] **More tablets**: the Yoga Tab 3 8 family first, then other Snapdragon 2xx/4xx tablets via [PORTING.md](docs/PORTING.md).
- [ ] **Track 1 lists for more brands** (Samsung, Huawei, Amazon Fire, Lenovo), contributed from real devices.
- [ ] Translations of this README.

## Safety and going back

| You did | To undo |
|---|---|
| **Track 1** | `debloat/tools/restore.sh debloat/backups/<run>` (or `--all`), then reboot. |
| **Track 2, tested with `fastboot boot`** | Nothing to undo: reboot and Android comes back. Your data partition holds `/data/alpine`; a factory reset removes it. |
| **Track 2, flashed** | `fastboot flash boot backup/boot.img` with the stock image you backed up in step 2. |

The bootloaders, modem and calibration partitions are **never written** by anything in this repo. Read
[SAFETY.md](SAFETY.md) before Track 2.

## Questions people ask

**Is this macOS?** No. It's Linux with a desktop designed to feel like a Mac laptop: menu bar, dock, windows,
the shortcuts you'd expect. It is not affiliated with or endorsed by Apple, and it runs no Apple software.

**Will it brick my tablet?** Track 1 can't: it only toggles packages, and restores them. Track 2 is tested from
RAM before anything is written, and the partitions that can actually brick a Qualcomm device are never touched.

**Can I go back to Android?** Yes, see [Safety](#safety-and-going-back).

**Does it run Chrome, Office, games?** Not today. There's no GPU acceleration and 2 GB of RAM, so the apps are
built to be tiny. The browser is NetSurf, which handles simple and text-first sites well. Heavy web apps are slow.

**Why not postmarketOS?** It's the right long-term answer, and the research is in [docs/research](docs/research/).
On this chip, mainline Linux has no display or GPU support yet, so the vendor kernel was the only way to get a
working screen today.

**My tablet isn't on the list.** Track 1 works on it. For Track 2, see [PORTING.md](docs/PORTING.md).

## Contributing

The most useful contributions, in order: a **device folder** (Track 1 list or a Track 2 port), a **bug report from a
real tablet** with `ram.sh` output, and fixes to the roadmap items. See [CONTRIBUTING.md](CONTRIBUTING.md).

## Contributors

| | |
|---|---|
| **[@iboondk](https://github.com/iboondk)** | Creator. Owns the tablet, set the goals (desktop not tablet, 350 MB budget, Mac-laptop feel) and drove every decision. |
| **[Claude](https://claude.com/claude-code)** (Anthropic) | Co-author. Hardware bring-up, the display path, mshell, the apps and the measurements, built with Claude Code. Credited on each commit as `Co-Authored-By`. |

## License

[MIT](LICENSE) for everything written here. Third-party pieces keep their own licenses: see [NOTICE.md](NOTICE.md).
Firmware and kernel come from your own tablet and are never redistributed.
