/* membw: RAM vs framebuffer bandwidth + 90-degree rotation cost on MSM8909 (Cortex-A7).
   build (in chroot): gcc -O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -o /root/perf/membw membw.c
   usage: membw [nofb]     (fb tests save and restore the framebuffer contents) */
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

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
#define W 1280 /* logical landscape */
#define H 800
static volatile uint32_t sink;

static void neon_copy(void *d, const void *s, size_t n) {
  uint8_t *dp = d; const uint8_t *sp = s;
  for (; n >= 64; n -= 64, dp += 64, sp += 64) {
    uint8x16x4_t v = vld1q_u8_x4(sp);
    vst1q_u8_x4(dp, v);
  }
  memcpy(dp, sp, n);
}
static void neon_set(void *d, size_t n) {
  uint8_t *dp = d; uint8x16_t z = vdupq_n_u8(0x5a);
  for (; n >= 64; n -= 64, dp += 64) { vst1q_u8(dp, z); vst1q_u8(dp + 16, z); vst1q_u8(dp + 32, z); vst1q_u8(dp + 48, z); }
}
static uint32_t neon_read(const void *s, size_t n) {
  const uint32_t *p = s; uint32x4_t a = vdupq_n_u32(0);
  for (; n >= 64; n -= 64, p += 16) { a = vaddq_u32(a, vld1q_u32(p)); a = vaddq_u32(a, vld1q_u32(p + 4)); a = vaddq_u32(a, vld1q_u32(p + 8)); a = vaddq_u32(a, vld1q_u32(p + 12)); }
  return vgetq_lane_u32(a, 0) + vgetq_lane_u32(a, 3);
}

/* Rotation CW: logical (x,y) in 1280x800 -> physical fb (px,py) in 800x1280 portrait.
   Xorg RR_Rotate_90 / "CW": px = H-1-y, py = x  (direction does not matter for cost). */
static void rot_naive(uint16_t *dst, int dstride, const uint16_t *src, int x0, int y0, int w, int h) {
  /* same loop shape as xserver shadowUpdateRotate16 (walks source rows, scatters to dst columns) */
  for (int y = y0; y < y0 + h; y++)
    for (int x = x0; x < x0 + w; x++) dst[x * dstride + (H - 1 - y)] = src[y * W + x];
}
static void rot_dstorder(uint16_t *dst, int dstride, const uint16_t *src, int x0, int y0, int w, int h) {
  /* walk destination sequentially (good for write-combined fb), gather from source */
  for (int x = x0; x < x0 + w; x++) {
    uint16_t *d = dst + x * dstride + (H - y0 - h);
    for (int y = y0 + h - 1; y >= y0; y--) *d++ = src[y * W + x];
  }
}
/* NEON 8x8 transpose of 16-bit tiles, writing full 16-byte rows to dst */
static inline void tr8x8(uint16_t *d, int ds, const uint16_t *s, int ss) {
  /* load 8 source rows (reversed order => rotate CW), transpose */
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
static void rot_neon(uint16_t *dst, int dstride, const uint16_t *src, int x0, int y0, int w, int h) {
  /* x0,y0,w,h multiples of 8; dst row px = x, column = H-1-y */
  for (int x = x0; x < x0 + w; x += 8)
    for (int y = y0 + h - 8; y >= y0; y -= 8) tr8x8(dst + x * dstride + (H - 8 - y), dstride, src + y * W + x, W);
}
/* NEON rotate into a cached strip, then stream the strip to fb with big sequential stores */
static void rot_neon_strip(uint16_t *dst, int dstride, const uint16_t *src, int x0, int y0, int w, int h) {
  static uint16_t strip[8 * 800] __attribute__((aligned(64)));
  for (int x = x0; x < x0 + w; x += 8) {
    for (int y = y0 + h - 8; y >= y0; y -= 8) tr8x8(strip + (y0 + h - 8 - y), h, src + y * W + x, W);
    for (int r = 0; r < 8; r++) neon_copy(dst + (x + r) * dstride + (H - y0 - h), strip + r * h, h * 2);
  }
}
typedef void (*rotfn)(uint16_t *, int, const uint16_t *, int, int, int, int);

#define BEST(label, mb, expr, reps) do { double _b = 1e9; for (int _r = 0; _r < (reps); _r++) { double _t = now(); expr; _t = now() - _t; if (_t < _b) _b = _t; } \
  printf("%-46s %8.3f ms  %7.0f MB/s\n", label, _b, (mb) > 0 ? (mb) / (_b / 1e3) : 0); } while (0)

