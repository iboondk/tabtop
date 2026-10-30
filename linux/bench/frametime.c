/* frametime: end-to-end display latency through Xorg + shadowneon, using the shim's frame clock
   (/tmp/.shadowneon, or $SHADOW_NEON_STATS). For each size it fills an override-redirect window region,
   XSyncs, then waits until the shim has presented a frame containing that damage, and reports
     request -> X done (XSync)   and   request -> scanout start (flip returned / pixels written in sync mode)
   plus rotate time per frame. Add ~half a frame (8.3 ms) of panel scan for the average pixel to reach glass.
   gcc -O2 -o frametime frametime.c -lX11
   usage: frametime [reps=20] */
#include <X11/Xlib.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
struct sn_stats {
  volatile uint32_t seq; uint32_t version, mode, front; uint64_t frames;
  double last_flip_ms, last_damage_ms, last_rotate_ms, last_latency_ms;
  uint64_t rotated_px; double rotate_ms_total, latency_ms_total; uint32_t fallbacks;
};
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static struct sn_stats *S;
static void snap(struct sn_stats *o) { uint32_t a; do { a = S->seq; __sync_synchronize(); *o = *S; __sync_synchronize(); } while ((a & 1) || a != S->seq); }
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
int main(int argc, char **argv) {
  int reps = argc > 1 ? atoi(argv[1]) : 20;
  Display *d = XOpenDisplay(0); if (!d) return 1;
  int s = DefaultScreen(d); Window r = RootWindow(d, s);
  XSetWindowAttributes wa; wa.override_redirect = 1; wa.background_pixel = 0;
  Window w = XCreateWindow(d, r, 0, 0, 1280, 800, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &wa);
  XMapRaised(d, w); XSync(d, 0); usleep(300000);
  GC gc = XCreateGC(d, w, 0, 0);
  /* warm-up: varied content so the shim's rotation self-calibration (needs non-uniform pixels) completes */
  for (int i = 0; i < 40; i++) {
    for (int j = 0; j < 40; j++) { XSetForeground(d, gc, rand() & 0xffff); XFillRectangle(d, w, gc, rand() % 1200, rand() % 760, 8 + rand() % 200, 8 + rand() % 200); }
    XSync(d, 0); usleep(20000);
  }
  usleep(100000);
  const char *p = getenv("SHADOW_NEON_STATS"); if (!p) p = "/tmp/.shadowneon";
  int fd = open(p, O_RDONLY); if (fd < 0) { perror(p); return 1; }
  S = mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0);
  struct sn_stats st; snap(&st);
  static const char *mn[] = {"orig", "sync", "thread", "flip"};
  printf("shim mode: %s\n", st.mode < 4 ? mn[st.mode] : "?");
  int sz[][2] = {{1280, 800}, {1000, 700}, {640, 400}, {300, 40}};
  double *a = calloc(reps, sizeof *a), *b = calloc(reps, sizeof *b), *c = calloc(reps, sizeof *c);
  for (int k = 0; k < 4; k++) {
    int got = 0;
    for (int i = 0; i < reps; i++) {
      usleep(20000 + i * 16667 / reps + rand() % 1000); /* sweep the phase against vsync uniformly */
      snap(&st); uint64_t f0 = st.frames;
      XSetForeground(d, gc, (i & 1) ? 0xffff : 0x001f);
      double t = now(); XFillRectangle(d, w, gc, 0, 0, sz[k][0], sz[k][1]); XSync(d, 0); double ts = now();
      double lim = t + 200; int ok = 0;
      while (now() < lim) { snap(&st); if (st.frames > f0 && st.last_damage_ms >= t - 0.05) { ok = 1; break; } usleep(200); }
      if (!ok) continue;
      a[got] = ts - t; b[got] = st.last_flip_ms - t; c[got] = st.last_rotate_ms; got++;
    }
    if (!got) { printf("%4dx%-4d: no frame seen\n", sz[k][0], sz[k][1]); continue; }
    qsort(a, got, sizeof *a, cmp); qsort(b, got, sizeof *b, cmp); qsort(c, got, sizeof *c, cmp);
    printf("%4dx%-4d: X done med %5.2f ms | request->scanout med %5.2f p90 %5.2f max %5.2f ms | rotate med %5.2f ms (%d/%d)\n",
           sz[k][0], sz[k][1], a[got / 2], b[got / 2], b[got * 9 / 10], b[got - 1], c[got / 2], got, reps);
  }
  XDestroyWindow(d, w); XSync(d, 0);
  return 0;
}
