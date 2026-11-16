#include "types.h"
#include "proc.h"
#include "syscall.h"
#include "console.h"
#include "vmm.h"
#include "vm.h"
#ifdef LAB3_SELFTEST
#include "kalloc.h"
#include "printf.h"
#endif

// 系统调用 ABI：a7=编号，a0-a2=参数，a0=返回值。
static uint64 argaddr(int n) {
  switch (n) {
  case 0: return myproc()->tf->a0;
  case 1: return myproc()->tf->a1;
  default: return myproc()->tf->a2;
  }
}
static int argint(int n) { return (int)argaddr(n); }
static int argstr(int n, char *dst, int size) {
  uint64 addr = argaddr(n);
  if (addr >= MAXVA || (uint64)size > MAXVA - addr) return -1;
  for (int i = 0; i < size; i++) {
    char c;
    if (copyin(myproc()->pagetable, &c, addr + i, 1) < 0) return -1;
    // 赠送 gets 保留换行，维持原有 exec 名称处理。
    if (!c || c == '\n' || c == '\r') { dst[i] = 0; return 0; }
    dst[i] = c;
  }
  return -1;
}
void syscall(void) {
  // 执行顺序：用户 fork 或 sys_sbrk 等调用桩先把调用号放入 a7 并执行 ecall，现场经 uservec 保存后进入此分发函数；取得当前进程；将默认返回值设置为 -1；如果启用 LAB3_SELFTEST 则分别记录调用前空闲页数与堆边界、旧页表及调用号；按 a7 分发 fork、exit、wait、exec、getpid、sbrk、read 和 write，其中 exec 安全复制名称，sbrk 将两种策略都按 EAGER 执行，read 和 write 先检查完整区间权限再安全搬运缓冲，未知调用保持 -1；如果启用 LAB3_SELFTEST 且 fork、exec 或 sbrk 失败则检查页数与旧空间未变，失败打印错误并停机，通过则打印回滚 PASS；把最终返回值写入用户现场 a0。
  struct proc *p = myproc();
  long result = -1;
#ifdef LAB3_SELFTEST
  uint64 before = kfreepages(), oldsz = p->sz;
  pagetable_t oldpt = p->pagetable;
  int call = p->tf->a7;
#endif
  switch (p->tf->a7) {
  case SYS_fork: result = procfork(); break;
  case SYS_exit: procexit(argint(0));
  case SYS_wait: result = procwait(argaddr(0)); break;
  case SYS_exec: {
    char name[64];
    if (argstr(0, name, sizeof(name)) == 0) result = procexec(name);
    break;
  }
  case SYS_pause: result = procpause(argint(0)); break;
  case SYS_schedstat: result = procschedstat(argint(0), argaddr(1), argaddr(2)); break;
  case SYS_time_rdtime: result = r_time(); break;
  case SYS_setickets: result = procsetickets(argint(0)); break;
  case SYS_getpid: result = p->pid; break;
  case SYS_sbrk:
    if (argint(1) == SBRK_EAGER || argint(1) == SBRK_LAZY)
      result = procsbrk(argint(0)); // Lab3 两种请求均即时分配。
    break;
  case SYS_read:
  case SYS_write: {
    int fd = argint(0), n = argint(2);
    uint64 addr = argaddr(1);
    int reading = p->tf->a7 == SYS_read;
    if (n < 0 || usercheck(p->pagetable, addr, (uint64)n, reading) < 0) break;
    if (reading) {
      if (fd == 0) result = consoleread(addr, n);
    } else if (fd == 1 || fd == 2) {
      char buffer[128];
      int copied = 0;
      while (copied < n) {
        int count = n - copied;
        if (count > (int)sizeof(buffer)) count = sizeof(buffer);
        if (copyin(p->pagetable, buffer, addr + copied, count) < 0) break;
        for (int i = 0; i < count; i++) consoleputc(buffer[i]);
        copied += count;
      }
      result = copied == n ? n : -1;
    }
    break;
  }
  default: break;
  }
#ifdef LAB3_SELFTEST
  if (result == -1 && (call == SYS_fork || call == SYS_exec || call == SYS_sbrk)) {
    if (before != kfreepages() || oldsz != p->sz || oldpt != p->pagetable) {
      printf("LAB3-SELFTEST FAIL: failed syscall %d leaked/changed old space\n", call);
      for (;;) asm volatile("wfi");
    }
    printf("LAB3-ROLLBACK call=%d free=%lu PASS\n", call, before);
  }
#endif
  p->tf->a0 = (uint64)result;
}
