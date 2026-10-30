# linux/: the TabTop desktop

| Folder | On the tablet | What |
|---|---|---|
| [`boot/`](boot) | boot image | `make-boot.py`, `desk.sh` (mount + chroot), `hw.sh` (tuning, Wi-Fi, audio, NTP, Bluetooth), `speaker-on.sh` |
| [`alpine/`](alpine) | `/data/alpine` | `fetch.py` (Alpine armv7 packages without `apk`), package lists |
| [`display/`](display) | `/start-x.sh`, `/etc/X11`, `/usr/local/lib` | X startup with fallbacks, `shadowneon.c`, `fbpan.c`, `fbcheck.c` |
| [`shell/`](shell) | `/root/shell` | mshell sources, generated artwork, start scripts |
| [`apps/`](apps) | `/opt/apps` | 15 Rust + Slint apps and their tools |
| [`ui/`](ui), [`hooks/`](hooks) | `/root/ui` | app registry, shared state, design tokens, hardware hook scripts |
| [`bluetooth/`](bluetooth) | `/root/bt` | `btd` (BTstack over SMD) and `btctl` |
| [`tshell/`](tshell) | `/root/ui/bin` | the earlier tablet-style shell, kept as the fallback |
| [`bench/`](bench), [`tune/`](tune) | `/root/perf` | every benchmark behind the README's numbers |

Install: [docs/INSTALL.md](../docs/INSTALL.md). `install-desktop.sh` copies these folders to the tablet and builds them there.

Many helper scripts here talk to the tablet with `adb`. They use `adb` from your `PATH` (or `$ADB`), and honour
`ANDROID_SERIAL` when more than one device is connected.
