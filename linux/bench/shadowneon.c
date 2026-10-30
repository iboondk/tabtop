/* shadowneon v2: LD_PRELOAD replacement for xserver's shadowUpdateRotatePacked (libshadow.so) for this device
   (Xorg fbdev + ShadowFB + Option "Rotate" "CW", RGB565, MDP3 video-mode DSI panel, 800x1280 portrait fb).
   fbdev_drv.so imports the symbol, so a preloaded definition wins over libshadow's.

   v1 (measured): cache-blocked NEON 8x8 transposes, 4.9-5.1 ns/px vs 38-40 ns/px stock; run synchronously on
   the X thread, writing straight into the page being scanned out (tearing).
   v2 kernel: + software prefetch of the source lines, 3.3 ns/px (full 1280x800 frame 5.0 -> 3.3 ms, rot3.c).
   v2 (default "flip" mode):
   - The X thread only records the damage (8-aligned boxes, unioned into a pending region) and returns:
     ~10-30 us instead of up to ~5 ms per update. Rotation happens on a render thread on another core.
   - Tear-free double buffering: the fb gets yres_virtual = 2 pages; each frame is rotated into the hidden page
     (this frame's damage + the previous frame's damage, which that page is missing) and shown with
     FBIOPAN_DISPLAY. On MDP3 video mode that ioctl writes the DMA_P address and returns at the next
     start-of-frame (measured: the call returns exactly at the vsync, 60.0 Hz), so after it returns the other
     page is free. Damage that arrives while a frame is in flight is coalesced into the next one, so the
     screen updates at most once per vsync and X is never blocked by the panel.
   - If the second page cannot be used (yres_virtual reset by someone, pan error) it falls back to drawing
     straight into the visible page from the thread ("thread" mode), never to a black screen.
   - Every pan is also the panel "commit" the DSI panel needs, so no external fbpan is needed after start.
   - Rotation direction is SELF-CALIBRATED: the first updates run the original libshadow code, then the fb is
     compared with both possible 90-degree mappings; only an unambiguous match enables NEON. Anything
     unexpected (bpp != 16, size mismatch, no calibration) keeps the original function.
   - Deadline scheduling (flip mode): the vsync phase is known from every pan return; a frame starts at
     (next vsync - budget), budget = 1.5 ms + 1.25 x recent rotate time (2.5..8 ms), so damage that keeps arriving
     joins the next frame instead of queueing behind a pan (measured scroll damage->scanout 27 -> 11 ms avg).
   - A 4 KB stats page /tmp/.shadowneon (struct sn_stats below, seqlock) exposes the frame clock (count and
     CLOCK_MONOTONIC time of the last flip), so clients/benchmarks can measure request-to-scanout latency or
     pace animations to the panel.
   env: SHADOW_NEON=0           original libshadow code only (A/B)
        SHADOW_NEON_MODE=sync   v1 behaviour (NEON on the X thread, single buffer, tearing)
        SHADOW_NEON_MODE=thread render thread, single buffer (lowest latency, tearing)
        SHADOW_NEON_MODE=flip   render thread + double buffer + vsync flip (default)
        SHADOW_NEON_LOG=N       stderr stats every N frames
        SHADOW_NEON_DEADLINE=0  flip mode: start each frame immediately instead of just before the vsync deadline
        SHADOW_NEON_STATS=path  stats page (default /tmp/.shadowneon)
        SHADOW_NEON_FB=/dev/graphics/fb0
   build (chroot): gcc -O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -shared -fPIC -o libshadowneon.so \
                   shadowneon.c $(pkg-config --cflags xorg-server pixman-1) -ldl -lpthread
   use: LD_PRELOAD=/usr/local/lib/libshadowneon.so /usr/libexec/Xorg ... */
#define _GNU_SOURCE 1
#include <xorg-server.h>
#include <arm_neon.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "scrnintstr.h"
#include "pixmapstr.h"
#include "regionstr.h"
#include "damage.h"
#include "shadow.h"

