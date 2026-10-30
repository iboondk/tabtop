/* bench5: full-screen present as one copy vs horizontal bands each followed by XSync (median of 12) */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
int main(void) {
  Display *d = XOpenDisplay(0); int s = DefaultScreen(d); Window r = RootWindow(d, s); int dep = DefaultDepth(d, s);
  XSetWindowAttributes wa; wa.override_redirect = 1; wa.background_pixmap = None;
  Window w = XCreateWindow(d, r, 0, 0, 1280, 800, 0, dep, InputOutput, DefaultVisual(d, s), CWOverrideRedirect | CWBackPixmap, &wa);
  XMapRaised(d, w); XSync(d, 0);
  XGCValues gv; gv.graphics_exposures = False; GC gc = XCreateGC(d, w, GCGraphicsExposures, &gv);
  Pixmap a = XCreatePixmap(d, w, 1280, 800, dep), b = XCreatePixmap(d, w, 1280, 800, dep);
  XSetSubwindowMode(d, gc, IncludeInferiors); XCopyArea(d, r, a, gc, 0, 0, 1280, 800, 0, 0); XSetSubwindowMode(d, gc, ClipByChildren);
  XSetForeground(d, gc, 0x001F); XFillRectangle(d, b, gc, 0, 0, 1280, 800);
  int bands[] = {800, 400, 266, 200, 160, 100};
  for (int round = 0; round < 2; round++)
  for (int k = 0; k < 6; k++) {
    double t[12];
    for (int i = 0; i < 12; i++) {
      double t0 = now();
      for (int y = 0; y < 800; y += bands[k]) { XCopyArea(d, i & 1 ? a : b, w, gc, 0, y, 1280, bands[k], 0, y); XSync(d, 0); }
      t[i] = now() - t0; usleep(30000);
    }
    qsort(t, 12, sizeof(double), cmp);
    printf("bands of %3d rows: median %5.1f ms  min %5.1f  max %5.1f\n", bands[k], t[6], t[0], t[11]);
  }
  return 0;
}
