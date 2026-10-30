# Yoga Tab 3 (MSM8909) UI performance profile

Date: 2026-10-16. The device was running live: the stock 3.10.49 kernel, the Alpine 3.24 chroot, Xorg 21.1.25 with fbdev, ShadowFB and `Rotate CW` at 16 bpp, openbox and tshell.
Every number below was **measured on the device** unless it is marked *estimate*. The benchmark sources are in this directory. On-device copies are in `/data/alpine/root/perf/`.

## TL;DR

The UI is slow because of **one function**: xserver's `shadowUpdateRotatePacked` in libshadow. It is the generic per-pixel rotation that ShadowFB runs on every damaged pixel to turn the 1280x800 landscape screen into the 800x1280 portrait panel.

- It costs **38–40 ns per pixel**.
- It accounts for **84–86% of Xorg CPU** while you drag a window.
- Dragging a 1000x700 GTK window gives **~24–30 fps**, with Xorg pinned at 100% of one core.

The CPU, DDR, thermal and IO settings are **not** the problem. The device already runs flat out:
- performance governor at 1.267 GHz on all 4 cores;
- DDR bandwidth vote at maximum;
- no throttling (about 43 °C);
- eMMC reads at 138 MB/s.

I wrote a drop-in fix, `libshadowneon.so`, and measured it on a temporary second X server against the stock code (same harness, same window drag):

| 1000x700 GTK window dragged through openbox, 120 moves at 60 Hz | stock libshadow | **NEON shim** |
|---|---|---|
| rotate cost | 38–40 ns/px | **4.9–5.1 ns/px** (7.8x) |
| time to settle each move | 33.1 ms (p90 33.4) | **6.9 ms** (p90 7.1) |
| wall time for 120 moves (ideal 2000 ms) | 3975 ms (~30 fps) | **2001 ms (holds 60 Hz)** |
| Xorg CPU | 3870 ms | **720 ms** (−81%) |
| 640x428 window, time per move | 13.2 ms | **3.6 ms** |

The output is pixel-exact against X's own root image. The only differing pixels are the 20x20 software-cursor sprite, which `GetImage` hides.

The second-biggest problem: **every GTK app loads Mesa and LLVM at startup**. GDK probes GLX, which pulls in libGL, libgallium and the 145 MB `libLLVM.so`, and musl relocates all of it eagerly. Setting `GDK_GL=disable`:
- cuts `gtk_init` from ~350 ms to ~50 ms;
- brings the first frame from ~800 ms to ~520 ms;
- cuts **RSS per GTK app from 25.9 MB to 11.5 MB**.

Disabling GLX in Xorg cuts Xorg RSS from 21.1 MB to 6.4 MB and cold X start from 1.57 s to 0.98 s.

## 1. Measured baseline

### CPU / SoC state (live, nothing changed)
| item | value |
|---|---|
| cores online | 0-3 (4x Cortex-A7). No core_ctl and no cpu_boost module. msm_thermal core_control is enabled but `cpus_offlined` is empty |
| governor / frequency | `performance`, 1267200 kHz on all cores. time_in_state: 100% at 1.267 GHz |
| DDR bandwidth (devfreq `qcom,cpubw.32`) | governor `cpufreq`, cur = max = 4066 MB/s. Nothing to gain |
| gpubw / kgsl | bw_hwmon / msm-adreno-tz. Irrelevant: the GPU is unused |
| thermal | tsens 42–46 °C, xo 32 °C. No throttling observed |
| cpuidle | `msm_idle` reports only C0 (WFI) used. C1/C2 have 0 usage because of `lpm_levels.sleep_disabled=1` on the cmdline. Good for latency, bad for battery |
| scheduler | HMP enabled (meaningless on 4 identical cores). sched_latency 18 ms, min_gran 2.25 ms, wakeup_gran 3 ms |
| vm | swappiness 60, no swap. zram0 exists but is unused. min_free_kbytes 3135 |
| IRQs | everything is delivered to CPU0 (affinity mask f). Idle rates are 0/s for touch and i2c |
| load average | ~4.1 at idle, but this is **cosmetic**: 4 kernel threads sit in D state (`mdss_fb0`, `mdss_dsi_event`, `msm_rpm_smd_work`, `msm_mpm_work`). Real idle CPU is <1% |
| idle CPU of Xorg, tshell and openbox over 10 s | 0 ms each (no polling) |

