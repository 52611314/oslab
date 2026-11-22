// Lab3 说明书要求的 guard/跨页自测，并覆盖迁移过程的资源失败路径。
#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/memlayout.h"
#include "user/user.h"

static volatile int initialized = 37;
static volatile int zero_bss;

static void check(int ok, const char *what) {
  if (ok) return;
  printf("LAB3-CHECK FAIL: %s\n", what);
  exit(99);
}
static void guardtests(void) {
  uint64 sp;
  asm volatile("mv %0, sp" : "=r"(sp));
  for (int page = 1; page <= 2; page++) {
    for (int store = 0; store <= 1; store++) {
      int pid = fork(), status = 0;
      check(pid >= 0, "guard fork");
      if (!pid) {
        volatile char *guard = (char *)(PGROUNDDOWN(sp) - page * PGSIZE);
        if (store) *guard = 1;
        else zero_bss = *guard;
        exit(99);
      }
      check(wait(&status) == pid && status == (store ? -1 : 1),
            "stack-lower guard must kill");
    }
  }
  printf("LAB3 guard read/write both pages PASS\n");
}

int main(void) {
  // 执行顺序：检查初始化数据和零 BSS；执行两页 guard 的读写异常测试；申请三页堆空间并记录 base；检查申请成功且起点按页对齐；定义跨页缓冲起点 cross；定义待输出的测试消息；把消息复制到跨页缓冲；检查跨页 write 的返回长度；检查 read 不能写代码页；检查 read 不能写只读数据；检查溢出地址被 write 拒绝；检查 write 不能读无 U 的 trapframe；检查 write 不能读无 U 的 trampoline；检查 read 不能写无 U 的 trapframe；记录当前堆边界 top；检查跨越未映射第二页的 read 和 write 被拒绝；检查 exec 拒绝溢出名称地址；检查 exec 拒绝无 U 的名称地址；输出指针权限检查 PASS；输出等待跨页输入的提示；定义期望输入内容；将累计读取长度置零；循环读取直到跨页缓冲收齐期望字节，每次检查读取有进展；检查输入内容完整一致；输出跨页复制 PASS；将父进程堆首字节设为 11；创建隔离测试子进程并定义退出状态变量；检查 fork 成功；子进程检查继承的数据后把堆字节改为 22、全局变量改为 99 并以状态 7 退出；检查 wait 不能向代码页写状态；定义跨页退出状态地址；检查 wait 回收到指定子进程；把跨页退出状态复制到本地；检查状态为 7 且父进程堆和全局变量未变；输出 fork 隔离 PASS；将不存在的程序名写入跨页缓冲；检查 exec 失败后旧程序和数据仍有效；再次 fork；检查创建成功；子进程在跨页位置放置 hi 名称并 exec，若意外返回则以 99 退出；检查新程序正常退出；输出 exec 名称与失败保留空间 PASS；检查收缩三页的返回值及堆边界；检查越过堆起点及 INT_MIN 收缩均失败且边界未变；检查 LAZY 请求仍即时分配；写入新页；检查可读写且能够收缩回收；检查字节级连续增长和收缩返回旧边界；检查零增量返回当前边界；输出 sbrk 边界 PASS；循环以 64KB 增长直到 OOM；继续逐页增长耗尽余量；记录耗尽后的边界 full；检查确实发生过内存分配；向已有堆写入 55；检查 OOM 不改变旧边界和旧数据；检查 fork 的初始分配 OOM；检查 exec 的初始建表 OOM 后仍能执行旧程序；释放四页；检查 exec 部分装配失败后保留旧数据；再释放四页；检查 fork 部分复制失败后保留父数据；计算需要收缩回初始堆的字节数；检查整批内存可以释放且边界恢复；输出 OOM 回滚 PASS；重复十六次 fork 和 wait 并检查成功回收；输出全部自测通过；以状态 0 退出。
  check(initialized == 37 && zero_bss == 0, "data/BSS loader");
  guardtests();
  char *base = sbrk(3 * PGSIZE);
  check(base != SBRK_ERROR && (uint64)base % PGSIZE == 0, "sbrk old boundary");
  char *cross = base + PGSIZE - 5;
  const char message[] = "CROSS-PAGE-COPY\n";
  memcpy(cross, message, sizeof(message));
  check(write(1, cross, sizeof(message) - 1) == sizeof(message) - 1, "cross-page write");
  check(read(0, (void *)4, 1) == -1, "copyout code protection");
  check(read(0, (void *)"readonly", 1) == -1, "copyout rodata protection");
  check(write(1, (void *)(~0UL - 3), 16) == -1, "overflow user pointer");
  check(write(1, (void *)TRAPFRAME, 1) == -1, "non-U trapframe");
  check(write(1, (void *)TRAMPOLINE, 1) == -1, "non-U trampoline");
  check(read(0, (void *)TRAPFRAME, 1) == -1, "non-U copyout");
  char *top = sbrk(0);
  check(write(1, top - 2, 4) == -1 && read(0, top - 2, 4) == -1,
        "invalid second page checked before I/O");
  check(exec((void *)(~0UL - 1), 0) == -1, "exec overflow pointer");
  check(exec((char *)TRAPFRAME, 0) == -1, "exec non-U pointer");
  printf("LAB3 user pointer permissions PASS\n");

  printf("LAB3 READ ready\n");
  const char input[] = "CROSS-READ-OK\n";
  int got = 0;
  while (got < sizeof(input) - 1) {
    int n = read(0, cross + got, sizeof(input) - 1 - got);
    check(n > 0, "cross-page read");
    got += n;
  }
  check(memcmp(cross, input, sizeof(input) - 1) == 0, "cross-page read contents");
  printf("LAB3 cross-page read/write PASS\n");

  base[0] = 11;
  int pid = fork(), status;
  check(pid >= 0, "isolation fork");
  if (!pid) {
    check(base[0] == 11 && initialized == 37, "copied data");
    base[0] = 22;
    initialized = 99;
    exit(7);
  }
  check(wait((int *)4) == -1, "wait cannot write code/reap child");
  int *cross_status = (int *)(base + 2 * PGSIZE - 2);
  check(wait(cross_status) == pid, "cross-page wait status");
  memcpy(&status, cross_status, sizeof(status));
  check(status == 7 && base[0] == 11 && initialized == 37, "fork physical isolation");
  printf("LAB3 fork isolation and wait PASS\n");

  strcpy(cross, "no-such-program");
  check(exec(cross, 0) == -1 && base[0] == 11 && initialized == 37,
        "failed cross-page exec keeps old program");
  pid = fork();
  check(pid >= 0, "cross-name fork");
  if (!pid) {
    strcpy(cross, "hi");
    // 名称的 NUL 位于第二页，验证跨页 argstr。
    char *name = base + PGSIZE - 2;
    strcpy(name, "hi");
    exec(name, 0);
    exit(99);
  }
  check(wait(&status) == pid && status == 0, "cross-page successful exec");
  printf("LAB3 exec names and missing-program rollback PASS\n");

  check(sbrk(-3 * PGSIZE) == top && sbrk(0) == base, "shrink old boundary");
  check(sbrk(-1) == SBRK_ERROR && sbrk(-2147483647 - 1) == SBRK_ERROR &&
        sbrk(0) == base, "shrink floor including INT_MIN");
  check(sbrklazy(PGSIZE) == base, "LAZY treated EAGER");
  base[0] = 42;
  check(base[0] == 42 && sbrk(-PGSIZE) == base + PGSIZE, "LAZY page allocated");
  check(sbrk(17) == base && sbrk(23) == base + 17 && sbrk(-40) == base + 40,
        "byte boundary growth/shrink");
  check(sbrk(0) == base, "zero returns boundary");
  printf("LAB3 sbrk boundaries and EAGER PASS\n");

  // 消耗真实空闲页，不修改个人配额。测试 exec/fork 失败时仍执行原空间。
  while (sbrk(64 * 1024) != SBRK_ERROR) { }
  while (sbrk(PGSIZE) != SBRK_ERROR) { }
  char *full = sbrk(0);
  check(full > base, "OOM reached after allocation");
  base[0] = 55;
  check(sbrk(PGSIZE) == SBRK_ERROR && sbrk(0) == full && base[0] == 55,
        "sbrk OOM preserves old boundary/data");
  check(fork() == -1, "fork allocation OOM");
  check(exec("hi", 0) == -1 && base[0] == 55 && initialized == 37, "exec root OOM");
  check(sbrk(-4 * PGSIZE) != SBRK_ERROR, "release four pages");
  check(exec("hi", 0) == -1 && base[0] == 55, "exec partial-space rollback");
  // 6 页足以建立 trapframe、根表、高端映射两级表和首个用户映射两级表。
  // 近 128 MiB 的堆跨多个 2 MiB 区间，后续子叶表仍必然遇到 OOM。
  check(sbrk(-2 * PGSIZE) != SBRK_ERROR, "release first user page-table pair");
  check(fork() == -1 && base[0] == 55, "fork partial-mapping rollback");
  uint64 bytes = (uint64)sbrk(0) - (uint64)base;
  check(bytes < 0x7fffffff && sbrk(-(int)bytes) != SBRK_ERROR && sbrk(0) == base,
        "release OOM allocations");
  printf("LAB3 OOM sbrk/fork/exec rollback PASS\n");
  for (int i = 0; i < 16; i++) {
    pid = fork();
    check(pid >= 0, "repeat fork");
    if (!pid) exit(0);
    check(wait(&status) == pid && status == 0, "repeat reap");
  }
  printf("LAB3-CHECK ALL PASS\n");
  exit(0);
}
