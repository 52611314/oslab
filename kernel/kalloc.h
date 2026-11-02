#ifndef KALLOC_H
#define KALLOC_H
void kinit(void);
void *kalloc(void);
void kfree(void *pa);
uint64 kfreepages(void);
uint64 kmanaged_start(void);
#endif
