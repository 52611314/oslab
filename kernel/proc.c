#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "param.h"
#include "proc.h"
#include "printf.h"
#include "kalloc.h"
#include "vmm.h"
#include "elf.h"
#include "file.h"
#include "stat.h"

// shell + bench 父进程 + 八个子进程：官方并发测试所需的最小槽数。
#if LAB4_POLICY_ID != 9
#error "This implementation targets this student's policy ID 9"
#endif
#define NPROC_MIN 10
static struct proc procs[NPROC_MIN];
static struct cpu cpus[1];
static struct spinlock wait_lock, tickslock;
volatile uint64 ticks;
#define current (mycpu()->proc)
static int rr_idx = -1;
static void forkret(void);
struct cpu *mycpu(void) {
  if (intr_get()) panic("mycpu interrupts");
  return &cpus[0];
}

static int nextpid = 1;

static void zero(void *dst, uint64 n) {
  uchar *d = dst;
  while (n--) *d++ = 0;
}
// 只能由非该进程的内核栈调用。trapframe 不由 uvmfree 重复释放。
static void freeproc(struct proc *p) {
  if (!holding(&p->lock)) panic("freeproc lock");
  uvmfree(p->pagetable);
  if (p->tf) kfree(p->tf);
  // 保留已初始化且正持有的锁；只重置锁之后的进程数据。
  zero((char *)p + sizeof(p->lock), sizeof(*p) - sizeof(p->lock));
}
static struct proc *allocproc(void) {
  for (int i = 0; i < NPROC_MIN; i++) {
    struct proc *p = &procs[i];
    acquire(&p->lock);
    if (p->state != UNUSED) { release(&p->lock); continue; }
    p->state = USED;
    p->pid = nextpid++;
    p->tickets = 7 + COURSE_SID % 13;
    p->base_priority = 1;
    p->context.ra = (uint64)forkret;
    p->context.sp = (uint64)(p->kstack + sizeof(p->kstack));
    p->tf = kalloc();
    if (!p->tf || !(p->pagetable = uvmcreate(p->tf))) {
      freeproc(p); release(&p->lock); return 0;
    }
    return p; // 返回时持 p->lock。
  }
  return 0;
}
struct proc *myproc(void) {
  push_off();
  struct proc *p = current;
  pop_off();
  return p;
}
void procinit(void) {
  zero(procs, sizeof(procs));
  zero(cpus, sizeof(cpus));
  initlock(&wait_lock, "wait");
  for (int i = 0; i < NPROC_MIN; i++) initlock(&procs[i].lock, "proc");
}
void clockinit(void) { initlock(&tickslock, "ticks"); ticks = 0; }
void clocktick(void) {
  acquire(&tickslock);
  ticks++;
  procwakeup((void *)&ticks);
  release(&tickslock);
}

// The candidate page table is inactive. Read segments into its physical
// pages so executable text can be mapped read-only from the start.
static int load_elf(struct inode *ip, pagetable_t pt, uint64 *entry,
                    uint64 *program_end) {
  struct elfhdr elf;
  if (ip->type != T_FILE ||
      readi(ip, 0, (uint64)&elf, 0, sizeof elf) != sizeof elf ||
      elf.magic != ELF_MAGIC || elf.elf[0] != 2 || elf.elf[1] != 1 ||
      elf.machine != 243 || elf.type != 2 || elf.phentsize != sizeof(struct proghdr) ||
      elf.phoff > ip->size || elf.phnum > (ip->size - elf.phoff) / sizeof(struct proghdr))
    return -1;

  uint64 limit = TRAPFRAME - (LAB3_GUARD_PAGES + 1) * PGSIZE;
  int executable_entry = 0;
  uint64 end = 0;
  for (uint i = 0; i < elf.phnum; i++) {
    struct proghdr ph;
    if (readi(ip, 0, (uint64)&ph, elf.phoff + i * sizeof ph, sizeof ph) != sizeof ph)
      return -1;
    if (ph.type != ELF_PROG_LOAD)
      continue;
    if (ph.filesz > ph.memsz || ph.off > ip->size || ph.filesz > ip->size - ph.off)
      return -1;
    if (!ph.memsz)
      continue;
    if (ph.vaddr % PGSIZE || ph.vaddr < PGROUNDUP(end) ||
        ph.vaddr >= limit || ph.memsz > limit - ph.vaddr ||
        !(ph.flags & ELF_PROG_FLAG_READ) ||
        ((ph.flags & ELF_PROG_FLAG_EXEC) && (ph.flags & ELF_PROG_FLAG_WRITE)))
      return -1;

    int perm = PTE_U | PTE_R;
    if (ph.flags & ELF_PROG_FLAG_WRITE) perm |= PTE_W;
    if (ph.flags & ELF_PROG_FLAG_EXEC) perm |= PTE_X;
    end = ph.vaddr + ph.memsz;
    if (uvmalloc(pt, ph.vaddr, end, perm) < 0)
      return -1;
    for (uint64 off = 0; off < ph.filesz; off += PGSIZE) {
      uint n = ph.filesz - off > PGSIZE ? PGSIZE : ph.filesz - off;
      uint64 pa = PTE2PA(*walk(pt, ph.vaddr + off, 0));
      if (readi(ip, 0, pa, ph.off + off, n) != (int)n)
        return -1;
    }
    if ((perm & PTE_X) && elf.entry >= ph.vaddr && elf.entry - ph.vaddr < ph.filesz)
      executable_entry = 1;
  }
  if (!executable_entry)
    return -1;
  *entry = elf.entry;
  *program_end = PGROUNDUP(end);
  return 0;
}