### Memory bandwidth (`membw.c`, `rot2.c`, built with -O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4)
| test | result |
|---|---|
| memcpy, 16 MB, cached DRAM | 1322 MB/s (NEON copy: 1278) |
| memset / NEON store, 16 MB | 3508 MB/s |
| NEON read, 16 MB | 2095 MB/s |
| memcpy, 256 KB, L2-resident | 2521 MB/s |
| **fb0 mmap write** (memcpy RAM→fb) | **1453 MB/s**. NEON store reaches 3616 MB/s: the fb is write-combined, so writes are fast |
| **fb0 mmap read** | **99–245 MB/s**: uncached, so the CPU must never read the fb |
| full-frame rotate 1280x800→800x1280, scalar (the xserver loop shape) | 10–14 ms |
| full-frame rotate, NEON 8x8 tiles, column order | 9.1–10.4 ms (thrashes the cache) |
| **full-frame rotate, cache-blocked NEON (256x32 blocks) into fb** | **4.98 ms** (4.86 ns/px) |
| blocked NEON, 1000x704 rect / 400x304 / 1280x48 / 48x48 | 3.54 / 0.32 / 0.14 / 0.005 ms |

### Display path
| item | value |
|---|---|
| panel | boeNT35523B 800p, **video-mode** DSI, driven by **MDP3** (`mdss_mdp3.panel=`). No partial update (pu_en=0), no dynamic fps |
| fb0 | 800x1280 16 bpp, stride 1600, smem 4096000 = exactly 2 pages, phys 0x83000000 |
| `FBIOPAN_DISPLAY` with `FB_ACTIVATE_VBL` | **blocks until vsync: 16.66–16.67 ms**. 60 pans took 999.8 ms, so the panel runs at **60.0 Hz** |
| double buffering (`fliptest`) | `yres_virtual=2560` accepted (12 ms). Pans alternate between pages and each is vsync-locked (16.67 ms). **True tear-free page flipping works** |
| current tearing | Xorg writes straight into the page being scanned out, so tearing is inherent to the current setup |
| **MDP3 PPP hardware rotation** (`MSMFB_BLIT`, `MDP_ROT_90`) | **works.** Correct orientation was checked at the corners. Full frame: 6.6–6.8 ms wall but **0.1 ms CPU**. 400x304 rect: 0.9–1.1 ms. Sources tested: fb page 2, and an ION system-heap buffer (cached or uncached) |
| ION cached buffer | CPU memset 3490 MB/s, clean_caches on 2 MB: 0.27 ms. Clean + blit full frame: 7.1 ms wall, 0.37 ms CPU |
| MDSS overlay pipes / MDP5 rotator | not present: this is MDP3, with no `/dev/mdss_rotator`. DMA_P scan-out cannot rotate, so the PPP blit is the only hardware rotation |
| per-blit kernel log spam | each PPP blit prints `mdp3_put_img ... fb mem buf` to dmesg (pr_info). It only goes to the log buffer: no serial console in /proc/consoles |

### X server
| item | value |
|---|---|
| **Xorg profile while dragging** (ptrace PC sampler `pcsample.c` and `pcresolve.py`; perf 7.x cannot open events on this 3.10 kernel) | **shadowUpdateRotatePacked 84–86%**, fbBlt 6%, musl memcpy and other libc ~6–11%, pixman ~1% |
| override-redirect window move with XSync | 640x400: median 1.9 ms, p90 14 ms. 1000x700: median 22–28 ms (~40 moves/s) |
| managed GTK window drag through openbox (`dragmanaged.sh` and `dragm.c`) | 1000x752: **41 ms per move, Xorg at 100% CPU** (live :0). 1000x700 on :1: 33 ms per move. See the TL;DR table |
| stock rotate cost inside Xorg (shim timing around the original) | 10.9–16.8 ms per update for 290–410 kpx, **38–40 ns/px** |
| MIT-SHM | advertised, but the **kernel has no SysV IPC** (no /proc/sysvipc). cairo-xlib and Imlib2 SysV SHM fails, so images go over the socket. The fd-passing SHM path is used by some clients: each use logs "Not using O_TMPFILE", 3394 lines so far, because 3.10 has no O_TMPFILE |
| XPutImage over the socket, 1280x800 16 bpp | 6.75 ms (289 MB/s). 640x400: 2.4 ms. 48x48: 0.10 ms |
| XGetImage, full screen | 12.2 ms |
| pixman (NEON active), 1280x800 | 565 copy 0.82 ms, 8888→565 3.6 ms, **OVER argb→565 8.5 ms**, OVER solid 6.0 ms, fill 0.55 ms, bilinear 0.6x scale 8.8 ms, nearest 3.4 ms |
| XSync round trip | 0.10 ms |
| GLX | Xorg loads libglx and maps libgallium. Xorg RSS **21.1 MB with GLX vs 6.4 MB without**. Cold start to first client **1.57 s vs 0.98 s** (`glxtest.sh`) |

