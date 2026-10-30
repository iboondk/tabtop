# Display pipeline (Yoga Tab 3, MSM8909 / MDP3): what runs, how fast, how to use it

Date: 2026-10-16. Everything below was **measured on the device** unless it is marked *estimate*.
Sources: `linux/bench/` (C and shell). Binaries: `linux/bench/ (built on the tablet)`. Device copies: `/data/alpine/root/perf/`.

## TL;DR

The desktop still runs on **Xorg** (fbdev + ShadowFB + `Rotate CW`, depth 16), so openbox, tshell, GTK and every X11
app work unchanged. The slow part was the step that turns X's landscape screen into the portrait panel. It is now
done by `libshadowneon.so` v2, preloaded into Xorg:

1. **Faster rotation kernel.** NEON 8x8 transposes in 256x32 cache blocks, plus software prefetch of the source
   lines. Cost per pixel: 38–40 ns stock, 4.9–5.1 ns in v1, **3.3 ns in v2** (rot3.c, into the real fb).
   Inside the live Xorg it is 3.7–3.9 ns. A full 1280x800 frame takes 3.3–4 ms; a 1000x700 window takes 2.3–2.7 ms.
2. **Rotation moved off the X thread.** X only records the damaged rectangles (microseconds) and goes back to
   input and clients. A render thread named `shadowneon`, on another core, does the rotation.
3. **Tear-free double buffering.** The fb holds exactly 2 pages (800x2560 virtual, 4096000 bytes). The thread
   rotates into the hidden page and flips with `FBIOPAN_DISPLAY`. On this MDP3 video-mode panel the pan writes the
   DMA address and returns exactly at the next start-of-frame (`pantime.c`: return time = time to vsync, period
   16.6666 ms). So the other page is free once the call returns. Measured: no tearing by construction, and the
   scanned-out page matches X pixel for pixel (`fbcheck`).
4. **Vsync-deadline scheduling.** The vsync phase is known from every pan return. A frame starts at
   *next vsync − budget* (budget = 1.5 ms + 1.25 × recent rotate time, clamped to 2.5–8 ms), so damage that keeps
   arriving joins the next frame. Damage→scanout during a continuous scroll fell from **27 ms to 11–18 ms**.
5. Every pan is also the "commit" the DSI panel needs. `fbpan` is only needed before X starts, or after the
   display has been powered off.

### Results (1000x700 GTK window, test display :1 unless marked live)

| | stock Xorg | v1 (previous stage) | **v2 flip (default)** | v2 thread | v2 sync |
|---|---|---|---|---|---|
| rotate cost | 38–40 ns/px | 4.9–5.1 ns/px | **3.7–3.9 ns/px** | 3.8–4.0 | 3.7–3.8 |
| window drag, settle per move (X done) | 35.2 ms (≈28 fps) | 6.8 ms | **2.9 ms** | 2.8 ms | 5.9 ms |
| drag: Xorg CPU for 120 moves | 4130 ms | 710 ms | **290 ms main + 340 render** | 290 + 350 | 600 |
| text-view scroll, fps (app-paced at ~59.5) | 38.8 (max stall 256 ms) | 54.7 | **54.6** | 54.7 | 54.9 |
| scroll: Xorg CPU for 180 frames | 4880 ms | 2080 ms | **1450 main + 500 render** | 1430 + 530 | 1930 |
| full-screen update: X thread blocked | ~40 ms *(est. from ns/px)* | 6.3 ms (rotate) | **0.8 ms** | 0.8 ms | 2.5–4.6 ms |
| full-screen update: request → scanout start | ~40 ms *(est.)* | 7.1 ms | med 13–16, p90 20–22 ms | 5.5 ms | 4.7 ms |
| small update (300x40): request → scanout start | – | 0.14 ms | med 9.3, p90 15.3 ms (vsync wait) | 0.15 ms | 0.14 ms |
| tearing | yes | yes | **no** | yes | yes |

Live desktop :0 (wallpaper, tshell, live openbox config; the scroll window is maximized to 1280x760):

