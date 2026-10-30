/* fliptest: can the MDP3 fb do true double buffering (yres_virtual=2560, pan between pages)?
   Copies the visible page into page 2, flips to it and back, timing each pan. Restores everything.
   gcc -O2 -o fliptest fliptest.c */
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
  struct fb_var_screeninfo v, orig; struct fb_fix_screeninfo f;
  ioctl(fd, FBIOGET_VSCREENINFO, &v); orig = v; ioctl(fd, FBIOGET_FSCREENINFO, &f);
  uint8_t *fb = mmap(0, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  size_t page = f.line_length * v.yres;
  v.yres_virtual = v.yres * 2; v.activate = FB_ACTIVATE_NOW;
  double t = now(); int r = ioctl(fd, FBIOPUT_VSCREENINFO, &v); printf("set virtual %ux%u: rc=%d %.2f ms\n", v.xres, v.yres_virtual, r, now() - t);
  ioctl(fd, FBIOGET_VSCREENINFO, &v); printf("now virtual %ux%u\n", v.xres_virtual, v.yres_virtual);
  memcpy(fb + page, fb, page);
  /* draw a thin marker bar on page 2 so a visual check is possible */
  for (int i = 0; i < 800 * 8; i++) ((uint16_t *)(fb + page))[i] = 0xffe0;
  double ts[8];
  for (int i = 0; i < 8; i++) { v.yoffset = (i & 1) ? 0 : v.yres; v.activate = FB_ACTIVATE_VBL; t = now(); r = ioctl(fd, FBIOPAN_DISPLAY, &v); ts[i] = now() - t; if (r) perror("pan"); }
  printf("pan times (alternating pages): "); for (int i = 0; i < 8; i++) printf("%.2f ", ts[i]); printf("ms\n");
  v.yoffset = 0; ioctl(fd, FBIOPAN_DISPLAY, &v);
  orig.activate = FB_ACTIVATE_NOW; orig.yoffset = 0; ioctl(fd, FBIOPUT_VSCREENINFO, &orig); ioctl(fd, FBIOPAN_DISPLAY, &orig);
  ioctl(fd, FBIOGET_VSCREENINFO, &v); printf("restored virtual %ux%u yoff %u\n", v.xres_virtual, v.yres_virtual, v.yoffset);
  return 0;
}