/* ---- shared stats page (/tmp/.shadowneon), read with the seqlock: retry while seq is odd or changed ---- */
struct sn_stats {
  volatile uint32_t seq;          /* odd while being written */
  uint32_t version;               /* 2 */
  uint32_t mode;                  /* 0 orig, 1 sync, 2 thread, 3 flip */
  uint32_t front;                 /* page shown */
  uint64_t frames;                /* frames presented */
  double last_flip_ms;            /* CLOCK_MONOTONIC ms when the last frame started scanning out (pan returned) */
  double last_damage_ms;          /* CLOCK_MONOTONIC ms of the oldest damage contained in the last frame */
  double last_rotate_ms;          /* rotate time of the last frame */
  double last_latency_ms;         /* damage -> scanout start, last frame */
  uint64_t rotated_px;            /* total pixels rotated */
  double rotate_ms_total;         /* total rotate time */
  double latency_ms_total;        /* sum of damage->scanout latencies */
  uint32_t fallbacks;             /* times flip mode had to recover */
  double period_ms;               /* measured vsync period (flip mode; 16.667 nominal) */
};

static ShadowUpdateProc orig;
static void (*orig_remove)(ScreenPtr, PixmapPtr);
/* resolved at run time: LD_PRELOAD is inherited by Xorg's children (xkbcomp), and musl resolves every undefined
   symbol eagerly at load, so a direct reference to DamageRegion would make xkbcomp fail to start */
static RegionPtr (*damage_region)(DamagePtr);
static int enabled = -1, logn, mapping = -1, calib_tries; /* mapping 0: px=SH-1-y,py=x   1: px=y,py=SW-1-x */
static int mode = 3;                                      /* 1 sync, 2 thread, 3 flip */
static double acc_ms; static long acc_px, acc_n;

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void load_orig(void) {
  if (orig) return;
  void *h = dlopen("/usr/lib/xorg/modules/libshadow.so", RTLD_NOW | RTLD_NOLOAD);
  if (!h) h = dlopen("/usr/lib/xorg/modules/libshadow.so", RTLD_NOW);
  if (h) { orig = (ShadowUpdateProc)dlsym(h, "shadowUpdateRotatePacked"); orig_remove = dlsym(h, "shadowRemove"); }
}

/* 8x8 16-bit transpose. rows r[0..7] in, out[c] = column c (r[0][c]..r[7][c]) */
static inline void tr(uint16x8_t r[8], uint16x8_t o[8]) {
  uint16x8x2_t a0 = vtrnq_u16(r[0], r[1]), a1 = vtrnq_u16(r[2], r[3]), a2 = vtrnq_u16(r[4], r[5]), a3 = vtrnq_u16(r[6], r[7]);
  uint32x4x2_t b0 = vtrnq_u32(vreinterpretq_u32_u16(a0.val[0]), vreinterpretq_u32_u16(a1.val[0]));
  uint32x4x2_t b1 = vtrnq_u32(vreinterpretq_u32_u16(a0.val[1]), vreinterpretq_u32_u16(a1.val[1]));
  uint32x4x2_t b2 = vtrnq_u32(vreinterpretq_u32_u16(a2.val[0]), vreinterpretq_u32_u16(a3.val[0]));
  uint32x4x2_t b3 = vtrnq_u32(vreinterpretq_u32_u16(a2.val[1]), vreinterpretq_u32_u16(a3.val[1]));
#define CMB(lo, hi) vcombine_u16(vreinterpret_u16_u32(lo), vreinterpret_u16_u32(hi))
  o[0] = CMB(vget_low_u32(b0.val[0]), vget_low_u32(b2.val[0]));
  o[1] = CMB(vget_low_u32(b1.val[0]), vget_low_u32(b3.val[0]));
  o[2] = CMB(vget_low_u32(b0.val[1]), vget_low_u32(b2.val[1]));
  o[3] = CMB(vget_low_u32(b1.val[1]), vget_low_u32(b3.val[1]));
  o[4] = CMB(vget_high_u32(b0.val[0]), vget_high_u32(b2.val[0]));
  o[5] = CMB(vget_high_u32(b1.val[0]), vget_high_u32(b3.val[0]));
  o[6] = CMB(vget_high_u32(b0.val[1]), vget_high_u32(b2.val[1]));
  o[7] = CMB(vget_high_u32(b1.val[1]), vget_high_u32(b3.val[1]));
}

