#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "kalloc.h"
#include "proc.h"
#include "vmm.h"
#include "printf.h"

#define LEAF (PTE_R | PTE_W | PTE_X)
// 非叶子项的临时事务标记；用户叶子的同一位由 PTE_RSW1 独立使用。
#define NEW_TABLE (1UL << 9)
pagetable_t kernel_pagetable;
extern char trampoline[], userret[], kernel_end[];

static pte_t *walknew(pagetable_t pt, uint64 va, int alloc, int transaction) {
  // 执行顺序：如果根页表为空或虚拟地址越界则返回空指针；定义最多记录两个新建表项的回滚数组 created；将新建表计数 n 置零；从 L2 到 L1 按虚拟地址索引下降，已有非叶项则进入下一级，遇叶子项则失败，缺项时根据 alloc 决定是否申请清零页表页并按 transaction 标记和登记新项；返回 L0 中目标叶子 PTE 的地址；失败时逆序清除本次新建表项并释放其页表页；返回空指针表示遍历或建表失败。
  if (!pt || va >= MAXVA) return 0;
  pte_t *created[2];
  int n = 0;
  for (int level = 2; level > 0; level--) {
    pte_t *pte = &pt[PX(level, va)];
    if (*pte & PTE_V) {
      if (*pte & LEAF) goto fail; // 本实现只创建 4KiB 叶子，不覆盖大页。
      pt = (pagetable_t)PTE2PA(*pte);
    } else {
      if (!alloc) goto fail;
      pagetable_t next = kalloc();
      if (!next) goto fail;
      *pte = PA2PTE(next) | PTE_V | (transaction ? NEW_TABLE : 0);
      created[n++] = pte;
      pt = next;
    }
  }
  return &pt[PX(0, va)];
fail:
  // 即使公共 walk(alloc=1) 在第二层失败，也不遗留第一层的分配。
  while (n) {
    pte_t *pte = created[--n];
    uint64 pa = PTE2PA(*pte);
    *pte = 0;
    kfree((void *)pa);
  }
  return 0;
}

pte_t *walk(pagetable_t pt, uint64 va, int alloc) {
  return walknew(pt, va, alloc, 0);
}

// 只遍历事务覆盖的分支。失败时只移除带标记的新表，保留原有空表和映射。
static void finishmap(pagetable_t pt, int level, uint64 base,
                      uint64 start, uint64 end, int commit) {
  if (!level) return;
  uint64 span = 1UL << PXSHIFT(level);
  uint lo = start > base ? (start - base) / span : 0;
  uint hi = (end - 1 - base) / span;
  if (hi > 511) hi = 511;
  for (uint i = lo; i <= hi; i++) {
    pte_t *pte = &pt[i];
    if (!(*pte & PTE_V) || (*pte & LEAF)) continue;
    uint64 childbase = base + i * span;
    uint64 a = start > childbase ? start : childbase;
    uint64 b = end < childbase + span ? end : childbase + span;
    pagetable_t next = (pagetable_t)PTE2PA(*pte);
    finishmap(next, level - 1, childbase, a, b, commit);
    if (*pte & NEW_TABLE) {
      if (commit) *pte &= ~NEW_TABLE;
      else { *pte = 0; kfree(next); }
    }
  }
}

