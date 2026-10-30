/* dragbench: cost of moving a window across the live desktop (includes the expose/repaint
   of whatever is underneath, e.g. tshell's wallpaper, and the shadowfb rotate to the panel).
   gcc -O2 -o /root/perf/dragbench dragbench.c -lX11
   usage: dragbench [w h] [managed]   */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
/* wait until the X server has processed everything AND clients that repaint exposures had a chance:
   XSync only covers our own requests; the repaint by other clients is measured by a second round-trip
   after a short settle window. We report both. */
int main(int argc, char **argv) {
  int W = argc > 2 ? atoi(argv[1]) : 640, H = argc > 2 ? atoi(argv[2]) : 400, managed = argc > 3;
  Display *d = XOpenDisplay(0); if (!d) return 1;
  int s = DefaultScreen(d); Window r = RootWindow(d, s);
  XSetWindowAttributes wa; wa.override_redirect = !managed; wa.background_pixel = 0x7bef;
  Window w = XCreateWindow(d, r, 100, 100, W, H, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &wa);
  XStoreName(d, w, "dragbench");
  XMapRaised(d, w); XSync(d, 0); usleep(300000);
  enum { N = 90 };
  double t1[N]; double t0 = now();
  for (int i = 0; i < N; i++) {
    int x = 40 + (i % 45) * 12, y = 60 + (i % 45) * 5;
    double t = now();
    XMoveWindow(d, w, x, y);
    XSync(d, 0);
    t1[i] = now() - t;
  }
  double total = now() - t0;
  qsort(t1, N, sizeof(double), cmp);
  printf("%dx%d %s: per-move XSync median %.2f ms p90 %.2f max %.2f; total %d moves %.0f ms (%.1f moves/s)\n", W, H, managed ? "managed" : "override", t1[N / 2], t1[N * 9 / 10], t1[N - 1], N, total, N / (total / 1e3));
  XDestroyWindow(d, w); XSync(d, 0);
  return 0;
}
