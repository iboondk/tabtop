/* wakelat [N] [busy_us]: event-loop latency probe. N iterations of: sleep 2 ms, then do busy_us of "work"
   (like Xorg handling a touch event).
   FRAME=1: report instead the extra wall time to finish busy_us of CPU work (a rendered frame) = time lost to other tasks. Prints wakeup overshoot p50/p99/max in us. Run it with CPU hogs in the
   background to see how a UI process is delayed when apps start, and compare nice levels / sched tunables. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static long us(struct timespec a, struct timespec b) { return (b.tv_sec - a.tv_sec) * 1000000L + (b.tv_nsec - a.tv_nsec) / 1000; }
static int cmp(const void *a, const void *b) { return *(long *)a - *(long *)b; }
int main(int c, char **v) {
  int n = c > 1 ? atoi(v[1]) : 1500, bu = c > 2 ? atoi(v[2]) : 300; long *d = malloc(n * sizeof *d);
  struct timespec s = {0, 2000000}, a, b, x;
  for (int i = 0; i < n; i++) {
    clock_gettime(CLOCK_MONOTONIC, &a); nanosleep(&s, 0); clock_gettime(CLOCK_MONOTONIC, &b);
    d[i] = us(a, b) - 2000;
    if (getenv("FRAME")) { /* measure wall time to finish bu us of CPU work after waking (a "frame") */
      struct timespec t0, t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t0);
      do clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); while (us(t0, t) < bu);
      clock_gettime(CLOCK_MONOTONIC, &x); d[i] = us(a, x) - 2000 - bu;
    } else do clock_gettime(CLOCK_MONOTONIC, &x); while (us(b, x) < bu);
  }
  qsort(d, n, sizeof *d, cmp);
  printf("p50 %ld  p90 %ld  p99 %ld  max %ld us\n", d[n / 2], d[n * 9 / 10], d[n * 99 / 100], d[n - 1]);
  return 0; }
