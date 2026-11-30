#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/memlayout.h"
#include "kernel/param.h"
#include "kernel/course_sid.h"
#include "user/user.h"

#define TEST_PAGES (LAB5_COW_BUDGET + 5)

static void check(int ok, const char *what) {
  if (ok) return;
  printf("COWTEST FAIL: %s\n", what);
  exit(1);
}

static void single_page(volatile uchar *page) {
  for (int round = 0; round < 4; round++) {
    int child_first = round % 2;
    *page = 10 + round;
    uint64 before = pmc(0);
    int pid = fork(), status;
    check(pid >= 0, "single-page fork");
    if (!pid) {
      if (!child_first) pause(2); // 偶数轮先让父进程写。
      check(*page == 10 + round, "single-page inherited data");
      *page = 20 + round;
      check(*page == 20 + round, "single-page child write");
      exit(0);
    }
    if (child_first)
      check(wait(&status) == pid && status == 0, "single-page child writes first");
    check(*page == 10 + round, "single-page parent retained inherited data");
    *page = 30 + round;
    if (!child_first)
      check(wait(&status) == pid && status == 0, "single-page parent writes first");
    check(*page == 30 + round && pmc(0) > before && pmc(1) == 0,
          "single-page alternating writes and release");
  }
  printf("COWTEST PASS: repeated single-page COW\n");
}

static void multiple_children(volatile uchar *page) {
  *page = 7;
  for (int i = 0; i < 4; i++) {
    int pid = fork();
    check(pid >= 0, "parallel fork");
    if (!pid) {
      pause(2);
      check(*page == 7, "parallel inherited data");
      *page = 11 + i;
      pause(2);
      check(*page == 11 + i, "parallel private data");
      exit(i + 1);
    }
  }
  check(pmc(1) > 0, "parallel sharing");
  uint seen = 0;
  for (int i = 0; i < 4; i++) {
    int status;
    check(wait(&status) > 0 && status >= 1 && status <= 4, "parallel child exit");
    seen |= 1U << (status - 1);
  }
  check(seen == 15 && *page == 7 && pmc(1) == 0, "parallel release");
  printf("COWTEST PASS: four children reaped, shared=0\n");
}

static void readonly_fault(void) {
  int pid = fork(), status;
  check(pid >= 0, "read-only fork");
  if (!pid) {
    asm volatile("sb zero, 0(zero)" ::: "memory"); // VA 0 属于用户代码段。
    exit(0);
  }
  check(wait(&status) == pid && status == -1, "read-only store fault");
  printf("COWTEST PASS: read-only code store killed\n");
}

static void copying_budget(volatile uchar *pages) {
  for (int i = 0; i < TEST_PAGES; i++) pages[i * PGSIZE] = 0x31;
  int pid = fork(), status;
  check(pid >= 0, "budget fork");
  if (!pid) {
    uint64 before = pmc(0);
    for (int i = 0; i < TEST_PAGES; i++) pages[i * PGSIZE] = 0x72;
    for (int i = 0; i < TEST_PAGES; i++)
      check(pages[i * PGSIZE] == 0x72, "budget child data");
    check(pmc(0) - before >= TEST_PAGES, "budget copying count");
    exit(0);
  }
  check(wait(&status) == pid && status == 0, "budget child continues");
  for (int i = 0; i < TEST_PAGES; i++)
    check(pages[i * PGSIZE] == 0x31, "budget parent data");
  check(pmc(1) == 0, "budget release");
  printf("COWTEST PASS: wrote %d shared pages past budget %d\n",
         TEST_PAGES, LAB5_COW_BUDGET);
}

static void exec_args(char *pages) {
  char **vector = (char **)(pages + PGSIZE - sizeof(char *));
  char *word = pages + 3 * PGSIZE - 3;
  strcpy(word, "CROSS-ARGV");
  char *args[] = {"echo", word, 0};
  memmove(vector, args, sizeof(args));
  int pid = fork(), status;
  check(pid >= 0, "exec fork");
  if (!pid) {
    exec("echo", vector);
    exit(1);
  }
  check(wait(&status) == pid && status == 0, "exec cross-page argv and string");

  char *bad[] = {"hi", (char *)TRAPFRAME, 0};
  check(exec("hi", (char **)TRAPFRAME) == -1, "invalid argv address");
  check(exec("hi", bad) == -1, "invalid argument pointer");
  char *many[MAXARG + 1];
  for (int i = 0; i <= MAXARG; i++) many[i] = "x";
  check(exec("hi", many) == -1, "missing argv sentinel");
  // 字符串缓冲区恰好容纳 4096 字节，新用户栈仍需要 argv 指针数组。
  char long_arg[128];
  memset(long_arg, 'x', sizeof(long_arg) - 1);
  long_arg[sizeof(long_arg) - 1] = 0;
  for (int i = 0; i < MAXARG; i++) many[i] = long_arg;
  many[MAXARG] = 0;
  check(exec("hi", many) == -1 && strcmp(word, "CROSS-ARGV") == 0,
        "exec stack overflow preserves old image");
  printf("COWTEST PASS: exec argument and rollback checks\n");
}

static void kernel_write(char *page) {
  page[0] = '!';
  int pid = fork(), status;
  check(pid >= 0, "read fork");
  if (!pid) {
    pause(5);
    check(page[0] == '!', "read preserved the child's shared data");
    exit(0);
  }
  printf("COWTEST UART ready\n");
  const char expected[] = "COW-UART\n";
  int received = 0;
  while (received < sizeof(expected) - 1) {
    int n = read(0, page + received, sizeof(expected) - 1 - received);
    check(n > 0, "read progress into COW buffer");
    received += n;
  }
  check(memcmp(page, expected, sizeof(expected) - 1) == 0 &&
        wait(&status) == pid && status == 0 && pmc(1) == 0, "COW read isolation");
  printf("COWTEST PASS: kernel read isolated the COW buffer\n");
}

int main(int argc, char **argv) {
  check(pmc(1) == 0 && pmc(-1) == ~0ULL, "initial pmc");
  if (argc > 1 && strcmp(argv[1], "uart") == 0) {
    char *page = sbrk(PGSIZE);
    check(page != SBRK_ERROR, "UART test allocation");
    kernel_write(page);
    exit(0);
  }

  char *pages = sbrk(TEST_PAGES * PGSIZE);
  check(pages != SBRK_ERROR, "test allocation");
  single_page((uchar *)pages);
  multiple_children((uchar *)pages);
  readonly_fault();
  copying_budget((uchar *)pages);
  exec_args(pages);
  check(pmc(1) == 0, "final shared page count");
  printf("COWTEST ALL PASS\n");
  exit(0);
}