### Applications (GTK3 3.24 / GLib 2.88)
| item | value |
|---|---|
| minimal GTK3 C window (`gtkhello.c`): time to first frame after main() | **750–870 ms**, of which gtk_init is 300–400 ms |
| same, with `GDK_GL=disable` | **gtk_init 36–67 ms, first frame 426–560 ms** |
| libraries mapped by a GTK app | 81 (default) vs 61 (`GDK_GL=disable`). The default set includes **libLLVM.so.22.1 (145 MB), libgallium, libGL, libepoxy** |
| GTK app RSS | **25.9 MB (default) vs 11.5 MB (`GDK_GL=disable`)** |
| exec + dynamic link of the 62 GTK libraries, no gtk_init | 50 ms |
| fontconfig init (fc-match) | 50 ms (30 conf.d files, 44 fonts, 20.6 MB of fonts, cache present) |
| profile of the rest (GL disabled) | ~47% stripped musl internals (relocation/string/malloc. mimalloc preload measured: **no gain**, +3 MB RSS), GTK CSS parsing ~15–20%, GLib hash tables, harfbuzz and freetype |
| `NO_AT_BRIDGE`, `GTK_A11Y=none`, `GSETTINGS_BACKEND=memory` | no measurable effect |
| icon themes | only `hicolor` is installed: **no Adwaita, no icon-theme.cache**, even though settings.ini sets `gtk-icon-theme-name=Adwaita` |
| openbox rc.xml | currently maximizes and undecorates every normal window (iPad style). Laptop-style windows need this changed, and that is exactly when the rotate cost bites |

### Memory (idle desktop, PSS)
| process | PSS |
|---|---|
| Xorg | 38.6 MB (includes GLX and gallium) |
| tshell | 21.9 MB |
| openbox | 7.3 MB |
| wpa_supplicant / st / Qualcomm helpers / adbd | 3.6 / 2.7 / 1.7 / 0.6 MB |
| **total user PSS** | **76 MB**. Anonymous + slab + kernel use is ~150 MB. "Cached" (1.68 GB) is reclaimable page cache |

With 7 GTK apps open at 25.9 MB each, the apps add ~180 MB. At 11.5 MB each they add ~80 MB, so the 350 MB idle budget only works with `GDK_GL=disable`.

### Storage / boot
| item | value |
|---|---|
| eMMC (QE63MB) sequential read, cold | 138 MB/s (1 MB and 4 KB blocks alike) |
| 145 MB file, cold | ~1.0 s |
| GTK app start, cold vs warm page cache | +170 ms cold. IO is not the bottleneck |
| userdata mount | ext4 `noatime,data=ordered`. mmc scheduler cfq, read_ahead_kb 128 |
| power-on to desktop | **not measured** (reboots are not allowed in this stage). *Estimate from the scripts:* start-x.sh contains ~10 s of fixed sleeps (1+4+1+2+2). It also starts tint2 and st only for ui-start.sh to kill them, and ui-start.sh re-copies themes and cursors on every boot. hw.sh runs in the background and does not block the desktop |

## 2. Root causes, ranked by impact

1. **Software 90° rotation in xserver's libshadow (`shadowUpdateRotatePacked`)**: 38–40 ns/px, 84–86% of Xorg CPU during any motion. A window drag tops out at 24–30 fps and Xorg (single-threaded) saturates one core, so input events queue up behind it. This *is* the "slow" feeling. Measured.
2. **GTK3 clients load Mesa, gallium and LLVM through GDK's GLX probe.** That adds ~300 ms per app start and +14 MB RSS per app, and Xorg's own GLX module adds +15 MB to the server. Measured.
3. **App launch is a cold exec every time.** Even with GL disabled, a trivial GTK window takes ~0.5 s of CPU on this core (theme CSS, fonts, GLib type system, musl relocation). The only way to make opening "instant" is to not start the process at that moment. Measured cost, *estimated* fix.
4. **Tearing.** The panel scans the same page Xorg writes into. Page flipping works and is vsync-locked, but nothing uses it yet. Measured capability.
5. **No SysV IPC in the kernel**, so image-heavy clients (photos, PDF preview, browser, Imlib2 wallpaper) push pixels through the socket at ~290 MB/s (6.8 ms per full screen). Measured.
6. **Boot-to-desktop has ~10 s of fixed sleeps and throwaway processes** in start-x.sh. *Estimated* from the script.
7. **Not causes** (measured, no headroom): CPU frequency, governor, DDR bandwidth vote, thermal, cpuidle latency, IO, idle CPU usage, memory pressure.

