/* pantime: is FBIOPAN_DISPLAY on this MDP3 fb synchronous (returns after the new page is latched at vsync)
   or asynchronous (queues and returns)? Times single pans after an idle gap and back-to-back pans.
   Page 1 gets a copy of page 0 first, so the screen content does not visibly change. Restores page 0.
   gcc -O2 -o pantime pantime.c */
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(void) {
  int fd = open("/dev/graphics/fb0", O_RDWR);
  struct fb_var_screeninfo v; struct fb_fix_screeninfo f;
  ioctl(fd, FBIOGET_VSCREENINFO, &v); ioctl(fd, FBIOGET_FSCREENINFO, &f);
  printf("start: virt %ux%u yoff %u smem %u\n", v.xres_virtual, v.yres_virtual, v.yoffset, f.smem_len);
  uint8_t *fb = mmap(0, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  size_t page = (size_t)f.line_length * v.yres;
  if (v.yres_virtual < 2 * v.yres) {
    v.yres_virtual = 2 * v.yres; v.activate = FB_ACTIVATE_NOW;
    double t = now(); int r = ioctl(fd, FBIOPUT_VSCREENINFO, &v); printf("set virtual 2 pages rc=%d %.2f ms\n", r, now() - t);
  }
  memcpy(fb + page, fb, page);
  int pg = 0; double t;
  for (int gap = 0; gap <= 40; gap += 5) {
    printf("gap %2d ms: ", gap);
    for (int i = 0; i < 4; i++) {
      usleep(gap * 1000 + 100);
      pg ^= 1; v.yoffset = pg * v.yres; v.activate = FB_ACTIVATE_VBL;
      t = now(); int r = ioctl(fd, FBIOPAN_DISPLAY, &v); double a = now() - t;
      printf("%5.2f%s ", a, r ? "!" : "");
    }
    printf("\n");
  }
  /* pan to the SAME page */
  printf("same-page pans: ");
  for (int i = 0; i < 4; i++) { usleep(7000); t = now(); ioctl(fd, FBIOPAN_DISPLAY, &v); printf("%5.2f ", now() - t); }
  printf("\n");
  v.yoffset = 0; v.activate = FB_ACTIVATE_VBL; ioctl(fd, FBIOPAN_DISPLAY, &v);
  ioctl(fd, FBIOGET_VSCREENINFO, &v); printf("end: virt %ux%u yoff %u\n", v.xres_virtual, v.yres_virtual, v.yoffset);
  return 0;
}