/* rotate an 8-aligned box [x1,x2)x[y1,y2) of the SWxSH shadow into the fb (fb is SH wide, SW tall) */
static void rot_box(uint16_t *fb, int fs, const uint16_t *sh, int ss, int SW, int SH, int map, int x1, int y1, int x2, int y2) {
  enum { BX = 256, BY = 32 };
  uint16x8_t r[8], o[8];
  for (int by = y1; by < y2; by += BY) {
    int ye = by + BY < y2 ? by + BY : y2;
    for (int bx = x1; bx < x2; bx += BX) {
      int xe = bx + BX < x2 ? bx + BX : x2;
      for (int x = bx; x < xe; x += 8)
        for (int y = by; y < ye; y += 8) {
          const uint16_t *s = sh + y * ss + x;
          /* software prefetch of the next source line of these 8 rows: the block reads 32 rows in parallel,
             too many streams for the A7 hardware prefetcher. Measured (rot3.c): 4.9 -> 3.3 ns/px into the fb */
          if ((x & 31) == 0) for (int k = 0; k < 8; k++) __builtin_prefetch(s + k * ss + 32);
          if (map == 0) {
            /* px = SH-1-y, py = x: load rows bottom-up so each column comes out in increasing px */
            for (int k = 0; k < 8; k++) r[k] = vld1q_u16(s + (7 - k) * ss);
            tr(r, o);
            uint16_t *d = fb + x * fs + (SH - 8 - y);
            for (int c = 0; c < 8; c++) vst1q_u16(d + c * fs, o[c]);
          } else {
            /* px = y, py = SW-1-x */
            for (int k = 0; k < 8; k++) r[k] = vld1q_u16(s + k * ss);
            tr(r, o);
            uint16_t *d = fb + (SW - 1 - x) * fs + y;
            for (int c = 0; c < 8; c++) vst1q_u16(d - c * fs, o[c]);
          }
        }
    }
  }
}

/* after the original ran: which mapping reproduces the fb from the shadow? returns 0/1, or -1 if undecided */
static int calibrate(const uint16_t *fb, int fs, const uint16_t *sh, int ss, int SW, int SH, BoxPtr b, int n) {
  long ok[2] = {0, 0}, diff = 0;
  for (int i = 0; i < n; i++)
    for (int y = b[i].y1; y < b[i].y2; y += 3)
      for (int x = b[i].x1; x < b[i].x2; x += 5) {
        uint16_t v = sh[y * ss + x], a = fb[x * fs + (SH - 1 - y)], c = fb[(SW - 1 - x) * fs + y];
        if (a == c) continue;
        diff++; ok[0] += (a == v); ok[1] += (c == v);
      }
  if (diff < 200) return -1;
  if (ok[0] == diff && ok[1] < diff / 2) return 0;
  if (ok[1] == diff && ok[0] < diff / 2) return 1;
  return -2; /* neither matches: never take over */
}

/* ------------------------------------------------------------------ render thread ------------------------------ */
static struct {
  pthread_t th; pthread_mutex_t mu; pthread_cond_t cv, idle_cv;
  int started, stop, busy, fd_tried;
  int fd; uint8_t *map; size_t maplen, page_bytes; int fs, yres, pages;
  const uint16_t *sh; int ss, SW, SH;
  pixman_region16_t pending, prev;     /* pending: damage not yet presented; prev: drawn into the other page last frame */
  int full;                            /* >0: redraw the whole screen for this many frames */
  double pend_t0;                      /* time the oldest pending damage arrived */
  int front;
  struct sn_stats *st;
} R = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .idle_cv = PTHREAD_COND_INITIALIZER, .fd = -1 };

