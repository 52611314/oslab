#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "proc.h"
#include "printf.h"
#include "kalloc.h"
#include "vmm.h"
#include "user_meta.h"

// shell、测试父进程、测试子进程：官方 badaccess 所需的最小槽数。
#define NPROC_MIN 3
static struct proc procs[NPROC_MIN];
static struct proc *current;
static struct context schedctx;
static int nextpid = 1;
extern uint64 _uprog_table[];

static void copy(void *dst, const void *src, uint64 n) {
  uchar *d = dst;
  const uchar *s = src;
  while (n--) *d++ = *s++;
}
static void zero(void *dst, uint64 n) {
  uchar *d = dst;
  while (n--) *d++ = 0;
}
static int same(const char *a, const char *b) {
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

// 只能由非该进程的内核栈调用。trapframe 不由 uvmfree 重复释放。
static void freeproc(struct proc *p) {
  // 执行顺序：销毁该进程的普通用户页和用户页表但不释放共享 trampoline；如果私有 trapframe 已分配则单独归还其物理页；清零进程槽使状态恢复 UNUSED，此函数必须在其他进程或调度器的栈上执行。
  uvmfree(p->pagetable);
  if (p->tf) kfree(p->tf);
  zero(p, sizeof(*p));
}
static struct proc *allocproc(void) {
  // 执行顺序：遍历进程槽并跳过非 UNUSED 槽，对空槽清零、设为 USED、分配 PID、设置首次内核入口 usertrapret 和内核栈顶、申请私有 trapframe 与独立页表，任一步失败则释放候选资源并返回空指针，全部成功返回进程指针；所有槽均占用时返回空指针。
  for (int i = 0; i < NPROC_MIN; i++) {
    struct proc *p = &procs[i];
    if (p->state != UNUSED) continue;
    zero(p, sizeof(*p));
    p->state = USED;
    p->pid = nextpid++;
    p->context.ra = (uint64)usertrapret;
    p->context.sp = (uint64)(p->kstack + sizeof(p->kstack));
    p->tf = kalloc();
    if (!p->tf || !(p->pagetable = uvmcreate(p->tf))) {
      freeproc(p);
      return 0;
    }
    return p;
  }
  return 0;
}
struct proc *myproc(void) { return current; }
void procinit(void) {
  zero(procs, sizeof(procs));
  zero(&schedctx, sizeof(schedctx));
}

int procexec(const char *name) {
  // 执行顺序：定义指向内嵌程序表首项的 row；按名称遍历原 ABI 程序表并定位镜像；如果没有找到程序则返回 -1；定义独立 ELF 元数据指针 meta；按名称查找真实入口和段边界；计算平铺镜像字节数；如果元数据、入口或空间上限不合法则返回 -1；创建暂时复用私有 trapframe 的候选用户页表；如果候选根表创建失败则返回 -1；将程序含 BSS 的末端向上页对齐；逐页按代码 RXU、只读数据 RU、数据 RWU 分配并复制镜像字节，任一步失败转至统一回滚；跳过个人参数指定的两个 guard 页计算用户栈底；如果用户栈页分配失败则转至统一回滚；保存旧页表；提交新页表；把栈顶同时设为初始堆起点和当前堆边界；清零私有用户寄存器现场；设置真实用户入口；设置用户栈指针；销毁旧用户空间；返回 0 表示替换成功；失败分支销毁候选用户空间；返回 -1 并保留旧页表、堆边界和寄存器现场。
  uint64 *row = _uprog_table;
  while (row[0] && row[1]) {
    if (same(name, (char *)(row + 2))) break;
    row = (uint64 *)((row[1] + 7) & ~7UL);
  }
  if (!row[0] || !row[1]) return -1;
  const struct usermeta *meta = 0;
  for (uint i = 0; i < sizeof(user_meta) / sizeof(user_meta[0]); i++)
    if (same(name, user_meta[i].name)) { meta = &user_meta[i]; break; }
  uint64 size = row[1] - row[0];
  if (!meta || size > meta->bss_start || meta->entry >= meta->text_end ||
      meta->memsize >= TRAPFRAME - (LAB3_GUARD_PAGES + 1) * PGSIZE) return -1;

  // 先建立候选空间；复用本进程的 trapframe 物理页，但此时不修改它。
  pagetable_t pt = uvmcreate(current->tf);
  if (!pt) return -1;
  uint64 program_end = PGROUNDUP(meta->memsize);
  for (uint64 a = 0; a < program_end; a += PGSIZE) {
    int perm = PTE_R | PTE_U;
    if (a < PGROUNDUP(meta->text_end)) perm |= PTE_X;
    else if (a >= meta->rw_start) perm |= PTE_W;
    if (uvmalloc(pt, a, a + PGSIZE, perm) < 0) goto fail;
    // 装载器在未运行的候选空间中经恒等映射写物理页，不借用 copyout 绕过代码保护。
    uint64 n = a < size ? size - a : 0;
    if (n > PGSIZE) n = PGSIZE;
    if (n) copy((void *)PTE2PA(*walk(pt, a, 0)), (void *)(row[0] + a), n);
  }
  uint64 stackbase = program_end + LAB3_GUARD_PAGES * PGSIZE;
  if (uvmalloc(pt, stackbase, stackbase + PGSIZE, PTE_R | PTE_W | PTE_U) < 0) goto fail;

  pagetable_t old = current->pagetable;
  current->pagetable = pt;
  current->heapbase = current->sz = stackbase + PGSIZE;
  zero(current->tf, sizeof(*current->tf));
  current->tf->epc = meta->entry;
  current->tf->sp = current->sz;
  uvmfree(old);
  return 0;
fail:
  uvmfree(pt);
  return -1;
}

void userinit(void) {
  // 执行顺序：创建首个进程并设为 current；如果创建进程或装载 sh 失败则打印错误并停机；自动输出首次装配的用户页表；将 sh 设置为 RUNNABLE；如果启用默认关闭的 LAB3_BOOT_SPIN 则另外创建并装载一个可运行 spin 进程，失败时打印错误并停机；如果启用 LAB3_SELFTEST 则打印初始空闲页数；清除 current 以便进入调度器。
  current = allocproc();
  if (!current || procexec("sh") < 0) {
    printf("lab3: cannot load sh\n");
    for (;;) asm volatile("wfi");
  }
  dump_pagetable(current->pagetable);
  current->state = RUNNABLE;
#ifdef LAB3_BOOT_SPIN
  // 仅供说明书的并发验收，默认关闭；不改赠送 shell 的前台 wait 语义。
  current = allocproc();
  if (!current || procexec("spin") < 0) {
    printf("lab3: cannot load concurrent spin\n");
    for (;;) asm volatile("wfi");
  }
  current->state = RUNNABLE;
#endif
#ifdef LAB3_SELFTEST
  printf("LAB3-READY free=%lu\n", kfreepages());
#endif
  current = 0;
}

void scheduler(void) {
  // 执行顺序：永久循环调度：每轮先关中断，再逐槽回收无父进程的僵尸并跳过不可运行进程，对选中者设置 current 和 RUNNING 后通过 swtch 切换内核现场，进程让出后清除 current，如果本轮没有运行任何进程则开中断并执行 wfi 等待唤醒。
  for (;;) {
    intr_off();
    int ran = 0;
    for (int i = 0; i < NPROC_MIN; i++) {
      struct proc *p = &procs[i];
      // 无父进程的退出者由调度器在自己的栈上回收。
      if (p->state == ZOMBIE && !p->parent) freeproc(p);
      if (p->state != RUNNABLE) continue;
      ran = 1;
      current = p;
      p->state = RUNNING;
      swtch(&schedctx, &p->context);
      current = 0;
    }
    if (!ran) {
      intr_on();
      asm volatile("wfi");
    }
  }
}
void procyield(void) {
  current->state = RUNNABLE;
  swtch(&current->context, &schedctx);
}
void procsleep(void *chan) {
  current->chan = chan;
  current->state = SLEEPING;
  swtch(&current->context, &schedctx);
  current->chan = 0;
}
void procwakeup(void *chan) {
  for (int i = 0; i < NPROC_MIN; i++)
    if (procs[i].state == SLEEPING && procs[i].chan == chan)
      procs[i].state = RUNNABLE;
}
int procfork(void) {
  // 执行顺序：为子进程分配进程槽、私有 trapframe 和独立页表；如果没有可用槽或资源则返回 -1；如果普通用户页深拷贝失败则释放整个候选子进程并返回 -1；登记父进程；复制当前堆边界；复制堆收缩下限；复制父进程用户寄存器现场，其中 epc 已跳过 ecall；将子进程返回寄存器 a0 设为 0；将子进程设为 RUNNABLE；向父进程返回子 PID。
  struct proc *child = allocproc();
  if (!child) return -1;
  if (uvmcopy(current->pagetable, child->pagetable, current->sz) < 0) {
    freeproc(child);
    return -1;
  }
  child->parent = current;
  child->sz = current->sz;
  child->heapbase = current->heapbase;
  *child->tf = *current->tf;
  child->tf->a0 = 0;
  child->state = RUNNABLE;
  return child->pid;
}
int procwait(uint64 status) {
  // 执行顺序：如果非空状态指针不具备完整用户写权限则返回 -1；循环扫描自己的子进程，发现僵尸时先安全写回退出状态，写回失败则保留子资源并返回 -1，成功则回收子资源并在自测模式打印空闲页数后返回子 PID，如果没有子进程则返回 -1，否则按父进程地址睡眠并在被唤醒后重试。
  if (status && usercheck(current->pagetable, status, sizeof(int), 1) < 0) return -1;
  for (;;) {
    int children = 0;
    for (int i = 0; i < NPROC_MIN; i++) {
      struct proc *child = &procs[i];
      if (child->state == UNUSED || child->parent != current) continue;
      children = 1;
      if (child->state == ZOMBIE) {
        int pid = child->pid;
        if (status && copyout(current->pagetable, status, &child->status, sizeof(int)) < 0)
          return -1;
        freeproc(child);
#ifdef LAB3_SELFTEST
        printf("LAB3-REAP pid=%d free=%lu\n", pid, kfreepages());
#endif
        return pid;
      }
    }
    if (!children) return -1;
    procsleep(current);
  }
}
void procexit(int status) {
  // 执行顺序：保存当前进程退出状态；把当前进程的所有子进程改为无父进程，交由调度器回收其退出资源；把当前进程设为 ZOMBIE；如果有父进程则唤醒它；保存当前内核现场并切回调度器，等待父进程或调度器在其他栈上回收；如果意外返回则永久执行 wfi。
  current->status = status;
  // 遗孤由 scheduler 回收，避免 shell 不 wait 时永久占用最小进程表。
  for (int i = 0; i < NPROC_MIN; i++)
    if (procs[i].parent == current) procs[i].parent = 0;
  current->state = ZOMBIE;
  if (current->parent) procwakeup(current->parent);
  swtch(&current->context, &schedctx);
  for (;;) asm volatile("wfi");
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
    printf("pagetable pid=%d\n", procs[i].pid);
    dump_pagetable(procs[i].pagetable);
  }
}
