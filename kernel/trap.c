#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "proc.h"
#include "console.h"
#include "printf.h"
#include "vmm.h"
#ifdef LAB5_SELFTEST
#include "kalloc.h"
#endif
extern void kernelvec(void), uservec(void), userret(uint64 satp), trampoline(void);

static void nexttick(void) {
  w_stimecmp(r_time() + 1000000UL * LAB2_TICK);
}

void trapinit(void) {
  w_stvec((uint64)kernelvec);
  *(volatile uint *)(PLIC_PRIORITY + VIRTIO0_IRQ * 4) = 1;
  *(volatile uint *)PLIC_SENABLE(0) |= 1U << VIRTIO0_IRQ;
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
    else if (irq == VIRTIO0_IRQ) virtio_disk_intr();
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
static int userstorefault(struct proc *p, uint64 va) {
  if (LAB5_KILL_SEMANTICS == 0 && prockilled(p)) return 0;
  return cow_alloc(p->pagetable, va);
}

#ifdef LAB5_SELFTEST
void cowfaultselftest(void) {
  static struct proc dying;
  uint64 free0 = kfreepages(), copies = kcow_copy_count();
  pagetable_t parent = kalloc(), child = kalloc(), third = kalloc();
  uint64 *page = kalloc();
  if (!parent || !child || !third || !page) panic("LAB5 COW test allocation");
  uint64 pa = (uint64)page;
  *page = 0x13579;
  if (mappages(parent, 0, PGSIZE, pa, PTE_R | PTE_W | PTE_U) < 0 ||
      uvmcopy(parent, child, PGSIZE) < 0 || uvmcopy(parent, third, PGSIZE) < 0)
    panic("LAB5 COW test share");
  uint64 mask = PTE_COW | PTE_RSW1 | PTE_W;
  uint64 tagged = PTE_COW | (LAB5_REFCNT_SCHEME == 0 ? PTE_RSW1 : 0);
  if (kref_get(pa) != 3 || (*walk(parent, 0, 0) & mask) != tagged ||
      (*walk(third, 0, 0) & mask) != tagged)
    panic("LAB5 COW third reference");
  uvmfree(third);

  initlock(&dying.lock, "cow selftest");
  dying.pagetable = parent;
  procsetkilled(&dying);
  if (userstorefault(&dying, 0) < 0 || !prockilled(&dying))
    panic("LAB5 COW pending kill");
  pte_t entry = *walk(parent, 0, 0);
  if (LAB5_KILL_SEMANTICS == 1) {
    if (kref_get(pa) != 1 || PTE2PA(entry) == pa || (entry & mask) != PTE_W ||
        *(uint64 *)PTE2PA(entry) != *page || kcow_copy_count() != copies + 1)
      panic("LAB5 COW before exit");
  } else if (kref_get(pa) != 2 || PTE2PA(entry) != pa ||
             (entry & mask) != tagged || kcow_copy_count() != copies) {
    panic("LAB5 skipped COW before exit");
  }
  uvmfree(parent);
  copies = kcow_copy_count();
  if (cow_alloc(child, 0) < 0 || (*walk(child, 0, 0) & mask) != PTE_W ||
      PTE2PA(*walk(child, 0, 0)) != pa || kcow_copy_count() != copies)
    panic("LAB5 COW exclusive reuse");
  uvmfree(child);
  if (kfreepages() != free0 || kshared_count() != 0)
    panic("LAB5 COW test conservation");
  printf("LAB5 PTE/KILL PASS: third reference, semantics=%d, exclusive reuse\n",
         LAB5_KILL_SEMANTICS);
}
#endif

// uservec 保存用户寄存器后跳转
void usertrap(void) {
  w_stvec((uint64)kernelvec);
  struct proc *p = myproc();
  p->tf->epc = r_sepc(); // 汇编已直接存入本进程 trapframe 页。
  uint64 cause = r_scause();
  if (cause == 8) {
    p->tf->epc += 4;
    syscall();
  } else if (cause == 15) {
    uint64 va = r_stval();
    // 成功分离后重试原存储指令，因此保持 epc。
    if (userstorefault(p, va) < 0) {
      printf("user trap pid=%d cause=0x%x epc=0x%x val=0x%x\n",
             p->pid, cause, p->tf->epc, va);
      procsetkilled(p);
    }
  } else {
    int device = devintr();
    if (!device) {
      printf("user trap pid=%d cause=0x%x epc=0x%x val=0x%x\n",
           p->pid, cause, p->tf->epc, r_stval());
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
  if (prockilled(p)) procexit(-1);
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
