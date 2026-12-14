#include "defs.h"
#include "buf.h"
#include "log.h"

enum crash_stage {
  CRASH_LOG_WRITING = 1, CRASH_LOG_WRITTEN, CRASH_HEADER_DONE,
  CRASH_INSTALL_HALF, CRASH_INSTALL_DONE,
};

struct logheader {
  int n;
  int block[LAB6_LOG_BLOCKS];
};

static struct {
  struct spinlock lock;
  uint dev, start, end, disk_size;
  int outstanding, committing;
  struct logheader lh;
} log;

static void checkpoint(int stage) {
  if (crash_should_fire(stage))
    crash_at(stage);
}

static void write_head(void) {
  struct buf *b = bread(log.dev, log.start);
  memmove(b->data, &log.lh, sizeof log.lh);
  bwrite(b);
  brelse(b);
}

static void write_log(void) {
  int half = (log.lh.n + 1) / 2;
  for (int i = 0; i < log.lh.n; i++) {
    struct buf *dst = bread(log.dev, log.start + 1 + i);
    struct buf *src = bread(log.dev, log.lh.block[i]);
    memmove(dst->data, src->data, BSIZE);
    bwrite(dst);
    brelse(src);
    brelse(dst);
    if (i + 1 == half)
      checkpoint(CRASH_LOG_WRITING);
  }
}

static void install_trans(int recovering) {
  int half = (log.lh.n + 1) / 2;
  for (int i = 0; i < log.lh.n; i++) {
    struct buf *src = bread(log.dev, log.start + 1 + i);
    struct buf *dst = bread(log.dev, log.lh.block[i]);
    memmove(dst->data, src->data, BSIZE);
    bwrite(dst);
    if (!recovering)
      bunpin(dst);
    brelse(dst);
    brelse(src);
    if (!recovering && i + 1 == half)
      checkpoint(CRASH_INSTALL_HALF);
  }
}

static void recover_from_log(void) {
  struct buf *b = bread(log.dev, log.start);
  memmove(&log.lh, b->data, sizeof log.lh);
  brelse(b);
  if (log.lh.n < 0 || log.lh.n > LAB6_LOG_BLOCKS)
    panic("log: invalid header count");
  for (int i = 0; i < log.lh.n; i++)
    if ((uint)log.lh.block[i] < log.end || (uint)log.lh.block[i] >= log.disk_size)
      panic("log: invalid target block");
  if (log.lh.n) {
    printf("recover_from_log: replaying %d blocks\n", log.lh.n);
    install_trans(1);
    log.lh.n = 0;
    write_head();
  }
}

void initlog(int dev, struct superblock *sb) {
  if (sizeof(struct logheader) > BSIZE || sb->nlog != LAB6_LOG_BLOCKS + 1 ||
      sb->logstart < 2 || sb->logstart >= sb->size ||
      sb->nlog >= sb->size - sb->logstart)
    panic("log: invalid disk layout");
  initlock(&log.lock, "log");
  log.dev = dev;
  log.start = sb->logstart;
  log.end = sb->logstart + sb->nlog;
  log.disk_size = sb->size;
  recover_from_log();
}

void begin_op(void) {
  acquire(&log.lock);
  while (log.committing || log.lh.n + (log.outstanding + 1) * OP_MAX_BLOCKS > LOG_PIN_CAP)
    sleep(&log, &log.lock);
  log.outstanding++;
  release(&log.lock);
}

void log_write(struct buf *b) {
  if (!holdingsleep(&b->lock))
    panic("log_write: buffer lock");
  acquire(&log.lock);
  if (!log.outstanding || log.committing || b->dev != log.dev ||
      b->blockno < log.end || b->blockno >= log.disk_size)
    panic("log_write: invalid operation");
  int i;
  for (i = 0; i < log.lh.n; i++)
    if (log.lh.block[i] == (int)b->blockno)
      break;
  if (i == log.lh.n) {
    if (i >= LOG_PIN_CAP)
      panic("log_write: too big a transaction");
    bpin(b);
    log.lh.block[log.lh.n++] = b->blockno;
  }
  b->dirty = 1;
  release(&log.lock);
}

static void commit(void) {
  if (!log.lh.n)
    return;
  write_log();
  checkpoint(CRASH_LOG_WRITTEN);//开始写
  write_head(); // Commit point.
  checkpoint(CRASH_HEADER_DONE);//写完
  install_trans(0);
  checkpoint(CRASH_INSTALL_DONE);
  log.lh.n = 0;
  write_head();
}

void end_op(void) {
  acquire(&log.lock);
  if (log.outstanding < 1 || log.committing)
    panic("end_op: no active operation");
  if (--log.outstanding) {
    wakeup(&log);
    release(&log.lock);
    return;
  }
  log.committing = 1;
  release(&log.lock);
  commit();
  acquire(&log.lock);
  log.committing = 0;
  wakeup(&log);
  release(&log.lock);
}

#ifdef LAB6_SELFTEST
void log_selftest(uint blockno) {
  begin_op();
  struct buf *b = bread(log.dev, blockno);
  uchar saved = b->data[0];
  for (int i = 1; i <= 5; i++) {
    b->data[0] = saved ^ i;
    log_write(b);
  }
  if (log.lh.n != 1)
    panic("log selftest: duplicate entries");
  brelse(b);
  end_op();

  b = bread(log.dev, blockno);
  virtio_disk_rw(b, 0);
  if (b->data[0] != (saved ^ 5))
    panic("log selftest: home block");
  b->data[0] = saved;
  bwrite(b);
  brelse(b);
  printf("LAB6 WAL PASS: five writes, one log slot, final data on disk\n");
}
#endif
