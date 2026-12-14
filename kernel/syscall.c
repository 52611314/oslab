#include "types.h"
#include "proc.h"
#include "param.h"
#include "memlayout.h"
#include "syscall.h"
#include "vmm.h"
#include "vm.h"
#include "kalloc.h"
#ifdef LAB3_SELFTEST
#include "printf.h"
#endif

// 系统调用 ABI：a7=编号，a0-a2=参数，a0=返回值。
uint64 argaddr(int n) {
  switch (n) {
  case 0: return myproc()->tf->a0;
  case 1: return myproc()->tf->a1;
  default: return myproc()->tf->a2;
  }
}
int argint(int n) { return (int)argaddr(n); }

int argstr(int n, char *dst, uint max) {
  return copyinstr(myproc()->pagetable, dst, argaddr(n), max);
}

static long sys_pmc(void) {
  switch (argint(0)) {
  case 0: return kcow_copy_count();
  case 1: return kshared_count();
  default: return -1;
  }
}

static int sys_exec(struct proc *p) {
  char name[MAXPATH];
  if (copyinstr(p->pagetable, name, argaddr(0), sizeof(name)) < 0) return -1;
  uint64 uargv = argaddr(1);
  if (!uargv) return procexec(name, 0, 0);
  if (uargv >= TRAPFRAME) return -1;

  char *storage = kalloc();
  if (!storage) return -1;
  const char *args[MAXARG];
  uint used = 0;
  int result = -1;
  for (uint i = 0; i <= MAXARG; i++) {
    uint64 arg;
    if (copyin(p->pagetable, &arg, uargv + i * sizeof(arg), sizeof(arg)) < 0)
      break;
    if (!arg) {
      result = procexec(name, args, i);
      break;
    }
    if (i == MAXARG) break;
    int n = copyinstr(p->pagetable, storage + used, arg, PGSIZE - used);
    if (n < 0) break;
    args[i] = storage + used;
    used += n;
  }
  kfree(storage);
  return result;
}

void syscall(void) {
  struct proc *p = myproc();
  long result = -1;
#ifdef LAB3_SELFTEST
  uint64 before = kfreepages(), shared = kshared_count(), oldsz = p->sz;
  pagetable_t oldpt = p->pagetable;
  int call = p->tf->a7;
#endif
  switch (p->tf->a7) {
  case SYS_fork: result = procfork(); break;
  case SYS_exit: procexit(argint(0));
  case SYS_wait: result = procwait(argaddr(0)); break;
  case SYS_exec: result = sys_exec(p); break;
  case SYS_pause: result = procpause(argint(0)); break;
  case SYS_schedstat: result = procschedstat(argint(0), argaddr(1), argaddr(2)); break;
  case SYS_time_rdtime: result = r_time(); break;
  case SYS_setickets: result = procsetickets(argint(0)); break;
  case SYS_crash_at: result = sys_crash_at(); break;
  case SYS_fifotest: result = sys_fifotest(); break;
  case SYS_pmc: result = sys_pmc(); break;
  case SYS_getpid: result = p->pid; break;
  case SYS_sbrk:
    if (argint(1) == SBRK_EAGER || argint(1) == SBRK_LAZY)
      result = procsbrk(argint(0)); // Lab3 两种请求均即时分配。
    break;
  case SYS_read: result = sys_read(); break;
  case SYS_write: result = sys_write(); break;
  case SYS_open: result = sys_open(); break;
  case SYS_close: result = sys_close(); break;
  case SYS_fstat: result = sys_fstat(); break;
  case SYS_dup: result = sys_dup(); break;
  case SYS_link: result = sys_link(); break;
  case SYS_unlink: result = sys_unlink(); break;
  case SYS_mkdir: result = sys_mkdir(); break;
  case SYS_mknod: result = sys_mknod(); break;
  case SYS_chdir: result = sys_chdir(); break;
  default: break;
  }
#ifdef LAB3_SELFTEST
  if (result == -1 && (call == SYS_fork || call == SYS_exec || call == SYS_sbrk)) {
    if (before != kfreepages() || shared != kshared_count() ||
        oldsz != p->sz || oldpt != p->pagetable) {
      printf("LAB3-SELFTEST FAIL: failed syscall %d leaked/changed old space\n", call);
      for (;;) asm volatile("wfi");
    }
    printf("LAB3-ROLLBACK call=%d free=%lu PASS\n", call, before);
  }
#endif
  p->tf->a0 = (uint64)result;
}