int main(int argc, char **argv) {
  size_t N = 16 << 20;
  uint8_t *a = aligned_alloc(64, N), *b = aligned_alloc(64, N);
  memset(a, 1, N); memset(b, 2, N);
  double mb = N / 1048576.0;
  printf("== cached DRAM (16 MB buffers) ==\n");
  BEST("memcpy 16MB", mb, memcpy(b, a, N), 5);
  BEST("neon copy 16MB", mb, neon_copy(b, a, N), 5);
  BEST("memset 16MB", mb, memset(b, 3, N), 5);
  BEST("neon store 16MB", mb, neon_set(b, N), 5);
  BEST("neon read 16MB", mb, sink = neon_read(a, N), 5);
  printf("== L2-resident (256 KB) ==\n");
  BEST("memcpy 256KB x64", 16.0, for (int i = 0; i < 64; i++) memcpy(b, a, 256 << 10), 5);
  BEST("neon read 256KB x64", 16.0, for (int i = 0; i < 64; i++) sink = neon_read(a, 256 << 10), 5);

  uint16_t *shadow = (uint16_t *)a, *ram_fb = (uint16_t *)b;
  for (int i = 0; i < W * H; i++) shadow[i] = i * 2654435761u >> 16;
  double fmb = W * H * 2 / 1048576.0;
  struct { const char *n; rotfn f; } R[] = {{"naive(src-order, like shadowUpdateRotate16)", rot_naive}, {"dst-order scalar", rot_dstorder}, {"NEON 8x8 tiles", rot_neon}, {"NEON 8x8 via cached strip", rot_neon_strip}};
  printf("== rotate 1280x800 RGB565 -> 800x1280, destination = cached RAM ==\n");
  for (int k = 0; k < 4; k++) BEST(R[k].n, fmb, R[k].f(ram_fb, H, shadow, 0, 0, W, H), 5);
  printf("== rotate 400x300 dirty rect (window drag tile), dest cached RAM ==\n");
  for (int k = 0; k < 4; k++) BEST(R[k].n, 400 * 304 * 2 / 1048576.0, R[k].f(ram_fb, H, shadow, 400, 200, 400, 304), 10);

  if (argc > 1 && !strcmp(argv[1], "nofb")) return 0;
  int fd = open("/dev/graphics/fb0", O_RDWR);
  if (fd < 0) { perror("fb0"); return 1; }
  struct fb_var_screeninfo v; struct fb_fix_screeninfo f;
  ioctl(fd, FBIOGET_VSCREENINFO, &v); ioctl(fd, FBIOGET_FSCREENINFO, &f);
  printf("fb: %ux%u virt %ux%u bpp %u line %u smem_len %u smem_start 0x%lx\n", v.xres, v.yres, v.xres_virtual, v.yres_virtual, v.bits_per_pixel, f.line_length, f.smem_len, f.smem_start);
  size_t fbsz = (size_t)f.line_length * v.yres;
  uint16_t *fb = mmap(0, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (fb == MAP_FAILED) { perror("mmap"); return 1; }
  uint8_t *save = malloc(fbsz);
  double t0 = now(); memcpy(save, fb, fbsz); double tread = now() - t0;
  double fbmb = fbsz / 1048576.0;
  printf("== framebuffer (/dev/graphics/fb0 mmap, %.2f MB/frame) ==\n", fbmb);
  printf("%-46s %8.3f ms  %7.0f MB/s\n", "memcpy fb->RAM (first)", tread, fbmb / (tread / 1e3));
  BEST("neon read fb", fbmb, sink = neon_read(fb, fbsz), 3);
  BEST("memcpy RAM->fb", fbmb, memcpy(fb, save, fbsz), 5);
  BEST("neon copy RAM->fb", fbmb, neon_copy(fb, save, fbsz), 5);
  BEST("neon store fb", fbmb, neon_set(fb, fbsz), 5);
  int ls = f.line_length / 2;
  printf("== rotate 1280x800 -> fb (full frame) ==\n");
  for (int k = 0; k < 4; k++) BEST(R[k].n, fmb, R[k].f(fb, ls, shadow, 0, 0, W, H), 5);
  printf("== rotate 400x304 dirty rect -> fb ==\n");
  for (int k = 0; k < 4; k++) BEST(R[k].n, 400 * 304 * 2 / 1048576.0, R[k].f(fb, ls, shadow, 400, 200, 400, 304), 10);
  memcpy(fb, save, fbsz);
  /* pan timing: does FBIOPAN_DISPLAY block for vsync? */
  printf("== FBIOPAN_DISPLAY timing (yoffset 0) ==\n");
  double ts[12];
  for (int i = 0; i < 12; i++) { v.yoffset = 0; v.activate = FB_ACTIVATE_VBL; double t = now(); int r = ioctl(fd, FBIOPAN_DISPLAY, &v); ts[i] = now() - t; if (r) perror("pan"); }
  for (int i = 0; i < 12; i++) printf("%.2f ", ts[i]);
  printf(" ms\n");
  double tp = now(); for (int i = 0; i < 60; i++) ioctl(fd, FBIOPAN_DISPLAY, &v); tp = now() - tp;
  printf("60 pans: %.1f ms => %.1f Hz if vsync-locked\n", tp, 60 / (tp / 1e3));
  memcpy(fb, save, fbsz); ioctl(fd, FBIOPAN_DISPLAY, &v);
  return 0;
}