static void st_begin(void) { if (R.st) { R.st->seq++; __sync_synchronize(); } }
static void st_end(void) { if (R.st) { __sync_synchronize(); R.st->seq++; } }

static void stats_open(void) {
  const char *path = getenv("SHADOW_NEON_STATS"); if (!path || !*path) path = "/tmp/.shadowneon";
  int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  if (fd < 0) return;
  if (ftruncate(fd, 4096) == 0) {
    void *p = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p != MAP_FAILED) { R.st = p; memset(p, 0, sizeof *R.st); R.st->version = 2; R.st->mode = mode; }
  }
  close(fd);
}

/* make sure the fb has 2 pages; returns the number of usable pages (1 or 2) */
static int fb_two_pages(void) {
  struct fb_var_screeninfo v;
  if (ioctl(R.fd, FBIOGET_VSCREENINFO, &v)) return 1;
  if (R.page_bytes * 2 > R.maplen) return 1;
  if (v.yres_virtual >= 2 * v.yres) return 2;
  v.yres_virtual = 2 * v.yres; v.activate = FB_ACTIVATE_NOW;
  if (ioctl(R.fd, FBIOPUT_VSCREENINFO, &v)) return 1;
  if (ioctl(R.fd, FBIOGET_VSCREENINFO, &v) || v.yres_virtual < 2 * v.yres) return 1;
  return 2;
}

static int fb_open(void) {
  const char *dev = getenv("SHADOW_NEON_FB"); if (!dev || !*dev) dev = "/dev/graphics/fb0";
  R.fd = open(dev, O_RDWR | O_CLOEXEC);
  if (R.fd < 0) return 0;
  struct fb_var_screeninfo v; struct fb_fix_screeninfo f;
  if (ioctl(R.fd, FBIOGET_VSCREENINFO, &v) || ioctl(R.fd, FBIOGET_FSCREENINFO, &f)) return 0;
  if (v.bits_per_pixel != 16 || (int)v.xres != R.SH || (int)v.yres != R.SW) {
    fprintf(stderr, "shadowneon: fb %ux%u@%u does not match shadow %dx%d rotated\n", v.xres, v.yres, v.bits_per_pixel, R.SW, R.SH);
    return 0;
  }
  R.maplen = f.smem_len; R.fs = f.line_length / 2; R.yres = v.yres; R.page_bytes = (size_t)f.line_length * v.yres;
  R.map = mmap(0, R.maplen, PROT_READ | PROT_WRITE, MAP_SHARED, R.fd, 0);
  if (R.map == MAP_FAILED) { R.map = 0; return 0; }
  return 1;
}

static double region_area(pixman_region16_t *rg) {
  int n; pixman_box16_t *b = pixman_region_rectangles(rg, &n); double a = 0;
  for (int i = 0; i < n; i++) a += (double)(b[i].x2 - b[i].x1) * (b[i].y2 - b[i].y1);
  return a;
}

static long draw_region(int page, pixman_region16_t *rg, int full) {
  uint16_t *fb = (uint16_t *)(R.map + (size_t)page * R.page_bytes);
  long px = 0;
  if (full) { rot_box(fb, R.fs, R.sh, R.ss, R.SW, R.SH, mapping, 0, 0, R.SW, R.SH); return (long)R.SW * R.SH; }
  int n; pixman_box16_t *b = pixman_region_rectangles(rg, &n);
  for (int i = 0; i < n; i++) {
    rot_box(fb, R.fs, R.sh, R.ss, R.SW, R.SH, mapping, b[i].x1, b[i].y1, b[i].x2, b[i].y2);
    px += (long)(b[i].x2 - b[i].x1) * (b[i].y2 - b[i].y1);
  }
  return px;
}

