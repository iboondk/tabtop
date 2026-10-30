/* rot3: rotation kernel variants for shadowneon, measured into the HIDDEN fb page (page 1 of the 2-page fb),
   so nothing visible changes. Shadow 1280x800 RGB565 -> fb 800x1280, mapping 0 (px = 799 - y, py = x).
   A  = shipped kernel (8x8 tiles, 256x32 cache blocks, 16-byte stores scattered over 8 fb rows)
   S32/S64 = stripes of 32/64 shadow rows: per 8 shadow columns, 4/8 tiles are transposed and every fb row
            gets one 64/128-byte contiguous burst (full write-combine lines), source lines reused from L1.
   gcc -O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -o rot3 rot3.c */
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
#define SW 1280
#define SH 800
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static inline void tr(uint16x8_t r[8], uint16x8_t o[8]) {
  uint16x8x2_t a0 = vtrnq_u16(r[0], r[1]), a1 = vtrnq_u16(r[2], r[3]), a2 = vtrnq_u16(r[4], r[5]), a3 = vtrnq_u16(r[6], r[7]);
  uint32x4x2_t b0 = vtrnq_u32(vreinterpretq_u32_u16(a0.val[0]), vreinterpretq_u32_u16(a1.val[0]));
  uint32x4x2_t b1 = vtrnq_u32(vreinterpretq_u32_u16(a0.val[1]), vreinterpretq_u32_u16(a1.val[1]));
  uint32x4x2_t b2 = vtrnq_u32(vreinterpretq_u32_u16(a2.val[0]), vreinterpretq_u32_u16(a3.val[0]));
  uint32x4x2_t b3 = vtrnq_u32(vreinterpretq_u32_u16(a2.val[1]), vreinterpretq_u32_u16(a3.val[1]));
#define CMB(lo, hi) vcombine_u16(vreinterpret_u16_u32(lo), vreinterpret_u16_u32(hi))
  o[0] = CMB(vget_low_u32(b0.val[0]), vget_low_u32(b2.val[0]));
  o[1] = CMB(vget_low_u32(b1.val[0]), vget_low_u32(b3.val[0]));
  o[2] = CMB(vget_low_u32(b0.val[1]), vget_low_u32(b2.val[1]));
  o[3] = CMB(vget_low_u32(b1.val[1]), vget_low_u32(b3.val[1]));
  o[4] = CMB(vget_high_u32(b0.val[0]), vget_high_u32(b2.val[0]));
  o[5] = CMB(vget_high_u32(b1.val[0]), vget_high_u32(b3.val[0]));
  o[6] = CMB(vget_high_u32(b0.val[1]), vget_high_u32(b2.val[1]));
  o[7] = CMB(vget_high_u32(b1.val[1]), vget_high_u32(b3.val[1]));
}
static void rotA(uint16_t *fb, int fs, const uint16_t *sh, int ss, int x1, int y1, int x2, int y2) {
  enum { BX = 256, BY = 32 };
  uint16x8_t r[8], o[8];
  for (int by = y1; by < y2; by += BY) {
    int ye = by + BY < y2 ? by + BY : y2;
    for (int bx = x1; bx < x2; bx += BX) {
      int xe = bx + BX < x2 ? bx + BX : x2;
      for (int x = bx; x < xe; x += 8)
        for (int y = by; y < ye; y += 8) {
          const uint16_t *s = sh + y * ss + x;
          for (int k = 0; k < 8; k++) r[k] = vld1q_u16(s + (7 - k) * ss);
          tr(r, o);
          uint16_t *d = fb + x * fs + (SH - 8 - y);
          for (int c = 0; c < 8; c++) vst1q_u16(d + c * fs, o[c]);
        }
    }
  }
}
/* stripe of T tiles (T*8 shadow rows): out row c of fb gets T*16 contiguous bytes */
#define STRIPE(T) \
static void rotS##T(uint16_t *fb, int fs, const uint16_t *sh, int ss, int x1, int y1, int x2, int y2) { \
  uint16x8_t r[8], o[T][8]; \
  for (int by = y1; by + 8 * T <= y2; by += 8 * T) { \
    for (int x = x1; x < x2; x += 8) { \
      for (int t = 0; t < T; t++) { \
        const uint16_t *s = sh + (by + 8 * t) * ss + x; \
        for (int k = 0; k < 8; k++) r[k] = vld1q_u16(s + (7 - k) * ss); \
        tr(r, o[t]); \
      } \
      uint16_t *d = fb + x * fs + (SH - 8 * T - by); \
      for (int c = 0; c < 8; c++) { uint16_t *dd = d + c * fs; \
        for (int t = 0; t < T; t++) vst1q_u16(dd + 8 * (T - 1 - t), o[t][c]); } \
    } \
  } \
}
STRIPE(4)
STRIPE(8)
STRIPE(2)
/* S4 with explicit asm 64-byte aligned stores (vst1.16 {q0,q1},[r:128]) */
static void rotS4a(uint16_t *fb, int fs, const uint16_t *sh, int ss, int x1, int y1, int x2, int y2) {
  uint16x8_t r[8], o[4][8];
  for (int by = y1; by + 32 <= y2; by += 32) {
    for (int x = x1; x < x2; x += 8) {
      for (int t = 0; t < 4; t++) {
        const uint16_t *s = sh + (by + 8 * t) * ss + x;
        for (int k = 0; k < 8; k++) r[k] = vld1q_u16(s + (7 - k) * ss);
        tr(r, o[t]);
      }
      uint16_t *d = fb + x * fs + (SH - 32 - by);
      for (int c = 0; c < 8; c++) {
        uint16x8x4_t q = {{o[3][c], o[2][c], o[1][c], o[0][c]}};
        uint16_t *dd = d + c * fs;
        vst1q_u16_x4(dd, q);
      }
    }
  }
}