int mappages(pagetable_t pt, uint64 va, uint64 size, uint64 pa, int perm) {
  // 执行顺序：如果页表或长度无效、地址和长度未按页对齐、范围溢出或权限不合法则返回 -1；定义当前虚拟页地址 a；逐页查找或新建叶子表项，遇 OOM 或已有映射即停止，否则写入对应物理页号、权限和有效位；记录是否完成全部映射；如果中途失败则仅清除本次已写入的叶子映射而不释放调用者的数据页；提交事务标记或回滚本次新增中间页表；刷新本核 TLB；根据是否全部成功返回 0 或 -1。
  // 页对齐接口；检查加法溢出和非法 W 无 R 配置，重复映射返回错误。
  if (!pt || !size || va % PGSIZE || pa % PGSIZE || size % PGSIZE ||
      va >= MAXVA || size > MAXVA - va || pa + size < pa ||
      !(perm & LEAF) || ((perm & PTE_W) && !(perm & PTE_R))) return -1;
  uint64 a;
  for (a = va; a < va + size; a += PGSIZE) {
    pte_t *pte = walknew(pt, a, 1, 1);
    if (!pte || (*pte & PTE_V)) break;
    *pte = PA2PTE(pa + a - va) | perm | PTE_V;
  }
  int ok = a == va + size;
  if (!ok) {
    for (uint64 b = va; b < a; b += PGSIZE) *walk(pt, b, 0) = 0;
  }
  finishmap(pt, 2, 0, va, va + size, ok);
  sfence_vma();
  // 传入的数据页始终归调用者，本函数绝不释放它们。
  return ok ? 0 : -1;
}

static int empty(pagetable_t pt) {
  for (uint i = 0; i < 512; i++) if (pt[i] & PTE_V) return 0;
  return 1;
}

void uvmunmap(pagetable_t pt, uint64 va, uint64 npages, int free_data) {
  // 执行顺序：如果页表为空、起点未对齐或页数越界则直接返回；逐页记录从根表到叶表的路径并跳过缺失映射，遇有效叶子时先保存物理地址、清空 PTE 并刷新 TLB，再按 free_data 决定是否归还数据页，最后自下而上拆除并释放已空的中间页表。
  if (!pt || va % PGSIZE || va >= MAXVA || npages > (MAXVA - va) / PGSIZE) return;
  for (uint64 a = va; npages; a += PGSIZE, npages--) {
    pte_t *path[2];
    pagetable_t tables[3] = {pt, 0, 0};
    int depth = 0;
    for (int level = 2; level > 0; level--) {
      pte_t *pte = &tables[depth][PX(level, a)];
      if (!(*pte & PTE_V) || (*pte & LEAF)) break;
      path[depth] = pte;
      tables[depth + 1] = (pagetable_t)PTE2PA(*pte);
      depth++;
    }
    if (depth == 2) {
      pte_t *pte = &tables[2][PX(0, a)];
      if ((*pte & PTE_V) && (*pte & LEAF)) {
        uint64 pa = PTE2PA(*pte);
        *pte = 0; // 先失效、刷新，再把物理页还给分配器。
        sfence_vma();
        if (free_data) kfree((void *)pa);
      }
    }
    while (depth && empty(tables[depth])) {
      *path[depth - 1] = 0;
      sfence_vma();
      kfree(tables[depth--]);
    }
  }
}

static void freetree(pagetable_t pt, int level) {
  for (uint i = 0; i < 512; i++) {
    pte_t entry = pt[i];
    if (!(entry & PTE_V)) continue;
    pt[i] = 0;
    if (entry & LEAF) kfree((void *)PTE2PA(entry));
    else if (level) freetree((pagetable_t)PTE2PA(entry), level - 1);
  }
  kfree(pt);
}

void uvmfree(pagetable_t pt) {
  // 执行顺序：如果页表为空则直接返回；拆除 trampoline 映射但不释放共享物理页；拆除 trapframe 映射但把物理页释放职责留给进程；刷新本核 TLB；递归释放其余普通用户页、中间页表和根页表。
  if (!pt) return;
  // 特殊页单独拥有：仅拆映射，普通页和所有页表递归释放，天然跳过 guard。
  uvmunmap(pt, TRAMPOLINE, 1, 0);
  uvmunmap(pt, TRAPFRAME, 1, 0);
  sfence_vma();
  freetree(pt, 2);
}