static void *render_main(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "shadowneon");
  pixman_region16_t take, draw;
  pixman_region_init(&take); pixman_region_init(&draw);
  double lacc_rot = 0, lacc_lat = 0, lmax_lat = 0; long lacc_px = 0, lacc_n = 0; int last_full = 0;
  double last_vs = 0, period = 1000.0 / 60.0, ewma_rot = 3.0, ns_px = 5.5; int nfail = 0, need_full = 0;
  const char *dl = getenv("SHADOW_NEON_DEADLINE"); int deadline = !(dl && *dl == '0');
  int trace = getenv("SHADOW_NEON_TRACE") != 0;
  for (;;) {
    pthread_mutex_lock(&R.mu);
    R.busy = 0; pthread_cond_broadcast(&R.idle_cv);
    while (!R.stop && !pixman_region_not_empty(&R.pending) && !R.full) pthread_cond_wait(&R.cv, &R.mu);
    if (R.stop) { pthread_mutex_unlock(&R.mu); break; }
    R.busy = 1;
    if (mode == 3 && R.pages == 2 && last_vs > 0 && !R.full && deadline) {
      /* deadline scheduling: start the frame as late as is safe before the next vsync, so damage that keeps
         arriving (a scroll, a drag) joins this frame instead of waiting a whole extra frame behind a pan */
      double t = now(), budget = 1.5 + 1.25 * ewma_rot;
      if (budget < 2.5) budget = 2.5;
      if (budget > 8.0) budget = 8.0;
      double V = last_vs + period * (floor((t - last_vs) / period) + 1), start = V - budget;
      if (t > start) { /* late for V: go now if this region surely fits, else aim at the vsync after */
        double est = 0.8 + region_area(&R.pending) * ns_px * 1e-6;
        start = t + est < V - 0.3 ? t : start + period;
      }
      if (start > t + 0.05) {
        pthread_mutex_unlock(&R.mu);
        struct timespec ts; double s = start / 1e3; ts.tv_sec = (time_t)s; ts.tv_nsec = (long)((s - ts.tv_sec) * 1e9);
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, 0) == EINTR) {}
        pthread_mutex_lock(&R.mu);
        if (R.stop) { pthread_mutex_unlock(&R.mu); break; }
      }
    }
    double t_take = now();
    pixman_region_copy(&take, &R.pending);
    pixman_region_fini(&R.pending); pixman_region_init(&R.pending);
    double t_dmg = R.pend_t0; int full = R.full > 0; if (R.full > 0) R.full--;
    pthread_mutex_unlock(&R.mu);

    int again = 0; /* the other page also needs a full repaint */
    if (need_full) { full = 1; if (--need_full) again = 1; }
    { /* somebody else (fbpan, X mode set/restore) may have panned or resized the fb behind our back */
      struct fb_var_screeninfo v;
      if (!ioctl(R.fd, FBIOGET_VSCREENINFO, &v)) {
        int cur = v.yoffset >= v.yres ? 1 : 0;
        int have2 = v.yres_virtual >= 2 * v.yres && R.page_bytes * 2 <= R.maplen;
        if (mode == 3 && R.pages == 2 && !have2) { R.pages = fb_two_pages(); full = again = 1; }
        else if (mode == 3 && R.pages == 1 && have2) { R.pages = 2; full = again = 1; }
        if (cur != R.front) { R.front = cur; full = again = 1; }
      }
    }
    int flip = mode == 3 && R.pages == 2;
    /* (not while pans are failing: then the display is off and the next damage repaints anyway) */
    if (again && flip && !nfail) { pthread_mutex_lock(&R.mu); if (!R.full) R.full = 1; pthread_mutex_unlock(&R.mu); }
    int target = flip ? 1 - R.front : R.front;
    double t0 = now();
    long px;
    if (flip && !full) {
      pixman_region_union(&draw, &take, &R.prev);
      px = draw_region(target, &draw, 0);
    } else px = draw_region(target, &take, full);
    double t1 = now(), tshow = t1;
    if (flip) {
      struct fb_var_screeninfo v;
      int ok = !ioctl(R.fd, FBIOGET_VSCREENINFO, &v);
      if (ok) { v.xoffset = 0; v.yoffset = target * R.yres; v.activate = FB_ACTIVATE_VBL; ok = !ioctl(R.fd, FBIOPAN_DISPLAY, &v); }
      tshow = now();
      if (ok) { /* the pan returns at start-of-frame: track the vsync phase and period from it */
        if (last_vs > 0) {
          double dd = tshow - last_vs, k = floor(dd / period + 0.5);
          if (k >= 1 && k <= 600 && fabs(dd - k * period) < 1.0) period += 0.05 * (dd / k - period);
        }
        last_vs = tshow;
      }
      if (ok) {
        R.front = target;
        if (nfail) { fprintf(stderr, "shadowneon: pan works again after %d failures\n", nfail); nfail = 0; }
      } else { /* display powered off (the kernel refuses pans) or fb reconfigured behind our back: re-check the
                  pages, repaint everything with the next damage, and back off instead of spinning */
        int e = errno;
        if (R.st) R.st->fallbacks++;
        R.pages = fb_two_pages();
        if (nfail++ < 5) fprintf(stderr, "shadowneon: pan failed (%s); pages now %d\n", strerror(e), R.pages);
        need_full = 2;
        usleep(20000);
      }
      /* prev = what the page now hidden lacks. After two full frames in a row both pages are complete. */
      if (full && !last_full) { pixman_region_fini(&R.prev); pixman_region_init_rect(&R.prev, 0, 0, R.SW, R.SH); }
      else if (full) { pixman_region_fini(&R.prev); pixman_region_init(&R.prev); }
      else pixman_region_copy(&R.prev, &take);
    }
    last_full = full;
    double rot = t1 - t0, lat = t_dmg > 0 ? tshow - t_dmg : 0;
    if (trace) fprintf(stderr, "sntrace dmg %.2f take +%.2f rot %.2f show +%.2f (V phase of dmg %.2f) px %ld full %d\n",
                       t_dmg, t_take - t_dmg, rot, tshow - t_dmg, last_vs > 0 ? fmod(t_dmg - last_vs + 100 * period, period) : -1, px, full);
    if (!full && px > 20000) { ewma_rot += 0.2 * (rot - ewma_rot); ns_px += 0.2 * (rot * 1e6 / px - ns_px); }
    else if (!full) ewma_rot += 0.05 * (rot - ewma_rot);
    st_begin();
    if (R.st) {
      R.st->front = R.front; R.st->frames++; R.st->last_flip_ms = tshow; R.st->last_damage_ms = t_dmg;
      R.st->last_rotate_ms = rot; R.st->last_latency_ms = lat; R.st->rotated_px += px;
      R.st->rotate_ms_total += rot; R.st->latency_ms_total += lat; R.st->period_ms = period;
    }
    st_end();
    if (logn) {
      lacc_rot += rot; lacc_lat += lat; lacc_px += px; lacc_n++; if (lat > lmax_lat) lmax_lat = lat;
      if (lacc_n >= logn) {
        fprintf(stderr, "shadowneon[%s]: %ld frames, rotate %.2f ms avg (%.0f px, %.2f ns/px), damage->scanout %.2f ms avg %.2f max\n",
                flip ? "flip" : "thread", lacc_n, lacc_rot / lacc_n, (double)lacc_px / lacc_n, lacc_px ? lacc_rot * 1e6 / lacc_px : 0, lacc_lat / lacc_n, lmax_lat);
        lacc_rot = lacc_lat = lmax_lat = 0; lacc_px = lacc_n = 0;
      }
    }
  }
  pixman_region_fini(&take); pixman_region_fini(&draw);
  return 0;
}

