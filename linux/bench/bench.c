/* bench: measure blit paths on the tablet's Xorg (fbdev, shadow+rotate, 16bpp).
   gcc -O2 -o /tmp/bench bench.c -lX11 -lXext -lXrender -lm */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define SW 1280
#define SH 800
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(void) {
  Display *d = XOpenDisplay(0); int s = DefaultScreen(d); Window r = RootWindow(d, s); Visual *v = DefaultVisual(d, s); int dep = DefaultDepth(d, s);
  XSetWindowAttributes wa; wa.override_redirect = 1; wa.background_pixel = 0;
  Window w = XCreateWindow(d, r, 0, 0, SW, SH, 0, dep, InputOutput, v, CWOverrideRedirect | CWBackPixel, &wa);
  XMapRaised(d, w); XSync(d, 0);
  GC gc = XCreateGC(d, w, 0, 0);
  Pixmap src = XCreatePixmap(d, w, SW, SH, dep), back = XCreatePixmap(d, w, SW, SH, dep);
  XCopyArea(d, r, src, gc, 0, 0, SW, SH, 0, 0); /* grab what's on screen (root, no inferiors => bg) */
  XSetSubwindowMode(d, gc, IncludeInferiors); XUnmapWindow(d, w); XSync(d, 0); usleep(200000);
  XCopyArea(d, r, src, gc, 0, 0, SW, SH, 0, 0); XSetSubwindowMode(d, gc, ClipByChildren);
  XMapRaised(d, w); XSync(d, 0);
  int N = 30; double t0;
#define RUN(name, body) do { XSync(d, 0); t0 = now(); for (int i = 0; i < N; i++) { body; XSync(d, 0); } printf("%-44s %6.2f ms/frame\n", name, (now() - t0) / N); } while (0)
  RUN("copyarea full 1280x800 -> win", XCopyArea(d, i & 1 ? src : back, w, gc, 0, 0, SW, SH, 0, 0));
  RUN("copyarea 640x400 -> win", XCopyArea(d, src, w, gc, 0, 0, 640, 400, 0, 0));
  RUN("copyarea pixmap->pixmap full", XCopyArea(d, src, back, gc, 0, 0, SW, SH, 0, 0));
  RUN("copyarea 1280x200 -> win", XCopyArea(d, src, w, gc, 0, 0, SW, 200, 0, 0));
  XRenderPictFormat *fmt = XRenderFindVisualFormat(d, v);
  Picture ps = XRenderCreatePicture(d, src, fmt, 0, 0), pb = XRenderCreatePicture(d, back, fmt, 0, 0), pw = XRenderCreatePicture(d, w, fmt, 0, 0);
  const char *filters[2] = {"nearest", "bilinear"};
  for (int f = 0; f < 2; f++) {
    XRenderSetPictureFilter(d, ps, filters[f], 0, 0);
    float scales[3] = {0.25f, 0.6f, 0.9f};
    for (int k = 0; k < 3; k++) {
      float sc = scales[k]; int dw = SW * sc, dh = SH * sc;
      XTransform t = {{{XDoubleToFixed(1 / sc), 0, 0}, {0, XDoubleToFixed(1 / sc), 0}, {0, 0, XDoubleToFixed(1)}}};
      XRenderSetPictureTransform(d, ps, &t);
      char nm[80]; snprintf(nm, sizeof nm, "render %s scale %.2f -> back(pix)", filters[f], sc);
      RUN(nm, XRenderComposite(d, PictOpSrc, ps, None, pb, 0, 0, 0, 0, 0, 0, dw, dh));
      snprintf(nm, sizeof nm, "render %s scale %.2f -> win", filters[f], sc);
      RUN(nm, XRenderComposite(d, PictOpSrc, ps, None, pw, 0, 0, 0, 0, 0, 0, dw, dh));
    }
    XTransform id = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
    XRenderSetPictureTransform(d, ps, &id);
  }
  /* constant-alpha OVER (cross-fade) */
  { Pixmap mp = XCreatePixmap(d, w, 1, 1, 8); XRenderPictureAttributes pa; pa.repeat = 1;
    Picture mk = XRenderCreatePicture(d, mp, XRenderFindStandardFormat(d, PictStandardA8), CPRepeat, &pa);
    XRenderColor c = {0, 0, 0, 0x8000}; XRenderFillRectangle(d, PictOpSrc, mk, &c, 0, 0, 1, 1);
    RUN("render over alpha .5 full -> back", XRenderComposite(d, PictOpOver, ps, mk, pb, 0, 0, 0, 0, 0, 0, SW, SH));
    RUN("render over alpha .5 1280x120 -> back", XRenderComposite(d, PictOpOver, ps, mk, pb, 0, 0, 0, 0, 0, 0, SW, 120));
    XRenderColor dim = {0, 0, 0, 0x6000};
    RUN("fill rect dim full (over) -> back", XRenderFillRectangle(d, PictOpOver, pb, &dim, 0, 0, SW, SH));
  }
  /* shm put of 16bpp */
  XShmSegmentInfo si; XImage *im = XShmCreateImage(d, v, dep, ZPixmap, 0, &si, SW, SH);
  si.shmid = shmget(IPC_PRIVATE, im->bytes_per_line * SH, IPC_CREAT | 0600); si.shmaddr = im->data = shmat(si.shmid, 0, 0); si.readOnly = 0;
  int shm_ok = XShmAttach(d, &si); XSync(d, 0); shmctl(si.shmid, IPC_RMID, 0);
  printf("shm attach %d\n", shm_ok);
  memset(im->data, 0x55, im->bytes_per_line * SH);
  RUN("shmput full -> win", XShmPutImage(d, w, gc, im, 0, 0, 0, 0, SW, SH, 0));
  RUN("shmput full -> pixmap", XShmPutImage(d, back, gc, im, 0, 0, 0, 0, SW, SH, 0));
  RUN("putimage(no shm) 640x400 -> win", XPutImage(d, w, gc, im, 0, 0, 0, 0, 640, 400));
  RUN("getimage 1280x800 (shm)", XShmGetImage(d, src, im, 0, 0, AllPlanes));
  /* client side nearest scale 565 */
  { unsigned short *sp = (unsigned short *)im->data; static unsigned short dst[SW * SH]; double tt = now();
    for (int i = 0; i < 10; i++) { int dw = SW * 0.6, dh = SH * 0.6; int xs[SW]; for (int x = 0; x < dw; x++) xs[x] = x * SW / dw;
      for (int y = 0; y < dh; y++) { unsigned short *row = sp + (y * SH / dh) * (im->bytes_per_line / 2), *o = dst + y * SW; for (int x = 0; x < dw; x++) o[x] = row[xs[x]]; } }
    printf("client nearest scale .6 565: %.2f ms\n", (now() - tt) / 10); }
  return 0;
}
