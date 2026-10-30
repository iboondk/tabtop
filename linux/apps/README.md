# TabletOS apps

The built-in apps are Rust + Slint (software renderer) on a tiny X11 backend. See DECISION.md for the measurements.
They follow a macOS look: normal resizable windows, sidebar + content layout, compact controls (≥36 px), and Ctrl standing in for Cmd.

| id | Name | Notes |
|---|---|---|
| settings | System Settings | Wi-Fi (wpa_cli scan/join/forget, IP/signal details), Bluetooth status, Display (brightness, light/dark, text size), Sound (RX3/RX1/RX2 digital volume via `amixer cset`), Battery, General (About, Software Update stub, Storage), Date & Time (TZif zones, 24 h, manual set, NTP). Accepts `about`/`update`/`storage`/`<page>` as an argument. |
| activity | Activity Monitor | /proc every 2 s, per-core CPU, memory pressure, sorting, search, quit/force quit |
| files | Finder | Places, grid/list, open with app, new folder, rename, copy/move/paste, ~/.Trash |
| texteditor | TextEdit | open/save/save as, mono/wrap, font size, Ctrl+N/O/S |
| notes | Notes | ~/Notes/*.txt, autosave, search |
| calendar | Calendar | month grid, local events |
| calculator | Calculator | basic + scientific, keyboard input |
| clock | Clock | world clock, alarms (`clock --alarmd` helper runs only while an alarm is on), stopwatch, timer |
| photos | Photos | ~/Pictures grid (DCT-downscaled thumbnails), viewer |
| preview | Preview | PDF via `mutool draw` (page on demand), images |
| music | Music | ~/Music, mp3/ogg/flac/wav decoded in-process → `aplay` |
| browser | Browser | NetSurf GTK3 wrapper + start page |
| terminal | Terminal | st wrapper |
| screenshot | Screenshot | PNG to ~/Pictures + preview card |
| power | Power | lock / restart / shut down dialog |

On the tablet each app lives in `/opt/apps/<id>/`, which holds the binary, `run` (the exec used by `/root/ui/apps.json`), `README`, `menus.json` (the File/Edit/... menus for the global menu bar; `key:` actions send that key combo to the app window) and `src/`.

Shared state (also read by the shell) lives in `/root/ui/state/`: `appearance` (dark/light), `text_scale`, `clock24`, `tz`, `volume`, `device_name`.

## Build and deploy (from the Mac)
```
cd rs && RUSTC_BOOTSTRAP=1 cargo build --release        # links on the tablet through tools/devld.py (adb)
tools/deploy.sh settings files ...                      # push to /data/alpine/opt/apps/<id>/
tools/registry.py                                       # merge apps.json + install icons
tools/shot.sh out.png                                   # framebuffer screenshot
tools/dev.sh run "/opt/apps/settings/run"              # start an app on the tablet's X display
tools/install.sh pkg...                                 # install Alpine packages (extracts .apk files on the device)
python3 tools/make_icons.py icons                       # regenerate 128 px icons
```
Shared code: `rs/tkit/src` (platform, sys helpers, time) and `rs/tkit/ui/ios.slint` (components + theme from the design tokens).
