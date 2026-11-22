#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "printf.h"
#include "spinlock.h"
#include "kalloc.h"

#define RAM_PAGES ((PHYSTOP - KERNBASE) / PGSIZE)
#define WORDS ((RAM_PAGES + 63) / 64)
static struct {
  struct spinlock lock;
  uint64 available[WORDS]; // 1 表示空闲。
  uint16 refcnt[RAM_PAGES];
  uint64 count, shared, copies;
  uint scanword;
} kmem;
static uint64 first, limit;
extern char kernel_end[];

#if LAB3_ALLOC_ORDER != 0
#error "This minimal allocator implements this student's ascending order only"
#endif

static uint page_index(uint64 pa) {
  if (pa % PGSIZE || pa < first || pa >= limit) panic("kref: invalid page");
  return (pa - KERNBASE) / PGSIZE;
}

static void fill_page(void *page, uint64 pattern) {
  uint64 *words = page;
  for (uint i = 0; i < PGSIZE / sizeof(*words); i++) words[i] = pattern;
}

void kinit(void) {
  initlock(&kmem.lock, "kmem");
  first = PGROUNDUP((uint64)kernel_end);
  limit = PHYSTOP - (uint64)LAB3_MEMCAP_DELTA * PGSIZE;
  // 启动时直接入池，引用已经由 BSS 初始化为 0。
  for (uint64 pa = first; pa < limit; pa += PGSIZE) {
    uint i = page_index(pa);
    kmem.available[i / 64] |= 1UL << (i % 64);
    kmem.count++;
  }
  kmem.scanword = (first - KERNBASE) / PGSIZE / 64;
}

uint64 kfreepages(void) {
  acquire(&kmem.lock);
  uint64 count = kmem.count;
  release(&kmem.lock);
  return count;
}

uint64 kmanaged_start(void) { return first; }

void *kalloc(void) {
  acquire(&kmem.lock);
  if (!kmem.count) {
    release(&kmem.lock);
    return 0;
  }
  while (!kmem.available[kmem.scanword]) kmem.scanword++;
  uint64 bits = kmem.available[kmem.scanword];
  uint bit = 0;
  while (!(bits & (1UL << bit))) bit++;
  uint i = kmem.scanword * 64 + bit;
  kmem.available[i / 64] &= ~(1UL << bit);
  kmem.refcnt[i] = 1;
  kmem.count--;
  release(&kmem.lock);

  void *page = (void *)(KERNBASE + (uint64)i * PGSIZE);
  fill_page(page, 0);
  return page;
}

void kfree(void *page) {
  uint i = page_index((uint64)page);
  acquire(&kmem.lock);
  if (!kmem.refcnt[i]) panic("kfree: refcnt underflow");
  uint remaining = --kmem.refcnt[i];
  if (remaining == 1) kmem.shared--;
  if (!remaining) {
    // 持锁毒化后才公布空闲位，其他引用仍在时保留原始数据。
    fill_page(page, 0x5a5a5a5a5a5a5a5aUL);
    kmem.available[i / 64] |= 1UL << (i % 64);
    if (i / 64 < kmem.scanword) kmem.scanword = i / 64;
    kmem.count++;
  }
  release(&kmem.lock);
}

void kref_inc(uint64 pa) {
  uint i = page_index(pa);
  acquire(&kmem.lock);
  uint refs = kmem.refcnt[i];
  if (!refs || refs == 0xffff) panic("kref_inc: invalid count");
  if (refs == 1) kmem.shared++;
  kmem.refcnt[i]++;
  release(&kmem.lock);
}

uint kref_get(uint64 pa) {
  uint i = page_index(pa);
  acquire(&kmem.lock);
  uint refs = kmem.refcnt[i];
  release(&kmem.lock);
  return refs;
}

uint64 kshared_count(void) {
  acquire(&kmem.lock);
  uint64 shared = kmem.shared;
  release(&kmem.lock);
  return shared;
}

uint64 kcow_copy_count(void) {
  acquire(&kmem.lock);
  uint64 copies = kmem.copies;
  release(&kmem.lock);
  return copies;
}

void kcow_record_copy(void) {
  acquire(&kmem.lock);
  kmem.copies++;
  release(&kmem.lock);
}

#ifdef LAB5_SELFTEST
void kref_selftest(void) {
  uint64 free0 = kfreepages();
  volatile uint64 *page = kalloc();
  uint64 pa = (uint64)page;
  if (!page || kref_get(pa) != 1 || kshared_count() != 0)
    panic("LAB5 refcount allocation");
  page[0] = 0x12345678;
  kref_inc(pa);
  if (kref_get(pa) != 2 || kshared_count() != 1) panic("LAB5 refcount share");
  kref_inc(pa);
  if (kref_get(pa) != 3 || kshared_count() != 1) panic("LAB5 refcount third");
  kfree((void *)pa);
  if (kref_get(pa) != 2 || kshared_count() != 1 || page[0] != 0x12345678)
    panic("LAB5 refcount release to two");
  kfree((void *)pa);
  if (kref_get(pa) != 1 || kshared_count() != 0 || page[0] != 0x12345678)
    panic("LAB5 refcount release to one");
  kfree((void *)pa);
  if (kref_get(pa) != 0 || kfreepages() != free0 || kshared_count() != 0 ||
      page[0] != 0x5a5a5a5a5a5a5a5aUL)
    panic("LAB5 refcount final release");
  printf("LAB5 KREF PASS: 1 -> 2 -> 3 -> 2 -> 1 -> 0\n");
}
#endif
