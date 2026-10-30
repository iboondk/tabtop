/* xdamage: end-to-end cost inside the live Xorg (fbdev + ShadowFB + Rotate CW) of damaging N pixels.
   Maps a full-screen override-redirect window and fills rectangles of various sizes, XSync after each,
   so time = fb fill (pixman, cheap) + shadow rotate/update of the damaged region (+ round-trip).
   gcc -O2 -o xdamage xdamage.c -lX11 */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(void) {
  Display *d = XOpenDisplay(0); if (!d) return 1;
  int s = DefaultScreen(d); Window r = RootWindow(d, s);
  XSetWindowAttributes wa; wa.override_redirect = 1; wa.background_pixel = 0;
  Window w = XCreateWindow(d, r, 0, 0, 1280, 800, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &wa);
  XMapRaised(d, w); XSync(d, 0); usleep(300000);
  GC gc = XCreateGC(d, w, 0, 0);
  /* null round trip */
  double b = 1e9; for (int i = 0; i < 20; i++) { double t = now(); XSync(d, 0); t = now() - t; if (t < b) b = t; }
  printf("XSync round trip (no drawing): %.3f ms\n", b);
  int sz[][2] = {{1280, 800}, {1000, 700}, {640, 400}, {400, 300}, {1280, 48}, {48, 48}};
  for (int k = 0; k < 6; k++) {
    double best = 1e9, sum = 0; int n = 12;
    for (int i = 0; i < n; i++) {
      XSetForeground(d, gc, (i & 1) ? 0xffff : 0x001f);
      double t = now(); XFillRectangle(d, w, gc, 0, 0, sz[k][0], sz[k][1]); XSync(d, 0); t = now() - t;
      if (t < best) best = t; sum += t;
    }
    printf("fill %4dx%-4d + shadow update: best %6.2f ms avg %6.2f ms  (%.2f ns/px)\n", sz[k][0], sz[k][1], best, sum / n, best * 1e6 / (sz[k][0] * sz[k][1]));
  }
  XDestroyWindow(d, w); XSync(d, 0);
  return 0;
}
