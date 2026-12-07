#ifndef LAB6_BUF_H
#define LAB6_BUF_H

#include "fs.h"
#include "sleeplock.h"

struct buf {
  int valid, disk, dirty;
  uint dev, blockno, refcnt;
  uint64 seq;
  struct sleeplock lock;
  uchar data[BSIZE] __attribute__((aligned(8)));
};

#endif
