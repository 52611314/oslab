#include "common.h"
#include "kernel/riscv.h"
#include "kernel/memlayout.h"
int main(void) {
  int c = -1, s = -1;
  ASSERT(schedstat(-1, &c, &s) == 0 && c >= 0 && s >= 0, "self stat");
  ASSERT(schedstat(getpid(), &c, &s) == 0, "self pid");
  ASSERT(schedstat(999999, &c, &s) == -1, "missing pid");
  ASSERT(schedstat(-1, (int*)TRAPFRAME, &s) == -1, "non-user pointer");
  ASSERT(schedstat(-1, &c, (int*)0) == -1, "readonly pointer");
  ASSERT(setickets(0) == -1 && setickets(-1) == -1, "invalid tickets");
  ASSERT(setickets(1) == 0 && setickets(2) == 0, "valid tickets");
  ASSERT(pause(-1) == -1 && pause(0) == 0, "pause edge");
  unsigned long a = time_rdtime();
  pause(5);
  unsigned long b = time_rdtime();
  ASSERT(b-a >= 4000000UL, "pause must sleep, rdtime must use CSR units");
  int pid = fork();
  ASSERT(pid >= 0, "fork");
  if (!pid) { pause(2); exit(37); }
  ASSERT(schedstat(pid, &c, &s) == 0, "live child stat");
  pause(5);
  ASSERT(schedstat(pid, &c, &s) == -1, "zombie stat");
  int st;
  ASSERT(wait(&st) == pid && st == 37, "exit status");
  ASSERT(schedstat(pid, &c, &s) == -1 && wait(0) == -1, "reaped stat");
  PASS("lab4check");
}
