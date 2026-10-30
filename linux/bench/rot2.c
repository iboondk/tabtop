/* rot2: cache-blocked NEON 90-degree rotation (1280x800 landscape RGB565 shadow -> 800x1280 portrait fb),
   the candidate replacement for xserver's shadowUpdateRotatePacked. Compares tile/block shapes,
   destination cached RAM vs the real write-combined fb. Saves/restores the visible fb page.
   gcc -O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -o rot2 rot2.c
   usage: rot2 [nofb] */
#include <arm_neon.h>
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
#define W 1280
#define H 800
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

/* 8x8 transpose of 16-bit pixels with CW rotation: src rows read bottom-up */
static inline void tr8x8(uint16_t *d, int ds, const uint16_t *s, int ss) {
  uint16x8_t r0 = vld1q_u16(s + 7 * ss), r1 = vld1q_u16(s + 6 * ss), r2 = vld1q_u16(s + 5 * ss), r3 = vld1q_u16(s + 4 * ss);
  uint16x8_t r4 = vld1q_u16(s + 3 * ss), r5 = vld1q_u16(s + 2 * ss), r6 = vld1q_u16(s + 1 * ss), r7 = vld1q_u16(s + 0 * ss);
  uint16x8x2_t a0 = vtrnq_u16(r0, r1), a1 = vtrnq_u16(r2, r3), a2 = vtrnq_u16(r4, r5), a3 = vtrnq_u16(r6, r7);
  uint32x4x2_t b0 = vtrnq_u32(vreinterpretq_u32_u16(a0.val[0]), vreinterpretq_u32_u16(a1.val[0]));
  uint32x4x2_t b1 = vtrnq_u32(vreinterpretq_u32_u16(a0.val[1]), vreinterpretq_u32_u16(a1.val[1]));
  uint32x4x2_t b2 = vtrnq_u32(vreinterpretq_u32_u16(a2.val[0]), vreinterpretq_u32_u16(a3.val[0]));
  uint32x4x2_t b3 = vtrnq_u32(vreinterpretq_u32_u16(a2.val[1]), vreinterpretq_u32_u16(a3.val[1]));
#define CMB(lo, hi) vcombine_u16(vreinterpret_u16_u32(lo), vreinterpret_u16_u32(hi))
  vst1q_u16(d + 0 * ds, CMB(vget_low_u32(b0.val[0]), vget_low_u32(b2.val[0])));
  vst1q_u16(d + 1 * ds, CMB(vget_low_u32(b1.val[0]), vget_low_u32(b3.val[0])));
  vst1q_u16(d + 2 * ds, CMB(vget_low_u32(b0.val[1]), vget_low_u32(b2.val[1])));
  vst1q_u16(d + 3 * ds, CMB(vget_low_u32(b1.val[1]), vget_low_u32(b3.val[1])));
  vst1q_u16(d + 4 * ds, CMB(vget_high_u32(b0.val[0]), vget_high_u32(b2.val[0])));
  vst1q_u16(d + 5 * ds, CMB(vget_high_u32(b1.val[0]), vget_high_u32(b3.val[0])));
  vst1q_u16(d + 6 * ds, CMB(vget_high_u32(b0.val[1]), vget_high_u32(b2.val[1])));
  vst1q_u16(d + 7 * ds, CMB(vget_high_u32(b1.val[1]), vget_high_u32(b3.val[1])));
}
/* blocked: process BX source columns x BY source rows at a time so the source block stays in L1/L2 and
   each destination row segment (BY pixels) is written contiguously. x0,y0,w,h multiples of 8. */