| live :0 | stock | v2 sync | **v2 flip** |
|---|---|---|---|
| drag 1000x700, per move | 40.3 ms, 120 moves in 4862 ms (24.7 fps) | 7.9 ms (max 17.3) | **5.5 ms (max 6.7)**, 120 frames in 2001 ms |
| drag: Xorg CPU | 4530 ms | 890 ms | **520 main + 360 render** |
| drag: damage → scanout start (shim stats) | – | – | 13.6 ms avg |
| scroll 180 frames | 25.3 fps, max stall 538 ms, Xorg 7530 ms | 53.7 fps, Xorg 2340 ms | **53.8 fps, Xorg 1790 main + 890 render**, damage→scanout 15.6 ms avg |
| idle CPU, every Xorg thread, 10 s | – | – | **0 ms** (no polling) |
| Xorg RSS | – | – | 17.1 MB (16.7 MB before this stage) |

### Input-to-photon (estimate built from the measured parts)

touch report (hideep, *~8 ms est.*) + kernel → libinput → X dispatch (~0.3 ms, XSync round trip 0.1 ms) + WM/app
reaction (openbox move: X done in 2.9–5.5 ms) + **damage → scanout start (measured: flip 9–14 ms avg,
thread/sync 0.2–3 ms)** + panel scan to the pixel (0–16.7 ms, avg 8.3 ms):

- **flip: ~27–35 ms on average for a drag**, about one frame more than a tearing path;
- thread / v1 sync: ~19–25 ms, but tearing;
- stock: 60–80+ ms, and it stalls once input queues behind 40 ms frames.

So flip trades ~8–10 ms of average latency for no tearing and a free X thread. If tearing bothers you less than
latency, `echo thread > /data/alpine/etc/display-mode` and restart the desktop.

## How it is started (persistent)

- `/data/alpine/start-x.sh` (Mac copy `linux/display/start-x.sh`, identical) reads **`/data/alpine/etc/display-mode`**.
  It contains `flip` (default), `thread`, `sync` or `stock`. `DISPLAY_MODE=...` in the environment overrides
  the file for one start. It then starts Xorg with `LD_PRELOAD=/usr/local/lib/libshadowneon.so
  SHADOW_NEON_MODE=<mode>`, or with nothing preloaded for `stock`.
- **Automatic fallbacks**, logged to `/data/alpine/var/log/display-fallback.log`:
  - If Xorg does not answer within 10 s, it is killed and restarted in `stock` mode.
  - About 5 s after the session is up, `fbcheck` compares the page the panel scans out with X's root image. If
    it fails twice, the whole session restarts once in `sync` mode.
  - Inside the library: any rotation, bpp or size mismatch keeps the stock code. A missing second page, or a
    page moved by someone else, gives a full repaint. Pans failing (panel powered off) make it back off with no
    busy loop, and it repaints when the display comes back.
- The boot path is unchanged and needs **no new boot image**: desk.sh → `chroot /data/alpine /bin/sh /start-x.sh`.
  Everything lives under /data/alpine.
- `/root/fbpan <yoffset|cur> [bpp]` now keeps the 2 fb pages. `cur` re-commits whatever page is shown.
  **While X is running, use `fbpan cur 16`, never `fbpan 0 16`.** `fbpan 0` still works (the shim notices and
  repaints both pages), but it shows the possibly one-frame-old page until the next damage.
- Restart the desktop: `/root/ui/bin/restart-desktop`, or `setsid sh /start-x.sh` inside the chroot. Tested 6
  times this stage (flip, sync, stock, flip via restart-desktop, flip, flip). Each time: touch matrix intact,
  correct mode logged, visible page equal to X apart from the 20x20 software cursor.
- Rollback: `echo stock > /data/alpine/etc/display-mode` gives plain Xorg. `/usr/local/lib/libshadowneon-v1.so`
  is the previous library, `/start-x.sh.pre-flip` the previous script, `/root/fbpan.v1` and `/root/fbpan.c.v1`
  the previous fbpan.

## API summary for the next stages (UI, apps)