/* A + software prefetch of the source lines PD pixels ahead (each tile row touches 16 B of a 64 B line;
   32 concurrent row streams are too many for the A7 hardware prefetcher) */
#define APF(PD) \
static void rotA##PD(uint16_t *fb, int fs, const uint16_t *sh, int ss, int x1, int y1, int x2, int y2) { \
  enum { BX = 256, BY = 32 }; \
  uint16x8_t r[8], o[8]; \
  for (int by = y1; by < y2; by += BY) { \
    int ye = by + BY < y2 ? by + BY : y2; \
    for (int bx = x1; bx < x2; bx += BX) { \
      int xe = bx + BX < x2 ? bx + BX : x2; \
      for (int x = bx; x < xe; x += 8) \
        for (int y = by; y < ye; y += 8) { \
          const uint16_t *s = sh + y * ss + x; \
          if ((x & 31) == 0) for (int k = 0; k < 8; k++) __builtin_prefetch(s + k * ss + PD); \
          for (int k = 0; k < 8; k++) r[k] = vld1q_u16(s + (7 - k) * ss); \
          tr(r, o); \
          uint16_t *d = fb + x * fs + (SH - 8 - y); \
          for (int c = 0; c < 8; c++) vst1q_u16(d + c * fs, o[c]); \
        } \
    } \
  } \
}
APF(32)
APF(64)
APF(128)
/* rows-first: a block of BY rows x all columns, prefetching the next block's rows sequentially */
static void rotR(uint16_t *fb, int fs, const uint16_t *sh, int ss, int x1, int y1, int x2, int y2) {
  enum { BX = 128, BY = 32 };
  uint16x8_t r[8], o[8];
  for (int by = y1; by < y2; by += BY) {
    int ye = by + BY < y2 ? by + BY : y2;
    for (int bx = x1; bx < x2; bx += BX) {
      int xe = bx + BX < x2 ? bx + BX : x2;
      /* prefetch the next block (bx+BX) of this row band: BY rows x 256 B = 4 lines each */
      if (xe < x2) for (int y = by; y < ye; y++) for (int l = 0; l < BX; l += 32) __builtin_prefetch(sh + y * ss + xe + l);
      for (int x = bx; x < xe; x += 8)
        for (int y = by; y < ye; y += 8) {
          const uint16_t *s = sh + y * ss + x;
          for (int k = 0; k < 8; k++) r[k] = vld1q_u16(s + (7 - k) * ss);
          tr(r, o);
          uint16_t *d = fb + x * fs + (SH - 8 - y);
          for (int c = 0; c < 8; c++) vst1q_u16(d + c * fs, o[c]);
        }
    }
  }
}

