#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
/* usage: fbpan <yoffset|cur> [bpp]
   Unblanks, sets the mode and commits (pans) so the DSI panel shows the framebuffer.
   Keeps 2 pages (yres_virtual = 2*yres) when the fb memory allows: Xorg's shadowneon flip mode double-buffers
   in them. "cur" re-commits the page currently shown instead of forcing page 0 (use while X is running). */
int main(int argc, char **argv) {
    int fd = open("/dev/graphics/fb0", O_RDWR);
    if (fd < 0) { perror("open"); return 1; }
    struct fb_var_screeninfo v;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &v)) { perror("get"); return 2; }
    struct fb_fix_screeninfo f;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &f)) { perror("fix"); return 2; }
    unsigned yoff = argc > 1 && strcmp(argv[1], "cur") ? atoi(argv[1]) : (argc > 1 ? v.yoffset : 0);
    unsigned bpp = argc > 2 ? atoi(argv[2]) : v.bits_per_pixel, bpp0 = v.bits_per_pixel;
    if (bpp == 16) {
        v.bits_per_pixel = 16;
        v.red.offset = 11; v.red.length = 5; v.green.offset = 5; v.green.length = 6;
        v.blue.offset = 0; v.blue.length = 5; v.transp.offset = 0; v.transp.length = 0;
    } else if (bpp == 32) {
        v.bits_per_pixel = 32;
        v.red.offset = 0; v.red.length = 8; v.green.offset = 8; v.green.length = 8;
        v.blue.offset = 16; v.blue.length = 8; v.transp.offset = 24; v.transp.length = 8;
    }
    v.xres_virtual = v.xres;
    unsigned long line = bpp == bpp0 ? f.line_length : (unsigned long)v.xres * bpp / 8;
    v.yres_virtual = line * v.yres * 2 <= f.smem_len ? v.yres * 2 : v.yres;
    if (yoff + v.yres > v.yres_virtual) yoff = 0;
    ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
    v.xoffset = 0; v.yoffset = yoff;
    v.activate = FB_ACTIVATE_VBL | FB_ACTIVATE_FORCE;
    int r1 = ioctl(fd, FBIOPUT_VSCREENINFO, &v);
    int r2 = ioctl(fd, FBIOPAN_DISPLAY, &v);
    ioctl(fd, FBIOGET_VSCREENINFO, &v);
    printf("put=%d pan=%d now %ux%u virt %ux%u bpp %u\n", r1, r2, v.xres, v.yres, v.xres_virtual, v.yres_virtual, v.bits_per_pixel);
    return 0;
}
