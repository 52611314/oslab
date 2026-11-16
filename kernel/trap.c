#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "proc.h"
#include "console.h"
#include "printf.h"
#include "vmm.h"
extern void kernelvec(void), uservec(void), userret(uint64 satp), trampoline(void);

static void nexttick(void) {
  w_stimecmp(r_time() + 1000000UL * LAB2_TICK);
}

void trapinit(void) {
  w_stvec((uint64)kernelvec);
  clockinit();
  nexttick();
  w_sie(SIE_SEIE | SIE_STIE);
}
// scause 最高位表示中断；低位 5 是 S 态时钟，9 是 S 态外部中断。
static int devintr(void) {
  uint64 cause = r_scause();
  if (cause == ((1UL << 63) | 5)) {
    // 2 表示用户态时钟事件；只在用户陷阱末尾接入基本让出。
    nexttick();
    clocktick();
    return 2;
  }
  if (cause == ((1UL << 63) | 9)) {
    // claim 取待处理源；处理后写回同一 irq 编号表示 complete。
    uint irq = *(volatile uint *)PLIC_SCLAIM(0);
    if (irq == UART0_IRQ) consoleintr();
    if (irq) *(volatile uint *)PLIC_SCLAIM(0) = irq;
    return 1;
  }
  return 0;
}
// kernelvec 已保存通用寄存器； 并处理设备。
void kerneltrap(void) {
  uint64 epc = r_sepc(), status = r_sstatus();//保存 sepc、sstatus现场
  if (!devintr()) {
    printf("kernel trap cause=0x%x epc=0x%x val=0x%x\n",
           r_scause(), epc, r_stval());
    for (;;) asm volatile("wfi");
  }
  w_sepc(epc);
  w_sstatus(status);
}
// uservec 保存用户寄存器后跳转
void usertrap(void) {
  // 执行顺序：进入前官方 uservec 已保存用户寄存器并切回内核页表和内核栈；立即把 stvec 改为 kernelvec；取得当前进程；将硬件记录的用户指令地址保存到私有 trapframe；如果原因是用户 ecall 则将 epc 加四并分发系统调用，否则识别设备中断，对未识别的用户异常打印 scause、epc、stval 并以状态 1 退出，对用户时钟中断累计 CPU tick 并执行带锁的让出；经 usertrapret 准备返回用户态。
  // 陷入内核态
  w_stvec((uint64)kernelvec);
  struct proc *p = myproc();
  p->tf->epc = r_sepc(); // 汇编已直接存入本进程 trapframe 页。
  if (r_scause() == 8) {
    // 如果是系统调用，跳过4字节指令
    p->tf->epc += 4;
    syscall();
  // 中断不推进 epc；无法识别的用户异常结束该进程。
  } else {
    int device = devintr();
    if (!device) {
      printf("user trap pid=%d cause=0x%x epc=0x%x val=0x%x\n",
             p->pid, r_scause(), p->tf->epc, r_stval());
      procexit(1);
    }
    if (device == 2) {
      acquire(&p->lock);
      p->cpu_ticks++;
      p->last_slice_ticks++;
      release(&p->lock);
      procyield();
    }
  }
  usertrapret();
}
// 准备返回用户态；新进程经 forkret 释放进程锁后进入这里。
void usertrapret(void) {
  // 执行顺序：关闭中断以保护返回现场；取得当前进程；把内核根页表构造成 satp 并写入 trapframe；填写本进程内核栈顶；填写下次用户陷入的处理入口；填写内核 hart 编号；把 stvec 指向共享高地址 uservec；清除 SPP 并设置 SPIE 以便 sret 返回用户态；将用户 epc 写入 sepc；计算共享高地址 userret 入口；将本进程用户 satp 传给官方 userret，由跳板刷新指令缓存、切用户页表并刷新 TLB、恢复用户寄存器后执行 sret；如果跳板意外返回则永久执行 wfi。
  // 切换 stvec 和重建返回现场期间不能被中断打断。
  intr_off();
  struct proc *p = myproc();
  //uservec 恢复内核地址模式、栈、入口及 hart 编号。
  p->tf->kernel_satp = MAKE_SATP(kernel_pagetable);
  p->tf->kernel_sp = (uint64)(p->kstack + sizeof(p->kstack));
  p->tf->kernel_trap = (uint64)usertrap;
  p->tf->kernel_hartid = 0;
  w_stvec(TRAMPOLINE + ((uint64)uservec - (uint64)trampoline));
  // SPP=0 返回 U 态，SPIE=1 使 sret 后 S 态中断全局开关就绪。
  w_sstatus((r_sstatus() & ~SSTATUS_SPP) | SSTATUS_SPIE);
  w_sepc(p->tf->epc);
  // 必须先跳到双方同址映射的高地址跳板，再在汇编中切换 satp。
  uint64 entry = TRAMPOLINE + ((uint64)userret - (uint64)trampoline);
  ((void (*)(uint64))entry)(MAKE_SATP(p->pagetable));
  for (;;) asm volatile("wfi");
}