pagetable_t uvmcreate(void *tf) {
  // 执行顺序：申请清零的根页表页；如果分配失败则返回空指针；建立共享 trampoline 的 RX 无 U 映射和私有 trapframe 的 RW 无 U 映射，任一映射失败则销毁候选页表并返回空指针；返回新根页表地址。
  pagetable_t pt = kalloc();
  if (!pt) return 0;
  if (mappages(pt, TRAMPOLINE, PGSIZE, (uint64)trampoline, PTE_R | PTE_X) < 0 ||
      mappages(pt, TRAPFRAME, PGSIZE, (uint64)tf, PTE_R | PTE_W) < 0) {
    uvmfree(pt);
    return 0;
  }
  return pt;
}

int uvmalloc(pagetable_t pt, uint64 start, uint64 end, int perm) {
  // 执行顺序：如果区间反向或末端超过 TRAPFRAME 则返回 -1；把旧边界向上页对齐得到新增页起点并定义游标 a；逐页申请清零的数据页并建立指定权限映射，数据页不足即停止，映射失败则先归还尚未挂入的当前数据页再停止；如果未完成全部新增页则拆除并释放本次成功前缀及空页表后返回 -1；全部成功返回 0。
  if (start > end || end > TRAPFRAME) return -1;
  uint64 begin = PGROUNDUP(start), a;
  for (a = begin; a < end; a += PGSIZE) {
    void *page = kalloc();
    if (!page) break;
    if (mappages(pt, a, PGSIZE, (uint64)page, perm) < 0) {
      kfree(page);
      break;
    }
  }
  if (a < end) {
    uvmunmap(pt, begin, (a - begin) / PGSIZE, 1);
    return -1;
  }
  return 0;
}

int uvmcopy(pagetable_t old, pagetable_t newpt, uint64 sz) {
  // 子进程尚未发布为 RUNNABLE。映射失败时由调用者销毁子页表，
  // 归还已成功取得的引用，父页表尚未提交任何改动。
  for (uint64 a = 0; a < sz; a += PGSIZE) {
    pte_t *pte = walk(old, a, 0);
    if (!pte || !(*pte & PTE_V)) continue;
    if (!(*pte & PTE_U) || !(*pte & LEAF)) return -1;
    uint64 pa = PTE2PA(*pte);
    uint flags = PTE_FLAGS(*pte) & ~PTE_RSW1;
    if (flags & PTE_W) flags = (flags & ~PTE_W) | PTE_COW;
    if (LAB5_REFCNT_SCHEME == 0 && kref_get(pa) >= 2) flags |= PTE_RSW1;
    if (mappages(newpt, a, PGSIZE, pa, flags) < 0) return -1;
    kref_inc(pa);
  }

  for (uint64 a = 0; a < sz; a += PGSIZE) {
    pte_t *pte = walk(newpt, a, 0);
    if (pte && (*pte & PTE_V)) *walk(old, a, 0) = *pte;
  }
  sfence_vma();
  return 0;
}

static pte_t *userpte(pagetable_t pt, uint64 va) {
  if (va >= TRAPFRAME) return 0;
  pte_t *pte = walk(pt, va, 0);
  uint required = PTE_V | PTE_U | PTE_R;
  if (!pte || (*pte & required) != required) return 0;
  return pte;
}

int cow_alloc(pagetable_t pt, uint64 va) {
  pte_t *pte = userpte(pt, va);
  if (!pte) return -1;
  if (*pte & PTE_W) return 0;
  if (!(*pte & PTE_COW)) return -1;

  // 当前内核只在用户态抢占，整个分离过程由本 hart 串行执行。
  uint64 pa = PTE2PA(*pte);
  uint flags = (PTE_FLAGS(*pte) & ~(PTE_COW | PTE_RSW1)) | PTE_W;
  uint refs = kref_get(pa);
  if (!refs) panic("cow_alloc: missing reference");
  if (refs == 1) {
    *pte = PA2PTE(pa) | flags;
    sfence_vma();
    return 0;
  }

  uint64 *page = kalloc();
  if (!page) return -1;
  const uint64 *old = (const uint64 *)pa;
  for (uint i = 0; i < PGSIZE / sizeof(*page); i++) page[i] = old[i];
  *pte = PA2PTE((uint64)page) | flags;
  sfence_vma();
  kfree((void *)pa);

  kcow_record_copy();
  struct proc *p = myproc();
  if (p && p->pagetable == pt && ++p->cow_copies == LAB5_COW_BUDGET)
    printf("[cow] pid=%d reached LAB5_COW_BUDGET=%d, downgrade: continue copying\n",
           p->pid, LAB5_COW_BUDGET);
  return 0;
}