static int render_start(const uint16_t *sh, int ss, int SW, int SH) {
  R.sh = sh; R.ss = ss; R.SW = SW; R.SH = SH;
  if (!fb_open()) return 0;
  pixman_region_init(&R.pending); pixman_region_init(&R.prev);
  R.pages = mode == 3 ? fb_two_pages() : 1;
  struct fb_var_screeninfo v;
  R.front = ioctl(R.fd, FBIOGET_VSCREENINFO, &v) ? 0 : (int)(v.yoffset / v.yres);
  R.full = mode == 3 && R.pages == 2 ? 2 : 1; /* both pages need everything once */
  stats_open();
  sigset_t all, old; sigfillset(&all);
  pthread_sigmask(SIG_SETMASK, &all, &old); /* the X main thread keeps all signal handling */
  int rc = pthread_create(&R.th, 0, render_main, 0);
  pthread_sigmask(SIG_SETMASK, &old, 0);
  if (rc) return 0;
  R.started = 1;
  fprintf(stderr, "shadowneon: render thread started, mode %s, %d fb page(s), front %d\n", mode == 3 ? "flip" : "thread", R.pages, R.front);
  return 1;
}

static void render_stop(void) {
  if (!R.started) return;
  pthread_mutex_lock(&R.mu); R.stop = 1; pthread_cond_signal(&R.cv); pthread_mutex_unlock(&R.mu);
  pthread_join(R.th, 0);
  R.started = 0;
  fprintf(stderr, "shadowneon: render thread stopped\n");
}