int procexec(const char *name, const char *const argv[], uint argc) {
  if (argc > MAXARG)
    return -1;
  struct proc *p = myproc();
  pagetable_t pt = uvmcreate(p->tf);
  if (!pt)
    return -1;
  uint64 entry, program_end;

  begin_op();
  struct inode *ip = namei(name);
  if (!ip) {
    end_op();
    goto fail;
  }
  ilock(ip);
  int loaded = load_elf(ip, pt, &entry, &program_end);
  iunlockput(ip);
  end_op();
  if (loaded < 0)
    goto fail;

  uint64 stackbase = program_end + LAB3_GUARD_PAGES * PGSIZE;
  uint64 stacktop = stackbase + PGSIZE;
  if (uvmalloc(pt, stackbase, stacktop, PTE_R | PTE_W | PTE_U) < 0) goto fail;

  uint64 sp = stacktop;
  uint64 ustack[MAXARG + 1];
  for (uint i = 0; i < argc; i++) {
    uint len = 0;
    while (argv[i][len++]) {}
    if (len > sp - stackbase) goto fail;
    sp = (sp - len) & ~15UL;
    if (copyout(pt, sp, argv[i], len) < 0) goto fail;
    ustack[i] = sp;
  }
  ustack[argc] = 0;
  uint bytes = (argc + 1) * sizeof(ustack[0]);
  if (bytes > sp - stackbase) goto fail;
  sp = (sp - bytes) & ~15UL;
  if (copyout(pt, sp, ustack, bytes) < 0) goto fail;

  // 在参数栈装配成功后才使候选空间和寄存器生效。
  pagetable_t old = p->pagetable;
  p->pagetable = pt;
  p->heapbase = p->sz = stacktop;
  zero(p->tf, sizeof(*p->tf));
  p->tf->epc = entry;
  p->tf->sp = sp;
  p->tf->a1 = sp;
  uvmfree(old);
  return argc;
fail:
  uvmfree(pt);
  return -1;
}

static void publish_boot_proc(struct proc *p, const char *path) {
  p->boot_path = path;
  p->ready_since = ticks;
  p->state = RUNNABLE;
  release(&p->lock);
}

void userinit(void) {
  struct proc *p = allocproc();
  if (!p)
    panic("userinit: allocproc");
  publish_boot_proc(p, "/sh");
}