## 3. Fixes, ranked by expected gain per effort

| # | fix | expected gain | evidence | effort / risk |
|---|---|---|---|---|
| 1 | **Preload `libshadowneon.so` into Xorg.** In start-x.sh change the Xorg line to `LD_PRELOAD=/usr/local/lib/libshadowneon.so setsid nohup /usr/libexec/Xorg :0 ...`. The library is already staged at that path; source is `shadowneon.c` | rotate 7.8x faster; **window drag 33→6.9 ms per move (30→60 fps)**; Xorg CPU −81% | **measured** A/B on :1, pixel-exact | 1 line. Low risk: self-calibrates against the original on its first updates and falls back to the original for any mismatch, other bpp, or `SHADOW_NEON=0` |
| 2 | **`export GDK_GL=disable`** in start-x.sh before tshell and openbox start, so every app launched from tshell inherits it | **−300 ms per GTK app start, −14 MB RSS per app** | **measured** | 1 line. No risk: there is no usable GL on this device anyway; llvmpipe would be unusably slow |
| 3 | **Disable GLX in Xorg**: add `Section "Module" Disable "glx" EndSection` and `Section "Extensions" Option "GLX" "Disable" EndSection` to xorg.conf | Xorg RSS −14.7 MB; X cold start −0.6 s; clients stop finding GLX at all (Python GTK, netsurf) | **measured** (`glxtest.sh`) | config only. Risk: nothing on this device can use GL |
| 4 | **Keep apps resident.** tshell starts the common apps hidden (or keeps them after the first launch) and "opening" one just maps its window | open time 0.5–0.8 s → **<50 ms** (map + expose + rotate of ~1 Mpx is ~5–10 ms with fix 1) | *estimate*, built from measured parts | moderate (tshell + apps registry). Costs ~11 MB RSS per resident app with fix 2 |
| 5 | **Remove fixed sleeps from start-x.sh.** Poll `xdpyinfo`, or use `Xorg -displayfd`. Do not start tint2 and st just to kill them. Copy themes, cursors and settings once rather than on every boot | **−6 to −8 s boot-to-desktop** | *estimate* (script reading) | small |
| 6 | **Tear-free double buffering in the shim.** Rotate damage (this frame's plus the previous frame's) into the back page (yres_virtual 2560), then `FBIOPAN_DISPLAY` from a helper thread, because the pan blocks for up to 16.7 ms | no tearing, frames paced to vsync. Cost: +1x rotate of the previous frame's damage (~1–4 ms) | **measured** building blocks (flip works, vsync-locked) | medium. Needs care with the pan thread and fb mode setup at X start |
| 7 | **Move the rotation off the X thread**: a worker thread with NEON, or MDP3 PPP from a cached ION shadow | Xorg CPU for rotation drops to ~0.1–0.4 ms per frame. Latency is not better than NEON (6.7 ms PPP vs 5 ms NEON per full frame) | **measured** (iontest, ppptest) | medium–high. Only worth it once fixes 1–3 are in and something else becomes CPU-bound |
| 8 | **GTK theme and icons.** Make TabletGlass a small self-contained CSS instead of layering on Adwaita. Install the icon theme you reference, or set `gtk-icon-theme-name` to one that exists, and run `gtk-update-icon-cache` | CSS parsing is ~15–20% of startup: *estimate* −50–100 ms per app start; avoids icon fallback lookups | profile shares **measured**, gain *estimated* | small |
| 9 | **Avoid full-screen alpha in tshell animations.** Full-screen OVER argb→565 costs 8.5 ms; dims and blurs should use small regions, pre-rendered pixmaps or 565 SRC copies (0.8 ms) | keeps animations at 60 fps alongside rotation | **measured** pixman costs | small, UI agent |
| 10 | **Kernel `CONFIG_SYSVIPC=y`** (boot or flash decision for the main agent), **or** apps use the xcb-shm fd path | image uploads: 6.8 ms → ~1 ms per full screen (*estimate*: a 2 MB memcpy plus X-side copy) | socket cost **measured** | kernel rebuild, or app changes |
| 11 | `renice -n -10` Xorg (and `-5` tshell) | lower input latency while apps are starting on other cores | *estimate* | trivial |
| 12 | **Persist the CPU state explicitly in hw.sh**: performance governor, cpubw min. It is already the live state, but nothing in our boot scripts sets it. Later, for battery: ondemand or interactive with a high floor | no speed gain today; protects against a regression | **measured** state | trivial |
| 13 | Build flags `-O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard` for tshell and our C apps; static linking | small. Dynamic link of the full GTK stack is only 50 ms, and tshell idles at 0% with server-side XRender drawing | **measured** link cost | trivial |
| 14 | Replace X11 with a direct-framebuffer compositor (NEON rotate, page flip, PPP) | after fixes 1–3, a 1000x700 drag already sits at ~7 ms per frame with X11. The remaining gains (fewer copies, no socket) are real but small next to the rewrite cost | *estimate* | very high. **Not recommended now** |

