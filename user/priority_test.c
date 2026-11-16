// ID9 两个用例：短窗口优先级边界、重复老化后的持续推进。
#include "common.h"
int main(void) {
  unsigned long per = tick_cycles();
  unsigned long dl = time_rdtime() + 90 * per;
  ASSERT(setickets(1) == 0, "set low");
  int low = fork();
  ASSERT(low >= 0, "fork low");
  if (!low) { burn_until(dl); exit(0); }
  ASSERT(setickets(2) == 0, "set high");
  int high = fork();
  ASSERT(high >= 0, "fork high");
  if (!high) { burn_until(dl); exit(0); }
  int l0 = cpu_of(low), h0 = cpu_of(high);
  ASSERT(l0 >= 0 && h0 >= 0, "baseline");
  pause(3);
  int l = cpu_of(low), h = cpu_of(high);
  printf("RESULT priority_boundary = %d:%d\n", h-h0, l-l0);
  ASSERT(l == l0 && h > h0, "high must run before low ages");
  int prev = l;
  for (int w = 0; w < 4; w++) {
    pause(12);
    l = cpu_of(low); h = cpu_of(high);
    printf("RESULT aging_window_%d = %d:%d\n", w, h-h0, l-prev);
    ASSERT(l > prev && h > h0, "aging must prevent repeated starvation");
    prev = l;
  }
  int st;
  ASSERT(wait(&st) > 0 && st == 0, "wait one");
  ASSERT(wait(&st) > 0 && st == 0, "wait two");
  PASS("priority9");
}