**Windows and drawing are unchanged: it is still X11.** Start apps as before (`DISPLAY=:0`, GTK3 with
`GDK_GL=disable`, openbox manages them). Nothing has to link against anything new. What changed is only how
X's pixels reach the panel.

### Rules that keep it at 60 fps

- Damage is what costs: each damaged pixel is rotated (3.8 ns/px) once per page. Redraw only what changed, and
  avoid full-screen repaints for small changes (for example a clock: invalidate the clock rectangle, not the window).
- Opaque copies and fills are cheap on the X side (pixman 565 copy 0.8 ms and fill 0.55 ms per full screen).
  **Full-screen alpha blending is the expensive operation** (8.5 ms OVER argb→565 per full screen). Use pre-rendered
  pixmaps or small regions for dims, shadows and blur.
- On the X side, GTK3 creates a fresh server pixmap for every frame, so most of the per-frame X cost is
  page-faulting new memory (fills and copies in the profile). This is fine at 1000x700. Very large windows that
  animate continuously cost ~8 ms of X time per frame. A caching malloc in Xorg (mimalloc) saved 17% of that but
  added 8 MB RSS, so it is not enabled.
- Animations: pace them to the panel using the frame clock below, rather than a free-running 16 ms timer. GTK's
  own ~59.5 Hz clock beats against the 60.0 Hz panel and loses ~4% of frames: 173–178 presented per 180 ticks.

### Frame clock and stats page: `/tmp/.shadowneon` (inside the chroot), 4 KB, read-only for clients

```c
struct sn_stats {                 /* read with the seqlock: retry while seq is odd or changed */
  volatile uint32_t seq; uint32_t version /* 2 */, mode /* 0 orig 1 sync 2 thread 3 flip */, front;
  uint64_t frames;                /* frames presented since X start */
  double last_flip_ms;            /* CLOCK_MONOTONIC ms: start of scanout of the last frame (= a vsync in flip mode) */
  double last_damage_ms, last_rotate_ms, last_latency_ms;
  uint64_t rotated_px; double rotate_ms_total, latency_ms_total;
  uint32_t fallbacks;
  double period_ms;               /* measured vsync period, 16.6666 */
};
```

- The next vsync is `last_flip_ms + k * period_ms`. To present a frame at vsync V, the X drawing for it must be
  finished by about V − 3..6 ms (the budget is the 2.5–8 ms above, and grows with the damaged area).
- Example reader: `snstat.c`. Run `snstat -v` for a readable dump (mode, page, frames, averages, vsync period).
- Measuring tools: `frametime` (request → scanout latency per size), `livetest.sh` (drag + scroll on :0),
  `abtest2.sh [lib] [modes]` (all modes A/B on a temporary :1), `trace1.sh` (per-frame scheduler trace,
  `SHADOW_NEON_TRACE=1`).

### Verifying what is really on the panel

- `fbcheck` (`/usr/local/bin/fbcheck`, run with `DISPLAY=:0`) compares the page being scanned out with X. Exit 0
  means fine. The software cursor (20x20) is expected to differ.
- Screenshots: `build/ui/shot.py` and `build/apps/tools/shot.sh` now read the **visible** page (from
  `/sys/class/graphics/fb0/pan`). Their old versions read page 0 and can show a frame-old or stale image in
  flip mode; they are kept as `*.pre-flip`. `xshot.py` and `xwd` read X directly and are unaffected.

### Screen off / on (for a future power button)

`echo 4 > /sys/class/graphics/fb0/blank` (outside the chroot) powers the panel off. The kernel then refuses pans
(EPERM), and the shim backs off: measured Xorg CPU stays near idle under X activity. To turn it back on:
`echo 0 > /sys/class/graphics/fb0/blank; chroot /data/alpine /root/fbpan cur 16`. The next damage repaints both
pages. This was verified: the visible page matched X after unblank. A brightness-only "screen off"
(`lcd-backlight/brightness` = 0) keeps the pipeline running.

## Options evaluated (task a–d), by measurement