int usercheck(pagetable_t pt, uint64 addr, uint64 len, int write) {
  if (addr >= TRAPFRAME || len > TRAPFRAME - addr) return -1;
  if (!len) return 0;
  uint64 first = PGROUNDDOWN(addr), end = addr + len;
  for (uint64 a = first; a < end; a += PGSIZE) {
    pte_t *pte = userpte(pt, a);
    if (!pte || (write && !(*pte & (PTE_W | PTE_COW)))) return -1;
  }
  if (write) {
    for (uint64 a = first; a < end; a += PGSIZE)
      if (cow_alloc(pt, a) < 0) return -1;
  }
  return 0;
}

static int usercopy(pagetable_t pt, uint64 uaddr, void *buffer, uint64 len, int out) {
  if (usercheck(pt, uaddr, len, out) < 0) return -1;
  uchar *k = buffer;
  while (len) {
    uchar *u = (uchar *)(PTE2PA(*userpte(pt, uaddr)) + uaddr % PGSIZE);
    uint64 n = PGSIZE - uaddr % PGSIZE;
    if (n > len) n = len;
    for (uint64 i = 0; i < n; i++) {
      if (out) u[i] = k[i];
      else k[i] = u[i];
    }
    uaddr += n;
    k += n;
    len -= n;
  }
  return 0;
}

int copyin(pagetable_t pt, void *dst, uint64 src, uint64 len) {
  return usercopy(pt, src, dst, len, 0);
}

// 返回含 NUL 的长度，便于调用者分配连续的参数缓冲区。
int copyinstr(pagetable_t pt, char *dst, uint64 src, uint max) {
  uint copied = 0;
  while (max) {
    pte_t *pte = userpte(pt, src);
    if (!pte) return -1;
    uint offset = src % PGSIZE;
    uint n = PGSIZE - offset;
    if (n > max) n = max;
    const char *s = (const char *)(PTE2PA(*pte) + offset);
    for (uint i = 0; i < n; i++) {
      char c = s[i];
      dst[copied++] = c;
      if (!c) return copied;
    }
    src += n;
    max -= n;
  }
  return -1;
}

int copyout(pagetable_t pt, uint64 dst, const void *src, uint64 len) {
  return usercopy(pt, dst, (void *)src, len, 1);
}

static void dumptree(pagetable_t pt, int level, uint64 base) {
  for (uint i = 0; i < 512; i++) {
    pte_t pte = pt[i];
    if (!(pte & PTE_V)) continue;
    uint64 va = base + ((uint64)i << PXSHIFT(level));
    if (pte & LEAF) {
      char perm[5] = {pte & PTE_R ? 'r' : '-', pte & PTE_W ? 'w' : '-',
                      pte & PTE_X ? 'x' : '-', pte & PTE_U ? 'u' : '-', 0};
      printf("LEAF va=0x%x pa=0x%x perm=%s\n", va, PTE2PA(pte), perm);
    } else {
      printf("L%d va=0x%x pa=0x%x perm=----\n", level, va, PTE2PA(pte));
      if (level) dumptree((pagetable_t)PTE2PA(pte), level - 1, va);
    }
  }
}
void dump_pagetable(pagetable_t pt) {
  printf("DUMP-PAGETABLE begin\n");
  dumptree(pt, 2, 0);
  printf("DUMP-PAGETABLE end\n");
}

