# App toolkit decision

Measured on the real tablet (Snapdragon 212, 4x Cortex-A7, Xorg fbdev 16 bpp, no GPU).
The test is a hello window with 20 labels, a switch and a slider. RSS comes from
/proc/self/status about 1.5 s after the window is mapped. "Ready" is the time from exec to map (or first frame).

| Stack | RSS | Ready | Notes |
|---|---|---|---|
| Python 3.14 + PyGObject + GTK 3.24 | **40 MB** | **1.7 s** | Needed old gdk-pixbuf (see below) and a mime cache |
| C + GTK 3.24 (gcc on device) | 25 MB | 0.71 s | Same theme path as the shell's CSS |
| **Rust + Slint 1.18 software renderer, custom X11 backend** | **4.9 MB** | **0.09 s** | Static Rust, dynamic musl, x11rb PutImage RGB565 |

**Decision: Rust + Slint** for every app. It wins clearly on RAM (about 5x lower than C/GTK and 8x lower than
Python/GTK) and on startup. The UI is declarative (`.slint`), which made building about 14 apps practical.

## How it works
- `rs/tkit` is a tiny Slint platform. Slint's `MinimalSoftwareWindow` renders into an RGB565 buffer, and only
  the dirty region goes to the X window with `PutImage`. x11rb is pure Rust, so there is no libX11/xcb.
  Touch arrives as core pointer events from libinput and maps to Slint pointer events, so Flickable drag-scroll works.
  svkbd keys arrive as KeyPress and go through a keysym-to-text table. Timers and cross-thread wakeups use poll() on the X fd plus a pipe.
  Nothing animates unless asked, and the app sleeps in poll() when idle.
- `rs/tkit/ui/ios.slint` is the shared iOS-26-style component set. Colors, radii and sizes come from
  `/root/ui/design-tokens.json` ("TabletOS Glass"): grouped inset sections, rows, switches, segmented control,
  sliders, sheets, alerts, sidebar items, nav bar, toasts and line icons drawn as Slint `Path`s.
- Appearance is shared with the shell through `/root/ui/state/appearance` (`dark`/`light`; apps poll it every 2 s).
  `/root/ui/state/text_scale` holds the text size and `/root/ui/state/clock24` the 24-hour setting.
- Fonts: Inter Variable (system), with weights working. Mono text uses DejaVu Sans Mono. Fonts are loaded through fontconfig (Slint/fontique).

## Build pipeline (Mac, very slow internet, Homebrew rustc only)
- Homebrew rustc 1.95 cannot use the official `rust-std` (version string mismatch). So `-Z build-std` rebuilds std
  from Homebrew's bundled rust-src (`RUSTC_BOOTSTRAP=1`). Only the musl `self-contained` crt/libc objects come from the
  official armv7 rust-std tarball.
- There is no ELF linker on the Mac, because Homebrew has no macOS 12 bottles. `tools/devld.py` is the linker: it ships the
  (LTO'd, small) objects to the tablet, links with the device gcc against the device musl and libfontconfig, and pulls the binary back.
- Build: `cd rs && RUSTC_BOOTSTRAP=1 cargo build --release` (`.cargo/config.toml` has everything else).

## GTK notes (for the browser/doc viewer, and in case GTK is ever used)
- Alpine 3.24 gdk-pixbuf loads images through glycin, which needs bwrap user namespaces. Kernel 3.10 has none, so GTK
  aborted on its first PNG icon. Fix: `/opt/apps/common/lib/libgdk_pixbuf-2.0.so.0` from Alpine 3.22 (png and jpeg built in)
  plus `loaders.cache`. GTK apps run with `LD_LIBRARY_PATH=/opt/apps/common/lib GDK_PIXBUF_MODULE_FILE=...`.
- `update-mime-database /usr/share/mime` had never run, and resource PNGs also failed without it. It has now been run.

## Later changes
- **macOS direction** (user request): apps are normal resizable windows, 900x600 by default and centered, with `TK_MAXIMIZED=1` to override.
  They use compact macOS metrics (15 px body text, 36-40 px rows/targets, 8-12 px radii) and Ctrl shortcuts: Ctrl+Q/W quit, and per app Ctrl+N/O/S...
  An in-app clipboard serves Ctrl+C/V. Each app has a `menus.json` for the global menu bar.
- **Input workaround:** with the shell's openbox config, managed windows got no core ButtonPress events. This was verified with XTest
  clicks on a bare Xlib window and on GTK, while override-redirect windows did get them. tkit therefore selects XInput2 raw button/motion events on the root,
  hit-tests the window under the pointer against its own frame, and feeds Slint from those. Core button events are ignored when XI2 is
  available (`TK_NO_XI2=1` disables this).
- **Rendering:** X scanlines are padded to 32 bits, so 16 bpp dirty rectangles are aligned to even x and width (odd widths gave BadLength).
  Drop shadows were removed, because they left artifacts with partial repaints.
- **Browser:** NetSurf GTK3 uses 38 MB RSS on a simple page and renders CSS well. Dillo uses 10 MB but renders poorly. NetSurf was chosen.