| option | verdict | numbers |
|---|---|---|
| (a) NEON rotating blit, dirty rects, double-buffered with FBIOPAN flips | **done** (as an Xorg preload, not a new driver: same effect, no driver rebuild) | above |
| 64-byte write bursts into the write-combined fb (task d) | **no gain**: 32/64/128-byte contiguous-row stripes were 2–18% *slower* than 16-byte tile stores | rot3.c: 4.88 (tiles) vs 4.98 / 5.33 / 5.68 ns/px |
| source prefetch | **adopted**: 4.88 → 3.26 ns/px. 32 parallel row streams defeat the A7 hardware prefetcher | rot3.c |
| never read the fb | done. Only the self-calibration at X start reads ~1 in 15 pixels of the first few updates | fb reads are 99–245 MB/s (uncached) |
| (b) MDP3 PPP hardware rotation (`MSMFB_BLIT`, `MDP_ROT_90`) | **rejected**: 6.7 ms per full frame vs 3.3–4 ms NEON. Its only advantage (0.1 ms CPU) is moot now that rotation runs on an otherwise idle core. It would also need X's shadow in an ION buffer plus cache cleans | profile stage: ppptest/iontest |
| (c) replace X with a custom compositor | **not needed**: X now holds 60 fps for drags and scrolls with ~0.3 ms of X-thread display cost per frame. The remaining cost is GTK and X rendering, which a new compositor would not remove for GTK apps | above |
| (d) 16 vs 32 bpp | **16 bpp**: 32 bpp doubles every rotated byte, and 800x1280x4 = 4096000 bytes = the whole fb memory, so **32 bpp leaves no second page: no tear-free flipping** | smem_len 4096000 |
| front-buffer "beam racing" for small updates (would remove the ~8 ms vsync wait while staying tear-free) | **not done**: needs the scanline position relative to the pan return and the DMA prefetch depth. The panel exposes no timing in sysfs, and tearing cannot be verified without looking at the glass | future, needs a camera check |

## Known limits and next steps

- GTK animations are paced by GTK's free-running ~59.5 Hz timer, so ~4% of frames are coalesced at vsync (a
  micro-stutter about every 0.5–1 s). Fix: a tiny helper that implements `_NET_WM_FRAME_DRAWN` /
  `_NET_WM_FRAME_TIMINGS` from the frame clock above (send FRAME_DRAWN when the shim *takes* a frame, so app
  rendering overlaps the flip). This needs WM cooperation (`_NET_SUPPORTED`) and is the next step for perfectly
  smooth GTK scrolling.
- tshell animations should use `last_flip_ms`/`period_ms` for their timers (UI agent).
- If a future kernel gets SysV IPC, MIT-SHM image uploads become ~1 ms instead of 6.8 ms per full screen (profile F10).
- Software cursor: X draws a 20x20 cursor sprite into the shadow. It is cheap (0.005 ms rotate), and touch
  users rarely see it.

## Files

| file | purpose |
|---|---|
| `shadowneon.c` | **the display path**: Xorg preload, NEON rotation, render thread, double buffering, deadline scheduling, stats page (build line in its header) |
| `bin/libshadowneon.so` | deployed build (md5 bcea9279d070962177f71a0849e929ae) = `/data/alpine/usr/local/lib/libshadowneon.so`. `bin/libshadowneon-v1.so` is the previous one |
| `../x11/start-x.sh`, `../x11/fbpan.c` | session start with mode file and fallbacks; fbpan that keeps 2 pages (`cur`) |
| `fbcheck.c`, `snstat.c` | panel-vs-X verifier; stats page reader (`/usr/local/bin/`) |
| `frametime.c`, `gtkscroll.c`, `abtest2.sh`, `livetest.sh`, `trace1.sh`, `profscroll.sh` | latency, drag and scroll benchmarks, mode A/B on :1, scheduler trace, PC profile during scroll |
| `pantime.c` | proves FBIOPAN returns at the next start-of-frame (synchronous, safe for flipping) |
| `rot3.c` | rotation kernel variants (bursts, prefetch, block shapes) into the hidden page |