static void kmap(uint64 va, uint64 pa, uint64 size, int perm) {
  if (mappages(kernel_pagetable, va, size, pa, perm) < 0) {
    printf("kvminit: cannot map 0x%x\n", va);
    for (;;) asm volatile("wfi");
  }
}
void kvminit(void) {
  // 课程脚本未收集 trampsec，必须检查 orphan 段仍在 kernel_end 之前。
  if ((uint64)trampoline % PGSIZE || &userret[0] < &trampoline[0] ||
      userret >= trampoline + PGSIZE || trampoline + PGSIZE > kernel_end) {
    printf("kvminit: trampoline layout invalid\n");
    for (;;) asm volatile("wfi");
  }
  kernel_pagetable = kalloc();
  kmap(KERNBASE, KERNBASE, PHYSTOP - KERNBASE, PTE_R | PTE_W | PTE_X);
  kmap(UART0, UART0, PGSIZE, PTE_R | PTE_W);
  kmap(VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);
  kmap(0x100000UL, 0x100000UL, PGSIZE, PTE_R | PTE_W); // SiFive test device.
  // 实际使用的 priority、S enable、S threshold/claim；无需映射整个 64MiB PLIC。
  kmap(PLIC, PLIC, PGSIZE, PTE_R | PTE_W);
  kmap(PGROUNDDOWN(PLIC_SENABLE(0)), PGROUNDDOWN(PLIC_SENABLE(0)), PGSIZE, PTE_R | PTE_W);
  kmap(PGROUNDDOWN(PLIC_SPRIORITY(0)), PGROUNDDOWN(PLIC_SPRIORITY(0)), PGSIZE, PTE_R | PTE_W);
  kmap(TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);
}
void kvminithart(void) {
  sfence_vma();
  w_satp(MAKE_SATP(kernel_pagetable));
  sfence_vma();
}

