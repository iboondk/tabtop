/* pcsample: poor-man's profiler for kernels where perf does not work (3.10 vendor kernel + perf 7.x ABI mismatch).
   Attaches with ptrace, interrupts the target (main thread) every <interval_us>, reads the PC, detaches nothing
   (stays attached), and prints a histogram of "module+offset" buckets; resolve with nm -D / addr2line afterwards
   or let pcresolve.py do it. Samples taken while the task sleeps in a syscall are counted as "[sleep]".
   gcc -O2 -o pcsample pcsample.c
   usage: pcsample PID seconds [interval_us=2000] > samples.txt */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/types.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef PTRACE_SEIZE
#define PTRACE_SEIZE 0x4206
#define PTRACE_INTERRUPT 0x4207
#endif

struct map { unsigned long lo, hi, off; char name[160]; };
static struct map maps[512]; static int nmaps;
static void load_maps(int pid) {
  char p[64]; snprintf(p, sizeof p, "/proc/%d/maps", pid);
  FILE *f = fopen(p, "r"); char line[512]; nmaps = 0;
  while (f && fgets(line, sizeof line, f) && nmaps < 512) {
    struct map m = {0}; char perm[8] = {0};
    if (sscanf(line, "%lx-%lx %7s %lx %*s %*s %159s", &m.lo, &m.hi, perm, &m.off, m.name) >= 4 && perm[2] == 'x') maps[nmaps++] = m;
  }
  if (f) fclose(f);
}
struct hit { unsigned long pc; int n; }; static struct hit hits[200000]; static int nh;
static int cmp(const void *a, const void *b) { return ((struct hit *)b)->n - ((struct hit *)a)->n; }

int main(int argc, char **argv) {
  if (argc < 3) return 1;
  int pid = atoi(argv[1]); double secs = atof(argv[2]); int us = argc > 3 ? atoi(argv[3]) : 2000;
  int sleeping = 0, total = 0;
  struct timespec t0; clock_gettime(CLOCK_MONOTONIC, &t0);
  for (;;) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    if ((t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) / 1e9 > secs) break;
    /* is it running? state from /proc/pid/stat */
    char p[64], buf[512]; snprintf(p, sizeof p, "/proc/%d/stat", pid);
    FILE *f = fopen(p, "r"); if (!f) break; size_t k = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[k] = 0;
    char *rp = strrchr(buf, ')'); char st = rp ? rp[2] : '?';
    total++;
    if (st != 'R') { sleeping++; usleep(us); continue; }
    /* SEIZE+INTERRUPT (Linux >= 3.4) never queues a SIGSTOP, so the target cannot be left stopped
       (plain PTRACE_ATTACH did exactly that to Xorg in the first version of this tool) */
    if (ptrace(PTRACE_SEIZE, pid, 0, 0)) { perror("seize"); return 1; }
    if (ptrace(PTRACE_INTERRUPT, pid, 0, 0)) { perror("interrupt"); ptrace(PTRACE_DETACH, pid, 0, 0); return 1; }
    int s; waitpid(pid, &s, __WALL);
    struct user_regs r; /* ARM: uregs[15] = pc */
    if (ptrace(PTRACE_GETREGS, pid, 0, &r) == 0) {
      unsigned long pc = r.uregs[15]; int i;
      for (i = 0; i < nh; i++) if (hits[i].pc == pc) { hits[i].n++; break; }
      if (i == nh && nh < 200000) { hits[nh].pc = pc; hits[nh].n = 1; nh++; }
    }
    ptrace(PTRACE_DETACH, pid, 0, 0);
    usleep(us);
  }
  load_maps(pid); /* after sampling: picks up libraries dlopen'ed/mapped during the run (target must still be alive) */
  qsort(hits, nh, sizeof hits[0], cmp);
  printf("# total %d samples, %d not running (S/D), %d running\n", total, sleeping, total - sleeping);
  for (int i = 0; i < nh; i++) {
    const char *name = "?"; unsigned long off = hits[i].pc;
    for (int m = 0; m < nmaps; m++) if (hits[i].pc >= maps[m].lo && hits[i].pc < maps[m].hi) { name = maps[m].name; off = hits[i].pc - maps[m].lo + maps[m].off; break; }
    printf("%d %s 0x%lx\n", hits[i].n, name, off);
  }
  return 0;
}
