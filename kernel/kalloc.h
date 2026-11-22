#ifndef KALLOC_H
#define KALLOC_H
void kinit(void);
void *kalloc(void);
void kfree(void *pa);
uint64 kfreepages(void);
uint64 kmanaged_start(void);
void kref_inc(uint64 pa);
uint kref_get(uint64 pa);
uint64 kshared_count(void);
uint64 kcow_copy_count(void);
void kcow_record_copy(void);
#ifdef LAB5_SELFTEST
void kref_selftest(void);
#endif
#endif
