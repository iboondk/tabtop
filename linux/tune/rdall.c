/* rdall LIST : read every file named in LIST (one per line), print elapsed ms (CLOCK_MONOTONIC). */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
static char buf[1<<17];
int main(int c, char **v) {
  FILE *f = fopen(v[1], "r"); char l[4096]; struct timespec a, b; long n = 0;
  clock_gettime(CLOCK_MONOTONIC, &a);
  while (fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; int fd = open(l, O_RDONLY); if (fd < 0) continue;
    ssize_t r; while ((r = read(fd, buf, sizeof buf)) > 0) n += r; close(fd); }
  clock_gettime(CLOCK_MONOTONIC, &b);
  printf("%.1f\n", (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6);
  fprintf(stderr, "%ld bytes\n", n); return 0; }
