#ifndef VMM_H
#define VMM_H
#include "riscv.h"
#define PTE_COW  (1UL << 8)
#define PTE_RSW1 (1UL << 9) // 三路共享时给参与本次 fork 的用户叶子打标。
extern pagetable_t kernel_pagetable;
void kvminit(void);
void kvminithart(void);
pte_t *walk(pagetable_t pt, uint64 va, int alloc);
int mappages(pagetable_t pt, uint64 va, uint64 size, uint64 pa, int perm);
void uvmunmap(pagetable_t pt, uint64 va, uint64 npages, int free_data);
pagetable_t uvmcreate(void *trapframe);
void uvmfree(pagetable_t pt);
int uvmcopy(pagetable_t old, pagetable_t newpt, uint64 sz);
int cow_alloc(pagetable_t pt, uint64 va);
int uvmalloc(pagetable_t pt, uint64 start, uint64 end, int perm);
int usercheck(pagetable_t pt, uint64 addr, uint64 len, int write);
int copyin(pagetable_t pt, void *dst, uint64 src, uint64 len);
int copyinstr(pagetable_t pt, char *dst, uint64 src, uint max);
int copyout(pagetable_t pt, uint64 dst, const void *src, uint64 len);
void dump_pagetable(pagetable_t pt);
void vmselftest(void);
#endif