static void forkret(void) {
  static int first = 1;
  struct proc *p = myproc();
  release(&p->lock);
  if (!p->boot_path)
    usertrapret();
  intr_on();

  if (first) {
    first = 0;
#ifdef LAB6_SELFTEST
    uint scratch = bio_selftest(ROOTDEV);
#endif
    fsinit(ROOTDEV);
#ifdef LAB6_SELFTEST
    log_selftest(scratch);
#endif
    begin_op();
    p->cwd = namei("/");
    end_op();
    if (!p->cwd)
      panic("forkret: root directory");
    struct file *in = filealloc(), *out = filealloc();
    if (!in || !out)
      panic("forkret: console");
    in->type = out->type = FD_DEVICE;
    in->major = out->major = CONSOLE;
    in->readable = out->writable = 1;
    p->ofile[0] = in;
    p->ofile[1] = out;
    p->ofile[2] = filedup(out);

    if (procexec(p->boot_path, 0, 0) < 0)
      panic("load /sh");
    p->boot_path = 0;
    dump_pagetable(p->pagetable);
#ifdef LAB3_BOOT_SPIN
    struct proc *spin = allocproc();
    if (!spin)
      panic("allocate /spin");
    spin->cwd = idup(p->cwd);
    for (int fd = 0; fd < 3; fd++)
      spin->ofile[fd] = filedup(p->ofile[fd]);
    publish_boot_proc(spin, "/spin");
#endif
#ifdef LAB3_SELFTEST
    printf("LAB3-READY free=%lu\n", kfreepages());
#endif
  } else {
    if (procexec(p->boot_path, 0, 0) < 0)
      panic("load boot program");
    p->boot_path = 0;
  }
  usertrapret();
}
void scheduler(void) {
  struct cpu *c = mycpu();
  for (;;) {
    intr_on();
    intr_off();
    acquire(&wait_lock);
    for (int i = 0; i < NPROC_MIN; i++) {
      struct proc *p = &procs[i];
      acquire(&p->lock);
      if (p->state == ZOMBIE && !p->parent) freeproc(p);
      release(&p->lock);
    }
    release(&wait_lock);
    int best = -1, priority = -1;
    uint64 now = ticks;
    for (int n = 1; n <= NPROC_MIN; n++) {
      int i = (rr_idx + n) % NPROC_MIN;
      struct proc *p = &procs[i];
      acquire(&p->lock);
      if (p->state == RUNNABLE) {
        int level = p->base_priority || now - p->ready_since >= 8;
#ifdef LAB4_RR
        level = 0;
#endif
        if (level > priority)
          {
            best = i;
            priority = level;
          }
      }
      release(&p->lock);
    }
    if (best < 0) {
      asm volatile("wfi");
      continue;
    }
    struct proc *p = &procs[best];
    acquire(&p->lock);
    if (p->state != RUNNABLE)
      {
        release(&p->lock);
        continue;
      }
    rr_idx = best;
    p->last_slice_ticks = 0;
    p->state = RUNNING;
    c->proc = p;
    swtch(&c->context, &p->context);
    c->proc = 0;
    release(&p->lock);
  }
}
void sched(void) {
  struct proc *p = myproc();
  struct cpu *c = mycpu();
  if (!p || !holding(&p->lock)) panic("sched p->lock");
  if (c->noff != 1) panic("sched locks");
  if (p->state == RUNNING) panic("sched RUNNING");
  if (intr_get()) panic("sched interrupts");
  int intena = c->intena;
  swtch(&p->context, &c->context);
  c->intena = intena;
}
void procyield(void) {
  struct proc *p = myproc();
  acquire(&p->lock);
  p->ready_since = ticks;
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}
void procsleep(void *chan, struct spinlock *lk) {
  struct proc *p = myproc();
  if (!p || lk == &p->lock || !holding(lk)) panic("sleep condition lock");
#ifdef LAB4_LOST_WAKE
  if (lk == &wait_lock) {
    release(lk);
    for (volatile int i = 0; i < 1000000; i++) ;
    printf("LAB4-FAULT release-before-sleep pid=%d\n", p->pid);
    // 单核系统调用保持关中断：显式切走，让子进程在登记休眠前 exit。
    procyield();
    acquire(&p->lock);
  } else {
    acquire(&p->lock);
    release(lk);
  }
#else
  acquire(&p->lock);
  release(lk);
#endif
  p->chan = chan;
  p->state = SLEEPING;
  sched();
  p->chan = 0;
  release(&p->lock);
  acquire(lk);
}
void procwakeup(void *chan) {
  struct proc *self = myproc();
  for (int i = 0; i < NPROC_MIN; i++) {
    struct proc *p = &procs[i];
    if (p == self) continue;
    acquire(&p->lock);
    if (p->state == SLEEPING && p->chan == chan) {
      p->ready_since = ticks;
      p->state = RUNNABLE;
    }
    release(&p->lock);
  }
}
// Course disk and filesystem code use the same condition-lock protocol.
void sleep(void *chan, struct spinlock *lock) { procsleep(chan, lock); }
void wakeup(void *chan) { procwakeup(chan); }

int procfork(void) {
  struct proc *parent = myproc(), *child = allocproc();
  if (!child) return -1;
  if (uvmcopy(parent->pagetable, child->pagetable, parent->sz) < 0) {
    freeproc(child); release(&child->lock); return -1;
  }
  child->sz = parent->sz;
  child->heapbase = parent->heapbase;
  *child->tf = *parent->tf;
  child->tf->a0 = 0;
  child->tickets = parent->tickets;
  child->base_priority = parent->base_priority;
  for (int fd = 0; fd < NOFILE; fd++)
    if (parent->ofile[fd])
      child->ofile[fd] = filedup(parent->ofile[fd]);
  child->cwd = idup(parent->cwd);
  int pid = child->pid;
  release(&child->lock);
  acquire(&wait_lock);
  child->parent = parent;
  release(&wait_lock);
  acquire(&child->lock);
  child->ready_since = ticks;
  child->state = RUNNABLE;
  release(&child->lock);
  return pid;
}
int procwait(uint64 status) {
  struct proc *p = myproc();
  if (status && usercheck(p->pagetable, status, sizeof(int), 1) < 0) return -1;
  acquire(&wait_lock);
  for (;;) {
    int children = 0;
    for (int i = 0; i < NPROC_MIN; i++) {
      struct proc *child = &procs[i];
      if (child->parent != p) continue;
      acquire(&child->lock);
      children = 1;
      if (child->state == ZOMBIE) {
        int pid = child->pid;
        if (status && copyout(p->pagetable, status, &child->status, sizeof(int)) < 0) {
          release(&child->lock); release(&wait_lock); return -1;
        }
        freeproc(child);
        release(&child->lock);
        release(&wait_lock);
#ifdef LAB3_SELFTEST
        printf("LAB3-REAP pid=%d free=%lu\n", pid, kfreepages());
#endif
        return pid;
      }
      release(&child->lock);
    }
    if (!children) { release(&wait_lock); return -1; }
    procsleep(p, &wait_lock);
  }
}
int prockilled(struct proc *p) {
  acquire(&p->lock);
  int killed = p->killed;
  release(&p->lock);
  return killed;
}

