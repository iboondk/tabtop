/* iontest: allocate a cached ION buffer as a landscape 1280x800 RGB565 "shadow", render into it with the CPU
   at full cached-RAM speed, clean the D-cache for it, then have the MDP3 PPP rotate it onto the panel.
   This is the core of a zero-CPU-rotation display path.  ABI from msm-3.10 (see kernel-ref/).
   gcc -O2 -o iontest iontest.c ;  ./iontest [cached=1] [hold_seconds=0] */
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

struct ion_allocation_data { size_t len, align; unsigned heap_id_mask, flags; int handle; };
struct ion_fd_data { int handle, fd; };
struct ion_handle_data { int handle; };
struct ion_flush_data { int handle; int fd; void *vaddr; unsigned offset, length; };
#define ION_IOC_ALLOC _IOWR('I', 0, struct ion_allocation_data)
#define ION_IOC_FREE _IOWR('I', 1, struct ion_handle_data)
#define ION_IOC_SHARE _IOWR('I', 4, struct ion_fd_data)
#define ION_IOC_CLEAN_CACHES _IOWR('M', 0, struct ion_flush_data)
#define ION_SYSTEM_HEAP_ID 25
#define ION_FLAG_CACHED 1

struct mdp_img { uint32_t width, height, format, offset; int memory_id; uint32_t priv; };
struct mdp_rect { uint32_t x, y, w, h; };
struct mdp_blit_req {
  struct mdp_img src, dst; struct mdp_rect src_rect, dst_rect;
  struct { uint32_t r, g, b, alpha; } const_color;
  uint32_t alpha, transp_mask, flags; int sharpening_strength; uint8_t color_space; uint32_t fps;
};
struct blit_list { uint32_t count; struct mdp_blit_req req[1]; };
#define MSMFB_BLIT _IOW('m', 2, unsigned int)
#define MDP_RGB_565 0
#define MDP_ROT_90 0x4
#define MDP_MEMORY_ID_TYPE_FB 0x00001000

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double cpu(void) { struct timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

int main(int argc, char **argv) {
  int cached = argc > 1 ? atoi(argv[1]) : 1, hold = argc > 2 ? atoi(argv[2]) : 0;
  int ion = open("/dev/ion", O_RDONLY), fb = open("/dev/graphics/fb0", O_RDWR);
  if (ion < 0 || fb < 0) { perror("open"); return 1; }
  size_t len = 1280 * 800 * 2;
  struct ion_allocation_data a = {len, 4096, 1u << ION_SYSTEM_HEAP_ID, cached ? ION_FLAG_CACHED : 0, 0};
  double t = now();
  if (ioctl(ion, ION_IOC_ALLOC, &a)) { perror("ION_IOC_ALLOC"); return 1; }
  struct ion_fd_data sh = {a.handle, -1};
  if (ioctl(ion, ION_IOC_SHARE, &sh)) { perror("ION_IOC_SHARE"); return 1; }
  printf("ion alloc+share %.2f ms (cached=%d) fd %d\n", now() - t, cached, sh.fd);
  uint16_t *p = mmap(0, len, PROT_READ | PROT_WRITE, MAP_SHARED, sh.fd, 0);
  if (p == MAP_FAILED) { perror("mmap ion"); return 1; }
  /* CPU write/read speed on the ION mapping */
  double best = 1e9; for (int i = 0; i < 5; i++) { t = now(); memset(p, i, len); t = now() - t; if (t < best) best = t; }
  printf("memset ion buffer: %.2f ms (%.0f MB/s)\n", best, len / 1048576.0 / (best / 1e3));
  volatile uint32_t s = 0; best = 1e9; for (int i = 0; i < 3; i++) { t = now(); for (size_t k = 0; k < len / 4; k += 8) s += ((uint32_t *)p)[k]; t = now() - t; if (t < best) best = t; }
  printf("read ion buffer: %.2f ms\n", best);
  for (int y = 0; y < 800; y++) for (int x = 0; x < 1280; x++) p[y * 1280 + x] = (x < 64 || y < 64) ? 0x07e0 : (uint16_t)(((x >> 3) & 31) << 11 | ((y >> 3) & 63) << 5);
  struct ion_flush_data fl = {a.handle, sh.fd, p, 0, len};
  t = now(); int frc = ioctl(ion, ION_IOC_CLEAN_CACHES, &fl); printf("clean caches (2MB): rc=%d %.2f ms\n", frc, now() - t);
  struct fb_var_screeninfo v; ioctl(fb, FBIOGET_VSCREENINFO, &v);
  uint16_t *fbm = mmap(0, 800 * 1280 * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
  uint16_t *save = malloc(800 * 1280 * 2); memcpy(save, fbm, 800 * 1280 * 2);
  struct blit_list l; memset(&l, 0, sizeof l); l.count = 1;
  struct mdp_blit_req *r = &l.req[0];
  r->src = (struct mdp_img){1280, 800, MDP_RGB_565, 0, sh.fd, 0};
  r->dst = (struct mdp_img){800, 1280, MDP_RGB_565, 0, fb, MDP_MEMORY_ID_TYPE_FB};
  r->src_rect = (struct mdp_rect){0, 0, 1280, 800}; r->dst_rect = (struct mdp_rect){0, 0, 800, 1280};
  r->alpha = 0xff; r->transp_mask = 0xffffffff; r->flags = MDP_ROT_90;
  t = now(); int rc = ioctl(fb, MSMFB_BLIT, &l); t = now() - t;
  printf("PPP ROT_90 ion->fb: rc=%d (%s) %.2f ms; corners TL %04x TR %04x BL %04x BR %04x\n", rc, rc ? strerror(errno) : "ok", t, fbm[0], fbm[799], fbm[1279 * 800], fbm[1279 * 800 + 799]);
  double w0 = now(), c0 = cpu();
  for (int i = 0; i < 30; i++) ioctl(fb, MSMFB_BLIT, &l);
  double wall = (now() - w0) / 30, cp = (cpu() - c0) / 30;
  printf("30 full-frame HW rotations: %.2f ms wall, %.3f ms CPU each  => %.0f fps ceiling\n", wall, cp, 1000 / wall);
  /* dirty rect: 400x304 at (400,200) */
  r->src_rect = (struct mdp_rect){400, 200, 400, 304}; r->dst_rect = (struct mdp_rect){800 - 200 - 304, 400, 304, 400};
  w0 = now(); c0 = cpu(); for (int i = 0; i < 30; i++) ioctl(fb, MSMFB_BLIT, &l);
  printf("400x304 dirty-rect HW rotation: %.2f ms wall, %.3f ms CPU\n", (now() - w0) / 30, (cpu() - c0) / 30);
  /* full pipeline per frame: CPU touches 2MB + clean cache + blit */
  w0 = now(); c0 = cpu();
  r->src_rect = (struct mdp_rect){0, 0, 1280, 800}; r->dst_rect = (struct mdp_rect){0, 0, 800, 1280};
  for (int i = 0; i < 20; i++) { for (int k = 0; k < 1280 * 800; k += 1280) p[k] ^= 1; ioctl(ion, ION_IOC_CLEAN_CACHES, &fl); ioctl(fb, MSMFB_BLIT, &l); }
  printf("clean+blit full frame: %.2f ms wall, %.3f ms CPU\n", (now() - w0) / 20, (cpu() - c0) / 20);
  if (hold) sleep(hold);
  memcpy(fbm, save, 800 * 1280 * 2);
  struct ion_handle_data hd = {a.handle}; munmap(p, len); close(sh.fd); ioctl(ion, ION_IOC_FREE, &hd);
  return 0;
}
