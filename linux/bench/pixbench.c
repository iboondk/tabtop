/* pixbench: is pixman using NEON on this device, and what do typical 2D ops cost?
   gcc -O2 -o /root/perf/pixbench pixbench.c -I/usr/include/pixman-1 -lpixman-1
   compare:  ./pixbench   vs   PIXMAN_DISABLE="arm-neon arm-simd" ./pixbench */
#include <pixman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
#define W 1280
#define H 800
#define RUN(name, expr) do { double b = 1e9; for (int r = 0; r < 6; r++) { double t = now(); expr; t = now() - t; if (t < b) b = t; } printf("%-44s %7.2f ms\n", name, b); } while (0)
int main(void) {
  uint32_t *b565a = calloc(W * H, 2), *b565b = calloc(W * H, 2), *b8888 = malloc(W * H * 4), *b8888b = malloc(W * H * 4);
  for (int i = 0; i < W * H; i++) b8888[i] = (i * 2654435761u) | 0x80000000u, b8888b[i] = 0xff336699;
  pixman_image_t *d565 = pixman_image_create_bits(PIXMAN_r5g6b5, W, H, b565a, W * 2);
  pixman_image_t *s565 = pixman_image_create_bits(PIXMAN_r5g6b5, W, H, b565b, W * 2);
  pixman_image_t *sargb = pixman_image_create_bits(PIXMAN_a8r8g8b8, W, H, b8888, W * 4);
  pixman_image_t *dxrgb = pixman_image_create_bits(PIXMAN_x8r8g8b8, W, H, b8888b, W * 4);
  pixman_color_t c = {0x2000, 0x4000, 0x6000, 0x8000};
  pixman_image_t *solid = pixman_image_create_solid_fill(&c);
  RUN("SRC 565->565 full (copy)", pixman_image_composite32(PIXMAN_OP_SRC, s565, 0, d565, 0, 0, 0, 0, 0, 0, W, H));
  RUN("SRC 8888->565 full (convert)", pixman_image_composite32(PIXMAN_OP_SRC, sargb, 0, d565, 0, 0, 0, 0, 0, 0, W, H));
  RUN("OVER argb->565 full (shadowed window)", pixman_image_composite32(PIXMAN_OP_OVER, sargb, 0, d565, 0, 0, 0, 0, 0, 0, W, H));
  RUN("OVER argb->x8888 full", pixman_image_composite32(PIXMAN_OP_OVER, sargb, 0, dxrgb, 0, 0, 0, 0, 0, 0, W, H));
  RUN("OVER solid(50%)->565 full (dim)", pixman_image_composite32(PIXMAN_OP_OVER, solid, 0, d565, 0, 0, 0, 0, 0, 0, W, H));
  RUN("fill 565 full", pixman_fill(b565a, W / 2, 16, 0, 0, W, H, 0x1234));
  pixman_transform_t t; pixman_transform_init_scale(&t, pixman_double_to_fixed(1 / 0.6), pixman_double_to_fixed(1 / 0.6));
  pixman_image_set_transform(sargb, &t);
  pixman_image_set_filter(sargb, PIXMAN_FILTER_BILINEAR, 0, 0);
  RUN("bilinear scale .6 argb->565", pixman_image_composite32(PIXMAN_OP_SRC, sargb, 0, d565, 0, 0, 0, 0, 0, 0, W * 6 / 10, H * 6 / 10));
  RUN("bilinear scale .6 argb->x8888", pixman_image_composite32(PIXMAN_OP_SRC, sargb, 0, dxrgb, 0, 0, 0, 0, 0, 0, W * 6 / 10, H * 6 / 10));
  pixman_image_set_filter(sargb, PIXMAN_FILTER_NEAREST, 0, 0);
  RUN("nearest scale .6 argb->565", pixman_image_composite32(PIXMAN_OP_SRC, sargb, 0, d565, 0, 0, 0, 0, 0, 0, W * 6 / 10, H * 6 / 10));
  return 0;
}