**What fixes 1–3 together should give.** The 1000x700 window drag reaches 60 fps (measured). App start falls from ~0.8 s to ~0.5 s with RSS 11.5 MB per app (measured). Xorg falls from 38.6 MB to ~24 MB PSS (*estimate*: measured −14.7 MB RSS). Fix 4 is what makes apps feel instant.

**Remaining limits.** The hardware ceiling for full-screen redraws with rotation is about 5 ms rotate plus the pixman work. A full-screen alpha composite is 8.5 ms, so full-screen alpha animations top out around 60 fps with no headroom. Opaque scrolling and moving fit easily.

## 4. Changes made on the device during this work (all reported)

- **Sysfs tuning: none.** Everything was already at maximum; no live tuning changes were made.
- `echo 3 > /proc/sys/vm/drop_caches`, several times, for cold-cache measurements (harmless).
- Ran temporary second X servers on `:1` (same fbdev, no input devices) for the A/B tests. After each run, `:0` was fully repainted (`xdamage`) and the panel re-committed (`/root/fbpan 0 16`). The live `:0` server (pid 11177) was never restarted.
- **Incident 1, fixed:** the first version of `pcsample` used `PTRACE_ATTACH`, which left Xorg in a stopped state for about 2 minutes. It was resumed with `kill -CONT`. The tool now uses `PTRACE_SEIZE` + `PTRACE_INTERRUPT`, which send no signal.
- **Incident 2, fixed:** `apk add perf` worked, but perf cannot open events on this kernel. `apk del perf` then **deleted shared libraries that the tarball-installed userland needs**: libffi, xz-libs, libxml2, libncursesw, the python3 binary and others. Those packages had been unpacked from tarballs outside apk's database, the perf install claimed them, and the removal deleted them. I restored them with `apk add libffi xz-libs libxml2 llvm22-libs libelf libbz2 musl-fts libdw gdbm mpdecimal ncurses-terminfo-base libncursesw libpanelw readline sqlite-libs python3`. They are now in apk's world file, so they cannot be removed this way again. Verified afterwards: GTK 3.24 imports in python3, and `ldd` finds no missing library in any app, Xorg, openbox, tshell, st or netsurf. **Rule for everyone: never `apk del` in this chroot**, because the apk database does not know about most installed files.
- Installed (kept): `xorg-server-dev` and 60 dependencies (~210 MB of disk, no RAM cost), needed to build the shim. Installed then removed: `mimalloc2` (no dependencies; no benefit measured).
- New files: `/data/alpine/root/perf/*` (benchmarks and binaries) and `/data/alpine/usr/local/lib/libshadowneon.so`, which is staged but **not enabled anywhere**. Enabling it (fix 1) and fixes 2, 3 and 5 are startup-script edits, left to the owner of start-x.sh and xorg.conf.

## 5. Files

| file | purpose |
|---|---|
| `shadowneon.c` | **the fix**: an LD_PRELOAD NEON replacement for `shadowUpdateRotatePacked` (build line in its header) |
| `abtest.sh`, `dragmanaged.sh`, `dragm.c`, `gtkhold.c` | A/B harness on :1; realistic managed-window drag |
| `rot2.c` | cache-blocked NEON rotation benchmark and correctness check |
| `membw.c` | RAM, L2 and fb bandwidth, rotate variants, pan timing |
| `fliptest.c` | double buffering, i.e. page flipping with vsync-locked pan |
| `ppptest.c`, `iontest.c` | MDP3 PPP hardware rotation from fb page 2 and from ION |
| `xdamage.c`, `dragbench.c`, `xput.c` | X-side damage, move and upload costs |
| `pixbench.c` | pixman op costs (NEON) |
| `pcsample.c`, `pcresolve.py` | ptrace PC-sampling profiler (perf does not work on this kernel) |
| `gtkhello.c`, `gtkhello.py`, `launchtime.sh` | GTK startup timing |
| `glxtest.sh` | Xorg with and without GLX: start time and RSS |
| `cpuof.sh` | per-process CPU over a time window |
| `kernel-ref/` | mdp3, ppp, ion and msm_mdp sources and headers used for the ioctl ABIs |
