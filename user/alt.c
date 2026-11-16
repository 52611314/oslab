#include "kernel/types.h"
#include "user/user.h"
static void run(char c) {
  for (int i = 0; i < 12; i++) {
    for (volatile int d = 0; d < 20000000; d++) ;
    write(1, &c, 1);
  }
  exit(0);
}
int main(void) {
  int a = fork(); if (a < 0) exit(1); if (!a) run('A');
  int b = fork(); if (b < 0) exit(1); if (!b) run('B');
  int s, ok = wait(&s) > 0 && s == 0;
  ok = ok && wait(&s) > 0 && s == 0;
  printf("\n%s: alt\n", ok ? "PASS" : "FAIL");
  exit(!ok);
}