/* prefetch 32 px ahead, block shape BXxBY */
#define APB(BXV, BYV) \
static void rotP_##BXV##_##BYV(uint16_t *fb, int fs, const uint16_t *sh, int ss, int x1, int y1, int x2, int y2) { \
  enum { BX = BXV, BY = BYV }; \
  uint16x8_t r[8], o[8]; \
  for (int by = y1; by < y2; by += BY) { \
    int ye = by + BY < y2 ? by + BY : y2; \
    for (int bx = x1; bx < x2; bx += BX) { \
      int xe = bx + BX < x2 ? bx + BX : x2; \
      for (int x = bx; x < xe; x += 8) \
        for (int y = by; y < ye; y += 8) { \
          const uint16_t *s = sh + y * ss + x; \
          if ((x & 31) == 0) for (int k = 0; k < 8; k++) __builtin_prefetch(s + k * ss + 32); \
          for (int k = 0; k < 8; k++) r[k] = vld1q_u16(s + (7 - k) * ss); \
          tr(r, o); \
          uint16_t *d = fb + x * fs + (SH - 8 - y); \
          for (int c = 0; c < 8; c++) vst1q_u16(d + c * fs, o[c]); \
        } \
    } \
  } \
}
APB(1280, 32)
APB(1280, 16)
APB(128, 64)
APB(64, 64)
static int check(const uint16_t *fb, int fs, const uint16_t *sh) {
  for (int y = 0; y < SH; y += 3) for (int x = 0; x < SW; x += 5) if (fb[x * fs + (SH - 1 - y)] != sh[y * SW + x]) return 0;
  return 1;
}
typedef void (*rotf)(uint16_t *, int, const uint16_t *, int, int, int, int, int);
int main(void) {
  int fd = open("/dev/graphics/fb0", O_RDWR); struct fb_fix_screeninfo f; struct fb_var_screeninfo v;
  ioctl(fd, FBIOGET_FSCREENINFO, &f); ioctl(fd, FBIOGET_VSCREENINFO, &v);
  if (v.yres_virtual < 2 * v.yres) { printf("fb has one page (yres_virtual %u); not touching it\n", v.yres_virtual); return 1; }
  int vis = v.yoffset >= v.yres;
  uint8_t *m = mmap(0, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  uint16_t *fb = (uint16_t *)(m + (size_t)(1 - vis) * f.line_length * v.yres); int fs = f.line_length / 2;
  uint16_t *ram = aligned_alloc(64, SW * SH * 2);
  uint16_t *sh = aligned_alloc(64, SW * SH * 2);
  for (int i = 0; i < SW * SH; i++) sh[i] = i * 2654435761u >> 16;
  printf("writing hidden page %d (visible %d)\n", 1 - vis, vis);
  struct { const char *n; rotf f; } V[] = {{"A  shipped 8x8 tiles, 256x32 blocks", rotA}, {"S2 stripes 16 rows, 32 B bursts", rotS2},
    {"S4 stripes 32 rows, 64 B bursts", rotS4}, {"S4a S4 with vst1 x4", rotS4a}, {"S8 stripes 64 rows, 128 B bursts", rotS8},
    {"A+PLD 32 px ahead", rotA32}, {"A+PLD 64 px ahead", rotA64}, {"A+PLD 128 px ahead", rotA128}, {"R 128x32 blocks, next block prefetched", rotR},
    {"PLD32 1280x32", rotP_1280_32}, {"PLD32 1280x16", rotP_1280_16}, {"PLD32 128x64", rotP_128_64}, {"PLD32 64x64", rotP_64_64}};
  for (int dst = 0; dst < 2; dst++) {
    uint16_t *D = dst ? fb : ram;
    printf("== destination: %s ==\n", dst ? "fb (write-combined)" : "cached RAM");
    for (int k = 0; k < 13; k++) {
      double best = 1e9, sum = 0; int n = 15;
      for (int i = 0; i < n; i++) { double t = now(); V[k].f(D, dst ? fs : SH, sh, SW, 0, 0, SW, SH); t = now() - t; sum += t; if (t < best) best = t; }
      double b2 = 1e9; for (int i = 0; i < 15; i++) { double t = now(); V[k].f(D, dst ? fs : SH, sh, SW, 0, 64, 1000, 64 + 704); t = now() - t; if (t < b2) b2 = t; }
      printf("%-38s full %5.2f ms (avg %5.2f, %.2f ns/px)  1000x704 %5.2f ms  %s\n", V[k].n, best, sum / n, best * 1e6 / (SW * SH), b2,
             check(D, dst ? fs : SH, sh) ? "ok" : "MISMATCH");
    }
  }
  return 0;
}
