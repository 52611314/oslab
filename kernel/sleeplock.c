#include "defs.h"
#include "proc.h"
#include "sleeplock.h"

void initsleeplock(struct sleeplock *lock, char *name) {
  initlock(&lock->lk, "sleep lock");
  lock->name = name;
  lock->locked = 0;//记录是否占用
  lock->pid = 0;//记录持有者
}

void acquiresleep(struct sleeplock *lock) {
  acquire(&lock->lk);
  while (lock->locked)
    sleep(lock, &lock->lk);
  lock->locked = 1;
  lock->pid = myproc()->pid;
  release(&lock->lk);
}

void releasesleep(struct sleeplock *lock) {
  acquire(&lock->lk);
  if (!lock->locked || lock->pid != myproc()->pid)
    panic("releasesleep: owner");
  lock->locked = 0;
  lock->pid = 0;
  wakeup(lock);
  release(&lock->lk);
}

int holdingsleep(struct sleeplock *lock) {
  acquire(&lock->lk);
  int held = lock->locked && lock->pid == myproc()->pid;
  release(&lock->lk);
  return held;
}