#ifdef LAB3_SELFTEST
static void *held[(PHYSTOP - KERNBASE) / PGSIZE];
static void verify(int condition, const char *what) {
  if (condition) return;
  printf("LAB3-SELFTEST FAIL: %s\n", what);
  for (;;) asm volatile("wfi");
}
void vmselftest(void) {
  uint64 initial = kfreepages(), n = 0, prev = 0;
  verify(initial == (PHYSTOP - kmanaged_start()) / PGSIZE - LAB3_MEMCAP_DELTA, "quota");
  while (kfreepages()) {
    uint64 *p = kalloc();
    verify(p && (uint64)p % PGSIZE == 0 && (uint64)p > prev, "ascending/alignment");
    for (uint i = 0; i < PGSIZE / 8; i++) verify(p[i] == 0, "allocation zero");
    prev = (uint64)p;
    p[0] = ~0UL;
    held[n++] = p;
  }
  verify(n == initial && !kalloc(), "OOM/count");
  // 逆序回收，然后重分配检查最低地址与清零；回收本身不搜索链表。
  while (n) kfree(held[--n]);
  uint64 *p = kalloc();
  verify((uint64)p == kmanaged_start() && p[0] == 0, "reuse zero/order");
  kfree(p);
  verify(kfreepages() == initial, "allocator conservation");
  printf("LAB3-SELFTEST allocator PASS pages=%lu delta=%d\n", initial, LAB3_MEMCAP_DELTA);

  pagetable_t pt = kalloc();
  verify(pt && mappages(pt, 0, PGSIZE, KERNBASE, PTE_R | PTE_U) == 0, "initial map");
  pte_t original = *walk(pt, 0, 0);
  // 保留一个预先存在的空分支，失败事务不能顺带删掉它。
  verify(walk(pt, 2UL << 30, 1) != 0, "preexisting empty table");
  pte_t emptybranch = pt[2];
  uint64 before = kfreepages();
  while (kfreepages() > 2) held[n++] = kalloc();
  uint64 target = (1UL << 30) + 0x1ff000;
  // 第一页耗掉 L1/L0 两页，跨 2MiB 后需要第三个表页而失败。
  verify(mappages(pt, target, 2 * PGSIZE, KERNBASE, PTE_R | PTE_W | PTE_U) < 0, "mid-map OOM");
  verify(kfreepages() == 2 && pt[1] == 0 && pt[2] == emptybranch &&
         *walk(pt, 0, 0) == original, "transaction rollback/preserve");
  while (n) kfree(held[--n]);
  verify(kfreepages() == before, "rollback count");
  // 映射到已有叶子也要回滚之前刚建立的页，不能覆盖旧映射。
  verify(mappages(pt, 0, PGSIZE, KERNBASE + PGSIZE, PTE_R) < 0 &&
         *walk(pt, 0, 0) == original, "remap rejection");
  verify(mappages(pt, PGSIZE, PGSIZE, KERNBASE + PGSIZE, PTE_R) == 0, "second map");
  uvmunmap(pt, 0, 1, 0);
  before = kfreepages();
  original = *walk(pt, PGSIZE, 0);
  verify(mappages(pt, 0, 2 * PGSIZE, KERNBASE, PTE_R | PTE_W) < 0 &&
         *walk(pt, 0, 0) == 0 && *walk(pt, PGSIZE, 0) == original &&
         kfreepages() == before, "mid-map collision rollback");
  while (kfreepages() > 1) held[n++] = kalloc();
  verify(!walk(pt, 3UL << 30, 1) && kfreepages() == 1 && !pt[3], "walk rollback");
  while (n) kfree(held[--n]);
  before = kfreepages();
  uvmunmap(pt, 0, 2, 0);
  uvmfree(pt);
  verify(kfreepages() == initial && before < initial, "page-table conservation");
  printf("LAB3-SELFTEST mapping rollback PASS\n");

#ifdef LAB5_SELFTEST
  pagetable_t parent = kalloc(), failed = kalloc(), child = kalloc();
  uint64 *page = kalloc(), *last = kalloc();
  uint64 far = 1UL << PXSHIFT(1);
  verify(parent && failed && child && page && last, "COW test allocation");
  *page = 0x2468;
  verify(mappages(parent, 0, PGSIZE, (uint64)page, PTE_R | PTE_W | PTE_U) == 0 &&
         mappages(parent, far, PGSIZE, (uint64)last, PTE_R | PTE_W | PTE_U) == 0,
         "COW test source mappings");
  pte_t first_entry = *walk(parent, 0, 0), far_entry = *walk(parent, far, 0);
  while (kfreepages() > 2) held[n++] = kalloc();
  verify(uvmcopy(parent, failed, far + PGSIZE) < 0 && kref_get((uint64)page) == 2 &&
         kref_get((uint64)last) == 1 && *walk(parent, 0, 0) == first_entry &&
         *walk(parent, far, 0) == far_entry, "COW fork rollback before parent commit");
  uvmfree(failed);
  verify(kfreepages() == 3 && kshared_count() == 0, "COW fork rollback conservation");

  verify(uvmcopy(parent, child, far + PGSIZE) == 0 && kfreepages() == 0,
         "COW fault OOM setup");
  pte_t shared = *walk(child, 0, 0);
  uint64 copies = kcow_copy_count();
  verify(cow_alloc(child, 0) == -1 && *walk(child, 0, 0) == shared &&
         kref_get((uint64)page) == 2 && *page == 0x2468 &&
         kcow_copy_count() == copies, "COW fault OOM preserves mapping");
  uvmfree(child);
  uvmfree(parent);
  while (n) kfree(held[--n]);
  verify(kfreepages() == initial && kshared_count() == 0, "COW OOM test conservation");
  printf("LAB5 OOM PASS: failed fork and COW fault preserve state\n");
#endif
}
#else
void vmselftest(void) { }
#endif
