#include "defs.h"
#include "buf.h"
#include "course_sid.h"
#include "param.h"

#if LAB6_REPLACE_POLICY != 1
#error "This implementation uses the assigned FIFO policy"
#endif

static struct {
  struct spinlock lock;
  uint64 seq;
  struct buf slots[LAB6_BUF_SLOTS];
} cache;

#ifdef LAB6_SELFTEST
static uint disk_reads;
#endif

void binit(void) {
  initlock(&cache.lock, "bcache");
  for (int i = 0; i < LAB6_BUF_SLOTS; i++)
    initsleeplock(&cache.slots[i].lock, "buffer");
}

static struct buf *bget(uint dev, uint blockno) {
  for (;;) {
    acquire(&cache.lock);
    struct buf *victim = 0;//查找待替换槽位
    for (int i = 0; i < LAB6_BUF_SLOTS; i++) {
      struct buf *b = &cache.slots[i];
      if (b->seq && b->dev == dev && b->blockno == blockno) {
        b->refcnt++;
        release(&cache.lock);
        acquiresleep(&b->lock);
        return b;
      }//命中已有块时不修改seq
      if (!b->refcnt && (!victim || b->seq < victim->seq))
        victim = b;//未命中时选中seq最小的块
    }
    if (!victim)//所有槽位都在引用
      panic("bget: no buffers");
    victim->refcnt = 1;
    if (!victim->valid || !victim->dirty) {//无效或数据与磁盘一致
      victim->dev = dev;
      victim->blockno = blockno;
      victim->valid = 0;
      victim->dirty = 0;
      victim->seq = ++cache.seq;
      release(&cache.lock);
      acquiresleep(&victim->lock);
      return victim;
    }

    release(&cache.lock);
    acquiresleep(&victim->lock);
    bwrite(victim);
    brelse(victim);
  }
}

struct buf *bread(uint dev, uint blockno) {
  struct buf *b = bget(dev, blockno);
  if (!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
#ifdef LAB6_SELFTEST
    disk_reads++;
#endif
  }
  return b;
}

void bwrite(struct buf *b) {
  if (!holdingsleep(&b->lock))
    panic("bwrite: buffer lock");
  virtio_disk_rw(b, 1);
  b->dirty = 0;
}

void bpin(struct buf *b) {
  acquire(&cache.lock);
  b->refcnt++;
  release(&cache.lock);
}

void bunpin(struct buf *b) {
  acquire(&cache.lock);
  if (!b->refcnt)
    panic("bunpin: zero references");
  b->refcnt--;
  release(&cache.lock);
}

void brelse(struct buf *b) {
  releasesleep(&b->lock);
  bunpin(b);
}

// Choose a range that will be newly loaded even when the test is repeated.
static uint fifo_test_start(void) {
  const uint width = LAB6_BUF_SLOTS + 1;
  acquire(&cache.lock);
  for (uint end = FSSIZE; end > width; end -= width) {
    uint first = end - width;
    int i;
    for (i = 0; i < LAB6_BUF_SLOTS; i++) {
      const struct buf *b = &cache.slots[i];
      if (b->seq && b->dev == ROOTDEV && b->blockno >= first && b->blockno < end)
        break;
    }
    if (i == LAB6_BUF_SLOTS) {
      release(&cache.lock);
      return first;
    }
  }
  release(&cache.lock);
  return 0;
}

uint64 sys_fifotest(void) {
  // Use the normal filesystem admission gate to keep other disk operations
  // from interleaving with the access sequence.
  begin_op();
  uint first = fifo_test_start();
  if (first == 0) {
    end_op();
    return -1;
  }

  uint incoming = first + LAB6_BUF_SLOTS;
  for (uint block = first; block < incoming; block++)
    brelse(bread(ROOTDEV, block));
  brelse(bread(ROOTDEV, first));

  // Identify the victim from the actual slot reused by the extra read.
  uint previous[LAB6_BUF_SLOTS];
  acquire(&cache.lock);
  for (int i = 0; i < LAB6_BUF_SLOTS; i++)
    previous[i] = cache.slots[i].blockno;
  release(&cache.lock);
  struct buf *b = bread(ROOTDEV, incoming);
  uint evicted = previous[b - cache.slots];
  brelse(b);
  end_op();

  printf("FIFO load: blocks %d..%d (%d slots)\n", first, incoming - 1, LAB6_BUF_SLOTS);
  printf("FIFO hit: block %d\n", first);
  printf("FIFO replace: block %d -> %d\n", evicted, incoming);
  if (evicted != first)
    return -1;
  printf("FIFO PASS: evicted oldest loaded block\n");
  return 0;
}

#ifdef LAB6_SELFTEST
uint bio_selftest(uint dev) {
  struct superblock sb;
  struct buf *b = bread(dev, 1);
  memmove(&sb, b->data, sizeof sb);
  brelse(b);
  if (sb.magic != FSMAGIC || sb.size > BPB || sb.nblocks <= LAB6_BUF_SLOTS)
    panic("bio selftest: disk layout");

  uint first = sb.size - LAB6_BUF_SLOTS - 1;
  b = bread(dev, sb.bmapstart);
  for (uint i = first; i < sb.size; i++)
    if (b->data[i / 8] & (1U << (i % 8)))
      panic("bio selftest: scratch range in use");
  brelse(b);

  uint before = disk_reads;
  b = bread(dev, first);
  uchar saved = b->data[0], pattern = saved ^ 0x5a;
  brelse(b);
  b = bread(dev, first);
  if (disk_reads != before + 1)
    panic("bio selftest: duplicate read");
  b->data[0] = pattern;
  b->dirty = 1;
  brelse(b);

  for (uint i = 1; i < LAB6_BUF_SLOTS; i++)
    brelse(bread(dev, first + i));
  // Hitting the oldest entry does not change its FIFO position.
  brelse(bread(dev, first));
  brelse(bread(dev, first + LAB6_BUF_SLOTS));
  before = disk_reads;
  brelse(bread(dev, first + 1));
  if (disk_reads != before)
    panic("bio selftest: newer entry evicted");
  b = bread(dev, first);
  if (disk_reads != before + 1 || b->data[0] != pattern)
    panic("bio selftest: FIFO or dirty writeback");
  b->data[0] = saved;
  bwrite(b);
  brelse(b);
  printf("LAB6 BIO PASS: cache hit, FIFO victim, dirty writeback\n");
  return first;
}
#endif
