#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/memlayout.h"
#include "kernel/course_sid.h"
#include "user/user.h"

static void require(int ok, const char *what) {
  if (ok) return;
  printf("VMTEST FAIL: %s\n", what);
  exit(1);
}

static void guard_pages(void) {
  uint64 sp;
  asm volatile("mv %0, sp" : "=r"(sp));
  for (int page = 1; page <= LAB3_GUARD_PAGES; page++) {
    char *guard = (char *)(PGROUNDDOWN(sp) - page * PGSIZE);
    require(read(0, guard, 1) == -1, "kernel write into guard page");
    int status, pid = fork();
    require(pid >= 0, "guard test fork");
    if (!pid) {
      *(volatile char *)guard = 1;
      exit(0);
    }
    require(wait(&status) == pid && status == -1, "user store into guard page");
  }
}

int main(void) {
  char *base = sbrk(2 * PGSIZE);
  require(base != SBRK_ERROR, "allocate two heap pages");
  char *boundary = base + PGSIZE - 1;
  boundary[0] = 'o';
  boundary[1] = 'k';
  require(write(1, boundary, 2) == 2, "cross-page heap read");
  require(write(1, (void *)TRAPFRAME, 1) == -1 &&
          write(1, (void *)TRAMPOLINE, 1) == -1,
          "supervisor mappings reject user buffers");
  require(read(0, (void *)4, 1) == -1, "code page rejects kernel write");
  require(sbrk(-PGSIZE) == base + 2 * PGSIZE, "shrink heap");
  require(write(1, boundary, 2) == -1 && boundary[0] == 'o',
          "reject unmapped second page and retain first");
  require(sbrk(-PGSIZE) == base + PGSIZE && sbrk(0) == base,
          "restore initial heap boundary");
  write(1, "\n", 1);
  guard_pages();
  printf("VMTEST PASS: heap boundaries, guard pages and mapping permissions\n");
  exit(0);
}
