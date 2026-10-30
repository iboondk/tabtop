/* snstat: print the shadowneon frame-clock / stats page (/tmp/.shadowneon or $SHADOW_NEON_STATS) as one line:
   mode frames last_flip_ms rotated_px rotate_ms_total latency_ms_total fallbacks front
   With "-v": human-readable, including averages. Example of the seqlock read every client should use.
   gcc -O2 -o snstat snstat.c */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
struct sn_stats {
  volatile uint32_t seq; uint32_t version, mode, front; uint64_t frames;
  double last_flip_ms, last_damage_ms, last_rotate_ms, last_latency_ms;
  uint64_t rotated_px; double rotate_ms_total, latency_ms_total; uint32_t fallbacks; double period_ms;
};
int main(int argc, char **argv) {
  const char *p = getenv("SHADOW_NEON_STATS"); if (!p) p = "/tmp/.shadowneon";
  int fd = open(p, O_RDONLY); if (fd < 0) { perror(p); return 1; }
  const struct sn_stats *S = mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0);
  if (S == MAP_FAILED) return 1;
  struct sn_stats s; uint32_t a;
  do { a = S->seq; __sync_synchronize(); memcpy(&s, (const void *)S, sizeof s); __sync_synchronize(); } while ((a & 1) || a != S->seq);
  static const char *mn[] = {"orig", "sync", "thread", "flip"};
  const char *m = s.mode < 4 ? mn[s.mode] : "?";
  if (argc > 1 && !strcmp(argv[1], "-v")) {
    printf("mode %s, front page %u, %llu frames, last flip at %.3f ms (CLOCK_MONOTONIC)\n", m, s.front, (unsigned long long)s.frames, s.last_flip_ms);
    printf("last frame: rotate %.2f ms, damage->scanout %.2f ms; vsync period %.4f ms\n", s.last_rotate_ms, s.last_latency_ms, s.period_ms);
    if (s.frames) printf("averages: rotate %.2f ms/frame (%.2f ns/px), damage->scanout %.2f ms, %llu px/frame; fallbacks %u\n",
                         s.rotate_ms_total / s.frames, s.rotated_px ? s.rotate_ms_total * 1e6 / s.rotated_px : 0, s.latency_ms_total / s.frames,
                         (unsigned long long)(s.rotated_px / s.frames), s.fallbacks);
  } else
    printf("%s %llu %.3f %llu %.3f %.3f %u %u\n", m, (unsigned long long)s.frames, s.last_flip_ms, (unsigned long long)s.rotated_px,
           s.rotate_ms_total, s.latency_ms_total, s.fallbacks, s.front);
  return 0;
}
