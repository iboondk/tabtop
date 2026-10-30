/* fbcheck: does the page the panel is scanning out match what X thinks is on screen?
   Reads the visible fb page (yoffset from FBIOGET_VSCREENINFO), un-rotates it (mapping 0: fb(px=799-y, py=x)),
   compares with XGetImage of the root window. The software cursor sprite is drawn in the fb but hidden from
   GetImage, so a small mismatch cluster at the pointer is expected; everything else must match.
   gcc -O2 -o fbcheck fbcheck.c -lX11
   usage: DISPLAY=:0 fbcheck   -> prints mismatching pixel count and bounding box, exit 0 if <= 1024 px */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
int main(void) {
  Display *d = XOpenDisplay(0); if (!d) { fprintf(stderr, "no display\n"); return 2; }
  XSync(d, 0); usleep(60000); /* let the render thread present the latest frame */
  XImage *im = XGetImage(d, DefaultRootWindow(d), 0, 0, 1280, 800, AllPlanes, ZPixmap);
  int fd = open("/dev/graphics/fb0", O_RDONLY); struct fb_var_screeninfo v; struct fb_fix_screeninfo f;
  ioctl(fd, FBIOGET_VSCREENINFO, &v); ioctl(fd, FBIOGET_FSCREENINFO, &f);
  uint8_t *m = mmap(0, f.smem_len, PROT_READ, MAP_SHARED, fd, 0);
  int fs = f.line_length / 2;
  uint16_t *page = malloc((size_t)f.line_length * v.yres);
  memcpy(page, m + (size_t)v.yoffset * f.line_length, (size_t)f.line_length * v.yres); /* one sequential uncached read */
  long bad = 0; int x0 = 9999, y0 = 9999, x1 = -1, y1 = -1;
  for (int y = 0; y < 800; y++)
    for (int x = 0; x < 1280; x++) {
      uint16_t a = (uint16_t)XGetPixel(im, x, y), b = page[x * fs + (799 - y)];
      if (a != b) { bad++; if (x < x0) x0 = x; if (y < y0) y0 = y; if (x > x1) x1 = x; if (y > y1) y1 = y; }
    }
  printf("visible page %u (yoffset %u, virtual %ux%u): %ld mismatching px", v.yoffset / v.yres, v.yoffset, v.xres_virtual, v.yres_virtual, bad);
  if (bad) printf(" in box %d,%d-%d,%d (%dx%d)", x0, y0, x1, y1, x1 - x0 + 1, y1 - y0 + 1);
  printf("\n");
  return bad <= 1024 ? 0 : 1;
}
