/* dragm: drag a MANAGED window (e.g. a GTK app) through the window manager from one persistent client,
   at a 60 Hz cadence like a finger drag, and report how long the server takes to settle each move.
   gcc -O2 -o dragm dragm.c -lX11
   usage: dragm WINDOW_ID [moves=120] */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
int main(int argc, char **argv) {
  if (argc < 2) return 1;
  Display *d = XOpenDisplay(0); if (!d) return 1;
  Window w = strtoul(argv[1], 0, 0); int n = argc > 2 ? atoi(argv[2]) : 120;
  double *t = calloc(n, sizeof *t), t0 = now();
  for (int i = 0; i < n; i++) {
    double s = now();
    XMoveWindow(d, w, 20 + (i % 60) * 4, 20 + (i % 60));
    XSync(d, 0); usleep(2000); XSync(d, 0); /* second sync: after the WM has acted on ConfigureRequest */
    t[i] = now() - s;
    double next = t0 + (i + 1) * 16.67; double r = next - now(); if (r > 0) usleep((useconds_t)(r * 1000));
  }
  double total = now() - t0; qsort(t, n, sizeof *t, cmp);
  printf("%d managed moves: wall %.0f ms (ideal %.0f), per-move settle median %.1f p90 %.1f max %.1f ms\n", n, total, n * 16.67, t[n / 2], t[n * 9 / 10], t[n - 1]);
  return 0;
}
