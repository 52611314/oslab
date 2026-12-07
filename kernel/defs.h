#ifndef LAB6_DEFS_H
#define LAB6_DEFS_H

#include "types.h"
#include "spinlock.h"
#include "kalloc.h"
#include "printf.h"

struct buf;

void initlock(struct spinlock *, const char *);
void acquire(struct spinlock *);
void release(struct spinlock *);
int holding(struct spinlock *);
void push_off(void);
void pop_off(void);
void panic(const char *) __attribute__((noreturn));

void sleep(void *, struct spinlock *);
void wakeup(void *);
void *memset(void *, int, uint64);
void *memmove(void *, const void *, uint64);
uint64 argaddr(int);
int argint(int);

void virtio_disk_init(void);
void virtio_disk_rw(struct buf *, int);
void virtio_disk_intr(void);

#endif
