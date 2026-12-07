#ifndef PROC_H
#define PROC_H
#include "riscv.h"
#include "lab2.h"
#include "defs.h"
#include "param.h"

struct trapframe {
  uint64 kernel_satp, kernel_sp, kernel_trap, epc, kernel_hartid;
  uint64 ra, sp, gp, tp, t0, t1, t2, s0, s1;
  uint64 a0, a1, a2, a3, a4, a5, a6, a7;
  uint64 s2, s3, s4, s5, s6, s7, s8, s9, s10, s11;
  uint64 t3, t4, t5, t6;
};
// 内核函数切换现场：ra、sp、s0-s11 的顺序与 swtch.S 一致。
struct context {
  uint64 ra, sp, s0, s1, s2, s3, s4, s5, s6, s7, s8, s9, s10, s11;
};
// 空闲、可运行、正在运行、等待事件、已退出待回收。
enum procstate { UNUSED, USED, RUNNABLE, RUNNING, SLEEPING, ZOMBIE };
struct cpu {
  struct context context;
  struct proc *proc;
  int noff, intena;
};
struct cpu *mycpu(void);
extern volatile uint64 ticks;
struct proc {
  struct spinlock lock;
  int cpu_ticks, last_slice_ticks, tickets;
  int base_priority;
  uint64 ready_since; // 仅 RUNNABLE 等待参与老化。

  enum procstate state;       // 生命周期状态，由调度、睡眠、唤醒和退出代码更新。
  int pid, status;            // 进程编号与退出码。
  int killed;                // 由进程锁保护，返回用户态前处理。
  uint64 cow_copies;         // 仅当前进程更新，按进程生命周期累计。
  struct proc *parent;        // 父进程，供 wait/exit 配合使用。
  void *chan;                // 等待事件标识，相同地址代表同一事件。
  struct context context;    // 该进程的内核函数执行现场。
  struct file *ofile[NOFILE];
  struct inode *cwd;
  const char *boot_path;
  struct trapframe *tf;      // 独立物理页，经 TRAPFRAME 映射给跳板（无 U）。
  pagetable_t pagetable;     // 独立用户页表，内核经物理恒等映射访问。
  uint64 heapbase, sz;       // 初始堆起点与当前字节边界，收缩不得越过 heapbase。
  uchar kstack[4096] __attribute__((aligned(16))); // 独立内核栈。
};
void procinit(void);
void userinit(void);
void scheduler(void) __attribute__((noreturn));
struct proc *myproc(void);
int procfork(void);
int procexec(const char *name, const char *const argv[], uint argc);
int procwait(uint64 status);
void procexit(int status) __attribute__((noreturn));
int prockilled(struct proc *p);
void procsetkilled(struct proc *p);
#ifdef LAB5_SELFTEST
void cowfaultselftest(void);
#endif
void procsleep(void *chan, struct spinlock *lk);
void sched(void);
int procpause(int n);
int procschedstat(int pid, uint64 cpu, uint64 slice);
int procsetickets(int n);
void clockinit(void);
void clocktick(void);
void procwakeup(void *chan);
void procyield(void);
long procsbrk(int n);
void procdump(void);
void swtch(struct context *old, struct context *next);
#endif