void procsetkilled(struct proc *p) {
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

void procexit(int status) {
  struct proc *p = myproc();
  // Close files and release cwd while this process can still sleep.
  for (int fd = 0; fd < NOFILE; fd++) {
    struct file *f = p->ofile[fd];
    if (f) {
      p->ofile[fd] = 0;
      fileclose(f);
    }
  }
  begin_op();
  iput(p->cwd);
  p->cwd = 0;
  end_op();
  acquire(&wait_lock);
  for (int i = 0; i < NPROC_MIN; i++)
    if (procs[i].parent == p) procs[i].parent = 0;
  if (p->parent) procwakeup(p->parent);
  acquire(&p->lock);
  p->status = status;
  p->state = ZOMBIE;
  release(&wait_lock);
  sched();
  panic("exit returned");
}
int procpause(int n) {
  if (n < 0) return -1;
  acquire(&tickslock);
  uint64 start = ticks;
  while (ticks - start < (uint)n) procsleep((void *)&ticks, &tickslock);
  release(&tickslock);
  return 0;
}
int procschedstat(int pid, uint64 cpu, uint64 slice) {
  struct proc *self = myproc();
  if (usercheck(self->pagetable, cpu, sizeof(int), 1) < 0 ||
      usercheck(self->pagetable, slice, sizeof(int), 1) < 0) return -1;
  if (pid == -1) pid = self->pid;
  for (int i = 0; i < NPROC_MIN; i++) {
    struct proc *p = &procs[i];
    acquire(&p->lock);
    if (p->pid == pid && p->state != UNUSED && p->state != USED && p->state != ZOMBIE) {
      int a = p->cpu_ticks, b = p->last_slice_ticks;
      release(&p->lock);
      if (copyout(self->pagetable, cpu, &a, sizeof(a)) < 0 ||
          copyout(self->pagetable, slice, &b, sizeof(b)) < 0) return -1;
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}
int procsetickets(int n) {
  if (n < 1) return -1;
  struct proc *p = myproc();
  acquire(&p->lock);
  p->tickets = n;
  p->base_priority = n == 1 ? 0 : 1;
  release(&p->lock);
  return 0;
}
long procsbrk(int n) {
  // 执行顺序：保存旧堆边界 old 并定义新边界 next，参数 n 来自用户 sbrk 经 sys_sbrk 调用桩传入；如果 n 非负则检查地址上限并按 EAGER 分配新增页，失败返回 -1 且旧边界不变，零增量不申请新页，否则以宽整数计算收缩量并拒绝越过 heapbase，再拆除并释放完全退出堆区的物理页；全部成功后更新当前堆边界；返回扩展或收缩前的旧边界。
  uint64 old = current->sz, next;
  if (n >= 0) {
    if ((uint64)n > TRAPFRAME - old) return -1;
    next = old + (uint64)n;
    if (uvmalloc(current->pagetable, old, next, PTE_R | PTE_W | PTE_U) < 0) return -1;
  } else {
    uint64 shrink = -(int64)n; // INT_MIN 也不在 int 内取负。
    if (shrink > old - current->heapbase) return -1;
    next = old - shrink;
    uvmunmap(current->pagetable, PGROUNDUP(next),
             (PGROUNDUP(old) - PGROUNDUP(next)) / PGSIZE, 1);
  }
  current->sz = next;
  return old; // 官方 memcap 将返回值当作新增内存的起点。
}
void procdump(void) {
  for (int i = 0; i < NPROC_MIN; i++) {
    if (procs[i].state == UNUSED || !procs[i].pagetable) continue;
    printf("pagetable pid=%d state=%d cpu=%d slice=%d priority=%d\n",
           procs[i].pid, procs[i].state, procs[i].cpu_ticks,
           procs[i].last_slice_ticks, procs[i].base_priority);
    dump_pagetable(procs[i].pagetable);
  }
}
