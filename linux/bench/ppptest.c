/* ppptest: probe the MDP3 PPP 2D blit engine (MSMFB_BLIT) on MSM8909 for hardware 90-degree rotation.
   Source = second page of the fb carve-out (landscape 1280x800 RGB565 at offset line_length*yres),
   destination = visible page (portrait 800x1280). Saves/restores the visible page.
   Struct layouts are from msm-3.10 include/uapi/linux/msm_mdp.h.
   gcc -O2 -o ppptest ppptest.c */
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

struct mdp_img { uint32_t width, height, format, offset; int memory_id; uint32_t priv; };
struct mdp_rect { uint32_t x, y, w, h; };
struct mdp_blit_req {
  struct mdp_img src, dst;
  struct mdp_rect src_rect, dst_rect;
  struct { uint32_t r, g, b, alpha; } const_color; /* present in msm-3.10 LA.BR (MDP_BLIT_REQ_VERSION 2) */
  uint32_t alpha, transp_mask, flags;
  int sharpening_strength;
  uint8_t color_space;
  uint32_t fps;
};
struct blit_list { uint32_t count; struct mdp_blit_req req[1]; };
#define MSMFB_BLIT _IOW('m', 2, unsigned int)
#define MDP_RGB_565 0
#define MDP_ROT_90 0x4
#define MDP_FLIP_LR 0x1
#define MDP_FLIP_UD 0x2
#define MDP_MEMORY_ID_TYPE_FB 0x00001000
#define MDP_ALPHA_NOP 0xff
#define MDP_TRANSP_NOP 0xffffffff

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static int blit(int fd, uint32_t flags, int sx, int sy, int w, int h, int dx, int dy, int dw, int dh, uint32_t srcoff) {
  struct blit_list l; memset(&l, 0, sizeof l);
  l.count = 1;
  struct mdp_blit_req *r = &l.req[0];
  r->src = (struct mdp_img){1280, 800, MDP_RGB_565, srcoff, fd, MDP_MEMORY_ID_TYPE_FB};
  r->dst = (struct mdp_img){800, 1280, MDP_RGB_565, 0, fd, MDP_MEMORY_ID_TYPE_FB};
  r->src_rect = (struct mdp_rect){sx, sy, w, h};
  r->dst_rect = (struct mdp_rect){dx, dy, dw, dh};
  r->alpha = MDP_ALPHA_NOP; r->transp_mask = MDP_TRANSP_NOP; r->flags = flags;
  return ioctl(fd, MSMFB_BLIT, &l);
}

int main(int argc, char **argv) {
  int fd = open("/dev/graphics/fb0", O_RDWR);
  struct fb_var_screeninfo v; struct fb_fix_screeninfo f;
  ioctl(fd, FBIOGET_VSCREENINFO, &v); ioctl(fd, FBIOGET_FSCREENINFO, &f);
  size_t page = (size_t)f.line_length * v.yres;
  printf("struct mdp_blit_req = %zu bytes; fb page %zu, smem_len %u\n", sizeof(struct mdp_blit_req), page, f.smem_len);
  if (f.smem_len < 2 * page) { printf("no second page\n"); return 1; }
  uint8_t *fb = mmap(0, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  uint8_t *save = malloc(page); memcpy(save, fb, page);
  /* fill landscape source in page 2 with a recognisable pattern (gradient + bars) */
  uint16_t *src = (uint16_t *)(fb + page);
  for (int y = 0; y < 800; y++) for (int x = 0; x < 1280; x++) src[y * 1280 + x] = (x < 64 || y < 64) ? 0xf800 : (uint16_t)(((x >> 3) & 31) | (((y >> 3) & 63) << 5));
  int hold = argc > 1 ? atoi(argv[1]) : 0;
  struct { const char *n; uint32_t fl; int dw, dh; } T[] = {
    {"ROT_90, dst_rect 800x1280", MDP_ROT_90, 800, 1280},
    {"ROT_90, dst_rect 1280x800", MDP_ROT_90, 1280, 800},
    {"no rotation 800x800 copy", 0, 800, 800},
  };
  for (int k = 0; k < 3; k++) {
    int sw = k == 2 ? 800 : 1280, sh = 800;
    double t = now(); int rc = blit(fd, T[k].fl, 0, 0, sw, sh, 0, 0, T[k].dw, T[k].dh, page); t = now() - t;
    printf("%-30s rc=%d errno=%d (%s) %.2f ms\n", T[k].n, rc, rc ? errno : 0, rc ? strerror(errno) : "ok", t);
    if (rc == 0) {
      /* check: with CW rotation, src (0,0) red corner must land in some dst corner */
      uint16_t *d = (uint16_t *)fb;
      printf("   dst corners: TL %04x TR %04x BL %04x BR %04x  centre %04x\n", d[0], d[799], d[1279 * 800], d[1279 * 800 + 799], d[640 * 800 + 400]);
      double best = 1e9; for (int i = 0; i < 10; i++) { double t1 = now(); blit(fd, T[k].fl, 0, 0, sw, sh, 0, 0, T[k].dw, T[k].dh, page); t1 = now() - t1; if (t1 < best) best = t1; }
      printf("   best of 10: %.2f ms\n", best);
      /* dirty-rect sized blit 400x304 */
      if (T[k].fl & MDP_ROT_90) {
        double b2 = 1e9; int rc2 = 0; for (int i = 0; i < 10; i++) { double t1 = now(); rc2 = blit(fd, T[k].fl, 400, 200, 400, 304, 800 - 200 - 304, 400, T[k].dw == 800 ? 304 : 400, T[k].dw == 800 ? 400 : 304, page); t1 = now() - t1; if (t1 < b2) b2 = t1; }
        printf("   400x304 rect: rc=%d best %.2f ms\n", rc2, b2);
      }
      if (hold) sleep(hold);
    }
  }
  memcpy(fb, save, page);
  v.yoffset = 0; v.activate = FB_ACTIVATE_VBL; ioctl(fd, FBIOPAN_DISPLAY, &v);
  return 0;
}