static void rot_blocked(uint16_t *dst, int ds, const uint16_t *src, int x0, int y0, int w, int h, int BX, int BY) {
  for (int by = y0; by < y0 + h; by += BY) {
    int ye = by + BY < y0 + h ? by + BY : y0 + h;
    for (int bx = x0; bx < x0 + w; bx += BX) {
      int xe = bx + BX < x0 + w ? bx + BX : x0 + w;
      for (int x = bx; x < xe; x += 8)
        for (int y = ye - 8; y >= by; y -= 8) {
          __builtin_prefetch(src + (y - 8) * W + x);
          tr8x8(dst + x * ds + (H - 8 - y), ds, src + y * W + x, W);
        }
    }
  }
}
/* reference: the xserver loop shape (generic packed rotate, per pixel) */
static void rot_naive(uint16_t *dst, int ds, const uint16_t *src, int x0, int y0, int w, int h) {
  for (int y = y0; y < y0 + h; y++)
    for (int x = x0; x < x0 + w; x++) dst[x * ds + (H - 1 - y)] = src[y * W + x];
}
static int check(const uint16_t *dst, int ds, const uint16_t *src) {
  for (int y = 0; y < H; y += 7) for (int x = 0; x < W; x += 5) if (dst[x * ds + (H - 1 - y)] != src[y * W + x]) return 0;
  return 1;
}
#define BEST(label, expr, reps, px) do { double _b = 1e9; for (int _r = 0; _r < (reps); _r++) { double _t = now(); expr; _t = now() - _t; if (_t < _b) _b = _t; } \
  printf("%-40s %7.3f ms  %6.2f ns/px\n", label, _b, _b * 1e6 / (px)); } while (0)

int main(int argc, char **argv) {
  uint16_t *src = aligned_alloc(64, W * H * 2), *ram = aligned_alloc(64, W * H * 2);
  for (int i = 0; i < W * H; i++) src[i] = i * 2654435761u >> 16;
  int shapes[][2] = {{8, 800}, {32, 64}, {64, 64}, {64, 128}, {128, 64}, {32, 256}, {256, 32}, {128, 128}};
  printf("== full frame 1280x800 -> cached RAM ==\n");
  BEST("naive (xserver loop shape)", rot_naive(ram, H, src, 0, 0, W, H), 3, W * H);
  for (int k = 0; k < 8; k++) { char l[64]; snprintf(l, sizeof l, "NEON blocked %dx%d", shapes[k][0], shapes[k][1]); BEST(l, rot_blocked(ram, H, src, 0, 0, W, H, shapes[k][0], shapes[k][1]), 5, W * H); }
  rot_blocked(ram, H, src, 0, 0, W, H, 64, 64); printf("correctness: %s\n", check(ram, H, src) ? "OK" : "MISMATCH");
  if (argc > 1) return 0;
  int fd = open("/dev/graphics/fb0", O_RDWR); struct fb_fix_screeninfo f; struct fb_var_screeninfo v;
  ioctl(fd, FBIOGET_FSCREENINFO, &f); ioctl(fd, FBIOGET_VSCREENINFO, &v);
  uint16_t *fb = mmap(0, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); int ds = f.line_length / 2;
  uint16_t *save = malloc(H * W * 2); memcpy(save, fb, H * W * 2);
  printf("== full frame -> fb (write-combined) ==\n");
  BEST("naive (xserver loop shape)", rot_naive(fb, ds, src, 0, 0, W, H), 3, W * H);
  for (int k = 0; k < 8; k++) { char l[64]; snprintf(l, sizeof l, "NEON blocked %dx%d", shapes[k][0], shapes[k][1]); BEST(l, rot_blocked(fb, ds, src, 0, 0, W, H, shapes[k][0], shapes[k][1]), 5, W * H); }
  printf("== dirty rects -> fb (best shape 64x64) ==\n");
  BEST("1000x704 window-drag damage", rot_blocked(fb, ds, src, 0, 0, 1000, 704, 64, 64), 5, 1000 * 704);
  BEST("400x304", rot_blocked(fb, ds, src, 400, 200, 400, 304, 64, 64), 10, 400 * 304);
  BEST("1280x48 (top bar / dock strip)", rot_blocked(fb, ds, src, 0, 0, 1280, 48, 64, 48), 10, 1280 * 48);
  BEST("48x48 (icon / cursor-sized)", rot_blocked(fb, ds, src, 400, 400, 48, 48, 48, 48), 20, 48 * 48);
  memcpy(fb, save, H * W * 2);
  return 0;
}