/* fbdev's CloseScreen calls shadowRemove before it frees the shadow buffer: stop reading it first */
void shadowRemove(ScreenPtr pScreen, PixmapPtr pPixmap) {
  render_stop();
  load_orig();
  if (orig_remove) orig_remove(pScreen, pPixmap);
}

void shadowUpdateRotatePacked(ScreenPtr pScreen, shadowBufPtr pBuf) {
  if (enabled < 0) {
    const char *e = getenv("SHADOW_NEON"); enabled = !(e && *e == '0');
    const char *l = getenv("SHADOW_NEON_LOG"); logn = l ? atoi(l) : 0;
    const char *m = getenv("SHADOW_NEON_MODE");
    if (m && !strcmp(m, "sync")) mode = 1; else if (m && !strcmp(m, "thread")) mode = 2; else mode = 3;
    fprintf(stderr, "shadowneon v2: loaded, %s, mode %s\n", enabled ? "enabled (calibrating)" : "disabled by SHADOW_NEON=0",
            mode == 1 ? "sync" : mode == 2 ? "thread" : "flip");
  }
  load_orig();
  if (!damage_region) damage_region = (RegionPtr (*)(DamagePtr))dlsym(RTLD_DEFAULT, "DamageRegion");
  if (!damage_region) { if (orig) orig(pScreen, pBuf); return; }
  RegionPtr damage = damage_region(pBuf->pDamage);
  int n = RegionNumRects(damage); BoxPtr b = RegionRects(damage);
  PixmapPtr pm = pBuf->pPixmap;
  int SW = pm->drawable.width, SH = pm->drawable.height;
  const uint16_t *sh = (const uint16_t *)pm->devPrivate.ptr; int ss = pm->devKind / 2;

  if (R.started) { /* threaded modes: hand the damage to the render thread and return */
    if (sh != R.sh || ss != R.ss || SW != R.SW || SH != R.SH) { /* shadow changed (RandR): resynchronise */
      pthread_mutex_lock(&R.mu); while (R.busy) pthread_cond_wait(&R.idle_cv, &R.mu);
      R.sh = sh; R.ss = ss;
      if (SW != R.SW || SH != R.SH) { pthread_mutex_unlock(&R.mu); render_stop(); mapping = -2; if (orig) orig(pScreen, pBuf); return; }
      R.full = 2; pthread_mutex_unlock(&R.mu);
    }
    pthread_mutex_lock(&R.mu);
    if (!pixman_region_not_empty(&R.pending)) R.pend_t0 = now();
    for (int i = 0; i < n; i++) {
      int x1 = b[i].x1 & ~7, y1 = b[i].y1 & ~7, x2 = (b[i].x2 + 7) & ~7, y2 = (b[i].y2 + 7) & ~7;
      if (x1 < 0) x1 = 0;
      if (y1 < 0) y1 = 0;
      if (x2 > SW) x2 = SW;
      if (y2 > SH) y2 = SH;
      if (x2 > x1 && y2 > y1) pixman_region_union_rect(&R.pending, &R.pending, x1, y1, x2 - x1, y2 - y1);
    }
    pthread_cond_signal(&R.cv);
    pthread_mutex_unlock(&R.mu);
    return;
  }

  CARD32 fbstride = 0;
  uint16_t *fb = pBuf->window(pScreen, 0, 0, SHADOW_WINDOW_WRITE, &fbstride, pBuf->closure);
  int fs = fbstride / 2;
  int usable = enabled && pm->drawable.bitsPerPixel == 16 && fb && sh && (SW % 8) == 0 && (SH % 8) == 0 && fs >= SH && mapping != -2;
  double t0 = logn ? now() : 0;
  if (!usable || mapping < 0) {
    if (orig) orig(pScreen, pBuf);
    if (logn) { /* same stats for the original code, for A/B runs with SHADOW_NEON=0 */
      for (int i = 0; i < n; i++) acc_px += (long)(b[i].x2 - b[i].x1) * (b[i].y2 - b[i].y1);
      acc_ms += now() - t0; acc_n++;
      if (acc_n >= logn) { fprintf(stderr, "shadowneon[orig]: %ld updates, %.2f ms avg, %.0f px avg, %.2f ns/px\n", acc_n, acc_ms / acc_n, (double)acc_px / acc_n, acc_px ? acc_ms * 1e6 / acc_px : 0); acc_ms = 0; acc_px = acc_n = 0; }
    }
    if (usable && mapping == -1 && calib_tries < 50) {
      calib_tries++;
      mapping = calibrate(fb, fs, sh, ss, SW, SH, b, n);
      if (mapping >= 0) fprintf(stderr, "shadowneon: calibrated mapping %d (%s) after %d updates; NEON path active\n", mapping, mapping ? "px=y,py=W-1-x" : "px=H-1-y,py=x", calib_tries);
      else if (mapping == -2) fprintf(stderr, "shadowneon: fb matches neither mapping; staying on the original code\n");
      if (mapping == -2) return;
      mapping = mapping >= 0 ? mapping : -1;
      if (mapping >= 0 && mode >= 2 && !render_start(sh, ss, SW, SH)) {
        fprintf(stderr, "shadowneon: render thread unavailable; using the synchronous NEON path\n");
        mode = 1;
      }
    }
    return;
  }
  /* mode sync (v1): rotate on the X thread straight into the visible page */
  if (!R.st && !R.fd_tried) { R.fd_tried = 1; stats_open(); }
  double ts = now();
  long px = 0;
  for (int i = 0; i < n; i++) {
    int x1 = b[i].x1 & ~7, y1 = b[i].y1 & ~7, x2 = (b[i].x2 + 7) & ~7, y2 = (b[i].y2 + 7) & ~7;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > SW) x2 = SW;
    if (y2 > SH) y2 = SH;
    if (x2 <= x1 || y2 <= y1) continue;
    rot_box(fb, fs, sh, ss, SW, SH, mapping, x1, y1, x2, y2);
    px += (long)(x2 - x1) * (y2 - y1);
  }
  if (R.st) { /* same stats page as the threaded modes: "flip" = when the pixels are in the scanned-out page */
    double te = now();
    st_begin(); R.st->mode = 1; R.st->frames++; R.st->last_flip_ms = te; R.st->last_damage_ms = ts; R.st->last_rotate_ms = te - ts;
    R.st->last_latency_ms = te - ts; R.st->rotated_px += px; R.st->rotate_ms_total += te - ts; R.st->latency_ms_total += te - ts; st_end();
  }
  if (logn) {
    acc_ms += now() - t0; acc_px += px; acc_n++;
    if (acc_n >= logn) { fprintf(stderr, "shadowneon: %ld updates, %.2f ms avg, %.0f px avg, %.2f ns/px\n", acc_n, acc_ms / acc_n, (double)acc_px / acc_n, acc_px ? acc_ms * 1e6 / acc_px : 0); acc_ms = 0; acc_px = acc_n = 0; }
  }
}
