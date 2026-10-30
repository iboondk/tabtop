/* xput: cost of uploading client pixels without MIT-SHM (the kernel has no SysV IPC, so XShm is unavailable
   and every cairo/GTK/Imlib2 image upload is copied through the X socket). Draws into an unmapped pixmap
   so the shadow/rotate cost is excluded. gcc -O2 -o xput xput.c -lX11 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(void) {
  Display *d = XOpenDisplay(0); int s = DefaultScreen(d); Window r = RootWindow(d, s); int dep = DefaultDepth(d, s);
  Pixmap p = XCreatePixmap(d, r, 1280, 800, dep); GC gc = XCreateGC(d, p, 0, 0);
  char *buf = calloc(1280 * 800, 4);
  XImage *im = XCreateImage(d, DefaultVisual(d, s), dep, ZPixmap, 0, buf, 1280, 800, 16, 0);
  int sizes[][2] = {{1280, 800}, {640, 400}, {300, 200}, {48, 48}};
  for (int k = 0; k < 4; k++) {
    double best = 1e9; for (int i = 0; i < 8; i++) { double t = now(); XPutImage(d, p, gc, im, 0, 0, 0, 0, sizes[k][0], sizes[k][1]); XSync(d, 0); t = now() - t; if (t < best) best = t; }
    printf("XPutImage %4dx%-4d 16bpp via socket: %7.2f ms (%.0f MB/s)\n", sizes[k][0], sizes[k][1], best, sizes[k][0] * sizes[k][1] * 2 / 1048576.0 / (best / 1e3));
  }
  double best = 1e9; for (int i = 0; i < 8; i++) { double t = now(); XImage *g = XGetImage(d, p, 0, 0, 1280, 800, AllPlanes, ZPixmap); t = now() - t; XDestroyImage(g); if (t < best) best = t; }
  printf("XGetImage 1280x800 via socket: %.2f ms\n", best);
  return 0;
}
