# Notes for coding assistants

This repo turns old Android tablets into desktop computers. Users usually reach it through `PROMPT.md`.

## Map

| Path | What |
|---|---|
| `debloat/tools/` | Track 1. `ram.sh`, `scan.sh`, `disable.sh`, `restore.sh`, `tune.sh`. Bash + adb only. |
| `debloat/lists/` | Shared package lists. One package per line, `#` comments. |
| `linux/boot/` | `make-boot.py` (stock kernel + TWRP ramdisk + `desk.sh`/`hw.sh`), `bootlib.py` (boot.img v0 and cpio). |
| `linux/display/` | `start-x.sh`, `xorg.conf`, `shadowneon.c` (NEON rotation + page flip shim preloaded into Xorg), `fbpan.c`. |
| `linux/shell/` | `mshell`: window manager, compositor, menu bar, dock, Launchpad-style launcher, search, Control Center. C, Xlib. |
| `linux/apps/` | 15 apps in Rust + Slint on a tiny X11 backend (`rs/tkit`). See `README.md` and `DECISION.md` there. |
| `linux/ui/`, `linux/hooks/` | `/root/ui` on the tablet: app registry, shared state, hardware hook scripts (Wi-Fi, Bluetooth, volume...). |
| `linux/bluetooth/` | `btd`: BTstack over the Qualcomm SMD channels (the 3.10 kernel has no HCI transport). |
| `linux/bench/`, `linux/tune/` | The benchmarks behind every number in the README. |
| `devices/<model>/` | Per-device notes, lists and status. |

## Rules

- **Never write** `sbl1`, `rpm`, `tz`, `aboot`, `modem`, `modemst1`, `modemst2`, `fsg`, `persist`, `devinfo` or
  their `*bak` copies. Only `boot` may be flashed, and only after `fastboot boot` of the same image worked.
- Test boot images with `fastboot boot` first, always.
- Debloat with `pm disable-user --user 0` through `debloat/tools/disable.sh`, never `pm uninstall`, so the undo works.
- Don't leave large files in `/data/alpine/tmp` on the tablet; it shares the data partition (a 7.7 GB pile of
  screenshot frames once filled it).
- Measure on the device before claiming a speed-up. The README's numbers all come from `linux/bench/`.
- Keep apps small: the budget is ~5 MB RSS per app and redraw only damaged rectangles (each damaged pixel is
  rotated, ~3.8 ns/px). Full-screen alpha blending costs 8.5 ms per frame; avoid it.
- Don't commit personal data: Wi-Fi names or passwords, serial numbers, Bluetooth or MAC addresses.
