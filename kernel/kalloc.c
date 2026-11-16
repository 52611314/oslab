#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "printf.h"
#include "kalloc.h"

// 单核：内核入口到返回保持关中断，位图无需另加自旋锁。
// Lab4 仍只抢占用户态；分配、释放期间不会切换执行流。
// 以 RAM 起点编号，512 个 64 位字恰好管理 128MiB；1 表示空闲。
#define RAM_PAGES ((PHYSTOP - KERNBASE) / PGSIZE)
#define WORDS ((RAM_PAGES + 63) / 64)
static uint64 available[WORDS];
static uint64 first, limit, count;
static uint scanword;
extern char kernel_end[];

#if LAB3_ALLOC_ORDER != 0
#error "This minimal allocator implements this student's ascending order only"
#endif

void kinit(void) {
  // 执行顺序：把 kernel_end 向上按页对齐得到管理起点 first；从 PHYSTOP 扣除个人参数指定的九页得到上限 limit；将空闲页计数清零；逐字清空位图；逐页把管理区间对应位设为空闲并累计页数；将扫描提示定位到首个托管页所在的位图字。
  first = PGROUNDUP((uint64)kernel_end);
  limit = PHYSTOP - (uint64)LAB3_MEMCAP_DELTA * PGSIZE;
  count = 0;
  for (uint i = 0; i < WORDS; i++) available[i] = 0;
  for (uint64 pa = first; pa < limit; pa += PGSIZE) {
    uint i = (pa - KERNBASE) / PGSIZE;
    available[i / 64] |= 1UL << (i % 64);
    count++;
  }
  scanword = (first - KERNBASE) / PGSIZE / 64;
}

uint64 kfreepages(void) { return count; }
uint64 kmanaged_start(void) { return first; }

void *kalloc(void) {
  // 执行顺序：如果没有空闲页则返回空指针；从扫描提示开始跳过没有空闲位的位图字；定义字内位号并从零开始；读取当前位图字；寻找其中最低的空闲位；清除此位表示该页已占用；空闲页计数减一；由字号和位号计算物理页地址；逐字清零整个物理页；返回该页地址。
  if (!count) return 0; // 正常耗尽不是内核错误。
  while (scanword < WORDS && !available[scanword]) scanword++;
  uint bit = 0;
  uint64 bits = available[scanword];
  while (!(bits & (1UL << bit))) bit++;
  available[scanword] &= ~(1UL << bit);
  count--;
  uint64 pa = KERNBASE + ((uint64)scanword * 64 + bit) * PGSIZE;
  // 新进程不能看到前一所有者的数据；页表也要求初始无效。
  for (uint64 *p = (uint64 *)pa; p < (uint64 *)(pa + PGSIZE); p++) *p = 0;
  return (void *)pa;
}

void kfree(void *page) {
  // 执行顺序：把待释放指针转换为物理地址 pa；计算该物理页相对 RAM 起点的页号 i；如果地址未对齐、超出管理区间或已经空闲则打印错误并停机；逐字向整页填充 0x01 以暴露悬挂引用；将对应位设置为空闲；如果该页位于扫描提示之前则下调扫描提示；空闲页计数加一。
  uint64 pa = (uint64)page;
  uint i = (pa - KERNBASE) / PGSIZE;
  if (pa % PGSIZE || pa < first || pa >= limit ||
      (available[i / 64] & (1UL << (i % 64)))) {
    printf("kfree: invalid or duplicate page 0x%x\n", pa);
    for (;;) asm volatile("wfi");
  }
  // 悬挂引用更易暴露；分配时仍会重新清零。
  for (uint64 *p = page; p < (uint64 *)(pa + PGSIZE); p++)
    *p = 0x0101010101010101UL;
  available[i / 64] |= 1UL << (i % 64);
  if (i / 64 < scanword) scanword = i / 64;
  count++;
}
