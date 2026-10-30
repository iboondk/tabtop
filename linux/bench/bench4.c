/* bench4: is the shadow (rotate) update included in one XSync, or only after a second one? */
#include <X11/Xlib.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(void) {
  Display *d = XOpenDisplay(0); int s = DefaultScreen(d); Window r = RootWindow(d, s); int dep = DefaultDepth(d, s);
  XSetWindowAttributes wa; wa.override_redirect = 1; wa.background_pixmap = None;
  Window w = XCreateWindow(d, r, 0, 0, 1280, 800, 0, dep, InputOutput, DefaultVisual(d, s), CWOverrideRedirect | CWBackPixmap, &wa);
  XMapRaised(d, w); XSync(d, 0);
  XGCValues gv; gv.graphics_exposures = False; GC gc = XCreateGC(d, w, GCGraphicsExposures, &gv);
  Pixmap a = XCreatePixmap(d, w, 1280, 800, dep), b = XCreatePixmap(d, w, 1280, 800, dep);
  XSetForeground(d, gc, 0xF800); XFillRectangle(d, a, gc, 0, 0, 1280, 800); XSetForeground(d, gc, 0x001F); XFillRectangle(d, b, gc, 0, 0, 1280, 800);
  double T0 = now();
  for (int i = 0; i < 60; i++) {
    double t0 = now(); XCopyArea(d, i & 1 ? a : b, w, gc, 0, 0, 1280, 800, 0, 0); XSync(d, 0); double t1 = now();
    printf("%5.0f:%4.1f ", t0 - T0, t1 - t0); if (i % 8 == 7) printf("\n"); usleep(20000);
  }
  printf("\n");
  for (int i = 0; i < 4; i++) {
    double t0 = now(); XCopyArea(d, i & 1 ? a : b, w, gc, 0, 250, 1280, 320, 0, 250); XSync(d, 0); double t1 = now(); XSync(d, 0); double t2 = now();
    printf("band 1280x320: 1st sync %5.1f ms, 2nd sync +%5.1f ms\n", t1 - t0, t2 - t1); usleep(40000);
  }
  return 0;
}
